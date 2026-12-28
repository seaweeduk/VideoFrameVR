// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"

#include "menu_list_parts.h"
#include "menu_movietv.h"

#include "file_util.h"
#include "menu_stash.h"  // stashNumber
#include "menu_stash_covers.h"
#include "platform.h"
#include "stash.h"
#include "stash_stream.h"

#include <cmath>
#include <cstdarg>
#include <set>
#include <string_view>

// Offline downloads in the menu (docs/alpha/offline-downloads.md): the
// Offline place after the Library, the status of a video on its row or tile
// (its download button while pointed at, the tick once downloaded, the
// state on its picture while it is to go), the questions before a download
// (which drive, and when it won't fit) and before removing one. The copying
// itself is Offline's (offline.h), on its own threads.

namespace {

// How a PartKind::Offline button is drawn (Menu::Button::look).
enum class OfflineLook { None, Download, Row, Running, Drive, DriveChoice, Box };

// Room a download leaves on its drive, as Offline keeps it.
constexpr uint64_t kSpare = 64ull << 20;
// The drives: tiles in a well on the tools row.
constexpr double kDrivesH = 100;
// Done rows' columns before Remove's cell: the drive (at least this wide,
// its name after its icon), size and date.
constexpr double kDriveColumnW = 190, kDriveTextX = 36;
// The one copying: Pause and Cancel at its end.
constexpr double kRunningButtonH = 48;
// A download's bar, and a drive's.
constexpr double kBarH = kit::kSliderTrackH;

std::string printed(const char* format, ...) __attribute__((format(printf, 1, 2)));
std::string printed(const char* format, ...) {
  char buf[512];
  va_list args;
  va_start(args, format);
  std::vsnprintf(buf, sizeof(buf), format, args);
  va_end(args);
  return buf;
}

std::string baseName(const std::string& path) { return path.substr(path.find_last_of('/') + 1); }

int percentOf(const Offline::Download& d) {
  return static_cast<int>(std::floor(std::clamp(d.fraction(), 0.0, 1.0) * 100));
}

// One lambda for each of a std::variant's states (std::visit).
template <class... F> struct Visit : F... { using F::operator()...; };
template <class... F> Visit(F...) -> Visit<F...>;

bool running(const Offline& offline, const Offline::Download& d) {
  return d.is<Offline::Copying>() || offline.paused(d);
}

// To go and not started, or held and no longer held back: it is picked again in turn.
bool queued(const Offline& offline, const Offline::Download& d) {
  return d.is<Offline::Queued>() || (d.is<Offline::Held>() && !offline.paused(d));
}

const char* failedText(const OfflineStrings& t, Offline::Failure why) {
  switch (why) {
    case Offline::Failure::NoRoom: return t.failedNoRoom;
    case Offline::Failure::TooLarge: return t.tooLarge;
    case Offline::Failure::Denied: return t.failedDenied;
    case Offline::Failure::Incompatible: return t.failedIncompatible;
    case Offline::Failure::TrackUnavailable: return t.failedSubtitles;
    case Offline::Failure::Gone: break;
  }
  return t.failedGone;
}

const char* waitingText(const OfflineStrings& t, Offline::Wait why, const Offline::Download& download) {
  switch (why) {
    case Offline::Wait::Drive: return t.waitingDrive;
    case Offline::Wait::Broken: return t.restarting;
    case Offline::Wait::Unreadable: return t.waitingUnreadable;
    case Offline::Wait::SignIn: return strings().movieTv.signIn;
    case Offline::Wait::Server: return download.movie ? strings().movieTv.waitDirect : t.waitingServer;
  }
  return t.waitingServer;
}

// What a download shows, for a redraw key.
std::string stateKey(const Offline& offline, const Offline::Download& d) {
  const auto number = [](auto why) { return std::to_string(static_cast<int>(why)); };
  return std::visit(Visit{[](Offline::Queued) { return std::string("q"); },
                          [](Offline::Copying) { return std::string("c"); },
                          [&](Offline::Held) { return std::string(offline.paused(d) ? "p" : "q"); },
                          [&](Offline::Waiting w) { return "w" + number(w.why); },
                          [&](Offline::Failed f) { return "f" + number(f.why); },
                          [](Offline::Done done) { return std::string(done.present ? "d+" : "d-"); }},
                    d.state);
}

int64_t doneAt(const Offline::Download& d) { return std::get<Offline::Done>(d.state).at; }

const Offline::Download* byId(const Offline& offline, int64_t id) {
  for (const auto& d : offline.downloads())
    if (d.id == id) return &d;
  return nullptr;
}

}  // namespace

void Menu::Impl::drawProgressBar(cairo_t* cr, double x, double y, double w, double fraction,
                           bool paused) const {
  drawFinish(cr, Finish::Track, x, y, w, kBarH, kBarH / 2);
  const double done = w * std::clamp(fraction, 0.0, 1.0);
  if (done < 1) return;
  if (!paused) {
    drawAccentFill(cr, x, y, std::max(kBarH, done), kBarH, 1, kBarH / 2, w);
    return;
  }
  roundedRect(cr, x, y, std::max(kBarH, done), kBarH, kBarH / 2);
  setColor(cr, palette().textDim, 0.7);
  cairo_fill(cr);
}

void Menu::Impl::setServices(const MenuServices& services) {
  services_ = services;
  library_ = services.library;
  offline_ = services.offline;
  if (stashCovers_) stashCovers_->setOffline(offline_);
}

void Menu::Impl::showOffline() {
  if (!offline_) return;
  showPage(Page::Offline);
  list_.setPosition(downloads_.scroll);
}

// The library's oshash of a file, else Stash's.
std::string Menu::Impl::oshashFor(const std::string& path) const {
  std::string oshash = library_ ? library_->oshashOf(path) : std::string();
  if (oshash.empty() && stash_ && stash_->catalog())
    if (const int scene = stashSceneAt(*stash_->catalog(), path); scene >= 0)
      oshash = stash_->catalog()->scenes()[scene].oshash;
  return oshash;
}

