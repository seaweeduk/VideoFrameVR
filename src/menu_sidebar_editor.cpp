// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"

#include "menu_movietv_settings.h"
#include "menu_sources.h"
#include "menu_stash.h"

namespace {

constexpr double kSectionsW = 912, kGutter = 20, kInset = kit::kSpaceEdge;
constexpr double kTitleH = 84, kStep = 94, kPlaceStep = 116, kPagerH = 72;
constexpr double kMove = kit::kNavRowH, kRowInset = kit::kSpaceTight;
constexpr int kTitleSize = 27;

}  // namespace

// One of the two lists. Actions keep only the menu and stable identities.
// The providers can have changed by the time a button is pressed.
struct Menu::Impl::SidebarEditor {
  using Detail = NavSource::Detail;
  using Box = GroupLayout::Box;
  Impl& m;
  std::string scope = SidebarPreferences::kSections;
  Detail detail = Detail::None;

  bool sections() const { return scope == SidebarPreferences::kSections; }
  int& offset() const {
    auto& editor = m.navigation_.editor;
    return sections() ? editor.sectionOffset : editor.childOffset;
  }

  std::vector<std::string> currentIds() const {
    std::vector<std::string> ids;
    for (const auto& source : m.navSources()) {
      if (sections()) {
        ids.push_back(source.id);
      } else if (scope == source.id && detail == source.detail) {
        for (const auto& row : source.children) ids.push_back(row.id);
        break;
      }
    }
    return ids;
  }

  void reveal(const std::string& id) const {
    auto& editor = m.navigation_.editor;
    editor.reveal = sections() ? id : scope;
    editor.revealChild = sections() ? std::nullopt : std::optional<std::string>(id);
    m.dirty_ = true;
  }

  MenuCommand move(const std::string& id, int by) const {
    const auto ids = currentIds();
    const auto it = std::find(ids.begin(), ids.end(), id);
    if (it == ids.end() || (by < 0 ? it == ids.begin() : it + 1 == ids.end())) return {};
    if (detail == Detail::Shortcuts) StashPages::ensurePinIds(m);
    if (detail == Detail::Places) m.navigation_.places.move(id, by, [this](const auto& path) { return m.hides(path); });
    else m.navigation_.preferences.move(scope, ids, id, by);
    reveal(id);
    return {};
  }

  MenuCommand hide(const std::string& id, bool hidden) const {
    const auto ids = currentIds();
    if (std::find(ids.begin(), ids.end(), id) == ids.end()) return {};
    if (detail == Detail::Shortcuts) StashPages::ensurePinIds(m);
    if (detail == Detail::Places) m.navigation_.places.setHidden(id, hidden);
    else m.navigation_.preferences.setHidden(scope, id, hidden);
    if (!hidden) reveal(id);
    m.dirty_ = true;
    return {};
  }

  MenuCommand reset() const {
    if (!sections() && m.navigation_.editor.selected != scope) return {};
    if (detail == Detail::Shortcuts) StashPages::ensurePinIds(m);
    if (detail == Detail::Places) m.navigation_.places.resetOrder();
    else m.navigation_.preferences.reset(scope);
    offset() = 0;
    if (sections()) m.navigation_.editor.reveal = m.navigation_.editor.selected;
    m.dirty_ = true;
    return {};
  }

  const char* detailLabel(Detail kind) const {
    const auto& t = m.text().places;
    switch (kind) {
      case Detail::Places: return t.title;
      case Detail::Libraries: return m.text().movieTv.libraries;
      case Detail::Sources: return t.sources;
      case Detail::Shortcuts: return t.shortcuts;
      case Detail::None: return nullptr;
    }
    return nullptr;
  }

