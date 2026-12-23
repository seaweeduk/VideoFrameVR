// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_info.h"

#include "menu_movietv.h"
#include "menu_stash.h"
#include "movietv_playback.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <cstdio>

namespace {

constexpr double kLeft = info::kRightX;
constexpr double kEnd = info::kRight - 2 * kScrollTrackW;  // room for the side column's scroll mark
constexpr double kWidth = kEnd - kLeft;
constexpr double kRow = kit::kGroupTitle;
constexpr size_t kColumns = 5;
constexpr double kWidthPerCard = (kWidth - (kColumns - 1) * kGalleryGap) / kColumns;

bool actor(const MovieTvItem& p) { return p.cast && !p.title.empty(); }
bool director(const MovieTvItem& p) { return p.director && !p.title.empty(); }

std::string singleLine(std::string text) {
  for (char& c : text)
    if (c == '\n' || c == '\r') c = ' ';
  return text;
}

}  // namespace

struct Menu::Impl::InfoLayout::Overview {
  Impl& m;
  const Strings& t;
  InfoMenu& state;
  const MovieTvTitle& title;
  bool connected;
  double y = info::kBodyY;

  // A side-column press can outlive the layout and even the playing title.
  // Keep the snapshot, and only act if it is still the one on screen.
  template <typename Action>
  auto press(Action action) const {
    return [&menu = m, about = m.view_.movieAbout, action] {
      if (about && menu.view_.movieAbout == about && menu.page_ == Page::Info && menu.info_ &&
          menu.info_->page == InfoMenu::Page::Overview)
        action(menu, about->title);
      return MenuCommand{};
    };
  }

  Button& button(double x, double w, const std::string& text, PartKind part) {
    auto& b = m.buttons_.emplace_back();
    b.panel = kBrowser;
    b.part = part;
    b.x = x;
    b.y = y;
    b.w = w;
    b.h = kRow;
    b.fontSize = kit::kWellSize;
    b.label = text;
    return b;
  }

  double paragraph(double x, const std::string& text, double w, int limit, double minH = 0) {
    auto* layout = m.textLayout(m.canvases_[kMain].cr(), text, kit::kWellSize, false, w, limit, false);
    int height;
    pango_layout_get_pixel_size(layout, nullptr, &height);
    const int lines = pango_layout_get_line_count(layout);
    const double h = std::max(minH, static_cast<double>(height));
    m.addLabel(x, y, w, h, text, kit::kWellSize, false, lines);
    return h;
  }

  void synopsis() {
    const auto& text = title.item.summary;
    if (text.empty()) return;
    constexpr int size = kit::kWellSize, preview = 3;
    const int limit = static_cast<int>(text.size()) + 1;
    const bool more = m.wrappedLines(text, kWidth, size, limit) > preview;
    double w = kWidth;
    if (more) {
      const auto& labels = t.movieTv;
      const double toggle = 2 * kit::kSpace +
                            std::max(m.textWidth(labels.more, size, false), m.textWidth(labels.less, size, false));
      w -= toggle + kit::kSpaceTight;
      auto& b = button(kEnd - toggle, toggle, state.expanded ? labels.less : labels.more, PartKind::Dialog);
      b.bare = b.on = true;
      b.action = press([](Impl& menu, const MovieTvTitle&) {
        menu.info_->expanded = !menu.info_->expanded;
      });
    }
    // A line limit applies to each paragraph. Keep paragraph breaks in the
    // full synopsis, but use a single paragraph for the three-line preview.
    const bool folded = more && !state.expanded;
    const double h = folded ? paragraph(kLeft, singleLine(text), w, preview)
                            : paragraph(kLeft, text, w, limit);
    y += std::max(h, more ? kRow : 0.0) + kit::kSpace;
  }

  std::function<MenuCommand()> personLink(size_t index) const {
    const auto& person = title.people[index];
    if (!connected || person.type != MovieTvItem::Type::Person || person.id.empty()) return {};
    return press([index](Impl& menu, const MovieTvTitle& current) {
      MovieTvPages::infoPerson(menu, current.people[index]);
    });
  }

