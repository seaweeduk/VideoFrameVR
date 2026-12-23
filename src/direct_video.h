// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "frame_participant.h"
#include "gpu_context.h"
#include "hdr_peak.h"
#include "texture.h"
#include "video_export.h"

#include <sys/types.h>

#include <cstdint>
#include <memory>
#include <variant>
#include <vector>

struct DirectBuffer;
class DirectVideo;

// How the eye shaders turn a decoded frame's values into light, as mpv
// would draw it: SDR as the display shows it (sRGB's curve), BT.1886 with TV
// gamma's 2.4 power, or PQ or HLG with BT.2020 primaries tone-mapped
// (HdrPeak).
enum class VideoTransfer { Sdr, TvGamma, Pq, Hlg };

// A decoded frame mpv handed out instead of drawing it (Frame,
// docs/vulkan-renderer.md 11): the converter's linear buffer or the
// decoder's own, sampled as two planes (a Q08C one as one image). texture()
// is its luma, with yuv pointing back here.
class DirectFrame {
 public:
  const Texture& texture() const { return luma_; }
  const Texture& chroma() const { return chroma_; }
  const YuvColor& color() const { return color_; }
  uint64_t id() const { return id_; }  // mpv's
  // A number no other frame's content had (a still's too): KeyMask's.
  uint64_t serial() const { return serial_; }
  // A Q10C decoder buffer: sampled through its TP10 descriptors
  // (DirectVideo::bindTp10) by the pipelines for it, not as texture().
  bool tp10() const { return tp10_; }
  // All luma rows fit in the first TP10 descriptor.
  bool singleTp10Band() const;
  // HDR (PQ or HLG) video: drawn by the HDR builds of the eye shaders, with
  // color()'s tone values (HdrTone) where SDR frames have Kr, Kb.
  bool hdr() const { return hdr_; }
  // A Q08C decoder buffer: texture() is the whole NV12 image, sampled through
  // the Y'CbCr conversion of chroma siting q08c() (DirectVideo::q08cSetLayouts)
  // by the pipelines for it; -1 for other frames.
  int q08c() const { return q08c_; }

 private:
  friend class DirectVideo;
  DirectBuffer* buffer_ = nullptr;
  uint64_t id_ = 0, serial_ = 0;
  int fenceFd_ = -1;  // the conversion's completion, until seen signalled
  int matrix_ = 0, fullRange_ = 0, siting_ = 0;
  bool hdr_ = false;
  HdrTone tone_;  // an HDR frame's, from when it was accepted
  Texture luma_, chroma_;
  YuvColor color_;
  bool tp10_ = false;
  int q08c_ = -1;
  bool held_ = false;     // the player's shown or next frame
  int pinned_ = 0;        // pin(): kept until unpinned
  bool inFrame_ = false;  // used by the frame being recorded
  uint64_t lastUse_ = 0;  // frame timeline value of the last submission sampling it
};

// The app's side of mpv's frame export: imports each converter buffer once
// into Vulkan, tracks which frames are still in use and tells mpv which it
// can have back. Its scene calls follow GlInterop's (gl_interop.h):
// useInFrame() while recording, recordAcquires() before the eye passes,
// recordReleases() after them, frameWaits() for the submission and
// frameSubmitted() or frameAbandoned() after it. Nothing is imported into
// GL: its imports could keep a decoder buffer after the frames were gone
// (DirectDepth). Main thread.
class DirectVideo : public FrameParticipant {
 public:
  DirectVideo();
  DirectVideo(const DirectVideo&) = delete;
  DirectVideo& operator=(const DirectVideo&) = delete;
  ~DirectVideo();

  // After GpuContext::init. False (and logged) if the device cannot sample
  // decoder buffers; then mpv keeps drawing every frame.
  bool init(GpuContext& gpu);
  bool available() const { return gpu_ != nullptr; }

