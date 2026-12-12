#include "eye_targets.h"

#include "xr_context.h"

#include <algorithm>

namespace {

constexpr VkFormat kDepth = VK_FORMAT_D16_UNORM;

}  // namespace

EyeTargets::~EyeTargets() {
  if (!gpu_) return;
  retireFramebuffers();
  gpu_->retire(depth_);
  VkDevice d = gpu_->device();
  const VkRenderPass passes[] = {sets_[0].main, sets_[0].plain, sets_[1].main, sets_[1].plain, surround_};
  gpu_->retire([d, passes] {
    for (VkRenderPass pass : passes)
      if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
}

VkFormat EyeTargets::format() const { return xr_->eyeFormat(); }

void EyeTargets::retireFramebuffers() {
  std::vector<VkFramebuffer> framebuffers;
  for (Set& set : sets_) {
    for (auto* images : {set.framebuffers, set.plainFramebuffers}) {
      for (int eye = 0; eye < 2; ++eye) {
        framebuffers.insert(framebuffers.end(), images[eye].begin(), images[eye].end());
        images[eye].clear();
      }
    }
  }
  VkDevice d = gpu_->device();
  gpu_->retire([d, framebuffers] {
    for (VkFramebuffer f : framebuffers) vkDestroyFramebuffer(d, f, nullptr);
  });
  depthState_ = Depth::Unused;
}

VkRenderPass EyeTargets::createPass(GpuContext& gpu, VkFormat format, bool density, Background background) {
  const bool depth = background == Background::Mesh;
  VkAttachmentDescription2 attachments[3] = {{VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2},
                                             {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2},
                                             {VK_STRUCTURE_TYPE_ATTACHMENT_DESCRIPTION_2}};
  VkAttachmentDescription2& color = attachments[0];
  color.format = format;
  color.samples = VK_SAMPLE_COUNT_1_BIT;
  color.loadOp = background == Background::Surround ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                                                    : VK_ATTACHMENT_LOAD_OP_CLEAR;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  color.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  color.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  color.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  // What OpenXR expects the image in when it is released.
  color.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  // Foveated: the density map, only read (by the GPU's density processing,
  // never by shaders).
  const uint32_t mapIndex = depth ? 2 : 1;
  VkAttachmentDescription2& map = attachments[mapIndex];
  map.format = VK_FORMAT_R8G8_UNORM;
  map.samples = VK_SAMPLE_COUNT_1_BIT;
  map.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  map.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  map.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  map.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  map.initialLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;
  map.finalLayout = VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT;

  VkAttachmentReference2 colorRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
  colorRef.attachment = 0;
  colorRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  colorRef.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  VkSubpassDescription2 subpass{VK_STRUCTURE_TYPE_SUBPASS_DESCRIPTION_2};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &colorRef;
  VkAttachmentReference2 depthRef{VK_STRUCTURE_TYPE_ATTACHMENT_REFERENCE_2};
  if (depth) {
    attachments[1] = color;
    attachments[1].format = kDepth;
    attachments[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depthRef.attachment = 1;
    depthRef.layout = attachments[1].finalLayout;
    depthRef.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    subpass.pDepthStencilAttachment = &depthRef;
  }

  // In: colour writes wait for the runtime's last use of the image (its
  // semaphore wait on the queue covers it at this stage). Out: the writes
  // are made available for the compositor's copy after release.
  VkSubpassDependency2 deps[2] = {{VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2},
                                  {VK_STRUCTURE_TYPE_SUBPASS_DEPENDENCY_2}};
  deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  deps[0].dstSubpass = 0;
  deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[0].srcAccessMask = 0;
  deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
  if (density) {
    deps[0].dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_DENSITY_PROCESS_BIT_EXT;
    deps[0].dstAccessMask |= VK_ACCESS_FRAGMENT_DENSITY_MAP_READ_BIT_EXT;
  }
  if (depth) {
    // The previous eye (possibly the previous frame) used the same image.
    const VkPipelineStageFlags tests =
        VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    deps[0].srcStageMask |= tests;
    deps[0].dstStageMask |= tests;
    deps[0].srcAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    deps[0].dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                             VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  }
  deps[1].srcSubpass = 0;
  deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
  deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  deps[1].dstAccessMask = 0;

  VkRenderPassFragmentDensityMapCreateInfoEXT densityInfo{
      VK_STRUCTURE_TYPE_RENDER_PASS_FRAGMENT_DENSITY_MAP_CREATE_INFO_EXT};
  densityInfo.fragmentDensityMapAttachment = {mapIndex, VK_IMAGE_LAYOUT_FRAGMENT_DENSITY_MAP_OPTIMAL_EXT};
  VkRenderPassCreateInfo2 info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO_2};
  if (density) info.pNext = &densityInfo;
  info.attachmentCount = mapIndex + density;
  info.pAttachments = attachments;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  info.dependencyCount = 2;
  info.pDependencies = deps;
  VkRenderPass pass = VK_NULL_HANDLE;
  return gpu.check(vkCreateRenderPass2(gpu.device(), &info, nullptr, &pass), "eye render pass")
             ? pass : VK_NULL_HANDLE;
}

bool EyeTargets::init(GpuContext& gpu, const XrContext& xr) {
  gpu_ = &gpu;
  xr_ = &xr;
  foveated_ = xr.foveated();
  for (bool depth : {false, true}) {
    Set& set = sets_[depth];
    const Background background = depth ? Background::Mesh : Background::Clear;
    set.main = createPass(gpu, xr.eyeFormat(), foveated_, background);
    if (!set.main) return false;
    if (foveated_) {
      set.plain = createPass(gpu, xr.eyeFormat(), false, background);
      if (!set.plain) return false;
    }
  }
  // Only loadOp differs, so the same framebuffers and pipelines work.
  if (foveated_) surround_ = createPass(gpu, xr.eyeFormat(), true, Background::Surround);
  return makeFramebuffers(false);
}

bool EyeTargets::prepareDepth() {
  if (depthState_ != Depth::Unused) return depthState_ == Depth::Ready;
  depthState_ = Depth::Failed;
  int width = 0, height = 0;
  for (int eye = 0; eye < xr_->eyeCount() && eye < 2; ++eye) {
    width = std::max(width, xr_->eyeWidth(eye));
    height = std::max(height, xr_->eyeHeight(eye));
  }
  // Every attachment in a pass with a moving density map needs the offset bit.
  const VkImageCreateFlags flags = foveated_ ? VK_IMAGE_CREATE_FRAGMENT_DENSITY_MAP_OFFSET_BIT_QCOM : 0;
  const VkImageUsageFlags usage =
      VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
  if (depth_.width != uint32_t(width) || depth_.height != uint32_t(height)) {
    gpu_->retire(depth_);
    if (!gpu_->createImage(width, height, 1, kDepth, usage, depth_, "room depth", VK_SAMPLE_COUNT_1_BIT, flags))
      return false;
  }
  if (!makeFramebuffers(true)) return false;
  depthState_ = Depth::Ready;
  return true;
}

// At the size in use, not the images' (a rectangle at their origin): Turnip
// bins a pass by its framebuffer's size, so the bins are those of an image of
// that size (docs/vulkan-renderer.md, 5.5).
bool EyeTargets::makeFramebuffers(bool depth) {
  const XrContext& xr = *xr_;
  version_ = xr.eyeTargetsVersion();
  auto make = [&](VkRenderPass pass, bool density, std::vector<VkFramebuffer>* out) {
    for (int eye = 0; eye < xr.eyeCount() && eye < 2; ++eye) {
      const std::vector<VkImageView>& views = xr.eyeViews(eye);
      if (density && xr.densityMapViews(eye).size() < views.size()) continue;  // no maps (yet)
      for (size_t i = 0; i < views.size(); ++i) {
        VkImageView attachments[3] = {views[i]};
        uint32_t count = 1;
        if (depth) attachments[count++] = depth_.view;
        if (density) attachments[count++] = xr.densityMapViews(eye)[i];
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = pass;
        fb.attachmentCount = count;
        fb.pAttachments = attachments;
        fb.width = static_cast<uint32_t>(xr.eyeWidth(eye));
        fb.height = static_cast<uint32_t>(xr.eyeHeight(eye));
        fb.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        if (!gpu_->check(vkCreateFramebuffer(gpu_->device(), &fb, nullptr, &framebuffer),
                         "eye framebuffer"))
          return false;
        out[eye].push_back(framebuffer);
      }
    }
    return true;
  };
  Set& set = sets_[depth];
  return make(set.main, foveated_, set.framebuffers) &&
         (!set.plain || make(set.plain, false, set.plainFramebuffers));
}

bool EyeTargets::update(bool depth) {
  if (version_ != xr_->eyeTargetsVersion()) {
    retireFramebuffers();
    if (!makeFramebuffers(false)) return false;
  }
  if (depth) prepareDepth();  // fall back to colour only on allocation failure
  return true;
}

EyePass EyeTargets::beginEye(VkCommandBuffer cmd, int eye, const EyeImage& image,
                             const VkClearColorValue& clear, Background background) {
  const bool depth = background == Background::Mesh && depthState_ == Depth::Ready;
  const Set& set = sets_[depth];
  const bool plain = set.plain && !image.densityMap;
  VkClearValue values[2]{};
  values[0].color = clear;
  values[1].depthStencil.depth = 1.0f;
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = plain ? set.plain : set.main;
  if (!plain && background == Background::Surround && surround_) begin.renderPass = surround_;
  begin.framebuffer = (plain ? set.plainFramebuffers : set.framebuffers)[eye][image.index];
  begin.renderArea = image.area;
  begin.clearValueCount = depth ? 2 : 1;
  begin.pClearValues = values;
  VkSubpassBeginInfo subpass{VK_STRUCTURE_TYPE_SUBPASS_BEGIN_INFO};
  subpass.contents = VK_SUBPASS_CONTENTS_INLINE;
  vkCmdBeginRenderPass2(cmd, &begin, &subpass);

  VkViewport viewport{};
  viewport.x = static_cast<float>(image.area.offset.x);
  viewport.y = static_cast<float>(image.area.offset.y);
  viewport.width = static_cast<float>(image.area.extent.width);
  viewport.height = static_cast<float>(image.area.extent.height);
  viewport.minDepth = 0.0f;
  viewport.maxDepth = 1.0f;
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &image.area);
  return {!image.densityMap, depth};
}

void EyeTargets::endEye(VkCommandBuffer cmd, const EyeImage& image) {
  VkSubpassEndInfo end{VK_STRUCTURE_TYPE_SUBPASS_END_INFO};
  // The density map's offset applies to the whole pass, given at its end.
  VkSubpassFragmentDensityMapOffsetEndInfoQCOM offset{
      VK_STRUCTURE_TYPE_SUBPASS_FRAGMENT_DENSITY_MAP_OFFSET_END_INFO_QCOM};
  if (foveated_ && image.densityMap) {
    offset.fragmentDensityOffsetCount = 1;
    offset.pFragmentDensityOffsets = &image.densityOffset;
    end.pNext = &offset;
  }
  vkCmdEndRenderPass2(cmd, &end);
}
