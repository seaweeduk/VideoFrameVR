// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_internal.h"
#include "movietv.h"
#include "movietv_stack.h"
#include "stash_images.h"

#include <memory>
#include <string>
#include <vector>

struct MovieTvMenu {
  std::string serverId;
  MovieTvStack stack;
  MovieTvStack::Home& home() {
    if (auto* search = std::get_if<MovieTvStack::Search>(&stack.top().screen)) return search->paging;
    return std::get<MovieTvStack::Home>(stack.top().screen);
  }

  // A new connection supplies a new home and picture callback together.
  struct Pictures {
    Pictures(const MovieTvView::Server& server, const MovieTvView::Connected& connected);
    ~Pictures();
    void dropDemand();

    // Info can show a different account from the saved browser stack.
    std::string serverId;
    std::shared_ptr<const MovieTvHome> home;
    uint64_t cleared;
    std::unique_ptr<ImageCache> cache;
    std::vector<ImageCache::Request> ahead;
  };
  std::unique_ptr<Pictures> pictures;
  std::vector<ImageCache::Request> visible;
  struct InfoArt {
    std::string backdrop, poster;
  } info;
  struct Progress {
    double x, bottom, width, fraction;
  };
  std::vector<Progress> progress;

  struct LetterRun {
    double at, position;
    double speed = 0, seconds = 0, rows = 0;
    bool advance(double now, double row);
  };
  std::optional<LetterRun> letterRun;
};

