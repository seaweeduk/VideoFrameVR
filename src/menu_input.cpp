// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_internal.h"
#include "menu_style.h"

#include "menu_setup.h"

#include <algorithm>

namespace {

// Dragging a list: how far (layout pixels) the pointer has to move along it
// before the list follows and a press stops being a click. The menu is 1.5 m
// away, 26 px to the degree: a steady hand's beam wavers by a few pixels and
// pulling or releasing the trigger tips the controller by more, while
// 24 px (about 0.9°, half a list row) is clearly a move.
constexpr double kDragStart = 24;
// Let go while moving, the list glides on at the pointer's speed over its
// last kGlideWindow seconds (at least kGlideStart px/s; slower is holding
// still with an unsteady hand), slowing by e every kGlideTau seconds until
// it is slower than kGlideStop: a fast flick of 2000 px/s glides on 300 px
// in 0.7 s.
constexpr double kGlideWindow = 0.1, kGlideStart = 120, kGlideTau = 0.15, kGlideStop = 20;

}  // namespace

bool Menu::Impl::hoverRect(PanelId panel, float rect[4], float& radius, bool& danger, float clip[4]) const {
  if ((panel == kBrowser && bands_) || (panel == kSetup && setup_ && setup_->row >= 0))
    return false;
  if (hovered_ < 0 || hovered_ >= static_cast<int>(buttons_.size())) return false;
  const Button& b = buttons_[hovered_];
  // Sliders show their own state.
  // A red label on the strip has only its tooltip.
  if (b.panel != panel || b.disabled || b.part == PartKind::VolumeSlider ||
      b.slider != MenuCommand::None || (b.part == PartKind::Chip && b.look == 1))
    return false;
  // Cut off where drawButtons() cuts the button off.
  clip[0] = clip[1] = -1e6f;
  clip[2] = clip[3] = 1e6f;
  if (b.scrolls) {
    clip[1] = static_cast<float>(list_.top - 2);
    clip[3] = static_cast<float>(list_.bottom);
  } else if (b.side) {
    clip[0] = static_cast<float>(side_.x);
    clip[1] = static_cast<float>(side_.y);
    clip[2] = static_cast<float>(side_.x + side_.w);
    clip[3] = static_cast<float>(side_.y + side_.h);
  }
  if (b.card && !b.ratingPath.empty()) {  // a tile's stars: the tile is pointed at
    for (const Button& tile : buttons_)
      if (tile.card && tile.ratingPath.empty() && tile.panel == b.panel && tile.x <= b.x &&
          tile.y <= b.y && tile.x + tile.w >= b.x + b.w && tile.y + tile.h >= b.y + b.h) {
        rect[0] = static_cast<float>(tile.x);
        rect[1] = static_cast<float>(tile.y);
        rect[2] = static_cast<float>(tile.x + tile.w);
        rect[3] = static_cast<float>(tile.y + tile.h);
        radius = static_cast<float>(tile.radius >= 0 ? tile.radius : kButtonRadius);
        danger = false;
        return true;
      }
  }
  if (b.part == PartKind::Scrollbar) {  // its thumb alone is raised
    double x = 0, w = 0, y = 0, h = 0;
    scrollbarTrack(b, x, w);
    scrollbarThumb(b, y, h);
    rect[0] = static_cast<float>(x);
    rect[1] = static_cast<float>(y);
    rect[2] = static_cast<float>(x + w);
    rect[3] = static_cast<float>(y + h);
    radius = static_cast<float>(w / 2);
    danger = false;
    return true;
  }
  rect[0] = static_cast<float>(b.x);
  rect[1] = static_cast<float>(b.y);
  rect[2] = static_cast<float>(b.x + b.w);
  rect[3] = static_cast<float>(b.y + b.h);
  radius = static_cast<float>(b.radius >= 0 ? b.radius : kButtonRadius);
  danger = b.dangerHover;
  return true;
}

bool Menu::Impl::pointedButton() const {
  float rect[4], radius, clip[4];
  bool danger;
  return pointerPanel_ >= 0 &&
         hoverRect(static_cast<PanelId>(pointerPanel_), rect, radius, danger, clip) &&
         buttons_[hovered_].ratingPath.empty();
}

