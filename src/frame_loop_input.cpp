// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_loop.h"

#include "app_lock.h"
#include "button_jobs.h"
#include "chat_tablet.h"
#include "control_map.h"
#include "controller_state.h"
#include "controls.h"
#include "file_util.h"
#include "first_run.h"
#include "gesture_input.h"
#include "haptics.h"
#include "hints.h"
#include "key_pick.h"
#include "keyboard_input.h"
#include "list_scroll.h"
#include "location.h"
#include "menu.h"
#include "menu_command.h"
#include "menu_depth.h"
#include "menu_grab.h"
#include "menu_opening.h"
#include "menu_view.h"
#include "mirror_window.h"
#include "notices.h"
#include "paired_controllers.h"
#include "panel_fades.h"
#include "passthrough.h"
#include "picture_drag.h"
#include "platform.h"
#include "playback_session.h"
#include "recentering.h"
#include "room_seats.h"
#include "running_video.h"
#include "scene_renderer.h"
#include "screen_control.h"
#include "settings.h"
#include "setup_input.h"
#include "setup_intro.h"
#include "setup_placement.h"
#include "skip_prompt.h"
#include "stick_seek.h"
#include "strings.h"
#include "value_ranges.h"
#include "value_stick.h"
#include "video_format.h"
#include "viewpoint.h"
#include "viewpoint_stick.h"
#include "vr_input.h"
#include "vr_space.h"
#include "xmath.h"
#include "xr_context.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace {

constexpr float kTurnStep = kPi / 6;  // 30 degrees per A or D press

// While Settings' Controls waits for a new gesture's buttons, a press is
// only for that; the trigger alone still chooses on the menu (Cancel),
// and does nothing off it. Closing the menu stops waiting.
void takeGestureRecordingPresses(const ControllerState& raw, const MenuPanels& panel, Menu& menu,
                                 ControlInput& controlInput) {
  if (!panel.open) menu.stopRecordingGesture();
  if (panel.open && menu.recordingGesture())
    for (int h = 0; h < 2; ++h)
      for (int c = 0; c < kControls; ++c) {
        const uint32_t bit = 1u << c;
        const HandState& g = raw.hands[h];
        if (!(g.pressed & bit)) continue;
        float u, v, d;
        if (static_cast<Control>(c) == Control::Trigger && !(g.controls & ~bit) && g.poseValid &&
            menuHitTest(panel, menu, g.aimPosition, g.pointDir, u, v, d) >= 0)
          continue;
        controlInput.consume(h, static_cast<Control>(c));
      }
}

}  // namespace

