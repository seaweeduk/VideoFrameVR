#include "spatial_acoustics.h"

#include "flat_screen.h"
#include "room_asset.h"

#include <algorithm>
#include <cstring>

const AcousticSeat* acousticSeat(Environment environment, const RoomSeat* seat) {
#ifdef HAVE_STEAM_AUDIO
  static constexpr AcousticSeat seats[] = {
#include "acoustic_seats.inc"
  };
  for (const AcousticSeat& candidate : seats) {
    if (std::strcmp(candidate.environment, environmentName(environment)) == 0 &&
        (!candidate.id[0] || (seat && std::strcmp(candidate.id, seat->id) == 0)))
      return &candidate;
  }
#else
  (void)environment;
  (void)seat;
#endif
  return nullptr;
}

SpatialPose spatialPose(const Sound::Listener& listener, const AcousticSeat* seat, int width, int effect) {
  const ScreenPlacement& screen = listener.screen;
  const Mat4 toHead = rotation(conjugate(listener.orientation));
  const Mat4 basis = screen.rotation();
  const Vec3 ear = transformDir(transposedRotation(basis), listener.head - screen.anchorPosition);
  SpatialPose pose;
  pose.seat = seat;
  pose.roomEffect = seat ? effect * 0.01f : 0;
  // Leave the reference mix at 50%. Give the top of the control another
  // 3.5 dB of reflected sound without changing the direct speakers.
  const float extra = std::max(0.f, pose.roomEffect - 0.5f);
  pose.roomEffect += 2 * extra * extra;
  pose.roomToHead = toHead * basis;
  const float spread = width * 0.01f;
  if (seat && listener.seat) {
    for (int i = 0; i < kSpatialSpeakers; ++i) {
      Vec3 speaker = seat->speakers[i].position;
      if (i < 2 || i == static_cast<int>(SpatialChannel::InnerLeft) ||
          i == static_cast<int>(SpatialChannel::InnerRight)) speaker.x *= spread;
      pose.speakers[i] = normalize(transformDir(pose.roomToHead, speaker - ear));
    }
    return pose;
  }

  // On a movable screen keep the front pair on the arc. Don't wrap them
  // behind the viewer when the picture fills the entire field of view.
  const ScreenSurface surface = shownSurface(screen, listener.picture);
  const float halfWidth = surface.width() * 0.45f * spread;
  const float x = surface.radius() > 0 ? std::min(halfWidth, surface.radius() * 1.31f) : halfWidth;
  using Ch = SpatialChannel;
  const auto front = [&](Ch channel, float offset) {
    const Vec3 speaker = surface.point(offset, 0);
    pose.speakers[static_cast<int>(channel)] = normalize(transformDir(toHead, speaker - listener.head));
  };
  front(Ch::Left, -x);
  front(Ch::Right, x);
  front(Ch::Center, 0);
  front(Ch::InnerLeft, -x / 2);
  front(Ch::InnerRight, x / 2);
  // Elevation tilts the whole array, including a screen above the bed.
  const Vec3 back = normalize(Vec3{0, -screen.size.elevation, screen.size.distance});
  const Vec3 up = cross(back, {1, 0, 0});
  const float radius = std::max(2.0f, screen.size.distance);
  const auto place = [&](Ch channel, float lateral, float height, float depth) {
    const Vec3 ray = Vec3{lateral, 0, 0} + up * height + back * depth;
    const Vec3 point = normalize(ray) * radius;
    pose.speakers[static_cast<int>(channel)] = normalize(transformDir(pose.roomToHead, point - ear));
  };
  const auto pair = [&](Ch left, Ch right, float angle, float height) {
    const float radians = angle * 0.017453293f;
    place(left, -std::sin(radians), height, -std::cos(radians));
    place(right, std::sin(radians), height, -std::cos(radians));
  };
  pair(Ch::WideLeft, Ch::WideRight, 60, 0);
  pair(Ch::SideLeft, Ch::SideRight, 100, 0);
  pair(Ch::BackLeft, Ch::BackRight, 145, 0);
  place(Ch::BackCenter, 0, 0, 1);
  place(Ch::Top, 0, 1, 0);
  pair(Ch::TopFrontLeft, Ch::TopFrontRight, 35, 1);
  place(Ch::TopFrontCenter, 0, 1, -1);
  pair(Ch::TopSideLeft, Ch::TopSideRight, 90, 1);
  pair(Ch::TopBackLeft, Ch::TopBackRight, 145, 1);
  place(Ch::TopBackCenter, 0, 1, 1);
  Mat4 tilt;
  tilt.m[5] = up.y;
  tilt.m[6] = up.z;
  tilt.m[9] = back.y;
  tilt.m[10] = back.z;
  pose.roomToHead = pose.roomToHead * tilt;
  return pose;
}
