// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_sync.h"

#include "app_dirs.h"
#include "file_util.h"

#include <glib.h>
#include <nlohmann/json.hpp>
#include <sys/random.h>
#include <sys/stat.h>

#include <algorithm>
#include <cerrno>
#include <fstream>

namespace relay {
namespace {

using Json = nlohmann::ordered_json;
constexpr size_t kEntries = 10000, kRemovals = 20000;

std::filesystem::path file() { return dataDir() / "relay-subscriptions.json"; }

std::string newGroup() {
  unsigned char bytes[16];
  if (getrandom(bytes, sizeof bytes, GRND_NONBLOCK) != sizeof bytes) return {};
  constexpr char digits[] = "0123456789abcdef";
  std::string id;
  for (unsigned char b : bytes) {
    id += digits[b >> 4];
    id += digits[b & 15];
  }
  return id;
}

bool hex(const std::string& s, size_t length) {
  return s.size() == length && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool identifier(const Json& value) {
  if (!value.is_string()) return false;
  const auto& id = value.get_ref<const std::string&>();
  return !id.empty() && id.size() <= 256 &&
         std::all_of(id.begin(), id.end(), [](unsigned char c) { return c > 32 && c < 127; });
}

// Each v1 object has exactly three keys. Bound nesting and array work
// before building an ordered tree, and count keys before the parser can
// fold duplicates. The parser still checks all JSON syntax and UTF-8.
bool bounded(const std::string& body) {
  size_t depth = 0, keys[5]{}, commas = 0;
  bool quoted = false;
  for (size_t i = 0; i < body.size(); ++i) {
    const char c = body[i];
    if (c == '\0') return false;
    if (c == '"') quoted = !quoted;
    else if (quoted) {
      if (c == '\\') ++i;
    } else if (c == '{' || c == '[') {
      if (depth == 5) return false;
      keys[depth++] = 0;
    } else if (c == '}' || c == ']') {
      if (!depth || (c == '}' && keys[depth - 1] != 3)) return false;
      --depth;
    } else if (c == ':' && (!depth || ++keys[depth - 1] > 3)) {
      return false;
    } else if (c == ',' && ++commas > 4 + 3 * kEntries + kRemovals) {
      return false;
    }
  }
  return depth == 0 && !quoted;
}

bool fields(const Json& object, const char* a, const char* b, const char* c) {
  if (!object.is_object() || object.size() != 3) return false;
  auto it = object.begin();
  return it.key() == a && (++it).key() == b && (++it).key() == c;
}

bool validRecord(const Json& record) {
  if (!fields(record, "version", "collection", "entries") ||
      !record["version"].is_number_unsigned() || record["version"] != SubscriptionSync::kVersion ||
      !identifier(record["collection"])) return false;
  const auto& entries = record["entries"];
  if (!entries.is_array() || entries.size() > kEntries) return false;
  size_t count = 0;
  std::string previous;
  for (const auto& item : entries) {
    if (!fields(item, "id", "present", "removals") || !identifier(item["id"]) ||
        !item["present"].is_boolean()) return false;
    const auto& id = item["id"].get_ref<const std::string&>();
    if (id <= previous) return false;
    previous = id;
    const auto& removals = item["removals"];
    if (!removals.is_array() || (removals.empty() && !item["present"].get<bool>())) return false;
    count += removals.size();
    if (count > kRemovals) return false;
    std::string last;
    for (const auto& removal : removals) {
      if (!removal.is_string()) return false;
      const auto& key = removal.get_ref<const std::string&>();
      if (!hex(key, 32) || key <= last) return false;
      last = key;
    }
  }
  return true;
}

}  // namespace

std::optional<SubscriptionSync::Snapshot> SubscriptionSync::decode(const std::string& body, bool stored) {
  if (body.size() > kLimit || !bounded(body)) return {};
  const auto j = Json::parse(body, nullptr, false);
  if (!j.is_object() || !j.contains("group") || !j.contains("revision") || !j.contains("record") ||
      !j["group"].is_string()) return {};
  Snapshot s;
  s.group = j["group"].get<std::string>();
  if (!hex(s.group, 32)) return {};
  const auto& record = j["record"];
  if (stored && record.is_null() && j["revision"].is_null()) return s;
  if (!j["revision"].is_string() || !validRecord(record)) return {};
  s.collection = record["collection"].get<std::string>();
  s.record = record.dump();
  s.revision = j["revision"].get<std::string>();
  gchar* hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, s.record.data(), s.record.size());
  const bool matches = hash && s.revision == hash;
  g_free(hash);
  if (!matches) return {};
  return s;
}

bool SubscriptionSync::save(const Snapshot& copy) {
  const auto path = file();
  std::error_code ec;
  std::filesystem::create_directories(path.parent_path(), ec);
  if (ec || std::filesystem::is_symlink(path, ec)) return false;
  const auto revision = copy.revision.empty() ? "null" : "\"" + copy.revision + "\"";
  const auto contents = "{\"group\":\"" + copy.group + "\",\"revision\":" + revision +
                        ",\"record\":" + copy.record + "}";
  return contents.size() <= kLimit && replaceFile(path, contents, true);
}

bool SubscriptionSync::load() {
  const auto path = file();
  struct stat st{};
  if (lstat(path.c_str(), &st) != 0) return errno == ENOENT && copy_.group.empty();
  if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > static_cast<off_t>(kLimit)) return false;
  std::ifstream in(path);
  std::string contents(st.st_size, '\0');
  if (!in.read(contents.data(), st.st_size) || in.peek() != EOF) return false;
  auto saved = decode(contents, true);
  if (!saved || (!copy_.group.empty() && copy_.group != saved->group)) return false;
  copy_ = std::move(*saved);
  return true;
}

