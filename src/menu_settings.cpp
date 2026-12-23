#include "menu_parts.h"

#include "menu_controls.h"
#include "menu_relay.h"
#include "menu_stash.h"
#include "platform.h"
#include "settings.h"
#include "value_ranges.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

// Settings: a page of sections, built from the menu's parts.
//   General: the menu and its colour, the view, playback, the app lock
//   (menu_app_lock.cpp), subtitles, Help.
//   Controls: what the controllers' buttons do (menu_controls.cpp).
//   Stash / XBVR: which media server is used, its server and folders, how
//   it syncs, and sending to it (menu_stash_settings.cpp).
//   Funscripts: played on a device through Intiface (menu_scripts.cpp).
//   Relay: pairing and choosing a PC.
//   Movie and TV servers: sign-in and saved servers (menu_movietv_settings.cpp).
// Video settings (menu_video_settings.cpp) and stereo focus (menu_focus.cpp)
// are tabs of the playback strip and show without the sources column. The
// page never scrolls (the debug fit check says where it would).

namespace {

constexpr int kRelayCodeSize = 44;  // the pairing code, larger than a page's title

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

// One of Relay's sentences with a name in it.
std::string named(const char* sentence, const std::string& name) {
  char text[512];
  std::snprintf(text, sizeof(text), sentence, name.c_str());
  return text;
}

}  // namespace

// An editor can take over the page's keyboard while its panel is open.
const Menu::Impl::PageText* Menu::Impl::pageText() const {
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
  if (m.settingsPages_.section == SettingsSection::MovieTv) m.leaveMovieTvSettings();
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
    case SettingsPanel::SendPanel:
      if (stashMenu_ && StashPages::layoutSendPanel(*this)) return;
      break;
    case SettingsPanel::Sections:
      break;
  }
#ifndef NDEBUG
  if (settingsPages_.settingsFitChecked != &text()) checkSettingsFit();
#endif
  layoutSettingsSection(settingsPages_.section);
}

void Menu::Impl::showStashSettings() {
  showPage(Page::Settings);
  settingsPages_.section = SettingsSection::Stash;
}

