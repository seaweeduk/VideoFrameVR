#pragma once

#include "movietv.h"
#include "open_request.h"
#include "playback_reporter.h"
#include "subtitle_search.h"
#include "track_choices.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

constexpr int kMaxStreamKbps = INT32_MAX / 1000;  // also fits a signed bitrate in bits/s

// A preset limits this version's total bitrate and optionally its picture
// height. A rate alone is a fixed choice, independent of Automatic's cap.
struct StreamQuality {
  static const StreamQuality Automatic, Original;
  constexpr StreamQuality() = default;
  static constexpr StreamQuality preset(int lines, int kbps) {
    return {Kind::Preset, lines, kbps};
  }

  int lines = 0, kbps = 0;
  bool isPreset() const { return kind_ == Kind::Preset; }
  bool valid() const;
  bool operator==(StreamQuality other) const {
    return kind_ == other.kind_ && lines == other.lines && kbps == other.kbps;
  }
  bool operator!=(StreamQuality other) const { return !(*this == other); }

 private:
  enum class Kind { Automatic, Original, Preset };
  Kind kind_ = Kind::Automatic;
  constexpr StreamQuality(Kind kind, int lines, int kbps) : lines(lines), kbps(kbps), kind_(kind) {}
};

inline constexpr StreamQuality StreamQuality::Automatic{};
inline constexpr StreamQuality StreamQuality::Original{Kind::Original, 0, 0};
using StreamPresets = std::vector<StreamQuality>;  // explicit choices in provider order

// Stable names for storage and the control socket, never UI labels.
std::string streamQualityName(StreamQuality quality);
std::optional<StreamQuality> streamQualityFromName(const std::string& name);
bool legacyStreamQuality(StreamQuality quality);

struct StreamPreferences {
  StreamQuality quality = StreamQuality::Automatic;
  int capKbps = 0;  // Automatic: 0 means no user cap
};

struct StreamSelection {
  StreamQuality quality = StreamQuality::Automatic;
  std::optional<std::string> audio;     // no id: server default
  std::optional<std::string> subtitle;  // no id: Off
};

enum class StreamMode { DirectPlay, Remux, AudioConversion, Transcode };

struct StreamOutput {
  StreamMode mode = StreamMode::DirectPlay;
  int width = 0, height = 0;  // delivered picture, zero if unknown
};

// Safe to retain in a button. IDs refer to the original, even if the
// player sees only one track. No file references or playback addresses.
struct StreamTrack {
  std::string id, name, language, codec;
  std::optional<int> index;  // original file only, never a command id
};

struct StreamChoices {
  std::vector<StreamQuality> qualities;
  std::vector<StreamTrack> audio, subtitles;
};

struct StreamView {
  uint64_t generation = 0;  // identifies this set of choices in this open
  StreamChoices choices;
  StreamSelection selected;               // accepted preference and tracks
  std::optional<StreamSelection> pending;  // latest request, through first picture
  std::optional<StreamOutput> playing;     // only once a picture has played

  struct Search {
    enum class Phase { Idle, Searching, Results, Fetching, Applying, Failed };
    uint64_t revision = 0;
    Phase phase = Phase::Idle;
    MovieTvAbilities::Subtitles native = MovieTvAbilities::Subtitles::None;
    bool direct = false;  // offered now, after applying the fallback policy
    std::string language;
    std::optional<SubtitleSearch::Source> source;
    std::optional<SubtitleSearch::Error> error;
    std::vector<StreamTrack> rows;  // local handles only, no provider references
    std::optional<StreamTrack> retained;  // still available after Off or a new search
    bool selected = false;
    std::string pending;
  };
  std::shared_ptr<const Search> search;
};

// Change just one choice. A second press can change a different one
// before the first reply arrives.
struct StreamChange {
  struct Audio { std::string id; };
  struct Subtitle { std::optional<std::string> id; };
  struct Search {
    enum class Action { Language, Native, Direct, Pick, Cancel };
    uint64_t revision;
    Action action;
    std::string value;  // supported language or local pick handle, otherwise empty
  };
  uint64_t generation;
  std::variant<StreamQuality, Audio, Subtitle, Search> value;
};

