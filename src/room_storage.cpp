// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "room_storage.h"

#include "room_asset.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <future>
#include <memory>
#include <zlib.h>
#include <zstd.h>

namespace {

template <typename T>
T read(const uint8_t* p) {
  T value;
  std::memcpy(&value, p, sizeof value);
  return value;
}

struct Frame {
  const uint8_t* data;
  size_t size;
};

// VRP1 always includes a checksum in each frame.
Frame firstFrame(const uint8_t* data, size_t size) {
  if (size < 5 || read<uint32_t>(data) != ZSTD_MAGICNUMBER || !(data[4] & 4)) return {};
  const size_t bytes = ZSTD_findFrameCompressedSize(data, size);
  return ZSTD_isError(bytes) ? Frame{} : Frame{data, bytes};
}

bool expandBlocks(const uint8_t* data, size_t bytes, uint8_t* out, size_t blocks) {
  // Mode 6 stores two endpoints per channel. Other modes pass through.
  constexpr size_t kRanges = 16;
  const size_t maskBytes = (blocks + 7) / 8;
  std::array<uint32_t, kRanges> ends, cursor{};
  if (bytes < sizeof ends) return false;
  std::memcpy(ends.data(), data, sizeof ends);
  const size_t n = ends.back();
  if (n > blocks || !std::is_sorted(ends.begin(), ends.end()) ||
      bytes != sizeof ends + maskBytes + 16 * blocks + (n + 3) / 4) return false;
  std::copy_n(ends.begin(), kRanges - 1, cursor.begin() + 1);
  const auto* mask = data + sizeof ends;
  const auto* plane = mask + maskBytes;
  const auto* parity = plane + 8 * n;
  const auto* selectors = parity + (n + 3) / 4;
  const auto* other = selectors + 8 * n;
  size_t j = 0;
  uint8_t g = 0, r = 0, b = 0;
  for (size_t i = 0; i < blocks; ++i, out += 16) {
    if (!(mask[i / 8] & (1 << (i % 8)))) {
      if (i - j >= blocks - n) return false;
      std::memcpy(out, other, 16);
      other += 16;
      continue;
    }
    if (j >= n) return false;
    g += plane[j];
    r += plane[2 * n + j];
    b += plane[4 * n + j];
    const uint8_t h = g + plane[n + j];
    const uint8_t r0 = g + r, r1 = h + r + plane[3 * n + j];
    const uint8_t b0 = g + b, b1 = h + b + plane[5 * n + j];
    const uint8_t a0 = plane[6 * n + j], a1 = plane[7 * n + j];
    const unsigned range = std::min(15, std::max({std::abs(g - h), std::abs(r0 - r1),
                                                  std::abs(b0 - b1), std::abs(a0 - a1)}));
    if (cursor[range] >= ends[range]) return false;
    uint64_t bits = read<uint64_t>(selectors + 8 * cursor[range]++);
    // The first selector is one bit shorter. Its spare bit records
    // the original order of the endpoints.
    const uint64_t flip = -((bits >> 3) & 1);
    bits ^= flip;
    const uint64_t p = (parity[j / 4] >> (2 * (j % 4))) & 3;
    const uint64_t first = r0 | (uint64_t(g) << 14) | (uint64_t(b0) << 28) | (uint64_t(a0) << 42);
    const uint64_t last = r1 | (uint64_t(h) << 14) | (uint64_t(b1) << 28) | (uint64_t(a1) << 42);
    const uint64_t swap = (first ^ last) & flip;
    const uint64_t pair[] = {64 | ((first ^ swap) << 7) | ((last ^ swap) << 14) | (p << 63),
                             (bits & ~uint64_t{15}) | ((bits & 7) << 1) | (p >> 1)};
    std::memcpy(out, pair, 16);
    ++j;
  }
  return j == n;
}

bool readIndices(RoomAsset& room, const uint8_t* src, size_t count) {
  room.indices.resize(count);
  uint32_t previous = 0;
  for (auto& index : room.indices) {
    uint32_t d = 0;
    for (size_t i = 0; i < 4; ++i) d |= uint32_t(src[i * count]) << (8 * i);
    previous += (d >> 1) ^ -(d & 1);
    if (previous >= room.vertexCount) return false;
    index = previous;
    ++src;
  }
  return true;
}

}  // namespace

