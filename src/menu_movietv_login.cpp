// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_parts.h"

#include <algorithm>

namespace {

using Form = MovieTvSettings::Form;
using View = MovieTvView;
using Method = MovieTvLogin;

MenuCommand loginCommand(MenuCommand::Type type, Method login, MovieTvMode mode = MovieTvMode::Local) {
  MenuCommand command{type};
  command.login = std::make_shared<const Method>(std::move(login));
  command.option = static_cast<int>(mode);
  return command;
}

}  // namespace

const MovieTvService* Menu::Impl::MovieTvPages::Login::service(const Impl& m) {
  for (const auto& item : m.view_.movieTv->services)
    if (item.id == m.settingsPages_.movieTv.service) return &item;
  return nullptr;
}

// Text entry uses Settings' keyboard. All other steps leave the server list
// underneath a modal dialog, including while waiting for a network reply.
void Menu::Impl::MovieTvPages::Login::focus(Impl& m, Form::Step step) {
  m.settingsPages_.movieTv.form.step = step;
  m.cursor_ = {};
  m.editing_ = step == Form::Address || step == Form::Token || step == Form::Username ||
               step == Form::Password || step == Form::Rename;
  m.settingsPages_.panel = m.editing_ ? SettingsPanel::MovieTvLogin : SettingsPanel::Sections;
  if (m.editing_ || step == Form::Idle) {
    if (m.dialog_ == Dialog::MovieTv) m.closeDialog();
  } else if (m.dialog_ == Dialog::None) {
    m.openDialog(Dialog::MovieTv, "");
  }
  m.pageScroll_ = 0;
  m.dirty_ = true;
}

void Menu::Impl::MovieTvPages::Login::close(Impl& m) {
  m.settingsPages_.movieTv.form = {};
  focus(m, Form::Idle);
}

// Renaming and forgetting a saved server start no sign-in to cancel.
MenuCommand Menu::Impl::MovieTvPages::Login::cancel(Impl& m) {
  const auto step = m.settingsPages_.movieTv.form.step;
  close(m);
  return step == Form::Rename || step == Form::Forget ? MenuCommand{} : MenuCommand{MenuCommand::CancelMovieTv};
}

void Menu::Impl::MovieTvPages::Login::begin(Impl& m, const MovieTvService& item) {
  auto& state = m.settingsPages_.movieTv;
  state.service = item.id;
  state.shownAdded.reset();
  state.form = {};
}

MenuCommand Menu::Impl::MovieTvPages::Login::start(Impl& m, const MovieTvService& item, bool again) {
  const auto& can = item.abilities;
  if (!can.discovery || (again && !can.linkSite.empty())) return manual(m, item);
  begin(m, item);
  return find(m);
}

MenuCommand Menu::Impl::MovieTvPages::Login::manual(Impl& m, const MovieTvService& item) {
  begin(m, item);
  return item.abilities.linkSite.empty() ? typeAddress(m) : link(m);
}

MenuCommand Menu::Impl::MovieTvPages::Login::nearby(Impl& m, const MovieTvService& item,
                                                   const View::Nearby::Suggestion& found) {
  begin(m, item);
  return item.abilities.linkSite.empty() ? check(m, found) : link(m, found.id);
}

MenuCommand Menu::Impl::MovieTvPages::Login::forget(Impl& m, const std::string& server) {
  auto& form = m.settingsPages_.movieTv.form;
  form = {};
  form.server = server;
  focus(m, Form::Forget);
  return {};
}

MenuCommand Menu::Impl::MovieTvPages::Login::link(Impl& m, const std::string& nearby) {
  auto& state = m.settingsPages_.movieTv;
  state.form = {};
  focus(m, Form::Linking);
  return loginCommand(MenuCommand::SignInMovieTv, {state.service, Method::Link{nearby}});
}

