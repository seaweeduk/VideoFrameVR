// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "server_kind.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

typedef struct _cairo_surface cairo_surface_t;
struct AVFrame;
struct MovieTvPictures;

// Menu pictures. Workers fetch and decode them. Stash and Relay keep the
// original and make copies 256, 512, 1024 and 2048 pixels wide as needed.
// Movie and TV servers supply the sized pictures themselves.
class ImageCache {
 public:
  enum class Kind { Cover, Performer, Studio, Poster, Landscape, Backdrop };
  // About eighty 1024-pixel covers. Wanted pictures stay even beyond it.
  static constexpr size_t kMemoryBudget = 192u << 20;

  struct Request {
    Kind kind = Kind::Cover;
    std::string id;   // Stash object id or Relay address hash. Unused for server-sized art.
    std::string url;  // Stash image_path, Relay URL or the versioned server image reference
    int width = 0;    // in texture pixels, as the view draws it
    // For a raw side by side frame, request just the left eye by setting
    // stereo and the video dimensions. Other image sizes are kept whole.
    int videoWidth = 0, videoHeight = 0;
    bool stereo = false;

    // For the client's image endpoint: 2:3 posters and 16:9 cards and backdrops.
    int height() const;
  };

  // `root` is the cache folder (e.g. cacheDir() / "stash"), `url` the
  // server's address as typed: every image is fetched from it, whatever
  // host its URL names (MediaServer::imagePath()). `apiKey` is sent when
  // set; `unverified`: the server's certificate is accepted unverified.
  ImageCache(std::filesystem::path root, ServerKind kind, const std::string& url,
             std::string apiKey, bool unverified);
  // Images each fetched from the address in its request as it is (http or
  // https, redirects followed), with no key: covers, never cropped. `id`
  // need only be unique to the address (a hash of it), which also
  // versions it. Its files in `root` are kept for the session alone (those
  // there are removed first); `memoryBudget` bytes of copies are kept in
  // memory beyond the wanted ones.
  ImageCache(std::filesystem::path root, size_t memoryBudget);

  // One folder under root per signed-in server id. Workers ask the client
  // for the image at the size drawn. It adds the origin and authentication,
  // returning the image bytes or an empty string on failure.
  ImageCache(std::filesystem::path root, const std::string& serverId, MovieTvPictures pictures,
             uintmax_t diskBudget = 500u << 20, size_t memoryBudget = kMemoryBudget);
  // Movie and TV only. Drop requests and surfaces now, cancel downloads and
  // clear this server's files on a worker before serving the next requests.
  void clear();
  // When no cache is open for the server. Retiring writers finish first.
  static void clearInactive(const std::filesystem::path& root, const std::string& serverId);

  ImageCache(const ImageCache&) = delete;
  ImageCache& operator=(const ImageCache&) = delete;
  // Waits for the workers, so from any thread once nothing else uses this;
  // frees the surfaces find() gave.
  ~ImageCache();

  // Nothing is created on disk or downloaded before this.
  void start();
  // Tells the workers to stop, without waiting: a download under way ends
  // soon after. Another ImageCache on the same folder touches it only once
  // this one's workers are gone.
  void stop();
  // The image as a premultiplied ARGB32 surface to paint as it is: the
  // smallest copy in memory at least as wide as asked, else the widest one,
  // else null (not there yet, failed, or no image).
  cairo_surface_t* find(const Request& request) const;
  // Show the app's own thumbnail if the image could not be had. An
  // unreachable Relay or movie and TV picture is retried on renewed demand.
  bool failed(const Request& request) const;
  // The images that should be shown, most urgent first; replaces earlier
  // wishes. These are also kept in memory when it runs full.
  void want(const std::vector<Request>& requests);
  // Images to fetch and size on disk when nothing is wanted, without
  // decoding them for display; replaces the earlier list.
  void prefetch(const std::vector<Request>& requests);
  // Room for the next batch of Stash covers, with the last batch finished.
  bool readyForPrefetch() const;
  // Takes over images the workers have finished, and those that failed.
  // True if a view may show something else: a copy made, or a wanted
  // image failed.
  bool update();

 private:
  struct State;
  std::unique_ptr<State> state_;
};

using StashImages = ImageCache;

// Opaque BGRx pixels (top row first) as a JPEG, as the copies are kept, and
// such a JPEG read back. Also for the file thumbnails' disk cache.
bool encodeJpeg(const std::vector<uint32_t>& pixels, int width, int height, std::string& out);
bool decodeJpeg(const std::string& data, std::vector<uint32_t>& pixels, int& width, int& height);
// Server seek pictures have tighter limits, checked before allocating pixels.
bool decodePreviewJpeg(const std::string& data, std::vector<uint32_t>& pixels,
                       int& width, int& height);

// Keep one sheet in the decoder's native format. Only the requested cell
// needs a display-sized BGRA buffer.
class PreviewSheet {
 public:
  static constexpr int kMaxSide = 4096, kMaxPixels = 8 << 20;
  bool decode(const std::string& jpeg, int width, int height, int occupiedHeight);
  bool cell(int x, int y, int width, int height, std::vector<uint32_t>& pixels) const;

 private:
  std::shared_ptr<AVFrame> frame_;
};

// For a folder of sized images or thumbnails, oldest first by last use.
uintmax_t trimImageFiles(const std::filesystem::path& dir, uintmax_t budget);
