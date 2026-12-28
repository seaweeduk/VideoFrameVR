// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_loop.h"

#include "app_lock.h"
#include "autofocus.h"
#include "button_jobs.h"
#include "chat_tablet.h"
#include "command_inbox.h"
#include "control_socket.h"
#include "controller_pass.h"
#include "controller_state.h"
#include "controls.h"
#include "decoder_rescue.h"
#include "deletion.h"
#include "relay_link.h"
#include "movietv_servers.h"
#include "menu_movietv_settings.h"
#include "deo_remote.h"
#include "direct_depth.h"
#include "direct_video.h"
#include "eye_targets.h"
#include "file_util.h"
#include "floor_centre.h"
#include "focus_settings.h"
#include "foveation.h"
#include "frame_reuse.h"
#include "frame_timer.h"
#include "gl_interop.h"
#include "gpu_context.h"
#include "haptics.h"
#include "library.h"
#include "library_index.h"
#include "menu.h"
#include "menu_command.h"
#include "menu_depth.h"
#include "mirror_window.h"
#include "notices.h"
#include "offline.h"
#include "options.h"
#include "paired_controllers.h"
#include "panel_fades.h"
#include "passthrough.h"
#include "picture_bars.h"
#include "performance_readout.h"
#include "photo_preloader.h"
#include "picture_drag.h"
#include "platform.h"
#include "playback_session.h"
#include "quality.h"
#include "recentering.h"
#include "room_asset.h"
#include "removable_drives.h"
#include "room_seats.h"
#include "running_video.h"
#include "scene_renderer.h"
#include "script_player.h"
#include "seek_preview.h"
#include "settings.h"
#include "sound.h"
#include "stash.h"
#include "stick_seek.h"
#include "subtitles.h"
#include "thumbnailer.h"
#include "uploader.h"
#include "user_presence.h"
#include "video_memory.h"
#include "video_player.h"
#include "vr_space.h"
#include "xr_context.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

FrameLoop::FrameLoop(const Parts& parts)
    : Parts(parts), timer(opts.timing), resolutionCycleAt(glfwGetTime() + opts.resolutionCycleSeconds) {}

bool FrameLoop::runFrame() {
  timer.start();
  if (!poll()) return false;

  if (!xr.isRunning()) {
    seekPreview.hide();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return true;
  }

  if (!startFrame()) return false;
  choosePicture();
  if (shouldRender) {
    trackHead();
    const JobInput& jobs = readControllers();
    const ControllerState& input = jobs.state;
    runJobs(jobs);
    handInput(jobs, input);
    stickInput(input);
    const HandState& hand = input.hands[activeHand];
    pointAtMenu(hand);
    // Stereo focus: the video's own settings, else the defaults; none while
    // it is off for all videos.
    const FocusSettings& focusSettings = running.video.hasFocus ? running.video.focus : settings.focus;
    FocusInput focusIn;
    const FocusOutput focusOut = findFocus(focusIn, focusSettings);
    menuDialogs();
    updateMenu(input, hand, focusSettings, focusIn);
    // A command may have closed or replaced the picture chosen above (Stop
    // frees the video's images, a new file is loading): choose it again.
    choosePicture();
    sound.listen({session.flatVideo(), headValid, headPos, headRot, roomSeats.screen(), shownPart,
                  roomSeats.environment(), roomSeats.seat(), xr.floor().origin.y,
                  scene.environment != Environment::None}, running.video);
    haptics.send(xr.input(), settings.vibration);
    showHints(input);
    buildScene(hand, focusIn, focusOut);
  }
  if (!submitFrame()) return false;
  return true;
}

std::string FrameLoop::reuseReport(const unsigned long long* since) {
  std::string text;
  for (int i = 0; i < FrameReuse::kReasons; ++i)
    text += std::string(i ? " " : "") + FrameReuse::reasonName(static_cast<FrameReuse::Reason>(i)) +
            "=" + std::to_string(framesBy[i] - (since ? since[i] : 0));
  return text;
}

// A PC whose runtime doesn't blend, with the setting on: passthrough draws
// the room in key green, for a streamer that keys it out on the headset.
bool FrameLoop::roomKeyed() {
  return !kStandaloneHeadset && settings.keyGreen && !xr.alphaBlendSupported();
}

