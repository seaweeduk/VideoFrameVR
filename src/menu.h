// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "menu_command.h"
#include "menu_feel.h"
#include "menu_geometry.h"
#include "menu_view.h"
#include "video_section.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

typedef struct _cairo cairo_t;

class Thumbnailer;
class Uploader;
class FolderMemory;
class Stash;
class LibraryIndex;
struct CurvedPanel;
struct ControllerBindings;
struct DeleteInfo;
struct MenuServices;
struct PlayOrder;
struct ReleaseNotes;
struct Strings;
struct Texture;
enum class Hint;

// An audio or subtitle track as the menu names it: "English", "English · SDH" or "Track 2".
std::string trackName(const Track& track, const Strings& t);

// The VR menu: the playback strip (kMain), always shown while the menu is
// open; above it the browser (kBrowser): a column of sources (files, the
// library, Stash, settings) and the central page showing one of them,
// or the grouped video settings or stereo focus pages. Drawn with
// cairo/pango into textures that are only redrawn on changes. Where the
// panels float is in menu_geometry.h and MenuPanels.
class Menu {
 public:
  Menu();
  ~Menu();
  bool init(Uploader& uploader);
  // Without a GPU: the panels are drawn into surfaces that are never
  // uploaded, so texture() has nothing. draw() draws them elsewhere.
  bool init();
  // Source of the file browser's thumbnails (optional, not owned). Before
  // its start(): this sets the sizes they are made at.
  void setThumbnailer(Thumbnailer* thumbnailer);
  // Where each folder's order and list/gallery choice is kept (optional, not owned).
  void setFolderMemory(FolderMemory* folders);
  // What the menu changes outside itself (menu_services.h), once at startup,
  // and what it reads there: the media library, for the listed files'
  // records, and offline downloads, for the Offline place, the marks and
  // download buttons on videos and the drive they go to (menu_offline.cpp).
  // Either may be null (not owned).
  void setServices(const MenuServices& services);
  // The videos in the pinned folders, for the library view (optional, not owned).
  void setLibraryIndex(LibraryIndex* index);
  // Stash (optional, not owned; null while it is off): the browser's and the
  // library's videos show its covers, titles and studio logos
  // (menu_stash_covers.cpp); its section, Scenes page and settings show
  // (menu_stash_*.cpp).
  void setStash(Stash* stash);
  // Whether `path` was opened from a list in the menu (the Library, Stash's scenes),
  // and then in `next` the video `step` places from it there (empty at the
  // list's ends). False: Previous and Next go through its folder.
  bool listNeighbor(const std::string& path, int step, std::string& next, const PlayOrder& order);
  // Where the file browser opens the first time (the last session's folder).
  void setStartDirectory(const std::string& dir);
  // The folder the file browser shows (empty until it is first opened).
  const std::string& directory() const;
  // Videos as a grid of large thumbnails instead of a list (all folders).
  void setGallery(bool gallery);
  bool gallery() const;
  void setVideoSection(VideoSection section);
  VideoSection videoSection() const;

