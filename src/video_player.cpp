// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "video_player.h"
#include "bluray.h"
#include "file_util.h"
#include "location.h"
#include "mpv_gl_context.h"
#include "partial_stream.h"
#include "range_fingerprint.h"
#include "remote.h"
#include "stash_stream.h"
#include "subtitle_look.h"

#include <thread>

#include "direct_video.h"
#include "platform.h"
#include "value_ranges.h"

#include <mpv/client.h>
#include <mpv/render_gl.h>

#include <algorithm>
#include <charconv>
#include <chrono>
#include <clocale>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string_view>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <linux/videodev2.h>
#include <malloc.h>
#include <sys/ioctl.h>
#include <unistd.h>

namespace {

constexpr const char* kBt1886 = "bt.1886";  // mpv's name for SDR video's transfer
// Enough for 60000/1001 -> 60 and small rounding errors in the reported rate.
constexpr double kMaxVideoChangePercent = 0.15;
// A PC's display counts as steady after this many even refreshes, 8 s at 120 Hz.
constexpr int kSteadyRefreshes = 960;
// Let the old images retire before confirming an out-of-memory failure.
constexpr double kVideoMemoryRetry = 0.25;

constexpr uint64_t kSizeReply = uint64_t(1) << 33;
constexpr uint64_t kTracksReply = uint64_t(1) << 34;
// 1 << 35 and 1 << 36: PlayerSleep's. 1 << 32: SeekQueue's.
constexpr uint64_t kLoadReply = uint64_t(1) << 37;
constexpr uint64_t kViewsReply = uint64_t(1) << 38;
constexpr uint64_t kTitleReply = uint64_t(1) << 39;
constexpr uint64_t kDurationReply = uint64_t(1) << 40;
constexpr uint64_t kAudioTimingReply = uint64_t(1) << 41;
constexpr uint64_t kSeekableReply = uint64_t(1) << 42;
constexpr uint64_t kPartialSeekReply = uint64_t(1) << 43;
// 1 << 44 and 1 << 45: player_stream.cpp's landing and EOF checks.
constexpr uint64_t kPositionReply = uint64_t(1) << 46;
constexpr uint64_t kSubtitleReply = uint64_t(1) << 47;
constexpr uint64_t kSidecarReply = uint64_t(1) << 48;
constexpr uint64_t kSidecarsReady = uint64_t(1) << 49;
constexpr uint64_t kSelectionReply = uint64_t(1) << 50;
constexpr uint64_t kAudioParamsReply = uint64_t(1) << 63;
constexpr uint64_t kPixelPathReply = 2;
constexpr uint64_t kCommandReply = 3;
// Properties observed with this come to LiveEdge (0: the player's own, 1:
// the counted ones).
constexpr uint64_t kLiveObserved = 4;
constexpr uint64_t kDownloadObserved = 5;
constexpr uint64_t kUnloadedReply = 6;
// A live stream's reads wait this long for data before mpv gives up on
// them: through a silence such as an ad break the program relaying it
// filters out (mpv's default is 60 s).
constexpr const char* kLiveNetworkTimeout = "300";
// How long the last file may take to close before a switch counts as failed.
constexpr double kCloseTimeout = 10.0;
// A wait for data shorter than this isn't shown (waiting()).
constexpr double kWaitShown = 0.5;
// ... nor a partial download's or a link's seek shorter than this: one that
// finds its data is done well inside it, one waiting for more isn't.
constexpr double kSeekWaitShown = 2.0;
// How long a viewer with nothing left to watch waits for a dropped
// connection: a video that plays, and one still opening.
constexpr double kReconnectWait = 25.0;
constexpr double kReconnectOpening = 10.0;

struct HeadsetDecoder {
  bool av1 = false;       // it takes AV1: SteamOS 0.5.10 and later
  bool outdated = false;  // the driver before SteamOS 0.5.10
};

// The headset's decoder, told by what its driver offers. Only the decoder's
// node is opened; most others are the cameras'.
HeadsetDecoder headsetDecoder() {
  std::error_code error;
  for (const auto& node : std::filesystem::directory_iterator("/sys/class/video4linux", error)) {
    std::ifstream nameFile(node.path() / "name");
    std::string name;
    if (!std::getline(nameFile, name) || name.find("iris-decoder") == std::string::npos) continue;
    const std::string path = "/dev/" + node.path().filename().string();
    const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) continue;
    HeadsetDecoder decoder;
    v4l2_capability cap{};
    const bool iris = ::ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0 &&
                      std::strcmp(reinterpret_cast<const char*>(cap.driver), "iris_driver") == 0;
    if (iris) {
      v4l2_fmtdesc format{};
      format.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
      for (; !decoder.av1 && ::ioctl(fd, VIDIOC_ENUM_FMT, &format) == 0; ++format.index)
        decoder.av1 = format.pixelformat == v4l2_fourcc('A', 'V', '0', '1');
      // As FFmpeg's decoder tells the two apart (iris_reports_minimum).
      v4l2_queryctrl minimum{};
      minimum.id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE;
      decoder.outdated = ::ioctl(fd, VIDIOC_QUERYCTRL, &minimum) != 0;
    }
    ::close(fd);
    if (iris) return decoder;
  }
  return {};
}

int setProperty(mpv_handle* mpv, const char* name, const std::string& value, uint64_t reply = 0) {
  const char* text = value.c_str();
  return mpv_set_property_async(mpv, reply, name, MPV_FORMAT_STRING, &text);
}

void replaceAll(std::string& text, const std::string& from, const std::string& to) {
  if (from.empty()) return;
  for (size_t pos = text.find(from); pos != std::string::npos; pos = text.find(from, pos + to.size()))
    text.replace(pos, from.size(), to);
}

// Keeps file names and folder structure out of the console output: the
// loaded file becomes <video>, any other absolute path becomes <path>.
std::string redactPaths(std::string text, const PlayerLoad& file) {
  // A link's title (load()) is its file's name: nothing after it is kept.
  constexpr std::string_view kTitle = "force-media-title";
  if (const size_t at = text.find(kTitle); at != std::string::npos) {
    const bool line = text.back() == '\n';
    text.replace(at + kTitle.size(), std::string::npos, line ? " <title>\n" : " <title>");
  }
  replaceAll(text, file.source.path, "<video>");
  if (!file.source.sound.empty()) replaceAll(text, file.source.sound, "<audio>");
  // mpv can print a failed external file's path unquoted, spaces and all.
  if (file.tracks)
    for (const auto& sub : file.tracks->external) replaceAll(text, sub.url, "<subtitle>");
  // A track's title, quoted in mpv's track lines, can be a file's or a
  // scene's name.
  const bool track = text.find("--vid=") != std::string::npos ||
                     text.find("--aid=") != std::string::npos ||
                     text.find("--sid=") != std::string::npos;
  std::string out;
  out.reserve(text.size());
  for (size_t i = 0; i < text.size();) {
    const char prev = i > 0 ? text[i - 1] : ' ';
    // A late message can name the previous movie, even inside another URL.
    const bool tokenStart = isMovieTvItem(std::string_view(text).substr(i)) ||
                            std::isspace(static_cast<unsigned char>(prev)) ||
                            std::strchr("'\"(=:[", prev) != nullptr;
    if (track && text[i] == '\'') {
      const size_t end = text.find('\'', i + 1);
      if (end != std::string::npos) {
        out += "'<title>'";
        i = end + 1;
        continue;
      }
    }
    // A path, or a link (letters, then ://).
    size_t scheme = i;
    while (tokenStart && scheme < text.size() && std::isalpha(static_cast<unsigned char>(text[scheme])))
      ++scheme;
    const bool link = scheme > i && text.compare(scheme, 3, "://") == 0;
    if (!tokenStart || (text[i] != '/' && !link)) {
      out += text[i++];
      continue;
    }
    // Quoted, it ends at its quote (names have spaces), else at a space.
    const bool quoted = prev == '\'' || prev == '"';
    const size_t close = quoted ? text.find(prev, i) : std::string::npos;
    if (close != std::string::npos)
      i = close;
    else
      while (i < text.size() && !std::isspace(static_cast<unsigned char>(text[i])) &&
             text[i] != '\'' && text[i] != '"')
        ++i;
    out += link ? "<link>" : "<path>";
  }
  return out;
}

// Why a stream didn't open, from the few log lines that say it plainly:
// FFmpeg's and mpv's own HTTP reader's, for a server not reached and for one
// that answered with an error (HTTP status 400 or more). None for any other.
std::optional<PlaybackFailure> networkFailure(const char* prefix, const char* text, bool playlist) {
  const auto starts = [text](const char* start) { return std::strncmp(text, start, std::strlen(start)) == 0; };
  const auto httpError = [playlist, text] {
    // Let the playlist reader handle transient segment errors itself.
    if (playlist) {
      const int code = std::atoi(std::strstr(text, "HTTP error ") + std::strlen("HTTP error "));
      if (code != 401 && code != 403 && code != 404 && code != 410) return PlaybackFailure::Error;
    }
    return PlaybackFailure::Refused;
  };
  if (std::strcmp(prefix, "ffmpeg") == 0) {
    // Not an address of several that failed before the next one answered.
    if ((starts("tcp: Connection to ") && !std::strstr(text, "trying next address")) ||
        starts("tcp: Failed to resolve hostname "))
      return PlaybackFailure::Unreachable;
    if (starts("http: HTTP error ") || starts("https: HTTP error ")) return httpError();
  } else if (std::strcmp(prefix, "curl") == 0) {
    if (starts("HTTP error ")) return httpError();
    for (const char* unreachable : {"Could not resolve hostname", "Couldn't resolve host", "Could not connect to server",
                                    "Couldn't connect to server", "Timeout was reached"})
      if (std::strstr(text, unreachable)) return PlaybackFailure::Unreachable;
  }
  return std::nullopt;
}

// Reads mpv's "chapter-list" property: an array of maps with time and title.
std::vector<Chapter> parseChapters(const mpv_node& list) {
  std::vector<Chapter> chapters;
  if (list.format != MPV_FORMAT_NODE_ARRAY) return chapters;
  for (int i = 0; i < list.u.list->num; ++i) {
    const mpv_node& item = list.u.list->values[i];
    if (item.format != MPV_FORMAT_NODE_MAP) continue;
    Chapter c;
    for (int k = 0; k < item.u.list->num; ++k) {
      const std::string key = item.u.list->keys[k];
      const mpv_node& v = item.u.list->values[k];
      if (key == "time" && v.format == MPV_FORMAT_DOUBLE) c.time = v.u.double_;
      else if (key == "title" && v.format == MPV_FORMAT_STRING) c.title = v.u.string;
    }
    chapters.push_back(c);
  }
  return chapters;
}

// Matroska often carries the average in a track tag rather than demux-bitrate.
int64_t taggedBitrate(const mpv_node& tags) {
  if (tags.format != MPV_FORMAT_NODE_MAP) return 0;
  for (int i = 0; i < tags.u.list->num; ++i) {
    const std::string_view key = tags.u.list->keys[i];
    const mpv_node& v = tags.u.list->values[i];
    if ((key != "BPS" && key != "BPS-eng") || v.format != MPV_FORMAT_STRING) continue;
    const std::string_view value = v.u.string;
    int64_t rate = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, rate);
    if (parsed.ec == std::errc() && parsed.ptr == end && rate > 0) return rate;
  }
  return 0;
}

// A track change can overtake the read even within one load. Keep mpv's
// positive int track id above the usual low 32 bits for the load number.
uint64_t audioParamsReply(const PlaybackState& p, uint64_t load) {
  if (p.audioCodec.empty()) return 0;  // the track can outlive its decoder
  for (const Track& t : p.tracks)
    if (t.selected && t.type == "audio" && t.id > 0 && t.id <= INT32_MAX)
      return kAudioParamsReply | (uint64_t(t.id) << 32) | uint32_t(load);
  return 0;
}

void fillMissingAudioParams(PlaybackState& p, const mpv_event_property& prop) {
  if (prop.format != MPV_FORMAT_NODE) return;
  const auto& params = *static_cast<const mpv_node*>(prop.data);
  if (params.format != MPV_FORMAT_NODE_MAP) return;
  for (int i = 0; i < params.u.list->num; ++i) {
    const std::string_view key = params.u.list->keys[i];
    const auto& v = params.u.list->values[i];
    if (key == "channels" && v.format == MPV_FORMAT_STRING && p.media.channels.empty())
      p.media.channels = v.u.string;
    if (v.format != MPV_FORMAT_INT64 || v.u.int64 <= 0 || v.u.int64 > INT32_MAX) continue;
    if (key == "channel-count" && !p.audioChannels) p.audioChannels = static_cast<int>(v.u.int64);
    if (key == "samplerate" && !p.media.sampleRate) p.media.sampleRate = static_cast<int>(v.u.int64);
  }
}

}  // namespace

// Reads mpv's "track-list" property: an array of maps, one per track.
std::vector<Track> VideoPlayer::parseTracks(const mpv_node& list, bool observed) {
  std::vector<Track> tracks;
  trackSources_.clear();
  if (observed) subtitleSelected_ = pictureSubtitle_ = false;
  if (list.format != MPV_FORMAT_NODE_ARRAY) return tracks;
  for (int i = 0; i < list.u.list->num; ++i) {
    const mpv_node& item = list.u.list->values[i];
    if (item.format != MPV_FORMAT_NODE_MAP) continue;
    Track t;
    const mpv_node_list* tags = nullptr;
    std::optional<int> index;
    std::string_view url;
    for (int k = 0; k < item.u.list->num; ++k) {
      const std::string key = item.u.list->keys[k];
      const mpv_node& v = item.u.list->values[k];
      if (key == "id" && v.format == MPV_FORMAT_INT64) t.id = v.u.int64;
      else if (key == "type" && v.format == MPV_FORMAT_STRING) t.type = v.u.string;
      else if (key == "title" && v.format == MPV_FORMAT_STRING) t.title = v.u.string;
      else if (key == "lang" && v.format == MPV_FORMAT_STRING) t.lang = v.u.string;
      else if (key == "codec" && v.format == MPV_FORMAT_STRING) t.codec = v.u.string;
      else if (key == "codec-profile" && v.format == MPV_FORMAT_STRING) t.profile = v.u.string;
      else if (key == "demux-bitrate" && v.format == MPV_FORMAT_INT64 && v.u.int64 > 0)
        t.bitrate = v.u.int64;
      else if (key == "metadata" && v.format == MPV_FORMAT_NODE_MAP) {
        tags = v.u.list;
        if (!t.bitrate) t.bitrate = taggedBitrate(v);
      } else if (key == "selected" && v.format == MPV_FORMAT_FLAG) t.selected = v.u.flag != 0;
      else if (key == "external" && v.format == MPV_FORMAT_FLAG) t.external = v.u.flag != 0;
      else if (key == "forced" && v.format == MPV_FORMAT_FLAG) t.forced = v.u.flag != 0;
      else if (key == "commentary" && v.format == MPV_FORMAT_FLAG) t.commentary = v.u.flag != 0;
      else if (key == "hearing-impaired" && v.format == MPV_FORMAT_FLAG) t.hearingImpaired = v.u.flag != 0;
      else if (key == "visual-impaired" && v.format == MPV_FORMAT_FLAG) t.visualImpaired = v.u.flag != 0;
      else if (key == "audio-channels" && v.format == MPV_FORMAT_INT64) t.channels = v.u.int64;
      else if (key == "src-id" && v.format == MPV_FORMAT_INT64) t.sourceId = v.u.int64;
      else if (key == "ff-index" && v.format == MPV_FORMAT_INT64 && v.u.int64 >= 0) index = v.u.int64;
      else if (key == "external-filename" && v.format == MPV_FORMAT_STRING) url = v.u.string;
    }
    if ((!providerInput() || !observed) && t.external && url.substr(0, 9) != "memory://") t.externalFile = url;
    if (file_.refreshOnWake) t.title.clear();  // may be the playlist or segment name
    bool search = false;
    if (file_.tracks && (t.type == "audio" || t.type == "sub")) {
      if (!t.external) {
        trackSources_.push_back({t.id, t.type == "audio", index});
      } else if (t.type == "sub") {
        const auto& subs = file_.tracks->external;
        for (size_t n = 0; n < subs.size(); ++n)
          if (subs[n].url == url) {
            search = !subs[n].searchId.empty();
            if (!search && subs[n].streamId.empty()) t.externalFile = url;
            if (!subs[n].title.empty()) t.title = subs[n].title;
            if (!subs[n].lang.empty()) t.lang = subs[n].lang;
            trackSources_.push_back({t.id, false, {}, n});
            break;
          }
      }
    }
    // For separate sound, mpv can invent a title from the signed URL.
    // Only a title in the stream tags belongs in a remembered choice.
    if (!file_.source.sound.empty() && t.external && t.type == "audio") {
      t.title.clear();
      for (int k = 0; tags && k < tags->num; ++k)
        if (tags->values[k].format == MPV_FORMAT_STRING && lowerCase(tags->keys[k]) == "title")
          t.title = tags->values[k].u.string;
    }
    if (observed && t.type == "sub" && t.selected) {
      subtitleSelected_ = true;
      pictureSubtitle_ |= isPictureSubtitle(t.codec);
    }
    // The search selector owns this row, including trials not yet accepted.
    if (!observed || !search) tracks.push_back(t);
  }
  return tracks;
}

// Once for this load's own track-list reply, never an observer update.
void VideoPlayer::selectInitialTracks() {
  auto user = std::move(*beforeTracks_);
  beforeTracks_.reset();
  const auto& wanted = *file_.tracks;
  if (user.audio) {
    selectAudio(*user.audio);
  } else if (wanted.audioIndex) {
    const auto audio = std::find_if(trackSources_.begin(), trackSources_.end(), [&](const TrackSource& t) {
      return t.audio && t.index == wanted.audioIndex;
    });
    setProperty(mpv_, "aid", audio == trackSources_.end() ? "auto" : std::to_string(audio->id));
  }
  if (tracks_.audio.stage == Selection::Stage::Verify) verifyTrack(true);
  if (const auto* id = std::get_if<int64_t>(&user.subtitle)) return selectSubtitle(*id);
  if (const auto* path = std::get_if<std::string>(&user.subtitle)) return attachSubtitle(*path, false);
  for (const auto& t : trackSources_) {
    if (t.audio) continue;
    if (wanted.subtitleIndex ? t.index == wanted.subtitleIndex
                             : t.sidecar && wanted.external[*t.sidecar].selected) {
      setProperty(mpv_, "sid", std::to_string(t.id));
      break;
    }
  }
  if (tracks_.subtitle.stage == Selection::Stage::Verify) verifyTrack(false);
}

VideoPlayer::~VideoPlayer() {
  if (render_) mpv_render_context_free(render_);
  releaseTarget();
  if (mpv_) mpv_terminate_destroy(mpv_);
}

