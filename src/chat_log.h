// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <vector>

// The chat that goes with a video, as Relay sends it (Relay's protocol,
// "Chat"): which site it is from makes no difference here.

struct ChatMessage {
  std::string id, user;  // only to find it when it is removed
  std::string name;
  struct Part {
    std::string text;
    std::string picture;  // Relay's key of the emote the text stands for; empty: only text
    double shape = 1;     // ... its width over its height
    bool over = false;    // ... drawn over the picture part before it
    bool moves = false;   // ... may have more than one frame
  };
  std::vector<Part> parts;
  std::optional<uint32_t> colour;  // the name's, 0xRRGGBB as the site gave it
  double at = 0;                   // seconds on the video's clock
  bool removed = false;            // by the chat's moderators: crossed out
};

struct ChatState {
  enum class Link { Connecting, Ready, Waiting, None } link = Link::Connecting;
  std::string text;  // Relay's sentence for the viewer; empty: the app's own
};

// One `chat` message, in the order its parts apply.
struct ChatAnswer {
  std::optional<ChatState> state;
  bool restart = false;  // drop every message before taking these
  struct Removed {
    std::string id, user;  // one message, or all of a person's
    bool all;
  };
  std::vector<Removed> removed;
  std::vector<ChatMessage> messages;
};
// Leaves out what breaks the protocol's rules, and cleans every text again:
// Relay can be another version.
ChatAnswer readChatAnswer(const nlohmann::json& message);

// The messages held: those shown and those due in the next few seconds, and
// what showed before chat was hidden or the video opened again, until as many
// are there again.
class ChatLog {
 public:
  // A removal alone changes nothing at once: it shows with the next drawing.
  void take(ChatAnswer answer);
  const ChatState& state() const { return state_; }
  // What shows with the video at `position` isn't what shown() last gave.
  bool changed(double position) const { return changed_ || due(position) != shown_; }
  // The newest `most` of the messages due by then, oldest first.
  std::vector<ChatMessage> shown(double position, size_t most);
  // Those that shown() gives, newest first, and those due in the next `seconds`
  // after them. Good until the next change.
  std::vector<const ChatMessage*> newest(double position, size_t most) const;
  std::vector<const ChatMessage*> soon(double position, double seconds) const;
  // Chat is hidden or its video opens again: only what shown() gives is kept.
  void rest(double position, size_t most);

 private:
  size_t due(double position) const;  // how many of messages_ are

  ChatState state_;
  std::vector<ChatMessage> earlier_;  // on a clock that may be gone: above messages_
  std::deque<ChatMessage> messages_;  // by `at`
  size_t shown_ = 0;
  bool changed_ = true;
};
