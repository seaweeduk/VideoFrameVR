// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_relay.h"

#include "app_dirs.h"
#include "relay_link.h"
#include "library.h"
#include "menu_list_parts.h"
#include "menu_sources.h"
#include "menu_style.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <set>
#include <system_error>
#include <thread>

namespace {

constexpr double kPopPad = 12;     // the More list's box around its rows (as toolsSort()'s)
constexpr double kPopMostW = 640;
constexpr int kHeadingSize = 30, kCodeSize = 44, kNoticeHintSize = 24;
constexpr double kNoticeIcon = 72;
// The pictures kept in memory beyond those wanted: about 32 cards' at the
// grid's size (a copy about 660 × 371 pixels, 1 MB). Stash's covers have
// 192 MiB.
constexpr size_t kPictureBudget = 32u << 20;
constexpr char kPictureKey[] = "relay-picture:";

// A picture's address as the cache's id (and version): 16 hex digits of
// its 64-bit FNV-1a.
std::string addressId(const std::string& url) {
  uint64_t h = 0xcbf29ce484222325ull;
  for (const unsigned char c : url) {
    h ^= c;
    h *= 0x100000001b3ull;
  }
  char text[17];
  std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h));
  return text;
}

ImageCache::Request pictureRequest(const std::string& url, int width) {
  ImageCache::Request r;
  r.kind = ImageCache::Kind::Cover;
  r.id = addressId(url);
  r.url = url;
  r.width = width;
  return r;
}

int rasterWidth(double w) { return static_cast<int>(std::ceil(w * menu_geometry::kRasterScale)); }

constexpr double kChannelSize = 76, kResultWidth = 224, kAvatar = 34;
constexpr int kExactNameSize = 28;
constexpr double kExactNameMax = 520;

ListLook cardLook(const relay::Card& item, bool search, bool afterExact) {
  if (item.kind == relay::Card::Kind::Category) return ListLook::Category;
  if (item.kind == relay::Card::Kind::Channel) return item.exact ? ListLook::ExactChannel : ListLook::Channel;
  if (afterExact && item.live) return ListLook::ChannelLive;
  return search && item.live ? ListLook::LiveResult : ListLook::Video;
}

int columns(ListLook look) {
  if (look == ListLook::Category) return 7;
  if (look == ListLook::LiveResult || look == ListLook::ExactChannel || look == ListLook::ChannelLive) return 1;
  return kGalleryColumns;
}

double cardWidth(ListLook look) {
  return (kListWidth + kGalleryGap) / columns(look) - kGalleryGap;
}

double pictureWidth(ListLook look) {
  if (look == ListLook::Channel) return kChannelSize;
  if (look == ListLook::ExactChannel) return 84;
  if (look == ListLook::ChannelLive) return 300;
  if (look == ListLook::LiveResult) return kResultWidth;
  return cardWidth(look) - 2 * kCardIn;
}

double pictureHeight(ListLook look) {
  if (look == ListLook::Channel || look == ListLook::ExactChannel) return pictureWidth(look);
  return std::round(pictureWidth(look) * (look == ListLook::Category ? 4.0 / 3 : 9.0 / 16));
}

double cardHeight(ListLook look) {
  if (look == ListLook::Channel) return kChannelSize + 36;
  if (look == ListLook::ExactChannel) return pictureHeight(look) + 2 * kit::kSpace;
  if (look == ListLook::LiveResult || look == ListLook::ChannelLive) return pictureHeight(look) + 2 * kCardIn;
  const double creator = look == ListLook::Video ? kPlaceRowH + kit::kSpacePiece : 0;
  return 2 * kCardIn + pictureHeight(look) + kCardNameGap + 2 * kCardLine + creator;
}

using Browse = relay::BrowseAction;
using Kind = relay::Destination::Kind;
using State = relay::Page::State;

bool needsSubscriptions(const relay::BrowseView& v) {
  return v.state == State::Needs && v.to.kind == Kind::Root && v.source && v.source->id == "youtube" &&
         !v.source->search.empty() && v.section && v.section->id == "subs" && (!v.grid || v.grid->cards.empty());
}

bool exactMatch(const relay::BrowseView& v) {
  return v.to.kind == Kind::Search && v.grid && !v.grid->cards.empty() && v.grid->cards.front()->exact;
}

}  // namespace

std::string Menu::Impl::RelayPages::named(const char* sentence, const std::string& name) {
  char text[512];
  std::snprintf(text, sizeof(text), sentence, name.c_str());
  return text;
}

MenuCommand Menu::Impl::RelayPages::navigate(Action type, uint64_t visit, std::string id, std::string option) {
  MenuCommand command{MenuCommand::BrowseRelay};
  Browse action{type, visit, std::move(id)};
  action.option = std::move(option);
  command.browse = std::make_shared<Browse>(std::move(action));
  return command;
}

RelayMenu& Menu::Impl::RelayPages::state(Impl& m) {
  if (!m.relay_) m.relay_ = std::make_unique<RelayMenu>();
  return *m.relay_;
}

Menu::Impl::NavSource Menu::Impl::RelayPages::source(Impl& m) {
  const auto& v = state(m).shown;
  const bool active = m.page_ == Page::Relay;
  const auto count = v && v->directory ? v->directory->sources.size() : 0;
  NavSource nav{"relay", m.text().relay.section, Icon::Computer, {}};
  nav.home = {"", nav.title, nav.icon, active && count <= 1, [&m] {
    if (!showAgain(m)) return;
    if (m.view_.relayStatus.local != RelayStatus::Local::Hidden)
      m.queueCommand({MenuCommand::VisitRelay});
  }};
  if (count == 1) return nav;
  nav.detail = NavSource::Detail::Sources;
  if (!v || !v->directory) {
    nav.emptyNote = notice(m).heading;
    return nav;
  }
  for (const auto& source : v->directory->sources) {
    nav.children.push_back({source.id, source.name, serviceIcon(source.id), active && v->source == &source,
                            [&m, visit = v->visit, id = source.id] {
      const auto& current = m.view_.relayLists->browse;
      if (!current || current->visit != visit || !showAgain(m)) return;
      m.queueCommand(navigate(Action::Source, visit, id));
    }, source.iconKey});
  }
  return nav;
}

void Menu::Impl::RelayPages::show(Impl& m) {
  m.showPage(Page::Relay);
  state(m).restore = true;
  follow(m);
}

bool Menu::Impl::RelayPages::showAgain(Impl& m) {
  if (!m.view_.relay) return false;
  show(m);
  return true;
}

bool Menu::Impl::RelayPages::setupOffered(const Impl&) { return true; }

MenuCommand Menu::Impl::RelayPages::setUp(Impl& m) {
  auto& devices = state(m).devices;
  devices = {};
  devices.view = RelayMenu::Devices::View::Setup;
  m.openDialog(Dialog::Relay, "");
  return {};
}

