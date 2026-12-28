// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_sources.h"

#include "location.h"
#include "menu_movietv.h"
#include "menu_relay.h"
#include "menu_stash.h"
#include "menu_style.h"

#include <cstdlib>

namespace {

constexpr auto kSections = SidebarPreferences::kSections;
constexpr const char* kFiles = "files";
constexpr const char* kNetwork = "network";
constexpr const char* kPinned = "pinned";
constexpr const char* kOffline = "offline";
constexpr double kSectionStep = kNavRowH + kit::kSpacePiece;
constexpr double kChildStep = kPlaceRowH + kit::kSpacePiece;
constexpr double kSettingsY = kBrowserHeight - kNavTop - kNavRowH;

template <class Row>
void arrange(std::vector<Row>& rows, const SidebarPreferences& preferences, const std::string& scope) {
  if (rows.empty()) return;
  std::vector<std::string> ids;
  for (auto& row : rows) {
    row.hidden = preferences.hidden(scope, row.id);
    ids.push_back(row.id);
  }
  const auto order = preferences.order(scope, ids);
  if (ids == order) return;
  std::unordered_map<std::string, size_t> index;
  for (size_t i = 0; i < ids.size(); ++i) index.emplace(ids[i], i);
  std::vector<Row> sorted;
  sorted.reserve(order.size());
  for (const auto& id : order) sorted.push_back(std::move(rows[index.at(id)]));
  rows.swap(sorted);
}

struct FolderOwner {
  std::string section;
  const Places::Place* place = nullptr;
};

// A remote pin owns its subfolders too. Keep the nearest visible pin,
// matching a whole path component (Films and Films2 can be siblings).
FolderOwner folderOwner(const Places& places, const SidebarPreferences& preferences, const std::string& dir) {
  const bool remoteFolder = remote::isRemote(dir);
  const Places::Place* nearest = nullptr;
  for (const auto& p : places.places()) {
    if (p.hidden || p.path.empty()) continue;
    if (dir == p.path) return {kFiles, &p};
    if (!remoteFolder || dir.size() <= p.path.size() || dir.compare(0, p.path.size(), p.path) != 0) continue;
    if (p.path.back() != '/' && dir[p.path.size()] != '/') continue;
    if (!nearest || p.path.size() > nearest->path.size()) nearest = &p;
  }
  if (!remoteFolder || nearest) return {kFiles, nearest};
  // Before the pins arrive, either section could own the folder.
  if (!places.ready() && !preferences.hidden(kSections, kFiles)) return {kFiles};
  return {kNetwork};
}

// When a list overflows, its last slot belongs to its own arrows. The
// anchor is an item id so the same item stays in view as the list changes.
template <class Row>
struct Rows {
  std::vector<const Row*> visible;
  int first = 0, size = 0;
  int count() const { return static_cast<int>(visible.size()); }
  int end() const { return std::min(first + size, count()); }
  bool paged() const { return size < count(); }
  bool shows(const Row* row) const {
    return std::find(visible.begin() + first, visible.begin() + end(), row) != visible.begin() + end();
  }

  Rows(const std::vector<Row>& rows, int capacity, const std::string& anchor) {
    if (!capacity) return;
    for (const auto& row : rows)
      if (!row.hidden) visible.push_back(&row);
    size = count();
    if (size <= capacity) return;
    size = capacity - 1;
    for (int i = 0; i < count(); ++i)
      if (visible[i]->id == anchor) first = i / size * size;
  }
};

}  // namespace

