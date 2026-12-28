// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "pipelines.h"

#include "room_asset.h"
#include "scene_geometry.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/afterglow.frag.h"
#include "shaders/afterglow_horizon.frag.h"
#include "shaders/afterglow.vert.h"
#include "shaders/afterglow_stars.frag.h"
#include "shaders/afterglow_stars.vert.h"
#include "shaders/constellation.frag.h"
#include "shaders/constellation.vert.h"
#include "shaders/afterglow_light.frag.h"
#include "shaders/afterglow_light.vert.h"
#include "shaders/aurora.frag.h"
#include "shaders/aurora_fdm.frag.h"
#include "shaders/aurora_fsr.frag.h"
#include "shaders/background.frag.h"
#include "shaders/background.vert.h"
#include "shaders/fullscreen.vert.h"
#include "shaders/foveation_fsr.frag.h"
#include "shaders/foveation.frag.h"
#include "shaders/hills.frag.h"
#include "shaders/hills.vert.h"
#include "shaders/hills_night.frag.h"
#include "shaders/hills_night.vert.h"
#include "shaders/key_distance.frag.h"
#include "shaders/key_distance_tp10.frag.h"
#include "shaders/key_reach.frag.h"
#include "shaders/treehouse.frag.h"
#include "shaders/treehouse.vert.h"
#include "shaders/lodge.frag.h"
#include "shaders/lodge.vert.h"
#include "shaders/lodge_night.frag.h"
#include "shaders/lodge_night.vert.h"
#include "shaders/lodge_night_fdm.frag.h"
#include "shaders/lodge_night_fsr.frag.h"
#include "shaders/panel.frag.h"
#include "shaders/panel.vert.h"
#include "shaders/pointer.frag.h"
#include "shaders/pointer.vert.h"
#include "shaders/preview.frag.h"
#include "shaders/preview.vert.h"
#include "shaders/room.frag.h"
#include "shaders/room_average.frag.h"
#include "shaders/room_clear.frag.h"
#include "shaders/room.vert.h"
#include "shaders/station.frag.h"
#include "shaders/station.vert.h"
#include "shaders/station_sky.vert.h"
#include "shaders/station_sky.frag.h"
#include "shaders/screen.frag.h"
#include "shaders/screen.vert.h"
#include "shaders/screen_sharpen.frag.h"
#include "shaders/screen_hdr.frag.h"
#include "shaders/screen_sharpen_hdr.frag.h"
#include "shaders/screen_tp10.frag.h"
#include "shaders/screen_tp10_hdr.frag.h"
#include "shaders/screen_tp10_sharp.frag.h"
#include "shaders/screen_tp10_sharp_hdr.frag.h"
#include "shaders/screen_mip.frag.h"
#include "shaders/screen_mip_hdr.frag.h"
#include "shaders/screen_mip_sharp.frag.h"
#include "shaders/screen_mip_sharp_hdr.frag.h"
#include "shaders/screen_mip_tp10.frag.h"
#include "shaders/screen_mip_tp10_hdr.frag.h"
#include "shaders/screen_mip_tp10_sharp.frag.h"
#include "shaders/screen_mip_tp10_sharp_hdr.frag.h"
#include "shaders/snowfall.frag.h"
#include "shaders/snowfall.vert.h"
#include "shaders/surround_hdr.frag.h"
#include "shaders/surround_tp10_hdr.frag.h"
#include "shaders/surround.frag.h"
#include "shaders/surround.vert.h"
#include "shaders/surround_colour_key.frag.h"
#include "shaders/surround_colour_key_tp10.frag.h"
#include "shaders/surround_tp10.frag.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using Constants = Pipelines::Constants;

// The specialization constants' ids. surround.frag's (shaders/surround.frag
// says what each value means; kKeyFirst is in its COLOUR_KEY build alone), of
// which screen.frag shares kSource (shaders/screen.frag).
enum SurroundConstant : uint32_t {
  kProjection = 0,
  kSource = 1,
  kSeeThrough = 2,
  kSharpen = 3,
  kBalance = 4,
  kToneLook = 5,
  kKeyFirst = 6,
};
enum ScreenConstant : uint32_t { kScreenPass = 0, kSingleTap = 2 };
enum ScreenPass : int32_t { kOrdinary = 0, kRoomCapture = 1, kMounted = 2, kMountedNoBars = 3 };
// panel.frag's (shaders/panel.frag): which panel pipeline it is, 0 for kPanel.
enum PanelConstant : uint32_t { kPanelLook = 0 };
enum PanelLook : int32_t { kPointed = 1, kFaded = 2, kStars = 3, kOcclusion = 4 };

// lodge.frag.
enum LodgeConstant : uint32_t { kSnow = 0 };

// A general pipeline's projection, source or cut: the draw's.
constexpr int32_t kFromDraw = -1;
// kSharpen also accepts a third mode for uncut sRGB decoder frames.
constexpr int32_t kSharpenDisplay = 2;
// The COLOUR_KEY build's own cut and its common modes' projection (180, 360
// or fisheye).
constexpr int32_t kColourKeyCut = 4;
constexpr int32_t kKeyedProjection = 3;
constexpr int32_t kFrontHemisphere = 4;  // opaque 180, compressed decoder frames
constexpr int32_t kCorrectedFront = 5;   // large frames with stereo correction
constexpr int32_t kCorrectedFish = 6;    // as above, fisheye

// A common mode's source as the shader's constant (video.glsl's kSource...).
constexpr int32_t sourceConstant(Pipelines::SurroundSource source) {
  switch (source) {
    case Pipelines::kImage: return 0;
    case Pipelines::kPlanes: return 1;
    case Pipelines::kTp10: return 1;  // its own build of the shader, which ignores it
    default: return 2;                // a Y'CbCr image, of any chroma siting
  }
}

// surround.frag's general pipelines, everything from the draw, unsharpened;
// for a Q08C frame with its source.
constexpr Constants kGeneral = Constants{}
                                   .set(kProjection, kFromDraw)
                                   .set(kSource, kFromDraw)
                                   .set(kSeeThrough, kFromDraw)
                                   .set(kSharpen, false);
constexpr Constants kYcbcrGeneral = kGeneral.set(kSource, sourceConstant(Pipelines::kYcbcr));
constexpr Constants kYcbcrScreen =
    Constants{}.set(kScreenPass, kOrdinary).set(kSource, sourceConstant(Pipelines::kYcbcr));
constexpr Constants kTp10Tap = Constants{}
                                   .set(kScreenPass, kOrdinary)
                                   .set(kSource, sourceConstant(Pipelines::kTp10))
                                   .set(kSingleTap, true);
