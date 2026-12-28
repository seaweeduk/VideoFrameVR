// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_setup.h"

#include "file_util.h"
#include "menu_list_parts.h"
#include "menu_setup_folders.h"
#include "menu_stash.h"  // stashNumber
#include "menu_style.h"
#include "platform.h"

#include <algorithm>
#include <cstdlib>

// Add folders: the places on the left
// (this device's home folder, its cards and drives, the computers on the
// network), the chosen one's folders on the right as a tree opened in
// place, each read only when opened (setup_places::readFolder()), ticks at
// any depth; a computer's sign-in in the tree's place.
// What it ticks is pinned when setup ends (Menu::endSetup()).

using namespace setup_folders;

namespace {

using Place = SetupFolders::Place;
using Kind = SetupFolders::Place::Kind;

using setup::kFooterY;
using setup::kH;
using setup::kW;
constexpr double kPad = kit::kSpaceTight;
// The tree: a folder's row as a list's (its tick, then its folder's tile,
// name and chevron), each level kIndent further in; the line under an opened
// folder. Its scroll bar at the pane's right.
constexpr double kRowH = kit::kRowH, kRowStep = kRowH + kit::kSpacePiece, kIndent = 40, kTickW = 56;
constexpr double kTitleButtonIn = 2;  // the title row's button from its top and bottom
constexpr double kLineH = 40, kLineStep = kLineH + kit::kSpacePiece, kTick = 32;
constexpr double kBarX = kScrollTrackW + kit::kSpaceTight;  // the bar from the list's right
std::string homeDir() {
  const char* home = std::getenv("HOME");
  return home && *home ? home : "/";
}

std::string printed(const char* format, int value) {
  char line[256];
  std::snprintf(line, sizeof(line), format, value);
  return line;
}

}  // namespace

namespace setup_folders {

std::string printed(const char* format, const std::string& value) {
  char line[256];
  std::snprintf(line, sizeof(line), format, value.c_str());
  return line;
}

}  // namespace setup_folders

namespace {

bool under(const std::string& path, const std::string& folder) {
  return path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 &&
         (path[folder.size()] == '/' || folder.back() == '/');
}

std::string lastPart(const std::string& path) { return path.substr(path.rfind('/') + 1); }

// The tree's order: by name, hidden ones after the others (readFolder()).
bool nameBefore(const std::string& a, const std::string& b) {
  const bool hiddenA = !a.empty() && a[0] == '.', hiddenB = !b.empty() && b[0] == '.';
  if (hiddenA != hiddenB) return hiddenB;
  return fileNameLess(a, b);
}

}  // namespace

// A tick box: a sunk well, or ticked (`state` 2) filled in the accent with
// its tick, faded in a ticked folder (1).
void SetupPages::drawTick(const Impl& m, cairo_t* cr, double x, double y, int state) {
  constexpr double r = 8;
  if (state == 0) {  // its edge lit faintly, to be seen on the dark box
    m.drawFinish(cr, Finish::Sunk, x, y, kTick, kTick, r);
    roundedRect(cr, x + 0.75, y + 0.75, kTick - 1.5, kTick - 1.5, r - 0.75);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.3);
    cairo_set_line_width(cr, 1.5);
    cairo_stroke(cr);
    return;
  }
  cairo_save(cr);
  cairo_rectangle(cr, x - 2, y - 2, kTick + 4, kTick + 6);
  cairo_clip(cr);
  cairo_push_group(cr);
  m.drawFinish(cr, Finish::Primary, x, y, kTick, kTick, r);
  Menu::Impl::drawIcon(cr, Menu::Impl::Icon::Check, x + kTick / 2, y + kTick / 2, 24);
  cairo_pop_group_to_source(cr);
  cairo_paint_with_alpha(cr, state == 2 ? 1.0 : 0.45);
  cairo_restore(cr);
}

// A list's scroll bar (the kit's): a sunk track, the shown part's thumb.
void SetupPages::drawBar(const Impl& m, cairo_t* cr, double x, double top, double bottom, double scroll, double max) {
  constexpr double w = kScrollTrackW;
  const double track = bottom - top;
  m.drawFinish(cr, Finish::Sunk, x, top, w, track, w / 2);
  const double h = std::max(kScrollThumbMin, track * track / (track + max));
  const double y = top + (track - h) * scroll / max;
  cairo_pattern_t* fill = cairo_pattern_create_linear(0, y, 0, y + h);
  cairo_pattern_add_color_stop_rgba(fill, 0, 1, 1, 1, 0.34);
  cairo_pattern_add_color_stop_rgba(fill, 1, 1, 1, 1, 0.22);
  roundedRect(cr, x, y, w, h, w / 2);
  cairo_set_source(cr, fill);
  cairo_fill(cr);
  cairo_pattern_destroy(fill);
}

void SetupPages::editFolders(Impl& m, const std::string& computer) {
  SetupMenu& s = *m.setup_;
  setStep(m, SetupMenu::Step::Folders);
  if (!s.folders) startFolders(m);
  auto& f = *s.folders;
  f.ticks = s.places;
  std::string root = computer;
  if (root.empty() && !f.ticks.empty()) {
    const auto& first = f.ticks.front();
    root = remote::isRemote(first) ? remote::root(first) : placeOf(m, first);
    if (f.tree != f.shown && (first == f.tree || under(first, f.tree))) root = f.tree;
  }
  showPlace(m, root.empty() ? "/" : root);
}

