#include "button_jobs.h"

#include "controls.h"
#include "focus_settings.h"
#include "library.h"
#include "menu.h"
#include "playback_state.h"
#include "running_video.h"
#include "see_through.h"
#include "settings.h"
#include "sound.h"
#include "strings.h"
#include "video_player.h"

#include <algorithm>
#include <cstdio>
#include <vector>

namespace {

// The jobs that change a value while held (Zoom in and out, the viewpoint's
// and the flat screen's moves): a press steps it once, as its slider does;
// held past kHoldDelay, it goes on at the job's rate until let go.
constexpr double kHoldDelay = 0.4;  // seconds

// What such a job changes, which way and how fast (its units a second), and
// whether for the flat screen or surround video; value Count for any other
// job.
struct HeldJob {
  GestureValue value = GestureValue::Count;
  int direction = 0;
  double rate = 0;
  bool flat = false;
};

HeldJob heldJob(Job job) {
  switch (job) {
    case Job::ZoomIn: return {GestureValue::Zoom, 1, 40};
    case Job::ZoomOut: return {GestureValue::Zoom, -1, 40};
    // Half the radius in five seconds.
    case Job::ViewpointUp: return {GestureValue::ViewpointHeight, 1, 100};
    case Job::ViewpointDown: return {GestureValue::ViewpointHeight, -1, 100};
    case Job::ViewpointRight: return {GestureValue::ViewpointSideways, 1, 100};
    case Job::ViewpointLeft: return {GestureValue::ViewpointSideways, -1, 100};
    // A metre a second.
    case Job::ScreenUp: return {GestureValue::ScreenElevation, 1, 100, true};
    case Job::ScreenDown: return {GestureValue::ScreenElevation, -1, 100, true};
    default: return {};
  }
}

template <typename... Args>
std::string printed(const char* format, Args... args) {
  std::string text(std::max(std::snprintf(nullptr, 0, format, args...), 0), '\0');
  std::snprintf(text.data(), text.size() + 1, format, args...);
  return text;
}

}  // namespace

std::string ButtonJobs::seeThroughKey() const {
  const VideoRecord r = library.record(running.currentFile);
  return r.known() ? "#" + std::to_string(r.id) : running.currentFile;
}

JobAction ButtonJobs::press(Job job, int hand, const Context& context) {
  JobAction action;
  const auto say = [&](std::string text) { action.said = std::move(text); };
  const auto sayf = [&](const char* format, auto... args) { say(printed(format, args...)); };
  // A switch whose change doesn't show by itself: as it will be. Mute and
  // Passthrough change later (mpv's, and where the settings are).
  const auto switching = [&](const char* name, bool on) {
    sayf(strings().jobs.switched, name, on ? strings().on : strings().off);
  };
  const JobInfo& info = jobInfo(job);
  const JobStrings& said = strings().jobs;
  const bool photo = context.photo, passthroughAvailable = context.passthroughAvailable;
  const double now = context.now;
  MenuCommand& c = action.command;
  c = info.command;
  if (info.length != JobLength::None)
    c.value *= info.length == JobLength::Skip ? settings.skipSeconds : settings.bigSkipSeconds;
  if (pressHeld(job, hand, now, action)) return action;
  const PlaybackState& p = player.playback();
  switch (job) {
    case Job::PlayPause:
      // A photo's is the slideshow's: it stops one running.
      if (photo) {
        c = {};
        if (context.slideshow) c = {MenuCommand::SetSlideshow, 0.0};
        else say(said.notForPhotos);
      }
      break;
    case Job::PreviousChapter:
    case Job::NextChapter: chapterJob(job, p, action); break;
    case Job::AfterVideo:
      // As the strip's list, the next choice.
      c = {MenuCommand::SetAfterVideo, static_cast<double>((static_cast<int>(context.afterVideo) + 1) % 4)};
      break;
    case Job::VolumeUp:
    case Job::VolumeDown: {
      const int to = sound.stepped(job == Job::VolumeUp ? 1 : -1);
      c = {MenuCommand::SetVolume, static_cast<double>(to)};
      sayf(said.volume, to);
      break;
    }
    case Job::NextAudioTrack:
    case Job::Subtitles: trackJob(job, p, action); break;
    case Job::Mute: switching(said.sound, p.muted); break;
    case Job::Passthrough:
      if (!passthroughAvailable) {
        say(said.noRoom);
        c = {};
      } else {
        switching(said.passthrough, !running.video.passthrough);
      }
      break;
    case Job::PeekRoom:
      if (!context.alphaBlend) say(said.noRoom);
      break;
    case Job::SeeThrough: seeThroughJob(context, action); break;
    case Job::MatchRoom:
      // Where the menu shows its switch: where the room's light is read.
      if (!context.roomReadable) {
        say(said.notOnHeadset);
        c = {};
      } else if (!context.roomShown) {
        say(said.needsPassthrough);
      } else {
        switching(strings().colourBalance.matchRoom, !context.roomMatched);
      }
      break;
    case Job::ResetScreen:
      // As Video settings' Screen group: a flat screen's only.
      if (running.format.projection != Projection::Flat) {
        say(said.flatOnly);
        c = {};
      }
      break;
    case Job::RemoveBackground:
      // Where its switch shows: passthrough on, without the video's own mask.
      if (!passthroughAvailable)
        say(said.noRoom);
      else if (!running.video.passthrough)
        say(said.needsPassthrough);
      else if (packedMask(running.currentFile, running.video) && maskFormat(running.format))
        say(said.ownMask);
      else {
        c = {MenuCommand::ToggleGreenScreen};
        switching(strings().greenScreenOn, !running.video.greenScreen.on);
      }
      break;
    case Job::ResetPicture: say(said.pictureReset); break;
    case Job::StereoFocus:
    case Job::ShowFocusTarget: {
      const bool stereo = job == Job::StereoFocus;
      if (!stereo && !settings.focusPrefs.enabled) {  // its switch is greyed out
        say(said.needsFocus);
        break;
      }
      c = {MenuCommand::SetFocus,
           (stereo ? settings.focusPrefs.enabled : settings.focusPrefs.showTarget) ? 0.0 : 1.0};
      c.option = static_cast<int>(stereo ? FocusControl::Enabled : FocusControl::ShowTarget);
      break;
    }
    default: break;
  }
  return action;
}

