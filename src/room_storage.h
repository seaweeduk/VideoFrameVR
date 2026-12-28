// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

struct RoomAsset;

constexpr size_t kRoomBlocksPerFrame = 131072;

// The mesh stays available to the seat picker. Only expand the atlas
// into the upload buffer, which can be write-only memory.
bool readPackedMesh(RoomAsset& room, const uint8_t* data, size_t size, size_t headerBytes,
                    uint32_t vertices, uint32_t indices);
// Treehouse has one more mesh frame before the atlas. One bit per
// triangle, deck then bed, each mask starting on a byte boundary.
constexpr size_t roomMaskBytes(size_t indices) { return (indices / 3 + 7) / 8; }
bool readSeatMesh(RoomAsset& room, std::vector<uint8_t>& masks);
bool stageRoomAtlas(void* mapped, const RoomAsset& room, unsigned workers);
