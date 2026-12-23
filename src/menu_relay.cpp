#include "menu_relay.h"

#include "app_dirs.h"
#include "relay_link.h"
#include "library.h"
#include "menu_grid.h"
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

constexpr double kSearchW = 400;
constexpr double kPopPad = 12;     // the More list's box around its rows (as toolsSort()'s)
constexpr double kPopMostW = 640;
constexpr int kHeadingSize = 30, kCodeSize = 44, kNoticeHintSize = 24;
// The pictures kept in memory beyond those wanted: about 32 cards' at the
// grid's size (a copy about 660 × 371 pixels, 1 MB). Stash's covers have
// 192 MiB.
constexpr size_t kPictureBudget = 32u << 20;
constexpr char kPictureKey[] = "relay-picture:";

std::string named(const char* sentence, const std::string& name) {
  char text[512];
  std::snprintf(text, sizeof(text), sentence, name.c_str());
  return text;
}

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

int pictureWidth(double w) { return static_cast<int>(std::ceil(w * menu_geometry::kRasterScale)); }

using Browse = relay::BrowseAction;
using Action = Browse::Type;
using Kind = relay::Destination::Kind;
using State = relay::Page::State;

MenuCommand navigate(Action type, uint64_t visit, std::string id = {}) {
  MenuCommand command{MenuCommand::BrowseRelay};
  command.browse = std::make_shared<Browse>(Browse{type, visit, std::move(id)});
  return command;
}

}  // namespace

RelayMenu& Menu::Impl::RelayPages::state(Impl& m) {
  if (!m.relay_) m.relay_ = std::make_unique<RelayMenu>();
  return *m.relay_;
}

