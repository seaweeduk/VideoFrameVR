// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_style.h"

#include "menu_list_parts.h"
#include "menu_relay.h"

#include "file_util.h"
#include "location.h"
#include "menu_stash.h"  // stashPrinted
#include "menu_stash_covers.h"
#include "thumbnailer.h"
#include "video_memory.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <numeric>
#include <set>

namespace fs = std::filesystem;

// The file browser: the folder's contents, list and gallery.

void Menu::Impl::showFileBrowser() {
  if (page_ == Page::Main && directory().empty() && sectionHidden(Page::Files))
    return showPage(Page::Sources);
  openFiles(FileKind::Video);
}

// The same folder rows and scrolling, without the video browser's history,
// network places, thumbnails or playback actions.
void Menu::Impl::RelayPages::openImportFolder(Impl& m, const std::string& path) {
  auto& input = *state(m).input;
  input.files.read(path, FileKind::Import, SortMode::NameUp, {}, input.action().extensions);
  m.list_.setPosition(0);
  m.dirty_ = true;
}

void Menu::Impl::RelayPages::layoutImport(Impl& m) {
  const auto& input = *state(m).input;
  const auto& files = input.files;
  const auto& dir = files.directory();
  double right = kContentRight;
  m.headerButton(right, m.text().cancel, [&m] {
    clearInput(m);
    return MenuCommand{};
  });
  m.headerRound(right, Icon::FolderUp, m.text().tipParent, [&m, dir] {
    openImportFolder(m, fs::path(dir).parent_path());
    return MenuCommand{};
  }).disabled = dir == "/";
  std::string types;
  for (const auto& ext : input.action().extensions) types += (types.empty() ? "" : "  ") + ext;
  if (m.anyHidden(files.entries())) m.hiddenItemsButton(right);
  m.contentTitle(input.action().label, dir, right, types);
  m.list_.top = kBrowserToolsY;
  if (!input.action().hint.empty()) {
    m.addLabel(kContentLeft + kit::kSpace, m.list_.top, kListWidth, kFileRowH,
               input.action().hint, kit::kRowSize, true);
    m.list_.top += kFileRowH;
  }
  std::vector<ListItem> items;
  for (const auto& file : files.entries()) {
    if (m.leftOut(file)) continue;
    ListItem row{file.name, false, nullptr};
    row.folder = file.directory;
    row.action = [&m, path = file.path, folder = row.folder, page = input.page, index = input.index] {
      if (!state(m).input || page != m.view_.relaySources) return MenuCommand{};
      if (!folder) return submitSource(m, page, index, path);
      openImportFolder(m, path);
      return MenuCommand{};
    };
    items.push_back(std::move(row));
  }
  m.addList(items, kContentLeft, kFileRowH, static_cast<int>((kListBottom - m.list_.top) / kFileRowH));
  if (items.empty())
    m.addLabel(kContentLeft + kit::kSpace, m.list_.top, kListWidth, kFileRowH,
               files.reading() ? m.text().loading : files.unavailable() ? m.text().folderUnavailable :
               m.text().relay.noImports, kit::kRowSize);
}

void Menu::Impl::openFiles(FileKind kind) {
  refreshPlaces();
  const bool returning = page_ != Page::Main && !directory().empty();
  if (kind != FileKind::Video) stopChoosingStashFolder();  // a subtitle file is chosen instead
  files_.kind = kind;
  // Start where the last session left off, else next to the current video;
  // later reopen where we left off.
  std::string dir = directory();
  std::vector<std::string> fallbacks;
  if (dir.empty()) {
    if (!files_.startDirectory.empty()) fallbacks.push_back(files_.startDirectory);
    if (!view_.currentFile.empty() && !isStream(view_.currentFile))
      fallbacks.push_back(parentFolder(view_.currentFile));
    fallbacks.push_back(std::getenv("HOME") ? std::getenv("HOME") : "/");
    dir = fallbacks.front();
    fallbacks.erase(fallbacks.begin());
  }
  openDirectory(dir, fallbacks);
  showPage(Page::Files);
  if (returning) return;
  // Back from playing: the browser is where it was, with the playing file
  // (maybe a later one, by next) in view.
  if (files_.listing.reading())
    files_.revealPath = view_.currentFile;
  else
    scrollIntoView(view_.currentFile);
}

static constexpr char kPinnedView[] = "pinned:";

void Menu::Impl::setFolderMemory(FolderMemory* folders) {
  folders_ = folders;
  FolderView view;
  if (!folders_ || !folders_->get(kPinnedView, view)) return;
  for (int field : kLibraryFields) {
    const auto& orders = kFieldOrders[field];
    if (view.sort == int(orders.up) || view.sort == int(orders.down))
      libraryPage_.sort = static_cast<SortMode>(view.sort);
  }
}

void Menu::Impl::rememberFolderView() {
  if (folders_ && !directory().empty())
    folders_->set(directory(), {static_cast<int>(files_.sort), gallery_});
}

// Reads the folder and returns to where the browser was in it this session
// (its search and the item in view), else to its top.
void Menu::Impl::openDirectory(const std::string& wanted, const std::vector<std::string>& others) {
  // Not a folder the app lock hides: the next instead, home at last.
  std::string dir = wanted;
  std::vector<std::string> fallbacks = others;
  if (hides(dir) || std::any_of(others.begin(), others.end(), [this](const auto& f) { return hides(f); })) {
    fallbacks.insert(fallbacks.begin(), dir);
    fallbacks.push_back(std::getenv("HOME") ? std::getenv("HOME") : "/");
    for (const Places::Place& p : navigation_.places.places()) fallbacks.push_back(p.path);
    fallbacks.erase(std::remove_if(fallbacks.begin(), fallbacks.end(), [this](const auto& f) { return hides(f); }),
                    fallbacks.end());
    dir = fallbacks.empty() ? std::string() : fallbacks.front();
    if (!fallbacks.empty()) fallbacks.erase(fallbacks.begin());
  }
  if (page_ == Page::Files) saveBrowsing();
  if (dir != directory()) {
    editing_ = false;
    network_.form = {};
    if (stashFolders_.pick == StashFolders::Pick::NotThere)  // another folder: not looked in
      stashFolders_.pick = StashFolders::Pick::Choosing;
  }
  // The folder's own order, if remembered (else as before). List or gallery
  // is one choice for all folders, kept in the settings.
  FolderView view;
  if (folders_ && folders_->get(dir, view) && view.sort >= 0 &&
      view.sort < static_cast<int>(SortMode::kCount)) {
    files_.sort = static_cast<SortMode>(view.sort);
  }
  const bool sameFolder = dir == directory();
  files_.listing.read(dir, files_.kind, files_.sort, fallbacks);
  lookUpRecords();
  arrangeByRecords();
  const auto found = files_.browsing.find(dir);
  files_.returnTo = found != files_.browsing.end() && files_.kind == FileKind::Video ? found->second : Browsing{};
  files_.filter = files_.returnTo.filter;
  files_.revealPath.clear();
  if (!files_.listing.reading()) {
    scrollToItem(files_.returnTo.anchor, files_.returnTo.rowsFromTop, files_.returnTo.index);
  } else if (!sameFolder) {
    list_.offset = 0;  // the place is restored when the folder has been read
    list_.fraction = 0;
  }
  dirty_ = true;
}

