// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "scene_renderer.h"

#include "direct_video.h"
#include "gl_interop.h"
#include "room_asset.h"
#include "xr_context.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/fullscreen.vert.h"
#include "shaders/sky.frag.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// The sky: a cubemap made once at startup. 1280 texels a face: 11 a degree
// at a face's centre (as the 4096-wide equirect it replaced had at the
// horizon), more towards its edges.
constexpr uint32_t kSkySize = 1280;
constexpr uint32_t kCubeFaces = 6;

// The picture as the flat screen shows it, for a capture filling the view:
// the screen at the anchor, unturned and unbent, seen from there.
struct FlatPicture {
  VideoDraw draw;
  EyeMatrices eye;
  // What makes what it shows: its picture and how it is drawn.
  struct Look {
    const void* image;
    uint64_t generation;
    float size[3], adjust[3], balance[3];
    // Picture adjustments and HDR tone mapping can change a held frame
    // in place, including the knee and slope in the first two matrix slots.
    float range[4], matrix[4];
    uint32_t bits;
  } look;
};

// One tap per pixel (Off): captures are blurred far more right after, and
// on the Steam Frame the four of On made the capture cost twice as much.
FlatPicture flatPicture(const VideoDraw& video) {
  FlatPicture f;
  f.draw = video;
  f.draw.screen = ScreenPlacement{};
  f.draw.screen.size = video.screen.size;
  f.draw.screen.mountWidth = video.screen.mountWidth;
  f.draw.screen.size.curve = 0.0f;
  f.draw.screen.size.elevation = 0.0f;  // straight ahead of captureEye
  f.draw.antiShimmer = AntiShimmer::Off;
  f.draw.correction = StereoCorrection{};
  const ScreenSurface plane = shownSurface(f.draw.screen, video.shown);
  f.eye = ScreenLight::captureEye(plane.width(), plane.height(), plane.distance());
  FlatPicture::Look& look = f.look;
  std::memset(&look, 0, sizeof look);
  const Texture& t = *video.texture;
  look.image = t.yuv ? static_cast<const void*>(t.yuv) : t.shared ? static_cast<const void*>(t.shared)
                                                                  : static_cast<const void*>(t.image);
  look.generation = t.yuv ? t.yuv->serial() : t.shared ? t.shared->content() : 0;
  if (t.yuv) {
    const YuvColor& color = t.yuv->color();
    std::copy_n(color.range, 4, look.range);
    std::copy_n(color.matrix, 4, look.matrix);
  }
  look.size[0] = plane.width();
  look.size[1] = plane.height();
  look.size[2] = plane.distance();
  for (int i = 0; i < 3; ++i) {
    look.adjust[i] = video.adjust[i];
    look.balance[i] = video.balance[i];
  }
  look.bits = uint32_t(video.flip) | uint32_t(video.tvGamma) << 1 | uint32_t(video.photo) << 2 |
              uint32_t(video.mipmaps) << 3 | uint32_t(video.look) << 4 |
              uint32_t(video.format.stereo) << 8;
  return f;
}

// The part of `a` inside `b`: no width if none.
VkRect2D intersection(const VkRect2D& a, const VkRect2D& b) {
  const int32_t left = std::max(a.offset.x, b.offset.x), top = std::max(a.offset.y, b.offset.y);
  const int32_t right = std::min(a.offset.x + static_cast<int32_t>(a.extent.width),
                                 b.offset.x + static_cast<int32_t>(b.extent.width));
  const int32_t bottom = std::min(a.offset.y + static_cast<int32_t>(a.extent.height),
                                  b.offset.y + static_cast<int32_t>(b.extent.height));
  if (right <= left || bottom <= top) return {};
  return {{left, top}, {static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)}};
}