void SetupPages::startFolders(Impl& m) {
  cancelPress(m);
  SetupFolders& f = *(m.setup_->folders = std::make_unique<SetupFolders>());
  f.finding.start([] { return setup_places::findDrives(); });
  f.open.insert(homeDir());
  readFolder(m, homeDir());
}

void SetupPages::readFolder(Impl& m, const std::string& path) {
  SetupFolders::Reading reading;
  reading.job.start([path] { return setup_places::readFolder(path); });
  m.setup_->folders->folders[path] = std::move(reading);
}

const SetupFolders::Listed* SetupFolders::listed(const std::string& path) const {
  const auto it = folders.find(path);
  return it != folders.end() ? std::get_if<Listed>(&it->second) : nullptr;
}

const SetupFolders::Failed* SetupFolders::failed(const std::string& path) const {
  const auto it = folders.find(path);
  return it != folders.end() ? std::get_if<Failed>(&it->second) : nullptr;
}

bool SetupFolders::reading(const std::string& path) const {
  const auto it = folders.find(path);
  return it != folders.end() && std::holds_alternative<Reading>(it->second);
}

bool SetupFolders::needsReading(const std::string& path) const {
  return !folders.count(path) || failed(path);
}

// Every frame while setup runs.
void SetupPages::update(Impl& m) {
  SetupMenu& s = *m.setup_;
  updateControls(m);
  if (s.step == SetupMenu::Step::Media && m.setupShown()) updateMedia(m);
  if (!s.folders) return;
  SetupFolders& f = *s.folders;
  if (f.finding.take(f.drives) && s.step == SetupMenu::Step::Folders) m.dirty_ = true;
  // A page being drawn shows the tree as it started; folders read join it,
  // and its list moves to where it was scrolled meanwhile, once it shows.
  if (s.row >= 0) return;
  if (f.scroll != f.drawnScroll && scrolls(m)) moveList(m);
  for (auto& [path, folder] : f.folders) {
    SetupFolders::Reading* reading = std::get_if<SetupFolders::Reading>(&folder);
    setup_places::Folder read;
    if (!reading || !reading->job.take(read)) continue;
    if (read.status == remote::Status::Ok)
      folder = SetupFolders::Listed{std::move(read.folders), read.videos, read.hiddenVideos};
    else
      folder = SetupFolders::Failed{read.status};
    if (s.step != SetupMenu::Step::Folders || placeOf(m, path) != f.shown) continue;
    if (path == f.tree) {  // the place itself: its folders, or its sign-in
      const remote::Status status = read.status;
      if ((status == remote::Status::NeedsLogin ||
           (path.rfind("sftp://", 0) == 0 &&
            (status == remote::Status::HostKeyUnknown || status == remote::Status::HostKeyChanged))) &&
          m.network_.form.kind == Menu::Impl::SmbForm::Kind::None && !m.network_.form.busy())
        askLogin(m, remote::root(path));
      m.dirty_ = true;
      continue;
    }
    // Opened: as much of it as fits scrolled into view, or the rows from it down.
    const double before = f.scroll;
    double y = 0;
    for (const SetupFolders::Row& r : f.rows)
      if (r.path == path && r.folder) y = r.y;
    treeRows(m);
    if (f.reveal == path) {
      f.reveal.clear();
      double end = y + kRowH;
      for (const SetupFolders::Row& r : f.rows)
        if (r.path == path || under(r.path, path)) end = std::max(end, r.y + r.h);
      const double need = end + kPad - (f.bottom - f.top);
      if (need > f.scroll) f.scroll = std::clamp(std::min(y - kPad, need), 0.0, f.scrollMax);
    }
    treeChanged(m, f.scroll != before ? -1 : y);
  }
}

// A drive taken out goes with its ticks; the drives are looked for again
// for one put in.
void SetupPages::drivesChanged(Impl& m, const std::vector<std::string>& removed) {
  SetupMenu& s = *m.setup_;
  if (!s.folders) return;
  SetupFolders& f = *s.folders;
  const size_t before = s.places.size();
  for (const std::string& point : removed) {
    for (auto* list : {&s.places, &f.ticks})
      list->erase(std::remove_if(list->begin(), list->end(), [&](const auto& p) {
        return p == point || under(p, point);
      }), list->end());
    if (s.step == SetupMenu::Step::Folders && f.shown == point) showPlace(m, "/");
  }
  if (s.places.size() != before) savePlaces(m);
  f.finding.start([] { return setup_places::findDrives(); });
  m.dirty_ = true;
}

Menu::Impl::Icon SetupPages::placeIcon(Kind kind) {
  switch (kind) {
    case Kind::Home: return kStandaloneHeadset ? Menu::Impl::Icon::Headset : Menu::Impl::Icon::Computer;
    case Kind::Card: return Menu::Impl::Icon::Card;
    case Kind::Usb:
    case Kind::Drive: return Menu::Impl::Icon::Storage;
    case Kind::Computer: return Menu::Impl::Icon::Computer;
  }
  return Menu::Impl::Icon::Folder;
}

