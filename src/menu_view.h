// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What the app hands the menu to show (Menu::update()), and the notices'
// icons and rings it draws.

#include "accent.h"
#include "after_video.h"
#include "anti_shimmer.h"
#include "app_lock.h"
#include "colour_balance.h"
#include "relay_link.h"
#include "movietv.h"
#include "control_map.h"
#include "deo_remote.h"
#include "diagnostics.h"
#include "flat_screen.h"
#include "focus_settings.h"
#include "foveation_level.h"
#include "headset_battery.h"
#include "open_request.h"
#include "performance_preset.h"
#include "platform.h"
#include "playback_failure.h"
#include "playback_state.h"
#include "release_update.h"
#include "script_player.h"
#include "stash_settings.h"
#include "title_timeline.h"
#include "video_format.h"
#include "video_memory.h"
#include "video_mipmaps.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

class Presets;
struct StreamView;
struct UserPreset;

// Match the room's switch (room_light.h): not offered, the room not shown,
// ready, reading, or a reading that just failed.
enum class RoomMatch { Hidden, Off, Ready, Reading, Failed };

// A message's icon (notices.h), from the menu's set.
enum class NoticeIcon { None, Recenter, Viewpoint, Passthrough, Card, Usb, Drive, Warning };

// A gesture's value as its notice shows it (Menu::drawRingNotice()): a ring
// in the pill's round start, a knob's travel of 270° open at the bottom,
// filled clockwise to the value, and its name and number beside it.
struct RingNotice {
  // A value; a rating in ten half-star steps; a place in the video.
  enum class Kind : uint8_t { Value, Stars, Position };
  Kind kind = Kind::Value;
  // Along the ring, 0..1: the value, where its fill starts (0, or the
  // middle's for a value centred on 0, which gets a tick), its default
  // (-1: none), and Position's chapters.
  double at = 0, from = 0, mark = -1;
  bool centred = false;
  bool limit = false;  // at an end: the end brighter
  std::vector<double> ticks;
  int halves = 0;  // Stars: the rating
  // Its name, then its number in the semibold, then dim what follows it
  // ("Volume" "64 %"; Position: "12:40" "/ 48:10").
  std::string name, number, after;
  // Equal as drawn: the fill to a 300th of the ring.
  bool operator==(const RingNotice& o) const {
    const auto step = [](double x) { return std::lround(x * 300); };
    return kind == o.kind && step(at) == step(o.at) && step(from) == step(o.from) &&
           step(mark) == step(o.mark) && centred == o.centred && limit == o.limit &&
           ticks == o.ticks && halves == o.halves && name == o.name && number == o.number &&
           after == o.after;
  }
  bool operator!=(const RingNotice& o) const { return !(*this == o); }
};

// The flat screen's size (ScreenSize) as the menu shows it.
struct ScreenView {
  int distanceCm = 0, heightCm = 0, elevationCm = 0, curvePercent = 0;

  static ScreenView of(const ScreenSize& size) {
    return {static_cast<int>(std::lround(size.distance * 100)),
            static_cast<int>(std::lround(size.height * 100)),
            static_cast<int>(std::lround(size.elevation * 100)),
            static_cast<int>(std::lround(size.curve * 100))};
  }
  bool operator==(const ScreenView& o) const {
    return distanceCm == o.distanceCm && heightCm == o.heightCm && elevationCm == o.elevationCm &&
           curvePercent == o.curvePercent;
  }
  bool operator!=(const ScreenView& o) const { return !(*this == o); }
};

// Why a press while picking the background key's colour took none: the
// patch pointed at isn't one colour, or the picture can't be read.
enum class KeyPickNote { None, Uneven, Unreadable };

// What a view's pointers point at until it is filled: T's defaults, for the
// whole run.
template <class T>
const T* defaultShown() {
  static const T value{};
  return &value;
}