// A full-view triangle drawn in
// `area` except `hole`: in up to four bands around it, each with its own
// scissor, which is then the area's again.
void drawAround(VkCommandBuffer cmd, const VkRect2D& area, const VkRect2D& hole) {
  if (hole.extent.width == 0) {
    vkCmdDraw(cmd, 3, 1, 0, 0);
    return;
  }
  const int32_t left = area.offset.x, top = area.offset.y;
  const int32_t right = left + static_cast<int32_t>(area.extent.width);
  const int32_t bottom = top + static_cast<int32_t>(area.extent.height);
  const int32_t holeRight = hole.offset.x + static_cast<int32_t>(hole.extent.width);
  const int32_t holeBottom = hole.offset.y + static_cast<int32_t>(hole.extent.height);
  const VkRect2D bands[4] = {
      {{left, top}, {area.extent.width, static_cast<uint32_t>(hole.offset.y - top)}},
      {{left, holeBottom}, {area.extent.width, static_cast<uint32_t>(bottom - holeBottom)}},
      {{left, hole.offset.y}, {static_cast<uint32_t>(hole.offset.x - left), hole.extent.height}},
      {{holeRight, hole.offset.y}, {static_cast<uint32_t>(right - holeRight), hole.extent.height}}};
  for (const VkRect2D& band : bands) {
    if (band.extent.width == 0 || band.extent.height == 0) continue;
    vkCmdSetScissor(cmd, 0, 1, &band);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  vkCmdSetScissor(cmd, 0, 1, &area);
}

}  // namespace

