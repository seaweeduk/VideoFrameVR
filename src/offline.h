// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_offline.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

class MovieTvAccess;

// Offline downloads (docs/alpha/offline-downloads.md): copies of videos kept
// on this device, each remembered as a copy of its video, in one folder,
// "Offline videos", at the top of a drive: internal storage (the home
// folder) or a microSD card or USB drive. One video at a time joins a queue,
// copied in order on a worker thread at the lowest priority: SMB and SFTP
// files with two blocks in flight, Stash's streams with playback's reader
// (stash_stream.h), local ones as they are. The queue is kept in
// dataDir()/offline.json, so a download continues after a restart, a lost
// connection or a card taken out: from its .part file's length less the
// last 8 MiB, or from the start if the source changed. A copy is checked by
// its size and oshash before it is renamed into place; its subtitles come
// with it, and its funscript while those are played. Downloads pause while a video plays. A second thread asks the
// servers signed in to whether they answer (away from home they don't), and
// Stash while a scene may play or download from its stream.
// Main thread except for Movies; nothing here waits for a file or the network.
class Offline {
  struct Shared;

 public:
  static constexpr const char* kFolder = "Offline videos";

  struct Drive {
    std::string root;   // where kFolder goes: the home folder, or a mount point
    std::string label;  // a removable drive's (empty if it has none)
    bool internal = false;
    bool card = false;  // a microSD card, else a USB or other drive
    uint64_t total = 0, free = 0;
    uint64_t used = 0;  // by the copies on it
    uint64_t largestFile = UINT64_MAX;  // a FAT drive's limit
  };
  // Why a download waits (tried again by itself) or failed (until Try
  // again). Unreadable: a local source there but not readable. Broken: its
  // copy didn't match its source, and is made again from the start.
  enum class Wait { Server, Drive, Broken, Unreadable, SignIn };
  enum class Failure { Gone, NoRoom, TooLarge, Denied, TrackUnavailable, Incompatible };
  // A download's state, as its worker leaves it. Held: copied part way, then
  // held back as a video played or Pause all was on; it shows as paused while
  // downloads still are (paused()), else as queued, and goes on when it is
  // picked again.
  struct Queued {};
  struct Copying {};
  struct Held {};
  struct Waiting { Wait why; };
  struct Failed { Failure why; };
  struct Done {
    int64_t at = 0;        // Unix seconds
    bool present = false;  // the copy is there now
  };
  using State = std::variant<Queued, Copying, Held, Waiting, Failed, Done>;
  struct Download {
    int64_t id = 0;
    std::string source;  // a path, a remote locator, stashSource() or MovieTvCopy::source()
    std::string root;    // the drive it goes to (Drive::root)
    std::string path;    // the copy, once its name is chosen
    std::string oshash;  // the video's, once known
    uint64_t size = 0, copied = 0;
    int64_t mtime = 0;   // the source's, when copying started
    std::vector<std::string> subtitles;  // copied beside it (its funscript too)
    State state;
    double speed = 0;       // bytes a second, while copying
    std::shared_ptr<const MovieTvCopy> movie;
    std::string validator;  // digest of the partial original's If-Range value
    double fraction() const { return size ? static_cast<double>(copied) / size : 0; }
    template <class S> bool is() const { return std::holds_alternative<S>(state); }
    bool done() const { return is<Done>(); }
    // Done, and the copy is there now.
    bool present() const {
      const Done* d = std::get_if<Done>(&state);
      return d && d->present;
    }
  };

  // Workers take snapshots through this weak handle. A late reply after
  // shutdown cannot keep Offline running or write to a replacement record.
  class Movies {
   public:
    std::optional<Download> copy(const MovieTvPlay& play) const;  // exact version, present only
    // Metadata of the completed copy even when its drive is disconnected.
    std::shared_ptr<const MovieTvCopy> recorded(const MovieTvPlay& play) const;
    bool present(int64_t id) const;  // recheck the same download without copying it
    // The episode `steps` on in the same season, by its number. None past a
    // gap, or where there is more than one version of an episode.
    std::optional<MovieTvPlay> neighbor(const std::string& server, const MovieTvItem& episode, int steps) const;
    std::optional<MovieTvProgress> progress(const MovieTvPlay& play) const;
    std::vector<MovieTvPlay> pending(const std::string& server) const;
    // Replace only at next.revision. Success advances the revision.
    bool replace(const MovieTvPlay& play, const MovieTvProgress& next) const;

