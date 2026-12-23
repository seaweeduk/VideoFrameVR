#include "movietv_servers.h"

#include "menu_command.h"
#include "menu_view.h"
#include "movietv_access.h"
#include "movietv_discovery.h"
#include "movietv_job.h"
#include "movietv_store.h"
#include "server_http.h"
#include "stream_stops.h"

#include <algorithm>
#include <chrono>
#include <list>
#include <map>
#include <mutex>
#include <optional>

namespace {

using View = MovieTvView;
using Reason = MovieTvError::Reason;
using Candidates = MovieTvClient::Candidates;
using Ready = MovieTvClient::Ready;
using Probe = MovieTvJob<MovieTvResult<Ready>>;
using Clock = std::chrono::steady_clock;
using Mode = MovieTvMode;
using Route = MovieTvRoute;
using DeleteStage = View::Connected::Deletion::Stage;
using Login = MovieTvLogin;
using Found = MovieTvClient::Found;

std::string nearbyAddress(const std::string& base) {
  auto origin = server_http::baseOrigin(base);
  if (origin.host.empty()) return {};
  if (origin.host.find(':') != std::string::npos) origin.host = "[" + origin.host + "]";
  return origin.host + ":" + origin.port;
}

bool supports(const MovieTvAbilities& abilities, Mode mode, bool typed) {
  if (mode == Mode::Local) return true;
  if (mode == Mode::Direct) return abilities.connectionModes;
  return !typed && movieTvPermits(abilities, mode, Route::Relay);
}

Mode minimumMode(const MovieTvServer& server) {
  const auto& abilities = movieTvClient(server.service)->service().abilities;
  if (!abilities.connectionModes) return Mode::Local;
  for (Mode mode : {Mode::Local, Mode::Direct})
    for (const auto& at : server.addresses)
      if (movieTvPermits(abilities, mode, at.route)) return mode;
  return Mode::Relay;
}

bool offered(const MovieTvServer& server, const MovieTvOrigin& origin) {
  if (origin.base.empty()) return false;
  if (!server.typed.empty())
    return origin.base == server.typed && origin.route != Route::Relay && origin.resolveIp.empty();
  for (const auto& at : server.addresses)
    if (at.base == origin.base && at.route == origin.route &&
        (origin.resolveIp.empty() || (at.route != Route::Relay && origin.resolveIp == at.advertisedIp)))
      return true;
  return false;
}

// Check the result against the original request, not a mode or account
// returned by the worker. Only an initial sign-in may fill in missing IDs.
MovieTvResult<Ready> verifyConnection(const MovieTvServer& request, MovieTvBrowse::Cancel cancel) {
  const auto& client = *movieTvClient(request.service);
  const auto& abilities = client.service().abilities;
  if (cancel) return MovieTvError{Reason::Unreachable};
  if (abilities.connectionModes && !supports(abilities, request.mode, !request.typed.empty()))
    return MovieTvError{Reason::ModeBlocked};
  auto reply = client.connect(request, cancel);
  if (cancel) return MovieTvError{Reason::Unreachable};
  const auto* ready = std::get_if<Ready>(&reply);
  if (!ready) return reply;
  const auto& s = ready->server;
  if ((abilities.connectionModes && s.mode != request.mode) ||
      !movieTvPermits(abilities, request.mode, ready->origin.route))
    return MovieTvError{Reason::ModeBlocked};
  if (s.service != request.service || s.machineId.empty() || s.credentials.userId.empty() ||
      s.credentials.token.empty() || !offered(request, ready->origin))
    return MovieTvError{Reason::InvalidReply};
  if ((!request.machineId.empty() && s.machineId != request.machineId) ||
      (!request.credentials.userId.empty() && s.credentials.userId != request.credentials.userId))
    return MovieTvError{Reason::WrongServer};
  return reply;
}

// Only saved servers retry, and only after an unreachable response.
// Dropping the entry cancels either the timer or the in-flight request.
struct Reconnect {
  struct StableAfter { Clock::time_point at; };
  std::variant<Clock::time_point, Probe, StableAfter> state;
  std::chrono::seconds delay{2};

  void start(const MovieTvServer& server) {
    state.emplace<Probe>([server](const auto& cancel) { return verifyConnection(server, cancel); });
  }

