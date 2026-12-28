// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "hdr_peak.h"

#include "direct_video.h"
#include "offscreen_pass.h"

#include <cstdint>
// The SPIR-V headers declare bare arrays: <cstdint> first.
#include "shaders/hdr_peak.frag.h"
#include "shaders/hdr_peak_reduce.frag.h"
#include "shaders/hdr_peak_tp10.frag.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace {

constexpr VkFormat kFormat = VK_FORMAT_R32G32_SFLOAT;
// The grid: kColumns x kRows pixels, each taking one texel (186,624 of a 4K
// frame's 8.3 million). One texel a pixel keeps the GPU busiest: the same
// samples take 40 % of the time 192 x 108 pixels taking 3 x 3 do.
constexpr uint32_t kColumns = 576, kRows = 324;
// The second pass's pixels, each the sum of an 18 x 18 block of the grid's
// (hdr_peak_reduce.frag's): fewer, larger blocks leave the GPU waiting on
// each pixel's reads.
constexpr uint32_t kReducedColumns = 32, kReducedRows = 18;
// hdr_peak_reduce.frag's kBlock, which it takes two pixels at a time.
constexpr uint32_t kBlock = 18;
static_assert(kColumns == kReducedColumns * kBlock && kRows == kReducedRows * kBlock && kBlock % 2 == 0,
              "hdr_peak_reduce.frag's blocks");
constexpr int kSlots = 3;  // measurements in flight at most
constexpr VkDeviceSize kSlotBytes = kReducedColumns * kReducedRows * 2 * sizeof(float);
// Measurements at most about this many a second: every frame up to 31 fps,
// every other frame up to 62, and so on.
constexpr double kMaxRate = 31.0;

// mpv's filter (vo_gpu's tone mapping defaults): its time constant in
// frames, and the change in the average, in dB, from which a scene
// cut starts to count (to fully at the second).
constexpr double kDecay = 20.0;
constexpr double kCutLow = 1.0, kCutHigh = 3.0;
// mpv's average light of SDR video, in reference whites: brighter scenes are
// scaled down to it.
constexpr double kSdrAverage = 0.25;

constexpr double kM1 = 2610.0 / 16384, kM2 = 2523.0 / 4096 * 128;
constexpr double kC1 = 3424.0 / 4096, kC2 = 2413.0 / 4096 * 32, kC3 = 2392.0 / 4096 * 32;
constexpr double kPqWhite = 10000.0 / 203.0;  // PQ's 10,000 cd/m² in reference whites

// hdr_peak.frag's push constants.
struct Push {
  float yuvRange[4];
  float yuvMatrix[4];
  float cells[2];
  float offset[2];
  int32_t hlg;  // HLG signals, not PQ
};

double smoothstep(double lo, double hi, double x) {
  const double t = std::clamp((x - lo) / (hi - lo), 0.0, 1.0);
  return t * t * (3.0 - 2.0 * t);
}

double seconds() {
  return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

}  // namespace

double pqSignal(double referenceWhites) {
  const double p = std::pow(std::clamp(referenceWhites / kPqWhite, 0.0, 1.0), kM1);
  return std::pow((kC1 + kC2 * p) / (1 + kC3 * p), kM2);
}

double pqLight(double signal) {
  const double p = std::pow(std::clamp(signal, 0.0, 1.0), 1 / kM2);
  return std::pow(std::max(p - kC1, 0.0) / (kC2 - kC3 * p), 1 / kM1) * kPqWhite;
}

void HdrScene::start(const Measured& m) {
  peak_ = windowPeak(m, true);
  average_ = m.average;
}

void HdrScene::take(const Measured& m, int frames) {
  const double dB = 10.0 / std::log(10.0);
  // Peaks from before the start of a cut no longer belong to the scene.
  const double peak = windowPeak(m, std::abs(std::log(m.average / average_)) > kCutLow / dB);
  const double decay = 1.0 - std::exp(-frames / kDecay);
  average_ += decay * (m.average - average_);
  peak_ += decay * (peak - peak_);
  const double cut =
      smoothstep(kCutLow / dB, kCutHigh / dB, std::abs(std::log(m.average / average_)));
  average_ += cut * (m.average - average_);
  peak_ += cut * (peak - peak_);
}

double HdrScene::windowPeak(const Measured& m, bool cut) {
  if (cut) recentCount_ = 0;
  recent_[recentNext_] = m.peak;
  recentNext_ = (recentNext_ + 1) % kWindow;
  recentCount_ = std::min(recentCount_ + 1, kWindow);
  double peak = m.peak;
  for (int i = 1; i < recentCount_; ++i)
    peak = std::max(peak, recent_[(recentNext_ - 1 - i + kWindow) % kWindow]);
  return peak;
}

