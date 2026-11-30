#include "decoder_rescue.h"

#include "menu.h"
#include "menu_command.h"
#include "menu_view.h"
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

void DecoderRescue::update(const Frame& frame) {
  if (!kStandaloneHeadset) return;
  const auto ready = [](const auto& f) {
    return f.valid() && f.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
  };
  const bool refused = player.decoderRefused() && !running.currentFile.empty();
  const uint64_t opening = player.loadCount();
  if (refused && handled != opening && stage != Stage::Checking && stage != Stage::Freeing) {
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
      std::printf("Decoder: also held by %s (%d)\n", h.name.c_str(), static_cast<int>(h.pid));
      (h.steam ? steam : others) = true;
    }
    stage = !current ? Stage::Idle : steam ? Stage::Ask : others ? Stage::StillBusy : Stage::Idle;
    openedMenu = false;
    // Freed without asking once the user chose Always free.
    if (stage == Stage::Ask && settings.freeDecoder) startFreeing();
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
    if (current && running.currentFile == path) {
      retry = opening + 1;  // load() counts one more
      player.load(path, at);
    }
  }
  // Another video, or none: the question is gone with it.
  if ((stage == Stage::Ask || stage == Stage::Asked) && !current) {
    menu.closeDecoderBusy();
    stage = Stage::Idle;
  }
}

void DecoderRescue::opened(bool opened) {
  // Played after freeing the decoder: a later refusal (after a sleep) is asked about again.
  if (opened && player.loadCount() == retry) retry = 0;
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
    case Stage::Checking: return Busy::Checking;
    case Stage::Ask: case Stage::Asked: return Busy::Steam;
    case Stage::Freeing: return Busy::Freeing;
    case Stage::StillBusy: return Busy::StillBusy;
  }
  return Busy::No;
}

void DecoderRescue::fill(MenuView& view) const {
  const decoder_holders::Busy b = busy();
  view.decoderBusy = b == decoder_holders::Busy::Steam || b == decoder_holders::Busy::StillBusy;
}
