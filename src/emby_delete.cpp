// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "emby_client.h"

#include "emby_items.h"
#include "emby_login.h"

#include <algorithm>

namespace {

using namespace server_json;
using Error = MovieTvError;
using Reason = Error::Reason;
using Plan = MovieTvDeletePlan;
using Scope = Plan::Scope;

bool itemId(const std::string& id) {
  return !id.empty() && id.size() <= 20 && id.front() != '0' && id.find_first_not_of("0123456789") == id.npos;
}

bool matches(const MovieTvServer& server, const MovieTvDeleteTarget& target) {
  return server.enabled && server.service == embyClient().service().id && !server.id.empty() &&
         server.id == target.server && target.row == target.item && itemId(target.item) &&
         emby::key(target.version) && target.version != target.item;
}

std::string directory(const std::string& path) {
  const auto slash = path.find_last_of("/\\");
  if (slash == path.npos || slash + 1 == path.size()) return {};
  return path.substr(0, slash);
}

bool below(const std::string& path, const std::string& root) {
  return !root.empty() && path.size() > root.size() && path.compare(0, root.size(), root) == 0 &&
         (path[root.size()] == '/' || path[root.size()] == '\\');
}

// Paths are server paths. Never resolve them on the player's filesystem.
bool localFile(const std::string& path) {
  if (path.size() < 4 || path.size() > 4096) return false;
  if (path.front() == '/') {
    if (path[1] == '/' || path.find('\\') != path.npos) return false;
  } else {
    const bool drive = (path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z');
    if (!drive || path[1] != ':' || path[2] != '\\' || path.find('/') != path.npos) return false;
  }
  const auto dot = path.rfind('.');
  if (dot == path.npos || dot <= path.find_last_of("/\\") + 1 || dot + 1 == path.size()) return false;
  auto ext = path.substr(dot);
  for (auto& c : ext)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  return ext != ".strm" && ext != ".lnk";
}

// Only disclose files reported by the server. A season directory also
// contains other episodes, whose matching prefixes can be very similar.
bool companion(Plan& plan, const std::string& path) {
  if (path == plan.video || plan.sidecars.size() >= 128) return false;
  if (plan.scope == Scope::PossibleFolder) {
    if (!below(path, plan.folder)) return false;
  } else {
    const auto stem = plan.video.rfind('.');
    if (directory(path) != directory(plan.video) || path.size() <= stem + 1 ||
        path.compare(0, stem, plan.video, 0, stem) != 0 ||
        (path[stem] != '.' && path[stem] != '-')) return false;
  }
  plan.sidecars.push_back(path);
  return true;
}

bool describe(const MovieTvServer& server, const json& row, Plan& plan) {
  if (!flag(row, "CanDelete")) return false;
  const auto id = text(row, "Id");
  const auto parent = text(row, "ParentId");
  const auto& sources = array(row, "MediaSources");
  const auto& user = member(row, "UserData");
  if (!itemId(id) || !itemId(parent) || parent == id ||
      text(row, "ServerId") != server.machineId || (user.contains("ItemId") && text(user, "ItemId") != id) ||
      !row.contains("IsFolder") || row["IsFolder"] != false || text(row, "MediaType") != "Video" ||
      (row.contains("Disabled") && row["Disabled"] != false) || row.contains("ExtraType") ||
      (row.contains("IsPlaceHolder") && row["IsPlaceHolder"] != false) ||
      (row.contains("MediaSourceCount") && row["MediaSourceCount"] != 1) ||
      (row.contains("SpecialFeatureCount") && row["SpecialFeatureCount"] != 0) ||
      (row.contains("LocalTrailerCount") && row["LocalTrailerCount"] != 0) ||
      (row.contains("LocationType") && text(row, "LocationType") != "FileSystem") ||
      !row.contains("PartCount") || !row["PartCount"].is_number_integer() || row["PartCount"] != 1 ||
      sources.size() != 1 || text(row, "Etag").empty() || text(row, "DateModified").empty()) return false;

  // Emby publishes two distinct identities. Even an alternate's own
  // detail includes the entire group, and a split can have one source.
  const auto& source = sources.front();
  plan.part = text(source, "ItemId");
  plan.version = text(source, "Id");
  plan.video = text(source, "Path");
  const auto bytes = source.find("Size");
  if (plan.part != id || !emby::key(plan.version) || plan.version == id ||
      !localFile(plan.video) || plan.video != text(row, "Path") || text(source, "Type") != "Default" ||
      text(source, "Protocol") != "File" || !source.contains("IsRemote") || source["IsRemote"] != false ||
      (source.contains("RequiresOpening") && source["RequiresOpening"] != false) ||
      (source.contains("IsInfiniteStream") && source["IsInfiniteStream"] != false) ||
      bytes == source.end() || !bytes->is_number_integer() ||
      *bytes <= 0 || bytes->get<uint64_t>() > INT64_MAX || (row.contains("Size") && row["Size"] != *bytes))
    return false;
  plan.bytes = bytes->get<uint64_t>();
  auto parsed = emby::item(row);
  auto* item = std::get_if<MovieTvItem>(&parsed);
  if (!item) return false;
  if (item->type == MovieTvItem::Type::Movie) {
    plan.scope = Scope::PossibleFolder;
    plan.folder = directory(plan.video);
    if (directory(plan.folder).empty()) return false;
  } else if (item->type == MovieTvItem::Type::Episode) {
    if (!itemId(item->showId) || !itemId(item->seasonId) || item->showTitle.empty() ||
        item->showId == id || item->seasonId == id || item->showId == item->seasonId ||
        !row.contains("IndexNumber") || !row["IndexNumber"].is_number_integer() || item->episode <= 0 ||
        !row.contains("ParentIndexNumber") || !row["ParentIndexNumber"].is_number_integer() ||
        row["ParentIndexNumber"] != item->season || row["IndexNumber"] != item->episode ||
        (row.contains("IndexNumberEnd") && row["IndexNumberEnd"] != item->episode)) return false;
    plan.scope = Scope::MatchingSidecars;
  } else return false;
  plan.item = std::move(*item);
  plan.item.section = server.machineId;
  bool video = false;
  for (const auto& stream : array(source, "MediaStreams")) {
    if (!stream.contains("IsExternal") || !stream["IsExternal"].is_boolean()) return false;
    if (flag(stream, "IsExternal")) {
      if (flag(stream, "IsExternalUrl") || !companion(plan, text(stream, "Path"))) return false;
    } else if (text(stream, "Type") == "Video") video = true;
  }
  return video;
}

struct Library {
  std::string id, guid, root;
};

// The view and its ancestor have a numeric ID. The dashboard's delete
// checkbox uses the library GUID, not that ID or the physical folder ID.
std::optional<Library> libraryFor(const MovieTvHome& home, const Plan& plan, const json& folders,
                                  const json& ancestors) {
  if (!ancestors.is_array() || ancestors.empty()) return {};
  const bool movie = plan.scope == Scope::PossibleFolder;
  Library library;
  const auto& rows = array(folders, "Items");
  for (const auto& row : rows) {
    if (row.contains("Locations") && !row["Locations"].is_array()) return {};
    for (const auto& location : array(row, "Locations")) {
      if (!location.is_string()) return {};
      auto root = location.get<std::string>();
      while (!root.empty() && (root.back() == '/' || root.back() == '\\')) root.pop_back();
      if (root.empty()) return {};
      if (movie && (root == plan.folder || below(root, plan.folder))) return {};
      if (!below(plan.video, root)) continue;
      if (!library.id.empty() || text(row, "CollectionType") != (movie ? "movies" : "tvshows") ||
          (movie && !below(plan.folder, root))) return {};
      library = {text(row, "ItemId"), text(row, "Guid"), root};
      if (!itemId(library.id) || library.guid.size() != 32 ||
          library.guid.find_first_not_of("0123456789abcdefABCDEF") != library.guid.npos ||
          library.guid.find_first_not_of('0') == library.guid.npos) return {};
    }
  }
  if (library.id.empty() || library.id == plan.item.id) return {};
  const auto same = [&](const json& row) {
    return text(row, "ItemId") == library.id || text(row, "Guid") == library.guid;
  };
  bool found = false;
  for (const auto& row : ancestors) {
    const auto id = text(row, "Id");
    if (!emby::key(id) || id == plan.item.id ||
        (row.contains("ServerId") && text(row, "ServerId") != plan.item.section)) return {};
    if (id == library.id) {
      if (found) return {};
      found = true;
    } else if (text(row, "Type") == "CollectionFolder") return {};
  }
  using Kind = MovieTvLibrary::Type;
  const auto visible = [&](const auto& lib) {
    return lib.id == library.id && lib.type == (movie ? Kind::Movies : Kind::Shows);
  };
  if (!found || std::count_if(rows.begin(), rows.end(), same) != 1 ||
      std::count_if(home.libraries.begin(), home.libraries.end(), visible) != 1) return {};
  return library;
}

bool granted(const json& policy, const Library& library) {
  if (flag(policy, "EnableContentDeletion")) return true;
  if (!policy.contains("EnableContentDeletion") || policy["EnableContentDeletion"] != false) return false;
  const auto& grants = array(policy, "EnableContentDeletionFromFolders");
  return std::all_of(grants.begin(), grants.end(), [](const json& id) { return id.is_string(); }) &&
         std::count(grants.begin(), grants.end(), library.guid) == 1;
}

bool movieFolder(const json& row, const Plan& plan, const std::string& parent) {
  return text(row, "Id") == parent && text(row, "Type") == "Folder" && flag(row, "IsFolder") &&
         text(row, "ServerId") == plan.item.section && text(row, "Path") == plan.folder;
}

// Emby's recursive result includes the folder itself. Allow only that
// ancestor and the selected movie. Alternate cuts can collapse to one
// list row, so describe() checks the sources on the exact detail first.
bool dedicated(const json& children, const Plan& plan, const std::string& parent) {
  const auto& rows = array(children, "Items");
  const auto total = children.find("TotalRecordCount");
  if (rows.size() != 2 || total == children.end() || !total->is_number_integer() || *total != 2) return false;
  const auto folder = text(rows.front(), "Id") == parent ? 0 : 1;
  const auto& movie = rows[1 - folder];
  return movieFolder(rows[folder], plan, parent) && text(movie, "ParentId") == parent &&
         text(movie, "ServerId") == plan.item.section && text(movie, "Type") == "Movie" &&
         movie.contains("IsFolder") && movie["IsFolder"] == false &&
         text(movie, "Id") == plan.item.id && text(movie, "Path") == plan.video;
}

}  // namespace

bool emby::canDelete(const MovieTvServer& server, const json& detail) {
  Plan plan;
  return server.enabled && identifier(server.machineId) && identifier(server.credentials.userId) &&
         describe(server, detail, plan);
}

MovieTvResult<Plan> EmbyClient::prepareDelete(const MovieTvServer& server, const MovieTvOrigin& origin,
                                              const MovieTvHome& home, const MovieTvDeleteTarget& target,
                                              Cancel cancel) const {
  if (cancel || !matches(server, target) || !emby::authorizedOrigin(server, origin))
    return Error{Reason::DeleteDenied};
  auto checked = server;
  if (auto error = emby::identify(checked, cancel)) return *error;
  const auto viewer = "/Users/" + server.credentials.userId;
  const auto get = [&](const std::string& path) {
    return emby::request.deletionRequest(server, origin, viewer, path, cancel);
  };
  auto me = get(viewer);
  if (auto* error = std::get_if<Error>(&me)) return *error;
  const auto& user = std::get<json>(me);
  const auto& policy = member(user, "Policy");
  if (text(user, "Id") != server.credentials.userId || text(user, "ServerId") != server.machineId ||
      !policy.contains("IsDisabled") || policy["IsDisabled"] != false) return Error{Reason::DeleteDenied};

  const auto path = "/Items/" + target.item;
  auto detail = get(viewer + path);
  if (auto* error = std::get_if<Error>(&detail)) return *error;
  const auto& row = std::get<json>(detail);
  if (!flag(row, "CanDelete")) return Error{Reason::DeleteDenied};
  Plan plan;
  if (!describe(server, row, plan) || plan.part != target.item || plan.version != target.version)
    return Error{Reason::DeleteChanged};
  auto folders = get("/Library/VirtualFolders/Query");
  if (auto* error = std::get_if<Error>(&folders)) return *error;
  auto parents = get(path + "/Ancestors?UserId=" + server.credentials.userId);
  if (auto* error = std::get_if<Error>(&parents)) return *error;
  const auto library = libraryFor(home, plan, std::get<json>(folders), std::get<json>(parents));
  if (!library || !granted(policy, *library)) return Error{Reason::DeleteDenied};
  const auto parent = text(row, "ParentId");
  const bool movie = plan.scope == Scope::PossibleFolder;
  if (movie) {
    if (parent == library->id || !movieFolder(std::get<json>(parents).front(), plan, parent))
      return Error{Reason::DeleteChanged};
    auto children = get(viewer + "/Items?ParentId=" + parent +
                        "&Recursive=true&GroupItemsIntoCollections=false&Fields=Path,ParentId&Limit=3");
    if (auto* error = std::get_if<Error>(&children)) return *error;
    if (!dedicated(std::get<json>(children), plan, parent)) return Error{Reason::DeleteChanged};
  }
  auto images = get(path + "/Images");
  if (auto* error = std::get_if<Error>(&images)) return *error;
  const auto& art = std::get<json>(images);
  if (!art.is_array()) return Error{Reason::DeleteChanged};
  const auto folder = directory(plan.video);
  for (const auto& image : art) {
    if (!image.is_object()) return Error{Reason::DeleteChanged};
    const auto file = text(image, "Path");
    // Ignore server cache paths outside the media directory.
    if (below(file, folder) && !companion(plan, file)) return Error{Reason::DeleteChanged};
  }

  // On Emby the episode preview lists the video alone, even when its
  // local subtitles and thumbnail will go with it. Never promise Files.
  auto info = get(path + "/DeleteInfo");
  if (auto* error = std::get_if<Error>(&info)) return *error;
  const auto& paths = array(std::get<json>(info), "Paths");
  if (paths.size() != 1 || paths.front() != (movie ? plan.folder : plan.video)) return Error{Reason::DeleteChanged};
  const auto& source = array(row, "MediaSources").front();
  plan.revision = json::array({server.machineId, server.credentials.userId, library->id, library->guid,
                               library->root, parent, plan.part, plan.version, flag(policy, "EnableContentDeletion"),
                               text(row, "Etag"), text(row, "DateModified"), text(source, "ETag"), paths}).dump();
  return plan;
}

std::optional<Error> EmbyClient::deleteItem(const MovieTvServer& server, const MovieTvOrigin& origin,
                                            const MovieTvDeleteTarget& target, Cancel cancel) const {
  if (cancel || !matches(server, target)) return Error{Reason::DeleteDenied};
  auto reply = emby::request.deletionRequest(server, origin, "/Users/" + server.credentials.userId,
                                              "/Items/" + target.item, cancel, emby::Method::Delete);
  if (auto* error = std::get_if<Error>(&reply)) return *error;
  return {};
}
