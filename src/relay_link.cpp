// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_link.h"

#include "command_inbox.h"
#include "relay_info.h"
#include "relay_worker.h"
#include "menu_command.h"
#include "menu_view.h"
#include "platform.h"
#include "playback_session.h"
#include "strings.h"

#include <unistd.h>

#include <algorithm>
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

bool RelayAbout::available(const RelayStatus& status, const RelayLists& lists) const {
  return status.link == RelayStatus::Link::Connected && !pc.empty() && pc == status.selected &&
         onDevice == status.onDevice && lists.reading == RelayLists::Reading::Read &&
         lists.browse && lists.browse->source && !source.empty() && source == lists.browse->source->id;
}

bool RelayAbout::canVisitChannel(const RelayStatus& status, const RelayLists& lists) const {
  return hasChannel() && available(status, lists);
}

RelayLink::~RelayLink() { stop(true); }

void RelayLink::start(const Frame& frame) {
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
  shared->decodes = frame.decodes;
  shared->autoConnect = frame.enabled;
  shared->refuse = frame.refuse;
  shared->setup = frame.setup;
  shared->sponsorBlock = frame.sponsorBlock;
  shared->streamHeight = frame.streamHeight;
  std::thread worker([shared] {
    relay::runWorker(*shared);
    shared->finished = true;
  });
  run_ = Running{std::move(shared), std::move(worker)};
  std::printf("Relay: on\n");
}

void RelayLink::stop(bool exiting) {
  if (std::holds_alternative<Off>(run_)) return;
  if (Running* running = std::get_if<Running>(&run_)) {
    running->shared->quit = true;
    running->shared->wakeWorker();
    run_ = Stopping{std::move(*running)};
    shown_ = {};
    confirmStop_.reset();
    recovery_ = Recovery::None;
    resetPeer();
  }
  if (auto* stopping = std::get_if<Stopping>(&run_)) {
    if (!exiting && !stopping->last.shared->finished) return;
    stopping->last.worker.join();
  }
  run_ = Off{};
  std::printf("Relay: off\n");
}

void RelayLink::finishForcedSetup(bool keep) {
  if (!keep) return stop();
  if (auto* running = std::get_if<Running>(&run_)) {
    auto& shared = *running->shared;
    std::lock_guard lock(shared.mutex);
    shared.commitSetup = true;
    shared.wakeWorker();
  }
}

bool RelayLink::allowToggle(const MenuCommand& c, PlaybackSession& session) {
  if (!confirmDisable(c.option, session.status())) return false;
  if (c.option == 1) session.close();
  return true;
}

bool RelayLink::confirmDisable(int option, const PlaybackStatus& s) {
  auto confirmed = std::exchange(confirmStop_, {});
  if (option == 2) return false;
  auto* running = std::get_if<Running>(&run_);
  if (!running || !s.open || s.keyIssuer.empty()) return !option;
  std::lock_guard lock(running->shared->mutex);
  if (s.keyIssuer != running->shared->localIssuer) return !option;
  if (option == 1 && confirmed && *confirmed == s.key) return true;
  confirmStop_ = s.key;
  return false;
}

void RelayLink::closeExpired(PlaybackSession& session) {
  auto* running = std::get_if<Running>(&run_);
  if (running && running->shared->expired && expired(session.status())) session.close();
}

bool RelayLink::expired(const PlaybackStatus& s) {
  auto* running = std::get_if<Running>(&run_);
  if (!running || !running->shared->expired) return false;
  std::lock_guard lock(running->shared->mutex);
  running->shared->expired = false;
  const auto issuer = std::exchange(running->shared->expiredIssuer, {});
  if (!s.open || issuer.empty() || s.keyIssuer != issuer) return false;
  if (running->shared->removed) return true;
  lost_ = {s.keyIssuer, s.key};
  recovery_ = Recovery::Interrupted;
  return true;
}