void Menu::Impl::layoutSettingsSection(SettingsSection section, const StashSettingsShown* stash) {
  const Strings& t = text();
  PageLayout page(*this, t.settings);
  // Name the server sections for all the services in this build.
  // By SettingsSection, in its order.
  std::vector<std::string> names{t.general, t.controlsPage.section, mediaServerNames(), t.scripts.group,
                                 t.relay.section};
  if (!view_.movieTv->services.empty()) names.push_back(movieTvServiceNames(*view_.movieTv));
  page.sections(names, static_cast<int>(section), [this](int i) {
    if (static_cast<int>(settingsPages_.section) != i) leaveSettings(*this);
    if (controls_) controls_->notice.reset();
    settingsPages_.section = static_cast<SettingsSection>(i);
    openList_.close();
    dirty_ = true;
  });
  if (section == SettingsSection::MovieTv) {
    layoutMovieTvSettings(page);
    return;
  }
  if (section == SettingsSection::Controls) {
    layoutControls(page);
    return;
  }
  if (section == SettingsSection::Stash) {
    StashPages::layoutSettings(*this, page, stash ? *stash : StashPages::settingsShown(*this));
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
#ifndef NDEBUG
  const bool checking = fitCase_ != nullptr;
#else
  constexpr bool checking = false;
#endif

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

  // With a seat, a downloads drive and the extra platform row (decoder
  // or key green), use the smaller gaps to keep App lock on the page.
  const bool drives = offline_ && !offline_->drives().empty();
  const bool seating = view_.inRecommendedSeat.has_value();
  const bool tight = seating && (drives || checking) && (kStandaloneHeadset || !view_.opacityApplies);

  // Around the screen: browsing and playback, seating, then passthrough.
  {
    Action resetHeight;
    if (seating)
      resetHeight = {t.resetSeatHeight, t.seatedEyeHeightHint, command(MenuCommand::SetSeatedEyeHeight, 0)};
    GroupLayout view = page.group(1, t.environment, resetHeight);
    view.labelsFor({t.browsingEnvironment, t.playbackEnvironment});
    auto environment = [&](const char* label, Dropdown list, int chosen, MenuCommand::Type type) {
      auto name = [&](int i) { return i < 0 ? t.sameAsBrowsing : t.environments[i]; };
      const bool open = openList_.is(list);
      Row row = view.select(label, name(chosen), [this, list] {
        openList_.toggle(list);
        return MenuCommand{};
      }, open);
      row.control().opens = list;
      if (!open) return;
      const Button opener = row.control();
      std::vector<Button> entries;
      const int first = list == Dropdown::PlaybackEnvironment ? -1 : 0;
      for (int i = first; i < kEnvironmentCount; ++i)
        entries.push_back(textButton(name(i), Icon::None, [this, type, i] {
          openList_.close();
          return command(type, i)();
        }, i == chosen));
      // List the indoor cinemas by size without changing command values.
      std::swap(entries[static_cast<int>(Environment::Cinema) - first],
                entries[static_cast<int>(Environment::IndependentCinema) - first]);
      addDropdownBelow(opener, std::move(entries));
    };
    environment(t.browsingEnvironment, Dropdown::Environment, view_.environment, MenuCommand::SetEnvironment);
    environment(t.playbackEnvironment, Dropdown::PlaybackEnvironment, view_.playbackEnvironment,
                MenuCommand::SetPlaybackEnvironment);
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
    view.toggle(pt.setting, view_.autoPassthrough && available,
                command(MenuCommand::ToggleAutoPassthrough))
        .tip(available ? pt.hint : pt.unavailable)
        .disable(!available);
    if (!kStandaloneHeadset && !view_.opacityApplies)
      view.toggle(pt.keyGreen, view_.keyGreen, command(MenuCommand::ToggleKeyGreen))
          .tip(pt.keyGreenHint);
  }

  // Playback: resuming where videos were left, the performance readout,
  // and the drive offline downloads go to (menu_offline.cpp), from a list.
  {
    if (tight) page.tightGap(1);
    GroupLayout playback = page.group(1, t.groupPlayback);
    playback.toggle(t.resume, view_.resume, command(MenuCommand::ToggleResume)).tip(t.resumeHint);
    if (kStandaloneHeadset)
      playback
          .toggle(t.decoderBusy.setting, view_.freeDecoder, command(MenuCommand::ToggleFreeDecoder))
          .tip(t.decoderBusy.settingHint);
    playback
        .toggle(t.showPerformance, view_.showPerformance,
                command(MenuCommand::ToggleShowPerformance))
        .tip(t.showPerformanceHint);
    if (drives || checking) {
      playback.labelsFor({t.offline.setting});
      const bool open = drives && openList_.is(Dropdown::DownloadsTo);
      Row row = playback.select(t.offline.setting,
                                drives ? driveName(downloadRoot(), false) : std::string(),
                                [this] {
                                  openList_.toggle(Dropdown::DownloadsTo);
                                  return MenuCommand{};
                                },
                                open);
      if (drives) row.control().opens = Dropdown::DownloadsTo;
      row.tip(t.offline.settingHint);
      if (open) {
        const Button opener = row.control();
        const std::string chosen = downloadRoot();
        std::vector<Button> entries;
        for (const Offline::Drive& d : offline_->drives())
          entries.push_back(textButton(driveName(d, false), Icon::None, [this, root = d.root] {
            openList_.close();
            MenuCommand c;
            c.type = MenuCommand::SetDownloadsTo;
            c.path = root;
            return c;
          }, d.root == chosen));
        addDropdownBelow(opener, std::move(entries), true);
      }
    }
  }

  // The controllers: their vibration, and their models beside the menu.
  {
    if (tight) page.tightGap(1);
    GroupLayout controllers = page.group(1, t.groupControllers);
    controllers.toggle(t.vibration, view_.vibration, command(MenuCommand::ToggleVibration))
        .tip(t.vibrationHint);
    controllers
        .toggle(t.showControllerModels, view_.showControllerModels,
                command(MenuCommand::ToggleControllerModels))
        .tip(t.showControllerModelsHint);
  }
  if (tight) page.tightGap(1);
  layoutAppLockGroup(page);

  // While Help has a report or a crash notice, keep the Frame's preview
  // cost in the tooltip to leave room for the result below Remote control.
  const bool report = view_.crashedLastRun || view_.diagnostics != DiagnosticsExport::State::Idle;
  {
    GroupLayout preview = page.group(2, t.seekPreview);
    std::string hint = t.seekPreviewHint;
    if (kStandaloneHeadset && report) hint += std::string("\n") + t.seekPreviewHintFrame;
    preview.toggle(t.seekPreviewShow, view_.seekPreview, command(MenuCommand::ToggleSeekPreview))
        .tip(hint);
    if (kStandaloneHeadset && !report) preview.note(t.seekPreviewHintFrame);
    preview.toggle(t.seekPreview3d, view_.seekPreview3d, command(MenuCommand::ToggleSeekPreview3d))
        .tip(t.seekPreview3dHint)
        .disable(!view_.seekPreview);
  }

  // Subtitles: floating (2D video's), their size, height and distance.
  {
    if (report) page.tightGap(2);
    GroupLayout subtitles = page.group(2, t.subtitles);
    subtitles.labelsFor({t.subtitleSize, t.subtitleRaise, t.subtitleDistance});
    subtitles
        .toggle(t.subtitles3d, view_.floatingSubtitles,
                command(MenuCommand::ToggleFloatingSubtitles))
        .tip(t.subtitles3dHint);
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
               std::to_string(raise), value_range::kSubtitleRaise.step)
        .tip(t.tipSubtitleRaise);
    subtitles
        .value(t.subtitleDistance, MenuCommand::SetSubtitleDistance, distance,
               value_range::kSubtitleDistance.least, value_range::kSubtitleDistance.most,
               metres(distance), value_range::kSubtitleDistance.step)
        .format([](int v, bool tick) { return metres(v, !tick); })
        .mark(defaults.subtitleDistance);
  }

  // Remote control (deo_remote.h): the switch; while on, this device's
  // address and port, for the other app, and how many are connected.
  {
    const RemoteControlStrings& rt = t.remoteControl;
    if (report) page.tightGap(2);
    GroupLayout remote = page.group(2, rt.group);
    remote.toggle(rt.use, view_.remoteControl, command(MenuCommand::ToggleRemoteControl)).tip(rt.hint);
    if (view_.remoteControl) {
      using Link = RemoteControlStatus::Link;
      const RemoteControlStatus& s = view_.remoteControlStatus;
      const Lamp lamp = s.link == Link::Listening   ? (s.clients > 0 ? Lamp::Ok : Lamp::None)
                        : s.link == Link::Starting  ? Lamp::Busy
                        : s.link == Link::Off       ? Lamp::None
                                                    : Lamp::Failed;
      remote.status(lamp, remoteControlText(rt, s));
    } else {
      remote.note(rt.hint);
    }
  }
  if (report) page.tightGap(2);
  layoutHelpGroup(page, 2);
}

