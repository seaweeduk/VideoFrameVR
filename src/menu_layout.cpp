#include "menu_parts.h"

#include "menu_relay.h"
#include "menu_movietv.h"
#include "menu_controls.h"
#include "menu_list_parts.h"
#include "menu_setup.h"
#include "menu_sources.h"
#include "menu_stash.h"
#include "stash.h"
#include "value_adjust.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>

namespace fs = std::filesystem;

// By Page, in its order: page, flags, layout, drawHeading, leave, update,
// showAgain, aloneBottom, then optional text, pictures and fallback.
constexpr Menu::Impl::PageKind Menu::Impl::kPages[] = {
    {Page::Main, 0, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr},  // no page in the browser
    {Page::Settings, PageKind::kGrouped | PageKind::kKept,
     [](Impl& m) {
       const size_t first = m.buttons_.size();
       m.layoutSettings();
       m.scrollGroups(first);
     },
     nullptr, leaveSettings, nullptr, nullptr, nullptr, &StashPages::kText},
    {Page::VideoSettings, PageKind::kGrouped, [](Impl& m) { m.layoutVideoSettings(); }, nullptr, nullptr,
     [](Impl& m, const MenuView& view) { m.updateVideoSettings(view); }, nullptr,
     [](Impl& m, bool advanced) { return m.videoSettingsBottom(advanced, false); }},
    {Page::Files, PageKind::kList | PageKind::kPictures | PageKind::kThumbnails | PageKind::kKept,
     [](Impl& m) { m.layoutFilesPage(); },
     [](Impl& m, cairo_t* cr) {
       m.drawFilesHeading(cr);
       m.drawGroups(cr);  // the SMB form's
     },
     [](Impl& m) { m.saveBrowsing(); }, nullptr,
     [](Impl& m) { m.showFileBrowser(); return true; }, nullptr},
    {Page::Library, PageKind::kList | PageKind::kPictures | PageKind::kThumbnails | PageKind::kKept,
     [](Impl& m) { m.layoutLibraryPage(); },
     [](Impl& m, cairo_t* cr) { m.drawLibraryHeading(cr); },
     [](Impl& m) { m.libraryPage_.place = m.listPlace(m.libraryPaths(), m.gallery_ ? kGalleryColumns : 1); },
     [](Impl& m, const MenuView& view) {
       // Its banner names the performance preset.
       if (view.setupBanner && view.performancePreset != m.view_.performancePreset) m.dirty_ = true;
     },
     [](Impl& m) { m.showLibrary(); return true; }, nullptr},
    {Page::Focus, PageKind::kGrouped, [](Impl& m) { m.layoutFocus(); }, nullptr, nullptr,
     [](Impl& m, const MenuView& view) {
       if (!(view.focus == m.view_.focus)) m.focusChanged(view.focus);
       if (view.motionEmulation != m.view_.motionEmulation) m.browserChanged();
       if (view.motionDistance != m.view_.motionDistance) m.sliderChanged(MenuCommand::SetMotionDistance);
     },
     nullptr, [](Impl& m, bool advanced) { return m.focusBottom(advanced, false); }},
    {Page::StashScenes,
     PageKind::kStash | PageKind::kList | PageKind::kPictures | PageKind::kThumbnails | PageKind::kKept,
     StashPages::layoutScenes,
     [](Impl& m, cairo_t* cr) { StashPages::drawScenesHeading(m, cr); }, StashPages::leaveScenes,
     nullptr, [](Impl& m) { StashPages::showScenes(m); return true; }, nullptr, &StashPages::kText},
    {Page::StashHome, PageKind::kStash | PageKind::kList | PageKind::kThumbnails | PageKind::kKept,
     StashPages::layoutHome, [](Impl& m, cairo_t* cr) { StashPages::drawHomeHeading(m, cr); },
     StashPages::leaveHome, nullptr,
     [](Impl& m) { StashPages::showHome(m); return true; }, nullptr, &StashPages::kText},
    {Page::StashPerformers, PageKind::kStash | PageKind::kList | PageKind::kThumbnails | PageKind::kKept,
     StashPages::layoutPerformers,
     [](Impl& m, cairo_t* cr) { StashPages::drawPerformersHeading(m, cr); },
     StashPages::leavePerformers, nullptr,
     [](Impl& m) { StashPages::showPerformers(m); return true; }, nullptr, &StashPages::kText},
    {Page::StashPerformer, PageKind::kStash | PageKind::kList | PageKind::kThumbnails | PageKind::kKept,
     StashPages::layoutPerformer,
     [](Impl& m, cairo_t* cr) { StashPages::drawPerformerHeading(m, cr); },
     StashPages::leavePerformer, nullptr,
     [](Impl& m) { StashPages::showPerformerAgain(m); return true; }, nullptr, &StashPages::kText},
    {Page::StashStudios, PageKind::kStash | PageKind::kList | PageKind::kThumbnails | PageKind::kKept,
     StashPages::layoutStudios, [](Impl& m, cairo_t* cr) { StashPages::drawStudiosHeading(m, cr); },
     StashPages::leaveStudios, nullptr,
     [](Impl& m) { StashPages::showStudios(m); return true; }, nullptr, &StashPages::kText},
    {Page::StashStudio, PageKind::kStash | PageKind::kList | PageKind::kThumbnails | PageKind::kKept,
     StashPages::layoutStudio, [](Impl& m, cairo_t* cr) { StashPages::drawStudioHeading(m, cr); },
     StashPages::leaveStudio, nullptr,
     [](Impl& m) { StashPages::showStudioAgain(m); return true; }, nullptr, &StashPages::kText},
    {Page::Network, PageKind::kList | PageKind::kKept, [](Impl& m) { m.layoutNetworkPage(); }, nullptr,
     nullptr, nullptr, nullptr, nullptr},
    {Page::Offline, PageKind::kList | PageKind::kPictures | PageKind::kThumbnails | PageKind::kKept,
     [](Impl& m) { m.layoutOfflinePage(); },
     [](Impl& m, cairo_t* cr) { m.drawOfflineHeading(cr); },
     [](Impl& m) { m.downloads_.scroll = m.list_.offset + m.list_.fraction; }, nullptr,
     [](Impl& m) {
       if (!m.offline_) return false;
       m.showOffline();
       return true;
     },
     nullptr},
    {Page::Places, PageKind::kGrouped,
     [](Impl& m) {
       const size_t first = m.buttons_.size();
       m.layoutPlacesPage();
       if (!m.navigation_.placeRename)
         m.scrollGroups(first);
       else
         m.pageScrollMax_ = 0;  // over the keyboard, it fits
     },
     nullptr, nullptr, nullptr, nullptr, nullptr},
    {Page::Info, PageKind::kThumbnails,
     [](Impl& m) { m.layoutInfo(); },
     [](Impl& m, cairo_t* cr) { m.drawInfo(cr); },
     [](Impl& m) { m.leaveInfo(); },
     [](Impl& m, const MenuView& view) { m.updateInfo(view); }, nullptr, nullptr, &StashPages::kText},
    {Page::Pin, PageKind::kGrouped, [](Impl& m) { m.layoutPinPage(); }, nullptr,
     [](Impl& m) {
       // Settings' steps are left with the page; locked, it stays.
       m.pinPad_.typed.clear();
       using Ask = AppLockView::Ask;
       if (m.view_.appLock.ask != Ask::Nothing && m.view_.appLock.ask != Ask::Unlock)
         m.queueCommand({MenuCommand::CancelPin});
     },
     [](Impl& m, const MenuView& view) {
       if (view.appLockWait != m.view_.appLockWait) m.dirty_ = true;  // its countdown, a second at a time
     },
     nullptr, [](Impl& m, bool) { return m.pinPageBottom(); }},
    {Page::Relay, PageKind::kList | PageKind::kPictures | PageKind::kKept, RelayPages::layout,
     RelayPages::drawHeading, RelayPages::leave, RelayPages::update, RelayPages::showAgain,
     nullptr, &RelayPages::kText, &RelayPages::kPictures, Page::Files},
    {Page::MovieTv, PageKind::kList | PageKind::kPictures | PageKind::kKept, MovieTvPages::layout,
     MovieTvPages::drawHeading, MovieTvPages::leave, MovieTvPages::update, MovieTvPages::showAgain,
     nullptr, &MovieTvPages::kText, &MovieTvPages::kPictures, Page::Files, MovieTvPages::scrollFilters},
    {Page::Sources, 0, [](Impl& m) {
       auto b = m.textButton(m.text().setup.openSettings, Icon::Settings, [&m] {
         m.showSettings();
         return MenuCommand{};
       });
       b.panel = kBrowser;
       b.part = PartKind::Dialog;
       b.radius = kit::kCorner;
       b.fontSize = kit::kRowSize;
       b.w = std::max(266.0, m.textWidth(b.label, b.fontSize, false) + 112);
       b.x = kPageCenterX - b.w / 2;
       b.y = 616;
       b.h = 68;
       m.buttons_.push_back(std::move(b));
     },
     [](Impl& m, cairo_t* cr) {
       const auto ink = m.palette().text;
       drawBrand(cr, kPageCenterX - 70, 340, 140);
       m.drawText(cr, m.text().setup.chooseSource, kPageX, 514, kPageWidth, 66, 44, true, true, ink.r, ink.g, ink.b);
     }},
};