// A folder read in the background has arrived: back to the place in it.
void Menu::Impl::folderRead() {
  if (page_ != Page::Files) return;
  scrollToItem(files_.returnTo.anchor, files_.returnTo.rowsFromTop, files_.returnTo.index);
  if (!files_.revealPath.empty()) scrollIntoView(files_.revealPath);
  files_.revealPath.clear();
  dirty_ = true;
}

// Also what makes the library notice moved and changed files in the folder.
void Menu::Impl::lookUpRecords() {
  if (!library_) return;
  files_.records = services_.lookUp(files_.listing.entries());
  files_.recordsGeneration = library_->generation();
}

// Only the rows or cards shown whose record changed (what they show of it:
// rating, plays, last played, length) are redrawn: redrawing the whole list
// hides the highlight and ignores clicks until it's done, and a folder's
// videos found at a new place change one after another.
void Menu::Impl::recordsChanged(const std::vector<VideoRecord>& before) {
  const std::vector<FolderListing::Entry>& entries = files_.listing.entries();
  if (before.size() != files_.records.size() || files_.records.size() != entries.size()) {
    browserChanged(list_.top - 4, list_.bottom + 4);
    return;
  }
  for (size_t i = 0; i < files_.records.size(); ++i) {
    const VideoRecord &a = before[i], &b = files_.records[i];
    if (a.rating == b.rating && a.playCount == b.playCount && a.lastPlayedAt == b.lastPlayedAt &&
        a.durationSeconds == b.durationSeconds)
      continue;
    for (const Button& part : buttons_) {
      if (part.panel != kBrowser || (part.ratingPath != entries[i].path &&
                                     part.thumbPath != entries[i].path))
        continue;
      // The row or card it is on.
      const double x = part.x + part.w / 2, y = part.y + part.h / 2;
      for (const Button& c : buttons_)
        if (c.panel == kBrowser && c.scrolls && x >= c.x && x <= c.x + c.w && y >= c.y &&
            y <= c.y + c.h)
          browserChanged(c.y - 4, c.y + c.h + 4, c.x - 4, c.x + c.w + 4);
    }
  }
}

// By rating, plays or last played, folders first (by name), then the files;
// those without (unrated, never played) after the others either way, and
// ties by name. Only when the folder is read or the order chosen: a rating
// changed meanwhile doesn't move its row away from the pointer.
void Menu::Impl::arrangeByRecords() {
  if (stashCovers_ && fieldOf(files_.sort) == kByName) {  // by what is shown: Stash's titles
    arrangeByTitles();
    return;
  }
  const std::vector<FolderListing::Entry>& entries = files_.listing.entries();
  if (!FolderListing::byLibrary(files_.sort) || files_.kind != FileKind::Video ||
      files_.records.size() != entries.size())
    return;
  const int field = fieldOf(files_.sort);
  const bool down = files_.sort == kFieldOrders[field].down;
  auto key = [&](size_t i) { return recordKey(field, files_.records[i], 0); };
  std::vector<size_t> order(entries.size());
  std::iota(order.begin(), order.end(), 0);
  // The listing comes by name, folders first: a stable sort keeps that for ties.
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    if (entries[a].directory || entries[b].directory)
      return entries[a].directory && !entries[b].directory;
    const double ka = key(a), kb = key(b);
    if ((ka > 0) != (kb > 0)) return ka > 0;
    return down ? ka > kb : ka < kb;
  });
  files_.listing.arrange(order);
  std::vector<VideoRecord> records;
  records.reserve(order.size());
  for (const size_t i : order) records.push_back(files_.records[i]);
  files_.records = std::move(records);
}

void Menu::Impl::refreshDirectory() {
  if (!directory().empty()) openDirectory(directory());
}

// Remembers the folder's search and the item in view, if it is listed.
void Menu::Impl::saveBrowsing() {
  if (!listShowsFolder_ || directory().empty() || files_.kind != FileKind::Video ||
      files_.listing.reading())
    return;
  Browsing& b = files_.browsing[directory()];
  b.filter = files_.filter;
  if (!listAnchor(b.anchor, b.rowsFromTop, &b.index)) b.anchor.clear();
}

int Menu::Impl::folderColumns() const {
  return gallery_ && files_.kind == FileKind::Video ? kGalleryColumns : 1;
}

int Menu::Impl::folderRows() const {
  if (folderColumns() > 1) return editingFilter() ? kEditingGalleryRows : kGalleryRows;
  return editingFilter() ? kEditingFileRows : kFileRows;
}

// A video (or a partial download Previous and Next go through) the folder's
// list shows.
bool Menu::Impl::listedVideo(const FolderListing::Entry& entry) const {
  return !entry.directory && (isVideoFile(entry.path) || isListedPartial(entry.path)) &&
         matchesFilter(entry, files_.filter);
}

std::vector<std::string> Menu::Impl::listedVideos() const {
  std::vector<std::string> paths;
  for (const FolderListing::Entry& entry : files_.listing.entries())
    if (listedVideo(entry)) paths.push_back(entry.path);
  return paths;
}

// The paths the folder's list shows, in order.
std::vector<std::string> Menu::Impl::listedPaths() const {
  std::vector<std::string> paths;
  for (const FolderListing::Entry& entry : files_.listing.entries())
    if (matchesFilter(entry, files_.filter)) paths.push_back(entry.path);
  return paths;
}

// Not those the app lock hides: the button would show nothing, and tell.
bool Menu::Impl::anyHidden(const std::vector<FolderListing::Entry>& entries) const {
  return std::any_of(entries.begin(), entries.end(),
                     [this](const FolderListing::Entry& e) { return e.hidden && !hides(e); });
}

bool Menu::Impl::matchesFilter(const FolderListing::Entry& entry, const std::string& filter) const {
  return !leftOut(entry) &&
         (stashCovers_ ? stashCovers_->matches(entry, filter) : FolderListing::matches(entry, filter));
}