const char* Menu::Impl::RelayPages::localSetupStatus(const Impl& m) {
  using Local = RelayStatus::Local;
  using Tools = RelayStatus::Tools;
  using Phase = RelayInstallStatus::Phase;
  const auto& s = m.view_.relayStatus;
  const auto& t = m.text().relay;
  const auto phase = s.install.phase;
  if (phase == Phase::Downloading || phase == Phase::Verifying) return t.installing;
  if (s.local == Local::Failed || phase == Phase::RemovalFailed || phase == Phase::Network || phase == Phase::Invalid ||
      phase == Phase::Storage || phase == Phase::NoRelease || phase == Phase::Busy) return t.setupFailed;
  if (s.local == Local::Starting) return t.installing;
  if (s.onDevice || s.local == Local::Ready || s.local == Local::Idle) {
    if (s.tools == Tools::Failed) return t.setupFailed;
    return s.tools == Tools::Ready ? t.ready : t.installing;
  }
  // A bundled executable alone says nothing about the first tools download.
  return s.install.active() && !s.install.bundled ? t.ready : nullptr;
}

std::string Menu::Impl::RelayPages::setupStatus(const Impl& m) {
  if (!m.view_.relay) return {};
  const auto& s = m.view_.relayStatus;
  const auto& t = m.text().relay;
  if (s.saveFailed) return t.setupFailed;
  if (const auto* local = localSetupStatus(m)) {
    if (local != t.ready) return local;
    if (s.onDevice || s.saved.empty()) return std::string(t.local) + " · " + local;
  }
  if (s.link == RelayStatus::Link::Connected) return named(t.connected, s.name);
  if (!s.saved.empty()) {
    const auto& pc = s.saved.front();
    return pc.name + " · " + (pc.online ? t.online : t.offline);
  }
  return {};
}

// Its place is kept as it is laid out; the pictures it wanted go back to
// the cache's budget.
void Menu::Impl::RelayPages::leave(Impl& m) {
  if (!m.relay_) return;
  RelayMenu& st = *m.relay_;
  if (m.view_.relaySources && st.caller != RelayMenu::Caller::Returning)
    m.queueCommand({MenuCommand::CloseRelaySources});
  st.caller = RelayMenu::Caller::Browser;
  clearInput(m);
  st.draft = {};
  setPictures(st, {});
}

// The header row and the tools row over the cards (or over what the page
// says instead), or over where the link stands while it has no lists.
void Menu::Impl::RelayPages::layout(Impl& m) {
  RelayMenu& st = state(m);
  m.contentEdges();
  st.marks.clear();
  m.listShowsFolder_ = false;
  m.listColumns_ = false;
  if (st.input) {
    layoutSources(m);
    return;
  }
  const auto* v = st.shown.get();
  const bool tabs = v && v->source;
  const bool editing = m.editingFilter();
  m.list_.top = tabs ? kGridTop : kBrowserToolsY;
  m.list_.bottom = editing ? kKeyboardY - 16 : kListBottom;
  if (tabs && v->grid && !v->grid->cards.empty()) {
    const auto first = m.buttons_.size();
    if (!editing && v->tail == relay::Tail::Partial) {
      // Keep the working results visible and put their retry above them.
      layoutTail(m, *v, m.list_.top + kit::kSpacePiece);
      m.list_.top += RelayMenu::kTailHeight;
    }
    layoutGrid(m, *v);
    if (editing) {
      // Shaded results provide context for the edit. A stray press must
      // not start playback or navigate away with a draft on the keyboard.
      for (size_t i = first; i < m.buttons_.size(); ++i) m.buttons_[i].action = {};
      Button shade;
      shade.panel = kBrowser;
      shade.part = PartKind::List;
      shade.look = static_cast<int>(ListLook::SearchShade);
      shade.x = m.list_.left;
      shade.y = m.list_.top;
      shade.w = kListWidth;
      shade.h = m.list_.bottom - shade.y;
      m.buttons_.push_back(shade);
    }
    m.addScrollbar();
  } else {
    setPictures(st, {});
    m.list_.count = 0;
    m.list_.rows = 1;
    if (tabs && v->to.kind == Kind::Search && v->state == State::Ready) layoutEmptySearch(m, *v);
    else layoutNoticeActions(m);
  }
  layoutHeader(m, v);
  if (tabs) layoutTools(m, *v);
  if (editing) m.layoutKeyboard();
}

void Menu::Impl::RelayPages::layoutHeader(Impl& m, const relay::BrowseView* v) {
  const RelayStatus& s = m.view_.relayStatus;
  const RelayStrings& t = m.text().relay;
  std::string status;
  if (s.onDevice && s.tools != RelayStatus::Tools::Ready)
    status = s.progress;
  else if (v && m.view_.relayLists->reading == RelayLists::Reading::Failed)
    status = named(t.listsFailed, s.name.empty() ? t.name : s.name);
  else if (v && v->grid && v->tail == relay::Tail::None && v->state != State::Ready)
    status = v->state == State::Loading ? m.text().loading : v->message.empty() ? t.browseFailed : v->message;
  else if (v && v->grid && !m.editingFilter())
    status = resultCount(m, *v);
  double titleRight = kContentRight;
  if (s.link == RelayStatus::Link::Connected) {
    if (s.onDevice) {
      auto& sources = m.headerButton(titleRight, t.sources, [] { return MenuCommand{MenuCommand::OpenRelaySources}; });
      sources.part = PartKind::List;
      sources.look = static_cast<int>(ListLook::Sources);
      sources.w += 38;
      sources.x -= 38;
      titleRight = sources.x - kit::kSpace;
    }
    const auto choose = s.install.phase == RelayInstallStatus::Phase::Unavailable ? t.choosePc : t.chooseRelay;
    Button& pc = m.headerButton(titleRight, s.onDevice ? t.local : s.name.empty() ? choose : s.name,
                                [&m] { return picker(m); });
    pc.tooltip = choose;
    pc.part = PartKind::List;
    pc.look = static_cast<int>(ListLook::Device);
    pc.bare = pc.dimInk = true;
    if (pc.w > 460) {
      pc.x += pc.w - 460;
      pc.w = 460;
      titleRight = pc.x - kit::kSpaceTight;
      pc.tooltip = pc.label;
    }
  }
  if (s.onDevice && s.tools == RelayStatus::Tools::Failed)
    m.headerButton(titleRight, m.text().network.tryAgain, [] { return MenuCommand{MenuCommand::RetryRelayTools}; });
  if (s.recover && s.local != RelayStatus::Local::Stopping)
    m.headerButton(titleRight, t.recover, [] { return MenuCommand{MenuCommand::RecoverRelayItem}; });
  if (!v || !v->source) {
    m.contentTitle(t.section, "", titleRight, status);
    return;
  }
  if (v->state == State::Failed && (v->tail == relay::Tail::None || v->grid->cards.empty()) && !m.editingFilter())
    m.headerButton(titleRight, m.text().network.tryAgain, [visit = v->visit] { return navigate(Action::Retry, visit); });
  const auto& sources = v->directory->sources;
  const bool showPicker = sources.size() > 1 && !m.navigation_.showsAllChildren("relay");
  if (showPicker) {
    const double edge = titleRight;
    auto& pick = m.headerButton(titleRight, v->source->name, [&m] {
      m.openList_.toggle(Dropdown::RelaySources);
      return MenuCommand{};
    });
    pick.opens = Dropdown::RelaySources;
    pick.part = PartKind::Select;
    pick.icon = serviceIcon(v->source->id);
    pick.thumbPath = v->source->iconKey;
    pick.w = std::clamp(pick.w + 70, 178.0, 300.0);
    pick.x = edge - pick.w;
    pick.tooltip = pick.label;
    titleRight = pick.x - kit::kSpaceTight;
    if (m.openList_.is(Dropdown::RelaySources)) {
      std::vector<ToolPiece> choices;
      for (const auto& src : sources) {
        auto& piece = choices.emplace_back();
        piece.label = src.name;
        piece.icon = serviceIcon(src.id);
        piece.thumbPath = src.iconKey;
        piece.chosen = &src == v->source;
        piece.action = [visit = v->visit, id = src.id] { return navigate(Action::Source, visit, id); };
      }
      layoutChoices(m, pick, choices);
    }
  }
  if (v->back || v->to.kind == Kind::Search || m.editingFilter()) {
    layoutTrail(m, *v, titleRight, status);
  } else if (showPicker) {
    m.contentTitle(t.section, v->to.title, titleRight, status);
  } else {
    const auto& name = v->source->name;
    m.contentTitle(m.textWidth(name, kit::kTitleSize, true) < titleRight - kContentLeft - 80 ? name : t.section,
                   v->to.title, titleRight, status);
  }
}

