// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "menu_opening.h"

#include "menu.h"

void StartPage::show(Menu& menu) {
  switch (page_) {
    case StartMenu::None: return;
    case StartMenu::Browser: menu.showFileBrowser(); break;
    case StartMenu::Settings: menu.showSettings(); break;
    case StartMenu::Strip:
    case StartMenu::Seek: menu.showMainPage(); break;
  }
  page_ = StartMenu::None;
}
