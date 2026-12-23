// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_parts.h"

#include <algorithm>

namespace {

using Form = MovieTvSettings::Form;
using View = MovieTvView;
using Mode = MovieTvMode;
using Reason = MovieTvError::Reason;

constexpr size_t kPage = 4;
constexpr double kRow = 116, kCode = 120;

}  // namespace

class Menu::Impl::MovieTvPages::Login::Sheet {
 public:
  Sheet(Impl& menu, const MovieTvService& item)
      : m(menu), form(m.settingsPages_.movieTv.form), service(item), t(m.text().movieTv),
         setup(m.view_.movieTv->setup), box(m, 800) {}

  void layout();

 private:
  using Ink = DialogLayout::Ink;
  void title(const std::string& text);
  void row(const std::string& name, const std::string& detail, const Action& action,
           std::function<MenuCommand()> review = {});
  void buttons(std::vector<Button> items);
  void pager(size_t count);
  void nearby(const View::Nearby* found);
  void methods();
  void credentials();
  void code(const View::Code& code);
  void choices(const View::Choose& list);
  void review(const View::Choice& choice);
  void error(const MovieTvError& error);
  Button dismiss();
  Impl& m;
  Form& form;
  const MovieTvService& service;
  const MovieTvStrings& t;
  const View::Setup& setup;
  DialogLayout box;
};

auto Menu::Impl::MovieTvPages::Login::Sheet::dismiss() -> Button {
  return m.textButton(m.text().cancel, Icon::None, [&m = m] { return cancel(m); });
}

void Menu::Impl::MovieTvPages::Login::Sheet::title(const std::string& text) {
  box.title(text, serviceIcon(service.id), [&m = m] { return cancel(m); });
  box.room(10);
}

void Menu::Impl::MovieTvPages::Login::Sheet::row(const std::string& name, const std::string& detail,
                                                const Action& action, std::function<MenuCommand()> review) {
  auto b = box.besideButton(action.label.c_str(), action.action);
  b.selected = action.primary;
  b.disabled = action.disabled;
  b.tooltip = action.tooltip;
  box.room(kRow - DialogLayout::kLineGap, [&m = m, name, detail, b, review](double x, double y, double w) mutable {
    m.settingsPages_.movieTv.shown.dialogRows.push_back(y);
    b.popup = true;
    b.panel = kBrowser;
    b.w = std::min(b.w, w / 2);
    b.x = x + w - b.w;
    b.y = y + (kRow - b.h) / 2;
    // A local offer can also have remote routes. Its name opens the
    // connection choices; Connect itself always stays local.
    if (review) {
      auto target = m.textButton("", Icon::None, review);
      target.panel = kBrowser;
      target.popup = target.bare = true;
      target.tooltip = m.text().movieTv.connections;
      target.x = x;
      target.y = y + kit::kSpaceTight;
      target.h = kRow - 2 * kit::kSpaceTight;
      target.w = b.x - x - kit::kSpace;
      target.radius = kit::kCorner;
      m.buttons_.push_back(std::move(target));
    }
    const double left = x + 74, width = b.x - left - kit::kSpace;
    m.addLabel(left, y + (detail.empty() ? 38 : 18), width, 40, name, 28).popup = true;
    if (!detail.empty()) m.addLabel(left, y + 60, width, 36, detail, 24, true).popup = true;
    m.buttons_.push_back(std::move(b));
  });
}

void Menu::Impl::MovieTvPages::Login::Sheet::buttons(std::vector<Button> items) {
  box.room(kit::kDialogButtonH, [&m = m, items = std::move(items)](double x, double y, double w) mutable {
    const double step = (w + kit::kSpaceTight) / items.size();
    for (auto& b : items) {
      b.panel = kBrowser;
      b.popup = b.raised = true;
      b.w = step - kit::kSpaceTight;
      b.x = x;
      b.y = y;
      x += step;
      m.buttons_.push_back(std::move(b));
    }
  });
}

void Menu::Impl::MovieTvPages::Login::Sheet::pager(size_t count) {
  if (count <= kPage) return;
  auto turn = [&form = form](size_t first) {
    return [&form, first] {
      form.first = first;
      return MenuCommand{};
    };
  };
  auto prev = box.besideButton(m.text().back, turn(form.first ? form.first - kPage : 0));
  auto next = box.besideButton(t.moreServers, turn(form.first + kPage));
  prev.disabled = !form.first;
  next.disabled = form.first + kPage >= count;
  buttons({prev, next});
}