bool VideoPlayer::init(const std::string& hwdec, GlInterop& interop, const MpvGlContext& glContext,
                        bool timing, bool decoderQueue) {
  timing_ = timing;
  counting_ = timing;
  interop_ = &interop;
  export_.magic = VIDEO_EXPORT_MAGIC;
  export_.size = sizeof(export_);
  export_.fence_fd = -1;
  video_.init(interop);
  // libmpv refuses to start unless numbers are formatted the C way.
  std::setlocale(LC_NUMERIC, "C");

  mpv_ = mpv_create();
  if (!mpv_) {
    std::fprintf(stderr, "mpv_create failed\n");
    return false;
  }
  if (!glContext.configure(mpv_)) return false;
  mpv_set_option_string(mpv_, "vo", "libmpv");
  mpv_set_option_string(mpv_, "hwdec", hwdec.c_str());
  // mpv 0.42 shows only one program's tracks of a multi-program MPEG-TS,
  // and the menus have no program picker: list them all, as before.
  mpv_set_option_string(mpv_, "flatten-editions", "yes");
  if (hwdec == "v4l2m2m-copy" || hwdec == "v4l2m2m") {
    if (kStandaloneHeadset && decoderQueue) {
      // V4L2 calls can block mpv's playback core past a frame's deadline.
      mpv_set_option_string(mpv_, "vd-queue-enable", "yes");
      mpv_set_option_string(mpv_, "vd-queue-max-samples", "2");
    }
    // Frame's decoder must know bit depth/chroma before selecting V4L2.
    // mpv's native MKV demuxer and abbreviated lavf probing can omit them,
    // bypassing the private decoder's unsupported-format fallback.
    mpv_set_option_string(mpv_, "demuxer", "lavf");
    mpv_set_option_string(mpv_, "demuxer-lavf-probe-info", "yes");
    // Iris can report a few damaged leading frames after an HEVC seek.
    // The private mpv patch discards these; allow recovery before falling back.
    mpv_set_option_string(mpv_, "hwdec-software-fallback", "8");
    // Iris stalled on a 4K VP9 file without reporting an error, so mpv never
    // fell back and the picture froze. Software decodes 4K60 VP9 at about
    // 170 fps on the Frame's cores; H.264 and HEVC stay on the hardware, and
    // AV1 where the decoder takes it (8K AV1 plays at about 28 fps in software).
    const HeadsetDecoder decoder = kStandaloneHeadset ? headsetDecoder() : HeadsetDecoder{};
    hardwareAv1_ = decoder.av1;
    outdatedDriver_ = decoder.outdated;
    mpv_set_option_string(mpv_, "hwdec-codecs", hardwareAv1_ ? "h264,hevc,av1" : "h264,hevc");
    decodes_ = {{"h264", "hevc"}, true, {}};
    if (hardwareAv1_) decodes_.codecs.push_back("av1");
    // The direct decoder can export Main 10 surfaces. The copy path can't.
    if (hwdec == "v4l2m2m") {
      decodes_.tenBit.push_back("hevc");
      if (hardwareAv1_) decodes_.tenBit.push_back("av1");
    }
  } else if (!kStandaloneHeadset) {
    // mpv's own hardware decoding (or software, asked for), with software
    // behind it: a PC plays all four.
    decodes_ = {{"h264", "hevc", "vp9", "av1"}, hwdec != "no", {"hevc", "vp9", "av1"}};
  }
  if (hwdec.rfind("nvdec", 0) == 0) {
    // Spare decoder frames beyond the video's reference frames, each a full
    // frame of video memory (8K 10-bit: about 290 MB). mpv keeps 6 for
    // interpolation, which this player doesn't use; 2 played five 6K-8K HEVC
    // files with seeks as 6 did. 3 keeps one in hand: 0.5-0.9 GB less at 8K.
    mpv_set_option_string(mpv_, "hwdec-extra-frames", "3");
  }
  mpv_set_option_string(mpv_, "keep-open", "yes");
  // A still image (e.g. a cover) stays rather than ending playback after a second.
  mpv_set_option_string(mpv_, "image-display-duration", "inf");
  mpv_set_option_string(mpv_, "idle", "yes");
  // We size the texture and place it on the screen. Fitting it again here
  // would bake black bars into stereo frames stored at their native size.
  mpv_set_option_string(mpv_, "keepaspect", "no");
  // Output sRGB into an sRGB texture: sampling and mipmapping decode it to
  // linear light, like the old float texture, at a fraction of the cost (an 8K
  // frame drew in ~13 ms into RGBA16F, ~0.6 ms into SRGB8_ALPHA8).
  // HDR is tone-mapped by mpv. SDR keeps its own values once its transfer is
  // known (applyTargetTrc).
  mpv_set_option_string(mpv_, "target-trc", "srgb");
  mpv_set_option_string(mpv_, "target-prim", "bt.709");
  // The frame is drawn at its own size, so only chroma is scaled. mpv's
  // default high-quality kernels cost 14-28 ms per 8K frame; bilinear 0.6 ms.
  mpv_set_option_string(mpv_, "scale", "bilinear");
  mpv_set_option_string(mpv_, "dscale", "bilinear");
  mpv_set_option_string(mpv_, "cscale", "bilinear");
  mpv_set_option_string(mpv_, "correct-downscaling", "no");
  mpv_set_option_string(mpv_, "linear-downscaling", "no");
  mpv_set_option_string(mpv_, "sigmoid-upscaling", "no");
  // HDR video on the headset's SDR displays: the BT.2390 tone curve, with
  // the brightness measured per scene.
  // (The render API draws with vo_gpu, which knows fewer curves than gpu-next.)
  mpv_set_option_string(mpv_, "tone-mapping", "bt.2390");
  mpv_set_option_string(mpv_, "hdr-compute-peak", "yes");
  // Keep the videos' own metadata (titles, descriptions) out of the log.
  mpv_set_option_string(mpv_, "display-tags", "");
  // Titles and other tags are too short to guess an encoding from.
  mpv_set_option_string(mpv_, "metadata-codepage", "UTF-8-BROKEN");
  // FFmpeg's demuxer warns about harmless things (e.g. fonts attached to MKV
  // files, "could not find codec parameters"); only its errors are of use.
  mpv_set_option_string(mpv_, "msg-level", "ffmpeg/demuxer=error");
  // The 8-bit target would band 10-bit sources; dithering costs nothing measurable.
  mpv_set_option_string(mpv_, "dither-depth", "8");
  // How a PC smooths steps in gradients, where updateVideoSize turns it on:
  // little enough to keep detail, and without noise of its own.
  mpv_set_option_string(mpv_, "deband-threshold", "36");
  mpv_set_option_string(mpv_, "deband-grain", "0");
  // No early frames when timing to audio: render() never blocks for the target.
  mpv_set_option_string(mpv_, "video-timing-offset", "0");
  mpv_set_option_string(mpv_, "video-sync-max-video-change", std::to_string(kMaxVideoChangePercent).c_str());
  // Text subtitles in the picture. mpv's sizes are for a picture 720 rows high,
  // its font size the height of Noto Sans' lines, 1.362 times the font's size.
  const float letters = 720 * subtitle_look::kSize;
  mpv_set_option_string(mpv_, "sub-bold", "yes");
  mpv_set_option_string(mpv_, "sub-font-size", std::to_string(letters * 1.362f).c_str());
  mpv_set_option_string(mpv_, "sub-outline-size", std::to_string(letters * subtitle_look::kOutline).c_str());
  mpv_set_option_string(mpv_, "sub-outline-color", ("0/0/0/" + std::to_string(subtitle_look::kOutlineOpacity)).c_str());
  // mpv's OSD would be cut in half on stereo video; the VR menu replaces it.
  mpv_set_option_string(mpv_, "osd-level", "0");
  // Links play as mpv opens them itself, never through yt-dlp.
  mpv_set_option_string(mpv_, "ytdl", "no");
  // A large read-ahead buffer, so 8K streams survive slow moments. It fills at
  // once, even from a local disk, so on the Frame, whose memory the GPU,
  // SteamVR and Steam share, it is smaller: 384 MiB is still about 40 s of
  // 80 Mbit/s 8K (1.5 GiB was over 2 minutes).
  mpv_set_option_string(mpv_, "cache", "yes");
  // The system keeps a volume, mute and output for each name. mpv's own would
  // share them with every other mpv.
  mpv_set_option_string(mpv_, "audio-client-name", "VideoFrameVR");
  // The volume goes up to the highest the user chose (Sound), at most this.
  mpv_set_option_string(mpv_, "volume-max", std::to_string(value_range::kVolume.most).c_str());
  mpv_set_option_string(mpv_, "demuxer-max-bytes", kStandaloneHeadset ? "384MiB" : "1536MiB");
  mpv_set_option_string(mpv_, "demuxer-max-back-bytes", kStandaloneHeadset ? "64MiB" : "256MiB");
  // Info and up, as msg-level above says per module ("info" would ignore it).
  mpv_request_log_messages(mpv_, "terminal-default");
  // Benchmark hook: VIDEOFRAMEVR_MPV_OPTS="key=value,key=value" overrides the above.
  if (const char* extra = std::getenv("VIDEOFRAMEVR_MPV_OPTS")) {
    std::string opts = extra;
    size_t start = 0;
    while (start < opts.size()) {
      size_t end = opts.find(',', start);
      if (end == std::string::npos) end = opts.size();
      const std::string pair = opts.substr(start, end - start);
      const size_t eq = pair.find('=');
      if (eq != std::string::npos) {
        const std::string key = pair.substr(0, eq), value = pair.substr(eq + 1);
        const int rc = mpv_set_option_string(mpv_, key.c_str(), value.c_str());
        std::printf("mpv override applied, result %d\n", rc);
      }
      start = end + 1;
    }
  }

  spatial_.attach(mpv_);
  if (mpv_initialize(mpv_) < 0) {
    std::fprintf(stderr, "mpv_initialize failed\n");
    return false;
  }
  remote::addTo(mpv_, false, &remote_);
  partial_stream::addTo(mpv_);
  addServerStreams(mpv_, false, &remote_);
  bdmv::addTo(mpv_, false, &remote_);
  // This app's own mpv decodes both views of 3D Blu-ray (MVC) video.
  char* mvc = mpv_get_property_string(mpv_, "option-info/vd-lavc-mvc/name");
  bdmv::setPlayBothViews(mvc != nullptr);
  mpv_free(mvc);
  char* requestSize = mpv_get_property_string(mpv_, "option-info/curl-max-request-size/name");
  curlRequestSize_ = requestSize != nullptr;
  mpv_free(requestSize);
  seeks_.init(mpv_, timing_);
  sleep_.init(mpv_);
  mpv_observe_property(mpv_, 0, "time-pos", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "duration", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "speed", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "demuxer-cache-time", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "demuxer-cache-idle", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, 0, "pause", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, 0, "volume", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "mute", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, 0, "media-title", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "file-size", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, 0, "file-format", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "track-list", MPV_FORMAT_NODE);
  // Available even while mpv itself does not draw the subtitles.
  mpv_observe_property(mpv_, 0, "sub-text", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "eof-reached", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, 0, "paused-for-cache", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, 0, "seeking", MPV_FORMAT_FLAG);
  mpv_observe_property(mpv_, 0, "video-format", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "video-params", MPV_FORMAT_NODE);
  mpv_observe_property(mpv_, 0, "video-params/pixelformat", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "video-params/gamma", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "video-params/primaries", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "container-fps", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "audio-codec-name", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "audio-params/channel-count", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, 0, "audio-params/channels", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 0, "audio-params/samplerate", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, 0, "chapter-list", MPV_FORMAT_NODE);
  mpv_observe_property(mpv_, 0, "chapter", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, 0, "ab-loop-a", MPV_FORMAT_DOUBLE);  // "no" comes as none
  mpv_observe_property(mpv_, 0, "ab-loop-b", MPV_FORMAT_DOUBLE);
  mpv_observe_property(mpv_, 0, "video-mvc", MPV_FORMAT_STRING);
  // Always: the strip warns of software decoding. It changes only as a
  // decoder starts.
  mpv_observe_property(mpv_, 1, "hwdec-current", MPV_FORMAT_STRING);
  mpv_observe_property(mpv_, 1, "video-params/hw-pixelformat", MPV_FORMAT_STRING);
  if (timing_) {
    setCounting(true);
    // Separate userdata keeps diagnostic events out of the playback/UI state.
    mpv_observe_property(mpv_, 1, "avsync", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, 1, "demuxer-cache-duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(mpv_, 1, "paused-for-cache", MPV_FORMAT_FLAG);
    mpv_observe_property(mpv_, 1, "seeking", MPV_FORMAT_FLAG);
  }

  if (!glContext.createRenderContext(mpv_, &render_)) {
    std::fprintf(stderr, "mpv_render_context_create failed\n");
    return false;
  }
  describeDecodes(decodes_, hwdec, kStandaloneHeadset, hardwareAv1_);
  return true;
}

void VideoPlayer::setCounting(bool on) {
  counting_ = on || timing_;
  if (!counting_ || countsObserved_ || !mpv_) return;
  countsObserved_ = true;
  mpv_observe_property(mpv_, 1, "frame-drop-count", MPV_FORMAT_INT64);
  mpv_observe_property(mpv_, 1, "decoder-frame-drop-count", MPV_FORMAT_INT64);
}

static double nowSeconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// Same open, new track numbers. A wake can intervene after a pick was
// confirmed but before the session takes it.
void VideoPlayer::reload(const PlayerLoad& request) {
  auto changes = std::move(tracks_.changes);
  load(request, 0, std::move(tracks_.remembered));
  tracks_.changes = std::move(changes);
}

void VideoPlayer::switchSource(const StreamSource& next, const StreamPreview& preview) {
  PlayerLoad again = file_;
  if (again.renewable) again.preview = preview;
  again.retryToken = 0;
  again.source = next;
  if (next.path != path()) again.tracks.reset();  // indices belong to the original file
  // An unsuccessful open restores mpv's global pause value. Keep the
  // pause and start we asked for until a picture actually plays.
  if (!failed() && (!loading() || leadIn_)) again.paused = playback_.paused;
  if (!again.live) again.start = std::max(0.0, seeks_.destination(lastPosition_));
  reload(again);
}

void VideoPlayer::roomShown() {
  if (leadIn_ && leadIn_->phase == LeadIn::Phase::WaitingForRoom)
    leadIn_ = LeadIn{LeadIn::Phase::Running, nowSeconds(), leadIn_->seconds};
}

double VideoPlayer::leadInRemaining() const {
  if (!leadIn_ || failed()) return 0;
  if (leadIn_->phase == LeadIn::Phase::WaitingForRoom) return leadIn_->seconds;
  return std::max(0.0, leadIn_->since + leadIn_->seconds - nowSeconds());
}

bool VideoPlayer::showLoadingNotice() const {
  // A slow open still needs feedback. Keep the screen clear during the cue.
  return !leadIn_ || leadIn_->seconds == 0 || failed() ||
         (leadIn_->phase == LeadIn::Phase::WaitingForRoom && nowSeconds() - leadIn_->since > kWaitShown);
}

void VideoPlayer::skipLeadIn() {
  if (leadIn_) leadIn_ = LeadIn{LeadIn::Phase::Running, nowSeconds(), 0};
}

void VideoPlayer::resetTracks() {
  if (tracks_.sidecars) mpv_abort_async_command(mpv_, kSidecarReply + loadRequest_);
  if (tracks_.subtitle.attaching()) mpv_abort_async_command(mpv_, tracks_.subtitle.reply);
  sidecarSubtitles_ = {};
  tracks_ = {};
}

void VideoPlayer::load(const PlayerLoad& request, double leadIn,
                       std::optional<TrackChoices> choices) {
  resetTracks();
  tracks_.remembered = std::move(choices);
  loadMedia(request, leadIn);
}

// Per-file options so neither the audio track nor a site's request size
// follows the viewer to another video. %n% quotes n bytes as they are.
static std::string streamOptions(const PlayerLoad& request, bool curlRequestSize) {
  std::string options;
  const auto& source = request.source;
  const auto quote = [](const std::string& s) { return "%" + std::to_string(s.size()) + "%" + s; };
  if (request.refreshOnWake) {
    options += ",tls-verify=yes";
    if (request.tunnelPort)
      options += ",demuxer=lavf,http-proxy=http://127.0.0.1:" + std::to_string(request.tunnelPort);
  } else if (kStandaloneHeadset && !request.live && !isPartialDownload(source.path) &&
             !bdmv::isDiscImage(source.path)) {
    // Leave live streams and negotiated server streams on their own playback schedule.
    if (remote::isRemote(source.path) || isStashScene(source.path) || isMovieTvItem(source.path) ||
        isHttpLink(source.path))
      // Refilled once both marks are reached: the buffer (init()) can't hold that many seconds of the largest files.
      // Keeps more of what has played than init() does, so that going back a little doesn't wait for the network.
      options += ",cache-secs=45,demuxer-hysteresis-secs=30,demuxer-hysteresis-bytes=288MiB,demuxer-max-back-bytes=256MiB";
    // A file here: once full, the buffer (init()) is refilled when half of it has played.
    else if (!isStream(source.path))
      options += ",demuxer-hysteresis-bytes=192MiB";
  }
  if (const auto title = request.title.empty() && !request.refreshOnWake ? linkTitle(source.path) : request.title;
      !title.empty())
    options += ",force-media-title=" + quote(title);
  if (!source.sound.empty()) options += ",audio-files-append=" + quote(source.sound);
  // Keep choices file-local. Don't start the wrong soundtrack or let mpv
  // discover a second copy of a subtitle before we have the track ids.
  if (request.tracks) {
    options += request.tracks->audioIndex ? ",aid=no,sid=no,sub-auto=no" : ",aid=auto,sid=no,sub-auto=no";
    // A late sub-add can land on the next movie. mpv opens sub-files on
    // its worker as part of this load. ':' separates paths even inside a
    // length-quoted option, so escape it in each locator.
    std::string paths;
    for (const auto& sub : request.tracks->external) {
      if (sub.url.empty()) continue;
      if (!paths.empty()) paths += ':';
      for (char c : sub.url) {
        if (c == ':') paths += '\\';
        paths += c;
      }
    }
    if (!paths.empty()) options += ",sub-files=" + quote(paths);
  }
  // A playlist's segments are asked for again for about 11 s too, as a file
  // is by default: skipping them would soon end the video. Not where the
  // server's reader does that itself.
  if (!request.segmentRetry && isHttpLink(source.path))
    options += ",demuxer-lavf-o=" + quote("reconnect=1,reconnect_on_network_error=1,reconnect_delay_max=7");
  if (source.requestBytes > 0) {
    const std::string size = std::to_string(source.requestBytes);
    options += curlRequestSize ? ",curl-max-request-size=" + size
                               : ",stream-lavf-o=" + quote("request_size=" + size);
  }
  if (kStandaloneHeadset && request.hardwareOnly) options += ",hwdec-software-fallback=no";
  return options;
}

void VideoPlayer::loadMedia(const PlayerLoad& request, double leadIn) {
  demand_.reset();
  landing_.reset();
  const std::string& path = request.source.path;
  if (sleep_.closeUnsent())
    closeVideoForSleep(false);
  if (export_.close_pending && !videoReleaseComplete()) {
    sleep_.deferLoad(request);
    startOpening(Postponed{});  // what is loaded isn't what is asked for
    return;
  }
  const bool wasAsleep = !sleep_.awake();
  sleep_.cancel();
  ++sizeRequest_;
  ++loadRequest_;
  file_ = request;
  sessionInputSeen_ |= request.refreshOnWake;
  lastPosition_ = request.start.value_or(0);
  const bool localPartial = isPartialDownload(path) && !remote::isRemote(path);
  if (!request.tracks && (!isStream(path) || isStashScene(path))) {
    std::packaged_task<std::vector<SubtitleFile>()> find([path] {
      std::vector<SubtitleFile> subtitles;
      if (remote::isRemote(path))
        for (const std::string& sub : remote::subtitlesBeside(path)) subtitles.push_back({remote::mpvUrl(sub, true)});
      else if (!isStream(path))
        for (const std::string& sub : localSubtitles(normalLocalPath(path))) subtitles.push_back({sub});
      else {
        // Match the title mpv gives the downloaded copy's sidecar: the
        // part after the movie's name. Keep different source formats
        // distinguishable when the scene offers both for one language.
        const auto captions = stashCaptions(path);
        for (const StashCaption& c : captions) {
          const bool multiple = std::any_of(captions.begin(), captions.end(), [&](const StashCaption& other) {
            return other.language == c.language && other.type != c.type;
          });
          const auto& format = multiple ? c.type : c.format;
          subtitles.push_back({"memory://" + c.text,
                               (c.language.empty() ? "" : c.language + ".") + format, c.language});
        }
      }
      return subtitles;
    });
    sidecarSubtitles_ = find.get_future();
    std::thread(std::move(find)).detach();
  }
  startOpening(Sent{nowSeconds()});
  const bool paused = request.paused || (wasAsleep && sleep_.paused());
  if (!subtitleAdds_.empty()) forgetLastFile();
  playback_.endReached = false;
  playback_.previewFrom = request.preview.from;
  if (providerInput()) {
    playback_.duration = request.titleDuration;
    playback_.position = playback_.bufferedUntil = 0;
    playback_.paused = request.paused;
    playback_.title = request.title;
    if (request.refreshOnWake && request.start)
      landing_ = Landing{Landing::Stage::Starting, *request.start, false};
  }
  if (request.tracks) beforeTracks_.emplace();
  if (leadIn > 0 && !wasAsleep) {
    leadIn_ = LeadIn{LeadIn::Phase::WaitingForRoom, nowSeconds(), leadIn};
    playback_.paused = false;
  } else if (!request.source.sound.empty() || waitingForTracks() || !subtitleAdds_.empty()) {
    // Hold both streams until we have checked the separate audio and
    // matched tracks. Keep pause changes while draining old additions.
    leadIn_ = LeadIn{LeadIn::Phase::Running, nowSeconds(), 0};
    playback_.paused = paused;
  }
  cacheWaitSince_.reset();
  seekingSince_.reset();
  edge_.load(path);
  // A live stream's cache is followed while it plays; nothing else's.
  if (request.live && !live_.on()) mpv_observe_property(mpv_, kLiveObserved, "demuxer-cache-state", MPV_FORMAT_NODE);
  if (!request.live && live_.on()) mpv_unobserve_property(mpv_, kLiveObserved);
  std::int64_t byteLimit = 0;  // mpv's own: VIDEOFRAMEVR_MPV_OPTS can change it
  mpv_get_property(mpv_, "demuxer-max-bytes", MPV_FORMAT_INT64, &byteLimit);
  live_.load(request.live, byteLimit);
  // A live stream has no length and hasn't ended: none of the last file's
  // holds while it answers (its duration observer keeps 0).
  if (request.live) {
    playback_.duration = 0;
    playback_.endReached = false;
  }
  exportRefused_ = compressedRefused_ = keyedHdr_ = false;
  seeks_.reset();
  if (direct_) direct_->resetTone(true);
  // The scene shows nothing until the new first frame, and the old decoder's
  // session lasts while any of its frames is held (pollEvents()).
  dropDirect();
  if (direct_) direct_->dropStill();
  // File-local track selection restores itself when this file closes. A
  // sleeping file's vid=no must never disable the next file or reopen the old.
  // Even identical track layouts mustn't inherit the last file's picks.
  // No file starts with the last one's A-B loop.
  const std::string discOptions = bdmv::mpvOptions(path);
  baseViewRight_ = !discOptions.empty();
  const bool off = tracks_.remembered && tracks_.remembered->subtitle &&
                   tracks_.remembered->subtitle->source == TrackChoice::Source::Off;
  // Without a start, mpv's own: a live stream's newest part, where start=0
  // would be its oldest.
  std::string startOption;
  if (request.start) startOption = "start=" + std::to_string(*request.start - inputBegin()) + ",";
  if (request.fromKeyframe) startOption += "hr-seek=no,";
  startOption += "vid=auto,ab-loop-a=no,ab-loop-b=no,pause=";
  startOption += leadIn_ || paused ? "yes" : "no";
  if (!request.tracks) startOption += off ? ",aid=auto,sid=no" : ",aid=auto,sid=auto";
  startOption += discOptions;
  // A title of several clips opens as a list of them, which the demuxer set
  // for the Frame (init()) can't read. mpv picks that one for each clip itself.
  if (bdmv::isDiscImage(path)) startOption += ",demuxer=";
  startOption += repeat_ && !request.part ? ",loop-file=inf" : ",loop-file=no";
  if (request.live) startOption += std::string(",network-timeout=") + kLiveNetworkTimeout;
  // For exact seeks and starts. Those to a keyframe go where they are told.
  else if (isTransportStream(path))
    startOption += ",hr-seek-demuxer-offset=" + std::to_string(kTransportStreamLead);
  startOption += streamOptions(request, curlRequestSize_);
  loadFile(bdmv::isDiscImage(path) ? bdmv::mpvUrl(path)
           : localPartial          ? partial_stream::mpvUrl(path)
                                   : remote::mpvUrl(path),
           std::move(startOption));
}

void VideoPlayer::watchDownload() {
  if (!downloadKbps_ && mpv_observe_property(mpv_, kDownloadObserved, "cache-speed", MPV_FORMAT_INT64) >= 0)
    downloadKbps_ = 0;
}

void VideoPlayer::startOpening(Opening stage) {
  if (downloadKbps_) {
    mpv_unobserve_property(mpv_, kDownloadObserved);
    downloadKbps_.reset();
  }
  leadIn_.reset();
  trackSources_.clear();
  pickingSubtitle_.reset();
  beforeTracks_.reset();
  opening_ = std::move(stage);
  firstFrame_ = std::holds_alternative<Idle>(opening_) ? FirstFrame::Shown : FirstFrame::Waiting;
  opened_ = false;
  current_ = false;
  countedEntry_.reset();
  failure_ = Failure::None;
  logFailure_.reset();
  openingTold_ = Failure::Error;
  logReachedLoad_ = false;
  remote_.failed = false;
  outOfReachSince_.reset();
  gpuRetry_ = GpuRetry::None;
  playback_.title.clear();  // "Loading …" until this file's title, not the last one's
  playback_.views = TwoViews::No;  // until mpv says (setViews())
  playback_.readAhead = false;     // not the last file's (SeekPreview opens on it)
  playback_.tracks.clear();
  if (lastFileOnly()) forgetLastFile();
  else updateChapters();
}

// What mpv tells of a file as it ends (onPropertyGone()), while it tells
// nothing more of it (lastFileOnly()).
void VideoPlayer::forgetLastFile() {
  PlaybackState& p = playback_;
  p.position = p.duration = p.bufferedUntil = p.fps = 0;
  p.audioChannels = 0;
  p.media = {};
  p.endReached = false;
  p.tracks.clear();
  p.subtitleText.clear();
  p.videoCodec.clear();
  p.pixelFormat.clear();
  p.audioCodec.clear();
  updateDisplaySync();
  subtitleSelected_ = pictureSubtitle_ = false;
  updateSubtitleVisibility();
  mpvChapters_.clear();
  mpvChapter_ = -1;
  updateChapters();
  cacheWaitSince_.reset();
  seekingSince_.reset();
}

void VideoPlayer::fileStarted() {
  opening_ = Started{};
  if (failure_ == Failure::CloseTimedOut) {  // late, but it closed after all
    failure_ = Failure::None;
    firstFrame_ = FirstFrame::Waiting;
  }
}

void VideoPlayer::reopened() {
  firstFrame_ = FirstFrame::Waiting;
  if (Loaded* file = loaded()) file->sized = false;
}

std::optional<double> VideoPlayer::unstartedSince() const {
  if (const Draining* wait = std::get_if<Draining>(&opening_)) return wait->at;
  if (const Sent* sent = std::get_if<Sent>(&opening_)) return sent->at;
  if (const Answered* answered = std::get_if<Answered>(&opening_)) return answered->sentAt;
  return std::nullopt;
}

void VideoPlayer::loadFile(std::string url, std::string options) {
  // mpv can finish opening a cancelled subtitle and attach it to whatever
  // file is playing then. Let those commands finish before the next loadfile.
  if (!subtitleAdds_.empty()) {
    command("stop");
    opening_ = Draining{nowSeconds(), std::move(url), std::move(options)};
    return;
  }
  opening_ = Sent{nowSeconds()};  // the last file's close is timed from here
  const char* cmd[] = {"loadfile", url.c_str(), "replace", "-1", options.c_str(), nullptr};
  const int error = mpv_command_async(mpv_, kLoadReply + loadRequest_, cmd);
  if (error < 0) {
    std::fprintf(stderr, "Playback failed: %s\n", mpv_error_string(error));
    opening_ = Idle{};
    failOpening(Failure::Error);
  }
}

bool VideoPlayer::waiting() const {
  if (!current_ || loading() || failed() || !sleep_.awake() || playback_.endReached) return false;
  const auto longer = [now = nowSeconds()](const std::optional<double>& since, double seconds) {
    return since && now - *since > seconds;
  };
  // A partial download's or a link's seek past what has arrived, paused or
  // playing.
  if ((edge_.partial() || isHttpLink(file_.source.path)) && longer(seekingSince_, kSeekWaitShown)) return true;
  if (readerRetries() && longer(seekingSince_, kWaitShown)) return true;
  return longer(cacheWaitSince_, kWaitShown) && !seeks_.onItsWay() && !playback_.paused;
}

bool VideoPlayer::takeOpened() {
  if (loading() || !firstFrameReady() || failed() || demand_) return false;
  const bool opened = opened_;
  opened_ = false;
  return opened;
}

void VideoPlayer::stop() {
  resetTracks();
  demand_.reset();
  landing_.reset();
  if (sleep_.closeUnsent())
    closeVideoForSleep(false);
  if (export_.close_pending && !videoReleaseComplete()) {
    sleep_.deferStop();
    startOpening(Idle{});
    return;
  }
  sleep_.cancel();
  ++sizeRequest_;
  ++loadRequest_;
  const char* cmd[] = {"stop", nullptr};
  mpv_command_async(mpv_, 0, cmd);
  file_ = {};
  startOpening(Idle{});
  edge_.stop();
  if (live_.on()) mpv_unobserve_property(mpv_, kLiveObserved);
  live_.stop();
  seeks_.reset();
  releaseTarget();  // no stale frame from the closed file
}

void VideoPlayer::setPaused(bool paused) {
  const bool resumeHls = file_.refreshOnWake && playback_.paused && !paused;
  if (providerInput() && !postponed()) file_.paused = paused;
  if (leadIn_ && !failed()) {
    // A change wins, even before FILE_LOADED. A remote can also send a
    // redundant play alongside the open: keep the lead-in in that case.
    if (paused != playback_.paused) skipLeadIn();
    playback_.paused = paused;
    return;
  }
  if (renewableRefused()) {
    file_.paused = playback_.paused = paused;
    return;
  }
  if (sleep_.setPaused(paused, playback_)) return;
  if (providerInput()) {
    playback_.paused = paused;
    if (demand_ || failed() || !current_) return;
  }
  command(paused ? "set pause yes" : "set pause no");
  // A paused seek can already be at EOF. Play need not change that property.
  if (resumeHls && !loading() && !seeking()) checkEnd(true);
}

void VideoPlayer::togglePause() {
  if (providerInput() || (leadIn_ && !failed())) return setPaused(!playback_.paused);
  if (sleep_.togglePause(playback_)) return;
  if (renewableRefused()) return setPaused(!file_.paused);
  command("cycle pause");
}

void VideoPlayer::toggleMute() { command("cycle mute"); }

void VideoPlayer::setMuted(bool muted) { command(muted ? "set mute yes" : "set mute no"); }

void VideoPlayer::setVolume(int volume) { command(("set volume " + std::to_string(volume)).c_str()); }

void VideoPlayer::setLoop(bool loop) {
  repeat_ = loop;
  command(loop && !file_.part ? "set loop-file inf" : "set loop-file no");
}

void VideoPlayer::selectAudio(int64_t id) {
  if (id <= 0) return;
  if (beforeTracks_) beforeTracks_->audio = id;
  else if (!lastFileOnly()) selectTrack(tracks_.audio, id);
}

void VideoPlayer::selectSubtitle(int64_t id) {
  pickingSubtitle_.reset();
  if (beforeTracks_) beforeTracks_->subtitle = id;
  else if (!lastFileOnly()) selectTrack(tracks_.subtitle, std::max<int64_t>(0, id));
}

bool VideoPlayer::selectingTrack() const {
  return tracks_.audio.reply || tracks_.subtitle.reply || !tracks_.changes.empty() ||
         (beforeTracks_ && (beforeTracks_->audio || beforeTracks_->subtitle.index() ||
                            tracks_.audio.stage == Selection::Stage::Verify ||
                            tracks_.subtitle.stage == Selection::Stage::Verify));
}

void VideoPlayer::cancelTrack(bool audio) {
  auto& pick = audio ? tracks_.audio : tracks_.subtitle;
  if (pick.attaching()) mpv_abort_async_command(mpv_, pick.reply);
  pick = {Selection::Stage::Done};
  (audio ? tracks_.changes.audio : tracks_.changes.subtitle).reset();
  if (beforeTracks_) {
    if (audio) beforeTracks_->audio.reset();
    else beforeTracks_->subtitle = std::monostate{};
  }
}

void VideoPlayer::verifyTrack(bool audio) {
  auto& pick = audio ? tracks_.audio : tracks_.subtitle;
  if (pick.reply || !current_ || failed()) return;
  pick = {Selection::Stage::Verify};
  if (beforeTracks_) return;  // after selectInitialTracks sends the set
  pick.reply = kSelectionReply + ++trackRequest_;
  if (mpv_get_property_async(mpv_, pick.reply, "track-list", MPV_FORMAT_NODE) < 0)
    pick = {Selection::Stage::Done};
}

void VideoPlayer::selectTrack(Selection& pick, int64_t id) {
  if (!current_ || failed()) return;
  // Off needs no track ID, even if the initial inventory is unavailable.
  if (id && !file_.tracks && (loaded()->trackListPending || playback_.tracks.empty())) {
    pick = {Selection::Stage::Queued, 0, id, {}};
    return;
  }
  const bool audio = &pick == &tracks_.audio;
  const auto& list = playback_.tracks;
  if (id && !file_.tracks && std::none_of(list.begin(), list.end(), [&](const Track& t) {
        return t.type == (audio ? "audio" : "sub") && t.id == id;
      })) return;
  if (pick.attaching()) mpv_abort_async_command(mpv_, pick.reply);
  const auto value = id ? std::to_string(id) : "no";
  const char* text = value.c_str();
  const auto reply = kSelectionReply + ++trackRequest_;
  pick = {Selection::Stage::Select, reply, id, {}};
  if (mpv_set_property_async(mpv_, reply, audio ? "aid" : "sid", MPV_FORMAT_STRING, &text) < 0)
    pick = {Selection::Stage::Done};
}

bool VideoPlayer::submitSubtitle(uint64_t reply, const char** cmd, std::shared_ptr<const void> backing) {
  if (mpv_command_async(mpv_, reply, cmd) < 0) return false;
  subtitleAdds_.push_back({reply, std::move(backing)});
  return true;
}

void VideoPlayer::attachSubtitle(const std::string& path, bool restoring) {
  // Keep the browsed locator even if discovery already attached this file.
  auto& files = tracks_.files;
  if (std::find(files.begin(), files.end(), path) == files.end()) files.push_back(path);
  const std::string url = remote::mpvUrl(path, true);
  for (const auto& t : playback_.tracks) {
    if (t.type != "sub" || t.externalFile != url) continue;
    if (!restoring) selectSubtitle(t.id);
    return;  // a restore already checked for a unique match
  }
  // Opening a subtitle can finish after another pick, even after a file
  // change. Only select it on the reply, if it's still the one requested.
  auto& pick = tracks_.subtitle;
  if (pick.attaching()) mpv_abort_async_command(mpv_, pick.reply);
  const char* cmd[] = {"sub-add", url.c_str(), "auto", nullptr};
  const auto reply = kSelectionReply + ++trackRequest_;
  if (submitSubtitle(reply, cmd)) {
    pick = {restoring ? Selection::Stage::RestoreFile : Selection::Stage::AddFile, reply, 0, path};
  } else {
    pick = {Selection::Stage::Done};
  }
}

bool VideoPlayer::selectionPending(uint64_t reply) const {
  return reply != 0 && (reply == tracks_.audio.reply || reply == tracks_.subtitle.reply);
}

// A successful set alone doesn't tell us which track is now selected.
// Read the list after the reply, including for an unchanged pick
// (for which mpv needn't send an observation).
void VideoPlayer::selectionReply(const mpv_event* ev) {
  using Stage = Selection::Stage;
  const bool audio = ev->reply_userdata == tracks_.audio.reply;
  auto& pick = audio ? tracks_.audio : tracks_.subtitle;
  if (ev->error < 0 || !current_ || failed()) {
    pick = {Stage::Done};
    return;
  }
  if (ev->event_id != MPV_EVENT_GET_PROPERTY_REPLY) {
    if (mpv_get_property_async(mpv_, pick.reply, "track-list", MPV_FORMAT_NODE) < 0)
      pick = {Stage::Done};
    return;
  }
  const auto request = std::exchange(pick, Selection{Stage::Done});
  const auto* prop = static_cast<mpv_event_property*>(ev->data);
  if (prop->format != MPV_FORMAT_NODE) return;
  auto list = parseTracks(*static_cast<mpv_node*>(prop->data));
  if (list.empty()) return;
  // The full snapshot includes hidden search trials. Only the observer's
  // filtered list belongs in the provider's menu.
  if (!file_.tracks) updateTracks(std::move(list));
  const auto& inventory = file_.tracks ? list : playback_.tracks;
  if (request.attaching()) {
    const auto url = remote::mpvUrl(request.file, true);
    for (const auto& t : inventory) {
      if (t.type != "sub" || t.externalFile != url) continue;
      if (file_.tracks) {
        auto& files = file_.tracks->external;
        if (std::none_of(files.begin(), files.end(), [&](const auto& f) { return f.url == url; }))
          files.push_back({url, {}, {}, false, {}, {}, {}, request.file});
      }
      if (request.stage == Stage::AddFile) return selectSubtitle(t.id);
      if (tracks_.remembered && tracks_.remembered->subtitle) {
        if (const Track* match = tracks_.remembered->subtitle->match(playback_.tracks, "sub"))
          setProperty(mpv_, "sid", std::to_string(match->id));
      }
      return;
    }
    return;
  }
  const Track* selected = nullptr;
  for (const auto& t : inventory) {
    if (t.type != (audio ? "audio" : "sub") || !t.selected) continue;
    if (selected && file_.tracks) return;
    selected = &t;
  }
  const bool verify = request.stage == Stage::Verify;
  if (!verify && (selected ? selected->id : 0) != request.id) return;
  TrackChoice choice;
  if (selected) {
    choice = TrackChoice::describe(*selected, inventory);
    if (!audio && selected->external)
      for (const auto& file : tracks_.files)
        if (remote::mpvUrl(file, true) == selected->externalFile) choice.file = file;
  } else {
    choice.source = TrackChoice::Source::Off;
  }
  if (file_.tracks && !confirmTrack(audio, selected, verify, choice)) return;
  (audio ? tracks_.changes.audio : tracks_.changes.subtitle) = std::move(choice);
  if (!file_.tracks && tracks_.remembered) tracks_.remembered->merge(tracks_.changes);
}

// Bind a tagged reply to the exact source in that same inventory. Never
// update the retry load from an optimistic command or an observer.
bool VideoPlayer::confirmTrack(bool audio, const Track* selected, bool verify, TrackChoice& choice) {
  auto& wanted = *file_.tracks;
  auto& index = audio ? wanted.audioIndex : wanted.subtitleIndex;
  std::optional<int> original;
  std::optional<size_t> sidecar;
  if (selected) {
    for (const auto& t : trackSources_) {
      if (t.audio != audio || t.id != selected->id) continue;
      if (original || sidecar) return false;
      original = t.index;
      sidecar = t.sidecar;
    }
    if (!sidecar && (!original || file_.refreshOnWake)) return false;
    if (sidecar) {
      auto& file = wanted.external[*sidecar];
      if (!file.searchId.empty() || (verify && !file.selected)) return false;
      if (file.streamId.empty()) {
        if (!choice.file.empty()) file.locator = choice.file;
        choice.file = file.locator;
      }
    }
  } else if (audio || verify) {
    return false;
  }
  if (verify) return index == original;
  index = original;
  if (!audio)
    for (size_t i = 0; i < wanted.external.size(); ++i) wanted.external[i].selected = sidecar == i;
  return true;
}

std::optional<TrackChoices> VideoPlayer::takeTrackChanges() {
  if (tracks_.changes.empty() || failed()) return std::nullopt;
  return std::exchange(tracks_.changes, TrackChoices{});
}

void VideoPlayer::restoreTracks(TrackChoices choices) {
  tracks_.remembered = std::move(choices);
  applyTrackChoices();
}

bool VideoPlayer::waitingForTracks() const {
  using Stage = Selection::Stage;
  const auto& saved = tracks_.remembered;
  return !saved || (saved->audio && tracks_.audio.stage == Stage::Initial) ||
         (saved->subtitle && tracks_.subtitle.stage == Stage::Initial) ||
         tracks_.subtitle.stage == Stage::RestoreFile;
}

void VideoPlayer::applyTrackChoices() {
  if (providerInput() || !current_ || failed() || loaded()->trackListPending || playback_.tracks.empty()) return;
  using Stage = Selection::Stage;
  for (auto* pick : {&tracks_.audio, &tracks_.subtitle}) {
    if (pick->stage != Stage::Queued) continue;
    pick->stage = Stage::Initial;
    selectTrack(*pick, pick->id);
  }
  if (!tracks_.remembered) return;
  const auto& saved = *tracks_.remembered;
  const auto& list = playback_.tracks;
  if (saved.audio && tracks_.audio.stage == Stage::Initial) {
    tracks_.audio.stage = Stage::Done;
    if (const auto* t = saved.audio->match(list, "audio"); t && !t->selected)
      setProperty(mpv_, "aid", std::to_string(t->id));
  }
  if (!saved.subtitle || tracks_.subtitle.stage != Stage::Initial) return;
  const auto& sub = *saved.subtitle;
  const auto* match = sub.match(list, "sub");
  const bool off = sub.source == TrackChoice::Source::Off;
  if ((sub.source == TrackChoice::Source::External || (sub.fromLastVideo && !off && !match)) &&
      (sidecarSubtitles_.valid() || tracks_.sidecars))
    return;  // compare against the complete set, not whichever finished first
  tracks_.subtitle.stage = Stage::Done;
  if (off) {
    setProperty(mpv_, "sid", "no");
  } else if (match) {
    if (!match->selected) setProperty(mpv_, "sid", std::to_string(match->id));
  } else if (!sub.file.empty()) {
    attachSubtitle(sub.file, true);
  }
}

VideoPlayer::SubtitlePick VideoPlayer::pickSubtitle(const SubtitleFile& file, bool attach) {
  if (!current_ || beforeTracks_ || !sleep_.awake()) return SubtitlePick::Waiting;
  if (!file_.tracks || failed() || file.searchId.empty()) return SubtitlePick::Failed;
  auto& tracks = *file_.tracks;
  const auto matches = [&](const SubtitleFile& sub) {
    return sub.searchId == file.searchId && sub.url == file.url;
  };
  if (pickingSubtitle_) {
    const auto& pick = *pickingSubtitle_;
    if (!matches(tracks.external[pick.sidecar]) || pick.state == SubtitlePick::Failed ||
        (pick.state == SubtitlePick::Waiting && nowSeconds() >= pick.until)) {
      cancelSubtitlePick();
      return SubtitlePick::Failed;
    }
    if (pick.state == SubtitlePick::Waiting) return pick.state;
    tracks.subtitleIndex.reset();
    for (auto& sub : tracks.external) sub.selected = matches(sub);
    pickingSubtitle_.reset();
    return SubtitlePick::Selected;
  }
  int64_t wanted = 0, previous = 0;
  size_t sidecar = 0;
  for (const auto& source : trackSources_) {
    if (source.audio) continue;
    if (source.sidecar) {
      const auto& sub = tracks.external[*source.sidecar];
      if (sub.selected) previous = source.id;
      if (!matches(sub)) continue;
      if (wanted) return SubtitlePick::Failed;
      wanted = source.id;
      sidecar = *source.sidecar;
    } else if (tracks.subtitleIndex && tracks.subtitleIndex == source.index) {
      previous = source.id;
    }
  }
  const auto reply = kSubtitleReply + ++nextToken_;
  if (!wanted) {
    if (std::any_of(tracks.external.begin(), tracks.external.end(), matches))
      return SubtitlePick::Failed;  // supplied but not decoded
    // A new load compacts the inventory down to the retained file and
    // its trial. Bound the number of open results between those loads.
    if (!attach || !file.backing || std::count_if(tracks.external.begin(), tracks.external.end(),
        [](const SubtitleFile& sub) { return !sub.searchId.empty(); }) >= 8) return SubtitlePick::Missing;
    const char* cmd[] = {"sub-add", file.url.c_str(), "auto", nullptr};
    if (!submitSubtitle(reply, cmd, file.backing)) return SubtitlePick::Failed;
    pickingSubtitle_ = PickingSubtitle{reply, {}, previous, tracks.external.size(), nowSeconds() + 4};
    tracks.external.push_back(file);
    return SubtitlePick::Waiting;
  }
  // On a replay selectInitialTracks already submitted the choice.
  const int status = previous == wanted ? mpv_get_property_async(mpv_, reply, "track-list", MPV_FORMAT_NODE)
                                        : setProperty(mpv_, "sid", std::to_string(wanted), reply);
  if (status < 0) return SubtitlePick::Failed;
  pickingSubtitle_ = PickingSubtitle{reply, wanted, previous, sidecar, nowSeconds() + 4};
  return SubtitlePick::Waiting;
}

void VideoPlayer::cancelSubtitlePick() {
  if (!pickingSubtitle_) return;
  const auto id = pickingSubtitle_->previous;
  pickingSubtitle_.reset();
  if (current_ && !failed()) setProperty(mpv_, "sid", id ? std::to_string(id) : "no");
}

void VideoPlayer::clearSubtitle() {
  if (!file_.tracks || !current_ || failed()) return;
  file_.tracks->subtitleIndex.reset();
  for (auto& sub : file_.tracks->external) sub.selected = false;
  setProperty(mpv_, "sid", "no");
}

// Neither a property observer nor a successful set identifies the file
// that actually won. Rebuild the external-filename mapping from this read.
void VideoPlayer::subtitlePickReply(const mpv_event* ev) {
  auto& pick = *pickingSubtitle_;
  pick.state = SubtitlePick::Failed;
  if (ev->error < 0 || !current_ || !file_.tracks || failed()) return;
  if (ev->event_id == MPV_EVENT_SET_PROPERTY_REPLY || ev->event_id == MPV_EVENT_COMMAND_REPLY) {
    if (mpv_get_property_async(mpv_, pick.reply, "track-list", MPV_FORMAT_NODE) >= 0)
      pick.state = SubtitlePick::Waiting;
    return;
  }
  const auto* prop = static_cast<const mpv_event_property*>(ev->data);
  if (prop->format != MPV_FORMAT_NODE) return;
  const auto list = parseTracks(*static_cast<mpv_node*>(prop->data));
  std::optional<int64_t> found;
  for (const auto& source : trackSources_) {
    if (source.sidecar != pick.sidecar) continue;
    if (found) return;
    found = source.id;
  }
  if (!found) return;
  if (!pick.id) {
    pick.id = found;
    if (setProperty(mpv_, "sid", std::to_string(*found), pick.reply) >= 0)
      pick.state = SubtitlePick::Waiting;
    return;
  }
  if (found != pick.id) return;
  int selected = 0;
  for (const auto& track : list) {
    if (track.type != "sub" || !track.selected) continue;
    if (track.id != pick.id) return;
    ++selected;
  }
  if (selected == 1) pick.state = SubtitlePick::Selected;
}

void VideoPlayer::command(const char* cmd) {
  // Words separated by spaces, as all callers write them: mpv_command_string()
  // has no asynchronous form.
  std::vector<std::string> words;
  std::istringstream in(cmd);
  for (std::string word; in >> word;) words.push_back(word);
  std::vector<const char*> args;
  for (const std::string& word : words) args.push_back(word.c_str());
  args.push_back(nullptr);
  const int err = mpv_command_async(mpv_, kCommandReply, args.data());
  if (err < 0) std::fprintf(stderr, "mpv command '%s' failed: %s\n", cmd, mpv_error_string(err));
}

bool VideoPlayer::videoReleaseComplete() {
  if (sleep_.released()) return true;
  if (!sleep_.closeReplied()) return false;
  returnFrames();
  if (direct_) direct_->dropUnused();
  const uint32_t session = __atomic_load_n(&export_.session, __ATOMIC_ACQUIRE);
  const bool released = !direct_ || direct_->sessionReleased(session);
  if (released) __atomic_store_n(&export_.session_done, session, __ATOMIC_RELEASE);
  return sleep_.setReleased(export_.buffers_released && released);
}

void VideoPlayer::failVideoResume(const char* reason) {
  // A saved position can fall out of the stream's window while asleep.
  // A fresh load keeps the pause and ends the wake, so it can't retry itself.
  if (live_.on() && sleep_.released() && !failed()) {
    std::printf("Live stream: reopening after resume failed: %s\n", reason);
    reopenLive();
    return;
  }
  std::fprintf(stderr, "Video decoder transition failed: %s\n", reason);
  dropDirect();
  if (direct_) direct_->cancelPendingStill();
  sleep_.fail(loadRequest_);
  seeks_.reset();
  failOpening(Failure::Error);
}

void VideoPlayer::updatePresentation(bool running, bool visible) {
  if (!mpv_) return;
  // What replaces a failed video starts only while visible.
  if (failed()) return sleep_.setActive(visible);
  const bool ready = current_ && !loading() && !playback_.endReached;
  sleep_.updateVisibility(running, visible, ready, playback_);
  setPresentationActive(visible);
}

void VideoPlayer::setPresentationActive(bool active) {
  if (!mpv_ || failed()) return;
  sleep_.setActive(active);
  if (sleep_.deferred()) return;  // runDeferred() waits for the release, and gives up
  if (sleep_.stopped() && sleep_.waking()) {
    closeVideoForSleep(false);
    return;
  }
  if (sleep_.resumeShown() && videoSized() &&
      (counts_.decoder == "v4l2m2m" || counts_.decoder == "v4l2m2m-copy"))
    finishVideoResume();
  if (active && sleep_.timedOut()) {
    failVideoResume("decoder transition timed out");
    return;
  }
  if (active) {
    if (!sleep_.shown()) return;
    if (sleep_.deferred() || !videoReleaseComplete()) return;
    if (demand_) return;  // keep the retry token while its destination changes
    if (file_.refreshOnWake || needsPart(sleep_.position())) {
      requestStream(file_.refreshOnWake ? Refresh::Reason::Wake : Refresh::Reason::Part, sleep_.position());
      return;
    }
    if (sleep_.resumeAt() == PlayerSleep::ResumeAt::Live) {
      reopenLive();
      return;
    }
    const int ret = sleep_.open(loadRequest_);
    if (ret < 0) {
      failVideoResume(mpv_error_string(ret));
      return;
    }
    reopened();
    ++sizeRequest_;
    return;
  }
  if (!sleep_.hidden() || !current_ ||
      path().empty() || !positionKnown() || failed() || loading())
    return;
  closeVideoForSleep(true);
}

void VideoPlayer::closeVideoForSleep(bool snapshot) {
  if (snapshot) {
    // vid=no discards the cached video packets. The remaining seek range
    // can be audio alone. Only the source can restore a paused or rewound
    // picture, and a stream playing at live should rejoin at live anyway.
    using ResumeAt = PlayerSleep::ResumeAt;
    const bool playingLive = !playback_.paused && live_.atLive() && !seeking();
    const bool canRestore = loaded() && loaded()->seekable && !loaded()->partiallySeekable;
    const auto resume = live_.on() && (playingLive || !canRestore) ? ResumeAt::Live : ResumeAt::Position;
    const double target = providerInput() ? restartPosition() : seeks_.destination(playback_.position);
    if (!sleep_.save(playback_, target, resume)) return;
    landing_.reset();
    demand_.reset();  // the edited sleep target now owns any crossing
  }
  seeks_.reset();
  ++sizeRequest_;
  dropDirect();
  if (direct_) direct_->cancelPendingStill();
  const int ret = sleep_.close(loadRequest_);
  if (ret < 0) failVideoResume(mpv_error_string(ret));
}

void VideoPlayer::seekAfterSleep() {
  // A seek while vid was opening crossed into another part. Close the
  // track again before requesting that part, just like a sleeping seek.
  if (needsPart(sleep_.position())) return closeVideoForSleep(false);
  seeks_.reset();
  // This is a decoder restart, not a new file waiting for its first picture.
  // The resume seek must be sent before that picture can become available.
  firstFrame_ = FirstFrame::Shown;
  // Send the saved seek directly, keeping the sleep's pause even if the
  // seek can't be sent.
  seeks_.add({true, sleep_.position(), sleep_.paused() || file_.part.has_value()});
  sendSeek();
  if (!seeks_.onItsWay()) {
    failVideoResume("resume seek could not be submitted");
    return;
  }
  sleep_.resumeSeekSent(seeks_.count());
}

void VideoPlayer::finishVideoResume() {
  if (sleep_.seekChanged()) {
    seekAfterSleep();
  } else if (sleep_.stopped()) {
    closeVideoForSleep(false);
  } else {
    if (providerInput()) lastPosition_ = sleep_.position();
    sleep_.resumed();
  }
}

// A disc's transport streams carry no languages; its playlist names them by
// PID, which mpv gives as each track's src-id.
void VideoPlayer::labelDiscTracks() {
  if (!bdmv::isDiscImage(path())) return;
  const auto disc = bdmv::known(path());
  if (!disc) return;
  for (Track& track : playback_.tracks) {
    if (!track.lang.empty()) continue;
    for (const bdmv::Track& t : disc->title.tracks)
      if (t.pid == track.sourceId) track.lang = t.lang;
  }
}

// How mpv decodes this file's two views (video-mvc; null: not MVC).
void VideoPlayer::setViews(const char* mode) {
  const TwoViews views = !mode                             ? TwoViews::No
                         : std::strcmp(mode, "stereo") == 0 ? TwoViews::Both
                                                            : TwoViews::BaseOnly;
  const TwoViews was = playback_.views;
  playback_.views = views;
  // The disc was read after the file was asked for: its base view is the
  // right eye's. mpv restarts the decoder where it is.
  if (views == TwoViews::Both && !baseViewRight_ && !bdmv::mpvOptions(path()).empty()) {
    baseViewRight_ = true;
    const char* right = "right";
    mpv_set_property_async(mpv_, 0, "file-local-options/vd-lavc-mvc-base-view", MPV_FORMAT_STRING,
                           &right);
  }
  // 3D gave up during playback (mpv says why): its decoder carries on in 2D
  // from the next keyframe. Decoding again from the last one, out of the
  // cache, keeps the picture going.
  if (was == TwoViews::Both && views == TwoViews::BaseOnly && current_ && !loading() &&
      sleep_.awake() && !seeking())
    seekTo(playback_.position, true);
}

// Keep the last observed mpv list until it changes: consecutive inputs
// with identical chapters need not produce another observer event. Only
// publish it once the file has loaded, and only without title chapters.
void VideoPlayer::updateChapters() {
  const std::vector<Chapter> was = std::move(playback_.chapters);
  playback_.chapters.clear();
  timedChapters_ = false;
  if (loaded()) {
    if (file_.timeline && !file_.timeline->chapters.empty()) {
      playback_.chapters = file_.timeline->chapters;
      timedChapters_ = true;
    } else if (!mpvChapters_.empty()) {
      playback_.chapters = mpvChapters_;
      for (auto& chapter : playback_.chapters) chapter.time = titleTime(chapter.time);
    } else if (bdmv::isDiscImage(path())) {
      if (const auto disc = bdmv::known(path())) {
        for (const double time : disc->title.chapters) playback_.chapters.push_back({time, {}});
        timedChapters_ = !playback_.chapters.empty();
      }
    }
  }
  if (!std::equal(was.begin(), was.end(), playback_.chapters.begin(), playback_.chapters.end(),
                  [](const Chapter& a, const Chapter& b) { return a.time == b.time && a.title == b.title; }))
    ++playback_.chaptersRevision;
  if (timedChapters_)
    updateTimedChapter();
  else
    playback_.chapter = loaded() ? mpvChapter_ : -1;
}

void VideoPlayer::updateTimedChapter() {
  if (!timedChapters_) return;
  int chapter = -1;
  for (size_t i = 0; i < playback_.chapters.size(); ++i)
    if (playback_.chapters[i].time <= playback_.position + 0.01) chapter = static_cast<int>(i);
  playback_.chapter = chapter;
}

void VideoPlayer::seekBy(double seconds) {
  SeekQueue::SeekRequest r;
  r.amount = seconds;
  requestSeek(r);
}

void VideoPlayer::seekTo(double seconds, bool exact) {
  SeekQueue::SeekRequest r;
  r.absolute = true;
  r.amount = seconds;
  r.exact = exact;
  requestSeek(r);
}

bool VideoPlayer::frameStep(bool back) {
  // A seek starting meanwhile would cancel the step's pause (mpv).
  if (!sleep_.awake() || path().empty() || loading() || !loaded() || seeking())
    return false;
  if (!back) {
    const char* cmd[] = {"frame-step", nullptr};
    if (mpv_command_async(mpv_, 0, cmd) < 0) return false;
    if (providerInput()) file_.paused = playback_.paused = true;
    return true;
  }
  if (!seeks_.stepBack(playback_.position)) return false;
  if (file_.refreshOnWake) checkEnd(false);
  if (providerInput()) file_.paused = playback_.paused = true;
  ++counts_.restarts;
  counts_.seek = true;
  return true;
}

bool VideoPlayer::cycleLoop() {
  if (path().empty() || loading() || !loaded()) return false;
  command("ab-loop");
  return true;
}

bool VideoPlayer::canGoToLive() const {
  // A load on its way goes to the newest part by itself: another would
  // only start it over (and a postponed one may be another stream's).
  return live_.on() && !path().empty() && !lastFileOnly() &&
         (!live_.joining() || playback_.endReached || failed());
}

bool VideoPlayer::goToLive() {
  if (!canGoToLive()) return false;
  const bool over = playback_.endReached || failed();
  // Already there: nothing to seek.
  if (const std::optional<double> point = live_.livePoint(); point && sleep_.awake() && !over) {
    if (*point > playback_.position) seekTo(*point, false);
    return true;
  }
  reopenLive();
  return true;
}

VideoPlayer::Replay VideoPlayer::replay() const {
  if (!playback_.endReached && !failed()) return Replay::None;
  if (live_.on()) return canGoToLive() ? Replay::Live : Replay::None;
  if (seeking()) return Replay::None;
  // Trying while the server is still away fails with an ordinary error.
  if (failure_ == Failure::Unreachable || failure_ == Failure::Error || endedEarly()) return Replay::Resume;
  return playback_.endReached ? Replay::Start : Replay::None;
}

bool VideoPlayer::playAgain() {
  switch (replay()) {
    case Replay::None: return false;
    case Replay::Live: reopenLive(); break;
    case Replay::Start: seekTo(0, true); break;
    case Replay::Resume:
      if (edge_.partial()) {
        seekTo(playback_.position, true);
      } else {
        // A reader that gave up may never ask its server again.
        file_.paused = playback_.paused = false;
        reopen(restartPosition());
      }
      break;
  }
  return true;
}

void VideoPlayer::reopenLive() {
  PlayerLoad again = file_;
  again.retryToken = 0;
  again.paused = false;  // Go to live plays; a sleep keeps its own pause
  reload(again);
}

void VideoPlayer::requestSeek(const SeekQueue::SeekRequest& request) {
  if (lastFileOnly()) return;
  if (sleep_.seek(request, playback_)) {
    if (demand_ && demand_->refresh.reason == Refresh::Reason::Part && !needsPart(sleep_.position()))
      demand_.reset();
    return;
  }
  if (path().empty()) return;
  auto seek = request;
  bool resume = false;
  if (providerInput()) {
    // Play at the end can't stick: mpv pauses again until a seek leaves it.
    resume = playback_.endReached && !playback_.paused && !file_.refreshOnWake;
    if (!seek.absolute) seek.amount += restartPosition();
    seek.absolute = true;
    seek.amount = std::max(0.0, seek.amount);
    if (playback_.duration > 0) seek.amount = std::min(seek.amount, playback_.duration);
    if (loaded()) {
      loaded()->atEnd = false;
      loaded()->endReply.reset();
    }
    playback_.endReached = false;
    if (demand_ && demand_->refresh.reason != Refresh::Reason::Part) {
      demand_->position = seek.amount;
      return;
    }
    if (failed()) {
      seeks_.add(seek);  // the next retry can still honour it
      return;
    }
    if (needsPart(seek.amount)) return requestStream(Refresh::Reason::Part, seek.amount);
    if (demand_) {
      demand_.reset();
      framePending_ = true;
      resume = !file_.paused;
    }
  }
  seeks_.add(seek);
  sendSeek();
  if (resume) setPaused(false);
}

bool VideoPlayer::endedEarly() const {
  return playback_.endReached && (edge_.partial() || isHttpLink(file_.source.path)) &&
         playback_.position + 30 < playback_.duration;
}

void VideoPlayer::sendSeek() {
  // A lead-in can hide the first decoded frame while a seek lands. Bound
  // live seeks to the cache except when restoring from a seekable source
  // after sleep, when the video cache is empty.
  const auto within = [this](double to) { return live_.clamp(to, playback_.position); };
  if (demand_ || failed()) return;
  if (!seeks_.send(firstFrame_ == FirstFrame::Shown && loaded(), playback_.position, playback_.duration,
                   edge_.dropBeforeSeek(playback_.endReached) || endedEarly(),
                   live_.on() && !sleep_.waking() ? SeekQueue::Bounds(within) : SeekQueue::Bounds(),
                   inputBegin(), readerRetries())) {
    if (landing_ && landing_->stage == Landing::Stage::Seeking && !seeks_.busy()) missedLanding();
    return;
  }
  if (file_.refreshOnWake) {
    landing_.reset();
    if (seeks_.exact()) landing_ = Landing{Landing::Stage::Seeking, seeks_.destination(lastPosition_), false};
  }
  ++counts_.restarts;
  counts_.seek = true;
}

void VideoPlayer::addSubtitle(const std::string& path) {
  if (path.empty() || (!beforeTracks_ && (!current_ || lastFileOnly() || failed()))) return;
  pickingSubtitle_.reset();
  // mpv reports an absolute external-filename. Use it from the first request.
  auto file = path.find("://") == std::string::npos ? normalLocalPath(path) : path;
  if (file_.tracks) {
    // Only a browser locator can follow a managed input into another load.
    if (file.empty() || !validUtf8(file) || !isSubtitleFile(file)) return;
    if (file.front() != '/') {
      if (!remote::isRemote(file)) return;
      const auto host = file.find("://") + 3;
      const auto slash = file.find('/', host);
      if (slash == file.npos || slash == host || file.find('@', host) < slash) return;
    }
  }
  if (beforeTracks_) beforeTracks_->subtitle = std::move(file);
  else attachSubtitle(file, false);
}

void VideoPlayer::setSubtitlesInFrame(bool visible) {
  subtitlesInFrame_ = visible;
  updateSubtitleVisibility();
}

bool VideoPlayer::exportSubtitles() const {
  if (pictureSubtitle_) return true;
  if (!subtitlesInFrame_ || !directMipmaps() || exportRefused_) return false;
  return subtitleSelected_;
}

// mpv hands out only the subtitles it considers visible.
void VideoPlayer::updateSubtitleVisibility() {
  const bool take = takesSubtitles();
  if (take != subtitlesTaken_) {
    subtitlesTaken_ = take;
    if (subtitlesTaken_)
      std::printf("Subtitles: %s, drawn by the app\n", pictureSubtitle_ ? "picture subtitles" : "rendered text");
    updateSubtitlePos();
  }
  const bool visible = subtitlesInFrame_ || take;
  if (visible == subtitlesVisible_) return;
  subtitlesVisible_ = visible;
  setProperty(mpv_, "sub-visibility", visible ? "yes" : "no");
}

void VideoPlayer::setSubtitleCanvas(float eyeAspect) {
  subtitleCanvas_ = eyeAspect;
  redrawForSubtitles();
}

void VideoPlayer::redrawForSubtitles() {
  if (video_.valid() && !loading() &&
      subtitles_.changes(exportSubtitles(), subtitleCanvas_, pictureSubtitle_ ? 0 : height_))
    framePending_ = true;
}

void VideoPlayer::subtitlesTaken() {
  subtitles_.taken();
  if (!subtitles_.handled() && !subtitlesUnhandledLogged_) {
    subtitlesUnhandledLogged_ = true;
    std::printf("Subtitles: this libmpv draws picture subtitles into the video itself (not on 3D "
                "or surround video)\n");
  }
  updateSubtitleVisibility();
}

void VideoPlayer::setSubtitleStyle(double scale, int raise) {
  setProperty(mpv_, "sub-scale", std::to_string(scale));
  subtitleRaise_ = raise;
  updateSubtitlePos();
}

void VideoPlayer::setSubtitleFloor(float hidden) {
  subtitleFloor_ = hidden;
  updateSubtitlePos();
}

void VideoPlayer::updateSubtitlePos() {
  // sub-pos: 100 = the bottom edge, smaller = higher up (percent of the frame's height).
  // mpv moves picture subtitles by it too before it hands them out; those
  // the app draws stay where the disc puts them, also in a hidden bar.
  const float hidden = pictureSubtitle_ && takesSubtitles() ? 0.0f : subtitleFloor_;
  // Text lower than the usual place would be cut off by the frame.
  const int raise = pictureSubtitle_ ? subtitleRaise_ : std::max(subtitleRaise_, 0);
  const double pos = std::clamp(100.0 - raise - 100.0 * hidden, 0.0, 150.0);
  if (pos == subtitlePos_) return;
  subtitlePos_ = pos;
  setProperty(mpv_, "sub-pos", std::to_string(pos));
}

void VideoPlayer::setPicture(int brightness, int contrast, int saturation) {
  // Frames handed out take them at once, as they are (DirectVideo).
  if (brightness != picture_[0] || contrast != picture_[1] || saturation != picture_[2]) ++pictureVersion_;
  picture_[0] = brightness;
  picture_[1] = contrast;
  picture_[2] = saturation;
  if (!plainPicture_) sendPicture();
  if (direct_) direct_->setPicture(brightness, contrast, saturation);
}

void VideoPlayer::setPlainPicture(bool plain) {
  if (plain == plainPicture_) return;
  plainPicture_ = plain;
  sendPicture();
}

void VideoPlayer::sendPicture() {
  const char* names[3] = {"brightness", "contrast", "saturation"};
  for (int i = 0; i < 3; ++i) setProperty(mpv_, names[i], std::to_string(plainPicture_ ? 0 : picture_[i]));
}

void VideoPlayer::setTvGamma(bool tvGamma) {
  tvGamma_ = tvGamma;
  applyTargetTrc();
}

void VideoPlayer::setDeinterlace(bool on) {
  setProperty(mpv_, "deinterlace", on ? "auto" : "no");
  // A paused picture is only made again by a seek, which one on its way does too.
  if (playback_.paused && !playback_.endReached && !seeking()) seekTo(playback_.position, true);
}

// mpv converts the video's transfer to target-trc. VR players show SDR video
// with its own values, so the target is the source's transfer (no change);
// HDR (and linear) video goes to sRGB: through mpv's tone mapping where mpv
// draws it, the eye shaders' for PQ and HLG frames handed out.
bool VideoPlayer::tvGammaImage() const { return tvGamma_ && sourceTrc_ == kBt1886; }

VideoPlayer::DrawnAdjust VideoPlayer::drawnAdjust() const {
  DrawnAdjust a;
  a.brightness = plainPicture_ ? 0 : picture_[0];
  a.contrast = plainPicture_ ? 0 : picture_[1];
  a.transfer = !sourceTrc_.empty() && targetTrc_ == sourceTrc_ ? DrawnAdjust::Transfer::Same
               : tvGammaImage() && targetTrc_ == "srgb"        ? DrawnAdjust::Transfer::TvGamma
                                                               : DrawnAdjust::Transfer::Other;
  return a;
}

VideoTransfer VideoPlayer::directTransfer() const {
  if (sourcePrimaries_ == "bt.2020" && sourceTrc_ == "pq") return VideoTransfer::Pq;
  if (sourcePrimaries_ == "bt.2020" && sourceTrc_ == "hlg") return VideoTransfer::Hlg;
  return tvGammaImage() ? VideoTransfer::TvGamma : VideoTransfer::Sdr;
}

void VideoPlayer::applyTargetTrc() {
  static const char* const kToSrgb[] = {"pq", "hlg", "v-log", "s-log1", "s-log2", "st428",
                                        "linear"};
  bool toSrgb = tvGamma_ || sourceTrc_.empty() || sourceTrc_ == "auto";
  for (const char* t : kToSrgb) toSrgb = toSrgb || sourceTrc_ == t;
  const std::string target = toSrgb ? "srgb" : sourceTrc_;
  // Frames handed out decode BT.1886 with TV gamma, and tone-map PQ and HLG
  // BT.2020, themselves (DirectVideo::setTransfer).
  if (direct_) direct_->setTransfer(directTransfer());
  updateKeyedHdr();
  if (target == targetTrc_) return;
  targetTrc_ = target;
  setProperty(mpv_, "target-trc", target);
  // Not while a new file's is still unknown: it follows once known.
  if (!sourceTrc_.empty())
    std::printf("Video transfer %s, shown as %s\n", sourceTrc_.c_str(),
                target == sourceTrc_ ? "is (no conversion)" : "sRGB");
}

void VideoPlayer::pollEvents() {
  // A decoder closed while mpv's decoder thread waits (video_export.h). Each
  // frame it decoded keeps its whole session alive, so the frames not shown
  // go back first: the next file's 8K session does not fit beside the old.
  const uint32_t session = __atomic_load_n(&export_.session, __ATOMIC_ACQUIRE);
  if (direct_ && session != export_.session_done) {
    // A seek's: the frame shown until the new session's first goes back too,
    // a copy of it shown meanwhile (DirectVideo::still), and the next one
    // queued from before the seek is not shown.
    if (export_.close_pending) {
      dropDirect();
      direct_->cancelPendingStill();
    } else if (directCurrent_ && direct_->closedSession(*directCurrent_, session)) {
      if (DirectFrame* still = direct_->still(*directCurrent_)) {
        direct_->hold(directCurrent_, false);
        directCurrent_ = still;
        ++pictureVersion_;
      }
    }
    if (directPending_ && direct_->closedSession(*directPending_, session)) {
      direct_->hold(directPending_, false);
      directPending_ = nullptr;
    }
    returnFrames();
    direct_->dropUnused();
    if (direct_->sessionReleased(session))
      __atomic_store_n(&export_.session_done, session, __ATOMIC_RELEASE);
  } else if (export_.close_pending) {
    returnFrames();
    if (direct_) direct_->dropUnused();
  }
  timeOutLoad();
  // Logs have no entry id. After a poll with START_FILE we have drained
  // the previous input's messages, even if FILE_LOADED hasn't arrived.
  const bool readingStream = current_ || std::holds_alternative<Started>(opening_);
  while (true) {
    mpv_event* ev = mpv_wait_event(mpv_, 0);
    if (ev->event_id == MPV_EVENT_NONE) break;
    switch (ev->event_id) {
      case MPV_EVENT_LOG_MESSAGE: onLogMessage(ev, readingStream); break;
      case MPV_EVENT_START_FILE: onStartFile(ev); break;
      case MPV_EVENT_FILE_LOADED: onFileLoaded(); break;
      case MPV_EVENT_VIDEO_RECONFIG: onVideoReconfig(); break;
      case MPV_EVENT_GET_PROPERTY_REPLY: onGetPropertyReply(ev); break;
      case MPV_EVENT_PROPERTY_CHANGE: onPropertyChange(ev); break;
      case MPV_EVENT_END_FILE: onEndFile(ev); break;
      case MPV_EVENT_SET_PROPERTY_REPLY: onSetPropertyReply(ev); break;
      case MPV_EVENT_COMMAND_REPLY: onCommandReply(ev); break;
      case MPV_EVENT_SEEK:
        seeks_.seekEvent();
        // Only now has mpv discarded the pictures queued before the seek.
        if (direct_) direct_->resetTone(false);
        break;
      case MPV_EVENT_PLAYBACK_RESTART: onPlaybackRestart(); break;
      case MPV_EVENT_SHUTDOWN:
        shutdown_ = true;
        break;
      default:
        break;
    }
  }
  // While the address is renewed, show what the retry will do. Closing
  // the refused file can report mpv's global pause in the meantime.
  if (renewableRefused()) playback_.paused = file_.paused;
  live_.tick(nowSeconds(), current_ && !loading(), playback_.paused);
  runDeferred();
  retryVideoTarget();
  stopFailedPlayback();
  finishPart();
  // Once the first picture is ready, a missing room or stalled library
  // lookup must not leave it paused. A slow decoder still gets the cue.
  if (leadIn_ && leadIn_->phase == LeadIn::Phase::WaitingForRoom && loaded() &&
      firstFrame_ == FirstFrame::Shown && nowSeconds() - loaded()->at > kWaitShown)
    skipLeadIn();
  if (leadIn_ && loaded() && !failed() && leadInRemaining() == 0 &&
      (file_.source.sound.empty() || !loaded()->trackListPending) &&
      (!waitingForTracks() || nowSeconds() - loaded()->at >= kWaitShown)) {
    leadIn_.reset();
    if (!playback_.paused) setPaused(false);
  }
  addSidecarSubtitles();
  sendSeek();
}

void VideoPlayer::timeOutLoad() {
  // Files without video never deliver a first frame; stop waiting for one.
  if (const Loaded* file = loaded(); file && loading() && nowSeconds() - file->at > 10.0) {
    if (!file_.source.sound.empty() && file->trackListPending) return refuseStream();
    if (landing_ && !demand_) {
      landing_.reset();
      failOpening(Failure::Error);
      command("stop");
    } else {
      firstFrame_ = FirstFrame::Shown;
    }
  }
  // Closing the last file can wait for its decoder, which on the Frame may
  // need the frames this app was showing back first: they go back as soon as
  // the GPU is done with them, not only with the next file's first frame.
  const std::optional<double> closing = unstartedSince();
  if (loading() && closing) returnFrames();
  // The new file starts once the last one has closed: not at all if closing
  // it got stuck, which would otherwise load forever.
  if (loading() && closing && nowSeconds() - *closing > kCloseTimeout) {
    std::fprintf(stderr, "Playback failed: the last video did not close\n");
    failOpening(Failure::CloseTimedOut);
  }
}

void VideoPlayer::onLogMessage(const mpv_event* ev, bool readingStream) {
  auto* msg = static_cast<mpv_event_log_message*>(ev->data);
  // Segment errors can arrive after a switch or stop, as relative names
  // without a scheme or leading slash. They have no load id. Keep parsing
  // failures below, but never echo those unscoped transport messages.
  const bool decoder = std::strcmp(msg->prefix, "vd") == 0 || std::strcmp(msg->prefix, "ffmpeg/video") == 0;
  if (!sessionInputSeen_ || (decoder && !std::strpbrk(msg->text, "/?%"))) {
    std::string text = msg->text;
    for (const auto& file : tracks_.files) replaceAll(text, remote::mpvUrl(file, true), "<subtitle>");
    std::fprintf(stderr, "[mpv/%s] %s", msg->prefix, redactPaths(std::move(text), file_).c_str());
  }
  // The Frame's mpv refuses to decode a large video in software after
  // its hardware decoder failed: only the sound would play. Log lines
  // can come after the next file's events, but in order: a refusal
  // counts once the log lists the loaded file's video track.
  if (std::strcmp(msg->prefix, "cplayer") == 0 && std::strstr(msg->text, "--vid="))
    logReachedLoad_ = true;
  if (logReachedLoad_ && (loading() || current_) && std::strcmp(msg->prefix, "vd") == 0 &&
      std::strncmp(msg->text, "Software decoding fallback is disabled", 38) == 0)
    logFailure_ = Failure::DecoderRefused;
  // A range can fail in the same batch as the track listing. Don't wait
  // for another error: one half may keep playing while the other stalls.
  // A playlist's signed segment URLs can also expire during playback.
  const bool playlist = renewable() && file_.source.sound.empty();
  if ((!file_.source.sound.empty() || playlist) && (readingStream || logReachedLoad_) &&
      (current_ || std::holds_alternative<Started>(opening_)) &&
      networkFailure(msg->prefix, msg->text, playlist) == Failure::Refused)
    return refuseStream();
  // mpv hands out log lines after the events read with them: a line can
  // tell why the opening that has just failed did.
  if (std::holds_alternative<Started>(opening_))
    if (const std::optional<Failure> told = networkFailure(msg->prefix, msg->text, playlist)) {
      openingTold_ = std::max(openingTold_, *told);
      if (failed()) fail(*told);
    }
}

void VideoPlayer::rememberStreamPosition() {
  // Save the pending seek and pause before mpv restores its global pause.
  if (leadIn_ || !loading()) file_.paused = playback_.paused;
  const double position = videoRestarted() ? lastPosition_ : file_.start.value_or(lastPosition_);
  lastPosition_ = sleep_.awake() ? std::max(0.0, seeks_.destination(position)) : sleep_.position();
  seeks_.reset();
}

void VideoPlayer::refuseStream() {
  std::fprintf(stderr, "Playback failed: video or audio stream unavailable\n");
  if (!failed()) rememberStreamPosition();
  startOpening(Idle{});
  failOpening(Failure::Refused);
  command("stop");
}

void VideoPlayer::onStartFile(const mpv_event* ev) {
  startedEntry_ = static_cast<mpv_event_start_file*>(ev->data)->playlist_entry_id;
  if (countedEntry_ && startedEntry_ == countedEntry_) fileStarted();
  ++counts_.restarts;
  counts_.seek = false;
  if (timing_) {
    ++timingState_.file;
    timingState_.since = 0;
    timingState_.lastVoDrops = timingState_.lastDecoderDrops = -1;
    std::printf("[video-timing] file=%llu start\n",
                static_cast<unsigned long long>(timingState_.file));
  }
}

void VideoPlayer::onFileLoaded() {
  // Not before mpv answered the loadfile (an event before is the last
  // file's), nor while nothing is asked or the load waits.
  const bool answered = std::holds_alternative<Answered>(opening_) ||
                        std::holds_alternative<Started>(opening_) || loaded();
  if (!answered || (countedEntry_ && countedEntry_ != startedEntry_)) return;
  // Loaded again: what came since it first loaded stays.
  if (Loaded* file = loaded())
    file->at = nowSeconds();
  else
    opening_ = Loaded{nowSeconds()};
  updateChapters();
  if (countedEntry_) {
    countedEntry_.reset();
    opened_ = current_ = true;
    if (providerInput() && !leadIn_) setProperty(mpv_, "pause", file_.paused || demand_ ? "yes" : "no");
    loaded()->trackListPending =
        mpv_get_property_async(mpv_, kTracksReply + loadRequest_, "track-list", MPV_FORMAT_NODE) >= 0;
    if (!loaded()->trackListPending && !file_.source.sound.empty()) return refuseStream();
    if (!loaded()->trackListPending && beforeTracks_) selectInitialTracks();
    // mpv tells of a title only when it changes: one equal to the last
    // file's (the same file again) would leave it at "Loading ...".
    if (!providerInput())
      mpv_get_property_async(mpv_, kTitleReply + loadRequest_, "media-title", MPV_FORMAT_STRING);
    if (live_.on()) {
      mpv_get_property_async(mpv_, kSeekableReply + loadRequest_, "seekable", MPV_FORMAT_FLAG);
      mpv_get_property_async(mpv_, kPartialSeekReply + loadRequest_, "partially-seekable", MPV_FORMAT_FLAG);
    }
    // Nor of a duration: a partial download's own may have come before this.
    if (edge_.partial())
      mpv_get_property_async(mpv_, kDurationReply + loadRequest_, "duration", MPV_FORMAT_DOUBLE);
  }
}

void VideoPlayer::onVideoReconfig() {
  // After stop() mpv still reports the closed file's size while it
  // shuts its video down: no target for a file that is gone.
  if (path().empty()) {
    releaseTarget();
    // On a PC mpv holds on to its last picture, and the decoder with it,
    // until a render call after its video output has closed.
    if (!kStandaloneHeadset) returnFrames();
    return;
  }
  // Until the first frame arrives, the VO may still describe the old file.
  if (loading() && !videoRestarted()) return;
  // mpv can be waiting for render() while configuring its first frame.
  mpv_get_property_async(mpv_, kSizeReply + ++sizeRequest_, "video-out-params", MPV_FORMAT_NODE);
}

void VideoPlayer::onGetPropertyReply(const mpv_event* ev) {
  if (lastFileOnly()) return;  // the last file's
  if (ev->reply_userdata & kAudioParamsReply) {
    if (ev->error >= 0 && current_ && loaded() && !failed() &&
        ev->reply_userdata == audioParamsReply(playback_, loadRequest_))
      fillMissingAudioParams(playback_, *static_cast<const mpv_event_property*>(ev->data));
    return;
  }
  if (pickingSubtitle_ && ev->reply_userdata == pickingSubtitle_->reply) return subtitlePickReply(ev);
  if (selectionPending(ev->reply_userdata)) return selectionReply(ev);
  if (ev->reply_userdata == kSidecarsReady + loadRequest_ && current_) {
    tracks_.sidecars = 0;
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (ev->error >= 0 && prop->format == MPV_FORMAT_NODE)
      updateTracks(parseTracks(*static_cast<mpv_node*>(prop->data)));
    applyTrackChoices();
    return;
  }
  if (landing_ && ev->reply_userdata == landing_->reply) return landed(ev);
  if (loaded() && loaded()->endReply == ev->reply_userdata) {
    loaded()->endReply.reset();
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (ev->error >= 0 && prop->format == MPV_FORMAT_FLAG)
      observeEnd(*static_cast<int*>(prop->data) != 0);
  }
  if (ev->reply_userdata == kPositionReply + loadRequest_ && !seeking() && ev->error >= 0) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (prop->format == MPV_FORMAT_DOUBLE) observePosition(*static_cast<double*>(prop->data));
  }
  if (ev->reply_userdata == kAudioTimingReply + loadRequest_ && ev->error >= 0) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (prop->format == MPV_FORMAT_STRING)
      std::printf("[audio-timing] file=%llu %s\n", static_cast<unsigned long long>(timingState_.file),
                  *static_cast<char**>(prop->data));
  }
  if (ev->reply_userdata == kTracksReply + loadRequest_ && current_ && sleep_.awake()) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (ev->error < 0 || prop->format != MPV_FORMAT_NODE) {
      if (!file_.source.sound.empty()) return refuseStream();
    } else {
      auto tracks = parseTracks(*static_cast<mpv_node*>(prop->data));
      // FILE_LOADED can mean just the picture opened. Check this load's
      // own reply, not an observation that can belong to the previous file.
      if (!file_.source.sound.empty() && std::none_of(tracks.begin(), tracks.end(), [](const Track& t) {
            return t.type == "audio" && t.external && t.selected;
          }))
        return refuseStream();
      if (std::none_of(tracks.begin(), tracks.end(), [](const Track& t) {
            return t.type == "video" && t.selected;
          })) {
        std::fprintf(stderr, "Playback failed: no video track could be started\n");
        // One that is there but can't be decoded here is no "not a video".
        const bool hasVideo = std::any_of(tracks.begin(), tracks.end(),
                                          [](const Track& t) { return t.type == "video"; });
        failOpening(hasVideo ? Failure::Error : Failure::NotVideo);
        if (!hasVideo) command("stop");  // its sound would play on
      }
      // A disc's main video, never a 3D disc's second view (mpv may
      // list both when they share a transport stream).
      if (const auto disc = bdmv::isDiscImage(path()) ? bdmv::known(path()) : nullptr) {
        const auto& wanted = disc->title.tracks;
        const auto base = std::find_if(wanted.begin(), wanted.end(),
                                       [](const bdmv::Track& t) { return t.kind == bdmv::Track::Video; });
        const auto it = std::find_if(tracks.begin(), tracks.end(), [&](const Track& t) {
          return base != wanted.end() && t.type == "video" && t.sourceId == base->pid;
        });
        if (it != tracks.end() && !it->selected) {
          int64_t id = it->id;
          mpv_set_property_async(mpv_, 0, "vid", MPV_FORMAT_INT64, &id);
        }
      }
      if (!providerInput()) updateTracks(std::move(tracks));
    }
    loaded()->trackListPending = false;
    applyTrackChoices();
  }
  if (ev->reply_userdata == kTracksReply + loadRequest_ && current_ && beforeTracks_ && !failed())
    selectInitialTracks();
  if (ev->reply_userdata == kTitleReply + loadRequest_ && ev->error >= 0) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (prop->format == MPV_FORMAT_STRING) playback_.title = *static_cast<char**>(prop->data);
  }
  if (loaded() && ev->error >= 0 && (ev->reply_userdata == kSeekableReply + loadRequest_ ||
                                     ev->reply_userdata == kPartialSeekReply + loadRequest_)) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (prop->format == MPV_FORMAT_FLAG) {
      const bool flag = *static_cast<int*>(prop->data) != 0;
      if (ev->reply_userdata == kSeekableReply + loadRequest_) loaded()->seekable = flag;
      else loaded()->partiallySeekable = flag;
    }
  }
  if (ev->reply_userdata == kDurationReply + loadRequest_ && ev->error >= 0) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (prop->format == MPV_FORMAT_DOUBLE)
      edge_.grow(playback_.duration, *static_cast<double*>(prop->data), current_);
  }
  if (ev->reply_userdata == kViewsReply + loadRequest_ && !path().empty()) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    setViews(ev->error >= 0 && prop->format == MPV_FORMAT_STRING
                 ? *static_cast<char**>(prop->data) : nullptr);
  }
  if (ev->reply_userdata == kSizeReply + sizeRequest_ && !path().empty() &&
      gpuRetry_ != GpuRetry::OutOfMemory) {
    const auto* prop = static_cast<mpv_event_property*>(ev->data);
    if (ev->error >= 0 && prop->format == MPV_FORMAT_NODE) {
      const bool sized = updateVideoSize(*static_cast<mpv_node*>(prop->data));
      if (Loaded* file = loaded(); file && sized) {
        file->sized = true;
        framePending_ = true;
      }
    } else {
      if (gpuRetry_ == GpuRetry::Asked && current_ && opened_ && !failed())
        gpuRetry_ = GpuRetry::OutOfMemory;
      releaseTarget();
    }
  }
}