void Menu::Impl::setPointer(int panel, float u, float v) {
  pointerPanel_ = panel;
  if (panel == kMain) {
    pointerX_ = u * kMainWidth;
    pointerY_ = v * kMainHeight;
  } else if (panel == kBrowser) {
    pointerX_ = u * kBrowserWidth;
    pointerY_ = v * kBrowserHeight;
  } else if (panel == kSetup) {
    pointerX_ = u * kSetupWidth;
    pointerY_ = v * (kSetupHeight + kSetupKeyboardHeight);
  }
  steadySeek();
  updateHover();
}

void Menu::Impl::updateHover() {
  if (bands_ || (setup_ && setup_->row >= 0)) {  // a new page is being drawn
    hoverQuiet_ = true;
    return;
  }
  // The highlight is drawn by the panel shader, so hovering needs no redraw;
  // only a tooltip appearing or going away does.
  // A list dragged or gliding under the pointer flashes no rows.
  int hovered =
      pointerPanel_ >= 0 && !listDragging() ? buttonAt(pointerPanel_, pointerX_, pointerY_) : -1;
  // If Cancel appeared under the pointer, a second press on the card
  // must not hit it. Wait for the new layout and a pointer clear of it.
  if (dialog_ == Dialog::Opening && !cancelOpenArmed_) {
    cancelOpenArmed_ = !dirty_ && hovered < 0;
    hovered = -1;
  }
  if (hovered != hovered_) {
    // A button shown only on hover (and its row) appears or goes.
    for (const int i : {hovered_, hovered})
      for (const int j : {i, i + 1})
        if (j >= 0 && j < static_cast<int>(buttons_.size()) && buttons_[j].hoverOnly)
          hoverOnlyChanged(buttons_[j]);
    hovered_ = hovered;
    hoverStart_ = steadySeconds();
    if (tooltip_ >= 0) {
      if (tooltip_ < static_cast<int>(buttons_.size())) tooltipChanged(tooltip_);
      tooltip_ = -1;
    }
  } else if (tooltip_ < 0 && hovered_ >= 0 && !buttons_[hovered_].tooltip.empty() &&
             !holding<ValuePress>() && heldFade() == 0 && steadySeconds() - hoverStart_ > 0.6) {
    tooltip_ = hovered_;
    tooltipChanged(tooltip_);
  }
  pointAtRating(hovered);
  updatePreview();
  feelHover(hovered);
}

void Menu::Impl::feelHover(int hovered) {
  HoverSpot spot;
  bool live = false;  // clickable, not greyed out
  double fraction;
  if (seekHover(fraction)) {
    spot = {kMain, kMargin, seekLineY(), 0, 0};
    live = true;
  } else if (hovered >= 0) {
    const Button& b = buttons_[hovered];
    spot = {b.panel, b.x, b.y, b.w, b.h};
    live = !b.disabled;
  }
  const bool held = dragging();
  if (live && !held && !hoverQuiet_ && !(spot == hoverSpot_)) feel(Feel::Enter);
  hoverQuiet_ = held;
  hoverSpot_ = spot;
}

bool Menu::Impl::dragging() const {
  if (holding<std::monostate>()) return false;
  if (const TreePress* t = std::get_if<TreePress>(&press_)) return t->moving;
  if (holding<ListDrag>()) return listDragging();
  return true;  // the seek bar, the volume, a slider or value, a scroll bar, stars
}

MenuCommand::Type Menu::Impl::draggingSlider() const {
  if (const SliderPress* s = std::get_if<SliderPress>(&press_)) return s->type;
  return holding<ValuePress>() ? adjust_.type : MenuCommand::None;
}

void Menu::Impl::dropListPress() {
  if (holding<ListDrag>())
    press_ = {};
  else if (RatingPress* r = std::get_if<RatingPress>(&press_))
    r->list.reset();
}

void Menu::Impl::letGoOfStars() {
  RatingPress* r = std::get_if<RatingPress>(&press_);
  if (!r) return;
  if (!r->list) {
    press_ = {};
    return;
  }
  ListDrag list = std::move(*r->list);
  press_ = std::move(list);
}

