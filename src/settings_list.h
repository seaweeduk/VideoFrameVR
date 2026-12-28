// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

// settings.conf's lines in the file's order: each plain setting declared
// once, its field and default in Settings (settings.h), its line written and
// read through its codec (settings.cpp). Included more than once, each time
// with these defined:
//   SETTING(type, field, key, default, codec)
//   FRAME_SETTING(type, field, key, default, Frame's default, codec)
//   SETTING_LINES(writer): lines settings.cpp writes and reads by hand, at
//     their place in the file; their fields are declared in Settings.
// The codecs are in settings.cpp; Clamped's and Snapped's ranges are in
// value_ranges.h.

SETTING_LINES(accentLines)
SETTING(std::string, language, "language", "auto", Text{})
// The on-screen keyboard's layout and the other one its layout key
// switches to ("en", "de", "fr", "es", "pt"; empty follows the language).
SETTING(std::string, keyboardLayout, "keyboard_layout", "", Text{})
SETTING(std::string, keyboardOther, "keyboard_layout_other", "", Text{})
// 2D video: subtitles float in front (3D/surround always do)
SETTING(bool, floatingSubtitles, "floating_subtitles_2d", false, TrueIfOne{})
// Text below a curved flat screen bends with it
SETTING(bool, curvedSubtitles, "curved_subtitles", false, TrueIfOne{})
// The browsing environment (environment.h); an older file's
// "background" switch is read when it has none (settings.cpp)
FRAME_SETTING(Environment, environment, "environment", Environment::NightSky,
              Environment::None,  // a non-essential cost behind flat videos
              ByName{})
// A flat picture's look: Home cinema until one is chosen; empty follows
// browsing ("same").
SETTING(std::optional<Environment>, playbackEnvironment, "playback_environment",
        Environment::ScreeningRoom, ByName{})
// SDR video converted for a TV's gamma (BT.1886)
SETTING(bool, tvGamma, "tv_gamma", false, TrueIfOne{})
// the file browser's folder when the player last ran
SETTING(std::string, lastFolder, "last_folder", "", Text{})
// file browser: video thumbnails in a grid, else a list
SETTING(bool, gallery, "gallery", false, TrueIfOne{})
SETTING_LINES(videoSettingsSectionLine)
// percent
SETTING(int, subtitleSize, "subtitle_size", 100, Clamped{kSubtitleSize})
// how much higher than usual, percent of the picture
SETTING(int, subtitleRaise, "subtitle_height", 0, Clamped{kSubtitleRaise})
// floating subtitles of surround video: centimetres away
SETTING(int, subtitleDistance, "subtitle_distance_cm", 150, Clamped{kSubtitleDistance})
// video sampled through mipmaps (trilinear), else bilinear full size
FRAME_SETTING(bool, videoMipmaps, "video_mipmaps", true,
              false,  // at 2160 they cost 8K playback's headroom; 2592 drops frames
              FalseIfZero{})
