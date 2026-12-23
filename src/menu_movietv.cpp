#include "menu_movietv.h"

#include "app_dirs.h"
#include "menu_parts.h"
#include "menu_sources.h"
#include "menu_movietv_settings.h"
#include "menu_style.h"

#include <algorithm>
#include <system_error>
#include <thread>

namespace {

using View = MovieTvView;
using DeleteStage = View::Connected::Deletion::Stage;

const View::Server* serverById(const MenuView& view, const std::string& id) {
  for (const auto& s : view.movieTv->servers)
    if (s.id == id) return &s;
  return nullptr;
}

const View::Connected* connection(const View::Server* server) {
  return server ? std::get_if<View::Connected>(&server->connection) : nullptr;
}

bool available(const View::Server* server) {
  return server && !std::holds_alternative<View::SignedOut>(server->connection);
}

const MovieTvHome* homeOf(const View::Server* server) {
  const auto* connected = connection(server);
  return connected ? connected->home.get() : nullptr;
}

}  // namespace

MovieTvMenu::Pictures::Pictures(const View::Server& server, const View::Connected& connected)
    : serverId(server.id), home(connected.home), cleared(server.cleared),
      cache(std::make_unique<ImageCache>(cacheDir() / "movietv", server.id, connected.picture)) {
  cache->start();
}

MovieTvMenu::Pictures::~Pictures() {
  // Cancel now. Joining the workers may have to wait for the server.
  cache->stop();
  try {
    std::thread([p = std::move(cache)]() mutable { p.reset(); }).detach();
  } catch (const std::system_error&) {
  }
}

void MovieTvMenu::Pictures::dropDemand() {
  cache->want({});
  cache->prefetch({});
  ahead.clear();
}

MovieTvMenu& Menu::Impl::MovieTvPages::state(Impl& m) {
  if (!m.movieTv_) m.movieTv_ = std::make_unique<MovieTvMenu>();
  return *m.movieTv_;
}

const View::Server* Menu::Impl::MovieTvPages::server(const Impl& m, const MenuView& view) {
  return m.movieTv_ ? serverById(view, m.movieTv_->serverId) : nullptr;
}

void Menu::Impl::MovieTvPages::sources(Impl& m, std::vector<NavSource>& out) {
  const auto& view = *m.view_.movieTv;
  for (const auto& s : view.servers) {
    if (!available(&s)) continue;
    const auto service = std::find_if(view.services.begin(), view.services.end(),
                                      [&](const auto& entry) { return entry.id == s.service; });
    if (service == view.services.end()) continue;
    std::string title = service->name;
    const auto account = movieTvServerName(view, s);
    if (account != s.displayName()) title = account + " · " + title;
    else if (!s.alias.empty() || std::any_of(view.servers.begin(), view.servers.end(), [&](const auto& other) {
               return other.id != s.id && other.service == s.service && available(&other);
             }))
      title += " · " + account;
    const bool here = m.page_ == Page::MovieTv && m.movieTv_ && m.movieTv_->serverId == s.id;
    NavSource source{s.id, title, Icon::Storage, {}};
    const auto* home = homeOf(&s);
    const auto selected = here ? m.movieTv_->stack.library() : std::string();
    source.pages.push_back({"home", m.text().stash.navHome, Icon::Home, here && selected.empty(),
                            [&m, id = s.id] { show(m, id); }});
    if (home) {
      for (const auto& lib : home->libraries) {
        source.pages.push_back({"library:" + lib.id, lib.title, Icon::Library, here && selected == lib.id,
                                [&m, id = s.id, lib] {
                                  show(m, id);
                                  openLibrary(m, lib);
                                }});
      }
    }
    out.push_back(std::move(source));
  }
}

void Menu::Impl::MovieTvPages::show(Impl& m, const std::string& serverId) {
  m.showPage(Page::MovieTv);
  state(m).serverId = serverId;
  if (const auto* s = server(m, m.view_)) start(m, *s);
}

