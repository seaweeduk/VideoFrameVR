#include "screen_light.h"

#include "offscreen_pass.h"
#include "pipelines.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "ltc_tables.h"
#include "shaders/light_blur.frag.h"
#include "shaders/ltc_light.frag.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// The maps' image (screen_light.glsl): the diffuse part, then each eye's
// specular map beside it, the right eye's under the left's.
constexpr uint32_t kAtlasWidth = ScreenLight::kDiffuseSize + ScreenLight::kSpecularSize;
constexpr uint32_t kAtlasHeight =
    std::max(ScreenLight::kDiffuseSize, 2 * ScreenLight::kSpecularSize);
constexpr VkFormat kAtlasFormat = VK_FORMAT_R8G8B8A8_SRGB;
constexpr uint32_t kTableSize = 64;  // each LTC table's side
constexpr uint32_t kReadbackSize = ScreenLight::kSize >> ScreenLight::kReadbackLevel;
static_assert(kReadbackSize == 64, "RoomColour reads 64 x 64");
// The floor's origin is this many texels into the diffuse map's part.
constexpr int kDiffuseMiddle = ScreenLight::kDiffuseSize / 2;

// shaders/ltc_light.frag's push constants.
struct LightPush {
  float top[4][4];
  float bottom[4][4];
  float eye[4];
  float corner[4];
  int32_t mode[4];
};
static_assert(sizeof(LightPush) == 176, "LightPush must match shaders/ltc_light.frag");

// shaders/light_blur.frag's.
struct BlurPush {
  float step[4];
};

void push(VkCommandBuffer cmd, const Pipelines& pipelines, const void* data, uint32_t bytes) {
  vkCmdPushConstants(cmd, pipelines.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, bytes, data);
}

void beginPass(VkCommandBuffer cmd, VkRenderPass pass, VkFramebuffer framebuffer, VkRect2D area,
               bool clear) {
  VkClearValue black{};
  black.color = {{0.0f, 0.0f, 0.0f, 1.0f}};
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass;
  begin.framebuffer = framebuffer;
  begin.renderArea = area;
  begin.clearValueCount = clear ? 1 : 0;
  begin.pClearValues = clear ? &black : nullptr;
  vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
}

void viewport(VkCommandBuffer cmd, VkRect2D area) {
  const VkViewport v{static_cast<float>(area.offset.x), static_cast<float>(area.offset.y),
                     static_cast<float>(area.extent.width), static_cast<float>(area.extent.height),
                     0.0f, 1.0f};
  vkCmdSetViewport(cmd, 0, 1, &v);
  vkCmdSetScissor(cmd, 0, 1, &area);
}

void imageBarrier(VkCommandBuffer cmd, VkImage image, uint32_t level, VkImageLayout from,
                  VkImageLayout to, VkPipelineStageFlags srcStage, VkAccessFlags srcAccess,
                  VkPipelineStageFlags dstStage, VkAccessFlags dstAccess) {
  VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  b.srcAccessMask = srcAccess;
  b.dstAccessMask = dstAccess;
  b.oldLayout = from;
  b.newLayout = to;
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.image = image;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, level, 1, 0, 1};
  vkCmdPipelineBarrier(cmd, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

void setFloat3(float* out, Vec3 v) {
  out[0] = v.x;
  out[1] = v.y;
  out[2] = v.z;
}

}  // namespace

ScreenLight::~ScreenLight() {
  if (!gpu_) return;
  VkDevice d = gpu_->device();
  std::vector<VkFramebuffer> framebuffers = chainTargets_;
  framebuffers.insert(framebuffers.end(), acrossTargets_.begin(), acrossTargets_.end());
  framebuffers.push_back(atlasTarget_);
  gpu_->retire([d, framebuffers, views = views_, passes = std::vector<VkRenderPass>{blurPass_, mapPass_},
                pipelines = std::vector<VkPipeline>{blurPipeline_, lightPipeline_}] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkFramebuffer f : framebuffers)
      if (f) vkDestroyFramebuffer(d, f, nullptr);
    for (VkImageView v : views)
      if (v) vkDestroyImageView(d, v, nullptr);
    for (VkRenderPass p : passes)
      if (p) vkDestroyRenderPass(d, p, nullptr);
  });
  gpu_->retire(chain_);
  gpu_->retire(across_);
  gpu_->retire(atlasImage_);
  gpu_->retire(tablesImage_);
  gpu_->retire(tablesStaging_);
  for (GpuBuffer& b : copies_) gpu_->retire(b);
}