std::vector<Menu::Impl::NavSource> Menu::Impl::navSources() {
  const auto& t = text();
  const auto& nav = navigation_;
  std::vector<NavSource> sources;
  auto simple = [&](const char* id, const char* label, Icon icon, bool selected, std::function<void()> open) {
    sources.push_back({id, label, icon, {"home", label, icon, selected, std::move(open)}});
  };
  const auto owner = page_ == Page::Files ? folderOwner(nav.places, nav.preferences, directory()) : FolderOwner{};
  simple(kFiles, t.fileExplorer, Icon::Folder, owner.section == kFiles && !owner.place, [this] {
    // Resuming an unpinned share would leave Network selected and Places folded.
    if (fileSection() != kNetwork) return showFileBrowser();
    const char* home = std::getenv("HOME");
    refreshPlaces();
    openPlace(home ? home : "/");
  });
  auto& files = sources.front();
  files.detail = NavSource::Detail::Places;
  for (const auto& p : nav.places.places()) {
    if (hides(p.path)) continue;
    files.children.push_back({p.path, p.label, placeIcon(p.kind), owner.place == &p,
                              [this, path = p.path] { openPlace(path); }, {}, p.hidden});
    if (!p.available) files.children.back().open = {};
  }
  simple(kNetwork, t.network.nav, Icon::Globe, page_ == Page::Network || owner.section == kNetwork,
         [this] { showNetwork(); });
  simple(kPinned, t.library, Icon::Library, page_ == Page::Library, [this] { showLibrary(); });
  if (offline_) simple(kOffline, t.offline.nav, Icon::Download, page_ == Page::Offline, [this] { showOffline(); });
  if (view_.relay) sources.push_back(RelayPages::source(*this));
  if (stash_) sources.push_back(StashPages::source(*this));
  MovieTvPages::sources(*this, sources);
  if (view_.appLock.hiding && nav.places.ready() && sources.front().children.empty()) sources.erase(sources.begin());
  arrange(sources, nav.preferences, kSections);
  for (auto& s : sources)
    if (s.detail != NavSource::Detail::Places) arrange(s.children, nav.preferences, s.id);
  return sources;
}

std::string Menu::Impl::fileSection() const {
  const auto& dir = directory().empty() ? files_.startDirectory : directory();
  if (dir.empty() && remote::isRemote(view_.currentFile))
    return folderOwner(navigation_.places, navigation_.preferences, parentFolder(view_.currentFile)).section;
  return folderOwner(navigation_.places, navigation_.preferences, dir).section;
}

bool Menu::Impl::sectionHidden(Page page) const {
  auto hidden = [&](const std::string& id) { return navigation_.preferences.hidden(kSections, id); };
  if (page == Page::Files) return hidden(fileSection());
  if (page == Page::Network) return hidden(kNetwork);
  if (page == Page::Library) return hidden(kPinned);
  if (page == Page::Offline) return !offline_ || hidden(kOffline);
  if (page == Page::Relay) return hides("relay") || hidden("relay");
  if (page == Page::MovieTv) return !movieTv_ || hides(movieTv_->serverId) || hidden(movieTv_->serverId);
  if (kPages[static_cast<int>(page)].is & PageKind::kStash)
    return !stash_ || !stashMenu_ || hidden(mediaServer(stashMenu_->kind).id());
  return false;
}

void Menu::Impl::showFirstSource() {
  for (const auto& s : navSources())
    if (!s.hidden) return s.home.open();
  showPage(Page::Sources);
}

const Menu::Impl::NavSource::Row* Menu::Impl::NavSource::selected() const {
  for (const auto& child : children)
    if (child.selected) return &child;
  return home.selected ? &home : nullptr;
}

const Menu::Impl::NavSource::Row& Menu::Impl::NavSource::folded(const Navigation& nav) const {
  const auto last = nav.lastPage.find(id);
  if (last != nav.lastPage.end() && last->second == home.id) return home;
  const Row* first = nullptr;
  const Row* preferred = nullptr;
  for (const auto& child : children) {
    if (child.hidden || !child.open) continue;
    if (last != nav.lastPage.end() && child.id == last->second) return child;
    if (!first) first = &child;
    if (child.id == initial) preferred = &child;
  }
  if (initial && first) return preferred ? *preferred : *first;
  return home;
}

void Menu::Impl::editSidebar() {
  auto& nav = navigation_;
  if (page_ == Page::Sidebar) return;
  nav.editor.from = page_;
  nav.editor.preview = nav.browsing;
  for (const auto& s : navSources()) {
    if (s.detail == NavSource::Detail::None || !s.selected()) continue;
    if (nav.editor.selected != s.id) nav.editor.childOffset = 0;
    nav.editor.selected = s.id;
    break;
  }
  nav.editor.reveal = nav.editor.selected;
  showPage(Page::Sidebar);
}

void Menu::Impl::finishSidebar() {
  if (navigation_.allHidden) return showPage(Page::Sources);
  if (navigation_.editor.from == Page::Info && !view_.currentFile.empty() && !view_.photo) return showInfo();
  if (sectionHidden(navigation_.editor.from)) return showFirstSource();
  const auto section = settingsPages_.section;
  showBrowser();
  if (settingsShown()) settingsPages_.section = section;
}

void Menu::Impl::layoutSidebar() {
  const auto sources = navSources();
  // Both columns follow the same move. The editor consumes the reveal
  // and may choose a new section if the old one has disappeared.
  auto& editor = navigation_.editor;
  auto& section = editor.preview[kSections];
  if (editor.reveal) {
    section = *editor.reveal;
    if (editor.revealChild) editor.preview[section] = *editor.revealChild;
  }
  const auto before = editor.selected;
  pageScrollMax_ = 0;
  layoutSidebarPage(sources);
  if (editor.selected && before != editor.selected) section = *editor.selected;
  layoutNavigation(sources);
}

