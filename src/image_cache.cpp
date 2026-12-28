// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_images.h"

#include "media_server.h"
#include "movietv.h"
#include "frame_scaler.h"
#include "file_util.h"

#include <cairo.h>
#include <curl/curl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <librsvg/rsvg.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/log.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <variant>

namespace fs = std::filesystem;
using Kind = ImageCache::Kind;

namespace {

constexpr int kTiers[] = {256, 512, 1024, 2048};  // widths of the sized copies
constexpr int kDownloaders = 3;
constexpr int kResizers = 2;
constexpr size_t kMaxDownload = 64u << 20;
constexpr uintmax_t kServerDiskBudget = uintmax_t{3} << 30;
constexpr uintmax_t kRelayDiskBudget = 500u << 20;
// Left free on the drive by prefetches, for saved places and an update of the app.
constexpr uintmax_t kSpareSpace = uintmax_t{1} << 30;
constexpr int kMaxSide = 16384;  // larger originals are not decoded
constexpr auto kOfflinePause = std::chrono::seconds(30);
constexpr const char* kJpegQuality = "90";

// Image caches stopped whose workers are not yet gone.
std::mutex stoppingMutex;
std::condition_variable stopped;
int stopping = 0;
int clearing = 0;

const char* folderOf(Kind kind) {
  switch (kind) {
    case Kind::Cover: return "covers";
    case Kind::Performer: return "performers";
    default: return "studios";
  }
}

char letterOf(Kind kind) {
  switch (kind) {
    case Kind::Cover: return 'c';
    case Kind::Performer: return 'p';
    case Kind::Studio: return 's';
    case Kind::Poster: return 'v';
    case Kind::Landscape: return 'l';
    case Kind::Backdrop: return 'b';
  }
  return '?';
}

bool plainName(const std::string& s) {
  return !s.empty() && s.size() <= 64 &&
         std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isalnum(c); });
}

std::string hashOf(const std::string& text) {
  char hex[17];
  std::snprintf(hex, sizeof(hex), "%016zx", std::hash<std::string>()(text));
  return hex;
}

// The URL's t (Stash's image version), else a hash of the URL.
std::string versionOf(const std::string& url) {
  for (const char* key : {"?t=", "&t="}) {
    const size_t pos = url.find(key);
    if (pos == std::string::npos) continue;
    const size_t start = pos + 3;
    const std::string t = url.substr(start, url.find_first_of("&#", start) - start);
    if (plainName(t)) return t;
  }
  return hashOf(url);
}

// Stash's placeholder for an object without an image.
bool isPlaceholder(const std::string& url) { return url.find("default=true") != std::string::npos; }

int tierFor(int width) {
  for (int t : kTiers)
    if (t >= width) return t;
  return kTiers[std::size(kTiers) - 1];
}

// One image at one size, for the workers.
struct Job {
  Kind kind = Kind::Cover;
  std::string id, version, url;
  int tier = 0;
  int height = 0;     // server-sized images: height for this tier
  int width = 0;      // a cover: the width shown, which the copy in memory fits (fitCover())
  bool crop = false;  // a 3D video's cover: its left eye if it is a raw frame
  int videoWidth = 0, videoHeight = 0;
  bool prefetch = false;

  std::string entry() const { return std::string(1, letterOf(kind)) + "/" + id; }
  std::string image() const { return entry() + "@" + version; }  // the downloaded file
  std::string picture() const {
    if (!crop) return image();
    // The same server artwork can appear on different video versions.
    // Only one might match the raw frame dimensions.
    if (kind == Kind::Cover) return image() + "/l";
    return image() + "/l" + std::to_string(videoWidth) + "x" + std::to_string(videoHeight);
  }
  std::string key() const {
    return picture() + "#" + std::to_string(tier) + (width ? "/" + std::to_string(width) : "");
  }
};

enum class Format { Unknown, Jpeg, Png, Webp, Gif, Svg, Jxl };

Format sniff(const std::string& d) {
  auto at = [&](size_t pos, const char* magic, size_t n) {
    return d.size() >= pos + n && std::memcmp(d.data() + pos, magic, n) == 0;
  };
  if (at(0, "\xFF\xD8\xFF", 3)) return Format::Jpeg;
  if (at(0, "\x89PNG", 4)) return Format::Png;
  if (at(0, "RIFF", 4) && at(8, "WEBP", 4)) return Format::Webp;
  if (at(0, "GIF8", 4)) return Format::Gif;
  if (at(0, "\xFF\x0A", 2) || at(0, "\0\0\0\x0CJXL ", 8)) return Format::Jxl;
  size_t i = at(0, "\xEF\xBB\xBF", 3) ? 3 : 0;
  while (i < d.size() && std::isspace(static_cast<unsigned char>(d[i]))) ++i;
  if (i < d.size() && d[i] == '<' && d.substr(0, 4096).find("<svg") != std::string::npos)
    return Format::Svg;
  return Format::Unknown;
}

// Stash's covers and portraits are photos; an SVG in their place is its
// placeholder for a scene or performer without an image (only studios have
// SVG logos).
Format formatOf(const std::string& data, Kind kind) {
  const Format f = sniff(data);
  return f == Format::Svg && kind != Kind::Studio ? Format::Unknown : f;
}

const char* extensionOf(Format f) {
  switch (f) {
    case Format::Jpeg: return "jpg";
    case Format::Png: return "png";
    case Format::Webp: return "webp";
    case Format::Gif: return "gif";
    case Format::Svg: return "svg";
    case Format::Jxl: return "jxl";
    default: return "bin";
  }
}

AVCodecID codecOf(Format f) {
  switch (f) {
    case Format::Jpeg: return AV_CODEC_ID_MJPEG;
    case Format::Png: return AV_CODEC_ID_PNG;
    case Format::Webp: return AV_CODEC_ID_WEBP;
    case Format::Gif: return AV_CODEC_ID_GIF;
    case Format::Jxl: return AV_CODEC_ID_JPEGXL;
    default: return AV_CODEC_ID_NONE;
  }
}

// A JPEG's size from its frame header, without decoding it.
bool jpegSize(const std::string& d, int& width, int& height) {
  auto byte = [&](size_t i) { return static_cast<unsigned>(static_cast<unsigned char>(d[i])); };
  size_t i = 2;
  while (i + 9 < d.size()) {
    if (byte(i) != 0xFF) return false;
    const unsigned marker = byte(i + 1);
    if (marker == 0xFF) {
      ++i;
      continue;
    }
    if (marker == 0x01 || (marker >= 0xD0 && marker <= 0xD8)) {
      i += 2;
      continue;
    }
    if (marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 && marker != 0xC8 && marker != 0xCC) {
      height = static_cast<int>(byte(i + 5) << 8 | byte(i + 6));
      width = static_cast<int>(byte(i + 7) << 8 | byte(i + 8));
      return width > 0 && height > 0;
    }
    i += 2 + (byte(i + 2) << 8 | byte(i + 3));
  }
  return false;
}

bool readFile(const fs::path& path, std::string& data) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  data.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
  return !in.bad() && !data.empty();
}

// Through a temporary file renamed over the target, so a crash never leaves
// half a file under the real name.
bool writeFile(const fs::path& path, const std::string& data) {
  std::error_code ec;
  fs::create_directories(path.parent_path(), ec);
  fs::path temp = path;
  temp += ".tmp";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) {
      fs::remove(temp, ec);
      return false;
    }
  }
  fs::rename(temp, path, ec);
  if (!ec) return true;
  fs::remove(temp, ec);
  return false;
}

// A picture in cairo's premultiplied ARGB32 (BGRA bytes), top row first.
struct Picture {
  int width = 0, height = 0;
  bool transparent = false;
  std::vector<uint32_t> pixels;
};

// A decoded image for swscale: FFmpeg's frame, or gdk-pixbuf's pixels
// (straight BGRA, padded for swscale's reads) wrapped in one.
struct Source {
  AVFrame* frame = nullptr;
  std::vector<uint32_t> pixels;
  Source() = default;
  Source(const Source&) = delete;
  Source& operator=(const Source&) = delete;
  ~Source() { av_frame_free(&frame); }
};