void Menu::Impl::RelayPages::layoutTrail(Impl& m, const relay::BrowseView& v, double right,
                                         const std::string& status) {
  auto& back = m.addRound(Icon::Arrow, m.text().back, [&m, visit = v.visit] {
    if (!m.editingFilter()) return navigate(Action::Back, visit);
    stopEditing(m);
    return MenuCommand{};
  }, kContentLeft, kBrowserRowY, kBrowserRowH);
  back.panel = kBrowser;
  back.bare = true;
  back.iconSize = 28;
  const auto& name = v.source->name;
  const double left = kContentLeft + kBrowserRowH + kit::kSpaceTight;
  const double w = std::min(300.0, m.textWidth(name, kit::kRowSize, false) + 4);
  m.addLabel(left, kBrowserRowY, w, kBrowserRowH, name, kit::kRowSize, true);
  Button crumb;
  crumb.panel = kBrowser;
  crumb.part = PartKind::List;
  crumb.look = static_cast<int>(ListLook::Breadcrumb);
  crumb.x = left + w + kit::kSpaceTight;
  crumb.y = kBrowserRowY;
  crumb.h = kBrowserRowH;
  crumb.w = std::max(60.0, right - crumb.x - kit::kSpace);
  crumb.label = m.editingFilter() || v.to.kind == Kind::Search ? m.text().relay.search : v.to.title;
  crumb.detail = status;
  if (!m.editingFilter() && !state(m).channelPicture.empty()) crumb.thumbPath = kPictureKey + state(m).channelPicture;
  if (!m.editingFilter() && v.to.kind == Kind::Search && v.tail != relay::Tail::Partial && v.grid &&
      !v.grid->cards.empty() && !v.grid->cards.front()->format.empty())
    crumb.byline = m.text().relay.mixed;
  m.pageHead_ = {};
  m.buttons_.push_back(std::move(crumb));
}

// Long menus fill down, then across, inside the page.
void Menu::Impl::RelayPages::layoutChoices(Impl& m, const Button& opener, const std::vector<ToolPiece>& choices) {
  constexpr double step = strip::kListItemH + kit::kSpacePiece;
  const double y = opener.y + opener.h + kit::kSpacePiece + kit::kSpaceTight + kPopPad;
  const int rows = static_cast<int>((m.list_.bottom - kPopPad - y + kit::kSpacePiece) / step);
  const int columns = (static_cast<int>(choices.size()) + rows - 1) / rows;
  const double gaps = (columns - 1) * kit::kSpaceTight;
  double w = 300 - 2 * kPopPad;
  for (const auto& p : choices)
    w = std::max(w, m.textWidth(p.label, kit::kRowSize, false) + (p.icon == Icon::None ? 72 : 110));
  w = std::min({w, kPopMostW, (kContentRight - kContentLeft - 2 * kPopPad - gaps) / columns});
  const double x = std::min(opener.x + kPopPad, kContentRight - kPopPad - columns * w - gaps);
  for (size_t k = 0; k < choices.size(); ++k) {
    Button e = m.textButton(choices[k].label, choices[k].icon, [&m, choose = choices[k].action] {
      m.openList_.close();
      return choose();
    }, choices[k].chosen);
    e.panel = kBrowser;
    e.thumbPath = choices[k].thumbPath;
    e.popup = true;
    e.part = PartKind::ListItem;
    e.fontSize = kit::kRowSize;
    e.radius = kit::kCorner;
    e.x = x + (k / rows) * (w + kit::kSpaceTight);
    e.y = y + (k % rows) * step;
    e.w = w;
    e.h = strip::kListItemH;
    if (m.shortened(e.label, kit::kRowSize, w - (e.icon == Icon::None ? 72 : 110), 1)) e.tooltip = e.label;
    m.buttons_.push_back(e);
  }
}

// Group boundaries start a new row. Rebuild only when the grid changes,
// including when a continuation finishes the last row of the previous page.
void RelayMenu::arrange(const relay::BrowseView& view) {
  const auto& grid = *view.grid;
  rows.clear();
  rowOf.clear();
  height = 0;
  results = 0;
  const bool scoped = view.to.kind == Kind::Search && view.source->builtIn() && !view.search.scope.empty();
  const bool channels = scoped && view.search.scope == "channels";
  const bool grouped = !scoped || exactMatch(view);
  size_t groupRow = 0;
  for (int i = 0; i < static_cast<int>(grid.cards.size()); ++i) {
    if (!channels || grid.cards[i]->kind == relay::Card::Kind::Channel) ++results;
    const auto& group = grid.cards[i]->group;
    const bool start = !i || (grouped && group != grid.cards[i - 1]->group);
    if (start) groupRow = rows.size();
    if (view.to.kind == Kind::Channel && channelPicture.empty() && grid.cards[i]->channel == view.to.id)
      channelPicture = grid.cards[i]->avatar;
    const auto look = cardLook(*grid.cards[i], view.to.kind == Kind::Search, i && grid.cards[i - 1]->exact);
    if (start || rows.back().look != look || rows.back().end - rows.back().first == columns(look)) {
      const bool titled = grouped && start && !group.empty() && look != ListLook::ExactChannel &&
                          look != ListLook::ChannelLive;
      const double heading = titled ? kListHeaderH + kit::kSpaceTight : 0;
      rows.push_back({i, i, height, heading, look});
      height += heading + cardHeight(look) + kGalleryGap;
    }
    ++rows.back().end;
    ++rows[groupRow].groupSize;
    rowOf.push_back(static_cast<int>(rows.size()) - 1);
  }
  // A pending page, its failure and the end marker all occupy the same slot.
  height += kTailHeight;
}

int RelayMenu::rowAt(double y) const {
  auto after = std::upper_bound(rows.begin(), rows.end(), y, [](double pos, const Row& r) {
    return pos < r.top;
  });
  return std::max(0, static_cast<int>(after - rows.begin()) - 1);
}

