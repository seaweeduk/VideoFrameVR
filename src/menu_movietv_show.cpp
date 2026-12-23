// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_style.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>

namespace {

using Kind = ImageCache::Kind;

std::string showFacts(const MovieTvShow& show, const MovieTvStrings& t) {
  std::string facts;
  auto add = [&](const std::string& value) {
    if (value.empty()) return;
    if (!facts.empty()) facts += "  ·  ";
    facts += value;
  };
  const auto& title = show.title;
  if (title.item.year > 0) add(std::to_string(title.item.year));
  add(title.ageRating);
  if (show.seasons().known()) add(std::string(t.seasons) + " " + std::to_string(show.seasons().total()));
  add(title.studio);
  return facts;
}

std::string episodeNumber(const MovieTvItem& item) {
  return "S" + std::to_string(item.season) + " · E" + std::to_string(item.episode);
}

// Where finishing clears the position, a watched episode only has one from
// being watched again. Elsewhere it can be left over from an earlier time.
bool resume(const MovieTvAbilities& can, const MovieTvItem& item) {
  return item.position > 0 && (!item.watched || can.completion == MovieTvAbilities::Completion::WatchedAtZero);
}

std::string pictureKey(MovieTvMenu& menu, const MovieTvItem& item, Kind kind, double w) {
  const auto& url = kind == Kind::Poster ? item.poster : item.landscape;
  if (url.empty()) return {};
  const char* shape = kind == Kind::Poster ? ":p:" : kind == Kind::Backdrop ? ":b:" : ":w:";
  auto& r = menu.visible.emplace_back();
  r.id = "movietv-picture:" + menu.serverId + shape + url;
  r.kind = kind;
  r.url = url;
  r.width = static_cast<int>(std::ceil(w * menu_geometry::kRasterScale));
  return r.id;
}

}  // namespace

struct Menu::Impl::MovieTvPages::ShowLayout {
  Impl& m;
  MovieTvShow& show;
  const MovieTvStrings& t = m.text().movieTv;
  const MovieTvAbilities& can = abilities(m);
  const double left = m.list_.left, right = m.list_.right - kScrollbarRoom;
  const double moreW = std::max(kShowMoreW, 2 * kit::kSpace +
      std::max(m.textWidth(t.more, kHintSize, false), m.textWidth(t.less, kHintSize, false)));
  const double textX = left + kShowPosterW + kit::kSpaceEdge;
  const double summaryW = std::min(kShowSummaryW, right - textX - moreW - kit::kSpaceTight);
  const double episodeX = left + kRowPictureIn + kEpisodeStillW + kButtonPadX;
  const double infoW = std::max(kEpisodeInfoW, moreW);
  const double markX = right - kit::kSpace - kBrowserToolsH;
  const double detailsX = can.watched ? markX - kit::kSpaceEdge - kBrowserToolsH : markX;
  const double rowRight = detailsX - kit::kSpaceEdge;
  const double episodeW = rowRight - kit::kSpace - infoW - kColumnGap - episodeX;
  static constexpr double pitch = kEpisodeH + kRowGap;

  // Newlines in a synopsis start new paragraphs, each with its own line
  // limit. Count the full text so that More also appears for short paragraphs.
  int lines(const std::string& text, double width, int size) const {
    return m.wrappedLines(text, width, size, static_cast<int>(text.size()) + 1);
  }

  Button& action(const std::string& label, double x, double y, std::function<MenuCommand()> press) {
    Button b = m.textButton(label, Icon::None, std::move(press));
    b.panel = kBrowser;
    b.x = x;
    b.y = y;
    b.h = kBrowserToolsH;
    b.w = m.textWidth(label, kit::kRowSize, false) + 2 * kButtonPadX;
    b.fontSize = kit::kRowSize;
    m.buttons_.push_back(std::move(b));
    return m.buttons_.back();
  }

  void more(double x, double y, bool open, std::function<MenuCommand()> press) {
    Button& b = action(open ? t.less : t.more, x, y, std::move(press));
    b.w = moreW;
    b.h = kit::kGroupTitle;
    b.fontSize = kHintSize;
    b.on = b.bare = true;
  }

