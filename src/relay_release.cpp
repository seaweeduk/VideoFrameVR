// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "relay_release.h"

#include "deovr_json.h"
#include "file_util.h"

#include <curl/curl.h>
#include <glib.h>
#ifdef RELAY_UPDATE_KEY
#include <openssl/evp.h>
#endif
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <array>
#include <charconv>
#include <fstream>
#include <set>

namespace relay {
namespace {

namespace fs = std::filesystem;
using deovr::text;
using nlohmann::json;
using Phase = RelayRelease::Phase;
using Transfer = RelayRelease::Transfer;
using Version = std::array<uint16_t, 3>;
constexpr char kRepo[] = "seaweeduk/VideoFrameVR-Relay";
constexpr char kTarget[] = "aarch64-unknown-linux-gnu";
constexpr size_t kManifest = 64 * 1024, kBinary = 256 * 1024 * 1024;

std::optional<Version> versionOf(std::string_view s) {
  Version v;
  for (size_t i = 0; i < v.size(); ++i) {
    if (s.empty() || (s[0] == '0' && s.size() > 1 && s[1] != '.')) return {};
    auto number = std::from_chars(s.data(), s.data() + s.size(), v[i]);
    if (number.ec != std::errc{}) return {};
    s.remove_prefix(number.ptr - s.data());
    if (i + 1 < v.size()) {
      if (s.empty() || s.front() != '.') return {};
      s.remove_prefix(1);
    }
  }
  if (!s.empty()) return {};
  return v;
}

bool authentic(const std::string& bytes, const std::string& signature) {
#ifdef RELAY_UPDATE_KEY
  constexpr char hex[] = RELAY_UPDATE_KEY;
  unsigned char raw[32];
  for (size_t i = 0; i < sizeof raw; ++i)
    raw[i] = g_ascii_xdigit_value(hex[2 * i]) * 16 + g_ascii_xdigit_value(hex[2 * i + 1]);
  EVP_PKEY* key = EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, raw, sizeof raw);
  EVP_MD_CTX* ctx = EVP_MD_CTX_new();
  const bool ok = signature.size() == 64 && key && ctx &&
      EVP_DigestVerifyInit(ctx, nullptr, nullptr, nullptr, key) == 1 &&
      EVP_DigestVerify(ctx, reinterpret_cast<const unsigned char*>(signature.data()), signature.size(),
                       reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size()) == 1;
  EVP_MD_CTX_free(ctx);
  EVP_PKEY_free(key);
  return ok;
#else
  (void)bytes;
  (void)signature;
  return false;
#endif
}

bool digest(const std::string& value) {
  return value.size() == 64 && value.find_first_not_of("0123456789abcdef") == std::string::npos;
}

struct Asset {
  std::string url, hash;
  size_t bytes;
};

size_t sizeOf(const json& row, size_t cap) {
  auto it = row.find("size");
  return it != row.end() && it->is_number_unsigned() && *it <= cap ? it->get<size_t>() : 0;
}

std::string download(const std::string& version, const std::string& name) {
  return std::string("https://github.com/") + kRepo + "/releases/download/v" + version + "/" + name;
}

std::string binaryName(const std::string& version) {
  return "relay-headless-" + version + "-" + kTarget;
}

std::optional<Asset> asset(const json& release, const std::string& version, const std::string& name, size_t cap) {
  const auto rows = release.find("assets");
  if (rows == release.end() || !rows->is_array()) return {};
  std::optional<Asset> found;
  for (const auto& row : *rows) {
    if (text(row, "name") != name) continue;
    const auto sum = text(row, "digest");
    const auto url = download(version, name);
    const size_t size = sizeOf(row, cap);
    if (found || !size || text(row, "browser_download_url") != url ||
        sum.compare(0, 7, "sha256:") || !digest(sum.substr(7))) return {};
    found = Asset{url, sum.substr(7), size};
  }
  return found;
}

bool one(const json& j, const char* field) {
  auto it = j.find(field);
  return it != j.end() && it->is_number_unsigned() && *it == 1;
}

bool compatible(const json& j, const std::string& version) {
  return text(j, "version") == version && text(j, "target") == kTarget &&
         one(j, "protocol") && one(j, "child_protocol");
}

std::optional<Asset> signedAsset(const RelayRelease& r) {
  if (!authentic(r.manifest, r.signature)) return {};
  const auto j = deovr::parse(r.manifest, 8);
  if (!one(j, "schema") || text(j, "repository") != kRepo || text(j, "version") != r.version ||
      !j.contains("assets") || !j["assets"].is_array()) return {};
  std::set<std::string> names;
  std::set<std::pair<std::string, std::string>> targets;
  std::optional<Asset> found;
  for (const auto& row : j["assets"]) {
    const auto name = text(row, "name"), target = text(row, "target"), kind = text(row, "kind");
    if (name.empty() || target.empty() || kind.empty() || !names.insert(name).second ||
        !targets.emplace(target, kind).second || text(row, "version") != r.version) return {};
    if (target != kTarget || kind != "headless") continue;
    const size_t size = sizeOf(row, kBinary);
    const auto hash = text(row, "sha256");
    if (!compatible(row, r.version) || name != binaryName(r.version) || !size || !digest(hash)) return {};
    found = Asset{download(r.version, name), hash, size};
  }
  return found;
}

// Never forward a request to an arbitrary Location. A redirect body is
// neither part of the signature nor bytes to put in the executable.
struct Fetch {
  Transfer& transfer;
  size_t limit, received = 0;
  std::string* body;
  int fd;
  CURL* curl = curl_easy_init();
  Phase error = Phase::Network;
  ~Fetch() { curl_easy_cleanup(curl); }

