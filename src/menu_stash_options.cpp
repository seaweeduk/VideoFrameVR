// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_parts.h"
#include "menu_stash.h"
#include "stash.h"

#include <algorithm>

void StashPages::pages(DialogLayout& box, size_t first, size_t perPage, size_t count,
                       std::function<void(size_t)> show) {
  if (count <= perPage) return;
  auto turn = [show](size_t start) {
    return [show, start] { show(start); return MenuCommand{}; };
  };
  const auto& t = strings().subtitleSearch;
  auto prev = box.besideButton(t.previous, turn(first >= perPage ? first - perPage : 0));
  auto next = box.besideButton(t.next, turn(first + perPage), prev.x + prev.w + kit::kSpaceTight);
  prev.disabled = !first;
  next.disabled = first + perPage >= count;
  box.beside(prev);
  box.beside(next);
}

void StashPages::optionRow(Impl& m, DialogLayout& box, const std::string& text, const Action& action,
                           const std::string& folder) {
  auto b = box.besideButton(action.label.c_str(), action.action);
  b.tooltip = action.tooltip;
  b.selected = action.primary;
  const double h = folder.empty() ? 80 : 108;
  box.room(h, [&m, b = std::move(b), text, folder, h](double x, double y, double w) mutable {
    b.panel = kBrowser;
    b.popup = true;
    b.x = x + w - b.w;
    b.y = y + (h - b.h) / 2;
    if (folder.empty()) {
      const double width = b.x - x - kit::kSpace;
      const int lines = m.wrappedLines(text, width, 24, 2);
      m.addLabel(x, y + (h - 36 * lines) / 2, width, 36, text, 24, true, lines).popup = true;
    } else {
      auto& icon = m.addRound(Icon::Folder, b.tooltip, b.action, x, b.y, b.h);
      icon.panel = kBrowser;
      icon.popup = icon.bare = icon.dimInk = true;
      x += b.h + kit::kSpace;
      const double width = b.x - x - kit::kSpace;
      auto& target = m.addRound(Icon::None, b.tooltip, b.action, x, y, h);
      target.panel = kBrowser;
      target.popup = target.bare = true;
      target.radius = kit::kCorner;
      target.w = width;
      m.addLabel(x, y + (text.empty() ? 34 : 14), width, 40, folder, 28).popup = true;
      if (!text.empty()) m.addLabel(x, y + 56, width, 36, text, 24, true).popup = true;
    }
    m.buttons_.push_back(std::move(b));
  });
}

void StashPages::layoutOptions(Impl& m) {
  const auto& saved = *m.view_.stash;
  if (!saved.enabled || !m.stash_) return m.closeDialog();
  const auto& t = strings();
  const auto& wb = t.stashWriteBack;
  auto close = [&m] { m.closeDialog(); return MenuCommand{}; };
  DialogLayout box(m, 800);
  const char* heading = m.dialog_ == Dialog::StashDisplay ? t.stashSetup.display
                        : m.dialog_ == Dialog::StashFolders ? t.stash.folders : wb.group;
  box.title(heading, mediaServerIcon(m.view_.stash->kind), close);
  box.room(10);
  box.button(m.textButton(t.done, Icon::None, close, true));

  auto toggle = [&](const char* label, bool on, MenuCommand::Type type, const char* tip = "") {
    box.room(96, [&m, label, on, type, tip](double x, double y, double w) {
      auto& b = m.addSwitch(x - kit::kSpace, y, w + 2 * kit::kSpace, 96, label, on, command(type));
      b.popup = true;
      b.lines = 2;
      b.tooltip = tip;
    });
  };
  if (m.dialog_ == Dialog::StashDisplay) {
    toggle(t.stash.covers, saved.covers, MenuCommand::ToggleStashCovers);
    toggle(t.stash.titles, saved.titles, MenuCommand::ToggleStashTitles);
    toggle(t.stash.malePerformers, saved.malePerformers, MenuCommand::ToggleStashMalePerformers);
    return;
  }

  if (m.dialog_ == Dialog::StashSend) {
    const bool basic = mediaServer(saved.kind).abilities().ratingsAndWatchedOnly();
    toggle(basic ? wb.toggleBasic : wb.toggle, saved.writeBack, MenuCommand::ToggleStashWriteBack,
           basic ? wb.tipToggleBasic : wb.tipToggle);
    box.line(basic ? wb.hintBasic : wb.hint, DialogLayout::Ink::Dim, 8);
    if (!saved.writeBack) return;
    box.line(settingsShown(m).writeBackLine, DialogLayout::Ink::Strong, 5);
    optionRow(m, box, wb.title, {t.movieTv.review, wb.tipSendAll, [&m] {
      state(m).previewStart.reset();
      m.stash_->planSend();
      m.openDialog(Dialog::StashReview, "");
      return MenuCommand{};
    }});
    return;
  }

  const auto& tf = t.stashFolders;
  auto shown = settingsShown(m);
  shownFolders(m, shown);
  box.line(t.stash.foldersHint);
  box.line(shown.counts, DialogLayout::Ink::Strong);
  if (shown.folders.empty() && shown.counts.empty()) box.line(shown.state);
  constexpr size_t page = 2;
  auto& first = state(m).firstFolder;
  if (!shown.folders.empty() && first >= shown.folders.size()) first = 0;
  const size_t end = std::min(first + page, shown.folders.size());
  for (size_t i = first; i < end; ++i) {
    const auto& f = shown.folders[i];
    auto choose = [&m, folder = f.folder] {
      m.closeDialog();
      m.chooseStashFolder(folder);
      return MenuCommand{};
    };
    const auto& name = f.name.empty() ? f.folder : f.name;
    optionRow(m, box, f.here.empty() ? f.fromServer : f.here,
              {f.here.empty() ? tf.choose : tf.change, f.tooltip, choose}, name.empty() ? tf.otherFiles : name);
    for (const auto& line : f.lines) box.line(line, DialogLayout::Ink::Dim, 2);
    for (const auto& use : f.uses) {
      auto take = [&m, folder = use.folder, map = use.map] {
        return m.stashFolders(m.stash_->foldersWith(folder, map));
      };
      optionRow(m, box, use.text, {tf.use, use.tooltip, take, false, use.first});
    }
  }
  box.line(shown.looking);
  pages(box, first, page, shown.folders.size(), [&m](size_t start) { state(m).firstFolder = start; });
}

