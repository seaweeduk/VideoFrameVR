// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "script_player.h"

#include "funscript.h"
#include "intiface.h"
#include "platform.h"

#include <poll.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <future>
#include <mutex>
#include <optional>
#include <thread>
#include <variant>

namespace {

// A position that hasn't changed for this long is a video standing still.
// mpv reports one per video frame, so this is three frames of a 10 fps video.
constexpr double kStallSeconds = 0.3;
// The video's clock is where the last position says, adjusted a little by
// each new one; one further off than this is a seek.
constexpr double kSeekSeconds = 0.1;
constexpr int kConnectMs = 3000;      // a try to reach Intiface gives up after this
constexpr int kRetryMs = 5000;        // ... and the next one starts this much later
constexpr int kScanAgainMs = 15000;   // a scan the server ended is asked for again after this
// Commands are sent at least this far apart: no device takes them faster,
// and a Bluetooth one's queue would fall behind the video. Of actions closer
// together than this, the ones in between are left out. (The gap Intiface
// reports for a device isn't used: to this version of the protocol it says
// 100 ms for all of them.)
constexpr int kMinGapMs = 20;
// The first move after the video starts, resumes or jumps brings the device
// from wherever it is to the script: over at least this long for a whole
// stroke, less in proportion.
constexpr int kCatchUpMs = 200;
// From a place not known, a move with more than twice this left goes to where
// the script is this much later first: gently, as it may be a whole stroke away.
constexpr int kFirstMoveMs = 500;
constexpr int kHoldMs = 100;  // the move that stops the device where the video stopped

double steadySeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

std::string scriptAddress(const ScriptSettings& settings) {
  if (!settings.address.empty()) return settings.address;
  return kStandaloneHeadset ? "" : "localhost";
}

struct ScriptPlayer::Shared {
  std::mutex mutex;
  int wake = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);  // written to wake the worker
  bool quit = false;
  ScriptSettings settings;
  std::shared_ptr<const Funscript> script;  // the playing video's; null: none (or not read yet)
  uint64_t load = 0;                        // counts open(): a script read for an earlier one is dropped
  // The video's clock: while `playing`, it is at steadySeconds() + base.
  // `jump` counts every break in it (stops, starts and seeks), after which
  // the device is sent afresh.
  bool playing = false;
  double base = 0;
  uint64_t jump = 0;
  ScriptStatus status;
  std::promise<void> done;  // the worker has stopped the device and gone

  ~Shared() {
    if (wake >= 0) close(wake);
  }
  void wakeWorker() {
    const uint64_t one = 1;
    if (wake >= 0 && write(wake, &one, sizeof(one)) < 0) {
      // Full: it is waking already.
    }
  }
};

namespace {

int64_t nowMs() { return static_cast<int64_t>(steadySeconds() * 1000); }

// Where a script's 0..100 is along the device's stroke, 0..1.
double place(const ScriptSettings& settings, double pos) {
  return (settings.rangeLow + pos / 100.0 * (settings.rangeHigh - settings.rangeLow)) / 100.0;
}

// A move sent to the device: to where along the stroke, when, and how long
// it takes; from where, unless it set off from a place not known.
struct Move {
  std::optional<double> from;
  double to = 0, ms = 1;
  int64_t at = 0;

  // Where it has taken the device by `now`; none while one from a place not
  // known is on its way.
  std::optional<double> where(int64_t now) const {
    const double done = std::clamp((now - at) / ms, 0.0, 1.0);
    if (!from) return done < 1 ? std::nullopt : std::optional<double>(to);
    return *from + (to - *from) * done;
  }
  bool over(int64_t now) const { return now - at >= ms; }
};

// The way to Intiface: not tried at the address there is now (or there is
// none), connected, or tried in vain and to be tried again.
struct NotTried {};
struct Connected {
  std::string to;
  int64_t scanAt = 0, pingAt = 0;  // when a scan and a ping are due
};
struct Retrying {
  std::string to;
  int64_t at = 0;
};

// What the device follows: the script as it was at one break in the
// video's clock, with the settings then, and the action it is on its way
// from (-1: before the first).
struct Following {
  uint64_t jump = 0;
  const Funscript* script = nullptr;
  ScriptSettings settings;
  int action = -1;
};

// The worker thread: keeps the connection to Intiface and sends the device
// its moves.
struct Worker {
  // What the app wants, as one turn of the loop reads it.
  struct Wanted {
    ScriptSettings settings;
    std::shared_ptr<const Funscript> script;
    bool quit = false, playing = false;
    double base = 0;
    uint64_t jump = 0;
  };

