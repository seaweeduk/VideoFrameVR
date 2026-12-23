#include "menu_movietv_settings.h"

#include "menu_movietv.h"
#include "menu_parts.h"
#include "server_http.h"
#include "stash_http.h"
#include "stream_provider.h"

#include <algorithm>
#include <cmath>

namespace {

using View = MovieTvView;
using Form = MovieTvSettings::Form;
using Mode = MovieTvMode;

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
std::string accountName(const std::vector<View::Server>& rows, const View::Server& server, bool roles) {
  const auto& t = strings().movieTv;
  bool duplicate = false;
  size_t count = 0, number = 0;
  for (const auto& row : rows) {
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

}  // namespace

std::string MovieTvSettings::named(const char* format, const std::string& name) {
  std::string line = format;
  return line.replace(line.find("%s"), 2, name);
}

const char* MovieTvSettings::modeName(Mode mode) {
  const auto& t = strings().movieTv;
  return mode == Mode::Relay ? t.directRelay : mode == Mode::Direct ? t.direct : t.localOnly;
}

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
    case Reason::Certificate: return MovieTvSettings::named(t.certificate, error.detail);
    case Reason::TooOld: return MovieTvSettings::named(t.tooOld, error.detail);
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
  if (const auto* old = std::get_if<View::TooOld>(&connection)) return MovieTvSettings::named(t.tooOld, old->minimum);
  return t.signInRequired;
}

struct Menu::Impl::MovieTvSection {
  using State = MovieTvSettings;
  using ServerRow = State::ServerRow;
  using Box = GroupLayout::Box;
  static constexpr double kHead = 84, kSaved = 144, kPicker = 136;
  static constexpr double kButton = 56, kInset = 24;

  static auto back(Impl& m, size_t page) {
    return [&m, page] {
      m.settingsPages_.movieTv.showList(page);
      m.openList_.close();
      m.pageScroll_ = 0;
      m.dirty_ = true;
      return MenuCommand{};
    };
  }

  static auto start(Impl& m, const std::string& service, bool again = false) {
    return [&m, service, again] {
      const auto* item = serviceFor(*m.view_.movieTv, service);
      return item ? MovieTvPages::Login::start(m, *item, again) : MenuCommand{};
    };
  }

  static Button& button(Impl& m, const Action& a, double right, double cy, double limit, Icon icon = Icon::None) {
    auto b = m.textButton(a.label, icon, a.action, a.primary);
    b.panel = kBrowser;
    b.fontSize = kit::kRowSize;
    b.h = kButton;
    const double width = m.textWidth(b.label, b.fontSize, false) + 40 + (icon == Icon::None ? 0 : 38);
    b.w = std::min(width, limit);
    b.x = right - b.w;
    b.y = cy - b.h / 2;
    b.radius = kit::kCorner;
    b.disabled = a.disabled;
    b.tooltip = width > limit ? b.label : a.tooltip;
    m.buttons_.push_back(std::move(b));
    return m.buttons_.back();
  }

  static GroupLayout panel(Impl& m, PageLayout& page, int column, double x, double w,
                           const std::string& title, const Action& action = {}, const std::string& note = {}) {
    const double y = m.pageTop_ + PageLayout::kTop;
    auto group = page.groupAt(column, x, y, w, "");
    group.room(kHead - kit::kGroupTitle - kit::kSpaceTight);
    double right = x + w - 32;
    if (action.action) {
      auto& b = button(m, action, x + w - kInset, y + kHead / 2, w / 2);
      b.bare = true;
      right = b.x - kit::kSpace;
    } else if (!note.empty()) {
      const double width = std::min(w / 2, m.textWidth(note, 24, false) + 2);
      m.addLabel(right - width, y, width, kHead, note, 24, true);
      right -= width + kit::kSpace;
    }
    m.settingsPages_.movieTv.shown.headings.push_back({x + 32, y, right - x - 32, title});
    return group;
  }

