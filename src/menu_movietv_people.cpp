// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_style.h"

#include <algorithm>

struct Menu::Impl::MovieTvPages::CreditRow {
  Impl& m;
  double x, y;

  double width(const std::string& name) const {
    return std::max(kit::kGroupTitle, m.textWidth(name, kHintSize, false) + 2 * kit::kSpace);
  }

  Button& button(const std::string& label, double w) {
    auto& b = m.buttons_.emplace_back();
    b.panel = kBrowser;
    b.part = PartKind::Dialog;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = kit::kGroupTitle;
    b.fontSize = kHintSize;
    b.label = label;
    x += w + kit::kSpaceTight;
    return b;
  }

  Button& link(const MovieTvItem& item, double want, double room) {
    auto& b = button(item.title, std::min(want, room));
    if (want > room) b.tooltip = item.title;
    b.action = [&menu = m, item] {
      openItem(menu, item);
      return MenuCommand{};
    };
    return b;
  }

  // Resolve the current page on press. Don't retain a stack reference or
  // copy hundreds of people into a callback on every scroll step.
  void all(Button& b, const MovieTvTitle& title) {
    b.tooltip = m.text().movieTv.castAndCrew;
    b.action = [&menu = m, id = title.item.id] {
      const auto& screen = state(menu).stack.top().screen;
      const auto* film = std::get_if<MovieTvFilm>(&screen);
      const auto* show = std::get_if<MovieTvShow>(&screen);
      const auto* current = film ? &film->title : show ? &show->title : nullptr;
      if (current && current->item.id == id) openCredits(menu, current->people);
      return MenuCommand{};
    };
  }

  // Keep the two jobs on one line. A large writing team can use the
  // remaining space after the directors, with a count for those beyond it.
  void crew(const MovieTvTitle& title, const char* label, bool MovieTvItem::*job, double right) {
    const auto& people = title.people;
    const auto count = std::count_if(people.begin(), people.end(), [job](const auto& p) { return p.*job; });
    if (!count) return;
    const double lead = m.textWidth(label, kHintSize, false) + kit::kSpace;
    m.addLabel(x, y, lead, kit::kGroupTitle, label, kHintSize, true);
    x += lead;
    auto left = count;
    for (const auto& person : people) {
      if (!(person.*job)) continue;
      const double reserve = left > 1 ? width("+" + std::to_string(left - 1)) + kit::kSpaceTight : 0;
      const double room = right - x - reserve;
      const double want = width(person.title);
      if (left < count && want > room) {
        const auto more = "+" + std::to_string(left);
        all(button(more, width(more)), title);
        break;
      }
      link(person, want, room);
      if (--left == 0) break;
    }
  }
};

double Menu::Impl::MovieTvPages::titleTags(Impl& m, const MovieTvTitle& title, double left,
                                          double y, double right) {
  if (title.genres.empty() && title.tags.empty()) return y;
  const auto& open = state(m).stack.top().tags;
  const auto* label = m.text().movieTv.genresAndTags;
  CreditRow row{m, left - kit::kSpace, y + kit::kSpaceTight};
  auto& toggle = row.button(label, row.width(label) + kit::kGroupTitle);
  toggle.bare = toggle.on = true;
  toggle.icon = open ? Icon::Caret : Icon::Chevron;
  toggle.action = [&m] {
    auto& tags = state(m).stack.top().tags;
    if (tags) {
      if (tags->episodePosition) m.list_.setPosition(*tags->episodePosition);
      tags.reset();
    } else {
      tags.emplace();
    }
    return MenuCommand{};
  };
  if (!open) return row.y + kit::kGroupTitle;

  auto place = [&](const std::string& name, const MovieTvItem* tag) {
    const double want = row.width(name);
    if (row.x + want > right) {
      row.x = left - kit::kSpace;
      row.y += kit::kGroupTitle + kit::kSpaceTight;
    }
    if (tag && !tag->id.empty()) {
      auto& b = row.link(*tag, want, right - row.x);
      b.bare = true;
    } else {
      const double w = std::min(want, right - row.x);
      const int lines = m.wrappedLines(name, w - kit::kSpace, kHintSize, int(name.size()) + 1);
      m.addLabel(row.x + kit::kSpace, row.y, w - kit::kSpace, kit::kGroupTitle, name, kHintSize, true, lines);
      row.y += (lines - 1) * kit::kTipLine;
      row.x += w + kit::kSpaceTight;
    }
  };
  for (const auto& tag : title.tags) place(tag.title, &tag);
  for (const auto& genre : title.genres) {
    if (std::none_of(title.tags.begin(), title.tags.end(), [&](const auto& tag) { return tag.title == genre; }))
      place(genre, nullptr);
  }
  return row.y + kit::kGroupTitle;
}

double Menu::Impl::MovieTvPages::creditsButton(Impl& m, const MovieTvTitle& title, double right,
                                              double y, bool compact) {
  const auto& t = m.text().movieTv;
  const char* label = compact ? t.all : t.castAndCrew;
  CreditRow row{m, right, y};
  const double w = row.width(label);
  row.x -= w;
  auto& b = row.button(label, w);
  row.all(b, title);
  if (compact) b.bare = b.on = true;
  return b.x;
}

double Menu::Impl::MovieTvPages::filmPeople(Impl& m, const MovieTvTitle& title, double y) {
  const auto& people = title.people;
  if (people.empty()) return y;
  const auto& t = m.text().movieTv;
  const double left = m.list_.left + kit::kSpace;
  const double right = m.list_.right - kScrollbarRoom - kit::kSpace;
  const bool cast = std::any_of(people.begin(), people.end(), [](const auto& p) { return p.cast; });
  const bool writers = std::any_of(people.begin(), people.end(), [](const auto& p) { return p.writer; });
  y += kit::kSpaceEdge;
  const double end = cast ? right : creditsButton(m, title, right, y, false) - kit::kSpaceEdge;
  CreditRow row{m, left, y};
  row.crew(title, t.directed, &MovieTvItem::director, writers ? (left + end - kit::kSpaceWide) / 2 : end);
  if (row.x > left) row.x += kit::kSpaceEdge;
  row.crew(title, t.wrote, &MovieTvItem::writer, end);
  if (!cast) return y + kit::kGroupTitle;
  if (row.x > left) y += kit::kGroupTitle + kit::kSpace;

  const double all = creditsButton(m, title, right, y, true);
  m.addLabel(left, y, all - kit::kSpace - left, kit::kGroupTitle, t.cast, kit::kRowSize, true);
  y += kit::kGroupTitle;
  const double w = m.gridCellWidth(m.list_.left, kCastColumns, kGalleryGap);
  const double bottom = y + cardHeight(w, ImageCache::Kind::Poster);
  // A long summary can put the entire row below the viewport. Clamping
  // the scroll position can only move it further down.
  if (y - (m.list_.offset + m.list_.fraction) * kScrollStep >= m.list_.bottom) return bottom;
  int column = 0;
  for (const auto& person : people) {
    if (!person.cast) continue;
    card(m, person, ImageCache::Kind::Poster, m.list_.left + column * (w + kGalleryGap), y, w);
    if (++column == kCastColumns) break;
  }
  return bottom;
}
