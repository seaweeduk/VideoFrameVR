// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "running_video.h"

#include "file_util.h"
#include "focus_settings.h"
#include "library.h"
#include "menu_command.h"
#include "menu_view.h"
#include "passthrough.h"
#include "see_through.h"
#include "settings.h"
#include "value_ranges.h"
#include "video_mipmaps.h"
#include "video_player.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

void printFormat(const VideoFormat& f, const char* reason) {
  std::printf("Format (%s): %s, %s%s%s\n", reason, projectionName(f.projection), stereoName(f.stereo),
              f.packing != Packing::Auto ? ", packing " : "",
              f.packing != Packing::Auto ? packingName(f.packing) : "");
}

RunningVideo::RunningVideo(VideoPlayer& player, Settings& settings, Library& library)
    : player(player), settings(settings), library(library) {
  screen.size = settings.screen;
  environments = settings.environments();
}

void RunningVideo::zoomBy(double percent) {
  video.zoom = std::clamp(video.zoom + static_cast<float>(percent / 100),
                          VideoSettings::kMinZoomPercent / 100.0f,
                          VideoSettings::kMaxZoomPercent / 100.0f);
  screen.zoom = video.zoom;
  unsavedParts |= VideoSettings::kZoom;  // stored with the rest if the video changes first
}

void RunningVideo::zoomLetGo() {
  video.zoom = std::round(video.zoom * 100) / 100;
  screen.zoom = video.zoom;
  storeVideoSoon(VideoSettings::kZoom);
}

void RunningVideo::storeVideo(unsigned parts) { library.setSettings(currentFile, video, parts); }

void RunningVideo::storeVideoSoon(unsigned parts) {
  unsavedParts |= parts;
  if (!saveAt) saveAt = glfwGetTime() + 0.5;
}

void RunningVideo::saveUnsaved() {
  // A zoom being held: in whole percents, as when let go.
  if (unsavedParts & VideoSettings::kZoom) {
    video.zoom = std::round(video.zoom * 100) / 100;
    screen.zoom = video.zoom;
  }
  // The screen's size is a setting for all videos (kScreen only marks it).
  if (const unsigned parts = unsavedParts & ~VideoSettings::kScreen) storeVideo(parts);
  if (unsavedParts & VideoSettings::kScreen) saveSettings(settings);  // settings.screen
  unsavedParts = 0;
  saveAt.reset();
}

void RunningVideo::recenter(Vec3 head, const Mat4& frame, bool keepFlat) {
  otherScreen.reset();
  ScreenPlacement& front = keepFlat ? otherScreen.emplace() : screen;
  front.anchorPosition = head;
  front.anchorRotation = frame;
  front.turn = 0;
}

void RunningVideo::selectScreen(bool surround) {
  if (surround == showingSurround) return;
  showingSurround = surround;
  if (!otherScreen) return;
  std::swap(screen.anchorPosition, otherScreen->anchorPosition);
  std::swap(screen.anchorRotation, otherScreen->anchorRotation);
  std::swap(screen.turn, otherScreen->turn);
}

bool RunningVideo::fixedScreen(bool pictureOpen) const {
  // Commands can follow a selection before the next draw, including
  // opening a film. Use the requested mount without loading its mesh.
  return (!pictureOpen || format.projection == Projection::Flat) &&
         hasRoom(settings.environmentFor(pictureOpen));
}

void RunningVideo::keepScreenSize() {
  screen.size = screen.size.clamped();
  settings.screen = screen.size;
  storeVideoSoon(VideoSettings::kScreen);
}

void RunningVideo::raiseScreen(float meters) {
  screen.size.elevation += meters;
  keepScreenSize();
}

void RunningVideo::applyVideoSettings() {
  if (video.hasFormat) {
    format = video.format;
    printFormat(format, "remembered");
  }
  screen.zoom = video.zoom;
  screen.size = settings.screen;
  player.setPicture(video.brightness, video.contrast, video.saturation);
  player.setTvGamma(settings.tvGamma);
  // Before the decoder opens, which keeps the capture it starts with.
  if (!isPhotoFile(currentFile)) player.setMipmaps(mipmapsFor(settings, format));
}

void RunningVideo::applyPicture(unsigned parts) {
  if (parts != VideoSettings::kZoom)
    player.setPicture(video.brightness, video.contrast, video.saturation);
  screen.zoom = video.zoom;
  storeVideoSoon(parts);
}

void RunningVideo::keepSharpenSoon() {
  if (!sharpenSaveAt) sharpenSaveAt = glfwGetTime() + 0.5;
}

void RunningVideo::keepSharpen() {
  if (!sharpenSaveAt) return;
  sharpenSaveAt.reset();
  matchPreset();
  saveSettings(settings);
}

void RunningVideo::saveDue(bool zoomHeld) {
  if (saveAt && glfwGetTime() >= *saveAt) {
    // A zoom still held waits for its letting go.
    const unsigned held = zoomHeld ? unsavedParts & VideoSettings::kZoom : 0;
    unsavedParts &= ~held;
    saveUnsaved();
    unsavedParts |= held;
  }
  if (sharpenSaveAt && glfwGetTime() >= *sharpenSaveAt) keepSharpen();
}

