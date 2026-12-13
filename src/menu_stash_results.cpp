#include "menu_style.h"

#include "menu_list_parts.h"
#include "menu_stash.h"
#include "menu_stash_covers.h"
#include "menu_stash_scenes.h"
#include "stash.h"
#include "thumbnailer.h"

#include <algorithm>
#include <set>

// The Scenes page's results (menu_stash_scenes.cpp): the scenes as a grid
// of cards or a list of rows, their pictures asked for as they show; and a
// scene's card and lines, which Home and a scene's page use too.

using namespace scenes_page;

// As the file browser's: Stash's covers, and frames of the files without one;
// first a page's own pictures (StashCovers::wantFirst()).
void StashPages::wantThumbnails(Impl& m, int first, int end, int page, double pictureW) {
  if (!m.thumbnailer_ || (!m.view_.thumbnails && !m.stashCoversShown())) {
    if (m.thumbnailer_) m.thumbnailer_->want({}, 0);
    std::vector<StashImages::Request> pictures = m.stashCovers_->takeFirst();
    if (!pictures.empty()) m.stash_->images().want(pictures);
    return;
  }
  const StashCatalog* c = catalog(m);
  const std::vector<int>& scenes = state(m).result.scenes;
  const int count = static_cast<int>(scenes.size());
  std::vector<std::string> wanted;
  std::set<int> taken;
  auto add = [&](int i) {
    if (c && i >= 0 && i < count && taken.insert(i).second)
      wanted.push_back(stashSceneLocation(c->scenes()[scenes[i]], m.offline_));
  };
  for (int i = first; i < end; ++i) add(i);
  const size_t shown = wanted.size();
  for (int i = end; i < end + std::max(30, page * 3); ++i) add(i);
  for (int i = count - page * 2; i < count; ++i) add(i);
  for (int i = 0; i < page * 2; ++i) add(i);
  for (int i = first - 1; i >= first - page * 2; --i) add(i);
  if (m.wantedAlready(wanted, shown, pictureW)) return;
  m.wantStashImages(wanted, shown, pictureW);
  std::vector<std::string> frames;
  if (m.view_.thumbnails)
    for (const std::string& path : wanted)
      if (!m.stashCovers_->coverComing(path)) frames.push_back(path);
  m.thumbnailer_->want(frames, stashPixels(pictureW));
}

StashPages::Button StashPages::sceneCard(const Impl& m, const StashCatalog& c, const StashScene& s,
                                         int plays, float rating, double x, double y, double w) {
  Button b;
  b.panel = kBrowser;
  b.x = x;
  b.y = y;
  b.w = w;
  b.h = cardHeight(w);
  b.radius = kCardCorner;
  b.card = true;
  b.label = title(m, s);
  b.byline = performers(m, s);
  // The studio's mark on the picture names it.
  b.detail = stashJoined({s.studio >= 0 && !m.stashCoversShown() ? c.studios()[s.studio].name : "",
                          s.date, s.duration > 0 ? formatTime(s.duration) : ""});
  const std::string location = stashSceneLocation(s, m.offline_);
  b.selected = location == m.view_.currentFile;
  ListItem item{};
  item.thumbPath = location;
  m.setThumbnailOrIcon(b, item);
  b.offlinePath = location;
  if (plays > 0) b.plays = stashNumber(plays);
  b.rating = rating;
  // A title longer than its line shows in full while pointed at.
  const double nameW = w - 2 * kit::kSpace - (b.selected ? kPlayMarkW : 0);
  if (m.shortened(b.label, kit::kRowSize, nameW, b.byline.empty() ? 2 : 1)) b.tooltip = b.label;
  return b;
}

double StashPages::cardHeight(double w) {
  return kCardIn + std::round((w - 2 * kCardIn) * 9 / 16) + kCardNameGap + 3 * kCardLine + kit::kSpace;
}

void StashPages::addSceneCard(Impl& m, const Button& card, const StashScene& s) {
  m.buttons_.push_back(card);
  m.addOfflineButtons(card, 0, card.y + card.h - kit::kSpace - kCardLine);
  m.buttons_.push_back(m.cardBadge(card, badge(s)));
  Button stars = m.cardRating(card.offlinePath, card.rating, card);
  stars.scrolls = card.scrolls;
  stars.side = card.side;
  m.buttons_.push_back(stars);
}

