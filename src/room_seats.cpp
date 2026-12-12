#include "room_seats.h"

#include "controller_state.h"
#include "flat_screen.h"
#include "room_asset.h"
#include "settings.h"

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

// Looking along a row, the nearer chair's edge can cover the farther
// one's centre. Prefer the centre closest in angle, nearer on a tie.
const RoomSeat* pointedSeat(const RoomAsset& room, const RoomSeat& current,
                            const RoomSeat* hovered, Vec3 origin, Vec3 dir) {
  const RoomSeat* best = nullptr;
  float error = std::numeric_limits<float>::infinity(), distance = 0;
  for (const RoomSeat& seat : room.seats) {
    const Vec3 to = seat.target - origin;
    if (&seat == &current || dot(to, dir) <= 0 || !aimedAt(to, dir, seat.halfExtent)) continue;
    // A backrest can hide its own cushion. Keep that seat reachable, but
    // don't offer one whose ring would land on a different chair. Allow
    // the full cushion depth for the sloping back, half its width sideways.
    const Vec3 marker = current.markers[&seat - room.seats.data()];
    const Vec3 offset = marker - seat.target;
    if (std::abs(offset.x) > seat.halfExtent.x || std::abs(offset.z) > 2 * seat.halfExtent.z) continue;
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
  if (room_ && !room_->seats.empty()) {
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

void RoomSeats::anchor(Vec3 head, float yaw) {
  head_ = head;
  pose_.setHeading(yaw);
  place();
}

void RoomSeats::place() {
  if (!seat_) return;
  // Map the recentered head to the seat's eyes. The wall and its screen
  // share the inverse transform, independent of the movable screen.
  mounted_.anchorRotation = rotation(conjugate(pose_.localToRoom));
  pose_.origin = head_ - transformDir(mounted_.anchorRotation, seat_->eye);
  mounted_.anchorPosition = pose_.origin;
  const RoomScreen& s = room_->screen;
  mounted_.size = {s.distance, s.height, s.elevation, s.curve};
  mounted_.mountWidth = s.width;
}

void RoomSeats::cancel() {
  state_ = Seated{};
  dip_.set(0);
}

std::optional<Quad> RoomSeats::marker(Vec3 viewer) const {
  const auto* seated = std::get_if<Seated>(&state_);
  const auto* hiding = std::get_if<Hiding>(&state_);
  const RoomSeat* seat = seated ? seated->hovered : hiding ? hiding->destination : nullptr;
  if (!seat) return {};

  // One plane for both eyes. Face the viewer even across level rows,
  // where a circle lying flat on the cushion would vanish edge-on.
  const Vec3 marker = seat_->markers[seat - room_->seats.data()];
  const Vec3 centre = pose_.origin + transformDir(mounted_.anchorRotation, marker);
  const Vec3 normal = normalize(viewer - centre);
  const Vec3 up = std::abs(normal.y) < 0.9f ? Vec3{0, 1, 0} : Vec3{1, 0, 0};
  // About four degrees across, capped to fit the cushion at a distance.
  const float radius = std::min(length(viewer - centre) * 0.044f, 0.13f);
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
  if (hand.selectPressed) {
    state_ = Hiding{target};
    dip_.to(1, kToBlack, frame.now);
  } else {
    seated.hovered = target;
  }
}