AVFrame* wrapBgra(std::vector<uint32_t>& pixels, int width, int height) {
  AVFrame* frame = av_frame_alloc();
  if (!frame) return nullptr;
  frame->data[0] = reinterpret_cast<uint8_t*>(pixels.data());
  frame->linesize[0] = width * 4;
  frame->width = width;
  frame->height = height;
  frame->format = AV_PIX_FMT_BGRA;
  return frame;
}

// The first picture of an image file (decodeStill), unless it is too large.
AVFrame* decodeFFmpeg(const std::string& data, Format format, int lowres) {
  AVFrame* frame = decodeStill(reinterpret_cast<const uint8_t*>(data.data()), data.size(),
                               codecOf(format), lowres);
  if (frame && (frame->width > kMaxSide || frame->height > kMaxSide)) av_frame_free(&frame);
  return frame;
}

// Whatever FFmpeg cannot read (e.g. an animated WebP), through gdk-pixbuf.
bool decodePixbuf(const std::string& data, Source& source) {
  GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
  const bool loaded =
      gdk_pixbuf_loader_write(loader, reinterpret_cast<const guchar*>(data.data()), data.size(),
                              nullptr) &&
      gdk_pixbuf_loader_close(loader, nullptr);
  GdkPixbuf* pixbuf = loaded ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;
  const int w = pixbuf ? gdk_pixbuf_get_width(pixbuf) : 0;
  const int h = pixbuf ? gdk_pixbuf_get_height(pixbuf) : 0;
  const bool ok = w > 0 && h > 0 && w <= kMaxSide && h <= kMaxSide &&
                  gdk_pixbuf_get_bits_per_sample(pixbuf) == 8 && gdk_pixbuf_get_n_channels(pixbuf) >= 3;
  if (ok) {
    const int channels = gdk_pixbuf_get_n_channels(pixbuf);
    const int stride = gdk_pixbuf_get_rowstride(pixbuf);
    const bool alpha = gdk_pixbuf_get_has_alpha(pixbuf);
    const guchar* pixels = gdk_pixbuf_get_pixels(pixbuf);
    source.pixels.assign(static_cast<size_t>(w) * h + 64, 0);
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        const guchar* p = pixels + static_cast<size_t>(y) * stride + x * channels;
        const uint32_t a = alpha ? p[3] : 255;
        source.pixels[static_cast<size_t>(y) * w + x] =
            a << 24 | uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2];
      }
    source.frame = wrapBgra(source.pixels, w, h);
  }
  g_object_unref(loader);
  return ok && source.frame;
}

bool decode(const std::string& data, Format format, int lowres, Source& source) {
  source.frame = decodeFFmpeg(data, format, lowres);
  if (!source.frame && lowres > 0) source.frame = decodeFFmpeg(data, format, 0);
  return source.frame || decodePixbuf(data, source);
}

// Converts the left `srcWidth` columns of a frame to BGRA at the given size
// (Lanczos when it shrinks).
bool convert(const AVFrame* frame, int srcWidth, int width, int height, std::vector<uint32_t>& pixels) {
  const bool scaled = width != srcWidth || height != frame->height;
  const int flags = scaled ? SWS_LANCZOS | SWS_ACCURATE_RND | SWS_FULL_CHR_H_INT | SWS_FULL_CHR_H_INP
                           : SWS_BICUBIC;
  SwsContext* sws = frameScaler(nullptr, frame, srcWidth, width, height, AV_PIX_FMT_BGRA, flags);
  if (!sws) return false;
  const bool ok = scaleInto(sws, frame, width, height, pixels);
  sws_freeContext(sws);
  return ok;
}

void premultiply(std::vector<uint32_t>& pixels) {
  for (uint32_t& p : pixels) {
    const uint32_t a = p >> 24;
    if (a == 255) continue;
    auto mul = [a](uint32_t c) { return (c * a + 127) / 255; };
    p = a << 24 | mul(p >> 16 & 255) << 16 | mul(p >> 8 & 255) << 8 | mul(p & 255);
  }
}

// Lanczos overshoots; a premultiplied colour may not exceed its alpha.
void clampToAlpha(std::vector<uint32_t>& pixels) {
  for (uint32_t& p : pixels) {
    const uint32_t a = p >> 24;
    if (a == 255) continue;
    p = a << 24 | std::min(p >> 16 & 255, a) << 16 | std::min(p >> 8 & 255, a) << 8 | std::min(p & 255, a);
  }
}

// The left `srcWidth` columns of a decoded image at width × height.
bool makePicture(const AVFrame* frame, int srcWidth, int width, int height, Picture& out) {
  const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(frame->format));
  out.width = width;
  out.height = height;
  out.transparent = false;
  if (!desc || !(desc->flags & (AV_PIX_FMT_FLAG_ALPHA | AV_PIX_FMT_FLAG_PAL)))
    return convert(frame, srcWidth, width, height, out.pixels);
  // With alpha: converted at full size first, to see whether any of it is
  // see-through, and so see-through pixels are premultiplied before scaling
  // (else their hidden colour bleeds into the edges).
  std::vector<uint32_t> full;
  if (!convert(frame, srcWidth, srcWidth, frame->height, full)) return false;
  out.transparent = std::any_of(full.begin(), full.end(), [](uint32_t p) { return p >> 24 != 255; });
  if (out.transparent) premultiply(full);
  if (width == srcWidth && height == frame->height) {
    out.pixels = std::move(full);
    return true;
  }
  full.resize(full.size() + 64);  // swscale may read past the last row
  AVFrame* wrapped = wrapBgra(full, srcWidth, frame->height);
  const bool ok = wrapped && convert(wrapped, srcWidth, width, height, out.pixels);
  av_frame_free(&wrapped);
  if (ok && out.transparent) clampToAlpha(out.pixels);
  return ok;
}

// An SVG logo drawn `width` pixels wide.
bool renderSvg(const std::string& data, int width, Picture& out) {
  GError* error = nullptr;
  RsvgHandle* svg = rsvg_handle_new_from_data(reinterpret_cast<const guint8*>(data.data()),
                                              data.size(), &error);
  if (!svg) {
    g_clear_error(&error);
    return false;
  }
  rsvg_handle_set_dpi(svg, 96);
  double w = 0, h = 0;
  if (!rsvg_handle_get_intrinsic_size_in_pixels(svg, &w, &h) || w <= 0 || h <= 0) {
    gboolean hasViewBox = FALSE;
    RsvgRectangle viewBox{};
    rsvg_handle_get_intrinsic_dimensions(svg, nullptr, nullptr, nullptr, nullptr, &hasViewBox,
                                         &viewBox);
    w = hasViewBox && viewBox.width > 0 ? viewBox.width : 1;
    h = hasViewBox && viewBox.height > 0 ? viewBox.height : 1;
  }
  out.width = width;
  out.height = std::clamp(static_cast<int>(std::lround(width * h / w)), 1, 4 * width);
  cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, out.width, out.height);
  cairo_t* cr = cairo_create(surface);
  const RsvgRectangle viewport{0, 0, double(out.width), double(out.height)};
  const bool ok = rsvg_handle_render_document(svg, cr, &viewport, &error);
  cairo_destroy(cr);
  cairo_surface_flush(surface);
  if (ok && cairo_surface_status(surface) == CAIRO_STATUS_SUCCESS) {
    const unsigned char* bytes = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    out.pixels.resize(static_cast<size_t>(out.width) * out.height);
    for (int y = 0; y < out.height; ++y)
      std::memcpy(&out.pixels[static_cast<size_t>(y) * out.width], bytes + static_cast<size_t>(y) * stride,
                  static_cast<size_t>(out.width) * 4);
    clampToAlpha(out.pixels);  // SVG filters can overshoot too
    out.transparent =
        std::any_of(out.pixels.begin(), out.pixels.end(), [](uint32_t p) { return p >> 24 != 255; });
  }
  g_clear_error(&error);
  cairo_surface_destroy(surface);
  g_object_unref(svg);
  return ok && !out.pixels.empty();
}

