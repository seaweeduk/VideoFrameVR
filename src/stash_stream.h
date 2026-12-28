// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "media_server.h"
#include "oshash.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct mpv_handle;
struct mpv_stream_cb_info;
struct StreamHealth;
struct MovieTvFile;
struct MovieTvFingerprint;

// A media server's scenes played straight from it, without SMB or a mount
// (docs/alpha/stash-streaming.md): the original file where the server's
// kind has it (MediaServer::streamPath()), read with byte ranges, never a
// transcoded one. A key goes in a header, never in an address.
//
// A scene is named by a locator, stashscene://<server>/<id>/<file name>,
// <server> a number for the server in this run, the name its file's, for
// what is told from a name (the format, passthrough). Where the server
// serves files by ids of their own, the id is <scene>.<file>. It reads only
// while the server is on, and is never saved.

// The server scenes are read from: the Stash facade's while it runs, none
// with an empty url; `unverified`: its certificate is accepted unverified.
// Any thread.
void stashServe(ServerKind kind, const std::string& url, const std::string& apiKey,
                bool unverified);
// Scene `id`'s locator on the server served now, `file` the server's id of
// the file its stream serves (0: it has none); empty if none is served.
std::string stashSceneLocator(int64_t id, std::string_view fileName, int64_t file = 0);
bool isStashScene(std::string_view location);
// The scene a locator names on the server served now; 0 if none.
int64_t stashSceneId(std::string_view location);
// The files scenes' streams serve, by scene id, as the catalog knows them:
// what is told of a locator without asking Stash (a thumbnail's disk cache).
// Replaced with each catalog. Any thread.
void stashKnowFiles(std::unordered_map<int64_t, FileFingerprint> files);
// A locator's file; no oshash if the catalog doesn't know it.
FileFingerprint stashSceneFile(std::string_view location);

// mpv: registers stashscene:// and movietvitem:// (once, after mpv_initialize).
// Playback reads ahead as SMB's does (read_ahead.h) and reconnects at where
// it was; background (seek previews) reads one request at a time, none
// started while a playback stream opens. health: as remote::addTo's.
void addServerStreams(mpv_handle* mpv, bool background = false,
                      StreamHealth* health = nullptr);
// A server file read for FFmpeg (remote_avio.h) through mpv's stream
// callbacks, as the seek previews read it but in larger requests. The
// first read, size query or nonzero seek checks the server.
bool openServerStream(const std::string& locator, mpv_stream_cb_info& info,
                      std::function<bool()> interrupted = {});

// Downloads (offline.h) keep a scene as a source, never as its locator:
// stash:<server>/<id>/<file name>, <server> a hash of the server's address
// as typed (as its outbox's file name), the same after a restart, <id> as a
// locator's. It holds neither the host nor the key.
// A locator's source; empty if it isn't one on the server served now.
std::string stashSource(std::string_view locator);
bool isStashSource(std::string_view source);
// A source's locator on the server served now; empty if it is another's.
std::string stashSourceLocator(std::string_view source);
// A source's file as Stash serves it now: its size, date (Last-Modified)
// and the oshash of its ends. No oshash if it wasn't read, and `gone` if
// Stash has no such scene. Blocks: worker threads only.
FileFingerprint stashFingerprint(const std::string& source, bool& gone);
// Whether the server served now answers a small request (true if none is
// served). Blocks for up to 5 s: worker threads only.
bool stashAnswers();

// A scene's captions (the subtitle files the server found for it), for a
// locator or a source, from the server served now. Blocks: worker threads
// only.
using StashCaption = ServerCaption;
std::vector<StashCaption> stashCaptions(std::string_view location);
// A scene's funscript (funscript.h), the one the server has for it, for a
// locator or a source; empty if it has none. Blocks: worker threads only.
std::string stashFunscript(std::string_view location);

// A source's file read in order from `offset`, by playback's reader (two
// blocks ahead, again from where it stopped after a dropped connection).
// Every request is If-Range the date it had: a file changed meanwhile
// isn't read on (changed()).
class StashReader {
 public:
  static std::unique_ptr<StashReader> open(const std::string& source, uint64_t offset,
                                           const FileFingerprint& file);
  static std::unique_ptr<StashReader> open(const MovieTvFile& file, uint64_t offset,
                                           const MovieTvFingerprint& fingerprint);
  ~StashReader();
  // The next bytes, up to `count`; 0 at the end, -1 on error or once cancelled.
  int64_t read(void* out, uint64_t count);
  void cancel();  // any thread: a read waiting returns -1
  bool changed() const;
  bool denied() const;  // download refused (402/403); a 401 signals the connection instead

 private:
  StashReader() = default;
  struct Impl;
  std::unique_ptr<Impl> impl_;
};
