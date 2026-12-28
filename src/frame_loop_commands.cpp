// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "frame_loop.h"

#include "app_lock.h"
#include "chat_tablet.h"
#include "colour_balance.h"
#include "relay_link.h"
#include "movietv_servers.h"
#include "control_map.h"
#include "controls.h"
#include "decoder_rescue.h"
#include "diagnostics.h"
#include "file_util.h"
#include "first_run.h"
#include "gesture_input.h"
#include "haptics.h"
#include "hints.h"
#include "key_pick.h"
#include "keyboard_input.h"
#include "library.h"
#include "library_index.h"
#include "menu.h"
#include "menu_command.h"
#include "menu_opening.h"
#include "mirror_window.h"
#include "notices.h"
#include "offline.h"
#include "paired_controllers.h"
#include "panel_fades.h"
#include "passthrough.h"
#include "picture_bars.h"
#include "performance_readout.h"
#include "playback_session.h"
#include "quality.h"
#include "recentering.h"
#include "release_update.h"
#include "room_seats.h"
#include "running_video.h"
#include "screen_control.h"
#include "script_player.h"
#include "see_through.h"
#include "seek_preview.h"
#include "setting_commands.h"
#include "settings.h"
#include "setup_placement.h"
#include "sound.h"
#include "stash.h"
#include "stash_commands.h"
#include "stick_seek.h"
#include "strings.h"
#include "subtitles.h"
#include "video_format.h"
#include "video_memory.h"
#include "video_player.h"
#include "viewpoint.h"
#include "vr_space.h"
#include "xr_context.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

void FrameLoop::say(std::string text) {
  notices.say(std::move(text), glfwGetTime());
}

void FrameLoop::hideSetupBanner() {
  setupBanner = false;
  if (!settings.setupBanner) return;
  settings.setupBanner = false;
  saveSettings(settings);
}

// Keep the browser open on its sources, unless a launch option chose a page.
void FrameLoop::finishSetup(bool finished) {
  movieTv.handle({MenuCommand::StopSetupScan});
  std::unique_ptr<CairoCanvas> page = menu.endSetup(finished);
  if (panel.open) panelFades.endSetup(std::move(page));
  hints.begin();
  mirror.setCover(nullptr);
  setupPlacement = {};
  const std::string& language = setupChoices.language;
  setupBanner = false;
  if (setupForced) {
    relay.finishForcedSetup(finished);
    holdSettings(false);
    Settings saved = loadSettings();
    if (finished) {
      // On a new profile --first-run held the initial appearance save too.
      saved.pointer = settings.pointer;
      saved.environment = settings.environment;
      saved.showHiddenItems = settings.showHiddenItems;
    }
    if (!finished) {
      settings.stash = saved.stash;
      settings.otherServers = saved.otherServers;
      settings.relay = saved.relay;
    }
    if (!finished || (!stash && settings.stash.enabled)) stashCommands.restart();
    if (finished && !language.empty()) {
      saved.language = settings.language = language;
    } else {
      setLanguage(settings.language);
      menu.languageChanged();
    }
    if (finished) {
      saved.stash = settings.stash;
      saved.otherServers = settings.otherServers;
      saved.relay = settings.relay;
      saveSettings(saved);
    }
    libraryIndex.start();
  } else {
    if (!language.empty()) settings.language = language;
    settings.setupBanner = false;
    saveSettings(settings);
    endSetup();
  }
  if (stash && (!setupForced || finished))
    menu.findStashFolders(true, finished ? setupChoices.places : std::vector<std::string>());
  else
    menu.findStashFolders(false);
  std::printf("Setup: %s, quality preset %s\n", finished ? "finished" : "set up later",
              performancePresetName(settings.performancePreset));
  if (startPage.waiting()) startPage.show(menu);
  panel.open = true;
  recentering.anchorAgain();
}