void VideoPlayer::onPropertyChange(const mpv_event* ev) {
  const auto* prop = static_cast<mpv_event_property*>(ev->data);
  const std::string name = prop->name;
  if (ev->reply_userdata == 1)
    onCountedProperty(name, prop);
  else if (ev->reply_userdata == kDownloadObserved) {
    if (downloadKbps_)
      downloadKbps_ = prop->format == MPV_FORMAT_INT64 ? *static_cast<int64_t*>(prop->data) * .008 : 0;
    outOfReachSince_.reset();  // mpv's speed only changes while its reader isn't stuck
  }
  else if (ev->reply_userdata == kLiveObserved) {
    if (current_)
      live_.cacheState(prop->format == MPV_FORMAT_NODE ? static_cast<mpv_node*>(prop->data) : nullptr, nowSeconds());
  }
  else if (prop->format == MPV_FORMAT_NONE)  // property became unavailable
    onPropertyGone(name);
  // Keep mpv's own controls and the transfer (how it draws the last file).
  else if (!lastFileOnly() || name == "pause" || name == "volume" || name == "mute" ||
           name == "speed" || name == "video-params/gamma")
    onPropertyValue(name, prop);
  if (name == "container-fps" || name == "audio-codec-name") updateDisplaySync();
}

void VideoPlayer::onCountedProperty(const std::string& name, const mpv_event_property* prop) {
  auto& t = timingState_;
  const double number = prop->format == MPV_FORMAT_DOUBLE
                            ? *static_cast<double*>(prop->data)
                            : std::numeric_limits<double>::quiet_NaN();
  const int64_t count = prop->format == MPV_FORMAT_INT64
                            ? *static_cast<int64_t*>(prop->data) : -1;
  const int flag = prop->format == MPV_FORMAT_FLAG
                       ? (*static_cast<int*>(prop->data) != 0) : -1;
  if (name == "hwdec-current")
    counts_.decoder = prop->format == MPV_FORMAT_STRING
                          ? *static_cast<char**>(prop->data) : "unknown";
  else if (name == "video-params/hw-pixelformat")
    counts_.hwPixelFormat = prop->format == MPV_FORMAT_STRING
                                ? *static_cast<char**>(prop->data) : "";
  else if (name == "frame-drop-count") counts_.voDrops = count;
  else if (name == "decoder-frame-drop-count") counts_.decoderDrops = count;
  else if (name == "avsync") t.avSync = number;
  else if (name == "demuxer-cache-duration") t.cacheSeconds = number;
  else if (name == "paused-for-cache") t.buffering = flag;
  else if (name == "seeking") t.seeking = flag;
}

