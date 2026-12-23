// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_setup.h"

#include "file_util.h"
#include "menu_setup_folders.h"
#include "menu_stash.h"  // stashPrinted
#include "menu_style.h"
#include "platform.h"

#include <algorithm>
#include <cstdlib>

// Add folders' pane for a computer on the network (the places and their
// trees are menu_setup_folders.cpp): an SMB computer's sign-in, Add a
// computer by its name or address, an SFTP computer's sign-in and keys.

using namespace setup_folders;

namespace {

// One "•" per character typed.
std::string hidden(const std::string& text) {
  std::string dots;
  for (char c : text)
    if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) dots += "•";
  return dots;
}

// The place `root` shows, as it was left (no folder read).
void showRoot(Menu::Impl& m, SetupFolders& f, const std::string& root) {
  if (f.shown == root) return;
  f.scrolled[f.shown] = f.scroll;
  f.shown = root;
  f.scroll = f.scrolled.count(root) ? f.scrolled[root] : 0;
  SetupPages::cancelPress(m);
  f.reveal.clear();
}

}  // namespace

// --- A computer's sign-in, and one added by name --------------------------

// The pane's forms (the kit's, as the Network page's): a group across it
// from its top, its rows the parts'.

// A sign-in's user name and password (Show inside its field).
void SetupPages::signInFields(Impl& m, Menu::Impl::GroupLayout& g) {
  const NetworkStrings& n = m.text().network;
  const Menu::Impl::SmbForm& form = m.network_.form;
  for (const int i : {1, 2}) {
    Menu::Impl::Field field;
    field.text = i == 2 && !form.showPassword ? hidden(form.text[i]) : form.text[i];
    field.typing = form.field == i && m.editing_;
    field.action = [&m, i] {
      m.network_.form.field = i;
      m.editing_ = true;
      return MenuCommand{};
    };
    if (i == 2) {
      field.inner = form.showPassword ? m.text().hide : n.show;
      field.innerAction = [&m] {
        m.network_.form.showPassword = !m.network_.form.showPassword;
        return MenuCommand{};
      };
    }
    g.field(n.fields[i], field);
  }
}

// Why it failed, and what to do about it.
void SetupPages::formError(Impl& m, Menu::Impl::GroupLayout& g) {
  const Menu::Impl::SmbForm& form = m.network_.form;
  if (!form.error.empty()) g.status(Lamp::Failed, form.error);
  if (!form.hint.empty()) g.note(form.hint, true);
}

// An SMB computer's sign-in: the fields, Sign in; the keyboard up on the
// user name (Menu::openSmbForm()), Done moving to the password, then signing
// in.
void SetupPages::layoutSignIn(Impl& m) {
  if (m.network_.form.sftp) {
    layoutSftp(m);
    return;
  }
  const Menu::Impl::SmbForm& form = m.network_.form;
  const NetworkStrings& n = m.text().network;
  const bool signing = form.signing != nullptr;
  Menu::Impl::PageLayout page(m, Menu::Impl::PageLayout::UnderHeader{}, m.text().setup.videosTitle);
  Menu::Impl::GroupLayout g = page.groupAt(0, kPaneX, kPaneY, kPaneR - kPaneX, printed(n.signInTitle, m.serverName(form.root)));
  g.labelsFor({n.fields[1], n.fields[2]});
  signInFields(m, g);
  formError(m, g);
  Menu::Impl::Action go{signing ? n.signingIn : n.signIn, "", [&m] {
                    m.network_.form.field = 2;  // signs in from either field
                    return m.submitSmbForm();
                  }};
  go.primary = true;
  go.disabled = signing;
  g.buttons({go});
}

