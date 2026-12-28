// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "local_relay.h"

#include "app_dirs.h"
#include "deovr_json.h"
#include "platform.h"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <string_view>

namespace relay {
namespace {

using namespace std::chrono_literals;
using Tools = RelayStatus::Tools;
constexpr auto kIdle = 60s;
constexpr auto kStartup = 10s;
constexpr auto kFetch = 10s;
constexpr auto kGrace = 1500ms;

struct Pipe {
  int ends[2] = {-1, -1};
  ~Pipe() {
    for (int fd : ends)
      if (fd >= 0) close(fd);
  }
  bool open(int parent) {
    if (pipe2(ends, O_CLOEXEC)) return false;
    for (int& fd : ends) {
      if (fd > STDERR_FILENO) continue;
      const int copy = fcntl(fd, F_DUPFD_CLOEXEC, 3);
      close(fd);
      if ((fd = copy) < 0) return false;
    }
    return fcntl(ends[parent], F_SETFL, O_NONBLOCK) == 0;
  }
};

// Undo only the bundle's launch.sh overrides, and leave Steam's overlay to the
// app. Steam's remaining runtime library path and the rest of the environment
// still belong to this process.
std::vector<char*> environment(std::string& path) {
  std::error_code ec;
  const auto binary = std::filesystem::read_symlink("/proc/self/exe", ec);
  const auto bundle = binary.parent_path().parent_path();
  const std::string library = "LD_LIBRARY_PATH=" + (bundle / "lib").string();
  const std::string fonts = "FONTCONFIG_FILE=" +
      (bundle / "share" / binary.filename() / "fonts/fonts.conf").string();
  std::vector<char*> env;
  for (char** p = environ; *p; ++p) {
    const std::string_view var = *p;
    if (var.substr(0, 11) == "LD_PRELOAD=") continue;
    if (!ec && (var == fonts || var == library)) continue;
    if (!ec && var.substr(0, library.size() + 1) == library + ":") {
      // Keep the variable's name; use a worker-owned copy of the tail.
      path = "LD_LIBRARY_PATH=" + std::string(var.substr(library.size() + 1));
      env.push_back(path.data());
    } else {
      env.push_back(*p);
    }
  }
  env.push_back(nullptr);
  return env;
}

bool hex(const std::string& s, size_t n) {
  return s.size() == n && s.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool run(char* args[], pid_t& pid, int& input, int& output) {
  Pipe in, out;
  if (!in.open(1) || !out.open(0)) return false;
  // Only this worker writes the pipe. A closed reader gives EPIPE here,
  // never a process-wide signal handler or a new signal mask in the child.
  sigset_t blocked, mask;
  sigemptyset(&blocked);
  sigaddset(&blocked, SIGPIPE);
  if (pthread_sigmask(SIG_BLOCK, &blocked, &mask)) return false;
  sigdelset(&mask, SIGPIPE);
  posix_spawn_file_actions_t files;
  posix_spawnattr_t attrs;
  if (posix_spawn_file_actions_init(&files)) return false;
  if (posix_spawnattr_init(&attrs)) {
    posix_spawn_file_actions_destroy(&files);
    return false;
  }
  const bool ok = !posix_spawn_file_actions_adddup2(&files, in.ends[0], STDIN_FILENO) &&
                  !posix_spawn_file_actions_adddup2(&files, out.ends[1], STDOUT_FILENO) &&
                  !posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0) &&
                  !posix_spawn_file_actions_addclosefrom_np(&files, 3) &&
                  !posix_spawnattr_setflags(&attrs, POSIX_SPAWN_SETSIGMASK) &&
                  !posix_spawnattr_setsigmask(&attrs, &mask);
  pid_t child;
  std::string path;
  const bool started = ok && !posix_spawn(&child, args[0], &files, &attrs, args, environment(path).data());
  posix_spawnattr_destroy(&attrs);
  posix_spawn_file_actions_destroy(&files);
  if (!started) return false;
  pid = child;
  input = std::exchange(in.ends[1], -1);
  output = std::exchange(out.ends[0], -1);
  return true;
}

}  // namespace

std::string relayIdentity(const std::filesystem::path& binary, const std::atomic<bool>& cancel) {
  char* args[] = {const_cast<char*>(binary.c_str()), const_cast<char*>("--version"), nullptr};
  pid_t pid;
  int input, output;
  if (cancel || !run(args, pid, input, output)) return {};
  close(input);
  const auto deadline = LocalRelay::Clock::now() + 5s;
  std::string line;
  int status = 0;
  bool exited = false;
  while (!cancel && LocalRelay::Clock::now() < deadline) {
    char buf[1024];
    const auto count = read(output, buf, sizeof buf);
    if (count > 0) line.append(buf, count);
    if (line.size() > sizeof buf || (count < 0 && errno != EAGAIN && errno != EINTR)) break;
    if (exited) {
      if (!count) {
        close(output);
        if (WIFEXITED(status) && !WEXITSTATUS(status) && !line.empty() &&
            line.find('\n') == line.size() - 1) return line;
        return {};
      }
    } else {
      const auto done = waitpid(pid, &status, WNOHANG);
      if (done < 0 && errno != EINTR) break;
      exited = done == pid;
    }
    if (!exited || count < 0) std::this_thread::sleep_for(10ms);
  }
  close(output);
  if (!exited) {
    kill(pid, SIGKILL);
    while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {}
  }
  return {};
}

LocalRelay::LocalRelay() {
  if (kStandaloneHeadset) state_ = State::Stopped;
}

bool LocalRelay::spawn() {
  const auto binary = install_.prepare();
  if (binary.empty()) return false;
  version_ = install_.status().installed;
  auto root = dataDir() / "local-relay";
  if (!root.is_absolute() || (mkdir(root.c_str(), 0700) && errno != EEXIST)) return false;
  struct stat info{};
  if (lstat(root.c_str(), &info) || !S_ISDIR(info.st_mode) || info.st_uid != geteuid() ||
      chmod(root.c_str(), 0700)) return false;
  char* args[] = {const_cast<char*>(binary.c_str()), const_cast<char*>("--root"),
                  const_cast<char*>(root.c_str()), const_cast<char*>("child"), nullptr};
  return run(args, pid_, input_, output_);
}

void LocalRelay::start() {
  if (state_ != State::Stopped && state_ != State::Failed) return;
  state_ = State::Starting;
  deadline_ = Clock::now() + kFetch;
  if (!install_.fetching()) launchChild();
}

void LocalRelay::launchChild() {
  if (!spawn()) state_ = State::Failed;
  deadline_ = Clock::now() + kStartup;
}

void LocalRelay::fill(RelayStatus& status) const {
  status.local = state_;
  status.install = install_.status();
  status.tools = tools_;
  status.progress = progress_;
}

bool LocalRelay::changed(const RelayStatus& status) const {
  return status.local != state_ || status.tools != tools_ || status.progress != progress_ ||
         !(status.install == install_.status());
}

bool LocalRelay::event(const std::string& line) {
  const auto j = deovr::parse(line, 6);
  if (!j.is_object()) return false;
  const auto type = deovr::text(j, "event");
  if (state_ == State::Starting) {
    const auto id = deovr::text(j, "id"), token = deovr::text(j, "token");
    if (type != "ready" || !j.contains("protocol") || !j["protocol"].is_number_unsigned() ||
        j["protocol"] != 1 || !hex(id, 32) || !hex(token, 64) || deovr::text(j, "version") != version_ ||
        !j.contains("port") || !j["port"].is_number_unsigned() || j["port"] < 1 || j["port"] > 65535)
      return false;
    launch_ = {id, token, j["port"].get<int>()};
    state_ = State::Ready;
    return true;
  }
  if (type == "setup") return sources_.event(j);
  if (type != "tools") return false;
  const auto state = deovr::text(j, "state");
  if (state == "checking") tools_ = Tools::Checking;
  else if (state == "installing") tools_ = Tools::Installing;
  else if (state == "ready") tools_ = Tools::Ready;
  else if (state == "failed") tools_ = Tools::Failed;
  else return false;
  progress_ = deovr::text(j, "message");
  return !progress_.empty() && progress_.find(launch_.token) == std::string::npos;
}

bool LocalRelay::drain() {
  // Bound both memory and work per wake, including a child flooding stdout.
  char bytes[4096];
  for (int i = 0; i < 4; ++i) {
    const auto count = read(output_, bytes, sizeof bytes);
    if (count < 0) return errno == EAGAIN || errno == EINTR;
    if (!count) return false;
    for (int j = 0; j < count; ++j) {
      if (bytes[j] == '\n') {
        if (!event(line_)) return false;
        line_.clear();
      } else if (line_.size() >= 65535) return false;
      else line_ += bytes[j];
    }
  }
  return true;
}

SourcesView LocalRelay::sources(const RelaySources::Visit& visit, bool locked,
                                std::optional<SourcesVisit::Submission> submission) {
  if (state_ != State::Ready && state_ != State::Idle) return {};
  if (!sources_.update(input_, visit, locked, std::move(submission))) fail();
  return sources_.view(visit);
}

void LocalRelay::retryTools() {
  if (tools_ != Tools::Failed) return;
  constexpr char retry[] = "{\"action\":\"retry_tools\"}\n";
  if (write(input_, retry, sizeof retry - 1) != sizeof retry - 1) {
    fail();
    return;
  }
  tools_ = Tools::Checking;
  progress_.clear();
}

bool LocalRelay::reaped() {
  if (pid_ < 0) return true;
  const auto result = waitpid(pid_, nullptr, WNOHANG);
  if (result > 0 || (result < 0 && errno == ECHILD)) pid_ = -1;
  return pid_ < 0;
}

void LocalRelay::stop(State result) {
  if (input_ >= 0) close(std::exchange(input_, -1));  // EOF requests shutdown
  if (output_ >= 0) close(std::exchange(output_, -1));
  launch_ = {};
  sources_ = {};
  line_.clear();
  progress_.clear();
  tools_ = Tools::Checking;
  deadline_ = Clock::now() + kGrace;
  result_ = result;
  state_ = reaped() ? result : State::Stopping;
}

void LocalRelay::fail() { stop(State::Failed); }

bool LocalRelay::remove() {
  if (state_ == State::Hidden || !install_.beginRemoval()) return false;
  stop(State::Stopped);
  return true;
}

LocalRelay::Clock::time_point LocalRelay::nextWake() const {
  if (state_ == State::Stopping) return Clock::now() + 20ms;
  const auto next = install_.busy() ? std::min(Clock::now() + 100ms, sources_.deadline()) : sources_.deadline();
  return state_ == State::Starting || state_ == State::Idle ? std::min(next, deadline_) : next;
}

void LocalRelay::update(Clock::time_point now, bool inUse) {
  if (state_ == State::Stopping) {
    if (reaped()) state_ = result_;
    else if (now >= deadline_) kill(pid_, SIGKILL);
    if (state_ == State::Stopping) return;
  }
  if (state_ == State::Stopped) install_.finishRemoval();
  if (state_ == State::Starting && pid_ < 0 && (!install_.fetching() || now >= deadline_)) launchChild();
  if (pid_ < 0) return;
  if (reaped() || (state_ == State::Starting && now >= deadline_) || !drain()) {
    fail();
    return;
  }
  inUse |= sources_.inUse() || tools_ == Tools::Installing;
  if (state_ == State::Ready && !inUse) {
    state_ = State::Idle;
    deadline_ = now + kIdle;
  } else if (state_ == State::Idle) {
    if (inUse) state_ = State::Ready;
    else if (now >= deadline_) stop(State::Stopped);
  }
}

LocalRelay::~LocalRelay() {
  if (pid_ < 0) {
    install_.finishRemoval();
    return;
  }
  // The link can shut down during an import. Give Relay time to acknowledge
  // close and finish the write before EOF, without waiting on a frame.
  const auto until = Clock::now() + kGrace;
  while (sources_.inUse() && Clock::now() < until) {
    if (!drain() || !sources_.update(input_, {}, false, {})) break;
    if (sources_.inUse()) std::this_thread::sleep_for(10ms);
  }
  if (state_ != State::Stopping) stop(State::Stopped);
  while (!reaped() && Clock::now() < deadline_) std::this_thread::sleep_for(10ms);
  if (pid_ >= 0) {
    kill(pid_, SIGKILL);
    while (waitpid(pid_, nullptr, 0) < 0 && errno == EINTR) {}
  }
  install_.finishRemoval();
}

}  // namespace relay
