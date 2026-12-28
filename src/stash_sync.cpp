// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_sync.h"

#include "settings.h"
#include "media_client.h"
#include "stash_store.h"

#include <chrono>
#include <cstdio>
#include <functional>
#include <mutex>

namespace {

// A local copy is used by one StashStore at a time, of every StashSync: a
// stopped one's worker may still be at it when the next one's starts. A
// save checks under it that its sync was not stopped, so a stopped sync's
// copy never replaces a later one's, and a load never waits on a write
// (SQLite's own busy wait gives up after a second).
std::mutex storeMutex;

double msSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

void describe(const StashCatalog& catalog, StashStatus& status) {
  const StashCatalogStats& stats = catalog.stats();
  status.scenes = stats.stashScenes;
  status.listed = stats.listed;
  status.streamed = stats.streamed;
  status.libraryMatched = stats.libraryMatched;
  status.lastSync = catalog.syncedAt();
  status.version = catalog.version();
}

// The local copy's catalog, or null if there is none.
std::shared_ptr<const StashCatalog> loadCopy(const StashSettings& settings,
                                             const StashLibraryFormats& library, StashStatus& status) {
  StashData data;
  {
    std::lock_guard<std::mutex> lock(storeMutex);
    StashStore store(mediaServer(settings.kind));
    if (!store.load(data)) return nullptr;
  }
  // Another server's: none until this one's sync.
  if (data.server != StashAddress(settings.url).server ||
      data.kind != mediaServer(settings.kind).id())
    return nullptr;
  auto catalog = StashCatalog::build(data, settings, library);
  describe(*catalog, status);
  return catalog;
}

// Fetches, keeps and builds, telling `step` as each starts; null (and
// status Failed) if the fetch failed.
std::shared_ptr<const StashCatalog> sync(MediaClient& client, const StashSettings& settings,
                                         const StashLibraryFormats& library, StashStatus& status,
                                         const std::function<void(const StashStatus&)>& step) {
  using Step = StashStatus::Syncing::Step;
  StashData data;
  MediaClient::Timings timings;
  status.phase = StashStatus::Syncing{Step::Fetching, 0};
  step(status);
  const bool fetched = client.fetch(data, timings);
  data.kind = client.kind().id();
  status.fetchMs = timings.fetchMs;
  status.parseMs = timings.parseMs;
  status.bytes = timings.bytes;
  if (!fetched) {
    const StashProblem problem = client.problem();
    status.phase = StashStatus::Failed{client.error(), problem,
                                       client.reached() && problem == StashProblem::Other};
    status.workedAt = 0;
    return nullptr;
  }
  const size_t received = client.received();
  status.phase = StashStatus::Syncing{Step::Saving, received};
  step(status);
  const auto storeStart = std::chrono::steady_clock::now();
  std::string notSaved;
  {
    std::lock_guard<std::mutex> lock(storeMutex);
    // Stopped (Stash off, or another server): the copy may already be the
    // next sync's.
    if (client.cancelled()) {
      status.phase = StashStatus::Failed{std::string(client.kind().name()) + ": stopped"};
      status.workedAt = 0;
      return nullptr;
    }
    // Not kept, it is still used: the next start syncs again anyway. Nor
    // while --first-run's setup holds the profile as it was.
    StashStore store(client.kind());
    if (!settingsHeld() && !store.save(data)) notSaved = store.error();
  }
  status.storeMs = msSince(storeStart);
  status.phase = StashStatus::Syncing{Step::Building, received};
  step(status);
  auto catalog = StashCatalog::build(data, settings, library);
  describe(*catalog, status);
  status.phase = StashStatus::Synced{notSaved};
  status.workedAt = status.lastSync;
  return catalog;
}

}  // namespace

struct StashSync::Shared : StashWorkerShared {
  StashSettings settings;
  std::shared_ptr<const StashLibraryFormats> pending;
  // What the worker finished, for poll().
  bool changed = false;
  std::shared_ptr<const StashCatalog> catalog;
  StashStatus status;
  // The catalog a new one replaced, freed here: that takes a few
  // milliseconds, too long for a frame.
  std::shared_ptr<const StashCatalog> retired;
};