// The other hand's trigger can press while the first is still held (the
// second hand then points): what the first holds ends as letting go would
// end it, a value or stars let go of, a seek sent where its knob was; a
// list or setup's tree without its row's click (it wasn't let go on).
void Menu::Impl::beginPress(Press next) {
  if (holding<RatingPress>()) dragRating(false);  // their list's press, if any, ends below
  if (holding<ValuePress>()) {
    releaseValue();
  } else if (const SeekPress* s = std::get_if<SeekPress>(&press_)) {
    strip_.bandTick = Strip::BandTick::Release;  // the held head goes back to its size (tickBoxes())
    if (s->lastScrub >= 0) {
      MenuCommand c;
      c.type = MenuCommand::SeekTo;
      c.value = s->lastScrub;
      c.option = 1;  // from the seek bar
      queueCommand(c);
    }
  }
  press_ = std::move(next);
}

// Steam's slider: a tick each 40th of the track, its snap and its end.
void Menu::Impl::feelTrack(double value, double lo, double hi, bool detented, double detent,
                     const std::function<double(double)>& fraction) {
  constexpr int kTicks = 40;
  const double before = trackValue_;
  trackValue_ = value;
  if (value == before) return;
  if (value == lo || value == hi) {
    feel(Feel::Edge);
  } else if (detented && before != detent &&
             (value == detent || (before - detent) * (value - detent) < 0)) {
    feel(Feel::Detent);
  } else {
    auto tick = [&](double v) {
      return std::min(kTicks - 1, static_cast<int>(std::clamp(fraction(v), 0.0, 1.0) * kTicks));
    };
    if (tick(value) != tick(before)) feel(Feel::Tick);
  }
}

void Menu::Impl::tooltipChanged(int button) {
  const Button& b = buttons_[button];
  if (b.panel == kMain) {
    stripDirty_ = true;
  } else if (b.panel == kBrowser) {
    // Only the rows its tooltip and its shadow may take, above or below it
    // (drawTooltip()).
    const double width = std::min(1100.0, kBrowserWidth - 20.0) - 36;
    const double lines = std::ceil(textWidth(b.tooltip, kTooltipSize, false) / width) + 1;
    const double h = std::max(50.0, lines * kit::kTipLine + 24);
    const double reach = MenuFinishes::reach(Finish::Tip);
    browserChanged(b.y - h - 12 - reach, b.y + b.h + h + 12 + reach);
  } else {
    dirty_ = true;
  }
}

// Only its box and what drawButtons() lets it draw out of it, not the
// whole width of its row: a pointer moving down a list passes a row every
// few frames.
void Menu::Impl::hoverOnlyChanged(const Button& b) {
  const PointedPart p = hoverOnlyPart(b);
  browserChanged(p.y0, p.y1, p.x0, p.x1);
}

Menu::Impl::PointedPart Menu::Impl::hoverOnlyPart(const Button& b) const {
  Finish finish = Finish::Raised;
  const double shadow = buttonFinish(b, finish) ? MenuFinishes::reach(finish) : 0;
  const double reachX = std::max(kButtonReachX, shadow), reach = std::max(kButtonReach, shadow);
  return {b.x - reachX, b.y - reach, b.x + b.w + reachX, b.y + b.h + reach, b.scrolls, b.side};
}

// As drawButtons() and drawRating() show them.
int Menu::Impl::pointedParts(PointedPart parts[3]) const {
  int count = 0;
  for (const int i : {hovered_, hovered_ + 1})
    if (hovered_ >= 0 && i < static_cast<int>(buttons_.size()) && buttons_[i].hoverOnly &&
        buttons_[i].panel == kBrowser)
      parts[count++] = hoverOnlyPart(buttons_[i]);
  if (ratingHover_.active && ratingHover_.panel == kBrowser)
    for (const Button& b : buttons_)
      if (ratingHover_.is(b)) {
        double box[4];
        ratingBox(ratingHover_, box);
        parts[count++] = {box[0], box[1], box[2], box[3], b.scrolls, b.side};
        break;
      }
  return count;
}

