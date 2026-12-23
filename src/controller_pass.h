// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "controller_model.h"
#include "gpu_context.h"
#include "texture.h"
#include "view_light.h"
#include "xmath.h"

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <vector>

class Pipelines;
struct EyeFrame;
struct EyeMatrices;

// A hand's controller where it is held (FrameScene::controllers). It keeps
// its lists' storage from frame to frame.
struct ControllerItem {
  std::shared_ptr<const ControllerModel> model;
  Mat4 pose;                     // the model's space in local space
  std::vector<Mat4> nodes;       // each of its nodes in the model's space (placeNodes)
  std::vector<uint8_t> visible;  // ... and whether its parts are drawn
  float opacity = 0;             // 0: not drawn
};

// The menu as the light the controllers are drawn in
// (shaders/controller.frag): a rectangle fixed in the room.
struct ControllerLight {
  Vec3 centre;                // local space
  Vec3 right{1, 0, 0}, up{0, 1, 0};  // unit, along its width and its height
  float halfWidth = 1, halfHeight = 0.5f;  // meters
  Vec3 colour{};
  PictureLights picture{};
};

// Make a mixed screen colour a little easier to see on dark plastic.
// Keep its luminance, and stop before any channel would become negative.
inline Vec3 controllerLightTint(Vec3 rgb) {
  const float luminance = dot(rgb, {0.2126f, 0.7152f, 0.0722f});
  const float least = std::min({rgb.x, rgb.y, rgb.z});
  const float chroma = luminance - least;
  const float boost = chroma > 0 ? std::min(0.25f, least / chroma) : 0.f;
  return rgb + (rgb - Vec3{luminance, luminance, luminance}) * boost;
}

// The controllers' models, drawn before the eye passes into an image of
// their own and laid over each eye's image at the end of its pass
// (docs/vulkan-renderer.md, 2.4: the eye passes have no depth buffer, and
// their bins are what foveation is tuned to). Each controller is drawn as
// each eye sees it, through the part of that eye's image it is in, into a
// cell of the image: lit, depth-tested and antialiased there (4 samples),
// pixel for pixel what the eye image shows unless it is larger than a cell.
// Nothing is recorded, and its images are not made, until a controller is
// drawn.
class ControllerPass {
 public:
  static constexpr int kControllers = 2;  // one a hand
  // A cell's side, pixels: a controller nearer than about 30 cm on the
  // Steam Frame is drawn smaller and scaled up.
  static constexpr uint32_t kCell = 768;

  // A cell over an eye's image: the unit quad (-0.5..0.5) through `model`,
  // showing part `uv` (u0, u1, v0, v1) of texture(), premultiplied.
  struct Quad {
    Mat4 model;
    float uv[4];
    float opacity;
  };

  ControllerPass() = default;
  ControllerPass(const ControllerPass&) = delete;
  ControllerPass& operator=(const ControllerPass&) = delete;
  // Retires everything through GpuContext.
  ~ControllerPass();

  bool init(GpuContext& gpu, const Pipelines& pipelines);
  // Before the eye passes: copies in the models drawn for the first time,
  // and draws each controller for each eye. `matrices`: the eyes';
  // `items`: kControllers of them.
  void record(VkCommandBuffer cmd, const EyeFrame& eyes, const EyeMatrices* matrices,
              const ControllerItem* items, const ControllerLight& light);
  // What record() drew for eye `eye`, the farthest first; how many.
  int quads(int eye, Quad out[kControllers]) const;
  const Texture& texture() const { return texture_; }

 private:
  // A model on the GPU, kept for the session: its vertices, then its
  // indices, in one buffer, and its textures.
  struct Asset {
    std::shared_ptr<const ControllerModel> model;
    bool drawable = false;  // else it could not be copied in, and is not tried again
    GpuBuffer mesh;
    VkDeviceSize indexOffset = 0;
    std::vector<GpuImage> images;
    std::vector<Texture> textures;
  };
  // An eye's view of one controller this frame.
  struct Cell {
    bool used = false;
    VkRect2D rect{};      // in the image
    float tangents[4]{};  // the eye's view through it: left, right, down, up
    float nearZ = 0, farZ = 0;
    float distance = 0;   // of the controller from the eye
    Quad quad{};
  };
  // The image the cells are in and what it is drawn with.
  enum class Targets { None, Ready, Failed };

  bool createPass();
  bool createPipelines();
  bool createTargets();
  const Asset* asset(VkCommandBuffer cmd, const std::shared_ptr<const ControllerModel>& model);
  bool upload(VkCommandBuffer cmd, Asset& asset);
  // What of an eye's view a controller is in, the cell's size, its quad;
  // false if the eye sees none of it.
  bool place(Cell& cell, const ControllerItem& item, const EyeMatrices& eye, const VkRect2D& area) const;
  // The cell's place in the image.
  static void putAt(Cell& cell, uint32_t x, uint32_t y);
  void draw(VkCommandBuffer cmd, const Cell& cell, const ControllerItem& item, const Asset& asset,
            const EyeMatrices& eye, int eyeIndex, const ControllerLight& light);

  GpuContext* gpu_ = nullptr;
  const Pipelines* pipelines_ = nullptr;
  VkRenderPass pass_ = VK_NULL_HANDLE;
  VkPipeline pipeline_[2] = {};  // back faces culled; drawn (double-sided parts)
  Targets targets_ = Targets::None;
  GpuImage samples_, depth_, image_;  // 4 samples each, and what they resolve to
  VkFramebuffer framebuffer_ = VK_NULL_HANDLE;
  Texture texture_;
  std::vector<std::unique_ptr<Asset>> assets_;
  Cell cells_[2][kControllers];  // by eye
};
