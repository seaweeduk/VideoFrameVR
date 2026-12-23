// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "picture_bars.h"

#include "bars_probe.h"
#include "file_util.h"
#include "library.h"
#include "location.h"
#include "menu_command.h"
#include "menu_view.h"
#include "running_video.h"
#include "settings.h"
#include "video_player.h"

#include <algorithm>
#include <cstdio>
#include <variant>

namespace {

// At most this share of the width or height is hidden at each end, whatever
// a stored answer says.
constexpr float kMostHidden = 0.45f;

}  // namespace

bool PictureBars::applies() const {
  return running.format.projection == Projection::Flat &&
         running.format.stereo == StereoLayout::Mono && settings.hideBars &&
         !running.currentFile.empty() && !isPhotoFile(running.currentFile);
}

PictureBars::~PictureBars() { report(); }

void PictureBars::update(const Input& in) {
  if (!applies()) {
    if (stage != Stage::Opening) forget();
    if (probe.busy()) takeAnswers(in.now);  // all stale: only their slots freed
    return;
  }
  ++iteration;
  if (stage == Stage::Checking) collect();
  if (in.opening != opening) {
    forget();
    opening = in.opening;
  }
  if (player.seekCount() != seeks) {
    seeks = player.seekCount();
    newGeneration();  // the picture still held is looked at again
    if (stage == Stage::Whole) hideAgain("a seek");
  }
  if (probe.busy()) takeAnswers(in.now);
  switch (stage) {
    case Stage::Opening:
      if (in.settled) settle(in.now, in.live);
      break;
    case Stage::Waiting:
      // The format check goes first: the video may turn out not flat.
      if (in.now >= checkAt && !in.formatPending &&
          (!player.renewable() || player.playback().bufferedForPreview())) startCheck();
      break;
    case Stage::Checking:
    case Stage::NoAnswer:
    case Stage::NoBars:
    case Stage::Hidden:
    case Stage::Whole: break;
  }
}

void PictureBars::forget() {
  if (stage == Stage::Opening) return;
  if (stage == Stage::Checking) check.start("", {}, VideoCheck::Kind::Bars);
  if (following()) {
    newGeneration();
    report();
    player.setNumberingFrames(false);
  }
  stage = Stage::Opening;
  run = 0;
  barsSince.reset();
}

void PictureBars::settle(double now, bool live) {
  const BarsCheck& stored = running.video.barsCheck;
  if (stored.version == VideoCheck::kBarsVersion) {
    fromAnswer(stored);
  } else if (isPartialDownload(running.currentFile)) {
    stage = Stage::NoAnswer;  // its later keyframes aren't there yet
  } else if (live || !player.canCheckPicture()) {
    stage = Stage::NoAnswer;
  } else {
    stage = Stage::Waiting;
    checkAt = now + 2.0;  // as the format check: the first seconds are playback's
  }
}

const std::string* PictureBars::checkPath() const {
  if (!isMovieTvItem(running.currentFile)) return &player.checkPath(running.currentFile);
  // The library keeps the version's stable locator. Read the registered
  // input for this open or its offline copy, never a second HLS stream.
  const auto& input = player.path();
  return isMovieTvItem(input) || !isStream(input) ? &input : nullptr;
}

void PictureBars::startCheck() {
  const auto* path = checkPath();
  if (!path) return unanswered();
  stage = Stage::Checking;
  check.start(*path, running.format, VideoCheck::Kind::Bars, player.backgroundBytes());
}

void PictureBars::answered(const BarsCheck& bars) { fromAnswer(bars); }

void PictureBars::unanswered() { stage = Stage::NoAnswer; }

