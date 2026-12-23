// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "seek_preview.h"

#include "file_util.h"
#include "frame_grabber.h"
#include "keyframe_grabber.h"
#include "menu_command.h"
#include "menu_geometry.h"
#include "menu_style.h"
#include "server_preview.h"
#include "settings.h"
#include "strings.h"

#include <cairo.h>
#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <utility>

namespace {
// A 180° video's eye 640 pixels square: the preview shows its middle 101°.
constexpr int kFrameSize = 1280;
// The time is drawn anew for each change, on the thread that draws the
// headset's frames: while the pointer runs along the bar, at most this often.
constexpr std::chrono::milliseconds kTimeInterval{50};
constexpr int kTimeWidth = 512;  // room for the grabber's translated loading label
// The bar's dead zone (Menu::seekHover()), of the bar's width.
constexpr double kSteady = strip::kSeekSteady / (strip::kRight - strip::kLeft);

// The time can be over the film or a thumbnail, including its bright
// parts. Back just the label with the strip's opaque panel colour.
void drawTime(CairoCanvas& canvas, const std::string& label) {
  canvas.clear();
  auto* cr = canvas.cr();
  auto* layout = pango_cairo_create_layout(cr);
  auto* font = pango_font_description_from_string(kFontBold);
  pango_font_description_set_absolute_size(font, strip::kBandSize * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  pango_layout_set_text(layout, label.c_str(), -1);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  const double x = (canvas.width() - w) / 2.0;
  const auto colours = paletteFor({});
  roundedRect(cr, x - strip::kChipPad, 0, w + 2 * strip::kChipPad, canvas.height(), strip::kChipCorner);
  setColor(cr, colours.panel);
  cairo_fill(cr);
  setColor(cr, colours.text);
  cairo_move_to(cr, x, (canvas.height() - h) / 2.0);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  canvas.upload();
}
}  // namespace

SeekPreview::SeekPreview() = default;
SeekPreview::~SeekPreview() = default;

bool SeekPreview::init(GlInterop& interop, const std::string& hwdec, Uploader& uploader,
                       const MpvGlContext& glContext) {
  server_ = std::make_unique<ServerPreview>(uploader, kSteady);
  http_ = std::make_unique<KeyframeGrabber>(uploader, kFrameSize, kFrameSize, kSteady);
  if (hwdec == "no") {
    grabber_ = std::make_unique<KeyframeGrabber>(uploader, kFrameSize, kFrameSize, kSteady);
  } else {
    auto grabber = std::make_unique<FrameGrabber>();
    if (grabber->init(interop, hwdec, kFrameSize, kFrameSize, glContext))
      grabber_ = std::move(grabber);
  }
  if (!time_.init(uploader, kTimeWidth, strip::kChipH, 3) || !placeholder_.init(uploader, 320, 180))
    return false;
  cairo_set_source_rgba(placeholder_.cr(), 0.12, 0.12, 0.15, 1.0);
  cairo_paint(placeholder_.cr());
  placeholder_.upload();
  return true;
}

void SeekPreview::setEnabled(bool enabled) {
  if (enabled == enabled_) return;
  enabled_ = enabled;
  if (!enabled_) hide();
  selectSource();
}

bool SeekPreview::handle(const MenuCommand& c, Settings& settings) {
  if (c.type != MenuCommand::ToggleSeekPreview) return false;
  settings.seekPreview = !settings.seekPreview;
  saveSettings(settings);
  setEnabled(settings.seekPreview);
  return true;
}

void SeekPreview::videoChanged(const std::string& location, bool stream,
                               std::optional<PlayerLoad::Part> part, bool noGrabber,
                               std::shared_ptr<const MovieTvPreview> preview, int requestBytes) {
  requestBytes_ = requestBytes;
  const bool previewed = noGrabber || (!isPhotoFile(location) && !isPartialDownload(location));
  shown_ = false;
  timeSetAt_ = {};
  video_ = previewed ? location : std::string();
  stream_ = stream;
  part_ = part;
  noGrabber_ = noGrabber;
  server_->bind(video_.empty() ? nullptr : std::move(preview), part);
  selectSource();
}

void SeekPreview::selectSource() {
  if (source_ == http_.get() && !requestBytes_) http_->setVideo({}, false);
  // A joined playlist can enter an indexed part without another videoChanged.
  if (noGrabber_ || server_->indexed()) source_ = server_.get();
  else source_ = requestBytes_ ? http_.get() : grabber_.get();
  if (source_ == http_.get()) http_->setHttpVideo(enabled_ ? video_ : std::string(), requestBytes_);
  if (grabber_)
    grabber_->setVideo(enabled_ && source_ == grabber_.get() ? video_ : std::string(), stream_);
}

void SeekPreview::poll(const PlaybackState& playback) {
  if (source_ == http_.get()) http_->update(playback);
  if (grabber_) grabber_->update(playback);  // also drain a closed reader
  if (source_ != server_.get() || !enabled_) return;
  server_->update(playback);
  if (!noGrabber_ && !server_->indexed()) selectSource();
}

void SeekPreview::hide(bool fading) {
  // Other previews fade with the strip. Server demand ends at once.
  if (source_ == server_.get()) server_->hide();
  else if (fading) return;
  shown_ = false;
}

void SeekPreview::show(double fraction, const Playing& playing, const CurvedPanel& strip) {
  if (!source_ || !enabled_ || video_.empty() || playing.location != video_) {
    hide();
    return;
  }
  shown_ = true;
  const double target = fraction * playing.duration;
  auto state = PreviewSource::State::Unavailable;
  if (source_ == server_.get()) {
    if (playing.settled) server_->point(target, fraction);
    else server_->hide();
    state = server_->state();
  } else if (!playing.timeOnly && (!part_ || part_->contains(target, playing.duration))) {
    source_->point(part_ ? target - part_->begin : target, fraction);
    state = source_->state();
  }
  // Server pictures may only cover a brief interval during a sweep.
  // Keep the clock steady instead of flashing a loading panel between them.
  timeOnly_ = state == PreviewSource::State::Unavailable ||
              (source_ == server_.get() && state != PreviewSource::State::Ready);
  format_ = playing.format;
  // One picture, where playback shows both views side by side.
  if (!timeOnly_ && playing.views == TwoViews::Both && source_->baseViewOnly()) {
    format_.stereo = StereoLayout::Mono;
    format_.packing = Packing::Auto;
  }
  flip_ = playing.flip;
  stereo_ = playing.stereo;
  const auto now = std::chrono::steady_clock::now();
  if (now - timeSetAt_ >= kTimeInterval) {
    std::string label = clockTime(target);
    if (!timeOnly_ && state == PreviewSource::State::Loading)
      label.append("  ·  ").append(strings().loading);
    if (label_ != label || time_.takeLost()) {
      label_ = std::move(label);
      drawTime(time_, label_);
    }
    timeSetAt_ = now;
  }

  float aspect = 16.0f / 9.0f;
  if (state == PreviewSource::State::Ready && format_.projection == Projection::Flat) {
    // A separate reader can interpret the stereo display size differently.
    const bool packed = format_.stereo != StereoLayout::Mono && playing.views == TwoViews::No;
    aspect = eyeDisplayAspect(format_, packed ? playing.frameAspect
                                              : static_cast<float>(source_->width()) / source_->height());
  }
  place(fraction, aspect, strip);
}

// Just above the strip, over the seek bar where the pointer is (it runs 40
// pixels in from the strip's ends), bent like the strip.
void SeekPreview::place(double fraction, float aspect, const CurvedPanel& strip) {
  constexpr float maxWidth = 0.58f;
  float h = 0.26f, w = h * aspect;
  if (w > maxWidth) {
    w = maxWidth;
    h = w / aspect;
  }
  const float stripW = strip.right - strip.left;
  // Reserve the same space at the ends while a server picture comes and goes.
  const float margin = (source_ == server_.get() ? maxWidth : w) / 2 / stripW;
  const float u = std::clamp(
      (40.0f + static_cast<float>(fraction) * (kMainWidth - 80.0f)) / kMainWidth,
      margin, 1 - margin);
  const float angle = (strip.left + u * stripW) / strip.radius;
  const float y = strip.top - static_cast<float>(kStripBodyY) / kMainHeight *
                                  (strip.top - strip.bottom) + 0.02f + h / 2;
  const float r = strip.radius - 0.03f;
  const Mat4 base = strip.model() * rotationY(-angle);
  model_ = base * translation({0.0f, y, 0.0f}) * scaling(1, h, 1);
  radius_ = r;
  halfAngle_ = w / 2 / r;
  const float lw = kTimeWidth / menu_geometry::kPixelsPerMeter;
  const float lh = strip::kChipH / menu_geometry::kPixelsPerMeter;
  timeModel_ = base * translation({0.0f, y - h / 2 + lh / 2, -r + 0.002f}) * scaling(lw, lh, 1);
}

void SeekPreview::addTo(std::vector<OverlayDraw>& overlays, float opacity) {
  if (!shown_) return;
  if (!timeOnly_) {
    PreviewItem frame;
    frame.model = model_;
    frame.radius = radius_;
    frame.halfAngle = halfAngle_;
    frame.stereo = stereo_;
    frame.opacity = opacity;
    if (const Texture* image = source_->image()) {
      frame.texture = image;
      frame.format = format_;
      frame.flip = flip_;
    } else {
      frame.texture = placeholder_.texture();
    }
    overlays.push_back(frame);
  }
  PanelItem time;
  time.texture = time_.texture();
  time.model = timeModel_;
  time.opacity = opacity;
  overlays.push_back(time);
}