void Menu::Impl::MovieTvPages::Login::syncRelink(Impl& m, const View& view) {
  auto& state = m.settingsPages_.movieTv;
  auto& form = state.form;
  if (!view.relink) {
    if (!form.relink.empty()) close(m);
    return;
  }
  const auto& target = *view.relink;
  if (target.form ? form.relink == target.form->id : form.server == target.id) return;
  const auto* server = selectSaved(m.settingsPages_.servers, view, target.id);
  if (!server) return;
  state.service = server->service;
  state.shownAdded.reset();
  form = {};
  form.server = server->id;
  form.mode = server->mode;
  if (!target.form) return focus(m, Form::Linking);
  form.relink = target.form->id;
  form.address = target.form->address;
  focus(m, std::holds_alternative<View::EditingAddress>(view.setup) ? Form::Address : Form::Checking);
}

void Menu::Impl::MovieTvPages::Login::sync(Impl& m, const View& view) {
  auto& state = m.settingsPages_.movieTv;
  const auto* added = std::get_if<View::Added>(&view.setup);
  if (!added) state.shownAdded.reset();
  const auto panel = m.settingsPages_.panel;
  const auto* managed = m.settingsPages_.servers.managed();
  // A completed sign-in stays in the view until cancelled. A library shortcut
  // or its editor can already have selected a different server.
  if ((panel != SettingsPanel::Sections && panel != SettingsPanel::MovieTvLogin) ||
      (panel == SettingsPanel::Sections && m.dialog_ != Dialog::None && m.dialog_ != Dialog::MovieTv) ||
      (added && managed && std::holds_alternative<ServerKind>(managed->id) && state.form.step == Form::Idle)) {
    if (added) state.shownAdded = added->id;
    return;
  }
  auto& form = state.form;
  if (form.step == Form::Rename || form.step == Form::Forget) {
    if (std::none_of(view.servers.begin(), view.servers.end(), [&](const auto& s) { return s.id == form.server; }))
      close(m);
    return;
  }
  const auto& setup = view.setup;
  syncRelink(m, view);
  if (added) {
    if (form.step != Form::Idle) close(m);
    if (state.shownAdded != added->id && selectSaved(m.settingsPages_.servers, view, added->id)) {
      state.shownAdded = added->id;
      m.openList_.close();
      m.pageScroll_ = 0;
      m.dirty_ = true;
    }
    return;
  }
  // An external request has no visible service until its first result.
  if (form.step == Form::Idle && (std::holds_alternative<View::Linking>(setup) ||
                                 std::holds_alternative<MovieTvError>(setup)))
    focus(m, Form::External);
  if (const auto* checked = std::get_if<View::Checked>(&setup)) {
    if (form.checked.id != checked->id) {
      if (form.step != Form::Checking || state.service != checked->service) form = {};
      state.service = checked->service;
      form.checked = *checked;
      if (view.relink && view.relink->form) {
        form.address = view.relink->form->address;
        if (form.username.empty()) form.username = checked->loginName;
      }
      if (checked->quickConnect && !form.preferPassword) focus(m, Form::Method);
      else focus(m, form.username.empty() ? Form::Username : Form::Password);
    }
  } else if (const auto* nearby = std::get_if<View::Nearby>(&setup)) {
    // After a rejected password the owner returns the original discovery
    // choice alone, so it can be checked again without another search.
    if (nearby->service != state.service || (form.step != Form::Finding && form.step != Form::SigningIn)) {
      state.service = nearby->service;
      form = {};
      focus(m, Form::Finding);
    }
  } else if (const auto* code = std::get_if<View::Code>(&setup);
             code || std::holds_alternative<View::Choose>(setup)) {
    const bool quick = code && code->where == View::Code::Where::QuickConnect;
    if ((quick && form.step != Form::QuickConnect) ||
        (!quick && form.step != Form::Linking && form.step != Form::Choosing && form.step != Form::Review)) {
      // A link can also start outside Settings.
      const auto item = std::find_if(view.services.begin(), view.services.end(), [quick](const auto& s) {
        return quick ? s.abilities.quickConnect : !s.abilities.linkSite.empty();
      });
      if (item == view.services.end()) return close(m);
      state.service = item->id;
      form = {};
      focus(m, quick ? Form::QuickConnect : Form::Linking);
    }
    if (!code && form.step != Form::Choosing && form.step != Form::Review) {
      const auto& list = std::get<View::Choose>(setup);
      if (form.server.empty() && !list.preferred.empty()) {
        form.choice = list.preferred;
        for (const auto& server : list.servers)
          if (server.id == list.preferred) form.mode = server.mode;
        focus(m, Form::Review);
      } else focus(m, Form::Choosing);
    }
  } else if (std::holds_alternative<View::Idle>(setup) && form.step != Form::Idle &&
             form.step != Form::Address && form.step != Form::Token) {
    return close(m);
  }
  if (form.step == Form::Idle) return;
  if (form.step != Form::External && !service(m)) return close(m);
  if (m.settingsPages_.panel == SettingsPanel::Sections && m.dialog_ == Dialog::None)
    m.openDialog(Dialog::MovieTv, "");
}

