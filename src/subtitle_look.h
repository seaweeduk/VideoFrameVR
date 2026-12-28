// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// How text subtitles look, the same in the picture (mpv draws them:
// VideoPlayer) and floating (SubtitleOverlay): bold and white, with a dark
// outline. Subtitles with a style of their own (ASS) keep it in the picture.
namespace subtitle_look {

constexpr float kSize = 0.05f;            // the font's size, of the picture's height
constexpr float kOutline = 5.0f / 72.0f;  // the outline's width, of the font's size
constexpr float kOutlineOpacity = 0.85f;  // black

}  // namespace subtitle_look
