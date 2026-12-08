#pragma once

// First-run setup's panel (docs/alpha/first-run.md): Welcome, then the steps
// with their dots, Back and Set up later; and the cues shown while it is out
// of view. Laid out and drawn by SetupPages, nested in Menu; its state is a
// SetupMenu, from Menu::startSetup() to Menu::endSetup().

#include "cairo_canvas.h"
#include "menu_internal.h"
#include "menu_parts.h"
#include "menu_style.h"
#include "setup_places.h"

#include <map>
#include <set>
#include <variant>

class MediaClient;
class ServerSearch;

// SteamVR's glyphs on setup's pages, in layout pixels.
constexpr int kSetupGlyph = 56;
// A hint's pill (SetupPages::drawPill()): its height and text size, and the
// room its pop surface's shadow takes around it; its canvas kPillHeight high.
constexpr int kPillH = 88, kPillSize = 31, kPillShadow = 64;
constexpr int kPillHeight = kPillH + 2 * kPillShadow;

// Setup's panel as the menu's kit spaces a page: boxes kit::kSpace from the
// panel's edge, bare text kit::kSpaceWide; the head (the step's title and
// what to do) at the top, then the step's parts, then the footer: Back at
// its left, the step's dots, the way on at its right.
namespace setup {
constexpr double kW = kSetupWidth, kH = kSetupHeight;
constexpr double kLeft = kit::kPanelInset + kit::kSpace, kRight = kW - kLeft;
constexpr double kTextLeft = kit::kPanelInset + kit::kSpaceWide;
constexpr double kTitleY = kTextLeft, kTitleH = 52, kLineY = kTitleY + kTitleH + kit::kSpaceTight;
constexpr int kTitleSize = 40, kLineSize = kit::kRowSize;
constexpr double kTop = 184;  // under the head's two lines
constexpr double kFooterH = kit::kDialogButtonH;
constexpr double kFooterY = kH - kLeft - kFooterH;
constexpr double kBottom = kFooterY - kit::kSpaceEdge;  // the step's parts end over the footer
constexpr double kButtonPad = 24;                       // a footer button's text from its ends
}  // namespace setup

// Add folders while it shows (menu_setup_folders.cpp): the places on the
// left, the chosen one's folder tree on the right as far as it is opened,
// and the page after Add.
struct SetupFolders {
  enum class Page { Pick, Added };
  Page page = Page::Pick;
  struct Place {
    enum class Kind { Home, Card, Usb, Drive, Computer };
    Kind kind = Kind::Home;
    std::string root;  // a folder; a computer's smb://host
    std::string name;
  };
  std::vector<Place> places;  // as laid out
  std::string shown;          // the place shown (its root); empty: Add a computer
  double networkY = 0;        // "Network" over the computers, as laid out
  // What the box beside them shows (SetupPages::pane()): Add a computer's
  // form, a computer's sign-in, "Connecting …" to it, or its tree.
  enum class Pane { AddComputer, SignIn, Connecting, Tree };
  std::array<double, 3> keys{};  // a changed key's fingerprints: their rows' x, y, w
  std::vector<std::string> hosts;  // computers added by their name or address (remote::root())
  std::string computer;            // ... typed
  // ... an SFTP one: its port and user name, and the field typed into (0
  // the name, 1 the port, 2 the user name).
  bool sftp = false;
  std::string port = "22", user;
  int field = 0;
  setup_places::Async<std::vector<RemovableDrives::Drive>> finding;
  std::vector<RemovableDrives::Drive> drives;
  // A folder's read: on its thread, its subfolders and videos, or why it
  // couldn't be read. By path; one not there isn't read yet.
  struct Reading {
    setup_places::Async<setup_places::Folder> job;
  };
  struct Listed {
    std::vector<setup_places::Folder::Sub> folders;
    int videos = 0;
  };
  struct Failed {
    remote::Status status;
  };
  using Folder = std::variant<Reading, Listed, Failed>;
  std::map<std::string, Folder> folders;
  const Listed* listed(const std::string& path) const;
  const Failed* failed(const std::string& path) const;
  bool reading(const std::string& path) const;
  // Opened or shown, it is read (again): not read yet, or failed.
  bool needsReading(const std::string& path) const;
  std::set<std::string> open;
  std::string reveal;  // opened: scrolled into view once read
  // The tree's rows as laid out, in its own pixels from its top (drawn
  // scrolled by `scroll`): a folder, or a line under an opened one.
  struct Row {
    std::string path, name, line;
    int depth = 0;
    bool folder = true, opened = false, chevron = false, failed = false;
    // A card's or drive's own first row (ticked as a whole, opens nothing);
    // File system's, which can't be ticked.
    bool whole = false, tickable = true;
    double y = 0, h = 0;
  };
  std::vector<Row> rows;
  double height = 0;  // all of them
  // A list that scrolls, by the stick or dragged (the tree; after Add, what
  // was added), in layout pixels; its box.
  double scroll = 0, scrollMax = 0;
  double drawnScroll = -1;     // ... as the texture has it, -1 not yet drawn
  double scrollRemainder = 0;  // less than a texture pixel, kept for the next move
  double top = 0, bottom = 0, left = 0, right = 0;
  std::map<std::string, double> scrolled;  // each place's tree, while another shows
};