void VideoPlayer::updateTracks(std::vector<Track> tracks) {
  const bool first = playback_.tracks.empty();
  playback_.tracks = std::move(tracks);
  labelDiscTracks();
  subtitleSelected_ = std::any_of(playback_.tracks.begin(), playback_.tracks.end(), [](const Track& t) {
    return t.type == "sub" && t.selected;
  });
  pictureSubtitle_ = std::any_of(playback_.tracks.begin(), playback_.tracks.end(), [](const Track& t) {
    return t.type == "sub" && t.selected && isPictureSubtitle(t.codec);
  });
  updateSubtitleVisibility();
  redrawForSubtitles();
  // If the initial request failed, the first list observed after FILE_LOADED
  // can still supply the inventory. A successful request takes precedence.
  if (first) applyTrackChoices();
}

void VideoPlayer::onPropertyValue(const std::string& name, const mpv_event_property* prop) {
  if (prop->format == MPV_FORMAT_DOUBLE) {
    const double v = *static_cast<double*>(prop->data);
    if (name == "time-pos") observePosition(v);
    else if (name == "duration") {
      // A live stream has no length: mpv's is how far its cache has read,
      // on a clock of its own. Kept at 0, nothing measures by it.
      if (file_.titleDuration > 0) return;
      if (!edge_.partial() && !live_.on()) playback_.duration = v;
      edge_.grow(playback_.duration, v, current_);
    }
    else if (name == "demuxer-cache-time") {
      playback_.bufferedUntil = titleTime(v);
      if (file_.titleDuration <= 0) edge_.grow(playback_.duration, v, current_);
    }
    else if (name == "volume") playback_.volume = v;
    else if (name == "speed") playback_.speed = v;
    else if (name == "container-fps") playback_.fps = v;
    else if (name == "ab-loop-a") playback_.loopStart = titleTime(v);
    else if (name == "ab-loop-b") playback_.loopEnd = titleTime(v);
  } else if (prop->format == MPV_FORMAT_INT64) {
    const int64_t v = *static_cast<int64_t*>(prop->data);
    if (name == "file-size") playback_.media.bytes = v;
    else if (name == "audio-params/samplerate") playback_.media.sampleRate = static_cast<int>(v);
    else if (name == "audio-params/channel-count") playback_.audioChannels = static_cast<int>(v);
    else if (name == "chapter") {
      mpvChapter_ = static_cast<int>(v);
      if (loaded() && !timedChapters_) playback_.chapter = mpvChapter_;
    }
  } else if (prop->format == MPV_FORMAT_FLAG) {
    const bool v = *static_cast<int*>(prop->data) != 0;
    if (name == "pause") {
      // Keep-open pauses automatically at EOF. For a stream, the user's
      // intent survives that pause, a crossing and file-local option resets.
      if (providerInput()) {
        if (v && file_.refreshOnWake && !file_.paused && !loading() && !seeking()) checkEnd(true);
        return;
      }
      if (!leadIn_ || failed()) playback_.paused = asleep() ? sleep_.paused() : v;
    } else if (name == "demuxer-cache-idle") playback_.readAhead = v;
    else if (name == "mute") playback_.muted = v;
    else if (name == "eof-reached") checkEnd(v);
    else if (name == "paused-for-cache") {
      if (!v) cacheWaitSince_.reset();
      else if (!cacheWaitSince_) cacheWaitSince_ = nowSeconds();
    }
    else if (name == "seeking") {
      if (!v) seekingSince_.reset();
      else if (!seekingSince_) seekingSince_ = nowSeconds();
    }
  } else if (prop->format == MPV_FORMAT_STRING) {
    const char* s = *static_cast<char**>(prop->data);
    if (name == "media-title" && !providerInput() && (!sessionInputSeen_ || current_)) playback_.title = s;
    else if (name == "file-format") playback_.media.container = s;
    else if (name == "audio-params/channels") playback_.media.channels = s;
    else if (name == "sub-text") playback_.subtitleText = s;
    else if (name == "video-format") playback_.videoCodec = s;
    else if (name == "video-params/pixelformat") playback_.pixelFormat = s;
    else if (name == "video-params/gamma") {
      sourceTrc_ = s;
      if (!lastFileOnly()) playback_.media.transfer = s;
      applyTargetTrc();
    } else if (name == "video-params/primaries") {
      sourcePrimaries_ = s;
      applyTargetTrc();
    }
    else if (name == "audio-codec-name") playback_.audioCodec = s;
    else if (name == "video-mvc") setViews(s);
  } else if (prop->format == MPV_FORMAT_NODE) {
    if (name == "track-list") {
      if (providerInput()) {
        playback_.tracks = parseTracks(*static_cast<mpv_node*>(prop->data), true);
        labelDiscTracks();
        updateSubtitleVisibility();
        redrawForSubtitles();
      } else if (current_) {
        updateTracks(parseTracks(*static_cast<mpv_node*>(prop->data)));
      }
    } else if (name == "video-params" && loading() && loaded() && !videoSized() &&
               gpuRetry_ == GpuRetry::None)
      // Prepare before decoding reaches the VO; video-out-params still
      // supplies the final filtered size before showing the first frame.
      updateVideoSize(*static_cast<mpv_node*>(prop->data), true);
    else if (name == "chapter-list") {
      mpvChapters_ = parseChapters(*static_cast<mpv_node*>(prop->data));
      updateChapters();
    }
  }
}

