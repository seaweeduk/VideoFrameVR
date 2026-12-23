#include "menu_movietv.h"

#include "menu_movietv_settings.h"
#include "menu_parts.h"
#include "menu_style.h"
#include "movietv_film.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <utility>

namespace {

using Kind = ImageCache::Kind;

void append(std::string& text, const std::string& value, const char* separator = " · ") {
  if (value.empty()) return;
  if (!text.empty()) text += separator;
  text += value;
}

std::string upper(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}

std::string resolution(const MovieTvVersion& v) {
  if (v.width <= 0 || v.height <= 0) return {};
  return std::to_string(v.width) + " × " + std::to_string(v.height);
}

std::string sound(const MovieTvVersion& v, const Strings& t) {
  std::string audio = upper(v.audio);
  if (v.channels > 0) {
    char channels[64];
    std::snprintf(channels, sizeof(channels), t.info.channels, v.channels);
    append(audio, channels, " ");
  }
  return audio;
}

std::string fileSize(const MovieTvVersion& v) {
  uint64_t total = 0;
  for (const auto& part : v.parts) {
    if (!part.bytes) return {};
    total += part.bytes;
  }
  return sizeText(total);
}

std::string fileNames(const MovieTvVersion& v) {
  std::string names;
  for (const auto& part : v.parts) append(names, part.name, "\n");
  return names;
}

std::string episode(const MovieTvItem& item) {
  if (item.type != MovieTvItem::Type::Episode) return {};
  std::string name = item.showTitle;
  append(name, "S" + std::to_string(item.season) + " E" + std::to_string(item.episode));
  return name;
}

std::string downloadName(const MovieTvItem& item) {
  std::string name = episode(item);
  append(name, item.title);
  return name;
}

std::string downloadVersion(const MovieTvVersion& version) {
  std::string name = resolution(version);
  append(name, fileNames(version));
  return name.empty() ? version.id : name;
}

struct VersionLabel {
  std::string name, details, files;
};

// Use the first fact that identifies each copy. Compare the displayed
// sizes, since two different byte counts can both read "4.2 GB".
std::vector<VersionLabel> versionLabels(const MovieTvTitle& title, const Strings& t) {
  using Facts = std::array<std::string, 4>;
  std::vector<Facts> rows;
  std::array<std::map<std::string, int>, 4> counts;
  for (const auto& v : title.versions) {
    rows.push_back({resolution(v), sound(v, t), fileSize(v), v.parts.empty() ? "" : v.parts.front().name});
    for (size_t i = 0; i < counts.size(); ++i) ++counts[i][rows.back()[i]];
  }
  std::vector<VersionLabel> labels;
  for (const auto& row : rows) {
    auto& label = labels.emplace_back();
    for (size_t i = 0; i < counts.size(); ++i) {
      if (row[i].empty() || counts[i][row[i]] != 1) continue;
      label.name = row[i];
      break;
    }
    if (label.name.empty()) {
      label.name = std::string(t.movieTv.version) + " " + std::to_string(labels.size());
      label.details = label.name;
    }
    for (size_t i = 0; i < 3; ++i) append(label.details, row[i]);
    label.files = fileNames(title.versions[labels.size() - 1]);
  }
  return labels;
}

std::string scores(const MovieTvTitle& title, const MovieTvStrings& t) {
  std::string line;
  auto add = [&](const char* label, std::optional<double> rating) {
    if (!rating) return;
    char value[32];
    std::snprintf(value, sizeof(value), "%.1f/10", *rating);
    append(line, std::string(label) + "  " + value, "     ");
  };
  add(t.critics, title.critics);
  add(t.audience, title.audience);
  return line;
}

struct Tracks {
  std::string first, all;
  int count = 0;

  void add(const MovieTvTrack& track) {
    std::string name = track.name;
    if (name.empty()) {
      name = track.language;
      append(name, upper(track.codec));
    }
    if (name.empty()) return;
    if (first.empty() || track.selected) first = name;
    append(all, name, "\n");
    ++count;
  }