// Renders the night sky once into a mipmapped cubemap, a face per pass, on
// the GPU at startup.
bool SceneRenderer::createSky() {
  GpuContext& gpu = *gpu_;
  VkDevice d = gpu.device();
  const uint32_t levels = 1 + static_cast<uint32_t>(std::floor(std::log2(kSkySize)));
  if (!gpu.createImage(kSkySize, kSkySize, levels, VK_FORMAT_R8G8B8A8_SRGB,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                       skyImage_, "sky", VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT))
    return false;

  VkAttachmentDescription2 color{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2};
  color.format = VK_FORMAT_R8G8B8A8_SRGB;
  color.samples = VK_SAMPLE_COUNT_1_BIT;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // every pixel is drawn
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  color.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  VkAttachmentReference2 ref{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
  ref.attachment = 0;
  ref.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  ref.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &ref;
  VkSubpassDependency2 dep{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2};
  dep.srcSubpass = 0;
  dep.dstSubpass = VK_SUBPASS_EXTERNAL;
  dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dep.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
  dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  dep.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  VkRenderPassCreateInfo2 passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
  passInfo.attachmentCount = 1;
  passInfo.pAttachments = &color;
  passInfo.subpassCount = 1;
  passInfo.pSubpasses = &subpass;
  passInfo.dependencyCount = 1;
  passInfo.pDependencies = &dep;
  VkRenderPass pass = VK_NULL_HANDLE;
  VkImageView faces[kCubeFaces] = {};  // each face's full-size level
  VkFramebuffer framebuffers[kCubeFaces] = {};
  VkPipeline pipeline = VK_NULL_HANDLE;
  // A failed create leaves its output undefined: such a handle is reset, so
  // the cleanup below only destroys what exists.
  bool ok = gpu.check(vkCreateRenderPass2(d, &passInfo, nullptr, &pass), "sky render pass");
  if (!ok) pass = VK_NULL_HANDLE;
  for (uint32_t f = 0; ok && f < kCubeFaces; ++f) {
    VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    view.image = skyImage_.image;
    view.viewType = VK_IMAGE_VIEW_TYPE_2D;
    view.format = VK_FORMAT_R8G8B8A8_SRGB;
    view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, f, 1};
    ok = gpu.check(vkCreateImageView(d, &view, nullptr, &faces[f]), "sky view");
    if (!ok) {
      faces[f] = VK_NULL_HANDLE;
      break;
    }
    VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fb.renderPass = pass;
    fb.attachmentCount = 1;
    fb.pAttachments = &faces[f];
    fb.width = kSkySize;
    fb.height = kSkySize;
    fb.layers = 1;
    ok = gpu.check(vkCreateFramebuffer(d, &fb, nullptr, &framebuffers[f]), "sky framebuffer");
    if (!ok) framebuffers[f] = VK_NULL_HANDLE;
  }
  if (ok) {
    pipeline = pipelines_.create(
        {kSpirv_fullscreen_vert, kSpirv_sky_frag, VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST, false},
        pass, "sky pipeline");
    ok = pipeline != VK_NULL_HANDLE;
  }
  VkCommandBuffer cmd = ok ? gpu.beginOneShot() : VK_NULL_HANDLE;
  if (cmd) {
    for (uint32_t f = 0; f < kCubeFaces; ++f) {
      VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
      begin.renderPass = pass;
      begin.framebuffer = framebuffers[f];
      begin.renderArea = {{0, 0}, {kSkySize, kSkySize}};
      VkSubpassBeginInfo subpassBegin{VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO};
      subpassBegin.contents = VK_SUBPASS_CONTENTS_INLINE;
      vkCmdBeginRenderPass2(cmd, &begin, &subpassBegin);
      const VkViewport viewport{0, 0, static_cast<float>(kSkySize), static_cast<float>(kSkySize),
                                0, 1};
      vkCmdSetViewport(cmd, 0, 1, &viewport);
      vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
      const int32_t face = static_cast<int32_t>(f);  // sky.frag's push constant
      vkCmdPushConstants(cmd, pipelines_.layout(),
                         VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(face),
                         &face);
      vkCmdDraw(cmd, 3, 1, 0, 0);
      VkSubpassEndInfo end{VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
      vkCmdEndRenderPass2(cmd, &end);
    }
    recordMipmaps(cmd, skyImage_.image, kSkySize, kSkySize, levels, 0, kCubeFaces);
    ok = gpu.submitOneShot(cmd) != 0;
  } else {
    ok = false;
  }
  gpu.retire([d, pass, faces, framebuffers, pipeline] {
    if (pipeline) vkDestroyPipeline(d, pipeline, nullptr);
    for (VkFramebuffer fb : framebuffers)
      if (fb) vkDestroyFramebuffer(d, fb, nullptr);
    for (VkImageView v : faces)
      if (v) vkDestroyImageView(d, v, nullptr);
    if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
  if (!ok) return false;
  sky_.image = skyImage_.image;
  sky_.view = skyImage_.view;
  sky_.width = kSkySize;
  sky_.height = kSkySize;
  sky_.levels = levels;
  return true;
}

// The shafts' noise strip and its mip levels, uploaded once.
bool SceneRenderer::createAuroraNoise() {
  GpuContext& gpu = *gpu_;
  const std::vector<uint8_t> bytes = auroraNoiseLevels();
  GpuBuffer staging;
  if (!gpu.createImage(kAuroraNoiseWidth, 1, kAuroraNoiseLevels, VK_FORMAT_R8_UNORM,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                       auroraNoiseImage_, "aurora noise") ||
      !gpu.createBuffer(bytes.size(), VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging,
                        "aurora noise upload"))
    return false;
  std::memcpy(staging.mapped, bytes.data(), bytes.size());
  gpu.flush(staging, 0, VK_WHOLE_SIZE);
  VkCommandBuffer cmd = gpu.beginOneShot();
  bool ok = cmd != VK_NULL_HANDLE;
  if (ok) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = auroraNoiseImage_.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, kAuroraNoiseLevels, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copies[kAuroraNoiseLevels] = {};
    for (uint32_t l = 0; l < kAuroraNoiseLevels; ++l) {
      copies[l].bufferOffset = l * kAuroraNoiseWidth;
      copies[l].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
      copies[l].imageExtent = {std::max(1u, kAuroraNoiseWidth >> l), 1, 1};
    }
    vkCmdCopyBufferToImage(cmd, staging.buffer, auroraNoiseImage_.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kAuroraNoiseLevels, copies);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &b);
    ok = gpu.submitOneShot(cmd) != 0;
  }
  gpu.retire(staging);
  if (!ok) return false;
  auroraNoise_.image = auroraNoiseImage_.image;
  auroraNoise_.view = auroraNoiseImage_.view;
  auroraNoise_.width = kAuroraNoiseWidth;
  auroraNoise_.height = 1;
  auroraNoise_.levels = kAuroraNoiseLevels;
  return true;
}

void SceneRenderer::drawSky(VkCommandBuffer cmd, bool plain, EyeData eye, const VkRect2D& area,
                            const VkRect2D& hole) {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    pipelines_.get(Pipelines::kBackground, {plain}));
  pipelines_.bindTextures(cmd, &sky_, Pipelines::kSky);
  pushEye(cmd, eye);
  drawAround(cmd, area, hole);
}

