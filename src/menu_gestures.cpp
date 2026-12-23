// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Settings' Controls, its Gestures view: the gestures' list under the
// controllers, and the editor a row or Add gesture opens: first the buttons
// (held on the controller, then let go), then the value.

#include "menu_controls.h"

#include "menu_parts.h"

#include <pango/pangocairo.h>

#include <cmath>
#include <cstdio>

using namespace controls_page;

namespace {

using Part = ControlsPage::Part;
using Editor = ControlsPage::Editor;
using Step = Editor::Step;
using GestureNotice = ControlsPage::GestureNotice;
// A gesture's row: its controls' glyphs (right-aligned to at least
// kGestureGlyphsW), a + between them, the movement, the twist's mark.
constexpr double kGestureGlyphsW = 104, kRowGlyph = 36, kGlyphGap = 6, kTurn = 26;
constexpr int kMoveSize = 22;
// The editor: wider than the chooser for its drawings; the first step's
// drawings and what is held between them, the second's hands well.
constexpr double kEditorW = 1100, kEditorDrawW = 300, kEditorDrawH = 400;
constexpr double kHeldGlyph = 60, kHeldBoxH = 120, kHandsH = 48;
constexpr int kHeldNameSize = 28;
// What is held, smaller where it doesn't fit the well in one line.
constexpr double kHeldGlyphSmall = 44;
constexpr int kHeldNameSmall = 22;

// A gesture row's control's name, where its glyph is missing.
std::string gestureControlName(const Part& p, size_t i, const ControlsPageStrings& cp) {
  return p.names[i].empty() ? std::string(glyphName(p.glyphs[i], cp)) : p.names[i];
}

bool hasGlyph(const ControllerArt* art, const std::string& name) {
  if (!art) return false;
  const auto it = art->glyphs.find(name);
  return it != art->glyphs.end() && it->second;
}

// A gesture's movement word, unless its last control's name (shown where
// its glyph isn't) already says it.
std::string shownMove(const Part& p, bool lastGlyph) {
  return p.moveNamed && !lastGlyph ? std::string() : p.move;
}

// A gesture's row: the space between its parts, and where what it does
// ends (a user's just before its remove ×, a button inside its end).
constexpr double kRemoveW = 44, kRemoveInset = 4;
double gestureGap(const Part& p) { return p.fixed ? 12 : 10; }
double gestureEnd(const Part& p) {
  return p.x + p.w - (p.fixed ? kit::kSpace : kRemoveInset + kRemoveW + kit::kSpacePiece);
}

}  // namespace

// The Gestures view: the page's list layout, under the Left, Either and
// Right controller headings. Either's column starts with the gestures that
// can't be changed (flush, dim), then the user's for either controller, and
// ends with Add gesture; the side columns have the user's for that hand.
// Each user's row is raised, an × at its end removes it.
void Menu::Impl::layoutGestureList(double y0) {
  ControlsPage& c = *controls_;
  const Strings& t = text();
  const GesturePageStrings& gp = t.gesturePage;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  const std::vector<Gesture>& list = v.gestures->list(type);
  const char* headings[3] = {t.controls.left, t.controls.either, t.controls.right};
  const std::vector<FixedGesture> fixed = fixedGestures(type, t);
  const size_t first = c.parts.size();
  for (int col = 0; col < 3; ++col) {
    const double x = PageLayout::columnX(col) + kit::kGroupPadX, w = PageLayout::kColumnW - 2 * kit::kGroupPadX;
    c.headings.push_back(headings[col]);
    c.headingX.push_back(x + kit::kSpace);
    double y = y0 + kListHeadingH;
    if (col == 1)
      for (const FixedGesture& f : fixed) {
        Part part;
        part.kind = Part::Gesture;
        part.fixed = true;
        part.x = x, part.y = y, part.w = w, part.h = kRow;
        part.glyphs = f.glyphs;
        part.names.assign(f.glyphs.size(), "");
        if (f.turn) part.word = f.move;  // Horizon: the trigger's drag, then + twist
        else part.move = f.move;
        part.plus = f.plus || f.turn;
        part.turn = f.turn;
        part.moveNamed = f.clicks;  // the stick click's name says the click
        part.text = f.name, part.how = f.where;
        c.parts.push_back(part);
        Button b;
        b.panel = kBrowser;
        b.x = x, b.y = y, b.w = w, b.h = kRow;
        b.staticText = b.disabled = true;
        b.action = [] { return MenuCommand{}; };
        b.tooltip = printed(gp.fixedTip, f.tip);
        buttons_.push_back(b);
        y += kPitch;
      }
    for (size_t i = 0; i < list.size(); ++i) {
      const Gesture& g = list[i];
      if (gestureColumn(g) != col) continue;
      const int hand = gestureHand(g);
      Part part;
      part.kind = Part::Gesture;
      part.x = x, part.y = y, part.w = w, part.h = kRow;
      for (const Control control : gestureControls(g)) {
        part.glyphs.push_back(controlGlyphName(type, hand, control));
        part.names.push_back(controlName(type, hand, control, !part.names.empty(), t));
      }
      part.plus = part.turn = true;
      part.text = gestureValueLabel(g.value, t), part.how = gestureWhere(g.value, t);
      part.hands = g.hands;
      // A button of it that chooses: it does nothing (faint), and says why.
      Control chooser = Control::Count;
      int chooserHand = hand;
      for (int h = 0; h < 2 && chooser == Control::Count; ++h)
        if (g.hands >> h & 1) chooser = choosingButton(*v.map, type, chooserHand = h, g);
      part.faint = chooser != Control::Count;
      // A tap of its one button still does that button's job.
      const Job tap = g.controls() == 1 && g.first != Control::Grip ? v.map->job(type, hand, g.first) : Job::None;
      const std::string name = gestureName(type, g, t, true);
      Button b;
      b.panel = kBrowser;
      b.x = x, b.y = y, b.w = w, b.h = kRow;
      b.radius = kit::kCorner;
      const std::string tapJob = jobLabel(tap, t, v.skipSeconds, v.bigSkipSeconds);
      b.tooltip = capitalized(tap == Job::None || part.faint ? printed(gp.rowTip, name, part.text)
                                                             : printed(gp.rowTapTip, name, part.text, tapJob));
      if (part.faint) b.tooltip += " " + printed(gp.choosesTip, controlName(type, chooserHand, chooser, true, t));
      b.part = PartKind::Control, b.look = static_cast<int>(c.parts.size());
      b.action = [this, i] {
        openGestureEditor(i);
        return MenuCommand{};
      };
      buttons_.push_back(b);
      c.parts.push_back(part);
      Button remove = iconButton(Icon::Close, [this, i, g, type, before = v.gestures->listLine(type)] {
        controls_->notice = GestureNotice{g, g.value, GestureValue::Count, before};
        MenuCommand cmd;
        cmd.type = MenuCommand::RemoveGesture;
        cmd.option = static_cast<int>(type);
        cmd.value = static_cast<double>(i);
        return cmd;
      });
      remove.panel = kBrowser;
      remove.bare = remove.dimInk = true;
      remove.w = remove.h = kRemoveW;
      remove.x = x + w - kRemoveInset - remove.w, remove.y = y + (kRow - remove.h) / 2;
      remove.iconSize = 24;
      remove.radius = 10;
      remove.tooltip = gp.removeTip;
      buttons_.push_back(remove);
      y += kPitch;
    }
    if (col == 1) {
      const bool full = list.size() >= kMaxGestures;
      Part part;
      part.kind = Part::Add;
      part.x = x, part.y = y, part.w = w, part.h = kRow;
      part.text = gp.add;
      Button b;
      b.panel = kBrowser;
      b.x = x, b.y = y, b.w = w, b.h = kRow;
      b.radius = kit::kCorner;
      b.disabled = full;
      b.tooltip = full ? printed(gp.fullTip, kMaxGestures) : gp.addTip;
      b.part = PartKind::Control, b.look = static_cast<int>(c.parts.size());
      b.action = [this] {
        openGestureEditor(std::nullopt);
        return MenuCommand{};
      };
      buttons_.push_back(b);
      c.parts.push_back(part);
    }
  }
#ifndef NDEBUG
  // Every row's name whole with SteamVR's glyphs, and the fixed ones' also
  // without them (the controls' names instead, wider); where it works may
  // give way. A user's own without glyphs may be shortened: two long names
  // and a long value are wider than a column.
  for (const int glyphs : {0, 1}) {
    placeGestureRows(first, glyphs);
    for (size_t i = first; i < c.parts.size(); ++i) {
      const Part& p = c.parts[i];
      if (p.kind != Part::Gesture || (!glyphs && !p.fixed)) continue;
      const double over = p.valueX + gestureWidths(static_cast<int>(i), glyphs).name - gestureEnd(p);
      if (over > 0.5)
        std::fprintf(stderr, "[fit] Controls: gesture '%s' is %.0f px too wide %s glyphs%s\n", p.text.c_str(), over,
                     glyphs ? "with" : "without", fitCase_ ? fitCase_ : "");
    }
  }
#endif
  placeGestureRows(first, -1);
}

