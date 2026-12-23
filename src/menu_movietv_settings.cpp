#include "menu_movietv_settings.h"

#include "menu_movietv.h"
#include "menu_parts.h"
#include "server_http.h"
#include "stash_http.h"
#include "stream_provider.h"

#include <algorithm>
#include <type_traits>

namespace {

using View = MovieTvView;
using Form = MovieTvSettings::Form;
using Mode = MovieTvMode;

std::string withName(const char* format, const std::string& name) {
  std::string line = format;
  return line.replace(line.find("%s"), 2, name);
}

const MovieTvService* serviceFor(const View& view, const std::string& id) {
  for (const auto& service : view.services)
    if (service.id == id) return &service;
  return nullptr;
}

auto send(MenuCommand::Type type, const std::string& id, Mode mode = Mode::Local) {
  return [type, id, mode] {
    MenuCommand command{type};
    command.path = id;
    command.option = static_cast<int>(mode);
    return command;
  };
}

MenuCommand signIn(MovieTvLogin login, Mode mode = Mode::Local) {
  MenuCommand command{MenuCommand::SignInMovieTv};
  command.option = static_cast<int>(mode);
  command.login = std::make_shared<const MovieTvLogin>(std::move(login));
  return command;
}

MenuCommand setStream(StreamSetting setting) {
  MenuCommand command{MenuCommand::SetMovieTvStream};
  command.streamSetting = std::make_shared<const StreamSetting>(std::move(setting));
  return command;
}

std::string bitrate(int kbps) {
  std::string rate = std::to_string(kbps);
  if (kbps < 1000) return rate + " kb/s";
  rate.insert(rate.size() - 3, ".");
  while (rate.back() == '0') rate.pop_back();
  if (rate.back() == '.') rate.pop_back();
  return rate + " Mb/s";
}

// Number like-named accounts in list order, including offline ones. Keep
// the number first so it survives the navigation row's middle ellipsis.
template <class Server>
std::string accountName(const std::vector<Server>& rows, const Server& server, bool roles) {
  const auto& t = strings().movieTv;
  bool duplicate = false;
  size_t count = 0, number = 0;
  for (const auto& row : rows) {
    if constexpr (std::is_same_v<Server, View::Server>)
      if (row.service != server.service) continue;
    if (row.displayName() != server.displayName()) continue;
    if (row.id != server.id) duplicate = true;
    if (row.shared != server.shared) continue;
    ++count;
    if (row.id == server.id) number = count;
  }
  std::string label;
  if (count > 1) label = std::to_string(number) + " · ";
  if (server.shared || (roles && duplicate))
    label += std::string(server.shared ? t.shared : t.owner) + " · ";
  return label + server.displayName();
}

const char* modeName(Mode mode) {
  const auto& t = strings().movieTv;
  return mode == Mode::Relay ? t.directRelay : mode == Mode::Direct ? t.direct : t.localOnly;
}

}  // namespace

bool MovieTvSettings::Form::matchesTypedHost(const std::string& host) const {
  if (host.find(':') == std::string::npos) return host == stashHost(address);

  // The transfer can compress a typed IPv6 literal, e.g. 0:0:0:0:0:0:0:1 to ::1.
  const auto first = address.find_first_not_of(' ');
  if (first == std::string::npos) return false;
  const auto origin = server_http::baseOrigin(address.substr(first, address.find_last_not_of(' ') - first + 1));
  return origin.scheme == "https" && origin.host == host;
}

std::string MovieTvSettings::Form::masked() const {
  std::string dots;
  for (unsigned char c : secret)
    if ((c & 0xc0) != 0x80) dots += "•";
  return dots;
}

std::string movieTvServerName(const View& view, const View::Server& server) {
  const auto* service = serviceFor(view, server.service);
  return accountName(view.servers, server, service && service->abilities.connectionModes);
}

std::string streamQualityText(StreamQuality quality) {
  if (quality == StreamQuality::Automatic) return strings().automaticQuality;
  if (quality == StreamQuality::Original) return strings().originalQuality;
  if (!quality.lines) return bitrate(quality.kbps);
  return std::to_string(quality.lines) + "p · " + bitrate(quality.kbps);
}

