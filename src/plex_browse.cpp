// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_browse.h"

#include "plex_home.h"
#include "plex_delete.h"
#include "plex_direct.h"
#include "plex_filters.h"
#include "plex_lists.h"
#include "plex_request.h"

#include <algorithm>
#include <cctype>
#include <limits>
#include <map>
#include <string_view>

namespace plex {
namespace {

using server_json::array;
using server_json::flag;
using server_json::json;
using server_json::member;
using server_json::number;
using server_json::text;
using Library = MovieTvLibrary::Type;
using Source = MovieTvQuery::Source;
using Type = MovieTvItem::Type;
using Reason = MovieTvError::Reason;

int count(const json& row, const char* key, int fallback = 0) {
  const auto it = row.find(key);
  if (it == row.end() || !it->is_number_unsigned() || it->get<uint64_t>() > std::numeric_limits<int>::max())
    return fallback;
  return it->get<int>();
}

bool belongs(const MovieTvItem& item, const MovieTvQuery& query, const MovieTvLibrary* library) {
  if (query.source == Source::Seasons) return item.type == Type::Season && item.showId == query.id;
  if (query.source == Source::Episodes) return item.type == Type::Episode && item.seasonId == query.id;
  if (!library) return false;
  if (library->type == Library::Shows) return item.type == Type::Show;
  return item.type == (library->type == Library::Videos ? Type::Video : Type::Movie);
}

std::optional<double> score(const json& row, const char* key) {
  const double value = number<double>(row, key, -1);
  if (value < 0 || value > 10) return {};
  return value;
}

std::string_view field(const json& row, const char* key) {
  const auto it = row.find(key);
  if (it == row.end() || !it->is_string()) return {};
  return it->get_ref<const std::string&>();
}

// Guid order does not resolve conflicting IDs from the same provider.
std::string providerId(const json& guids, std::string_view prefix) {
  std::string_view id;
  for (const auto& guid : guids) {
    const auto value = field(guid, "id");
    if (value.size() <= prefix.size() || value.substr(0, prefix.size()) != prefix) continue;
    const auto candidate = value.substr(prefix.size());
    if (!id.empty() && id != candidate) return {};
    id = candidate;
  }
  return std::string(id);
}

void facts(const json& row, MovieTvTitle& title) {
  title.ageRating = text(row, "contentRating");
  title.studio = text(row, "studio");
  title.critics = score(row, "rating");
  title.audience = score(row, "audienceRating");
  for (const auto& genre : array(row, "Genre"))
    if (auto tag = text(genre, "tag"); !tag.empty()) title.genres.push_back(std::move(tag));
  const auto& guids = array(row, "Guid");
  title.imdb = providerId(guids, "imdb://");
  title.tmdb = providerId(guids, "tmdb://");
  title.tvdb = providerId(guids, "tvdb://");
}

void timeline(const json& row, TitleTimeline& result) {
  for (const auto& chapter : array(row, "Chapter")) {
    if (result.chapters.size() == 256) break;
    const int start = count(chapter, "startTimeOffset", -1);
    if (start < 0) continue;
    auto label = field(chapter, "title");
    size_t n = std::min<size_t>(label.find('\0'), 256);
    while (n && n < label.size() && (label[n] & 0xc0) == 0x80) --n;
    result.chapters.push_back({start / 1000., std::string(label.substr(0, n))});
  }
  using Kind = TitleSegment::Kind;
  for (const auto& marker : array(row, "Marker")) {
    if (result.segments.size() == 64) break;
    const auto type = field(marker, "type");
    if (type != "intro" && type != "credits") continue;
    const int start = count(marker, "startTimeOffset", -1);
    const int end = count(marker, "endTimeOffset", -1);
    if (start < 0 || end <= start) continue;
    result.segments.push_back({type == "intro" ? Kind::Intro : Kind::Credits, start / 1000., end / 1000.});
  }
}

bool hasSdIndex(std::string_view indexes) {
  while (!indexes.empty()) {
    const auto comma = indexes.find(',');
    auto name = indexes.substr(0, comma);
    while (!name.empty() && name.front() == ' ') name.remove_prefix(1);
    while (!name.empty() && name.back() == ' ') name.remove_suffix(1);
    if (name == "sd") return true;
    if (comma == indexes.npos) break;
    indexes.remove_prefix(comma + 1);
  }
  return false;
}

std::optional<MovieTvTrack> track(const json& row) {
  MovieTvTrack result;
  switch (count(row, "streamType")) {
    case 1: result.type = MovieTvTrack::Type::Video; break;
    case 2: result.type = MovieTvTrack::Type::Audio; break;
    case 3: result.type = MovieTvTrack::Type::Subtitle; break;
    default: return {};
  }
  result.id = id(row, "id");
  result.title = text(row, "title");
  result.name = text(row, "displayTitle");
  if (result.name.empty()) result.name = result.title;
  result.forced = flag(row, "forced");
  if (result.type == MovieTvTrack::Type::Subtitle) result.hearingImpaired = flag(row, "hearingImpaired");
  if (result.type == MovieTvTrack::Type::Audio) result.visualImpaired = flag(row, "visualImpaired");
  result.codec = text(row, "codec");
  result.profile = text(row, "profile");
  result.transfer = text(row, "colorTrc");
  if (result.transfer.empty()) result.transfer = text(row, "colorTransfer");
  result.bitDepth = count(row, "bitDepth");
  result.channels = count(row, "channels");
  result.dolbyVisionProfile = count(row, "DOVIProfile", count(row, "doviProfile"));
  result.fps = std::max(0., number<double>(row, "frameRate"));
  result.language = text(row, "languageCode");
  if (const int index = count(row, "index", -1); index >= 0) result.index = index;
  result.selected = flag(row, "selected");
  result.external = !text(row, "key").empty();
  if (result.external && !result.id.empty() && result.type == MovieTvTrack::Type::Subtitle &&
      text(row, "key") == "/library/streams/" + result.id) {
    result.reference = text(row, "key");
    result.onDemand = !text(row, "sourceKey").empty();
  }
  return result;
}

bool mvcTag(std::string tag) {
  for (auto& c : tag) {
    const auto ch = static_cast<unsigned char>(c);
    c = std::isalnum(ch) ? std::tolower(ch) : ' ';
  }
  tag = " " + tag + " ";
  return tag.find(" mvc ") != tag.npos || tag.find(" 3dmvc ") != tag.npos ||
         tag.find(" mvc3d ") != tag.npos || tag.find(" multiview high ") != tag.npos ||
         tag.find(" stereo high ") != tag.npos;
}

bool mvc(const json& row) {
  for (auto key : {"stereoMode", "videoProfile", "videoCodec", "profile", "codec", "video3DFormat"})
    if (mvcTag(text(row, key))) return true;
  return false;
}

bool singleFile(const json& row) {
  for (const auto* key : {"partCount", "PartCount"})
    if (row.contains(key) && id(row, key) != "1") return false;
  return permitsDownload(row);
}

// An omitted field is Plex's zero. A malformed one must never authorize a
// write over a bookmark or hide an already counted completion.
bool progress(const json& row, MovieTvItem& item) {
  if (item.type == Type::Show || item.type == Type::Season) return true;
  auto value = [&](const char* key, uint64_t maximum) -> std::optional<uint64_t> {
    const auto it = row.find(key);
    if (it == row.end()) return 0;
    if (!it->is_number_unsigned() || it->get<uint64_t>() > maximum) return {};
    return it->get<uint64_t>();
  };
  const auto ms = value("viewOffset", 365ULL * 86400 * 1000);
  item.playCount = value("viewCount", INT64_MAX);
  if (!ms || !item.playCount) return false;
  item.watched = *item.playCount != 0;
  item.position = *ms / 1000.;
  return true;
}

MovieTvPart part(const json& row) {
  MovieTvPart result;
  result.selectedBurnOnly = true;
  result.id = id(row, "id");
  if (hasSdIndex(field(row, "indexes"))) result.previewIndex = "sd";
  const auto file = text(row, "file");
  result.name = file.substr(file.find_last_of("/\\") + 1);
  if (auto it = row.find("size"); it != row.end() && it->is_number_unsigned()) result.bytes = it->get<uint64_t>();
  const auto path = text(row, "key");
  if (singleFile(row) && !result.name.empty() && result.bytes && result.bytes <= INT64_MAX &&
      (!row.contains("accessible") || flag(row, "accessible")) && (!row.contains("exists") || flag(row, "exists")) &&
      downloadPath(result.id, path)) result.downloadRef = path;
  result.duration = std::max(0., number<double>(row, "duration")) / 1000;
  for (const auto& stream : array(row, "Stream"))
    if (auto t = track(stream)) result.tracks.push_back(std::move(*t));
  return result;
}

std::optional<MovieTvVersion> version(const json& media) {
  MovieTvVersion result;
  result.id = id(media, "id");
  if (result.id.empty()) return {};
  result.container = text(media, "container");
  result.video = text(media, "videoCodec");
  result.audio = text(media, "audioCodec");
  result.frameRate = text(media, "videoFrameRate");
  result.width = count(media, "width");
  result.height = count(media, "height");
  result.channels = count(media, "audioChannels");
  result.kbps = count(media, "bitrate");
  result.duration = std::max(0., number<double>(media, "duration")) / 1000;
  result.mvc = mvc(media);
  for (const auto& row : array(media, "Part")) {
    result.parts.push_back(part(row));
    auto& source = result.parts.back();
    if (source.id.empty()) return {};
    if (mvcTag(source.name) || mvc(row)) result.mvc = true;
    for (const auto& stream : array(row, "Stream")) {
      if (count(stream, "streamType") != 1) continue;
      if (mvc(stream)) result.mvc = true;
      if (result.parts.size() == 1) {
        if (flag(stream, "selected") || !result.width) result.width = count(stream, "width", result.width);
        if (flag(stream, "selected") || !result.height) result.height = count(stream, "height", result.height);
      }
    }
    for (auto& t : source.tracks) {
      if (t.type == MovieTvTrack::Type::Video && t.profile.empty())
        t.profile = text(media, "videoProfile");
    }
  }
  return result;
}

}  // namespace

MovieTvResult<MovieTvPage> page(const MovieTvServer& server, const MovieTvOrigin& origin,
                                const MovieTvHome& home, const MovieTvQuery& query,
                                int offset, int limit, MovieTvBrowse::Cancel cancel) {
  if (offset < 0 || limit <= 0) return MovieTvError{Reason::InvalidAddress};
  if (query.source != Source::Library && query.source != Source::Seasons && query.source != Source::Episodes)
    return listPage(server, origin, home, query, offset, limit, cancel);
  if (!validId(query.id)) return MovieTvError{Reason::InvalidAddress};
  const MovieTvLibrary* library = nullptr;
  std::string path;
  if (query.source == Source::Library) {
    for (const auto& lib : home.libraries)
      if (lib.id == query.id) library = &lib;
    if (!library) return MovieTvError{Reason::InvalidAddress};
    auto built = libraryPath(*library, query, offset);
    if (auto* error = std::get_if<MovieTvError>(&built)) return *error;
    path = std::get<std::string>(std::move(built));
  } else {
    if (!query.sort.empty()) return MovieTvError{Reason::InvalidAddress};
    path = "/library/metadata/" + query.id + "/children?";
  }
  path += "X-Plex-Container-Start=" + std::to_string(offset) + "&X-Plex-Container-Size=" + std::to_string(limit);
  auto reply = request(server, origin, path, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& container = member(std::get<json>(reply), "MediaContainer");
  MovieTvPage result;
  result.offset = count(container, "offset", -1);
  result.total = count(container, "totalSize", -1);
  // A show's size includes an extra Directory for all episodes. Only
  // Metadata rows have positions in the server's paged result.
  const auto& rows = array(container, "Metadata");
  if (result.offset != offset || result.total < 0 || rows.size() > static_cast<size_t>(limit) ||
      rows.size() > static_cast<size_t>(std::max(0, result.total - offset)) ||
      (rows.empty() && offset < result.total))
    return MovieTvError{Reason::InvalidReply};
  const auto section = id(container, "librarySectionID");
  if (library && !section.empty() && section != library->id) return MovieTvError{Reason::InvalidReply};
  if (library && !offset) describe(result, container, *library);
  result.items.reserve(rows.size());
  for (const auto& row : rows) {
    auto item = card(row, home, library ? library->id : section);
    if (!item || !belongs(*item, query, library)) return MovieTvError{Reason::InvalidReply};
    result.items.push_back(std::move(*item));
  }
  return result;
}

MovieTvResult<MovieTvTitle> title(const MovieTvServer& server, const MovieTvOrigin& origin,
                                  const MovieTvHome& home, const std::string& key, MovieTvBrowse::Cancel cancel) {
  auto reply = metadata(server, origin, key, cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& container = member(std::get<json>(reply), "MediaContainer");
  const auto& rows = array(container, "Metadata");
  if (rows.size() != 1) return MovieTvError{Reason::InvalidReply};
  const auto& row = rows.front();
  auto item = card(row, home, id(container, "librarySectionID"));
  if (!item || item->id != key || !progress(row, *item)) return MovieTvError{Reason::InvalidReply};
  MovieTvTitle result;
  result.item = std::move(*item);
  facts(row, result);
  timeline(row, result.timeline);
  credits(result, row);
  if (result.item.type == Type::Show) {
    auto next = card(member(member(row, "OnDeck"), "Metadata"), home);
    if (next && next->type == Type::Episode && next->showId == key) result.nextEpisode = std::move(next);
  }
  // Preserve server order. Skipping an invalid version or part would
  // change the indices used to request the selected file.
  const bool eligible = singleFile(row) && singleFile(container) && !result.item.section.empty() &&
                        text(row, "key") == "/library/metadata/" + key &&
                        (!row.contains("librarySectionID") || id(row, "librarySectionID") == result.item.section);
  std::map<std::string, size_t> parts;
  for (const auto& media : array(row, "Media")) {
    auto v = version(media);
    if (!v) return MovieTvError{Reason::InvalidReply};
    if (!eligible || !singleFile(media) || v->parts.size() != 1)
      for (auto& part : v->parts) part.downloadRef.clear();
    for (const auto& part : v->parts) ++parts[part.id];
    result.versions.push_back(std::move(*v));
  }
  for (auto& v : result.versions)
    for (auto& part : v.parts)
      if (parts[part.id] != 1) part.downloadRef.clear();
  if (origin.ownerDeletion && !server.shared && result.versions.size() == 1)
    result.versions.front().canDelete = canDelete(home, result.item, container);
  return result;
}

}  // namespace plex