  void wait() {
    state = Clock::now() + delay;
    delay = std::min(delay * 2, std::chrono::seconds(60));
  }
};

// A link code can arrive before signIn() finishes. A new sign-in gets a
// new mailbox, so even a late code can only appear on its own screen.
struct LinkCode {
  std::mutex mutex;
  std::optional<std::string> code;
};

struct Nearby {
  std::string service;
  std::map<std::string, Found> choices;
};

// A suggestion can identify an account offer. Only the offer supplies
// addresses, grants and connection policy.
struct LinkHint {
  std::string service, machineId;

  bool matches(const MovieTvServer& s) const {
    return s.service == service && s.machineId == machineId;
  }

  std::optional<size_t> match(const Candidates& servers) const {
    std::optional<size_t> found;
    for (size_t i = 0; i < servers.size(); ++i) {
      const auto& s = servers[i];
      if (!matches(s)) continue;
      if (found || !s.typed.empty() || s.addresses.empty() || s.credentials.token.empty()) return {};
      found = i;
    }
    return found;
  }
};

struct SigningIn {
  const Mode mode;
  std::optional<LinkHint> hint;
  std::shared_ptr<LinkCode> code = std::make_shared<LinkCode>();
  MovieTvJob<MovieTvResult<Candidates>> job;

  SigningIn(const MovieTvClient& client, Login login, std::string device, Mode choice)
      : mode(choice),
        job([&client, login = std::move(login), device = std::move(device), box = code](const auto& cancel) {
          return client.signIn(login, device, [box](std::string value) {
            std::lock_guard<std::mutex> lock(box->mutex);
            box->code = std::move(value);
          }, cancel);
        }) {}
};

// Offers stay approved while a chosen one is checked, so an unreachable
// attempt can return to them without another code.
struct Verifying {
  Candidates offers;
  std::string choice;
  Probe job;

  Verifying(MovieTvServer server, Candidates approved)
      : offers(std::move(approved)), choice(server.id), job([server = std::move(server)](const auto& cancel) {
          return verifyConnection(server, cancel);
        }) {}
};

bool sameAccount(const MovieTvServer& a, const MovieTvServer& b) {
  return a.service == b.service && a.machineId == b.machineId &&
         a.credentials.userId == b.credentials.userId;
}

// A code approves an account, not necessarily the saved server. Keep only
// its fresh offer. An owner ID is checked by the client on connection.
std::optional<MovieTvError> restrictOffers(Candidates& offers, const MovieTvServer& saved) {
  offers.erase(std::remove_if(offers.begin(), offers.end(), [&](const auto& s) {
    return s.service != saved.service || s.machineId != saved.machineId;
  }), offers.end());
  if (offers.size() != 1) return MovieTvError{Reason::WrongAccount};
  auto& server = offers.front();
  if (server.shared != saved.shared) return MovieTvError{Reason::WrongAccount};
  if ((server.shared || !server.credentials.userId.empty()) && !sameAccount(server, saved))
    return MovieTvError{Reason::WrongAccount};
  server.credentials.userId = saved.credentials.userId;
  if (!saved.typed.empty()) {
    // A typed connection promised to use only that address. Never send a
    // new grant to an address the current approval didn't offer.
    const auto& can = movieTvClient(server.service)->service().abilities;
    auto permitted = [&](const auto& at) {
      return at.base == saved.typed && at.route != Route::Relay && movieTvPermits(can, saved.mode, at.route);
    };
    if (std::none_of(server.addresses.begin(), server.addresses.end(), permitted))
      return MovieTvError{Reason::ModeBlocked};
    server.typed = saved.typed;
    server.addresses.clear();
  }
  return {};
}

View::Connection failed(MovieTvError error) {
  if (error.reason == Reason::TooOld) return View::TooOld{std::move(error.detail)};
  return View::Away{std::move(error)};
}

std::shared_ptr<const StreamPresets> presetsFor(const MovieTvServer& server) {
  return std::make_shared<const StreamPresets>(movieTvClient(server.service)->presets(server));
}

View::Server row(const MovieTvServer& s) {
  return {s.id, s.service, s.name, View::SignedOut{}, 0,
          std::make_shared<const StreamPreferences>(s.preferences), s.mode, !s.typed.empty(), s.shared, {}, s.alias};
}

// Even the same file can have a different Next or Previous.
bool samePlay(const MovieTvPlay& a, const MovieTvPlay& b) {
  if (a.server != b.server || a.item != b.item || a.version != b.version || a.fromStart != b.fromStart ||
      a.offlineOnly != b.offlineOnly || bool(a.playlist) != bool(b.playlist) || bool(a.episodes) != bool(b.episodes))
    return false;
  if (a.playlist && (a.playlist->playlist != b.playlist->playlist || a.playlist->entry != b.playlist->entry ||
                     a.playlist->position != b.playlist->position)) return false;
  return !a.episodes || (a.episodes->show == b.episodes->show && a.episodes->season == b.episodes->season);
}

struct Opening {
  std::shared_ptr<MovieTvAccess> access;
  MovieTvJob<MovieTvResult<OpenRequest>> job;