bool FrameLoop::poll() {
  glfwPollEvents();
  xr.pollEvents(xrQuit);
  player.pollEvents();
  relay.closeExpired(session);
  if (settings.scripts.enabled) {
    // Held too while the headset is taken off, though the video plays on.
    const PlaybackStatus status = session.status();
    scripts.sync(status.position, status.moving && xr.userPresence() != Presence::TakenOff);
  }
  if (platform.followVisibility) {
    if (!xr.isVisible() && stickSeek.active()) stickSeek.cancel(StickSeek::Resume::Yes);
    player.updatePresentation(xr.isRunning(), xr.isVisible());
  }
  timer.lap(FrameTimer::Events);
  if (player.shutdownRequested()) return false;

  // Locked as the headset has been off for a minute: paused, and the
  // panels gone at once, not faded out showing what they showed.
  if (appLock.update(xr.userPresence())) {
    player.setPaused(true);
    panelFades.cut();
  }
  session.pollFailure(appLock.locked(), relay);
  const bool opened = player.takeOpened();
  decoderRescue.opened(opened);
  if (opened && setupBanner && !isPhotoFile(running.currentFile)) hideSetupBanner();
  session.countPlay(opened);

  // What the remotes are told, before their commands run.
  const PlaybackStatus told = session.status();
  const bool refuse = menu.setupRunning() || appLock.locked();
  deoRemote.update({settings.remoteControl, told, refuse,
                    stash && !appLock.hides("stash") ? stash->catalog().get() : nullptr}, inbox);
  // Hidden by the app lock, Relay is as if it were off.
  relay.update({settings.relay && !appLock.hides("relay"), told, session.title(), refuse, player.decodes(),
                panel.open && menu.relaySettingsShown(), panel.open && menu.relayShown(),
                menu.setupRunning() && !appLock.locked(), settings.sponsorBlock.enabled, settings.streamHeight,
                panel.open && !told.loading, settings.relayUpdates == RelayUpdates::Automatic}, inbox);
  chatTablet.update({glfwGetTime(), told.position, player.positionKnown(), told.moving && !told.buffering,
                     settings.controls.gives(paired.shownType(settings), Job::ChatPeek), chatPeeking,
                     !refuse && xr.isVisible() && !player.asleep() && xr.userPresence() != Presence::TakenOff});
  // Pairing needed again: said once, unless Settings shows it.
  if (std::string said = relay.takeSaid(); !said.empty() && !refuse && !appLock.hides("relay") &&
      !(panel.open && menu.settingsShown()))
    say(std::move(said));
  control.update(inbox, {session, player, panel.open, appLock.locked()});
  for (MenuCommand c; inbox.take(c);) execute(c);

  running.saveDue(buttonJobs.zoomHeld());
  sound.update(glfwGetTime());
  // The library's background results; the playing file's record may be
  // among them.
  session.pollRecord(library.poll());
  movieTv.update();
  // A detail can be the address of a server that is hidden.
  if (auto error = movieTv.takeError(); error && (error->detail.empty() || !appLock.hiding()))
    say(movieTvErrorText(*error));
  if (auto result = movieTv.takeOpen(appLock.locked() || menu.setupRunning())) {
    if (const auto* error = std::get_if<MovieTvError>(&*result)) {
      say(movieTvErrorText(*error));
    } else {
      MenuCommand command{MenuCommand::Open};
      command.open = std::get<OpenRequest>(std::move(*result));
      execute(command);
    }
  }
  if (stash) stash->poll();
  // Stash's generated previews and transcodes are no videos of the pinned
  // folders, also while the menu has no Stash (the app lock).
  libraryIndex.setStash(stash ? stash->catalog() : nullptr);
  session.poll(appLock.locked());

  deletion.poll();

  session.detectFormat();
  pictureBars.update({glfwGetTime(), player.loadCount(), session.settled(), session.formatPending(),
                      session.live()});

  // Passthrough for videos made for it, once their size (so their format)
  // and their settings are known. Never where it couldn't show the room:
  // the runtime must blend, or key green stand in for it.
  passthroughAvailable = xr.alphaBlendSupported() || roomKeyed();
  const bool autoPassthroughOn = settings.autoPassthrough && passthroughAvailable;
  passthrough.settle(autoPassthroughOn, session.settled() && !session.formatPending());
  if (RemovableDrives::Change change; drives.poll(change)) {
    menu.drivesChanged(change.removed);
    offline.drivesChanged();
    change.added.erase(std::remove_if(change.added.begin(), change.added.end(),
                                      [this](const auto& drive) { return appLock.hides(drive.mountPoint); }),
                       change.added.end());
    notices.drivesChanged(change, menu.setupRunning(), glfwGetTime());
  }
  const PlaybackStatus status = session.status();
  // Looks for new videos in the pinned folders wait while a video is open.
  libraryIndex.setVideoOpen(status.video);
  // ... and so does looking for Stash's folders.
  if (stash) stash->setVideoOpen(status.video);
  // Opening and seeking need bandwidth even when paused, unless asleep.
  offline.setPlaying(status.playing || (status.video && (status.loading || status.seeking) && !player.asleep()));
  thumbnailer.setPlaying(status.video && !status.paused);
  std::vector<Offline::Download> downloaded;
  if (offline.poll(downloaded)) appLock.hideDownloads();
  // Stash is asked whether it answers while a scene may play from its stream.
  offline.watchStash(stash && stash->catalog() &&
                     (stash->catalog()->stats().streamed > 0 || !offline.downServers().empty()));
  for (const Offline::Download& d : downloaded) library.addCopy(d.path, d.oshash, d.size, d.mtime);
  passthrough.poll(autoPassthroughOn, player.checkMayRead());

  subtitles.update(running.format, shownPart);  // the last iteration's: choosePicture is to come
  running.applyPassthroughToggle(passthroughAvailable, passthrough);
  // Passthrough, where the runtime blends (the Frame itself, or a PC whose
  // runtime shows the headset's camera): the eye images are blended over
  // the camera by their alpha. Where it doesn't there is none, unless a PC
  // is set to draw the room in key green.
  canBlend = xr.alphaBlendSupported();
  alphaPassthrough = running.video.passthrough && canBlend;
  keyPassthrough = running.video.passthrough && roomKeyed();
  blended = passthrough.roomShown();
  // Peek at the room, held: the video at no opacity over the room, none of
  // its settings changed.
  peek = peeking && canBlend;
  // The room's balance, while the switch is on and the room is shown.
  roomMatching = passthrough.matched() && blended;
  passthrough.pollRoom();
  // Saved on every change of folder, so even a killed player reopens there.
  if (!menu.directory().empty() && menu.directory() != settings.lastFolder) {
    settings.lastFolder = menu.directory();
    saveSettings(settings);
  }
  if (menu.gallery() != settings.gallery) {
    settings.gallery = menu.gallery();
    saveSettings(settings);
  }
  if (menu.videoSection() != settings.videoSection) {
    settings.videoSection = menu.videoSection();
    saveSettings(settings);
  }
  return true;
}