// Settings' Controls (menu_controls.cpp): the controller type it shows,
// what the buttons do, its gestures, and how far Skip and Big skip go. The
// buttons' and gestures' are the settings' own, by pointer (MenuViewCopies).
struct ControlsView {
  ControllerType type = ControllerType::Touch;
  const ControlMap* map = defaultShown<ControlMap>();
  const GestureMap* gestures = defaultShown<GestureMap>();
  int skipSeconds = 10, bigSkipSeconds = 60;
  bool operator==(const ControlsView& o) const {
    return type == o.type && *map == *o.map && *gestures == *o.gestures && skipSeconds == o.skipSeconds &&
           bigSkipSeconds == o.bigSkipSeconds;
  }
  bool operator!=(const ControlsView& o) const { return !(*this == o); }
};

// Everything the menu shows about the app (MenuView, below), in groups by
// what a change of a field redraws (Menu::update()). A new field goes in
// the group that says what it needs.

// A change of any of these lays the whole menu out again.
struct MenuViewLayout {
  bool halfPacked = false;  // flat 3D shown with half-squeezed eyes (chosen by hand)
  bool fixedScreen = false;  // the room sets the screen's size and position
  std::optional<bool> inRecommendedSeat;  // absent unless the visible room offers a choice
  bool passthrough = false;
  bool colourKey = false;    // the running video's key is a colour key (VideoSettings::colourKeyed()) ...
  KeyColour keyColour;       // ... on this colour
  bool fillChecked = false;  // ... and the video was checked for a flat background
  bool fillChecking = false;  // ... or is being, and hasn't answered yet
  bool greenScreenFound = false;  // ... and its green screen check found one
  bool keyPicking = false;   // a colour for it is being picked: the strip asks to point at it
  KeyPickNote keyPickNote = KeyPickNote::None;  // ... and why the last press took none
  bool packedAlpha = false;  // the running video brings its own mask (no keying needed)
  bool maskFormat = false;   // its format is the one a packed mask comes in (maskFormat())
  bool maskLayers = false;   // its mask has a second layer (VideoSettings::maskLayersFound)
  bool secondLayerHidden = false;  // ... hidden by hand
  bool opacityApplies = false;  // the runtime blends the video over the room
  std::string currentFile;
  // The current video couldn't be played: the notice in its place that
  // says why (PlaybackSession::loadingNotice()).
  std::optional<LoadingNotice> playbackFailed;
  bool floatingSubtitles = false;
  bool curvedSubtitles = false;
  // The current video is a link or a partial download: no file to delete or
  // find in Stash, and its data arrives as it plays (the strip's buffered band).
  bool streaming = false;
  bool recordless = false;  // ... one without a record of its own: no rating (PlaybackSession::recognised())
  // ... a live stream: no length, loop, Repeat or chapters; its band is
  // liveBand's.
  bool live = false;
  std::shared_ptr<const StreamQualities> streamQualities;
  std::shared_ptr<const StreamView> stream;
  int streamHeight = 0;  // the current source, also when Best had to fall back
  bool streamBest = true;
  int videoWidth = 0, videoHeight = 0;
  int environment = 0;  // browsing (Environment)
  int playbackEnvironment = -1;  // Environment, or -1 to follow browsing
  bool autoPassthrough = false;  // passthrough switches itself on for videos made for it
  bool keyGreen = false;         // a PC whose runtime doesn't blend: passthrough draws the room green
  bool passthroughAvailable = false;  // the runtime blends, or keyGreen is on in its place
  bool photo = false;        // the current file is a photo
  int slideshowSeconds = 0;  // 0 = no slideshow
  bool canStep = true;  // Previous and Next through a folder or list
  AfterVideo afterVideo = AfterVideo::Next;  // what happens when a video ends
  RoomMatch roomMatch = RoomMatch::Hidden;
  bool roomMatched = false;  // Match the room is on (applied only while the room is shown)
  bool tvGamma = false;  // SDR video converted for a TV's gamma (darker shadows)
  bool deinterlace = true;  // global: no comb lines on interlaced video
  VideoMipmaps videoMipmaps = VideoMipmaps::All;  // global: which videos are sampled through mipmaps
  bool toneLook = false;     // global: tone curve and vignette
  bool hideBars = true;      // global: Hide black bars (picture_bars.h)
  int maxVolume = 100;       // the highest the volume goes, percent (the strip's slider's end)
  std::optional<bool> spatialAudio;  // absent without the spatial output path
  bool spatialBypassed = false;
  bool roomReflections = false, reduceLoud = false;
  int dialogueBoost = 0;
  std::optional<int> videoDialogueBoost;
  std::optional<bool> videoReduceLoud;
  int pointerColour = kPointerDefault;  // Settings::pointer's preset
  // The Frame's foveation (FoveationLevel), where the eye images have it.
  bool foveationAvailable = false;
  FoveationLevel foveation = FoveationLevel::High;
  bool showFoveation = false;
  bool eyeTrackingClicks = false;  // Settings::eyeTrackingClicks
  int sharpBins = kDefaultSharpBins;
  bool foveationRing = kDefaultFoveationRing;
  int foveationOutside = 4;
  bool smoothRooms = false;  // PC (Settings::smoothRooms)
  bool frameReuse = true;  // repeated frames not drawn, this run's (frame_reuse.h)
  bool advancedSettings = false;
  int refreshRate = 0;  // Frame: Hz, SteamVR's for this app (refresh_rate.h); 0: not changeable
  std::array<int, 9> foveationMaps{{0, 1, 2, 3, 4, 5, 6, 7, 8}};
  std::array<int, 3> sharpDegrees{};
  bool resume = true;           // videos start where they were left
  bool showEndTime = true;
  bool freeDecoder = false;     // Frame: the decoder is freed from Steam without asking
  bool seekPreview = true;      // the seek bar shows the frame where the pointer is
  bool seekPreview3d = false;   // ... each eye its own of a 3D video
  bool showPerformance = false;  // the performance readout, this run's (--show-performance)
  bool vibration = true;        // controllers buzz on clicks, seeks and grabs
  bool showHints = true;
  bool showControllerModels = true;
  bool headsetBattery = kStandaloneHeadset;  // Frame: the battery before the strip's Quit
  std::optional<bool> desktopPreview;  // absent without a mirror window
  bool menuDepth = true;        // the menu over 3D video in front of what's behind it (Settings::menuDepth)
  bool menuTilt = false;        // Settings::menuTilt
  bool thumbnails = true;       // file browser and library: thumbnails, else a video icon
  bool showHiddenItems = false;  // lists show hidden files and shares too
  bool setupBanner = false;     // the Library's "You're all set" after setup (DismissSetupBanner)
  bool showWhatsNew = true;     // What's new opens after updates (Settings::showWhatsNew)
  ReleaseUpdate::State releaseUpdate = ReleaseUpdate::State::Disabled;
  bool appUpdateShown() const { return !releaseVersion.empty() && releaseUpdate != ReleaseUpdate::State::Current; }
  std::string releaseVersion;
  uint64_t updateTotal = 0;  // its download's bytes, once known: the dialog's progress bar shows
  DiagnosticsExport::State diagnostics = DiagnosticsExport::State::Idle;
  std::string diagnosticsResult;  // Saved: the zip's name. Sent: the sharing code.
  bool crashedLastRun = false;    // until its diagnostics are saved or sent
  bool softwareDecoding = false;  // the video plays without hardware decoding
  ScriptStatus scriptStatus;    // funscripts: how far the way to a device has got, and whether the video has a script
  bool remoteControl = false;   // other apps' remote control (Settings::remoteControl) ...
  RemoteControlStatus remoteControlStatus;  // ... and how it is doing
  bool relay = false;          // VideoFrameVR Relay (Settings::relay) ...
  RelayStatus relayStatus;  // ... and where the link stands
  bool relayAutoUpdate = false;
  SkipMode twitchMuted = SkipMode::Floating;
  std::optional<bool> chat;  // shown or hidden; absent unless Relay has chat for what is open
  int chatTextSize = 100;    // percent
  SponsorSettings sponsorBlock;
  AppLockView appLock;          // the app lock: a PIN set, what its page asks for (app_lock.h)
  std::string downloadsTo;      // Settings::downloadsTo
  // The strip's delete button (docs/alpha/delete-file.md): not shown
  // (nothing open, a link), shown, or shown disabled for a scene played
  // from Stash's stream: Send to Stash off, or Stash not answering.
  enum class Deletable : uint8_t { No, Yes, NeedsSendToStash, StashDown } deletable = Deletable::No;
  std::optional<SkipOffer> skip;
  std::shared_ptr<const TitleTimeline> timeline;
  // The other media server setups, including those switched off (MenuViewCopies).
  const std::vector<StashSettings>* otherServers = defaultShown<std::vector<StashSettings>>();
};
// Every field, in order: one added to MenuViewLayout and not named here
// doesn't compile.
inline bool operator==(const MenuViewLayout& a, const MenuViewLayout& b) {
  const auto fields = [](const MenuViewLayout& v) {
    const auto& [halfPacked, fixedScreen, inRecommendedSeat, passthrough, colourKey, keyColour,
                 fillChecked, fillChecking, greenScreenFound, keyPicking, keyPickNote,
                 packedAlpha, maskFormat, maskLayers,
                 secondLayerHidden, opacityApplies, currentFile, playbackFailed, floatingSubtitles, curvedSubtitles,
                 streaming, recordless, live, streamQualities, stream, streamHeight, streamBest, videoWidth, videoHeight, environment,
                 playbackEnvironment, autoPassthrough, keyGreen, passthroughAvailable, photo, slideshowSeconds, canStep, afterVideo,
                 roomMatch, roomMatched, tvGamma, deinterlace, videoMipmaps, toneLook, hideBars, maxVolume, spatialAudio,
                 spatialBypassed, roomReflections, reduceLoud, dialogueBoost, videoDialogueBoost, videoReduceLoud, pointerColour,
                 foveationAvailable, foveation,
                 showFoveation, eyeTrackingClicks, sharpBins, foveationRing, foveationOutside, smoothRooms,
                 frameReuse, advancedSettings, refreshRate, foveationMaps, sharpDegrees, resume, showEndTime,
                 freeDecoder, seekPreview, seekPreview3d, showPerformance, vibration, showHints, showControllerModels,
                 headsetBattery, desktopPreview, menuDepth, menuTilt, thumbnails, showHiddenItems, setupBanner,
                 showWhatsNew, releaseUpdate, releaseVersion, updateTotal, diagnostics, diagnosticsFile,
                 crashedLastRun, softwareDecoding, scriptStatus, remoteControl, remoteControlStatus, relay,
                 relayStatus, relayAutoUpdate, twitchMuted, chat, chatTextSize, sponsorBlock, appLock,
                 downloadsTo, deletable, skip, timeline, otherServers] = v;
    return std::tie(halfPacked, fixedScreen, inRecommendedSeat, passthrough, colourKey, keyColour,
                    fillChecked, fillChecking, greenScreenFound, keyPicking, keyPickNote,
                    packedAlpha, maskFormat, maskLayers,
                    secondLayerHidden, opacityApplies, currentFile, playbackFailed, floatingSubtitles, curvedSubtitles,
                    streaming, recordless, live, streamQualities, stream, streamHeight, streamBest, videoWidth, videoHeight, environment,
                    playbackEnvironment, autoPassthrough, keyGreen, passthroughAvailable, photo, slideshowSeconds, canStep, afterVideo,
                    roomMatch, roomMatched, tvGamma, deinterlace, videoMipmaps, toneLook, hideBars, maxVolume, spatialAudio,
                    spatialBypassed, roomReflections, reduceLoud, dialogueBoost, videoDialogueBoost, videoReduceLoud, pointerColour,
                    foveationAvailable, foveation,
                    showFoveation, eyeTrackingClicks, sharpBins, foveationRing, foveationOutside, smoothRooms,
                    frameReuse, advancedSettings, refreshRate, foveationMaps, sharpDegrees, resume, showEndTime,
                    freeDecoder, seekPreview, seekPreview3d, showPerformance, vibration, showHints, showControllerModels,
                    headsetBattery, desktopPreview, menuDepth, menuTilt, thumbnails, showHiddenItems, setupBanner,
                    showWhatsNew, releaseUpdate, releaseVersion, updateTotal, diagnostics, diagnosticsFile,
                    crashedLastRun, softwareDecoding, scriptStatus, remoteControl, remoteControlStatus, relay,
                    relayStatus, relayAutoUpdate, twitchMuted, chat, chatTextSize, sponsorBlock, appLock,
                    downloadsTo, deletable, skip, timeline, *otherServers);
  };
  return fields(a) == fields(b);
}
inline bool operator!=(const MenuViewLayout& a, const MenuViewLayout& b) { return !(a == b); }