  std::string summary() const {
    return count > 1 ? first + "  +" + std::to_string(count - 1) : first;
  }
};

}  // namespace

std::string Menu::Impl::MovieTvPages::offlinePicture(const Offline::Download& d) {
  if (!d.present()) return {};
  const auto poster = d.movie->posterPath(d.root);
  return poster.empty() ? d.path : poster;
}

void Menu::Impl::MovieTvPages::offlineRow(Impl& m, Button& row, const Offline::Download& d) {
  const auto& copy = *d.movie;
  row.label = downloadName(copy.item);
  row.byline = resolution(copy.version);
  if (row.byline.empty()) row.byline = fileNames(copy.version);
  row.tooltip = row.label + "\n" + downloadVersion(copy.version);
  const auto& view = *m.view_.movieTv;
  for (const auto& server : view.servers) {
    if (server.id != copy.server) continue;
    auto name = movieTvServerName(view, server);
    // Unlike navigation, Offline has no separate service label.
    if (std::any_of(view.servers.begin(), view.servers.end(), [&](const auto& other) {
          return other.service != server.service && other.displayName() == server.displayName();
        })) {
      for (const auto& service : view.services)
        if (service.id == server.service) append(name, service.name);
    }
    if (name == server.displayName()) append(row.byline, name);
    else row.byline = name + " · " + row.byline;
    append(row.tooltip, name, "\n");
    break;
  }
  if (const auto* failed = std::get_if<Offline::Failed>(&d.state);
      failed && failed->why == Offline::Failure::TrackUnavailable)
    append(row.tooltip, m.text().offline.failedSubtitles, "\n");
  if (row.thumbPath.empty()) row.icon = Icon::Video;
  row.selected = copy.locator() == m.view_.currentFile;
  row.action = [&m, play = copy.play(), present = d.present()] {
    if (!present) return MenuCommand{};
    m.played_.from = m.page_;
    MenuCommand c{MenuCommand::PlayMovieTv};
    auto movie = std::make_shared<MovieTvPlay>(play);
    movie->offlineOnly = true;
    c.movie = std::move(movie);
    return c;
  };
}

// A film has a line of its own. A show shares the line with its facts,
// which stop just before the label's left edge.
double Menu::Impl::MovieTvPages::titleRating(Impl& m, const MovieTvItem& item, double x, double y,
                                            bool alignRight) {
  const char* label = m.text().movieTv.yourRating;
  const double lead = m.textWidth(label, kHintSize, false) + kit::kSpace;
  if (alignRight) x -= lead + kRatingW;
  m.addLabel(x, y, lead, kit::kGroupTitle, label, kHintSize, true);
  auto stars = m.ratingButton(item.id, item.userRating, kBrowser, x + lead, y, kRatingW / 5, kit::kGroupTitle);
  stars.ratingCommand = rate;
  m.buttons_.push_back(std::move(stars));
  return x;
}

Menu::Impl::Button& Menu::Impl::MovieTvPages::watchedButton(Impl& m, const MovieTvItem& item, bool all) {
  const auto& t = m.text().movieTv;
  auto& b = m.buttons_.emplace_back();
  b.panel = kBrowser;
  b.part = PartKind::Dialog;
  b.label = item.watched ? (all ? t.allWatched : t.watched) : (all ? t.markAllWatched : t.markWatched);
  b.tooltip = item.watched ? (all ? t.markAllUnwatched : t.markUnwatched) : b.label;
  b.latched = item.watched;
  if (item.watched) b.icon = Icon::Check;
  b.fontSize = kit::kRowSize;
  b.h = kit::kDialogButtonH;
  b.w = m.textWidth(b.label, b.fontSize, false) + 2 * kButtonPadX + (item.watched ? kit::kGroupTitle : 0);
  b.action = [&m, id = item.id, watched = !item.watched] { return mark(m, id, watched); };
  return b;
}

