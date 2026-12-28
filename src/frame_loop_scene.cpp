// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_loop.h"

#include "accent.h"
#include "app_lock.h"
#include "autofocus.h"
#include "chat_tablet.h"
#include "relay_link.h"
#include "controller_state.h"
#include "controller_view.h"
#include "decoder_rescue.h"
#include "depth_estimator.h"
#include "direct_depth.h"
#include "direct_video.h"
#include "file_util.h"
#include "flat_screen.h"
#include "focus_marker.h"
#include "focus_settings.h"
#include "focus_target.h"
#include "foveation.h"
#include "gl_interop.h"
#include "hints.h"
#include "key_pick.h"
#include "mask_probe.h"
#include "menu.h"
#include "menu_depth.h"
#include "menu_view.h"
#include "motion.h"
#include "notices.h"
#include "options.h"
#include "panel_fades.h"
#include "passthrough.h"
#include "picture_bars.h"
#include "performance_readout.h"
#include "photo_preloader.h"
#include "pixel_path.h"
#include "playback_session.h"
#include "quality.h"
#include "recentering.h"
#include "room_seats.h"
#include "running_video.h"
#include "scene_renderer.h"
#include "screen_control.h"
#include "see_through.h"
#include "seek_preview.h"
#include "steamvr_settings.h"
#include "surroundings.h"
#include "settings.h"
#include "setup_intro.h"
#include "setup_placement.h"
#include "stick_seek.h"
#include "subtitles.h"
#include "video_check.h"
#include "video_format.h"
#include "video_memory.h"
#include "video_mipmaps.h"
#include "video_player.h"
#include "vr_space.h"
#include "xmath.h"
#include "xr_context.h"

#include <algorithm>
#include <array>
#include <functional>
#include <optional>
#include <vector>

// Until the new file's first frame arrives, the texture still holds the old
// video, which would show cut apart in the new format; show nothing instead.
void FrameLoop::choosePicture() {
  photo = isPhotoFile(running.currentFile);
  loading = !photo && player.loading() && !running.currentFile.empty();
  videoImage = nullptr;
  videoTexture = 0;
  photoImage = nullptr;
  frameAspect = player.aspect(running.format);
  photoWidth = photoHeight = 0;
  stillLoading = false;
  if (!appLock.locked()) findPicture();  // no picture of it while locked
  shownPart = pictureBars.shown(eyeDisplayAspect(running.format, frameAspect));
  chooseRoom();
}

// Resolve the room for pointing and again for drawing if a command
// changed the picture or the environment.
void FrameLoop::chooseRoom() {
  scene.clear = blended || peek ? ClearMode::Transparent
                : keyPassthrough ? ClearMode::KeyGreen
                                 : ClearMode::Dark;
  const PlaybackStatus status = session.status();
  pictureOpen = !appLock.locked() && status.open;
  const bool surround = pictureOpen && running.format.projection != Projection::Flat;
  running.selectScreen(surround);
  Environment chosen = surround ? Environment::None
                       : pictureOpen ? running.environments.playback : running.environments.browsing;
  // A flat guess can turn into surround when the size or saved format arrives.
  // Keep an existing room, but don't enter a new one on that guess. The first
  // picture needs its screen even if the library is still looking up the file.
  if (pictureOpen && status.loading && !session.settled() && chosen != surroundings.shown())
    chosen = Environment::None;
  const bool visible = scene.clear == ClearMode::Dark;
  scene.environment = visible ? chosen : Environment::None;
  scene.smoothRoom = settings.smoothRooms;
  const bool wasMounted = roomSeats.active();
  roomSeats.show(chosen, visible);
  if (!wasMounted && roomSeats.active()) screenControl.reset();
}

