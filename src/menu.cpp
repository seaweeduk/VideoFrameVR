// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_internal.h"
#include "menu_info.h"
#include "menu_style.h"

#include "menu_relay.h"
#include "menu_movietv.h"
#include "menu_controls.h"
#include "menu_setup.h"
#include "menu_stash.h"
#include "menu_stash_covers.h"
#include "thumbnailer.h"

#include <pango/pangocairo.h>

#include <algorithm>
#include <ctime>

namespace {

// Whether the menu shows these tracks alike: everything about them it shows.
bool sameTracks(const std::vector<Track>& a, const std::vector<Track>& b) {
  return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const Track& x, const Track& y) {
    return x.id == y.id && x.type == y.type && x.selected == y.selected && x.title == y.title &&
           x.lang == y.lang && x.codec == y.codec && x.profile == y.profile && x.bitrate == y.bitrate;
  });
}

// What Media servers and the "Use Stash?" card show of the media
// server's setup: a server let go of (Stash off) redraws nothing else.
auto stashShown(const StashSettings& s) {
  return std::tie(s.card, s.enabled, s.kind, s.url, s.apiKey, s.folders, s.covers, s.titles,
                  s.malePerformers, s.writeBack);
}

}  // namespace

Menu::Menu() : impl_(std::make_unique<Impl>()) {}

Menu::~Menu() = default;

