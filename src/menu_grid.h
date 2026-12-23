// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_internal.h"
#include "menu_style.h"

// A scrolling grid's window in items. [first, end) includes the extra
// row laid out for scrolling; page counts only whole rows.
struct Menu::Impl::CardGrid {
  int first, end, page;
  double width;

  struct Cell {
    double x, y, w, h;
  };

  static double wideHeight(double w) {
    return kCardIn + std::round((w - 2 * kCardIn) * 9 / 16) + kCardNameGap + 3 * kCardLine + kit::kSpace;
  }

  // The page sets the list edges and scroll position. Give the full count,
  // even when addCard will put a placeholder in a cell still loading.
  template <class AddCard>
  static CardGrid layout(Impl& m, int count, double x0, int columns, double gap,
                         double (*height)(double), AddCard addCard) {
    const double w = m.gridCellWidth(x0, columns, gap);
    const double h = height(w), rowH = h + gap;
    int first, end;
    m.gridRows(count, columns, rowH, first, end);
    for (int i = first; i < end; ++i) {
      const int cell = i - first;
      const double x = x0 + (cell % columns) * (w + gap);
      const double y = m.list_.top + (cell / columns - m.list_.fraction) * rowH;
      addCard(i, Cell{x, y, w, h});
    }
    m.addScrollbar();
    return {first, end, m.list_.rows * columns, w};
  }
};