  void run();
  Wanted read() const;
  bool connect(const std::string& address);
  void lost();
  bool connected() const { return std::holds_alternative<Connected>(connection); }
  ScriptStatus keepUp(const std::string& address, int64_t& wakeAt);
  void follow(const Wanted& wanted, int64_t& wakeAt);
  void send(const Wanted& wanted, double t, int at, bool fresh);
  void hold();
  void forget();
  bool publish(ScriptStatus status);
  void wait(int64_t wakeAt);

  ScriptPlayer::Shared& s;
  Intiface link;
  std::variant<NotTried, Connected, Retrying> connection;
  int devicesSeen = 0;  // Intiface::added() as of the last move
  // None: the device stands still, or is held where the video stopped.
  std::optional<Following> following;
  // The last move sent since the device appeared; none: it may be anywhere.
  std::optional<Move> lastMove;
};

void Worker::run() {
  for (;;) {
    const Wanted wanted = read();
    if (wanted.quit) {
      hold();
      break;
    }
    const std::string address = scriptAddress(wanted.settings);
    if (connect(address)) continue;  // the settings may have changed meanwhile
    int64_t wakeAt = INT64_MAX;
    const ScriptStatus status = keepUp(address, wakeAt);
    follow(wanted, wakeAt);
    // A command that couldn't be sent closed the connection.
    if (connected() && !link.connected()) {
      lost();
      continue;
    }
    if (!publish(status)) continue;
    wait(wakeAt);
  }
  link.close();
}

Worker::Wanted Worker::read() const {
  std::lock_guard lock(s.mutex);
  return {s.settings, s.script, s.quit, s.playing, s.base, s.jump};
}

// The connection: another address closes it, and none is tried again every
// few seconds. True if it was tried now.
bool Worker::connect(const std::string& address) {
  if (const Connected* c = std::get_if<Connected>(&connection); c && c->to != address) {
    hold();
    link.close();
    connection = NotTried{};
  }
  if (const Retrying* r = std::get_if<Retrying>(&connection); r && r->to != address)
    connection = NotTried{};
  if (connected() || address.empty()) return false;
  if (const Retrying* r = std::get_if<Retrying>(&connection); r && nowMs() < r->at) return false;
  if (std::holds_alternative<NotTried>(connection)) {
    std::lock_guard lock(s.mutex);
    s.status.link = ScriptLink::Connecting;
    s.status.device.clear();
    s.status.devices = 0;
  }
  if (link.connect(address, kConnectMs)) {
    std::printf("Intiface: connected\n");
    connection = Connected{address};
    following.reset();
  } else {
    connection = Retrying{address, nowMs() + kRetryMs};
  }
  return true;
}

// The connection closed by itself: tried again in a second.
void Worker::lost() {
  std::printf("Intiface: connection lost\n");
  if (const Connected* c = std::get_if<Connected>(&connection))
    connection = Retrying{c->to, nowMs() + 1000};
}

// What the connection needs meanwhile (a scan, a ping), and how far it has got.
ScriptStatus Worker::keepUp(const std::string& address, int64_t& wakeAt) {
  ScriptStatus status;
  const int64_t now = nowMs();
  Connected* c = std::get_if<Connected>(&connection);
  if (!c) {
    if (const Retrying* retrying = std::get_if<Retrying>(&connection)) {
      status.link = ScriptLink::NoServer;
      wakeAt = retrying->at;
    } else {
      status.link = address.empty() ? ScriptLink::NoAddress : ScriptLink::Connecting;
    }
    forget();
    return status;
  }
  // Bluetooth devices are only found while the server scans: it does
  // until one is there. Not before it has said which it has already.
  if (link.devices().empty()) {
    if (link.listed() && !link.scanning() && now >= c->scanAt) {
      link.scan(true);
      c->scanAt = now + kScanAgainMs;
    }
    if (link.listed() && !link.scanning()) wakeAt = std::min(wakeAt, c->scanAt);
  } else if (link.scanning()) {
    link.scan(false);
  }
  if (link.maxPingMs() > 0) {
    if (now >= c->pingAt) {
      link.ping();
      c->pingAt = now + std::max(1, link.maxPingMs() / 2);
    }
    wakeAt = std::min(wakeAt, c->pingAt);
  }
  status.link = !link.listed()            ? ScriptLink::Connecting
                : link.devices().empty() ? ScriptLink::NoDevice
                                         : ScriptLink::Ready;
  status.devices = static_cast<int>(link.devices().size());
  if (!link.devices().empty()) status.device = link.devices().front().name;
  // A device that has just appeared may be anywhere, and is sent to the
  // script at once, with the others.
  if (link.devices().empty() || link.added() != devicesSeen) {
    devicesSeen = link.added();
    forget();
  }
  return status;
}

// The script: at each action, the move to the next one.
void Worker::follow(const Wanted& wanted, int64_t& wakeAt) {
  if (!link.connected()) return;
  if (link.devices().empty() || !wanted.script || !wanted.playing) {
    hold();
    return;
  }
  const double t = (steadySeconds() + wanted.base) * 1000 + wanted.settings.offsetMs;
  const std::vector<Funscript::Action>& actions = wanted.script->actions;
  const int count = static_cast<int>(actions.size());
  const int at = wanted.script->actionAt(t);
  const bool fresh = !following || following->jump != wanted.jump ||
                     following->script != wanted.script.get() || following->settings != wanted.settings;
  // A move from a place not known may have gone only part of the way.
  const bool arrived = lastMove && !lastMove->from && lastMove->over(nowMs());
  const bool due = fresh || at > following->action || arrived;
  const int64_t soonest = lastMove ? lastMove->at + kMinGapMs : 0;
  if (due && nowMs() < soonest) {
    wakeAt = std::min(wakeAt, soonest);
    return;
  }
  if (due) send(wanted, t, at, fresh);
  if (const int next = following->action + 1; next < count)
    wakeAt = std::min(wakeAt, nowMs() + static_cast<int64_t>(std::ceil(std::max(
                                            0.0, actions[next].at - t))));
  if (!lastMove->from && !lastMove->over(nowMs()))
    wakeAt = std::min(wakeAt, lastMove->at + static_cast<int64_t>(std::ceil(lastMove->ms)));
}

// The move from action `at` (the video at `t`, ms) to the next. A long one
// from a place not known is sent in two parts (kFirstMoveMs): until the first
// is over the device can't be held.
void Worker::send(const Wanted& wanted, double t, int at, bool fresh) {
  const std::vector<Funscript::Action>& actions = wanted.script->actions;
  const int count = static_cast<int>(actions.size());
  // After the last action, its place: where the script ends, also
  // when the actions before it came too close together to send.
  const Funscript::Action& next = actions[std::min(at + 1, count - 1)];
  double pos = next.pos, left = next.at - t;
  const std::optional<double> here = lastMove ? lastMove->where(nowMs()) : std::nullopt;
  // While the script rests it is already there, not on its way until the rest ends.
  const bool resting = fresh && (at < 0 || actions[at].pos == next.pos);
  if (!here && !resting && left > 2 * kFirstMoveMs) {
    const Funscript::Action& last = actions[at];
    left = kFirstMoveMs;
    pos = last.pos + (next.pos - last.pos) * (t + left - last.at) / (next.at - last.at);
  }
  const double target = place(wanted.settings, pos);
  // A device not where the script has it takes its time to get there.
  const double catchUp = !fresh ? 0 : (here ? std::abs(target - *here) : 1.0) * kCatchUpMs;
  const double ms = std::max({resting ? 0.0 : left, catchUp, 1.0});
  // One already there (the script rests) isn't sent again.
  if (fresh || !lastMove || target != lastMove->to) {
    link.move(target, static_cast<int>(std::lround(ms)));
    lastMove = Move{here, target, ms, nowMs()};
  }
  following = Following{wanted.jump, wanted.script.get(), wanted.settings, at};
}

// Stops the device: a short move to where its last one has taken it.
// Whatever stopped the video (or the script, the connection's address,
// the app), the device doesn't finish a stroke the video didn't. Except
// one from an unknown place: sent where it is guessed to be, it would
// hurry there, and send() keeps those short. (Intiface's StopDeviceCmd
// doesn't stop a stroke.)
void Worker::hold() {
  if (following && lastMove && lastMove->from && !lastMove->over(nowMs()) && link.connected() &&
      !link.devices().empty()) {
    const double here = *lastMove->where(nowMs());
    link.move(here, kHoldMs);
    lastMove = Move{here, here, kHoldMs, nowMs()};
  }
  following.reset();
}

// The device may be anywhere: it is new, or the connection closed.
void Worker::forget() {
  following.reset();
  lastMove.reset();
}

// False if the app has quit meanwhile.
bool Worker::publish(ScriptStatus status) {
  std::lock_guard lock(s.mutex);
  if (s.quit) return false;
  status.script = s.script != nullptr;
  s.status = status;
  return true;
}

// Until `wakeAt` (steady ms), the app's next change, or a message from Intiface.
void Worker::wait(int64_t wakeAt) {
  pollfd waits[2] = {{s.wake, POLLIN, 0}, {link.fd(), POLLIN, 0}};
  const int64_t wait = wakeAt == INT64_MAX ? -1 : std::max<int64_t>(0, wakeAt - nowMs());
  poll(waits, link.connected() ? 2 : 1, static_cast<int>(std::min<int64_t>(wait, 60000)));
  if (waits[0].revents) {
    uint64_t count;
    while (::read(s.wake, &count, sizeof(count)) > 0) {
    }
  }
  if (link.connected() && waits[1].revents && !link.receive()) lost();
}

void run(std::shared_ptr<ScriptPlayer::Shared> shared) {
  Worker{*shared}.run();
  shared->done.set_value();
}

}  // namespace

