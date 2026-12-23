// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_movietv.h"

#include "menu_movietv_settings.h"
#include "menu_style.h"

using Search = MovieTvStack::Search;

void Menu::Impl::MovieTvPages::searchButton(Impl& m, double& right, double y) {
  m.headerRound(right, Icon::Search, m.text().movieTv.search, [&m] {
    auto& stack = state(m).stack;
    stack.leave(m.list_.offset + m.list_.fraction);
    stack.search(m.text().movieTv.search);
    changed(m);
    m.editing_ = true;
    return MenuCommand{};
  }).y = y;
}

const std::string& Menu::Impl::MovieTvPages::typed(const Impl& m) {
  static const std::string none;
  if (!m.movieTv_) return none;
  if (auto* grid = std::get_if<MovieTvStack::Grid>(&m.movieTv_->stack.top().screen))
    return grid->filters.search();
  auto* search = std::get_if<Search>(&m.movieTv_->stack.top().screen);
  return search ? search->typed : none;
}

void Menu::Impl::MovieTvPages::setText(Impl& m, const std::string& text) {
  if (text.size() > 400) return;
  if (auto* search = std::get_if<Search>(&state(m).stack.top().screen)) {
    search->typed = text;
    m.typedChanged();
  } else if (auto* grid = std::get_if<MovieTvStack::Grid>(&state(m).stack.top().screen)) {
    if (const auto* filter = grid->filters.current(grid->list)) {
      grid->filters.search(*filter, text, m.text().movieTv);
      m.browserChanged();
    }
  }
}

MenuCommand Menu::Impl::MovieTvPages::submitText(Impl& m) {
  auto& entry = state(m).stack.top();
  if (auto* search = std::get_if<Search>(&entry.screen)) {
    search->submit();
    entry.position = 0;
    changed(m);
  } else {
    stopEditing(m);
  }
  return {};
}

void Menu::Impl::MovieTvPages::stopEditing(Impl& m) {
  if (auto* search = std::get_if<Search>(&state(m).stack.top().screen)) search->typed = search->sent;
  m.editing_ = false;
  m.dirty_ = true;
}

void Menu::Impl::MovieTvPages::layoutSearch(Impl& m, Search& search, std::vector<ImageCache::Request>& ahead) {
  const bool editing = m.editingFilter();
  m.list_.top = kGridTop;
  if (editing) m.list_.bottom = kKeyboardY - kit::kSpace;
  if (auto* results = std::get_if<MovieTvHome>(&search.results)) layoutHome(m, *results, ahead);
  double right = kContentRight;
  if (std::holds_alternative<MovieTvError>(search.results)) {
    layoutRetry(m);
    right = m.buttons_.back().x - kit::kSpace;
  } else if (m.list_.count > m.list_.rows) {
    right = m.toolsJumps(kBrowserToolsY,
        [&m] { m.list_.setPosition(0); return MenuCommand{}; },
        [&m] { m.list_.setPosition(m.list_.count - m.list_.rows); return MenuCommand{}; });
  }
  m.toolsSearch(kContentLeft, kBrowserToolsY, right, search.typed, m.text().movieTv.searchHint, editing,
      [&m] {
        m.editing_ = m.dirty_ = true;
        return MenuCommand{};
      },
      [&m] {
        setText(m, {});
        submitText(m);
        m.editing_ = true;
        return MenuCommand{};
      });
  if (editing) m.layoutKeyboard();
}

void Menu::Impl::MovieTvPages::drawSearch(Impl& m, cairo_t* cr, const Search& search) {
  if (m.list_.count) return drawCards(m, cr);
  if (auto* error = std::get_if<MovieTvError>(&search.results))
    return m.drawEmptyPage(cr, Icon::Warning, movieTvErrorText(*error));
  if (std::holds_alternative<Search::Empty>(search.results)) return;
  const auto& t = m.text().movieTv;
  if (std::holds_alternative<MovieTvHome>(search.results)) return m.drawEmptyPage(cr, Icon::Search, t.noResults);
  m.drawEmptyPage(cr, Icon::Refresh, t.loading);
}