  // mpv's picture adjustments (-100..100, VideoPlayer::setPicture), which
  // mpv leaves to the app for the frames it hands out.
  void setPicture(int brightness, int contrast, int saturation);
  // The video's, as the player knows it (for frames handed out from now on;
  // with TV gamma, those held too).
  void setTransfer(VideoTransfer transfer);
  // A seek or (newVideo) another video: HDR frames' brightness is measured
  // afresh (HdrPeak::reset).
  void resetTone(bool newVideo);
  // Each player frame: finished HDR measurements in (HdrPeak::update). True if
  // a frame the player holds took a different tone (its picture changed).
  bool updateTone(bool paused);
  // After the headset frame's xrEndFrame: the HDR measurement queued by its
  // submission (HdrPeak::submitMeasurement), behind that frame's work.
  void submitMeasurement() { peak_.submitMeasurement(); }
  // Q10C decoder buffers sampled as TP10 (GpuCapabilities::tp10): the set
  // layout of their descriptors (in a descriptor buffer; VK_NULL_HANDLE
  // without), for the pipelines for them; then enableTp10() once those
  // exist, with the sampler the descriptors take (bilinear, one level).
  VkDescriptorSetLayout tp10SetLayout() const { return tp10SetLayout_; }
  // Set 1 holds one extra image. The colour key's mask is fixed; the
  // reduced video image can change size, so give each frame slot a copy.
  VkDescriptorSetLayout tp10MaskSetLayout() const { return tp10MaskSetLayout_; }
  static constexpr unsigned kNoExtra = 0, kMask = 1;
  static unsigned mipSet(int slot) { return 2 + static_cast<unsigned>(slot); }
  void setTp10Extra(unsigned set, VkImageView view, VkSampler sampler);
  void enableTp10(VkSampler sampler);
  // Whether mpv can hand out Q10C frames as the decoder wrote them.
  bool acceptsQ10c() const { return tp10Sampler_ != VK_NULL_HANDLE; }
  // Q08C decoder buffers sampled as NV12 (GpuCapabilities::q08c): the push
  // set layouts of each chroma siting's Y'CbCr sampler (immutable in it;
  // nullptr unless all were made), for the pipelines for them; then
  // enableQ08c() once those exist.
  const VkDescriptorSetLayout* q08cSetLayouts() const { return q08cLayouts_ ? q08cSetLayout_ : nullptr; }
  void enableQ08c();
  // Whether mpv can hand out Q08C frames as the decoder wrote them.
  bool acceptsQ08c() const { return q08c_; }
  // Once HDR frames' pipelines exist (Pipelines::initHdr), after
  // enableTp10(): makes the measurement's; HDR frames are taken only if both
  // were made.
  void enableHdr();
  // Whether mpv can hand out HDR frames (10-bit PQ or HLG).
  bool acceptsHdr() const { return hdrPipelines_; }
  void setDirectMipmaps(bool ready) { directMipmaps_ = ready; }
  bool directMipmaps() const { return directMipmaps_; }
  // Binds a tp10() frame's descriptors as set 0, and optionally the mask
  // or the reduced video as set 1 (Pipelines::tp10KeyLayout).
  void bindTp10(VkCommandBuffer cmd, VkPipelineLayout layout, const DirectFrame& frame,
                unsigned extra = kNoExtra) const;
  // Work outside the frames sampling a frame (DirectDepth): it is kept from
  // pin() until unpin() with the submission's frame timeline value, which
  // takes its planes over and back as recordAcquires() and recordReleases(),
  // after useWait(): the last submission sampling it, which gave them back.
  void pin(DirectFrame& frame) { ++frame.pinned_; }
  SemaphoreWait useWait(const DirectFrame& frame) const {
    return {gpu_->frameTimeline(), frame.lastUse_, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT};
  }
  void unpin(DirectFrame& frame, uint64_t lastUse);
  // Records the frame's barriers into cmd. An acquire takes its images out
  // of the undefined layout once: what they were before comes back, for
  // restoreLayouts() if cmd is never submitted.
  struct Layouts {
    bool laidOut[2] = {};
  };
  Layouts recordBarriers(VkCommandBuffer cmd, DirectFrame& frame, bool acquire);
  void restoreLayouts(DirectFrame& frame, const Layouts& before);
  // A frame no eye pass may have sampled yet (BarsProbe looks at it as soon
  // as it is rendered): whether its conversion is done, never waiting. Work
  // outside the eye passes samples it only then, so that no GPU wait on a
  // conversion sits on the queue ahead of the eyes. A still has no fence:
  // it is done once the eye submission that copies into it was submitted.
  bool conversionDone(DirectFrame& frame) {
    return (&frame != still_.get() || !stillSource()) && fenceDone(frame);
  }
  // Whether this frame's colour is one the shaders reproduce as mpv would
  // draw it: an SDR transfer with BT.709 primaries and a known matrix, or PQ
  // or HLG (the player's transfer) with BT.2020's primaries and matrix in 10
  // bits (an 8-bit one is a broken encode, left to mpv).
  bool supported(const video_export& e) const;
  // A decoded frame's planes (as linear images, sampled with `sampler`: its
  // set layout from createPlanesLayout()), TP10 descriptors or Q08C image,
  // as set 0 of layout, for work outside the eye passes (DirectDepth, HdrPeak).
  bool createPlanesLayout(VkSampler& sampler, VkDescriptorSetLayout& setLayout) const;
  void bindFrame(VkCommandBuffer cmd, VkPipelineLayout layout, const DirectFrame& frame,
                 VkSampler sampler) const;
  // A frame mpv handed out (exported == 1), imported; nullptr if it cannot
  // be (it goes back to mpv with the next release()).
  DirectFrame* accept(video_export& e);
  // The player shows the frame or will next; others go back to mpv once
  // the GPU is done with them.
  void hold(DirectFrame* frame, bool held);
  // Fills e's release list with frames done with, and forgets them.
  void release(video_export& e);
  // The same, with the frame timeline's completed value just read.
  void release(video_export& e, uint64_t completed);
  // Imports of buffers no frame uses are dropped (a new size, stop); release()
  // drops those of a closed decoder session too.
  void dropUnused();
  // Whether frame came from a decoder session that has since closed
  // (video_export::session is now session).
  bool closedSession(const DirectFrame& frame, uint32_t session) const;
  bool sessionReleased(uint32_t session) const;
  // Only between scene recordings: cancel a still not yet submitted. GPU
  // uses that were submitted retain their normal timeline protection.
  void cancelPendingStill();
  // The frame the player shows from a closed session (a seek's, until the
  // new session's first frame), copied into images of the app's own by the
  // next frame before its eye passes: shown instead, it lets the frame and
  // with it the old session's buffers go back at once, which the new
  // session may need the room of (Iris maps them in a 3.5 GiB window), and
  // the old session's decoder instance closes (an 8K Main 10 one's left open
  // makes the next one fail to start). A Q10C frame is drawn into 16-bit
  // planes (still.frag), a Q08C one's planes copied. nullptr if it cannot
  // be (a copy still waiting, no pipelines for Q10C ones): the frame stays.
  DirectFrame* still(DirectFrame& frame);
  // Frees the still's images (stop, another file), unless something samples it.
  void dropStill();
  // Whether release() would hand a frame back now: one not shown whose GPU
  // uses have finished. The timeline is read only when there is one, into
  // completed (else 0), for release().
  bool returnable(uint64_t& completed);