// Measure in page coordinates first. A long summary, the version list
// and expanded tracks all contribute to the same scroll extent.
struct Menu::Impl::MovieTvPages::TitleLayout {
  Impl& m;
  MovieTvFilm& film;
  const Strings& t = m.text();
  const MovieTvStrings& labels = t.movieTv;
  const MovieTvTitle& title = film.title;
  const MovieTvVersion* version = film.version();
  const double top = m.list_.top + kit::kSpace;
  const double right = m.list_.right - kScrollbarRoom - kit::kSpace;
  const double left = m.list_.left + kit::kSpace + kTitlePosterW + kit::kSpaceWide;
  const double fileX = right - kFileDetailsW;
  const double width = fileX - kit::kSpaceWide - left;

  Button& text(double x, double y, double w, const std::string& value, int size, bool dim = false,
               bool bold = false, bool file = false) {
    // Even one character per line fits. Measure with the same fonts and
    // paragraph breaks as the drawing, including fallback fonts.
    const int limit = static_cast<int>(value.size()) + 1;
    auto* layout = m.textLayout(m.canvases_[kMain].cr(), value, size, bold, w, limit, false, file);
    int h;
    pango_layout_get_pixel_size(layout, nullptr, &h);
    auto& b = m.addLabel(x, y, w, h, value, size, dim, pango_layout_get_line_count(layout));
    if (bold || file) {
      b.fileName = file;
      b.staticText = false;
      b.part = PartKind::List;
      b.look = static_cast<int>(ListLook::None);  // drawn with the art in drawTitle()
    }
    return b;
  }

  Button& button(double x, double y, double w, const std::string& label) {
    auto& b = m.buttons_.emplace_back();
    b.panel = kBrowser;
    b.part = PartKind::Dialog;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = kit::kDialogButtonH;
    b.label = label;
    return b;
  }

  double description() {
    const auto& item = title.item;
    const int size = m.textWidth(item.title, kFilmSize, true) > width ? kLongFilmSize : kFilmSize;
    double y = top + text(left, top, width, item.title, size, false, true).h;
    std::string facts = episode(item);
    if (item.type == MovieTvItem::Type::Video && !item.date.empty()) facts = item.date;
    else if (item.year > 0) append(facts, std::to_string(item.year));
    append(facts, title.ageRating);
    const double duration = version && version->duration > 0 ? version->duration : item.duration;
    if (duration > 0) append(facts, formatTime(duration));
    append(facts, title.studio);
    if (!facts.empty()) y += text(left, y, width, facts, kit::kRowSize, true).h;
    const auto ratings = scores(title, labels);
    if (!ratings.empty()) {
      y += kit::kSpaceTight;
      y += text(left, y, width, ratings, kHintSize).h;
    }
    if (abilities(m).ratings && !item.id.empty()) {
      y += kit::kSpaceTight;
      titleRating(m, item, left, y, false);
      y += kit::kGroupTitle;
    }
    if (!item.summary.empty()) {
      y += kit::kSpace;
      y += text(left, y, width, item.summary, kit::kRowSize).h;
    }
    return y + kit::kSpaceEdge;
  }

  static bool downloadable(const Impl& m, const MovieTvFilm& page) {
    const auto* v = page.version();
    if (!v || !v->canPlayOffline || v->parts.size() != 1 || !downloadsAllowed(m, page.title.item.section))
      return false;
    const auto& part = v->parts.front();
    const auto& versions = page.title.versions;
    return !part.id.empty() && !part.name.empty() && part.bytes && !part.downloadRef.empty() &&
           std::count_if(versions.begin(), versions.end(), [v](const auto& x) { return x.id == v->id; }) == 1;
  }

