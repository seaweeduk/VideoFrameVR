// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "title_timeline.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

struct StreamPreferences;
struct StreamQuality;
struct VideoKey;

// A mode limits which routes to try. Only a connected server has a route.
enum class MovieTvMode { Local = 0, Direct = 1, Relay = 2 };
enum class MovieTvRoute { Lan, Remote, Relay };

struct MovieTvSkip {
  SkipMode intro = SkipMode::Floating;
  SkipMode credits = SkipMode::Floating;
  bool creditsSeen = false;  // at least one validated credits marker on this server
};

// What a server offers this user. A client describes its own sign-in, so
// adding one doesn't add a case to the menu.
struct MovieTvAbilities {
  std::string linkSite;  // where to enter the code, if linking is offered
  bool addressToken = false;
  bool ratings = false, watched = false;
  bool collections = false, playlists = false;
  bool segments = false, seekImages = false;
  bool downloads = false;  // protocol support; the connection grants individual sections
  bool connectionModes = false;  // otherwise the client chooses its direct address without a mode
  int relayKbps = 0;  // zero: no relay option
  bool deletion = false;  // protocol support only
  enum class Subtitles { None, Temporary, ViewerSelection };
  Subtitles subtitles = Subtitles::None;  // protocol support, not permission to change a viewer's account
  bool directFallbackOnly = false;
  bool addressPassword = false, discovery = false;
  bool favorites = false, letterIndex = false;
  bool streamQuality = false;  // offers quality choices beyond the original
  bool quickConnect = false;  // the checked server can still disable it
  bool versionEdits = false;  // watched and favourite belong to the selected cut
  enum class Completion { CountedView, WatchedAtZero };
  Completion completion = Completion::CountedView;
  bool requiresEmbeddedDownloadTracks = false;  // known container, video and any selected audio
};

struct MovieTvService {
  std::string id, name;
  MovieTvAbilities abilities;
};

// A blank name restores the reported name. Invalid input must not reset it.
std::optional<std::string> parseMovieTvAlias(const std::string& text);
bool validMovieTvLoginName(const std::string& text);

struct MovieTvLogin {
  struct Link { std::string nearby; };  // optional suggestion ID for a link code
  struct Token { std::string address, token, unverifiedHost; };
  struct Discover {};
  struct Address { std::string address; };
  struct Nearby { std::string id; };   // a discovery suggestion, never a login target
  struct Checked { std::string id; };  // local to one completed address check
  struct Saved {
    std::string id;  // only the current saved sign-in can continue a check
    std::optional<std::string> address;  // absent: return to editing, discard any previous check
  };
  struct Check {
    std::variant<Address, Nearby, Saved> target;
    std::string unverifiedHost;  // native retry for the challenged host only
  };
  struct Password { std::string username, password; };  // empty password is explicit
  struct QuickConnect {};
  using Credentials = std::variant<Password, QuickConnect>;
  struct At {
    std::variant<Checked, Address> target;  // a typed address must pass the same check first
    Credentials credentials;
  };

  std::string service;
  std::variant<Link, Token, Discover, Check, At> method;
};

// Position identifies an occurrence, even when the same episode appears
// twice. The server's entry id need not be unique.
struct MovieTvPlaylistEntry {
  std::string playlist, entry;
  int position = 0;
};

// The same episode can appear in several seasons. These are the two list
// queries for Next and Previous, not the episode's own parent IDs.
struct MovieTvEpisodeList {
  std::string show, season;
};

struct MovieTvPlay {
  std::string server, item, version;  // no version: the requested cut, else the server's default
  bool fromStart = false;
  std::optional<MovieTvPlaylistEntry> playlist;
  bool offlineOnly = false;  // an Offline row must never fall back to streaming
  std::optional<MovieTvEpisodeList> episodes;

  VideoKey key(const std::string& service) const;  // after choosing the physical item and version
};

struct MovieTvChange {
  struct Rating { float stars; };  // zero clears
  struct Watched { bool value; };
  struct Favorite { bool value; };
  std::string item;
  std::variant<Rating, Watched, Favorite> value;
};

