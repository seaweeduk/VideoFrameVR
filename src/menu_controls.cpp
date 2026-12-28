// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// Settings' Controls: the controllers in use as SteamVR
// draws them, a label for each control with a line to it. A button's label
// is raised: pressed, a chooser for its job opens. The controls that can't
// be changed (the trigger, the grip, the stick's directions) are flush and
// dim, their lines dashed. Without SteamVR's drawings the labels are a list,
// as first-run's Your controllers has them. The well under them shows the
// buttons' jobs with grip held instead, or the gestures as such a list: each
// a row, pointed at its editor opens, the ones that can't be changed flush.
// Under the controllers, how far Skip and Big skip go. The page never
// scrolls.

#include "menu_controls.h"

#include "menu_parts.h"
#include "menu_setup.h"
#include "settings.h"
#include "value_ranges.h"

#include <pango/pangocairo.h>

#include <cmath>
#include <cstdio>

using namespace controls_page;

namespace {

using Part = ControlsPage::Part;
using Lead = ControlsPage::Lead;
using View = ControlsPage::View;
using Editor = ControlsPage::Editor;
using Step = Editor::Step;
using JobNotice = ControlsPage::JobNotice;
using GestureNotice = ControlsPage::GestureNotice;

// The drawings fade out over their bottom (kFadeBottom), and their top where
// it is cut off.
constexpr double kFadeTop = 96;
// Glyphs are drawn kGlyph square and shown at these sizes.
constexpr double kGlyph = 44, kLabelGlyph = 36, kChipGlyph = 28;
constexpr double kNoticeGlyph = 40;

constexpr double kPageL = kPageX + kit::kPanelInset + kit::kSpace;
constexpr double kPageR = kPageX + kPageWidth - kit::kPanelInset - kit::kSpace;
// Settings' pages end a margin above the panel's bottom, or they scroll.
constexpr double kTop = kit::kPanelInset + kit::kSpace + kit::kPageHeaderH + kit::kSpace;
constexpr double kBottom = kBrowserHeight - kPagePad;
// Under the controllers, the skips: a row.
constexpr double kUnderH = kit::kGroupTitle + kPitch, kUnderY = kBottom - kUnderH;
// The controllers' group: a column of labels outside each drawing, one
// between them for what faces the other hand and what both hands do, each
// wide enough for the longest job in English beside a glyph and a gesture's
// mark.
constexpr double kInX = kPageL + kit::kGroupPadX, kInW = kPageR - kPageL - 2 * kit::kGroupPadX;
constexpr double kOuterW = 304, kMidW = 312;
constexpr double kDrawW = (kInW - 2 * kOuterW - kMidW - 4 * kit::kSpace) / 2;
constexpr double kMidX = kInX + kOuterW + kit::kSpace + kDrawW + kit::kSpace;
constexpr double kDrawX[2] = {kInX + kOuterW + kit::kSpace, kMidX + kMidW + kit::kSpace};
constexpr double kLabelX[3] = {kInX, kMidX, kInX + kInW - kOuterW};  // left, middle, right
constexpr double kLabelW[3] = {kOuterW, kMidW, kOuterW};
constexpr double kAreaTop = kTop + kit::kGroupTitle;
constexpr double kAreaH = kUnderY - kit::kSpace - kit::kSpaceTight - kAreaTop;
// The notice: the hints' pill, at most kNoticeW wide (taller with more
// lines, never cut); Undo inside its end.
constexpr double kNoticeW = 1040, kUndoH = 56, kNoticePadY = 20;
constexpr int kNoticeLines = 8;
constexpr int kUndoSize = 25;
// The gestures' list: as many rows as fit in a column above the well.
constexpr int kListRows =
    static_cast<int>((kAreaH - kListHeadingH - kRow - kit::kSpace + kPitch - kRow) / kPitch);
static_assert(kListRows == kGestureRows, "the gestures' columns hold what GestureMap allows");
// A button's label: a gesture's twist mark at its end.
constexpr double kLabelTurn = 26;

// The chooser's rows: the longest section's, whichever shows, so it keeps its
// height from section to section.
int jobRows() {
  int most = 0;
  for (int s = 1; s < static_cast<int>(JobSection::Count); ++s) {
    int jobs = 0;
    for (int j = 1; j < kJobs; ++j) jobs += jobInfo(static_cast<Job>(j)).section == static_cast<JobSection>(s);
    most = std::max(most, (jobs + 1) / 2);
  }
  return most;
}

// What a label is for: a button, or a control that can't be changed.
struct Item {
  enum What : uint8_t { Button, Trigger, Grip, Seek, Closer } what;
  int hand;  // -1: both, one label
  Control control;
};

// Each type's labels in the left column, the middle one and the right one,
// top to bottom; each is placed as near its control's height as it goes.
std::vector<Item> columnItems(ControllerType type, int column) {
  using C = Control;
  auto b = [](int hand, Control c) { return Item{Item::Button, hand, c}; };
  auto seek = [](int hand) { return Item{Item::Seek, hand, C::Count}; };
  auto closer = [](int hand) { return Item{Item::Closer, hand, C::Count}; };
  const Item trigger{Item::Trigger, -1, C::Trigger}, grip{Item::Grip, -1, C::Grip};
  switch (type) {
    case ControllerType::Frame:
      if (column == 0)
        return {b(0, C::DpadUp), b(0, C::DpadLeft), b(0, C::DpadRight), b(0, C::DpadDown),
                b(0, C::StickClick), seek(0), closer(0)};
      if (column == 1) return {b(0, C::View), b(1, C::Menu), b(0, C::Bumper), b(1, C::Bumper), trigger, grip};
      return {b(1, C::Y), b(1, C::B), b(1, C::X), b(1, C::A), b(1, C::StickClick), seek(1), closer(1)};
    case ControllerType::Touch:
      if (column == 0) return {b(0, C::StickClick), seek(0), closer(0), b(0, C::Menu), b(0, C::X), b(0, C::Y)};
      if (column == 1) return {trigger, grip};
      return {b(1, C::StickClick), seek(1), closer(1), b(1, C::A), b(1, C::B)};
    case ControllerType::Index:
      if (column == 1) return {trigger, grip};
      return {b(column / 2, C::StickClick), seek(column / 2), closer(column / 2), b(column / 2, C::B),
              b(column / 2, C::A)};
    default:
      if (column == 1) return {trigger};
      return {b(column / 2, C::Menu)};
  }
}

// Labels in a column, each as near as it goes to `want` (its top), kPitch
// apart in the order given: those that would overlap become a block centred
// on theirs, within top..bottom.
std::vector<double> placeRows(const std::vector<double>& wants, double top, double bottom) {
  std::vector<std::vector<double>> blocks;
  for (double want : wants) blocks.push_back({want});
  auto at = [&](const std::vector<double>& b) {
    double sum = 0;
    for (size_t k = 0; k < b.size(); ++k) sum += b[k] - k * kPitch;
    return std::max(top, std::min(bottom - b.size() * kPitch + kit::kSpaceTight, sum / b.size()));
  };
  for (bool again = true; again;) {
    again = false;
    for (size_t i = 1; i < blocks.size(); ++i)
      if (at(blocks[i - 1]) + blocks[i - 1].size() * kPitch > at(blocks[i]) + 0.5) {
        blocks[i - 1].insert(blocks[i - 1].end(), blocks[i].begin(), blocks[i].end());
        blocks.erase(blocks.begin() + static_cast<std::ptrdiff_t>(i));
        again = true;
        break;
      }
  }
  std::vector<double> tops;
  for (const auto& b : blocks)
    for (size_t k = 0; k < b.size(); ++k) tops.push_back(at(b) + k * kPitch);
  return tops;
}


// The notice's glyphs: joined by a +, then after a gesture's the twist's mark.
constexpr double kPlusW = 22, kNoticeTurn = 34;
double noticeGlyphsW(size_t glyphs, bool turn) {
  return static_cast<double>(glyphs) * kNoticeGlyph + static_cast<double>(glyphs - 1) * kPlusW +
         (turn ? kit::kSpaceTight + kNoticeTurn : 0);
}


// A control's ring, glowing in the accent: the one being changed, or held.
void drawRing(cairo_t* cr, double x, double y, const Rgba& accent) {
  constexpr double r = 16;
  for (const auto& [width, alpha] : {std::pair{10.0, 0.15}, {5.0, 0.3}}) {
    cairo_arc(cr, x, y, r + width / 2, 0, 2 * M_PI);
    setColor(cr, accent, alpha);
    cairo_set_line_width(cr, width);
    cairo_stroke(cr);
  }
  cairo_arc(cr, x, y, r, 0, 2 * M_PI);
  setColor(cr, accent, 0.35);
  cairo_fill_preserve(cr);
  setColor(cr, accent);
  cairo_set_line_width(cr, 3);
  cairo_stroke(cr);
}
constexpr double kRingReach = 16 + 10 + 2;


// A slot's job as the page shows it: with grip held and none of its own,
// kInherit.
int shownJob(const ControlMap& map, const ControlSlot& s) {
  if (!s.grip) return static_cast<int>(map.job(s.type, s.hand, s.control));
  return map.hasGrip(s.type, s.hand, s.control) ? static_cast<int>(map.gripJob(s.type, s.hand, s.control))
                                                : ControlsPage::kInherit;
}

// A change of a slot's job (kInherit: none with grip held).
MenuCommand setJob(const ControlSlot& slot, int job) {
  MenuCommand cmd;
  cmd.type = MenuCommand::SetButtonJob;
  cmd.option = slot.pack();
  cmd.value = job;
  return cmd;
}


}  // namespace

