# Building from source

These steps build the app for development on a desktop. Both desktop and
[release builds](packaging/release/README.md) need Rust 1.100.0 for Relay
pairing. Follow [the pairing build instructions](pairing/BUILDING.md) first,
including the target and offline source steps for Steam Frame.

The packaged builds include head-tracked audio. For a desktop development build
with that option, use the release recipe's libmpv (including
`packaging/mpv/mpv-spatial.patch`) and Steam Audio 4.8.1, then configure CMake with
`-DVIDEOFRAMEVR_SPATIAL_AUDIO=ON -DCMAKE_PREFIX_PATH=/path/to/prefix`.
On Ubuntu, also install `python3`, `libopus-dev` and `libpulse-dev`.
Python 3 bakes the room acoustics during the build. The sound controls for this
feature are hidden when using stock libmpv.

## Dependencies (Ubuntu 26.04)

```sh
sudo apt install build-essential cmake pkg-config curl libopenxr-dev libmpv-dev libglfw3-dev libgl-dev libegl-dev \
  libvulkan-dev libpango1.0-dev libcairo2-dev libcurl4-openssl-dev libgdk-pixbuf-2.0-dev \
  nlohmann-json3-dev libglib2.0-dev libavformat-dev libavcodec-dev libavutil-dev libswscale-dev \
  libsqlite3-dev librsvg2-dev glslang-tools libudfread-dev libbluray-dev fonts-noto-extra libssl-dev zlib1g-dev libzstd-dev
```

The app also needs **libsmb2 6.3 or newer** and **libssh 0.12 or newer**.
Ubuntu 26.04 has libsmb2 6.2 and libssh 0.11, so build the pinned versions
first, outside this checkout:

```sh
curl -fL https://codeload.github.com/sahlberg/libsmb2/tar.gz/2bcb014b23a8c8cccf534eea8bda2fe5df453cfd -o libsmb2.tar.gz
echo '72727c2b6bb19367b4224e655cd41e1d80b453bf910e967cec5704cbbc40b589  libsmb2.tar.gz' | sha256sum -c -
tar -xf libsmb2.tar.gz
cmake -S libsmb2-2bcb014b23a8c8cccf534eea8bda2fe5df453cfd -B libsmb2-build \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 \
  -DBUILD_SHARED_LIBS=ON -DENABLE_LIBKRB5=OFF -DENABLE_GSSAPI=OFF -DENABLE_EXAMPLES=OFF
cmake --build libsmb2-build -j2
sudo cmake --install libsmb2-build
sudo ldconfig
pkg-config --modversion libsmb2

curl -fLO https://www.libssh.org/files/0.12/libssh-0.12.2.tar.xz
echo '49560f677d96e3706a904ac2de1116e25f3680937d51e5c92198fcba4a1c1e9f  libssh-0.12.2.tar.xz' | sha256sum -c -
tar -xf libssh-0.12.2.tar.xz
cmake -S libssh-0.12.2 -B libssh-build -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON \
  -DWITH_GSSAPI=OFF -DWITH_SERVER=OFF -DWITH_ZLIB=OFF -DWITH_PCAP=OFF -DWITH_EXAMPLES=OFF
cmake --build libssh-build -j2
sudo cmake --install libssh-build
sudo ldconfig
pkg-config --modversion libssh
```

Blu-ray disc images need **libudfread 1.2 or newer** and **libbluray 1.4 or
newer** (Ubuntu 26.04 has 1.2.0 and 1.4.1). On distributions without a
libudfread package, build it the same way:

```sh
curl -fLO https://download.videolan.org/pub/videolan/libudfread/libudfread-1.2.0.tar.xz
echo 'bb477cbd4cfbfc7787d9d05b71ee5e70430f5cfebf1297497f7e83547958050f  libudfread-1.2.0.tar.xz' | sha256sum -c -
tar -xf libudfread-1.2.0.tar.xz
meson setup libudfread-build libudfread-1.2.0 --buildtype=release
ninja -C libudfread-build
sudo meson install -C libudfread-build
sudo ldconfig
pkg-config --modversion libudfread
```

If you install them somewhere else, point `PKG_CONFIG_PATH` at their
`lib/pkgconfig` before the first build.

The controllers' models are read with **cgltf 1.15**, a single header. Ubuntu
has no package for it (Arch has `cgltf` in the AUR), so install the pinned one:

