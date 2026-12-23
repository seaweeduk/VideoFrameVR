// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "controller_pass.h"

#include "controller_bounds.h"
#include "pipelines.h"
#include "scene_geometry.h"
#include "xr_context.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/controller.frag.h"
#include "shaders/controller.vert.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace {

constexpr VkFormat kColorFormat = VK_FORMAT_R8G8B8A8_SRGB;
constexpr VkFormat kDepthFormat = VK_FORMAT_D16_UNORM;
constexpr VkSampleCountFlagBits kSamples = VK_SAMPLE_COUNT_4_BIT;
// Clear pixels around every cell: a cell scaled up is filtered at its edges.
constexpr uint32_t kGutter = 1;
// Room for every cell at its largest: two eyes across, two controllers down.
constexpr uint32_t kSize = 2 * (ControllerPass::kCell + 2 * kGutter);
// What of a controller is nearer the eye than this is not drawn.
constexpr float kNearest = 0.02f;  // meters ahead of it

// shaders/controller.glsl, ControllerDraw.
struct ControllerPush {
  float model[3][4];  // rows
  float baseColor[4];
  float material[4];  // roughness, metalness, the cell's near and far planes
  float lightCentre[4];  // w: half its width
  float lightRight[4];   // w: half its height
  float lightUp[4];
  float mode[4];         // x: textured, yzw: panel radiance
};
static_assert(sizeof(ControllerPush) == 144 && offsetof(ControllerPush, mode) == 128,
              "ControllerPush must match shaders/controller.glsl");
static_assert(kDrawPushOffset + sizeof(ControllerPush) <= kPushConstantBytes, "push constants");

void set(float* out, Vec3 v, float w) {
  out[0] = v.x;
  out[1] = v.y;
  out[2] = v.z;
  out[3] = w;
}

}  // namespace