Menu::Impl::NavSource Menu::Impl::RelayPages::source(Impl& m) {
  auto& st = state(m);
  st.children = false;
  const auto& v = st.shown;
  const bool active = m.page_ == Page::Relay;
  const bool multiple = v && v->directory->sources.size() > 1;
  NavSource nav{"relay", m.text().relay.section, Icon::Computer, {}};
  nav.pages.push_back({"", nav.title, nav.icon, active && !multiple, [&m] {
    show(m);
    if (m.view_.relayStatus.local != RelayStatus::Local::Hidden)
      m.queueCommand({MenuCommand::VisitRelay});
  }});
  if (multiple)
    for (const auto& source : v->directory->sources)
      nav.pages.push_back({source.id, source.name, Icon::Video, active && v->source == &source,
                           [&m, visit = v->visit, id = source.id] {
        show(m);
        m.queueCommand(navigate(Action::Source, visit, id));
      }});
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

// Its place is kept as it is laid out; the pictures it wanted go back to
// the cache's budget.
void Menu::Impl::RelayPages::leave(Impl& m) {
  if (!m.relay_) return;
  RelayMenu& st = *m.relay_;
  if (m.view_.relaySources) m.queueCommand({MenuCommand::CloseRelaySources});
  clearInput(m);
  st.typed = st.shown ? st.shown->query : "";
  if (st.pictures && !st.wanted.empty()) st.pictures->want({});
  st.wanted.clear();
}

// The header row and the tools row over the cards (or over what the page
// says instead), or over where the link stands while it has no lists.
void Menu::Impl::RelayPages::layout(Impl& m) {
  RelayMenu& st = state(m);
  m.contentEdges();
  m.listShowsFolder_ = false;
  m.listColumns_ = false;
  if (m.view_.relaySources) {
    layoutSources(m);
    return;
  }
  const auto* v = st.shown.get();
  const bool tabs = v && v->source;
  const bool editing = m.editingFilter();
  m.list_.top = tabs ? kGridTop : kBrowserToolsY;
  m.list_.bottom = editing ? kKeyboardY - 16 : kListBottom;
  if (tabs && v->grid && !v->grid->cards.empty()) {
    layoutGrid(m, *v);
  } else {
    if (!st.wanted.empty()) {
      st.pictures->want({});
      st.wanted.clear();
    }
    m.list_.count = 0;
    m.list_.rows = 1;
    layoutLink(m);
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
  else if (v && v->grid && v->state != State::Ready)
    status = v->state == State::Loading ? m.text().loading : v->message.empty() ? t.browseFailed : v->message;
  double titleRight = kContentRight;
  if (s.link == RelayStatus::Link::Connected) {
    const auto choose = s.install.phase == RelayInstallStatus::Phase::Unavailable ? t.choosePc : t.chooseRelay;
    Button& pc = m.headerButton(titleRight, s.onDevice ? t.local : s.name.empty() ? choose : s.name,
                                [&m] { return picker(m); });
    pc.tooltip = choose;
    if (pc.w > 460) {
      pc.w = 460;
      pc.x = kContentRight - pc.w;
      titleRight = pc.x - kit::kSpaceTight;
      pc.tooltip = pc.label;
    }
    if (s.onDevice)
      m.headerButton(titleRight, t.sources, [] { return MenuCommand{MenuCommand::OpenRelaySources}; });
  }
  if (s.onDevice && s.tools == RelayStatus::Tools::Failed)
    m.headerButton(titleRight, m.text().network.tryAgain, [] { return MenuCommand{MenuCommand::RetryRelayTools}; });
  if (s.recover && s.local != RelayStatus::Local::Stopping)
    m.headerButton(titleRight, t.recover, [] { return MenuCommand{MenuCommand::RecoverRelayItem}; });
  if (!v || !v->source) {
    m.contentTitle(t.section, "", titleRight, status);
    return;
  }
  if (v->state == State::Failed)
    m.headerButton(titleRight, m.text().network.tryAgain, [visit = v->visit] { return navigate(Action::Retry, visit); });
  else if (v->more)
    m.headerButton(titleRight, t.more, [visit = v->visit] { return navigate(Action::More, visit); });
  const auto& sources = v->directory->sources;
  if (!state(m).children && sources.size() > 1) {
    std::vector<ToolPiece> choices;
    for (const auto& src : sources) {
      ToolPiece piece;
      piece.label = src.name;
      piece.chosen = &src == v->source;
      piece.action = [visit = v->visit, id = src.id] { return navigate(Action::Source, visit, id); };
      choices.push_back(std::move(piece));
    }
    const double edge = titleRight;
    auto& pick = m.headerButton(titleRight, v->source->name, [&m] {
      m.openList_.toggle(Dropdown::RelaySources);
      return MenuCommand{};
    });
    pick.opens = Dropdown::RelaySources;
    pick.part = PartKind::Select;
    pick.w = std::clamp(pick.w + 32, 140.0, 300.0);
    pick.x = edge - pick.w;
    pick.tooltip = pick.label;
    m.contentTitle(t.section, v->to.title, pick.x - kit::kSpaceTight, status);
    if (m.openList_.is(Dropdown::RelaySources)) layoutChoices(m, pick, choices);
  } else {
    const auto& name = v->source->name;
    m.contentTitle(m.textWidth(name, kit::kTitleSize, true) < titleRight - kContentLeft - 80 ? name : t.section,
                   v->to.title, titleRight, status);
  }
}

void Menu::Impl::RelayPages::layoutTools(Impl& m, const relay::BrowseView& v) {
  constexpr double y = kBrowserToolsY;
  const double right = m.toolsJumps(y, [&m] {
    m.list_.setPosition(0);
    return MenuCommand{};
  }, [&m] {
    m.list_.setPosition(std::max(0, m.list_.count - m.list_.rows));
    return MenuCommand{};
  });
  const auto& t = m.text().relay;
  m.toolsSearch(right - kSearchW, y, right, state(m).typed,
                v.section->categories ? t.searchCategories : t.search, m.editingFilter(), [&m] {
    m.editing_ = true;
    m.dirty_ = true;
    return MenuCommand{};
  }, [&m] {
    state(m).typed.clear();
    return submitText(m);
  });
  double x = kContentLeft;
  if (v.back) {
    auto& back = m.addRound(Icon::ChevronLeft, m.text().back, [visit = v.visit] {
      return navigate(Action::Back, visit);
    }, x, y, kBrowserToolsH);
    back.panel = kBrowser;
    back.iconSize = 28;
    x += kBrowserToolsH + kit::kSpaceTight;
  }
  const bool languages = v.to.kind == Kind::Category && v.grid && !v.grid->pages.front()->languages.empty();
  const bool orders = v.to.kind == Kind::Root && !v.section->orders.empty();
  const double room = right - kSearchW - kit::kSpace - x;
  auto choices = [&](const auto& entries, const std::string& selected, Action action, Dropdown menu, double width) {
    std::vector<ToolPiece> pieces;
    size_t index = 0;
    for (const auto& entry : entries) {
      ToolPiece p;
      p.label = entry.name;
      p.chosen = entry.id == selected;
      if (p.chosen) index = pieces.size();
      p.action = [visit = v.visit, action, id = entry.id] { return navigate(action, visit, id); };
      pieces.push_back(std::move(p));
    }
    if (action == Action::Section && m.toolsWellWidth(pieces) <= width) {
      x = m.toolsWell(x, y, pieces) + kit::kSpace;
      return;
    }
    Button b = m.textButton(pieces[index].label, Icon::None, [&m, menu] {
      m.openList_.toggle(menu);
      return MenuCommand{};
    });
    b.panel = kBrowser;
    b.part = PartKind::Select;
    b.opens = menu;
    b.latched = m.openList_.is(menu);
    b.fontSize = kit::kWellSize;
    b.radius = kit::kCorner;
    b.x = x;
    b.y = y;
    b.h = kBrowserToolsH;
    b.w = std::min(width, m.textWidth(b.label, b.fontSize, false) + 72);
    b.tooltip = b.label;
    m.buttons_.push_back(b);
    if (b.latched) layoutChoices(m, b, pieces);
    x += b.w + kit::kSpace;
  };
  choices(v.source->sections, v.section->id, Action::Section, Dropdown::RelaySections,
          room - (languages || orders ? 340 : 0));
  if (languages)
    choices(v.grid->pages.front()->languages, v.to.language, Action::Language, Dropdown::RelayFilters, 320);
  if (orders)
    choices(v.section->orders, v.to.order, Action::Order, Dropdown::RelayFilters, 320);
}

// Long menus fill down, then across, inside the page.
void Menu::Impl::RelayPages::layoutChoices(Impl& m, const Button& opener, const std::vector<ToolPiece>& choices) {
  constexpr double step = strip::kListItemH + kit::kSpacePiece;
  const double y = opener.y + opener.h + kit::kSpacePiece + kit::kSpaceTight + kPopPad;
  const int rows = static_cast<int>((kListBottom - kPopPad - y + kit::kSpacePiece) / step);
  const int columns = (static_cast<int>(choices.size()) + rows - 1) / rows;
  const double gaps = (columns - 1) * kit::kSpaceTight;
  double w = 300 - 2 * kPopPad;
  for (const auto& p : choices) w = std::max(w, m.textWidth(p.label, kit::kRowSize, false) + 72);
  w = std::min({w, kPopMostW, (kContentRight - kContentLeft - 2 * kPopPad - gaps) / columns});
  const double x = std::min(opener.x + kPopPad, kContentRight - kPopPad - columns * w - gaps);
  for (size_t k = 0; k < choices.size(); ++k) {
    Button e = m.textButton(choices[k].label, Icon::None, [&m, choose = choices[k].action] {
      m.openList_.close();
      return choose();
    }, choices[k].chosen);
    e.panel = kBrowser;
    e.popup = true;
    e.part = PartKind::ListItem;
    e.fontSize = kit::kRowSize;
    e.radius = kit::kCorner;
    e.x = x + (k / rows) * (w + kit::kSpaceTight);
    e.y = y + (k % rows) * step;
    e.w = w;
    e.h = strip::kListItemH;
    if (m.shortened(e.label, kit::kRowSize, w - 72, 1)) e.tooltip = e.label;
    m.buttons_.push_back(e);
  }
}

// Group boundaries start a new row. Rebuild only when the grid changes,
// including when a continuation finishes the last row of the previous page.
void RelayMenu::arrange(const relay::Grid& grid) {
  rows.clear();
  rowOf.clear();
  grouped = false;
  for (int i = 0; i < static_cast<int>(grid.cards.size()); ++i) {
    const auto& group = grid.cards[i]->group;
    const bool start = !i || group != grid.cards[i - 1]->group;
    if (start || rows.back().end - rows.back().first == kGalleryColumns)
      rows.push_back({i, i, start && !group.empty()});
    ++rows.back().end;
    grouped |= !group.empty();
    rowOf.push_back(static_cast<int>(rows.size()) - 1);
  }
}

void Menu::Impl::RelayPages::layoutGrid(Impl& m, const relay::BrowseView& view) {
  RelayMenu& st = state(m);
  const auto& grid = *view.grid;
  const double x0 = m.list_.left;
  const double cardW = m.gridCellWidth(x0, kGalleryColumns, kGalleryGap);
  const double heading = st.grouped ? kListHeaderH : 0;
  const double rowH = CardGrid::wideHeight(cardW) + kGalleryGap + heading;
  if (st.restore) {
    const auto it = grid.index.find(st.place.path);
    m.list_.setPosition(it == grid.index.end() ? 0 : std::max(0.0, st.rowOf[it->second] - st.place.rowsFromTop));
    st.restore = false;
  }
  int first, end;
  m.gridRows(static_cast<int>(st.rows.size()), 1, rowH, first, end);
  for (int i = first; i < end; ++i) {
    const auto& row = st.rows[i];
    const double y = m.list_.top + (i - first - m.list_.fraction) * rowH;
    if (row.heading)
      m.addLabel(x0 + kit::kSpace, y, kContentRight - x0 - kit::kSpace, heading,
                 grid.cards[row.first]->group, kit::kGroupTitleSize, true).scrolls = true;
    for (int k = row.first; k < row.end; ++k)
      layoutCard(m, *grid.cards[k], x0 + (k - row.first) * (cardW + kGalleryGap), y + heading, cardW);
  }
  if (end > first) wantPictures(m, grid, st.rows[first].first, st.rows[end - 1].end, cardW - 2 * kCardIn);
  m.addScrollbar();
}

void Menu::Impl::RelayPages::layoutCard(Impl& m, const relay::Card& item, double x, double y, double w) {
  const auto& v = *state(m).shown;
  const bool video = item.kind == relay::Card::Kind::Video;
  Button b;
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = CardGrid::wideHeight(w);
  b.radius = kCardCorner;
  b.card = true;
  b.scrolls = true;
  b.label = item.title;
  if (item.picture.empty())
    b.icon = video ? Icon::Video : item.kind == relay::Card::Kind::Channel ? Icon::People : Icon::Grid;
  else
    b.thumbPath = kPictureKey + item.picture;
  if (m.shortened(b.label, kit::kRowSize, w - 2 * kit::kSpace, 2)) b.tooltip = b.label;
  b.action = [id = item.id, video, visit = v.visit] {
    if (!video) return navigate(Action::Enter, visit, id);
    MenuCommand c{MenuCommand::OpenRelayItem, 0, id};
    c.relayVisit = visit;
    return c;
  };
  if (video && !item.live && m.library_) {
    const auto rec = m.library_->keyedRecord({relay::kIssuerPrefix + m.view_.relayStatus.selected, item.id});
    const double duration = rec.durationSeconds > 0 ? rec.durationSeconds : item.length;
    if (duration > 0 && resumePoint(rec.resumeSeconds, duration) > 0)
      b.progress = rec.resumeSeconds / duration;
  }
  if (item.by.empty()) b.detail = item.note;
  m.buttons_.push_back(b);
  if (!item.by.empty()) {
    Button by;
    by.panel = kBrowser;
    by.scrolls = true;
    by.bare = true;
    by.part = PartKind::List;
    by.look = static_cast<int>(ListLook::Creator);
    by.x = x + kCardIn;
    by.y = y + b.h - kPlaceRowH;
    by.w = w - 2 * kCardIn;
    by.h = kPlaceRowH;
    by.radius = kit::kCorner;
    by.label = item.by;
    by.detail = item.note;
    if (!item.avatar.empty()) by.thumbPath = kPictureKey + item.avatar;
    if (!item.channel.empty() && !(v.to.kind == Kind::Channel && v.to.id == item.channel)) {
      by.action = [id = item.id, visit = v.visit] { return navigate(Action::Creator, visit, id); };
      by.tooltip = item.by;
    }
    m.buttons_.push_back(std::move(by));
  }
  layoutBadges(m, item, b);
}

void Menu::Impl::RelayPages::layoutBadges(Impl& m, const relay::Card& item, const Button& b) {
    const auto& t = m.text().relay;
    const auto& v = *state(m).shown;
    double px, py, pw, ph;
    m.listPicture(b, px, py, pw, ph);
    if (item.setup && v.to.kind == Kind::Search && !v.section->categories && m.view_.relayStatus.onDevice) {
      Button source = m.textButton(t.sourceOptions, Icon::None, [id = item.id, visit = v.visit] {
        MenuCommand c{MenuCommand::OpenRelaySources, 0, id};
        c.relayVisit = visit;
        return c;
      });
      source.panel = kBrowser;
      source.fontSize = kit::kRowSize;
      source.w = std::min(pw - 2 * kit::kSpaceTight, m.textWidth(source.label, source.fontSize, false) + 32);
      source.h = kPlaceRowH;
      source.radius = kit::kCorner;
      source.x = px + pw - kit::kSpaceTight - source.w;
      source.y = py + kit::kSpaceTight;
      source.scrolls = true;
      m.buttons_.push_back(source);
    }
    if (!item.viewers.empty() || (!item.live && item.length > 0)) {
      auto stamp = m.cardBadge(b, item.viewers.empty() ? formatTime(item.length) : item.viewers);
      stamp.w = std::min(stamp.w, pw - 2 * kit::kSpaceTight);
      stamp.x = px + pw - kit::kSpaceTight - stamp.w;
      stamp.y = py + ph - kit::kSpaceTight - stamp.h;
      m.buttons_.push_back(stamp);
    }
    if (item.live) {
      const Strings& base = m.text();
      Button live;
      live.panel = kBrowser;
      live.label = base.live;
      live.part = PartKind::List, live.look = static_cast<int>(ListLook::LiveBadge);
      live.x = px + kit::kSpaceTight;
      live.y = py + kit::kSpaceTight;
      live.w = 12 + 12 + 8 + m.textWidth(base.live, 20, true) + 12;
      live.h = 34;
      live.scrolls = true;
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
void Menu::Impl::RelayPages::wantPictures(Impl& m, const relay::Grid& grid, int first, int end,
                                              double pictureW) {
  RelayMenu& st = state(m);
  const int count = static_cast<int>(grid.cards.size());
  const int width = pictureWidth(pictureW);
  std::vector<std::pair<std::string, int>> urls;
  std::set<std::string> taken;
  auto add = [&](int i) {
    if (i < 0 || i >= count) return;
    const auto& url = grid.cards[i]->picture;
    if (!url.empty() && taken.insert(url).second) urls.emplace_back(url, width);
    const auto& avatar = grid.cards[i]->avatar;
    if (!avatar.empty() && taken.insert(avatar).second) urls.emplace_back(avatar, pictureWidth(34));
  };
  for (int i = first; i < end; ++i) add(i);
  for (int i = end; i < end + kGalleryColumns; ++i) add(i);
  for (int i = first - 1; i >= first - kGalleryColumns; --i) add(i);
  if (urls == st.wanted) return;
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

void Menu::Impl::RelayPages::layoutLink(Impl& m) {
  const Notice n = notice(m);
  if (n.heading.empty() || !n.settings) return;
  const NoticeBox box = measure(m, n);
  const auto& t = m.text().relay;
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
  const bool installed = !s.install.installed.empty();
  const bool offer = local && (installed || s.install.phase == RelayInstallStatus::Phase::Idle) &&
                     s.local != RelayStatus::Local::Stopping && !s.onDevice &&
                     (s.link == RelayStatus::Link::Looking || s.link == RelayStatus::Link::WaitingToRetry);
  Button start = go;
  start.label = installed ? t.useLocal : t.getLocal;
  start.action = [&m, installed] {
    if (installed) return MenuCommand{MenuCommand::ChooseLocalRelay};
    picker(m);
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
  if (!m.view_.relay) return {Icon::Computer, named(t.use, app), "", named(t.hint, app), true};
  const RelayStatus& s = m.view_.relayStatus;
  const std::string pc = s.onDevice ? t.local : s.name.empty() ? app : s.name;
  const RelayLists& l = *m.view_.relayLists;
  if (m.relay_ && m.relay_->shown) {
    const auto& v = *m.relay_->shown;
    if (!v.source) return {Icon::Computer, named(t.noLists, pc), "", "", false};
    if (v.grid && !v.grid->cards.empty()) return {};
    switch (v.state) {
      case State::Loading: return {Icon::Refresh, m.text().loading, "", "", false};
      case State::Needs:
      case State::Failed:
        return {Icon::Warning, v.message.empty() ? t.browseFailed : v.message};
      case State::Ready: break;
    }
    return {Icon::Video, v.message.empty() ? m.text().libraryShowsNone : v.message};
  }
  switch (s.link) {
    case Link::Off:
    case Link::Looking:
      if (s.local == RelayStatus::Local::Failed && s.selected.empty())
        return {Icon::Warning, t.localFailed, "", "", true};
      if (s.install.phase != RelayInstallStatus::Phase::Unavailable && s.selected.empty())
        return {Icon::Computer, t.noPc, "", "", true};
      if (s.selected.empty() && (!s.saved.empty() || !s.found.empty()))
        return {Icon::Computer, named(t.several, app), "", "", true};
      if (s.notFound) return {Icon::Computer, named(t.notFound, pc), "", "", true};
      return {Icon::Computer, named(t.looking, pc), "", "", true};
    case Link::Connecting: return {Icon::Computer, named(t.connecting, pc), "", "", true};
    case Link::ShowingCode: {
      std::string code;
      for (const char digit : s.code) {
        if (!code.empty()) code += "\u2009";
        code += digit;
      }
      return {Icon::Computer, named(t.pairing, pc), code, named(t.confirm, app), true};
    }
    case Link::WaitingToRetry: return {Icon::Computer, named(t.lost, pc), "", "", true};
    case Link::Refused:
      return {Icon::Warning, s.refusal ? (s.refusal->empty() ? named(t.refused, pc) : *s.refusal) : t.timedOut,
              "", "", true};
    case Link::Connected: break;
  }
  if (l.reading == RelayLists::Reading::Failed) return {Icon::Warning, named(t.listsFailed, pc), "", "", false};
  return {Icon::Refresh, m.text().loading, "", "", false};
}

// The notice's parts stacked as drawEmptyPage()'s are, centred together
// where the cards would be: the icon, the heading, the code, the hint, and
// the button.
Menu::Impl::RelayPages::NoticeBox Menu::Impl::RelayPages::measure(const Impl& m, const Notice& n) {
  constexpr double kIcon = 72, kIconGap = 20, kGap = 8, kButtonGap = 24, kHintMostW = 880;
  const double x0 = m.list_.left + kit::kSpace, x1 = m.list_.right - kScrollbarRoom - kit::kSpace;
  const double w = x1 - x0;
  cairo_t* cr = m.canvases_[kMain].cr();
  NoticeBox box{};
  int lw = 0, lh = 0;
  pango_layout_get_pixel_size(m.textLayout(cr, n.heading, kHeadingSize, true, w, 2, true), &lw, &lh);
  box.headingH = lh;
  if (!n.code.empty()) {
    pango_layout_get_pixel_size(m.textLayout(cr, n.code, kCodeSize, true, w, 1, true), &lw, &lh);
    box.codeH = lh;
  }
  box.hintW = std::min(w, kHintMostW);
  if (!n.hint.empty()) {
    const int lines = m.wrappedLines(n.hint, box.hintW, kNoticeHintSize, 4);
    if (lines > 1 && lines <= 3) box.hintW = m.narrowest(n.hint, box.hintW, kNoticeHintSize, lines);
    pango_layout_get_pixel_size(m.textLayout(cr, n.hint, kNoticeHintSize, false, box.hintW, 3, true), &lw, &lh);
    box.hintH = lh;
  }
  const double h = kIcon + kIconGap + box.headingH + (box.codeH > 0 ? kGap + box.codeH : 0) +
                   (box.hintH > 0 ? kGap + box.hintH : 0) + (n.settings ? kButtonGap + kBrowserRowH : 0);
  box.top = std::round(m.list_.top + std::max(0.0, (m.list_.bottom - m.list_.top - h) / 2));
  box.buttonY = box.top + h - kBrowserRowH;
  return box;
}

void Menu::Impl::RelayPages::drawHeading(Impl& m, cairo_t* cr) {
  m.drawPageHead(cr);
  if (m.view_.relaySources) return;
  const Notice n = notice(m);
  if (n.heading.empty()) return;
  constexpr double kIcon = 72, kIconGap = 20, kGap = 8;
  const NoticeBox box = measure(m, n);
  const Palette& pal = m.palette();
  const double x0 = m.list_.left + kit::kSpace, x1 = m.list_.right - kScrollbarRoom - kit::kSpace;
  const double cx = (x0 + x1) / 2, w = x1 - x0;
  m.drawIcon(cr, n.icon, cx, box.top + kIcon / 2, kIcon, pal.faint.r, pal.faint.g, pal.faint.b);
  const double ink[4] = {pal.text.r, pal.text.g, pal.text.b, pal.text.a};
  double y = box.top + kIcon + kIconGap;
  m.drawTextLines(cr, n.heading, x0, y, w, kHeadingSize, 2, ink, true, 0, true);
  y += box.headingH;
  if (box.codeH > 0) {
    y += kGap;
    m.drawText(cr, n.code, x0, y, w, box.codeH, kCodeSize, true, true, pal.text.r, pal.text.g, pal.text.b);
    y += box.codeH;
  }
  if (box.hintH > 0) {
    const double dim[4] = {pal.textDim.r, pal.textDim.g, pal.textDim.b, pal.textDim.a};
    m.drawTextLines(cr, n.hint, cx - box.hintW / 2, y + kGap, box.hintW, kNoticeHintSize, 3, dim, true);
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
    st.typed = next ? next->query : "";
    st.restore = true;
    if (m.page_ == Page::Relay && !m.view_.relaySources) {
      m.dropListPress();
      m.editing_ = false;
      m.openList_.close();
    }
  }
  if (next && next->grid && (change || !st.shown->grid ||
                             next->grid->pages.front() != st.shown->grid->pages.front())) {
    st.place = {next->anchor, 0, 0, next->offset};
    st.restore = true;
  }
  if (next && next->grid && (!st.shown || st.shown->grid != next->grid)) st.arrange(*next->grid);
  if (m.page_ == Page::Relay || !st.shown || !next || next->directory != st.shown->directory) m.dirty_ = true;
  st.shown = next;
  st.reported.reset();
}

void Menu::Impl::RelayPages::report(Impl& m) {
  auto& st = state(m);
  if (st.restore || !st.shown || !st.shown->grid || st.rows.empty() || m.editingFilter()) return;
  const double position = m.list_.offset + m.list_.fraction;
  if (st.reported == position) return;
  st.reported = position;
  const int last = static_cast<int>(st.rows.size()) - 1;
  const int row = std::clamp(static_cast<int>(std::ceil(position)), 0, last);
  const int end = st.rows[std::min(last, row + std::max(1, m.list_.rows) - 1)].end;
  const auto& id = st.shown->grid->cards[st.rows[row].first]->id;
  st.place = {id, st.rows[row].first, 0, row - position};
  MenuCommand command{MenuCommand::BrowseRelay};
  command.browse = std::make_shared<Browse>(Browse{Action::Visible, st.shown->visit, id,
                                                 row - position, static_cast<size_t>(end)});
  m.queueCommand(std::move(command));
}

void Menu::Impl::RelayPages::update(Impl& m, const MenuView& view) {
  if (view.relaySources != m.view_.relaySources) {
    clearInput(m);
    m.dropListPress();
    m.openList_.close();
    m.editing_ = false;
    auto& st = state(m);
    st.typed = st.shown ? st.shown->query : "";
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
  follow(m);
  if (m.page_ == Page::Relay && !m.view_.relaySources) report(m);
  if (m.page_ == Page::Relay && m.view_.relaySources) {
    const auto& prompt = m.view_.relaySources->prompt;
    const bool visible = prompt && prompt->until > static_cast<uint64_t>(std::time(nullptr));
    if (st.promptShown != visible) {
      st.promptShown = visible;
      m.dirty_ = true;
    }
    if (st.input && st.input->files.poll()) m.dirty_ = true;
  }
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
  if (!m.panelShown(kBrowser)) m.published_.forget();
}

bool Menu::Impl::RelayPages::isPicture(const std::string& path) {
  return path.compare(0, sizeof(kPictureKey) - 1, kPictureKey) == 0;
}

cairo_surface_t* Menu::Impl::RelayPages::picture(const Impl& m, const std::string& path, double w) {
  if (!m.relay_ || !m.relay_->pictures) return nullptr;
  return m.relay_->pictures->find(pictureRequest(path.substr(sizeof(kPictureKey) - 1), pictureWidth(w)));
}

bool Menu::Impl::RelayPages::pictureComing(const Impl& m, const std::string& path) {
  // The width doesn't matter for whether it failed.
  return m.relay_ && m.relay_->pictures &&
         !m.relay_->pictures->failed(pictureRequest(path.substr(sizeof(kPictureKey) - 1), 0));
}

const std::string& Menu::Impl::RelayPages::typed(const Impl& m) {
  static const std::string none;
  if (m.relay_ && m.relay_->input) return m.relay_->input->text;
  return m.relay_ ? m.relay_->typed : none;
}

void Menu::Impl::RelayPages::setText(Impl& m, const std::string& text) {
  if (auto& input = state(m).input) {
    if (text.size() <= input->action().maxBytes) {
      input->text = text;
      m.typedChanged();
    }
    return;
  }
  if (text.size() > 400) return;  // words to search for, not a page of them
  state(m).typed = text;
  m.typedChanged();
}

MenuCommand Menu::Impl::RelayPages::submitText(Impl& m) {
  RelayMenu& st = state(m);
  if (st.input) return submitSource(m, st.input->page, st.input->index, st.input->text);
  if (m.view_.relaySources || !st.shown) return {};
  m.editing_ = false;
  m.dirty_ = true;
  return navigate(Action::Search, st.shown->visit, st.typed);
}

// The keyboard goes; words not sent with it.
void Menu::Impl::RelayPages::stopEditing(Impl& m) {
  RelayMenu& st = state(m);
  clearInput(m);
  st.typed = st.shown ? st.shown->query : "";
  m.editing_ = false;
  m.dirty_ = true;
}