Menu::Impl::GestureWidths Menu::Impl::gestureWidths(int index, int glyphs) const {
  const ControlsPage& c = *controls_;
  const Part& p = c.parts[static_cast<size_t>(index)];
  const ControlsPageStrings& cp = text().controlsPage;
  const ControllerArt* art = c.art.get();
  GestureWidths w;
  bool shown = false;  // the last one's glyph
  for (size_t i = 0; i < p.glyphs.size(); ++i) {
    if (i) w.controls += 2 * kGlyphGap + textWidth("+", kHowSize, false);
    shown = glyphs < 0 ? hasGlyph(art, p.glyphs[i]) : glyphs > 0;
    w.controls += shown ? kRowGlyph : textWidth(gestureControlName(p, i, cp), kHowSize, true);
  }
  if (!p.word.empty()) w.controls += kGlyphGap + textWidth(p.word, kHowSize, false);
  const std::string move = shownMove(p, shown);
  if (p.plus) w.move += textWidth("+", kHowSize, false) + kGlyphGap;
  if (!move.empty()) w.move += textWidth(move, kMoveSize, false);
  if (p.turn) w.move += (move.empty() ? 0 : kGlyphGap) + kTurn;
  w.name = textWidth(p.text, kLabelSize, false);
  w.where = p.how.empty() ? 0 : textWidth(p.how, kHowSize, false);
  return w;
}

// Each column's rows line up, the fixed ones apart from the user's: their
// controls end at one place, the fixed ones' arrows at another, the user's
// at theirs. The controls take at least kGestureGlyphsW where every row's
// name and where still fit. Where a name doesn't fit otherwise, the arrows
// go each after its own movement, and then the rows don't line up at all,
// if that fits every name.
void Menu::Impl::placeGestureRows(size_t first, int glyphs) {
  std::vector<Part>& parts = controls_->parts;
  const double arrowW = textWidth("→", kMoveSize, false);
  std::vector<std::pair<double, bool>> groups;  // a column's, fixed or not
  for (size_t i = first; i < parts.size(); ++i) {
    const std::pair<double, bool> group{parts[i].x, parts[i].fixed};
    if (parts[i].kind == Part::Gesture && std::find(groups.begin(), groups.end(), group) == groups.end())
      groups.push_back(group);
  }
  for (const auto& [column, fixed] : groups) {
    std::vector<std::pair<size_t, GestureWidths>> rows;
    double controlsW = 0, moveW = 0;
    for (size_t i = first; i < parts.size(); ++i)
      if (parts[i].kind == Part::Gesture && parts[i].x == column && parts[i].fixed == fixed) {
        const GestureWidths w = gestureWidths(static_cast<int>(i), glyphs);
        controlsW = std::max(controlsW, w.controls);
        moveW = std::max(moveW, w.move);
        rows.emplace_back(i, w);
      }
    // Every row whole (where too), or every row's name; `controls` < 0:
    // each row's own.
    auto place = [&](double controls, bool lineUp, bool where) {
      bool fits = true;
      for (const auto& [i, w] : rows) {
        Part& p = parts[i];
        const double gap = gestureGap(p);
        p.controlsEnd = p.x + kit::kSpace + (controls < 0 ? w.controls : controls);
        p.arrowX = p.controlsEnd + gap - 4 + (lineUp ? moveW : w.move) + gap - 2;
        p.valueX = p.arrowX + arrowW - 2 + gap;
        fits = fits && p.valueX + w.name + (where && w.where > 0 ? gap + w.where : 0) <= gestureEnd(p);
      }
      return fits;
    };
    if (!place(std::max(controlsW, kGestureGlyphsW), true, true) && !place(controlsW, true, true) &&
        !place(controlsW, true, false) && !place(controlsW, false, false) && !place(-1, false, false))
      place(controlsW, true, false);  // some are shortened anyway: lined up
  }
}

