// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// The menu's Stash pages (docs/stash.md): the navigation's Stash section,
// Home, the Scenes page with its filter rail, chips and full lists, the
// Performers and Studios pages and a page for each, the strip's Info tab,
// and the Settings group with the server's editor. Laid out and drawn by
// StashPages, nested in Menu, so the core menu has only a call here and
// there; its state is a StashMenu, kept for the session.

#include "menu_internal.h"
#include "media_server.h"
#include "menu_stash_browse.h"
#include "stash_catalog.h"
#include "stash_sync.h"
#include "stash_write_back.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <variant>
#include <vector>

// How a Stash button is drawn (Menu::Button::look of a PartKind::Stash).
enum class StashLook {
  None,
  // Over a scene's list row, not clickable: its plays, studio, release
  // date and length (`plays`, `size`, `date`, `caption`) in their columns,
  // and the downloaded tick.
  SceneColumns,
  // A rail or full list row: name and count, flush; included in the accent
  // (latched), left out red with ⊘ on a faint red (dim).
  Facet,
  Exclude,  // its ⊘ target beside it: flush, red while pointed; red while on
  Chip,     // an active filter above the results: included latched, left out red with ⊘
  Link,     // "All tags …": text in the accent on a row
  Action,   // a button with an icon before its label (or only a label), its padding by its height
  Field,    // a text field (a search's icon first), its text from the left; ringed while typed into (on)
  // Scene details on Info (menu_stash_scene.cpp):
  // a tag chip (label and size the count; latched chosen, dim a link such
  // as "+N more"); a wide button with an icon, its label and size a count
  // on the right.
  TagChip,
  Go,
  PerformerCard,  // a performer's card: portrait (2:3), name, then two lines; played count on it
  CoStar,         // a co-star on the performer page: round portrait, name, count; chosen blue (on)
  Studio,  // a studio's card: its logo (stashId), name and two lines
  Shelf,   // a Home shelf's heading: title, a dim note, and "See all" at the right
  Warning,  // a problem to act on: a red warning sign, then its label
};
enum class StashIcon { None, Stash, Scenes, Performers, Studios, Pin, Shuffle, Filters, Ban,
                       Undo, Back };