std::string streamPictureText(const StreamOutput& output) {
  if (output.height <= 0) return {};
  if (output.width <= 0) return std::to_string(output.height) + "p";
  return std::to_string(output.width) + " × " + std::to_string(output.height);
}

std::string streamOutputText(const StreamOutput& output) {
  const auto& t = strings();
  std::string text;
  switch (output.mode) {
    case StreamMode::DirectPlay: text = t.directPlay; break;
    case StreamMode::Remux: text = t.remux; break;
    case StreamMode::AudioConversion: text = t.audioConversion; break;
    case StreamMode::Transcode: text = t.videoTranscode; break;
  }
  const auto size = streamPictureText(output);
  if (!size.empty()) text += " · " + size;
  return text;
}

std::string movieTvServiceNames(const View& view) {
  std::string names;
  for (const auto& service : view.services) {
    if (!names.empty()) names += " / ";
    names += service.name;
  }
  return names;
}

std::string movieTvErrorText(const MovieTvError& error) {
  using Reason = MovieTvError::Reason;
  const auto& t = strings().movieTv;
  switch (error.reason) {
    case Reason::Unreachable: return t.away;
    case Reason::Refused: return t.refused;
    case Reason::AccessDenied: return t.accessDenied;
    case Reason::Certificate: return withName(t.certificate, error.detail);
    case Reason::TooOld: return withName(t.tooOld, error.detail);
    case Reason::WrongServer: return t.wrongServer;
    case Reason::WrongAccount: return t.wrongAccount;
    case Reason::InvalidAddress: return t.invalidAddress;
    case Reason::UseLink: return t.useLink;
    case Reason::NoServers: return t.noServers;
    case Reason::Expired: return t.expired;
    case Reason::InvalidReply: return t.invalidReply;
    case Reason::SaveFailed: return t.saveFailed;
    case Reason::NoDirectPlay: return t.noDirectPlay;
    case Reason::NoVersions: return t.noVersions;
    case Reason::DeleteDenied: return t.deleteDenied;
    case Reason::DeleteChanged: return t.deleteChanged;
    case Reason::DeleteUnknown: return t.deleteUnknown;
    case Reason::MultipleParts: return t.multipleParts;
    case Reason::PlaybackDenied: return t.playbackDenied;
    case Reason::NoTranscode: return t.noTranscode;
    case Reason::VideoCopyFailed: return t.videoCopyFailed;
    case Reason::OriginalRequired: return t.originalRequired;
    case Reason::TrackUnavailable: return t.trackUnavailable;
    case Reason::ModeBlocked: return t.modeBlocked;
    case Reason::RouteLimit: return t.routeLimit;
    case Reason::RouteUnsupported: return t.routeUnsupported;
  }
  return {};
}

std::string movieTvConnectionText(const View::Connection& connection) {
  const auto& t = strings().movieTv;
  if (std::holds_alternative<View::SignedOut>(connection)) return strings().off;
  if (std::holds_alternative<View::Probing>(connection)) return t.connecting;
  if (std::holds_alternative<View::Connected>(connection)) return t.connected;
  if (const auto* away = std::get_if<View::Away>(&connection)) return movieTvErrorText(away->error);
  if (const auto* old = std::get_if<View::TooOld>(&connection)) return withName(t.tooOld, old->minimum);
  return t.signInRequired;
}

struct Menu::Impl::MovieTvSection {
  // Page by server, never by a position carried in a command.
  template <class Name>
  static void list(Impl& m, GroupLayout& group, size_t& index, size_t count, Name name) {
    constexpr size_t perPage = 4;
    const size_t start = index / perPage * perPage;
    auto select = [&m, &index](size_t to) {
      return [&m, &index, to] {
        index = to;
        m.settingsPages_.movieTv.forget.reset();
        m.dirty_ = true;
        return MenuCommand{};
      };
    };
    std::vector<Tile> rows;
    for (size_t i = start; i < std::min(count, start + perPage); ++i) {
      auto label = name(i);
      rows.push_back({Icon::None, label, "", label, i == index, select(i)});
    }
    group.tiles(1, kit::kRowH, rows);
    if (count > perPage)
      group.buttons({{m.text().back, "", select(start ? start - perPage : 0), !start},
                     {m.text().movieTv.moreServers, "", select(start + perPage), start + perPage >= count}});
  }

