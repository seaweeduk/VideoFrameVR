// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "scene_renderer.h"

#include "eye_targets.h"
#include "direct_video.h"
#include "gl_interop.h"
#include "mirror_window.h"
#include "uploader.h"
#include "visible_part.h"
#include "xr_context.h"

#include <algorithm>
#include <cmath>

namespace {

VkClearColorValue clearColor(ClearMode mode) {
  switch (mode) {
    case ClearMode::KeyGreen: return {{0.0f, 1.0f, 0.0f, 1.0f}};
    case ClearMode::Transparent: return {{0.0f, 0.0f, 0.0f, 0.0f}};
    case ClearMode::Dark: break;
  }
  return {{0.0f, 0.0f, 0.0f, 1.0f}};
}

// Backgrounds see the eye in the floor's coordinates: -Z is forward for all of them.
EyeData roomEye(EyeData eye, const EyeMatrices& pose, const FloorPose& floor) {
  const Quat turn = floor.localToRoom * pose.orientation;
  const Vec3 position = floor.pointInRoom(pose.position);
  eye.orientation[0] = turn.x;
  eye.orientation[1] = turn.y;
  eye.orientation[2] = turn.z;
  eye.orientation[3] = turn.w;
  eye.position[0] = position.x;
  eye.position[1] = position.y;
  eye.position[2] = position.z;
  return eye;
}

// A video's picture as the pipelines read it.
struct VideoSource {
  const DirectFrame* yuv = nullptr;  // a decoded frame, else none
  // A Q10C frame: its TP10 descriptors, for the pipelines for them; a Q08C
  // one: its image, for those of its chroma siting.
  bool tp10 = false;
  int q08c = -1;  // its chroma siting; -1 for other frames
  Pipelines::SurroundSource surround = Pipelines::kImage;
};

// direct: decoded frames are drawn as they came (DirectVideo).
VideoSource videoSource(const Texture* texture, bool direct) {
  VideoSource s;
  s.yuv = texture ? texture->yuv : nullptr;
  s.tp10 = s.yuv && s.yuv->tp10() && direct;
  s.q08c = s.yuv && direct ? s.yuv->q08c() : -1;
  s.surround = s.tp10        ? Pipelines::kTp10
               : s.q08c >= 0 ? static_cast<Pipelines::SurroundSource>(Pipelines::kYcbcr + s.q08c)
               : s.yuv       ? Pipelines::kPlanes
                             : Pipelines::kImage;
  return s;
}

// What the eyes can read of a frame that changes the colour key's mask
// (none: the whole part): a rectangle per eye's part, one for both of a
// mono video. Returns how many.
int keyMaskNeeds(const VideoDraw& v, const EyeFrame& eyes, const EyeMatrices* matrices, bool mono,
                 KeyMask::Rect (&needs)[2]) {
  int count = 0;
  for (int i = 0; i < eyes.count && i < 2; ++i) {
    // As drawVideo() draws this eye.
    EyeData eye = eyeData(matrices[i], eyes.eyes[i].area, i);
    stereoRect(v.format.stereo, i, eye.stereo);
    VisibleView view;
    for (int k = 0; k < 4; ++k) {
      view.tangents[k] = eye.tangents[k];
      view.orientation[k] = eye.orientation[k];
    }
    float columns[3][4];
    toPicture(v, columns);
    for (int c = 0; c < 3; ++c)
      for (int k = 0; k < 3; ++k) view.toPicture[c][k] = columns[c][k];
    view.zoom = v.screen.zoom;
    view.correct = correctEye(v, i, eye) && eye.viewer[3] > 0.0f;
    for (int k = 0; k < 3; ++k) {
      view.viewer[k] = eye.viewer[k];
      view.camera[k] = eye.camera[k];
    }
    view.distance = eye.viewer[3];
    view.projection = surroundProjection(
        v.format, v.frameAspect * eye.stereo[0] / eye.stereo[1], view.fisheyeFov);
    view.flip = v.flip;
    UvBounds bounds;
    if (!visiblePart(view, bounds)) return 0;
    const KeyMask::Rect r =
        KeyMask::needed(eye.stereo, bounds, v.texture->width, v.texture->height);
    if (count == 1 && mono)
      needs[0] = {std::min(needs[0].x0, r.x0), std::min(needs[0].y0, r.y0),
                  std::max(needs[0].x1, r.x1), std::max(needs[0].y1, r.y1)};
    else
      needs[count++] = r;
  }
  return count;
}

}  // namespace

SceneRenderer::~SceneRenderer() {
  if (!gpu_) return;
  gpu_->retire(skyImage_);
  gpu_->retire(auroraNoiseImage_);
}

bool SceneRenderer::init(GpuContext& gpu, GlInterop& interop, Uploader& uploader,
                         EyeTargets& targets, Environments initial, bool intro) {
  gpu_ = &gpu;
  interop_ = &interop;
  participants_[0] = &interop;
  uploader_ = &uploader;
  targets_ = &targets;
  viewLight_.init(gpu, targets.plainRenderPass(), targets.format());
  screenLight_.init(gpu, pipelines_, targets.plainRenderPass(), targets.format());
  glow_.init(gpu, pipelines_, targets.plainRenderPass(), targets.format());
  return keyMask_.initPasses(gpu) &&
         pipelines_.init(gpu, targets, keyMask_.distancePass(), keyMask_.reachPass(), intro) &&
         keyMask_.init(pipelines_) && controllers_.init(gpu, pipelines_) && createSky() &&
         createAuroraNoise() && rooms_.init(gpu, initial);
}