// The item to keep in view: the playing file if it is shown whole, else the
// item last scrolled to if it still is (so switching list and thumbnails
// back and forth stays put), else the first item shown whole; and how many
// rows below the list's top it is.
bool Menu::Impl::listAnchor(std::string& path, double& rowsFromTop, std::optional<int>* index) const {
  if (!listShowsFolder_) return false;
  const std::vector<std::string> paths = listedPaths();
  const int columns = folderColumns();
  const double top = list_.offset + list_.fraction;
  int first = -1, last = -1;
  for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
    const double row = i / columns;
    if (row < top - 1e-6 || row > top + folderRows() - 1 + 1e-6) continue;
    if (first < 0) first = i;
    if (paths[i] == files_.lastAnchor) last = i;
    if (paths[i] == playingFile()) {
      last = i;
      break;
    }
  }
  if (last >= 0) first = last;
  if (first < 0) return false;
  path = paths[first];
  rowsFromTop = first / columns - top;
  if (index) *index = first;
  return true;
}

// Scrolls so the item is that many rows below the list's top (as near as the
// list allows); if it is not listed, the one now at `index` (none: to the
// top).
void Menu::Impl::scrollToItem(const std::string& path, double rowsFromTop, std::optional<int> index) {
  files_.lastAnchor = path;
  const std::vector<std::string> paths = listedPaths();
  const auto found = std::find(paths.begin(), paths.end(), path);
  const int i = found != paths.end() ? static_cast<int>(found - paths.begin())
                : index             ? std::min(*index, static_cast<int>(paths.size()) - 1)
                                    : -1;
  double position = 0;
  if (i >= 0) {
    const int columns = folderColumns();
    const int rows = (static_cast<int>(paths.size()) + columns - 1) / columns;
    const double row = i / columns;
    position = std::clamp(row - rowsFromTop, 0.0, std::max(0.0, rows - folderRows() + 0.0));
  }
  list_.setPosition(position);
}

// Scrolls as little as needed to show the item whole, if it is listed.
void Menu::Impl::scrollIntoView(const std::string& path) {
  const std::vector<std::string> paths = listedPaths();
  const auto found = std::find(paths.begin(), paths.end(), path);
  if (found == paths.end()) return;
  const double row = (found - paths.begin()) / folderColumns();
  const double top = list_.offset + list_.fraction;
  if (row < top)
    scrollToItem(path, 0);
  else if (row > top + folderRows() - 1)
    scrollToItem(path, folderRows() - 1);
}

ListPlace Menu::Impl::listPlace(const std::vector<std::string>& paths, int columns) const {
  ListPlace place;
  const double top = list_.offset + list_.fraction;
  for (int i = 0; i < static_cast<int>(paths.size()); ++i) {
    const double row = i / columns;
    if (row < top - 1e-6 || row > top + list_.rows - 1 + 1e-6) continue;
    const bool playing = paths[i] == playingFile();
    if (place.path.empty() || playing)
      place = {paths[i], i, static_cast<int>(std::count(paths.begin(), paths.begin() + i, paths[i])),
               row - top};
    if (playing) break;
  }
  return place;
}

void Menu::Impl::scrollToPlace(const ListPlace& place, const std::vector<std::string>& paths,
                         int columns) {
  if (place.path.empty()) return;
  // A file listed more than once (two Stash scenes of it): the same one of
  // its rows, else its last; a file no longer listed: the row it was at.
  int i = place.index;
  for (int k = 0, seen = 0; k < static_cast<int>(paths.size()); ++k)
    if (paths[k] == place.path) {
      i = k;
      if (seen++ == place.listing) break;
    }
  const double position = std::max(0.0, i / columns - place.rowsFromTop);
  list_.setPosition(position);
}

// A folder row: opens the folder.
Menu::Impl::ListItem Menu::Impl::folderItem(const std::string& label, const std::string& path) {
  ListItem item{label, false, nullptr};
  item.folder = true;
  item.action = [this, path] {
    openDirectory(path);
    return MenuCommand{};
  };
  return item;
}

// A file row: opens the file (a video or photo, or a subtitle file to load).
Menu::Impl::ListItem Menu::Impl::fileItem(const std::string& label, const std::string& path) {
  ListItem item{label, path == view_.currentFile, nullptr};
  item.action = [this, path] {
    if (files_.kind == FileKind::Video) {
      played_.list.clear();
      played_.folder = parentFolder(path);
      keepFolderOrder();
      if (!isPartialDownload(path) || remote::isRemote(path)) return openVideo(path);
      // The browser may have finished or cancelled it since the folder was read.
      files_.download.start([path] {
        std::error_code ec;
        if (fs::exists(path, ec)) return path;
        const std::string finished = fs::path(path).replace_extension().string();
        return fs::exists(finished, ec) ? finished : std::string();
      });
      return MenuCommand{};
    }
    MenuCommand c;
    c.path = path;
    c.type = MenuCommand::LoadSubtitle;
    showPage(Page::Main);
    return c;
  };
  if (files_.kind == FileKind::Video) item.thumbPath = path;
  return item;
}

void Menu::Impl::keepFolderOrder() {
  if (played_.folder.empty() || files_.kind != FileKind::Video) return;
  std::vector<std::string> names;
  for (const FolderListing::Entry& e : files_.listing.entries()) {
    if (e.directory) continue;
    if (names.empty() && parentFolder(e.path) != played_.folder) return;  // another folder
    names.push_back(e.name);
  }
  if (!names.empty()) showFolderOrder(played_.folder, std::move(names));
}

std::vector<Menu::Impl::ListItem> Menu::Impl::fileItems() {
  const std::vector<FolderListing::Entry>& entries = files_.listing.entries();
  std::vector<size_t> matches;
  for (size_t i = 0; i < entries.size(); ++i)
    if (matchesFilter(entries[i], files_.filter)) matches.push_back(i);
  const int columns = folderColumns(), rows = folderRows();
  list_.rowHeight = columns > 1 ? kGalleryRowH : kFileRowH;
  int first, end;
  clampScroll((static_cast<int>(matches.size()) + columns - 1) / columns, rows, first, end);
  first *= columns;
  end *= columns;
  std::vector<ListItem> items(matches.size());
  const bool rated = files_.kind == FileKind::Video && library_ && library_->available() &&
                     files_.records.size() == entries.size();
  for (size_t n = 0; n < matches.size(); ++n) {
    const size_t i = matches[n];
    const FolderListing::Entry& entry = entries[i];
    // Offscreen entries need only their thumbnail path for prefetching.
    if (static_cast<int>(n) < first || static_cast<int>(n) >= end) {
      if (!entry.directory && files_.kind == FileKind::Video) items[n].thumbPath = entry.path;
      continue;
    }
    if (entry.directory) {
      items[n] = folderItem(entry.name, entry.path);
      continue;
    }
    ListItem item = fileItem(entry.name, entry.path);
    item.size = sizeText(entry.size);
    item.date = dayText(entry.modified);
    if (rated && isVideoFile(entry.path)) {
      // What the library knows of it (files_.records, in memory): no file is read.
      const VideoRecord& r = files_.records[i];
      item.ratingPath = entry.path;
      item.rating = r.rating;
      if (r.playCount > 0) item.plays = stashNumber(r.playCount);
      if (r.durationSeconds > 0) item.length = static_cast<int>(r.durationSeconds);
      // Sorted by when they were played, the date shown is that.
      if (fieldOf(files_.sort) == kByPlayed) item.date = dayText(r.lastPlayedAt);
    }
    items[n] = std::move(item);
  }
  return items;
}