void Menu::Impl::MovieTvPages::nearby(Impl& m, GroupLayout& group, const View::Nearby& found,
                                      std::function<MenuCommand(View::Nearby::Suggestion)> pick) {
  const auto& list = found.choices;
  if (list.empty()) {
    group.status(Lamp::None, m.text().network.none);
    return;
  }
  constexpr size_t count = 4;
  auto& first = m.settingsPages_.movieTv.form.first;
  if (first >= list.size()) first = 0;
  std::vector<Tile> rows;
  for (size_t i = first; i < std::min(list.size(), first + count); ++i) {
    auto server = list[i];
    auto same = [&](const auto& row) { return row.name == server.name; };
    if (std::count_if(list.begin(), list.end(), same) > 1)
      server.name = std::to_string(std::count_if(list.begin(), list.begin() + i + 1, same)) + " · " + server.name;
    rows.push_back({Icon::None, server.name, server.address, server.name, false,
                    [pick, server] { return pick(server); }});
  }
  group.tiles(1, kit::kTileMin, rows);
  if (list.size() <= count) return;
  auto page = [&m, &first](size_t to) {
    return [&m, &first, to] {
      first = to;
      m.dirty_ = true;
      return MenuCommand{};
    };
  };
  group.buttons({{m.text().back, "", page(first ? first - count : 0), !first},
                 {m.text().movieTv.moreServers, "", page(first + count), first + count >= list.size()}});
}

Menu::Impl::Action Menu::Impl::MovieTvPages::relink(Impl& m, const std::string& serverId,
                                                  const MovieTvAbilities& can) {
  const auto& t = m.text().movieTv;
  const auto& setup = m.view_.movieTv->setup;
  const bool busy = std::holds_alternative<View::Linking>(setup) || std::holds_alternative<View::Code>(setup) ||
                    std::holds_alternative<View::Choose>(setup);
  return {can.addressPassword ? t.signInAgain : t.linkAgain, "", [&m, serverId] {
    MovieTvSettings next;
    const auto* row = next.selectSaved(*m.view_.movieTv, serverId);
    if (!row || !std::holds_alternative<View::NeedsSignIn>(row->connection)) return MenuCommand{};
    next.service = row->service;
    if (m.page_ != Page::Settings) m.showSettings();
    m.settingsPages_.section = SettingsSection::MovieTv;
    m.settingsPages_.movieTv = std::move(next);
    return MenuCommand{MenuCommand::RelinkMovieTv, 0, serverId};
  }, busy, true};
}

void Menu::Impl::MovieTvPages::start(Impl& m, const View::Server& s) {
  const auto* c = connection(&s);
  state(m).stack.start(s.displayName(), c ? c->browse : MovieTvBrowse{});
}

void Menu::Impl::MovieTvPages::changed(Impl& m) {
  m.editing_ = false;
  state(m).letterRun.reset();
  m.list_.fixed.reset();
  m.list_.stickAt = 0;
  m.dropListPress();
  m.openList_.close();
  m.list_.setPosition(state(m).stack.top().position);
  m.dirty_ = true;
  m.browserChanged();
}

void Menu::Impl::MovieTvPages::openLibrary(Impl& m, const MovieTvLibrary& lib) {
  auto& stack = state(m).stack;
  stack.leave(m.list_.offset + m.list_.fraction);
  stack.open(lib);
  changed(m);
}

void Menu::Impl::MovieTvPages::openItem(Impl& m, const MovieTvItem& item) {
  auto& stack = state(m).stack;
  stack.leave(m.list_.offset + m.list_.fraction);
  stack.open(item);
  changed(m);
}

void Menu::Impl::MovieTvPages::openCredits(Impl& m, const std::vector<MovieTvItem>& people) {
  auto& stack = state(m).stack;
  stack.leave(m.list_.offset + m.list_.fraction);
  stack.credits(m.text().movieTv.castAndCrew, people);
  changed(m);
}

void Menu::Impl::MovieTvPages::openList(Impl& m, std::string name, MovieTvQuery query) {
  auto& stack = state(m).stack;
  stack.leave(m.list_.offset + m.list_.fraction);
  stack.open(std::move(name), std::move(query));
  changed(m);
}

MenuCommand Menu::Impl::MovieTvPages::play(Impl& m, const std::string& item, const std::string& version,
                                           bool fromStart, const MovieTvShow* listing) {
  // The asynchronous Open closes the panel without going through openVideo().
  m.played_.from = m.page_;
  MenuCommand c{MenuCommand::PlayMovieTv};
  const auto& path = state(m).stack.path();
  const auto& entry = path.back();
  MovieTvPlay request{state(m).serverId, item, version, fromStart};
  if (entry.selected == item) request.playlist = entry.playlist;
  // File details opened from an episode row sit directly above its show.
  if (path.size() > 1 && entry.selected == item && std::holds_alternative<MovieTvFilm>(entry.screen))
    listing = std::get_if<MovieTvShow>(&path[path.size() - 2].screen);
  if (listing && !request.playlist)
    request.episodes = MovieTvEpisodeList{listing->seasons().query().id, listing->episodes().query().id};
  c.movie = std::make_shared<MovieTvPlay>(std::move(request));
  return c;
}

