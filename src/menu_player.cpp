// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"
#include "menu_player_tools.h"
#include "menu_style.h"

#include "menu_stash.h"
#include "platform.h"
#include "skip_prompt.h"
#include "sponsorblock.h"

#include <pango/pangocairo.h>

#include <ctime>
#include <random>

// The playback strip stays put while the menu is open. Below the tabs
// and timeline sit the tools (menu_player_tools.cpp) and transport.

namespace {

// The battery turns red below kBatteryLow while not charging.
std::string percentText(const BatteryLevel& battery) { return std::to_string(battery.percent) + " %"; }
constexpr int kBatteryLow = 20;

std::string softwareReason(const MenuView& view, const Strings& t) {
  const auto& codec = view.playback.videoCodec;
  const bool supported = codec == "h264" || codec == "hevc" || (codec == "av1" && view.hardwareAv1);
  if (!kStandaloneHeadset || supported) return t.softwareDecoding.unavailable;
  char reason[256];
  std::snprintf(reason, sizeof(reason), t.softwareDecoding.noHardware, stripCodec(codec).c_str());
  return reason;
}

// A provider announces only an output that has shown a picture. Keep it
// visible during negotiation, and drop the codec and rate first if tight.
std::vector<std::string> summaries(const MenuView& view) {
  const auto& p = view.playback;
  std::string size, codec, rate;
  if (view.stream) {
    if (!view.stream->playing) return {};
    size = streamOutputText(*view.stream->playing);
  } else if (view.videoWidth > 0) {
    size = std::to_string(view.videoWidth) + " × " + std::to_string(view.videoHeight);
  }
  if (!p.videoCodec.empty() && !view.photo)
    codec = stripCodec(p.videoCodec) + (p.pixelFormat.find("10") != std::string::npos ? " 10-bit" : "");
  if (p.fps > 0 && !view.photo) {
    char fps[32];
    std::snprintf(fps, sizeof(fps), "%.3g fps", p.fps);
    rate = fps;
  }
  auto pair = [](const std::string& a, const std::string& b) {
    return a.empty() ? b : b.empty() ? a : a + " · " + b;
  };
  return {pair(pair(size, codec), rate), pair(size, rate), view.stream ? size : rate};
}

double markX(double t, double duration) {
  using namespace strip;
  return std::clamp(kLeft + (kRight - kLeft) * t / duration, kLeft + kit::kSpaceTight,
                    kRight - kit::kSpaceTight);
}

// Hit the marks as painted, including very short sections and the point.
// Where they overlap the last one drawn is the one visible.
std::optional<SponsorCategory> sponsorAt(const MenuView& view, std::optional<double> x) {
  const auto& timeline = view.timeline;
  const double duration = view.playback.duration;
  if (!x || !timeline || view.live || duration <= 0) return {};
  const auto point = timeline->highlight;
  if (point && *point < duration && std::abs(*x - markX(*point, duration)) <= strip::kSeekSteady)
    return SponsorCategory::Highlight;
  const auto& marks = timeline->sponsorMarks;
  for (auto it = marks.rbegin(); it != marks.rend(); ++it)
    if (it->begin < duration && *x >= markX(it->begin, duration) - 2.5 && *x <= markX(it->end, duration) + 2.5)
      return it->category;
  return {};
}

// A thin inset line leaves the title, time and buffered range readable.
// Its dark edge separates it from the played part with any accent.
void drawSections(cairo_t* cr, const TitleTimeline& timeline, double duration, Rgba muted) {
  using namespace strip;
  const double y = kBandY + kBandH - 6;
  auto stroke = [cr](Rgba colour, double width) {
    cairo_set_line_width(cr, width + 3);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
    cairo_stroke_preserve(cr);
    cairo_set_line_width(cr, width);
    setColor(cr, colour);
    cairo_stroke(cr);
  };
  cairo_save(cr);
  cairo_new_path(cr);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  for (const auto& s : timeline.segments) {
    if (s.kind != TitleSegment::Kind::Muted || s.begin >= duration) continue;
    cairo_move_to(cr, markX(s.begin, duration), y);
    cairo_line_to(cr, markX(s.end, duration), y);
  }
  stroke(muted, 5);
  for (const auto& s : timeline.sponsorMarks) {
    if (s.begin >= duration) continue;
    cairo_move_to(cr, markX(s.begin, duration), y);
    cairo_line_to(cr, markX(s.end, duration), y);
    stroke(hexColour(sponsorCategory(s.category).color), 5);
  }
  if (timeline.highlight && *timeline.highlight < duration) {
    const double x = markX(*timeline.highlight, duration);
    cairo_move_to(cr, x, y - 6);
    cairo_line_to(cr, x, y - 1);
    stroke(hexColour(sponsorCategory(SponsorCategory::Highlight).color), 8);
  }
  cairo_restore(cr);
}

// The loop's part on the band: a bracket at its start and one at its end,
// lighter between them, a little shorter than the band. With only its start
// set, or both at one place, the start's bracket alone.
void drawLoopPart(cairo_t* cr, const PlaybackState& p) {
  using namespace strip;
  const double in = kit::kSpaceTight, r = kit::kPieceCorner;
  const double y0 = kBandY + in, y1 = kBandY + kBandH - in;
  const auto at = [&](double t) {
    return onPixel(std::clamp(kLeft + (kRight - kLeft) * t / p.duration, kLeft + in, kRight - in));
  };
  // mpv loops between the two, whichever comes first.
  const bool both = stripLoopSet(p);
  const double x0 = at(both ? std::min(*p.loopStart, *p.loopEnd) : *p.loopStart);
  const double x1 = both ? at(std::max(*p.loopStart, *p.loopEnd)) : x0;
  // Inside the band: a bracket's arms at its ends go no further.
  cairo_save(cr);
  cairo_rectangle(cr, kLeft + in - 1, kBandY, kRight - kLeft - 2 * in + 2, kBandH);
  cairo_clip(cr);
  const double arm = both ? std::min(r + 12, (x1 - x0) / 2) : r + 12, bend = std::min(r, arm);
  if (both) {
    roundedRect(cr, x0, y0, x1 - x0, y1 - y0, bend);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
    cairo_fill(cr);
  }
  // "[" at x, or mirrored, "]".
  const auto bracket = [&](double x, double toward) {
    cairo_save(cr);
    cairo_translate(cr, x, 0);
    cairo_scale(cr, toward, 1);
    cairo_move_to(cr, arm, y0);
    cairo_arc_negative(cr, bend, y0 + bend, bend, -M_PI / 2, -M_PI);
    cairo_arc_negative(cr, bend, y1 - bend, bend, M_PI, M_PI / 2);
    cairo_line_to(cr, arm, y1);
    cairo_restore(cr);
  };
  bracket(x0, 1);
  if (both) bracket(x1, -1);
  cairo_set_line_width(cr, 2);
  cairo_set_source_rgba(cr, 1, 1, 1, 0.65);
  cairo_stroke(cr);
  cairo_restore(cr);
}

}  // namespace

