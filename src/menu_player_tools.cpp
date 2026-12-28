// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_player_tools.h"

#include "menu_parts.h"
#include "track_names.h"

#include <algorithm>
#include <cctype>

std::string stripCodec(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
  return s;
}

std::string trackName(const Track& track, const Strings& t) {
  // A subtitle file named exactly as the video has only "srt" for a title, and its language is
  // guessed from the video's last word. An .idx file states its own.
  const auto& file = track.externalFile;
  const bool guessed = !track.title.empty() && track.title != "idx" &&
                       track.title == file.substr(file.rfind('.') + 1);
  const auto label = trackLabel(track.title, guessed ? "" : track.lang);
  return label.empty() ? std::string(t.track) + " " + std::to_string(track.id) : label;
}

std::string Menu::Impl::trackName(const Track& track) const { return ::trackName(track, text()); }

const Track* streamFileSubtitle(const StreamView& stream, const PlaybackState& playback) {
  if (!stream.playing || !streamTracks(stream) || stream.selected.subtitle ||
      (stream.search && stream.search->selected)) return nullptr;
  for (const auto& track : playback.tracks)
    if (track.type == "sub" && track.selected) return &track;
  return nullptr;
}

std::string streamTrackName(const StreamTrack& track, size_t number) {
  if (!track.name.empty()) return track.name;
  return track.language.empty() ? std::string(strings().track) + " " + std::to_string(number) : track.language;
}

std::string changingStreamText(const std::string& target) {
  std::string text = strings().changingStream;
  return text.replace(text.find("%s"), 2, target);
}

