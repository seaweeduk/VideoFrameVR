// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_pictures.h"

#include "png_image.h"

#include <cairo.h>

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {

constexpr size_t kHeld = 8 << 20;     // bytes of pixels
constexpr double kAskAgain = 60;      // seconds after one couldn't be had

size_t bytesOf(const ChatPicture& picture) {
  return static_cast<size_t>(cairo_image_surface_get_stride(picture.get())) * ChatPictures::kHeight;
}

bool contains(const std::vector<std::string>& keys, const std::string& key) {
  return std::find(keys.begin(), keys.end(), key) != keys.end();
}

}  // namespace

std::string ChatPictureAsk::path() const {
  return "/vfvr/v1/chat/picture/" + key + "?height=" + std::to_string(moving ? kMovingHeight : ChatPictures::kHeight) +
         "&frames=" + std::to_string(moving ? kMostFrames : 1);
}

ChatPictureAnswer readChatPicture(ChatPictureAsk ask, std::string_view png, const std::string& frames,
                                  const std::string& step) {
  const int most = ask.moving ? ask.kMostFrames : 1, height = ask.moving ? ask.kMovingHeight : ChatPictures::kHeight;
  ChatPictureAnswer answer{std::move(ask), {}, std::atoi(frames.c_str()), std::atoi(step.c_str()) / 1000.0};
  if (answer.frames < 1 || answer.frames > most || (answer.frames > 1 && !(answer.step >= 0.02 && answer.step <= 1)))
    return answer;
  answer.picture = readPng(png, 4 * height, height * answer.frames);
  if (answer.picture && cairo_image_surface_get_height(answer.picture.get()) != height * answer.frames)
    answer.picture = nullptr;
  return answer;
}

bool ChatPictures::has(const std::string& key) const {
  const auto kept = kept_.find(key);
  return kept != kept_.end() && kept->second.picture;
}

bool ChatPictures::wanted(const std::string& key) const {
  const auto kept = kept_.find(key);
  return kept == kept_.end() || (!kept->second.picture && kept->second.askAgain == 0);
}

void ChatPictures::take(const std::string& key, ChatPicture picture, double now) {
  Kept& kept = kept_[key];
  if (!picture) {
    kept.askAgain = now + kAskAgain;
    return;
  }
  bytes_ += bytesOf(picture);
  kept.picture = std::move(picture);
  kept.used = ++uses_;  // also if none shows, while chat is hidden
  changed_ = changed_ || contains(missing_, key);
  while (bytes_ > kHeld) {
    auto oldest = kept_.end();
    for (auto it = kept_.begin(); it != kept_.end(); ++it)
      if (it->second.picture.use_count() == 1 && (oldest == kept_.end() || it->second.used < oldest->second.used))
        oldest = it;
    if (oldest == kept_.end()) break;  // all of them are on the page
    bytes_ -= bytesOf(oldest->second.picture);
    kept_.erase(oldest);
  }
}

void ChatPictures::renew(const std::vector<ChatMessage>& messages, double now) {
  for (const ChatMessage& m : messages)
    for (const ChatMessage::Part& part : m.parts)
      if (const auto kept = kept_.find(part.picture); kept != kept_.end() && now >= kept->second.askAgain)
        kept->second.askAgain = 0;
}

ChatPictures::Used ChatPictures::use(const std::vector<ChatMessage>& messages, bool linesMove) {
  Used used;
  ++uses_;
  const std::vector<std::string> waited = std::exchange(missing_, {});
  changed_ = false;
  for (const ChatMessage& m : messages)
    for (const ChatMessage::Part& part : m.parts) {
      if (part.picture.empty()) continue;
      const auto kept = kept_.find(part.picture);
      if (kept == kept_.end() || (!linesMove && !kept->second.picture && contains(waited, part.picture))) {
        missing_.push_back(part.picture);
      } else {
        kept->second.used = uses_;
        used[part.picture] = kept->second.picture;
      }
    }
  return used;
}
