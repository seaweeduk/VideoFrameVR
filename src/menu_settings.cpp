// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"

#include "menu_controls.h"
#include "menu_grid.h"
#include "menu_stash.h"
#include "platform.h"
#include "room_asset.h"
#include "settings.h"
#include "skip_mode.h"
#include "stash_images.h"
#include "stream_provider.h"
#include "subtitle_picture.h"
#include "thread_priority.h"
#include "value_ranges.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

// Settings: a page of sections, built from the menu's parts.
//   General: the menu and its colour, the view, playback, the app lock
//   (menu_app_lock.cpp), Help, remote control.
//   Controls: what the controllers' buttons do (menu_controls.cpp).
//   Media servers: add a server or manage a saved connection.
//   Relay: devices, sources and playback.
//   Funscripts, while General's switch for them is on: played on a device
//   through Intiface (menu_scripts.cpp).
// Video settings (menu_video_settings.cpp) and stereo focus (menu_focus.cpp)
// are tabs of the playback strip and show without the sources column. The
// page never scrolls (the debug fit check says where it would).

namespace {

// Whether the subtitles showing can't float over 2D video: they are pictures,
// or the media server draws them into the video it converts.
bool subtitleInPicture(const MenuView& view) {
  for (const Track& track : view.playback.tracks)
    if (track.type == "sub" && track.selected) return isPictureSubtitle(track.codec);
  return view.stream && view.stream->playing && view.stream->selected.subtitle;
}

// Subtitles' distance: centimetres, said in metres.
std::string metres(int cm, bool unit = true) {
  char text[32];
  std::snprintf(text, sizeof(text), unit ? "%g m" : "%g", cm / 100.0);
  return text;
}

// The remote control's state, and what to type into the other app.
std::string remoteControlText(const RemoteControlStrings& t, const RemoteControlStatus& s) {
  using Link = RemoteControlStatus::Link;
  char text[256];
  switch (s.link) {
    case Link::Off: return {};
    case Link::Starting: return t.starting;
    case Link::PortInUse:
      std::snprintf(text, sizeof(text), t.portInUse, deo::kPort);
      return text;
    case Link::Failed: return t.failed;
    case Link::Listening: break;
  }
  char apps[128];
  if (s.clients == 1) std::snprintf(apps, sizeof(apps), "%s", t.oneApp);
  else if (s.clients > 1) std::snprintf(apps, sizeof(apps), t.apps, s.clients);
  else std::snprintf(apps, sizeof(apps), "%s", t.noApp);
  if (s.address.empty()) std::snprintf(text, sizeof(text), t.port, deo::kPort);
  else std::snprintf(text, sizeof(text), t.listening, s.address.c_str(), deo::kPort);
  return std::string(text) + " · " + apps;
}

}  // namespace

// An editor can take over the page's keyboard while its panel is open.
const Menu::Impl::PageText* Menu::Impl::pageText() const {
  if (setupShown()) {
    if (settingsPages_.panel == SettingsPanel::ServerEditor) return &StashPages::kText;
    if (settingsPages_.panel == SettingsPanel::MovieTvLogin) return &kMovieTvText;
    return nullptr;
  }
  if (page_ == Page::Settings) {
    static constexpr PageText script{
        [](const Impl& m) -> const std::string& { return m.settingsPages_.scriptAddress; },
        [](Impl& m, const std::string& text) {
          m.settingsPages_.scriptAddress = text.substr(0, 200);
          m.typedChanged();
        },
        [](Impl& m) { return m.submitScriptAddress(); },
        [](Impl& m) {
          m.editing_ = false;
          m.dirty_ = true;
        }};
    if (settingsPages_.panel == SettingsPanel::ScriptAddress) return &script;
    if (settingsPages_.panel == SettingsPanel::MovieTvLogin) return &kMovieTvText;
  }
  return pageKind().text;
}

void Menu::Impl::leaveSettings(Impl& m) {
  StashPages::leaveSettings(m);
  if (m.settingsPages_.section == SettingsSection::MediaServers) m.leaveMediaServers();
  if (m.settingsPages_.panel == SettingsPanel::SponsorBlock) m.settingsPages_.panel = SettingsPanel::Sections;
}

