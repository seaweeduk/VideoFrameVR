// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "eye_evidence.h"

#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <string>

extern char** environ;

namespace {

// SteamVR's own checks (its eye tracking 2.19.5): the eyes steady over the
// 150 ms before a click and the 200 ms before a look, a press no longer
// than 300 ms, a look 0.4 to 3 m away; its dashboard's looks come at least
// half a second apart.
constexpr double kClickRest = 0.15;  // s the pointer and the eyes are at rest before a press
constexpr double kLookRest = 0.25;   // ... before a look: those 200 ms, and a few frames more
constexpr float kRestDegrees = 2;    // ... the pointer within this of where it ends
constexpr double kLongest = 0.3;     // s a press lasts
constexpr float kLookNearest = 0.4f, kLookFarthest = 3;  // m
constexpr double kLookSpacing = 0.5;  // s between looks sent
// SteamVR's gaze within this of the dot is the eyes on it. Of 1,461 clean
// clicks whose real gaze is known (a calibration at launch, November's dev
// builds), the eyes were more than 8° from the dot at 31 %; of those with
// SteamVR's gaze within 5° through the 150 ms before, at 0.7 %, and with
// 6°, at 1.6 %. 39 % of clean clicks pass. Where it stayed within 5° for a
// look's 250 ms, the real gaze was more than 8° away at 0.4 %.
constexpr float kLook = 5;
// The tracker's fit has this many looks before it gets clicks: from its
// tenth, SteamVR's eye tracking checks each new look against the others.
// In its log, 3 of the 25 clicks to a tracker with fewer were followed by a
// runaway fit, though the eyes were on them.
constexpr int kLooksBeforeClicks = 10;

unsigned long long rawNanoseconds() {
  timespec t{};
  clock_gettime(CLOCK_MONOTONIC_RAW, &t);
  return static_cast<unsigned long long>(t.tv_sec) * 1000000000ull + static_cast<unsigned long long>(t.tv_nsec);
}

float degreesBetween(Vec3 a, Vec3 b) {
  const float d = dot(normalize(a), normalize(b));
  return std::acos(std::fmax(-1.0f, std::fmin(1.0f, d))) * 57.29578f;
}

// The place (in head axes) the last one was sent for; `last` zero before the first.
bool sameAsLast(Vec3 place, Vec3 last) {
  return dot(last, last) > 0 && degreesBetween(place, last) <= kRestDegrees;
}

}  // namespace

// The sender holds the run log's pipes open: ended now, not at its pace.
EyeEvidence::~EyeEvidence() {
  stop();
  if (child_ > 0) {
    kill(child_, SIGTERM);
    waitpid(child_, nullptr, 0);
  }
}

void EyeEvidence::update(const Input& in) {
  follow(in.enabled, in.now);
  if (in.pointing) {
    Sample s;
    s.at = in.now;
    s.dot = in.dot;
    s.looked = in.gazeTracked && degreesBetween(in.gazeDirection, in.dot - in.gazeOrigin) <= kLook;
    s.hovering = in.onButton && !in.held && !in.dragged;
    samples_[next_++ % samples_.size()] = s;
    held_ = std::min(held_ + 1, samples_.size());
  } else {
    held_ = 0;
  }
  if (sender_ != Sender::Running || !in.pointing) {
    press_ = Press::None;
    return;
  }
  watchPress(in);
  if (press_ == Press::None) sendLook(in);
}