namespace controls_page {

bool paintGlyph(cairo_t* cr, const ControllerArt* art, const std::string& name, double cx, double cy,
                double size, double alpha) {
  if (!art) return false;
  const auto it = art->glyphs.find(name);
  if (it == art->glyphs.end() || !it->second) return false;
  const double s = size / (kGlyph * menu_geometry::kRasterScale);
  cairo_save(cr);
  cairo_translate(cr, cx - size / 2, cy - size / 2);
  cairo_scale(cr, s, s);
  cairo_set_source_surface(cr, it->second.get(), 0, 0);
  cairo_paint_with_alpha(cr, alpha);
  cairo_restore(cr);
  return true;
}

// The twist's mark: an arc over a dot, its arrow turning clockwise.
void drawTurn(cairo_t* cr, double cx, double cy, double size, const Rgba& ink, double alpha) {
  const double s = size / 24;
  cairo_save(cr);
  cairo_translate(cr, cx - size / 2, cy - size / 2);
  cairo_scale(cr, s, s);
  cairo_set_line_width(cr, 2.2);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
  cairo_new_path(cr);
  cairo_arc(cr, 12, 15, 7.5, M_PI, 2 * M_PI);
  cairo_move_to(cr, 16.6, 12.6);
  cairo_line_to(cr, 19.5, 15.4);
  cairo_line_to(cr, 22.3, 12.5);
  setColor(cr, ink, alpha);
  cairo_stroke(cr);
  cairo_arc(cr, 12, 15, 2.2, 0, 2 * M_PI);
  cairo_fill(cr);
  cairo_restore(cr);
}

}  // namespace controls_page

bool Menu::Impl::recordingGesture() const {
  return dialog_ == Dialog::EditGesture && controls_ && controls_->editor.step == Step::Buttons && controlsShown();
}

void Menu::Impl::stopRecordingGesture() {
  if (dialog_ != Dialog::EditGesture || !controls_ || controls_->editor.step != Step::Buttons) return;
  closeDialog();
}

void Menu::Impl::setControlsHeld(const uint32_t held[2], uint8_t lost) {
  if (!controls_) return;
  ControlsPage& c = *controls_;
  if (dialog_ == Dialog::EditGesture && c.editor.step == Step::Buttons &&
      ((lost & 1 && c.editor.seen[0]) || (lost & 2 && c.editor.seen[1]))) {
    startRecording(c.editor, held);
    dirty_ = true;
  }
  if (c.held[0] == held[0] && c.held[1] == held[1]) return;
  const uint32_t was[2] = {c.held[0], c.held[1]};
  c.held[0] = held[0], c.held[1] = held[1];
  if (recordingGesture()) recordGesture();
  if (!controlsShown() || dirty_) return;
  // Only what changes is drawn again: a label, and the ring on its control.
  auto changed = [&](int hand, Control control) {
    return control != Control::Count && ((held[hand] ^ was[hand]) & controlBit(control));
  };
  for (const Part& p : c.parts)
    for (int h = 0; h < 2; ++h)
      if ((p.hands >> h & 1) && changed(h, p.control)) browserChanged(p.y - 2, p.y + p.h + 2, p.x - 2, p.x + p.w + 2);
  for (const Lead& l : c.leads)
    if (changed(l.hand, l.control))
      browserChanged(l.y - kRingReach, l.y + kRingReach, l.x - kRingReach, l.x + kRingReach);
}

void Menu::Impl::updateControls(const MenuView& view) {
  if (!controls_) return;
  ControlsPage& c = *controls_;
  std::shared_ptr<const ControllerArt> art;
  if (c.loading.take(art)) {
    c.art = art;
    if (controlsShown()) dirty_ = true;
  }
  if (view.controls == view_.controls) return;
  if (view.controls.type != view_.controls.type) {
    c.notice.reset();
    if (dialog_ == Dialog::ChooseJob || dialog_ == Dialog::ResetButtons || dialog_ == Dialog::EditGesture)
      closeDialog();
  }
  if (controlsShown()) dirty_ = true;
}