  void update(const MenuView& view);
  // The view for the next update(), filled in place: the one shown before
  // the last, so that its strings and lists keep their memory. Whoever fills
  // it sets every field, as in a new view. update(nextView()) takes it over
  // without a copy.
  MenuView& nextView();
  // Pointer on a panel in 0..1 of its texture (v = 0 at the top); panel
  // -1 = pointing at none.
  void setPointer(int panel, float u, float v);
  // Clicks at the pointer (the trigger pressed). Navigation inside the menu is
  // handled here; the rest is returned for the app to carry out. On a list, a
  // row's click waits for letting go (drag()).
  MenuCommand click();
  // What the pointing hand should feel since the last call, as on Steam's
  // dashboard: the pointer entering something it can click, and while a
  // slider, the volume or the seek bar is dragged, a tick each 40th of its
  // track, a bump on or across its middle value (0, or its marked stop) and
  // a knock at either end. Entering is quiet while something is dragged and
  // while the content moves under the pointer (Feel: menu_feel.h).
  Feel takeFeel();
  // Call every frame with whether the trigger is held: while a slider grabbed
  // by click() is held, returns its new value as the pointer moves; a list
  // pressed follows the pointer, or on letting go unmoved returns its row's click.
  MenuCommand drag(bool held);
  // Input focus went elsewhere (Steam's dashboard): a press or drag ends
  // without what letting go does (a seek, a row's click, a rating).
  void cancelDrag();
  // The slider (or value row) click() grabbed, while it is held; else None.
  MenuCommand::Type draggingSlider() const;
  // Whether a press is being dragged: a slider, a list or page by its
  // content (also while it glides on), a rating.
  bool dragging() const;
  // Scrolls a list page by (fractions of) rows, positive = down (the stick).
  void scroll(double rows);
  // The value row pointed at (its field, − or +), if it can change: the
  // thumbstick steps it (stepValue()).
  std::optional<ValueRow> pointedRow() const;
  // The pointed value `steps` steps down (negative) or up, with a tick in
  // the controller (a knock at either end). One step as its − or + does;
  // more onto the steps its field sets, unless the value is outside its
  // range or they would take it no further: then one.
  MenuCommand stepValue(int steps);
  // While the pointer is over the strip's seek bar: where it points,
  // 0..1 of the video, steadied as a click there is. For the preview frame.
  bool seekHover(double& fraction) const;
  // Where the seek bar is at `fraction` (0..1) of the video, as setPointer()
  // takes it on the strip (kMain).
  void seekBarPoint(double fraction, float& u, float& v) const;
  // Clears the rating the pointer is on (reset gesture: grip
  // held and a stick click); false if it is on none.
  bool clearRatingAtPointer();
  // The playing file's rating half a star up (1) or down (-1), from the
  // library's record of it, where the strip shows its stars: a video's,
  // not a photo's (nor a link's: the caller knows one).
  void stepRating(const std::string& file, int halves);
  // Switches to the video file browser, next to the current video or in $HOME.
  void showFileBrowser();
  // Switches to the library view: every video in the pinned folders.
  void showLibrary();
  // Closes the browser, leaving the strip; its pages keep their state for later.
  void showMainPage();
  // Switches to the settings page.
  void showSettings();
  // The update dialog, over the page shown (MenuView::releaseUpdate).
  void showUpdate();
  // The decoder refused the playing video while Steam holds part of it:
  // ending Steam's holders (MenuCommand::FreeDecoder), over the page shown.
  void showDecoderBusy();
  // ... closed once that video is no longer the one playing.
  void closeDecoderBusy();
  void showGpuMemoryWarning();
  void closeGpuMemoryWarning();
  void showLibraryWarning();
  void showUpdateSteamos();
  // What's new (menu_whats_new.cpp): these releases' notes, newest first,
  // over the page shown. Several came with an update from `from` to `to`;
  // otherwise it is headed by the app's name.
  void showWhatsNew(std::vector<ReleaseNotes> releases, const std::string& from = "",
                    const std::string& to = "");
  bool whatsNewOpen() const;
  // Any dialog is open over the page (or alone, with the browser closed).
  bool dialogOpen() const;
  // Switches to the Offline place: the drives, downloads to go and those done.
  void showOffline();
  // The list the playing (or last) video was opened from, as it was left;
  // if it can't be shown, the browser where it was last. A video opened
  // from nothing in the menu (the command line) comes from its folder.
  void showPlayedFrom();
  void languageChanged();
  // First-run setup (menu_setup.cpp, docs/alpha/first-run.md): its panel
  // (kSetup) shows instead of the strip and the browser until it ends
  // (MenuCommand::EndSetup), from Welcome, with `places` ticked. holdWrites
  // (--first-run): a login it remembers is saved only when it ends.
  bool startSetup(bool holdWrites, const std::vector<std::string>& places);
  // Finished: the places ticked are pinned.
  void endSetup(bool finished);
  bool setupRunning() const;
  // The app lock's PIN page (menu_app_lock.cpp) is shown.
  bool pinPageShown() const;
  // Settings is the page shown.
  bool settingsShown() const;
  bool relaySettingsShown() const;
  // The Relay page is the page shown.
  bool relayShown() const;
  // Setup's Your controllers shows: buttons are pressed to see what they do.
  bool setupShowsControls() const;
  // Whether a controller is tracked: Welcome's button waits for one.
  void setSetupController(bool tracked);
  // Your controllers: what the actions are bound to, and what the hands
  // hold, as heldBit()s (controller_guide.h).
  void setSetupControls(const ControllerBindings& bindings);
  void setSetupHeld(uint32_t held);
  // The buttons each hand holds (controlBit()s): Settings' Controls lights
  // their labels. `lost`: a bit per hand that wasn't letting go (JobInput::lost):
  // a new gesture's buttons are held again from the start.
  void setControlsHeld(const uint32_t held[2], uint8_t lost);
  // Settings' Controls waits for a new gesture's buttons to be held: presses
  // are only for that, not their jobs nor gestures.
  bool recordingGesture() const;
  // The menu closed: that editor closes, as with Cancel.
  void stopRecordingGesture();
  // The keyboard is up on a setup page; and in the image shown, a few frames
  // later: the panel is raised.
  bool setupTyping() const;
  bool setupKeyboardShown() const;
  // A list on its page scrolls (the stick goes to scroll()).
  bool setupScrolls() const;
  // Stash connected in setup (docs/alpha/first-run.md, "Copies of Stash's
  // videos"): Stash's folders are looked for in the background (not only
  // while Settings shows, never while a video is open) and what is found is
  // saved without a press; with `places` (setup's), there too and again.
  void findStashFolders(bool on, std::vector<std::string> places = {});
  // Stash starts anew for this setup (StashCommands::restart()): folders
  // found at another server, or none, and not yet taken (a sign-in to it in
  // the frame their search ended) are dropped.
  void stashSetUp(const StashSettings& setup);
  // While setup is out of view: the arrow toward it (pointing right), its
  // label and the line, in front of the eyes; and the desktop window's
  // card until someone wears the headset. Sizes in layout pixels.
  enum class SetupCue { Arrow, Label, Hint, Mirror };
  const Texture* setupCue(SetupCue cue, int& width, int& height);
  // The hints after setup (hints.h, menu_hints.cpp): what the controls are
  // bound to (their SteamVR glyphs read off the render thread), and a
  // hint's line drawn for showing, each time it starts (layout pixels).
  void setHintBindings(const ControllerBindings& bindings);
  const Texture* drawHint(Hint hint, int& width, int& height);
  // A message over the video (notices.h): its line, or a line and a dimmer
  // one under it (after '\n'), in a pill as the hints', in the middle of
  // w × h layout pixels. The pill is kNoticeH high (by its lines) and at most
  // kNoticeMaxW wide, its shadow within kNoticeShadow around it; `drawn` is
  // the part of the canvas it drew on (x, y, w, h).
  static constexpr int kNoticeH[2] = {88, 120};
  static constexpr int kNoticeMaxW = 1040, kNoticeShadow = 64;
  void drawNotice(cairo_t* cr, double w, double h, NoticeIcon icon, const std::string& text,
                  double drawn[4]);
  // ... a gesture's value, in the one-line pill.
  void drawRingNotice(cairo_t* cr, double w, double h, const RingNotice& ring, double drawn[4]);
  // A list longer than its page pointed at (`page`: the page shown); the
  // pointer on the strip's volume.
  bool pointingAtLongList(int& page) const;
  bool pointingAtVolume() const;
  // Welcome's intro (docs/alpha/first-run.md, step 1; setup_intro.h): its
  // layers, drawn on the first call and dropped with dropSetupIntro() once
  // it has played; each the part of its texture it shows, and where on the
  // setup panel that ends up (layout pixels).
  enum class IntroLayer { Backdrop, Brand, Name, Black };
  struct IntroPiece {
    const Texture* texture = nullptr;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    float x = 0, y = 0, w = 0, h = 0;
  };
  IntroPiece setupIntroPiece(IntroLayer layer);
  void dropSetupIntro();
  // microSD cards or USB drives were mounted or taken out (removable_drives.h):
  // the navigation lists them again, and a folder on one taken out is left.
  void drivesChanged(const std::vector<std::string>& removed);