void SceneRenderer::setDirectVideo(DirectVideo* direct) {
  direct_ = direct;
  participants_[1] = direct;
  if (direct && direct->tp10SetLayout() &&
      pipelines_.initTp10(direct->tp10SetLayout(), direct->tp10MaskSetLayout())) {
    direct->setTp10Extra(DirectVideo::kMask, keyMask_.maskView(), pipelines_.sampler(Pipelines::kVideoBase));
    direct->enableTp10(pipelines_.sampler(Pipelines::kVideoBase));
  }
  if (direct && direct->q08cSetLayouts() && pipelines_.initQ08c(direct->q08cSetLayouts()))
    direct->enableQ08c();
  if (direct && pipelines_.initHdr()) direct->enableHdr();
  if (direct) direct->setDirectMipmaps(mipmaps_.init(*gpu_, *direct, pipelines_));
}

void SceneRenderer::timestamp(GpuContext::FrameSlot& slot, Timestamp t,
                              VkPipelineStageFlagBits stage) {
  if (!slot.queries) return;
  vkCmdWriteTimestamp(slot.cmd, stage, slot.queries, t);
  slot.timestampsWritten = t + 1;
}

void SceneRenderer::pushEye(VkCommandBuffer cmd, const EyeData& eye) {
  vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(EyeData), &eye);
}

