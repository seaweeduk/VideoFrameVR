// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// What happens when a video ends: it stops on its last frame (the menu
// opens), starts over, or playback goes on with the next video of the folder
// or list it was opened from, in its order or shuffled. Stop and Next are
// kept as the setting; Repeat and Shuffle last until the player quits.
enum class AfterVideo { Stop, Repeat, Next, Shuffle };

inline bool playsAnother(AfterVideo choice) {
  return choice == AfterVideo::Next || choice == AfterVideo::Shuffle;
}
