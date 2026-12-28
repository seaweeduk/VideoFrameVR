// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_loop.h"

#include "app_dirs.h"
#include "app_lock.h"
#include "autofocus.h"
#include "chat_tablet.h"
#include "control_map.h"
#include "controller_guide.h"
#include "controller_state.h"
#include "controls.h"
#include "decoder_rescue.h"
#include "relay_link.h"
#include "movietv_servers.h"
#include "deo_remote.h"
#include "diagnostics.h"
#include "eye_evidence.h"
#include "focus_settings.h"
#include "focus_target.h"
#include "gaze_guard.h"
#include "haptics.h"
#include "headset_battery.h"
#include "hints.h"
#include "key_pick.h"
#include "keyboard_input.h"
#include "launch_dialogs.h"
#include "media_server.h"
#include "menu.h"
#include "menu_command.h"
#include "menu_feel.h"
#include "menu_view.h"
#include "mirror_window.h"
#include "options.h"
#include "paired_controllers.h"
#include "panel_fades.h"
#include "passthrough.h"
#include "picture_bars.h"
#include "performance_readout.h"
#include "playback_session.h"
#include "quality.h"
#include "release_update.h"
#include "room_seats.h"
#include "run_log.h"
#include "running_video.h"
#include "screen_control.h"
#include "script_player.h"
#include "setting_commands.h"
#include "settings.h"
#include "sound.h"
#include "stash_commands.h"
#include "stereo_correction.h"
#include "stick_seek.h"
#include "strings.h"
#include "video_player.h"
#include "vr_input.h"
#include "vr_space.h"
#include "whats_new.h"
#include "xmath.h"
#include "xr_context.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

std::string serverNameNow(const Settings& settings, bool inSetup) {
  return inSetup || !settings.stash.enabled
             ? mediaServerNames(stashOwnStrings().stashSetup.orKind)
             : std::string(mediaServer(settings.stash.kind).name());
}

void FrameLoop::menuDialogs() {
  if (!appLock.locked()) decoderRescue.update({headValid, headPos, menuAt});
  if (panel.open && !loading) releaseUpdate.menuOpened();
  releaseUpdate.poll();
  const PanelFades::MenuChange menuChange = panelFades.followMenu();
  LaunchDialogs::Frame launchFrame;
  launchFrame.menuOpened = menuChange == PanelFades::MenuChange::Opened;
  launchFrame.menuOpen = panel.open;
  launchFrame.menuTaken = menu.setupRunning() || appLock.locked() || menu.pinPageShown();
  launchFrame.dialogOpen = menu.dialogOpen();
  launchFrame.updateAvailable = releaseUpdate.state() == ReleaseUpdate::State::Available;
  launchFrame.whatsNewOpen = menu.whatsNewOpen();
  LaunchDialogs::Steps launch = launchDialogs.update(launchFrame);
  if (launch.showLibraryWarning) menu.showLibraryWarning();
  if (launch.showUpdateSteamos) {
    menu.showUpdateSteamos();
    settings.updateSteamosSeen = true;
    saveSettings(settings);
  }
  if (launch.showUpdate) menu.showUpdate();
  // A development build's feel.conf is read again as the menu opens; as
  // it closes, nothing stays pointed.
  if (menuChange == PanelFades::MenuChange::Opened) reloadMenuFeel(configDir());
  if (menuChange == PanelFades::MenuChange::Closed) menu.menuClosed();
  if (launch.showWhatsNew)
    menu.showWhatsNew(std::move(*launch.showWhatsNew), settings.versionSeen, VIDEOFRAMEVR_VERSION);
  if (launch.versionSeen && markVersionSeen(settings.versionSeen)) saveSettings(settings);
  // Count closing the question, including quitting, as leaving updates manual.
  if (settings.relayUpdates == RelayUpdates::Unasked && relay.updated() && !appLock.hides("relay") && panel.open && !launchFrame.menuTaken &&
      releaseUpdate.state() != ReleaseUpdate::State::Downloading &&
      releaseUpdate.state() != ReleaseUpdate::State::Restarting && menu.askRelayUpdates()) {
    settings.relayUpdates = RelayUpdates::Manual;
    saveSettings(settings);
  }
  // An installed release restarts the app while the menu is open.
  if (panel.open && releaseUpdate.state() == ReleaseUpdate::State::Restarting && !app.quit) {
    std::printf("Update: restarting into %s\n", releaseUpdate.version().c_str());
    menu.showUpdate();
    releaseUpdate.restartAtExit();
    app.quit = true;
  }
  if (std::string name = serverNameNow(settings, menu.setupRunning() || appLock.hides("stash")); name != serverNamed) {
    serverNamed = std::move(name);
    setServerName(serverNamed);
    menu.languageChanged();
  }
  diagnostics.poll();
  // Software decoding the strip warns of, once it has lasted a second
  // (not a decoder restarting after a seek).
  if (photo || loading || !videoImage || player.counts().decoder != "no")
    softwareSince.reset();
  else if (!softwareSince)
    softwareSince = now;
  quality.pollUserPresets();
}

