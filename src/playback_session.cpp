// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "playback_session.h"

#include "app_lock.h"
#include "bluray.h"
#include "controls.h"
#include "deletion.h"
#include "file_util.h"
#include "library.h"
#include "location.h"
#include "media_server.h"
#include "menu.h"
#include "menu_movietv_settings.h"
#include "movietv_servers.h"
#include "notices.h"
#include "offline.h"
#include "passthrough.h"
#include "photo_preloader.h"
#include "relay_link.h"
#include "remote.h"
#include "room_lights.h"
#include "running_video.h"
#include "script_player.h"
#include "seek_preview.h"
#include "settings.h"
#include "stash.h"
#include "stash_stream.h"
#include "stick_seek.h"
#include "stream_switch.h"
#include "strings.h"
#include "video_memory.h"
#include "video_player.h"
#include "vr_space.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <utility>

namespace {

// The time to ask for so that a video resumes at the keyframe before `point`.
double keyframeStart(const std::string& path, double point) {
  if (!isTransportStream(path) || isStream(path)) return point;
  // A title that plays both views goes back far enough by itself, which is
  // only known once its image has been read.
  const auto disc = bdmv::known(path);
  return disc && bdmv::playsStereo(*disc) ? point : point - kTransportStreamLead;
}

}  // namespace

PlaybackSession::PlaybackSession(VideoPlayer& player, Settings& settings, Library& library,
                                 VideoMemory& memory, Offline& offline,
                                 const std::unique_ptr<Stash>& stash, ScriptPlayer& scripts,
                                 RunningVideo& running, Menu& menu, Notices& notices,
                                 PhotoPreloader& photoPreloader, SeekPreview& seekPreview,
                                 Deletion& deletion, Passthrough& passthrough, StickSeek& stickSeek,
                                 GestureInput& gestureInput, GestureInput::Host& gestureHost,
                                 ControlInput& controlInput, MovieTvServers& movieTv,
                                 const AppLock& appLock)
    : player(player), settings(settings), library(library), memory(memory), offline(offline),
      stash(stash), scripts(scripts), running(running), menu(menu), notices(notices),
      photoPreloader(photoPreloader), seekPreview(seekPreview), deletion(deletion),
      passthrough(passthrough), stickSeek(stickSeek), gestureInput(gestureInput),
      gestureHost(gestureHost), controlInput(controlInput), movieTv(movieTv), appLock(appLock),
      skip_([this](TitleSegment::Kind kind) {
        if (kind == TitleSegment::Kind::Muted) return this->settings.twitchMuted;
        return stream_ ? this->movieTv.skipMode(stream_->server(), kind) : SkipMode::Floating;
      }),
      afterChosen(settings.afterVideo) {
  applyAfterVideo();
}

PlaybackSession::~PlaybackSession() = default;

void PlaybackSession::shutdown() {
  keepResume();
  neighbor.reset();
  skip_.reset();
  seekPreview.close();
  reporter_.shutdown();
  stream_.reset();
}

void PlaybackSession::updateFailureDialog(MenuPanels& panel, const FailureDialogFrame& frame) {
  const uint64_t opening = player.loadCount();
  if (!player.gpuMemoryFailed() || gpuMemoryDialogFor != opening) menu.closeGpuMemoryWarning();
  if (!player.gpuMemoryFailed() || gpuMemoryDialogFor == opening || !frame.canShow ||
      (panel.open && (menu.dialogOpen() || menu.textInputActive() || menu.dragging())) ||
      menu.setupRunning())
    return;
  if (!panel.open) {
    panel.open = true;
    menu.showMainPage();
    panel.placeInFrontOf(frame.headPos, frame.menuAt);
  }
  menu.showGpuMemoryWarning();
  gpuMemoryDialogFor = opening;
}

void PlaybackSession::say(std::string text) { notices.say(std::move(text), glfwGetTime()); }

void PlaybackSession::videoChanged() {
  skip_.reset();
  timeline_ = stream_ ? stream_->load().timeline : request_.timeline;
  if (timeline_ && timeline_->hasSponsorBlock()) timeline_ = sponsorTimeline(*timeline_, settings.sponsorBlock);
  gestureInput.cancel(gestureHost);  // a twist under way was the last video's
  gestureInput.hide();
  controlInput.dropFileTaps();  // ... and a press waiting to skip or stop it
  notices.videoChanged();
}

void PlaybackSession::startShuffle() {
  shuffleSeed = (static_cast<uint64_t>(seedSource()) << 32 | seedSource()) | 1;
  playStart = request_.path;
  playStartFile = folderFile();
  movieOrder = request_.movie ? request_.movie->occurrence : MovieTvOrder{};
  if (afterVideo() == AfterVideo::Shuffle) movieOrder.seed = shuffleSeed;
}

// mpv starts a repeated video over by itself; it never reaches its end. Not
// a partial download: the end of its data isn't its end.
// Nor a live stream: it has no end to start over from.
void PlaybackSession::applyAfterVideo() {
  player.setLoop(afterVideo() == AfterVideo::Repeat && !isPartialDownload(running.currentFile) && !live());
}

// Keeps where the running video is (none near either end), once mpv has
// said where it is: leaving it sooner keeps the position it had.
void PlaybackSession::saveResume() {
  // mpv forgets the position of a video that fails; the player keeps it.
  const bool failed = player.failed();
  if (!videoOpened || !request_.resume || (!failed && !player.positionKnown())) return;
  const PlaybackState& p = player.playback();
  const double point = resumePoint(failed ? player.restartPosition() : player.resumePosition(), p.duration);
  resumeSaveAt = glfwGetTime() + 60;
  // Its content is still to be checked, and may be a video left elsewhere:
  // its first seconds are no place to keep then.
  if (awaitingRecord && resumeAt < 0 && point < 0) return;
  // One that failed right after it opened doesn't lose its older place.
  if (resumeSaved == point || (failed && point < 0)) return;
  resumeSaved = point;
  // ... and a place that comes from the start guessed is only the video's
  // that was left there.
  const bool guessed = resumeWait == ResumeWait::AwaitingRecord && resumeAt >= 0;
  library.setResume(running.currentFile, point, guessed ? openingRecord : 0);
}

void PlaybackSession::keepResume() {
  if (stream_) stream_->saveTrackChanges(player, library, running.currentFile);
  saveResume();
  videoOpened = false;
}

std::optional<TrackChoices> PlaybackSession::savedTracks() const {
  auto own = library.trackChoices(running.currentFile);
  if (!own) return own;
  TrackChoices tracks = carriedTracks;
  tracks.merge(*own);
  return tracks;
}