namespace {

// A label's item and where its control is on the drawings.
struct Placed {
  Item item;
  std::vector<std::pair<int, std::array<double, 2>>> points;  // by hand
};

// Where each column's labels go: beside their controls on the drawings,
// which move up or down until the highest label starts the group's rows.
void placeLabels(ControlsPage& c, const ControllerArt* art, ControllerType type, double y0, double bottom,
                 std::vector<Placed> (&columns)[3], std::vector<double> (&tops)[3]) {
  // Where each label wants to be: beside its control's point.
  auto point = [&](int hand, const std::string& input, double& x, double& y) {
    if (!c.picture) return false;
    const auto& points = art->hands[hand].points;
    const auto it = points.find(controlOf(input));
    if (it == points.end()) return false;
    x = c.drawX[hand] + it->second[0];
    y = c.drawY + it->second[1];
    return true;
  };
  for (int h = 0; h < 2 && c.picture; ++h) c.drawX[h] = kDrawX[h] + (kDrawW - art->hands[h].width) / 2;
  auto inputOf = [&](const Item& item, int hand) -> std::string {
    if (item.what == Item::Seek || item.what == Item::Closer) return "/input/thumbstick";
    const LayoutControl* lc = layoutControl(type, hand, item.control);
    return lc ? lc->input : std::string();
  };
  auto plan = [&](double drop) {
    c.drawY = y0 + drop;
    for (int col = 0; col < 3; ++col) {
      columns[col].clear();
      std::vector<double> wants;
      for (const Item& item : columnItems(type, col)) {
        Placed placed{item, {}};
        for (int h = 0; h < 2; ++h) {
          if (item.hand >= 0 && item.hand != h) continue;
          const std::string input = inputOf(item, h);
          if (input.empty()) continue;
          double x = 0, y = 0;
          if (point(h, input, x, y)) placed.points.push_back({h, {x, y}});
        }
        if (item.what == Item::Button && !layoutControl(type, item.hand, item.control)) continue;
        if ((item.what == Item::Seek || item.what == Item::Closer) && !controllerLayout(type).stick) continue;
        if (item.what == Item::Grip && !layoutControl(type, 0, Control::Grip)) continue;
        double want = wants.empty() ? y0 : wants.back() + kPitch;
        if (!placed.points.empty()) {
          want = 1e9;
          for (const auto& p : placed.points) want = std::min(want, p.second[1] - kRow / 2);
        }
        if (!c.picture) want = 0;
        wants.push_back(want);
        columns[col].push_back(placed);
      }
      if (c.picture) {
        tops[col] = placeRows(wants, y0, bottom);
      } else {
        tops[col].clear();
        for (size_t i = 0; i < wants.size(); ++i) tops[col].push_back(y0 + kListHeadingH + i * kPitch);
      }
    }
  };
  // The drawings move up or down until the highest label starts the group's rows.
  double drop = 0;
  plan(drop);
  for (int n = 0; n < 2 && c.picture; ++n) {
    double highest = 1e9;
    for (const auto& column : tops)
      for (double top : column) highest = std::min(highest, top);
    if (highest > 1e8) break;
    drop -= highest - y0;
    plan(drop);
  }
}

// A label that can't be changed: its glyph, what it does and how, and its
// tooltip; false for none.
bool fixedLabel(Part& part, std::string& tooltip, const Item& item, const LayoutControl* lc, const ControlsPage& c,
                const ControlsView& v, const Strings& t) {
  const ControlsPageStrings& cp = t.controlsPage;
  const ControllerType type = v.type;
  switch (item.what) {
    case Item::Trigger:
      part.glyphs = {"button_trigger"};
      if (c.view != View::Grip) {
        part.text = t.jobs.choose, part.how = cp.chooseHow, tooltip = cp.chooseTip;
      } else {  // with grip held, each hand's gesture's; one for both where they agree
        const Gesture* g[2] = {v.gestures->find(type, 0, Control::Grip, Control::Trigger),
                               v.gestures->find(type, 1, Control::Grip, Control::Trigger)};
        std::string value[2];
        for (int h = 0; h < 2; ++h) value[h] = g[h] ? gestureValueLabel(g[h]->value, t) : t.jobs.nothing;
        if (!g[0] && !g[1]) {
          part.text = t.jobs.nothing, tooltip = t.gesturePage.gripTriggerNothingTip;
        } else if (value[0] == value[1]) {
          part.text = value[0], part.how = cp.twist;
          tooltip = printed(t.gesturePage.gripTriggerTip, part.text);
        } else {
          part.text = printed("%s %s · %s %s", cp.leftTag, value[0], cp.rightTag, value[1]);
          tooltip = printed(t.gesturePage.gripTriggerHandsTip, value[0], value[1]);
          // Too long: a line for each hand, its value without its group
          // where that is still too long.
          for (int h = 0; h < 2; ++h) {
            const char* tag = h ? cp.rightTag : cp.leftTag;
            part.lines.push_back(printed("%s %s", tag, value[h]));
            part.shorter.push_back(
                printed("%s %s", tag, g[h] ? gestureValueInfo(g[h]->value).label(t) : t.jobs.nothing));
          }
        }
      }
      part.hands = 3, part.control = Control::Trigger;
      break;
    case Item::Grip:
      part.glyphs = {"button_grip"};
      part.text = cp.move, part.how = cp.moveHow, tooltip = cp.moveTip;
      part.hands = 3, part.control = Control::Grip;
      break;
    case Item::Seek:
      part.glyphs = {"button_thumbstick_move"};
      if (c.view == View::Grip) part.text = cp.gripSeek, part.how = cp.seekHow, tooltip = cp.gripSeekTip;
      else part.text = cp.seek, part.how = cp.seekHow, tooltip = cp.seekTip;
      break;
    case Item::Closer:
      part.glyphs = {"button_thumbstick_scroll"};
      if (c.view == View::Grip) part.text = cp.height, part.how = cp.closerHow, tooltip = cp.heightTip;
      else part.text = cp.closer, part.how = cp.closerHow, tooltip = cp.closerTip;
      break;
    case Item::Button:
      if (!lc) return false;
      part.hands = 1 << item.hand, part.control = item.control;
      part.name = buttonName(*lc, t);
      if (lc->fixed) {  // the simple controller's
        part.glyphs = {glyphOf(*lc)};
        part.text = jobLabel(lc->job, t, v.skipSeconds, v.bigSkipSeconds);
      } else if (item.control == Control::StickClick) {  // with grip held, on the stars
        part.glyphs = {glyphOf(*lc)};
        part.text = cp.clearRating, tooltip = cp.clearRatingTip;
      } else {  // it chooses, with grip held too
        part.glyphs = {glyphOf(*lc)};
        part.text = t.jobs.choose, tooltip = cp.chooserVolumeTip;
      }
      break;
  }
  return true;
}

// The notice's sentence, and its glyphs (c.noticeGlyphs).
std::string noticeLine(ControlsPage& c, const LayoutControl* changed, ControllerType type, const ControlsView& v,
                       const Strings& t) {
  const ControlsPageStrings& cp = t.controlsPage;
  std::string line;
  if (const GestureNotice* g = std::get_if<GestureNotice>(&*c.notice)) {
    const std::string who = gestureName(type, g->changed, t);
    const std::string was = gestureValueLabel(g->was, t);
    line = capitalized(g->now == GestureValue::Count
                           ? printed(t.gesturePage.noLonger, who, was)
                           : printed(t.gesturePage.nowDoes, who, gestureValueLabel(g->now, t), was));
    c.noticeGlyphs.clear();
    for (const Control control : gestureControls(g->changed))
      c.noticeGlyphs.push_back(controlGlyphName(type, gestureHand(g->changed), control));
  } else {
    const JobNotice& n = std::get<JobNotice>(*c.notice);
    const std::string who = n.slot.grip ? printed(cp.withGrip, buttonNoun(type, *changed, t))
                                        : capitalized(buttonNoun(type, *changed, t));
    const std::string was = jobLabel(n.was, t, v.skipSeconds, v.bigSkipSeconds);
    const std::string now = jobLabel(n.now, t, v.skipSeconds, v.bigSkipSeconds);
    line = n.now == Job::None ? printed(cp.noLonger, who, was) : printed(cp.nowDoes, who, now, was);
    c.noticeGlyphs = {glyphOf(*changed)};
    if (n.slot.grip) c.noticeGlyphs.insert(c.noticeGlyphs.begin(), "button_grip");
  }
  return line;
}

}  // namespace

void Menu::Impl::layoutControls(PageLayout& page) {
  if (!controls_) controls_ = std::make_unique<ControlsPage>();
  ControlsPage& c = *controls_;
  const Strings& t = text();
  const ControlsPageStrings& cp = t.controlsPage;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  if (c.type != type) {
    c.type = type;
    c.loading.start([type, reuse = std::move(c.art)] {
      return loadControllerArt(layoutSources(type), kDrawW, 4 * kDrawW, kGlyph, menu_geometry::kRasterScale,
                               reuse);
    });
    c.art = nullptr;
  }
  c.parts.clear();
  c.leads.clear();
  c.headings.clear();
  c.headingX.clear();

  // Grip combinations, where a button can take one, and gestures: the well
  // under the drawings switches the labels to them.
  const bool combos = gripCombos(type), gestures = gesturesFor(type);
  if ((c.view == View::Grip && !combos) || (c.view == View::Gestures && !gestures)) c.view = View::Buttons;
  GroupLayout group = page.groupAt(0, kPageL, kTop, kPageR - kPageL, typeTitle(type, cp),
                                   {t.reset, combos ? cp.resetGripTip : cp.resetTip, [this] {
                                      controls_->notice.reset();
                                      openDialog(Dialog::ResetButtons, "");
                                      return MenuCommand{};
                                    }});
  group.room(kAreaH);
  const size_t firstButton = buttons_.size();  // the labels' and rows'
  const double y0 = kAreaTop, areaBottom = kAreaTop + kAreaH;
  const double bottom = areaBottom - kRow - kit::kSpace;  // the labels'
  c.artTop = y0, c.artBottom = areaBottom;
  const ControllerArt* art = c.art.get();
  c.picture = art && art->hands[0].image && art->hands[1].image && c.view != View::Gestures;

  // While the drawings load, no labels yet; without them, a list. The
  // gestures are a list either way.
  const bool laid = art || !c.loading.running();
  if (c.view == View::Gestures && laid) layoutGestureList(y0);
  if (c.view != View::Gestures && laid) layoutControlLabels(y0, bottom);

#ifndef NDEBUG
  // The labels and rows stay in the group: its height is fixed, for the page never scrolls.
  for (const Part& part : c.parts)
    if (part.y + part.h > bottom + 0.5)
      std::fprintf(stderr, "[fit] Controls: '%s' ends %.0f px below its group%s\n", part.text.c_str(),
                   part.y + part.h - bottom, fitCase_ ? fitCase_ : "");
#endif
  layoutControlsNotice(laid, y0, bottom, firstButton);
  if (combos || gestures) layoutControlsWell(combos, gestures, areaBottom);

  const double hints = switchWidth(cp.showHints);
  addSwitch(kPageR - kit::kGroupPadX - hints, areaBottom - kRow, hints, kRow, cp.showHints,
            view_.showHints, command(MenuCommand::ToggleShowHints));

  const double vibration = switchWidth(t.vibration);
  const double models = switchWidth(t.showControllerModels);
  const double switches = vibration + models + 2 * kit::kGroupPadX;
  const auto box = page.groupAt(1, kPageR - switches, kUnderY, switches, t.groupControllers).room(kRow);
  addSwitch(box.x, box.y, vibration, kRow, t.vibration, view_.vibration,
            command(MenuCommand::ToggleVibration)).tooltip = t.vibrationHint;
  addSwitch(box.x + vibration, box.y, models, kRow, t.showControllerModels, view_.showControllerModels,
            command(MenuCommand::ToggleControllerModels)).tooltip = t.showControllerModelsHint;

  // How far Skip and Big skip go.
  {
    GroupLayout g = page.groupAt(0, kPageL, kUnderY, kPageR - kPageL - switches - kit::kSpace, t.groupPlayback);
    const GroupLayout::Box row = g.room(kRow);
    const double half = (row.w - kit::kSpace) / 2;
    double labelW = 0;
    for (const char* label : {cp.skip, cp.bigSkip}) labelW = std::max(labelW, textWidth(label, kit::kRowSize, false));
    labelW = std::clamp(std::ceil(labelW) + 2 * kit::kSpace + 2, 150.0, 300.0);
    auto format = [&t](int seconds, bool tick) {
      return tick ? std::to_string(seconds) : skipLength(seconds, t);
    };
    static const Settings defaults;
    struct Skip {
      const char* label;
      MenuCommand::Type type;
      int now;
      SkipRange range;
      int mark;
      const char* tip;
    };
    const Skip skips[2] = {
        {cp.skip, MenuCommand::SetSkipSeconds, v.skipSeconds, kSkipRange, defaults.skipSeconds, cp.skipTip},
        {cp.bigSkip, MenuCommand::SetBigSkipSeconds, v.bigSkipSeconds, kBigSkipRange, defaults.bigSkipSeconds,
         cp.bigSkipTip}};
    for (int i = 0; i < 2; ++i) {
      const Skip& s = skips[i];
      const size_t first = buttons_.size();
      const double x = row.x + i * (half + kit::kSpace);
      addValue(x, row.y, half, labelW, kRow, s.label, s.type, s.now, s.range.least, s.range.most,
               skipLength(s.now, t), s.range.step, command(s.type, std::max(s.range.least, s.now - s.range.step)),
               command(s.type, std::min(s.range.most, s.now + s.range.step)));
      Row(*this, first, x + half).format(format).mark(s.mark).tip(s.tip);
    }
  }
}