```sh
curl -fL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.15.tar.gz -o cgltf-1.15.tar.gz
echo '84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a  cgltf-1.15.tar.gz' | sha256sum -c -
tar -xf cgltf-1.15.tar.gz
sudo install -Dm644 cgltf-1.15/cgltf.h /usr/local/include/cgltf.h
```

Anywhere else, pass its folder to the first build: `cmake -S . -B build -DCGLTF_INCLUDE_DIR=/path/to/folder`.

## Build and run

```sh
./build.sh                       # builds into build/
./build/videoframevr [video]     # needs SteamVR (or another OpenXR runtime) running
```

If [ccache](https://ccache.dev) is installed, `./build.sh` compiles through it, so
code that ccache has compiled before (back on an earlier branch, or in a fresh
`build/`) builds again in seconds. It is set up when `build/` is created;
`CCACHE_DISABLE=1 ./build.sh` builds without it. To share Release builds between
checkouts in different folders, set ccache's `base_dir` to a folder that holds them
all: `ccache -o "base_dir=$HOME"` (ccache keeps debug builds apart by folder).
Compiler messages then name files under that folder relative to `build/`.

You need OpenGL 4.5, Vulkan 1.2 and an active OpenXR runtime. Desktop hardware
decoding uses NVDEC on NVIDIA. AMD support is experimental and unverified on
hardware: use Mesa 26.1 or newer with radeonsi, RADV and the Mesa VA-API driver,
and a libmpv/FFmpeg build with VA-API enabled. Playback requests `vaapi,vaapi-copy`;
seek previews use `vaapi-copy`. Hardware codec and resolution limits depend on
the GPU. `--hwdec=vaapi-copy` selects copy-back decoding for troubleshooting;
`--hwdec=no` disables hardware decoding for playback and previews. AMD library
thumbnails currently use software decoding.

`--control=PATH` lets scripts on this machine drive the app through a Unix
socket at PATH: one JSON object a line, a command by its `MenuCommand` name
(`{"command": "Seek", "value": 10}`) or `{"get": "status"}`, each answered.
A command with a value its handler can't take is refused, and so is
deleting (`RequestDelete`, `DeleteFile`, `CancelDelete`): that is done in
the menu's dialog, by a person. While what is open can't be played, the
status has `"failed": true` and a `reason`: `unreachable` (its server
wasn't reached), `refused` (the server answered with an error),
`not_video` (what arrived isn't a video, such as a web page),
`decoder_refused` (the headset's decoder refused it), `gpu_memory` (not
enough GPU memory for its picture) or `other`. `buffering` is true while a
video that has started waits for data (`moving` stays true then).

`{"command": "Open", "path": ...}` opens a file or a link with what the
script knows about it, each field optional: `title` (shown in place of the
file's or link's name), `format` (`{"projection": P, "stereo": S}`, with
an optional `packing`, numbered as for `SetProjection`, `SetStereo` and
`SetPacking`; the user's own choice for the video still comes first, and
nothing is detected), `key` (for a link: a lasting name the video's
settings and position are kept under, so a new address with the same key is
the same video; the address is then not read to recognise it), `start`
(seconds; without it the video resumes where it was left, else starts where
the player starts it, which for a live stream is near its newest part),
`resume` (`false`: neither resumed nor its position kept), `live` (`true`
for a link to a live stream, see below) and `tag` (up to 64 bytes). While
it is open, the status's `title`, `key` and `tag` show the title, the key
and the tag it was opened with; `title` is otherwise the player's.

A live stream (`"live": true`) opens at its newest part, whatever `start`
says, and has no length: the status's `duration` is 0, and its `position`
is the stream's own clock, which can jump (an ad break spliced in, a
stream that starts again). It is never resumed, counted or recognised by
its content; its settings are kept under its key, else its address. The
status has `"live": true`, `atLive` (false once it plays far enough behind
that going back to live is worth offering; it holds while that can't be
measured) and, while it can be estimated, `behindLive`: how many seconds
more the player has buffered ahead of the picture than just after it
opened, an estimate of how far behind live it plays. It is absent just
after an open, across a jump of the stream's clock, and once a long pause
has filled the player's cache. Seeks stay within what the player has
cached around the picture, and forward stop at the newest part;
`{"command": "GoToLive"}` plays it from there, or opens it again when the
cache can't say where that is (nothing while it is still opening). When
the stream ends, the status says `"ended": true`, not failed.
