// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "cairo_canvas.h"
#include "chat_log.h"
#include "chat_motion.h"
#include "chat_pictures.h"

#include <algorithm>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Chat's newest messages as a picture, drawn on a thread of its own. All
// other calls are the main thread's.
class ChatPage {
 public:
  struct Size {
    int width, height;  // layout pixels, as the menu's
    bool operator==(const Size& o) const { return width == o.width && height == o.height; }
  };
  static constexpr Size kFirst{440, 480}, kLeast{300, 240}, kMost{660, 960};
  static Size clamped(Size size) {
    return {std::clamp(size.width, kLeast.width, kMost.width), std::clamp(size.height, kLeast.height, kMost.height)};
  }
  static constexpr size_t kMessages = 48;  // more never fit, even at the smallest text
  static constexpr size_t kPanels = 24;

  explicit ChatPage(Uploader& uploader);
  ~ChatPage();  // waits for a drawing under way

  // Uploads a finished drawing, to show with the next frame drawn anyway;
  // false if there is none.
  bool finish();
  // Whether another can be asked for: the last one is uploaded too.
  bool ready();
  // Only when ready(): the messages, oldest first, what there is of their
  // pictures, a sentence under them, how large all that is (1: as the menu's
  // text), and the page's size.
  void draw(std::vector<ChatMessage> messages, ChatPictures::Used pictures, ChatMotion::Used strips,
            std::string sentence, float textSize, Size size);
  float textSize() const { return textSize_; }  // the last draw()'s
  Size size() const { return size_; }           // ... too
  const Texture* texture() const { return canvas_.texture(); }
  const Texture* back() const { return back_.texture(); }  // the tablet's, plain
  // The page's part of either texture, from its top left corner.
  float shownWidth() const { return static_cast<float>(shownSize_.width) / kMost.width; }
  float shownHeight() const { return static_cast<float>(shownSize_.height) / kMost.height; }

  // Emotes that move, and those over them, aren't on the page: its texture is
  // empty there.
  struct Panel {
    std::shared_ptr<const ChatStrip> strip;
    float x, y, width, height;  // from the top left corner, of the page's size
  };
  // Of texture(): at most kPanels, what is behind first.
  const std::vector<Panel>& panels() const { return panels_; }
  // How many of the newest messages are on it.
  size_t messages() const { return shown_; }

 private:
  void run();
  void drawPage();
  double textWidth() const;
  double drawMessage(const ChatMessage& message, double bottom);

  // The thread's while Asked, else the main thread's: the canvas and what to
  // draw on it.
  CairoCanvas canvas_;
  std::vector<ChatMessage> messages_;
  ChatPictures::Used pictures_;
  ChatMotion::Used strips_;
  std::string sentence_;
  float textSize_ = 1;
  Size size_ = kFirst;
  std::vector<Panel> drawnPanels_;
  size_t drawnMessages_ = 0;
  enum class Step { Idle, Asked, Drawn, Quit } step_ = Step::Idle;
  std::mutex mutex_;  // of step_
  std::condition_variable asked_;
  std::thread thread_;
  std::vector<Panel> panels_;
  size_t shown_ = 0;
  Size shownSize_{};
  CairoCanvas back_;
};
