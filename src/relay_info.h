// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "relay_directory.h"

#include <string>

struct RelayLists;
struct RelayStatus;

// The one video selected in the browser. Its grid can be evicted before
// the details arrive, or while the video plays.
struct RelayAbout {
  relay::Card card;
  std::string pc, source, sourceName;
  bool onDevice = false;
  std::shared_ptr<cairo_surface_t> icon;

  bool available(const RelayStatus& status, const RelayLists& lists) const;
  bool canVisitChannel(const RelayStatus& status, const RelayLists& lists) const;
  bool hasChannel() const {
    return card.kind == relay::Card::Kind::Video && !card.id.empty() &&
           !card.channel.empty() && !card.by.empty();
  }
};