void FrameLoop::execute(const MenuCommand& c) {
  if (appLock.handle(c)) {  // its own, and while locked all but a few
    if (c.type == MenuCommand::LockSources) {  // what plays goes too, and what was about to
      relay.handle(c, session);
      movieTv.handle(MenuCommand{MenuCommand::CancelOpen});
      session.closeHidden();
    }
    return;
  }
  // A newer play press cancels the other source's pending lookup too.
  if (c.type == MenuCommand::PlayMovieTv || c.type == MenuCommand::OpenRelayItem || c.type == MenuCommand::Quit)
    session.cancelPendingOpen();
  const bool handled = movieTv.handle(c);
  if (c.type == MenuCommand::None) return;
  if (c.type == MenuCommand::ToggleRelay && !relay.allowToggle(c, session)) return;
  if (relay.handle(c, session) || applySettingCommand(c, settings) || paired.handle(c, settings) ||
      handled || quality.handle(c, player) || sound.handle(c) || session.handle(c))
    return;
  const float height = running.screen.size.height;
  if (running.handle(c, passthrough, session.status().open)) {
    if (running.screen.size.height != height) screenControl.showSize(now);
    return;
  }
  if (passthrough.handle(c) || stashCommands.handle(c) || keyPick.handle(c, running) ||
      decoderRescue.handle(c) || subtitles.handle(c) ||
      seekPreview.handle(c, settings) || pictureBars.handle(c) || roomSeats.handle(c, now) ||
      diagnostics.handle(c, settings) || chatTablet.handle(c) || hints.handle(c))
    return;
  switch (c.type) {
    case MenuCommand::Paste: menu.typeText(clipboardText(input)); break;
    case MenuCommand::Recenter:
      if (c.value == 1) recentering.askNow();
      else recentering.askAfterCountdown(glfwGetTime());
      break;
    case MenuCommand::ToggleMenu: app.toggleMenu = true; break;
    case MenuCommand::SetLanguage:
      if (menu.setupRunning()) {  // shown at once, kept when setup ends
        setupChoices.language = languageCode(static_cast<int>(c.value));
        setLanguage(setupChoices.language);
        menu.languageChanged();
        if (!setupForced) saveSetupChoices(setupChoices);
        break;
      }
      settings.language = languageCode(static_cast<int>(c.value));
      setLanguage(settings.language);
      menu.languageChanged();
      saveSettings(settings);
      break;
    case MenuCommand::EndSetup:
      if (menu.setupRunning()) finishSetup(c.value == 1);
      break;
    case MenuCommand::SetupPlaces: {
      if (!menu.setupRunning()) break;
      setupChoices.places.clear();
      for (size_t at = 0; at < c.path.size();) {
        const size_t line = std::min(c.path.find('\n', at), c.path.size());
        if (line > at) setupChoices.places.push_back(c.path.substr(at, line - at));
        at = line + 1;
      }
      if (!setupForced) saveSetupChoices(setupChoices);
      break;
    }
    case MenuCommand::DismissSetupBanner:
      hideSetupBanner();
      break;
    case MenuCommand::ToggleShowPerformance:
      readout.toggle(settings, player, glfwGetTime());
      break;
    case MenuCommand::ToggleScripts:
    case MenuCommand::SetScriptAddress:
    case MenuCommand::SetScriptOffset:
    case MenuCommand::SetScriptRangeLow:
    case MenuCommand::SetScriptRangeHigh:
      changeScripts(c, settings);
      scripts.configure(settings.scripts);
      offline.setScripts(settings.scripts.enabled);
      break;
    case MenuCommand::Quit: app.quit = true; break;
    case MenuCommand::OpenFile:
    case MenuCommand::OpenFileAt:
    case MenuCommand::Open:
      session.open(openRequest(c));
      panel.open = false;
      session.openedByHand(c);
      break;
    case MenuCommand::DownloadReleaseUpdate: releaseUpdate.download(); break;
    case MenuCommand::None: break;
    // Handled above by their owners, listed so that -Wswitch names a command
    // handled nowhere.
    // DiagnosticsExport
    case MenuCommand::SaveDiagnostics: case MenuCommand::SendDiagnostics:
    // RoomSeats
    case MenuCommand::UseRecommendedSeat:
    case MenuCommand::SetSeatedEyeHeight:
    // Hints
    case MenuCommand::ToggleShowHints:
    // applySettingCommand
    case MenuCommand::SetAccent: case MenuCommand::SetAccentHue:
    case MenuCommand::SetAccentBrightness: case MenuCommand::SetAccentSaturation:
    case MenuCommand::SetPointerColour: case MenuCommand::SetPointerHue:
    case MenuCommand::SetPlaybackEnvironment:
    case MenuCommand::SetEnvironment: case MenuCommand::ToggleAdvancedSettings:
    case MenuCommand::SetKeyboardLayout:
    case MenuCommand::ToggleMotion: case MenuCommand::SetMotionDistance:
    case MenuCommand::ToggleResume: case MenuCommand::ToggleEndTime: case MenuCommand::SetDownloadsTo:
    case MenuCommand::ToggleEyeTrackingClicks:
    case MenuCommand::ToggleThumbnails: case MenuCommand::ToggleHiddenItems:
    case MenuCommand::SetSkipSeconds:
    case MenuCommand::SetBigSkipSeconds: case MenuCommand::ToggleVibration:
    case MenuCommand::ToggleControllerModels: case MenuCommand::ToggleMenuDepth:
    case MenuCommand::SetMenuNearest: case MenuCommand::ToggleMenuTilt:
    case MenuCommand::SetMenuDistance:
    case MenuCommand::ToggleShowWhatsNew: case MenuCommand::ToggleHeadsetBattery:
    case MenuCommand::ToggleFloatingSubtitles: case MenuCommand::ToggleDesktopPreview:
    case MenuCommand::ToggleSmoothRooms:
    case MenuCommand::ToggleCurvedSubtitles:
    case MenuCommand::SetStashSections: case MenuCommand::SetStashFormat:
    case MenuCommand::SetStashScenesSort: case MenuCommand::SetStashPerformersSort:
    case MenuCommand::SetStashStudiosSort: case MenuCommand::ToggleFreeDecoder:
    case MenuCommand::ToggleRemoteControl: case MenuCommand::ToggleSeekPreview3d:
    case MenuCommand::ToggleRelay: case MenuCommand::ToggleRelayUpdates: case MenuCommand::SetTwitchMuted:
    case MenuCommand::ToggleChat: case MenuCommand::SetChatTextSize:
    // ChatTablet
    case MenuCommand::BringChat:
    // PairedControllers
    case MenuCommand::SetButtonJob: case MenuCommand::RestoreButton:
    case MenuCommand::ResetButtons: case MenuCommand::AddGesture:
    case MenuCommand::ChangeGesture: case MenuCommand::RemoveGesture:
    case MenuCommand::RestoreGestures:
    // Quality
    case MenuCommand::ToggleTvGamma: case MenuCommand::ToggleDeinterlace: case MenuCommand::ToggleVideoMipmaps:
    case MenuCommand::SetVideoMipmaps:
    case MenuCommand::SetAntiShimmer: case MenuCommand::SetVideoResolution:
    case MenuCommand::SetFoveation: case MenuCommand::SetRefreshRate:
    case MenuCommand::ApplyPreset: case MenuCommand::ListUserPresets:
    case MenuCommand::SaveUserPreset: case MenuCommand::ApplyUserPreset:
    case MenuCommand::RenameUserPreset: case MenuCommand::DeleteUserPreset:
    case MenuCommand::MoveUserPreset: case MenuCommand::ToggleShowFoveation:
    case MenuCommand::SetSharpBins:
    case MenuCommand::ToggleFoveationRing: case MenuCommand::SetFoveationOutside:
    case MenuCommand::ToggleToneLook: case MenuCommand::ToggleFrameReuse:
    // Sound
    case MenuCommand::SetVolume: case MenuCommand::StepVolume: case MenuCommand::ToggleMute:
    case MenuCommand::SetMaxVolume: case MenuCommand::SetAudioOffset:
    case MenuCommand::ToggleSpatialAudio: case MenuCommand::SetSoundstageWidth:
    case MenuCommand::SetRoomEffect:
    case MenuCommand::ToggleRoomReflections: case MenuCommand::ToggleReduceLoud:
    case MenuCommand::SetDialogueBoost: case MenuCommand::SetSurroundLevel:
    case MenuCommand::SetLfeLevel:
    // PlaybackSession
    case MenuCommand::ToggleSponsorBlock: case MenuCommand::ResetSponsorBlock: case MenuCommand::SetSponsorBlock:
    case MenuCommand::TogglePause: case MenuCommand::SetPaused: case MenuCommand::Stop:
    case MenuCommand::Seek: case MenuCommand::FrameStep: case MenuCommand::StepRating:
    case MenuCommand::SeekTo: case MenuCommand::SkipSegment:
    case MenuCommand::CycleLoop: case MenuCommand::GoToLive:
    case MenuCommand::PreviousVideo: case MenuCommand::NextVideo: case MenuCommand::SetProjection:
    case MenuCommand::SetStereo: case MenuCommand::SetPacking: case MenuCommand::SetSlideshow:
    case MenuCommand::SetAfterVideo: case MenuCommand::SetStreamHeight: case MenuCommand::ChangeStream:
    case MenuCommand::SelectAudio: case MenuCommand::SelectSubtitle: case MenuCommand::LoadSubtitle:
    case MenuCommand::RequestDelete: case MenuCommand::CancelDelete: case MenuCommand::DeleteFile:
    // RunningVideo
    case MenuCommand::SetVideoAudioTrim: case MenuCommand::SetVideoDialogueBoost:
    case MenuCommand::SetVideoReduceLoud: case MenuCommand::ResetVideoAudio:
    case MenuCommand::SetBrightness: case MenuCommand::SetContrast:
    case MenuCommand::SetSaturation: case MenuCommand::SetWarmth: case MenuCommand::SetTint:
    case MenuCommand::SetExposure: case MenuCommand::SetOpacity: case MenuCommand::SetZoom:
    case MenuCommand::ResetPicture: case MenuCommand::SetOriginForward:
    case MenuCommand::SetOriginUp: case MenuCommand::SetOriginRight:
    case MenuCommand::SetScreenDistance: case MenuCommand::SetScreenHeight:
    case MenuCommand::SetScreenCurve: case MenuCommand::SetScreenElevation:
    case MenuCommand::ResetScreen: case MenuCommand::SetSharpen:
    case MenuCommand::TogglePackedMask: case MenuCommand::ToggleSecondLayer:
    case MenuCommand::ToggleGreenScreen: case MenuCommand::SetKeyStrength:
    case MenuCommand::SetKeySoftness: case MenuCommand::SetKeySpill:
    case MenuCommand::SetKeyShrink: case MenuCommand::SetKeyBackground:
    case MenuCommand::ResetPassthrough: case MenuCommand::SetFocus:
    case MenuCommand::TogglePassthrough:
    // Passthrough
    case MenuCommand::ToggleMatchRoom: case MenuCommand::ReadRoomAgain:
    case MenuCommand::SetMatchColour: case MenuCommand::SetMatchBrightness:
    case MenuCommand::ToggleAutoPassthrough: case MenuCommand::ToggleKeyGreen:
    // StashCommands
    case MenuCommand::UseServer: case MenuCommand::ForgetServer: case MenuCommand::SetStashServer:
    case MenuCommand::SetStashFolders: case MenuCommand::ToggleStashCovers:
    case MenuCommand::ToggleStashTitles: case MenuCommand::ToggleStashMalePerformers:
    case MenuCommand::SyncStash: case MenuCommand::ToggleStashWriteBack:
    // AppLock
    case MenuCommand::SetPin: case MenuCommand::ChangePin: case MenuCommand::RemovePin:
    case MenuCommand::CancelPin: case MenuCommand::EnterPin: case MenuCommand::ManageLock:
    case MenuCommand::ChooseSources: case MenuCommand::UnlockSources: case MenuCommand::LockSources:
    // KeyPick
    case MenuCommand::PickKeyColour: case MenuCommand::CancelKeyPick:
    // DecoderRescue
    case MenuCommand::FreeDecoder:
    // Subtitles
    case MenuCommand::SetSubtitleSize: case MenuCommand::SetSubtitleRaise:
    case MenuCommand::SetSubtitleDistance:
    // SeekPreview
    case MenuCommand::ToggleSeekPreview:
    // PictureBars
    case MenuCommand::ToggleHideBars:
    // MovieTvServers
    case MenuCommand::DeleteMovieTv:
    case MenuCommand::PlayMovieTv: case MenuCommand::RateMovieTv: case MenuCommand::MarkMovieTv:
    case MenuCommand::ScanSetupServers: case MenuCommand::StopSetupScan:
    case MenuCommand::FavoriteMovieTv: case MenuCommand::DiscoverMovieTv: case MenuCommand::CheckMovieTv:
    case MenuCommand::SetMovieTvStream: case MenuCommand::SetMovieTvMode: case MenuCommand::DownloadMovieTv:
    case MenuCommand::SetMovieTvSkipIntro: case MenuCommand::SetMovieTvSkipCredits:
    case MenuCommand::SignInMovieTv: case MenuCommand::ChooseMovieTv: case MenuCommand::CancelMovieTv:
    case MenuCommand::RenameMovieTv: case MenuCommand::RelinkMovieTv:
    case MenuCommand::ToggleMovieTv: case MenuCommand::RetryMovieTv: case MenuCommand::ForgetMovieTv:
    case MenuCommand::ClearMovieTvPictures: case MenuCommand::RetryMovieTvSave:
    // MovieTvServers and RelayLink
    case MenuCommand::CancelOpen:
    // RelayLink
    case MenuCommand::BrowseRelay:
    case MenuCommand::EnterRelayCode:
    case MenuCommand::ForgetRelay: case MenuCommand::PairRelayAgain: case MenuCommand::PreferRelay:
    case MenuCommand::ChooseRelay: case MenuCommand::OpenRelayItem: case MenuCommand::SearchRelay:
    case MenuCommand::SetRelaySharing: case MenuCommand::RetryRelaySave:
    case MenuCommand::CheckRelayRelease: case MenuCommand::InstallRelay: case MenuCommand::CancelRelayInstall:
    case MenuCommand::RemoveLocalRelay:
    case MenuCommand::OpenRelaySources: case MenuCommand::SubmitRelaySource:
    case MenuCommand::CloseRelaySources:
    case MenuCommand::VisitRelay: case MenuCommand::ChooseLocalRelay: case MenuCommand::RetryRelayTools:
    case MenuCommand::RetryLocalSync: case MenuCommand::RecoverRelayItem:
      break;
  }
}