bool SceneRenderer::record(GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                           const EyeMatrices* matrices, const FrameScene& scene, double time,
                           std::vector<SemaphoreWait>& waits) {
  VkCommandBuffer cmd = slot.cmd;
  screenLight_.collect();
  glow_.collect();
  slot.timestampsWritten = 0;
  if (slot.queries) vkCmdResetQueryPool(cmd, slot.queries, 0, kCount);
  timestamp(slot, kStart, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);

  // A picture GL is still drawing into is not shown.
  std::optional<VideoDraw> video = scene.video;
  if (video && video->texture && video->texture->shared &&
      !interop_->useInFrame(*video->texture->shared))
    video->texture = nullptr;
  if (video && video->texture && video->texture->yuv) {
    if (direct_) direct_->useInFrame(*video->texture->yuv);
    else video->texture = nullptr;
  }
  for (const OverlayDraw& item : scene.overlays)
    if (const PreviewItem* preview = std::get_if<PreviewItem>(&item))
      if (preview->texture && preview->texture->shared)
        interop_->useInFrame(*preview->texture->shared);
  interop_->frameWaits(waits);
  const size_t sharedWaits = waits.size();
  if (direct_ && !direct_->frameWaits(waits)) {
    waits.resize(sharedWaits);
    direct_->frameAbandoned();
    if (video && video->texture && video->texture->yuv) video->texture = nullptr;
  }
  uploader_->record(cmd, slot.index);
  targets_->recordRates(cmd, eyes);
  for (FrameParticipant* p : participants_)
    if (p) p->recordAcquires(cmd);
  if (video && video->texture && video->texture->yuv && video->mipmaps) {
    const Texture& t = *video->texture;
    video->mipmaps = direct_->directMipmaps() && video->format.flatMono() &&
                     !(t.width % 2 || t.height % 2) && mipmaps_.record(slot, *t.yuv, video->shown);
  }
  if (mipmaps_.set() && (!video || !video->mipmaps || !video->texture || !video->texture->yuv))
    mipmaps_.release();
  timestamp(slot, kUploaded, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  // The colour key's mask, before any pass reads it.
  if (video && !testPattern_) drawKeyMask(cmd, *video, scene.clear, eyes, matrices);
  timestamp(slot, kKeyMaskDone, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  recordScreenLight(slot, eyes, matrices, scene, video ? &*video : nullptr);
  recordPictureGlow(slot, scene, video ? &*video : nullptr);
  timestamp(slot, kLightDone, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  recordControllers(slot, eyes, matrices, scene, video ? &*video : nullptr, time);

  // drawVideo's surround triangle writes every pixel, even outside
  // the picture and in transparent areas. It needs no clear behind it.
  const bool surround = video && video->texture && video->format.projection != Projection::Flat;
  auto background = EyeTargets::Background::Clear;
  if (!testPattern_ && surround && scene.environment == Environment::None)
    background = EyeTargets::Background::Surround;
  if (!testPattern_ && !surround && scene.clear == ClearMode::Dark &&
      rooms_[static_cast<int>(scene.environment)].indexCount != 0)
    background = EyeTargets::Background::Mesh;
  if (targets_->prepareSmooth(scene.smoothRoom && background == EyeTargets::Background::Mesh) &&
      pipelines_.initSmooth())
    background = EyeTargets::Background::Smooth;
  for (int i = 0; i < eyes.count; ++i) {
    const EyeImage& image = eyes.eyes[i];
    VkClearColorValue clear = clearColor(scene.clear);
    if (testPattern_) {
      const float pulse = 0.5f + 0.5f * static_cast<float>(std::sin(time * 2.0));
      clear = i == 0 ? VkClearColorValue{{0.25f + 0.5f * pulse, 0.05f, 0.05f, 1.0f}}
                     : VkClearColorValue{{0.05f, 0.05f, 0.25f + 0.5f * pulse, 1.0f}};
    }
    EyePass pass = targets_->beginEye(cmd, i, image, clear, background);
    if (!testPattern_) {
      const EyeData eye = eyeData(matrices[i], image.area, i);
      // Not drawn where the opaque screen will cover it.
      const bool opaqueScreen = video && video->texture &&
                                video->format.projection == Projection::Flat &&
                                scene.clear == ClearMode::Dark;
      VkRect2D hole = opaqueScreen && scene.environment != Environment::None
                          ? insideScreen(*video, matrices[i], image.area)
                          : VkRect2D{};
      if (pass.depth && image.useRate && hole.extent.width && pipelines_.screenDepth()) {
        // The same opaque rectangle as the partial depth clear. Drawing it
        // writes depth zero without a separate clear for each tile.
        vkCmdSetScissor(cmd, 0, 1, &hole);
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.screenDepth());
        vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                           0, sizeof(clear), &clear);
        vkCmdDraw(cmd, 3, 1, 0, 0);
        vkCmdSetScissor(cmd, 0, 1, &image.area);
        hole = {};
      }
      if (pass.depth) {
        drawRoom(cmd, pass, matrices[i], i, scene, hole, time);
        if (pass.smooth) {
          targets_->endEye(cmd, image);
          pass = targets_->beginEye(cmd, i, image, clear, EyeTargets::Background::Mesh);
          averageRoom(cmd);
        }
      } else if (scene.environment != Environment::None) {
        const bool plain = pass.plain;
        const EyeData room = roomEye(eye, matrices[i], scene.floor);
        if (scene.environment == Environment::NightSky) drawSky(cmd, plain, room, image.area, hole);
        else if (scene.environment == Environment::SteamVr)
          drawAurora(cmd, plain, room, scene.aurora, image.area, hole);
        else if (scene.environment == Environment::Afterglow) {
          drawAfterglow(cmd, plain, room, scene, eyes, matrices, i, image.area, hole);
          if (video) drawAfterglowLight(cmd, plain, eye, scene, *video);
        }
      }
      if (video) drawVideo(cmd, pass, eye, i, *video, scene.clear, video->sharpen);
      if (video && video->texture && !scene.onPicture.empty())
        drawOverlays(cmd, pass, eye, matrices[i], scene.onPicture, scene);
      if (!scene.overlays.empty())
        drawOverlays(cmd, pass, eye, matrices[i], scene.overlays, scene);
      drawControllers(cmd, pass, eye, i);
    }
    if (scene.showFoveation) {
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.foveation(pass));
      pushDraw(cmd, scene.foveation[i]);
      vkCmdDraw(cmd, 3, 1, 0, 0);
    }
    targets_->endEye(cmd, image);
    timestamp(slot, i == 0 ? kEye0Done : kEye1Done, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  }
  if (eyes.count < 2) timestamp(slot, kEye1Done, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  for (FrameParticipant* p : participants_)
    if (p) p->recordReleases(cmd);
  if (mirror_ && eyes.count > 0) mirror_->record(cmd, eyes.eyes[0], waits);
  timestamp(slot, kEnd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
  return !scene.video || !scene.video->texture || video->texture;
}

void SceneRenderer::recordControllers(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                                      const EyeMatrices* matrices, const FrameScene& scene,
                                      const VideoDraw* video, double time) {
  const bool drawn = scene.controllersDrawn();
  const bool picture = drawn && eyes.count > 0 && video && video->texture && !testPattern_;
  if (viewLight_.begin(slot, time, picture)) {
    drawViewLight(slot.cmd, matrices[0], scene, *video);
    viewLight_.end(slot.cmd, matrices[0]);
  }
  ControllerLight light = scene.controllerLight;
  if (drawn) {
    light.picture = viewLight_.lights();
    for (PictureLight& source : light.picture) source.colour = controllerLightTint(source.colour);
  }
  controllers_.record(slot.cmd, eyes, matrices, scene.controllers, light);
}

void SceneRenderer::drawViewLight(VkCommandBuffer cmd, const EyeMatrices& matrices,
                                  const FrameScene& scene, const VideoDraw& video) {
  const EyeData eye = eyeData(matrices, ViewLight::area, 0);
  const EyePass plain{true};
  VideoDraw sample = video;
  sample.antiShimmer = AntiShimmer::Off;
  // Transparent over black: a keyed-out background contributes no light.
  drawVideo(cmd, plain, eye, 0, sample,
            scene.clear == ClearMode::KeyGreen ? ClearMode::Transparent : scene.clear, 0);
  // Panels in front of the picture cover the same part of the view.
  for (const OverlayDraw& item : scene.overlays) {
    const auto* panel = std::get_if<PanelItem>(&item);
    if (!panel || !panel->curved || !panel->texture) continue;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      pipelines_.get(Pipelines::kPanelOcclusion, plain));
    pushEye(cmd, eye);
    drawPanel(cmd, *panel);
  }
}

void SceneRenderer::frameSubmitted(uint64_t value) {
  viewLight_.submitted();
  screenLight_.submitted(value);
  glow_.submitted(value);
  for (FrameParticipant* p : participants_)
    if (p) p->frameSubmitted(value);
}

void SceneRenderer::frameAbandoned() {
  targets_->abandonRates();
  viewLight_.abandoned();
  screenLight_.abandoned();
  glow_.abandoned();
  deckReflection_ = {};
  for (FrameParticipant* p : participants_)
    if (p) p->frameAbandoned();
  keyMask_.frameAbandoned();
  mipmaps_.abandoned();
}

void SceneRenderer::drawKeyMask(VkCommandBuffer cmd, const VideoDraw& v, ClearMode clear,
                                const EyeFrame& eyes, const EyeMatrices* matrices) {
  // As drawVideo() keys it.
  const SeeThrough& see = v.seeThrough;
  if (!v.texture || clear == ClearMode::Dark || v.format.projection == Projection::Flat ||
      see.packedAlpha || see.greenKey > 0 || !see.colourKey)
    return;
  const VideoSource src = videoSource(v.texture, direct_);
  const DirectFrame* yuv = src.yuv;
  if (yuv && yuv->hdr()) return;
  const uint32_t width = v.texture->width, height = v.texture->height;
  KeyMaskPush p{};
  p.frame[0] = static_cast<float>(width);
  p.frame[1] = static_cast<float>(height);
  p.frame[2] = static_cast<float>(KeyMask::texelsPer(width, height));
  p.frame[3] = see.packedKeyColour();
  // The cut fades in over up to 0.3 (colourAlpha()); the shrink reaches up
  // to 40 texels (its halo: beyond about 25 it eats into the subject), spill
  // removal up to 64 past it.
  p.key[0] = see.keyCut;
  p.key[1] = see.keySoft;
  p.key[2] = 40.0f * v.key.shrink / 100.0f;
  p.key[3] = 64.0f * v.key.spill / 100.0f;
  if (yuv) {
    for (int i = 0; i < 4; ++i) {
      p.yuv[i] = yuv->color().neutralRange[i];
      p.matrix[i] = yuv->color().matrix[i];
    }
  } else {
    p.matrix[0] = kImageKr;
    p.matrix[1] = kImageKb;
  }
  p.mode[0] = src.q08c >= 0 ? 2 : yuv ? 1 : 0;  // video.glsl's kSource...
  p.mode[1] = (yuv ? yuv->color().tvGamma : v.tvGamma) ? static_cast<uint32_t>(kTvGamma) : 0u;
  float stereo[4], fisheyeFov;
  stereoRect(v.format.stereo, 0, stereo);
  p.mode[2] = stereo[0] < 1.0f ? 1 : stereo[1] < 1.0f ? 2 : 0;
  p.mode[3] = static_cast<uint32_t>(
      surroundProjection(v.format, v.frameAspect * stereo[0] / stereo[1], fisheyeFov));
  // Without shrink or spill removal the mask is the same for every frame.
  const bool distances = p.key[2] > 0.0f || p.key[3] > 0.0f;
  const void* image = !distances ? nullptr
                      : yuv      ? static_cast<const void*>(yuv)
                                 : static_cast<const void*>(v.texture->shared);
  const uint64_t generation = !distances ? 0
                              : yuv      ? yuv->serial()
                              : v.texture->shared ? v.texture->shared->content()
                                                  : ++unsharedMasks_;
  KeyMask::Rect needs[2];
  const int count = distances && matrices && (p.mode[3] == 0 || p.mode[3] == 2)
                        ? keyMaskNeeds(v, eyes, matrices, p.mode[2] == 0, needs)
                        : 0;
  if (keyMask_.current(image, generation, p, needs, count, width, height)) return;

  auto push = [&] {
    vkCmdPushConstants(cmd, pipelines_.layout(),
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof p, &p);
  };
  if (distances) {
    for (int i = 0; i < keyMask_.distanceCount(); ++i) {
      keyMask_.begin(cmd, 0, width, height, keyMask_.distance(i));
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.keyDistance(src.surround));
      if (src.tp10) direct_->bindTp10(cmd, pipelines_.tp10Layout(), *yuv);
      else if (src.q08c >= 0) pipelines_.bindQ08c(cmd, src.q08c, *v.texture);
      else pipelines_.bindTextures(cmd, v.texture, Pipelines::kVideoBase, yuv ? &yuv->chroma() : nullptr);
      push();
      vkCmdDraw(cmd, 3, 1, 0, 0);
      keyMask_.end(cmd);
    }
  }
  for (int i = 0; i < keyMask_.madeCount(); ++i) {
    keyMask_.begin(cmd, 1, width, height, keyMask_.made(i));
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.keyReach());
    pipelines_.bindTextures(cmd, distances ? &keyMask_.distances() : nullptr, Pipelines::kVideoBase);
    push();
    vkCmdDraw(cmd, 3, 1, 0, 0);
    keyMask_.end(cmd);
  }
}