// As listed: in the folder, the library or Stash; 0 if not known.
uint64_t Menu::Impl::sizeFor(const std::string& path) const {
  for (const FolderListing::Entry& e : files_.listing.entries())
    if (e.path == path && e.size > 0) return e.size;
  for (const LibraryItem& item : libraryPage_.items)
    if (item.entry.path == path && item.entry.size > 0) return item.entry.size;
  if (stash_ && stash_->catalog())
    if (const int scene = stashSceneAt(*stash_->catalog(), path); scene >= 0)
      return stash_->catalog()->scenes()[scene].size;
  return 0;
}

const Offline::Download* Menu::Impl::downloadOf(const std::string& path) const {
  if (!offline_ || path.empty()) return nullptr;
  return offline_->find(path, oshashFor(path));
}

// A video file here, on a share or Stash's stream that answers, not
// downloaded or queued; its name UTF-8, as the list of downloads keeps it.
bool Menu::Impl::downloadable(const std::string& path) const {
  if (!offline_ || path.empty() || !isVideoFile(path)) return false;
  if (!remote::isRemote(path) && !isStashScene(path) && path[0] != '/') return false;
  if (!validUtf8(path)) return false;
  return !offline_->serverDown(path) && !downloadOf(path) && hasDownloadDrive();
}

// Downloaded and there now; not shown where its server doesn't answer (all
// that shows there plays from this device).
bool Menu::Impl::downloadedMark(const std::string& path) const {
  const Offline::Download* d = downloadOf(path);
  return d && d->present() && !offline_->serverDown(d->source);
}

std::vector<const Offline::Download*> Menu::Impl::downloads() const {
  std::vector<const Offline::Download*> shown;
  if (offline_)
    for (const Offline::Download& d : offline_->downloads())
      if (!hides(d)) shown.push_back(&d);
  return shown;
}

bool Menu::Impl::hasDownloadDrive() const {
  const auto& drives = offline_->drives();
  return std::any_of(drives.begin(), drives.end(), [this](const auto& d) { return !hides(d); });
}

std::vector<Offline::Drive> Menu::Impl::drives() const {
  std::vector<Offline::Drive> shown;
  if (!offline_) return shown;
  std::set<std::string_view> copies;  // several downloads can share one
  for (const Offline::Drive& d : offline_->drives())
    if (!hides(d)) shown.push_back(d);
  for (const Offline::Download& d : offline_->downloads())
    for (Offline::Drive& drive : shown)
      if (drive.root == d.root && d.present() && hides(d.path) && copies.insert(d.path).second)
        drive.used -= std::min(drive.used, d.size);
  return shown;
}

std::string Menu::Impl::downloadRoot() const {
  std::string root;
  for (const Offline::Drive& d : drives()) {
    if (d.root == view_.downloadsTo) return d.root;
    if (root.empty() || d.internal) root = d.root;
  }
  return root;
}

std::string Menu::Impl::driveName(const Offline::Drive& d, bool full) const {
  const Strings& t = text();
  if (d.internal) return t.offline.internal;
  const char* kind = d.card ? t.drives.card : t.drives.usbDrive;
  if (d.label.empty()) return kind;
  return full ? std::string(kind) + " · " + d.label : d.label;
}

std::string Menu::Impl::driveName(const std::string& root, bool full) const {
  if (const Offline::Drive* d = offline_ ? offline_->drive(root) : nullptr) return driveName(*d, full);
  return baseName(root);
}

Menu::Impl::Icon Menu::Impl::driveIcon(const Offline::Drive& d) const {
  return d.internal ? Icon::Storage : d.card ? Icon::Card : Icon::Storage;
}

namespace {

// "2 min", "1 h 05 min", "under a minute".
std::string timeLeft(double seconds) {
  const OfflineStrings& t = strings().offline;
  if (seconds < 60) return t.underMinute;
  const int minutes = static_cast<int>(std::ceil(seconds / 60));
  if (minutes < 60) return printed(t.minutes, minutes);
  return printed(t.hours, minutes / 60, minutes % 60);
}

std::string progressText(const Offline& offline, const Offline::Download& d, const std::string& drive,
                         bool compact = false) {
  const auto& t = strings().offline;
  const std::string copied = sizeText(d.copied), total = sizeText(d.size);
  if (offline.paused(d))
    return printed(offline.pausedAll() ? t.paused : t.pausedPlaying, percentOf(d), copied.c_str(), total.c_str());
  if (!compact && d.speed > 0 && d.size > d.copied)
    return printed(t.copying, percentOf(d), copied.c_str(), total.c_str(),
                   sizeText(static_cast<uint64_t>(d.speed)).c_str(),
                   timeLeft((d.size - d.copied) / d.speed).c_str(), drive.c_str());
  return printed(t.copyingStart, percentOf(d), copied.c_str(), total.c_str(), drive.c_str());
}

// Bytes a drive can take now, after what is queued for it.
uint64_t roomOn(const Offline& offline, const Offline::Drive& d) {
  const uint64_t taken = offline.pending(d.root) + kSpare;
  return d.free > taken ? d.free - taken : 0;
}

bool fits(const Offline& offline, const Offline::Drive& d, uint64_t size) {
  return size <= d.largestFile && size <= roomOn(offline, d);
}

}  // namespace

// The download button: the first time with a card or USB drive in, the
// question where downloads go; else to the drive chosen.
MenuCommand Menu::Impl::startDownload(const std::string& path) {
  if (!offline_ || !downloadable(path)) return {};
  Button b;
  b.label = baseName(path);
  if (stashCovers_) describeFromStash(b, path);
  OfflineAsk ask;
  ask.name = b.label;
  ask.size = sizeFor(path);
  ask.enqueue = [this, path, size = ask.size, hash = oshashFor(path)](const auto& root) {
    services_.addDownload(path, size, hash, root);
  };
  return chooseDrive(std::move(ask));
}

MenuCommand Menu::Impl::chooseDrive(OfflineAsk ask) {
  downloads_.ask = std::move(ask);
  const auto shown = drives();
  const bool removable = std::any_of(shown.begin(), shown.end(), [](const Offline::Drive& d) { return !d.internal; });
  if (view_.downloadsTo.empty() && removable) {
    openDialog(Dialog::SaveTo, "");
    return {};
  }
  return downloadTo(downloadRoot());
}

