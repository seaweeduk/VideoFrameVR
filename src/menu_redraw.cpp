// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_internal.h"
#include "menu_style.h"

#include "menu_setup.h"
#include "menu_relay.h"
#include "menu_stash_covers.h"

#include <pango/pangocairo.h>

#include <algorithm>

bool Menu::Impl::panelShown(PanelId panel) const {
  // Locked: the PIN's page alone, also over setup.
  if (view_.appLock.ask == AppLockView::Ask::Unlock) return panel == kBrowser;
  if (setup_) return panel == kSetup;
  switch (panel) {
    case kMain: return !pinPageShown();
    case kBrowser: return (page_ != Page::Main || dialog_ != Dialog::None) && !view_.keyPicking;
    case kSetup: return false;
  }
  return false;
}

void Menu::Impl::shownRows(int panel, int& first, int& end) const {
  first = 0;
  if (panel == kBrowser) {
    first = drawnBrowser_.y;
    end = first + drawnBrowser_.h;
  } else if (panel == kSetup) {
    end = kSetupHeight;
  } else {
    // The strip's body; above it only while a list or tooltip opens there.
    end = kStripBodyY + kStripBodyHeight;
    const bool tooltip = tooltip_ >= 0 && tooltip_ < static_cast<int>(buttons_.size()) &&
                         buttons_[tooltip_].panel == kMain;
    const bool popup = std::any_of(buttons_.begin(), buttons_.end(),
                                   [](const Button& b) { return b.popup && b.panel == kMain; });
    if (!popup && !tooltip) first = kStripBodyY;
  }
}

void Menu::Impl::shownColumns(int panel, int& first, int& end) const {
  first = panel == kBrowser ? drawnBrowser_.x : 0;
  end = panel == kBrowser ? first + drawnBrowser_.w : panel == kSetup ? kSetupWidth : kMainWidth;
}

Menu::Impl::FrameBox Menu::Impl::browserBox() const {
  if (pinPageShown() && dialog_ == Dialog::None) return pinBox();
  const int left = pageAlone() ? kPageX : 0, top = static_cast<int>(panelTop_);
  return {left, top, kBrowserWidth - left, kBrowserHeight - top, scrollBand()};
}

// A panel's open list or choices: a backdrop, then the entries on top.
bool Menu::Impl::popupBox(int panel, double box[4]) const {
  double x0 = 1e9, y0 = 1e9, x1 = -1e9, y1 = -1e9;
  for (const Button& b : buttons_) {
    if (!b.popup || b.panel != panel) continue;
    x0 = std::min(x0, b.x);
    y0 = std::min(y0, b.y);
    x1 = std::max(x1, b.x + b.w);
    y1 = std::max(y1, b.y + b.h);
  }
  if (x1 < x0) return false;
  const double pad = panel == kMain ? kit::kPopPad : 12;  // the strip's lists are the kit's
  box[0] = x0 - pad, box[1] = y0 - pad, box[2] = x1 - x0 + 2 * pad, box[3] = y1 - y0 + 2 * pad;
  return true;
}

// Clips what is drawn next to the panel but what an open dialog or list
// hides (covered()); true if it did (cairo_restore() to end it).
bool Menu::Impl::clipCovered(cairo_t* cr, int panel, double width, double height) const {
  double box[4];
  if (!covered(panel, box)) return false;
  cairo_save(cr);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_rectangle(cr, 0, 0, width, height);
  cairo_rectangle(cr, box[0], box[1], box[2], box[3]);
  cairo_clip(cr);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
  return true;
}

void Menu::Impl::drawPopups(cairo_t* cr, int panel) {
  double box[4];
  if (!popupBox(panel, box)) return;
  // An open list: raised over the page, its shadow on it.
  drawFinish(cr, Finish::Pop, box[0], box[1], box[2], box[3], kit::kGroupCorner);
  drawButtons(cr, panel, true);
}

// The hovered button's name (or a long name in full) in a box just above it,
// below it where there is no room above.
void Menu::Impl::drawTooltip(cairo_t* cr, int panel, double panelWidth) {
  // Not while stars are being chosen: it would cover what they are for.
  if (tooltip_ < 0 || tooltip_ >= static_cast<int>(buttons_.size()) ||
      buttons_[tooltip_].panel != panel || holding<RatingPress>())
    return;
  const Button& b = buttons_[tooltip_];
  constexpr int size = kTooltipSize;
  // A page shown alone hides the sources column: keep the box on the page.
  const double left = panel == kBrowser && pageAlone() ? kPageX : 0;
  const double maxW = std::min(1100.0, panelWidth - left - 20);
  PangoLayout* layout = pango_cairo_create_layout(cr);
  PangoFontDescription* font = pango_font_description_from_string(kFont);
  pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_layout_set_text(layout, b.tooltip.c_str(), -1);
  pango_layout_set_width(layout, static_cast<int>((maxW - 36) * PANGO_SCALE));
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  int textW = 0, textH = 0;
  pango_layout_get_pixel_size(layout, &textW, &textH);
  const double w = textW + 36, h = std::max(50, textH + 24);
  const double x = std::clamp(b.x + b.w / 2 - w / 2, left + 10, panelWidth - 10 - w);
  const double top = panel == kBrowser ? panelTop_ : 0;
  const double y = b.y - h - 8 >= top + 4 ? b.y - h - 8 : b.y + b.h + 8;
  drawFinish(cr, Finish::Tip, x, y, w, h, 12);
  if (panel == kBrowser) tooltipBox_[0] = x, tooltipBox_[1] = y, tooltipBox_[2] = w, tooltipBox_[3] = h;
  setColor(cr, palette().text);
  cairo_move_to(cr, x + 18, onPixel(y + (h - textH) / 2));
  pango_cairo_show_layout(cr, layout);
  pango_font_description_free(font);
  g_object_unref(layout);
}

// Paints panel backgrounds, replacing what was there (quicker than clearing
// and blending): their insides as their gradient, the rest from a cache of
// their edges and corners. Copying all of it would take as long as drawing
// a list at kRasterScale 2.
Palette Menu::Impl::palette() const { return paletteFor(accent_); }

const MenuFinishes::Behind* Menu::Impl::stripPanel() {
  if (!stripBehind_.paint)
    stripBehind_ = {kStripBodyY + kit::kPanelInset, kStripBodyY + kStripBodyHeight - kit::kPanelInset,
                    [this](cairo_t* cr) { paintStrip(cr); }};
  return &stripBehind_;
}

void Menu::Impl::paintStrip(cairo_t* cr) {
  paintFrame(cr, stripFrame_, kMainWidth, kMainHeight, {{0, kStripBodyY, kMainWidth, kStripBodyHeight}});
}