void Menu::Impl::clampScroll(int count, int rows, int& first, int& end) {
  const int maxOffset = std::max(0, count - rows);
  list_.offset = std::clamp(list_.offset, 0, maxOffset);
  if (list_.offset >= maxOffset) list_.fraction = 0;
  first = list_.offset;
  // And those peeking in at the bottom (cut off at list_.bottom), at least one.
  const double shown = list_.rowHeight > 0 ? std::ceil((list_.bottom - list_.top) / list_.rowHeight) : 0;
  end = std::min(count, list_.offset + std::max(rows, static_cast<int>(shown)) + 1);
}

double Menu::Impl::gridCellWidth(double x0, int columns, double gap) const {
  return (list_.right - kScrollbarRoom - x0 - (columns - 1) * gap) / columns;
}

void Menu::Impl::gridRows(int count, int columns, double rowH, int& first, int& end, int rows) {
  list_.rowHeight = rowH;
  list_.rows = rows > 0 ? rows : std::max(1, static_cast<int>((list_.bottom - list_.top) / rowH));
  list_.count = (count + columns - 1) / columns;
  int firstRow, endRow;
  clampScroll(list_.count, list_.rows, firstRow, endRow);
  first = firstRow * columns;
  end = std::min(count, endRow * columns);
}

void Menu::Impl::endOnWholeRow() {
  if (editingFilter())
    list_.bottom = std::min(list_.bottom, list_.top + list_.rows * list_.rowHeight - kRowGap);
}

// Rows from list_.top down; the caller sets list_.top, list_.bottom and list_.right.
void Menu::Impl::addList(const std::vector<ListItem>& items, double x0, double rowH, int rows) {
  list_.rows = rows;
  list_.rowHeight = rowH;
  endOnWholeRow();
  list_.count = static_cast<int>(items.size());
  int first, end;
  clampScroll(list_.count, rows, first, end);
  for (int i = first; i < end; ++i) {
    Button b;
    b.panel = kBrowser;
    b.x = x0;
    b.y = list_.top + (i - list_.offset - list_.fraction) * rowH;
    b.w = list_.right - x0 - kScrollbarRoom;
    b.h = rowH - kRowGap;
    b.radius = kit::kCorner;
    b.label = items[i].label;
    b.selected = items[i].selected;
    b.action = items[i].action;
    b.listRow = true;
    b.scrolls = true;
    setThumbnailOrIcon(b, items[i]);
    b.size = items[i].size;
    b.date = items[i].date;
    b.plays = items[i].plays;
    b.length = lengthText(items[i]);
    b.byline = items[i].byline;
    b.fontSize = kit::kRowSize;
    buttons_.push_back(b);
    if (items[i].trash) {  // round, in the row's right end; the name stops before it
      Button trash = iconButton(Icon::Trash, items[i].trash);
      trash.panel = kBrowser;
      trash.w = trash.h = kRowRoundSize;
      trash.radius = kRowRoundSize / 2;
      trash.x = b.x + b.w - kit::kSpace - trash.w;
      trash.y = b.y + (b.h - trash.h) / 2;
      trash.iconSize = 24;
      trash.bare = true;
      trash.dangerHover = true;
      trash.tooltip = items[i].trashTip.empty() ? text().tipDelete : items[i].trashTip;
      trash.scrolls = true;
      buttons_.back().inner = trash.w + kit::kSpaceTight;
      buttons_.push_back(trash);
    }
    const size_t rowIndex = buttons_.size() - (items[i].trash ? 2 : 1);
    if (!items[i].trash && !items[i].folder && !items[i].thumbPath.empty()) {
      buttons_[rowIndex].offlinePath = items[i].thumbPath;
      if (listColumns_)
        addOfflineButtons(buttons_[rowIndex], listColumns(b.x + b.w, listFit()).status, 0);
    }
    // A name too long for its row shows in full while pointed at; one from
    // Stash with the file's name under it.
    Button& row = buttons_[rowIndex];
    const std::string fileName = stashCovers_ ? describeFromStash(row, items[i].thumbPath) : "";
    const bool cut = shortened(row.label, row.fontSize, rowNameWidth(row, listNameWidth(row)), 0);
    if (cut) row.tooltip = row.label;
    if (!fileName.empty()) row.tooltip = cut ? row.label + "\n" + fileName : fileName;
    // The stars, in their column (over the row, so they take the pointer
    // there); unrated, shown only while the row is pointed at (hoverLook()).
    if (listColumns_ && !items[i].ratingPath.empty()) {
      const double x = listColumns(row.x + row.w, listFit()).rating;
      buttons_.push_back(ratingButton(items[i].ratingPath, items[i].rating, kBrowser, x,
                                      b.y + kRowPictureIn, kRowStarW, b.h - 2 * kRowPictureIn));
      buttons_.back().ratingVideo = items[i].ratingVideo;
      buttons_.back().scrolls = true;
      buttons_.back().iconSize = kRowStarSize;
      buttons_.back().part = PartKind::List;
      buttons_.back().look = static_cast<int>(ListLook::RowStars);
    }
  }
  Button row;
  row.h = rowH - kRowGap;
  double px, py, pw, ph;
  listPicture(row, px, py, pw, ph);
  wantThumbnails(items, first, end, rows, pw);
  addScrollbar();
}

