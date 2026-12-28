// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "decodes.h"
#include "gl_util.h"
#include "playback_failure.h"
#include "playback_state.h"
#include "player_sleep.h"
#include "download_edge.h"
#include "live_edge.h"
#include "seek_queue.h"
#include "spatial_output.h"
#include "stream_health.h"
#include "subtitle_picture.h"
#include "track_choices.h"
#include "video_format.h"
#include "video_export.h"
#include "video_texture.h"

#include <algorithm>
#include <cstdint>
#include <atomic>
#include <future>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

struct mpv_event;
struct mpv_event_property;
struct mpv_handle;
struct mpv_node;
struct mpv_render_context;
class DirectFrame;
class DirectVideo;
enum class VideoTransfer;
class MpvGlContext;

// Decodes media with libmpv and renders each new video frame, including
// mpv's OSD, with OpenGL into an image the Vulkan scene samples
// (VideoTexture). All methods must be called on the thread that owns the GL
// context.
class VideoPlayer {
 public:
  ~VideoPlayer();

  bool init(const std::string& hwdec, GlInterop& interop, const MpvGlContext& glContext,
            bool timing = false, bool decoderQueue = true);
  // Frame: mpv hands out decoded frames for the eyes to sample instead of
  // drawing them, where they allow it (docs/vulkan-renderer.md 11).
  void setDirectVideo(DirectVideo* direct);
  // Opens the request's file, from its start (mpv's start option: no
  // visible seek), else where mpv starts it; titled by its title, else by a
  // link's name. The rest of the request is the session's. A lead-in holds
  // sound and picture together from the first room frame.
  void load(const PlayerLoad& request, double leadIn = 0,
            std::optional<TrackChoices> choices = TrackChoices{});
  // The file's identity arrived after load(). An intervening user choice wins.
  void restoreTracks(TrackChoices choices);
  // Only explicit selections confirmed by the player since the last call.
  std::optional<TrackChoices> takeTrackChanges();
  // A decoder retry may have to wait for a release or a fresh source.
  // The token identifies the actual load only once it has started.
  uint64_t reopen(double start, bool afterFree = false);
  uint64_t retryToken() const { return postponed() || sleep_.deferred() ? 0 : file_.retryToken; }
  bool retryPending(uint64_t token) const;
  // Another source for the same video, keeping its place and pause.
  void switchSource(const StreamSource& next, const StreamPreview& preview);
  struct Refresh {
    enum class Reason { Wake, AfterUnload, AfterFree, MissedSeek, Part };
    uint64_t token;
    Reason reason;
    bool partEnded = false;  // confirmed EOF, not a seek across a boundary
  };
  // Read as often as needed. Only a matching replacement or failure
  // consumes the request. All times outside the input are title seconds.
  std::optional<Refresh> streamRefresh() const;
  double restartPosition() const;
  enum class Replace { Started, Wait, Stale };
  Replace replaceStream(const PlayerLoad& next, std::optional<uint64_t> refreshToken);
  void failRefresh(uint64_t token, PlaybackFailure failure);
  const InitialTracks* currentTracks() const;
  // Verify a prescribed selection after its picture lands. A later pick
  // on that axis supersedes the read just like a local selection.
  void verifyTrack(bool audio);
  void cancelTrack(bool audio);
  bool selectingTrack() const;
  const StreamSource& source() const { return file_.source; }
  bool renewable() const { return file_.renewable; }
  int backgroundBytes() const { return file_.backgroundBytes(); }
  bool flatPreview() const { return !file_.preview.path.empty(); }
  // Without a separate preview, only read a known direct file, never a playlist.
  bool canCheckPicture() const {
    return !renewable() || flatPreview() || !source().sound.empty() || source().requestBytes > 0;
  }
  // Whether a check of the picture may read the file now, beside playback:
  // the first picture and a seek go first.
  bool checkMayRead() const {
    if (firstFrame_ != FirstFrame::Shown || seeking()) return false;
    return renewable() ? playback_.bufferedForPreview() : playback_.buffered(3);
  }
  const std::string& checkPath(const std::string& file) const {
    if (!renewable()) return file;
    return flatPreview() ? file_.preview.path : path();
  }
  const std::string& path() const { return file_.source.path; }
  void roomShown();
  double leadInRemaining() const;
  bool showLoadingNotice() const;
  void skipLeadIn();
  // True once for each load() that delivered its first video frame:
  // a play, in the library's sense.
  bool takeOpened();
  // Whether mpv has said where the file of the last load() is (its
  // position) since it opened; playback().position is 0 until then.
  bool positionKnown() const { return loaded() && loaded()->positionKnown; }
  // The video stands still while hidden playback is held or the decoder
  // is closed. playback().paused keeps what it resumes to.
  bool asleep() const { return sleep_.holdsPause(); }
  // Stops playback and closes the file (e.g. before deleting it).
  void stop();
  // Pause, mute, volume, looping and track selection. While the video
  // sleeps, a pause changes what it wakes up with (PlayerSleep).
  void setPaused(bool paused);
  void togglePause();
  void toggleMute();
  void setMuted(bool muted);
  void setVolume(int volume);
  void setLoop(bool loop);
  void selectAudio(int64_t id);
  void selectSubtitle(int64_t id);  // 0 or less: none
  // A trial becomes the selection for retries only once the player
  // confirms the exact file. Attach only to an input without a burn.
  enum class SubtitlePick { Missing, Waiting, Selected, Failed };
  SubtitlePick pickSubtitle(const SubtitleFile& file, bool attach = false);
  void cancelSubtitlePick();
  void clearSubtitle();  // failed retained file, not a viewer's Off choice
  // Seeks never queue behind one still on its way: one asked for meanwhile
  // waits until the first frame of the last has arrived, merged with any
  // others asked for since, so a held stick keeps the picture changing. An
  // exact seek on its way is replaced at once (it is slow and unwanted now).
  // seekBy goes to the keyframe in its direction (fast); seekTo to the
  // keyframe before the time, or exactly to it (decoding up to it).
  void seekBy(double seconds);
  void seekTo(double seconds, bool exact);
  // At the end of the data, well before the video's: a partial download, or
  // a link that lost its connection. There can be more by now.
  bool endedEarly() const;
  // Play after an end or an interruption, before the ordinary pause toggle.
  bool canPlayAgain() const { return replay() != Replay::None; }
  bool playAgain();
  // A live stream's (OpenRequest::live) place in its cache: where seeks may
  // go, where its newest part is and how far behind it the picture is. Off
  // for anything else.
  const LiveEdge& live() const { return live_; }
  // A live stream to its newest part (LiveEdge::livePoint()), else, or once
  // it ended or failed, opened again, which starts there. False if no live stream is open, or its
  // load is on its way (it joins at the newest part, or is postponed).
  bool goToLive();
  // One frame on or back, then paused. Back decodes again from the keyframe
  // before, so it goes as an exact seek does: not while a seek is on its
  // way, and the next seek replaces it. Neither goes while a seek waits or
  // is on its way. False: nothing was sent.
  bool frameStep(bool back);
  // The A-B loop (playback().loopStart and loopEnd), a step on: its start
  // here, then its end here and looping between them, then off. Each file
  // opens without one. False: nothing was sent.
  bool cycleLoop();
  // Loads an external subtitle file and selects it.
  void addSubtitle(const std::string& path);
  // Whether mpv draws subtitles into the video frame. Picture subtitles
  // (Blu-ray, DVD, DVB) never are where mpv hands them out instead
  // (subtitlePicture()): the app draws them, whatever this says.
  void setSubtitlesInFrame(bool visible);
  bool pictureSubtitle() const { return pictureSubtitle_; }
  // The shape of one eye's picture as shown (width / height), which picture
  // subtitles are laid out on.
  void setSubtitleCanvas(float eyeAspect);
  // The picture subtitles showing, for the app to draw; none while mpv
  // draws them or no picture subtitle track is selected.
  const SubtitlePicture& subtitlePicture() const {
    return takesSubtitles() ? subtitles_.picture() : noSubtitlePicture();
  }
  // Size (1 = normal) and height (percent of the picture above the usual
  // place) of the subtitles mpv draws into the frame.
  void setSubtitleStyle(double scale, int raise);
  // ... raised further by this share of the frame's height, hidden below
  // the shown part (picture_bars.h): as far above its bottom edge as they
  // would be above the frame's. Not picture subtitles the app draws.
  void setSubtitleFloor(float hidden);
  // Picture adjustments, -100..100 each (0 = unchanged).
  void setPicture(int brightness, int contrast, int saturation);
  // mpv draws its image without those while a mask or key is read from it,
  // which they must not change; the eye shaders apply them then
  // (VideoDraw::readsFrame).
  void setPlainPicture(bool plain);
  // SDR video keeps its own values (as VR players show it) unless tvGamma:
  // then mpv converts it from a TV's gamma (BT.1886) to sRGB, darkening the
  // shadows. HDR is tone-mapped to sRGB either way.
  void setTvGamma(bool tvGamma);
  // Whether mpv's image is BT.1886 video converted to sRGB for TV gamma.
  bool tvGammaImage() const;
  // Interlaced video (TV recordings, many DVDs) without comb lines on what
  // moves: a picture for each field. Frames not marked interlaced stay as they are.
  void setDeinterlace(bool on);
  // What mpv applies to the image it draws (not to frames it hands out):
  // brightness and contrast (none while plain), and the transfer: kept,
  // BT.1886 drawn as sRGB (TV gamma), or another conversion.
  struct DrawnAdjust {
    enum class Transfer { Same, TvGamma, Other };
    int brightness = 0, contrast = 0;
    Transfer transfer = Transfer::Other;
  };
  DrawnAdjust drawnAdjust() const;
  // The scene samples the video through mipmaps (trilinear, the default) or
  // from its full-size level only (bilinear); they are
  // made for each new frame only while on.
  void setMipmaps(bool enabled);
  // A flat, mono movie can keep its decoded frame as mip level zero.
  void setFlatMovie(bool flat);
  // Without mipmaps, sharpening needs Q10C frames converted to P010.
  void setSharpened(bool sharpened);
  // A mask or key reads the running video's frames (SeeThrough::readsFrame):
  // the scene reads no HDR frames handed out (DirectVideo), so mpv draws HDR
  // video then, from its next frame.
  void setFrameRead(bool read);
  const PlaybackState& playback() const { return playback_; }
  // A seek can still be waiting for its first frame when playback stops.
  double resumePosition() const { return seeks_.destination(playback_.position); }
  void pollEvents();
  // Standalone session visibility, not focus. A short interruption keeps
  // playing. A longer one pauses in place until the session is visible.
  void updatePresentation(bool running, bool visible);