// The Info tab's page (menu_stash_scene.cpp): what it shows of the playing
// video, kept while the same video plays.
struct StashSceneTab {
  // What the right column shows: the scene's details and tags, similar
  // scenes in their place, or Add tags while they are edited.
  enum class Column : uint8_t { About, Similar, AddTags };
  // The video the choices are for, and what was chosen there; all of it
  // starts afresh with another video.
  struct Video {
    std::string path;
    std::optional<int64_t> scene;  // its Stash id; none: Stash doesn't know it
    std::vector<int64_t> tags;  // chosen, by the first Stash id of each merged tag
    Column column = Column::About;
    bool tagsOpen = false, detailsOpen = false;  // About's sections, kept while it shows another
    double scroll = 0;  // the right column's position, kept while away
    // "Saved: 2 added": its edit's save worked, said until a tag is tapped
    // or the tags are edited again.
    std::optional<std::string> savedNote;
  };
  Video video;
  int tagOrder = 0;      // StashSceneStrings::tagOrders
  double otherSide = 0;  // the side column's position of the page before (the rail)
  // Similar scenes, made when first shown, and what for: the catalog's
  // generation, the scenes hidden away from home's, the scene and whether
  // its male performers count.
  struct SimilarScenes {
    struct For {
      uint64_t catalog = 0, away = 0;
      int64_t scene = 0;
      bool male = false;
      bool operator==(const For& o) const {
        return catalog == o.catalog && away == o.away && scene == o.scene && male == o.male;
      }
      bool operator!=(const For& o) const { return !(*this == o); }
    };
    std::optional<For> madeFor;
    std::vector<std::pair<int, std::string>> scenes;  // scene index, why
  };
  SimilarScenes similar;
  // How many scenes the chosen tags give, and what for.
  struct SceneCount {
    struct For {
      std::vector<int64_t> tags;
      uint64_t catalog = 0;
      StashFormat format = StashFormat::VR;
      bool operator==(const For& o) const { return tags == o.tags && catalog == o.catalog && format == o.format; }
      bool operator!=(const For& o) const { return !(*this == o); }
    };
    std::optional<For> madeFor;
    int scenes = 0;
  };
  SceneCount count;
  // Edit tags (with write-back on), by the first Stash id of each merged
  // tag: those added, and those struck (to be removed, or an added one
  // taken back); nothing is sent until Save. None while the tags are only
  // shown.
  struct TagEdit {
    std::vector<int64_t> added, struck;
    std::string search;    // Add tags' find field's words
    bool sent = false;     // Save sent them (StashTagSave says how it goes); a change after it takes it back
    bool confirm = false;  // Cancel asks first whether to throw the changes away (after a failed save too)
    void changed() { sent = confirm = false; }
  };
  std::optional<TagEdit> editing;
  bool adding() const { return video.column == Column::AddTags; }  // only while editing
  bool sent() const { return editing && editing->sent; }
  bool confirming() const { return editing && editing->confirm; }
  // Add tags' rows, tag indexes, and what they were made for: the find
  // field's words and the catalog's generation.
  struct TagsFound {
    struct For {
      std::string search;
      uint64_t catalog = 0;
      bool operator==(const For& o) const { return search == o.search && catalog == o.catalog; }
      bool operator!=(const For& o) const { return !(*this == o); }
    };
    std::optional<For> madeFor;
    std::vector<int> tags;
  };
  TagsFound found;
  // Save's request, from Save until Stash answers, whatever shows meanwhile
  // (one at a time): its scene, the tags it adds and removes (by the first
  // Stash id of each merged tag), and what the note says once it worked.
  struct Sending {
    int64_t scene = 0;
    std::vector<int64_t> added, removed;
    std::string summary;
  };
  std::optional<Sending> sending;
  // Saves that worked, one per scene, shown over the catalog's tags until a
  // sync after the last of them.
  struct SavedTags {
    int64_t scene = 0;
    int64_t at = 0;  // the last save's time (Unix seconds)
    std::vector<int64_t> added, removed;
  };
  std::vector<SavedTags> saved;
  const SavedTags* savedTags(int64_t scene) const {
    for (const SavedTags& s : saved)
      if (s.scene == scene) return &s;
    return nullptr;
  }
  // What the page last showed, to redraw it when that changes: the
  // catalog's generation, the last sync (none while one
  // runs) and how a tag save goes (none without write-back).
  struct Shown {
    uint64_t catalog = 0;
    std::optional<int64_t> lastSync;
    std::optional<StashTagSave::State> save;
    bool operator==(const Shown& o) const {
      return catalog == o.catalog && lastSync == o.lastSync && save == o.save;
    }
    bool operator!=(const Shown& o) const { return !(*this == o); }
  };
  std::optional<Shown> shown;
};

// A performer's or a studio's page shows its scenes with the Scenes page's
// list, rail and results, and a pinned list shows in the Scenes page's
// place: a list put aside meanwhile, as it was left.
struct StashSavedList {
  StashList list;
  std::optional<StashList> undo;
  double scroll = 0, rail = 0;
  bool fullByName = false;
  ListPlace place;
};

// A performer's or a studio's list, kept for coming back to the same one.
struct StashKeptList {
  int64_t id = 0;
  StashSavedList saved;
};

// The Performers page's state: its model's, where its grid and rail were
// left, her list kept for coming back to her, and where her profile is.
struct StashPerformersState : StashPerformersBrowse {
  double scroll = 0, railPosition = 0;  // the grid's position (rows) and the rail's, while away
  std::optional<StashKeptList> her;
  // The performer page's profile: where it is, and whether a picture of it
  // is still coming (it is redrawn when one arrives).
  double profileX = 0, profileTop = 0, profileBottom = 0;
  std::optional<double> coStarsTop;  // "Often with", where there is room for it
  bool waiting = false;
};

// The Studios page's own state and a studio page's (menu_stash_studios.cpp).
struct StashStudiosPage;

// The focused field also determines which form is on screen.
constexpr int kStashAddress = 0, kStashUser = 1, kStashPassword = 2;