  Opening(std::shared_ptr<MovieTvAccess> source, std::shared_ptr<MovieTvAccount> account, const MovieTvPlay& play)
      : access(source), job([source, account, play](const auto& cancel) {
          return source ? source->resolve(play, cancel) : MovieTvAccess::local(account, play, cancel);
        }) {}
};

struct Admission {
  struct Queued {};
  using Fetch = MovieTvJob<MovieTvResult<MovieTvTitle>>;
  MovieTvPlay play;
  std::string root;
  std::variant<Queued, Fetch> state;
  Admission(const MovieTvPlay& request, const std::string& drive) : play(request), root(drive) {}
};

}  // namespace

struct MovieTvServers::Impl {
  const Decodes decodes;
  Offline& offline;
  const Library::KeyedTracks tracks;
  StreamStops stops;
  MovieTvStore store = MovieTvStore::load();
  View view;
  std::optional<std::future<bool>> saving;
  std::variant<View::Idle, MovieTvDiscovery, Nearby, SigningIn, Candidates, Verifying> setup;
  std::map<std::string, Reconnect> probing;
  std::map<std::string, std::shared_ptr<MovieTvAccess>> connected;
  std::map<std::string, std::shared_ptr<MovieTvAccount>> accounts;
  std::list<Admission> admissions;
  std::optional<Opening> opening;
  std::optional<MovieTvError> error;

  Impl(const Decodes& limits, Offline& downloads, Library::KeyedTracks choices)
      : decodes(limits), offline(downloads), tracks(std::move(choices)) {
    for (const auto* client : movieTvClients()) view.services.push_back(client->service());
    ++view.revision;
    for (auto& server : store.servers) {
      if (!movieTvClient(server.service)) continue;
      view.servers.emplace_back(row(server)).presets = presetsFor(server);
      probe(server);
    }
  }

  std::shared_ptr<MovieTvAccount> account(const std::string& id) {
    auto& owner = accounts[id];
    if (!owner) owner = std::make_shared<MovieTvAccount>(offline.movies(), tracks);
    return owner;
  }

  bool deleting(const MovieTvPlay& play) {
    if (!connected.count(play.server)) return false;
    const auto& job = std::get<View::Connected>(shown(play.server).connection).deletion;
    return job && job->stage == DeleteStage::Pending &&
           (job->target.item == play.item || job->target.row == play.item);
  }

  void erase(const MenuCommand& c) {
    if (!commandInRange(c)) return;
    const auto& target = c.movieDelete->target;
    auto it = connected.find(target.server);
    if (it == connected.end()) {
      error = MovieTvError{Reason::DeleteChanged};
      return;
    }
    const auto same = [&](const MovieTvPlay& p) {
      return p.server == target.server && (p.item == target.item || p.item == target.row);
    };
    bool busy = opening && same(view.open->play);
    for (const auto& job : admissions)
      if (same(job.play)) busy = true;
    for (const auto& copy : offline.downloads())
      if (copy.movie && !copy.done() && same(copy.movie->play())) busy = true;
    auto& active = std::get<View::Connected>(shown(target.server).connection);
    if (it->second->submit(c.movieDelete, active, busy)) ++view.revision;
    else error = MovieTvError{Reason::DeleteDenied};
  }

  void download(const MenuCommand& c) {
    if (!c.movie || !commandInRange(c) || !offline.drive(c.path) || offline.findMovie(*c.movie)) return;
    const auto& play = *c.movie;
    if (deleting(play)) return;
    auto it = connected.find(play.server);
    if (it == connected.end() || !it->second->available() ||
        std::get<View::Connected>(shown(play.server).connection).downloadSections.empty()) return;
    for (const auto& pending : admissions)
      if (pending.play.server == play.server && pending.play.item == play.item &&
          pending.play.version == play.version) return;
    admissions.emplace_back(play, c.path);
  }