  void useInFrame(const DirectFrame& frame);
  void recordAcquires(VkCommandBuffer cmd) override;
  void recordReleases(VkCommandBuffer cmd) override;
  bool frameWaits(std::vector<SemaphoreWait>& waits);
  void frameSubmitted(uint64_t value) override;
  void frameAbandoned() override;

 private:
  struct Semaphore {
    VkSemaphore semaphore = VK_NULL_HANDLE;
    uint64_t freeAfter = 0;  // the frame timeline value of its last wait
  };
  DirectBuffer* findBuffer(const video_export& e);
  bool importPlane(DirectBuffer& b, int plane, int fd);
  bool initTp10();
  bool initStill();
  void retireStillFramebuffers();
  bool importTp10(DirectBuffer& b, int fd);
  bool initQ08c();
  bool q08cSupported();
  bool importQ08c(DirectBuffer& b, int fd);
  void destroyBuffer(std::unique_ptr<DirectBuffer>& b);
  void computeColor(DirectFrame& f) const;
  static void placeChroma(DirectFrame& f);
  // The frame a still is being copied from, or nullptr.
  DirectFrame* stillSource() const;
  void recordStillCopy(VkCommandBuffer cmd);
  void recordStillDraw(VkCommandBuffer cmd, const DirectFrame& source);
  void barriers(VkCommandBuffer cmd, bool acquire);
  void addBarriers(std::vector<VkImageMemoryBarrier>& list, DirectFrame& frame, bool acquire);
  bool fenceDone(DirectFrame& f);
  VkSemaphore takeSemaphore();