// A press on a button with the pointer and the eyes at rest on it, let go
// soon enough where it went down. Not where the last one sent was: SteamVR
// keeps seven clicks, and one button pressed again and again would be all
// of them.
void EyeEvidence::watchPress(const Input& in) {
  switch (press_) {
    case Press::None:
      if (in.pressed && in.trackerLooks >= kLooksBeforeClicks && !sameAsLast(in.dot, clickDot_) &&
          rested(in.now, kClickRest, in.dot, false)) {
        press_ = Press::Down;
        downAt_ = in.now;
        downStamp_ = rawNanoseconds();
        downDot_ = in.dot;
      }
      break;
    case Press::Down:
      if (in.dragged || in.now - downAt_ > kLongest ||
          degreesBetween(in.dot, downDot_) > kRestDegrees) {
        press_ = Press::None;
      } else if (!in.held) {
        press_ = Press::None;
        clickDot_ = downDot_;
        char line[192];
        std::snprintf(line, sizeof line, "301 %llu %.4f %.4f %.4f\n302 %llu %.4f %.4f %.4f\n",
                      downStamp_, downDot_.x, downDot_.y, downDot_.z, rawNanoseconds(), in.dot.x,
                      in.dot.y, in.dot.z);
        send(line);
      }
      break;
  }
}

// The pointer and the eyes at rest on a button, where everything near
// enough to be what the eyes are on is the menu: once for each place the
// pointer rests at.
void EyeEvidence::sendLook(const Input& in) {
  const float distance = length(in.dot);
  if (in.inside < kLook || distance < kLookNearest || distance > kLookFarthest ||
      in.now - lookAt_ < kLookSpacing || !rested(in.now, kLookRest, in.dot, true))
    return;
  if (sameAsLast(in.dot, lookDot_)) return;
  lookAt_ = in.now;
  lookDot_ = in.dot;
  char line[96];
  std::snprintf(line, sizeof line, "1000 %llu %.4f %.4f %.4f\n", rawNanoseconds(), in.dot.x, in.dot.y,
                in.dot.z);
  send(line);
}

// The pointer was on the menu all of the last `seconds`, within
// kRestDegrees of `place`, with the eyes on it; `hovering`: and on a button
// with the trigger up.
bool EyeEvidence::rested(double now, double seconds, Vec3 place, bool hovering) const {
  for (size_t i = 1; i <= held_; ++i) {
    const Sample& s = samples_[(next_ - i) % samples_.size()];
    if (!s.looked || (hovering && !s.hovering) || degreesBetween(s.dot, place) > kRestDegrees)
      return false;
    if (now - s.at >= seconds) return true;
  }
  return false;
}

void EyeEvidence::follow(bool enabled, double now) {
  if (child_ > 0 && now - checkedAt_ >= 1) {
    checkedAt_ = now;
    int status = 0;
    if (waitpid(child_, &status, WNOHANG) == child_) {
      child_ = -1;
      stop();
      if (sender_ == Sender::Running) sender_ = Sender::Ended;
    }
  }
  if (!enabled) {
    if (sender_ != Sender::Off) {
      stop();
      sender_ = Sender::Off;
    }
    return;
  }
  // A sender that is still ending is waited for.
  if (sender_ == Sender::Off && child_ < 0) start(now);
}

void EyeEvidence::start(double now) {
  sender_ = Sender::Ended;
  std::error_code ec;
  const std::string self = std::filesystem::read_symlink("/proc/self/exe", ec).string();
  int pair[2];
  if (ec || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) return;
  posix_spawn_file_actions_t actions;
  posix_spawn_file_actions_init(&actions);
  posix_spawn_file_actions_adddup2(&actions, pair[1], 0);
  char flag[] = "--eye-server-evidence";
  char* argv[] = {const_cast<char*>(self.c_str()), flag, nullptr};
  pid_t child = -1;
  const int spawned = posix_spawn(&child, self.c_str(), &actions, nullptr, argv, environ);
  posix_spawn_file_actions_destroy(&actions);
  close(pair[1]);
  if (spawned != 0) {
    close(pair[0]);
    return;
  }
  socket_ = pair[0];
  child_ = child;
  checkedAt_ = now;
  sender_ = Sender::Running;
}

// The sender reads to the end of its input and ends.
void EyeEvidence::stop() {
  if (socket_ >= 0) close(socket_);
  socket_ = -1;
  press_ = Press::None;
}

void EyeEvidence::send(const char* line) {
  if (socket_ < 0) return;
  // Never waits: one that doesn't fit is dropped.
  ::send(socket_, line, std::strlen(line), MSG_NOSIGNAL | MSG_DONTWAIT);
}