// A change of one of these redraws only its own part: a slider's row, the
// strip (appFps) or the update dialog (updateReceived). Menu::update() names
// each field: a new one doesn't compile until it says what it redraws.
struct MenuViewRows {
  // Picture settings of the running video.
  int brightness = 0, contrast = 0, saturation = 0;
  ColourBalance balance;  // the video's, or Match the room's while it is on and applies
  int matchColour = 70, matchBrightness = 60;  // percent (Settings::matchColour)
  float zoom = 1.0f;
  std::array<int, kViewAxes> viewpoint{};  // tenths of a percent of the sphere's radius, by ViewAxis
  int opacity = 100;            // of the running video, percent
  int sharpen = 0;           // global: video sharpening in percent, 0 = off
  int audioOffsetMs = 0;     // global: the sound plays this much earlier (Settings::audioOffsetMs)
  int soundstageWidth = 100, roomEffect = 50;
  int surroundDb = 0, lfeDb = 0, audioTrimMs = 0;
  ScreenView screen;
  int subtitleSize = 100, subtitleRaise = 0, subtitleDistance = 150;  // see Settings
  int menuNearest = 40;         // Settings::menuNearest, cm
  int menuDistance = 150;       // Settings::menuDistance, cm
  int seatedEyeHeight = 0;      // cm relative to the seat
  int pointerHue = PointerColour{}.hue;  // Settings::pointer's, for Custom
  int appFps = 0;               // frames the app drew in the last second (0 = not known yet)
  uint64_t updateReceived = 0;  // of updateTotal
};