bool FrameLoop::opening() const { return movieTv.opening() || relay.opening(); }

void FrameLoop::updateMenu(const ControllerState& input, const HandState& hand,
                           const FocusSettings& focusSettings, const FocusInput& focusIn) {
  // Filled in place (Menu::nextView()): every field is set below, every
  // frame, as in a new view.
  MenuView& view = menu.nextView();
  view.releaseUpdate = releaseUpdate.state();
  view.releaseVersion = releaseUpdate.version();
  view.updateTotal = releaseUpdate.total();
  view.updateReceived = releaseUpdate.received();
  view.diagnostics = diagnostics.state();
  view.diagnosticsResult = diagnostics.result();
  view.crashedLastRun = previousRunCrashed() && view.diagnostics != DiagnosticsExport::State::Saved &&
                        view.diagnostics != DiagnosticsExport::State::Sent;
  view.playback = player.playback();
  if (player.canPlayAgain()) view.playback.paused = true;
  const bool sized = player.sized();
  view.decoder = sized ? player.counts().decoder : "";
  view.hwPixelFormat = sized ? player.counts().hwPixelFormat : "";
  view.hardwareAv1 = player.hardwareAv1();
  stickSeek.fill(view.playback);
  view.softwareDecoding = softwareSince && now - *softwareSince >= 1.0;
  view.scriptStatus = scripts.status();
  deoRemote.fill(view);
  relay.fill(view);
  chatTablet.fill(view);
  movieTv.fill(view);
  view.opening = opening() && !appLock.locked() && !menu.setupRunning();
  appLock.fill(view);
  // Not while the decoder's holders are found or it is freed: it opens again then.
  const LoadingNotice notice = session.loadingNotice(decoderRescue.busy());
  view.playbackFailed = player.failed() && loadingNoticeWarns(notice) ? std::optional(notice) : std::nullopt;
  view.videoWidth = photo ? photoWidth : sized ? player.width() : 0;
  view.videoHeight = photo ? photoHeight : sized ? player.height() : 0;
  if (photo) view.playback.title = session.title();
  view.passthroughAvailable = passthroughAvailable;
  view.passthrough = alphaPassthrough || keyPassthrough;
  keyPick.fill(view);
  view.opacityApplies = canBlend;
  fillSettings(view, settings);
  running.fill(view);
  roomSeats.fill(view);
  sound.fill(view);
  session.fill(view);
  // Only the open menu's strip takes a press. A held seek's strip has no pointer.
  if (!panel.open || !input.focused || !headValid || !videoImage || appLock.locked() ||
      menu.setupRunning() || stickSeek.stripShown(now))
    view.skip.reset();
  passthrough.fill(view, blended, roomMatching, now);
  pictureBars.fill(view);
  quality.fill(view);
  stashCommands.fill(view);
  if (appLock.hides("relay")) {  // as if it were off
    view.relay = false;
    view.relayStatus = {};
  }
  if (appLock.hides("stash")) {  // as if none was set up
    static const StashSettings none;
    static const std::vector<StashSettings> noOthers;
    view.stash = &none;
    view.otherServers = &noOthers;
  }
  headsetBattery.update(panel.open && settings.headsetBattery, now);
  headsetBattery.fill(view);
  view.focus.settings = focusSettings;
  view.focus.preferences = settings.focusPrefs;
  view.focus.own = running.video.hasFocus;
  view.focus.supported = stereoCorrectionSupported(running.format) && xr.eyeCount() == 2;
  view.focus.unavailable = !autofocus.available();
  view.focus.targetNotice = targetNotice(focusTargets.status());
  view.showPerformance = readout.shown();
  view.desktopPreview = mirror.active() ? std::optional{settings.desktopPreview} : std::nullopt;
  view.controls.type = paired.shownType(settings);
  view.setupBanner = setupBanner;
  view.appFps = readout.appFps();
  view.focus.headsetIpdTenthMm =
      focusIn.headValid
          ? 5 * static_cast<int>(std::lround(2000.0f * length(focusIn.rightEye - focusIn.leftEye)))
          : 0;
  const auto stripSkip = view.skip;
  menu.update(view);
  for (MenuCommand c = menu.takeCommand(); c.type != MenuCommand::None; c = menu.takeCommand()) execute(c);
  if (opts.startMenu == StartMenu::Seek && panel.open && !hitPanel) {
    // Back and forth along the seek bar every 20 seconds, as a hand looking for a scene would.
    const double fraction = 0.5 - 0.4 * std::cos(now * 2 * kPi / 20);
    menu.seekBarPoint(fraction, hitU, hitV);
    hitPanelId = kMain;
  }
  menu.setPointer(hitPanelId, hitU, hitV);
  keys.textInput = panel.open && menu.textInputActive();
  menu.typeText(keys.typed);
  for (; keys.backspaces > 0; --keys.backspaces) menu.backspace();
  if (keys.cursorSteps) menu.moveCursor(std::exchange(keys.cursorSteps, 0));
  if (keys.submit) execute(menu.submitText());
  if (keys.stopTyping) menu.stopEditing();
  keys.typed.clear();
  keys.submit = false;
  keys.stopTyping = false;
  // Trigger on the panel clicks it, except while the view dips to black.
  const bool moving = panelFades.returningDepth() || roomSeats.moving();
  const bool clicked = panel.open && hand.selectPressed && !openedNow && hitPanel && !moving;
  {
    // What the menu shows SteamVR's eye tracking of where the eyes are;
    // before the click, which may change the page.
    EyeEvidence::Input seen;
    seen.now = now;
    seen.enabled = settings.eyeTrackingClicks && xr.input().gaze().available;
    seen.trackerLooks = gazeGuard.panelLooks();
    seen.pointing = hitPanel && headValid && input.focused;
    seen.held = hand.select;
    seen.dragged = menu.dragging();
    if (seen.pointing) {
      if (seen.enabled) xr.input().followGaze();
      const Mat4 toHead = rotation(conjugate(headRot));
      seen.dot = transformDir(toHead, hitPoint - headPos);
      seen.onButton = panel.open && !panelFades.returningDepth() && menu.pointedButton();
      seen.pressed = clicked && seen.onButton;
      // The browser's and setup's panels are solid as far as they are
      // shown. Not the strip, which lies in front of the page (a smaller
      // radius): the room above its body is see-through, and its body too
      // low to count.
      const CurvedPanel on = panel.panel(menu, hitPanelId);
      if (seen.onButton && on.radius >= menu_geometry::kRadius && menu.heldFade() <= 0) {
        const float across = on.right - on.left, down = on.top - on.bottom;
        const float metres = std::min({(hitU - on.u0) * across, (on.u1 - hitU) * across,
                                       (hitV - on.v0) * down, (on.v1 - hitV) * down}) * on.scale;
        seen.inside = std::atan2(std::max(metres, 0.0f), length(seen.dot)) * 180 / kPi;
      }
      const GazeState& gaze = xr.input().gaze();
      seen.gazeTracked = xr.input().gazeFollowed() && gaze.valid && gaze.tracked;
      seen.gazeOrigin = transformDir(toHead, gaze.origin - headPos);
      seen.gazeDirection = transformDir(toHead, transformDir(rotation(gaze.orientation), Vec3{0, 0, -1}));
    }
    eyeEvidence.update(seen);
  }
  const int volume = sound.volume();
  const int height = settings.seatedEyeHeight;
  if (clicked) {
    const MenuCommand command = menu.click();
    // Buttons come from the last drawing. The offer may have gone
    // away or changed while the controller was pulling the trigger.
    if (command.type != MenuCommand::SkipSegment ||
        (stripSkip && stripSkip->generation == command.skipGeneration && menu.heldFade() == 0))
      execute(command);
  }
  // Sliders and lists follow the pointer while the trigger stays down; a
  // list's row is clicked on letting go, if the list was not dragged.
  if (moving) {
    menu.cancelDrag();
  } else {
    if (!input.focused) menu.cancelDrag();
    execute(menu.drag(panel.open && hand.select));
  }
  if (panel.open && volume != sound.volume()) hints.volumeChanged();
  if (panel.open && height != settings.seatedEyeHeight) {
    const auto row = menu.pointedRow();
    if (menu.draggingSlider() == MenuCommand::SetSeatedEyeHeight ||
        (row && row->type == MenuCommand::SetSeatedEyeHeight))
      hints.heightSliderChanged();
  }
  // Felt as on Steam's dashboard (SteamVR 1791331621 on the Frame), each a
  // single impulse: with the menu open, every pull of a trigger, on a
  // button or not; then what the menu felt on the pointing hand.
  if (panel.open)
    for (int h = 0; h < 2; ++h)
      if (input.hands[h].selectPressed) haptics.pulse(h, 0.2f, 0, 20);
  haptics.feel(menu.takeFeel(), activeHand);
  quality.afterMenu(menu.draggingSlider());
  session.updateFailureDialog(panel,
                              {headValid && !keyPicking && !hand.select && !appLock.locked(), headPos, menuAt});
}