  double download(double y) {
    if (!m.offline_ || !version || version->id.empty() || title.item.id.empty()) return y;
    MovieTvPlay play{state(m).serverId, title.item.id, version->id};
    if (const auto* copy = m.offline_->findMovie(play)) {
      m.addOfflineBox({}, fileX, y, kFileDetailsW, info::kOfflineH, copy->id);
      return y + info::kOfflineH;
    }
    if (!downloadable(m, film)) return y;
    auto& b = button(fileX, y, kFileDetailsW, t.offline.download);
    b.icon = Icon::Download;
    b.fontSize = kit::kRowSize;
    append(b.label, fileSize(*version));
    b.tooltip = downloadVersion(*version);
    b.action = [&menu = m, play] {
      // The stack can change during a drag. Take a snapshot only on
      // release, and keep that exact choice through the drive dialogs.
      auto& st = state(menu);
      const auto* page = std::get_if<MovieTvFilm>(&st.stack.top().screen);
      if (!page || st.serverId != play.server || page->title.item.id != play.item ||
          !downloadable(menu, *page) || page->version()->id != play.version || menu.offline_->findMovie(play))
        return MenuCommand{};
      OfflineAsk ask;
      ask.name = downloadName(page->title.item);
      append(ask.name, downloadVersion(*page->version()));
      ask.size = page->version()->parts.front().bytes;
      ask.enqueue = [&menu, play, title = page->title](const auto& root) {
        menu.services_.addMovie(play, title, root);
      };
      return menu.chooseDrive(std::move(ask));
    };
    return y + b.h;
  }

  double fileActions(double y) {
    y = download(y);
    if (!abilities(m).deletion) return y;
    const auto target = film.deleteTarget(state(m).serverId);
    const auto* s = server(m, m.view_);
    const auto* active = s ? std::get_if<MovieTvView::Connected>(&s->connection) : nullptr;
    if (!target || !active || !active->browse.prepareDelete) return y;
    y += kit::kSpaceWide;
    using Stage = MovieTvView::Connected::Deletion::Stage;
    if (active->deletion && active->deletion->stage == Stage::Pending) {
      if (active->deletion->target.item != target->item) return y;
      return y + text(fileX, y, kFileDetailsW, t.deletion.deleting, kit::kRowSize).h;
    }
    auto& b = button(fileX, y, kFileDetailsW, std::string(labels.deleteFromServer) + "…");
    b.dangerHover = true;
    b.icon = Icon::Trash;
    b.fontSize = kit::kRowSize;
    b.action = [&menu = m, id = *target] {
      auto& st = state(menu);
      if (st.serverId == id.server) {
        st.stack.review(id, menu.list_.offset + menu.list_.fraction);
        changed(menu);
      }
      return MenuCommand{};
    };
    return y + b.h;
  }

