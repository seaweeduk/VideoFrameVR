// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "mediabrowser_profile.h"

#include "emby_client.h"
#include "stream_policy.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <vector>

// Emby Web distinguishes equal rates by nudging their last bit. The
// height and the nominal rate already identify a choice here.
StreamPresets EmbyClient::presets(const MovieTvServer& server) const {
  if (server.presets && server.presets->empty()) return {};
  StreamPresets result;
  const auto add = [&](int lines, std::initializer_list<int> rates) {
    for (int kbps : rates) result.push_back(StreamQuality::preset(lines, kbps));
  };
  add(2160, {200000, 160000, 140000, 120000, 100000, 80000, 60000, 40000});
  add(1080, {60000, 50000, 40000, 30000, 25000, 20000, 15000, 12000, 10000, 8000, 6000, 5000, 4000});
  add(720, {10000, 8000, 6000, 5000, 4000, 3000, 2000, 1500, 1000});
  add(480, {4000, 3000, 2500, 2000, 1500, 1000, 720, 420});
  add(360, {400});
  add(240, {320});
  add(144, {192});
  return result;
}

namespace mediabrowser {
namespace {

using server_json::json;
using Reason = MovieTvError::Reason;
using Route = StreamPlan::Route;

int presetWidth(int lines) {
  return (lines * 16 + 8) / 9;
}

// Emby's playback list is based on source width, including cropped films.
// Keep a saved ceiling selectable even when opening a smaller picture.
void widthPresets(StreamPresets& presets, int width, StreamQuality selected) {
  if (width <= 0) width = 4096;
  presets.erase(std::remove_if(presets.begin(), presets.end(), [&](StreamQuality q) {
    if (q == selected) return false;
    if (q.lines == 2160) return width < 3400;
    if (q.lines == 1080) return width < 1440;
    if (q.lines == 720) return q.kbps > 4000 ? width < 1200 || width >= 1440 : width < 1260;
    if (q.lines == 480 && q.kbps > 1000) return width < 620 || width >= 1200;
    return false;
  }), presets.end());
}

// Like Jellyfin Web, keep one rate above the first video stream's bitrate.
// A higher saved ceiling is still valid, even on a smaller file.
void filePresets(StreamPresets& presets, const MovieTvPart& part, StreamQuality selected) {
  if (presets.empty()) return;
  for (const auto& track : part.tracks) {
    if (track.type != MovieTvTrack::Type::Video) continue;
    double reference = track.bitrate;
    if (reference <= 0) break;
    if (reference <= 20000000 && (track.codec == "hevc" || track.codec == "av1" || track.codec == "vp9"))
      reference *= 1.5;
    const auto above = std::find_if(presets.rbegin(), presets.rend(), [reference](StreamQuality q) {
      return q.kbps * 1000 > reference;
    });
    if (above != presets.rend()) {
      presets.erase(std::remove_if(presets.begin(), presets.end(), [selected, top = above->kbps](StreamQuality q) {
        return q != selected && q.kbps > top;
      }), presets.end());
    }
    break;
  }
  if (legacyStreamQuality(selected)) presets.push_back(selected);
}

// planStream takes its scalar limits from a version. For a split movie
// those describe only the first file. Tracks always belong to the part.
MovieTvVersion fileFacts(const MovieTvPart& part, bool mvc) {
  MovieTvVersion file;
  file.container = part.container;
  file.width = part.width;
  file.height = part.height;
  file.kbps = part.kbps;
  file.duration = part.duration;
  file.mvc = mvc;
  return file;
}

std::optional<int> serverIndex(const MovieTvTrack* track) {
  if (!track) return {};
  const auto begin = track->id.data(), end = begin + track->id.size();
  int index = 0;
  const auto parsed = std::from_chars(begin, end, index);
  if (parsed.ec != std::errc() || parsed.ptr != end || index < 0) return {};
  return index;
}

json original(const MovieTvPart& part, const StreamPlan& plan) {
  json direct = {{"Type", "Video"}, {"Container", part.container}, {"VideoCodec", plan.video->codec}};
  if (plan.audio) direct["AudioCodec"] = plan.audio->codec;
  json subtitles = json::array();
  if (plan.subtitle) {
    auto format = plan.subtitle->codec;
    if (format == "pgs") format = "pgssub";
    if (format == "subrip") format = "srt";
    subtitles.push_back({{"Format", format}, {"Method", plan.subtitle->external ? "External" : "Embed"}});
  }
  return {{"Name", "Original"}, {"DirectPlayProfiles", json::array({direct})},
          {"TranscodingProfiles", json::array()}, {"SubtitleProfiles", std::move(subtitles)}};
}

// Height alone can leave the original picture size in the playlist.
// Bound both axes without enlarging a smaller source.
void pictureSize(HlsRequest& input, int lines, const DecodeLimits::Video& target) {
  const int height = lines ? std::min(lines, target.height) : target.height;
  const int width = lines && input.protocol == PlaybackProtocol::Emby
                        ? std::min(presetWidth(lines), target.width) : target.width;
  if (input.maxWidth <= 0 || input.maxHeight <= 0) {
    input.maxWidth = width;
    input.maxHeight = height;
    return;
  }
  const double scale = std::min({1., double(width) / input.maxWidth, double(height) / input.maxHeight});
  const auto fit = [scale](int size, int limit) {
    return std::min({size, limit, int(std::ceil(size * scale / 2) * 2)});
  };
  input.maxWidth = fit(input.maxWidth, width);
  input.maxHeight = fit(input.maxHeight, height);
}

std::string avcProfiles(const std::vector<std::string>& supported) {
  std::string profiles;
  for (const auto* name : {"high", "main", "baseline"}) {
    if (!supported.empty() && std::find(supported.begin(), supported.end(), name) == supported.end()) continue;
    if (!profiles.empty()) profiles += '|';
    profiles += name;
  }
  return profiles;
}

json videoProfile(const HlsRequest& input, int fps, const char* codec, const std::string& profiles) {
  json conditions = json::array();
  const auto bound = [&](const char* property, int value) {
    conditions.push_back({{"Property", property}, {"Condition", "LessThanEqual"},
                          {"Value", std::to_string(value)}, {"IsRequired", true}});
  };
  bound("Width", input.maxWidth);
  bound("Height", input.maxHeight);
  bound("VideoFramerate", fps);
  bound("VideoBitDepth", 8);
  conditions.push_back({{"Property", "VideoProfile"}, {"Condition", "EqualsAny"},
                        {"Value", profiles}, {"IsRequired", true}});
  return {{"Type", "Video"}, {"Codec", codec}, {"Conditions", std::move(conditions)}};
}

json streaming(const HlsRequest& input, int fps, int channels) {
  json stream = {{"Type", "Video"}, {"Context", "Streaming"}, {"Protocol", "hls"}, {"Container", "ts"},
                 {"VideoCodec", input.videoCodecs()}, {"AudioCodec", "aac"},
                 {"MaxAudioChannels", std::to_string(channels)}, {"SegmentLength", 3},
                 {"MinSegments", 1}, {"BreakOnNonKeyFrames", false}};
  json profile = {{"Name", "HLS"}, {"DirectPlayProfiles", json::array()},
                  {"TranscodingProfiles", json::array({stream})}, {"SubtitleProfiles", json::array()}};
  if (input.protocol == PlaybackProtocol::Emby) {
    auto& destination = profile["TranscodingProfiles"].front();
    destination["MaxWidth"] = input.maxWidth;
    destination["MaxHeight"] = input.maxHeight;
    return profile;
  }
  if (input.mode != StreamMode::Transcode) return profile;

  auto codecs = json::array();
  if (input.offerHevc) codecs.push_back(videoProfile(input, fps, "hevc", "main"));
  codecs.push_back(videoProfile(input, fps, "h264", input.avcProfiles));
  profile["CodecProfiles"] = std::move(codecs);
  return profile;
}

void setBitrate(PlaybackProfile& result, int kbps) {
  auto& body = result.body;
  if (kbps > 0) {
    body["MaxStreamingBitrate"] = int64_t(kbps) * 1000;
    body["DeviceProfile"]["MaxStreamingBitrate"] = body["MaxStreamingBitrate"];
  } else if (!result.hls || result.hls->mode != StreamMode::Transcode) {
    // Jellyfin defaults an omitted profile limit to 8 Mb/s. Keep that
    // budget for encodes, but don't let it rule out the original video.
    body["DeviceProfile"]["MaxStreamingBitrate"] = nullptr;
  }
}

}  // namespace

MovieTvResult<PlaybackProfile> playbackProfile(const MovieTvPart& part, bool mvc, const StreamRequest& request,
                                              const Decodes& decodes, double local, StreamPresets presets,
                                              PlaybackProtocol protocol, int connectionKbps) {
  const bool bounded = protocol == PlaybackProtocol::Emby;
  if (bounded) widthPresets(presets, part.width, request.selection.quality);
  else filePresets(presets, part, request.selection.quality);
  auto decision = planStream(fileFacts(part, mvc), part, request, decodes, connectionKbps, presets);
  if (auto* error = std::get_if<MovieTvError>(&decision)) return *error;
  auto& plan = std::get<StreamPlan>(decision);
  if (bounded && plan.lines && part.width > presetWidth(plan.lines))
    plan.route = Route::Encode;
  const bool direct = plan.route == Route::Original;
  if (!plan.video || plan.video->external || plan.video->codec.empty() || (direct && part.container.empty()))
    return MovieTvError{Reason::InvalidReply};
  const auto audio = serverIndex(plan.audio), subtitle = serverIndex(plan.subtitle);
  if (plan.audio && (!audio || plan.audio->external || plan.audio->codec.empty()))
    return MovieTvError{Reason::TrackUnavailable};
  if (plan.subtitle) {
    const bool separate = !direct || plan.subtitle->external;
    if (!subtitle || (separate && plan.subtitle->reference.empty())) return MovieTvError{Reason::TrackUnavailable};
  }

  PlaybackProfile result;
  result.qualities = std::move(plan.qualities);
  // HLS uses the whole file timeline and a separate caption, including
  // extracted embedded subtitles. Only direct inputs select subtitles here.
  auto& body = result.body;
  body = {{"EnableDirectPlay", direct}, {"EnableDirectStream", false}, {"EnableTranscoding", !direct},
          {"MediaSourceId", part.sourceId}, {"StartTimeTicks", direct ? std::llround(local * 10000000) : 0},
          {"SubtitleStreamIndex", direct ? subtitle.value_or(-1) : -1}};
  if (audio) body["AudioStreamIndex"] = *audio;
  if (direct) {
    body["DeviceProfile"] = original(part, plan);
    setBitrate(result, plan.kbps);
    return result;
  }

  // Keep AVC as the fallback even when the server can encode HEVC.
  if (!decodes.limits) return MovieTvError{Reason::NoTranscode};
  const auto& limits = *decodes.limits;
  const auto avc = std::find_if(limits.video.begin(), limits.video.end(),
                                 [](const auto& v) { return v.codec == "h264"; });
  const bool aac = limits.audioChannels > 0 &&
                   std::find(limits.audio.begin(), limits.audio.end(), "aac") != limits.audio.end();
  if (avc == limits.video.end() || (protocol == PlaybackProtocol::Jellyfin && avc->bits < 8) || (audio && !aac))
    return MovieTvError{Reason::NoTranscode};
  const bool copy = plan.route == Route::CopyVideo && plan.video->codec == "h264" &&
                    part.width > 0 && part.height > 0;
  const int channels = std::min(2, limits.audioChannels);
  // At low rates the server reserves at most 128 kb/s for audio.
  // Even stereo AAC above that needs permission to be re-encoded.
  if (plan.audio) {
    const bool reduce = plan.kbps > 0 && plan.kbps <= 640 && plan.audio->bitrate > 128000;
    result.convertAudio = plan.convertAudio || plan.audio->codec != "aac" || plan.audio->channels > channels || reduce;
  }
  auto mode = StreamMode::Transcode;
  if (copy) mode = result.convertAudio ? StreamMode::AudioConversion : StreamMode::Remux;
  result.hls = HlsRequest{{}, part.id, part.sourceId, {}, audio, mode, part.width, part.height,
                          plan.kbps, part.duration, protocol};
  if (!copy) pictureSize(*result.hls, plan.lines, *avc);
  if (!copy && avc->bits >= 8) {
    auto& input = *result.hls;
    input.avcProfiles = avcProfiles(avc->profiles);
    if (input.avcProfiles.empty()) return MovieTvError{Reason::NoTranscode};
    // A single Main decoder must cover the entire offer. Never shrink
    // the AVC target to fit a more limited HEVC path.
    input.offerHevc = std::any_of(limits.video.begin(), limits.video.end(), [&](const auto& v) {
      return v.codec == "hevc" && v.bits >= 8 && v.width >= input.maxWidth && v.height >= input.maxHeight &&
             v.fps >= avc->fps && std::find(v.profiles.begin(), v.profiles.end(), "main") != v.profiles.end();
    });
  }
  body["AllowVideoStreamCopy"] = copy;
  body["AllowAudioStreamCopy"] = !result.convertAudio;
  body["DeviceProfile"] = streaming(*result.hls, int(avc->fps), channels);
  setBitrate(result, plan.kbps);
  return result;
}

}  // namespace mediabrowser