// The place a folder is in (its root), "" if none.
std::string SetupPages::placeOf(Impl& m, const std::string& path) {
  std::string best;
  for (const Place& p : m.setup_->folders->places)
    if ((path == p.root || under(path, p.root)) && p.root.size() > best.size()) best = p.root;
  return best;
}

// The ticks in the order the places and their trees show them.
std::vector<std::string> SetupPages::ticked(Impl& m) {
  std::vector<std::string> list = m.setup_->folders->ticks;
  const std::vector<Place>& places = m.setup_->folders->places;
  auto rank = [&](const std::string& path) {
    const std::string root = placeOf(m, path);
    for (size_t i = 0; i < places.size(); ++i)
      if (places[i].root == root) return i;
    return places.size();
  };
  auto parts = [](const std::string& path) {
    std::vector<std::string> out;
    for (size_t at = 0; at <= path.size();) {
      const size_t end = std::min(path.find('/', at), path.size());
      out.push_back(path.substr(at, end - at));
      at = end + 1;
    }
    return out;
  };
  std::stable_sort(list.begin(), list.end(), [&](const std::string& a, const std::string& b) {
    const size_t ra = rank(a), rb = rank(b);
    if (ra != rb) return ra < rb;
    const auto pa = parts(a), pb = parts(b);
    return std::lexicographical_compare(pa.begin(), pa.end(), pb.begin(), pb.end(), nameBefore);
  });
  return list;
}

// Kept with the marker by main.cpp (MenuCommand::SetupPlaces) and pinned
// when setup ends.
void SetupPages::savePlaces(Impl& m) {
  SetupMenu& s = *m.setup_;
  MenuCommand c;
  c.type = MenuCommand::SetupPlaces;
  for (const std::string& path : s.places) c.path += (c.path.empty() ? "" : "\n") + path;
  m.queueCommand(std::move(c));
}

// --- The page -----------------------------------------------------------

void SetupPages::showPlace(Impl& m, const std::string& root) {
  SetupFolders& f = *m.setup_->folders;
  f.scrolled[f.tree] = f.scroll;
  f.tree = root;
  f.shown = remote::isRemote(root) ? remote::root(root) : root;
  if (f.tree != f.shown) f.open.insert(f.tree);
  f.scroll = f.scrolled.count(root) ? f.scrolled[root] : 0;
  cancelPress(m);
  f.reveal.clear();
  m.network_.form = {};
  m.editing_ = root.empty();  // Add a computer: the keyboard up at once
  if (root.empty()) {
    f.computer.clear();
    f.user.clear();
    f.port = "22";
    f.sftp = false;
    f.field = 0;
  } else if (f.needsReading(root)) {
    readFolder(m, root);
  }
  m.dirty_ = true;
}