// A card has an identity even when the server hasn't sent any playable
// files yet. All ids belong to the signed-in server that supplied the card.
struct MovieTvItem {
  // Unsupported rows keep their absolute playlist position but cannot open.
  enum class Type { Movie, Show, Season, Episode, Video, Collection, Playlist, Person, Tag, Folder, Unsupported };
  Type type = Type::Movie;
  std::string id, title;
  std::string showId, seasonId, showTitle;
  int year = 0, season = 0, episode = 0;
  bool watched = false;
  double position = 0, duration = 0;  // seconds in the original
  std::string poster, landscape;      // client image references, never signed URLs
  std::string summary, date;          // on episode rows and detail pages
  float userRating = 0;               // 0 or half-star steps up to 5
  std::string sortTitle;
  std::optional<MovieTvPlaylistEntry> playlist;
  std::string section, tagKind;  // scope of a tag or collection
  std::string role;
  bool cast = false, director = false, writer = false;
  std::optional<uint64_t> playCount;  // title detail, including repeat views
  std::optional<int64_t> progressChangedMs;  // UTC, only if the progress edit itself is dated
  bool favorite = false;
  bool playbackAllowed = true;  // viewer permission, independent of decoder support
};

struct MovieTvQuery {
  enum class Source { Library, Seasons, Episodes, Collections, Collection, Playlists, Playlist,
                      Person, Tag, Credits, Folder };
  Source source = Source::Library;
  std::string id;   // library, folder, show, season or list
  std::string sort;
  bool descending = false;
  std::map<std::string, std::vector<std::string>> filters;
  std::string section, tagKind, name;
  bool includeEpisodes = false;  // credits or genres opened from an episode
  static MovieTvQuery related(const MovieTvItem& item, bool includeEpisodes = false);
};

struct MovieTvStrings;
using MovieTvLabel = const char* MovieTvStrings::*;

struct MovieTvSort {
  std::string id, title;
  bool descending = false;  // default direction
  bool alphabetic = false;
  bool random = false;
  MovieTvLabel label = nullptr;  // translated here instead of using the server's title
};

struct MovieTvChoice {
  std::string id, title;
  MovieTvLabel label = nullptr;
};

struct MovieTvFilter {
  enum class Mode { One, Many, Toggle };
  std::string id, title;
  Mode mode = Mode::Many;
  MovieTvLabel label = nullptr;
  std::vector<MovieTvChoice> choices;  // empty: ask the server when opened
};

struct MovieTvLetter {
  std::string title;
  int count = 0;  // in ascending title order, with the current filters
};

struct MovieTvPage {
  int offset = 0, total = 0;
  std::vector<MovieTvItem> items;
  std::vector<MovieTvSort> sorts;
  std::vector<MovieTvFilter> filters;
};

struct MovieTvTrack {
  enum class Type { Video, Audio, Subtitle };
  Type type = Type::Video;
  std::string id, name, codec, language;
  std::optional<int> index;
  bool selected = false, external = false;
  bool onDemand = false;  // replaced by the viewer's next server search pick
  std::string reference;  // client-local subtitle reference
  std::string profile, transfer;  // codec profile and colour transfer, when known
  int bitDepth = 0, channels = 0, dolbyVisionProfile = 0;
  double fps = 0;
  std::string title;  // original track title, not the server's display label
  bool forced = false;
  std::optional<bool> hearingImpaired, visualImpaired;
  int bitrate = 0;  // this stream in bits/s, zero if unknown

  // From the server's label and its language in words, with the track's own title if the label
  // lacks it: "English (AAC Stereo) · Commentary". "German (Forced)" says enough by itself.
  void setName(const std::string& label, const std::string& spoken);
};

struct MovieTvPart {
  std::string id, name;  // basename only
  uint64_t bytes = 0;
  double duration = 0;
  std::vector<MovieTvTrack> tracks;
  std::string previewIndex;  // client reference, empty if no supported index
  std::string downloadRef;  // transient client reference for the original, never a credential
  std::string sourceId;  // when a file's source is distinct from the part's item id
  std::string container;
  int width = 0, height = 0, kbps = 0;  // this file's picture and total rate, zero if unknown
  std::vector<Chapter> chapters;  // file seconds before placement on the title timeline
  std::vector<TitleSegment> segments;  // file seconds, like chapters
};

struct MovieTvVersion {
  std::string id, container, video, audio, frameRate;
  int width = 0, height = 0, channels = 0, kbps = 0;
  double duration = 0;
  std::vector<MovieTvPart> parts;
  bool mvc = false;  // positive evidence for this version only
  bool canPlayOffline = false;  // native playback capability, independent of the server's download grant
  bool canDelete = false;  // transient grant for this exact version
};

