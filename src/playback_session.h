// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "after_video.h"
#include "decoder_holders.h"
#include "gesture_input.h"
#include "open_request.h"
#include "movietv_job.h"
#include "movietv_playback.h"
#include "playback_failure.h"
#include "segment_skip.h"
#include "track_choices.h"
#include "video_check.h"
#include "video_format.h"

#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <variant>

class AppLock;
class Deletion;
class Library;
class Menu;
class MovieTvServers;
class Notices;
class Offline;
class Passthrough;
class PhotoPreloader;
class RelayLink;
class RunningVideo;
class ScriptPlayer;
class SeekPreview;
class Stash;
class StickSeek;
class StreamSwitch;
class VideoMemory;
class VideoPlayer;
struct MenuCommand;
struct MenuPanels;
struct MenuView;
struct Settings;
struct StreamView;

// What is open and how it is going (PlaybackSession::status()).
struct PlaybackStatus {
  const std::string& file;  // what plays, empty if nothing
  // While something is open: what it was opened as, before a downloaded
  // copy or a media server's stream took its place.
  const std::string& asked;
  const std::string& reportPath;  // the name to use in network status reports
  // ... the id of the key it was opened with, who named it, and its
  // request's tag (OpenRequest); empty if none. Its title is
  // PlaybackSession::title().
  const std::string& key;
  const std::string& keyIssuer;
  const std::string& tag;
  bool open;      // something is
  bool photo;     // ... a photo
  bool video;     // ... a video
  // Seconds, this file's: 0 from the moment it is asked to open until it
  // has played (the player's are the last one's till then). A video
  // asleep keeps its own.
  double position, duration;
  // `paused`: what it plays on to, kept while the decoder sleeps. `ended`:
  // this file's, as position. `loading`, `failure`: a photo's own, not the
  // player's (Error when it can't be shown).
  bool paused, ended, loading;
  PlaybackFailure failure;
  bool seeking;
  // A video that goes on, once any seek lands: not paused, asleep
  // (the session hidden), at its end, loading or failed.
  bool playing;
  // ... and goes on now: not seeking either.
  bool moving;
  // A video that has shown its first picture waits for data
  // (VideoPlayer::waiting()); `moving` stays as it was.
  bool buffering;
  // A live stream (OpenRequest::live): its duration is 0; whether it plays
  // at live (LiveEdge::atLive()), and the estimate of how many seconds
  // behind it plays, while that can be made (LiveEdge::behind()).
  bool live;
  bool atLive;
  std::optional<double> behindLive;
};

// What plays: opening and closing videos and photos, Previous and Next
// through a folder or a list, what happens at a video's end, the slideshow,
// resuming, play counts, the record a file or a link is kept under arriving
// (Library::awaited()), and its format found from its size. Main thread only.
class PlaybackSession {
 public:
  PlaybackSession(VideoPlayer& player, Settings& settings, Library& library, VideoMemory& memory,
                  Offline& offline, const std::unique_ptr<Stash>& stash, ScriptPlayer& scripts,
                  RunningVideo& running, Menu& menu, Notices& notices, PhotoPreloader& photoPreloader,
                  SeekPreview& seekPreview, Deletion& deletion, Passthrough& passthrough,
                  StickSeek& stickSeek, GestureInput& gestureInput, GestureInput::Host& gestureHost,
                  ControlInput& controlInput, MovieTvServers& movieTv, const AppLock& appLock);
  ~PlaybackSession();

  int slideshowSeconds = 0;  // photos: show the next one after this long; 0 = off
  // At the end of a video, the menu opens on the list it was opened from.
  bool menuAtEnd = false;