  static void modes(GroupLayout& group, const MovieTvAbilities& ability, Mode chosen, bool typed,
                    std::function<MenuCommand(Mode)> pick) {
    const auto& t = strings().movieTv;
    std::vector<Tile> rows;
    auto add = [&](Mode mode, const char* hint) {
      rows.push_back({Icon::None, modeName(mode), hint, "", mode == chosen, [pick, mode] { return pick(mode); }});
    };
    add(Mode::Local, t.localHint);
    add(Mode::Direct, typed ? "" : t.directHint);
    if (!typed && ability.relayKbps > 0) add(Mode::Relay, t.relayHint);
    group.tiles(1, kit::kTileMin, rows);
    if (typed) group.note(t.typedHint);
  }

  static void remote(PageLayout& page, int column) {
    const auto& t = strings().movieTv;
    auto group = page.group(column, t.remotePlayback);
    group.note(t.remoteHint);
    group.note(t.passHint, false, 6);
  }

  static void chooser(Impl& m, PageLayout& page, const MovieTvService& service, const View::Choose& choose,
                      const View::Server* target) {
    const auto& t = m.text().movieTv;
    auto& state = m.settingsPages_.movieTv;
    const auto& servers = choose.servers;
    auto group = page.group(0, target ? t.linkAgain : t.chooseServer);
    if (servers.empty()) {
      group.status(Lamp::Failed, t.noServers);
      group.button(m.text().cancel, command(MenuCommand::CancelMovieTv));
      return;
    }
    if (state.choiceId.empty() || state.choice >= servers.size()) {
      state.choice = 0;
      if (!target && !choose.preferred.empty())
        for (size_t i = 0; i < servers.size(); ++i)
          if (servers[i].id == choose.preferred) state.choice = i;
    }
    const auto& item = servers[state.choice];
    if (state.choiceId != item.id) {
      state.choiceId = item.id;
      state.mode = target ? target->mode : Mode::Local;
    }
    const auto& ability = service.abilities;
    auto name = [&](size_t i) { return accountName(servers, servers[i], ability.connectionModes); };
    if (target) group.status(Lamp::None, movieTvServerName(*m.view_.movieTv, *target));
    else list(m, group, state.choice, servers.size(), name);
    auto connect = page.group(1, ability.connectionModes ? t.connections : service.name);
    if (ability.connectionModes) {
      if (target) connect.status(Lamp::None, modeName(state.mode));
      else modes(connect, ability, state.mode, false, [&state](Mode mode) {
        state.mode = mode;
        return MenuCommand{};
      });
      remote(page, 2);
    }
    connect.status(Lamp::None, name(state.choice));
    if (item.unreachable) connect.status(Lamp::Failed, t.away);
    const bool blocked = ability.connectionModes && item.minimum > state.mode;
    if (blocked) connect.note(withName(t.requiresMode, modeName(item.minimum)), true);
    connect.buttons({{m.text().network.connect, "", send(MenuCommand::ChooseMovieTv, item.id, state.mode),
                      blocked, !blocked},
                     {m.text().cancel, "", command(MenuCommand::CancelMovieTv)}});
  }

  static auto link(Impl& m, const std::string& service, const std::string& nearby = {}) {
    return [&m, service, nearby] {
      MovieTvPages::Login::close(m);
      auto& state = m.settingsPages_.movieTv;
      state.service = service;
      state.choiceId.clear();
      state.forget.reset();
      return signIn({service, MovieTvLogin::Link{nearby}});
    };
  }

  static auto enterAddress(Impl& m, const std::string& service, bool discover = false) {
    return [&m, service, discover] {
      auto& state = m.settingsPages_.movieTv;
      state.service = service;
      state.forget.reset();
      state.form = {};
      state.form.service = service;
      m.settingsPages_.panel = SettingsPanel::MovieTvLogin;
      m.pageScroll_ = 0;
      if (discover) return MovieTvPages::Login::find(m);
      MovieTvPages::Login::focus(m, Form::Address);
      if (!std::holds_alternative<View::Idle>(m.view_.movieTv->setup))
        return MenuCommand{MenuCommand::CancelMovieTv};
      return MenuCommand{};
    };
  }

