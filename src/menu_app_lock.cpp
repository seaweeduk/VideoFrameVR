// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"
#include "menu_stash.h"

#include <algorithm>
#include <cstdio>
#include <utility>

// The app lock (app_lock.h): Settings' group, and the PIN's page alone on
// the browser's page, while the app is locked or Settings' steps ask for a
// PIN: what it asks for, the digits typed as dots, a number pad and one
// message line. The page only sends the digits (EnterPin): AppLock checks
// them, and the view says what it answered.

namespace {

constexpr double kPinKeyH = 72;
constexpr int kDigitSize = 32, kFnSize = 23;  // as the keyboard's letters and other keys

}  // namespace

void Menu::Impl::layoutAppLockGroup(PageLayout& page) {
  const AppLockStrings& t = text().appLock;
  GroupLayout lock = page.group(1, t.group);
  if (view_.appLock.pinSet)
    lock.buttons({{t.change, "", command(MenuCommand::ChangePin)}, {t.remove, "", command(MenuCommand::RemovePin)}})
        .tip(t.hint);
  else
    lock.buttons({{t.set, "", command(MenuCommand::SetPin)}}).tip(t.hint);
}

void Menu::Impl::layoutPinPage() {
  using Ask = AppLockView::Ask;
  using Said = AppLockView::Said;
  const Strings& s = text();
  const AppLockStrings& t = s.appLock;
  const AppLockView& v = view_.appLock;
  const int wait = view_.appLockWait;
  PageLayout page(*this, t.group);
  // Settings' steps can be left; the lock can't.
  Action cancel;
  if (v.ask != Ask::Unlock) cancel = {s.cancel, "", command(MenuCommand::CancelPin)};
  GroupLayout pad = page.group(1, v.ask == Ask::New ? t.enterNew : v.ask == Ask::Again ? t.again : t.enter, cancel);
  // The digits typed, as dots in a well, as a password field shows them.
  const GroupLayout::Box box = pad.room(kit::kRowH);
  Button well;
  well.panel = kBrowser;
  well.well = true;
  well.x = box.x;
  well.y = box.y;
  well.w = box.w;
  well.h = box.h;
  well.radius = kit::kCorner;
  buttons_.push_back(well);
  std::string dots;
  for (size_t i = 0; i < pinPad_.typed.size(); ++i) dots += "•";
  addLabel(box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace, box.h, dots, kDigitSize);

  // 1 to 9, then Backspace, 0 and OK, as on a phone.
  const GroupLayout::Box keys = pad.room(4 * kPinKeyH + 3 * kit::kSpaceTight);
  const double keyW = (keys.w - 2 * kit::kSpaceTight) / 3;
  auto key = [&](int at, const std::string& label, int size, bool disabled, std::function<MenuCommand()> action) {
    Button b = textButton(label, Icon::None, std::move(action));
    b.panel = kBrowser;
    b.x = keys.x + (at % 3) * (keyW + kit::kSpaceTight);
    b.y = keys.y + (at / 3) * (kPinKeyH + kit::kSpaceTight);
    b.w = keyW;
    b.h = kPinKeyH;
    b.radius = kit::kCorner;
    b.fontSize = size;
    b.disabled = disabled;
    buttons_.push_back(b);
  };
  const std::string& typed = pinPad_.typed;
  const bool full = typed.size() >= AppLock::kMaxDigits || wait > 0;
  for (int d = 1; d <= 10; ++d) {
    const char digit = static_cast<char>('0' + d % 10);
    key(d == 10 ? 10 : d - 1, std::string(1, digit), kDigitSize, full, [this, digit] {
      pinPad_.typed += digit;
      return MenuCommand{};
    });
  }
  key(9, s.backspace, kFnSize, typed.empty(), [this] {
    pinPad_.typed.pop_back();
    return MenuCommand{};
  });
  buttons_.back().dimInk = true;
  key(11, s.ok, kFnSize, typed.size() < AppLock::kMinDigits || wait > 0, [this] {
    MenuCommand c;
    c.type = MenuCommand::EnterPin;
    c.path = std::exchange(pinPad_.typed, {});
    return c;
  });
  buttons_.back().primary = true;

  // The wait's countdown, else what the last PIN was, else a new one's length.
  std::string message;
  if (wait > 0) {
    char time[16], line[256];
    std::snprintf(time, sizeof(time), "%d:%02d", wait / 60, wait % 60);
    std::snprintf(line, sizeof(line), t.wait, time);
    message = line;
  } else if (v.said != Said::Nothing) {
    message = v.said == Said::Wrong ? t.wrong : t.mismatch;
  } else if (v.ask == Ask::New) {
    message = t.digits;
  }
  pad.status(Lamp::None, message);
}

// The page shown for what the app lock asks (update(), the view just
// taken): locked, the PIN's page and nothing over it; Settings' steps
// begun, the page; ended, Settings again, or unlocked, the strip.
void Menu::Impl::followAppLock(const AppLockView& was) {
  using Ask = AppLockView::Ask;
  const Ask ask = view_.appLock.ask;
  if (ask != was.ask) pinPad_.typed.clear();
  const bool show = ask == Ask::Unlock ? page_ != Page::Pin || dialog_ != Dialog::None
                                       : ask != Ask::Nothing && ask != was.ask && page_ != Page::Pin;
  if (show && setup_ && ask == Ask::Unlock) {
    // The PIN replaces setup's editor. Drop its draft and pending sign-in
    // before a reply can reopen a dialog over the lock.
    StashPages::leaveSettings(*this);
    leaveMediaServers();
  }
  if (show)
    showPage(Page::Pin);
  else if (ask == Ask::Nothing && was.ask != Ask::Nothing && page_ == Page::Pin)
    showPage(was.ask == Ask::Unlock ? Page::Main : Page::Settings);
}

// How low the page reaches, laid out at the top and taken away again
// (pageAloneTop()).
double Menu::Impl::pinPageBottom() {
  const PageHead head = pageHead_;
  const double top = pageTop_;
  const size_t buttons = buttons_.size(), groups = groups_.size();
  pageTop_ = 0;
  layoutPinPage();
  double bottom = 0;
  for (size_t i = groups; i < groups_.size(); ++i) bottom = std::max(bottom, groups_[i].y + groups_[i].h);
  buttons_.erase(buttons_.begin() + static_cast<std::ptrdiff_t>(buttons), buttons_.end());
  groups_.erase(groups_.begin() + static_cast<std::ptrdiff_t>(groups), groups_.end());
  pageHead_ = head;
  pageTop_ = top;
  return bottom;
}
