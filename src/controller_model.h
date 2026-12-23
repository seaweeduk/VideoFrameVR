// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "xmath.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// A controller's model as the OpenXR runtime hands it over (a glTF file,
// XR_EXT_render_model), reduced to what is drawn: rigid parts on a tree of
// nodes, each with its base colour (a factor, a texture or both), roughness
// and metalness. Skins, morph targets and every other map are left out.
// Made off the frame loop; nothing in it changes afterwards.
struct ControllerModel {
  // A texture's longest side at most: about a texel a pixel on a controller
  // held at arm's length. Larger ones are scaled down as they are read.
  static constexpr int kTextureSize = 1024;
  static constexpr size_t kMaxTextures = 4;  // parts of any further one are drawn without

  struct Vertex {
    float position[3];
    float normal[3];
    float uv[2];
  };
  static_assert(sizeof(Vertex) == 32, "ControllerModel::Vertex is the vertex buffer's layout");
  // A node of the file: its place in its parent's space (-1: the model's).
  // Parents come before their children.
  struct Node {
    std::string name;
    int parent = -1;
    Mat4 local;
  };
  // Triangles of one node with one material.
  struct Part {
    int node = 0;
    uint32_t firstIndex = 0, indexCount = 0;
    float baseColor[4] = {1, 1, 1, 1};  // linear; times its texture's
    float roughness = 1, metallic = 0;
    int texture = -1;  // in textures, -1 none
    bool doubleSided = false;
  };
  // sRGB red, green, blue and alpha bytes, rows from the top.
  struct Image {
    std::vector<uint32_t> pixels;
    int width = 0, height = 0;
  };

  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<Node> nodes;
  std::vector<Part> parts;
  std::vector<Image> textures;
  // A box around every part as the file places them, and a sphere around
  // them, each with room for the parts that move (a stick, a trigger):
  // model space. The box's corners reach out of the sphere, and the sphere
  // out of the box's sides.
  Vec3 low, high;
  Vec3 centre;
  float radius = 0;
  // The farthest a vertex is from its own node's origin: a node placed
  // elsewhere moves its parts by at most what this turns into.
  float reach = 0;
};

// Reads a binary glTF file. False, with why in `error`, if it is not one
// or has nothing to draw.
bool readControllerModel(const uint8_t* glb, size_t bytes, ControllerModel& out, std::string& error);

// Where a model's nodes are: each node's place in the model's space, and
// whether it is drawn. `moved`, by node: a place in its parent's space
// instead of the file's, and whether it and its children are shown; nodes
// beyond its end are as the file has them.
struct NodePlace {
  Mat4 local;
  bool moved = false;
  bool visible = true;
};
void placeNodes(const ControllerModel& model, const std::vector<NodePlace>& moved,
                std::vector<Mat4>& places, std::vector<uint8_t>& visible);