  static void add(Impl& m, PageLayout& page, const MovieTvService& service, bool busy) {
    const View& view = *m.view_.movieTv;
    const auto& t = m.text().movieTv;
    GroupLayout group = page.group(0, view.relink ? t.linkAgain : t.addServer);
    if (!view.relink && view.services.size() > 1) {
      std::vector<std::string> names;
      int selected = 0;
      for (const auto& item : view.services) {
        if (item.id == service.id) selected = static_cast<int>(names.size());
        names.push_back(item.name);
      }
      group.choice("", names, selected, [&m](int i) {
        m.settingsPages_.movieTv.service = m.view_.movieTv->services[i].id;
        return MenuCommand{MenuCommand::CancelMovieTv};
      }).disable(busy);
    }
    if (const auto* code = std::get_if<View::Code>(&view.setup)) {
      group.status(Lamp::Busy, code->where == View::Code::Where::QuickConnect
                                   ? t.quickConnectHint : withName(t.enterCode, service.abilities.linkSite));
      const auto box = group.room(kit::kRowStep);
      m.addLabel(box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace, box.h, code->code, 44);
    } else if (busy) {
      group.status(Lamp::Busy, t.connecting);
    }
    if (busy) {
      group.button(m.text().cancel, command(MenuCommand::CancelMovieTv));
      return;
    }
    if (const auto* error = std::get_if<MovieTvError>(&view.setup);
        error && error->reason != MovieTvError::Reason::SaveFailed)
      group.status(Lamp::Failed, movieTvErrorText(*error));
    if (service.abilities.discovery && !service.abilities.linkSite.empty())
      group.button(t.findServer, enterAddress(m, service.id, true));
    if (!service.abilities.linkSite.empty())
      group.buttons({{t.link, "", link(m, service.id), false, true}});
    if (service.abilities.addressToken)
      group.button(t.manual, enterAddress(m, service.id));
    if (service.abilities.addressPassword) {
      const bool discover = service.abilities.discovery;
      group.buttons({{discover ? t.findServer : t.enterAddress, "",
                      enterAddress(m, service.id, discover), false, true}});
    }
  }

  static void nearby(Impl& m, PageLayout& page, const MovieTvService& service) {
    const auto& t = m.text().movieTv;
    const auto& setup = m.view_.movieTv->setup;
    auto group = page.groupAt(0, PageLayout::columnX(0), PageLayout::kTop,
                              2 * PageLayout::kColumnW + kit::kSpace, t.findServer);
    const auto* found = std::get_if<View::Nearby>(&setup);
    if (found && found->service == service.id)
      MovieTvPages::nearby(m, group, *found, [&m, id = service.id](const auto& server) {
        return link(m, id, server.id)();
      });
    if (const auto* error = std::get_if<MovieTvError>(&setup))
      group.status(Lamp::Failed, movieTvErrorText(*error));
    if (std::holds_alternative<View::Linking>(setup)) group.status(Lamp::Busy, m.text().network.looking);
    else group.button(m.text().network.tryAgain, enterAddress(m, service.id, true));
    auto actions = page.group(2, t.addServer);
    actions.buttons({{t.link, "", link(m, service.id), false, true}});
    if (service.abilities.addressToken) actions.button(t.manual, enterAddress(m, service.id));
    actions.button(m.text().cancel, [&m] {
      MovieTvPages::Login::close(m);
      return MenuCommand{MenuCommand::CancelMovieTv};
    });
  }

  // These lists open at the right edge of the page. Grow to the left,
  // in balanced columns, keeping each choice on a single full-height row.
  static void options(Impl& m, const Button& opener, std::vector<Button> entries) {
    constexpr size_t maxRows = 9;
    constexpr double gap = kit::kSpacePiece, step = kit::kRowH + gap;
    const size_t columns = (entries.size() + maxRows - 1) / maxRows;
    const size_t rows = (entries.size() + columns - 1) / columns;
    const double right = opener.x + opener.w;
    const double top = std::min(opener.y + opener.h + kit::kSpace, PageLayout::kBottom - rows * step);
    double width = 0;
    for (const auto& entry : entries)
      width = std::max(width, m.textWidth(entry.label, kit::kRowSize, false));
    width = std::max(width + 2 * kit::kSpace + 24, (opener.w - (columns - 1) * gap) / columns);
    for (size_t i = 0; i < entries.size(); ++i) {
      auto& entry = entries[i];
      entry.x = right + gap - (columns - i / rows) * (width + gap);
      entry.y = top + (i % rows) * step;
      entry.w = width;
      entry.h = kit::kRowH;
      entry.panel = kBrowser;
      entry.popup = true;
      entry.part = PartKind::ListItem;
      entry.fontSize = kit::kRowSize;
      entry.radius = kit::kCorner;
      m.buttons_.push_back(std::move(entry));
    }
  }

