// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_setup.h"

#include "menu_movietv.h"
#include "menu_relay.h"
#include "menu_stash.h"
#include "platform.h"

namespace {

using View = MovieTvView;
using namespace setup;
constexpr double kManual = kBottom - 218;
constexpr double kWidth = kRight - kLeft;
constexpr double kRoom = kManual - kGap - kTop;
// Over the tiles, three columns: folders and Relay, On your network, Added.
constexpr double kCardsW = 440, kListW = (kWidth - kCardsW - 2 * kGap) / 2;
constexpr double kHead = 76, kRow = 110;
constexpr size_t kRows = 4;
// A form's group, further in from its dialog's edges.
constexpr double kFormSide = 8, kFormAbove = 20;
enum class Look { Tile, Card, Nearby, Saved };

const StashSettings* library(const MenuView& view, ServerKind kind) {
  const auto* saved = savedServer(*view.stash, *view.otherServers, kind);
  return saved && !saved->url.empty() ? saved : nullptr;
}

}  // namespace

MenuCommand SetupPages::search(Impl& m) {
  m.setup_->searched = true;
  m.network_.discovery.scan();
  return {MenuCommand::ScanSetupServers};
}

bool SetupPages::configured(const Impl& m) {
  return !m.setup_->places.empty() || !m.view_.movieTv->servers.empty() ||
         library(m.view_, ServerKind::Stash) || library(m.view_, ServerKind::Xbvr) ||
         !RelayPages::setupStatus(m).empty();
}

void SetupPages::updateMedia(Impl& m) {
  const auto& view = *m.view_.movieTv;
  auto& login = m.settingsPages_.movieTv;
  const bool added = std::holds_alternative<View::Added>(view.setup) && !login.shownAdded;
  MovieTvPages::Login::sync(m, view);
  if (added) {
    m.setup_->addedPage = 0;
    m.queueCommand({MenuCommand::CancelMovieTv});
  }
}

// The two lists are rebuilt from the owners' snapshots. Buttons retain an
// identity, never an index into the last frame's discoveries or saved rows.
class SetupPages::Media {
 public:
  explicit Media(Impl& menu) : m(menu), s(*m.setup_), t(m.text()), u(t.setup) {}
  void layout();

 private:
  Impl& m;
  SetupMenu& s;
  const Strings& t;
  const SetupStrings& u;
  using Click = std::function<MenuCommand()>;
  struct Row {
    Icon icon;
    std::string title, detail, action;
    Click click;
    Lamp lamp = Lamp::None;
  };
  std::vector<Row> nearby, saved;
  void servers();
  void folders();
  void cards(const std::string& relay);
  void manual();
  void list(bool found, const std::vector<Row>& rows, size_t& page);
  bool searching() const { return m.view_.movieTv->scanning || m.network_.discovery.scanning(); }
  void refresh(double right);
  void footer();
  Button& item(Look look, const Row& row, double x, double y, double w, double h);
};

auto SetupPages::Media::item(Look look, const Row& row, double x, double y, double w, double h) -> Button& {
  auto b = m.textButton(row.title, row.icon, row.click);
  b.part = PartKind::SetupMedia;
  b.look = static_cast<int>(look);
  b.detail = row.detail;
  b.caption = row.action;
  b.lamp = static_cast<int>(row.lamp);
  b.bare = look != Look::Tile;
  b.radius = kit::kCorner;
  return add(m, std::move(b), x, y, w, h);
}

void SetupPages::Media::servers() {
  const auto& movies = *m.view_.movieTv;
  for (const auto& service : movies.services)
    for (const auto& group : movies.nearby) {
      if (service.id != group.service) continue;
      for (const auto& server : group.choices) {
        if (!server.saved.empty()) continue;
        nearby.push_back({serviceIcon(service.id), server.name, service.name + " · " + server.address,
                          service.abilities.linkSite.empty() ? t.network.signIn : u.link,
                          [&m = m, service, server] { return MovieTvPages::Login::nearby(m, service, server); }});
      }
    }
  for (const auto& server : movies.servers) {
    const auto& c = server.connection;
    const auto lamp = std::holds_alternative<View::Connected>(c) ? Lamp::Ok :
                      std::holds_alternative<View::Probing>(c) ? Lamp::Busy :
                      std::holds_alternative<View::SignedOut>(c) ? Lamp::None : Lamp::Failed;
    std::string detail = lamp == Lamp::Ok ? t.movieTv.connected : movieTvConnectionText(c);
    for (const auto& service : movies.services)
      if (service.id == server.service) detail = service.name + " · " + detail;
    saved.push_back({serviceIcon(server.service), movieTvServerName(movies, server), detail, {},
                     [&m = m, id = server.id] { return MovieTvPages::Login::forget(m, id); }, lamp});
  }
  for (auto kind : {ServerKind::Stash, ServerKind::Xbvr}) {
    const auto* server = library(m.view_, kind);
    if (!server) continue;
    const auto state = StashPages::settingsShown(m);
    const auto lamp = server->enabled ? state.lamp : Lamp::None;
    const auto detail = !server->enabled ? t.off : !state.connected ? t.movieTv.enabled :
                        lamp == Lamp::Ok ? t.movieTv.connected : lamp == Lamp::Busy ? u.syncing : state.state;
    saved.push_back({mediaServerIcon(kind), mediaServer(kind).name(), detail, {}, [&m = m, kind] {
      StashPages::forgetServer(m, kind);
      return MenuCommand{};
    }, lamp});
  }
}