const Menu::Impl::PictureSource* Menu::Impl::pictureSource(const std::string& key) {
  for (const PageKind& page : kPages)
    if (page.pictures && page.pictures->owns(key)) return page.pictures;
  return nullptr;
}

void Menu::Impl::showPage(Page page) {
  static_assert(std::size(kPages) == static_cast<size_t>(Page::Count) && [] {
    for (size_t i = 0; i < std::size(kPages); ++i)
      if (kPages[i].page != static_cast<Page>(i)) return false;
    return true;
  }(), "kPages holds every Page once, in its order");
  // The player page again with nothing over it (the menu opened again):
  // only the strip shows, as drawn, unless Menu::update() saw the view change.
  const bool same = page == Page::Main && page_ == Page::Main && dialog_ == Dialog::None &&
                    !openList_.any() && !editing_;
  const bool wasDirty = dirty_;
  stopPreview();
  // Stash's pages are left only while its menu is there.
  if (const auto leave = pageKind().leave; leave && (stashMenu_ || !stashPage())) leave(*this);
  // The folder's list keeps its place (openDirectory() restores it); the
  // other list pages restore theirs once shown (showListPage()).
  if (page != Page::Files) {
    list_.offset = 0;
    list_.fraction = 0;
  }
  pageScroll_ = 0;
  dropListPress();
  if (page == Page::VideoSettings && page_ != page) {
    const auto picked = settingsPages_.videoSectionPicked;
    settingsPages_.videoSection = view_.currentFile.empty() && picked == VideoSection::ThisVideo
                                      ? VideoSection::Display : picked;
  }
  // Shortcuts can select a different section after opening Settings.
  if (page == Page::Settings && page_ != page) settingsPages_.section = SettingsSection::General;
  // A change's notice on the Controls page is for the visit it was made in.
  if (controls_) controls_->notice.reset();
  page_ = page;
  if (pageIs(PageKind::kKept)) lastBrowserPage_ = page;
  editing_ = false;
  network_.form = {};
  navigation_.placeRename.reset();
  settingsPages_.presetChange.end();
  settingsPages_.panel = SettingsPanel::Sections;
  settingsPages_.scriptAddress.clear();
  // The user's presets as they are now (a file may have been copied in).
  if (page == Page::VideoSettings) queueCommand({MenuCommand::ListUserPresets});
  if (page != Page::Files && page != Page::Network) stopChoosingStashFolder();
  openList_.close();
  closeDialog();  // e.g. reopening the menu never resumes a pending deletion
  dirty_ = wasDirty || !same;
}