  static void quality(Impl& m, GroupLayout& group, const View::Server& server) {
    const auto& t = m.text();
    const auto& saved = *server.preferences;
    const StreamPresets empty;
    const auto& presets = server.presets ? *server.presets : empty;
    auto rate = [&t](int kbps) -> std::string { return kbps ? bitrate(kbps) : t.off; };
    auto select = [&](Dropdown list, const char* label, const std::string& value) {
      auto& button = group.select(label, value, [&m, list] {
        m.openList_.toggle(list);
        return MenuCommand{};
      }, m.openList_.is(list)).control();
      button.opens = list;
      return button;
    };
    group.labelsFor({t.defaultQuality, t.automaticCap});
    const auto quality = select(Dropdown::MovieTvQuality, t.defaultQuality, streamQualityText(saved.quality));
    const auto cap = select(Dropdown::MovieTvCap, t.automaticCap, rate(saved.capKbps));
    group.note(t.qualityHint);
    if (!quality.latched && !cap.latched) return;

    std::vector<Button> entries;
    auto add = [&](const std::string& label, bool chosen, auto value) {
      auto pick = [&m, id = server.id, value, chosen] {
        m.openList_.close();
        // A saved value can outlive the server's offer. Show it as
        // selected, but never send it as a new choice.
        return chosen ? MenuCommand{} : setStream({id, value});
      };
      entries.push_back(m.textButton(label, Icon::None, pick, chosen));
    };
    if (quality.latched) {
      auto preset = [&](StreamQuality q) { add(streamQualityText(q), q == saved.quality, q); };
      preset(StreamQuality::Automatic);
      preset(StreamQuality::Original);
      for (auto q : presets) preset(q);
      if (saved.quality.isPreset() && std::find(presets.begin(), presets.end(), saved.quality) == presets.end())
        preset(saved.quality);
    } else {
      for (int kbps : streamCapOptions(presets, saved.capKbps))
        add(rate(kbps), kbps == saved.capKbps, StreamSetting::Cap{kbps});
    }
    options(m, quality.latched ? quality : cap, std::move(entries));
  }