  void admit() {
    if (admissions.empty()) return;
    auto& next = admissions.front();
    auto* fetch = std::get_if<Admission::Fetch>(&next.state);
    if (!fetch) {
      auto access = connected.at(next.play.server);
      if (shown(next.play.server).shared) {
        // A shared viewer's entitlement or section permission may have
        // changed since the title opened. Check before queuing, then
        // check again on the actual transfer worker, even for local reuse.
        auto check = [access, play = next.play](const auto& cancel) -> MovieTvResult<MovieTvTitle> {
          auto result = access->original(play, cancel);
          if (auto* failure = std::get_if<MovieTvError>(&result)) return *failure;
          return std::move(std::get<MovieTvOriginal>(result).title);
        };
        next.state.emplace<Admission::Fetch>(std::move(check));
        return;
      }
      auto browse = access->view().browse;
      next.state.emplace<Admission::Fetch>([title = std::move(browse.title), item = next.play.item](const auto& cancel) {
        return title(item, cancel);
      });
      return;
    }
    MovieTvResult<MovieTvTitle> reply;
    if (!fetch->take(reply)) return;
    if (auto* failure = std::get_if<MovieTvError>(&reply)) {
      error = *failure;
    } else if (offline.drive(next.root)) {
      const auto& title = std::get<MovieTvTitle>(reply);
      if (title.item.id == next.play.item) offline.addMovie(next.play, title, next.root);
    }
    admissions.pop_front();
  }

  View::Server& shown(const std::string& id) {
    return *std::find_if(view.servers.begin(), view.servers.end(), [&](const auto& s) { return s.id == id; });
  }

  MovieTvServer& saved(const std::string& id) {
    auto& list = store.servers;
    return *std::find_if(list.begin(), list.end(), [&](const auto& s) { return s.id == id; });
  }

  void save() {
    saving.emplace(store.save());
    view.saveFailed = false;
    ++view.revision;
  }

  void finishOpen(const MovieTvError* failure = nullptr) {
    if (!view.open) return;
    opening.reset();
    if (failure) view.open->error = *failure;
    else view.open.reset();
    ++view.revision;
  }

  void startOpen(const MovieTvPlay& play) {
    if (deleting(play)) return;
    if (opening && samePlay(view.open->play, play)) return;
    finishOpen();
    auto it = connected.find(play.server);
    if (play.offlineOnly && !offline.findMovie(play)) {
      error = MovieTvError{Reason::NoVersions};
      return;
    }
    if (!play.offlineOnly && it == connected.end()) {
      error = MovieTvError{Reason::Unreachable};
      return;
    }
    opening.emplace(play.offlineOnly ? nullptr : it->second, account(play.server), play);
    view.open = View::Open{play};
    ++view.revision;
  }

  void revoke(MovieTvServer& server) {
    server.credentials.token.clear();
    server.credentials.grantBinding.clear();
    server.credentials.plexAccount.reset();
    save();
  }

  void retireViewer(MovieTvServer& server) {
    if (!server.credentials.plexAccount) return;
    server.credentials.plexAccount.reset();
    save();
  }

  void endStreams(const std::string& id) {
    if (auto it = accounts.find(id); it != accounts.end()) ++it->second->streamGeneration;
  }

  void disconnect(MovieTvServer& server, bool recovering = false) {
    const auto& id = server.id;
    admissions.remove_if([&](const auto& job) { return job.play.server == id; });
    if (auto it = connected.find(id); it != connected.end()) {
      const auto& job = std::get<View::Connected>(shown(id).connection).deletion;
      if (job && job->stage == DeleteStage::Pending) error = MovieTvError{Reason::DeleteUnknown};
      // A refusal may arrive between update() and the next command. Retry
      // and mode changes must not submit that grant again.
      it->second->disconnect();
      if (it->second->refused) revoke(server);
      else if (it->second->viewerRefused()) retireViewer(server);
      if (view.open && view.open->play.server == id && !view.open->play.offlineOnly) {
        if (opening && it->second->refused) error = MovieTvError{Reason::Refused};
        finishOpen();
      }
      connected.erase(it);
    }
    const bool needsLogin = server.credentials.token.empty();
    if (!recovering || needsLogin) {
      probing.erase(id);
      endStreams(id);
    }
    offline.setMovieTv(id, Offline::Waiting{needsLogin ? Offline::Wait::SignIn : Offline::Wait::Server});
    if (server.enabled && needsLogin) shown(id).connection = View::NeedsSignIn{};
    else shown(id).connection = View::SignedOut{};
    ++view.revision;
  }

  void probe(MovieTvServer& server) {
    disconnect(server);
    if (!server.enabled || server.credentials.token.empty()) return;
    shown(server.id).connection = View::Probing{};
    probing[server.id].start(server);
  }

