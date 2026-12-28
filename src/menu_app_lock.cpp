// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "location.h"
#include "menu_grid.h"
#include "menu_list_parts.h"
#include "menu_movietv.h"
#include "menu_parts.h"
#include "menu_relay.h"
#include "menu_stash.h"

#include <algorithm>
#include <cstdio>
#include <utility>

// The app lock (app_lock.h): Settings' group; the PIN's page, alone on the
// browser's page while a PIN is asked for: what for, the digits typed as
// dots, a number pad and one message line; and the App lock page, where
// what it hides is chosen. The PIN's page only sends the digits (EnterPin):
// AppLock checks them, and the view says what it answered.

namespace {

constexpr int kPad = kit::kPanelInset + kit::kSpaceEdge;  // from the panel's rectangle
constexpr int kKeyW = 200, kPinKeyH = kit::kTileMax;
constexpr int kWidth = 3 * kKeyW + 2 * kit::kSpace, kLeft = kPageCenterX - kWidth / 2;
constexpr int kWellY = kPad + kit::kPageHeaderH + kit::kSpace;
constexpr int kKeysY = kWellY + kit::kRowStep + kit::kRowH;
constexpr int kKeysBottom = kKeysY + 4 * kPinKeyH + 3 * kit::kSpace;

}  // namespace

void Menu::Impl::layoutAppLockGroup(PageLayout& page) {
  const AppLockStrings& t = text().appLock;
  GroupLayout lock = page.group(2, t.group);
  if (view_.appLock.pinSet)
    lock.buttons({{t.manage, "", command(MenuCommand::ManageLock)}});
  else
    lock.buttons({{t.set, "", command(MenuCommand::SetPin)}}).tip(t.hint);
}

Menu::Impl::FrameBox Menu::Impl::pinBox() const {
  const int cancel = view_.appLock.ask == AppLockView::Ask::Unlock ? 0 : kit::kSpace + kit::kDialogButtonH;
  const int h = kKeysBottom + cancel + kPad;
  return {kLeft - kPad, (kBrowserHeight - h) / 2, kWidth + 2 * kPad, h};
}

void Menu::Impl::drawPinHeading(cairo_t* cr) const {
  using Ask = AppLockView::Ask;
  using Said = AppLockView::Said;
  const AppLockStrings& t = text().appLock;
  const AppLockView& v = view_.appLock;
  const Palette& pal = palette();
  const int top = pinBox().y;
  const char* title = v.ask == Ask::New ? t.enterNew : v.ask == Ask::Again ? t.again : t.enter;
  drawText(cr, title, kLeft, top + kPad, kWidth, kit::kPageHeaderH, kit::kTitleSize, true, true,
           pal.text.r, pal.text.g, pal.text.b);

  drawFinish(cr, Finish::Sunk, kLeft, top + kWellY, kWidth, kit::kRowStep, kit::kCorner);
  const int count = static_cast<int>(pinPad_.typed.size());
  setColor(cr, pal.text);
  for (int i = 0; i < count; ++i) {
    const double x = kPageCenterX + (i - (count - 1) / 2.0) * kit::kSpaceWide;
    cairo_arc(cr, x, top + kWellY + kit::kRowStep / 2, 8, 0, 2 * M_PI);
    cairo_fill(cr);
  }

  const int wait = view_.appLockWait;
  std::string message;
  if (wait > 0) {
    char time[16], line[256];
    std::snprintf(time, sizeof(time), "%d:%02d", wait / 60, wait % 60);
    std::snprintf(line, sizeof(line), t.wait, time);
    message = line;
  } else if (v.said != Said::Nothing) {
    message = v.said == Said::Wrong ? t.wrong : t.mismatch;
  } else if (v.ask == Ask::New) {
    message = t.digits;
  }
  const Rgba& ink = wait > 0 ? pal.gold : v.said != Said::Nothing ? pal.textDanger : pal.textDim;
  drawText(cr, message, kLeft, top + kKeysY - kit::kRowH, kWidth, kit::kRowH, kit::kRowSize, false, true,
           ink.r, ink.g, ink.b);
}

