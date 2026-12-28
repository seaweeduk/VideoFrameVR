// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <functional>
#include <memory>
#include <string>

struct mpv_handle;
struct mpv_stream_cb_info;
struct StreamHealth;

namespace relay {
class Peer;
void allowMedia(const std::string& id, std::shared_ptr<const Peer> pc, const std::string& token);
void forgetMedia(const std::string& id);
bool served(const std::string& url);
void addMedia(mpv_handle* mpv, StreamHealth* health);
bool openMedia(const std::string& url, mpv_stream_cb_info& info, std::function<bool()> interrupted = {});
}  // namespace relay