void Menu::Impl::openDialog(Dialog dialog, const std::string& path, const std::string& error) {
  if (dialog_ != Dialog::None && dialog_ != dialog) closeDialog();
  dialog_ = dialog;
  dialogPath_ = path;
  dialogError_ = error;
  openList_.close();
  dirty_ = true;
}

void Menu::Impl::closeDialog() {
  if (dialog_ == Dialog::ConfirmLibrary) settingsPages_.pendingServer = {};
  if (dialog_ == Dialog::StashReview && stash_) stash_->closeSend();
  dialog_ = Dialog::None;
  dirty_ = true;
}

// The dialog box (DialogLayout) is centred on the browser's page, shown for
// it if closed.
void Menu::Impl::layoutDialog() {
  if (dialog_ == Dialog::Relay) return RelayPages::layoutDialog(*this);
  const Strings& t = text();
  auto close = [this] {
    closeDialog();
    return MenuCommand{};
  };
  if (dialog_ == Dialog::MovieTv) return MovieTvPages::Login::dialog(*this);
  if (dialog_ == Dialog::ConfirmLibrary) return StashPages::confirmServer(*this);
  if (dialog_ == Dialog::StashReview) return StashPages::reviewSend(*this);
  if (dialog_ == Dialog::StashDisplay || dialog_ == Dialog::StashFolders || dialog_ == Dialog::StashSend)
    return StashPages::layoutOptions(*this);
  if (dialog_ == Dialog::WhatsNew) {  // its own size, its notes scrolling
    layoutWhatsNew();
    return;
  }
  if (dialog_ == Dialog::ChooseJob || dialog_ == Dialog::ResetButtons || dialog_ == Dialog::EditGesture) {
    layoutControlsDialog();
    return;
  }
  const bool question = dialog_ == Dialog::ConfirmQuit || dialog_ == Dialog::Error ||
                        dialog_ == Dialog::Deleted || dialog_ == Dialog::GpuMemoryWarning;
  DialogLayout dialog(*this, question ? DialogLayout::kNarrow : DialogLayout::kWide);
  if (dialog_ == Dialog::SaveTo || dialog_ == Dialog::NoRoom || dialog_ == Dialog::RemoveDownload) {
    layoutOfflineDialog(dialog);
  } else if (dialog_ == Dialog::ConfirmDelete || dialog_ == Dialog::Deleting) {
    layoutDeleteDialog(dialog);
  } else if (dialog_ == Dialog::Update) {
    layoutUpdateDialog(dialog);
  } else if (dialog_ == Dialog::Diagnostics) {
    const DiagnosticsStrings& d = t.diagnostics;
    dialog.title(d.title);
    dialog.line(d.privacy);
    dialog.room(kit::kSpace);
    dialog.line(d.send, DialogLayout::Ink::Strong, 1, true);
    dialog.line(d.sendHint);
    dialog.line(d.sendDetails);
    dialog.room(kit::kSpace);
    dialog.line(d.save, DialogLayout::Ink::Strong, 1, true);
    dialog.line(d.saveHint);
    dialog.button(textButton(t.cancel, Icon::None, close));
    const auto choose = [this](MenuCommand::Type type) {
      return [this, type] {
        closeDialog();
        return MenuCommand{type};
      };
    };
    dialog.button(textButton(d.save, Icon::None, choose(MenuCommand::SaveDiagnostics)));
    dialog.button(textButton(d.send, Icon::None, choose(MenuCommand::SendDiagnostics), true));
  } else if (dialog_ == Dialog::DecoderBusy) {
    dialog.title(t.decoderBusy.title);
    dialog.line(t.decoderBusy.explain, DialogLayout::Ink::Dim, 4);
    // Always: this time, and from now on without asking (value 1).
    auto free = [this](bool always) {
      return [this, always] {
        closeDialog();
        MenuCommand c;
        c.type = MenuCommand::FreeDecoder;
        c.value = always ? 1 : 0;
        return c;
      };
    };
    dialog.button(textButton(t.cancel, Icon::None, close));
    dialog.button(textButton(t.decoderBusy.always, Icon::None, free(true)));
    dialog.button(textButton(t.decoderBusy.free, Icon::None, free(false), true));
  } else if (dialog_ == Dialog::GpuMemoryWarning) {
    dialog.title(t.gpuMemoryWarningTitle, Icon::Warning);
    dialog.line(t.gpuMemoryWarningDetail, DialogLayout::Ink::Dim, 2);
    dialog.button(textButton(t.ok, Icon::None, close, true));
  } else if (dialog_ == Dialog::StashCertificate) {
    // Like an SFTP server's changed key: connecting anyway is left of Don't
    // connect, the one to take, and red only when pointed.
    const StashSetupStrings& s = t.stashSetup;
    dialog.title(stashPrinted(s.untrustedTitle, dialogPath_), Icon::Warning);
    dialog.line(s.untrusted, DialogLayout::Ink::Dim, 3);
    dialog.line(s.untrustedRisk, DialogLayout::Ink::Warn, 2);
    std::vector<Button> row;
    StashPages::layoutCertificateDialog(*this, row);
    std::stable_partition(row.begin(), row.end(), [](const Button& b) { return !b.selected; });
    for (Button& b : row) {
      b.dangerHover = b.danger;
      b.danger = false;
      dialog.button(b);
    }
  } else if (dialog_ >= Dialog::KeyRefused) {
    layoutNetworkDialog(dialog);
  } else if (dialog_ == Dialog::Error || dialog_ == Dialog::Deleted) {
    dialog.title(dialog_ == Dialog::Deleted ? t.deletion.deletedTitle : t.deleteFailed);
    dialog.line(dialogError_);
    dialog.button(textButton(t.ok, Icon::None, close, true));
  } else if (dialog_ == Dialog::ConfirmQuit) {
    dialog.title(t.quitTitle);
    dialog.button(textButton(t.cancel, Icon::None, close));
    Button go = textButton(t.quit, Icon::Power, [this] {
      closeDialog();
      MenuCommand c;
      c.type = MenuCommand::Quit;
      return c;
    });
    go.danger = true;
    dialog.button(go);
  }
}

