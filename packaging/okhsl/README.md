# OkHSL attribution

The OkHSL colour conversions in `src/aurora_palettes.cpp` are adapted from
Björn Ottosson's [`ok_color.h`](https://bottosson.github.io/misc/ok_color.h),
Copyright (c) 2021 Björn Ottosson, under the MIT license.
[LICENSE](LICENSE) preserves the upstream copyright and permission notice, as
does the header comment of `src/aurora_palettes.cpp`.

Upstream file: `ok_color.h` as published on 26 May 2025, SHA-256
`c4177a8c7b9363e83c7cc1125c0d6979f78c9c666f28c0860487528d15637125`.
The method is described in
[Two new color spaces for color picking](https://bottosson.github.io/posts/colorpicker/).

The adapted portions are the sRGB/OKLab conversions, the maximum saturation and
gamut-cusp estimates, the gamut intersection, the lightness toe and the
sRGB-to-OkHSL and OkHSL-to-sRGB conversions. VideoFrameVR restructures them,
treats greys and black as having no hue, holds the result to 0..1, and uses
them for SteamVR's Rainbow Speed: the palette's saturation capped, then its
hue turned.

Application releases include this directory at `share/licenses/okhsl/` and list
the credit in `THIRD-PARTY-NOTICES`. Corresponding source archives include this
directory in the application tree.