void Menu::Impl::paintFrame(cairo_t* cr, Frame& frame, int width, int height,
                      const std::vector<FrameBox>& panels) {
  constexpr int inset = static_cast<int>(kit::kPanelInset + kit::kPanelCorner) + 2;
  if (!frame.surface) frame.surface = rasterSurface(width, height);
  if (frame.panels != panels) {  // its edges again, as they are now
    frame.rows.assign(height, false);
    frame.panels = panels;
  }
  // Populate only the rows needed now, including on the first page.
  double x0, y0, x1, y1;
  cairo_clip_extents(cr, &x0, &y0, &x1, &y1);
  const int end = std::min(height, static_cast<int>(std::ceil(y1)));
  for (int row = std::max(0, static_cast<int>(std::floor(y0))); row < end;) {
    if (frame.rows[row]) {
      ++row;
      continue;
    }
    const int first = row;
    while (row < end && !frame.rows[row]) frame.rows[row++] = true;
    // Only the edges are copied from this cache below: each panel drawn
    // within the four rectangles of its edge alone, a third of the cost of
    // drawing it within one clip of everything but the panels' insides.
    cairo_t* c = cairo_create(frame.surface);
    // What the rows had for panels placed otherwise goes first.
    cairo_set_operator(c, CAIRO_OPERATOR_CLEAR);
    cairo_rectangle(c, 0, first, width, row - first);
    cairo_fill(c);
    cairo_set_operator(c, CAIRO_OPERATOR_OVER);
    for (const FrameBox& p : panels) {
      const int side = std::max(0, p.h - 2 * inset);
      const int edges[4][4] = {{p.x, p.y, p.w, inset},
                               {p.x, p.y + p.h - inset, p.w, inset},
                               {p.x, p.y + inset, inset, side},
                               {p.x + p.w - inset, p.y + inset, inset, side}};
      for (const auto& e : edges) {
        const int top = std::max(e[1], first), bottom = std::min(e[1] + e[3], row);
        if (bottom <= top || e[2] <= 0) continue;
        cairo_save(c);
        cairo_rectangle(c, e[0], top, e[2], bottom - top);
        cairo_clip(c);
        MenuFinishes::panel(c, p.x, p.y, p.w, p.h, kit::kPanelInset, kit::kPanelCorner, p.flat);
        cairo_restore(c);
      }
    }
    cairo_destroy(c);
  }
  // Inside its edge and the rounded corners, a panel is its gradient.
  cairo_save(cr);
  cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
  cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE);
  cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
  cairo_rectangle(cr, 0, 0, width, height);
  for (const FrameBox& p : panels)
    cairo_rectangle(cr, p.x + inset, p.y + inset, p.w - 2 * inset, p.h - 2 * inset);
  cairo_set_source_surface(cr, frame.surface, 0, 0);
  cairo_fill(cr);
  for (const FrameBox& p : panels)
    MenuFinishes::fillPanel(cr, p.x + inset, p.y + inset, p.x + p.w - inset, p.y + p.h - inset,
                            p.y + kit::kPanelInset, p.y + p.h - kit::kPanelInset, p.flat);
  cairo_restore(cr);
}

void Menu::Impl::paintBrowserFrame(cairo_t* cr) {
  if (pinPageShown()) {
    paintFrame(cr, browserFrame_, kBrowserWidth, kBrowserHeight, {pinBox()});
    return;
  }
  paintFrame(cr, browserFrame_, kBrowserWidth, kBrowserHeight,
             {{0, 0, menu_geometry::kSourcesWidthPx, kBrowserHeight},
              {kPageX, static_cast<int>(panelTop_), kPageWidth,
               kBrowserHeight - static_cast<int>(panelTop_), scrollBand()}});
}

MenuFinishes::Flat Menu::Impl::scrollBand() const {
  // Info's Stash column needs a flat band too, but doesn't shift the list.
  if (!listMoves() && !stashPage()) return {};
  if (page_ == Page::Files && network_.form.kind != SmbForm::Kind::None) return {};
  MenuFinishes::Flat band{list_.top - 2, list_.bottom};
  if (side_.w > 0) {
    band.top = std::min(band.top, side_.y);
    band.bottom = std::max(band.bottom, side_.y + side_.h);
  }
  return band;
}

void Menu::Impl::pressChanged(const HoverSpot& spot) {
  const auto b = std::find_if(buttons_.begin(), buttons_.end(), [&spot](const Button& c) {
    return c.spot() == spot;
  });
  // A key redraws itself as keyboard_.keyDown comes and goes (keyChanged()).
  if (b == buttons_.end() || !pressDrawn(*b) || b->keyCap) return;
  // Its shadow at rest goes as it is pushed in, and comes back.
  Finish finish = Finish::Raised;
  const double rest = buttonFinish(*b, finish) ? MenuFinishes::reach(finish) : 0;
  const double reach = std::max({rest, MenuFinishes::reach(Finish::Pressed), 2.0}) + 2;
  const double x0 = b->x - reach, y0 = b->y - reach, x1 = b->x + b->w + reach, y1 = b->y + b->h + reach;
  if (b->panel == kBrowser) {
    browserChanged(y0, y1, x0, x1);
    return;
  }
  stripChanged(x0, y0, x1, y1);
}

void Menu::Impl::stripChanged(double x0, double y0, double x1, double y1) {
  double box[4] = {x0, y0, x1, y1};
  for (int i = 0; i < stripParts_;) {
    double* p = stripPart_[i];
    const bool overlaps = box[0] <= p[2] && box[2] >= p[0] && box[1] <= p[3] && box[3] >= p[1];
    if (!overlaps && (stripParts_ < kStripParts || i < stripParts_ - 1)) {
      ++i;
      continue;
    }
    box[0] = std::min(box[0], p[0]), box[1] = std::min(box[1], p[1]);
    box[2] = std::max(box[2], p[2]), box[3] = std::max(box[3], p[3]);
    std::copy(stripPart_[stripParts_ - 1], stripPart_[stripParts_ - 1] + 4, p);
    --stripParts_;
    i = 0;  // the larger box may meet one already passed
  }
  std::copy(box, box + 4, stripPart_[stripParts_++]);
}