// The controls' labels: beside the drawings, each with a line to its
// control, else as a list.
void Menu::Impl::layoutControlLabels(double y0, double bottom) {
  ControlsPage& c = *controls_;
  const Strings& t = text();
  const ControlsPageStrings& cp = t.controlsPage;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  // An invisible part with a tooltip (flush labels, gestures).
  auto tip = [this](double x, double y, double w, double h, const std::string& text) {
    if (text.empty()) return;
    Button b;
    b.panel = kBrowser;
    b.x = x, b.y = y, b.w = w, b.h = h;
    b.staticText = b.disabled = true;
    b.action = [] { return MenuCommand{}; };
    b.tooltip = text;
    buttons_.push_back(b);
  };
  auto howWidth = [this](const Part& p) {
    double w = kLabelGlyph + kit::kSpaceTight + 4 + textWidth(p.text, kLabelSize, false);
    if (!p.how.empty()) w += kit::kSpaceTight + textWidth("· " + p.how, kHowSize, false);
    return w;
  };
  std::vector<Placed> columns[3];
  std::vector<double> tops[3];
  placeLabels(c, c.art.get(), type, y0, bottom, columns, tops);
  if (!c.picture) {
    // As a list: the left controller's, what both do, the right one's.
    std::vector<Placed> lists[3];
    for (int col = 0; col < 3; ++col)
      for (const Placed& p : columns[col]) lists[p.item.hand < 0 ? 1 : 2 * p.item.hand].push_back(p);
    const char* headings[3] = {t.controls.left, t.controls.either, t.controls.right};
    for (int col = 0; col < 3; ++col) {
      columns[col] = lists[col];
      tops[col].clear();
      for (size_t i = 0; i < lists[col].size(); ++i) tops[col].push_back(y0 + kListHeadingH + i * kPitch);
      if (!lists[col].empty()) {
        c.headings.push_back(headings[col]);
        c.headingX.push_back(PageLayout::columnX(col) + kit::kGroupPadX + kit::kSpace);
      }
    }
  }

  for (int col = 0; col < 3; ++col) {
    const double x = c.picture ? kLabelX[col] : PageLayout::columnX(col) + kit::kGroupPadX;
    const double w = c.picture ? kLabelW[col] : PageLayout::kColumnW - 2 * kit::kGroupPadX;
    for (size_t i = 0; i < columns[col].size(); ++i) {
      const Placed& p = columns[col][i];
      const Item& item = p.item;
      const double y = tops[col][i], cy = y + kRow / 2;
      // Which edge faces the drawing: outside the left one its right edge;
      // between them, by hand.
      const int side = col == 0 ? 1 : col == 2 ? -1 : item.hand > 0 ? 1 : -1;
      const LayoutControl* lc =
          item.what == Item::Button ? layoutControl(type, item.hand, item.control) : nullptr;
      // With grip held, a stick's click and a button that chooses keep a
      // job of their own: shown as fixed.
      const bool grip = c.view == View::Grip;
      if (lc && !lc->fixed && (!grip || v.map->takesGrip(type, item.hand, item.control))) {
        const ControlSlot slot{type, item.hand, item.control, grip};
        // With grip held and no grip job: its own, dim.
        const int shown = shownJob(*v.map, slot);
        const Job job = shown == ControlsPage::kInherit ? v.map->job(type, item.hand, item.control)
                                                       : static_cast<Job>(shown);
        Part part;
        part.kind = Part::Label;
        part.x = x, part.y = y, part.w = w, part.h = kRow;
        part.glyphs = {glyphOf(*lc)};
        part.name = buttonName(*lc, t);
        part.text = jobLabel(job, t, v.skipSeconds, v.bigSkipSeconds);
        part.inherited = shown == ControlsPage::kInherit;
        part.faint = job == Job::None && !grip;
        part.hands = 1 << item.hand;
        part.control = item.control;
        // The gestures it is in, alone (with grip held: with the grip): a
        // mark, and its tooltip names them.
        std::string twists;
        for (const Gesture& g : v.gestures->list(type))
          if ((g.hands >> item.hand & 1) && g.has(item.control) && g.has(Control::Grip) == grip)
            twists += (twists.empty() ? "" : "; ") +
                      capitalized(printed(t.gesturePage.labelTip, gestureName(type, g, t),
                                          gestureValueLabel(g.value, t)));
        part.twist = !twists.empty();
        const bool open = dialog_ == Dialog::ChooseJob && c.open == slot;
        Button b;
        b.panel = kBrowser;
        b.x = x, b.y = y, b.w = w, b.h = kRow;
        b.radius = kit::kCorner;
        b.latched = open;
        b.tooltip = buttonName(*lc, t);
        if (grip) b.tooltip = printed(part.inherited ? cp.gripInheritsTip : cp.gripPlus, b.tooltip);
        if (part.twist) b.tooltip = twists;
        b.part = PartKind::Control, b.look = static_cast<int>(c.parts.size());
        b.action = [this, slot, job] {
          ControlsPage& page = *controls_;
          page.open = slot;
          page.section = jobInfo(job).section == JobSection::None ? JobSection::General
                                                                  : jobInfo(job).section;
          page.notice.reset();
          openDialog(Dialog::ChooseJob, "");
          return MenuCommand{};
        };
        buttons_.push_back(b);
        c.parts.push_back(part);
        if (!p.points.empty())
          c.leads.push_back({side < 0 ? x - 6 : x + w + 6, cy, p.points[0].second[0], p.points[0].second[1],
                             false, item.hand, item.control});
        continue;
      }
      Part part;
      part.kind = Part::Fixed;
      part.x = x + kit::kSpace, part.y = y, part.w = w - 2 * kit::kSpace, part.h = kRow;
      std::string tooltip;
      if (!fixedLabel(part, tooltip, item, lc, c, v, t)) continue;
      const double contentW = howWidth(part);
      part.align = !c.picture ? 'l' : item.hand < 0 ? 'c' : side > 0 ? 'r' : 'l';
      tip(x, y, w, kRow, tooltip);
      c.parts.push_back(part);
      if (item.hand >= 0) {
        if (!p.points.empty())
          c.leads.push_back({side < 0 ? x + 6 : x + w - 6, cy, p.points[0].second[0],
                             p.points[0].second[1], true, item.hand, part.control});
      } else {
        const double cx = x + w / 2;
        for (const auto& [hand, at] : p.points)
          c.leads.push_back({hand ? cx + contentW / 2 + 10 : cx - contentW / 2 - 10, cy, at[0], at[1], true,
                             hand, part.control});
      }
    }
  }
}