void Menu::Impl::layoutSettings() {
  switch (settingsPages_.panel) {
    case SettingsPanel::MovieTvLogin:
      layoutMovieTvLogin();
      return;
    case SettingsPanel::ScriptAddress:
      layoutScriptAddress();
      return;
    case SettingsPanel::ServerEditor:
      if (!stashMenu_) break;
      StashPages::layoutServerEditor(*this);
      return;
    case SettingsPanel::SponsorBlock:
    case SettingsPanel::Sections:
      break;
  }
#ifndef NDEBUG
  if (settingsPages_.settingsFitChecked != &text()) checkSettingsFit();
#endif
  if (settingsHidden(settingsPages_.section)) settingsPages_.section = SettingsSection::General;
  layoutSettingsSection(settingsPages_.section);
}

void Menu::Impl::showStashSettings(bool folders) {
  showPage(Page::Settings);
  settingsPages_.section = SettingsSection::MediaServers;
  if (view_.stash->url.empty()) {
    settingsPages_.servers.addServer();
  } else {
    settingsPages_.servers.manage(view_.stash->kind);
    if (folders) openDialog(Dialog::StashFolders, "");
  }
}

void Menu::Impl::layoutSettingsSection(SettingsSection section) {
  const Strings& t = text();
  PageLayout page(*this, t.settings);
  // By SettingsSection, in its order.
  const std::vector<std::string> all{t.general, t.controlsPage.section, t.movieTv.mediaServers,
                                     t.relay.section, t.scripts.group};
  std::vector<std::string> names;
  std::vector<SettingsSection> shown;
  for (size_t i = 0; i < all.size(); ++i)
    if (const auto each = static_cast<SettingsSection>(i); !settingsHidden(each)) {
      names.push_back(all[i]);
      shown.push_back(each);
    }
  const auto chosen = std::find(shown.begin(), shown.end(), section) - shown.begin();
  page.sections(names, static_cast<int>(chosen), [this, shown](int i) {
    if (settingsPages_.section != shown[i]) leaveSettings(*this);
    if (controls_) controls_->notice.reset();
    settingsPages_.section = shown[i];
    openList_.close();
    dirty_ = true;
  });
  if (section == SettingsSection::MediaServers) {
    layoutMediaServers(page);
    return;
  }
  if (section == SettingsSection::Controls) {
    layoutControls(page);
    return;
  }
  if (section == SettingsSection::Scripts) {
    layoutScriptSettings(page);
    return;
  }
  if (section == SettingsSection::Relay) {
    layoutRelaySettings(page);
    return;
  }

  // The menu: its language, from a list, the file thumbnails, whether it
  // opens tilted with the head, and over 3D video, in front of what is
  // behind it (menu_depth.h) and how near.
  {
    GroupLayout menu = page.group(0, t.groupMenu);
    menu.labelsFor({t.language, t.menuDistance, t.menuNearest});
    const bool open = openList_.is(Dropdown::Language);
    Row language = menu.select(t.language, languageName(languageChoice()), [this] {
      openList_.toggle(Dropdown::Language);
      return MenuCommand{};
    }, open);
    language.control().opens = Dropdown::Language;
    language.tip(t.languageHint);
    if (open) {
      const Button opener = language.control();
      std::vector<Button> entries;
      for (int i = 0; i < languageCount(); ++i)
        entries.push_back(textButton(languageName(i), Icon::None, [this, i] {
          openList_.close();
          return command(MenuCommand::SetLanguage, i)();
        }, i == languageChoice()));
      addDropdownBelow(opener, std::move(entries));
    }
    menu.toggle(t.thumbnails, view_.thumbnails, command(MenuCommand::ToggleThumbnails))
        .tip(t.thumbnailsHint);
    static const Settings defaults;
    const int distance = view_.menuDistance;
    menu.value(t.menuDistance, MenuCommand::SetMenuDistance, distance, value_range::kMenuDistance.least,
               value_range::kMenuDistance.most, metres(distance), value_range::kMenuDistance.step)
        .format([](int v, bool tick) { return metres(v, !tick); })
        .mark(defaults.menuDistance)
        .tip(t.menuDistanceHint);
    menu.toggle(t.menuTilt, view_.menuTilt, command(MenuCommand::ToggleMenuTilt)).tip(t.menuTiltHint);
    menu.toggle(t.menuDepth, view_.menuDepth, command(MenuCommand::ToggleMenuDepth))
        .tip(t.menuDepthHint);
    if (view_.menuDepth) {
      const int nearest = view_.menuNearest;
      menu.value(t.menuNearest, MenuCommand::SetMenuNearest, nearest, value_range::kMenuNearest.least,
                 value_range::kMenuNearest.most, metres(nearest), value_range::kMenuNearest.step)
          .format([](int v, bool tick) { return metres(v, !tick); })
          .mark(defaults.menuNearest)
          .tip(t.menuNearestHint);
    }
  }

  // Appearance: the menu's colour, a preset or (Custom) a hue, brightness
  // and saturation of one's own, then the pointer's, a preset or a hue.
  // Hue is drawn as the colours to choose from. On the Frame, the battery
  // before the strip's Quit. On a PC, the desktop preview.
  {
    const AccentStrings& at = t.accent;
    GroupLayout look = page.group(0, at.group);
    look.labelsFor({at.menu, at.pointer, at.hue, at.brightness, at.saturation});
    look.swatches(at.menu, {at.names, at.names + kAccentCustom + 1}, view_.accent.preset,
                  [](int i) { return command(MenuCommand::SetAccent, i)(); });
    if (view_.accent.preset == kAccentCustom) {
      const int hue = view_.accent.hue, light = view_.accent.brightness;
      const int saturation = view_.accent.saturation;
      // Around the circle: − from 0 goes to 359.
      look.value(at.hue, MenuCommand::SetAccentHue, hue, value_range::kAccentHue.least,
                 value_range::kAccentHue.most, std::to_string(hue) + "°", value_range::kAccentHue.step,
                 command(MenuCommand::SetAccentHue, (hue + 359) % 360),
                 command(MenuCommand::SetAccentHue, (hue + 1) % 360))
          .format(withUnit("°"));
      look.value(at.brightness, MenuCommand::SetAccentBrightness, light, value_range::kPercent.least,
                 value_range::kPercent.most, std::to_string(light) + " %")
          .format(withUnit(" %"))
          .mark(Accent{}.brightness)
          .tip(at.brightnessHint);
      look.value(at.saturation, MenuCommand::SetAccentSaturation, saturation, value_range::kPercent.least,
                 value_range::kPercent.most, std::to_string(saturation) + " %")
          .format(withUnit(" %"));
    }
    std::vector<int> pointers;
    for (int i = 0; i < kAccentPresets; ++i) {
      double c[3];
      pointerSrgb({i, 0}, c);
      pointers.push_back(static_cast<int>(std::lround(c[0] * 255)) << 16 |
                         static_cast<int>(std::lround(c[1] * 255)) << 8 | static_cast<int>(std::lround(c[2] * 255)));
    }
    look.swatches(at.pointer, {at.names, at.names + kAccentCustom + 1}, view_.pointerColour,
                  [](int i) { return command(MenuCommand::SetPointerColour, i)(); }, pointers);
    if (view_.pointerColour == kAccentCustom) {
      const int hue = view_.pointerHue;
      look.value(at.hue, MenuCommand::SetPointerHue, hue, value_range::kAccentHue.least,
                 value_range::kAccentHue.most, std::to_string(hue) + "°", value_range::kAccentHue.step,
                 command(MenuCommand::SetPointerHue, (hue + 359) % 360),
                 command(MenuCommand::SetPointerHue, (hue + 1) % 360))
          .format(withUnit("°"));
    }
    if (kStandaloneHeadset)
      look.toggle(at.battery, view_.headsetBattery, command(MenuCommand::ToggleHeadsetBattery))
          .tip(at.batteryHint);
    else if (view_.desktopPreview.has_value())
      look.toggle(at.desktopPreview, *view_.desktopPreview, command(MenuCommand::ToggleDesktopPreview))
          .tip(at.desktopPreviewHint);
  }

  const bool seating = view_.inRecommendedSeat.has_value();

  // Around the screen: browsing and playback, seating, then passthrough.
  {
    Action resetHeight;
    if (seating)
      resetHeight = {t.resetSeatHeight, t.seatedEyeHeightHint, command(MenuCommand::SetSeatedEyeHeight, 0)};
    GroupLayout view = page.group(1, t.environment, resetHeight);
    const double w = (view.rowWidth() - kit::kSpaceTight) / 2;
    const auto box = view.room(CardGrid::wideHeight(w) - kCardLine);
    for (bool playback : {false, true}) {
      const int chosen = playback ? view_.playbackEnvironment : view_.environment;
      const double x = box.x + (playback ? w + kit::kSpaceTight : 0);
      Button& b = environmentCard(chosen, x, box.y, w, box.h);
      b.raised = true;
      b.byline = std::move(b.label);
      b.label = playback ? t.playbackEnvironment : t.browsingEnvironment;
      b.action = [this, playback] {
        showEnvironments(playback);
        return MenuCommand{};
      };
    }
    if (seating) {
      const bool seated = *view_.inRecommendedSeat;
      Button& seat = view.button(seated ? t.inRecommendedSeat : t.useRecommendedSeat,
                                 command(MenuCommand::UseRecommendedSeat)).control();
      seat.icon = Icon::StarFilled;
      seat.w = view.rowWidth() - kit::kSpace;
      seat.bare = seat.disabled = seated;
      constexpr auto range = value_range::kSeatedEyeHeight;
      const auto cm = signedWithUnit(" cm");
      view.value(t.seatedEyeHeight, MenuCommand::SetSeatedEyeHeight, view_.seatedEyeHeight,
                 range.least, range.most, cm(view_.seatedEyeHeight, false), range.step)
          .format(cm)
          .mark(0)
          .tip(t.seatedEyeHeightHint);
    }
    const AutoPassthroughStrings& pt = t.autoPassthrough;
    // Only where the room can show: the runtime blends the eye images over
    // it, or on a PC whose runtime doesn't, the room is drawn in key green
    // (its switch shows only there).
    const bool available = view_.passthroughAvailable;
    if (kStandaloneHeadset || available)
      view.toggle(pt.setting, view_.autoPassthrough && available,
                  command(MenuCommand::ToggleAutoPassthrough))
          .tip(available ? pt.hint : pt.unavailable)
          .disable(!available);
    if (!kStandaloneHeadset && !view_.opacityApplies)
      view.toggle(pt.keyGreen, view_.keyGreen, command(MenuCommand::ToggleKeyGreen))
          .tip(pt.keyGreenHint);
  }

  {
    GroupLayout playback = page.group(1, t.groupPlayback);
    playback.toggle(t.showEndTime, view_.showEndTime, command(MenuCommand::ToggleEndTime));
    playback.toggle(t.resume, view_.resume, command(MenuCommand::ToggleResume)).tip(t.resumeHint);
    const int mode = !view_.seekPreview ? 0 : view_.seekPreview3d ? 2 : 1;
    Row preview = playback.choice(t.seekPreview, {t.off, t.streamFlat, t.movieTv.threeD}, mode, [this](int i) {
      if (i && (i == 2) != view_.seekPreview3d) queueCommand({MenuCommand::ToggleSeekPreview3d});
      if ((i != 0) != view_.seekPreview) queueCommand({MenuCommand::ToggleSeekPreview});
      return MenuCommand{};
    });
    if (kStandaloneHeadset) preview.tip(t.seekPreviewHintFrame);
    playback.toggle(t.scripts.use, view_.scripts.enabled, command(MenuCommand::ToggleScripts)).tip(t.scripts.useHint);
  }

  layoutAppLockGroup(page);
  layoutHelpGroup(page, 2);

  // Remote control (deo_remote.h): the switch; while on, this device's
  // address and port, for the other app, and how many are connected.
  {
    const RemoteControlStrings& rt = t.remoteControl;
    GroupLayout remote = page.group(2, rt.group);
    Row use = remote.toggle(rt.use, view_.remoteControl, command(MenuCommand::ToggleRemoteControl));
    if (view_.remoteControl) {
      remote.note(rt.hint);
      using Link = RemoteControlStatus::Link;
      const RemoteControlStatus& s = view_.remoteControlStatus;
      const Lamp lamp = s.link == Link::Listening   ? (s.clients > 0 ? Lamp::Ok : Lamp::None)
                        : s.link == Link::Starting  ? Lamp::Busy
                        : s.link == Link::Off       ? Lamp::None
                                                    : Lamp::Failed;
      remote.status(lamp, remoteControlText(rt, s));
    } else {
      use.tip(rt.hint);
    }
  }
}