void Menu::Impl::MovieTvPages::Login::Sheet::nearby(const View::Nearby* found) {
  title(MovieTvSettings::named(t.nearbyTitle, service.name));
  const bool linking = !service.abilities.linkSite.empty();
  if (!found) {
    if (const auto* failure = std::get_if<MovieTvError>(&setup)) box.line(movieTvErrorText(*failure), Ink::Warn);
    else box.line(m.text().network.looking);
  } else {
    const auto& choices = found->choices;
    if (choices.empty()) box.line(m.text().network.none);
    if (form.first >= choices.size()) form.first = 0;
    for (size_t i = form.first; i < std::min(choices.size(), form.first + kPage); ++i) {
      const auto& server = choices[i];
      row(server.name, server.address, {m.text().network.connect, server.name,
          [&m = m, server, linking] { return linking ? link(m, server.id) : check(m, server); }});
    }
    pager(choices.size());
  }
  if (found || std::holds_alternative<MovieTvError>(setup)) {
    auto search = box.besideButton(t.searchAgain, [&m = m] { return find(m); });
    search.bare = true;
    if (linking) buttons({search});
    else box.button(std::move(search));
  }
  box.button(m.textButton(service.abilities.addressToken ? t.manual : t.manualAddress, Icon::None,
                          [&m = m] { return typeAddress(m); }));
  if (linking) box.button(m.textButton(t.link, Icon::None, [&m = m] { return link(m); }, true));
}

void Menu::Impl::MovieTvPages::Login::Sheet::methods() {
  title(form.checked.name);
  row(t.quickConnect, t.approveElsewhere, {t.getCode, "", [&m = m] { return submit(m, true); }, false, true});
  row(t.passwordMethod, t.signInHere, {t.usePassword, "", [&m = m] {
    focus(m, m.settingsPages_.movieTv.form.username.empty() ? Form::Username : Form::Password);
    return MenuCommand{};
  }});
  box.button(m.textButton(m.text().back, Icon::None, [&m = m] { return back(m); }));
}

// Hide on the keyboard keeps both fields and the checked target. Clicking a
// field returns to the keyboard panel; Back returns to the method or address.
void Menu::Impl::MovieTvPages::Login::Sheet::credentials() {
  const auto& network = m.text().network;
  title(MovieTvSettings::named(network.signInTitle, form.checked.name));
  box.line(t.passwordHint);
  if (!form.relink.empty()) box.line(form.address);
  for (auto step : {Form::Username, Form::Password}) {
    box.room(116, [&m = m, step](double x, double y, double w) {
      const auto& form = m.settingsPages_.movieTv.form;
      const bool user = step == Form::Username;
      m.addLabel(x, y + 8, w, 36, m.text().network.fields[user ? 1 : 2], kit::kRowSize).popup = true;
      Field field;
      field.text = user ? form.username : form.masked();
      field.action = [&m, step] { focus(m, step); return MenuCommand{}; };
      const auto index = m.addField(x, y + 50, w, field);
      auto& b = m.buttons_[index];
      b.h = 62;
      b.popup = b.raised = true;
    });
  }
  box.button(m.textButton(m.text().back, Icon::None, [&m = m] { return back(m); }));
  auto login = m.textButton(network.signIn, Icon::None, [&m = m] { return submit(m); }, true);
  login.disabled = !form.canSignIn();
  box.button(std::move(login));
}

void Menu::Impl::MovieTvPages::Login::Sheet::code(const View::Code& code) {
  const bool quick = code.where == View::Code::Where::QuickConnect;
  title(quick ? t.quickConnect : MovieTvSettings::named(t.linkTitle, service.name));
  if (quick) box.line(form.checked.name.empty() ? t.quickConnectHint : MovieTvSettings::named(t.quickPrompt, form.checked.name));
  else box.line(t.linkPrompt);
  box.room((quick ? 18 : 88) + kCode + 58, [&m = m, quick](double, double y, double) {
    m.settingsPages_.movieTv.shown.codeTop = y + (quick ? 18 : 88);
  });
  if (quick || (service.abilities.addressToken && form.server.empty())) {
    auto alternate = m.textButton(quick ? t.usePassword : t.useToken, Icon::None, [&m = m, quick] {
      return quick ? retryPassword(m) : typeAddress(m);
    });
    alternate.bare = true;
    box.button(std::move(alternate));
  } else box.button(dismiss());
}