void SetupPages::Media::folders() {
  for (const auto& pc : m.network_.discovery.servers()) {
    const auto root = remote::root("smb://" + pc.address);
    if (std::any_of(s.places.begin(), s.places.end(), [&](const auto& p) {
          return remote::isRemote(p) && remote::root(p) == root;
        })) continue;
    nearby.push_back({Icon::Storage, pc.name, "SMB · " + pc.address, u.browse, [&m = m, root] {
      editFolders(m, root);
      return MenuCommand{};
    }});
  }
  if (s.places.empty()) return;
  const auto& path = s.places.front();
  std::string name = path.substr(path.rfind('/') + 1);
  if (remote::isRemote(path)) name = m.serverName(remote::root(path)) + " / " + name;
  if (s.places.size() > 1) name += " +" + std::to_string(s.places.size() - 1);
  saved.push_back({Icon::Folder, name, u.pinned, t.stashSetup.edit, [&m = m] {
    editFolders(m);
    return MenuCommand{};
  }, Lamp::Ok});
}

void SetupPages::Media::cards(const std::string& relay) {
  const bool offer = RelayPages::setupOffered(m);
  const double h = offer ? (kRoom - kGap) / 2 : kRoom;
  auto card = [&](double y, const Row& row) {
    m.addGroup(kLeft, y, kCardsW, h, "");
    item(Look::Card, row, kLeft, y, kCardsW, h);
  };
  card(kTop, {Icon::Folder, s.places.empty() ? u.pickFolders : u.editFolders,
       kStandaloneHeadset ? u.headsetShares : u.computerShares, {}, [&m = m] {
    editFolders(m);
    return MenuCommand{};
  }});
  if (offer)
    card(kTop + h + kGap, {Icon::Video, relay.empty() ? u.setupRelay : u.manageRelay, u.relayHint, {},
                           [&m = m] { return RelayPages::setUp(m); }});
}

void SetupPages::Media::manual() {
  m.addGroup(kLeft, kManual, kWidth, kBottom - kManual, "");
  m.addLabel(kTextLeft, kManual, kWidth - 48, kHead, u.manual, kit::kRowSize);
  std::vector<Row> tiles;
  for (const auto& service : m.view_.movieTv->services)
    tiles.push_back({serviceIcon(service.id), service.name, {}, {}, [&m = m, service] {
      return MovieTvPages::Login::manual(m, service);
    }});
  for (auto kind : {ServerKind::Stash, ServerKind::Xbvr})
    tiles.push_back({mediaServerIcon(kind), mediaServer(kind).name(), {}, {}, [&m = m, kind] {
      const auto* server = library(m.view_, kind);
      if (server && !server->enabled)
        return StashPages::connectServer(m, {MenuCommand::UseServer, static_cast<double>(kind)});
      StashPages::editServer(m, kStashAddress, kind);
      return MenuCommand{};
    }});
  const double step = (kWidth - kit::kSpace) / tiles.size();
  double x = kLeft + kit::kSpace;
  for (const auto& tile : tiles) {
    item(Look::Tile, tile, x, kManual + kHead, step - kit::kSpace, kBottom - kManual - kHead - kGap);
    x += step;
  }
}

void SetupPages::Media::refresh(double right) {
  const bool busy = searching();
  auto b = m.textButton(busy ? u.looking : t.movieTv.searchAgain, Icon::Refresh, [&m = m] { return search(m); });
  b.part = PartKind::Dialog;
  b.fontSize = kit::kWellSize;
  b.bare = b.on = true;
  b.disabled = busy;
  const double w = m.textWidth(b.label, b.fontSize, false) + 76;
  add(m, std::move(b), right - w - kit::kSpaceTight, kTop + 6, w, kHead - 12);
}

