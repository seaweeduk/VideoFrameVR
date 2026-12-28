// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "library.h"
#include "movietv_client.h"
#include "movietv_job.h"
#include "movietv_playback.h"
#include "offline.h"

#include <deque>
#include <map>
#include <mutex>
#include <set>

// One saved account, across reconnects. Only workers take a title's
// write lock. The frame thread can always stage the next checkpoint.
struct MovieTvAccount {
  MovieTvAccount(Offline::Movies handle, Library::KeyedTracks choices)
      : movies(std::move(handle)), tracks(std::move(choices)) {}
  const Offline::Movies movies;
  const Library::KeyedTracks tracks;
  // Buffered playback can outlive a network outage, never an account or
  // policy change. Replacement inputs still need a verified connection.
  std::atomic<uint64_t> streamGeneration{0};
  struct Title {
    std::mutex writes;
    std::atomic<unsigned> watching{0};
  };
  std::shared_ptr<Title> title(const std::string& item);
  void connect(std::weak_ptr<MovieTvAccess> access);
  std::shared_ptr<MovieTvAccess> current();

 private:
  std::mutex mutex_;
  std::weak_ptr<MovieTvAccess> access_;
  std::map<std::string, std::weak_ptr<Title>> titles_;
};

// A verified account at one origin. The menu gets weak callbacks. If a
// worker outlives a reconnect, it can only signal the previous connection.
class MovieTvAccess : public std::enable_shared_from_this<MovieTvAccess> {
 public:
  MovieTvAccess(MovieTvClient::Ready ready, const Decodes& decodes, StreamCleanup cleanup,
                std::shared_ptr<MovieTvAccount> account);
  const std::string& service() const { return server_.service; }
  bool allows(const std::string& section) const;
  void denyDownload(const std::string& section);
  bool downloadsChanged() const { return downloadsChanged_; }
  bool refreshDownloads(MovieTvView::Connected& view);
  bool viewerRefused() const { return viewerRefused_; }
  MovieTvResult<MovieTvOriginal> original(const MovieTvPlay& play, MovieTvBrowse::Cancel cancel);
  void reconnect();
  void preferences(std::shared_ptr<const StreamPreferences> next);
  MovieTvView::Connected view();
  MovieTvResult<OpenRequest> resolve(const MovieTvPlay& play, MovieTvBrowse::Cancel cancel);
  static MovieTvResult<OpenRequest> local(const std::shared_ptr<MovieTvAccount>& account,
                                          const MovieTvPlay& play, MovieTvBrowse::Cancel cancel);
  std::atomic<bool> refused{false};
  std::optional<MovieTvError> connectionError();
  void change(MovieTvChange change);
  bool submit(const MovieTvReview& review, MovieTvView::Connected& view, bool busy);
  bool updating() const { return refreshing_ || queued_; }
  bool update(MovieTvView::Connected& view, std::optional<MovieTvError>& error);
  void disconnect();
  bool available() const { return !refused && !disconnected_; }

 private:
  MovieTvServer server_;
  // The saved selection owns this. Playback and browse snapshots use only server_.
  std::weak_ptr<const std::string> plexAccount_;
  const bool retryDownloadCheck_;
  std::atomic<bool> viewerRefused_{false}, downloadsChanged_{false};
  mutable std::mutex downloadsMutex_;
  std::vector<std::string> downloadSections_;
  void checkDownloads(MovieTvTitle& title) const;
  MovieTvResult<MovieTvFile> download(const MovieTvTitle&, const std::string& version, MovieTvBrowse::Cancel);
  const std::shared_ptr<MovieTvAccount> account_;
  const uint64_t streamGeneration_;
  const MovieTvOrigin origin_;
  std::shared_ptr<const MovieTvHome> home_;
  const MovieTvClient& client_;
  const Decodes decodes_;
  const StreamCleanup cleanup_;
  std::shared_ptr<const StreamPreferences> preferences_;
  std::atomic<bool> disconnected_{false};
  // Keep selection and start together. Deletion must not interrupt
  // either, so its worker only tries this lock.
  std::mutex decisions_;
  void checkSavedSubtitle(StreamRequest& request, const MovieTvVersion& version, const MovieTvPart& part) const;
  MovieTvResult<PreparedStream> prepare(const MovieTvTitle& title, const MovieTvVersion& version,
                                         StreamRequest request, MovieTvBrowse::Cancel cancel);
  MovieTvResult<PreparedStream> resolveAgain(const std::string& item, const MovieTvVersion& original,
                                              const StreamRequest& request, MovieTvBrowse::Cancel cancel);
  static MovieTvResult<OpenRequest> fromCopy(const std::shared_ptr<MovieTvAccount>& account,
                                             const MovieTvPlay& play, const Offline::Download& copy,
                                             std::shared_ptr<MovieTvAbout> about,
                                             std::weak_ptr<MovieTvAccess> source, MovieTvBrowse::Cancel cancel);