// The time, the fill and head, a stream's downloaded part: only where they
// changed since drawn. The clock: its box.
void Menu::Impl::tickBoxes(bool band, bool clock) {
  using namespace strip;
  if (clock)
    stripChanged(kLeft + kInset - 4, kTabsY - 4,
                 kLeft + kInset + textWidth("00:00", kClockSize, false) + 8, kTabsY + kTabsH + 4);
  const std::optional<BandMarks>& drawn = strip_.bandDrawn;
  if (view_.keyPicking || (!band && !(drawn && drawn->endTime))) return;
  const BandMarks now = bandMarks();
  if (!band && now.endsAt == drawn->endsAt) return;
  const double x = kLeft, w = kRight - kLeft;
  // Shadows and lit edges, and half of a held head.
  const double reach = std::max({MenuFinishes::reach(Finish::Sunk), MenuFinishes::reach(Finish::Filled),
                                 MenuFinishes::reach(Finish::Head)}) + 8;
  const double y0 = kBandY - reach, y1 = kBandY + kBandH + reach;
  if (!drawn || now.timeline != drawn->timeline || now.dragging != drawn->dragging ||
      now.of != drawn->of || now.titleRight != drawn->titleRight) {  // the title's room too
    stripChanged(x - reach, y0, x + w + reach, y1);
  } else {
    const BandMarks& was = *drawn;
    if (now.timeline && now.fraction != was.fraction) {
      double left = x + w * std::min(now.fraction, was.fraction) - reach;
      // The well is drawn whole under a fill that ends near its start.
      if ((now.covered > x + kit::kCorner) != (was.covered > x + kit::kCorner)) left = x - reach;
      stripChanged(left, y0, x + w * std::max(now.fraction, was.fraction) + reach, y1);
    }
    if (now.timeline && now.buffered != was.buffered) {
      const double low = std::min(now.buffered, was.buffered);
      // Its left end is rounded smaller while it is short.
      const double left = low < 2 * kit::kCorner + 2 ? x - reach : x + low - kit::kCorner - reach;
      stripChanged(left, y0, x + std::max(now.buffered, was.buffered) + reach, y1);
    }
    if (now.endsAt != was.endsAt) stripChanged(now.titleRight + 12, y0, x + w + reach, y1);
    else if (now.at != was.at)
      stripChanged(kRight - kInset - now.ofW - std::max(now.atW, was.atW) - 12, y0, x + w + reach, y1);
  }
  strip_.bandDrawn = now;
}

size_t Menu::Impl::stripLook() const {
  size_t h = std::hash<std::string>{}(strip_.infoText);
  const auto mix = [&h](size_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
  const std::hash<double> number;
  const std::hash<std::string> text;
  mix(number(strip_.infoX));
  mix(number(strip_.infoRight));
  for (const Button& b : buttons_) {
    if (b.panel != kMain) continue;
    for (const double v : {b.x, b.y, b.w, b.h, b.radius, b.iconSize, static_cast<double>(b.rating)})
      mix(number(v));
    for (const std::string* s : {&b.label, &b.detail, &b.tooltip, &b.caption, &b.badge}) mix(text(*s));
    mix(static_cast<size_t>(b.icon));
    unsigned flags = 0;
    for (const bool f : {b.selected, b.popup, b.raised, b.danger, b.dangerHover, b.bare, b.primary,
                         b.latched, b.disabled, b.crossed, b.on, b.hoverOnly})
      flags = flags << 1 | f;
    mix(flags);
    mix(static_cast<size_t>(b.part));
    mix(static_cast<size_t>(b.look) << 8 | static_cast<size_t>(b.fontSize));
  }
  return h;
}

size_t Menu::Impl::browserLook(double scroll, double page, double side, double notes) const {
  size_t h = static_cast<size_t>(page_) << 8 | static_cast<size_t>(dialog_);
  const auto mix = [&h](size_t v) { h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2); };
  const std::hash<double> number;
  const std::hash<std::string> text;
  for (const double v : {panelTop_, scroll, page, side, notes}) mix(number(v));
  mix(navigation_.stashCardY.has_value());
  if (navigation_.stashCardY) mix(number(*navigation_.stashCardY));
  // What the page draws besides its buttons: its heading, the folder, and
  // what a list shows in place of its rows.
  Icon state = Icon::None;
  std::string heading, hint;
  listState(state, heading, hint);
  for (const std::string* s : {&heading, &hint}) mix(text(*s));
  for (const std::string* s : {&pageHead_.title, &pageHead_.about, &pageHead_.status}) mix(text(*s));
  mix(static_cast<size_t>(state));
  if (page_ == Page::Files) {
    mix(text(directory()));
    mix(static_cast<size_t>(files_.kind) << 2 | static_cast<size_t>(stashFolders_.pick));
  }
  // ... and what it draws as pointed at or pressed (pointedParts()).
  if (tooltip_ >= 0 && tooltip_ < static_cast<int>(buttons_.size()) && buttons_[tooltip_].panel == kBrowser)
    for (const double v : {buttons_[tooltip_].x, buttons_[tooltip_].y}) mix(number(v));
  if (ratingHover_.active && ratingHover_.panel == kBrowser)
    for (const double v : {ratingHover_.x, ratingHover_.y, static_cast<double>(ratingHover_.rating)}) mix(number(v));
  if (pressSpot_.panel == kBrowser)
    for (const double v : {pressSpot_.x, pressSpot_.y}) mix(number(v));
  for (size_t i = 0; i < buttons_.size(); ++i) {
    const Button& b = buttons_[i];
    if (b.panel != kBrowser) continue;
    if (b.hoverOnly) mix(hovered_ == static_cast<int>(i) || hovered_ == static_cast<int>(i) - 1);
    for (const double v : {b.x, b.y, b.w, b.h, static_cast<double>(b.rating), static_cast<double>(b.sliderValue),
                           static_cast<double>(b.part == PartKind::Offline ? b.look : 0)})
      mix(number(v));
    for (const std::string* s : {&b.label, &b.detail, &b.thumbPath, &b.caption, &b.badge, &b.byline, &b.size,
                                 &b.date, &b.plays, &b.length, &b.sliderText})
      mix(text(*s));
    mix(static_cast<size_t>(b.icon) << 3 | static_cast<size_t>(b.selected) << 2 |
        static_cast<size_t>(b.disabled) << 1 | static_cast<size_t>(b.on));
  }
  return h;
}

bool Menu::Impl::browserReady() const {
  // Still to be drawn (beginUpdate() refused): the texture is the page before.
  if (!canvases_[kBrowser].texture() || dirty_) return false;
  if (!bands_) return true;
  const std::optional<size_t> shown = published_.known();
  return shown && drawingLook() == *shown;
}

// Scrolled as when its drawing began (redraw()).
size_t Menu::Impl::drawingLook() const {
  const BrowserBands& b = *bands_;
  if (!b.look)
    b.look = browserLook(begun_.offset + begun_.fraction, begun_.page, begun_.side, begun_.whatsNew);
  return *b.look;
}

