#pragma once

#include "accent.h"
#include "cairo_canvas.h"
#include "frame_scene.h"
#include "title_timeline.h"

#include <optional>

struct ControllerState;
class Haptics;
struct MenuCommand;
struct MenuPanels;
struct Strings;

// The same action on the playback strip and on its own over the picture.
const char* skipLabel(SkipOffer offer, const Strings& text);
MenuCommand skipCommand(SkipOffer offer);

class SkipPrompt {
 public:
  struct Frame {
    std::optional<SkipOffer> offer;
    Vec3 head;
    Mat4 menuAt;
    Accent accent;
    int activeHand;
    uint8_t lost;
  };

  bool init(Uploader& uploader);
  void hide();
  // A bit for each hand whose fresh Choose hit the visible offer. Even
  // simultaneous hits send just one command.
  unsigned update(const Frame& frame, const ControllerState& input, const MenuPanels& menu,
                  Haptics& haptics);
  struct Pointer {
    int hand;
    Vec3 from, dot;
  };
  std::optional<Pointer> addTo(std::vector<OverlayDraw>& overlays);

 private:
  void place(const Frame& frame, MenuPanels menu);
  bool hit(Vec3 from, Vec3 dir, Vec3& dot) const;

  enum class Stage { Hidden, Placed, Visible };
  Stage stage_ = Stage::Hidden;
  SkipOffer offer_{};
  CurvedPanel panel_;
  CairoCanvas canvas_;
  std::optional<Pointer> pointer_;
};