// Cards from list_.top down, `rows` of them on screen; scrolling counts grid rows.
void Menu::Impl::addGallery(const std::vector<ListItem>& items, double x0, int rows) {
  constexpr int columns = kGalleryColumns;
  constexpr double gap = kGalleryGap, rowH = kGalleryRowH;
  const double cardW = gridCellWidth(x0, columns, gap);
  const int count = static_cast<int>(items.size());
  int first, end;
  gridRows(count, columns, rowH, first, end, rows);
  for (int i = first; i < end; ++i) {
    const int cell = i - first;
    Button b;
    b.panel = kBrowser;
    b.x = x0 + (cell % columns) * (cardW + gap);
    b.y = list_.top + (cell / columns - list_.fraction) * rowH;
    b.w = cardW;
    b.h = rowH - gap;
    b.radius = kCardCorner;
    b.label = items[i].label;
    b.selected = items[i].selected;
    b.action = items[i].action;
    b.card = true;
    b.scrolls = true;
    setThumbnailOrIcon(b, items[i]);
    b.detail = stashJoined({lengthText(items[i]), items[i].size, items[i].date});
    b.plays = items[i].plays;
    b.rating = items[i].rating;
    // A name longer than its two lines (one over a byline) shows in full
    // while pointed at; one from Stash with the file's name under it.
    const std::string fileName = stashCovers_ ? describeFromStash(b, items[i].thumbPath) : "";
    b.fileName = fileName.empty();
    const double nameW = b.w - 2 * kit::kSpace - (b.selected ? kPlayMarkW : 0);
    const bool cut = shortened(b.label, kit::kRowSize, nameW, b.byline.empty() ? 2 : 1, b.fileName);
    if (cut) b.tooltip = b.label;
    if (!fileName.empty()) b.tooltip = cut ? b.label + "\n" + fileName : fileName;
    if (!items[i].folder && !items[i].thumbPath.empty()) b.offlinePath = items[i].thumbPath;
    buttons_.push_back(b);
    if (!items[i].trash && !b.offlinePath.empty())
      addOfflineButtons(b, 0, b.y + b.h - kit::kSpace - kCardLine);
    if (items[i].trash) {  // small, in the card's upper right corner
      Button trash;
      trash.panel = kBrowser;
      trash.x = b.x + b.w - 66;
      trash.y = b.y + 12;
      trash.w = trash.h = 54;
      trash.radius = 27;
      trash.icon = Icon::Trash;
      trash.dangerHover = true;
      trash.action = items[i].trash;
      trash.tooltip = text().tipDelete;
      trash.scrolls = true;
      buttons_.push_back(trash);
    }
    if (!items[i].ratingPath.empty()) {  // the stars over the thumbnail's lower left corner
      Button stars = cardRating(items[i].ratingPath, items[i].rating, b);
      stars.scrolls = true;
      stars.ratingVideo = items[i].ratingVideo;
      buttons_.push_back(stars);
    }
  }
  wantThumbnails(items, first, end, list_.rows * columns, cardW - 2 * kCardIn);
  addScrollbar();
}

// The list's scroll bar, if it scrolls: clicking or dragging along it
// scrolls there. A target wider than its track, centred on it.
void Menu::Impl::addScrollbar() {
  if (list_.count <= list_.rows) return;
  Button bar;
  bar.panel = kBrowser;
  bar.x = list_.right - kScrollbarW / 2 - (kScrollbarRoom - kit::kSpace - kScrollTrackW / 2);
  bar.y = list_.top;
  bar.w = kScrollbarW;
  bar.h = list_.bottom - list_.top;
  bar.radius = kScrollTrackW / 2;
  bar.bare = true;
  bar.part = PartKind::Scrollbar;
  bar.action = [] { return MenuCommand{}; };  // handled in click()/drag()
  buttons_.push_back(bar);
}

Menu::Impl::ScrollExtent Menu::Impl::scrollExtent(const Button* bar) const {
  if (dialog_ == Dialog::WhatsNew && (!bar || bar->popup)) {
    const double height = whatsNew_.notes ? whatsNew_.notes->height : 0;
    return {whatsNew_.scroll, height - whatsNew_.max, height};
  }
  if (groupedPage()) {
    const double shown = list_.bottom - list_.top;
    return {pageScroll_, shown, shown + pageScrollMax_};
  }
  return {list_.offset + list_.fraction, static_cast<double>(list_.rows),
          static_cast<double>(list_.count)};
}

void Menu::Impl::scrollToPointer(const Button& bar) {
  const ScrollExtent e = scrollExtent(&bar);
  const double thumb = std::max(kScrollThumbMin, bar.h * e.shown / std::max(1.0, e.total));
  const double fraction = std::clamp((pointerY_ - bar.y - thumb / 2) / (bar.h - thumb), 0.0, 1.0);
  const double position = fraction * std::max(0.0, e.total - e.shown);
  if (dialog_ == Dialog::WhatsNew && bar.popup) {
    whatsNew_.remainder = 0;  // an absolute position, not another stick/drag increment
    scrollWhatsNew(position - whatsNew_.scroll);
    return;
  }
  if (groupedPage()) {
    if (std::abs(position - pageScroll_) > 0.01) {
      pageScroll_ = position;
      scrolledAt_ = steadySeconds();
      browserChanged(list_.top - 4, list_.bottom + 4);
    }
    return;
  }
  // By whole texture pixels, as scroll().
  const double perRow = list_.rowHeight * menu_geometry::kRasterScale;
  const double now = list_.offset + list_.fraction;
  setListPosition(std::clamp(now + std::round((position - now) * perRow) / perRow, 0.0,
                             std::max(0.0, e.total - e.shown)));
}

// A folder's icon; a video's thumbnail, or with thumbnails off its icon
// (and its Stash cover, if it has one: covers read no files).
void Menu::Impl::setThumbnailOrIcon(Button& b, const ListItem& item) const {
  if (item.folder) {
    b.icon = Icon::Folder;
  } else if (!view_.thumbnails && !item.thumbPath.empty()) {
    b.icon = Icon::Video;
    if (stashCoversShown()) b.thumbPath = item.thumbPath;
  } else {
    b.thumbPath = item.thumbPath;
  }
}

void Menu::Impl::setThumbnailer(Thumbnailer* thumbnailer) {
  thumbnailer_ = thumbnailer;
  // Pasted pixel for pixel (drawThumbnail()).
  constexpr float scale = menu_geometry::kRasterScale;
  thumbnailer->setSizes(static_cast<int>(std::ceil(kCardPictureW * scale)),
                        static_cast<int>(std::ceil(kRowPictureW * scale)));
}

void Menu::Impl::wantThumbnails(const std::vector<ListItem>& items, int first, int end, int page,
                          double pictureW) {
  if (!thumbnailer_ || (page_ != Page::Files && page_ != Page::Library && page_ != Page::Offline))
    return;
  if (!view_.thumbnails && !stashCovers_) {  // none read from the files; what was waiting is dropped
    thumbnailer_->want({}, 0);
    return;
  }
  // Most urgent first: on screen, the next pages, the end and the start of
  // the folder (for the jump buttons), a little above. Bounded, so a huge
  // folder doesn't keep the decoder busy for minutes or fill the memory.
  const int count = static_cast<int>(items.size());
  std::vector<std::string> wanted;
  std::set<int> taken;
  auto add = [&](int i) {
    if (i >= 0 && i < count && !items[i].thumbPath.empty() && taken.insert(i).second)
      wanted.push_back(items[i].thumbPath);
  };
  for (int i = first; i < end; ++i) add(i);
  const size_t shown = wanted.size();
  for (int i = end; i < end + std::max(30, page * 3); ++i) add(i);
  for (int i = count - page * 2; i < count; ++i) add(i);
  for (int i = 0; i < page * 2; ++i) add(i);
  for (int i = first - 1; i >= first - page * 2; --i) add(i);
  if (wantedAlready(wanted, shown, pictureW)) return;
  const int width = static_cast<int>(std::ceil(pictureW * menu_geometry::kRasterScale));
  if (!stashCovers_) {
    thumbnailer_->want(wanted, width);
    return;
  }
  // Stash's covers in the same order; frames only of the videos without one.
  wantStashImages(wanted, shown, pictureW);
  std::vector<std::string> frames;
  if (view_.thumbnails)
    for (const std::string& path : wanted)
      if (!stashCovers_->coverComing(path)) frames.push_back(path);
  thumbnailer_->want(frames, width);
}