// VideoFrameVR Relay (relay_link.h), a program on the PC as Stash or
// XBVR and Intiface Central are, with a section of its own as they have: the
// switch; while on, where the link stands in one line, the code to confirm
// while pairing, the PCs to choose from, and Forget once paired.
void Menu::Impl::layoutRelaySettings(PageLayout& page) {
  using Link = RelayStatus::Link;
  const RelayStrings& t = text().relay;
  const std::string app = t.name;
  GroupLayout group = page.group(0, app);
  group.toggle(named(t.use, app), view_.relay, command(MenuCommand::ToggleRelay)).tip(named(t.hint, app));
  if (!view_.relay) {
    group.note(named(t.hint, app));
    return;
  }
  const RelayStatus& s = view_.relayStatus;
  if (s.confirmStop) {
    group.note(t.confirmStop, true);
    group.buttons({{text().cancel, "", [] { return MenuCommand{MenuCommand::ToggleRelay, 0, {}, 2}; }},
                   {t.stopVideo, "", [] { return MenuCommand{MenuCommand::ToggleRelay, 0, {}, 1}; }}});
    return;
  }
  const std::string pc = s.onDevice ? t.local : s.name.empty() ? app : s.name;
  const Action cancel{text().cancel, "", command(MenuCommand::ChooseRelay)};
  const Action retry{text().network.tryAgain, "", command(MenuCommand::PairRelayAgain)};
  switch (s.link) {
    case Link::Off:
    case Link::Looking:
      if (s.selected.empty() && !s.saved.empty())
        group.status(Lamp::None, s.install.phase == RelayInstallStatus::Phase::Unavailable ?
                     named(t.several, app) : t.chooseRelay, {retry});
      else if (!s.selected.empty())
        group.status(s.notFound ? Lamp::Failed : Lamp::Busy, named(s.notFound ? t.notFound : t.looking, pc),
                     {retry, cancel});
      else if (s.install.phase != RelayInstallStatus::Phase::Unavailable) group.status(Lamp::None, t.chooseRelay);
      else if (!s.found.empty()) group.status(Lamp::None, named(t.several, app));
      else if (s.notFound) group.status(Lamp::Failed, named(t.notFound, pc));
      else group.status(Lamp::Busy, named(t.looking, pc));
      break;
    case Link::Connecting: group.status(Lamp::Busy, named(t.connecting, pc), {cancel}); break;
    case Link::ShowingCode: {
      group.status(Lamp::Busy, named(t.pairing, pc), {cancel});
      // The code, large, as Relay shows it.
      const GroupLayout::Box box = group.room(kit::kRowH + kit::kSpaceTight);
      std::string code;
      for (char digit : s.code) {
        if (!code.empty()) code += "\u2009";
        code += digit;
      }
      addLabel(box.x + kit::kSpace, box.y, box.w - 2 * kit::kSpace, box.h, code, kRelayCodeSize);
      group.note(named(t.confirm, app), true);
      break;
    }
    case Link::Connected: group.status(Lamp::Ok, named(t.connected, pc)); break;
    case Link::WaitingToRetry: group.status(Lamp::Busy, named(t.lost, pc), {retry, cancel}); break;
    case Link::Refused:
      group.status(Lamp::Failed, s.refusal ? (s.refusal->empty() ? named(t.refused, pc) : *s.refusal) : t.timedOut,
                   {{t.tryAgain, "", command(MenuCommand::PairRelayAgain)}, cancel});
      break;
  }
  if (s.saveFailed) {
    group.status(Lamp::Failed, t.saveFailed);
    group.button(text().network.tryAgain, command(MenuCommand::RetryRelaySave));
  }
  if (s.link == Link::Connected && !s.onDevice) layoutRelaySharing(page);
  // Keep names in the wrapping part of each row. Actions carry the id,
  // never a position that discovery could change under the pointer.
  auto computers = [&](bool saved, const std::vector<RelayStatus::Found>& pcs, size_t& index) {
    if (pcs.empty()) {
      index = 0;
      return;
    }
    GroupLayout list = page.group(saved ? 1 : 2, saved ? t.savedPcs : t.newPcs);
    constexpr size_t perPage = 3;
    const size_t last = (pcs.size() - 1) / perPage;
    index = std::min(index, last);
    for (size_t i = index * perPage; i < std::min(pcs.size(), (index + 1) * perPage); ++i) {
      const auto& item = pcs[i];
      const bool selected = item.id == s.selected;
      auto send = [id = item.id](MenuCommand::Type type) {
        return [id, type] {
          MenuCommand c{type};
          c.path = id;
          return c;
        };
      };
      std::vector<Action> actions;
      if (!selected)
        actions.push_back({!saved ? t.pair : item.pairAgain ? t.tryAgain : text().network.connect,
                           item.name, send(MenuCommand::ChooseRelay)});
      else if (s.link == Link::Connected && item.id != s.preferred)
        actions.push_back({t.prefer, item.name, send(MenuCommand::ChooseRelay)});
      if (saved) actions.push_back({t.forget, t.forgetHint, send(MenuCommand::ForgetRelay)});
      const Lamp lamp = !selected ? Lamp::None : s.link == Link::Connected ? Lamp::Ok
                                              : s.link == Link::Refused ? Lamp::Failed : Lamp::Busy;
      const auto name = item.id == s.preferred ? named(t.preferred, item.name) : item.name;
      list.status(lamp, item.pending ? named(t.pending, name) : name, actions);
    }
    if (last) {
      auto turn = [this, &index](size_t to) {
        return [this, &index, to] {
          index = to;
          dirty_ = true;
          return MenuCommand{};
        };
      };
      list.buttons({{text().back, "", turn(index ? index - 1 : 0), !index},
                    {t.morePcs, "", turn(index + 1), index == last}});
    }
  };
  computers(true, s.saved, settingsPages_.savedPcsPage);
  computers(false, s.found, settingsPages_.newPcsPage);
  if (s.local != RelayStatus::Local::Hidden) layoutLocalRelay(page);
}

