// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "controller_model.h"

#include "frame_scaler.h"

#define CGLTF_IMPLEMENTATION
#include "cgltf.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace {

// Parts that move reach this far out of the bounds of the model at rest.
constexpr float kMovingRoom = 0.015f;  // meters
// More than any controller has: a file beyond them is not read further.
constexpr size_t kMaxVertices = 1u << 21, kMaxIndices = 3 * kMaxVertices;

struct FreeData {
  void operator()(cgltf_data* data) const { cgltf_free(data); }
};

Mat4 nodeMatrix(const cgltf_node& node) {
  Mat4 m;
  cgltf_node_transform_local(&node, m.m);
  return m;
}

// An embedded PNG or JPEG at kTextureSize at most.
bool readImage(const cgltf_image& image, ControllerModel::Image& out) {
  if (!image.buffer_view) return false;
  const uint8_t* data = cgltf_buffer_view_data(image.buffer_view);
  const size_t bytes = image.buffer_view->size;
  if (!data || bytes < 4) return false;
  const bool png = std::memcmp(data, "\x89PNG", 4) == 0;
  if (!png && !(data[0] == 0xff && data[1] == 0xd8)) return false;
  AVFrame* frame = decodeStill(data, bytes, png ? AV_CODEC_ID_PNG : AV_CODEC_ID_MJPEG);
  if (!frame) return false;
  const int longest = std::max(frame->width, frame->height);
  const int size = ControllerModel::kTextureSize;
  out.width = longest > size ? std::max(1, frame->width * size / longest) : frame->width;
  out.height = longest > size ? std::max(1, frame->height * size / longest) : frame->height;
  const int flags = longest > size ? SWS_AREA | SWS_ACCURATE_RND : SWS_BICUBIC;
  SwsContext* sws =
      frameScaler(nullptr, frame, frame->width, out.width, out.height, AV_PIX_FMT_RGBA, flags);
  const bool ok = sws && scaleInto(sws, frame, out.width, out.height, out.pixels);
  sws_freeContext(sws);
  av_frame_free(&frame);
  return ok;
}

// Smooth normals for a primitive without any: each vertex's from the faces
// around it.
void makeNormals(ControllerModel& model, size_t firstVertex, size_t firstIndex) {
  auto position = [&](uint32_t i) {
    const float* p = model.vertices[i].position;
    return Vec3{p[0], p[1], p[2]};
  };
  for (size_t i = firstIndex; i + 2 < model.indices.size(); i += 3) {
    const uint32_t* t = &model.indices[i];
    const Vec3 n = cross(position(t[1]) - position(t[0]), position(t[2]) - position(t[0]));
    for (int k = 0; k < 3; ++k) {
      float* out = model.vertices[t[k]].normal;
      out[0] += n.x;
      out[1] += n.y;
      out[2] += n.z;
    }
  }
  for (size_t i = firstVertex; i < model.vertices.size(); ++i) {
    float* n = model.vertices[i].normal;
    const Vec3 unit = normalize(Vec3{n[0], n[1], n[2]});
    n[0] = unit.x;
    n[1] = unit.y;
    n[2] = unit.z;
  }
}

