// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_directory.h"

#include "deovr_json.h"

#include <cairo.h>
#include <glib.h>

#include <algorithm>
#include <cstring>
#include <functional>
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

void readIcon(Source& source, const json& entry) {
  constexpr size_t maxBytes = 24 * 1024;
  const auto encoded = field(entry, "icon", maxBytes / 3 * 4);
  if (encoded.empty() || encoded.size() % 4) return;
  gsize size = 0;
  g_autofree auto* bytes = g_base64_decode(encoded.c_str(), &size);
  if (size < 33 || size > maxBytes || std::memcmp(bytes, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)) return;
  // GLib skips non-alphabet bytes. Accept only canonical standard base64.
  g_autofree auto* canonical = g_base64_encode(bytes, size);
  if (encoded != canonical) return;

  // Bound the image before Cairo allocates pixels. IHDR dimensions are big endian.
  auto dimension = [&](size_t offset) {
    uint32_t value;
    std::memcpy(&value, bytes + offset, sizeof(value));
    return GUINT32_FROM_BE(value);
  };
  const auto width = dimension(16), height = dimension(20);
  if (!width || width > 256 || !height || height > 256) return;
  std::string_view png(reinterpret_cast<const char*>(bytes), size);
  auto read = [](void* data, unsigned char* out, unsigned int count) {
    auto& input = *static_cast<std::string_view*>(data);
    if (count > input.size()) return CAIRO_STATUS_READ_ERROR;
    std::memcpy(out, input.data(), count);
    input.remove_prefix(count);
    return CAIRO_STATUS_SUCCESS;
  };
  std::shared_ptr<cairo_surface_t> image(cairo_image_surface_create_from_png_stream(read, &png),
                                         cairo_surface_destroy);
  if (cairo_surface_status(image.get()) != CAIRO_STATUS_SUCCESS || !png.empty()) return;
  source.icon = std::move(image);
  source.iconKey = kIconPrefix + std::to_string(std::hash<std::string>{}(encoded));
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
        ids.count(item.id)) continue;
    if constexpr (std::is_same_v<T, Source>) {
      item.sections = choices<Section>(entry, "sections", 32);
      if (item.id.empty() || item.sections.empty()) continue;
      if (!item.builtIn()) readIcon(item, entry);
      if (!entry.contains("searchable") || entry["searchable"] != false) {
        item.search = choices<Scope>(entry, "search", 16);
        if (item.search.empty()) {
          // Older peers accept one optional format and no scope.
          auto& legacy = item.search.emplace_back();
          auto filters = choices<Choice>(entry, "filters", 32);
          if (!filters.empty()) legacy.options.push_back({{"format", "Format"}, std::move(filters), true});
        }
      }
    } else if constexpr (std::is_same_v<T, Scope>) {
      if (item.id.empty()) continue;
      item.options = choices<Axis>(entry, "options", 8);
    } else if constexpr (std::is_same_v<T, Axis>) {
      item.choices = choices<Choice>(entry, "choices", 32);
      if (item.id.empty() || item.choices.empty()) continue;
      item.remembered = entry.contains("remembered") && entry["remembered"] == true;
    } else if constexpr (std::is_same_v<T, Section>) {
      if (item.id.empty()) continue;
      item.categories = field(entry, "kind") == "categories";
      item.orders = choices<Choice>(entry, "orders", 32);
      item.scope = field(entry, "scope", 256);
    }
    ids.insert(item.id);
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
  c.picture = url(j, "picture");
  c.note = field(j, "note");
  c.group = field(j, "group");
  if (kind == "collection") {
    c.kind = Card::Kind::Collection;
    return c;
  }
  if (kind == "video") {
    c.details = url(j, "details");
    if (c.details.empty()) return {};
    c.channel = field(j, "channel", 512);
    c.format = field(j, "format", 32);
    c.by = field(j, "by");
    c.avatar = url(j, "avatar");
    c.viewers = field(j, "viewers", 100);
    c.views = field(j, "views", 100);
    if (auto it = j.find("length"); it != j.end() && it->is_number()) {
      const double seconds = it->get<double>();
      if (seconds > 0 && seconds < 1e9) c.length = seconds;
    }
  } else if (kind == "channel") {
    c.kind = Card::Kind::Channel;
    c.exact = j.contains("exact") && j["exact"] == true;
  } else if (kind == "category") c.kind = Card::Kind::Category;
  else return {};
  c.live = j.contains("live") && j["live"] == true;
  c.category = field(j, "category", 512);
  c.setup = j.contains("setup") && j["setup"] == true;
  return c;
}

}  // namespace

const Scope* searchScope(const Source& source, const Search& search) {
  for (const auto& scope : source.search)
    if (scope.id == search.scope) return &scope;
  return nullptr;
}

void selectScope(const Source& source, Search& search, const std::string& id) {
  if (source.search.empty()) return;
  search.scope = id;
  if (!searchScope(source, search)) search.scope = source.search.front().id;
  // Keep the video's choices while inspecting channel matches. Only send
  // options advertised for the selected scope.
  for (const auto& scope : source.search) {
    for (const auto& axis : scope.options) {
      auto [it, inserted] = search.options.try_emplace(axis.id, axis.choices.front().id);
      if (!inserted && std::none_of(axis.choices.begin(), axis.choices.end(),
                                   [&](const Choice& c) { return c.id == it->second; }))
        it->second = axis.choices.front().id;
    }
  }
}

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
                     : to.kind == Kind::Collection ? "collection" : to.kind == Kind::Search ? "search" : "root";
  json j = {{"source", source.id}, {"section", section.id}, {"kind", kind}, {"id", to.id},
            {"query", to.search.query}, {"order", to.order}, {"language", to.language}, {"cursor", cursor}};
  if (to.kind == Kind::Search) {
    if (to.search.scope.empty()) {
      auto it = to.search.options.find("format");
      if (it != to.search.options.end()) j["filter"] = it->second;
    } else if (const auto* scope = searchScope(source, to.search)) {
      j["scope"] = scope->id;
      j["options"] = json::object();
      for (const auto& axis : scope->options) {
        auto it = to.search.options.find(axis.id);
        if (it != to.search.options.end()) j["options"][axis.id] = it->second;
      }
    }
  }
  if (to.kind == Kind::Channel && to.archive) j["scope"] = "archive";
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
  else if (state == "expired") page.failure = Page::Failure::Expired;
  else if (state == "partial" || (state == "failed" && !items->empty())) page.failure = Page::Failure::Partial;
  page.message = field(j, "message");
  page.empty = field(j, "empty");
  page.next = field(j, "next", 16384);
  page.languages = choices<Choice>(j, "languages", 64);
  page.orders = choices<Choice>(j, "orders", 32);
  for (const auto& item : *items)
    if (auto c = card(item)) page.items.push_back(std::move(*c));
  if (!items->empty() && page.items.empty()) return {};
  return page;
}

}  // namespace relay