  void lost(MovieTvServer& server, MovieTvError failure) {
    const bool retry = failure.reason == Reason::Unreachable;
    disconnect(server, retry);
    if (server.credentials.token.empty()) return;  // concurrent refusal
    shown(server.id).connection = failed(std::move(failure));
    if (retry) probing[server.id].wait();
  }

  void connect(Ready ready) {
    const auto id = ready.server.id;
    auto& server = shown(id);
    server.name = ready.server.name;
    server.mode = ready.server.mode;
    server.typed = !ready.server.typed.empty();
    server.shared = ready.server.shared;
    server.presets = presetsFor(ready.server);
    const bool direct = ready.origin.route != Route::Relay;
    auto& access = connected[id];
    access = std::make_shared<MovieTvAccess>(std::move(ready), decodes, stops.cleanup(), account(id));
    access->reconnect();
    if (direct) offline.setMovieTv(id, access);
    else offline.setMovieTv(id, Offline::Waiting{Offline::Wait::Server});
    server.connection = access->view();
    ++view.revision;
  }

  void finish(View::Setup result) {
    setup.emplace<View::Idle>();
    view.relink.reset();
    view.setup = std::move(result);
    ++view.revision;
  }

  void discover(const Login& login) {
    const auto* client = movieTvClient(login.service);
    if (!client || !client->service().abilities.discovery)
      return finish(MovieTvError{Reason::InvalidAddress});
    setup.emplace<MovieTvDiscovery>(*client);
    view.relink.reset();
    view.setup = View::Linking{};
    ++view.revision;
  }

  void linkNearby(const std::string& service, const std::string& id) {
    const auto* list = std::get_if<Nearby>(&setup);
    if (!list || list->service != service) return;
    const auto found = list->choices.find(id);
    if (found == list->choices.end() || found->second.machineId.empty()) return;
    const auto* client = movieTvClient(service);
    if (!client || client->service().abilities.linkSite.empty()) return;
    LinkHint hint{service, found->second.machineId};
    setup.emplace<SigningIn>(*client, Login{service}, store.device, Mode::Local).hint = std::move(hint);
    view.setup = View::Linking{};
    ++view.revision;
  }

  void signIn(const Login& login, Mode mode, std::optional<std::string> target = {}) {
    if (!login.nearby.empty()) return linkNearby(login.service, login.nearby);
    const auto* client = movieTvClient(login.service);
    if (!client) return finish(MovieTvError{Reason::InvalidReply, {}});
    if (!supports(client->service().abilities, mode, !login.address.empty()))
      return finish(MovieTvError{Reason::ModeBlocked});
    setup.emplace<SigningIn>(*client, login, store.device, mode);
    view.relink = std::move(target);
    view.setup = View::Linking{};
    ++view.revision;
  }

  void verify(MovieTvServer server, Mode mode, Candidates offers = {}) {
    if (!supports(movieTvClient(server.service)->service().abilities, mode, !server.typed.empty()))
      return finish(MovieTvError{Reason::ModeBlocked});
    server.mode = mode;
    setup.emplace<Verifying>(std::move(server), std::move(offers));
    view.setup = View::Linking{};
    ++view.revision;
  }

  void choose(const std::string& id, Mode mode) {
    if (view.relink && mode != saved(*view.relink).mode) return;
    if (auto* choices = std::get_if<Candidates>(&setup))
      for (const auto& server : *choices)
        if (server.id == id) {
          auto chosen = server;
          return verify(std::move(chosen), mode, std::move(*choices));
        }
  }

  // A nearby pick only opens its account offer for review: the viewer
  // still chooses how it connects before anything is saved.
  void offer(Candidates servers, Mode mode, std::optional<LinkHint> hint) {
    if (view.relink) {
      if (auto error = restrictOffers(servers, saved(*view.relink))) return finish(*error);
    } else {
      if (servers.empty()) return finish(MovieTvError{Reason::NoServers, {}});
      if (!hint && servers.size() == 1 && !servers.front().typed.empty())
        return verify(std::move(servers.front()), mode);
    }
    for (auto& s : servers) s.id = MovieTvStore::newId();
    const auto match = hint ? hint->match(servers) : std::nullopt;
    auto preferred = match ? servers[*match].id : std::string{};
    showChoices(std::move(servers), std::move(preferred));
  }

