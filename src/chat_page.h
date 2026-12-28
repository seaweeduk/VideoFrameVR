// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "cairo_canvas.h"
#include "chat_log.h"

#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Chat's newest messages as a picture, drawn on a thread of its own. All
// other calls are the main thread's.
class ChatPage {
 public:
  static constexpr int kWidth = 440, kHeight = 480;  // layout pixels, as the menu's
  static constexpr size_t kMessages = 16;            // more never fit

  explicit ChatPage(Uploader& uploader);
  ~ChatPage();  // waits for a drawing under way

  // Uploads a finished drawing, to show with the next frame drawn anyway.
  // Whether another can be asked for.
  bool ready();
  // Only when ready(): the messages, oldest first, and a sentence under them.
  void draw(std::vector<ChatMessage> messages, std::string sentence);
  const Texture* texture() const { return canvas_.texture(); }

 private:
  void run();
  void drawPage();
  double drawMessage(const ChatMessage& message, double bottom);

  // The thread's while Asked, else the main thread's: the canvas and what to
  // draw on it.
  CairoCanvas canvas_;
  std::vector<ChatMessage> messages_;
  std::string sentence_;
  enum class Step { Idle, Asked, Drawn, Quit } step_ = Step::Idle;
  std::mutex mutex_;  // of step_
  std::condition_variable asked_;
  std::thread thread_;
};
