#pragma once

// The menu's Relay page, while VideoFrameVR Relay is on
// (relay_link.h): its lists as tabs, each a grid of cards that open
// their video when pressed, and its search. Laid out and drawn by
// RelayPages, nested in Menu as StashPages is; its state is a
// RelayMenu, made as the page first shows.

#include "menu_internal.h"
#include "relay_sources.h"
#include "stash_images.h"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace deovr {
struct List;
struct Lists;
}

// The page's state, kept for the session while Relay is on.
struct RelayMenu {
  std::string pc;      // list ids and searches belong to this PC
  std::string tab;     // the list shown, by its id; none: the first
  std::string typed;   // the search's words, as typed
  std::string sent;    // ... as last sent
  struct Input {
    relay::SourcesView page;
    int index;
    std::string text;
    FolderListing files;  // isolated from the video browser and its saved places
    const auto& action() const { return page->actions[index]; }
  };
  std::optional<Input> input;
  bool promptShown = false;
  // Each list's place, by its id: kept when another shows or the lists
  // change, and found again (placePending) in the next layout.
  std::map<std::string, ListPlace> places;
  bool placePending = true;
  uint64_t generation = 0;  // the lists' (RelayLists::generation) last laid out
  // The cards' pictures, each from its own address, made as they are first
  // wanted; what was last asked of the cache.
  std::unique_ptr<ImageCache> pictures;
  std::vector<std::string> wanted;
  int wantedWidth = 0;
};

struct Menu::Impl::RelayPages {
  using Button = Menu::Impl::Button;

  // The page's row in the navigation column at y; where the next goes.
  static double layoutNavigation(Impl& m, double y);
  static void show(Impl& m);  // the page, as it was left
  static bool showAgain(Impl& m);  // ... unless Relay is off
  static void leave(Impl& m);
  static void layout(Impl& m);
  static void drawHeading(Impl& m, cairo_t* cr);
  static void update(Impl& m, const MenuView& view);  // the page's own part of a new view
  // Each frame: the pictures that came; Relay switched off.
  static void advance(Impl& m);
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
  static RelayMenu& state(Impl& m);
  static const deovr::List* shownList(Impl& m);
  static void showTab(Impl& m, const std::string& id);
  static void layoutTabs(Impl& m, double right);
  static void layoutMore(Impl& m, const Button& opener, const deovr::Lists& lists, const std::vector<int>& hidden);
  static void layoutGrid(Impl& m, const deovr::List& list);
  static void layoutSources(Impl& m);
  static void clearInput(Impl& m);
  static MenuCommand chooseSource(Impl& m, const relay::SourcesView& page, int index);
  static MenuCommand submitSource(Impl& m, const relay::SourcesView& page, int index, std::string value);
  static void openImportFolder(Impl& m, const std::string& path);
  static void layoutImport(Impl& m);
  static void wantPictures(Impl& m, const deovr::List& list, int first, int end, int page, double pictureW);
  static void layoutLink(Impl& m);
  static MenuCommand picker(Impl& m);
  // What the page says instead of a grid, centred where it would be:
  // where the link stands (its code while pairing), or the list's state.
  struct Notice {
    Icon icon = Icon::None;
    std::string heading, code, hint;
    bool settings = false;  // a button to the Relay setting under it
  };
  static Notice notice(const Impl& m);
  struct NoticeBox {
    double top, headingH, codeH, hintH, hintW, buttonY;
  };
  static NoticeBox measure(const Impl& m, const Notice& n);
};