struct Menu::Impl::Sidebar {
  template <class T>
  static void pager(Impl& m, const Rows<T>& rows, double y, std::string& anchor, bool places = false);
  static void place(Impl& m, Button& button, const NavSource::Row& row);
  static void draw(Impl& m, const NavSource& source, double& y, int room, Navigation::Anchors& anchors);
};

template <class T>
void Menu::Impl::Sidebar::pager(Impl& m, const Rows<T>& rows, double y, std::string& anchor, bool places) {
  if (!rows.paged()) return;
  const auto& t = m.text();
  constexpr double left = kNavLeft + kNavIndent, right = kNavLeft + kNavWidth - kNavButton;
  for (bool next : {false, true}) {
    const char* tip = next ? (places ? t.morePlaces : t.relay.more) : (places ? t.previousPlaces : t.back);
    const int to = rows.first + (next ? rows.size : -rows.size);
    const bool disabled = to < 0 || to >= rows.count();
    auto move = [&anchor, id = disabled ? anchor : rows.visible[to]->id] {
      anchor = id;
      return MenuCommand{};
    };
    Button& b = m.addRound(next ? Icon::Chevron : Icon::ChevronLeft, tip, move, next ? right : left, y, kNavButton);
    b.panel = kBrowser;
    b.bare = true;
    b.iconSize = 26;
    b.disabled = disabled;
  }
  const int current = rows.first / rows.size, total = (rows.count() + rows.size - 1) / rows.size;
  if (total > 10) {
    const auto label = std::to_string(current + 1) + " / " + std::to_string(total);
    const double w = m.textWidth(label, kit::kPlaceSize, false) + 2;
    m.addLabel((left + kNavButton + right - w) / 2, y, w, kNavButton, label, kit::kPlaceSize, true);
    return;
  }
  Button dots;
  dots.panel = kBrowser;
  dots.part = PartKind::List;
  dots.look = static_cast<int>(ListLook::PagerDots);
  dots.x = left + kNavButton;
  dots.y = y;
  dots.w = right - dots.x;
  dots.h = kNavButton;
  dots.sliderValue = current;
  dots.sliderMax = total;
  m.buttons_.push_back(dots);
}

void Menu::Impl::Sidebar::place(Impl& m, Button& button, const NavSource::Row& row) {
  const auto& t = m.text();
  button.disabled = !row.open;
  const bool pinned = m.navigation_.places.pinned(row.id);
  if (pinned) button.inner = kPlaceRowH;
  if (m.textWidth(row.label, button.fontSize, false) > m.navLabelWidth(button)) button.tooltip = row.label + "\n";
  button.tooltip += row.id;
  if (m.offline_ && m.offline_->serverDown(row.id)) {
    button.crossed = true;
    button.tooltip += std::string("\n") + t.offline.serverDown;
  }
  if (!pinned) return;
  // The pin stays usable even while the folder is unavailable.
  constexpr double pin = 40;
  Button& unpin = m.addRound(Icon::Pin, t.unpinFolder, [&m, path = row.id] {
    if (m.navigation_.places.pinned(path)) {
      m.navigation_.places.togglePin(path);
      m.refreshPlaces();
    }
    return MenuCommand{};
  }, kNavLeft + kNavWidth - 4 - pin, button.y + (kPlaceRowH - pin) / 2, pin);
  unpin.panel = kBrowser;
  unpin.bare = true;
  unpin.part = PartKind::List;
  unpin.look = static_cast<int>(ListLook::PlacePin);
  unpin.iconSize = 22;
  unpin.tooltip = row.id + "\n";
  if (!row.open) unpin.tooltip += std::string(t.folderUnavailable) + "\n";
  unpin.tooltip += t.unpinFolder;
}