// Makes the copy of an original for a job: its left eye if it is a 3D
// video's raw frame, at most job.tier wide, never enlarged. `full` tells
// that it kept the original's (or eye's) width.
bool sizeOriginal(const std::string& data, const Job& job, Picture& out, bool& full) {
  const Format format = formatOf(data, job.kind);
  if (format == Format::Svg) {
    full = false;
    return renderSvg(data, job.tier, out);
  }
  if (format == Format::Unknown) return false;
  auto isRawFrame = [&](int w, int h) {
    return job.crop && w == job.videoWidth && h == job.videoHeight && w >= 2;
  };
  // A big JPEG decodes shrunk by a power of two, to no less than twice the
  // copy's width; Lanczos does the rest.
  int width = 0, height = 0, lowres = 0;
  if (format == Format::Jpeg && jpegSize(data, width, height)) {
    if (width > kMaxSide || height > kMaxSide) return false;
    const int eye = isRawFrame(width, height) ? width / 2 : width;
    const int target = std::min(eye, job.tier);
    while (lowres < 3 && (eye >> (lowres + 1)) >= 2 * target) ++lowres;
  }
  Source source;
  if (!decode(data, format, lowres, source)) return false;
  const AVFrame* frame = source.frame;
  if (frame->width != (width + (1 << lowres) - 1) >> lowres) {  // shrunk otherwise, or not at all
    width = frame->width;
    height = frame->height;
  }
  const bool crop = isRawFrame(width, height);
  const int srcWidth = crop ? frame->width / 2 : frame->width;
  const int eye = crop ? width / 2 : width;
  full = eye <= job.tier;
  const int outWidth = full ? eye : job.tier;
  const int outHeight =
      full ? height : std::clamp(static_cast<int>(std::lround(double(height) * job.tier / eye)), 1, kMaxSide);
  // Exactly the decoded size when nothing shrinks (e.g. a JPEG shrunk
  // to precisely the copy's width).
  if (srcWidth == outWidth && std::abs(frame->height - outHeight) <= 1)
    return makePicture(frame, srcWidth, srcWidth, frame->height, out);
  return makePicture(frame, srcWidth, outWidth, outHeight, out);
}

// A cover's copy in memory, sized from its tier's to just cover the 16:9
// picture a view draws `width` pixels wide (kept whole, the view crops it):
// painted at its own size, it costs a fraction of what scaling the tier's
// costs, again with every strip of a scrolling list (Lanczos is also
// sharper).
bool fitCover(int width, Picture& p) {
  if (width <= 0) return true;
  const int w = std::max(width, static_cast<int>(std::ceil(width * 9.0 / 16 * p.width / p.height)));
  if (w == p.width) return true;
  const int h =
      std::clamp(static_cast<int>(std::ceil(double(p.height) * w / p.width - 0.01)), 1, kMaxSide);
  p.pixels.resize(p.pixels.size() + 64);  // swscale may read past the last row
  AVFrame* frame = wrapBgra(p.pixels, p.width, p.height);
  Picture out;
  out.width = w;
  out.height = h;
  out.transparent = p.transparent;
  const bool ok = frame && convert(frame, p.width, w, h, out.pixels);
  av_frame_free(&frame);
  if (!ok) return false;
  if (out.transparent) clampToAlpha(out.pixels);
  p = std::move(out);
  return true;
}

// A copy, as made by sizeOriginal, read back for display.
bool decodeCopy(const std::string& data, Picture& out) {
  Source source;
  return decode(data, sniff(data), 0, source) &&
         makePicture(source.frame, source.frame->width, source.frame->width, source.frame->height, out);
}

}  // namespace

bool encodeJpeg(const std::vector<uint32_t>& pixels, int width, int height, std::string& out) {
  GdkPixbuf* pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
  if (!pixbuf) return false;
  guchar* rows = gdk_pixbuf_get_pixels(pixbuf);
  const int stride = gdk_pixbuf_get_rowstride(pixbuf);
  for (int y = 0; y < height; ++y) {
    guchar* row = rows + static_cast<size_t>(y) * stride;
    for (int x = 0; x < width; ++x) {
      const uint32_t c = pixels[static_cast<size_t>(y) * width + x];
      row[3 * x] = c >> 16 & 255;
      row[3 * x + 1] = c >> 8 & 255;
      row[3 * x + 2] = c & 255;
    }
  }
  gchar* buffer = nullptr;
  gsize size = 0;
  const bool ok = gdk_pixbuf_save_to_buffer(pixbuf, &buffer, &size, "jpeg", nullptr, "quality",
                                            kJpegQuality, nullptr);
  if (ok) out.assign(buffer, size);
  g_free(buffer);
  g_object_unref(pixbuf);
  return ok;
}

namespace {

cairo_status_t appendBytes(void* target, const unsigned char* data, unsigned int length) {
  static_cast<std::string*>(target)->append(reinterpret_cast<const char*>(data), length);
  return CAIRO_STATUS_SUCCESS;
}

bool encodePng(const Picture& p, std::string& out) {
  cairo_surface_t* surface = cairo_image_surface_create_for_data(
      reinterpret_cast<unsigned char*>(const_cast<uint32_t*>(p.pixels.data())), CAIRO_FORMAT_ARGB32,
      p.width, p.height, p.width * 4);
  const bool ok = cairo_surface_write_to_png_stream(surface, appendBytes, &out) == CAIRO_STATUS_SUCCESS;
  cairo_surface_destroy(surface);
  return ok;
}

int stopWhenQuitting(void* quit, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<std::atomic<bool>*>(quit)->load() ? 1 : 0;
}

// Name parts of a cached file: "<id>-<version>.<ext>" for an original,
// "<id>-<version>[-l]-<width>[f].<ext>" for a copy.
std::vector<std::string> nameParts(const std::string& name) {
  std::vector<std::string> parts;
  const std::string stem = name.substr(0, name.find('.'));
  size_t start = 0;
  while (true) {
    const size_t dash = stem.find('-', start);
    parts.push_back(stem.substr(start, dash - start));
    if (dash == std::string::npos) break;
    start = dash + 1;
  }
  return parts;
}

// Whether version a is newer than b (Stash's are Unix times).
bool newer(const std::string& a, const std::string& b) {
  return a.size() != b.size() ? a.size() > b.size() : a > b;
}

}  // namespace

bool decodeJpeg(const std::string& data, std::vector<uint32_t>& pixels, int& width, int& height) {
  Picture p;
  if (!decodeCopy(data, p)) return false;
  pixels = std::move(p.pixels);
  width = p.width;
  height = p.height;
  return true;
}

bool decodePreviewJpeg(const std::string& data, std::vector<uint32_t>& pixels,
                       int& width, int& height) {
  int w, h;
  if (data.size() > (1u << 20) || sniff(data) != Format::Jpeg || !jpegSize(data, w, h) ||
      w > kMaxSide || h > kMaxSide || w * h > 1280 * 1280)
    return false;
  return decodeJpeg(data, pixels, width, height) && width == w && height == h;
}

bool PreviewSheet::decode(const std::string& jpeg, int width, int height, int occupiedHeight) {
  frame_.reset();
  int w, h;
  if (jpeg.size() > (4u << 20) || sniff(jpeg) != Format::Jpeg || !jpegSize(jpeg, w, h) ||
      w != width || (h != height && h != occupiedHeight) || w > kMaxSide || h > kMaxSide ||
      w * h > kMaxPixels || jpeg.compare(jpeg.size() - 2, 2, "\xff\xd9") != 0)
    return false;
  std::shared_ptr<AVFrame> frame(decodeFFmpeg(jpeg, Format::Jpeg, 0), [](AVFrame* f) { av_frame_free(&f); });
  if (!frame || frame->width != w || frame->height != h) return false;
  frame_ = std::move(frame);
  return true;
}

bool PreviewSheet::cell(int x, int y, int width, int height, std::vector<uint32_t>& pixels) const {
  if (!frame_ || x < 0 || y < 0 || width <= 0 || height <= 0 ||
      x > frame_->width - width || y > frame_->height - height || width * height > 1280 * 1280)
    return false;
  AVFrame view = *frame_;
  view.crop_left = x;
  view.crop_top = y;
  view.crop_right = view.width - x - width;
  view.crop_bottom = view.height - y - height;
  return av_frame_apply_cropping(&view, AV_FRAME_CROP_UNALIGNED) == 0 &&
         view.width == width && view.height == height && convert(&view, width, width, height, pixels);
}

