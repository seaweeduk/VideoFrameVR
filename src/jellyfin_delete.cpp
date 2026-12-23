#include "jellyfin_client.h"

#include "jellyfin_items.h"
#include "jellyfin_login.h"

#include <algorithm>

namespace {

using namespace server_json;
using Reason = MovieTvError::Reason;
using Error = MovieTvError;
using Plan = MovieTvDeletePlan;
using Cancel = MovieTvBrowse::Cancel;
using Type = MovieTvItem::Type;

bool guid(const std::string& id) {
  return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == id.npos &&
         id.find_first_not_of('0') != id.npos;
}

bool targetMatches(const MovieTvServer& server, const MovieTvDeleteTarget& target) {
  return server.enabled && server.service == jellyfinClient().service().id && !server.id.empty() &&
         server.id == target.server &&
         guid(server.machineId) && guid(server.credentials.userId) && guid(target.item) &&
         target.row == target.item && target.version == target.item;
}

bool countOrAbsent(const json& row, const char* field, int expected) {
  const auto it = row.find(field);
  return it == row.end() || (it->is_number_integer() && *it == expected);
}

std::string directory(const std::string& path) {
  const auto slash = path.find_last_of("/\\");
  if (slash == path.npos || slash + 1 == path.size()) return {};
  return path.substr(0, slash);
}

bool disabledOrAbsent(const json& row, const char* field) {
  return !row.contains(field) || row[field] == false;
}

// These are the companions the viewer can see, not a directory listing.
// Jellyfin can also remove unlisted files matching the episode's stem.
bool describeFiles(Plan& plan, const json& source) {
  const auto& path = plan.video;
  const auto folder = directory(path);
  if (folder.empty() || path.size() > 4096) return false;
  const bool drive = path.size() > 3 && path[1] == ':' && path[2] == '\\' &&
                     ((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z'));
  if (drive ? path.find('/') != path.npos : path.front() != '/' || path[1] == '/' || path.find('\\') != path.npos)
    return false;
  const auto dot = path.rfind('.');
  if (dot == path.npos || dot <= folder.size() + 1 || dot + 1 == path.size()) return false;
  auto extension = path.substr(dot);
  for (auto& c : extension)
    if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
  if (extension == ".strm" || extension == ".lnk") return false;
  if (plan.scope == Plan::Scope::PossibleFolder) {
    plan.folder = folder;
    const auto parent = directory(folder);
    if (parent.empty() || (drive && parent.size() <= 2)) return false;
  }
  const auto& streams = array(source, "MediaStreams");
  if (streams.empty()) return false;
  for (const auto& stream : streams) {
    if (!stream.contains("IsExternal") || !stream["IsExternal"].is_boolean()) return false;
    if (!flag(stream, "IsExternal")) continue;
    auto file = text(stream, "Path");
    if (file == path || directory(file) != folder || plan.sidecars.size() >= 128) return false;
    if (plan.scope == Plan::Scope::MatchingSidecars && file.compare(0, dot, path, 0, dot) != 0) return false;
    plan.sidecars.push_back(std::move(file));
  }
  return true;
}

// A split may have just one source. Conversely, even the secondary
// item's own detail can grant CanDelete for a whole multi-version movie.
bool describe(const MovieTvServer& server, const json& row, Plan& plan) {
  if (!flag(row, "CanDelete") || text(row, "ServerId") != server.machineId ||
      !row.contains("IsFolder") || row["IsFolder"] != false || text(row, "LocationType") != "FileSystem" ||
      text(row, "VideoType") != "VideoFile" || row.contains("SourceType") || row.contains("ExtraType") ||
      !disabledOrAbsent(row, "IsPlaceHolder") || !countOrAbsent(row, "PartCount", 1) ||
      !countOrAbsent(row, "MediaSourceCount", 1) || !countOrAbsent(row, "SpecialFeatureCount", 0) ||
      !countOrAbsent(row, "LocalTrailerCount", 0)) return false;
  const auto id = text(row, "Id");
  const auto parent = text(row, "ParentId");
  const auto& sources = array(row, "MediaSources");
  if (!guid(id) || !guid(parent) || parent == id || text(member(row, "UserData"), "ItemId") != id ||
      sources.size() != 1) return false;
  const auto& source = sources.front();
  plan.video = text(row, "Path");
  const auto size = source.find("Size");
  if (text(source, "Id") != id || text(source, "Path") != plan.video ||
      text(source, "Type") != "Default" || text(source, "Protocol") != "File" ||
      text(source, "VideoType") != "VideoFile" || !source.contains("IsRemote") || source["IsRemote"] != false ||
      !disabledOrAbsent(source, "RequiresOpening") || !disabledOrAbsent(source, "IsInfiniteStream") ||
      size == source.end() || !size->is_number_integer() ||
      *size <= 0 || size->get<uint64_t>() > INT64_MAX ||
      text(row, "Etag").empty() || text(source, "ETag").empty()) return false;

  auto parsed = jellyfin::item(row);
  auto* item = std::get_if<MovieTvItem>(&parsed);
  if (!item) return false;
  if (item->type == Type::Movie) {
    plan.scope = Plan::Scope::PossibleFolder;
  } else if (item->type == Type::Episode) {
    if (!guid(item->showId) || item->showTitle.empty() || item->seasonId != parent ||
        item->showId == parent || item->showId == id || item->episode <= 0 ||
        !row.contains("ParentIndexNumber") || !countOrAbsent(row, "ParentIndexNumber", item->season) ||
        !countOrAbsent(row, "IndexNumber", item->episode) ||
        !countOrAbsent(row, "IndexNumberEnd", item->episode)) return false;
    plan.scope = Plan::Scope::MatchingSidecars;
  } else return false;
  plan.item = std::move(*item);
  plan.item.section = server.machineId;
  plan.version = plan.part = id;
  plan.bytes = size->get<uint64_t>();
  return describeFiles(plan, source);
}

// Policy entries are GUIDs, sometimes stored with separators. Invalid
// lists cannot prove either inclusion or exclusion.
std::optional<bool> listed(const json& policy, const char* field, const std::string& library) {
  const auto entries = policy.find(field);
  if (entries == policy.end() || !entries->is_array()) return {};
  bool found = false;
  for (const auto& entry : *entries) {
    if (!entry.is_string()) return {};
    auto id = entry.get<std::string>();
    if (id.size() == 36 && id[8] == '-' && id[13] == '-' && id[18] == '-' && id[23] == '-')
      id.erase(std::remove(id.begin(), id.end(), '-'), id.end());
    for (auto& c : id)
      if (c >= 'A' && c <= 'F') c += 'a' - 'A';
    if (!guid(id)) return {};
    if (id == library) found = true;
  }
  return found;
}

bool permitted(const json& policy, const std::string& library) {
  return policy.contains("IsDisabled") && policy["IsDisabled"] == false &&
         listed(policy, "BlockedMediaFolders", library) == false &&
         (flag(policy, "EnableAllFolders") || listed(policy, "EnabledFolders", library) == true) &&
         (flag(policy, "EnableContentDeletion") || listed(policy, "EnableContentDeletionFromFolders", library) == true);
}

// Ancestors translates the top physical folder to a collection. Use
// that ID for grants, never as proof of the directory that could go.
std::string collection(const MovieTvHome& home, const Plan& plan, const std::string& parent,
                       const json& ancestors) {
  if (!ancestors.is_array() || ancestors.empty()) return {};
  const bool movie = plan.item.type == Type::Movie;
  const auto& first = ancestors.front();
  if (movie && text(first, "Type") != "CollectionFolder" && text(first, "Id") != parent) return {};
  using Library = MovieTvLibrary::Type;
  std::string library;
  bool series = false;
  for (const auto& row : ancestors) {
    const auto type = text(row, "Type");
    const auto id = text(row, "Id");
    if (!library.empty()) {
      if (type == "CollectionFolder" || type == "Season" || type == "Series") return {};
      continue;
    }
    if (!guid(id) || id == plan.item.id || text(row, "ServerId") != plan.item.section || !flag(row, "IsFolder"))
      return {};
    if (type == "Series") {
      if (movie || series || id != plan.item.showId) return {};
      series = true;
    } else if (type == "Season") {
      if (movie || series || id != plan.item.seasonId) return {};
    } else if (type == "CollectionFolder") {
      if (id == parent || text(row, "CollectionType") != (movie ? "movies" : "tvshows")) return {};
      library = id;
    } else if (type != "Folder") return {};
  }
  if (library.empty() || (!movie && !series)) return {};
  const auto matches = [&](const auto& lib) {
    return lib.id == library && lib.type == (movie ? Library::Movies : Library::Shows);
  };
  if (std::count_if(home.libraries.begin(), home.libraries.end(), matches) != 1) return {};
  return library;
}

// A 401 from the item endpoint can mean that the viewer lost permission.
// Only an authentication failure on the viewer endpoint means sign in again.
MovieTvResult<json> checkedRequest(const MovieTvServer& server, const MovieTvOrigin& origin,
                                   const std::string& path, Cancel cancel,
                                   jellyfin::Method method = jellyfin::Method::Get) {
  auto reply = jellyfin::deletionRequest(server, origin, path, cancel, method);
  const auto* error = std::get_if<Error>(&reply);
  if (!error || error->reason != Reason::Refused) return reply;
  auto me = jellyfin::deletionRequest(server, origin, "/Users/Me", cancel);
  if (const auto* user = std::get_if<json>(&me)) {
    if (text(*user, "ServerId") == server.machineId && text(*user, "Id") == server.credentials.userId)
      return Error{Reason::DeleteDenied};
  } else if (std::get<Error>(me).reason == Reason::Refused) return Error{Reason::Refused};
  return Error{method == jellyfin::Method::Delete ? Reason::DeleteUnknown : Reason::Unreachable};
}

}  // namespace

bool jellyfin::canDelete(const MovieTvServer& server, const json& detail) {
  Plan plan;
  return server.enabled && guid(server.machineId) && guid(server.credentials.userId) && describe(server, detail, plan);
}

MovieTvResult<Plan> JellyfinClient::prepareDelete(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                  const MovieTvHome& home, const MovieTvDeleteTarget& target,
                                                  Cancel cancel) const {
  if (cancel || !targetMatches(server, target) || !jellyfin::authorizedOrigin(server, origin))
    return Error{Reason::DeleteDenied};
  auto checked = server;
  if (auto error = jellyfin::identify(checked, cancel)) return *error;
  auto me = jellyfin::deletionRequest(server, origin, "/Users/Me", cancel);
  if (const auto* error = std::get_if<Error>(&me)) return *error;
  const auto& user = std::get<json>(me);
  if (text(user, "ServerId") != server.machineId || text(user, "Id") != server.credentials.userId)
    return Error{Reason::DeleteDenied};

  const auto path = "/Items/" + target.item;
  auto reply = checkedRequest(server, origin, path, cancel);
  if (const auto* error = std::get_if<Error>(&reply)) return *error;
  const auto& row = std::get<json>(reply);
  if (!flag(row, "CanDelete")) return Error{Reason::DeleteDenied};
  Plan plan;
  if (text(row, "Id") != target.item || !describe(server, row, plan)) return Error{Reason::DeleteChanged};
  auto parents = checkedRequest(server, origin, path + "/Ancestors", cancel);
  if (const auto* error = std::get_if<Error>(&parents)) return *error;
  const auto parent = text(row, "ParentId");
  const auto library = collection(home, plan, parent, std::get<json>(parents));
  const auto& policy = member(user, "Policy");
  if (library.empty() || !permitted(policy, library)) return Error{Reason::DeleteDenied};
  if (plan.scope == Plan::Scope::PossibleFolder) {
    auto folder = checkedRequest(server, origin, "/Items/" + parent, cancel);
    if (const auto* error = std::get_if<Error>(&folder)) return *error;
    const auto& physical = std::get<json>(folder);
    if (text(physical, "Id") != parent || text(physical, "ServerId") != server.machineId ||
        text(physical, "Type") != "Folder" || !flag(physical, "IsFolder") ||
        text(physical, "Path") != directory(plan.folder)) return Error{Reason::DeleteChanged};
  }
  plan.revision = json::array({server.machineId, server.credentials.userId, library, parent, plan.part,
                               plan.scope == Plan::Scope::PossibleFolder,
                               flag(policy, "EnableContentDeletion"), text(row, "Etag"),
                               text(array(row, "MediaSources").front(), "ETag")}).dump();
  return plan;
}

std::optional<Error> JellyfinClient::deleteItem(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                const MovieTvDeleteTarget& target, Cancel cancel) const {
  if (cancel || !targetMatches(server, target)) return Error{Reason::DeleteDenied};
  auto reply = checkedRequest(server, origin, "/Items/" + target.item, cancel, jellyfin::Method::Delete);
  if (const auto* error = std::get_if<Error>(&reply)) return *error;
  return {};
}