void Menu::Impl::layoutLocalRelay(PageLayout& page) {
  using Local = RelayStatus::Local;
  using Sync = RelayStatus::Sync;
  using Tools = RelayStatus::Tools;
  const auto& s = view_.relayStatus;
  const auto& t = text().relay;
  auto group = page.group(2, t.local);
  if (s.install.installed.empty()) {
    layoutRelayInstall(group);
    return;
  }
  if (s.local == Local::Stopping) {
    group.status(Lamp::Busy, text().loading);
    return;
  }
  if (s.local == Local::Failed) group.status(Lamp::Failed, t.localFailed);
  if (!s.onDevice) {
    group.button(s.local == Local::Failed ? text().network.tryAgain : t.useLocal, [this] {
      RelayPages::show(*this);
      return MenuCommand{MenuCommand::ChooseLocalRelay};
    });
  } else if (!s.progress.empty()) {
    const bool failed = s.tools == Tools::Failed;
    group.status(failed ? Lamp::Failed : s.tools == Tools::Ready ? Lamp::Ok : Lamp::Busy, s.progress);
    if (failed) group.button(text().network.tryAgain, command(MenuCommand::RetryRelayTools));
  }
  if (s.recover) group.button(t.recover, [this] {
    RelayPages::show(*this);
    return MenuCommand{MenuCommand::RecoverRelayItem};
  });
  layoutRelayInstall(group);
  if (!s.onDevice) return;
  if (s.link == RelayStatus::Link::Connected) group.button(t.sources, [this] {
    RelayPages::show(*this);
    return MenuCommand{MenuCommand::OpenRelaySources};
  });
  if (s.sync == Sync::Conflict) group.status(Lamp::Failed, t.localConflict);
  if (s.sync == Sync::Storage || s.sync == Sync::TooLarge || s.sync == Sync::Failed) {
    group.status(Lamp::Failed, s.sync == Sync::Storage ? t.storage :
                               s.sync == Sync::TooLarge ? t.tooLarge : t.localPending);
    group.button(text().network.tryAgain, command(MenuCommand::RetryLocalSync));
  }
}

