// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "skip_prompt.h"

#include "flat_screen.h"
#include "menu_style.h"

#include <pango/pangocairo.h>

#include <algorithm>

namespace {

constexpr int kWidth = 480;  // capacity for translated labels; show only the measured width
constexpr int kHeight = kit::kStripRowH;
constexpr double kShow = 8.0, kFade = 0.35;

// The strip's accent chip on its own opaque backing.
int drawChip(CairoCanvas& canvas, const char* label, const Accent& accent) {
  canvas.clear();
  cairo_t* cr = canvas.cr();
  PangoLayout* layout = pango_cairo_create_layout(cr);
  PangoFontDescription* font = pango_font_description_from_string(kFont);
  pango_font_description_set_absolute_size(font, kit::kRowSize * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  pango_layout_set_text(layout, label, -1);
  pango_layout_set_width(layout, (kWidth - 2 * kit::kTextInset) * PANGO_SCALE);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  int w, h;
  pango_layout_get_pixel_size(layout, &w, &h);
  const int width = w + 2 * kit::kTextInset;
  const Palette pal = paletteFor(accentColours(accent));
  roundedRect(cr, 0, 0, width, kHeight, kit::kCorner);
  setColor(cr, pal.panel);
  cairo_fill_preserve(cr);
  setColor(cr, pal.accentSoft);
  cairo_fill(cr);
  setColor(cr, pal.textAccent);
  cairo_move_to(cr, kit::kTextInset, (kHeight - h) / 2.0);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  canvas.upload();
  return width;
}

// Use the view when the prompt appeared so it stays put as the viewer
// looks around. Limit the corner to about 30° right and 18° down.
Mat4 promptPlace(const VideoDraw& video, Vec3 head, const Mat4& view, int width) {
  using namespace menu_geometry;
  constexpr Vec3 corner{0.58f, -0.33f, -1.0f};
  if (video.format.projection == Projection::Flat) {
    const ScreenSurface screen = shownSurface(video.screen, video.shown);
    float x, y;
    if (screen.hit(head, transformDir(view, corner), x, y)) {
      // Work in metres on the visible picture, including a cinema's
      // screen mount and the current seat. Leave one label height clear.
      const float w = screen.width(), h = screen.height();
      x = std::clamp(x, -w / 2, w / 2);
      y = std::clamp(y, -h / 2, h / 2);
      const float distance = length(screen.point(x, y) - head);
      const float pixel = std::min({distance / (kDistance * kPixelsPerMeter),
                                    w / (width + 2 * kHeight), h / (3 * kHeight)});
      const float right = std::max(0.0f, w / 2 - (width * 0.5f + kHeight) * pixel);
      const float top = std::max(0.0f, h / 2 - 1.5f * kHeight * pixel);
      x = std::clamp(x, -right, right);
      y = std::clamp(y, -top, top);
      const float bend = screen.radius() > 0 ? x / screen.radius() : 0;
      return translation(screen.point(x, y)) * video.screen.rotation() * rotationY(-bend) *
             scaling(width * pixel, kHeight * pixel, 1);
    }
  }
  // Surround video has no screen edge.
  return translation(head + transformDir(view, corner * kDistance)) * view *
         scaling(width / kPixelsPerMeter, kHeight / kPixelsPerMeter, 1);
}

}  // namespace

const char* skipLabel(SkipOffer offer, const Strings& text) {
  switch (offer.kind) {
    case TitleSegment::Kind::Intro: return text.skipIntro;
    case TitleSegment::Kind::Credits: return text.skipCredits;
    case TitleSegment::Kind::Muted: return text.skipMuted;
    case TitleSegment::Kind::SponsorBlock: {
      const auto& t = text.sponsorBlock;
      switch (offer.category) {
        case SponsorCategory::Sponsor: return t.skipSponsor;
        case SponsorCategory::SelfPromo: return t.skipSelfPromo;
        case SponsorCategory::Interaction: return t.skipInteraction;
        case SponsorCategory::Highlight: return t.jumpToHighlight;
        case SponsorCategory::Intro: return text.skipIntro;
        case SponsorCategory::Outro: return text.skipCredits;
        case SponsorCategory::Preview: return t.skipPreview;
        case SponsorCategory::Hook: return t.skipHook;
        case SponsorCategory::Filler: return t.skipFiller;
        case SponsorCategory::MusicOfftopic: return t.skipNonMusic;
        case SponsorCategory::ExclusiveAccess:
        case SponsorCategory::Count: return "";
      }
    }
  }
  return "";
}

MenuCommand skipCommand(SkipOffer offer) {
  MenuCommand command{MenuCommand::SkipSegment};
  command.skipGeneration = offer.generation;
  return command;
}

bool SkipPrompt::init(Uploader& uploader) {
  return canvas_.init(uploader, kWidth, kHeight, menu_geometry::kRasterScale);
}

void SkipPrompt::addTo(std::vector<OverlayDraw>& overlays, const Frame& frame, double now, bool menuOpen) {
  // Buffering can temporarily withdraw the offer. Only another generation
  // starts a new timer. SponsorBlock prompts stay alongside the strip;
  // SegmentSkip times the highlight in seconds played, so pauses don't count.
  const auto& offer = frame.offer;
  const bool sponsor = offer && offer->kind == TitleSegment::Kind::SponsorBlock;
  const bool highlight = sponsor && offer->category == SponsorCategory::Highlight;
  if (offer && (!window_ || window_->generation != offer->generation))
    window_ = Window{offer->generation, now + kShow + kFade, {}};
  if (menuOpen && window_ && !sponsor) window_->until = std::min(window_->until, now);
  if (!offer || !offer->floating || !frame.video || (!highlight && now >= window_->until)) return;

  auto& placed = window_->placement;
  if (canvas_.takeLost() || !placed)
    placed = Placement{frame.head, frame.view, drawChip(canvas_, skipLabel(*offer, strings()), frame.accent)};
  if (!canvas_.texture()) return;
  PanelItem item;
  item.texture = canvas_.texture();
  item.uv[1] = static_cast<float>(placed->width) / kWidth;
  item.model = promptPlace(*frame.video, placed->head, placed->view, placed->width);
  item.opacity = highlight ? 1.0f : static_cast<float>(std::min(1.0, (window_->until - now) / kFade));
  overlays.push_back(item);
}
