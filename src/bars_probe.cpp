// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "bars_probe.h"

#include "direct_video.h"
#include "offscreen_pass.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/bars_probe.frag.h"
#include "shaders/bars_probe_tp10.frag.h"
#include "shaders/bars_probe_ycbcr.frag.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R8_UNORM;
constexpr int kSlotBytes = BarsStrips::kMost * BarsStrips::kTaps;

// bars_probe.frag's push constants.
struct Push {
  float yuvRange[4];
  float area[4];
  float seed[2];
};
static_assert(sizeof(Push) <= 128, "the push constants Vulkan guarantees");

const char* kVertex = R"(#version 330 core
void main() {
  vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2) * 2.0 - 1.0;
  gl_Position = vec4(p, 0.0, 1.0);
}
)";

// As bars_probe.frag, from the image mpv drew: its display values (sRGB
// encoded by mpv, decoded by the sampler, encoded again here), their luma.
const char* kFragment = R"(#version 330 core
uniform sampler2D uTex;
uniform vec4 uArea;
uniform vec2 uSeed;
out vec4 fragColor;
void main() {
  float i = floor(gl_FragCoord.x);
  vec2 at = uArea.xy + fract(uSeed + i * vec2(0.7548776662466927, 0.5698402909980532)) * uArea.zw;
  vec3 c = clamp(textureLod(uTex, at, 0.0).rgb, 0.0, 1.0);
  vec3 e = mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));
  fragColor = vec4(dot(e, vec3(0.2126, 0.7152, 0.0722)));
}
)";

}  // namespace

BarsProbe::~BarsProbe() {
  destroyGl();
  if (vulkan_ == Made::Not) return;
  VkDevice d = gpu_.device();
  VkRenderPass pass = pass_;
  VkFramebuffer framebuffer = framebuffer_;
  gpu_.retire([d, pass, framebuffer] {
    if (framebuffer) vkDestroyFramebuffer(d, framebuffer, nullptr);
    if (pass) vkDestroyRenderPass(d, pass, nullptr);
  });
  gpu_.retire(image_);
  gpu_.retire(buffer_);
}

void BarsProbe::destroyGl() {
  for (Slot& s : slots_)
    if (s.fence) {
      glDeleteSync(s.fence);
      s.fence = nullptr;
    }
  if (gl_ == Made::Not) return;
  glDeleteBuffers(kSlots, pbo_);
  if (fbo_) glDeleteFramebuffers(1, &fbo_);
  if (target_) glDeleteTextures(1, &target_);
  if (vao_) glDeleteVertexArrays(1, &vao_);
  if (sampler_) glDeleteSamplers(1, &sampler_);
  if (program_) glDeleteProgram(program_);
}

bool BarsProbe::makeVulkan() {
  if (vulkan_ != Made::Not) return vulkan_ == Made::Ready;
  vulkan_ = Made::Failed;
  if (!direct_ || !direct_->available()) return false;
  const uint32_t w = BarsStrips::kTaps, h = BarsStrips::kMost;
  // Each look waits for the last one's copy before it draws, and its copy
  // reads what it drew.
  if (!gpu_.createImage(w, h, 1, kFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                        image_, "bars probe image") ||
      !createOffscreenPass(gpu_, kFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_ACCESS_TRANSFER_READ_BIT, pass_, "bars probe pass") ||
      !createOffscreenFramebuffer(gpu_, pass_, image_.view, w, h, framebuffer_, "bars probe framebuffer"))
    return false;
  DirectPipelines::Builds builds;
  builds.planes = {kSpirv_bars_probe_frag, sizeof(kSpirv_bars_probe_frag)};
  builds.tp10 = {kSpirv_bars_probe_tp10_frag, sizeof(kSpirv_bars_probe_tp10_frag)};
  builds.ycbcr = {kSpirv_bars_probe_ycbcr_frag, sizeof(kSpirv_bars_probe_ycbcr_frag)};
  DirectPipelines::Missing missing;
  if (!pipelines_.init(gpu_, *direct_, pass_, sizeof(Push), VK_COLOR_COMPONENT_R_BIT, builds,
                       "bars probe layout", "bars probe pipeline", missing) ||
      !gpu_.createBuffer(kSlots * kSlotBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, buffer_,
                         "bars probe buffer"))
    return false;
  if (missing.tp10 || missing.q08c) std::printf("Bars: not followed on some decoded frames\n");
  vulkan_ = Made::Ready;
  return true;
}