// The places on the left (those with ticked folders show how many), the
// box with the place's tree or its form, then Back and Add or Save.
void SetupPages::layoutFolders(Impl& m) {
  using Icon = Menu::Impl::Icon;
  SetupMenu& s = *m.setup_;
  SetupFolders& f = *s.folders;
  const SetupStrings& t = m.text().setup;
  const DriveStrings& d = m.text().drives;
  const double paneB = bottom(m);
  f.places.clear();
  // This device: its whole file system, its tree starting at Home (treeRows()).
  f.places.push_back({Kind::Home, "/", kStandaloneHeadset ? t.thisHeadset : t.thisComputer});
  for (const RemovableDrives::Drive& drive : f.drives) {
    const Kind kind = drive.kind == RemovableDrives::Kind::Card ? Kind::Card
                      : drive.kind == RemovableDrives::Kind::Usb ? Kind::Usb
                                                                 : Kind::Drive;
    const char* name = kind == Kind::Card ? d.card : kind == Kind::Usb ? d.usbDrive : d.drive;
    // Two of a kind go by their labels.
    const bool twin = std::count_if(f.drives.begin(), f.drives.end(), [&](const RemovableDrives::Drive& o) {
                        return o.kind == drive.kind;
                      }) > 1;
    f.places.push_back({kind, drive.mountPoint,
                        twin ? (drive.label.empty() ? lastPart(drive.mountPoint) : drive.label) : name});
  }
  const size_t computers = f.places.size();
  auto addComputerPlace = [&](const std::string& root) {
    if (std::none_of(f.places.begin(), f.places.end(), [&](const Place& p) { return p.root == root; }))
      f.places.push_back({Kind::Computer, root, m.serverName(root)});
  };
  for (const remote::Server& server : m.networkServers()) addComputerPlace(server.root);
  for (const std::string& root : f.hosts) addComputerPlace(root);
  for (const std::string& tick : f.ticks)  // ticked before setup was left
    if (remote::isRemote(tick)) addComputerPlace(remote::root(tick));

  double y = kPaneY;
  auto row = [&](const std::string& label, Icon icon, bool on, std::function<MenuCommand()> action) -> Menu::Impl::Button& {
    Menu::Impl::Button b = m.textButton(label, icon, std::move(action));
    b.nav = true;
    b.on = on;
    b.part = PartKind::List, b.look = static_cast<int>(ListLook::NavSection);
    b.fontSize = kit::kNavSize;
    b.radius = kit::kCorner;
    Menu::Impl::Button& added = add(m, b, kNavX, y, kNavW, kNavH);
    y += kNavStep;
    return added;
  };
  // "Network" over the computers, as a group's title (Looking … under it
  // while there are none yet).
  auto network = [&] {
    f.networkY = y;
    y += kit::kGroupTitle;
    if (m.network_.discovery.scanning() && f.places.size() == computers) y += kit::kGroupTitle;
  };
  for (size_t i = 0; i < f.places.size(); ++i) {
    if (i == computers) network();
    const Place& p = f.places[i];
    if (y + kNavH > paneB - (i >= computers ? kNavStep : 0)) continue;  // no room
    const int ticks = static_cast<int>(std::count_if(f.ticks.begin(), f.ticks.end(), [&](const std::string& path) {
      return placeOf(m, path) == p.root;
    }));
    Menu::Impl::Button& b = row(p.name, placeIcon(p.kind), p.root == f.shown, [&m, root = p.root] {
      showPlace(m, root);
      return MenuCommand{};
    });
    if (ticks > 0) b.badge = std::to_string(ticks);
  }
  if (f.places.size() == computers) network();
  Menu::Impl::Button& adding = row(t.addComputer, Icon::Plus, f.shown.empty(), [&m] {
    showPlace(m, "");
    return MenuCommand{};
  });
  adding.placeholder = !adding.on;

  f.top = kPaneY + kit::kGroupTitle, f.bottom = paneB - kPad, f.left = kPaneX + kPad, f.right = kPaneR - kPad - kBarX;
  switch (pane(m)) {
    case SetupFolders::Pane::AddComputer: layoutAddComputer(m); break;
    case SetupFolders::Pane::SignIn: layoutSignIn(m); break;
    case SetupFolders::Pane::Connecting: {
      Menu::Impl::PageLayout page(m, Menu::Impl::PageLayout::UnderHeader{}, t.videosTitle);
      page.groupAt(0, kPaneX, kPaneY, kPaneR - kPaneX, m.serverName(f.shown)).status(Lamp::Busy, t.connecting);
      break;
    }
    case SetupFolders::Pane::Tree: layoutTree(m); break;
  }

  const int n = static_cast<int>(f.ticks.size());
  const auto label = !s.places.empty() ? t.saveChanges : n == 0 ? t.pickFolders :
                     n == 1 ? t.addOneFolder : printed(t.addFolders, n);
  auto done = [&m] {
    setStep(m, SetupMenu::Step::Media);
    return MenuCommand{};
  };
  Menu::Impl::Action go{label, "", [&m, done] {
    m.setup_->places = ticked(m);
    savePlaces(m);
    return done();
  }, s.places.empty() && !n, true};
  if (m.setupTyping()) m.layoutKeyboard(kSetup, kW / 2);
  else addFooter(m, back(m, done), Icon::Arrow, {go});
}

void SetupPages::drawFolders(Impl& m, cairo_t* cr) {
  SetupFolders& f = *m.setup_->folders;
  const SetupStrings& t = m.text().setup;
  const Palette pal = m.palette();
  const double paneH = bottom(m) - kPaneY;
  drawHead(m, cr, t.videosTitle, t.videosText);
  m.drawFinish(cr, Finish::Group, kNavX, kPaneY, kNavW, paneH, kit::kGroupCorner);
  const Rgba& dim = pal.textDim;
  if (shows(cr, kNavX, f.networkY, kNavW, 2 * kit::kGroupTitle)) {
    m.drawText(cr, m.text().network.nav, kNavX + kit::kSpace, f.networkY, kNavW - kit::kSpace, kit::kGroupTitle,
               kit::kGroupTitleSize, true, false, dim.r, dim.g, dim.b);
    if (m.network_.discovery.scanning() && std::none_of(f.places.begin(), f.places.end(), [](const Place& p) {
          return p.kind == Kind::Computer;
        }))
      m.drawText(cr, t.looking, kNavX + kit::kSpace, f.networkY + kit::kGroupTitle, kNavW - kit::kSpace,
                 kit::kGroupTitle, kit::kWellSize, false, false, dim.r, dim.g, dim.b);
  }
  if (pane(m) == SetupFolders::Pane::Tree) {
    m.drawFinish(cr, Finish::Group, kPaneX, kPaneY, kPaneR - kPaneX, paneH, kit::kGroupCorner);
    const auto count = printed(t.selectedTotal, static_cast<int>(f.ticks.size()));
    const double w = m.textWidth(count, kit::kWellSize, false) + 4;
    m.drawText(cr, count, kPaneR - w - kit::kSpace, kPaneY, w, kit::kGroupTitle, kit::kWellSize,
               false, false, dim.r, dim.g, dim.b);
    for (const auto& place : f.places)
      if (place.root == f.shown)
        m.drawText(cr, place.name, kPaneX + kit::kSpace, kPaneY, f.titleRight - kPaneX - kit::kSpace,
                   kit::kGroupTitle, kit::kRowSize, true, false, pal.text.r, pal.text.g, pal.text.b);
    drawTree(m, cr);
  } else if (m.network_.form.kind != Menu::Impl::SmbForm::Kind::None && m.network_.form.sftp) {
    drawSftp(m, cr);
  }
  m.drawKeyboard(cr);
}

