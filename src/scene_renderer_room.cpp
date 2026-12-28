// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "scene_renderer.h"

#include "platform.h"
#include "room_asset.h"
#include "room_storage.h"
#include "thread_priority.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>

namespace {

std::future<const RoomAsset*> readRoom(Environment id) {
  return std::async(std::launch::async, [id] {
    runInBackground(Background::Decoding);
    return roomAsset(id);
  });
}

bool fits(const GpuCapabilities& caps, const RoomAsset& asset) {
  const auto& level = asset.levels.front();
  if (std::max(level.width, level.height) <= caps.maxImageDimension2D) return true;
  std::fprintf(stderr, "Room texture %ux%u exceeds the GPU limit of %u\n",
               level.width, level.height, caps.maxImageDimension2D);
  return false;
}

// The atlas goes first for copy alignment. The mesh needs only four bytes.
void copyRoom(void* mapped, const RoomAsset& asset) {
  runInBackground(Background::Decoding);
  auto* bytes = static_cast<uint8_t*>(mapped);
  const size_t vertices = asset.vertexCount * sizeof(RoomVertex);
  if (!stageRoomAtlas(bytes, asset, kStandaloneHeadset ? 2 : 4))
    throw std::runtime_error("Invalid compressed room atlas");
  std::memcpy(bytes + asset.atlasBytes, asset.vertices.get(), vertices);
  asset.copyIndices(bytes + asset.atlasBytes + vertices);
}

}  // namespace

RoomCache::~RoomCache() {
  if (!gpu_) return;
  job_ = std::monostate{};  // join the writer before unmapping its destination
  gpu_->destroyNow(staging_);
  for (Room& room : rooms_) release(room);
}

void RoomCache::release(Room& room) {
  gpu_->retire(room.mesh);
  gpu_->retire(room.image);
  room = {};
}

bool RoomCache::allocateStaging(const RoomAsset& asset) {
  const VkDeviceSize size = asset.atlasBytes + asset.vertexCount * sizeof(RoomVertex) + asset.indexBytes();
  // During a switch, pinning and freeing system pages on NVIDIA can
  // each take longer than a refresh. Only the worker writes this buffer.
  const bool preferLocal = std::holds_alternative<Reading>(job_) &&
                           gpu_->caps().driverId == VK_DRIVER_ID_NVIDIA_PROPRIETARY;
  return gpu_->createBuffer(size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging_, "room upload",
                            preferLocal);
}

bool RoomCache::init(GpuContext& gpu, Environments initial) {
  gpu_ = &gpu;
  if (!gpu.caps().blockCompression) {
    update(initial);
    return true;
  }
  try {
    for (Environment id : {initial.browsing, initial.playback}) {
      Room& room = rooms_[static_cast<int>(id)];
      if (room.indexCount || !hasRoom(id)) continue;
      const RoomAsset* asset = readRoom(id).get();
      if (!asset) return false;
      if (!fits(gpu.caps(), *asset)) continue;
      if (!allocateStaging(*asset)) return false;
      std::async(std::launch::async, copyRoom, staging_.mapped, std::cref(*asset)).get();
      if (!upload(room, *asset)) return false;
    }
  } catch (const std::exception& error) {
    std::fprintf(stderr, "Preparing room: %s\n", error.what());
    return false;
  }
  useReady(initial);
  return true;
}

Environments RoomCache::update(Environments wanted) {
  if (active_ == wanted && std::holds_alternative<std::monostate>(job_)) return active_;
  if (const auto* failed = std::get_if<Failed>(&job_)) {
    if (failed->selection == wanted) return active_;
    job_ = std::monostate{};
  }
  // A switch to an available look needn't wait for a discarded worker.
  useReady(wanted);
  try {
    if (advance(wanted)) return active_;
  } catch (const std::exception& error) {
    std::fprintf(stderr, "Preparing room: %s\n", error.what());
  }
  job_ = Failed{wanted};
  gpu_->destroyNow(staging_);
  for (int i = 0; i < kEnvironmentCount; ++i)
    if (!active_.contains(static_cast<Environment>(i))) release(rooms_[i]);
  return active_;
}