void Menu::Impl::updateEnvironmentPictures(Impl& m, const MenuView&) {
  auto& cards = m.settingsPages_.cards;
  if (cards.loading.take(cards.images)) m.browserChanged();
}

Menu::Impl::Button& Menu::Impl::environmentCard(int value, double x, double y, double w, double h) {
  auto& cards = settingsPages_.cards;
  if (cards.images.empty() && !cards.loading.running()) {
    cards.loading.start([] {
      runInBackground(Background::Decoding);
      std::vector<SettingsPages::Picture> images(kEnvironmentCount);
      for (int i = 0; i < kEnvironmentCount; ++i) {
        const auto& card = kEnvironmentCards[i];
        auto& image = images[static_cast<int>(card.environment)];
        int w, h;
        if (!card.jpeg || !decodeJpeg({reinterpret_cast<const char*>(card.jpeg), card.size}, image.pixels, w, h))
          continue;
        image.surface.reset(cairo_image_surface_create_for_data(reinterpret_cast<unsigned char*>(image.pixels.data()),
                                                                CAIRO_FORMAT_RGB24, w, h, w * 4),
                            cairo_surface_destroy);
      }
      return images;
    });
  }
  Button& b = buttons_.emplace_back(Button{kBrowser, x, y, w, h});
  b.radius = kCardCorner;
  b.card = true;
  b.look = value < 0 ? view_.environment : value;
  b.label = value < 0 ? text().sameAsBrowsing : text().environments[value];
  return b;
}

