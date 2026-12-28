// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "cairo_canvas.h"
#include "chat_pictures.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// An emote as a texture: its frames below each other, clear rows and columns
// around each. Shown over the page, a frame at a time.
struct ChatStrip {
  static constexpr int kMargin = 2;  // pixels, shown with a frame: its edges are the texture's

  CairoCanvas canvas;
  int width = 0, height = 0;  // of a frame, pixels
  int frames = 1;
  double step = 0;  // seconds

  bool moves() const { return frames > 1; }
  // Where it is at that time: the part of the texture, from v0 to v1.
  void at(double time, float& v0, float& v1) const;
};

// The strips of the emotes on the tablet. Main thread only.
class ChatMotion {
 public:
  explicit ChatMotion(Uploader& uploader) : uploader_(uploader) {}

  // False once Relay's answer had one frame.
  bool mayMove(const std::string& key) const;
  // The first of these emotes whose frames are to be asked for; empty: none, or
  // there is no room beside those before it, which are the last to make room.
  std::string next(const std::vector<const ChatMessage::Part*>& emotes, double now);
  // Relay's answer. One frame: it stands still.
  void take(const ChatPictureAnswer& answer, double now);

  // By key, those that the messages use. An emote that stands still has one
  // only if it is over one that moves.
  using Used = std::map<std::string, std::shared_ptr<const ChatStrip>>;
  Used use(const std::vector<ChatMessage>& messages, const ChatPictures::Used& pictures);
  // Any are kept: some emote moves, or did a while ago.
  bool any() const { return bytes_ > 0; }
  // One came that use() didn't have.
  bool changed() const { return changed_; }

 private:
  struct Kept {
    std::shared_ptr<ChatStrip> strip;
    uint64_t rank = 0;    // the lowest makes room first
    double askAgain = 0;  // for its frames: not before
  };
  // False if there is no room for it beside those on the page.
  bool keep(Kept& kept, cairo_surface_t* picture, int frames, double step);

  Uploader& uploader_;
  std::map<std::string, Kept> kept_;
  size_t bytes_ = 0;
  uint64_t ranks_ = 0;
  std::vector<std::string> missing_;  // at the last use()
  bool changed_ = false;
};