void ScreenLight::init(GpuContext& gpu, const Pipelines& pipelines, VkRenderPass plainPass,
                       VkFormat format) {
  gpu_ = &gpu;
  pipelines_ = &pipelines;
  plainPass_ = plainPass;
  format_ = format;
}

bool ScreenLight::create() {
  return createImages() && stageTables() && createPipelines();
}

bool ScreenLight::createImages() {
  GpuContext& gpu = *gpu_;
  const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  if (!gpu.createImage(kSize, kSize, kLevels, format_, usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, chain_,
                       "screen light picture") ||
      !gpu.createImage(kSize, kSize, kLevels - 1, format_, usage, across_, "screen light blur") ||
      !gpu.createImage(kAtlasWidth, kAtlasHeight, 1, kAtlasFormat, usage | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                       atlasImage_, "screen light maps") ||
      !createOffscreenPass(gpu, format_, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, blurPass_,
                           "screen light blur pass") ||
      !createOffscreenPass(gpu, kAtlasFormat, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT, mapPass_,
                           "screen light map pass"))
    return false;
  auto wrap = [](const GpuImage& image, VkImageView view, uint32_t level, uint32_t levels) {
    Texture t;
    t.image = image.image;
    t.view = view;
    t.width = std::max(1u, image.width >> level);
    t.height = std::max(1u, image.height >> level);
    t.levels = levels;
    return t;
  };
  picture_ = wrap(chain_, chain_.view, 0, kLevels);
  atlas_ = wrap(atlasImage_, atlasImage_.view, 0, 1);
  // A view, and a framebuffer, of each level.
  auto level = [&](const GpuImage& image, uint32_t i, VkRenderPass pass, std::vector<Texture>& views,
                   std::vector<VkFramebuffer>& targets) {
    VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    info.image = image.image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = format_;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, i, 1, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    if (!gpu.check(vkCreateImageView(gpu.device(), &info, nullptr, &view), "screen light level"))
      return false;
    views_.push_back(view);
    views.push_back(wrap(image, view, i, 1));
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    const bool ok = createOffscreenFramebuffer(gpu, pass, view, views.back().width, views.back().height,
                                               framebuffer, "screen light level");
    targets.push_back(ok ? framebuffer : VK_NULL_HANDLE);
    return ok;
  };
  for (uint32_t i = 0; i < kLevels; ++i)
    if (!level(chain_, i, i == 0 ? plainPass_ : blurPass_, chainLevels_, chainTargets_)) return false;
  for (uint32_t i = 0; i + 1 < kLevels; ++i)
    if (!level(across_, i, blurPass_, acrossLevels_, acrossTargets_)) return false;
  if (!createOffscreenFramebuffer(gpu, mapPass_, atlasImage_.view, kAtlasWidth, kAtlasHeight, atlasTarget_,
                                  "screen light maps"))
    return false;
  for (int i = 0; i < GpuContext::kFramesInFlight; ++i)
    if (!gpu.createBuffer(kReadbackSize * kReadbackSize * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, copies_[i],
                          "screen light readback"))
      return false;
  pixels_.resize(kReadbackSize * kReadbackSize * 4);
  readback_.stride = kReadbackSize * 4;
  readback_.bgr = format_ == VK_FORMAT_B8G8R8A8_SRGB;
  return true;
}