 private:
  // A stopped session releases the video decoder. Waking restores
  // the selected track, the saved position (its keyframe if it plays on)
  // and pause state. A paused or rewound live stream needs a seekable
  // source to restore its position; otherwise it rejoins at live.
  void setPresentationActive(bool active);

 public:
  // Renders the next frame if mpv has one ready: it is texture() from then
  // on, or with setPipelined() from the next showRendered() on. Its mipmaps
  // are made only while setMipmaps() is on.
  void render();
  // Pipelined, a new frame is shown from the next loop iteration on
  // (showRendered()), so the headset frame drawn meanwhile does not wait for
  // its decoding, conversion and mpv render on the GPU. The sound is delayed
  // by frameSeconds (one headset frame) to match.
  void setPipelined(bool enabled, double frameSeconds);
  // The sound plays this much earlier than the picture (later if negative),
  // on top of what pipelining delays it by.
  void setAudioOffset(int milliseconds);
  bool spatialAvailable() const { return spatial_.available(); }
  bool spatialActive() const { return spatial_.active(); }
  bool spatialUnsupportedTrack() const { return spatial_.unsupportedTrack(); }
  void setSpatialAudio(bool enabled) { spatial_.setEnabled(enabled); }
  SpatialScene& spatialScene() { return spatial_.scene(); }
  // Pipelined: the frame render() drew last is texture() from now on.
  void showRendered();
  // --timing: video submissions/drops, separate from the XR-loop frame rate.
  // Uses cached asynchronous mpv properties; never waits for the player core.
  void logTiming(bool controlsVisible, bool previewBusy, bool xrRendering, bool xrFocused);
  // What --timing counts, kept as running totals for the performance
  // readout while setCounting() is on (always with --timing).
  struct Counts {
    uint64_t newFrames = 0;  // new video frames rendered or handed out, not redraws or repeats
    int64_t voDrops = -1, decoderDrops = -1;  // mpv's for this file, -1 = not known yet
    uint64_t restarts = 0;   // files started and seeks sent: what was before is not this playback
    bool seek = false;       // ... the last of them was a seek
    std::string decoder = "unknown";  // mpv's hwdec-current: "no" for software
    std::string hwPixelFormat;  // the decoded format under a hardware one (PlaybackState::pixelFormat)
  };
  void setCounting(bool on);
  bool counting() const { return counting_; }
  const Counts& counts() const { return counts_; }
  // A seek is on its way or waiting.
  bool seeking() const;
  // The frame shown was handed out by mpv for the eyes to sample (direct),
  // not drawn by mpv.
  bool directFrame() const { return directCurrent_ != nullptr; }
  DirectFrame* directCurrent() const { return directCurrent_; }
  // Before GL reads glTexture(): acquires it for GL and makes its mipmaps
  // match the current frame, if they do not yet.
  bool prepareRead();
  // ... acquires it for GL alone, to be read at its full size (MaskProbe).
  bool prepareFullSizeRead();

