#pragma once

#include "after_video.h"
#include "decoder_holders.h"
#include "gesture_input.h"
#include "video_check.h"
#include "video_format.h"

#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <random>
#include <string>

class Deletion;
class Library;
class Menu;
class Notices;
class Offline;
class Passthrough;
class PhotoPreloader;
class RunningVideo;
class ScriptPlayer;
class SeekPreview;
class Stash;
class StickSeek;
class VideoMemory;
class VideoPlayer;
struct MenuCommand;
struct MenuPanels;
struct MenuView;
struct Settings;

// What is open and how it is going (PlaybackSession::status()).
struct PlaybackStatus {
  const std::string& file;  // what plays, empty if nothing
  // While something is open: what it was opened as, before a downloaded
  // copy or a media server's stream took its place.
  const std::string& asked;
  bool open;      // something is
  bool photo;     // ... a photo
  bool video;     // ... a video
  // Seconds, this file's: 0 from the moment it is asked to open until it
  // has played (the player's are the last one's till then). A video
  // asleep keeps its own.
  double position, duration;
  // `paused`: what it plays on to, kept while the decoder sleeps. `ended`:
  // this file's, as position. `loading`, `failed`: a photo's own, not the
  // player's.
  bool paused, ended, loading, failed, seeking;
  // A video that goes on, once any seek lands: not paused, asleep
  // (the session hidden), at its end, loading or failed.
  bool playing;
  // ... and goes on now: not seeking either.
  bool moving;
};