  std::string note(const NavSource& parent) const {
    const auto& t = m.text().places;
    const bool empty = parent.children.empty();
    switch (detail) {
      case Detail::Places:
        if (empty && !m.navigation_.places.ready()) return m.text().loading;
        return empty ? t.noPlaces : t.placesHint;
      case Detail::Libraries:
        if (!empty) return t.librariesHint;
        for (const auto& server : m.view_.movieTv->servers) {
          if (server.id != scope) continue;
          if (const auto* live = std::get_if<MovieTvView::Connected>(&server.connection))
            return live->home ? t.noLibraries : m.text().loading;
          return movieTvConnectionText(server.connection);
        }
        return t.noLibraries;
      case Detail::Sources:
        if (!empty) return t.sourcesHint;
        return parent.emptyNote.empty() ? t.noSources : parent.emptyNote;
      case Detail::Shortcuts:
        if (m.stashMenu_ && m.stashMenu_->pinState == StashMenu::PinState::Unloaded)
          return m.text().loading;
        return empty ? t.noShortcuts : t.shortcutsHint;
      case Detail::None: return {};
    }
    return {};
  }

  // A label without an action still needs a hover target if it was cut short.
  static void fullText(Button& b) {
    b.tooltip = b.label;
    if (!b.action) b.action = [] { return MenuCommand{}; };
  }

  // The two arrows have their own columns, even where one would do nothing.
  // Return the space left for the name and, on a section, its detail button.
  Box controls(Box row, const std::string& id, bool hidden, int i, int count) const {
    const auto& t = m.text().places;
    const auto& editor = m.navigation_.editor;
    const double cy = row.y + row.h / 2;
    const double down = row.x + row.w - kMove - kit::kSpaceTight;
    const double up = down - kMove - kit::kSpacePiece;
    const double width = m.switchWidth(t.show);
    const double x = up - kit::kSpace - width;
    m.addSwitch(x, row.y, width, row.h, t.show, !hidden,
                [*this, id, hidden] { return hide(id, !hidden); }).dimInk = hidden;
    const bool moved = sections() ? editor.reveal == id && !editor.revealChild && editor.selected != id
                                  : editor.revealChild == id && editor.reveal == scope;
    for (int by : {-1, 1}) {
      if (i + by < 0 || i + by >= count) continue;
      auto& b = m.addRound(by < 0 ? Icon::MoveUp : Icon::MoveDown, by < 0 ? t.tipMoveUp : t.tipMoveDown,
                           [*this, id, by] { return move(id, by); }, by < 0 ? up : down, cy - kMove / 2, kMove);
      b.panel = kBrowser;
      b.bare = b.dimInk = true;
      b.on = moved;
      b.radius = kit::kCorner;
    }
    row.w = x - row.x - kit::kSpaceTight;
    return row;
  }

  void name(Box box, const std::string& label, Icon icon, bool hidden, const std::string& thumb,
            std::function<MenuCommand()> select = {}) const {
    Button& b = m.navRow(label, icon, false, box.y, !sections(), {});
    b.action = std::move(select);
    b.thumbPath = thumb;
    b.x = box.x;
    b.w = box.w;
    b.h = box.h;
    b.dimInk = hidden;
    if (m.shortened(label, b.fontSize, m.navLabelWidth(b), 0)) fullText(b);
  }

  void section(Box box, const NavSource& source, double detailW) const {
    const char* label = detailLabel(source.detail);
    if (!label) return name(box, source.title, source.icon, source.hidden, {});
    auto select = [*this, id = source.id] {
      const auto ids = currentIds();
      if (std::find(ids.begin(), ids.end(), id) == ids.end()) return MenuCommand{};
      auto& editor = m.navigation_.editor;
      if (editor.selected != id) editor.childOffset = 0;
      editor.selected = id;
      reveal(id);
      return MenuCommand{};
    };
    Button b = m.textButton(label, Icon::None, select);
    b.panel = kBrowser;
    b.x = box.x + box.w - detailW - kit::kSpaceTight;
    b.y = box.y + (box.h - kit::kNavRowH) / 2;
    b.w = detailW;
    b.h = kit::kNavRowH;
    b.radius = kit::kCorner;
    b.fontSize = kit::kWellSize;
    b.dimInk = source.hidden;
    box.w = b.x - box.x;
    name(box, source.title, source.icon, source.hidden, {}, select);
    m.buttons_.push_back(std::move(b));
  }