ScriptPlayer::~ScriptPlayer() { stop(true); }

void ScriptPlayer::configure(const ScriptSettings& settings) {
  const bool was = settings_.enabled;
  settings_ = settings;
  if (was && !settings.enabled) stop(false);
  if (!settings.enabled) return;
  if (!was) {
    start();
    return;
  }
  std::lock_guard lock(shared_->mutex);
  if (shared_->settings == settings) return;
  shared_->settings = settings;
  shared_->wakeWorker();
}

void ScriptPlayer::start() {
  shared_ = std::make_shared<Shared>();
  shared_->settings = settings_;
  shared_->status.link = ScriptLink::Connecting;
  playing_ = false;
  seen_.reset();
  std::thread(run, shared_).detach();
  load();
}

// The worker is told to go and left to: it may be waiting on a connection
// for seconds. `wait`: but for the moment it takes to stop the device.
void ScriptPlayer::stop(bool wait) {
  if (!shared_) return;
  std::future<void> done = shared_->done.get_future();
  {
    std::lock_guard lock(shared_->mutex);
    shared_->quit = true;
    shared_->wakeWorker();
  }
  if (wait) done.wait_for(std::chrono::milliseconds(250));
  shared_.reset();
}

void ScriptPlayer::open(const std::string& location) {
  location_ = location;
  if (shared_) load();
}