// --- The tree ------------------------------------------------------------

namespace {

bool isTicked(const std::vector<std::string>& ticks, const std::string& path) {
  return std::find(ticks.begin(), ticks.end(), path) != ticks.end();
}

// In a ticked folder: dimmed, ticked with it.
bool inherited(const std::vector<std::string>& ticks, const std::string& path) {
  return std::any_of(ticks.begin(), ticks.end(), [&](const std::string& t) { return under(path, t); });
}

}  // namespace

// The rows from the place's folders down through those open, each opened
// one ending with its line. This device's are Home and File system, opened
// in place like its folders; a card's or drive's start with the whole of it.
void SetupPages::treeRows(Impl& m) {
  SetupFolders& f = *m.setup_->folders;
  const SetupStrings& t = m.text().setup;
  f.rows.clear();
  f.hidden = false;
  const bool showHidden = m.view_.showHiddenItems;
  double y = 0;
  auto line = [&](const std::string& path, int depth, const std::string& text, bool failed) {
    SetupFolders::Row r;
    r.path = path;
    r.depth = depth;
    r.folder = false;
    r.line = text;
    r.failed = failed;
    r.y = y;
    r.h = kLineH;
    f.rows.push_back(r);
    y += kLineStep;
  };
  // A folder's rows; `depth` is its subfolders'.
  std::function<void(const std::string&, int)> walk = [&](const std::string& path, int depth) {
    if (const SetupFolders::Failed* failed = f.failed(path)) {
      line(path, depth - 1, failed->status == remote::Status::Offline ? m.text().network.offline : t.cantOpen, true);
      return;
    }
    const SetupFolders::Listed* listed = f.listed(path);
    if (!listed) {
      line(path, depth - 1, t.opening, false);
      return;
    }
    const SetupFolders::Listed& listing = *listed;
    bool folders = false;
    for (const setup_places::Folder::Sub& sub : listing.folders) {
      SetupFolders::Row r;
      r.path = path + (path.back() == '/' ? "" : "/") + sub.name;
      f.hidden |= sub.hidden;
      if (sub.hidden && !showHidden && !isTicked(f.ticks, r.path)) continue;  // one ticked stays
      folders = true;
      r.name = sub.name;
      r.depth = depth;
      r.opened = f.open.count(r.path) > 0;
      // Its chevron unless it is known to have no subfolders.
      const SetupFolders::Listed* read = f.listed(r.path);
      r.chevron = read ? !read->folders.empty() : sub.folders != 0;
      r.y = y;
      r.h = kRowH;
      f.rows.push_back(r);
      y += kRowStep;
      if (r.opened) walk(r.path, depth + 1);
    }
    f.hidden |= listing.hiddenVideos > 0;
    const int videos = listing.videos + (showHidden ? listing.hiddenVideos : 0);
    if (videos > 0)
      line(path, depth - 1,
           folders ? (videos == 1 ? t.oneVideoToo : printed(t.videosToo, stashNumber(videos)))
                   : (videos == 1 ? t.oneVideo : printed(t.videos, stashNumber(videos))),
           false);
    else if (!folders)
      line(path, depth - 1, t.empty, false);
  };
  const auto place = std::find_if(f.places.begin(), f.places.end(), [&](const Place& p) { return p.root == f.shown; });
  const Kind kind = place != f.places.end() ? place->kind : Kind::Computer;
  auto top = [&](const std::string& path, const std::string& name, bool whole) {
    SetupFolders::Row r;
    r.path = path;
    r.name = name;
    r.whole = whole;
    r.tickable = Places::pinnable(path);  // File system: it would take in every video on the device
    r.opened = !whole && f.open.count(path) > 0;
    r.chevron = !whole;
    r.y = y;
    r.h = kRowH;
    f.rows.push_back(r);
    y += kRowStep;
    if (r.opened) walk(path, 1);
  };
  if (kind == Kind::Home) {
    top(homeDir(), t.home, false);
    top("/", t.fileSystem, false);
  } else if (f.tree != f.shown && f.listed(f.tree)) {
    top(f.tree, f.tree.substr(f.shown.size() + 1), false);
  } else {
    if (kind != Kind::Computer && f.listed(f.shown))
      top(f.shown, kind == Kind::Card ? t.wholeCard : t.wholeDrive, true);
    walk(f.tree, 0);
  }
  f.height = y;
  f.scrollMax = std::max(0.0, f.height - (f.bottom - f.top));
  f.scroll = std::clamp(f.scroll, 0.0, f.scrollMax);
}