const JobInput& FrameLoop::readControllers() {
  // --- Controller and keyboard input ---
  paired.update(settings);
  const ControllerState& raw = xr.input().controllers();
  // Grip held and a stick's click on the stars clears the rating.
  const auto grips = [&](int h) { return raw.hands[h].grip && !controlInput.taken(h); };
  if (panel.open && !menu.setupRunning() && (grips(0) || grips(1)))
    for (int h = 0; h < 2; ++h)
      if ((raw.hands[h].pressed & controlBit(Control::StickClick)) && !controlInput.taken(h) &&
          menu.clearRatingAtPointer())
        controlInput.consume(h, Control::StickClick);
  if (menu.setupRunning() && !appLock.locked()) setupInput.takeIntroPresses(raw);
  takeGestureRecordingPresses(raw, panel, menu, controlInput);
  // While setup shows what each button does, a press shows at once.
  const JobInput& jobs = controlInput.update(raw, paired.types(), settings.controls,
                                             menu.setupShowsControls() ? nullptr : &settings.gestures, now);
  const ControllerState& input = jobs.state;
  {
    // As held, also those consumed: recording a gesture consumes them.
    const uint32_t held[2] = {raw.hands[0].controls, raw.hands[1].controls};
    menu.setControlsHeld(held, jobs.lost);
  }
  const bool menuPressed = jobs.wasPressed(Job::Menu);
  if (menuPressed && !panel.open) chosenHand = jobs.pressedBy(Job::Menu);
  for (int h = 0; h < 2; ++h)
    if (input.hands[h].selectPressed) chosenHand = h;
  // While that hand has no position, the other one points. A drag ends where it was.
  const int otherHand = 1 - chosenHand;
  const bool stays = input.hands[chosenHand].poseValid || !input.hands[otherHand].poseValid || menu.dragging();
  const int pointer = stays ? chosenHand : otherHand;
  if (activeHand != pointer) {
    activeHand = pointer;
    panelFades.pointerMoved();
  }

  openedNow = false;
  if (appLock.locked()) {
    // The PIN's page stays open (over setup too); the menu button brings it in front.
    if (!panel.open || menuPressed || app.toggleMenu) {
      openedNow = !panel.open;
      panel.open = true;
      if (headValid) panel.placeInFrontOf(headPos, menuAt);
    }
  } else if (menu.setupRunning()) {
    SetupInput::Frame s;
    s.now = now;
    s.headValid = headValid;
    s.headPos = headPos;
    s.headRot = headRot;
    s.presence = xr.userPresence();
    const bool recenterAsked = recentering.takeBring();
    s.bring = menuPressed || jobs.wasPressed(Job::Recenter) || app.toggleMenu || recenterAsked;
    s.jobs = &jobs;
    s.controlsVersion = paired.version();
    s.bindings = &paired.bindings();
    openedNow = setupInput.update(s, panel);  // that press doesn't click
    if (!setupPlacement.waiting() && setupIntro.update(now)) {
      menu.dropSetupIntro();
      renderer.dropIntro();
      setupChoices.introPlayed = true;
      if (!setupForced) saveSetupChoices(setupChoices);
    }
    if (!kStandaloneHeadset) {
      int w = 0, h = 0;
      mirror.setCover(setupPlacement.waiting() ? menu.setupCue(Menu::SetupCue::Mirror, w, h)
                                               : nullptr);
    }
  } else {
    MenuOpeningInput request;
    request.headValid = headValid;
    request.startPage = startPage.waiting();
    request.videoEnded = session.menuAtEnd;
    request.pressed = menuPressed || app.toggleMenu;
    request.keyPicking = keyPick.picking();
    switch (menuOpening(request)) {
      case MenuOpening::StartPage:
        panel.open = true;
        panel.placeInFrontOf(headPos, menuAt);
        startPage.show(menu);
        break;
      case MenuOpening::AtVideoEnd:
        session.menuAtEnd = false;
        // Keep the page under the opening dialog if the previous video ends.
        if (!opening()) menu.showPlayedFrom();
        if (!panel.open && !menuDepth.waiting()) menuDepth.place({headPos, menuAt, now});
        break;
      case MenuOpening::CancelKeyPick:
        keyPick.end();
        break;
      case MenuOpening::Toggle:
        if (panel.open) {
          panel.open = false;
        } else if (menuDepth.waiting()) {
          menuDepth.cancel();  // pressed again before it opened
        } else {
          if (!opening()) menu.showMainPage();
          menuDepth.place({headPos, menuAt, now, headValid});
        }
        break;
      case MenuOpening::Leave: break;
    }
  }
  if (setupIntro.sounding() && headValid) setupIntro.listen(headPos, headRot, panel, menu);
  app.toggleMenu = false;
  return jobs;
}