  struct ReconnectHome {};
  struct Refresh {
    std::string item;
    std::variant<std::monostate, MovieTvChange, MovieTvPlay, MovieTvReview, ReconnectHome> action;
  };
  struct Fresh {
    std::vector<MovieTvUpdate> updates;
    std::shared_ptr<const MovieTvHome> home;
    std::optional<MovieTvError> error;
  };
  std::set<std::string> reconnectShows_;  // only the serial refresh jobs use this
  std::mutex mutex_;
  MovieTvError failure_{MovieTvError::Reason::Unreachable};
  std::atomic<bool> failed_{false};
  std::deque<Refresh> pending_;
  std::atomic<bool> queued_{false};
  struct Deleted { std::optional<MovieTvError> error; };
  struct MissingOriginal {};
  using Reply = std::variant<Fresh, MovieTvError, Deleted, MovieTvHome, MissingOriginal>;
  std::unique_ptr<MovieTvJob<Reply>> refreshing_;
  void queue(Refresh refresh);
  Reply refresh(const Refresh& task, MovieTvBrowse::Cancel cancel);
  Fresh reconnectHome(MovieTvBrowse::Cancel cancel);
  MovieTvResult<MovieTvDeletePlan> prepareDelete(const MovieTvDeleteTarget&, MovieTvBrowse::Cancel);
  Deleted erase(const MovieTvDeleteReview&, MovieTvBrowse::Cancel);
  void reload(MovieTvView::Connected& view, const Deleted& result);
  friend class MovieTvWatch;
  MovieTvResult<MovieTvTitle> detail(const MovieTvPlay& play, MovieTvBrowse::Cancel cancel);
  MovieTvResult<MovieTvTitle> read(const std::string& item, MovieTvBrowse::Cancel cancel);
  MovieTvResult<MovieTvBookmark> bookmark(const std::string& item, MovieTvBrowse::Cancel cancel,
                                         const MovieTvItem* detail = nullptr, std::string_view copyVersion = {});
  static void applyBookmark(MovieTvTitle& title, const MovieTvBookmark& bookmark);
  MovieTvResult<MovieTvSiblings> siblingBaselines(const MovieTvTitle& title, const std::string& selected,
                                                 MovieTvBrowse::Cancel cancel);
  MovieTvResult<MovieTvTitle> edit(const MovieTvChange& change, MovieTvBrowse::Cancel cancel);
  enum class WatchInput { Stream, Copy };
  static void watch(MovieTvPlayback& playback, const std::shared_ptr<MovieTvAccount>& account,
                    std::weak_ptr<MovieTvAccess> source, const MovieTvPlay& play,
                    const MovieTvItem& navigation, double duration, WatchInput input);
  MovieTvPlayback::Neighbor step(const MovieTvItem& item, std::optional<MovieTvEpisodeList> list,
                                 int steps, MovieTvBrowse::Cancel cancel, const MovieTvOrder& order);

  void failed(const MovieTvError& error, MovieTvBrowse::Cancel cancel);
  template <class T>
  MovieTvResult<T> checked(MovieTvResult<T> result, MovieTvBrowse::Cancel cancel) {
    if (const auto* error = std::get_if<MovieTvError>(&result)) failed(*error, cancel);
    return result;
  }
};