// Do you use Stash?, the server's address and its sign-in
// (menu_setup_stash.cpp).
struct SetupStash {
  enum class Page { Ask, Address, SignIn };
  Page page = Page::Ask;
  // Typed: the address, the user name and the password.
  enum Field { Address, User, Password };
  std::string text[3];
  int field = Address;
  bool showPassword = false;
  // Connect's request, then Sign in's, on a thread of their own; Back drops
  // it (and stops Connect's).
  struct Reply {
    int answer = 0;  // a MediaClient::Answer
    ServerKind kind = ServerKind::Stash;  // Connect's: the kind that answered
    std::string url;                      // ... and where
    std::string apiKey, error;
    bool untrusted = false;  // failed on a certificate that isn't trusted
  };
  setup_places::Async<Reply> asking;
  // The kind of server Connect found at the address: the one signed in to,
  // and set up.
  ServerKind kind = ServerKind::Stash;
  std::shared_ptr<MediaClient> client;  // Sign in's, to stop it
  std::shared_ptr<ServerSearch> search;  // Connect's
  std::string error;  // under the fields
  // The host whose certificate wasn't trusted, while the fields say so and
  // Connect offers to connect without verification; the host the user
  // chose that for (sent with SetupStash while the address names it).
  std::string untrusted, unverifiedHost;
  std::array<double, 3> risk{};  // ... and its risk's lines: their x, y, w
};

// Your controllers (menu_setup_controls.cpp): the bindings, SteamVR's
// pictures for them (drawn on a thread of their own) and the labels as laid
// out.
struct SetupControls {
  ControllerBindings bindings;
  std::shared_ptr<const ControllerArt> art;
  setup_places::Async<std::shared_ptr<const ControllerArt>> loading;
  uint32_t held = 0;  // heldBit()s
  struct Point {
    int hand;
    double x, y;  // on the panel
  };
  struct Label {
    int hands = 0;    // a bit per hand
    int control = 0;  // its heldBit() control
    int column = 0;   // 0 the left controller's, 1 either's, 2 the right one's
    std::string glyph, title, line;
    // Its title's lines (two where one is too narrow) and their height, and
    // the most its line takes, its end cut short beyond them; in a crowded
    // column, a short line beside the title.
    int titleLines = 1, lines = 1;
    double titleH = 0;
    bool beside = false;
    double x = 0, y = 0, w = 0, h = 0;
    double want = 0;  // the height its title would have, beside its points
    std::vector<Point> points;
    bool lit = false;
  };
  std::vector<Label> labels;
  bool picture = false;  // with SteamVR's drawings, else a list
  double drawX[2] = {0, 0}, drawY[2] = {0, 0};
  ControllerArt::Image ring;  // round a held control, in the accent
  std::array<double, 3> ringAccent{};
};

struct SetupMenu {
  enum class Step { Welcome, Controls, Folders, Stash };
  Step step = Step::Welcome;
  bool controller = false;  // one is tracked
  SetupControls controls;
  bool holdWrites = false;  // --first-run: logins remembered are saved at the end
  std::vector<std::string> places;  // ticked: pinned once it ends
  std::vector<std::string> logins;  // servers to remember at the end (holdWrites; remote::root())
  std::unique_ptr<SetupFolders> folders;  // while Add folders shows
  SetupStash stash;
  CairoCanvas canvas;       // the panel, and its keyboard under it
  // Parts to draw again (the keyboard's keys, a field typed into), in
  // layout pixels; the whole of it with Menu::dirty_.
  struct Box {
    int x0, y0, x1, y1;
  };
  std::vector<Box> damage;
  // A whole page is drawn into the canvas's spare image a band of rows a
  // frame, the one before shown until it is done: the next band's first row
  // (-1 when none), and the rows it draws. The rows the image shown has (the
  // keyboard's too while typing).
  int row = -1, rowsEnd = 0;
  int rowsShown = kSetupHeight;
  CairoCanvas arrow, label, hint, mirror;  // Menu::SetupCue
  bool cuesDrawn = false;   // ... in the language shown
  // Welcome's intro's layers (Menu::setupIntroPiece()), drawn once before
  // it plays and dropped after (SetupIntro).
  struct Intro {
    std::unique_ptr<CairoCanvas> backdrop;  // the panel with nothing on it
    std::unique_ptr<CairoCanvas> pieces;    // the icon's parts side by side, the name under them
    int nameW = 0;                          // ... its cell's width
    std::unique_ptr<CairoCanvas> black;
  } intro;
};