void FrameLoop::runJobs(const JobInput& jobs) {
  buttonJobs.keepSeeThrough();
  // Locked: no job, pressed or held (Zoom, Peek at the room), but
  // Recenter, as its command (the R key's): it brings the PIN's page.
  if (appLock.locked()) {
    if (jobs.wasPressed(Job::Recenter)) execute({MenuCommand::Recenter, 1});
    peeking = chatPeeking = false;
    return;
  }
  // The buttons' other jobs, as the menu's or the strip's controls do
  // them. Menu and Recenter are above and below, Choose is the trigger's.
  // Not while setup's Your controllers shows what each does.
  practising = menu.setupShowsControls();
  chatPeeking = !practising && jobs.held[static_cast<int>(Job::ChatPeek)] != 0;
  for (int j = 0; j < kJobs && !practising; ++j) {
    const Job job = static_cast<Job>(j);
    const int hand = jobs.pressedBy(job);
    if (hand < 0 || job == Job::Recenter || job == Job::Choose) continue;
    if ((job == Job::PreviousVideo || job == Job::NextVideo) && opening()) continue;
    haptics.pulse(hand, 0.2f, 0.014);
    if (job == Job::SkipSection) {
      if (const auto offer = session.skipOffer()) execute(skipCommand(*offer));
      continue;
    }
    const JobInfo& info = jobInfo(job);
    const JobStrings& said = strings().jobs;
    if (job == Job::AfterVideo && session.live()) {
      say(said.notForLive);
      continue;
    }
    if ((info.needs == JobNeeds::File || info.needs == JobNeeds::Video) && !session.status().open) {
      say(said.nothingOpen);
      continue;
    }
    if (info.needs == JobNeeds::Video && photo) {
      say(said.notForPhotos);
      continue;
    }
    ButtonJobs::Context context;
    context.now = now;
    context.photo = photo;
    context.slideshow = session.slideshowSeconds > 0;
    context.passthroughAvailable = passthroughAvailable;
    context.alphaBlend = xr.alphaBlendSupported();
    context.roomReadable = passthrough.roomReadable;
    context.roomShown = passthrough.roomShown();
    context.roomMatched = passthrough.matched();
    context.afterVideo = session.afterVideo();
    context.canStep = session.canStep();
    context.stream = session.streamView();
    JobAction action = buttonJobs.press(job, hand, context);
    MenuCommand& c = action.command;
    // This needs the menu: done here.
    switch (job) {
      case Job::Stop:
        if (!panel.open && !menuDepth.waiting() && !menu.setupRunning())
          menuDepth.place({headPos, menuAt, now, headValid});
        break;
      case Job::DeleteVideo:
        // The file the strip shows (not one opened this frame); the
        // dialog is the menu's, its page shown first (showing a page
        // closes dialogs). Setup shows only its own panel; picking the
        // key's colour hides the dialog's, so it ends.
        if (menu.setupRunning()) {
          say(said.notInSetup);
          break;
        }
        if (!menu.canRequestDelete(running.currentFile)) {
          using D = MenuView::Deletable;
          const D d = menu.deletable();
          if (isLink(running.currentFile)) say(said.notForStreams);
          else if (isPartialDownload(running.currentFile)) say(said.notForDownloads);
          else if (d == D::NeedsSendToStash) say(said.deleteNeedsStash);
          else if (d == D::StashDown) say(strings().deletion.tipStashDown);
          else if (d == D::No) say(said.serverKeeps);
          break;
        }
        if (!panel.open && !menuDepth.waiting()) {
          menu.showMainPage();
          menuDepth.place({headPos, menuAt, now, headValid});
        }
        if (keyPick.picking()) keyPick.end();
        c = menu.requestDelete();
        break;
      case Job::Chat: case Job::ChatPeek: case Job::ChatBring:
        if (!relay.chat().empty()) break;
        say(strings().chat.none);
        c = {};
        break;
      // ChatGrab does these.
      case Job::ChatHold: case Job::ChatCarry: case Job::ChatLarger: case Job::ChatSmaller:
        if (relay.chat().empty()) say(strings().chat.none);
        else if (!settings.chat && !chatPeeking) say(strings().chat.needed);
        break;
      default: break;
    }
    if (!action.said.empty()) say(std::move(action.said));
    if (action.showOpacity) notices.opacityChanged(now);
    if (action.showRing != GestureValue::Count) gestureInput.show(action.showRing, now);
    if (c.type != MenuCommand::None) execute(c);
    // The switches whose change doesn't show by itself, as they are now.
    if (std::string text = buttonJobs.saidAfter(job, session.afterVideo()); !text.empty()) say(std::move(text));
  }
  peeking = !practising && jobs.held[static_cast<int>(Job::PeekRoom)] != 0;
  if (const GestureValue held = buttonJobs.holdJob(jobs, now); held != GestureValue::Count)
    gestureInput.show(held, now);
  // A button can switch between surround, flat and browsing before the
  // same frame's trigger and stick input.
  if (jobs.wasPressed(Job::Stop) || jobs.wasPressed(Job::PreviousVideo) || jobs.wasPressed(Job::NextVideo))
    chooseRoom();
  if (jobs.wasPressed(Job::Recenter) && !menu.setupRunning()) {
    recentering.askNow();
    haptics.pulse(-1, 0.3f, 0.020);
  }
}