void PictureBars::fromAnswer(const BarsCheck& bars) {
  active = bars;
  if (player.flatPreview() && bars.depths.any()) {
    // The preview has the same picture at another scale. Keep the stored
    // answer in its own pixels, and follow the bars at the playing size.
    const auto size = player.decodedSize();
    auto scale = [](int depth, int from, int to) {
      return depth && from > 0 ? static_cast<int>(int64_t(depth - 2) * to / from) + 2 : 0;
    };
    active.depths.rows = scale(bars.depths.rows, bars.height, size.height);
    active.depths.columns = scale(bars.depths.columns, bars.width, size.width);
    active.width = size.width;
    active.height = size.height;
  }
  stage = bars.depths.any() ? Stage::Hidden : Stage::NoBars;
  player.setNumberingFrames(following());  // for the probe's frame numbers
  if (stage == Stage::Hidden)
    std::printf("Bars: hidden, %d of %d rows, %d of %d columns at each end\n", bars.depths.rows,
                bars.height, bars.depths.columns, bars.width);
}

void PictureBars::collect() {
  VideoCheck::Result checked;
  if (!check.result(checked)) return;
  const auto* path = checkPath();
  const bool same = path && checked.path == *path;
  const bool current = stage == Stage::Checking && same;
  const auto* bars = std::get_if<BarsCheck>(&checked.answer);
  // A link no longer open may have been kept under a key or its content,
  // which its address no longer leads to: its answer goes, and the check
  // runs again when it next opens.
  if (bars && (same || !isLink(checked.path))) {
    VideoSettings result;
    result.barsCheck = *bars;
    library.setSettings(same ? running.currentFile : checked.path, result, VideoSettings::kBarsCheck);
    if (same) running.video.take(result, VideoSettings::kBarsCheck);
  }
  if (!current) return;
  if (bars) answered(*bars);
  else unanswered();
}

void PictureBars::showWhole(uint64_t frame, bool inTime, uint64_t late) {
  stage = Stage::Whole;
  ++counts.wholes;
  counts.shownCut += late;
  if (inTime)
    std::printf("Bars: whole (frame %llu, in time)\n", static_cast<unsigned long long>(frame));
  else
    std::printf("Bars: whole (frame %llu, %llu headset frames late)\n", static_cast<unsigned long long>(frame),
                static_cast<unsigned long long>(late));
}

void PictureBars::hideAgain(const char* why) {
  stage = Stage::Hidden;
  run = 0;
  barsSince.reset();
  ++counts.hiddenAgain;
  std::printf("Bars: hidden again (%s)\n", why);
}

void PictureBars::newGeneration() {
  ++generation;
  // Frames are looked at once a generation: the one held (paused, or not
  // replaced yet after a seek) is assessed again.
  lastLooked = lastAnswered = 0;
}

void PictureBars::unread(const char* why) {
  run = 0;
  barsSince.reset();
  if (stage != Stage::Hidden) return;
  stage = Stage::Whole;
  ++counts.wholes;
  std::printf("Bars: whole (%s)\n", why);
}

bool PictureBars::fits() const {
  const BarsCheck& bars = active;
  const VideoPlayer::DecodedSize d = player.decodedSize();
  return bars.width > 0 && bars.height > 0 && d.width == bars.width && d.height == bars.height &&
         d.rotate % 360 == 0;
}

void PictureBars::look() {
  if (!following() || !applies() || player.loading()) return;
  const uint64_t frame = player.newestFrame();
  if (frame == 0 || frame <= lastLooked) return;  // never one twice
  // A seek can ask us to recheck the previous frame after its target
  // was released. No picture yet is not a change of size or rotation.
  const auto size = player.decodedSize();
  if (size.width == 0 || size.height == 0) return;
  if (!fits()) {
    unread("the video frame is not the size checked, or is turned");
    ++counts.skipped;
    lastLooked = frame;
    return;
  }
  const BarsCheck& bars = active;
  BarsProbe::Look l;
  l.generation = generation;
  l.frame = frame;
  l.iteration = iteration;
  l.shown = player.shownFrame() >= frame;
  l.strips = barsStrips(bars.depths, bars.width, bars.height);
  const VideoPlayer::NewestPicture picture = player.newestPicture();
  if (!picture.direct && !picture.texture) {
    ++counts.skipped;
    lastLooked = frame;
    return;
  }
  if (!picture.direct) {
    // mpv's image: its greys as mpv adjusted them.
    const VideoPlayer::DrawnAdjust adjust = player.drawnAdjust();
    if (adjust.transfer == VideoPlayer::DrawnAdjust::Transfer::Other) {
      unread("not followed: mpv converts this video's transfer");
      ++counts.skipped;
      lastLooked = frame;
      return;
    }
    l.levels = drawnLevels({adjust.brightness, adjust.contrast,
                            adjust.transfer == VideoPlayer::DrawnAdjust::Transfer::TvGamma});
  }
  switch (probe.look(l, picture.direct, picture.texture)) {
    case BarsProbe::Looked::Submitted: ++counts.looked; break;
    case BarsProbe::Looked::NotYet: ++counts.notYet; return;  // the same frame next iteration
    case BarsProbe::Looked::NoSlot: ++counts.skipped; break;
    case BarsProbe::Looked::Failed:
      ++counts.skipped;
      unread("the probe can't read this frame");
      break;
  }
  lastLooked = frame;
}

