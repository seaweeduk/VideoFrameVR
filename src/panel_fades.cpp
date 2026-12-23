#include "panel_fades.h"

#include "menu.h"
#include "seek_preview.h"
#include "setup_intro.h"
#include "setup_placement.h"
#include "vr_input.h"
#include "vr_space.h"

#include <cairo.h>

#include <algorithm>
#include <utility>

namespace {

constexpr float kFreeBeamLength = 0.75f;  // meters
constexpr float kTargetBeamFraction = 0.85f;  // leave the last 15% clear before the dot
constexpr float kPickerStartDistance = 1.0f;  // until the first panel hit
constexpr float kDotRadiusPerMeter = 0.00698f;  // 0.8° across, however far from the eye
// The view's dip to black while the menu moves (updateDepthReturn): into
// black, staying black, and back.
constexpr double kDipIn = 0.15;
constexpr double kDipHold = 0.12;
constexpr double kDipOut = 0.30;
constexpr double kChangeSettle = 0.5;  // a few changes in a row move it once
// The most of a menu's wait for its depth that its fade-in makes up.
constexpr double kMostOpeningCredit = 0.016;

}  // namespace

PanelFades::PanelFades(Menu& menu, MenuPanels& panel, SeekPreview& seekPreview,
                       SetupPlacement& setupPlacement, SetupIntro& setupIntro)
    : menu(menu), panel(panel), seekPreview(seekPreview), setupPlacement(setupPlacement),
      setupIntro(setupIntro), laserLength_(kPickerStartDistance) {}

bool PanelFades::init(Uploader& uploader) {
  if (!black.init(uploader, 4, 4)) return false;
  cairo_set_source_rgb(black.cr(), 0, 0, 0);
  cairo_paint(black.cr());
  black.upload();
  return skip.init(uploader);
}

void PanelFades::pointerMoved() { laserLength_ = kPickerStartDistance; }

void PanelFades::creditOpeningWait(double seconds) {
  // A stalled frame must not skip the fade entirely.
  openingCredit_ = std::clamp(seconds, 0.0, kMostOpeningCredit);
}

void PanelFades::updateDepthReturn(const DepthReturnFrame& frame) {
  if (panel.nearest != seenNearest || panel.distance != seenDistance) {
    seenNearest = panel.nearest;
    seenDistance = panel.distance;
    changedAt = frame.now;
  }
  const bool letGo = std::exchange(wasAdjusting, frame.adjusting) && !frame.adjusting;
  const float black = dip.update(frame.now);
  if (!panel.open) {
    // Closed meanwhile: the view comes back at once.
    if (depthReturn == DepthReturn::Hiding) dip.to(0, kDipOut, frame.now);
    depthReturn = black > 0 ? DepthReturn::Showing : DepthReturn::Idle;
    return;
  }
  const bool keepDepth = frame.keepDepth;
  const bool canMove = frame.headValid && panel.fitScale(frame.headPosition, keepDepth) != 1.0f;
  const bool settled = !frame.adjusting && (letGo || frame.now - changedAt >= kChangeSettle);
  if (depthReturn == DepthReturn::Idle && frame.headValid && settled) {
    if (canMove) {
      dip.to(1, kDipIn, frame.now);
      depthReturn = DepthReturn::Hiding;
    } else {
      panel.fit(frame.headPosition, keepDepth);  // settings that don't move it
    }
  }
  if (depthReturn == DepthReturn::Hiding && (black >= 1 || !canMove)) {
    if (canMove) panel.fit(frame.headPosition, keepDepth);
    dip.to(0, kDipOut, canMove ? frame.now + kDipHold : frame.now);
    depthReturn = DepthReturn::Showing;
  } else if (depthReturn == DepthReturn::Showing && black <= 0) {
    depthReturn = DepthReturn::Idle;
  }
}

PanelFades::MenuChange PanelFades::followMenu() {
  if (panel.open == std::exchange(menuWasOpen, panel.open)) return MenuChange::None;
  if (!panel.open) return MenuChange::Closed;
  dotTight.set(0);
  return MenuChange::Opened;
}