// A button for each row's tick and name where it shows.
void SetupPages::layoutTree(Impl& m) {
  SetupMenu& s = *m.setup_;
  SetupFolders& f = *s.folders;
  const SetupStrings& t = m.text().setup;
  treeRows(m);
  // The title row's end: the count at its widest (toggleTick() changes it
  // without another layout), and left of it the button for hidden items.
  f.titleRight = kPaneR - m.textWidth(printed(t.selectedTotal, 99), kit::kWellSize, false) - 2 * kit::kSpace;
  if (f.hidden) {
    Menu::Impl::Button b = m.textButton(m.text().showHiddenItems, Menu::Impl::Icon::None,
                                        command(MenuCommand::ToggleHiddenItems));
    b.latched = m.view_.showHiddenItems;
    b.fontSize = kit::kWellSize;
    b.radius = kit::kCorner;
    const double w = m.textWidth(b.label, kit::kWellSize, false) + 2 * kit::kSpace;
    f.titleRight -= w;
    add(m, b, f.titleRight, kPaneY + kTitleButtonIn, w, kit::kGroupTitle - 2 * kTitleButtonIn);
    f.titleRight -= kit::kSpace;
  }
  // The place itself not read: Try again.
  if (f.failed(f.tree)) {
    Menu::Impl::Button again = m.textButton(t.tryAgain, Menu::Impl::Icon::None, [&m] {
      readFolder(m, m.setup_->folders->tree);
      return MenuCommand{};
    });
    again.fontSize = kit::kRowSize;
    again.radius = kit::kCorner;
    add(m, again, f.left + kTickW + 4, f.top + kLineStep + kit::kSpaceTight,
        m.textWidth(t.tryAgain, kit::kRowSize, false) + 2 * 20, kit::kRowH);
  }
  for (const SetupFolders::Row& r : f.rows) {
    if (!r.folder) continue;
    const double y0 = f.top + r.y - f.scroll;
    const double top = std::max(y0, f.top), bottom = std::min(y0 + r.h, f.bottom);
    if (bottom - top < 1) continue;
    const double x0 = f.left + r.depth * kIndent;
    if (r.tickable) {
      Menu::Impl::Button tick = m.textButton("", Menu::Impl::Icon::None, [&m, path = r.path] {
        toggleTick(m, path);
        return MenuCommand{};
      });
      tick.bare = true;
      tick.radius = kit::kCorner;
      tick.disabled = inherited(f.ticks, r.path);
      add(m, tick, x0, top, kTickW, bottom - top);
    }
    Menu::Impl::Button name = m.textButton("", Menu::Impl::Icon::None, [&m, path = r.path, whole = r.whole] {
      if (whole)
        toggleTick(m, path);
      else
        toggleOpen(m, path);
      return MenuCommand{};
    });
    name.bare = true;
    name.radius = kit::kCorner;
    add(m, name, x0 + kTickW + 4, top, f.right - x0 - kTickW - 4, bottom - top);
  }
}

void SetupPages::drawTree(Impl& m, cairo_t* cr) {
  SetupMenu& s = *m.setup_;
  SetupFolders& f = *s.folders;
  const Palette pal = m.palette();
  double clipX0, clipY0, clipX1, clipY1;
  cairo_clip_extents(cr, &clipX0, &clipY0, &clipX1, &clipY1);
  cairo_save(cr);
  cairo_rectangle(cr, f.left - 4, f.top, f.right - f.left + 8, f.bottom - f.top);
  cairo_clip(cr);
  const Rgba warn = hexColour(0xff8a85);
  for (const SetupFolders::Row& r : f.rows) {
    const double y = f.top + r.y - f.scroll;
    if (y + r.h < std::max(clipY0, f.top) || y > std::min(clipY1, f.bottom)) continue;
    const double x0 = f.left + r.depth * kIndent;
    const double nameX = x0 + kTickW + 4;  // the name's button (layoutTree())
    // Its folder's tile, as a list row's picture.
    constexpr double tile = kRowH - 2 * kRowPictureIn;
    const double tileX = nameX + kRowPictureIn, textX = tileX + tile + kRowNameGap;
    if (!r.folder) {
      const Rgba& k = r.failed ? warn : pal.textDim;
      m.drawText(cr, r.line, textX + kIndent, y, f.right - textX - kIndent, r.h, kit::kNoteSize, false, false,
                 k.r, k.g, k.b);
      continue;
    }
    const bool on = isTicked(f.ticks, r.path), within = !on && inherited(f.ticks, r.path);
    if (on || within) {
      roundedRect(cr, x0, y, f.right - x0, r.h, kit::kCorner);
      setColor(cr, pal.accent, on ? 0.2 : 0.08);
      cairo_fill(cr);
    }
    // The tick box (File system has none).
    if (r.tickable) drawTick(m, cr, x0 + (kTickW - kTick) / 2, y + (r.h - kTick) / 2, on ? 2 : within ? 1 : 0);
    // The whole card or drive by its place's icon, File system as a drive.
    Menu::Impl::Icon icon = r.path == "/" ? Menu::Impl::Icon::Storage : Menu::Impl::Icon::Folder;
    for (const Place& p : f.places)
      if (r.whole && p.root == r.path) icon = placeIcon(p.kind);
    m.drawFinish(cr, Finish::Sunk, tileX, y + kRowPictureIn, tile, tile, kit::kPieceCorner);
    Menu::Impl::drawIcon(cr, icon, tileX + tile / 2, y + r.h / 2, std::round(tile * 0.62), pal.textDim.r,
                   pal.textDim.g, pal.textDim.b);
    const double chevronW = r.chevron ? 56 : kit::kSpace;
    const Rgba& ink = within ? pal.textDim : pal.text;
    m.drawText(cr, r.name, textX, y, f.right - chevronW - textX, r.h, kit::kRowSize, false, false, ink.r, ink.g,
               ink.b);
    if (r.chevron) {  // pointing down once opened
      cairo_save(cr);
      cairo_translate(cr, f.right - 28, y + r.h / 2);
      if (r.opened) cairo_rotate(cr, M_PI / 2);
      Menu::Impl::drawIcon(cr, Menu::Impl::Icon::Chevron, 0, 0, 24, pal.textDim.r, pal.textDim.g, pal.textDim.b);
      cairo_restore(cr);
    }
  }
  cairo_restore(cr);
  if (f.scrollMax > 0) drawBar(m, cr, f.right + kBarX - kScrollTrackW, f.top, f.bottom, f.scroll, f.scrollMax);
}