bool ButtonJobs::pressHeld(Job job, int hand, double now, JobAction& action) {
  const HeldJob held = heldJob(job);
  if (held.value == GestureValue::Count) return false;
  if (held.flat != (running.format.projection == Projection::Flat)) {
    action.said = held.flat ? strings().jobs.flatOnly : strings().jobs.notForFlat;
  } else {
    hold = Hold{job, hand, now, now, running.currentFile};
    change(held.value, held.direction * gestureValueInfo(held.value).range.step);
    action.showRing = held.value;
  }
  return true;
}

void ButtonJobs::chapterJob(Job job, const PlaybackState& p, JobAction& action) const {
  if (player.loading()) return;
  const JobStrings& said = strings().jobs;
  if (p.chapters.empty()) {
    action.said = said.noChapters;
    return;
  }
  // Back: to the start of this chapter first, more than 5 s into it.
  const bool into = job == Job::PreviousChapter && p.chapter >= 0 &&
                    p.chapter < static_cast<int>(p.chapters.size()) &&
                    p.position - p.chapters[p.chapter].time > 5;
  const int to = p.chapter + (job == Job::NextChapter ? 1 : into ? 0 : -1);
  if (to >= 0 && to < static_cast<int>(p.chapters.size()))
    action.command = {MenuCommand::SeekTo, p.chapters[to].time};
  else
    action.said = to < 0 ? said.firstChapter : said.lastChapter;
}

void ButtonJobs::trackJob(Job job, const PlaybackState& p, JobAction& action) {
  if (player.loading()) return;  // the last file's tracks until it opens
  const char* type = job == Job::Subtitles ? "sub" : "audio";
  std::vector<const Track*> tracks;
  int chosen = -1;
  for (const Track& t : p.tracks)
    if (t.type == type) {
      if (t.selected) chosen = static_cast<int>(tracks.size());
      tracks.push_back(&t);
    }
  const Strings& words = strings();
  const JobStrings& said = words.jobs;
  MenuCommand& c = action.command;
  if (job == Job::NextAudioTrack) {
    if (tracks.size() > 1) {
      const Track& next = *tracks[(chosen + 1) % tracks.size()];
      c = {MenuCommand::SelectAudio, static_cast<double>(next.id)};
      action.said = printed(said.audioTrack, trackName(next, words).c_str());
    } else {
      action.said = said.noOtherAudio;
    }
  } else if (chosen >= 0) {
    lastSubtitle = tracks[chosen]->id;
    c = {MenuCommand::SelectSubtitle, 0};
    action.said = printed(said.switched, words.subtitles, words.off);
  } else if (!tracks.empty()) {
    const Track* on = tracks[0];
    for (const Track* t : tracks)
      if (t->id == lastSubtitle) on = t;
    c = {MenuCommand::SelectSubtitle, static_cast<double>(on->id)};
    action.said = printed(said.switched, words.subtitles, trackName(*on, words).c_str());
  } else {
    action.said = said.noSubtitles;
  }
}