  void place(Box box, const NavSource::Row& row) const {
    Field field;
    field.text = row.label;
    field.tooltip = m.text().places.tipRename;
    field.action = [&m = m, path = row.id] {
      for (const auto& p : m.navigation_.places.places()) {
        if (p.path != path) continue;
        m.navigation_.editor.rename = PlaceRename{p.path, p.ownName, p.label};
        m.editing_ = m.dirty_ = true;
        break;
      }
      return MenuCommand{};
    };
    constexpr double pencil = kit::kRowH - 2 * kit::kSpacePiece;
    const double x = box.x + kit::kSpace, w = box.w - kit::kSpace;
    const double y = box.y + kit::kSpacePiece;
    const size_t at = m.addField(x, y, w, field);
    auto& b = m.buttons_[at];
    b.dimInk = row.hidden;
    b.inner = pencil + kit::kSpacePiece;
    if (m.shortened(b.label, b.fontSize, w - 2 * kit::kSpace - b.inner, 0)) fullText(b);
    auto& edit = m.addRound(Icon::Pencil, field.tooltip, field.action,
                            x + w - b.inner, y + kit::kSpacePiece, pencil);
    edit.panel = kBrowser;
    edit.bare = edit.dimInk = true;
    edit.radius = kit::kPieceCorner;
    auto& path = m.addLabel(x + kit::kSpaceTight, y + kit::kRowH + kit::kSpacePiece, w - kit::kSpace,
                            kit::kNoteLine, m.shownLocation(row.id), kit::kNoteSize, true);
    if (!row.open || m.shortened(path.label, path.fontSize, path.w, 0)) fullText(path);
    if (!row.open) {
      path.faint = true;
      path.tooltip += std::string("\n") + m.text().folderUnavailable;
    }
  }

  void pager(Box box, int count, int perPage) const {
    const int page = offset() / perPage, pages = (count + perPage - 1) / perPage;
    const auto label = std::to_string(page + 1) + " / " + std::to_string(pages);
    const double width = m.textWidth(label, kit::kWellSize, false) + 2;
    const double cx = box.x + box.w / 2, y = box.y + (box.h - kMove) / 2;
    m.addLabel(cx - width / 2, y, width, kMove, label, kit::kWellSize, true);
    const auto& t = m.text().subtitleSearch;
    for (int by : {-1, 1}) {
      auto turn = [*this, by, perPage] {
        offset() += by * perPage;
        m.dirty_ = true;
        return MenuCommand{};
      };
      auto& b = m.addRound(by < 0 ? Icon::ChevronLeft : Icon::Chevron, by < 0 ? t.previous : t.next,
                           turn, cx + by * std::max(100.0, width / 2 + kMove) - kMove / 2, y, kMove);
      b.panel = kBrowser;
      b.bare = true;
      b.disabled = page + by < 0 || page + by >= pages;
    }
  }