void Menu::Impl::hideTooltipWhileScrolling() {
  hoverStart_ = scrolledAt_ = steadySeconds();
  hoverQuiet_ = true;  // rows passing under a still pointer aren't entered
  if (tooltip_ < 0 || tooltip_ >= static_cast<int>(buttons_.size()) ||
      buttons_[tooltip_].panel != kBrowser)
    return;
  tooltipChanged(tooltip_);
  tooltip_ = -1;
}

MenuCommand Menu::Impl::click() {
  if (dialog_ == Dialog::Opening && !cancelOpenArmed_) return {};
  if (pointerPanel_ == kBrowser && bands_) return {};
  if (pointerPanel_ == kSetup && setup_ && setup_->row >= 0) return {};
  if (pointerPanel_ < 0) return {};
  stopPreview();
  // A press stops a gliding list; on the list, that is all it does (as on a
  // touch screen), though it may drag on from there.
  const bool stoppedGlide = listGliding();
  dropListPress();
  if (setupShown() && SetupPages::press(*this)) return {};
  if (dialog_ != Dialog::None) {
    // Modal: only the dialog's own buttons (and notes that scroll) react, a
    // click next to it does nothing.
    const int index = buttonAt(pointerPanel_, pointerX_, pointerY_);
    if ((index < 0 || !buttons_[index].popup) && !onListContent(index)) return {};
  }
  if (openList_.any()) {
    // An open dropdown takes the click: an entry is chosen, anything else
    // closes it (but its own pane, between entries).
    const int index = buttonAt(pointerPanel_, pointerX_, pointerY_);
    if (index < 0 && onPopups(pointerPanel_, pointerX_, pointerY_)) return {};
    if (index < 0 || !buttons_[index].popup) {
      openList_.close();
      dirty_ = true;
      return {};
    }
  }
  if (keyboard_.popup) {
    // The keyboard's accents or layouts: a click anywhere else closes them
    // and does what it does.
    const int index = buttonAt(pointerPanel_, pointerX_, pointerY_);
    if (index < 0 || !buttons_[index].popup || !buttons_[index].key) closeKeyPopup();
  }
  if (onSeekBand()) {
    // The seek bar: the knob follows the pointer while the trigger is held,
    // the video jumps there on letting go (drag()).
    beginPress(SeekPress{seekAtPointer()});
    trackValue_ = std::get<SeekPress>(press_).lastScrub;
    dirty_ = true;
    return {};
  }
  const int index = buttonAt(pointerPanel_, pointerX_, pointerY_);
  const bool onList = onListContent(index);
  if (index >= 0 && index == hovered_) {  // shown pressed while the trigger holds it
    const Button& b = buttons_[index];
    pressSpot_ = {b.panel, b.x, b.y, b.w, b.h};
    pressChanged(pressSpot_);
  }
  if (index < 0) {
    if (onList) beginPress(listPress(nullptr));  // between rows, it still grabs the list
    return {};
  }
  if (buttons_[index].disabled) return {};
  if (buttons_[index].part == PartKind::VolumeSlider) {
    beginPress(VolumePress{});
    const MenuCommand c = volumeAtPointer(buttons_[index]);
    trackValue_ = c.value;
    return c;
  }
  if (buttons_[index].slider != MenuCommand::None) {
    if (buttons_[index].magnify) return pressValue(index);
    beginPress(SliderPress{buttons_[index].slider, buttons_[index].sliderOption});
    const MenuCommand c = sliderAtPointer(buttons_[index]);
    trackValue_ = c.value;
    return c;
  }
  if (buttons_[index].part == PartKind::Scrollbar) {
    beginPress(ScrollbarPress{});
    scrollToPointer(buttons_[index]);
    return {};
  }
  if (onList && stoppedGlide) {
    beginPress(listPress(nullptr));
    return {};
  }
  if (!buttons_[index].ratingPath.empty()) {
    // Stars take the press at once; moved off them, it drags their list.
    startRating(buttons_[index], onList ? std::optional<ListDrag>(listPress(nullptr)) : std::nullopt);
    return {};
  }
  if (onList) {
    beginPress(listPress(&buttons_[index]));
    return {};
  }
  if (buttons_[index].field) {
    const Button field = buttons_[index];
    return clickField(field);
  }
  if (!buttons_[index].key) dirty_ = true;
  // Copy first: the action may rebuild buttons_.
  const std::function<MenuCommand()> action = buttons_[index].action;
  return action();
}

