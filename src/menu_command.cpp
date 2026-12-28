// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_command.h"

#include "control_map.h"
#include "environment.h"
#include "focus_settings.h"
#include "movietv.h"
#include "refresh_rate.h"
#include "server_kind.h"
#include "sponsorblock.h"
#include "stash_settings.h"
#include "stream_provider.h"
#include "strings.h"
#include "value_ranges.h"
#include "video_format.h"
#include "viewpoint.h"

#include <algorithm>
#include <cstring>
#include <iterator>

const char* commandName(MenuCommand::Type type) {
  using C = MenuCommand;
  switch (type) {
    case C::None: return "None";
    case C::TogglePause: return "TogglePause";
    case C::Seek: return "Seek";
    case C::SeekTo: return "SeekTo";
    case C::SkipSegment: return "SkipSegment";
    case C::ToggleMute: return "ToggleMute";
    case C::PreviousVideo: return "PreviousVideo";
    case C::NextVideo: return "NextVideo";
    case C::SetProjection: return "SetProjection";
    case C::SetStereo: return "SetStereo";
    case C::Recenter: return "Recenter";
    case C::OpenFile: return "OpenFile";
    case C::SelectAudio: return "SelectAudio";
    case C::SelectSubtitle: return "SelectSubtitle";
    case C::LoadSubtitle: return "LoadSubtitle";
    case C::ToggleFloatingSubtitles: return "ToggleFloatingSubtitles";
    case C::ToggleCurvedSubtitles: return "ToggleCurvedSubtitles";
    case C::SetVolume: return "SetVolume";
    case C::StepVolume: return "StepVolume";
    case C::SetMaxVolume: return "SetMaxVolume";
    case C::SetAudioOffset: return "SetAudioOffset";
    case C::ToggleSpatialAudio: return "ToggleSpatialAudio";
    case C::SetSoundstageWidth: return "SetSoundstageWidth";
    case C::SetRoomEffect: return "SetRoomEffect";
    case C::ToggleRoomReflections: return "ToggleRoomReflections";
    case C::ToggleReduceLoud: return "ToggleReduceLoud";
    case C::SetDialogueBoost: return "SetDialogueBoost";
    case C::SetSurroundLevel: return "SetSurroundLevel";
    case C::SetLfeLevel: return "SetLfeLevel";
    case C::SetVideoAudioTrim: return "SetVideoAudioTrim";
    case C::SetVideoDialogueBoost: return "SetVideoDialogueBoost";
    case C::SetVideoReduceLoud: return "SetVideoReduceLoud";
    case C::ResetVideoAudio: return "ResetVideoAudio";
    case C::RequestDelete: return "RequestDelete";
    case C::DeleteFile: return "DeleteFile";
    case C::CancelDelete: return "CancelDelete";
    case C::Quit: return "Quit";
    case C::SetBrightness: return "SetBrightness";
    case C::SetContrast: return "SetContrast";
    case C::SetSaturation: return "SetSaturation";
    case C::SetZoom: return "SetZoom";
    case C::ResetPicture: return "ResetPicture";
    case C::Paste: return "Paste";
    case C::SetAccent: return "SetAccent";
    case C::SetAccentHue: return "SetAccentHue";
    case C::SetAccentBrightness: return "SetAccentBrightness";
    case C::SetAccentSaturation: return "SetAccentSaturation";
    case C::SetPointerColour: return "SetPointerColour";
    case C::SetPointerHue: return "SetPointerHue";
    case C::SetSlideshow: return "SetSlideshow";
    case C::SetAfterVideo: return "SetAfterVideo";
    case C::SetStreamHeight: return "SetStreamHeight";
    case C::ChangeStream: return "ChangeStream";
    case C::SetPlaybackEnvironment: return "SetPlaybackEnvironment";
    case C::SetEnvironment: return "SetEnvironment";
    case C::UseRecommendedSeat: return "UseRecommendedSeat";
    case C::SetSeatedEyeHeight: return "SetSeatedEyeHeight";
    case C::SetSubtitleSize: return "SetSubtitleSize";
    case C::SetSubtitleRaise: return "SetSubtitleRaise";
    case C::SetSubtitleDistance: return "SetSubtitleDistance";
    case C::TogglePassthrough: return "TogglePassthrough";
    case C::ToggleGreenScreen: return "ToggleGreenScreen";
    case C::SetKeyStrength: return "SetKeyStrength";
    case C::SetKeySoftness: return "SetKeySoftness";
    case C::SetKeySpill: return "SetKeySpill";
    case C::SetKeyShrink: return "SetKeyShrink";
    case C::SetKeyBackground: return "SetKeyBackground";
    case C::PickKeyColour: return "PickKeyColour";
    case C::CancelKeyPick: return "CancelKeyPick";
    case C::ResetPassthrough: return "ResetPassthrough";
    case C::SetPacking: return "SetPacking";
    case C::ToggleVideoMipmaps: return "ToggleVideoMipmaps";
    case C::SetVideoMipmaps: return "SetVideoMipmaps";
    case C::SetAntiShimmer: return "SetAntiShimmer";
    case C::SetSharpen: return "SetSharpen";
    case C::SetVideoResolution: return "SetVideoResolution";
    case C::SetFoveation: return "SetFoveation";
    case C::ToggleShowFoveation: return "ToggleShowFoveation";
    case C::ToggleEyeTrackingClicks: return "ToggleEyeTrackingClicks";
    case C::SetSharpBins: return "SetSharpBins";
    case C::ToggleFoveationRing: return "ToggleFoveationRing";
    case C::SetFoveationOutside: return "SetFoveationOutside";
    case C::ToggleAdvancedSettings: return "ToggleAdvancedSettings";
    case C::SetRefreshRate: return "SetRefreshRate";
    case C::SetFocus: return "SetFocus";
    case C::ToggleMotion: return "ToggleMotion";
    case C::SetMotionDistance: return "SetMotionDistance";
    case C::ToggleResume: return "ToggleResume";
    case C::ToggleEndTime: return "ToggleEndTime";
    case C::ToggleToneLook: return "ToggleToneLook";
    case C::ToggleFrameReuse: return "ToggleFrameReuse";
    case C::Stop: return "Stop";
    case C::ToggleTvGamma: return "ToggleTvGamma";
    case C::ToggleDeinterlace: return "ToggleDeinterlace";
    case C::ToggleSeekPreview: return "ToggleSeekPreview";
    case C::ToggleSeekPreview3d: return "ToggleSeekPreview3d";
    case C::ToggleThumbnails: return "ToggleThumbnails";
    case C::ToggleHiddenItems: return "ToggleHiddenItems";
    case C::ToggleShowPerformance: return "ToggleShowPerformance";
    case C::SetScreenDistance: return "SetScreenDistance";
    case C::SetScreenHeight: return "SetScreenHeight";
    case C::SetScreenCurve: return "SetScreenCurve";
    case C::ResetScreen: return "ResetScreen";
    case C::SetOriginForward: return "SetOriginForward";
    case C::SetOpacity: return "SetOpacity";
    case C::SetWarmth: return "SetWarmth";
    case C::SetTint: return "SetTint";
    case C::SetExposure: return "SetExposure";
    case C::ToggleMatchRoom: return "ToggleMatchRoom";
    case C::ReadRoomAgain: return "ReadRoomAgain";
    case C::SetMatchColour: return "SetMatchColour";
    case C::SetMatchBrightness: return "SetMatchBrightness";
    case C::ToggleAutoPassthrough: return "ToggleAutoPassthrough";
    case C::ToggleKeyGreen: return "ToggleKeyGreen";
    case C::ToggleVibration: return "ToggleVibration";
    case C::ToggleMenuDepth: return "ToggleMenuDepth";
    case C::SetMenuNearest: return "SetMenuNearest";
    case C::ToggleMenuTilt: return "ToggleMenuTilt";
    case C::SetMenuDistance: return "SetMenuDistance";
    case C::UseServer: return "UseServer";
    case C::ForgetServer: return "ForgetServer";
    case C::SetStashServer: return "SetStashServer";
    case C::SetStashFolders: return "SetStashFolders";
    case C::ToggleStashCovers: return "ToggleStashCovers";
    case C::ToggleStashTitles: return "ToggleStashTitles";
    case C::ToggleStashMalePerformers: return "ToggleStashMalePerformers";
    case C::SyncStash: return "SyncStash";
    case C::SetStashFormat: return "SetStashFormat";
    case C::ToggleStashWriteBack: return "ToggleStashWriteBack";
    case C::SetStashSections: return "SetStashSections";
    case C::SetStashScenesSort: return "SetStashScenesSort";
    case C::SetStashPerformersSort: return "SetStashPerformersSort";
    case C::SetStashStudiosSort: return "SetStashStudiosSort";
    case C::SetLanguage: return "SetLanguage";
    case C::DownloadReleaseUpdate: return "DownloadReleaseUpdate";
    case C::FreeDecoder: return "FreeDecoder";
    case C::ToggleFreeDecoder: return "ToggleFreeDecoder";
    case C::SaveDiagnostics: return "SaveDiagnostics";
    case C::SendDiagnostics: return "SendDiagnostics";
    case C::SetDownloadsTo: return "SetDownloadsTo";
    case C::ApplyPreset: return "ApplyPreset";
    case C::ListUserPresets: return "ListUserPresets";
    case C::SaveUserPreset: return "SaveUserPreset";
    case C::ApplyUserPreset: return "ApplyUserPreset";
    case C::RenameUserPreset: return "RenameUserPreset";
    case C::DeleteUserPreset: return "DeleteUserPreset";
    case C::MoveUserPreset: return "MoveUserPreset";
    case C::TogglePackedMask: return "TogglePackedMask";
    case C::ToggleSecondLayer: return "ToggleSecondLayer";
    case C::SetKeyboardLayout: return "SetKeyboardLayout";
    case C::EndSetup: return "EndSetup";
    case C::SetupPlaces: return "SetupPlaces";
    case C::ScanSetupServers: return "ScanSetupServers";
    case C::StopSetupScan: return "StopSetupScan";
    case C::DismissSetupBanner: return "DismissSetupBanner";
    case C::ToggleShowWhatsNew: return "ToggleShowWhatsNew";
    case C::ToggleHeadsetBattery: return "ToggleHeadsetBattery";
    case C::ToggleScripts: return "ToggleScripts";
    case C::SetScriptAddress: return "SetScriptAddress";
    case C::SetScriptOffset: return "SetScriptOffset";
    case C::SetScriptRangeLow: return "SetScriptRangeLow";
    case C::SetScriptRangeHigh: return "SetScriptRangeHigh";
    case C::SetButtonJob: return "SetButtonJob";
    case C::ResetButtons: return "ResetButtons";
    case C::SetSkipSeconds: return "SetSkipSeconds";
    case C::SetBigSkipSeconds: return "SetBigSkipSeconds";
    case C::RestoreButton: return "RestoreButton";
    case C::AddGesture: return "AddGesture";
    case C::ChangeGesture: return "ChangeGesture";
    case C::RemoveGesture: return "RemoveGesture";
    case C::RestoreGestures: return "RestoreGestures";
    case C::ToggleMenu: return "ToggleMenu";
    case C::SetPin: return "SetPin";
    case C::DiscoverMovieTv: return "DiscoverMovieTv";
    case C::CheckMovieTv: return "CheckMovieTv";
    case C::SignInMovieTv: return "SignInMovieTv";
    case C::PlayMovieTv: return "PlayMovieTv";
    case C::DownloadMovieTv: return "DownloadMovieTv";
    case C::DeleteMovieTv: return "DeleteMovieTv";
    case C::RateMovieTv: return "RateMovieTv";
    case C::MarkMovieTv: return "MarkMovieTv";
    case C::FavoriteMovieTv: return "FavoriteMovieTv";
    case C::SetMovieTvStream: return "SetMovieTvStream";
    case C::SetMovieTvMode: return "SetMovieTvMode";
    case C::SetMovieTvSkipIntro: return "SetMovieTvSkipIntro";
    case C::SetMovieTvSkipCredits: return "SetMovieTvSkipCredits";
    case C::ChooseMovieTv: return "ChooseMovieTv";
    case C::CancelMovieTv: return "CancelMovieTv";
    case C::ToggleMovieTv: return "ToggleMovieTv";
    case C::RenameMovieTv: return "RenameMovieTv";
    case C::RelinkMovieTv: return "RelinkMovieTv";
    case C::RetryMovieTv: return "RetryMovieTv";
    case C::ForgetMovieTv: return "ForgetMovieTv";
    case C::ClearMovieTvPictures: return "ClearMovieTvPictures";
    case C::RetryMovieTvSave: return "RetryMovieTvSave";
    case C::ChangePin: return "ChangePin";
    case C::RemovePin: return "RemovePin";
    case C::CancelPin: return "CancelPin";
    case C::EnterPin: return "EnterPin";
    case C::ManageLock: return "ManageLock";
    case C::ChooseSources: return "ChooseSources";
    case C::UnlockSources: return "UnlockSources";
    case C::LockSources: return "LockSources";
    case C::SetPaused: return "SetPaused";
    case C::OpenFileAt: return "OpenFileAt";
    case C::FrameStep: return "FrameStep";
    case C::CycleLoop: return "CycleLoop";
    case C::StepRating: return "StepRating";
    case C::ToggleRemoteControl: return "ToggleRemoteControl";
    case C::ToggleRelay: return "ToggleRelay";
    case C::ToggleRelayUpdates: return "ToggleRelayUpdates";
    case C::SetTwitchMuted: return "SetTwitchMuted";
    case C::ToggleChat: return "ToggleChat";
    case C::BringChat: return "BringChat";
    case C::SetChatTextSize: return "SetChatTextSize";
    case C::ToggleSponsorBlock: return "ToggleSponsorBlock";
    case C::ResetSponsorBlock: return "ResetSponsorBlock";
    case C::SetSponsorBlock: return "SetSponsorBlock";
    case C::ForgetRelay: return "ForgetRelay";
    case C::PairRelayAgain: return "PairRelayAgain";
    case C::EnterRelayCode: return "EnterRelayCode";
    case C::ChooseRelay: return "ChooseRelay";
    case C::PreferRelay: return "PreferRelay";
    case C::VisitRelay: return "VisitRelay";
    case C::ChooseLocalRelay: return "ChooseLocalRelay";
    case C::CheckRelayRelease: return "CheckRelayRelease";
    case C::InstallRelay: return "InstallRelay";
    case C::CancelRelayInstall: return "CancelRelayInstall";
    case C::RemoveLocalRelay: return "RemoveLocalRelay";
    case C::RetryRelayTools: return "RetryRelayTools";
    case C::RetryLocalSync: return "RetryLocalSync";
    case C::RecoverRelayItem: return "RecoverRelayItem";
    case C::SetRelaySharing: return "SetRelaySharing";
    case C::RetryRelaySave: return "RetryRelaySave";
    case C::OpenRelaySources: return "OpenRelaySources";
    case C::SubmitRelaySource: return "SubmitRelaySource";
    case C::CloseRelaySources: return "CloseRelaySources";
    case C::OpenRelayItem: return "OpenRelayItem";
    case C::BrowseRelay: return "BrowseRelay";
    case C::SearchRelay: return "SearchRelay";
    case C::ToggleShowHints: return "ToggleShowHints";
    case C::ToggleControllerModels: return "ToggleControllerModels";
    case C::SetOriginUp: return "SetOriginUp";
    case C::SetOriginRight: return "SetOriginRight";
    case C::ToggleHideBars: return "ToggleHideBars";
    case C::SetScreenElevation: return "SetScreenElevation";
    case C::ToggleDesktopPreview: return "ToggleDesktopPreview";
    case C::ToggleSmoothRooms: return "ToggleSmoothRooms";
    case C::Open: return "Open";
    case C::CancelOpen: return "CancelOpen";
    case C::GoToLive: return "GoToLive";
  }
  return nullptr;
}

