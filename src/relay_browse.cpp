#include "relay_browse.h"

#include "app_dirs.h"
#include "deovr_json.h"
#include "file_util.h"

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

template<class T>
const T* findId(const std::vector<T>& entries, const std::string& id) {
  for (const auto& entry : entries)
    if (entry.id == id) return &entry;
  return nullptr;
}

std::filesystem::path placesFile() { return configDir() / "relay-places.json"; }

}  // namespace

const Card* Grid::find(const std::string& id) const {
  const auto i = index.find(id);
  return i == index.end() ? nullptr : cards[i->second];
}

// Only root places and category IDs survive a restart. No search words,
// display names, cursors, artwork or links are written.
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
  if (!dirty_) return;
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
      sources.push_back({{"id", key}, {"selected", tabs.selected}, {"recent", tabs.recent}, {"tabs", list}});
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
    if (section) {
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
  if (!findId(orders, root.order)) root.order = orders.empty() ? "" : orders.front().id;
  const auto& here = stack.back();
  v->to = here.to;
  v->back = stack.size() > 1;
  for (const auto& step : stack)
    if (step.to.kind == Kind::Search) v->query = step.to.query;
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
        if (view_->state == State::Ready && !view_->more && !grid->pages.back()->next.empty() &&
            action.end + 8 >= grid->cards.size()) load();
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
    case Type::Search:
      if (id.size() > 400) return;
      while (stack.size() > 1 && !view_->query.empty()) {
        const bool search = stack.back().to.kind == Kind::Search;
        stack.pop_back();
        if (search) break;
      }
      if (!id.empty()) return enter({{Kind::Search, {}, {}, id}});
      break;
    case Type::Enter:
    case Type::Creator: {
      const Card* c = grid ? grid->find(id) : nullptr;
      if (!c) return;
      if (action.type == Type::Creator) {
        if (c->channel.empty() || (here.to.kind == Kind::Channel && here.to.id == c->channel)) return;
        return enter({{Kind::Channel, c->channel, c->by}});
      }
      if (c->kind == Card::Kind::Video) return;
      return enter({{c->kind == Card::Kind::Channel ? Kind::Channel : Kind::Category, c->id, c->title}});
    }
    case Type::Back:
      if (stack.size() == 1) return;
      stack.pop_back();
      break;
    case Type::Order:
      if (!findId(view_->section->orders, id)) return;
      stack.resize(1);
      stack.front() = {};
      stack.front().to.order = id;
      break;
    case Type::Language: {
      if (!grid || !findId(grid->pages.front()->languages, id)) return;
      auto to = here.to;
      to.language = id;
      here = {std::move(to)};
      break;
    }
    case Type::Retry:
      if (view_->state != State::Failed) return;
      // A failed continuation may have expired on the peer. Rebuild the
      // original request and follow fresh cursors to the saved place.
      if (here.cursor.empty()) {
        refresh();
      } else {
        while (stack.size() > 1 && !stack.back().cursor.empty()) stack.pop_back();
        stack.back().cursor.clear();
        stack.back().cached.reset();
        restore();
      }
      return;
    case Type::More: {
      if (!grid || !view_->more) return;
      Location next{here.to, {}, grid->pages.back()->next};
      next.recent = here.recent;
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
  v->anchor = here.anchor;
  v->offset = here.offset;
  if (v->grid) {
    const auto& last = *v->grid->pages.back();
    v->more = !last.next.empty() && v->grid->pages.size() >= kWindow;
    if (state == State::Ready && v->grid->cards.empty()) v->message = last.empty;
    if (!v->grid->cards.empty() && !v->grid->find(v->anchor))
      v->anchor = v->grid->cards[std::min(here.index, v->grid->cards.size() - 1)]->id;
  }
  view_ = std::move(v);
}

void RelayBrowse::load() {
  ++generation_;
  waits_ = 0;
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
  if (view_ && view_->grid && !restoring_ && Clock::now() - view_->grid->fetched >= kFresh) refresh();
}

RelayBrowse::Clock::time_point RelayBrowse::nextWake() const {
  return visible_ && fetch_ == Fetch::Waiting ? again_ : Clock::time_point::max();
}

std::optional<std::string> RelayBrowse::request(Clock::time_point now) {
  if (!visible_ || !(fetch_ == Fetch::Pending || (fetch_ == Fetch::Waiting && now >= again_))) return {};
  fetch_ = Fetch::Reading;
  const auto& v = *view_;
  const auto& grid = restoring_ ? restoring_ : v.grid;
  auto& here = trail().back();
  const auto& cursor = grid && !grid->pages.empty() ? grid->pages.back()->next : here.cursor;
  if (cursor.empty() && v.section->categories && v.to.kind == Kind::Root)
    here.recent = devices_[id_].sources.at(v.source->id).recent;
  return browseRequest(*v.source, *v.section, v.to, cursor, here.recent);
}

void RelayBrowse::answer(uint64_t generation, Page page, Clock::time_point now) {
  if (generation != generation_ || fetch_ != Fetch::Reading) return;
  fetch_ = Fetch::Idle;
  if (page.state == State::Loading && ++waits_ <= 10) {
    fetch_ = Fetch::Waiting;
    again_ = now + std::chrono::seconds(2);
    return;
  }
  const bool partial = page.state == State::Failed && !page.items.empty();
  if (page.state != State::Ready && !partial) {
    restoring_.reset();
    publish(page.state == State::Needs ? State::Needs : State::Failed, page.message, view_->grid);
    return;
  }
  auto grid = std::make_shared<Grid>();
  if (restoring_) {
    *grid = *restoring_;
    restoring_.reset();
  } else if (view_->grid) {
    *grid = *view_->grid;
  }
  if (grid->pages.empty()) grid->fetched = now;
  if (partial) page.next.clear();
  if (page.next == trail().back().cursor) page.next.clear();
  for (const auto& earlier : grid->pages)
    if (earlier->next == page.next) page.next.clear();
  grid->pages.push_back(std::make_shared<const Page>(std::move(page)));
  for (const auto& c : grid->pages.back()->items)
    if (grid->index.emplace(c.id, grid->cards.size()).second) grid->cards.push_back(&c);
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