void Menu::Impl::layoutMain() {
  if (view_.keyPicking) {
    layoutKeyPick();
    return;
  }
  StripLayout strip(*this);
  using namespace strip;
  layoutStripTop(strip);

  // The band: the timeline, pointed as a whole (click() and drag() seek).
  if (barTimes()) {
    Button band;
    band.part = PartKind::Band;
    band.x = kLeft;
    band.y = kBandY;
    band.w = kRight - kLeft;
    band.h = kBandH;
    band.radius = kit::kCorner;
    band.action = [] { return MenuCommand{}; };
    buttons_.push_back(band);
  }
  // A live stream Go to live is offered for: its mark at the band's end is a
  // chip that goes there (drawMainPage() draws the distance before it).
  if (view_.live && view_.liveBand.offer) {
    const Strings& t = text();
    Button& live = strip.chip(kRight - kInset - strip.chipWidth(t.live), t.live, false,
                              command(MenuCommand::GoToLive));
    live.y = kBandY + (kBandH - kChipH) / 2;
    live.tooltip = t.goToLive;
  }

  layoutTools(strip);
  layoutTransport(strip);
}

// The top row: the clock; the tabs, each opening its panel above the strip
// or closing it if it is open; labels; what is playing; Quit at the end.
void Menu::Impl::layoutStripTop(StripLayout& strip) {
  const Strings& t = text();
  using namespace strip;
  strip.beginTabs(kLeft + kInset + textWidth("00:00", kClockSize, false) + kit::kSpace);
  auto tab = [&](Icon icon, const char* label, bool open, std::function<void()> show) -> Button& {
    return strip.tab(label, icon, open, [this, open, show] {
      if (open)
        showPage(Page::Main);
      else
        show();
      return MenuCommand{};
    });
  };
  // Any of the main menu's own pages.
  const bool browsing = pageIs(PageKind::kKept) || page_ == Page::Sidebar;
  tab(Icon::MenuLines, t.tabMainMenu, browsing, [this] { showBrowser(); });
  tab(Icon::FormatDome, t.videoSettings, page_ == Page::VideoSettings,
      [this] { showPage(Page::VideoSettings); });
  tab(Icon::Focus, t.stereoFocus, page_ == Page::Focus, [this] { showPage(Page::Focus); });
  const bool info = page_ == Page::Info;
  tab(Icon::Info, t.info.tab, info, [this] { showInfo(); }).disabled =
      !info && (view_.currentFile.empty() || view_.photo);
  strip_.infoX = strip.endTabs() + kit::kSpace;
  const Button& quit = strip.quit(kRight, t.quitApp, [this] {
    openDialog(Dialog::ConfirmQuit, "");
    return MenuCommand{};
  });
  // The headset's battery just before Quit, then the frames the app draws
  // per second (drawMainPage()). The battery's room is kept from the menu's
  // first frame, before its first reading, so nothing moves when it arrives.
  strip_.infoRight = quit.x - kit::kSpace;
  strip_.batteryX.reset();
  if (const double room = batteryRoom(); room > 0) {
    strip_.batteryX = strip_.infoRight - room;
    strip_.infoRight = *strip_.batteryX - kit::kSpace;
  }
  if (view_.appFps > 0)
    strip_.infoRight -= textWidth(std::to_string(view_.appFps) + " FPS", kInfoSize, false) + kit::kSpace;

  // Labels after the tabs, where they fit: software decoding in red, its
  // reason in the tooltip; a found update, or else a crash the run before,
  // as the way to its button in Settings, in the summary's place.
  auto chip = [&](const char* text, bool bad, std::function<MenuCommand()> action) -> Button* {
    const double width = strip.chipWidth(text);
    if (strip_.infoX + width > strip_.infoRight) return nullptr;
    Button& b = strip.chip(strip_.infoX, text, bad, std::move(action));
    strip_.infoX += width + kit::kSpace;
    return &b;
  };
  if (view_.skip)
    chip(skipLabel(*view_.skip, t), false, [offer = *view_.skip] { return skipCommand(offer); });
  if (view_.softwareDecoding) {
    if (Button* b = chip(t.softwareDecoding.label, true, [] { return MenuCommand{}; }))
      b->tooltip = softwareReason(view_, t);
  }
  // The video's funscript: red while no device plays it, and the way to
  // its settings.
  if (view_.scriptStatus.script) {
    const bool ready = view_.scriptStatus.link == ScriptLink::Ready;
    if (Button* b = chip(t.scripts.label, !ready, [this] {
          showScriptSettings();
          return MenuCommand{};
        })) {
      if (ready) {
        char playing[512];
        std::snprintf(playing, sizeof(playing), t.scripts.tipPlaying, view_.scriptStatus.device.c_str());
        b->tooltip = playing;
      } else {
        b->tooltip = std::string(t.scripts.tipNoDevice) + "\n" + scriptStatusText();
      }
    }
  }
  const bool update = view_.releaseUpdate == ReleaseUpdate::State::Available ||
                      view_.releaseUpdate == ReleaseUpdate::State::DownloadFailed ||
                      view_.releaseUpdate == ReleaseUpdate::State::CannotStart ||
                      view_.relayStatus.install.updateOffered();
  const bool notice = (update || view_.crashedLastRun) &&
                      chip(update ? t.releaseUpdate.notice : t.diagnostics.crashed, false,
                           [this, update] {
                             if (update) showUpdate();
                             else showPage(Page::Settings);
                             return MenuCommand{};
                           });
  strip_.infoText.clear();
  if (!notice) {
    for (const auto& text : summaries(view_)) {
      if (textWidth(text, kInfoSize, false) <= strip_.infoRight - strip_.infoX) {
        strip_.infoText = text;
        break;
      }
    }
  }
}