ControllerPass::~ControllerPass() {
  if (!gpu_) return;
  VkDevice d = gpu_->device();
  const VkRenderPass pass = pass_;
  const VkFramebuffer framebuffer = framebuffer_;
  const VkPipeline pipelines[2] = {pipeline_[0], pipeline_[1]};
  gpu_->retire([d, pass, framebuffer, pipelines] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    if (framebuffer) vkDestroyFramebuffer(d, framebuffer, nullptr);
    if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
  for (GpuImage* image : {&samples_, &depth_, &image_}) gpu_->retire(*image);
  for (const std::unique_ptr<Asset>& asset : assets_) {
    gpu_->retire(asset->mesh);
    for (GpuImage& image : asset->images) gpu_->retire(image);
  }
}

bool ControllerPass::init(GpuContext& gpu, const Pipelines& pipelines) {
  gpu_ = &gpu;
  pipelines_ = &pipelines;
  return createPass() && createPipelines();
}

bool ControllerPass::createPass() {
  // All of it is drawn anew whenever it is used: nothing is loaded, only
  // the resolved image is kept. Earlier frames' eye passes may still read
  // that image; this frame's read what the pass leaves.
  VkAttachmentDescription attachments[3] = {};
  attachments[0].format = kColorFormat;
  attachments[0].samples = kSamples;
  attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachments[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
  attachments[1].format = kDepthFormat;
  attachments[1].samples = kSamples;
  attachments[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  attachments[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
  attachments[2].format = kColorFormat;
  attachments[2].samples = VK_SAMPLE_COUNT_1_BIT;
  attachments[2].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  attachments[2].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  for (VkAttachmentDescription& a : attachments) {
    a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  }
  attachments[2].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  const VkAttachmentReference depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
  const VkAttachmentReference resolve{2, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkSubpassDescription subpass{};
  subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  subpass.colorAttachmentCount = 1;
  subpass.pColorAttachments = &color;
  subpass.pResolveAttachments = &resolve;
  subpass.pDepthStencilAttachment = &depth;
  const VkPipelineStageFlags drawn = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                     VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                     VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
  VkSubpassDependency dependencies[2] = {};
  dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
  dependencies[0].dstSubpass = 0;
  dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | drawn;
  dependencies[0].dstStageMask = drawn;
  // The pass's own writes of the frame before, to the samples and the depth.
  dependencies[0].srcAccessMask =
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  dependencies[0].dstAccessMask =
      VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
  dependencies[1].srcSubpass = 0;
  dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
  dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
  dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
  dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
  info.attachmentCount = 3;
  info.pAttachments = attachments;
  info.subpassCount = 1;
  info.pSubpasses = &subpass;
  info.dependencyCount = 2;
  info.pDependencies = dependencies;
  return gpu_->check(vkCreateRenderPass(gpu_->device(), &info, nullptr, &pass_), "controller pass");
}

bool ControllerPass::createPipelines() {
  VkDevice d = gpu_->device();
  VkShaderModule modules[2] = {};
  const uint32_t* const code[2] = {kSpirv_controller_vert, kSpirv_controller_frag};
  const size_t bytes[2] = {sizeof(kSpirv_controller_vert), sizeof(kSpirv_controller_frag)};
  bool ok = true;
  for (int i = 0; i < 2 && ok; ++i) {
    VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    info.codeSize = bytes[i];
    info.pCode = code[i];
    ok = gpu_->check(vkCreateShaderModule(d, &info, nullptr, &modules[i]), "controller shader");
  }
  VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                               {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = modules[0];
  stages[0].pName = "main";
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = modules[1];
  stages[1].pName = "main";
  using Vertex = ControllerModel::Vertex;
  const VkVertexInputBindingDescription binding{0, sizeof(Vertex), VK_VERTEX_INPUT_RATE_VERTEX};
  const VkVertexInputAttributeDescription attributes[3] = {
      {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, position)},
      {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Vertex, normal)},
      {2, 0, VK_FORMAT_R32G32_SFLOAT, offsetof(Vertex, uv)}};
  VkPipelineVertexInputStateCreateInfo vertexInput{
      VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
  vertexInput.vertexBindingDescriptionCount = 1;
  vertexInput.pVertexBindingDescriptions = &binding;
  vertexInput.vertexAttributeDescriptionCount = 3;
  vertexInput.pVertexAttributeDescriptions = attributes;
  VkPipelineInputAssemblyStateCreateInfo assembly{
      VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
  assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
  VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
  viewport.viewportCount = 1;
  viewport.scissorCount = 1;
  // glTF's front faces are counter-clockwise, and still are in the image:
  // eyeClip() draws it upright.
  VkPipelineRasterizationStateCreateInfo raster{
      VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
  raster.polygonMode = VK_POLYGON_MODE_FILL;
  raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  raster.lineWidth = 1.0f;
  VkPipelineMultisampleStateCreateInfo multisample{
      VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
  multisample.rasterizationSamples = kSamples;
  VkPipelineDepthStencilStateCreateInfo depth{
      VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
  depth.depthTestEnable = VK_TRUE;
  depth.depthWriteEnable = VK_TRUE;
  depth.depthCompareOp = VK_COMPARE_OP_LESS;
  VkPipelineColorBlendAttachmentState attachment{};
  attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
  VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
  blend.attachmentCount = 1;
  blend.pAttachments = &attachment;
  const VkDynamicState dynamic[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dynamicInfo{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
  dynamicInfo.dynamicStateCount = 2;
  dynamicInfo.pDynamicStates = dynamic;
  VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
  info.stageCount = 2;
  info.pStages = stages;
  info.pVertexInputState = &vertexInput;
  info.pInputAssemblyState = &assembly;
  info.pViewportState = &viewport;
  info.pRasterizationState = &raster;
  info.pMultisampleState = &multisample;
  info.pDepthStencilState = &depth;
  info.pColorBlendState = &blend;
  info.pDynamicState = &dynamicInfo;
  info.layout = pipelines_->layout();
  info.renderPass = pass_;
  const VkCullModeFlags cull[2] = {VK_CULL_MODE_BACK_BIT, VK_CULL_MODE_NONE};
  for (int i = 0; i < 2 && ok; ++i) {
    raster.cullMode = cull[i];
    ok = gpu_->check(vkCreateGraphicsPipelines(d, gpu_->pipelineCache(), 1, &info, nullptr, &pipeline_[i]),
                     "controller pipeline");
  }
  for (VkShaderModule m : modules)
    if (m) vkDestroyShaderModule(d, m, nullptr);
  return ok;
}

bool ControllerPass::createTargets() {
  targets_ = Targets::Failed;
  const VkImageUsageFlags transient = VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
  bool ok =
      gpu_->createImage(kSize, kSize, 1, kColorFormat, transient | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
                        samples_, "controller samples", kSamples) &&
      gpu_->createImage(kSize, kSize, 1, kDepthFormat,
                        transient | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depth_,
                        "controller depth", kSamples) &&
      gpu_->createImage(kSize, kSize, 1, kColorFormat,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, image_,
                        "controller image");
  if (ok) {
    const VkImageView views[3] = {samples_.view, depth_.view, image_.view};
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass = pass_;
    info.attachmentCount = 3;
    info.pAttachments = views;
    info.width = kSize;
    info.height = kSize;
    info.layers = 1;
    ok = gpu_->check(vkCreateFramebuffer(gpu_->device(), &info, nullptr, &framebuffer_),
                     "controller framebuffer");
  }
  if (!ok) {
    // Not tried again: what was made goes back now, not at shutdown.
    for (GpuImage* image : {&samples_, &depth_, &image_}) gpu_->retire(*image);
    return false;
  }
  texture_.image = image_.image;
  texture_.view = image_.view;
  texture_.width = texture_.height = kSize;
  targets_ = Targets::Ready;
  return true;
}

const ControllerPass::Asset* ControllerPass::asset(VkCommandBuffer cmd,
                                                   const std::shared_ptr<const ControllerModel>& model) {
  for (const std::unique_ptr<Asset>& a : assets_)
    if (a->model == model) return a->drawable ? a.get() : nullptr;
  assets_.push_back(std::make_unique<Asset>());
  Asset& made = *assets_.back();
  made.model = model;
  made.drawable = upload(cmd, made);
  return made.drawable ? &made : nullptr;
}

bool ControllerPass::upload(VkCommandBuffer cmd, Asset& asset) {
  const ControllerModel& model = *asset.model;
  const VkDeviceSize vertexBytes = model.vertices.size() * sizeof(ControllerModel::Vertex);
  const VkDeviceSize meshBytes = vertexBytes + model.indices.size() * sizeof(uint32_t);
  const VkDeviceSize align = std::max<VkDeviceSize>(16, gpu_->caps().bufferCopyOffsetAlignment);
  std::vector<VkDeviceSize> offsets;
  VkDeviceSize total = meshBytes;
  for (const ControllerModel::Image& image : model.textures) {
    total = (total + align - 1) / align * align;
    offsets.push_back(total);
    total += image.pixels.size() * sizeof(uint32_t);
  }
  GpuBuffer staging;
  bool ok = gpu_->createBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging,
                               "controller model staging") &&
            gpu_->createBuffer(meshBytes,
                               VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                   VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                               false, asset.mesh, "controller model");
  asset.images.resize(model.textures.size());
  for (size_t i = 0; i < asset.images.size() && ok; ++i) {
    const ControllerModel::Image& image = model.textures[i];
    const uint32_t levels =
        static_cast<uint32_t>(std::floor(std::log2(std::max(image.width, image.height)))) + 1;
    ok = gpu_->createImage(image.width, image.height, levels, kColorFormat,
                           VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                               VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                           asset.images[i], "controller texture");
  }
  if (!ok) {
    if (staging.buffer) gpu_->destroyNow(staging);
    if (asset.mesh.buffer) gpu_->destroyNow(asset.mesh);
    for (GpuImage& image : asset.images)
      if (image.image) gpu_->destroyNow(image);
    asset.images.clear();
    return false;
  }
  uint8_t* bytes = static_cast<uint8_t*>(staging.mapped);
  std::memcpy(bytes, model.vertices.data(), vertexBytes);
  std::memcpy(bytes + vertexBytes, model.indices.data(), meshBytes - vertexBytes);
  for (size_t i = 0; i < offsets.size(); ++i)
    std::memcpy(bytes + offsets[i], model.textures[i].pixels.data(),
                model.textures[i].pixels.size() * sizeof(uint32_t));
  gpu_->flush(staging, 0, total);

  const VkBufferCopy meshCopy{0, 0, meshBytes};
  vkCmdCopyBuffer(cmd, staging.buffer, asset.mesh.buffer, 1, &meshCopy);
  VkBufferMemoryBarrier meshRead{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  meshRead.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  meshRead.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
  meshRead.srcQueueFamilyIndex = meshRead.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  meshRead.buffer = asset.mesh.buffer;
  meshRead.size = VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, 0, 0,
                       nullptr, 1, &meshRead, 0, nullptr);
  asset.indexOffset = vertexBytes;
  for (size_t i = 0; i < asset.images.size(); ++i) {
    const GpuImage& image = asset.images[i];
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image.image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &b);
    VkBufferImageCopy copy{};
    copy.bufferOffset = offsets[i];
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {image.width, image.height, 1};
    vkCmdCopyBufferToImage(cmd, staging.buffer, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                           &copy);
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                         nullptr, 0, nullptr, 1, &b);
    recordMipmaps(cmd, image.image, image.width, image.height, image.levels, 0);
    Texture texture;
    texture.image = image.image;
    texture.view = image.view;
    texture.width = image.width;
    texture.height = image.height;
    texture.levels = image.levels;
    asset.textures.push_back(texture);
  }
  gpu_->retire(staging);  // once this frame is done
  return true;
}

bool ControllerPass::place(Cell& cell, const ControllerItem& item, const EyeMatrices& eye,
                           const VkRect2D& area) const {
  const ControllerModel& model = *item.model;
  SeenBox seen;
  if (!seenBounds(item.pose, {model.low, model.high, model.centre, model.radius}, eye, kNearest, seen))
    return false;
  // Whole pixels of the eye's image around it, so that the cell is those
  // pixels as the eye pass would have drawn them.
  const float width = static_cast<float>(area.extent.width), height = static_cast<float>(area.extent.height);
  const float perX = width / (eye.tanRight - eye.tanLeft), perY = height / (eye.tanUp - eye.tanDown);
  const float x0 = std::clamp(std::floor((seen.left - eye.tanLeft) * perX), 0.0f, width);
  const float x1 = std::clamp(std::ceil((seen.right - eye.tanLeft) * perX), 0.0f, width);
  const float y0 = std::clamp(std::floor((eye.tanUp - seen.up) * perY), 0.0f, height);
  const float y1 = std::clamp(std::ceil((eye.tanUp - seen.down) * perY), 0.0f, height);
  if (x1 <= x0 || y1 <= y0) return false;
  cell.tangents[0] = eye.tanLeft + x0 / perX;
  cell.tangents[1] = eye.tanLeft + x1 / perX;
  cell.tangents[2] = eye.tanUp - y1 / perY;
  cell.tangents[3] = eye.tanUp - y0 / perY;
  // Larger than a cell, it is drawn smaller.
  const float scale = std::min(1.0f, kCell / std::max(x1 - x0, y1 - y0));
  cell.rect.extent = {std::clamp(static_cast<uint32_t>(std::lround((x1 - x0) * scale)), 1u, kCell),
                      std::clamp(static_cast<uint32_t>(std::lround((y1 - y0) * scale)), 1u, kCell)};
  cell.nearZ = seen.nearest;
  cell.farZ = seen.farthest;
  cell.distance = length(transformPoint(item.pose, model.centre) - eye.position);
  // The cell's part of the eye's view. The eye passes have no depth buffer,
  // so the quad only has to be between their clip planes: not at the
  // controller, which can be nearer than they begin.
  const float* t = cell.tangents;
  constexpr float depth = 1.0f;  // meters
  cell.quad.model = translation(eye.position) * rotation(eye.orientation) *
                    translation({(t[0] + t[1]) * 0.5f * depth, (t[2] + t[3]) * 0.5f * depth, -depth}) *
                    scaling((t[1] - t[0]) * depth, (t[3] - t[2]) * depth, 1.0f);
  cell.quad.opacity = item.opacity;
  return true;
}

void ControllerPass::putAt(Cell& cell, uint32_t x, uint32_t y) {
  cell.rect.offset = {static_cast<int32_t>(x), static_cast<int32_t>(y)};
  cell.quad.uv[0] = static_cast<float>(x) / kSize;
  cell.quad.uv[1] = static_cast<float>(x + cell.rect.extent.width) / kSize;
  cell.quad.uv[2] = static_cast<float>(y) / kSize;
  cell.quad.uv[3] = static_cast<float>(y + cell.rect.extent.height) / kSize;
}

void ControllerPass::record(VkCommandBuffer cmd, const EyeFrame& eyes, const EyeMatrices* matrices,
                            const ControllerItem* items, const ControllerLight& light) {
  for (auto& eye : cells_)
    for (Cell& cell : eye) cell.used = false;
  const auto drawn = [](const ControllerItem& item) { return item.model && item.opacity > 0; };
  if (!std::any_of(items, items + kControllers, drawn) || targets_ == Targets::Failed) return;
  if (targets_ == Targets::None && !createTargets()) return;
  const Asset* assets[kControllers] = {};
  // The cells close together, a row a controller, each with clear pixels
  // around it: the pass costs by the area it covers.
  uint32_t width = 0, height = 0;
  for (int k = 0; k < kControllers; ++k) {
    if (!drawn(items[k])) continue;
    assets[k] = asset(cmd, items[k].model);
    uint32_t x = 0, rowHeight = 0;
    for (int e = 0; e < eyes.count && assets[k]; ++e) {
      Cell& cell = cells_[e][k];
      cell.used = place(cell, items[k], matrices[e], eyes.eyes[e].area);
      if (!cell.used) continue;
      putAt(cell, x + kGutter, height + kGutter);
      x += cell.rect.extent.width + 2 * kGutter;
      rowHeight = std::max(rowHeight, cell.rect.extent.height + 2 * kGutter);
    }
    width = std::max(width, x);
    height += rowHeight;
  }
  if (width == 0) return;
  VkClearValue clear[3] = {};
  clear[1].depthStencil = {1.0f, 0};
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass_;
  begin.framebuffer = framebuffer_;
  begin.renderArea = {{0, 0}, {width, height}};
  begin.clearValueCount = 3;
  begin.pClearValues = clear;
  vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  for (int e = 0; e < eyes.count; ++e)
    for (int k = 0; k < kControllers; ++k)
      if (cells_[e][k].used) draw(cmd, cells_[e][k], items[k], *assets[k], matrices[e], e, light);
  vkCmdEndRenderPass(cmd);
}

void ControllerPass::draw(VkCommandBuffer cmd, const Cell& cell, const ControllerItem& item,
                          const Asset& asset, const EyeMatrices& eye, int eyeIndex,
                          const ControllerLight& light) {
  const VkPipelineLayout layout = pipelines_->layout();
  const VkShaderStageFlags stages = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  const VkViewport viewport{static_cast<float>(cell.rect.offset.x), static_cast<float>(cell.rect.offset.y),
                            static_cast<float>(cell.rect.extent.width),
                            static_cast<float>(cell.rect.extent.height), 0.0f, 1.0f};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &cell.rect);
  EyeData data = eyeData(eye, cell.rect, eyeIndex);
  set(data.area, light.picture[0].direction, 0);
  set(data.stereo, light.picture[1].direction, 0);
  set(data.viewer, light.picture[0].colour, 0);
  set(data.camera, light.picture[1].colour, 0);
  std::copy(std::begin(cell.tangents), std::end(cell.tangents), data.tangents);
  vkCmdPushConstants(cmd, layout, stages, 0, sizeof data, &data);
  const VkDeviceSize start = 0;
  vkCmdBindVertexBuffers(cmd, 0, 1, &asset.mesh.buffer, &start);
  vkCmdBindIndexBuffer(cmd, asset.mesh.buffer, asset.indexOffset, VK_INDEX_TYPE_UINT32);

  ControllerPush push{};
  set(push.lightCentre, light.centre, light.halfWidth);
  set(push.lightRight, light.right, light.halfHeight);
  set(push.lightUp, light.up, 0);
  push.mode[1] = light.colour.x;
  push.mode[2] = light.colour.y;
  push.mode[3] = light.colour.z;
  push.material[2] = cell.nearZ;
  push.material[3] = cell.farZ;
  VkPipeline bound = VK_NULL_HANDLE;
  const Texture* texture = nullptr;
  bool textureBound = false;
  for (const ControllerModel::Part& part : asset.model->parts) {
    if (!item.visible[part.node]) continue;
    const VkPipeline pipeline = pipeline_[part.doubleSided ? 1 : 0];
    if (pipeline != bound) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, bound = pipeline);
    const Texture* wanted = part.texture >= 0 ? &asset.textures[part.texture] : nullptr;
    if (!textureBound || wanted != texture) {
      pipelines_->bindTextures(cmd, texture = wanted, Pipelines::kVideoTrilinear);
      textureBound = true;
    }
    const Mat4 model = item.pose * item.nodes[part.node];
    for (int r = 0; r < 3; ++r)
      for (int c = 0; c < 4; ++c) push.model[r][c] = model.m[c * 4 + r];
    std::copy(std::begin(part.baseColor), std::end(part.baseColor), push.baseColor);
    push.material[0] = part.roughness;
    push.material[1] = part.metallic;
    push.mode[0] = wanted ? 1 : 0;
    vkCmdPushConstants(cmd, layout, stages, kDrawPushOffset, sizeof push, &push);
    vkCmdDrawIndexed(cmd, part.indexCount, 1, part.firstIndex, 0, 0);
  }
}

int ControllerPass::quads(int eye, Quad out[kControllers]) const {
  const Cell* used[kControllers];
  int count = 0;
  for (const Cell& cell : cells_[eye])
    if (cell.used) used[count++] = &cell;
  static_assert(kControllers == 2, "two cells an eye: one swap sorts them");
  if (count == 2 && used[0]->distance < used[1]->distance) std::swap(used[0], used[1]);
  for (int i = 0; i < count; ++i) out[i] = used[i]->quad;
  return count;
}