void FrameLoop::findPicture() {
  if (photo) {
    VideoFormat detected;
    photoImage = photoPreloader.image(running.currentFile, photoWidth, photoHeight, detected);
    if (photoImage) {
      videoImage = &photoImage->texture();
      videoTexture = photoImage->glTexture();
      frameAspect = static_cast<float>(photoWidth) / photoHeight;
      session.photoShown(photoWidth, photoHeight, detected);
    }
  } else if (!loading && !running.currentFile.empty()) {
    videoImage = player.texture();
    videoTexture = player.glTexture();
  }
  stillLoading = !running.currentFile.empty() && !videoImage &&
                 (photo || (loading && player.showLoadingNotice()));
}

// Use the predicted eyes and focus. After the wait FrameReuse still
// checks the result against the new pose and focus measurement.
void FrameLoop::predictCorrection(VideoDraw& video) const {
  StereoCorrection& correction = video.correction;
  if (!correction.eyes[0].on || xr.eyeCount() != 2 || opts.fixedView) return;
  const Vec3 left = xr.eye(0).position, right = xr.eye(1).position;
  const Mat4 picture = video.screen.rotation();
  Vec3 motion = emulatedMotion(settings.motionEmulation, settings.motionDistance,
                               (left + right) * 0.5f, video.screen.anchorPosition);
  motion = motion + transformDir(picture, running.video.viewpoint.offset());
  // Motion alone has both cameras at the origin.
  const float baseline = correction.eyes[1].camera.x - correction.eyes[0].camera.x;
  const float ipd = settings.focusPrefs.autoIpd ? 0 : settings.focusPrefs.ipdTenthMm / 1e4f;
  correction = baseline > 0
                   ? stereoCorrection(distanceAhead, baseline, left, right, picture, ipd, motion)
                   : motionCorrection(motion, picture);
}