  // The delete dialog, opened by the strip's button. While it is open,
  // clicks outside it are ignored. askDelete(): what the app looked up,
  // shown if it is still open for that file. showDeleteError(): why it
  // can't be deleted, in its place. deleteEnded(): the deletion ended, and
  // the list the video came from shows; with `error`, the dialog says why
  // it failed; with `note`, something left to know once it was deleted.
  // cancelDelete(): playback moved on; closes it unless confirmed.
  // requestDelete(): opens it as the strip's button does, where that can be
  // pressed (canRequestDelete(): for `file`, the one the strip shows; show
  // the page first), and returns the command it sends (else none).
  bool canRequestDelete(const std::string& file) const;
  MenuView::Deletable deletable() const;
  MenuCommand requestDelete();
  void askDelete(const DeleteInfo& info);
  void cancelDelete();
  void showDeleteError(const std::string& error);
  void deleteEnded(const std::string& error, const std::string& note = std::string());
  // Re-reads the file browser's folder.
  void refreshDirectory();
  // True on pages with a scrollable list (files, the library, Stash's), or
  // a settings page too tall for the browser.
  bool listOpen() const;

  // While a search keyboard is shown, the desktop keyboard types into it too.
  bool textInputActive() const;
  void typeText(const std::string& utf8);
  void backspace();
  // Moves the text cursor by characters (negative: left); far enough, to
  // the start or the end (Home, End).
  void moveCursor(int chars);
  // Enter: for the folder search, hides the keyboard (what matches stays);
  // Stash's fields are kept.
  MenuCommand submitText();
  // What the menu decided by itself (e.g. Stash's folder found in the one
  // chosen), the oldest first; None once all are taken.
  MenuCommand takeCommand();
  // Escape: leaves the keyboard (the folder search keeps its words), without
  // closing the menu.
  void stopEditing();
  // The on-screen keyboard's layout and the other one its layout key
  // switches to, as settings.conf keeps them ("" follows the menu language).
  void setKeyboardLayout(const std::string& active, const std::string& other);