  // What the command line gave: opened by poll() once the app isn't
  // locked, a Stash scene once Stash's catalog is there too.
  void start(const std::string& file) { startFile = file; }
  // Opens a video as asked, with what is remembered about it; nothing if the
  // app lock hides it. A video given a start starts there, and is not
  // resumed where it was left.
  // `next`: by going on from the last one, not chosen by hand.
  void open(const OpenRequest& request, bool next = false);
  // ... chosen in the menu (MenuCommand::OpenFile, OpenFileAt), after open().
  void openedByHand(const MenuCommand& c);
  // Closes the running video or photo and leaves the scene empty, keeping
  // where it was left as switching to another would.
  void close();
  void closeHidden();  // ... if the app lock hides it now, and whatever was about to open
  // `atEnd`: a video's end going on with the next one, not Previous or Next.
  void step(int step, bool atEnd = false);
  bool showStepLoading(double now) const {
    return neighbor && neighbor->why == NeighborLookup::For::Step && now >= neighbor->showAt;
  }
  // A new card press wins over a pending step or stream switch.
  void cancelPendingOpen();
  std::shared_ptr<const StreamView> streamView() const;
  bool streamPending() const;
  // Current prompt or playback bar action. Accept it with SkipSegment
  // and this generation, so a late press can't take a different offer.
  std::optional<SkipOffer> skipOffer() const;
  void shutdown();
  // Stores the current format for this video (after the user chose it).
  void rememberFormat();
  bool canStep() const;  // Previous and Next have a folder or list to go through
  AfterVideo afterVideo() const {
    const AfterVideo chosen = listShuffle ? AfterVideo::Shuffle : afterChosen;
    return playsAnother(chosen) && !canStep() ? AfterVideo::Stop : chosen;
  }
  // The menu's SetAfterVideo and SetSlideshow.
  void chooseAfterVideo(const MenuCommand& c);
  void setSlideshow(const MenuCommand& c);
  // A seek of the user's cancels resume and can revisit a skipped segment.
  void userSeeked() {
    resumeWait = ResumeWait::None;
    skip_.seeked();
  }
  void keepResume();
  // The command, if it is one of these; false for any other.
  bool handle(const MenuCommand& c);

  // Each frame, in this order, with the app's own work between them.
  // `locked` (the app lock's): nothing opens. A failed scene's stream, the
  // command line's file, the next video or photo and the slideshow wait,
  // and happen once it is unlocked.
  void pollFailure(bool locked, RelayLink& relay);
  // Once per failed open, without covering another dialog or first-run setup.
  struct FailureDialogFrame {
    bool canShow;
    const Vec3& headPos;
    const Mat4& menuAt;
  };
  void updateFailureDialog(MenuPanels& panel, const FailureDialogFrame& frame);
  void countPlay(bool opened);
  void pollRecord(bool libraryChanged);
  void poll(bool locked);
  void detectFormat();
  // The current picture can be displayed before its library record arrives.
  bool flatVideo() const;
  // The video's size (so its format) and its settings are known.
  bool settled() const { return knownWidth > 0 && !awaitingRecord; }
  // Whether the format check is to compare the eyes of a format guessed from
  // the video's size alone, not chosen by hand and not checked yet. Not for a
  // download still coming (its later keyframes aren't there yet).
  bool formatToCheck() const;
  // ... and its check of this opening hasn't ended: the format may still
  // turn flat.
  bool formatPending() const;
  // A photo's pixels are there (photoWidth x photoHeight), with the format
  // detected for it (photoFormat()).
  void photoShown(int photoWidth, int photoHeight, const VideoFormat& detected);
  void fill(MenuView& view) const;
  // Worked out when asked: a command earlier in the frame may have opened
  // or closed a file.
  PlaybackStatus status() const;
  // What is open is called: the title it was opened with, else a video's
  // as the player has it (empty until known), a photo's link or file name.
  std::string title() const;
  // While it opens or doesn't play; `decoder`: why the decoder refused the
  // video (DecoderRescue::busy()).
  LoadingNotice loadingNotice(decoder_holders::Busy decoder) const;
  // What plays has a record of its own: a file, a server's scene, or a
  // link recognised by its content. Plays and rating need one, and resume
  // one or a key (keepsPosition()); any other link, and a partial download,
  // is kept by its address, with its settings alone.
  bool recognised() const;
  // What is open is a live stream (OpenRequest::live).
  bool live() const;
  std::shared_ptr<const RelayAbout> relayAbout() const;

