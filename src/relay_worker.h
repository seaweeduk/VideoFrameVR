#pragma once

#include "relay_link.h"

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

  // Told once, at start: this device's name for Relay's user, and
  // what it plays smoothly.
  std::string deviceName;
  Decodes decodes;

  // From the frame loop.
  bool refuse = false;  // opens are refused (setup, the app lock)
  Report report;
  bool changed = false;  // ... sent at once (with the gap) after this
  bool settingsShown = false, tryAgain = false;
  std::optional<std::string> forget, chosen;  // by PC id

  // From the worker. Events past kMaxEvents drop the oldest.
  static constexpr size_t kMaxEvents = 32;
  std::deque<Event> events;
  RelayStatus status;
  uint64_t generation = 0;  // counts changes of status
  uint64_t selection = 0;   // changes of PC, even between frames
  std::string relayId;  // the one connected; empty if none
};

namespace relay {

inline constexpr char kIssuerPrefix[] = "relay.";

// The worker: discovery, the connection, the details asked for and the
// pairing kept, until told to quit.
void runWorker(RelayLink::Shared& shared);

}  // namespace relay