void RoomCache::useReady(Environments wanted) {
  const auto ready = [this](Environment id) {
    return !hasRoom(id) || rooms_[static_cast<int>(id)].indexCount;
  };
  if (ready(wanted.browsing)) active_.browsing = wanted.browsing;
  if (ready(wanted.playback)) active_.playback = wanted.playback;
  for (int i = 0; i < kEnvironmentCount; ++i)
    if (rooms_[i].indexCount && !active_.contains(static_cast<Environment>(i))) release(rooms_[i]);
}

// Unpack the built-in data and fill the mapped buffer off the render
// thread. All GPU calls and ownership changes stay between frames.
bool RoomCache::advance(Environments wanted) {
  using namespace std::chrono_literals;
  if (auto* read = std::get_if<Reading>(&job_)) {
    if (read->asset.wait_for(0s) != std::future_status::ready) return true;
    if (wanted.contains(read->id)) {
      const RoomAsset* asset = read->asset.get();
      if (!asset || !fits(gpu_->caps(), *asset) || !allocateStaging(*asset)) return false;
      job_ = Copying{read->id, asset, std::async(std::launch::async, copyRoom,
                                                staging_.mapped, std::cref(*asset))};
      return true;
    }
    job_ = std::monostate{};
  }
  if (auto* copy = std::get_if<Copying>(&job_)) {
    if (copy->done.wait_for(0s) != std::future_status::ready) return true;
    if (wanted.contains(copy->id)) {
      copy->done.get();
      if (!upload(rooms_[static_cast<int>(copy->id)], *copy->asset)) return false;
      useReady(wanted);
    } else {
      gpu_->destroyNow(staging_);
    }
    job_ = std::monostate{};
  }
  for (Environment id : {wanted.browsing, wanted.playback}) {
    if (active_.contains(id)) continue;
    if (!gpu_->caps().blockCompression) return false;
    job_ = Reading{id, readRoom(id)};
    return true;
  }
  return true;
}

bool RoomCache::upload(Room& room, const RoomAsset& asset) {
  GpuContext& gpu = *gpu_;
  GpuBuffer& staging = staging_;
  const VkDeviceSize vertices = asset.vertexCount * sizeof(RoomVertex);
  const VkDeviceSize indices = asset.indexBytes();
  const VkDeviceSize total = asset.atlasBytes + vertices + indices;
  const RoomAsset::Level& whole = asset.levels.front();
  const uint32_t levels = static_cast<uint32_t>(asset.levels.size());
  if (!gpu.createBuffer(vertices + indices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        false, room.mesh, "room mesh") ||
      !gpu.createImage(whole.width, whole.height, levels, VK_FORMAT_BC7_SRGB_BLOCK,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, room.image, "room atlas"))
    return false;
  gpu.flush(staging, 0, total);

  VkCommandBuffer cmd = gpu.beginOneShot();
  if (!cmd) {
    gpu.destroyNow(staging);
    return false;
  }
  VkImageMemoryBarrier atlas{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
  atlas.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  atlas.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  atlas.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  atlas.srcQueueFamilyIndex = atlas.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  atlas.image = room.image.image;
  atlas.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, levels, 0, 1};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &atlas);
  std::vector<VkBufferImageCopy> copies(levels);
  for (uint32_t i = 0; i < levels; ++i) {
    copies[i].bufferOffset = asset.levels[i].offset;
    copies[i].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, i, 0, 1};
    copies[i].imageExtent = {asset.levels[i].width, asset.levels[i].height, 1};
  }
  vkCmdCopyBufferToImage(cmd, staging.buffer, atlas.image, atlas.newLayout, levels, copies.data());
  const VkBufferCopy meshCopy{asset.atlasBytes, 0, vertices + indices};
  vkCmdCopyBuffer(cmd, staging.buffer, room.mesh.buffer, 1, &meshCopy);

  VkBufferMemoryBarrier mesh{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  mesh.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  mesh.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
  mesh.srcQueueFamilyIndex = mesh.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  mesh.buffer = room.mesh.buffer;
  mesh.size = VK_WHOLE_SIZE;
  atlas.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  atlas.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
  atlas.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  atlas.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                       0, 0, nullptr, 1, &mesh, 1, &atlas);
  const bool ok = gpu.submitOneShot(cmd) != 0;
  gpu.retire(staging);
  room.indexOffset = vertices;
  room.indexCount = static_cast<uint32_t>(asset.indices.size());
  room.atlas = {atlas.image, room.image.view, whole.width, whole.height, levels};
  return ok;
}

