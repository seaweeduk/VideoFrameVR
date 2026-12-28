// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "accent.h"
#include "app_lock.h"
#include "autofocus.h"
#include "bars_probe.h"
#include "button_jobs.h"
#include "chat_tablet.h"
#include "command_inbox.h"
#include "control_socket.h"
#include "controller_view.h"
#include "relay_link.h"
#include "movietv_servers.h"
#include "deo_remote.h"
#include "direct_depth.h"
#include "direct_video.h"
#include "eye_evidence.h"
#include "eye_targets.h"
#include "file_util.h"
#include "first_run.h"
#include "focus_marker.h"
#include "focus_target.h"
#include "frame_loop.h"
#include "gaze_guard.h"
#include "gesture_input.h"
#include "foveation.h"
#include "floor_centre.h"
#include "frame_reuse.h"
#include "haptics.h"
#include "hints.h"
#include "headset_battery.h"
#include "keyboard_input.h"
#include "removable_drives.h"
#include "gl_interop.h"
#include "gpu_context.h"
#include "key_pick.h"
#include "launch_dialogs.h"
#include "library.h"
#include "library_index.h"
#include "mask_probe.h"
#include "menu.h"
#include "list_scroll.h"
#include "menu_depth.h"
#include "menu_grab.h"
#include "menu_opening.h"
#include "menu_services.h"
#include "mirror_window.h"
#include "mpv_gl_context.h"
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
#include "pixel_path.h"
#include "playback_session.h"
#include "platform.h"
#include "presets.h"
#include "quality.h"
#include "recentering.h"
#include "refresh_rate.h"
#include "remote.h"
#include "decoder_rescue.h"
#include "deletion.h"
#include "diagnostics.h"
#include "release_update.h"
#include "room_seats.h"
#include "run_log.h"
#include "running_video.h"
#include "scene_renderer.h"
#include "screen_control.h"
#include "seek_preview.h"
#include "settings.h"
#include "setup_input.h"
#include "setup_intro.h"
#include "setup_placement.h"
#include "sound.h"
#include "stash.h"
#include "stash_commands.h"
#include "steamvr_app.h"
#include "steamvr_settings.h"
#include "media_server.h"
#include "stick_seek.h"
#include "strings.h"
#include "subtitles.h"
#include "surroundings.h"
#include "thumbnailer.h"
#include "uploader.h"
#include "video_memory.h"
#include "value_stick.h"
#include "viewpoint_stick.h"
#include "video_player.h"
#include "vr_input.h"
#include "vr_space.h"
#include "whats_new.h"
#include "xr_context.h"

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <malloc.h>
#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

void printControls() {
  std::printf(
      "\nControllers:\n"
      "  Trigger        click in menu, hold on a list to drag it; elsewhere hold and\n"
      "                 move to drag the picture (sideways, up/down; twist the wrist to\n"
      "                 level the horizon), or the flat screen; on its corner with the\n"
      "                 menu open: resize it\n"
      "  Menu / B       open or close menu (Frame: right Menu and B, left View and\n"
      "                 D-pad right; Touch: left Menu, right B; Index: B)\n"
      "  A              play / pause (Touch: also left X; Frame: also left D-pad down)\n"
      "  X              Frame: stop (also left D-pad left)\n"
      "  Y              Frame: next video (also left D-pad up); Touch: left Y, passthrough\n"
      "  Stick click    recenter\n"
      "                 (change what each button does in Settings > Controls)\n"
      "  Stick          left/right: seek (hold to go faster)\n"
      "  Stick up/down  scroll lists; flat screen: distance (with a grip held: height);\n"
      "                 180°/360°: move toward or away from the picture (also while dragging);\n"
      "                 with a grip held, up/down and left/right move the viewpoint up, down\n"
      "                 and sideways (no seek)\n"
      "  Grip           hold on the menu to move it, on chat's tablet to pick it up\n"
      "                 (then stick up/down: its distance, left/right: its size)\n"
      "  Gestures       hold and twist the wrist (change them in Settings > Controls):\n"
      "                 opacity: Frame right Y or left D-pad up, Touch left Y, Index A;\n"
      "                 volume: grip, then the trigger\n"
      "\nKeyboard (the desktop window must have focus):\n"
      "  Tab          open or close menu\n"
      "  Space        play / pause\n"
      "  Left/Right   seek (hold to go faster)\n"
      "  A / D        turn the view left / right\n"
      "  Up/Down      next / previous video in the folder\n"
      "  + / -        volume\n"
      "  M            mute\n"
      "  P            projection: flat / 180 / 360 / fisheye 180 / 190 / 200 / 220 / 360 cubemap\n"
      "  L            stereo layout: mono / side-by-side / top-bottom\n"
      "  C            curved / flat screen (the curve itself: video settings)\n"
      "  T            passthrough on / off (the headset's cameras; in green: Settings)\n"
      "  W/S          screen closer / farther\n"
      "  Q/E          screen lower / higher (its height; the width follows)\n"
      "  R            recenter in front of you\n"
      "  F            flip video vertically\n"
      "  Esc          leave the search keyboard\n"
      "  Esc Esc      quit (press twice)\n\n");
}

