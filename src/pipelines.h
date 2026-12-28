// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "eye_targets.h"
#include "gpu_context.h"
#include "texture.h"
#include "video_format.h"

#include <vulkan/vulkan.h>

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <vector>

// The scene's pipelines, made once at startup against the eye render pass,
// whatever the settings (docs/vulkan-renderer.md, 2.5), with their one
// descriptor set layout (two combined image samplers, pushed per draw: the
// draw's texture and a second one, a video's chroma), pipeline layout (that set and 256
// bytes of push constants) and samplers (2.6). The colour key's pipelines
// also read its mask (KeyMask) as set 1, through layouts of their own.
class Pipelines {
 public:
  // kSurround... : surround.frag's general pipelines (the common modes have
  // their own, surround()); kSurroundMask with the packed mask looked up
  // first, for packed alpha passthrough (...RedBlue: its blue second layer
  // too, MaskColours); kSurroundColourKey with a flat background's colour
  // key, the only ones with its code but keyed(); the ...Sharpen ones: the
  // video shaders with sharpening, for a strength above 0 (videoPipeline()).
  enum Id {
    kSurround,
    kScreen,
    kPanel,
    kPointer,
    kConstellation,   // first-run animation only
    kSeatStar,
    kPreview,
    kSurroundMask,
    kSurroundSharpen,
    kSurroundPlanesSharpen,  // one tap per sample, without a mask or key
    kSurroundMaskSharpen,
    kScreenSharpen,
    kSurroundMaskRedBlue,
    kSurroundMaskRedBlueSharpen,
    kSurroundColourKey,
    kSurroundColourKeySharpen,
    kPanelPointed,  // the panel with a pointed or pressed control (kPanel: every other one)
    kPanelFaded,    // the browser fading away while a value is held
    kPanelStars,    // as kPanelPointed, with the empty stars of an unrated list row pointed at
    kPanelOcclusion,  // masks the video light behind a panel
    kBackground,      // the room-fixed sky's cubemap, behind a flat screen
    kAurora,          // ... or SteamVR's environment (aurora.frag)
    kAfterglow,       // ... or Afterglow (afterglow.vert)
    kAfterglowStars,  // its stars, with a picture open (afterglow_stars.vert)
    kAfterglowLight,  // the picture's light over Afterglow (afterglow_light.vert)
    kAfterglowHorizon,  // Afterglow's horizon alone, with a picture open (afterglow_horizon.frag)
    kRoom,            // a baked mesh, with depth
    kStation,         // the cabin of Space station
    kStationSky,      // the Earth and the stars outside it
    kHills,           // the house in Hollywood Hills
    kHillsNight,      // everything outside it
    kSnowLodge,       // the porch and the clearing in Snow Lodge
    kSnowLodgeSnow,
    kSnowLodgeNight,  // everything around it
    kSnowfall,        // its falling snow
    kTreehouse,       // Treehouse
    kTreehouseDeck,   // its deck, which mirrors the film
    kTreehouseEdges,  // leaves, ropes and outlines, drawn over the rest
    kTreehouseDark,
    kTreehouseDarkDeck,
    kTreehouseDarkEdges,
    kTreehouseDarkSky,
    kTreehouseLit,
    kTreehouseLitDeck,
    kTreehouseLitEdges,
    kCount
  };
  // The video's pipeline: the surround or the flat screen, with the mask
  // first (read with these colours) or the colour key or neither (surround
  // only), sharpened or not.
  static Id videoPipeline(bool screen, bool maskFirst, MaskColours colours, bool colourKey,
                          bool sharpen) {
    if (screen) return sharpen ? kScreenSharpen : kScreen;
    if (colourKey) return sharpen ? kSurroundColourKeySharpen : kSurroundColourKey;
    if (maskFirst && colours == MaskColours::RedBlue)
      return sharpen ? kSurroundMaskRedBlueSharpen : kSurroundMaskRedBlue;
    if (maskFirst) return sharpen ? kSurroundMaskSharpen : kSurroundMask;
    return sharpen ? kSurroundSharpen : kSurround;
  }
  enum SamplerId {
    kVideoTrilinear,  // 16x anisotropy
    kVideoBase,       // the full-size level alone, bilinear (the shaders take several taps)
    kCanvas,          // 8x anisotropy
    kSky,             // trilinear, clamped: the background, Afterglow's glow, Snow Lodge on the Frame
    kChroma,          // the second texture (a video's chroma): linear, clamped
    kRepeat,          // trilinear, repeating across (the aurora's noise strip)
    kSamplerCount
  };
  // surround.frag's common modes (its pipeline constants): a pipeline each,
  // whose per-pixel path has only that mode's code.
  enum SurroundProjection { kEquirect, kFisheye, kCubemap, kProjectionCount };  // 180 or 360; both grids
  // RGBA, YUV planes, a Q10C frame, a Q08C one (kYcbcr + its chroma siting:
  // each siting's sampler is in its own set layout).
  enum SurroundSource { kImage, kPlanes, kTp10, kYcbcr, kSourceCount = kYcbcr + kQ08cSitings };
  // No packed mask or green screen; the packed mask, with transparent output
  // only; a green screen without shrink; the packed mask read in its other
  // colours (MaskColours), fisheye only (where a packed mask comes); a green
  // screen with shrink, but for cubemaps and the tone look. The shader's
  // values (4 is the colour key's build).
  enum SurroundCut {
    kUncut,
    kPackedMask,
    kGreenScreen,
    kPackedRedBlue,
    kGreenScreenShrink = 5,
    kCutCount
  };
  // The picture as it is; the colour balance; the tone look, then the colour
  // balance.
  enum SurroundFinish { kAsItIs, kBalanced, kLookBalanced, kFinishCount };
  static constexpr uint32_t kMaxConstants = 7;
  // An embedded SPIR-V shader (generated/shaders/*.h), from its array's name.
  struct Shader {
    template <size_t N>
    constexpr Shader(const uint32_t (&words)[N]) : code(words), bytes(sizeof words) {}
    const uint32_t* code;
    size_t bytes;
  };
  // Shader specialization constants 0..count-1, 32 bits each.
  struct Constants {
    int32_t values[kMaxConstants] = {};
    uint32_t count = 0;
    // A copy with constant id set to value. The map takes ids 0..count-1, so
    // an id may be set only once every lower id is in it: a gap fails to
    // compile in a constant expression and asserts at run time.
    [[nodiscard]] constexpr Constants set(uint32_t id, int32_t value) const {
      if (id > count) gap();
      Constants c = *this;
      c.values[id] = value;
      if (id >= c.count) c.count = id + 1;
      return c;
    }