StashSync::StashSync(const StashSettings& settings) { shared_->settings = settings; }

StashSync::~StashSync() = default;

void StashSync::stop() { shared_.stop(); }

void StashSync::syncNow(StashLibraryFormats library) {
  auto pending = std::make_shared<const StashLibraryFormats>(std::move(library));
  shared_.hand([&] { shared_->pending.swap(pending); });
  shared_.start(work);
}

bool StashSync::poll() {
  std::lock_guard<std::mutex> lock(shared_->mutex);
  if (!shared_->changed) {
    // While fetching: what has come so far, four times a second (each
    // change redraws what shows it).
    auto* syncing = std::get_if<StashStatus::Syncing>(&status_.phase);
    if (!shared_->client || !syncing || syncing->step != StashStatus::Syncing::Step::Fetching)
      return false;
    const double now =
        std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const size_t received = shared_->client->received();
    if (now - receivedAt_ < 0.25 || received == syncing->received) return false;
    receivedAt_ = now;
    syncing->received = received;
    return true;
  }
  shared_->changed = false;
  if (shared_->catalog) {
    shared_->retired = std::move(catalog_);
    catalog_ = std::move(shared_->catalog);
    shared_->wake.notify_one();
  }
  status_ = shared_->status;
  return true;
}

void StashSync::work(std::shared_ptr<Shared> shared) {
  const auto& settings = shared->settings;
  std::unique_lock<std::mutex> lock(shared->mutex);
  if (shared->stop) return;
  StashStatus status;
  {
    auto library = shared->pending;  // the first sync can be replaced during the load
    lock.unlock();
    auto catalog = loadCopy(settings, *library, status);
    library.reset();
    if (catalog)
      std::printf("%s: local copy, %d scenes (%d here, %d streamed)\n",
                  mediaServer(settings.kind).name(), status.scenes, status.listed,
                  status.streamed);
    lock.lock();
    shared->catalog = std::move(catalog);
    shared->status = status;
    shared->changed = true;
  }
  for (;;) {
    shared->wake.wait(lock, [&] {
      return shared->stop || shared->pending || shared->retired;
    });
    if (shared->stop) return;
    if (shared->retired) {
      auto retired = std::move(shared->retired);
      lock.unlock();
      retired.reset();
      lock.lock();
      continue;
    }
    auto library = std::move(shared->pending);
    // How the last one went is no longer said while this one runs.
    status.phase = StashStatus::Syncing{};
    shared->status = status;
    shared->changed = true;
    const MediaServer& kind = mediaServer(settings.kind);
    const std::unique_ptr<MediaClient> client =
        kind.client(settings.url, settings.apiKey, settings.unverified());
    shared->client = client.get();
    lock.unlock();
    const auto start = std::chrono::steady_clock::now();
    auto catalog = sync(*client, settings, *library, status, [&shared](const StashStatus& now) {
      std::lock_guard<std::mutex> stepLock(shared->mutex);
      shared->status = now;
      shared->changed = true;
    });
    if (catalog)
      std::printf("%s: synced, %d scenes (%d here, %d streamed) in %.0f ms\n", kind.name(),
                  status.scenes, status.listed, status.streamed, msSince(start));
    else
      std::fprintf(stderr, "%s: sync failed\n", kind.name());
    library.reset();
    lock.lock();
    shared->client = nullptr;
    if (catalog) shared->catalog = std::move(catalog);
    shared->status = status;
    shared->changed = true;
  }
}

std::shared_ptr<const StashCatalog> stashSyncOnce(const StashSettings& settings,
                                                  const StashLibraryFormats& library,
                                                  StashStatus& status) {
  const std::unique_ptr<MediaClient> client =
      mediaServer(settings.kind).client(settings.url, settings.apiKey, settings.unverified());
  return sync(*client, settings, library, status, [](const StashStatus&) {});
}