void Menu::Impl::layoutPinPage() {
  const int top = pinBox().y;
  const Strings& s = text();
  // 1 to 9, then Backspace, 0 and OK, as on a phone.
  auto key = [&](int at, const std::string& label, bool disabled, std::function<MenuCommand()> action) -> Button& {
    Button& b = buttons_.emplace_back(Button{kBrowser, kLeft + (at % 3) * (kKeyW + kit::kSpace),
                                            top + kKeysY + (at / 3) * (kPinKeyH + kit::kSpace), kKeyW, kPinKeyH});
    b.label = label;
    b.action = std::move(action);
    b.radius = kit::kCorner;
    b.fontSize = kit::kTitleSize;
    b.disabled = disabled;
    return b;
  };
  const std::string& typed = pinPad_.typed;
  const bool full = typed.size() >= AppLock::kMaxDigits || view_.appLockWait > 0;
  for (int d = 1; d <= 10; ++d) {
    const char digit = static_cast<char>('0' + d % 10);
    key(d == 10 ? 10 : d - 1, std::string(1, digit), full, [this, digit] {
      pinPad_.typed += digit;
      return MenuCommand{};
    });
  }
  Button& backspace = key(9, "", typed.empty(), [this] {
    pinPad_.typed.pop_back();
    return MenuCommand{};
  });
  backspace.icon = Icon::Backspace;
  backspace.iconSize = 36;
  backspace.tooltip = s.backspace;
  key(11, s.ok, typed.size() < AppLock::kMinDigits || view_.appLockWait > 0, [this] {
    return MenuCommand{MenuCommand::EnterPin, 0, std::exchange(pinPad_.typed, {})};
  }).primary = true;
  if (view_.appLock.ask != AppLockView::Ask::Unlock) {
    Button& cancel = key(13, s.cancel, false, command(MenuCommand::CancelPin));
    cancel.h = kit::kDialogButtonH;
    cancel.fontSize = kit::kRowSize;
    cancel.bare = true;
  }
}

// Where Stash's folders are here.
std::vector<std::string> Menu::Impl::stashPlaces() const {
  std::vector<std::string> folders;
  for (const StashFolderMap& map : view_.stash->folders) folders.push_back(map.to);
  if (folders.empty() && stashCatalog())
    for (const StashCatalogFolder& folder : stashCatalog()->folders())
      if (folder.listed > 0) folders.push_back(folder.folder);
  return folders;
}

// What can be hidden: the media servers, Relay, the sidebar's places but
// home, the computers found, and what is chosen but not there now.
std::vector<Menu::Impl::LockSource> Menu::Impl::lockSources() const {
  std::vector<LockSource> list;
  auto add = [&](LockSource source) {
    const bool line = source.id.find_first_of("\t\n") == std::string::npos;  // as settings.conf keeps it
    if (line && std::none_of(list.begin(), list.end(), [&](const auto& known) { return known.id == source.id; }))
      list.push_back(std::move(source));
  };
  auto address = [](const std::string& location) {
    const size_t start = location.find("://");
    return start == std::string::npos ? location : location.substr(start + 3);
  };
  auto last = [](const std::string& path) { return path.substr(path.find_last_of('/') + 1); };
  if (const StashSettings& stash = *view_.stash; !stash.url.empty()) {
    LockSource source{"stash", mediaServer(stash.kind).name(), address(stash.url), mediaServerIcon(stash.kind)};
    std::vector<std::string> folders = stashPlaces();
    for (std::string& folder : folders) {
      while (folder.size() > 1 && folder.back() == '/') folder.pop_back();
      if (!folder.empty() && folder.find_first_of("\t\n") == std::string::npos) source.with += folder + "\n";
    }
    add(source);
    for (const std::string& folder : folders)
      if (!folder.empty()) add({folder, last(folder), address(folder), Icon::Folder});
  }
  for (const auto& server : view_.movieTv->servers) {
    const auto service = std::find_if(view_.movieTv->services.begin(), view_.movieTv->services.end(),
                                      [&](const auto& entry) { return entry.id == server.service; });
    if (service != view_.movieTv->services.end())
      add({server.id, service->name, movieTvServerName(*view_.movieTv, server), serviceIcon(server.service)});
  }
  if (view_.relay) add({"relay", text().relay.section, view_.relayStatus.name, Icon::Computer});
  for (const Places::Place& place : navigation_.places.places())
    if (place.kind != Places::Kind::Home) add({place.path, place.label, address(place.path), placeIcon(place.kind)});
  for (const remote::Server& server : networkServers())
    add({server.root, server.name, address(server.root), Icon::Computer});
  for (const auto& [id, also] : services_.appLock->sources()) {
    const std::string& name = also.empty() ? id : also;
    if (id[0] == '/') add({id, last(id), id, Icon::Folder});
    else if (remote::isRemote(id)) add({id, last(name), address(id), remote::root(id) == id ? Icon::Computer : Icon::Folder});
    else add({id, name, "", id == "relay" ? Icon::Computer : Icon::Storage});
  }
  return list;
}