  double review() {
    const double x = m.list_.left + kit::kSpaceWide;
    double y = top;
    auto line = [&](const std::string& value, bool bold = false) {
      y += text(x, y, right - x, value, kit::kRowSize, false, bold).h + kit::kSpaceTight;
    };
    auto file = [&](const std::string& value) {
      y += text(x, y, right - x, value, kit::kRowSize, false, false, true).h + kit::kSpaceTight;
    };
    const auto* selected = std::get_if<MovieTvReview>(&film.deletion);
    if (auto* error = std::get_if<MovieTvError>(&film.deletion)) line(movieTvErrorText(*error), true);
    else if (!selected) line(labels.loading);
    else {
      const auto& p = (*selected)->plan;
      const auto* s = server(m, m.view_);
      if (!s) return y;
      for (const auto& service : m.view_.movieTv->services)
        if (service.id == s->service) line(service.name + " · " + movieTvServerName(*m.view_.movieTv, *s), true);
      auto name = downloadName(p.item);
      if (p.item.year > 0) append(name, std::to_string(p.item.year));
      line(name, true);
      std::string cut = labels.version;
      append(cut, resolution(*version));
      append(cut, upper(version->video));
      append(cut, fileSize(*version));
      line(cut);
      y += kit::kSpace;
      line(labels.deleteEffect, true);
      if (p.scope == MovieTvDeletePlan::Scope::PossibleFolder) {
        line(labels.deleteFolder, true);
        file(p.folder);
      }
      file(p.video);
      for (const auto& path : p.otherFiles) file(path);
      if (p.scope == MovieTvDeletePlan::Scope::MatchingSidecars) line(labels.deleteMatching);
      if (!p.sidecars.empty()) line(labels.deleteCompanions);
      for (const auto& path : p.sidecars) file(path);
    }
    y += kit::kSpaceEdge;
    auto& cancel = button(x, y, kFileDetailsW, t.cancel);
    cancel.action = [&menu = m] { return closeReview(menu); };
    if (selected) {
      // Both choices sit clear of the opener in the right column.
      auto& go = button(x + kFileDetailsW + kit::kSpaceWide, y, kFileDetailsW, labels.deleteFromServer);
      go.icon = Icon::Trash;
      go.fontSize = kit::kRowSize;
      go.danger = true;
      go.action = [&menu = m, review = *selected] { return closeReview(menu, review); };
    }
    return y + kit::kDialogButtonH;
  }

  double details() {
    if (!version) return top;
    const auto& v = *version;
    std::string picture = resolution(v);
    append(picture, upper(v.video));
    append(picture, v.frameRate);
    std::string format = upper(v.container);
    if (v.kbps > 0) append(format, std::to_string(v.kbps) + " kb/s");
    append(format, fileSize(v));
    const auto names = fileNames(v);
    Tracks audio, subtitles;
    for (const auto& part : v.parts) {
      for (const auto& track : part.tracks) {
        if (track.type == MovieTvTrack::Type::Audio) audio.add(track);
        if (track.type == MovieTvTrack::Type::Subtitle) subtitles.add(track);
      }
    }
    const auto fallback = sound(v, t);
    const bool onlyNames = picture.empty() && format.empty() && fallback.empty() && !audio.count &&
                           !subtitles.count;
    if (onlyNames && names.empty()) return fileActions(top);
    const bool expand = audio.count > 1 || subtitles.count > 1 || (!names.empty() && !onlyNames);
    const double toggleW = expand ? 2 * kit::kSpace + std::max(m.textWidth(labels.more, kHintSize, false),
                                                             m.textWidth(labels.less, kHintSize, false)) : 0;
    auto& heading = text(fileX, top, kFileDetailsW - toggleW, labels.fileDetails, kHintSize, true, true);
    heading.y += (kit::kGroupTitle - heading.h) / 2;
    if (expand) {
      auto& b = button(right - toggleW, top, toggleW, film.more ? labels.less : labels.more);
      b.h = kit::kGroupTitle;
      b.bare = b.on = true;
      b.fontSize = kHintSize;
      b.action = [&page = film] {
        page.more = !page.more;
        return MenuCommand{};
      };
    }
    double y = top + kit::kGroupTitle + kit::kSpaceTight;
    double keyW = 0;
    for (const char* key : {t.info.video, t.sound.group, t.subtitles, t.format, t.info.file})
      keyW = std::max(keyW, m.textWidth(key, kHintSize, false) + 2);
    auto row = [&](const char* key, const std::string& value) {
      if (value.empty()) return;
      const double valueX = fileX + keyW + kit::kSpace;
      const double h = text(fileX, y, keyW, key, kHintSize, true).h;
      y += std::max(h, text(valueX, y, right - valueX, value, kHintSize).h) + kit::kSpace;
    };
    row(t.info.video, picture);
    row(t.sound.group, !audio.count ? fallback : film.more ? audio.all : audio.summary());
    row(t.subtitles, film.more ? subtitles.all : subtitles.summary());
    row(t.format, format);
    if (film.more || onlyNames) row(t.info.file, names);
    return fileActions(y);
  }