// The notice after a change that replaced a job or a gesture's value, or
// took a gesture away: as low as it goes across the middle without
// covering a label or a row (between the drawings' handles; under a list,
// else in its middle column).
void Menu::Impl::layoutControlsNotice(bool laid, double y0, double bottom, size_t firstButton) {
  ControlsPage& c = *controls_;
  const Strings& t = text();
  const ControlsPageStrings& cp = t.controlsPage;
  const ControlsView& v = view_.controls;
  const ControllerType type = v.type;
  const JobNotice* job = c.notice ? std::get_if<JobNotice>(&*c.notice) : nullptr;
  const bool turn = c.notice && std::holds_alternative<GestureNotice>(*c.notice);
  const LayoutControl* changed =
      job && job->slot.type == type ? layoutControl(type, job->slot.hand, job->slot.control) : nullptr;
  if (laid && (changed || turn)) {
    const std::string line = noticeLine(c, changed, type, v, t);
    c.noticeText = line;
    const double undoW = textWidth(t.stash.undo, kUndoSize, false) + 2 * 20;
    const double fixed = 28 + noticeGlyphsW(c.noticeGlyphs.size(), turn) + kit::kSpace + kit::kSpace +
                         kit::kSpaceTight + undoW + kit::kSpace;
    // Its size at most maxW wide: one line, two as even as they go, or more.
    struct Shape {
      double w, h, wrapW, textH;
      int lines;
    };
    auto shape = [&](double maxW) {
      Shape s{};
      const double room = maxW - fixed;
      s.lines = wrappedLines(line, room, kPillSize, kNoticeLines);
      double textW = 0;
      if (s.lines <= 1) {
        textW = s.wrapW = textWidth(line, kPillSize, false);
      } else if (s.lines == 2) {
        twoLines(line, room, kPillSize, s.wrapW, s.textH);
        textW = s.wrapW;
      } else {
        int pw = 0, ph = 0;
        pango_layout_get_pixel_size(textLayout(canvases_[kMain].cr(), line, kPillSize, false, room, s.lines, false),
                                    &pw, &ph);
        s.wrapW = room, textW = pw, s.textH = ph;
      }
      s.w = std::min(maxW, std::ceil(fixed + textW));
      s.h = std::max<double>(kPillH, std::ceil(s.textH + 2 * kNoticePadY));
      return s;
    };
    // Covering no label nor row (nor the list's headings).
    const double lowest = y0 + (c.picture ? 0 : kListHeadingH);
    auto clear = [&](double x, double y, double w, double h) {
      for (const Part& p : c.parts)
        if (p.kind != Part::Job && x < p.x + p.w + kit::kSpaceTight && p.x - kit::kSpaceTight < x + w &&
            y < p.y + p.h + kit::kSpaceTight && p.y - kit::kSpaceTight < y + h)
          return false;
      for (const Button& b : buttons_)  // Add gesture
        if (b.panel == kBrowser && b.icon == Icon::Plus && x < b.x + b.w && b.x < x + w && y < b.y + b.h &&
            b.y < y + h)
          return false;
      return true;
    };
    const double middle = c.picture ? kMidW : PageLayout::kColumnW - 2 * kit::kGroupPadX;
    Shape s{};
    double x = 0, y = -1;
    for (const double maxW : {kNoticeW, std::max(middle, fixed + 120)}) {
      s = shape(maxW);
      x = std::round(kPageCenterX - s.w / 2);
      for (double at = bottom - s.h; at >= lowest && y < 0; at -= 4)
        if (clear(x, at, s.w, s.h)) y = at;
      if (y >= 0) break;
    }
    c.noticeCovers = y < 0;
    if (c.noticeCovers) {
      // Nowhere clear (a full column of gestures): at the bottom, as wide
      // as it goes, and the labels and rows it covers go while it shows, so
      // none is drawn over it nor pointed at through it.
      s = shape(kNoticeW);
      x = std::round(kPageCenterX - s.w / 2);
      y = bottom - s.h;
      buttons_.erase(std::remove_if(buttons_.begin() + static_cast<std::ptrdiff_t>(firstButton), buttons_.end(),
                                    [&](const Button& b) {
                                      return b.panel == kBrowser && x < b.x + b.w && b.x < x + s.w &&
                                             y < b.y + b.h && b.y < y + s.h;
                                    }),
                     buttons_.end());
    }
    const double w = s.w;
    c.noticeLines = s.lines, c.noticeWrapW = s.wrapW, c.noticeTextH = s.textH;
    c.noticeBox[0] = x, c.noticeBox[1] = y, c.noticeBox[2] = w, c.noticeBox[3] = s.h;
    Button undo = textButton(t.stash.undo, Icon::None, [this, n = *c.notice] {
      controls_->notice.reset();
      MenuCommand cmd;
      if (const GestureNotice* g = std::get_if<GestureNotice>(&n)) {
        cmd.type = MenuCommand::RestoreGestures;
        cmd.option = static_cast<int>(controls_->type);
        cmd.path = g->gestures;
        return cmd;
      }
      const JobNotice& j = std::get<JobNotice>(n);
      cmd.type = MenuCommand::RestoreButton;
      cmd.option = ControlSlot{j.slot.type, j.slot.hand, j.slot.control, false}.pack();
      cmd.value = j.before;
      return cmd;
    });
    undo.panel = kBrowser;
    undo.fontSize = kUndoSize;
    undo.w = undoW, undo.h = kUndoH;
    undo.x = x + w - kit::kSpace - undoW;
    undo.y = y + (s.h - kUndoH) / 2;
    undo.radius = kit::kCorner;
    undo.tooltip = cp.undoTip;
    buttons_.push_back(undo);
  } else {
    c.noticeBox[2] = 0;
    c.noticeCovers = false;
  }
}

// Under the drawings: the buttons' jobs alone, with grip held, or the gestures.
void Menu::Impl::layoutControlsWell(bool combos, bool gestures, double areaBottom) {
  ControlsPage& c = *controls_;
  const ControlsPageStrings& cp = text().controlsPage;
  constexpr double in = kit::kSpacePiece;
  constexpr int size = 23;
  struct Choice {
    const char* name;
    View view;
  };
  std::vector<Choice> views{{cp.buttons, View::Buttons}};
  if (combos) views.push_back({cp.withGripHeld, View::Grip});
  if (gestures) views.push_back({cp.gestures, View::Gestures});
  std::vector<double> widths;
  double total = in;
  for (const Choice& view : views) total += widths.emplace_back(textWidth(view.name, size, false) + 2 * 22) + in;
  Button well;
  well.panel = kBrowser;
  well.well = true;
  well.x = std::round(kPageCenterX - total / 2), well.y = areaBottom - kRow;
  well.w = total, well.h = kRow;
  well.radius = kit::kCorner;
  buttons_.push_back(well);
  double x = well.x + in;
  for (size_t i = 0; i < views.size(); ++i) {
    const View view = views[i].view;
    Button b = textButton(views[i].name, Icon::None,
                          [this, view] {
                            controls_->view = view;
                            controls_->notice.reset();
                            dirty_ = true;
                            return MenuCommand{};
                          },
                          c.view == view);
    b.panel = kBrowser;
    b.piece = true;
    b.radius = kit::kPieceCorner;
    b.fontSize = size;
    b.x = x, b.y = well.y + in, b.w = widths[i], b.h = kRow - 2 * in;
    buttons_.push_back(b);
    x += widths[i] + in;
  }
}