MenuCommand Menu::Impl::MovieTvPages::Login::typeAddress(Impl& m) {
  auto& form = m.settingsPages_.movieTv.form;
  form.suggestion = {};
  form.checked = {};
  form.secret.clear();
  form.username.clear();
  form.preferPassword = false;
  focus(m, Form::Address);
  if (form.relink.empty()) return {MenuCommand::CancelMovieTv};
  return loginCommand(MenuCommand::CheckMovieTv,
                      {m.settingsPages_.movieTv.service, Method::Check{Method::Saved{form.relink}, {}}});
}

MenuCommand Menu::Impl::MovieTvPages::Login::find(Impl& m, bool password) {
  auto& state = m.settingsPages_.movieTv;
  state.form = {};
  state.form.preferPassword = password;
  focus(m, Form::Finding);
  return loginCommand(MenuCommand::DiscoverMovieTv, {state.service, Method::Discover{}});
}

MenuCommand Menu::Impl::MovieTvPages::Login::back(Impl& m) {
  auto& form = m.settingsPages_.movieTv.form;
  if ((form.step == Form::Password || form.step == Form::Username) && form.checked.quickConnect) {
    form.secret.clear();
    focus(m, Form::Method);
    return {};
  }
  if (!form.discovered()) return typeAddress(m);
  // First-run setup's page already lists what was found.
  return m.setupShown() ? cancel(m) : find(m);
}

// The exception belongs to this single failed check. Editing a field,
// changing target or re-entering the form discards it.
bool Menu::Impl::MovieTvPages::Login::challenged(const Impl& m, const MovieTvError& error) {
  const auto& form = m.settingsPages_.movieTv.form;
  return (form.step == Form::Checking || form.step == Form::Submitted) &&
         error.reason == MovieTvError::Reason::Certificate && !error.detail.empty() &&
         (form.discovered() || form.matchesTypedHost(error.detail));
}

MenuCommand Menu::Impl::MovieTvPages::Login::check(Impl& m, View::Nearby::Suggestion suggestion,
                                                  const std::string& host) {
  auto& state = m.settingsPages_.movieTv;
  auto& form = state.form;
  if (!host.empty()) {
    const auto* error = std::get_if<MovieTvError>(&m.view_.movieTv->setup);
    if (!error || !challenged(m, *error) || error->detail != host || form.suggestion.id != suggestion.id) return {};
  }
  Method::Check target{Method::Address{form.address}, host};
  if (!form.relink.empty()) target.target = Method::Saved{form.relink, form.address};
  else if (!suggestion.id.empty()) target.target = Method::Nearby{suggestion.id};
  auto command = loginCommand(MenuCommand::CheckMovieTv, {state.service, std::move(target)});
  if (!commandInRange(command)) return typeAddress(m);
  form.suggestion = std::move(suggestion);
  form.checked = {};
  form.secret.clear();
  focus(m, Form::Checking);
  return command;
}