  double actions(double y) {
    const auto& item = title.item;
    const auto& open = m.view_.movieTv->open;
    const bool here = open && !open->play.offlineOnly && open->play.server == state(m).serverId &&
                      open->play.item == item.id && version && open->play.version == version->id;
    double x = left;
    auto place = [&](Button& b, double gap) {
      if (x > left) x += gap;
      if (x + b.w > left + width) {
        x = left;
        y += kit::kDialogButtonH + kit::kSpaceTight;
      }
      b.x = x;
      b.y = y;
      x += b.w;
    };
    if (!version || version->parts.empty() || item.id.empty() || version->id.empty()) {
      y += text(x, y, width, labels.noVersions, kit::kRowSize).h + kit::kSpace;
    } else {
      // Keep the other start choice and the version picker under the pointer.
      const double loading = m.textWidth(labels.loading, kit::kRowSize, false);
      auto start = [&](const std::string& label, bool fromStart) {
        const bool busy = here && !open->error && open->play.fromStart == fromStart;
        const double w = m.textWidth(label, kit::kRowSize, false) + (fromStart ? 0 : kit::kGroupTitle);
        auto& b = button(x, y, std::max(w, loading) + 2 * kit::kSpaceEdge, busy ? labels.loading : label);
        b.primary = !fromStart;
        if (b.primary && !busy) b.icon = Icon::Play;
        b.action = [&menu = m, id = item.id, file = version->id, fromStart] {
          return play(menu, id, file, fromStart);
        };
        place(b, kit::kSpaceTight);
      };
      if (item.position > 0) {
        start(std::string(labels.resume) + "  " + formatTime(item.position), false);
        start(labels.fromStart, true);
      } else {
        start(labels.play, false);
      }
    }
    const size_t picker = m.buttons_.size();
    std::vector<VersionLabel> versions;
    if (version && title.versions.size() > 1) {
      versions = versionLabels(title, t);
      const auto& name = versions[film.selected].name;
      const double want = m.textWidth(name, kit::kRowSize, false) + 2 * kit::kSpace + kVersionCaretRoom;
      auto& b = button(x, y, std::min(want, width), name);
      place(b, kit::kSpaceEdge);
      b.part = PartKind::Select;
      b.latched = film.choosing;
      b.tooltip = std::string(labels.version) + " · " + name;
    }
    if (abilities(m).watched && !item.id.empty()) place(watchedButton(m, item, false), kit::kSpaceEdge);
    if (x > left) y += kit::kDialogButtonH;
    if (here && open->error) {
      constexpr double lampW = 24;
      y += kit::kSpace;
      auto& status = text(left, y, width - lampW, movieTvErrorText(*open->error), kHintSize);
      status.w += lampW;
      status.lamp = static_cast<int>(Lamp::Failed);
      y += status.h;
    }
    if (versions.empty()) return y;
    m.buttons_[picker].action = [&page = film, &list = m.list_, y] {
      page.choosing = !page.choosing;
      // Reveal choices below the last action, even when Watched wrapped.
      const double reveal = (y + 2 * kScrollStep - list.bottom) / kScrollStep;
      if (page.choosing && reveal > list.offset + list.fraction) list.setPosition(reveal);
      return MenuCommand{};
    };
    return film.choosing ? choices(y, versions) : y;
  }

