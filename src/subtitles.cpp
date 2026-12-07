#include "subtitles.h"

#include "flat_screen.h"
#include "menu_command.h"
#include "playback_state.h"
#include "running_video.h"
#include "scene_renderer.h"
#include "settings.h"
#include "video_format.h"
#include "video_player.h"
#include "vr_space.h"

#include <algorithm>

namespace {

constexpr float kSurroundSubtitleDistance = 2.5f;
constexpr float kSurroundSubtitleWidth = 2.0f;
constexpr float kSurroundSubtitleDrop = 0.55f;

}  // namespace

void Subtitles::start() { player_.setSubtitleStyle(settings_.subtitleSize / 100.0, settings_.subtitleRaise); }

bool Subtitles::handle(const MenuCommand& c) {
  switch (c.type) {
    case MenuCommand::SetSubtitleSize:
    case MenuCommand::SetSubtitleRaise:
    case MenuCommand::SetSubtitleDistance:
      (c.type == MenuCommand::SetSubtitleSize    ? settings_.subtitleSize
       : c.type == MenuCommand::SetSubtitleRaise ? settings_.subtitleRaise
                                                 : settings_.subtitleDistance) = static_cast<int>(c.value);
      saveSettings(settings_);
      player_.setSubtitleStyle(settings_.subtitleSize / 100.0, settings_.subtitleRaise);
      return true;
    default: return false;
  }
}

void Subtitles::update(const VideoFormat& format) {
  // 3D and surround video always get floating subtitles (mpv's would be cut
  // in half or end up behind you); for 2D video the setting decides.
  const bool floating = settings_.floatingSubtitles || format.stereo != StereoLayout::Mono ||
                        format.projection != Projection::Flat;
  player_.setSubtitlesInFrame(!floating);
  player_.setSubtitleCanvas(eyeDisplayAspect(format, player_.aspect()));
  text_.setText(floating ? player_.playback().subtitleText : "");
}

void Subtitles::addTo(FrameScene& scene, const Frame& frame) {
  const RunningVideo& running = *frame.running;
  std::vector<OverlayDraw>& overlays = scene.overlays;
  // Not the line of a video just closed (update() forgets it next frame).
  if (!text_.empty() && frame.headValid && !frame.loading && !running.currentFile.empty()) {
    PanelItem item;
    item.model = textPlace(running, player_.aspect(), frame.headPos, yawFromQuat(frame.headRot));
    item.texture = text_.texture();
    overlays.push_back(item);
  }
  // Picture subtitles where the disc puts them: on a flat screen part of
  // the picture (FrameScene::onPicture).
  pictures_.update(player_.subtitlePicture());
  if (!pictures_.empty() && !frame.loading && frame.picture) {
    const float eyeAspect = eyeDisplayAspect(running.format, frame.frameAspect);
    // As opaque as the video: its opacity (percent) applies only where the room shows.
    const float opacity = scene.clear == ClearMode::Transparent ? scene.video->opacity / 100.0f : 1.0f;
    if (running.format.projection == Projection::Flat)
      pictures_.addTo(scene.onPicture, running.screen, eyeAspect, opacity);
    else if (frame.headValid)
      pictures_.addTo(overlays, canvasAhead(frame.headPos, yawFromQuat(frame.headRot), eyeAspect));
  }
}

// Where floating subtitles go: on the bottom edge of the flat screen, or for
// surround video below the line of sight, moving with the head's heading.
// The user's subtitle size, raise (percent of the picture) and distance apply.
Mat4 Subtitles::textPlace(const RunningVideo& running, float frameAspect, Vec3 headPos,
                          float headYaw) const {
  const ScreenPlacement& s = running.screen;
  const float scale = settings_.subtitleSize / 100.0f;
  // 0 is where the user found them best: 30% of the picture lower than the
  // first placement (on the flat screen: below the picture).
  const float raise = (settings_.subtitleRaise - 30) / 100.0f;
  if (running.format.projection == Projection::Flat) {
    const ScreenSurface screen(s, eyeDisplayAspect(running.format, frameAspect));
    const float screenH = screen.height();
    const float w = screen.width() * 0.8f * scale, h = w / SubtitleOverlay::kAspect;
    const Vec3 local = {0.0f, -screenH / 2 + h / 2 + screenH * (0.04f + raise),
                        -(screen.distance() - 0.05f)};
    return screen.pose() * translation(local) * scaling(w, h, 1);
  }
  const float distance = settings_.subtitleDistance / 100.0f;
  const float k = distance / kSurroundSubtitleDistance;  // keep the size as seen
  const float w = kSurroundSubtitleWidth * scale * k, h = w / SubtitleOverlay::kAspect;
  const float drop = (kSurroundSubtitleDrop - raise * kSurroundSubtitleDistance) * k;
  // Right along with the head's heading, at once.
  Vec3 center = headPos + forwardFromYaw(headYaw) * distance;
  center.y -= drop;
  return translation(center) * rotationY(headYaw) * scaling(w, h, 1);
}

// Picture subtitles of surround video: the picture they are laid out on
// (one eye's, eyeAspect its width / height), ahead at the subtitle
// distance, as wide as text subtitles can be there and moving with the
// heading. Its bottom, where they usually are, about where the text goes.
Mat4 Subtitles::canvasAhead(Vec3 headPos, float headYaw, float eyeAspect) const {
  const float distance = settings_.subtitleDistance / 100.0f;
  const float k = distance / kSurroundSubtitleDistance;
  const float w = kSurroundSubtitleWidth * k, h = w / std::max(eyeAspect, 0.1f);
  Vec3 center = headPos + forwardFromYaw(headYaw) * distance;
  center.y -= kSurroundSubtitleDrop * k - 0.4f * h;
  return translation(center) * rotationY(headYaw) * scaling(w, h, 1);
}
