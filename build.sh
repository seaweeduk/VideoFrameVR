#!/usr/bin/env bash
# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

# Builds videoframevr into ./build.
# The full compiler output is kept in build/last_build.log.
# When ccache is installed, a new build/ is set up to compile through it, unless
# CCACHE_DISABLE or CMAKE_CXX_COMPILER_LAUNCHER is set (even empty) or the
# compiler ($CXX, else c++) already is ccache. CCACHE_DISABLE=1 also compiles
# without it for one run in a build/ that has it.
set -uo pipefail
cd "$(dirname "$0")"

use_ccache() {
  [ -z "${CCACHE_DISABLE+set}" ] && [ -z "${CMAKE_CXX_COMPILER_LAUNCHER+set}" ] || return 1
  command -v ccache > /dev/null || return 1
  local compiler
  read -r compiler _ <<< "${CXX:-c++}"
  compiler=$(command -v "$compiler") || return 0
  [ "$(basename "$(readlink -f "$compiler")")" != ccache ]
}

if [ ! -f build/CMakeCache.txt ]; then
  configure=(-S . -B build)
  use_ccache && configure+=(-DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
  cmake "${configure[@]}" || exit 1
fi

cmake --build build -j > build/last_build.log 2>&1
status=$?
grep -E "error|warning" build/last_build.log

if [ $status -ne 0 ]; then
  echo "BUILD FAILED (full log: build/last_build.log)"
  exit 1
fi
echo "BUILD OK  –  start with: ./build/videoframevr [video]"