void VideoPlayer::onPropertyGone(const std::string& name) {
  if (name == "time-pos") {
    if (sleep_.awake() && !demand_ && !landing_) {
      playback_.position = 0;
      if (Loaded* file = loaded()) file->positionKnown = false;
    }
  }
  else if (name == "duration" && !std::holds_alternative<Draining>(opening_))
    playback_.duration = lastFileOnly() ? 0 : file_.titleDuration;
  else if (name == "demuxer-cache-time") playback_.bufferedUntil = 0;
  else if (name == "demuxer-cache-idle") playback_.readAhead = false;
  else if (name == "track-list") {
    playback_.tracks.clear();
    subtitleSelected_ = pictureSubtitle_ = false;
    updateSubtitleVisibility();
  }
  else if (name == "sub-text") playback_.subtitleText.clear();
  else if (name == "eof-reached") playback_.endReached = false;
  else if (name == "paused-for-cache") cacheWaitSince_.reset();
  else if (name == "seeking") seekingSince_.reset();
  else if (name == "video-format") playback_.videoCodec.clear();
  else if (name == "video-params/pixelformat") playback_.pixelFormat.clear();
  else if (name == "video-params/gamma") {
    sourceTrc_.clear();
    playback_.media.transfer.clear();
  }
  else if (name == "video-params/primaries") sourcePrimaries_.clear();
  else if (name == "container-fps") playback_.fps = 0;
  else if (name == "audio-codec-name") {
    // A snapshot can fill these while mpv's observers still see them as
    // unavailable. Closing the decoder won't send another change for them.
    playback_.audioCodec.clear();
    playback_.audioChannels = 0;
    playback_.media.channels.clear();
    playback_.media.sampleRate = 0;
  } else if (name == "audio-params/channel-count") playback_.audioChannels = 0;
  else if (name == "audio-params/channels") playback_.media.channels.clear();
  else if (name == "audio-params/samplerate") playback_.media.sampleRate = 0;
  else if (name == "file-size") playback_.media.bytes = 0;
  else if (name == "file-format") playback_.media.container.clear();
  else if (name == "ab-loop-a") playback_.loopStart.reset();
  else if (name == "ab-loop-b") playback_.loopEnd.reset();
  // Not while the video sleeps: the file's views stay what they are.
  else if (name == "video-mvc" && sleep_.awake()) setViews(nullptr);
  else if (name == "chapter-list") {
    mpvChapters_.clear();
    updateChapters();
  }
  else if (name == "chapter") {
    mpvChapter_ = -1;
    if (!timedChapters_) playback_.chapter = -1;
  }
}