// The drawings, the lines to their controls, the flush labels, the
// gestures and the notice's pill; the buttons go over them.
void Menu::Impl::drawControls(cairo_t* cr) {
  if (!controls_) return;
  const ControlsPage& c = *controls_;
  const Palette pal = palette();
  const ControllerArt* art = c.art.get();
  if (c.picture && art) {
    const double h = c.artBottom - c.artTop;
    const bool cut = c.drawY < c.artTop;
    for (int hand = 0; hand < 2; ++hand) {
      const ControllerArt::Drawing& d = art->hands[hand];
      cairo_save(cr);
      cairo_rectangle(cr, kDrawX[hand] - kDrawW, c.artTop, 3 * kDrawW, h);
      cairo_clip(cr);
      cairo_pattern_t* image = cairo_pattern_create_for_surface(d.image.get());
      cairo_matrix_t m;
      cairo_matrix_init_scale(&m, menu_geometry::kRasterScale, menu_geometry::kRasterScale);
      cairo_matrix_translate(&m, -c.drawX[hand], -c.drawY);
      cairo_pattern_set_matrix(image, &m);
      cairo_set_source(cr, image);
      cairo_pattern_t* fade = cairo_pattern_create_linear(0, c.artTop, 0, c.artBottom);
      cairo_pattern_add_color_stop_rgba(fade, 0, 0, 0, 0, cut ? 0 : 1);
      if (cut) cairo_pattern_add_color_stop_rgba(fade, kFadeTop / h, 0, 0, 0, 1);
      cairo_pattern_add_color_stop_rgba(fade, 1 - kFadeBottom / h, 0, 0, 0, 1);
      cairo_pattern_add_color_stop_rgba(fade, 1, 0, 0, 0, 0);
      cairo_mask(cr, fade);
      cairo_pattern_destroy(fade);
      cairo_pattern_destroy(image);
      cairo_restore(cr);
    }
    // The lines: a button's in the accent, a fixed control's dashed.
    cairo_set_line_width(cr, 2.5);
    for (const Lead& l : c.leads)
      if (!l.fixed) {
        cairo_move_to(cr, l.ax, l.ay);
        cairo_line_to(cr, l.x, l.y);
      }
    setColor(cr, pal.accent, 0.75);
    cairo_stroke(cr);
    const double dash[] = {5, 5};
    cairo_set_dash(cr, dash, 2, 0);
    for (const Lead& l : c.leads)
      if (l.fixed) {
        cairo_move_to(cr, l.ax, l.ay);
        cairo_line_to(cr, l.x, l.y);
      }
    cairo_set_source_rgba(cr, 1, 1, 1, 0.34);
    cairo_stroke(cr);
    cairo_set_dash(cr, nullptr, 0, 0);
    // A ring round the control being changed, and round those held.
    for (const Lead& l : c.leads) {
      const bool open = dialog_ == Dialog::ChooseJob && !l.fixed && c.open.hand == l.hand &&
                        c.open.control == l.control;
      const bool held = l.control != Control::Count && (c.held[l.hand] & controlBit(l.control));
      if (open || held) drawRing(cr, l.x, l.y, pal.accent);
    }
    for (const Lead& l : c.leads) {
      cairo_arc(cr, l.x, l.y, 10, 0, 2 * M_PI);
      cairo_set_source_rgba(cr, 6 / 255.0, 8 / 255.0, 12 / 255.0, 0.9);
      cairo_fill(cr);
      cairo_arc(cr, l.x, l.y, l.fixed ? 6 : 7, 0, 2 * M_PI);
      if (l.fixed) cairo_set_source_rgba(cr, 1, 1, 1, 0.5);
      else setColor(cr, pal.accent);
      cairo_fill(cr);
    }
  }
  for (size_t i = 0; i < c.headings.size(); ++i)
    drawText(cr, c.headings[i], c.headingX[i], c.artTop, 400, kListHeadingH, kit::kGroupTitleSize, true, false,
             pal.textDim.r, pal.textDim.g, pal.textDim.b);

  for (size_t i = 0; i < c.parts.size(); ++i) {
    const Part& p = c.parts[i];
    const double cy = p.y + p.h / 2;
    const double* box = c.noticeBox;
    if (c.noticeCovers && box[0] < p.x + p.w && p.x < box[0] + box[2] && box[1] < p.y + p.h && p.y < box[1] + box[3])
      continue;
    if (p.kind == Part::Fixed) {
      // Its glyph, what it does (dim) and how (faint), to one side or centred.
      // Without SteamVR's glyph, the control's name in its place. Too long,
      // it goes without how, then what it does is shortened at its end.
      const bool glyph = art && art->glyphs.count(p.glyphs[0]);
      const std::string name = p.name.empty() ? glyphName(p.glyphs[0], text().controlsPage) : p.name;
      const bool named = !glyph && !name.empty();
      const double nameW = named ? std::min(textWidth(name, kLabelSize, true), p.w / 2) : kLabelGlyph;
      const double textW = textWidth(p.text, kLabelSize, false);
      std::string how = p.how.empty() ? std::string() : "· " + p.how;
      double w = nameW + kit::kSpaceTight + 4 + textW;
      if (!how.empty() && w + kit::kSpaceTight + textWidth(how, kHowSize, false) > p.w) how.clear();
      if (!how.empty()) w += kit::kSpaceTight + textWidth(how, kHowSize, false);
      // Still too long: its lines, where it has them.
      std::vector<std::string> lines;
      if (w > p.w && !p.lines.empty()) {
        const double room = p.w - nameW - kit::kSpaceTight - 4;
        double widest = 0;
        for (size_t l = 0; l < p.lines.size(); ++l) {
          const bool fits = textWidth(p.lines[l], kHowSize, false) <= room;
          lines.push_back(fits ? p.lines[l] : p.shorter[l]);
          widest = std::max(widest, textWidth(lines.back(), kHowSize, false));
        }
        w = p.w - room + std::min(widest, room);
      }
      double x = p.align == 'r' ? p.x + p.w - w : p.align == 'c' ? p.x + (p.w - w) / 2 : p.x;
      x = std::max(x, p.x);
      if (named)
        drawTextEnd(cr, name, x, p.y, nameW + 2, p.h, kLabelSize, true, pal.textDim.r, pal.textDim.g,
                    pal.textDim.b);
      else
        paintGlyph(cr, art, p.glyphs[0], x + kLabelGlyph / 2, cy, kLabelGlyph, 0.75);
      x += nameW + kit::kSpaceTight + 4;
      bool lit = false;
      for (int h = 0; h < 2; ++h)
        lit = lit || ((p.hands >> h & 1) && p.control != Control::Count && (c.held[h] & controlBit(p.control)));
      const Rgba& ink = lit ? pal.textAccent : pal.textDim;
      const double lineH = p.h / 2 + 2;
      for (size_t l = 0; l < lines.size(); ++l)
        drawTextEnd(cr, lines[l], x, cy + (l - lines.size() / 2.0) * lineH, p.x + p.w - x, lineH, kHowSize, false,
                    ink.r, ink.g, ink.b);
      if (lines.empty())
        drawTextEnd(cr, p.text, x, p.y, std::min(textW + 2, p.x + p.w - x), p.h, kLabelSize, false, ink.r, ink.g,
                    ink.b);
      x += textW + kit::kSpaceTight;
      if (!how.empty())
        drawText(cr, how, x, p.y, p.x + p.w - x, p.h, kHowSize, false, false, pal.faint.r, pal.faint.g,
                 pal.faint.b);
    } else if (p.kind == Part::Gesture && p.fixed) {
      const double ink[4] = {pal.textDim.r, pal.textDim.g, pal.textDim.b, 1};
      gestureRow(cr, static_cast<int>(i), ink);
    }
  }

  // The notice: the app's message pill, the button's glyph where it has its
  // icon, Undo (a button) inside its right end.
  if (c.noticeBox[2] > 0) {
    const double x = c.noticeBox[0], y = c.noticeBox[1], w = c.noticeBox[2], h = c.noticeBox[3];
    drawFinish(cr, Finish::Pop, x, y, w, h, h / 2);
    const bool turn = c.notice && std::holds_alternative<GestureNotice>(*c.notice);
    double gx = x + 28;
    for (size_t i = 0; i < c.noticeGlyphs.size(); ++i) {
      if (i) {
        drawText(cr, "+", gx, y, kPlusW, h, kHowSize, false, true, pal.textDim.r, pal.textDim.g, pal.textDim.b);
        gx += kPlusW;
      }
      paintGlyph(cr, art, c.noticeGlyphs[i], gx + kNoticeGlyph / 2, y + h / 2, kNoticeGlyph);
      gx += kNoticeGlyph;
    }
    if (turn) drawTurn(cr, gx + kit::kSpaceTight + kNoticeTurn / 2, y + h / 2, kNoticeTurn, pal.textAccent);
    const double textX = x + 28 + noticeGlyphsW(c.noticeGlyphs.size(), turn) + kit::kSpace;
    const double undoX = x + w - kit::kSpace - (textWidth(text().stash.undo, kUndoSize, false) + 2 * 20);
    if (c.noticeLines <= 1) {
      drawText(cr, c.noticeText, textX, y, undoX - kit::kSpace - kit::kSpaceTight - textX, h, kPillSize, false,
               false, pal.text.r, pal.text.g, pal.text.b);
    } else {
      const double ink[4] = {pal.text.r, pal.text.g, pal.text.b, 1};
      drawTextLines(cr, c.noticeText, textX, y + (h - c.noticeTextH) / 2, c.noticeWrapW, kPillSize,
                    c.noticeLines, ink, false);
    }
  }
}