void Menu::Impl::layoutRelayInstall(GroupLayout& group) {
  using Phase = RelayInstallStatus::Phase;
  const auto& t = text().relay;
  const auto& s = view_.relayStatus;
  const auto& r = s.install;
  const bool first = r.installed.empty();
  const Action cancel{text().cancel, "", command(MenuCommand::CancelRelayInstall)};
  const Action check{first ? t.getLocal : t.checkLocal, "", command(MenuCommand::CheckRelayRelease)};
  char line[256];
  if (first && (r.phase == Phase::Idle || r.phase == Phase::Offer)) group.note(t.localHint, true);
  switch (r.phase) {
    case Phase::Unavailable: group.note(t.pcOnly); return;
    case Phase::Idle:
      if (first) group.button(check.label, check.action);
      else group.status(Lamp::None, r.installed, {check});
      return;
    case Phase::Checking: group.status(Lamp::Busy, t.checkingLocal, {cancel}); return;
    case Phase::Offer:
      std::snprintf(line, sizeof line, t.available, r.version.c_str(), r.mib);
      group.status(Lamp::None, line);
      group.buttons({{first ? t.install : t.update, "", command(MenuCommand::InstallRelay), false, true}, cancel});
      return;
    case Phase::Downloading:
      std::snprintf(line, sizeof line, t.downloading, r.percent);
      group.status(Lamp::Busy, line, {cancel});
      return;
    case Phase::Verifying: group.status(Lamp::Busy, t.verifying, {cancel}); return;
    case Phase::Staged:
      group.status(Lamp::Ok, named(t.staged, r.installed));
      return;
    case Phase::Current: group.status(Lamp::Ok, named(t.upToDate, r.installed), {check}); return;
    case Phase::Restored: group.status(Lamp::Failed, t.restored); break;
    case Phase::NoRelease: group.status(Lamp::None, t.noRelease); break;
    case Phase::Network: group.status(Lamp::Failed, t.checkFailed); break;
    case Phase::Invalid: group.status(Lamp::Failed, t.invalidRelease); break;
    case Phase::Storage: group.status(Lamp::Failed, t.installStorage); break;
    case Phase::Busy: group.status(Lamp::Failed, t.installBusy); break;
  }
  group.button(text().network.tryAgain, check.action);
}