void Menu::Impl::Sidebar::draw(Impl& m, const NavSource& s, double& y, int room, Navigation::Anchors& anchors) {
  const auto* selected = s.selected();
  const bool expanded = m.page_ == Page::Sidebar ? m.navigation_.editor.selected == s.id : selected != nullptr;
  const bool places = s.detail == NavSource::Detail::Places;
  if (!expanded) room = 0;
  else if (places) room = std::min(kNavPlaces, room);
  auto open = [&](const NavSource::Row& target) {
    // Data can change between layout and click. Resolve both ids against
    // the current providers before applying the action.
    return [&m, section = s.id, id = target.id] {
      for (const auto& source : m.navSources()) {
        if (source.id != section || source.hidden) continue;
        if (source.home.id == id) return source.home.open();
        for (const auto& child : source.children)
          if (child.id == id && !child.hidden && child.open) return child.open();
      }
    };
  };
  auto& anchor = anchors[s.id];
  const Rows<NavSource::Row> rows(s.children, room, anchor);
  const auto& target = room ? s.home : s.folded(m.navigation_);
  Button& heading = m.navRow(s.title, s.icon, selected && !rows.shows(selected), y, false, open(target));
  if (y == kNavTop && m.view_.appLock.sources) heading.w -= kNavRowH + kit::kSpaceTight;  // beside the padlock
  if (s.id == kOffline && m.offline_) {
    const auto shown = m.downloads();
    const auto toGo = std::count_if(shown.begin(), shown.end(), [](const auto* d) { return !d->done(); });
    if (toGo > 0) heading.badge = stashNumber(toGo);
  }
  if (m.textWidth(s.title, heading.fontSize, false) > m.navLabelWidth(heading)) heading.tooltip = s.title;
  if (s.id == kNetwork && m.offline_ && m.offline_->allServersDown() && !m.networkServers().empty()) {
    heading.crossed = true;
    heading.tooltip = m.text().offline.serverDown;
  }
  y += kSectionStep;
  if (!room) return;
  if (!rows.paged() && rows.visible.size() == s.children.size()) m.navigation_.fullyShown.insert(s.id);
  pager(m, rows, y + rows.size * kChildStep, anchor, places);
  for (int i = rows.first; i < rows.end(); ++i) {
    const auto& child = *rows.visible[i];
    Button& b = m.navRow(child.label, child.icon, child.selected, y + (i - rows.first) * kChildStep, true, open(child));
    b.thumbPath = child.thumbPath;
    if (places) place(m, b, child);
    else if (m.textWidth(child.label, b.fontSize, false) > m.navLabelWidth(b)) b.tooltip = child.label;
  }
  y += (rows.size + rows.paged()) * kChildStep;
}

void Menu::Impl::layoutNavigation(const std::vector<NavSource>& sources) {
  auto& nav = navigation_;
  const bool editing = page_ == Page::Sidebar;
  auto& anchors = editing ? nav.editor.preview : nav.browsing;
  auto& anchor = anchors[kSections];
  if (!editing) {
    for (const auto& s : sources) {
      const auto* row = s.selected();
      if (!row || s.hidden) continue;
      const auto& id = row->hidden ? s.home.id : row->id;
      if (nav.current != s.id || nav.lastPage[s.id] != id) {
        anchor = s.id;
        anchors[s.id] = id;
      }
      nav.current = s.id;
      nav.lastPage[s.id] = id;
    }
  }
  nav.stashCardY.reset();
  nav.fullyShown.clear();
  const bool card = !stash_ && view_.stash->card;
  const double bottom = kSettingsY - 12 - (card ? 136 : 0);
  const int capacity = static_cast<int>((bottom - kNavTop - 3 * kChildStep) / kSectionStep);
  const Rows<NavSource> headings(sources, capacity, anchor);
  nav.allHidden = headings.count() == 0;
  const int slots = headings.size + headings.paged();
  const int room = static_cast<int>((bottom - kNavTop - slots * kSectionStep) / kChildStep);
  double y = kNavTop;
  for (int i = headings.first; i < headings.end(); ++i)
    Sidebar::draw(*this, *headings.visible[i], y, room, anchors);
  Sidebar::pager(*this, headings, bottom - kNavButton, anchor);
  if (view_.appLock.sources) layoutPadlock();
  if (card) StashPages::layoutCard(*this, kNavLeft, kNavWidth, kSettingsY - 12);
  Button& settings = navRow(text().settings, Icon::Settings, settingsShown(), kSettingsY, false,
                            [this] { showSettings(); });
  settings.w -= kNavRowH + kit::kSpaceTight;
  if (textWidth(settings.label, settings.fontSize, false) > navLabelWidth(settings)) settings.tooltip = settings.label;
  Button& edit = addRound(Icon::Pencil, text().places.edit, [this] {
    editSidebar();
    return MenuCommand{};
  }, kNavLeft + kNavWidth - kNavRowH, kSettingsY, kNavRowH);
  edit.panel = kBrowser;
  edit.nav = true;
  edit.on = editing;
  edit.radius = kit::kCorner;
  edit.iconSize = 24;
}