// The Stash pages' state for the session: what they browse (StashBrowse),
// and how they show it.
struct StashMenu : StashBrowse {
  int64_t performer = 0, studio = 0;  // whose page shows, by Stash id
  bool railShown = true;
  bool gallery = true;
  double scroll = 0;  // the results' position (rows), kept while away or in a full list
  // ... and the results' place, put back once they are laid out again
  // (placePending).
  ListPlace place;
  bool placePending = false;
  // What the keyboard types into.
  enum class Typing { Search, FullSearch, PinName, Server, Performers, Studios, Tags } typing =
      Typing::Search;
  // Server address and, when requested, a one-time login.
  int field = kStashAddress;
  std::array<std::string, 3> draft;
  bool signingIn() const { return field == kStashUser || field == kStashPassword; }
  bool canSubmitServer() const;
  bool notHere = false;  // the results say Stash's videos aren't here (layoutNotHere())
  // The editor can also be opened for a saved server that is off.
  ServerKind draftKind = ServerKind::Stash;
  bool showPassword = false;
  // Save's sign-in (MenuServices::signInStash()): Connecting, with the
  // fields as they were sent, or Failed with why. Whatever changes what Save
  // would send (typing into a field, Verify certificate) goes back to
  // Editing, dropping a request, so an answer is only ever applied to the
  // fields it was asked for.
  using SignIn = StashSignIn;
  class ServerSave {
   public:
    bool connecting() const { return std::holds_alternative<Connecting>(state_); }
    std::optional<std::string> error() const;
    void connect(std::future<SignIn> answer) { state_ = Connecting{std::move(answer)}; }
    // Connecting's answer once it has come, back to Editing.
    std::optional<SignIn> answer();
    void fail(std::string why) { state_ = Failed{std::move(why)}; }
    void edit() { state_ = Editing{}; }

   private:
    struct Editing {};
    struct Connecting {
      std::future<SignIn> answer;
    };
    struct Failed {
      std::string error;
    };
    std::variant<Editing, Connecting, Failed> state_;
  };
  ServerSave save;
  // The last Save found another kind at the address than its fields were
  // for, and that one was set up: its name, said in Settings until the
  // section is left or changed.
  std::string foundOther;
  // The host whose certificate the fields accept without verifying it (as
  // StashSettings::unverifiedHost).
  std::string draftUnverified;
  // The Scenes page's list: its own, or a pinned list shown in its place
  // (openPin()) with its own put aside; which pin, none once unpinned while
  // shown (Pin takes it back).
  struct OwnScenes {};
  struct PinShown {
    std::optional<std::string> pin;
    StashSavedList own;
  };
  std::variant<OwnScenes, PinShown> scenesList;
  PinShown* pinShown() { return std::get_if<PinShown>(&scenesList); }
  const PinShown* pinShown() const { return std::get_if<PinShown>(&scenesList); }
  // While a performer's or a studio's page shows its scenes in the list
  // (enterList()): the Scenes page's, put aside.
  std::optional<StashSavedList> scenesAside;
  enum class PinState { Unloaded, NewIds, Ready };
  PinState pinState = PinState::Unloaded;
  std::future<LoadedStashPins> pendingPins;
  int pinIndex(const std::string& id) const;
  void addPin(std::string name, const StashList& pinned);
  void savePins();
  // The kind of server all of this was chosen on (attach()): the pins are
  // its own, as are the ids in every list.
  ServerKind kind = ServerKind::Stash;

  StashSceneTab sceneTab;

  // What the pages last showed, to redraw them when that changes.
  uint64_t shownCatalog = ~0ull, shownLibrary = ~0ull;
  StashSettings settings;
  bool settingsTaken = false;  // the browsing format and sorts are taken once
  double railPosition = 0;   // the Scenes page's rail, while away
  StashPerformersState performers;
  std::string studioSearch;  // the Studios page's
  bool bandPending = false;  // a studio's logo was not there when its page was drawn
  std::shared_ptr<StashStudiosPage> studios;
  StashStatus status;
  std::optional<long> minute;  // the one the status was last drawn in ("synced 2 min ago")
  // The pinned list whose name is typed (Typing::PinName), by its place in
  // pins: from Rename (startRename()) to endRename(); none meanwhile.
  std::optional<int> renaming;

  size_t firstFolder = 0;  // keep the page when returning from the folder picker
  // First scene of the dry run, or the summary when no page is selected.
  std::optional<size_t> previewStart;
  bool shownWriteBack = false;  // there was one: its status, and its send's state and error
  StashWriteBackStatus shownWriteBackStatus;
  StashSendPlan::State shownSendState = StashSendPlan::State::None;
  std::string shownSendError;