bool stageRoomAtlas(void* mapped, const RoomAsset& room, unsigned workers) {
  auto* out = static_cast<uint8_t*>(mapped);
  constexpr size_t kBlocks = kRoomBlocksPerFrame;
  const size_t blocks = room.atlasBytes / 16;
  std::vector<Frame> frames;
  size_t offset = 0;
  for (size_t i = 0; i < blocks; i += kBlocks) {
    Frame f = firstFrame(room.atlas + offset, room.packedAtlasBytes - offset);
    if (!f.size) return false;
    frames.push_back(f);
    offset += f.size;
  }
  if (offset != room.packedAtlasBytes) return false;
  std::atomic<size_t> next{0};
  auto decode = [&] {
    std::unique_ptr<uint8_t[]> scratch(new uint8_t[17 * kBlocks]);
    for (;;) {
      const size_t i = next.fetch_add(1, std::memory_order_relaxed);
      if (i >= frames.size()) return true;
      const auto f = frames[i];
      const size_t bytes = ZSTD_decompress(scratch.get(), 17 * kBlocks, f.data, f.size);
      const size_t first = i * kBlocks;
      if (ZSTD_isError(bytes) || !expandBlocks(scratch.get(), bytes, out + first * 16,
                                               std::min(kBlocks, blocks - first))) return false;
    }
  };
  std::vector<std::future<bool>> jobs;
  for (size_t i = 1; i < std::min<size_t>(workers, frames.size()); ++i)
    jobs.emplace_back(std::async(std::launch::async, decode));
  bool ok = decode();
  for (auto& job : jobs) ok &= job.get();
  return ok;
}

bool readPackedMesh(RoomAsset& room, const uint8_t* data, size_t size, size_t headerBytes,
                    uint32_t vertices, uint32_t indices) {
  if (headerBytes + 8 > size ||
      crc32_z(0, data, headerBytes + 4) != read<uint32_t>(data + headerBytes + 4)) return false;
  const size_t vertexBytes = vertices * sizeof(RoomVertex);
  const size_t bytes = vertexBytes + indices * sizeof(uint32_t);
  const auto frame = firstFrame(data + headerBytes + 8, size - headerBytes - 8);
  if (!frame.size || frame.size != read<uint32_t>(data + headerBytes) ||
      bytes > 128 * 1024 * 1024 || ZSTD_getFrameContentSize(frame.data, frame.size) != bytes)
    return false;
  std::unique_ptr<uint8_t[]> planes(new uint8_t[bytes]);
  if (ZSTD_decompress(planes.get(), bytes, frame.data, frame.size) != bytes) return false;
  room.atlas = frame.data + frame.size;
  room.packedAtlasBytes = size - headerBytes - 8 - frame.size;
  if (!room.packedAtlasBytes) return false;
  room.vertexCount = vertices;
  room.vertices.reset(new RoomVertex[vertices]);
  auto* dst = reinterpret_cast<uint8_t*>(room.vertices.get());
  for (size_t j = 0; j < sizeof(RoomVertex); ++j) {
    uint8_t value = 0;
    for (size_t i = 0; i < vertices; ++i) {
      value += planes[j * vertices + i];
      dst[i * sizeof(RoomVertex) + j] = value;
    }
  }
  return readIndices(room, planes.get() + vertexBytes, indices);
}

bool readSeatMesh(RoomAsset& room, std::vector<uint8_t>& masks) {
  const auto frame = firstFrame(room.atlas, room.packedAtlasBytes);
  if (!frame.size || frame.size >= room.packedAtlasBytes) return false;
  const auto bytes = ZSTD_getFrameContentSize(frame.data, frame.size);
  if (bytes < 8 || bytes > 128 * 1024 * 1024) return false;
  std::vector<uint8_t> data(bytes);
  if (ZSTD_decompress(data.data(), bytes, frame.data, frame.size) != bytes ||
      std::memcmp(data.data(), "BED1", 4)) return false;
  const size_t count = read<uint32_t>(data.data() + 4);
  const size_t maskBytes = roomMaskBytes(room.indices.size()) + roomMaskBytes(count);
  if (!count || count % 3 || bytes != 8 + count * 4 + maskBytes) return false;
  auto bed = std::make_unique<RoomAsset>();
  bed->screen = room.screen;
  bed->seats = room.seats;  // clearance uses both seats even before the first batch search
  bed->vertices = room.vertices;
  bed->vertexCount = room.vertexCount;
  bed->firstIndex = room.indices.size();
  if (!readIndices(*bed, data.data() + 8, count)) return false;
  masks.assign(data.begin() + 8 + count * 4, data.end());
  room.bed = std::move(bed);
  room.atlas += frame.size;
  room.packedAtlasBytes -= frame.size;
  return true;
}