  // True until the first picture can be shown. During a lead-in it may
  // already be in texture(); otherwise the texture can hold the last file.
  bool loading() const { return firstFrame_ != FirstFrame::Shown || (leadIn_ && !failed()); }
  bool failed() const { return failure_ != Failure::None; }
  // ... and why.
  PlaybackFailure failure() const { return failure_; }
  // A video that has shown a frame stands still for its data (mpv's
  // paused-for-cache), for longer than a moment: not while it loads, a
  // seek is on its way, it sleeps or wakes, is paused or at its end. Also a
  // partial download's seek past what has arrived (DownloadEdge), paused
  // or not: told from a seek that is only slow by time alone, as one that
  // has gone on for longer than a seek finding its data takes.
  bool waiting() const;
  // Native HLS in Automatic only, until the next load or stop.
  void watchDownload();
  double downloadKbps() const { return downloadKbps_.value_or(0); }
  // ... because the hardware decoder refused the video (on the Frame), at
  // refusedAt() seconds.
  bool decoderRefused() const { return failure_ == Failure::DecoderRefused; }
  double refusedAt() const { return refusedAt_; }
  bool gpuMemoryFailed() const { return failure_ == Failure::GpuMemory; }
  // Counts load() and stop(): which opening a failure belongs to.
  uint64_t loadCount() const { return loadRequest_; }
  // The headset's decoder takes AV1 (SteamOS 0.5.10 and later).
  bool hardwareAv1() const { return hardwareAv1_; }
  // The headset's decoder has the driver before SteamOS 0.5.10.
  bool outdatedDriver() const { return outdatedDriver_; }
  // What plays smoothly for ordinary streams (as Relay is told):
  // the Frame's decoder's codecs only; elsewhere all four.
  const Decodes& decodes() const { return decodes_; }
  // Whether width() and height() (and playback().views) are this file's,
  // not still the last one's while it opens.
  bool sized() const {
    return width_ > 0 && !path().empty() && !failed() && !std::holds_alternative<Idle>(opening_) &&
           (!loading() || videoSized());
  }
  // The latest picture render() made (with setPipelined(), shown from the
  // next showRendered() on): the frame mpv handed out, else the shared
  // image mpv drew it into, acquired for GL (GL's until GlInterop::publish()).
  // Neither when the frame handed out is no longer held.
  struct NewestPicture {
    DirectFrame* direct = nullptr;
    GLuint texture = 0;
  };
  NewestPicture newestPicture();
  // Whether frames are numbered (asked of mpv each render): only while
  // wanted (PictureBars, following). Turned on, the newest picture gets a
  // number of its own; off, nothing is counted.
  void setNumberingFrames(bool on);
  // Its number: the video frames rendered are counted, a redraw or repeat of
  // one keeping its number; 0 before the first.
  uint64_t newestFrame() const { return newestFrame_; }
  // The number of the video frame in texture() (as newestFrame()'s).
  uint64_t shownFrame() const { return shownFrame_; }
  // Seeks sent so far.
  uint64_t seekCount() const { return seeks_.count(); }
  // The current frame for the scene, nullptr before the first one.
  const Texture* texture();
  // Another number whenever texture() shows another picture: the next frame,
  // one drawn again, or none.
  uint64_t pictureVersion() const { return pictureVersion_; }
  // ... and for GL (depth estimation), after prepareRead(); 0 if none,
  // also for a frame mpv handed out (directCurrent()), which stays out of GL
  // (DirectDepth reads it).
  GLuint glTexture();
  int width() const { return width_; }
  int height() const { return height_; }
  // Keep format detection independent of how we store a stereo texture.
  int displayWidth() const { return displayWidth_; }
  int displayHeight() const { return displayHeight_; }
  // The video frame as decoded, before mpv turns it (`rotate` degrees) and
  // stretches it to its display aspect; zeros without a picture.
  struct DecodedSize {
    int width = 0, height = 0, rotate = 0;
  };
  DecodedSize decodedSize() const { return decoded_; }
  float aspect(const VideoFormat& format) const {
    if (fullStereo_ != StereoLayout::Mono && format.stereo == fullStereo_ &&
        format.projection == Projection::Flat && !isHalfPacked(format) && playback_.views == TwoViews::No)
      return static_cast<float>(decoded_.width) / decoded_.height;
    return displayHeight_ > 0 ? static_cast<float>(displayWidth_) / displayHeight_ : 16.0f / 9.0f;
  }
  bool shutdownRequested() const { return shutdown_; }

