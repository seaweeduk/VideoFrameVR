// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "spatial_acoustics.h"

#include "flat_screen.h"
#include "room_asset.h"

#include <algorithm>
#include <cmath>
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
  if (seat && seat->decay) {
    // Indoors the slider controls reflected energy. Convert to pressure.
    pose.roomEffect = std::sqrt(pose.roomEffect);
  } else {
    // Keep the extra range for the single outdoor ground return.
    const float extra = std::max(0.f, pose.roomEffect - 0.5f);
    pose.roomEffect += 2 * extra * extra;
  }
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
  const auto speaker = [&](Ch channel, Vec3 ray) {
    const int index = static_cast<int>(channel);
    const float distance = length(ray);
    pose.distances[index] = distance;
    if (distance > 0) pose.speakers[index] = ray * (1 / distance);
  };
  const auto front = [&](Ch channel, float offset) {
    speaker(channel, transformDir(toHead, surface.point(offset, 0) - listener.head));
  };
  front(Ch::Left, -x);
  front(Ch::Right, x);
  front(Ch::Center, 0);
  front(Ch::InnerLeft, -x / 2);
  front(Ch::InnerRight, x / 2);
  // Follow the screen's orientation, including a deliberate tilt for
  // reclined viewing. Sliding the picture up in its plane moves only
  // the screen speakers, leaving the surround ring at the anchor.
  const float radius = std::max(2.0f, screen.size.distance);
  const auto place = [&](Ch channel, float lateral, float height, float depth) {
    const Vec3 point = normalize(Vec3{lateral, height, depth}) * radius;
    speaker(channel, transformDir(pose.roomToHead, point - ear));
  };
  const auto pair = [&](Ch left, Ch right, float angle, float height) {
    const float radians = angle * 0.017453293f;
    place(left, -std::sin(radians), height, -std::cos(radians));
    place(right, std::sin(radians), height, -std::cos(radians));
  };
  pair(Ch::WideLeft, Ch::WideRight, 60, 0);
  pair(Ch::SideLeft, Ch::SideRight, 100, 0);
  pair(Ch::SurroundLeft, Ch::SurroundRight, 110, 0);
  pair(Ch::BackLeft, Ch::BackRight, 145, 0);
  place(Ch::BackCenter, 0, 0, 1);
  place(Ch::Top, 0, 1, 0);
  pair(Ch::TopFrontLeft, Ch::TopFrontRight, 35, 1);
  place(Ch::TopFrontCenter, 0, 1, -1);
  pair(Ch::TopSideLeft, Ch::TopSideRight, 90, 1);
  pair(Ch::TopBackLeft, Ch::TopBackRight, 145, 1);
  place(Ch::TopBackCenter, 0, 1, 1);
  pose.up = transformDir(toHead, {0, 1, 0});
  pose.height = listener.head.y - listener.floorY;
  // Specular pressure estimates: rippled water, hard tile (roughly
  // 3% absorption), or a diffuse finish like carpet on underlay.
  switch (listener.environment) {
    case Environment::NightSky: pose.groundLow = .99f; pose.groundHigh = .70f; break;
    case Environment::SteamVr: pose.groundLow = .985f; pose.groundHigh = .985f; break;
    case Environment::Afterglow:
      pose.height = listener.head.y - surface.reflectionFloor(listener.floorY);
      pose.groundLow = .66f;
      pose.groundHigh = .52f;
      break;
    default: break;
  }
  return pose;
}