// Add a computer: SMB or SFTP (what's typed may say which), its name or
// address; an SFTP one's port and user name; why it couldn't connect; Connect.
void SetupPages::layoutAddComputer(Impl& m) {
  SetupFolders& f = *m.setup_->folders;
  const SetupStrings& t = m.text().setup;
  const NetworkStrings& n = m.text().network;
  const Menu::Impl::SmbForm& form = m.network_.form;
  Menu::Impl::PageLayout page(m, Menu::Impl::PageLayout::UnderHeader{}, t.videosTitle);
  Menu::Impl::GroupLayout g = page.groupAt(0, kPaneX, kPaneY, kPaneR - kPaneX, t.addComputerTitle);
  g.labelsFor({n.type, t.computerField, n.port, n.fields[1]});
  g.choice(n.type, {n.types[0], n.types[1]}, f.sftp ? 1 : 0, [&m](int i) {
    m.setup_->folders->sftp = i == 1;
    m.setup_->folders->field = 0;
    m.network_.form.error.clear();
    m.network_.form.hint.clear();
    m.editing_ = true;
    return MenuCommand{};
  });
  g.note(t.typeHint);
  auto field = [&](int i, const std::string& label, const std::string& typed, const std::string& example) {
    Menu::Impl::Field fl;
    fl.text = typed;
    fl.example = example;
    fl.typing = m.editing_ && (f.sftp ? f.field : 0) == i;
    fl.action = [&m, i] {
      m.setup_->folders->field = i;
      m.editing_ = true;
      return MenuCommand{};
    };
    g.field(label, fl);
  };
  field(0, t.computerField, f.computer, f.sftp ? n.sftpServerHint : n.serverHint);
  if (f.sftp) {
    field(1, n.port, f.port, "");
    field(2, n.fields[1], f.user, t.userHint);
  }
  formError(m, g);
  const bool connecting = form.signing != nullptr;
  auto blank = [](const std::string& s) { return s.find_first_not_of(' ') == std::string::npos; };
  Menu::Impl::Action go{connecting ? t.connecting : n.connect, "", [&m] {
                    addComputer(m);
                    return MenuCommand{};
                  }};
  go.primary = true;
  go.disabled = connecting || blank(f.computer) || (f.sftp && blank(f.user) && f.computer.find('@') == std::string::npos);
  g.buttons({go});
}

void SetupPages::splitComputer(SetupFolders& f) {
  const Menu::Impl::TypedServer typed = Menu::Impl::splitServer(f.computer);
  if (!typed.user.empty()) f.user = typed.user;
  if (typed.port) f.port = std::to_string(std::max(typed.port, 0));
  f.computer = typed.host + (typed.path.empty() ? "" : "/" + typed.path);
}

// "smb://nas/media", "\\nas\media" and "nas" all name nas (as the
// browser's Add server does): it joins the places, shown. An SFTP one is
// connected to first (Menu::connectSftp()), and joins them then.
void SetupPages::addComputer(Impl& m) {
  SetupFolders& f = *m.setup_->folders;
  if (f.sftp) {
    splitComputer(f);
    const Menu::Impl::TypedServer typed = Menu::Impl::splitServer(f.computer);
    const int port = f.port.empty() ? 22 : std::atoi(f.port.c_str());
    if (typed.host.empty() || f.user.empty() || port < 1 || port > 65535 || m.network_.form.signing) return;
    m.network_.form = {};
    m.network_.form.root = Menu::Impl::sftpRoot(typed.host, port);
    m.network_.form.then = typed.path;
    m.network_.form.text = {f.computer, f.user, "", f.port};
    m.editing_ = false;
    m.connectSftp();
    return;
  }
  std::string host = f.computer;
  std::replace(host.begin(), host.end(), '\\', '/');
  if (lowerCase(host.substr(0, 6)) == "smb://") host.erase(0, 6);
  host.erase(0, std::min(host.size(), host.find_first_not_of("/ ")));
  host = host.substr(0, host.find('/'));
  while (!host.empty() && host.back() == ' ') host.pop_back();
  for (char& c : host) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (host.empty()) return;
  const std::string root = remote::root("smb://" + host);
  if (std::find(f.hosts.begin(), f.hosts.end(), root) == f.hosts.end()) f.hosts.push_back(root);
  showPlace(m, root);
}