// Shown on one page only, which compares them itself (Menu::PageKind's
// update): Video settings' Display, Focus, the Library's banner, the PIN's
// page and the Relay page.
struct MovieTvAbout;
struct RelayAbout;

struct MenuViewPage {
  std::shared_ptr<const MovieTvAbout> movieAbout;
  std::string decoder, hwPixelFormat;  // Info: decoder and its underlying picture format
  std::shared_ptr<const RelayAbout> relayAbout;
  bool spatialActive = false;  // the mixer has accepted audio
  // Global eye size: the choice (pixels with stops, otherwise percent),
  // and the requested and allowed scales in percent.
  int videoResolution = 100, videoResolutionActive = 100, videoResolutionEffective = 100;
  const std::vector<int>* resolutionStops = nullptr;  // Frame; owned by the run
  int resolutionOverride = 0;  // eye image pixels across this run asks for from the command line, else 0
  int resolutionBase = 0;    // eye image pixels across at 100 %
  bool resolutionNotice = false;  // 1× has changed meaning; show the migrated size
  AntiShimmer antiShimmer = AntiShimmer::On;  // this run's: without them (anti_shimmer.h)
  // What the resolution, foveation, mipmaps, anti-shimmer and sharpening
  // match (presets.h), else Custom.
  PerformancePreset performancePreset = PerformancePreset::High;
  // The user's named presets as last listed (ListUserPresets), owned by the
  // run; userPresetsListed counts the listings. The one shown as chosen
  // (-1: a performance preset, or Custom), and this device's presets.
  const std::vector<UserPreset>* userPresets = nullptr;
  int userPresetsListed = 0;
  int userPresetShown = -1;
  const Presets* presets = nullptr;
  int appLockWait = 0;  // seconds before the next PIN may be tried (AppLock), 0: none
  FocusView focus;  // stereo focus of the running video
  bool motionEmulation = true;  // global: head translation emulation (motion.h)
  int motionDistance = 200;     // ... cm
  // The Relay page: Relay's lists (RelayLink's, by
  // pointer: MenuViewCopies); the card pressed whose video is on its way
  // (its item id), if any, or why it can't be played (`relayFailure`);
  // and how many such videos were opened.
  const RelayLists* relayLists = defaultShown<RelayLists>();
  std::shared_ptr<const relay::SourcesPage> relaySources;
  std::string relayPressed, relayFailure;
  uint64_t relayOpened = 0;
};

