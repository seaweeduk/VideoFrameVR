// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "options.h"

class Menu;

// The page the menu first opens on, once the head is tracked: --open-menu's,
// else the file browser when no video plays at start. First-run setup comes
// first (--first-run with --open-menu): the page then opens as setup ends,
// in place of the Library.
class StartPage {
 public:
  StartPage(StartMenu asked, bool browser)
      : page_(asked != StartMenu::None ? asked : browser ? StartMenu::Browser : StartMenu::None) {}
  bool waiting() const { return page_ != StartMenu::None; }
  // Shows it on the menu, once.
  void show(Menu& menu);

 private:
  StartMenu page_;  // None: shown, or none to show
};

// How the menu opens or closes this frame, outside first-run setup: at
// start (StartPage), at a video's end, or by the menu button or Tab, which
// first cancels picking the key's colour.
enum class MenuOpening {
  Leave,          // as it is
  StartPage,      // open on the start page
  AtVideoEnd,     // open on the list the video was played from
  CancelKeyPick,  // the button ends picking the key's colour; the menu stays
  Toggle,         // open or close
};

struct MenuOpeningInput {
  bool headValid = false;
  bool startPage = false;      // StartPage::waiting()
  bool videoEnded = false;     // a video ended, for the menu (PlaybackSession::menuAtEnd)
  bool pressed = false;        // the menu button, or the ToggleMenu command
  bool keyPicking = false;
};

// The first that applies, in that order.
inline MenuOpening menuOpening(const MenuOpeningInput& in) {
  if (in.startPage && in.headValid) return MenuOpening::StartPage;
  if (in.videoEnded && in.headValid) return MenuOpening::AtVideoEnd;
  if (in.pressed && in.keyPicking) return MenuOpening::CancelKeyPick;
  if (in.pressed) return MenuOpening::Toggle;
  return MenuOpening::Leave;
}
