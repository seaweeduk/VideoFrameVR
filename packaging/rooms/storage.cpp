// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "../../src/room_asset.h"
#include "../../src/room_storage.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <zlib.h>
#include <zstd.h>

namespace {

using Bytes = std::vector<uint8_t>;

template <typename T>
T read(const uint8_t* p) {
  T value;
  std::memcpy(&value, p, sizeof value);
  return value;
}

Bytes compress(const Bytes& bytes) {
  Bytes dst(ZSTD_compressBound(bytes.size()));
  std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> c(ZSTD_createCCtx(), ZSTD_freeCCtx);
  if (!c || ZSTD_isError(ZSTD_CCtx_setParameter(c.get(), ZSTD_c_compressionLevel, 19)) ||
      ZSTD_isError(ZSTD_CCtx_setParameter(c.get(), ZSTD_c_checksumFlag, 1))) return {};
  const size_t n = ZSTD_compress2(c.get(), dst.data(), dst.size(), bytes.data(), bytes.size());
  if (ZSTD_isError(n)) return {};
  dst.resize(n);
  return dst;
}

bool encodeIndices(const uint8_t* start, size_t vertices, size_t count, uint8_t* planes) {
  uint32_t last = 0;
  for (size_t i = 0; i < count; ++i) {
    const auto index = read<uint32_t>(start + 4 * i);
    if (index >= vertices) return false;
    const uint32_t diff = index - last;
    const uint32_t zigzag = (diff << 1) ^ -(diff >> 31);
    for (size_t j = 0; j < 4; ++j) planes[j * count + i] = zigzag >> (8 * j);
    last = index;
  }
  return true;
}

// Keep neighbouring values of each vertex attribute together.
Bytes mesh(const uint8_t* start, size_t vertices, size_t indices) {
  const size_t size = vertices * sizeof(RoomVertex);
  Bytes planes(size + indices * 4);
  for (size_t j = 0; j < sizeof(RoomVertex); ++j) {
    uint8_t last = 0;
    for (size_t i = 0; i < vertices; ++i) {
      const auto v = start[i * sizeof(RoomVertex) + j];
      planes[j * vertices + i] = v - last;
      last = v;
    }
  }
  if (!encodeIndices(start + size, vertices, indices, planes.data() + size)) return {};
  return compress(planes);
}

Bytes seatMesh(const uint8_t* tail, size_t size, size_t vertices, size_t indices) {
  if (size < 16 || std::memcmp(tail, "BED1", 4) || std::memcmp(tail + size - 4, "HID1", 4)) return {};
  const size_t count = read<uint32_t>(tail + 4);
  const size_t masks = roomMaskBytes(indices) + roomMaskBytes(count);
  if (!count || count % 3 || size != 16 + count * 4 + masks ||
      read<uint32_t>(tail + size - 8) != masks) return {};
  Bytes planes(tail, tail + size - 8);
  if (!encodeIndices(tail + 8, vertices, count, planes.data() + 8)) return {};
  return compress(planes);
}

// Order mode 6 endpoints by green. Predict red and blue from green,
// then the second endpoint from the first and the first from its neighbour.
// Group selectors by contrast. Other BC7 modes keep their original bytes.
Bytes stripe(const uint8_t* data, size_t blocks) {
  size_t n = 0;
  for (size_t i = 0; i < blocks; ++i) n += (data[16 * i] & 127) == 64;
  std::array<uint32_t, 16> ends{};
  std::array<std::vector<uint64_t>, 16> groups;
  const size_t maskSize = (blocks + 7) / 8;
  Bytes bytes(sizeof ends + maskSize + blocks * 16 + (n + 3) / 4);
  auto* mask = bytes.data() + sizeof ends;
  auto* plane = mask + maskSize;
  auto* parity = plane + 8 * n;
  auto* selectors = parity + (n + 3) / 4;
  auto* other = selectors + 8 * n;
  int green = 0, red = 0, blue = 0;
  size_t j = 0;
  for (size_t i = 0; i < blocks; ++i, data += 16) {
    if ((data[0] & 127) != 64) {
      std::memcpy(other, data, 16);
      other += 16;
      continue;
    }
    mask[i / 8] |= 1 << (i % 8);
    const auto q = read<uint64_t>(data), t = read<uint64_t>(data + 8);
    const bool flip = ((q >> 21) & 127) > ((q >> 28) & 127);
    int v[8];
    for (int k = 0; k < 8; ++k) v[k] = (q >> (7 + 7 * (k ^ flip))) & 127;
    const int r = v[0] - v[2], b = v[4] - v[2];
    plane[j] = v[2] - green;
    plane[n + j] = v[3] - v[2];
    plane[2 * n + j] = r - red;
    plane[3 * n + j] = v[1] - v[3] - r;
    plane[4 * n + j] = b - blue;
    plane[5 * n + j] = v[5] - v[3] - b;
    plane[6 * n + j] = v[6];
    plane[7 * n + j] = v[7];
    green = v[2];
    red = r;
    blue = b;
    parity[j / 4] |= ((q >> 63) | ((t & 1) << 1)) << (2 * (j % 4));
    int range = 0;
    for (int k = 0; k < 8; k += 2) range = std::max(range, std::abs(v[k] - v[k + 1]));
    const uint64_t bits = (t & ~uint64_t{15}) | ((t >> 1) & 7);
    groups[std::min(15, range)].push_back(flip ? ~bits : bits);
    ++j;
  }
  uint32_t end = 0;
  for (size_t i = 0; i < groups.size(); ++i) {
    const auto& group = groups[i];
    if (!group.empty()) std::memcpy(selectors + 8 * end, group.data(), group.size() * 8);
    end += group.size();
    ends[i] = end;
  }
  std::memcpy(bytes.data(), ends.data(), sizeof ends);
  return compress(bytes);
}

}  // namespace