// The playback strip.
void Menu::Impl::drawMain(cairo_t* cr) {
  const bool hidden = clipCovered(cr, kMain, kMainWidth, kMainHeight);
  paintStrip(cr);
  drawMainPage(cr);
  drawButtons(cr, kMain);
  if (hidden) cairo_restore(cr);
  drawPopups(cr, kMain);
  drawTooltip(cr, kMain, kMainWidth);
}

// The browser: the sources column and the page with its headings, labels
// and buttons; with nothing open in it, only a dialog.
void Menu::Impl::drawBrowser(cairo_t* cr) {
  if (page_ == Page::Main) {
    if (dialog_ != Dialog::None) drawDialog(cr);
    return;
  }
  if (drawLoupeOnly(cr)) return;
  const bool hidden = clipCovered(cr, kBrowser, kBrowserWidth, kBrowserHeight);
  paintBrowserFrame(cr);

  if (!pageAlone() && !pinPageShown() && navigation_.stashCardY) {  // the "Use Stash?" card's box
    groupFrame(cr, kNavLeft, *navigation_.stashCardY, kNavWidth, 124);
  }
  drawKeyboard(cr);
  // Headings and labels.
  if (const auto heading = pageKind().drawHeading) {
    heading(*this, cr);
  } else {
    drawGroups(cr);
    if (relaySettingsShown()) RelayPages::drawMarks(*this, cr);
    if (controlsShown()) drawControls(cr);
    if (page_ == Page::Settings && settingsPages_.section == SettingsSection::MediaServers &&
        settingsPages_.panel == SettingsPanel::Sections)
      drawServerSettings(cr);
  }

  drawButtons(cr, kBrowser);
  if (side_.w > 0 && side_.max > 0) {  // where the side column is, along its right edge, as a list's bar
    const double w = kScrollTrackW, x = side_.x + side_.w - w;
    drawFinish(cr, Finish::Sunk, x, side_.y, w, side_.h, w / 2);
    const double h = std::max(kScrollThumbMin, side_.h * side_.h / (side_.h + side_.max));
    const double y = side_.y + (side_.h - h) * side_.position / side_.max;
    cairo_pattern_t* fill = cairo_pattern_create_linear(0, y, 0, y + h);
    cairo_pattern_add_color_stop_rgba(fill, 0, 1, 1, 1, 0.34);
    cairo_pattern_add_color_stop_rgba(fill, 1, 1, 1, 1, 0.22);
    roundedRect(cr, x, y, w, h, w / 2);
    cairo_set_source(cr, fill);
    cairo_fill(cr);
    cairo_pattern_destroy(fill);
  }
  drawListStates(cr);
  if (hidden) cairo_restore(cr);
  drawLoupe(cr);
  if (dialog_ != Dialog::None)
    drawDialog(cr);
  else
    drawPopups(cr, kBrowser);
  drawTooltip(cr, kBrowser, kBrowserWidth);
}

void Menu::Impl::browserChanged(double y0, double y1, double x0, double x1) {
  if (setupShown()) {  // its keyboard and fields
    if (y0 <= 0 && y1 >= kBrowserHeight && x0 <= 0 && x1 >= kBrowserWidth)
      dirty_ = true;
    else
      SetupPages::damaged(*this, y0, y1, x0, x1);
    return;
  }
  const int first = std::max(0, static_cast<int>(std::floor(y0)));
  const int end = std::min(kBrowserHeight, static_cast<int>(std::ceil(y1)));
  const int left = std::max(0, static_cast<int>(std::floor(x0)));
  const int right = std::min(kBrowserWidth, static_cast<int>(std::ceil(x1)));
  if (first >= end || left >= right) return;
  // A page/catalog replacement cancels an unfinished drawing. Small live
  // changes wait until it is published, so they cannot keep restarting it.
  if (bands_ && first == 0 && end == kBrowserHeight && left == 0 && right == kBrowserWidth)
    dirty_ = true;
  browserFirst_ = browserDirty_ ? std::min(browserFirst_, first) : first;
  browserEnd_ = browserDirty_ ? std::max(browserEnd_, end) : end;
  browserLeft_ = browserDirty_ ? std::min(browserLeft_, left) : left;
  browserRight_ = browserDirty_ ? std::max(browserRight_, right) : right;
  Damage damage{left, first, right, end};
  for (size_t i = 0; i < browserDamage_.size();) {
    const Damage& d = browserDamage_[i];
    if (damage.x0 <= d.x1 && damage.x1 >= d.x0 && damage.y0 <= d.y1 && damage.y1 >= d.y0) {
      damage = {std::min(damage.x0, d.x0), std::min(damage.y0, d.y0),
                std::max(damage.x1, d.x1), std::max(damage.y1, d.y1)};
      browserDamage_.erase(browserDamage_.begin() + i);
      i = 0;
    } else {
      ++i;
    }
  }
  browserDamage_.push_back(damage);
  browserDirty_ = true;
}

void Menu::Impl::sliderChanged(MenuCommand::Type type, double below, int option) {
  for (const Button& b : buttons_)
    if (b.panel == kBrowser && b.slider == type && (option < 0 || b.sliderOption == option)) {
      double left = b.x, right = b.x + b.w;
      if (below > 0)  // Resolution's hint spans its settings group.
        for (const Group& g : groups_)
          if (b.x >= g.x && b.x + b.w <= g.x + g.w && b.y >= g.y && b.y < g.y + g.h) {
            left = g.x;
            right = g.x + g.w;
          }
      double loupe[4];
      if (loupeBox(loupe) && below <= 0) {
        // Magnify covers the field but what sticks out at either side.
        const double y0 = b.y - 4, y1 = b.y + b.h + 4;
        if (left - 4 < loupe[0]) browserChanged(y0, y1, left - 4, loupe[0]);
        if (right + 4 > loupe[0] + loupe[2]) browserChanged(y0, y1, loupe[0] + loupe[2], right + 4);
        continue;
      }
      browserChanged(b.y - 4, b.y + b.h + below + 4, left - 4, right + 4);
    }
}