void FrameLoop::showHints(const JobInput& jobs) {
  const auto chat = chatTablet.held();
  const bool seatPickerOpen = panel.open && roomSeats.hasSeatChoice();
  if (!hints.any(chat.has_value(), seatPickerOpen) || menu.setupRunning()) return;
  if (paired.version() != hintBindingsSeen) {
    hintBindingsSeen = paired.version();
    menu.setHintBindings(paired.bindings());
  }
  Hints::Frame f;
  f.now = now;
  f.allowed = !appLock.locked() && jobs.state.focused;
  f.menuOpen = panel.open;
  f.menuPressed = jobs.wasPressed(Job::Menu);
  f.volumeTwisted = gestureInput.changing() && gestureInput.gesture().value == GestureValue::Volume;
  f.seatPickerOpen = seatPickerOpen && headValid && !menu.dialogOpen() && !menu.pinPageShown();
  f.changingSeat = roomSeats.moving();
  f.dragging = menu.dragging();
  if (chat) {
    f.held = Hint::Chat;
    const auto stick = stickDirections(xr.input().controllers().hands[chat->hand]);
    if (stick.left || stick.right || stick.up || stick.down) f.stickUsed = Hint::Chat;
  } else if (videoImage && !photo && !roomSeats.active() && running.format.projection == Projection::Flat) {
    if (screenControl.shownAt() == now && screenControl.shown() == GestureValue::ScreenDistance)
      f.stickUsed = Hint::Screen;
    if (screenControl.carrying() && !listMode && !jobs.state.hands[0].grip && !jobs.state.hands[1].grip)
      f.held = Hint::Screen;
  }
  const Hint shown = hints.update(f, paired.bindings());
  if (shown != Hint::Count) hintTexture = menu.drawHint(shown, hintW, hintH);
}