namespace {

bool mixedPictures(const StreamQualities& qualities) {
  const auto& sources = qualities.sources;
  return qualities.anyVr() &&
         std::any_of(sources.begin(), sources.end(), [](const StreamSource& s) { return s.flat(); });
}

std::string qualityLabel(const StreamSource& source, bool mixed) {
  const auto& t = strings();
  std::string label = std::to_string(source.lines) + "p" + (source.fps > 30 ? std::to_string(source.fps) : "");
  if (mixed && source.format) label += std::string(" ") + (source.flat() ? t.streamFlat : t.streamVr);
  return label;
}

std::string qualityTip(const MenuView& view) {
  const auto& t = strings();
  const std::string prefix = std::string(t.streamQuality) + ": ";
  if (const auto& s = view.stream) {
    if (s->choices.qualities.empty()) return {};
    if (!s->playing && s->pending) return prefix + changingStreamText(streamQualityText(s->pending->quality));
    auto text = prefix + streamQualityText(s->selected.quality);
    if (s->playing) text += "\n" + streamOutputText(*s->playing);
    if (s->pending && s->pending->quality != s->selected.quality)
      text += "\n" + changingStreamText(streamQualityText(s->pending->quality));
    return text;
  }
  if (const auto& q = view.streamQualities; q && q->sources.size() > 1)
    return prefix + qualityLabel(q->choose(view.streamHeight), mixedPictures(*q));
  return {};
}

// A search file has no server track id. Don't announce Off while that
// file is loading or being carried into a new quality.
bool pendingSearchFile(const StreamView& s) {
  return s.search && (!s.search->pending.empty() || (s.search->selected && s.pending && !s.pending->subtitle));
}

std::string streamTrackTip(const StreamView& s, bool audio, const Track* file = nullptr) {
  const auto& t = strings();
  const auto& tracks = audio ? s.choices.audio : s.choices.subtitles;
  if (audio && tracks.size() <= 1) return {};
  auto name = [&](const std::optional<std::string>& id) -> std::string {
    for (size_t i = 0; i < tracks.size(); ++i)
      if (tracks[i].id == id) return streamTrackName(tracks[i], i + 1);
    return audio ? t.sound.follow : t.off;
  };
  const auto& current = audio ? s.selected.audio : s.selected.subtitle;
  auto text = std::string(audio ? t.sound.group : t.subtitles) + ": ";
  if (!audio && s.search && s.search->selected && s.search->retained)
    text += streamTrackName(*s.search->retained, 1);
  else if (file) text += std::string(t.subtitleFromFile) + " · " + trackName(*file, t);
  else if (s.playing || !s.pending) text += name(current);
  if (!audio && s.search && !s.search->pending.empty()) {
    if (s.playing || s.search->selected) text += "\n";
    text += t.loading;
  } else if (s.pending && (audio || !pendingSearchFile(s))) {
    const auto& next = audio ? s.pending->audio : s.pending->subtitle;
    if (!s.playing) text += changingStreamText(name(next));
    else if (next != current) text += "\n" + changingStreamText(name(next));
  }
  return text;
}

struct TrackTips {
  std::string audio, subtitle;
  const Track* file = nullptr;
};

TrackTips trackTips(const MenuView& view) {
  if (view.photo) return {};
  if (view.stream && streamTracks(*view.stream)) {
    const auto* file = streamFileSubtitle(*view.stream, view.playback);
    return {streamTrackTip(*view.stream, true), streamTrackTip(*view.stream, false, file), file};
  }

  const auto& t = strings();
  const auto& p = view.playback;
  const Track* audio = nullptr;
  const Track* subtitle = nullptr;
  int audioTracks = 0;
  bool anySubtitles = false;
  for (const Track& track : p.tracks) {
    if (track.type == "audio") ++audioTracks;
    anySubtitles = anySubtitles || track.type == "sub";
    if (track.selected && track.type == "audio") audio = &track;
    if (track.selected && track.type == "sub") subtitle = &track;
  }
  TrackTips tips;
  if (audioTracks > 1) {
    tips.audio = audio ? audioFormat(p, *audio, t) : t.noAudio;
    if (audio) tips.audio += " (" + std::string(t.track) + " " + std::to_string(audio->id) + ")";
  }
  if (view.stream && view.stream->search && view.stream->search->selected)
    tips.subtitle = streamTrackTip(*view.stream, false);
  else if (anySubtitles || view.stream)
    tips.subtitle = std::string(t.subtitles) + ": " + (subtitle ? trackName(*subtitle, t) : t.off);
  return tips;
}

// Each press owns just one change. A dot means a picture has played.
auto choose(StreamChange change) {
  return [change = std::move(change)] { return changeStream(change); };
}

// Leave room for the delivered size and the pending change. A longer
// catalogue can page without narrowing any of the strip's targets.
constexpr size_t kStripItems = 3 * strip::kListRows;
constexpr size_t kQualityPage = kStripItems - 2;  // Back and More

template <typename Add>
void qualityItems(const MenuView& view, size_t& page, Add item) {
  const auto& t = strings();
  if (const auto& s = view.stream) {
    const auto& choices = s->choices.qualities;
    const bool paged = choices.size() > kStripItems;
    const size_t pages = paged ? (choices.size() + kQualityPage - 1) / kQualityPage : 1;
    page = std::min(page, pages - 1);
    const size_t first = page * kQualityPage;
    const size_t end = paged ? std::min(first + kQualityPage, choices.size()) : choices.size();
    for (size_t i = first; i < end; ++i) {
      const auto q = choices[i];
      const bool chosen = s->playing && q == s->selected.quality;
      std::string detail, tip;
      if (chosen) {
        detail = streamOutputText(*s->playing);
        // At three columns, keep the mode in the tooltip and on the
        // strip. Never shorten the chosen limit to fit it beside them.
        if (choices.size() > 2 * strip::kListRows && s->playing->height > 0) {
          tip = detail;
          detail = streamPictureText(*s->playing);
        }
      } else if (s->pending && q == s->pending->quality) {
        detail = t.loading;
      }
      item(streamQualityText(q), detail, chosen, choose({s->generation, q}), tip);
    }
    return;
  }
  const auto& qualities = *view.streamQualities;
  const auto& best = view.streamBest ? qualities.choose(view.streamHeight) : qualities.sources.front();
  const bool mixed = mixedPictures(qualities);
  item(t.bestQuality, qualityLabel(best, mixed), view.streamBest, command(MenuCommand::SetStreamHeight, 0));
  for (const auto& source : qualities.sources)
    item(qualityLabel(source, mixed), "", !view.streamBest && source.lines == view.streamHeight,
         command(MenuCommand::SetStreamHeight, source.lines));
}

template <typename Add>
void streamTrackItems(const StreamView& s, bool audio, const Track* file, Add item) {
  const auto& t = strings();
  const auto& tracks = audio ? s.choices.audio : s.choices.subtitles;
  const auto& current = audio ? s.selected.audio : s.selected.subtitle;
  const auto& target = s.pending ? *s.pending : s.selected;
  const auto& next = audio ? target.audio : target.subtitle;
  const bool changing = s.pending && (!s.playing || next != current);
  if (!audio) {
    const bool searched = s.search && s.search->selected;
    const bool turningOff = changing && !next && !pendingSearchFile(s);
    item(t.off, turningOff ? t.loading : "", s.playing && !current && !file && !searched,
         choose({s.generation, StreamChange::Subtitle{}}));
  }
  for (size_t i = 0; i < tracks.size(); ++i) {
    const auto& track = tracks[i];
    const bool pending = changing && next == track.id;
    const auto name = streamTrackName(track, i + 1);
    const auto codec = stripCodec(track.codec);
    const auto action = audio ? choose({s.generation, StreamChange::Audio{track.id}})
                              : choose({s.generation, StreamChange::Subtitle{track.id}});
    const auto tip = name + (codec.empty() ? "" : " · " + codec);
    const bool named = stripCodec(name).find(codec) != name.npos;  // "English (AAC Stereo)"
    item(name, pending ? t.loading : named ? "" : codec, s.playing && track.id == current, action,
         pending ? changingStreamText(tip) : tip, !pending);
  }
}

template <typename Add>
void trackItems(const MenuView& view, bool audio, const Track* file, Add item) {
  if (view.stream && streamTracks(*view.stream))
    return streamTrackItems(*view.stream, audio, file, item);
  const auto& tracks = view.playback.tracks;
  const bool searched = !audio && view.stream && view.stream->search && view.stream->search->selected;
  if (!audio) {
    const bool off = std::none_of(tracks.begin(), tracks.end(),
                                  [](const Track& t) { return t.type == "sub" && t.selected; });
    item(strings().off, "", off && !searched, command(MenuCommand::SelectSubtitle, 0));
  }
  for (const Track& track : tracks)
    if (track.type == (audio ? "audio" : "sub"))
      item(trackName(track, strings()), audio ? stripCodec(track.codec) : "", track.selected && !searched,
           command(audio ? MenuCommand::SelectAudio : MenuCommand::SelectSubtitle, static_cast<double>(track.id)));
}

}  // namespace