void SceneRenderer::drawVideo(VkCommandBuffer cmd, EyePass pass, EyeData eye, int index,
                              const VideoDraw& v, ClearMode clear, float sharpen, bool roomCapture) {
  stereoRect(v.format.stereo, index, eye.stereo);
  uint32_t flags = 0;
  if (v.flip) flags |= kFlip;
  if (!v.mipmaps) flags |= kBaseLevel;
  if (v.look) flags |= kLook;
  if (v.photo) flags |= kPhoto;
  const VideoSource src = videoSource(v.texture, direct_);
  // A decoded frame: its planes, from their only level.
  const DirectFrame* yuv = src.yuv;
  if (yuv) flags |= kYuv | kBaseLevel;
  if (yuv ? yuv->color().tvGamma : v.tvGamma) flags |= kTvGamma;
  if (yuv && yuv->color().hlg) flags |= kHlg;
  const Pipelines::SamplerId sampler =
      v.mipmaps && !yuv ? Pipelines::kVideoTrilinear : Pipelines::kVideoBase;
  const Texture* chroma = yuv ? &yuv->chroma() : nullptr;
  // The small room light capture keeps its own sampling pattern.
  const bool reduced = yuv && v.mipmaps && !roomCapture;
  auto bind = [&](VkPipeline pipeline, bool keyMask = false) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    if (src.tp10) {
      const unsigned extra = reduced ? mipmaps_.tp10Set() : keyMask ? DirectVideo::kMask : DirectVideo::kNoExtra;
      direct_->bindTp10(cmd, extra ? pipelines_.tp10KeyLayout() : pipelines_.tp10Layout(), *yuv, extra);
      return;
    }
    if (src.q08c >= 0) pipelines_.bindQ08c(cmd, src.q08c, *v.texture);
    else pipelines_.bindTextures(cmd, v.texture, sampler, chroma);
    if (reduced || keyMask) pipelines_.bindExtra(cmd, src.q08c, reduced ? mipmaps_.set() : keyMask_.set());
  };
  // The general pipelines.
  const MaskColours colours = v.seeThrough.maskColours;
  auto general = [&](bool screen, bool maskFirst, bool colourKey) {
    if (src.tp10) return pipelines_.tp10(screen, maskFirst, colours, colourKey, pass);
    if (src.q08c >= 0)
      return pipelines_.q08c(src.q08c, screen, maskFirst, colours, colourKey, sharpen > 0.0f, pass);
    return pipelines_.get(
        Pipelines::videoPipeline(screen, maskFirst, colours, colourKey, sharpen > 0.0f), pass);
  };

  if (!v.texture) return;  // no picture yet, or none at all: nothing in its place
  if (v.format.projection == Projection::Flat) {
    // The shown part of this eye's part of the frame: as flat 3D shows one half.
    const float hidden[2] = {v.shown.hiddenX, v.shown.hiddenY};
    for (int k = 0; k < 2; ++k) {
      eye.stereo[2 + k] += hidden[k] * eye.stereo[k];
      eye.stereo[k] *= 1.0f - 2.0f * hidden[k];
    }
    const ScreenPush p = screenPush(v, clear, sharpen, flags, yuv);
    const bool hdr = yuv && yuv->hdr();
    const bool singleTap = (src.tp10 || src.q08c >= 0) && p.mode[2] == 1 && sharpen <= 0.0f &&
                           v.adjust[0] == 0.0f && v.adjust[1] == 0.0f && v.adjust[2] == 0.0f;
    bind(roomCapture ? pipelines_.roomCapture(src.tp10, src.q08c, hdr)
         : reduced   ? pipelines_.screenMip(src.surround, hdr, sharpen > 0.0f, pass)
         : singleTap ? pipelines_.screenTap(src.q08c, hdr, yuv->singleTp10Band(), p.mode[0] != 0, pass)
         : src.tp10 && sharpen > 0.0f ? pipelines_.screenTp10Sharp(hdr, pass)
         : hdr       ? pipelines_.screenHdr(src.tp10, sharpen > 0.0f, pass)
                     : general(true, false, false));
    pushEye(cmd, eye);
    pushDraw(cmd, p);
    vkCmdDraw(cmd, p.size[3] > 0.0f ? 2 * 65 : 4, 1, 0, 0);
    return;
  }

  const SurroundPush p = surroundPush(eye, index, v, clear, sharpen, flags, yuv);
  // mpv draws HDR video a mask or key reads (VideoPlayer::setFrameRead),
  // from its next frame.
  const bool hdr = yuv && yuv->hdr();
  // A colour key never has a packed mask (surroundPush()).
  const bool colourKey = (p.mode[1] & kColourKey) && !hdr;
  const bool maskFirst = (p.mode[1] & kPackedAlpha) && (p.mode[1] & (kKeyGreen | kAlphaOut));
  const VkPipeline own =
      surroundPipeline(v, src.surround, eye, p, sharpen, maskFirst, pass.plain, hdr);
  bind(own ? own : general(false, maskFirst, colourKey), colourKey);
  pushEye(cmd, eye);
  pushDraw(cmd, p);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}

