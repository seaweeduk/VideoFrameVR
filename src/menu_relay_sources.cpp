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
  const auto& page = m.view_.relaySources;
  const auto& t = m.text().relay;
  m.list_.top = kBrowserToolsY;
  m.list_.bottom = kListBottom;
  m.list_.count = 0;
  m.list_.rows = 1;
  if (st.input && st.input->action().input == Input::File) {
    layoutImport(m);
    return;
  }

  double right = kContentRight;
  m.headerButton(right, st.input ? m.text().cancel : t.closeSources, [&m] {
    if (!state(m).input) return MenuCommand{MenuCommand::CloseRelaySources};
    clearInput(m);
    return MenuCommand{};
  });
  if (page->state == Sources::State::UpdateNeeded)
    m.headerButton(right, t.local, [&m] { return picker(m); });
  const auto& title = st.input ? st.input->action().label : page->title;
  const bool longTitle = m.textWidth(title, kit::kTitleSize, true) > (right - kContentLeft) / 2;
  const std::string position = page->pages > 1 ?
      std::to_string(page->page) + " / " + std::to_string(page->pages) : "";
  m.contentTitle(title.empty() || longTitle ? t.sources : title, t.local, right, position);

  constexpr double x = kContentLeft + kit::kSpace, width = kContentRight - kit::kSpace - x;
  double y = kBrowserToolsY;
  auto paragraph = [&](const std::string& text, Lamp lamp = Lamp::None, int size = kit::kRowSize) {
    if (text.empty()) return;
    const int lines = std::max(1, m.wrappedLines(text, width - 24, size, 10));
    const double h = (size + 10) * lines;
    m.addLabel(x, y, width, h, text, size, false, lines).lamp = static_cast<int>(lamp);
    y += h + kit::kSpace;
  };
  if (longTitle) paragraph(title);
  if (st.input) {
    const auto& a = st.input->action();
    paragraph(a.hint);
    Field field;
    field.text = st.input->text;
    field.typing = true;
    field.action = [] { return MenuCommand{}; };
    field.inner = longTitle ? m.text().done : a.label;
    field.innerAction = [&m] { return submitText(m); };
    m.addField(x, y, width, field);
    m.layoutKeyboard();
    return;
  }
  if (page->state == Sources::State::Waiting) paragraph(m.text().loading, Lamp::Busy);
  if (page->state == Sources::State::UpdateNeeded) paragraph(t.updateSources, Lamp::Failed);
  if (page->state == Sources::State::Rejected) paragraph(t.sourceRejected, Lamp::Failed);
  paragraph(page->instructions);
  if (const auto& op = page->operation) {
    using S = Sources::Operation::State;
    paragraph(op->message, op->state == S::Failed ? Lamp::Failed : op->state == S::Working ? Lamp::Busy : Lamp::Ok);
  }
  if (page->prompt && st.promptShown) {
    paragraph(page->prompt->address, Lamp::None, 30);
    paragraph(page->prompt->code, Lamp::None, 44);
  }

  // Preserve the order supplied by Relay. Even a full page fits without
  // scrolling, with room for a result and the page controls.
  const int columns = page->actions.size() > 7 ? 2 : 1;
  const double w = columns == 2 ? (width - kit::kSpace) / 2 : std::min(800.0, width);
  for (int i = 0; i < static_cast<int>(page->actions.size()); ++i) {
    const auto& action = page->actions[i];
    auto b = m.textButton(action.label, Icon::None, [&m, page, i] { return chooseSource(m, page, i); });
    b.panel = kBrowser;
    b.fontSize = kit::kRowSize;
    b.radius = kit::kCorner;
    b.w = w;
    b.h = kBrowserRowH;
    b.x = x + (i % columns) * (w + kit::kSpace);
    b.y = y + kit::kSpace + (i / columns) * (b.h + kit::kSpace);
    if (m.shortened(b.label, b.fontSize, w - 2 * kButtonPadX, 1)) b.tooltip = b.label;
    m.buttons_.push_back(std::move(b));
  }
}