void Menu::Impl::damagePointedParts(PointedPart (&pointedWas)[3], int pointedWasCount, bool listMoved,
                              bool sideMoved, std::vector<Damage>& pointed) {
  PointedPart now[3];
  const int count = pointedParts(now);
  const double listUp = listMoved && list_.drawn
                            ? (list_.offset + list_.fraction - *list_.drawn) * list_.rowHeight
                            : 0;
  const double sideUp = sideMoved && side_.drawn ? side_.position - *side_.drawn : 0;
  for (int i = 0; i < pointedWasCount; ++i) {
    const double up = pointedWas[i].scrolls ? listUp : pointedWas[i].side ? sideUp : 0;
    pointedWas[i].y0 -= up;
    pointedWas[i].y1 -= up;
  }
  const auto add = [&](const PointedPart& p, const PointedPart* others, int n) {
    for (int i = 0; i < n; ++i)
      if (p.x0 == others[i].x0 && p.y0 == others[i].y0 && p.x1 == others[i].x1 && p.y1 == others[i].y1)
        return;
    const Damage d{std::max(0, static_cast<int>(std::floor(p.x0))), std::max(0, static_cast<int>(std::floor(p.y0))),
                   std::min(kBrowserWidth, static_cast<int>(std::ceil(p.x1))),
                   std::min(kBrowserHeight, static_cast<int>(std::ceil(p.y1)))};
    if (d.x0 < d.x1 && d.y0 < d.y1) pointed.push_back(d);
  };
  for (int i = 0; i < pointedWasCount; ++i) add(pointedWas[i], now, count);
  for (int i = 0; i < count; ++i) add(now[i], pointedWas, pointedWasCount);
}

void Menu::Impl::redrawStrip(bool stripAll, bool onlyTime) {
  int first = 0, end = 0;
  shownRows(kMain, first, end);
  // What a list or tooltip left above the body shows at the panel's top
  // edge (its filtering and smaller mip levels): cleared once it goes.
  const bool clearAbove = first >= kStripBodyY && stripAboveDrawn_;
  stripAboveDrawn_ = first < kStripBodyY;
  Damage boxes[kStripParts + 1];
  int count = 0;
  if (stripAll) {
    boxes[count++] = {0, first, kMainWidth, end};
  } else {
    for (int i = 0; i < stripParts_; ++i) {
      const double* p = stripPart_[i];
      Damage d{std::max(0, static_cast<int>(std::floor(p[0]))), std::max(first, static_cast<int>(std::floor(p[1]))),
               std::min(kMainWidth, static_cast<int>(std::ceil(p[2]))), std::min(end, static_cast<int>(std::ceil(p[3])))};
      if (d.x0 >= d.x1 || d.y0 >= d.y1) continue;
      // Whole pixels apart may meet: one box, so no pixel is drawn twice.
      for (int j = 0; j < count;) {
        const Damage& o = boxes[j];
        if (d.x0 < o.x1 && o.x0 < d.x1 && d.y0 < o.y1 && o.y0 < d.y1) {
          d = {std::min(d.x0, o.x0), std::min(d.y0, o.y0), std::max(d.x1, o.x1), std::max(d.y1, o.y1)};
          boxes[j] = boxes[--count];
          j = 0;
        } else {
          ++j;
        }
      }
      boxes[count++] = d;
    }
  }
  if (clearAbove) boxes[count++] = {0, 0, kMainWidth, kStripBodyY};
  if (count > 0) {
    cairo_t* cr = canvases_[kMain].cr();
    cairo_save(cr);
    for (int i = 0; i < count; ++i)
      cairo_rectangle(cr, boxes[i].x0, boxes[i].y0, boxes[i].x1 - boxes[i].x0, boxes[i].y1 - boxes[i].y0);
    cairo_clip(cr);
    drawMain(cr);  // its frame replaces what was there
    cairo_restore(cr);
    const CairoCanvas::Show show =
        onlyTime && !clearAbove ? CairoCanvas::Show::WithNextFrame : CairoCanvas::Show::Now;
    for (int i = 0; i < count; ++i)
      canvases_[kMain].upload(boxes[i].y0, boxes[i].y1, boxes[i].x0, boxes[i].x1, show);
  }
  if (stripAll && !view_.keyPicking) {
    strip_.bandDrawn = bandMarks();
  }
}

void Menu::Impl::shiftSideOrDraw() {
  if (!shiftSide()) {  // its columns alone
    drawBrowserPart(static_cast<int>(side_.y) - 4, static_cast<int>(side_.y + side_.h) + 4,
                    static_cast<int>(side_.x) - 4, static_cast<int>(side_.x + side_.w) + 4);
    side_.drawn = side_.position;
  }
}

bool Menu::Impl::shiftContent() {
  return dialog_ == Dialog::WhatsNew ? shiftWhatsNew() : shiftList();
}

void Menu::Impl::drawBrowserParts(const std::vector<Damage>& parts) {
  for (const Damage& d : parts) drawBrowserPart(d.y0, d.y1, d.x0, d.x1);
}

bool Menu::Impl::shiftAndDrawChanges(const std::vector<Damage>& damage, const std::vector<Damage>& pointed,
                                     bool listMoved, bool sideMoved) {
  const std::optional<double> drawn = dialog_ == Dialog::WhatsNew ? whatsNew_.drawn : list_.drawn;
  const double listUp = !drawn                         ? 0
                        : dialog_ == Dialog::WhatsNew ? whatsNew_.scroll - *drawn
                                                      : (list_.offset + list_.fraction - *drawn) * list_.rowHeight;
  const double sideUp = side_.drawn ? side_.position - *side_.drawn : 0;
  if (sideMoved) shiftSideOrDraw();
  if (!listMoved || shiftContent()) {
    const int reach = static_cast<int>(std::ceil(std::max(std::abs(listUp), std::abs(sideUp))));
    for (const Damage& d : damage)
      drawBrowserPart(std::max(0, d.y0 - reach), std::min(kBrowserHeight, d.y1 + reach), d.x0,
                      d.x1);
    drawBrowserParts(pointed);
    return true;
  }
  return false;
}

void Menu::Impl::replaceBrowser(bool asked) {
  if (asked) published_.forget();  // not drawn into the texture shown meanwhile
  if (!canvases_[kBrowser].beginUpdate()) {
    dirty_ = true;
    return;
  }
  // All of it drawn anew, a band at a time: what its pictures and logos
  // show is what the bands paint (pictureOf(), drawStudioMark()).
  shownPictures_.clear();
  logosComing_.clear();
  BrowserBands& b = bands_.emplace();
  begun_.view = view_;
  begun_.copies.take(begun_.view);
  begun_.offset = list_.offset;
  begun_.fraction = list_.fraction;
  begun_.side = side_.position;
  begun_.page = pageScroll_;
  begun_.whatsNew = whatsNew_.scroll;
  b.box = browserBox();
  // From the panel's top (a little above, the edge's margin clear).
  b.row = std::max(0, b.box.y - static_cast<int>(kit::kSpace));
  if (pinPageShown() && dialog_ == Dialog::None) {
    // Small enough for one go: a press shows before the next one.
    drawBrowserPart(b.box.y, b.box.y + b.box.h, b.box.x, b.box.x + b.box.w);
    publishBands();
  }
}

