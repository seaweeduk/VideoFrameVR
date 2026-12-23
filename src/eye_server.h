// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

// SteamVR's eye tracking server on the Steam Frame, reached the way its
// dashboard reaches it: an OpenVR Background client sends JSON to the mailbox
// "driver_hmd/eyetracking". Not a public interface: every step checks what the
// runtime offers and gives up quietly when it doesn't. OpenVR must not start
// in a process with an OpenXR instance, so these run in a process of their own
// (the app started again with --eye-server-handlers or --eye-server-evidence).

// SteamVR's logs folder (openvrpaths.vrpath's "log"), empty if not known.
std::string steamvrLogFolder();

// --eye-server-handlers: prints "eye-server handlers: a,b,c" (or
// "eye-server handlers: unavailable (why)"). Returns the exit code.
int printEyeServerHandlers();

// --eye-server-evidence: sends the clicks and looks read from standard
// input, a line each ("301|302|1000 CLOCK_MONOTONIC_RAW-ns x y z": a click's
// press and release, a look; metres in head axes), as SteamVR's dashboard
// sends its own, until the input ends. Returns not 0 where the server takes
// neither or stops taking them.
int sendEyeEvidence();