  // Where the last layout put what the heading draws.
  double titleX = 0, titleRight = 0, resultsX = 0, resultsTop = 0, fullTitleX = 0, fullTitleRight = 0;
  // The scene list's columns: how much further apart their headings need
  // them, in this language (StashPages::sceneApart()).
  struct {
    const Strings* strings = nullptr;
    std::array<double, 3> apart{};
  } sceneApart;
};

enum class Lamp;

// Live details for the active library. Other saved setups only have an address.
struct StashSettingsShown {
  std::string foundOther;  // the last Save set up another kind than was chosen
  bool connected = false;  // Stash runs (Menu::stash_); else only its server
  // A row of Stash's library folders: its field, what was found about it,
  // and the other places its videos are in, each with Use.
  struct Use {
    std::string text, tooltip, folder;
    StashFolderMap map;
    bool first = false;  // where they are, not where they are too: the one to take
  };
  struct Folder {
    std::string folder;  // as Stash has it
    std::string name;    // ... as said above its field; empty: nothing is
    std::string here;    // where its videos play from here; empty: from Stash
    std::string fromServer;  // what its field says then
    std::string tooltip;
    std::vector<std::string> lines;
    std::vector<Use> uses;
  };
  // None before the first sync has listed them.
  std::vector<Folder> folders;
  std::string looking;  // the search for them under way
  // The connection: its lamp (Lamp, menu_parts.h), what it says, and what
  // the copy in use holds.
  Lamp lamp{};
  std::string state, scenes, counts;
  bool syncing = false, signIn = false, certificate = false, firstSync = false;
  std::string writeBackLine;  // what waits or was sent, and what went wrong
};

struct Menu::Impl::StashPages {
  using Button = Menu::Impl::Button;
  using ListItem = Menu::Impl::ListItem;