MenuCommand Menu::Impl::drag(bool held) {
  triggerHeld_ = held;
  if (!held && pressSpot_.panel >= 0) {
    const HoverSpot spot = pressSpot_;
    pressSpot_ = {};
    pressChanged(spot);
  }
  if (dialog_ == Dialog::Opening) return {};
  if (keyboard_.keyDown) keyHeld(held);
  if (keyboard_.popup && keyboard_.popup->held && !held) {
    // Let go after holding a key: over one of its popup's keys, that one;
    // anywhere else it closes, so it never covers the keys typed next.
    const int index = buttonAt(pointerPanel_, pointerX_, pointerY_);
    if (index >= 0 && buttons_[index].popup && buttons_[index].key) {
      const std::function<MenuCommand()> action = buttons_[index].action;
      return action();
    }
    closeKeyPopup();
  }
  // While a new page is drawn, held input waits, except a value already held:
  // its rows are laid out, and the last stop before letting go is the one kept.
  if (held && pointerPanel_ == kBrowser && bands_ && !holding<ValuePress>() &&
      !holding<SliderPress>())
    return {};
  if (holding<TreePress>()) {
    if (setupShown() && setup_->folders) return SetupPages::drag(*this, held);
    press_ = {};  // its tree went
  }
  if (holding<RatingPress>()) return dragRating(held);
  if (holding<ListDrag>()) {
    if (!listGliding()) return dragList(held);
    glideList();
    return {};
  }
  if (holding<ValuePress>()) return dragValue(held);
  if (holding<SliderPress>()) return dragSlider(held);
  if (auto* bar = std::get_if<PopupScrollPress>(&press_)) {
    if (!held || !openList_.any()) press_ = {};
    else if (pointerPanel_ == kBrowser) bar->move();
    return {};
  }
  if (holding<ScrollbarPress>()) {
    if (!held) {
      press_ = {};
    } else if (pointerPanel_ == kBrowser) {
      for (const Button& b : buttons_)
        if (b.part == PartKind::Scrollbar && b.popup == (dialog_ != Dialog::None)) scrollToPointer(b);
    }
    return {};
  }
  if (holding<SeekPress>()) return dragSeek(held);
  if (holding<VolumePress>()) return dragVolume(held);
  return {};
}

MenuCommand Menu::Impl::dragSlider(bool held) {
  const SliderPress s = std::get<SliderPress>(press_);
  if (!held) {
    press_ = {};
    return {};
  }
  for (const Button& b : buttons_)
    if (b.slider == s.type && b.sliderOption == s.option && b.panel == pointerPanel_ && !b.disabled) {
      const MenuCommand c = sliderAtPointer(b);
      // Its middle: the marked stop, else 0 when the range goes either way.
      const bool middle = b.sliderDefault >= 0 || (b.sliderMin < 0 && b.sliderMax > 0);
      feelTrack(c.value, b.sliderMin, b.sliderMax, middle, std::max(0, b.sliderDefault),
                [&b](double v) { return sliderFraction(b, v); });
      return c.value == b.sliderValue ? MenuCommand{} : c;
    }
  return {};
}