void Menu::Impl::showEnvironments(bool playback) {
  showPage(Page::Environments);
  settingsPages_.choosingPlayback = playback;
  const int chosen = playback ? view_.playbackEnvironment : view_.environment;
  int card = 0;  // Same as browsing comes after them all
  while (card < kEnvironmentCount && static_cast<int>(kEnvironmentCards[card].environment) != chosen) ++card;
  list_.setPosition(card / kGalleryColumns);
}

void Menu::Impl::layoutEnvironments() {
  const auto& t = text();
  const bool playback = settingsPages_.choosingPlayback;
  PageLayout page(*this, t.environment);
  page.sections({t.browsingEnvironment, t.playbackEnvironment}, playback,
                [this](int i) { showEnvironments(i == 1); });
  page.back([this] {
    showSettings();
    return MenuCommand{};
  });
  contentEdges();
  list_.top = kBrowserToolsY;
  list_.bottom = kListBottom;
  CardGrid::layout(*this, kEnvironmentCount + playback, kContentLeft, kGalleryColumns, kGalleryGap,
      [](double w) { return CardGrid::wideHeight(w) - 2 * kCardLine; },
      [&](int i, CardGrid::Cell cell) {
        const int value = i == kEnvironmentCount ? -1 : static_cast<int>(kEnvironmentCards[i].environment);
        Button& b = environmentCard(value, cell.x, cell.y, cell.w, cell.h);
        b.scrolls = true;
        b.selected = value == (playback ? view_.playbackEnvironment : view_.environment);
        b.action = command(playback ? MenuCommand::SetPlaybackEnvironment : MenuCommand::SetEnvironment, value);
      });
}

