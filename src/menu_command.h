// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "open_request.h"

#include <cstdint>
#include <memory>
#include <string>

namespace relay { struct SourcesPage; struct BrowseAction; }
enum class ViewAxis : uint8_t;  // viewpoint.h
struct MovieTvLogin;
class MovieTvDeleteReview;
struct MovieTvPlay;
struct StreamChange;
struct StreamSetting;

// Something the menu asks the app to do.
struct MenuCommand {
  enum Type { None, TogglePause, Seek, SeekTo, SkipSegment, ToggleMute, PreviousVideo, NextVideo,
              SetProjection, SetStereo, Recenter, OpenFile, SelectAudio,
              SelectSubtitle, LoadSubtitle, ToggleFloatingSubtitles, ToggleCurvedSubtitles,
              SetVolume,
              StepVolume,  // the volume a step up (value 1) or down (-1), as + and - do
              SetMaxVolume,    // the highest the volume goes: one of kMaxVolumes, percent
              SetAudioOffset,  // milliseconds the sound plays earlier (later if negative)
              ToggleSpatialAudio,  // head-tracked speakers on the flat projection
              SetSoundstageWidth, SetRoomEffect,  // value: front spacing or reflected sound, percent
              ToggleRoomReflections, ToggleReduceLoud,
              SetDialogueBoost,  // value: 0, 1 or 2 steps of 3 dB
              SetSurroundLevel, SetLfeLevel,  // value: dB
              SetVideoAudioTrim,  // value: milliseconds in addition to the device offset
              SetVideoDialogueBoost, SetVideoReduceLoud,  // value: boost steps or 0/1; -1 follows default
              ResetVideoAudio,
              RequestDelete,
              DeleteFile, CancelDelete, Quit, SetBrightness,
              SetContrast, SetSaturation, SetZoom, ResetPicture, Paste,
              SetAccent, SetAccentHue, SetAccentBrightness, SetAccentSaturation,
              SetPointerColour, SetPointerHue,
              SetSlideshow, SetAfterVideo, SetStreamHeight, ChangeStream,
              SetPlaybackEnvironment,  // value: an Environment, or -1 to follow browsing
              SetEnvironment,  // browsing: value, an Environment
              UseRecommendedSeat,  // no payload: move to the current room's default seat
              SetSeatedEyeHeight,  // value: centimetres relative to the seat's eye level
              SetSubtitleSize,
              SetSubtitleRaise, SetSubtitleDistance, TogglePassthrough, ToggleGreenScreen,
              SetKeyStrength, SetKeySoftness, SetKeySpill, SetKeyShrink,
              SetKeyBackground,  // the key removes this KeySource (Automatic or GreenScreen)
              PickKeyColour, CancelKeyPick,  // ... or a colour pointed at: start or cancel that
              ResetPassthrough,
              SetPacking, ToggleVideoMipmaps,
              SetVideoMipmaps,  // value: a VideoMipmaps (Off, 2D only, All videos)
              SetAntiShimmer, SetSharpen, SetVideoResolution,
              SetFoveation, ToggleShowFoveation, ToggleEyeTrackingClicks, SetSharpBins, ToggleFoveationRing,
              SetFoveationOutside, ToggleAdvancedSettings, SetRefreshRate, SetFocus,
              ToggleMotion, SetMotionDistance, ToggleResume, ToggleEndTime, ToggleToneLook, ToggleFrameReuse, Stop,
              ToggleTvGamma, ToggleDeinterlace, ToggleSeekPreview, ToggleSeekPreview3d, ToggleThumbnails, ToggleHiddenItems,
              ToggleShowPerformance, SetScreenDistance,
              SetScreenHeight, SetScreenCurve, ResetScreen, SetOriginForward, SetOpacity,
              SetWarmth, SetTint, SetExposure, ToggleMatchRoom, ReadRoomAgain,
              SetMatchColour, SetMatchBrightness,
              ToggleAutoPassthrough, ToggleKeyGreen, ToggleVibration,
              // The menu over 3D video in front of what is behind it
              // (menu_depth.h), and no nearer than `value` centimetres.
              ToggleMenuDepth, SetMenuNearest,
              ToggleMenuTilt,  // the menu opens tilted as the head is, or upright (menuFrame)
              SetMenuDistance,  // centimetres the menu opens at (value)
              // Stash (docs/stash.md): on or off, its server, its switches,
              // its folders here, Sync now, and the format the Scenes page
              // shows. UseServer: which kind of media server is used, or none.
              UseServer, ForgetServer, SetStashServer, SetStashFolders, ToggleStashCovers, ToggleStashTitles,
              ToggleStashMalePerformers, SyncStash, SetStashFormat,
              ToggleStashWriteBack, SetStashSections, SetStashScenesSort, SetStashPerformersSort,
              SetStashStudiosSort, SetLanguage, DownloadReleaseUpdate,
              // Discover, Check and SignIn: login. ChooseMovieTv: choice id in path.
              // Relink, Toggle, Retry, Forget, Clear and SetMovieTvMode: saved server id in path.
              // SignIn, Choose and SetMovieTvMode: option is a MovieTvMode
              // (0 local, 1 direct, 2 allow relay; token sign-in 0 or 1, other sign-ins 0).
              // Forget: option 0 keeps offline copies, 1 removes them after confirmation.
              DiscoverMovieTv, CheckMovieTv, SignInMovieTv, ChooseMovieTv, CancelMovieTv, ToggleMovieTv,
              RenameMovieTv, RelinkMovieTv, RetryMovieTv, ForgetMovieTv, ClearMovieTvPictures, RetryMovieTvSave,
              PlayMovieTv, DownloadMovieTv, RateMovieTv, MarkMovieTv, FavoriteMovieTv, SetMovieTvStream,
              SetMovieTvMode, SetMovieTvSkipIntro, SetMovieTvSkipCredits, DeleteMovieTv,
              FreeDecoder,  // end Steam's holders of the decoder, open the video again;
                            // value 1: from now on without asking
              ToggleFreeDecoder,  // ... always, or ask first
              // For both actions, option 1 means the dialog disclosed Relay logs.
              SaveDiagnostics,
              SendDiagnostics,  // confirmed in Settings → Help
              SetDownloadsTo,  // the drive's root (path) new offline downloads go to
              ApplyPreset,  // a performance preset (presets.h)
              // The user's named presets: list them again, save the
              // settings as one, apply, rename or delete one.
              ListUserPresets, SaveUserPreset, ApplyUserPreset, RenameUserPreset,
              DeleteUserPreset, MoveUserPreset, TogglePackedMask,
              ToggleSecondLayer,     // the packed mask's second layer, shown or hidden
              SetKeyboardLayout,
              EndSetup,  // first-run setup ended: value 1 finished, 0 Set up later
              SetupPlaces,  // ... the places ticked so far, one per line in path
              ScanSetupServers, StopSetupScan,  // first-run discovery, independent of sign-in
              DismissSetupBanner,  // the Library's "You're all set" after setup
              ToggleShowWhatsNew,  // What's new opens by itself after updates
              ToggleHeadsetBattery,  // the Frame's battery before the strip's Quit
              // Funscripts (script_player.h): on or off, Intiface's address
              // (path), and the timing offset and stroke range (value).
              ToggleScripts, SetScriptAddress, SetScriptOffset, SetScriptRangeLow,
              SetScriptRangeHigh,
              // Settings' Controls (controls.h): a button's job (option: its
              // ControlSlot, value: the Job; with grip held, -1: none of its
              // own), a controller type's buttons back to their defaults
              // (value: the ControllerType), how far Skip and Big skip go
              // (value: seconds), and a button's jobs alone and with grip
              // held put back (option: its ControlSlot, value:
              // ControlMap::button()). ResetButtons resets the type's
              // gestures too.
              SetButtonJob, ResetButtons, SetSkipSeconds, SetBigSkipSeconds, RestoreButton,
              // A controller type's gestures (controls.h): one added in place
              // of any with its hold, or (value: its index) one changed
              // into it (option: the ControllerType << 17 | Gesture::pack());
              // the index-th removed (option: the ControllerType, value: the
              // index); a whole list put back, for Undo (option: the
              // ControllerType, path: GestureMap::listLine()).
              AddGesture, ChangeGesture, RemoveGesture, RestoreGestures,
              ToggleMenu,  // open or close the menu
              // The app lock (app_lock.h): Settings' steps to set or change
              // the PIN, begun, or left; the PIN removed; the digits typed on
              // the PIN's page (path, as typed: leading zeros count).
              SetPin, ChangePin, RemovePin, CancelPin, EnterPin,
              // ... the PIN asked for to open the App lock page; sources
              // chosen there (value 1) or not any more (0), as settings.conf
              // keeps them, one per line in path (empty: the whole app); the
              // PIN asked for to show them, and hidden again.
              ManageLock, ChooseSources, UnlockSources, LockSources,
              SetPaused,   // value 1 paused, 0 playing
              OpenFileAt,  // OpenFile, starting at `value` seconds
              FrameStep,   // the paused video a frame back (value -1) or forward (1)
              CycleLoop,   // the A-B loop's start, its end, or off, in turn
              StepRating,  // the open video's rating by `value` half stars
              ToggleRemoteControl,  // other apps' remote control (deo_remote.h), on or off
              ToggleShowHints,  // no payload: turning hints on starts them over
              ToggleControllerModels,  // no payload: show/hide the tracked models in menus
              // The surround viewpoint up (down if negative) and to the
              // right (left), value: tenths of a percent of the sphere's
              // radius (viewpoint.h).
              SetOriginUp, SetOriginRight,
              ToggleHideBars,  // no payload: Hide black bars (picture_bars.h), on or off
              SetScreenElevation,  // the flat screen's elevation, value: centimetres
              ToggleDesktopPreview,  // no payload: headset view or black in the PC window
              ToggleSmoothRooms,  // no payload: Smooth edges in 3D environments, on or off
              Open,  // a video, as `open` asks
              CancelOpen,  // no payload: cancel the menu's pending playback request
              GoToLive,  // no payload: the open live stream to its newest part
              // VideoFrameVR Relay: ForgetRelay takes a saved PC's id in
              // path (empty: selected PC); ChooseRelay takes the id of
              // a saved or newly discovered PC (empty: cancel the attempt).
              ToggleRelay,  // option 1: confirmed stop of a dependent video, 2: cancel
              ToggleRelayUpdates,
              SetTwitchMuted,
              ToggleChat,  // no payload: the open video's chat, shown or hidden
              BringChat,   // no payload: shown, back at its first place
              SetChatTextSize,  // percent (value_range::kChatTextSize)
              ToggleSponsorBlock, ResetSponsorBlock, SetSponsorBlock,
              ForgetRelay, PairRelayAgain, ChooseRelay,
              EnterRelayCode,  // menu only: path holds six digits for this prompt
              PreferRelay,  // path: saved PC to try first at startup, empty to clear
              // Menu only, no payload. A visit is a navigation press, never a page restore.
              VisitRelay, ChooseLocalRelay, RetryRelayTools, RetryLocalSync, RecoverRelayItem,
              CheckRelayRelease, InstallRelay, CancelRelayInstall, RemoveLocalRelay,  // confirmed in Settings
              SetRelaySharing,  // path: connected PC id; value: 1 to share or retry, 0 to stop
              RetryRelaySave,  // no payload: retry saving paired PCs and permissions
              OpenRelaySources,  // path: optional item id from the local search list
              SubmitRelaySource,  // sourcePage, option: button index, path: its input if any
              CloseRelaySources,
              BrowseRelay,  // menu only: browse holds the action and visit
              // path: video id or words to search for in the current section
              OpenRelayItem, SearchRelay };
  Type type = None;
  // seconds (Seek, SeekTo), enum index, track id (0 = off), volume in percent,
  // 1 = from Pinned (OpenFile), 1 = only the downloaded copy (DeleteFile), picture value
  // -100..100, zoom in percent, the surround viewpoint in tenths of a percent
  // of the sphere's radius toward the picture, slideshow seconds per photo (0 = off),
  // AfterVideo (SetAfterVideo), picture lines (SetStreamHeight, 0 for Best), green
  // screen setting 0..100, Packing (SetPacking), the flat screen's distance
  // and height in centimeters, its curve in percent, StashFormat
  // (SetStashFormat), PerformancePreset (ApplyPreset), ServerKind
  // (SetStashServer, ForgetServer; UseServer, -1 for none), Recenter: 1 at
  // once, 0 after two seconds to look where the front should be, an accent.h
  // preset or kAccentCustom (SetAccent, SetPointerColour), hue degrees
  // (SetAccentHue, SetPointerHue)
  double value = 0;
  // OpenFile, OpenFileAt, LoadSubtitle, RequestDelete and DeleteFile.
  // RequestDelete: the strip's delete button, the dialog open (the app
  // looks the file up and calls askDelete()); DeleteFile: confirmed;
  // CancelDelete: not. SetStashServer: the URL and the API key, one per
  // line (option 1: the server's certificate accepted unverified; 2: the
  // key isn't one typed for this kind, which keeps its own at the address
  // it had). SetStashFolders: each mapping's folder on the server and the
  // folder here, one per line. SetStashSections:
  // the Scenes rail's sections and subgroups as <id>_filters= keeps them.
  // SetStash*Sort: the stable sort name, with its direction in value
  // (1 = descending).
  // SaveUserPreset: its name; ApplyUserPreset and DeleteUserPreset: its file;
  // RenameUserPreset: its file and the new name, one per line;
  // MoveUserPreset: its file (value: places, -1 up).
  // SetKeyboardLayout: the layout and the other one, one per line.
  // EnterPin: the digits.
  // SetMovieTvSkipIntro, SetMovieTvSkipCredits: saved server id.
  std::string path;
  // SetFocus: the FocusControl; SeekTo: 1 = from the seek bar;
  // SetStashServer; OpenFile, OpenFileAt, Open: 1 = Shuffle from it, for the list it is
  // opened from. SetMovieTvSkipIntro, SetMovieTvSkipCredits, SetTwitchMuted:
  // SkipMode (0 floating, 1 playback bar, 2 automatic, 3 off).
  // SetSponsorBlock: SponsorChoice for the category name in path, value 0.
  int option = 0;
  // RenameMovieTv: saved server id in path. An explicit empty name restores the server's name.
  std::shared_ptr<const std::string> movieTvAlias;
  // Service and one method: Discover; Check an address, nearby suggestion or saved sign-in form;
  // SignIn by Link (optional nearby ID), Token or At a checked server with a password or Quick Connect.
  std::shared_ptr<const MovieTvLogin> login;
  // PlayMovieTv: server, item, optional version, start choice and playlist occurrence.
  // offlineOnly requires an exact version. DownloadMovieTv: server, item and version,
  // listed drive root in path. RateMovieTv, MarkMovieTv and FavoriteMovieTv:
  // server and item, value in half-star steps (0 clears) for a rating,
  // otherwise 1 to mark watched or add to favourites, 0 to undo.
  std::shared_ptr<const MovieTvPlay> movie;
  // ChangeStream: the current choice generation and one quality, audio
  // or subtitle change (no subtitle id means Off).
  std::shared_ptr<const StreamChange> stream;
  // SetMovieTvStream: a saved server and its quality or Automatic cap in kb/s.
  std::shared_ptr<const StreamSetting> streamSetting;
  // Open: what to open and what is known about it. OpenFile and OpenFileAt
  // are the same with their path (and value) alone (openRequest()).
  OpenRequest open;
  std::shared_ptr<const relay::SourcesPage> sourcePage;
  // SkipSegment: the offer being accepted. Playback supplies the destination.
  uint64_t skipGeneration = 0;
  // DeleteMovieTv: one confirmed review, never a path or a bare item ID.
  std::shared_ptr<MovieTvDeleteReview> movieDelete;
  std::shared_ptr<const relay::BrowseAction> browse;
  uint64_t relayVisit = 0;  // OpenRelayItem from a particular page
};

// What an OpenFile, OpenFileAt or Open command asks to open.
OpenRequest openRequest(const MenuCommand& c);

// A value row (Menu::pointedRow()): which, by the command its field sends
// (type and option), and its steps from one end of its range to the other.
struct ValueRow {
  MenuCommand::Type type = MenuCommand::None;
  int option = 0;
  int steps = 0;
  bool sameRow(const ValueRow& o) const { return type == o.type && option == o.option; }
};

// The type's name as written above ("TogglePause"), for what sends commands
// by name; nullptr past the last type.
const char* commandName(MenuCommand::Type type);
// ... and the type of a name; false if no type has it.
bool commandType(const char* name, MenuCommand::Type& type);
// Whether its value and option are ones its handler can take. The menu sends
// only those; what sends commands from outside (the control socket) checks
// with this first. A value a handler clamps itself is always in range.
bool commandInRange(const MenuCommand& c);
// What sets the viewpoint along an axis, in tenths of a percent of the
// sphere's radius.
MenuCommand::Type viewpointCommand(ViewAxis axis);
