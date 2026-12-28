// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "thread_priority.h"

#include "platform.h"

#include <sched.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>

void runInBackground(Background how) {
  const auto tid = static_cast<pid_t>(syscall(SYS_gettid));
  setpriority(PRIO_PROCESS, static_cast<id_t>(tid), 19);
  if (how == Background::Cpu) return;
  syscall(SYS_ioprio_set, 1 /* IOPRIO_WHO_PROCESS */, tid, 3 << 13 /* IOPRIO_CLASS_IDLE */);
  if (how != Background::Decoding) return;
  if (kStandaloneHeadset) {
    cpu_set_t cores;
    CPU_ZERO(&cores);
    for (const int core : kFrameBackgroundCores) CPU_SET(core, &cores);
    sched_setaffinity(tid, sizeof(cores), &cores);
  } else {
    // NVIDIA's decoder library gives the nice level of an ordinary thread
    // that opens a decoder to the process's first thread, the render loop.
    // With a batch thread it leaves that one alone.
    const sched_param none{};
    sched_setscheduler(tid, SCHED_BATCH, &none);
  }
}
