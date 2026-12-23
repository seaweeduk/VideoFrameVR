// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "gpu_context.h"

#include <openxr/openxr.h>

// Tracked profiles supply gaze. Only the density path also needs runtime map images.
enum class XrFoveation { None, Tracked, TrackedWithMaps };

// Makes the Vulkan instance and device through the OpenXR runtime
// (XR_KHR_vulkan_enable2) into `out`, with what `gpu` asks for that the
// device offers, and fills in its capabilities. False, with the reason logged,
// where it falls short; what was made by then is in `out` for its owner to
// destroy.
bool createVulkanDevice(XrInstance instance, XrSystemId systemId, const GpuRequirements& gpu,
                        XrFoveation foveation, GpuDevice& out);