// The interface: each call is Impl's of the same name.
bool Menu::init(Uploader& uploader) { return impl_->init(uploader); }
bool Menu::init() { return impl_->init(); }
void Menu::setThumbnailer(Thumbnailer* thumbnailer) { impl_->setThumbnailer(thumbnailer); }
void Menu::setFolderMemory(FolderMemory* folders) { impl_->setFolderMemory(folders); }
void Menu::setServices(const MenuServices& services) { impl_->setServices(services); }
void Menu::setLibraryIndex(LibraryIndex* index) { impl_->setLibraryIndex(index); }
void Menu::setStash(Stash* stash) { impl_->setStash(stash); }
bool Menu::listNeighbor(const std::string& path, int step, std::string& next, const PlayOrder& order) {
  return impl_->listNeighbor(path, step, next, order);
}
void Menu::setStartDirectory(const std::string& dir) { impl_->setStartDirectory(dir); }
const std::string& Menu::directory() const { return impl_->directory(); }
void Menu::setGallery(bool gallery) { impl_->setGallery(gallery); }
bool Menu::gallery() const { return impl_->gallery(); }
void Menu::setVideoSection(VideoSection section) { impl_->setVideoSection(section); }
VideoSection Menu::videoSection() const { return impl_->videoSection(); }
void Menu::update(const MenuView& view) { impl_->update(view); }
MenuView& Menu::nextView() { return impl_->nextView(); }
void Menu::setPointer(int panel, float u, float v) { impl_->setPointer(panel, u, v); }
MenuCommand Menu::click() { return impl_->click(); }
Feel Menu::takeFeel() { return impl_->takeFeel(); }
MenuCommand Menu::drag(bool held) { return impl_->drag(held); }
void Menu::cancelDrag() { impl_->cancelDrag(); }
MenuCommand::Type Menu::draggingSlider() const { return impl_->draggingSlider(); }
bool Menu::dragging() const { return impl_->dragging(); }
void Menu::scroll(double rows) { impl_->scroll(rows); }
std::optional<ValueRow> Menu::pointedRow() const { return impl_->pointedRow(); }
MenuCommand Menu::stepValue(int steps) { return impl_->stepValue(steps); }
bool Menu::seekHover(double& fraction) const { return impl_->seekHover(fraction); }
void Menu::seekBarPoint(double fraction, float& u, float& v) const { impl_->seekBarPoint(fraction, u, v); }
bool Menu::clearRatingAtPointer() { return impl_->clearRatingAtPointer(); }
void Menu::stepRating(const std::string& file, int halves) { impl_->stepRating(file, halves); }
void Menu::showFileBrowser() { impl_->showFileBrowser(); }
void Menu::showMainPage() { impl_->showMainPage(); }
void Menu::showSettings() { impl_->showSettings(); }
void Menu::showUpdate() { impl_->showUpdate(); }
bool Menu::askRelayUpdates() { return impl_->askRelayUpdates(); }
void Menu::showDecoderBusy() { impl_->showDecoderBusy(); }
void Menu::closeDecoderBusy() { impl_->closeDecoderBusy(); }
void Menu::showGpuMemoryWarning() { impl_->showGpuMemoryWarning(); }
void Menu::closeGpuMemoryWarning() { impl_->closeGpuMemoryWarning(); }
void Menu::showLibraryWarning() { impl_->showLibraryWarning(); }
void Menu::showUpdateSteamos() { impl_->showUpdateSteamos(); }
void Menu::showWhatsNew(std::vector<ReleaseNotes> releases, const std::string& from, const std::string& to) {
  impl_->showWhatsNew(std::move(releases), from, to);
}
bool Menu::whatsNewOpen() const { return impl_->whatsNewOpen(); }
bool Menu::dialogOpen() const { return impl_->dialogOpen(); }
void Menu::showPlayedFrom() { impl_->showPlayedFrom(); }
void Menu::languageChanged() { impl_->languageChanged(); }
bool Menu::startSetup(bool holdWrites, const std::vector<std::string>& places) {
  return impl_->startSetup(holdWrites, places);
}
std::unique_ptr<CairoCanvas> Menu::endSetup(bool finished) { return impl_->endSetup(finished); }
bool Menu::setupRunning() const { return impl_->setupRunning(); }
bool Menu::pinPageShown() const { return impl_->pinPageShown(); }
bool Menu::settingsShown() const { return impl_->settingsPageShown(); }
bool Menu::relaySettingsShown() const { return impl_->relaySettingsShown(); }
bool Menu::relayShown() const { return impl_->relayPageShown(); }
bool Menu::setupShowsControls() const { return impl_->setupShowsControls(); }
void Menu::setSetupController(bool tracked) { impl_->setSetupController(tracked); }
void Menu::setSetupControls(const ControllerBindings& bindings) { impl_->setSetupControls(bindings); }
void Menu::setSetupHeld(uint32_t held) { impl_->setSetupHeld(held); }
void Menu::setControlsHeld(const uint32_t held[2], uint8_t lost) { impl_->setControlsHeld(held, lost); }
bool Menu::recordingGesture() const { return impl_->recordingGesture(); }
void Menu::stopRecordingGesture() { impl_->stopRecordingGesture(); }
bool Menu::setupScrolls() const { return impl_->setupScrolls(); }
void Menu::findStashFolders(bool on, std::vector<std::string> places) {
  impl_->findStashFolders(on, std::move(places));
}
void Menu::stashSetUp(const StashSettings& setup) { impl_->stashSetUp(setup); }
const Texture* Menu::setupCue(SetupCue cue, int& width, int& height) {
  return impl_->setupCue(cue, width, height);
}
void Menu::setHintBindings(const ControllerBindings& bindings) { impl_->setHintBindings(bindings); }
const Texture* Menu::drawHint(Hint hint, int& width, int& height) {
  return impl_->drawHint(hint, width, height);
}
void Menu::drawNotice(cairo_t* cr, double w, double h, NoticeIcon icon, const std::string& text,
                      double drawn[4]) {
  impl_->drawNotice(cr, w, h, icon, text, drawn);
}
void Menu::drawRingNotice(cairo_t* cr, double w, double h, const RingNotice& ring, double drawn[4]) {
  impl_->drawRingNotice(cr, w, h, ring, drawn);
}
bool Menu::pointingAtLongList(int& page) const { return impl_->pointingAtLongList(page); }
bool Menu::pointingAtVolume() const { return impl_->pointingAtVolume(); }
Menu::IntroPiece Menu::setupIntroPiece(IntroLayer layer) { return impl_->setupIntroPiece(layer); }
void Menu::dropSetupIntro() { impl_->dropSetupIntro(); }
void Menu::drivesChanged(const std::vector<std::string>& removed) { impl_->drivesChanged(removed); }
bool Menu::canRequestDelete(const std::string& file) const { return impl_->canRequestDelete(file); }
MenuView::Deletable Menu::deletable() const { return impl_->deletable(); }
MenuCommand Menu::requestDelete() { return impl_->requestDelete(); }
void Menu::askDelete(const DeleteInfo& info) { impl_->askDelete(info); }
void Menu::cancelDelete() { impl_->cancelDelete(); }
void Menu::showDeleteError(const std::string& error) { impl_->showDeleteError(error); }
void Menu::deleteEnded(const std::string& error, const std::string& note) { impl_->deleteEnded(error, note); }
bool Menu::listOpen() const { return impl_->listOpen(); }
bool Menu::textInputActive() const { return impl_->textInputActive(); }
void Menu::typeText(const std::string& utf8) { impl_->typeText(utf8); }
void Menu::backspace() { impl_->backspace(); }
void Menu::moveCursor(int chars) { impl_->moveCursor(chars); }
MenuCommand Menu::submitText() { return impl_->submitText(); }
MenuCommand Menu::takeCommand() { return impl_->takeCommand(); }
void Menu::stopEditing() { impl_->stopEditing(); }
void Menu::setKeyboardLayout(const std::string& active, const std::string& other) {
  impl_->setKeyboardLayout(active, other);
}
bool Menu::panelShown(PanelId panel) const { return impl_->panelShown(panel); }
bool Menu::pickingColor() const { return impl_->pickingColor(); }
bool Menu::browserReady() const { return impl_->browserReady(); }
void Menu::shownRows(int panel, int& first, int& end) const { impl_->shownRows(panel, first, end); }
void Menu::shownColumns(int panel, int& first, int& end) const { impl_->shownColumns(panel, first, end); }
const Texture* Menu::texture(PanelId panel) { return impl_->texture(panel); }
Vec3 Menu::panelLight() const { return impl_->panelLight(); }
void Menu::draw(PanelId panel, cairo_t* cr) { impl_->draw(panel, cr); }
bool Menu::working() const { return impl_->working(); }
bool Menu::pointedButton() const { return impl_->pointedButton(); }
bool Menu::hoverLook(PanelId panel, PanelHover& look) const { return impl_->hoverLook(panel, look); }
void Menu::easeHover(double now, double at) { impl_->easeHover(now, at); }
void Menu::menuClosed() { impl_->menuClosed(); }
double Menu::heldFade() const { return impl_->heldFade(); }
bool Menu::listFade(int edge, const CurvedPanel& on, CurvedPanel& part, const Texture*& texture) {
  return impl_->listFade(edge, on, part, texture);
}