// BT.2390's knee starts at ks times the peak's signal, ks = 1.5 x white's
// signal / the peak's - 0.5: at 1.5 x white's signal - 0.5 x the peak's.
// With the peak after the slope at most reference white, that is at or above
// the peak: no knee, light clips at the peak (HdrTone's negative knee).
HdrTone HdrScene::tone() const {
  const double peak = std::max(1.0, peak_), average = std::max(1e-3, average_);
  const double slope = std::min(1.0, kSdrAverage / average);
  const double peakSignal = pqSignal(peak * slope),
               kneeSignal = 1.5 * pqSignal(1.0) - 0.5 * peakSignal;
  const double knee = kneeSignal < peakSignal ? pqLight(kneeSignal) : -peak * slope;
  return {static_cast<float>(knee), static_cast<float>(slope)};
}

// After DirectVideo's frames are gone: none is unpinned.
HdrPeak::~HdrPeak() {
  if (!gpu_) return;
  VkDevice d = gpu_->device();
  std::vector<VkPipeline> pipelines{pipeline_, tp10Pipeline_, reducePipeline_};
  std::vector<VkPipelineLayout> layouts{layout_, tp10Layout_, reduceLayout_};
  std::vector<VkRenderPass> passes{pass_, reducePass_};
  std::vector<VkFramebuffer> framebuffers{framebuffer_, reduceFramebuffer_};
  VkSampler sampler = sampler_, gridSampler = gridSampler_;
  VkDescriptorSetLayout setLayout = setLayout_;
  gpu_->retire([d, pipelines, layouts, passes, sampler, gridSampler, setLayout, framebuffers] {
    for (VkPipeline p : pipelines)
      if (p) vkDestroyPipeline(d, p, nullptr);
    for (VkPipelineLayout l : layouts)
      if (l) vkDestroyPipelineLayout(d, l, nullptr);
    if (setLayout) vkDestroyDescriptorSetLayout(d, setLayout, nullptr);
    if (sampler) vkDestroySampler(d, sampler, nullptr);
    if (gridSampler) vkDestroySampler(d, gridSampler, nullptr);
    for (VkFramebuffer f : framebuffers)
      if (f) vkDestroyFramebuffer(d, f, nullptr);
    for (VkRenderPass p : passes)
      if (p) vkDestroyRenderPass(d, p, nullptr);
  });
  gpu_->retire(image_);
  gpu_->retire(reduced_);
  gpu_->retire(results_);
}

bool HdrPeak::init(GpuContext& gpu, DirectVideo& direct) {
  gpu_ = &gpu;
  direct_ = &direct;
  VkDevice d = gpu.device();
  // The grid's pixels go to the second pass, which reads them after this
  // pass and before the next measurement's overwrites them.
  if (!gpu.createImage(kColumns, kRows, 1, kFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, image_,
                       "HDR peak image") ||
      !createOffscreenPass(
          gpu, kFormat, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
          VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
          VK_ACCESS_SHADER_READ_BIT, pass_, "HDR peak pass") ||
      !createOffscreenFramebuffer(gpu, pass_, image_.view, kColumns, kRows, framebuffer_,
                                  "HDR peak framebuffer") ||
      !gpu.createBuffer(kSlots * kSlotBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, true, results_,
                        "HDR peak results"))
    return false;
  if (!direct_->createPlanesLayout(sampler_, setLayout_)) return false;
  const VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
  auto make = [&](VkDescriptorSetLayout set, const uint32_t* spirv, size_t bytes,
                  VkPipelineCreateFlags flags, VkPipelineLayout& layout, VkPipeline& pipeline) {
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 1;
    info.pSetLayouts = &set;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &push;
    if (!gpu.check(vkCreatePipelineLayout(d, &info, nullptr, &layout), "HDR peak layout"))
      return false;
    pipeline = fullscreenPipeline(gpu, layout, pass_, spirv, bytes, flags,
                                  VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT,
                                  "HDR peak pipeline");
    return pipeline != VK_NULL_HANDLE;
  };
  if (!make(setLayout_, kSpirv_hdr_peak_frag, sizeof(kSpirv_hdr_peak_frag), 0, layout_, pipeline_))
    return false;
  if (direct_->acceptsQ10c() &&
      !make(direct_->tp10SetLayout(), kSpirv_hdr_peak_tp10_frag, sizeof(kSpirv_hdr_peak_tp10_frag),
            VK_PIPELINE_CREATE_DESCRIPTOR_BUFFER_BIT_EXT, tp10Layout_, tp10Pipeline_))
    return false;
  return initReduce();
}