// Transport in the middle: previous, back, play/pause, stop, forward, next;
// photos: previous, slideshow, stop and next. Stop closes what is open and
// leaves the scene empty.
void Menu::Impl::layoutTransport(StripLayout& strip) {
  const Strings& t = text();
  const PlaybackState& p = view_.playback;
  using namespace strip;
  const int count = view_.photo ? 4 : 6;
  double x = (kMainWidth - (count - 1) * (kButton + kButtonGap) - StripLayout::kPlayW) / 2;
  auto round = [&](Icon i, const std::string& tip, std::function<MenuCommand()> action) -> Button& {
    Button& b = strip.round(x, i, tip, std::move(action));
    x += b.w + kButtonGap;
    return b;
  };
  auto play = [&](Icon i, const std::string& tip, std::function<MenuCommand()> action) -> Button& {
    Button& b = strip.play(x, i, tip, std::move(action));
    x += b.w + kButtonGap;
    return b;
  };
  // Nothing open: nothing to play, seek, stop, or step from (Previous and
  // Next go from the open file).
  const bool none = view_.currentFile.empty();
  // Back and Forward jump by Skip's length (Settings' Controls), its number in their arrows.
  const ControlsView& controls = view_.controls;
  auto skip = [&](Icon i, Job job, int direction) {
    Button& b = round(i, jobLabel(job, t, controls.skipSeconds, controls.bigSkipSeconds),
                      command(MenuCommand::Seek, direction * controls.skipSeconds));
    b.iconNumber = controls.skipSeconds;
    b.disabled = none;
  };
  round(Icon::Previous, t.tipPrevious, command(MenuCommand::PreviousVideo)).disabled = none || !view_.canStep;
  const bool slideshowOpen =
      view_.photo && view_.slideshowSeconds <= 0 && openList_.is(Dropdown::Slideshow);
  Button slideshow;
  if (view_.photo) {
    // The slideshow button opens the choice of seconds; while the slideshow
    // runs it is a pause button that stops it.
    const bool running = view_.slideshowSeconds > 0;
    std::string tip = t.tipSlideshow;
    if (running) tip = std::string(t.tipPause) + " (" + std::to_string(view_.slideshowSeconds) + " s)";
    std::function<MenuCommand()> action = [this] {
      openList_.toggle(Dropdown::Slideshow);
      return MenuCommand{};
    };
    if (running) action = command(MenuCommand::SetSlideshow, 0);
    Button& b = play(running ? Icon::Pause : Icon::Slideshow, tip, std::move(action));
    if (!running) b.opens = Dropdown::Slideshow;
    slideshow = b;
  } else {
    skip(Icon::SkipBack, Job::SkipBack, -1);
    const bool paused = p.paused || none;
    Button& playPause = play(paused ? Icon::Play : Icon::Pause, paused ? t.tipPlay : t.tipPause,
                             command(MenuCommand::TogglePause));
    if (none) {  // as Stop beside it: flush, faded
      playPause.primary = false;
      playPause.bare = true;
      playPause.disabled = true;
    }
  }
  round(Icon::Stop, t.tipStop, command(MenuCommand::Stop)).disabled = none;
  if (!view_.photo) skip(Icon::SkipForward, Job::SkipForward, 1);
  round(Icon::Next, t.tipNext, command(MenuCommand::NextVideo)).disabled = none || !view_.canStep;

  // What happens when a video ends, after its Next: the choice as the icon,
  // latched for those that last only until the player quits (Repeat,
  // Shuffle), and the choices in a list above it. Photos have their
  // slideshow instead, and Delete stays where it is for videos.
  const double afterX = (kMainWidth + 5 * (kButton + kButtonGap) + StripLayout::kPlayW) / 2 + kButtonGap;
  static constexpr Icon kAfterIcons[] = {Icon::StopAtEnd, Icon::Repeat, Icon::PlayNext,
                                         Icon::Shuffle};
  const int after = static_cast<int>(view_.afterVideo);
  const bool passing = view_.afterVideo == AfterVideo::Repeat || view_.afterVideo == AfterVideo::Shuffle;
  Button afterButton;
  // A live stream has no end to go on from, or to repeat.
  if (!view_.photo && !view_.live) {
    Button& b = strip.round(afterX, kAfterIcons[after], t.afterVideo.choices[after],
                            [this] {
                              openList_.toggle(Dropdown::AfterVideo);
                              return MenuCommand{};
                            },
                            passing || openList_.is(Dropdown::AfterVideo));
    b.opens = Dropdown::AfterVideo;
    afterButton = b;
  }

  // Delete the playing file, a cluster on its own. It opens its dialog at
  // once; the app fills it in (askDelete()).
  if (view_.deletable != MenuView::Deletable::No) {
    const bool can = view_.deletable == MenuView::Deletable::Yes;
    const char* tip = view_.deletable == MenuView::Deletable::NeedsSendToStash
                          ? t.deletion.tipNeedsSendToStash
                      : view_.deletable == MenuView::Deletable::StashDown ? t.deletion.tipStashDown
                      : view_.photo                                       ? t.tipDeletePhoto
                                                                          : t.tipDelete;
    Button& trash = strip.round(afterX + kButton + kCluster, Icon::Trash, tip,
                                [this] { return requestDelete(); });
    trash.dangerHover = can;
    trash.disabled = !can;
  }

  // Volume on the right: the speaker mutes, the slider sets it, its number
  // last (drawVolumeSlider()).
  const double volumeX = kRight - kInset - kNumberW - kit::kSpace - kVolumeW;
  strip.round(volumeX - 12 - kButton, p.muted ? Icon::Mute : Icon::VolumeUp, t.tipMute,
              command(MenuCommand::ToggleMute), p.muted);
  strip.volume(volumeX, t.tipVolume);

  if (slideshowOpen) {  // the seconds above the slideshow button
    std::vector<StripLayout::Item> items;
    for (int seconds : kSlideshowSeconds) {
      StripLayout::Item e;
      e.label = seconds == 0 ? std::string(t.off) : std::to_string(seconds) + " s";
      e.chosen = view_.slideshowSeconds == seconds;
      e.action = [this, seconds] {
        openList_.close();
        MenuCommand c;
        c.type = MenuCommand::SetSlideshow;
        c.value = seconds;
        return c;
      };
      items.push_back(e);
    }
    strip.list(slideshow, items);
  }
  if (!view_.photo && !view_.live && openList_.is(Dropdown::AfterVideo)) {
    std::vector<StripLayout::Item> items;
    for (const AfterVideo choice : {AfterVideo::Next, AfterVideo::Shuffle, AfterVideo::Repeat,
                                    AfterVideo::Stop}) {
      if (!view_.canStep && playsAnother(choice)) continue;
      const int i = static_cast<int>(choice);
      StripLayout::Item e;
      e.icon = kAfterIcons[i];
      e.label = t.afterVideo.choices[i];
      e.tooltip = t.afterVideo.tips[i];
      e.chosen = i == after;
      e.action = [this, i] {
        openList_.close();
        return command(MenuCommand::SetAfterVideo, i)();
      };
      items.push_back(e);
    }
    strip.list(afterButton, items);
  }
}