void VideoPlayer::onEndFile(const mpv_event* ev) {
  // After Stop there may be no next render to let mpv forget its last
  // hardware frame. Don't consume a frame from a new file already opening.
  if (direct_ && lastFileOnly()) returnFrames();
  // mpv answers this once it has let go of the file's buffer.
  const char* nothing[] = {"ignore", nullptr};
  mpv_command_async(mpv_, kUnloadedReply, nothing);
  auto* end = static_cast<mpv_event_end_file*>(ev->data);
  if (file_.refreshOnWake && (!sleep_.awake() || demand_)) return;
  if (file_.refreshOnWake && end->reason == MPV_END_FILE_REASON_REDIRECT &&
      std::holds_alternative<Started>(opening_) && loading() && !failed() &&
      end->playlist_entry_id == countedEntry_ && end->playlist_entry_id == startedEntry_) {
    // A negotiated HLS input must open as one video. If mpv expands it
    // into individual segments, stop them without retrying as an encode.
    lastPosition_ = restartPosition();
    landing_.reset();
    seeks_.reset();
    countedEntry_.reset();
    opening_ = Idle{};
    failOpening(Failure::Refused);
    command("stop");
    return;
  }
  if (end->reason == MPV_END_FILE_REASON_EOF && providerInput() && end->playlist_entry_id == startedEntry_)
    observeEnd(true);
  if (end->reason == MPV_END_FILE_REASON_ERROR && !std::holds_alternative<Sent>(opening_) &&
      ((countedEntry_ && end->playlist_entry_id == countedEntry_) ||
       (current_ && end->playlist_entry_id == startedEntry_))) {
    std::fprintf(stderr, "Playback failed: %s\n", mpv_error_string(end->error));
    if (!failed() && (!file_.source.sound.empty() || renewable())) rememberStreamPosition();
    // A stream that failed before delivering any bytes also looks like
    // an unknown format to mpv.
    const bool unknown = end->error == MPV_ERROR_UNKNOWN_FORMAT && !remote_.failed;
    failOpening(unknown ? Failure::NotVideo : loaded() ? Failure::Error : openingTold_);
  }
}