namespace {

struct ImageFiles {
  struct File {
    fs::file_time_type used;
    uintmax_t bytes;
    fs::path path;
  };
  std::vector<File> files;
  uintmax_t total = 0;

  void add(const fs::path& dir);
  void trim(uintmax_t budget, size_t first = 0);
};

void ImageFiles::add(const fs::path& dir) {
  std::error_code ec, e;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    if (!fs::is_regular_file(it->symlink_status(e))) continue;
    if (it->path().extension() == ".tmp") {
      fs::remove(it->path(), e);
      continue;
    }
    File f{it->last_write_time(e), it->file_size(e), it->path()};
    if (e) continue;
    total += f.bytes;
    files.push_back(std::move(f));
  }
}

// Leave room for new pictures so the next write needn't trim again.
void ImageFiles::trim(uintmax_t budget, size_t first) {
  std::error_code e;
  if (total <= budget) return;
  const auto older = [](const File& a, const File& b) { return a.used < b.used; };
  std::sort(files.begin(), files.begin() + first, older);
  std::sort(files.begin() + first, files.end(), older);
  for (const File& f : files) {
    if (total <= budget / 10 * 9) break;
    if (fs::remove(f.path, e)) total -= f.bytes;
  }
}

}  // namespace

uintmax_t trimImageFiles(const fs::path& dir, uintmax_t budget) {
  ImageFiles files;
  files.add(dir);
  files.trim(budget);
  return files.total;
}

struct ImageCache::State {
  // A sized copy on disk.
  struct DiskCopy {
    bool crop = false;
    int width = 0;
    bool full = false;  // as wide as the original (or its eye): serves every wider tier
    std::string file;
  };
  // What the disk holds for one scene, performer or studio: one version.
  struct DiskEntry {
    std::string version;
    std::string original;  // file name, empty if not downloaded
    std::vector<DiskCopy> copies;
  };
  // One image's download, from the first job that needs it until it is on
  // disk or dropped.
  struct Download {
    enum class Stage {
      Prefetch,  // queued for prefetch(): goes when no wanted one waits
      Wanted,    // queued for want()
      Fetching,  // a downloader is on it
    };
    Stage stage = Stage::Prefetch;
    Job job;  // the first that needed it
    std::vector<Job> jobs;  // those waiting for it
  };
  // An image that could not be had this session (no image, a failed
  // download, an unreadable file): kept by its key alone, so it is never
  // fetched again.
  struct Failed {};
  // A copy made for display.
  struct Result {
    std::string picture, key;
    bool full = false;
    int fitted = 0;  // Job::width
    Picture pixels;
  };
  // A surface in memory, GL thread only.
  struct Copy {
    cairo_surface_t* surface = nullptr;
    int width = 0;
    bool full = false;
    int fitted = 0;  // the cover's width shown that it was made for (fitCover())
    size_t bytes = 0;
    uint64_t used = 0;
  };

  // Server-sized images need just one file per request. No local tiers,
  // separate download queue or original to keep alongside the copy.
  struct ServerSized {
    MovieTvPictures pictures;
    uintmax_t diskBudget = 0;
    std::mutex writes;  // workers only: serializes writes and trims
    uintmax_t bytes = 0;
    std::atomic<bool> cancel{false};  // clear or stop
    enum class Clear { Idle, Pending, Running };
    Clear clear = Clear::Idle;  // under State::mutex
  };
  std::optional<ServerSized> sized;
  fs::path root;
  const MediaServer* kind = nullptr;  // Stash or XBVR only
  size_t budget = kMemoryBudget;
  StashAddress address;
  std::string apiKey;
  std::vector<std::thread> threads;
  std::atomic<bool> quit{false};
  // Wanted images whose download was dropped while Stash could not be
  // reached: the next want() asks for them again, even the same.
  std::atomic<bool> wantedDropped{false};
  std::once_flag scanned;

  // Originals and local copies share one allowance. Workers only, except
  // for the byte count used to decide whether to offer more covers.
  std::mutex diskMutex;
  std::map<std::string, DiskEntry> disk;  // by Job::entry()
  std::atomic<uintmax_t> diskBytes{0};
  uintmax_t diskBudget() const { return kind ? kServerDiskBudget : kRelayDiskBudget; }
  // Stop before a trim could evict a cover to make room for a prefetch.
  bool prefetchSpace() const { return diskBytes < diskBudget() * 3 / 4; }

  std::mutex mutex;  // guards the members below up to the GL thread's
  std::condition_variable resizeWake, downloadWake;
  std::deque<Job> wanted, prefetching;
  std::set<std::string> wantedKeys;  // Job::key() of the last want()
  // Work key → the Job::key() a resizer is on; none when it prefetches.
  std::map<std::string, std::optional<std::string>> busy;
  std::map<std::string, std::variant<Download, Failed>> downloads;  // by Job::image()
  // The queued downloads' images in the order they go, by stage: Wanted, Prefetch.
  std::deque<std::string> wantedDownloads, prefetchDownloads;
  std::chrono::steady_clock::time_point offlineUntil;
  size_t fetching = 0;
  // For update(): the copies made, and the images that failed (each once).
  std::vector<Result> finished;
  std::vector<std::string> failures;
  // A picture host that didn't answer: skip just this image until it
  // leaves the wanted set. Another visit can then try it again.
  std::set<std::string> unavailable;

  // GL thread only.
  std::map<std::string, std::vector<Copy>> memory;  // by Job::picture()
  std::set<std::string> failed;                     // by Job::image(), from failures
  std::set<std::string> shownUnavailable;
  std::vector<Request> wantedRequests;
  size_t memoryBytes = 0;
  uint64_t clock = 0;

  fs::path originalPath(Kind kind, const std::string& file) const {
    return root / "originals" / folderOf(kind) / file;
  }
  fs::path copyPath(Kind kind, const std::string& file) const {
    return root / "copies" / folderOf(kind) / file;
  }

  bool makeJob(const Request& r, bool prefetch, Job& job) const;
  // With server sizing, the full image and its left eye share the same disk write.
  std::string workKey(const Job& job) const { return sized ? job.image() : job.picture(); }
  const Copy* best(const std::string& picture, int width) const;
  bool satisfied(const Job& job) const;
  void evict();
  void releaseMemory();

  void scan();
  void readIndex();
  void trimDisk(bool startup = false);
  void removeFile(const fs::path& file);
  bool saveOriginal(const Job& job, const std::string& file, const std::string& data);
  bool findCopy(const Job& job, DiskCopy& copy);
  std::string findOriginal(const Job& job);
  bool takeJob(Job& job);
  void resizeLoop();
  std::optional<Result> loadSized(const Job& job, MovieTvPictures::Fetch& fetch);
  void process(const Job& job);
  bool joinDownload(const Job& job);
  void queueDownload(const Job& job);
  void dropUnwanted();
  void dropPrefetches();
  bool takeDownload(Job& job);
  std::vector<Job> endDownload(const std::string& image);
  bool failedImage(const std::string& image) const;
  void failImage(const Job& job);
  void downloadLoop();
};

int ImageCache::Request::height() const {
  if (width <= 0 || width > kMaxSide) return 0;
  if (kind == Kind::Poster) return (width * 3 + 1) / 2;
  if (kind == Kind::Landscape || kind == Kind::Backdrop) return (width * 9 + 8) / 16;
  return 0;
}

bool ImageCache::State::makeJob(const Request& r, bool prefetch, Job& job) const {
  if (r.url.empty()) return false;
  job.kind = r.kind;
  const bool serverSized =
      r.kind == Kind::Poster || r.kind == Kind::Landscape || r.kind == Kind::Backdrop;
  if (serverSized != sized.has_value()) return false;
  if (sized) {
    const int height = r.height();
    if (!height || height > kMaxSide || r.url.size() < 2 || r.url.front() != '/' ||
        r.url[1] == '/' || r.url.find_first_of("\\\r\n\0", 0, 4) != std::string::npos)
      return false;
    job.id = hashOf(r.url);
    job.version = std::to_string(r.width);
    job.tier = r.width;
    job.height = height;
  } else {
    if ((kind && isPlaceholder(r.url)) || !plainName(r.id)) return false;
    job.id = r.id;
    job.version = kind ? versionOf(r.url) : r.id;
    job.tier = tierFor(r.width);
    job.width = r.kind == Kind::Cover && !prefetch ? r.width : 0;
  }
  job.url = r.url;
  job.crop = (sized || (kind && r.kind == Kind::Cover)) && r.stereo &&
             r.videoWidth > 0 && r.videoHeight > 0;
  job.videoWidth = r.videoWidth;
  job.videoHeight = r.videoHeight;
  job.prefetch = prefetch;
  return true;
}