// Ctrl+C or a polite kill: the main loop ends as if quit from the menu, so
// what is unsaved is saved. The same signal again ends the program at once.
volatile std::sig_atomic_t quitSignal = 0;

void onQuitSignal(int signal) { quitSignal = signal; }

void catchQuitSignals() {
  struct sigaction action = {};
  action.sa_handler = onQuitSignal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESETHAND | SA_RESTART;
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGTERM, &action, nullptr);
}

// The desktop mirror's window (docs/vulkan-renderer.md, 6): without a client
// API, so it can have a Vulkan surface; the GL context's window stays hidden.
using WindowPtr = std::unique_ptr<GLFWwindow, decltype(&glfwDestroyWindow)>;
WindowPtr createMirrorWindow() {
  glfwDefaultWindowHints();
  glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
  return WindowPtr(glfwCreateWindow(1280, 720, kAppTitle, nullptr, nullptr), glfwDestroyWindow);
}

// Quitting waits for mpv to close its file, which a hardware decoder stuck
// in the kernel can keep from ever finishing. Armed as the player's teardown
// starts, once the library has written what it holds; if the teardown hasn't
// finished in kQuitLimit, the app exits without it, keeping what the Stash
// outbox and the config queue still had to write.
constexpr double kQuitLimit = 5.0;

struct QuitWatch {
  std::mutex mutex;
  std::condition_variable wake;
  bool done = false;
};
std::shared_ptr<QuitWatch> quitWatch;

void armQuitWatchdog() {
  quitWatch = std::make_shared<QuitWatch>();
  try {
    std::thread([watch = quitWatch] {
      {
        std::unique_lock<std::mutex> lock(watch->mutex);
        if (watch->wake.wait_for(lock, std::chrono::duration<double>(kQuitLimit),
                                 [&] { return watch->done; }))
          return;
      }
      Stash::finishStopping();  // a sync under way gives up within about a second
      drainConfigWork(kQuitLimit);
      std::fprintf(stderr, "mpv did not shut down in %.0f s: exiting without it\n", kQuitLimit);
      endRunLog();
      _exit(1);
    }).detach();
  } catch (const std::system_error&) {
  }
}

void disarmQuitWatchdog() {
  if (!quitWatch) return;
  {
    std::lock_guard<std::mutex> lock(quitWatch->mutex);
    quitWatch->done = true;
  }
  quitWatch->wake.notify_one();
}

// Destroyed just before the player: everything declared after it is gone.
struct QuitWatchdogArm {
  ~QuitWatchdogArm() { armQuitWatchdog(); }
};

// Whether first-run setup shows at start, with its choices so far. Due, it
// is marked started even when a video puts it off.
bool setupAtStart(const Options& opts, SetupChoices& choices) {
  if (opts.firstRun) return true;
  if (!setupDue()) return false;
  choices = loadSetupChoices();
  markSetupStarted(choices);
  return opts.file.empty() && opts.startMenu == StartMenu::None;
}