void Menu::Impl::showInfo() {
  showPage(Page::Info);
  if (stashMenu_) StashPages::enterSceneDetails(*this);
}

// The tabs' panel "Main menu": the browser where it was last.
void Menu::Impl::showBrowser() {
  if (showListPage(lastBrowserPage_)) return;
  const auto fallback = kPages[static_cast<int>(lastBrowserPage_)].fallback;
  if (sectionHidden(fallback)) return showFirstSource();
  showPage(fallback);
}

void Menu::Impl::showPlayedFrom() {
  if (!showListPage(played_.from)) showBrowser();
}

MenuCommand Menu::Impl::openVideo(const std::string& path, bool shuffle) {
  played_.from = page_;
  played_.opening = path;
  showPage(Page::Main);
  played_.opening.reset();
  MenuCommand c;
  c.type = MenuCommand::OpenFile;
  c.value = played_.from == Page::Library ? 1 : 0;
  c.path = path;
  c.option = shuffle ? 1 : 0;
  return c;
}

MenuCommand Menu::Impl::openShuffled(std::vector<std::string> videos) {
  if (videos.empty()) return {};  // the list emptied since its layout
  // Not a download still arriving, while there is a finished one: the
  // shuffle would stop where its data ends.
  std::vector<std::string> finished;
  std::copy_if(videos.begin(), videos.end(), std::back_inserter(finished),
               [](const std::string& path) { return !isPartialDownload(path); });
  const std::vector<std::string>& starts = finished.empty() ? videos : finished;
  played_.at = starts[std::random_device{}() % starts.size()];
  played_.list = std::move(videos);
  return openVideo(played_.at, true);
}