// Browsing this list is local. Only a press sends the generation and
// revision that produced the button, never an index into a newer list.
struct Menu::Impl::Strip::SubtitleList {
  using Pane = SubtitleNav::Pane;
  using Item = StripLayout::Item;
  using Search = StreamView::Search;
  using Phase = Search::Phase;
  using Native = decltype(Search::native);
  using Action = StreamChange::Search::Action;
  using Press = std::function<MenuCommand()>;

  SubtitleNav& nav;
  std::vector<Item>& items;
  const Strings& t = strings();
  const SubtitleSearchStrings& labels = t.subtitleSearch;

  Press show(Pane pane) {
    return [&nav = nav, pane] {
      nav.pane = pane;
      return MenuCommand{};
    };
  }

  Press send(const Search& search, Action action, std::string value = {}) {
    StreamChange change{nav.generation, StreamChange::Search{search.revision, action, std::move(value)}};
    return [&nav = nav, change = std::move(change), action] {
      if (action == Action::Language) nav.pane = Pane::Search;
      if (action == Action::Language || action == Action::Native || action == Action::Direct) nav.results = 0;
      return changeStream(change);
    };
  }

  // Keep the controls at both ends, even on the last page.
  void page(size_t& current, size_t before, size_t after) {
    if (items.size() <= kStripItems) {
      current = 0;
      return;
    }
    const size_t count = items.size() - before - after;
    const size_t perPage = kStripItems - before - after - 2;
    const size_t last = (count - 1) / perPage;
    current = std::min(current, last);
    const size_t first = current * perPage;
    items.erase(items.begin() + before + std::min(count, first + perPage), items.end() - after);
    items.erase(items.begin() + before, items.begin() + before + first);
    auto turn = [&](Icon icon, const char* label, size_t target) {
      const auto number = std::to_string(target + 1) + "/" + std::to_string(last + 1);
      items.push_back({icon, label, number, "", false, [&current, target] {
        current = target;
        return MenuCommand{};
      }});
    };
    if (current) turn(Icon::ChevronLeft, labels.previous, current - 1);
    if (current < last) turn(Icon::Chevron, labels.next, current + 1);
  }