void Menu::Impl::redraw() {
  if (setupShown()) {
    SetupPages::redraw(*this);
    return;
  }
  const bool all = dirty_;
  // A pressed control (pressChanged()), the second ticking over and the
  // clock's minute (tickBoxes()) redraw only their boxes.
  bool stripAll = all || stripDirty_;
  const bool bandTicked = strip_.bandTick != Strip::BandTick::None, clockTicked = strip_.clockTicked;
  const bool released = strip_.bandTick == Strip::BandTick::Release;
  const bool ticked = bandTicked || clockTicked;
  bool strip = stripAll || stripParts_ > 0 || ticked;
  const bool asked = browserDirty_ || list_.moved || side_.moved;
  const bool browser = all || (!bands_ && asked);
  // A browser change alone redraws and uploads only its rows; scrolling alone
  // moves the list (or the side column) on the GPU (shiftList(), shiftSide()).
  int first = all ? 0 : browserFirst_, end = all ? kBrowserHeight : browserEnd_;
  const bool fullWidth = all || list_.moved || side_.moved;
  const int left = fullWidth ? 0 : browserLeft_, right = fullWidth ? kBrowserWidth : browserRight_;
  const bool movedOnly = (list_.moved || side_.moved) && !all && !browserDirty_;
  const bool listMoved = list_.moved, sideMoved = side_.moved;
  if (movedOnly) first = kBrowserHeight, end = 0;
  if (list_.moved) {
    if (dialog_ == Dialog::WhatsNew) {
      const WhatsNewBox box = whatsNewBox();
      first = std::min(first, static_cast<int>(box.y) - 4);
      end = std::max(end, static_cast<int>(box.y + box.h) + 4);
    } else {
      first = std::min(first, static_cast<int>(list_.top) - 4);
      end = std::max(end, static_cast<int>(list_.bottom) + 4);
    }
  }
  if (side_.moved && !movedOnly) {
    first = std::min(first, static_cast<int>(side_.y) - 4);
    end = std::max(end, static_cast<int>(side_.y + side_.h) + 4);
  }
  dirty_ = stripDirty_ = strip_.clockTicked = false;
  strip_.bandTick = Strip::BandTick::None;
  std::vector<Damage> damage;
  if (browser) {
    browserDirty_ = list_.moved = side_.moved = false;
    damage.swap(browserDamage_);
  }
  const bool tipOnBrowser = tooltip_ >= 0 && tooltip_ < static_cast<int>(buttons_.size()) &&
                            buttons_[tooltip_].panel == kBrowser;
  const bool tipOnStrip = tooltip_ >= 0 && tooltip_ < static_cast<int>(buttons_.size()) &&
                          buttons_[tooltip_].panel == kMain;
  // Laid out again, the strip's controls must look as they were drawn for
  // the second or the minute to redraw only their boxes.
  const size_t look = !stripAll && ticked ? stripLook() : 0;
  // My presets' button takes a row of its own or not as its name changes
  // (layoutPresetGroup()), moving what is under it in its column.
  const bool presets = browser && !all && page_ == Page::VideoSettings && settingsPages_.presetBox[2] > 0;
  const double presetWas[4] = {settingsPages_.presetBox[0], settingsPages_.presetBox[1], settingsPages_.presetBox[2], settingsPages_.presetBox[3]};
  const double columnWas = presets ? presetColumnBottom() : 0;
  PointedPart pointedWas[3];
  const int pointedWasCount = browser ? pointedParts(pointedWas) : 0;
  layout(browser);
  if (!stripAll && ticked && stripLook() != look) stripAll = true;
  // The panel or its flat band moved: all of it again.
  const bool whole = all || (browser && !(browserBox() == drawnBrowser_));
  if (presets && !whole && settingsPages_.presetBox[2] > 0 &&
      (settingsPages_.presetBox[1] != presetWas[1] || settingsPages_.presetBox[3] != presetWas[3])) {
    const double y0 = std::min(settingsPages_.presetBox[1], presetWas[1]) - 4;
    const double y1 = std::max(presetColumnBottom(), columnWas) + 4;
    const double x0 = std::min(settingsPages_.presetBox[0], presetWas[0]) - 4;
    const double x1 = std::max(settingsPages_.presetBox[0] + settingsPages_.presetBox[2], presetWas[0] + presetWas[2]) + 4;
    damage.swap(browserDamage_);  // drawn now, with the rest
    browserChanged(y0, y1, x0, x1);
    damage.swap(browserDamage_);
    browserDirty_ = false;
    first = std::min(first, std::max(0, static_cast<int>(std::floor(y0))));
    end = std::max(end, std::min(kBrowserHeight, static_cast<int>(std::ceil(y1))));
  }
  // Hover index refers to the new layout.
  if (!bands_ || all) {
    hovered_ = pointerPanel_ >= 0 && !listDragging() ? buttonAt(pointerPanel_, pointerX_, pointerY_)
                                                     : -1;
    // What moved under a still pointer (a list scrolled) isn't entered
    // (feelHover()), as on setup's pages.
    if (browser && pointerPanel_ == kBrowser)
      hoverSpot_ = hovered_ >= 0 ? buttons_[hovered_].spot() : HoverSpot{};
    if (tooltip_ != hovered_) {
      // Its box goes too: drawn above a list's first row it is over the tools
      // row, which a list moved on the GPU doesn't redraw.
      if (tipOnBrowser) {
        const double reach = MenuFinishes::reach(Finish::Tip);
        const double* box = tooltipBox_;
        browserChanged(box[1] - reach, box[1] + box[3] + reach, box[0] - reach, box[0] + box[2] + reach);
      }
      // Its rows above the body go with it (shownRows()), so the strip is
      // drawn again, also when only the browser asked for this redraw.
      if (tipOnStrip) strip = stripAll = true;
      tooltip_ = -1;
    }
  }
  // What shows only while pointed at went with its row as the list moved, or
  // is on another row now: drawn again where it went and where it is, after
  // the move.
  std::vector<Damage> pointed;
  if (browser && !whole) {
    damagePointedParts(pointedWas, pointedWasCount, listMoved, sideMoved, pointed);
  }

  // Nothing but time passing: its boxes can wait for the next frame drawn anyway.
  const bool onlyTime = !stripAll && ticked && stripParts_ == 0 && !released;
  if (!stripAll && ticked) tickBoxes(bandTicked, clockTicked);
  if (panelShown(kMain) && strip) {  // only its rows shown now
    redrawStrip(stripAll, onlyTime);
  }
  stripParts_ = 0;
  if (!panelShown(kBrowser)) {
    // Changes asked of it are dropped, and so are those while it is hidden
    // after the redraw that hid it: what its texture shows is not known.
    if (browser && (asked || browserHidden_)) published_.forget();
    browserHidden_ = true;
    bands_.reset();
    return;
  }
  browserHidden_ = false;
  if (!browser) return;
  if (movedOnly && !whole) {
    if (sideMoved) shiftSideOrDraw();
    if (!listMoved || shiftContent()) {
      drawBrowserParts(pointed);
      return;
    }
  }
  int area = 0;
  for (const Damage& d : damage) area += (d.x1 - d.x0) * (d.y1 - d.y0);
  // Scrolled while something else changed (a tooltip went, a cover came):
  // the list still moves on the GPU, and the changes are drawn after it,
  // where they were and where it took them.
  if (!whole && !movedOnly && (listMoved || sideMoved) &&
      area <= kBrowserWidth * kBrowserHeight / 4) {
    if (shiftAndDrawChanges(damage, pointed, listMoved, sideMoved)) return;
  }
  if (whole || (!listMoved && !sideMoved && area > kBrowserWidth * kBrowserHeight / 4)) {
    replaceBrowser(asked);
    return;
  }
  if (!fullWidth) {
    drawBrowserParts(damage);
  } else {
    drawBrowserPart(first, end, left, right);
  }
  drawBrowserParts(pointed);
  if (first <= list_.top - 2 && end >= list_.bottom) list_.drawn = list_.offset + list_.fraction;
  if (side_.w > 0 && first <= side_.y - 2 && end >= side_.y + side_.h) side_.drawn = side_.position;
  if (dialog_ == Dialog::WhatsNew && fullWidth) whatsNew_.drawn = whatsNew_.scroll;
}

