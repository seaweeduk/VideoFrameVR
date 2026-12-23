// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "eye_server.h"

#include "openvr_paths.h"

#include <dlfcn.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <optional>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr const char* kMailbox = "driver_hmd/eyetracking";

// OpenVR's IVRMailbox_002 as SteamVR's client library lays it out: an object
// whose table has four methods, no destructor. Called through the table.
class Mailbox {
 public:
  explicit Mailbox(void* object) : object_(object) {}
  int32_t registerMailbox(const char* name, uint64_t* handle, char* registeredName, uint32_t bytes) {
    return slot<int32_t (*)(void*, const char*, uint64_t*, char*, uint32_t)>(0)(
        object_, name, handle, registeredName, bytes);
  }
  int32_t unregisterMailbox(uint64_t handle) {
    return slot<int32_t (*)(void*, uint64_t)>(1)(object_, handle);
  }
  int32_t sendMessage(uint64_t sender, const char* destination, const char* message) {
    return slot<int32_t (*)(void*, uint64_t, const char*, const char*)>(2)(object_, sender,
                                                                           destination, message);
  }
  int32_t readMessage(uint64_t handle, char* buffer, uint32_t bytes, uint32_t* required) {
    return slot<int32_t (*)(void*, uint64_t, char*, uint32_t, uint32_t*)>(3)(object_, handle,
                                                                             buffer, bytes, required);
  }

 private:
  template <typename F>
  F slot(int index) const {
    return reinterpret_cast<F>((*static_cast<void* const* const*>(object_))[index]);
  }
  void* object_;
};
constexpr int32_t kNoMessage = 1;
constexpr int32_t kBufferTooSmall = 2;
constexpr int kBackgroundApplication = 3;  // EVRApplicationType VRApplication_Background

// An OpenVR Background client with a mailbox of its own, for one process.
class Client {
 public:
  ~Client() {
    if (mailbox_ && handle_) mailbox_->unregisterMailbox(handle_);
    if (shutdown_) shutdown_();
    if (lib_) dlclose(lib_);
  }

  // Empty when ready, else why not.
  std::string open() {
    const char* arch =
#if defined(__aarch64__)
        "linuxarm64";
#else
        "linux64";
#endif
    for (const std::string& runtime : openvr_paths::registered("runtime")) {
      const fs::path lib = fs::path(runtime) / "bin" / arch / "libopenvr_api.so";
      if ((lib_ = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL))) break;
    }
    if (!lib_) return "no OpenVR client library";
    using Init = uint32_t (*)(int*, int, const char*);
    using Interface = void* (*)(const char*, int*);
    const auto init = reinterpret_cast<Init>(dlsym(lib_, "VR_InitInternal2"));
    const auto get = reinterpret_cast<Interface>(dlsym(lib_, "VR_GetGenericInterface"));
    shutdown_ = reinterpret_cast<void (*)()>(dlsym(lib_, "VR_ShutdownInternal"));
    if (!init || !get || !shutdown_) return "OpenVR client library without its entry points";
    int error = 0;
    init(&error, kBackgroundApplication, nullptr);
    if (error != 0) {
      shutdown_ = nullptr;
      return "OpenVR error " + std::to_string(error);
    }
    void* mailbox = get("IVRMailbox_002", &error);
    if (!mailbox || error != 0) return "no IVRMailbox_002";
    mailbox_.emplace(mailbox);
    char name[128] = {};
    const std::string asked = "videoframevr_eye_" + std::to_string(getpid());
    if (const int32_t r = mailbox_->registerMailbox(asked.c_str(), &handle_, name, sizeof name); r != 0) {
      handle_ = 0;
      return "mailbox registration failed (" + std::to_string(r) + ")";
    }
    name_ = name;
    return {};
  }

  bool send(const json& message) {
    return mailbox_->sendMessage(handle_, kMailbox, message.dump().c_str()) == 0;
  }

  // The eye server's message handlers, if it answers within `limit`.
  std::optional<std::vector<std::string>> handlers(std::chrono::milliseconds limit) {
    if (!send({{"type", "request_handlers"}, {"returnAddress", name_}, {"message_id", 1}}))
      return std::nullopt;
    const auto end = Clock::now() + limit;
    std::vector<char> buffer(4096);
    while (Clock::now() < end) {
      uint32_t required = 0;
      int32_t r = mailbox_->readMessage(handle_, buffer.data(), buffer.size(), &required);
      if (r == kBufferTooSmall && required > buffer.size()) {
        buffer.resize(required);
        continue;
      }
      if (r == kNoMessage) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        continue;
      }
      if (r != 0) return std::nullopt;
      const json reply = json::parse(buffer.data(), nullptr, false);
      if (!reply.is_object() || reply.value("type", "") != "request_handlers_response" ||
          !reply.contains("handlers") || !reply["handlers"].is_array())
        continue;
      std::vector<std::string> names;
      for (const json& h : reply["handlers"])
        if (h.is_string()) names.push_back(h.get<std::string>());
      return names;
    }
    return std::nullopt;
  }

 private:
  void* lib_ = nullptr;
  void (*shutdown_)() = nullptr;
  std::optional<Mailbox> mailbox_;
  uint64_t handle_ = 0;
  std::string name_;
};

