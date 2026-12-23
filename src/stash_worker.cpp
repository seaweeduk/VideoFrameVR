// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_worker.h"

#include "media_client.h"

void StashWorkerShared::halt() {
  stop = true;
  if (client) client->cancel();
}