// Cards from `top` down, as the File explorer's: three columns beside the
// rail, four without it (fewer beside a performer's profile).
void StashPages::layoutGrid(Impl& m, double x0, double top) {
  StashMenu& st = state(m);
  const StashCatalog& c = *catalog(m);
  const int columns = gridColumns(x0, m.list_.right);
  const double cardW = m.gridCellWidth(x0, columns, kTileGap);
  const double rowH = cardHeight(cardW) + kTileGap;
  const std::vector<int>& scenes = st.result.scenes;
  const int count = static_cast<int>(scenes.size());
  m.list_.top = top;
  int first, end;
  m.gridRows(count, columns, rowH, first, end);
  const bool history = st.history.size() == c.scenes().size();
  for (int i = first; i < end; ++i) {
    const int cell = i - first, index = scenes[i];
    const StashScene& s = c.scenes()[index];
    Button b = sceneCard(m, c, s, history ? st.history[index].plays : 0,
                         history ? st.history[index].rating : 0,
                         x0 + (cell % columns) * (cardW + kTileGap),
                         top + (cell / columns - m.list_.fraction) * rowH, cardW);
    b.scrolls = true;
    b.action = [&m, path = b.offlinePath] { return open(m, path, false); };
    addSceneCard(m, b, s);
  }
  wantThumbnails(m, first, end, m.list_.rows * columns, cardW - 2 * kCardIn);
  m.addScrollbar();
}

// Rating, plays, release date and length; further apart where their
// headings need it (sceneApart()).
StashPages::SceneColumns StashPages::sceneColumns(const Impl& m, double x1) {
  const std::array<double, 3>& apart = sceneApart(m);
  SceneColumns c;
  c.length = x1 - kit::kSpace - kLengthColumnW;
  c.released = c.length - kColumnGap - apart[2] - kReleasedColumnW;
  c.plays = c.released - kColumnGap - apart[1] - kPlaysColumnW;
  c.rating = c.plays - kColumnGap - apart[0] - kRatingColumnW;
  c.status = c.rating - kStatusGap - kStatusColumnW;
  return c;
}

// Rating's and the release date's headings start at their columns, Plays'
// and Length's end at theirs (layoutList()); measured once a language.
const std::array<double, 3>& StashPages::sceneApart(const Impl& m) {
  auto& a = m.stashMenu_->sceneApart;
  if (a.strings == &strings()) return a.apart;
  const StashStrings& t = strings().stash;
  a.strings = &strings();
  a.apart = {};
  const SceneColumns c = sceneColumns(m, 0);
  a.apart = {m.headingsApart(t.columns[1], c.rating + 2, false, t.columns[2],
                             c.plays + kPlaysColumnW, true),
             m.headingsApart(t.columns[2], c.plays + kPlaysColumnW, true, t.columns[3], c.released,
                             false),
             m.headingsApart(t.columns[3], c.released, false, t.columns[4], c.length + kLengthColumnW,
                             true)};
  return a.apart;
}