  double choices(double y, const std::vector<VersionLabel>& versions) {
    const double textX = left + kit::kSpace + strip::kTabIcon + strip::kTabIconGap;
    const double room = left + width - kit::kSpace - textX;
    const double opener = std::max(0.0, (y - top - 2 * kit::kDialogButtonH) / kScrollStep);
    for (size_t i = 0; i < versions.size(); ++i) {
      const auto& label = versions[i];
      y += kit::kSpaceTight;
      const size_t index = m.buttons_.size();
      auto& b = button(left, y, width, "");
      b.part = PartKind::Tab;
      b.icon = i == film.selected ? Icon::Check : Icon::Layers;
      b.latched = i == film.selected;
      b.fontSize = kit::kRowSize;
      b.action = [&page = film, &list = m.list_, opener, i] {
        page.choose(i);
        if (list.offset + list.fraction > opener) list.setPosition(opener);
        return MenuCommand{};
      };
      double h = kit::kSpaceTight;
      if (!label.details.empty()) h += text(textX, y + h, room, label.details, kit::kRowSize).h;
      if (!label.files.empty())
        h += text(textX, y + h, room, label.files, label.details.empty() ? kit::kRowSize : kit::kNoteSize,
                  !label.details.empty()).h;
      h = std::max(h + kit::kSpaceTight, kit::kDialogButtonH);
      m.buttons_[index].h = h;
      y += h;
    }
    return y;
  }
};

void Menu::Impl::MovieTvPages::layoutTitle(Impl& m, MovieTvFilm& film) {
  auto& list = m.list_;
  const size_t begin = m.buttons_.size();
  TitleLayout layout{m, film};
  double bottom;
  if (film.reviewing()) bottom = layout.review();
  else {
    titleArt(m, film.title.item);
    const double actionsEnd = layout.actions(layout.description());
    const double tagsEnd = titleTags(m, film.title, layout.left, actionsEnd, layout.left + layout.width);
    const double mainEnd = std::max({layout.top + kTitlePosterH, tagsEnd, layout.details()});
    bottom = filmPeople(m, film.title, mainEnd);
  }
  const double view = list.bottom - list.top;
  const double extra = std::max(0.0, bottom + kit::kSpaceEdge - list.bottom);
  list.rowHeight = kScrollStep;
  list.rows = static_cast<int>(view / kScrollStep);
  list.count = list.rows + static_cast<int>(std::ceil(extra / kScrollStep));
  int first, end;
  m.clampScroll(list.count, list.rows, first, end);
  for (size_t i = begin; i < m.buttons_.size(); ++i) {
    auto& b = m.buttons_[i];
    b.scrolls = true;
    b.y -= (list.offset + list.fraction) * kScrollStep;
  }
  m.addScrollbar();
}

// Like cards, these boxes carry the picture keys for a partial redraw when
// the worker finishes. The backdrop and poster move with the text.
void Menu::Impl::MovieTvPages::titleArt(Impl& m, const MovieTvItem& item) {
  auto& st = state(m);
  auto add = [&](Kind kind, const std::string& ref, double inset, double w, double h) {
    auto& b = m.buttons_.emplace_back();
    b.panel = kBrowser;
    b.part = PartKind::List;
    b.look = static_cast<int>(ListLook::None);
    b.x = m.list_.left + inset;
    b.y = m.list_.top + inset;
    b.w = w;
    b.h = h;
    if (kind == Kind::Poster) b.icon = Icon::Film;
    if (ref.empty()) return;
    b.thumbPath = "movietv-picture:" + st.serverId + (kind == Kind::Poster ? ":p:" : ":b:") + ref;
    st.visible.push_back({kind, b.thumbPath, ref, static_cast<int>(std::ceil(w * menu_geometry::kRasterScale))});
  };
  if (!item.landscape.empty())
    add(Kind::Backdrop, item.landscape, 0, m.list_.right - kScrollbarRoom - m.list_.left,
        kTitlePosterH + 2 * kit::kSpace);
  add(Kind::Poster, item.poster, kit::kSpace, kTitlePosterW, kTitlePosterH);
}

