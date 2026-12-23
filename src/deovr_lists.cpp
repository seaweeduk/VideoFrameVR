#include "deovr_lists.h"

#include "deovr_json.h"

#include <cmath>
#include <set>

namespace deovr {

namespace {

using nlohmann::json;

constexpr size_t kMaxBytes = 8u << 20;
constexpr int kMaxDepth = 32;
constexpr size_t kMaxLists = 64, kMaxItems = 500;
constexpr size_t kMaxText = 2000;

// At most kMaxText bytes, cut where a character starts.
std::string clipped(std::string s) {
  if (s.size() <= kMaxText) return s;
  size_t end = kMaxText;
  while (end > 0 && (static_cast<unsigned char>(s[end]) & 0xC0) == 0x80) --end;
  s.resize(end);
  return s;
}

std::string field(const json& object, const char* key) { return clipped(text(object, key)); }

// `id`, or `id#2`, `id#3` … if it is taken.
std::string unique(std::string id, std::set<std::string>& taken) {
  if (taken.insert(id).second) return id;
  for (int n = 2;; ++n)
    if (std::string again = id + "#" + std::to_string(n); taken.insert(again).second) return again;
}

Item readItem(const json& row) {
  Item item;
  const json& own = ours(row);
  item.title = field(row, "title");
  item.by = field(own, "by");
  item.note = field(own, "note");
  if (std::string picture = text(row, "thumbnailUrl"); link(picture)) item.picture = std::move(picture);
  if (std::string address = text(row, "video_url"); link(address)) item.details = std::move(address);
  if (item.details.empty() && (row.contains("path") || row.contains("encodings")))
    item.own = row.dump(-1, ' ', false, json::error_handler_t::replace);
  if (const auto length = row.find("videoLength"); length != row.end() && length->is_number()) {
    const double seconds = length->get<double>();
    if (std::isfinite(seconds) && seconds > 0) item.length = seconds;
  }
  item.live = live(row);
  item.id = field(own, "id");
  if (item.id.empty()) item.id = clipped(!item.details.empty() ? item.details : text(row, "path"));
  if (item.id.empty()) {
    // An inline encoding has no video_url or path. Use its own source so
    // two such cards at the same position in different lists stay distinct.
    const auto encodings = row.find("encodings");
    if (encodings != row.end() && encodings->is_array())
      for (const json& encoding : *encodings) {
        item.id = clipped(bestVideoSource(encoding));
        if (!item.id.empty()) break;
      }
  }
  return item;
}

List readList(const json& scene) {
  List list;
  const json& own = ours(scene);
  list.name = field(scene, "name");
  list.id = field(own, "id");
  if (list.id.empty()) list.id = list.name;
  list.empty = field(own, "empty");
  const std::string state = text(own, "state");
  if (state == "loading") list.state = List::State::Loading;
  else if (state == "needs") list.state = List::State::Needs;
  else if (state == "failed") list.state = List::State::Failed;
  if (list.state == List::State::Needs || list.state == List::State::Failed) list.message = field(own, "message");
  const auto rows = scene.find("list");
  if (rows == scene.end() || !rows->is_array()) return list;
  std::set<std::string> ids;
  for (const json& row : *rows) {
    if (list.items.size() >= kMaxItems) break;
    if (!row.is_object()) continue;
    Item item = readItem(row);
    // A row with no id of its own and no address: its place in the list.
    if (item.id.empty()) item.id = "#" + std::to_string(list.items.size() + 1);
    item.id = unique(std::move(item.id), ids);
    list.items.push_back(std::move(item));
  }
  return list;
}

}  // namespace

std::optional<Lists> readLists(std::string_view body) {
  if (body.size() > kMaxBytes) return std::nullopt;
  const json scene = parse(body, kMaxDepth);
  if (!scene.is_object()) return std::nullopt;
  const auto scenes = scene.find("scenes");
  if (scenes == scene.end() || !scenes->is_array()) return std::nullopt;
  Lists lists;
  if (const auto revision = ours(scene).find("revision");
      revision != ours(scene).end() && revision->is_number_unsigned())
    lists.revision = revision->get<uint64_t>();
  std::set<std::string> ids;
  for (const json& s : *scenes) {
    if (lists.lists.size() >= kMaxLists) break;
    if (!s.is_object()) continue;
    List list = readList(s);
    list.id = unique(std::move(list.id), ids);
    lists.lists.push_back(std::move(list));
  }
  return lists;
}

}  // namespace deovr