// Queues the download for the drive, or says it won't fit (and where it would).
MenuCommand Menu::Impl::downloadTo(std::string root) {
  auto& ask = downloads_.ask;
  const Offline::Drive* drive = offline_->drive(root);
  if (!ask.enqueue) return {};
  if (drive && !fits(*offline_, *drive, ask.size)) {
    ask.root = root;
    ask.other.clear();
    for (const Offline::Drive& d : drives())  // internal storage first
      if (d.root != root && fits(*offline_, d, ask.size)) {
        ask.other = d.root;
        break;
      }
    openDialog(Dialog::NoRoom, "");
    return {};
  }
  ask.enqueue(root);
  ask = {};
  dirty_ = true;
  return {};
}

// What changed: anything but the progress redraws the browser; progress
// alone only the rows, tiles and parts showing it.
void Menu::Impl::offlineChanged() {
  std::string shape = std::string(offline_->pausedAll() ? "P" : "") + (offline_->stashDown() ? "S" : "");
  for (const Offline::Download& d : offline_->downloads())
    shape += std::to_string(d.id) + ":" + stateKey(*offline_, d) + d.root + "|";
  for (const Offline::Drive& d : offline_->drives()) shape += d.root + "|";
  for (const std::string& host : offline_->downServers()) shape += "!" + host;
  if (shape != downloads_.shape) {
    downloads_.shape = shape;
    ++downloads_.shapeGeneration;
    // Away from home, the library shows the copies in place of what's on the server.
    if (!libraryPage_.items.empty() && placeLibraryItems()) sortLibrary();
    if (page_ != Page::Main) browserChanged();
    return;
  }
  if (page_ == Page::Main) return;
  if (page_ == Page::Offline) browserChanged(0, list_.top - 4);  // the summary and the drives
  for (const Button& b : buttons_) {
    if (b.panel != kBrowser) continue;
    const auto* d = b.downloadId ? byId(*offline_, b.downloadId) : nullptr;
    if (!d && !b.offlinePath.empty() &&
        (b.part != PartKind::Offline || b.look != static_cast<int>(OfflineLook::Drive)))
      d = downloadOf(b.offlinePath);
    if (d && d->is<Offline::Copying>())
      browserChanged(b.y - 2, b.y + b.h + 2, b.x - 2, b.x + b.w + 2);
  }
}

void Menu::Impl::addOfflineButtons(const Button& item, double statusX, double lastLineY) {
  const Button row = item;  // pushing may move it
  const std::string& path = row.offlinePath;
  if (!offline_ || path.empty()) return;
  const OfflineStrings& t = text().offline;
  const bool tile = row.card;
  double tx, ty, tw, th;
  listPicture(row, tx, ty, tw, th);
  Button b;
  b.panel = row.panel;
  b.scrolls = row.scrolls;
  b.side = row.side;
  b.offlinePath = path;
  const Offline::Download* d = downloadOf(path);
  if (!d) {
    if (!downloadable(path)) return;
    b.part = PartKind::Offline, b.look = static_cast<int>(OfflineLook::Download);
    b.hoverOnly = true;  // right after its row: shown while either is pointed at
    b.tooltip = t.tipDownload;
    if (tile) {
      b.w = b.h = 54;
      b.x = tx + tw - b.w - 10;
      b.y = ty + 10;
    } else {
      b.w = b.h = std::min(kStatusColumnW, row.h);
      b.x = statusX + (kStatusColumnW - b.w) / 2;
      b.y = row.y + (row.h - b.h) / 2;
    }
    b.radius = b.w / 2;
    b.action = [this, path] { return startDownload(path); };
    buttons_.push_back(b);
    return;
  }
  b.bare = true;
  b.action = [this] {
    showOffline();
    return MenuCommand{};
  };
  if (d->done()) {
    if (!downloadedMark(path)) return;
    b.tooltip = printed(t.tipDownloaded, driveName(d->root, true).c_str());
    if (tile) {
      b.x = row.x + kit::kSpace - 8, b.y = lastLineY - 2, b.w = 38, b.h = 34;
    } else {
      b.x = statusX, b.y = row.y, b.w = kStatusColumnW, b.h = row.h;
    }
    b.radius = 8;
  } else {  // its state on the picture
    b.tooltip = t.tipShow;
    if (tile) {
      b.w = tw * 0.5, b.h = th * 0.42;
      b.x = tx + (tw - b.w) / 2, b.y = ty + (th - b.h) / 2 - 8;
      b.radius = 12;
    } else {
      b.x = tx, b.y = ty, b.w = tw, b.h = th;
      b.radius = kit::kPieceCorner;
    }
  }
  buttons_.push_back(b);
}

// A video to go: its picture darkened, and its state on it. No rings:
// "Queued", or a thin bar along the bottom (blue while copying, grey while
// paused) with the percent on tiles. List rows show an icon instead of words.
void Menu::Impl::drawOfflineState(cairo_t* cr, const Button& b, double x, double y, double w,
                            double h) const {
  if (!offline_ || b.offlinePath.empty()) return;
  const Offline::Download* d = downloadOf(b.offlinePath);
  if (!d || d->done()) return;
  const OfflineStrings& t = text().offline;
  const Palette& pal = palette();
  const bool tile = b.card;
  const bool failed = d->is<Offline::Failed>(), waiting = d->is<Offline::Waiting>();
  const double radius = tile || b.part != PartKind::Stash ? kit::kPieceCorner : 5;
  cairo_save(cr);
  roundedRect(cr, x, y, w, h, radius);
  cairo_clip_preserve(cr);
  cairo_set_source_rgba(cr, 0, 0, 0, 0.58);
  cairo_fill(cr);
  const bool bar = running(*offline_, *d) || (waiting && d->copied > 0);
  if (bar) {
    const double barH = tile ? 6 : 4;
    cairo_rectangle(cr, x, y + h - barH, w, barH);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.22);
    cairo_fill(cr);
    cairo_rectangle(cr, x, y + h - barH, w * std::clamp(d->fraction(), 0.0, 1.0), barH);
    if (d->is<Offline::Copying>())
      setColor(cr, pal.accent);
    else
      setColor(cr, pal.textDim);
    cairo_fill(cr);
  }
  const Rgba ink = failed                ? pal.danger
                   : offline_->paused(*d) ? pal.textDim
                                          : Rgba{1, 1, 1, 1};
  if (!tile) {  // too small for words: an icon
    if (failed || queued(*offline_, *d) || waiting)
      drawIcon(cr, failed ? Icon::Warning : Icon::Download, x + w / 2, y + h / 2,
               std::min(w, h) * 0.6, ink.r, ink.g, ink.b);
    cairo_restore(cr);
    return;
  }
  std::string label;
  if (queued(*offline_, *d)) label = t.shortStates[0];
  else if (waiting) label = t.shortStates[1];
  else if (failed) label = t.shortStates[2];
  else label = std::to_string(percentOf(*d)) + " %";
  drawText(cr, label, x + 4, y, w - 8, h, kit::kGroupTitleSize, true, true, ink.r, ink.g, ink.b, ink.a);
  cairo_restore(cr);
}