bool Menu::Impl::wantedAlready(const std::vector<std::string>& wanted, size_t shown, double pictureW) {
  // While a list scrolls, what comes into view was asked for a moment ago
  // with the next pages: the order is brought up to date a few times a
  // second. The same is asked again now and then all the same: covers that
  // failed meanwhile leave their videos to the frame thumbnails.
  const double now = steadySeconds();
  if (!(stashCovers_ && stashCovers_->wantsFirst()) && wanted_.pictureW == pictureW &&
      wanted_.thumbnails == view_.thumbnails && wanted_.covers == stashCoversShown()) {
    const auto asked = [&](const std::string& path) {
      return std::find(wanted_.paths.begin(), wanted_.paths.end(), path) != wanted_.paths.end();
    };
    if (now - wanted_.at < 0.5 && wanted_.shown == shown && wanted_.paths == wanted) return true;
    if (now - wanted_.at < 0.15 && std::all_of(wanted.begin(), wanted.begin() + shown, asked))
      return true;
  }
  wanted_ = {wanted, shown, pictureW, now, view_.thumbnails, stashCoversShown()};
  return false;
}

// The tools row (the kit's): the view well (list, thumbnails), "Sort by"
// with the order's field (its list opens under it) and direction, the
// library's Show choices, the folder's (or the library's) search, then to
// the top and to the end; clusters kColumnGap apart.
void Menu::Impl::layoutFileTools(size_t found) {
  const Strings& t = text();
  const double y = kBrowserToolsY + toolsShift();
  const bool library = page_ == Page::Library, videos = library || files_.kind == FileKind::Video;
  const SortMode mode = library ? libraryPage_.sort : files_.sort;
  double x = kContentLeft;
  if (videos) {
    // List or thumbnails: pieces in a well, the chosen one raised. The item
    // at the top (or the playing one) stays in view.
    auto view = [&](bool gallery, Icon icon, const char* tip) {
      ToolPiece p;
      p.icon = icon;
      p.tooltip = tip;
      p.chosen = gallery_ == gallery;
      p.action = [this, gallery] {
        if (gallery_ == gallery) return MenuCommand{};
        std::string anchor;
        double rows = 0;
        const bool anchored = listAnchor(anchor, rows);
        gallery_ = gallery;
        if (anchored) scrollToItem(anchor, 0);
        return MenuCommand{};
      };
      return p;
    };
    x = toolsWell(x, y, {view(false, Icon::List, t.tipList), view(true, Icon::Grid, t.tipGallery)}) +
        kColumnGap;
  }
  if (videos) {
    // "Sort by  Name ⌄  ↑": the field (its list of fields opens below it)
    // and the direction (choosing it turns it around); they apply at once.
    const int field = fieldOf(mode);
    std::vector<int> fields(std::begin(kFolderFields), std::end(kFolderFields));
    if (library) fields.assign(std::begin(kLibraryFields), std::end(kLibraryFields));
    std::vector<SortField> choices;
    int chosen = 0;
    for (const int f : fields) {
      if (f == field) chosen = static_cast<int>(choices.size());
      choices.push_back({t.sortFields[f], [this, f] {
                           sortByField(f);
                           return MenuCommand{};
                         }});
    }
    const FieldOrders& orders = kFieldOrders[field];
    const bool up = mode == orders.up;
    const SortMode turned = up ? orders.down : orders.up;
    x = toolsSort(x, y, choices, chosen, up, t.sortModes[static_cast<int>(mode)], [this, turned] {
      sortBy(turned);
      return MenuCommand{};
    });
    if (library) layoutLibraryShow(x);
  }

  // To the top / end, at the right end: greyed where there is nowhere to go.
  const double right = toolsJumps(
      y,
      [this] {
        list_.offset = 0;
        list_.fraction = 0;
        return MenuCommand{};
      },
      [this] {
        list_.offset = 1 << 30;  // clamped to the last page by the layout
        return MenuCommand{};
      });

  // The search: what it finds is listed as you type. The field opens the
  // keyboard; Clear (in its right end) empties it.
  std::string count;
  if (page_ == Page::Files && !filterText().empty()) {  // how many it finds, before Clear
    const auto& entries = files_.listing.entries();
    const auto out = std::count_if(entries.begin(), entries.end(), [this](const auto& e) { return leftOut(e); });
    count = stashPrinted(t.matches, stashNumber(static_cast<long>(found)),
                         stashNumber(static_cast<long>(entries.size() - out)));
  }
  toolsSearch(
      x, y, right, filterText(), library ? t.tipSearchLibrary : t.tipSearchFolder, editingFilter(),
      [this] {
        editing_ = true;
        return MenuCommand{};
      },
      [this] {
        setFilter("");
        return MenuCommand{};
      },
      count);
}

// The list's column headings: Name, Rating, Plays, Length, Size and Date
// modified (in the library: Date added; Last played while sorted by it), in
// line with the rows' columns. The one it is sorted by is in the accent with
// its direction; choosing it again turns the direction around, choosing
// another keeps the direction. Length doesn't sort.
void Menu::Impl::layoutListHeader(double x0, double rowW) {
  const Strings& t = text();
  const ListFit& fit = listFit();
  const ListColumns c = listColumns(x0 + rowW, fit);
  const bool library = page_ == Page::Library;
  const SortMode mode = library ? libraryPage_.sort : files_.sort;
  const int sorted = fieldOf(mode);
  const double y = kListHeaderY + toolsShift();
  auto heading = [&](int field, double x, double w, bool rightAligned) {
    const bool on = field == sorted;
    listHeading(t.sortFields[field], x, w, rightAligned, y, on, mode == kFieldOrders[field].up,
                on ? t.sortModes[static_cast<int>(mode)] : t.tipSortColumn, [this, field] {
                  sortByField(field);
                  return MenuCommand{};
                });
  };
  Button row;
  row.h = kFileRowH - kRowGap;
  heading(kByName, x0 + kRowPictureIn + listThumbW(row) + kRowNameGap, 400, false);
  if (offline_) {  // the status column's: the Offline place
    Button& place = addRound(Icon::Download, t.offline.nav,
                             [this] {
                               showOffline();
                               return MenuCommand{};
                             },
                             c.status, y, kListHeaderH);
    place.panel = kBrowser;
    place.bare = true;
    place.iconSize = 22;
  }
  heading(kByRating, c.rating + 2, kRatingColumnW, false);
  heading(kByPlays, c.plays, kPlaysColumnW, true);
  listHeading(t.lengthColumn, c.length, fit.length, true, y, false, false, "", nullptr);
  heading(kBySize, c.size, fit.size, true);
  heading(sorted == kByPlayed ? kByPlayed : library ? kByAdded : kByDate, c.date, fit.date,
          false);
}