  // Unreachable marks the preferred choice after a failed attempt.
  void showChoices(Candidates servers, std::string preferred, bool unreachable = false) {
    View::Choose list;
    for (const auto& s : servers)
      list.servers.push_back({s.id, s.name, s.shared, s.typed.empty() ? minimumMode(s) : Mode::Local,
                              unreachable && s.id == preferred});
    list.preferred = std::move(preferred);
    setup = std::move(servers);
    view.setup = std::move(list);
    ++view.revision;
  }

  void add(Ready ready) {
    auto& s = ready.server;
    const auto old = std::find_if(store.servers.begin(), store.servers.end(), [&](const auto& previous) {
      return sameAccount(s, previous) && (!view.relink || previous.id == *view.relink);
    });
    if (view.relink && (old == store.servers.end() || !old->enabled || !old->credentials.token.empty() ||
                        old->shared != s.shared || old->mode != s.mode))
      return finish(MovieTvError{Reason::WrongAccount});
    s.enabled = true;
    if (old != store.servers.end()) {
      s.id = old->id;
      s.preferences = old->preferences;
      s.alias = old->alias;
      disconnect(*old);
      *old = s;
    } else {
      s.id = MovieTvStore::newId();
      store.servers.push_back(s);
      view.servers.push_back(row(s));
    }
    saved(s.id).presets.reset();  // a later probe starts without this connection's suggestions
    save();
    finish(View::Added{s.id});
    connect(std::move(ready));
  }

  void updateSetup() {
    if (auto* search = std::get_if<MovieTvDiscovery>(&setup)) {
      MovieTvDiscovery::Result result;
      if (!search->take(result)) return;
      if (auto* failure = std::get_if<MovieTvError>(&result)) return finish(*failure);
      Nearby list{search->service};
      View::Nearby suggestions{search->service};
      for (auto& found : std::get<std::vector<Found>>(result)) {
        const auto id = MovieTvStore::newId();
        suggestions.choices.push_back({id, found.name, nearbyAddress(found.base)});
        list.choices.emplace(id, std::move(found));
      }
      setup.emplace<Nearby>(std::move(list));
      view.setup = std::move(suggestions);
      ++view.revision;
    } else if (auto* linking = std::get_if<SigningIn>(&setup)) {
      {
        std::lock_guard<std::mutex> lock(linking->code->mutex);
        if (auto& code = linking->code->code; code) {
          view.setup = View::Code{std::move(*code)};
          code.reset();
          ++view.revision;
        }
      }
      MovieTvResult<Candidates> result;
      if (!linking->job.take(result)) return;
      if (auto* choices = std::get_if<Candidates>(&result))
        return offer(std::move(*choices), linking->mode, std::move(linking->hint));
      auto failure = std::get<MovieTvError>(result);
      if (view.relink && failure.reason == Reason::NoServers) failure.reason = Reason::WrongAccount;
      finish(std::move(failure));
    } else if (auto* verification = std::get_if<Verifying>(&setup)) {
      MovieTvResult<Ready> result;
      if (!verification->job.take(result)) return;
      if (auto* ready = std::get_if<Ready>(&result)) return add(std::move(*ready));
      auto failure = std::get<MovieTvError>(result);
      if (failure.reason == Reason::Unreachable && !verification->offers.empty()) {
        auto choice = verification->choice;
        return showChoices(std::move(verification->offers), std::move(choice), true);
      }
      if (view.relink && failure.reason == Reason::Refused) failure.reason = Reason::WrongAccount;
      finish(std::move(failure));
    }
  }

  void updateProbes() {
    for (auto next = probing.begin(); next != probing.end();) {
      auto i = next++;
      auto& attempt = i->second;
      if (auto* stable = std::get_if<Reconnect::StableAfter>(&attempt.state)) {
        if (Clock::now() >= stable->at) probing.erase(i);
        continue;
      }
      if (auto* due = std::get_if<Clock::time_point>(&attempt.state)) {
        if (Clock::now() >= *due) attempt.start(saved(i->first));
        continue;
      }
      MovieTvResult<Ready> result;
      if (!std::get<Probe>(attempt.state).take(result)) continue;
      auto& old = saved(i->first);
      if (auto* failure = std::get_if<MovieTvError>(&result); failure && failure->reason == Reason::Unreachable) {
        if (!std::holds_alternative<View::Away>(shown(old.id).connection)) {
          shown(old.id).connection = failed(*failure);
          ++view.revision;
        }
        attempt.wait();
        continue;
      }
      if (auto* ready = std::get_if<Ready>(&result)) {
        if (old.credentials.plexAccount && !ready->server.credentials.plexAccount) retireViewer(old);
        // A successful Home followed by the same failed download or
        // progress write must not restart a two-second loop.
        attempt.state = Reconnect::StableAfter{Clock::now() + std::chrono::seconds(30)};
        ready->server.id = old.id;
        ready->server.preferences = old.preferences;
        if (old.name != ready->server.name) {
          old.name = ready->server.name;
          save();
        }
        connect(std::move(*ready));
      } else if (std::get<MovieTvError>(result).reason == Reason::Refused) {
        revoke(old);
        disconnect(old);
      } else {
        probing.erase(i);
        endStreams(old.id);
        shown(old.id).connection = failed(std::get<MovieTvError>(result));
        ++view.revision;
      }
    }
  }