void Menu::Impl::drawOfflineTick(cairo_t* cr, double x, double cy, double size) const {
  const Palette& pal = palette();
  drawIcon(cr, Icon::Check, x, cy, size, pal.textDim.r, pal.textDim.g, pal.textDim.b);
}

// A drive's space on a sunk track: its offline videos in the accent, the
// rest used in grey.
void Menu::Impl::drawDriveBar(cairo_t* cr, const Offline::Drive& d, double x, double y, double w,
                        double h) const {
  drawFinish(cr, Finish::Track, x, y, w, h, h / 2);
  if (d.total == 0) return;
  const double used = std::min(1.0, static_cast<double>(d.total - std::min(d.free, d.total)) / d.total);
  const double mine = std::min(used, static_cast<double>(d.used) / d.total);
  if (w * used >= 1) {
    cairo_save(cr);
    cairo_rectangle(cr, x, y, w * used, h);
    cairo_clip(cr);
    roundedRect(cr, x, y, w, h, h / 2);
    setColor(cr, palette().textDim, 0.55);
    cairo_fill(cr);
    cairo_restore(cr);
  }
  if (w * mine >= 1) drawAccentFill(cr, x, y, w * mine, h, 1, h / 2, w);
}

namespace {

// What is to go (and how long it takes) or here.
std::string offlineSummary(const std::vector<const Offline::Download*>& downloads) {
  const OfflineStrings& t = strings().offline;
  int toGo = 0, here = 0;
  uint64_t left = 0, kept = 0;
  std::set<std::string_view> files;
  double speed = 0;
  for (const Offline::Download* shown : downloads) {
    const Offline::Download& d = *shown;
    if (d.done()) {
      here += d.present();
      if (d.present() && files.insert(d.path).second) kept += d.size;
      continue;
    }
    ++toGo;
    left += d.size > d.copied ? d.size - d.copied : 0;
    if (d.is<Offline::Copying>()) speed = d.speed;
  }
  if (toGo > 0 && speed > 0)
    return printed(t.summaryTime, stashNumber(toGo).c_str(), sizeText(left).c_str(),
                   timeLeft(left / speed).c_str());
  if (toGo > 0) return printed(t.summary, stashNumber(toGo).c_str(), sizeText(left).c_str());
  if (here > 0) return printed(t.summaryDone, stashNumber(here).c_str(), sizeText(kept).c_str());
  return {};
}

}  // namespace