 private:
  // pollEvents(), in its order: the load's timeouts, one handler per mpv
  // event, then what waits for the events.
  void timeOutLoad();
  void onLogMessage(const mpv_event* ev, bool readingStream);
  void rememberStreamPosition();
  bool renewableRefused() const { return renewable() && failure_ == Failure::Refused; }
  void refuseStream();
  void onStartFile(const mpv_event* ev);
  void onFileLoaded();
  void onVideoReconfig();
  void onGetPropertyReply(const mpv_event* ev);
  void onPropertyChange(const mpv_event* ev);
  void onCountedProperty(const std::string& name, const mpv_event_property* prop);  // --timing, counts_
  void onPropertyValue(const std::string& name, const mpv_event_property* prop);
  void onPropertyGone(const std::string& name);
  void onEndFile(const mpv_event* ev);
  void onSetPropertyReply(const mpv_event* ev);
  void onCommandReply(const mpv_event* ev);
  void onPlaybackRestart();
  void runDeferred();
  void retryVideoTarget();
  void stopFailedPlayback();
  std::vector<Track> parseTracks(const mpv_node& list, bool observed = false);
  void subtitlePickReply(const mpv_event* ev);
  void selectInitialTracks();
  void addSidecarSubtitles();
  bool submitSubtitle(uint64_t reply, const char** cmd, std::shared_ptr<const void> backing = {});
  void resetTracks();
  void reload(const PlayerLoad& request);
  void loadMedia(const PlayerLoad& request, double leadIn);
  void updateTracks(std::vector<Track> tracks);
  void applyTrackChoices();
  bool waitingForTracks() const;
  void attachSubtitle(const std::string& path, bool restoring);
  struct Selection;
  void selectTrack(Selection& pick, int64_t id);
  bool confirmTrack(bool audio, const Track* selected, bool verify, TrackChoice& choice);
  bool selectionPending(uint64_t reply) const;
  void selectionReply(const mpv_event* ev);
  bool updateVideoSize(const mpv_node& params, bool preparing = false);
  void logPixelPath(int64_t displayW, int64_t displayH, int maxSize, int levels);
  void updateMipmaps(SharedImage* image);
  void applyTargetTrc();
  // Runs an mpv input command, e.g. "osd-msg cycle pause".
  void command(const char* cmd);
  void sendPicture();  // to mpv: picture_, or none with plainPicture_
  void releaseTarget();
  bool wantExport() const;
  bool directMipmaps() const;
  // Also take mpv's rendered text on a direct movie, so enabling a
  // subtitle track doesn't force the whole video through mpv's renderer.
  bool exportSubtitles() const;
  bool takesSubtitles() const { return exportSubtitles() && subtitles_.handled(); }
  void updateSubtitleVisibility();
  void updateSubtitlePos();
  // The parameter for a render call that draws, or nullptr: mpv is asked
  // only while the app draws the subtitles, and once after it so
  // that mpv draws subtitles itself again.
  subtitle_export* subtitleParam();
  // Paused, mpv draws only when asked: one more call for a new track or canvas.
  void redrawForSubtitles();
  // After that call: copies what changed.
  void subtitlesTaken();
  // Whether the decoder opened next writes 8-bit video compressed (Q08C) for
  // the eyes to sample, or linear for mpv to draw: told to mpv on a change,
  // so a setting never reopens the one playing.
  void updateCapture();
  void updateDisplaySync();
  void showDirect(DirectFrame* frame);
  // The picture just rendered gets the next number unless it shows the
  // frame before it again (newestPicture()).
  void numberPicture(bool newFrame);
  void dropDirect();
  int returnFrames();
  void giveBackFrames();
  // Sends a loadfile command; its reply names mpv's playlist entry for it.
  void loadFile(std::string url, std::string options);
  void requestSeek(const SeekQueue::SeekRequest& request);
  void sendSeek();       // the waiting request, if nothing holds it back
  bool videoReleaseComplete();
  void failVideoResume(const char* reason);
  void closeVideoForSleep(bool snapshot);
  void seekAfterSleep();
  enum class Replay { None, Start, Resume, Live };
  Replay replay() const;
  bool canGoToLive() const;
  // The live stream loaded again, which starts at its newest part.
  void reopenLive();
  void finishVideoResume();
  // Track languages from a Blu-ray disc image's playlist.
  void labelDiscTracks();
  void updateChapters();
  void updateTimedChapter();
  void setViews(const char* mode);