void Menu::Impl::MovieTvPages::Login::Sheet::choices(const View::Choose& list) {
  const auto& servers = list.servers;
  if (form.step == Form::Review) {
    for (size_t i = 0; i < servers.size(); ++i) {
      if (servers[i].id != form.choice) continue;
      form.first = i / kPage * kPage;
      return review(servers[i]);
    }
    focus(m, Form::Choosing);
  }
  title(MovieTvSettings::named(t.chooseTitle, service.name));
  if (servers.empty()) box.line(t.noServers, Ink::Warn);
  if (form.first >= servers.size()) form.first = 0;
  for (size_t i = form.first; i < std::min(servers.size(), form.first + kPage); ++i) {
    const auto& server = servers[i];
    const bool local = server.minimum == Mode::Local;
    const bool direct = local && !server.shared && form.server.empty();
    std::string detail = server.shared ? std::string(t.shared) + " · " : "";
    if (server.unreachable) detail += m.text().network.offline;
    else detail += local ? t.localRoute : server.minimum == Mode::Relay ? t.directRelay : t.remoteAccess;
    const auto same = [&](const auto& s) { return s.name == server.name && s.shared == server.shared; };
    std::string name = server.name;
    if (std::count_if(servers.begin(), servers.end(), same) > 1)
      name = std::to_string(std::count_if(servers.begin(), servers.begin() + i + 1, same)) + " · " + name;
    auto review = [&m = m, id = server.id, mode = server.mode] {
      auto& form = m.settingsPages_.movieTv.form;
      form.choice = id;
      if (form.server.empty()) form.mode = mode;
      focus(m, Form::Review);
      return MenuCommand{};
    };
    if (direct) {
      auto connect = [id = server.id, mode = server.mode] {
        return MenuCommand{MenuCommand::ChooseMovieTv, 0, id, static_cast<int>(mode)};
      };
      row(name, detail, {m.text().network.connect, name, connect, false, true}, review);
    } else row(name, detail, {t.review, name, review});
  }
  pager(servers.size());
  box.button(dismiss());
}

void Menu::Impl::MovieTvPages::Login::Sheet::review(const View::Choice& choice) {
  title(choice.name);
  if (choice.shared) box.line(t.shared, Ink::Strong);
  if (choice.unreachable) box.line(t.away, Ink::Warn, 5);
  box.line(t.connections, Ink::Strong);
  if (!form.server.empty()) {
    // Relinking is restricted to the saved server and its connection policy.
    box.line(MovieTvSettings::modeName(form.mode));
  } else {
    std::vector<Button> modes;
    for (Mode mode : {Mode::Local, Mode::Direct, Mode::Relay}) {
      if (mode == Mode::Relay && !service.abilities.relayKbps) continue;
      auto b = box.besideButton(MovieTvSettings::modeName(mode), [&form = form, mode] {
        form.mode = mode;
        return MenuCommand{};
      });
      b.selected = mode == form.mode;
      b.tooltip = b.label;
      modes.push_back(std::move(b));
    }
    buttons(std::move(modes));
  }
  const bool blocked = choice.minimum > form.mode;
  if (blocked) {
    box.line(MovieTvSettings::named(t.requiresMode, MovieTvSettings::modeName(choice.minimum)), Ink::Warn);
  } else if (form.mode == Mode::Local) {
    box.line(t.localHint);
  } else {
    if (form.mode == Mode::Relay) {
      const auto mbps = std::to_string(service.abilities.relayKbps / 1000);
      box.line(MovieTvSettings::named(t.relayFallback, mbps), Ink::Strong);
    } else if (form.server.empty()) {
      box.line(t.directHint, Ink::Strong);
    }
    box.line(t.remotePlayback);
    if (choice.shared) box.line(t.sharedPass);
  }
  box.button(m.textButton(m.text().back, Icon::None, [&m = m] {
    focus(m, Form::Choosing);
    return MenuCommand{};
  }));
  auto connect = m.textButton(m.text().network.connect, Icon::None, [id = choice.id, mode = form.mode] {
    return MenuCommand{MenuCommand::ChooseMovieTv, 0, id, static_cast<int>(mode)};
  }, true);
  connect.disabled = blocked;
  box.button(std::move(connect));
}

