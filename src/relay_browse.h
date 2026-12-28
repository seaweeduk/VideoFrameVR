// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_directory.h"

#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <unordered_map>

struct RelayAbout;

namespace relay {

// An immutable window. The page owns the strings; a continuation copies
// only the index and pointers, never the earlier cards.
struct Grid {
  std::chrono::steady_clock::time_point fetched;
  std::vector<std::shared_ptr<const Page>> pages;
  std::vector<const Card*> cards;
  std::unordered_map<std::string_view, size_t> index;
  const Card* find(const std::string& id) const;
};

enum class Tail { None, Loading, Slow, Retry, Partial, End, More };

struct BrowseView {
  uint64_t visit = 0;
  std::shared_ptr<const Directory> directory;
  const Source* source = nullptr;
  const Section* section = nullptr;
  Destination to;
  Search search;  // accepted search, or defaults for a new one
  bool back = false;
  Tail tail = Tail::None;
  Page::State state = Page::State::Loading;
  std::string message;
  std::shared_ptr<const Menus> menus;  // the last ones while a list loads or after it failed
  std::map<std::string, std::string> chosen;  // of the menus' options; without one: the first
  std::shared_ptr<const Grid> grid;
  std::string anchor;
  double offset = 0;
};
using BrowseSnapshot = std::shared_ptr<const BrowseView>;

struct BrowseAction {
  enum class Type { Source, Section, Search, Enter, Creator, PlayingCreator, Category, Back, Order, Language, Option, Visible, Retry, More };
  Type type;
  uint64_t visit;
  std::string id;
  // Visible: the first whole card, its distance from the top in rows,
  // and the end (exclusive) of the range to keep loaded.
  double offset = 0;
  size_t end = 0;
  std::optional<Search> search;
  // PlayingCreator takes its destination from the playing request, with id empty.
  std::shared_ptr<const RelayAbout> playing;
  std::string option;  // Option: the one that id is a choice of
};

// Worker only. One visit per tab, including its own trail. Navigation
// invalidates the outstanding request before the next socket poll.
class RelayBrowse {
 public:
  using Clock = std::chrono::steady_clock;
  RelayBrowse();
  void connect(const std::string& id, std::shared_ptr<const Directory> directory);
  void disconnect();
  void forget(const std::string& id);
  void forgetSearches();  // back to where each was begun
  void shown(bool visible);
  void act(const BrowseAction& action);
  void played(const std::string& source, const std::string& category);
  BrowseSnapshot view() const { return view_; }
  uint64_t generation() const { return generation_; }
  std::optional<std::string> request(Clock::time_point now);
  void answer(uint64_t generation, Page page, Clock::time_point now);
  Clock::time_point nextWake() const;
  void save();

 private:
  struct Location {
    Destination to;
    std::string anchor, cursor;
    double offset = 0;
    size_t index = 0;
    std::weak_ptr<const Grid> cached;
    std::shared_ptr<const Menus> menus;
    std::vector<std::string> recent;  // cursors are tied to the exact first request
  };
  struct Tabs {
    std::string selected;
    std::map<std::string, std::string> remembered;  // search filters
    std::map<std::string, std::string> chosen;  // options of the other listings
    std::map<std::string, std::vector<Location>> trails;
    std::vector<std::string> recent;
  };
  struct Device {
    std::string selected;
    std::map<std::string, Tabs> sources;
  };
  std::map<std::string, Device> devices_;
  std::string id_;
  std::shared_ptr<const Directory> directory_;
  BrowseSnapshot view_;
  std::shared_ptr<const Grid> restoring_;
  std::deque<std::shared_ptr<const Grid>> cache_;
  std::vector<Location>& trail();
  void search(Search next);
  void retry();
  void unwind();
  void choose(std::map<std::string, std::string> chosen);
  void restore();
  void enter(Location location);
  void load();
  void refresh();
  void refreshIfStale();
  void publish(Page::State state, std::string message, std::shared_ptr<const Grid> grid);
  void pin(const std::shared_ptr<const Grid>& grid);
  enum class Fetch { Idle, Pending, Reading, Waiting };
  Fetch fetch_ = Fetch::Idle;
  uint64_t generation_ = 0, visits_ = 0;
  bool visible_ = false, dirty_ = false, expired_ = false;
  unsigned waits_ = 0;
  Clock::time_point again_{}, slowAt_{};
};

}  // namespace relay