// Signed in (Menu::updateNetwork()): the computer's shares are read again;
// an SFTP one added joins the places, shown, opened down to a folder typed
// after its name. Under --first-run a login to remember is saved only when
// setup ends (Menu::endSetup()).
void SetupPages::signedIn(Impl& m) {
  SetupMenu& s = *m.setup_;
  const std::string root = m.network_.form.root, then = m.network_.form.then;
  if (s.holdWrites && m.network_.form.remember &&
      std::find(s.logins.begin(), s.logins.end(), root) == s.logins.end())
    s.logins.push_back(root);
  m.network_.form = {};
  m.editing_ = false;
  m.dirty_ = true;
  if (!s.folders) return;
  SetupFolders& f = *s.folders;
  if (std::find(f.hosts.begin(), f.hosts.end(), root) == f.hosts.end()) f.hosts.push_back(root);
  showRoot(m, f, root);
  readFolder(m, root);
  std::string path = root;
  for (size_t at = 0; at < then.size();) {
    const size_t end = std::min(then.find('/', at), then.size());
    if (end > at) {
      path += "/" + then.substr(at, end - at);
      f.open.insert(path);
      readFolder(m, path);
    }
    at = end + 1;
  }
  if (path != root) f.reveal = path;
}

// See Menu::sftpDone().
void SetupPages::showSftp(Impl& m) {
  if (!m.setup_->folders) return;
  SetupFolders& f = *m.setup_->folders;
  const Menu::Impl::SmbForm form = m.network_.form;
  if (form.kind == Menu::Impl::SmbForm::Kind::AddServer) {
    showPlace(m, "");
    f.sftp = true;
    f.computer = form.text[0];
    f.port = form.text[3];
    f.user = form.text[1];
    f.field = f.user.empty() ? 2 : 0;
    m.network_.form.error = form.error;
    m.network_.form.hint = form.hint;
    return;
  }
  if (std::find(f.hosts.begin(), f.hosts.end(), form.root) == f.hosts.end()) f.hosts.push_back(form.root);
  showRoot(m, f, form.root);
  m.network_.form = form;
  m.editing_ = form.kind == Menu::Impl::SmbForm::Kind::SignIn;
  if (form.kind == Menu::Impl::SmbForm::Kind::KeyRefused) readFolder(m, form.root);
  m.dirty_ = true;
}

// An SMB computer's sign-in; an SFTP one is connected to (Menu::
// connectSftp()) with the user name known, else from Add a computer.
void SetupPages::askLogin(Impl& m, const std::string& root) {
  if (root.rfind("sftp://", 0) != 0) {
    m.openSmbForm(Menu::Impl::SmbForm::Kind::SignIn, root);
    return;
  }
  remote::Login login;
  bool remembered = false;
  const auto tried = m.network_.sftpUsers.find(root);
  m.network_.form = {};
  m.network_.form.sftp = true;
  m.network_.form.root = root;
  m.network_.form.text[1] = remote::knownLogin(root, login, remembered) ? login.user
                       : tried != m.network_.sftpUsers.end()               ? tried->second
                                                                   : "";
  if (!m.network_.form.text[1].empty()) {
    m.connectSftp();
    return;
  }
  m.network_.form.kind = Menu::Impl::SmbForm::Kind::AddServer;
  m.network_.form.text[0] = remote::host(root);
  m.network_.form.text[3] = std::to_string(remote::port(root));
  showSftp(m);
}

// --- An SFTP computer's pane ----------------------------------------------