VkPipeline SceneRenderer::surroundPipeline(const VideoDraw& v, Pipelines::SurroundSource source,
                                           const EyeData& eye, const SurroundPush& p,
                                           float sharpen, bool maskFirst, bool plain,
                                           bool hdr) const {
  const uint32_t flags = p.mode[1];
  const int projection = static_cast<int>(p.mode[0]);
  // A common mode has a pipeline of its own: the full-size level with one
  // tap, no adjustments, no sharpening, a packed mask only with transparent
  // output, and a green screen (with shrink its own), with the colour
  // balance or the tone look without key green (whose cap is the general
  // ones'). The colour balance has its own, and the look its own with the
  // balance. The colour key has its own pipelines: for the common modes but
  // cubemaps, with the colour balance, without and with the look, for the
  // eye pass with a density map (each again with the mask read first, for a
  // mask that holds a shrink's reach), else general ones.
  const bool adjusted = v.adjust[0] != 0.0f || v.adjust[1] != 0.0f || v.adjust[2] != 0.0f;
  const bool balance = v.balance[0] != 0.0f || v.balance[1] != 0.0f || v.balance[2] != 0.0f;
  const bool commonMode =
      (flags & kBaseLevel) && p.mode[2] == 1 && !adjusted && sharpen <= 0.0f;
  if (hdr) {
    const bool tp10 = source == Pipelines::kTp10;
    if (tp10 && commonMode && projection < 2 && !(flags & (kKeyGreen | kAlphaOut)))
      return pipelines_.equirectHdr(v.look, plain);
    return pipelines_.surroundHdr(tp10, sharpen > 0.0f, plain);
  }
  if (sharpen > 0.0f && p.mode[2] == 1 && !adjusted &&
      !(flags & (kKeyGreen | kAlphaOut | kColourKey))) {
    if (source >= Pipelines::kYcbcr)
      return pipelines_.q08cSharpTap(source, !(flags & (kLook | kTvGamma)), plain);
    if (source == Pipelines::kPlanes)
      return pipelines_.get(Pipelines::kSurroundPlanesSharpen, {plain});
  }
  if (flags & kColourKey) {
    if (commonMode && projection < 3 && !(flags & kKeyGreen))
      return pipelines_.keyed(source, plain, v.look, v.key.shrink > 0);
    return VK_NULL_HANDLE;
  }
  if (!commonMode || (maskFirst && (flags & kKeyGreen)) ||
      ((flags & kChromaKey) && (balance || v.look) && (flags & kKeyGreen)))
    return VK_NULL_HANDLE;
  const auto family = projection >= 3   ? Pipelines::kCubemap
                      : projection == 2 ? Pipelines::kFisheye
                                        : Pipelines::kEquirect;
  const auto packed = v.seeThrough.maskColours == MaskColours::RedBlue ? Pipelines::kPackedRedBlue
                                                                       : Pipelines::kPackedMask;
  const auto cut = maskFirst            ? packed
                   : flags & kChromaKey ? (p.chroma[3] > 0.0f ? Pipelines::kGreenScreenShrink
                                                              : Pipelines::kGreenScreen)
                                        : Pipelines::kUncut;
  const auto finish = v.look  ? Pipelines::kLookBalanced
                      : balance ? Pipelines::kBalanced
                                : Pipelines::kAsItIs;
  if (!plain && source >= Pipelines::kTp10 && (projection == 0 || projection == 2) &&
      cut == Pipelines::kUncut &&
      finish == Pipelines::kAsItIs && !(flags & (kFlip | kAlphaOut | kKeyGreen))) {
    // At least 1000 texels each way even in half a frame: half a texel
    // never exceeds the shader's minimum margin of 0.0005. The eye must also be
    // inside the focus sphere, with a little to spare for rounding: at a
    // short focus distance it can be outside.
    const Vec3 from{eye.viewer[0] - eye.camera[0], eye.viewer[1] - eye.camera[1],
                    eye.viewer[2] - eye.camera[2]};
    const bool inside = dot(from, from) < 0.99f * eye.viewer[3] * eye.viewer[3];
    if ((flags & kCorrect) && inside && v.texture->width >= 2000 && v.texture->height >= 2000)
      return projection == 0 ? pipelines_.correctedFront(source) : pipelines_.correctedFish(source);
    if (projection == 0) return pipelines_.frontHemisphere(source);
  }
  // The other colours' cuts are made for fisheye alone, and shrink's not
  // for cubemaps or with the look: else the general one.
  return pipelines_.surround(family, source, cut, plain, finish);
}