// One primitive's triangles into the model's buffers; false if it has none
// that can be drawn.
bool readTriangles(const cgltf_primitive& primitive, int texcoord, ControllerModel& model,
                   ControllerModel::Part& part) {
  const cgltf_accessor* positions = cgltf_find_accessor(&primitive, cgltf_attribute_type_position, 0);
  if (primitive.type != cgltf_primitive_type_triangles || !positions || positions->count == 0 ||
      positions->type != cgltf_type_vec3 || positions->count > kMaxVertices - model.vertices.size())
    return false;
  const size_t indexCount = primitive.indices ? primitive.indices->count : positions->count;
  if (indexCount > kMaxIndices - model.indices.size()) return false;
  const cgltf_accessor* normals = cgltf_find_accessor(&primitive, cgltf_attribute_type_normal, 0);
  const cgltf_accessor* uvs = cgltf_find_accessor(&primitive, cgltf_attribute_type_texcoord, texcoord);
  if (normals && (normals->type != cgltf_type_vec3 || normals->count != positions->count)) normals = nullptr;
  if (uvs && (uvs->type != cgltf_type_vec2 || uvs->count != positions->count)) uvs = nullptr;

  const size_t count = positions->count, firstVertex = model.vertices.size();
  const size_t firstIndex = model.indices.size();
  std::vector<float> values(count * 3);
  model.vertices.resize(firstVertex + count, ControllerModel::Vertex{});
  ControllerModel::Vertex* vertices = &model.vertices[firstVertex];
  cgltf_accessor_unpack_floats(positions, values.data(), count * 3);
  for (size_t i = 0; i < count; ++i) std::memcpy(vertices[i].position, &values[i * 3], 12);
  if (normals) {
    cgltf_accessor_unpack_floats(normals, values.data(), count * 3);
    for (size_t i = 0; i < count; ++i) std::memcpy(vertices[i].normal, &values[i * 3], 12);
  }
  if (uvs) {
    cgltf_accessor_unpack_floats(uvs, values.data(), count * 2);
    for (size_t i = 0; i < count; ++i) std::memcpy(vertices[i].uv, &values[i * 2], 8);
  }
  model.indices.reserve(firstIndex + indexCount);
  for (size_t i = 0; i + 2 < indexCount; i += 3) {
    size_t corner[3];
    for (int k = 0; k < 3; ++k)
      corner[k] = primitive.indices ? cgltf_accessor_read_index(primitive.indices, i + k) : i + k;
    if (corner[0] >= count || corner[1] >= count || corner[2] >= count) continue;
    for (size_t c : corner) model.indices.push_back(static_cast<uint32_t>(firstVertex + c));
  }
  if (!normals) makeNormals(model, firstVertex, firstIndex);
  part.firstIndex = static_cast<uint32_t>(firstIndex);
  part.indexCount = static_cast<uint32_t>(model.indices.size() - firstIndex);
  if (part.indexCount == 0) model.vertices.resize(firstVertex);
  return part.indexCount > 0;
}

// The file's images that a part's base colour is read from, each read once.
class Textures {
 public:
  Textures(const cgltf_data& data, ControllerModel& model)
      : data_(data), model_(model), index_(data.images_count, kUnread) {}

  // The texture's place in ControllerModel::textures, -1 if it can't be had.
  int use(const cgltf_texture* texture) {
    if (!texture || !texture->image) return -1;
    int& index = index_[texture->image - data_.images];
    if (index != kUnread) return index;
    index = -1;
    ControllerModel::Image image;
    if (model_.textures.size() < ControllerModel::kMaxTextures && readImage(*texture->image, image)) {
      index = static_cast<int>(model_.textures.size());
      model_.textures.push_back(std::move(image));
    }
    return index;
  }

 private:
  static constexpr int kUnread = -2;
  const cgltf_data& data_;
  ControllerModel& model_;
  std::vector<int> index_;  // by image
};

void readParts(const cgltf_node& node, int index, Textures& textures, ControllerModel& model) {
  if (!node.mesh) return;
  for (size_t p = 0; p < node.mesh->primitives_count; ++p) {
    const cgltf_primitive& primitive = node.mesh->primitives[p];
    ControllerModel::Part part;
    part.node = index;
    int texcoord = 0;
    if (const cgltf_material* material = primitive.material) {
      part.doubleSided = material->double_sided;
      if (material->has_pbr_metallic_roughness) {
        const cgltf_pbr_metallic_roughness& pbr = material->pbr_metallic_roughness;
        for (int i = 0; i < 4; ++i) part.baseColor[i] = pbr.base_color_factor[i];
        part.roughness = pbr.roughness_factor;
        part.metallic = pbr.metallic_factor;
        part.texture = textures.use(pbr.base_color_texture.texture);
        texcoord = pbr.base_color_texture.texcoord;
      }
    }
    if (readTriangles(primitive, texcoord, model, part)) model.parts.push_back(part);
  }
}

