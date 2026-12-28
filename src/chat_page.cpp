// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_page.h"

#include "accent.h"
#include "menu_style.h"
#include "thread_priority.h"

#include <pango/pangocairo.h>

#include <functional>
#include <iterator>
#include <utility>

namespace {

constexpr float kScale = 1.75f;  // texture pixels in a layout pixel
constexpr int kTextSize = 26;
constexpr double kPad = kit::kPanelInset + kit::kSpace;
constexpr double kTop = kPad, kBottom = ChatPage::kHeight - kPad;
constexpr double kMessageGap = 8;
constexpr int kMessageLines = 8;  // of one message, so none fills the page

const Palette& colours() {
  static const Palette palette = paletteFor(accentColours(Accent{}));
  return palette;
}

// The site's colour, mixed with white until it reads on the page; without
// one, always the same for a name.
Rgba nameColour(const ChatMessage& m) {
  constexpr uint32_t kOwn[] = {0xff7f7f, 0x8ab4ff, 0x6fdc8c, 0xffb86b, 0xc792ff, 0x5fd7d7, 0xff8fd0, 0xe6d46a};
  constexpr double kLight = 0.55;
  Rgba c = hexColour(m.colour ? *m.colour : kOwn[std::hash<std::string>()(m.name) % std::size(kOwn)]);
  const double light = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
  const double mix = light < kLight ? (kLight - light) / (1 - light) : 0;
  for (double* part : {&c.r, &c.g, &c.b}) *part += (1 - *part) * mix;
  return c;
}

PangoLayout* makeLayout(cairo_t* cr, const std::string& text, int size) {
  PangoLayout* layout = pango_cairo_create_layout(cr);
  PangoFontDescription* font = pango_font_description_from_string(kFont);
  pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  pango_layout_set_width(layout, static_cast<int>((ChatPage::kWidth - 2 * kPad) * PANGO_SCALE));
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_height(layout, -kMessageLines);
  pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
  return layout;
}

// Draws it with its bottom there, if it fits whole, and frees it; its top.
double show(cairo_t* cr, PangoLayout* layout, const Rgba& colour, double bottom) {
  int height = 0;
  pango_layout_get_pixel_size(layout, nullptr, &height);
  const double top = bottom - height;
  if (top >= kTop) {
    setColor(cr, colour);
    cairo_move_to(cr, kPad, top);
    pango_cairo_show_layout(cr, layout);
  }
  g_object_unref(layout);
  return top;
}

}  // namespace

ChatPage::ChatPage(Uploader& uploader) {
  if (canvas_.init(uploader, kWidth, kHeight, kScale)) thread_ = std::thread([this] { run(); });
}

ChatPage::~ChatPage() {
  if (!thread_.joinable()) return;
  {
    std::lock_guard lock(mutex_);
    step_ = Step::Quit;
  }
  asked_.notify_one();
  thread_.join();
}

bool ChatPage::ready() {
  if (!thread_.joinable()) return false;
  {
    std::lock_guard lock(mutex_);
    if (step_ != Step::Drawn) return step_ == Step::Idle;
    step_ = Step::Idle;
  }
  canvas_.upload(0, -1, 0, -1, CairoCanvas::Show::WithNextFrame);
  return true;
}

void ChatPage::draw(std::vector<ChatMessage> messages, std::string sentence) {
  messages_ = std::move(messages);
  sentence_ = std::move(sentence);
  {
    std::lock_guard lock(mutex_);
    step_ = Step::Asked;
  }
  asked_.notify_one();
}

void ChatPage::run() {
  runInBackground(Background::Cpu);
  std::unique_lock lock(mutex_);
  for (;;) {
    asked_.wait(lock, [this] { return step_ == Step::Asked || step_ == Step::Quit; });
    if (step_ == Step::Quit) return;
    lock.unlock();
    drawPage();
    lock.lock();
    if (step_ == Step::Asked) step_ = Step::Drawn;
  }
}

void ChatPage::drawPage() {
  cairo_t* cr = canvas_.cr();
  canvas_.clear();
  roundedRect(cr, kit::kPanelInset, kit::kPanelInset, kWidth - 2 * kit::kPanelInset,
              kHeight - 2 * kit::kPanelInset, kit::kPanelCorner);
  setColor(cr, colours().panel);
  cairo_fill(cr);
  double bottom = kBottom;
  if (!sentence_.empty())
    bottom = show(cr, makeLayout(cr, sentence_, kit::kGroupTitleSize), colours().textDim, bottom) - kMessageGap;
  for (auto m = messages_.rbegin(); m != messages_.rend() && bottom > kTop; ++m)
    bottom = drawMessage(*m, bottom) - kMessageGap;
}

double ChatPage::drawMessage(const ChatMessage& m, double bottom) {
  const std::string name = m.name + ": ";
  PangoLayout* layout = makeLayout(canvas_.cr(), name + m.text, kTextSize);
  const Rgba colour = nameColour(m);
  const auto part = [](double value) { return static_cast<guint16>(value * 65535); };
  PangoAttribute* const named[] = {pango_attr_foreground_new(part(colour.r), part(colour.g), part(colour.b)),
                                   pango_attr_weight_new(PANGO_WEIGHT_BOLD)};
  PangoAttrList* attributes = pango_attr_list_new();
  for (PangoAttribute* attribute : named) {
    attribute->end_index = static_cast<guint>(name.size());
    pango_attr_list_insert(attributes, attribute);
  }
  pango_attr_list_insert(attributes, pango_attr_insert_hyphens_new(FALSE));  // none in a broken link
  if (m.removed) pango_attr_list_insert(attributes, pango_attr_strikethrough_new(TRUE));
  pango_layout_set_attributes(layout, attributes);
  pango_attr_list_unref(attributes);
  return show(canvas_.cr(), layout, m.removed ? colours().textDim : colours().text, bottom);
}