bool SubscriptionSync::currentProtocol(const nlohmann::json& message) {
  const auto it = message.find("subscriptions");
  return it != message.end() && it->is_object() && it->contains("version") &&
         (*it)["version"].is_number_unsigned() && (*it)["version"] == kVersion &&
         it->contains("approved") && (*it)["approved"].is_boolean();
}

void SubscriptionSync::hint(const nlohmann::json& message, bool sharing) {
  if (!currentProtocol(message)) {
    state_ = State::Waiting;
    return;
  }
  const auto& h = message["subscriptions"];
  if (!h["approved"].get<bool>()) {
    state_ = State::Approval;
    return;
  }
  if (!h.contains("group") || !h.contains("revision") || !h["revision"].is_string() ||
      !(h["group"].is_null() || h["group"].is_string())) {
    state_ = State::Waiting;
    return;
  }
  const auto group = h["group"].is_null() ? std::string() : h["group"].get<std::string>();
  const auto revision = h["revision"].get<std::string>();
  if ((!h["group"].is_null() && !hex(group, 32)) || !hex(revision, 64)) {
    state_ = State::Waiting;
    return;
  }
  if (group == group_ && revision == revision_ && state_ != State::Approval &&
      state_ != State::Waiting) return;
  group_ = group;
  revision_ = revision;
  if (state_ == State::Sending) {
    if (!group_.empty() && group_ != copy_.group) state_ = State::Conflict;
    return;
  }
  reconcile(sharing);
}

void SubscriptionSync::permission(bool sharing) {
  if (state_ == State::Approval || state_ == State::Waiting) return;
  reconcile(sharing);
}

void SubscriptionSync::reconcile(bool sharing) {
  if ((copy_.group.empty() || state_ == State::Storage) && !load()) state_ = State::Storage;
  else if (!group_.empty() && !copy_.group.empty() && group_ != copy_.group) state_ = State::Conflict;
  else if (!sharing) state_ = State::Offer;
  else if (!group_.empty() && revision_ == copy_.revision) state_ = State::Current;
  else state_ = State::Pending;
}

std::optional<std::string> SubscriptionSync::request() {
  if (state_ != State::Pending) return {};
  if (copy_.group.empty()) {
    Snapshot first;
    first.group = group_.empty() ? newGroup() : group_;
    if (first.group.empty() || !save(first)) {
      state_ = State::Storage;
      return {};
    }
    copy_ = std::move(first);
  }
  auto body = "{\"group\":\"" + copy_.group + "\",\"record\":" + copy_.record + "}";
  if (body.size() > kLimit) {
    state_ = State::TooLarge;
    return {};
  }
  requested_ = revision_;
  state_ = State::Sending;
  return body;
}

void SubscriptionSync::answer(long status, const std::string& body) {
  if (state_ != State::Sending) return;
  auto next = status == 200 ? decode(body, false) : std::nullopt;
  if (status == 409 || (next && next->group != copy_.group)) state_ = State::Conflict;
  else if (status == 413) state_ = State::TooLarge;
  else if (!next || (!copy_.collection.empty() && next->collection != copy_.collection)) state_ = State::Failed;
  else if (next->revision != copy_.revision && !save(*next)) state_ = State::Storage;
  else {
    copy_ = std::move(*next);
    group_ = copy_.group;
    // No newer hint, or just our own echo: the POST's answer is current.
    if (revision_ == requested_) revision_ = copy_.revision;
    reconcile(true);
  }
}

}  // namespace relay