  static int progress(void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Fetch*>(data)->transfer.cancel ? 1 : 0;
  }
  static size_t writeBody(char* data, size_t size, size_t count, void* context) {
    auto& f = *static_cast<Fetch*>(context);
    const size_t n = size * count;
    long status = 0;
    curl_easy_getinfo(f.curl, CURLINFO_RESPONSE_CODE, &status);
    if (f.transfer.cancel) return 0;
    if (status != 200) return n;
    if (n > f.limit - f.received) {
      f.error = Phase::Invalid;
      return 0;
    }
    if (f.body) f.body->append(data, n);
    else {
      for (size_t at = 0; at < n;) {
        const ssize_t put = write(f.fd, data + at, n - at);
        if (put < 0 && errno == EINTR) continue;
        if (put <= 0) {
          f.error = Phase::Storage;
          return 0;
        }
        at += put;
      }
      f.transfer.percent = (f.received + n) * 100 / f.limit;
    }
    f.received += n;
    return n;
  }

  Phase get(std::string url) {
    if (!curl) return Phase::Network;
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "VideoFrameVR");
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, body ? 15L : 180L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 15L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, writeBody);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, this);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, this);
    for (int i = 0; i < 4 && !transfer.cancel; ++i) {
      curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
      if (curl_easy_perform(curl) != CURLE_OK) return error;
      long status = 0;
      curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
      if (status == 200) return Phase::Idle;
      if (status == 404) return Phase::NoRelease;
      if (status < 300 || status >= 400) return Phase::Network;
      char* location = nullptr;
      curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &location);
      url = location ? location : "";
      if (url.rfind("https://release-assets.githubusercontent.com/", 0) &&
          url.rfind("https://objects.githubusercontent.com/", 0)) return Phase::Invalid;
    }
    return Phase::Network;
  }
};

Phase metadata(const Asset& file, Transfer& transfer, std::string& bytes) {
  const auto result = Fetch{transfer, file.bytes, 0, &bytes, -1}.get(file.url);
  if (result != Phase::Idle) return result;
  gchar* sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, bytes.data(), bytes.size());
  const bool ok = file.bytes == bytes.size() && file.hash == sum;
  g_free(sum);
  return ok ? Phase::Idle : Phase::Invalid;
}

bool matches(const fs::path& file, const Asset& asset) {
  struct stat st{};
  if (lstat(file.c_str(), &st) || !S_ISREG(st.st_mode) || st.st_uid != geteuid() ||
      static_cast<size_t>(st.st_size) != asset.bytes) return false;
  std::ifstream in(file, std::ios::binary);
  GChecksum* sum = g_checksum_new(G_CHECKSUM_SHA256);
  char chunk[65536];
  while (in.read(chunk, sizeof chunk) || in.gcount()) {
    g_checksum_update(sum, reinterpret_cast<const guchar*>(chunk), in.gcount());
  }
  const bool ok = in.eof() && asset.hash == g_checksum_get_string(sum);
  g_checksum_free(sum);
  return ok;
}