  mpv_handle* mpv_ = nullptr;
  SpatialOutput spatial_;
  mpv_render_context* render_ = nullptr;
  GlInterop* interop_ = nullptr;
  DirectVideo* direct_ = nullptr;
  video_export export_{};
  // Whether mpv takes releases without a render call: not asked yet, it does, it doesn't.
  enum class ReleaseAlone { Unasked, Taken, Refused };
  ReleaseAlone releaseAlone_ = ReleaseAlone::Unasked;
  // The frame shown and the next one, when mpv handed them out (else the
  // video_ slots have them).
  DirectFrame* directCurrent_ = nullptr;
  DirectFrame* directPending_ = nullptr;
  uint64_t pictureVersion_ = 0;
  // Video frames rendered (newestFrame()): the newest's, and the
  // number of the one shown.
  uint64_t framesRendered_ = 0, newestFrame_ = 0, shownFrame_ = 0;
  DecodedSize decoded_;
  bool numberingFrames_ = false;  // setNumberingFrames()
  bool exportRefused_ = false;  // this video's colour is not one the shaders reproduce
  bool compressedRefused_ = false;  // its frames cannot be sampled as the decoder wrote them (Q10C, Q08C)
  bool q08cCapture_ = false;        // mpv's hwdec-v4l2-q08c, as updateCapture() last set it
  VideoTexture video_;
  int width_ = 0;
  int height_ = 0;
  int displayWidth_ = 0, displayHeight_ = 0;
  StereoLayout fullStereo_ = StereoLayout::Mono;
  uint64_t sizeRequest_ = 0;
  uint64_t loadRequest_ = 0;
  PlaybackState playback_;
  PlayerLoad file_;
  bool curlRequestSize_ = false;
  bool baseViewRight_ = false;  // asked of mpv for this file (bdmv::mpvOptions())
  // Map menu choices back to the original file for a decoder retry.
  // External files have their own stream indices and can arrive in any order.
  struct TrackSource {
    int64_t id;
    bool audio;
    std::optional<int> index;
    std::optional<size_t> sidecar;  // in file_.tracks->external
  };
  std::vector<TrackSource> trackSources_;
  struct PickingSubtitle {
    uint64_t reply;
    std::optional<int64_t> id;  // absent until the add reply identifies the new track
    int64_t previous;
    size_t sidecar;
    double until;
    SubtitlePick state = SubtitlePick::Waiting;
  };
  std::optional<PickingSubtitle> pickingSubtitle_;
  // A choice made before the new file's ids arrive wins over its defaults.
  // Sending it earlier could change the previous file instead.
  struct BeforeTracks {
    std::optional<int64_t> audio;
    std::variant<std::monostate, int64_t, std::string> subtitle;  // unchanged, id (0: Off), file
  };
  std::optional<BeforeTracks> beforeTracks_;
  // Subtitles to add once the file is loaded: those beside it, or a Stash
  // scene's captions (in memory, titled by their file's name).
  std::future<std::vector<SubtitleFile>> sidecarSubtitles_;
  // One entry per accepted sub-add, even after cancellation or a new pick.
  struct SubtitleAdd {
    uint64_t reply;
    std::shared_ptr<const void> backing;  // hold the descriptor even if the next load replaces file_
  };
  std::vector<SubtitleAdd> subtitleAdds_;
  // One request per kind. Only its own tagged reply can advance it; an
  // observed track change (including mpv's defaults) never counts as a pick.
  struct Selection {
    enum class Stage { Initial, Queued, RestoreFile, AddFile, Select, Verify, Done };
    Stage stage = Stage::Initial;
    uint64_t reply = 0;
    int64_t id = 0;
    std::string file;
    bool attaching() const { return stage == Stage::RestoreFile || stage == Stage::AddFile; }
  };
  struct TrackSelection {
    std::optional<TrackChoices> remembered;
    TrackChoices changes;
    Selection audio, subtitle;
    std::vector<std::string> files;  // subtitles added by hand this load
    size_t sidecars = 0;  // outstanding sub-add replies
  } tracks_;
  uint64_t trackRequest_ = 0;
  bool hardwareAv1_ = false;  // hwdec-codecs includes AV1
  bool outdatedDriver_ = false;
  Decodes decodes_;
  StreamHealth remote_;  // a remote file's, or a media server's stream
  // Since when a dropped connection leaves nothing to watch (outOfReach()).
  std::optional<double> outOfReachSince_;  // seconds, steady clock
  // Why playback failed (a close timed out is withdrawn by onStartFile()).
  using Failure = PlaybackFailure;
  Failure failure_ = Failure::None;
  void fail(Failure why) { failure_ = std::max(failure_, why); }
  // The opening, or the video playing, failed: its first frame is waited
  // for no longer, and its opening is not told (takeOpened()).
  void failOpening(Failure why) {
    fail(why);
    firstFrame_ = FirstFrame::Shown;
    opened_ = false;
  }
  // A failure the log told of (the headset's decoder can't start the
  // video), made once the events are read (stopFailedPlayback()).
  std::optional<Failure> logFailure_;
  // What the log told of the network's or the server's answer while the
  // file opened (opening_ Started), for an error that ends its opening
  // (onEndFile(); a line after it raises the failure itself): Error, an
  // error that says no more, when it told nothing.
  Failure openingTold_ = Failure::Error;
  // The video image's GPU memory: enough; not enough, the size asked again
  // at gpuRetryAt_ (seconds, steady clock), once old images had time to
  // retire; asked again; still not enough: the open fails (stopFailedPlayback()).
  enum class GpuRetry { None, Scheduled, Asked, OutOfMemory };
  GpuRetry gpuRetry_ = GpuRetry::None;
  double gpuRetryAt_ = 0;
  // Where the video last was (from the last load()'s start), where the decoder refused it.
  double lastPosition_ = 0, refusedAt_ = 0;
  bool logReachedLoad_ = false;   // mpv's log has listed the last loaded file's tracks
  bool timedChapters_ = false;  // derive the current chapter from title time, not mpv's index
  std::vector<Chapter> mpvChapters_;  // as mpv last told them (chapter-list, chapter)
  int mpvChapter_ = -1;
  bool subtitlesInFrame_ = true;
  bool subtitlesVisible_ = true;  // mpv's sub-visibility, as last set
  bool subtitleSelected_ = false;  // includes a search result hidden from the ordinary track list
  bool pictureSubtitle_ = false;  // the selected subtitle track draws pictures
  bool subtitlesOut_ = false;     // mpv was last asked to take them out of the video
  bool subtitlesPassed_ = false;  // this render call passes subtitles_' parameter
  bool subtitlesTaken_ = false;   // takesSubtitles(), as last logged and given to sub-pos
  bool subtitlesUnhandledLogged_ = false;
  float subtitleCanvas_ = 16.0f / 9.0f;
  int subtitleRaise_ = 0;       // setSubtitleStyle()'s
  float subtitleFloor_ = 0.0f;  // setSubtitleFloor()'s
  double subtitlePos_ = -1;     // mpv's sub-pos, as last set
  SubtitleExport subtitles_;
  std::optional<double> cacheWaitSince_;  // seconds, steady clock: mpv paused for its cache
  std::optional<double> seekingSince_;    // the same: mpv seeks, asked to or by itself
  std::optional<double> downloadKbps_;
  // How far the file of the last load() got: nothing asked (stop()); the
  // load postponed while the slept decoder lets go (PlayerSleep) or the
  // last file's subtitle additions finish (Draining); loadfile
  // sent; mpv answered it (countedEntry_); started it; loaded it, and it
  // stays loaded while it plays. Times are seconds, steady clock.
  struct Idle {};
  struct Postponed {};
  struct Draining {
    double at;
    std::string url, options;
  };
  struct Sent {
    double at;
  };
  struct Answered {
    double sentAt;
  };
  struct Started {};
  // Loaded at `at`; since then its first decoded frame has reached the
  // render API (restarted), its video has been configured (sized, again
  // after the slept decoder opens: reopened()), and mpv has said where it
  // is (positionKnown()).
  struct Loaded {
    double at;
    bool restarted = false, sized = false, positionKnown = false;
    bool trackListPending = true;  // prefer this load's own reply to an observation
    bool atEnd = false;  // the input's end, possibly only a part boundary
    std::optional<uint64_t> endReply;
    // A live source must confirm both before we rely on seeking outside
    // the cache. mpv can report both true for a cache-only stream.
    bool seekable = false, partiallySeekable = true;
  };
  using Opening = std::variant<Idle, Postponed, Draining, Sent, Answered, Started, Loaded>;
  Opening opening_;
  // A file opened paused for a lead-in. playback_.paused is the user's
  // choice, applied once this load (not the previous file) reaches Loaded.
  struct LeadIn {
    enum class Phase { WaitingForRoom, Running };
    Phase phase;
    double since, seconds;
  };
  std::optional<LeadIn> leadIn_;
  const Loaded* loaded() const { return std::get_if<Loaded>(&opening_); }
  Loaded* loaded() { return std::get_if<Loaded>(&opening_); }
  bool videoRestarted() const { return loaded() && loaded()->restarted; }
  bool videoSized() const { return loaded() && loaded()->sized; }
  // The loadfile went, the file hasn't started: the last one is closing,
  // since it went.
  std::optional<double> unstartedSince() const;
  // Nothing asked, or the load postponed: what mpv tells is the last file's.
  // Postponed, as between a loadfile and its file loading, nothing of it is
  // known, and the commands that would reach the last file are refused.
  bool lastFileOnly() const {
    return std::holds_alternative<Idle>(opening_) || postponed() || std::holds_alternative<Draining>(opening_);
  }
  // Draining already owns file_, its retry token and any queued provider picks.
  bool postponed() const { return std::holds_alternative<Postponed>(opening_); }
  void forgetLastFile();
  // The new file's first frame: waited for (loading()); drawn, and shown from
  // the next showRendered() on; shown, or waited for no longer.
  enum class FirstFrame { Waiting, Rendered, Shown };
  FirstFrame firstFrame_ = FirstFrame::Shown;
  // Its first frame can be drawn, and is waited for.
  bool firstFrameReady() const { return videoRestarted() && videoSized() && !landing_ && !demand_; }
  bool firstFrameDue() const { return firstFrame_ != FirstFrame::Shown && firstFrameReady(); }
  // Another opening, at `stage`: its first frame waited for (none at Idle),
  // nothing of it opened yet, and nothing of the last one's failure, title,
  // views or read-ahead kept; at Idle and Postponed, nothing of the last
  // file at all (forgetLastFile()).
  void startOpening(Opening stage);
  // mpv started the file of the last load(), so the last one has closed: a
  // failure for its close timing out is withdrawn, and the first frame
  // waited for again.
  void fileStarted();
  // The slept decoder of the same file opened again: it stays loaded, from
  // when it loaded, and restarted; its size and first frame are waited for.
  void reopened();
  // mpv's playlist entry of the last load() until it opens, and
  // of the file started last: a file replaced before it started is not a new
  // play. Only events of that entry count for the load. mpv replies to
  // loadfile before it starts the new file, but the last file's end can come
  // before the reply: until then no file event counts.
  std::optional<int64_t> countedEntry_;
  std::optional<int64_t> startedEntry_;
  bool opened_ = false;
  bool current_ = false;  // the file of the last load() has opened
  bool framePending_ = false;
  bool pipelined_ = false;
  bool displaySync_ = false;  // asked mpv to count headset refreshes per picture
  double pipelineDelay_ = 0, audioOffset_ = 0;  // seconds: mpv's audio-delay is the first less the second
  bool mipmaps_ = true;
  bool flatMovie_ = false;
  bool sharpened_ = false;
  bool frameRead_ = false;
  bool keyedHdr_ = false;  // frameRead_ with HDR video: mpv draws it (wantExport())
  bool tvGamma_ = false;
  int picture_[3] = {0, 0, 0};  // brightness, contrast, saturation
  bool plainPicture_ = false;
  std::string sourceTrc_;            // the video's transfer, as mpv names it
  std::string targetTrc_ = "srgb";   // what mpv converts it to
  std::string sourcePrimaries_;      // ... and its primaries
  // How the eye shaders draw frames handed out (DirectVideo::setTransfer).
  VideoTransfer directTransfer() const;
  void updateKeyedHdr();
  bool shutdown_ = false;
  // Only the destination is retained here. The caller owns the worker
  // and any prepared input until replaceStream actually starts it.
  struct Demand {
    Refresh refresh;
    double position;
    uint64_t retryToken;
  };
  uint64_t nextToken_ = 0;
  std::optional<Demand> demand_;
  void requestStream(Refresh::Reason reason, double position, uint64_t retry = 0);
  bool needsPart(double position) const;
  bool providerInput() const { return file_.tracks || file_.part || file_.refreshOnWake; }
  double inputBegin() const { return file_.part ? file_.part->begin : 0; }
  double titleTime(double local) const;
  void observePosition(double local);
  void checkEnd(bool reached);
  void observeEnd(bool reached);
  void finishPart();
  bool repeat_ = false;
  bool sessionInputSeen_ = false;  // log messages can outlive their file

