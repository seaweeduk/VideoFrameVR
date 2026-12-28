// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "chat_grab.h"
#include "chat_page.h"
#include "flat_screen.h"
#include "video_format.h"
#include "xmath.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <variant>

class RelayLink;
struct EyeMatrices;
struct FrameScene;
struct MenuCommand;
struct MenuView;
struct Settings;

// The open video's chat on a tablet, while the user has it on
// (Settings::chat) and Relay has chat for the video. It is low and to the
// right of the picture until a hand picks it up (ChatGrab) and leaves it
// elsewhere, which is remembered (Settings::chatPlace). Hidden, there is no
// thread, no picture and nothing asked of Relay, only the lines that showed,
// to be there at once. Main thread only.
class ChatTablet {
 public:
  ChatTablet(Settings& settings, RelayLink& relay, Uploader& uploader)
      : settings_(settings), relay_(relay), uploader_(uploader) {}

  // A pulse on a controller; set once, before the frames.
  std::function<void(int hand, float amplitude, double seconds)> buzz;

  struct Frame {
    double now;
    double position;  // the video's
    bool allowed;     // the headset is worn and awake; neither setup nor the app lock shows
  };
  // Each frame, after RelayLink's.
  void update(const Frame& frame);
  void fill(MenuView& view) const;
  bool handle(const MenuCommand& command);
  // The viewer's place and heading at start and at each recentre: the tablet
  // comes along, unless a hand has it.
  void recentred(Vec3 head, const Mat4& heading);
  // The hands' hold on it, before anything else gets `input` (ChatGrab::update()).
  void handInput(const ControllerState& input, const ControllerState& raw, ChatGrab::Frame frame,
                 ControlInput& controls);

  struct Viewer {
    bool headValid;  // else the tablet stays where it is
    Vec3 head;
    Quat rotation;
    const EyeMatrices* eyes;
    int eyeCount;
  };
  void addTo(FrameScene& scene, const Viewer& viewer);

 private:
  struct Hidden {
    std::string video;
    ChatLog log;
  };
  struct Shown {
    Shown(Uploader& uploader, Hidden was)
        : video(std::move(was.video)), log(std::move(was.log)), page(uploader) {}
    std::string video;  // whose chat it is
    ChatLog log;
    ChatPage page;
    double drawAt = 0;  // not again before
    std::optional<ChatPlace> place;
    // At its first place: the picture that is by. Another one moves it.
    struct Picture {
      Projection projection;
      ScreenSize screen;
      Vec3 from;  // the screen's anchor: a room's other seat moves it
      bool operator==(const Picture& o) const {
        return projection == o.projection && screen == o.screen && length(from - o.from) == 0;
      }
    };
    std::optional<Picture> placedBy;
    ChatGrab grab;
    bool inView = false;
  };
  void remember(const ChatPlace& place);

  Settings& settings_;
  RelayLink& relay_;
  Uploader& uploader_;
  std::variant<Hidden, Shown> state_;
  // Where the viewer was at the last recentre: what a remembered place is from.
  Vec3 anchor_;
  Mat4 heading_;
};