void Menu::Impl::layoutSubtitles(PageLayout& page) {
  const Strings& t = text();

  // Subtitles: below the picture (2D video's), their size and height, then
  // their distance or curve.
  {
    GroupLayout subtitles = page.group(2, t.subtitles);
    const bool inPicture = subtitleInPicture(view_);
    subtitles.labelsFor({t.subtitleSize, t.subtitleRaise, t.subtitleDistance});
    subtitles
        .toggle(t.subtitles3d, view_.floatingSubtitles && !inPicture,
                command(MenuCommand::ToggleFloatingSubtitles))
        .tip(inPicture ? t.subtitlesInPicture : "")
        .disable(inPicture);
    const int size = view_.subtitleSize, raise = view_.subtitleRaise;
    const int distance = view_.subtitleDistance;
    static const Settings defaults;
    subtitles
        .value(t.subtitleSize, MenuCommand::SetSubtitleSize, size, value_range::kSubtitleSize.least,
               value_range::kSubtitleSize.most, std::to_string(size) + " %",
               value_range::kSubtitleSize.step)
        .format(withUnit(" %"))
        .mark(defaults.subtitleSize);
    subtitles
        .value(t.subtitleRaise, MenuCommand::SetSubtitleRaise, raise,
               value_range::kSubtitleRaise.least, value_range::kSubtitleRaise.most,
               std::to_string(raise), value_range::kSubtitleRaise.step);
    // One row for either kind of video: the column has no room for both.
    if (view_.format.projection != Projection::Flat) {
      subtitles
          .value(t.subtitleDistance, MenuCommand::SetSubtitleDistance, distance,
                 value_range::kSubtitleDistance.least, value_range::kSubtitleDistance.most,
                 metres(distance), value_range::kSubtitleDistance.step)
          .format([](int v, bool tick) { return metres(v, !tick); })
          .mark(defaults.subtitleDistance);
    } else {
      // Only for text below the picture, on a curved screen (a room's is flat).
      const bool curves = view_.screen.curvePercent > 0 && !view_.fixedScreen && !inPicture &&
                          (view_.floatingSubtitles || view_.format.stereo != StereoLayout::Mono);
      subtitles
          .toggle(t.subtitlesCurved, view_.curvedSubtitles && curves,
                  command(MenuCommand::ToggleCurvedSubtitles))
          .disable(!curves);
    }
  }
}

