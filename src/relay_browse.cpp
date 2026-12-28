// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_browse.h"

#include "app_dirs.h"
#include "deovr_json.h"
#include "file_util.h"
#include "relay_info.h"
#include "settings.h"

#include <algorithm>
#include <fstream>

namespace relay {
namespace {

using Kind = Destination::Kind;
using State = Page::State;
using nlohmann::json;
using deovr::text;

constexpr size_t kWindow = 8, kCachedPages = 24, kTrail = 24;
constexpr auto kFresh = std::chrono::minutes(1);
constexpr auto kSlow = std::chrono::seconds(4);

template<class T>
const T* findId(const std::vector<T>& entries, const std::string& id) {
  for (const auto& entry : entries)
    if (entry.id == id) return &entry;
  return nullptr;
}

std::filesystem::path placesFile() { return configDir() / "relay-places.json"; }

void append(Grid& grid, std::shared_ptr<const Page> page) {
  grid.pages.push_back(std::move(page));
  for (const auto& c : grid.pages.back()->items)
    if (grid.index.emplace(c.id, grid.cards.size()).second) grid.cards.push_back(&c);
}

Tail tail(const Grid& grid, State state, bool slow) {
  const auto& last = *grid.pages.back();
  if (state == State::Loading) return slow ? Tail::Slow : Tail::Loading;
  if (state == State::Failed)
    return last.failure == Page::Failure::Partial ? Tail::Partial : Tail::Retry;
  if (state != State::Ready) return Tail::None;
  if (last.next.empty()) return Tail::End;
  return grid.pages.size() >= kWindow ? Tail::More : Tail::None;
}

}  // namespace

const Card* Grid::find(const std::string& id) const {
  const auto i = index.find(id);
  return i == index.end() ? nullptr : cards[i->second];
}

// Only root places, category IDs, search filters and options survive a restart. No
// search words, display names, cursors, artwork or links are written.
RelayBrowse::RelayBrowse() {
  std::ifstream in(placesFile());
  const auto saved = json::parse(in, nullptr, false);
  if (!saved.is_array()) return;
  for (const auto& pc : saved) {
    if (!pc.contains("sources") || !pc["sources"].is_array()) continue;
    auto& device = devices_[text(pc, "id")];
    device.selected = text(pc, "selected");
    for (const auto& src : pc["sources"]) {
      if (!src.contains("tabs") || !src["tabs"].is_array()) continue;
      auto& tabs = device.sources[text(src, "id")];
      tabs.selected = text(src, "selected");
      if (auto i = src.find("options"); i != src.end() && i->is_object()) {
        for (const auto& [key, value] : i->items())
          if (value.is_string()) tabs.remembered.emplace(key, value.get<std::string>());
      } else if (src.contains("filter")) {
        tabs.remembered["format"] = text(src, "filter");
      }
      if (auto i = src.find("choices"); i != src.end() && i->is_object())
        for (const auto& [key, value] : i->items())
          if (value.is_string()) tabs.chosen.emplace(key, value.get<std::string>());
      if (src.contains("recent") && src["recent"].is_array())
        for (const auto& id : src["recent"])
          if (id.is_string() && tabs.recent.size() < kRecentLimit) tabs.recent.push_back(id.get<std::string>());
      for (const auto& tab : src["tabs"]) {
        Location root;
        root.to.order = text(tab, "order");
        root.anchor = text(tab, "anchor");
        if (tab.contains("offset") && tab["offset"].is_number())
          root.offset = std::clamp(tab["offset"].get<double>(), 0.0, 1.0);
        if (tab.contains("index") && tab["index"].is_number_unsigned())
          root.index = std::min<size_t>(tab["index"].get<size_t>(), kWindow * 100);
        tabs.trails[text(tab, "id")] = {std::move(root)};
      }
    }
  }
}

void RelayBrowse::save() {
  if (!dirty_ || settingsHeld()) return;
  json saved = json::array();
  for (const auto& [id, device] : devices_) {
    json sources = json::array();
    for (const auto& [key, tabs] : device.sources) {
      json list = json::array();
      for (const auto& [name, trail] : tabs.trails) {
        const auto& root = trail.front();
        list.push_back({{"id", name}, {"order", root.to.order}, {"anchor", root.anchor},
                        {"offset", root.offset}, {"index", root.index}});
      }
      sources.push_back({{"id", key}, {"selected", tabs.selected}, {"options", tabs.remembered},
                         {"choices", tabs.chosen}, {"recent", tabs.recent}, {"tabs", list}});
    }
    saved.push_back({{"id", id}, {"selected", device.selected}, {"sources", sources}});
  }
  dirty_ = !replaceFile(placesFile(), saved.dump(), true);
}

void RelayBrowse::disconnect() {
  save();
  ++generation_;
  fetch_ = Fetch::Idle;
  view_.reset();
  restoring_.reset();
  directory_.reset();
  cache_.clear();
  id_.clear();
}

void RelayBrowse::forget(const std::string& id) {
  if (id == id_) disconnect();
  dirty_ |= devices_.erase(id) != 0;
  save();
}

void RelayBrowse::connect(const std::string& id, std::shared_ptr<const Directory> directory) {
  if (id_ != id) disconnect();
  id_ = id;
  directory_ = std::move(directory);
  auto& device = devices_[id_];
  for (auto it = device.sources.begin(); it != device.sources.end();) {
    const auto* source = findId(directory_->sources, it->first);
    if (!source) {
      it = device.sources.erase(it);
      dirty_ = true;
      continue;
    }
    auto& trails = it->second.trails;
    for (auto tab = trails.begin(); tab != trails.end();) {
      if (findId(source->sections, tab->first)) {
        if (source->search.empty()) {
          auto& stack = tab->second;
          auto search = std::find_if(stack.begin(), stack.end(),
                                     [](const Location& step) { return step.to.kind == Kind::Search; });
          stack.erase(search, stack.end());
        }
        // A catalogue push can change root listings, not the results of
        // independent search and detail requests.
        tab->second.front().cached.reset();
        ++tab;
      } else {
        tab = trails.erase(tab);
        dirty_ = true;
      }
    }
    ++it;
  }
  if (view_ && view_->source) {
    const auto* source = findId(directory_->sources, view_->source->id);
    const auto* section = source ? findId(source->sections, view_->section->id) : nullptr;
    if (section && source->search.empty() == view_->source->search.empty()) {
      auto v = std::make_shared<BrowseView>(*view_);
      v->directory = directory_;
      v->source = source;
      v->section = section;
      view_ = v;
      if (v->to.kind == Kind::Root && trail().back().cursor.empty()) refresh();
      return;
    }
  }
  restore();
}

std::vector<RelayBrowse::Location>& RelayBrowse::trail() {
  auto& device = devices_.at(id_);
  auto& tabs = device.sources.at(device.selected);
  return tabs.trails.at(tabs.selected);
}

void RelayBrowse::restore() {
  restoring_.reset();
  expired_ = false;
  ++generation_;
  fetch_ = Fetch::Idle;
  auto v = std::make_shared<BrowseView>();
  v->visit = ++visits_;
  v->directory = directory_;
  if (directory_->sources.empty()) {
    v->state = State::Ready;
    view_ = v;
    return;
  }
  auto& device = devices_[id_];
  v->source = findId(directory_->sources, device.selected);
  if (!v->source) v->source = &directory_->sources.front();
  device.selected = v->source->id;
  auto& tabs = device.sources[device.selected];
  v->section = findId(v->source->sections, tabs.selected);
  if (!v->section) v->section = &v->source->sections.front();
  tabs.selected = v->section->id;
  auto& stack = tabs.trails[tabs.selected];
  if (stack.empty()) stack.emplace_back();
  auto& root = stack.front().to;
  const auto& orders = v->section->orders;
  // Additional sites can supply the root's choices with the first page.
  if (v->source->builtIn() && !findId(orders, root.order)) root.order = orders.empty() ? "" : orders.front().id;
  const auto& here = stack.back();
  v->to = here.to;
  v->back = stack.size() > 1;
  v->menus = here.menus;
  v->chosen = tabs.chosen;
  v->search.options = tabs.remembered;
  selectScope(*v->source, v->search, v->section->scope);
  for (const auto& step : stack)
    if (step.to.kind == Kind::Search) v->search = step.to.search;
  view_ = v;
  if (auto cached = here.cached.lock(); cached && std::find(cache_.begin(), cache_.end(), cached) != cache_.end()) {
    pin(cached);
    const auto& last = *cached->pages.back();
    publish(last.state, last.message, cached);
    refreshIfStale();
  } else {
    load();
  }
  dirty_ = true;
}

void RelayBrowse::enter(Location location) {
  auto& stack = trail();
  if (stack.size() >= kTrail) stack.erase(stack.begin() + 1);
  stack.push_back(std::move(location));
  restore();
}

// More creates a Back destination, but a change of options applies to
// the entire listing, including earlier windows of the same request.
void RelayBrowse::unwind() {
  auto& stack = trail();
  while (stack.size() > 1 && !stack.back().cursor.empty()) stack.pop_back();
}

// Every list of the source was asked for with the earlier choices.
void RelayBrowse::choose(std::map<std::string, std::string> chosen) {
  auto& tabs = devices_[id_].sources[view_->source->id];
  tabs.chosen = std::move(chosen);
  for (auto& [name, trail] : tabs.trails) {
    trail.erase(std::remove_if(trail.begin(), trail.end(), [](const Location& step) {
      return step.to.kind != Kind::Search && !step.cursor.empty();
    }), trail.end());
    for (auto& step : trail)
      if (step.to.kind != Kind::Search) step.cached.reset();
  }
}

void RelayBrowse::search(Search next) {
  if (view_->source->search.empty() || next.query.size() > 400) return;
  auto& stack = trail();
  if (stack.back().to.kind == Kind::Search) {
    unwind();
    if (stack.back().to.kind == Kind::Search) stack.pop_back();
  }
  if (next.query.empty()) return restore();
  selectScope(*view_->source, next, next.scope);
  auto& remembered = devices_[id_].sources[view_->source->id].remembered;
  for (const auto& axis : searchScope(*view_->source, next)->options)
    if (axis.remembered) remembered[axis.id] = next.options.at(axis.id);
  Destination to{Kind::Search};
  to.search = std::move(next);
  enter({std::move(to)});
}

void RelayBrowse::retry() {
  if (view_->state != State::Failed) return;
  // A site may have removed a saved choice. Without a first page there
  // are no choices to reset it with.
  auto& here = trail().back();
  const bool chosen = here.to.kind != Kind::Search && !view_->chosen.empty();
  if (!view_->source->builtIn() && !view_->grid && here.cursor.empty() &&
      (!here.to.order.empty() || !here.to.language.empty() || chosen)) {
    here.to.order.clear();
    here.to.language.clear();
    if (chosen) choose({});
    return restore();
  }
  // Older peers don't distinguish a stale cursor from a network failure.
  const auto& scopes = view_->source->search;
  if (expired_ || (!scopes.empty() && scopes.front().id.empty())) {
    const bool laterWindow = !trail().back().cursor.empty();
    unwind();
    if (laterWindow) {
      trail().back().cached.reset();
      return restore();
    }
    return refresh();
  }
  // Keep showing the working half of a mixed page. Reissue its original
  // request and replace just that page, never append the retry to itself.
  if (view_->tail == Tail::Partial) {
    auto prefix = std::make_shared<Grid>();
    prefix->fetched = view_->grid->fetched;
    const auto& pages = view_->grid->pages;
    for (size_t i = 0; i + 1 < pages.size(); ++i) append(*prefix, pages[i]);
    restoring_ = prefix;
  }
  load();
}

void RelayBrowse::forgetSearches() {
  for (auto& [id, device] : devices_)
    for (auto& [name, tabs] : device.sources)
      for (auto& [section, trail] : tabs.trails)
        trail.erase(std::find_if(trail.begin(), trail.end(),
                                 [](const Location& step) { return step.to.kind == Kind::Search; }), trail.end());
  if (view_) restore();
}

void RelayBrowse::shown(bool visible) {
  if (visible_ == visible) return;
  visible_ = visible;
  if (visible) {
    refreshIfStale();
  } else {
    save();
    if (fetch_ == Fetch::Reading) {
      ++generation_;
      fetch_ = Fetch::Pending;
    }
  }
}

void RelayBrowse::act(const BrowseAction& action) {
  if (!view_ || !view_->source || view_->visit != action.visit) return;
  using Type = BrowseAction::Type;
  const auto& id = action.id;
  auto& stack = trail();
  auto& here = stack.back();
  const auto& grid = view_->grid;
  switch (action.type) {
    case Type::Visible:
      if (grid && grid->find(id)) {
        here.anchor = id;
        here.offset = action.offset;
        here.index = grid->index.at(id);
        dirty_ |= stack.size() == 1;
        if (view_->state == State::Ready && view_->tail == Tail::None && action.end >= grid->cards.size()) load();
      }
      return;
    case Type::Source:
      if (!findId(directory_->sources, id)) return;
      devices_[id_].selected = id;
      break;
    case Type::Section:
      if (!findId(view_->source->sections, id)) return;
      devices_[id_].sources[view_->source->id].selected = id;
      break;
    case Type::Search: {
      if (action.search) return search(*action.search);
      auto next = view_->search;
      next.query = id;
      return search(std::move(next));
    }
    case Type::Enter:
    case Type::Category:
    case Type::Creator: {
      const Card* c = grid ? grid->find(id) : nullptr;
      if (!c) return;
      if (action.type == Type::Category) {
        if (!c->exact || c->category.empty()) return;
        return enter({{Kind::Category, c->category, c->note}});
      }
      if (action.type == Type::Creator) {
        if (c->channel.empty() || (here.to.kind == Kind::Channel && here.to.id == c->channel)) return;
        return enter({{Kind::Channel, c->channel, c->by}});
      }
      if (c->kind == Card::Kind::Video) return;
      if (c->kind == Card::Kind::Collection) return enter({{Kind::Collection, c->id, c->title}});
      Destination to{c->kind == Card::Kind::Channel ? Kind::Channel : Kind::Category, c->id, c->title};
      to.archive = c->exact;
      return enter({std::move(to)});
    }
    case Type::PlayingCreator: {
      const auto& video = action.playing;
      if (!id.empty() || !video || !video->hasChannel() || video->pc.empty() ||
          video->source != view_->source->id || id_ != (video->onDevice ? "local" : "pc:" + video->pc)) return;
      const auto& card = video->card;
      if (here.to.kind == Kind::Channel && here.to.id == card.channel) return;
      return enter({{Kind::Channel, card.channel, card.by}});
    }
    case Type::Back:
      if (stack.size() == 1) return;
      stack.pop_back();
      break;
    case Type::Order:
    case Type::Language: {
      auto to = here.to;
      if (action.type == Type::Language) {
        if (!here.menus || !findId(here.menus->languages, id)) return;
        to.language = id;
      } else {
        if (to.kind == Kind::Root && !view_->section->orders.empty()) {
          if (!findId(view_->section->orders, id)) return;
        } else if (!here.menus || !findId(here.menus->orders, id)) return;
        to.order = id;
      }
      auto menus = here.menus;
      unwind();
      stack.back() = {std::move(to)};
      stack.back().menus = std::move(menus);
      break;
    }
    case Type::Option: {
      const auto menus = here.menus;
      const auto* option = menus ? findId(menus->options, action.option) : nullptr;
      if (!option || !findId(option->choices, id)) return;
      unwind();
      auto chosen = view_->chosen;
      chosen[option->id] = id;
      choose(std::move(chosen));
      auto& changed = stack.back();
      changed.menus = menus;
      changed.anchor.clear();
      changed.offset = 0;
      changed.index = 0;
      break;
    }
    case Type::Retry: return retry();
    case Type::More: {
      if (view_->tail != Tail::More) return;
      Location next{here.to, {}, grid->pages.back()->next};
      next.recent = here.recent;
      next.menus = here.menus;
      return enter(std::move(next));
    }
  }
  restore();
}

void RelayBrowse::played(const std::string& source, const std::string& category) {
  if (category.empty() || !directory_ || !findId(directory_->sources, source)) return;
  auto& tabs = devices_[id_].sources[source];
  auto& ids = tabs.recent;
  ids.erase(std::remove(ids.begin(), ids.end(), category), ids.end());
  ids.insert(ids.begin(), category);
  if (ids.size() > kRecentLimit) ids.resize(kRecentLimit);
  for (const auto& section : findId(directory_->sources, source)->sections)
    if (section.categories && tabs.trails.count(section.id)) tabs.trails.at(section.id).front().cached.reset();
  dirty_ = true;
  save();
}

void RelayBrowse::pin(const std::shared_ptr<const Grid>& grid) {
  cache_.erase(std::remove(cache_.begin(), cache_.end(), grid), cache_.end());
  cache_.push_front(grid);
  size_t count = 0;
  for (const auto& entry : cache_) count += entry->pages.size();
  while (count > kCachedPages) {
    count -= cache_.back()->pages.size();
    cache_.pop_back();
  }
  trail().back().cached = grid;
}

void RelayBrowse::publish(State state, std::string message, std::shared_ptr<const Grid> grid) {
  auto v = std::make_shared<BrowseView>(*view_);
  v->state = state;
  v->message = std::move(message);
  v->grid = std::move(grid);
  const auto& here = trail().back();
  if (state == State::Needs) v->menus.reset();
  else v->menus = here.menus;
  v->anchor = here.anchor;
  v->offset = here.offset;
  v->tail = Tail::None;
  if (v->grid) {
    const auto& last = *v->grid->pages.back();
    // A refresh replaces the whole list. Report it in the header, even
    // when the old grid is still visible. A partial retry belongs to a page.
    if (!restoring_ || last.failure == Page::Failure::Partial)
      v->tail = tail(*v->grid, state, slowAt_ == Clock::time_point::max());
    if (state == State::Ready && v->grid->cards.empty()) v->message = last.empty;
    if (!v->grid->cards.empty() && !v->grid->find(v->anchor))
      v->anchor = v->grid->cards[std::min(here.index, v->grid->cards.size() - 1)]->id;
  }
  view_ = std::move(v);
}

void RelayBrowse::load() {
  ++generation_;
  waits_ = 0;
  expired_ = false;
  slowAt_ = {};
  fetch_ = Fetch::Pending;
  if (view_->state != State::Loading) publish(State::Loading, {}, view_->grid);
}

void RelayBrowse::refresh() {
  // Build separately so the last usable grid stays visible until the new
  // one reaches the anchor. Never append the new first page to old cards.
  restoring_ = std::make_shared<Grid>();
  load();
}

void RelayBrowse::refreshIfStale() {
  // Even a currently empty listing can gain a live stream without a push.
  // Check on return only, never poll while browsing or watching.
  if (!view_ || view_->to.kind == Kind::Search || !view_->grid || fetch_ != Fetch::Idle ||
      Clock::now() - view_->grid->fetched < kFresh) return;
  // Check for new uploads on the first page. Farther down, keep the
  // channel's place without loading every page up to it again.
  if (view_->state == State::Ready && view_->to.kind == Kind::Channel && view_->source->id == "youtube") {
    const auto& here = trail().back();
    if (here.index > 0 && here.index >= view_->grid->pages.front()->items.size()) return;
  }
  refresh();
}

RelayBrowse::Clock::time_point RelayBrowse::nextWake() const {
  if (visible_ && fetch_ == Fetch::Waiting) return std::min(again_, slowAt_);
  if (visible_ && fetch_ == Fetch::Reading) return slowAt_;
  return Clock::time_point::max();
}

std::optional<std::string> RelayBrowse::request(Clock::time_point now) {
  if (!visible_ || fetch_ == Fetch::Idle) return {};
  if (fetch_ == Fetch::Pending) slowAt_ = now + kSlow;
  if (now >= slowAt_) {
    slowAt_ = Clock::time_point::max();
    publish(State::Loading, {}, view_->grid);
  }
  if (fetch_ == Fetch::Reading || (fetch_ == Fetch::Waiting && now < again_)) return {};
  fetch_ = Fetch::Reading;
  const auto& v = *view_;
  const auto& grid = restoring_ ? restoring_ : v.grid;
  auto& here = trail().back();
  const auto& cursor = grid && !grid->pages.empty() ? grid->pages.back()->next : here.cursor;
  if (cursor.empty() && v.section->categories && v.to.kind == Kind::Root)
    here.recent = devices_[id_].sources.at(v.source->id).recent;
  return browseRequest(*v.source, *v.section, v.to, cursor, here.recent, v.chosen);
}

void RelayBrowse::answer(uint64_t generation, Page page, Clock::time_point now) {
  if (generation != generation_ || fetch_ != Fetch::Reading) return;
  fetch_ = Fetch::Idle;
  if (page.state == State::Loading && ++waits_ <= 10) {
    fetch_ = Fetch::Waiting;
    again_ = now + std::chrono::seconds(2);
    return;
  }
  if (page.state == State::Needs) {
    // A subscription or sign-in change can invalidate the visible cards.
    restoring_.reset();
    trail().back().cached.reset();
    publish(State::Needs, page.message, {});
    return;
  }
  const bool partial = page.failure == Page::Failure::Partial && !page.items.empty();
  if (page.state != State::Ready && !partial) {
    expired_ = page.failure == Page::Failure::Expired;
    if (page.menus) trail().back().menus = page.menus;
    publish(State::Failed, page.message, view_->grid);
    return;
  }
  auto grid = std::make_shared<Grid>();
  if (restoring_) {
    *grid = *restoring_;
    restoring_.reset();
  } else if (view_->grid) {
    *grid = *view_->grid;
  }
  if (grid->pages.empty()) {
    grid->fetched = now;
    trail().back().menus = page.menus;
  }
  if (partial) page.next.clear();
  if (page.next == trail().back().cursor) page.next.clear();
  for (const auto& earlier : grid->pages)
    if (earlier->next == page.next) page.next.clear();
  append(*grid, std::make_shared<const Page>(std::move(page)));
  const auto& here = trail().back();
  const bool restoring = !here.anchor.empty() && !grid->find(here.anchor) && here.index >= grid->cards.size();
  if ((restoring || grid->cards.empty()) && grid->pages.size() < kWindow && !grid->pages.back()->next.empty()) {
    // A partial restore isn't a viewport: don't let it replace the anchor.
    restoring_ = grid;
    load();
  } else {
    cache_.erase(std::remove(cache_.begin(), cache_.end(), view_->grid), cache_.end());
    pin(grid);
    const auto& last = *grid->pages.back();
    publish(last.state, last.message, grid);
  }
}

}  // namespace relay