const MovieTvAbilities& Menu::Impl::MovieTvPages::abilities(const Impl& m) {
  static const MovieTvAbilities none;
  if (const auto* current = server(m, m.view_))
    for (const auto& service : m.view_.movieTv->services)
      if (service.id == current->service) return service.abilities;
  return none;
}

bool Menu::Impl::MovieTvPages::downloadable(const Impl& m, const MovieTvPlay& play, const MovieTvTitle& title,
                                           const MovieTvVersion& version) {
  if (!version.canPlayOffline || version.id != play.version || version.parts.size() != 1 ||
      title.playItems.size() > MovieTvProgress::kMaxSiblings + 1 || title.item.id.empty()) return false;
  const auto& part = version.parts.front();
  if (part.id.empty() || part.name.empty() || !part.bytes || part.downloadRef.empty() ||
      std::count_if(title.versions.begin(), title.versions.end(),
                    [&](const auto& v) { return v.id == version.id; }) != 1) return false;
  const auto* item = title.playItem(version);
  if (!item || !item->playbackAllowed || item->id != play.item || item->section.empty()) return false;
  const auto* source = serverById(m.view_, play.server);
  const auto* active = connection(source);
  if (!active || active->route == MovieTvRoute::Relay) return false;
  const auto& services = m.view_.movieTv->services;
  if (std::none_of(services.begin(), services.end(), [&](const auto& service) {
        return service.id == source->service && service.abilities.downloads;
      })) return false;
  const auto& grants = active->downloadSections;
  return std::find(grants.begin(), grants.end(), item->section) != grants.end();
}

MenuCommand Menu::Impl::MovieTvPages::closeReview(Impl& m, const MovieTvReview& confirmed) {
  auto& st = state(m);
  auto* film = std::get_if<MovieTvFilm>(&st.stack.top().screen);
  if (!film || !film->reviewing()) return {};
  MenuCommand command;
  if (confirmed) {
    const auto* current = std::get_if<MovieTvReview>(&film->deletion);
    if (!current || *current != confirmed || st.serverId != confirmed->target.server) return {};
    if (!film->matches(*confirmed)) {
      film->deletion = MovieTvError{MovieTvError::Reason::DeleteChanged};
      changed(m);
      return {};
    }
    command.type = MenuCommand::DeleteMovieTv;
    command.movieDelete = confirmed;
  }
  st.stack.leave(film->returnPosition);
  changed(m);
  return command;
}

// A film has a line of its own. A show shares the line with its facts,
// which stop just before the label's left edge.
double Menu::Impl::MovieTvPages::titleRating(Impl& m, const MovieTvItem& item, double x, double y,
                                            bool alignRight) {
  const char* label = m.text().movieTv.yourRating;
  const double lead = m.textWidth(label, kHintSize, false) + kit::kSpace;
  if (alignRight) x -= lead + kRatingW;
  m.addLabel(x, y, lead, kit::kGroupTitle, label, kHintSize, true);
  auto stars = m.ratingButton(item.id, item.userRating, kBrowser, x + lead, y, kRatingW / 5, kit::kGroupTitle);
  stars.ratingCommand = rate;
  m.buttons_.push_back(std::move(stars));
  return x;
}

Menu::Impl::Button& Menu::Impl::MovieTvPages::watchedButton(Impl& m, const MovieTvItem& item, bool all) {
  const auto& t = m.text().movieTv;
  auto& b = m.buttons_.emplace_back();
  b.panel = kBrowser;
  b.part = PartKind::Dialog;
  b.label = item.watched ? (all ? t.allWatched : t.watched) : (all ? t.markAllWatched : t.markWatched);
  b.tooltip = item.watched ? (all ? t.markAllUnwatched : t.markUnwatched) : b.label;
  b.latched = item.watched;
  if (item.watched) b.icon = Icon::Check;
  b.fontSize = kit::kRowSize;
  b.h = kit::kDialogButtonH;
  b.w = m.textWidth(b.label, b.fontSize, false) + 2 * kButtonPadX + (item.watched ? kit::kGroupTitle : 0);
  b.action = [&m, id = item.id, watched = !item.watched] { return mark(m, id, watched); };
  return b;
}

