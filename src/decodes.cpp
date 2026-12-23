// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "decodes.h"

#include <utility>

void describeDecodes(Decodes& out, const std::string& hwdec, bool standalone, bool hardwareAv1) {
  using Path = DecodeLimits::Path;
  auto limits = std::make_shared<DecodeLimits>();
  const bool iris = standalone && (hwdec == "v4l2m2m" || hwdec == "v4l2m2m-copy");
  const bool software = hwdec == "no" || (standalone && !iris);
  // A desktop hardware preference doesn't prove the GPU takes a given
  // profile. mpv can choose software there. Keep software budgets separate.
  const auto path = software ? Path::Software : iris ? Path::Hardware : Path::Automatic;
  const int width = software ? 3840 : 8192, height = software ? 2160 : 4320;
  auto& video = limits->video;
  video.push_back({"h264", {"baseline", "constrainedbaseline", "main", "high", "constrainedhigh"},
                   8, width, height, 60, path});
  const bool main10 = !iris || hwdec == "v4l2m2m";
  video.push_back({"hevc", {"main", "main10"}, main10 ? 10 : 8, width, height, 60, path});
  if (!main10)
    video.push_back({"hevc", {"main", "main10"}, 10, 1920, 1080, 60, Path::Software});
  if (iris && hardwareAv1)
    video.push_back({"av1", {"main", "0"}, 8, width, height, 60, Path::Hardware});
  if (standalone || software)
    video.push_back({"av1", {"main", "0"}, 10, 1920, 1080, 60, Path::Software});
  else
    video.push_back({"av1", {"main", "0"}, 10, width, height, 60, path});
  // VP9 on the headset deliberately runs in software.
  video.push_back({"vp9", {"0", "2", "profile0", "profile2"}, 10,
                   standalone ? 3840 : width, standalone ? 2160 : height, 60,
                   standalone ? Path::Software : path});
  for (auto codec : {"mpeg1video", "mpeg2video", "mpeg4", "msmpeg4", "msmpeg4v3", "vc1", "vp8", "wmv3", "theora"})
    video.push_back({codec, {}, 8, 1920, 1080, 60, Path::Software});
  limits->containers = {"mkv", "matroska", "mp4", "mov", "m4v", "webm", "avi", "asf", "wmv",
                        "mpeg", "mpegts", "mpegps", "m2ts", "ts", "vob", "ogg", "flv"};
  limits->audio = {"aac", "ac3", "eac3", "truehd", "dca", "dts", "dtshd", "flac", "alac", "mp3",
                   "mp2", "vorbis", "opus", "pcm", "pcm_s16le", "pcm_s24le", "wmapro", "wmav2"};
  limits->audioChannels = 8;
  limits->subtitles = {"srt", "subrip", "ass", "ssa", "vtt", "webvtt", "mov_text", "tx3g",
                       "pgs", "sup", "hdmv_pgs_subtitle", "vobsub", "dvd_subtitle", "dvdsub"};
  limits->pq = limits->hlg = true;
  limits->dolbyVisionBase = {7, 8};
  out.limits = std::move(limits);
}