// Fills this frame's `focusIn`, which later phases read too.
FocusOutput FrameLoop::findFocus(FocusInput& focusIn, const FocusSettings& focusSettings) {
  focusIn.settings = focusSettings;
  focusIn.format = running.format;
  focusIn.video = running.currentFile;
  focusIn.shown = videoImage != nullptr;
  focusIn.texture = videoTexture;
  if (photoImage)
    focusIn.prepareRead = [&interop = interop, photoImage = photoImage] { interop.acquireForGl(*photoImage); return true; };
  else if (!photo)
    focusIn.prepareRead = [&player = player] { return player.prepareRead(); };
  if (!photo && !videoTexture) focusIn.drawer = directDepth.source(player.directCurrent());
  focusIn.flip = running.flipVideo;
  focusIn.position = photo ? 0.0 : player.playback().position;
  focusIn.headValid = headValid && xr.eyeCount() == 2;
  if (focusIn.headValid) {
    focusIn.leftEye = xr.eye(0).position;
    focusIn.rightEye = xr.eye(1).position;
  }
  if (!focusIn.headValid || !settings.focusPrefs.enabled) focusIn.settings.mode = FocusMode::Off;
  if (!settings.focusPrefs.autoIpd) focusIn.viewerIpd = settings.focusPrefs.ipdTenthMm / 1e4f;
  const ScreenPlacement& screen = roomSeats.screen();
  if (headValid)
    focusIn.motion = emulatedMotion(settings.motionEmulation, settings.motionDistance, headPos,
                                    screen.anchorPosition);
  focusIn.head = headRot;
  focusIn.picture = screen.rotation();
  // Static placement and head motion share the correction's sphere limit.
  if (running.format.projection != Projection::Flat && !running.video.viewpoint.centered())
    focusIn.motion = focusIn.motion + transformDir(focusIn.picture, running.video.viewpoint.offset());
  focusIn.zoom = screen.zoom;
  // Only passthrough the eye images show: without alpha blending or
  // key green the video is drawn whole.
  focusIn.seeThrough = seeThrough(alphaPassthrough || keyPassthrough,
                                  packedMask(running.currentFile, running.video), running.format,
                                  running.video, !photo && player.tvGammaImage(), keyPicking);
  player.setFrameRead(!photo && focusIn.seeThrough.readsFrame());
  player.setFlatMovie(running.format.flatMono());
  // A second layer not found yet (by the keyframe check, which may not
  // have run or answered): looked for while the video plays.
  const bool probeWanted =
      maskProbeReady && !photo && focusIn.seeThrough.packedAlpha &&
      !running.video.maskLayersFound && !player.playback().paused && !player.seeking() &&
      !player.loading();
  DepthPatchDrawer* probeDrawer =
      !photo && !videoTexture && maskProbeDirectReady && !keyPick.busy()
          ? maskProbeDirect.source(player.directCurrent())
          : nullptr;
  if (maskProbe.update(now, running.currentFile, probeWanted, videoTexture,
                       [&player = player] { return player.prepareFullSizeRead(); }, probeDrawer)) {
    running.video.maskLayersVersion = VideoCheck::kLayersVersion;
    running.video.maskLayersFound = true;
    passthrough.layersFound();
    running.storeVideo(VideoSettings::kMaskLayers);
  }
  // The key's colour where it was pointed at: read once, then taken as
  // the video's background, and the menu comes back. A frame that stays
  // out of GL is read by Vulkan, if its format can be.
  if (keyPick.wanted() && !maskProbe.drawing()) {
    DirectFrame* direct = !photo && !videoTexture ? player.directCurrent() : nullptr;
    DepthPatchDrawer* drawer =
        direct && maskProbeDirectReady ? maskProbeDirect.source(direct) : nullptr;
    const std::function<bool()> prepare =
        photo ? focusIn.prepareRead : [&player = player] { return player.prepareFullSizeRead(); };
    keyPick.read(direct && !drawer, videoTexture, !photo && player.tvGammaImage(), prepare, drawer);
  }
  keyPick.takeResult(running);
  focusIn.now = now;
  menuDepth.request(focusIn, autofocus.available());
  notices.measure(focusIn, scene.clear == ClearMode::Dark && menuDepth.measurable(focusIn, autofocus.available()));
  if (settings.focusPrefs.eyeTracking && focusIn.settings.mode != FocusMode::Off &&
      stereoCorrectionSupported(focusIn.format))
    xr.input().followGaze();
  focusIn.target = focusTargets.update(
      settings.focusPrefs.eyeTracking, xr.input().gaze(), headRot, now);
  FocusOutput focusOut = autofocus.update(focusIn);
  notices.place(focusIn, focusOut, settings.menuNearest / 100.0f);
  distanceAhead = pipelineVideo && focusOut.automatic
                      ? autofocus.distanceAhead(focusIn, xr.displayPeriod())
                      : focusOut.correction.eyes[0].distance;
  // Placed after the pointer met the panels: no click where it was.
  if (const std::optional<MenuDepth::Placed> placed = menuDepth.update(focusIn, focusOut)) {
    openedNow = true;
    if (placed->opened) panelFades.creditOpeningWait(placed->waited);
  }
  focusMarker.update(settings.focusPrefs.showTarget,
                     (focusIn.leftEye + focusIn.rightEye) * 0.5f, headRot, focusOut.marker,
                     focusOut.markerDistance, focusOut.distanceText);
  return focusOut;
}