// Its sign-in (how, where it offers both), its key to add, its key changed,
// or its key refused and the password to remember.
void SetupPages::layoutSftp(Impl& m) {
  using Kind = Menu::Impl::SmbForm::Kind;
  Menu::Impl::SmbForm& form = m.network_.form;
  const NetworkStrings& n = m.text().network;
  const SetupStrings& t = m.text().setup;
  const int device = kStandaloneHeadset ? 0 : 1;
  const bool signing = form.signing != nullptr;
  const std::string name = m.serverName(form.root), user = form.text[1];
  const std::string title = form.kind == Kind::Changed      ? stashPrinted(n.changedTitle, name)
                            : form.kind == Kind::KeyRefused ? std::string(n.keyRefusedTitle)
                                                            : stashPrinted(n.signInTitle, name);
  Menu::Impl::PageLayout page(m, Menu::Impl::PageLayout::UnderHeader{}, t.videosTitle);
  Menu::Impl::GroupLayout g = page.groupAt(0, kPaneX, kPaneY, kPaneR - kPaneX, title);
  // A key (or the command adding it) in a box as a field's (Menu::drawSmbForm()).
  auto box = [&](const std::string& text, double* to) {
    const double ink[4] = {};
    const double h = m.drawMono(nullptr, text, 0, 0, g.rowWidth() - 2 * kit::kSpace, 24, ink) + 24;
    const Menu::Impl::GroupLayout::Box room = g.room(h);
    to[0] = room.x, to[1] = room.y, to[2] = room.w, to[3] = room.h;
  };
  if (form.kind == Kind::SignIn) {
    g.labelsFor({n.signInWith, n.fields[1], n.fields[2]});
    if (form.keyChoice()) {
      g.choice(n.signInWith, {t.methodKey[device], n.methods[1]}, form.byKey() ? 0 : 1, [&m](int i) {
        using With = Menu::Impl::SmbForm::SignInWith;
        m.network_.form.with = i == 0 ? With::ChosenKey : With::ChosenPassword;
        return MenuCommand{};
      });
      g.note(form.byKey() ? t.keyChoiceHint[device] : t.passwordChoiceHint[device]);
    }
    signInFields(m, g);
    if (form.byKey() && form.error.empty()) g.note(stashPrinted(t.keyOnce[device], user));
    formError(m, g);
    Menu::Impl::Action go{signing ? (form.byKey() ? n.settingUpKey : n.signingIn) : n.signIn, "", [&m] {
                      m.network_.form.field = 2;  // signs in from either field
                      return m.submitSmbForm();
                    }};
    go.primary = true;
    go.disabled = signing;
    g.buttons({go});
  } else if (form.kind == Kind::KeyOnly) {
    // With the command, what it's for goes without saying.
    g.note(form.command.empty() ? stashPrinted(t.keyOnly[device], name, user) : stashPrinted(n.keysOnly, name), true,
           3);
    if (!form.command.empty()) {
      g.note(stashPrinted(n.runCommand, name, user), true, 3);
      box(form.command, form.commandBox);
      if (!form.error.empty())
        g.status(Lamp::Failed, form.error);
      else if (m.keyFetched())
        g.status(Lamp::Ok, n.keyFetched);
      else
        g.status(Lamp::Busy, stashPrinted(n.waitingForKey, name));
    }
    g.note(t.ownKey[device], true, 1);
    box(form.publicKey, form.keyBox);
    g.note(stashPrinted(n.addKeyLine, name, user));
    if (form.command.empty()) formError(m, g);
    Menu::Impl::Action go{signing ? n.signingIn : n.tryAgain, "", [&m] { return m.submitSmbForm(); }};
    go.primary = true;
    go.disabled = signing;
    g.buttons({go});
  } else if (form.kind == Kind::Changed) {
    g.status(Lamp::Failed, n.changedText);
    // The key trusted and the one it has now, in rows of their own (drawSftp()).
    const Menu::Impl::GroupLayout::Box keys = g.room(2 * kit::kRowH);
    m.setup_->folders->keys = {keys.x, keys.y, keys.w};
    formError(m, g);
    // Don't connect: back to the address, to fix it.
    Menu::Impl::Action dont{n.dontConnect, "", [&m] {
                        Menu::Impl::SmbForm& f = m.network_.form;
                        f.kind = Kind::AddServer;
                        f.text[0] = remote::host(f.root) + (f.then.empty() ? "" : "/" + f.then);
                        f.text[3] = std::to_string(remote::port(f.root));
                        showSftp(m);
                        return MenuCommand{};
                      }};
    dont.primary = true;
    Menu::Impl::Action trust{n.trustNewKey, "", [&m] {
                         const std::string key = m.network_.form.fingerprint;
                         m.network_.form.kind = Kind::None;
                         m.connectSftp(key);
                         return MenuCommand{};
                       }};
    trust.disabled = signing;
    g.buttons({dont, trust}).control().dangerHover = true;
  } else {
    g.note(stashPrinted(t.keyRefusedText[device], name), true, 4);
    g.note(n.keyRefusedHint);
    formError(m, g);
    // Remember password: saved now, or under --first-run when setup ends.
    Menu::Impl::Action remember{n.remember, "", [&m] {
                            SetupMenu& s = *m.setup_;
                            const std::string root = m.network_.form.root;
                            if (!s.holdWrites)
                              m.services_.rememberLogin(root);
                            else if (std::find(s.logins.begin(), s.logins.end(), root) == s.logins.end())
                              s.logins.push_back(root);
                            m.network_.form = {};
                            m.dirty_ = true;
                            return MenuCommand{};
                          }};
    remember.primary = true;
    g.buttons({remember, {n.notNow, "", [&m] {
                            m.network_.form = {};
                            m.dirty_ = true;
                            return MenuCommand{};
                          }}});
  }
}

