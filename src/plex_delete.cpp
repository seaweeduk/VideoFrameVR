// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "plex_delete.h"

#include "plex_connections.h"
#include "plex_direct.h"
#include "plex_home.h"

#include <algorithm>
#include <string_view>

namespace plex {
namespace {

using server_json::array;
using server_json::flag;
using server_json::json;
using server_json::text;
using Type = MovieTvItem::Type;
using Library = MovieTvLibrary::Type;
using Reason = MovieTvError::Reason;

// The metadata endpoint accepts lists. Only canonical single IDs belong
// in either position of a destructive request.
bool numeric(std::string_view s) {
  return !s.empty() && s.front() != '0' && s.size() <= 19 &&
         s.find_first_not_of("0123456789") == s.npos && (s.size() < 19 || s <= "9223372036854775807");
}

bool localFile(std::string_view s) {
  if (s.empty() || s.size() > 4096 ||
      std::any_of(s.begin(), s.end(), [](unsigned char c) { return c < 32 || c == 127; })) return false;
  const bool drive = s.size() > 3 && s[1] == ':' &&
                     ((s[0] >= 'A' && s[0] <= 'Z') || (s[0] >= 'a' && s[0] <= 'z'));
  if (drive) s.remove_prefix(2);
  const char sep = s.front();
  if ((sep != '/' && !(drive && sep == '\\')) || s.find(sep, 1) == s.npos) return false;
  if (s.find(sep == '/' ? '\\' : '/') != s.npos || s.find(':') != s.npos) return false;
  size_t end = 0;
  do {
    s.remove_prefix(end + 1);
    end = s.find(sep);
    const auto name = s.substr(0, end);
    if (name.empty() || name == "." || name == "..") return false;
  } while (end != s.npos);
  return true;
}

bool single(const json& row) {
  if (row.contains("deletedAt") || row.contains("proxyType") ||
      (row.contains("allowMediaDeletion") && !flag(row, "allowMediaDeletion"))) return false;
  for (auto key : {"partCount", "PartCount", "mediaCount", "MediaCount"})
    if (row.contains(key) && id(row, key) != "1") return false;
  return true;
}

// Only an explicit external subtitle path is evidence. A stream key
// alone could be a downloaded track in the server's own metadata store.
bool tracks(const json& part, std::string_view video, json* subtitles) {
  const auto dir = video.substr(0, video.find_last_of("/\\") + 1);
  bool picture = false;
  unsigned count = 0;
  for (const auto& stream : array(part, "Stream")) {
    const auto type = stream.find("streamType");
    if (type == stream.end() || !type->is_number_unsigned()) return false;
    if (!stream.contains("file") && !stream.contains("key") && !flag(stream, "external")) {
      if (*type == 1) picture = true;
      continue;
    }
    const auto file = text(stream, "file");
    const auto sid = id(stream, "id");
    if (*type != 3 || ++count > 128 || !numeric(sid) || !localFile(file) || file == video ||
        std::string_view(file).substr(0, file.find_last_of("/\\") + 1) != dir ||
        file.size() <= 4 || file.compare(file.size() - 4, 4, ".srt") ||
        (stream.contains("key") && text(stream, "key") != "/library/streams/" + sid)) return false;
    if (subtitles) {
      if (subtitles->contains(sid)) return false;
      (*subtitles)[sid] = file;
    }
  }
  return picture;
}

// Require one unambiguous containing library, including when two
// libraries have overlapping locations. Never offer a directory.
std::string libraryRevision(const json& sections, const json& detail, const MovieTvDeletePlan& plan) {
  const auto& directories = array(sections, "Directory");
  if ((sections.contains("allowMediaDeletion") && !flag(sections, "allowMediaDeletion")) ||
      (sections.contains("size") && id(sections, "size") != std::to_string(directories.size()))) return {};
  std::string revision;
  bool seen = false;
  for (const auto& section : directories) {
    const bool selected = id(section, "key") == plan.item.section;
    const auto& locations = array(section, "Location");
    if (locations.empty()) return {};
    const auto uuid = text(section, "uuid");
    if (selected) {
      const auto agent = text(section, "agent");
      if (seen || uuid.empty() || agent.empty() || agent == "com.plexapp.agents.none" ||
          agent == "tv.plex.agents.none" ||
          text(section, "type") != (plan.item.type == Type::Movie ? "movie" : "show") ||
          (section.contains("allowMediaDeletion") && !flag(section, "allowMediaDeletion"))) return {};
      for (const auto* row : {&detail, &array(detail, "Metadata").front()})
        if (row->contains("librarySectionUUID") && text(*row, "librarySectionUUID") != uuid) return {};
      seen = true;
    }
    for (const auto& location : locations) {
      auto root = text(location, "path");
      if (root.empty()) return {};
      if (root.back() != '/' && root.back() != '\\') root += (root.find('\\') == root.npos ? '/' : '\\');
      if (plan.video.compare(0, root.size(), root)) continue;
      if (!selected || !revision.empty() || root == "/" || (root.size() == 3 && root[1] == ':')) return {};
      revision = json{uuid, root, text(section, "agent"), text(section, "scanner")}.dump();
    }
  }
  return revision;
}

bool eligible(const MovieTvHome& home, const MovieTvItem& item, const json& detail, json* subtitles) {
  const bool episode = item.type == Type::Episode;
  if ((!episode && item.type != Type::Movie) || !numeric(item.id) || !numeric(item.section) ||
      id(detail, "librarySectionID") != item.section || array(detail, "Metadata").size() != 1 ||
      !single(detail)) return false;
  const auto& row = array(detail, "Metadata").front();
  if (id(row, "librarySectionID") != item.section || text(row, "key") != "/library/metadata/" + item.id ||
      text(row, "guid").empty() || (detail.contains("size") && id(detail, "size") != "1") ||
      (row.contains("updatedAt") && !numeric(id(row, "updatedAt"))) ||
      !single(row) || row.contains("extraType") || array(row, "Media").size() != 1) return false;
  if (episode && (!numeric(item.seasonId) || !numeric(item.showId) || item.showTitle.empty() ||
                  item.season < 0 || item.episode <= 0 || !row.contains("parentIndex") ||
                  !row.at("parentIndex").is_number_unsigned() || row.at("parentIndex") != item.season ||
                  id(row, "index") != std::to_string(item.episode) ||
                  (row.contains("indexEnd") && id(row, "indexEnd") != id(row, "index")))) return false;
  const auto& media = array(row, "Media").front();
  if (!numeric(id(media, "id")) || !single(media) || array(media, "Part").size() != 1) return false;
  const auto& part = array(media, "Part").front();
  const auto size = part.find("size");
  const auto file = text(part, "file");
  const auto pid = id(part, "id");
  if (!numeric(pid) || !single(part) || !downloadPath(pid, text(part, "key")) ||
      size == part.end() || !size->is_number_unsigned() || !size->get<uint64_t>() ||
      size->get<uint64_t>() > INT64_MAX ||
      (part.contains("accessible") && !flag(part, "accessible")) ||
      (part.contains("exists") && !flag(part, "exists")) || !localFile(file) || !tracks(part, file, subtitles))
    return false;
  bool matched = false;
  for (const auto& lib : home.libraries) {
    if (lib.id != item.section) continue;
    if (matched || lib.type != (episode ? Library::Shows : Library::Movies)) return false;
    matched = true;
  }
  return matched;
}

}  // namespace

bool deleteTarget(const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvDeleteTarget& target) {
  return origin.ownerDeletion && !server.shared && !server.id.empty() && server.id == target.server &&
         !server.machineId.empty() && !server.credentials.userId.empty() && target.row == target.item &&
         numeric(target.item) && numeric(target.version);
}

bool canDelete(const MovieTvHome& home, const MovieTvItem& item, const json& detail) {
  return eligible(home, item, detail, nullptr);
}

MovieTvResult<MovieTvDeletePlan> deletePlan(const MovieTvHome& home, const MovieTvDeleteTarget& target,
                                            const json& sections, const json& detail) {
  const MovieTvError changed{Reason::DeleteChanged};
  const auto& rows = array(detail, "Metadata");
  if (rows.size() != 1) return changed;
  const auto& row = rows.front();
  auto item = card(row, home, id(detail, "librarySectionID"));
  auto subtitles = json::object();
  if (!item || item->id != target.item || !eligible(home, *item, detail, &subtitles)) return changed;
  const auto& media = array(row, "Media").front();
  const auto& part = array(media, "Part").front();
  MovieTvDeletePlan plan;
  plan.item = std::move(*item);
  plan.version = id(media, "id");
  plan.part = id(part, "id");
  plan.video = text(part, "file");
  plan.bytes = server_json::number<uint64_t>(part, "size");
  if (plan.version != target.version) return changed;
  for (const auto& path : subtitles) plan.otherFiles.push_back(path.get<std::string>());
  const auto library = libraryRevision(sections, detail, plan);
  if (library.empty()) return changed;
  plan.revision = digest(json{library, text(row, "guid"), id(row, "updatedAt"), text(media, "uuid"),
                              text(part, "key"), text(part, "hash"), subtitles}.dump());
  return plan;
}

bool singleEpisode(const MovieTvDeletePlan& plan, const json& children) {
  const auto& rows = array(children, "Metadata");
  if (rows.empty() || rows.size() > 256 || id(children, "totalSize") != std::to_string(rows.size()) ||
      (children.contains("librarySectionID") && id(children, "librarySectionID") != plan.item.section) ||
      (children.contains("offset") && children.at("offset") != 0)) return false;
  bool found = false;
  for (const auto& row : rows) {
    const auto key = id(row, "ratingKey");
    const bool selected = key == plan.item.id;
    const auto& versions = array(row, "Media");
    if (!numeric(key) || text(row, "type") != "episode" ||
        id(row, "parentRatingKey") != plan.item.seasonId ||
        (selected && id(row, "index") != std::to_string(plan.item.episode)) ||
        versions.empty() || (selected && (found || versions.size() != 1))) return false;
    for (const auto& media : versions) {
      const auto& parts = array(media, "Part");
      if (parts.empty() || (selected && parts.size() != 1) || (id(media, "id") == plan.version) != selected)
        return false;
      for (const auto& part : parts) {
        const auto file = text(part, "file");
        if (file.empty() || (file == plan.video) != selected || (id(part, "id") == plan.part) != selected)
          return false;
        if (selected || plan.otherFiles.empty()) continue;
        for (const auto& stream : array(part, "Stream")) {
          const auto path = text(stream, "file");
          if (std::find(plan.otherFiles.begin(), plan.otherFiles.end(), path) != plan.otherFiles.end()) return false;
        }
      }
    }
    found |= selected;
  }
  return found;
}

}  // namespace plex
