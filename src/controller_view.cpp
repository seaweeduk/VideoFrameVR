// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "controller_view.h"

#include "controller_pass.h"
#include "frame_scene.h"
#include "menu.h"
#include "view_light.h"
#include "vr_space.h"
#include "xr_controller_models.h"

namespace {

// How bright the menu's light is, times its panels' own colour.
constexpr float kMenuBrightness = 3.0f;

// Approximate the curved panel with a tangent rectangle at its visible centre.
void placeLight(ControllerLight& light, const CurvedPanel& p) {
  const float width = p.right - p.left, height = p.top - p.bottom;
  const float angle = (p.left + width * (p.u0 + p.u1) * 0.5f) / p.radius;
  const float y = p.top - height * (p.v0 + p.v1) * 0.5f;
  light.centre = p.axis + transformDir(p.orientation, Vec3{p.radius * std::sin(angle), y, -p.radius * std::cos(angle)} * p.scale);
  light.right = transformDir(p.orientation, {std::cos(angle), 0, std::sin(angle)});
  light.up = transformDir(p.orientation, {0, 1, 0});
  light.halfWidth = width * (p.u1 - p.u0) * 0.5f * p.scale;
  light.halfHeight = height * (p.v1 - p.v0) * 0.5f * p.scale;
}

}  // namespace

void ControllerView::update(FrameScene& scene, const Frame& frame) {
  bool drawn = false;
  for (int hand = 0; hand < 2; ++hand) {
    ControllerItem& item = scene.controllers[hand];
    const XrControllerModels::Held& held = models_.held(hand);
    // Fading out, it stays with the hand while it is tracked, else where
    // it was last.
    if (held.model) {
      item.model = held.model;
      item.pose = held.pose;
      placeNodes(*held.model, held.moved, item.nodes, item.visible);
    }
    item.opacity = fades_[hand].update(frame.show && held.model, frame.now, frame.easedAt);
    drawn = drawn || item.opacity > 0;
  }
  models_.want(frame.show || drawn);
  if (!drawn) {
    nextSample_.reset();
    return;
  }
  // The first sample is taken as it is: the controllers fade in with it.
  if (frame.show && (!nextSample_ || frame.now >= *nextSample_)) {
    sampledLight_ = menu_.panelLight();
    if (!nextSample_) panelLight_ = sampledLight_;
    nextSample_ = frame.now + kLightSampleEvery;
  }
  panelLight_ = easedToward(panelLight_, sampledLight_, frame.now - easedAt_);
  easedAt_ = frame.now;
  ControllerLight& light = scene.controllerLight;
  const PanelId id = menu_.panelShown(kSetup) ? kSetup :
                           menu_.panelShown(kBrowser) ? kBrowser : kMain;
  placeLight(light, frame.panel->panel(menu_, id));
  light.colour = controllerLightTint(panelLight_) * kMenuBrightness;
}