const char* Menu::Impl::skipModeLabel(SkipMode mode) const {
  switch (mode) {
    case SkipMode::Floating: return text().skipFloating;
    case SkipMode::Bar: return text().skipBar;
    case SkipMode::Automatic: return text().skipAutomatic;
    case SkipMode::Off: return text().off;
  }
  return "";
}

std::vector<Menu::Impl::Button> Menu::Impl::skipModeOptions(SkipMode current, MenuCommand::Type type,
                                                           const std::string& server) {
  std::vector<Button> entries;
  for (auto mode : kSkipModes) {
    const bool chosen = mode == current;
    auto pick = [this, type, server, mode, chosen] {
      openList_.close();
      return chosen ? MenuCommand{} : MenuCommand{type, 0, server, static_cast<int>(mode)};
    };
    auto b = textButton(skipModeLabel(mode), Icon::None, pick, chosen);
    if (mode == SkipMode::Floating) b.tooltip = text().skipFloatingHint;
    entries.push_back(std::move(b));
  }
  return entries;
}

// Help: What's new (if this build has notes for this device), and the logs
// and settings saved or sent for a bug report.
void Menu::Impl::layoutHelpGroup(PageLayout& page, int column) {
  using State = DiagnosticsExport::State;
  const DiagnosticsStrings& t = text().diagnostics;
  const State state = view_.diagnostics;
  const bool busy = state == State::Saving || state == State::Sending;
  static const bool notes = !allReleaseNotes().empty();
  std::vector<Action> actions;
  const char* label = state == State::Saving ? t.saving : state == State::Sending ? t.sending : t.title;
  actions.push_back({label, t.hint, [this] {
                       openDialog(hasRelayLogs() && !hides("relay") ? Dialog::DiagnosticsWithRelay : Dialog::Diagnostics, "");
                       return MenuCommand{};
                     }, busy});
  if (notes)
    actions.push_back({text().whatsNew.title, "", [this] {
                         showWhatsNew(allReleaseNotes());
                         return MenuCommand{};
                       }});
  GroupLayout help = page.group(column, t.group);
  help.buttons(actions);
  switch (state) {
    case State::Idle:
      if (view_.crashedLastRun) help.note(t.crashedHint, true);
      break;
    case State::Saving: case State::Sending: break;
    case State::Saved: {
      char saved[512];
      std::snprintf(saved, sizeof(saved), t.saved, view_.diagnosticsResult.c_str());
      help.note(saved, true);
      break;
    }
    case State::Sent: {
      // Give the code its own large, unbroken label until the next export.
      const GroupLayout::Box row = help.room(2 * kit::kNoteLine);
      const double codeW = textWidth(view_.diagnosticsResult, kit::kTitleSize, false) + kit::kSpace;
      const double noteW = row.w - 2 * kit::kSpace - codeW;
      const int lines = wrappedLines(t.sent, noteW, kit::kNoteSize, 2);
      addLabel(row.x + kit::kSpace, row.y, codeW, row.h, view_.diagnosticsResult, kit::kTitleSize);
      addLabel(row.x + kit::kSpace + codeW, row.y, noteW, row.h, t.sent, kit::kNoteSize, true, lines);
      break;
    }
    case State::Failed: help.note(t.failed, true); break;
    case State::SendFailed: help.note(t.sendFailed, true); break;
    case State::TooLarge: help.note(t.tooLarge, true); break;
    case State::Limited: help.note(t.limited, true); break;
  }
}

