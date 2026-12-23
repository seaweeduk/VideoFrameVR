#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// DeoVR's Selection Scene JSON (what DeoVR reads from a site's /deovr): its
// lists of videos, with VideoFrameVR's own additions under the
// `videoframevr` key at each level. Nothing in it knows where the JSON came
// from; a video's details are deovr_details.h's.
namespace deovr {

// A row of a list.
struct Item {
  // `videoframevr.id`, else its address; unique in its list.
  std::string id;
  std::string title;
  std::string by, note;  // `videoframevr.by` and `.note`: who it is by, and a short line about it
  std::string picture;   // thumbnailUrl, an http(s) address; empty if none
  std::string details;   // video_url: its details' address; empty if none
  // A row that is a whole details object itself (with `path` or
  // `encodings`, as DeoVR allows) and no video_url: its JSON, for
  // readDetails().
  std::string own;
  double length = 0;  // videoLength, seconds; 0 when unknown or live
  bool live = false;
};

struct List {
  // Its `videoframevr.state`: shown with its rows, if it has any.
  enum class State : uint8_t {
    Ready,
    Loading,  // being fetched
    Needs,    // something to be done first (`message`)
    Failed,   // couldn't be fetched (`message`)
  };
  std::string id;  // `videoframevr.id`, else its name; unique among the lists
  std::string name;
  State state = State::Ready;
  std::string message;  // Needs's and Failed's sentence
  std::string empty;    // `videoframevr.empty`: what to say while it has no rows
  std::vector<Item> items;
};

struct Lists {
  std::optional<uint64_t> revision;  // `videoframevr.revision`
  std::vector<List> lists;           // in the order given
};

// A Selection Scene's lists; none if it isn't one, or it is larger than
// 8 MiB or nests deeper than 32. Of more than 64 lists or 500 rows in one,
// the first; what it doesn't know is ignored, a text longer than 2000
// bytes is cut.
std::optional<Lists> readLists(std::string_view json);

}  // namespace deovr
