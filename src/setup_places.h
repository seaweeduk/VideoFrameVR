// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "removable_drives.h"
#include "remote.h"

#include <string>
#include <vector>

// First-run setup's Add folders (docs/alpha/first-run.md), off the render
// thread: the drives mounted, and one folder's listing at a time as the
// tree opens it. Each runs on a detached thread and leaves its result for
// the main thread; one dropped (the step left, a share that doesn't answer)
// is never waited for.
namespace setup_places {

// The drives under /run/media (mountedDrives()).
std::vector<RemovableDrives::Drive> findDrives();

// One folder as the tree shows it, from a single listing: its subfolders
// (lost+found, trash and recycle bins left out, and /proc, /sys and /dev;
// dot folders after the others), and how many videos are directly in it. Nothing deeper is read
// and no file is opened. smb://host lists the host's shares (remote.h).
struct Folder {
  remote::Status status = remote::Status::Ok;
  struct Sub {
    std::string name;
    // Whether it has subfolders, where its link count tells without
    // reading it (ext4, xfs, FAT): -1 not known.
    int folders = -1;
    bool hidden = false;  // a hidden share (remote::Entry::hidden)
  };
  std::vector<Sub> folders;
  int videos = 0, hiddenVideos = 0;  // the hidden ones apart
};
Folder readFolder(const std::string& path);

}  // namespace setup_places