#ifndef NDEBUG
// Both sections with every row that can show at once, laid out and taken
// away again.
void Menu::Impl::checkSettingsFit() {
  settingsPages_.settingsFitChecked = &text();
  const MenuView saved = view_;
  const OpenList openList = openList_;
  const PageHead head = pageHead_;
  const size_t buttons = buttons_.size(), groups = groups_.size();

  MenuView& v = view_;
  // General: custom colours, a cinema seat, remote control and a saved report.
  v.pointerColour = kAccentCustom;
  v.accent.preset = kAccentCustom;
  v.menuDepth = true;
  v.inRecommendedSeat = false;
  v.diagnostics = DiagnosticsExport::State::Saved;
  v.diagnosticsResult = "videoframevr-diagnostics-20261116-214032.zip";
  v.remoteControl = true;
  v.remoteControlStatus = {RemoteControlStatus::Link::Listening, "192.168.100.200", 8};
  openList_.close();
  fitCase_ = " (General, every row)";
  layoutSettingsSection(SettingsSection::General);
  // The connected library's details, without disturbing the current selection.
  {
    auto servers = std::exchange(settingsPages_.servers, {});
    StashSettings sample;
    sample.enabled = true;
    sample.url = "https://server.example.com:9999";
    settingsPages_.servers.manage(sample.kind);
    fitCase_ = " (Media servers, every row)";
    PageLayout page(*this, text().settings);
    StashSettingsShown shown;
    shown.connected = shown.firstSync = true;
    shown.state = text().stashSetup.connecting;
    StashPages::manageServer(*this, page, sample, shown);
    settingsPages_.servers = std::move(servers);
  }
  // Funscripts: on, an address, the longest state.
  v.scripts.enabled = true;
  v.scripts.address = "192.168.100.200:12345";
  v.scriptStatus.link = ScriptLink::NoDevice;
  fitCase_ = " (Funscripts, every row)";
  layoutSettingsSection(SettingsSection::Scripts);
  // Relay: pairing, and three PCs to choose from, with a long name
  // a PC could give.
  v.relay = true;
  using Link = RelayStatus::Link;
  const std::string pc = "Workstation-Livingroom-2026";
  v.relayStatus = {Link::ShowingCode, pc, RelayStatus::Code::Entry, std::nullopt, {}, {}, "a", {}, false};
  fitCase_ = " (Relay, pairing)";
  layoutSettingsSection(SettingsSection::Relay);
  v.relayStatus = {Link::Looking, {}, {}, std::nullopt, {{"a", pc}, {"b", pc}, {"c", pc}},
                   {{"d", pc}, {"e", pc}, {"f", pc}}, {}, "a", true};
  fitCase_ = " (Relay, several found)";
  layoutSettingsSection(SettingsSection::Relay);
  // Controls: every controller type as a list (its longest), with the
  // notice, on a page of its own so the one shown keeps its state.
  std::unique_ptr<ControlsPage> controls = std::move(controls_);
  controls_ = std::make_unique<ControlsPage>();
  for (int type = 0; type < kControllerTypes; ++type)
    for (bool grip : {false, true}) {
      v.controls.type = static_cast<ControllerType>(type);
      const LayoutControl& first = controllerLayout(v.controls.type).controls.front();
      controls_->type = v.controls.type;
      controls_->view = grip ? ControlsPage::View::Grip : ControlsPage::View::Buttons;
      controls_->notice =
          ControlsPage::JobNotice{{v.controls.type, first.hand, first.control, grip}, Job::Menu, Job::None, 0};
      fitCase_ = grip ? " (Controls, every type, with grip held)" : " (Controls, every type)";
      layoutSettingsSection(SettingsSection::Controls);
    }
  // ... and each type's gestures, as many as there can be, with a notice.
  for (int type = 0; type < kControllerTypes; ++type)
    for (const bool eitherFirst : {false, true}) {
      v.controls.type = static_cast<ControllerType>(type);
      const GestureMap gestures = fullestGestures(v.controls.type, eitherFirst);
      v.controls.gestures = &gestures;
      const std::vector<Gesture>& list = v.controls.gestures->list(v.controls.type);
      controls_->type = v.controls.type;
      controls_->view = ControlsPage::View::Gestures;
      controls_->notice.reset();
      if (!list.empty())
        controls_->notice = ControlsPage::GestureNotice{list.back(), list.back().value, list.back().value, ""};
      fitCase_ = eitherFirst ? " (Controls, every type, gestures, Either first)" : " (Controls, every type, gestures)";
      layoutSettingsSection(SettingsSection::Controls);
    }
  controls_ = std::move(controls);
  fitCase_ = nullptr;

  buttons_.erase(buttons_.begin() + static_cast<std::ptrdiff_t>(buttons), buttons_.end());
  groups_.erase(groups_.begin() + static_cast<std::ptrdiff_t>(groups), groups_.end());
  pageHead_ = head;
  view_ = saved;
  openList_ = openList;
}
#endif