void Menu::Impl::layoutRelaySharing(PageLayout& page) {
  using Sync = RelayStatus::Sync;
  const auto& s = view_.relayStatus;
  if (s.sync == Sync::Unavailable && !s.sharing) return;
  const auto& t = text().relay;
  auto group = page.group(0, t.subscriptions);
  auto set = [id = s.selected](bool allow) {
    return [id, allow] { return MenuCommand{MenuCommand::SetRelaySharing, allow ? 1.0 : 0.0, id}; };
  };
  switch (s.sync) {
    case Sync::Unavailable: group.note(t.unsupported, true); break;
    case Sync::Approval: group.note(t.approval, true); break;
    case Sync::Waiting: group.status(Lamp::Busy, t.waiting); break;
    case Sync::Offer:
      group.note(t.shareHint, true, 10);
      group.button(t.share, set(true));
      return;
    case Sync::Pending:
    case Sync::Sending: group.status(Lamp::Busy, t.syncing); break;
    case Sync::Current: group.status(Lamp::Ok, t.current); break;
    case Sync::Conflict: group.status(Lamp::Failed, t.conflict); break;
    case Sync::Failed: group.status(Lamp::Failed, t.syncFailed); break;
    case Sync::Storage: group.status(Lamp::Failed, t.storage); break;
    case Sync::TooLarge: group.status(Lamp::Failed, t.tooLarge); break;
  }
  if (!s.sharing) return;
  std::vector<Action> actions;
  if (s.sync == Sync::Failed || s.sync == Sync::Storage || s.sync == Sync::TooLarge)
    actions.push_back({text().network.tryAgain, "", set(true)});
  actions.push_back({t.stopSharing, t.stopHint, set(false)});
  group.buttons(actions);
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
                       openDialog(Dialog::Diagnostics, "");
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
  // General: a colour of one's own, the menu over 3D video, the timeline
  // preview, the downloads' drive (fitCase_), where diagnostics were saved.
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
  // Stash: on and connected, every state and folder line at its longest,
  // named as one in use is (not every kind's name, as while none is).
  const std::string named = serverNameShown();
  setServerName(mediaServers().front()->name());
  const StashSettingsShown fullest = StashPages::fullestSettings();
  fitCase_ = " (Stash, every row)";
  layoutSettingsSection(SettingsSection::Stash, &fullest);
  setServerName(named);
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
  v.relayStatus = {Link::ShowingCode, pc, "4821", std::nullopt, {}, {}, "a", {}, false};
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

// The update dialog: a newer release of the managed GitHub install, and once
// the user updates, how that goes. The check itself never shows.
void Menu::Impl::layoutUpdateDialog(DialogLayout& dialog) {
  using State = ReleaseUpdate::State;
  using Ink = DialogLayout::Ink;
  const State state = view_.releaseUpdate;
  const ReleaseUpdateStrings& t = text().releaseUpdate;
  const std::string& version = view_.releaseVersion;
  dialog.title(t.notice);
  dialog.line(stashPrinted(state == State::Ready ? t.ready : t.offer, version));
  if (state == State::DownloadFailed)
    dialog.line(t.downloadFailed, Ink::Warn);
  else if (state == State::Downloading || state == State::Restarting)
    dialog.line(stashPrinted(state == State::Downloading ? t.downloading : t.restarting, version),
                Ink::Strong, 3, true);
  auto close = [this] {
    closeDialog();
    return MenuCommand{};
  };
  const bool failed = state == State::DownloadFailed;
  if (state != State::Available && state != State::Downloading && state != State::Restarting &&
      !failed) {
    dialog.button(textButton(text().whatsNew.close, Icon::None, close, true));
    return;
  }
  const bool busy = state == State::Downloading || state == State::Restarting;
  Button later = textButton(failed ? text().whatsNew.close : t.notNow, Icon::None, close);
  later.disabled = busy;
  dialog.button(later);
  Button go = textButton(failed ? t.tryAgain : t.updateNow, Icon::None,
                         command(MenuCommand::DownloadReleaseUpdate), true);
  go.disabled = busy;
  dialog.button(go);
}

// The settings pages: they share the browser's Settings source.
bool Menu::Impl::settingsShown() const { return page_ == Page::Settings; }
