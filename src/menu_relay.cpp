#include "menu_relay.h"

#include "app_dirs.h"
#include "relay_link.h"
#include "deovr_lists.h"
#include "menu_list_parts.h"
#include "menu_style.h"

#include <glib.h>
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
constexpr double kTabMostW = 360;  // a tab at its widest; a longer name is cut short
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

StashImages::Request pictureRequest(const std::string& url, int width) {
  StashImages::Request r;
  r.kind = StashImages::Kind::Cover;
  r.id = addressId(url);
  r.url = url;
  r.width = width;
  return r;
}

int pictureWidth(double w) { return static_cast<int>(std::ceil(w * menu_geometry::kRasterScale)); }

double cardHeight(double w) {
  return kCardIn + std::round((w - 2 * kCardIn) * 9 / 16) + kCardNameGap + 3 * kCardLine + kit::kSpace;
}

const deovr::Lists* listsOf(const MenuView& view) {
  return view.relay && view.relayStatus.link == RelayStatus::Link::Connected
             ? view.relayLists->lists.get()
             : nullptr;
}

// The list with the tab's id, else the first; null if there are none.
const deovr::List* listOf(const deovr::Lists* lists, const std::string& tab) {
  if (!lists || lists->lists.empty()) return nullptr;
  for (const deovr::List& l : lists->lists)
    if (l.id == tab) return &l;
  return &lists->lists.front();
}

}  // namespace

RelayMenu& Menu::Impl::RelayPages::state(Impl& m) {
  if (!m.relay_) m.relay_ = std::make_unique<RelayMenu>();
  return *m.relay_;
}

const deovr::List* Menu::Impl::RelayPages::shownList(Impl& m) {
  return listOf(listsOf(m.view_), state(m).tab);
}

double Menu::Impl::RelayPages::layoutNavigation(Impl& m, double y) {
  Button& row = m.navRow(m.text().relay.section, Icon::Computer, m.page_ == Page::Relay, y, false,
                         [&m] { show(m); });
  if (m.view_.relayStatus.local != RelayStatus::Local::Hidden)
    row.action = [&m] {
      show(m);
      return MenuCommand{MenuCommand::VisitRelay};
    };
  return y + row.h + kit::kSpacePiece;
}

void Menu::Impl::RelayPages::show(Impl& m) {
  m.showPage(Page::Relay);
  state(m).placePending = true;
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
  st.typed = st.sent;
  if (st.pictures && !st.wanted.empty()) st.pictures->want({});
  st.wanted.clear();
}

void Menu::Impl::RelayPages::showTab(Impl& m, const std::string& id) {
  RelayMenu& st = state(m);
  st.tab = id;
  st.placePending = true;
  m.openList_.close();
  m.dirty_ = true;
}

// The header row and the tools row over the cards (or over what the page
// says instead), or over where the link stands while it has no lists.
void Menu::Impl::RelayPages::layout(Impl& m) {
  RelayMenu& st = state(m);
  if (st.pc != m.view_.relayStatus.selected) {
    st.pc = m.view_.relayStatus.selected;
    st.tab.clear();
    st.typed.clear();
    st.sent.clear();
    st.places.clear();
    st.placePending = true;
    m.dropListPress();
    m.editing_ = false;
    m.openList_.close();
  }
  m.contentEdges();
  m.listShowsFolder_ = false;
  m.listColumns_ = false;
  if (m.view_.relaySources) {
    layoutSources(m);
    return;
  }
  const deovr::Lists* lists = listsOf(m.view_);
  const bool tabs = lists && !lists->lists.empty();
  if (!tabs) {
    if (m.editingFilter()) stopEditing(m);
    m.openList_.close();
  }
  const bool editing = m.editingFilter();
  m.list_.top = tabs ? kGridTop : kBrowserToolsY;
  m.list_.bottom = editing ? kKeyboardY - 16 : kListBottom;
  if (m.view_.relayLists->generation != st.generation) {
    st.generation = m.view_.relayLists->generation;
    st.placePending = true;
  }
  const deovr::List* list = shownList(m);
  if (list) st.tab = list->id;
  if (list && !list->items.empty()) {
    layoutGrid(m, *list);
  } else {
    if (!st.wanted.empty()) {
      st.pictures->want({});
      st.wanted.clear();
    }
    m.list_.count = 0;
    m.list_.rows = 1;
    layoutLink(m);
  }
  const RelayStatus& s = m.view_.relayStatus;
  const RelayStrings& t = m.text().relay;
  std::string status;
  if (s.onDevice && s.tools != RelayStatus::Tools::Ready)
    status = s.progress;
  else if (tabs && m.view_.relayLists->reading == RelayLists::Reading::Failed)
    status = named(t.listsFailed, s.name.empty() ? t.name : s.name);
  else if (list && !list->items.empty() && list->state != deovr::List::State::Ready)
    status = list->state == deovr::List::State::Loading ? m.text().loading : list->message;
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
  m.contentTitle(t.section, "", titleRight, status);
  if (tabs) {
    const double right = m.toolsJumps(
        kBrowserToolsY,
        [&m] {
          m.list_.setPosition(0);
          return MenuCommand{};
        },
        [&m] {
          m.list_.offset = 1 << 30;  // clamped to the last page by the layout
          return MenuCommand{};
        });
    const double x = right - kSearchW;
    m.toolsSearch(x, kBrowserToolsY, right, st.typed, t.search, editing,
                  [&m] {
                    m.editing_ = true;
                    m.dirty_ = true;
                    return MenuCommand{};
                  },
                  [&m] {
                    state(m).typed.clear();
                    return submitText(m);
                  });
    layoutTabs(m, x - kit::kSpace);
  }
  if (editing) m.layoutKeyboard();
}

