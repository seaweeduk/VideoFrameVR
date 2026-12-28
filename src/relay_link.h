// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "chat_log.h"
#include "chat_pictures.h"
#include "decodes.h"
#include "deovr_details.h"
#include "relay_browse.h"
#include "open_request.h"

#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

class CommandInbox;
namespace relay {
struct SourcesPage;
inline constexpr char kIssuerPrefix[] = "relay.";
}
class PlaybackSession;
struct MenuCommand;
struct MenuView;
struct PlaybackStatus;

struct RelayInstallStatus {
  enum class Phase {
    Unavailable, Idle, Checking, Offer, Downloading, Verifying, Staged, Current,
    Restored, NoRelease, Network, Invalid, Storage, Busy, Removing, Removed, RemovalFailed
  };
  Phase phase = Phase::Unavailable;
  std::string installed, version;
  unsigned mib = 0, percent = 0;
  bool bundled = false;
  bool updated = false;  // staged an update, not a first install
  bool active() const {
    return !installed.empty() && phase != Phase::Removed && phase != Phase::Removing && phase != Phase::RemovalFailed;
  }
  // A newer `version` can be downloaded, or the last attempt failed.
  bool updateOffered() const {
    return active() && !version.empty() && version != installed &&
           (phase == Phase::Offer || phase == Phase::NoRelease || phase == Phase::Network ||
            phase == Phase::Invalid || phase == Phase::Storage);
  }
  bool operator==(const RelayInstallStatus& o) const {
    return phase == o.phase && installed == o.installed && version == o.version &&
           mib == o.mib && percent == o.percent && bundled == o.bundled && updated == o.updated;
  }
};

// The worker's state for the menu. Link and PC changes show at once,
// discovery updates at most four times a second.
struct RelayStatus {
  enum class Link : uint8_t {
    Off,             // the setting is off
    Looking,         // browsing the network for it
    Connecting,      // ... found: connecting to `name`
    ShowingCode,     // enter the PC's code, then wait for approval
    Connected,       // to `name`
    WaitingToRetry,  // the connection to `name` was lost; tried again soon
    Refused,         // `name` refused the pairing, or no answer came in time
  };
  Link link = Link::Off;
  std::string name;  // the PC's; Looking: the paired one's, if any
  enum class Code { Entry, Checking, Approval } code = Code::Entry;
  // Refused: Relay's sentence; none: two minutes passed with no answer.
  std::optional<std::string> refusal;
  // Saved PCs stay selectable even when they aren't advertising. Found
  // holds only PCs that still need a code.
  struct Found {
    std::string id, name;
    bool pairAgain = false;
    bool pending = false;
    bool online = false;
    bool operator==(const Found& o) const {
      return id == o.id && name == o.name && pairAgain == o.pairAgain && pending == o.pending && online == o.online;
    }
  };
  std::vector<Found> saved, found;
  std::string selected;  // the PC in the status line, including while pairing
  std::string preferred;  // the first PC to try on startup
  bool notFound = false;  // Looking: nothing found for a while
  enum class Sync : uint8_t {
    Approval, Waiting, Offer, Pending, Sending, Current, Conflict, Failed, Storage, TooLarge
  };
  Sync sync = Sync::Waiting;
  bool sharing = false;  // permission on this player, independent of the PC's approval
  bool saveFailed = false;
  enum class Local { Hidden, Stopped, Starting, Ready, Idle, Stopping, Failed };
  enum class Tools { Checking, Installing, Ready, Failed };
  Local local = Local::Hidden;
  RelayInstallStatus install;
  Tools tools = Tools::Checking;
  std::string progress;
  bool onDevice = false;  // current choice, independent of where the video plays
  bool confirmStop = false, recover = false;
  std::shared_ptr<const relay::SourcesPage> summary;  // private setup root while Settings shows
  std::chrono::steady_clock::time_point codeUntil;
  bool operator==(const RelayStatus& o) const {
    return link == o.link && name == o.name && code == o.code && refusal == o.refusal && found == o.found &&
           notFound == o.notFound && saved == o.saved && selected == o.selected && preferred == o.preferred &&
           sync == o.sync && sharing == o.sharing && saveFailed == o.saveFailed &&
           local == o.local && install == o.install && tools == o.tools && progress == o.progress && onDevice == o.onDevice &&
           confirmStop == o.confirmStop && recover == o.recover && summary == o.summary && codeUntil == o.codeUntil;
  }
  bool operator!=(const RelayStatus& o) const { return !(*this == o); }
};

// The directory and current visit, published together.
struct RelayLists {
  enum class Reading : uint8_t {
    NotYet,   // not asked for yet
    Reading,  // asked for
    Read,     // as new as Relay last said they are (or as it answered)
    Failed,   // the last asking failed; asked again later while the page shows
  };
  Reading reading = Reading::NotYet;
  relay::BrowseSnapshot browse;
  bool operator==(const RelayLists& o) const {
    return reading == o.reading && browse == o.browse;
  }
  bool operator!=(const RelayLists& o) const { return !(*this == o); }
};