  static void rule(Impl& m, const Box& box) {
    m.settingsPages_.movieTv.shown.rules.push_back({box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace});
  }

  static void row(Impl& m, GroupLayout& group, const std::string& service, const std::string& name,
                  const std::string& detail, ServerRow::Status status, bool selected,
                  const std::vector<Action>& actions) {
    const double h = status == ServerRow::Picker ? kPicker : kSaved;
    const auto box = group.room(h - kit::kSpaceTight);
    rule(m, box);
    double right = box.x + box.w - 34;
    for (auto it = actions.rbegin(); it != actions.rend(); ++it) {
      auto& b = button(m, *it, right, box.y + h / 2, (box.w - 380) / actions.size());
      right = b.x - kit::kSpace;
    }
    m.settingsPages_.movieTv.shown.rows.push_back({box.x, box.y, box.w, right - box.x - 102,
                                                   service, name, detail, status, selected});
  }

  static void picker(Impl& m, GroupLayout& group, bool first) {
    const auto& services = m.view_.movieTv->services;
    const auto& t = m.text().movieTv;
    if (!first) {
      for (const auto& item : services) {
        const bool link = !item.abilities.discovery && !item.abilities.linkSite.empty();
        row(m, group, item.id, item.name, State::named(link ? t.linkAccount : t.findService, item.name),
            ServerRow::Picker, false, {{link ? t.link : t.find, "", start(m, item.id)}});
      }
      return;
    }
    const auto box = group.room(312 + 2 * kInset);
    rule(m, box);
    const double width = (box.w - kInset * (services.size() + 1)) / services.size();
    double x = box.x + kInset;
    for (const auto& item : services) {
      const bool link = !item.abilities.discovery && !item.abilities.linkSite.empty();
      auto b = m.textButton("", serviceIcon(item.id), start(m, item.id));
      b.panel = kBrowser;
      b.caption = item.name;
      b.detail = State::named(link ? t.linkAccount : t.findService, item.name);
      b.x = x;
      b.y = box.y + kInset;
      b.w = width;
      b.h = box.h - 2 * kInset;
      b.radius = kit::kCorner;
      m.buttons_.push_back(std::move(b));
      x += width + kInset;
    }
  }

  static void saved(Impl& m, GroupLayout& group, const View::Server& server, bool selected) {
    const auto& t = m.text().movieTv;
    const auto& view = *m.view_.movieTv;
    const auto* service = serviceFor(view, server.service);
    const auto& connection = server.connection;
    auto message = movieTvConnectionText(connection);
    auto status = ServerRow::Failed;
    std::vector<Action> actions;
    if (const auto* connected = std::get_if<View::Connected>(&connection)) {
      status = ServerRow::Online;
      if (service && service->abilities.connectionModes) {
        const auto route = connected->route;
        if (route == MovieTvRoute::Relay)
          message = State::named(t.relayRoute, std::to_string(service->abilities.relayKbps / 1000));
        else
          message += std::string(" · ") + (route == MovieTvRoute::Lan ? t.localRoute : t.remoteRoute);
        if (route != MovieTvRoute::Lan && !server.typed)
          actions.push_back({t.retry, t.retryLocal, send(MenuCommand::RetryMovieTv, server.id)});
      }
    } else if (std::holds_alternative<View::SignedOut>(connection)) {
      status = ServerRow::Idle;
    } else if (std::holds_alternative<View::Probing>(connection)) {
      status = ServerRow::Busy;
    } else if (std::holds_alternative<View::NeedsSignIn>(connection)) {
      if (service) actions.push_back(MovieTvPages::relink(m, server.id, service->abilities));
    } else {
      actions.push_back({t.retry, message, send(MenuCommand::RetryMovieTv, server.id)});
      if (const auto* away = std::get_if<View::Away>(&connection);
          away && away->error.reason == MovieTvError::Reason::Unreachable)
        message = t.offline;
    }
    const auto name = movieTvServerName(view, server);
    actions.push_back({t.manage, name, [&m, id = server.id] {
      m.settingsPages_.movieTv.selectSaved(*m.view_.movieTv, id);
      m.openList_.close();
      m.dirty_ = true;
      return MenuCommand{};
    }});
    row(m, group, server.service, name, (service ? service->name : server.service) + " · " + message,
        status, selected, actions);
  }

