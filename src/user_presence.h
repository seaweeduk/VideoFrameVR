// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// Whether someone wears the headset (XR_EXT_user_presence). Unknown: the
// runtime or the headset can't tell, or hasn't yet.
enum class Presence { Unknown, TakenOff, Worn };