  void languages(const Search& search) {
    items.push_back({Icon::ChevronLeft, t.back, "", "", false, show(Pane::Search)});
    bool found = false;
    for (int i = 1; i < languageCount(); ++i) {
      const auto code = subtitleLanguageCode(i);
      const bool selected = code == search.language;
      found |= selected;
      items.push_back({Icon::None, languageName(i), "", "", selected,
                       selected ? show(Pane::Search) : send(search, Action::Language, code)});
    }
    if (!found && !search.language.empty())
      items.push_back({Icon::None, search.language, "", "", true, show(Pane::Search)});
  }

  const char* status(const Search& search) const {
    using Error = SubtitleSearch::Error;
    switch (search.phase) {
      case Phase::Idle: return "";
      case Phase::Searching: return labels.searching;
      case Phase::Fetching: return labels.fetching;
      case Phase::Applying: return t.loading;
      case Phase::Results: return search.rows.empty() ? labels.empty : "";
      case Phase::Failed: break;
    }
    switch (search.error.value_or(Error::Failed)) {
      case Error::Unavailable: return labels.unavailable;
      case Error::Denied: return labels.denied;
      case Error::Expired: return labels.expired;
      case Error::Quota: return labels.quota;
      case Error::Failed: break;
    }
    return search.rows.empty() ? labels.failed : labels.loadFailed;
  }

  static bool busy(const Search& search) {
    return search.phase == Phase::Searching || search.phase == Phase::Fetching || search.phase == Phase::Applying;
  }

  void result(const Search& search, const StreamTrack& row, size_t number, bool loaded) {
    const bool chosen = loaded && search.selected;
    const bool pending = busy(search) && !row.id.empty() && row.id == search.pending;
    const auto name = streamTrackName(row, number);
    const auto codec = stripCodec(row.codec);
    const auto tip = name + (codec.empty() ? "" : " · " + codec);
    const std::string detail = pending ? status(search) : loaded ? labels.loaded : codec;
    Press press;
    if (chosen) press = show(Pane::Tracks);
    else if (!busy(search) && !row.id.empty() && (loaded || search.error != SubtitleSearch::Error::Expired))
      press = send(search, Action::Pick, row.id);
    items.push_back({Icon::None, name, detail, tip, chosen, std::move(press), !pending && !loaded});
  }