// screen.frag's TP10 build alone: the luma fits in descriptor zero.
constexpr Constants kSingleBandTap = kTp10Tap.set(3, true);

// The surround's vertex stage, for its general pipelines, the decoder frames'
// and the common and keyed ones.
constexpr Pipelines::Shader kSurroundVertex = kSpirv_surround_vert;

constexpr VkPrimitiveTopology kTriangles = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
constexpr VkPrimitiveTopology kStrip = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
constexpr bool kOpaque = false, kBlended = true;

// Surface ids in treehouse.glsl.
enum class Surface { Solid, Deck, Edges, Sky };
enum class Lighting { Fade, Dark, Lit };
constexpr Pipelines::Desc treehouse(Surface surface, Lighting light = Lighting::Fade) {
  return {kSpirv_treehouse_vert, kSpirv_treehouse_frag, kTriangles, surface == Surface::Edges,
          Constants{}.set(0, static_cast<int>(surface)).set(1, static_cast<int>(light)), Pipelines::Target::RoomMesh};
}

// The colour key's mask from its distances (keyReach()).
constexpr Pipelines::Desc kKeyReach{kSpirv_fullscreen_vert, kSpirv_key_reach_frag, kTriangles,
                                    kOpaque};

// Whether a table has a recipe for each id, in their order.
template <typename Recipe, size_t N>
constexpr bool inIdOrder(const Recipe (&recipes)[N]) {
  for (size_t i = 0; i < N; ++i)
    if (recipes[i].id != static_cast<int>(i)) return false;
  return true;
}

}  // namespace