  void status(double x, double y, const MovieTvError* error, const char* message) {
    if (!error) {
      m.addLabel(x, y, right - x, kBrowserToolsH, message, kit::kRowSize, true);
      return;
    }
    auto& retry = action(m.text().network.tryAgain, x, y, [&show = show] {
      show.retry();
      return MenuCommand{};
    });
    x += retry.w + kit::kSpace;
    m.addLabel(x, y, right - x, kBrowserToolsH, movieTvErrorText(*error), kit::kRowSize);
  }

  double primary(double y) {
    const auto* item = show.next();
    if (!item) return textX;
    const bool resumes = resume(can, *item);
    std::string label = resumes ? t.resume : show.title.nextEpisode ? t.nextEpisode : t.play;
    label += "   " + episodeNumber(*item);
    if (resumes) label += "  ·  " + formatTime(item->position);
    // The server's recommendation can belong to a different season from
    // the one on screen. Only the fallback comes from the displayed rows.
    const auto* listing = show.title.nextEpisode ? nullptr : &show;
    Button& b = action(label, textX, y, [&m = m, id = item->id, start = item->watched && !resumes, listing] {
      return play(m, id, {}, start, listing);
    });
    b.icon = Icon::Play;
    b.part = PartKind::Tab;
    b.primary = true;
    b.tooltip = item->title;
    b.w += strip::kTabIcon + strip::kTabIconGap;
    double x = b.x + b.w;
    if (resumes) {
      x += kit::kSpace;
      const auto& start = action(t.fromStart, x, y, [&m = m, id = item->id, listing] {
        return play(m, id, {}, true, listing);
      });
      x += start.w;
    }
    return x;
  }

  void facts(double top) {
    const auto& item = show.title.item;
    const double y = top + kShowTitleH;
    double end = right;
    if (can.ratings && !item.id.empty())
      end = titleRating(m, item, right - kit::kSpace, y, true) - kit::kSpaceEdge;
    m.addLabel(textX, y, end - textX, kit::kGroupTitle, showFacts(show, t), kit::kRowSize, true);
  }

  void header(double y, int count, bool overflow) {
    const auto& item = show.title.item;
    Button b;
    b.panel = kBrowser;
    b.part = PartKind::List;
    b.look = static_cast<int>(ListLook::None);
    b.x = left;
    b.y = y;
    b.w = right - left;
    b.h = kShowBackdropH;
    b.thumbPath = pictureKey(state(m), item, Kind::Backdrop, b.w);
    if (!b.thumbPath.empty()) m.buttons_.push_back(b);
    b.icon = Icon::Film;
    b.thumbPath = pictureKey(state(m), item, Kind::Poster, kShowPosterW);
    b.w = kShowPosterW;
    b.h = kShowPosterH;
    b.label = item.title;
    b.wrapW = summaryW;
    b.lines = show.summaryOpen ? count : std::min(2, count);
    m.buttons_.push_back(std::move(b));
    if (count > 2)
      more(textX + summaryW + kit::kSpaceTight, y + kShowSummaryY + kit::kSpaceTight, show.summaryOpen,
           [&show = show, &m = m, overflow] {
             show.summaryOpen = !show.summaryOpen;
             if (overflow) m.list_.setPosition(0);
             return MenuCommand{};
           });
  }

