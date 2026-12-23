#include "skip_prompt.h"

#include "haptics.h"
#include "menu_style.h"
#include "vr_input.h"
#include "vr_space.h"

#include <pango/pangocairo.h>

namespace {

constexpr int kWidth = 384;  // capacity; show only the measured button
constexpr int kHeight = kit::kStripRowH;
constexpr float kCorner = kit::kCorner;

// The strip's accent chip on its own opaque backing, one transport
// button high so there's room for the ray to move during the pull.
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
  roundedRect(cr, 0, 0, width, kHeight, kCorner);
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

}  // namespace

const char* skipLabel(SkipOffer offer, const Strings& text) {
  return offer.kind == MovieTvSegment::Kind::Intro ? text.skipIntro : text.skipCredits;
}

MenuCommand skipCommand(SkipOffer offer) {
  MenuCommand command{MenuCommand::SkipSegment};
  command.skipGeneration = offer.generation;
  return command;
}

bool SkipPrompt::init(Uploader& uploader) {
  return canvas_.init(uploader, kWidth, kHeight, menu_geometry::kRasterScale);
}

void SkipPrompt::hide() {
  stage_ = Stage::Hidden;
  pointer_.reset();
}

void SkipPrompt::place(const Frame& frame, MenuPanels menu) {
  using namespace menu_geometry;
  offer_ = *frame.offer;
  const int width = drawChip(canvas_, skipLabel(offer_, strings()), frame.accent);
  // Place once, not head-locked. Keep the left edge outside the central
  // subtitle area and the bottom above the normal caption line.
  menu.placeInFrontOf(frame.head, frame.menuAt);
  panel_.axis = menu.anchor;
  panel_.orientation = menu.orientation;
  panel_.scale = menu.scale;
  panel_.radius = kRadius - kLayerStep;
  panel_.pixelScale = kRasterScale;
  panel_.left = (kPageWidth / 2 - width) / kPixelsPerMeter;
  panel_.right = panel_.left + kWidth / kPixelsPerMeter;
  panel_.u1 = static_cast<float>(width) / kWidth;
  panel_.bottom = kStripBottom + (kStripBodyHeight + kit::kRowStep) / kPixelsPerMeter;
  panel_.top = panel_.bottom + kHeight / kPixelsPerMeter;
  stage_ = Stage::Placed;
}

bool SkipPrompt::hit(Vec3 from, Vec3 dir, Vec3& dot) const {
  float u, v, distance;
  if (!panel_.hit(from, dir, u, v, distance)) return false;
  // Ignore the transparent corners.
  const float dx = std::max(0.0f, kCorner - kWidth * std::min(u, panel_.u1 - u));
  const float dy = std::max(0.0f, kCorner - kHeight * std::min(v, 1 - v));
  if (dx * dx + dy * dy > kCorner * kCorner) return false;
  dot = from + dir * distance;
  return true;
}

unsigned SkipPrompt::update(const Frame& frame, const ControllerState& input, const MenuPanels& menu,
                            Haptics& haptics) {
  // A continuing Choose already belongs to something else (e.g. a
  // surround drag). A new one may be any single button mapped to Choose.
  bool tracked = false;
  for (int i = 0; i < 2; ++i) {
    const HandState& h = input.hands[i];
    tracked |= h.poseValid && !(frame.lost & (1u << i));
    if (h.grip || (h.select && !h.selectPressed) ||
        (h.controls && (!h.selectPressed || (h.controls & (h.controls - 1)))) ||
        std::max(std::abs(h.stickX), std::abs(h.stickY)) >= HeldSeek::kPress) {
      hide();
      return 0;
    }
  }
  if (!frame.offer || !input.focused || !tracked || menu.open) {
    hide();
    return 0;
  }
  if (stage_ == Stage::Hidden || !(offer_ == *frame.offer) || canvas_.takeLost()) {
    hide();
    place(frame, menu);
  }
  if (stage_ != Stage::Visible) return 0;

  unsigned presses = 0;
  std::optional<Pointer> pointer;
  for (int i : {frame.activeHand, 1 - frame.activeHand}) {
    const HandState& h = input.hands[i];
    Vec3 dot;
    if (!h.poseValid || (frame.lost & (1u << i)) || !hit(h.aimPosition, h.pointDir, dot)) continue;
    if (!pointer) pointer = Pointer{i, h.aimPosition, dot};
    if (h.selectPressed) {
      presses |= 1u << i;
      haptics.pulse(i, 0.2f, 0, 20);
    }
  }
  if (pointer && (!pointer_ || pointer_->hand != pointer->hand))
    haptics.feel(Feel::Enter, pointer->hand);
  pointer_ = pointer;
  if (presses) hide();
  return presses;
}

std::optional<SkipPrompt::Pointer> SkipPrompt::addTo(std::vector<OverlayDraw>& overlays) {
  if (stage_ == Stage::Hidden || !canvas_.texture()) return {};
  PanelItem item;
  item.texture = canvas_.texture();
  item.curved = panel_;
  if (pointer_) {
    // Light the rim without washing out the label over a bright scene.
    PanelHover& hover = item.hover.emplace();
    hover.radius = kCorner;
    hover.rect[2] = kWidth * panel_.u1;
    hover.rect[3] = kHeight;
    hover.ring = true;
    hover.fill[0] = hover.fill[1] = hover.fill[2] = 255;
    hover.fill[3] = 196;
  }
  overlays.push_back(item);
  stage_ = Stage::Visible;
  return pointer_;
}