void Menu::Impl::layoutAppLockPage() {
  const AppLockStrings& t = text().appLock;
  double right = kContentRight;
  headerButton(right, text().done, command(MenuCommand::CancelPin), true);
  headerButton(right, t.change, command(MenuCommand::ChangePin));
  headerButton(right, t.remove, command(MenuCommand::RemovePin));
  contentTitle(t.group, "", right);

  constexpr double tileH = 96, wholeY = kBrowserToolsY + 8, headingY = wholeY + tileH + 28, headingH = 34;
  auto tile = [&](double x, double y, double w, double h, const LockSource& source, bool chosen) -> Button& {
    Button& b = buttons_.emplace_back(Button{kBrowser, x, y, w, h});
    b.radius = kCardCorner;
    b.card = b.raised = true;
    b.part = PartKind::List;
    b.look = static_cast<int>(ListLook::LockSource);
    b.label = source.name;
    b.detail = source.about;
    b.icon = source.icon;
    b.selected = chosen;
    return b;
  };
  contentEdges();
  list_.top = headingY + headingH + 12;
  list_.bottom = kListBottom;
  const bool whole = !view_.appLock.sources;
  const std::vector<LockSource> sources = lockSources();
  const auto grid = CardGrid::layout(*this, static_cast<int>(sources.size()), kContentLeft, kGalleryColumns, kGalleryGap,
      [](double) { return tileH; },
      [&](int i, CardGrid::Cell cell) {
        const LockSource& source = sources[i];
        const bool chosen = services_.appLock->chosen(source.id);
        Button& b = tile(cell.x, cell.y, cell.w, cell.h, source, chosen);
        b.scrolls = true;
        // A name is kept for a server that is signed out later. What comes
        // with a source is chosen with it, and then has a tile of its own.
        const bool path = source.id[0] == '/' || remote::isRemote(source.id);
        b.action = [c = MenuCommand{MenuCommand::ChooseSources, chosen ? 0.0 : 1.0,
                                    source.id + (path ? "" : "\t" + source.name) + "\n" +
                                        (chosen ? "" : source.with)}] { return c; };
      });
  tile(kContentLeft, wholeY, grid.width, tileH, {"", t.whole, "", Icon::Lock}, whole).action =
      whole ? std::function<MenuCommand()>([] { return MenuCommand{}; }) : command(MenuCommand::ChooseSources);
  if (sources.empty()) return;
  Button& heading = buttons_.emplace_back(
      Button{kBrowser, kContentLeft + kit::kSpace, headingY, kContentRight - kContentLeft - kit::kSpace, headingH});
  heading.part = PartKind::List;
  heading.look = static_cast<int>(ListLook::GroupTitle);
  heading.label = t.only;
}

// A source's tile: its icon, its name over where it is, and a tick once chosen.
void Menu::Impl::drawLockSource(cairo_t* cr, const Button& b) const {
  constexpr double icon = 38, tick = 34, nameX = 82;
  const Palette& pal = palette();
  const Rgba& ink = b.selected ? pal.textAccent : pal.textDim;
  const double cy = b.y + b.h / 2, x = b.x + nameX, w = b.w - nameX - (b.selected ? 64 : 20);
  drawIcon(cr, b.icon, b.x + 44, cy, icon, ink.r, ink.g, ink.b);
  const bool one = b.detail.empty();
  drawText(cr, b.label, x, one ? b.y : b.y + 17, w, one ? b.h : 32, kit::kRowSize, false, false, pal.text.r, pal.text.g,
           pal.text.b);
  if (!one)
    drawText(cr, b.detail, x, b.y + 49, w, 30, kit::kNoteSize, false, false, pal.textDim.r, pal.textDim.g,
             pal.textDim.b);
  if (!b.selected) return;
  roundedRect(cr, b.x + 2, b.y + 2, b.w - 4, b.h - 4, b.radius - 2);
  setColor(cr, pal.accent);
  cairo_set_line_width(cr, 4);
  cairo_stroke(cr);
  const double tx = b.x + b.w - 20 - tick / 2;
  drawFinish(cr, Finish::Primary, tx - tick / 2, cy - tick / 2, tick, tick, tick / 2);
  drawIcon(cr, Icon::Check, tx, cy, tick * 0.62, 1, 1, 1);
}

// At the right of the sidebar's first row: what is hidden is shown with the
// PIN, or hidden again.
void Menu::Impl::layoutPadlock() {
  const bool hiding = view_.appLock.hiding;
  const AppLockStrings& t = text().appLock;
  Button& b = addRound(hiding ? Icon::Lock : Icon::LockOpen, hiding ? t.show : t.hide,
                       command(hiding ? MenuCommand::UnlockSources : MenuCommand::LockSources),
                       kNavLeft + kNavWidth - kNavRowH, kNavTop, kNavRowH);
  b.panel = kBrowser;
  b.nav = true;
  b.radius = kit::kCorner;
  b.iconSize = 26;
}