// The second pass reads the grid's pixels through binding 0 of the planes'
// set layout (push descriptors) and is read back with a copy.
bool HdrPeak::initReduce() {
  GpuContext& gpu = *gpu_;
  if (!gpu.createImage(kReducedColumns, kReducedRows, 1, kFormat,
                       VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                       reduced_, "HDR peak sums") ||
      !createOffscreenPass(gpu, kFormat, VK_IMAGE_LAYOUT_UNDEFINED,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT, reducePass_,
                           "HDR peak sums pass") ||
      !createOffscreenFramebuffer(gpu, reducePass_, reduced_.view, kReducedColumns, kReducedRows,
                                  reduceFramebuffer_, "HDR peak sums framebuffer"))
    return false;
  VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  sampler.magFilter = sampler.minFilter = VK_FILTER_NEAREST;
  sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  sampler.addressModeU = sampler.addressModeV = sampler.addressModeW =
      VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  if (!gpu.check(vkCreateSampler(gpu.device(), &sampler, nullptr, &gridSampler_), "HDR peak grid sampler"))
    return false;
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = 1;
  info.pSetLayouts = &setLayout_;
  if (!gpu.check(vkCreatePipelineLayout(gpu.device(), &info, nullptr, &reduceLayout_),
                 "HDR peak sums layout"))
    return false;
  reducePipeline_ = fullscreenPipeline(gpu, reduceLayout_, reducePass_, kSpirv_hdr_peak_reduce_frag,
                                       sizeof(kSpirv_hdr_peak_reduce_frag), 0,
                                       VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT,
                                       "HDR peak sums pipeline");
  return reducePipeline_ != VK_NULL_HANDLE;
}

void HdrPeak::setActive(bool active) {
  if (!reducePipeline_ || active == (state_ != State::Off)) return;
  if (!active) {
    dropQueued();
    state_ = State::Off;
    return;
  }
  state_ = State::Waiting;
  reset(true, lastSerial_);
}

void HdrPeak::reset(bool newVideo, uint64_t lastSerial) {
  if (state_ == State::Off) return;
  dropQueued();
  ++generation_;
  if (newVideo) scene_ = HdrScene{};
  lastSerial_ = lastSerial;  // a pending picture from before the seek may still be drawn
  lastMeasured_ = 0;
  state_ = State::Waiting;
}

HdrScene::Measured HdrPeak::read(int slot) const {
  const VkDeviceSize offset = slot * kSlotBytes;
  if (!results_.coherent) {
    VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
    range.memory = results_.memory;
    range.size = VK_WHOLE_SIZE;
    vkInvalidateMappedMemoryRanges(gpu_->device(), 1, &range);
  }
  const float* v =
      reinterpret_cast<const float*>(static_cast<const char*>(results_.mapped) + offset);
  double peak = 0.0, logs = 0.0;
  for (uint32_t i = 0; i < kReducedColumns * kReducedRows; ++i) {
    peak = std::max(peak, static_cast<double>(v[2 * i]));
    logs += v[2 * i + 1];
  }
  return {std::exp(logs / (kColumns * kRows)), peak};
}

void HdrPeak::measureFirst(DirectFrame& frame) {
  if (state_ != State::Waiting || lastMeasured_) return;
  measure(frame);
  submitMeasurement();
}

void HdrPeak::measure(DirectFrame& frame) {
  if (state_ == State::Off || frame.serial() <= lastSerial_) return;
  lastSerial_ = frame.serial();
  // The frame rate, from when frames are first drawn (a short gap: playing).
  const double now = seconds();
  if (lastSeen_ >= 0.0 && now - lastSeen_ < 0.2)
    frameInterval_ += 0.1 * (now - lastSeen_ - frameInterval_);
  lastSeen_ = now;
  const uint64_t stride = static_cast<uint64_t>(std::ceil(1.0 / (frameInterval_ * kMaxRate)));
  const uint64_t frames = lastMeasured_ ? frame.serial() - lastMeasured_ : 1;
  if (state_ == State::Tracking && !paused_ && frames < std::max<uint64_t>(stride, 1)) return;
  lastMeasured_ = frame.serial();
  dropQueued();
  direct_->pin(frame);
  queued_ = &frame;
  queuedFrames_ = static_cast<int>(std::min<uint64_t>(frames, 8));
}

void HdrPeak::dropQueued() {
  if (queued_) direct_->unpin(*queued_, 0);
  queued_ = nullptr;
}