// ---- GL thread ----

ImageCache::ImageCache(fs::path root, ServerKind kind, const std::string& url,
                       std::string apiKey, bool unverified)
    : state_(std::make_unique<State>()) {
  state_->root = std::move(root);
  state_->kind = &mediaServer(kind);
  state_->address = StashAddress(url, unverified);
  state_->apiKey = std::move(apiKey);
}

ImageCache::ImageCache(fs::path root, size_t memoryBudget) : state_(std::make_unique<State>()) {
  state_->root = std::move(root);
  state_->budget = memoryBudget;
}

ImageCache::ImageCache(fs::path root, const std::string& serverId, MovieTvPictures pictures,
                       uintmax_t diskBudget, size_t memoryBudget)
    : ImageCache(root / hashOf(serverId), memoryBudget) {
  auto& sized = state_->sized.emplace();
  sized.pictures = std::move(pictures);
  sized.diskBudget = diskBudget;
}

void ImageCache::State::releaseMemory() {
  for (auto& [picture, copies] : memory)
    for (Copy& c : copies) cairo_surface_destroy(c.surface);
  memory.clear();
  memoryBytes = 0;
}

void ImageCache::clear() {
  State& s = *state_;
  if (!s.sized) return;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.sized->cancel = true;
    if (s.sized->clear == State::ServerSized::Clear::Idle)
      s.sized->clear = State::ServerSized::Clear::Pending;
    s.wanted.clear();
    s.wantedKeys.clear();
    s.prefetching.clear();
    for (auto& [picture, key] : s.busy) key.reset();  // don't join a cancelled job
    s.finished.clear();
    s.unavailable.clear();
  }
  s.resizeWake.notify_all();
  s.wantedRequests.clear();
  s.shownUnavailable.clear();
  s.releaseMemory();
}

void ImageCache::clearInactive(const fs::path& root, const std::string& serverId) {
  {
    std::lock_guard<std::mutex> lock(stoppingMutex);
    ++clearing;
  }
  queueConfigWork([folder = root / hashOf(serverId)] {
    std::unique_lock<std::mutex> lock(stoppingMutex);
    stopped.wait(lock, [] { return stopping == 0; });
    lock.unlock();
    std::error_code ec;
    fs::remove_all(folder, ec);
    lock.lock();
    --clearing;
    lock.unlock();
    stopped.notify_all();
  });
}

ImageCache::~ImageCache() {
  stop();
  State& s = *state_;
  for (std::thread& t : s.threads) t.join();
  s.releaseMemory();
  {
    std::lock_guard<std::mutex> lock(stoppingMutex);
    --stopping;
  }
  stopped.notify_all();
}

void ImageCache::stop() {
  State& s = *state_;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.quit) return;
    s.quit = true;
    if (s.sized) s.sized->cancel = true;
  }
  s.resizeWake.notify_all();
  s.downloadWake.notify_all();
  {
    std::lock_guard<std::mutex> lock(stoppingMutex);
    ++stopping;
  }
  stopped.notify_all();  // its own scan() may be waiting
}

void ImageCache::start() {
  static std::once_flag curlInit;
  std::call_once(curlInit, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
  av_log_set_level(AV_LOG_QUIET);  // FFmpeg messages could name files
  State& s = *state_;
  if (s.sized) {
    for (int i = 0; i < kDownloaders; ++i) s.threads.emplace_back(&State::resizeLoop, &s);
    return;
  }
  for (int i = 0; i < kResizers; ++i) s.threads.emplace_back(&State::resizeLoop, &s);
  for (int i = 0; i < kDownloaders; ++i) s.threads.emplace_back(&State::downloadLoop, &s);
}

// The smallest copy at least `width` wide, else the widest.
const ImageCache::State::Copy* ImageCache::State::best(const std::string& picture, int width) const {
  const auto it = memory.find(picture);
  if (it == memory.end()) return nullptr;
  const Copy* best = nullptr;
  for (const Copy& c : it->second) {
    const bool better = !best || (c.width >= width ? best->width < width || c.width < best->width
                                                   : best->width < width && c.width > best->width);
    if (better) best = &c;
  }
  return best;
}

// The job's own tier is in memory (or the original's width, if no wider; a
// cover's copy fitted to the job's width). A wider copy shows meanwhile, but scaling it down costs more with every
// redraw (a list's row: 1.4 ms from 1024 pixels, 0.27 ms from 256).
bool ImageCache::State::satisfied(const Job& job) const {
  const auto it = memory.find(job.picture());
  if (it == memory.end()) return false;
  return std::any_of(it->second.begin(), it->second.end(), [&](const Copy& c) {
    if (job.width) return c.fitted == job.width;
    return c.full ? c.width <= job.tier : c.width == job.tier;
  });
}

cairo_surface_t* ImageCache::find(const Request& request) const {
  State& s = *state_;
  Job job;
  if (!s.makeJob(request, false, job)) return nullptr;
  auto* copy = const_cast<State::Copy*>(s.best(job.picture(), request.width));
  if (!copy) return nullptr;
  copy->used = ++s.clock;
  return copy->surface;
}

bool ImageCache::failed(const Request& request) const {
  const State& s = *state_;
  Job job;
  return !s.makeJob(request, false, job) || s.failed.count(job.image()) || s.shownUnavailable.count(job.image());
}

void ImageCache::want(const std::vector<Request>& requests) {
  State& s = *state_;
  // Views ask again with every layout (while scrolling, every frame), mostly
  // for the same.
  auto same = [](const Request& a, const Request& b) {
    return a.kind == b.kind && a.width == b.width && a.videoWidth == b.videoWidth &&
           a.videoHeight == b.videoHeight && a.stereo == b.stereo && a.id == b.id && a.url == b.url;
  };
  if (requests.size() == s.wantedRequests.size() &&
      std::equal(requests.begin(), requests.end(), s.wantedRequests.begin(), same) &&
      !s.wantedDropped.exchange(false))
    return;
  s.wantedRequests = requests;
  std::vector<Job> jobs;
  std::set<std::string> keys;
  for (const Request& r : requests) {
    Job job;
    if (!s.makeJob(r, false, job) || s.failed.count(job.image()) || s.satisfied(job)) continue;
    if (keys.insert(job.key()).second) jobs.push_back(std::move(job));
  }
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.wantedKeys = std::move(keys);
    s.dropUnwanted();
    std::set<std::string> finished;  // waiting for update()
    for (const State::Result& r : s.finished) finished.insert(r.key);
    // Not those finished, those a resizer is on, or those waiting for a
    // download or whose image failed.
    s.wanted.clear();
    std::set<std::string> stillUnavailable;
    for (Job& job : jobs) {
      if (!s.unavailable.empty() && s.unavailable.count(job.image())) {
        stillUnavailable.insert(job.image());
        continue;
      }
      const auto working = s.busy.find(s.workKey(job));
      if (finished.count(job.key()) ||
          (working != s.busy.end() && working->second == job.key()) || s.joinDownload(job))
        continue;
      s.wanted.push_back(std::move(job));
    }
    s.unavailable.swap(stillUnavailable);
  }
  s.resizeWake.notify_all();
}

bool ImageCache::readyForPrefetch() const {
  State& s = *state_;
  if (!s.prefetchSpace()) return false;
  std::lock_guard<std::mutex> lock(s.mutex);
  return s.wanted.empty() && s.wantedDownloads.empty() && s.prefetching.empty() &&
         s.prefetchDownloads.empty() && !s.fetching && s.busy.empty();
}