bool FrameLoop::startFrame() {
  // Pipelined (--video-pipeline), the video frame rendered in the last
  // iteration is shown from this headset frame on.
  player.showRendered();
  drawFrameAhead();
  chatTablet.showPage();
  // Frame's Q10C conversion is asynchronous GPU work, independent of the
  // head pose. Submit it before the runtime wait so it can finish while
  // SteamVR paces the frame, rather than consuming the eye-render deadline.
  const bool earlyVideo = platform.earlyRender;
  if (earlyVideo) {
    player.render();
    pictureBars.look();  // the new frame, before the wait (its answer is due next iteration)
    interop.flushPending();
    timer.lap(FrameTimer::Mpv);
  }
  // The early draw above can still use last frame's room. Switch before
  // pointing and drawing, with any upload queued before the runtime wait.
  running.environments = renderer.updateRooms(settings.environments());
  // Let xrWaitFrame absorb the user-triggered map replacement.
  if (!quality.beforeWaitFrame(eyeTargets)) return false;
  shouldRender = xr.beginFrame();
  if (pipelineVideo && xr.displayPeriod() > 0 &&
      std::abs(xr.displayPeriod() - pipelinePeriod) > 0.0005) {
    pipelinePeriod = xr.displayPeriod();
    player.setPipelined(true, pipelinePeriod);
  }
  // Emptied, keeping its overlay list's storage: no allocation per frame.
  scene.clear = ClearMode::Dark;
  scene.environment = Environment::None;
  scene.snow = 0;
  scene.video.reset();
  scene.onPicture.clear();
  scene.overlays.clear();
  timer.lap(FrameTimer::XrWait);
  if (!earlyVideo) {
    player.render();
    pictureBars.look();
  }
  if (!shouldRender || appLock.locked() || player.asleep()) seekPreview.hide();
  else if (!panel.open || player.loading() || !player.positionKnown() || player.seeking())
    seekPreview.hide(true);
  seekPreview.poll(player.playback());
  photoPreloader.update();
  timer.lap(FrameTimer::Mpv);
  return true;
}

