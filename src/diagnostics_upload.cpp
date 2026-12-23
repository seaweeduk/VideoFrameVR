// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "diagnostics.h"

#include <curl/curl.h>
#include <openssl/cms.h>
#include <openssl/pem.h>
#include <zlib.h>

#include <memory>

namespace {

constexpr size_t kMaxUpload = 2 * 1024 * 1024;
constexpr char kEndpoint[] = "https://diagnostics.videoframevr.workers.dev/v1/reports";
constexpr char kRecipient[] = R"(-----BEGIN CERTIFICATE-----
MIIBhjCCAS2gAwIBAgIUPf7Dn+SQmvxTciayXcG33kg07y8wCgYIKoZIzj0EAwIw
IzEhMB8GA1UEAwwYVmlkZW9GcmFtZVZSIGRpYWdub3N0aWNzMB4XDTI2MTIxNzE3
NTUyM1oXDTQ2MTIxMjE3NTUyM1owIzEhMB8GA1UEAwwYVmlkZW9GcmFtZVZSIGRp
YWdub3N0aWNzMFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAERKk1mOINy1bDemsI
isflGLLtPKxBQ4cgcBBaxeNwRVyzPiAq9Egmvja7IM5FJGxdCk6NiEqh9G+buI84
wJrPw6M/MD0wHQYDVR0OBBYEFNX1M/V8t4gL1C8rb4MeoikjIpSaMA4GA1UdDwEB
/wQEAwIDCDAMBgNVHRMBAf8EAjAAMAoGCCqGSM49BAMCA0cAMEQCIGFFLT2xMMTK
/72fra/U7y8Y1WHIHDixr+JQRVdi02C6AiBSQGRNvLgMdrhfcZz/bBnWlKMT31ar
XQdNmz8gtG+Img==
-----END CERTIFICATE-----
)";

// CMS AuthEnvelopedData, with a fresh content key for each report.
std::string encryptReport(const std::string& compressed) {
  using Bio = std::unique_ptr<BIO, decltype(&BIO_free)>;
  Bio pem(BIO_new_mem_buf(kRecipient, -1), BIO_free);
  Bio data(BIO_new_mem_buf(compressed.data(), static_cast<int>(compressed.size())), BIO_free);
  Bio output(BIO_new(BIO_s_mem()), BIO_free);
  if (!pem || !data || !output) return {};
  std::unique_ptr<X509, decltype(&X509_free)> recipient(
      PEM_read_bio_X509(pem.get(), nullptr, nullptr, nullptr), X509_free);
  const auto freeStack = [](STACK_OF(X509)* certs) { sk_X509_free(certs); };
  std::unique_ptr<STACK_OF(X509), decltype(freeStack)> certs(sk_X509_new_null(), freeStack);
  if (!recipient || !certs || !sk_X509_push(certs.get(), recipient.get())) return {};
  std::unique_ptr<CMS_ContentInfo, decltype(&CMS_ContentInfo_free)> message(
      CMS_encrypt(certs.get(), data.get(), EVP_aes_256_gcm(), CMS_BINARY), CMS_ContentInfo_free);
  if (!message || !i2d_CMS_bio(output.get(), message.get())) return {};
  char* bytes = nullptr;
  const long n = BIO_get_mem_data(output.get(), &bytes);
  return n > 0 ? std::string(bytes, static_cast<size_t>(n)) : std::string();
}

size_t receive(char* data, size_t size, size_t count, void* opaque) {
  auto& reply = *static_cast<std::string*>(opaque);
  if (size * count > 64 - reply.size()) return 0;
  reply.append(data, size * count);
  return size * count;
}

int cancelled(void* flag, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
  return static_cast<std::atomic<bool>*>(flag)->load() ? 1 : 0;
}

}  // namespace

DiagnosticsExport::Finished DiagnosticsExport::upload(const std::string& zip, const std::string& withRelay) {
  // If Relay would put the report over the limit, send the player report
  // alone. Choose before making the one network request.
  for (const auto* report : {&withRelay, &zip}) {
    if (report->empty()) continue;
    std::string compressed(kMaxUpload, '\0');
    uLongf length = compressed.size();
    const int rc = compress2(reinterpret_cast<Bytef*>(compressed.data()), &length,
                             reinterpret_cast<const Bytef*>(report->data()), report->size(), Z_BEST_SPEED);
    if (rc == Z_BUF_ERROR) continue;
    if (rc != Z_OK || stopping_) return {State::SendFailed, {}};
    compressed.resize(length);
    const auto body = encryptReport(compressed);
    if (body.empty() || stopping_) return {State::SendFailed, {}};
    if (body.size() <= kMaxUpload) return post(body);
  }
  return {State::TooLarge, {}};
}

DiagnosticsExport::Finished DiagnosticsExport::post(const std::string& body) {
  std::unique_ptr<CURL, decltype(&curl_easy_cleanup)> curl(curl_easy_init(), curl_easy_cleanup);
  std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> headers(
      curl_slist_append(nullptr, "Content-Type: application/pkcs7-mime"), curl_slist_free_all);
  if (!curl || !headers) return {State::SendFailed, {}};
  std::string reply;
  curl_easy_setopt(curl.get(), CURLOPT_URL, kEndpoint);
  curl_easy_setopt(curl.get(), CURLOPT_USERAGENT, "VideoFrameVR diagnostics/1");
  curl_easy_setopt(curl.get(), CURLOPT_HTTPHEADER, headers.get());
  curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDSIZE, static_cast<long>(body.size()));
  curl_easy_setopt(curl.get(), CURLOPT_POSTFIELDS, body.data());
  curl_easy_setopt(curl.get(), CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(curl.get(), CURLOPT_CONNECTTIMEOUT, 5L);
  curl_easy_setopt(curl.get(), CURLOPT_TIMEOUT, 30L);
  curl_easy_setopt(curl.get(), CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(curl.get(), CURLOPT_XFERINFOFUNCTION, cancelled);
  curl_easy_setopt(curl.get(), CURLOPT_XFERINFODATA, &stopping_);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEFUNCTION, receive);
  curl_easy_setopt(curl.get(), CURLOPT_WRITEDATA, &reply);
  const auto transfer = curl_easy_perform(curl.get());
  long status = 0;
  curl_easy_getinfo(curl.get(), CURLINFO_RESPONSE_CODE, &status);
  if (status == 429) return {State::Limited, {}};
  if (status == 413) return {State::TooLarge, {}};
  if (transfer != CURLE_OK || status != 201 || reply.size() != 6 ||
      reply.find_first_not_of("23456789ABCDEFGHJKLMNPQRSTUVWXYZ") != std::string::npos)
    return {State::SendFailed, {}};
  return {State::Sent, reply.insert(3, "-")};
}
