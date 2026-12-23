#include "menu_movietv.h"

#include "menu_parts.h"

namespace {

using Form = MovieTvSettings::Form;
using View = MovieTvView;
using Method = MovieTvLogin;
using Reason = MovieTvError::Reason;

MenuCommand loginCommand(MenuCommand::Type type, Method login) {
  MenuCommand command{type};
  command.login = std::make_shared<const Method>(std::move(login));
  return command;
}

bool challenged(const Form& form, const MovieTvError* error) {
  return form.step == Form::Checking && error && error->reason == Reason::Certificate &&
         !error->detail.empty() && (form.discovered() || form.matchesTypedHost(error->detail));
}

MenuCommand editAddress(Form& form) {
  form.suggestion = {};
  form.checked.clear();
  form.secret.clear();
  form.username.clear();
  if (form.relink.empty()) return {MenuCommand::CancelMovieTv};
  return loginCommand(MenuCommand::CheckMovieTv, {form.service, Method::Check{Method::Saved{form.relink}, {}}});
}

}  // namespace

void Menu::Impl::MovieTvPages::Login::syncRelink(Impl& m, const View& view) {
  auto& state = m.settingsPages_.movieTv;
  auto& form = state.form;
  if (!view.relink || !view.relink->form) {
    if (!form.relink.empty()) close(m);
    return;
  }
  const auto& login = *view.relink->form;
  if (form.relink == login.id) return;
  const auto* row = state.selectSaved(view, view.relink->id);
  if (!row) return;
  state.service = row->service;
  state.forget.reset();
  form = {};
  form.service = row->service;
  form.relink = login.id;
  form.address = login.address;
  form.step = Form::Checking;
  m.settingsPages_.panel = SettingsPanel::MovieTvLogin;
  m.pageScroll_ = 0;
  m.openList_.close();
  m.cursor_ = {};
  m.editing_ = false;
  m.dirty_ = true;
  if (std::holds_alternative<View::EditingAddress>(view.setup)) focus(m, Form::Address);
}

void Menu::Impl::MovieTvPages::Login::close(Impl& m) {
  m.settingsPages_.panel = SettingsPanel::Sections;
  m.settingsPages_.movieTv.form = {};
  m.cursor_ = {};
  m.editing_ = false;
  m.dirty_ = true;
}

void Menu::Impl::MovieTvPages::Login::focus(Impl& m, Form::Step step) {
  auto& form = m.settingsPages_.movieTv.form;
  form.step = step;
  m.cursor_ = {};
  m.editing_ = true;
  m.dirty_ = true;
}

MenuCommand Menu::Impl::MovieTvPages::Login::saveName(Impl& m) {
  const auto& form = m.settingsPages_.movieTv.form;
  if (form.step != Form::Rename) return {};
  MenuCommand c{MenuCommand::RenameMovieTv};
  c.path = form.server;
  c.movieTvAlias = std::make_shared<const std::string>(form.alias);
  close(m);
  return c;
}

void Menu::Impl::MovieTvPages::Login::rename(Impl& m, const View::Server& server,
                                             const std::string& service, const std::string& heading) {
  const auto& t = m.text().places;
  PageLayout page(m, m.text().settings, service);
  auto group = page.groupAt(0, PageLayout::columnX(0), PageLayout::kTop,
                            2 * PageLayout::kColumnW + kit::kSpace, heading);
  Field field;
  field.text = m.settingsPages_.movieTv.form.alias;
  field.example = server.name;
  field.typing = m.editing_;
  field.action = [&m] { focus(m, Form::Rename); return MenuCommand{}; };
  group.field("", field);
  group.note(t.renameHint);
  group.buttons({{t.save, "", [&m] { return saveName(m); }, false, true},
                 {m.text().cancel, "", [&m] { close(m); return MenuCommand{}; }}});
  if (m.editing_) m.layoutKeyboard();
}

MenuCommand Menu::Impl::MovieTvPages::Login::find(Impl& m) {
  auto& form = m.settingsPages_.movieTv.form;
  form.step = Form::Finding;
  form.first = 0;
  form.suggestion = {};
  form.checked.clear();
  form.secret.clear();
  form.username.clear();
  m.editing_ = false;
  m.cursor_ = {};
  m.dirty_ = true;
  return loginCommand(MenuCommand::DiscoverMovieTv, {form.service, Method::Discover{}});
}