// The column headings (sorting by theirs), then the rows: the File
// explorer's, their names up to the columns, which are drawn over them.
void StashPages::layoutList(Impl& m, double x0, double top) {
  StashMenu& st = state(m);
  const StashStrings& t = strings().stash;
  const StashCatalog& c = *catalog(m);
  const double rowW = m.list_.right - x0 - kScrollbarRoom;
  const SceneColumns cols = sceneColumns(m, x0 + rowW);
  auto heading = [&](int column, double x, double w, bool rightAligned, int sort) {
    const bool on = sort >= 0 && static_cast<int>(st.list.sort) == sort;
    std::function<MenuCommand()> by;
    if (sort >= 0)
      by = [&m, sort] {
        StashMenu& s = state(m);
        const StashSort sorted = static_cast<StashSort>(sort);
        if (s.list.sort == sorted)
          s.list.descending = !s.list.descending;
        else
          s.list.descending = sorted != StashSort::Title;
        s.list.sort = sorted;
        s.stale = true;
        m.list_.offset = 0;
        m.list_.fraction = 0;
        return MenuCommand{};
      };
    m.listHeading(t.columns[column], x, w, rightAligned, top, on, !st.list.descending,
                  sort >= 0 ? strings().tipSortColumn : "", std::move(by));
  };
  Button probe;
  probe.x = x0;
  probe.h = kFileRowH - kRowGap;
  double px, py, pw, ph;
  m.listPicture(probe, px, py, pw, ph);
  const std::vector<int>& scenes = st.result.scenes;
  if (!scenes.empty()) {  // none over an empty list
    heading(0, px + pw + kRowNameGap, 400, false, static_cast<int>(StashSort::Title));
    if (m.offline_) {  // the status column's: the Offline place
      Button& place = m.addRound(Menu::Impl::Icon::Download, strings().offline.nav,
                                 [&m] {
                                   m.showOffline();
                                   return MenuCommand{};
                                 },
                                 cols.status, top, kListHeaderH);
      place.panel = kBrowser;
      place.bare = true;
      place.iconSize = 22;
    }
    heading(1, cols.rating + 2, kRatingColumnW, false, static_cast<int>(StashSort::Rating));
    heading(2, cols.plays, kPlaysColumnW, true, static_cast<int>(StashSort::Plays));
    heading(3, cols.released, kReleasedColumnW, false, static_cast<int>(StashSort::Released));
    heading(4, cols.length, kLengthColumnW, true, static_cast<int>(StashSort::Duration));
  }
  m.list_.top = top + kListHeaderH + kit::kSpacePiece;
  m.list_.rowHeight = kFileRowH;
  m.list_.rows = std::max(1, static_cast<int>((m.list_.bottom - m.list_.top) / kFileRowH));
  m.endOnWholeRow();
  m.list_.count = static_cast<int>(scenes.size());
  int first, end;
  m.clampScroll(m.list_.count, m.list_.rows, first, end);
  const bool history = st.history.size() == c.scenes().size();
  for (int i = first; i < end; ++i) {
    const int index = scenes[i];
    const StashScene& s = c.scenes()[index];
    const std::string location = stashSceneLocation(s, m.offline_);
    Button b;
    b.panel = kBrowser;
    b.x = x0;
    b.y = m.list_.top + (i - m.list_.offset - m.list_.fraction) * kFileRowH;
    b.w = rowW;
    b.h = kFileRowH - kRowGap;
    b.radius = kit::kCorner;
    b.label = title(m, s);
    b.byline = performers(m, s);
    b.selected = location == m.view_.currentFile;
    b.listRow = true;
    b.scrolls = true;
    b.fontSize = kit::kRowSize;
    ListItem item{};
    item.thumbPath = location;
    m.setThumbnailOrIcon(b, item);
    b.inner = x0 + rowW - kit::kSpace - (cols.status - kColumnGap);  // the columns' room
    b.action = [&m, location] { return open(m, location, false); };
    b.tooltip = b.label + (b.byline.empty() ? "" : "  ·  " + b.byline);
    b.offlinePath = location;
    m.buttons_.push_back(b);
    m.addOfflineButtons(b, cols.status, 0);
    Button columns;
    columns.panel = kBrowser;
    columns.x = b.x;
    columns.y = b.y;
    columns.w = b.w;
    columns.h = b.h;
    columns.part = PartKind::Stash, columns.look = static_cast<int>(StashLook::SceneColumns);
    if (history && st.history[index].plays > 0) columns.plays = stashNumber(st.history[index].plays);
    columns.date = s.date;
    columns.caption = s.duration > 0 ? formatTime(s.duration) : "";
    columns.offlinePath = location;
    columns.scrolls = true;
    m.buttons_.push_back(columns);
    // Unrated, shown only while the row is pointed at (hoverLook()).
    Button stars = m.ratingButton(location, history ? st.history[index].rating : 0, kBrowser,
                                  cols.rating, b.y + kRowPictureIn, kRowStarW, b.h - 2 * kRowPictureIn);
    stars.scrolls = true;
    stars.iconSize = kRowStarSize;
    stars.part = PartKind::List, stars.look = static_cast<int>(ListLook::RowStars);
    m.buttons_.push_back(stars);
  }
  wantThumbnails(m, first, end, m.list_.rows, pw);
  m.addScrollbar();
}

std::string StashPages::title(const Impl& m, const StashScene& s) {
  return m.view_.stash->titles ? s.displayTitle() : s.fileName();
}

std::string StashPages::performers(const Impl& m, const StashScene& s) {
  const StashCatalog* c = catalog(m);
  std::string names;
  if (!c) return names;
  for (const int p : s.performers) {
    const StashPerformer& performer = c->performers()[p];
    if (!stashShown(performer.gender, m.view_.stash->malePerformers)) continue;
    names += (names.empty() ? "" : ", ") + performer.name;
  }
  return names;
}

// "VR · 8K", "2D · 1080p": the resolution band the filter has it in.
std::string StashPages::badge(const StashScene& s) {
  const StashStrings& t = strings().stash;
  if (s.width <= 0) return s.vr ? t.vr : t.flat;
  const int smaller = std::min(s.width, s.height);
  const char* band;
  if (s.vr) {
    band = s.width >= 7600   ? "8K"
           : s.width >= 6900 ? "7K"
           : s.width >= 5700 ? "6K"
           : s.width >= 5000 ? "5K"
           : s.width >= 3800 ? "4K"
                             : "≤3K";
  } else {
    band = smaller >= 2100 ? "4K" : smaller >= 1000 ? "1080p" : smaller >= 700 ? "720p" : "SD";
  }
  return std::string(s.vr ? t.vr : t.flat) + " · " + band;
}
