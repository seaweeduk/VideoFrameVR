// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_job.h"
#include "stream_bitrate.h"
#include "stream_provider.h"

class Library;
class MovieTvServers;
class VideoPlayer;

// One logical open, with at most one replacement on its way. The player
// owns the clock and pause. Neither goes in a worker's returned decision.
class StreamSwitch {
 public:
  explicit StreamSwitch(const StreamOpen& opening);
  bool connected() const { return provider_.connected(); }
  const std::string& server() const { return provider_.server; }
  const PlayerLoad& load() const { return active_.load; }
  const PlaybackReporter::Target& target() const { return active_.target; }
  const std::shared_ptr<const StreamView>& view() const { return view_; }
  void leave(VideoPlayer& player);
  void change(const StreamChange& change, MovieTvServers& servers, VideoPlayer& player);
  void localTrack(VideoPlayer& player, bool audio);
  void saveTrackChanges(VideoPlayer& player, Library& library, const std::string& location);
  void failure(VideoPlayer& player);
  void ended(VideoPlayer& player);
  void picture(VideoPlayer& player, MovieTvServers& servers);
  struct Started {};
  using Update = std::variant<std::monostate, Started, MovieTvError>;
  Update poll(VideoPlayer& player, const MovieTvServers& servers, double now, bool scrubbing);

 private:
  using Save = std::shared_ptr<const StreamPreferences>;  // snapshot when the quality was picked
  // A discarded reply must release its input before the next job starts.
  // Members die in reverse order, including in a cancelled worker's mailbox.
  struct Resolution {
    struct Ticket {};
    std::shared_ptr<Ticket> ticket;
    MovieTvResult<PreparedStream> result;
  };
  using Job = MovieTvJob<Resolution>;
  // A choice this switch carries, distinct from the watch's audioChosen.
  enum class TrackChange { None, SubtitleOnly, Audio };
  // The write guard above is about a single negotiation. The viewer can
  // edit both axes in it, or neither (e.g. a trial or its rollback).
  enum class Caption { None, Choice, File };
  struct Edits {
    bool audio = false;
    Caption subtitle = Caption::None;
    void merge(Edits later) {
      if (later.audio) audio = true;
      if (later.subtitle != Caption::None) subtitle = later.subtitle;
    }
  };
  struct Pending {
    StreamRequest intent;  // ids on the part shown when the user picked them
    Save save;
    enum class For { Choice, Refresh, Adaptive, Subtitle };
    For why = For::Choice;
    TrackChange tracks = TrackChange::None;
    Edits edits;
    std::optional<uint64_t> token;
    std::string target;  // part addressed by the worker
    std::variant<std::monostate, std::unique_ptr<Job>, PreparedStream> work;
  };
  StreamProvider provider_;
  PreparedStream active_;
  StreamSelection accepted_;  // the last preference to reach a picture
  Save save_;
  enum class Stage { Loading, Playing, Failed, Ended };
  Stage stage_ = Stage::Loading;
  TrackChange loadingTracks_ = TrackChange::None;  // through recovery before the first picture
  Edits loadingEdits_;
  TrackChoices confirmed_;
  bool forgetSubtitle_ = false;
  void confirmInput(VideoPlayer& player, Edits edits);
  void confirmLocal(const InitialTracks& tracks, bool audio, TrackChoice choice);
  std::optional<Pending> pending_;
  std::weak_ptr<Resolution::Ticket> resolving_;
  std::shared_ptr<const StreamView> view_;
  StreamBitrate bitrate_;

  struct Search {
    using Reply = std::variant<SubtitleSearch::Matches, SubtitleFile, SubtitleSearch::Error>;
    StreamView::Search view;
    SubtitleSearch::Matches matches;
    std::vector<size_t> order;
    std::unique_ptr<MovieTvJob<Reply>> job;
    std::optional<SubtitleFile> retained, trial;
    std::optional<StreamRequest> displacedBurn;
    bool verify = false;  // check the retained file again after an input replacement
    uint64_t nextId = 0;
  };
  std::unique_ptr<Search> search_;
  void initSearch();
  void searchChange(const StreamChange::Search& change, VideoPlayer& player);
  void searchResult(Search::Reply reply);
  void searchUpdate();
  void discardTrial(VideoPlayer& player, bool restore);
  void pollSearch(VideoPlayer& player, bool scrubbing);
  bool prepareSearch(PreparedStream& next);
  static bool burned(const PreparedStream& input);
  bool attaching() const { return pending_ && pending_->why == Pending::For::Subtitle; }
  void cancel();
  bool adapting() const { return pending_ && pending_->why == Pending::For::Adaptive; }
  void adapt(const VideoPlayer& player, const MovieTvServers& servers, double now, bool scrubbing);
  void publish(bool newChoices = false);
  void originalOnly(const VideoPlayer& player);
  void joinedPart(const VideoPlayer& player);
  Update reject(VideoPlayer& player, MovieTvError error, double now);
  Update adopt(VideoPlayer& player, PreparedStream& next);
};