std::string readSmall(const fs::path& file, size_t limit) {
  std::ifstream in(file, std::ios::binary);
  std::string bytes(limit + 1, '\0');
  in.read(bytes.data(), bytes.size());
  if (!in.eof()) return {};
  bytes.resize(in.gcount());
  return bytes;
}

}  // namespace

bool RelayRelease::pinned() {
#ifdef RELAY_UPDATE_KEY
  return true;
#else
  return false;
#endif
}

bool RelayRelease::validVersion(const std::string& version, const std::string& after) {
  const auto candidate = versionOf(version);
  return candidate && (after.empty() || candidate > versionOf(after));
}

RelayRelease::Phase RelayRelease::check(const std::string& current, Transfer& transfer) {
  if (!pinned()) return Phase::Unavailable;
  std::string body;
  auto result = Fetch{transfer, 512 * 1024, 0, &body, -1}.get(
      std::string("https://api.github.com/repos/") + kRepo + "/releases/latest");
  if (result != Phase::Idle) return result;
  const auto j = deovr::parse(body, 16);
  const auto tag = text(j, "tag_name");
  if (tag.empty() || tag[0] != 'v' || !j.contains("draft") || j["draft"] != false ||
      !j.contains("prerelease") || j["prerelease"] != false) return Phase::NoRelease;
  version = tag.substr(1);
  if (!validVersion(version, current))
    return !current.empty() && version == current ? Phase::Current : Phase::NoRelease;
  const auto info = asset(j, version, "relay.json", kManifest);
  const auto sig = asset(j, version, "relay.json.sig", 64);
  const auto payload = asset(j, version, binaryName(version), kBinary);
  if (!info || !sig || sig->bytes != 64 || !payload) return Phase::Invalid;
  result = metadata(*info, transfer, manifest);
  if (result != Phase::Idle) return result;
  result = metadata(*sig, transfer, signature);
  if (result != Phase::Idle) return result;
  const auto expected = signedAsset(*this);
  if (!expected || payload->bytes != expected->bytes || payload->hash != expected->hash) return Phase::Invalid;
  bytes = expected->bytes;
  return Phase::Offer;
}

RelayRelease::Phase RelayRelease::stage(const fs::path& slot, Transfer& transfer) const {
  const auto expected = signedAsset(*this);
  if (!expected) return Phase::Invalid;
  const auto file = slot / "relay-headless";
  const int fd = open(file.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, 0600);
  if (fd < 0) return Phase::Storage;
  Fetch fetch{transfer, expected->bytes, 0, nullptr, fd};
  const auto result = fetch.get(expected->url);
  const bool synced = result == Phase::Idle && !transfer.cancel && fsync(fd) == 0;
  const bool closed = close(fd) == 0;
  if (result != Phase::Idle) return result;
  if (!synced || !closed) return Phase::Storage;
  if (fetch.received != expected->bytes || !matches(file, *expected)) return Phase::Invalid;
  if (chmod(file.c_str(), 0700)) return Phase::Storage;
  const auto identity = deovr::parse(relayIdentity(file, transfer.cancel), 3);
  if (text(identity, "package") != "relay-headless" || !compatible(identity, version) ||
      !identity.contains("update_key") || identity["update_key"] != "") return Phase::Invalid;
  return replaceFile(slot / "relay.json", manifest, true) &&
         replaceFile(slot / "relay.json.sig", signature, true) ? Phase::Staged : Phase::Storage;
}

bool RelayRelease::verified(const fs::path& slot) {
  RelayRelease r;
  r.version = slot.filename();
  if (!validVersion(r.version)) return false;
  r.manifest = readSmall(slot / "relay.json", kManifest);
  r.signature = readSmall(slot / "relay.json.sig", 64);
  const auto expected = signedAsset(r);
  return expected && matches(slot / "relay-headless", *expected);
}

}  // namespace relay