MenuCommand Menu::Impl::MovieTvPages::Login::retryPassword(Impl& m) {
  auto& form = m.settingsPages_.movieTv.form;
  form.preferPassword = true;
  if (!form.discovered()) return form.canConnect() ? check(m) : find(m, true);
  const auto* retry = std::get_if<View::Nearby>(&m.view_.movieTv->setup);
  if (retry && retry->choices.size() == 1 && retry->choices.front().id == form.suggestion.id)
    return check(m, form.suggestion);
  // Quick Connect consumes the checked ID. Never turn a discovery label
  // or display address into a login target. First-run setup's own search
  // still holds the suggestion.
  return m.setupShown() ? check(m, form.suggestion) : find(m, true);
}

MenuCommand Menu::Impl::MovieTvPages::Login::submit(Impl& m, bool quick) {
  auto& state = m.settingsPages_.movieTv;
  auto& form = state.form;
  const auto* checked = std::get_if<View::Checked>(&m.view_.movieTv->setup);
  if (!checked || checked->service != state.service || checked->id != form.checked.id ||
      (quick && !checked->quickConnect)) return {};
  Method::At at{Method::Checked{checked->id}, Method::QuickConnect{}};
  if (!quick) at.credentials = Method::Password{form.username, form.secret};
  auto command = loginCommand(MenuCommand::SignInMovieTv, {state.service, std::move(at)});
  if (!commandInRange(command)) {
    focus(m, Form::Username);
    return {};
  }
  form.secret.clear();
  focus(m, quick ? Form::QuickConnect : Form::SigningIn);
  return command;
}

MenuCommand Menu::Impl::MovieTvPages::Login::submitToken(Impl& m, const std::string& host) {
  auto& state = m.settingsPages_.movieTv;
  auto& form = state.form;
  if (!host.empty()) {
    const auto* error = std::get_if<MovieTvError>(&m.view_.movieTv->setup);
    if (!error || !challenged(m, *error) || error->detail != host) return {};
  }
  auto command = loginCommand(MenuCommand::SignInMovieTv,
                              {state.service, Method::Token{form.address, form.secret, host}}, form.mode);
  if (!commandInRange(command)) {
    focus(m, form.canConnect() ? Form::Token : Form::Address);
    return {};
  }
  focus(m, Form::Submitted);
  return command;
}

MenuCommand Menu::Impl::MovieTvPages::Login::done(Impl& m) {
  const auto& form = m.settingsPages_.movieTv.form;
  if (form.step == Form::Rename) {
    MenuCommand command{MenuCommand::RenameMovieTv, 0, form.server};
    command.movieTvAlias = std::make_shared<const std::string>(form.alias);
    close(m);
    return command;
  }
  if (form.step == Form::Address) {
    const auto* item = service(m);
    if (!item) return cancel(m);
    if (item->abilities.addressPassword) return check(m);
    focus(m, Form::Token);
  } else if (form.step == Form::Username) {
    focus(m, Form::Password);
  } else if (form.step == Form::Password) {
    return submit(m);
  } else if (form.step == Form::Token) {
    return submitToken(m);
  }
  return {};
}

const Menu::Impl::PageText Menu::Impl::kMovieTvText{
    [](const Impl& m) -> const std::string& { return m.settingsPages_.movieTv.form.field(); },
    [](Impl& m, const std::string& text) {
      auto& form = m.settingsPages_.movieTv.form;
      const bool connect = form.canConnect(), signIn = form.canSignIn(), link = form.canLink();
      switch (form.step) {
        case Form::Rename: if (parseMovieTvAlias(text)) form.alias = text; break;
        case Form::Address: if (text.size() <= 4096) form.address = text; break;
        case Form::Username: if (text.size() <= 1024) form.username = text; break;
        case Form::Password:
        case Form::Token: if (text.size() <= 8192) form.secret = text; break;
        default: return;
      }
      if (connect != form.canConnect() || signIn != form.canSignIn() || link != form.canLink()) m.dirty_ = true;
      else m.typedChanged();
    },
    MovieTvPages::Login::done,
    [](Impl& m) {
      m.editing_ = false;
      const auto step = m.settingsPages_.movieTv.form.step;
      // In setup the form stays as it is.
      if (!m.setupShown() && (step == Form::Username || step == Form::Password))
        m.settingsPages_.panel = SettingsPanel::Sections;
      m.dirty_ = true;
    }};