bool BarsProbe::makeGl() {
  if (gl_ != Made::Not) return gl_ == Made::Ready;
  gl_ = Made::Failed;
  program_ = compileProgram(kVertex, kFragment);
  if (!program_) return false;
  uTex_ = glGetUniformLocation(program_, "uTex");
  uArea_ = glGetUniformLocation(program_, "uArea");
  uSeed_ = glGetUniformLocation(program_, "uSeed");
  glGenVertexArrays(1, &vao_);
  // One texel of the full-size level: its mipmaps may be out of date.
  glGenSamplers(1, &sampler_);
  glSamplerParameteri(sampler_, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glSamplerParameteri(sampler_, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glSamplerParameteri(sampler_, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glGenTextures(1, &target_);
  glBindTexture(GL_TEXTURE_2D, target_);
  glTexStorage2D(GL_TEXTURE_2D, 1, GL_R8, BarsStrips::kTaps, BarsStrips::kMost);
  glBindTexture(GL_TEXTURE_2D, 0);
  glGenFramebuffers(1, &fbo_);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, target_, 0);
  const bool complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  if (!complete) return false;
  glGenBuffers(kSlots, pbo_);
  for (GLuint pbo : pbo_) {
    glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo);
    glBufferData(GL_PIXEL_PACK_BUFFER, kSlotBytes, nullptr, GL_STREAM_READ);
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  gl_ = Made::Ready;
  return true;
}

BarsProbe::Looked BarsProbe::look(const Look& look, DirectFrame* direct, GLuint texture) {
  if (look.strips.count == 0 || (!direct && !texture)) return Looked::Failed;
  int index = -1;
  for (int i = 0; i < kSlots && index < 0; ++i)
    if (slots_[i].stage == SlotStage::Free) index = i;
  if (index < 0) return Looked::NoSlot;
  Slot& slot = slots_[index];
  slot.asked = look;
  if (direct) {
    slot.asked.levels = decodedLevels();
    const Looked looked = makeVulkan() ? lookVulkan(slot, *direct, index) : Looked::Failed;
    if (looked != Looked::Submitted) return looked;
  } else if (!makeGl() || !lookGl(slot, texture, index)) {
    return Looked::Failed;
  }
  slot.stage = SlotStage::InFlight;
  ++inFlight_;
  slot.order = ++looks_;
  return Looked::Submitted;
}

BarsProbe::Looked BarsProbe::lookVulkan(Slot& slot, DirectFrame& frame, int index) {
  if (!pipelines_.usable(frame)) return Looked::Failed;
  if (!direct_->conversionDone(frame)) return Looked::NotYet;
  VkCommandBuffer cmd = gpu_.beginOneShot();
  if (!cmd) return Looked::Failed;
  direct_->pin(frame);
  const DirectVideo::Layouts before = direct_->recordBarriers(cmd, frame, true);
  const BarsStrips& strips = slot.asked.strips;
  const uint32_t rows = static_cast<uint32_t>(strips.count);
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass_;
  begin.framebuffer = framebuffer_;
  begin.renderArea = {{0, 0}, {BarsStrips::kTaps, rows}};
  vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const VkPipelineLayout layout = pipelines_.layout(frame);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.pipeline(frame));
  pipelines_.bind(cmd, frame);
  Push p{};
  std::copy_n(frame.color().neutralRange, 4, p.yuvRange);
  barsSeed(slot.asked.frame, p.seed);
  // A strip a row.
  for (uint32_t s = 0; s < rows; ++s) {
    const VkRect2D area{{0, static_cast<int32_t>(s)}, {BarsStrips::kTaps, 1}};
    const VkViewport viewport{0.0f, static_cast<float>(s), static_cast<float>(BarsStrips::kTaps), 1.0f, 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &area);
    std::copy_n(strips.strip[s].area, 4, p.area);
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
    vkCmdDraw(cmd, 3, 1, 0, 0);
  }
  vkCmdEndRenderPass(cmd);
  VkBufferImageCopy copy{};
  copy.bufferOffset = static_cast<VkDeviceSize>(index) * kSlotBytes;
  copy.bufferRowLength = BarsStrips::kTaps;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {BarsStrips::kTaps, rows, 1};
  vkCmdCopyImageToBuffer(cmd, image_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer_.buffer, 1, &copy);
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = buffer_.buffer;
  host.offset = copy.bufferOffset;
  host.size = kSlotBytes;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                       &host, 0, nullptr);
  direct_->recordBarriers(cmd, frame, false);
  slot.route = Route::Vulkan;
  // The frame's last submission gave its images back to the converter's
  // side first: the acquire above is ordered after that release.
  slot.value = gpu_.submitOneShot(cmd, {direct_->useWait(frame)});
  if (!slot.value) direct_->restoreLayouts(frame, before);  // its acquire never ran
  direct_->unpin(frame, slot.value);
  return slot.value ? Looked::Submitted : Looked::Failed;
}