void Menu::Impl::RelayPages::layoutGrid(Impl& m, const relay::BrowseView& view) {
  RelayMenu& st = state(m);
  const auto& grid = *view.grid;
  const double x0 = m.list_.left;
  // Mixed results have short channel rows and occasional group headings.
  // Scroll them in list units, keeping the anchor relative to its actual row.
  auto& list = m.list_;
  const auto& top = st.rows.front();
  list.rowHeight = top.heading || view.to.kind == Kind::Search ? kFileRowH : cardHeight(top.look) + kGalleryGap;
  // A partial page uses the footer's space above the cards.
  const double viewport = list.bottom - kGridTop;
  list.rows = std::max(1, static_cast<int>(viewport / list.rowHeight));
  list.count = list.rows + static_cast<int>(std::ceil((st.height - viewport) / list.rowHeight));
  if (st.restore) {
    const auto it = grid.index.find(st.place.path);
    const int row = it == grid.index.end() ? 0 : st.rowOf[it->second];
    const double y = st.rows[row].top;
    const double offset = row ? (y - st.rows[row - 1].top) * st.place.rowsFromTop : 0;
    list.setPosition(std::max(0.0, (y - offset) / list.rowHeight));
    st.restore = false;
  }
  int first, end;
  m.clampScroll(list.count, list.rows, first, end);
  const double scroll = (list.offset + list.fraction) * list.rowHeight;
  first = st.rowAt(scroll);
  end = st.rowAt(scroll + list.bottom - list.top) + 1;
  for (int i = first; i < end; ++i) {
    const auto& row = st.rows[i];
    const double y = list.top + row.top - scroll;
    const double cardW = cardWidth(row.look);
    if (row.heading) {
      auto& title = m.addLabel(x0 + kCardIn, y, kListWidth - kCardIn, row.heading, grid.cards[row.first]->group);
      title.scrolls = true;
      title.staticText = false;
      title.part = PartKind::List;
      title.look = static_cast<int>(ListLook::GroupTitle);
      if (view.to.kind != Kind::Search && grid.pages.back()->next.empty()) title.detail = std::to_string(row.groupSize);
    }
    for (int k = row.first; k < row.end; ++k)
      layoutCard(m, *grid.cards[k], row.look, x0 + (k - row.first) * (cardW + kGalleryGap), y + row.heading, cardW);
  }
  const double footer = list.top + st.height - RelayMenu::kTailHeight - scroll;
  if (!m.editingFilter() && view.tail != relay::Tail::Partial && view.tail != relay::Tail::None && footer < list.bottom)
    layoutTail(m, view, footer);
  wantPictures(m, grid, first, end);
}

void Menu::Impl::RelayPages::layoutCard(Impl& m, const relay::Card& item, ListLook look,
                                       double x, double y, double w) {
  const auto& v = *state(m).shown;
  const bool video = item.kind == relay::Card::Kind::Video;
  Button b;
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = cardHeight(look);
  b.part = PartKind::List;
  b.look = static_cast<int>(look);
  b.radius = kCardCorner;
  b.card = true;
  b.scrolls = true;
  b.label = item.title;
  if (item.kind == relay::Card::Kind::Collection)
    b.icon = Icon::Folder;
  else if (item.picture.empty())
    b.icon = video ? Icon::Video : item.kind == relay::Card::Kind::Channel ? Icon::People : Icon::Grid;
  if (!item.picture.empty()) b.thumbPath = kPictureKey + item.picture;
  b.inner = item.setup && v.to.kind == Kind::Search && m.view_.relayStatus.onDevice ? kPlaceRowH + 8 : 0;
  b.action = [id = item.id, video, visit = v.visit] {
    if (!video) return navigate(Action::Enter, visit, id);
    MenuCommand c{MenuCommand::OpenRelayItem, 0, id};
    c.relayVisit = visit;
    return c;
  };
  if (look == ListLook::ExactChannel || look == ListLook::ChannelLive) {
    b.x += kCardIn;
    b.w -= 2 * kCardIn;
  }
  if (look == ListLook::ExactChannel) {
    layoutExact(m, item, b);
    layoutBadges(m, item, b);
    return;
  }
  const bool compact = look == ListLook::Channel || look == ListLook::LiveResult || look == ListLook::ChannelLive;
  const double textW = compact ? b.w - pictureWidth(look) - 120 - b.inner : b.w - 2 * kit::kSpace;
  if (pango_layout_is_ellipsized(m.textLayout(m.canvases_[kMain].cr(), b.label, kit::kRowSize, true,
                                              textW, compact ? 1 : 2, look == ListLook::Category)))
    b.tooltip = b.label;
  if (look == ListLook::ChannelLive) {
    b.detail = item.viewers.empty() ? item.note : named(m.text().relay.watching, item.viewers);
    m.buttons_.push_back(b);
    layoutBadges(m, item, b);
    return;
  }
  if (video && !item.live && m.library_) {
    const auto rec = m.library_->keyedRecord({relay::kIssuerPrefix + m.view_.relayStatus.selected, item.id});
    const double duration = rec.durationSeconds > 0 ? rec.durationSeconds : item.length;
    if (duration > 0 && resumePoint(rec.resumeSeconds, duration) > 0)
      b.progress = rec.resumeSeconds / duration;
  }
  const bool ownChannel = v.to.kind == Kind::Channel && v.to.id == item.channel;
  const bool recording = video && look == ListLook::Video && (exactMatch(v) || (ownChannel && !item.views.empty()));
  const bool byline = recording || !item.by.empty() || look == ListLook::LiveResult;
  if (!byline) b.detail = item.note;
  m.buttons_.push_back(b);
  if (byline) {
    Button by;
    by.panel = kBrowser;
    by.scrolls = true;
    by.bare = true;
    by.part = PartKind::List;
    by.look = static_cast<int>(ListLook::Creator);
    by.x = x + kCardIn;
    by.y = y + b.h - kPlaceRowH - kCardIn;
    by.w = w - 2 * kCardIn;
    by.h = kPlaceRowH;
    by.radius = kit::kCorner;
    if (recording) {
      by.label = item.note;
      by.detail = item.views;
    } else {
      by.label = item.by;
      by.detail = item.note;
      if (look == ListLook::LiveResult) {
        by.x = x + kResultWidth + kCardIn + kit::kSpaceEdge + 28 + m.textWidth(m.text().live, 20, true);
        by.y = y + b.h / 2;
        by.w = std::min(w / 2, m.textWidth(item.by, 22, false) + m.textWidth(item.note, 22, false) + 40);
      } else if (!item.avatar.empty()) {
        by.thumbPath = kPictureKey + item.avatar;
      }
      if (!item.channel.empty() && !ownChannel) {
        by.action = [id = item.id, visit = v.visit] { return navigate(Action::Creator, visit, id); };
        by.tooltip = item.by;
      }
    }
    m.buttons_.push_back(std::move(by));
  }
  layoutBadges(m, item, b);
}

