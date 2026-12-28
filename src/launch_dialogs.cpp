// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "launch_dialogs.h"

#include <utility>

LaunchDialogs::LaunchDialogs(std::vector<ReleaseNotes> whatsNew) {
  if (whatsNew.empty()) whatsNew_ = Seen{};
  else whatsNew_ = Waiting{std::move(whatsNew)};
}

LaunchDialogs::Steps LaunchDialogs::update(const Frame& f) {
  Steps steps;
  const bool free = f.menuOpen && !f.menuTaken && !f.dialogOpen;
  if (libraryWarning_ && free) {
    libraryWarning_ = false;
    steps.showLibraryWarning = true;
    return steps;
  }
  if (steamosNotice_ && free) {
    steamosNotice_ = false;
    steps.showUpdateSteamos = true;
    return steps;
  }
  // Never over playback: offered as the menu opens.
  if (offer_ == Offer::NotOffered && f.menuOpened && free && f.updateAvailable) {
    offer_ = Offer::Offered;
    steps.showUpdate = true;
  }
  if (auto* waiting = std::get_if<Waiting>(&whatsNew_)) {
    // Not over the update's dialog, opened just now.
    if (free && !steps.showUpdate) {
      steps.showWhatsNew = std::move(waiting->releases);
      whatsNew_ = Open{};
    }
  } else if (std::holds_alternative<Open>(whatsNew_) && !f.whatsNewOpen) {
    whatsNew_ = Seen{};
    steps.versionSeen = true;
  }
  return steps;
}