   private:
    static void gap() { assert(false && "set every lower constant id first"); }
  };
  // The room mesh writes depth. The recommended seat star and falling snow
  // only test it. Room: in a room alone, without either.
  enum class Target { Scene, Both, Room, RoomMesh, RoomReadOnly };
  // A pipeline's shaders and fixed state.
  struct Desc {
    Shader vertex;
    Shader fragment;
    VkPrimitiveTopology topology;
    bool blend;  // premultiplied alpha, colour and alpha alike
    Constants constants = {};  // fragment stage, and Treehouse's vertex stage
    Target target = Target::Scene;
  };

  Pipelines() = default;
  Pipelines(const Pipelines&) = delete;
  Pipelines& operator=(const Pipelines&) = delete;
  // Retires everything through GpuContext.
  ~Pipelines();

  // distancePass, reachPass: the colour key's mask passes (KeyMask).
  bool init(GpuContext& gpu, const EyeTargets& targets,
            VkRenderPass distancePass, VkRenderPass reachPass, bool intro);
  void dropIntro();
  // The video's pipelines for Q10C decoder frames (Frame, DirectVideo): the
  // unsharpened surround (its common modes too), its mask-first versions
  // (one for each MaskColours), its colour key and the screen, and HDR
  // frames' screen and surround, built for TP10 row bands, with their own
  // layout (setLayout, a descriptor buffer's,
  // and the same push constants; maskSetLayout the colour key's mask's set
  // in the same buffer, DirectVideo::bindTp10).
  bool initTp10(VkDescriptorSetLayout setLayout, VkDescriptorSetLayout maskSetLayout);
  VkPipeline tp10(bool screen, bool maskFirst, MaskColours colours, bool colourKey,
                  EyePass pass) const {
    const int i = directPipeline(screen, maskFirst, colours, colourKey);
    return tp10_[i].get(pass);
  }
  VkPipelineLayout tp10Layout() const { return tp10Layout_; }
  VkPipelineLayout tp10KeyLayout() const { return tp10KeyLayout_; }
  // The same for Q08C decoder frames (DirectVideo), sampled through a Y'CbCr
  // sampler: a set for each chroma siting, whose immutable sampler is in its
  // set layout (setLayouts, kQ08cSitings push sets'; binding 1 unused).
  // Unlike Q10C these can also be sharpened in place in surround video.
  bool initQ08c(const VkDescriptorSetLayout* setLayouts);
  VkPipeline q08c(int siting, bool screen, bool maskFirst, MaskColours colours, bool colourKey,
                  bool sharpen, EyePass pass) const {
    const int i = directPipeline(screen, maskFirst, colours, colourKey);
    return (sharpen ? q08cSharp_[siting][i] : q08c_[siting][i]).get(pass);
  }
  VkPipeline q08cSharpTap(SurroundSource source, bool display, bool plain) const {
    const int s = source - kYcbcr;
    return (display ? q08cSharpDisplay_[s] : q08cSharpTap_[s]).get({plain});
  }
  // HDR decoder frames' pipelines (video.glsl, HDR), for their planes; a
  // Q10C frame's are made with the others for it (initTp10()). HDR frames are
  // 10-bit, never Q08C, and a colour key on them is left to mpv.
  bool initHdr();
  // Direct flat video: the same two-set layouts as the colour key,
  // with the reduced levels instead of the mask.
  bool initMipmaps(bool tp10, bool q08c, bool hdr);
  VkPipeline screenMip(SurroundSource source, bool hdr, bool sharpen, EyePass pass) const {
    return mip_[source][hdr][sharpen].get(pass);
  }
  // A Q08C or Q10C frame with anti-shimmer off. Only Q10C can be HDR. bars:
  // whether the shader has a letterbox edge to filter (ScreenPush::mode[0]).
  VkPipeline screenTap(int q08c, bool hdr, bool singleBand, bool bars, EyePass pass) const {
    if (q08c >= 0) return q08c_[q08c][kDirectScreenTap].get(pass);
    if (hdr && pass.depth && !bars)
      return tp10_[singleBand ? kDirectRoomBandHdr : kDirectRoomTapHdr].get(pass);
    if (singleBand) return tp10_[hdr ? kDirectScreenBandHdr : kDirectScreenBand].get(pass);
    return tp10_[hdr ? kDirectScreenTapHdr : kDirectScreenTap].get(pass);
  }
  // A Q10C frame can stay on screen on pause after switching mipmaps off.
  VkPipeline screenTp10Sharp(bool hdr, EyePass pass) const {
    return tp10_[hdr ? kDirectScreenSharpHdr : kDirectScreenSharp].get(pass);
  }
  // The screen for an HDR decoder frame: a Q10C one's or the planes'.
  VkPipeline screenHdr(bool tp10, bool sharpen, EyePass pass) const {
    if (tp10) return tp10_[kDirectScreenHdr].get(pass);
    return hdr_[sharpen ? kHdrScreenSharpen : kHdrScreen].get(pass);
  }
  // The unsharpened screen in a baked room's small capture pass.
  VkPipeline roomCapture(bool tp10, int q08c, bool hdr) const {
    if (q08c >= 0) return captureQ08c_[q08c];
    return tp10 ? captureTp10_[hdr] : capture_[hdr];
  }
  // The HDR surround's general pipeline (any projection, the see-through
  // modes from the draw).
  VkPipeline surroundHdr(bool tp10, bool sharpen, bool plain) const {
    if (tp10) return tp10_[kDirectSurroundHdr].get({plain});
    return hdr_[sharpen ? kHdrSurroundSharpen : kHdrSurround].get({plain});
  }
  // One tap from an HDR Q10C frame, 180 or 360, without a mask or key.
  VkPipeline equirectHdr(bool look, bool plain) const {
    return tp10_[look ? kDirectEquirectHdrLook : kDirectEquirectHdr].get({plain});
  }
  // Pushes a Q08C frame's image for the pipelines of its siting.
  void bindQ08c(VkCommandBuffer cmd, int siting, const Texture& frame) const;
  // Binds the mask or reduced video as set 1 of the scene's layout or
  // a Q08C siting's (-1: the scene's).
  void bindExtra(VkCommandBuffer cmd, int q08cSiting, VkDescriptorSet set) const;
  // Q08C or TP10, opaque 180 with the density map, no flip or picture effects.
  VkPipeline frontHemisphere(SurroundSource source) const { return front_[source]; }
  VkPipeline correctedFront(SurroundSource source) const { return correctedFront_[source]; }
  VkPipeline correctedFish(SurroundSource source) const { return correctedFish_[source]; }
  // A common mode's pipeline, with this finish.
  VkPipeline surround(SurroundProjection projection, SurroundSource source, SurroundCut cut,
                      bool plain, SurroundFinish finish) const {
    const VkPipeline p = surround_[finish][1][projection][source][cut];
    return plain && p ? p : surround_[finish][0][projection][source][cut];
  }
  // The colour key's common pipeline for the eye pass with its density map
  // (180, 360 or fisheye, the colour balance always applied, without or with
  // the tone look: none when plain needs another); keyFirst: for a mask that
  // holds a shrink's reach, read before the picture.
  VkPipeline keyed(SurroundSource source, bool plain, bool look, bool keyFirst) const {
    return plain && plainEyePass_ != eyePass_ ? VK_NULL_HANDLE : keyed_[keyFirst][look][source];
  }
  // The colour key's mask passes (KeyMask): the distances from a frame of
  // this source (its own layout: the scene's, tp10Layout() or a Q08C
  // siting's), and the mask from those (the scene's layout).
  VkPipeline keyDistance(SurroundSource source) const { return keyDistance_[source]; }
  VkPipeline keyReach() const { return keyReach_; }
  VkDescriptorSetLayout keyMaskSetLayout() const { return keyMaskSetLayout_; }
  // A pipeline of the scene's layout for another render pass (the sky); the
  // caller retires it.
  VkPipeline create(const Desc& desc, VkRenderPass pass, const char* what);

