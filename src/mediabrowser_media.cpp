// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "jellyfin_media.h"

#include "emby_items.h"
#include "emby_media.h"
#include "emby_request.h"
#include "jellyfin_items.h"
#include "jellyfin_request.h"
#include "location.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <set>

namespace {

using namespace server_json;
using Cancel = MovieTvBrowse::Cancel;
using Reason = MovieTvError::Reason;
using Type = MovieTvTrack::Type;
using mediabrowser::key;

struct Media {
  const mediabrowser::Http& request;
  std::string detailPath;
  const char* sourceItem;
  MovieTvResult<MovieTvItem> (*item)(const json&);
  bool (*userMatches)(const json&, const std::string&);
  bool (*allowed)(const json&);
  bool (*fileDetail)(const json& source, const json& detail, MovieTvPart&);
};

int index(const json& row, const char* field, int missing = -1) {
  const auto it = row.find(field);
  if (it == row.end() || it->is_null()) return missing;
  if (!it->is_number_integer() || *it < 0 || *it > INT_MAX) return -1;
  return it->get<int>();
}

std::string lower(std::string value) {
  for (auto& c : value) c = std::tolower(static_cast<unsigned char>(c));
  return value;
}

std::string subtitlePath(const MovieTvPart& part, const MovieTvTrack& track) {
  auto format = track.codec;
  if (format == "pgs") format = "sup";
  if (format == "subrip") format = "srt";
  if (format == "webvtt") format = "vtt";
  if (format != "srt" && format != "sup" && format != "ass" && format != "ssa" && format != "vtt")
    return {};
  return "/Videos/" + part.id + "/" + part.sourceId + "/Subtitles/" + track.id + "/Stream." + format;
}

bool tracks(const json& source, MovieTvVersion& version) {
  auto& part = version.parts.back();
  const auto& streams = array(source, "MediaStreams");
  // The server numbers sidecars too. Only embedded streams occupy file
  // indices. Keep gaps (attachments, data) and don't assume array order.
  std::set<int> indices;
  std::vector<int> external;
  for (const auto& row : streams) {
    const int i = index(row, "Index");
    if (i < 0 || !indices.insert(i).second) return false;
    if (flag(row, "IsExternal")) external.push_back(i);
  }
  std::sort(external.begin(), external.end());
  int audio = index(source, "DefaultAudioStreamIndex");
  if (audio < 0) {
    for (const auto& row : streams) {
      if (text(row, "Type") != "Audio" || flag(row, "IsExternal")) continue;
      if (audio < 0 || flag(row, "IsDefault")) audio = index(row, "Index");
    }
  }
  const int subtitle = index(source, "DefaultSubtitleStreamIndex");
  bool haveVideo = false, haveAudio = audio < 0, haveSubtitle = subtitle < 0;
  bool firstVideo = true;
  for (const auto& row : streams) {
    const auto type = text(row, "Type");
    if (type != "Video" && type != "Audio" && type != "Subtitle") continue;
    const int i = index(row, "Index");
    auto& track = part.tracks.emplace_back();
    track.type = type == "Video" ? Type::Video : type == "Audio" ? Type::Audio : Type::Subtitle;
    track.id = std::to_string(i);
    track.codec = lower(text(row, "Codec"));
    track.bitrate = std::max(0, index(row, "BitRate", 0));
    if (track.codec == "pgssub") track.codec = "pgs";
    track.title = text(row, "Title");
    track.name = text(row, "DisplayTitle");
    if (track.name.empty()) track.name = track.title;
    track.language = text(row, "Language");
    track.forced = flag(row, "IsForced");
    if (const auto hi = row.find("IsHearingImpaired"); hi != row.end() && hi->is_boolean())
      track.hearingImpaired = hi->get<bool>();
    track.external = flag(row, "IsExternal");
    if (!track.external) {
      const auto before = std::lower_bound(external.begin(), external.end(), i) - external.begin();
      track.index = i - static_cast<int>(before);
    }
    if (track.type == Type::Audio) {
      track.channels = index(row, "Channels", 0);
      track.selected = i == audio;
      if (track.selected) haveAudio = true;
      if (version.parts.size() == 1 && track.selected) {
        version.audio = track.codec;
        version.channels = track.channels;
      }
    } else if (track.type == Type::Subtitle) {
      // HLS can also load an extracted embedded track as a separate file.
      track.reference = subtitlePath(part, track);
      track.selected = i == subtitle;
      if (track.selected) haveSubtitle = true;
    } else {
      if (!track.external && !track.codec.empty()) haveVideo = true;
      track.selected = flag(row, "IsDefault");
      track.profile = text(row, "Profile");
      track.bitDepth = index(row, "BitDepth", 0);
      track.transfer = text(row, "ColorTransfer");
      track.dolbyVisionProfile = index(row, "DvProfile", 0);
      track.fps = number<double>(row, "AverageFrameRate", number<double>(row, "RealFrameRate"));
      if (!firstVideo && !track.selected) continue;
      firstVideo = false;
      part.width = std::max(0, index(row, "Width", 0));
      part.height = std::max(0, index(row, "Height", 0));
      if (version.parts.size() != 1) continue;
      version.video = track.codec;
      version.width = part.width;
      version.height = part.height;
      version.frameRate.clear();
      if (track.fps > 0 && track.fps < 1000) {
        char rate[16];
        std::snprintf(rate, sizeof(rate), "%.6g", track.fps);
        version.frameRate = rate;
      }
    }
  }
  return haveVideo && haveAudio && haveSubtitle;
}

bool addFile(const Media& media, MovieTvVersion& version, const json& source, const json& detail) {
  auto& part = version.parts.emplace_back();
  part.id = text(detail, "Id");
  part.sourceId = text(source, "Id");
  const auto path = text(source, "Path");
  if (!key(part.id) || !key(part.sourceId) || path.find("://") != path.npos || flag(source, "RequiresOpening"))
    return false;
  part.name = path.substr(path.find_last_of("/\\") + 1);
  const auto size = source.find("Size");
  if (size != source.end() && size->is_number_integer() && *size > 0) part.bytes = size->get<uint64_t>();
  const auto ticks = number<double>(source, "RunTimeTicks");
  if (part.name.empty() || ticks <= 0 || ticks > 365. * 86400 * 10000000 || !tracks(source, version)) return false;
  part.duration = ticks / 10000000;
  part.container = lower(text(source, "Container"));
  part.kbps = index(source, "Bitrate", 0) / 1000;
  if (!media.fileDetail(source, detail, part)) return false;
  version.duration += part.duration;
  version.mvc |= text(source, "Video3DFormat") == "MVC";
  if (version.parts.size() != 1) return true;
  version.id = part.sourceId;
  version.container = part.container;
  version.kbps = part.kbps;
  return true;
}

// Only the selected item's own detail grants access to its original.
// A split can have just one source here, before AdditionalParts is read.
bool addVersion(const Media& media, const MovieTvServer& server, MovieTvItem& item, MovieTvVersion& version,
                const json& source, const json& detail) {
  if (!addFile(media, version, source, detail)) return false;
  item.section = server.machineId;
  auto& part = version.parts.front();
  if (!item.playbackAllowed || !flag(detail, "CanDownload") ||
      (detail.contains("PartCount") && index(detail, "PartCount") != 1) ||
      part.id != item.id || text(source, media.sourceItem) != item.id || !part.bytes || part.bytes > INT64_MAX ||
      text(source, "Protocol") != "File" || text(source, "Type") != "Default" ||
      !source.contains("IsRemote") || source["IsRemote"] != false ||
      (source.contains("RequiresOpening") && source["RequiresOpening"] != false) ||
      part.name == "." || part.name == ".." || part.name == ".movietv" ||
      movieTvLocator(server.id, item.id, version.id, part.name).empty())
    return true;
  part.downloadRef = item.id;
  return true;
}

// Local alternate cuts are themselves items. Check both directions
// before using a source id as a bookmark or a picture-settings identity.
std::map<std::string, std::string> group(const Media& media, const json& detail) {
  std::map<std::string, std::string> ids;
  std::set<std::string> sources;
  if (index(detail, "PartCount", 1) != 1) return {};
  for (const auto& source : array(detail, "MediaSources")) {
    const auto id = text(source, media.sourceItem);
    const auto file = text(source, "Id");
    if (!key(id) || !key(file) || !ids.emplace(id, file).second || !sources.insert(file).second) return {};
  }
  const auto id = text(detail, "Id");
  const auto& user = member(detail, "UserData");
  if (!ids.count(id) || !media.userMatches(user, id) || number<double>(user, "PlaybackPositionTicks", -1) < 0)
    return {};
  return ids;
}

std::optional<MovieTvError> versions(const Media& media, const MovieTvServer& server, const MovieTvOrigin& origin,
                                     const json& detail, MovieTvTitle& title, Cancel cancel) {
  const auto ids = group(media, detail);
  if (ids.empty() || ids.size() > MovieTvProgress::kMaxSiblings + 1) return MovieTvError{Reason::InvalidReply};
  for (const auto& source : array(detail, "MediaSources")) {
    const auto id = text(source, media.sourceItem);
    MovieTvVersion version;
    if (id == title.item.id) {
      if (!addVersion(media, server, title.item, version, source, detail)) continue;
      title.playItems.emplace(version.id, title.item);
    } else {
      auto reply = media.request(server, origin, media.detailPath + id, cancel);
      if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
      const auto& sibling = std::get<json>(reply);
      if (text(sibling, "Id") != id || group(media, sibling) != ids) return MovieTvError{Reason::InvalidReply};
      auto parsed = media.item(sibling);
      if (auto* error = std::get_if<MovieTvError>(&parsed)) return *error;
      auto& item = std::get<MovieTvItem>(parsed);
      const auto& files = array(sibling, "MediaSources");
      const auto file = std::find_if(files.begin(), files.end(), [&](const auto& row) {
        return text(row, media.sourceItem) == id;
      });
      if (file == files.end()) return MovieTvError{Reason::InvalidReply};
      if (!addVersion(media, server, item, version, *file, sibling)) continue;
      title.playItems.emplace(version.id, std::move(item));
    }
    title.versions.push_back(std::move(version));
  }
  return {};
}

std::optional<MovieTvError> additional(const Media& media, const MovieTvServer& server, const MovieTvOrigin& origin,
                                      MovieTvTitle& title, int count, Cancel cancel) {
  const MovieTvError incomplete{Reason::MultipleParts};
  auto reply = media.request(server, origin, "/Videos/" + title.item.id + "/AdditionalParts?userId=" +
                             mediabrowser::encode(server.credentials.userId), cancel);
  if (auto* error = std::get_if<MovieTvError>(&reply)) return *error;
  const auto& result = std::get<json>(reply);
  const auto& parts = array(result, "Items");
  if (index(result, "TotalRecordCount") != count - 1 || parts.size() != size_t(count - 1)) return incomplete;
  auto& v = title.versions.front();
  auto& playback = title.playItems.emplace(v.id, title.item).first->second;
  std::set<std::string> ids{title.item.id}, sources{v.id};
  int bookmarks = playback.position > 0;
  for (const auto& part : parts) {
    const auto id = text(part, "Id");
    if (!key(id) || !ids.insert(id).second) return incomplete;
    const json* row = &part;
    json full;
    const auto& advertised = array(part, "MediaSources");
    if (advertised.size() > 1) return incomplete;
    if (advertised.empty() || array(advertised.front(), "MediaStreams").empty() ||
        text(advertised.front(), "Path").empty() || !number<double>(advertised.front(), "RunTimeTicks") ||
        text(part, "PlayAccess").empty() || text(member(part, "UserData"), "ItemId").empty()) {
      auto next = media.request(server, origin, media.detailPath + id, cancel);
      if (auto* error = std::get_if<MovieTvError>(&next)) return *error;
      full = std::get<json>(std::move(next));
      row = &full;
    }
    const auto& files = array(*row, "MediaSources");
    if (text(*row, "Id") != id || files.size() != 1 || !sources.insert(text(files.front(), "Id")).second ||
        (!advertised.empty() && text(advertised.front(), "Id") != text(files.front(), "Id")))
      return incomplete;
    if (!media.allowed(*row)) playback.playbackAllowed = false;
    const auto& user = member(*row, "UserData");
    const double local = number<double>(user, "PlaybackPositionTicks", -1) / 10000000;
    const auto begin = v.duration;
    if (!media.userMatches(user, id) || !addFile(media, v, files.front(), *row) ||
        local < 0 || local > v.parts.back().duration)
      return incomplete;
    if (local > 0) playback.position = ++bookmarks == 1 ? begin + local : title.item.position;
  }
  playback.duration = v.duration;
  return {};
}

std::optional<MovieTvError> readMedia(const Media& media, const MovieTvServer& server, const MovieTvOrigin& origin,
                                      const json& detail, MovieTvTitle& title, Cancel cancel) {
  const auto& sources = array(detail, "MediaSources");
  const int count = index(detail, "PartCount", 1);
  if (count < 1 || count > 64 || (count > 1 && sources.size() != 1)) return MovieTvError{Reason::MultipleParts};
  if (sources.size() > 1) {
    if (auto error = versions(media, server, origin, detail, title, cancel)) return error;
  } else if (!sources.empty()) {
    MovieTvVersion version;
    if (addVersion(media, server, title.item, version, sources.front(), detail))
      title.versions.push_back(std::move(version));
    if (count > 1 && !title.versions.empty()) {
      if (auto error = additional(media, server, origin, title, count, cancel)) return error;
    }
  }
  title.noDetails = title.versions.empty() && !sources.empty();
  if (!title.validPlayItems()) return MovieTvError{Reason::InvalidReply};
  return {};
}

}  // namespace

std::optional<MovieTvError> jellyfin::media(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const json& detail, MovieTvTitle& title, Cancel cancel) {
  const Media api{request, "/Items/", "Id", item,
                  [](const json& user, const std::string& id) { return text(user, "ItemId") == id; },
                  [](const json& row) { return text(row, "PlayAccess") == "Full"; },
                  [](const json&, const json& row, MovieTvPart& part) {
                    previewData(row, part);
                    return true;
                  }};
  return readMedia(api, server, origin, detail, title, cancel);
}

std::optional<MovieTvError> emby::media(const MovieTvServer& server, const MovieTvOrigin& origin,
                                       const json& detail, MovieTvTitle& title, Cancel cancel) {
  const Media api{request, "/Users/" + encode(server.credentials.userId) + "/Items/", "ItemId", item,
                  [](const json& user, const std::string& id) {
                    return !user.contains("ItemId") || text(user, "ItemId") == id;
                  },
                  [](const json& row) { return !flag(row, "Disabled"); },
                  [](const json& source, const json&, MovieTvPart& part) {
                    if (text(source, "ItemId") != part.id) return false;
                    previewData(source, part);
                    return true;
                  }};
  return readMedia(api, server, origin, detail, title, cancel);
}