// Draws the browser's rows [y0, y1) and columns [x0, x1) and uploads them.
void Menu::Impl::drawBrowserPart(int y0, int y1, int x0, int x1) {
  CairoCanvas& canvas = canvases_[kBrowser];
  cairo_t* cr = canvas.cr();
  if (!bands_) published_.drawnInPlace();
  cairo_save(cr);
  cairo_rectangle(cr, x0, y0, x1 - x0, y1 - y0);
  cairo_clip(cr);
  // A dialog alone is drawn on nothing; pages' frames replace what was there.
  if (page_ == Page::Main) canvas.clear(y0, y1);
  drawBrowser(cr);
  cairo_restore(cr);
  canvas.upload(y0, y1, x0, x1);
}

void Menu::Impl::drawNextBand() {
  BrowserBands& b = *bands_;
  const int end = std::min(b.row + 128, kBrowserHeight);
  {
    DrawnAsBegun drawn(*this, begun_);
    drawBrowserPart(b.row, end, 0, kBrowserWidth);
  }
  b.row = end;
  if (end == kBrowserHeight) publishBands();
}

void Menu::Impl::publishBands() {
  const BrowserBands& b = *bands_;
  canvases_[kBrowser].finishUpdate();
  published_.publish(drawingLook());
  drawnBrowser_ = b.box;
  list_.drawn = begun_.offset + begun_.fraction;
  side_.drawn = begun_.side;
  if (dialog_ == Dialog::WhatsNew) whatsNew_.drawn = begun_.whatsNew;
  bands_.reset();
}

void Menu::Impl::DrawnAsBegun::swap() {
  std::swap(menu_.view_, begun_.view);
  std::swap(menu_.list_.offset, begun_.offset);
  std::swap(menu_.list_.fraction, begun_.fraction);
  std::swap(menu_.side_.position, begun_.side);
  std::swap(menu_.pageScroll_, begun_.page);
  std::swap(menu_.whatsNew_.scroll, begun_.whatsNew);
}

// Scrolling a folder's (or the library's) list or thumbnails: the texture's
// list moves on the GPU, and only the rows that come into view and the scroll
// bar's track are drawn. Drawing and uploading all of it at kRasterScale 2
// would take most of a frame. False if the list can't be moved: something is
// over it, or it moved by a part of a pixel or by more than it shows.
bool Menu::Impl::shiftList() {
  if (!listMoves() || dialog_ != Dialog::None || holding<RatingPress>() || !list_.drawn)
    return false;
  if (tooltip_ >= 0 && tooltip_ < static_cast<int>(buttons_.size()) &&
      buttons_[tooltip_].panel == kBrowser)
    return false;
  for (const Button& b : buttons_)
    if (b.popup && b.panel == kBrowser) return false;
  const double position = list_.offset + list_.fraction;
  const double up = (position - *list_.drawn) * list_.rowHeight;  // layout pixels the list moves up
  const double pixels = up * menu_geometry::kRasterScale;
  const int y0 = static_cast<int>(list_.top) - 2, y1 = static_cast<int>(list_.bottom);
  if (std::abs(pixels - std::round(pixels)) > 1e-3 || std::abs(up) >= y1 - y0 - 1) return false;
  // Left of the scroll bar, all of what scrolls: rows, cards and their buttons,
  // the playing one's shadow (clear of the page's rounded corners).
  const int x0 = static_cast<int>(std::floor(list_.left - kListShadowX));
  const int x1 = static_cast<int>(std::ceil(list_.right - kListRightCut));
  canvases_[kBrowser].shiftUp(x0, y0, x1, y1, up);
  // A stationary overlay moved along with the pixels beneath it. Repaint
  // its old and new footprints, not the intervening rows on a fast scroll.
  if (list_.fixed) {
    const auto& box = *list_.fixed;
    const int first = std::max(y0, int(std::floor(box.y0 - up)));
    const int last = std::min(y1, int(std::ceil(box.y1 - up)));
    if (first <= box.y1 && last >= box.y0) {
      drawBrowserPart(std::min(first, box.y0), std::max(last, box.y1), box.x0, box.x1);
    } else {
      if (first < last) drawBrowserPart(first, last, box.x0, box.x1);
      drawBrowserPart(box.y0, box.y1, box.x0, box.x1);
    }
  }
  if (up > 0)
    drawBrowserPart(static_cast<int>(std::floor(y1 - up)), y1, x0, x1);
  else
    drawBrowserPart(y0, static_cast<int>(std::ceil(y0 - up)), x0, x1);
  // Only the track's columns (the rows end well left of them, drawButtons()),
  // and of them only where the thumb was and is now: the track near the
  // panel's edge is costly to paint whole on every step.
  for (const Button& b : buttons_)
    if (b.panel == kBrowser && b.part == PartKind::Scrollbar) {
      double tx = 0, tw = 0, thumbY = 0, thumbH = 0;
      scrollbarTrack(b, tx, tw);
      scrollbarThumb(b, thumbY, thumbH);
      const ScrollExtent e = scrollExtent(&b);
      const double range = e.total - e.shown;
      const double was =
          b.y + (b.h - thumbH) * (range > 0 ? std::clamp(*list_.drawn / range, 0.0, 1.0) : 0.0);
      double top = std::max(b.y, std::min(was, thumbY));
      double bottom = std::min(b.y + b.h, std::max(was, thumbY) + thumbH);
      const bool pressed = drawnPressed(b);
      if (pressed && pressShrinks(b)) {  // held, drawn shrunk about its middle (drawButtons())
        const double middle = b.y + b.h / 2;
        top = middle + (top - middle) * kPressedScale;
        bottom = middle + (bottom - middle) * kPressedScale;
      }
      drawBrowserPart(static_cast<int>(std::floor(top)) - 1, static_cast<int>(std::ceil(bottom)) + 1,
                      static_cast<int>(std::floor(tx)) - 1, static_cast<int>(std::ceil(tx + tw)) + 1);
      // Held, its pushed-in surface reaches into the columns the rows moved in.
      if (pressed && b.x < x1) drawBrowserPart(y0, y1, static_cast<int>(std::floor(b.x)) - 1, x1);
    }
  list_.drawn = position;
  return true;
}