// Reads the playing video's script on a thread of its own: its server may
// take seconds to answer, and the worker keeps time meanwhile.
void ScriptPlayer::load() {
  uint64_t mine;
  // The last video's clock isn't this one's: it starts when this one moves.
  playing_ = false;
  {
    std::lock_guard lock(shared_->mutex);
    mine = ++shared_->load;
    shared_->script.reset();
    shared_->status.script = false;
    shared_->playing = false;
    shared_->wakeWorker();
  }
  if (location_.empty()) return;
  std::thread([shared = shared_, location = location_, mine] {
    auto script = std::make_shared<Funscript>();
    if (!parseFunscript(readFunscript(location), *script)) return;
    std::lock_guard lock(shared->mutex);
    if (shared->quit || shared->load != mine) return;
    std::printf("Script: %zu actions\n", script->actions.size());
    shared->script = std::move(script);
    shared->status.script = true;
    shared->wakeWorker();
  }).detach();
}

void ScriptPlayer::sync(double seconds, bool playing) {
  if (!shared_) return;
  const double now = steadySeconds();
  if (!seen_ || seconds != seen_->seconds) {
    seen_ = Seen{seconds, now};
  } else if (!playing_ && !playing) {
    return;
  }
  const bool moving = playing && now - seen_->since < kStallSeconds;
  const double base = seconds - now;
  if (moving == playing_) {
    if (!moving || seen_->since != now) return;
    // Each new position corrects the clock a little: readily forward (a
    // late one only looks behind), slowly back.
    const double off = base - base_;
    const bool seek = std::abs(off) > kSeekSeconds;
    base_ = seek ? base : base_ + off * (off > 0 ? 0.5 : 0.02);
    std::lock_guard lock(shared_->mutex);
    shared_->base = base_;
    if (seek) {
      ++shared_->jump;
      shared_->wakeWorker();
    }
    return;
  }
  playing_ = moving;
  base_ = base;
  std::lock_guard lock(shared_->mutex);
  shared_->playing = moving;
  shared_->base = base;
  ++shared_->jump;
  shared_->wakeWorker();
}

ScriptStatus ScriptPlayer::status() const {
  if (!shared_) return {};
  std::lock_guard lock(shared_->mutex);
  return shared_->status;
}
