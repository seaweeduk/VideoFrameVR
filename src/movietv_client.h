// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "decodes.h"
#include "movietv.h"
#include "movietv_offline.h"
#include "movietv_preview.h"
#include "movietv_stream.h"
#include "playback_reporter.h"
#include "stream_provider.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string_view>
#include <utility>

// An account can get a new token without changing the identity of any of
// its titles or the directory holding its pictures.
struct MovieTvCredentials {
  std::string userId, deviceId, token;
  std::string grantBinding;  // detects a changed grant after the client verified the viewer
  // The linked account's own sign-in, sent only to plex.tv. An owner's
  // server grant can match it, but never stands in for it.
  std::shared_ptr<const std::string> plexAccount = {};
};

// Saved discovery data. The base includes any port and server sub-path.
struct MovieTvEndpoint {
  std::string base;
  MovieTvRoute route;
  std::string advertisedIp;
  bool operator==(const MovieTvEndpoint& other) const {
    return base == other.base && route == other.route && advertisedIp == other.advertisedIp;
  }
};

// One verified connection, never saved. Keep the hostname even when the
// successful attempt used a numeric address in place of DNS.
struct MovieTvOrigin {
  std::string base;
  MovieTvRoute route;
  std::string resolveIp;
  bool ownerDeletion = false;  // connection hint only; verify again for each review and write
  bool noSegmentProviders = false;  // settings hint only; always read the title's own markers
};

// Clients without modes can use either direct route regardless of the saved mode.
bool movieTvPermits(const MovieTvAbilities&, MovieTvMode, MovieTvRoute);

struct MovieTvServer {
  std::string id;  // local to this profile, independent of address and server name
  std::string service, machineId, name;
  MovieTvCredentials credentials;
  bool enabled = true;
  using Mode = MovieTvMode;
  Mode mode = Mode::Local;
  std::vector<MovieTvEndpoint> addresses;  // empty for a typed address
  std::string typed, unverifiedHost;
  StreamPreferences preferences;
  bool shared = false;
  bool playbackAllowed = true;  // connection grant for servers without per-item play access
  std::optional<StreamPresets> presets = {};  // verified suggestions for this connection only; empty list means none
  std::string alias;  // local display only; name is the last name reported by the server
  std::string loginName;  // optional hint from a verified login, never a viewer ID
  MovieTvSkip skip;
};

struct MovieTvDelivery {
  MovieTvFile file;  // original identity, verified origin and subtitle request base
  struct Hls {
    std::string path;  // playable input without account credentials
    StreamOutput output;
    StreamLease lease;
    enum class Scope { Part, Title };
    Scope scope = Scope::Part;  // Title only for a verified joined stream
    uint16_t tunnelPort = 0;  // loopback only, lifetime held by lease
    // Install the 401 handler and optional byte counter before the first player read.
    std::function<void(std::function<void()>, std::shared_ptr<std::atomic<uint64_t>>)> activateBridge = {};
    std::shared_ptr<const PlayerLoad::SegmentRetry> segmentRetry = {};
  };
  std::optional<Hls> hls;  // absent: open file through the original reader
  std::vector<StreamQuality> qualities;  // choices for this version
  PlaybackReporter::Target target;  // absent for title-wide reports
  int connectionKbps = 0;  // server limit for this viewer and route, zero if unrestricted
};

// One download attempt, including the fresh detail used to authorize it.
// The request and its headers stay on the worker.
struct MovieTvOriginal {
  MovieTvTitle title;
  MovieTvFile file;
  MovieTvSiblings siblings = {};
};