// The hints after setup (menu_hints.cpp): SteamVR's glyphs for the bound
// controls, read on a thread of their own, and the line shown.
struct MenuHints {
  ControllerBindings bindings;
  std::shared_ptr<const ControllerArt> art;
  setup_places::Async<std::shared_ptr<const ControllerArt>> loading;
  CairoCanvas canvas;
  bool ready = false;  // the canvas
};

struct Menu::Impl::SetupPages {
  // Lays the page out and starts drawing all of it (it changes only on
  // clicks), or draws the parts damaged.
  static void redraw(Impl& m);
  // The next band of a whole page, every frame until it is shown: 128 rows,
  // 2–6 ms on the Steam Frame, where all of it took 25.
  static void drawBand(Impl& m, int rows = 128);
  static void drawCues(Impl& m);
  // Every frame: Add folders' drives and listings, the Stash step's answer.
  static void update(Impl& m);
  static void drivesChanged(Impl& m, const std::vector<std::string>& removed);
  // The keyboard's Done, and a sign-in that went through or didn't.
  static MenuCommand submit(Impl& m);
  // The field typed into (Menu::setupText()), and typing in it.
  static std::string* typed(Impl& m);
  static void setText(Impl& m, const std::string& text);
  static void signedIn(Impl& m);
  static void signInFailed(Impl& m);
  // An SFTP computer's connect or sign-in ended (Menu::sftpDone()) with a
  // form to show: in its pane, or Add a computer's (Menu::SmbForm::Kind::
  // AddServer) with what was typed and why it failed.
  static void showSftp(Impl& m);
  // Menu::browserChanged() while setup shows: only that part is drawn again.
  static void damaged(Impl& m, double y0, double y1, double x0, double x1);
  // A list on the page that scrolls (Add folders' tree, what was added): the
  // stick, and a press on it that drags it or, let go unmoved, clicks its row.
  static bool scrolls(const Impl& m);
  static void scroll(Impl& m, double rows);
  static bool press(Impl& m);
  static MenuCommand drag(Impl& m, bool held);
  // Add folders' pane while its places show; only the tree scrolls.
  static SetupFolders::Pane pane(const Impl& m);
  // A press on it (Menu::TreePress) ends without its row's click: another
  // place or page shown, the tree made anew.
  static void cancelPress(Impl& m);
  // Your controllers: SteamVR's pictures for the bindings, read again; a
  // label lit by what is held.
  static void loadControls(Impl& m);
  static bool lit(const SetupControls::Label& label, uint32_t held);
  // A one-line hint as a pill centred in w × h: each glyph (SteamVR's
  // image, else a ring with its letter, else the trigger's icon; nothing
  // without either), then the line.
  struct PillGlyph {
    cairo_surface_t* image = nullptr;
    std::string letter;
    bool trigger = false;
  };
  static void drawPill(Impl& m, cairo_t* cr, double w, double h, const std::vector<PillGlyph>& glyphs,
                       const std::string& line);
  // The glyph of the first of `sources` (`fallback`, a glyph's name, if
  // none): SteamVR's, else its letter or the trigger.
  static PillGlyph pillGlyph(const ControllerArt* art, const std::vector<ControllerBindings::Source>& sources,
                             ControlAction action, bool upDown, const std::string& fallback);
  static void layout(Impl& m);
  static void draw(Impl& m, cairo_t* cr);