// The Offline place: its header (Pause all); the drives in a well, the one
// new downloads go to chosen; then the list:
// To go, the one copying taller with its bar and its Pause and Cancel, and
// On this device, newest first, Remove at the end of the row pointed at.
void Menu::Impl::layoutOfflinePage() {
  const Strings& base = text();
  const OfflineStrings& t = base.offline;
  contentEdges();
  listShowsFolder_ = false;
  listColumns_ = false;
  if (!offline_) return;
  double right = kContentRight;
  const std::vector<const Offline::Download*> downloads = this->downloads();
  if (std::any_of(downloads.begin(), downloads.end(), [](const auto* d) { return !d->done(); })) {
    const bool paused = offline_->pausedAll();
    headerButton(right, paused ? t.resumeAll : t.pauseAll, [this, paused] {
      services_.pauseDownloads(!paused);
      return MenuCommand{};
    });
  }
  contentTitle(t.nav, offlineSummary(downloads), right);

  // The drives, side by side: pieces of a well.
  const std::vector<Offline::Drive> drives = this->drives();
  if (!drives.empty()) {
    constexpr double in = kit::kSpacePiece;
    Button well;
    well.panel = kBrowser;
    well.well = true;
    well.x = kContentLeft;
    well.y = kBrowserToolsY;
    well.w = kContentRight - kContentLeft;
    well.h = kDrivesH;
    well.radius = kit::kCorner;
    buttons_.push_back(well);
    const std::string chosen = downloadRoot();
    const double w = (well.w - in * (drives.size() + 1)) / drives.size();
    for (size_t i = 0; i < drives.size(); ++i) {
      Button tile;
      tile.panel = kBrowser;
      tile.piece = true;
      tile.x = well.x + in + i * (w + in);
      tile.y = well.y + in;
      tile.w = w;
      tile.h = well.h - 2 * in;
      tile.radius = kit::kPieceCorner;
      tile.part = PartKind::Offline, tile.look = static_cast<int>(OfflineLook::Drive);
      tile.offlinePath = drives[i].root;
      tile.selected = drives[i].root == chosen;
      tile.action = [root = drives[i].root] {
        MenuCommand c;
        c.type = MenuCommand::SetDownloadsTo;
        c.path = root;
        return c;
      };
      buttons_.push_back(tile);
    }
  }

  list_.top = drives.empty() ? kBrowserToolsY : kListTop;
  list_.bottom = kListBottom;
  // The list, in rows of kFileRowH: headings, the one copying taking two.
  struct Entry {
    const Offline::Download* d = nullptr;  // null: a heading
    std::string heading;
    int units = 1;
  };
  std::vector<const Offline::Download*> toGo, done;
  for (const Offline::Download* d : downloads) (d->done() ? done : toGo).push_back(d);
  std::stable_sort(done.begin(), done.end(), [](const auto* a, const auto* b) {
    if (a->present() != b->present()) return a->present();
    return doneAt(*a) > doneAt(*b);
  });
  std::vector<Entry> entries;
  if (!toGo.empty()) {
    entries.push_back({nullptr, std::string(t.toGo) + "   " + stashNumber(static_cast<long>(toGo.size())), 1});
    for (const auto* d : toGo) entries.push_back({d, "", running(*offline_, *d) ? 2 : 1});
  }
  if (!done.empty()) {
    int present = 0;
    for (const auto* d : done) present += d->present();
    entries.push_back({nullptr, std::string(t.onDevice) + "   " + stashNumber(present), 1});
    for (const auto* d : done) entries.push_back({d, "", 1});
  }
  int units = 0;
  for (const Entry& e : entries) units += e.units;
  list_.rowHeight = kFileRowH;
  list_.rows = std::max(1, static_cast<int>((list_.bottom - list_.top) / kFileRowH));
  list_.count = units;
  int first, end;
  clampScroll(list_.count, list_.rows, first, end);
  const double x0 = list_.left, rowW = list_.right - kScrollbarRoom - x0;
  constexpr double rowH = kFileRowH - kRowGap;
  // The drive column: as wide as the longest drive name in it needs, the
  // columns taking at most half the row.
  downloads_.driveColumnW = kDriveColumnW;
  std::vector<std::string> roots;
  for (const auto* d : done)
    if (std::find(roots.begin(), roots.end(), d->root) == roots.end()) roots.push_back(d->root);
  for (const std::string& root : roots) {
    const Offline::Drive* drive = offline_->drive(root);
    const std::string name = drive ? driveName(*drive, false) : baseName(root);
    downloads_.driveColumnW = std::max(downloads_.driveColumnW, kDriveTextX + std::ceil(textWidth(name, 24, false)) + 2);
  }
  const double most = rowW / 2 - kSizeColumnW - kDateColumnW - 2 * kColumnGap;
  downloads_.driveColumnW = std::min(downloads_.driveColumnW, std::max(kDriveColumnW, most));
  std::vector<ListItem> items;
  int firstItem = -1, endItem = 0;
  int at = 0;
  for (const Entry& e : entries) {
    const int from = at;
    at += e.units;
    if (e.d) items.push_back(ListItem{"", false, nullptr});
    // A scene from Stash's stream as it plays now (its source names it on disk).
    const std::string source = !e.d ? std::string()
                               : isStashSource(e.d->source) ? stashSourceLocator(e.d->source)
                                                            : e.d->source;
    if (e.d && e.d->movie)
      items.back().thumbPath = MovieTvPages::offlinePicture(*e.d);
    else if (e.d)
      items.back().thumbPath =
          e.d->present() && (source.empty() || offline_->serverDown(source)) ? e.d->path : source;
    if (at <= first || from >= end) continue;
    const double y = list_.top + (from - list_.offset - list_.fraction) * kFileRowH;
    if (!e.d) {  // a heading, at the bottom of its row, over the rows it heads
      Button heading;
      heading.panel = kBrowser;
      heading.x = x0;
      heading.y = y + rowH - kListHeaderH;
      heading.w = rowW;
      heading.h = kListHeaderH;
      heading.label = e.heading;
      heading.part = PartKind::List, heading.look = static_cast<int>(ListLook::Section);
      heading.scrolls = true;
      buttons_.push_back(heading);
      continue;
    }
    if (firstItem < 0) firstItem = static_cast<int>(items.size()) - 1;
    endItem = static_cast<int>(items.size());
    const Offline::Download& d = *e.d;
    Button row;
    row.panel = kBrowser;
    row.x = x0;
    row.y = y;
    row.w = rowW;
    row.h = e.units * kFileRowH - kRowGap;
    row.radius = kit::kCorner;
    row.listRow = true;
    row.scrolls = true;
    row.fontSize = kit::kRowSize;
    row.downloadId = d.id;
    row.part = PartKind::Offline;
    row.look = static_cast<int>(e.units == 2 ? OfflineLook::Running : OfflineLook::Row);
    setThumbnailOrIcon(row, items.back());
    if (d.movie) {
      MovieTvPages::offlineRow(*this, row, d);
    } else {
      row.label = baseName(d.source);
      if (stashCovers_) row.tooltip = describeFromStash(row, d.source);
      const std::string play = d.present() ? d.path : source;  // none: Stash's other server
      row.selected = !play.empty() && (play == view_.currentFile || d.source == view_.currentFile);
      row.action = [this, play] {
        if (play.empty()) return MenuCommand{};
        played_.list.clear();
        return openVideo(play);
      };
    }
    buttons_.push_back(row);
    const size_t rowIndex = buttons_.size() - 1;
    const int64_t id = d.id;
    double end = row.x + row.w - kit::kSpace;  // the buttons in its end, right to left
    if (e.units == 1) {  // Remove or Cancel, round, while it is pointed at
      const bool remove = d.done();
      Button& button = addRound(remove ? Icon::Trash : Icon::Close, remove ? t.tipRemove : t.tipCancel,
                                [this, id, remove, source = d.source,
                                 name = d.movie ? row.label + " · " + row.byline : row.label] {
                                  if (!remove) {
                                    services_.cancelDownload(id);
                                    return MenuCommand{};
                                  }
                                  downloads_.ask = {};
                                  downloads_.ask.id = id;
                                  downloads_.ask.name = name;
                                  openDialog(Dialog::RemoveDownload, source);
                                  return MenuCommand{};
                                },
                                end - kRowRoundSize, y + (rowH - kRowRoundSize) / 2, kRowRoundSize);
      button.panel = kBrowser;
      button.bare = true;
      button.hoverOnly = true;
      button.scrolls = true;
      button.iconSize = 24;
      button.dangerHover = remove;
      end = button.x - kColumnGap;
    }
    if (d.is<Offline::Failed>()) {
      Button again = textButton(t.tryAgain, Icon::None, [this, id] {
        services_.retryDownload(id);
        return MenuCommand{};
      });
      again.panel = kBrowser;
      again.fontSize = kit::kWellSize;
      again.w = textWidth(t.tryAgain, kit::kWellSize, false) + 2 * kButtonPadX;
      again.h = kRowRoundSize;
      again.x = end - again.w;
      again.y = y + (rowH - again.h) / 2;
      again.radius = kit::kPieceCorner;
      again.scrolls = true;
      buttons_.push_back(again);
      end = again.x - kColumnGap;
    }
    if (e.units == 2) {  // Pause (all, as one copies at a time) and Cancel
      const bool paused = offline_->pausedAll();
      Button cancel = textButton(base.cancel, Icon::None, [this, id] {
        services_.cancelDownload(id);
        return MenuCommand{};
      });
      Button pause = textButton(paused ? t.resume : t.pause, Icon::None, [this, paused] {
        services_.pauseDownloads(!paused);
        return MenuCommand{};
      });
      for (Button* b : {&cancel, &pause}) {
        b->panel = kBrowser;
        b->fontSize = kit::kWellSize;
        b->w = textWidth(b->label, kit::kWellSize, false) + 2 * kButtonPadX;
        b->h = kRunningButtonH;
        b->x = end - b->w;
        b->y = row.y + (row.h - b->h) / 2;
        b->radius = kit::kCorner;
        b->scrolls = true;
        end = b->x - kit::kSpaceTight;
      }
      buttons_.push_back(pause);
      buttons_.push_back(cancel);
      end += kit::kSpaceTight - kit::kSpaceEdge;
    }
    // What the row draws stops before its buttons (drawDownloadRow()).
    buttons_[rowIndex].inner = row.x + row.w - kit::kSpace - end;
  }
  Button probe;
  probe.h = rowH;
  if (firstItem >= 0) wantThumbnails(items, firstItem, endItem, list_.rows, listThumbW(probe));
  addScrollbar();
}