  // A room's pipelines for EyeTargets::smoothPass(), and what averages it.
  // Made the first time; false if they couldn't be.
  bool initSmooth();
  VkPipeline roomAverage() const { return roomAverage_; }
  VkPipeline get(Id id, EyePass pass) const { return pipelines_[id].get(pass); }
  VkPipeline foveation(EyePass pass) const { return foveation_.get(pass); }
  VkPipeline screenDepth() const { return screenDepth_; }
  VkPipelineLayout layout() const { return layout_; }
  VkSampler sampler(SamplerId id) const { return samplers_[id]; }

  // Pushes a draw's textures: binding 0 (the dummy if none) and a second
  // one at binding 1 (the dummy if none).
  void bindTextures(VkCommandBuffer cmd, const Texture* texture, SamplerId sampler,
                    const Texture* second = nullptr) const;

 private:
  bool createSamplers();
  VkShaderModule module(const uint32_t* code, size_t bytes, const char* what);
  // create() with these modules for desc's code (which it doesn't read).
  VkPipeline create(const Desc& desc, VkShaderModule vertex, VkShaderModule fragment,
                    VkRenderPass pass, const char* what, VkPipelineLayout layout);
  // One pipeline of a batch (createAll); layout VK_NULL_HANDLE for the
  // scene's.
  struct Job {
    Desc desc;
    VkRenderPass pass;
    VkPipelineLayout layout;
    const char* what;
    VkPipeline* pipeline;
  };
  // Queues a job and registers its slot for the destructor.
  void add(std::vector<Job>& jobs, const Desc& desc, VkRenderPass pass, const char* what,
           VkPipeline* pipeline, VkPipelineLayout layout = VK_NULL_HANDLE);
  void addRoomCapture(std::vector<Job>& jobs, Desc screen, VkPipeline& pipeline, VkPipelineLayout layout);
  // Adds the common modes' surround pipelines of these sources (all of one
  // shader and layout) for the eye passes, each with every finish.
  void addSurround(std::vector<Job>& jobs, std::initializer_list<SurroundSource> sources,
                   Shader fragment, VkPipelineLayout layout);
  // Creates the jobs' pipelines on several threads at once; false if any
  // failed (those made are kept, for the destructor).
  bool createAll(const std::vector<Job>& jobs);
  bool createDummy();
  // Decoder frames' pipelines. Q08C and Q10C share the order up to the
  // HDR pipelines, which only Q10C needs.
  enum {
    kDirectSurround,
    kDirectMask,
    kDirectScreen,
    kDirectMaskRedBlue,
    kDirectColourKey,
    kDirectScreenTap,
    kDirectScreenTapHdr,  // Q10C frames alone from here (initTp10())
    kDirectScreenBand,
    kDirectScreenBandHdr,
    kDirectScreenHdr,
    kDirectScreenSharp,
    kDirectScreenSharpHdr,
    kDirectSurroundHdr,
    kDirectEquirectHdr,
    kDirectEquirectHdrLook,
    kDirectRoomTapHdr,  // a room's screen without bars inside the video
    kDirectRoomBandHdr,
    kDirectCount,
    kQ08cCount = kDirectScreenTapHdr
  };
  // HDR frames' planes' pipelines (initHdr()).
  enum HdrId { kHdrScreen, kHdrScreenSharpen, kHdrSurround, kHdrSurroundSharpen, kHdrCount };
  static int directPipeline(bool screen, bool maskFirst, MaskColours colours, bool colourKey) {
    if (screen) return kDirectScreen;
    if (colourKey) return kDirectColourKey;
    if (!maskFirst) return kDirectSurround;
    return colours == MaskColours::RedBlue ? kDirectMaskRedBlue : kDirectMask;
  }
  // Which of its batch's layouts a recipe's pipelines take: the batch's own,
  // or the colour key's, which reads its mask as set 1.
  enum RecipeLayout { kBatchLayout, kKeyMaskLayout };
  // A pipeline of a batch's table: the index of its slots (Id, or kDirect...),
  // its name, its shaders and fixed state, and its layout.
  struct Recipe {
    int id;
    const char* name;
    Desc desc;
    RecipeLayout layout = kBatchLayout;
  };
  // The tables, each in its ids' order (init(), initTp10(), initQ08c(),
  // initHdr()).
  static const Recipe kRecipes[kCount];
  static const Recipe kTp10Recipes[kDirectCount];
  static const Recipe kQ08cRecipes[kQ08cCount];
  static const Recipe kHdrRecipes[kHdrCount];
  struct Variants {
    VkPipeline main[2] = {}, plain[2] = {};  // indexed by EyePass::depth
    VkPipeline smooth = VK_NULL_HANDLE;
    VkPipeline get(EyePass pass) const {
      if (pass.smooth) return smooth;
      return pass.plain && plain[pass.depth] ? plain[pass.depth] : main[pass.depth];
    }
  };
  void addVariants(std::vector<Job>& jobs, const Desc& desc, const char* name,
                   Variants& variants, VkPipelineLayout layout);
  template <size_t N>
  void addRecipes(std::vector<Job>& jobs, const Recipe (&recipes)[N], Variants* pipelines,
                  VkPipelineLayout layout, VkPipelineLayout keyLayout, const Recipe* skip = nullptr);
  // Makes decoder frames' own layout (setLayout and the same push constants)
  // and adds their general pipelines (kDirect...).
  // The colour key's has keyLayout (with maskSetLayout as set 1).
  template <size_t N>
  bool addDirect(std::vector<Job>& jobs, VkDescriptorSetLayout setLayout,
                 VkDescriptorSetLayout maskSetLayout, const Recipe (&recipes)[N],
                 VkPipelineLayout& layout, VkPipelineLayout& keyLayout,
                 Variants (&pipelines)[kDirectCount]);
  // A layout of these set layouts and the scene's push constants, registered
  // for the destructor.
  bool createLayout(std::initializer_list<VkDescriptorSetLayout> sets, VkPipelineLayout& layout,
                    const char* what);
  // Adds the colour key's common pipelines and distance pass for a source
  // (keyed(), keyDistance()).
  void addKeyed(std::vector<Job>& jobs, SurroundSource source, Shader fragment, Shader distance,
                VkPipelineLayout keyLayout, VkPipelineLayout layout);

