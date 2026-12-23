// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "movietv_stream.h"

#include <cstdint>

// The reader keeps the request alive, not the registration.
struct MovieTvSource {
  std::shared_ptr<const server_http::FileRequest> request;
  uint64_t length = 0;
  std::shared_ptr<std::atomic<uint64_t>> received;
  std::function<void()> onRefused;
  enum class State { Active, Refused, Invalid };
  std::atomic<State> state{State::Active};

  bool active() const { return state == State::Active; }
  void refuse() {
    auto expected = State::Active;
    if (state.compare_exchange_strong(expected, State::Refused) && onRefused) onRefused();
  }
};

std::shared_ptr<MovieTvSource> movieTvSource(const std::string& locator);