uint64_t HdrPeak::update(const Input& input) {
  paused_ = input.paused;
  uint64_t retone = 0;
  if (inFlight_.empty()) return 0;
  const uint64_t completed = gpu_->completed();
  while (!inFlight_.empty() && inFlight_.front().value <= completed) {
    const InFlight done = inFlight_.front();
    inFlight_.erase(inFlight_.begin());
    if (state_ == State::Off || done.generation != generation_) continue;
    const HdrScene::Measured m = read(done.slot);
    if (state_ == State::Waiting) {
      scene_.start(m);
      retone = done.serial;
    } else {
      scene_.take(m, done.frames);
      if (input.paused) retone = done.serial;
    }
    state_ = State::Tracking;
  }
  return retone;
}

void HdrPeak::submitMeasurement() {
  if (!queued_ || static_cast<int>(inFlight_.size()) >= kSlots) return;
  // The first measurement can precede the eye passes and their conversion wait.
  if (state_ == State::Waiting && !direct_->conversionDone(*queued_)) return;
  DirectFrame& frame = *queued_;
  queued_ = nullptr;
  submit(frame);
}

void HdrPeak::submit(DirectFrame& frame) {
  int slot = 0;
  while (std::any_of(inFlight_.begin(), inFlight_.end(),
                     [&](const InFlight& f) { return f.slot == slot; }))
    ++slot;
  VkCommandBuffer cmd = gpu_->beginOneShot();
  if (!cmd) {
    direct_->unpin(frame, 0);
    return;
  }
  const auto before = direct_->recordBarriers(cmd, frame, true);
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = pass_;
  begin.framebuffer = framebuffer_;
  begin.renderArea = {{0, 0}, {kColumns, kRows}};
  vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const VkViewport viewport{0, 0, static_cast<float>(kColumns), static_cast<float>(kRows), 0, 1};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
  const VkPipelineLayout layout = frame.tp10() ? tp10Layout_ : layout_;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                    frame.tp10() ? tp10Pipeline_ : pipeline_);
  direct_->bindFrame(cmd, layout, frame, sampler_);
  Push p{};
  std::copy_n(frame.color().range, 4, p.yuvRange);
  std::copy_n(frame.color().matrix, 4, p.yuvMatrix);
  p.cells[0] = static_cast<float>(kColumns);
  p.cells[1] = static_cast<float>(kRows);
  // Each grid moved within its cells (the R2 sequence), so the window's
  // measurements see more of the picture than one grid.
  const uint32_t n = grids_++;
  p.offset[0] = static_cast<float>(std::fmod(0.5 + n * 0.7548776662466927, 1.0));
  p.offset[1] = static_cast<float>(std::fmod(0.5 + n * 0.5698402909980532, 1.0));
  p.hlg = frame.color().hlg;
  vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(p), &p);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
  recordReduce(cmd, slot);
  direct_->recordBarriers(cmd, frame, false);
  const uint64_t value = gpu_->submitOneShot(cmd, {direct_->useWait(frame)});
  if (!value) direct_->restoreLayouts(frame, before);
  direct_->unpin(frame, value);
  if (value) inFlight_.push_back({value, frame.serial(), generation_, slot, queuedFrames_});
}

void HdrPeak::recordReduce(VkCommandBuffer cmd, int slot) {
  VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
  begin.renderPass = reducePass_;
  begin.framebuffer = reduceFramebuffer_;
  begin.renderArea = {{0, 0}, {kReducedColumns, kReducedRows}};
  vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
  const VkViewport viewport{
      0, 0, static_cast<float>(kReducedColumns), static_cast<float>(kReducedRows), 0, 1};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &begin.renderArea);
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, reducePipeline_);
  VkDescriptorImageInfo grid{gridSampler_, image_.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
  write.dstBinding = 0;
  write.descriptorCount = 1;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.pImageInfo = &grid;
  gpu_->cmdPushDescriptorSet(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, reduceLayout_, 0, 1, &write);
  vkCmdDraw(cmd, 3, 1, 0, 0);
  vkCmdEndRenderPass(cmd);
  VkBufferImageCopy copy{};
  copy.bufferOffset = slot * kSlotBytes;
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {kReducedColumns, kReducedRows, 1};
  vkCmdCopyImageToBuffer(cmd, reduced_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, results_.buffer,
                         1, &copy);
  VkBufferMemoryBarrier host{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
  host.srcQueueFamilyIndex = host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  host.buffer = results_.buffer;
  host.size = VK_WHOLE_SIZE;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0,
                       nullptr, 1, &host, 0, nullptr);
}