  double actions(double y) {
    const auto& item = show.title.item;
    double x = primary(y);
    auto place = [&](Button& b, double gap) {
      if (x > textX) x += gap;
      if (x + b.w > right) {
        y += kBrowserToolsH + kit::kSpaceTight;
        x = textX;
      }
      b.x = x;
      b.y = y;
      x += b.w;
    };
    if (can.watched && !item.id.empty()) place(watchedButton(m, item, true), kit::kSpaceEdge);
    if (can.favorites && !item.id.empty()) place(favoriteButton(m, item), kit::kSpace);
    if (!show.title.people.empty()) {
      const double start = creditsButton(m, show.title, right, y, false);
      auto& credits = m.buttons_.back();
      if (x == textX) {
        credits.x = textX;
      } else if (start < x + kit::kSpaceEdge) {
        y += kBrowserToolsH + kit::kSpaceTight;
        credits.x = textX;
      }
      credits.y = y + (kBrowserToolsH - credits.h) / 2;
    }
    // A failed page can leave several holes. Offer one retry, even when
    // only a sliver of the missing page is in view.
    const auto* error = show.seasons().error();
    if (!error && !show.locating() && show.episodes().known()) error = show.episodes().error();
    if (show.selected() && error) {
      y += kBrowserToolsH + kit::kSpaceTight;
      status(textX, y, error, "");
    }
    return y + kBrowserToolsH;
  }

  int seasonCapacity() const {
    const double room = right - left - 2 * kit::kSpace - m.textWidth(t.seasons, kit::kRowSize, false)
                        - kit::kSpacePiece;
    const double step = kSeasonPiece + kit::kSpacePiece;
    if (show.seasons().total() * step <= room) return std::max(1, int(room / step));
    return std::max(1, int((room - 2 * (kBrowserToolsH + kit::kSpaceTight)) / step));
  }

  void seasons(double y, int capacity) {
    const auto& list = show.seasons();
    double x = left + kit::kSpace;
    if (!show.selected()) {
      status(x, y, list.error(), show.locating() ? t.loading : t.noEpisodes);
      return;
    }
    const auto* selected = list.at(*show.selected());
    if (list.total() == 1) {
      const std::string label = selected->title.empty() ? std::string(t.seasons) + " " +
          std::to_string(selected->season) : selected->title;
      const double w = std::min((right - x) / 2, m.textWidth(label, kit::kRowSize, false) + 2);
      m.addLabel(x, y, w, kBrowserToolsH, label, kit::kRowSize);
      x += w;
    } else {
      const double labelW = m.textWidth(t.seasons, kit::kRowSize, false);
      m.addLabel(x, y, labelW + 2, kBrowserToolsH, t.seasons, kit::kRowSize, true);
      x += labelW + kit::kSpace;
      const int start = show.seasonStart(), count = std::min(capacity, list.total() - start);
      auto arrow = [&](int direction, bool disabled) {
        const int page = start / capacity + 1 + direction, pages = 1 + (list.total() - 1) / capacity;
        const std::string tip = std::string(t.seasons) + " · " + std::to_string(page) + " / " +
                                std::to_string(pages);
        auto& b = m.addRound(direction > 0 ? Icon::Chevron : Icon::ChevronLeft, disabled ? "" : tip,
                             [&show = show, direction] {
                               show.turnSeasons(direction);
                               return MenuCommand{};
                             }, x, y, kBrowserToolsH);
        b.panel = kBrowser;
        b.bare = true;
        b.disabled = disabled;
        x += kBrowserToolsH + kit::kSpaceTight;
      };
      if (list.total() > capacity) arrow(-1, start == 0);
      std::vector<std::string> options;
      for (int i = 0; i < count; ++i) {
        const auto* season = list.at(start + i);
        options.push_back(season ? std::to_string(season->season) : "…");
      }
      const double w = kit::kSpacePiece + count * (kSeasonPiece + kit::kSpacePiece);
      m.addChoice(x, y, w, 0, kBrowserToolsH, {}, options, *show.selected() - start,
                  [&show = show, start](int i) {
                    show.selectSeason(start + i);
                    return MenuCommand{};
                  });
      for (int i = 0; i < count; ++i) {
        auto& b = m.buttons_[m.buttons_.size() - count + i];
        const auto* season = list.at(start + i);
        if (season) b.tooltip = season->title;
        else b.disabled = true;
      }
      x += w + kit::kSpaceTight;
      if (list.total() > capacity) arrow(1, start + count == list.total());
    }
    if (!show.episodes().known()) return;
    std::string info = std::string(t.episodes) + " " + std::to_string(show.episodes().total());
    if (list.total() > 1 && !selected->title.empty()) info = selected->title + "  ·  " + info;
    const double w = m.textWidth(info, kHintSize, false) + 2;
    if (x + kit::kSpace + w <= right)
      m.addLabel(right - w, y, w, kBrowserToolsH, info, kHintSize, true);
  }

