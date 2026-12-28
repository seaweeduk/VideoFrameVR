// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "environment.h"
#include "eye_state.h"
#include "flat_screen.h"
#include "menu_feel.h"

#include <optional>
#include <variant>

struct FrameScene;
struct HandState;
struct MenuCommand;
struct MenuView;
struct RoomAsset;
struct RoomSeat;
struct Settings;

// Places the surroundings at the last anchor. Changing seat moves the
// room and its mounted screen, never the tracked head, menu or controllers.
class RoomSeats {
 public:
  RoomSeats(Settings& settings, const ScreenPlacement& ordinary) : settings_(settings), ordinary_(ordinary) {}

  // On both picture choices: a menu command can replace the room before drawing.
  // Passthrough hides the chairs, but the picture stays on the same wall.
  void show(Environment environment, bool visible);
  // At startup, as setup ends and on Recenter, even outside a room.
  void anchor(Vec3 head, float yaw, bool recentered, unsigned floorMoves);
  bool active() const { return seat_ != nullptr; }
  bool hasSeatChoice() const { return recommendedSeat() != nullptr; }
  Environment environment() const { return environment_; }
  const RoomSeat* seat() const { return seat_; }
  const ScreenPlacement& screen() const { return active() ? mounted_ : ordinary_; }
  FloorPose floor(const FloorPose& runtime, unsigned floorMoves) const;

  struct Frame {
    double now;
    const HandState* pointer;  // null unless the menu's pointer is free
    const ShownPart* picture;  // null with the menu alone
  };
  void update(const Frame& frame);
  void fill(MenuView& view) const;
  bool handle(const MenuCommand& command, double now);
  void cancel();  // lock, tracking loss or leaving the room
  bool moving() const { return !std::holds_alternative<Seated>(state_); }
  float black() const { return dip_.value(); }
  void addMarkers(FrameScene& scene, Vec3 viewer) const;

 private:
  struct Seated { const RoomSeat* hovered = nullptr; };
  struct Hiding { const RoomSeat* destination; };
  struct Showing {};
  void place();
  const RoomSeat* recommendedSeat() const;
  void moveTo(const RoomSeat& destination, double now);
  Quad marker(Vec3 viewer, const RoomSeat& destination) const;

  Settings& settings_;
  const ScreenPlacement& ordinary_;
  ScreenPlacement mounted_;
  Environment environment_ = Environment::None;
  bool visible_ = false;
  const RoomAsset* room_ = nullptr;
  const RoomSeat* seat_ = nullptr;
  Vec3 head_;  // at the last anchor
  FloorPose pose_;
  std::optional<unsigned> recenteredAt_;
  std::variant<Seated, Hiding, Showing> state_{Seated{}};
  Ease dip_;
};
