// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

typedef struct _cairo_surface cairo_surface_t;

namespace relay {

struct Choice {
  std::string id, name;
};
struct Section : Choice {
  bool categories = false;
  std::vector<Choice> orders;
  std::string scope;
};
struct Axis : Choice {
  std::vector<Choice> choices;
  bool remembered = false;
};
struct Scope : Choice {
  std::vector<Axis> options;
};
inline constexpr char kIconPrefix[] = "relay-icon:";
struct Source : Choice {
  std::vector<Section> sections;
  std::vector<Scope> search;  // empty when disabled; one unnamed scope for legacy search
  std::shared_ptr<cairo_surface_t> icon;
  std::string iconKey;

  bool builtIn() const { return id == "youtube" || id == "twitch"; }
};
struct Search {
  std::string query, scope;
  std::map<std::string, std::string> options;
};
const Scope* searchScope(const Source& source, const Search& search);
void selectScope(const Source& source, Search& search, const std::string& id);
struct Directory {
  std::optional<uint64_t> revision;
  std::vector<Source> sources;
};

struct Destination {
  enum class Kind { Root, Search, Channel, Category, Collection };
  Kind kind = Kind::Root;
  std::string id, title, order, language;
  Search search;
  bool archive = false;  // All broadcasts, without the channel's current stream
};
struct Card {
  enum class Kind { Video, Channel, Category, Collection };
  Kind kind = Kind::Video;
  std::string id, title, picture, note, group;
  std::string by, avatar, channel, category, viewers, views, details, format;
  double length = 0;
  bool live = false, setup = false, exact = false;
};
// What a listing can be ordered and filtered by.
struct Menus {
  std::vector<Choice> orders, languages;
  std::vector<Axis> options;
};
struct Page {
  enum class State { Ready, Loading, Needs, Failed };
  enum class Failure { Other, Partial, Expired };
  State state = State::Failed;
  Failure failure = Failure::Other;
  std::string message, empty, next;
  std::shared_ptr<const Menus> menus;  // none: nothing to choose
  std::vector<Card> items;
};

constexpr size_t kRecentLimit = 28;
constexpr size_t kPageBytes = 1 << 20;
std::optional<Directory> readDirectory(std::string_view body);
std::string browseRequest(const Source& source, const Section& section, const Destination& to,
                          const std::string& cursor, const std::vector<std::string>& recent,
                          const std::map<std::string, std::string>& chosen);
Page readPage(std::string_view body);

}  // namespace relay