void SceneRenderer::drawOverlays(VkCommandBuffer cmd, EyePass pass, const EyeData& eye,
                                 const EyeMatrices& matrices, const std::vector<OverlayDraw>& items,
                                 const FrameScene& scene) {
  const float* pointer = scene.pointer;
  // Pushed once: the pipelines share the layout, so it stays for every draw.
  pushEye(cmd, eye);
  VkPipeline bound = VK_NULL_HANDLE;
  auto bind = [&](Pipelines::Id id) {
    if (bound == pipelines_.get(id, pass)) return;
    bound = pipelines_.get(id, pass);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound);
  };
  for (size_t k = 0; k < items.size(); ++k) {
    const OverlayDraw& item = items[k];
    if (const PanelItem* panel = std::get_if<PanelItem>(&item)) {
      if (!panel->texture) continue;
      // Only the panel with a pointed control is drawn by the pipeline that
      // draws it (with an unrated row's stars, by the one that draws them
      // too; while a value is held, the one that fades it); every other
      // panel and text by the plain one.
      bind(!panel->hover              ? Pipelines::kPanel
           : panel->hover->fade > 0   ? Pipelines::kPanelFaded
           : panel->hover->stars >= 0 ? Pipelines::kPanelStars
                                      : Pipelines::kPanelPointed);
      drawPanel(cmd, *panel);
    } else if (const QuadsItem* quads = std::get_if<QuadsItem>(&item)) {
      bind(Pipelines::kPointer);
      float color[4];
      for (int i = 0; i < 4; ++i) color[i] = pointer[i] * quads->opacity;
      for (const Quad& q : quads->quads) drawPointer(cmd, q, 0, color);
    } else if (const auto* marker = std::get_if<SeatMarker>(&item)) {
      // Other chairs can hide the star as the viewer leans. Keep the
      // pointer's target ring visible whenever the trigger would move.
      using Style = SeatMarker::Style;
      const bool star = marker->style == Style::Star;
      if (star && !pass.depth) continue;
      bind(star ? Pipelines::kSeatStar : Pipelines::kPointer);
      const float gold[4] = {1.0f, 0.62f, 0.095f, 1.0f};
      uint32_t flags = star ? kPointerStar : kPointerRing;
      if (marker->style == Style::GoldRing) flags |= kPointerStar;
      if (star && scene.environment == Environment::Treehouse) flags |= kPointerTreehouse;
      drawPointer(cmd, marker->corners, flags, marker->style == Style::Ring ? pointer : gold);
    } else if (const LaserItem* laser = std::get_if<LaserItem>(&item)) {
      bind(Pipelines::kPointer);
      const Vec3 from = laser->from, to = laser->to;
      float color[4];
      for (int i = 0; i < 4; ++i) color[i] = pointer[i] * laser->opacity;
      // A flat strip that always faces the eye: an unlit tube looks the same.
      const Vec3 dir = normalize(to - from);
      const Vec3 side = cross(dir, normalize(matrices.position - from));
      if (length(side) >= 1e-4f) {
        const Vec3 offset = normalize(side) * 0.0008f;  // 1.6 mm wide
        drawPointer(cmd, {from - offset, from + offset, to - offset, to + offset}, kPointerBeam, color);
      }
      // The dot: a disc facing the eye, which an unlit sphere looks like.
      if (laser->dotRadius <= 0) continue;
      const Vec3 dot = laser->dot;
      const Vec3 toEye = matrices.position - dot;
      const float distance = length(toEye);
      if (distance > 1e-4f) {
        const Vec3 n = toEye * (1.0f / distance);
        const Vec3 up = std::abs(n.y) < 0.9f ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
        const float radius = laser->dotRadius * distance;
        const Vec3 a = normalize(cross(up, n)) * radius;
        const Vec3 b = normalize(cross(n, a)) * radius;
        drawPointer(cmd, {dot - a - b, dot + a - b, dot - a + b, dot + a + b}, kPointerDot, color);
      }
    } else if (const PreviewItem* preview = std::get_if<PreviewItem>(&item)) {
      // Not one GL still holds (record() did not acquire it).
      const Texture* t = preview->texture;
      if (!t || (t->shared && t->shared->inGl())) continue;
      bind(Pipelines::kPreview);
      drawPreview(cmd, static_cast<int>(eye.position[3]), *preview);
    } else if (const auto* stream = std::get_if<Constellation>(&item)) {
      static_assert(sizeof(Constellation) == 144 && offsetof(Constellation, seconds) == 128 &&
                    kDrawPushOffset + sizeof(Constellation) <= kPushConstantBytes);
      bind(Pipelines::kConstellation);
      pushDraw(cmd, *stream);
      // Stars first, then the main current and its passing wisps.
      uint32_t count = stream->seconds < 0 ? 2048 : 10752;
      // One luminous surface behind the two clouds as they settle.
      if (stream->seconds >= 2.64f && stream->side < 0) ++count;
      vkCmdDraw(cmd, 4, count, 0, 0);
    }
  }
}

