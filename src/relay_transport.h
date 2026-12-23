// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <curl/curl.h>
#include <array>
#include <memory>
#include <string>

namespace relay {

// One PC, reached at a numeric address. The TLS name stays the same after a move.
class Peer {
 public:
  Peer(const std::string& id, const std::string& address, int port, std::string pin);
  ~Peer();
  Peer(const Peer&) = delete;
  Peer& operator=(const Peer&) = delete;
  const std::string authority, pin;
  bool configure(CURL* curl, bool pairing = false) const;
  static bool channel(CURL* socket, std::string& certificate, std::array<unsigned char, 32>& binding);

 private:
  curl_slist* route_ = nullptr;
};

struct Attempt;
extern "C" {
Attempt* relay_pair_start(const char* digits, unsigned char* request);
bool relay_pair_finish(Attempt*, const unsigned char* binding, const char* response, unsigned char* proof);
void relay_pair_cancel(Attempt*);
}
using Login = std::unique_ptr<Attempt, decltype(&relay_pair_cancel)>;

}  // namespace relay