void Menu::Impl::RelayPages::layoutExact(Impl& m, const relay::Card& item, Button& b) {
  const auto& t = m.text().relay;
  const auto visit = state(m).shown->visit;
  const double name = m.textWidth(item.title, kExactNameSize, true) + 4;
  if (name > kExactNameMax) b.tooltip = item.title;
  m.buttons_.push_back(b);
  const double cy = b.y + b.h / 2;
  double x = b.x + kit::kSpace + pictureWidth(ListLook::ExactChannel) + kit::kSpaceEdge +
             std::min(name, kExactNameMax) + kit::kSpace;
  if (item.live) {
    auto live = m.cardBadge(b, m.text().live);
    live.look = static_cast<int>(ListLook::LiveBadge);
    live.x = x;
    live.y = cy - 16;
    live.w = 20 + m.textWidth(live.label, 20, true);
    live.h = 32;
    m.buttons_.push_back(live);
    x += live.w + kit::kSpace;
  } else {
    auto& offline = m.addLabel(x, b.y, 240, b.h, t.offline, kit::kRowSize, true);
    offline.scrolls = true;
    x += m.textWidth(t.offline, kit::kRowSize, false) + kit::kSpace;
  }
  auto link = m.textButton(t.broadcasts, Icon::None, b.action);
  link.panel = kBrowser;
  link.part = PartKind::List;
  link.look = static_cast<int>(ListLook::ChannelLink);
  link.radius = kit::kCorner;
  link.scrolls = true;
  link.dimInk = true;
  link.h = kBrowserRowH;
  link.w = m.textWidth(t.broadcasts, kit::kRowSize, false) + 76;
  link.x = b.x + b.w - b.inner - kit::kSpaceEdge - link.w;
  link.y = cy - link.h / 2;
  m.buttons_.push_back(link);
  if (!item.category.empty() && !item.note.empty()) {
    link.bare = true;
    link.label = link.tooltip = item.note;
    link.action = [visit, id = item.id] { return navigate(Action::Category, visit, id); };
    link.w = std::min(link.x - x - kit::kSpace, m.textWidth(item.note, kit::kRowSize, false) + 76);
    link.x = x;
    m.buttons_.push_back(std::move(link));
  }
}

void Menu::Impl::RelayPages::drawCard(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]) {
  const auto look = static_cast<ListLook>(b.look);
  if (m.page_ == Page::Info) {
    if (look == ListLook::Channel) drawInfoChannel(m, cr, b);
    else if (b.thumbPath.empty()) drawInfoHeading(m, cr, b);
    else m.drawThumbnail(cr, b.thumbPath, b.x, b.y, b.w, b.h, b.radius);
    return;
  }
  const bool channel = look == ListLook::Channel || look == ListLook::ExactChannel;
  const bool compact = channel || look == ListLook::LiveResult || look == ListLook::ChannelLive;
  const double w = pictureWidth(look), h = pictureHeight(look);
  const double x = b.x + (channel ? kit::kSpace : kCardIn), y = b.y + (compact ? (b.h - h) / 2 : kCardIn);
  const double radius = channel ? w / 2 : kit::kPieceCorner;
  const auto& pal = m.palette();
  if (compact) {
    roundedRect(cr, b.x, b.y, b.w, b.h, b.radius);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.035);
    cairo_fill(cr);
  }
  if (!b.thumbPath.empty()) {
    m.drawThumbnail(cr, b.thumbPath, x, y, w, h, radius);
    if (b.icon == Icon::Folder) {
      roundedRect(cr, x + 10, y + 10, 44, 40, kit::kPieceCorner);
      cairo_set_source_rgba(cr, 0, 0, 0, .7);
      cairo_fill(cr);
      m.drawIcon(cr, b.icon, x + 32, y + 30, 28);
    }
  } else {
    m.drawFinish(cr, Finish::Sunk, x, y, w, h, radius);
    m.drawIcon(cr, b.icon, x + w / 2, y + h / 2, std::min(76.0, h * 0.6), pal.faint.r, pal.faint.g, pal.faint.b);
  }
  if (b.progress > 0) {
    roundedRect(cr, x + 6, y + h - 8, w - 12, 5, 2);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.7);
    cairo_fill(cr);
    roundedRect(cr, x + 6, y + h - 8, std::max(5.0, (w - 12) * b.progress), 5, 2);
    setColor(cr, pal.textAccent);
    cairo_fill(cr);
  }
  const double tx = compact ? x + w + kit::kSpaceEdge : b.x + kit::kSpace;
  if (look == ListLook::ExactChannel) {
    m.drawText(cr, b.label, tx, b.y, kExactNameMax, b.h, kExactNameSize, true, false, ink[0], ink[1], ink[2]);
    return;
  }
  const double ty = compact ? b.y + b.h / 2 - 36 : y + h + kit::kSpaceTight;
  const double tw = compact ? b.w - w - 120 - b.inner : b.w - 2 * kit::kSpace;
  m.drawTextLines(cr, b.label, tx, ty, tw, kit::kRowSize, compact ? 1 : 2, ink,
                  look == ListLook::Category, 0, true);
  if (!b.detail.empty())
    m.drawText(cr, b.detail, tx, compact ? b.y + b.h / 2 : b.y + b.h - kPlaceRowH - kCardIn,
               tw, compact ? 36 : kPlaceRowH, 22, false, false, pal.textDim.r, pal.textDim.g, pal.textDim.b);
  if (compact)
    m.drawIcon(cr, channel ? Icon::Chevron : Icon::Play, b.x + b.w - 36 - b.inner, b.y + b.h / 2,
               channel || look == ListLook::ChannelLive ? 24 : 36, ink[0], ink[1], ink[2]);
}

void Menu::Impl::RelayPages::layoutBadges(Impl& m, const relay::Card& item, const Button& b) {
  const auto& t = m.text().relay;
  const auto& v = *state(m).shown;
  const auto look = static_cast<ListLook>(b.look);
  const double px = b.x + kCardIn, py = b.y + kCardIn, pw = pictureWidth(look), ph = pictureHeight(look);
  const bool result = look == ListLook::LiveResult;
  if (b.inner > 0) {
    Button source = m.textButton("", Icon::Settings, [id = item.id, visit = v.visit] {
      MenuCommand c{MenuCommand::OpenRelaySources, 0, id};
      c.relayVisit = visit;
      return c;
    });
    source.panel = kBrowser;
    source.tooltip = t.sourceOptions;
    source.bare = true;
    source.part = PartKind::List;
    source.look = static_cast<int>(ListLook::Sources);
    source.w = source.h = kPlaceRowH;
    source.radius = kit::kCorner;
    source.x = b.x + b.w - kit::kSpace - source.w;
    source.y = look == ListLook::Video || look == ListLook::Category ? py + kit::kSpaceTight
                                                                    : b.y + (b.h - source.h) / 2;
    source.scrolls = true;
    m.buttons_.push_back(source);
  }
  if (look == ListLook::ExactChannel) return;
  if (item.format == "360" || item.format == "180") {
    const auto label = formatName(m, v, item.format);
    if (!label.empty()) {
      auto format = m.cardBadge(b, label);
      format.look = static_cast<int>(ListLook::FormatBadge);
      format.icon = formatIcon(item.format);
      format.x = px + 10;
      format.y = py + 10;
      format.w = std::min(format.w + 20, pw - 2 * kit::kSpaceTight);
      m.buttons_.push_back(format);
    }
  }
  if (look != ListLook::ChannelLive && (!item.viewers.empty() || (!item.live && item.length > 0))) {
    const bool viewers = !item.viewers.empty();
    auto stamp = m.cardBadge(b, viewers ? item.viewers : formatTime(item.length));
    stamp.look = static_cast<int>(viewers ? ListLook::Viewers : ListLook::Duration);
    stamp.w = std::min(stamp.w + (viewers ? 24 : -4), pw - 2 * kit::kSpaceTight);
    stamp.x = px + pw - kit::kSpaceTight - stamp.w;
    stamp.y = py + ph - kit::kSpaceTight - stamp.h;
    m.buttons_.push_back(stamp);
  }
  if (item.live && look != ListLook::ChannelLive) {
    auto live = m.cardBadge(b, m.text().live);
    live.look = static_cast<int>(ListLook::LiveBadge);
    live.x = result ? px + pw + kit::kSpaceEdge : px + 10;
    live.y = result ? b.y + b.h / 2 + 8 : py + 10;
    live.w = 20 + m.textWidth(live.label, 20, true);
    live.h = 32;
    m.buttons_.push_back(live);
  }
  if (m.view_.relayPressed == item.id) {
    const bool failed = !m.view_.relayFailure.empty();
    Button veil;
    veil.panel = kBrowser;
    veil.label = failed ? m.view_.relayFailure : std::string(t.opening);
    veil.icon = failed ? Icon::Warning : Icon::None;
    veil.part = PartKind::List, veil.look = static_cast<int>(ListLook::Opening);
    veil.x = px;
    veil.y = py;
    veil.w = pw;
    veil.h = ph;
    veil.scrolls = true;
    m.buttons_.push_back(veil);
  }
}