void VideoPlayer::onSetPropertyReply(const mpv_event* ev) {
  if (pickingSubtitle_ && ev->reply_userdata == pickingSubtitle_->reply) return subtitlePickReply(ev);
  if (selectionPending(ev->reply_userdata)) return selectionReply(ev);
  switch (sleep_.reply(ev->reply_userdata, ev->error, loadRequest_)) {
    case PlayerSleep::Reply::CloseFailed:
      failOpening(Failure::Error);
      break;
    case PlayerSleep::Reply::OpenFailed: failVideoResume(mpv_error_string(ev->error)); break;
    case PlayerSleep::Reply::Opened: seekAfterSleep(); break;
    default: break;
  }
}

void VideoPlayer::onCommandReply(const mpv_event* ev) {
  const auto add = std::find_if(subtitleAdds_.begin(), subtitleAdds_.end(),
                                [&](const SubtitleAdd& a) { return a.reply == ev->reply_userdata; });
  if (add != subtitleAdds_.end()) {
    subtitleAdds_.erase(add);  // a sidecar batch shares one tag
    if (auto* next = std::get_if<Draining>(&opening_)) {
      if (subtitleAdds_.empty() && !failed())
        loadFile(std::move(next->url), std::move(next->options));
      return;
    }
  }
  if (pickingSubtitle_ && ev->reply_userdata == pickingSubtitle_->reply) return subtitlePickReply(ev);
  if (selectionPending(ev->reply_userdata)) return selectionReply(ev);
  if (ev->reply_userdata == kSidecarReply + loadRequest_ && current_ && tracks_.sidecars) {
    // Keep the last one outstanding until the refreshed list arrives.
    // The fingerprint can finish between these two replies.
    if (tracks_.sidecars == 1 && waitingForTracks() &&
        mpv_get_property_async(mpv_, kSidecarsReady + loadRequest_, "track-list", MPV_FORMAT_NODE) >= 0)
      return;
    --tracks_.sidecars;
    return;
  }
  if (ev->reply_userdata == kPixelPathReply && ev->error >= 0) {
    const auto& result = static_cast<mpv_event_command*>(ev->data)->result;
    if (result.format == MPV_FORMAT_STRING) std::printf("%s\n", result.u.string);
  }
  // glibc keeps the memory of a closed file's buffer, and the next file's can
  // come from another of its heaps.
  if (ev->reply_userdata == kUnloadedReply) std::thread([] { malloc_trim(0); }).detach();
  if (ev->reply_userdata == kCommandReply && ev->error < 0)
    std::fprintf(stderr, "mpv command failed: %s\n", mpv_error_string(ev->error));
  if (const Sent* sent = std::get_if<Sent>(&opening_);
      sent && ev->reply_userdata == kLoadReply + loadRequest_) {
    opening_ = Answered{sent->at};
    if (ev->error < 0) {
      std::fprintf(stderr, "Playback failed: %s\n", mpv_error_string(ev->error));
      failOpening(Failure::Error);
    } else {
      const auto& result = static_cast<mpv_event_command*>(ev->data)->result;
      if (result.format == MPV_FORMAT_NODE_MAP)
        for (int i = 0; i < result.u.list->num; ++i)
          if (std::strcmp(result.u.list->keys[i], "playlist_entry_id") == 0 &&
              result.u.list->values[i].format == MPV_FORMAT_INT64)
            countedEntry_ = result.u.list->values[i].u.int64;
    }
  }
  if (seeks_.reply(ev->reply_userdata, ev->error) && sleep_.resumeSeeking())
    failVideoResume(mpv_error_string(ev->error));
}

bool VideoPlayer::seekTimedOut() const {
  const auto& retry = file_.segmentRetry;
  return retry && seeks_.onItsWay() &&
         (seeks_.sentBefore(retry->expiredAt) || seeks_.timedOut(nowSeconds(), retry->seconds));
}

// A dropped connection costs the viewer nothing while the buffer lasts, or
// while the video is paused. The time counts from when they wait for it.
bool VideoPlayer::outOfReach() {
  const bool opening = loading() || !videoRestarted();
  // mpv's own flags: it also seeks by itself (Repeat, a loop), and a seek
  // can outlast its time in the queue.
  const bool ranOut = (cacheWaitSince_ || seekingSince_) && !playback_.paused && !asleep();
  // FFmpeg's reader of a link doesn't say that it reconnects. Its time starts
  // over whenever something arrives (kDownloadObserved). Not a live stream:
  // it can be silent for long (kLiveNetworkTimeout), and ends when it is gone.
  const bool link = !opening && !file_.live && !file_.segmentRetry && isHttpLink(file_.source.path);
  if (link && ranOut) watchDownload();
  if (!(remote_.reconnecting || link) || !(opening || ranOut)) {
    outOfReachSince_.reset();
    return false;
  }
  if (!outOfReachSince_) outOfReachSince_ = nowSeconds();
  return nowSeconds() - *outOfReachSince_ > (opening ? kReconnectOpening : kReconnectWait);
}

void VideoPlayer::onPlaybackRestart() {
  if (seekTimedOut()) return;  // stopFailedPlayback keeps the destination
  // Also a first picture slower than timeOutLoad() waits.
  if (Loaded* file = loaded(); file && (loading() || (!file->restarted && !failed()))) {
    // When mpv reuses the audio output, it can report unavailable params
    // on close without repeating the same format for the new input.
    if (!file->restarted && current_ &&
        (!playback_.audioChannels || playback_.media.channels.empty() || !playback_.media.sampleRate)) {
      if (const auto reply = audioParamsReply(playback_, loadRequest_))
        mpv_get_property_async(mpv_, reply, "audio-params", MPV_FORMAT_NODE);
    }
    // Two successive inputs can start paused at the same local time.
    // The observer need not repeat that value for the new title position.
    if (!file->restarted && providerInput() && !file_.refreshOnWake)
      mpv_get_property_async(mpv_, kPositionReply + loadRequest_, "time-pos", MPV_FORMAT_DOUBLE);
    file->restarted = true;
    // Before its size: the format is chosen from both (sized()).
    mpv_get_property_async(mpv_, kViewsReply + loadRequest_, "video-mvc", MPV_FORMAT_STRING);
    mpv_get_property_async(mpv_, kSizeReply + ++sizeRequest_, "video-out-params", MPV_FORMAT_NODE);
    framePending_ = true;  // redraw if the first frame arrived before its size reply
  }
  const bool sought = seeks_.restarted(playback_.position, counts_.decoder, directCurrent_ || directPending_);
  if (sought) sleep_.restarted(seeks_.count());
  if (landing_ && current_ && (sought || landing_->stage == Landing::Stage::Starting)) checkLanding();
}

// A load() or stop() asked while the decoder closed for sleep still held
// its buffers.
void VideoPlayer::runDeferred() {
  if (export_.close_pending && sleep_.deferred()) {
    if (videoReleaseComplete()) {
      const PlayerSleep::Postponed next = sleep_.takeDeferred();
      if (std::holds_alternative<PlayerSleep::StopLater>(next))
        stop();
      else if (const auto* later = std::get_if<PlayerSleep::LoadLater>(&next))
        loadMedia(later->request, 0);
    } else if (sleep_.giveUpDeferred()) {
      failOpening(Failure::Error);
      std::fprintf(stderr, "Playback failed: previous decoder did not release\n");
    }
  }
}

void VideoPlayer::retryVideoTarget() {
  if (gpuRetry_ != GpuRetry::Scheduled || !opened_ || failed() || nowSeconds() < gpuRetryAt_) return;
  gpuRetry_ = GpuRetry::Asked;
  if (mpv_get_property_async(mpv_, kSizeReply + ++sizeRequest_, "video-out-params", MPV_FORMAT_NODE) < 0)
    gpuRetry_ = GpuRetry::OutOfMemory;  // the real allocation already failed, and no reply will come
}

void VideoPlayer::stopFailedPlayback() {
  // With nothing asked, or the load waiting for the slept decoder, a read's
  // or the log's failure is the last file's.
  if (lastFileOnly()) {
    remote_.failed = false;
    logFailure_.reset();
    return;
  }
  // mpv can treat a custom-stream read error as EOF or keep retrying it, and
  // plays sound alone if the decoder or the video image couldn't start.
  // The refusal stops the sound even after another failure was reported.
  // One out of GPU memory that failed otherwise meanwhile failed for it.
  const bool outOfMemory = gpuRetry_ == GpuRetry::OutOfMemory;
  if (outOfMemory && failed()) fail(Failure::GpuMemory);
  const bool timedOut = seekTimedOut() || outOfReach();
  if (((remote_.failed || outOfMemory || timedOut) && !failed()) ||
      logFailure_) {
    if (outOfMemory) std::fprintf(stderr, "Playback failed: not enough GPU memory for the video image\n");
    const double destination = restartPosition();
    failOpening(outOfMemory ? Failure::GpuMemory : Failure::Error);
    if (timedOut) fail(Failure::Unreachable);
    if (logFailure_) {
      std::fprintf(stderr, "Playback failed: the hardware decoder can't start this video\n");
      fail(*logFailure_);
      refusedAt_ = destination;
    }
    logFailure_.reset();
    const char* cmd[] = {"stop", nullptr};
    mpv_command_async(mpv_, 0, cmd);
    sidecarSubtitles_ = {};
    lastPosition_ = destination;
    landing_.reset();
    demand_.reset();
    seeks_.reset();
  }
}

void VideoPlayer::addSidecarSubtitles() {
  if (current_ && loaded() && !loaded()->trackListPending && sidecarSubtitles_.valid() &&
      sidecarSubtitles_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    for (const auto& sub : sidecarSubtitles_.get()) {
      // For a local file, mpv has opened those named as it knows them, and may
      // have chosen one.
      if (std::any_of(playback_.tracks.begin(), playback_.tracks.end(),
                      [&](const Track& t) { return t.externalFile == sub.url; }))
        continue;
      const char* cmd[] = {"sub-add", sub.url.c_str(), "auto", sub.title.empty() ? nullptr : sub.title.c_str(),
                           sub.lang.c_str(), nullptr};
      if (submitSubtitle(kSidecarReply + loadRequest_, cmd)) ++tracks_.sidecars;
    }
    if (!tracks_.sidecars) applyTrackChoices();
  }
}

static StereoLayout taggedStereoLayout(std::string_view stereo) {
  if (stereo == "sbs2l" || stereo == "sbs2r") return StereoLayout::SideBySide;
  if (stereo == "ab2l" || stereo == "ab2r") return StereoLayout::TopBottom;
  return StereoLayout::Mono;
}

bool VideoPlayer::updateVideoSize(const mpv_node& params, bool preparing) {
  int64_t w = 0, h = 0, rotate = 0;
  int64_t cropW = 0, cropH = 0;
  std::string_view stereo;
  bool tenBit = false;
  DecodedSize decoded;
  if (params.format == MPV_FORMAT_NODE_MAP)
    for (int i = 0; i < params.u.list->num; ++i) {
      const auto& value = params.u.list->values[i];
      const std::string_view key = params.u.list->keys[i];
      if (key == "stereo-in" && value.format == MPV_FORMAT_STRING) stereo = value.u.string;
      if ((key == "pixelformat" || key == "hw-pixelformat") && value.format == MPV_FORMAT_STRING &&
          std::strstr(value.u.string, "10"))
        tenBit = true;
      if (value.format != MPV_FORMAT_INT64) continue;
      if (key == "dw") w = value.u.int64;
      else if (key == "dh") h = value.u.int64;
      else if (key == "w") decoded.width = static_cast<int>(value.u.int64);
      else if (key == "h") decoded.height = static_cast<int>(value.u.int64);
      else if (key == "crop-w") cropW = value.u.int64;
      else if (key == "crop-h") cropH = value.u.int64;
      else if (key == "rotate") rotate = value.u.int64;
    }
  decoded.rotate = static_cast<int>(rotate);
  if (w <= 0 || h <= 0) {
    if (!preparing) releaseTarget();
    return false;
  }
  // Up to 4K. 10-bit video's steps are too small to need it.
  if (!kStandaloneHeadset)
    setProperty(mpv_, "deband", !tenBit && decoded.width * decoded.height <= 4096 * 2304 ? "yes" : "no");
  // dwidth/dheight are before rotation, which mpv applies while rendering
  // into our target: a portrait video turned 90° needs a portrait target,
  // or it is shrunk to fit a landscape one.
  if (rotate % 180 == 90) std::swap(w, h);
  const int64_t displayW = w, displayH = h;
  StereoLayout fullStereo = StereoLayout::Mono;
  if (!rotate && playback_.views == TwoViews::No && cropW == decoded.width && cropH == decoded.height)
    fullStereo = fullStereoLayout(decoded.width, decoded.height, w, h, taggedStereoLayout(stereo));
  // Without a matching tag the file may be mono: keep mpv's size, which its
  // subtitles need, and only expect the display size of one eye (each eye shown
  // at half its width or height). The chosen format decides whether aspect()
  // corrects it.
  const bool native = fullStereo != StereoLayout::Mono && taggedStereoLayout(stereo) == fullStereo;
  if (native) {
    w = decoded.width;
    h = decoded.height;
  }
  const int maxSize = static_cast<int>(interop_->maxSize());
  const bool reduced = w > maxSize || h > maxSize;
  if (reduced) {
    const double s = std::min(double(maxSize) / w, double(maxSize) / h);
    w = static_cast<int64_t>(w * s);
    h = static_cast<int64_t>(h * s);
  }
  const bool reuse = video_.valid() && w == width_ && h == height_;
  const bool firstPicture = current_ && opened_ && !failed() && (!videoSized() || loading());
  if (!reuse) releaseTarget();
  width_ = static_cast<int>(w);
  height_ = static_cast<int>(h);
  decoded_ = decoded;
  fullStereo_ = fullStereo;
  displayWidth_ = native ? static_cast<int>(displayW) : width_;
  displayHeight_ = native ? static_cast<int>(displayH) : height_;
  if (reuse) {
    if (!preparing) {
      gpuRetry_ = GpuRetry::None;
      if (loading()) logPixelPath(displayW, displayH, reduced ? maxSize : 0, video_.levels());
    }
    return true;
  }

  // Mipmaps keep an 8K frame from shimmering when shown smaller than native.
  ++pictureVersion_;
  const auto resized = video_.resize(width_, height_);
  if (resized != VideoTexture::Resize::Ready) {
    std::fprintf(stderr, "No image for the video (%dx%d)\n", width_, height_);
    // The early size is only a guess. Retry the actual size once after old
    // images have had time to retire, before failing this open.
    if (!preparing && firstPicture && resized == VideoTexture::Resize::OutOfDeviceMemory) {
      if (gpuRetry_ == GpuRetry::None) {
        gpuRetry_ = GpuRetry::Scheduled;
        gpuRetryAt_ = nowSeconds() + kVideoMemoryRetry;
      } else if (gpuRetry_ != GpuRetry::Scheduled) {
        gpuRetry_ = GpuRetry::OutOfMemory;
      }
    }
    releaseTarget();
    return false;
  }
  framePending_ = true;
  if (!preparing) {
    gpuRetry_ = GpuRetry::None;
    logPixelPath(displayW, displayH, reduced ? maxSize : 0, video_.levels());
  }
  return true;
}

void VideoPlayer::setMipmaps(bool enabled) {
  if (enabled == mipmaps_) return;
  mipmaps_ = enabled;
  updateCapture();
  std::printf("Video sampling: %s\n",
              mipmaps_ ? "trilinear mipmaps" : "full-size level, over each pixel's footprint");
  // Paused, no new frame would make them; the scene samples them from now on.
  if (mipmaps_) {
    if (!directCurrent_) updateMipmaps(video_.current());
    if (video_.deferred()) updateMipmaps(video_.newest());
    if (!directMipmaps() && (directCurrent_ || directPending_)) framePending_ = true;
  }
  redrawForSubtitles();
}

void VideoPlayer::setFlatMovie(bool flat) {
  if (flat == flatMovie_) return;
  flatMovie_ = flat;
  updateCapture();
  if (mipmaps_ && !flat && (directCurrent_ || directPending_)) framePending_ = true;
}

void VideoPlayer::setPipelined(bool enabled, double frameSeconds) {
  pipelined_ = enabled;
  // Each frame is seen one headset frame later; the sound waits as long.
  pipelineDelay_ = enabled ? frameSeconds : 0.0;
  setProperty(mpv_, "audio-delay", std::to_string(pipelineDelay_ - audioOffset_));
  if (kStandaloneHeadset) {
    // libmpv has no window to tell it the display rate. The XR loop takes
    // one frame (including repeats) per refresh, paced by xrWaitFrame.
    setProperty(mpv_, "display-fps-override", std::to_string(pipelineDelay_ > 0 ? 1 / pipelineDelay_ : 0));
    updateDisplaySync();
  }
}

void VideoPlayer::trackDisplay(double time, double period) {
  // mpv counts one refresh per headset frame. That only holds while the PC
  // keeps up: a missed refresh, or a new rate, goes back to the audio clock.
  // Live streams stay on it: played faster to match the display, they would
  // run out of video.
  const bool even = period == refreshPeriod_ && std::abs(time - refreshTime_ - period) < period / 10;
  refreshTime_ = time;
  refreshPeriod_ = period;
  const bool wasSteady = steadyRefreshes_ == kSteadyRefreshes;
  steadyRefreshes_ = even && !live_.on() ? std::min(steadyRefreshes_ + 1, kSteadyRefreshes) : 0;
  const bool steady = steadyRefreshes_ == kSteadyRefreshes;
  if (steady == wasSteady) return;
  if (steady) setProperty(mpv_, "display-fps-override", std::to_string(1 / period));
  updateDisplaySync();
}

void VideoPlayer::updateDisplaySync() {
  // Just polling by the audio clock, a 59.94 fps picture at 120 Hz can
  // alternate between one and three refreshes as the clocks cross. When
  // pictures fit whole refreshes, let mpv count them and resample the audio.
  // Without audio mpv can't correct for missed refreshes. Keep normal
  // timing for those files, sparse video and rates without a spare refresh.
  // The codec tells that there is audio: mpv doesn't repeat audio-params when
  // the next file or track has the same format.
  const double fps = playback_.fps;
  const double period = kStandaloneHeadset ? pipelineDelay_
                        : steadyRefreshes_ == kSteadyRefreshes ? refreshPeriod_ : 0;
  const double ticks = fps >= 20 && period > 0 ? 1 / (fps * period) : 0;
  const double nearest = std::round(ticks);
  const bool match = !playback_.audioCodec.empty() && nearest >= 2 &&
                     std::abs(ticks - nearest) <= nearest * kMaxVideoChangePercent / 100;
  if (match == displaySync_) return;
  displaySync_ = match;
  setProperty(mpv_, "video-sync", match ? "display-resample" : "audio");
}

void VideoPlayer::setAudioOffset(int milliseconds) {
  audioOffset_ = milliseconds / 1000.0;
  setProperty(mpv_, "audio-delay", std::to_string(pipelineDelay_ - audioOffset_));
}

// Where the frame's pixels come from and how they are stored, once per new size.
void VideoPlayer::logPixelPath(int64_t displayW, int64_t displayH, int maxSize, int levels) {
  GLfloat maxAniso = 0;
  glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &maxAniso);
  std::printf("Video size: %dx%d\n", width_, height_);
  const std::string source =
      "  source: decoded ${video-dec-params/w}x${video-dec-params/h}, after filters "
      "${video-params/w}x${video-params/h}, crop ${video-params/crop-x},${video-params/crop-y} "
      "${video-params/crop-w}x${video-params/crop-h}, pixel aspect ${video-params/par}, "
      "rotation ${video-out-params/rotate}, display " + std::to_string(displayW) + "x" +
      std::to_string(displayH) + "; mpv hwdec ${hwdec-current}, scale ${scale}, "
      "dscale ${dscale}, cscale ${cscale}";
  const char* cmd[] = {"expand-text", source.c_str(), nullptr};
  mpv_command_async(mpv_, kPixelPathReply, cmd);
  std::printf("  texture: %dx%d sRGB, %d mip levels%s, %s, anisotropy %.0f\n",
              width_, height_, levels,
              maxSize
                  ? (" (reduced to the GPU limit " + std::to_string(maxSize) + ")").c_str()
                  : "",
              mipmaps_ ? "trilinear" : "level 0 over each pixel's footprint",
              mipmaps_ ? std::min(16.0f, maxAniso) : 1.0f);
}