  double extra(int index) const {
    if (!show.expanded().count(index)) return 0;
    const auto* item = show.episodes().at(index);
    if (!item) return 0;
    return std::max(0, lines(item->summary, episodeW, kit::kNoteSize) - 2) * kEpisodeLine;
  }

  void episode(int index, double y, double height) {
    Button b;
    b.panel = kBrowser;
    b.part = PartKind::List;
    b.look = static_cast<int>(ListLook::None);
    b.listRow = true;
    b.x = left;
    b.y = y;
    b.w = rowRight - left;
    b.h = height;
    b.radius = kit::kSpace;
    const auto* loaded = show.episodes().at(index);
    if (!loaded) {
      m.buttons_.push_back(std::move(b));
      return;
    }
    const auto& item = *loaded;
    const bool open = show.expanded().count(index);
    const int count = lines(item.summary, episodeW, kit::kNoteSize);
    b.label = item.title;
    b.byline = std::to_string(item.episode);
    b.detail = item.summary;
    b.wrapW = episodeW;
    b.lines = open ? count : std::min(2, count);
    b.date = item.date;
    if (item.duration > 0) b.length = formatTime(item.duration);
    b.thumbPath = pictureKey(state(m), item, Kind::Landscape, kEpisodeStillW);
    b.on = show.next() && show.next()->id == item.id;
    const bool toggle = can.watched && !item.id.empty();
    b.icon = item.watched && !toggle ? Icon::Check : Icon::Film;
    const bool resumes = resume(can, item);
    if (resumes && item.duration > 0)
      b.inner = (kEpisodeStillW - 2 * kit::kSpaceTight) * std::min(1.0, item.position / item.duration);
    b.tooltip = resumes ? std::string(t.resume) + " · " + formatTime(item.position) : t.play;
    const double nameW = episodeW - m.textWidth(b.byline, kit::kRowSize, false) - kEpisodeInset -
                         (b.on ? kPlayMarkW : 0);
    if (m.shortened(item.title, kit::kRowSize, nameW, 1)) b.tooltip = item.title + "\n" + b.tooltip;
    if (item.watched) b.tooltip += std::string("\n") + t.watched;
    b.action = [&m = m, &show = show, id = item.id, start = item.watched && !resumes] {
      return play(m, id, {}, start, &show);
    };
    m.buttons_.push_back(std::move(b));
    // Hit testing visits the More button first, before its enclosing play row.
    if (count > 2)
      more(rowRight - kit::kSpacePiece - moreW, y + kEpisodeSummaryY + kit::kSpaceTight, open,
           [&show = show, index] {
             show.toggleEpisode(index);
             return MenuCommand{};
           });
    if (!item.id.empty()) {
      auto& details = m.addRound(Icon::Info, t.fileDetails, [&m = m, id = item.id, name = item.title] {
        // Opening a shelf episode follows showId to its season. Here the
        // show is already open: request the episode's own files instead.
        openItem(m, MovieTvItem{MovieTvItem::Type::Episode, id, name});
        return MenuCommand{};
      }, detailsX, y + (height - kBrowserToolsH) / 2, kBrowserToolsH);
      details.panel = kBrowser;
    }
    if (toggle) {
      char tip[256];
      std::snprintf(tip, sizeof(tip), item.watched ? t.markEpisodeUnwatched : t.markEpisodeWatched, item.episode);
      auto& button = m.addRound(item.watched ? Icon::Check : Icon::None, tip,
          [&m = m, id = item.id, watched = !item.watched] { return mark(m, id, watched); },
          markX, y + (height - kBrowserToolsH) / 2, kBrowserToolsH);
      button.panel = kBrowser;
      button.bare = true;
      button.latched = item.watched;
      if (!item.watched) button.part = PartKind::List;  // empty ring drawn by drawShow()
    }
  }

