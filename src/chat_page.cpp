// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_page.h"

#include "accent.h"
#include "menu_style.h"
#include "thread_priority.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <utility>

namespace {

constexpr float kScale = 1.75f;  // texture pixels in a layout pixel
constexpr int kTextSize = 26;
constexpr int kEmoteGap = 4;       // between lines with emotes
constexpr int kWordSize = 16;      // an emote's, until its picture is there
constexpr double kRemoved = 0.35;  // how much shows of a removed message's emotes
constexpr double kPad = kit::kPanelInset + kit::kSpace;
// The oldest message runs on past the top and fades out between these.
constexpr double kFadedOut = kPad - 4, kClear = kPad + 14;
constexpr double kMessageGap = 8;
constexpr int kBeside = 8;  // kept empty round a page smaller than its texture
constexpr int kMessageLines = 8;  // of one message, at most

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

// Where emotes stand in a line, in place of a kObject in the text.
struct Room {
  size_t at;     // in the text, bytes
  int width;     // the widest one's, texture pixels
  bool removed;  // with its message
  const std::string* word;
  struct Layer {
    cairo_surface_t* picture;
    std::shared_ptr<const ChatStrip> strip;  // null: it has none
  };
  std::vector<Layer> layers;  // over each other; none: the word, until they come
};
constexpr char kObject[] = "\ufffc";

// Adds the message to the text, its emotes as rooms. One that can't be had is
// text, and if it isn't over another, so are those over it.
std::vector<Room> makeRooms(const ChatMessage& m, const ChatPictures::Used& pictures,
                            const ChatMotion::Used& strips, std::string& text) {
  std::vector<Room> rooms;
  bool inRoom = false;  // the emote before
  for (const ChatMessage::Part& part : m.parts) {
    const auto found = pictures.find(part.picture);
    cairo_surface_t* const picture = found == pictures.end() ? nullptr : found->second.get();
    const int width = std::clamp(static_cast<int>(std::lround(ChatPictures::kHeight * part.shape)),
                                 ChatPictures::kHeight / 4, ChatPictures::kMostWidth);
    const auto strip = strips.find(part.picture);
    const Room::Layer layer{picture, strip == strips.end() ? nullptr : strip->second};
    if (part.over && inRoom) {
      if (!picture && found != pictures.end()) {
        text += part.text;
        continue;
      }
      Room& room = rooms.back();
      room.width = std::max(room.width, width);
      if (picture && !room.layers.empty()) room.layers.push_back(layer);
      continue;
    }
    inRoom = !part.over && !part.picture.empty() && (picture || found == pictures.end());
    if (inRoom) {
      Room& room = rooms.emplace_back(Room{text.size(), width, m.removed, &part.text, {}});
      if (picture) room.layers.push_back(layer);
    }
    text += inRoom ? kObject : part.text;
  }
  return rooms;
}

PangoLayout* makeLayout(cairo_t* cr, const std::string& text, int size, double width) {
  PangoLayout* layout = pango_cairo_create_layout(cr);
  PangoFontDescription* font = pango_font_description_from_string(kFont);
  pango_font_description_set_absolute_size(font, size * PANGO_SCALE);
  pango_layout_set_font_description(layout, font);
  pango_font_description_free(font);
  pango_layout_set_width(layout, static_cast<int>(width * PANGO_SCALE));
  pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
  pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
  pango_layout_set_height(layout, -kMessageLines);
  pango_layout_set_text(layout, text.data(), static_cast<int>(text.size()));
  return layout;
}

// An emote's place in its room, texture pixels: in the middle, and smaller if
// it is wider, because the message can be wrong.
struct Place {
  double x, y, scale;
};
Place placeIn(const Room& room, double width, double height) {
  const double scale = std::min(ChatPictures::kHeight / height, room.width / width);
  return {std::floor((room.width - width * scale) / 2), (ChatPictures::kHeight - height * scale) / 2, scale};
}

// What drawRoom() is told.
struct Drawing {
  std::vector<ChatPage::Panel>& panels;  // it adds to them
  double textSize;
  ChatPage::Size page;
};

// Draws a room at the current point, the line's baseline, up to the first
// emote that moves. That one and those over it become panels.
void drawRoom(cairo_t* cr, PangoAttrShape* shape, gboolean, gpointer data) {
  const Room& room = *static_cast<const Room*>(shape->data);
  const auto& [panels, textSize, page] = *static_cast<const Drawing*>(data);
  double x, y;
  cairo_get_current_point(cr, &x, &y);
  cairo_save(cr);
  // From here in texture pixels, on whole ones: the room, a picture high and
  // in the middle of the line.
  cairo_scale(cr, 1 / kScale, 1 / kScale);
  const double middle = y + (shape->logical_rect.y + shape->logical_rect.height / 2.0) / PANGO_SCALE;
  const double left = std::round(x * kScale), top = std::round(middle * kScale - ChatPictures::kHeight / 2.0);
  cairo_translate(cr, left, top);
  if (room.layers.empty()) {
    PangoLayout* word = makeLayout(cr, *room.word, kWordSize * kScale, room.width);
    pango_layout_set_height(word, -1);
    pango_layout_set_alignment(word, PANGO_ALIGN_CENTER);
    int height = 0;
    pango_layout_get_pixel_size(word, nullptr, &height);
    cairo_move_to(cr, 0, (ChatPictures::kHeight - height) / 2);
    setColor(cr, colours().textDim);
    pango_cairo_show_layout(cr, word);
    g_object_unref(word);
  }
  using Layer = Room::Layer;
  auto moving = std::find_if(room.layers.begin(), room.layers.end(),
                             [](const Layer& l) { return l.strip && l.strip->moves(); });
  // Where the page fades they stand still, to fade with it.
  if (room.removed || top * textSize < kClear * kScale ||
      panels.size() + (room.layers.end() - moving) > ChatPage::kPanels ||
      !std::all_of(moving, room.layers.end(), [](const Layer& l) { return l.strip; }))
    moving = room.layers.end();
  for (auto layer = room.layers.begin(); layer != moving; ++layer) {
    const Place place = placeIn(room, cairo_image_surface_get_width(layer->picture), ChatPictures::kHeight);
    cairo_save(cr);
    cairo_translate(cr, place.x, place.y);
    cairo_scale(cr, place.scale, place.scale);
    cairo_set_source_surface(cr, layer->picture, 0, 0);
    if (place.scale == 1 && textSize == 1) cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint_with_alpha(cr, room.removed ? kRemoved : 1);
    cairo_restore(cr);
  }
  for (auto layer = moving; layer != room.layers.end(); ++layer) {
    const ChatStrip& strip = *layer->strip;
    const Place place = placeIn(room, strip.width, strip.height);
    const double margin = ChatStrip::kMargin * place.scale;
    const double pageWidth = page.width * kScale / textSize, pageHeight = page.height * kScale / textSize;
    panels.push_back({layer->strip, static_cast<float>((left + place.x - margin) / pageWidth),
                      static_cast<float>((top + place.y - margin) / pageHeight),
                      static_cast<float>((strip.width * place.scale + 2 * margin) / pageWidth),
                      static_cast<float>((strip.height * place.scale + 2 * margin) / pageHeight)});
  }
  cairo_restore(cr);
}

// Makes the text's rooms as high as its lines, a little apart from each other.
void keepRooms(PangoLayout* layout, PangoAttrList* attributes, std::vector<Room>& rooms, Drawing& drawing) {
  if (rooms.empty()) return;
  PangoContext* context = pango_layout_get_context(layout);
  PangoFontMetrics* font = pango_context_get_metrics(context, pango_layout_get_font_description(layout), nullptr);
  const int ascent = pango_font_metrics_get_ascent(font), descent = pango_font_metrics_get_descent(font);
  pango_font_metrics_unref(font);
  for (Room& room : rooms) {
    const PangoRectangle box{0, -ascent, static_cast<int>(room.width / kScale * PANGO_SCALE), ascent + descent};
    PangoAttribute* shape = pango_attr_shape_new_with_data(&box, &box, &room, nullptr, nullptr);
    shape->start_index = static_cast<guint>(room.at);
    shape->end_index = static_cast<guint>(room.at + std::strlen(kObject));
    pango_attr_list_insert(attributes, shape);
  }
  pango_layout_set_spacing(layout, kEmoteGap * PANGO_SCALE);
  pango_cairo_context_set_shape_renderer(context, drawRoom, &drawing, nullptr);
}

// Draws it with its bottom there and frees it; its top.
double show(cairo_t* cr, PangoLayout* layout, const Rgba& colour, double bottom, double textSize) {
  int height = 0;
  pango_layout_get_pixel_size(layout, nullptr, &height);
  const double top = bottom - height;
  setColor(cr, colour);
  cairo_move_to(cr, kPad / textSize, top);
  pango_cairo_show_layout(cr, layout);
  g_object_unref(layout);
  return top;
}

// The tablet's shape, this much smaller all round.
void fillTablet(cairo_t* cr, ChatPage::Size size, const Rgba& colour, double inset = 0) {
  const double edge = kit::kPanelInset + inset;
  roundedRect(cr, edge, edge, size.width - 2 * edge, size.height - 2 * edge, kit::kPanelCorner - inset);
  setColor(cr, colour);
  cairo_fill(cr);
}

}  // namespace