std::string joined(const std::vector<std::string>& names) {
  std::string text;
  for (const std::string& n : names) text += (text.empty() ? "" : ",") + n;
  return text;
}

bool has(const std::vector<std::string>& names, const char* name) {
  return std::find(names.begin(), names.end(), name) != names.end();
}

// The app's files and locks (the library's) stay with the app: a process
// started from it closes what it inherited beyond the standard streams.
void closeInherited() {
  std::vector<int> fds;
  std::error_code ec;
  for (const fs::directory_entry& entry : fs::directory_iterator("/proc/self/fd", ec)) {
    const std::string name = entry.path().filename();
    if (name.find_first_not_of("0123456789") == std::string::npos) fds.push_back(std::stoi(name));
  }
  for (int fd : fds)
    if (fd > 2) close(fd);  // includes the listing's own, already closed: harmless
}

}  // namespace

std::string steamvrLogFolder() {
  const std::vector<std::string> logs = openvr_paths::registered("log");
  return logs.empty() ? std::string() : logs.front();
}

int printEyeServerHandlers() {
  closeInherited();
  Client client;
  if (const std::string why = client.open(); !why.empty()) {
    std::printf("eye-server handlers: unavailable (%s)\n", why.c_str());
    return 1;
  }
  const auto names = client.handlers(std::chrono::seconds(3));
  if (!names) {
    std::printf("eye-server handlers: unavailable (no answer)\n");
    return 1;
  }
  std::printf("eye-server handlers: %s\n", joined(*names).c_str());
  return 0;
}

int sendEyeEvidence() {
  closeInherited();
  Client client;
  if (const std::string why = client.open(); !why.empty()) {
    std::printf("Eye tracking: can't reach SteamVR's: %s\n", why.c_str());
    return 1;
  }
  const auto names = client.handlers(std::chrono::seconds(3));
  if (!names) {
    std::printf("Eye tracking: SteamVR's didn't answer\n");
    return 1;
  }
  const bool clicks = has(*names, "user_interaction_click_info");
  const bool looks = has(*names, "gaze_overlay_fixation");
  if (!clicks && !looks) {
    std::printf("Eye tracking: SteamVR's takes no clicks or looks (it offers %s)\n", joined(*names).c_str());
    return 1;
  }
  std::printf("Eye tracking: the menu's %s go to SteamVR's\n",
              clicks && looks ? "clicks and looks" : clicks ? "clicks" : "looks");
  char line[256];
  while (std::fgets(line, sizeof line, stdin)) {
    int event = 0;
    unsigned long long stamp = 0;
    float x = 0, y = 0, z = 0;
    if (std::sscanf(line, "%d %llu %f %f %f", &event, &stamp, &x, &y, &z) != 5) continue;
    // The time as a decimal string, as SteamVR's own senders write it.
    json message = {{"ts", std::to_string(stamp)}, {"x", x}, {"y", y}, {"z", z}};
    if ((event == 301 || event == 302) && clicks) {
      message["type"] = "user_interaction_click_info";
      message["event"] = event;
    } else if (event == 1000 && looks) {
      message["type"] = "gaze_overlay_fixation";
    } else {
      continue;
    }
    if (!client.send(message)) {
      std::printf("Eye tracking: SteamVR's stopped taking the menu's clicks and looks\n");
      return 1;
    }
  }
  return 0;
}