Menu::Impl::Impl() {
  viewCopies_.point(view_);
}

Menu::Impl::~Impl() {
  for (Frame* f : {&browserFrame_, &stripFrame_})
    if (f->surface) cairo_surface_destroy(f->surface);
  for (const auto& star : starImages_) cairo_surface_destroy(star.second);
  for (const auto& layout : textLayouts_) g_object_unref(layout.second);
}

bool Menu::Impl::init(Uploader& uploader) {
  uploader_ = &uploader;
  return init();
}

bool Menu::Impl::init() {
  refreshPlaces();
  return initCanvas(canvases_[kMain], kMainWidth, kMainHeight, menu_geometry::kRasterScale) &&
         initCanvas(canvases_[kBrowser], kBrowserWidth, kBrowserHeight, menu_geometry::kRasterScale, true);
}

bool Menu::Impl::initCanvas(CairoCanvas& canvas, int width, int height, float scale, bool scrolls) {
  return uploader_ ? canvas.init(*uploader_, width, height, scale, scrolls) : canvas.init(width, height, scale);
}

void Menu::Impl::draw(PanelId panel, cairo_t* cr) {
  if (panel == kSetup && !setup_) return;
  if (panel == kSetup)
    SetupPages::draw(*this, cr);
  else if (panel == kMain)
    drawMain(cr);
  else
    drawBrowser(cr);
}