MenuCommand Menu::Impl::dragSeek(bool held) {
  SeekPress& s = std::get<SeekPress>(press_);
  if (!held) {
    // The held head goes back to its size: the band's box (tickBoxes()).
    strip_.bandTick = Strip::BandTick::Release;
    const bool scrubbed = s.lastScrub >= 0;
    MenuCommand c;
    if (scrubbed) {
      // Let go: the video jumps to where the knob was dropped, the time the
      // preview shows (the knob is redrawn a pixel at a time).
      c.type = MenuCommand::SeekTo;
      c.value = seekAtPointer();
      c.option = 1;  // from the seek bar
    }
    press_ = {};
    return c;
  }
  if (pointerPanel_ != kMain) return {};
  // Only the knob and the preview frame follow; the video itself jumps
  // once, on letting go (seeking big videos continuously stutters).
  const BarTimes bar = barTimes().value_or(BarTimes{0, 1});
  const double seconds = seekAtPointer();
  feelTrack(seconds, bar.start, bar.start + bar.length, false, 0,
            [bar](double v) { return (v - bar.start) / bar.length; });
  if (std::abs(seconds - s.lastScrub) >= bar.length / 1500) {
    s.lastScrub = seconds;
    stripDirty_ = true;
  }
  return {};
}

MenuCommand Menu::Impl::dragVolume(bool held) {
  if (!held) {
    press_ = {};
    return {};
  }
  if (pointerPanel_ != kMain) return {};
  for (const Button& b : buttons_)
    if (b.part == PartKind::VolumeSlider) {
      const MenuCommand c = volumeAtPointer(b);
      const double most = view_.maxVolume;
      feelTrack(c.value, 0, most, most > 100, 100, [most](double v) { return v / most; });
      return c;
    }
  return {};
}

void Menu::Impl::cancelDrag() {
  if (pressSpot_.panel >= 0) {
    const HoverSpot spot = pressSpot_;
    pressSpot_ = {};
    pressChanged(spot);
  }
  if (holding<RatingPress>()) {
    press_ = {};
    ratingChanged(ratingDrag_);
  } else if (holding<SeekPress>()) {
    press_ = {};
    stripDirty_ = true;
  } else if (holding<ValuePress>()) {
    releaseValue();
  } else if (!listGliding()) {  // a list let go of glides on
    press_ = {};
  }
}

void Menu::Impl::scroll(double rows) {
  if (dialog_ == Dialog::Opening) return;
  if (setupShown()) {  // the browser under it stays as it was
    SetupPages::scroll(*this, rows);
    return;
  }
  if (rows == 0 || !listOpen()) return;
  stopPreview();
  // The stick takes over from a glide, and a row pressed moves away from
  // under the pointer: letting go no longer clicks it.
  if (ListDrag* d = std::get_if<ListDrag>(&press_)) {
    if (d->phase == ListDrag::Phase::Gliding)
      press_ = {};
    else
      d->action = nullptr;
  }
  if (overSide())
    scrollSide(rows * kFileRowH);  // as fast as a list's rows
  else {
    list_.stickAt = steadySeconds();
    scrollRows(rows);
  }
}

void Menu::Impl::scrollPixels(double pixels) {
  scrollRows(pixels / (groupedPage() || dialog_ == Dialog::WhatsNew ? kSettingStep : list_.rowHeight));
}

void Menu::Impl::scrollRows(double rows) {
  if (!listOpen() || rows == 0) return;
  if (openList_.any() && pageKind().scrollPopup && pageKind().scrollPopup(*this, rows)) return;
  if (dialog_ == Dialog::WhatsNew) {  // its notes, as fast as settings rows
    scrollWhatsNew(rows * kSettingStep);
    return;
  }
  if (groupedPage()) {  // as fast as a list of settings rows
    const double position = std::clamp(pageScroll_ + rows * kSettingStep, 0.0, pageScrollMax_);
    if (std::abs(position - pageScroll_) > 0.01) {
      pageScroll_ = position;
      hoverQuiet_ = true;
      scrolledAt_ = steadySeconds();
      browserChanged(list_.top - 4, list_.bottom + 4);
    }
    return;
  }
  const int maxOffset = std::max(0, list_.count - list_.rows);
  // In whole texture pixels (the rest is kept for the next time), so the
  // texture's list can be moved instead of drawn again (shiftList()).
  const double perRow = list_.rowHeight * menu_geometry::kRasterScale;
  const double wanted = rows + list_.remainder;
  const double step = std::round(wanted * perRow) / perRow;
  const double now = list_.offset + list_.fraction;
  const double position = std::clamp(now + step, 0.0, static_cast<double>(maxOffset));
  list_.remainder = position == now + step ? wanted - step : 0;
  if (position != now) setListPosition(position);
}