  void find(const Search& search) {
    std::string language = search.language;
    for (int i = 1; i < languageCount(); ++i)
      if (search.language == subtitleLanguageCode(i)) language = languageName(i);
    items.push_back({Icon::ChevronLeft, t.back, t.subtitles, "", false, show(Pane::Tracks)});
    items.push_back({Icon::Chevron, t.language, language, "", false, show(Pane::Languages)});
    const bool working = busy(search);
    auto destination = [&](const char* label, Action action, SubtitleSearch::Source source) {
      const auto icon = search.source != source ? Icon::Search
                      : search.phase == Phase::Failed ? Icon::Warning : Icon::Check;
      items.push_back({icon, label, "", "", false, working || language.empty() ? Press{} : send(search, action)});
    };
    if (search.native != Native::None)
      destination(labels.server, Action::Native, SubtitleSearch::Source::Server);
    if (search.direct) {
      destination(labels.direct, Action::Direct, SubtitleSearch::Source::Direct);
      items.push_back({Icon::Info, labels.sends, "", "", false, {}});
    }
    // Keep Cancel out of a slot that can become a fallback search.
    if (working || !search.rows.empty() || search.retained) items.resize(strip::kListRows - 1);
    const char* message = status(search);
    if (working)
      items.push_back({Icon::Close, t.cancel, message, "", false, send(search, Action::Cancel)});
    else if (*message)
      items.push_back({Icon::Info, message, "", "", false, {}});

    // Reserve column one for navigation and destinations.
    if (search.rows.empty() && !search.retained) return;
    items.resize(strip::kListRows);
    const bool matches = search.source && !search.rows.empty();
    if (matches && *search.source == SubtitleSearch::Source::Direct)
      items.push_back({Icon::Info, labels.download, "", "", false, {}});
    else if (matches && search.native == Native::Temporary)
      items.push_back({Icon::Info, labels.temporary, "", "", false, {}});
    const size_t before = items.size();
    bool retainedShown = false;
    if (matches) {
      for (size_t i = 0; i < search.rows.size(); ++i) {
        const auto& row = search.rows[i];
        const bool loaded = search.retained && search.retained->id == row.id;
        retainedShown |= loaded;
        result(search, row, i + 1, loaded);
      }
    }
    // A file from an older search goes last so replacing it won't move
    // another download under the pointer.
    if (search.retained && !retainedShown) result(search, *search.retained, 1, true);
    page(nav.results, before, 0);
  }

  template <typename Add>
  void layout(Impl& menu, StripLayout& strip, const Button& opener, const TrackTips& tracks, Add item) {
    const auto& stream = menu.view_.stream;
    const auto* search = stream ? stream->search.get() : nullptr;
    const bool offered = search && stream->generation && (search->native != Native::None || search->direct);
    const auto generation = offered ? stream->generation : 0;
    if (nav.generation != generation) nav = {Pane::Tracks, generation};
    if (offered && nav.pane != Pane::Tracks) {
      if (nav.pane == Pane::Languages) languages(*search);
      else find(*search);
      strip.list(opener, items, nav.pane == Pane::Languages);
      return;
    }

    trackItems(menu.view_, false, tracks.file, item);
    const size_t regular = items.size();
    // Search files are hidden from the player's track list even on Direct Play.
    if (offered && search->retained) result(*search, *search->retained, 1, true);
    item(std::string(t.subtitleFromFile) + " …", tracks.file ? menu.trackName(*tracks.file) : "", tracks.file, [&menu] {
      menu.openFiles(FileKind::Subtitle);
      return MenuCommand{};
    }, tracks.file ? tracks.subtitle : "", true);
    if (offered) {
      items.push_back({Icon::Search, labels.find, busy(*search) ? status(*search) : "", status(*search),
                       false, show(Pane::Search)});
      page(nav.tracks, 1, items.size() - regular);  // Off, file and search stay available
    }
    strip.list(opener, items, bool(stream));
  }
};