  GpuContext* gpu_ = nullptr;
  // Every pipeline and layout slot add() and createLayout() were given: what
  // the destructor retires.
  std::vector<VkPipeline*> pipelineSlots_;
  std::vector<VkPipelineLayout*> layoutSlots_;
  VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
  VkPipelineLayout layout_ = VK_NULL_HANDLE;
  // The colour key's mask's set, and the layout with it as set 1.
  VkDescriptorSetLayout keyMaskSetLayout_ = VK_NULL_HANDLE;
  VkPipelineLayout keyLayout_ = VK_NULL_HANDLE;
  Variants pipelines_[kCount];
  Variants foveation_;
  VkPipeline screenDepth_ = VK_NULL_HANDLE;
  VkRenderPass eyePass_ = VK_NULL_HANDLE, plainEyePass_ = VK_NULL_HANDLE;
  VkRenderPass roomPass_ = VK_NULL_HANDLE, plainRoomPass_ = VK_NULL_HANDLE, smoothPass_ = VK_NULL_HANDLE;
  VkPipeline roomAverage_ = VK_NULL_HANDLE;
  std::optional<bool> smoothReady_;  // initSmooth()'s result
  VkRenderPass distancePass_ = VK_NULL_HANDLE;
  VkPipelineLayout tp10Layout_ = VK_NULL_HANDLE, tp10KeyLayout_ = VK_NULL_HANDLE;
  Variants tp10_[kDirectCount];
  VkPipelineLayout q08cLayout_[kQ08cSitings] = {}, q08cKeyLayout_[kQ08cSitings] = {};
  Variants q08c_[kQ08cSitings][kDirectCount];
  Variants q08cSharp_[kQ08cSitings][kDirectColourKey + 1];
  Variants q08cSharpTap_[kQ08cSitings];
  Variants q08cSharpDisplay_[kQ08cSitings];
  Variants hdr_[kHdrCount];
  Variants mip_[kSourceCount][2][2] = {};  // source, HDR, sharpened
  VkPipeline capture_[2] = {}, captureTp10_[2] = {};  // SDR, HDR
  VkPipeline captureQ08c_[kQ08cSitings] = {};
  // Per finish; for the eye pass and the plain one.
  VkPipeline surround_[kFinishCount][2][kProjectionCount][kSourceCount][kCutCount] = {};
  VkPipeline front_[kSourceCount] = {};
  VkPipeline correctedFront_[kSourceCount] = {};
  VkPipeline correctedFish_[kSourceCount] = {};
  // Mask read after or before the picture; without and with the tone look.
  VkPipeline keyed_[2][2][kSourceCount] = {};
  VkPipeline keyDistance_[kSourceCount] = {}, keyReach_ = VK_NULL_HANDLE;
  VkSampler samplers_[kSamplerCount] = {};
  GpuImage dummyImage_;
  Texture dummy_;
};