void ImageCache::prefetch(const std::vector<Request>& requests) {
  State& s = *state_;
  std::deque<Job> jobs;
  std::set<std::string> keys;
  for (const Request& r : requests) {
    Job job;
    if (s.makeJob(r, true, job) && !s.failed.count(job.image()) && keys.insert(job.key()).second)
      jobs.push_back(std::move(job));
  }
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.prefetching = std::move(jobs);
    s.dropPrefetches();
  }
  s.resizeWake.notify_all();
}

namespace {

const cairo_user_data_key_t kPixelsKey{};

void freePixels(void* pixels) { delete static_cast<std::vector<uint32_t>*>(pixels); }

}  // namespace

bool ImageCache::update() {
  State& s = *state_;
  std::vector<State::Result> results;
  std::vector<std::string> failures;
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    results.swap(s.finished);
    failures.swap(s.failures);
    if (s.shownUnavailable != s.unavailable) {
      s.shownUnavailable = s.unavailable;
      changed = true;
    }
  }
  if (results.empty() && failures.empty()) return changed;
  s.failed.insert(failures.begin(), failures.end());
  // A failure changes what a view shows only for an image it wants: a
  // prefetch's alone redraws nothing.
  changed |= !results.empty();
  for (size_t i = 0; !changed && i < s.wantedRequests.size(); ++i) {
    Job job;
    changed = s.makeJob(s.wantedRequests[i], false, job) &&
              std::find(failures.begin(), failures.end(), job.image()) != failures.end();
  }
  for (State::Result& r : results) {
    // The decoded pixels become the surface's own, without a copy. Opaque,
    // they are pasted as they are, not blended (several times cheaper).
    auto* pixels = new std::vector<uint32_t>(std::move(r.pixels.pixels));
    cairo_surface_t* surface = cairo_image_surface_create_for_data(
        reinterpret_cast<unsigned char*>(pixels->data()),
        r.pixels.transparent ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, r.pixels.width,
        r.pixels.height, r.pixels.width * 4);
    cairo_surface_set_user_data(surface, &kPixelsKey, pixels, freePixels);
    State::Copy copy;
    copy.surface = surface;
    copy.width = r.pixels.width;
    copy.full = r.full;
    copy.fitted = r.fitted;
    copy.bytes = static_cast<size_t>(r.pixels.width) * r.pixels.height * 4;
    copy.used = ++s.clock;
    auto& copies = s.memory[r.picture];
    for (auto it = copies.begin(); it != copies.end(); ++it)
      if (it->width == copy.width) {
        s.memoryBytes -= it->bytes;
        cairo_surface_destroy(it->surface);
        copies.erase(it);
        break;
      }
    copies.push_back(copy);
    s.memoryBytes += copy.bytes;
  }
  s.evict();
  return changed;
}

// Over budget, the longest unused surfaces go, except those shown for the
// wanted images.
void ImageCache::State::evict() {
  if (memoryBytes <= budget) return;
  // By surface: a Copy's address is taken by the next one when it is erased.
  std::set<const cairo_surface_t*> keep;
  for (const Request& r : wantedRequests) {
    Job job;
    if (makeJob(r, false, job))
      if (const Copy* c = best(job.picture(), r.width)) keep.insert(c->surface);
  }
  std::vector<std::pair<uint64_t, const Copy*>> order;
  for (const auto& [picture, copies] : memory)
    for (const Copy& c : copies)
      if (!keep.count(c.surface)) order.emplace_back(c.used, &c);
  std::sort(order.begin(), order.end());
  std::set<const cairo_surface_t*> drop;
  size_t bytes = memoryBytes;
  for (const auto& [used, c] : order) {
    if (bytes <= budget) break;
    bytes -= c->bytes;
    drop.insert(c->surface);
  }
  for (auto it = memory.begin(); it != memory.end();) {
    auto& copies = it->second;
    for (auto c = copies.begin(); c != copies.end();) {
      if (!drop.count(c->surface)) {
        ++c;
        continue;
      }
      memoryBytes -= c->bytes;
      cairo_surface_destroy(c->surface);
      c = copies.erase(c);
    }
    it = copies.empty() ? memory.erase(it) : std::next(it);
  }
}

// ---- Worker threads ----

// Reads what the cache folder holds, once, before the first job. Leftover
// temporary files and older versions go. Waits first for image caches stopped
// before (Stash switched off and on, or another server) to be gone: they
// may still be writing files there.
void ImageCache::State::scan() {
  {
    std::unique_lock<std::mutex> lock(stoppingMutex);
    stopped.wait(lock, [&] { return (stopping == 0 && !clearing) || quit; });
  }
  if (quit) return;
  if (sized) {
    if (!sized->cancel) sized->bytes = trimImageFiles(root, sized->diskBudget);
    return;
  }
  if (!kind) {  // kept for the session alone
    std::error_code ec;
    fs::remove_all(root, ec);
    return;
  }
  readIndex();
  trimDisk(true);
}

void ImageCache::State::trimDisk(bool startup) {
  ImageFiles images;
  constexpr Kind kinds[] = {Kind::Cover, Kind::Performer, Kind::Studio};
  for (Kind k : kinds) images.add(root / "originals" / folderOf(k));
  const size_t originals = images.files.size();
  for (Kind k : kinds) images.add(root / "copies" / folderOf(k));
  if (images.total > diskBudget()) {
    // Keep display copies on upgrade. During use a fresh original may
    // still be waiting for its first copy.
    images.trim(diskBudget(), startup ? originals : 0);
    readIndex();
  }
  diskBytes = images.total;
}

void ImageCache::State::removeFile(const fs::path& file) {
  std::error_code ec;
  const auto bytes = fs::file_size(file, ec);
  if (!ec && fs::remove(file, ec)) diskBytes -= std::min(bytes, diskBytes.load());
}

void ImageCache::State::readIndex() {
  std::vector<fs::path> stale;
  std::map<std::string, DiskEntry> found;
  for (Kind kind : {Kind::Cover, Kind::Performer, Kind::Studio}) {
    const std::string letter(1, letterOf(kind));
    std::error_code ec;
    std::error_code typeError;
    for (fs::directory_iterator it(root / "originals" / folderOf(kind), ec), end; !ec && it != end;
         it.increment(ec)) {
      if (!fs::is_regular_file(it->symlink_status(typeError))) continue;
      const std::string name = it->path().filename().string();
      const auto parts = nameParts(name);
      if (name.find(".tmp") != std::string::npos || parts.size() != 2 || !plainName(parts[0]) ||
          !plainName(parts[1])) {
        stale.push_back(it->path());
        continue;
      }
      DiskEntry& e = found[letter + "/" + parts[0]];
      if (!e.original.empty() && !newer(parts[1], e.version)) {
        stale.push_back(it->path());
        continue;
      }
      if (!e.original.empty()) stale.push_back(originalPath(kind, e.original));
      e.version = parts[1];
      e.original = name;
    }
    for (fs::directory_iterator it(root / "copies" / folderOf(kind), ec), end; !ec && it != end;
         it.increment(ec)) {
      if (!fs::is_regular_file(it->symlink_status(typeError))) continue;
      const std::string name = it->path().filename().string();
      auto parts = nameParts(name);
      const bool crop = parts.size() == 4 && parts[2] == "l";
      DiskCopy copy;
      copy.crop = crop;
      copy.file = name;
      if (parts.size() == (crop ? 4u : 3u)) {
        std::string width = parts.back();
        copy.full = !width.empty() && width.back() == 'f';
        if (copy.full) width.pop_back();
        const bool digits = !width.empty() && width.size() < 6 &&
                            std::all_of(width.begin(), width.end(),
                                        [](unsigned char c) { return std::isdigit(c); });
        copy.width = digits ? std::stoi(width) : 0;
      }
      DiskEntry* e = nullptr;
      if (name.find(".tmp") == std::string::npos && copy.width > 0 && plainName(parts[0]) &&
          plainName(parts[1])) {
        e = &found[letter + "/" + parts[0]];
        if (e->version.empty()) e->version = parts[1];
      }
      if (!e || e->version != parts[1]) {
        stale.push_back(it->path());
        continue;
      }
      e->copies.push_back(copy);
    }
  }
  std::error_code ec;
  for (const fs::path& p : stale) fs::remove(p, ec);
  disk = std::move(found);
}

