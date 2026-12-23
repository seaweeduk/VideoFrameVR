// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "decoder_holders.h"
#include "xmath.h"

#include <cstdint>
#include <future>
#include <optional>
#include <string>
#include <vector>

class Menu;
class RunningVideo;
class VideoPlayer;
struct MenuCommand;
struct MenuPanels;
struct Settings;

// The Frame's decoder refused a video while Steam holds part of it
// (decoder_holders.h): Steam's players that aren't playing are unloaded
// first, without asking. If Steam still holds it, the menu asks whether to
// end Steam's holders. Once freed, the video opens again where it was, once.
class DecoderRescue {
 public:
  DecoderRescue(VideoPlayer& player, Menu& menu, MenuPanels& panel, Settings& settings,
                const RunningVideo& running)
      : player(player), menu(menu), panel(panel), settings(settings), running(running) {}

  // Each frame (menuDialogs), on the Frame only: where the menu opens to ask.
  struct Frame {
    bool headValid;
    const Vec3& headPos;
    const Mat4& menuAt;
  };
  void update(const Frame& frame);
  // Each frame, with VideoPlayer::takeOpened()'s answer.
  void opened(bool opened);
  // MenuCommand::FreeDecoder; false for any other command.
  bool handle(const MenuCommand& c);
  // Why the playing video's decoder refused it, as far as is known: No
  // unless it did.
  decoder_holders::Busy busy() const;

 private:
  VideoPlayer& player;
  Menu& menu;
  MenuPanels& panel;
  Settings& settings;
  const RunningVideo& running;

  // Not refused (or not known to be); its holders looked for; Steam holds
  // it, its players that aren't playing being unloaded; still held, to be
  // asked about once no other dialog is open, then asked; ending Steam's
  // holders; freed, or held by something else, and still refused.
  enum class Stage { Idle, Checking, Unloading, Ask, Asked, Freeing, StillBusy };
  Stage stage = Stage::Idle;
  void startFreeing();
  void ask();
  void openAgain(bool afterFree);
  void acknowledge();
  struct Retry {
    uint64_t token;
    bool afterFree;
  };
  std::optional<Retry> pending;

  std::string path;      // the video refused
  double at = 0;         // ... where
  uint64_t handled = 0;  // the opening (VideoPlayer::loadCount()) whose refusal was handled
  uint64_t retry = 0;    // ... the one after ending Steam's holders
  uint64_t unloaded = 0;  // ... the one after unloading Steam's players
  bool openedMenu = false;  // Asked: the menu was opened to ask
  std::future<std::vector<decoder_holders::Holder>> holders;  // Checking
  std::future<bool> freed;                                    // Unloading, Freeing
};
