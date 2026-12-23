#!/usr/bin/env bash
# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

set -euo pipefail
exec python3 -B "$(dirname "$0")/release.py" "$@"