  void layout() {
    auto& list = m.list_;
    const int capacity = seasonCapacity();
    show.wantSeasons(capacity);
    const double top = list.top;
    const size_t start = m.buttons_.size();
    facts(top);
    const int count = lines(show.title.item.summary, summaryW, kShowSummarySize);
    const double extraLines = std::max(0, count - 2) * kShowLine;
    const double buttonsY = top + kShowPosterH + (show.summaryOpen ? extraLines : 0) - kBrowserToolsH;
    const double actionsEnd = actions(buttonsY);
    const double h = titleTags(m, show.title, textX, actionsEnd, right) - top;
    const double below = 2 * kit::kSpace + kBrowserToolsH;
    // Keep the season picker pinned unless the header would crowd out the episodes.
    const double available = list.bottom - top - below - 2 * pitch;
    const bool all = h > available;
    auto& tags = state(m).stack.top().tags;
    const bool pinnedBeforeTags = actionsEnd + kit::kSpaceTight + kit::kGroupTitle <= top + available;
    if (all && pinnedBeforeTags && tags && !tags->episodePosition) {
      // Changing from pinned to scrolling must not move the disclosure out from under the pointer.
      tags->episodePosition = list.offset + list.fraction;
      list.setPosition(0);
    }
    const bool overflow = all || (!show.summaryOpen && h + extraLines > available);
    if (!all) list.top += h + below;
    const double view = list.bottom - list.top;
    const double lead = all ? h + below : 0;
    const auto& episodes = show.episodes();
    const int total = show.locating() ? 0 : episodes.total();
    double height = lead + std::max(1, total) * pitch;
    for (int index : show.expanded()) height += extra(index);
    list.rowHeight = pitch;
    list.rows = std::max(1, int(view / pitch));
    list.count = list.rows + int(std::ceil(std::max(0.0, height - view) / pitch));
    if (const auto index = show.takeFocus()) {
      const double seasonTop = all ? (h + kit::kSpace) / pitch : 0;
      list.setPosition(seasonTop + std::max(0, *index - 1));
    }
    int first, end;
    m.clampScroll(list.count, list.rows, first, end);
    const double scroll = (list.offset + list.fraction) * pitch;
    const double y = top - (all ? scroll : 0);
    if (all)
      for (size_t i = start; i < m.buttons_.size(); ++i) m.buttons_[i].y -= scroll;
    header(y, count, overflow);
    seasons(y + h + kit::kSpace, capacity);
    const size_t rows = all ? start : m.buttons_.size();
    const double origin = list.top + lead - scroll;
    if (show.selected()) layoutEpisodes(total, origin);
    for (size_t i = rows; i < m.buttons_.size(); ++i) m.buttons_[i].scrolls = true;
    m.addScrollbar();
  }

  void layoutEpisodes(int total, double origin) {
    const auto& list = m.list_;
    const auto& episodes = show.episodes();
    if (!total) {
      show.wantEpisodes(0, 1);
      status(left + kit::kSpace, origin, episodes.error(),
             !show.locating() && episodes.known() ? t.noEpisodes : t.loading);
      return;
    }
    // Skip straight to the viewport, visiting only the rows made taller
    // by More on the way. Unloaded rows have exactly the collapsed height.
    double above = 0;
    int limit = total;
    for (int i : show.expanded()) {
      const double added = extra(i);
      if (origin + above + (i + 1) * pitch + added - kRowGap > list.top - 2) {
        limit = i;
        break;
      }
      above += added;
    }
    const int first = std::clamp(int(std::floor((list.top - 2 + kRowGap - origin - above) / pitch)), 0, limit);
    const double y = origin + above + first * pitch;
    show.wantEpisodes(first, list.rows + 2);
    double row = y;
    for (int i = first; i < total && row < list.bottom; ++i) {
      const double height = kEpisodeH + extra(i);
      episode(i, row, height);
      row += height + kRowGap;
    }
  }