unsigned PanelFades::pointSkip(const SkipPrompt::Frame& frame, const ControllerState& input,
                               Haptics& haptics) {
  if (!frame.offer || panel.open || menuWasOpen || heldStrip || returningDepth() ||
      menuFade.drawn() || panelFades[kMain].fade.drawn() || panelFades[kBrowser].fade.drawn() ||
      setupPlacement.fading() || menu.setupRunning() || menu.dialogOpen() || menu.pinPageShown() ||
      menu.dragging() || menu.recordingGesture()) {
    skip.hide();
    return 0;
  }
  return skip.update(frame, input, panel, haptics);
}

void PanelFades::update(bool seekStrip) {
  panelOn[kMain] = panel.open && menu.panelShown(kMain);
  panelOn[kBrowser] = panel.open && menu.panelShown(kBrowser);
  heldStrip = !panel.open && seekStrip;
  if (panel.open) skip.hide();
  if (heldStrip) cut();
}

void PanelFades::cut() {
  skip.hide();
  menuFade.hide();
  for (PanelFade& f : panelFades) {
    f.fade.hide();
    f.shown = false;
  }
}

bool PanelFades::stripFading() const {
  return !panelOn[kMain] && panelFades[kMain].fade.drawn();
}

void PanelFades::addPointer(std::vector<OverlayDraw>& overlays, const Frame& frame, float opacity) {
  const HandState& hand = *frame.hand;
  if (!frame.pointing && (panel.open || opacity <= 0 || !hand.poseValid || setupPlacement.fading()))
    return;

  LaserItem laser;
  laser.opacity = opacity;
  laser.from = frame.pointing ? frame.rayOrigin : hand.aimPosition;
  const Vec3 dir = frame.pointing ? frame.rayDir : hand.pointDir;
  // Scaled with an open menu (MenuDepth), so it stops as far short of it.
  laser.to = laser.from + dir * (kFreeBeamLength * (panel.open ? panel.scale : 1.0f));
  const MenuFeel& feel = menuFeel();
  dotTight.to(hand.select ? 1.0f : 0.0f, feel.dotEase, frame.now);
  const float tight = dotTight.update(frame.easedAt);
  if (frame.pointing && (frame.hitPanel || menu.pickingColor())) {
    laser.dot = frame.hitPanel ? frame.hitPoint : laser.from + dir * laserLength_;
    laser.to = laser.from + (laser.dot - laser.from) * kTargetBeamFraction;
    laser.dotRadius = kDotRadiusPerMeter * (1 + (static_cast<float>(feel.dotPressed) - 1) * tight);
  }
  overlays.push_back(laser);
}