  static void saved(Impl& m, PageLayout& page, const View::Server& server, bool busy) {
    const auto& t = m.text().movieTv;
    const auto* service = serviceFor(*m.view_.movieTv, server.service);
    const auto name = movieTvServerName(*m.view_.movieTv, server);
    const bool policy = service && service->abilities.connectionModes;
    const auto& connection = server.connection;
    const auto& id = server.id;
    const bool off = std::holds_alternative<View::SignedOut>(connection);
    const bool relink = std::holds_alternative<View::NeedsSignIn>(connection);
    const auto* connected = std::get_if<View::Connected>(&connection);
    const bool checking = std::holds_alternative<View::Probing>(connection);
    auto editName = [&m, id, alias = server.alias] {
      auto& state = m.settingsPages_.movieTv;
      state.forget.reset();
      state.form = {};
      state.form.server = id;
      state.form.alias = alias;
      m.settingsPages_.panel = SettingsPanel::MovieTvLogin;
      m.pageScroll_ = 0;
      m.openList_.close();
      MovieTvPages::Login::focus(m, Form::Rename);
      return MenuCommand{};
    };
    auto status = page.group(1, service ? service->name : server.service,
                             {m.text().places.tipRename, "", editName, busy});
    status.toggle(name, !off, send(MenuCommand::ToggleMovieTv, id)).tip(name);
    const Lamp lamp = off ? Lamp::None : connected ? Lamp::Ok : checking ? Lamp::Busy : Lamp::Failed;
    std::vector<Action> retry;
    auto message = movieTvConnectionText(connection);
    if (relink && service && (service->abilities.addressPassword || !service->abilities.linkSite.empty()))
      retry.push_back(MovieTvPages::relink(m, id, service->abilities));
    else if (policy && connected) {
      const auto route = connected->route;
      if (route == MovieTvRoute::Relay)
        message = withName(t.relayRoute, std::to_string(service->abilities.relayKbps / 1000));
      else
        message += std::string(" · ") + (route == MovieTvRoute::Lan ? t.localRoute : t.remoteRoute);
      if (route != MovieTvRoute::Lan && !server.typed)
        retry.push_back({m.text().network.tryAgain, t.retryLocal, send(MenuCommand::RetryMovieTv, id)});
    } else if (std::holds_alternative<View::Away>(connection) || std::holds_alternative<View::TooOld>(connection))
      retry.push_back({m.text().network.tryAgain, "", send(MenuCommand::RetryMovieTv, id)});
    status.status(lamp, message, retry);
    if (policy) {
      auto group = page.group(1, t.connections);
      modes(group, service->abilities, server.mode, server.typed, [id](Mode mode) {
        return send(MenuCommand::SetMovieTvMode, id, mode)();
      });
      remote(page, 1);
    }
    if (server.preferences && service && service->abilities.streamQuality) {
      auto stream = page.group(2, m.text().streamQuality);
      quality(m, stream, server);
    }
    auto group = page.group(2, name);
    if (!relink && service && !service->abilities.linkSite.empty())
      group.buttons({{t.linkAgain, "", link(m, server.service), busy}});
    if (!relink && service && service->abilities.addressPassword)
      group.buttons({{t.signInAgain, "", enterAddress(m, server.service, service->abilities.discovery), busy}});
    group.buttons({{t.clearPictures, t.clearHint, send(MenuCommand::ClearMovieTvPictures, id)}});
    if (m.settingsPages_.movieTv.forget == id) {
      const bool downloads = service && service->abilities.downloads;
      group.note(downloads ? t.forgetDownloads : t.forgetHint, true, 6);
      auto cancel = [&m] {
        m.settingsPages_.movieTv.forget.reset();
        return MenuCommand{};
      };
      auto forget = [&m, id](bool remove) {
        m.settingsPages_.movieTv.forget.reset();
        auto c = send(MenuCommand::ForgetMovieTv, id)();
        c.option = remove ? 1 : 0;
        return c;
      };
      std::vector<Action> actions{{m.text().cancel, "", cancel}};
      if (downloads) actions.push_back({t.keepCopies, "", [forget] { return forget(false); }});
      actions.push_back({downloads ? t.removeCopies : t.forget, "", [forget, downloads] { return forget(downloads); }});
      group.buttons(actions).control().danger = true;
    } else {
      group.button(t.forget, [&m, id] {
        m.settingsPages_.movieTv.forget = id;
        return MenuCommand{};
      });
    }
  }

  // Never carry an exception in the draft. It belongs to this one retry
  // of the submitted address, and editing either field ends the offer.
  static bool canAccept(const Form& form, const MovieTvError* error) {
    return form.step == Form::Submitted && error && error->reason == MovieTvError::Reason::Certificate &&
           !error->detail.empty() && form.matchesTypedHost(error->detail);
  }

  static MenuCommand submit(Impl& m, const std::string& host = {}) {
    Form& form = m.settingsPages_.movieTv.form;
    if (form.address.empty() || form.secret.empty()) {
      MovieTvPages::Login::focus(m, form.address.empty() ? Form::Address : Form::Token);
      return {};
    }
    if (!host.empty()) {
      const auto* error = std::get_if<MovieTvError>(&m.view_.movieTv->setup);
      if (!canAccept(form, error) || error->detail != host) return {};
    }
    form.step = Form::Submitted;
    m.cursor_ = {};
    m.editing_ = false;
    m.dirty_ = true;
    return signIn({form.service, MovieTvLogin::Token{form.address, form.secret, host}}, form.mode);
  }
};

void Menu::Impl::leaveMovieTvSettings() {
  settingsPages_.movieTv = {};
  cursor_ = {};
  editing_ = false;
  if (!std::holds_alternative<View::Idle>(view_.movieTv->setup))
    queueCommand({MenuCommand::CancelMovieTv});
}