// Sorts the folder at once, keeping the search and the item in view; or the
// library view, from its top.
void Menu::Impl::sortBy(SortMode mode) {
  const bool library = page_ == Page::Library;
  if (library) {
    libraryPage_.sort = mode;
    if (folders_) folders_->set(kPinnedView, {static_cast<int>(mode)});
    sortLibrary();
    list_.offset = 0;
    list_.fraction = 0;
    dirty_ = true;
    return;
  }
  files_.sort = mode;
  rememberFolderView();
  openDirectory(directory());  // reads dates or sizes if needed
}

void Menu::Impl::sortByField(int field) {
  const bool library = page_ == Page::Library;
  const SortMode mode = library ? libraryPage_.sort : files_.sort;
  const FieldOrders& orders = kFieldOrders[field];
  const int current = fieldOf(mode);
  bool descending = mode == kFieldOrders[current].down;
  if (field == current) descending = !descending;
  sortBy(descending ? orders.down : orders.up);
}

// The browser's page for the folder (the kit's content page): up, where
// it is and Pin; list or thumbnails, the order and the search; then the
// list with its column headings, or four columns of cards.
void Menu::Impl::layoutFilesPage() {
  const Strings& t = text();
  const double listX = kContentLeft;
  list_.left = kContentLeft;
  list_.right = kContentRight + kListRightPad;
  listShowsFolder_ = true;
  listColumns_ = false;

  Button& up = addRound(Icon::FolderUp, t.tipParent,
                        [this] {
                          const std::string parent = parentFolder(directory());
                          if (!parent.empty())
                            openDirectory(parent);
                          else if (remote::isRemote(directory()))
                            showNetwork();
                          return MenuCommand{};
                        },
                        kContentLeft, kBrowserRowY, kBrowserRowH);
  up.panel = kBrowser;
  up.bare = true;
  up.iconSize = 30;
  const bool picking = stashFolders_.pick != StashFolders::Pick::Off;
  // Shuffle play, beside Pin.
  double right = kContentRight - kBrowserRowH - kit::kSpaceTight;
  const std::vector<FolderListing::Entry>& entries = files_.listing.entries();
  if (!picking && files_.kind == FileKind::Video &&
      std::any_of(entries.begin(), entries.end(),
                  [this](const FolderListing::Entry& e) { return listedVideo(e); }))
    headerRound(right, Icon::Shuffle, t.tipShuffleVideos, [this] { return openShuffled(listedVideos()); });
  if (picking) right = layoutStashFolderChoice();
  if (anyHidden(entries)) hiddenItemsButton(right);
  // Where it is (drawFilesHeading()): pointing shows all of it.
  const double whereRight = right + kit::kSpaceTight - kColumnGap;
  Button where;
  where.panel = kBrowser;
  where.x = kContentLeft + kBrowserRowH + kit::kSpaceTight;
  where.y = kBrowserRowY;
  where.w = whereRight - where.x;
  files_.headingRight = whereRight;
  where.h = kBrowserRowH;
  where.bare = true;
  where.label = " ";  // drawn by drawFilesHeading()
  where.tooltip = shownLocation(directory());
  where.action = [] { return MenuCommand{}; };
  buttons_.push_back(where);

  const bool pinned = navigation_.places.pinned(directory());
  if (!picking && (pinned || Places::pinnable(directory()))) {
    Button& pin = addRound(Icon::Pin, pinned ? t.unpinFolder : t.pinFolder,
                           [this] {
                             navigation_.places.togglePin(directory());
                             refreshPlaces();
                             return MenuCommand{};
                           },
                           kContentRight - kBrowserRowH, kBrowserRowY, kBrowserRowH);
    pin.panel = kBrowser;
    pin.bare = !pinned;
    pin.latched = pinned;
    pin.iconSize = 28;
    pin.disabled = !navigation_.places.ready() || directory().find('\n') != std::string::npos;
  }

  if (network_.form.kind != SmbForm::Kind::None) {
    list_.count = 0;
    layoutSmbForm();
    return;
  }
  // While typing, the keyboard takes the bottom of the page.
  const bool editing = editingFilter();
  list_.bottom = editing ? kKeyboardY - 16 : kListBottom;
  const bool gallery = gallery_ && files_.kind == FileKind::Video;
  list_.top = gallery ? kGridTop : kListTop;
  const std::vector<ListItem> items = fileItems();
  if (gallery) {
    addGallery(items, listX, editing ? kEditingGalleryRows : kGalleryRows);
  } else {
    listColumns_ = true;
    addList(items, listX, kFileRowH, editing ? kEditingFileRows : kFileRows);
    if (list_.count > 0) layoutListHeader(listX, list_.right - listX - kScrollbarRoom);
  }
  if (editing) layoutKeyboard();
  layoutFileTools(items.size());
}

// The parts of the folder's path from the nearest place shown in the
// navigation (its name first), else of its whole location.
std::vector<std::string> Menu::Impl::locationParts(const std::string& dir) const {
  std::vector<std::string> parts;
  const Places::Place* nearest = nullptr;
  for (const Places::Place& p : navigation_.places.places()) {
    if (p.hidden || !p.available || p.path.empty()) continue;
    const bool within = dir == p.path || (dir.size() > p.path.size() && dir.rfind(p.path, 0) == 0 &&
                                          (p.path.back() == '/' || dir[p.path.size()] == '/'));
    if (within && (!nearest || p.path.size() > nearest->path.size())) nearest = &p;
  }
  std::string rest = dir;
  if (nearest && !remote::isRemote(dir)) {
    parts.push_back(nearest->label);
    rest = dir.substr(nearest->path.size());
  } else {
    rest = shownLocation(dir);
    if (!rest.empty() && rest[0] == '/') parts.push_back("/");
  }
  for (size_t from = 0; from <= rest.size();) {
    const size_t to = std::min(rest.find('/', from), rest.size());
    if (to > from) parts.push_back(rest.substr(from, to - from));
    from = to + 1;
  }
  if (parts.size() > 1 && parts[0] == "/") parts.erase(parts.begin());
  return parts;
}

std::string Menu::Impl::shownPlace(const std::string& dir) const {
  if (remote::isRemote(dir)) return shownLocation(dir);
  std::string joined;
  for (const std::string& part : locationParts(dir)) joined += (joined.empty() ? "" : "/") + part;
  // In no place of the navigation: its path as it is.
  return joined.empty() || dir.rfind("/" + joined, 0) == 0 ? dir : joined;
}