Menu::Impl::Button& Menu::Impl::MovieTvPages::favoriteButton(Impl& m, const MovieTvItem& item) {
  const auto& t = m.text().movieTv;
  auto& b = m.buttons_.emplace_back();
  b.panel = kBrowser;
  b.part = PartKind::Dialog;
  b.label = t.favorite;
  b.tooltip = item.favorite ? t.removeFavorite : t.addFavorite;
  b.latched = item.favorite;
  if (item.favorite) b.icon = Icon::Check;
  b.fontSize = kit::kRowSize;
  b.h = kit::kDialogButtonH;
  b.w = m.textWidth(b.label, b.fontSize, false) + 2 * kButtonPadX + kit::kGroupTitle;
  b.action = [server = state(m).serverId, id = item.id, add = !item.favorite] {
    MenuCommand c{MenuCommand::FavoriteMovieTv, add ? 1.0 : 0.0};
    c.movie = std::make_shared<MovieTvPlay>(MovieTvPlay{server, id});
    return c;
  };
  return b;
}

MenuCommand Menu::Impl::MovieTvPages::rate(Impl& m, const std::string& item, float stars) {
  MenuCommand c{MenuCommand::RateMovieTv, stars};
  c.movie = std::make_shared<MovieTvPlay>(MovieTvPlay{state(m).serverId, item});
  return c;
}

MenuCommand Menu::Impl::MovieTvPages::mark(Impl& m, const std::string& item, bool watched) {
  MenuCommand c{MenuCommand::MarkMovieTv, watched ? 1.0 : 0.0};
  c.movie = std::make_shared<MovieTvPlay>(MovieTvPlay{state(m).serverId, item});
  return c;
}

bool Menu::Impl::MovieTvPages::showAgain(Impl& m) {
  if (!available(server(m, m.view_))) return false;
  m.showPage(Page::MovieTv);
  m.list_.setPosition(state(m).stack.top().position);
  return true;
}

void Menu::Impl::MovieTvPages::leave(Impl& m) {
  m.editing_ = false;
  m.list_.fixed.reset();
  m.list_.stickAt = 0;
  auto& st = state(m);
  st.letterRun.reset();
  st.stack.leave(m.list_.offset + m.list_.fraction);
  st.visible.clear();
  if (st.pictures) st.pictures->dropDemand();
}

void Menu::Impl::MovieTvPages::update(Impl& m, const MenuView& view) {
  if (view.movieTv->revision == m.view_.movieTv->revision) return;
  const auto* current = server(m, view);
  if (!available(current)) return m.showPage(Page::Files);
}

void Menu::Impl::MovieTvPages::syncPictures(MovieTvMenu& st, const View::Server* server,
                                           const View::Server* before) {
  if (!st.pictures) return;
  if (server && server->id != st.pictures->serverId) return st.pictures.reset();
  if (!server || server->cleared != st.pictures->cleared) {
    if (server) st.pictures->cleared = server->cleared;
    st.pictures->cache->clear();
    st.pictures->ahead.clear();
  }
  // A refresh can replace the home without changing the picture worker.
  const auto* active = connection(server);
  const auto* previous = connection(before);
  if (active && previous && ((active->deletion && active->deletion != previous->deletion) ||
                             (active->update && active->update != previous->update)))
    st.pictures->home = active->home;
  if (!active || !active->home || active->home != st.pictures->home) st.pictures.reset();
}

