#include "menu_sources.h"

#include "menu_style.h"

size_t Menu::Impl::NavSource::last(const Impl& m) const {
  const auto it = m.navigation_.lastPage.find(id);
  if (it != m.navigation_.lastPage.end())
    for (size_t i = 0; i < pages.size(); ++i)
      if (pages[i].id == it->second) return i;
  return initial;
}

// Page in the column itself. The arrows stay put even on a short last page.
int Menu::Impl::NavSource::pager(Impl& m, double y, int& offset, int capacity, int count, bool places) {
  if (count <= capacity) {
    offset = 0;
    return count;
  }
  const int shown = capacity - 1;
  offset = std::clamp(offset, 0, count - 1) / shown * shown;
  const auto& t = m.text();
  constexpr double left = kNavLeft + kNavIndent, right = kNavLeft + kNavWidth - kNavButton;
  for (bool next : {false, true}) {
    const char* tip = next ? (places ? t.morePlaces : t.relay.more) : (places ? t.previousPlaces : t.back);
    auto move = [&offset, step = next ? shown : -shown] {
      offset += step;
      return MenuCommand{};
    };
    Button& b = m.addRound(next ? Icon::Chevron : Icon::ChevronLeft, tip, move,
                           next ? right : left, y, kNavButton);
    b.panel = kBrowser;
    b.bare = true;
    b.iconSize = 26;
    b.disabled = next ? offset + shown >= count : offset == 0;
  }
  const int current = offset / shown, total = (count + shown - 1) / shown;
  if (total > 10) {
    const auto label = std::to_string(current + 1) + " / " + std::to_string(total);
    const double w = m.textWidth(label, kit::kPlaceSize, false) + 2;
    m.addLabel((left + kNavButton + right - w) / 2, y, w, kNavButton, label, kit::kPlaceSize, true);
    return shown;
  }
  Button dots;
  dots.panel = kBrowser;
  dots.part = PartKind::List;
  dots.look = static_cast<int>(ListLook::PagerDots);
  dots.x = left + kNavButton;
  dots.y = y;
  dots.w = right - dots.x;
  dots.h = kNavButton;
  dots.sliderValue = current;
  dots.sliderMax = total;
  m.buttons_.push_back(dots);
  return shown;
}

void Menu::Impl::NavSource::draw(Impl& m, double& y, int room) const {
  const auto& target = pages[room ? 0 : last(m)];
  Button& heading = m.navRow(title, icon, target.selected, y, false, target.open);
  if (m.textWidth(title, heading.fontSize, false) > m.navLabelWidth(heading)) heading.tooltip = title;
  y += kNavRowH + kit::kSpacePiece;
  if (!room) return;

  constexpr double step = kPlaceRowH + kit::kSpacePiece;
  const int count = static_cast<int>(pages.size()) - 1;
  auto& first = m.navigation_.pageOffset;
  const int shown = pager(m, y + (room - 1) * step, first, room, count);
  for (int i = first; i < std::min(first + shown, count); ++i) {
    const auto& page = pages[i + 1];
    Button& row = m.navRow(page.label, page.icon, page.selected, y + (i - first) * step, true, page.open);
    row.thumbPath = page.thumbPath;
    if (m.textWidth(page.label, row.fontSize, false) > m.navLabelWidth(row)) row.tooltip = page.label;
  }
  y += std::min(room, count) * step;
}