MenuCommand Menu::Impl::MovieTvPages::Login::check(Impl& m, View::Nearby::Suggestion suggestion,
                                                  const std::string& host) {
  auto& form = m.settingsPages_.movieTv.form;
  if (!host.empty()) {
    const auto* error = std::get_if<MovieTvError>(&m.view_.movieTv->setup);
    if (!challenged(form, error) || error->detail != host || form.suggestion.id != suggestion.id) return {};
  }
  Method::Check target{Method::Address{form.address}, host};
  if (!form.relink.empty()) target.target = Method::Saved{form.relink, form.address};
  else if (!suggestion.id.empty()) target.target = Method::Nearby{suggestion.id};
  auto command = loginCommand(MenuCommand::CheckMovieTv, {form.service, std::move(target)});
  if (!commandInRange(command)) {
    focus(m, Form::Address);
    return {};
  }
  form.step = Form::Checking;
  form.suggestion = std::move(suggestion);
  form.checked.clear();
  form.secret.clear();
  m.editing_ = false;
  m.cursor_ = {};
  m.dirty_ = true;
  return command;
}

MenuCommand Menu::Impl::MovieTvPages::Login::submit(Impl& m, bool quick) {
  auto& form = m.settingsPages_.movieTv.form;
  if (form.step == Form::Address) return check(m);
  if (form.step != Form::Username && form.step != Form::Password) return {};
  const auto* checked = std::get_if<View::Checked>(&m.view_.movieTv->setup);
  if (!checked || checked->service != form.service || checked->id != form.checked ||
      (quick && !checked->quickConnect)) return {};
  Method::At at{Method::Checked{form.checked}, Method::QuickConnect{}};
  if (!quick) at.credentials = Method::Password{form.username, form.secret};
  auto command = loginCommand(MenuCommand::SignInMovieTv, {form.service, std::move(at)});
  if (!commandInRange(command)) {
    focus(m, Form::Username);
    return {};
  }
  form.step = quick ? Form::QuickConnect : Form::SigningIn;
  form.secret.clear();
  m.cursor_ = {};
  m.editing_ = false;
  m.dirty_ = true;
  return command;
}

void Menu::Impl::MovieTvPages::Login::nearby(Impl& m, GroupLayout& group) {
  auto& form = m.settingsPages_.movieTv.form;
  const auto& setup = m.view_.movieTv->setup;
  const auto& network = m.text().network;
  const auto* found = std::get_if<View::Nearby>(&setup);
  if (form.step == Form::Finding && std::holds_alternative<View::Linking>(setup)) {
    group.status(Lamp::Busy, network.looking);
    return;
  }
  if (form.step == Form::Finding && found && found->service == form.service)
    MovieTvPages::nearby(m, group, *found, [&m](const auto& server) { return check(m, server); });
  group.button(form.step == Form::Finding ? network.tryAgain : m.text().movieTv.findServer,
               [&m] { return find(m); });
}

void Menu::Impl::MovieTvPages::Login::target(Impl& m, GroupLayout& group, bool discover) {
  auto& form = m.settingsPages_.movieTv.form;
  const auto& setup = m.view_.movieTv->setup;
  const auto& t = m.text().movieTv;
  const auto& network = m.text().network;
  const auto* error = std::get_if<MovieTvError>(&setup);
  const bool checking = form.step == Form::Checking && std::holds_alternative<View::Linking>(setup);
  const bool nearby = form.discovered();
  auto edit = [&m, &form] {
    focus(m, Form::Address);
    return editAddress(form);
  };
  if (nearby) {
    group.status(Lamp::None, form.suggestion.name);
  } else {
    Field address;
    address.text = form.address;
    address.typing = m.editing_ && form.step == Form::Address;
    address.action = edit;
    group.field(m.text().setup.address, address);
    group.note(t.addressHint);
  }
  auto cancel = [&m, nearby, edit] {
    if (nearby) return edit();
    close(m);
    return MenuCommand{MenuCommand::CancelMovieTv};
  };
  if (checking) group.status(Lamp::Busy, network.connecting);
  if (error && form.step != Form::Address) group.status(Lamp::Failed, movieTvErrorText(*error));
  if (challenged(form, error)) {
    group.note(t.risk, true);
    auto accept = [&m, selected = form.suggestion, host = error->detail] { return check(m, selected, host); };
    group.buttons({{network.dontConnect, "", cancel, false, true},
                   {m.text().stashSetup.connectUnverified, "", accept}}).control().danger = true;
    return;
  }
  if (nearby) {
    // Only a certificate challenge keeps the selected discovery ID alive.
    if (error) {
      group.buttons({{network.tryAgain, "", [&m] { return find(m); }, false, true},
                     {m.text().back, "", edit}});
    } else {
      group.button(m.text().back, edit);
    }
    return;
  }
  group.buttons({{network.connect, "", [&m] { return check(m); }, checking || !form.canConnect(), true},
                 {m.text().cancel, "", cancel}});
  if (discover && form.step == Form::Checking && !checking)
    group.button(t.findServer, [&m] { return find(m); });
}

