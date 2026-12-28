// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_motion.h"

#include <cairo.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <string_view>

namespace {

constexpr size_t kHeld = 16 << 20;  // bytes of textures
constexpr double kAskAgain = 60;    // seconds after one couldn't be had
constexpr double kNever = std::numeric_limits<double>::infinity();
constexpr int kMargin = ChatStrip::kMargin;

// Rows of the texture down to a frame's, its clear ones included.
int rowsBefore(int frame, int height) { return kMargin + frame * (height + 2 * kMargin); }

// Of a texture, with its smaller levels.
size_t bytesFor(int width, int height) { return static_cast<size_t>(width) * height * 4 * 4 / 3; }
size_t bytesOf(const ChatStrip& strip) { return bytesFor(strip.canvas.width(), strip.canvas.height()); }
// Before it has come.
size_t mostBytes(double shape) {
  constexpr int kHeight = ChatPictureAsk::kMovingHeight;
  const double width = std::min(std::ceil(kHeight * shape), 4.0 * kHeight);
  return bytesFor(static_cast<int>(width) + 2 * kMargin, rowsBefore(ChatPictureAsk::kMostFrames, kHeight) + kMargin);
}

std::shared_ptr<ChatStrip> makeStrip(Uploader& uploader, cairo_surface_t* picture, int frames, double step) {
  auto strip = std::make_shared<ChatStrip>();
  strip->width = cairo_image_surface_get_width(picture);
  strip->height = cairo_image_surface_get_height(picture) / frames;
  strip->frames = frames;
  strip->step = step;
  if (!strip->canvas.init(uploader, strip->width + 2 * kMargin, rowsBefore(frames, strip->height) + kMargin))
    return {};
  cairo_t* cr = strip->canvas.cr();
  for (int i = 0; i < frames; ++i) {
    const int top = rowsBefore(i, strip->height) + kMargin;
    cairo_set_source_surface(cr, picture, kMargin, top - i * strip->height);
    cairo_rectangle(cr, kMargin, top, strip->width, strip->height);
    cairo_fill(cr);
  }
  strip->canvas.upload(0, -1, 0, -1, CairoCanvas::Show::WithNextFrame);
  return strip;
}

}  // namespace

void ChatStrip::at(double time, float& v0, float& v1) const {
  const int frame = moves() ? static_cast<int>(std::fmod(time / step, frames)) : 0;
  const float rows = static_cast<float>(canvas.height());
  v0 = rowsBefore(frame, height) / rows;
  v1 = rowsBefore(frame + 1, height) / rows;
}

bool ChatMotion::mayMove(const std::string& key) const {
  const auto kept = kept_.find(key);
  return kept == kept_.end() || kept->second.askAgain != kNever || (kept->second.strip && kept->second.strip->moves());
}

std::string ChatMotion::next(const std::vector<const ChatMessage::Part*>& emotes, double now) {
  for (auto emote = emotes.rbegin(); emote != emotes.rend(); ++emote)
    if (const auto kept = kept_.find((*emote)->picture); kept != kept_.end()) kept->second.rank = ++ranks_;
  size_t bytes = 0;  // of those on the page and those before it
  for (const auto& [key, kept] : kept_)
    if (kept.strip.use_count() > 1) bytes += bytesOf(*kept.strip);
  std::set<std::string_view> before;
  for (const ChatMessage::Part* emote : emotes) {
    if (!before.insert(emote->picture).second) continue;
    const auto kept = kept_.find(emote->picture);
    if (kept != kept_.end() && kept->second.strip.use_count() == 1) bytes += bytesOf(*kept->second.strip);
    if (kept != kept_.end() && now < kept->second.askAgain) continue;
    return bytes + mostBytes(emote->shape) <= kHeld ? emote->picture : "";
  }
  return {};
}

void ChatMotion::take(const ChatPictureAnswer& answer, double now) {
  Kept& kept = kept_[answer.ask.key];
  const bool moves = answer.frames > 1;
  if (!answer.picture || (moves && !keep(kept, answer.picture.get(), answer.frames, answer.step))) {
    kept.askAgain = now + kAskAgain;
    return;
  }
  kept.askAgain = kNever;
  if (moves && std::find(missing_.begin(), missing_.end(), answer.ask.key) != missing_.end()) changed_ = true;
}

bool ChatMotion::keep(Kept& kept, cairo_surface_t* picture, int frames, double step) {
  std::shared_ptr<ChatStrip> strip = makeStrip(uploader_, picture, frames, step);
  if (!strip) return false;
  if (kept.strip) bytes_ -= bytesOf(*kept.strip);
  kept.strip.reset();
  while (bytes_ + bytesOf(*strip) > kHeld) {
    auto lowest = kept_.end();
    for (auto it = kept_.begin(); it != kept_.end(); ++it)
      if (it->second.strip.use_count() == 1 && (lowest == kept_.end() || it->second.rank < lowest->second.rank))
        lowest = it;
    if (lowest == kept_.end()) return false;  // all of them are on the page
    bytes_ -= bytesOf(*lowest->second.strip);
    kept_.erase(lowest);
  }
  bytes_ += bytesOf(*strip);
  kept.strip = std::move(strip);
  kept.rank = ++ranks_;
  return true;
}

ChatMotion::Used ChatMotion::use(const std::vector<ChatMessage>& messages, const ChatPictures::Used& pictures) {
  Used used;
  missing_.clear();
  changed_ = false;
  for (const ChatMessage& m : messages) {
    bool below = false;  // one that moves
    for (const ChatMessage::Part& part : m.parts) {
      if (part.picture.empty()) continue;
      below = below && part.over;
      auto kept = kept_.find(part.picture);
      if (below && (kept == kept_.end() || !kept->second.strip)) {
        if (const auto still = pictures.find(part.picture); still != pictures.end() && still->second) {
          kept = kept_.try_emplace(part.picture).first;
          keep(kept->second, still->second.get(), 1, 0);
        }
      }
      const std::shared_ptr<ChatStrip> strip = kept == kept_.end() ? nullptr : kept->second.strip;
      if (strip) used[part.picture] = strip;
      if (strip && strip->moves()) below = true;
      else if (part.moves) missing_.push_back(part.picture);
    }
  }
  return used;
}
