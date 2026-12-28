// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "chat_log.h"

#include "server_json.h"

#include <glib.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <iterator>
#include <utility>

namespace {

using nlohmann::json;
using server_json::array;
using server_json::text;

constexpr size_t kHeld = 1000;  // messages
constexpr size_t kMaxId = 128;  // bytes
constexpr size_t kMaxName = 100, kMaxText = 500, kMaxSentence = 200;  // characters
constexpr size_t kMaxParts = 100;
constexpr int kMaxMarks = 3;  // on one letter

// The text without what could hide or reorder what is around it, break the
// line or pile marks over the lines above, at most `most` characters.
// JSON's strings are valid UTF-8.
std::string clean(const std::string& text, size_t most) {
  constexpr gunichar kNonJoiner = 0x200c, kJoiner = 0x200d;  // scripts and emoji need them
  std::string out;
  int marks = 0;
  for (const char *p = text.data(), *end = p + text.size(); p < end && most > 0; p = g_utf8_next_char(p)) {
    const gunichar c = g_utf8_get_char(p);
    const bool joiner = c == kNonJoiner || c == kJoiner;
    switch (g_unichar_type(c)) {
      case G_UNICODE_CONTROL:
      case G_UNICODE_LINE_SEPARATOR:
      case G_UNICODE_PARAGRAPH_SEPARATOR:
      case G_UNICODE_PRIVATE_USE: continue;
      case G_UNICODE_FORMAT:
        if (!joiner) continue;
        break;
      case G_UNICODE_NON_SPACING_MARK:
      case G_UNICODE_ENCLOSING_MARK:
        if (++marks > kMaxMarks) continue;
        break;
      default: marks = 0;  // not after a joiner: marks go on piling up
    }
    out.append(p, g_utf8_next_char(p) - p);
    --most;
  }
  return out;
}

std::optional<uint32_t> readColour(const std::string& text) {
  uint32_t rgb = 0;
  const char* const end = text.data() + text.size();
  if (text.size() != 7 || text[0] != '#' || std::from_chars(text.data() + 1, end, rgb, 16).ptr != end) return {};
  return rgb;
}

std::optional<ChatMessage> readMessage(const json& row) {
  ChatMessage m{text(row, "id"), text(row, "user"), clean(text(row, "name"), kMaxName), {},
                readColour(text(row, "colour")), server_json::number<double>(row, "at", NAN)};
  const json& parts = array(row, "parts");
  if (m.id.size() > kMaxId || m.user.size() > kMaxId || !std::isfinite(m.at) || parts.size() > kMaxParts) return {};
  // A picture, or a part of a newer kind, shows the words it stands for.
  for (const json& part : parts) m.text += part.is_string() ? part.get<std::string>() : text(part, "text");
  m.text = clean(m.text, kMaxText);
  if (m.name.empty() || m.text.empty()) return {};
  return m;
}

std::optional<ChatState> readState(const json& message) {
  using Link = ChatState::Link;
  constexpr std::pair<const char*, Link> kNames[] = {
      {"connecting", Link::Connecting}, {"ready", Link::Ready}, {"waiting", Link::Waiting}, {"none", Link::None}};
  const std::string state = text(message, "state");
  for (const auto& [name, link] : kNames)
    if (state == name) return ChatState{link, clean(text(message, "text"), kMaxSentence)};
  return {};
}

}  // namespace

ChatAnswer readChatAnswer(const json& message) {
  ChatAnswer a;
  a.state = readState(message);
  a.restart = server_json::flag(message, "restart");
  for (const json& row : array(message, "removed"))
    a.removed.push_back({text(row, "id"), text(row, "user"), server_json::flag(row, "all")});
  for (const json& row : array(message, "messages"))
    if (auto m = readMessage(row)) a.messages.push_back(std::move(*m));
  return a;
}

void ChatLog::take(ChatAnswer answer) {
  if (answer.state) state_ = std::move(*answer.state);
  if (answer.restart) messages_.clear();
  changed_ = changed_ || answer.state || answer.restart;
  for (const ChatAnswer::Removed& r : answer.removed) {
    const auto apply = [&r](ChatMessage& m) {
      if (r.all || (!r.id.empty() && m.id == r.id) || (!r.user.empty() && m.user == r.user)) m.removed = true;
    };
    std::for_each(earlier_.begin(), earlier_.end(), apply);
    std::for_each(messages_.begin(), messages_.end(), apply);
  }
  for (ChatMessage& m : answer.messages) {
    if (!messages_.empty() && m.at < messages_.back().at) continue;  // only a restart goes back
    messages_.push_back(std::move(m));
    if (messages_.size() <= kHeld) continue;
    messages_.pop_front();
    if (shown_ > 0) --shown_;
  }
}

size_t ChatLog::due(double position) const {
  return std::partition_point(messages_.begin(), messages_.end(),
                              [position](const ChatMessage& m) { return m.at <= position; }) -
         messages_.begin();
}

std::vector<ChatMessage> ChatLog::shown(double position, size_t most) {
  shown_ = due(position);
  changed_ = false;
  const auto end = messages_.begin() + static_cast<std::ptrdiff_t>(shown_);
  std::vector<ChatMessage> out(end - static_cast<std::ptrdiff_t>(std::min(shown_, most)), end);
  const auto again = [&out](const ChatMessage& m) {  // Relay may have sent it anew
    return !m.id.empty() && std::any_of(out.begin(), out.end(), [&m](const ChatMessage& n) { return n.id == m.id; });
  };
  earlier_.erase(std::remove_if(earlier_.begin(), earlier_.end(), again), earlier_.end());
  const size_t kept = std::min(earlier_.size(), most - out.size());
  earlier_.erase(earlier_.begin(), earlier_.end() - static_cast<std::ptrdiff_t>(kept));
  out.insert(out.begin(), earlier_.begin(), earlier_.end());
  return out;
}

void ChatLog::rest(double position, size_t most) {
  earlier_ = shown(position, most);
  messages_.clear();
  shown_ = 0;
  changed_ = true;
}