void PanelFades::addTo(std::vector<OverlayDraw>& overlays, const Frame& frame) {
  const double now = frame.now, easedAt = frame.easedAt;
  // The menu's panels: the strip and the browser each fade in as they
  // start being shown and out as they stop (menu_feel.h), whatever the
  // cause (the menu opening or closing, the browser coming or going in
  // it); the laser with the menu. Input is never held back: a panel
  // takes none from the frame it stops being shown, and is drawn as it
  // was last until it has faded, with nothing pointed. Setup's panel
  // fades as it is placed.
  const double credit = std::exchange(openingCredit_, 0.0);
  const double openedAt = panel.open ? now - credit : now;
  const float menuOpacity = menuFade.update(panel.open, openedAt, easedAt);
  if (panel.open || menuOpacity > 0 || panelFades[kMain].fade.drawn() ||
      panelFades[kBrowser].fade.drawn()) {
    // The textures first: a click may have changed the page and with it
    // what the panels show; then the pointed control eases on them.
    const Texture* textures[3] = {};
    if (panel.open) {
      for (const PanelId id : {kBrowser, kMain, kSetup})
        if (menu.panelShown(id)) textures[id] = menu.texture(id);
      menu.easeHover(now, easedAt);
    }
    float opacity[2] = {};
    for (const PanelId id : {kBrowser, kMain}) {
      PanelFade& f = panelFades[id];
      // The browser coming starts fading in once the page it opens on
      // can be drawn (it is drawn a band of rows a frame); a page
      // changed while it is shown doesn't fade.
      if (id == kBrowser && panelOn[id] && !f.shown) f.waiting = true;
      if (f.waiting) f.waiting = panelOn[id] && !menu.browserReady();
      f.shown = panelOn[id];
      const bool showing = panelOn[id] && !f.waiting;
      opacity[id] = f.fade.update(showing, showing ? openedAt : now, easedAt);
      if (panelOn[id]) {  // as it is now, kept for fading out
        f.count = 0;
        PanelItem& item = f.drawn[0];
        item.texture = textures[id];
        item.curved = panel.panel(menu, id);
        item.hover.reset();
        // A value held: the strip fades away (the browser in its shader).
        item.opacity = id == kMain ? static_cast<float>(1 - menu.heldFade()) : 1.0f;
        if (item.opacity <= 0) continue;
        PanelHover hover;
        if (menu.hoverLook(id, hover)) item.hover = hover;
        f.count = 1;
        // A list's faded edges, over it.
        for (int edge = 0; id == kBrowser && edge < 2; ++edge) {
          PanelItem& fade = f.drawn[f.count];
          CurvedPanel part;
          if (!item.texture || !menu.listFade(edge, *item.curved, part, fade.texture)) continue;
          fade.curved = part;
          ++f.count;
        }
      }
      for (int i = 0; i < f.count && opacity[id] > 0; ++i) {
        overlays.push_back(f.drawn[i]);
        PanelItem& item = std::get<PanelItem>(overlays.back());
        item.opacity *= opacity[id];
        // Fading out, nothing is pointed on it (but a held value's fade).
        if (!panelOn[id] && item.hover && !(item.hover->fade > 0)) item.hover.reset();
      }
    }
    if (panel.open && menu.panelShown(kSetup)) {
      PanelItem item;
      item.texture = textures[kSetup];
      item.curved = panel.panel(menu, kSetup);
      item.opacity = setupPlacement.opacity();
      if (setupIntro.playing(now)) {  // its layers under the page, which fades in last
        setupIntro.addUnder(overlays, menu, *item.curved, item.opacity, now);
        item.opacity *= setupIntro.pageOpacity(now);
      }
      PanelHover hover;
      if (menu.hoverLook(kSetup, hover)) item.hover = hover;
      overlays.push_back(item);
    }
    if (opacity[kMain] > 0) seekPreview.addTo(overlays, opacity[kMain]);  // with the strip
    if (menuOpacity > 0) addPointer(overlays, frame, menuOpacity);
  } else if (heldStrip) {
    // A held seek with the menu closed: the strip alone, no pointer.
    PanelItem item;
    item.texture = menu.texture(kMain);
    item.curved = panel.panel(menu, kMain);
    overlays.push_back(item);
  } else if (const auto pointer = skip.addTo(overlays)) {
    LaserItem laser;
    laser.from = pointer->from;
    laser.dot = pointer->dot;
    laser.to = laser.from + (laser.dot - laser.from) * kTargetBeamFraction;
    laser.dotRadius = kDotRadiusPerMeter;
    overlays.push_back(laser);
  }
}

void PanelFades::addCover(std::vector<OverlayDraw>& overlays, Vec3 headPosition, Quat headRotation,
                          float seatDip) const {
  const float opacity = std::max(dip.value(), seatDip);
  if (!(opacity > 0) || !black.texture()) return;
  // Wide enough to fill any headset's view, half a metre away (as setup's).
  const Mat4 gaze = rotation(headRotation);
  PanelItem item;
  item.texture = black.texture();
  item.model = translation(headPosition + transformDir(gaze, {0.0f, 0.0f, -0.5f})) * gaze * scaling(20, 20, 1);
  item.opacity = opacity;
  overlays.push_back(item);
}