bool packRoom(std::vector<char>& room) {
  if (room.size() < 24 || std::memcmp(room.data(), "VRR5", 4)) return false;
  const auto* data = reinterpret_cast<const uint8_t*>(room.data());
  const size_t seats = read<uint32_t>(data + 4), vertices = read<uint32_t>(data + 8);
  const size_t indices = read<uint32_t>(data + 12);
  size_t w = read<uint32_t>(data + 16), h = read<uint32_t>(data + 20);
  if (!seats || seats > room.size() / (12 * seats) || !vertices || !indices || indices % 3 ||
      !w || w > 16384 || !h || h > 16384) return false;
  const size_t header = 24 + seats * (76 + 12 * seats);
  const size_t geometry = vertices * sizeof(RoomVertex) + indices * 4;
  size_t blocks = 0;
  for (;;) {
    blocks += ((w + 3) / 4) * ((h + 3) / 4);
    if (w == 1 && h == 1) break;
    w = std::max<size_t>(1, w / 2);
    h = std::max<size_t>(1, h / 2);
  }
  const size_t end = header + geometry + 16 * blocks;
  if (end > room.size()) return false;
  const auto compressed = mesh(data + header, vertices, indices);
  if (compressed.empty()) return false;
  const uint32_t meshSize = compressed.size();
  std::vector<char> packed(room.begin(), room.begin() + header);
  std::memcpy(packed.data(), "VRP1", 4);
  packed.resize(header + 8);
  std::memcpy(packed.data() + header, &meshSize, 4);
  const uint32_t crc = crc32_z(0, reinterpret_cast<const uint8_t*>(packed.data()), header + 4);
  std::memcpy(packed.data() + header + 4, &crc, 4);
  const auto* atlas = data + header + geometry;
  packed.insert(packed.end(), compressed.begin(), compressed.end());
  if (end < room.size()) {
    if (seats != 2 || std::memcmp(data + 24, "nest", 5) || std::memcmp(data + 100, "bed", 4)) return false;
    const auto extra = seatMesh(data + end, room.size() - end, vertices, indices);
    if (extra.empty()) return false;
    packed.insert(packed.end(), extra.begin(), extra.end());
  }
  constexpr size_t group = kRoomBlocksPerFrame;
  std::vector<Bytes> frames((blocks + group - 1) / group);
#pragma omp parallel for schedule(dynamic) num_threads(4)
  for (size_t i = 0; i < frames.size(); ++i)
    frames[i] = stripe(atlas + i * group * 16, std::min(group, blocks - i * group));
  for (const auto& frame : frames) {
    if (frame.empty()) return false;
    packed.insert(packed.end(), frame.begin(), frame.end());
  }

  // Use the app's reader to compare every vertex, index and texture block.
  RoomAsset decoded{};
  decoded.atlasBytes = 16 * blocks;
  Bytes upload(decoded.atlasBytes);
  if (!readPackedMesh(decoded, reinterpret_cast<const uint8_t*>(packed.data()), packed.size(),
                      header, vertices, indices)) return false;
  if (end < room.size()) {
    Bytes masks;
    const auto* tail = data + end;
    if (!readSeatMesh(decoded, masks) || decoded.bed->indices.size() != read<uint32_t>(tail + 4) ||
        std::memcmp(decoded.bed->indices.data(), tail + 8, decoded.bed->indices.size() * 4) ||
        std::memcmp(masks.data(), data + room.size() - 8 - masks.size(), masks.size())) return false;
  }
  if (!stageRoomAtlas(upload.data(), decoded, 4) ||
      std::memcmp(upload.data(), atlas, decoded.atlasBytes) ||
      std::memcmp(decoded.vertices.get(), data + header, vertices * sizeof(RoomVertex)) ||
      std::memcmp(decoded.indices.data(), atlas - 4 * indices, 4 * indices)) return false;
  room.swap(packed);
  return true;
}
