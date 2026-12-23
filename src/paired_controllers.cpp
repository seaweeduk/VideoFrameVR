// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "paired_controllers.h"

#include "platform.h"
#include "setting_commands.h"
#include "settings.h"
#include "xr_input.h"

#include <string>
#include <utility>

void PairedControllers::update(Settings& settings) {
  if (input_.profilesVersion() == profilesSeen_) return;
  profilesSeen_ = input_.profilesVersion();
  for (int h = 0; h < 2; ++h) types_[h] = controllerType(input_.interactionProfile(h));
  describe(settings);
  const ControllerType seen = types_[1] != ControllerType::Count ? types_[1] : types_[0];
  if (seen != ControllerType::Count && seen != settings.controllersSeen) {
    settings.controllersSeen = seen;
    saveSettings(settings);
  }
}

bool PairedControllers::handle(const MenuCommand& c, Settings& settings) {
  switch (c.type) {
    case MenuCommand::SetButtonJob:
    case MenuCommand::RestoreButton:
    case MenuCommand::ResetButtons:
    case MenuCommand::AddGesture:
    case MenuCommand::ChangeGesture:
    case MenuCommand::RemoveGesture:
    case MenuCommand::RestoreGestures:
      if (changeControls(c, settings)) describe(settings);
      return true;
    default: return false;
  }
}

ControllerType PairedControllers::shownType(const Settings& settings) const {
  for (int h : {1, 0})
    if (types_[h] != ControllerType::Count) return types_[h];
  if (kStandaloneHeadset) return ControllerType::Frame;
  return settings.controllersSeen != ControllerType::Count ? settings.controllersSeen : ControllerType::Touch;
}

void PairedControllers::describe(const Settings& settings) {
  std::string profiles[2];
  input_.pairedProfiles(profiles);
  ControllerBindings bindings = describeControls(profiles, settings.controls, settings.gestures);
  if (bindings == bindings_) return;
  bindings_ = std::move(bindings);
  ++version_;
  logControls(bindings_);
}