void Menu::Impl::setListPosition(double position) {
  stopPreview();
  // To the top and to the end are greyed while there is nowhere to go.
  const double max = std::max(0, list_.count - list_.rows);
  const double now = list_.offset + list_.fraction;
  if ((now <= 0) != (position <= 0) || (now >= max) != (position >= max))
    for (const Button& b : buttons_)
      if (b.panel == kBrowser && (b.icon == Icon::JumpTop || b.icon == Icon::JumpBottom))
        browserChanged(b.y - 2, b.y + b.h + 2, b.x - 2, b.x + b.w + 2);
  list_.setPosition(position);
  listMovedAt_ = steadySeconds();
  hideTooltipWhileScrolling();
  if (listMoves())
    list_.moved = true;
  else
    browserChanged(list_.top - 4, list_.bottom + 4);  // only the list moved
}

// What scrolls on a list page or a tall grouped page: its rows, cards and
// their buttons, and the space between them; not its scroll bar, which is
// a button of its own.
bool Menu::Impl::onListContent(int index) const {
  if (dialog_ == Dialog::WhatsNew) return listOpen() && index < 0 && overWhatsNewNotes();
  if (!listOpen() || pointerPanel_ != kBrowser || dialog_ != Dialog::None) return false;
  if (index >= 0) return buttons_[index].scrolls || buttons_[index].side;
  if (overSide()) return true;
  const double right = groupedPage() ? kBrowserWidth : list_.right;
  return pointerX_ >= kPageX && pointerX_ <= right && pointerY_ >= list_.top &&
         pointerY_ <= list_.bottom;
}

Menu::Impl::ListDrag Menu::Impl::listPress(const Button* row) const {
  ListDrag d;
  d.side = overSide();
  d.pressY = d.lastY = pointerY_;
  if (row) {
    d.action = row->action;
    d.x = row->x;
    d.y = row->y;
    d.w = row->w;
    d.h = row->h;
  }
  return d;
}

// While the trigger is held after a press on a list: once the pointer moved
// kDragStart along it, the list follows it pixel for pixel (by the stick's
// whole texture pixels, so the texture's list moves on the GPU). Letting go
// unmoved, near the row pressed, clicks it; letting go while moving glides.
MenuCommand Menu::Impl::dragList(bool held) {
  ListDrag& d = std::get<ListDrag>(press_);
  const bool on = pointerPanel_ == kBrowser && listOpen();
  if (!held) {
    if (d.phase == ListDrag::Phase::Pressed) {
      const bool click = d.action && on && pointerX_ >= d.x - kDragStart &&
                         pointerX_ <= d.x + d.w + kDragStart && pointerY_ >= d.y - kDragStart &&
                         pointerY_ <= d.y + d.h + kDragStart;
      const std::function<MenuCommand()> action = d.action;
      press_ = {};
      if (!click) return {};
      dirty_ = true;
      return action();
    }
    // The speed of the last frames held (letting go may jerk the pointer).
    double velocity = 0;
    if (d.recent.size() >= 2 && d.recent.back().first - d.recent.front().first > 0.02)
      velocity = -(d.recent.back().second - d.recent.front().second) /
                 (d.recent.back().first - d.recent.front().first);
    const bool side = d.side;
    press_ = {};
    if (std::abs(velocity) >= kGlideStart) {
      ListDrag glide;
      glide.phase = ListDrag::Phase::Gliding;
      glide.side = side;
      glide.velocity = velocity;
      glide.lastTime = steadySeconds();
      press_ = std::move(glide);
    } else {
      updateHover();
    }
    return {};
  }
  if (!on) {  // off the browser: the list waits for the pointer to come back
    d.away = true;
    d.recent.clear();
    return {};
  }
  if (d.phase == ListDrag::Phase::Pressed) {
    if (std::abs(pointerY_ - d.pressY) <= kDragStart) return {};
    d.phase = ListDrag::Phase::Moving;  // no row is clicked now, nor highlighted
    d.action = nullptr;
    d.lastY = pointerY_;
    updateHover();
  }
  if (d.away) {
    d.away = false;
    d.lastY = pointerY_;
  }
  const double moved = pointerY_ - d.lastY;
  d.lastY = pointerY_;
  d.travel += moved;
  const double now = steadySeconds();
  d.recent.emplace_back(now, d.travel);
  while (d.recent.size() > 2 && now - d.recent[1].first >= kGlideWindow) d.recent.pop_front();
  if (moved != 0) {
    if (d.side)
      scrollSide(-moved);
    else
      scrollPixels(-moved);
  }
  return {};
}