bool commandType(const char* name, MenuCommand::Type& type) {
  for (int t = 0; const char* n = commandName(static_cast<MenuCommand::Type>(t)); ++t)
    if (std::strcmp(n, name) == 0) {
      type = static_cast<MenuCommand::Type>(t);
      return true;
    }
  return false;
}

namespace {

bool within(double v, double least, double most) { return v >= least && v <= most; }
bool within(double v, const ValueRange& r) { return within(v, r.least, r.most); }
bool indexBelow(double v, int count) { return v >= 0 && v < count; }

bool slotValid(int packed) {
  const ControlSlot slot = ControlSlot::unpack(packed);
  return slot.type < ControllerType::Count && slot.control < Control::Count;
}

// option: the ControllerType << 17 | Gesture::pack().
// Text an open may carry: at most `most` bytes, with no control character.
bool plainText(const std::string& text, size_t most) {
  return text.size() <= most && std::none_of(text.begin(), text.end(), [](char ch) {
           const auto c = static_cast<unsigned char>(ch);
           return c < 0x20 || c == 0x7f;
         });
}

bool openValid(const OpenRequest& r) {
  const auto formatValid = [](const VideoFormat& f) {
    return f.projection < Projection::kCount && f.stereo < StereoLayout::kCount &&
           f.packing < Packing::kCount;
  };
  return !r.path.empty() && r.path.find('\0') == std::string::npos && plainText(r.title, 255) &&
         (!r.format || formatValid(*r.format)) &&
         (!r.key || (!r.key->issuer.empty() && !r.key->id.empty() && plainText(r.key->id, 255))) &&
         (!r.start || within(*r.start, 0, 1e9)) && plainText(r.tag, 64);
}

bool changeValid(const StreamChange& change) {
  if (!change.generation) return false;
  if (const auto* quality = std::get_if<StreamQuality>(&change.value)) return quality->valid();
  if (const auto* audio = std::get_if<StreamChange::Audio>(&change.value)) return !audio->id.empty();
  if (const auto* search = std::get_if<StreamChange::Search>(&change.value)) {
    using Action = StreamChange::Search::Action;
    const auto& value = search->value;
    switch (search->action) {
      case Action::Language:
        for (int i = 1; i < languageCount(); ++i)
          if (value == subtitleLanguageCode(i)) return true;
        return false;
      case Action::Pick:
        return !value.empty() && plainText(value, 255) && value.find_first_of("/\\") == std::string::npos;
      case Action::Native:
      case Action::Direct:
      case Action::Cancel: return value.empty();
    }
  }
  const auto* sub = std::get_if<StreamChange::Subtitle>(&change.value);
  return sub && (!sub->id || !sub->id->empty());
}

bool movieId(const std::string& id) {
  return plainText(id, 1024) && id.find_first_not_of(' ') != std::string::npos &&
         id.find_first_of("/\\") == std::string::npos;
}

bool localId(const std::string& id) {
  return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
}

bool loginValid(const MenuCommand& c) {
  using Login = MovieTvLogin;
  if (!c.login || !movieId(c.login->service) || c.login->service.find(' ') != std::string::npos ||
      !c.path.empty() || c.value || c.movie || c.stream || c.streamSetting || c.movieTvAlias ||
      c.movieDelete || c.skipGeneration) return false;
  const auto& method = c.login->method;
  const auto field = [](const std::string& text, size_t max) {
    return plainText(text, max) && text.find_first_not_of(' ') != std::string::npos;
  };
  if (c.type == MenuCommand::DiscoverMovieTv)
    return !c.option && std::holds_alternative<Login::Discover>(method);
  if (c.type == MenuCommand::CheckMovieTv) {
    const auto* check = std::get_if<Login::Check>(&method);
    if (!check || c.option || !plainText(check->unverifiedHost, 4096)) return false;
    if (auto* nearby = std::get_if<Login::Nearby>(&check->target)) return localId(nearby->id);
    if (auto* saved = std::get_if<Login::Saved>(&check->target))
      return localId(saved->id) && (saved->address ? field(*saved->address, 4096) : check->unverifiedHost.empty());
    return field(std::get<Login::Address>(check->target).address, 4096);
  }
  if (auto* token = std::get_if<Login::Token>(&method))
    return field(token->address, 4096) && field(token->token, 8192) && plainText(token->unverifiedHost, 4096) &&
           c.option >= 0 && c.option <= static_cast<int>(MovieTvMode::Direct);
  if (c.option) return false;
  if (auto* link = std::get_if<Login::Link>(&method))
    return link->nearby.empty() || localId(link->nearby);
  const auto* at = std::get_if<Login::At>(&method);
  if (!at) return false;
  if (auto* password = std::get_if<Login::Password>(&at->credentials))
    if (!field(password->username, 1024) || !plainText(password->password, 8192)) return false;
  if (auto* checked = std::get_if<Login::Checked>(&at->target)) return localId(checked->id);
  return field(std::get<Login::Address>(at->target).address, 4096);
}

bool settingValid(const StreamSetting& setting) {
  if (setting.server.empty()) return false;
  if (const auto* quality = std::get_if<StreamQuality>(&setting.value)) return quality->valid();
  const auto* cap = std::get_if<StreamSetting::Cap>(&setting.value);
  return cap && cap->kbps >= 0 && cap->kbps <= kMaxStreamKbps;
}

bool gestureValid(int option) {
  const int type = option >> 17;
  const Gesture g = Gesture::unpack(option & 0x1ffff);
  return type >= 0 && type < kControllerTypes && g.first < Control::Count && g.second <= Control::Count &&
         g.movement < Movement::Count && g.value < GestureValue::Count;
}

}  // namespace