void FrameLoop::handInput(const JobInput& jobs, const ControllerState& input) {
  dt = static_cast<float>(std::min(0.1, now - lastFrameTime));
  lastFrameTime = now;
  const Vec3 headUp = transformDir(rotation(headRot), {0.0f, 1.0f, 0.0f});
  listMode =
      panel.open && (menu.setupRunning() ? menu.setupScrolls() : menu.listOpen());
  for (int h = 0; h < 2; ++h) {
    const HandState& g = input.hands[h];
    float u, v, d;
    atMenu[h] = onMenu[h] =
        g.poseValid && menuHitTest(panel, menu, g.aimPosition, g.pointDir, u, v, d) >= 0;
  }

  {
    MenuGrab::Frame grabFrame;
    grabFrame.onMenu[0] = onMenu[0];
    grabFrame.onMenu[1] = onMenu[1];
    grabFrame.screenHeld = screenControl.holding() || roomSeats.moving();
    grabFrame.headValid = headValid;
    grabFrame.headPos = headPos;
    grabFrame.headUp = headUp;
    grabFrame.tilt = settings.menuTilt;
    menuGrab.update(input, grabFrame, panel);
  }
  // Locked: the PIN's page can be moved; the hands do nothing else (the
  // gestures, the flat screen, the key's colour, the picture's drag).
  if (appLock.locked()) {
    roomSeats.cancel();
    screenControl.reset();
    return;
  }

  chatTablet.handInput(jobs, xr.input().controllers(),
                       {now, dt, headValid, headPos, headRot, {onMenu[0], onMenu[1]}, false, panel.open},
                       controlInput, onMenu);

  // The gestures: buttons held and a twist of that wrist change a value.
  {
    GestureInput::Frame g;
    g.now = now;
    g.blocked = practising || (panel.open && menu.recordingGesture());
    g.lost = jobs.lost;
    for (int h = 0; h < 2; ++h) {
      g.types[h] = paired.types()[h];
      g.onMenu[h] = onMenu[h] || menuGrab.hand() == h;
    }
    gestureInput.update(input, settings.gestures, settings.controls, g, controlInput, gestureHost);
    stickSeek.followScrub(now);
  }

  // The seat gets the free pointer after gestures.
  if (roomSeats.active()) {
    const bool freePointer = panel.open && !openedNow && !onMenu[activeHand] && !menuGrab.hand() &&
                             !menu.setupRunning() && !setupPlacement.fading() &&
                             !menu.pinPageShown() && !menu.dialogOpen() && !menu.dragging() &&
                             !menu.recordingGesture() && !keyPick.picking() && !panelFades.returningDepth() &&
                             !gestureInput.active() && !gestureInput.claims(activeHand, Control::Trigger);
    if (!headValid || !input.focused) roomSeats.cancel();
    else roomSeats.update({now, freePointer ? &input.hands[activeHand] : nullptr,
                           pictureOpen && videoImage ? &shownPart : nullptr});
  } else if (pictureOpen && running.format.projection == Projection::Flat && videoImage && headValid) {
    // The trigger off the menu, a corner's handle (menu open) and stick up/down.
    ScreenControl::Frame screenFrame;
    screenFrame.headUp = headUp;
    screenFrame.shown = shownPart;
    screenFrame.dt = dt;
    screenFrame.now = now;
    screenFrame.menuOpen = panel.open;
    screenFrame.onMenu[0] = onMenu[0];
    screenFrame.onMenu[1] = onMenu[1];
    screenFrame.menuHeld = menuGrab.hand().has_value();
    screenFrame.sticksFree = !listMode;
    for (int h = 0; h < 2; ++h)
      screenFrame.triggerTaken[h] = gestureInput.claims(h, Control::Trigger);
    const bool wasHolding = screenControl.holding();
    if (screenControl.update(input, screenFrame, running.screen)) running.keepScreenSize();
    if (!wasHolding && screenControl.holding()) haptics.pulse(screenControl.hand(), 0.25f, 0.012);
  } else {
    screenControl.reset();
  }

  // Picking the key's colour.
  {
    KeyPick::Frame pickFrame;
    pickFrame.menuOpen = panel.open;
    pickFrame.activeHand = activeHand;
    pickFrame.onMenu[0] = onMenu[0];
    pickFrame.onMenu[1] = onMenu[1];
    pickFrame.headValid = headValid;
    pickFrame.peeking = peeking;
    pickFrame.leftEye = &xr.eye(0);
    pickFrame.laserLength = panelFades.laserLength();
    pickFrame.correction = &shownCorrection;
    pickFrame.frameAspect = frameAspect;
    keyPick.update(input, pickFrame, running);
  }
  keyPicking = keyPick.picking();

  // Trigger away from the menu: drag the 180°/360° picture around you.
  {
    PictureDrag::Frame dragFrame;
    dragFrame.noDrag = roomSeats.active() || screenControl.holding() ||
                       running.format.projection == Projection::Flat;
    dragFrame.menuHand = menuGrab.hand();
    for (int h = 0; h < 2; ++h) {
      dragFrame.onMenu[h] = onMenu[h];
      dragFrame.triggerTaken[h] = gestureInput.claims(h, Control::Trigger);
    }
    dragFrame.keyPicking = keyPicking;
    dragFrame.headValid = headValid;
    dragFrame.displayTime = xr.displayTime();
    turnDrag.update(input, dragFrame, running.screen);
  }
}

