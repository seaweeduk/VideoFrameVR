#pragma once

#include "decodes.h"
#include "deovr_details.h"
#include "open_request.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

class CommandInbox;
struct MenuCommand;
struct MenuView;
struct PlaybackStatus;

// Where the link to VideoFrameVR Relay stands, for Settings: a view of
// the worker's state (relay_worker.h), taken at most four times a
// second.
struct RelayStatus {
  enum class Link : uint8_t {
    Off,             // the setting is off
    Looking,         // browsing the network for it
    Connecting,      // ... found: connecting to `name`
    ShowingCode,     // `code` to confirm on `name`
    Connected,       // to `name`
    WaitingToRetry,  // the connection to `name` was lost; tried again soon
    Refused,         // `name` refused the pairing, or no answer came in time
  };
  Link link = Link::Off;
  std::string name;  // the PC's; Looking: the paired one's, if any
  std::string code;  // ShowingCode
  // Refused: Relay's sentence; none: two minutes passed with no answer.
  std::optional<std::string> refusal;
  // Saved PCs stay selectable even when they aren't advertising. Found
  // holds only PCs that still need a code.
  struct Found {
    std::string id, name;
    bool operator==(const Found& o) const { return id == o.id && name == o.name; }
  };
  std::vector<Found> saved, found;
  std::string selected;  // the PC in the status line, including while pairing
  bool notFound = false;  // Looking: nothing found for a while
  bool operator==(const RelayStatus& o) const {
    return link == o.link && name == o.name && code == o.code && refusal == o.refusal && found == o.found &&
           notFound == o.notFound && saved == o.saved && selected == o.selected;
  }
  bool operator!=(const RelayStatus& o) const { return !(*this == o); }
};

// The link to VideoFrameVR Relay, the program on the user's PC that
// finds videos for the headset (Relay's protocol, version 1): found
// on the home network by DNS-SD, paired once by a code shown on both, then
// one WebSocket kept open while both run. The PC opens videos here,
// controls what plays, says a line about it while it loads, and follows
// what plays. Off by default; while off there is no thread and no socket.
//
// A worker thread owns every socket, name lookup, HTTP request and
// reconnect (relay_worker.cpp). update() hands it the status and takes
// what Relay asked for, under one lock a frame; it posts commands to
// the inbox and never calls the player.
class RelayLink {
 public:
  RelayLink() = default;
  ~RelayLink();
  RelayLink(const RelayLink&) = delete;
  RelayLink& operator=(const RelayLink&) = delete;

  struct Frame {
    bool enabled;  // Settings::relay
    const PlaybackStatus& status;
    const std::string& title;  // PlaybackSession::title()
    bool refuse;  // opens and controls are refused: first-run setup shows, or the app is locked
    const Decodes& decodes;
    bool settingsShown;  // look for other PCs even while connected
  };
  // Each frame, in poll: starts or stops the worker with `enabled`, hands
  // it the status, and posts what Relay asked for to the inbox.
  void update(const Frame& frame, CommandInbox& inbox);
  void fill(MenuView& view) const;
  // Forget, Try again, and the PC chosen of several.
  bool handle(const MenuCommand& c);

  // Relay's line about the video loading or waiting for data, while
  // it applies (shown under the sign); empty if none.
  const std::string& notice() const { return noticeShown_; }
  // Why the video Relay opened can't be played, while it shows
  // (nothing else open); empty if none.
  const std::string& unplayable() const { return unplayableShown_; }
  // A quiet notice to show once (pairing is needed again); empty if none.
  std::string takeSaid() { return std::exchange(said_, {}); }

  // What the worker is handed (relay_worker.cpp); the status's fields.
  struct Report {
    bool open = false;
    std::string path, id, title, request;
    double duration = 0, position = 0;
    int playerState = 1;  // 0 playing, 1 paused or not playing, 2 ended
    bool live = false, atLive = false;
    std::optional<double> behindLive;
    bool loading = false, buffering = false;
    std::string reason;  // failed, with this code; empty if not
  };
  // A message from Relay for the frame loop.
  struct Opened {
    std::string request;
    // ... the details read, or why it can't be played (reason "locked":
    // refused here before they were asked for).
    std::variant<OpenRequest, deovr::Unplayable> details;
  };
  struct Control {
    std::optional<bool> paused;
    std::optional<double> time;
    bool live = false, stop = false;
  };
  struct Notice {
    std::string id, text;
    std::optional<double> seconds;
  };
  struct PairAgain {};
  using Event = std::variant<Opened, Control, Notice, PairAgain>;

  struct Shared;

 private:
  using Clock = std::chrono::steady_clock;

  void start(const Decodes& decodes);
  void stop();
  void resetPeer();
  void act(const Frame& frame, const Event& event, CommandInbox& inbox);
  // The status as Relay is told it, into told_; whether it changed
  // so that it is sent at once.
  bool tell(const Frame& frame);
  void follow(const Frame& frame, Clock::time_point now);  // the notice's and the refusal's life

  // Off: no thread, no socket. StartFailed: nothing could wake a worker to
  // stop it (no file descriptors left), so none was started; started again
  // from `againAt`. Running: the worker and what it shares with this thread.
  struct Off {};
  struct StartFailed {
    Clock::time_point againAt;
  };
  struct Running {
    std::shared_ptr<Shared> shared;
    std::thread worker;
  };
  std::variant<Off, StartFailed, Running> run_;
  std::string issuer_;  // keys named by the connected PC: "relay.<its id>"
  uint64_t selection_ = 0;
  Report told_;         // the status last handed over
  bool seeking_ = false;  // ... and whether a seek was under way
  // An open waiting for the second after the last one; a newer one replaces it.
  std::optional<OpenRequest> pending_;
  Clock::time_point nextOpen_{};
  // What Relay opened last: its request is echoed while it is open.
  struct Asked {
    std::string request, path;
  };
  std::optional<Asked> opened_;
  // The last open or control refused: told Relay until another
  // video opens (a lock's, until the lock ends). Its sentence shows until
  // then, or for a while with nothing open.
  struct Refusal {
    std::string request, title, reason, text;
    Clock::time_point shownUntil;
  };
  std::optional<Refusal> refusal_;
  // Relay's line about a video: kept until its seconds pass, an
  // empty one replaces it, another video opens after it applied, or the
  // picture moves again after it showed.
  struct Line {
    std::string id, text;
    std::optional<Clock::time_point> until;
    Clock::time_point arrived;
    bool applied = false, shown = false;
  };
  std::optional<Line> line_;
  std::string noticeShown_, unplayableShown_, said_;
  bool wasOpen_ = false;
  RelayStatus shown_;
  uint64_t shownGeneration_ = 0;
  Clock::time_point shownAt_{};
  bool startFailSaid_ = false;
};
