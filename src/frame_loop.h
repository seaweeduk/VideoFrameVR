// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "draw_ahead.h"
#include "frame_reuse.h"
#include "frame_scene.h"
#include "frame_timer.h"
#include "gesture_input.h"
#include "gl_util.h"
#include "stereo_correction.h"
#include "xmath.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

struct GLFWwindow;
class AppLock;
class Autofocus;
class ButtonJobs;
class ChatTablet;
class CommandInbox;
class ControlInput;
class ControlSocket;
struct ControllerState;
class ControllerView;
class DecoderRescue;
class Deletion;
class RelayLink;
class MovieTvServers;
class DeoRemote;
class DiagnosticsExport;
class DirectDepth;
class DirectVideo;
class EyeEvidence;
class EyeTargets;
struct FocusInput;
class FocusMarker;
struct FocusOutput;
struct FocusSettings;
class FocusTargetSelector;
class Foveation;
class GazeGuard;
class GlInterop;
class GpuContext;
struct HandState;
class Haptics;
class HeadsetBattery;
class Surroundings;
class SteamvrSettings;
class Hints;
class HoldRepeat;
struct JobInput;
class KeyPick;
struct KeyboardInput;
class LaunchDialogs;
class Library;
class LibraryIndex;
class ListScroll;
class MaskProbe;
class Menu;
struct MenuCommand;
class MenuDepth;
class MenuGrab;
struct MenuPanels;
class MirrorWindow;
class NoticeCanvas;
class Notices;
class Offline;
struct Options;
class PairedControllers;
class PanelFades;
class Passthrough;
class PerformanceReadout;
class PhotoPreloader;
class FloorCentre;
class PictureBars;
class PictureDrag;
struct PlatformPolicy;
class PlaybackSession;
class Quality;
class Recentering;
class ReleaseUpdate;
class RemovableDrives;
class RoomSeats;
class RunningVideo;
class SceneRenderer;
class ScreenControl;
class ScriptPlayer;
class SeekPreview;
struct Settings;
class SettledLine;
struct SetupChoices;
class SetupInput;
class SetupIntro;
class SetupPlacement;
class SharedImage;
class Sound;
class StartPage;
class Stash;
class StashCommands;
class StickSeek;
class Subtitles;
struct Texture;
class Thumbnailer;
class Uploader;
class ValueStick;
class VideoPlayer;
class ViewpointStick;
class XrContext;

// The media server's name in the strings: the kind's in use; every
// kind's ("Stash or XBVR") while none is, and in first-run setup, which
// connects to any.
std::string serverNameNow(const Settings& settings, bool inSetup);