  // Whether a panel is shown: the strip always, the browser while a page is
  // open in it (or a dialog); during setup only its own.
  bool panelShown(PanelId panel) const;
  bool pickingColor() const;
  // Whether the browser's texture (after texture()) shows the page it is
  // to show: drawn, or the one being drawn laid out as the one drawn last.
  bool browserReady() const;
  // The rows [first, end) of a panel that are shown now (in layout pixels), and its columns.
  void shownRows(int panel, int& first, int& end) const;
  void shownColumns(int panel, int& first, int& end) const;
  // Panel texture (sRGB, premultiplied alpha), redrawn first if needed.
  const Texture* texture(PanelId panel);
  Vec3 panelLight() const;  // approximate linear colour of the open panels
  // All of a panel as it is laid out now, drawn into `cr` (layout pixels).
  void draw(PanelId panel, cairo_t* cr);
  // Background work the menu started (places, a folder's listing, servers
  // looked for, controller drawings, setup's drives and folders) that may
  // still change what it shows.
  bool working() const;
  // The button under the pointer on this panel, in layout pixels
  // (x0, y0, x1, y1), with its corner radius and whether it is destructive
  // (highlighted red), for the shader, and the edges of the list it scrolls
  // in, where the highlight is cut off. False if there is none.
  bool hoverRect(PanelId panel, float rect[4], float& radius, bool& danger, float clip[4]) const;
  // Whether the pointer is on such a button that is not a rating (its stars
  // are pointed at one by one, and on a tile the whole tile lights up).
  bool pointedButton() const;
  // How the panel shader draws the control under the pointer on this panel:
  // pointed (raised a step, lit, or for a destructive one red) or, while
  // the trigger holds it, pressed, as far as it has eased there
  // (easeHover()); one just left, as it fades. False if there is none.
  // While a value is held and as the menu comes back, the browser's fade
  // instead (PanelHover::fade), and nothing pointed.
  bool hoverLook(PanelId panel, PanelHover& look) const;
  // Once a frame while the menu shows, before hoverLook(): the pointed
  // look eases toward what the pointer and the trigger do now (menu_feel.h).
  // Seconds: `now` the input's, `at` when the frame is shown (Ease).
  void easeHover(double now, double at);
  // The menu closed: nothing stays pointed or easing.
  void resetHover();
  // How far the menu has faded away for a held value, 0..1: the strip
  // fades as much (its opacity), the browser by hoverLook().
  double heldFade() const;
  // A list's faded top (edge 0) or bottom (1), where more of it is that way:
  // its part of the browser panel `on` and the fade's texture, drawn over
  // the browser (menu_list_parts.cpp). False while it isn't shown.
  bool listFade(int edge, const CurvedPanel& on, CurvedPanel& part, const Texture*& texture);

  // Its state and code (menu_internal.h), for the menu's own files.
  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};
