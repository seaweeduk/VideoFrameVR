// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "decoder_holders.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>
#include <poll.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace decoder_holders {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

bool steamHolds() {
  const std::vector<Holder> holders = find();
  return std::any_of(holders.begin(), holders.end(), [](const Holder& h) { return h.steam; });
}

[[maybe_unused]] bool freeWithin(Clock::duration wait) {
  const Clock::time_point until = Clock::now() + wait;
  while (steamHolds()) {
    if (Clock::now() >= until) return false;
    std::this_thread::sleep_for(50ms);
  }
  return true;
}

// curl_ws_recv()'s const frame is 8.2's; the fragment flags read below, 8.13's.
#if LIBCURL_VERSION_NUM >= 0x080d00
using Curl = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
using Json = nlohmann::json;

constexpr std::string_view kPagePrefix = "ws://127.0.0.1:8080/devtools/page/";

// Unloads the videos that aren't playing: paused or ended, in their page or
// not. Chromium lets a paused player's decoder go after 15 s, but Steam's
// sleep animation, ended and out of its page, kept its own for hours.
// preload "none" keeps a <source> child from being loaded again. Returns how
// many it unloaded.
constexpr char kUnload[] = R"js(function() {
  let unloaded = 0;
  for (const m of this) {
    try {
      if (!m.currentSrc && !m.srcObject) continue;
      if (!m.paused && !m.ended) continue;
      m.pause(); m.preload = "none"; m.removeAttribute("src"); m.srcObject = null; m.load();
      unloaded++;
    } catch (e) {}
  }
  return unloaded;
})js";

struct Target {
  std::string title;
  std::string address;
};

long msLeft(Clock::time_point deadline) {
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
  return std::max(0L, static_cast<long>(left));
}

// Connecting or a whole request: at most a second, and within `deadline`.
Curl connectTo(const std::string& url, Clock::time_point deadline) {
  Curl curl(curl_easy_init(), curl_easy_cleanup);
  if (curl) {
    curl_easy_setopt(curl.get(), CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl.get(), CURLOPT_NOPROXY, "*");
    curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT_MS, std::clamp(msLeft(deadline), 1L, 1000L));
  }
  return curl;
}

size_t readTargets(char* data, size_t size, size_t count, void* out) {
  auto& text = *static_cast<std::string*>(out);
  const size_t bytes = size * count;
  if (bytes > 1024 * 1024 - text.size()) return 0;
  text.append(data, bytes);
  return bytes;
}

// Steam's pages and their debugger addresses; first the one that hosts its VR
// overlays ("SteamVR"), which played the sleep animation.
std::vector<Target> steamPages(Clock::time_point deadline) {
  std::vector<Target> pages;
  Curl curl = connectTo("http://127.0.0.1:8080/json", deadline);
  if (!curl) return pages;
  std::string text;
  curl_easy_setopt(curl.get(), CURLOPT_FAILONERROR, 1L);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, readTargets);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &text);
  if (curl_easy_perform(curl.get()) != CURLE_OK) return pages;
  const Json all = Json::parse(text, nullptr, false);
  if (!all.is_array()) return pages;
  for (const Json& page : all) {
    if (!page.is_object() || page.value("type", Json()) != "page") continue;
    const auto url = page.find("webSocketDebuggerUrl");
    if (url == page.end() || !url->is_string()) continue;
    const std::string& address = url->get_ref<const std::string&>();
    // Anything else may listen on this port: only Steam's own addresses.
    if (address.compare(0, kPagePrefix.size(), kPagePrefix) != 0 || address.size() == kPagePrefix.size() ||
        address.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ-_",
                                  kPagePrefix.size()) != std::string::npos)
      continue;
    const Json title = page.value("title", Json());
    Target target{title.is_string() ? title.get<std::string>().substr(0, 60) : std::string(), address};
    if (target.title == "SteamVR")
      pages.insert(pages.begin(), std::move(target));
    else
      pages.push_back(std::move(target));
  }
  return pages;
}

// One page's debugger connection; commands answered by `deadline` or given up.
class Page {
 public:
  Page(const std::string& url, Clock::time_point deadline) : curl(connectTo(url, deadline)), deadline(deadline) {
    if (!curl) return;
    curl_easy_setopt(curl.get(), CURLOPT_CONNECT_ONLY, 2L);
    open = curl_easy_perform(curl.get()) == CURLE_OK;
  }

