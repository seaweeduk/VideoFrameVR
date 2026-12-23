// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "decoder_rescue.h"

#include "menu.h"
#include "menu_command.h"
#include "platform.h"
#include "running_video.h"
#include "settings.h"
#include "video_player.h"
#include "vr_space.h"

#include <chrono>
#include <cstdio>

void DecoderRescue::startFreeing() {
  stage = Stage::Freeing;
  freed = std::async(std::launch::async, decoder_holders::freeFromSteam);
}

// Steam still holds the decoder: asked about, or freed without asking once
// the user chose Always free.
void DecoderRescue::ask() {
  stage = Stage::Ask;
  openedMenu = false;
  if (settings.freeDecoder) startFreeing();
}

void DecoderRescue::openAgain(bool afterFree) {
  stage = Stage::Idle;
  pending = Retry{player.reopen(at, afterFree), afterFree};
}

// A cancelled worker or a dropped deferred load never owns a load number.
void DecoderRescue::acknowledge() {
  if (!pending || player.retryPending(pending->token)) return;
  if (pending->token == player.retryToken())
    (pending->afterFree ? retry : unloaded) = player.loadCount();
  pending.reset();
}

void DecoderRescue::update(const Frame& frame) {
  if (!kStandaloneHeadset) return;
  acknowledge();
  const auto ready = [](const auto& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  };
  const bool refused = player.decoderRefused() && !running.currentFile.empty();
  const uint64_t opening = player.loadCount();
  const bool working = stage == Stage::Checking || stage == Stage::Unloading || stage == Stage::Freeing;
  if (refused && handled != opening && !working) {
    handled = opening;
    path = running.currentFile;
    at = player.refusedAt();
    // Refused again once freed: not Steam's doing, or not only.
    if (opening == retry) {
      stage = Stage::StillBusy;
    } else {
      stage = Stage::Checking;
      holders = std::async(std::launch::async, decoder_holders::find);
    }
  }
  const bool current = refused && handled == opening;
  if (stage == Stage::Checking && ready(holders)) {
    bool steam = false, others = false;
    for (const decoder_holders::Holder& h : holders.get()) {
      if (h.sessions > 0)
        std::printf("Decoder: also held by %s (%d), %d sessions\n", h.name.c_str(), static_cast<int>(h.pid),
                    h.sessions);
      else
        std::printf("Decoder: also held by %s (%d)\n", h.name.c_str(), static_cast<int>(h.pid));
      (h.steam ? steam : others) = true;
    }
    if (current && steam && opening != unloaded) {
      stage = Stage::Unloading;
      freed = std::async(std::launch::async, decoder_holders::unloadSteamPlayers);
    } else if (current && steam) {
      ask();
    } else {
      stage = current && others ? Stage::StillBusy : Stage::Idle;
    }
  }
  if (stage == Stage::Unloading && ready(freed)) {
    const bool free = freed.get();
    if (!current || running.currentFile != path)
      stage = Stage::Idle;
    else if (free)
      openAgain(false);
    else
      ask();
  }
  // Not over another question, nor first-run setup. A dialog left in a
  // closed menu is gone once it opens, as with the menu button.
  if (stage == Stage::Ask && current && !(panel.open && menu.dialogOpen()) && !menu.setupRunning()) {
    stage = Stage::Asked;
    openedMenu = !panel.open;
    if (!panel.open) {
      panel.open = true;
      menu.showMainPage();
      if (frame.headValid) panel.placeInFrontOf(frame.headPos, frame.menuAt);
    }
    menu.showDecoderBusy();
  }
  if (stage == Stage::Freeing && ready(freed)) {
    freed.get();
    stage = Stage::Idle;
    if (current && running.currentFile == path) openAgain(true);
  }
  // Another video, or none: the question is gone with it.
  if ((stage == Stage::Ask || stage == Stage::Asked) && !current) {
    menu.closeDecoderBusy();
    stage = Stage::Idle;
  }
}

void DecoderRescue::opened(bool opened) {
  acknowledge();
  // Played after freeing the decoder: a later refusal (after a sleep) is
  // handled again from the start.
  if (opened && player.loadCount() == retry) retry = 0;
  if (opened && player.loadCount() == unloaded) unloaded = 0;
}

bool DecoderRescue::handle(const MenuCommand& c) {
  if (c.type != MenuCommand::FreeDecoder) return false;
  if (c.value != 0 && !settings.freeDecoder) {
    settings.freeDecoder = true;
    saveSettings(settings);
  }
  if (stage == Stage::Ask || stage == Stage::Asked) {
    const bool closeMenu = stage == Stage::Asked && openedMenu;
    startFreeing();
    if (closeMenu) panel.open = false;
  }
  return true;
}

decoder_holders::Busy DecoderRescue::busy() const {
  using decoder_holders::Busy;
  if (!player.decoderRefused() || path != running.currentFile) return Busy::No;
  switch (stage) {
    case Stage::Idle: return Busy::No;
    case Stage::Checking: case Stage::Unloading: return Busy::Checking;
    case Stage::Ask: case Stage::Asked: return Busy::Steam;
    case Stage::Freeing: return Busy::Freeing;
    case Stage::StillBusy: return Busy::StillBusy;
  }
  return Busy::No;
}