 private:
  VideoPlayer& player;
  Settings& settings;
  Library& library;
  VideoMemory& memory;
  Offline& offline;
  const std::unique_ptr<Stash>& stash;
  ScriptPlayer& scripts;
  RunningVideo& running;
  Menu& menu;
  Notices& notices;
  PhotoPreloader& photoPreloader;
  SeekPreview& seekPreview;
  Deletion& deletion;
  Passthrough& passthrough;
  StickSeek& stickSeek;
  GestureInput& gestureInput;
  GestureInput::Host& gestureHost;
  ControlInput& controlInput;
  MovieTvServers& movieTv;
  const AppLock& appLock;

  void say(std::string text);
  // The open video's rating up or down a half star (MenuCommand::StepRating),
  // and what it is now said.
  void stepRating(int halves);
  // The A-B loop a step on (MenuCommand::CycleLoop), and what it does said.
  void cycleLoop();
  bool playAgain();
  void chooseStreamHeight(int lines);
  void switchStream(const StreamSource& next);
  void retryStream(RelayLink& relay);
  void pollStream(double now);
  void previewInput(const PlayerLoad& load);
  bool skipReady(const PlaybackStatus& current) const;
  void skipTo(double target);
  void changeSponsorBlock(const MenuCommand& c);
  // Another video, or none: what the last one had going on ends.
  void videoChanged();
  bool inCinema() const;
  double roomLeadIn() const;
  void startShuffle();
  void applyAfterVideo();
  void saveResume();
  // The track choices kept for the playing file, over those carriedTracks
  // gives it. None while its content is still to be checked.
  std::optional<TrackChoices> savedTracks() const;
  // The playing video's record is known now: what it remembers applies,
  // but for the parts the user is changing (RunningVideo::unsavedParts).
  void recordArrived();
  // The format guessed (or what the check made of it), unless one was
  // chosen by hand (notVrPicture() sets that aside).
  void applyGuess();
  // The format worked out again for a new open or source: the user's
  // choice, else a given one at once, else detection once the size is known.
  void restartFormat();
  // What the format is guessed as, below what the user chose for the video
  // (applyGuess() keeps that): the one the source or the open was given
  // (givenFormat()), else what the file's name and its size (0 x 0: not
  // known yet) say. A given one is no guess by size, so the format check
  // leaves it alone.
  FormatGuess formatGuess(int width, int height, TwoViews views) const;
  std::optional<VideoFormat> givenFormat() const;  // the source's, else the open's
  // The source isn't the VR picture of a video that has one: its sender
  // marks it flat, or leaves it unmarked beside sources marked VR (a
  // playlist YouTube makes flat or a stretched sphere). The user's choice
  // for the video doesn't apply to it, and none is kept from it.
  bool notVrPicture() const;
  // The open's position is resumed and kept: asked to be, and the video has
  // a record of its own or its link a key.
  bool keepsPosition() const;
  // The format check of the open video, once it has settled and its first
  // picture shows; its answer is kept for the video it looked at, whatever
  // plays by then.
  void pollFormatCheck();