struct Menu::Impl::MovieTvPages {
  // Settings' sign-in: a dialog for what the owner's setup shows (a code,
  // servers to choose from, a method), Settings' own panel for what is typed.
  struct Login {
    // Add a server, or sign in again to a saved one that still answers.
    static MenuCommand start(Impl& m, const MovieTvService& service, bool again);
    // First-run setup's page lists every service and what its own search
    // found, so these skip Settings' search: a service's tile, a found
    // server's row, and a saved server's removal, asked in the dialog.
    static MenuCommand manual(Impl& m, const MovieTvService& service);
    static MenuCommand nearby(Impl& m, const MovieTvService& service, const MovieTvView::Nearby::Suggestion& found);
    static MenuCommand forget(Impl& m, const std::string& server);
    // Closes whatever is open here; the command ends a sign-in under way.
    static MenuCommand cancel(Impl& m);
    // As each view arrives: follows the setup, also one started outside
    // the menu, and opens or closes the dialog. Never while laying out: a
    // click may have moved on from the view.
    static void sync(Impl& m, const MovieTvView& view);
    static void dialog(Impl& m);
    static void drawDialog(const Impl& m, cairo_t* cr);
    static void focus(Impl& m, MovieTvSettings::Form::Step step);
    static void layout(Impl& m);
    static MenuCommand done(Impl& m);
   private:
    class Sheet;
    static void begin(Impl& m, const MovieTvService& service);
    static void confirmForget(Impl& m);
    static void syncRelink(Impl& m, const MovieTvView& view);
    static const MovieTvService* service(const Impl& m);
    static void close(Impl& m);
    static MenuCommand typeAddress(Impl& m);
    static MenuCommand link(Impl& m, const std::string& nearby = {});
    static MenuCommand find(Impl& m, bool password = false);
    static MenuCommand check(Impl& m, MovieTvView::Nearby::Suggestion suggestion = {}, const std::string& host = {});
    static MenuCommand submit(Impl& m, bool quick = false);
    static MenuCommand submitToken(Impl& m, const std::string& host = {});
    static MenuCommand retryPassword(Impl& m);
    static MenuCommand back(Impl& m);
    static bool challenged(const Impl& m, const MovieTvError& error);
  };
  static void sources(Impl& m, std::vector<NavSource>& out);
  static void show(Impl& m, const std::string& serverId);
  static const MovieTvView::Server* selectSaved(MediaServersPage& page, const MovieTvView& view,
                                                const std::string& id);
  static void serverChoices(Impl& m, std::vector<Tile>& choices);
  static void savedRow(Impl& m, GroupLayout& group, const MovieTvView::Server& server, bool selected);
  static void manageServer(Impl& m, PageLayout& page, const MovieTvView::Server& server);
  static Action relink(Impl& m, const std::string& serverId, const MovieTvAbilities& can);
  static void start(Impl& m, const MovieTvView::Server& server);
  static void changed(Impl& m);
  static void openLibrary(Impl& m, const MovieTvLibrary& library);
  static void openItem(Impl& m, const MovieTvItem& item);
  static void openCredits(Impl& m, const std::vector<MovieTvItem>& people);
  static void openList(Impl& m, std::string name, MovieTvQuery query);
  static const std::string& typed(const Impl& m);
  static void setText(Impl& m, const std::string& text);
  static MenuCommand submitText(Impl& m);
  static void stopEditing(Impl& m);
  static constexpr PageText kText{typed, setText, submitText, stopEditing};
  static void searchButton(Impl& m, double& right, double y);
  static void layoutSearch(Impl& m, MovieTvStack::Search& search, std::vector<ImageCache::Request>& ahead);
  static void drawSearch(Impl& m, cairo_t* cr, const MovieTvStack::Search& search);
  static void path(Impl& m);
  static void foldedPath(Impl& m, size_t end, double x);
  static void libraryTools(Impl& m, MovieTvStack::Grid& grid);
  static void letterRail(Impl& m, MovieTvStack::Grid& grid);
  static constexpr double kRailWidth = 48;
  static void layoutLibrary(Impl& m, MovieTvStack::Grid& grid, std::vector<ImageCache::Request>& ahead);
  struct FilterLayout;
  static void layoutFilters(Impl& m, MovieTvStack::Grid& grid, double x);
  static bool scrollFilters(Impl& m, double rows);
  static void scrollLetter(Impl& m);
  static void drawLetter(Impl& m, cairo_t* cr, const MovieTvList& list);
  static void layoutRetry(Impl& m);
  static void layoutShow(Impl& m, MovieTvShow& show);
  static void drawShow(Impl& m, cairo_t* cr, const MovieTvShow& show);
  static bool showAgain(Impl& m);
  static void leave(Impl& m);
  static void update(Impl& m, const MenuView& view);
  static void advance(Impl& m, const MenuView& view);
  static void layout(Impl& m);
  static void drawHeading(Impl& m, cairo_t* cr);
  static std::string offlinePicture(const Offline::Download& d);
  static void offlineRow(Impl& m, Button& row, const Offline::Download& d);

  static bool infoConnected(Impl& m);
  static void infoPerson(Impl& m, const MovieTvItem& person);
  static void infoGenre(Impl& m, const MovieTvItem& tag);
  // Begin the layout with the cover, then add visible cast cards.
  static void infoArt(Impl& m);
  static void infoDownload(Impl& m, const MovieTvVersion& version);
  static void infoPortrait(Impl& m, Button& b, const MovieTvItem& person);
  static void drawInfoArt(Impl& m, cairo_t* cr);
  static void drawInfoPortraits(Impl& m, cairo_t* cr);
  static void leaveInfo(Impl& m);
  static void advanceInfo(Impl& m, const MenuView& view);

  static bool isPicture(const std::string& key);
  static cairo_surface_t* picture(const Impl& m, const std::string& key, double w);
  static bool pictureComing(const Impl& m, const std::string& key);
  static constexpr PictureSource kPictures{isPicture, picture, pictureComing};

 private:
  static MovieTvMenu& state(Impl& m);
  static void openInfoItem(Impl& m, const MovieTvItem& item);
  static const MovieTvView::Server* server(const Impl& m, const MenuView& view);
  static void syncPictures(MovieTvMenu& st, const MovieTvView::Server* server,
                           const MovieTvView::Server* before = nullptr);
  static void wantPictures(MovieTvMenu& st, const MovieTvView::Server& server,
                           std::vector<ImageCache::Request> ahead = {});
  static const ImageCache::Request* request(const Impl& m, const std::string& key);

