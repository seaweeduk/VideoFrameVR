// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string>

// Text as the Stash catalog compares it (UTF-8; anything else is made
// valid first).

// Case folded, for searching and comparing names.
std::string stashFold(const std::string& text);
// The same without accents, for the words typed into a search and the names
// they are looked for in: "echo" finds "Écho", and "Écho" finds "Echo".
std::string searchFold(const std::string& text);
// Case folded with spaces and punctuation removed: the names of duplicate
// tags ("Doggy Style", "doggystyle") have the same key.
std::string stashMergeKey(const std::string& text);
// Sorts as names are listed: by the locale's collation, ignoring case,
// numbers by their value (fileNameSortKey()).
std::string stashCollateKey(const std::string& text);