// What of run() the frame loop's phases use: its owners by reference, a few
// values it settled at start-up, by the names run() gives them.
struct FrameLoopParts {
  const Options& opts;
  const PlatformPolicy& platform;
  XrContext& xr;
  const bool setupForced;
  SetupChoices& setupChoices;
  Settings& settings;
  std::string& serverNamed;
  GpuContext& gpu;
  GlInterop& interop;
  Uploader& uploader;
  Foveation& foveation;
  FrameReuse& frameReuse;
  Quality& quality;
  EyeTargets& eyeTargets;
  SceneRenderer& renderer;
  MirrorWindow& mirror;
  GLFWwindow* input;
  VideoPlayer& player;
  Sound& sound;
  DirectDepth& directDepth;
  DirectVideo& directVideo;
  Menu& menu;
  ReleaseUpdate& releaseUpdate;
  LaunchDialogs& launchDialogs;
  DiagnosticsExport& diagnostics;
  Subtitles& subtitles;
  NoticeCanvas& loadingText;
  SeekPreview& seekPreview;
  Notices& notices;
  RemovableDrives& drives;
  PerformanceReadout& readout;
  Autofocus& autofocus;
  MaskProbe& maskProbe;
  const bool maskProbeReady;
  DirectDepth& maskProbeDirect;
  const bool maskProbeDirectReady;
  KeyPick& keyPick;
  FocusTargetSelector& focusTargets;
  EyeEvidence& eyeEvidence;
  GazeGuard& gazeGuard;
  FocusMarker& focusMarker;
  Thumbnailer& thumbnailer;
  PhotoPreloader& photoPreloader;
  Library& library;
  LibraryIndex& libraryIndex;
  Offline& offline;
  std::unique_ptr<Stash>& stash;
  ScriptPlayer& scripts;
  StashCommands& stashCommands;
  const bool pipelineVideo;
  RunningVideo& running;
  CommandInbox& inbox;
  ControlSocket& control;
  DeoRemote& deoRemote;
  RelayLink& relay;
  ChatTablet& chatTablet;
  MovieTvServers& movieTv;
  AppLock& appLock;
  KeyboardInput& keys;
  Deletion& deletion;
  Passthrough& passthrough;
  MenuGrab& menuGrab;
  ScreenControl& screenControl;
  GestureInput& gestureInput;
  GestureInput::Host& gestureHost;
  PictureDrag& turnDrag;
  ViewpointStick& viewpointStick;
  Recentering& recentering;
  FloorCentre& floorCentre;
  RoomSeats& roomSeats;
  double& lastFrameTime;
  SettledLine& samplingLog;
  MenuPanels& panel;
  MenuDepth& menuDepth;
  StartPage& startPage;
  SetupPlacement& setupPlacement;
  SetupIntro& setupIntro;
  Hints& hints;
  bool& setupBanner;
  PanelFades& panelFades;
  ControllerView& controllerView;
  StickSeek& stickSeek;
  HeadsetBattery& headsetBattery;
  Surroundings& surroundings;
  SteamvrSettings& steamvrSettings;  // for SteamVR's look (Environment::SteamVr)
  DecoderRescue& decoderRescue;
  ButtonJobs& buttonJobs;
  HoldRepeat& turnLeft;
  HoldRepeat& turnRight;
  ControlInput& controlInput;
  SetupInput& setupInput;
  PairedControllers& paired;
  HoldRepeat& cursorLeft;
  HoldRepeat& cursorRight;
  ValueStick& valueStick;
  Haptics& haptics;
  ListScroll& listScroll;
  PlaybackSession& session;
  PictureBars& pictureBars;
};

// The frame loop's phases, over the owners run() makes:
// one runFrame() a frame until it returns false. Made once, after the
// owners, which it borrows; what only the phases keep is its own.
class FrameLoop : private FrameLoopParts {
 public:
  using Parts = FrameLoopParts;
  explicit FrameLoop(const Parts& parts);
  FrameLoop(const FrameLoop&) = delete;
  FrameLoop& operator=(const FrameLoop&) = delete;
  FrameLoop(FrameLoop&&) = delete;
  FrameLoop& operator=(FrameLoop&&) = delete;

  // The gesture host's callbacks, set once before the frames.
  void installGestureHost();
  // One iteration of the loop; false stops it.
  bool runFrame();
  // Quit asked for by the runtime or the app: the loop ends.
  bool quitAsked() const { return xrQuit || app.quit; }
  std::string reuseReport(const unsigned long long* since);
  std::string aheadTotals() const { return ahead.totals(); }

 private:
  struct App {
    // Asked for until the frame loop takes it: to quit, to open or close the
    // menu.
    bool quit = false;
    bool toggleMenu = false;
  };