bool Menu::Impl::covered(int panel, double r[4]) const {
  double box[4], inset = kit::kGroupCorner;
  if (panel == kBrowser && dialog_ != Dialog::None) {
    if (dialog_ == Dialog::WhatsNew || page_ == Page::Main) return false;
    const DialogShown& d = dialogShown_;
    box[0] = d.x, box[1] = d.y, box[2] = d.w, box[3] = d.h;
    inset = kit::kPanelCorner;
  } else if (panel == kBrowser && loupeBox(box)) {
    inset = adjust::kLoupeCorner;
  } else if (!popupBox(panel, box)) {
    return false;
  }
  r[0] = std::ceil(box[0] + inset), r[1] = std::ceil(box[1] + inset);
  r[2] = std::floor(box[0] + box[2] - inset) - r[0], r[3] = std::floor(box[1] + box[3] - inset) - r[1];
  return r[2] > 0 && r[3] > 0;
}

void Menu::Impl::drawDialog(cairo_t* cr) {
  const Palette& pal = palette();
  // Dim the browser behind (if it is open; not under the box), then the box
  // raised over it.
  if (setupShown()) {
    roundedRect(cr, kit::kPanelInset, kit::kPanelInset, kSetupWidth - 2 * kit::kPanelInset,
                kSetupHeight - 2 * kit::kPanelInset, kit::kPanelCorner);
    cairo_set_source_rgba(cr, 0.016, 0.024, 0.04, 0.62);
    cairo_fill(cr);
  } else if (page_ != Page::Main) {
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, 0, 0, kBrowserWidth, kBrowserHeight);
    double box[4];
    if (covered(kBrowser, box)) cairo_rectangle(cr, box[0], box[1], box[2], box[3]);
    cairo_set_source_rgba(cr, 4 / 255.0, 6 / 255.0, 10 / 255.0, 0.62);
    cairo_fill(cr);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_WINDING);
  }
  const DialogShown& d = dialogShown_;
  drawFinish(cr, Finish::Pop, d.x, d.y, d.w, d.h, kit::kPanelCorner);
  for (const DialogShown::Text& t : d.texts) {
    if (t.mono) {
      drawMono(cr, t.text, t.x, t.y, t.w, t.size, t.ink);
      continue;
    }
    double x = t.x, w = t.w;
    const double* ink = t.ink;
    const double white[4] = {pal.text.r, pal.text.g, pal.text.b, 1};
    if (t.icon != Icon::None) {  // a warning's: red, the title white after it
      drawIcon(cr, t.icon, x + t.size / 2.0, t.y + t.h / 2, t.size, ink[0], ink[1], ink[2]);
      x += t.size + 14;
      w -= t.size + 14;
      ink = white;
    }
    if (t.lines > 1)  // the lines' boxes are DialogLayout::kLineH apart
      drawTextLines(cr, t.text, x, t.y + 1, w, t.size, t.lines, ink, false, 0, t.bold);
    else
      drawText(cr, t.text, x, t.y, w, t.h, t.size, t.bold, false, ink[0], ink[1], ink[2]);
  }
  if (dialog_ == Dialog::WhatsNew) drawWhatsNew(cr);
  if (dialog_ == Dialog::Relay) RelayPages::drawDialog(*this, cr);
  if (dialog_ == Dialog::MovieTv) MovieTvPages::Login::drawDialog(*this, cr);
  if (dialog_ == Dialog::ChooseJob || dialog_ == Dialog::EditGesture) drawControlsDialog(cr);
  drawButtons(cr, setupShown() ? kSetup : kBrowser, true);
}

