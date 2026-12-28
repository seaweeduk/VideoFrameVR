// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "whats_new.h"

#include <optional>
#include <variant>
#include <vector>

// Show a library warning, then the notice to update SteamOS, before offering
// an update or showing What's new. All wait for setup, unlock and other dialogs.
class LaunchDialogs {
 public:
  // What's new's notes since the version last seen (WhatsNewLaunch);
  // none: nothing opens.
  explicit LaunchDialogs(std::vector<ReleaseNotes> whatsNew);
  void libraryUnavailable() { libraryWarning_ = true; }
  void steamosOutdated() { steamosNotice_ = true; }

  struct Frame {
    bool menuOpened = false;  // this frame (PanelFades::followMenu())
    bool menuOpen = false;
    // By first-run setup or the app lock, or its page still shown (it is
    // left later in the frame of the unlock, and leaving it closes dialogs).
    bool menuTaken = false;
    bool dialogOpen = false;
    bool updateAvailable = false;  // ReleaseUpdate::State::Available
    bool whatsNewOpen = false;     // Menu::whatsNewOpen()
  };
  // What the caller does this frame, in this order.
  struct Steps {
    bool showLibraryWarning = false;
    bool showUpdateSteamos = false;
    bool showUpdate = false;                                 // Menu::showUpdate()
    std::optional<std::vector<ReleaseNotes>> showWhatsNew;  // Menu::showWhatsNew()
    bool versionSeen = false;  // What's new closed, however: markVersionSeen()
  };
  // Each frame (menuDialogs).
  Steps update(const Frame& frame);

 private:
  bool libraryWarning_ = false;
  bool steamosNotice_ = false;
  enum class Offer { NotOffered, Offered };
  Offer offer_ = Offer::NotOffered;
  // What's new waits for the menu with its notes, is open, then counts
  // this version as seen (also with none to show: seen at launch).
  struct Waiting {
    std::vector<ReleaseNotes> releases;
  };
  struct Open {};
  struct Seen {};
  std::variant<Waiting, Open, Seen> whatsNew_;
};
