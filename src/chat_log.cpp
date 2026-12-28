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
constexpr size_t kMaxKey = 100;    // of a picture, bytes
constexpr double kMaxSide = 4096;  // ... pixels
constexpr int kMaxMarks = 3;  // on one letter

// Texts that are shown in a row, without what could hide or reorder what is
// around it, break the line or pile marks over the lines above, at most `left`
// characters in all. JSON's strings are valid UTF-8.
struct Cleaner {
  size_t left;
  int marks = 0;
  std::string operator()(const std::string& text);
};

std::string Cleaner::operator()(const std::string& text) {
  constexpr gunichar kNonJoiner = 0x200c, kJoiner = 0x200d;  // scripts and emoji need them
  std::string out;
  for (const char *p = text.data(), *end = p + text.size(); p < end && left > 0; p = g_utf8_next_char(p)) {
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
    --left;
  }
  return out;
}

std::optional<uint32_t> readColour(const std::string& text) {
  uint32_t rgb = 0;
  const char* const end = text.data() + text.size();
  if (text.size() != 7 || text[0] != '#' || std::from_chars(text.data() + 1, end, rgb, 16).ptr != end) return {};
  return rgb;
}

ChatMessage::Part readPart(const json& part, Cleaner& clean) {
  if (part.is_string()) return {clean(part.get<std::string>())};
  ChatMessage::Part p{clean(text(part, "text"))};  // all there is of a newer kind
  const std::string key = text(part, "picture");
  const double w = server_json::number<double>(part, "w"), h = server_json::number<double>(part, "h");
  const auto plain = [](char c) { return g_ascii_isalnum(c) || c == '.' || c == '_' || c == '-'; };
  if (key.size() > kMaxKey || !std::all_of(key.begin(), key.end(), plain) || !(w >= 1 && w <= kMaxSide) ||
      !(h >= 1 && h <= kMaxSide)) return p;
  p.picture = key;
  p.shape = w / h;
  p.moves = server_json::flag(part, "moves");
  return p;
}

std::optional<ChatMessage> readMessage(const json& row) {
  ChatMessage m{text(row, "id"), text(row, "user"), Cleaner{kMaxName}(text(row, "name")), {},
                readColour(text(row, "colour")), server_json::number<double>(row, "at", NAN)};
  const json& parts = array(row, "parts");
  if (m.id.size() > kMaxId || m.user.size() > kMaxId || !std::isfinite(m.at) || parts.size() > kMaxParts) return {};
  Cleaner clean{kMaxText};
  for (const json& row : parts) {
    ChatMessage::Part part = readPart(row, clean);
    if (part.text.empty()) continue;
    part.over = !part.picture.empty() && server_json::flag(row, "over") && !m.parts.empty() &&
                !m.parts.back().picture.empty();
    m.parts.push_back(std::move(part));
  }
  if (m.name.empty() || m.parts.empty()) return {};
  return m;
}

std::optional<ChatState> readState(const json& message) {
  using Link = ChatState::Link;
  constexpr std::pair<const char*, Link> kNames[] = {
      {"connecting", Link::Connecting}, {"ready", Link::Ready}, {"waiting", Link::Waiting}, {"none", Link::None}};
  const std::string state = text(message, "state");
  for (const auto& [name, link] : kNames)
    if (state == name) return ChatState{link, Cleaner{kMaxSentence}(text(message, "text"))};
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
  const auto again = [this](const ChatMessage& m) {  // Relay may have sent it anew, due or not yet
    return !m.id.empty() &&
           std::any_of(messages_.begin(), messages_.end(), [&m](const ChatMessage& n) { return n.id == m.id; });
  };
  earlier_.erase(std::remove_if(earlier_.begin(), earlier_.end(), again), earlier_.end());
  const size_t kept = std::min(earlier_.size(), most - out.size());
  earlier_.erase(earlier_.begin(), earlier_.end() - static_cast<std::ptrdiff_t>(kept));
  out.insert(out.begin(), earlier_.begin(), earlier_.end());
  return out;
}

std::vector<const ChatMessage*> ChatLog::newest(double position, size_t most) const {
  std::vector<const ChatMessage*> out;
  const auto add = [&](const ChatMessage& m) {
    if (out.size() < most) out.push_back(&m);
  };
  std::for_each(messages_.rend() - static_cast<std::ptrdiff_t>(due(position)), messages_.rend(), add);
  std::for_each(earlier_.rbegin(), earlier_.rend(), add);
  return out;
}

std::vector<const ChatMessage*> ChatLog::soon(double position, double seconds) const {
  std::vector<const ChatMessage*> out;
  for (size_t i = due(position), end = due(position + seconds); i < end; ++i)
    out.push_back(&messages_[i]);
  return out;
}

void ChatLog::rest(double position, size_t most) {
  earlier_ = shown(position, most);
  messages_.clear();
  shown_ = 0;
  changed_ = true;
}