  static void list(Impl& m, GroupLayout& group, const View::Server* managed) {
    const auto& t = m.text().movieTv;
    auto& state = m.settingsPages_.movieTv;
    const auto& servers = m.view_.movieTv->servers;
    const size_t first = state.page * State::kPerPage;
    const size_t end = std::min(servers.size(), first + State::kPerPage);
    for (size_t i = first; i < end; ++i) saved(m, group, servers[i], &servers[i] == managed);
    const auto box = group.room(88);
    rule(m, box);
    auto& add = button(m, {t.addAnother, "", [&m] {
      m.settingsPages_.movieTv.addServer();
      m.openList_.close();
      m.pageScroll_ = 0;
      m.dirty_ = true;
      return MenuCommand{};
    }}, 0, box.y + 46, box.w - 32, Icon::Plus);
    add.x = box.x + kit::kSpace;
    add.part = PartKind::Dialog;
    add.bare = add.on = true;
    if (servers.size() > State::kPerPage)
      group.buttons({{m.text().back, "", back(m, state.page ? state.page - 1 : 0), !first},
                     {t.moreServers, "", back(m, state.page + 1), end == servers.size()}});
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
    for (const auto& entry : entries) {
      const double detail = entry.detail.empty() ? 0 : m.textWidth(entry.detail, strip::kListSubSize, false) + 24;
      width = std::max(width, m.textWidth(entry.label, kit::kRowSize, false) + detail);
    }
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

  // Each setting starts below a divider, with the switch or selector centred
  // in the row. Notes extend the row before the next divider.
  static void beginRow(Impl& m, GroupLayout& group) {
    rule(m, group.room(19));
  }

  static Button select(Impl& m, GroupLayout& group, Dropdown list, const char* label, const std::string& value) {
    beginRow(m, group);
    const auto first = m.buttons_.size();
    auto& b = group.select(label, value, [&m, list] {
      m.openList_.toggle(list);
      return MenuCommand{};
    }, m.openList_.is(list)).control();
    m.buttons_[first].x += kit::kSpaceTight;
    b.opens = list;
    b.fontSize = kit::kRowSize;
    const double right = b.x + b.w - kInset;
    b.w = std::min(b.w - kInset, m.textWidth(value, b.fontSize, false) + 76);
    b.x = right - b.w;
    b.h = kButton;
    b.y -= 2;
    return b;
  }

  static void connections(Impl& m, GroupLayout& group, const View::Server& server, const MovieTvAbilities& can) {
    const auto& t = m.text().movieTv;
    const auto opener = select(m, group, Dropdown::MovieTvConnections, t.connections, State::modeName(server.mode));
    if (opener.latched) {
      std::vector<Button> entries;
      auto add = [&](Mode mode, const char* hint) {
        auto pick = [&m, id = server.id, mode] {
          m.openList_.close();
          return send(MenuCommand::SetMovieTvMode, id, mode)();
        };
        auto b = m.textButton(State::modeName(mode), Icon::None, pick, mode == server.mode);
        b.detail = hint;
        entries.push_back(std::move(b));
      };
      add(Mode::Local, t.localHint);
      add(Mode::Direct, server.typed ? t.typedHint : t.directHint);
      if (!server.typed && can.relayKbps > 0) add(Mode::Relay, t.relayHint);
      options(m, opener, std::move(entries));
    }
    if (server.mode != Mode::Local) {
      if (server.typed) group.note(t.typedHint);
      if (server.mode == Mode::Relay) group.note(t.relayHint);
      group.note(t.remoteHint);
      group.note(t.passHint, false, 6);
    }
    group.room(15);
  }

  static void quality(Impl& m, GroupLayout& group, const View::Server& server) {
    const auto& t = m.text();
    const auto& saved = *server.preferences;
    const auto opener = select(m, group, Dropdown::MovieTvQuality, t.defaultQuality, streamQualityText(saved.quality));
    if (opener.latched) {
      std::vector<Button> entries;
      auto preset = [&](StreamQuality value) {
        const bool chosen = value == saved.quality;
        auto pick = [&m, id = server.id, value, chosen] {
          m.openList_.close();
          return chosen ? MenuCommand{} : setStream({id, value});
        };
        entries.push_back(m.textButton(streamQualityText(value), Icon::None, pick, chosen));
      };
      preset(StreamQuality::Automatic);
      preset(StreamQuality::Original);
      const StreamPresets empty;
      const auto& presets = server.presets ? *server.presets : empty;
      for (auto q : presets) preset(q);
      // Keep an old preset visible until the user changes it.
      if (saved.quality.isPreset() && std::find(presets.begin(), presets.end(), saved.quality) == presets.end())
        preset(saved.quality);
      options(m, opener, std::move(entries));
    }
    if (saved.quality == StreamQuality::Automatic) {
      group.room(6);
      auto& hint = group.note(t.movieTv.automaticHint, true).control();
      hint.x += kit::kSpaceTight;
      hint.w -= kit::kSpace;
    }
    if (saved.capKbps > 0) {
      group.status(Lamp::None, std::string(t.automaticCap) + " · " + bitrate(saved.capKbps),
                   {{t.movieTv.clearCap, "", [id = server.id] { return setStream({id, StreamSetting::Cap{0}}); }}});
    }
    group.room(15);
  }

  static void confirm(Impl& m, GroupLayout& group, const std::string& id, bool downloads) {
    const auto& t = m.text().movieTv;
    beginRow(m, group);
    group.note(downloads ? t.forgetDownloads : t.forgetHint, true, 6);
    auto cancel = [&m, id] {
      m.settingsPages_.movieTv.selectSaved(*m.view_.movieTv, id);
      m.dirty_ = true;
      return MenuCommand{};
    };
    auto forget = [&m, id](bool remove) {
      auto& state = m.settingsPages_.movieTv;
      const auto* managed = std::get_if<State::Manage>(&state.panel);
      if (!managed || !managed->confirming || managed->id != id) return MenuCommand{};
      state.showList(state.page);
      return MenuCommand{MenuCommand::ForgetMovieTv, 0, id, remove ? 1 : 0};
    };
    std::vector<Action> actions{{m.text().cancel, "", cancel}};
    if (downloads) actions.push_back({t.keepCopies, "", [forget] { return forget(false); }});
    actions.push_back({downloads ? t.removeCopies : t.forget, "", [forget, downloads] { return forget(downloads); }});
    group.buttons(actions).control().danger = true;
    group.room(12);
  }

  static void manage(Impl& m, PageLayout& page, const View::Server& server, double x, double w) {
    const auto& t = m.text().movieTv;
    auto& state = m.settingsPages_.movieTv;
    const auto& view = *m.view_.movieTv;
    const auto* service = serviceFor(view, server.service);
    const auto& id = server.id;
    auto rename = [&m, id, alias = server.alias] {
      auto& form = m.settingsPages_.movieTv.form;
      form = {};
      form.server = id;
      form.alias = alias;
      m.settingsPages_.panel = SettingsPanel::MovieTvLogin;
      m.pageScroll_ = 0;
      m.openList_.close();
      MovieTvPages::Login::focus(m, Form::Rename);
      return MenuCommand{};
    };
    const bool confirming = std::get<State::Manage>(state.panel).confirming;
    const auto name = movieTvServerName(view, server);
    auto group = panel(m, page, 1, x, w, name, confirming ? Action{} : Action{t.rename, name, rename});
    if (confirming) return confirm(m, group, id, service && service->abilities.downloads);
    beginRow(m, group);
    const bool enabled = !std::holds_alternative<View::SignedOut>(server.connection);
    auto& toggle = group.toggle(t.enabled, enabled, send(MenuCommand::ToggleMovieTv, id)).control();
    toggle.x += kit::kSpaceTight;
    toggle.w -= kit::kSpaceWide;
    group.room(15);
    if (std::holds_alternative<View::Away>(server.connection) || std::holds_alternative<View::TooOld>(server.connection))
      group.note(movieTvConnectionText(server.connection), true, 6);
    group.labelsFor({t.connections, m.text().defaultQuality});
    if (service && service->abilities.connectionModes) connections(m, group, server, service->abilities);
    if (service && service->abilities.streamQuality && server.preferences) quality(m, group, server);

    rule(m, group.room(12));
    std::vector<Action> actions;
    if (service && !std::holds_alternative<View::NeedsSignIn>(server.connection))
      actions.push_back({service->abilities.linkSite.empty() ? t.signInAgain : t.linkAgain, "", start(m, server.service, true)});
    actions.push_back({t.clearPictures, t.clearHint, send(MenuCommand::ClearMovieTvPictures, id)});
    const auto first = m.buttons_.size();
    group.buttons(actions);
    for (size_t i = first; i < m.buttons_.size(); ++i) {
      auto& b = m.buttons_[i];
      b.x += kit::kSpaceTight;
      b.part = PartKind::Dialog;
      b.on = true;
      b.h = kButton;
      b.y -= 2;
    }
    group.room(6);
    const auto box = group.room(92);
    rule(m, box);
    auto& forget = button(m, {t.forget, "", [&m, id] {
      auto* managed = std::get_if<State::Manage>(&m.settingsPages_.movieTv.panel);
      if (managed && managed->id == id) managed->confirming = true;
      m.dirty_ = true;
      return MenuCommand{};
    }}, 0, box.y + 48, box.w / 2);
    forget.x = box.x + kInset;
    forget.part = PartKind::Dialog;
    forget.bare = forget.dangerHover = true;
    button(m, {m.text().done, "", back(m, state.page), false, true},
           box.x + box.w - kInset, box.y + 48, box.w / 2 - 2 * kInset);
  }

  static const View::Server* current(Impl& m) {
    auto& state = m.settingsPages_.movieTv;
    const auto& view = *m.view_.movieTv;
    if (const auto* added = std::get_if<View::Added>(&view.setup)) {
      if (state.shownAdded != added->id && state.selectSaved(view, added->id)) {
        state.shownAdded = added->id;
        m.openList_.close();
        m.pageScroll_ = 0;
      }
    } else {
      state.shownAdded.reset();
    }
    if (view.servers.empty()) {
      if (std::holds_alternative<State::Manage>(state.panel)) m.openList_.close();
      state.showList(0);
      return nullptr;
    }
    state.page = std::min(state.page, (view.servers.size() - 1) / State::kPerPage);
    if (const auto* managed = std::get_if<State::Manage>(&state.panel)) {
      for (size_t i = 0; i < view.servers.size(); ++i) {
        if (view.servers[i].id != managed->id) continue;
        state.page = i / State::kPerPage;
        return &view.servers[i];
      }
      state.showList(state.page);
      m.openList_.close();
    }
    return nullptr;
  }
};

void Menu::Impl::leaveMovieTvSettings() {
  settingsPages_.movieTv = {};
  cursor_ = {};
  editing_ = false;
  if (!std::holds_alternative<View::Idle>(view_.movieTv->setup))
    queueCommand({MenuCommand::CancelMovieTv});
}

void Menu::Impl::layoutMovieTvSettings(PageLayout& page) {
  auto& state = settingsPages_.movieTv;
  state.shown.rules.clear();
  state.shown.headings.clear();
  state.shown.rows.clear();
  const auto& view = *view_.movieTv;
  if (view.services.empty()) return;
  const auto& t = text().movieTv;
  const auto* managed = MovieTvSection::current(*this);
  const double x = PageLayout::columnX(0);
  constexpr double full = 3 * PageLayout::kColumnW + 2 * kit::kSpace;
  const double w = managed ? std::round(full * .522) : full;
  const bool adding = view.servers.empty() || std::holds_alternative<MovieTvSettings::Add>(state.panel);
  Action back;
  std::string count;
  if (adding) {
    if (!view.servers.empty()) back = {text().back, "", MovieTvSection::back(*this, state.page)};
  } else {
    const auto connected = std::count_if(view.servers.begin(), view.servers.end(), [](const auto& server) {
      return std::holds_alternative<View::Connected>(server.connection);
    });
    count = MovieTvSettings::named(t.connectedCount, std::to_string(connected));
  }
  auto group = MovieTvSection::panel(*this, page, 0, x, w, adding ? t.addMediaServer : t.savedServers, back, count);
  if (adding) MovieTvSection::picker(*this, group, view.servers.empty());
  else MovieTvSection::list(*this, group, managed);
  const auto* error = std::get_if<MovieTvError>(&view.setup);
  if (view.saveFailed || (error && error->reason == MovieTvError::Reason::SaveFailed))
    group.status(Lamp::Failed, t.saveFailed, {{t.retrySave, "", command(MenuCommand::RetryMovieTvSave)}});
  if (managed) MovieTvSection::manage(*this, page, *managed, x + w + 20, full - w - 20);
}

void Menu::Impl::drawMovieTvSettings(cairo_t* cr) const {
  using Row = MovieTvSettings::ServerRow;
  const auto& shown = settingsPages_.movieTv.shown;
  const auto& pal = palette();
  cairo_save(cr);
  cairo_rectangle(cr, 0, list_.top, kBrowserWidth, list_.bottom - list_.top);
  cairo_clip(cr);
  cairo_translate(cr, 0, -pageScroll_);
  for (const auto& line : shown.rules) cairo_rectangle(cr, line.x, line.y, line.w, 1.5);
  setColor(cr, pal.rule);
  cairo_fill(cr);
  for (const auto& heading : shown.headings)
    drawText(cr, heading.text, heading.x, heading.y, heading.w, MovieTvSection::kHead,
             30, true, false, pal.text.r, pal.text.g, pal.text.b);
  for (const auto& row : shown.rows) {
    const bool picker = row.status == Row::Picker;
    const double height = picker ? MovieTvSection::kPicker : MovieTvSection::kSaved;
    if (row.selected) {
      roundedRect(cr, row.x + 16, row.y + 14, row.w - 32, height - 26, kit::kCorner);
      setColor(cr, pal.accentSoft);
      cairo_fill(cr);
    }
    const double cy = row.y + height / 2, x = row.x + 102;
    drawIcon(cr, serviceIcon(row.service), row.x + 60, cy, 50);
    drawText(cr, row.name, x, cy - 38, row.textWidth, 42, 28, true, false, pal.text.r, pal.text.g, pal.text.b);
    if (!picker) {
      const auto& lamp = row.status == Row::Online ? pal.ok : row.status == Row::Busy ? pal.gold :
                         row.status == Row::Failed ? pal.danger : pal.faint;
      cairo_arc(cr, x + 6, cy + 22, 6.5, 0, 2 * M_PI);
      setColor(cr, lamp);
      cairo_fill(cr);
    }
    const auto ink = row.status == Row::Failed ? pal.textDanger : row.status == Row::Online ? pal.text : pal.textDim;
    const double pad = picker ? 0 : 24;
    drawText(cr, row.detail, x + pad, cy + 3, row.textWidth - pad, 38, 24, false, false, ink.r, ink.g, ink.b);
  }
  cairo_restore(cr);
}