bool Menu::Impl::working() const {
  if (!navigation_.places.ready() || navigation_.places.looking() || files_.listing.reading() || network_.discovery.scanning()) return true;
  if ((controls_ && controls_->loading.running()) || (hints_ && hints_->loading.running())) return true;
  if (!setup_) return false;
  if (setup_->controls.loading.running()) return true;
  if (!setup_->folders) return false;
  if (setup_->folders->finding.running()) return true;
  for (const auto& [path, folder] : setup_->folders->folders)
    if (std::holds_alternative<SetupFolders::Reading>(folder)) return true;
  return false;
}

void Menu::Impl::languageChanged() {
  dirty_ = true;
  if (setup_) setup_->cuesDrawn = false;
  refreshPlaces();
  if (!stashMenu_) return;
  // Rails and similar-scene reasons keep translated text between redraws.
  stashMenu_->stale = stashMenu_->fullStale = true;
  stashMenu_->performers.stale = true;
  stashMenu_->sceneTab.similar.madeFor.reset();
  StashPages::staleHome(*this);
  StashPages::staleStudios(*this);
}

// What update() found changed in the new view, for the steps after it.
struct Menu::Impl::ViewChanges {
  Accent accent;
  bool ticked, playing, changed;
};

Menu::Impl::ViewChanges Menu::Impl::compareView(const MenuView& view) {
  // A new colour redraws the whole menu; dragging a colour slider does that
  // at most ten times a second (the last value always arrives).
  Accent accent = view.accent;
  if (accent != view_.accent) {
    const auto now = std::chrono::steady_clock::now();
    const MenuCommand::Type slider = draggingSlider();
    const bool dragging = slider == MenuCommand::SetAccentHue || slider == MenuCommand::SetAccentBrightness ||
                          slider == MenuCommand::SetAccentSaturation;
    if (dragging && now - accentChanged_ < std::chrono::milliseconds(100)) accent = view_.accent;
    else accentChanged_ = now;
  }
  // Redraw for visible changes only; the time display has one-second steps.
  const PlaybackState& a = view.playback;
  const PlaybackState& b = view_.playback;
  // Playing on only changes the band, and the transport only the strip.
  // A live stream's band by its own seconds, and at its end (it says so).
  const LiveBand& la = view.liveBand;
  const LiveBand& lb = view_.liveBand;
  const auto second = [](const std::optional<double>& v) { return v ? static_cast<long>(*v) : -1L; };
  const bool ticked =
      static_cast<int>(a.position) != static_cast<int>(b.position) ||
      (view.showEndTime && (a.speed != b.speed || a.endReached != b.endReached)) ||
      (view.streaming && static_cast<int>(a.bufferedUntil) != static_cast<int>(b.bufferedUntil)) ||
      (view.live && (second(la.start) != second(lb.start) || second(la.end) != second(lb.end) ||
                     second(la.behind) != second(lb.behind) || la.ended != lb.ended));
  // ... as do the chapters replaced by as many others (their marks, their list)
  // and the loop's points (its part on the band, Loop part's button).
  const bool playing = a.paused != b.paused || std::abs(a.volume - b.volume) > 0.5 || a.muted != b.muted ||
                       a.chaptersRevision != b.chaptersRevision || a.loopStart != b.loopStart ||
                       a.loopEnd != b.loopEnd;
  // Its bar (pointed to seek) and Go to live come and go.
  const bool changed =
      view.movieTv->revision != view_.movieTv->revision ||
      la.start.has_value() != lb.start.has_value() || la.offer != lb.offer ||
      la.behind.has_value() != lb.behind.has_value() || la.ended != lb.ended ||
      (!view.live && std::abs(a.duration - b.duration) > 0.5) || a.title != b.title ||
      !sameTracks(a.tracks, b.tracks) ||
      view.format.projection != view_.format.projection ||
      view.format.stereo != view_.format.stereo ||
      static_cast<const MenuViewLayout&>(view) != view_ ||
      accent != view_.accent ||
      a.videoCodec != b.videoCodec ||
      a.pixelFormat != b.pixelFormat || a.fps != b.fps || a.audioCodec != b.audioCodec ||
      a.audioChannels != b.audioChannels || a.media.channels != b.media.channels ||
      a.media.sampleRate != b.media.sampleRate ||
      view.greenScreen.on != view_.greenScreen.on ||
      view.greenScreen.source != view_.greenScreen.source ||
      stashShown(*view.stash) != stashShown(*view_.stash) ||
      view.scripts.enabled != view_.scripts.enabled || view.scripts.address != view_.scripts.address ||
      a.chapters.size() != b.chapters.size() || a.chapter != b.chapter;
  return {accent, ticked, playing, changed};
}