void PlaybackSession::open(const OpenRequest& request, bool next) {
  if (appLock.hides(request)) {
    std::printf("Not opened: hidden by the app lock\n");
    return;
  }
  if (request.stream && !request.stream->provider.connected()) return;
  const std::string& requested = request.path;
  // A video downloaded to this device plays from its copy, however it was
  // chosen. Not for a link: what is behind it may have changed.
  std::string oshash = isLink(requested) ? std::string() : library.oshashOf(requested);
  if (oshash.empty() && stash && stash->catalog())
    if (const int scene = stashSceneAt(*stash->catalog(), requested); scene >= 0)
      oshash = stash->catalog()->scenes()[scene].oshash;
  // A scene streamed from Stash is its file's video. Not without the
  // server it was listed on.
  if (isStashScene(requested)) {
    if (!stashSceneId(requested) || oshash.empty()) {
      std::printf("Server scene not available\n");
      return;
    }
    library.locate(requested, oshash);
  }
  std::string copy = request.movie ? std::string() : offline.copyOf(requested, oshash);
  if (appLock.hides(copy)) copy.clear();  // the same video from a hidden source
  const std::string path = copy.empty() ? requested : copy;
  const double leadIn = roomLeadIn();
  neighbor.reset();
  nextPhoto = {};
  running.saveUnsaved();
  keepResume();  // as the outgoing video's own request asked
  if (next && !request.movie && !request_.movie && !isLink(requested) &&
      parentFolder(requested) == parentFolder(request_.path)) {
    carriedTracks = savedTracks().value_or(carriedTracks);
    for (auto* choice : {&carriedTracks.audio, &carriedTracks.subtitle})
      if (*choice) (*choice)->fromLastVideo = true, (*choice)->file.clear();
  } else {
    carriedTracks = {};
  }
  if (request.stream) movieTv.noteMarkers(*request.stream);
  if (request.movie) reporter_.open(request.movie->report, request.movie->checkpoint);
  else reporter_.stop();
  library.close(running.currentFile);
  request_ = request;
  streamRetry = Original{};
  stream_ = request_.stream ? std::make_unique<StreamSwitch>(*request_.stream) : nullptr;
  request_.stream.reset();
  if (!copy.empty() || !isLink(path)) request_.qualities.reset();
  deletion.dropDialog();
  running.currentFile = path;
  running.streamOshash = isStashScene(path) ? oshash : std::string();
  scripts.open(isPhotoFile(path) ? std::string() : path);
  running.format = guessVideoFormat(path, 0, 0);
  // Its settings from the library, else as kept before it (videos.conf),
  // which the library takes over. A file the library doesn't know yet may
  // be a moved one with settings of its own: they apply once it is found.
  running.video = VideoSettings{};
  const VideoRecord last = library.lastRecord(path);
  openingRecord = last.id;
  // A link's content is found as a file's is, after it starts playing. It
  // is its address until then, and without it: what is kept for that
  // applies now. Not a live stream's: what it shows changes as it plays,
  // and finding it would read the stream a second time. It keeps its
  // settings and track choices by its key, else its address.
  const bool live = request.live && isLink(path);
  if (!isPhotoFile(path) && !(live && !request.key)) library.open(path, request.key);
  awaitingRecord = library.awaited(path);
  const bool identityComing = awaitingRecord && !isLink(path);
  // A key never takes settings kept by an address.
  if (!library.settings(path, running.video) && !(request.key && isLink(path))) {
    VideoSettings legacy;
    if (memory.get(path, legacy)) {
      // Queue the fallback before user edits can create settings. A known
      // path must still resolve to the same identity before it can use it.
      library.carryOverSettings(path, legacy, identityComing ? openingRecord : 0);
      if (!openingRecord || !identityComing) running.video = legacy;
    }
  }
  resumeWait = awaitingRecord && settings.resume && request.resume && !request.start &&
                       !isPhotoFile(path)
                   ? ResumeWait::AwaitingRecord
                   : ResumeWait::None;
  resumeAt = -1;
  passthrough.videoChanged(isLink(path) || isPartialDownload(path));
  videoChanged();
  running.applyVideoSettings();
  player.setFlatMovie(running.format.flatMono());  // choose the capture before opening the decoder
  const StreamSource source =
      request_.qualities ? request_.qualities->choose(settings.streamHeight) : StreamSource{path};
  sourceFormat = source.format;
  restartFormat();
  // The quality limit keeps a VR video off its VR picture: say so, once.
  if (request_.audioFallback) say(notVrPicture() ? strings().flatWithSound : strings().qualityWithSound);
  else if (notVrPicture()) say(strings().flatAtThisQuality);
  stickSeek.cancel(StickSeek::Resume::No);
  if (isPhotoFile(path)) {
    // Photos are shown by photoPreloader, not mpv: decoded in the
    // background, the next one (after the last the first, as the slideshow
    // goes) ahead, so switching shows it at once.
    player.stop();
    seekPreview.close();
    photoPreloader.show(path);
    nextPhoto = mediaNeighbor(path, 1, true, {0, "", false, settings.showHiddenItems});
    photoSized = request.format.has_value();  // given one, its size changes nothing
  } else {
    photoPreloader.close();
    // A newly chosen video always plays, even if the last one was paused,
    // from where it was asked to start, else where it was left if the
    // library knows (streams start over), else where the player starts it.
    PlayerLoad load{source, request.title, request.start, live, false, request.hardwareOnly && copy.empty()};
    load.renewable = !live && copy.empty() && request.key && RelayLink::isYouTube(*request.key) && isLink(path);
    if (load.renewable && request_.qualities) load.preview = request_.qualities->preview;
    // A live stream starts at its newest part (OpenRequest::live).
    if (live) load.start.reset();
    if (!load.start && settings.resume && keepsPosition()) {
      // A file whose content is still to be checked starts where the path's
      // last one was left (pollRecord() puts it right if it is another).
      const VideoRecord r = awaitingRecord ? last : library.record(path);
      resumeAt = resumePoint(r.resumeSeconds, r.durationSeconds);
      if (resumeAt >= 0) {
        load.start = awaitingRecord ? keyframeStart(path, resumeAt) : resumeAt;
        load.fromKeyframe = awaitingRecord;  // as pollRecord()'s seek
      }
    }
    player.setPaused(false);
    applyAfterVideo();
    if (stream_) load = stream_->load();
    else load.timeline = request_.timeline;
    if (load.start.value_or(0) > 0) skip_.resuming();
    player.load(load, inCinema() ? leadIn : 0, !stream_ && !request.movie ? savedTracks() : TrackChoices{});
    previewInput(load);
    if (live) std::printf("Live stream\n");
    else if (request.start) std::printf("Starting at %s\n", clockTime(*load.start).c_str());
    else if (load.start) std::printf("Resuming at %s\n", clockTime(*load.start).c_str());
  }
  durationKept = false;
  nextSlideAt = glfwGetTime() + slideshowSeconds;  // each photo gets its full time
}

void PlaybackSession::previewInput(const PlayerLoad& load) {
  const bool stream = isStream(request_.movie ? load.source.path : running.currentFile);
  const auto& preview = load.preview.path.empty() ? load.source.path : load.preview.path;
  seekPreview.videoChanged(load.live ? std::string() : preview, stream,
                           load.part, load.refreshOnWake, request_.movie ? request_.movie->preview : nullptr, load.backgroundBytes());
}

void PlaybackSession::chooseStreamHeight(int lines) {
  const auto& choices = request_.qualities;
  if (!choices || !status().video) return;
  const auto& next = choices->choose(lines);
  if (lines && next.lines != lines) return;  // stale choice from another video
  if (settings.streamHeight != lines) {
    settings.streamHeight = lines;
    saveSettings(settings);
  }
  if (next.lines != player.source().lines || player.failed()) {
    if (std::holds_alternative<Renewing>(streamRetry)) streamRetry = Retried{glfwGetTime() + 60};
    else if (player.failed()) streamRetry = Original{};  // explicit retry
    switchStream(next);
  }
}