// Visible cards first, then one row on either side.
void Menu::Impl::RelayPages::wantPictures(Impl& m, const relay::Grid& grid, int first, int end) {
  RelayMenu& st = state(m);
  const bool avatars = !exactMatch(*st.shown);
  std::vector<std::pair<std::string, int>> urls;
  std::set<std::pair<std::string, int>> taken;
  auto add = [&](const std::string& url, double w) {
    if (!url.empty() && taken.emplace(url, rasterWidth(w)).second) urls.emplace_back(url, rasterWidth(w));
  };
  auto row = [&](const RelayMenu::Row& r) {
    for (int i = r.first; i < r.end; ++i) {
      add(grid.cards[i]->picture, pictureWidth(r.look));
      if (avatars && r.look == ListLook::Video) add(grid.cards[i]->avatar, kAvatar);
    }
  };
  add(st.channelPicture, 44);
  for (int i = first; i < end; ++i) row(st.rows[i]);
  if (end < static_cast<int>(st.rows.size())) row(st.rows[end]);
  if (first) row(st.rows[first - 1]);
  setPictures(st, std::move(urls));
}

// The smaller grid image can show while the cache fits the same still to
// Info's width. One avatar size covers both the channel row and fallback.
auto Menu::Impl::RelayPages::infoPictures(Impl& m, const relay::Card& card) -> InfoPictures {
  auto& st = state(m);
  std::vector<std::pair<std::string, int>> urls;
  if (!card.picture.empty() && card.picture != card.avatar)
    urls.emplace_back(card.picture, rasterWidth(info::kCoverWidth));
  if (!card.avatar.empty()) urls.emplace_back(card.avatar, rasterWidth(kCoverAvatar));
  setPictures(st, std::move(urls));
  auto ready = [&](const std::string& url, double w) -> std::string {
    if (url.empty() || !st.pictures || !st.pictures->find(pictureRequest(url, rasterWidth(w)))) return {};
    return kPictureKey + url;
  };
  return {card.picture == card.avatar ? std::string() : ready(card.picture, info::kCoverWidth),
          ready(card.avatar, kCoverAvatar)};
}

void Menu::Impl::RelayPages::leaveInfo(Impl& m) {
  if (m.relay_) setPictures(*m.relay_, {});
}

void Menu::Impl::RelayPages::setPictures(RelayMenu& st, std::vector<std::pair<std::string, int>> urls) {
  if (urls == st.wanted) return;
  if (urls.empty()) {
    st.wanted.clear();
    if (st.pictures) st.pictures->want({});
    return;
  }
  if (!st.pictures) {
    st.pictures = std::make_unique<ImageCache>(cacheDir() / "relay", kPictureBudget);
    st.pictures->start();
  }
  st.wanted = std::move(urls);
  std::vector<ImageCache::Request> requests;
  requests.reserve(st.wanted.size());
  for (const auto& [url, pixels] : st.wanted) requests.push_back(pictureRequest(url, pixels));
  st.pictures->want(requests);
}

MenuCommand Menu::Impl::RelayPages::picker(Impl& m) {
  m.showPage(Page::Settings);
  m.settingsPages_.section = SettingsSection::Relay;
  return {};
}

void Menu::Impl::RelayPages::layoutNoticeActions(Impl& m) {
  const Notice n = notice(m);
  if (n.prompt == Prompt::None) return;
  const NoticeBox box = measure(m, n);
  const auto& t = m.text().relay;
  if (n.prompt == Prompt::Search) {
    double right = 0;
    const auto label = named(t.searchSource, state(m).shown->source->name);
    auto& search = m.headerButton(right, label, [&m] { return editSearch(m); }, true);
    search.x = std::round((m.list_.left + m.list_.right - kScrollbarRoom - search.w) / 2);
    search.y = box.buttonY;
    return;
  }
  const auto& s = m.view_.relayStatus;
  const bool local = s.install.phase != RelayInstallStatus::Phase::Unavailable;
  Button go = m.textButton(local ? t.chooseRelay : t.choosePc,
                           Icon::None, [&m] { return picker(m); });
  go.panel = kBrowser;
  go.fontSize = kit::kRowSize;
  go.w = m.textWidth(go.label, kit::kRowSize, false) + 2 * kButtonPadX;
  go.h = kBrowserRowH;
  go.y = box.buttonY;
  go.radius = kit::kCorner;
  const bool installed = s.install.active();
  const bool offer = local && (installed || s.install.phase == RelayInstallStatus::Phase::Idle) &&
                     s.local != RelayStatus::Local::Stopping && !s.onDevice &&
                     (s.link == RelayStatus::Link::Looking || s.link == RelayStatus::Link::WaitingToRetry);
  Button start = go;
  start.label = installed ? t.useLocal : t.getLocal;
  start.action = [&m, installed] {
    if (installed) return MenuCommand{MenuCommand::ChooseLocalRelay};
    picker(m);
    state(m).devices.view = RelayMenu::Devices::View::Frame;
    return MenuCommand{MenuCommand::CheckRelayRelease};
  };
  start.w = m.textWidth(start.label, kit::kRowSize, false) + 2 * kButtonPadX;
  const double width = go.w + (offer ? kit::kSpace + start.w : 0);
  go.x = std::round((m.list_.left + m.list_.right - kScrollbarRoom - width) / 2);
  m.buttons_.push_back(go);
  if (offer) {
    start.x = go.x + go.w + kit::kSpace;
    m.buttons_.push_back(start);
  }
}