bool Menu::Impl::showListPage(Page page) {
  // Files is also the initial choice before any list has been visited.
  // A real playback origin remains valid even if its shortcut was hidden.
  if (page == Page::Files && directory().empty() && sectionHidden(page)) return false;
  const PageKind& kind = kPages[static_cast<int>(page)];
  if (!kind.showAgain || ((kind.is & PageKind::kStash) && !(stash_ && stashMenu_))) return false;
  return kind.showAgain(*this);
}

double Menu::Impl::seekLineY() const { return strip::kBandY + strip::kBandH / 2; }

std::optional<Menu::Impl::BarTimes> Menu::Impl::barTimes() const {
  if (view_.photo) return std::nullopt;  // photos have no time to show or seek in
  if (view_.live) {
    const LiveBand& l = view_.liveBand;
    if (!l.start || !l.end) return std::nullopt;
    return BarTimes{*l.start, *l.end - *l.start};
  }
  if (view_.playback.duration <= 0) return std::nullopt;
  return BarTimes{0, view_.playback.duration};
}

double Menu::Impl::seekAtPointer() const {
  const double fraction =
      std::clamp((seekX() - strip::kLeft) / (strip::kRight - strip::kLeft), 0.0, 1.0);
  const std::optional<BarTimes> bar = barTimes();
  return bar ? bar->start + fraction * bar->length : 0;
}

// On the seek bar the pointer stays where it was until it is more than
// strip::kSeekSteady from there, then follows that far behind. The preview,
// its time, the dragged knob and where a click lands all go by it, so the
// video jumps to the time the preview showed.
void Menu::Impl::steadySeek() {
  const auto was = strip_.seekX;
  if (!holding<SeekPress>() && !onSeekBand()) {
    strip_.seekX.reset();
  } else if (pointerPanel_ == kMain) {  // dragged off the strip: where it was
    strip_.seekX = !was ? pointerX_ : std::clamp(*was, pointerX_ - strip::kSeekSteady,
                                                pointerX_ + strip::kSeekSteady);
  }
  if (was != strip_.seekX && sponsorAt(view_, was) != sponsorAt(view_, strip_.seekX))
    stripChanged(strip::kLeft, strip::kBandY, strip::kRight, strip::kBandY + strip::kBandH);
}