void SetupPages::Media::list(bool found, const std::vector<Row>& rows, size_t& page) {
  const double end = found ? kRight - kListW - kGap : kRight, x = end - kListW;
  const size_t pages = std::max<size_t>(1, (rows.size() + kRows - 1) / kRows);
  page = std::min(page, pages - 1);
  const size_t start = page * kRows, count = std::min(kRows, rows.size() - start);
  m.addGroup(x, kTop, kListW, kRoom, "");
  if (found) refresh(end);
  double right = found ? m.buttons_.back().x : end - kit::kSpace;
  if (pages > 1) {
    for (int dir : {-1, 1}) {
      auto b = m.textButton("", dir < 0 ? Icon::ChevronLeft : Icon::Chevron, [&page, pages, dir] {
        page = (page + pages + dir) % pages;
        return MenuCommand{};
      });
      b.bare = true;
      add(m, std::move(b), right - (dir < 0 ? 112 : 56), kTop + (kHead - 56) / 2, 56, 56);
    }
    right -= 112;
  }
  const auto title = found ? std::string(u.nearby) : stashPrinted(u.added, int(rows.size()));
  m.addLabel(x + 24, kTop, right - x - 24, kHead, title, kit::kRowSize);
  if (found && rows.empty() && !searching()) {
    const double w = m.textWidth(t.network.none, kit::kRowSize, false) + 4;
    m.addLabel(x + (kListW - w) / 2, kTop + kHead, w, kRoom - 2 * kHead, t.network.none, kit::kRowSize);
  }
  for (size_t i = 0; i < count; ++i)
    item(found ? Look::Nearby : Look::Saved, rows[start + i], x + 12, kTop + kHead + i * kRow,
         kListW - 24, kRow).on = i > 0;
}

void SetupPages::Media::footer() {
  auto previous = back(m, [&m = m] {
    setStep(m, SetupMenu::Step::Controls);
    return MenuCommand{};
  });
  if (saved.empty()) {
    addFooter(m, previous, Icon::Arrow, {});
    addLater(m);
  } else {
    addFooter(m, previous, Icon::Arrow, {{u.finish, "", command(MenuCommand::EndSetup, 1), false, true}});
  }
  if (m.view_.movieTv->saveFailed) {
    auto retry = m.textButton(t.movieTv.retrySave, Icon::Refresh, command(MenuCommand::RetryMovieTvSave));
    retry.part = PartKind::Dialog;
    retry.fontSize = kit::kWellSize;
    const auto w = m.textWidth(retry.label, retry.fontSize, false) + 100;
    const double x = kW / 2 + 30;
    m.addLabel(kLeft + 220, kFooterY, x - kLeft - 240, kFooterH, t.movieTv.saveFailed, kit::kWellSize);
    add(m, std::move(retry), x, kFooterY, w, kFooterH);
  }
}

void SetupPages::Media::layout() {
  servers();
  folders();
  const auto relay = RelayPages::setupStatus(m);
  if (!relay.empty())
    saved.push_back({Icon::Video, t.relay.section, relay, t.movieTv.manage,
                     [&m = m] { return RelayPages::setUp(m); }});
  cards(relay);
  list(true, nearby, s.nearbyPage);
  list(false, saved, s.addedPage);
  if (m.setupTyping()) return;  // the keyboard is in their place
  manual();
  footer();
}

void SetupPages::layoutMedia(Impl& m) {
  Media(m).layout();
  const auto panel = m.settingsPages_.panel;
  if (panel == SettingsPanel::MovieTvLogin || panel == SettingsPanel::ServerEditor) layoutEditor(m);
}

// Share Settings' group, field callbacks and validation. Only its placement
// and keyboard belong to the setup panel: a dialog over the keyboard's place,
// where it stays with the keyboard hidden, roomier than the group.
void SetupPages::layoutEditor(Impl& m) {
  auto& s = *m.setup_;
  s.editorFirst = m.buttons_.size();
  if (m.settingsPages_.panel == SettingsPanel::MovieTvLogin) m.layoutMovieTvLogin();
  else StashPages::layoutServerEditor(m);
  m.pageHead_ = {};
  auto& g = m.groups_.back();
  constexpr double kUnderTitle = 14, kUnder = 8;
  const double w = g.w + 2 * kFormSide, h = kFormAbove + g.h + kUnderTitle + kUnder;
  const double x = std::round((kW - w) / 2), y = std::round((kLeft + kTypingBottom - h) / 2);
  const double dx = x + kFormSide - g.x, dy = y + kFormAbove - g.y, rows = g.y + g.titleH;
  for (size_t i = s.editorFirst; i < m.buttons_.size(); ++i) {
    auto& b = m.buttons_[i];
    b.x += dx;
    b.y += dy + (b.y >= rows ? kUnderTitle : 0);
  }
  g.x = x, g.y = y, g.w = w, g.h = h;
  if (m.setupTyping()) m.layoutKeyboard(kSetup, kW / 2);
}