void SceneRenderer::drawRoom(VkCommandBuffer cmd, EyePass pass, const EyeMatrices& eye, int eyeIndex,
                             const FrameScene& scene, const VkRect2D& hole, double time) {
  const RoomCache::Room& room = rooms_[static_cast<int>(scene.environment)];
  if (hole.extent.width) {
    // Reject fragments hidden by the opaque screen before they sample the
    // atlas. A scissor per side would draw the whole mesh four times.
    VkClearAttachment mask{};
    mask.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    mask.clearValue.depthStencil.depth = 0.0f;
    const VkClearRect rect{hole, 0, 1};
    vkCmdClearAttachments(cmd, 1, &mask, 1, &rect);
  }

  // As in eyeClip(): invert Y and map OpenGL depth to [0,1]. Compose once
  // per eye so every vertex needs just one matrix multiply.
  Mat4 correction = scaling(1.0f, -1.0f, 0.5f);
  correction.m[14] = 0.5f;
  const Vec3 position = scene.floor.pointInRoom(eye.position);
  const Mat4 view = viewFromPose(scene.floor.localToRoom * eye.orientation, position);
  struct Push {
    Mat4 clipFromRoom;
    RoomLightPush light;
    Vec3 centre;
    float eye[4];
  };
  static_assert(offsetof(Push, light) == 64 && offsetof(Push, eye) == 240 && sizeof(Push) <= kPushConstantBytes);
  const RoomAsset& asset = roomMesh(scene.environment, scene.seat)->forEye(scene.seat, position);
  const RoomScreen& mount = asset.screen;
  Push push{correction * eye.projection * view, scene.roomLight, {0, mount.elevation, -mount.distance},
            {position.x, position.y, position.z}};
  const bool lodge = scene.environment == Environment::SnowLodge;
  const bool station = scene.environment == Environment::SpaceStation;
  const bool treehouse = scene.environment == Environment::Treehouse;
  constexpr float paused = RoomLightPush::kPausedHouse;
  const float house = scene.roomLight.house;
  // At rest one picture is enough. The fades between need both.
  const bool lit = treehouse && (house == paused || house == 1);
  const bool atlasLit = lodge || treehouse || scene.environment == Environment::Hills;
  const Texture* film = nullptr;
  if (atlasLit) {
    if (!lodge && scene.video && house < 1) film = glow_.glow();
    float width = mount.width, height = mount.height;
    if (film) {
      const ScreenSurface picture = shownSurface(scene.video->screen, scene.video->shown);
      width = picture.width();
      height = picture.height();
      if (treehouse) deckReflection_ = {film, width, height};
    } else if (treehouse && deckReflection_.light) {
      film = deckReflection_.light;
      width = deckReflection_.width;
      height = deckReflection_.height;
    }
    constexpr float part = static_cast<float>(PictureGlow::kRoomSize) / PictureGlow::kCaptureSize;
    const float sampling[2][4] = {
        {part / width, -part / height, 0.5f * part, part * (0.5f + mount.elevation / height)},
        {film ? 0.5f * width : -mount.width, 0.5f * height, mount.elevation, scene.snow}};
    std::memcpy(push.light.shape, sampling, sizeof(sampling));
    if (treehouse) {
      // At pause the lamps are up. Above it only the sun gets brighter.
      constexpr float dark = RoomLightPush::kDarkHouse;
      const float t = std::clamp((house - dark) / (paused - dark), 0.f, 1.f);
      push.light.shape[1][3] = t * t * (3 - 2 * t);
      push.light.house = scene.roomLight.raised();
      push.eye[3] = std::max(0.f, (house - paused) / (1 - paused));
    } else {
      // One phase for both eyes, independent of media time and frame reuse.
      push.eye[3] = static_cast<float>(std::fmod(time, 128.0) / 128.0);
    }
  } else if (!station) {
    push.light.setCircuits(scene.environment == Environment::ScreeningRoom);
    for (auto& patch : push.light.shape) {
      patch[0] *= mount.width;
      patch[1] = mount.elevation + patch[1] * mount.height;
      patch[2] *= mount.width * mount.width;
      patch[3] *= mount.height * mount.height;
    }
    for (auto& row : push.light.zones)
      for (int c = 0; c < 3; ++c) row[c][3] *= mount.width * mount.height;
  }
  pipelines_.bindTextures(cmd, &room.atlas,
                          station || ((lodge || treehouse) && kStandaloneHeadset) ? Pipelines::kSky : Pipelines::kCanvas, film);
  vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(push), &push);
  const VkDeviceSize start = 0;
  vkCmdBindVertexBuffers(cmd, 0, 1, &room.mesh.buffer, &start);
  const RoomOcclusion::Visible* visible = roomOcclusion_[eyeIndex].visible(*gpu_, asset, position, time);
  if (visible) vkCmdBindIndexBuffer(cmd, visible->indices.buffer, 0, VK_INDEX_TYPE_UINT32);
  else vkCmdBindIndexBuffer(cmd, room.mesh.buffer, room.indexOffset + asset.firstIndex * sizeof(uint32_t),
                            VK_INDEX_TYPE_UINT32);
  const auto draw = [&](Pipelines::Id pipeline, const Mat4& clip, uint32_t at, uint32_t end) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.get(pipeline, pass));
    // Runs either side of a gap meet if nothing in it can be seen.
    uint32_t first = 0, stop = 0;
    const auto flush = [&] {
      if (stop > first) vkCmdDrawIndexed(cmd, stop - first, 1, first, 0, 0);
    };
    for (RoomAsset::Run run; (run = asset.visibleRun(clip, position, at, end)).count; at = run.first + run.count) {
      uint32_t from = run.first, to = run.first + run.count;
      if (visible) {
        from = visible->before[from / 3];
        to = visible->before[to / 3];
      }
      if (from != stop) {
        flush();
        first = from;
      }
      stop = to;
    }
    flush();
  };
  if (asset.parts.empty()) draw(Pipelines::kRoom, push.clipFromRoom, 0, room.indexCount);
  // By RoomAsset::Part::Kind.
  constexpr Pipelines::Id hillsKinds[] = {Pipelines::kHills, Pipelines::kHills, Pipelines::kHillsNight};
  constexpr Pipelines::Id lodgeKinds[] = {Pipelines::kSnowLodgeSnow, Pipelines::kSnowLodge,
                                          Pipelines::kSnowLodgeNight};
  constexpr Pipelines::Id stationKinds[] = {Pipelines::kStation, Pipelines::kStationSky, Pipelines::kStationSky};
  constexpr Pipelines::Id treehouseKinds[] = {Pipelines::kTreehouseDeck, Pipelines::kTreehouse,
                                              Pipelines::kTreehouseEdges};
  constexpr Pipelines::Id darkKinds[] = {Pipelines::kTreehouseDarkDeck, Pipelines::kTreehouseDark,
                                         Pipelines::kTreehouseDarkEdges};
  constexpr Pipelines::Id litKinds[] = {Pipelines::kTreehouseLitDeck, Pipelines::kTreehouseLit,
                                        Pipelines::kTreehouseLitEdges};
  const bool dark = treehouse && house == RoomLightPush::kDarkHouse;
  const auto* kinds = station ? stationKinds : lodge ? lodgeKinds : hillsKinds;
  if (treehouse) kinds = dark ? darkKinds : lit ? litKinds : treehouseKinds;
  for (const RoomAsset::Part& part : asset.parts) {
    const auto clip = part.distant ? push.clipFromRoom * translation(position) : push.clipFromRoom;
    const auto sky = dark && part.first && part.kind == RoomAsset::Part::kSolid ? asset.skyIndices : 0;
    if (part.first < part.end - sky) draw(kinds[part.kind], clip, part.first, part.end - sky);
    if (sky) draw(Pipelines::kTreehouseDarkSky, clip, part.end - sky, part.end);
  }
  if (scene.snow > 0) {
    constexpr uint32_t flakes = 6000;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.get(Pipelines::kSnowfall, pass));
    vkCmdDraw(cmd, 6 * flakes, 1, 0, 0);
  }
}

void SceneRenderer::averageRoom(VkCommandBuffer cmd) {
  Texture colour, depth;
  colour.view = targets_->smoothColour().view;
  depth.view = targets_->smoothDepth().view;
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.roomAverage());
  pipelines_.bindTextures(cmd, &colour, Pipelines::kVideoBase, &depth);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}
