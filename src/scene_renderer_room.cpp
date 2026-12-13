#include "scene_renderer.h"

#include "room_asset.h"

#include <algorithm>
#include <cmath>
#include <cstring>

bool SceneRenderer::createRooms() {
  for (int i = 0; i < kEnvironmentCount; ++i) {
    const RoomAsset* asset = roomAsset(static_cast<Environment>(i));
    if (asset && !uploadRoom(rooms_[i], *asset)) return false;
  }
  return true;
}

// One startup transfer per room. Put the atlas first so its buffer offset
// meets any copy alignment. The vertices and indices need only four bytes.
bool SceneRenderer::uploadRoom(Room& room, const RoomAsset& asset) {
  GpuContext& gpu = *gpu_;
  const VkDeviceSize pixels = VkDeviceSize(asset.width) * asset.height * 4;
  const VkDeviceSize vertices = asset.vertices.size() * sizeof(RoomVertex);
  const VkDeviceSize indices = asset.indices.size() * sizeof(uint32_t);
  const VkDeviceSize total = pixels + vertices + indices;
  const uint32_t levels =
      1 + static_cast<uint32_t>(std::floor(std::log2(std::max(asset.width, asset.height))));
  GpuBuffer staging;
  if (!gpu.createBuffer(vertices + indices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                               VK_BUFFER_USAGE_INDEX_BUFFER_BIT |
                                               VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                        false, room.mesh, "room mesh") ||
      !gpu.createImage(asset.width, asset.height, levels, VK_FORMAT_R8G8B8A8_SRGB,
                       VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                           VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                       room.image, "room atlas") ||
      !gpu.createBuffer(total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, true, staging, "room upload"))
    return false;
  uint8_t* bytes = static_cast<uint8_t*>(staging.mapped);
  std::memcpy(bytes, asset.rgba, pixels);
  std::memcpy(bytes + pixels, asset.vertices.data(), vertices);
  std::memcpy(bytes + pixels + vertices, asset.indices.data(), indices);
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
  atlas.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 0, nullptr, 1, &atlas);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {asset.width, asset.height, 1};
  vkCmdCopyBufferToImage(cmd, staging.buffer, atlas.image, atlas.newLayout, 1, &copy);
  const VkBufferCopy meshCopy{pixels, 0, vertices + indices};
  vkCmdCopyBuffer(cmd, staging.buffer, room.mesh.buffer, 1, &meshCopy);

  VkBufferMemoryBarrier mesh{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
  mesh.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  mesh.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_INDEX_READ_BIT;
  mesh.srcQueueFamilyIndex = mesh.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  mesh.buffer = room.mesh.buffer;
  mesh.size = VK_WHOLE_SIZE;
  atlas.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  atlas.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  atlas.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  atlas.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                       0, 0, nullptr, 1, &mesh, 1, &atlas);
  recordMipmaps(cmd, atlas.image, asset.width, asset.height, levels, 0);
  const bool ok = gpu.submitOneShot(cmd) != 0;
  gpu.retire(staging);
  room.indexOffset = vertices;
  room.indexCount = static_cast<uint32_t>(asset.indices.size());
  room.atlas = {atlas.image, room.image.view, asset.width, asset.height, levels};
  return ok;
}

void SceneRenderer::drawRoom(VkCommandBuffer cmd, EyePass pass, const EyeMatrices& eye,
                             const FrameScene& scene, const VkRect2D& hole) {
  const Room& room = rooms_[static_cast<int>(scene.environment)];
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
    float eye[4];
    float screen[4];  // inverse width and height, elevation, distance
  };
  static_assert(offsetof(Push, light) == 64 && sizeof(Push) == 256 && sizeof(Push) <= kPushConstantBytes);
  Push push{correction * eye.projection * view, scene.roomLight, {position.x, position.y, position.z}};
  if (scene.video && scene.video->texture) {
    const VideoDraw& video = *scene.video;
    const ScreenSurface s = shownSurface(video.screen, video.shown);
    push.screen[0] = 1 / std::max(s.width(), 0.01f);
    push.screen[1] = 1 / std::max(s.height(), 0.01f);
    push.screen[2] = video.screen.size.elevation;
    push.screen[3] = s.distance();
  }
  vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelines_.get(Pipelines::kRoom, pass));
  pipelines_.bindTextures(cmd, &room.atlas, Pipelines::kCanvas);
  vkCmdPushConstants(cmd, pipelines_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(push), &push);
  const VkDeviceSize start = 0;
  vkCmdBindVertexBuffers(cmd, 0, 1, &room.mesh.buffer, &start);
  vkCmdBindIndexBuffer(cmd, room.mesh.buffer, room.indexOffset, VK_INDEX_TYPE_UINT32);
  vkCmdDrawIndexed(cmd, room.indexCount, 1, 0, 0, 0);
}
