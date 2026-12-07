# LTC lookup tables

`ltc_1.dds` and `ltc_2.dds` are the fitted lookup tables of
[selfshadow/ltc_code](https://github.com/selfshadow/ltc_code), unmodified, from
[`fit/results`](https://github.com/selfshadow/ltc_code/tree/31e5e96b54f98f33098f8503003119ba2231a1c6/fit/results)
at revision `31e5e96b54f98f33098f8503003119ba2231a1c6`.
They are used under the licence in [LICENSE](LICENSE), with the paper credited in
[NOTICE](NOTICE).

| File | SHA-256 | Git blob |
| --- | --- | --- |
| `ltc_1.dds` | `6aa389c6c0403a408cf6bb23dcdc543ad3e97f0fdc49e60f034b6a85682ee18d` | `e4465d227010c51c378fa6fd1e8015325e511852` |
| `ltc_2.dds` | `2ff4f03b10d73e25985216d73a58aa57375f0c775dee0e1bde075d44e2b07200` | `64e6b532e1dc95c2bc8940bc1aa4914b6bb5580f` |

Each file is a 128-byte DDS header and 64 × 64 RGBA half-float texels. The build
checks both checksums and embeds the texels (`CMakeLists.txt`). VideoFrameVR uses
them to light the floor with the flat screen's picture in SteamVR's look
(`src/screen_light.h`).

Application releases include this directory at `share/licenses/ltc/` and list
the credit in `THIRD-PARTY-NOTICES`.