// The update dialog: a newer release of the managed GitHub install, of the
// Relay on this Frame or of both, and once the user updates, how that goes.
// The check itself never shows.
void Menu::Impl::layoutUpdateDialog(DialogLayout& dialog) {
  using State = ReleaseUpdate::State;
  using Phase = RelayInstallStatus::Phase;
  using Ink = DialogLayout::Ink;
  const State state = view_.releaseUpdate;
  const RelayInstallStatus& relay = view_.relayStatus.install;
  const ReleaseUpdateStrings& t = text().releaseUpdate;
  const bool app = view_.appUpdateShown();
  const bool relayOffered = relay.updateOffered();
  const bool relayMoving = relay.active() && (relay.phase == Phase::Downloading || relay.phase == Phase::Verifying);
  const bool relayStaged = relay.phase == Phase::Staged && !relay.version.empty();
  const bool relayShown = relayOffered || (relayMoving && !view_.relayAutoUpdate) || (relayStaged && !app);
  // The app's release goes by its tag alone, as long as Relay isn't beside it.
  const std::string name = !app ? std::string(text().relay.section) + " " + relay.version
                           : relayShown ? std::string(kAppTitle) + " " + view_.releaseVersion
                                        : view_.releaseVersion;
  dialog.title(t.notice);
  const bool cannotStart = app && state == State::CannotStart;
  if (cannotStart)
    dialog.line(stashPrinted(t.cannotStart, name), Ink::Warn);
  else if (app)
    dialog.line(stashPrinted(state == State::Ready ? t.ready : t.offer, name));
  if (relayStaged && !app)
    dialog.line(stashPrinted(text().relay.staged, relay.version));
  else if (relayShown)
    dialog.line(stashPrinted(text().relay.available, relay.version, relay.mib));
  // With both, how the app's goes: Relay's is a small part of the wait.
  const bool failed = app ? state == State::DownloadFailed || cannotStart : relayOffered && relay.phase != Phase::Offer;
  const bool moving = app ? state == State::Downloading : relayMoving;
  const bool restarting = app && state == State::Restarting;
  if (failed && !cannotStart)
    dialog.line(t.downloadFailed, Ink::Warn);
  else if (restarting)
    dialog.line(stashPrinted(t.restarting, name), Ink::Strong, 3, true);
  else if (moving) {
    const uint64_t received = app ? view_.updateReceived : relay.percent, total = app ? view_.updateTotal : 100;
    dialog.line(stashPrinted(total && received == total ? t.installing : t.downloading, name),
                Ink::Strong, 3, true);
    if (total) {
      dialog.room(kit::kSliderTrackH + 2 * kit::kSpaceTight, [this, received, total](double x, double y, double w) {
        dialogShown_.barX = x, dialogShown_.barY = y + kit::kSpaceTight, dialogShown_.barW = w;
        dialogShown_.barAt = static_cast<double>(received) / total;
      });
      if (app) dialog.line(sizeText(received) + " / " + sizeText(total));
    }
  }
  auto close = [this] {
    closeDialog();
    return MenuCommand{};
  };
  if (app ? state == State::Ready : !relayOffered && !relayMoving) {
    dialog.button(textButton(text().whatsNew.close, Icon::None, close, true));
    return;
  }
  const bool busy = moving || restarting;
  Button later = textButton(failed ? text().whatsNew.close : t.notNow, Icon::None, close);
  later.disabled = busy;
  dialog.button(later);
  Button go = textButton(failed ? t.tryAgain : t.updateNow, Icon::None, [this, app, relayOffered] {
    if (app && relayOffered) queueCommand({MenuCommand::InstallRelay});
    return MenuCommand{app ? MenuCommand::DownloadReleaseUpdate : MenuCommand::InstallRelay};
  }, true);
  go.disabled = busy;
  dialog.button(go);
}

// The settings pages: they share the browser's Settings source.
bool Menu::Impl::settingsShown() const { return page_ == Page::Settings || page_ == Page::Environments || page_ == Page::AppLock; }
