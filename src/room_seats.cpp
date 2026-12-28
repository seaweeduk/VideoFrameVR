// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "room_seats.h"

#include "controller_state.h"
#include "flat_screen.h"
#include "frame_scene.h"
#include "menu_command.h"
#include "menu_view.h"
#include "room_asset.h"
#include "settings.h"
#include "value_ranges.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

constexpr double kToBlack = 0.10, kHold = 0.04, kFromBlack = 0.16;

// Scale the chair's selection ellipsoid to a unit sphere. The nearest
// point on the ray must be inside it, with the centre ahead of the hand.
bool aimedAt(Vec3 to, Vec3 dir, Vec3 half) {
  const Vec3 centre{to.x / half.x, to.y / half.y, to.z / half.z};
  const Vec3 ray{dir.x / half.x, dir.y / half.y, dir.z / half.z};
  const float along = dot(centre, ray);
  if (along <= 0) return false;
  const Vec3 miss = centre - ray * (along / dot(ray, ray));
  return dot(miss, miss) <= 1;
}

// A backrest can hide its own cushion. Allow the full cushion depth for
// the sloping back, but never mark a nearer chair as the destination.
bool markerOnSeat(const RoomSeat& seat, Vec3 marker) {
  const Vec3 offset = marker - seat.target;
  return std::abs(offset.x) <= seat.halfExtent.x && std::abs(offset.z) <= 2 * seat.halfExtent.z;
}

// Looking along a row, the nearer chair's edge can cover the farther
// one's centre. Prefer the centre closest in angle, nearer on a tie.
const RoomSeat* pointedSeat(const RoomAsset& room, const RoomSeat& current,
                            const RoomSeat* hovered, Vec3 origin, Vec3 dir) {
  const RoomSeat* best = nullptr;
  float error = std::numeric_limits<float>::infinity(), distance = 0;
  for (const RoomSeat& seat : room.seats) {
    const Vec3 to = seat.target - origin;
    if (&seat == &current || dot(to, dir) <= 0 || !aimedAt(to, dir, seat.halfExtent)) continue;
    const Vec3 marker = current.markers[&seat - room.seats.data()];
    if (!markerOnSeat(seat, marker)) continue;
    const float range = length(to);
    // Sine of the angle. Give a held aim one degree of slack at a
    // boundary so a small movement pulling the trigger keeps the ring.
    float miss = length(cross(dir, to)) / range;
    // A hand is below and to one side of the eyes. Aiming at the visible
    // ring on a backrest can point well away from the cushion behind it.
    const Vec3 ring = marker - origin;
    if (dot(ring, dir) > 0) miss = std::min(miss, length(cross(dir, ring)) / length(ring));
    if (&seat == hovered) miss -= 0.01745f;
    if (miss < error - 1e-5f || (std::abs(miss - error) <= 1e-5f && range < distance)) {
      best = &seat;
      error = miss;
      distance = range;
    }
  }
  return best;
}

// The picture draws over the room.
bool onPicture(const HandState& hand, const ScreenPlacement& screen, const ShownPart& shown) {
  const ScreenSurface surface = shownSurface(screen, shown);
  float x, y;
  return surface.hit(hand.aimPosition, hand.pointDir, x, y) &&
         std::abs(x) <= surface.width() / 2 && std::abs(y) <= surface.height() / 2;
}

}  // namespace

void RoomSeats::show(Environment environment, bool visible) {
  if (visible_ && !visible) cancel();
  visible_ = visible;
  if (environment == environment_) return;
  cancel();
  environment_ = environment;
  room_ = roomAsset(environment);
  seat_ = nullptr;
  if (room_ && room_->screen.width > 0) {
    const auto& saved = settings_.roomSeat[static_cast<int>(environment)];
    seat_ = &room_->seats.front();
    for (const RoomSeat& seat : room_->seats)
      if (saved == seat.id) {
        seat_ = &seat;
        break;
      }
  }
  place();
}

void RoomSeats::anchor(Vec3 head, float yaw, bool recentered, unsigned floorMoves) {
  head_ = head;
  pose_.setHeading(yaw);
  if (recentered) recenteredAt_ = floorMoves;
  place();
}

FloorPose RoomSeats::floor(const FloorPose& runtime, unsigned floorMoves) const {
  // SteamVR's own look follows its play area until Recenter, and again
  // after the runtime moves the play area.
  if (environment_ == Environment::SteamVr && recenteredAt_ != floorMoves) return runtime;
  if (room_) return pose_;
  return {{head_.x, runtime.origin.y, head_.z}, pose_.localToRoom};
}