void Menu::Impl::MovieTvPages::Login::credentials(Impl& m, GroupLayout& group, const View::Checked& checked) {
  auto& form = m.settingsPages_.movieTv.form;
  const auto& network = m.text().network;
  group.status(Lamp::Ok, checked.name);
  group.labelsFor({network.fields[1], network.fields[2]});
  for (auto step : {Form::Username, Form::Password}) {
    Field field;
    field.text = step == Form::Username ? form.username : form.masked();
    field.typing = m.editing_ && form.step == step;
    field.action = [&m, step] {
      focus(m, step);
      return MenuCommand{};
    };
    group.field(network.fields[step == Form::Username ? 1 : 2], field);
  }
  group.note(m.text().movieTv.passwordHint);
}

void Menu::Impl::MovieTvPages::Login::layout(Impl& m, const MovieTvService& service) {
  auto& state = m.settingsPages_.movieTv;
  auto& form = state.form;
  const auto& t = m.text().movieTv;
  const auto& network = m.text().network;
  const auto& view = *m.view_.movieTv;
  const auto& setup = view.setup;
  const bool discovery = form.relink.empty() && service.abilities.discovery;
  const auto* checked = std::get_if<View::Checked>(&setup);
  if (form.step == Form::Checking && checked && checked->service == form.service) {
    form.checked = checked->id;
    if (view.relink && view.relink->form && form.relink == view.relink->form->id) {
      form.address = view.relink->form->address;
      if (form.username.empty()) form.username = checked->loginName;
    }
    focus(m, form.username.empty() ? Form::Username : Form::Password);
  }
  const bool typing = form.step == Form::Username || form.step == Form::Password;
  const bool quick = form.step == Form::QuickConnect;
  const bool sent = quick || form.step == Form::SigningIn;
  const auto* heading = form.discovered() ? network.connect : t.enterAddress;
  if (typing || sent) heading = quick ? t.quickConnect : network.signIn;
  std::string about = service.name;
  if (!form.relink.empty() && view.relink)
    if (const auto* row = state.selectSaved(view, view.relink->id)) about += " · " + movieTvServerName(view, *row);
  PageLayout page(m, m.text().settings, about);
  if (!form.relink.empty() && (typing || sent)) {
    auto side = page.group(2, m.text().setup.address);
    side.note(form.address, true);
  }
  auto group = page.groupAt(0, PageLayout::columnX(0), PageLayout::kTop,
                            2 * PageLayout::kColumnW + kit::kSpace, heading);
  if (!typing && !sent) {
    target(m, group, discovery);
    if (discovery && form.step != Form::Checking) {
      auto side = page.group(2, t.findServer);
      nearby(m, side);
    }
  } else {
    auto back = [&m, discovery] {
      if (discovery) return find(m);
      auto& form = m.settingsPages_.movieTv.form;
      focus(m, Form::Address);
      return editAddress(form);
    };
    std::vector<Action> actions;
    const auto* code = std::get_if<View::Code>(&setup);
    const auto* retry = std::get_if<View::Nearby>(&setup);
    const auto* error = std::get_if<MovieTvError>(&setup);
    if (typing && checked && checked->service == form.service && checked->id == form.checked) {
      credentials(m, group, *checked);
      actions.push_back({network.signIn, "", [&m] { return submit(m); }, !form.canSignIn(), true});
      if (checked->quickConnect) {
        auto side = page.group(2, network.signInWith);
        side.button(t.quickConnect, [&m] { return submit(m, true); });
      }
    } else if (quick && code && code->where == View::Code::Where::QuickConnect) {
      group.note(t.quickConnectHint, true);
      const auto box = group.room(kit::kRowStep);
      m.addLabel(box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace, box.h, code->code, 44);
    } else if (form.step == Form::SigningIn && retry && retry->service == form.service &&
               retry->choices.size() == 1 && retry->choices.front().id == form.suggestion.id) {
      group.status(Lamp::Failed, network.wrongLogin);
      actions.push_back({network.tryAgain, "", [&m, selected = form.suggestion] { return check(m, selected); }});
    } else if (error) {
      std::string message = movieTvErrorText(*error);
      if (error->reason == Reason::Refused) message = quick ? t.quickConnectFailed : network.wrongLogin;
      group.status(Lamp::Failed, message);
      if (error->reason == Reason::SaveFailed)
        actions.push_back({t.retrySave, "", command(MenuCommand::RetryMovieTvSave)});
      else
        actions.push_back({network.tryAgain, "", [&m, &form] {
          return form.discovered() ? find(m) : check(m);
        }});
    } else if (sent && (std::holds_alternative<View::Linking>(setup) || (checked && checked->id == form.checked))) {
      group.status(Lamp::Busy, network.signingIn);
    } else {
      form.secret.clear();
      m.cursor_ = {};
      m.editing_ = false;
      group.status(Lamp::Failed, quick ? t.expired : t.refused);
    }
    actions.push_back({m.text().back, "", back});
    if (!form.relink.empty()) actions.push_back({m.text().cancel, "", command(MenuCommand::CancelMovieTv)});
    group.buttons(actions);
  }
  if (m.editing_) m.layoutKeyboard();
}