void SceneRenderer::drawAurora(VkCommandBuffer cmd, bool plain, const EyeData& eye,
                               const AuroraScene& aurora, const VkRect2D& area,
                               const VkRect2D& hole) {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    pipelines_.get(Pipelines::kAurora, {plain}));
  const Texture* light = screenLight_.maps();
  pipelines_.bindTextures(cmd, &auroraNoise_, Pipelines::kRepeat, light);
  pushEye(cmd, eye);
  pushDraw(cmd, auroraPush(aurora, light ? screenLight_.diffuseCorner() : nullptr));
  drawAround(cmd, area, hole);
}

void SceneRenderer::recordScreenLight(const GpuContext::FrameSlot& slot, const EyeFrame& eyes,
                                      const EyeMatrices* matrices, const FrameScene& scene,
                                      const VideoDraw* video) {
  if (scene.environment != Environment::SteamVr || !scene.aurora.screenLight || !video ||
      !video->texture || video->format.projection != Projection::Flat || testPattern_ ||
      eyes.count < 1) {
    screenLight_.off();
    return;
  }
  const FlatPicture flat = flatPicture(*video);
  if (screenLight_.beginCapture(slot, &flat.look, sizeof flat.look)) {
    const VkRect2D area{{0, 0}, {ScreenLight::kSize, ScreenLight::kSize}};
    const EyePass plain{true};
    drawVideo(slot.cmd, plain, eyeData(flat.eye, area, 0), 0, flat.draw, ClearMode::Dark, 0.0f);
    screenLight_.endCapture(slot);
  }
  // The screen as it is: its corners, a section or (curved) three.
  const ScreenSurface surface = shownSurface(video->screen, video->shown);
  ScreenLight::Screen screen;
  screen.sections = surface.radius() > 0.0f ? 3 : 1;
  for (int i = 0; i <= screen.sections; ++i) {
    const float x = surface.width() * (static_cast<float>(i) / screen.sections - 0.5f);
    screen.top[i] = scene.floor.pointInRoom(surface.point(x, 0.5f * surface.height()));
    screen.bottom[i] = scene.floor.pointInRoom(surface.point(x, -0.5f * surface.height()));
  }
  Vec3 positions[2];
  for (int i = 0; i < eyes.count && i < 2; ++i) positions[i] = scene.floor.pointInRoom(matrices[i].position);
  screenLight_.drawMaps(slot.cmd, screen, positions, std::min(eyes.count, 2));
}

void SceneRenderer::recordPictureGlow(const GpuContext::FrameSlot& slot, const FrameScene& scene,
                                      const VideoDraw* video) {
  if (testPattern_) return;
  const std::optional<VideoDraw>& open = scene.video;
  if (scene.environment != Environment::Treehouse || !open || scene.roomLight.house >= RoomLightPush::kPausedHouse ||
      !scene.returningToHouse)
    deckReflection_ = {};
  const bool captureOnly = roomAsset(scene.environment) != nullptr;
  if ((!captureOnly && scene.environment != Environment::Afterglow) || !open || !open->texture ||
      open->format.projection != Projection::Flat) {
    glow_.forget();
    return;
  }
  // Its image not usable in this frame (recordFrame): the same picture,
  // kept for the next.
  if (!video || !video->texture) return;
  // Each glow texel averages sixteen capture texels, then eases over time,
  // and the light blurs it again, so nothing of the decoded frame's detail
  // survives anyway.
  const FlatPicture flat = flatPicture(*video);
  const uint32_t size = captureOnly ? PictureGlow::kRoomSize : PictureGlow::kCaptureSize;
  if (glow_.beginCapture(slot, &flat.look, sizeof flat.look, size)) {
    const VkRect2D area{{0, 0}, {size, size}};
    const EyePass plain{true};
    drawVideo(slot.cmd, plain, eyeData(flat.eye, area, 0), 0, flat.draw, ClearMode::Dark, 0.0f, captureOnly);
    glow_.endCapture(slot, scene.afterglow.seconds, scene.afterglow.pictureSince);
  }
  if (!captureOnly || scene.environment == Environment::Hills || scene.environment == Environment::Treehouse)
    glow_.ease(slot.cmd, scene.afterglow.seconds);
  if (captureOnly) return;
  // The screen's light on the floor, at full strength: the eyes' draws
  // scale it (drawAfterglowLight).
  const ScreenSurface screen = shownSurface(video->screen, video->shown);
  const AfterglowLightPush floor = afterglowLightPush(scene.floor.origin.y, screen, 1.0f);
  glow_.lightFloor(slot.cmd, kDrawPushOffset, &floor, sizeof floor);
}