void Menu::Impl::updateBeforeSwap(const MenuView& view, const Accent& accent, bool changed) {
  // These values change only their slider rows, not the strip or the page's layout.
  const auto& [brightness, contrast, saturation, balance, matchColour, matchBrightness, zoom,
               viewpoint, opacity, sharpen, audioOffsetMs, soundstageWidth, roomEffect, surroundDb, lfeDb,
               audioTrimMs, screen, subtitleSize, subtitleRaise,
               subtitleDistance, menuNearest, menuDistance, seatedEyeHeight, pointerHue, appFps,
               updateReceived] =
      static_cast<const MenuViewRows&>(view);
  if (brightness != view_.brightness) sliderChanged(MenuCommand::SetBrightness);
  if (contrast != view_.contrast) sliderChanged(MenuCommand::SetContrast);
  if (saturation != view_.saturation) sliderChanged(MenuCommand::SetSaturation);
  if (balance.warmth != view_.balance.warmth) sliderChanged(MenuCommand::SetWarmth);
  if (balance.tint != view_.balance.tint) sliderChanged(MenuCommand::SetTint);
  if (balance.exposure != view_.balance.exposure) sliderChanged(MenuCommand::SetExposure);
  if (matchColour != view_.matchColour) sliderChanged(MenuCommand::SetMatchColour);
  if (matchBrightness != view_.matchBrightness) sliderChanged(MenuCommand::SetMatchBrightness);
  if (zoom != view_.zoom) sliderChanged(MenuCommand::SetZoom);
  for (int a = 0; a < kViewAxes; ++a)
    if (viewpoint[a] != view_.viewpoint[a]) sliderChanged(viewpointCommand(static_cast<ViewAxis>(a)));
  if (opacity != view_.opacity) sliderChanged(MenuCommand::SetOpacity);
  if (sharpen != view_.sharpen) sliderChanged(MenuCommand::SetSharpen);
  if (audioOffsetMs != view_.audioOffsetMs) sliderChanged(MenuCommand::SetAudioOffset);
  if (soundstageWidth != view_.soundstageWidth) sliderChanged(MenuCommand::SetSoundstageWidth);
  if (roomEffect != view_.roomEffect) sliderChanged(MenuCommand::SetRoomEffect);
  if (surroundDb != view_.surroundDb) sliderChanged(MenuCommand::SetSurroundLevel);
  if (lfeDb != view_.lfeDb) sliderChanged(MenuCommand::SetLfeLevel);
  if (audioTrimMs != view_.audioTrimMs) sliderChanged(MenuCommand::SetVideoAudioTrim);
  if (screen.distanceCm != view_.screen.distanceCm) sliderChanged(MenuCommand::SetScreenDistance);
  if (screen.heightCm != view_.screen.heightCm) sliderChanged(MenuCommand::SetScreenHeight);
  if (screen.elevationCm != view_.screen.elevationCm) sliderChanged(MenuCommand::SetScreenElevation);
  if (screen.curvePercent != view_.screen.curvePercent) sliderChanged(MenuCommand::SetScreenCurve);
  const KeySliders &key = view.greenScreen.sliders(view.colourKey),
                   &keyWas = view_.greenScreen.sliders(view_.colourKey);
  if (key.strength != keyWas.strength) sliderChanged(MenuCommand::SetKeyStrength);
  if (key.softness != keyWas.softness) sliderChanged(MenuCommand::SetKeySoftness);
  if (key.spill != keyWas.spill) sliderChanged(MenuCommand::SetKeySpill);
  if (key.shrink != keyWas.shrink) sliderChanged(MenuCommand::SetKeyShrink);
  if (subtitleSize != view_.subtitleSize) sliderChanged(MenuCommand::SetSubtitleSize);
  if (subtitleRaise != view_.subtitleRaise) sliderChanged(MenuCommand::SetSubtitleRaise);
  if (subtitleDistance != view_.subtitleDistance) sliderChanged(MenuCommand::SetSubtitleDistance);
  if (menuNearest != view_.menuNearest) sliderChanged(MenuCommand::SetMenuNearest);
  if (menuDistance != view_.menuDistance) sliderChanged(MenuCommand::SetMenuDistance);
  if (seatedEyeHeight != view_.seatedEyeHeight) sliderChanged(MenuCommand::SetSeatedEyeHeight);
  if (pointerHue != view_.pointerHue) sliderChanged(MenuCommand::SetPointerHue);
  if (view.scripts.offsetMs != view_.scripts.offsetMs) sliderChanged(MenuCommand::SetScriptOffset);
  // One pushes the other along to keep their gap.
  if (view.scripts.rangeLow != view_.scripts.rangeLow || view.scripts.rangeHigh != view_.scripts.rangeHigh) {
    sliderChanged(MenuCommand::SetScriptRangeLow);
    sliderChanged(MenuCommand::SetScriptRangeHigh);
  }
  if (const auto pageUpdate = pageKind().update) pageUpdate(*this, view);
  updateControls(view);
  // The strip's Back and Forward show Skip's length.
  if (view.controls.skipSeconds != view_.controls.skipSeconds) stripDirty_ = true;
  if (library_ && (changed || library_->generation() != currentGeneration_)) {
    const VideoRecord current = library_->record(view.currentFile);
    if (current.rating != current_.rating || current.id != current_.id) stripDirty_ = true;
    current_ = current;
    currentGeneration_ = library_->generation();
  }
  if (appFps != view_.appFps) stripDirty_ = true;
  if (updateReceived != view_.updateReceived && dialog_ == Dialog::Update)
    browserChanged(dialogShown_.y, dialogShown_.y + dialogShown_.h, dialogShown_.x,
                   dialogShown_.x + dialogShown_.w);
  if (view.battery != view_.battery && strip_.batteryX)  // its own box, kept for it before Quit
    stripChanged(*strip_.batteryX - 4, strip::kTabsY - 4, *strip_.batteryX + batteryRoom() + 4,
                 strip::kTabsY + strip::kTabsH + 4);
  if (accent != view_.accent) {
    accent_ = accentColours(accent);
    finishes_.setAccent(accent_);
  }
}