// "Offline" and what is to go or here (layoutOfflinePage()); with nothing
// yet, what to do (drawListStates()).
void Menu::Impl::drawOfflineHeading(cairo_t* cr) {
  if (offline_) drawPageHead(cr);
}

// A download's row: its picture and name; the one copying with its bar and
// how it goes under its name; the state or, once done, the drive, size and
// date at the right, before its buttons.
void Menu::Impl::drawDownloadRow(cairo_t* cr, const Button& b, const double ink[4]) const {
  const OfflineStrings& t = text().offline;
  const Palette& pal = palette();
  const double dim[4] = {pal.textDim.r, pal.textDim.g, pal.textDim.b, pal.textDim.a};
  const auto* d = byId(*offline_, b.downloadId);
  if (!d) return;
  const bool gone = d->done() && !d->present();
  if (gone) cairo_push_group(cr);
  double tx, ty, tw, th;
  listPicture(b, tx, ty, tw, th);
  const double nameX = tx + tw + kRowNameGap;
  double end = b.x + b.w - kit::kSpace - b.inner;  // where the name may reach
  if (static_cast<OfflineLook>(b.look) == OfflineLook::Running) {
    const bool paused = offline_->paused(*d);
    const auto line = progressText(*offline_, *d, driveName(d->root, false));
    drawRowLead(cr, b, ink, end, b.y + 6, 40);
    drawProgressBar(cr, nameX, b.y + 52, end - nameX, d->fraction(), paused);
    drawText(cr, line, nameX, b.y + 64, end - nameX, 36, kit::kGroupTitleSize, false, false, dim[0],
             dim[1], dim[2]);
    return;
  }
  if (d->done()) {
    // The drive, the size and when it was downloaded; or that it isn't there.
    const double dateX = end - kDateColumnW;
    const double sizeX = dateX - kColumnGap - kSizeColumnW;
    const double driveX = sizeX - kColumnGap - downloads_.driveColumnW;
    const Offline::Drive* drive = offline_->drive(d->root);
    drawIcon(cr, drive ? driveIcon(*drive) : Icon::Card, driveX + 14, b.y + b.h / 2, 24, dim[0], dim[1],
             dim[2]);
    drawText(cr, drive ? driveName(*drive, false) : baseName(d->root), driveX + kDriveTextX, b.y,
             downloads_.driveColumnW - kDriveTextX, b.h, 24, false, false, dim[0], dim[1], dim[2]);
    if (gone) {
      drawText(cr, t.missing, sizeX, b.y, end - sizeX, b.h, 24, false, false, dim[0], dim[1], dim[2]);
    } else {
      const std::string bytes = sizeText(d->size);
      const double w = textWidth(bytes, 24, false);
      drawText(cr, bytes, sizeX + kSizeColumnW - w, b.y, w + 2, b.h, 24, false, false, dim[0], dim[1],
               dim[2]);
      drawText(cr, dateText(doneAt(*d)), dateX, b.y, kDateColumnW, b.h, 24, false, false, dim[0],
               dim[1], dim[2]);
    }
    end = driveX - kColumnGap;
  } else {  // its state, at the right
    std::string state;
    Rgba stateInk = pal.textDim;
    if (queued(*offline_, *d)) {
      state = printed(t.queuedSize, sizeText(d->size).c_str());
    } else if (const auto* w = std::get_if<Offline::Waiting>(&d->state)) {
      state = waitingText(t, w->why, *d);
      if (d->size) state += " · " + sizeText(d->size);
    } else if (const auto* f = std::get_if<Offline::Failed>(&d->state)) {
      state = failedText(t, f->why);
      stateInk = pal.danger;
    }
    if (!state.empty()) {
      const double w = std::min(textWidth(state, 24, false) + 2, (end - nameX) * 0.5);
      drawText(cr, state, end - w, b.y, w, b.h, 24, false, false, stateInk.r, stateInk.g, stateInk.b);
      end -= w + kColumnGap;
    }
  }
  drawRowLead(cr, b, ink, end, b.y, b.h);
  if (gone) {
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, 0.5);
  }
}