  void layout(PageLayout& page, const std::vector<NavSource>& sources, const NavSource* parent) const {
    const auto& t = m.text().places;
    const int column = sections() ? 0 : 1;
    const double x = sections() ? kContentLeft : kContentLeft + kSectionsW + kGutter;
    const double w = sections() ? kSectionsW : kContentRight - x;
    const int count = static_cast<int>(parent ? parent->children.size() : sources.size());
    const bool pending = detail == Detail::Places && !m.navigation_.places.ready();
    GroupLayout group = page.groupAt(column, x, PageLayout::kTop, w, parent ? parent->title : t.sections,
                                     {t.reset, t.tipReset, [*this] { return reset(); }, pending});
    // Taller title and rows than a settings group. Keep the kit's Reset.
    group.room(kTitleH - kit::kGroupTitle - kit::kSpaceTight);
    m.groups_.back().titleH = kTitleH;
    auto& resetButton = m.buttons_.back();
    resetButton.h = kit::kRowH;
    resetButton.y = PageLayout::kTop + (kTitleH - resetButton.h) / 2;
    resetButton.x = x + w - kInset - resetButton.w;
    const double titleW = resetButton.x - x - kit::kSpaceWide - kit::kSpaceTight;
    if (parent && m.textWidth(parent->title, kTitleSize, true) > titleW) {
      // The heading itself is drawn in drawSidebarPage().
      auto& title = m.addLabel(x + kit::kSpaceWide, PageLayout::kTop, titleW, kTitleH, {});
      title.tooltip = parent->title;
      title.action = [] { return MenuCommand{}; };
    }
    if (parent && parent->hidden) {
      group.room(0);
      auto show = [&m = m, id = parent->id] { return SidebarEditor{m}.hide(id, false); };
      group.status(Lamp::None, t.hidden, {{t.showSection, "", show}});
    }

    const std::string hint = parent ? note(*parent) : std::string{};
    const double textW = w - 2 * kit::kSpaceWide;
    const int lines = hint.empty() ? 0 : m.wrappedLines(hint, textW, kit::kNoteSize, 4);
    const double noteH = lines ? lines * kit::kNoteLine + 2 * kit::kSpaceEdge : 0;
    const double step = detail == Detail::Places ? kPlaceStep : kStep;
    const double room = PageLayout::kBottom - page.bottom(column) - noteH - kit::kSpaceTight;
    const bool paged = count * step > room;
    const int perPage = std::max(1, static_cast<int>((room - (paged ? kPagerH : 0)) / step));
    int& first = offset();
    auto& editor = m.navigation_.editor;
    const auto& follow = parent ? editor.revealChild : editor.reveal;
    if (follow && (parent ? editor.reveal == scope : !editor.revealChild)) {
      for (int i = 0; i < count; ++i)
        if ((parent ? parent->children[i].id : sources[i].id) == follow) first = i;
    }
    first = std::clamp(first, 0, std::max(0, count - 1)) / perPage * perPage;
    double detailW = 144;
    if (sections())
      for (const auto& source : sources)
        if (const char* label = detailLabel(source.detail))
          detailW = std::max(detailW, m.textWidth(label, kit::kWellSize, false) + 2 * kit::kSpace);

    for (int i = first; i < std::min(count, first + perPage); ++i) {
      Box box = group.room(step - kit::kSpaceTight);
      box.x = x + kInset;
      box.w = w - 2 * kInset;
      box.y += kRowInset;
      box.h = step - 2 * kRowInset;
      const bool selected = !parent && editor.selected == sources[i].id;
      const bool rule = i + 1 < count || paged || !hint.empty();
      editor.rows.push_back({box.x, box.y, box.w, box.h, selected, rule});
      if (parent) {
        const auto& row = parent->children[i];
        const Box left = controls(box, row.id, row.hidden, i, count);
        if (detail == Detail::Places) place(left, row);
        else name(left, row.label, row.icon, row.hidden, row.thumbPath);
      } else {
        const auto& source = sources[i];
        section(controls(box, source.id, source.hidden, i, count), source, detailW);
      }
    }
    if (paged) {
      // Keep the arrows in place on a short last page.
      const double skip = step * std::max(0, first + perPage - count);
      if (skip) group.room(skip - kit::kSpaceTight);
      pager(group.room(kPagerH - kit::kSpaceTight), count, perPage);
    }
    if (!hint.empty()) {
      const Box note = group.room(noteH - kit::kSpaceTight);
      m.addLabel(x + kit::kSpaceWide, note.y + kit::kSpaceEdge, textW, lines * kit::kNoteLine,
                 hint, kit::kNoteSize, true, lines);
    } else {
      group.room(0);
    }
  }
};