void Menu::Impl::commitView(const MenuView& view, const Accent& accent, bool changed, bool playing, bool ticked) {
  const AppLockView lockWas = view_.appLock;
  // An editor can finish between snapshots. Select the new setup only once
  // it is in the list, including when discovery found another kind.
  if (settingsPageShown() && settingsPages_.section == SettingsSection::MediaServers &&
      settingsPages_.panel == SettingsPanel::Sections && view.stash->enabled && !view.stash->url.empty() &&
      (view.stash->kind != view_.stash->kind || view_.stash->url.empty() || !view_.stash->enabled))
    settingsPages_.servers.manage(view.stash->kind);
  // Hidden items shown or left out: the item in view stays there.
  const bool relist = view.showHiddenItems != view_.showHiddenItems;
  const bool library = page_ == Page::Library, keepPlace = relist && (library || page_ == Page::Files);
  const int columns = library ? (gallery_ ? kGalleryColumns : 1) : folderColumns();
  ListPlace place;
  if (keepPlace) place = listPlace(library ? libraryPaths() : listedPaths(), columns);
  if (&view == &nextView_) std::swap(view_, nextView_);
  else view_ = view;
  if (relist) libraryPage_.listStale = true;
  if (keepPlace) scrollToPlace(place, library ? libraryPaths() : listedPaths(), columns);
  viewCopies_.take(view_);
  view_.accent = accent;
  followAppLock(lockWas);
  if (view_.opening && !setup_ && !pinPageShown() && dialog_ == Dialog::None) {
    cancelDrag();
    dropListPress();  // cancelDrag lets a list glide
    keyboard_.keyDown.reset();
    closeKeyPopup();
    cancelOpenArmed_ = false;
    openDialog(Dialog::Opening, "");
  } else if (!view_.opening && dialog_ == Dialog::Opening) {
    closeDialog();
  }
  // This video goes with the video (changed: the page is laid out again).
  if (view_.currentFile.empty() && settingsPages_.videoSection == VideoSection::ThisVideo)
    settingsPages_.videoSection = VideoSection::Display;
  if (changed) dirty_ = true;
  if (playing) stripDirty_ = true;
  if (ticked && strip_.bandTick == Strip::BandTick::None) strip_.bandTick = Strip::BandTick::Second;
  // The strip's clock.
  const long minute = static_cast<long>(std::time(nullptr) / 60);
  if (minute != strip_.clockMinute) {
    strip_.clockMinute = minute;
    strip_.clockTicked = true;
  }
}