  void update() {
    updateSetup();
    if (saving && saving->wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
      view.saveFailed = !saving->get();
      saving.reset();
      ++view.revision;
    }
    updateProbes();
    for (auto i = connected.begin(); i != connected.end();) {
      if (i->second->refused) {
        disconnect(saved(i++->first));
        continue;
      }
      // Let takeOpen deliver this request's own error or successful fallback.
      if (auto failure = i->second->connectionError(); failure && (!opening || opening->access != i->second)) {
        lost(saved(i++->first), std::move(*failure));
        continue;
      }
      if (i->second->updating() || i->second->downloadsChanged()) {
        auto& active = std::get<View::Connected>(shown(i->first).connection);
        if (i->second->refreshDownloads(active)) {
          if (i->second->viewerRefused()) retireViewer(saved(i->first));
          ++view.revision;
        }
        if (i->second->updating() && i->second->update(active, error)) ++view.revision;
      }
      ++i;
    }
    admit();
  }

  void edit(const MenuCommand& c) {
    if (!c.movie || !commandInRange(c) || deleting(*c.movie)) return;
    auto it = connected.find(c.movie->server);
    if (it == connected.end()) return;
    const auto& abilities = movieTvClient(shown(it->first).service)->service().abilities;
    if (c.type == MenuCommand::RateMovieTv && abilities.ratings)
      it->second->change({c.movie->item, MovieTvChange::Rating{static_cast<float>(c.value)}});
    if (c.type == MenuCommand::MarkMovieTv && abilities.watched)
      it->second->change({c.movie->item, MovieTvChange::Watched{c.value != 0}});
  }

  void change(const MenuCommand& c) {
    auto& list = store.servers;
    auto it = std::find_if(list.begin(), list.end(), [&](const auto& s) { return s.id == c.path; });
    if (it == list.end() || !movieTvClient(it->service) || !commandInRange(c)) return;
    if (c.type == MenuCommand::RelinkMovieTv) {
      if (std::holds_alternative<View::Idle>(setup) &&
          std::holds_alternative<View::NeedsSignIn>(shown(it->id).connection) &&
          !movieTvClient(it->service)->service().abilities.linkSite.empty())
        signIn({it->service}, it->mode, it->id);
      return;
    }
    if (c.type == MenuCommand::RenameMovieTv) {
      const auto alias = parseMovieTvAlias(*c.movieTvAlias);
      if (alias && it->alias != *alias) {
        shown(it->id).alias = it->alias = *alias;
        save();
      }
      return;
    }
    if (c.type == MenuCommand::SetMovieTvMode) {
      const auto mode = static_cast<Mode>(c.option);
      const auto& abilities = movieTvClient(it->service)->service().abilities;
      if (!abilities.connectionModes || it->mode == mode || !supports(abilities, mode, !it->typed.empty())) return;
      shown(it->id).mode = it->mode = mode;
      save();
    }
    if (c.type != MenuCommand::ClearMovieTvPictures && !std::holds_alternative<View::Idle>(setup))
      finish(View::Idle{});
    if (c.type == MenuCommand::ForgetMovieTv) {
      disconnect(*it);
      offline.forgetMovies(it->id, c.option == 1);
      accounts.erase(it->id);
      auto& rows = view.servers;
      rows.erase(std::find_if(rows.begin(), rows.end(), [&](const auto& s) { return s.id == it->id; }));
      list.erase(it);
      save();
    } else if (c.type == MenuCommand::ClearMovieTvPictures) {
      ++shown(it->id).cleared;
      ++view.revision;
    } else {
      if (c.type == MenuCommand::ToggleMovieTv) {
        it->enabled = !it->enabled;
        save();
      }
      probe(*it);
    }
  }
};

MovieTvServers::MovieTvServers(const Decodes& decodes, Offline& offline, Library::KeyedTracks tracks)
    : impl_(std::make_unique<Impl>(decodes, offline, std::move(tracks))) {}