const Menu::Impl::PageText Menu::Impl::kMovieTvText{
    [](const Impl& m) -> const std::string& {
      return m.settingsPages_.movieTv.form.field();
    },
    [](Impl& m, const std::string& text) {
      Form& form = m.settingsPages_.movieTv.form;
      if (form.step == Form::Rename) {
        if (!parseMovieTvAlias(text)) return;
        form.alias = text;
        m.typedChanged();
        return;
      }
      const bool connect = form.canConnect(), signIn = form.canSignIn();
      if (form.step == Form::Address && text.size() <= 4096) form.address = text;
      if (form.step == Form::Username && text.size() <= 1024) form.username = text;
      if ((form.step == Form::Password || form.step == Form::Token) && text.size() <= 8192) form.secret = text;
      if (connect != form.canConnect() || signIn != form.canSignIn()) m.dirty_ = true;
      else m.typedChanged();
    },
    [](Impl& m) {
      const auto& form = m.settingsPages_.movieTv.form;
      if (form.step == Form::Rename) return MovieTvPages::Login::saveName(m);
      const auto* service = serviceFor(*m.view_.movieTv, form.service);
      if (!service) return MenuCommand{};
      if (service->abilities.addressPassword) {
        if (form.step != Form::Username) return MovieTvPages::Login::submit(m);
        MovieTvPages::Login::focus(m, Form::Password);
        return MenuCommand{};
      }
      if (form.step == Form::Address) {
        MovieTvPages::Login::focus(m, Form::Token);
        return MenuCommand{};
      }
      return MovieTvSection::submit(m);
    },
    [](Impl& m) {
      m.editing_ = false;
      m.dirty_ = true;
    }};

void Menu::Impl::layoutMovieTvLogin() {
  const View& view = *view_.movieTv;
  Form& form = settingsPages_.movieTv.form;
  if (form.step == Form::Rename) {
    for (const auto& server : view.servers) {
      if (server.id != form.server) continue;
      const auto* service = serviceFor(view, server.service);
      return MovieTvPages::Login::rename(*this, server, service ? service->name : server.service,
          withName(text().places.renameTitle, movieTvServerName(view, server)));
    }
    MovieTvPages::Login::close(*this);
    layoutSettingsSection(settingsPages_.section);
    return;
  }
  const auto* service = serviceFor(view, form.service);
  const bool submitted = form.step == Form::Submitted;
  const bool sent = submitted || form.step == Form::SigningIn || form.step == Form::QuickConnect;
  if (!service || (sent && std::holds_alternative<View::Added>(view.setup)) ||
      (form.step == Form::Finding && (view.relink || std::holds_alternative<View::Code>(view.setup) ||
                                     std::holds_alternative<View::Choose>(view.setup)))) {
    MovieTvPages::Login::close(*this);
    layoutSettingsSection(settingsPages_.section);
    return;
  }
  if (service->abilities.addressPassword) return MovieTvPages::Login::layout(*this, *service);
  const auto& t = text().movieTv;
  PageLayout page(*this, text().settings, service->name);
  if (form.step == Form::Finding) return MovieTvSection::nearby(*this, page, *service);
  GroupLayout group = page.groupAt(0, PageLayout::columnX(0), PageLayout::kTop,
                                   2 * PageLayout::kColumnW + kit::kSpace, t.manual);
  const bool busy = submitted && std::holds_alternative<View::Linking>(view.setup);
  group.labelsFor({text().setup.address, t.token});
  for (auto step : {Form::Address, Form::Token}) {
    Field field;
    field.text = step == Form::Address ? form.address : form.masked();
    field.typing = editing_ && step == form.step;
    field.action = [this, step] {
      MovieTvPages::Login::focus(*this, step);
      return MenuCommand{};
    };
    group.field(step == Form::Address ? text().setup.address : t.token, field).disable(busy);
  }
  if (service->abilities.connectionModes) {
    group.choice(t.connections, {t.localOnly, t.direct}, static_cast<int>(form.mode), [&form](int i) {
      form.mode = static_cast<Mode>(i);
      if (form.step == Form::Submitted) form.step = Form::Token;
      return MenuCommand{};
    }).disable(busy);
    group.note(t.typedHint);
    MovieTvSection::remote(page, 2);
  }
  const auto* error = submitted ? std::get_if<MovieTvError>(&view.setup) : nullptr;
  if (error) group.status(Lamp::Failed, movieTvErrorText(*error));
  else if (busy) group.status(Lamp::Busy, t.connecting);
  else group.note(t.needBoth);
  auto cancel = [this] {
    MovieTvPages::Login::close(*this);
    return MenuCommand{MenuCommand::CancelMovieTv};
  };
  if (MovieTvSection::canAccept(form, error)) {
    group.note(t.risk, true);
    auto accept = [this, host = error->detail] { return MovieTvSection::submit(*this, host); };
    group.buttons({{text().network.dontConnect, "", cancel, false, true},
                   {text().stashSetup.connectUnverified, "", accept}}).control().danger = true;
  } else if (error && error->reason == MovieTvError::Reason::UseLink && !service->abilities.linkSite.empty()) {
    group.buttons({{t.link, "", MovieTvSection::link(*this, service->id), false, true},
                   {text().cancel, "", cancel}});
  } else if (error && error->reason == MovieTvError::Reason::SaveFailed) {
    group.buttons({{t.retrySave, "", command(MenuCommand::RetryMovieTvSave)}, {text().cancel, "", cancel}});
  } else {
    group.buttons({{error ? text().network.tryAgain : text().network.connect, "",
                    [this] { return MovieTvSection::submit(*this); }, busy, true},
                   {text().cancel, "", cancel}});
  }
  if (editing_) layoutKeyboard();
}