void Menu::Impl::advanceBackgroundWork() {
  // New thumbnails only matter while the file browser shows them. They are
  // drawn in batches: each redraw of the browser costs a little.
  const bool newThumbnails = thumbnailer_ && thumbnailer_->update();
  if (newThumbnails && pageIs(PageKind::kThumbnails)) thumbnailsPending_ = true;
  if (setup_) SetupPages::update(*this);
  if (stashCovers_) updateStash();
  RelayPages::advance(*this);
  if (thumbnailsPending_ && !bands_) {
    // Batched: all of the list at most every 0.7 s, where it can't tell
    // which pictures changed. A page being drawn in bands is compared once
    // published: until then its pictures stay as its bands drew them (pictureOf()).
    const double now = steadySeconds();
    if (now - lastThumbnailRedraw_ > (picturesAlone() ? 0.2 : 0.7)) {
      thumbnailsPending_ = false;
      lastThumbnailRedraw_ = now;
      if (!picturesChanged()) browserChanged(list_.top - 4, list_.bottom + 4);  // only the list shows them
    }
  }
  if (stash_) StashPages::update(*this);  // its catalog, status and settings
  if (stashMenu_) StashPages::updateSignIn(*this);  // the server editor's, set up or not
  // New pictures and downloads moving on ask a hidden browser for nothing:
  // what its texture shows is no longer known.
  if (!panelShown(kBrowser) &&
      (newThumbnails || (stashCovers_ && stashCovers_->stash().imagesArrived()) ||
       (offline_ && offline_->generation() != downloads_.generation)))
    published_.forget();
  if (offline_ && offline_->generation() != downloads_.generation) {
    downloads_.generation = offline_->generation();
    offlineChanged();
  }

  if (navigation_.places.poll()) {
    if (services_.appLock)
      for (const Places::Place& p : navigation_.places.places()) services_.appLock->alias(p.path, p.target);
    browserChanged();
    pinsChanged();
  }
  updateNetwork();
  updateStashFolders();
}