Menu::Impl::RelayPages::Notice Menu::Impl::RelayPages::notice(const Impl& m) {
  using Link = RelayStatus::Link;
  const RelayStrings& t = m.text().relay;
  const std::string app = t.name;
  if (!m.view_.relay) return {Icon::Computer, named(t.use, app), "", named(t.hint, app), Prompt::Settings};
  const RelayStatus& s = m.view_.relayStatus;
  const std::string pc = s.onDevice ? t.local : s.name.empty() ? app : s.name;
  const RelayLists& l = *m.view_.relayLists;
  if (m.relay_ && m.relay_->shown && m.relay_->shown->directory) {
    const auto& v = *m.relay_->shown;
    if (!v.source) return {Icon::Computer, named(t.noLists, pc)};
    if (v.grid && !v.grid->cards.empty()) return {};
    if (needsSubscriptions(v)) {
      if (m.editingFilter()) return {};
      return {Icon::None, t.noSubscriptions, "", t.noSubscriptionsHint, Prompt::Search};
    }
    switch (v.state) {
      case State::Loading: return {Icon::Refresh, m.text().loading};
      case State::Needs:
      case State::Failed:
        return {Icon::Warning, v.message.empty() ? t.browseFailed : v.message};
      case State::Ready: break;
    }
    if (v.to.kind == Kind::Search)
      return {Icon::Search, v.message.empty() ? named(t.noResults, v.search.query) : v.message};
    return {Icon::Video, v.message.empty() ? m.text().libraryShowsNone : v.message};
  }
  switch (s.link) {
    case Link::Off:
    case Link::Looking:
      if (s.local == RelayStatus::Local::Failed && s.selected.empty())
        return {Icon::Warning, t.localFailed, "", "", Prompt::Settings};
      if (s.install.phase != RelayInstallStatus::Phase::Unavailable && s.selected.empty())
        return {Icon::Computer, t.noPc, "", "", Prompt::Settings};
      if (s.selected.empty() && (!s.saved.empty() || !s.found.empty()))
        return {Icon::Computer, named(t.several, app), "", "", Prompt::Settings};
      if (s.notFound) return {Icon::Computer, named(t.notFound, pc), "", "", Prompt::Settings};
      return {Icon::Computer, named(t.looking, pc), "", "", Prompt::Settings};
    case Link::Connecting: return {Icon::Computer, named(t.connecting, pc), "", "", Prompt::Settings};
    case Link::ShowingCode:
      return {Icon::Computer, named(t.pairing, pc), "",
              s.code == RelayStatus::Code::Checking ? named(t.connecting, pc) :
              named(s.code == RelayStatus::Code::Approval ? t.confirm : t.enterCode, app), Prompt::Settings};
    case Link::WaitingToRetry: return {Icon::Computer, named(t.lost, pc), "", "", Prompt::Settings};
    case Link::Refused:
      return {Icon::Warning, s.refusal ? (s.refusal->empty() ? named(t.refused, pc) : *s.refusal) : t.timedOut,
              "", "", Prompt::Settings};
    case Link::Connected: break;
  }
  if (l.reading == RelayLists::Reading::Failed) return {Icon::Warning, named(t.listsFailed, pc)};
  return {Icon::Refresh, m.text().loading};
}

// The notice's parts stacked as drawEmptyPage()'s are, centred together
// where the cards would be: the icon, the heading, the code, the hint, and
// the button.
Menu::Impl::RelayPages::NoticeBox Menu::Impl::RelayPages::measure(const Impl& m, const Notice& n) {
  constexpr double kIconGap = 20, kGap = 8, kButtonGap = 24, kHintMostW = 880;
  const double x0 = m.list_.left + kit::kSpace, x1 = m.list_.right - kScrollbarRoom - kit::kSpace;
  const double w = x1 - x0;
  cairo_t* cr = m.canvases_[kMain].cr();
  NoticeBox box{};
  int lw = 0, lh = 0;
  pango_layout_get_pixel_size(m.textLayout(cr, n.heading, kHeadingSize, true, w, 2, true), &lw, &lh);
  const bool search = n.prompt == Prompt::Search;
  const double heading = n.icon == Icon::None ? 0 : kNoticeIcon + kIconGap;
  double h = heading + lh;
  if (!n.code.empty()) {
    pango_layout_get_pixel_size(m.textLayout(cr, n.code, kCodeSize, true, w, 1, true), &lw, &lh);
    box.codeH = lh;
    box.codeY = h + kGap;
    h = box.codeY + lh;
  }
  box.hintW = std::min(w, kHintMostW);
  if (!n.hint.empty()) {
    const int lines = m.wrappedLines(n.hint, box.hintW, kNoticeHintSize, 4);
    if (lines > 1 && lines <= 3) box.hintW = m.narrowest(n.hint, box.hintW, kNoticeHintSize, lines);
    pango_layout_get_pixel_size(m.textLayout(cr, n.hint, kNoticeHintSize, false, box.hintW, 3, true), &lw, &lh);
    box.hintY = h + (search ? kit::kSpace : kGap);
    h = box.hintY + lh;
  }
  if (n.prompt != Prompt::None) h += kButtonGap + kBrowserRowH;
  const double center = (m.list_.bottom - m.list_.top) / (search ? 3 : 2);
  box.top = std::round(m.list_.top + std::max(0.0, center - h / 2));
  box.headingY = box.top + heading;
  box.codeY += box.top;
  box.hintY += box.top;
  box.buttonY = box.top + h - kBrowserRowH;
  return box;
}

void Menu::Impl::RelayPages::drawHeading(Impl& m, cairo_t* cr) {
  m.drawPageHead(cr);
  if (m.relay_ && m.relay_->input) return;
  const Notice n = notice(m);
  if (n.heading.empty()) return;
  const NoticeBox box = measure(m, n);
  const Palette& pal = m.palette();
  const double x0 = m.list_.left + kit::kSpace, x1 = m.list_.right - kScrollbarRoom - kit::kSpace;
  const double cx = (x0 + x1) / 2, w = x1 - x0;
  if (n.icon != Icon::None)
    m.drawIcon(cr, n.icon, cx, box.top + kNoticeIcon / 2, kNoticeIcon, pal.faint.r, pal.faint.g, pal.faint.b);
  const double ink[4] = {pal.text.r, pal.text.g, pal.text.b, pal.text.a};
  m.drawTextLines(cr, n.heading, x0, box.headingY, w, kHeadingSize, 2, ink, true, 0, true);
  if (!n.code.empty())
    m.drawText(cr, n.code, x0, box.codeY, w, box.codeH, kCodeSize, true, true, pal.text.r, pal.text.g, pal.text.b);
  if (!n.hint.empty()) {
    const double dim[4] = {pal.textDim.r, pal.textDim.g, pal.textDim.b, pal.textDim.a};
    m.drawTextLines(cr, n.hint, cx - box.hintW / 2, box.hintY, box.hintW, kNoticeHintSize, 3, dim, true);
  }
}

