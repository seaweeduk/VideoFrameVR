// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_relay.h"

#include "menu_list_parts.h"
#include "menu_parts.h"
#include "menu_style.h"

#include <algorithm>
#include <cstdlib>

namespace {

using Sources = relay::SourcesPage;
using Input = Sources::Action::Input;

}  // namespace

void Menu::Impl::RelayPages::clearInput(Impl& m) {
  if (!m.relay_ || !m.relay_->input) return;
  m.relay_->input.reset();
  m.cursor_ = {};
  m.keyboard_.keyDown.reset();
  m.keyboard_.popup.reset();
  m.editing_ = false;
  m.dropListPress();
  m.dirty_ = true;
}

MenuCommand Menu::Impl::RelayPages::submitSource(Impl& m, const relay::SourcesView& page, int index,
                                                std::string value) {
  if (page != m.view_.relaySources) return {};
  MenuCommand command{MenuCommand::SubmitRelaySource, 0, std::move(value), index};
  command.sourcePage = page;
  clearInput(m);
  return command;
}

MenuCommand Menu::Impl::RelayPages::chooseSource(Impl& m, const relay::SourcesView& page, int index) {
  if (page != m.view_.relaySources) return {};
  const auto kind = page->actions[index].input;
  if (kind == Input::None) return submitSource(m, page, index, {});
  if (m.relaySettingsShown()) {
    show(m);
    state(m).caller = RelayMenu::Caller::Settings;
  }
  m.closeDialog();
  state(m).input = RelayMenu::Input{page, index};
  if (kind == Input::Text) {
    m.editing_ = true;
  } else {
    const char* home = std::getenv("HOME");
    openImportFolder(m, home && *home == '/' ? home : "/");
  }
  m.dirty_ = true;
  return {};
}

void Menu::Impl::RelayPages::layoutSources(Impl& m) {
  auto& st = state(m);
  const auto& t = m.text().relay;
  m.list_.top = kBrowserToolsY;
  m.list_.bottom = kListBottom;
  m.list_.count = 0;
  m.list_.rows = 1;
  if (st.input->action().input == Input::File) {
    layoutImport(m);
    return;
  }

  double right = kContentRight;
  m.headerButton(right, m.text().cancel, [&m] {
    clearInput(m);
    return MenuCommand{};
  });
  const auto& action = st.input->action();
  m.contentTitle(action.label, t.local, right, "");
  constexpr double width = 980, x = kPageCenterX - width / 2;
  m.addLabel(x, kBrowserToolsY, width, 60, action.hint, kit::kRowSize, true);
  Field field;
  field.text = st.input->text;
  field.typing = true;
  field.action = [] { return MenuCommand{}; };
  field.inner = action.label;
  field.innerAction = [&m] { return submitText(m); };
  m.addField(x, kBrowserToolsY + 76, width, field);
  m.layoutKeyboard();
}