  void say(std::string text);
  void hideSetupBanner();
  void finishSetup(bool finished);
  bool roomKeyed();
  void execute(const MenuCommand& c);
  void choosePicture();
  void chooseRoom();
  void findPicture();
  bool poll();
  bool startFrame();
  void trackHead();
  const JobInput& readControllers();
  void runJobs(const JobInput& jobs);
  void handInput(const JobInput& jobs, const ControllerState& input);
  void stickInput(const ControllerState& input);
  void pointAtMenu(const HandState& hand);
  FocusOutput findFocus(FocusInput& focusIn, const FocusSettings& focusSettings);
  void menuDialogs();
  bool opening() const;
  void updateMenu(const ControllerState& input, const HandState& hand,
                  const FocusSettings& focusSettings, const FocusInput& focusIn);
  void showHints(const ControllerState& input);
  void buildScene(const HandState& hand, const FocusInput& focusIn, const FocusOutput& focusOut);
  bool submitFrame();
  bool drawEyes(const FrameReuse::Frame& frame);
  void drawFrameAhead();
  void predictCorrection(VideoDraw& video) const;
  void updateFoveation();
  bool headFree() const;  // no stereo correction follows the head

  bool peeking = false;  // Peek at the room is held: the room shows instead of the video
  bool chatPeeking = false;  // Peek at chat is held: chat shows, also when it is off
  std::optional<double> softwareSince;  // the video has played in software decoding since
  double pipelinePeriod = 0;
  App app;
  uint64_t hintBindingsSeen = 0;  // paired.version() the menu's hints have
  const Texture* hintTexture = nullptr;
  int hintW = 0, hintH = 0;
  int chosenHand = 1;  // the hand that last pulled its trigger or opened the menu
  bool xrQuit = false;
  FrameTimer timer;
  double resolutionCycleAt;
  size_t resolutionCycleStep = 0;
  FrameScene scene;  // what each frame draws
  // Frames shown again and drawn, by FrameReuse::Reason: for --timing's
  // lines and its totals at the end.
  unsigned long long framesBy[FrameReuse::kReasons] = {}, framesReported[FrameReuse::kReasons] = {};
  DrawAhead ahead;  // eye images drawn before the runtime's wait
  EyeCorrection shownCorrection;  // the left eye's stereo correction, as last drawn
  float distanceAhead = 0;  // findFocus: focus for the next drawFrameAhead
  // What each frame works out, set by the phase named and read by the ones
  // after it.
  // poll: where passthrough shows this frame.
  bool passthroughAvailable = false, canBlend = false, alphaPassthrough = false,
       keyPassthrough = false, blended = false, peek = false, roomMatching = false;
  bool shouldRender = false;  // startFrame: the runtime has this frame drawn
  // The picture for the scene, and for GL (depth estimation): the video's
  // frame just rendered, if any, or the photo once it is all uploaded.
  bool photo = false, loading = false;
  const Texture* videoImage = nullptr;
  GLuint videoTexture = 0;
  SharedImage* photoImage = nullptr;
  float frameAspect = 1.0f;
  ShownPart shownPart;
  int photoWidth = 0, photoHeight = 0;
  bool stillLoading = false;
  bool pictureOpen = false;  // the environment behind playback or the menu alone
  // trackHead
  double now = 0;
  Vec3 headPos;
  Quat headRot;
  bool headValid = false;
  Mat4 frame, menuAt;
  // readControllers, runJobs, handInput, stickInput: what this frame's input did.
  int activeHand = 1;  // the hand whose pointer drives the menu
  bool openedNow = false, menuBroughtBack = false;
  bool stickScrolled = false, recentered = false, volumeTwisted = false;
  bool practising = false, listMode = false, keyPicking = false;
  float dt = 0;
  bool atMenu[2] = {false, false};  // each hand's pointer is on a menu panel
  bool onMenu[2] = {false, false};  // ... or on chat, with the menu open
  // pointAtMenu: the pointer ray against the menu panels.
  Vec3 rayOrigin, rayDir, hitPoint;
  float hitU = 0, hitV = 0;
  int hitPanelId = -1;
  bool pointing = false, hitPanel = false;
  // submitFrame: what the last frame's eye images depended on, drawn or not,
  // and Uploader::canvasesGone() as its scene was drawn.
  FrameReuse::Frame shown;
  uint64_t shownCanvases = 0;
};
