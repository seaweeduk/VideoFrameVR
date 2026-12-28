// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "stash_text.h"

#include "file_util.h"  // fileNameSortKey

#include <glib.h>

#include <cctype>
#include <iterator>

namespace {

bool ascii(const std::string& text) {
  for (const unsigned char c : text)
    if (c >= 0x80) return false;
  return true;
}

// Takes over a string glib allocated.
std::string take(gchar* text) {
  std::string s = text ? text : "";
  g_free(text);
  return s;
}

}  // namespace

std::string stashFold(const std::string& text) {
  if (ascii(text)) {
    std::string s = text;
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
  }
  const std::string valid = take(g_utf8_make_valid(text.data(), static_cast<gssize>(text.size())));
  return take(g_utf8_casefold(valid.data(), static_cast<gssize>(valid.size())));
}

std::string searchFold(const std::string& text) {
  const std::string folded = stashFold(text);
  if (ascii(folded)) return folded;
  // Taken apart into letters and marks, and what is left put together again:
  // a name from a Mac is stored in parts, and が is か with a mark too.
  std::string plain;
  gunichar letter = 0;
  for (const char* at = folded.c_str(); *at; at = g_utf8_next_char(at)) {
    if (static_cast<unsigned char>(*at) < 0x80) {
      plain += *at;
      letter = 0;
      continue;
    }
    gunichar parts[G_UNICHAR_MAX_DECOMPOSITION_LENGTH];
    const gsize count = g_unichar_fully_decompose(g_utf8_get_char(at), FALSE, parts, std::size(parts));
    for (gsize i = 0; i < count; ++i) {
      const gunichar c = parts[i];
      if (c >= 0x300 && c <= 0x36F) {  // the accents of Latin, Greek and Cyrillic
        // й and ў are letters with keys of their own, not и and у; ё is written е.
        const bool cyrillic = letter >= 0x400 && letter <= 0x52F;
        if (c != 0x306 || !cyrillic) continue;
      } else {
        letter = c;
      }
      switch (c) {  // no accent to take off: as people type them without the key
        case U'æ': plain += "ae"; break;
        case U'đ': case U'ð': plain += 'd'; break;
        case U'ı': plain += 'i'; break;
        case U'ł': plain += 'l'; break;
        case U'ø': plain += 'o'; break;
        case U'œ': plain += "oe"; break;
        case U'þ': plain += "th"; break;
        default: {
          char utf8[6];
          plain.append(utf8, g_unichar_to_utf8(c, utf8));
        }
      }
    }
  }
  if (ascii(plain)) return plain;
  return take(g_utf8_normalize(plain.data(), static_cast<gssize>(plain.size()), G_NORMALIZE_NFC));
}

std::string stashMergeKey(const std::string& text) {
  const std::string folded = stashFold(text);
  std::string key;
  for (const char* at = folded.c_str(); *at; at = g_utf8_next_char(at)) {
    const gunichar c = g_utf8_get_char(at);
    if (g_unichar_isalnum(c)) key.append(at, g_utf8_next_char(at) - at);
  }
  return key;
}

std::string stashCollateKey(const std::string& text) { return fileNameSortKey(stashFold(text)); }