void Menu::Impl::layout(bool browser) {
  if (browser) pageTop_ = 0;  // a page alone's (layoutBrowser())
  layoutPage(browser);
  openList_.settle(buttons_);
  if (browser && !keyboard_.shown) keyboard_.popup.reset();  // gone with the keyboard
  if (browser && dialog_ != Dialog::None) layoutDialog();  // last, so it is on top
  if (browser) panelTop_ = pageAlone() ? alonePanelTop() : 0;
}

// Over all the buttons there are: a strip-only layout keeps the browser's as
// they were, its openers with them.
void Menu::Impl::OpenList::settle(const std::vector<Button>& buttons) {
  if (open_ && std::none_of(buttons.begin(), buttons.end(), [this](const Button& b) { return b.opens == open_; }))
    open_.reset();
}

// Room above an open list's box and a dialog's, as the page's edge has.
double Menu::Impl::alonePanelTop() const {
  double top = pageTop_, box[4];
  if (dialog_ == Dialog::WhatsNew)
    top = std::min(top, whatsNewBox().y - kit::kSpaceWide);
  else if (dialog_ != Dialog::None)
    top = std::min(top, dialogShown_.y - kit::kSpaceWide);
  if (popupBox(kBrowser, box)) top = std::min(top, box[1] - kit::kPanelInset - kit::kSpace);
  return std::max(0.0, std::floor(top));
}

