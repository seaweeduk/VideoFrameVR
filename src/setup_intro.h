// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "frame_scene.h"
#include "intro_audio.h"
#include "menu.h"
#include "xmath.h"

#include <variant>
#include <vector>

struct MenuPanels;

// Welcome's intro starts once, on placement. Two streams of light trace
// the icon and settle onto the panel. The score outlasts the animation.
class SetupIntro {
 public:
  explicit SetupIntro(bool show) { if (!show) state_ = Played{}; }
  bool due() const { return std::holds_alternative<Due>(state_); }
  bool playing() const { return std::holds_alternative<Playing>(state_); }
  // After placement. True once, when Welcome becomes interactive.
  bool update(double now);
  bool sounding() const { return audio_ != nullptr; }
  void listen(Vec3 head, Quat rotation, const MenuPanels& panels, const Menu& menu);
  // The page (kSetup's texture), which fades in last.
  float pageOpacity(double now) const;
  // Under the page: the empty panel, the icon, name and particles, on
  // `panel` (the setup panel's), `opacity` the panel's own.
  void addUnder(std::vector<OverlayDraw>& overlays, Menu& menu, const CurvedPanel& panel,
                float opacity, double now) const;
  // Over the environment, behind the particles and page.
  void addCover(std::vector<OverlayDraw>& overlays, Menu& menu, Vec3 headPos, Quat headRot,
                double now) const;

 private:
  // Due until the panel is placed, all black meanwhile.
  struct Due {};
  struct Playing {
    double start = 0;  // flight starts at zero; the stars fade in during negative time
  };
  struct Played {};
  std::variant<Due, Playing, Played> state_;
  Mat4 soundSpace_;
  std::unique_ptr<IntroAudio> audio_;
};