void Menu::Impl::MovieTvPages::Login::Sheet::error(const MovieTvError& error) {
  const bool quick = form.step == Form::QuickConnect;
  title(quick ? t.quickConnect : service.name);
  auto message = movieTvErrorText(error);
  if (error.reason == Reason::Refused && (quick || form.step == Form::SigningIn))
    message = quick ? t.quickConnectFailed : m.text().network.wrongLogin;
  box.line(message, Ink::Warn, 5);
  if (challenged(m, error)) {
    box.line(t.risk, Ink::Strong, 5);
    box.button(m.textButton(m.text().network.dontConnect, Icon::None, [&m = m] { return cancel(m); }, true));
    auto accept = m.textButton(m.text().stashSetup.connectUnverified, Icon::None,
                               [&m = m, suggestion = form.suggestion, host = error.detail] {
      return m.settingsPages_.movieTv.form.step == Form::Submitted ? submitToken(m, host) : check(m, suggestion, host);
    });
    accept.danger = true;
    box.button(std::move(accept));
    return;
  }
  box.button(dismiss());
  if (error.reason == Reason::SaveFailed) {
    box.button(m.textButton(t.retrySave, Icon::None, command(MenuCommand::RetryMovieTvSave), true));
    return;
  }
  if (form.step == Form::Submitted && error.reason != Reason::UseLink) {
    box.button(m.textButton(m.text().back, Icon::None, [&m = m] {
      focus(m, Form::Token);
      return MenuCommand{};
    }));
  } else if (quick || form.step == Form::SigningIn || form.step == Form::Checking) {
    if (form.step != Form::Checking) {
      box.button(m.textButton(quick ? t.usePassword : m.text().network.tryAgain, Icon::None,
                              [&m = m] { return retryPassword(m); }, true));
    }
    // First-run setup's Cancel already returns to the page listing what was found.
    if (!form.discovered() || !m.setupShown())
      box.button(m.textButton(form.discovered() ? t.searchAgain : t.enterAddress, Icon::None,
                              [&m = m] { return back(m); }));
  } else {
    if (service.abilities.addressToken && form.server.empty() && error.reason != Reason::UseLink)
      box.button(m.textButton(t.useToken, Icon::None, [&m = m] { return typeAddress(m); }));
    box.button(m.textButton(t.link, Icon::None, [&m = m, id = form.server] {
      if (!id.empty()) return MenuCommand{MenuCommand::RelinkMovieTv, 0, id};
      return link(m);
    }, true));
  }
}

void Menu::Impl::MovieTvPages::Login::Sheet::layout() {
  if (form.step == Form::Finding) return nearby(std::get_if<View::Nearby>(&setup));
  if (const auto* failure = std::get_if<MovieTvError>(&setup)) return error(*failure);
  if (form.step == Form::SigningIn && std::holds_alternative<View::Nearby>(setup))
    return error(MovieTvError{Reason::Refused});
  if (const auto* prompt = std::get_if<View::Code>(&setup)) return code(*prompt);
  if (const auto* list = std::get_if<View::Choose>(&setup)) return choices(*list);
  if (form.step == Form::Method) return methods();
  if (form.step == Form::Username || form.step == Form::Password) return credentials();
  title(form.step == Form::QuickConnect ? t.quickConnect : service.name);
  box.line(form.step == Form::SigningIn ? m.text().network.signingIn : t.connecting);
  if (form.step == Form::Linking && service.abilities.addressToken && form.server.empty())
    box.button(m.textButton(t.useToken, Icon::None, [&m = m] { return typeAddress(m); }));
  box.button(dismiss());
}