MovieTvServers::~MovieTvServers() { shutdown(); }

void MovieTvServers::update() { impl_->update(); }

bool MovieTvServers::opening() const { return impl_->opening.has_value(); }

void MovieTvServers::shutdown() {
  impl_->finishOpen();
  impl_->setup.emplace<View::Idle>();
  while (!impl_->connected.empty())
    impl_->disconnect(impl_->saved(impl_->connected.begin()->first));
  for (const auto& [id, attempt] : impl_->probing) impl_->endStreams(id);
  impl_->probing.clear();
  impl_->stops.close();
}

std::shared_ptr<const StreamPreferences> MovieTvServers::preferences(const std::string& id) const {
  for (const auto& server : impl_->view.servers)
    if (server.id == id) return server.preferences;
  return {};
}

void MovieTvServers::set(const StreamSetting& setting) {
  for (auto& s : impl_->store.servers) {
    if (s.id != setting.server || !movieTvClient(s.service)) continue;
    auto& server = impl_->shown(s.id);
    if (!streamSettingAllowed(*server.presets, setting)) return;
    if (auto* quality = std::get_if<StreamQuality>(&setting.value))
      s.preferences.quality = *quality;
    else
      s.preferences.capKbps = std::get<StreamSetting::Cap>(setting.value).kbps;
    server.preferences = std::make_shared<const StreamPreferences>(s.preferences);
    if (auto it = impl_->connected.find(s.id); it != impl_->connected.end())
      it->second->preferences(server.preferences);
    impl_->save();
    return;
  }
}

std::optional<MovieTvError> MovieTvServers::takeError() { return std::exchange(impl_->error, {}); }

std::optional<MovieTvResult<OpenRequest>> MovieTvServers::takeOpen(bool blocked) {
  auto& opening = impl_->opening;
  if (blocked) impl_->finishOpen();
  if (!opening) return {};
  MovieTvResult<OpenRequest> result;
  if (opening->access && opening->access->refused)
    result = MovieTvError{Reason::Refused};
  else if (!opening->job.take(result))
    return {};
  if (auto* request = std::get_if<OpenRequest>(&result); request && request->stream &&
      !request->stream->provider.connected()) result = MovieTvError{Reason::Unreachable};
  impl_->finishOpen(std::get_if<MovieTvError>(&result));
  return result;
}

void MovieTvServers::fill(MenuView& view) const { view.movieTv = &impl_->view; }

bool MovieTvServers::handle(const MenuCommand& c) {
  switch (c.type) {
    case MenuCommand::Stop: case MenuCommand::Quit:
    case MenuCommand::OpenFile: case MenuCommand::OpenFileAt: case MenuCommand::Open:
    case MenuCommand::NextVideo: case MenuCommand::PreviousVideo: case MenuCommand::OpenRelayItem:
      impl_->finishOpen();
      return false;
    case MenuCommand::PlayMovieTv:
      if (c.movie && commandInRange(c)) impl_->startOpen(*c.movie);
      return true;
    case MenuCommand::DownloadMovieTv:
      impl_->download(c);
      return true;
    case MenuCommand::DeleteMovieTv:
      impl_->erase(c);
      return true;
    case MenuCommand::DiscoverMovieTv:
      if (commandInRange(c)) impl_->discover(*c.login);
      return true;
    case MenuCommand::SignInMovieTv:
      if (c.login && commandInRange(c)) impl_->signIn(*c.login, static_cast<Mode>(c.option));
      return true;
    case MenuCommand::SetMovieTvStream:
      if (c.streamSetting && commandInRange(c)) set(*c.streamSetting);
      return true;
    case MenuCommand::RateMovieTv: case MenuCommand::MarkMovieTv:
      impl_->edit(c);
      return true;
    case MenuCommand::ChooseMovieTv:
      if (commandInRange(c)) impl_->choose(c.path, static_cast<Mode>(c.option));
      return true;
    case MenuCommand::CancelMovieTv: impl_->finish(View::Idle{}); return true;
    case MenuCommand::RetryMovieTvSave: impl_->save(); return true;
    case MenuCommand::ToggleMovieTv: case MenuCommand::RetryMovieTv: case MenuCommand::SetMovieTvMode:
    case MenuCommand::RelinkMovieTv: case MenuCommand::RenameMovieTv:
    case MenuCommand::ForgetMovieTv: case MenuCommand::ClearMovieTvPictures:
      impl_->change(c);
      return true;
    default: return false;
  }
}