// ... over each pixel's footprint (anti_shimmer.h); off: the owner saw no gain
SETTING(AntiShimmer, antiShimmer, "anti_shimmer", AntiShimmer::Off, ByName{})
// video mipmaps only for flat mono videos, the others with Anti-shimmer (video_mipmaps.h)
SETTING(bool, videoMipmaps2dOnly, "video_mipmaps_2d_only", false, TrueIfOne{})
// video sharpening strength in percent (100 = 1.0), 0 = off
SETTING(int, sharpen, "sharpen", 0, Clamped{kSharpen})
// video tone curve: brighter, a little more contrast, vignette
SETTING(bool, toneLook, "tone_look", false, TrueIfOne{})
// flat mono video: black bars around the picture aren't drawn (picture_bars.h)
SETTING(bool, hideBars, "hide_black_bars", true, FalseIfZero{})
// interlaced video without comb lines (VideoPlayer::setDeinterlace())
SETTING(bool, deinterlace, "deinterlace", true, FalseIfZero{})
SETTING_LINES(resolutionAndFoveationLines)
// quick clicks on the menu and looks at it go to SteamVR's eye tracking,
// which fits its own calibration to them (eye_evidence.h)
SETTING(bool, eyeTrackingClicks, "eye_tracking_clicks", false, TrueIfOne{})
SETTING_LINES(foveationShapeLines)
// a frame that would look like the last one drawn is not drawn (frame_reuse.h)
SETTING(bool, frameReuse, "frame_reuse", true, FalseIfZero{})
SETTING(bool, advancedSettings, "advanced_settings", false, TrueIfOne{})
// Match the room (colour_balance.h): how much of the room's measured
// warmth and tint, and of its exposure, it applies (percent).
SETTING(int, matchColour, "match_colour", 70, Clamped{kPercent})
SETTING(int, matchBrightness, "match_brightness", 60, Clamped{kPercent})
SETTING_LINES(refreshRatePresetAndFocusLines)
// surround video: head translation shown as parallax (motion.h)
SETTING(bool, motionEmulation, "motion_emulation", true, FalseIfZero{})
// ... of things this far away, cm
SETTING(int, motionDistance, "motion_distance_cm", 200, Clamped{kMotionDistance})
// videos start where they were left (library.h)
SETTING(bool, resume, "resume", true, FalseIfZero{})
SETTING(bool, showEndTime, "show_end_time", true, FalseIfZero{})
// Preferred maximum picture size for streams, in lines. 0 plays the best available.
SETTING(int, streamHeight, "stream_height", 0, Clamped{kStreamHeight})
// Frame: free the decoder from Steam without asking (decoder_holders.h)
SETTING(bool, freeDecoder, "free_decoder_from_steam", false, FalseIfZero{})
SETTING_LINES(afterVideoLine)
// pointing along the seek bar shows the frame there (seek_preview.h)
SETTING(bool, seekPreview, "seek_preview", true, FalseIfZero{})
// ... each eye its own picture of a 3D video, else both the left
SETTING(bool, seekPreview3d, "seek_preview_3d", false, FalseIfZero{})
// Passthrough switches itself on for videos made for it (see_through.h),
// where the runtime shows the room or keyGreen stands in for it.
SETTING(bool, autoPassthrough, "auto_passthrough", true, FalseIfZero{})
// A PC whose runtime doesn't show the room: passthrough draws the room in
// key green, for a streamer that keys it out on the headset.
SETTING(bool, keyGreen, "key_green", false, TrueIfOne{})
// its notice is shown the first time only
SETTING(bool, passthroughNoticeSeen, "passthrough_notice_seen", false, TrueIfOne{})
// Frame: the notice to update SteamOS is shown the first time only
SETTING(bool, updateSteamosSeen, "update_steamos_seen", false, TrueIfOne{})
// the Library's "You're all set" after setup, until dismissed or a video starts
SETTING(bool, setupBanner, "setup_banner", false, TrueIfOne{})
// What's new (whats_new.h): it opens after an update, and the highest
// version seen (empty: none saved, as by 0.1.x).
SETTING(bool, showWhatsNew, "show_whats_new", true, FalseIfZero{})
SETTING(std::string, versionSeen, "version_seen", "", Text{})
SETTING(bool, showHints, "show_hints", true, FalseIfZero{})
// The hints still to show (hints.h). Not `hints`, which held older releases'.
SETTING(std::string, hintsLeft, "hints_left", "chat seat seat_height", Text{})
// file browser and library: video thumbnails, else a video icon
SETTING(bool, thumbnails, "thumbnails", true, FalseIfZero{})
// lists show hidden files and shares too (dotName(), remote::Entry::hidden)
SETTING(bool, showHiddenItems, "show_hidden_items", false, TrueIfOne{})
// frame rates and drops shown over the video (performance_readout.h)
SETTING(bool, showPerformance, "show_performance", false, TrueIfOne{})
// controllers buzz on clicks, seeks, turns and grabs (main.cpp)
SETTING(bool, vibration, "vibration", true, FalseIfZero{})
// tracked controllers while a menu is open
SETTING(bool, showControllerModels, "show_controller_models", true, FalseIfZero{})
// Frame: the battery before the strip's Quit (headset_battery.h)
FRAME_SETTING(bool, headsetBattery, "show_headset_battery", false, true, TrueIfOne{})
// PC: show the headset view in the desktop window, otherwise keep it black.
SETTING(bool, desktopPreview, "desktop_preview", true, TrueIfOne{})
// PC: smooth edges in 3D environments (EyeTargets::prepareSmooth()).
SETTING(bool, smoothRooms, "smooth_rooms", false, TrueIfOne{})
// Over a 3D video, the menu opens in front of what is behind it (menu_depth.h),
// no nearer than this, cm.
SETTING(bool, menuDepth, "menu_depth", true, FalseIfZero{})
SETTING(int, menuNearest, "menu_nearest_cm", 40, Clamped{kMenuNearest})
// cm the menu opens at, looking as big at any (menu_geometry::kDistance)
SETTING(int, menuDistance, "menu_distance_cm", 150, Clamped{kMenuDistance})
// the menu opens tilted as the head is (menuFrame), else upright
SETTING(bool, menuTilt, "menu_tilt", false, TrueIfOne{})
// other apps control playback over DeoVR's protocol (deo_remote.h)
SETTING(bool, remoteControl, "remote_control", false, TrueIfOne{})
// VideoFrameVR Relay on the PC opens and controls videos (relay_link.h)
SETTING(bool, relay, "relay", false, TrueIfOne{})
SETTING(RelayUpdates, relayUpdates, "relay_updates", RelayUpdates::Unasked, ByName{})
// Muted sections in Twitch recordings, whichever Relay supplied them.
SETTING(SkipMode, twitchMuted, "twitch_muted", SkipMode::Floating, ByName{})
// The open video's chat on a tablet, where Relay has it (chat_tablet.h).
SETTING(bool, chat, "chat", false, TrueIfOne{})
// ... and where the user put it, by ChatTablet; empty: its first place
SETTING(std::string, chatPlace, "chat_place", "", Text{})
SETTING(int, chatTextSize, "chat_text_size", 100, Clamped{kChatTextSize})
SETTING_LINES(sponsorBlockLines)
// The app lock's PIN (app_lock.h): a salt and the SHA-256 of it and the
// digits (empty: none), the wrong PINs in a row, and what it hides.
SETTING(std::string, appLockPin, "app_lock_pin", "", Text{})
SETTING_LINES(appLockLines)
// mpv's, for all videos: the last one set
SETTING(int, volume, "volume", 100, Clamped{kVolume})
SETTING_LINES(maxVolumeLine)
// the sound plays this much earlier (later if negative)
SETTING(int, audioOffsetMs, "audio_offset_ms", 0, Clamped{kAudioOffset})
FRAME_SETTING(bool, spatialAudio, "spatial_audio", false,
              true,  // heard through the headset's own speakers; reflections stay off
              TrueIfOne{})