// Stateless protocol implementations. Each blocking call runs on a worker
// with its own account snapshot and cancellation flag.
class MovieTvClient {
 public:
  virtual ~MovieTvClient() = default;
  virtual const MovieTvService& service() const = 0;
  // Local only, including before connect. Explicit presets in display order.
  virtual StreamPresets presets(const MovieTvServer& server) const = 0;
  using Candidates = std::vector<MovieTvServer>;
  using ShowCode = std::function<void(std::string)>;
  // A link code returns the account's servers. A typed address returns
  // one candidate. Neither is saved until connect verifies its identity.
  virtual MovieTvResult<Candidates> signIn(const MovieTvLogin& login, const std::string& deviceId,
                                            ShowCode show, const std::atomic<bool>& cancel) const;
  // Unverified suggestions. For link codes, base is display-only and
  // machineId can only select a server returned by the account.
  struct Found { std::string base, machineId, name; };
  virtual MovieTvResult<std::vector<Found>> discover(MovieTvBrowse::Cancel cancel) const;
  // Inspect a suggested address anonymously before offering credentials.
  // Only the owner keeps the checked server.
  struct Checked {
    MovieTvServer server;
    bool quickConnect = false;
  };
  virtual MovieTvResult<Checked> inspect(const Found& target, const std::string& unverifiedHost,
                                         MovieTvBrowse::Cancel cancel) const;
  virtual MovieTvResult<Candidates> signInAt(Checked target, const MovieTvLogin::Credentials& credentials,
                                             ShowCode show, MovieTvBrowse::Cancel cancel) const;
  struct Ready {
    MovieTvServer server;  // with the verified server and account identity
    MovieTvOrigin origin;
    MovieTvHome home;
    std::vector<std::string> downloadSections;
    // No offer on an inconclusive connection check. A previously queued
    // original can still run the full permission check on its worker.
    bool retryDownloadCheck = false;
  };
  virtual MovieTvResult<Ready> connect(MovieTvServer server, const std::atomic<bool>& cancel) const = 0;
  // Where the linked account finds this server now, in any mode. Unverified.
  // Empty if it can't say. A failed lookup never affects the saved server.
  virtual MovieTvResult<std::vector<MovieTvEndpoint>> currentAddresses(const MovieTvServer&,
                                                                       MovieTvBrowse::Cancel) const {
    return std::vector<MovieTvEndpoint>{};
  }
  virtual MovieTvResult<MovieTvHome> home(const MovieTvServer& server, const MovieTvOrigin& origin,
                                          MovieTvBrowse::Cancel cancel) const = 0;
  virtual std::optional<MovieTvError> change(const MovieTvServer& server, const MovieTvOrigin& origin,
                                              const MovieTvChange& change, MovieTvBrowse::Cancel cancel) const = 0;
  // Called both to show the review and to revalidate it under the title lock.
  virtual MovieTvResult<MovieTvDeletePlan> prepareDelete(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvHome&,
      const MovieTvDeleteTarget&, MovieTvBrowse::Cancel) const {
    return MovieTvError{MovieTvError::Reason::DeleteDenied};
  }
  // One request on this origin. A lost reply is DeleteUnknown, never retried.
  virtual std::optional<MovieTvError> deleteItem(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvDeleteTarget&, MovieTvBrowse::Cancel) const {
    return MovieTvError{MovieTvError::Reason::DeleteDenied};
  }
  virtual std::optional<MovieTvError> report(const MovieTvServer& server, const MovieTvOrigin& origin,
                                              const MovieTvPlay& play, const PlaybackReporter::Report& event,
                                              MovieTvBrowse::Cancel cancel) const = 0;
  // Empty when title detail is authoritative. A failed read is never a zero bookmark.
  // Only the selected Offline copy supplies a version, never a sibling or a stream.
  using BookmarkReader = std::function<MovieTvResult<MovieTvBookmark>(
      const MovieTvServer&, const MovieTvOrigin&, const std::string& item, std::string_view copyVersion,
      MovieTvBrowse::Cancel)>;
  virtual BookmarkReader bookmarkReader() const { return {}; }
  // For a copy, NoVersions means the original disappeared before any write.
  virtual std::optional<MovieTvError> saveProgress(const MovieTvServer& server, const MovieTvOrigin& origin,
                                                   const MovieTvPlay& play, const MovieTvEdit& edit,
                                                   MovieTvBrowse::Cancel cancel) const = 0;
  virtual MovieTvResult<MovieTvPage> page(const MovieTvServer& server, const MovieTvOrigin& origin,
                                          const MovieTvHome& home, const MovieTvQuery& query,
                                          int offset, int limit, MovieTvBrowse::Cancel cancel) const = 0;
  virtual MovieTvResult<MovieTvTitle> title(const MovieTvServer& server, const MovieTvOrigin& origin,
                                           const MovieTvHome& home, const std::string& id,
                                           MovieTvBrowse::Cancel cancel) const = 0;
  virtual MovieTvResult<std::vector<MovieTvLetter>> letters(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvHome&, const MovieTvQuery&,
      MovieTvBrowse::Cancel) const = 0;
  virtual MovieTvResult<std::vector<MovieTvChoice>> choices(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvHome&, const MovieTvQuery&,
      const std::string&, MovieTvBrowse::Cancel) const = 0;
  virtual MovieTvResult<std::vector<MovieTvShelf>> search(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvHome&, const std::string&, int,
      MovieTvBrowse::Cancel) const = 0;
  virtual MovieTvResult<MovieTvDelivery> negotiate(
      const MovieTvServer& server, const MovieTvOrigin& origin,
      const MovieTvTitle& title, const StreamRequest& request,
      const Decodes& decodes, const StreamCleanup& cleanup,
      MovieTvBrowse::Cancel cancel) const = 0;
  // Recheck the grant and route on every attempt, even to reuse existing bytes.
  virtual MovieTvResult<MovieTvFile> download(
      const MovieTvServer& server, const MovieTvOrigin& origin, const MovieTvTitle& title,
      const std::string& version, const Decodes& decodes, MovieTvBrowse::Cancel cancel) const = 0;
  // Resolve markers once per open, even when the selected version needs several inputs.
  virtual MovieTvResult<TitleTimeline> timeline(const MovieTvServer&, const MovieTvOrigin&,
                                                const MovieTvTitle& title, const MovieTvVersion&,
                                                MovieTvBrowse::Cancel) const {
    return title.timeline;
  }
  // Bind the chosen version once. Only the returned reader does I/O.
  using Preview = std::function<MovieTvPreview::Result(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvPart&,
      int64_t localMs, MovieTvBrowse::Cancel)>;
  virtual Preview preview(const MovieTvPlay&) const { return {}; }
  virtual SubtitleSearch::Result<SubtitleSearch::Hits> findSubtitles(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvPlay&, const MovieTvPart&,
      const std::string&, MovieTvBrowse::Cancel) const {
    return SubtitleSearch::Error::Unavailable;
  }
  virtual SubtitleSearch::Result<SubtitleFile> fetchSubtitle(
      const MovieTvServer&, const MovieTvOrigin&, const MovieTvPlay&, const MovieTvPart&,
      const SubtitleHit&, MovieTvBrowse::Cancel) const {
    return SubtitleSearch::Error::Unavailable;
  }
  virtual MovieTvResult<std::string> picture(const MovieTvServer& server, const MovieTvOrigin& origin,
                                             const std::string& ref, int width, int height,
                                             const std::atomic<bool>& cancel) const = 0;
  // Optional transport reuse for one worker on one verified connection.
  using PictureWorker = std::function<MovieTvResult<std::string>(
      const MovieTvServer&, const MovieTvOrigin&, const std::string&, int, int, MovieTvBrowse::Cancel)>;
  virtual PictureWorker pictureWorker() const { return {}; }
};

// A typed address without the page its web client opened there. Keeps a
// server's own sub-path.
std::string withoutWebClient(std::string address);

const std::vector<const MovieTvClient*>& movieTvClients();
const MovieTvClient* movieTvClient(const std::string& service);
