// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "cairo_canvas.h"
#include "controller_state.h"
#include "frame_scene.h"
#include "menu_feel.h"
#include "skip_prompt.h"
#include "xmath.h"

#include <array>
#include <memory>
#include <vector>

class Menu;
struct MenuPanels;
class Uploader;
class SeekPreview;
class SetupIntro;
class SetupPlacement;

// The menu's panels as drawn: the strip and the browser each fading in and
// out, setup's panel, the seek preview with the strip and the pointer's
// laser; or, with the menu closed, a held seek's strip or a passive Skip prompt.
class PanelFades {
 public:
  // What else is going on this frame.
  struct Frame {
    double now = 0, easedAt = 0;
    const HandState* hand = nullptr;  // the pointer's
    bool pointing = false;            // at the panels (the menu open), along the ray
    Vec3 rayOrigin, rayDir;
    bool hitPanel = false;  // ... which hits one here
    Vec3 hitPoint;
    SkipPrompt::Frame skip;
  };

  struct DepthReturnFrame {
    double now;
    Vec3 headPosition;
    bool headValid;
    // The depth the menu was placed at still counts: a video or photo is open
    // (PlaybackStatus::open) and the menu opens in front of 3D video.
    bool keepDepth;
    bool adjusting;  // a slider, − or + or the stick is held on a value
  };

  PanelFades(Menu& menu, MenuPanels& panel, SeekPreview& seekPreview, SetupPlacement& setupPlacement,
             SetupIntro& setupIntro);
  // The black the view dips to (addCover()).
  bool init(Uploader& uploader);

  // The menu opened `seconds` after it was asked for (MenuDepth): its
  // fade-in makes up a little of the wait.
  void creditOpeningWait(double seconds);
  // Each frame, before the pointer meets the panels: once what an open menu
  // was placed in front of closes, or its distance or nearest changes, the
  // whole view dips to black, the menu moves there (MenuPanels::fit) and
  // the view comes back: as the slider, − or + or the stick is let go, or a
  // moment after the last change from anything else. Not clicked meanwhile
  // (returningDepth).
  void updateDepthReturn(const DepthReturnFrame& frame);
  bool returningDepth() const { return depthReturn != DepthReturn::Idle; }

  // The colour picker projects its reticle at the last hit distance for this hand.
  void pointerMoved();
  void hit(float distance) { laserLength_ = distance; }
  float laserLength() const { return laserLength_; }
  // Each frame, before the menu's dialogs: whether the menu opened or
  // closed since the last frame. Opened, the dot starts loose.
  enum class MenuChange { None, Opened, Closed };
  MenuChange followMenu();

  // Each frame before drawing: the panels shown now; `seekStrip`: a held
  // seek's strip shows (StickSeek::stripShown()).
  void update(bool seekStrip);
  // The strip has stopped being shown and fades out (the seek preview with it).
  bool stripFading() const;
  // The panels gone at once, not fading out as they were last drawn (the
  // app just locked, app_lock.h); the browser fades in again once its page
  // is drawn.
  void cut();
  // Setup ended with this page: it stays where it is until the menu has faded in over it.
  void endSetup(std::unique_ptr<CairoCanvas> page) { setupPage_ = std::move(page); }
  bool replacingSetup() const { return setupPage_ != nullptr; }
  // Drawn over the video, after the readout and before the focus markers.
  void addTo(std::vector<OverlayDraw>& overlays, const Frame& frame);
  // The view's black while the menu moves or the viewer changes seat.
  void addCover(std::vector<OverlayDraw>& overlays, Vec3 headPosition, Quat headRotation, float seatDip) const;

 private:
  void addPointer(std::vector<OverlayDraw>& overlays, const Frame& frame, float opacity);
  // The strip or the browser fading in as it starts being shown and out as it
  // stops (menu_feel.h): drawn as it was last shown until it has faded.
  struct PanelFade {
    ShownFade fade;
    std::array<PanelItem, 3> drawn;  // the panel, then its list's faded edges
    int count = 0;
    bool shown = false;    // last frame
    bool waiting = false;  // shown, not yet fading in: its page isn't drawn yet
  };

  Menu& menu;
  MenuPanels& panel;
  SeekPreview& seekPreview;
  SetupPlacement& setupPlacement;
  SetupIntro& setupIntro;

  float laserLength_;
  double openingCredit_ = 0;
  ShownFade menuFade;  // the laser's, as the menu opens and closes
  PanelFade panelFades[2];  // the strip's and the browser's (kMain, kBrowser)
  std::unique_ptr<CairoCanvas> setupPage_;  // see endSetup()
  Ease dotTight;  // how far the pointer's dot has tightened
  enum class DepthReturn { Idle, Hiding, Showing };
  DepthReturn depthReturn = DepthReturn::Idle;
  // The menu's distance settings as last seen, when they last changed, and
  // whether a value was held last frame (updateDepthReturn).
  float seenNearest = 0, seenDistance = 0;
  double changedAt = 0;
  bool wasAdjusting = false;
  Ease dip;  // how black the whole view is while the menu moves
  CairoCanvas black;
  SkipPrompt skip;
  // This frame: the strip and the browser shown; a held seek's strip with the
  // menu closed, in place of the menu's (which goes at once).
  bool panelOn[2] = {false, false};
  bool heldStrip = false;
  bool menuWasOpen = false;  // last frame (followMenu())
};