void FrameLoop::trackHead() {
  now = glfwGetTime();
  readout.frameDrawn(xr.displayTime());
  headPos = {};
  headRot = {};
  headValid = xr.headPose(headPos, headRot);
  frame = headFrame(headRot);
  menuAt = menuFrame(headRot, settings.menuTilt);
  if (recentering.update(now)) haptics.pulse(-1, 0.3f, 0.020);  // the menu's countdown is over
  floorCentre.update(xr.floorMoves());
  if (!headValid) return;
  // Locked, a recenter only turns the view and brings the PIN's page: the
  // paused video's viewpoint stays as it is saved.
  std::optional<Recentering::Due> due = recentering.take(menu.setupRunning());
  // Asked for, not the anchor set at start or as setup ends: the floor
  // stays the runtime's until then.
  const bool asked = due == Recentering::Due::Recenter;
  if (due && appLock.locked()) due = Recentering::Due::Anchor;
  if (asked) floorCentre.recentred(headPos, yawFromQuat(headRot));
  if (due) {
    if (*due == Recentering::Due::Recenter) {
      if (!running.video.viewpoint.centered())
        notices.viewpointChanged(now);  // "Centered": it did go back
      running.video.viewpoint = {};
      // Also mark a provisional zero: a late identity restore must not
      // bring back a remembered origin after an explicit recenter.
      running.storeVideoSoon(VideoSettings::kViewpoint);
    }
    roomSeats.anchor(headPos, yawFromQuat(headRot));
    running.recenter(headPos, frame, roomSeats.active() && asked);
    chatTablet.recentred(headPos, frame);
    turnDrag.restart();  // a drag goes on from here, without catching up first
    // The menu comes along, in front of what is ahead now; as setup ends, it stays in setup's place.
    if (panel.open && (asked || !panelFades.replacingSetup())) menuDepth.place({headPos, menuAt, now});
  }
}