struct MovieTvTitle {
  MovieTvItem item;
  std::string imdb, tmdb, tvdb, ageRating, studio;
  std::vector<std::string> genres;
  std::optional<double> critics, audience;  // out of ten
  std::vector<MovieTvVersion> versions;
  bool noDetails = false;  // no versions, because the server couldn't describe the files it has
  std::optional<MovieTvItem> nextEpisode;
  std::vector<MovieTvItem> people, tags;
  TitleTimeline timeline;
  // Empty for title-wide progress. Otherwise every version has its own
  // verified item. The navigation row above stays the one originally opened.
  std::map<std::string, MovieTvItem> playItems;
  [[nodiscard]] bool validPlayItems() const;
  // An empty id selects the requested item in a mapped title, or the first
  // cut if the server couldn't describe that item's file. A stale selection
  // returns nullptr, never a different cut.
  [[nodiscard]] const MovieTvVersion* version(const std::string& id) const;
  [[nodiscard]] const MovieTvItem* playItem(const MovieTvVersion& version) const;
};

struct MovieTvDeleteTarget {
  std::string server, row, item, version;  // opened row and selected physical item can differ
  bool operator==(const MovieTvDeleteTarget& other) const {
    return server == other.server && row == other.row && item == other.item && version == other.version;
  }
};

struct MovieTvDeletePlan {
  enum class Scope { Files, MatchingSidecars, PossibleFolder };
  MovieTvItem item;
  std::string version, part, video;  // exact server path, not the display basename
  uint64_t bytes = 0;
  Scope scope = Scope::Files;
  std::string folder;  // PossibleFolder only
  std::vector<std::string> otherFiles, sidecars;  // additional targets vs known companions
  std::string revision;  // library, membership, file validators and scope, not playback state
};

// Only the connection that supplied a review can consume it. Neither a
// command nor a retained button keeps that connection alive.
class MovieTvDeleteReview {
 public:
  const MovieTvDeleteTarget target;
  const MovieTvDeletePlan plan;

 private:
  friend class MovieTvAccess;
  std::weak_ptr<class MovieTvAccess> owner_;
  MovieTvDeleteReview(MovieTvDeleteTarget, MovieTvDeletePlan, std::weak_ptr<MovieTvAccess>);
  MovieTvDeleteReview(const MovieTvDeleteReview&) = delete;
};

using MovieTvReview = std::shared_ptr<MovieTvDeleteReview>;

struct MovieTvShelf {
  enum class Layout { Continue, RecentMovies, RecentShows, Posters, Wide, NextUp };
  Layout layout = Layout::Posters;
  std::string id, title;
  std::vector<MovieTvItem> items;
  MovieTvLabel label = nullptr;  // translated shelf or search group, otherwise use title
};

struct MovieTvLibrary {
  enum class Type { Movies, Shows, Videos, Folders, Mixed };
  Type type = Type::Movies;
  std::string id, title;
};

struct MovieTvHome {
  std::vector<MovieTvLibrary> libraries;
  std::vector<MovieTvShelf> shelves;
};

// A fresh title after a write or playback, and its parent when an episode
// changed the show's progress. The server decides the next episode.
struct MovieTvUpdate {
  MovieTvItem item;
  std::optional<MovieTvItem> show, nextEpisode;
  std::map<std::string, MovieTvItem> playItems;
  bool seriesWatchChanged = false;  // refresh episodes even when the aggregate flag stayed false
};

// The client classifies failures. Only the menu puts them into words.
struct MovieTvError {
  enum class Reason { Unreachable, Refused, Certificate, TooOld, WrongServer, InvalidAddress,
                      UseLink, NoServers, Expired, InvalidReply, SaveFailed, NoDirectPlay, NoVersions, NoDetails,
                      MultipleParts, PlaybackDenied, NoTranscode, VideoCopyFailed, OriginalRequired,
                      TrackUnavailable, ModeBlocked, RouteLimit, RouteUnsupported,
                      DeleteDenied, DeleteChanged, DeleteUnknown, WrongAccount, AccessDenied };
  Reason reason;
  std::string detail;  // required version or certificate host, never the response body
  bool connectFailed = false;  // setup could not establish a connection
};

template <typename T>
using MovieTvResult = std::variant<T, MovieTvError>;

// These calls block. A page worker or the player can fetch the same window.
struct MovieTvBrowse {
  using Cancel = const std::atomic<bool>&;
  std::function<MovieTvResult<MovieTvPage>(const MovieTvQuery&, int offset, int limit, Cancel)> page;
  std::function<MovieTvResult<MovieTvTitle>(const std::string& id, Cancel)> title;
  std::function<MovieTvResult<std::vector<MovieTvLetter>>(const MovieTvQuery&, Cancel)> letters;
  std::function<MovieTvResult<std::vector<MovieTvChoice>>(const MovieTvQuery&, const std::string&, Cancel)> choices;
  std::function<MovieTvResult<std::vector<MovieTvShelf>>(const std::string&, int, Cancel)> search;
  std::function<MovieTvResult<MovieTvReview>(const MovieTvDeleteTarget&, Cancel)> prepareDelete;
};