void SetupPages::drawEditor(Impl& m, cairo_t* cr) {
  const auto first = m.setup_->editorFirst;
  const auto& g = m.groups_.back();
  m.drawGroups(cr, &g);
  m.drawButtons(cr, kSetup, false, 0, first);
  roundedRect(cr, kit::kPanelInset, kit::kPanelInset, kW - 2 * kit::kPanelInset,
              kH - 2 * kit::kPanelInset, kit::kPanelCorner);
  cairo_set_source_rgba(cr, 0.016, 0.024, 0.04, 0.62);
  cairo_fill(cr);
  if (m.dialogOpen()) return;  // a question about it, in its place
  m.drawFinish(cr, Finish::Pop, g.x, g.y, g.w, g.h, kit::kPanelCorner);
  const double* k = m.keyboard_.rect;
  if (m.keyboard_.shown) m.drawFinish(cr, Finish::Pop, k[0], k[1], k[2], k[3], kit::kGroupCorner);
  const auto ink = m.palette().text;
  const double x = g.x + kFormSide, y = g.y + kFormAbove;
  Impl::drawIcon(cr, g.icon, x + 44, y + g.titleH / 2, 40);
  m.drawText(cr, g.title, x + 80, y, g.w - 184, g.titleH, 32, true, false, ink.r, ink.g, ink.b);
  m.drawButtons(cr, kSetup, false, first);
}

void Menu::Impl::drawSetupMediaButton(cairo_t* cr, const Button& b) const {
  const auto look = static_cast<Look>(b.look);
  const auto pal = palette();
  const double cx = b.x + b.w / 2, cy = b.y + b.h / 2;
  auto text = [&](const std::string& label, double x, double y, double w, int size, bool bold, const Rgba& ink,
                  bool center = false) {
    drawText(cr, label, x, y - 20, w, 40, size, bold, center, ink.r, ink.g, ink.b);
  };
  auto mark = [&](double x, double y, double size) {
    if (b.icon == Icon::Xbvr) {
      drawIcon(cr, Icon::Headset, x, y, size, 0.71, 0.66, 1.0);
      return;
    }
    const auto color = b.icon == Icon::Video ? hexColour(0x64d6b5) : pal.textAccent;
    drawIcon(cr, b.icon, x, y, size, color.r, color.g, color.b);
  };
  if (look == Look::Tile) {
    const double w = textWidth(b.label, 28, true);
    mark(cx - (w + 16) / 2, cy, 54);
    text(b.label, cx + (70 - w) / 2, cy, w + 4, 28, true, pal.text);
  } else if (look == Look::Card) {
    mark(cx, cy - 48, 60);
    text(b.label, b.x, cy + 22, b.w, 30, true, pal.text, true);
    text(b.detail, b.x, cy + 62, b.w, 25, false, pal.textDim, true);
  } else {
    const bool found = look == Look::Nearby;
    if (b.on) {
      cairo_rectangle(cr, b.x + 12, b.y, b.w - 24, 1);
      setColor(cr, pal.rule);
      cairo_fill(cr);
    }
    const double action = b.caption.empty() ? 60 : std::max(100.0, textWidth(b.caption, 24, false) + 32);
    const double x = b.x + 84, w = b.w - action - 112;
    mark(b.x + 38, cy, 46);
    text(b.label, x, cy - 19, w, 27, true, pal.text);
    const auto lamp = static_cast<Lamp>(b.lamp);
    if (lamp != Lamp::None) {
      cairo_arc(cr, x + 6, cy + 18, 5.5, 0, 2 * M_PI);
      setColor(cr, lamp == Lamp::Ok ? pal.ok : lamp == Lamp::Busy ? pal.gold : pal.danger);
      cairo_fill(cr);
    }
    const double offset = lamp == Lamp::None ? 0 : 22;
    text(b.detail, x + offset, cy + 18, w - offset, 23, false, pal.textDim);
    const double right = b.x + b.w - 12;
    if (found) {
      roundedRect(cr, right - action, cy - 28, action, 56, kit::kCorner);
      setColor(cr, pal.accentSoft);
      cairo_fill(cr);
    }
    if (b.caption.empty()) drawIcon(cr, Icon::Close, right - 26, cy, 24, pal.textDim.r, pal.textDim.g, pal.textDim.b);
    else text(b.caption, right - action, cy, action, 24, false, pal.textAccent, true);
  }
}
