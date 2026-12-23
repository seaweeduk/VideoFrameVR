#include "relay_link.h"

#include "command_inbox.h"
#include "relay_worker.h"
#include "menu_command.h"
#include "menu_view.h"
#include "platform.h"
#include "playback_session.h"
#include "strings.h"

#include <unistd.h>

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace {

using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;
using std::chrono::seconds;

constexpr auto kRetry = milliseconds(3000);     // a worker that couldn't start, tried again
constexpr auto kOpenGap = milliseconds(1000);   // between two opens, as the DeoVR remote's
constexpr auto kShowEvery = milliseconds(250);  // throttle discovery updates
constexpr auto kUnplayableShown = seconds(20);  // why a video can't play, with nothing else open
constexpr auto kLineKept = std::chrono::minutes(5);  // a line for a video that never opens

std::string deviceName() {
  if (kStandaloneHeadset) return "Steam Frame";
  char name[256] = {};
  if (gethostname(name, sizeof(name) - 1) != 0 || !name[0]) return "VideoFrameVR";
  return name;
}

}  // namespace

RelayLink::~RelayLink() { stop(); }

void RelayLink::start(const Decodes& decodes) {
  auto shared = std::make_shared<Shared>();
  selection_ = 0;
  shown_ = {};
  shown_.link = RelayStatus::Link::Looking;
  shownGeneration_ = 0;
  shownAt_ = {};
  if (shared->wake < 0) {
    if (!startFailSaid_)
      std::printf("Relay: can't start (%s); trying again every few seconds\n", std::strerror(errno));
    startFailSaid_ = true;
    run_ = StartFailed{Clock::now() + kRetry};
    return;
  }
  startFailSaid_ = false;
  shared->deviceName = deviceName();
  shared->decodes = decodes;
  std::thread worker([shared] { relay::runWorker(*shared); });
  run_ = Running{std::move(shared), std::move(worker)};
  std::printf("Relay: on\n");
}

void RelayLink::stop() {
  if (std::holds_alternative<Off>(run_)) return;
  if (Running* running = std::get_if<Running>(&run_)) {
    running->shared->quit = true;
    running->shared->wakeWorker();
    running->worker.join();
  }
  run_ = Off{};
  shown_ = {};
  resetPeer();
  std::printf("Relay: off\n");
}

void RelayLink::resetPeer() {
  told_ = {};
  seeking_ = false;
  opened_.reset();
  pending_.reset();
  issuer_.clear();
  line_.reset();
  refusal_.reset();
  said_.clear();
  noticeShown_.clear();
  unplayableShown_.clear();
  lists_ = {};
  press_ = NotPressed{};
}

void RelayLink::fill(MenuView& view) const {
  view.relayStatus = shown_;
  view.relayLists = &lists_;
  const LookingUp* looking = std::get_if<LookingUp>(&press_);
  const Answered* answered = std::get_if<Answered>(&press_);
  const Failed* failed = std::get_if<Failed>(&press_);
  view.relayPressed = looking ? looking->item : answered ? answered->item : failed ? failed->item : std::string();
  view.relayFailure = failed ? failed->why : std::string();
  view.relayOpened = pressesOpened_;
}

bool RelayLink::handle(const MenuCommand& c) {
  Running* running = std::get_if<Running>(&run_);
  switch (c.type) {
    case MenuCommand::OpenFile:
    case MenuCommand::OpenFileAt:
    case MenuCommand::Open:
    case MenuCommand::PreviousVideo:
    case MenuCommand::NextVideo:
    case MenuCommand::Stop:
      // A newer choice supersedes a card, even in the gap before its
      // answer can open. A PC send has no press and keeps its own turn.
      if (std::holds_alternative<Answered>(press_)) pending_.reset();
      if (running && std::holds_alternative<LookingUp>(press_)) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->press.reset();
      }
      press_ = NotPressed{};
      return false;
    case MenuCommand::ForgetRelay:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->forget = c.path.empty() ? shown_.selected : c.path;
        running->shared->switching = true;
      }
      break;
    case MenuCommand::PairRelayAgain:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->tryAgain = shown_.selected;
      }
      break;
    case MenuCommand::RetryRelaySave:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->retrySave = true;
      }
      break;
    case MenuCommand::SetRelaySharing:
      if (running && shown_.link == RelayStatus::Link::Connected && shown_.selected == c.path) {
        auto& shared = *running->shared;
        std::lock_guard lock(shared.mutex);
        if (!shared.switching && shared.relayId == c.path && shared.selection == selection_ &&
            (c.value == 0 || (shared.status.sync == shown_.sync && !shared.refuse)))
          shared.sharing = Shared::Sharing{c.path, c.value == 1};
      }
      break;
    case MenuCommand::ChooseRelay:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->chosen = c.path;
        running->shared->switching = true;
      }
      break;
    case MenuCommand::OpenRelayItem:
      if (running) press(c.path);
      break;
    case MenuCommand::SearchRelay:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        if (!running->shared->relayId.empty() && running->shared->relayId == shown_.selected &&
            !running->shared->chosen && running->shared->forget != shown_.selected)
          running->shared->search = c.path;
      }
      break;
    default:
      return false;
  }
  if (running) running->shared->wakeWorker();
  return true;
}