void VideoPlayer::releaseTarget() {
  video_.release();
  if (firstFrame_ == FirstFrame::Rendered) firstFrame_ = FirstFrame::Waiting;
  ++pictureVersion_;
  width_ = height_ = 0;
  displayWidth_ = displayHeight_ = 0;
  fullStereo_ = StereoLayout::Mono;
  decoded_ = {};
  dropDirect();
  if (direct_) {
    direct_->dropUnused();
    direct_->dropStill();
  }
}

// Hands mpv the frames done with now, without waiting for its next frame,
// with a call that draws nothing: Frame's mpv takes the releases all the
// same, and lets go of the last frame it drew itself once the file ended.
int VideoPlayer::returnFrames() {
  if (!render_) return MPV_ERROR_UNINITIALIZED;
  if (direct_) direct_->release(export_);
  int skip = 1, block = 0;
  export_.request = 0;
  mpv_render_param params[] = {
      {MPV_RENDER_PARAM_SKIP_RENDERING, &skip},
      {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
      {static_cast<mpv_render_param_type>(VIDEO_EXPORT_PARAM), &export_},
      {MPV_RENDER_PARAM_INVALID, nullptr},
  };
  const int result = mpv_render_context_render(render_, params);
  export_.release_count = 0;
  return result;
}

// Between mpv's frames, the frames done with go back as soon as the GPU is
// done with them: the decoder can need them for mpv's next frame (they can
// hold its whole pool), so waiting for that frame would wait forever. Unlike
// returnFrames(), this takes no frame mpv queued meanwhile.
void VideoPlayer::giveBackFrames() {
  uint64_t completed = 0;
  if (!render_ || !direct_ || releaseAlone_ == ReleaseAlone::Refused ||
      !direct_->returnable(completed))
    return;
  const mpv_render_param param{static_cast<mpv_render_param_type>(VIDEO_EXPORT_PARAM), &export_};
  if (releaseAlone_ == ReleaseAlone::Unasked) {
    // Asked with nothing to release: an mpv without it loses no frame.
    export_.release_count = 0;
    releaseAlone_ = mpv_render_context_set_parameter(render_, param) >= 0 ? ReleaseAlone::Taken
                                                                          : ReleaseAlone::Refused;
    if (releaseAlone_ == ReleaseAlone::Refused) return;
  }
  direct_->release(export_, completed);
  if (export_.release_count) mpv_render_context_set_parameter(render_, param);
  export_.release_count = 0;
}

void VideoPlayer::setDirectVideo(DirectVideo* direct) {
  direct_ = direct;
  updateCapture();
}

void VideoPlayer::setSharpened(bool sharpened) {
  sharpened_ = sharpened;
}

void VideoPlayer::setFrameRead(bool read) {
  if (read == frameRead_) return;
  frameRead_ = read;
  updateKeyedHdr();
}

// Once a mask or key goes on, a frame handed out is replaced by mpv's drawing
// of it, paused too.
void VideoPlayer::updateKeyedHdr() {
  const VideoTransfer t = directTransfer();
  const bool keyedHdr =
      direct_ && frameRead_ && (t == VideoTransfer::Pq || t == VideoTransfer::Hlg);
  if (keyedHdr == keyedHdr_) return;
  keyedHdr_ = keyedHdr;
  if (!keyedHdr) return;
  std::printf("Video: mpv draws this HDR video while a mask or key reads it\n");
  if (directCurrent_ || directPending_) framePending_ = true;
}

// Prefer Q08C for direct sampling. A change applies from the next decoder
// (another file, a seek that reopens it). With either capture layout, mpv
// draws from the converter's buffers so GL never holds the decoder's own.
void VideoPlayer::updateCapture() {
  const bool q08c = direct_ && direct_->acceptsQ08c() &&
                    (!mipmaps_ || (flatMovie_ && direct_->directMipmaps()));
  if (q08c == q08cCapture_ || !mpv_) return;
  q08cCapture_ = q08c;
  setProperty(mpv_, "hwdec-v4l2-q08c", q08c ? "yes" : "no");
}

void VideoPlayer::dropDirect() {
  if (!direct_) return;
  direct_->hold(directCurrent_, false);
  direct_->hold(directPending_, false);
  directCurrent_ = directPending_ = nullptr;
  ++pictureVersion_;
}

bool VideoPlayer::directMipmaps() const {
  return mipmaps_ && flatMovie_ && direct_ && direct_->directMipmaps() &&
         width_ > 0 && height_ > 0 && width_ % 2 == 0 && height_ % 2 == 0;
}

// Only where the eye shaders can reproduce mpv's picture. DirectVideo
// checks the remaining colour and buffer requirements per frame.
bool VideoPlayer::wantExport() const {
  if (mipmaps_ && !directMipmaps()) return false;
  // mpv's conversion to the target transfer is skipped for frames handed out:
  // the eye shaders do TV gamma's of BT.1886 and PQ's and HLG's tone mapping
  // instead.
  if (!direct_ || !direct_->available() || exportRefused_ || keyedHdr_ ||
      sourceTrc_.empty() || (targetTrc_ != sourceTrc_ && directTransfer() == VideoTransfer::Sdr))
    return false;
  return !subtitlesInFrame_ || takesSubtitles() || !subtitleSelected_;
}

void VideoPlayer::showDirect(DirectFrame* frame) {
  direct_->hold(frame, true);
  if (pipelined_) {
    direct_->hold(directPending_, false);
    directPending_ = frame;
    if (firstFrameDue()) firstFrame_ = FirstFrame::Rendered;
  } else {
    direct_->hold(directCurrent_, false);
    directCurrent_ = frame;
    ++pictureVersion_;
    if (firstFrameDue()) firstFrame_ = FirstFrame::Shown;
  }
}

void VideoPlayer::setNumberingFrames(bool on) {
  if (on && !numberingFrames_) {
    newestFrame_ = ++framesRendered_;
    shownFrame_ = directPending_ || video_.deferred() ? newestFrame_ - 1 : newestFrame_;
  }
  numberingFrames_ = on;
}

void VideoPlayer::numberPicture(bool newFrame) {
  if (newFrame || newestFrame_ == 0) newestFrame_ = ++framesRendered_;
  if (!pipelined_) shownFrame_ = newestFrame_;
}

VideoPlayer::NewestPicture VideoPlayer::newestPicture() {
  NewestPicture p;
  // The last render's: a frame handed out or mpv's image, waiting to be
  // shown, else the one shown.
  p.direct = directPending_ ? directPending_ : video_.deferred() ? nullptr : directCurrent_;
  SharedImage* image = p.direct ? nullptr : video_.newest();
  if (image && interop_) interop_->acquireForGl(*image);  // as it is until GlInterop::publish()
  p.texture = image ? image->glTexture() : 0;
  return p;
}

const Texture* VideoPlayer::texture() {
  if (directCurrent_) return &directCurrent_->texture();
  SharedImage* image = video_.current();
  return image ? &image->texture() : nullptr;
}

GLuint VideoPlayer::glTexture() {
  if (directCurrent_) return 0;
  SharedImage* image = video_.current();
  return image ? image->glTexture() : 0;
}

void VideoPlayer::showRendered() {
  // Take the first HDR picture's measurement before even the early eye draw.
  if (direct_ && direct_->updateTone(playback_.paused)) ++pictureVersion_;
  bool advanced = false;
  if (directPending_) {
    direct_->hold(directCurrent_, false);
    directCurrent_ = directPending_;
    directPending_ = nullptr;
    advanced = true;
  } else if (video_.advance()) {
    if (direct_) direct_->hold(directCurrent_, false);
    directCurrent_ = nullptr;
    advanced = true;
  }
  if (advanced) ++pictureVersion_;
  if (advanced && numberingFrames_) shownFrame_ = newestFrame_;
  if (advanced && firstFrame_ == FirstFrame::Rendered) firstFrame_ = FirstFrame::Shown;
}

void VideoPlayer::render() {
  if (!render_) return;
  if (export_.close_pending) {
    returnFrames();
    return;
  }
  // Keep the paused seek's first picture queued until its seek event has been
  // processed. A redraw cannot recover freshness evidence after consuming it.
  if (sleep_.holdsPicture(seeks_.started())) {
    giveBackFrames();
    return;
  }
  const bool update = mpv_render_context_update(render_) & MPV_RENDER_UPDATE_FRAME;
  if (!update && !framePending_) {
    giveBackFrames();
    return;
  }
  const bool requested = std::exchange(framePending_, false);
  mpv_render_frame_info info{};
  int infoResult = -1;
  if (displaySync_ || counting_ || sleep_.resumeSeeking() || numberingFrames_)
    infoResult = mpv_render_context_get_info(render_, {MPV_RENDER_PARAM_NEXT_FRAME_INFO, &info});
  // A redraw or repeat of the frame keeps its number.
  const bool newFrame = infoResult < 0 || ((info.flags & MPV_RENDER_FRAME_INFO_PRESENT) &&
                                            !(info.flags & (MPV_RENDER_FRAME_INFO_REDRAW |
                                                            MPV_RENDER_FRAME_INFO_REPEAT)));
  if (sleep_.resumeSeeking())
    sleep_.frameRendered(seeks_.count(), seeks_.started(), infoResult >= 0 && newFrame);
  if (!video_.valid() || landing_ || demand_ || (loading() && !firstFrameReady())) {
    // While opening, mpv can redraw the old file through an unused converter.
    // Consume these updates without drawing; playback-restart requests the
    // new file's first picture again, once its size is known.
    if (direct_) direct_->release(export_);
    int skip = 1, block = 0;
    export_.request = 0;
    const mpv_render_param exportParam{static_cast<mpv_render_param_type>(VIDEO_EXPORT_PARAM), &export_};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_SKIP_RENDERING, &skip},
        {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
        direct_ ? exportParam : mpv_render_param{MPV_RENDER_PARAM_INVALID, nullptr},
        {MPV_RENDER_PARAM_INVALID, nullptr},
    };
    mpv_render_context_render(render_, params);
    export_.release_count = 0;
    return;
  }

  const auto countFrame = [&](int rendered) {
    if (!counting_ || rendered < 0) return false;
    // An update can just redraw the old frame (subtitles/options, or a new
    // target with no frame queued) or repeat it for display sync. Count only
    // genuinely new queued video submissions.
    auto& t = timingState_;
    if (infoResult < 0) ++t.unknown;
    else if (info.flags & MPV_RENDER_FRAME_INFO_REDRAW) ++t.redraws;
    else if (info.flags & MPV_RENDER_FRAME_INFO_REPEAT) ++t.repeats;
    else if (info.flags & MPV_RENDER_FRAME_INFO_PRESENT) {
      ++t.frames;
      ++counts_.newFrames;
      return true;
    }
    else ++t.redraws;
    return false;
  };
  // A display-sync repeat still has to be consumed to clock the next
  // picture. Keep the texture and its version, even on the mipmap path.
  // A resize, subtitle change or other explicit redraw must still draw.
  if (displaySync_ && !requested && !loading() && sleep_.awake() && infoResult >= 0 &&
      (info.flags & MPV_RENDER_FRAME_INFO_REPEAT) && !(info.flags & MPV_RENDER_FRAME_INFO_REDRAW)) {
    countFrame(returnFrames());
    return;
  }
  const mpv_render_param exportParam{static_cast<mpv_render_param_type>(VIDEO_EXPORT_PARAM), &export_};
  // Frames done with go back to mpv with this call (its converter's buffers).
  if (direct_) direct_->release(export_);
  int block = 0;  // never stall the XR frame loop
  // Picture subtitles, or (not asked) the block parameter again, which mpv
  // reads once: an invalid one would end the list.
  subtitle_export* const subtitles =
      subtitles_.param(exportSubtitles(), subtitleCanvas_, pictureSubtitle_ ? 0 : height_);
  const mpv_render_param subtitleEntry =
      subtitles ? mpv_render_param{static_cast<mpv_render_param_type>(SUBTITLE_EXPORT_PARAM), subtitles}
                : mpv_render_param{MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block};
  bool counted = false;
  if (wantExport()) {
    // mpv hands the frame out, else (exported -1) draws nothing: it is drawn
    // below, from mpv's current frame. It only checks the target's size.
    export_.request = 1;
    export_.accept_q10c = direct_->acceptsQ10c() && (!sharpened_ || mipmaps_) && !compressedRefused_;
    export_.accept_q08c = direct_->acceptsQ08c() && !compressedRefused_;
    export_.exported = 0;
    mpv_opengl_fbo fbo{static_cast<int>(video_.backFramebuffer()), width_, height_, GL_SRGB8_ALPHA8};
    mpv_render_param params[] = {{MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
                                 exportParam,
                                 {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
                                 subtitleEntry,
                                 {MPV_RENDER_PARAM_INVALID, nullptr}};
    const int rendered = mpv_render_context_render(render_, params);
    export_.release_count = 0;
    if (subtitles) subtitlesTaken();
    if (export_.exported == VIDEO_EXPORT_NO_PICTURE) return;
    if (rendered >= 0 && export_.exported == 1) {
      if (!direct_->supported(export_)) {
        exportRefused_ = true;  // for this video: each try would cost a conversion
        std::printf("Video: mpv draws this video (its colour needs mpv's conversion)\n");
      }
      if (DirectFrame* frame = direct_->accept(export_)) {
        if (countFrame(rendered)) ++timingState_.direct;
        if (numberingFrames_) numberPicture(newFrame);
        showDirect(frame);
        sleep_.pictureShown();
        return;
      }
      // A decoder's Q10C or Q08C buffer: converted by mpv from the next frame on.
      if (export_.modifier != 0) compressedRefused_ = true;
      else exportRefused_ = true;
    } else if (rendered >= 0 && export_.exported == 2 &&
               ((directCurrent_ && directCurrent_->id() == export_.id) ||
                (directPending_ && directPending_->id() == export_.id))) {
      countFrame(rendered);  // the frame handed out last, still shown
      sleep_.pictureShown();
      if (firstFrameDue())
        firstFrame_ = directCurrent_ && directCurrent_->id() == export_.id ? FirstFrame::Shown
                                                                         : FirstFrame::Rendered;
      return;
    }
    // Drawn below as a redraw of what that call took: counted as that frame.
    countFrame(rendered);
    if (rendered >= 0) counted = true;
  }

  SharedImage& target = video_.back();
  mpv_opengl_fbo fbo{static_cast<int>(target.framebuffer()), width_, height_, GL_SRGB8_ALPHA8};
  int flipY = 0;  // texel row 0 = top of the image
  export_.request = 0;
  export_.exported = 0;
  mpv_render_param params[] = {
      {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
      {MPV_RENDER_PARAM_FLIP_Y, &flipY},
      {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
      subtitleEntry,
      direct_ ? exportParam : mpv_render_param{MPV_RENDER_PARAM_INVALID, nullptr},
      {MPV_RENDER_PARAM_INVALID, nullptr},
  };
  const int rendered = mpv_render_context_render(render_, params);
  export_.release_count = 0;
  if (subtitles) subtitlesTaken();
  if (export_.exported == VIDEO_EXPORT_NO_PICTURE) return;
  if (!counted) countFrame(rendered);
  // Shown only once mpv has drawn it: a failed render keeps the last frame.
  if (rendered < 0) return;
  sleep_.pictureShown();
  if (numberingFrames_) numberPicture(newFrame);
  if (pipelined_) {
    video_.deferSwap();
    if (direct_) direct_->hold(directPending_, false);
    directPending_ = nullptr;
    // the new video's first frame, shown from the next showRendered() on
    if (firstFrameDue()) firstFrame_ = FirstFrame::Rendered;
  } else {
    if (firstFrameDue()) firstFrame_ = FirstFrame::Shown;  // this was the new video's first frame
    video_.swap();
    if (direct_) direct_->hold(directCurrent_, false);
    directCurrent_ = nullptr;
    ++pictureVersion_;
  }
  if (mipmaps_) updateMipmaps(video_.newest());
}

void VideoPlayer::updateMipmaps(SharedImage* image) {
  if (!image || video_.mipmapsValid(image)) return;
  interop_->acquireForGl(*image);
  glGenerateTextureMipmap(image->glTexture());
  video_.setMipmapsValid(image);
}

bool VideoPlayer::prepareRead() {
  if (directCurrent_) return false;
  SharedImage* image = video_.current();
  if (!image) return false;
  interop_->acquireForGl(*image);
  updateMipmaps(image);
  return true;
}

bool VideoPlayer::prepareFullSizeRead() {
  if (directCurrent_) return false;
  SharedImage* image = video_.current();
  if (!image) return false;
  interop_->acquireForGl(*image);
  return true;
}

void VideoPlayer::logTiming(bool controlsVisible, bool previewBusy, bool xrRendering, bool xrFocused) {
  if (!timing_) return;
  auto& t = timingState_;
  const double now = nowSeconds();
  const auto resetInterval = [&] {
    t.since = now;
    t.frames = t.redraws = t.repeats = t.unknown = t.direct = 0;
    t.loops = t.controls = t.previews = t.xrFrames = t.xrFocused = 0;
  };
  if (path().empty() || t.since == 0) {
    resetInterval();
    return;
  }
  ++t.loops;
  t.controls += controlsVisible;
  t.previews += previewBusy;
  t.xrFrames += xrRendering;
  t.xrFocused += xrFocused;
  const double elapsed = now - t.since;
  if (elapsed < 2) return;
  if (spatialAvailable() && current_ && !playback_.paused)
    mpv_get_property_async(mpv_, kAudioTimingReply + loadRequest_, "ao-queue-timing", MPV_FORMAT_STRING);
  const auto delta = [](int64_t value, int64_t previous) -> long long {
    // mpv can reset counters. Do not turn a reset/unavailable value into a
    // negative drop count or mix the previous file into the new interval.
    return previous >= 0 && value >= previous ? value - previous : -1;
  };
  const double newFps = t.unknown ? std::numeric_limits<double>::quiet_NaN()
                                 : t.frames / elapsed;
  std::printf("[video-timing] file=%llu %dx%d %s %s hw=%s pos=%.1f source_fps=%.2f "
              "speed=%.2f span=%.2fs new_fps=%.1f redraw=%d repeat=%d "
              "vo_drop_delta=%lld vo_drop_total=%lld decoder_drop_delta=%lld "
              "decoder_drop_total=%lld av_sync_ms=%.1f cache_s=%.1f "
              "paused=%d buffering=%d seeking=%d loading=%d eof=%d "
              "controls_pct=%.0f preview_busy_pct=%.0f xr_render_pct=%.0f xr_focused_pct=%.0f "
              "direct=%d\n",
              static_cast<unsigned long long>(t.file), width_, height_,
              playback_.videoCodec.c_str(), playback_.pixelFormat.c_str(), counts_.decoder.c_str(),
              playback_.position, playback_.fps, playback_.speed, elapsed, newFps, t.redraws, t.repeats,
              delta(counts_.voDrops, t.lastVoDrops), static_cast<long long>(counts_.voDrops),
              delta(counts_.decoderDrops, t.lastDecoderDrops),
              static_cast<long long>(counts_.decoderDrops),
              t.avSync * 1000, t.cacheSeconds, playback_.paused, t.buffering, t.seeking,
              loading(), playback_.endReached, 100.0 * t.controls / t.loops,
              100.0 * t.previews / t.loops, 100.0 * t.xrFrames / t.loops,
              100.0 * t.xrFocused / t.loops, t.direct);
  std::fflush(stdout);
  t.lastVoDrops = counts_.voDrops;
  t.lastDecoderDrops = counts_.decoderDrops;
  resetInterval();
}
