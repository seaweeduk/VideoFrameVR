// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "chat_grab.h"
#include "chat_page.h"
#include "flat_screen.h"
#include "menu_feel.h"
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
// (Settings::chat) or peeks at it, and Relay has chat for the video. It is low
// and to the right of the picture until a hand picks it up (ChatGrab) and
// leaves it elsewhere, which is remembered (Settings::chatPlace). Hidden,
// there is no thread, no picture and nothing asked of Relay, only the lines
// that showed and the emotes, to be there at once. Only where a button peeks
// at it chat is read on while hidden, but not drawn: a peek shows it as it is
// now. Main thread only.
class ChatTablet {
 public:
  ChatTablet(Settings& settings, RelayLink& relay, Uploader& uploader)
      : settings_(settings), relay_(relay), uploader_(uploader) {}

  // A pulse on a controller; set once, before the frames.
  std::function<void(int hand, float amplitude, double seconds)> buzz;

  struct Frame {
    double now;
    double position;  // the video's
    bool known;       // ... or it is opening, or failed
    bool moving;      // ... and it goes on now
    bool peekable;    // a button peeks at chat
    bool peeked;      // ... and is held
    bool allowed;     // the headset is worn and awake; neither setup nor the app lock shows
  };
  // Each frame, after RelayLink's.
  void update(const Frame& frame);
  void fill(MenuView& view) const;
  bool handle(const MenuCommand& command);
  // The viewer's place and heading at start and at each recentre: the tablet
  // comes along, unless a hand has it.
  void recentred(Vec3 head, const Mat4& heading);
  // The hands' hold on it, before anything else gets their input
  // (ChatGrab::update()). onMenu is set for a hand on chat too:
  // what is behind gets neither its pointer nor its trigger.
  void handInput(const JobInput& jobs, const ControllerState& raw, ChatGrab::Frame frame,
                 ControlInput& controls, bool (&onMenu)[2]);

  struct Held {
    int hand;
    const ChatPlace& place;
  };
  std::optional<Held> held() const {
    const Open* open = std::get_if<Open>(&state_);
    if (!open || !open->visible || !open->place) return {};
    if (auto hand = open->grab.hand()) return Held{*hand, *open->place};
    return {};
  }

  struct Viewer {
    bool headValid;  // else the tablet stays where it is
    Vec3 head;
    Quat rotation;
    const EyeMatrices* eyes;
    int eyeCount;
  };
  // The page drawn meanwhile. Its emotes move to new places with it, so the
  // scene must be built anew before anything is drawn.
  void showPage();
  void addTo(FrameScene& scene, const Viewer& viewer);

 private:
  struct Closed {
    std::string video;
    ChatLog log;
    ChatPictures pictures;
  };
  struct Open {
    Open(Uploader& uploader, Closed was)
        : video(std::move(was.video)), log(std::move(was.log)), pictures(std::move(was.pictures)),
          motion(uploader), page(uploader) {}
    std::string video;  // whose chat it is
    ChatLog log;
    std::optional<double> position;  // the video's, while it is known
    ChatPictures pictures;
    ChatMotion motion;
    // Asked for and haven't come: emotes standing still, and one's frames.
    std::vector<std::string> stillAsked;
    bool movingAsked = false;
    // What the emotes move by: goes on only while the video does.
    double clock = 0, clockAt = 0;
    ChatPage page;
    bool newPage = false;  // since the last ask()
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
    ShownFade offer;  // handles with the menu open, otherwise the outline before a grip
    bool corners = false;
    bool visible = false;  // else it is only read
    bool inView = false;

    bool take(RelayLink& relay, const Frame& frame);  // what came; false: nothing
    void ask(RelayLink& relay, const Frame& frame);   // for emotes
    void addEmotes(FrameScene& scene) const;
  };
  void hide(Open& open);
  void letGo(Open& open);  // the hands' hold on it
  void remember(const ChatPlace& place);

  Settings& settings_;
  RelayLink& relay_;
  Uploader& uploader_;
  std::variant<Closed, Open> state_;
  // Where the viewer was at the last recentre: what a remembered place is from.
  Vec3 anchor_;
  Mat4 heading_;
};