void SceneRenderer::drawPanel(VkCommandBuffer cmd, const PanelItem& panel) {
  PanelPush p{};
  uint32_t flags = 0;
  const Mat4 model = panel.curved ? panel.curved->model() : panel.model;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) p.model[r][c] = model.m[c * 4 + r];
  for (int i = 0; i < 4; ++i) p.uv[i] = panel.uv[i];
  p.shape[1] = 1.0f;
  if (panel.curved) {
    const CurvedPanel& c = *panel.curved;
    const float width = c.right - c.left, height = c.top - c.bottom;
    flags |= kPanelCurved;
    p.uv[0] = c.u0;
    p.uv[1] = c.u1;
    p.uv[2] = c.v0;
    p.uv[3] = c.v1;
    p.arc[0] = (c.left + c.u0 * width) / c.radius;
    p.arc[1] = (c.left + c.u1 * width) / c.radius;
    p.arc[2] = c.top - c.v0 * height;
    p.arc[3] = c.top - c.v1 * height;
    p.shape[0] = c.radius;
    p.shape[1] = c.pixelScale;
    p.lodBias = menuLodBias_;
  }
  if (panel.hover && panel.hover->fade > 0) {
    // kPanelFaded: the held row in hover, Magnify's scale in hoverClip.
    const PanelHover& h = *panel.hover;
    for (int i = 0; i < 4; ++i) p.hover[i] = h.rect[i];
    for (int i = 0; i < 4; ++i) p.hoverClip[i] = h.clip[i];
    p.shape[2] = h.radius;
    p.shape[3] = h.fade;
    flags |= uint32_t(std::clamp(h.scaleRadius, 0.0f, 255.0f)) << 8;
  } else if (panel.hover) {
    const PanelHover& h = *panel.hover;
    flags |= uint32_t(h.highlight) << 8 | uint32_t(h.shadow) << 16 | uint32_t(h.ink) << 24;
    flags |= uint32_t(std::lround(std::clamp(h.shown, 0.0f, 1.0f) * 31)) << 3;
    if (h.pressed) flags |= kPanelHoverPressed;
    if (h.ring) flags |= kPanelHoverRing;
    if (h.stars >= 0) p.shape[3] = h.stars;  // kPanelStars
    p.hoverFill = uint32_t(h.fill[0]) | uint32_t(h.fill[1]) << 8 | uint32_t(h.fill[2]) << 16 |
                  uint32_t(h.fill[3]) << 24;
    for (int i = 0; i < 4; ++i) p.hover[i] = h.rect[i];
    for (int i = 0; i < 4; ++i) p.hoverClip[i] = h.clip[i];
    p.shape[2] = h.radius;
  }
  p.opacity = panel.opacity;
  p.flags = flags;
  pipelines_.bindTextures(cmd, panel.texture, Pipelines::kCanvas);
  pushDraw(cmd, p);
  vkCmdDraw(cmd, panel.curved ? 2 * 65 : 4, 1, 0, 0);
}