void RoomSeats::place() {
  if (!room_) return;
  // Without a mount the first eye point places the room under the viewer.
  mounted_.anchorRotation = rotation(conjugate(pose_.localToRoom));
  Vec3 eye = seat_ ? seat_->eye : room_->seats.front().eye;
  if (seat_) eye.y += settings_.seatedEyeHeight * 0.01f;
  pose_.origin = head_ - transformDir(mounted_.anchorRotation, eye);
  if (!seat_) return;
  mounted_.anchorPosition = pose_.origin;
  const RoomScreen& s = room_->screen;
  mounted_.size = {s.distance, s.height, s.elevation, s.curve};
  mounted_.mountWidth = s.width;
}

void RoomSeats::cancel() {
  state_ = Seated{};
  dip_.set(0);
}

const RoomSeat* RoomSeats::recommendedSeat() const {
  return visible_ && seat_ && room_->seats.size() > 1 ? &room_->seats.front() : nullptr;
}

void RoomSeats::fill(MenuView& view) const {
  view.fixedScreen = active();
  view.seatedEyeHeight = settings_.seatedEyeHeight;
  view.inRecommendedSeat.reset();
  if (const auto* seat = recommendedSeat()) view.inRecommendedSeat = seat_ == seat;
}

bool RoomSeats::handle(const MenuCommand& command, double now) {
  if (command.type == MenuCommand::SetSeatedEyeHeight) {
    constexpr auto range = value_range::kSeatedEyeHeight;
    const int height = std::clamp(static_cast<int>(command.value), range.least, range.most);
    if (height != settings_.seatedEyeHeight) {
      settings_.seatedEyeHeight = height;
      place();
      saveSettings(settings_);
    }
    return true;
  }
  if (command.type != MenuCommand::UseRecommendedSeat) return false;
  const RoomSeat* seat = recommendedSeat();
  if (seat && seat != seat_ && !moving()) moveTo(*seat, now);
  return true;
}

void RoomSeats::moveTo(const RoomSeat& destination, double now) {
  state_ = Hiding{&destination};
  dip_.to(1, kToBlack, now);
}

void RoomSeats::addMarkers(FrameScene& scene, Vec3 viewer) const {
  const auto* seated = std::get_if<Seated>(&state_);
  if (!seated || !seated->hovered) return;
  const RoomSeat* target = seated->hovered;
  const RoomSeat* best = recommendedSeat();
  using Style = SeatMarker::Style;
  const Quad ring = marker(viewer, *target);
  if (best && best != seat_ && markerOnSeat(*best, seat_->markers.front()))
    scene.overlays.push_back(SeatMarker{target == best ? ring : marker(viewer, *best), Style::Star});
  scene.overlays.push_back(SeatMarker{ring, target == best ? Style::GoldRing : Style::Ring});
}

Quad RoomSeats::marker(Vec3 viewer, const RoomSeat& destination) const {
  // One plane for both eyes. Face the viewer even across level rows,
  // where a circle lying flat on the cushion would vanish edge-on.
  const Vec3 marker = seat_->markers[&destination - room_->seats.data()];
  Vec3 centre = pose_.origin + transformDir(mounted_.anchorRotation, marker);
  const Vec3 normal = normalize(viewer - centre);
  const Vec3 up = std::abs(normal.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
  // About four degrees across, capped to fit the cushion at a distance.
  const float radius = std::min(length(viewer - centre) * 0.044f, 0.13f);
  // The baked point can lie on the backrest. Lift the star and its ring
  // just clear of that surface, still behind any intervening chairs.
  if (&destination == recommendedSeat()) centre = centre + normal * radius;
  const Vec3 a = normalize(cross(up, normal)) * radius, b = cross(normal, a);
  return Quad{centre - a - b, centre + a - b, centre - a + b, centre + a + b};
}

void RoomSeats::update(const Frame& frame) {
  if (!seat_ || !visible_) return;
  if (moving()) {
    const float black = dip_.update(frame.now);
    if (const auto* move = std::get_if<Hiding>(&state_)) {
      if (black < 1) return;
      seat_ = move->destination;
      place();
      settings_.roomSeat[static_cast<int>(environment_)] = seat_->id;
      saveSettings(settings_);
      // Even a late frame shows the new view fully covered once.
      dip_.to(0, kFromBlack, frame.now + kHold);
      state_ = Showing{};
    } else if (black <= 0) {
      state_ = Seated{};
    }
    return;
  }

  auto& seated = std::get<Seated>(state_);
  const RoomSeat* previous = seated.hovered;
  seated.hovered = nullptr;
  if (!frame.pointer) return;
  const HandState& hand = *frame.pointer;
  if (!hand.poseValid || hand.grip || (hand.select && !hand.selectPressed)) return;
  const Vec3 origin = pose_.pointInRoom(hand.aimPosition), dir = pose_.directionInRoom(hand.pointDir);
  const RoomSeat* target = pointedSeat(*room_, *seat_, previous, origin, dir);
  if (!target || (frame.picture && onPicture(hand, mounted_, *frame.picture))) return;
  if (hand.selectPressed) moveTo(*target, frame.now);
  else seated.hovered = target;
}
