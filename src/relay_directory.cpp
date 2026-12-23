#include "relay_directory.h"

#include "deovr_json.h"

#include <set>
#include <type_traits>

namespace relay {
namespace {

using nlohmann::json;

std::string field(const json& j, const char* key, size_t limit = 2000) {
  auto s = deovr::text(j, key);
  if (s.size() > limit || s.find('\0') != std::string::npos) return {};
  return s;
}

template<class T>
std::vector<T> choices(const json& object, const char* key, size_t limit) {
  std::vector<T> out;
  const auto array = object.find(key);
  if (array == object.end() || !array->is_array()) return out;
  std::set<std::string> ids;
  for (const auto& entry : *array) {
    T item;
    item.id = field(entry, "id", 256);
    item.name = field(entry, "name");
    if (item.name.empty() || (item.id.empty() && (!entry.contains("id") || entry["id"] != "")) ||
        !ids.insert(item.id).second) continue;
    if constexpr (std::is_same_v<T, Source>) {
      item.sections = choices<Section>(entry, "sections", 32);
      if (item.id.empty() || item.sections.empty()) continue;
    } else if constexpr (std::is_same_v<T, Section>) {
      if (item.id.empty()) continue;
      item.categories = field(entry, "kind") == "categories";
      item.orders = choices<Choice>(entry, "orders", 32);
    }
    out.push_back(std::move(item));
    if (out.size() == limit) break;
  }
  return out;
}

std::string url(const json& j, const char* key) {
  auto s = field(j, key, 8192);
  return deovr::link(s) ? s : std::string();
}

std::optional<Card> card(const json& j) {
  Card c;
  c.id = field(j, "id", 512);
  c.title = field(j, "title");
  if (c.id.empty() || c.title.empty()) return {};
  const auto kind = field(j, "kind");
  if (kind == "video") {
    c.details = url(j, "details");
    if (c.details.empty()) return {};
    c.channel = field(j, "channel", 512);
    c.category = field(j, "category", 512);
    c.by = field(j, "by");
    c.avatar = url(j, "avatar");
    c.viewers = field(j, "viewers", 100);
    if (auto it = j.find("length"); it != j.end() && it->is_number()) {
      const double seconds = it->get<double>();
      if (seconds > 0 && seconds < 1e9) c.length = seconds;
    }
  } else if (kind == "channel") c.kind = Card::Kind::Channel;
  else if (kind == "category") c.kind = Card::Kind::Category;
  else return {};
  c.live = j.contains("live") && j["live"] == true;
  c.setup = j.contains("setup") && j["setup"] == true;
  c.picture = url(j, "picture");
  c.note = field(j, "note");
  c.group = field(j, "group");
  return c;
}

}  // namespace

std::optional<Directory> readDirectory(std::string_view body) {
  if (body.size() > kPageBytes) return {};
  const auto doc = deovr::parse(body, 16);
  const auto& data = deovr::ours(doc);
  if (!data.contains("sources") || !data["sources"].is_array()) return {};
  Directory directory;
  if (auto it = data.find("revision"); it != data.end() && it->is_number_unsigned())
    directory.revision = it->get<uint64_t>();
  directory.sources = choices<Source>(data, "sources", 16);
  if (directory.sources.empty() && !data["sources"].empty()) return {};
  return directory;
}

std::string browseRequest(const Source& source, const Section& section, const Destination& to,
                          const std::string& cursor, const std::vector<std::string>& recent) {
  using Kind = Destination::Kind;
  const char* kind = to.kind == Kind::Channel ? "channel" : to.kind == Kind::Category ? "category"
                     : to.kind == Kind::Search ? "search" : "root";
  json j = {{"source", source.id}, {"section", section.id}, {"kind", kind}, {"id", to.id},
            {"query", to.query}, {"order", to.order}, {"language", to.language}, {"cursor", cursor}};
  if (section.categories && to.kind == Kind::Root) j["recent"] = recent;
  return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

Page readPage(std::string_view body) {
  if (body.size() > kPageBytes) return {};
  const auto j = deovr::parse(body, 16);
  const auto items = j.find("items");
  if (items == j.end() || !items->is_array() || items->size() > 100) return {};
  Page page;
  const auto state = field(j, "state");
  if (state == "ready") page.state = Page::State::Ready;
  else if (state == "loading") page.state = Page::State::Loading;
  else if (state == "needs") page.state = Page::State::Needs;
  page.message = field(j, "message");
  page.empty = field(j, "empty");
  page.next = field(j, "next", 16384);
  page.languages = choices<Choice>(j, "languages", 64);
  for (const auto& item : *items)
    if (auto c = card(item)) page.items.push_back(std::move(*c));
  if (!items->empty() && page.items.empty()) return {};
  return page;
}

}  // namespace relay