  static constexpr int kWideColumns = 5, kPosterColumns = 6, kGridColumns = 7;
  static ImageCache::Request pictureRequest(const MovieTvItem& item, ImageCache::Kind shape, double w);
  static constexpr double kScrollStep = 100, kTick = 34, kTickInset = 10, kProgressH = 6;
  struct Shelf;
  static void layoutHome(Impl& m, const MovieTvHome& home, std::vector<ImageCache::Request>& ahead);
  static void shelf(Impl& m, const Shelf& row, size_t index, double y, bool visible,
                    std::vector<ImageCache::Request>& ahead);
  static void heading(Impl& m, const Shelf& row, size_t index, double y);
  static double cardHeight(double w, ImageCache::Kind shape);
  static Button& card(Impl& m, const MovieTvItem& item, ImageCache::Kind shape,
                      double x, double y, double w);
  static void drawCards(Impl& m, cairo_t* cr);
  static void drawCard(Impl& m, cairo_t* cr, const Button& b);

  static constexpr double kRatingW = 196;
  static double titleRating(Impl& m, const MovieTvItem& item, double x, double y, bool alignRight);
  static Button& watchedButton(Impl& m, const MovieTvItem& item, bool all);
  static Button& favoriteButton(Impl& m, const MovieTvItem& item);
  static constexpr double kTitlePosterW = 360, kTitlePosterH = 540, kFileDetailsW = 440;
  static constexpr double kVersionCaretRoom = 36;
  static constexpr int kFilmSize = 48, kLongFilmSize = 40;
  struct TitleLayout;
  struct CreditRow;
  static constexpr int kCastColumns = 8;
  static double titleTags(Impl& m, const MovieTvTitle& title, double left, double y, double right);
  static double creditsButton(Impl& m, const MovieTvTitle& title, double right, double y, bool compact);
  static double filmPeople(Impl& m, const MovieTvTitle& title, double y);
  static void layoutTitle(Impl& m, MovieTvFilm& film);
  static void drawTitle(Impl& m, cairo_t* cr, const MovieTvFilm& film);
  static MenuCommand closeReview(Impl& m, const MovieTvReview& confirmed = {});
  static MenuCommand play(Impl& m, const std::string& item, const std::string& version, bool fromStart,
                          const MovieTvShow* listing = nullptr);
  static const MovieTvAbilities& abilities(const Impl& m);
  static bool downloadable(const Impl& m, const MovieTvPlay& play, const MovieTvTitle& title,
                           const MovieTvVersion& version);
  static MenuCommand downloadMovie(Impl& m, const MovieTvPlay& play, const MovieTvTitle& title,
                                   const MovieTvVersion& version);
  static MenuCommand rate(Impl& m, const std::string& item, float stars);
  static MenuCommand mark(Impl& m, const std::string& item, bool watched);
  static void titleArt(Impl& m, const MovieTvItem& item);
  static void drawTitleArt(Impl& m, cairo_t* cr, const Button& b);

  struct ShowLayout;
  static constexpr double kShowPosterW = 160, kShowPosterH = 240, kShowBackdropH = 320;
  static constexpr int kShowTitleSize = 40, kShowSummarySize = 23;
  static constexpr double kShowTitleH = 50, kShowFactsH = 34, kShowSummaryY = 98;
  static constexpr double kShowSummaryW = 1100, kShowLine = 32, kShowMoreW = 92;
  static constexpr double kSeasonPiece = 64, kEpisodeStillW = 192, kEpisodeStillH = 108;
  static constexpr double kEpisodeH = 116, kEpisodeLine = 28, kEpisodeSummaryY = 48;
  static constexpr double kEpisodeInfoW = 256, kEpisodeInset = 12;
  static constexpr double kEpisodeRing = 22;
};