// Each cache worker gets its own fetcher. Offline downloads use it once.
struct MovieTvPictures {
  using Fetch = std::function<std::string(const std::string&, int, int, MovieTvBrowse::Cancel)>;
  std::function<Fetch()> worker;
  explicit operator bool() const { return bool(worker); }
  std::string operator()(const std::string& ref, int width, int height, MovieTvBrowse::Cancel cancel) const {
    return worker()(ref, width, height, cancel);
  }
};

// This is all the menu receives. Credentials and the addresses returned
// by the account service stay with the owner.
struct MovieTvView {
  struct SignedOut {};
  struct Probing {};
  struct Connected {
    std::shared_ptr<const MovieTvHome> home;
    // For the image workers. The client supplies the origin and headers.
    MovieTvPictures picture;
    MovieTvBrowse browse;
    std::shared_ptr<const MovieTvUpdate> update;
    std::vector<std::string> downloadSections;
    MovieTvRoute route = MovieTvRoute::Lan;
    bool noSegmentProviders = false;
    struct Deletion {
      enum class Stage { Pending, Reloading, Done, ReloadFailed };
      MovieTvDeleteTarget target;
      Stage stage;
      std::optional<MovieTvError> error;  // result of deletion, independent of the Home read
    };
    std::shared_ptr<const Deletion> deletion;
  };
  struct Away { MovieTvError error; };
  struct NeedsSignIn {};
  struct TooOld { std::string minimum; };
  using Connection = std::variant<SignedOut, Probing, Connected, Away, NeedsSignIn, TooOld>;
  struct Server {
    std::string id, service, name;
    Connection connection;
    uint64_t cleared = 0;  // Clear pictures, including while away
    std::shared_ptr<const StreamPreferences> preferences;
    MovieTvMode mode = MovieTvMode::Local;
    bool typed = false, shared = false;
    std::shared_ptr<const std::vector<StreamQuality>> presets;  // full list for settings, independent of the title
    std::string alias;
    MovieTvSkip skip;
    const std::string& displayName() const { return alias.empty() ? name : alias; }
  };

  struct Idle {};
  struct EditingAddress {};
  struct Linking {};
  struct Code {
    enum class Where { LinkSite, QuickConnect };
    std::string code;
    Where where = Where::LinkSite;
  };
  struct Nearby {
    struct Suggestion {
      std::string id, name;
      std::string address;  // display only, host and port; selection still uses the opaque ID
      std::string saved;  // a saved server on that machine, to hide the row; another account can still add it
    };
    std::string service;
    std::vector<Suggestion> choices;
  };
  struct Checked {
    std::string service, id, name;
    bool quickConnect = false;
    std::string loginName;  // only for the freshly checked saved machine
  };
  struct Choice {
    std::string id, name;
    bool shared = false;
    MovieTvMode minimum = MovieTvMode::Local;  // informs the choice, never changes it
    bool unreachable = false;  // the last attempt with this choice could not reach the server
    MovieTvMode mode = MovieTvMode::Local;  // selected first: the saved choice for a server linked again
    const std::string& displayName() const { return name; }
  };
  struct Choose {
    std::vector<Choice> servers;
    std::string preferred;  // open this choice for review; still requires confirmation
  };
  struct Added { std::string id; };
  using Setup = std::variant<Idle, EditingAddress, Nearby, Checked, Linking, Code, Choose, Added, MovieTvError>;
  Setup setup;
  struct Relink {
    std::string id;
    struct Form { std::string id, address; };  // fresh ID even when reopening the same saved row
    std::optional<Form> form;  // password form only, never an account-service offer
  };
  std::optional<Relink> relink;  // saved row targeted by this setup, absent for Add
  // First-run setup's search, apart from `setup`: one list per service that
  // can be searched, in the services' order, kept until the search is stopped.
  std::vector<Nearby> nearby;
  bool scanning = false;
  struct Open {
    MovieTvPlay play;
    std::optional<MovieTvError> error;  // pending until resolution fails or the player takes over
  };
  std::optional<Open> open;
  uint64_t opened = 0;  // successful handoffs to the player, including a replay
  std::vector<Server> servers;
  std::vector<MovieTvService> services;
  bool saveFailed = false;
  uint64_t revision = 0;
};