void FrameLoop::installGestureHost() {
  // The gestures' values: read and set as the menu's sliders set them (their
  // commands), and why one can't change now, as the buttons' jobs say it.
  gestureHost.why = [this](GestureValue v) -> const char* {
    using V = GestureValue;
    const JobStrings& said = strings().jobs;
    const PlaybackStatus status = session.status();
    switch (gestureValueInfo(v).where) {
      case GestureWhere::Anywhere: break;
      case GestureWhere::File:
        if (!status.open) return said.nothingOpen;
        break;
      case GestureWhere::Video:
        if (!status.open) return said.nothingOpen;
        if (status.photo) return said.notForPhotos;
        break;
      case GestureWhere::Surround:
        if (!status.open) return said.nothingOpen;
        if (running.format.projection == Projection::Flat) return said.notForFlat;
        break;
      case GestureWhere::Flat:
        if (!status.open) return said.nothingOpen;
        if (running.format.projection != Projection::Flat) return said.flatOnly;
        if (running.fixedScreen(status.open)) return strings().fixedScreen;
        break;
    }
    switch (v) {
      case V::Opacity:
        if (!xr.alphaBlendSupported()) return said.noRoom;
        if (peeking) return "";  // the video isn't seen
        break;
      case V::MatchBrightness:
      case V::MatchColour:
        // Where the menu shows them: Match the room on, the room shown.
        if (!passthrough.roomReadable) return said.notOnHeadset;
        if (!passthrough.roomShown()) return said.needsPassthrough;
        if (!passthrough.matched()) return strings().gestures.needsMatchRoom;
        break;
      case V::KeyStrength:
      case V::KeyEdges:
      case V::KeySpill:
      case V::KeyShrink:
        if (!xr.alphaBlendSupported() && !roomKeyed()) return said.noRoom;
        if (running.format.projection == Projection::Flat) return said.notForFlat;
        if (!running.video.passthrough) return said.needsPassthrough;
        if (packedMask(running.currentFile, running.video) && maskFormat(running.format)) return said.ownMask;
        if (!running.video.greenScreen.on) return strings().gestures.needsRemoveBackground;
        // As the menu hides their sliders: Automatic found nothing to remove.
        if (!running.video.keyRemoves()) return strings().gestures.nothingRemoved;
        break;
      case V::Scrub:
        if (player.loading() || stickSeek.active()) return "";
        // A live stream's, along what its cache holds, once known.
        if (player.live().on() ? !player.live().span() : player.playback().duration <= kSeekEndMargin) return "";
        break;
      case V::Rating:
        if (!session.recognised())
          return isPartialDownload(running.currentFile) ? said.notForDownloads : said.notForStreams;
        if (!library.available()) return said.ratingsLocked;
        if (!library.known(running.currentFile)) return "";  // its rating isn't read yet
        break;
      default: break;
    }
    return nullptr;
  };
  gestureHost.read = [this](GestureValue v) -> double {
    using V = GestureValue;
    const ColourBalance& balance =
        passthrough.balance(passthrough.matched() && passthrough.roomShown());
    const KeySliders& key = running.video.keySliders();
    switch (v) {
      case V::Volume: return sound.volume();
      case V::AudioOffset: return sound.audioOffsetMs();
      case V::Opacity: return running.video.opacity;
      case V::MatchBrightness: return settings.matchBrightness;
      case V::MatchColour: return settings.matchColour;
      case V::KeyStrength: return key.strength;
      case V::KeyEdges: return key.softness;
      case V::KeySpill: return key.spill;
      case V::KeyShrink: return key.shrink;
      case V::Brightness: return running.video.brightness;
      case V::Contrast: return running.video.contrast;
      case V::Saturation: return running.video.saturation;
      case V::Warmth: return balance.warmth;
      case V::Tint: return balance.tint;
      case V::Exposure: return balance.exposure;
      case V::Sharpen: return settings.sharpen;
      case V::Zoom: return running.video.zoom * 100.0;
      case V::Viewpoint:
      case V::ViewpointHeight:
      case V::ViewpointSideways: return running.video.viewpoint[viewAxis(v)] * kViewpointUnits;
      case V::ScreenDistance: return running.screen.size.distance * 100.0;
      case V::ScreenHeight: return running.screen.size.height * 100.0;
      case V::ScreenCurve: return running.screen.size.curve * 100.0;
      case V::ScreenElevation: return running.screen.size.elevation * 100.0;
      case V::Scrub: return stickSeek.scrubValue();
      case V::Rating: return library.record(running.currentFile).rating * 2.0;
      case V::ScriptTiming: return settings.scripts.offsetMs;
      case V::SubtitleSize: return settings.subtitleSize;
      case V::SubtitleRaise: return settings.subtitleRaise;
      case V::SubtitleDistance: return settings.subtitleDistance;
      case V::Count: break;
    }
    return 0;
  };
  gestureHost.write = [this](GestureValue v, double value) {
    if (v == GestureValue::Scrub) {
      stickSeek.scrubTo(value);
    } else if (v == GestureValue::Rating) {
      // As Rating up and down do, by half stars.
      const int now = static_cast<int>(std::lround(library.record(running.currentFile).rating * 2));
      menu.stepRating(running.currentFile, static_cast<int>(std::lround(value)) - now);
    } else {
      execute({gestureValueInfo(v).command, value});
    }
  };
  gestureHost.range = [this](GestureValue v, double& least, double& most) {
    if (v == GestureValue::Volume) most = sound.most();
    if (v != GestureValue::Scrub) return;
    least = 0;
    most = std::max(0.0, player.playback().duration - kSeekEndMargin);
    const double at = player.playback().position;
    if (player.live().on()) {
      least = player.live().clamp(-1e9, at).value_or(at);
      most = player.live().clamp(1e9, at).value_or(at);
    }
  };
  gestureHost.began = [this](GestureValue v) {
    if (v != GestureValue::Scrub) return;
    stickSeek.beginScrub(glfwGetTime());
    session.userSeeked();
  };
  gestureHost.ended = [this](GestureValue v, bool released) {
    if (v != GestureValue::Scrub) return;
    stickSeek.endScrub(released);
  };
  gestureHost.say = [this](const char* text) { say(text); };
  gestureHost.buzz = [this](int hand, float amplitude, double seconds) { haptics.pulse(hand, amplitude, seconds); };
}