void RunningVideo::moveViewpoint(ViewAxis axis, float radii) {
  setViewpoint(axis, video.viewpoint[axis] + radii);
}

void RunningVideo::setViewpoint(ViewAxis axis, float radii) {
  video.viewpoint.set(axis, radii);
  storeVideoSoon(VideoSettings::viewpointPart(axis));
}

unsigned RunningVideo::claimPassthrough() {
  if (!video.passthrough || video.passthroughChosen) return 0;
  video.passthroughChosen = true;
  return VideoSettings::kPassthrough | VideoSettings::kGreenScreen;
}

void RunningVideo::applyPassthroughToggle(bool available, Passthrough& passthrough) {
  if (togglePassthrough && !available) {
    // The video keeps its choice for a runtime that shows the room.
    togglePassthrough = false;
    std::printf("Passthrough: the runtime offers no alpha blending, so the camera cannot "
                "show\n");
  }
  if (togglePassthrough) {
    togglePassthrough = false;
    const unsigned claimed = claimPassthrough();
    video.passthrough = !video.passthrough;
    video.passthroughChosen = true;  // never switched by itself again
    storeVideo(VideoSettings::kPassthrough | claimed);
    std::printf("Passthrough: %s\n", video.passthrough ? "on" : "off");
    passthrough.switchedByHand();
  }
}