// A restart is a new launch. Only the item's stable key crosses it,
// and only after the viewer asks to play that item again.
void RelayLink::recover() {
  if (recovery_ != Recovery::Requested || !shown_.onDevice ||
      shown_.link != RelayStatus::Link::Connected || !lists_.browse) return;
  if (issuer_ == lost_.issuer) {
    press(lost_.id);
    if (std::holds_alternative<LookingUp>(press_)) {
      recovery_ = Recovery::Opening;
      return;
    }
  }
  recovery_ = Recovery::None;
  said_ = strings().relay.gone;
}

void RelayLink::resetPeer() {
  if (recovery_ == Recovery::Opening) recovery_ = Recovery::Offered;
  told_ = {};
  seeking_ = false;
  opened_.reset();
  chat_.clear();
  pending_.reset();
  issuer_.clear();
  line_.reset();
  refusal_.reset();
  said_.clear();
  noticeShown_.clear();
  unplayableShown_.clear();
  lists_ = {};
  sources_.reset();
  summary_.reset();
  press_ = NotPressed{};
}

void RelayLink::fill(MenuView& view) const {
  view.relayStatus = shown_;
  view.relayStatus.confirmStop = confirmStop_.has_value();
  view.relayStatus.recover = recovery_ == Recovery::Offered;
  view.relayLists = &lists_;
  view.relaySources = sources_;
  view.relayStatus.summary = summary_;
  const LookingUp* looking = std::get_if<LookingUp>(&press_);
  const Answered* answered = std::get_if<Answered>(&press_);
  const Failed* failed = std::get_if<Failed>(&press_);
  view.relayPressed = looking ? looking->item : answered ? answered->item : failed ? failed->item : std::string();
  view.relayFailure = failed ? failed->why : std::string();
  view.relayOpened = pressesOpened_;
}

void RelayLink::sourceCommand(Shared& shared, const MenuCommand& c) {
  std::lock_guard lock(shared.mutex);
  auto& visit = shared.sources;
  if (c.type == MenuCommand::CloseRelaySources) {
    sources_.reset();
    visit.reset();
    return;
  }
  if (shared.refuse || shared.switching || !shown_.onDevice || !shared.status.onDevice ||
      shared.relayId.empty() || shared.relayId != shown_.selected || shared.selection != selection_) return;
  if (c.type == MenuCommand::OpenRelaySources) {
    if (visit) return;
    if (!c.path.empty()) {
      const auto& v = shared.lists.browse;
      const auto* item = v && v->grid ? v->grid->find(c.path) : nullptr;
      if (!item || !item->setup || v->to.kind != relay::Destination::Kind::Search ||
          !lists_.browse || lists_.browse->visit != v->visit || c.relayVisit != v->visit) return;
    }
    visit = std::make_shared<relay::SourcesVisit>();
    visit->item = c.path;
  } else {
    if (!visit && shared.summary && shared.summary->view == c.sourcePage)
      visit = std::move(shared.summary);
    if (!visit || !c.sourcePage || visit->view != c.sourcePage ||
        static_cast<size_t>(c.option) >= c.sourcePage->actions.size()) return;
    visit->submission = relay::SourcesVisit::Submission{c.sourcePage, static_cast<size_t>(c.option), c.path};
    visit->view = std::make_shared<relay::SourcesPage>();
  }
  sources_ = visit->view;
}