ChatPage::ChatPage(Uploader& uploader) {
  if (back_.init(uploader, kMost.width, kMost.height) &&
      canvas_.init(uploader, kMost.width, kMost.height, kScale))
    thread_ = std::thread([this] { run(); });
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

bool ChatPage::finish() {
  {
    std::lock_guard lock(mutex_);
    if (step_ != Step::Drawn) return false;
    step_ = Step::Idle;
  }
  const auto upload = [this](CairoCanvas& canvas) {
    canvas.upload(0, size_.height + kBeside, 0, size_.width + kBeside, CairoCanvas::Show::WithNextFrame);
  };
  upload(canvas_);
  if (!(shownSize_ == size_)) {
    shownSize_ = size_;
    back_.clear();
    fillTablet(back_.cr(), size_, colours().panel);
    fillTablet(back_.cr(), size_, colours().button, kit::kSpaceTight);
    upload(back_);
  }
  panels_ = std::move(drawnPanels_);
  shown_ = drawnMessages_;
  return true;
}

bool ChatPage::ready() {
  std::lock_guard lock(mutex_);
  return thread_.joinable() && step_ == Step::Idle && !canvas_.uploading();
}

void ChatPage::draw(std::vector<ChatMessage> messages, ChatPictures::Used pictures, ChatMotion::Used strips,
                    std::string sentence, float textSize, Size size) {
  messages_ = std::move(messages);
  pictures_ = std::move(pictures);
  strips_ = std::move(strips);
  sentence_ = std::move(sentence);
  textSize_ = textSize;
  size_ = size;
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
  canvas_.clear(0, size_.height + kBeside);
  fillTablet(cr, size_, colours().panel);
  drawnPanels_.clear();
  drawnMessages_ = 0;
  cairo_save(cr);
  cairo_rectangle(cr, kPad, kFadedOut, size_.width - 2 * kPad, size_.height);
  cairo_clip(cr);
  cairo_save(cr);
  // Larger text is the same text on a page that much smaller.
  cairo_scale(cr, textSize_, textSize_);
  double bottom = (size_.height - kPad) / textSize_;
  if (!sentence_.empty())
    bottom = show(cr, makeLayout(cr, sentence_, kit::kGroupTitleSize, textWidth()),
                  colours().textDim, bottom, textSize_) - kMessageGap;
  for (auto m = messages_.rbegin(); m != messages_.rend() && bottom > kFadedOut / textSize_; ++m) {
    bottom = drawMessage(*m, bottom) - kMessageGap;
    ++drawnMessages_;
  }
  cairo_restore(cr);
  const Rgba& panel = colours().panel;
  cairo_pattern_t* fade = cairo_pattern_create_linear(0, kFadedOut, 0, kClear);
  cairo_pattern_add_color_stop_rgba(fade, 0, panel.r, panel.g, panel.b, 1);
  cairo_pattern_add_color_stop_rgba(fade, 1, panel.r, panel.g, panel.b, 0);
  cairo_set_source(cr, fade);
  cairo_rectangle(cr, 0, kFadedOut, size_.width, kClear - kFadedOut);
  cairo_fill(cr);
  cairo_pattern_destroy(fade);
  cairo_restore(cr);
}

double ChatPage::textWidth() const { return (size_.width - 2 * kPad) / textSize_; }

double ChatPage::drawMessage(const ChatMessage& m, double bottom) {
  const std::string name = m.name + ": ";
  std::string text = name;
  std::vector<Room> rooms = makeRooms(m, pictures_, strips_, text);
  PangoLayout* layout = makeLayout(canvas_.cr(), text, kTextSize, textWidth());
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
  Drawing drawing{drawnPanels_, textSize_, size_};
  keepRooms(layout, attributes, rooms, drawing);
  pango_layout_set_attributes(layout, attributes);
  pango_attr_list_unref(attributes);
  return show(canvas_.cr(), layout, m.removed ? colours().textDim : colours().text, bottom, textSize_);
}
