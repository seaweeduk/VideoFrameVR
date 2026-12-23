#pragma once

#include "menu_internal.h"

// The first page is the source's home. The others appear underneath it.
// Selections are remembered by id, not position.
struct Menu::Impl::NavSource {
  struct Row {
    std::string id, label;
    Icon icon;
    bool selected;
    std::function<void()> open;
    std::string thumbPath;
  };
  std::string id, title;
  Icon icon;
  std::vector<Row> pages;
  size_t initial = 0;  // before the first visit

  // Returns the number of rows to draw, reserving the last slot for paging if needed.
  static int pager(Impl& m, double y, int& offset, int capacity, int count, bool places = false);
  void draw(Impl& m, double& y, int room) const;
  size_t last(const Impl& m) const;
};