// Settings can clear pictures or replace the connection while the page is away.
void Menu::Impl::MovieTvPages::advance(Impl& m, const MenuView& view) {
  if (view.movieAbout && (view.movieAbout != m.view_.movieAbout || view.movieTv->revision != m.view_.movieTv->revision))
    advanceInfo(m, view);
  if (m.page_ == Page::Settings && m.settingsPages_.section == SettingsSection::MovieTv &&
      (view.movieTv->relink || !m.settingsPages_.movieTv.form.relink.empty()))
    Login::syncRelink(m, *view.movieTv);
  if (view.movieTv->revision != m.view_.movieTv->revision) {
    if (m.movieTv_) {
      const auto* current = server(m, view);
      const auto* before = server(m, m.view_);
      const auto* active = connection(current);
      const auto* previous = connection(before);
      if (active && previous && active->deletion && active->deletion != previous->deletion) {
        auto& st = *m.movieTv_;
        const auto& job = *active->deletion;
        const bool invalidate = job.stage != DeleteStage::Pending &&
                                (!previous->deletion || previous->deletion->stage != DeleteStage::Reloading);
        if (invalidate) st.stack.invalidate(job.target);
        if (m.page_ == Page::MovieTv) {
          if (invalidate) changed(m);
          else {
            m.browserChanged();
            m.dirty_ = true;
          }
        }
      } else if (active && previous && active->update && active->update != previous->update) {
        auto& st = *m.movieTv_;
        st.stack.refresh(*active->update);
        if (m.page_ == Page::MovieTv) {
          m.browserChanged();
          m.dirty_ = true;
        }
      } else if (homeOf(current) != homeOf(before)) {
        if (current) start(m, *current);
        else m.movieTv_->stack.start({}, {});
        if (m.page_ == Page::MovieTv) changed(m);
      }
    }
    for (const auto& before : m.view_.movieTv->servers) {
      const auto* after = serverById(view, before.id);
      if (m.movieTv_ && m.movieTv_->pictures && before.id == m.movieTv_->pictures->serverId)
        syncPictures(*m.movieTv_, after, &before);
      else if (!after || after->cleared != before.cleared)
        ImageCache::clearInactive(cacheDir() / "movietv", before.id);
    }
  }
  if (m.page_ == Page::MovieTv && m.movieTv_ && m.movieTv_->stack.update()) {
    m.browserChanged();
    m.dirty_ = true;
  }
  if (m.page_ == Page::MovieTv && m.movieTv_) scrollLetter(m);
  if (!m.movieTv_ || !m.movieTv_->pictures) return;
  if (!m.movieTv_->pictures->cache->update()) return;
  if (m.page_ == Page::MovieTv || (m.page_ == Page::Info && view.movieAbout)) m.thumbnailsPending_ = true;
  if (!m.panelShown(kBrowser)) m.published_.forget();
}

void Menu::Impl::MovieTvPages::layout(Impl& m) {
  auto& st = state(m);
  const auto* s = server(m, m.view_);
  m.contentEdges();
  m.list_.top = kBrowserToolsY;
  m.list_.bottom = kListBottom;
  m.listShowsFolder_ = m.listColumns_ = false;
  m.list_.count = 0;
  m.list_.rows = 1;
  st.visible.clear();
  st.progress.clear();
  if (!s) return;
  syncPictures(st, s);

  std::string service;
  for (const auto& entry : m.view_.movieTv->services)
    if (entry.id == s->service) service = entry.name;
  auto& screen = st.stack.top().screen;
  const auto* connected = connection(s);
  if (std::holds_alternative<MovieTvStack::Home>(screen)) {
    double right = kContentRight;
    const auto& can = abilities(m);
    if (std::holds_alternative<View::NeedsSignIn>(s->connection) && (can.addressPassword || !can.linkSite.empty())) {
      auto action = relink(m, s->id, can);
      m.headerButton(right, action.label, std::move(action.action), action.primary).disabled = action.disabled;
    }
    if (connected && connected->home) {
      if (connected->deletion && connected->deletion->stage == DeleteStage::ReloadFailed)
        m.headerButton(right, m.text().network.tryAgain, [id = s->id] {
          return MenuCommand{MenuCommand::RetryMovieTv, 0, id};
        }, true);
      if (connected->browse.search) searchButton(m, right, kBrowserRowY);
      if (abilities(m).playlists)
        m.headerButton(right, m.text().movieTv.playlists, [&m] {
          openList(m, m.text().movieTv.playlists, {MovieTvQuery::Source::Playlists});
          return MenuCommand{};
        }, false);
    }
    const bool unnamed = s->displayName().empty();
    m.contentTitle(unnamed ? service : movieTvServerName(*m.view_.movieTv, *s), "", right,
                   m.view_.movieTv->opening(s->id) ? m.text().movieTv.loading : unnamed ? "" : service);
  } else
    path(m);
  if (!connected || !connected->home) return;
  std::vector<ImageCache::Request> ahead;
  if (auto* grid = std::get_if<MovieTvStack::Grid>(&screen))
    layoutLibrary(m, *grid, ahead);
  else if (auto* search = std::get_if<MovieTvStack::Search>(&screen))
    layoutSearch(m, *search, ahead);
  else if (auto* film = std::get_if<MovieTvFilm>(&screen))
    layoutTitle(m, *film);
  else if (auto* show = std::get_if<MovieTvShow>(&screen))
    layoutShow(m, *show);
  else if (auto* detail = std::get_if<MovieTvStack::Detail>(&screen)) {
    if (std::holds_alternative<MovieTvError>(detail->load)) layoutRetry(m);
  } else
    layoutHome(m, *connected->home, ahead);
  wantPictures(st, *s, std::move(ahead));
}