void PlaybackSession::switchStream(const StreamSource& next) {
  // Change only the player's input. The library, remotes and room still
  // have the same open.
  saveResume();  // the new input has no position to keep until it plays
  stickSeek.cancel(StickSeek::Resume::Yes);
  player.switchSource(next, request_.qualities->preview);
  if (!live()) seekPreview.videoChanged(player.checkPath(next.path), true, {}, false, {}, player.backgroundBytes());
  sourceFormat = next.format;
  restartFormat();
}

void PlaybackSession::restartFormat() {
  if (eyesLook == EyesLook::Running && player.renewable())
    eyesCheck.start({}, {}, VideoCheck::Kind::EyesAlike);  // cancel reads of the old address
  knownWidth = knownHeight = 0;  // re-detect the format once the size is known
  knownViews = TwoViews::No;
  guessed = {};
  eyesLook = EyesLook::None;
  formatDetected = false;
  // The user's choice for the video, back from a source that sets it aside.
  if (running.video.hasFormat && !notVrPicture()) running.format = running.video.format;
  // A format it was given applies at once, unless the user chose one.
  if (givenFormat()) {
    guessed = formatGuess(0, 0, TwoViews::No);
    applyGuess();
  }
}

void PlaybackSession::cancelPendingOpen() {
  skip_.hide();
  neighbor.reset();
  if (stream_) stream_->leave(player);
}

std::shared_ptr<const StreamView> PlaybackSession::streamView() const {
  return stream_ ? stream_->view() : nullptr;
}

bool PlaybackSession::streamPending() const {
  return stream_ && stream_->view()->pending.has_value();
}

bool PlaybackSession::skipReady(const PlaybackStatus& current) const {
  // A link's last section may need clipping to the actual recording.
  return current.video && !current.live && current.duration > 0 && !current.ended && !current.loading &&
         !current.seeking && !current.buffering && current.failure == PlaybackFailure::None && player.positionKnown() &&
         !player.asleep() && !stickSeek.active() && !stickSeek.held() && !menu.dragging() &&
         !(gestureInput.changing() && gestureInput.gesture().value == GestureValue::Scrub) &&
         !neighbor && !movieTv.opening() &&
         (!stream_ || (stream_->view()->playing && !streamPending() && stream_->connected()));
}

std::optional<SkipOffer> PlaybackSession::skipOffer() const {
  // An earlier command this frame may already have sought or changed inputs.
  auto offer = skip_.offer(player.playback().position);
  if (!offer || !skipReady(status())) return {};
  return offer;
}

void PlaybackSession::skipTo(double target) {
  resumeWait = ResumeWait::None;
  player.seekTo(target, true);
}

void PlaybackSession::changeSponsorBlock(const MenuCommand& c) {
  if (!commandInRange(c)) return;
  auto& prefs = settings.sponsorBlock;
  const auto before = prefs;
  if (c.type == MenuCommand::ToggleSponsorBlock) prefs.enabled = !prefs.enabled;
  else if (c.type == MenuCommand::ResetSponsorBlock) prefs.reset();
  else prefs.set(*sponsorCategoryNamed(c.path), static_cast<SponsorChoice>(c.option));
  if (prefs == before) return;
  saveSettings(settings);
  if (request_.timeline && request_.timeline->hasSponsorBlock()) {
    timeline_ = sponsorTimeline(*request_.timeline, prefs);
    skip_.seeked();  // the current position isn't a new automatic entry
  }
}

void PlaybackSession::pollStream(double now) {
  auto update = stream_->poll(player, movieTv, now, stickSeek.active() || stickSeek.held());
  if (auto* error = std::get_if<MovieTvError>(&update)) {
    say(movieTvErrorText(*error));
  } else if (std::holds_alternative<StreamSwitch::Started>(update)) {
    // A held seek still belongs to this title. Its release must be
    // allowed to land on the final target and restore the user's pause.
    previewInput(stream_->load());
    eyesLook = EyesLook::None;
  }
}

bool PlaybackSession::inCinema() const {
  return running.fixedScreen(true) && !running.video.passthrough && !passthrough.roomShown();
}

double PlaybackSession::roomLeadIn() const {
  const auto previous = status();
  if (!previous.video || previous.failure != PlaybackFailure::None || !inCinema()) return RoomLights::kLeadIn;
  if (previous.ended && (afterVideo() == AfterVideo::Stop || menuAtEnd)) return RoomLights::kLeadIn;
  // Changing films while the lights are down, or already going down.
  return player.leadInRemaining();
}

void PlaybackSession::close() {
  if (running.currentFile.empty()) return;
  reporter_.stop();
  deletion.dropDialog();
  running.saveUnsaved();
  keepResume();
  library.close(running.currentFile);
  if (eyesLook == EyesLook::Running && player.renewable())
    eyesCheck.start({}, {}, VideoCheck::Kind::EyesAlike);
  player.stop();
  stream_.reset();
  stickSeek.cancel(StickSeek::Resume::No);
  seekPreview.close();
  photoPreloader.close();
  running.currentFile.clear();
  request_ = {};
  running.video.take(VideoSettings{}, VideoSettings::kAudio);
  running.streamOshash.clear();
  // The scene as at start: the night sky (if on), not the last video's.
  running.format = VideoFormat{};
  guessed = {};
  sourceFormat.reset();
  streamRetry = Original{};
  eyesLook = EyesLook::None;
  scripts.open({});
  running.video.passthrough = false;
  running.video.opacity = 100;  // the empty scene isn't blended; the video keeps its saved value
  videoChanged();
  neighbor.reset();
  nextPhoto = {};
  awaitingRecord = false;
  resumeWait = ResumeWait::None;
}

void PlaybackSession::closeHidden() {
  cancelPendingOpen();
  OpenRequest playing = request_;  // its copy, if it plays from one
  playing.path = running.currentFile;
  if (appLock.hides(request_) || appLock.hides(playing)) close();
}

void PlaybackSession::rememberFormat() {
  // Not a VR video's VR picture: a choice made there would apply to the VR
  // picture too.
  if (notVrPicture()) return;
  running.video.hasFormat = true;
  running.video.format = running.format;
  running.storeVideo(VideoSettings::kFormat);
}