SETTING(int, soundstageWidth, "soundstage_width", 100, Clamped{kSoundstageWidth})
SETTING(int, roomEffect, "room_effect", 50, Clamped{kPercent})
SETTING(bool, roomReflections, "room_reflections", false, TrueIfOne{})
SETTING(int, dialogueBoost, "dialogue_boost", 0, Clamped{kDialogueBoost})
SETTING(bool, reduceLoud, "reduce_loud", false, TrueIfOne{})
SETTING(int, surroundDb, "surround_db", 0, Clamped{kChannelLevel})
SETTING(int, lfeDb, "lfe_db", 0, Clamped{kChannelLevel})
// Where offline downloads go (offline.h): a drive's root, the home folder
// for internal storage; empty until chosen (internal storage meanwhile).
SETTING(std::string, downloadsTo, "downloads_to", "", Text{})
SETTING_LINES(roomSeatLines)
// Eye level relative to the selected seat, shared by all rooms.
SETTING(int, seatedEyeHeight, "seated_eye_height_cm", 0, Clamped{kSeatedEyeHeight})
SETTING_LINES(screenServerAndScriptLines)
// How far Skip and Big skip go, in seconds; a tap of the stick sideways
// goes Skip's.
SETTING(int, skipSeconds, "skip_seconds", 10, Snapped{kSkipRange})
SETTING(int, bigSkipSeconds, "big_skip_seconds", 60, Snapped{kBigSkipRange})
SETTING_LINES(controllerLines)