void Menu::Impl::layoutMovieTvLogin() { MovieTvPages::Login::layout(*this); }

void Menu::Impl::MovieTvPages::Login::layout(Impl& m) {
  auto& form = m.settingsPages_.movieTv.form;
  const auto& t = m.text().movieTv;
  const auto& network = m.text().network;
  const auto& view = *m.view_.movieTv;
  const bool rename = form.step == Form::Rename;
  const bool credentials = form.step == Form::Username || form.step == Form::Password;
  const auto* item = service(m);
  const bool token = !rename && item && item->abilities.addressToken;
  const auto server = std::find_if(view.servers.begin(), view.servers.end(),
                                   [&](const auto& s) { return s.id == form.server; });
  std::string title = token ? t.manual : t.enterAddress;
  if (rename) title = MovieTvSettings::named(m.text().places.renameTitle, movieTvServerName(view, *server));
  if (credentials) title = MovieTvSettings::named(network.signInTitle, form.checked.name);
  PageLayout page(m, m.text().settings, item && !rename ? item->name : t.mediaServers);
  const double width = token ? 2 * PageLayout::kColumnW + kit::kSpace : 800;
  auto group = page.groupAt(0, kPageCenterX - width / 2, PageLayout::kTop, width, title);
  m.groups_.back().icon = serviceIcon(rename ? server->service : item->id);
  auto field = [&](Form::Step step, const char* label, const std::string& text, const std::string& example = {}) {
    if (*label) {
      const auto box = group.room(34);
      m.addLabel(box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace, box.h, label, kit::kRowSize);
    }
    Field f;
    f.text = text;
    f.example = example;
    f.typing = m.editing_ && step == form.step;
    f.action = [&m, step] { focus(m, step); return MenuCommand{}; };
    auto& b = group.field("", f).control();
    b.x += kit::kSpace;
    b.w -= 2 * kit::kSpace;
    group.room(6);
  };
  std::vector<Action> actions;
  auto dismiss = [&m] { return cancel(m); };
  if (rename) {
    field(Form::Rename, "", form.alias, server->name);
    group.note(m.text().places.renameHint);
    actions = {{m.text().cancel, "", dismiss}, {m.text().places.save, "", [&m] { return done(m); }, false, true}};
  } else if (credentials) {
    group.note(t.passwordHint, true);
    if (!form.relink.empty()) group.note(form.address, true);
    field(Form::Username, network.fields[1], form.username);
    field(Form::Password, network.fields[2], form.masked());
    actions = {{m.text().back, "", [&m] { return back(m); }},
               {network.signIn, "", [&m] { return submit(m); }, !form.canSignIn(), true}};
  } else {
    field(Form::Address, m.text().setup.address, form.address);
    if (token) {
      field(Form::Token, t.token, form.masked());
      if (item->abilities.connectionModes) {
        group.choice(t.connections, {t.localOnly, t.direct}, static_cast<int>(form.mode), [&form](int i) {
          form.mode = static_cast<MovieTvMode>(i);
          return MenuCommand{};
        });
        group.note(t.typedHint);
        if (form.mode == MovieTvMode::Direct) {
          group.note(t.remoteHint);
          group.note(t.passHint);
        }
      }
    } else group.note(t.addressHint);
    if (item->abilities.discovery && form.relink.empty() && !m.setupShown())
      actions.push_back({m.text().back, "", [&m] { return find(m); }});
    else actions.push_back({m.text().cancel, "", dismiss});
    actions.push_back({network.connect, "", [&m, token] { return token ? submitToken(m) : check(m); },
                       token ? !form.canLink() : !form.canConnect(), true});
  }
  const size_t first = m.buttons_.size();
  group.buttons(actions);
  const double shift = kPageCenterX + width / 2 - kit::kSpaceEdge - m.buttons_.back().x - m.buttons_.back().w;
  for (size_t i = first; i < m.buttons_.size(); ++i) m.buttons_[i].x += shift;
  group.room(10);
  // First-run setup places the group and its keyboard on its own panel.
  if (m.editing_ && !m.setupShown()) m.layoutKeyboard();
}
