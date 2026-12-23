// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "stash_catalog.h"
#include "stash_http.h"
#include "stash_settings.h"
#include "stash_worker.h"

#include <cstdint>
#include <memory>
#include <string>
#include <variant>

// How the last load or sync went, for the Settings page.
struct StashStatus {
  // None yet this session: the local copy loads first, then one starts.
  struct NotSynced {
    bool operator==(const NotSynced&) const { return true; }
  };
  // Under way, and what it is doing: fetching (received: bytes so far,
  // updated a few times a second), keeping the copy, or building the
  // catalog (which looks for Stash's files here).
  struct Syncing {
    enum class Step { Fetching, Saving, Building } step = Step::Fetching;
    size_t received = 0;
    bool operator==(const Syncing& o) const { return step == o.step && received == o.received; }
  };
  // It worked (this session); notSaved: why its copy couldn't be kept, empty
  // if it was.
  struct Synced {
    std::string notSaved;
    bool operator==(const Synced& o) const { return notSaved == o.notSaved; }
  };
  // It didn't: why, and the kind of problem the menu acts on; otherAnswered:
  // because something answered, but not as this kind of server would:
  // another kind may be there (Settings looks when the server is saved).
  struct Failed {
    std::string error;
    StashProblem problem = StashProblem::None;
    bool otherAnswered = false;
    bool operator==(const Failed& o) const {
      return error == o.error && problem == o.problem && otherAnswered == o.otherAnswered;
    }
  };
  std::variant<NotSynced, Syncing, Synced, Failed> phase;
  const Syncing* syncing() const { return std::get_if<Syncing>(&phase); }
  const Synced* synced() const { return std::get_if<Synced>(&phase); }
  const Failed* failed() const { return std::get_if<Failed>(&phase); }

  int scenes = 0;            // in Stash
  int listed = 0;            // ... with a file here
  int streamed = 0;          // ... listed without one, from its stream
  int libraryVideos = 0;     // fingerprinted videos of the library
  int libraryMatched = 0;    // ... found in Stash
  int64_t lastSync = 0;      // when the copy in use was fetched (Unix seconds), 0 = none
  // The last sync to end this session: when its copy was fetched if it
  // worked, 0 if it failed (or none has ended). Kept while the next one
  // runs, as write-back delivers after it (Stash::poll()).
  int64_t workedAt = 0;
  std::string version;       // Stash's
  // The last sync's steps, in milliseconds.
  double fetchMs = 0, parseMs = 0, storeMs = 0, checkMs = 0, buildMs = 0;
  size_t bytes = 0;          // received
};

// Keeps the Stash catalog up to date in the background: loads the local
// copy (stash.db), so a catalog is there at once, then syncs from the
// server (StashClient → StashStore → StashCatalog) at start and whenever
// asked. A server that can't be reached keeps the catalog there was, and
// says why in the status. Nothing here blocks: poll() each frame takes
// what the worker finished. Main thread only.
class StashSync {
 public:
  explicit StashSync(const StashSettings& settings);
  StashSync(const StashSync&) = delete;
  StashSync& operator=(const StashSync&) = delete;
  // Stops a sync under way (within about a second) and waits for the worker.
  ~StashSync();
  // Tells the worker to stop, without waiting. Once this returns it keeps
  // nothing more in stash.db, so a StashSync made next may keep its own.
  void stop();

  // Loads the local copy, then syncs. `library`: the library's videos and
  // their formats, as the catalog is built with them.
  void start(StashLibraryFormats library);
  // Syncs again ("Sync now"); after the one under way if there is one.
  void syncNow(StashLibraryFormats library);
  // Takes what the worker finished; true if the catalog or the status changed.
  bool poll();

  // Null until the local copy or a sync is there. The catalog a new one
  // replaces is freed on the worker, unless a copy of its pointer outlives
  // it: keep none past the next poll().
  const std::shared_ptr<const StashCatalog>& catalog() const { return catalog_; }
  const StashStatus& status() const { return status_; }

 private:
  struct Shared;
  static void work(std::shared_ptr<Shared> shared);

  std::shared_ptr<const StashCatalog> catalog_;
  StashStatus status_;
  double receivedAt_ = 0;  // when status_.received was last taken (steady seconds)
  StashWorker<Shared> shared_;  // last: stopped and waited for first
};

// One sync without the worker, as --stash-sync runs it: blocks. Fills in
// `status`; the catalog, or null if the sync failed.
std::shared_ptr<const StashCatalog> stashSyncOnce(const StashSettings& settings,
                                                  const StashLibraryFormats& library,
                                                  StashStatus& status);