void Menu::Impl::MovieTvPages::drawTitleArt(Impl& m, cairo_t* cr, const Button& b) {
  if (b.icon == Icon::Film) {
    const auto pal = m.palette();
    if (!b.thumbPath.empty())
      return m.drawThumbnail(cr, b.thumbPath, b.x, b.y, b.w, b.h, kit::kCorner);
    m.drawFinish(cr, Finish::Sunk, b.x, b.y, b.w, b.h, kit::kCorner);
    m.drawIcon(cr, b.icon, b.x + b.w / 2, b.y + b.h / 2, kit::kTileMax,
               pal.faint.r, pal.faint.g, pal.faint.b);
    return;
  }
  auto* image = m.pictureOf(cr, b.thumbPath, b.x, b.y, b.w, b.h);
  if (!image) return;
  const double sw = cairo_image_surface_get_width(image), sh = cairo_image_surface_get_height(image);
  const double scale = std::max(b.w / sw, b.h / sh);
  cairo_save(cr);
  roundedRect(cr, b.x, b.y, b.w, b.h, kit::kGroupCorner);
  cairo_clip(cr);
  auto* fade = cairo_pattern_create_linear(0, b.y, 0, b.y + b.h);
  cairo_pattern_add_color_stop_rgba(fade, 0.35, 0, 0, 0, 0.24);
  cairo_pattern_add_color_stop_rgba(fade, 1, 0, 0, 0, 0);
  auto* source = cairo_pattern_create_for_surface(image);
  cairo_matrix_t matrix;
  cairo_matrix_init_scale(&matrix, 1 / scale, 1 / scale);
  cairo_matrix_translate(&matrix, -b.x - (b.w - sw * scale) / 2, -b.y - (b.h - sh * scale) * 0.2);
  cairo_pattern_set_matrix(source, &matrix);
  cairo_set_source(cr, source);
  cairo_mask(cr, fade);
  cairo_pattern_destroy(source);
  cairo_pattern_destroy(fade);
  // Even a white backdrop must leave the dim facts and file labels readable.
  const auto panel = m.palette().panel;
  auto* shade = cairo_pattern_create_linear(b.x, 0, b.x + b.w, 0);
  cairo_pattern_add_color_stop_rgba(shade, 0.22, panel.r, panel.g, panel.b, 0.48);
  cairo_pattern_add_color_stop_rgba(shade, 0.60, panel.r, panel.g, panel.b, 0.32);
  cairo_pattern_add_color_stop_rgba(shade, 0.74, panel.r, panel.g, panel.b, 0.52);
  cairo_set_source(cr, shade);
  cairo_paint(cr);
  cairo_pattern_destroy(shade);
  cairo_restore(cr);
}

void Menu::Impl::MovieTvPages::drawTitle(Impl& m, cairo_t* cr, const MovieTvFilm&) {
  const auto pal = m.palette();
  cairo_save(cr);
  cairo_rectangle(cr, m.list_.left, m.list_.top - 2, m.list_.right - m.list_.left,
                  m.list_.bottom - m.list_.top + 2);
  cairo_clip(cr);
  for (const Button& b : m.buttons_) {
    if (b.panel != kBrowser || !b.scrolls || b.part != PartKind::List ||
        b.look != static_cast<int>(ListLook::None) || b.y + b.h <= m.list_.top - 2 ||
        m.paintedPart(cr, b.x, b.y, b.w, b.h) == Painted::None)
      continue;
    if (b.card) {
      drawCard(m, cr, b);
    } else if (!b.thumbPath.empty() || b.icon == Icon::Film) {
      drawTitleArt(m, cr, b);
    } else {
      const auto ink = b.dim ? pal.textDim : pal.text;
      const double rgba[4] = {ink.r, ink.g, ink.b, ink.a};
      if (b.fileName)
        m.drawLinesIn(cr, b.label, b.x, b.y, b.w, b.fontSize, b.lines, b.h / b.lines, rgba, true);
      else
        m.drawTextLines(cr, b.label, b.x, b.y, b.w, b.fontSize, b.lines, rgba, false, 0, true);
    }
  }
  cairo_restore(cr);
}