void ButtonJobs::seeThroughJob(const Context& context, JobAction& action) const {
  // Solid, and back to the see-through it had.
  if (!context.alphaBlend) {
    action.said = strings().jobs.noRoom;
    return;
  }
  if (running.video.opacity < 100) {
    action.command = {MenuCommand::SetOpacity, 100.0};
  } else {
    // (stored before the library knew it: by where it is)
    auto last = lastSeeThrough.find(seeThroughKey());
    if (last == lastSeeThrough.end()) last = lastSeeThrough.find(running.currentFile);
    action.command = {MenuCommand::SetOpacity, last != lastSeeThrough.end() ? last->second : 50.0};
  }
  action.showOpacity = true;
}

std::string ButtonJobs::saidAfter(Job job, AfterVideo afterVideo) const {
  std::string said;
  const Strings& words = strings();
  const auto say = [&](const char* text) { said = text; };
  const auto switched = [&](const char* name, bool on) {
    said = printed(words.jobs.switched, name, on ? words.on : words.off);
  };
  switch (job) {
    case Job::AfterVideo: say(words.afterVideo.choices[static_cast<int>(afterVideo)]); break;
    case Job::Scripts: switched(words.scripts.group, settings.scripts.enabled); break;
    case Job::Motion: switched(words.focus.motion, settings.motionEmulation); break;
    case Job::ToneLook: switched(words.toneLook, settings.toneLook); break;
    case Job::TvGamma: switched(words.tvGamma, settings.tvGamma); break;
    case Job::StereoFocus: switched(words.focus.enabled, settings.focusPrefs.enabled); break;
    default: break;
  }
  return said;
}

void ButtonJobs::keepSeeThrough() {
  if (running.video.opacity < 100 && !running.currentFile.empty() &&
      (running.video.opacity != seeThroughSeen || running.currentFile != seeThroughFile))
    lastSeeThrough[seeThroughKey()] = running.video.opacity;
  seeThroughFile = running.currentFile;
  seeThroughSeen = running.video.opacity;
}

void ButtonJobs::change(GestureValue value, double by) {
  switch (value) {
    case GestureValue::Zoom: running.zoomBy(by); break;
    case GestureValue::ViewpointHeight:
    case GestureValue::ViewpointSideways:
      running.moveViewpoint(viewAxis(value), static_cast<float>(by / kViewpointUnits));
      break;
    case GestureValue::ScreenElevation: running.raiseScreen(static_cast<float>(by / 100)); break;
    default: break;
  }
}

void ButtonJobs::letGo(GestureValue value) {
  if (value == GestureValue::Zoom) running.zoomLetGo();
}

bool ButtonJobs::zoomHeld() const { return hold && heldJob(hold->job).value == GestureValue::Zoom; }

GestureValue ButtonJobs::holdJob(const JobInput& jobs, double now) {
  if (!hold) return GestureValue::Count;
  const GestureValue value = heldJob(hold->job).value;
  if (running.currentFile != hold->file) {
    hold.reset();  // stored as the video changed
    return GestureValue::Count;
  }
  // Held jobs for what is open: the flat screen or surround video.
  const bool flat = running.format.projection == Projection::Flat;
  const auto here = [flat](Job job) {
    const HeldJob held = heldJob(job);
    return held.value != GestureValue::Count && held.flat == flat;
  };
  // A job of these the other hand holds, if any.
  Job other = Job::None;
  for (int j = 0; j < kJobs && other == Job::None; ++j)
    if (here(static_cast<Job>(j)) && jobs.isHeld(static_cast<Job>(j), 1 - hold->hand))
      other = static_cast<Job>(j);
  const bool works = here(hold->job);
  if (works && !jobs.isHeld(hold->job, hold->hand) && other != Job::None) {
    // Let go while the other hand holds one too: it goes on with that.
    if (heldJob(other).value != value) letGo(value);
    hold->job = other;
    hold->hand = 1 - hold->hand;
    hold->at = now;
  } else if (!works || !jobs.isHeld(hold->job, hold->hand)) {
    letGo(value);
    hold.reset();
  } else if (now > hold->start + kHoldDelay) {
    const HeldJob held = heldJob(hold->job);
    const double from = std::max(hold->at, hold->start + kHoldDelay);
    change(value, held.direction * held.rate * (now - from));
    hold->at = now;
    return value;
  }
  return GestureValue::Count;
}