  static void backdrop(Impl& m, cairo_t* cr, const Button& b) {
    auto* surface = m.pictureOf(cr, b.thumbPath, b.x, b.y, b.w, b.h);
    if (!surface) return;
    const double w = cairo_image_surface_get_width(surface), h = cairo_image_surface_get_height(surface);
    const double scale = std::max(b.w / w, b.h / h);
    cairo_save(cr);
    roundedRect(cr, b.x, b.y, b.w, b.h, kit::kCorner);
    cairo_clip(cr);
    const double crop = (h * scale - b.h) * 0.2;
    cairo_translate(cr, b.x + (b.w - w * scale) / 2, b.y - crop);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, surface, 0, 0);
    auto* fade = cairo_pattern_create_linear(0, crop / scale, 0, (crop + b.h) / scale);
    cairo_pattern_add_color_stop_rgba(fade, 0.25, 0, 0, 0, 0.18);
    cairo_pattern_add_color_stop_rgba(fade, 1, 0, 0, 0, 0);
    cairo_mask(cr, fade);
    cairo_pattern_destroy(fade);
    cairo_restore(cr);
  }

  static void picture(Impl& m, cairo_t* cr, const Button& b, double x, double y, double w, double h) {
    if (!b.thumbPath.empty()) return m.drawThumbnail(cr, b.thumbPath, x, y, w, h, kit::kPieceCorner);
    const auto ink = m.palette().faint;
    m.drawFinish(cr, Finish::Sunk, x, y, w, h, kit::kPieceCorner);
    m.drawIcon(cr, Icon::Film, x + w / 2, y + h / 2, kit::kGroupTitle, ink.r, ink.g, ink.b);
  }

  static void drawHeader(Impl& m, cairo_t* cr, const Button& b, const MovieTvShow& show) {
    const auto pal = m.palette();
    picture(m, cr, b, b.x, b.y, b.w, b.h);
    const double x = b.x + b.w + kit::kSpaceEdge, w = m.list_.right - kScrollbarRoom - x;
    m.drawTextEnd(cr, b.label, x, b.y, w, kShowTitleH, kShowTitleSize, true,
                  pal.text.r, pal.text.g, pal.text.b);
    const double ink[] = {pal.text.r, pal.text.g, pal.text.b, pal.text.a};
    m.drawLinesIn(cr, show.title.item.summary, x, b.y + kShowSummaryY, b.wrapW,
                  kShowSummarySize, b.lines, kShowLine, ink);
  }

  static void drawEpisode(Impl& m, cairo_t* cr, const Button& b) {
    if (m.paintedPart(cr, b.x, b.y, b.w, b.h) == Painted::None) return;
    const auto pal = m.palette();
    if (b.on) m.drawFinish(cr, Finish::Chosen, b.x, b.y, b.w, b.h, b.radius);
    const double px = b.x + kRowPictureIn, py = b.y + kRowPictureIn;
    if (!b.action) {
      m.drawFinish(cr, Finish::Sunk, px, py, kEpisodeStillW, kEpisodeStillH, kit::kPieceCorner);
      m.drawTextEnd(cr, m.text().movieTv.loading, px + kEpisodeStillW + kButtonPadX, b.y,
                    b.w - kEpisodeStillW - kButtonPadX, b.h, kit::kRowSize, false,
                    pal.textDim.r, pal.textDim.g, pal.textDim.b);
      return;
    }
    picture(m, cr, b, px, py, kEpisodeStillW, kEpisodeStillH);
    if (b.icon == Icon::Check) {
      const double cx = px + kEpisodeStillW - kTickInset - kTick / 2, cy = py + kTickInset + kTick / 2;
      cairo_arc(cr, cx, cy, kTick / 2, 0, 2 * M_PI);
      cairo_set_source_rgba(cr, 0, 0, 0, 0.78);
      cairo_fill(cr);
      m.drawIcon(cr, Icon::Check, cx, cy, kHintSize);
    } else if (b.inner > 0) {
      const double y = py + kEpisodeStillH - 2 * kProgressH;
      const double x = px + kit::kSpaceTight, w = kEpisodeStillW - 2 * kit::kSpaceTight;
      cairo_rectangle(cr, x, y, w, kProgressH);
      cairo_set_source_rgba(cr, 0, 0, 0, 0.72);
      cairo_fill(cr);
      cairo_rectangle(cr, x, y, b.inner, kProgressH);
      setColor(cr, pal.accent);
      cairo_fill(cr);
    }
    const double x = px + kEpisodeStillW + kButtonPadX, y = b.y + kEpisodeInset;
    const auto dim = pal.textDim;
    const double numberW = m.textWidth(b.byline, kit::kRowSize, false);
    m.drawText(cr, b.byline, x, y, numberW + 2, kShowLine, kit::kRowSize, false, false, dim.r, dim.g, dim.b);
    double nameX = x + numberW + kEpisodeInset;
    if (b.on) {
      m.drawPlayMark(cr, nameX + kPlayMarkSize / 2, y + kShowLine / 2);
      nameX += kPlayMarkW;
    }
    const auto ink = b.on ? pal.textAccent : pal.text;
    m.drawTextEnd(cr, b.label, nameX, y, x + b.wrapW - nameX, kShowLine, kit::kRowSize, false,
                  ink.r, ink.g, ink.b);
    const double rgba[] = {dim.r, dim.g, dim.b, dim.a};
    m.drawLinesIn(cr, b.detail, x, b.y + kEpisodeSummaryY, b.wrapW, kit::kNoteSize,
                  b.lines, kEpisodeLine, rgba);
    double right = b.x + b.w - kit::kSpace;
    for (const auto* value : {&b.length, &b.date}) {
      if (value->empty()) continue;
      const double w = std::min(right - x - b.wrapW - kColumnGap, m.textWidth(*value, kHintSize, false));
      m.drawText(cr, *value, right - w, y, w + 2, kShowLine, kHintSize, false, false, dim.r, dim.g, dim.b);
      right -= w + kit::kSpace;
    }
  }
};