// One tab a list, in Relay's order, in a well along the tools row;
// those that don't fit under More, at the well's end (the one shown always
// among those that do).
void Menu::Impl::RelayPages::layoutTabs(Impl& m, double right) {
  const deovr::Lists* lists = listsOf(m.view_);
  const deovr::List* shown = shownList(m);
  if (!lists || !shown) return;
  const RelayStrings& t = m.text().relay;
  const double most = kTabMostW - 2 * kButtonPadX;
  auto cut = [&m, most](const std::string& name) {
    if (m.textWidth(name, kit::kWellSize, false) <= most) return name;
    const glong chars = g_utf8_strlen(name.c_str(), -1);
    glong lo = 0, hi = chars;
    while (lo < hi) {  // the most characters that fit before the ellipsis
      const glong mid = (lo + hi + 1) / 2;
      const std::string part(name.c_str(), g_utf8_offset_to_pointer(name.c_str(), mid) - name.c_str());
      if (m.textWidth(part + "…", kit::kWellSize, false) <= most) lo = mid;
      else hi = mid - 1;
    }
    return std::string(name.c_str(), g_utf8_offset_to_pointer(name.c_str(), lo) - name.c_str()) + "…";
  };
  std::vector<ToolPiece> tabs;
  int chosen = 0;
  for (const deovr::List& l : lists->lists) {
    ToolPiece p;
    p.label = cut(l.name.empty() ? l.id : l.name);
    if (p.label != l.name) p.tooltip = l.name;
    p.chosen = &l == shown;
    if (p.chosen) chosen = static_cast<int>(tabs.size());
    p.action = [&m, id = l.id] {
      showTab(m, id);
      return MenuCommand{};
    };
    tabs.push_back(std::move(p));
  }
  const double room = right - kContentLeft;
  std::vector<ToolPiece> pieces = tabs;
  std::vector<int> hidden;
  if (m.toolsWellWidth(tabs) > room) {
    ToolPiece more;
    more.label = t.more;
    more.count = "00";  // room for its count
    const double moreW = m.pieceWidth(more) + kit::kSpacePiece;
    std::vector<int> kept;
    double w = kit::kSpacePiece + moreW;
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i) {
      const double tw = m.pieceWidth(tabs[i]) + kit::kSpacePiece;
      if (w + tw > room) break;
      kept.push_back(i);
      w += tw;
    }
    if (std::find(kept.begin(), kept.end(), chosen) == kept.end()) {
      const double cw = m.pieceWidth(tabs[chosen]) + kit::kSpacePiece;
      while (!kept.empty() && w + cw > room) {
        w -= m.pieceWidth(tabs[kept.back()]) + kit::kSpacePiece;
        kept.pop_back();
      }
      kept.push_back(chosen);
    }
    pieces.clear();
    for (const int i : kept) pieces.push_back(tabs[i]);
    for (int i = 0; i < static_cast<int>(tabs.size()); ++i)
      if (std::find(kept.begin(), kept.end(), i) == kept.end()) hidden.push_back(i);
    more.count = std::to_string(hidden.size());
    more.chosen = m.openList_.is(Dropdown::RelayLists);
    more.action = [&m] {
      m.openList_.toggle(Dropdown::RelayLists);
      return MenuCommand{};
    };
    pieces.push_back(std::move(more));
  }
  m.toolsWell(kContentLeft, kBrowserToolsY, pieces);
  if (hidden.empty()) {
    if (m.openList_.is(Dropdown::RelayLists)) m.openList_.close();
    return;
  }
  Button& opener = m.buttons_.back();
  opener.opens = Dropdown::RelayLists;
  if (!m.openList_.is(Dropdown::RelayLists)) return;
  layoutMore(m, opener, *lists, hidden);
}