bool BarsProbe::lookGl(Slot& slot, GLuint texture, int index) {
  const BarsStrips& strips = slot.asked.strips;
  glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
  glDisable(GL_FRAMEBUFFER_SRGB);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_SCISSOR_TEST);
  glUseProgram(program_);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, texture);
  glBindSampler(0, sampler_);
  glBindVertexArray(vao_);
  glUniform1i(uTex_, 0);
  float seed[2];
  barsSeed(slot.asked.frame, seed);
  glUniform2f(uSeed_, seed[0], seed[1]);
  for (int s = 0; s < strips.count; ++s) {
    glViewport(0, s, BarsStrips::kTaps, 1);
    glUniform4fv(uArea_, 1, strips.strip[s].area);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  glBindVertexArray(0);
  glBindSampler(0, 0);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_[index]);
  glPixelStorei(GL_PACK_ALIGNMENT, 1);
  glReadBuffer(GL_COLOR_ATTACHMENT0);
  glReadPixels(0, 0, BarsStrips::kTaps, strips.count, GL_RED, GL_UNSIGNED_BYTE, nullptr);
  glPixelStorei(GL_PACK_ALIGNMENT, 4);
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  slot.route = Route::Gl;
  slot.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);  // flushed with the frame
  return slot.fence != nullptr;
}

const uint8_t* BarsProbe::taps(Slot& slot, int index, bool& failed) {
  failed = false;
  if (slot.route == Route::Vulkan) {
    if (gpu_.completed() < slot.value) return nullptr;
    if (!buffer_.coherent) {
      VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
      range.memory = buffer_.memory;
      range.size = VK_WHOLE_SIZE;
      failed = vkInvalidateMappedMemoryRanges(gpu_.device(), 1, &range) != VK_SUCCESS;
    }
    return failed ? nullptr : static_cast<const uint8_t*>(buffer_.mapped) + index * kSlotBytes;
  }
  const GLenum state = glClientWaitSync(slot.fence, 0, 0);
  if (state == GL_TIMEOUT_EXPIRED) return nullptr;
  glDeleteSync(slot.fence);
  slot.fence = nullptr;
  failed = state == GL_WAIT_FAILED;
  if (failed) return nullptr;
  const size_t bytes = static_cast<size_t>(slot.asked.strips.count) * BarsStrips::kTaps;
  glBindBuffer(GL_PIXEL_PACK_BUFFER, pbo_[index]);
  const void* data = glMapBufferRange(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(bytes), GL_MAP_READ_BIT);
  bool read = data != nullptr;
  if (data) {
    std::memcpy(glTaps_, data, bytes);
    read = glUnmapBuffer(GL_PIXEL_PACK_BUFFER) == GL_TRUE;  // false: the data was lost
  }
  glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
  failed = !read;
  return read ? glTaps_ : nullptr;
}

bool BarsProbe::take(Answer& answer) {
  int index = -1;
  for (int i = 0; i < kSlots; ++i)
    if (slots_[i].stage == SlotStage::InFlight && (index < 0 || slots_[i].order < slots_[index].order))
      index = i;
  if (index < 0) return false;
  Slot& slot = slots_[index];
  bool failed = false;
  const uint8_t* values = taps(slot, index, failed);
  if (!values && !failed) return false;
  answer = Answer{};
  answer.asked = slot.asked;
  answer.failed = failed;
  answer.look = failed ? BarsLook::Faint : barsLook(slot.asked.strips, values, slot.asked.levels);
  slot.stage = SlotStage::Free;
  --inFlight_;
  return true;
}