  // Menu hooks.
  static void attach(Impl& m);  // setStash(): Stash is on
  // ... anew: what the Home and Studios pages made from the last one's
  // catalogs is made again.
  static void staleHome(Impl& m);
  static void staleStudios(Impl& m);
  static void update(Impl& m);  // each frame
  static NavSource source(Impl& m);
  static void ensurePinIds(Impl& m);
  static void layoutCard(Impl& m, double x, double w, double bottom);  // "Use Stash?"
  // Settings > Media servers, alongside movie and TV servers.
  static StashSettingsShown settingsShown(Impl& m);
  static Action syncAction(Impl& m, const StashSettingsShown& shown);
  static void savedRow(Impl& m, GroupLayout& group, const StashSettings& saved,
                       const StashSettingsShown& shown, bool selected);
  static void manageServer(Impl& m, PageLayout& page, const StashSettings& saved, const StashSettingsShown& shown);
  static void layoutOptions(Impl& m);
  static void optionRow(Impl& m, DialogLayout& box, const std::string& text, const Action& action,
                        const std::string& folder = {});
  static void pages(DialogLayout& box, size_t first, size_t perPage, size_t count,
                    std::function<void(size_t)> show);
  static MenuCommand connectServer(Impl& m, MenuCommand command);
  static MenuCommand acceptServer(Impl& m, MenuCommand command);
  static void forgetServer(Impl& m, ServerKind kind);
  static void confirmServer(Impl& m);
  // Its fields over the keyboard, in place of the Settings page
  // (SettingsPanel::ServerEditor, open while the keyboard is).
  static void layoutServerEditor(Impl& m);
  // Its certificate isn't trusted: Don't connect, or Connect without
  // verification (Dialog::StashCertificate, the host in dialogPath_).
  static void layoutCertificateDialog(Impl& m, std::vector<Menu::Impl::Button>& row);
  // A kind's server fields, with the keyboard: the one in use, or `kind`.
  static void editServer(Impl& m, int field);
  static void editServer(Impl& m, int field, ServerKind kind);
  static void reviewSend(Impl& m);
  static std::string sendCounts(int ratings, int plays);
  // Settings' section left, or another server chosen in it: a Save under
  // way saves nothing, and what the last one found is no longer said.
  static void leaveSettings(Impl& m);
  // kPages' showAgain: the performer or studio shown when the page was left.
  static void showPerformerAgain(Impl& m);
  static void showStudioAgain(Impl& m);
  static void drawButton(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]);
  // List searches, a pinned list's name, Settings' server and Info's tags.
  static const std::string& typed(const Impl& m);
  static void setText(Impl& m, const std::string& text);
  static MenuCommand submitText(Impl& m);
  static void stopEditing(Impl& m);
  static constexpr PageText kText{typed, setText, submitText, stopEditing, [](const Impl& m) {
    return m.stashMenu_ && (m.stashPage() || m.settingsPages_.panel == SettingsPanel::ServerEditor);
  }};
  static std::string savedKey(Impl& m);
  static void serverStep(Impl& m, int field);
  static MenuCommand saveServer(Impl& m);     // Save and sync
  // ... the fields as SetStashServer takes them; `other`: found to be
  // another kind than they were for.
  static MenuCommand serverCommand(Impl& m, const std::string& key, bool other = false);
  static void endSave(Impl& m);
  // Whether the server typed has its certificate accepted unverified.
  static bool draftUnverified(Impl& m);
  static void updateSignIn(Impl& m);  // each frame, while Stash is on (set up or not)
  static void closeServerEditor(Impl& m);
  // Rename: the keyboard types a pinned list's name in the heading. It ends
  // with Done or Hide, another search or list, Unpin, or the page left: the
  // name is saved, its list's own again if left empty.
  static void startRename(Impl& m, int pin);
  static void endRename(Impl& m);
  // Where a page shows a Stash catalog that isn't there yet: what the sync
  // is doing (or that it failed), and while it runs that it runs in the
  // background, from (x, y) across w.
  static void drawWaiting(const Impl& m, cairo_t* cr, double x, double y, double w);
  static std::string playingTitle(const Impl& m, const std::string& fallback);

  // Info's optional scene column (menu_stash_scene.cpp).
  static void enterSceneDetails(Impl& m);
  static void leaveSceneDetails(Impl& m);
  static void updateSceneDetails(Impl& m);  // each frame, the page shown or not
  static void followTagSaves(Impl& m);
  static bool layoutSceneDetails(Impl& m);
  static void syncUnmatched(Impl& m, const StashCatalog& c, const std::string& path);
  // Edit tags begins; or it ends (Cancel, a save that worked, another
  // video): what was added and struck goes, and Add tags' keyboard.
  static void startTags(Impl& m);
  static void stopTags(Impl& m);
  struct SceneDetails;  // its parts
  static void drawSceneButton(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]);

  // The Studios page and a studio's (menu_stash_studios.cpp).
  static void showStudios(Impl& m);
  static void leaveStudios(Impl& m);
  static void showStudio(Impl& m, int64_t id);
  static void layoutStudios(Impl& m);
  static void layoutStudio(Impl& m);
  static void drawStudiosHeading(const Impl& m, cairo_t* cr);
  static void drawStudioHeading(const Impl& m, cairo_t* cr);
  static void enterStudio(Impl& m);  // its scenes in the Scenes page's place
  static void leaveStudio(Impl& m);
  // The studio whose page shows (its scenes are always within it), else 0.
  static int64_t fixedStudio(const Impl& m);
  // How far its band moves the tool row, the rail and the results down.
  static double bandHeight(const Impl& m);
  // The list shown with its studio: what pinning keeps.
  static StashList scopedList(const Impl& m);
  // The format the Scenes page shows, and choosing it on another page.
  static StashFormat shownFormat(const Impl& m);
  static MenuCommand setFormat(Impl& m, StashFormat format);
  static void drawStudioCard(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]);
  // A studio's logo fitted into the box (its name when it has none).
  static void drawLogo(const Impl& m, cairo_t* cr, const StashStudio& studio, double x, double y,
                       double w, double h, double alpha);

  // The Home page (menu_stash_home.cpp).
  static void showHome(Impl& m);
  static void leaveHome(Impl& m);
  static void layoutHome(Impl& m);
  static void layoutHomeHeader(Impl& m, const StashHomePage& p, const StashCatalog* c);
  static void drawHomeHeading(const Impl& m, cairo_t* cr);
  static void drawShelf(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]);

  // The Performers and performer pages (menu_stash_performers.cpp).
  static void showPerformers(Impl& m);
  static void showPerformer(Impl& m, int64_t id);
  static void layoutPerformers(Impl& m);
  static void layoutPerformer(Impl& m);
  static void drawPerformersHeading(const Impl& m, cairo_t* cr);
  static void drawPerformerHeading(const Impl& m, cairo_t* cr);
  static void leavePerformers(Impl& m);
  static void enterPerformer(Impl& m);  // her scenes in the Scenes page's place
  static void leavePerformer(Impl& m);
  // A change of the Performers page's choices.
  static void changePerformers(Impl& m, const std::function<void(StashPerformerChoice&)>& f);
  static void layoutPerformerGrid(Impl& m, double x0, double top);
  static void layoutProfile(Impl& m, int performer, double x, double top, double bottom);
  static void drawProfile(const Impl& m, cairo_t* cr, const StashPerformer& p);
  static void drawPerformerButton(const Impl& m, cairo_t* cr, const Button& b, const double ink[4]);
  static double performerCardHeight(double w, int lines = 3);  // a card w wide (StashLook::PerformerCard)
  // Her portrait filling the box (initials while none), top kept.
  static void drawPortrait(const Impl& m, cairo_t* cr, const StashPerformer& p, double x, double y,
                           double w, double h, double radius);
  // The performer whose page shows (her scenes always have her), else 0.
  static int64_t fixedPerformer(const Impl& m);
  // Her name, "with" the co-stars chosen.
  static std::string performerTitle(const Impl& m);

  // The Scenes page (menu_stash_scenes.cpp; its rail, chips and full lists in
  // menu_stash_filters.cpp, its grid and list in menu_stash_results.cpp).
  static StashMenu& state(Impl& m) { return *m.stashMenu_; }
  static const StashCatalog* catalog(const Impl& m);
  // What the browsing (StashBrowse) is made from, and for which page.
  static StashBrowse::Sources sources(const Impl& m);
  static StashBrowse::Page listPage(const Impl& m);
  // What its rows do (attach()).
  static StashBrowse::Host browseHost(Impl& m);
  // menu_stash_folders.cpp
  static std::string folderSummary(Impl& m);
  static void shownFolders(Impl& m, StashSettingsShown& shown);
  static bool layoutNotHere(Impl& m, double x, double& y, double w);
  static void showScenes(Impl& m);
  // The Scenes page with its own list, in place of a pinned list's.
  static void showOwnScenes(Impl& m);
  static void leaveScenes(Impl& m);
  // The results' locations, and where they were left.
  static std::vector<std::string> resultPaths(Impl& m);
  static ListPlace resultsPlace(Impl& m);
  // The Scenes page showing `list` (Undo goes back to the one before), its
  // own list back first if a pinned list showed.
  static void openScenes(Impl& m, const StashList& list);
  static void layoutScenes(Impl& m);
  static void drawScenesHeading(const Impl& m, cairo_t* cr);
  // A performer's or a studio's scenes in the Scenes page's place: its list
  // put aside (scenesAside), and `kept` brought back if it is the page's for
  // `id` (else a new list in the format chosen, and false); then put back,
  // the page's kept.
  static bool enterList(Impl& m, const std::optional<StashKeptList>& kept, int64_t id);
  static void leaveList(Impl& m, std::optional<StashKeptList>& kept, int64_t id);
  // The list as its page shows it (where it was left while a full list or
  // its place still to come shows), or as it was left while another page
  // shows: to be put aside.
  static StashSavedList listShown(Impl& m);
  static StashSavedList listParked(Impl& m);
  // A list put back: shown on its page, or parked while another page shows.
  static void showList(Impl& m, StashSavedList saved);
  static void parkList(Impl& m, StashSavedList saved);
  static void changeList(Impl& m, const std::function<void(StashList&)>& change);
  // The list's filters, search, format or order changed: its results start
  // at the top.
  static void resultsChanged(Impl& m);
  static void editSections(Impl& m, bool on);
  static void layoutHeader(Impl& m, double x);
  static void layoutTools(Impl& m);
  // The rail, the chips and the results (or a full list) from `top` down,
  // between the page's left and `right`, and the keyboard while typing.
  static void layoutResults(Impl& m, double top, double right);
  // The tool row's parts, for the Performers page too.
  static double layoutSort(Impl& m, double x, const char* const* fields, int count, int chosen,
                           int descending, std::function<MenuCommand(int)> choose,
                           std::function<MenuCommand()> turn, const int* order = nullptr);
  static double layoutJumps(Impl& m);
  static void layoutSearch(Impl& m, double x, double right, const std::string& text,
                           const char* hint, StashMenu::Typing typing);
  static double layoutChips(Impl& m, double x, double right, double y);
  // The full list's title, over the page's heading.
  static void drawFullHeading(const Impl& m, cairo_t* cr);
  static void layoutRail(Impl& m, const std::vector<StashRailLine>& rail, double height,
                         double top, double bottom);
  static void layoutGrid(Impl& m, double x0, double top);
  static void layoutList(Impl& m, double x0, double top);
  static void layoutFull(Impl& m, double x0, double top);
  static void wantThumbnails(Impl& m, int first, int end, int page, double pictureW);
  static MenuCommand open(Impl& m, const std::string& path, bool shuffled);
  // Plays a scene's file with `scenes` as the list Previous and Next go through.
  static MenuCommand play(Impl& m, const std::vector<int>& scenes, const std::string& path,
                          bool shuffled);
  static int pinOfList(const Impl& m);
  // The pinned list the Scenes page shows in place of its own, else -1.
  static int shownPin(const Impl& m);
  static void openPin(Impl& m, const std::string& id);
  // The Scenes page's own list back where it was left (the page shows).
  static void leavePin(Impl& m);
  static void showFull(Impl& m, StashFull kind, StashLookKind look = StashLookKind::Hair);
  // Back: the page's results (or cards) again, where they were.
  static void leaveFull(Impl& m);
  static Button facetButton(Impl& m, const std::string& label, const std::string& count, int state,
                            std::function<void()> include, double x, double y, double w, double h);
  static Button excludeButton(Impl& m, int state, std::function<void()> exclude, double x, double y,
                              double w, double h);
  static Button actionButton(Impl& m, const std::string& label, StashIcon icon,
                             std::function<MenuCommand()> action, double x, double y, double h);
  // A scene's card, the lists' own (Menu::addGallery()'s): its picture with
  // `plays` and `rating` on it, its title, performers, then studio · date ·
  // length (no studio where its mark is on the picture); w wide and
  // cardHeight(w) high, its action still to be set.
  static Button sceneCard(const Impl& m, const StashCatalog& c, const StashScene& s, int plays,
                          float rating, double x, double y, double w);
  static double cardHeight(double w);
  // The card and what goes on it: its download, its badge ("VR · 8K") and
  // its stars.
  static void addSceneCard(Impl& m, const Button& card, const StashScene& s);
  // Where the scene list's columns start, for a row ending at x1.
  struct SceneColumns {
    double status, rating, plays, released, length;
  };
  static SceneColumns sceneColumns(const Impl& m, double x1);
  static const std::array<double, 3>& sceneApart(const Impl& m);
  static constexpr double kReleasedColumnW = 130, kLengthColumnW = 90;
  // A button with an icon before its label (StashLook::Action), by its
  // height: its ends, its icon and the gap after it.
  struct ActionSpace {
    double pad, icon, gap;
  };
  static ActionSpace actionSpace(double h) {
    return h < 48 ? ActionSpace{16, 22, 8} : ActionSpace{20, 28, 12};
  }
  // A scene's lines: its title (Stash's with the titles setting), its shown
  // performers, "studio · date", and its resolution badge.
  static std::string title(const Impl& m, const StashScene& s);
  static std::string performers(const Impl& m, const StashScene& s);
  static std::string badge(const StashScene& s);
  static void drawIcon(cairo_t* cr, StashIcon icon, double cx, double cy, double s,
                       const double rgba[4]);
};
using StashPages = Menu::Impl::StashPages;  // as its own files name it

// "2 min ago", "3 h ago", "4 days ago".
std::string stashAgo(int64_t when);
// What a sync under way is doing: "Downloading your Stash … 3.4 MB".
std::string stashSyncStep(const StashStatus::Syncing& syncing);
// "1 play", "96 plays"; none for none.
std::string stashPlays(int plays);
// "1 scene", "96 scenes".
std::string stashScenes(long scenes);
// Texture pixels for `w` layout pixels: how wide to ask images() for a picture.
inline int stashPixels(double w) {
  return static_cast<int>(std::lround(w * menu_geometry::kRasterScale));
}
// The parts that aren't empty, with `between` between them.
std::string stashJoined(const std::vector<std::string>& parts, const char* between = " · ");