// Copies are asked about only when this device holds some of the server's.
void Menu::Impl::MovieTvPages::Login::confirmForget(Impl& m) {
  const auto& view = *m.view_.movieTv;
  const auto id = m.settingsPages_.movieTv.form.server;
  const auto server = std::find_if(view.servers.begin(), view.servers.end(), [&](const auto& s) { return s.id == id; });
  if (server == view.servers.end()) return close(m);
  const auto& t = m.text().movieTv;
  const auto held = [&](const auto& copy) { return copy.movie && copy.movie->server == id; };
  const bool copies = m.offline_ && std::any_of(m.offline_->downloads().begin(), m.offline_->downloads().end(), held);
  auto forget = [&m, id](bool remove) {
    return [&m, id, remove] {
      close(m);
      return MenuCommand{MenuCommand::ForgetMovieTv, 0, id, remove ? 1 : 0};
    };
  };
  DialogLayout box(m, 800);
  box.title(MovieTvSettings::named(m.text().network.forgetTitle, movieTvServerName(view, *server)),
            serviceIcon(server->service), [&m] { return cancel(m); });
  box.line(copies ? t.forgetDownloads : t.forgetHint, DialogLayout::Ink::Dim, 6);
  box.button(m.textButton(m.text().cancel, Icon::None, [&m] { return cancel(m); }));
  if (copies) box.button(m.textButton(t.keepCopies, Icon::None, forget(false)));
  auto confirm = m.textButton(copies ? t.removeCopies : t.forget, Icon::None, forget(copies));
  confirm.danger = true;
  box.button(std::move(confirm));
}

void Menu::Impl::MovieTvPages::Login::dialog(Impl& m) {
  auto& shown = m.settingsPages_.movieTv.shown;
  shown.dialogRows.clear();
  shown.codeTop = 0;
  if (m.settingsPages_.movieTv.form.step == Form::Forget) return confirmForget(m);
  if (m.settingsPages_.movieTv.form.step == Form::External) {
    const auto& t = m.text().movieTv;
    DialogLayout box(m, DialogLayout::kNarrow);
    box.title(t.mediaServers);
    const auto* failure = std::get_if<MovieTvError>(&m.view_.movieTv->setup);
    box.line(failure ? movieTvErrorText(*failure) : t.connecting);
    box.button(m.textButton(m.text().cancel, Icon::None, [&m] { return cancel(m); }));
    if (failure && failure->reason == Reason::SaveFailed)
      box.button(m.textButton(t.retrySave, Icon::None, command(MenuCommand::RetryMovieTvSave), true));
    return;
  }
  if (const auto* item = service(m)) Sheet(m, *item).layout();
  else close(m);
}

void Menu::Impl::MovieTvPages::Login::drawDialog(const Impl& m, cairo_t* cr) {
  const auto& form = m.settingsPages_.movieTv.form;
  const auto& d = m.dialogShown_;
  const auto& shown = m.settingsPages_.movieTv.shown;
  const auto& p = m.palette();
  const double x = d.x + DialogLayout::kPad, w = d.w - 2 * DialogLayout::kPad;
  for (size_t i = 0; i < shown.dialogRows.size(); ++i) {
    const double y = shown.dialogRows[i];
    cairo_rectangle(cr, x, y, w, 1.5);
    cairo_set_source_rgba(cr, 1, 1, 1, .08);
    cairo_fill(cr);
    const bool choice = form.step == Form::Choosing;
    const Icon icon = choice ? serviceIcon(m.settingsPages_.movieTv.service) :
                      form.step == Form::Method ? (i ? Icon::Settings : Icon::Play) : Icon::Storage;
    m.drawIcon(cr, icon, x + 26, y + kRow / 2, choice ? 52 : 28, p.textDim.r, p.textDim.g, p.textDim.b);
  }
  const auto* prompt = std::get_if<View::Code>(&m.view_.movieTv->setup);
  if (!prompt || !shown.codeTop) return;
  const double y = shown.codeTop;
  if (prompt->where == View::Code::Where::LinkSite) {
    const auto* item = service(m);
    if (!item) return;
    m.drawText(cr, item->abilities.linkSite, x, y - 78, w, 70, 34, false, true, p.text.r, p.text.g, p.text.b);
  }
  m.drawFinish(cr, Finish::Sunk, x, y, w, kCode, 18);
  std::string code = prompt->code;
  if (code.size() == 6 && code.find_first_not_of("0123456789") == std::string::npos) code.insert(3, " ");
  m.drawText(cr, code, x, y, w, kCode, 56, true, true, p.text.r, p.text.g, p.text.b);
  m.drawText(cr, m.text().movieTv.waitingApproval, x, y + kCode, w, 58, 24, false, true,
             p.textDim.r, p.textDim.g, p.textDim.b);
}