void PictureBars::takeAnswers(double now) {
  for (BarsProbe::Answer a; probe.take(a);) {
    if (!following()) continue;  // the video's line is out already
    if (a.asked.generation != generation || a.asked.frame <= lastAnswered) {
      ++counts.dropped;
      continue;
    }
    if (a.failed) {
      ++counts.failed;
      newGeneration();  // those on their way may be as wrong
      unread("a failed readback");
      continue;
    }
    const bool follows = a.asked.frame == lastAnswered + 1;
    lastAnswered = a.asked.frame;
    // Taken before its frame was first shown; else the headset frames it was
    // shown: from the iteration it was rendered in, or the next (pipelined).
    const bool inTime = player.shownFrame() < a.asked.frame;
    const uint64_t shownFrom = a.asked.iteration + (a.asked.shown ? 0 : 1);
    const uint64_t late = inTime || iteration < shownFrom ? 0 : iteration - shownFrom;
    ++(inTime ? counts.inTime : counts.late);
    const BarsShown before = stage == Stage::Whole ? BarsShown::Whole : BarsShown::Hidden;
    const BarsShown after = nextShown(before, a.look, follows, run);
    if (after == BarsShown::Whole && run == 1) barsSince = now;  // a run of frames with bars begins
    if (before == BarsShown::Hidden && after == BarsShown::Whole) showWhole(a.asked.frame, inTime, late);
    if (before == BarsShown::Whole && after == BarsShown::Hidden) {
      char why[96];
      std::snprintf(why, sizeof(why), "%d frames with black bars, %.0f ms after the first", kBarsAgain,
                    barsSince ? (now - *barsSince) * 1000 : 0.0);
      hideAgain(why);
    }
  }
}

void PictureBars::report() {
  if (counts.looked == 0 && counts.skipped == 0) return;
  const auto n = [](uint64_t v) { return static_cast<unsigned long long>(v); };
  std::printf("Bars probe: %llu frames, %llu in time, %llu late, %llu dropped, %llu skipped, "
              "%llu failed, shown cut %llu headset frames, %llu whole, %llu hidden again, "
              "%llu conversions not done\n",
              n(counts.looked), n(counts.inTime), n(counts.late), n(counts.dropped), n(counts.skipped),
              n(counts.failed), n(counts.shownCut), n(counts.wholes), n(counts.hiddenAgain),
              n(counts.notYet));
  counts = Counts{};
}

ShownPart PictureBars::shown(float aspect) const {
  ShownPart part{aspect};
  if (stage != Stage::Hidden || !applies() || !fits()) return part;
  const BarsCheck& bars = active;
  part.hiddenX = std::clamp(float(bars.depths.columns) / bars.width, 0.0f, kMostHidden);
  part.hiddenY = std::clamp(float(bars.depths.rows) / bars.height, 0.0f, kMostHidden);
  return part;
}

bool PictureBars::handle(const MenuCommand& c) {
  switch (c.type) {
    case MenuCommand::ToggleHideBars:
      // Off: the whole video frame at once (update() forgets); on: the
      // stored answer, or the check if it is due.
      settings.hideBars = !settings.hideBars;
      saveSettings(settings);
      return true;
    default: return false;
  }
}

void PictureBars::fill(MenuView& view) const { view.hideBars = settings.hideBars; }
