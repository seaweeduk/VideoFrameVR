// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "chat_log.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

typedef struct _cairo_surface cairo_surface_t;

// An emote, kHeight pixels high; null: it can't be had. Never changed, so that
// the page's thread can draw it.
using ChatPicture = std::shared_ptr<cairo_surface_t>;

// What is asked of Relay: an emote standing still, or all its frames.
struct ChatPictureAsk {
  std::string key;
  bool moving = false;
  static constexpr int kMovingHeight = 32, kMostFrames = 60;
  std::string path() const;  // Relay's address for it
};
struct ChatPictureAnswer {
  ChatPictureAsk ask;
  ChatPicture picture;  // the frames below each other; null: it can't be had
  int frames = 1;
  double step = 0;  // seconds each shows
};
// Any thread. `frames` and `step` as Relay's headers give them.
ChatPictureAnswer readChatPicture(ChatPictureAsk ask, std::string_view png, const std::string& frames,
                                  const std::string& step);

// Chat's emotes standing still, asked of Relay for messages that show or are
// about to, and kept in memory. Main thread only.
class ChatPictures {
 public:
  static constexpr int kHeight = 64, kMostWidth = 4 * kHeight;
  static constexpr size_t kMostBytes = 4 << 20;  // of Relay's answer

  bool has(const std::string& key) const;
  bool wanted(const std::string& key) const;  // is still to be asked for
  // Relay's answer.
  void take(const std::string& key, ChatPicture picture, double now);
  // New messages came: one that couldn't be had is asked for again, if some
  // time has passed.
  void renew(const std::vector<ChatMessage>& messages, double now);

  // By key, those that the messages use. One that isn't in it hasn't come yet;
  // that it can't be had is told only when the lines move anyway, because its
  // word takes other room.
  using Used = std::map<std::string, ChatPicture>;
  Used use(const std::vector<ChatMessage>& messages, bool linesMove);
  // One came that use() didn't have.
  bool changed() const { return changed_; }

 private:
  struct Kept {
    ChatPicture picture;
    uint64_t used = 0;    // counts use(): the oldest goes first
    double askAgain = 0;  // without a picture: not before, and then 0
  };
  std::map<std::string, Kept> kept_;
  size_t bytes_ = 0;
  uint64_t uses_ = 0;
  std::vector<std::string> missing_;  // at the last use()
  bool changed_ = false;
};