void FrameLoop::buildScene(const HandState& hand, const FocusInput& focusIn,
                           const FocusOutput& focusOut) {
  // --- Drawing ---
  // About when this frame is shown: what eases is shown as it is then
  // (menu_feel.h, Ease).
  const double easedAt = now + std::max(0.0, xr.displayPeriod());
  panelFades.update(stickSeek.stripShown(now));
  // The seek bar preview: a frame of the video where the pointer is.
  double hoverFraction = 0;
  if (appLock.locked() || player.asleep()) {
    seekPreview.hide();
  } else if (panel.open && !loading && !running.currentFile.empty() && menu.seekHover(hoverFraction)) {
    SeekPreview::Playing playing;
    playing.location = player.checkPath(player.path());
    playing.duration = player.playback().duration;
    playing.format = player.flatPreview() && player.source().vr() ? VideoFormat{} : running.format;
    playing.timeOnly = !player.canCheckPicture();
    playing.views = player.playback().views;
    playing.frameAspect = frameAspect;
    playing.flip = running.flipVideo;
    playing.stereo = settings.seekPreview3d;
    playing.settled = player.positionKnown() && !player.seeking();
    seekPreview.show(hoverFraction, playing, panel.panel(menu, kMain));
  } else {
    seekPreview.hide(panelFades.stripFading());
  }
  // What surrounds the flat screen (with passthrough: the room).
  Surroundings::Input around;
  around.chosen = scene.environment;
  around.shown = scene.environment != Environment::None;
  around.now = now;
  around.floor = scene.floor;
  around.picture = pictureOpen;
  around.pictureShown = videoImage != nullptr;
  // Dim while the film opens.
  const PlaybackStatus status = session.status();
  using Mode = RoomLights::Mode;
  const bool opening = pictureOpen && status.video && status.loading && !status.paused;
  if (status.failure != PlaybackFailure::None || status.ended || (!videoImage && !opening))
    around.lights = Mode::House;
  else
    around.lights = opening || status.playing || stickSeek.pausedForSeek() ? Mode::Playing : Mode::Paused;
  around.leadInRemaining = player.leadInRemaining();
  if (around.shown && around.chosen == Environment::SteamVr) {  // its theatre look's
    const Mat4 screenTurn = roomSeats.screen().rotation();
    around.screenRight[0] = screenTurn.m[0];
    around.screenRight[1] = screenTurn.m[2];
    around.readback = renderer.screenLightReadback();
    around.steamvr = &steamvrSettings.environment();
  }
  if (around.shown && around.chosen == Environment::Afterglow) {  // its horizon's
    const Mat4 screenTurn = roomSeats.screen().rotation();
    around.screenAhead[0] = -screenTurn.m[8];
    around.screenAhead[1] = -screenTurn.m[10];
    around.capture = renderer.pictureGlowReadback(PictureGlow::kCaptureSize);
  } else if (around.shown && roomSeats.active() && videoImage && around.lights != Mode::House) {
    // No light from the previous picture.
    around.capture = renderer.pictureGlowReadback(PictureGlow::kRoomSize);
    const ScreenPlacement& mount = roomSeats.screen();
    const ScreenSurface picture = shownSurface(mount, shownPart);
    around.relativeAspect = (picture.width() * mount.size.height) / (picture.height() * mount.mountWidth);
  }
  surroundings.update(around);
  surroundings.addTo(scene);
  scene.returningToHouse = around.lights == Mode::House;
  pointerLinear(settings.pointer, scene.pointer);
  VideoDraw& video = scene.video.emplace();
  video.texture = videoImage;
  video.format = running.format;
  video.frameAspect = frameAspect;
  video.shown = shownPart;
  video.flip = running.flipVideo;
  video.screen = roomSeats.screen();
  video.photo = photo;
  video.seeThrough = focusIn.seeThrough;
  video.opacity = peek ? 0 : running.video.opacity;
  const std::array<float, 3> gains = passthrough.balance(roomMatching).gains();
  for (int i = 0; i < 3; ++i) video.balance[i] = gains[i] - 1.0f;
  // Brightness etc. are applied while drawing to photos, and to videos
  // while a mask or key reads the frame; else mpv (or YuvColor) does it.
  const bool readsFrame = video.readsFrame(scene.clear);
  player.setPlainPicture(readsFrame);
  if (photo || readsFrame) {
    video.adjust[0] = running.video.brightness / 100.0f;
    video.adjust[1] = running.video.contrast / 100.0f;
    video.adjust[2] = running.video.saturation / 100.0f;
  }
  video.tvGamma = !photo && player.tvGammaImage();
  // Video mipmaps as chosen for this format, made by the player to match.
  const bool mipmaps = mipmapsFor(settings, running.format);
  if (!photo) player.setMipmaps(mipmaps);
  video.mipmaps = photo || mipmaps;  // photos always have theirs
  video.antiShimmer = quality.drawnAntiShimmer();
  video.look = settings.toneLook;
  video.sharpen = settings.sharpen / 100.0f;
  video.key = running.video.keySliders();
  video.correction = focusOut.correction;
  video.letterboxRow = surroundings.letterboxRow();
  shownCorrection = focusOut.correction.eyes[0];
  if (videoImage && xr.eyeCount() > 0) {
    const ScreenSurface screen = wholeSurface(video.screen, shownPart);  // as the frame's size
    describeEyeSampling(samplingLog.line(), running.format, photo ? photoWidth : player.width(),
                        photo ? photoHeight : player.height(), frameAspect, video.screen.zoom,
                        screen.width() / screen.distance(), xr.eyePixelsPerDegree(0, false),
                        photo || mipmaps);
    samplingLog.update(now);
  }
  // Setup floats in the sky, and so does the lock (no picture, choosePicture()):
  // without the empty screen a flat video would leave.
  if ((menu.setupRunning() || appLock.locked()) && !videoImage) scene.video.reset();

  // Over the video, in drawing order: the seat ring or corner handles, the
  // subtitles, loading text, the performance readout, the menu's panels
  // (browser, then strip), the seek preview, the pointer, the focus markers
  // and the messages in front of the eyes (Notices).
  std::vector<OverlayDraw>& overlays = scene.overlays;
  if (panel.open && pointing && !hitPanel) roomSeats.addMarkers(scene, headPos);
  const std::vector<Quad>& handles = screenControl.handle();
  if (!handles.empty()) overlays.push_back(QuadsItem{handles});
  Subtitles::Frame subtitlesFrame;
  subtitlesFrame.open = pictureOpen;
  subtitlesFrame.headValid = headValid;
  subtitlesFrame.headPos = headPos;
  subtitlesFrame.headRot = headRot;
  subtitlesFrame.loading = loading;
  subtitlesFrame.picture = videoImage && !photo;
  subtitles.addTo(scene, subtitlesFrame);
  if (pictureOpen) chatTablet.addTo(scene, {headValid, headPos, headRot, &xr.eye(0), xr.eyeCount()});
  // Why a video Relay opened can't be played, in its words, as a
  // failed open's reason shows.
  const std::string& unplayable = relay.unplayable();
  const bool stepLoading = session.showStepLoading(now);
  if ((stillLoading || session.streamPending() || stepLoading ||
       (!photo && (player.failed() || player.waiting())) || !unplayable.empty()) && headValid) {
    // Where the picture will be, the size of the messages in front of the eyes.
    if (!unplayable.empty()) {
      loadingText.set(menu, NoticeIcon::Warning, unplayable);
    } else if (stepLoading) {
      loadingText.set(menu, NoticeIcon::None, loadingNoticeText(LoadingNotice::Loading));
    } else {
      const LoadingNotice notice = session.loadingNotice(decoderRescue.busy());
      const bool warns = loadingNoticeWarns(notice);
      std::string text = loadingNoticeText(notice);
      // Relay's line about the video, under the sign; never under a failure.
      if (!warns && !relay.notice().empty()) text += "\n" + relay.notice();
      loadingText.set(menu, warns ? NoticeIcon::Warning : NoticeIcon::None, text);
    }
    constexpr float kAt = 2.0f, kScale = kAt / notice_place::kNear * notice_place::kScale;
    const Vec3 center = headPos + transformDir(frame, {0.0f, 0.0f, -kAt});
    overlays.push_back(loadingText.item(translation(center) * frame, kScale));
  }
  if (readout.shown()) {
    if (readout.due(now)) {
      PerformanceReadout::State state;
      const double period = xr.displayPeriod();
      state.displayRate = period > 0 ? 1.0 / period : 0;
      state.video = !photo && !running.currentFile.empty();
      state.paused = player.playback().paused;
      state.waiting = loading || player.seeking();
      state.sourceFps = player.playback().fps;
      state.counts = &player.counts();
      state.codec = &player.playback().videoCodec;
      state.pixelFormat = &player.playback().pixelFormat;
      state.direct = player.directFrame();
      state.eyeWidth = xr.eyeWidth(0);
      state.foveation = foveation.active() ? static_cast<int>(foveation.level()) : -1;
      foveation.sharpDegrees(state.sharpWidth, state.sharpHeight);
      readout.update(now, state);
    }
    if (headValid) overlays.push_back(readout.item(headPos, headRot));
  }
  PanelFades::Frame panelFrame;
  panelFrame.now = now;
  panelFrame.easedAt = easedAt;
  panelFrame.hand = &hand;
  panelFrame.pointing = pointing;
  panelFrame.rayOrigin = rayOrigin;
  panelFrame.rayDir = rayDir;
  panelFrame.hitPanel = hitPanel;
  panelFrame.hitPoint = hitPoint;
  panelFrame.skip.offer = session.skipOffer();
  if (panelFrame.skip.offer && headValid && videoImage && !peeking && !keyPicking &&
      !appLock.locked() && !menu.setupRunning() && !stickSeek.stripShown(now)) {
    panelFrame.skip.video = &video;
    panelFrame.skip.head = headPos;
    panelFrame.skip.view = menuAt;
    panelFrame.skip.accent = settings.accent;
  }
  if (appLock.locked()) {  // the PIN's page and the pointer, nothing else
    overlays.clear();
    scene.onPicture.clear();
  }
  if (!appLock.locked() && menu.setupRunning() && headValid)
    setupIntro.addCover(overlays, menu, headPos, headRot, now);
  panelFades.addTo(overlays, panelFrame);
  ControllerView::Frame controllerFrame;
  controllerFrame.now = now;
  controllerFrame.easedAt = easedAt;
  controllerFrame.show = panel.open && settings.showControllerModels;
  controllerFrame.panel = &panel;
  controllerView.update(scene, controllerFrame);
  if (appLock.locked()) return;
  // Keep the focus target visible over the menus.
  focusMarker.addTo(overlays);
  // Messages in front of the eyes, last, over everything: the recenter
  // countdown, and the viewpoint as the stick moves it (or Recenter puts
  // it back), the opacity a button's job set, or a gesture's value as a
  // twist changes it, redrawn only as what they show changes, or what a
  // button's job said.
  Notices::Frame noticesFrame;
  noticesFrame.now = now;
  noticesFrame.headValid = headValid;
  noticesFrame.recenterAt = recentering.countdownEnds();
  noticesFrame.projection = running.format.projection;
  noticesFrame.video = &running.video;
  noticesFrame.passthrough = passthrough.notice(now);
  noticesFrame.gestures = &gestureInput;
  noticesFrame.gestureHost = &gestureHost;
  if (videoImage && !roomSeats.active() && running.format.projection == Projection::Flat)
    noticesFrame.movableScreen = &video;
  noticesFrame.screenShown = screenControl.shown();
  noticesFrame.screenShownAt = screenControl.shownAt();
  noticesFrame.playback = &player.playback();
  notices.update(menu, noticesFrame);
  if (headValid) {
    notices.addTo(overlays, headPos, headRot, hintTexture && hints.showing());
    hints.addTo(overlays, hintTexture, hintW, hintH, headPos, headRot, now, chatTablet);
  }
  if (menu.setupRunning() && headValid && !setupIntro.playing())
    setupPlacement.addCues(overlays, menu, headPos, headRot, now);
  if (headValid) {
    panelFades.addCover(overlays, headPos, headRot, roomSeats.black());
    // The controller models draw after the cover.
    if (roomSeats.black() > 0)
      for (ControllerItem& hand : scene.controllers) hand.opacity *= 1 - roomSeats.black();
  }
}