void Menu::Impl::pollFoldersAndLibrary() {
  if (std::string path; files_.download.take(path) && page_ == Page::Files) {
    if (path.empty()) refreshDirectory();
    else queueCommand(openVideo(path));
  }
  // A folder read in the background: its entries, later their dates and sizes.
  const bool reading = files_.listing.reading();
  const bool read = files_.listing.poll();
  if (read && services_.appLock) services_.appLock->alias(directory(), files_.listing.target());
  if (read && hides(directory())) {
    openDirectory(directory());  // a link led into a hidden folder
  } else if (read) {
    // A folder's videos, once their sizes and dates are known, also go into
    // the library's index (if it is under a pin).
    const auto& entries = files_.listing.entries();
    if (index_ && files_.kind == FileKind::Video && !files_.listing.unavailable() &&
        std::none_of(entries.begin(), entries.end(), [](const FolderListing::Entry& e) {
          return !e.directory && e.modified == 0;
        }))
      index_->listed(directory(), entries);
    if (thumbnailer_ && remote::isRemote(directory())) thumbnailer_->listed(entries);
    lookUpRecords();
    arrangeByRecords();
    keepFolderOrder();
    if (reading) {
      folderRead();
      smbFolderRead();
    } else {
      browserChanged();
    }
  } else if (library_ && library_->generation() != files_.recordsGeneration) {
    // Ratings and plays changed (or files were found again): shown at once,
    // in the same order.
    const std::vector<VideoRecord> before = std::move(files_.records);
    lookUpRecords();
    if (page_ == Page::Files) recordsChanged(before);
  }
  // Pinned: files found or gone, progress and changes to their records.
  std::vector<std::string> found, gone;
  if (index_ && index_->poll(found, gone)) libraryFilesChanged(found, gone);
  if (page_ == Page::Library) {
    std::string status = libraryStatus();
    if (status != libraryPage_.status) {
      libraryPage_.status = std::move(status);
      dirty_ = true;
    }
    updateLibraryFirstSync();
  }
  if (page_ == Page::Library && library_ && library_->generation() != libraryPage_.generation) {
    refreshLibraryRecords();
    browserChanged();
  }
}

void Menu::Impl::update(const MenuView& view) {
  const auto [accent, ticked, playing, changed] = compareView(view);
  updateBeforeSwap(view, accent, changed);
  MovieTvPages::advance(*this, view);
  commitView(view, accent, changed, playing, ticked);
  // Before any input: a click's step is ahead of this view until the next one.
  if (!setup_ && settingsPageShown() && settingsPages_.section == SettingsSection::MediaServers)
    MovieTvPages::Login::sync(*this, *view_.movieTv);
  advanceBackgroundWork();
  pollFoldersAndLibrary();
}

void Menu::Impl::updateVideoSettings(const MenuView& view) {
  // The eye size can change while playing (a later Auto resolution, or
  // --resolution-cycle, or the Resolution slider, which redraws nothing
  // itself): only the video settings page shows it.
  if (settingsPages_.videoSection == VideoSection::Display) {
    const ResolutionStatus status = resolutionStatus(view);
    const ResolutionStatus was = resolutionStatus(view_);
    if (status != was || view.videoResolution != view_.videoResolution ||
        view.videoResolutionEffective != view_.videoResolutionEffective ||
        view.resolutionOverride != view_.resolutionOverride ||
        view.resolutionNotice != view_.resolutionNotice) {
      // Its note coming or going, or taking a line more or less, moves the
      // rows under it, so all of the page is drawn again; a new text in it
      // only its own rows.
      const int lines = resolutionNoteLines(view);
      if (lines != resolutionNoteLines(view_))
        browserChanged();
      else
        sliderChanged(MenuCommand::SetVideoResolution, kit::kRowStep + lines * kit::kNoteLine);
    }
  }
  if (settingsPages_.videoSection == VideoSection::Display && view.antiShimmer != view_.antiShimmer)
    browserChanged();
  // The presets: only Video settings' Display shows them. Which one is
  // lit changes only their group (unless the list is open); a new listing
  // also the list, or the name being typed's check.
  const bool lit = view.performancePreset != view_.performancePreset ||
                   view.userPresetShown != view_.userPresetShown;
  if (view.userPresetsListed != view_.userPresetsListed ||
      (lit && openList_.is(Dropdown::Presets)))
    browserChanged();
  else if (lit && settingsPages_.presetBox[2] > 0)
    browserChanged(settingsPages_.presetBox[1] - 4, settingsPages_.presetBox[1] + settingsPages_.presetBox[3] + 4, settingsPages_.presetBox[0] - 4,
                   settingsPages_.presetBox[0] + settingsPages_.presetBox[2] + 4);
}