void FrameLoop::stickInput(const ControllerState& input) {
  if (appLock.locked()) return;  // the PIN's page has no keyboard, list or values
  // Either stick sideways seeks; up/down scrolls lists, else moves the
  // viewpoint or flat screen. With a grip held on 180°/360° video, both
  // ways move the viewpoint (height, sideways) instead. Only the dominant
  // axis counts. While the keyboard is up, sideways moves the text cursor
  // instead.
  const bool typing = panel.open && menu.textInputActive();
  const StickDirections left = stickDirections(input.hands[0]);
  const StickDirections right = stickDirections(input.hands[1]);
  if (cursorLeft.update(typing && (left.left || right.left), now)) menu.moveCursor(-1);
  if (cursorRight.update(typing && (left.right || right.right), now)) menu.moveCursor(1);
  {
    ValueStick::Frame valueFrame;
    valueFrame.now = now;
    valueFrame.menuOpen = panel.open;
    valueFrame.typing = typing;
    valueFrame.seeking = stickSeek.active();
    valueFrame.pointed = menu.pointedRow();
    if (const int steps = valueStick.update(input, valueFrame)) {
      const MenuCommand command = menu.stepValue(steps);
      if (command.type == MenuCommand::SetSeatedEyeHeight) hints.heightSliderChanged();
      execute(command);
    }
  }

  {
    ViewpointStick::Frame viewFrame;
    viewFrame.now = now;
    viewFrame.dt = dt;
    viewFrame.surround = running.format.projection != Projection::Flat && videoImage;
    viewFrame.seated = roomSeats.active() && scene.environment != Environment::None && !roomSeats.moving() &&
                       headValid && input.focused && !stickSeek.active() && !gestureInput.changing() &&
                       !practising && !menu.setupRunning() && !menu.dragging() && !menu.dialogOpen();
    viewFrame.sticksFree = !listMode && !typing && !valueStick.held();
    viewFrame.menuHeld = menuGrab.hand() >= 0;
    for (int h = 0; h < 2; ++h) viewFrame.onMenu[h] = atMenu[h];
    const ViewpointStick::Moves moves = viewpointStick.update(input, viewFrame);
    if (moves.heightSteps) {
      hints.heightShortcutUsed();
      const int cm = settings.seatedEyeHeight + moves.heightSteps * value_range::kSeatedEyeHeight.step;
      execute({MenuCommand::SetSeatedEyeHeight, static_cast<double>(cm)});
      say(std::string(strings().seatedEyeHeight) + (settings.seatedEyeHeight > 0 ? " +" : " ") +
          std::to_string(settings.seatedEyeHeight) + " cm");
    }
    // Its notice: an axis that moved, else one held at its limit.
    ViewAxis shown = ViewAxis::Count;
    for (int a = 0; a < kViewAxes; ++a) {
      if (moves.by[a] == 0) continue;
      const ViewAxis axis = static_cast<ViewAxis>(a);
      const float was = running.video.viewpoint[axis];
      execute({viewpointCommand(axis), (was + moves.by[a]) * kViewpointUnits});
      if (running.video.viewpoint[axis] != was || shown == ViewAxis::Count) shown = axis;
    }
    if (shown != ViewAxis::Count) notices.viewpointChanged(now, shown);
  }

  {
    StickSeek::Frame seekFrame;
    seekFrame.now = now;
    seekFrame.seekable = session.status().open && !photo;
    seekFrame.sticksTaken = typing || valueStick.held();
    for (int h = 0; h < 2; ++h) seekFrame.stickTaken[h] = viewpointStick.takesSideways(h);
    seekFrame.backKey = keys.seekBackKey;
    seekFrame.forwardKey = keys.seekForwardKey;
    seekFrame.skipSeconds = settings.skipSeconds;
    seekFrame.headValid = headValid;
    seekFrame.headPos = &headPos;
    seekFrame.menuAt = &menuAt;
    if (stickSeek.update(input, seekFrame)) session.userSeeked();
  }
  if (turnLeft.update(keys.turnLeftKey && !roomSeats.active(), now))
    running.screen.turn = wrapAngle(running.screen.turn - kTurnStep);
  if (turnRight.update(keys.turnRightKey && !roomSeats.active(), now))
    running.screen.turn = wrapAngle(running.screen.turn + kTurnStep);
  if (listMode) {
    ListScroll::Frame scrollFrame;
    scrollFrame.dt = dt;
    scrollFrame.valueStick = valueStick.held();
    scrollFrame.menuHand = menuGrab.hand();
    scrollFrame.screenHand = screenControl.hand();
    double rows = 0;
    if (listScroll.update(input, scrollFrame, rows)) menu.scroll(rows);
  } else {
    listScroll.reset();
  }
}

void FrameLoop::pointAtMenu(const HandState& hand) {
  panelFades.updateDepthReturn({now, headPos, headValid,
                                session.status().open && settings.menuDepth,
                                menu.draggingSlider() != MenuCommand::None || valueStick.held()});
  // Pointer ray against the menu panels; the nearer hit wins.
  rayOrigin = rayDir = hitPoint = {};
  hitU = 0, hitV = 0;
  hitPanelId = -1;
  pointing = panel.open && hand.poseValid && !setupPlacement.fading();
  if (pointing) {
    rayOrigin = hand.aimPosition;
    rayDir = hand.pointDir;
    float distance = 0;
    hitPanelId = menuHitTest(panel, menu, rayOrigin, rayDir, hitU, hitV, distance);
    if (hitPanelId >= 0) {
      hitPoint = rayOrigin + rayDir * distance;
      panelFades.hit(distance);
    }
  }
  hitPanel = hitPanelId >= 0;
}