bool PlaybackSession::NeighborLookup::take(MovieTvPlayback::Neighbor& result) {
  if (auto* job = std::get_if<std::unique_ptr<Lookup>>(&found)) return (*job)->take(result);
  auto& file = std::get<std::future<std::string>>(found);
  if (file.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return false;
  if (auto path = file.get(); !path.empty()) result = OpenRequest{std::move(path)};
  return true;
}

const std::string& PlaybackSession::folderFile() const {
  // A file keeps its place in the chosen folder even when its download plays.
  if (!isStream(request_.path)) return request_.path;
  // A title from Offline plays under its server's name for it.
  if (stream_ && request_.movie && request_.movie->about->offlineOnly) return stream_->load().source.path;
  return running.currentFile;
}

bool PlaybackSession::canStep() const {
  return (request_.movie && request_.movie->neighbor) || !isLink(folderFile());
}

void PlaybackSession::step(int step, bool atEnd) {
  using For = NeighborLookup::For;
  if (!canStep()) {
    say(strings().jobs.notForStreams);
    return;
  }
  if (stream_) stream_->leave(player);
  // Previous or Next pressed while an end's step is under way: it is theirs.
  const bool replaced = neighbor && neighbor->why == For::End;
  if (replaced) neighbor->why = For::Step;
  if (running.currentFile.empty()) return;
  const bool continuing = neighbor && neighbor->why == For::Step && !replaced;
  const int steps = continuing ? neighbor->step + step : step;
  const double showAt = continuing ? neighbor->showAt : glfwGetTime() + 0.5;
  if (request_.movie && request_.movie->neighbor) {
    neighbor.reset();
    if (!steps) return;
    auto lookup = std::make_unique<NeighborLookup::Lookup>(
        [next = request_.movie->neighbor, steps, order = movieOrder](const auto& cancel) {
          return next(steps, cancel, order);
        });
    neighbor = NeighborLookup{atEnd ? For::End : For::Step, std::move(lookup), steps, player.counts().restarts, showAt};
    return;
  }
  const bool shuffle = afterVideo() == AfterVideo::Shuffle && !isPhotoFile(running.currentFile);
  // Opened from a list in the menu: through that list.
  std::string next;
  if (!menu.listNeighbor(request_.path, step, next,
                         {shuffle ? shuffleSeed : 0, playStart, atEnd, settings.showHiddenItems})) {
    neighbor = NeighborLookup{atEnd ? For::End : For::Step,
                              mediaNeighbor(folderFile(), steps, false,
                                            {shuffle ? shuffleSeed : 0, playStartFile, atEnd, settings.showHiddenItems}),
                              steps, player.counts().restarts, showAt};
    return;
  }
  if (!next.empty()) {
    open({next}, true);
  } else {
    std::printf("No %s video in this list\n", step > 0 ? "next" : "previous");
    if (atEnd) menuAtEnd = true;
    else say(step > 0 ? strings().jobs.lastVideo : strings().jobs.firstVideo);
  }
}

void PlaybackSession::openedByHand(const MenuCommand& c) {
  fromPinned = c.type == MenuCommand::OpenFile && c.value == 1;
  if (listShuffle != (c.option == 1)) {
    listShuffle = c.option == 1;
    applyAfterVideo();
  }
  startShuffle();
}

void PlaybackSession::chooseAfterVideo(const MenuCommand& c) {
  afterChosen = static_cast<AfterVideo>(std::clamp(static_cast<int>(c.value), 0, 3));
  // With no next video, Stop only ends Repeat: folders and lists play on as before.
  if (afterChosen == AfterVideo::Stop && !canStep()) afterChosen = settings.afterVideo;
  if (afterChosen == AfterVideo::Stop || afterChosen == AfterVideo::Next) {
    settings.afterVideo = afterChosen;
    saveSettings(settings);
  }
  listShuffle = false;
  applyAfterVideo();
  startShuffle();  // from the playing video
  if (neighbor && neighbor->why == NeighborLookup::For::End) {  // the new choice decides instead
    neighbor.reset();
    wasAtEnd = false;
  }
}

void PlaybackSession::setSlideshow(const MenuCommand& c) {
  slideshowSeconds = static_cast<int>(c.value);
  if (!slideshowSeconds && neighbor && neighbor->why == NeighborLookup::For::Slideshow)
    neighbor.reset();
  nextSlideAt = glfwGetTime() + slideshowSeconds;
}

void PlaybackSession::stepRating(int halves) {
  const JobStrings& said = strings().jobs;
  if (!recognised()) {
    say(isPartialDownload(running.currentFile) ? said.notForDownloads : said.notForStreams);
    return;
  }
  if (!library.available()) {
    say(said.ratingsLocked);
    return;
  }
  menu.stepRating(running.currentFile, halves);
  if (const float rating = library.record(running.currentFile).rating; rating > 0) {
    char stars[16];
    std::snprintf(stars, sizeof(stars), "%g", rating);
    std::string text(std::max(std::snprintf(nullptr, 0, said.rating, stars), 0), '\0');
    std::snprintf(text.data(), text.size() + 1, said.rating, stars);
    say(std::move(text));
  } else {
    say(said.notRated);
  }
}

void PlaybackSession::cycleLoop() {
  // A live stream has no fixed part to come back to.
  if (live()) {
    say(strings().jobs.notForLive);
    return;
  }
  const PlaybackState& p = player.playback();
  const std::optional<double> start = p.loopStart, end = p.loopEnd;
  if (!player.cycleLoop()) return;
  userSeeked();  // a late resume would jump away from the points
  const JobStrings& said = strings().jobs;
  const auto sayf = [&](const char* format, auto... args) {
    std::string text(std::max(std::snprintf(nullptr, 0, format, args...), 0), '\0');
    std::snprintf(text.data(), text.size() + 1, format, args...);
    say(std::move(text));
  };
  if (!start) {
    sayf(said.loopFrom, clockTime(p.position).c_str());
  } else if (!end) {
    // mpv loops between the two, whichever comes first.
    const double from = std::min(*start, p.position), to = std::max(*start, p.position);
    sayf(said.looping, clockTime(from).c_str(), clockTime(to).c_str());
  } else {
    say(said.loopOff);
  }
}

bool PlaybackSession::playAgain() {
  if (!player.playAgain()) return false;
  userSeeked();
  player.setPaused(false);
  return true;
}

bool PlaybackSession::handle(const MenuCommand& c) {
  switch (c.type) {
    case MenuCommand::TogglePause:
      if (!stickSeek.togglePause() && !playAgain()) player.togglePause();
      break;
    case MenuCommand::SetPaused:
      if (c.value != 0 || !playAgain()) player.setPaused(c.value != 0);
      break;
    case MenuCommand::FrameStep:
      // Not while the stick seeks (its release may play on).
      if (!stickSeek.held() && player.frameStep(c.value < 0)) userSeeked();
      break;
    case MenuCommand::StepRating: stepRating(c.value < 0 ? -1 : 1); break;
    case MenuCommand::CycleLoop: cycleLoop(); break;
    case MenuCommand::ToggleSponsorBlock:
    case MenuCommand::ResetSponsorBlock:
    case MenuCommand::SetSponsorBlock: changeSponsorBlock(c); break;
    case MenuCommand::Stop:
      close();
      menu.showPlayedFrom();
      break;
    case MenuCommand::Seek:
      userSeeked();
      player.seekBy(c.value);
      break;
    case MenuCommand::SkipSegment: {
      const auto current = status();
      if (!skipReady(current)) break;
      if (auto target = skip_.click(c.skipGeneration, current.position)) skipTo(*target);
      break;
    }
    case MenuCommand::SeekTo: {
      userSeeked();
      // Chapters, and short jumps along the seek bar, land exactly; a long
      // jump lands on the keyframe before the time: much faster (exact
      // seeks decode from it, up to seconds on the Frame), and closer than
      // a pointer on the bar can aim.
      constexpr double kExactJump = 30;  // seconds
      const bool fromBar = c.option == 1;
      player.seekTo(c.value, !fromBar || std::abs(c.value - player.playback().position) <= kExactJump);
      break;
    }
    case MenuCommand::GoToLive:
      // Watched live, as a new open would play it; nothing while its load
      // is on its way.
      if (live() && player.goToLive()) {
        userSeeked();
        player.setPaused(false);
      }
      break;
    case MenuCommand::PreviousVideo: step(-1); break;
    case MenuCommand::NextVideo: step(1); break;
    case MenuCommand::SetProjection:
      running.format.projection = static_cast<Projection>(static_cast<int>(c.value));
      rememberFormat();
      passthrough.resettle();
      printFormat(running.format, "manual");
      break;
    case MenuCommand::SetStereo:
      running.format.stereo = static_cast<StereoLayout>(static_cast<int>(c.value));
      rememberFormat();
      printFormat(running.format, "manual");
      break;
    case MenuCommand::SetPacking:
      running.format.packing = static_cast<Packing>(static_cast<int>(c.value));
      rememberFormat();
      printFormat(running.format, "manual");
      break;
    case MenuCommand::SetSlideshow: setSlideshow(c); break;
    case MenuCommand::SetAfterVideo: chooseAfterVideo(c); break;
    case MenuCommand::SetStreamHeight: chooseStreamHeight(static_cast<int>(c.value)); break;
    case MenuCommand::ChangeStream:
      if (stream_ && !neighbor && !movieTv.opening() && c.stream) stream_->change(*c.stream, movieTv, player);
      break;
    case MenuCommand::SelectAudio:
      player.selectAudio(static_cast<int64_t>(c.value));
      if (stream_) stream_->localTrack(player, true);
      break;
    case MenuCommand::SelectSubtitle:
      player.selectSubtitle(static_cast<int64_t>(c.value));
      if (stream_) stream_->localTrack(player, false);
      break;
    case MenuCommand::LoadSubtitle:
      player.addSubtitle(c.path);
      if (stream_) stream_->localTrack(player, false);
      break;
    case MenuCommand::RequestDelete:
      if (deletion.request(c, running.currentFile, running.streamOshash)) slideshowSeconds = 0;
      break;
    case MenuCommand::CancelDelete: deletion.cancel(running.currentFile); break;
    case MenuCommand::DeleteFile: deletion.confirm(c, running.currentFile); break;
    default: return false;
  }
  return true;
}

void PlaybackSession::retryStream(RelayLink& relay) {
  const auto& failed = player.source();
  const bool youtube = player.renewable();
  if (youtube && std::holds_alternative<Original>(streamRetry)) {
    if (auto reply = relay.refresh(*request_.key)) streamRetry = std::move(*reply);
    else streamRetry = Retried{glfwGetTime() + 60};
  }
  if (auto* waiting = std::get_if<Renewing>(&streamRetry)) {
    if (waiting->wait_for(std::chrono::seconds(0)) != std::future_status::ready) return;
    std::shared_ptr<const StreamQualities> fresh;
    try {
      fresh = waiting->get();
    } catch (const std::future_error&) {
      // Relay disconnected before it could reply.
    }
    streamRetry = Retried{glfwGetTime() + 60};
    if (fresh) {
      request_.qualities = fresh;
      const auto& next = fresh->choose(failed.lines);
      if (next.lines == failed.lines && next.format.has_value() == failed.format.has_value() &&
          (!next.format || (next.format->projection == failed.format->projection &&
                            next.format->stereo == failed.format->stereo))) {
        switchStream(next);
        return;
      }
    }
  }
  // Only a split pair can fall back to a source with sound included.
  if (failed.sound.empty()) return;
  for (const auto& source : request_.qualities->sources) {
    if (!source.sound.empty() || (settings.streamHeight && source.lines > settings.streamHeight)) continue;
    const bool losesVr = failed.vr() && !source.vr();
    const bool fromVr = !notVrPicture();
    const bool lower = source.lines < failed.lines;
    switchStream(source);
    if (youtube && losesVr) say(strings().flatWithSound);
    else if (youtube && lower) say(strings().qualityWithSound);
    else if (fromVr && notVrPicture()) say(strings().flatAtThisQuality);
    return;
  }
}

void PlaybackSession::pollFailure(bool locked, RelayLink& relay) {
  if (locked) return;  // nothing opens; the failure is still there after
  if (stream_) {
    if (!neighbor && !movieTv.opening()) stream_->failure(player);
    return;
  }
  if (player.failure() == PlaybackFailure::Refused &&
      (player.renewable() || (request_.qualities && !player.source().sound.empty()))) {
    retryStream(relay);
    return;
  }
  // A Stash scene's file on a server that doesn't play plays from Stash's
  // stream instead (once: the stream is no server's file), if that serves it.
  // Pinned plays only files and their downloads, even if the share went
  // away after listing. Leave the failure visible in that case.
  if (player.failed() && !fromPinned && !player.decoderRefused() && !player.gpuMemoryFailed() &&
      remote::isRemote(running.currentFile) && stash && stash->catalog() && !appLock.hides("stash"))
    if (const int i = stash->catalog()->sceneByPath(running.currentFile); i >= 0) {
      const StashScene& scene = stash->catalog()->scenes()[i];
      if (const std::string stream = stashStreamOf(scene, scene.oshash); !stream.empty()) {
        std::printf("Server failed: the scene plays from its media server's stream\n");
        const std::string listed = request_.path;
        OpenRequest fallback = request_;
        fallback.path = stream;
        const bool continuing = videoOpened && library.oshashOf(running.currentFile) == scene.oshash;
        if (continuing) fallback.start = player.restartPosition();
        open(fallback);
        videoOpened = continuing;
        request_.path = listed;
      }
    }
}

bool PlaybackSession::recognised() const {
  const std::string& f = running.currentFile;
  return (!isLink(f) && !isPartialDownload(f)) || !library.oshashOf(f).empty();
}

// Never a live stream's: what plays at a time of its clock isn't there
// again.
bool PlaybackSession::keepsPosition() const {
  return request_.resume && !live() && (recognised() || (request_.key && isLink(running.currentFile)));
}

bool PlaybackSession::live() const { return request_.live && isLink(running.currentFile); }

std::shared_ptr<const RelayAbout> PlaybackSession::relayAbout() const {
  return isLink(running.currentFile) ? request_.relayAbout : nullptr;
}

void PlaybackSession::countPlay(bool opened) {
  if (const auto* retry = std::get_if<Retried>(&streamRetry);
      retry && glfwGetTime() >= retry->rearmAt && status().moving)
    streamRetry = Original{};
  if (stream_ && opened) stream_->picture(player, movieTv);
  if (request_.movie || timeline_) {
    const auto current = status();
    if (request_.movie) {
      const auto refresh = player.streamRefresh();
      reporter_.update({current, opened, player.positionKnown(), opened && stream_ ? stream_->target() : nullptr,
                        refresh && refresh->partEnded});
      if (stream_ && current.ended && !current.seeking && !current.buffering) stream_->ended(player);
    }
    if (timeline_ && (!timeline_->segments.empty() || timeline_->offerHighlight) &&
        resumeWait == ResumeWait::None && skipReady(current)) {
      const auto& p = player.playback();
      const bool advancing = current.moving && !p.loopStart && !p.loopEnd && afterVideo() != AfterVideo::Repeat;
      if (auto target = skip_.update(*timeline_, {current.position, current.duration, advancing})) skipTo(*target);
    }
  }
  if (stream_) stream_->saveTrackChanges(player, library, running.currentFile);
  else if (auto changes = player.takeTrackChanges(); changes && !request_.movie) {
    library.rememberTracks(running.currentFile, *changes);
    carriedTracks.merge(*changes);  // the library may not have them before the next video
  }
  // A play counts each time a video file opens (a resumed one too;
  // pausing, looping, seeking, another quality and going on after a failure
  // don't). Photos and links kept by their
  // address don't; a link whose content is still to be found counts, and
  // its play goes to that content, or nowhere. A link with a key keeps where
  // it is left, not its plays (Library::open()). A live stream neither:
  // it keeps settings and track choices, and opening it again to go to
  // its newest part is no new play.
  if (opened && !videoOpened && !live() &&
      !running.currentFile.empty() && !isPhotoFile(running.currentFile) &&
      (recognised() || library.awaited(running.currentFile) || keepsPosition())) {
    library.recordPlay(running.currentFile);
    videoOpened = true;
    videoOpenedAt = glfwGetTime();
    resumeSaveAt = glfwGetTime() + 60;
    resumeSaved.reset();
  }
  // Every minute, where it is: kept even if VideoFrameVR is killed.
  if (videoOpened && glfwGetTime() >= resumeSaveAt) saveResume();
  if (videoOpened && !durationKept && player.playback().duration > 0) {
    durationKept = true;
    library.setDuration(running.currentFile, player.playback().duration);
  }
}

void PlaybackSession::recordArrived() {
  if (resumeWait == ResumeWait::AwaitingRecord) {
    const VideoRecord r = library.record(running.currentFile);
    const double point = resumePoint(r.resumeSeconds, r.durationSeconds);
    const bool guessedRight = resumeAt >= 0 && (!openingRecord || r.id == openingRecord);
    resumeWait = guessedRight || point == resumeAt ? ResumeWait::None : ResumeWait::Due;
    resumeAt = point;
  }
  VideoSettings kept;
  bool hasSettings = library.settings(running.currentFile, kept);
  if (!hasSettings && openingRecord == library.record(running.currentFile).id &&
      memory.get(running.currentFile, kept)) {
    library.carryOverSettings(running.currentFile, kept);
    hasSettings = true;
  }
  // The save timer may still hold user edits when identity arrives.
  // Restore the other fields without replacing those pending changes.
  if (hasSettings) kept.take(running.video, running.unsavedParts & ~VideoSettings::kScreen);
  if (hasSettings && kept != running.video) {
    // Without a format of its own, the file's is detected again.
    if (running.video.hasFormat && !kept.hasFormat) {
      knownWidth = -1;
      formatDetected = false;
    }
    running.video = kept;
    running.applyVideoSettings();
    // It may hold the format check's answer. A given format is known before the size.
    if (knownWidth > 0 || givenFormat()) applyGuess();
  }
}

void PlaybackSession::pollRecord(bool libraryChanged) {
  if (libraryChanged && awaitingRecord && !library.awaited(running.currentFile)) {
    awaitingRecord = false;
    if (!stream_ && !request_.movie && !isLink(running.currentFile)) {
      if (auto choices = savedTracks())
        player.restoreTracks(std::move(*choices));
    }
    // A link kept by its address after all has nothing to apply.
    if (recognised()) recordArrived();
    else resumeWait = ResumeWait::None;
  }
  if (!videoOpened) return;
  // Identity can arrive before mpv opens, or later. A user seek ends this
  // open's resume, and so do three seconds of playback from the beginning,
  // but not from another video's place.
  if (resumeWait == ResumeWait::AwaitingRecord && resumeAt < 0 && glfwGetTime() - videoOpenedAt >= 3)
    resumeWait = ResumeWait::None;
  // A start at the end was another video's place, whatever the record says.
  const bool atItsEnd = resumeWait == ResumeWait::AwaitingRecord && resumeAt >= 0 &&
                        resumePoint(resumeAt, player.playback().duration) < 0;
  if (atItsEnd) resumeAt = -1;
  else if (resumeWait == ResumeWait::Due) resumeWait = ResumeWait::None;
  else return;
  if (!settings.resume) return;
  // It goes to the keyframe before the point: an exact seek would decode
  // from there to the point first, seconds on the Frame at 8K.
  const double from = std::max(0.0, keyframeStart(running.currentFile, resumeAt));
  const bool paused = player.playback().paused && !player.playback().endReached;
  skip_.resuming();
  player.seekTo(from, false);
  if (!paused) player.setPaused(false);  // mpv pauses at the end
  std::printf("Resuming at %s\n", clockTime(from).c_str());
}

void PlaybackSession::pollNeighbor() {
  using For = NeighborLookup::For;
  MovieTvPlayback::Neighbor result;
  if (!neighbor->take(result)) return;
  const auto why = neighbor->why;
  const int step = neighbor->step;
  auto* next = std::get_if<std::optional<OpenRequest>>(&result);
  // Past those the app lock hides (a folder of downloads can have some), once
  // around at most.
  if (next && *next && appLock.hiding()) {
    if (appLock.hides(**next)) {
      const bool shuffle = afterVideo() == AfterVideo::Shuffle && !isPhotoFile(running.currentFile);
      neighbor->found = mediaNeighbor((*next)->path, step < 0 ? -1 : 1, why == For::Slideshow,
                                      {shuffle ? shuffleSeed : 0, playStartFile, why == For::End, settings.showHiddenItems});
      return;
    }
    if ((*next)->path == folderFile()) next->reset();
  }
  if (next && *next && !(*next)->movie) {
    // A downloaded title opens with its own place, tracks and settings.
    if (const auto* copy = offline.movieAt((*next)->path)) {
      neighbor->found = movieTv.openCopy(copy->play());
      return;
    }
  }
  neighbor.reset();
  if (next && *next) {
    open(**next, why != For::Slideshow);
  } else {
    if (auto* error = std::get_if<MovieTvError>(&result))
      say(movieTvErrorText(*error));
    else if (why != For::Slideshow) {
      if (!request_.movie) std::printf("No %s video in this folder\n", step > 0 ? "next" : "previous");
      if (why == For::Step) say(step > 0 ? strings().jobs.lastVideo : strings().jobs.firstVideo);
    }
    if (why == For::End) menuAtEnd = true;
  }
  nextSlideAt = glfwGetTime() + slideshowSeconds;
}

void PlaybackSession::poll(bool locked) {
  if (stream_ && !stream_->connected()) {
    close();
    return;
  }
  // The detected projection or an environment change can unmount the screen.
  if (player.leadInRemaining() > 0 && !inCinema()) player.skipLeadIn();
  const double now = glfwGetTime();
  pollFormatCheck();
  if (nextPhoto.valid() &&
      nextPhoto.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    photoPreloader.preload(nextPhoto.get());
  using For = NeighborLookup::For;
  // Sought back from the end, or seeking since: it doesn't go on.
  if (neighbor && neighbor->why == For::End &&
      (!player.playback().endReached || stickSeek.active() ||
       player.counts().restarts != neighbor->restarts))
    neighbor.reset();
  // Locked: nothing opens. What would waits, and the end isn't taken yet
  // (wasAtEnd): it steps on once unlocked.
  if (locked) {
    if (stream_) cancelPendingOpen();
    return;
  }
  if (!startFile.empty() && (!isStashScene(startFile) || (stash && stash->catalog()))) {
    open({startFile});
    startShuffle();
    fromPinned = false;
    startFile.clear();
  }
  if (neighbor) pollNeighbor();
  if (stream_ && !neighbor && !movieTv.opening()) pollStream(now);
  // mpv keeps a video that reached its end paused on its last frame. Play
  // the next video and Shuffle go on from there; with no next one, as for
  // Stop, the menu opens.
  // Not a video that is leaving its end, or that a guessed start put there
  // (pollRecord()).
  const bool atEnd = player.playback().endReached && !player.seeking() &&
                     (videoOpened || resumeWait == ResumeWait::None) && !running.currentFile.empty() &&
                     !isPhotoFile(running.currentFile);
  if (atEnd != wasAtEnd) {
    // Not at the end of a partial download's data: the rest may still come.
    if (atEnd && !movieTv.opening() && !neighbor && playsAnother(afterVideo()) &&
        !isPartialDownload(running.currentFile))
      step(1, true);
    else
      menuAtEnd = atEnd;
  }
  wasAtEnd = atEnd;
  // Slideshow: the next photo in the folder, after the last one the first.
  if (slideshowSeconds > 0 && isPhotoFile(running.currentFile) &&
      glfwGetTime() >= nextSlideAt && !neighbor) {
    neighbor = NeighborLookup{For::Slideshow,
                              mediaNeighbor(running.currentFile, 1, true, {0, "", false, settings.showHiddenItems}),
                              1, 0};
  }
}

void PlaybackSession::pollFormatCheck() {
  // Collected first: a check started below would drop it.
  if (VideoCheck::Result checked; eyesCheck.result(checked)) {
    const bool current = checked.path == (stream_ ? stream_->load().source.path : player.checkPath(running.currentFile));
    // A link no longer open may have been kept under a key or its content,
    // which its address no longer leads to: its answer goes, and the check
    // runs again when it next opens.
    if (const auto* eyes = std::get_if<VideoCheck::Eyes>(&checked.answer);
        eyes && (current || !isLink(checked.path))) {
      VideoSettings result;
      result.formatCheckVersion = VideoSettings::kFormatCheckVersion;
      result.eyesAlike = eyes->alike;
      library.setSettings(current ? running.currentFile : checked.path, result, VideoSettings::kFormatCheck);
      if (current) {
        running.video.take(result, VideoSettings::kFormatCheck);
        applyGuess();
      }
    }
    if (current) eyesLook = EyesLook::Over;
  }
  // None of a live stream: the check would open it a second time.
  if (eyesLook == EyesLook::None && live()) eyesLook = EyesLook::Over;
  if (eyesLook == EyesLook::None && formatToCheck() && player.checkMayRead()) {
    eyesLook = EyesLook::Running;
    eyesCheck.start(stream_ ? stream_->load().source.path : player.checkPath(running.currentFile), guessed.format,
                    VideoCheck::Kind::EyesAlike, player.backgroundBytes());
  }
}

std::optional<VideoFormat> PlaybackSession::givenFormat() const {
  return sourceFormat ? sourceFormat : request_.format;
}

bool PlaybackSession::notVrPicture() const {
  if (sourceFormat) return sourceFormat->projection == Projection::Flat;
  return request_.qualities && request_.qualities->anyVr();
}

// The precedence: the user's choice for the video (applyGuess()), then the
// format the source or the open was given, then detection.
FormatGuess PlaybackSession::formatGuess(int width, int height, TwoViews views) const {
  if (const auto given = givenFormat()) return {*given, false};
  return guessFormat(running.currentFile, width, height, views);
}

void PlaybackSession::detectFormat() {
  // Re-guess the format once the real frame size is known.
  // And once mpv says how it decodes a 3D Blu-ray video's two views. Not
  // from the last file's while the next one opens.
  const TwoViews views = player.playback().views;
  if (player.sized() &&
      (player.displayWidth() != knownWidth || player.displayHeight() != knownHeight || views != knownViews)) {
    knownWidth = player.displayWidth();
    knownHeight = player.displayHeight();
    knownViews = views;
    guessed = formatGuess(knownWidth, knownHeight, views);
    applyGuess();
  }
}

bool PlaybackSession::flatVideo() const {
  return knownWidth > 0 && status().video && running.format.projection == Projection::Flat;
}

void PlaybackSession::applyGuess() {
  // Beside a VR video's VR picture, its others are what they were given or
  // detected as, whatever was chosen for the video.
  if (running.video.hasFormat && !notVrPicture()) return;
  const bool unconfirmed = guessed.bySize && player.renewable() && !running.video.formatCheckVersion;
  const VideoFormat format = unconfirmed ? VideoFormat{} : running.video.opened(guessed);
  if (!formatDetected || format.projection != running.format.projection ||
      format.stereo != running.format.stereo || format.packing != running.format.packing)
    printFormat(format, givenFormat() ? "given" : "detected");
  running.format = format;
  formatDetected = true;
}

bool PlaybackSession::formatToCheck() const {
  return (!stream_ || !stream_->load().refreshOnWake) && settled() && !running.video.hasFormat && guessed.bySize && player.canCheckPicture() &&
         running.video.formatCheckVersion < VideoSettings::kFormatCheckVersion &&
         !isPhotoFile(running.currentFile) && !isPartialDownload(running.currentFile);
}

bool PlaybackSession::formatPending() const {
  return eyesLook != EyesLook::Over && formatToCheck();
}

void PlaybackSession::photoShown(int photoWidth, int photoHeight, const VideoFormat& detected) {
  if (!photoSized) {
    photoSized = true;
    std::printf("Photo size: %dx%d\n", photoWidth, photoHeight);
    if (!running.video.hasFormat) {
      running.format = detected;
      printFormat(running.format, "detected");
    }
  }
}

PlaybackStatus PlaybackSession::status() const {
  const PlaybackState& p = player.playback();
  const bool open = !running.currentFile.empty(), photo = isPhotoFile(running.currentFile);
  const bool video = open && !photo;
  const bool known = video && player.positionKnown();
  const bool ended = known && p.endReached;
  const bool playing = video && !p.paused && !player.asleep() && !ended && !player.loading() && !player.failed();
  // A photo's are its own: the player was stopped for it.
  bool loading = player.loading();
  PlaybackFailure failure = player.failure();
  if (std::holds_alternative<Renewing>(streamRetry)) {
    loading = true;
    failure = PlaybackFailure::None;
  }
  if (photo) {
    const PhotoPreloader::State shown = photoPreloader.state();
    loading = shown == PhotoPreloader::State::Loading;
    failure = shown == PhotoPreloader::State::Failed ? PlaybackFailure::Error : PlaybackFailure::None;
  }
  static const std::string none;
  const bool live = video && this->live();
  const bool interrupted = video && stream_ && failure == PlaybackFailure::Unreachable;
  const std::string& asked = request_.path.empty() ? running.currentFile : request_.path;
  return {running.currentFile, request_.path, request_.reportPath.empty() ? asked : request_.reportPath,
          open && request_.key ? request_.key->id : none, open && request_.key ? request_.key->issuer : none,
          open ? request_.tag : none, open, photo,
          video, interrupted ? player.restartPosition() : known ? p.position : 0,
          interrupted ? stream_->load().titleDuration : known ? p.duration : 0, p.paused, ended, loading, failure,
          player.seeking(), playing, playing && !player.seeking(), video && !loading && player.waiting(),
          live, live && player.live().atLive(),
          live && known ? player.live().behind() : std::nullopt};
}

std::string PlaybackSession::title() const {
  const std::string& file = running.currentFile;
  if (file.empty()) return {};
  if (!request_.title.empty()) return request_.title;
  if (!isPhotoFile(file)) return player.playback().title;
  return isLink(file) ? linkTitle(file) : std::filesystem::path(file).filename().string();
}

LoadingNotice PlaybackSession::loadingNotice(decoder_holders::Busy decoder) const {
  using N = LoadingNotice;
  using decoder_holders::Busy;
  const std::string& file = running.currentFile;
  // A photo's is its own: the player was stopped for it.
  if (isPhotoFile(file))
    return photoPreloader.state() == PhotoPreloader::State::Failed ? N::PhotoFailed : N::Loading;
  if (decoder == Busy::Freeing) return N::FreeingDecoder;
  if (streamPending()) return N::Loading;
  if (player.waiting()) return isPartialDownload(file) ? N::WaitingForDownload : N::Buffering;
  // While the decoder's holders are found, it isn't a failure yet.
  if (!player.failed() || decoder == Busy::Checking || std::holds_alternative<Renewing>(streamRetry)) return N::Loading;
  if (player.gpuMemoryFailed()) return N::NoGpuMemory;
  if (bdmv::isEncrypted(file)) return N::DiscEncrypted;
  if (decoder != Busy::No) return N::DecoderBusy;
  if (isPartialDownload(file)) return N::PartialDownloadFailed;
  switch (player.failure()) {
    case PlaybackFailure::Unreachable: return N::Unreachable;
    case PlaybackFailure::Refused: return N::Refused;
    case PlaybackFailure::NotVideo: return live() ? N::StreamEnded : N::NotVideo;
    default: return N::PlaybackFailed;
  }
}

bool loadingNoticeWarns(LoadingNotice notice) {
  switch (notice) {
    case LoadingNotice::Loading: case LoadingNotice::FreeingDecoder:
    case LoadingNotice::WaitingForDownload: case LoadingNotice::Buffering:
      return false;
    case LoadingNotice::PhotoFailed: case LoadingNotice::NoGpuMemory:
    case LoadingNotice::DiscEncrypted: case LoadingNotice::DecoderBusy:
    case LoadingNotice::PartialDownloadFailed: case LoadingNotice::Unreachable:
    case LoadingNotice::Refused: case LoadingNotice::NotVideo: case LoadingNotice::StreamEnded:
    case LoadingNotice::PlaybackFailed:
      return true;
  }
  return true;
}

const char* loadingNoticeText(LoadingNotice notice) {
  const Strings& t = strings();
  switch (notice) {
    case LoadingNotice::Loading: return t.loading;
    case LoadingNotice::FreeingDecoder: return t.decoderBusy.freeing;
    case LoadingNotice::WaitingForDownload: return t.waitingDownload;
    case LoadingNotice::Buffering: return t.buffering;
    case LoadingNotice::PhotoFailed: return t.photoFailed;
    case LoadingNotice::NoGpuMemory: return t.gpuMemoryWarningTitle;
    case LoadingNotice::DiscEncrypted: return t.discEncrypted;
    case LoadingNotice::DecoderBusy: return t.decoderBusy.busy;
    case LoadingNotice::PartialDownloadFailed: return t.partialFailed;
    case LoadingNotice::Unreachable: return t.serverUnreachable;
    case LoadingNotice::Refused: return t.serverRefused;
    case LoadingNotice::NotVideo: return t.notVideo;
    case LoadingNotice::StreamEnded: return t.liveEnded;
    case LoadingNotice::PlaybackFailed: return t.playbackFailed;
  }
  return t.playbackFailed;
}

void PlaybackSession::fill(MenuView& view) const {
  view.streaming = isLink(running.currentFile) || isPartialDownload(running.currentFile);
  view.recordless = !recognised();
  view.live = live();
  view.streamQualities = running.currentFile.empty() ? nullptr : request_.qualities;
  view.stream = streamView();
  view.movieAbout = request_.movie && !running.currentFile.empty() ? request_.movie->about : nullptr;
  view.timeline = timeline_;
  view.skip = skipOffer();
  view.streamHeight = player.source().lines;
  view.streamBest = !settings.streamHeight;
  view.relayAbout = relayAbout();
  // The player forgets both when a server stays away.
  if (const PlaybackStatus now = status(); now.failure == PlaybackFailure::Unreachable) {
    view.playback.position = now.position;
    view.playback.duration = now.duration;
  }
  view.liveBand = {};
  if (view.live) {
    // A bar over a few seconds isn't one to aim along.
    constexpr double kBarShown = 30;  // seconds
    const LiveEdge& edge = player.live();
    const PlaybackState& p = player.playback();
    LiveBand& band = view.liveBand;
    band.ended = status().ended;
    band.offer = !band.ended && !edge.atLive();
    // It ends where a seek forward stops, the newest part. Watched live, at
    // the head: the newest part comes a segment at a time, and the head
    // would step back at each.
    if (const auto span = edge.span(); span && span->end - span->start >= kBarShown) {
      const double end = band.offer ? edge.clamp(span->end, p.position).value_or(span->end)
                                    : std::clamp(p.position, span->start, span->end);
      if (end > span->start) {
        band.start = span->start;
        band.end = end;
      }
    }
    if (band.offer) band.behind = edge.behind();
  }
  // A scene from Stash's stream only through Stash (docs/alpha/delete-file.md).
  // A scene played from its server: only through a server that deletes.
  view.deletable = running.currentFile.empty() || view.streaming ? MenuView::Deletable::No
                   : !isStashScene(running.currentFile)         ? MenuView::Deletable::Yes
                   : !mediaServer(settings.stash.kind).abilities().deleteFiles
                       ? MenuView::Deletable::No
                   : !settings.stash.writeBack              ? MenuView::Deletable::NeedsSendToStash
                   : offline.stashDown()                    ? MenuView::Deletable::StashDown
                                                            : MenuView::Deletable::Yes;
  view.slideshowSeconds = slideshowSeconds;
  view.canStep = canStep();
  view.afterVideo = afterVideo();
}