// Steam shows no output, so without a terminal also say in a window why the
// app can't start. The Steam Linux Runtime has no program for that: Steam runs
// the system's, in place of this process.
void showStartProblem(const char* text) {
  endRunLog();  // gives stderr back
  if (kStandaloneHeadset || isatty(STDERR_FILENO)) return;
  execlp("steam-runtime-launch-client", "steam-runtime-launch-client", "--alongside-steam",
         "--host", "--", "zenity", "--error", "--no-markup", "--title", kAppTitle, "--width", "460",
         "--timeout", "60", "--text", text, static_cast<char*>(nullptr));
}

// startProblem: set when the viewer can do something about a failed start.
int run(Options opts, const char*& startProblem) {
  // Before the GPU's default decoder is filled in below; that is never the Frame's.
  const PlatformPolicy platform = platformPolicy(opts);
  WindowPtr mirrorWindow(nullptr, glfwDestroyWindow);
  GpuRequirements requirements;
  if (opts.mirror) {
    requirements.mirrorInstanceExtensions = MirrorWindow::instanceExtensions();
    if (requirements.mirrorInstanceExtensions.empty())
      std::printf("Mirror: off, GLFW finds no Vulkan window support\n");
    else
      mirrorWindow = createMirrorWindow();
    requirements.mirror = mirrorWindow != nullptr;
  }
  // Made in this order and destroyed in reverse: whatever uses the Vulkan
  // device goes before XrContext, which owns it (docs/vulkan-renderer.md, 2.10).
  XrContext xr;
  xr.setHeadLocked(opts.fixedView);
  if (opts.timing || opts.refreshRate >= 0) xr.setRefreshRateDiagnostic(opts.refreshRate);
  if (opts.fixedView) std::printf("Fixed view: the scene stays in front of the view\n");
  // Foveation on the Frame, or where it is asked for (and then must work).
  const bool foveationAsked = opts.foveationSet && opts.foveation != FoveationLevel::Off;
  requirements.foveation = kStandaloneHeadset || foveationAsked;
  requirements.runtimeDensityMaps = opts.runtimeDensityMaps;
  // The Frame's decoder frames, sampled by the eyes (docs/vulkan-renderer.md 11).
  requirements.directVideo = platform.directVideo;

  // First-run setup (first_run.h), decided before anything below writes
  // the files it looks for. A video to play puts it off to the next start;
  // --first-run holds settings.conf writes, but explicit server and device
  // actions can take effect immediately.
  const bool setupForced = opts.firstRun;
  const bool freshProfile = newProfile();
  SetupChoices setupChoices;
  const bool showSetup = setupAtStart(opts, setupChoices);
  if (setupForced) holdSettings(true);
  Settings settings = loadSettings();
  if (freshProfile) {
    // Save these as choices so missing keys still mean Orange and, on the Frame, Off.
    settings.pointer.preset = pointerPreset("teal");  // Sky blue
    if (kStandaloneHeadset) settings.environment = Environment::NightSky;
    saveSettings(settings);
  }
  setLanguage(showSetup && !setupChoices.language.empty() ? setupChoices.language
                                                          : settings.language);
  std::string serverNamed = serverNameNow(settings, showSetup);
  setServerName(serverNamed);
  // SteamVR's refresh rate for this app (refresh_rate.h), read before the
  // session starts; if it has none, the preset's is written first, so the
  // session starts at it (settle() below gives the same rate without the
  // resolution stops). A profile in first-run setup starts on its preset's
  // rate, whatever an earlier install left there.
  const bool refreshRateAvailable = appRefreshRateAvailable();
  const int steamVrRate =
      refreshRateAvailable && !(showSetup && !setupForced) ? readAppRefreshRate() : 0;
  if (refreshRateAvailable && steamVrRate == 0)
    writeAppRefreshRate(Presets(std::vector<int>{}).with(settings.performancePreset, settings).refreshRate);

  steamvr_app::registerWithSteamVr();
  if (!xr.init(requirements, quitSignal)) return 1;
  const bool amd = xr.gpuDevice().caps.vendorId == 0x1002;
  if (opts.hwdec.empty()) opts.hwdec = amd ? "vaapi,vaapi-copy" : "nvdec,nvdec-copy";
  // The Frame's previews decode in software: a second full-size hardware
  // decoder beside playback fails there.
  if (opts.previewHwdec.empty())
    opts.previewHwdec = kStandaloneHeadset ? "no" : amd ? "vaapi-copy" : "nvdec-copy";
  if (opts.hwdec == "no") opts.previewHwdec = "no";
  if (amd)
    std::printf("AMD support is experimental: use Mesa 26.1+ radeonsi and RADV\n");
  std::printf("Video decoding requested: %s; previews: %s\n",
              opts.hwdec.c_str(), opts.previewHwdec.c_str());
  // OpenXR chooses the GPU before GL is created, so AMD can use EGL without
  // changing NVIDIA's context API or creating a temporary GLX context.
  MpvGlContext glContext;
  if (!glContext.init(amd || platform.egl, amd && opts.hwdec != "no")) {
    startProblem = strings().startDriver;
    return 1;
  }
  GpuContext gpu;
  if (!gpu.init(xr.gpuDevice())) return 1;
  GlInterop interop;  // what GL renders, the scene samples
  if (!interop.init(gpu)) {
    startProblem = interop.otherCard() ? strings().startOtherCard : strings().startDriver;
    return 1;
  }
  Uploader uploader;  // what canvases draw goes to the GPU through it
  if (!uploader.init(gpu)) return 1;
  Foveation foveation;
  FrameReuse frameReuse;
  Quality quality(opts, settings, xr, foveation, frameReuse, gpu.caps(), refreshRateAvailable, steamVrRate);
  // What's new (whats_new.h): the notes since the version last seen, shown
  // as the menu first opens; closing them counts this version as seen
  // (markVersionSeen, then saveSettings). With none to show, it counts now.
  WhatsNewLaunch whatsNew = whatsNewAtLaunch(freshProfile, settings.versionSeen, settings.showWhatsNew);
  if (whatsNew.seenNow && markVersionSeen(settings.versionSeen)) saveSettings(settings);
  if (!whatsNew.releases.empty())
    std::printf("What's new: %zu release(s) to show, newest %s\n", whatsNew.releases.size(),
                whatsNew.releases.front().version.c_str());
  if (!quality.createEyeImages(gpu, foveationAsked)) return 1;
  EyeTargets eyeTargets;
  if (!eyeTargets.init(gpu, xr)) return 1;
  SceneRenderer renderer;
  SetupIntro setupIntro{showSetup && !setupChoices.introPlayed};
  if (!renderer.init(gpu, interop, uploader, eyeTargets, settings.environments(), setupIntro.due())) return 1;
  renderer.setTestPattern(opts.xrTest);
  renderer.setMenuLodBias(opts.menuLodBias);
  if (opts.menuLodBias != 0.0f) std::printf("Menu sharpness: mip bias %g\n", opts.menuLodBias);
  if (opts.xrTest) std::printf("XR test: the eyes show a pulsing colour instead of the scene\n");
  MirrorWindow mirror;
  if (mirrorWindow) {
    if (mirror.init(gpu, mirrorWindow.get(), xr.eyeFormat()))
      renderer.setMirror(&mirror);
    else
      mirrorWindow.reset();
  }
  // The keyboard and the clipboard go through the mirror's window; without
  // it the hidden one gets no keys.
  GLFWwindow* input = mirrorWindow ? mirrorWindow.get() : glContext.window();
  DirectVideo direct;  // before the player, which hands it frames
  if (requirements.directVideo && direct.init(gpu)) renderer.setDirectVideo(&direct);
  VideoPlayer player;
  QuitWatchdogArm quitWatchdogArm;
  if (!player.init(opts.hwdec, interop, glContext, opts.timing, opts.decoderQueue)) return 1;
  Sound sound{player, settings};
  sound.start();
  if (direct.available()) player.setDirectVideo(&direct);
  DirectDepth directDepth;  // automatic focus on frames handed out, which stay out of GL
  if (direct.available() && !directDepth.init(gpu, direct))
    std::printf("Focus: no automatic focus on decoded frames mpv hands out\n");
  Menu menu;
  if (!menu.init(uploader)) return 1;
  if (showSetup && !menu.startSetup(setupForced, setupChoices.places)) return 1;
  if (setupIntro.due()) menu.setupIntroPiece(Menu::IntroLayer::Backdrop);
  ReleaseUpdate releaseUpdate;  // inert unless the GitHub install launcher opts in
  LaunchDialogs launchDialogs{std::move(whatsNew.releases)};
  DiagnosticsExport diagnostics;
  Subtitles subtitles{player, settings, uploader};
  if (!subtitles.init(uploader)) return 1;
  // "Loading …" shown instead of the video while a file opens, or why it
  // doesn't play. Drawn once before playback starts.
  NoticeCanvas loadingText(2);  // a line from Relay under it
  if (!loadingText.init(uploader)) return 1;
  loadingText.set(menu, NoticeIcon::None, strings().loading);
  SeekPreview seekPreview;
  if (!seekPreview.init(interop, opts.previewHwdec, uploader, glContext)) return 1;
  // "Recentering in 2 …"; "Viewpoint: 15 % closer" while the stick moves it,
  // a gesture's value in its ring while a twist changes it, or what a
  // button's job said, whichever changed last;
  // "Passthrough on: green screen video"; "microSD card: HOLIDAY", "Now in
  // the file explorer".
  Notices notices;
  if (!notices.init(uploader)) return 1;
  // microSD cards and USB drives; on the Frame the app mounts those SteamOS
  // leaves alone.
  RemovableDrives drives;
  drives.start(kStandaloneHeadset);
  Passthrough::Workers passthroughWorkers;  // stopped after the library's last writes

  // Frame rates and drops over the video: the setting's, or the command
  // line's for this run until the menu switches it.
  PerformanceReadout readout;
  if (!readout.init(uploader)) return 1;
  readout.show(opts.showPerformance || settings.showPerformance, player, glfwGetTime());
  Autofocus autofocus;  // without it, only manual stereo focus
  autofocus.init(opts.timing);
  // A packed mask's second layer showing late (mask_probe.h), from GL or
  // from frames handed out.
  MaskProbe maskProbe;
  const bool maskProbeReady = maskProbe.init();
  // ... also the key picker's for those frames: the two never read at once
  // (a key is used only without the mask).
  DirectDepth maskProbeDirect;
  const bool maskProbeDirectReady =
      direct.available() && maskProbeDirect.init(gpu, direct, MaskProbe::kGrid, 2 * MaskProbe::kGrid);
  KeyPick keyPick;  // the background key's colour, pointed at
  {
    const auto start = std::chrono::steady_clock::now();
    const bool ready = keyPick.init();
    std::printf("Key picker: %s (%.1f ms)\n", ready ? "ready" : "GL read unavailable",
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start)
                    .count());
  }
  FocusTargetSelector focusTargets;  // head direction or eye gaze
  EyeEvidence eyeEvidence;           // the menu's clicks and looks sent to SteamVR's eye tracking (its setting)
  GazeGuard gazeGuard;               // hold clicks until the tracker has enough panel observations
  if (xr.input().gaze().available) gazeGuard.start();
  FocusMarker focusMarker;
  if (!focusMarker.init(uploader)) return 1;
  Thumbnailer thumbnailer;
  menu.setThumbnailer(&thumbnailer);
  thumbnailer.start();
  PhotoPreloader photoPreloader;  // the next photo, decoded ahead
  photoPreloader.start(interop);
  VideoMemory memory;  // settings kept before the library, carried over into it
  memory.load();
  Library library;
  library.load();
  LibraryIndex libraryIndex;  // the videos in the pinned folders (library_index.h)
  if (!setupForced) libraryIndex.start();  // it writes its own file
  menu.setLibraryIndex(&libraryIndex);
  Offline offline;  // offline downloads (offline.h)
  offline.start();
  AppLock appLock{settings, offline};  // locked, or sources hidden, from the start if a PIN is set
  menu.setServices({&library, &offline, &appLock});
  // Stash (optional, docs/stash.md): none while it is off or not set up.
  std::unique_ptr<Stash> stash;
  // Funscripts on a device (script_player.h): nothing of it runs while off.
  ScriptPlayer scripts;
  scripts.configure(settings.scripts);
  offline.setScripts(settings.scripts.enabled);
  if (settings.stash.enabled && !settings.stash.url.empty() && !setupForced)
    stash = std::make_unique<Stash>(settings.stash, library);
  menu.setStash(stash.get());
  StashCommands stashCommands{settings, library, menu, stash};
  subtitles.start();
  player.setMipmaps(settings.videoMipmaps);
  player.setSharpened(settings.sharpen > 0);
  player.setDeinterlace(settings.deinterlace);
  quality.reportAntiShimmer(opts.antiShimmerSet ? "command line" : "settings");
  // Frame: a new video frame is shown from the next headset frame on, so the
  // eyes never wait for its V4L2 decoding, Main 10 conversion and mpv render
  // (--video-pipeline). Set up once the runtime gives its frame period.
  const bool pipelineVideo =
      opts.videoPipeline < 0 ? platform.pipelineByDefault : opts.videoPipeline == 1;
  std::printf("Video pipeline: %s\n", pipelineVideo ? "on, one headset frame ahead" : "off");
  // A frame that would look like the last one drawn is not drawn: the
  // runtime shows that one again (frame_reuse.h). The setting decides,
  // --frame-reuse at start.
  frameReuse.setEnabled(opts.frameReuse < 0 ? settings.frameReuse : opts.frameReuse == 1);
  std::printf("Frame reuse: %s\n", frameReuse.enabled() ? "on" : "off");
  seekPreview.setEnabled(settings.seekPreview);
  FolderMemory folders;
  folders.load();
  menu.setFolderMemory(&folders);
  menu.setStartDirectory(settings.lastFolder);
  menu.setGallery(settings.gallery);
  menu.setVideoSection(settings.videoSection);
  menu.setKeyboardLayout(settings.keyboardLayout, settings.keyboardOther);

  RunningVideo running{player, settings, library};
  CommandInbox inbox;  // the keyboard's and the control socket's commands, run in poll
  ControlSocket control;
  if (!opts.control.empty()) control.listen(opts.control);
  DeoRemote deoRemote;  // other apps' remote control (deo_remote.h): nothing runs while off
  RelayLink relay;  // VideoFrameVR Relay on the PC (relay_link.h): nothing runs while off
  ChatTablet chatTablet{settings, relay, uploader};  // closed, nothing of it runs
  MovieTvServers movieTv{player.decodes(), offline, library.keyedTracks()};
  KeyboardInput keys{inbox, running, appLock};
  glfwSetWindowUserPointer(input, &keys);
  glfwSetKeyCallback(input, [](GLFWwindow* window, int key, int /*scancode*/, int action, int mods) {
    static_cast<KeyboardInput*>(glfwGetWindowUserPointer(window))->onKey(window, key, action, mods);
  });
  glfwSetCharCallback(input, [](GLFWwindow* window, unsigned int codepoint) {
    static_cast<KeyboardInput*>(glfwGetWindowUserPointer(window))->onChar(codepoint);
  });
  printControls();

  Deletion deletion{menu, player, settings, library, libraryIndex, offline, stash, appLock};
  Passthrough passthrough{settings, library, xr, passthroughWorkers, running.video, running.currentFile,
                          running.format};
  MenuGrab menuGrab;
  ScreenControl screenControl;
  // The gestures (gesture_input.h), and what the app does for them (set up
  // below, before the frames).
  GestureInput gestureInput;
  GestureInput::Host gestureHost;
  PictureDrag turnDrag;
  ViewpointStick viewpointStick;
  Recentering recentering;
  FloorCentre floorCentre;  // SteamVR's look's floor, which Recenter centres too
  RoomSeats roomSeats{settings, running.screen};
  double lastFrameTime = glfwGetTime();
  SettledLine samplingLog;  // the pixel path per eye, for the console

  MenuPanels panel;
  MenuDepth menuDepth{panel, settings};
  if (appLock.hides(opts.file)) opts.file.clear();  // the menu opens, as without one
  if (!library.available()) {
    launchDialogs.libraryUnavailable();
    // Show the warning even when starting directly into a video.
    if (!opts.file.empty() && opts.startMenu == StartMenu::None) opts.startMenu = StartMenu::Strip;
  }
  if (player.outdatedDriver() && !settings.updateSteamosSeen) launchDialogs.steamosOutdated();
  // --open-menu's page, or without a video the file browser, as soon as the
  // head is tracked.
  StartPage startPage{opts.startMenu, opts.file.empty() && !showSetup};
  SetupPlacement setupPlacement;
  // The hints after setup (hints.h): this profile's, or (--first-run) the
  // run's once its setup ends.
  Hints hints;
  hints.load(setupForced ? std::string() : settings.hints, !setupForced);
  // The Library's "You're all set" once setup is finished, until dismissed
  // or a video starts; kept for the next start, but not by --first-run.
  bool setupBanner = settings.setupBanner;
  PanelFades panelFades{menu, panel, seekPreview, setupPlacement, setupIntro};
  if (!panelFades.init(uploader)) return 1;
  ControllerView controllerView{xr.controllerModels(), menu};
  StickSeek stickSeek{player, panel};
  HeadsetBattery headsetBattery;
  Surroundings surroundings;
  SteamvrSettings steamvrSettings;  // for SteamVR's look (Environment::SteamVr)
  if (settings.environment == Environment::SteamVr ||
      settings.environmentFor(true) == Environment::SteamVr)
    steamvrSettings.start();  // else once it's chosen
  DecoderRescue decoderRescue{player, menu, panel, settings, running};
  ButtonJobs buttonJobs{player, sound, running, settings, library};
  HoldRepeat turnLeft(0.5, 0.35), turnRight(0.5, 0.35);  // A and D
  // The controllers' buttons as jobs (controls.h), by each hand's type.
  ControlInput controlInput;
  SetupInput setupInput{menu, setupPlacement, setupIntro, controlInput};
  PairedControllers paired{xr.input()};
  HoldRepeat cursorLeft(0.5, 0.07), cursorRight(0.5, 0.07);  // as the keyboard's keys repeat
  ValueStick valueStick;  // a pointed value stepped by either stick (value_adjust.h)
  Haptics haptics;
  ListScroll listScroll;
  PlaybackSession session{player, settings, library, memory, offline, stash, scripts, running, menu,
                          notices, photoPreloader, seekPreview, deletion, passthrough, stickSeek,
                          gestureInput, gestureHost, controlInput, movieTv, appLock};
  deletion.closeVideo = [&session] { session.close(); };
  session.start(opts.file);
  quality.startUserPresetListing();
  BarsProbe barsProbe{gpu, direct.available() ? &direct : nullptr};  // PictureBars' looks at new frames
  PictureBars pictureBars{settings, library, running, player, barsProbe};

  running.matchPreset = [&quality] { quality.matchPreset(); };

  FrameLoop loop{{opts, platform, xr, setupForced, setupChoices, settings, serverNamed, gpu,
                  interop, uploader, foveation, frameReuse, quality, eyeTargets, renderer, mirror,
                  input, player, sound, directDepth, direct, menu, releaseUpdate, launchDialogs,
                  diagnostics, subtitles, loadingText, seekPreview, notices, drives, readout,
                  autofocus, maskProbe, maskProbeReady, maskProbeDirect, maskProbeDirectReady,
                  keyPick, focusTargets, eyeEvidence, gazeGuard, focusMarker, thumbnailer, photoPreloader,
                  library, libraryIndex, offline, stash, scripts, stashCommands, pipelineVideo,
                  running, inbox, control, deoRemote, relay, chatTablet, movieTv, appLock, keys, deletion, passthrough,
                  menuGrab, screenControl, gestureInput, gestureHost, turnDrag, viewpointStick,
                  recentering, floorCentre, roomSeats, lastFrameTime, samplingLog, panel, menuDepth, startPage,
                  setupPlacement, setupIntro, hints, setupBanner, panelFades, controllerView,
                  stickSeek, headsetBattery, surroundings, steamvrSettings, decoderRescue, buttonJobs, turnLeft, turnRight,
                  controlInput, setupInput, paired, cursorLeft, cursorRight, valueStick, haptics,
                  listScroll, session, pictureBars}};
  loop.installGestureHost();
  stickSeek.buzz = [&](int hand, float amplitude, double seconds) { haptics.pulse(hand, amplitude, seconds); };
  menuGrab.buzz = [&](int hand, float amplitude, double seconds) { haptics.pulse(hand, amplitude, seconds); };
  chatTablet.buzz = [&](int hand, float amplitude, double seconds) { haptics.pulse(hand, amplitude, seconds); };
  turnDrag.buzz = [&](int hand, float amplitude, double seconds) { haptics.pulse(hand, amplitude, seconds); };

  while (!loop.quitAsked() && !quitSignal && !glfwWindowShouldClose(input)) {
    if (!loop.runFrame()) break;
  }
  if (quitSignal) std::printf("Quitting (signal %d)\n", static_cast<int>(quitSignal));
  if (opts.timing) std::printf("Frame reuse: frames %s\n", loop.reuseReport(nullptr).c_str());
  if (opts.timing) std::printf("Drawn ahead: frames %s\n", loop.aheadTotals().c_str());
  running.saveUnsaved();
  sound.save();
  running.keepSharpen();
  session.shutdown();
  movieTv.shutdown();
  gpu.savePipelineCache();
  return gpu.lost() || xr.failed() ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  // Line by line, so a log of the output is complete even if the player is killed.
  std::setvbuf(stdout, nullptr, _IOLBF, 0);
  // glibc raises its mmap threshold to as much as 32 MiB once a large block is
  // freed; 8K pictures (about 30 MB a plane, e.g. the green screen check's)
  // then come from heaps that keep the memory after each file.
  mallopt(M_MMAP_THRESHOLD, 1 << 20);
  Options opts;
  if (const std::optional<int> code = parseOptions(argc, argv, opts)) return *code;
  std::atexit(restartIfRequested);  // before the run log starts, so it runs after the log ends
  startRunLog();
  printRunHeader();
  if (opts.stashSync) {
    // The setup in use; with none on, the one that has a server.
    const Settings saved = loadSettings();
    StashSettings stash = saved.stash;
    for (const StashSettings& other : saved.otherServers)
      if (stash.url.empty() && !other.url.empty()) stash = other;
    setServerName(mediaServer(stash.kind).name());
    return runStashSyncDiagnostic(stash);
  }
  // The file browser starts next to the video, which needs an absolute path.
  if (!opts.file.empty() && opts.file.find("://") == std::string::npos) {
    std::error_code ec;
    const auto absolute = std::filesystem::absolute(opts.file, ec);
    if (!ec) opts.file = absolute.string();
  }
  opts.file = remote::lowerScheme(opts.file);

  glfwSetErrorCallback([](int code, const char* desc) {
    std::fprintf(stderr, "GLFW error %d: %s\n", code, desc);
  });
  if (!glfwInit()) return 1;

  catchQuitSignals();
  const char* startProblem = nullptr;
  const int rc = run(opts, startProblem);
  disarmQuitWatchdog();
  Stash::finishStopping();  // a sync under way gives up within about a second
  // The writes still waiting, while the static tables they read (gestureValues()) exist.
  drainConfigWork(kQuitLimit);

  glfwTerminate();
  if (startProblem) showStartProblem(startProblem);
  return rc;
}
