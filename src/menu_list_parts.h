// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>

// A content page's sizes beyond menu_style.h's: a view's icon piece in a
// tools well, a raised button's text from its ends, a count's size (dim,
// after its label), a round button in a row's right end (kit::kSpace in).
constexpr double kViewPieceW = 52, kButtonPadX = 20, kRowRoundSize = 40;
constexpr int kCountSize = 22;

// The parts of the browser's navigation column and of its content pages
// (the File explorer, the Library, Offline) that draw themselves:
// Menu::Button::look of a PartKind::List, drawn by Menu::drawListPart() (menu_list_parts.cpp).
enum class ListLook {
  None,
  NavSection,  // a navigation row (File explorer, Network …): its icon and label
  NavPlace,    // a place under File explorer: smaller, its label dim unless chosen
  PlacePin,    // a pinned place's pin at its row's end: faint, in the accent
  PagerDots,   // the places' pages: a dot each, the shown one (sliderValue of sliderMax) in the accent
  Heading,     // a list's column heading: semibold; the sorted one with its direction's arrow
  RowStars,    // a list row's stars (drawRating()): not shown while unrated, until pointed at
  Search,      // a search field in a tools row: its icon, text, and what it finds (`detail`)
  Section,     // a heading within a list (Offline's To go): semibold, dim, in line with the names
  Counted,     // a piece of a tools row's well: its label, then a count (`detail`), dim
  Badge,       // a label on a card's picture, from its top left corner ("VR · 8K"): not clickable
  LiveBadge,   // white on red
  FormatBadge,
  Viewers,
  Duration,
  Category,
  Channel,
  ExactChannel,
  ChannelLive,
  ChannelLink,
  Video,
  LiveResult,
  RelayTail,
  SearchShade,
  Device,
  Sources,
  Breadcrumb,
  GroupTitle,
  Creator,     // a card's channel, with its picture and note
  LockSource,  // the App lock page's tiles (menu_app_lock.cpp)
  Opening,     // over a card's picture while its video is looked up: dimmed, "Opening …" on it (or why it
               // can't be played, under a warning icon)
};

// The File explorer's and the Library's list columns as the language shown
// needs them (Menu::listFit(), listColumns()): how much further apart than
// kColumnGap rating and plays, plays and length, length and size, size and
// date go, and the length's, size's and date's widths.
struct ListFit {
  std::array<double, 4> apart{};
  double length = 0, size = 0, date = 0;
};