void Menu::Impl::layoutSidebarPage(const std::vector<NavSource>& sources) {
  auto& editor = navigation_.editor;
  editor.rows.clear();
  if (editor.rename) return layoutPlaceRename();
  const auto& t = text().places;
  double right = kContentRight - kit::kSpaceTight;
  headerButton(right, text().done, [this] {
    finishSidebar();
    return MenuCommand{};
  }, true);
  contentTitle(t.edit, t.hint, right);
  PageLayout page(*this, PageLayout::UnderHeader{}, t.edit);
  const NavSource* parent = nullptr;
  for (const auto& source : sources) {
    if (source.detail == NavSource::Detail::None) continue;
    if (!parent || editor.selected == source.id) parent = &source;
  }
  if (parent && editor.selected != parent->id) {
    editor.selected = parent->id;
    editor.reveal = parent->id;
    editor.revealChild.reset();
    editor.childOffset = 0;
  }
  SidebarEditor{*this}.layout(page, sources, nullptr);
  if (parent) SidebarEditor{*this, parent->id, parent->detail}.layout(page, sources, parent);
  editor.reveal.reset();
  editor.revealChild.reset();
}

void Menu::Impl::drawSidebarPage(cairo_t* cr) {
  if (navigation_.editor.rename) return drawGroups(cr);
  drawPageHead(cr);
  const Palette& pal = palette();
  auto rule = [&](double x, double y, double w) {
    roundedRect(cr, x, y - 1, w, 2, 1);
    setColor(cr, pal.rule, 0.65);
    cairo_fill(cr);
  };
  const double resetW = textWidth(text().places.reset, kit::kGroupTitleSize, false) + 2 * 14;
  for (const Group& g : groups_) {
    groupFrame(cr, g.x, g.y, g.w, g.h);
    const double pad = kit::kSpaceWide;
    drawText(cr, g.title, g.x + pad, g.y, g.w - 2 * pad - resetW, g.titleH,
             kTitleSize, true, false, pal.text.r, pal.text.g, pal.text.b);
    rule(g.x + kInset, g.y + g.titleH, g.w - 2 * kInset);
  }
  for (const auto& row : navigation_.editor.rows) {
    if (row.selected) {
      roundedRect(cr, row.x, row.y, row.w, row.h, kit::kCorner);
      setColor(cr, pal.accentSoft);
      cairo_fill(cr);
    }
    if (row.rule) rule(row.x, row.y + row.h + kRowInset, row.w);
  }
}

void Menu::Impl::layoutPlaceRename() {
  const auto& t = text().places;
  const PlaceRename& rename = *navigation_.editor.rename;
  std::string title = t.renameTitle;
  title.replace(title.find("%s"), 2, rename.ownName);
  PageLayout page(*this, t.title);
  GroupLayout group = page.group(0, title);
  Field field;
  field.text = rename.text;
  field.example = rename.ownName;
  field.typing = editing_;
  field.action = [this] {
    editing_ = true;
    return MenuCommand{};
  };
  group.field("", field);
  group.note(t.renameHint);
  Action save{t.save, "", [this] {
                savePlaceName();
                return MenuCommand{};
              }};
  save.primary = true;
  group.buttons({save, {strings().cancel, "", [this] {
                          navigation_.editor.rename.reset();
                          editing_ = false;
                          dirty_ = true;
                          return MenuCommand{};
                        }}});
  if (editing_) layoutKeyboard();
}

void Menu::Impl::savePlaceName() {
  auto& editor = navigation_.editor;
  if (!editor.rename) return;
  navigation_.places.rename(editor.rename->path, editor.rename->text);
  editor.reveal = editor.selected;
  editor.revealChild = editor.rename->path;
  editor.rename.reset();
  editing_ = false;
  dirty_ = true;
}