  void credits() {
    const auto count = std::count_if(title.people.begin(), title.people.end(), director);
    if (!count && title.studio.empty()) return;
    double x = kLeft;
    auto label = [&](const char* name) {
      const double w = m.textWidth(name, kit::kWellSize, false) + kit::kSpaceTight;
      m.addLabel(x, y, w, kRow, name, kit::kWellSize, true);
      x += w + kit::kSpacePiece;
    };
    auto wrap = [&] {
      y += kRow + kit::kSpaceTight;
      x = kLeft;
    };
    if (count) label(count == 1 ? t.info.director : t.info.directors);
    bool placed = false;
    for (size_t i = 0; i < title.people.size(); ++i) {
      const auto& p = title.people[i];
      if (!director(p)) continue;
      auto action = personLink(i);
      const auto name = singleLine(p.title);
      const double pad = action ? 2 * kit::kSpace + strip::kTabIcon : kit::kSpaceTight;
      const double want = m.textWidth(name, kit::kWellSize, false) + pad;
      if (placed && x + want > kEnd) wrap();
      placed = true;
      const double w = std::min(want, kEnd - x);
      if (action) {
        // One target across the name and its trailing chevron.
        auto& b = button(x, w, name, PartKind::List);
        b.look = static_cast<int>(ListLook::None);
        b.action = std::move(action);
        if (want > w) b.tooltip = name;
        const double arrow = x + w - kit::kSpace - strip::kTabIcon;
        m.addLabel(x + kit::kSpace, y, w - pad, kRow, name, kit::kWellSize, true);
        button(arrow - kit::kSpaceTight, strip::kTabIcon + kit::kSpaceTight, {}, PartKind::ListItem)
            .icon = Icon::Chevron;
      } else {
        m.addLabel(x, y, w, kRow, name, kit::kWellSize);
      }
      x += w + kit::kSpaceTight;
    }
    double h = kRow;
    if (!title.studio.empty()) {
      const char* studio = t.movieTv.studio;
      if (x > kLeft) {
        x += kit::kSpaceEdge;
        if (x + m.textWidth(studio, kit::kWellSize, false) + kit::kSpace +
                m.textWidth(title.studio, kit::kWellSize, false) > kEnd)
          wrap();
      }
      label(studio);
      h = paragraph(x, title.studio, kEnd - x, static_cast<int>(title.studio.size()) + 1, kRow);
    }
    y += h + kit::kSpace;
  }

  bool genreAvailable(const MovieTvItem& tag) const {
    if (!connected || tag.type != MovieTvItem::Type::Tag || tag.id.empty()) return false;
    if (tag.tagKind == "Genres" && tag.section.empty()) return true;
    if (tag.tagKind != "genre" || tag.section.empty() || tag.section != title.item.section) return false;
    // The server may have stopped sharing this library since playback began.
    for (const auto& server : m.view_.movieTv->servers) {
      if (server.id != m.view_.movieAbout->serverId) continue;
      const auto* active = std::get_if<MovieTvView::Connected>(&server.connection);
      if (!active || !active->home) return false;
      const auto& libraries = active->home->libraries;
      return std::any_of(libraries.begin(), libraries.end(), [&](const auto& lib) { return lib.id == tag.section; });
    }
    return false;
  }

  void genres() {
    if (title.genres.empty()) return;
    const auto heading = std::string(t.info.genres) + "  " + std::to_string(title.genres.size());
    m.addLabel(kLeft, y, kWidth, kRow, heading, kHintSize, true);
    y += kRow + kit::kSpaceTight;
    double x = kLeft;
    for (const auto& genre : title.genres) {
      const auto name = singleLine(genre);
      // A similarly named tag, collection or country is a different filter.
      const auto tag = std::find_if(title.tags.begin(), title.tags.end(), [&](const MovieTvItem& item) {
        return item.title == genre && genreAvailable(item);
      });
      const bool link = tag != title.tags.end();
      constexpr double pad = 18;  // StashLook::TagChip
      const double want = m.textWidth(name, kit::kWellSize, false) + (link ? 2 * pad : kit::kSpaceTight);
      const double w = std::min(want, kWidth);
      if (x + w > kEnd) {
        x = kLeft;
        y += kRow + kit::kSpaceTight;
      }
      if (link) {
        auto& b = button(x, w, name, PartKind::Stash);
        b.look = static_cast<int>(StashLook::TagChip);
        b.radius = kRow / 2;
        if (want > w) b.tooltip = name;
        b.action = press([index = tag - title.tags.begin()](Impl& menu, const MovieTvTitle& current) {
          MovieTvPages::infoGenre(menu, current.tags[index]);
        });
      } else {
        m.addLabel(x, y, w, kRow, name, kit::kWellSize);
      }
      x += w + kit::kSpaceTight;
    }
    y += kRow + kit::kSpace;
  }