bool commandInRange(const MenuCommand& c) {
  using C = MenuCommand;
  const double v = c.value;
  switch (c.type) {
    case C::ToggleRelay: return c.option == 0;
    case C::EnterRelayCode: return false;  // only from the pairing keypad
    case C::BrowseRelay: case C::RemoveLocalRelay: return false;
    case C::CheckRelayRelease: case C::InstallRelay: case C::CancelRelayInstall:
    case C::VisitRelay: case C::ChooseLocalRelay: case C::RetryRelayTools:
    case C::RetryLocalSync: case C::RecoverRelayItem: return false;
    case C::ToggleRelayUpdates: case C::RetryRelaySave: case C::SetRelaySharing: return false;
    case C::OpenRelaySources: case C::SubmitRelaySource: case C::CloseRelaySources: return false;
    case C::SetProjection:
      return indexBelow(v, static_cast<int>(Projection::kCount));
    case C::SetStereo:
      return indexBelow(v, static_cast<int>(StereoLayout::kCount));
    case C::SetStreamHeight:
      return within(v, value_range::kStreamHeight) && v == static_cast<int>(v);
    case C::ChangeStream:
      return c.stream && !c.streamSetting && changeValid(*c.stream);
    case C::SetMovieTvStream:
      return c.streamSetting && !c.stream && settingValid(*c.streamSetting);
    case C::SetVolume:
      return within(v, value_range::kVolume);
    case C::StepVolume:
      return v == -1 || v == 1;
    case C::SetMaxVolume:
      return v == value_range::maxVolumeChoice(static_cast<int>(v));
    case C::SetAudioOffset: case C::SetVideoAudioTrim:
      return within(v, value_range::kAudioOffset);
    case C::SetSurroundLevel: case C::SetLfeLevel:
      return within(v, value_range::kChannelLevel);
    case C::SetDialogueBoost: case C::SetVideoDialogueBoost:
      return within(v, c.type == C::SetDialogueBoost ? value_range::kDialogueBoost.least : -1,
                    value_range::kDialogueBoost.most) && v == static_cast<int>(v);
    case C::SetVideoReduceLoud:
      return v == -1 || v == 0 || v == 1;
    case C::SetSoundstageWidth:
      return within(v, value_range::kSoundstageWidth);
    case C::SetRoomEffect:
      return within(v, value_range::kPercent);
    case C::OpenFile: case C::DeleteFile:
      return v == 0 || v == 1;
    case C::SetBrightness: case C::SetContrast: case C::SetSaturation:
      return within(v, value_range::kPicture);
    case C::SetZoom:
      return within(v, value_range::kZoom);
    case C::SetSlideshow:
      return v >= 0;
    case C::SetSubtitleSize:
      return within(v, value_range::kSubtitleSize);
    case C::SetSubtitleRaise:
      return within(v, value_range::kSubtitleRaise);
    case C::SetSubtitleDistance:
      return within(v, value_range::kSubtitleDistance);
    case C::SetChatTextSize:
      return within(v, value_range::kChatTextSize);
    case C::SendDiagnostics:
      return false;  // only the confirmation dialog can authorise an upload
    case C::SaveDiagnostics:
      return c.option == 0;  // the socket never sees the Relay disclosure
    case C::SetMenuNearest:
      return within(v, value_range::kMenuNearest);
    case C::SetMenuDistance:
      return within(v, value_range::kMenuDistance);
    case C::SetKeyStrength: case C::SetKeySoftness: case C::SetKeySpill: case C::SetKeyShrink:
      return within(v, value_range::kPercent);
    case C::SetPacking:
      return indexBelow(v, static_cast<int>(Packing::kCount));
    case C::SetPlaybackEnvironment:
      return v == -1 || indexBelow(v, kEnvironmentCount);
    case C::SetEnvironment:
      return indexBelow(v, kEnvironmentCount);
    case C::SetSeatedEyeHeight:
      return within(v, value_range::kSeatedEyeHeight);
    case C::SetRefreshRate:
      return std::find(std::begin(kRefreshRates), std::end(kRefreshRates), v) != std::end(kRefreshRates);
    case C::SetFocus:
      return c.option >= 0 && c.option <= static_cast<int>(FocusControl::Enabled) &&
             c.option != static_cast<int>(FocusControl::Removed);
    case C::SetScreenDistance:
      return within(v, value_range::kScreenDistance);
    case C::SetScreenHeight:
      return within(v, value_range::kScreenHeight);
    case C::SetScreenCurve:
      return within(v, value_range::kScreenCurve);
    case C::SetScreenElevation:
      return within(v, value_range::kScreenElevation);
    case C::SetOpacity:
      return within(v, value_range::kPercent);
    case C::UseServer:
      return within(v, -1, static_cast<int>(ServerKind::Xbvr));
    case C::ForgetServer:
      return within(v, 0, static_cast<int>(ServerKind::Xbvr)) && v == static_cast<int>(v);
    case C::SetStashServer:
      return within(v, 0, static_cast<int>(ServerKind::Xbvr));
    case C::SetStashFormat:
      return within(v, 0, static_cast<int>(StashFormat::Flat));
    case C::SetButtonJob:
      return slotValid(c.option) && within(v, -1, kJobs - 1);
    case C::RestoreButton:
      return slotValid(c.option);
    case C::AddGesture: case C::ChangeGesture:
      return gestureValid(c.option);
    case C::Open:
      return openValid(c.open);
    case C::DeleteMovieTv:
      return c.movieDelete && !c.movie && c.path.empty() && !c.option && !v;
    case C::RateMovieTv: case C::MarkMovieTv: case C::FavoriteMovieTv:
      if (c.type == C::RateMovieTv ? !within(v, 0, 5) || int(2 * v) != 2 * v : v != 0 && v != 1)
        return false;
      return c.movie && movieId(c.movie->server) && movieId(c.movie->item) && c.movie->version.empty() &&
             !c.movie->fromStart && !c.movie->offlineOnly && !c.movie->playlist && c.path.empty() &&
             !c.option && !c.login && !c.stream && !c.streamSetting;
    case C::PlayMovieTv: case C::DownloadMovieTv: {
      if (!c.movie || c.option || v || c.login || c.stream || c.streamSetting) return false;
      const auto& p = *c.movie;
      if (!movieId(p.server) || !movieId(p.item) || (!p.version.empty() && !movieId(p.version))) return false;
      if (c.type == C::DownloadMovieTv || p.offlineOnly) {
        if (p.version.empty() || p.playlist) return false;
        if (p.offlineOnly) return c.type == C::PlayMovieTv && c.path.empty();
        return !p.fromStart && !c.path.empty() && c.path.front() == '/' && plainText(c.path, 4096);
      }
      return c.path.empty() && (!p.playlist || (movieId(p.playlist->playlist) && p.playlist->position >= 0 &&
                                (p.playlist->entry.empty() || movieId(p.playlist->entry))));
    }
    case C::DiscoverMovieTv: case C::CheckMovieTv: case C::SignInMovieTv:
      return loginValid(c);
    case C::RenameMovieTv:
      if (c.option || !c.movieTvAlias || !parseMovieTvAlias(*c.movieTvAlias)) return false;
      [[fallthrough]];
    case C::RelinkMovieTv: case C::ChooseMovieTv: case C::SetMovieTvMode:
      if (c.type == C::RelinkMovieTv && (c.option || c.movieTvAlias || c.movieDelete || c.skipGeneration)) return false;
      // Locally generated record IDs, never a server's own identifier.
      return localId(c.path) && !c.login && !c.movie && !c.stream && !c.streamSetting && !v &&
             c.option >= 0 && c.option <= static_cast<int>(MovieTvMode::Relay);
    case C::ToggleMovieTv: case C::RetryMovieTv:
    case C::ClearMovieTvPictures:
      return movieId(c.path) && !c.option && !v;
    case C::ForgetMovieTv:
      return movieId(c.path) && (c.option == 0 || c.option == 1);
    case C::ScanSetupServers: case C::StopSetupScan:
      return false;  // Only setup starts and stops the combined search.
    case C::CancelMovieTv: case C::RetryMovieTvSave:
      return c.path.empty() && !c.option && !v && !c.login && !c.movie && !c.stream && !c.streamSetting;
    case C::SetMovieTvSkipIntro: case C::SetMovieTvSkipCredits: case C::SetTwitchMuted:
      return (c.type == C::SetTwitchMuted ? c.path.empty() : localId(c.path)) && !v &&
             c.option >= 0 && c.option <= static_cast<int>(SkipMode::Off);
    case C::ToggleSponsorBlock: case C::ResetSponsorBlock:
      return !v && c.path.empty() && !c.option;
    case C::SetSponsorBlock: {
      const auto category = sponsorCategoryNamed(c.path);
      return !v && category && sponsorAllows(*category, static_cast<SponsorChoice>(c.option));
    }
    case C::SkipSegment:
      return c.skipGeneration != 0 && c.value == 0 && c.option == 0 && c.path.empty();
    // Any value: none, or one its handler keeps in range itself.
    case C::None: case C::TogglePause: case C::Seek: case C::SeekTo: case C::CycleLoop:
    case C::ToggleMute:
    case C::ToggleSpatialAudio:
    case C::ToggleRoomReflections: case C::ToggleReduceLoud: case C::ResetVideoAudio:
    case C::PreviousVideo: case C::NextVideo: case C::Recenter:
    case C::SelectAudio: case C::SelectSubtitle: case C::LoadSubtitle:
    case C::CancelOpen:
    case C::ToggleCurvedSubtitles:
    case C::ToggleFloatingSubtitles: case C::RequestDelete: case C::CancelDelete: case C::Quit:
    case C::ResetPicture: case C::Paste: case C::SetAccent: case C::SetAccentHue:
    case C::SetAccentBrightness: case C::SetAccentSaturation: case C::SetPointerColour:
    case C::SetPointerHue: case C::SetAfterVideo: case C::UseRecommendedSeat:
    case C::TogglePassthrough: case C::ToggleGreenScreen:
    case C::SetKeyBackground: case C::PickKeyColour: case C::CancelKeyPick:
    case C::ResetPassthrough: case C::ToggleVideoMipmaps: case C::SetVideoMipmaps:
    case C::SetAntiShimmer:
    case C::SetSharpen: case C::SetVideoResolution: case C::SetFoveation:
    case C::ToggleShowFoveation: case C::ToggleEyeTrackingClicks: case C::SetSharpBins:
    case C::ToggleFoveationRing: case C::SetFoveationOutside: case C::ToggleAdvancedSettings:
    case C::ToggleMotion: case C::SetMotionDistance: case C::ToggleResume: case C::ToggleToneLook:
    case C::ToggleEndTime:
    case C::ToggleFrameReuse: case C::Stop: case C::ToggleTvGamma: case C::ToggleDeinterlace: case C::ToggleSeekPreview:
    case C::ToggleSeekPreview3d: case C::ToggleThumbnails: case C::ToggleHiddenItems:
    case C::ToggleShowPerformance: case C::ResetScreen:
    case C::SetOriginForward: case C::SetWarmth: case C::SetTint: case C::SetExposure:
    case C::ToggleMatchRoom: case C::ReadRoomAgain: case C::SetMatchColour:
    case C::SetMatchBrightness: case C::ToggleAutoPassthrough: case C::ToggleKeyGreen:
    case C::ToggleVibration: case C::ToggleMenuDepth: case C::ToggleMenuTilt:
    case C::SetStashFolders:
    case C::ToggleStashCovers:
    case C::ToggleStashTitles: case C::ToggleStashMalePerformers: case C::SyncStash:
    case C::ToggleStashWriteBack: case C::SetStashSections: case C::SetStashScenesSort:
    case C::SetStashPerformersSort: case C::SetStashStudiosSort: case C::SetLanguage:
    case C::DownloadReleaseUpdate: case C::FreeDecoder: case C::ToggleFreeDecoder:
    case C::SetDownloadsTo: case C::ApplyPreset: case C::ListUserPresets:
    case C::SaveUserPreset: case C::ApplyUserPreset: case C::RenameUserPreset:
    case C::DeleteUserPreset: case C::MoveUserPreset: case C::TogglePackedMask:
    case C::ToggleSecondLayer: case C::SetKeyboardLayout: case C::EndSetup: case C::SetupPlaces:
    case C::ToggleShowHints: case C::DismissSetupBanner: case C::ToggleShowWhatsNew: case C::ToggleHeadsetBattery:
    case C::ToggleScripts: case C::SetScriptAddress: case C::SetScriptOffset:
    case C::SetScriptRangeLow: case C::SetScriptRangeHigh: case C::ResetButtons:
    case C::SetSkipSeconds: case C::SetBigSkipSeconds: case C::RemoveGesture:
    case C::RestoreGestures: case C::ToggleMenu: case C::SetPaused: case C::OpenFileAt:
    case C::SetPin: case C::ChangePin: case C::RemovePin: case C::CancelPin: case C::EnterPin:
    case C::ManageLock: case C::ChooseSources: case C::UnlockSources: case C::LockSources:
    case C::FrameStep: case C::StepRating: case C::ToggleRemoteControl: case C::ToggleControllerModels:
    case C::SetOriginUp: case C::SetOriginRight: case C::ToggleHideBars: case C::GoToLive:
    case C::ToggleDesktopPreview: case C::ToggleChat: case C::BringChat:
    case C::ToggleSmoothRooms:
    case C::ForgetRelay: case C::PairRelayAgain: case C::ChooseRelay: case C::PreferRelay:
    case C::OpenRelayItem: case C::SearchRelay:
      return true;
  }
  return false;
}

OpenRequest openRequest(const MenuCommand& c) {
  if (c.type == MenuCommand::Open) return c.open;
  OpenRequest r{c.path};
  // As DeoVR's remote sends it: a time, or 0 for from the start.
  if (c.type == MenuCommand::OpenFileAt) r.start = std::max(0.0, c.value);
  return r;
}

MenuCommand::Type viewpointCommand(ViewAxis axis) {
  switch (axis) {
    case ViewAxis::Forward: return MenuCommand::SetOriginForward;
    case ViewAxis::Up: return MenuCommand::SetOriginUp;
    case ViewAxis::Right: return MenuCommand::SetOriginRight;
    case ViewAxis::Count: break;
  }
  return MenuCommand::None;
}