 private:
  static void layoutStep(Impl& m);
  static void setStep(Impl& m, SetupMenu::Step step);
  // The step's title and what to do.
  static void drawHead(Impl& m, cairo_t* cr, const std::string& title, const std::string& line,
                       double width = 1100);
  static void drawDots(Impl& m, cairo_t* cr);
  // A list opened under its button (a choice from a longer list), its
  // right end under the button's.
  static void listBelow(Impl& m, const Menu::Impl::Button& opener, const std::vector<Menu::Impl::Action>& items, int chosen);
  // Whether a box (with some room around it) reaches into the part being
  // drawn: text out of it isn't laid out at all.
  static bool shows(cairo_t* cr, double x, double y, double w, double h);
  // Your controllers (menu_setup_controls.cpp).
  static void updateControls(Impl& m);
  static void layoutControls(Impl& m);
  static void drawControls(Impl& m, cairo_t* cr);
  // SteamVR's glyph `name` centred at cx, cy (kGlyph units); false if it
  // has none.
  static bool drawGlyph(Impl& m, cairo_t* cr, const std::string& name, double cx, double cy);
  // Do you use Stash? (menu_setup_stash.cpp).
  static void layoutStash(Impl& m);
  static void drawStash(Impl& m, cairo_t* cr);
  static void updateStash(Impl& m);
  static void openStashPage(Impl& m, SetupStash::Page page);
  static void askStash(Impl& m);
  static void stopAsking(Impl& m);
  static MenuCommand stashAccepted(Impl& m, const std::string& apiKey);
  static void drawKeyboardPanel(Impl& m, cairo_t* cr);
  // Add folders (menu_setup_folders.cpp; its pane's forms, menu_setup_network.cpp).
  static void startFolders(Impl& m);
  static void layoutFolders(Impl& m);
  static void drawFolders(Impl& m, cairo_t* cr);
  static void layoutPick(Impl& m);
  static void drawPick(Impl& m, cairo_t* cr);
  static void treeRows(Impl& m);
  static void layoutTree(Impl& m);
  static void drawTree(Impl& m, cairo_t* cr);
  // The pane's forms: a computer's sign-in (an SFTP one's pane), and Add a
  // computer; their fields and errors.
  static void layoutSignIn(Impl& m);
  static void signInFields(Impl& m, Menu::Impl::GroupLayout& g);
  static void formError(Impl& m, Menu::Impl::GroupLayout& g);
  static void layoutSftp(Impl& m);
  static void drawSftp(Impl& m, cairo_t* cr);
  // The place `root` needs a login: SMB's form, or SFTP's connect job.
  static void askLogin(Impl& m, const std::string& root);
  static void layoutAddComputer(Impl& m);
  static void layoutAdded(Impl& m);
  static void drawAdded(Impl& m, cairo_t* cr);
  static void showPlace(Impl& m, const std::string& root);
  // A tick box at x, y: empty (`state` 0), ticked (2), or ticked faded (1).
  static void drawTick(const Impl& m, cairo_t* cr, double x, double y, int state);
  // A list's scroll bar (the kit's): its sunk track from top to bottom, the
  // shown part's thumb.
  static void drawBar(const Impl& m, cairo_t* cr, double x, double top, double bottom, double scroll, double max);
  static void readFolder(Impl& m, const std::string& path);
  static void toggleOpen(Impl& m, const std::string& path);
  static void toggleTick(Impl& m, const std::string& path);
  static void addComputer(Impl& m);
  static void splitComputer(SetupFolders& f);  // "alex@nas:2222" into its fields
  static void ticksChanged(Impl& m);
  static void scrollTo(Impl& m, double to);
  // The texture's list to where it is scrolled: its rows moved on the GPU
  // and those coming into view drawn, or all of it drawn again.
  static void moveList(Impl& m);
  static void treeChanged(Impl& m, double y0);
  static std::vector<std::string> ticked(Impl& m);
  static std::string placeOf(Impl& m, const std::string& path);
  static Menu::Impl::Icon placeIcon(SetupFolders::Place::Kind kind);
  static void backToPicker(Impl& m);
  // Shared by the pages.
  static Menu::Impl::Button& add(Impl& m, Menu::Impl::Button b, double x, double y, double w, double h);
  // The footer (a dialog's buttons, on the panel's bottom edge): at its left
  // `left`, bare (Back, Set up later) unless `raised` (Add more folders); the
  // step's actions from the right, the last rightmost, filled if it is the
  // one to take (Action::primary).
  static void addFooter(Impl& m, const Menu::Impl::Action& left, Menu::Impl::Icon icon,
                        const std::vector<Menu::Impl::Action>& actions, bool raised = false);
  // Back, for the footer's left.
  static Menu::Impl::Action back(Impl& m, std::function<MenuCommand()> action);
  // Set up later: ends setup with nothing more (a bare button, dim).
  static Menu::Impl::Button& addLater(Impl& m, double x, double y);
  // A footer button's width.
  static double footerWidth(Impl& m, const std::string& label, bool icon = false);
};
using SetupPages = Menu::Impl::SetupPages;  // as its own files name it