  // The command's result, or null.
  Json call(const char* method, Json params) {
    if (!open) return nullptr;
    const int id = ++last;
    const std::string text = Json{{"id", id}, {"method", method}, {"params", std::move(params)}}.dump();
    size_t sent = 0;
    if (curl_ws_send(curl.get(), text.data(), text.size(), &sent, 0, CURLWS_TEXT) != CURLE_OK ||
        sent != text.size())
      return nullptr;
    std::string message;
    char buffer[16384];
    while (Clock::now() < deadline) {
      size_t got = 0;
      const curl_ws_frame* frame = nullptr;
      const CURLcode result = curl_ws_recv(curl.get(), buffer, sizeof buffer, &got, &frame);
      if (result == CURLE_AGAIN) {
        if (!readable()) return nullptr;
        continue;
      }
      if (result != CURLE_OK || !frame || (frame->flags & CURLWS_CLOSE)) return nullptr;
      if (!(frame->flags & (CURLWS_TEXT | CURLWS_CONT))) continue;
      message.append(buffer, got);
      if (message.size() > 1024 * 1024) return nullptr;
      if (frame->bytesleft > 0 || (frame->flags & CURLWS_CONT)) continue;
      Json reply = Json::parse(message, nullptr, false);
      message.clear();
      const auto replyId = reply.is_object() ? reply.find("id") : reply.end();
      if (replyId == reply.end() || *replyId != id) continue;
      const auto found = reply.find("result");
      return found != reply.end() ? std::move(*found) : Json();
    }
    return nullptr;
  }

 private:
  Curl curl;
  Clock::time_point deadline;
  bool open = false;
  int last = 0;

  bool readable() {
    curl_socket_t socket = CURL_SOCKET_BAD;
    if (curl_easy_getinfo(curl.get(), CURLINFO_ACTIVESOCKET, &socket) != CURLE_OK || socket == CURL_SOCKET_BAD)
      return false;
    for (long left = msLeft(deadline); left > 0; left = msLeft(deadline)) {
      pollfd wait{socket, POLLIN, 0};
      const int ready = poll(&wait, 1, static_cast<int>(left));
      if (ready >= 0 || errno != EINTR) return ready > 0;
    }
    return false;
  }
};

std::string objectId(const Json& result, const char* field) {
  const Json& object = result.is_object() ? result.value(field, Json()) : Json();
  const Json id = object.is_object() ? object.value("objectId", Json()) : Json();
  return id.is_string() ? id.get<std::string>() : std::string();
}

// How many of the page's videos were unloaded, or -1 if it didn't answer.
// queryObjects also finds videos no longer in the page.
int unloadIn(const Target& target, Clock::time_point deadline) {
  Page page(target.address, deadline);
  const std::string prototype =
      objectId(page.call("Runtime.evaluate", {{"expression", "HTMLVideoElement.prototype"}}), "result");
  const std::string videos =
      prototype.empty() ? "" : objectId(page.call("Runtime.queryObjects", {{"prototypeObjectId", prototype}}), "objects");
  const Json done = videos.empty() ? Json()
                                   : page.call("Runtime.callFunctionOn", {{"objectId", videos},
                                                                          {"functionDeclaration", kUnload},
                                                                          {"returnByValue", true}});
  const Json unloaded = done.is_object() && done.value("result", Json()).is_object()
                            ? done["result"].value("value", Json())
                            : Json();
  return unloaded.is_number_integer() ? unloaded.get<int>() : -1;
}
#endif

}  // namespace

bool unloadSteamPlayers() {
  if (!steamHolds()) return true;  // released meanwhile
#if LIBCURL_VERSION_NUM >= 0x080d00
  const Clock::time_point start = Clock::now();
  const Clock::time_point deadline = start + 6s;
  const auto took = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
  const std::vector<Target> pages = steamPages(deadline);
  if (pages.empty()) std::printf("Decoder: Steam's pages can't be reached (debugger port 8080)\n");
  int unloaded = 0, read = 0;
  bool released = false;
  for (const Target& target : pages) {
    if (Clock::now() >= deadline) break;
    const int n = unloadIn(target, deadline);
    read += n >= 0;
    unloaded += std::max(n, 0);
    if (n > 0 && freeWithin(std::min<Clock::duration>(1s, deadline - Clock::now()))) {
      released = true;
      break;
    }
  }
  released = released || !steamHolds();
  std::printf("Decoder: unloaded %d of Steam's videos in %d of its %zu pages; %s after %.0f ms\n", unloaded, read,
              pages.size(), released ? "free of Steam" : "still held by Steam", took());
  return released;
#else
  std::printf("Decoder: this libcurl can't reach Steam's pages\n");
  return false;
#endif
}

}  // namespace decoder_holders