void Menu::Impl::layoutMovieTvSettings(PageLayout& page) {
  const View& view = *view_.movieTv;
  if (view.services.empty()) return;
  auto& state = settingsPages_.movieTv;
  const auto* target = view.relink ? state.selectSaved(view, view.relink->id) : nullptr;
  if (target) state.service = target->service;
  const auto* service = serviceFor(view, state.service);
  if (!service) service = &view.services.front();
  const auto* code = std::get_if<View::Code>(&view.setup);
  const bool busy = std::holds_alternative<View::Linking>(view.setup) || code;
  const auto* choose = std::get_if<View::Choose>(&view.setup);
  // A code started outside the menu can belong to another service.
  if (code || choose) {
    const bool quick = code && code->where == View::Code::Where::QuickConnect;
    auto offers = [quick](const MovieTvService& item) {
      return quick ? item.abilities.addressPassword : !item.abilities.linkSite.empty();
    };
    if (!offers(*service)) {
      const auto it = std::find_if(view.services.begin(), view.services.end(), offers);
      if (it != view.services.end()) service = &*it;
    }
  }
  if (choose) {
    MovieTvSection::chooser(*this, page, *service, *choose, target);
  } else {
    // A choice being checked keeps its selection and mode for a retry.
    if (!std::holds_alternative<View::Linking>(view.setup)) state.choiceId.clear();
    MovieTvSection::add(*this, page, *service, busy);
  }
  // Reveal a newly linked server once, then let the user turn the page.
  if (const auto* added = std::get_if<View::Added>(&view.setup)) {
    if (state.shownAdded != added->id) {
      state.selectSaved(view, added->id);
      state.shownAdded = added->id;
    }
  } else {
    state.shownAdded.reset();
  }
  if (!choose && !view.servers.empty()) {
    state.saved = std::min(state.saved, view.servers.size() - 1);
    if (!target && view.servers.size() > 1) {
      auto list = page.group(0, text().movieTv.savedServers);
      MovieTvSection::list(*this, list, state.saved, view.servers.size(), [&](size_t i) {
        const auto& server = view.servers[i];
        const auto* saved = serviceFor(view, server.service);
        return (saved ? saved->name : server.service) + " · " + movieTvServerName(view, server);
      });
    }
    MovieTvSection::saved(*this, page, view.servers[state.saved], busy);
  }
  const auto* error = std::get_if<MovieTvError>(&view.setup);
  if (view.saveFailed || (error && error->reason == MovieTvError::Reason::SaveFailed)) {
    const auto& t = text().movieTv;
    auto group = page.group(0, text().settings);
    group.status(Lamp::Failed, t.saveFailed);
    group.button(t.retrySave, command(MenuCommand::RetryMovieTvSave));
  }
}