// The tree from tree pixel y down drawn again (all of it if y < 0: its
// scroll changed, and the texture will have it where it is now), its scroll
// bar too.
void SetupPages::treeChanged(Impl& m, double y) {
  SetupFolders& f = *m.setup_->folders;
  if (y < 0) f.drawnScroll = f.scroll;
  const double from = y < 0 ? f.top : std::clamp(f.top + y - f.scroll, f.top, f.bottom);
  damaged(m, from, f.bottom, f.left - 4, f.right + 4);
  damaged(m, kPaneY, f.top, kPaneX, kPaneR);  // the title's button for hidden items comes and goes
  damaged(m, f.top - 1, f.bottom + 1, f.right + kBarX - kScrollTrackW - 2, f.right + kBarX + 2);
}

// A ticked folder takes in those under it; ticking one clears the ticks
// inside it. Its rows, its place's count and the footer's button change.
void SetupPages::toggleTick(Impl& m, const std::string& path) {
  SetupMenu& s = *m.setup_;
  SetupFolders& f = *s.folders;
  if (inherited(f.ticks, path)) return;
  const auto it = std::find(f.ticks.begin(), f.ticks.end(), path);
  if (it != f.ticks.end()) {
    f.ticks.erase(it);
    if (f.hidden && !m.view_.showHiddenItems) m.dirty_ = true;  // a hidden share goes with its tick
  } else {
    f.ticks.erase(std::remove_if(f.ticks.begin(), f.ticks.end(),
                                  [&](const std::string& p) { return under(p, path); }),
                   f.ticks.end());
    f.ticks.push_back(path);
  }
  damaged(m, kPaneY, f.top, kPaneX, kPaneR);
  double y0 = -1, y1 = 0;
  for (const SetupFolders::Row& r : f.rows)
    if (r.path == path || under(r.path, path)) {
      if (y0 < 0) y0 = r.y;
      y1 = r.y + r.h;
    }
  if (y0 >= 0)
    damaged(m, std::max(f.top, f.top + y0 - f.scroll), std::min(f.bottom, f.top + y1 - f.scroll), f.left - 4,
            f.right + 4);
  // The places' badges, as one part.
  double navTop = kH, navBottom = 0;
  for (const Menu::Impl::Button& b : m.buttons_)
    if (b.nav && b.panel == kSetup) navTop = std::min(navTop, b.y), navBottom = std::max(navBottom, b.y + b.h);
  damaged(m, navTop - 2, navBottom + 2, kNavX + kNavW - 90, kNavX + kNavW + 4);
  // Add's shadow (its faint end beyond reach()) down to the panel's edge.
  damaged(m, kFooterY - MenuFinishes::reach(Finish::Primary), kH, kW - 560, kW);
}

// The name opens the folder in place (read the first time, and again after
// it failed: one needing a login, with one given since), or closes it.
void SetupPages::toggleOpen(Impl& m, const std::string& path) {
  SetupFolders& f = *m.setup_->folders;
  double y = 0;
  for (const SetupFolders::Row& r : f.rows)
    if (r.path == path && r.folder) y = r.y;
  if (f.open.erase(path) == 0) {
    f.open.insert(path);
    if (f.needsReading(path)) readFolder(m, path);
    f.reveal = f.reading(path) ? path : "";
  }
  // Read already: in view at once.
  const double before = f.scroll;
  treeRows(m);
  if (f.open.count(path) && f.reveal.empty()) {
    double end = y + kRowH;
    for (const SetupFolders::Row& r : f.rows)
      if (under(r.path, path) || (r.path == path && !r.folder)) end = std::max(end, r.y + r.h);
    const double need = end + kPad - (f.bottom - f.top);
    if (need > f.scroll) f.scroll = std::clamp(std::min(y - kPad, need), 0.0, f.scrollMax);
  }
  treeChanged(m, f.scroll != before ? -1 : y);
}

// --- Scrolling -------------------------------------------------------------

