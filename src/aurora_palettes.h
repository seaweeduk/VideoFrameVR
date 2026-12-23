// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "aurora.h"

// SteamVR's built-in Aurora palettes (its settings' Environment, Background),
// in its order. The first is the one SteamVR starts with.
constexpr int kAuroraPaletteCount = 24;

// One of them as the room takes it, `brightness` times as bright (SteamVR's
// auroraColorBrightness: 0.85 unless set), turned as SteamVR turns it: most
// by 45°, the four-colour ones not at all. An index out of range is the
// first's. The first at 0.85 is auroraNominalPalette(), exactly.
AuroraPalette builtInAuroraPalette(int index, float brightness);

// SteamVR's Rainbow Speed: the palette's colours `seconds` after it started
// to turn, at `hueSpeed` turns of hue a second (0 to 0.125), as SteamVR turns
// them (OkHSL hue, its saturation first eased down to 85% over 0.02 turns).
// A speed of about 0 gives the palette back as it is.
AuroraPalette auroraRainbow(const AuroraPalette& palette, float hueSpeed, double seconds);