  void castHeading(size_t count) {
    double right = kEnd;
    if (count > kColumns) {
      const size_t first = state.castStart, end = std::min(first + kColumns, count);
      auto arrow = [&](Icon icon, const char* tip, size_t target) {
        right -= kRow;
        auto& b = m.addRound(icon, tip, press([target](Impl& menu, const MovieTvTitle&) {
          menu.info_->castStart = target;
        }), right, y, kRow);
        b.panel = kBrowser;
        b.disabled = target == first;
        right -= kit::kSpaceTight;
      };
      arrow(Icon::Chevron, t.subtitleSearch.next, end == count ? first : end);
      const auto range = std::to_string(first + 1) + "–" + std::to_string(end);
      char text[128];
      std::snprintf(text, sizeof(text), t.movieTv.filteredCount, range.c_str(), std::to_string(count).c_str());
      const double w = m.textWidth(text, kHintSize, false) + kit::kSpaceTight;
      right -= w;
      m.addLabel(right, y, w, kRow, text, kHintSize, true);
      right -= kit::kSpaceTight;
      arrow(Icon::ChevronLeft, t.subtitleSearch.previous, first >= kColumns ? first - kColumns : 0);
    }
    m.addLabel(kLeft, y, right - kLeft, kRow, t.movieTv.cast, kHintSize, true);
    y += kRow + kit::kSpaceTight;
  }

  void cast() {
    const size_t count = std::count_if(title.people.begin(), title.people.end(), actor);
    if (state.castStart >= count) state.castStart = 0;
    if (!count) return;
    castHeading(count);
    const double h = StashPages::performerCardHeight(kWidthPerCard, 2);
    const double top = y;
    y += h + kit::kSpaceTight;
    // The cards end the column. Clamping a stale offset can only move
    // them down, so a row below the viewport needs no pictures yet.
    if (top - m.side_.position >= info::kFooterY - kit::kSpace) return;
    double x = kLeft;
    size_t seen = 0;
    for (size_t i = 0; i < title.people.size(); ++i) {
      const auto& p = title.people[i];
      if (!actor(p) || seen++ < state.castStart) continue;
      auto& b = button(x, kWidthPerCard, singleLine(p.title), PartKind::List);
      b.y = top;
      b.h = h;
      b.card = b.side = true;
      b.look = static_cast<int>(ListLook::None);
      b.icon = Icon::People;
      b.radius = kCardCorner;
      b.detail = singleLine(p.role);
      b.action = personLink(i);
      const double room = b.w - 2 * kit::kSpace;
      if (m.shortened(b.label, kit::kRowSize, room, 1) || m.shortened(b.detail, kHintSize, room, 1))
        b.tooltip = b.detail.empty() ? b.label : b.label + "\n" + b.detail;
      if (connected) MovieTvPages::infoPortrait(m, b, p);
      if (seen == state.castStart + kColumns) break;
      x += kWidthPerCard + kGalleryGap;
    }
  }
};

void Menu::Impl::InfoLayout::overview(const MovieTvTitle& title, bool connected) {
  const size_t start = m.buttons_.size();
  Overview column{m, t, state, title, connected};
  column.synopsis();
  column.credits();
  column.genres();
  column.cast();

  auto& side = m.side_;
  side.x = kLeft;
  side.y = info::kBodyY;
  side.w = info::kRight - side.x;
  side.h = info::kFooterY - kit::kSpace - side.y;
  side.max = std::max(0.0, column.y - side.y - side.h);
  side.position = std::clamp(side.position, 0.0, side.max);
  for (size_t i = start; i < m.buttons_.size(); ++i) {
    auto& b = m.buttons_[i];
    b.side = true;
    b.y -= side.position;
  }
}