bool FrameLoop::submitFrame() {
  // Match the room reads the view: nothing drawn meanwhile, so it shows the
  // room alone.
  const bool roomBlank = passthrough.roomBlank();
  if (roomBlank) {
    scene.video.reset();
    scene.onPicture.clear();
    scene.overlays.clear();
    for (ControllerItem& controller : scene.controllers) controller.opacity = 0;
    scene.environment = Environment::None;
    scene.snow = 0;
    scene.clear = ClearMode::Transparent;
  }
  // The GL work of this iteration is all issued: what it drew goes to Vulkan.
  interop.publish();
  timer.lap(FrameTimer::Draw);

  // One submission per drawn frame: a frame slot once the GPU is done with
  // its last frame, then the eye images, recorded, submitted and given back.
  bool drawn = false;
  bool shownAgain = false;  // the last drawn frame instead (frame_reuse.h)
  // --resolution-cycle: the next of its sizes, as the command line's size.
  if (!opts.resolutionCycle.empty() && glfwGetTime() >= resolutionCycleAt) {
    const size_t step = resolutionCycleStep++ % opts.resolutionCycle.size();
    quality.overrideResolution(opts.resolutionCycle[step]);
    resolutionCycleAt += opts.resolutionCycleSeconds;
  }
  if (shouldRender) {
    // A new eye size or foveation level, between frames: nothing acquired
    // or being recorded (docs/vulkan-renderer.md, 5.5).
    const auto switchStart = std::chrono::steady_clock::now();
    const bool resized = xr.updateEyeSize();
    const bool depth = !opts.xrTest && roomAsset(scene.environment);
    if (xr.setEyeDepth(depth) || resized) foveation.resized();
    foveation.prepare();
    if (!eyeTargets.update(foveation, depth)) return false;
    if (resized)
      std::printf("Eye resolution: %dx%d in %dx%d images, switched in %.2f ms\n", xr.eyeWidth(0),
                  xr.eyeHeight(0), xr.eyeImageWidth(0), xr.eyeImageHeight(0),
                  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - switchStart)
                      .count());
    updateFoveation();
    // Not over the room while Match the room reads it.
    scene.showFoveation = !roomBlank && quality.foveationShown() && foveation.active();
    if (scene.showFoveation)
      for (int i = 0; i < xr.eyeCount(); ++i) scene.foveation[i] = foveation.debug(i);
    // What this frame's eye images depend on: if the last drawn frame's
    // would do as well, the runtime shows those again and nothing is drawn.
    shown = {};
    shown.scene = &scene;
    shown.picture = photoImage ? photoImage->content() : player.pictureVersion();
    shown.onPicture = scene.onPicture.empty() ? 0 : subtitles.pictureVersion();
    shown.alphaBlend = blended || peek;
    shown.displayTime = xr.displayTime();
    shown.eyeCount = xr.eyeCount();
    shown.eyes = shown.eyeCount > 0 ? &xr.eye(0) : nullptr;
    shown.targets = xr.eyeTargetsVersion();
    shown.mapsKnown = !foveation.active() || xr.appDensityMaps();
    shown.maps = foveation.drawn() ? foveation.mapsVersion() : 0;
    for (int i = 0; i < 2; ++i) {
      shown.mapOffset[i] = foveation.offset(i);
      shown.sharp[i] = foveation.sharpSize(i);
    }
    shown.uploads = uploader.needsFrame();
    shownCanvases = uploader.canvasesGone();
    const bool canRepeat = !roomBlank && !opts.xrTest && xr.canShowAgain();
    const auto reason = ahead.judged(frameReuse, canRepeat ? &shown : nullptr, pipelineVideo && headFree());
    shownAgain = reason == FrameReuse::Same;
    ++framesBy[reason];
    if (shownAgain) timer.lap(FrameTimer::Fence);
    else drawn = drawEyes(shown);
  } else {
    ahead.judged(frameReuse, nullptr, false);
  }
  gpu.collect();
  if (drawn && roomBlank) passthrough.blankSubmitted();
  xr.setAlphaBlend(blended || peek || roomBlank);
  xr.releaseEyes();
  if (shownAgain) xr.endFrameShownAgain();
  else xr.endFrame(drawn);
  if (drawn && loading && pictureOpen && scene.environment != Environment::None &&
      roomSeats.active() && xr.isVisible())
    player.roomShown();
  directDepth.submit();  // after the frame's work, which it never delays
  directVideo.submitMeasurement();  // the same for an HDR frame's brightness
  autofocus.depthSubmitted(directDepth);  // a menu measurement's readback goes to its worker
  if (maskProbeDirectReady) maskProbeDirect.submit();
  timer.lap(FrameTimer::XrEnd);
  mirror.present();  // after the XR frame, which never waits for the desktop
  timer.lap(FrameTimer::Swap);
  if (gpu.lost() || xr.failed()) {
    std::fprintf(stderr, "Stopping: the %s failed\n", gpu.lost() ? "GPU" : "OpenXR session");
    return false;
  }
  timer.memory(gpu.liveBytes(), gpu.retiredBytes());
  if (timer.finishFrame() && opts.timing) {
    std::printf("[render] eye=%dx%d images=%dx%d %s\n", xr.eyeWidth(0), xr.eyeHeight(0),
                xr.eyeImageWidth(0), xr.eyeImageHeight(0), foveation.report().c_str());
    // Frames shown again (same), and those drawn by why they were.
    std::printf("[reuse] %s\n", reuseReport(framesReported).c_str());
    std::printf("[ahead] %s\n", ahead.report().c_str());
    std::copy(std::begin(framesBy), std::end(framesBy), std::begin(framesReported));
  }
  player.logTiming(panel.open, seekPreview.busy(), shouldRender, xr.isFocused());
  return true;
}

