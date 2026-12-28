// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_link.h"
#include "relay_install.h"
#include "relay_sources.h"

#include <array>
#include <atomic>
#include <deque>
#include <mutex>

// What RelayLink and its worker share, under its mutex but for `quit`
// and `wake`. The worker publishes its state and what Relay asked
// for; the frame loop hands it the status and what the user asked for.
struct RelayLink::Shared {
  Shared();
  ~Shared();
  void wakeWorker();

  std::mutex mutex;
  const int wake;  // eventfd, written to wake the worker; -1 if none could be made
  std::atomic<bool> quit{false};
  std::atomic<bool> finished{false};

  // Told once, at start: this device's name for Relay's user, and
  // what it plays smoothly.
  std::string deviceName;
  Decodes decodes;
  bool autoConnect = true;  // no saved PC connections for temporary discovery

  // From the frame loop.
  bool refuse = false;  // opens are refused (setup, the app lock)
  relay::RelayInstall::Policy updates = relay::RelayInstall::Policy::Wait;
  bool sponsorBlock = false;
  int streamHeight = 0;
  bool setup = false;   // the unlocked setup can still configure devices
  bool commitSetup = false;
  Report report;
  bool changed = false;  // ... sent at once (with the gap) after this
  bool settingsShown = false;
  enum class LocalAction { None, Visit, Choose, RetryTools, RetrySync, Remove };
  LocalAction localAction = LocalAction::None;
  std::optional<relay::RelayInstall::Request> install;
  bool localPlaying = false, opening = false;
  std::string localIssuer;  // survives a switch to a PC, cleared when the process exits
  std::atomic<bool> expired{false};
  bool removed = false;
  std::string expiredIssuer;  // taken before the player resumes a sleeping decoder
  std::optional<std::string> forget, chosen, tryAgain, prefer;  // by PC id
  struct Entry {
    std::chrono::steady_clock::time_point until;
    std::string digits;
  };
  std::optional<Entry> entry;
  struct Sharing {
    std::string id;
    bool allow;
  };
  std::optional<Sharing> sharing;
  bool retrySave = false;
  bool forgetSearches = false;
  bool switching = false;  // hold events until the worker has applied a picker action
  bool listsShown = false;  // the Relay page shows (Frame::listsShown)
  relay::RelaySources::Visit sources;
  relay::RelaySources::Visit summary;
  // A card press, or a recovery by stable item id after a child restart.
  struct Press {
    uint64_t number;
    std::string details, recover;
    bool live = false;
  };
  std::optional<Press> press;
  struct Refresh {
    std::string item;
    std::promise<std::shared_ptr<const StreamQualities>> reply;
  };
  std::optional<Refresh> refresh;

  std::deque<relay::BrowseAction> navigation;
  struct Played {
    std::string source, category;
  };
  std::optional<Played> played;

  // One asking for a video's chat, and what came for it. Asking again makes
  // another, so that the worker sees it.
  struct Chat {
    std::string id;
    ChatNews news;
    std::array<std::optional<ChatPictureAsk>, kPictures> pictures;  // asked for and haven't come
  };
  std::shared_ptr<Chat> chat;

  // From the worker. Events past kMaxEvents drop the oldest.
  static constexpr size_t kMaxEvents = 32;
  std::deque<Event> events;
  RelayStatus status;
  uint64_t generation = 0;  // counts changes of status
  uint64_t selection = 0;   // changes of PC, even between frames
  std::string relayId;  // the one connected; empty if none
  RelayLists lists;
};

namespace relay {

// The worker: discovery, the connection, the details asked for, the lists
// read and the pairing kept, until told to quit.
void runWorker(RelayLink::Shared& shared);

}  // namespace relay