// A dry run can be long. Keep the confirmation and the per-scene preview
// separate so turning a page can never send the plan.
void StashPages::reviewSend(Impl& m) {
  if (!m.stash_ || !m.stash_->writeBack()) return m.closeDialog();
  using State = StashSendPlan::State;
  using Ink = DialogLayout::Ink;
  const auto& t = strings().stashWriteBack;
  const auto& plan = m.stash_->writeBack()->sendPlan();
  const auto kind = m.view_.stash->kind;
  const auto start = state(m).previewStart;
  const bool preview = start && plan.state == State::Ready;
  auto close = [&m] { m.closeDialog(); return MenuCommand{}; };
  DialogLayout box(m, preview ? DialogLayout::kWide : 880);
  box.title(preview ? t.dryRun : t.group, mediaServerIcon(kind), close);
  if (preview) {
    constexpr size_t page = 8;
    size_t index = 0;
    for (const auto& item : plan.items) {
      if (item.stars <= 0 && item.plays <= 0) continue;
      if (index++ < *start) continue;
      if (index > *start + page) break;
      std::string what;
      if (item.stars > 0) {
        const auto old = item.stashRating100 < 0 ? std::string(t.none) : stashPrinted("★ %g", item.stashRating100 / 20.0);
        what = stashPrinted(t.rating, stashPrinted("%g", item.stars), old);
      }
      if (item.plays > 0)
        what = stashJoined({what, item.plays == 1 ? t.play : stashPrinted(t.plays, item.plays)});
      box.room(64, [&m, name = item.name, what](double x, double y, double w) {
        m.addLabel(x, y, w / 2 - kit::kSpace, 32, name, 23, false, 2).popup = true;
        m.addLabel(x + w / 2, y, w / 2, 32, what, 23, true, 2).popup = true;
      });
    }
    pages(box, *start, page, plan.scenes, [&m](size_t first) { state(m).previewStart = first; });
    box.button(m.textButton(t.hideList, Icon::None, [&m] {
      state(m).previewStart.reset();
      return MenuCommand{};
    }));
    return;
  }

  const bool ready = plan.state == State::Ready;
  const bool sendable = ready && (plan.scenes > 0 || plan.waiting > 0);
  switch (plan.state) {
    case State::None:
    case State::Checking: box.line(t.checking); break;
    case State::Ready:
      box.line(plan.scenes ? stashPrinted(t.ready, sendCounts(plan.ratings, plan.plays), stashScenes(plan.scenes))
                           : t.nothing, Ink::Strong);
      if (plan.found) box.line(stashPrinted(t.found, stashNumber(plan.found)));
      if (plan.waiting) box.line(stashPrinted(t.waitingToo, stashNumber(plan.waiting)));
      if (sendable) {
        box.line(mediaServer(kind).abilities().ratingsAndWatchedOnly() ? t.rulesBasic : t.rules, Ink::Dim, 8);
        box.line(t.backup);
      }
      break;
    case State::Sending: box.line(t.sending); break;
    case State::Done:
      box.line(plan.sentRatings || plan.sentPlays
                   ? stashPrinted(t.done, sendCounts(plan.sentRatings, plan.sentPlays))
                   : strings().stashScene.nothingSent);
      break;
    case State::Failed: box.line(stashPrinted(t.failed, plan.error), Ink::Warn, 5); break;
  }
  if (ready && plan.scenes) {
    auto list = box.besideButton(t.dryRun, [&m] { state(m).previewStart = 0; return MenuCommand{}; });
    list.tooltip = t.tipDryRun;
    box.beside(list);
  }
  box.button(m.textButton(ready ? strings().back : t.close, Icon::None, [&m] {
    m.openDialog(Dialog::StashSend, "");
    return MenuCommand{};
  }));
  if (sendable)
    box.button(m.textButton(t.send, Icon::None, [&m] {
      m.stash_->sendPlanned();
      return MenuCommand{};
    }, true));
}