void Menu::Impl::layoutTools(StripLayout& strip) {
  const Strings& t = text();
  const PlaybackState& p = view_.playback;
  const auto quality = qualityTip(view_);
  const auto tracks = trackTips(view_);
  const bool chapters = stripChapters(p) && !view_.photo && !view_.live;
  const bool loop = !view_.photo && !view_.live && p.duration > 0;
  const bool stars = !view_.currentFile.empty() && !view_.recordless && !view_.photo && library_ &&
                     library_->available() && (!view_.streaming || current_.id);
  const bool chat = view_.chat.has_value(), chatShown = view_.chat.value_or(false);
  // With the stars, all that can be there need the smaller gap to clear
  // Previous: a video with chat is live, without chapters and a loop.
  const int tools = !quality.empty() + !tracks.audio.empty() + !tracks.subtitle.empty() + chapters + loop + chat + chatShown;
  const bool full = stars && tools >= 5;
  const double gap = full ? kit::kSpacePiece : strip::kButtonGap;
  double x = strip::kLeft;
  std::optional<Button> opener;
  auto listTool = [&](Icon icon, const std::string& tip, Dropdown d) {
    if (tip.empty()) return;
    Button& b = strip.round(x, icon, tip, [this, d] {
      if (d == Dropdown::StreamQuality) strip_.qualityPage = 0;
      if (d == Dropdown::Subtitles) strip_.subtitles = {};
      openList_.toggle(d);
      return MenuCommand{};
    }, openList_.is(d));
    b.opens = d;
    if (openList_.is(d)) opener = b;
    x += b.w + gap;
  };
  x += strip.round(x, Icon::Recenter, t.recenter, command(MenuCommand::Recenter)).w + gap;
  if (stars) {
    Button& rating = strip.stars(x, view_.currentFile, current_.rating);
    if (view_.streaming) rating.ratingVideo = current_.id;
    x += StripLayout::kStarsW + gap;
  }
  listTool(Icon::StreamQuality, quality, Dropdown::StreamQuality);
  listTool(Icon::Audio, tracks.audio, Dropdown::Audio);
  listTool(Icon::Subtitles, tracks.subtitle, Dropdown::Subtitles);
  if (chat)
    x += strip.round(x, Icon::Chat, chatShown ? t.chat.hide : t.chat.show, command(MenuCommand::ToggleChat), chatShown).w + gap;
  if (chatShown) listTool(Icon::TextSize, t.chat.textSize, Dropdown::ChatTextSize);
  if (chapters)
    listTool(Icon::Chapters,
             std::string(t.chapter) + " " + std::to_string(std::max(0, p.chapter) + 1) + "/" +
                 std::to_string(p.chapters.size()), Dropdown::Chapters);
  if (loop) {
    const char* tip = !p.loopStart ? t.tipLoopFrom : !p.loopEnd ? t.tipLoopTo : t.tipLoopOff;
    strip.round(x, Icon::LoopPart, tip, command(MenuCommand::CycleLoop), stripLoopSet(p));
  }
  if (!opener) return;
  std::vector<StripLayout::Item> items;
  auto item = [&](const std::string& label, const std::string& sub, bool chosen,
                  std::function<MenuCommand()> action, const std::string& tooltip = "", bool optionalDetail = false) {
    auto press = [this, action = std::move(action)] {
      openList_.close();
      return action();
    };
    items.push_back({Icon::None, label, sub, tooltip, chosen, std::move(press), optionalDetail});
  };
  if (openList_.is(Dropdown::StreamQuality)) {
    qualityItems(view_, strip_.qualityPage, item);
    if (view_.stream && view_.stream->choices.qualities.size() > kStripItems) {
      const auto count = view_.stream->choices.qualities.size();
      auto turn = [&](Icon icon, const char* label, size_t page) {
        items.push_back({icon, label, "", "", false, [this, page] {
          strip_.qualityPage = page;
          return MenuCommand{};
        }});
      };
      if (strip_.qualityPage) turn(Icon::ChevronLeft, t.back, strip_.qualityPage - 1);
      if ((strip_.qualityPage + 1) * kQualityPage < count)
        turn(Icon::Chevron, t.movieTv.more, strip_.qualityPage + 1);
    }
  } else if (openList_.is(Dropdown::Chapters)) {
    // Up to 15 chapters around the current one.
    const int count = static_cast<int>(p.chapters.size());
    const int first = std::clamp(p.chapter - 7, 0, std::max(0, count - 15));
    for (int i = first; i < std::min(count, first + 15); ++i) {
      const Chapter& c = p.chapters[i];
      item(std::to_string(i + 1) + "." + (c.title.empty() ? "" : "  " + c.title),
           formatTime(c.time), i == p.chapter, command(MenuCommand::SeekTo, c.time));
    }
  } else if (openList_.is(Dropdown::ChatTextSize)) {
    // It stays open, to compare them on the tablet.
    for (const int size : kChatTextSizes)
      items.push_back({Icon::None, std::to_string(size) + " %", "", "", size == view_.chatTextSize,
                       command(MenuCommand::SetChatTextSize, size)});
  } else if (openList_.is(Dropdown::Subtitles)) {
    Strip::SubtitleList{strip_.subtitles, items}.layout(*this, strip, *opener, tracks, item);
    return;
  } else {
    trackItems(view_, true, tracks.file, item);
  }
  strip.list(*opener, items, view_.stream && !openList_.is(Dropdown::Chapters));
}
