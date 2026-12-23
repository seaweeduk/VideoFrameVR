// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_preview.h"
#include "open_request.h"
#include "preview_pace.h"
#include "preview_source.h"

#include <chrono>
#include <list>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

class CairoCanvas;
class Uploader;

// One watch's index, independent of the address playing now. Only the
// worker calls the reader. The frame thread keeps the cache and canvas.
class ServerPreview final : public PreviewSource {
 public:
  ServerPreview(Uploader& uploader, double steady);
  ~ServerPreview() override;

  // A path alone has no index. A new input of the same watch keeps the
  // reader and its cache, but not the old input's demand.
  void setVideo(const std::string&, bool) override { bind({}, {}); }
  void bind(std::shared_ptr<const MovieTvPreview> reader, std::optional<PlayerLoad::Part> part);
  bool indexed() const;
  void hide();
  void point(double seconds, double fraction) override;  // title time
  void update(const PlaybackState& playback) override;
  State state() const override;
  bool busy() const override { return stage_ == Stage::Requested; }
  bool baseViewOnly() const override { return true; }
  const Texture* image() const override;
  int width() const override;
  int height() const override;

 private:
  struct Request;
  struct Worker;
  struct Cell {
    size_t part;
    MovieTvPreview::Image picture;
    bool covers(size_t index, int64_t ms) const;
  };
  enum class Stage { Hidden, Waiting, Requested, Cached, Shown, Failed };
  void cancel();
  void ask();
  void take();
  void upload();

  Uploader& uploader_;
  std::unique_ptr<CairoCanvas> canvas_;
  double steady_;
  PreviewPace pace_;
  std::shared_ptr<const MovieTvPreview> reader_;
  std::vector<bool> missing_;
  std::list<Cell> cells_;  // most recently used first
  size_t bytes_ = 0;
  bool joined_ = false;
  size_t part_ = 0;
  std::optional<PlayerLoad::Part> span_;
  double duration_ = 0;
  Stage stage_ = Stage::Hidden;
  int64_t target_ = 0;
  std::chrono::steady_clock::time_point targetAt_;
  std::shared_ptr<Request> request_;
  std::shared_ptr<Worker> worker_;
  std::thread thread_;
};