SetupFolders::Pane SetupPages::pane(const Impl& m) {
  const SetupFolders& f = *m.setup_->folders;
  const Menu::Impl::SmbForm& form = m.network_.form;
  if (f.shown.empty()) return SetupFolders::Pane::AddComputer;
  if (form.kind != Menu::Impl::SmbForm::Kind::None) return SetupFolders::Pane::SignIn;
  if (form.signing && form.root == f.shown) return SetupFolders::Pane::Connecting;
  return SetupFolders::Pane::Tree;
}

bool SetupPages::scrolls(const Impl& m) {
  const SetupMenu& s = *m.setup_;
  const SetupFolders* f = s.folders.get();
  return s.step == SetupMenu::Step::Folders && f && f->scrollMax > 0 &&
         pane(m) == SetupFolders::Pane::Tree;
}

// By whole texture pixels, so the texture's rows move on the GPU
// (CairoCanvas::shiftUp()) and only those coming into view are drawn.
void SetupPages::scroll(Impl& m, double rows) {
  if (!scrolls(m) || rows == 0) return;
  SetupFolders& f = *m.setup_->folders;
  constexpr double perPixel = menu_geometry::kRasterScale;
  const double wanted = f.scroll + rows * kRowStep + f.scrollRemainder;
  const double to = std::clamp(std::round(wanted * perPixel) / perPixel, 0.0, f.scrollMax);
  f.scrollRemainder = to > 0 && to < f.scrollMax ? wanted - to : 0;
  scrollTo(m, to);
}

void SetupPages::scrollTo(Impl& m, double to) {
  SetupFolders& f = *m.setup_->folders;
  if (to == f.scroll) return;
  f.scroll = to;
  m.scrolledAt_ = steadySeconds();
  if (m.setup_->row < 0) moveList(m);  // else once the page being drawn shows (update())
}

void SetupPages::moveList(Impl& m) {
  SetupFolders& f = *m.setup_->folders;
  const double up = f.scroll - f.drawnScroll;
  const double x0 = f.left - 4, x1 = f.right + 4;
  // A part of them still to draw would move with them, drawn where it was.
  const std::vector<SetupMenu::Box>& damage = m.setup_->damage;
  const bool waiting = std::any_of(damage.begin(), damage.end(), [&](const SetupMenu::Box& d) {
    return d.x1 > x0 && d.x0 < x1 && d.y1 > f.top && d.y0 < f.bottom;
  });
  if (m.dirty_ || waiting || f.drawnScroll < 0 || std::abs(up) >= f.bottom - f.top - 1) {
    damaged(m, f.top, f.bottom, x0, x1);
  } else {
    // From f.left: the rows have no pixels left of it, the box's rounded
    // corners do, and they stay where they are.
    m.setup_->canvas->shiftUp(static_cast<int>(f.left), static_cast<int>(f.top), static_cast<int>(x1),
                             static_cast<int>(f.bottom), up);
    if (up > 0)
      damaged(m, f.bottom - up, f.bottom, x0, x1);
    else
      damaged(m, f.top, f.top - up, x0, x1);
  }
  f.drawnScroll = f.scroll;
  damaged(m, f.top - 1, f.bottom + 1, f.right + 4, f.right + kBarX + 2);  // its bar
}

// A press on the list: it follows the pointer once moved kDragStart along
// it; let go unmoved, the row pressed does what it does.
bool SetupPages::press(Impl& m) {
  SetupMenu& s = *m.setup_;
  SetupFolders* f = s.folders.get();
  if (!f || s.step != SetupMenu::Step::Folders || m.pointerPanel_ != kSetup ||
      pane(m) != SetupFolders::Pane::Tree ||
      m.pointerY_ < f->top || m.pointerY_ > f->bottom || m.pointerX_ < f->left - 4 || m.pointerX_ > f->right + 20)
    return false;
  Menu::Impl::TreePress press;
  press.pressY = press.lastY = m.pointerY_;
  const int index = m.buttonAt(kSetup, m.pointerX_, m.pointerY_);
  if (index >= 0 && !m.buttons_[index].disabled) press.action = m.buttons_[index].action;
  m.beginPress(std::move(press));
  return true;
}

void SetupPages::cancelPress(Impl& m) {
  if (m.holding<Menu::Impl::TreePress>()) m.press_ = {};
}

MenuCommand SetupPages::drag(Impl& m, bool held) {
  constexpr double kDragStart = 24;  // as a browser list's
  SetupFolders& f = *m.setup_->folders;
  Menu::Impl::TreePress& d = std::get<Menu::Impl::TreePress>(m.press_);
  if (!held) {
    const std::function<MenuCommand()> action = d.moving ? nullptr : d.action;
    m.press_ = {};
    // None while a page is being drawn, as Menu::click().
    if (!action || m.pointerPanel_ != kSetup || m.setup_->row >= 0) return {};
    return action();
  }
  if (m.pointerPanel_ != kSetup) return {};
  if (!d.moving) {
    if (std::abs(m.pointerY_ - d.pressY) <= kDragStart) return {};
    d.moving = true;  // no row's action now
    d.action = nullptr;
    d.lastY = m.pointerY_;
  }
  const double moved = m.pointerY_ - d.lastY;
  d.lastY = m.pointerY_;
  if (moved != 0 && f.scrollMax > 0) scroll(m, -moved / kRowStep);
  return {};
}