// A live stream's band (PlaybackSession::fill()): the seek bar over what its
// cache holds, once that is long enough to seek in; whether Go to live is
// offered (not LiveEdge::atLive()), and then how far behind it plays, while
// that can be estimated; whether it ended. Seconds of the stream's clock.
struct LiveBand {
  std::optional<double> start, end;  // both or neither, end after start
  bool offer = false;
  std::optional<double> behind;  // only with `offer`
  bool ended = false;
};

// Parts whose fields redraw in different ways: Menu::update() (and
// StashPages::update(), updateControls()) compares them a field at a time.
struct MenuViewParts {
  bool opening = false;  // waiting for a playback request the menu can cancel
  const MovieTvView* movieTv = defaultShown<MovieTvView>();
  PlaybackState playback;
  LiveBand liveBand;  // while `live`
  VideoFormat format;
  GreenScreen greenScreen;   // of the running video
  Accent accent;
  ScriptSettings scripts;       // funscripts on a device (script_player.h)
  // The media server's setup in use (its pages show only while it is on):
  // the settings' own, by pointer (MenuViewCopies).
  const StashSettings* stash = defaultShown<StashSettings>();
  ControlsView controls;
  // Frame: the headset's battery, before the strip's Quit, once read (its
  // own box is redrawn).
  std::optional<BatteryLevel> battery;
};