struct StreamSetting {
  struct Cap { int kbps; };
  std::string server;
  std::variant<StreamQuality, Cap> value;
};

// The server's full list gates new settings. Keep an old cap visible
// even if the current list no longer offers it. Off comes first.
bool streamSettingAllowed(const StreamPresets& presets, const StreamSetting& setting);
std::vector<int> streamCapOptions(const StreamPresets& presets, int savedKbps);

struct StreamRequest {
  enum class Reason { Open, Change, Wake, Rescue, MissedSeek, Part, Fallback };
  Reason reason = Reason::Open;
  std::string version, part;  // original version and destination part ids
  StreamSelection selection;
  // Chosen axes override the part's defaults. A chosen null subtitle
  // suppresses provider subtitles for Off, a browsed file or a search.
  bool audioChosen = false, subtitleChosen = false;
  int capKbps = 0;
  double position = 0;  // seconds in the original, including an explicit zero
  bool originalOnly = false;  // MVC, including a later decoder observation
  // Present once Automatic has used its one fallback. Keep the same
  // constraint on wake, track changes and decoder retries.
  std::optional<StreamMode> fallbackFrom;
  // Temporary ceiling within Automatic. Never a selection or a saved preference.
  StreamQuality adaptive = StreamQuality::Automatic;

  std::shared_ptr<const MovieTvVersion> sources;  // inventory that owns selection's ids
  TrackChoices restored;  // saved choices not superseded by a pick during this watch
  bool protectAudio = false;  // a subtitle-only switch must not change the server's sound
  bool viewerPick = false;  // this watch owns the on-demand subtitle, including while a pick is pending
  void chooseAudio(std::string id);
  void chooseSubtitle(std::optional<std::string> id);
};

std::optional<TrackChoice> streamTrackChoice(const StreamRequest& request,
                                             MovieTvTrack::Type type, const std::string& id);
std::optional<std::string> streamDefault(const MovieTvPart& part, MovieTvTrack::Type type);

// The last release may happen on the frame thread or a discarded worker.
// It releases a reader or enqueues a scoped stop. It never waits for I/O.
using StreamLease = std::shared_ptr<const void>;
using StreamStop = std::function<void(MovieTvBrowse::Cancel)>;
using StreamCleanup = std::function<StreamLease(StreamStop)>;

struct PreparedStream {
  StreamRequest request;
  PlayerLoad load;  // source and tracks belong to one another
  StreamOutput output;
  StreamChoices choices;
  StreamLease lease;
  double sourceKbps = 0;  // original for this part, bounded by the route
  std::shared_ptr<std::atomic<uint64_t>> received;  // Automatic with a direct reader or HLS bridge
  PlaybackReporter::Target target;
};

// One account, connection and title. The resolver blocks on a worker.
// connected() only checks the original connection and never blocks.
struct StreamProvider {
  std::string server;
  std::shared_ptr<const MovieTvVersion> version;  // ordered parts and original durations
  std::function<bool()> connected;
  std::function<MovieTvResult<PreparedStream>(const StreamRequest&, MovieTvBrowse::Cancel)> resolve;
  std::shared_ptr<const SubtitleSearch> subtitles;
};

// In transit only. The session retains the resolver separately so a
// later switch can release the initial input during the same watch.
struct StreamOpen {
  StreamProvider provider;
  PreparedStream initial;
};

// Shared by the initial lookup and later changes of input. A validated
// version has at least one part, with known boundaries if it has several.
std::optional<double> streamDuration(const MovieTvVersion& version, double itemDuration);
size_t streamPart(const MovieTvVersion& version, double position);
// The original file's title-time interval in a validated multipart version.
PlayerLoad::Part streamPartSpan(const MovieTvVersion& version, size_t i);
StreamChoices streamChoices(const MovieTvPart& part, std::vector<StreamQuality> qualities);
bool streamTarget(StreamRequest& request, const MovieTvVersion& version);
bool streamFallback(StreamRequest& request, StreamMode failed);
bool streamFallback(StreamRequest& request, MovieTvError::Reason failure);