void Menu::Impl::layoutPage(bool browser) {
  std::vector<Button> old;
  if (!browser) old.swap(buttons_);
  buttons_.clear();
  if (browser) {
    keyboard_.shown = false;
    list_.right = kMainWidth - kMargin;
    list_.left = kPageX + kPagePad;
    list_.count = 0;
    side_.w = 0;
  }
  layoutMain();
  if (browser) {
    if (page_ != Page::Main) layoutBrowser();
  } else {
    const int hovered = hovered_, tooltip = tooltip_;
    for (size_t i = 0; i < old.size(); ++i) {
      if (old[i].panel != kBrowser) continue;
      if (static_cast<int>(i) == hovered) hovered_ = static_cast<int>(buttons_.size());
      if (static_cast<int>(i) == tooltip) tooltip_ = static_cast<int>(buttons_.size());
      buttons_.push_back(std::move(old[i]));
    }
  }
}

// The navigation column, then the page: the file browser, the library, the
// settings or Stash's pages.
void Menu::Impl::layoutBrowser() {
  groups_.clear();
  pageHead_ = {};
  if (pageAlone()) {
    // A preset's name typed over the keyboard: the whole height, as the
    // keyboard needs it.
    const bool naming = page_ == Page::VideoSettings && settingsPages_.presetChange.naming();
    pageTop_ = naming ? 0 : pageAloneTop();
    const size_t first = buttons_.size();
    auto layoutAlone = [&] { pageKind().layout(*this); };
    layoutAlone();
    // A row the every-row measure missed: the kept top rises by what is
    // missing, once, and the page is laid out again from there.
    double bottom = 0;
    for (const Group& g : groups_) bottom = std::max(bottom, g.y + g.h);
    if (!naming && pageTop_ > 0 && bottom > PageLayout::kBottom + 0.5) {
      const double missing = std::ceil(bottom - PageLayout::kBottom);
#ifndef NDEBUG
      std::fprintf(stderr, "[fit] %s reaches %.0f px lower than its every-row measure: add the new "
                   "row's state to it (the panel grows to fit)\n",
                   pageHead_.title.c_str(), missing);
#endif
      aloneTop_.top = pageTop_ = std::max(0.0, pageTop_ - missing);
      buttons_.erase(buttons_.begin() + static_cast<std::ptrdiff_t>(first), buttons_.end());
      groups_.clear();
      pageHead_ = {};
      layoutAlone();
    }
    scrollGroups(first);
    return;
  }
  layoutNavigation();
  pageKind().layout(*this);
}

// The navigation column (the kit's): File explorer with the places under it
// (home, videos, the media folder, drives; pages of them when there are
// many), a rule, then Network, the Library and Offline (and Stash's
// section), Relay's while it is on, and Settings at the bottom.
// The chosen row is raised, its icon in the accent.
Menu::Impl::Button& Menu::Impl::navRow(const std::string& label, Icon icon, bool chosen, double y, bool place,
                           std::function<void()> open) {
  Button b;
  b.label = label;
  b.icon = icon;
  b.action = [open] {
    open();
    return MenuCommand{};
  };
  b.panel = kBrowser;
  b.nav = true;
  b.on = chosen;
  b.part = PartKind::List, b.look = static_cast<int>(place ? ListLook::NavPlace : ListLook::NavSection);
  b.dimInk = place && !chosen;
  b.x = kNavLeft + (place ? kNavIndent : 0);
  b.y = y;
  b.w = kNavWidth - (place ? kNavIndent : 0);
  b.h = place ? kPlaceRowH : kNavRowH;
  b.fontSize = place ? kit::kPlaceSize : kit::kNavSize;
  b.radius = kit::kCorner;
  buttons_.push_back(b);
  return buttons_.back();
}