// The link to VideoFrameVR Relay, the program on the user's PC that
// finds videos for the headset (Relay's protocol, version 1): found
// on the home network by DNS-SD, paired once by entering the PC's code, then
// one WebSocket kept open while both run. The PC opens videos here,
// controls what plays, says a line about it while it loads, and follows
// what plays; its lists show on the menu's Relay page, a card pressed
// there opens as Relay's own open does, and a search typed there is
// sent to it. Off by default; setup can discover PCs before enabling it.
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
    bool listsShown;  // the menu's Relay page shows: its lists are read again when they changed
    bool setup = false;  // unlocked first-run setup; playback still refused
    bool sponsorBlock;  // consent for new opens
    int streamHeight;
    bool menuOpen;
    bool automaticUpdates;
  };
  // Each frame, in poll: starts or stops the worker with `enabled`, hands
  // it the status, and posts what Relay asked for to the inbox.
  void update(const Frame& frame, CommandInbox& inbox);
  // Replace expired addresses without issuing another open. Only the
  // connected Relay can renew one of its own recorded YouTube videos.
  static bool isYouTube(const VideoKey& key);
  std::optional<std::future<std::shared_ptr<const StreamQualities>>> refresh(const VideoKey& key);
  void finishForcedSetup(bool keep);  // commit pending pairings, or restart from disk
  void fill(MenuView& view) const;
  // Only a pressed card can be cancelled from the menu.
  bool opening() const {
    return std::holds_alternative<LookingUp>(press_) || std::holds_alternative<Answered>(press_);
  }
  // Forget, Try again, the PC chosen of several, a card pressed and
  // a search. Sees playback choices before the session consumes them so a
  // late card answer can't undo a newer choice.
  bool handle(const MenuCommand& c, const PlaybackSession& session);
  bool updated() const { return shown_.install.updated; }
  bool allowToggle(const MenuCommand& c, PlaybackSession& session);
  void closeExpired(PlaybackSession& session);  // before a sleeping video can reopen

  // Relay's line about the video loading or waiting for data, while
  // it applies (shown under the sign); empty if none.
  const std::string& notice() const { return noticeShown_; }
  // Why the video Relay opened can't be played, while it shows
  // (nothing else open); empty if none.
  const std::string& unplayable() const { return unplayableShown_; }
  // The key of the open video if Relay has chat for it; empty if not.
  const std::string& chat() const { return chat_; }
  // Asks for that chat, from now or anew, until stopChat(); again by itself
  // after a reconnect.
  void startChat();
  void stopChat();
  // Asks for a picture in it. At most kPictures at a time.
  static constexpr size_t kPictures = 3;
  void askPicture(const ChatPictureAsk& ask);
  struct ChatNews {
    std::vector<ChatAnswer> answers;
    std::vector<ChatPictureAnswer> pictures;
  };
  ChatNews takeChat();  // what came since the last call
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
    std::optional<uint64_t> press;  // a card's number; absent for an open from the PC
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

  void start(const Frame& frame);
  void stop(bool exiting = false);
  bool expired(const PlaybackStatus& status);
  bool confirmDisable(int option, const PlaybackStatus& status);
  void recover();
  void resetPeer();
  void sourceCommand(Shared& shared, const MenuCommand& c);
  void act(const Frame& frame, const Event& event, CommandInbox& inbox);
  // The status as Relay is told it, into told_; whether it changed
  // so that it is sent at once.
  bool tell(const Frame& frame);
  void follow(const Frame& frame, Clock::time_point now);  // the notice's and the refusal's life
  void press(const std::string& item, uint64_t visit = 0);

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
  struct Stopping {
    Running last;
  };
  std::variant<Off, StartFailed, Running, Stopping> run_;
  enum class Recovery { None, Interrupted, Offered, Requested, Opening };
  Recovery recovery_ = Recovery::None;
  VideoKey lost_;
  std::optional<std::string> confirmStop_;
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
    std::string source, category;
    bool chat = false;
  };
  std::optional<Asked> opened_;
  std::string chat_;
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
  RelayLists lists_;  // the worker's, as last taken
  std::shared_ptr<const relay::SourcesPage> sources_, summary_;
  // A card pressed: nothing; its details asked for until they come, a
  // newer press or Relay's open replaces it, or the link drops;
  // then its video waiting to be opened (as an open's, a second after the
  // last), until it is or the app refuses it; or why it can't be played,
  // on the card for a while (until then, or another press).
  struct NotPressed {};
  struct LookingUp {
    uint64_t number;
    std::string item;
    std::shared_ptr<const RelayAbout> about;
  };
  struct Answered {
    std::string item;
  };
  struct Failed {
    std::string item, why;
    Clock::time_point until;
  };
  std::variant<NotPressed, LookingUp, Answered, Failed> press_;
  uint64_t presses_ = 0;
  uint64_t pressesOpened_ = 0;
  uint64_t shownGeneration_ = 0;
  Clock::time_point shownAt_{};
  bool startFailSaid_ = false;
};