// The page for what the app lock asks: Main for none.
Menu::Impl::Page Menu::Impl::lockPage() const {
  const auto ask = view_.appLock.ask;
  return ask == AppLockView::Ask::Nothing ? Page::Main : ask == AppLockView::Ask::Choose ? Page::AppLock : Page::Pin;
}

// Settings' steps end when their page is left, but not for the next step's;
// locked, it stays.
void Menu::Impl::leaveLockPage() {
  pinPad_.typed.clear();
  if (page_ == lockPage() && view_.appLock.ask != AppLockView::Ask::Unlock) queueCommand({MenuCommand::CancelPin});
}

// The page shown for what the app lock asks (update(), the view just
// taken): locked, the PIN's page and nothing over it; a step begun, its
// page; ended, Settings again or, from the padlock, the browser, or
// unlocked, the strip.
void Menu::Impl::followAppLock(const AppLockView& was) {
  using Ask = AppLockView::Ask;
  const Ask ask = view_.appLock.ask;
  const bool mine = page_ == Page::Pin || page_ == Page::AppLock, main = page_ == Page::Main;
  if (!mine) pinPad_.fromSettings = settingsPageShown();
  if (ask != was.ask) pinPad_.typed.clear();
  const bool hid = view_.appLock.hiding != was.hiding;
  if (hid) followHiding();
  const bool show = ask == Ask::Unlock ? page_ != Page::Pin || dialog_ != Dialog::None
                                       : ask != Ask::Nothing && ask != was.ask && page_ != lockPage();
  if (show && setup_ && ask == Ask::Unlock) {
    // The PIN replaces setup's editor. Drop its draft and pending sign-in
    // before a reply can reopen a dialog over the lock.
    StashPages::leaveSettings(*this);
    leaveMediaServers();
  }
  if (show) {
    showPage(lockPage());
    if (ask == Ask::Choose) network_.discovery.scan();
  } else if (ask == Ask::Nothing && (hid ? !main : mine && was.ask != Ask::Nothing)) {
    if (was.ask == Ask::Unlock) showPage(Page::Main);
    else if (pinPad_.fromSettings) showPage(Page::Settings);
    else showBrowser();
  }
}

// What was typed can name what is hidden, on pages that stay too: every
// source's start anew. Relay's worker drops its own (RelayLink::handle()).
void Menu::Impl::forgetSearches() {
  files_.filter.clear();
  files_.returnTo = {};
  files_.browsing.clear();
  libraryPage_.filter.clear();
  if (const auto* server = MovieTvPages::server(*this, view_)) MovieTvPages::start(*this, *server);
  if (stashMenu_) {
    StashMenu fresh;
    fresh.kind = stashMenu_->kind;
    fresh.performer = stashMenu_->performer;
    fresh.studio = stashMenu_->studio;
    *stashMenu_ = std::move(fresh);
  }
}

// The chosen sources hidden or shown: nothing that a page, dialog or list
// kept of them stays. followAppLock() shows the page that comes next.
void Menu::Impl::followHiding() {
  showPage(Page::Main);
  if (view_.appLock.hiding) forgetSearches();
  if (movieTv_ && hides(movieTv_->serverId)) movieTv_.reset();
  if (hides(directory())) openDirectory(directory());
  dropHiddenPlayed();
  setStash(attachedStash_);
  libraryPage_.listStale = true;
  dirty_ = true;
}

// Previous, Next and Shuffle go through what isn't hidden.
void Menu::Impl::dropHiddenPlayed() {
  played_.list.erase(std::remove_if(played_.list.begin(), played_.list.end(),
                                    [this](const std::string& path) { return hides(path); }),
                     played_.list.end());
}

// Its tab names what is hidden.
bool Menu::Impl::settingsHidden(SettingsSection section) const {
  if (section == SettingsSection::Scripts) return !view_.scripts.enabled;
  if (section == SettingsSection::Relay) return hides("relay");
  if (section != SettingsSection::MediaServers) return false;
  const auto& servers = view_.movieTv->servers;
  const auto places = view_.appLock.hiding ? stashPlaces() : std::vector<std::string>();
  return hides("stash") || std::any_of(servers.begin(), servers.end(), [this](const auto& s) { return hides(s.id); }) ||
         std::any_of(places.begin(), places.end(), [this](const std::string& folder) { return hides(folder); });
}