// A button's label (its glyph and job), and a job in the chooser (its label
// and the glyphs of the buttons that do it).
void Menu::Impl::drawControlPart(cairo_t* cr, const Button& b, const double ink[4]) const {
  if (!controls_ || b.look < 0 || b.look >= static_cast<int>(controls_->parts.size())) return;
  const ControlsPage& c = *controls_;
  const Part& p = c.parts[static_cast<size_t>(b.look)];
  const Palette pal = palette();
  const ControllerArt* art = c.art.get();
  const double cy = b.y + b.h / 2;
  if (p.kind == Part::Label) {
    bool lit = false;
    for (int h = 0; h < 2; ++h)
      lit = lit || ((p.hands >> h & 1) && (c.held[h] & controlBit(p.control)));
    double x = b.x + kit::kSpace;
    if (paintGlyph(cr, art, p.glyphs[0], x + kLabelGlyph / 2, cy, kLabelGlyph)) {
      x += kLabelGlyph + 12;
    } else {  // without SteamVR's glyph: the button's name
      const double w = std::min(textWidth(p.name, kLabelSize, true), b.w / 2);
      drawTextEnd(cr, p.name, x, b.y, w + 2, b.h, kLabelSize, true, pal.textDim.r, pal.textDim.g, pal.textDim.b,
                  ink[3]);
      x += w + 14;
    }
    double r = ink[0], g = ink[1], bl = ink[2];
    if (lit) r = pal.textAccent.r, g = pal.textAccent.g, bl = pal.textAccent.b;
    else if (p.inherited && !b.latched) r = pal.textDim.r, g = pal.textDim.g, bl = pal.textDim.b;
    else if (p.faint && !b.latched) r = pal.faint.r, g = pal.faint.g, bl = pal.faint.b;
    // A gesture's button: the twist's mark at its end, closer to it than
    // text is. Too long, the job is shortened at its end.
    const double end = b.x + b.w - (p.twist ? kit::kSpaceTight + kLabelTurn + kit::kSpacePiece : kit::kSpace);
    drawTextEnd(cr, p.text, x, b.y, end - x, b.h, kLabelSize, false, r, g, bl, ink[3]);
    if (p.twist) drawTurn(cr, b.x + b.w - kit::kSpaceTight - kLabelTurn / 2, cy, kLabelTurn, pal.textAccent, ink[3]);
    return;
  }
  if (p.kind == Part::Gesture) {
    gestureRow(cr, b.look, ink);
    return;
  }
  if (p.kind == Part::Add) {  // its + in the accent, its words dim
    constexpr double icon = 26;
    drawIcon(cr, Icon::Plus, b.x + kit::kSpace + icon / 2, cy, icon, pal.textAccent.r, pal.textAccent.g,
             pal.textAccent.b, ink[3]);
    const double x = b.x + kit::kSpace + icon + 12;
    drawText(cr, p.text, x, b.y, b.x + b.w - kit::kSpace - x, b.h, kLabelSize, false, false, pal.textDim.r,
             pal.textDim.g, pal.textDim.b, ink[3]);
    return;
  }
  if (p.kind != Part::Job) return;
  // The job's name first, then the glyphs of the buttons doing it from the
  // right (before the chosen one's dot), as many as fit beside it: the rest
  // as "+N".
  const double left = b.x + kit::kSpace, end = b.x + b.w - kit::kSpace - 8 - 14;
  constexpr int kChipText = 19;
  constexpr double kGap = 10, kTextGap = 14, kPlus = 16;
  // Where a value works, after its name (faint).
  const double whereW = p.how.empty() ? 0 : textWidth(p.how, kHowSize, false) + kGap;
  const double textW = std::min(textWidth(p.text, kJobSize, false) + whereW, end - left);
  auto glyphShown = [&](const std::string& glyph) { return art && art->glyphs.count(glyph); };
  // A glyph, else (no SteamVR glyphs) the button's name.
  auto chipW = [&](const std::string& glyph, const std::string& name) {
    return glyphShown(glyph) ? kChipGlyph : textWidth(name, kChipText, true);
  };
  auto unitW = [&](size_t i) {
    double w = chipW(p.glyphs[i], p.names[i]);
    if (!p.withs[i].empty()) w += kPlus + chipW(p.withs[i], p.withNames[i]);
    if (!p.tags[i].empty() && glyphShown(p.glyphs[i])) w += 4 + textWidth(p.tags[i], kChipText, true);
    return w;
  };
  const size_t all = p.glyphs.size();
  const double room = end - left - textW - kTextGap;
  // All of them where they fit; else as many as leave room for "+N".
  double total = 0;
  for (size_t i = 0; i < all; ++i) total += (i ? kGap : 0) + unitW(i);
  size_t shown = all;
  if (total > room) {
    double used = 0;
    for (shown = 0; shown < all; ++shown) {
      const double w = used + (shown ? kGap : 0) + unitW(shown);
      if (w + kGap + textWidth("+" + std::to_string(all - shown - 1), kChipText, true) > room) break;
      used = w;
    }
  }
  double right = end;
  if (shown < all) {
    const std::string more = "+" + std::to_string(all - shown);
    const double w = textWidth(more, kChipText, true);
    if (w <= room) {
      drawText(cr, more, right - w, b.y, w + 2, b.h, kChipText, true, false, pal.textDim.r, pal.textDim.g,
               pal.textDim.b, ink[3]);
      right -= w + kGap;
    }
  }
  auto chip = [&](const std::string& glyph, const std::string& name) {
    if (paintGlyph(cr, art, glyph, right - kChipGlyph / 2, cy, kChipGlyph)) {
      right -= kChipGlyph;
      return;
    }
    const double w = textWidth(name, kChipText, true);
    drawText(cr, name, right - w, b.y, w + 2, b.h, kChipText, true, false, pal.textDim.r, pal.textDim.g,
             pal.textDim.b, ink[3]);
    right -= w;
  };
  for (size_t i = shown; i-- > 0;) {
    chip(p.glyphs[i], p.names[i]);
    if (!p.withs[i].empty()) {  // the button held with it (grip) + the button
      drawText(cr, "+", right - kPlus, b.y, kPlus, b.h, kChipText, false, true, pal.faint.r, pal.faint.g,
               pal.faint.b, ink[3]);
      right -= kPlus;
      chip(p.withs[i], p.withNames[i]);
    }
    // The hand's letter before a glyph (a name without one has it).
    if (!p.tags[i].empty() && glyphShown(p.glyphs[i])) {
      const double w = textWidth(p.tags[i], kChipText, true);
      drawText(cr, p.tags[i], right - 4 - w, b.y, w + 2, b.h, kChipText, true, false, pal.textDim.r,
               pal.textDim.g, pal.textDim.b, ink[3]);
      right -= 4 + w;
    }
    right -= kGap;
  }
  const double nameW = std::max(0.0, std::max(right + kGap - kTextGap, left + textW) - left - whereW);
  drawText(cr, p.text, left, b.y, nameW, b.h, kJobSize, false, false, ink[0], ink[1], ink[2], ink[3]);
  if (whereW > 0) {
    const double x = left + std::min(nameW, textWidth(p.text, kJobSize, false)) + kGap;
    drawText(cr, p.how, x, b.y, whereW, b.h, kHowSize, false, false, pal.faint.r, pal.faint.g, pal.faint.b,
             ink[3]);
  }
}