bool RunningVideo::handle(const MenuCommand& c, Passthrough& passthrough, bool pictureOpen) {
  switch (c.type) {
    case MenuCommand::SetVideoAudioTrim:
    case MenuCommand::SetVideoDialogueBoost:
    case MenuCommand::SetVideoReduceLoud:
    case MenuCommand::ResetVideoAudio:
      if (!pictureOpen || currentFile.empty() || isPhotoFile(currentFile)) break;
      if (c.type == MenuCommand::SetVideoAudioTrim) {
        const auto range = value_range::kAudioOffset;
        video.audioTrimMs = std::clamp(static_cast<int>(c.value), range.least, range.most);
        storeVideoSoon(VideoSettings::kAudioTrim);
      } else if (c.type == MenuCommand::SetVideoDialogueBoost) {
        const auto range = value_range::kDialogueBoost;
        if (c.value < 0) video.dialogueBoost.reset();
        else video.dialogueBoost = std::clamp(static_cast<int>(c.value), range.least, range.most);
        storeVideo(VideoSettings::kDialogue);
      } else if (c.type == MenuCommand::SetVideoReduceLoud) {
        if (c.value < 0) video.reduceLoud.reset();
        else video.reduceLoud = c.value != 0;
        storeVideo(VideoSettings::kReduceLoud);
      } else {
        video.take(VideoSettings{}, VideoSettings::kAudio);
        storeVideo(VideoSettings::kAudio);
      }
      break;
    case MenuCommand::SetBrightness:
      video.brightness = static_cast<int>(c.value);
      applyPicture(VideoSettings::kBrightness);
      break;
    case MenuCommand::SetContrast:
      video.contrast = static_cast<int>(c.value);
      applyPicture(VideoSettings::kContrast);
      break;
    case MenuCommand::SetSaturation:
      video.saturation = static_cast<int>(c.value);
      applyPicture(VideoSettings::kSaturation);
      break;
    case MenuCommand::SetWarmth:  // the colour balance: applied while drawing
    case MenuCommand::SetTint:
    case MenuCommand::SetExposure:
      if (const unsigned part = passthrough.setBalance(c)) storeVideoSoon(part);
      break;
    case MenuCommand::SetOpacity:  // applied while drawing
      video.opacity = static_cast<int>(c.value);
      storeVideoSoon(VideoSettings::kOpacity);
      break;
    case MenuCommand::SetZoom:
      video.zoom = static_cast<float>(c.value / 100.0);
      applyPicture(VideoSettings::kZoom);
      break;
    case MenuCommand::ResetPicture:
      video.brightness = video.contrast = video.saturation = 0;
      video.balance = {};
      passthrough.pictureReset();
      video.zoom = 1.0f;
      video.viewpoint = {};
      applyPicture(VideoSettings::kPicture | VideoSettings::kViewpoint);
      break;
    case MenuCommand::SetOriginForward:
      setViewpoint(ViewAxis::Forward, static_cast<float>(c.value / kViewpointUnits));
      break;
    case MenuCommand::SetOriginUp:
      setViewpoint(ViewAxis::Up, static_cast<float>(c.value / kViewpointUnits));
      break;
    case MenuCommand::SetOriginRight:
      setViewpoint(ViewAxis::Right, static_cast<float>(c.value / kViewpointUnits));
      break;
    case MenuCommand::SetScreenDistance:
    case MenuCommand::SetScreenHeight:
    case MenuCommand::SetScreenElevation:
    case MenuCommand::SetScreenCurve: {
      if (fixedScreen(pictureOpen)) break;
      ScreenSize& size = screen.size;
      (c.type == MenuCommand::SetScreenDistance    ? size.distance
       : c.type == MenuCommand::SetScreenHeight    ? size.height
       : c.type == MenuCommand::SetScreenElevation ? size.elevation
                                                   : size.curve) = static_cast<float>(c.value / 100);
      keepScreenSize();
      break;
    }
    case MenuCommand::ResetScreen:
      if (fixedScreen(pictureOpen)) break;
      screen.size = settings.screen = ScreenSize{};
      storeVideoSoon(VideoSettings::kScreen);
      break;
    case MenuCommand::SetSharpen:
      settings.sharpen =
          std::clamp(static_cast<int>(c.value), value_range::kSharpen.least, value_range::kSharpen.most);
      player.setSharpened(settings.sharpen > 0);
      keepSharpenSoon();
      break;
    case MenuCommand::TogglePackedMask: {
      // Nothing is stored when the choice is what the name says.
      const bool on = !packedMask(currentFile, video);
      video.packedMask = on == hasPackedAlpha(currentFile) ? std::nullopt
                                                           : std::optional<bool>(on);
      storeVideo(VideoSettings::kPackedMask | claimPassthrough());
      std::printf("Passthrough: mask in the video %s\n", on ? "on" : "off");
      break;
    }
    case MenuCommand::ToggleSecondLayer:
      video.secondLayerHidden = !video.secondLayerHidden;
      storeVideo(VideoSettings::kSecondLayer);
      std::printf("Passthrough: the mask's second layer %s\n",
                  video.secondLayerHidden ? "hidden" : "shown");
      break;
    case MenuCommand::ToggleGreenScreen:
    case MenuCommand::SetKeyStrength:
    case MenuCommand::SetKeySoftness:
    case MenuCommand::SetKeySpill:
    case MenuCommand::SetKeyShrink:
    case MenuCommand::SetKeyBackground: {
      GreenScreen& key = video.greenScreen;
      const int value = static_cast<int>(c.value);
      KeySliders& sliders = video.keySliders();
      if (c.type == MenuCommand::ToggleGreenScreen) key.on = !key.on;
      else if (c.type == MenuCommand::SetKeyBackground)
        key.source = value == static_cast<int>(KeySource::GreenScreen) ? KeySource::GreenScreen
                                                                       : KeySource::Automatic;
      else if (c.type == MenuCommand::SetKeyStrength) sliders.strength = value;
      else if (c.type == MenuCommand::SetKeySoftness) sliders.softness = value;
      else if (c.type == MenuCommand::SetKeyShrink) sliders.shrink = value;
      else sliders.spill = value;
      storeVideoSoon(VideoSettings::kGreenScreen | claimPassthrough());
      break;
    }
    case MenuCommand::ResetPassthrough: {
      // What the group shows: the key's sliders only while the green
      // screen is on (passthrough on, where the key applies) and removes
      // something, Match the room's strengths only while it is on.
      passthrough.resetMatch();
      unsigned parts = VideoSettings::kOpacity;
      if (video.passthrough && video.greenScreen.on && keyApplies(currentFile, format, video) &&
          video.keyRemoves()) {
        video.keySliders() = GreenScreen().sliders(video.colourKeyed());
        parts |= VideoSettings::kGreenScreen;
      }
      video.opacity = 100;
      storeVideoSoon(parts);
      break;
    }
    case MenuCommand::TogglePassthrough: togglePassthrough = true; break;
    case MenuCommand::SetFocus:
      if (applyFocusControl(static_cast<FocusControl>(c.option), c.value, video.hasFocus,
                            video.focus, settings.focus, settings.focusPrefs)) {
        matchPreset();  // a user's preset keeps the focus defaults
        saveSettings(settings);
      }
      storeVideo(VideoSettings::kFocus);
      break;
    default: return false;
  }
  return true;
}

void RunningVideo::fill(MenuView& view) const {
  view.audioTrimMs = video.audioTrimMs;
  view.videoDialogueBoost = video.dialogueBoost;
  view.videoReduceLoud = video.reduceLoud;
  view.format = format;
  view.halfPacked = isHalfPacked(format);
  view.screen = ScreenView::of(screen.size);
  view.currentFile = currentFile;
  view.greenScreen = video.greenScreen;
  view.colourKey = video.colourKeyed();
  view.keyColour = video.keyColour();
  view.fillChecked = video.fillCheckVersion > 0;
  view.greenScreenFound = video.greenCheckVersion > 0 && video.greenScreenFound;
  view.packedAlpha = packedMask(currentFile, video);
  view.maskFormat = maskFormat(format);
  view.maskLayers = video.maskLayersFound;
  view.secondLayerHidden = video.secondLayerHidden;
  view.opacity = video.opacity;
  view.photo = !currentFile.empty() && isPhotoFile(currentFile);
  view.brightness = video.brightness;
  view.contrast = video.contrast;
  view.saturation = video.saturation;
  view.zoom = video.zoom;
  for (int a = 0; a < kViewAxes; ++a)
    view.viewpoint[a] = static_cast<int>(std::lround(video.viewpoint.along[a] * kViewpointUnits));
}