namespace {

// A text copied only when it changed; whether it did.
bool copy(std::string& to, const std::string& from) {
  if (to == from) return false;
  to = from;
  return true;
}

}  // namespace

void RelayLink::press(const std::string& item) {
  const deovr::Item* found = nullptr;
  if (lists_.lists)
    for (const deovr::List& list : lists_.lists->lists)
      for (const deovr::Item& i : list.items)
        if (!found && i.id == item) found = &i;
  if (!found) return;  // gone from the lists since they were shown
  Running& running = std::get<Running>(run_);
  std::lock_guard lock(running.shared->mutex);
  if (running.shared->relayId.empty() || running.shared->relayId != shown_.selected ||
      running.shared->chosen || running.shared->forget == shown_.selected) return;
  press_ = LookingUp{++presses_, item, found->title};
  pending_.reset();  // an earlier one's video, waiting
  running.shared->press = Shared::Press{presses_, found->details, found->own};
}

bool RelayLink::isYouTube(const VideoKey& key) {
  constexpr char prefix[] = "youtube.";
  constexpr size_t start = sizeof(prefix) - 1;
  constexpr char alphabet[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-";
  return key.issuer.rfind(relay::kIssuerPrefix, 0) == 0 && key.id.rfind(prefix, 0) == 0 &&
         key.id.size() == start + 11 && key.id.find_first_not_of(alphabet, start) == std::string::npos;
}

std::optional<std::future<std::shared_ptr<const StreamQualities>>> RelayLink::refresh(const VideoKey& key) {
  Running* running = std::get_if<Running>(&run_);
  if (!running || !isYouTube(key)) return {};
  Shared& shared = *running->shared;
  std::lock_guard lock(shared.mutex);
  if (shared.relayId.empty() || key.issuer != relay::kIssuerPrefix + shared.relayId) return {};
  auto& request = shared.refresh.emplace();
  request.item = key.id;
  shared.wakeWorker();
  return request.reply.get_future();
}

bool RelayLink::tell(const Frame& frame) {
  const PlaybackStatus& s = frame.status;
  static const std::string none;
  Report& r = told_;
  const bool open = s.open;
  // A refusal is told until another video opens; with nothing open, of the
  // video refused.
  const bool echo = open && opened_ && s.tag == opened_->request && s.asked == opened_->path;
  bool changed = copy(r.path, open ? s.reportPath : none);
  changed |= copy(r.id, open && !issuer_.empty() && s.keyIssuer == issuer_ ? s.key : none);
  changed |= copy(r.title, open ? frame.title : refusal_ ? refusal_->title : none);
  changed |= copy(r.request, echo ? opened_->request : refusal_ && !open ? refusal_->request : none);
  const char* reason = refusal_ ? refusal_->reason.c_str()
                       : open && s.failure != PlaybackFailure::None ? failureCode(s.failure)
                                                                    : "";
  if (r.reason != reason) {
    r.reason = reason;
    changed = true;
  }
  const auto finite = [](double v) { return std::isfinite(v) ? std::max(0.0, v) : 0.0; };
  const bool ended = s.video && s.ended;
  const double duration = s.video ? finite(s.duration) : 0;
  const double position = !s.video ? 0 : ended && duration > 0 ? duration : finite(s.position);
  const int state = ended ? 2 : s.video && s.playing ? 0 : 1;
  // Told at once: another video, a pause, play, the end, a seek landing, a
  // move while paused or a jump while playing, and every change of state.
  changed |= r.open != open || r.playerState != state || r.duration != duration || r.live != s.live ||
             r.atLive != s.atLive || r.loading != s.loading || r.buffering != s.buffering ||
             (seeking_ && !s.seeking) || (state != 0 && position != r.position) ||
             std::abs(position - r.position) > 1;
  r.open = open;
  r.playerState = state;
  r.duration = duration;
  r.position = position;
  r.live = s.live;
  r.atLive = s.atLive;
  r.behindLive = s.behindLive;
  r.loading = s.loading;
  r.buffering = s.buffering;
  seeking_ = s.seeking;
  return changed;
}

void RelayLink::update(const Frame& frame, CommandInbox& inbox) {
  if (!frame.enabled) {
    stop();
    return;
  }
  const StartFailed* failed = std::get_if<StartFailed>(&run_);
  if (std::holds_alternative<Off>(run_) || (failed && Clock::now() >= failed->againAt)) start(frame.decodes);
  Running* running = std::get_if<Running>(&run_);
  if (!running) return;
  Shared& shared = *running->shared;
  const PlaybackStatus& s = frame.status;
  const Clock::time_point now = Clock::now();

  // Another video opened: what was refused before isn't told any more.
  if (s.open && !wasOpen_) refusal_.reset();
  if (refusal_ && refusal_->reason == "locked" && !frame.refuse) refusal_.reset();
  wasOpen_ = s.open;

  bool changed = tell(frame);
  bool wake = false;
  std::deque<Event> events;
  {
    std::lock_guard lock(shared.mutex);
    if (shared.selection != selection_) {
      selection_ = shared.selection;
      resetPeer();
      tell(frame);
      changed = true;
      shownAt_ = {};
    }
    if (shared.settingsShown != frame.settingsShown) {
      shared.settingsShown = frame.settingsShown;
      wake = true;
    }
    shared.refuse = frame.refuse;
    if (shared.listsShown != frame.listsShown) {
      shared.listsShown = frame.listsShown;
      wake = true;
    }
    if (shared.lists != lists_) lists_ = shared.lists;
    // The link down: a card's details won't come.
    if (shared.relayId.empty() && std::holds_alternative<LookingUp>(press_)) press_ = NotPressed{};
    if (const Failed* f = std::get_if<Failed>(&press_); f && now >= f->until) press_ = NotPressed{};
    if (changed) {
      shared.report = told_;
    } else {
      shared.report.position = told_.position;
      shared.report.behindLive = told_.behindLive;
    }
    shared.changed = shared.changed || changed;
    if (!shared.switching) events.swap(shared.events);
    constexpr size_t prefix = sizeof(relay::kIssuerPrefix) - 1;
    if (shared.relayId.empty()) issuer_.clear();
    else if (issuer_.size() < prefix || issuer_.compare(prefix, std::string::npos, shared.relayId) != 0)
      issuer_ = relay::kIssuerPrefix + shared.relayId;
    if (shared.generation != shownGeneration_ &&
        (shared.status.link != shown_.link || shared.status.selected != shown_.selected ||
         shared.status.sync != shown_.sync || shared.status.sharing != shown_.sharing ||
         shared.status.saveFailed != shown_.saveFailed ||
         now >= shownAt_ + kShowEvery)) {
      shown_ = shared.status;
      shownGeneration_ = shared.generation;
      shownAt_ = now;
    }
    if (shared.switching) return;
  }
  if (wake || changed) shared.wakeWorker();
  for (const Event& e : events) act(frame, e, inbox);
  if (pending_ && now >= nextOpen_) {
    if (std::holds_alternative<Answered>(press_)) {
      if (!frame.refuse) ++pressesOpened_;
      press_ = NotPressed{};
    }
    if (frame.refuse) {
      std::printf("Relay: an open refused while setup or the app lock shows\n");
      refusal_ = Refusal{pending_->tag, pending_->title, "locked", {}, now};
    } else {
      nextOpen_ = now + kOpenGap;
      opened_ = Asked{pending_->tag, pending_->path};
      pending_->hardwareOnly = true;
      // The address can carry the pairing token, even after this link closes.
      pending_->reportPath = "relay:";
      if (pending_->key) pending_->reportPath += pending_->key->id;
      refusal_.reset();
      MenuCommand c;
      c.type = MenuCommand::Open;
      c.open = std::move(*pending_);
      inbox.post(std::move(c));
    }
    pending_.reset();
  }
  follow(frame, now);
}

void RelayLink::act(const Frame& frame, const Event& event, CommandInbox& inbox) {
  const PlaybackStatus& s = frame.status;
  const Clock::time_point now = Clock::now();
  if (const Opened* o = std::get_if<Opened>(&event)) {
    // A card's answer after another was pressed (or Relay opened
    // something meanwhile): dropped. Relay's open replaces a press.
    const LookingUp* looking = std::get_if<LookingUp>(&press_);
    if (o->press && (!looking || looking->number != o->press)) return;
    const std::string title = looking && o->press ? looking->title : std::string();
    const std::string item = looking && o->press ? looking->item : std::string();
    press_ = NotPressed{};
    if (const OpenRequest* request = std::get_if<OpenRequest>(&o->details)) {
      pending_ = *request;
      pending_->tag = o->request;
      if (pending_->title.empty()) pending_->title = title;
      if (o->press) press_ = Answered{item};
      return;
    }
    const deovr::Unplayable& u = std::get<deovr::Unplayable>(o->details);
    const std::string& named = u.title.empty() ? title : u.title;
    if (u.reason == "locked") {
      std::printf("Relay: an open refused while setup or the app lock shows\n");
      refusal_ = Refusal{o->request, named, u.reason, {}, now};
      return;
    }
    // Why, in Relay's words if it gave them: in place of what
    // played, as an open that fails; for a card, on the card, what plays
    // going on.
    std::printf("Relay: the video can't be played (%s)\n", u.reason.c_str());
    pending_.reset();
    std::string text = u.message;
    if (text.empty())
      text = loadingNoticeText(u.reason == "unreachable" ? LoadingNotice::Unreachable
                               : u.reason == "refused"   ? LoadingNotice::Refused
                                                         : LoadingNotice::PlaybackFailed);
    if (o->press) {
      press_ = Failed{item, std::move(text), now + kUnplayableShown};
      return;
    }
    if (s.open) inbox.post({MenuCommand::Stop});
    refusal_ = Refusal{o->request, named, u.reason, std::move(text), now + kUnplayableShown};
    opened_.reset();
    return;
  }
  if (const Control* c = std::get_if<Control>(&event)) {
    if (frame.refuse) {
      std::printf("Relay: a control refused while setup or the app lock shows\n");
      refusal_ = Refusal{{}, {}, "locked", {}, now};
      return;
    }
    if (c->stop) {
      if (s.open) inbox.post({MenuCommand::Stop});
      return;
    }
    if (c->live && s.live) inbox.post({MenuCommand::GoToLive});
    // As the seek bar lands: exactly for a short jump, on the keyframe
    // before for a long one.
    if (c->time && s.video) inbox.post({MenuCommand::SeekTo, *c->time, {}, 1});
    if (c->paused && s.video) inbox.post({MenuCommand::SetPaused, *c->paused ? 1.0 : 0.0});
    return;
  }
  if (const Notice* n = std::get_if<Notice>(&event)) {
    if (n->text.empty()) {
      if (line_ && line_->id == n->id) line_.reset();
      return;
    }
    Line line{n->id, n->text, std::nullopt, now, false, false};
    if (n->seconds)
      line.until = now + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(*n->seconds));
    line_ = std::move(line);
    return;
  }
  if (std::holds_alternative<PairAgain>(event)) {
    const RelayStrings& t = strings().relay;
    char text[512];
    std::snprintf(text, sizeof text, t.pairAgain, t.name);
    said_ = text;
  }
}

void RelayLink::follow(const Frame& frame, Clock::time_point now) {
  const PlaybackStatus& s = frame.status;
  noticeShown_.clear();
  if (line_) {
    const bool applies = s.open && !issuer_.empty() && s.keyIssuer == issuer_ && s.key == line_->id;
    const bool waits = s.loading || s.buffering;
    if (line_->until ? now >= *line_->until : !line_->applied && now - line_->arrived >= kLineKept) line_.reset();
    else if (line_->applied && !applies) line_.reset();                   // another video
    else if (line_->shown && applies && !waits && s.moving) line_.reset();  // the picture moves again
    if (line_ && applies) {
      line_->applied = true;
      if (waits) {
        line_->shown = true;
        noticeShown_ = line_->text;
      }
    }
  }
  unplayableShown_.clear();
  if (refusal_ && !refusal_->text.empty() && !s.open && now < refusal_->shownUntil)
    unplayableShown_ = refusal_->text;
}