// A drive as a piece of the Offline place's well: its icon, name and (the
// chosen one) "New downloads"; its bar, and what its offline videos take
// and what is free.
void Menu::Impl::drawDriveTile(cairo_t* cr, const Button& b, const double ink[4]) const {
  const OfflineStrings& t = text().offline;
  const Palette& pal = palette();
  const auto shown = drives();
  const auto drive = std::find_if(shown.begin(), shown.end(), [&](const auto& d) { return d.root == b.offlinePath; });
  if (drive == shown.end()) return;
  constexpr double pad = kit::kSpace, icon = 28, lineSize = kit::kGroupTitleSize;
  const Rgba& iconInk = b.selected ? pal.textAccent : pal.textDim;
  drawIcon(cr, driveIcon(*drive), b.x + pad + icon / 2, b.y + 26, icon, iconInk.r, iconInk.g, iconInk.b);
  const double nameX = b.x + pad + icon + 12;
  double nameEnd = b.x + b.w - pad;
  if (b.selected) {
    const double w = textWidth(t.newDownloads, lineSize, false) + 2;
    drawText(cr, t.newDownloads, nameEnd - w, b.y + 6, w, 40, lineSize, false, false, pal.textDim.r,
             pal.textDim.g, pal.textDim.b);
    nameEnd -= w + kit::kSpace;
  }
  drawText(cr, driveName(*drive, false), nameX, b.y + 6, nameEnd - nameX, 40, kit::kRowSize, false,
           false, ink[0], ink[1], ink[2]);
  drawDriveBar(cr, *drive, b.x + pad, b.y + 50, b.w - 2 * pad, kBarH);
  // A key in the accent before what the offline videos take, then what is free.
  const std::string mine = printed(t.offlineVideos, drive->used ? sizeText(drive->used).c_str() : "0");
  const std::string free =
      "·  " + printed(t.freeOf, sizeText(drive->free).c_str(), sizeText(drive->total).c_str());
  const double lineY = b.y + 60, lineH = 28;
  roundedRect(cr, b.x + pad, lineY + lineH / 2 - 5, 10, 10, 2);
  setColor(cr, pal.accent);
  cairo_fill(cr);
  const double mineW = textWidth(mine, lineSize, false);
  drawText(cr, mine, b.x + pad + 18, lineY, mineW + 4, lineH, lineSize, false, false, pal.textDim.r,
           pal.textDim.g, pal.textDim.b);
  const double freeX = b.x + pad + 18 + mineW + 12;
  drawText(cr, free, freeX, lineY, b.x + b.w - pad - freeX, lineH, lineSize, false, false, ink[0],
           ink[1], ink[2]);
}

void Menu::Impl::drawOfflineButton(cairo_t* cr, const Button& b, const double ink[4]) const {
  const Strings& base = text();
  const OfflineStrings& t = base.offline;
  const Palette& pal = palette();
  const double dim[4] = {pal.textDim.r, pal.textDim.g, pal.textDim.b, pal.textDim.a};
  switch (static_cast<OfflineLook>(b.look)) {
    case OfflineLook::Download: {
      if (b.w >= 50) {  // on a picture: a dark disc under it
        cairo_arc(cr, b.x + b.w / 2, b.y + b.h / 2, b.w / 2, 0, 2 * M_PI);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.6);
        cairo_fill(cr);
        drawIcon(cr, Icon::Download, b.x + b.w / 2, b.y + b.h / 2, b.w * 0.56, 1, 1, 1);
      } else {
        drawIcon(cr, Icon::Download, b.x + b.w / 2, b.y + b.h / 2, 26, ink[0], ink[1], ink[2]);
      }
      return;
    }
    case OfflineLook::Row:
    case OfflineLook::Running:
      drawDownloadRow(cr, b, ink);
      return;
    case OfflineLook::Drive:
      drawDriveTile(cr, b, ink);
      return;
    case OfflineLook::DriveChoice: {  // Save to's: name, what it is, the bar, its room
      const Offline::Drive* drive = offline_->drive(b.offlinePath);
      if (!drive) return;
      drawFinish(cr, Finish::Raised, b.x, b.y, b.w, b.h, b.radius);
      if (b.on) {
        roundedRect(cr, b.x + 1.5, b.y + 1.5, b.w - 3, b.h - 3, b.radius);
        setColor(cr, pal.edge);
        cairo_set_line_width(cr, 3);
        cairo_stroke(cr);
      }
      constexpr double pad = 28;
      const std::string free = printed(t.freeOf, sizeText(drive->free).c_str(),
                                       sizeText(drive->total).c_str());
      drawIcon(cr, driveIcon(*drive), b.x + pad + 16, b.y + 44, 34, 1, 1, 1);
      drawText(cr, drive->internal ? t.internal : drive->card ? base.drives.card : base.drives.usbDrive,
               b.x + pad + 48, b.y + 20, b.w - 2 * pad - 48, 48, 30, true, false, 1, 1, 1);
      const std::string what = drive->internal
                                   ? (kStandaloneHeadset ? t.internalHeadset : t.internalComputer)
                                   : drive->label;
      drawText(cr, what, b.x + pad, b.y + 72, b.w - 2 * pad, 36, 24, false, false, dim[0], dim[1],
               dim[2]);
      drawDriveBar(cr, *drive, b.x + pad, b.y + 121, b.w - 2 * pad, kBarH);
      drawText(cr, free, b.x + pad, b.y + 140, b.w - 2 * pad, 36, 24, false, false, 1, 1, 1);
      return;
    }
    case OfflineLook::Box: {  // "Offline", then Download or the state
      const auto* own = b.downloadId ? byId(*offline_, b.downloadId) : downloadOf(b.offlinePath);
      if (!own && b.downloadId) return;
      drawFinish(cr, Finish::Sunk, b.x, b.y, b.w, b.h, b.radius);
      const double pad = 20;
      drawText(cr, t.nav, b.x + pad, b.y + 10, b.w - 2 * pad, 40, 26, true, false, 1, 1, 1);
      std::string line;
      Rgba lineInk = pal.textDim;
      if (!own) {
        line = b.label;
        if (line.empty()) {
          const uint64_t bytes = sizeFor(b.offlinePath);
          line = bytes ? std::string(t.download) + " · " + sizeText(bytes) : t.download;
        }
        lineInk = pal.textAccent;
        drawIcon(cr, Icon::Download, b.x + pad + 12, b.y + 74, 26, lineInk.r, lineInk.g, lineInk.b);
        drawText(cr, line, b.x + pad + 36, b.y + 54, b.w - 2 * pad - 36, 40, 24, false, false,
                 lineInk.r, lineInk.g, lineInk.b);
        return;
      }
      if (running(*offline_, *own)) {
        line = progressText(*offline_, *own, driveName(own->root, false), b.downloadId != 0);
        drawProgressBar(cr, b.x + pad, b.y + b.h - 28, b.w - 2 * pad, own->fraction(), offline_->paused(*own));
      } else if (queued(*offline_, *own)) {
        line = printed(t.queuedSize, sizeText(own->size).c_str());
      } else if (const auto* w = std::get_if<Offline::Waiting>(&own->state)) {
        line = waitingText(t, w->why, *own);
      } else if (const auto* f = std::get_if<Offline::Failed>(&own->state)) {
        line = failedText(t, f->why);
        lineInk = pal.danger;
      } else if (own->done()) {
        line = own->present() ? printed(t.downloaded, driveName(own->root, true).c_str()) : t.missing;
        if (own->present()) drawOfflineTick(cr, b.x + pad + 12, b.y + 74, 24);
      }
      const double lineX = own->present() ? b.x + pad + 36 : b.x + pad;
      const double room = b.x + b.w - pad - lineX;
      if (own->present() && shortened(line, 22, room, 0))
        line = printed(t.downloaded, driveName(own->root, false).c_str());
      drawText(cr, line, lineX, b.y + 54, room, 40, 22, false, false, lineInk.r, lineInk.g, lineInk.b);
      return;
    }
    case OfflineLook::None:
      return;
  }
}

