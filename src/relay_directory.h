#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace relay {

struct Choice {
  std::string id, name;
};
struct Section : Choice {
  bool categories = false;
  std::vector<Choice> orders;
};
struct Source : Choice {
  std::vector<Section> sections;
};
struct Directory {
  std::optional<uint64_t> revision;
  std::vector<Source> sources;
};

struct Destination {
  enum class Kind { Root, Search, Channel, Category };
  Kind kind = Kind::Root;
  std::string id, title, query, order, language;
};
struct Card {
  enum class Kind { Video, Channel, Category };
  Kind kind = Kind::Video;
  std::string id, title, picture, note, group;
  std::string by, avatar, channel, category, viewers, details;
  double length = 0;
  bool live = false, setup = false;
};
struct Page {
  enum class State { Ready, Loading, Needs, Failed };
  State state = State::Failed;
  std::string message, empty, next;
  std::vector<Choice> languages;
  std::vector<Card> items;
};

constexpr size_t kRecentLimit = 28;
constexpr size_t kPageBytes = 1 << 20;
std::optional<Directory> readDirectory(std::string_view body);
std::string browseRequest(const Source& source, const Section& section, const Destination& to,
                          const std::string& cursor, const std::vector<std::string>& recent);
Page readPage(std::string_view body);

}  // namespace relay