  // time-pos events can precede playback-restart, even on a missed seek.
  // Publish the position only after reading it back from that restart.
  struct Landing {
    enum class Stage { Starting, Seeking, Reading };
    Stage stage;
    double target;
    bool recovery;
    uint64_t reply = 0;
  };
  std::optional<Landing> landing_;
  void checkLanding();
  void landed(const mpv_event* ev);
  void missedLanding();
  PlayerSleep sleep_{export_};
  SeekQueue seeks_;
  bool seekTimedOut() const;
  // The reader of the video tries again meanwhile: a seek can take that long.
  bool readerRetries() const { return file_.segmentRetry || remote_.reconnecting; }
  bool outOfReach();
  DownloadEdge edge_;
  LiveEdge live_;  // mpv's demuxer-cache-state is observed while it is on
  bool timing_ = false;
  bool counting_ = false;        // --timing or the performance readout
  bool countsObserved_ = false;  // mpv's properties for counts_ are observed
  Counts counts_;
  struct VideoTiming {
    uint64_t file = 0;  // anonymous load number, not a path or library identity
    double since = 0;
    int frames = 0, redraws = 0, repeats = 0, unknown = 0;
    int direct = 0;  // of frames: handed straight to the eyes, not drawn by mpv
    int loops = 0, controls = 0, previews = 0, xrFrames = 0, xrFocused = 0;
    int64_t lastVoDrops = -1, lastDecoderDrops = -1;
    double avSync = std::numeric_limits<double>::quiet_NaN();
    double cacheSeconds = std::numeric_limits<double>::quiet_NaN();
    double speed = 1;
    int buffering = -1, seeking = -1;
  } timingState_;
};