// A gesture's row: its controls' glyphs right-aligned to its column's, a
// word after them, the movement, → what it does and where (faint). Without
// SteamVR's glyphs, the controls' names. Where it works gives way to what it
// does, and that is shortened at its end only if it still doesn't fit.
void Menu::Impl::gestureRow(cairo_t* cr, int index, const double ink[4]) const {
  const ControlsPage& c = *controls_;
  const Part& p = c.parts[static_cast<size_t>(index)];
  const Palette pal = palette();
  const ControlsPageStrings& cp = text().controlsPage;
  const ControllerArt* art = c.art.get();
  const double gap = gestureGap(p), cy = p.y + p.h / 2;
  const double alpha = ink[3] * (p.faint ? 0.5 : 1);  // one that does nothing (its button chooses)
  const GestureWidths widths = gestureWidths(index, -1);

  const Rgba& faint = pal.faint;
  const Rgba& dim = pal.textDim;
  double x = p.controlsEnd - widths.controls;
  for (size_t i = 0; i < p.glyphs.size(); ++i) {
    if (i) {
      x += kGlyphGap;
      const double plusW = textWidth("+", kHowSize, false);
      drawText(cr, "+", x, p.y, plusW + 2, p.h, kHowSize, false, false, faint.r, faint.g, faint.b, alpha);
      x += plusW + kGlyphGap;
    }
    if (paintGlyph(cr, art, p.glyphs[i], x + kRowGlyph / 2, cy, kRowGlyph, (p.fixed ? 0.75 : 1) * alpha)) {
      x += kRowGlyph;
    } else {
      const std::string n = gestureControlName(p, i, cp);
      const double w = textWidth(n, kHowSize, true);
      drawText(cr, n, x, p.y, w + 2, p.h, kHowSize, true, false, dim.r, dim.g, dim.b, alpha);
      x += w;
    }
  }
  if (!p.word.empty()) {
    x += kGlyphGap;
    drawText(cr, p.word, x, p.y, textWidth(p.word, kHowSize, false) + 2, p.h, kHowSize, false, false, faint.r,
             faint.g, faint.b, alpha);
  }
  x = p.controlsEnd + gap - 4;
  if (p.plus) {
    const double plusW = textWidth("+", kHowSize, false);
    drawText(cr, "+", x, p.y, plusW + 2, p.h, kHowSize, false, false, faint.r, faint.g, faint.b, alpha);
    x += plusW + kGlyphGap;
  }
  const std::string move = shownMove(p, !p.glyphs.empty() && hasGlyph(art, p.glyphs.back()));
  if (!move.empty()) {
    const double w = textWidth(move, kMoveSize, false);
    drawText(cr, move, x, p.y, w + 2, p.h, kMoveSize, false, false, dim.r, dim.g, dim.b, alpha);
    x += w + kGlyphGap;
  }
  if (p.turn) drawTurn(cr, x + kTurn / 2, cy, kTurn, dim, alpha);
  drawText(cr, "→", p.arrowX, p.y, textWidth("→", kMoveSize, false) + 2, p.h, kMoveSize, false, false, faint.r,
           faint.g, faint.b, alpha);
  x = p.valueX;
  const double end = gestureEnd(p);
  const Rgba k = p.fixed ? dim : Rgba{ink[0], ink[1], ink[2], 1};
  drawTextEnd(cr, p.text, x, p.y, std::min(widths.name + 2, end - x), p.h, kLabelSize, false, k.r, k.g, k.b, alpha);
  x += widths.name + gap;
  if (widths.where > 0 && x + widths.where <= end)
    drawText(cr, p.how, x, p.y, widths.where + 2, p.h, kHowSize, false, false, faint.r, faint.g, faint.b, alpha);
}

// ---------------------------------------------------------------- the gestures' editor

namespace {

using Mistake = Editor::Mistake;

constexpr int kValueRows = 5;

}  // namespace

// The first step again: what is held now waits to be let go.
void controls_page::startRecording(Editor& e, const uint32_t held[2]) {
  e.step = Step::Buttons;
  for (int h = 0; h < 2; ++h) e.ignore[h] = held[h], e.seen[h] = e.shown[h] = 0;
  e.mistake = Mistake::None;
}

#ifndef NDEBUG
// The longest value (with where it works) on every gesture, the left
// controller's column filled first (the longest a column gets), then
// Either's and the right one's up to kMaxGestures; or Either's first (its
// user's beside the fixed ones).
GestureMap Menu::Impl::fullestGestures(ControllerType type, bool eitherFirst) const {
  const Strings& t = text();
  GestureValue longest = GestureValue::Volume;
  double widest = 0;
  for (int i = 0; i < kGestureValues; ++i) {
    const GestureValue value = static_cast<GestureValue>(i);
    const double w = textWidth(gestureValueLabel(value, t), kLabelSize, false) +
                     textWidth(gestureWhere(value, t), kHowSize, false);
    if (w > widest) widest = w, longest = value;
  }
  GestureMap map;
  std::vector<Control> firsts{Control::Grip}, seconds{Control::Count, Control::Trigger};
  for (const LayoutControl& lc : controllerLayout(type).controls)
    if (!lc.fixed) {
      if (std::find(firsts.begin(), firsts.end(), lc.control) == firsts.end()) firsts.push_back(lc.control);
      if (std::find(seconds.begin(), seconds.end(), lc.control) == seconds.end()) seconds.push_back(lc.control);
    }
  // Each column's with the longest controls' names first (as shown without
  // SteamVR's glyphs).
  auto namesW = [&](const Gesture& g) {
    double w = 0;
    for (const Control c : gestureControls(g))
      w += textWidth(controlName(type, gestureHand(g), c, w > 0, t), kHowSize, true);
    return w;
  };
  const std::array<uint8_t, 3> order = eitherFirst ? std::array<uint8_t, 3>{3, 1, 2} : std::array<uint8_t, 3>{1, 3, 2};
  for (const uint8_t hands : order) {
    std::vector<Gesture> candidates;
    for (const Control first : firsts)
      for (const Control second : seconds) {
        Gesture g;
        g.hands = hands, g.first = first, g.second = second, g.value = longest;
        if (GestureMap::valid(type, g)) candidates.push_back(g);
      }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [&](const Gesture& a, const Gesture& b) { return namesW(a) > namesW(b); });
    for (const Gesture& g : candidates) {
      const std::vector<Gesture>& list = map.list(type);
      if (list.size() >= kMaxGestures || noRoom(type, list, g, std::nullopt)) continue;
      bool taken = false;
      for (const Gesture& o : list) taken = taken || o.sameHold(g);
      if (!taken) map.add(type, g);
    }
  }
  return map;
}
#endif