void SceneRenderer::drawControllers(VkCommandBuffer cmd, EyePass pass, const EyeData& eye,
                                    int index) {
  ControllerPass::Quad quads[ControllerPass::kControllers];
  const int count = controllers_.quads(index, quads);
  if (count == 0) return;
  pushEye(cmd, eye);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.get(Pipelines::kPanel, pass));
  for (int i = 0; i < count; ++i) {
    PanelItem item;
    item.texture = &controllers_.texture();
    item.model = quads[i].model;
    std::copy(std::begin(quads[i].uv), std::end(quads[i].uv), item.uv);
    item.opacity = quads[i].opacity;
    drawPanel(cmd, item);
  }
}

void SceneRenderer::drawPointer(VkCommandBuffer cmd, const Quad& corners, uint32_t flags,
                                const float color[4]) {
  PointerPush p{};
  for (int i = 0; i < 4; ++i) {
    p.corners[i][0] = corners[i].x;
    p.corners[i][1] = corners[i].y;
    p.corners[i][2] = corners[i].z;
    p.corners[i][3] = 1.0f;
    p.color[i] = color[i];
  }
  p.mode[0] = flags;
  pushDraw(cmd, p);
  vkCmdDraw(cmd, 4, 1, 0, 0);
}

void SceneRenderer::drawPreview(VkCommandBuffer cmd, int eye, const PreviewItem& preview) {
  PreviewPush p{};
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 4; ++c) p.model[r][c] = preview.model.m[c * 4 + r];
  stereoRect(preview.format.stereo, preview.stereo ? eye : 0, p.picture);
  uint32_t flags = 0;
  if (preview.flip) flags |= kPreviewFlip;
  if (preview.format.projection != Projection::Flat) {
    flags |= kPreviewSurround;
    const Texture& t = *preview.texture;
    const float eyeAspect = static_cast<float>(t.width) * p.picture[0] /
                            (static_cast<float>(t.height) * p.picture[1]);
    p.mode[0] = static_cast<uint32_t>(surroundProjection(preview.format, eyeAspect, p.view[2]));
  }
  p.view[0] = preview.radius;
  p.view[1] = preview.halfAngle;
  p.view[3] = preview.opacity;
  p.mode[1] = flags;
  pipelines_.bindTextures(cmd, preview.texture, Pipelines::kVideoBase);
  pushDraw(cmd, p);
  // Curved: kColumns columns between pairs of vertices, as preview.vert counts them.
  constexpr uint32_t kPreviewColumns = 16;
  vkCmdDraw(cmd, preview.radius > 0 ? 2 * (kPreviewColumns + 1) : 4, 1, 0, 0);
}

bool SceneRenderer::readTimes(const GpuContext::FrameSlot& slot, GpuTimes& times) {
  if (slot.timestampsWritten < kCount) return false;
  uint64_t ticks[GpuContext::kTimestamps];
  if (!gpu_->readTimestamps(slot, ticks)) return false;
  const double ms = gpu_->caps().timestampPeriod * 1e-6;
  auto span = [&](Timestamp a, Timestamp b) {
    // Masked to the valid bits, a counter may wrap between two of them.
    return ticks[b] >= ticks[a] ? static_cast<double>(ticks[b] - ticks[a]) * ms : 0.0;
  };
  times.upload = span(kStart, kUploaded);
  times.keyMask = span(kUploaded, kKeyMaskDone);
  times.light = span(kKeyMaskDone, kLightDone);
  times.eye[0] = span(kLightDone, kEye0Done);
  times.eye[1] = span(kEye0Done, kEye1Done);
  times.mirror = span(kEye1Done, kEnd);
  times.frame = span(kStart, kEnd);
  return true;
}