// The two tables side by side, as their half floats: the image, and their
// bytes to copy into it (start()).
bool ScreenLight::stageTables() {
  GpuContext& gpu = *gpu_;
  constexpr size_t kTableBytes = kTableSize * kTableSize * 8;
  static_assert(sizeof(kLtcTable1) == kTableBytes && sizeof(kLtcTable2) == kTableBytes,
                "packaging/ltc's tables are 64 x 64 RGBA half floats");
  if (!gpu.createImage(2 * kTableSize, kTableSize, 1, VK_FORMAT_R16G16B16A16_SFLOAT,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, tablesImage_,
                       "LTC tables") ||
      !gpu.createBuffer(2 * kTableBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, tablesStaging_,
                        "LTC tables upload"))
    return false;
  std::memcpy(tablesStaging_.mapped, kLtcTable1, kTableBytes);
  std::memcpy(static_cast<uint8_t*>(tablesStaging_.mapped) + kTableBytes, kLtcTable2, kTableBytes);
  gpu.flush(tablesStaging_, 0, VK_WHOLE_SIZE);
  tables_.image = tablesImage_.image;
  tables_.view = tablesImage_.view;
  tables_.width = 2 * kTableSize;
  tables_.height = kTableSize;
  return true;
}

// In the frame, before anything reads them: the maps black, ready to be
// read and drawn over (mapPass_ keeps what is outside its area), and the tables
// copied in.
void ScreenLight::start(VkCommandBuffer cmd) {
  imageBarrier(cmd, atlasImage_.image, 0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  const VkClearColorValue black{{0.0f, 0.0f, 0.0f, 1.0f}};
  const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdClearColorImage(cmd, atlasImage_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &all);
  imageBarrier(cmd, atlasImage_.image, 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
               VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  imageBarrier(cmd, tablesImage_.image, 0, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
  constexpr VkDeviceSize kTableBytes = kTableSize * kTableSize * 8;
  VkBufferImageCopy copies[2] = {};
  for (uint32_t i = 0; i < 2; ++i) {
    copies[i].bufferOffset = i * kTableBytes;
    copies[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copies[i].imageOffset = {static_cast<int32_t>(i * kTableSize), 0, 0};
    copies[i].imageExtent = {kTableSize, kTableSize, 1};
  }
  vkCmdCopyBufferToImage(cmd, tablesStaging_.buffer, tablesImage_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2,
                         copies);
  imageBarrier(cmd, tablesImage_.image, 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
               VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  state_ = State::Starting;
}

bool ScreenLight::createPipelines() {
  const VkColorComponentFlags rgba = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  blurPipeline_ = fullscreenPipeline(*gpu_, pipelines_->layout(), blurPass_, kSpirv_light_blur_frag,
                                     sizeof(kSpirv_light_blur_frag), 0, rgba, "screen light blur");
  lightPipeline_ = fullscreenPipeline(*gpu_, pipelines_->layout(), mapPass_, kSpirv_ltc_light_frag,
                                      sizeof(kSpirv_ltc_light_frag), 0, rgba, "screen light maps");
  return blurPipeline_ && lightPipeline_;
}

void ScreenLight::collect() {
  constexpr int kSlots = GpuContext::kFramesInFlight;
  if (std::find(copy_, copy_ + kSlots, Copy::Pending) == copy_ + kSlots) return;
  const uint64_t done = gpu_->completed();
  int newest = -1;
  for (int i = 0; i < kSlots; ++i)
    if (copy_[i] == Copy::Pending && copied_[i] <= done && (newest < 0 || copied_[i] > copied_[newest]))
      newest = i;
  if (newest < 0) return;
  // Older copies not read yet are dropped: none is read after a newer one.
  for (int i = 0; i < kSlots; ++i)
    if (copy_[i] == Copy::Pending && copied_[i] <= copied_[newest]) copy_[i] = Copy::None;
  const GpuBuffer& buffer = copies_[newest];
  if (!buffer.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = buffer.memory;
    range.size = VK_WHOLE_SIZE;
    if (!gpu_->check(vkInvalidateMappedMemoryRanges(gpu_->device(), 1, &range), "screen light readback"))
      return;
  }
  std::memcpy(pixels_.data(), buffer.mapped, pixels_.size());
  readback_.pixels = pixels_.data();
  ++readback_.serial;
}

bool ScreenLight::beginCapture(const GpuContext::FrameSlot& slot, const void* look, size_t bytes) {
  if (state_ == State::Empty) state_ = create() ? State::Made : State::Failed;
  if (state_ == State::Made) start(slot.cmd);
  if (state_ != State::Starting && state_ != State::Ready) return false;
  const auto* begin = static_cast<const uint8_t*>(look);
  if (look_.size() == bytes && std::equal(begin, begin + bytes, look_.begin())) return false;
  look_.assign(begin, begin + bytes);
  ++captures_;
  // After the last frame's reads of the picture.
  vkCmdPipelineBarrier(slot.cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
  const VkRect2D area{{0, 0}, {kSize, kSize}};
  beginPass(slot.cmd, plainPass_, chainTargets_[0], area, true);
  viewport(slot.cmd, area);
  return true;
}

EyeMatrices ScreenLight::captureEye(float width, float height, float distance) {
  EyeMatrices eye;
  eye.tanRight = 0.5f * width / distance;
  eye.tanLeft = -eye.tanRight;
  eye.tanUp = 0.5f * height / distance;
  eye.tanDown = -eye.tanUp;
  return eye;
}

void ScreenLight::endCapture(const GpuContext::FrameSlot& slot) {
  VkCommandBuffer cmd = slot.cmd;
  vkCmdEndRenderPass(cmd);
  imageBarrier(cmd, chain_.image, 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
               VK_ACCESS_SHADER_READ_BIT);
  blur(cmd);
  copyReadback(slot);
}

// Each level across into the same size, then down into the next level.
void ScreenLight::blur(VkCommandBuffer cmd) {
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, blurPipeline_);
  for (uint32_t i = 0; i + 1 < kLevels; ++i) {
    const uint32_t size = kSize >> i;
    const float texel = 1.0f / static_cast<float>(size);
    const VkRect2D same{{0, 0}, {size, size}}, half{{0, 0}, {size / 2, size / 2}};
    beginPass(cmd, blurPass_, acrossTargets_[i], same, false);
    viewport(cmd, same);
    pipelines_->bindTextures(cmd, &chainLevels_[i], Pipelines::kChroma);
    const BlurPush across{{texel, 0.0f, texel, texel}};
    push(cmd, *pipelines_, &across, sizeof across);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
    beginPass(cmd, blurPass_, chainTargets_[i + 1], half, false);
    viewport(cmd, half);
    pipelines_->bindTextures(cmd, &acrossLevels_[i], Pipelines::kChroma);
    const BlurPush down{{0.0f, texel, 2.0f * texel, 2.0f * texel}};
    push(cmd, *pipelines_, &down, sizeof down);
    vkCmdDraw(cmd, 3, 1, 0, 0);
    vkCmdEndRenderPass(cmd);
  }
}

void ScreenLight::copyReadback(const GpuContext::FrameSlot& slot) {
  VkCommandBuffer cmd = slot.cmd;
  // After the slot's last copy into its buffer.
  VkMemoryBarrier last{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  last.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  last.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &last, 0,
                       nullptr, 0, nullptr);
  imageBarrier(cmd, chain_.image, kReadbackLevel, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
               VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
               VK_ACCESS_TRANSFER_READ_BIT);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, kReadbackLevel, 0, 1};
  copy.imageExtent = {kReadbackSize, kReadbackSize, 1};
  vkCmdCopyImageToBuffer(cmd, chain_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                         copies_[slot.index].buffer, 1, &copy);
  imageBarrier(cmd, chain_.image, kReadbackLevel, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
               VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
               VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
  VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0,
                       nullptr, 0, nullptr);
  copy_[slot.index] = Copy::Recording;
}

void ScreenLight::drawMaps(VkCommandBuffer cmd, const Screen& screen,
                           const Vec3* eyes, int eyeCount) {
  lit_ = captures_ > 0 && (state_ == State::Starting || state_ == State::Ready) && eyeCount > 0;
  if (!lit_) return;
  LightPush p{};
  for (int i = 0; i <= screen.sections; ++i) {
    setFloat3(p.top[i], screen.top[i]);
    setFloat3(p.bottom[i], screen.bottom[i]);
  }
  p.mode[1] = screen.sections;
  // SteamVR's diffuse map: kDiffuseSpan metres around the middle of the
  // screen's top edge, of which the part centred on the floor's origin.
  const double texel = kDiffuseSpan / kWholeDiffuse;
  const Vec3 middle = (screen.top[0] + screen.top[screen.sections]) * 0.5f;
  const double startX = middle.x - 0.5 * kDiffuseSpan, startZ = middle.z - 0.5 * kDiffuseSpan;
  const double firstX = std::floor(-startX / texel) - kDiffuseMiddle;
  const double firstZ = std::floor(-startZ / texel) - kDiffuseMiddle;
  corner_[0] = static_cast<float>(startX + firstX * texel);
  corner_[1] = static_cast<float>(startZ + firstZ * texel);
  p.corner[0] = corner_[0];
  p.corner[1] = corner_[1];
  p.corner[2] = static_cast<float>(firstX);
  p.corner[3] = static_cast<float>(firstZ);
  // What the diffuse map is made from: the screen, the floor and the
  // picture; not the eye, which it doesn't depend on.
  std::vector<uint8_t> from(sizeof p + sizeof captures_);
  std::memcpy(from.data(), &p, sizeof p);
  std::memcpy(from.data() + sizeof p, &captures_, sizeof captures_);

  // The pass keeps what is outside its area: the diffuse map when it stands.
  const bool diffuse = from != diffuseMadeFrom_;
  const VkRect2D area = diffuse ? VkRect2D{{0, 0}, {kAtlasWidth, kAtlasHeight}}
                                : VkRect2D{{static_cast<int32_t>(kDiffuseSize), 0},
                                           {kSpecularSize, 2 * kSpecularSize}};
  beginPass(cmd, mapPass_, atlasTarget_, area, false);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lightPipeline_);
  pipelines_->bindTextures(cmd, &picture_, Pipelines::kSky, &tables_);
  if (diffuse) {
    diffuseMadeFrom_ = std::move(from);
    setFloat3(p.eye, eyes[0]);
    viewport(cmd, {{0, 0}, {kDiffuseSize, kDiffuseSize}});
    push(cmd, *pipelines_, &p, sizeof p);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  p.mode[0] = 1;
  for (int i = 0; i < eyeCount && i < 2; ++i) {
    setFloat3(p.eye, eyes[i]);
    p.mode[2] = static_cast<int32_t>(kDiffuseSize);
    p.mode[3] = static_cast<int32_t>(kSpecularSize * i);
    viewport(cmd, {{p.mode[2], p.mode[3]}, {kSpecularSize, kSpecularSize}});
    push(cmd, *pipelines_, &p, sizeof p);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  vkCmdEndRenderPass(cmd);
}

void ScreenLight::off() {
  lit_ = false;
  look_.clear();
  diffuseMadeFrom_.clear();
}

void ScreenLight::submitted(uint64_t value) {
  if (state_ == State::Starting) {
    state_ = State::Ready;
    gpu_->retire(tablesStaging_);
  }
  for (int i = 0; i < GpuContext::kFramesInFlight; ++i)
    if (copy_[i] == Copy::Recording) {
      copy_[i] = Copy::Pending;
      copied_[i] = value;
    }
}

void ScreenLight::abandoned() {
  if (state_ == State::Starting) state_ = State::Made;
  for (Copy& c : copy_)
    if (c == Copy::Recording) c = Copy::None;
  // Nothing recorded this frame was done: made again in the next one.
  look_.clear();
  diffuseMadeFrom_.clear();
}