// What the notice in place of the picture says while a file opens, or why
// it doesn't play (PlaybackSession::loadingNotice()).
enum class LoadingNotice {
  Loading,
  FreeingDecoder,  // the Frame's decoder, from Steam (decoder_holders.h)
  WaitingForDownload,
  Buffering,
  // Why it doesn't play: shown with a warning.
  PhotoFailed,
  NoGpuMemory,
  DiscEncrypted,
  DecoderBusy,
  PartialDownloadFailed,
  PlaybackFailed,
};
bool loadingNoticeWarns(LoadingNotice notice);
const char* loadingNoticeText(LoadingNotice notice);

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
                  ControlInput& controlInput);

  int slideshowSeconds = 0;  // photos: show the next one after this long; 0 = off
  // At the end of a video, the menu opens on the list it was opened from.
  bool menuAtEnd = false;

  // What the command line gave: opened by poll() once the app isn't
  // locked, a Stash scene once Stash's catalog is there too.
  void start(const std::string& file) { startFile = file; }
  // Opens a video with what is remembered about it. A video given
  // `startAt` (seconds, 0 or more) starts there, and is not resumed where it
  // was left.
  void open(const std::string& requested, double startAt = -1);
  // ... chosen in the menu (MenuCommand::OpenFile, OpenFileAt), after open().
  void openedByHand(const MenuCommand& c);
  // Closes the running video or photo and leaves the scene empty, keeping
  // where it was left as switching to another would.
  void close();
  // `atEnd`: a video's end going on with the next one, not Previous or Next.
  void step(int step, bool atEnd = false);
  // Stores the current format for this video (after the user chose it).
  void rememberFormat();
  AfterVideo afterVideo() const { return listShuffle ? AfterVideo::Shuffle : afterChosen; }
  // The menu's SetAfterVideo and SetSlideshow.
  void chooseAfterVideo(const MenuCommand& c);
  void setSlideshow(const MenuCommand& c);
  // A seek of the user's: this open's resume no longer applies.
  void userSeeked() { resumeWait = ResumeWait::None; }
  void keepResume();
  // The command, if it is one of these; false for any other.
  bool handle(const MenuCommand& c);

  // Each frame, in this order, with the app's own work between them.
  // `locked` (the app lock's): nothing opens. A failed scene's stream, the
  // command line's file, the next video or photo and the slideshow wait,
  // and happen once it is unlocked.
  void pollFailure(bool locked);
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
  // A photo's pixels are there (photoWidth x photoHeight).
  void photoShown(int photoWidth, int photoHeight);
  void fill(MenuView& view) const;
  // Worked out when asked: a command earlier in the frame may have opened
  // or closed a file.
  PlaybackStatus status() const;
  // While it opens or doesn't play; `decoder`: why the decoder refused the
  // video (DecoderRescue::busy()).
  LoadingNotice loadingNotice(decoder_holders::Busy decoder) const;
  // What plays has a record of its own: a file, a server's scene, or a
  // link recognised by its content. Resume, plays and rating need one; any
  // other link, and a partial download, is kept by its address, with its
  // settings alone.
  bool recognised() const;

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

  void say(std::string text);
  // The open video's rating up or down a half star (MenuCommand::StepRating),
  // and what it is now said.
  void stepRating(int halves);
  // The A-B loop a step on (MenuCommand::CycleLoop), and what it does said.
  void cycleLoop();
  // Another video, or none: what the last one had going on ends.
  void videoChanged();
  bool inCinema() const;
  double roomLeadIn() const;
  void startShuffle();
  void applyAfterVideo();
  void saveResume();
  // The playing video's record is known now: what it remembers applies,
  // but for the parts the user is changing (RunningVideo::unsavedParts).
  void recordArrived();
  // The format guessed (or what the check made of it), unless one was chosen by hand.
  void applyGuess();
  // The format check of the open video, a moment after it settles; its
  // answer is kept for the video it looked at, whatever plays by then.
  void pollFormatCheck();

  double nextSlideAt = 0;    // glfwGetTime() when it does
  bool photoSized = false;  // the current photo's size is known (its format guessed)
  bool wasAtEnd = false;
  int knownWidth = 0, knownHeight = 0;
  TwoViews knownViews = TwoViews::No;
  FormatGuess guessed;  // from knownWidth x knownHeight
  VideoCheck eyesCheck;
  // The format check of the open video (VideoCheck::Kind::EyesAlike): waiting for its start
  // time, running on the worker, or over for this opening (answered or not).
  enum class EyesLook { None, Waiting, Running, Over };
  EyesLook eyesLook = EyesLook::None;
  double eyesLookAt = 0;  // glfwGetTime() it starts
  bool formatDetected = false;  // for this file: logged once, then as it changes
  std::string startFile;  // start()'s, until it opens
  // The playing file's content record is still being found: its settings
  // apply when it is (they are newer than any videos.conf has).
  bool awaitingRecord = false;
  int64_t openingRecord = 0;
  // This open's resume, when the record that says where comes after it:
  // waited for, then due at resumeAt once the video opens (videoOpened),
  // unless the user seeked or it played on meanwhile.
  enum class ResumeWait { None, AwaitingRecord, Due };
  ResumeWait resumeWait = ResumeWait::None;
  double resumeAt = 0;
  double videoOpenedAt = 0;
  std::future<std::string> nextPhoto;
  // The folder's next or previous file looked for (mediaNeighbor): for
  // Previous or Next, its steps adding up while it looks; for a video's end
  // going on, where none opens the menu and seeking back from the end, or
  // since (the player's seeks sent then: `restarts`), drops it; or for the
  // slideshow's next photo, after the last the first.
  struct NeighborLookup {
    enum class For { Step, End, Slideshow } why;
    std::future<std::string> found;
    int step = 0;
    uint64_t restarts = 0;
  };
  std::optional<NeighborLookup> neighbor;
  // What the playing video was opened as, before a copy or Stash's stream
  // took its place: Previous and Next go on from there through a list.
  std::string openedAs;
  double openedAt = -1;  // ... and the start it was given (open()'s startAt)
  // What happens when a video ends: the setting, or Repeat or Shuffle once
  // chosen in this run. Stash's Shuffle play makes it Shuffle until a video
  // is opened by hand or it is chosen again. Shuffle goes round a list once
  // from the video opened by hand (as it was opened, and its file), in a
  // new order each time it starts.
  AfterVideo afterChosen;
  bool listShuffle = false;
  bool fromPinned = false;  // follows the playing list, even after browsing elsewhere
  std::string playStart, playStartFile;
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