// The copy to show for a job: the tier's own, or a full one no wider.
// Called with diskMutex held.
bool ImageCache::State::findCopy(const Job& job, DiskCopy& copy) {
  const auto it = disk.find(job.entry());
  if (it == disk.end() || it->second.version != job.version) return false;
  for (const DiskCopy& c : it->second.copies)
    if (c.crop == job.crop && ((!c.full && c.width == job.tier) || (c.full && c.width <= job.tier))) {
      copy = c;
      return true;
    }
  return false;
}

// Called with diskMutex held.
std::string ImageCache::State::findOriginal(const Job& job) {
  const auto it = disk.find(job.entry());
  return it != disk.end() && it->second.version == job.version ? it->second.original : std::string();
}

// The most urgent job no other resizer is on, the wanted before the
// prefetched. Only the wanted can have duplicates. Called with the mutex held.
// On a nearly full drive the prefetched stay queued: the next wake looks again.
bool ImageCache::State::takeJob(Job& job) {
  std::error_code ec;
  for (std::deque<Job>* queue : {&wanted, &prefetching}) {
    if (queue == &prefetching && !queue->empty() && fs::space(root, ec).available < kSpareSpace)
      break;
    for (auto it = queue->begin(); it != queue->end(); ++it) {
      if (busy.count(workKey(*it))) continue;
      job = std::move(*it);
      queue->erase(it);
      if (queue == &wanted) {
        const std::string key = job.key();
        queue->erase(std::remove_if(queue->begin(), queue->end(),
                                    [&](const Job& j) { return j.key() == key; }),
                     queue->end());
      }
      return true;
    }
  }
  return false;
}

void ImageCache::State::resizeLoop() {
  std::error_code made;
  fs::create_directories(root, made);  // takeJob() asks for the free space there
  using Clear = ServerSized::Clear;
  MovieTvPictures::Fetch fetch;
  while (true) {
    Job job;
    std::string working;
    {
      std::unique_lock<std::mutex> lock(mutex);
      resizeWake.wait(lock, [&] {
        if (sized && sized->clear != Clear::Idle)
          return sized->clear == Clear::Pending && busy.empty();
        return quit || takeJob(job);
      });
      if (sized && sized->clear == Clear::Pending) {
        // No old writer can put a file back after the clear. New requests
        // queue as usual while this worker has the folder to itself.
        sized->clear = Clear::Running;
        lock.unlock();
        std::call_once(scanned, [this] { scan(); });
        std::error_code ec;
        fs::remove_all(root, ec);
        sized->bytes = 0;
        lock.lock();
        sized->cancel = quit.load();
        sized->clear = Clear::Idle;
        resizeWake.notify_all();
        continue;
      }
      if (quit) return;
      working = workKey(job);
      busy[working] = job.prefetch ? std::nullopt : std::optional<std::string>(job.key());
    }
    std::call_once(scanned, [this] { scan(); });
    std::optional<Result> result;
    if (sized) result = loadSized(job, fetch);
    else process(job);
    {
      std::lock_guard<std::mutex> lock(mutex);
      busy.erase(working);
      // Publish or discard together with retiring the job. A new want()
      // must never join a job whose result was already discarded.
      if (sized && !sized->cancel && !job.prefetch && wantedKeys.count(job.key())) {
        if (result) finished.push_back(std::move(*result));
        else unavailable.insert(job.image());
      }
    }
    resizeWake.notify_all();  // a job held back for this picture may go now
  }
}

// One worker owns this image from disk lookup through download and decode.
// Store the response itself, even for a prefetch. A full disk must not
// prevent a wanted picture from being shown.
std::optional<ImageCache::State::Result> ImageCache::State::loadSized(
    const Job& job, MovieTvPictures::Fetch& fetch) {
  if (sized->cancel) return std::nullopt;
  const auto file = root / (letterOf(job.kind) + job.id + "-" + job.version);
  std::error_code ec;
  if (job.prefetch && (!sized->diskBudget || fs::exists(file, ec))) return std::nullopt;
  Result result;
  result.picture = job.picture();
  result.key = job.key();
  std::string data;
  if (readFile(file, data) && sizeOriginal(data, job, result.pixels, result.full)) {
    fs::last_write_time(file, fs::file_time_type::clock::now(), ec);
    return result;
  }
  if (!data.empty()) {  // damaged
    std::lock_guard<std::mutex> lock(sized->writes);
    if (fs::remove(file, ec)) sized->bytes -= std::min<uintmax_t>(data.size(), sized->bytes);
    data.clear();
  }
  if (sized->cancel || !sized->pictures) return std::nullopt;
  if (!fetch) fetch = sized->pictures.worker();
  data = fetch(job.url, job.tier, job.height, sized->cancel);
  if (sized->cancel || data.empty() || data.size() > kMaxDownload) return std::nullopt;
  if (job.prefetch ? formatOf(data, job.kind) == Format::Unknown
                   : !sizeOriginal(data, job, result.pixels, result.full))
    return std::nullopt;
  if (data.size() <= sized->diskBudget) {
    std::lock_guard<std::mutex> lock(sized->writes);
    if (writeFile(file, data)) sized->bytes += data.size();
    if (sized->bytes > sized->diskBudget) sized->bytes = trimImageFiles(root, sized->diskBudget);
  }
  return result;
}

// Shows a job's copy, making it from the original first if need be, and
// fetching the original first if need be.
void ImageCache::State::process(const Job& job) {
  if (job.prefetch && !prefetchSpace()) return;
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (failedImage(job.image())) return;  // update() has told the GL thread
  }
  Result result;
  result.picture = job.picture();
  result.key = job.key();
  std::unique_lock<std::mutex> files(diskMutex);
  DiskCopy copy;
  std::error_code ec;
  if (findCopy(job, copy)) {
    if (job.prefetch) return;
    const auto path = copyPath(job.kind, copy.file);
    std::string data;
    const bool read = readFile(path, data);
    if (read) fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
    files.unlock();
    if (read && decodeCopy(data, result.pixels) && fitCover(job.width, result.pixels)) {
      result.full = copy.full && !job.width;
      result.fitted = job.width;
      std::lock_guard<std::mutex> lock(mutex);
      finished.push_back(std::move(result));
      return;
    }
    // Damaged: made again.
    files.lock();
    removeFile(path);
    auto& copies = disk[job.entry()].copies;
    copies.erase(std::remove_if(copies.begin(), copies.end(),
                                [&](const DiskCopy& c) { return c.file == copy.file; }),
                 copies.end());
  }
  const std::string original = findOriginal(job);
  if (original.empty()) {
    files.unlock();
    queueDownload(job);
    return;
  }
  const auto path = originalPath(job.kind, original);
  std::string data;
  const bool read = readFile(path, data);
  if (read && !job.prefetch) fs::last_write_time(path, fs::file_time_type::clock::now(), ec);
  files.unlock();
  bool full = false;
  if (!read || !sizeOriginal(data, job, result.pixels, full)) {
    // Removed, so a later session downloads it again.
    files.lock();
    removeFile(path);
    if (findOriginal(job) == original) disk[job.entry()].original.clear();
    files.unlock();
    std::lock_guard<std::mutex> lock(mutex);
    failImage(job);
    return;
  }
  std::string encoded;
  const bool png = result.pixels.transparent;
  const Picture& p = result.pixels;
  if (png ? encodePng(p, encoded) : encodeJpeg(p.pixels, p.width, p.height, encoded)) {
    DiskCopy made;
    made.crop = job.crop;
    made.width = result.pixels.width;
    made.full = full;
    made.file = job.id + "-" + job.version + (job.crop ? "-l-" : "-") +
                std::to_string(made.width) + (full ? "f" : "") + (png ? ".png" : ".jpg");
    std::lock_guard<std::mutex> lock(diskMutex);
    const auto target = copyPath(job.kind, made.file);
    if (!findOriginal(job).empty() && writeFile(target, encoded)) {
      disk[job.entry()].copies.push_back(made);
      diskBytes += encoded.size();
      if (diskBytes > diskBudget()) trimDisk();
    }
  }
  if (job.prefetch) return;
  if (!fitCover(job.width, result.pixels)) {
    std::lock_guard<std::mutex> lock(mutex);
    failImage(job);
    return;
  }
  result.full = full && !job.width;
  result.fitted = job.width;
  std::lock_guard<std::mutex> lock(mutex);
  finished.push_back(std::move(result));
}