// Popups (an open list's entries and the pane behind them, a dialog's
// buttons, the keyboard's accents) are drawn over the bar and take the
// pointer first. While a key colour is picked the strip shows no bar.
bool Menu::Impl::onSeekBand() const {
  if (pointerPanel_ != kMain || std::abs(pointerY_ - seekLineY()) > strip::kSeekBand || !barTimes() ||
      view_.keyPicking)
    return false;
  // Go to live's chip is on the band.
  const int index = buttonAt(kMain, pointerX_, pointerY_);
  return (index < 0 || (!buttons_[index].popup && buttons_[index].part != PartKind::Chip)) &&
         !onPopups(kMain, pointerX_, pointerY_);
}

bool Menu::Impl::seekHover(double& fraction) const {
  if (pointerPanel_ != kMain || dialog_ != Dialog::None || openList_.any() || !barTimes() ||
      view_.keyPicking)
    return false;
  // While dragging the knob, the preview stays even if the pointer drifts off the bar.
  if (!holding<SeekPress>() && !onSeekBand()) return false;
  fraction = std::clamp((seekX() - strip::kLeft) / (strip::kRight - strip::kLeft), 0.0, 1.0);
  return true;
}

void Menu::Impl::seekBarPoint(double fraction, float& u, float& v) const {
  u = static_cast<float>(
      (strip::kLeft + std::clamp(fraction, 0.0, 1.0) * (strip::kRight - strip::kLeft)) / kMainWidth);
  v = static_cast<float>(seekLineY() / kMainHeight);
}

Menu::Impl::BandMarks Menu::Impl::bandMarks() const {
  using namespace strip;
  const PlaybackState& p = view_.playback;
  const double x = kLeft, w = kRight - kLeft;
  BandMarks m;
  const std::optional<BarTimes> bar = barTimes();
  m.timeline = bar.has_value();
  const SeekPress* seek = std::get_if<SeekPress>(&press_);
  m.dragging = seek != nullptr;
  // While it is dragged, the band shows where it is being dragged to.
  const double shown = seek && seek->lastScrub >= 0 ? seek->lastScrub : p.position;
  m.fraction = m.timeline ? std::clamp((shown - bar->start) / bar->length, 0.0, 1.0) : 0;
  m.covered = std::floor((x + w * m.fraction) * menu_geometry::kRasterScale) / menu_geometry::kRasterScale;
  m.titleRight = x + w - kInset;
  if (view_.live) {
    // No time or length: the stream's clock means nothing to a viewer. All
    // of the bar is in the cache.
    const Strings& t = text();
    if (m.timeline) m.buffered = w;
    const LiveBand& l = view_.liveBand;
    if (l.ended) {
      m.of = t.liveEnded;
      m.ofW = textWidth(m.of, kBandSize, false);
    } else if (l.offer) {
      if (l.behind) {
        m.at = "\u2212" + formatTime(*l.behind);
        m.atW = textWidth(m.at, kBandSize, false);
      }
      m.ofW = textWidth(t.live, kChipSize, false) + 2 * kChipPad + kLiveGap;  // Go to live's chip
    } else {
      m.of = t.live;
      m.ofW = kLiveDot + kLiveGap + textWidth(m.of, kBandSize, false);
    }
    m.titleRight -= m.atW + m.ofW + 24;
    return m;
  }
  if (!m.timeline) return m;
  if (view_.streaming) m.buffered = w * std::clamp(p.bufferedUntil / p.duration, 0.0, 1.0);
  m.at = formatTime(shown);
  const auto duration = formatTime(p.duration);
  m.of = " / " + duration;
  m.atW = textWidth(m.at, kBandSize, false);
  m.ofW = textWidth(m.of, kBandSize, false);
  m.titleRight -= m.atW + m.ofW + kit::kSpaceEdge;
  if (!view_.showEndTime || stripLoopSet(p) || p.endReached || view_.playbackFailed || view_.currentFile.empty() ||
      isPartialDownload(view_.currentFile))  // how long it is isn't known yet
    return m;
  const double left = (p.duration - shown) / p.speed;
  if (!(left >= 1 && left < 86400)) return m;
  m.endTime = std::time(nullptr) + static_cast<long>(left);
  // Don't flicker between two minutes as the playhead catches up with the clock.
  const auto& was = strip_.bandDrawn;
  if (was && std::abs(m.endTime - was->endTime) <= 2) m.endTime = was->endTime;
  m.endsAt = dateText(m.endTime, text().endsAt);
  m.endW = textWidth(m.endsAt, kBandSize, false);
  // Allow for the elapsed time growing another digit.
  m.titleRight -= textWidth(duration, kBandSize, false) - m.atW + m.endW + kit::kSpaceWide;
  return m;
}

// Kept whether or not it has been read, so that the info text doesn't
// change when it is; none on a PC or with the switch off.
double Menu::Impl::batteryRoom() const {
  using namespace strip;
  if (!kStandaloneHeadset || !view_.headsetBattery) return 0;
  return textWidth("100 %", kInfoSize, false) + kBatteryNumberGap + kBatteryW;
}