  double nextSlideAt = 0;    // glfwGetTime() when it does
  bool photoSized = false;  // the current photo's size is known (its format detected)
  bool wasAtEnd = false;
  int knownWidth = 0, knownHeight = 0;
  TwoViews knownViews = TwoViews::No;
  FormatGuess guessed;  // formatGuess(knownWidth, knownHeight)
  std::optional<VideoFormat> sourceFormat;  // of the source this open plays (StreamSource::format)
  // One automatic renewal, re-armed by playback after a minute.
  struct Original {};
  using Renewing = std::future<std::shared_ptr<const StreamQualities>>;
  struct Retried { double rearmAt; };
  std::variant<Original, Renewing, Retried> streamRetry;
  VideoCheck eyesCheck;
  // The format check of the open video (VideoCheck::Kind::EyesAlike): not started,
  // running on the worker, or over for this opening (answered or not).
  enum class EyesLook { None, Running, Over };
  EyesLook eyesLook = EyesLook::None;
  bool formatDetected = false;  // for this file: logged once, then as it changes
  std::string startFile;  // start()'s, until it opens
  // The playing file's content record is still being found: its settings
  // apply when it is (they are newer than any videos.conf has).
  bool awaitingRecord = false;
  int64_t openingRecord = 0;
  // This open's resume, when the record that says where comes after it: it
  // starts at resumeAt, a guess by the path's last record (openingRecord).
  // Should it be another video, a seek to its own place (resumeAt again) is
  // due once it opens (videoOpened), unless the user seeked meanwhile or it
  // played on from the beginning.
  enum class ResumeWait { None, AwaitingRecord, Due };
  ResumeWait resumeWait = ResumeWait::None;
  double resumeAt = -1;  // -1: from the beginning
  double videoOpenedAt = 0;
  std::future<std::string> nextPhoto;
  // Looking up an adjacent file or episode: for
  // Previous or Next, its steps adding up while it looks; for a video's end
  // going on, where none opens the menu and seeking back from the end, or
  // since (the player's seeks sent then: `restarts`), drops it; or for the
  // slideshow's next photo, after the last the first.
  struct NeighborLookup {
    enum class For { Step, End, Slideshow } why;
    using Lookup = MovieTvJob<MovieTvPlayback::Neighbor>;
    std::variant<std::future<std::string>, std::unique_ptr<Lookup>> found;
    int step = 0;
    uint64_t restarts = 0;
    double showAt = 0;  // Manual steps share one delay while they add up.
    bool take(MovieTvPlayback::Neighbor& result);
  };
  std::optional<NeighborLookup> neighbor;
  const std::string& folderFile() const;  // the file whose folder Previous and Next go through
  void pollNeighbor();
  // How the playing video was asked for, with what it was opened as before
  // a copy or Stash's stream took its place: Previous and Next go on from
  // there through a list.
  OpenRequest request_;
  // The audio and subtitles chosen in the videos before this one in its
  // folder, gone through with Previous, Next or Play the next video. They
  // apply where this one has none of its own, and aren't saved for it.
  // Those chosen in this one since are added, for the next.
  TrackChoices carriedTracks;
  std::unique_ptr<StreamSwitch> stream_;
  PlaybackReporter reporter_;
  std::shared_ptr<const TitleTimeline> timeline_;  // this watch, with current display and skip preferences
  SegmentSkip skip_;
  // What happens when a video ends: the setting, or Repeat or Shuffle once
  // chosen in this run. Stash's Shuffle play makes it Shuffle until a video
  // is opened by hand or it is chosen again. Shuffle goes round a list once
  // from the video opened by hand (as it was opened, and its file), in a
  // new order each time it starts.
  AfterVideo afterChosen;
  bool listShuffle = false;
  bool fromPinned = false;  // follows the playing list, even after browsing elsewhere
  std::string playStart, playStartFile;
  MovieTvOrder movieOrder;
  std::random_device seedSource;
  uint64_t shuffleSeed = 0;
  // The playing video file was opened (its play counted): where it stops is
  // kept when it is left (and every minute meanwhile), and its duration
  // once known.
  bool videoOpened = false, durationKept = false;
  uint64_t gpuMemoryDialogFor = 0;
  double resumeSaveAt = 0;  // glfwGetTime() to keep the position next
  std::optional<double> resumeSaved;  // ... and the one kept last
};