// The side column, as shiftList(): its texture pixels move up by what it
// scrolled, and only what comes into view is drawn.
bool Menu::Impl::shiftSide() {
  if (side_.w <= 0 || dialog_ != Dialog::None || !side_.drawn) return false;
  if (tooltip_ >= 0 && tooltip_ < static_cast<int>(buttons_.size()) &&
      buttons_[tooltip_].panel == kBrowser)
    return false;
  for (const Button& b : buttons_)
    if (b.popup && b.panel == kBrowser) return false;
  const double up = side_.position - *side_.drawn;
  const double pixels = up * menu_geometry::kRasterScale;
  const int y0 = static_cast<int>(side_.y), y1 = static_cast<int>(side_.y + side_.h);
  if (std::abs(pixels - std::round(pixels)) > 1e-3 || std::abs(up) >= y1 - y0 - 1) return false;
  const int x0 = static_cast<int>(side_.x), x1 = static_cast<int>(side_.x + side_.w);
  canvases_[kBrowser].shiftUp(x0, y0, x1, y1, up);
  if (up > 0)
    drawBrowserPart(static_cast<int>(std::floor(y1 - up)), y1, x0, x1);
  else
    drawBrowserPart(y0, static_cast<int>(std::ceil(y0 - up)), x0, x1);
  // Where it is, along its right edge, clear of the rows.
  drawBrowserPart(y0, y1, x1 - static_cast<int>(kScrollTrackW) - 1, x1);
  side_.drawn = side_.position;
  return true;
}

Vec3 Menu::Impl::panelLight() const {
  constexpr int kColumns = 12, kRows = 8;  // pixels read from each panel, evenly spread
  Vec3 sum{};
  float area = 0;
  for (PanelId id : {kMain, kBrowser, kSetup}) {
    if (!panelShown(id)) continue;
    const CairoCanvas& canvas = id == kSetup ? *setup_->canvas : canvases_[id];
    cairo_surface_t* surface = canvas.surface();
    if (!surface || !canvas.texture()) continue;
    cairo_surface_flush(surface);
    const auto* pixels = cairo_image_surface_get_data(surface);
    const int width = cairo_image_surface_get_width(surface);
    const int height = cairo_image_surface_get_height(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    int left, right, top, bottom;
    shownColumns(id, left, right);
    shownRows(id, top, bottom);
    left = std::clamp(left, 0, canvas.width());
    right = std::clamp(right, left, canvas.width());
    top = std::clamp(top, 0, canvas.height());
    bottom = std::clamp(bottom, top, canvas.height());
    const float weight = float(right - left) * (bottom - top);
    if (weight == 0) continue;
    area += weight;
    // Cairo ARGB32 is premultiplied. Transparent margins give off no light.
    // Square the display values as a cheap approximation to linear light.
    for (int y = 0; y < kRows; ++y) {
      const int sy = (top + (bottom - top) * (2 * y + 1) / (2 * kRows)) * height / canvas.height();
      const auto* row = reinterpret_cast<const uint32_t*>(pixels + sy * stride);
      for (int x = 0; x < kColumns; ++x) {
        const int sx = (left + (right - left) * (2 * x + 1) / (2 * kColumns)) * width / canvas.width();
        const uint32_t p = row[sx];
        Vec3 rgb{float((p >> 16) & 255), float((p >> 8) & 255), float(p & 255)};
        sum = sum + Vec3{rgb.x*rgb.x, rgb.y*rgb.y, rgb.z*rgb.z} * weight;
      }
    }
  }
  return area > 0 ? sum * (1.f / (area * kColumns * kRows * 255 * 255)) : Vec3{};
}

const Texture* Menu::Impl::texture(PanelId panel) {
  // Uploads that waited too long for a frame were dropped: all of it again.
  for (CairoCanvas& canvas : canvases_)
    if (canvas.takeLost()) {
      dirty_ = true;
      if (&canvas == &canvases_[kBrowser]) published_.forget();
      // A clear of the room above the strip's body may have been dropped.
      if (&canvas == &canvases_[kMain]) stripAboveDrawn_ = true;
    }
  if (panel == kSetup) {
    if (setup_->canvas->takeLost()) dirty_ = true;
    if (dirty_ || !setup_->damage.empty()) redraw();
    if (setup_->row >= 0) SetupPages::drawBand(*this);
    return setup_->canvas->texture();
  }
  const bool starting = dirty_;
  if (dirty_ || stripDirty_ || stripParts_ > 0 || strip_.bandTick != Strip::BandTick::None ||
      strip_.clockTicked || (panel == kBrowser && !bands_ && (browserDirty_ || list_.moved || side_.moved)))
    redraw();
  if (panel == kBrowser) {
    if (bands_ && !starting) {
      drawNextBand();
    } else if (!bands_ && !dirty_) {
      updatePreview();  // a new layout may have moved another tile under the pointer
      if (browserDirty_) redraw();
      if (stash_ && preview_ && stash_->preview().update()) drawPreview();
    }
  }
  // Drawn in place with nothing left to draw (and no preview frame, until
  // its stop is drawn): the texture is the page as it is.
  if (published_.unsettled() && !bands_ && !dirty_ && !browserDirty_ && !list_.moved && !side_.moved &&
      !preview_ && panelShown(kBrowser))
    published_.settle(browserLook(list_.offset + list_.fraction, pageScroll_, side_.position, whatsNew_.scroll));
  return canvases_[panel].texture();
}