// The battery's icon at the end of its room, its bottom on the info text's
// baseline, and its number right up to it in the info text's colour: only
// the number's left end moves with its digits, into the room's open side.
void Menu::Impl::drawBattery(cairo_t* cr, const BatteryLevel& battery) const {
  using namespace strip;
  const Palette& pal = palette();
  const Rgba& ink = battery.percent < kBatteryLow && !battery.charging ? pal.danger : pal.textDim;
  const std::string number = percentText(battery);
  PangoLayout* layout = textLayout(cr, number, kInfoSize, false, -1, 0, false);
  int numberW = 0, numberH = 0;
  pango_layout_get_pixel_size(layout, &numberW, &numberH);
  const double baseline =
      onPixel(kTabsY + (kTabsH - numberH) / 2) + pango_layout_get_baseline(layout) / double(PANGO_SCALE);
  const double x = *strip_.batteryX + batteryRoom() - kBatteryW;
  batteryIcon(cr, x, baseline - kBatteryH, kBatteryW, kBatteryH, battery.percent / 100.0, battery.charging,
              ink.r, ink.g, ink.b);
  const double numberX = x - kBatteryNumberGap - numberW;
  drawText(cr, number, numberX, kTabsY, numberW + 4, kTabsH, kInfoSize, false, false, ink.r, ink.g, ink.b);
}

// The clock, what is playing and the frame rate along the top, then the
// band: the timeline, a well filled in the accent up to the position (the
// downloaded part of a stream lighter beyond it), the looped part, chapter
// marks, the head; the title on its left and the time on its right.
void Menu::Impl::drawMainPage(cairo_t* cr) {
  if (view_.keyPicking) {
    drawKeyPick(cr);
    return;
  }
  using namespace strip;
  const Strings& t = text();
  const PlaybackState& p = view_.playback;
  const Palette& pal = palette();
  drawText(cr, dateText(std::time(nullptr), "%H:%M"), kLeft + kInset, kTabsY,
           textWidth("00:00", kClockSize, false) + 4, kTabsH, kClockSize, false, false,
           pal.text.r, pal.text.g, pal.text.b);
  drawText(cr, strip_.infoText, strip_.infoX, kTabsY, strip_.infoRight - strip_.infoX, kTabsH, kInfoSize, false, false,
           pal.textDim.r, pal.textDim.g, pal.textDim.b);
  if (view_.appFps > 0) {  // the frames the app draws per second, before the battery and Quit
    const std::string fps = std::to_string(view_.appFps) + " FPS";
    drawText(cr, fps, strip_.infoRight + kit::kSpace, kTabsY, textWidth(fps, kInfoSize, false) + 4, kTabsH,
             kInfoSize, false, false, pal.faint.r, pal.faint.g, pal.faint.b);
  }
  if (strip_.batteryX && view_.battery) drawBattery(cr, *view_.battery);

  const double x = kLeft, w = kRight - kLeft;
  const BandMarks marks = bandMarks();
  const bool timeline = marks.timeline;
  const double fraction = marks.fraction, covered = marks.covered;
  // The well only where the fill doesn't cover it (and its lit edges).
  const bool skip = covered > x + kit::kCorner;
  if (skip) {
    const double reach = MenuFinishes::reach(Finish::Sunk) + 2;
    cairo_save(cr);
    cairo_rectangle(cr, covered, kBandY - reach, x + w + reach - covered, kBandH + 2 * reach);
    cairo_rectangle(cr, x - reach, kBandY - reach, covered - x + reach, reach);
    cairo_rectangle(cr, x - reach, kBandY + kBandH, covered - x + reach, reach);
    cairo_clip(cr);
  }
  drawFinish(cr, Finish::Sunk, x, kBandY, w, kBandH, kit::kCorner, stripPanel());
  if (skip) cairo_restore(cr);
  if (timeline) {
    if (view_.streaming || view_.live) {
      const double buffered = marks.buffered;
      if (buffered >= 0.5) {
        barPath(cr, x, kBandY, buffered, kBandH, kit::kCorner, w);
        setColor(cr, pal.buffered);
        cairo_fill(cr);
      }
    }
    drawAccentFill(cr, x, kBandY, w * fraction, kBandH, 0.92, kit::kCorner, w);
    if (view_.timeline && !view_.live && p.duration > 0)
      drawSections(cr, *view_.timeline, p.duration, pal.textDanger);
    if (p.loopStart && !view_.live) drawLoopPart(cr, p);
    if (stripChapters(p) && !view_.live) {
      for (const Chapter& c : p.chapters)
        if (c.time > 0 && c.time < p.duration)
          cairo_rectangle(cr, std::clamp(x + w * c.time / p.duration, x + kit::kCorner, x + w - kit::kCorner) - 1,
                          kBandY + kBandH - 12, 2, 12);
      cairo_set_source_rgba(cr, 1, 1, 1, 0.34);
      cairo_fill(cr);
    }
    // Held, the head grows.
    if (fraction > 0) {
      const bool held = holding<SeekPress>();
      const double in = held ? 2 : 6;
      drawHead(cr, x + w * fraction, kBandY + in, kBandH - 2 * in, held ? 6 : 4);
    }
  }
  cairo_new_path(cr);
  const std::string title = view_.currentFile.empty() ? t.noVideo
                            : view_.playbackFailed    ? loadingNoticeText(*view_.playbackFailed)
                            : p.title.empty()         ? t.loading
                                                      : p.title;
  if (view_.live) {
    drawLiveMark(cr, marks);
  } else if (timeline) {  // the time, the duration dimmer
    const double right = x + w - kInset, atW = marks.atW, ofW = marks.ofW;
    drawText(cr, marks.of, right - ofW - 2, kBandY, ofW + 4, kBandH, kBandSize, false, false, 1, 1,
             1, 0.62);
    drawText(cr, marks.at, right - ofW - atW - 2, kBandY, atW + 4, kBandH, kBandSize, false, false,
             1, 1, 1);
    if (marks.endW)
      drawText(cr, marks.endsAt, marks.titleRight + kit::kSpaceEdge - 2, kBandY, marks.endW + 4,
               kBandH, kBandSize, false, false, 1, 1, 1, 0.62);
  }
  const double titleW = marks.titleRight - x - kInset;
  if (view_.playbackFailed)  // in the red of failures elsewhere in the menu
    drawText(cr, title, x + kInset, kBandY, titleW, kBandH, kBandSize, true, false, 1.0, 0.55, 0.5);
  else if (const auto category = sponsorAt(view_, strip_.seekX))
    drawText(cr, t.sponsorBlock.category(*category), x + kInset, kBandY, titleW, kBandH,
             kBandSize, true, false, 1, 1, 1);
  else
    drawText(cr, StashPages::playingTitle(*this, title), x + kInset, kBandY, titleW, kBandH,
             kBandSize, true, false, 1, 1, 1);
}