// The scene's nodes, parents before their children, with their parts.
void readNodes(const cgltf_data& data, ControllerModel& model) {
  const cgltf_scene* scene = data.scene ? data.scene : data.scenes_count ? data.scenes : nullptr;
  if (!scene) return;
  Textures textures(data, model);
  struct Pending {
    const cgltf_node* node;
    int parent;
  };
  std::vector<Pending> pending;
  for (size_t i = scene->nodes_count; i > 0; --i) pending.push_back({scene->nodes[i - 1], -1});
  // A file's nodes form trees (cgltf_validate): each is reached once.
  while (!pending.empty() && model.nodes.size() < data.nodes_count) {
    const Pending next = pending.back();
    pending.pop_back();
    const int index = static_cast<int>(model.nodes.size());
    model.nodes.push_back({next.node->name ? next.node->name : "", next.parent, nodeMatrix(*next.node)});
    readParts(*next.node, index, textures, model);
    for (size_t i = next.node->children_count; i > 0; --i)
      pending.push_back({next.node->children[i - 1], index});
  }
}

void boundModel(ControllerModel& model) {
  std::vector<Mat4> places;
  std::vector<uint8_t> visible;
  placeNodes(model, {}, places, visible);
  auto each = [&](auto&& point) {
    for (const ControllerModel::Part& part : model.parts)
      for (uint32_t i = 0; i < part.indexCount; ++i) {
        const float* p = model.vertices[model.indices[part.firstIndex + i]].position;
        point(transformPoint(places[part.node], {p[0], p[1], p[2]}));
      }
  };
  Vec3 low{1e9f, 1e9f, 1e9f}, high{-1e9f, -1e9f, -1e9f};
  each([&](Vec3 p) {
    low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
    high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
  });
  model.centre = (low + high) * 0.5f;
  float radius = 0;
  each([&](Vec3 p) { radius = std::max(radius, length(p - model.centre)); });
  model.radius = radius + kMovingRoom;
  const Vec3 room{kMovingRoom, kMovingRoom, kMovingRoom};
  model.low = low - room;
  model.high = high + room;
  for (const ControllerModel::Part& part : model.parts)
    for (uint32_t i = 0; i < part.indexCount; ++i) {
      const float* p = model.vertices[model.indices[part.firstIndex + i]].position;
      model.reach = std::max(model.reach, length(Vec3{p[0], p[1], p[2]}));
    }
}

}  // namespace

bool readControllerModel(const uint8_t* glb, size_t bytes, ControllerModel& out, std::string& error) {
  out = {};
  const cgltf_options options{};
  cgltf_data* parsed = nullptr;
  if (cgltf_parse(&options, glb, bytes, &parsed) != cgltf_result_success) {
    error = "not a glTF file";
    return false;
  }
  const std::unique_ptr<cgltf_data, FreeData> data(parsed);
  // Only what the file itself holds: no buffer is read from a path.
  for (size_t i = 0; i < data->buffers_count; ++i) {
    const char* uri = data->buffers[i].uri;
    if (uri && std::strncmp(uri, "data:", 5) != 0) {
      error = "its data is in another file";
      return false;
    }
  }
  if (cgltf_load_buffers(&options, data.get(), nullptr) != cgltf_result_success ||
      cgltf_validate(data.get()) != cgltf_result_success) {
    error = "invalid glTF data";
    return false;
  }
  readNodes(*data, out);
  if (out.parts.empty()) {
    error = "no triangles";
    return false;
  }
  boundModel(out);
  return true;
}

void placeNodes(const ControllerModel& model, const std::vector<NodePlace>& moved,
                std::vector<Mat4>& places, std::vector<uint8_t>& visible) {
  const size_t count = model.nodes.size();
  places.resize(count);
  visible.resize(count);
  for (size_t i = 0; i < count; ++i) {
    const ControllerModel::Node& node = model.nodes[i];
    const NodePlace* place = i < moved.size() && moved[i].moved ? &moved[i] : nullptr;
    const Mat4& local = place ? place->local : node.local;
    places[i] = node.parent < 0 ? local : places[node.parent] * local;
    visible[i] = (!place || place->visible) && (node.parent < 0 || visible[node.parent]);
  }
}
