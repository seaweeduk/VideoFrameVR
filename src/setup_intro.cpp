// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "setup_intro.h"

#include "menu_geometry.h"
#include "vr_space.h"

#include <algorithm>

namespace {

using Layer = Menu::IntroLayer;
constexpr double kStarlight = 0.9;  // before the streams arrive
constexpr double kLength = 5.0;
constexpr float ppm = menu_geometry::kPixelsPerMeter;

float fade(double t, double from, double to) {
  const float p = static_cast<float>(std::clamp((t - from) / (to - from), 0.0, 1.0));
  return p * p * (3 - 2 * p);
}

CurvedPanel placed(const CurvedPanel& panel, const Menu::IntroPiece& p) {
  CurvedPanel q = panel;
  const float width = p.w / ppm / (p.u1 - p.u0), height = p.h / ppm / (p.v1 - p.v0);
  q.left = panel.left + p.x / ppm - p.u0 * width;
  q.right = q.left + width;
  q.top = panel.top - p.y / ppm + p.v0 * height;
  q.bottom = q.top - height;
  q.u0 = p.u0, q.u1 = p.u1, q.v0 = p.v0, q.v1 = p.v1;
  return q;
}

Mat4 flightSpace(const CurvedPanel& panel) {
  return panel.model() * translation({0, 0, -menu_geometry::kAxisBehind});
}

// Keep the two paths and their clock in placement space. Moving the panel
// moves the entire flight, including the point at which each trail lands.
Constellation stream(const CurvedPanel& panel, const Menu::IntroPiece& icon, float side,
                     float elapsed, float opacity) {
  const float behind = menu_geometry::kAxisBehind;
  const Mat4 model = flightSpace(panel);
  Constellation light{
      {},
      {{0.18f * side, 0.34f * side, 1.7f},
       {2.42f * side - 0.16f, -1.78f * side + 0.28f, 0.35f},
       {0.12f * side + 0.08f, 1.46f * side - 0.16f, -2.18f + 0.32f * side},
       {-0.22f * side, 0.015f, -1.32f}},
      panel.left + (icon.x + icon.w / 2) / ppm, panel.top - (icon.y + icon.h / 2) / ppm,
      icon.w / ppm, panel.radius, elapsed, opacity, side, behind};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) light.model[r][c] = model.m[c * 4 + r];
  return light;
}

}  // namespace

bool SetupIntro::update(double now) {
  if (due()) {
    state_ = Playing{now + IntroAudio::lead + kStarlight};
    audio_ = IntroAudio::start();
  }
  const Playing* p = std::get_if<Playing>(&state_);
  if (!p || now - p->start < kLength) return false;
  state_ = Played{};
  return true;
}

void SetupIntro::listen(Vec3 head, Quat orientation, const MenuPanels& panels, const Menu& menu) {
  // Leave the tail where the icon landed, even if the setup panel is gone.
  if (playing() && menu.setupRunning()) soundSpace_ = flightSpace(panels.panel(menu, kSetup));
  if (!audio_->follow(poseInverse(head, orientation) * soundSpace_)) audio_.reset();
}

float SetupIntro::pageOpacity(double now) const {
  return playing() ? fade(now - std::get<Playing>(state_).start, 4.45, kLength) : 1.0f;
}

void SetupIntro::addUnder(std::vector<OverlayDraw>& overlays, Menu& menu, const CurvedPanel& panel,
                          float opacity, double now) const {
  if (!playing()) return;
  const double t = now - std::get<Playing>(state_).start;
  const auto icon = menu.setupIntroPiece(Layer::Brand);
  auto add = [&](const Menu::IntroPiece& piece, float alpha) {
    if (!piece.texture || alpha <= 0) return;
    PanelItem item;
    item.texture = piece.texture;
    item.curved = placed(panel, piece);
    item.opacity = opacity * alpha;
    overlays.push_back(item);
  };
  add(menu.setupIntroPiece(Layer::Backdrop), fade(t, 3.62, 4.34));
  add(icon, fade(t, 4.03, 4.44));
  add(menu.setupIntroPiece(Layer::Name), fade(t, 4.08, 4.59));
  if (t < 4.44 && icon.w > 0) {
    const float light = opacity * fade(t, -kStarlight, -0.25);
    for (float side : {-1.0f, 1.0f})
      overlays.emplace_back(stream(panel, icon, side, static_cast<float>(t), light));
  }
}

void SetupIntro::addCover(std::vector<OverlayDraw>& overlays, Menu& menu, Vec3 headPos,
                          Quat headRot, double now) const {
  if (std::holds_alternative<Played>(state_)) return;
  const Playing* p = std::get_if<Playing>(&state_);
  const float black = p ? 1 - fade(now - p->start, 2.95, 4.36) : 1;
  if (black <= 0) return;
  const auto cover = menu.setupIntroPiece(Layer::Black);
  if (!cover.texture) return;
  const Mat4 gaze = rotation(headRot);
  PanelItem item;
  item.texture = cover.texture;
  item.model = translation(headPos + transformDir(gaze, {0.0f, 0.0f, -0.5f})) * gaze *
               scaling(20, 20, 1);
  item.opacity = black;
  overlays.push_back(item);
}