// A live stream's mark where a video's time is: LIVE after a red dot at its
// newest part; behind it, Go to live's chip (a button), after the distance
// while that is known; ended, that it ended, dimmer, as a duration is.
void Menu::Impl::drawLiveMark(cairo_t* cr, const BandMarks& marks) const {
  using namespace strip;
  const double right = kRight - kInset;
  const LiveBand& l = view_.liveBand;
  if (l.offer) {  // the distance, while known, before Go to live's chip
    if (!marks.at.empty())
      drawText(cr, marks.at, right - marks.ofW - marks.atW - 2, kBandY, marks.atW + 4, kBandH, kBandSize, false,
               false, 1, 1, 1, 0.62);
    return;
  }
  const double textW = textWidth(marks.of, kBandSize, false);
  const bool ended = l.ended;
  drawText(cr, marks.of, right - textW - 2, kBandY, textW + 4, kBandH, kBandSize, false, false, 1, 1, 1,
           ended ? 0.62 : 1);
  if (ended) return;
  const Rgba& red = palette().danger;
  cairo_arc(cr, right - textW - kLiveGap - kLiveDot / 2, kBandY + kBandH / 2, kLiveDot / 2, 0, 2 * M_PI);
  setColor(cr, red);
  cairo_fill(cr);
}

// Picking the background key's colour: the browser is hidden, and the
// strip says what to do, with Cancel under it (the menu button cancels too).
void Menu::Impl::layoutKeyPick() {
  Button cancel = textButton(text().cancel, Icon::None, command(MenuCommand::CancelKeyPick));
  cancel.w = std::max(cancel.w, 220.0);
  cancel.h = strip::kRowH;
  cancel.x = (kMainWidth - cancel.w) / 2;
  cancel.y = strip::kRowY;
  cancel.radius = kit::kCorner;
  buttons_.push_back(cancel);
}

void Menu::Impl::drawKeyPick(cairo_t* cr) {
  const Strings& t = text();
  const Palette& pal = palette();
  const double x = strip::kLeft, w = strip::kRight - strip::kLeft;
  drawText(cr, t.keyPick, x, strip::kTabsY, w, strip::kTabsH, kit::kTitleSize, true, true,
           pal.text.r, pal.text.g, pal.text.b);
  // Under it what it does, or (brighter) why the last press took no colour.
  const KeyPickNote note = view_.keyPickNote;
  const char* detail = note == KeyPickNote::Uneven       ? t.keyPickUneven
                       : note == KeyPickNote::Unreadable ? t.keyPickUnreadable
                                                         : t.keyPickDetail;
  const Rgba& c = note == KeyPickNote::None ? pal.textDim : pal.text;
  const double rgba[4] = {c.r, c.g, c.b, c.a};
  drawTextLines(cr, detail, x, strip::kBandY, w, kit::kRowSize, 2, rgba, true);
}