bool RelayLink::handle(const MenuCommand& c, const PlaybackSession& session) {
  Running* running = std::get_if<Running>(&run_);
  switch (c.type) {
    case MenuCommand::ToggleSponsorBlock:
      // Another open can arrive before the next frame hands over Settings.
      if (running && commandInRange(c)) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->sponsorBlock = !running->shared->sponsorBlock;
      }
      return false;  // PlaybackSession applies and saves the change
    case MenuCommand::OpenFile:
    case MenuCommand::PlayMovieTv:
    case MenuCommand::OpenFileAt:
    case MenuCommand::Open:
    case MenuCommand::CancelOpen:
    case MenuCommand::PreviousVideo:
    case MenuCommand::NextVideo:
    case MenuCommand::Stop:
      recovery_ = Recovery::None;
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
    case MenuCommand::EnterRelayCode:
      if (running && shown_.link == RelayStatus::Link::ShowingCode) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->entry = Shared::Entry{shown_.codeUntil, c.path};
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
    case MenuCommand::OpenRelaySources:
    case MenuCommand::SubmitRelaySource:
    case MenuCommand::CloseRelaySources:
      if (running) sourceCommand(*running->shared, c);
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
    case MenuCommand::CheckRelayRelease:
    case MenuCommand::InstallRelay:
    case MenuCommand::CancelRelayInstall:
      if (running && shown_.local != RelayStatus::Local::Hidden) {
        using Request = relay::RelayInstall::Request;
        auto& shared = *running->shared;
        std::lock_guard lock(shared.mutex);
        if (shared.refuse && !shared.setup) break;
        if (c.type == MenuCommand::CancelRelayInstall) shared.install = Request::Cancel;
        else if (shared.status.install == shown_.install)
          shared.install = c.type == MenuCommand::InstallRelay ? Request::Install : Request::Check;
      }
      break;
    case MenuCommand::VisitRelay:
    case MenuCommand::ChooseLocalRelay:
    case MenuCommand::RemoveLocalRelay:
    case MenuCommand::RetryRelayTools:
    case MenuCommand::RetryLocalSync:
    case MenuCommand::RecoverRelayItem:
      if (running) {
        using Action = Shared::LocalAction;
        auto& shared = *running->shared;
        std::lock_guard lock(shared.mutex);
        if (shared.refuse && (!shared.setup || c.type == MenuCommand::VisitRelay ||
                             c.type == MenuCommand::RecoverRelayItem)) break;
        if (c.type == MenuCommand::VisitRelay) {
          if (!shared.switching) shared.localAction = Action::Visit;
        } else if (c.type == MenuCommand::RetryRelayTools || c.type == MenuCommand::RetryLocalSync) {
          if (shared.selection == selection_ && !shared.switching && shown_.onDevice)
            shared.localAction = c.type == MenuCommand::RetryRelayTools ? Action::RetryTools : Action::RetrySync;
        } else if (c.type == MenuCommand::RemoveLocalRelay) {
          if (!shared.settingsShown || shared.switching || shared.selection != selection_ ||
              !(shared.status.install == shown_.install)) break;
          recovery_ = Recovery::None;
          shared.install.reset();
          shared.localAction = Action::Remove;
          shared.switching = true;
        } else if ((shown_.install.active() || (c.type == MenuCommand::ChooseLocalRelay &&
                    shown_.install.phase == RelayInstallStatus::Phase::Removed)) &&
                   shown_.local != RelayStatus::Local::Stopping) {
          if (c.type == MenuCommand::RecoverRelayItem) {
            if (recovery_ != Recovery::Offered) break;
            recovery_ = Recovery::Requested;
          }
          shared.chosen.reset();
          shared.localAction = Action::Choose;
          shared.switching = true;
        }
      }
      break;
    case MenuCommand::LockSources:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->forgetSearches = true;
      }
      break;
    case MenuCommand::PreferRelay:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        running->shared->prefer = c.path;
      }
      break;
    case MenuCommand::ChooseRelay:
      if (running) {
        std::lock_guard lock(running->shared->mutex);
        if (recovery_ == Recovery::Requested) recovery_ = Recovery::Offered;
        running->shared->localAction = Shared::LocalAction::None;
        running->shared->chosen = c.path;
        running->shared->switching = true;
      }
      break;
    case MenuCommand::OpenRelayItem:
      recovery_ = Recovery::None;
      if (running) press(c.path, c.relayVisit);
      break;
    case MenuCommand::BrowseRelay:
    case MenuCommand::SearchRelay:
      if (running && lists_.browse) {
        const bool fromInfo = c.type == MenuCommand::BrowseRelay && c.browse &&
                              c.browse->type == relay::BrowseAction::Type::PlayingCreator;
        if (fromInfo && (!c.browse->playing || c.browse->playing != session.relayAbout() ||
                         !c.browse->id.empty() || c.browse->visit != lists_.browse->visit)) break;
        auto& s = *running->shared;
        std::lock_guard lock(s.mutex);
        if (s.refuse || s.switching || s.selection != selection_ || s.relayId.empty() ||
            s.relayId != shown_.selected || !s.lists.browse || s.navigation.size() >= 32) break;
        if (fromInfo && (c.browse->visit != s.lists.browse->visit || c.browse->playing->pc != s.relayId ||
                         !c.browse->playing->canVisitChannel(s.status, s.lists))) break;
        if (c.type == MenuCommand::SearchRelay)
          s.navigation.push_back({relay::BrowseAction::Type::Search, lists_.browse->visit, c.path});
        else if (c.browse)
          s.navigation.push_back(*c.browse);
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

void RelayLink::press(const std::string& item, uint64_t visit) {
  const auto& v = lists_.browse;
  if (!v || (visit && v->visit != visit)) return;
  const auto* found = v->grid ? v->grid->find(item) : nullptr;
  if (found && (found->kind != relay::Card::Kind::Video || !v->source)) return;
  if (!found && recovery_ != Recovery::Requested) return;
  std::shared_ptr<RelayAbout> about;
  if (found)
    about = std::make_shared<RelayAbout>(RelayAbout{*found, shown_.selected, v->source->id,
                                                   v->source->name, shown_.onDevice, v->source->icon});
  Running& running = std::get<Running>(run_);
  std::lock_guard lock(running.shared->mutex);
  const auto& current = running.shared->lists.browse;
  if (running.shared->refuse || running.shared->relayId.empty() || running.shared->relayId != shown_.selected ||
      running.shared->switching || running.shared->selection != selection_ ||
      !current || current->visit != v->visit) return;
  if (found && (!current->grid || current->grid->find(item) != found)) return;
  ++presses_;
  if (about) {
    // Only the worker needs the lookup address. Keep it out of the snapshot.
    running.shared->press = Shared::Press{presses_, std::exchange(about->card.details, {}), {}, about->card.live};
  } else {
    running.shared->press = Shared::Press{presses_, {}, item};
  }
  press_ = LookingUp{presses_, item, std::move(about)};
  pending_.reset();  // an earlier one's video, waiting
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

void RelayLink::startChat() {
  Running* running = std::get_if<Running>(&run_);
  if (!running) return;
  std::lock_guard lock(running->shared->mutex);
  running->shared->chat = std::make_shared<Shared::Chat>(Shared::Chat{chat_, {}, {}});
  running->shared->wakeWorker();
}

void RelayLink::stopChat() {
  Running* running = std::get_if<Running>(&run_);
  if (!running) return;
  std::lock_guard lock(running->shared->mutex);
  running->shared->chat.reset();
  running->shared->wakeWorker();
}

void RelayLink::askPicture(const ChatPictureAsk& ask) {
  Running* running = std::get_if<Running>(&run_);
  if (!running) return;
  std::lock_guard lock(running->shared->mutex);
  if (!running->shared->chat) return;
  auto& pictures = running->shared->chat->pictures;
  const auto free = std::find(pictures.begin(), pictures.end(), std::nullopt);
  if (free == pictures.end()) return;
  *free = ask;
  running->shared->wakeWorker();
}

RelayLink::ChatNews RelayLink::takeChat() {
  Running* running = std::get_if<Running>(&run_);
  if (!running) return {};
  std::lock_guard lock(running->shared->mutex);
  const auto& chat = running->shared->chat;
  return chat ? std::exchange(chat->news, {}) : ChatNews{};
}

bool RelayLink::tell(const Frame& frame) {
  const PlaybackStatus& s = frame.status;
  static const std::string none;
  Report& r = told_;
  // reportPath can itself identify a Relay item. Don't forward it, its
  // title or a private URL to the next control peer, even during a switch.
  const bool foreign = s.keyIssuer.rfind(relay::kIssuerPrefix, 0) == 0 && s.keyIssuer != issuer_;
  const bool open = s.open && !foreign;
  // A refusal is told until another video opens; with nothing open, of the
  // video refused.
  const bool ours = s.open && opened_ && s.tag == opened_->request && s.asked == opened_->path;
  const bool echo = open && ours;
  bool changed = copy(r.path, open ? s.reportPath : none);
  changed |= copy(r.id, open && !issuer_.empty() && s.keyIssuer == issuer_ ? s.key : none);
  changed |= copy(r.title, open ? frame.title : refusal_ ? refusal_->title : none);
  copy(chat_, ours && opened_->chat ? s.key : none);  // through a reconnect too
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
  const bool wanted = frame.enabled || (frame.setup && frame.settingsShown);
  if (!wanted || std::holds_alternative<Stopping>(run_)) {
    stop();
    if (!wanted) return;
  }
  const StartFailed* failed = std::get_if<StartFailed>(&run_);
  if (std::holds_alternative<Off>(run_) || (failed && Clock::now() >= failed->againAt)) start(frame);
  Running* running = std::get_if<Running>(&run_);
  if (!running) return;
  Shared& shared = *running->shared;
  const PlaybackStatus& s = frame.status;
  const Clock::time_point now = Clock::now();

  // Another video opened: what was refused before isn't told any more.
  if (s.open && !wasOpen_) refusal_.reset();
  if (refusal_ && refusal_->reason == "locked" && !frame.refuse) refusal_.reset();
  wasOpen_ = s.open;

  bool changed = false;
  bool wake = false;
  std::deque<Event> events;
  {
    std::lock_guard lock(shared.mutex);
    if (shared.selection != selection_) {
      selection_ = shared.selection;
      resetPeer();
      changed = true;
      shownAt_ = {};
    }
    if (shared.settingsShown != frame.settingsShown) {
      shared.settingsShown = frame.settingsShown;
      wake = true;
    }
    const auto updates = relay::RelayInstall::policy(frame, shared.updates);
    wake |= shared.refuse != frame.refuse || shared.setup != frame.setup || shared.updates != updates;
    shared.updates = updates;
    shared.refuse = frame.refuse;
    shared.setup = frame.setup;
    shared.sponsorBlock = frame.sponsorBlock;
    shared.streamHeight = frame.streamHeight;
    if (shared.sources && (frame.refuse || (!frame.listsShown && !frame.settingsShown) || shared.switching)) {
      shared.sources.reset();
      wake = true;
    }
    sources_ = shared.sources ? shared.sources->view : nullptr;
    const bool summary = frame.settingsShown && !frame.refuse && !shared.switching && !shared.sources &&
                         shared.status.onDevice && shared.status.link == RelayStatus::Link::Connected;
    if (summary != static_cast<bool>(shared.summary)) {
      if (summary) shared.summary = std::make_shared<relay::SourcesVisit>();
      else shared.summary.reset();
      wake = true;
    }
    summary_ = shared.summary ? shared.summary->view : nullptr;
    if (!frame.settingsShown || !s.open || s.key != confirmStop_) confirmStop_.reset();
    const bool playing = s.open && !shared.localIssuer.empty() && s.keyIssuer == shared.localIssuer;
    const bool opening = pending_.has_value() || std::holds_alternative<LookingUp>(press_);
    if (playing != shared.localPlaying || opening != shared.opening) {
      shared.localPlaying = playing;
      shared.opening = opening;
      wake = true;
    }
    constexpr size_t prefix = sizeof(relay::kIssuerPrefix) - 1;
    if (shared.relayId.empty()) issuer_.clear();
    else if (issuer_.size() < prefix || issuer_.compare(prefix, std::string::npos, shared.relayId) != 0)
      issuer_ = relay::kIssuerPrefix + shared.relayId;
    changed |= tell(frame);
    if (opened_ && !opened_->category.empty() && s.video && s.asked == opened_->path &&
        s.keyIssuer == issuer_ && !issuer_.empty() && s.failure == PlaybackFailure::None) {
      shared.played = Shared::Played{opened_->source, std::exchange(opened_->category, {})};
      wake = true;
    }
    if (shared.listsShown != frame.listsShown) {
      shared.listsShown = frame.listsShown;
      wake = true;
    }
    if (shared.lists != lists_) lists_ = shared.lists;
    // The link down: a card's details won't come.
    if (shared.relayId.empty() && std::holds_alternative<LookingUp>(press_)) {
      press_ = NotPressed{};
      if (recovery_ == Recovery::Opening) recovery_ = Recovery::Offered;
    }
    if (const Failed* f = std::get_if<Failed>(&press_); f && now >= f->until) press_ = NotPressed{};
    if (changed) {
      shared.report = told_;
    } else {
      shared.report.position = told_.position;
      shared.report.behindLive = told_.behindLive;
    }
    shared.changed = shared.changed || changed;
    if (!shared.switching) events.swap(shared.events);
    if (shared.generation != shownGeneration_ &&
        (shared.status.link != shown_.link || shared.status.selected != shown_.selected ||
         shared.status.sync != shown_.sync || shared.status.sharing != shown_.sharing ||
          shared.status.saveFailed != shown_.saveFailed || shared.status.local != shown_.local ||
          shared.status.tools != shown_.tools || shared.status.install.phase != shown_.install.phase ||
         now >= shownAt_ + kShowEvery)) {
      shown_ = shared.status;
      shownGeneration_ = shared.generation;
      shownAt_ = now;
    }
    if (shared.switching) return;
  }
  if (wake || changed) shared.wakeWorker();
  if (recovery_ == Recovery::Interrupted && !frame.refuse) {
    recovery_ = Recovery::Offered;
    said_ = strings().relay.interrupted;
  }
  if (recovery_ == Recovery::Requested && (frame.refuse || !frame.listsShown ||
      shown_.local == RelayStatus::Local::Failed || shown_.local == RelayStatus::Local::Stopped))
    recovery_ = Recovery::Offered;
  if (!frame.refuse && frame.listsShown) recover();
  for (const Event& e : events) act(frame, e, inbox);
  if (pending_ && (frame.refuse || now >= nextOpen_)) {
    const auto* answered = std::get_if<Answered>(&press_);
    if (answered) {
      if (!frame.refuse) ++pressesOpened_;
    }
    if (frame.refuse) {
      std::printf("Relay: an open refused while setup or the app lock shows\n");
      refusal_ = Refusal{pending_->tag, pending_->title, "locked", {}, now};
    } else {
      nextOpen_ = now + kOpenGap;
      opened_ = Asked{pending_->tag, pending_->path};
      opened_->chat = pending_->chat;
      pending_->hardwareOnly = true;
      if (const auto& about = pending_->relayAbout) {
        opened_->source = about->source;
        opened_->category = about->card.category;
      }
      // The address can carry the pairing token, even after this link closes.
      pending_->reportPath = "relay:";
      if (pending_->key) pending_->reportPath += pending_->key->id;
      refusal_.reset();
      MenuCommand c;
      c.type = MenuCommand::Open;
      c.open = std::move(*pending_);
      inbox.post(std::move(c));
    }
    if (answered) press_ = NotPressed{};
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
    const auto about = o->press ? looking->about : nullptr;
    const std::string title = about ? about->card.title : std::string();
    const Answered answer = o->press ? Answered{looking->item} : Answered{};
    const bool recovering = recovery_ == Recovery::Opening;
    if (recovering) recovery_ = Recovery::None;
    press_ = NotPressed{};
    if (frame.refuse) {
      pending_.reset();
      refusal_ = Refusal{o->request, {}, "locked", {}, now};
      return;
    }
    if (const OpenRequest* request = std::get_if<OpenRequest>(&o->details)) {
      pending_ = *request;
      pending_->relayAbout = about;
      pending_->tag = o->request;
      if (pending_->title.empty()) pending_->title = title;
      if (o->press) press_ = answer;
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
      if (recovering) said_ = text;
      press_ = Failed{answer.item, std::move(text), now + kUnplayableShown};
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