void Menu::Impl::openGestureEditor(std::optional<size_t> edit) {
  ControlsPage& c = *controls_;
  const ControlsView& v = view_.controls;
  const std::vector<Gesture>& list = v.gestures->list(v.type);
  Editor& e = c.editor;
  e = Editor{};
  if (edit && *edit < list.size()) {
    e.edit = edit;
    e.step = Step::Value;
    e.back = true;
    e.gesture = list[*edit];
    e.side = gestureHand(e.gesture);
    e.section = gestureValueInfo(e.gesture.value).section;
  } else {
    startRecording(e, c.held);
  }
  c.notice.reset();
  openDialog(Dialog::EditGesture, "");
}

// The first step: a control held as it began counts once let go; those held
// since the first press are the gesture's. All let go: on to the value, or
// the step again saying what was wrong, those held shown in red.
void Menu::Impl::recordGesture() {
  ControlsPage& c = *controls_;
  Editor& e = c.editor;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  const Editor before = e;
  uint32_t now[2];
  for (int h = 0; h < 2; ++h) {
    e.ignore[h] &= c.held[h];
    now[h] = c.held[h] & ~e.ignore[h] & gestureBits(type, h);
  }
  if (now[0] | now[1]) {
    for (int h = 0; h < 2; ++h) e.seen[h] |= now[h], e.shown[h] = e.seen[h];
    e.mistake = heldMistake(*v.map, type, e.seen);
  } else if (e.seen[0] | e.seen[1]) {
    const uint32_t seen[2] = {e.seen[0], e.seen[1]};
    e.seen[0] = e.seen[1] = 0;
    e.mistake = heldMistake(*v.map, type, seen);
    if (e.mistake == Mistake::None) {
      const int side = seen[1] ? 1 : 0;
      const std::vector<Control> controls = orderedControls(type, side, seen[side]);
      const std::vector<Gesture>& list = v.gestures->list(type);
      Gesture g;
      g.hands = static_cast<uint8_t>(1 << side);
      g.first = controls[0];
      g.second = controls.size() > 1 ? controls[1] : Control::Count;
      // One for either controller stays so, where both have its buttons.
      const Gesture* edited = e.edit ? &list[*e.edit] : nullptr;
      if (edited && edited->hands == 3 && bothHave(type, g) && !choosesOnEither(*v.map, type, g)) g.hands = 3;
      // Its value: the one changed's, or the one it would replace's.
      if (edited) g.value = edited->value;
      else
        for (const Gesture& o : list)
          if (o.sameHold(g)) g.value = o.value;
      Gesture check = g;
      if (check.value == GestureValue::Count) check.value = GestureValue::Volume;
      if (!GestureMap::valid(type, check)) {
        e.shown[0] = e.shown[1] = 0;  // nothing it can be: as if never held
      } else if (noRoom(type, list, g, e.edit)) {
        e.mistake = g.hands == 3 ? Mistake::RoomEither : side ? Mistake::RoomRight : Mistake::RoomLeft;
      } else {
        e.step = Step::Value;
        e.gesture = g;
        e.side = side;
        e.back = true;
        if (g.value != GestureValue::Count) e.section = gestureValueInfo(g.value).section;
      }
    }
  }
  if (e.step != before.step || e.mistake != before.mistake || e.shown[0] != before.shown[0] ||
      e.shown[1] != before.shown[1])
    dirty_ = true;
}

void Menu::Impl::layoutGestureEditor() {
  ControlsPage& c = *controls_;
  Editor& e = c.editor;
  const Strings& t = text();
  const GesturePageStrings& gp = t.gesturePage;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  const std::vector<Gesture>& list = v.gestures->list(type);
  if ((e.edit && *e.edit >= list.size()) || !gesturesFor(type)) {
    closeDialog();
    return;
  }
  auto close = [this] {
    closeDialog();
    return MenuCommand{};
  };
  c.parts.erase(std::remove_if(c.parts.begin(), c.parts.end(), [](const Part& p) { return p.kind == Part::Job; }),
                c.parts.end());
  e.heading.clear();
  DialogLayout dialog(*this, kEditorW);
  // The header (drawGestureEditor()).
  dialog.room(kHeadH + kit::kSpacePiece, [this, &gp](double x, double y, double w) {
    Editor& e = controls_->editor;
    e.headX = x, e.headY = y, e.headW = w;
    if (e.step != Step::Value) return;
    // Change button, small at its right.
    constexpr int size = 22;
    Button change = textButton(gp.changeButton, Icon::None, [this] {
      ControlsPage& page = *controls_;
      startRecording(page.editor, page.held);
      dirty_ = true;
      return MenuCommand{};
    });
    change.panel = kBrowser;
    change.popup = change.bare = true;
    change.fontSize = size;
    change.w = textWidth(gp.changeButton, size, false) + 2 * kit::kSpace;
    change.h = 36;
    change.x = x + w + DialogLayout::kPad - 24 - change.w;
    change.y = y + (kHeadH - change.h) / 2;
    change.radius = 10;
    change.tooltip = gp.changeButtonTip;
    buttons_.push_back(change);
    e.headW = change.x - kit::kSpace - x;
  });

  if (e.step == Step::Buttons) {
    layoutGestureRecording(dialog);
    if (e.back) {
      Button back = dialog.besideButton(t.back, [this] {
        Editor& e = controls_->editor;
        e.step = Step::Value;
        e.mistake = Mistake::None;
        dirty_ = true;
        return MenuCommand{};
      });
      back.tooltip = gp.backTip;
      dialog.beside(back);
    }
    dialog.button(textButton(t.cancel, Icon::None, close));
    return;
  }

  layoutGestureValues(dialog);
  if (e.edit) {
    Button remove = dialog.besideButton(gp.remove, [this, type, index = *e.edit, old = list[*e.edit],
                                                    before = v.gestures->listLine(type)] {
      closeDialog();
      controls_->notice = GestureNotice{old, old.value, GestureValue::Count, before};
      MenuCommand cmd;
      cmd.type = MenuCommand::RemoveGesture;
      cmd.option = static_cast<int>(type);
      cmd.value = static_cast<double>(index);
      return cmd;
    });
    remove.tooltip = gp.removeGestureTip;
    dialog.beside(remove);
  }
  dialog.button(textButton(t.cancel, Icon::None, close));
}