// A frame slot, the eye images, recorded and submitted with the mirror's
// copy; true if submitted. `frame` is what they show, for frame reuse.
bool FrameLoop::drawEyes(const FrameReuse::Frame& frame) {
  const bool fewLayers = !hasRoom(scene.environment);
  GpuContext::FrameSlot* slot = gpu.beginFrame(fewLayers);
  timer.lap(FrameTimer::Fence);
  if (!slot) return false;
  SceneRenderer::GpuTimes gpuTimes;
  if (renderer.readTimes(*slot, gpuTimes)) {
    timer.gpu(gpuTimes.upload, gpuTimes.keyMask, gpuTimes.light, gpuTimes.eye[0], gpuTimes.eye[1],
              gpuTimes.mirror, gpuTimes.frame);
    readout.gpuTime(gpuTimes.frame);
  }
  const EyeFrame* eyes = xr.acquireEyes();
  if (eyes) mirror.acquire(*slot, settings.desktopPreview);
  timer.lap(FrameTimer::Acquire);
  if (!eyes) {
    gpu.abandonFrame(*slot);
    return false;
  }
  std::vector<SemaphoreWait>& waits = slot->waits;
  const bool whole = renderer.record(*slot, *eyes, &xr.eye(0), scene, glfwGetTime(), waits);
  timer.lap(FrameTimer::Record);
  std::vector<VkSemaphore>& signals = slot->signals;
  mirror.addSignals(signals);
  auto timing = GpuDeadline::Timing::None;
  if (platform.eyeDeadlines && pipelineVideo && frameReuse.enabled() && scene.video &&
      scene.video->texture && scene.video->format.projection == Projection::Flat && session.status().moving)
    timing = xr.drawingAhead() ? GpuDeadline::Timing::Ahead : GpuDeadline::Timing::AfterWait;
  const uint64_t value = gpu.submit(*slot, timing);
  const bool drawn = value != 0;
  mirror.submitted(drawn);
  if (drawn) {
    renderer.frameSubmitted(value);
    // A frame recorded without its picture is not one to show again.
    if (whole) frameReuse.drawn(frame);
    else frameReuse.forget();
    timer.drew();
  } else {
    renderer.frameAbandoned();
  }
  timer.lap(FrameTimer::Submit);
  return drawn;
}

bool FrameLoop::headFree() const {
  return scene.video && !scene.video->correction.eyes[0].on && !scene.video->correction.eyes[1].on;
}

void FrameLoop::updateFoveation() {
  foveation.update();
}

// Before the runtime's wait, the next frame's eye images, while only the
// video's picture, the frame's age, the head or the gaze asks for them
// (draw_ahead.h). Keep the previous scene, but update the picture and
// its parallax for the predicted eyes and focus distance.
void FrameLoop::drawFrameAhead() {
  // Not pipelined, the picture due is only known after the wait (render()).
  if (!pipelineVideo) return;
  const Texture* picture = player.texture();
  // What is over the picture is drawn as it was: its canvases are all still
  // there, none has an upload the next refresh must show.
  const bool plain = scene.video && scene.video->texture && picture &&
                     uploader.canvasesGone() == shownCanvases && !uploader.needsFrame() &&
                     !player.loading() && !appLock.locked();
  DrawAhead::Input in;
  in.reuse = frameReuse.enabled();
  in.due = player.pictureVersion() != shown.picture ||
           frameReuse.tooOldAt(xr.displayTime() + xr.displayPeriod());
  in.plain = plain;
  in.headFree = headFree();
  if (!ahead.wanted(in)) return;
  const ShownPart next = pictureBars.shown(scene.video->shown.aspect);
  // Fitting to a mount can rescale the whole frame when bars change.
  // Let buildScene place the disc's subtitles at the new scale first.
  if (!scene.onPicture.empty() && scene.video->screen.mountWidth > 0 && !(scene.video->shown == next))
    return;
  updateFoveation();  // the gaze as it is now, with the eyes it was corrected for
  const EyeMatrices previous[] = {xr.eye(0), xr.eye(1)};
  const std::optional<double> displayTime = xr.locateAhead();
  if (!displayTime) return;
  FrameReuse::Frame frame = shown;
  frame.picture = player.pictureVersion();
  frame.displayTime = *displayTime;
  frame.eyes = &xr.eye(0);
  for (int i = 0; i < 2; ++i) {
    frame.mapOffset[i] = foveation.offset(i);
    frame.sharp[i] = foveation.sharpSize(i);
  }
  const std::optional<DrawAhead::Cause> cause =
      DrawAhead::cause(in, in.due ? FrameReuse::Picture : frameReuse.compare(frame));
  const float lead = in.headFree ? frameReuse.roomLead(frame, previous, xr.displayPeriod(), cause.has_value()) : 0;
  if (!cause) {
    xr.cancelAhead();
    return;
  }
  if (lead > 0) xr.advanceViews(previous, lead);
  predictCorrection(*scene.video);
  scene.video->texture = picture;
  scene.video->shown = next;
  const bool drawn = drawEyes(frame);
  xr.finishAhead(drawn);
  if (drawn) ahead.drawn(*cause);
  mirror.present();
  timer.lap(FrameTimer::Swap);
}