// Adds a job to the download of its image if one is queued or under way,
// or drops it if its image failed. False if neither. Called with the mutex
// held.
bool ImageCache::State::joinDownload(const Job& job) {
  const auto it = downloads.find(job.image());
  if (it == downloads.end()) return false;
  if (std::holds_alternative<Failed>(it->second)) return true;  // update() tells the GL thread
  Download& d = std::get<Download>(it->second);
  const std::string key = job.key();
  const auto same =
      std::find_if(d.jobs.begin(), d.jobs.end(), [&](const Job& j) { return j.key() == key; });
  if (same == d.jobs.end())
    d.jobs.push_back(job);
  else if (!job.prefetch)
    same->prefetch = false;  // prefetched, it would show nothing
  if (!job.prefetch && d.stage == Download::Stage::Prefetch) {  // wanted now
    prefetchDownloads.erase(std::find(prefetchDownloads.begin(), prefetchDownloads.end(), it->first));
    wantedDownloads.push_back(it->first);
    d.stage = Download::Stage::Wanted;
  }
  return true;
}

void ImageCache::State::queueDownload(const Job& job) {
  {
    std::lock_guard<std::mutex> lock(mutex);
    if (joinDownload(job)) return;
    const std::string image = job.image();
    const auto stage = job.prefetch ? Download::Stage::Prefetch : Download::Stage::Wanted;
    downloads[image] = Download{stage, job, {job}};
    (job.prefetch ? prefetchDownloads : wantedDownloads).push_back(image);
  }
  downloadWake.notify_one();
}

// Wanted downloads nobody waits for any more are dropped, unless under way.
// Called with the mutex held.
void ImageCache::State::dropUnwanted() {
  for (auto it = wantedDownloads.begin(); it != wantedDownloads.end();) {
    const auto d = downloads.find(*it);
    auto& waiting = std::get<Download>(d->second).jobs;
    waiting.erase(std::remove_if(waiting.begin(), waiting.end(),
                                 [&](const Job& j) { return !j.prefetch && !wantedKeys.count(j.key()); }),
                  waiting.end());
    if (waiting.empty()) {
      downloads.erase(d);
      it = wantedDownloads.erase(it);
      continue;
    }
    ++it;
  }
}

// Queued prefetches are dropped; one under way goes on. Called with the
// mutex held.
void ImageCache::State::dropPrefetches() {
  for (const std::string& image : prefetchDownloads) downloads.erase(image);
  prefetchDownloads.clear();
}

// The next queued download, the wanted before the prefetched, now under
// way. Called with the mutex held.
bool ImageCache::State::takeDownload(Job& job) {
  if (!prefetchSpace()) dropPrefetches();
  std::deque<std::string>& queue = !wantedDownloads.empty() ? wantedDownloads : prefetchDownloads;
  if (queue.empty()) return false;
  Download& d = std::get<Download>(downloads.at(queue.front()));
  queue.pop_front();
  d.stage = Download::Stage::Fetching;
  ++fetching;
  job = d.job;
  return true;
}

// The jobs that waited for a download, once it has ended; none if its image
// failed meanwhile. Called with the mutex held.
std::vector<Job> ImageCache::State::endDownload(const std::string& image) {
  --fetching;
  std::vector<Job> jobs;
  const auto it = downloads.find(image);
  if (it == downloads.end() || std::holds_alternative<Failed>(it->second)) return jobs;
  jobs = std::move(std::get<Download>(it->second).jobs);
  downloads.erase(it);
  return jobs;
}

// Called with the mutex held.
bool ImageCache::State::failedImage(const std::string& image) const {
  const auto it = downloads.find(image);
  return it != downloads.end() && std::holds_alternative<Failed>(it->second);
}

// The job's image could not be had: it is not fetched again this session,
// the jobs waiting for it go, and update() tells the GL thread. Called with
// the mutex held.
void ImageCache::State::failImage(const Job& job) {
  const std::string image = job.image();
  const auto [it, added] = downloads.try_emplace(image, Failed{});
  if (!added) {
    const Download* d = std::get_if<Download>(&it->second);
    if (!d) return;  // failed already
    auto unqueue = [&](std::deque<std::string>& queue) {
      queue.erase(std::find(queue.begin(), queue.end(), image));
    };
    switch (d->stage) {
      case Download::Stage::Prefetch: unqueue(prefetchDownloads); break;
      case Download::Stage::Wanted: unqueue(wantedDownloads); break;
      case Download::Stage::Fetching: break;  // its downloader finds it failed
    }
    it->second = Failed{};
  }
  failures.push_back(image);
}

bool ImageCache::State::saveOriginal(const Job& job, const std::string& file, const std::string& data) {
  std::lock_guard<std::mutex> lock(diskMutex);
  const auto path = originalPath(job.kind, file);
  if (!writeFile(path, data)) return false;
  DiskEntry& e = disk[job.entry()];
  if (!e.original.empty() && e.original != file) removeFile(originalPath(job.kind, e.original));
  if (e.version != job.version) {
    for (const DiskCopy& c : e.copies) removeFile(copyPath(job.kind, c.file));
    e.copies.clear();
  }
  e.version = job.version;
  e.original = file;
  diskBytes += data.size();
  if (diskBytes > diskBudget()) trimDisk();
  return true;
}

void ImageCache::State::downloadLoop() {
  CURL* curl = curl_easy_init();
  curl_slist* headers = kind ? kind->authorized(nullptr, apiKey) : nullptr;
  while (true) {
    Job fetch;  // the first job that needed the image
    {
      std::unique_lock<std::mutex> lock(mutex);
      while (true) {
        if (quit) break;
        if (std::chrono::steady_clock::now() < offlineUntil) {
          downloadWake.wait_until(lock, offlineUntil);
          continue;
        }
        if (takeDownload(fetch)) break;
        downloadWake.wait(lock);
      }
      if (quit) break;
    }
    std::string body;
    long status = 0;
    CURLcode code = CURLE_FAILED_INIT;
    if (curl) {
      curl_easy_reset(curl);  // keeps the connection
      curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, server_http::append<kMaxDownload>);
      curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
      curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
      curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
      curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 4096L);
      curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
      curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
      curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
      curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, stopWhenQuitting);
      curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &quit);
      if (kind) {
        // On the server typed, whatever host the image's URL names.
        const StashReply reply = stashPerform(curl, address, kind->imagePath(address, fetch.url),
                                              [&body] { body.clear(); });
        code = reply.code;
        status = reply.status;
      } else {
        curl_easy_setopt(curl, CURLOPT_URL, fetch.url.c_str());
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
        code = curl_easy_perform(curl);
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
      }
    }
    if (quit) break;
    const Format format = formatOf(body, fetch.kind);
    const std::string file = fetch.id + "-" + fetch.version + "." + extensionOf(format);
    const bool saved = code == CURLE_OK && status == 200 && format != Format::Unknown &&
                       saveOriginal(fetch, file, body);
    std::lock_guard<std::mutex> lock(mutex);
    auto jobs = endDownload(fetch.image());
    if (!kind && ((code != CURLE_OK && code != CURLE_WRITE_ERROR) ||
                  status == 408 || status == 429 || status >= 500)) {
      if (wantedKeys.count(fetch.key())) unavailable.insert(fetch.image());
    } else if (saved) {
      for (Job& job : jobs) {
        if (job.prefetch) prefetching.push_front(std::move(job));
        else if (wantedKeys.count(job.key())) wanted.push_front(std::move(job));
      }
      resizeWake.notify_all();
    } else if (kind && code != CURLE_OK && code != CURLE_WRITE_ERROR) {
      // Stash unreachable: pause, then ask for its images again.
      offlineUntil = std::chrono::steady_clock::now() + kOfflinePause;
      wantedDropped = true;
    } else {
      failImage(fetch);  // an HTTP error, too big, or not an image
    }
  }
  curl_slist_free_all(headers);
  if (curl) curl_easy_cleanup(curl);
}