// Read when the menu is drawn, but a change of one redraws nothing by
// itself.
struct MenuViewQuiet {
  bool hardwareAv1 = false;  // the headset's decoder takes AV1 (SteamOS 0.5.10)
};

// Everything the menu shows about the app. No fields of its own: each is in
// the group above for what a change of it redraws.
struct MenuView : MenuViewLayout, MenuViewRows, MenuViewPage, MenuViewParts, MenuViewQuiet {};

// The menu's own copies of what a view has by pointer, so that it keeps
// drawing what it was handed, as with the rest of the view; copied only
// when they change.
struct MenuViewCopies {
  MovieTvView movieTv;
  StashSettings stash;
  std::vector<StashSettings> otherServers;
  ControlMap controls;
  GestureMap gestures;
  RelayLists relayLists;
  // `view` pointed at these.
  void point(MenuView& view) {
    view.movieTv = &movieTv;
    view.stash = &stash;
    view.otherServers = &otherServers;
    view.controls.map = &controls;
    view.controls.gestures = &gestures;
    view.relayLists = &relayLists;
  }
  // `view`'s taken (where they changed), and `view` pointed at these.
  void take(MenuView& view) {
    if (view.movieTv->revision != movieTv.revision) movieTv = *view.movieTv;
    if (*view.stash != stash) stash = *view.stash;
    if (*view.otherServers != otherServers) otherServers = *view.otherServers;
    if (*view.controls.map != controls) controls = *view.controls.map;
    if (*view.controls.gestures != gestures) gestures = *view.controls.gestures;
    if (*view.relayLists != relayLists) relayLists = *view.relayLists;
    point(view);
  }
};
