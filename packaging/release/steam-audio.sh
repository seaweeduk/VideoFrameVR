#!/usr/bin/env bash
# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

# Build the host schema compiler first, even when targeting another architecture.
# Sources are the revisions listed by Steam Audio's core/build/dependencies.json.
set -euo pipefail
source_root=$1 build=$2 prefix=$3 jobs=$4
shift 4
core="$source_root/steam-audio-4.8.1/core"
flat="$source_root/flatbuffers-6df40a2471737b27271bdd9b900ab5f3aec746c7"
sofa="$source_root/libmysofa-dd315a8ec1fee7193d40e4a59b12c5590a4a918c"
fft="$source_root/pffft-e0bf595c98ded55cc457a371c1b29c8cab552628"
mkdir -p "$prefix"/{include,lib} "$build"
common=(-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5)
CC=gcc CXX=g++ AR=ar cmake -S "$flat" -B "$build/host" "${common[@]}" \
  -DFLATBUFFERS_BUILD_TESTS=OFF -DFLATBUFFERS_BUILD_FLATLIB=OFF \
  -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG -std=gnu++17 -Wno-error -include cstdint -include limits"
cmake --build "$build/host" --target flatc -j"$jobs"

cmake -S "$sofa" -B "$build/sofa" "${common[@]}" "$@" \
  -DCMAKE_C_FLAGS_RELEASE="-O3 -DNDEBUG -fPIC" -DBUILD_TESTS=OFF -DBUILD_SHARED_LIBS=OFF
cmake --build "$build/sofa" --target mysofa-static -j"$jobs"
cp "$sofa/src/hrtf/mysofa.h" "$build/sofa/src/"
# Without the define it uses plain C on ARM. x86 ignores it.
"${CC:-gcc}" -O3 -fPIC -DPFFFT_ENABLE_NEON -c "$fft/pffft.c" -o "$build/fft.o"
"${CC:-gcc}" -O3 -fPIC -c "$fft/pffft_common.c" -o "$build/common.o"
"${AR:-ar}" rcs "$build/libpffft.a" "$build/fft.o" "$build/common.o"

for change in arm-round unmeasured-directions keep-filter; do
  patch -d "$core/.." -p1 < "${0%/*}/../steam-audio/$change.patch"
done
# FindMySOFA uses this header directory unconditionally. Use the SDK zlib.
mkdir -p "$core/deps/zlib/include"
# Use standard string_view on hosts that have Abseil installed.
sed -i 's/set(CMAKE_CXX_STANDARD 14)/set(CMAKE_CXX_STANDARD 17)/' "$core/CMakeLists.txt"
cmake -S "$core" -B "$build/core" "${common[@]}" "$@" \
  -DCMAKE_CXX_FLAGS_RELEASE="-O3 -DNDEBUG -include cstdint -include limits" \
  -DSTEAMAUDIO_BUILD_TESTS=OFF -DSTEAMAUDIO_BUILD_BENCHMARKS=OFF -DSTEAMAUDIO_BUILD_SAMPLES=OFF \
  -DSTEAMAUDIO_ENABLE_IPP=OFF -DSTEAMAUDIO_ENABLE_EMBREE=OFF -DSTEAMAUDIO_STATIC_RUNTIME=OFF \
  -DFlatBuffers_EXECUTABLE="$build/host/flatc" -DFlatBuffers_INCLUDE_DIR="$flat/include" \
  -DMySOFA_LIBRARY="$build/sofa/src/libmysofa.a" -DMySOFA_INCLUDE_DIR="$build/sofa/src" \
  -DPFFFT_LIBRARY="$build/libpffft.a" -DPFFFT_INCLUDE_DIR="$fft"
cmake --build "$build/core" --target phonon -j"$jobs"
cp "$core/src/core/phonon.h" "$build/core/src/core/phonon_version.h" "$prefix/include/"
cp "$build/core/src/core/libphonon.so" "$prefix/lib/"
"${STRIP:-strip}" --strip-unneeded "$prefix/lib/libphonon.so"