// Hold the visible snapshot still until a list press is released.
void Menu::Impl::RelayPages::follow(Impl& m) {
  auto& st = state(m);
  const auto& next = m.view_.relayLists->browse;
  if (st.shown == next) return;
  if (m.page_ == Page::Relay && next && st.shown && m.holding<ListDrag>() && !m.listDragging()) return;
  const bool change = !next || !st.shown || next->visit != st.shown->visit;
  if (change) {
    st.channelPicture.clear();
    if (next && next->to.kind == Kind::Channel && st.shown && st.shown->grid && st.shown->source == next->source) {
      const auto* card = st.shown->grid->find(next->to.id);
      if (card && card->kind == relay::Card::Kind::Channel) st.channelPicture = card->picture;
    }
    st.draft = {};
    st.restore = true;
    if (m.page_ == Page::Relay && !m.view_.relaySources) {
      m.dropListPress();
      m.editing_ = false;
      m.openList_.close();
    }
  }
  const bool replaced = next && next->grid && (change || !st.shown->grid ||
                                                next->grid->pages.front() != st.shown->grid->pages.front());
  if (replaced) {
    st.place = {next->anchor, 0, 0, next->offset};
    st.restore = true;
  }
  st.added = 0;
  if (next && next->grid && (replaced || st.shown->grid != next->grid)) {
    auto& list = m.list_;
    const int last = list.count - list.rows;
    const bool pinned = last > 0 && list.offset == last && !st.restore && !m.editingFilter() &&
                        m.page_ == Page::Relay && !m.view_.relaySources;
    const bool appended = !replaced && next->grid->pages.size() > st.shown->grid->pages.size();
    const auto oldRows = st.rows.size();
    const int previous = st.results;
    st.arrange(*next);
    if (appended) st.added = st.results - previous;
    if (appended && pinned && oldRows < st.rows.size()) {
      // Bring the first new row fully into view, leaving the preceding row above it.
      const auto& row = st.rows[oldRows];
      const double bottom = row.top + row.heading + cardHeight(row.look);
      list.setPosition(std::max<double>(last, (bottom - (list.bottom - list.top)) / list.rowHeight));
    }
  }
  // Sidebar actions capture the visit even when the directory stays the same.
  if (m.page_ == Page::Relay || change || next->directory != st.shown->directory) m.dirty_ = true;
  st.shown = next;
  st.reported.reset();
}

void Menu::Impl::RelayPages::report(Impl& m) {
  auto& st = state(m);
  if (st.restore || !st.shown || !st.shown->grid || st.rows.empty() || m.editingFilter()) return;
  const double position = m.list_.offset + m.list_.fraction;
  if (st.reported == position) return;
  st.reported = position;
  const double y = position * m.list_.rowHeight;
  int row = st.rowAt(y);
  double offset = 0;
  if (st.rows[row].top < y && row + 1 < static_cast<int>(st.rows.size())) {
    ++row;
    offset = (st.rows[row].top - y) / (st.rows[row].top - st.rows[row - 1].top);
  }
  const int visible = st.rowAt(y + m.list_.bottom - m.list_.top);
  const int end = st.rows[std::min(visible + 3, static_cast<int>(st.rows.size()) - 1)].end;
  const auto& id = st.shown->grid->cards[st.rows[row].first]->id;
  st.place = {id, st.rows[row].first, 0, offset};
  MenuCommand command{MenuCommand::BrowseRelay};
  command.browse = std::make_shared<Browse>(Browse{Action::Visible, st.shown->visit, id,
                                                 offset, static_cast<size_t>(end)});
  m.queueCommand(std::move(command));
}

void Menu::Impl::RelayPages::update(Impl& m, const MenuView& view) {
  if (view.relaySources != m.view_.relaySources) {
    clearInput(m);
    m.dropListPress();
    m.openList_.close();
    m.editing_ = false;
    auto& st = state(m);
    st.draft = {};
    st.restore = true;
    m.dirty_ = true;
  }
  if (!view.relay) {
    m.showPage(Page::Files);
    return;
  }
  if (view.relayLists->reading != m.view_.relayLists->reading || view.relayPressed != m.view_.relayPressed ||
      view.relayFailure != m.view_.relayFailure)
    m.dirty_ = true;
  if (view.relayOpened != m.view_.relayOpened) {
    m.played_.from = Page::Relay;
    m.showPage(Page::Main);
  }
}

void Menu::Impl::RelayPages::advance(Impl& m) {
  if (!m.relay_) return;
  RelayMenu& st = *m.relay_;
  if (st.caller == RelayMenu::Caller::Settings && !st.input && m.view_.relay) {
    st.caller = RelayMenu::Caller::Returning;
    picker(m);
  }
  if (!m.relaySettingsShown()) {
    if (st.devices.view != RelayMenu::Devices::View::List) st.devices = {};
  } else if (m.dirty_ && (st.devices.view == RelayMenu::Devices::View::Add ||
                         st.devices.view == RelayMenu::Devices::View::Setup)) {
    st.devices.discover(m.view_.relayStatus.found);
  }
  syncDialog(m);
  if (((m.relaySettingsShown() || m.page_ == Page::Relay) && !st.marks.empty()) ||
      (m.dialog_ == Dialog::Relay && st.panel.busyY)) {
    const auto tick = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count() / 80;
    if (st.tick != tick) {
      st.tick = tick;
      if (m.dialog_ == Dialog::Relay && st.panel.busyY) {
        const double x = m.dialogShown_.x + 52, y = m.dialogShown_.y + st.panel.busyY;
        m.browserChanged(y - 24, y + 24, x - 24, x + 24);
      }
      for (const auto& mark : st.marks) {
        if (mark.icon != Icon::Refresh) continue;
        const double y = mark.y - (m.relaySettingsShown() ? m.pageScroll_ : 0);
        m.browserChanged(y - 24, y + 24, mark.x - 24, mark.x + 24);
      }
    }
  }
  if (m.setupShown() && m.dialog_ == Dialog::Relay) return;
  follow(m);
  if (m.page_ == Page::Relay && !m.view_.relaySources) report(m);
  if (st.input && st.input->files.poll()) m.dirty_ = true;
  if (!m.view_.relay) {
    // Off: the pictures go, on a thread of their own as Stash's do (its
    // workers may be in a download).
    if (std::unique_ptr<ImageCache> pictures = std::move(st.pictures)) {
      pictures->stop();
      try {
        std::thread([p = std::move(pictures)]() mutable { p.reset(); }).detach();
      } catch (const std::system_error&) {
      }
    }
    if (m.page_ != Page::Relay) m.relay_.reset();
    return;
  }
  if (!st.pictures || !st.pictures->update()) return;
  if (m.page_ == Page::Relay) m.thumbnailsPending_ = true;
  // A cover arriving moves the channel out of its place and the tracks
  // down. Rebuild the hit targets along with the page.
  if (m.page_ == Page::Info && m.view_.relayAbout && !st.wanted.empty()) m.browserChanged();
  if (!m.panelShown(kBrowser)) m.published_.forget();
}

bool Menu::Impl::RelayPages::isPicture(const std::string& path) {
  return path.rfind(kPictureKey, 0) == 0 || path.rfind(relay::kIconPrefix, 0) == 0;
}

cairo_surface_t* Menu::Impl::RelayPages::picture(const Impl& m, const std::string& path, double w) {
  if (!m.relay_) return nullptr;
  if (path.rfind(relay::kIconPrefix, 0) == 0) {
    if (m.relay_->shown)
      for (const auto& source : m.relay_->shown->directory->sources)
        if (source.iconKey == path) return source.icon.get();
    return nullptr;
  }
  if (!m.relay_->pictures) return nullptr;
  return m.relay_->pictures->find(pictureRequest(path.substr(sizeof(kPictureKey) - 1), rasterWidth(w)));
}

bool Menu::Impl::RelayPages::pictureComing(const Impl& m, const std::string& path) {
  // The width doesn't matter for whether it failed.
  return path.rfind(kPictureKey, 0) == 0 && m.relay_ && m.relay_->pictures &&
         !m.relay_->pictures->failed(pictureRequest(path.substr(sizeof(kPictureKey) - 1), 0));
}