// The first step: what to hold, or what was wrong; the drawings, and what
// is held between them (drawGestureEditor()).
void Menu::Impl::layoutGestureRecording(DialogLayout& dialog) {
  const Editor& e = controls_->editor;
  const GesturePageStrings& gp = text().gesturePage;
  dialog.line(e.mistake != Mistake::None ? mistakeText(e.mistake, gp) : gp.hold,
              e.mistake != Mistake::None ? DialogLayout::Ink::Warn : DialogLayout::Ink::Dim);
  dialog.room(kit::kSpaceTight + kEditorDrawH, [this](double x, double y, double w) {
    Editor& e = controls_->editor;
    e.drawX[0] = x, e.drawX[1] = x + w - kEditorDrawW, e.drawY = y + kit::kSpaceTight;
    e.heldX = x + kEditorDrawW + 24, e.heldW = w - 2 * (kEditorDrawW + 24);
  });
}

// The second step: which controller, where both have its buttons; the
// sections; the section's values, each with the gestures doing it now.
void Menu::Impl::layoutGestureValues(DialogLayout& dialog) {
  ControlsPage& c = *controls_;
  Editor& e = c.editor;
  const Strings& t = text();
  const GesturePageStrings& gp = t.gesturePage;
  const ControlsPageStrings& cp = t.controlsPage;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  const std::vector<Gesture>& list = v.gestures->list(type);
  const Gesture& g = e.gesture;
  const int side = e.side;
  if (bothHave(type, g)) {
    dialog.room(kHandsH + kit::kSpaceTight, [this, &t, &gp, &list, &v, type](double x, double y, double) {
      Editor& e = controls_->editor;
      constexpr double in = kit::kSpacePiece;
      constexpr int size = 23;
      const char* names[2] = {e.side ? t.controls.right : t.controls.left, t.controls.either};
      double widths[2], total = in;
      for (int i = 0; i < 2; ++i) total += (widths[i] = textWidth(names[i], size, false) + 2 * 22) + in;
      Button well;
      well.panel = kBrowser;
      well.popup = well.well = true;
      well.x = x - DialogLayout::kPad + kit::kSpace, well.y = y, well.w = total, well.h = kHandsH;
      well.radius = kit::kCorner;
      buttons_.push_back(well);
      double px = well.x + in;
      for (int i = 0; i < 2; ++i) {
        Gesture moved = e.gesture;
        moved.hands = static_cast<uint8_t>(i ? 3 : 1 << e.side);
        const bool full = moved.hands != e.gesture.hands && noRoom(type, list, moved, e.edit);
        const bool chooses = i == 1 && moved.hands != e.gesture.hands && choosesOnEither(*v.map, type, moved);
        Button b = textButton(names[i], Icon::None,
                              [this, hands = moved.hands] {
                                controls_->editor.gesture.hands = hands;
                                dirty_ = true;
                                return MenuCommand{};
                              },
                              e.gesture.hands == moved.hands);
        b.panel = kBrowser;
        b.popup = b.piece = true;
        b.radius = kit::kPieceCorner;
        b.fontSize = size;
        b.x = px, b.y = y + in, b.w = widths[i], b.h = kHandsH - 2 * in;
        b.disabled = full || chooses;
        b.tooltip = chooses ? gp.chooses
                    : full  ? (i ? gp.noRoomEither : e.side ? gp.noRoomRight : gp.noRoomLeft)
                            : gp.handTip;
        buttons_.push_back(b);
        px += widths[i] + in;
      }
    });
  } else {
    dialog.line(side ? t.controls.right : t.controls.left);
  }
  dialog.room(kHeadH + kit::kSpaceTight, [this, &t](double x, double y, double) {
    Editor& e = controls_->editor;
    constexpr double in = kit::kSpacePiece;
    double total = in;
    for (int s = 0; s < static_cast<int>(GestureSection::Count); ++s)
      total += textWidth(gestureSectionTitle(static_cast<GestureSection>(s), t), kSectionSize, false) + 2 * 20 + in;
    Button well;
    well.panel = kBrowser;
    well.popup = well.well = true;
    well.x = x - DialogLayout::kPad + kit::kSpace, well.y = y, well.w = total, well.h = kHeadH;
    well.radius = kit::kCorner;
    buttons_.push_back(well);
    double px = well.x + in;
    for (int s = 0; s < static_cast<int>(GestureSection::Count); ++s) {
      const GestureSection section = static_cast<GestureSection>(s);
      const char* name = gestureSectionTitle(section, t);
      Button b = textButton(name, Icon::None,
                            [this, section] {
                              controls_->editor.section = section;
                              dirty_ = true;
                              return MenuCommand{};
                            },
                            section == e.section);
      b.panel = kBrowser;
      b.popup = b.piece = true;
      b.radius = kit::kPieceCorner;
      b.fontSize = kSectionSize;
      b.x = px, b.y = y + in, b.w = textWidth(name, kSectionSize, false) + 2 * 20, b.h = kHeadH - 2 * in;
      buttons_.push_back(b);
      px += b.w + in;
    }
  });
  // Its value now: the one changed's, or the one it would replace's.
  const GestureValue now = g.value;
  auto pick = [this](GestureValue value) {
    return [this, value] {
      ControlsPage& page = *controls_;
      const Editor& e = page.editor;
      const ControlsView& v = view_.controls;
      const ControllerType type = v.type;
      const std::vector<Gesture>& list = v.gestures->list(type);
      closeDialog();
      Gesture g = e.gesture;
      g.value = value;
      // Already so (one for either controller does it on this one too).
      if (!e.edit)
        for (const Gesture& o : list)
          if (o.bits() == g.bits() && o.value == value && (o.hands & g.hands) == g.hands) return MenuCommand{};
      GestureMap after = *v.gestures;
      std::vector<Gesture> replaced;
      if (!(e.edit ? after.replace(type, *e.edit, g, &replaced) : after.add(type, g, &replaced)))
        return MenuCommand{};
      // The notice, with Undo putting the whole list back: where another
      // gesture went or the one changed got another value. replace() gives
      // the one changed first.
      const size_t other = e.edit ? 1 : 0;
      const Gesture* old = e.edit ? &replaced[0] : nullptr;
      Gesture said = g;
      GestureValue was = GestureValue::Count, now = value;
      for (size_t i = other; i < replaced.size() && was == GestureValue::Count; ++i)
        if (replaced[i].value != value) was = replaced[i].value;  // its buttons did another
      if (was == GestureValue::Count && old && old->bits() == g.bits() && old->value != value)
        was = old->value;  // its own buttons, another value
      if (was == GestureValue::Count && old && replaced.size() > other &&
          (old->bits() != g.bits() || (old->hands & ~g.hands))) {
        // Moved onto another's buttons doing the same: its own buttons lost it.
        said = *old;
        if (old->bits() == g.bits()) said.hands = old->hands & ~g.hands;
        was = old->value, now = GestureValue::Count;
      }
      if (was != GestureValue::Count) page.notice = GestureNotice{said, was, now, v.gestures->listLine(type)};
      else page.notice.reset();
      MenuCommand cmd;
      cmd.type = e.edit ? MenuCommand::ChangeGesture : MenuCommand::AddGesture;
      cmd.option = static_cast<int>(type) << 17 | g.pack();
      cmd.value = static_cast<double>(e.edit.value_or(0));
      return cmd;
    };
  };
  dialog.room(kit::kSpaceTight + kValueRows * kJobPitch - kit::kSpacePiece,
              [this, now, pick, &t, &gp, &cp, &list, type](double x, double y, double w) {
                ControlsPage& page = *controls_;
                Editor& e = page.editor;
                const double left = x - DialogLayout::kPad, inside = w + 2 * DialogLayout::kPad;
                const double columnW = (inside - 3 * kit::kSpace) / 2;
                const ValueColumns columns = valueColumns(e.section, t);
                for (int col = 0; col < 2; ++col) {
                  const double cx = left + kit::kSpace + col * (columnW + kit::kSpace);
                  double cy = y + kit::kSpaceTight;
                  if (col == 1 && !columns.heading.empty()) {
                    e.heading = columns.heading;
                    e.headingX = cx + kit::kSpace, e.headingY = cy, e.headingW = columnW - 2 * kit::kSpace;
                    cy += kJobPitch;
                  }
                  for (const GestureValue value : columns.columns[col]) {
                    const GestureValueInfo& info = gestureValueInfo(value);
                    Part part;
                    part.kind = Part::Job;
                    part.text = info.label(t);
                    part.how = gestureWhere(value, t);
                    // The gestures doing it now, but the one changed.
                    for (size_t i = 0; i < list.size(); ++i) {
                      const Gesture& o = list[i];
                      if (o.value != value || e.edit == i) continue;
                      const int hand = gestureHand(o);
                      const std::vector<Control> controls = gestureControls(o);
                      const Control last = controls.back();
                      part.glyphs.push_back(controlGlyphName(type, hand, last));
                      part.withs.push_back(controls.size() > 1 ? controlGlyphName(type, hand, controls[0]) : "");
                      part.withNames.push_back(controls.size() > 1 ? controlName(type, hand, controls[0], false, t)
                                                                   : "");
                      const bool side = o.hands != 3 && bothHave(type, o);
                      const std::string tag = side ? (hand ? cp.rightTag : cp.leftTag) : "";
                      part.tags.push_back(tag);
                      part.names.push_back((tag.empty() ? "" : tag + " ") +
                                           controlName(type, hand, last, controls.size() > 1, t));
                    }
                    Button b;
                    b.panel = kBrowser;
                    b.popup = true;
                    b.selected = value == now;
                    b.x = cx, b.y = cy, b.w = columnW, b.h = kJobH;
                    b.radius = kit::kCorner;
                    b.fontSize = kJobSize;
                    b.tooltip = gestureNeeds(value, gp);
                    b.part = PartKind::Control, b.look = static_cast<int>(page.parts.size());
                    b.action = pick(value);
                    part.x = b.x, part.y = b.y, part.w = b.w, part.h = b.h;
                    page.parts.push_back(part);
                    buttons_.push_back(b);
                    cy += kJobPitch;
                  }
                }
              });
}