void Menu::Impl::MovieTvPages::layoutShow(Impl& m, MovieTvShow& show) {
  ShowLayout{m, show}.layout();
}

void Menu::Impl::MovieTvPages::drawShow(Impl& m, cairo_t* cr, const MovieTvShow& show) {
  cairo_save(cr);
  double x0, y0, x1, y1;
  cairo_clip_extents(cr, &x0, &y0, &x1, &y1);
  bool clipped = false;
  for (const Button& b : m.buttons_) {
    if (b.panel != kBrowser || b.popup || b.nav || b.part != PartKind::List ||
        b.look != static_cast<int>(ListLook::None)) continue;
    if (b.scrolls && !clipped) {
      cairo_rectangle(cr, m.list_.left - kListShadowX, m.list_.top - 2,
                      m.list_.right - kListRightCut - m.list_.left + kListShadowX,
                      m.list_.bottom - m.list_.top + 2);
      cairo_clip(cr);
      clipped = true;
    }
    if (b.listRow) {
      ShowLayout::drawEpisode(m, cr, b);
    } else if (b.action) {
      cairo_new_path(cr);
      cairo_arc(cr, b.x + b.w / 2, b.y + b.h / 2, kEpisodeRing / 2, 0, 2 * M_PI);
      setColor(cr, m.palette().textDim);
      cairo_set_line_width(cr, 2);
      cairo_stroke(cr);
    } else if (b.icon == Icon::Film) {
      if (b.y < y1 && b.y + std::max(kShowPosterH, kShowSummaryY + b.lines * kShowLine) > y0)
        ShowLayout::drawHeader(m, cr, b, show);
    } else if (!b.thumbPath.empty() && b.y < y1 && b.y + b.h > y0) {
      ShowLayout::backdrop(m, cr, b);
    }
  }
  cairo_restore(cr);
}