void Menu::Impl::MovieTvPages::wantPictures(MovieTvMenu& st, const View::Server& s,
                                           std::vector<ImageCache::Request> ahead) {
  const auto* connected = connection(&s);
  if (!st.pictures && connected && connected->picture && (!st.visible.empty() || !ahead.empty()))
    st.pictures = std::make_unique<MovieTvMenu::Pictures>(s, *connected);
  if (!st.pictures) return;
  auto& pictures = *st.pictures;
  pictures.cache->want(st.visible);
  // Unlike want(), prefetch() rebuilds its jobs even for the same window.
  const auto same = [](const auto& a, const auto& b) {
    return a.kind == b.kind && a.url == b.url && a.width == b.width;
  };
  if (!std::equal(ahead.begin(), ahead.end(), pictures.ahead.begin(), pictures.ahead.end(), same)) {
    pictures.cache->prefetch(ahead);
    pictures.ahead = std::move(ahead);
  }
}

void Menu::Impl::MovieTvPages::drawHeading(Impl& m, cairo_t* cr) {
  const auto& screen = state(m).stack.top().screen;
  const auto& t = m.text().movieTv;
  if (auto* search = std::get_if<MovieTvStack::Search>(&screen)) return drawSearch(m, cr, *search);
  if (auto* film = std::get_if<MovieTvFilm>(&screen)) return drawTitle(m, cr, *film);
  if (auto* show = std::get_if<MovieTvShow>(&screen)) return drawShow(m, cr, *show);
  if (auto* detail = std::get_if<MovieTvStack::Detail>(&screen)) {
    if (auto* error = std::get_if<MovieTvError>(&detail->load))
      return m.drawEmptyPage(cr, Icon::Warning, movieTvErrorText(*error));
    return m.drawEmptyPage(cr, Icon::Refresh, t.loading);
  }
  if (auto* grid = std::get_if<MovieTvStack::Grid>(&screen)) {
    if (grid->list.total()) {
      drawCards(m, cr);
      if (m.list_.fixed) drawLetter(m, cr, grid->list);
      return;
    }
    if (auto* error = grid->list.error()) return m.drawEmptyPage(cr, Icon::Warning, movieTvErrorText(*error));
    const bool library = grid->list.query().source == MovieTvQuery::Source::Library;
    const auto empty = !grid->list.query().filters.empty() ? t.noMatches : library ? t.emptyLibrary : t.noResults;
    return m.drawEmptyPage(cr, Icon::Film, grid->list.known() ? empty : t.loading);
  }
  const auto& head = m.pageHead_;
  if (head.aboutX + m.textWidth(head.status, kit::kWellSize, false) <= head.statusRight) {
    m.drawPageHead(cr);
  } else {
    // A server's name, unlike the built-in page titles, has no length limit.
    const auto ink = m.palette().text;
    m.drawTextEnd(cr, head.title, head.titleX, kBrowserRowY, head.statusRight - head.titleX,
                  kBrowserRowH, kit::kTitleSize, true, ink.r, ink.g, ink.b);
  }
  if (m.list_.count) return drawCards(m, cr);
  const auto* s = server(m, m.view_);
  if (!s) return m.drawEmptyPage(cr, Icon::Warning, t.away);
  if (std::holds_alternative<View::Away>(s->connection) || std::holds_alternative<View::TooOld>(s->connection) ||
      std::holds_alternative<View::NeedsSignIn>(s->connection))
    return m.drawEmptyPage(cr, Icon::Warning, movieTvConnectionText(s->connection));
  if (!available(s)) return m.drawEmptyPage(cr, Icon::Warning, t.signIn);
  if (!homeOf(s)) return m.drawEmptyPage(cr, Icon::Refresh, t.connecting);
  m.drawEmptyPage(cr, Icon::Film, t.emptyHome);
}