double Menu::Impl::layoutShortcuts(double y, const std::vector<const Places::Place*>& places, int capacity) {
  const Strings& t = text();
  const bool folder = page_ == Page::Files;
  constexpr double x = kNavLeft, w = kNavWidth;
  const bool network = folder && remote::isRemote(directory()) && placeOf(directory()) < 0;
  Button& explorer = navRow(t.fileExplorer, Icon::Folder,
                            folder && placeOf(directory()) < 0 && !network, y, false,
                            [this] { showFileBrowser(); });
  if (navigation_.places.ready()) {
    // Edit places: a gear at the heading's end, shown only while pointing at it.
    explorer.inner = kNavRowH;
    Button& edit = addRound(Icon::Settings, t.places.edit, [this] {
      showPage(Page::Places);
      return MenuCommand{};
    }, x + w - 4 - kNavButton, y + (kNavRowH - kNavButton) / 2, kNavButton);
    edit.panel = kBrowser;
    edit.bare = true;
    edit.hoverOnly = true;
    edit.iconSize = 24;
  }
  y += kNavRowH + kit::kSpacePiece;
  const int count = static_cast<int>(places.size());
  constexpr double step = kPlaceRowH + kit::kSpacePiece;
  const int shown = NavSource::pager(*this, y + (capacity - 1) * step, navigation_.placeOffset,
                                     capacity, count, true);
  const double bottom = y + std::min(capacity, count) * step;
  for (int i = navigation_.placeOffset; i < std::min(navigation_.placeOffset + shown, count); ++i) {
    const Places::Place& place = *places[i];
    Button& shortcut = navRow(place.label, placeIcon(place.kind), folder && directory() == place.path,
                              y, true, [this, path = place.path] { openPlace(path); });
    shortcut.tooltip = place.path;
    shortcut.disabled = !place.available;
    if (offline_ && offline_->serverDown(place.path)) {
      shortcut.crossed = true;
      shortcut.tooltip += std::string("\n") + t.offline.serverDown;
    }
    if (place.pinned) {
      // Its pin unpins it, and stays usable while the place is unavailable.
      shortcut.inner = kPlaceRowH;
      constexpr double pin = 40;
      Button& unpin = addRound(Icon::Pin, t.unpinFolder,
                               [this, path = place.path] {
                                 navigation_.places.togglePin(path);
                                 refreshPlaces();
                                 return MenuCommand{};
                               }, x + w - 4 - pin, y + (kPlaceRowH - pin) / 2, pin);
      unpin.panel = kBrowser;
      unpin.bare = true;
      unpin.part = PartKind::List, unpin.look = static_cast<int>(ListLook::PlacePin);
      unpin.iconSize = 22;
      unpin.tooltip = place.path + "\n";
      if (!place.available) unpin.tooltip += std::string(t.folderUnavailable) + "\n";
      unpin.tooltip += t.unpinFolder;
    }
    y += step;
  }
  return bottom;
}