// The scene's pipelines (get(), videoPipeline()).
constexpr Pipelines::Recipe Pipelines::kRecipes[kCount] = {
    {kSurround, "surround", {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque}},
    {kScreen, "screen", {kSpirv_screen_vert, kSpirv_screen_frag, kStrip, kBlended, {}, Target::Both}},
    {kPanel, "panel", {kSpirv_panel_vert, kSpirv_panel_frag, kStrip, kBlended, {}, Target::Both}},
    {kPointer, "pointer", {kSpirv_pointer_vert, kSpirv_pointer_frag, kStrip, kBlended, {}, Target::Both}},
    {kConstellation, "constellation",
     {kSpirv_constellation_vert, kSpirv_constellation_frag, kStrip, kBlended, {}, Target::Both}},
    {kSeatStar, "seat star",
     {kSpirv_pointer_vert, kSpirv_pointer_frag, kStrip, kBlended, {}, Target::RoomReadOnly}},
    {kPreview, "preview", {kSpirv_preview_vert, kSpirv_preview_frag, kStrip, kBlended, {}, Target::Both}},
    {kSurroundMask, "surround (mask first)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kPackedMask)}},
    {kSurroundSharpen, "surround (sharpened)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque, kGeneral.set(kSharpen, true)}},
    {kSurroundPlanesSharpen, "surround (sharpened planes)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kGeneral.set(kSource, sourceConstant(kPlanes)).set(kSeeThrough, kUncut).set(kSharpen, true)}},
    {kSurroundMaskSharpen, "surround (mask first, sharpened)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kPackedMask).set(kSharpen, true)}},
    {kScreenSharpen, "screen (sharpened)",
     {kSpirv_screen_vert, kSpirv_screen_sharpen_frag, kStrip, kBlended, {}, Target::Both}},
    {kSurroundMaskRedBlue, "surround (mask first, red and blue)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kPackedRedBlue)}},
    {kSurroundMaskRedBlueSharpen, "surround (mask first, red and blue, sharpened)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kPackedRedBlue).set(kSharpen, true)}},
    {kSurroundColourKey, "surround (colour key)",
     {kSurroundVertex, kSpirv_surround_colour_key_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kColourKeyCut)},
     kKeyMaskLayout},
    {kSurroundColourKeySharpen, "surround (colour key, sharpened)",
     {kSurroundVertex, kSpirv_surround_colour_key_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kColourKeyCut).set(kSharpen, true)},
     kKeyMaskLayout},
    {kPanelPointed, "panel (pointed)",
     {kSpirv_panel_vert, kSpirv_panel_frag, kStrip, kBlended,
      Constants{}.set(kPanelLook, kPointed), Target::Both}},
    {kPanelFaded, "panel (value held)",
     {kSpirv_panel_vert, kSpirv_panel_frag, kStrip, kBlended,
      Constants{}.set(kPanelLook, kFaded), Target::Both}},
    {kPanelStars, "panel (pointed, stars)",
     {kSpirv_panel_vert, kSpirv_panel_frag, kStrip, kBlended,
      Constants{}.set(kPanelLook, kStars), Target::Both}},
    {kPanelOcclusion, "panel (video light occlusion)",
     {kSpirv_panel_vert, kSpirv_panel_frag, kStrip, kBlended,
      Constants{}.set(kPanelLook, kOcclusion)}},
    {kBackground, "background",
     {kSpirv_background_vert, kSpirv_background_frag, kTriangles, kOpaque}},
    {kAurora, "aurora",
     {kSpirv_background_vert, kSpirv_aurora_frag, kTriangles, kOpaque}},
    {kAfterglow, "afterglow",
     {kSpirv_afterglow_vert, kSpirv_afterglow_frag, kTriangles, kOpaque}},
    {kAfterglowStars, "afterglow stars",
     {kSpirv_afterglow_stars_vert, kSpirv_afterglow_stars_frag, kTriangles, kBlended}},
    {kAfterglowLight, "afterglow light",
     {kSpirv_afterglow_light_vert, kSpirv_afterglow_light_frag, kTriangles, kBlended}},
    {kAfterglowHorizon, "afterglow horizon",
     {kSpirv_background_vert, kSpirv_afterglow_horizon_frag, kTriangles, kOpaque}},
    {kRoom, "room", {kSpirv_room_vert, kSpirv_room_frag, kTriangles, kOpaque, {}, Target::RoomMesh}},
    {kStation, "Space station",
     {kSpirv_station_vert, kSpirv_station_frag, kTriangles, kOpaque, {}, Target::RoomMesh}},
    {kStationSky, "Space station's sky",
     {kSpirv_station_sky_vert, kSpirv_station_sky_frag, kTriangles, kOpaque, {}, Target::RoomMesh}},
    {kHills, "Hollywood Hills",
     {kSpirv_hills_vert, kSpirv_hills_frag, kTriangles, kOpaque, {}, Target::RoomMesh}},
    {kHillsNight, "Hollywood Hills at night",
     {kSpirv_hills_night_vert, kSpirv_hills_night_frag, kTriangles, kBlended, {}, Target::RoomMesh}},
    {kSnowLodge, "Snow Lodge",
     {kSpirv_lodge_vert, kSpirv_lodge_frag, kTriangles, kOpaque, {}, Target::RoomMesh}},
    {kSnowLodgeSnow, "Snow Lodge's snow",
     {kSpirv_lodge_vert, kSpirv_lodge_frag, kTriangles, kOpaque, Constants{}.set(kSnow, true), Target::RoomMesh}},
    {kSnowLodgeNight, "Snow Lodge at night",
     {kSpirv_lodge_night_vert, kSpirv_lodge_night_frag, kTriangles, kBlended, {}, Target::RoomMesh}},
    {kSnowfall, "snowfall",
     {kSpirv_snowfall_vert, kSpirv_snowfall_frag, kTriangles, kBlended, {}, Target::RoomReadOnly}},
    {kTreehouse, "Treehouse", treehouse(Surface::Solid)},
    {kTreehouseDeck, "Treehouse's deck", treehouse(Surface::Deck)},
    {kTreehouseEdges, "Treehouse's edges", treehouse(Surface::Edges)},
    {kTreehouseDark, "Treehouse at night", treehouse(Surface::Solid, Lighting::Dark)},
    {kTreehouseDarkDeck, "Treehouse's deck at night", treehouse(Surface::Deck, Lighting::Dark)},
    {kTreehouseDarkEdges, "Treehouse's edges at night", treehouse(Surface::Edges, Lighting::Dark)},
    {kTreehouseDarkSky, "Treehouse's night sky", treehouse(Surface::Sky, Lighting::Dark)},
    {kTreehouseLit, "Treehouse in daylight", treehouse(Surface::Solid, Lighting::Lit)},
    {kTreehouseLitDeck, "Treehouse's deck in daylight", treehouse(Surface::Deck, Lighting::Lit)},
    {kTreehouseLitEdges, "Treehouse's edges in daylight", treehouse(Surface::Edges, Lighting::Lit)},
};

// The one-tap HDR pipelines always apply the colour balance, as the
// general HDR shader does.
constexpr Constants kHdrEquirect = kGeneral.set(kProjection, Pipelines::kEquirect)
                                       .set(kSource, sourceConstant(Pipelines::kTp10))
                                       .set(kSeeThrough, Pipelines::kUncut)
                                       .set(kBalance, true);

// Decoder frames' general pipelines (tp10(), q08c()).
constexpr Pipelines::Recipe Pipelines::kTp10Recipes[kDirectCount] = {
    {kDirectSurround, "surround (TP10)",
     {kSurroundVertex, kSpirv_surround_tp10_frag, kTriangles, kOpaque}},
    {kDirectMask, "surround (mask first, TP10)",
     {kSurroundVertex, kSpirv_surround_tp10_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kPackedMask)}},
    {kDirectScreen, "screen (TP10)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_frag, kStrip, kBlended, {}, Target::Both}},
    {kDirectMaskRedBlue, "surround (mask first, red and blue, TP10)",
     {kSurroundVertex, kSpirv_surround_tp10_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kPackedRedBlue)}},
    {kDirectColourKey, "surround (colour key, TP10)",
     {kSurroundVertex, kSpirv_surround_colour_key_tp10_frag, kTriangles, kOpaque,
      kGeneral.set(kSeeThrough, kColourKeyCut)},
     kKeyMaskLayout},
    {kDirectScreenTap, "screen (TP10, one tap)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_frag, kStrip, kBlended, kTp10Tap, Target::Both}},
    {kDirectScreenTapHdr, "screen (TP10, HDR, one tap)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_hdr_frag, kStrip, kOpaque, kTp10Tap, Target::Both}},
    {kDirectScreenBand, "screen (TP10, one tap, one band)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_frag, kStrip, kBlended, kSingleBandTap, Target::Both}},
    {kDirectScreenBandHdr, "screen (TP10, HDR, one tap, one band)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_hdr_frag, kStrip, kOpaque, kSingleBandTap, Target::Both}},
    {kDirectScreenHdr, "screen (TP10, HDR)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_hdr_frag, kStrip, kOpaque, {}, Target::Both}},
    {kDirectScreenSharp, "screen (TP10, sharpened)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_sharp_frag, kStrip, kBlended, {}, Target::Both}},
    {kDirectScreenSharpHdr, "screen (TP10, sharpened, HDR)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_sharp_hdr_frag, kStrip, kOpaque, {}, Target::Both}},
    {kDirectSurroundHdr, "surround (TP10, HDR)",
     {kSurroundVertex, kSpirv_surround_tp10_hdr_frag, kTriangles, kOpaque, kGeneral}},
    {kDirectEquirectHdr, "surround (TP10, HDR, 180 or 360)",
     {kSurroundVertex, kSpirv_surround_tp10_hdr_frag, kTriangles, kOpaque, kHdrEquirect}},
    {kDirectEquirectHdrLook, "surround (TP10, HDR, 180 or 360, tone look)",
     {kSurroundVertex, kSpirv_surround_tp10_hdr_frag, kTriangles, kOpaque,
      kHdrEquirect.set(kToneLook, true)}},
    {kDirectRoomTapHdr, "screen (TP10, HDR, one tap, no bars)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_hdr_frag, kStrip, kOpaque,
      kTp10Tap.set(kScreenPass, kMountedNoBars), Target::Room}},
    {kDirectRoomBandHdr, "screen (TP10, HDR, one tap, one band, no bars)",
     {kSpirv_screen_vert, kSpirv_screen_tp10_hdr_frag, kStrip, kOpaque,
      kSingleBandTap.set(kScreenPass, kMountedNoBars), Target::Room}},
};

// ... for Q08C frames: the ordinary shaders, with their source.
constexpr Pipelines::Recipe Pipelines::kQ08cRecipes[kQ08cCount] = {
    {kDirectSurround, "surround (Q08C)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque, kYcbcrGeneral}},
    {kDirectMask, "surround (mask first, Q08C)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kYcbcrGeneral.set(kSeeThrough, kPackedMask)}},
    {kDirectScreen, "screen (Q08C)",
     {kSpirv_screen_vert, kSpirv_screen_frag, kStrip, kBlended, kYcbcrScreen, Target::Both}},
    {kDirectMaskRedBlue, "surround (mask first, red and blue, Q08C)",
     {kSurroundVertex, kSpirv_surround_frag, kTriangles, kOpaque,
      kYcbcrGeneral.set(kSeeThrough, kPackedRedBlue)}},
    {kDirectColourKey, "surround (colour key, Q08C)",
     {kSurroundVertex, kSpirv_surround_colour_key_frag, kTriangles, kOpaque,
      kYcbcrGeneral.set(kSeeThrough, kColourKeyCut)},
     kKeyMaskLayout},
    {kDirectScreenTap, "screen (Q08C, one tap)",
     {kSpirv_screen_vert, kSpirv_screen_frag, kStrip, kBlended,
      kYcbcrScreen.set(kSingleTap, true), Target::Both}},
};

// HDR frames' planes' pipelines (screenHdr(), surroundHdr()).
constexpr Pipelines::Recipe Pipelines::kHdrRecipes[kHdrCount] = {
    {kHdrScreen, "screen (HDR)",
     {kSpirv_screen_vert, kSpirv_screen_hdr_frag, kStrip, kOpaque, {}, Target::Both}},
    {kHdrScreenSharpen, "screen (sharpened, HDR)",
     {kSpirv_screen_vert, kSpirv_screen_sharpen_hdr_frag, kStrip, kOpaque, {}, Target::Both}},
    {kHdrSurround, "surround (HDR)",
     {kSurroundVertex, kSpirv_surround_hdr_frag, kTriangles, kOpaque, kGeneral}},
    {kHdrSurroundSharpen, "surround (sharpened, HDR)",
     {kSurroundVertex, kSpirv_surround_hdr_frag, kTriangles, kOpaque,
      kGeneral.set(kSharpen, true)}},
};

Pipelines::~Pipelines() {
  if (!gpu_) return;
  VkDevice d = gpu_->device();
  std::vector<VkPipeline> pipelines;
  for (const VkPipeline* slot : pipelineSlots_) pipelines.push_back(*slot);
  std::vector<VkPipelineLayout> layouts;
  for (const VkPipelineLayout* slot : layoutSlots_) layouts.push_back(*slot);
  // Each handle once, even from a slot registered twice.
  auto once = [](auto& handles) {
    std::sort(handles.begin(), handles.end());
    handles.erase(std::unique(handles.begin(), handles.end()), handles.end());
  };
  once(pipelines);
  once(layouts);
  std::vector<VkSampler> samplers(std::begin(samplers_), std::end(samplers_));
  const VkDescriptorSetLayout setLayouts[2] = {setLayout_, keyMaskSetLayout_};
  gpu_->retire([d, pipelines, samplers, layouts, setLayouts] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkSampler s : samplers)
      if (s) vkDestroySampler(d, s, nullptr);
    for (VkPipelineLayout l : layouts)
      if (l) vkDestroyPipelineLayout(d, l, nullptr);
    for (VkDescriptorSetLayout l : setLayouts)
      if (l) vkDestroyDescriptorSetLayout(d, l, nullptr);
  });
  gpu_->retire(dummyImage_);
}

void Pipelines::dropIntro() {
  // Clear the registered slots now. The last two eyes may still be in flight.
  const Variants old = pipelines_[kConstellation];
  pipelines_[kConstellation] = {};
  gpu_->retire([d = gpu_->device(), old] {
    for (VkPipeline p : old.main) if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkPipeline p : old.plain) if (p) vkDestroyPipeline(d, p, nullptr);
  });
}

bool Pipelines::init(GpuContext& gpu, const EyeTargets& targets,
                     VkRenderPass distancePass, VkRenderPass reachPass, bool intro) {
  gpu_ = &gpu;
  eyePass_ = targets.renderPass();
  plainEyePass_ = targets.plainRenderPass();
  roomPass_ = targets.renderPass(true);
  smoothPass_ = targets.smoothPass();
  plainRoomPass_ = targets.plainRenderPass(true);
  distancePass_ = distancePass;
  VkDevice d = gpu.device();
  VkDescriptorSetLayoutBinding bindings[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    bindings[i].binding = i;
    bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bindings[i].descriptorCount = 1;
    bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  }
  VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  setInfo.flags = VK_DESCRIPTOR_SET_LAYOUT_CREATE_PUSH_DESCRIPTOR_BIT_KHR;
  setInfo.bindingCount = 2;
  setInfo.pBindings = bindings;
  if (!gpu.check(vkCreateDescriptorSetLayout(d, &setInfo, nullptr, &setLayout_), "set layout"))
    return false;
  // The colour key's mask: one image, bound as a set of its own.
  VkDescriptorSetLayoutCreateInfo maskInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
  maskInfo.bindingCount = 1;
  maskInfo.pBindings = bindings;
  if (!gpu.check(vkCreateDescriptorSetLayout(d, &maskInfo, nullptr, &keyMaskSetLayout_),
                 "key mask set layout") ||
      !createLayout({setLayout_}, layout_, "pipeline layout") ||
      !createLayout({setLayout_, keyMaskSetLayout_}, keyLayout_, "colour key pipeline layout"))
    return false;
  if (!createSamplers() || !createDummy()) return false;

  static_assert(inIdOrder(kRecipes), "kRecipes: one recipe per Id, in Id order");
  std::vector<Job> jobs;
  addRecipes(jobs, kRecipes, pipelines_, layout_, keyLayout_,
             intro ? nullptr : &kRecipes[kConstellation]);
  addRoomCapture(jobs, kRecipes[kScreen].desc, capture_[0], layout_);
  if (gpu.caps().attachmentRate && targets.foveated()) {
    add(jobs, {kSpirv_fullscreen_vert, kSpirv_room_clear_frag, kTriangles, kOpaque},
        roomPass_, "screen depth", &screenDepth_, layout_);
  }
  // Fragment size comes from mutually exclusive SPIR-V capabilities. Select
  // the device's modules for both passes before createAll loads any of them.
  if (gpu.caps().foveation) {
    const bool rate = gpu.caps().attachmentRate;
    const Shader aurora = rate ? Shader{kSpirv_aurora_fsr_frag} : Shader{kSpirv_aurora_fdm_frag};
    for (Job& job : jobs)
      if (job.desc.fragment.code == kSpirv_aurora_frag) job.desc.fragment = aurora;
    const Shader view = rate ? Shader{kSpirv_foveation_fsr_frag} : Shader{kSpirv_foveation_frag};
    addVariants(jobs, {kSpirv_fullscreen_vert, view, kTriangles, kBlended, {}, Target::Both},
                "foveation view", foveation_, layout_);
  }
  addSurround(jobs, {kImage, kPlanes}, kSpirv_surround_frag, layout_);
  for (SurroundSource source : {kImage, kPlanes})
    addKeyed(jobs, source, kSpirv_surround_colour_key_frag, kSpirv_key_distance_frag, keyLayout_,
             layout_);
  // Snow Lodge's trees read it too.
  if (gpu.caps().foveation)
    for (Job& job : jobs)
      if (job.desc.fragment.code == kSpirv_lodge_night_frag) {
        if (gpu.caps().attachmentRate) job.desc.fragment = kSpirv_lodge_night_fsr_frag;
        else job.desc.fragment = kSpirv_lodge_night_fdm_frag;
      }
  add(jobs, kKeyReach, reachPass, "colour key reach", &keyReach_);
  return createAll(jobs);
}

bool Pipelines::initTp10(VkDescriptorSetLayout setLayout, VkDescriptorSetLayout maskSetLayout) {
  static_assert(inIdOrder(kTp10Recipes), "kTp10Recipes: one recipe per kDirect..., in order");
  std::vector<Job> jobs;
  if (!addDirect(jobs, setLayout, maskSetLayout, kTp10Recipes, tp10Layout_, tp10KeyLayout_, tp10_))
    return false;
  addRoomCapture(jobs, kTp10Recipes[kDirectScreen].desc, captureTp10_[0], tp10Layout_);
  addRoomCapture(jobs, kTp10Recipes[kDirectScreenHdr].desc, captureTp10_[1], tp10Layout_);
  addSurround(jobs, {kTp10}, kSpirv_surround_tp10_frag, tp10Layout_);
  addKeyed(jobs, kTp10, kSpirv_surround_colour_key_tp10_frag, kSpirv_key_distance_tp10_frag,
           tp10KeyLayout_, tp10Layout_);
  return createAll(jobs);
}

bool Pipelines::initQ08c(const VkDescriptorSetLayout* setLayouts) {
  static_assert(inIdOrder(kQ08cRecipes), "kQ08cRecipes: one recipe per kDirect..., in order");
  // All sitings in one batch.
  std::vector<Job> jobs;
  for (int s = 0; s < kQ08cSitings; ++s) {
    if (!addDirect(jobs, setLayouts[s], keyMaskSetLayout_, kQ08cRecipes, q08cLayout_[s],
                   q08cKeyLayout_[s], q08c_[s]))
      return false;
    // Sharpen can change while a frame is held. Cover every general draw
    // with the same sampler and layout, including the colour key's mask.
    for (int i = 0; i <= kDirectColourKey; ++i) {
      const Recipe& recipe = kQ08cRecipes[i];
      Desc sharp = recipe.desc;
      if (i == kDirectScreen) sharp.fragment = kSpirv_screen_sharpen_frag;
      else sharp.constants = sharp.constants.set(kSharpen, true);
      addVariants(jobs, sharp, recipe.name, q08cSharp_[s][i],
                  recipe.layout == kKeyMaskLayout ? q08cKeyLayout_[s] : q08cLayout_[s]);
    }
    Desc tap = kQ08cRecipes[kDirectSurround].desc;
    tap.constants = tap.constants.set(kSeeThrough, kUncut).set(kSharpen, true);
    addVariants(jobs, tap, "surround (Q08C, sharpened, one tap)", q08cSharpTap_[s], q08cLayout_[s]);
    tap.constants = tap.constants.set(kSharpen, kSharpenDisplay);
    addVariants(jobs, tap, "surround (Q08C, sharpened in sRGB)", q08cSharpDisplay_[s], q08cLayout_[s]);
    const auto source = static_cast<SurroundSource>(kYcbcr + s);
    addRoomCapture(jobs, kQ08cRecipes[kDirectScreen].desc, captureQ08c_[s], q08cLayout_[s]);
    addSurround(jobs, {source}, kSpirv_surround_frag, q08cLayout_[s]);
    addKeyed(jobs, source, kSpirv_surround_colour_key_frag, kSpirv_key_distance_frag,
             q08cKeyLayout_[s], q08cLayout_[s]);
  }
  return createAll(jobs);
}

bool Pipelines::initSmooth() {
  if (smoothReady_) return *smoothReady_;
  std::vector<Job> jobs;
  for (const Recipe& recipe : kRecipes)
    if (recipe.desc.target == Target::RoomMesh || recipe.desc.target == Target::RoomReadOnly)
      add(jobs, recipe.desc, smoothPass_, recipe.name, &pipelines_[recipe.id].smooth, layout_);
  add(jobs, {kSpirv_fullscreen_vert, kSpirv_room_average_frag, kTriangles, kOpaque}, roomPass_,
      "room average", &roomAverage_, layout_);
  smoothReady_ = createAll(jobs);
  return *smoothReady_;
}

bool Pipelines::initHdr() {
  static_assert(inIdOrder(kHdrRecipes), "kHdrRecipes: one recipe per kHdr..., in order");
  std::vector<Job> jobs;
  addRecipes(jobs, kHdrRecipes, hdr_, layout_, keyLayout_);
  addRoomCapture(jobs, kHdrRecipes[kHdrScreen].desc, capture_[1], layout_);
  return createAll(jobs);
}

bool Pipelines::initMipmaps(bool tp10, bool q08c, bool hdr) {
  std::vector<Job> jobs;
  for (int i = kPlanes; i < kSourceCount; ++i) {
    const auto source = static_cast<SurroundSource>(i);
    if ((source == kTp10 && !tp10) || (source >= kYcbcr && !q08c)) continue;
    const auto layout = source == kTp10   ? tp10KeyLayout_
                        : source >= kYcbcr ? q08cKeyLayout_[i - kYcbcr]
                                           : keyLayout_;
    const auto constants = Constants{}.set(kScreenPass, kOrdinary).set(kSource, sourceConstant(source));
    auto addScreen = [&](Shader shader, bool high, bool sharp) {
      addVariants(jobs, {kSpirv_screen_vert, shader, kStrip, high ? kOpaque : kBlended,
                         constants, Target::Both},
                  "screen (direct mipmaps)", mip_[i][high][sharp], layout);
    };
    if (source == kTp10) {
      addScreen(kSpirv_screen_mip_tp10_frag, false, false);
      addScreen(kSpirv_screen_mip_tp10_sharp_frag, false, true);
      if (hdr) {
        addScreen(kSpirv_screen_mip_tp10_hdr_frag, true, false);
        addScreen(kSpirv_screen_mip_tp10_sharp_hdr_frag, true, true);
      }
    } else {
      addScreen(kSpirv_screen_mip_frag, false, false);
      addScreen(kSpirv_screen_mip_sharp_frag, false, true);
      if (hdr && source == kPlanes) {
        addScreen(kSpirv_screen_mip_hdr_frag, true, false);
        addScreen(kSpirv_screen_mip_sharp_hdr_frag, true, true);
      }
    }
  }
  return createAll(jobs);
}

void Pipelines::addRoomCapture(std::vector<Job>& jobs, Desc screen, VkPipeline& pipeline,
                               VkPipelineLayout layout) {
  screen.constants = screen.constants.set(kScreenPass, kRoomCapture);
  add(jobs, screen, plainEyePass_, "room light capture", &pipeline, layout);
}

void Pipelines::addVariants(std::vector<Job>& jobs, const Desc& desc, const char* name,
                            Variants& variants, VkPipelineLayout layout) {
  for (bool depth : {false, true}) {
    if (depth && desc.target == Target::Scene) continue;
    if (!depth && desc.target != Target::Scene && desc.target != Target::Both) continue;
    const VkRenderPass main = depth ? roomPass_ : eyePass_;
    const VkRenderPass plain = depth ? plainRoomPass_ : plainEyePass_;
    Desc variant = desc;
    if (depth && desc.vertex.code == kSpirv_screen_vert && desc.target == Target::Both)
      variant.constants = desc.constants.set(kScreenPass, kMounted);
    add(jobs, variant, main, name, &variants.main[depth], layout);
    if (plain != main) add(jobs, variant, plain, name, &variants.plain[depth], layout);
  }
}

template <size_t N>
void Pipelines::addRecipes(std::vector<Job>& jobs, const Recipe (&recipes)[N],
                           Variants* pipelines, VkPipelineLayout layout,
                           VkPipelineLayout keyLayout, const Recipe* skip) {
  for (const Recipe& recipe : recipes) {
    if (&recipe == skip) continue;
    const VkPipelineLayout l = recipe.layout == kKeyMaskLayout ? keyLayout : layout;
    addVariants(jobs, recipe.desc, recipe.name, pipelines[recipe.id], l);
  }
}

template <size_t N>
bool Pipelines::addDirect(std::vector<Job>& jobs, VkDescriptorSetLayout setLayout,
                          VkDescriptorSetLayout maskSetLayout, const Recipe (&recipes)[N],
                          VkPipelineLayout& layout, VkPipelineLayout& keyLayout,
                          Variants (&pipelines)[kDirectCount]) {
  if (!createLayout({setLayout}, layout, "decoder frames' pipeline layout") ||
      !createLayout({setLayout, maskSetLayout}, keyLayout, "decoder frames' colour key layout"))
    return false;
  addRecipes(jobs, recipes, pipelines, layout, keyLayout);
  return true;
}

bool Pipelines::createLayout(std::initializer_list<VkDescriptorSetLayout> sets,
                             VkPipelineLayout& layout, const char* what) {
  VkPushConstantRange push{};
  push.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  push.size = kPushConstantBytes;
  VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  layoutInfo.setLayoutCount = static_cast<uint32_t>(sets.size());
  layoutInfo.pSetLayouts = sets.begin();
  layoutInfo.pushConstantRangeCount = 1;
  layoutInfo.pPushConstantRanges = &push;
  layoutSlots_.push_back(&layout);
  return gpu_->check(vkCreatePipelineLayout(gpu_->device(), &layoutInfo, nullptr, &layout), what);
}

// The colour key's common pipelines: projection 3 (180, 360 or fisheye), its
// cut (4) and the colour balance, without and with the tone look, for the eye
// pass with a density map alone (foveation off, a cubemap and the rest take
// the general ones). Each again with its mask read first (constant 6), for a
// mask that holds a shrink's reach. Its distance pass reads the source from
// the push constants.
void Pipelines::addKeyed(std::vector<Job>& jobs, SurroundSource source, Shader fragment,
                         Shader distance, VkPipelineLayout keyLayout, VkPipelineLayout layout) {
  for (int first = 0; first < 2; ++first)
    for (int look = 0; look < 2; ++look) {
      Constants constants = Constants{}
                                .set(kProjection, kKeyedProjection)
                                .set(kSource, sourceConstant(source))
                                .set(kSeeThrough, kColourKeyCut)
                                .set(kSharpen, false)
                                .set(kBalance, true)
                                .set(kToneLook, look);
      // The mask-first twin alone has the constant in its map.
      if (first) constants = constants.set(kKeyFirst, true);
      add(jobs, {kSurroundVertex, fragment, kTriangles, kOpaque, constants}, eyePass_,
          "surround (colour key, common mode)", &keyed_[first][look][source], keyLayout);
    }
  add(jobs, {kSpirv_fullscreen_vert, distance, kTriangles, kOpaque}, distancePass_,
      "colour key distances", &keyDistance_[source], layout);
}

void Pipelines::add(std::vector<Job>& jobs, const Desc& desc, VkRenderPass pass, const char* what,
                    VkPipeline* pipeline, VkPipelineLayout layout) {
  jobs.push_back({desc, pass, layout, what, pipeline});
  pipelineSlots_.push_back(pipeline);
}

void Pipelines::addSurround(std::vector<Job>& jobs, std::initializer_list<SurroundSource> sources,
                            Shader fragment, VkPipelineLayout layout) {
  for (SurroundSource source : sources)
    for (int finish = 0; finish < kFinishCount; ++finish)
      for (int p = 0; p < kProjectionCount; ++p)
        for (const SurroundCut c :
             {kUncut, kPackedMask, kGreenScreen, kPackedRedBlue, kGreenScreenShrink})
          for (int plain = 0; plain < (plainEyePass_ == eyePass_ ? 1 : 2); ++plain) {
            if (c == kPackedRedBlue && p != kFisheye) continue;
            // Shrink's cut: not for cubemaps or with the look (the general ones).
            if (c == kGreenScreenShrink && (p == kCubemap || finish == kLookBalanced)) continue;
            // The look's pipelines apply the colour balance too.
            const Constants constants = Constants{}
                                            .set(kProjection, p)
                                            .set(kSource, sourceConstant(source))
                                            .set(kSeeThrough, c)
                                            .set(kSharpen, false)
                                            .set(kBalance, finish != kAsItIs)
                                            .set(kToneLook, finish == kLookBalanced);
            add(jobs, {kSurroundVertex, fragment, kTriangles, kOpaque, constants},
                plain ? plainEyePass_ : eyePass_, "surround (common mode)",
                &surround_[finish][plain][p][source][c], layout);
          }
  for (SurroundSource source : sources) {
    if (source < kTp10) continue;
    const Constants front = kGeneral.set(kProjection, kFrontHemisphere)
                                    .set(kSource, sourceConstant(source))
                                    .set(kSeeThrough, kUncut);
    add(jobs, {kSurroundVertex, fragment, kTriangles, kOpaque, front}, eyePass_,
        "surround (compressed, 180)", &front_[source], layout);
    add(jobs, {kSurroundVertex, fragment, kTriangles, kOpaque, front.set(kProjection, kCorrectedFront)},
        eyePass_, "surround (compressed, corrected 180)", &correctedFront_[source], layout);
    add(jobs, {kSurroundVertex, fragment, kTriangles, kOpaque, front.set(kProjection, kCorrectedFish)},
        eyePass_, "surround (compressed, corrected fisheye)", &correctedFish_[source], layout);
  }
}

// With nothing cached yet (after an update) a batch's compiles add up to
// seconds on the Frame. Its threads: one per core but one, which stays with
// the runtime (SteamVR shows its loading view meanwhile), at most 8: past that
// the longest single compiles (the general surround pipelines) set a batch's
// length, and each thread holds a compiler's memory.
bool Pipelines::createAll(const std::vector<Job>& jobs) {
  // Each shader's module, made once for the batch: most jobs share theirs.
  // Modules are only read while pipelines are made, on any thread.
  std::vector<std::pair<const uint32_t*, VkShaderModule>> modules;
  auto moduleFor = [&](const uint32_t* code, size_t bytes, const char* what) {
    for (const auto& m : modules)
      if (m.first == code) return m.second;
    modules.emplace_back(code, module(code, bytes, what));
    return modules.back().second;
  };
  std::vector<std::pair<VkShaderModule, VkShaderModule>> stages;  // vertex, fragment per job
  bool ok = true;
  for (const Job& job : jobs) {
    stages.emplace_back(moduleFor(job.desc.vertex.code, job.desc.vertex.bytes, job.what),
                        VK_NULL_HANDLE);
    if (stages.back().first)
      stages.back().second =
          moduleFor(job.desc.fragment.code, job.desc.fragment.bytes, job.what);
    if (!stages.back().second) {
      ok = false;
      break;
    }
  }
  if (ok) {
    // Each job writes only its own pipeline; the pipeline cache synchronizes
    // itself (GpuContext makes it without EXTERNALLY_SYNCHRONIZED).
    auto make = [&](size_t i) {
      *jobs[i].pipeline = create(jobs[i].desc, stages[i].first, stages[i].second, jobs[i].pass,
                                 jobs[i].what, jobs[i].layout);
    };
    // NVIDIA's driver sets up part of its compiler when a device first compiles
    // a pipeline, and can crash if a second thread compiles meanwhile. So this
    // thread starts alone, with the short jobs at the end, until the cache has
    // grown: a pipeline already in it isn't compiled.
    size_t count = jobs.size();
    if (gpu_->caps().driverId == VK_DRIVER_ID_NVIDIA_PROPRIETARY) {
      const size_t cached = gpu_->pipelineCacheSize();
      while (count && gpu_->pipelineCacheSize() == cached) make(--count);
    }
    std::atomic<size_t> next{0};
    auto work = [&] {
      for (size_t i; (i = next++) < count;) make(i);
    };
    // This thread works the queue too; a worker that can't start leaves its
    // share to the others.
    const unsigned cores = std::thread::hardware_concurrency();  // 0: unknown
    const size_t threads =
        std::min<size_t>(cores ? std::clamp(cores, 2u, 9u) - 1 : 4, count);
    std::vector<std::thread> workers;
    workers.reserve(threads ? threads - 1 : 0);
    try {
      while (workers.size() + 1 < threads) workers.emplace_back(work);
    } catch (const std::system_error&) {
    }
    work();
    for (std::thread& t : workers) t.join();
  }
  for (const auto& m : modules) vkDestroyShaderModule(gpu_->device(), m.second, nullptr);
  if (!ok) return false;
  for (const Job& job : jobs)
    if (!*job.pipeline) return false;
  return true;
}

VkShaderModule Pipelines::module(const uint32_t* code, size_t bytes, const char* what) {
  VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
  info.codeSize = bytes;
  info.pCode = code;
  VkShaderModule m = VK_NULL_HANDLE;
  gpu_->check(vkCreateShaderModule(gpu_->device(), &info, nullptr, &m), what);
  return m;
}

VkPipeline Pipelines::create(const Desc& desc, VkRenderPass pass, const char* what) {
  const VkShaderModule vertex = module(desc.vertex.code, desc.vertex.bytes, what);
  const VkShaderModule fragment =
      vertex ? module(desc.fragment.code, desc.fragment.bytes, what) : VK_NULL_HANDLE;
  const VkPipeline pipeline =
      fragment ? create(desc, vertex, fragment, pass, what, VK_NULL_HANDLE) : VK_NULL_HANDLE;
  vkDestroyShaderModule(gpu_->device(), vertex, nullptr);
  vkDestroyShaderModule(gpu_->device(), fragment, nullptr);
  return pipeline;
}

VkPipeline Pipelines::create(const Desc& desc, VkShaderModule vertex, VkShaderModule fragment,
                             VkRenderPass pass, const char* what, VkPipelineLayout layout) {
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vertex;
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fragment;
  stages[1].pName = "main";
  const Constants& constants = desc.constants;
  VkSpecializationMapEntry entries[kMaxConstants] = {};
  for (uint32_t i = 0; i < constants.count; ++i)
    entries[i] = {i, i * static_cast<uint32_t>(sizeof(int32_t)), sizeof(int32_t)};
  const VkSpecializationInfo specialization{constants.count, entries,
                                            constants.count * sizeof(int32_t), constants.values};
  if (constants.count) stages[1].pSpecializationInfo = &specialization;
  if (desc.vertex.code == kSpirv_treehouse_vert) stages[0].pSpecializationInfo = &specialization;

  // Only a room reads a mesh. All other draws generate their vertices.
  const bool mesh = desc.target == Target::RoomMesh;
  const VkVertexInputBindingDescription binding{0, sizeof(RoomVertex), VK_VERTEX_INPUT_RATE_VERTEX};
  const VkVertexInputAttributeDescription attributes[] = {
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(RoomVertex, position)},
      {1, 0, VK_FORMAT_R16G16_UNORM, offsetof(RoomVertex, uv)},
      {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(RoomVertex, weights)},
      {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(RoomVertex, zones[0])},
      {4, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(RoomVertex, zones[1])},
      {5, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(RoomVertex, tint)}};
  VkPipelineVertexInputStateCreateInfo vertexInput{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  if (mesh) {
    vertexInput.vertexBindingDescriptionCount = 1;
    vertexInput.pVertexBindingDescriptions = &binding;
    vertexInput.vertexAttributeDescriptionCount = sizeof(attributes) / sizeof(attributes[0]);
    vertexInput.pVertexAttributeDescriptions = attributes;
  }
  VkPipelineInputAssemblyStateCreateInfo assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = desc.topology;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  // The room's CCW faces are upright in the image. The picture and overlays
  // are layered in draw order even when the room has written depth.
  VkPipelineRasterizationStateCreateInfo raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.cullMode = mesh ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
  raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = pass == smoothPass_ ? EyeTargets::kRoomSamples : VK_SAMPLE_COUNT_1_BIT;
  VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  const bool readOnly = desc.target == Target::RoomReadOnly || (mesh && desc.blend);
  depth.depthTestEnable = mesh || readOnly;
  depth.depthWriteEnable = mesh && !readOnly;
  depth.depthCompareOp = readOnly ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_LESS;
  VkPipelineColorBlendAttachmentState attachment{};
  attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  const bool clears = desc.fragment.code == kSpirv_room_clear_frag;
  if (clears || desc.fragment.code == kSpirv_room_average_frag) {
    depth.depthTestEnable = depth.depthWriteEnable = VK_TRUE;
    depth.depthCompareOp = VK_COMPARE_OP_ALWAYS;
  }
  if (clears) attachment.colorWriteMask = 0;
  if (desc.blend) {
    attachment.blendEnable = VK_TRUE;
    attachment.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment.colorBlendOp = VK_BLEND_OP_ADD;
    attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    attachment.alphaBlendOp = VK_BLEND_OP_ADD;
  }
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &attachment;
  const VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamicInfo{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamicInfo.dynamicStateCount = 2;
  dynamicInfo.pDynamicStates = dynamic;

  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  constexpr VkPipelineFragmentShadingRateStateCreateInfoKHR rate{
      VK_STRUCTURE_TYPE_PIPELINE_FRAGMENT_SHADING_RATE_STATE_CREATE_INFO_KHR, nullptr, {1, 1},
      {VK_FRAGMENT_SHADING_RATE_COMBINER_OP_KEEP_KHR, VK_FRAGMENT_SHADING_RATE_COMBINER_OP_REPLACE_KHR}};
  if (gpu_->caps().attachmentRate && eyePass_ != plainEyePass_ && (pass == eyePass_ || pass == roomPass_))
    info.pNext = &rate;
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertexInput;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  if (pass == roomPass_ || pass == plainRoomPass_ || pass == smoothPass_) info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamicInfo;
  info.layout = layout ? layout : layout_;
  info.flags = layout && (layout == tp10Layout_ || layout == tp10KeyLayout_)
                   ? VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT
                   : 0;
  info.renderPass = pass;
  info.subpass = 0;
  VkPipeline pipeline = VK_NULL_HANDLE;
  // Keep the one-shot intro out of the cache loaded on every launch.
  const VkPipelineCache cache =
      desc.vertex.code == kSpirv_constellation_vert ? VK_NULL_HANDLE : gpu_->pipelineCache();
  gpu_->check(vkCreateGraphicsPipelines(gpu_->device(), cache, 1, &info, nullptr, &pipeline), what);
  return pipeline;
}

bool Pipelines::createSamplers() {
  const GpuCapabilities& caps = gpu_->caps();
  auto make = [&](SamplerId id, float anisotropy, float maxLod, VkSamplerAddressMode u,
                  const char* what) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = VK_FILTER_LINEAR;
    info.minFilter = VK_FILTER_LINEAR;
    info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    info.addressModeU = u;
    info.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    const float most = std::min(anisotropy, caps.maxAnisotropy);
    info.anisotropyEnable = caps.samplerAnisotropy && most > 1.0f ? VK_TRUE : VK_FALSE;
    info.maxAnisotropy = info.anisotropyEnable ? most : 1.0f;
    info.minLod = 0.0f;
    info.maxLod = maxLod;
    return gpu_->check(vkCreateSampler(gpu_->device(), &info, nullptr, &samplers_[id]), what);
  };
  const VkSamplerAddressMode clamp = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  return make(kVideoTrilinear, 16.0f, VK_LOD_CLAMP_NONE, clamp, "video sampler") &&
         make(kVideoBase, 1.0f, 0.0f, clamp, "video base level sampler") &&
         make(kCanvas, 8.0f, VK_LOD_CLAMP_NONE, clamp, "canvas sampler") &&
         make(kSky, 1.0f, VK_LOD_CLAMP_NONE, clamp, "sky sampler") &&
         make(kChroma, 1.0f, 0.0f, clamp, "chroma sampler") &&
         make(kRepeat, 1.0f, VK_LOD_CLAMP_NONE, VK_SAMPLER_ADDRESS_MODE_REPEAT, "repeating sampler");
}

bool Pipelines::createDummy() {
  if (!gpu_->createImage(1, 1, 1, VK_FORMAT_R8G8B8A8_SRGB,
                         VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, dummyImage_,
                         "placeholder texture"))
    return false;
  VkCommandBuffer cmd = gpu_->beginOneShot();
  if (!cmd) return false;
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = 0;
  b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = dummyImage_.image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                       nullptr, 0, nullptr, 1, &b);
  const VkClearColorValue clear{{0.0f, 0.0f, 0.0f, 0.0f}};
  vkCmdClearColorImage(cmd, dummyImage_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1,
                       &b.subresourceRange);
  b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &b);
  if (gpu_->submitOneShot(cmd) == 0) return false;
  dummy_.image = dummyImage_.image;
  dummy_.view = dummyImage_.view;
  dummy_.width = dummy_.height = 1;
  return true;
}

void Pipelines::bindTextures(VkCommandBuffer cmd, const Texture* texture, SamplerId sampler,
                             const Texture* second) const {
  VkDescriptorImageInfo images[2] = {};
  images[0].sampler = samplers_[sampler];
  images[0].imageView = texture ? texture->view : dummy_.view;
  images[0].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  images[1].sampler = samplers_[kChroma];
  images[1].imageView = second ? second->view : dummy_.view;
  images[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[i].pImageInfo = &images[i];
  }
  gpu_->cmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, writes);
}

void Pipelines::bindQ08c(VkCommandBuffer cmd, int siting, const Texture& frame) const {
  const VkDescriptorImageInfo images[2] = {
      {VK_NULL_HANDLE, frame.view, VK_IMAGE_LAYOUT_GENERAL},  // the set layout's sampler
      {samplers_[kChroma], dummy_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
  VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                    {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
  for (uint32_t i = 0; i < 2; ++i) {
    writes[i].dstBinding = i;
    writes[i].descriptorCount = 1;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[i].pImageInfo = &images[i];
  }
  gpu_->cmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, q08cLayout_[siting], 0, 2,
                             writes);
}

void Pipelines::bindExtra(VkCommandBuffer cmd, int q08cSiting, VkDescriptorSet set) const {
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          q08cSiting >= 0 ? q08cKeyLayout_[q08cSiting] : keyLayout_, 1, 1, &set, 0,
                          nullptr);
}