void SceneRenderer::drawAfterglow(VkCommandBuffer cmd, bool plain, const EyeData& eye,
                                  const FrameScene& scene, const EyeFrame& eyes,
                                  const EyeMatrices* matrices, int index, const VkRect2D& area,
                                  const VkRect2D& hole) {
  Vec3 head;
  for (int i = 0; i < eyes.count; ++i) head = head + matrices[i].position * (1.0f / eyes.count);
  const Vec3 offset = scene.floor.directionInRoom(matrices[index].position - head);
  const AfterglowPush sky = afterglowPush(scene.afterglow, offset, eye.position[1]);
  if (afterglowHorizonOnly(scene.afterglow)) {
    // Only where the horizon's light reaches, and not where the opaque
    // screen will cover it: the rest stays as cleared.
    const AfterglowBand band = afterglowHorizonBand(matrices[index].orientation, eye.position[1], eye.tangents);
    const float width = static_cast<float>(area.extent.width), height = static_cast<float>(area.extent.height);
    const int32_t left = static_cast<int32_t>(band.left * width), top = static_cast<int32_t>(band.top * height);
    const int32_t right = static_cast<int32_t>(band.right * width), bottom = static_cast<int32_t>(band.bottom * height);
    if (right > left && bottom > top) {
      const VkRect2D part{{area.offset.x + left, area.offset.y + top},
                          {static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)}};
      vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                        pipelines_.get(Pipelines::kAfterglowHorizon, {plain}));
      pushEye(cmd, eye);
      pushDraw(cmd, sky);
      vkCmdSetScissor(cmd, 0, 1, &part);
      drawAround(cmd, part, hole.extent.width ? intersection(hole, part) : VkRect2D{});
      vkCmdSetScissor(cmd, 0, 1, &area);
    }
  } else {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                      pipelines_.get(Pipelines::kAfterglow, {plain}));
    pushEye(cmd, eye);
    pushDraw(cmd, sky);
    // All of it, also under the screen: a pixel there costs less than its
    // triangles drawn again for each side of a hole.
    vkCmdDraw(cmd, kAfterglowVertices, 1, 0, 0);
  }
  bool stars = false;
  const AfterglowStarsPush starsPush = afterglowStarsPush(scene.afterglow, stars);
  if (!stars) return;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    pipelines_.get(Pipelines::kAfterglowStars, {plain}));
  pushEye(cmd, eye);
  pushDraw(cmd, starsPush);
  vkCmdDraw(cmd, kAfterglowStars * 6, 1, 0, 0);
}

void SceneRenderer::drawAfterglowLight(VkCommandBuffer cmd, bool plain, const EyeData& eye,
                                       const FrameScene& scene, const VideoDraw& video) {
  const Texture* glow = glow_.glow();
  const float light = glow_.light(scene.afterglow.seconds);
  if (!glow || light <= 0.0f || !video.texture || video.format.projection != Projection::Flat) return;
  const ScreenSurface screen = shownSurface(video.screen, video.shown);
  const float opacity = scene.clear == ClearMode::Transparent ? video.opacity / 100.0f : 1.0f;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    pipelines_.get(Pipelines::kAfterglowLight, {plain}));
  pipelines_.bindTextures(cmd, glow, Pipelines::kSky);
  pushEye(cmd, eye);
  pushDraw(cmd, afterglowLightPush(scene.floor.origin.y, screen, light * opacity));
  // The halo and the reflection read the glow, the pool its own light.
  const uint32_t halo = 108 * 6, reflection = 108 * 6, pool = kAfterglowLightVertices - halo - reflection;
  vkCmdDraw(cmd, halo + reflection, 1, 0, 0);
  const Texture* floor = glow_.floorLight();
  if (!floor) return;
  pipelines_.bindTextures(cmd, floor, Pipelines::kSky);
  vkCmdDraw(cmd, pool, 1, halo + reflection, 0);
}
