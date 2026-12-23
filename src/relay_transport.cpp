// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_transport.h"

#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <cstring>

namespace relay {
namespace {
std::string fingerprint(X509* leaf) {
  unsigned char hash[EVP_MAX_MD_SIZE];
  unsigned size = 0;
  if (!leaf || !X509_digest(leaf, EVP_sha256(), hash, &size) || size != 32) return {};
  static constexpr char digits[] = "0123456789abcdef";
  std::string result;
  for (unsigned i = 0; i < size; ++i) {
    result += digits[hash[i] >> 4];
    result += digits[hash[i] & 15];
  }
  return result;
}

// Only the exact self-signed leaf can be a trust anchor. During enrollment
// OPAQUE authenticates this candidate before we send any identifying data.
int verify(X509_STORE_CTX* chain, void* data) {
  const auto& peer = *static_cast<const Peer*>(data);
  X509* leaf = X509_STORE_CTX_get0_cert(chain);
  if (!leaf || X509_self_signed(leaf, 1) != 1 ||
      (!peer.pin.empty() && fingerprint(leaf) != peer.pin)) return 0;
  STACK_OF(X509)* roots = sk_X509_new_null();
  if (!roots) return 0;
  int ok = 0;
  if (sk_X509_push(roots, leaf)) {
    X509_STORE_CTX_set0_trusted_stack(chain, roots);
    X509_STORE_CTX_set_flags(chain, X509_V_FLAG_CHECK_SS_SIGNATURE);
    ok = X509_verify_cert(chain);
    X509_STORE_CTX_set0_trusted_stack(chain, nullptr);
  }
  sk_X509_free(roots);
  return ok == 1;
}

CURLcode configureContext(CURL*, void* context, void* data) {
  SSL_CTX_set_cert_verify_callback(static_cast<SSL_CTX*>(context), verify, data);
  return CURLE_OK;
}
}  // namespace

Peer::Peer(const std::string& id, const std::string& address, int port, std::string saved)
    : authority(id + ".relay.invalid:" + std::to_string(port)), pin(std::move(saved)) {
  if (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != std::string::npos) return;
  route_ = curl_slist_append(nullptr, (authority + ":" + address + ":" + std::to_string(port)).c_str());
}

Peer::~Peer() { curl_slist_free_all(route_); }

bool Peer::configure(CURL* curl, bool pairing) const {
  const char* backend = curl_version_info(CURLVERSION_NOW)->ssl_version;
  if (!route_ || (!pairing && pin.empty()) || !backend || std::strncmp(backend, "OpenSSL/", 8)) return false;
  // No cached TLS sessions or pooled connections across trust decisions.
  return curl_easy_setopt(curl, CURLOPT_CONNECT_TO, route_) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_NOPROXY, "*") == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_FRESH_CONNECT, 1L) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_SSL_SESSIONID_CACHE, 0L) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_SSLVERSION, static_cast<long>(CURL_SSLVERSION_TLSv1_3)) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_SSL_CTX_FUNCTION, configureContext) == CURLE_OK &&
         curl_easy_setopt(curl, CURLOPT_SSL_CTX_DATA, this) == CURLE_OK;
}

bool Peer::channel(CURL* socket, std::string& certificate, std::array<unsigned char, 32>& binding) {
  curl_tlssessioninfo* session = nullptr;
  if (curl_easy_getinfo(socket, CURLINFO_TLS_SSL_PTR, &session) != CURLE_OK || !session ||
      session->backend != CURLSSLBACKEND_OPENSSL || !session->internals) return false;
  auto* ssl = static_cast<SSL*>(session->internals);
  certificate = fingerprint(SSL_get0_peer_certificate(ssl));
  constexpr char label[] = "EXPORTER-Channel-Binding";
  return !certificate.empty() && SSL_version(ssl) == TLS1_3_VERSION &&
         SSL_export_keying_material(ssl, binding.data(), binding.size(), label, sizeof(label)-1,
                                    nullptr, 0, 1) == 1;
}
}  // namespace relay