// Where the folder is: its path's parts from the nearest place, dim and
// apart, the folder's own name large (as a page's title); leading parts
// give way to "…" when they don't fit.
void Menu::Impl::drawFilesHeading(cairo_t* cr) {
  const Strings& t = text();
  const Palette& pal = palette();
  double x = kContentLeft + kBrowserRowH + kit::kSpaceTight + kit::kSpace;
  const double right = files_.headingRight - kit::kSpace;
  std::string before;
  if (files_.kind == FileKind::Subtitle) before = std::string(t.chooseSubtitleFile) + ":";
  if (stashFolders_.pick != StashFolders::Pick::Off) {
    const StashFoldersStrings& s = t.stashFolders;
    before = stashFolders_.pick == StashFolders::Pick::NotThere ? s.notInFolder : s.pickTitle;
  }
  if (!before.empty()) {  // what the folder is chosen for, first
    const double w = std::min(textWidth(before, kit::kRowSize, false) + 2, (right - x) / 2);
    drawText(cr, before, x, kBrowserRowY, w, kBrowserRowH, kit::kRowSize, false, false, pal.text.r,
             pal.text.g, pal.text.b);
    x += w + 24;
  }
  std::vector<std::string> parts = locationParts(directory());
  if (parts.empty()) return;
  constexpr int crumbSize = kit::kRowSize, hereSize = kit::kTitleSize;
  constexpr double gap = 10;
  const double sepW = textWidth("/", crumbSize, false);
  const std::string here = parts.back();
  parts.pop_back();
  const double hereW = textWidth(here, hereSize, true);
  auto crumbsWidth = [&](size_t from) {
    double w = 0;
    for (size_t i = from; i < parts.size(); ++i) w += textWidth(parts[i], crumbSize, false) + 2 * gap + sepW;
    return w;
  };
  // Leading parts as "…" while the rest doesn't fit beside the folder's name.
  size_t from = 0;
  const double ellipsisW = textWidth("…", crumbSize, false) + 2 * gap + sepW;
  while (from < parts.size() && x + crumbsWidth(from) + (from ? ellipsisW : 0) + hereW > right) ++from;
  const Rgba& dim = pal.textDim;
  const Rgba& faint = pal.faint;
  auto crumb = [&](const std::string& part) {
    const double w = textWidth(part, crumbSize, false);
    drawText(cr, part, x, kBrowserRowY, w + 2, kBrowserRowH, crumbSize, false, false, dim.r, dim.g, dim.b);
    x += w + gap;
    drawText(cr, "/", x, kBrowserRowY, sepW + 2, kBrowserRowH, crumbSize, false, false, faint.r, faint.g,
             faint.b);
    x += sepW + gap;
  };
  if (from > 0) crumb("…");
  for (size_t i = from; i < parts.size(); ++i) crumb(parts[i]);
  drawText(cr, here, x, kBrowserRowY, std::max(0.0, right - x), kBrowserRowH, hereSize, true, false,
           pal.text.r, pal.text.g, pal.text.b);
}

// Over everything: what an empty list means (drawEmptyPage()).
void Menu::Impl::drawListStates(cairo_t* cr) {
  if (network_.form.kind != SmbForm::Kind::None) {
    drawSmbForm(cr);
    return;
  }
  Icon icon = Icon::Folder;
  std::string heading, hint;
  listState(icon, heading, hint);
  if (!heading.empty()) drawEmptyPage(cr, icon, heading, hint);
}

void Menu::Impl::listState(Icon& icon, std::string& heading, std::string& hint) const {
  const Strings& t = text();
  if (const char* network = networkState()) {
    icon = Icon::Globe;
    heading = network;
    if (!network_.discovery.scanning()) hint = t.network.noneHint;
  } else if (page_ == Page::Files && files_.listing.reading() && files_.listing.entries().empty()) {
    heading = t.readingFolder;
  } else if (page_ == Page::Files && files_.listing.status() == remote::Status::Offline) {
    heading = t.network.offline;
  } else if (page_ == Page::Files && files_.listing.unavailable()) {
    heading = t.folderUnavailable;
  } else if (page_ == Page::Files && list_.count == 0 && files_.filter.empty()) {
    heading = files_.kind == FileKind::Video ? t.noVideos : t.noSubtitleFiles;
  } else if (page_ == Page::Files && list_.count == 0) {
    icon = Icon::Search;
    heading = stashPrinted(t.noMatches, files_.filter);
  } else if (page_ == Page::Library && !libraryPinHelp() && list_.count == 0) {
    icon = Icon::Library;
    if (!libraryPage_.filter.empty()) {
      icon = Icon::Search;
      heading = stashPrinted(t.libraryNoMatches, libraryPage_.filter);
    } else if (libraryPage_.show != 0 && libraryPage_.counts[0] > 0) {  // Show leaves none of them
      heading = t.libraryShowsNone;
    } else {
      heading = t.libraryEmpty;
      if (stashCatalog()) hint = t.libraryEmptyStash;
    }
  } else if (page_ == Page::Offline && offline_ && downloads().empty()) {
    icon = Icon::Download;
    heading = t.offline.empty;
    hint = stash_ ? t.offline.emptyHint : t.offline.emptyHintNoStash;
    if (!view_.movieTv->services.empty())
      hint += " " + stashPrinted(t.offline.movieTvHint, movieTvServiceNames(*view_.movieTv));
  }
}

// A list's scroll bar: a sunk track, and the shown part raised on it (in
// the accent while dragged).
void Menu::Impl::drawScrollbar(cairo_t* cr, const Button& bar) const {
  double x = 0, w = 0, y = 0, h = 0;
  scrollbarTrack(bar, x, w);
  drawFinish(cr, Finish::Sunk, x, bar.y, w, bar.h, w / 2);
  scrollbarThumb(bar, y, h);
  if (holding<ScrollbarPress>()) {
    roundedRect(cr, x, y, w, h, w / 2);
    setColor(cr, palette().accent);
    cairo_fill(cr);
    return;
  }
  cairo_pattern_t* fill = cairo_pattern_create_linear(0, y, 0, y + h);
  cairo_pattern_add_color_stop_rgba(fill, 0, 1, 1, 1, 0.34);
  cairo_pattern_add_color_stop_rgba(fill, 1, 1, 1, 1, 0.22);
  roundedRect(cr, x, y, w, h, w / 2);
  cairo_set_source(cr, fill);
  cairo_fill(cr);
  cairo_pattern_destroy(fill);
}

// The shown part's rows on the bar: at least kScrollThumbMin long.
void Menu::Impl::scrollbarThumb(const Button& bar, double& y, double& h) const {
  const ScrollExtent e = scrollExtent(&bar);
  h = std::max(kScrollThumbMin, bar.h * e.shown / std::max(1.0, e.total));
  const double range = e.total - e.shown;
  y = bar.y + (bar.h - h) * (range > 0 ? std::clamp(e.position / range, 0.0, 1.0) : 0.0);
}