  GpuContext* gpu_ = nullptr;
  PFN_vkGetMemoryFdPropertiesKHR getFdProperties_ = nullptr;
  PFN_vkImportSemaphoreFdKHR importSemaphoreFd_ = nullptr;
  bool semaphoreImport_ = false;  // sync_file payloads into binary semaphores
  uint32_t foreign_ = VK_QUEUE_FAMILY_EXTERNAL;

  // Q10C frames: their descriptors, a set's worth for each buffer (slot).
  VkDescriptorSetLayout tp10SetLayout_ = VK_NULL_HANDLE, tp10MaskSetLayout_ = VK_NULL_HANDLE;
  VkSampler tp10Sampler_ = VK_NULL_HANDLE;
  VkBuffer tp10Buffer_ = VK_NULL_HANDLE;
  VkDeviceMemory tp10Memory_ = VK_NULL_HANDLE;
  uint8_t* tp10Map_ = nullptr;
  VkDeviceAddress tp10Address_ = 0;
  VkDeviceSize tp10SetSize_ = 0, tp10Binding_[2] = {};
  VkDeviceSize tp10MaskOffset_ = 0, tp10MaskBinding_ = 0, extraStride_ = 0;
  size_t tp10DescriptorSize_ = 0;
  std::vector<bool> tp10Slots_;
  PFN_vkGetDescriptorEXT getDescriptor_ = nullptr;
  PFN_vkCmdBindDescriptorBuffersEXT bindDescriptorBuffers_ = nullptr;
  PFN_vkCmdSetDescriptorBufferOffsetsEXT setDescriptorBufferOffsets_ = nullptr;
  // Q08C frames: a Y'CbCr conversion for each chroma siting, with its sampler.
  VkSamplerYcbcrConversion q08cConversion_[kQ08cSitings] = {};
  VkSampler q08cSampler_[kQ08cSitings] = {};
  VkDescriptorSetLayout q08cSetLayout_[kQ08cSitings] = {};
  VkExtent3D q08cMaxExtent_{};  // the largest image importQ08c() can make
  bool q08cLayouts_ = false;    // initQ08c() made them all
  bool q08c_ = false;           // enableQ08c()
  bool hdrPipelines_ = false;   // enableHdr() made the measurement's too
  bool directMipmaps_ = false;

  uint64_t serials_ = 0;  // the last DirectFrame::serial()
  int brightness_ = 0, contrast_ = 0, saturation_ = 0;
  VideoTransfer transfer_ = VideoTransfer::Sdr;
  bool hdr() const { return transfer_ == VideoTransfer::Pq || transfer_ == VideoTransfer::Hlg; }
  HdrPeak peak_;
  std::vector<std::unique_ptr<DirectBuffer>> buffers_;
  std::vector<std::unique_ptr<DirectFrame>> frames_;
  std::vector<uint64_t> rejected_;  // ids handed out but not imported
  std::vector<DirectFrame*> inFrame_;
  std::vector<VkImageMemoryBarrier> barriers_;  // reused by barriers() and recordBarriers()
  std::vector<Semaphore> semaphores_;   // idle once the GPU passed freeAfter
  std::vector<size_t> frameSemaphores_;  // waited on by the frame being recorded
  // still(): its planes and the frame shown from them (never mpv's), kept
  // for the next still. A copy into them waits for the next frame's
  // submission, its source pinned until then; Ready once submitted.
  GpuImage stillPlanes_[2];
  std::unique_ptr<DirectFrame> still_;
  struct NoStill {};
  struct Copying {
    DirectFrame* source = nullptr;
  };
  struct Ready {};
  std::variant<NoStill, Copying, Ready> stillCopy_;
  // A Q10C frame's still: a pass, pipeline and framebuffer for each plane.
  VkRenderPass stillPass_[2] = {};
  VkPipelineLayout stillLayout_ = VK_NULL_HANDLE;
  VkPipeline stillPipeline_[2] = {};
  VkFramebuffer stillFramebuffer_[2] = {};
};