// What the parts don't draw: the key and the command in their boxes, a
// changed key's two fingerprints.
void SetupPages::drawSftp(Impl& m, cairo_t* cr) {
  const Menu::Impl::SmbForm& form = m.network_.form;
  m.drawSmbForm(cr);
  if (form.kind != Menu::Impl::SmbForm::Kind::Changed) return;
  const NetworkStrings& n = m.text().network;
  const Palette pal = m.palette();
  const double ink[4] = {pal.text.r, pal.text.g, pal.text.b, 1};
  const std::array<double, 3>& k = m.setup_->folders->keys;
  const double labelW =
      std::max(m.textWidth(n.trustedKey, kit::kRowSize, false), m.textWidth(n.nowKey, kit::kRowSize, false)) +
      kit::kSpaceEdge;
  double y = k[1];
  for (const auto& [label, key] : {std::pair{n.trustedKey, form.trusted}, {n.nowKey, form.fingerprint}}) {
    m.drawText(cr, label, k[0] + kit::kSpace, y, labelW, kit::kRowH, kit::kRowSize, false, false, pal.textDim.r,
               pal.textDim.g, pal.textDim.b);
    m.drawMono(cr, key, k[0] + kit::kSpace + labelW, y + 14, k[2] - 2 * kit::kSpace - labelW, 24, ink);
    y += kit::kRowH;
  }
}

// Refused: the password again, typed anew.
void SetupPages::signInFailed(Impl& m) {
  m.network_.form.text[2].clear();
  m.network_.form.field = 2;
  m.editing_ = true;
}

std::string* SetupPages::typed(Impl& m) {
  SetupMenu& s = *m.setup_;
  if (s.step == SetupMenu::Step::Folders && s.folders && s.folders->shown.empty()) {
    SetupFolders& f = *s.folders;
    return !f.sftp || f.field == 0 ? &f.computer : f.field == 1 ? &f.port : &f.user;
  }
  return nullptr;
}

std::string* Menu::Impl::setupText() const {
  return setup_ ? SetupPages::typed(const_cast<Impl&>(*this)) : nullptr;
}

void SetupPages::setText(Impl& m, const std::string& text) {
  // A computer's name (it may say SMB or SFTP), or an SFTP one's port
  // (digits) or user name: Connect, or the form, may change with it.
  SetupFolders& f = *m.setup_->folders;
  std::string& field = *typed(m);
  std::string value = text;
  if (&field == &f.port) {
    value.erase(std::remove_if(value.begin(), value.end(), [](char c) { return !std::isdigit(static_cast<unsigned char>(c)); }),
                value.end());
    value.resize(std::min<size_t>(value.size(), 5));
  }
  const auto blank = [](const std::string& t) { return t.find_first_not_of(' ') == std::string::npos; };
  bool relayout = blank(value) != blank(field);
  if (&field == &f.computer) {
    const int type = Menu::Impl::serverType(value);
    if (type >= 0 && (type == 1) != f.sftp) {
      f.sftp = type == 1;
      relayout = true;
    }
    relayout = relayout || (value.find('@') == std::string::npos) != (field.find('@') == std::string::npos);
  }
  field = value;
  if (relayout) m.dirty_ = true;
  m.typedChanged();
}

MenuCommand SetupPages::submit(Impl& m) {
  SetupMenu& s = *m.setup_;
  if (m.network_.form.kind != Menu::Impl::SmbForm::Kind::None) return m.submitSmbForm();
  if (s.folders && s.folders->shown.empty()) {
    SetupFolders& f = *s.folders;
    if (f.sftp && f.field < 2) {  // on to the next field
      if (f.field == 0) splitComputer(f);
      ++f.field;
      m.dirty_ = true;
    } else {
      addComputer(m);
    }
    return {};
  }
  m.stopEditing();
  return {};
}
