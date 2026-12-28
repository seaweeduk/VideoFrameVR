// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv_settings.h"

#include "menu_movietv.h"
#include "menu_server_settings.h"
#include "server_http.h"
#include "stash_http.h"
#include "stream_provider.h"

#include <algorithm>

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
    case Reason::NoDetails: return t.noDetails;
    case Reason::DeleteDenied: return t.deleteDenied;
    case Reason::DeleteChanged: return t.deleteChanged;
    case Reason::DeleteUnknown: return t.deleteUnknown;
    case Reason::MultipleParts: return t.multipleParts;
    case Reason::PlaybackDenied: return t.playbackDenied;
    case Reason::DownloadDenied: return strings().offline.failedDenied;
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

const View::Server* Menu::Impl::MovieTvPages::selectSaved(MediaServersPage& page, const View& view,
                                                        const std::string& id) {
  for (const auto& server : view.servers) {
    if (server.id != id) continue;
    page.manage(id);
    return &server;
  }
  return nullptr;
}

struct Menu::Impl::MovieTvSection {
  using State = MovieTvSettings;

  static auto start(Impl& m, const std::string& service, bool again = false) {
    return [&m, service, again] {
      const auto* item = serviceFor(*m.view_.movieTv, service);
      return item ? MovieTvPages::Login::start(m, *item, again) : MenuCommand{};
    };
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

  static Button& select(Impl& m, GroupLayout& group, Dropdown list, const char* label, const std::string& value) {
    ServerSettings::beginRow(m, group);
    const auto first = m.buttons_.size();
    auto& b = group.select(label, value, [&m, list] {
      m.openList_.toggle(list);
      return MenuCommand{};
    }, m.openList_.is(list)).control();
    m.buttons_[first].x += kit::kSpaceTight;
    b.opens = list;
    b.fontSize = kit::kRowSize;
    const double right = b.x + b.w - ServerSettings::kInset;
    b.w = std::min(b.w - ServerSettings::kInset, m.textWidth(value, b.fontSize, false) + 76);
    b.x = right - b.w;
    b.h = ServerSettings::kButton;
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

  static void selectHint(GroupLayout& group, const char* text) {
    group.room(6);
    auto& hint = group.note(text, true).control();
    hint.x += kit::kSpaceTight;
    hint.w -= kit::kSpace;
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
    if (saved.quality == StreamQuality::Automatic) selectHint(group, t.movieTv.automaticHint);
    if (saved.capKbps > 0) {
      group.status(Lamp::None, std::string(t.automaticCap) + " · " + bitrate(saved.capKbps),
                   {{t.movieTv.clearCap, "", [id = server.id] { return setStream({id, StreamSetting::Cap{0}}); }}});
    }
    group.room(15);
  }

  static void skipping(Impl& m, GroupLayout& group, const View::Server& server) {
    const auto* connected = std::get_if<View::Connected>(&server.connection);
    auto row = [&](Dropdown list, const char* label, SkipMode mode, MenuCommand::Type type) {
      auto& opener = select(m, group, list, label, m.skipModeLabel(mode));
      if (list == Dropdown::SkipIntro && connected && connected->noSegmentProviders) {
        opener.disabled = true;
        if (opener.latched) {
          m.openList_.close();
          opener.latched = false;
        }
        selectHint(group, m.text().skipIntroProvider);
      } else {
        if (mode == SkipMode::Floating) opener.tooltip = m.text().skipFloatingHint;
        if (opener.latched) options(m, opener, m.skipModeOptions(mode, type, server.id));
      }
      group.room(15);
    };
    row(Dropdown::SkipIntro, m.text().skipIntro, server.skip.intro, MenuCommand::SetMovieTvSkipIntro);
    if (server.skip.creditsSeen)
      row(Dropdown::SkipCredits, m.text().skipCredits, server.skip.credits, MenuCommand::SetMovieTvSkipCredits);
  }

  static void confirm(Impl& m, GroupLayout& group, const std::string& id, bool downloads) {
    const auto& t = m.text().movieTv;
    ServerSettings::beginRow(m, group);
    group.note(downloads ? t.forgetDownloads : t.forgetHint, true, 6);
    auto cancel = [&m, id] {
      MovieTvPages::selectSaved(m.settingsPages_.servers, *m.view_.movieTv, id);
      m.dirty_ = true;
      return MenuCommand{};
    };
    auto forget = [&m, id](bool remove) {
      auto& state = m.settingsPages_.servers;
      if (!state.confirming(id)) return MenuCommand{};
      state.showList(state.page);
      return MenuCommand{MenuCommand::ForgetMovieTv, 0, id, remove ? 1 : 0};
    };
    std::vector<Action> actions{{m.text().cancel, "", cancel}};
    if (downloads) actions.push_back({t.keepCopies, "", [forget] { return forget(false); }});
    actions.push_back({downloads ? t.removeCopies : t.forget, "", [forget, downloads] { return forget(downloads); }});
    group.buttons(actions).control().danger = true;
    group.room(12);
  }
};

void Menu::Impl::MovieTvPages::serverChoices(Impl& m, std::vector<Tile>& choices) {
  const auto& t = m.text().movieTv;
  for (const auto& item : m.view_.movieTv->services) {
    const auto hint = item.abilities.discovery ? t.find : t.link;
    choices.push_back({serviceIcon(item.id), item.name, hint, "", false, MovieTvSection::start(m, item.id)});
  }
}

void Menu::Impl::MovieTvPages::savedRow(Impl& m, GroupLayout& group, const View::Server& server, bool selected) {
  const auto& t = m.text().movieTv;
  const auto& view = *m.view_.movieTv;
  const auto* service = serviceFor(view, server.service);
  const auto& connection = server.connection;
  auto message = movieTvConnectionText(connection);
  auto lamp = ServerLamp::Failed;
  std::vector<Action> actions;
  if (const auto* connected = std::get_if<View::Connected>(&connection)) {
    lamp = ServerLamp::Online;
    if (service && service->abilities.connectionModes) {
      const auto route = connected->route;
      if (route == MovieTvRoute::Relay)
        message = MovieTvSettings::named(t.relayRoute, std::to_string(service->abilities.relayKbps / 1000));
      else
        message += std::string(" · ") + (route == MovieTvRoute::Lan ? t.localRoute : t.remoteRoute);
      if (route != MovieTvRoute::Lan && !server.typed)
        actions.push_back({t.retry, t.retryLocal, send(MenuCommand::RetryMovieTv, server.id)});
    }
  } else if (std::holds_alternative<View::SignedOut>(connection)) {
    lamp = ServerLamp::Idle;
  } else if (std::holds_alternative<View::Probing>(connection)) {
    lamp = ServerLamp::Busy;
  } else if (std::holds_alternative<View::NeedsSignIn>(connection)) {
    if (service) actions.push_back(relink(m, server.id, service->abilities));
  } else {
    actions.push_back({t.retry, message, send(MenuCommand::RetryMovieTv, server.id)});
    if (const auto* away = std::get_if<View::Away>(&connection);
        away && away->error.reason == MovieTvError::Reason::Unreachable)
      message = t.offline;
  }
  const auto name = movieTvServerName(view, server);
  actions.push_back(ServerSettings::manage(m, server.id, name));
  ServerSettings::row(m, group, serviceIcon(server.service), name,
                      (service ? service->name : server.service) + " · " + message, lamp, selected, actions);
}

void Menu::Impl::MovieTvPages::manageServer(Impl& m, PageLayout& page, const View::Server& server) {
  const auto& t = m.text().movieTv;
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
    Login::focus(m, Form::Rename);
    return MenuCommand{};
  };
  const bool confirming = m.settingsPages_.servers.confirming(id);
  const auto name = movieTvServerName(view, server);
  auto group = ServerSettings::details(m, page, name, confirming ? Action{} : Action{t.rename, name, rename});
  if (confirming) return MovieTvSection::confirm(m, group, id, service && service->abilities.downloads);
  const bool enabled = !std::holds_alternative<View::SignedOut>(server.connection);
  ServerSettings::toggle(m, group, t.enabled, enabled, send(MenuCommand::ToggleMovieTv, id));
  if (std::holds_alternative<View::Away>(server.connection) || std::holds_alternative<View::TooOld>(server.connection))
    group.note(movieTvConnectionText(server.connection), true, 6);
  group.labelsFor({t.connections, m.text().defaultQuality, m.text().skipIntro, m.text().skipCredits});
  if (service && service->abilities.connectionModes) MovieTvSection::connections(m, group, server, service->abilities);
  if (service && service->abilities.streamQuality && server.preferences) MovieTvSection::quality(m, group, server);
  if (service && service->abilities.segments) MovieTvSection::skipping(m, group, server);

  std::vector<Action> actions;
  if (service && !std::holds_alternative<View::NeedsSignIn>(server.connection))
    actions.push_back({service->abilities.linkSite.empty() ? t.signInAgain : t.linkAgain, "",
                       MovieTvSection::start(m, server.service, true)});
  actions.push_back({t.clearPictures, t.clearHint, send(MenuCommand::ClearMovieTvPictures, id)});
  ServerSettings::actions(m, group, actions);
  ServerSettings::footer(m, group, id);
}