// A list let go while moving slows down to a stop, or stops at its end.
void Menu::Impl::glideList() {
  ListDrag& d = std::get<ListDrag>(press_);
  const double now = steadySeconds();
  const double dt = std::clamp(now - d.lastTime, 0.0, 0.1);
  d.lastTime = now;
  const double slowing = std::exp(-dt / kGlideTau);
  const double pixels = d.velocity * kGlideTau * (1 - slowing);
  if (listOpen() && d.side)
    scrollSide(pixels);
  else if (listOpen())
    scrollPixels(pixels);
  d.velocity *= slowing;
  const ScrollExtent e = d.side ? ScrollExtent{side_.position, 0, side_.max} : scrollExtent();
  const bool atEnd = d.velocity < 0 ? e.position <= 1e-6 : e.position >= e.total - e.shown - 1e-6;
  if (!listOpen() || atEnd || std::abs(d.velocity) < kGlideStop) press_ = {};
}

// Searches from the end: later buttons (an open dropdown) are drawn on top.
// Within the pane drawPopups() puts behind the open dropdown.
bool Menu::Impl::onPopups(int panel, double px, double py) const {
  double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (const Button& b : buttons_) {
    if (!b.popup || b.panel != panel) continue;
    x0 = std::min(x0, b.x);
    y0 = std::min(y0, b.y);
    x1 = std::max(x1, b.x + b.w);
    y1 = std::max(y1, b.y + b.h);
  }
  return px >= x0 - 12 && px <= x1 + 12 && py >= y0 - 12 && py <= y1 + 12;
}

int Menu::Impl::buttonAt(int panel, double px, double py) const {
  if ((panel == kBrowser && bands_) || (panel == kSetup && setup_ && setup_->row >= 0))
    return -1;
  const size_t first = panel == kSetup && setup_ ? setup_->editorFirst : 0;
  for (size_t i = buttons_.size(); i-- > first;) {
    const Button& b = buttons_[i];
    // Popups own hover too: the shader's highlight sits above the Cairo texture.
    if ((dialog_ != Dialog::None || openList_.any()) && !b.popup) continue;
    if (b.scrolls && (py < list_.top - 2 || py > list_.bottom)) continue;  // as drawn
    if (b.side && (py < side_.y || py > side_.y + side_.h)) continue;
    if (b.panel == panel && b.action && (!b.disabled || !b.tooltip.empty()) && px >= b.x && px <= b.x + b.w &&
        py >= b.y && py <= b.y + b.h)
      return static_cast<int>(i);
  }
  return -1;
}

bool Menu::Impl::overSide() const {
  return side_.w > 0 && dialog_ != Dialog::WhatsNew && pointerPanel_ == kBrowser &&
         pointerX_ >= side_.x && pointerX_ <= side_.x + side_.w && pointerY_ >= side_.y &&
         pointerY_ <= side_.y + side_.h;
}

// By whole texture pixels (the rest is kept for the next time), as scrollRows().
void Menu::Impl::scrollSide(double pixels) {
  const double wanted = pixels + side_.remainder;
  constexpr double perPixel = menu_geometry::kRasterScale;
  const double step = std::round(wanted * perPixel) / perPixel;
  const double position = std::clamp(side_.position + step, 0.0, side_.max);
  side_.remainder = position == side_.position + step ? wanted - step : 0;
  if (position == side_.position) return;
  side_.position = position;
  hideTooltipWhileScrolling();
  side_.moved = true;
}
