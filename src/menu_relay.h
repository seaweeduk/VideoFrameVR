// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The menu's Relay page, while VideoFrameVR Relay is on
// (relay_link.h): the current visit and the native controls. Laid out and drawn by
// RelayPages, nested in Menu as StashPages is; its state is a
// RelayMenu, made as the page first shows.

#include "menu_internal.h"
#include "relay_sources.h"
#include "stash_images.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// The page's state, kept for the session while Relay is on.
struct RelayMenu {
  enum class Caller { Browser, Settings, Returning };
  Caller caller = Caller::Browser;
  struct Devices {
    enum class View { List, Setup, Add, Pairing, Frame, Computer, Confirm, Forget };
    View view = View::List;
    std::string pc;
    size_t saved = 0, found = 0;
    std::vector<RelayStatus::Found> discovered;
    void discover(const std::vector<RelayStatus::Found>& pcs);
  } devices;
  struct Mark {
    Menu::Impl::Icon icon;
    double x, y;
  };
  std::vector<Mark> marks;
  struct Rule { double x, y, width; };
  std::vector<Rule> rules;
  relay::SourcesView summary, presented;
  struct Panel {
    std::vector<Rule> rules;
    double codeY = 0, busyY = 0;
    std::string address, code;
    int remaining = 0;
  } panel;
  std::chrono::steady_clock::time_point pairingUntil;
  std::string digits;
  int64_t tick = 0;
  relay::BrowseSnapshot shown;
  relay::Search draft;
  std::string openAxis;  // which option owns the open Relay dropdown
  struct Row {
    int first, end;
    double top, heading;
    ListLook look;
    int groupSize = 0;
  };
  std::vector<Row> rows;
  std::vector<int> rowOf;
  static constexpr double kTailHeight = 96;
  double height = 0;
  int results = 0, added = 0;
  std::string channelPicture;
  bool restore = true;
  ListPlace place;
  std::optional<double> reported;
  void arrange(const relay::BrowseView& view);
  int rowAt(double y) const;
  struct Input {
    relay::SourcesView page;
    int index;
    std::string text;
    FolderListing files;  // isolated from the video browser and its saved places
    const auto& action() const { return page->actions[index]; }
  };
  std::optional<Input> input;
  bool promptShown = false;
  std::unique_ptr<ImageCache> pictures;
  std::vector<std::pair<std::string, int>> wanted;
};

struct Menu::Impl::RelayPages {
  using Button = Menu::Impl::Button;
  using Action = relay::BrowseAction::Type;

  static NavSource source(Impl& m);
  static void show(Impl& m);  // the page, as it was left
  static bool showAgain(Impl& m);  // ... unless Relay is off
  static void leave(Impl& m);
  static bool setupOffered(const Impl& m);
  static MenuCommand setUp(Impl& m);
  static std::string setupStatus(const Impl& m);
  // Info uses the browser's pictures while the selected video is on screen.
  static double layoutInfo(Impl& m, double leftY);
  static void leaveInfo(Impl& m);
  static void layout(Impl& m);
  static void drawHeading(Impl& m, cairo_t* cr);
  static void drawCard(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]);
  static void drawTail(const Impl& m, cairo_t* cr, const Button& b);
  static void update(Impl& m, const MenuView& view);  // the page's own part of a new view
  // Each frame: the pictures that came; Relay switched off.
  static void advance(Impl& m);
  static void drawMarks(const Impl& m, cairo_t* cr);
  static void layoutDialog(Impl& m);
  static void drawDialog(Impl& m, cairo_t* cr);
  static Icon serviceIcon(const std::string& id);
  static RelayMenu& state(Impl& m);
  // A card's picture key (Button::thumbPath), and what findPicture() and
  // pictureComing() say of one.
  static bool isPicture(const std::string& path);
  static cairo_surface_t* picture(const Impl& m, const std::string& path, double w);
  static bool pictureComing(const Impl& m, const std::string& path);
  static constexpr PictureSource kPictures{isPicture, picture, pictureComing};
  // The search.
  static const std::string& typed(const Impl& m);
  static void setText(Impl& m, const std::string& text);
  static MenuCommand submitText(Impl& m);
  static void stopEditing(Impl& m);
  static constexpr PageText kText{typed, setText, submitText, stopEditing};

 private:
  friend class RelayDialog;
  static const char* localSetupStatus(const Impl& m);
  static void syncDialog(Impl& m);
  static void follow(Impl& m);
  static void report(Impl& m);
  static std::string named(const char* sentence, const std::string& name);
  static MenuCommand navigate(Action type, uint64_t visit, std::string id = {}, std::string option = {});
  struct Tools;
  static MenuCommand editSearch(Impl& m, bool clear = false);
  static void layoutTools(Impl& m, const relay::BrowseView& view);
  static Icon formatIcon(const std::string& id);
  static std::string choiceName(const Impl& m, const relay::BrowseView& view, std::string_view list,
                                const relay::Choice& choice);
  static std::string formatName(const Impl& m, const relay::BrowseView& view, const std::string& id);
  static std::string resultCount(const Impl& m, const relay::BrowseView& view);
  static void layoutTail(Impl& m, const relay::BrowseView& view, double y);
  static void layoutEmptySearch(Impl& m, const relay::BrowseView& view);
  static void layoutHeader(Impl& m, const relay::BrowseView* view);
  static void layoutTrail(Impl& m, const relay::BrowseView& view, double right, const std::string& status);
  static void layoutChoices(Impl& m, const Button& opener, const std::vector<ToolPiece>& choices);
  static void layoutGrid(Impl& m, const relay::BrowseView& view);
  static void layoutCard(Impl& m, const relay::Card& item, ListLook look, double x, double y, double w);
  static void layoutExact(Impl& m, const relay::Card& item, Button& b);
  static void layoutBadges(Impl& m, const relay::Card& item, const Button& b);
  static void drawInfoHeading(const Impl& m, cairo_t* cr, const Button& b);
  static void drawInfoChannel(const Impl& m, cairo_t* cr, const Button& b);
  static void layoutStream(Impl& m, double y);
  static constexpr double kCoverAvatar = 174;
  struct InfoPictures { std::string cover, avatar; };
  static InfoPictures infoPictures(Impl& m, const relay::Card& card);
  static void setPictures(RelayMenu& st, std::vector<std::pair<std::string, int>> urls);
  static void layoutSources(Impl& m);
  static void clearInput(Impl& m);
  static MenuCommand chooseSource(Impl& m, const relay::SourcesView& page, int index);
  static MenuCommand submitSource(Impl& m, const relay::SourcesView& page, int index, std::string value);
  static void openImportFolder(Impl& m, const std::string& path);
  static void layoutImport(Impl& m);
  static void wantPictures(Impl& m, const relay::Grid& grid, int first, int end);
  static void layoutNoticeActions(Impl& m);
  static MenuCommand picker(Impl& m);
  // What the page says instead of a grid, centred where it would be:
  // where the link stands (its code while pairing), or the list's state.
  enum class Prompt { None, Settings, Search };
  struct Notice {
    Icon icon = Icon::None;
    std::string heading, code, hint;
    Prompt prompt = Prompt::None;
  };
  static Notice notice(const Impl& m);
  struct NoticeBox {
    double top, headingY, codeY, codeH, hintY, hintW, buttonY;
  };
  static NoticeBox measure(const Impl& m, const Notice& n);
};