// Long menus fill down, then across, inside the page.
void Menu::Impl::RelayPages::layoutMore(Impl& m, const Button& opener, const deovr::Lists& lists,
                                           const std::vector<int>& hidden) {
  constexpr double step = strip::kListItemH + kit::kSpacePiece;
  const double y = opener.y + opener.h + kit::kSpacePiece + kit::kSpaceTight + kPopPad;
  const int rows = static_cast<int>((kListBottom - kPopPad - y + kit::kSpacePiece) / step);
  const int columns = (static_cast<int>(hidden.size()) + rows - 1) / rows;
  const double gaps = (columns - 1) * kit::kSpaceTight;
  double w = 300 - 2 * kPopPad;
  for (const int i : hidden) {
    const deovr::List& l = lists.lists[i];
    w = std::max(w, m.textWidth(l.name.empty() ? l.id : l.name, kit::kRowSize, false) + 72);
  }
  w = std::min({w, kPopMostW, (kContentRight - kContentLeft - 2 * kPopPad - gaps) / columns});
  const double x = std::min(opener.x + kPopPad, kContentRight - kPopPad - columns * w - gaps);
  for (size_t k = 0; k < hidden.size(); ++k) {
    const deovr::List& l = lists.lists[hidden[k]];
    Button e = m.textButton(l.name.empty() ? l.id : l.name, Icon::None, [&m, id = l.id] {
      showTab(m, id);
      return MenuCommand{};
    });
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

// Cards in the File explorer's columns, as Stash's results are: a picture,
// the title, who it is by and Relay's note; LIVE on the picture of
// a live one, "Opening …" over the one pressed while its video is looked up.
void Menu::Impl::RelayPages::layoutGrid(Impl& m, const deovr::List& list) {
  RelayMenu& st = state(m);
  const RelayStrings& t = m.text().relay;
  constexpr int columns = kGalleryColumns;
  const double x0 = m.list_.left;
  const double cardW = m.gridCellWidth(x0, columns, kGalleryGap);
  const double rowH = cardHeight(cardW) + kGalleryGap;
  const int count = static_cast<int>(list.items.size());
  std::vector<std::string> ids;
  ids.reserve(list.items.size());
  for (const deovr::Item& item : list.items) ids.push_back(item.id);
  if (st.placePending) {
    st.placePending = false;
    const auto place = st.places.find(list.id);
    if (place != st.places.end())
      m.scrollToPlace(place->second, ids, columns);
    else
      m.list_.setPosition(0);
  }
  int first, end;
  m.gridRows(count, columns, rowH, first, end);
  for (int i = first; i < end; ++i) {
    const deovr::Item& item = list.items[i];
    const int cell = i - first;
    Button b;
    b.panel = kBrowser;
    b.x = x0 + (cell % columns) * (cardW + kGalleryGap);
    b.y = m.list_.top + (cell / columns - m.list_.fraction) * rowH;
    b.w = cardW;
    b.h = cardHeight(cardW);
    b.radius = kCardCorner;
    b.card = true;
    b.scrolls = true;
    b.label = item.title.empty() ? item.id : item.title;
    b.byline = item.by;
    std::string detail = item.note;
    if (item.length > 0) detail += (detail.empty() ? "" : " · ") + formatTime(item.length);
    b.detail = detail;
    if (item.picture.empty())
      b.icon = Icon::Video;
    else
      b.thumbPath = kPictureKey + item.picture;
    if (m.shortened(b.label, kit::kRowSize, cardW - 2 * kit::kSpace, b.byline.empty() ? 2 : 1))
      b.tooltip = b.label;
    b.action = [id = item.id] {
      MenuCommand c{MenuCommand::OpenRelayItem};
      c.path = id;
      return c;
    };
    m.buttons_.push_back(b);
    double px, py, pw, ph;
    m.listPicture(b, px, py, pw, ph);
    if (list.id == RelayLists::kSearchList && m.view_.relayStatus.onDevice) {
      Button source = m.textButton(t.sourceOptions, Icon::None, [id = item.id] {
        return MenuCommand{MenuCommand::OpenRelaySources, 0, id};
      });
      source.panel = kBrowser;
      source.fontSize = kit::kRowSize;
      source.w = std::min(pw - 2 * kit::kSpaceTight, m.textWidth(source.label, source.fontSize, false) + 32);
      source.h = kPlaceRowH;
      source.radius = kit::kCorner;
      source.x = px + pw - kit::kSpaceTight - source.w;
      source.y = py + ph - kit::kSpaceTight - source.h;
      source.scrolls = true;
      m.buttons_.push_back(source);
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
  wantPictures(m, list, first, end, m.list_.rows * columns, cardW - 2 * kCardIn);
  m.addScrollbar();
  st.places[list.id] = m.listPlace(ids, columns);
}

// The cards on screen first, then a screen's worth after them and a row
// before: no more. Asked again only when that changes.
void Menu::Impl::RelayPages::wantPictures(Impl& m, const deovr::List& list, int first, int end, int page,
                                              double pictureW) {
  RelayMenu& st = state(m);
  const int count = static_cast<int>(list.items.size());
  std::vector<std::string> urls;
  std::set<std::string> taken;
  auto add = [&](int i) {
    if (i < 0 || i >= count) return;
    const std::string& url = list.items[i].picture;
    if (!url.empty() && taken.insert(url).second) urls.push_back(url);
  };
  for (int i = first; i < end; ++i) add(i);
  for (int i = end; i < end + page; ++i) add(i);
  for (int i = first - 1; i >= first - kGalleryColumns; --i) add(i);
  const int width = pictureWidth(pictureW);
  if (urls == st.wanted && width == st.wantedWidth) return;
  if (!st.pictures) {
    st.pictures = std::make_unique<StashImages>(cacheDir() / "relay", kPictureBudget);
    st.pictures->start();
  }
  st.wanted = urls;
  st.wantedWidth = width;
  std::vector<StashImages::Request> requests;
  requests.reserve(urls.size());
  for (const std::string& url : urls) requests.push_back(pictureRequest(url, width));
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
  if (listsOf(m.view_)) {
    if (l.lists->lists.empty()) return {Icon::Computer, named(t.noLists, pc), "", "", false};
    const deovr::List* list = listOf(l.lists.get(), m.relay_ ? m.relay_->tab : std::string());
    if (!list->items.empty()) return {};
    using State = deovr::List::State;
    switch (list->state) {
      case State::Loading: return {Icon::Refresh, m.text().loading, "", "", false};
      case State::Needs:
      case State::Failed:
        return {Icon::Warning, list->message.empty() ? named(t.listsFailed, pc) : list->message, "", "", false};
      case State::Ready: break;
    }
    return {Icon::Video, list->empty.empty() ? std::string(m.text().libraryShowsNone) : list->empty, "", "",
            false};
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

// The lists (a new generation is laid out again, each list's place kept),
// the card being opened, and its video opened: the strip shows, as after
// any other open from a page.
void Menu::Impl::RelayPages::update(Impl& m, const MenuView& view) {
  if (view.relaySources != m.view_.relaySources) {
    clearInput(m);
    m.dropListPress();
    m.openList_.close();
    m.editing_ = false;
    state(m).typed = state(m).sent;
    state(m).placePending = true;
    m.dirty_ = true;
  }
  if (!view.relay) {
    m.showPage(Page::Files);
    return;
  }
  if (*view.relayLists != *m.view_.relayLists || view.relayPressed != m.view_.relayPressed ||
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
    if (std::unique_ptr<StashImages> pictures = std::move(st.pictures)) {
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

// The words sent once, and their results shown: the Search list from its
// top. None: the search cleared.
MenuCommand Menu::Impl::RelayPages::submitText(Impl& m) {
  RelayMenu& st = state(m);
  if (st.input) return submitSource(m, st.input->page, st.input->index, st.input->text);
  if (m.view_.relaySources) return {};
  st.sent = st.typed;
  m.editing_ = false;
  m.dirty_ = true;
  st.places.erase(RelayLists::kSearchList);
  showTab(m, RelayLists::kSearchList);
  MenuCommand c{MenuCommand::SearchRelay};
  c.path = st.sent;
  return c;
}

// The keyboard goes; words not sent with it.
void Menu::Impl::RelayPages::stopEditing(Impl& m) {
  RelayMenu& st = state(m);
  clearInput(m);
  st.typed = st.sent;
  m.editing_ = false;
  m.dirty_ = true;
}