void Menu::Impl::layoutNavigation() {
  const Strings& t = text();
  constexpr double x = kNavLeft, w = kNavWidth;
  constexpr double settingsY = kBrowserHeight - kNavTop - kNavRowH;
  constexpr double row = kNavRowH + kit::kSpacePiece, small = kPlaceRowH + kit::kSpacePiece;
  constexpr double rule = kit::kSpaceTight + kNavRuleH + 12;
  const bool network = page_ == Page::Files && remote::isRemote(directory()) && placeOf(directory()) < 0;
  auto& nav = navigation_;
  std::vector<const Places::Place*> places;
  for (const auto& place : nav.places.places())
    if (!place.hidden) places.push_back(&place);
  std::vector<NavSource> sources;
  if (view_.relay) sources.push_back(RelayPages::source(*this));
  if (stash_) sources.push_back(StashPages::source(*this));
  MovieTvPages::sources(*this, sources);
  const bool card = !stash_ && view_.stash->card;
  const double bottom = settingsY - 12 - (card ? 136 : 0);
  const double fixed = kNavTop + rule + (3 + bool(offline_)) * row;
  // Leave room for subpages and their own pager even with many servers.
  const int limit = static_cast<int>((bottom - fixed - 3 * small) / row);
  const int total = static_cast<int>(sources.size());
  if (page_ == Page::Files) nav.filesLast = true;
  size_t largest = 0;
  for (int i = 0; i < total; ++i) {
    const auto& s = sources[i];
    largest = std::max(largest, s.pages.size() - 1);
    for (size_t j = 0; j < s.pages.size(); ++j) {
      const auto& page = s.pages[j];
      if (page.selected) {
        if (nav.filesLast || nav.lastSource != s.id || nav.lastPage[s.id] != page.id) {
          nav.sourceOffset = i;
          nav.pageOffset = j ? static_cast<int>(j) - 1 : 0;
        }
        nav.lastSource = s.id;
        nav.filesLast = false;
        nav.lastPage[s.id] = page.id;
      }
    }
  }
  if (nav.lastSource && std::none_of(sources.begin(), sources.end(),
                                     [&](const NavSource& s) { return nav.lastSource == s.id; }))
    nav.lastSource.reset();
  if (page_ != Page::Sources && !nav.lastSource && !sources.empty()) nav.lastSource = sources.front().id;
  const int count = NavSource::pager(*this, bottom - kNavButton, nav.sourceOffset, limit, total);
  const int room = static_cast<int>((bottom + kit::kSpacePiece - fixed - std::min(total, limit) * row) / small);
  const bool together = places.size() + largest <= static_cast<size_t>(room);
  const bool showPlaces = together || nav.filesLast || sources.empty();
  double y = kNavTop;
  if (showPlaces)
    y = layoutShortcuts(y, places, std::min(kNavPlaces, room));
  else {
    navRow(t.fileExplorer, Icon::Folder, false, y, false, [this] { showFileBrowser(); });
    y += row;
  }
  y += kit::kSpaceTight;
  navigation_.lineY = y;
  y += kNavRuleH + 12;
  Button& servers = navRow(t.network.nav, Icon::Globe, page_ == Page::Network || network, y, false,
                           [this] { showNetwork(); });
  if (offline_ && offline_->allServersDown()) {
    servers.crossed = true;
    servers.tooltip = t.offline.serverDown;
  }
  y += kNavRowH + kit::kSpacePiece;
  navRow(t.library, Icon::Library, page_ == Page::Library, y, false, [this] { showLibrary(); });
  y += kNavRowH + kit::kSpacePiece;
  if (offline_) {
    const int toGo = offline_->toGo();
    navRow(t.offline.nav, Icon::Download, page_ == Page::Offline, y, false,
           [this] { showOffline(); }).badge = toGo > 0 ? stashNumber(toGo) : "";
    y += kNavRowH + kit::kSpacePiece;
  }
  navRow(t.settings, Icon::Settings, settingsShown(), settingsY, false,
         [this] { showPage(Page::Settings); });
  navigation_.stashCardY.reset();
  if (card) StashPages::layoutCard(*this, x, w, settingsY - 12);
  for (int i = nav.sourceOffset; i < std::min(nav.sourceOffset + count, total); ++i) {
    const auto& s = sources[i];
    const bool expanded = (together || !showPlaces) && nav.lastSource == s.id;
    if (s.id == "relay") relay_->children = expanded && s.pages.size() > 1;
    s.draw(*this, y, expanded ? room - (showPlaces ? static_cast<int>(places.size()) : 0) : 0);
  }
}

// Which of the navigation's places is this folder, -1 if none (or hidden).
int Menu::Impl::placeOf(const std::string& path) const {
  const auto& places = navigation_.places.places();
  for (int i = 0; i < static_cast<int>(places.size()); ++i)
    if (places[i].path == path && !places[i].hidden) return i;
  return -1;
}

void Menu::Impl::openPlace(const std::string& path) {
  // Returning through the same place resumes its subfolder. Within Files,
  // the shortcut still goes straight to the place itself.
  const fs::path relative = fs::path(directory()).lexically_relative(path);
  if (page_ != Page::Files && !relative.empty() && *relative.begin() != "..") {
    showFileBrowser();
    return;
  }
  files_.kind = FileKind::Video;
  openDirectory(path);
  showPage(Page::Files);
}

// Looks for the navigation's places again (on a worker thread).
void Menu::Impl::refreshPlaces() {
  const Strings& t = text();
  navigation_.places.refresh({}, {t.placeHome, t.placeVideos, t.placeFileSystem, t.drives.card,
                       t.drives.usbDrive, t.drives.drive});
}

void Menu::Impl::pinsChanged() {
  std::vector<std::string> pins;
  for (const Places::Place& place : navigation_.places.places())
    if (place.pinned) pins.push_back(place.path);
  if (!index_ || pins == indexPins_) return;
  indexPins_ = pins;
  index_->setPins(pins);
}

void Menu::Impl::drivesChanged(const std::vector<std::string>& removed) {
  refreshPlaces();
  if (setup_) SetupPages::drivesChanged(*this, removed);
  const std::string& dir = directory();
  for (const std::string& point : removed) {
    if (dir != point && dir.rfind(point + "/", 0) != 0) continue;
    const char* home = std::getenv("HOME");
    openDirectory(dir, {home ? home : "/"});  // no longer there: home instead
    break;
  }
}