// The chooser for a button's job, Reset's question, and the gestures' editor.
void Menu::Impl::layoutControlsDialog() {
  if (!controls_) controls_ = std::make_unique<ControlsPage>();
  ControlsPage& c = *controls_;
  const Strings& t = text();
  const ControlsPageStrings& cp = t.controlsPage;
  const ControlsView& v = view_.controls;
  if (dialog_ == Dialog::EditGesture) {
    layoutGestureEditor();
    return;
  }
  auto close = [this] {
    closeDialog();
    return MenuCommand{};
  };
  if (dialog_ == Dialog::ResetButtons) {
    DialogLayout dialog(*this, DialogLayout::kNarrow);
    dialog.title(cp.resetTitle);
    dialog.line(typeTitle(v.type, cp), DialogLayout::Ink::Strong);
    dialog.line(gripCombos(v.type) ? cp.resetGripTip : cp.resetTip);
    dialog.button(textButton(t.cancel, Icon::None, close));
    dialog.button(textButton(t.reset, Icon::None,
                             [this, type = v.type] {
                               closeDialog();
                               controls_->notice.reset();
                               MenuCommand cmd;
                               cmd.type = MenuCommand::ResetButtons;
                               cmd.value = static_cast<double>(type);
                               return cmd;
                             },
                             true));
    return;
  }
  const ControlSlot slot = c.open;
  const LayoutControl* lc = slot.type == v.type ? layoutControl(slot.type, slot.hand, slot.control) : nullptr;
  if (!lc) {
    closeDialog();
    return;
  }
  // Its job; with grip held, kInherit while it has none of its own.
  const int now = shownJob(*v.map, slot);
  // Menu's last button: every other job, and Nothing, is greyed out.
  const bool kept = !slot.grip && !v.map->allowed(slot.type, slot.hand, slot.control, Job::None);
  auto pick = [this, slot, &v](int job) {
    // What the slot does, before and after (with grip held and none of its
    // own, what the button does alone), and whether a grip job goes with it
    // (a button set to choose).
    const Job plain = v.map->job(slot.type, slot.hand, slot.control);
    const int shown = shownJob(*v.map, slot);
    const Job was = shown == ControlsPage::kInherit ? plain : static_cast<Job>(shown);
    const Job after = job == ControlsPage::kInherit ? plain : static_cast<Job>(job);
    const bool gripGoes = !slot.grip && after == Job::Choose && v.map->hasGrip(slot.type, slot.hand, slot.control);
    JobNotice notice{slot, was, after, v.map->button(slot.type, slot.hand, slot.control)};
    if (gripGoes && was == Job::None)  // only its grip job is lost: that one's
      notice = {{slot.type, slot.hand, slot.control, true},
                v.map->gripJob(slot.type, slot.hand, slot.control),
                Job::None,
                notice.before};
    const bool shownNotice = job != shown && (gripGoes || (was != Job::None && was != after));
    return [this, slot, job, notice, shownNotice] {
      closeDialog();
      ControlsPage& page = *controls_;
      // A notice where a job was replaced or lost (not Nothing).
      if (shownNotice) page.notice = notice;
      else page.notice.reset();
      return setJob(slot, job);
    };
  };

  DialogLayout dialog(*this, DialogLayout::kWide);
  // The header: the button's glyph and name (drawControlsDialog()), the
  // sections in a well at its right.
  dialog.room(kHeadH, [this, &t](double x, double y, double w) {
    ControlsPage& page = *controls_;
    const JobSection sections[] = {JobSection::General, JobSection::Playback, JobSection::Videos,
                                   JobSection::Sound, JobSection::Picture, JobSection::Chat};
    constexpr double in = kit::kSpacePiece;
    double total = in;
    for (JobSection s : sections) total += textWidth(jobSectionTitle(s, t), kSectionSize, false) + 2 * 18 + in;
    const double right = x + w + DialogLayout::kPad - kit::kSpace;
    Button well;
    well.panel = kBrowser;
    well.popup = well.well = true;
    well.x = right - total, well.y = y, well.w = total, well.h = kHeadH;
    well.radius = kit::kCorner;
    buttons_.push_back(well);
    double px = well.x + in;
    for (JobSection s : sections) {
      const char* name = jobSectionTitle(s, t);
      Button b = textButton(name, Icon::None,
                            [this, s] {
                              controls_->section = s;
                              dirty_ = true;
                              return MenuCommand{};
                            },
                            s == page.section);
      b.panel = kBrowser;
      b.popup = b.piece = true;
      b.radius = kit::kPieceCorner;
      b.fontSize = kSectionSize;
      b.x = px, b.y = y + in, b.w = textWidth(name, kSectionSize, false) + 2 * 18, b.h = kHeadH - 2 * in;
      buttons_.push_back(b);
      px += b.w + in;
    }
    page.headX = x, page.headY = y, page.headW = well.x - kit::kSpace - x;
  });
  const char* hand = slot.hand ? t.controls.right : t.controls.left;
  dialog.line(slot.grip ? printed(cp.handWithGrip, hand) : hand);
  if (kept) dialog.line(cp.kept, DialogLayout::Ink::Strong);
  // The section's jobs, in two columns; each shows the buttons doing it now.
  c.parts.erase(std::remove_if(c.parts.begin(), c.parts.end(), [](const Part& p) { return p.kind == Part::Job; }),
                c.parts.end());
  std::vector<Job> jobs;
  for (int j = 1; j < kJobs; ++j)
    if (jobInfo(static_cast<Job>(j)).section == c.section) jobs.push_back(static_cast<Job>(j));
  dialog.room(kit::kSpaceTight + jobRows() * kJobPitch - kit::kSpacePiece,
              [this, jobs, kept, now, pick, &t, &cp, &v](double x, double y, double w) {
                ControlsPage& page = *controls_;
                const ControllerLayout& layout = controllerLayout(v.type);
                const double left = x - DialogLayout::kPad, inside = w + 2 * DialogLayout::kPad;
                const double columnW = (inside - 3 * kit::kSpace) / 2;
                const int rows = static_cast<int>((jobs.size() + 1) / 2);
                for (size_t i = 0; i < jobs.size(); ++i) {
                  const Job job = jobs[i];
                  const bool off = kept && job != Job::Menu;
                  Part part;
                  part.kind = Part::Job;
                  part.text = jobLabel(job, t, v.skipSeconds, v.bigSkipSeconds);
                  // The buttons doing it alone, then with grip held.
                  for (int grip = 0; grip < 2; ++grip)
                    for (const LayoutControl& lc : layout.controls) {
                      if (shownJob(*v.map, {v.type, lc.hand, lc.control, grip == 1}) != static_cast<int>(job))
                        continue;
                      const std::string glyph = glyphOf(lc);
                      std::string tag;
                      for (const LayoutControl& other : layout.controls)
                        if (other.hand != lc.hand && glyphOf(other) == glyph) tag = lc.hand ? cp.rightTag : cp.leftTag;
                      if (lc.control == Control::Bumper)
                        tag += std::string(tag.empty() ? "" : " ") + cp.bumperTag;
                      part.glyphs.push_back(glyph);
                      part.tags.push_back(tag);
                      part.withs.push_back(grip == 1 ? "button_grip" : "");
                      part.withNames.push_back(grip == 1 ? cp.gripName : "");
                      // Without glyphs: its name, with its hand's letter where both have it.
                      const std::string name = buttonName(lc, t);
                      std::string letter;
                      for (const LayoutControl& other : layout.controls)
                        if (other.hand != lc.hand && other.control == lc.control)
                          letter = std::string(lc.hand ? cp.rightTag : cp.leftTag) + " ";
                      part.names.push_back(letter + name);
                    }
                  Button b;
                  b.panel = kBrowser;
                  b.popup = true;
                  b.selected = static_cast<int>(job) == now;
                  b.x = left + kit::kSpace + static_cast<double>(i / rows) * (columnW + kit::kSpace);
                  b.y = y + kit::kSpaceTight + static_cast<double>(i % rows) * kJobPitch;
                  b.w = columnW, b.h = kJobH;
                  b.radius = kit::kCorner;
                  b.fontSize = kJobSize;
                  b.disabled = off;
                  const char* tip = jobTip(job, t);
                  b.tooltip = off ? cp.kept : tip ? tip : "";
                  b.part = PartKind::Control, b.look = static_cast<int>(page.parts.size());
                  b.action = pick(static_cast<int>(job));
                  part.x = b.x, part.y = b.y, part.w = b.w, part.h = b.h;
                  page.parts.push_back(part);
                  buttons_.push_back(b);
                }
              });
  // Bottom left: Nothing; with grip held, also back to its own job.
  Button nothing = dialog.besideButton(t.jobs.nothing, pick(static_cast<int>(Job::None)));
  nothing.latched = now == static_cast<int>(Job::None);
  nothing.disabled = kept;
  nothing.tooltip = kept ? cp.kept : slot.grip ? cp.gripNothingTip : cp.nothingTip;
  dialog.beside(nothing);
  if (slot.grip) {
    Button same = dialog.besideButton(cp.sameAsAlone, pick(ControlsPage::kInherit),
                                      nothing.x + nothing.w + kit::kSpaceTight);
    same.disabled = now == ControlsPage::kInherit;
    same.tooltip = cp.sameAsAloneTip;
    dialog.beside(same);
  }
  dialog.button(textButton(t.cancel, Icon::None, close));
}

void Menu::Impl::drawControlsDialog(cairo_t* cr) {
  if (controls_ && dialog_ == Dialog::EditGesture) drawGestureEditor(cr);
  if (!controls_ || dialog_ != Dialog::ChooseJob) return;
  const ControlsPage& c = *controls_;
  const LayoutControl* lc = layoutControl(c.open.type, c.open.hand, c.open.control);
  if (!lc) return;
  const Palette pal = palette();
  const double cy = c.headY + kHeadH / 2;
  double x = c.headX;
  // Its glyph and name; the hand line under it says whether with grip held.
  if (paintGlyph(cr, c.art.get(), glyphOf(*lc), x + kHeadGlyph / 2, cy, kHeadGlyph)) x += kHeadGlyph + 14;
  drawText(cr, buttonName(*lc, text()), x, c.headY, c.headX + c.headW - x, kHeadH, DialogLayout::kTitleSize, true,
           false, pal.text.r, pal.text.g, pal.text.b);
}
