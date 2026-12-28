// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#include "track_names.h"

#include "file_util.h"

#include <algorithm>
#include <cstring>

namespace {

struct Language {
  const char* codes;  // each between spaces
  const char* name;
  const char* own;  // only to recognise a title
};

constexpr Language kLanguages[] = {
    {" pt-br ", "Brazilian Portuguese", "Português (Brasil)"},
    {" es-419 ", "Latin American Spanish", "Español latinoamericano"},
    {" fr-ca ", "Canadian French", "Français canadien"},
    {" zh-hans cmn-hans ", "Simplified Chinese", "简体中文"},
    {" zh-hant cmn-hant ", "Traditional Chinese", "繁體中文"},
    {" en eng ", "English", "English"},
    {" es spa ", "Spanish", "Español"},
    {" pt por ", "Portuguese", "Português"},
    {" fr fre fra ", "French", "Français"},
    {" zh chi zho cmn ", "Chinese", "中文"},
    {" pl pol ", "Polish", "polski"},
    {" it ita ", "Italian", "Italiano"},
    {" fi fin ", "Finnish", "Suomi"},
    {" sv swe ", "Swedish", "Svenska"},
    {" nl dut nld ", "Dutch", "Nederlands"},
    {" da dan ", "Danish", "Dansk"},
    {" de ger deu ", "German", "Deutsch"},
    {" cs cze ces ", "Czech", "Čeština"},
    {" el gre ell ", "Greek", "Ελληνικά"},
    {" tr tur ", "Turkish", "Türkçe"},
    {" ro rum ron ", "Romanian", "română"},
    {" id ind ", "Indonesian", "Indonesia"},
    {" hu hun ", "Hungarian", "magyar"},
    {" ja jpn ", "Japanese", "日本語"},
    {" th tha ", "Thai", "ไทย"},
    {" ru rus ", "Russian", "Русский"},
    {" he heb iw ", "Hebrew", "עברית"},
    {" ar ara ", "Arabic", "العربية"},
    {" ko kor ", "Korean", "한국어"},
    {" no nor ", "Norwegian", "norsk"},
    {" hr hrv ", "Croatian", "Hrvatski"},
    {" ms may msa ", "Malay", "Melayu"},
    {" vi vie ", "Vietnamese", "Tiếng Việt"},
    {" nb nob ", "Norwegian Bokmål", "norsk bokmål"},
    {" uk ukr ", "Ukrainian", "Українська"},
    {" bg bul ", "Bulgarian", "български"},
    {" sl slv ", "Slovenian", "slovenščina"},
    {" sr srp ", "Serbian", "српски"},
    {" hi hin ", "Hindi", "हिन्दी"},
    {" mk mac mkd ", "Macedonian", "македонски"},
    {" fil tl tgl ", "Filipino", "Filipino"},
    {" et est ekk ", "Estonian", "eesti"},
    {" lt lit ", "Lithuanian", "lietuvių"},
    {" lv lav lvs ", "Latvian", "latviešu"},
    {" sk slo slk ", "Slovak", "Slovenčina"},
    {" fa per fas ", "Persian", "فارسی"},
    {" bn ben ", "Bengali", "বাংলা"},
    {" ml mal ", "Malayalam", "മലയാളം"},
    {" mr mar ", "Marathi", "मराठी"},
    {" pa pan ", "Punjabi", "ਪੰਜਾਬੀ"},
    {" ta tam ", "Tamil", "தமிழ்"},
    {" te tel ", "Telugu", "తెలుగు"},
};

// Without a name of its own, a region counts as its language.
const Language* findLanguage(const std::string& code) {
  auto tag = lowerCase(code);
  std::replace(tag.begin(), tag.end(), '_', '-');
  for (;; tag.resize(tag.rfind('-'))) {
    for (const auto& language : kLanguages)
      if (std::strstr(language.codes, (" " + tag + " ").c_str())) return &language;
    if (tag.find('-') == tag.npos) return nullptr;
  }
}

bool contains(const std::string& text, const std::string& part) {
  return foldFileName(text).find(foldFileName(part)) != text.npos;
}

}  // namespace

std::string trackLabel(std::string title, const std::string& code) {
  const auto* language = findLanguage(code);
  if (!language) return title.empty() || code.empty() ? title + code : title + " (" + code + ")";
  // A subtitle file beside the video: "en.srt".
  if (title.compare(0, code.size() + 1, code + ".") == 0) title.erase(0, code.size() + 1);
  if (contains(language->name, title) || contains(language->own, title)) return language->name;
  const auto* base = findLanguage(code.substr(0, code.find_first_of("-_")));
  // YouTube's sound: "Deutsch - dubbed", or "bn - dubbed" where it has no name.
  for (const std::string kind : {" - dubbed", " - original"})
    if (contains(title, kind) && !contains(title, base->name + kind)) return language->name + kind;
  if (contains(title, base->name) || contains(title, base->own)) return title;
  return std::string(language->name) + " · " + title;
}