Menu::Impl::Button& Menu::Impl::offlineBox(double x, double y, double w, double h) {
  auto& b = buttons_.emplace_back();
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = h;
  b.radius = 18;
  b.bare = true;
  b.part = PartKind::Offline, b.look = static_cast<int>(OfflineLook::Box);
  return b;
}

void Menu::Impl::addOfflineBox(const std::string& path, double x, double y, double w, double h, int64_t id) {
  if (!offline_ || (!id && !downloadOf(path) && !downloadable(path))) return;
  auto& b = offlineBox(x, y, w, h);
  b.offlinePath = path;
  b.downloadId = id;
  b.action = [this, path, id] {
    if (!id && !downloadOf(path)) return startDownload(path);
    showOffline();
    return MenuCommand{};
  };
  b.tooltip = id || downloadOf(path) ? text().offline.tipShow : "";
}

// Save downloads to (the drives as cards to pick from), Won't fit, and
// Remove a download.
void Menu::Impl::layoutOfflineDialog(DialogLayout& dialog) {
  using Ink = DialogLayout::Ink;
  const Strings& base = text();
  const OfflineStrings& t = base.offline;
  auto close = [this] {
    closeDialog();
    downloads_.ask = {};
    return MenuCommand{};
  };
  if (!offline_) {
    dialog.button(textButton(base.cancel, Icon::None, close));
    return;
  }
  const auto& name = downloads_.ask.name;
  dialog.button(textButton(base.cancel, Icon::None, close));
  if (dialog_ == Dialog::SaveTo) {
    dialog.title(t.saveToTitle);
    dialog.line(downloads_.ask.size ? sizeText(downloads_.ask.size) + " · " + name : name, Ink::Strong, 2);
    // One press picks the drive, remembers it and downloads there.
    const std::vector<Offline::Drive> drives = this->drives();
    if (drives.empty()) return;
    constexpr double cardH = 190;
    dialog.room(cardH + kit::kSpace, [this, drives](double x, double y, double w) {
      const double gap = kit::kSpace;
      const double each = (w - gap * (drives.size() - 1)) / drives.size();
      for (size_t i = 0; i < drives.size(); ++i) {
        Button card;
        card.panel = kBrowser;
        card.popup = true;
        card.x = x + i * (each + gap);
        card.y = y + kit::kSpaceTight;
        card.w = each;
        card.h = cardH;
        card.radius = kit::kGroupCorner;
        card.part = PartKind::Offline, card.look = static_cast<int>(OfflineLook::DriveChoice);
        card.offlinePath = drives[i].root;
        card.action = [this, root = drives[i].root] {
          closeDialog();
          downloadTo(root);
          MenuCommand c;
          c.type = MenuCommand::SetDownloadsTo;
          c.path = root;
          return c;
        };
        buttons_.push_back(card);
      }
    });
    dialog.line(t.saveToHint);
  } else if (dialog_ == Dialog::NoRoom) {
    const Offline::Drive* drive = offline_->drive(downloads_.ask.root);
    const std::string driveText = drive ? driveName(*drive, false) : baseName(downloads_.ask.root);
    dialog.title(printed(t.noRoomTitle, driveText.c_str()));
    dialog.line(name, Ink::Strong, 2);
    if (drive && downloads_.ask.size > drive->largestFile) {
      dialog.line(t.tooLarge, Ink::Warn);
    } else {
      const uint64_t room = drive ? roomOn(*offline_, *drive) : 0;
      dialog.line(printed(t.needs, sizeText(downloads_.ask.size).c_str(), room ? sizeText(room).c_str() : "0"),
                  Ink::Warn);
      dialog.line(downloads_.ask.other.empty()
                      ? std::string(t.noRoomHintOnly)
                      : printed(t.noRoomHint, driveName(downloads_.ask.other, false).c_str()),
                  Ink::Dim, 2);
    }
    const Offline::Drive* other = downloads_.ask.other.empty() ? nullptr : offline_->drive(downloads_.ask.other);
    if (!other) return;
    dialog.button(textButton(printed(t.instead, driveName(*other, false).c_str(),
                                     sizeText(roomOn(*offline_, *other)).c_str()),
                             driveIcon(*other), [this] {
                               closeDialog();
                               return downloadTo(downloads_.ask.other);
                             },
                             true));
  } else if (dialog_ == Dialog::RemoveDownload) {
    const auto* d = byId(*offline_, downloads_.ask.id);
    dialog.title(t.removeTitle);
    if (d) {
      const auto size = sizeText(d->size), drive = driveName(d->root, false);
      if (shortened(name, DialogLayout::kLineSize, DialogLayout::kWide - 2 * DialogLayout::kPad, 1)) {
        dialog.line(name, Ink::Strong, 2);
        dialog.line(size + " · " + drive, Ink::Strong, 1);
      } else {
        dialog.line(printed(t.removeWhat, name.c_str(), size.c_str(), drive.c_str()), Ink::Strong, 2);
      }
    }
    dialog.line(remote::isRemote(dialogPath_)
                    ? printed(t.removeWarning, serverName(remote::root(dialogPath_)).c_str())
                    : std::string(t.removeWarningLocal),
                Ink::Warn);
    Button remove = textButton(t.remove, Icon::Trash, [this] {
      closeDialog();
      services_.removeDownload(downloads_.ask.id);
      return MenuCommand{};
    });
    remove.danger = true;
    dialog.button(remove);
  }
}