   private:
    friend class Offline;
    std::weak_ptr<Shared> shared_;
  };
  Movies movies() const;
  // The downloads the app lock hides (their ids): Movies offers none of them to play, so that
  // an open or the next episode comes from the server instead.
  void hide(std::set<int64_t> ids);

  Offline();
  ~Offline();
  Offline(const Offline&) = delete;
  Offline& operator=(const Offline&) = delete;

  // Reads the queue and starts the workers.
  void start();
  // Takes what changed; true if downloads(), drives() or the servers did.
  // `finished`: downloads completed since the last call (for the library).
  bool poll(std::vector<Download>& finished);
  uint64_t generation() const { return generation_; }

  // In the order they were added; those done after those to go.
  const std::vector<Download>& downloads() const { return downloads_; }
  const std::vector<Drive>& drives() const { return drives_; }
  const Drive* drive(const std::string& root) const;
  // Bytes still to copy to the drive.
  uint64_t pending(const std::string& root) const;

  // The download of a file: by its source, its copy's path or the video's
  // oshash (empty: not known); null if none.
  const Download* find(const std::string& path, const std::string& oshash = "") const;
  // A copy of it that is there now (a path), else empty.
  std::string copyOf(const std::string& path, const std::string& oshash = "") const;

  // Queues `location` (`size` bytes as listed; its oshash if known) for the
  // drive at `root`, a Stash scene's locator as its source (stashSource()).
  // Nothing happens if it is queued or downloaded already.
  void add(const std::string& location, uint64_t size, const std::string& oshash,
           const std::string& root);
  // Publish only direct connections. A change interrupts that account's
  // transfer, but completed copies can still play locally.
  using MovieSource = std::variant<Waiting, std::weak_ptr<MovieTvAccess>>;
  void setMovieTv(const std::string& id, MovieSource source);
  void addMovie(const MovieTvPlay& play, const MovieTvTitle& title, const std::string& root);
  const Download* findMovie(const MovieTvPlay& play) const;  // exact version, including queued
  // The title whose copy is this file. None if it is another download's too:
  // the file can't say which account is watching.
  const MovieTvCopy* movieAt(const std::string& path) const;
  void forgetMovies(const std::string& server, bool removeCopies);
  void cancel(int64_t id);  // one to go: stops it and deletes its .part
  bool remove(int64_t id);  // true when the last association released the file
  void retry(int64_t id);   // one that failed: queued again
  void pauseAll(bool paused);
  bool pausedAll() const { return pausedAll_; }
  // While a video plays, nothing is copied.
  void setPlaying(bool playing);
  // A held download while downloads are still held back.
  bool paused(const Download& d) const { return d.is<Held>() && (pausedAll_ || playing_); }
  // Whether a video's funscript (funscript.h) is copied with it.
  void setScripts(bool on);
  // Drives came or went: looked at again now.
  void drivesChanged();

  // Whether `location` is on a server (remote.h) that doesn't answer now, or is
  // Stash's stream (a locator or a source) while Stash doesn't.
  bool serverDown(const std::string& location) const;
  // Stash is asked whether it answers while `watch` (a scene may play from
  // its stream) or a download from it is to go.
  void watchStash(bool watch);
  bool stashDown() const { return stashDown_; }
  // Whether every server signed in to is down (and there is one).
  bool allServersDown() const;
  const std::set<std::string>& downServers() const { return down_; }  // their roots

 private:
  void setServers(const std::vector<std::string>& hosts);
  std::chrono::steady_clock::time_point serversAt_{};
  std::shared_ptr<Shared> shared_;
  std::vector<Download> downloads_;
  std::vector<Drive> drives_;
  std::set<std::string> down_, servers_;
  uint64_t version_ = 0, generation_ = 0;
  bool pausedAll_ = false, playing_ = false, watchStash_ = false, stashDown_ = false;
  std::unordered_map<std::string, size_t> bySource_, byPath_, byHash_;
};
