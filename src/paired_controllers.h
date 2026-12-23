// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controls.h"

#include <cstdint>

struct Settings;
class XrInput;

// The paired controllers: each hand's type (controls.h), and the bindings
// Your controllers and the hints show, made again when the profiles or the
// controls change (version()).
class PairedControllers {
 public:
  explicit PairedControllers(const XrInput& input) : input_(input) {}
  // Each frame: on a change of profiles, the types and bindings again, and
  // the type seen saved for the next start (Settings::controllersSeen).
  void update(Settings& settings);
  // The commands that change the buttons or gestures; false for others.
  bool handle(const MenuCommand& c, Settings& settings);

  const ControllerType* types() const { return types_; }
  // The type Settings' Controls shows: the right hand's, else the left's;
  // with neither known, the Frame's on the Frame, else the last one seen.
  ControllerType shownType(const Settings& settings) const;
  const ControllerBindings& bindings() const { return bindings_; }
  uint64_t version() const { return version_; }

 private:
  void describe(const Settings& settings);

  const XrInput& input_;
  ControllerType types_[2] = {ControllerType::Count, ControllerType::Count};
  uint64_t profilesSeen_ = 0, version_ = 1;
  ControllerBindings bindings_;
};