void Menu::Impl::drawGestureEditor(cairo_t* cr) {
  const ControlsPage& c = *controls_;
  const Editor& e = c.editor;
  const Strings& t = text();
  const GesturePageStrings& gp = t.gesturePage;
  const Palette pal = palette();
  const ControllerType type = view_.controls.type;
  const ControllerArt* art = c.art.get();
  const double cy = e.headY + kHeadH / 2;
  const Rgba& faint = pal.faint;
  double x = e.headX;
  if (e.step == Step::Buttons) {
    // The twist's mark and the title.
    drawTurn(cr, x + 20, cy, 40, pal.textAccent);
    x += 40 + 14;
    drawText(cr, e.back ? gp.changeButton : gp.addTitle, x, e.headY, e.headX + e.headW - x, kHeadH,
             DialogLayout::kTitleSize, true, false, pal.text.r, pal.text.g, pal.text.b);
    const bool bad = e.mistake != Mistake::None;
    const Rgba red = hexColour(0xff6a6e);
    // Both drawings, each control a dot, lit while held (red: what was wrong).
    for (int h = 0; h < 2 && art; ++h) {
      const ControllerArt::Drawing& d = art->hands[h];
      if (!d.image || d.width <= 0 || d.height <= 0) continue;
      // As wide as its place, cut off (fading out) at its bottom.
      const double k = kEditorDrawW / d.width;
      const double dx = e.drawX[h], dy = e.drawY, bottom = dy + std::min(kEditorDrawH, d.height * k);
      cairo_save(cr);
      cairo_rectangle(cr, dx, dy, kEditorDrawW, bottom - dy);
      cairo_clip(cr);
      cairo_pattern_t* image = cairo_pattern_create_for_surface(d.image.get());
      cairo_matrix_t m;
      cairo_matrix_init_scale(&m, menu_geometry::kRasterScale / k, menu_geometry::kRasterScale / k);
      cairo_matrix_translate(&m, -dx, -dy);
      cairo_pattern_set_matrix(image, &m);
      cairo_set_source(cr, image);
      cairo_pattern_t* fade = cairo_pattern_create_linear(0, dy, 0, bottom);
      cairo_pattern_add_color_stop_rgba(fade, 0, 0, 0, 0, 1);
      cairo_pattern_add_color_stop_rgba(fade, 1 - kFadeBottom / (bottom - dy), 0, 0, 0, 1);
      cairo_pattern_add_color_stop_rgba(fade, 1, 0, 0, 0, d.height * k > kEditorDrawH ? 0 : 1);
      cairo_mask(cr, fade);
      cairo_pattern_destroy(fade);
      cairo_pattern_destroy(image);
      cairo_restore(cr);
      for (const LayoutControl& lc : controllerLayout(type).controls) {
        if (lc.hand != h || !(gestureBits(type, h) & controlBit(lc.control))) continue;
        const auto it = d.points.find(controlOf(lc.input));
        if (it == d.points.end()) continue;
        const double px = dx + it->second[0] * k, py = dy + it->second[1] * k;
        if (py > bottom - kFadeBottom / 2) continue;
        const bool on = e.shown[h] & controlBit(lc.control);
        const double r = on ? 11 : 8;
        if (on) {
          cairo_arc(cr, px, py, r + 9, 0, 2 * M_PI);
          setColor(cr, bad ? red : pal.accent, bad ? 0.35 : 0.45);
          cairo_fill(cr);
        }
        cairo_arc(cr, px, py, r + 4, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, 6 / 255.0, 8 / 255.0, 12 / 255.0, 0.9);
        cairo_fill(cr);
        cairo_arc(cr, px, py, r, 0, 2 * M_PI);
        if (on) setColor(cr, bad ? red : pal.accent);
        else cairo_set_source_rgba(cr, 1, 1, 1, 0.4);
        cairo_fill(cr);
      }
    }
    // Between them, what is held: its glyphs in a well, its name, its hand.
    const double wx = e.heldX, wy = e.drawY + 120, ww = e.heldW, wh = kHeldBoxH;
    drawFinish(cr, Finish::Sunk, wx, wy, ww, wh, 22);
    const bool held = e.shown[0] | e.shown[1];
    if (bad && held) {
      cairo_new_sub_path(cr);
      roundedRect(cr, wx + 1, wy + 1, ww - 2, wh - 2, 21);
      cairo_set_source_rgba(cr, 1, 120 / 255.0, 124 / 255.0, 0.55);
      cairo_set_line_width(cr, 2);
      cairo_stroke(cr);
    }
    if (!held) {
      drawText(cr, gp.noneHeld, wx, wy, ww, wh, 24, false, true, faint.r, faint.g, faint.b);
      return;
    }
    // Each hand's, the left one's first.
    struct Chip {
      int hand;
      Control control;
    };
    std::vector<Chip> chips;
    for (int h = 0; h < 2; ++h)
      for (const Control control : orderedControls(type, h, e.shown[h])) chips.push_back({h, control});
    // On one line, smaller where they don't fit, then over as many lines as
    // the well holds, the last ending in "+ …" where more don't fit. A name
    // longer than a line is shortened at its end.
    struct Size {
      double glyph;
      int text;
    };
    const Size sizes[2] = {{kHeldGlyph, kHeldNameSize}, {kHeldGlyphSmall, kHeldNameSmall}};
    const double plusW = textWidth("+", kHowSize, false), plusGap = 2 * 12 + plusW;
    const double room = ww - 2 * kit::kSpace;
    auto chipGlyph = [&](const Chip& chip) { return controlGlyphName(type, chip.hand, chip.control); };
    auto chipName = [&](const Chip& chip) { return controlName(type, chip.hand, chip.control, false, t); };
    auto drawn = [&](const Chip& chip) { return art && art->glyphs.count(chipGlyph(chip)); };
    auto chipW = [&](const Chip& chip, const Size& size) {
      return drawn(chip) ? size.glyph : std::min(textWidth(chipName(chip), size.text, true), room);
    };
    auto chipH = [&](const Chip& chip, const Size& size) { return drawn(chip) ? size.glyph : size.text * 1.4; };
    struct Line {
      size_t first, end;
      double w, h;
    };
    auto lay = [&](const Size& size) {
      std::vector<Line> lines;
      for (size_t i = 0; i < chips.size(); ++i) {
        const double w = chipW(chips[i], size);
        if (lines.empty() || lines.back().w + plusGap + w > room)
          lines.push_back({i, i, lines.empty() ? 0 : plusGap - 12, 0});  // a line after the first starts with +
        Line& line = lines.back();
        line.w += (i > line.first ? plusGap : 0) + w;
        line.h = std::max(line.h, chipH(chips[i], size));
        line.end = i + 1;
      }
      return lines;
    };
    Size size = sizes[0];
    std::vector<Line> lines = lay(size);
    if (lines.size() > 1) lines = lay(size = sizes[1]);
    double linesH = 0;
    size_t fit = 0;
    while (fit < lines.size() && linesH + lines[fit].h <= wh - kit::kSpaceTight) linesH += lines[fit++].h;
    fit = std::max<size_t>(fit, 1);
    const bool cut = fit < lines.size();
    const std::string more = "+ …";
    if (cut) {
      lines.resize(fit);
      Line& last = lines.back();
      const double moreW = 12 + textWidth(more, kHowSize, false);
      while (last.end > last.first + 1 && last.w + moreW > room)
        last.w -= plusGap + chipW(chips[--last.end], size);
      last.w += moreW;
    }
    double gy = wy + (wh - linesH) / 2;
    for (size_t l = 0; l < lines.size(); ++l) {
      const Line& line = lines[l];
      double gx = wx + (ww - line.w) / 2;
      const double cy = gy + line.h / 2;
      for (size_t i = line.first; i < line.end; ++i) {
        if (i > line.first || l > 0) {
          drawText(cr, "+", i > line.first ? gx + 12 : gx, cy - line.h / 2, plusW + 2, line.h, kHowSize, false, false,
                   faint.r, faint.g, faint.b);
          gx += i > line.first ? plusGap : plusGap - 12;
        }
        const double w = chipW(chips[i], size);
        if (!bad && drawn(chips[i])) {  // lit: a glow in the accent behind it
          cairo_pattern_t* glow = cairo_pattern_create_radial(gx + w / 2, cy, 0, gx + w / 2, cy, w * 0.75);
          cairo_pattern_add_color_stop_rgba(glow, 0, pal.accent.r, pal.accent.g, pal.accent.b, 0.45);
          cairo_pattern_add_color_stop_rgba(glow, 1, pal.accent.r, pal.accent.g, pal.accent.b, 0);
          cairo_set_source(cr, glow);
          cairo_arc(cr, gx + w / 2, cy, w * 0.75, 0, 2 * M_PI);
          cairo_fill(cr);
          cairo_pattern_destroy(glow);
        }
        if (!paintGlyph(cr, art, chipGlyph(chips[i]), gx + w / 2, cy, size.glyph, bad ? 0.55 : 1))
          drawTextEnd(cr, chipName(chips[i]), gx, cy - line.h / 2, w + 2, line.h, size.text, true, pal.text.r,
                      pal.text.g, pal.text.b, bad ? 0.55 : 1);
        gx += w;
      }
      if (cut && l + 1 == lines.size())
        drawText(cr, more, gx + 12, cy - line.h / 2, textWidth(more, kHowSize, false) + 2, line.h, kHowSize, false,
                 false, faint.r, faint.g, faint.b);
      gy += line.h;
    }
    // Its name: as a gesture's on one controller, else each with its hand.
    std::string name;
    if (!(e.shown[0] && e.shown[1])) {
      const int hand = e.shown[1] ? 1 : 0;
      Gesture g;
      g.hands = static_cast<uint8_t>(1 << hand);
      const std::vector<Control> controls = orderedControls(type, hand, e.shown[hand]);
      if (controls.size() <= 2) {  // as the list will say it
        g.first = controls[0];
        g.second = controls.size() > 1 ? controls[1] : Control::Count;
        name = gestureName(type, g, t);
      } else {
        for (size_t i = 0; i < controls.size(); ++i)
          name += (i ? " + " : "") + controlName(type, hand, controls[i], i > 0, t);
      }
    } else {
      for (size_t i = 0; i < chips.size(); ++i) {
        const std::string n = controlName(type, chips[i].hand, chips[i].control, true, t);
        if (i) name += " + ";
        name += printed(chips[i].hand ? (i ? gp.rightNext : gp.rightName) : (i ? gp.leftNext : gp.leftName), n);
      }
    }
    // Over two lines where one is too narrow.
    name = capitalized(name);
    const int nameLines = wrappedLines(name, ww, kHeldNameSize - 2, 2);
    const double ink[4] = {pal.text.r, pal.text.g, pal.text.b, 1};
    PangoLayout* first = textLayout(cr, name, kHeldNameSize - 2, false, ww, 1, true);
    int nameW = 0, lineH = 0;
    pango_layout_get_pixel_size(first, &nameW, &lineH);
    const double nameY = wy + wh + kit::kSpace;
    drawTextLines(cr, name, wx, nameY + (36 - lineH) / 2.0, ww, kHeldNameSize - 2, nameLines, ink, true);
    const char* hand = e.shown[0] && e.shown[1] ? gp.bothControllers
                       : e.shown[1]             ? t.controls.right
                                                : t.controls.left;
    drawText(cr, hand, wx, nameY + 40 + (nameLines - 1) * lineH, ww, 30, 22, false, true, pal.textDim.r,
             pal.textDim.g, pal.textDim.b);
    return;
  }
  // The value step's header: the glyphs, the twist's mark, the name.
  const Gesture& g = e.gesture;
  const int hand = gestureHand(g);
  const std::vector<Control> controls = gestureControls(g);
  for (size_t i = 0; i < controls.size(); ++i) {
    if (i) {
      const double plusW = textWidth("+", kHowSize, false);
      drawText(cr, "+", x + 4, e.headY, plusW + 2, kHeadH, kHowSize, false, false, faint.r, faint.g, faint.b);
      x += plusW + 8;
    }
    if (paintGlyph(cr, art, controlGlyphName(type, hand, controls[i]), x + kHeadGlyph / 2, cy, kHeadGlyph))
      x += kHeadGlyph + 4;
  }
  drawTurn(cr, x + 4 + 18, cy, 36, pal.textAccent);
  x += 4 + 36 + 14;
  drawText(cr, capitalized(gestureName(type, g, t)), x, e.headY, e.headX + e.headW - x, kHeadH,
           DialogLayout::kTitleSize, true, false, pal.text.r, pal.text.g, pal.text.b);
  if (!e.heading.empty())
    drawText(cr, e.heading, e.headingX, e.headingY, e.headingW, kJobH, 22, true, false, pal.textDim.r,
             pal.textDim.g, pal.textDim.b);
}
