// SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

// English is the compiled source. Each strings_XX.cpp copies it, then assigns
// translations by member name (including array indices); omissions keep English
// and unknown members fail compilation. Keep printf conversions unchanged.
// Register the new table in strings.cpp and its source in CMakeLists.txt.
// strings() is a pointer lookup, from any thread; locale detection runs only when selecting a language.
//
// Every table writes the media server's name as "Stash", in each language:
// setServerName() shows another server's in its place. For that, Strings
// and the structs in it hold nothing but const char* (singly or in arrays).

#include "environment.h"
#include "sponsorblock.h"

#include <cstdint>
#include <string>

enum class ViewAxis : uint8_t;  // viewpoint.h

// Stash's text (docs/stash.md): its Settings group, navigation section and
// Scenes page. printf formats where marked; %s for numbers written with
// thousands separators.
struct StashStrings {
  // Settings.
  const char* group;
  const char* setupHint;
  const char* folders;      // the group of the server's folders here
  const char* foldersHint;  // ... what choosing one is for
  const char* covers;
  const char* titles;
  const char* malePerformers;
  const char* status;        // printf: scenes, listed here, matched, library videos
  const char* statusStreamed;  // ... with some from Stash's stream: scenes, here, streamed, matched, library videos
  const char* synced;        // printf: when, Stash's version
  const char* syncing;
  const char* loadingCopy;
  const char* notSynced;
  const char* syncNow;
  const char* justNow;
  const char* minutesAgo;    // printf: minutes
  const char* hoursAgo;      // printf: hours
  const char* daysAgo;       // printf: days
  const char* oneDayAgo;
  const char* editTitle;
  // Navigation.
  const char* navHome;
  const char* navScenes;
  const char* navPerformers;
  const char* navStudios;
  const char* allPins;  // printf: pinned lists
  // The Home, Performers and Studios pages.
  const char* home;
  const char* performers;
  const char* studios;
  // The Scenes page.
  const char* scenes;
  const char* count;    // printf: scenes
  const char* countOf;  // printf: shown, all
  const char* filters;
  const char* tipFilters;
  const char* shuffle;
  const char* pin;
  const char* rename;
  const char* unpin;
  const char* formats[3];  // StashFormat
  const char* searchScenes;
  const char* sortFields[12];  // StashSort
  const char* tipTurnOrder;
  const char* undo;
  const char* clearAll;
  const char* noFilters;
  const char* moreChips;  // printf: chips not shown
  const char* loading;
  const char* noCatalog;
  const char* noScenes;
  const char* sections[8];  // performers, tags, studios, cast, looks, release date, format, history
  const char* allOf;
  const char* anyOf;
  const char* more[4];  // performers, tags, studios, years
  const char* women;
  const char* men;
  const char* womenCounts[3];  // StashWomen
  const char* menCounts[4];    // StashMen
  const char* hair;
  const char* cup;
  const char* breasts;
  const char* age;
  const char* cups[4];
  const char* breastKinds[2];
  const char* ages[4];
  const char* ethnicity;
  const char* country;
  const char* height;
  const char* eyeColour;
  const char* shape;
  const char* tattoos;
  const char* heights[4];      // StashHeight
  const char* shapes[5];       // StashShape, including the Unclassified filter status
  const char* tattooKinds[2];  // StashTattoos
  const char* ageInScenes;     // the Performers page's age heading
  const char* added;
  const char* addedSpans[4];  // last 7, 30, 90, 365 days
  const char* released;
  const char* resolution;
  const char* resolutions[10];  // StashResolution
  const char* duration;
  const char* durations[4];
  const char* frameRate;
  const char* frameRates[3];
  const char* codec;
  const char* codecs[3];  // StashCodec
  const char* fileSize;
  const char* fileSizes[4];  // StashFileSize
  const char* history[5];  // StashHistoryOption
  const char* nothingToNarrow;
  // Editing which of the rail's sections show, and their order.
  const char* editFilters;
  const char* filtersShown;
  const char* resetFilters;
  const char* doneFilters;
  const char* tipMoveUp;
  const char* tipMoveDown;
  const char* hairChip;      // printf: colour
  const char* cupChip;       // printf: cup
  const char* ageChip;       // printf: band
  const char* releasedChip;  // printf: year
  const char* without;       // printf: a left-out name, in a pinned list's name
  const char* back;
  const char* fullTitle;  // printf: what (tags, performers …), how many
  const char* byCount;
  const char* alphabetical;
  const char* find[4];  // performers, tags, studios, years
  // A named look's full list (hair, ethnicity, country, eye colour): its
  // link, its search, and on the Performers page its title and Back.
  const char* moreLooks[4];
  const char* findLooks[4];
  const char* fullTitlePerformers;  // printf: what, how many
  const char* backToPerformers;
  const char* pins;
  const char* noMatches;  // printf: the search words
  const char* columns[5];  // title, rating, plays, released, length
  const char* tipExclude;
  const char* vr;
  const char* flat;
  // The Performers and performer pages.
  const char* performersCount;    // printf: performers
  const char* onePerformer;
  const char* performersCountOf;  // printf: shown, all
  const char* searchPerformers;
  const char* performerSorts[5];  // StashPerformerSort
  const char* performerHistory[3];  // StashPerformerHistory
  const char* theirScenes;
  const char* tipTheirScenes;
  const char* noPerformers;
  const char* performerGone;
  const char* oneScene;
  const char* playsCount;   // printf: plays
  const char* yearsOld;     // printf: age
  const char* born;         // printf: date
  const char* eyes;         // printf: colour
  const char* centimeters;  // printf: height
  const char* alsoKnownAs;  // printf: aliases
  const char* activeSince;  // printf: year
  const char* activeFromTo;  // printf: from, to
  const char* scenesHere;
  const char* played;
  const char* averageOf;    // printf: rated scenes
  const char* noneRated;
  const char* lastPlayed;   // printf: when
  const char* neverPlayed;
  const char* oftenWith;
  const char* titleWith;    // printf: her name, the co-stars'
  const char* and_;         // between co-stars' names
  const char* tipCoStar;
  // The Studios page and a studio's.
  const char* studiosCount;    // printf: studios
  const char* oneStudio;
  const char* studioSorts[5];  // your plays, scenes, newest release, name, your rating
  const char* onePlay;
  const char* newest;    // printf: date
  const char* newestIn;  // printf: date
  const char* partOf;    // printf: the studio Stash has it under
  const char* average;   // printf: stars
  const char* noStudios;
  const char* stars;  // printf: an average rating
  // The Home page.
  const char* shelves[4];     // new in Stash, top rated, top performers, random picks
  const char* shelfNotes[4];  // new in Stash: printf, added in the last 30 days
  const char* seeAll;         // printf: how many
  const char* pinFromScenes;
  const char* noPins;
  const char* searchStash;
  const char* tipSync;
  const char* tipPin;
  const char* tipShuffle;
  const char* tipFilter;
  const char* tipRemoveFilter;  // printf: filter name
  const char* tipMatch[2];  // any, all
  const char* tipJumpLetter;
  const char* tipFullSort[2];  // most first, alphabetical
  const char* tipYearSort;
  const char* yearOrder[2];  // the years' full list: newest first, oldest first
};

// Stash's write-back (docs/stash.md, "Write-back safety"): its switch in
// Settings and the one-off send. printf formats where marked; %s for
// numbers written with thousands separators.
struct StashWriteBackStrings {
  const char* toggle;
  const char* hint;
  const char* waiting;  // printf: ratings and plays, "2 ratings and 1 play"
  const char* sent;     // printf: ratings and plays
  const char* title;
  const char* checking;
  const char* ready;       // printf: ratings and plays, scenes
  const char* found;       // printf: plays
  const char* waitingToo;  // printf: changes
  const char* rules;
  const char* nothing;
  const char* sending;
  const char* done;    // printf: ratings and plays
  const char* failed;  // printf: why
  const char* backup;
  const char* dryRun;
  const char* hideList;
  const char* send;
  const char* close;
  const char* rating;  // printf: stars, Stash's
  const char* none;
  const char* oneRating;
  const char* ratings;  // printf: ratings
  const char* play;
  const char* plays;  // printf: plays
  const char* tipToggle;
  const char* tipSendAll;
  const char* tipDryRun;
  const char* group;  // Settings → Media servers: the group with the switch and the one-off send
  // toggle, hint, rules and tipToggle for a server that takes only a rating
  // and that a scene was watched (ServerAbilities::ratingsAndWatchedOnly()).
  const char* toggleBasic;
  const char* hintBasic;
  const char* rulesBasic;
  const char* tipToggleBasic;
};

struct InfoStrings {
  const char* localFile;
  const char* networkFile;
  const char* directLink;
  const char* fileName;
  const char* details;
  const char* overview;
  const char* original;
  const char* playing;
  const char* delivery;
  const char* director;
  const char* directors;
  const char* genres;
  const char* tab;
  const char* video;
  const char* file;
  const char* bitrate;
  const char* totalBitrate;
  const char* projection;
  const char* decoding;
  const char* hardware;
  const char* software;
  const char* mono;
  const char* stereo;
  const char* spatialVr;
  const char* unavailable;
  const char* active;
  const char* channels;  // printf: channel count, if no layout is known
  const char* stream;
  const char* channel;
  const char* pastBroadcast;
};

struct StashSceneStrings {
  const char* yourRating;
  const char* played;      // printf: plays
  const char* lastPlayed;  // printf: how long ago
  const char* notPlayed;
  const char* director;  // printf: name
  const char* ageThen;   // printf: years
  const char* noPerformers;
  const char* onlyMen;
  const char* moreText;
  const char* lessText;
  const char* tags;
  const char* tagOrders[3];  // common first, specific first, A–Z
  const char* pickTags;
  const char* moreTags;  // printf: tags not shown
  const char* fewerTags;
  const char* scenesWithTag;   // printf: the tag
  const char* scenesWithTags;  // printf: how many tags
  const char* moreWith;        // printf: performer
  const char* moreFrom;        // printf: studio
  const char* similar;
  const char* backToDetails;
  const char* similarHint;
  const char* noSimilar;
  const char* tagsInCommon;   // printf: how many
  const char* oneTagInCommon;
  const char* notScanned;
  const char* fromStash;  // in place of the path, for a scene played from Stash's stream
  const char* tipTagOrders[3];
  // Edit tags (with Send to Stash on).
  const char* editTags;
  const char* tipEditTags;
  const char* editHint;
  const char* addTags;
  const char* backToTags;
  const char* findTag;     // printf: how many tags
  const char* onScene;
  const char* noTagFound;  // printf: the words
  const char* saveToStash;
  const char* saving;
  const char* noChanges;
  const char* added;    // printf: tags
  const char* removed;  // printf: tags
  const char* discardOne;
  const char* discard;  // printf: changes
  const char* keepEditing;
  const char* nothingSent;
  const char* onlyChanges;
  const char* removesBoth;  // printf: the names
  const char* removesAll;   // printf: how many, the names
  const char* saveFailed;
  const char* tryAgain;
  const char* saved;  // printf: what changed
};

struct FocusStrings {
  const char* allTitle;
  const char* videoTitle;
  const char* enabled;
  const char* enabledHint;
  const char* mode;
  const char* modes[3];
  const char* modeTips[3];
  const char* target;
  const char* targets[2];
  const char* targetHint;
  const char* distance;
  const char* distanceHint;
  const char* showTarget;
  const char* showTargetHint;
  const char* gazeCorrect;
  const char* gazeCorrectHint;
  const char* baseline;
  const char* baselineHint;
  const char* autoIpd;
  const char* autoIpdHint;
  const char* motionTitle;
  const char* motion;
  const char* motionDistance;
  const char* motionHint;
  const char* ipd;
  const char* ipdHint;
  const char* makeDefault;
  const char* makeDefaultHint;
  const char* useDefault;
  const char* useDefaultHint;
  const char* ownHint;
  const char* defaultHint;
  const char* unsupported;
  const char* tuningLabels[7];
  const char* tuningHints[7];
};

struct FocusStatusStrings {
  const char* targets[6];  // TargetStatus
  const char* far;
  const char* unavailable;
};

// A newer release of the managed GitHub install: its dialog and the strip's notice.
struct ReleaseUpdateStrings {
  const char* offer;        // printf: release tag
  const char* downloading;  // printf: release tag
  const char* installing;   // printf: release tag; downloaded, being unpacked
  const char* restarting;   // printf: release tag
  const char* ready;        // printf: release tag; when the app can't restart itself
  const char* downloadFailed;
  const char* updateNow;
  const char* notNow;
  const char* tryAgain;
  const char* notice;       // also the dialog's title
};

// Settings → Help: saving or sending diagnostics for a bug report.
struct DiagnosticsStrings {
  const char* group;
  const char* title;
  const char* hint;
  const char* privacy;
  const char* relayPrivacy;
  const char* save;
  const char* saving;
  const char* saveHint;
  const char* saved;   // printf: the file's name
  const char* failed;
  const char* send;
  const char* sending;
  const char* sendHint;
  const char* sendDetails;
  const char* sent;         // beside the code
  const char* sendFailed;
  const char* tooLarge;
  const char* limited;
  const char* crashed;      // the strip's notice after a crash, leading to Help
  const char* crashedHint;  // Help's line after a crash
};

// The browser's Network page and signing in to SMB servers (menu_network.cpp).
struct NetworkStrings {
  const char* nav;
  const char* looking;
  const char* none;      // an empty page's heading ...
  const char* noneHint;  // ... and what to do, under it
  const char* lookAgain;
  const char* addServer;
  const char* forget;        // tooltip: a server's trash button
  const char* addTitle;
  const char* signInTitle;   // printf: the server's name
  const char* fields[3];     // server, user name, password
  const char* serverHint;    // placeholders
  const char* userHint;
  const char* show;          // the password
  const char* remember;
  const char* rememberHint;
  const char* signIn;
  const char* signingIn;
  const char* wrongLogin;
  const char* offline;
  const char* denied;
  const char* shareTitle;
  const char* sharesRefused;
  const char* shareField;
  const char* open;
  // SFTP servers (sftp.h): Add server's type and its fields' placeholders ...
  const char* type;
  const char* types[2];      // SMB, SFTP
  const char* typeHint;
  const char* port;
  const char* sftpServerHint;
  const char* sftpUserHint;
  const char* connect;
  const char* connecting;
  const char* offlinePort;   // printf: the server's name, the port
  // ... signing in: with this device's key (and the password once) or a
  // password; what went wrong ...
  const char* signInWith;
  const char* methods[2];    // this device's key, a password
  const char* keyHint;       // printf: the user name
  const char* passwordHint;
  const char* settingUpKey;
  const char* oneTimeCode;   // under wrongLogin
  const char* noSftp;        // printf: the user name, the server's name
  const char* noSftpHint;
  // ... a server taking keys only: add this device's key to the account ...
  const char* keyOnly;       // printf: the server's name, the user name
  const char* deviceKey;
  const char* addKeyLine;    // printf: the server's name, the user name
  const char* tryAgain;
  const char* keyStillRefused;  // printf: the server's name, the user name
  const char* keyStillRefusedHint;
  // ... or, while this device serves it (key_share.h), fetch it with a
  // command ...
  const char* keysOnly;       // printf: the server's name
  const char* runCommand;     // printf: the server's name, the user name
  const char* waitingForKey;  // printf: the server's name
  const char* keyFetched;
  // ... its row in the list (printf: the user name), Forget's tooltip ...
  const char* byline;
  const char* forgetKeyTip;
  // ... its key changed ...
  const char* changedTitle;  // printf: the server's name
  const char* changedText;
  const char* trustedKey;
  const char* nowKey;
  const char* dontConnect;
  const char* trustNewKey;
  // ... signed in with the password, the key refused ...
  const char* keyRefusedTitle;
  const char* keyRefusedText;  // printf: the server's name
  const char* keyRefusedHint;
  const char* notNow;
  // ... and Forget, its key taken off the account too.
  const char* forgetTitle;     // printf: the server's name
  const char* forgetKeyText;   // printf: the user name
  const char* forgetOnly;
  const char* removeKeyForget;
  const char* removingKey;
  const char* forgetOffline;   // printf: the server's name
  const char* forgetAnyway;
};

// Where Stash's videos are here (menu_stash_folders.cpp): found, or chosen.
struct StashFoldersStrings {
  const char* choose;       // beside a folder's field: nothing chosen for it yet
  const char* change;       // ... one is
  const char* tipChoose;
  const char* looking;
  const char* foundIn;      // printf: the folder here; Stash's videos found nowhere else
  const char* alsoIn;       // printf: ... found where they are now too
  const char* use;
  const char* tipUse;       // printf: the shown folder on this device
  const char* notFound;
  const char* pickTitle;    // the browser's heading while choosing, before the folder
  const char* notInFolder;  // ... once one without them was chosen
  const char* useFolder;
  const char* checking;
  const char* fromServer;      // a folder's field, while its scenes play from Stash's stream
  const char* playFromServer;  // choosing: no folder here for it any more
  // Under a folder's field: its videos aren't where they were chosen to be
  // (printf: there), or anywhere; and the search's progress.
  const char* notIn;
  const char* folderNotHere;
  const char* folderRest;      // some of its scenes play from Stash's stream
  const char* lookingFolders;  // printf: the folder looked for, how many
  const char* otherFiles;      // the row of Stash's files in none of its library folders
};

// The on-screen keyboard (menu_search.cpp); its other keys are in Strings.
struct KeyboardStrings {
  const char* capsLock;  // Shift tapped twice
  const char* tipShift;
  const char* tipLayout;   // printf: the layout's native name a tap switches to
  const char* tipLayouts;  // no other layout yet: a tap lists them
  const char* tipLeft;     // ← and →: the text cursor
  const char* tipRight;
};

// The surround viewpoint moved toward or away from the picture (the stick's
// forward and back), up or down and sideways.
struct ViewpointStrings {
  const char* label;    // Video settings' row (only 180° and 360° video have one)
  const char* closer;   // printf format with one %s (the percent of the sphere's radius, "10.5")
  const char* back;     // the same, away from the picture
  const char* centered;
  const char* overlay;  // printf format with one %s (closer, back, up ... or centered), shown as it changes
  const char* tip;
  // Up or down and sideways: their rows (and gestures), places in the same
  // printf formats, and tooltips.
  const char* height;
  const char* sideways;
  const char* up;
  const char* down;
  const char* left;
  const char* right;
  const char* heightTip;
  const char* sidewaysTip;
};

// Passthrough switching itself on (Settings → View, see_through.h).
struct AutoPassthroughStrings {
  const char* setting;
  const char* hint;
  const char* unavailable;  // instead, and Passthrough's tooltip: the room can't show
  const char* mask;         // shown in front of the eyes as it switches on
  const char* greenScreen;
  const char* fill;         // a flat background (the fill check)
  const char* undo;         // the line below any
  const char* keyGreen;     // a PC whose runtime can't blend: the room drawn in green instead
  const char* keyGreenHint;
};

// microSD cards and USB drives (removable_drives.h): the navigation's name
// for one without a label, and the notice when one is put in.
struct DriveStrings {
  const char* card;
  const char* usbDrive;
  const char* drive;
  const char* inExplorer;  // below its name, once mounted
  const char* cardFailed;  // above why it could not be opened
  const char* usbFailed;
};

// Settings → Appearance: the menu's colour (accent.h).
struct AccentStrings {
  const char* group;
  const char* menu;     // the rows: the menu's colour, the pointer's
  const char* pointer;
  const char* names[8];  // the presets and Custom, as their swatches' tooltips
  const char* hue;
  const char* brightness;
  const char* brightnessHint;
  const char* saturation;
  const char* battery;  // the setting (Frame): the headset's battery before the strip's Quit
  const char* batteryHint;
  const char* desktopPreview;
  const char* desktopPreviewHint;
};

// Offline downloads (offline.h, menu_offline.cpp): the Offline place, the
// marks on rows and tiles, the questions before a download, the setting.
// printf formats where marked.
struct OfflineStrings {
  const char* nav;
  const char* toGo;           // the place's sections
  const char* onDevice;
  const char* summary;        // printf: downloads to go, bytes left
  const char* summaryTime;    // printf: ... and the time left
  const char* summaryDone;    // printf: videos on this device, their size
  const char* empty;          // the empty place's heading ...
  const char* emptyHint;      // ... and what to do, under it
  const char* emptyHintNoStash;  // the same without Stash, while it is off
  const char* pauseAll;
  const char* resumeAll;
  const char* pause;
  const char* resume;
  const char* tryAgain;
  const char* newDownloads;   // the drive new downloads go to
  const char* offlineVideos;  // printf: their size on a drive
  const char* freeOf;         // printf: free, total
  const char* internal;       // the drive in the headset or computer
  const char* internalHeadset;
  const char* internalComputer;
  const char* queuedSize;     // printf: size
  const char* copying;        // printf: percent, copied, size, speed, time left, drive
  const char* copyingStart;   // printf: percent, copied, size, drive (speed not known yet)
  const char* paused;         // printf: percent, copied, size
  const char* pausedPlaying;  // printf: percent, copied, size
  const char* waitingServer;
  const char* waitingDrive;
  const char* waitingUnreadable;  // a file on this device there but not readable: tried again
  const char* restarting;     // the copy didn't match its source
  const char* failedGone;
  const char* failedDenied;
  const char* failedIncompatible;
  const char* failedSubtitles;
  const char* failedNoRoom;
  const char* tooLarge;       // for a FAT drive: failed, and in Won't fit
  const char* missing;        // done, but the copy isn't there now
  const char* shortStates[3];  // on thumbnails: queued, waiting, failed
  const char* minutes;        // printf: minutes left
  const char* hours;          // printf: hours, minutes
  const char* underMinute;
  const char* tipDownload;
  const char* tipDownloaded;  // printf: the drive
  const char* tipShow;        // a thumbnail's state: opens the place
  const char* tipCancel;
  const char* tipRemove;
  const char* saveToTitle;
  const char* saveToHint;
  const char* noRoomTitle;    // printf: the drive
  const char* needs;          // printf: needed, free
  const char* noRoomHint;     // printf: the other drive
  const char* noRoomHintOnly;
  const char* instead;        // printf: the other drive, its free space
  const char* removeTitle;
  const char* removeWhat;     // printf: name, size, drive
  const char* removeWarning;  // printf: the server
  const char* removeWarningLocal;
  const char* remove;
  const char* download;       // the Info tab's box
  const char* movieTvHint;    // %s: available services, on the empty Offline page
  const char* downloaded;     // printf: the drive
  const char* serverDown;     // tooltip of a server's place while it doesn't answer
};

// The strip's red label while a video plays in software decoding, and its tooltip.
struct SoftwareDecodingStrings {
  const char* label;
  const char* noHardware;  // printf: the codec; the Frame decodes only H.264 and HEVC
  const char* unavailable;
};

// Edit sidebar and rename a place.
struct PlacesStrings {
  const char* edit;  // the navigation's link to the page
  const char* hint;
  const char* sections;
  const char* title;  // Places
  const char* sources;
  const char* shortcuts;
  const char* show;
  const char* allHidden;
  const char* hidden;
  const char* showSection;
  const char* placesHint;
  const char* librariesHint;
  const char* sourcesHint;
  const char* shortcutsHint;
  const char* noPlaces;
  const char* noLibraries;
  const char* noSources;
  const char* noShortcuts;
  const char* tipRename;
  const char* tipMoveUp;
  const char* tipMoveDown;
  const char* reset;
  const char* tipReset;
  const char* renameTitle;  // printf: its own name
  const char* renameHint;
  const char* save;
};

// Presets atop Video settings: the row, the list of the user's own and
// naming one. printf formats where marked.
struct PresetStrings {
  const char* label;     // the row's
  const char* names[3];  // Low, Balanced, High
  const char* custom;    // ... none of them: changed by hand
  const char* tipCustom;
  const char* myPresets;  // the list's title and its button's tooltip
  const char* none;
  const char* saveAs;
  const char* tipMoveUp;
  const char* tipMoveDown;
  const char* tipRename;
  const char* tipDelete;
  const char* deleteAsk;  // printf: the name
  const char* deleteButton;
  const char* saveTitle;
  const char* renameTitle;  // printf: the name
  const char* name;         // the field's label
  const char* save;
  const char* replace;
  const char* rename;
  const char* savesThis;    // printf: the settings, listed
  const char* itsSettings;  // printf: the settings, listed
  const char* saveHint;
  const char* renameHint;
  const char* builtInName;  // printf: the name typed
  const char* nameTaken;    // printf: the preset's name
  const char* replaceWarning;  // printf: the preset's name
  const char* item;       // a setting in a preset's summary; printf: its name, its value
  const char* separator;  // between them
};

// Setting up Stash: signing in from the server's editor instead of typing
// the API key, and what a sync is doing while there's no copy yet. The
// user name and password fields, Show and Signing in are NetworkStrings'.
struct StashSetupStrings {
  const char* signInHint;
  const char* wrongLogin;
  const char* connecting;   // a sync's steps
  const char* downloading;  // printf: megabytes received so far, e.g. "3.4"
  const char* downloadingStart;  // ... under 0.1
  const char* saving;
  const char* building;
  const char* firstSync;    // under them while there's no copy of Stash yet
  // The server field's placeholder, and why Stash can't be used.
  const char* serverHint;
  const char* tooOld;
  const char* needsSignIn;
  const char* keyRefused;
  const char* publicRefused;  // Stash's 403 for an address outside its network without a login
  const char* forbidden;
  const char* refused;        // nothing answers at the address
  const char* noHost;
  const char* timeout;
  const char* certificate;
  const char* noSecure;       // https to a server that doesn't speak it
  const char* badAddress;
  const char* unreachable;
  const char* tryHttps;       // http to a server that only speaks https
  const char* notStash;
  const char* httpError;      // printf: the HTTP status
  const char* elsewhere;      // a redirect to another server
  const char* stashSaid;      // printf: Stash's own error message
  // A certificate that isn't trusted: the title (printf: the server's
  // name), what that means, the risk of connecting anyway, and the button to;
  // that server's while it isn't verified, and the button to verify it
  // again; Settings' status, a button to the first, and its tooltip.
  const char* untrustedTitle;
  const char* untrusted;
  const char* untrustedRisk;
  const char* connectUnverified;
  const char* unverified;
  const char* verify;
  const char* untrustedStatus;
  const char* untrustedTip;
  // Saved as another kind than its fields were for (printf: the kind that
  // answered at the address).
  const char* foundOther;
  // Between the kinds of server where a sentence names them all, as no
  // server is set up yet: "Stash or XBVR".
  const char* orKind;
  const char* enterAddress;
  const char* manageSaved;
  const char* address;
  const char* edit;
  const char* chooseFolders;
  const char* linkedFolders;  // printf: linked folders, total folders
  const char* streamingOnly;
  const char* display;
  const char* covers;
  const char* thumbnails;
  const char* titles;
  const char* fileNames;
  const char* switchTitle;  // printf: server to turn on
  const char* switchHint;   // printf: server to turn off
  const char* switchTo;     // printf: server to turn on
  const char* offHint;      // printf: server to turn on
  const char* forgetHint;
};

// First-run setup (docs/alpha/first-run.md, menu_setup.cpp).
struct SetupStrings {
  // The desktop window, until someone wears the headset.
  const char* putOnHeadset;
  const char* startsWhenWorn;
  const char* setUpLater;
  const char* back;
  const char* next;  // Continue
  // Welcome.
  const char* welcome;
  const char* getStarted;
  const char* pointAndPull;  // after the trigger
  const char* turnOnController;
  const char* pressSteamButton;  // Steam Frame
  const char* holdPowerButton;   // another headset's controllers
  // The steps, their titles and lines.
  const char* controlsTitle;
  const char* controlsText;
  const char* turnOnControllers;  // Your controllers with none on (desktop)
  const char* mediaTitle;
  const char* mediaHint;
  const char* pickFolders;
  const char* editFolders;
  const char* headsetShares;
  const char* computerShares;
  const char* setupRelay;
  const char* manageRelay;
  const char* relayHint;
  const char* nearby;
  const char* added;  // printf: count
  const char* manual;
  const char* finish;
  const char* link;
  const char* browse;
  const char* syncing;
  const char* pinned;
  const char* saveChanges;
  const char* selectedTotal;  // printf: count
  const char* chooseSource;
  const char* openSettings;
  const char* connectStash;
  const char* addressText;
  const char* address;
  const char* connecting;
  const char* videosTitle;
  const char* videosText;
  // The menu's card, after Not now.
  const char* useStash;
  const char* dontAsk;
  // Setup out of view: the arrow's label, and the line after 2 s.
  const char* cue;
  const char* bringHere;  // printf: the menu button's name
  const char* buttonB;    // ... none bound
  // Add folders: the places (the home folder's, on the Steam Frame and
  // elsewhere; the network's are under NetworkStrings::nav), ...
  const char* thisHeadset;
  const char* thisComputer;
  const char* addComputer;
  const char* looking;  // ... while computers are looked for
  // ... the home folder's tree: its two tops; a card's or drive's first row ...
  const char* home;
  const char* fileSystem;
  const char* wholeCard;
  const char* wholeDrive;
  // ... a folder opened: while it is read, then the videos directly in it
  // (with subfolders and without), or that it can't be read ...
  const char* opening;
  const char* oneVideoToo;
  const char* videosToo;  // printf: how many
  const char* oneVideo;
  const char* videos;     // printf: how many
  const char* empty;
  const char* cantOpen;
  // ... a computer added by its name or address ...
  const char* addComputerTitle;
  const char* computerField;
  // ... and the footer's button.
  const char* addOneFolder;
  const char* addFolders;  // printf: how many
  // Pinned once setup has ended: the banner (the quality preset in
  // effect, and where to change it) ...
  const char* allSetFrame;    // High on the Steam Frame
  const char* allSetDesktop;  // Balanced elsewhere
  const char* allSet;         // printf: another preset's name
  const char* changeItIn;     // before the link to Video settings
  const char* dismiss;        // its ×
  // ... and Stash's first sync, while it runs or after it failed: nothing
  // pinned, the page says so; with pins, a line above them.
  const char* gettingScenes;
  const char* gettingScenesText;
  const char* gettingScenesLine;  // printf: the sync's step
  const char* couldntGetScenes;
  const char* couldntGetLine;     // printf: why
  const char* stoppedAnswering;       // why, when Stash stopped answering: the page's
  const char* stoppedAnsweringShort;  // ... and the line's
  const char* tryAgain;
  const char* stashSettings;
  // An SFTP computer (with NetworkStrings' SFTP lines): Add a computer's
  // type line and user name placeholder; then [0] on the Steam Frame, [1]
  // elsewhere: the sign-in's key choice, its line and the password's ...
  const char* typeHint;
  const char* userHint;
  const char* methodKey[2];
  const char* keyChoiceHint[2];
  const char* passwordChoiceHint[2];
  const char* keyOnce[2];          // printf: the user name
  // ... a computer taking keys only (printf: its name, the user name) ...
  const char* keyOnly[2];
  const char* ownKey[2];
  const char* keyStillRefused[2];  // printf: its name, the user name
  // ... and signed in with the password, the key refused (printf: its name).
  const char* keyRefusedText[2];
};

// What the controls do and their names (controller_guide.h): setup's Your
// controllers page and the hints.
struct ControllerStrings {
  // A label's title, and its line (printf: the controls' names); Menu's,
  // Play or pause's and Recenter's line is the names alone.
  const char* choose;
  const char* chooseLine;
  const char* move;
  const char* moveLine;
  const char* menu;
  const char* playPause;
  const char* recenter;
  const char* seek;  // either stick, sideways
  const char* sideways;
  const char* scroll;
  const char* upDown;
  // Without a picture: a column for each controller, and for what either does.
  const char* left;
  const char* right;
  const char* either;
  // The controls' names (A, B, X and Y are their letters), as in a sentence:
  // "grip", but "Menu" (a line starting with one gets its capital).
  const char* trigger;
  const char* bumper;
  const char* grip;
  const char* stick;
  const char* stickClick;
  const char* trackpad;
  const char* menuButton;
  const char* viewButton;
  const char* selectButton;
  const char* dpad;  // printf: the directions
  const char* directions[4];  // up, down, left, right
  // Lists of names: "A, B or C".
  const char* comma;
  const char* orLast;
  // The hints after setup, one line each (printf: the button's name).
  const char* menuHint;           // the menu closed
  const char* scrollHint;         // a long list pointed at
  const char* recenterRightHint;  // the video far off to one side: its control is the right stick
  const char* recenterLeftHint;   // ... the left stick
  const char* recenterHint;       // ... a button
  const char* volumeHint;         // pointing at the volume (printf: grip's name, then the trigger's)
  // ... recenter by a button with grip held (printf: the button's name).
  const char* recenterGripHint;
  // Your controllers, under the controllers: where to change what the
  // buttons do (printf: Settings' name, then its Controls section's).
  const char* changeInSettings;
};

// What the controllers' buttons can do (controls.h), where the app has no
// words for it already: the chooser's labels and sections.
struct JobStrings {
  const char* nothing;
  const char* back;     // printf: how far Skip or Big skip goes ("10 s")
  const char* forward;  // ... the same
  const char* previousChapter;
  const char* nextChapter;
  const char* skipSection;
  const char* chat;  // shown or hidden
  const char* chatPeek;  // shown while held
  // Chat's tablet: with the hand while held, or from one press to the next;
  // to its first place; its size.
  const char* chatHold;
  const char* chatCarry;
  const char* chatBring;
  const char* chatLarger;
  const char* chatSmaller;
  const char* fromStart;
  const char* loopPart;  // the A-B loop's start, end, or off, in turn
  const char* scripts;  // funscripts on or off
  const char* ratingUp;    // half a star more
  const char* ratingDown;  // ... less
  const char* volumeUp;
  const char* volumeDown;
  const char* nextAudioTrack;
  const char* subtitles;  // on or off
  const char* zoomIn;     // the Zoom (180°/360°) setting
  const char* zoomOut;
  const char* viewpointUp;  // the surround viewpoint, a step each way (viewpoint.h)
  const char* viewpointDown;
  const char* viewpointLeft;
  const char* viewpointRight;
  const char* screenUp;  // the flat screen's elevation, a step each way
  const char* screenDown;
  const char* resetScreen;  // the flat screen's size and place
  // The sections (General, Playback and Picture are the app's own).
  const char* videos;
  const char* sound;
  const char* chatSection;
  // The chooser's tooltips, where the app has none of its own.
  const char* menuTip;
  const char* recenterTip;
  const char* chooseTip;
  const char* fromStartTip;
  const char* loopPartTip;
  const char* scriptsTip;
  const char* ratingUpTip;
  const char* ratingDownTip;
  const char* deleteTip;
  const char* nextAudioTrackTip;
  const char* opacityTip;
  const char* zoomTip;  // Zoom in's and Zoom out's
  const char* viewpointTip;  // Viewpoint up's, down's, left's and right's
  const char* screenUpTip;   // Screen up's and down's
  const char* resetScreenTip;
  // The other jobs' labels: the Controls page's own, so they can be shorter
  // than the menu's words for the same.
  const char* menu;
  const char* recenter;
  const char* choose;
  const char* playPause;
  const char* stop;
  const char* previousVideo;
  const char* nextVideo;
  const char* deleteVideo;
  const char* mute;
  const char* passthrough;
  const char* opacity;  // see-through at its last value, or solid
  const char* matchRoom;
  const char* removeBackground;
  const char* toneLook;
  const char* stereoFocus;
  const char* showFocusTarget;
  const char* frameBack;  // one frame, paused
  const char* frameForward;
  const char* afterVideo;  // the next of AfterVideoStrings' choices
  const char* peekRoom;    // while held, the room instead of the video
  const char* motion;      // motion emulation on or off
  const char* resetPicture;
  // Their tooltips (Reset picture's is the Picture group's Reset's).
  const char* frameBackTip;
  const char* frameForwardTip;
  const char* afterVideoTip;
  const char* peekRoomTip;
  const char* motionTip;
  const char* chatPeekTip;
  const char* chatHoldTip;
  const char* chatBringTip;
  // A moment's message over the video, where a job's change doesn't show by
  // itself, or why it does nothing now.
  const char* switched;    // printf: a setting's name, then On or Off ("Tone look: On")
  const char* rating;      // printf: the stars ("3.5")
  const char* notRated;
  const char* volume;      // printf: percent (an int)
  const char* audioTrack;  // printf: the track's name
  const char* noOtherAudio;
  const char* noSubtitles;
  const char* noChapters;
  const char* loopFrom;  // printf: the loop's start ("12:30")
  const char* looping;   // printf: its start, then its end
  const char* loopOff;
  const char* nothingOpen;
  const char* notForPhotos;
  const char* notForStreams;
  const char* notForLive;        // the A-B loop of a live stream
  const char* notForDownloads;   // rating or deleting a video whose download is still running
  const char* noRoom;            // the headset can't show the room
  const char* needsPassthrough;  // Remove background, Match the room
  const char* ownMask;           // Remove background: the video has its own
  const char* notForFlat;        // Zoom in and out
  const char* flatOnly;          // Reset screen
  const char* needsFocus;        // Show focus target
  const char* ratingsLocked;     // the library is in use by another copy of the app
  const char* firstVideo;        // Previous video at the start of the list or folder
  const char* lastVideo;
  const char* firstChapter;
  const char* lastChapter;
  const char* notOnHeadset;      // Match the room where the room's light can't be read
  const char* deleteNeedsStash;  // a Stash scene with Send to Stash off
  const char* serverKeeps;       // a scene from a server that doesn't delete files
  const char* notInSetup;        // Delete video: its question can't show over setup
  const char* pictureReset;      // Reset picture did
};

// Settings' Controls section (menu_controls.cpp): the controllers in use
// with what each button does, the chooser for a button, the gestures and
// the skips' lengths.
struct ControlsPageStrings {
  const char* section;
  // The controllers group's title, by controller type.
  const char* frame;
  const char* index;
  const char* touch;
  const char* simple;
  const char* resetTip;    // the group's Reset, and the line of its question
  const char* resetTitle;  // the question
  // The chooser: Menu's last button, and Nothing.
  const char* kept;
  const char* nothingTip;
  // The notice after a change (printf: the button, then the jobs), and its
  // Undo's tooltip.
  const char* nowDoes;
  const char* noLonger;
  const char* undoTip;
  // A button in those sentences, lower case: one both hands have (printf:
  // its name), Menu, View and a stick's click.
  const char* leftOne;
  const char* rightOne;
  const char* menuButton;
  const char* viewButton;
  const char* stickClick;
  // Before a glyph both hands have, in the chooser: the hand's letter.
  const char* leftTag;
  const char* rightTag;
  // The controls that can't be changed: what they do in a few words, and
  // their tooltips.
  const char* chooseHow;
  const char* chooseTip;
  const char* moveHow;
  const char* moveTip;
  const char* seekHow;
  const char* seekTip;
  // The stick sideways with grip held: seeks, or on 180°/360° video moves
  // the viewpoint sideways.
  const char* gripSeek;
  const char* gripSeekTip;
  const char* closer;
  const char* closerHow;
  const char* closerTip;
  // The gestures: each one's name, how, and its tooltip.
  const char* gestures;
  const char* volume;
  const char* twist;
  const char* heightHow;
  const char* heightTip;
  const char* sizeHow;
  const char* sizeTip;
  const char* horizon;
  const char* horizonTip;
  const char* clearRating;
  const char* clearRatingHow;
  const char* clearRatingTip;
  // How far Back and Forward go (printf: seconds, minutes).
  const char* skip;
  const char* skipTip;
  const char* bigSkip;
  const char* bigSkipTip;
  const char* seconds;
  const char* minutes;
  // Grip combinations: the well under the drawings that shows the buttons'
  // jobs alone or with grip held, and in that view: a button's tooltip
  // (printf: its name), the chooser's hand line (printf: the hand), the
  // notice's start (printf: the button, lower case), Nothing's tooltip,
  // Reset's line, and why a button that chooses takes no grip job.
  const char* buttons;
  const char* withGripHeld;
  const char* gripPlus;
  const char* handWithGrip;
  const char* withGrip;
  const char* gripNothingTip;
  const char* resetGripTip;
  const char* chooserVolumeTip;
  // A control's name as a label (the chooser's header, tooltips; where its
  // glyph is missing), where its name in a sentence (ControllerStrings)
  // differs: the trigger, the bumper, a stick's click, the grip, the stick;
  // and the bumper after a hand's letter in the chooser ("L bumper").
  const char* triggerName;
  const char* bumperName;
  const char* stickClickName;
  const char* gripName;
  const char* stickName;
  const char* bumperTag;
  // The grip chooser's way back to doing what the button does alone, and
  // its tooltip; a button's tooltip in the grip view while it has no grip
  // job (printf: its name).
  const char* sameAsAlone;
  const char* sameAsAloneTip;
  const char* gripInheritsTip;
  // The D-pad's directions as button names (the chooser's header, tooltips;
  // where their glyphs are missing).
  const char* dpadUpName;
  const char* dpadDownName;
  const char* dpadLeftName;
  const char* dpadRightName;
  // Labels of the page's own for what the menu or first-run also names:
  // the grip's Move, the stick's Seek, and Height (the stick with grip held,
  // and its gesture).
  const char* move;
  const char* seek;
  const char* height;
};

// The gestures (controls.h): the values a twist can change, where the app
// has no name for them already, and the value chooser's sections.
struct GestureStrings {
  const char* room;   // a section: Opacity, Match the room's strengths, Remove background's
  const char* place;  // ... the viewpoint and the flat screen
  const char* screenDistance;
  const char* screenSize;
  const char* screenElevation;
  const char* screenCurve;
  const char* scrub;   // where the video is, moved by the twist
  const char* rating;
  const char* grouped;  // printf: a group's name, then the value's ("Subtitles: Size")
  const char* background;  // that group's name for Remove background's values, kept short
  // Why a twist changes nothing now, where the buttons' jobs have no words for it.
  const char* needsMatchRoom;
  const char* needsRemoveBackground;
  const char* nothingRemoved;  // Remove background's Automatic found nothing to remove
};

// Settings' Controls, its Gestures view (menu_gestures.cpp): the list, its
// rows' tooltips, the notice after a change (shown by menu_controls.cpp), and
// the editor.
struct GesturePageStrings {
  // Add gesture, its tooltip, and why it is greyed out (printf: the most).
  const char* add;
  const char* addTip;
  const char* fullTip;
  // A gesture's row: its tooltip (printf: its buttons in a sentence, the
  // value; and with the job a tap does), and its ×'s.
  const char* rowTip;
  const char* rowTapTip;
  // ... added where its button chooses (printf: that button in a sentence).
  const char* choosesTip;
  const char* removeTip;
  // A button's label in the Buttons view, for each gesture it is in (printf:
  // the gesture's buttons, the value).
  const char* labelTip;
  // The notice after a change (printf: the buttons, then the values).
  const char* nowDoes;
  const char* noLonger;
  // The gestures that can't be changed: a tooltip's end (printf: what it
  // does), Resize's name, the movements and where.
  const char* fixedTip;
  const char* resize;
  const char* drag;
  const char* move;
  const char* click;
  const char* surround;
  const char* onMenu;
  // Buttons both controllers have, as a gesture's on one of them (printf:
  // the buttons): "Right A"; after another button ("Left grip + right A").
  const char* rightName;
  const char* leftName;
  const char* rightNext;
  const char* leftNext;
  // Move the menu's tooltip.
  const char* moveMenuTip;
  // The editor: its title, the first step's line and its mistakes, what it
  // shows before a button is held, the hand line for both, Back's tooltip.
  const char* addTitle;
  const char* hold;
  const char* noneHeld;
  const char* oneController;
  const char* twoAtMost;
  const char* triggerAlone;
  const char* chooses;
  const char* noRoomLeft;
  const char* noRoomRight;
  const char* noRoomEither;
  const char* bothControllers;
  const char* backTip;
  // ... the second step: Change button and its tooltip, the hands' tooltip,
  // Remove and its tooltip, and where a value works.
  const char* changeButton;
  const char* changeButtonTip;
  const char* handTip;
  const char* remove;
  const char* removeGestureTip;
  const char* onlySurround;
  const char* onlyFlat;
  const char* onlyRoom;            // Opacity: where the headset shows the room
  const char* onlyMatchRoom;       // Match the room's strengths
  const char* onlyRemoveBackground;  // Remove background's sliders
  const char* onlyVideo;           // Scrub
  const char* onlyRated;           // Rating: a video of the library's, not a stream
  // With grip held, the trigger's label: its tooltip (printf: the value),
  // without a gesture, and with another on each hand (printf: the left
  // one's value, the right one's).
  const char* gripTriggerTip;
  const char* gripTriggerNothingTip;
  const char* gripTriggerHandsTip;
  // Your controllers: after the grip's line, its gesture with the trigger
  // (printf: the value); the volume's hint with one button (printf: its
  // name).
  const char* moveTwist;
  const char* volumeOneHint;
};

// What happens when a video ends (AfterVideo): the strip's button right of
// Next and its list.
struct AfterVideoStrings {
  const char* choices[4];  // by AfterVideo; the button's tooltip is the chosen one
  const char* tips[4];     // Repeat's and Shuffle's say that they aren't kept
};

// Video settings' colour balance (colour_balance.h) in the Picture group, and
// Match the room (room_light.h) in the Passthrough group.
// Video settings' Audio & subtitles tab.
struct SoundStrings {
  const char* section;
  const char* group;
  const char* all;
  const char* mix;
  const char* room;
  const char* trim;
  const char* trimHint;
  const char* resetHint;
  const char* follow;
  const char* followHint;
  const char* vrBypass;
  const char* audioBypass;
  const char* reflections;
  const char* reflectionsHint;
  const char* dialogue;
  const char* dialogueHint;
  const char* reduce;
  const char* reduceHint;
  const char* surround;
  const char* surroundHint;
  const char* lfe;
  const char* lfeHint;
  const char* maxVolume;  // choice: the highest the volume goes, percent
  const char* maxVolumeHint;
  const char* audioOffset;  // the sound earlier or later than the picture, milliseconds
  const char* audioOffsetHint;
  const char* spatialAudio;
  const char* spatialAudioHint;
  const char* soundstageWidth;
  const char* soundstageWidthHint;
  const char* roomEffect;
  const char* roomEffectHint;
};

struct ColourBalanceStrings {
  const char* warmth;
  const char* tint;
  const char* exposure;
  const char* tipWarmth;
  const char* tipTint;
  const char* tipExposure;
  const char* tipReset;  // the Picture group's Reset
  const char* matchRoom;  // a switch
  const char* reading;  // its label while it reads
  const char* failed;   // ... for a few seconds after a reading failed
  const char* tipMatchRoom;
  const char* tipMatchRoomHidden;  // the room isn't shown (passthrough off, Opacity at 100 %)
  const char* readAgain;           // the button beside the switch while it is on (tooltip)
  // Advanced, for all videos: how much of the room's light it applies.
  const char* matchColour;
  const char* matchBrightness;
  const char* tipMatchColour;
  const char* tipMatchBrightness;
};

// Deleting the playing file (docs/alpha/delete-file.md): the delete
// dialog, and why a deletion failed.
struct DeleteStrings {
  const char* onDevice;  // where the file is
  const char* onServer;  // printf: the SMB server's name
  const char* forGood;
  const char* deleteButton;
  const char* removeDownload;  // a downloaded copy: only it
  const char* everywhere;      // ... it and its source
  const char* sourceChanged;   // ... refused: the source isn't the video downloaded
  const char* deleting;
  const char* changed;
  const char* gone;
  const char* notAFile;
  const char* denied;
  const char* inUse;
  const char* offline;
  // A Stash scene's file (Send to Stash on).
  const char* inStash;           // where a scene played from Stash's stream is
  const char* stashTrash;        // in place of forGood: Stash has a trash folder
  const char* stashAlso;         // the scene goes too
  const char* stashKeepsOther;   // the scene has one other file
  const char* stashKeepsOthers;  // printf: how many other files
  const char* stashLists;        // Stash couldn't delete it; deleted here
  const char* stashUnsure;       // ... as Stash's files didn't show which it is
  const char* stashKeptHere;     // Stash deleted its file, the one here failed its check
  const char* deletedTitle;      // the dialog after, with stashLists
  const char* tipNeedsSendToStash;
  const char* tipStashDown;
};

// What's new (menu_whats_new.cpp): the release notes after an update, also
// opened from Settings → Help. The notes themselves stay English.
struct WhatsNewStrings {
  const char* title;             // also Help's button
  const char* close;             // also the update dialog's
  const char* showAfterUpdates;  // a switch: it opens by itself after an update
  const char* updatedFrom;       // printf: the version before, this one
};

// Funscripts played on a device through Intiface (script_player.h): the
// The headset's video decoder refused a video while Steam holds part of it
// (decoder_holders.h): the dialog offering to free it, and the notice when
// it is still busy.
struct DecoderBusyStrings {
  const char* title;
  const char* explain;
  const char* free;      // the dialog's button
  const char* freeing;   // the notice meanwhile
  const char* busy;      // the notice instead of playbackFailed
  const char* always;    // the dialog's button: free it, and from now on without asking
  const char* setting;   // Video settings → Display: the same, switched on or off
  const char* settingHint;
};

// Settings group, the address being typed, and the strip's label. "Intiface"
// and "funscript" are names, and the quoted Intiface setting is English there.
struct ScriptStrings {
  const char* group;
  const char* use;      // the switch in General
  const char* useHint;
  const char* address;
  const char* thisComputer;  // the address field while empty on a PC
  const char* notSet;        // ... and on a headset
  const char* addressHint;   // under the field being typed into
  const char* addressLocal;  // ... on a PC, after it
  const char* save;
  // How far the way to a device has got (ScriptLink).
  const char* connecting;
  const char* noAddress;
  const char* noServer;
  const char* noDevice;
  const char* ready;      // printf: the device's name
  const char* readyMore;  // printf: a device's name, how many others
  const char* offset;
  const char* offsetHint;
  const char* rangeLow;
  const char* rangeHigh;
  const char* rangeHint;
  const char* motion;  // the group of the timing and the stroke
  // The strip's label while the video has a script, and its tooltips.
  const char* label;
  const char* tipPlaying;  // printf: the device's name
  const char* tipNoDevice;
};

// Movie and TV servers: home, connection state and Settings.
struct MovieTvStrings {
  const char* linkTitle;  // %s: service
  const char* linkPrompt;
  const char* waitingApproval;
  const char* useToken;
  const char* chooseTitle;  // %s: service
  const char* remoteAccess;
  const char* review;
  const char* nearbyTitle;  // %s: service
  const char* searchAgain;
  const char* manualAddress;
  const char* approveElsewhere;
  const char* getCode;
  const char* passwordMethod;
  const char* signInHere;
  const char* usePassword;
  const char* quickPrompt;  // %s: server
  const char* continueWatching;
  const char* nextUp;
  const char* recentMovies;
  const char* recentShows;
  const char* libraries;
  const char* emptyHome;
  const char* favorite;
  const char* addFavorite;
  const char* removeFavorite;
  const char* watched;
  const char* allWatched;
  const char* markWatched;
  const char* markUnwatched;
  const char* markAllWatched;
  const char* markAllUnwatched;
  const char* markEpisodeWatched;    // printf: episode number
  const char* markEpisodeUnwatched;  // printf: episode number
  const char* yourRating;
  const char* watchStatus;
  const char* notWatched;
  const char* inProgress;
  const char* favorites;
  const char* fourStarsUp;
  const char* threeStarsUp;
  const char* anyRating;
  const char* unrated;
  const char* filters;
  const char* clearFilters;
  const char* noMatches;
  const char* filteredCount;  // printf: matching count and total as strings
  const char* scoreAtLeast;
  const char* genre;
  const char* year;
  const char* decade;
  const char* ageRating;
  const char* resolution;
  const char* sd;
  const char* hd;
  const char* fourK;
  const char* threeD;
  const char* hasSubtitles;
  const char* tags;
  const char* seriesStatus;
  const char* continuing;
  const char* ended;
  const char* studio;
  const char* network;
  const char* soundLanguage;
  const char* subtitleLanguage;
  const char* country;
  const char* videoCodec;
  const char* audioCodec;
  const char* subtitleCodec;
  const char* dynamicRange;
  const char* unmatched;
  const char* sortTitle;
  const char* releaseDate;
  const char* dateAdded;
  const char* dateWatched;
  const char* runtime;
  const char* mostPlayed;
  const char* random;
  const char* shuffleAgain;
  const char* latestEpisode;
  const char* movies;
  const char* shows;
  const char* videos;
  const char* people;
  const char* collections;
  const char* playlists;
  const char* unsupportedItem;
  const char* castAndCrew;
  const char* genresAndTags;
  const char* cast;
  const char* directed;
  const char* wrote;
  const char* asRole;  // printf: character name
  const char* all;
  const char* search;
  const char* noResults;
  const char* searchHint;
  const char* loading;
  const char* noDirectPlay;
  const char* noVersions;
  const char* noDetails;
  const char* multipleParts;
  const char* playbackDenied;
  const char* noTranscode;
  const char* videoCopyFailed;
  const char* originalRequired;
  const char* trackUnavailable;
  const char* seasons;
  const char* episodes;
  const char* play;
  const char* resume;
  const char* fromStart;
  const char* more;
  const char* less;
  const char* emptyLibrary;
  const char* noEpisodes;
  const char* ascending;
  const char* descending;
  const char* fileDetails;
  const char* deleteFromServer;
  const char* deleteEffect;
  const char* deleteFolder;
  const char* deleteMatching;
  const char* deleteCompanions;
  const char* deleteDenied;
  const char* deleteChanged;
  const char* deleteUnknown;
  const char* version;
  const char* nextEpisode;
  const char* critics;
  const char* audience;
  const char* connecting;
  const char* connected;
  const char* savedServers;
  const char* shared;
  const char* owner;
  const char* connections;
  const char* localOnly;
  const char* direct;
  const char* directRelay;
  const char* localHint;
  const char* directHint;
  const char* relayHint;
  const char* typedHint;
  const char* remoteHint;
  const char* passHint;
  const char* relayFallback;  // %s: total bitrate limit in Mbit/s
  const char* remotePlayback;
  const char* sharedPass;
  const char* requiresMode;  // %s: minimum connection mode
  const char* localRoute;
  const char* remoteRoute;
  const char* relayRoute;  // %s: total bitrate limit in Mbit/s
  const char* retryLocal;
  const char* waitDirect;
  const char* modeBlocked;
  const char* routeLimit;
  const char* routeUnsupported;
  const char* away;
  const char* signIn;
  const char* tooOld;  // printf: minimum version
  const char* link;
  const char* linkAgain;
  const char* signInRequired;
  const char* wrongAccount;
  const char* enterAddress;
  const char* addressHint;
  const char* signInAgain;
  const char* passwordHint;
  const char* quickConnect;
  const char* quickConnectHint;
  const char* quickConnectFailed;
  const char* moreServers;
  const char* manual;
  const char* token;
  const char* certificate;  // printf: host
  const char* risk;
  const char* refused;
  const char* accessDenied;
  const char* wrongServer;
  const char* invalidAddress;
  const char* useLink;
  const char* noServers;
  const char* expired;
  const char* invalidReply;
  const char* saveFailed;
  const char* retrySave;
  const char* clearPictures;
  const char* clearHint;
  const char* forget;
  const char* forgetHint;
  const char* forgetDownloads;
  const char* keepCopies;
  const char* removeCopies;
  const char* mediaServers;
  const char* addMediaServer;
  const char* addAnother;
  const char* find;
  const char* connectedCount;  // %s: number of connected servers
  const char* offline;
  const char* retry;
  const char* manage;
  const char* rename;
  const char* enabled;
  const char* automaticHint;
  const char* clearCap;
};

// Settings' Remote control: other apps control playback over DeoVR's
// protocol (deo_remote.h).
struct RemoteControlStrings {
  const char* group;
  const char* use;
  const char* hint;  // what it is for, and that anything on the network can use it
  // How it is doing (RemoteControlStatus), shown while it is on.
  const char* starting;
  const char* listening;  // printf: this device's address, the port
  const char* port;       // printf: the port (no address found)
  const char* noApp;      // ... after the address and port
  const char* oneApp;
  const char* apps;       // printf: how many
  const char* portInUse;  // printf: the port
  const char* failed;
};

// Relay's words for the tabs and choices of YouTube and Twitch.
struct RelayChoiceStrings {
  const char* subscriptions;
  const char* live;
  const char* channels;
  const char* following;
  const char* categories;
  const char* topStreams;
  const char* pastBroadcasts;
  const char* videos;
  const char* anyFormat;
  const char* allVr;
  const char* relevance;
  const char* popularity;
  const char* anyTime;
  const char* liveNow;
  const char* today;
  const char* thisWeek;
  const char* thisMonth;
  const char* thisYear;
  const char* anyLength;
  const char* under3;
  const char* from3To20;
  const char* over20;
  const char* mostViewers;
  const char* recentlyWatched;
  const char* newest;
  const char* mostViewed;
  const char* trending;
  const char* allLanguages;
  const char* otherLanguage;
  const char* allVideos;
  const char* noShorts;
};

// VideoFrameVR Relay (relay_link.h): Settings' group, its rows, and
// what the headset says of it. `name` is the program's, in every sentence
// that names it; the PC's name is the one it gave.
struct RelayStrings {
  RelayChoiceStrings choices;
  const char* enable;
  const char* devices;
  const char* both;
  const char* standalone;
  const char* pcHint;
  const char* pairPc;
  const char* pairCode;
  const char* connected;  // printf: PC name
  const char* localSetup;
  const char* downloadHint;
  const char* downloadTools;
  const char* installing;
  const char* setupFailed;
  const char* setup;
  const char* manage;
  const char* open;
  const char* addPc;
  const char* pc;
  const char* onPc;
  const char* chooseDevice;
  const char* inUse;
  const char* ready;
  const char* online;
  const char* offline;
  const char* listening;
  const char* networkHint;
  const char* starting;
  const char* tools;
  const char* remove;
  const char* removeWhat;
  const char* removeChannel;
  const char* removeFailed;
  const char* expires;
  const char* expired;
  const char* settings;
  const char* localSources;
  const char* name;
  const char* section;  // Settings' section: the program's short name, kept in every language
  const char* use;   // printf: the program's name
  const char* hint;  // what Use Relay is for
  // Where the link stands (RelayStatus), shown while it is on.
  const char* looking;     // printf: the PC's name, or the program's
  const char* notFound;    // printf: PC or program name; what to check
  const char* several;     // printf: the program's name; choose a PC
  const char* choosePc;
  const char* chooseRelay;
  const char* local;
  const char* useLocal;
  const char* pcOnly;
  const char* noPc;
  const char* localHint;
  const char* getLocal;
  const char* checkLocal;
  const char* autoUpdate;
  const char* askAutoUpdate;
  const char* yes;
  const char* no;
  const char* checkingLocal;
  const char* install;
  const char* update;
  const char* available;  // printf: version, download size in MiB
  const char* downloading;  // printf: percent
  const char* verifying;
  const char* staged;  // printf: version
  const char* upToDate;  // printf: version
  const char* restored;
  const char* noRelease;
  const char* checkFailed;
  const char* invalidRelease;
  const char* installStorage;
  const char* installBusy;
  const char* localFailed;
  const char* interrupted;
  const char* recover;
  const char* gone;
  const char* confirmStop;
  const char* stopVideo;
  const char* localConflict;
  const char* localPending;
  const char* preferred;   // printf: the PC to try first
  const char* prefer;
  const char* preferHint;
  const char* connectToShare;  // printf: PC name
  const char* share;
  const char* shareHint;
  const char* stopSharing;
  const char* stopHint;
  const char* approval;
  const char* waiting;
  const char* syncing;
  const char* current;
  const char* pending;  // printf: PC name
  const char* conflict;
  const char* syncFailed;
  const char* storage;
  const char* tooLarge;
  const char* saveFailed;
  const char* morePcs;
  const char* pair;
  const char* connecting;  // printf: the PC's name
  const char* pairing;     // printf: the PC's name; the code shows under it
  const char* enterCode;   // printf: the program's name
  const char* confirm;
  const char* lost;        // printf: the PC's name
  const char* refused;     // printf: the PC's name (it gave no reason)
  const char* timedOut;    // the code wasn't confirmed in time
  const char* tryAgain;    // a button, after those two
  const char* forget;
  const char* forgetHint;
  const char* pairAgain;   // printf: the program's name; a notice while Settings doesn't show
  // Its page (menu_relay.cpp): the search's hint; a card pressed while
  // its video is looked up; the lists couldn't be had (printf: the PC's
  // name, or the program's), or it has none (the same); the tabs that
  // don't fit, listed under it.
  const char* search;
  const char* searchSource;  // printf: service name
  const char* noSubscriptions;
  const char* noSubscriptionsHint;
  const char* searchVideos;
  const char* searchChannels;
  const char* searchLive;
  const char* searchCategories;
  const char* mixed;
  const char* noResults;
  const char* widen;
  const char* loaded[4][2];  // videos, channels, categories, results; one/many, printf: count
  const char* added;
  const char* loadingMore;
  const char* loadingVideos;
  const char* slow;
  const char* retry;
  const char* retryFormat;
  const char* end;
  const char* broadcasts;
  const char* watching;
  const char* browseFailed;
  const char* sources;
  const char* sourceOptions;
  const char* sourceRejected;
  const char* noImports;
  const char* opening;
  const char* listsFailed;
  const char* noLists;
  const char* more;
};

// The app lock (app_lock.h): Settings' group and its row, and the PIN's page.
struct AppLockStrings {
  const char* group;  // also the PIN's page's title
  const char* hint;   // what it locks
  const char* set;
  const char* manage;  // with a PIN set: opens its page
  const char* change;
  const char* remove;
  // What the page asks for.
  const char* enter;
  const char* enterNew;
  const char* again;
  // Its message line.
  const char* digits;  // a new PIN's length
  const char* wrong;
  const char* mismatch;
  const char* wait;  // printf: the time left ("0:30")
  // Its page: all of the app, or the sources below; and the padlock.
  const char* whole;
  const char* only;  // also what hides them
  const char* show;
  const char* hide;
};

struct SubtitleSearchStrings {
  const char* find;
  const char* server;
  const char* direct;
  const char* sends;
  const char* temporary;
  const char* download;
  const char* loaded;
  const char* previous;
  const char* next;
  const char* searching;
  const char* fetching;
  const char* empty;
  const char* unavailable;
  const char* denied;
  const char* expired;
  const char* quota;
  const char* failed;
  const char* loadFailed;
};

struct SponsorBlockStrings {
  const char* title;
  const char* explanation;
  const char* promotions;
  const char* highlights;
  const char* sections;
  const char* categories[static_cast<int>(SponsorCategory::Count)];
  const char* category(SponsorCategory c) const { return categories[static_cast<int>(c)]; }
  const char* showInBar;
  const char* askOnLoad;
  const char* showLabel;
  const char* seekBack;
  const char* offHint;
  const char* restore;
  const char* skipSponsor;
  const char* skipSelfPromo;
  const char* skipInteraction;
  const char* jumpToHighlight;
  const char* skipPreview;
  const char* skipHook;
  const char* skipFiller;
  const char* skipNonMusic;
};

// The open video's chat on its tablet (chat_tablet.h).
struct ChatStrings {
  const char* show;  // the strip's button
  const char* hide;
  const char* textSize;  // the strip's button beside it, while chat shows
  const char* connecting;
  const char* waiting;  // not connected: tried again soon
  const char* none;     // there is none to read
  const char* needed;   // a button that moves or sizes it, while it is hidden
  const char* empty;    // connected, nothing written yet
};

// All text shown in VR.
struct Strings {
  const char* noVideo;
  const char* loading;
  const char* buffering;  // over the picture while a video waits for data
  // A live stream's, on the seek bar where a video's time is: its mark, the
  // mark's tooltip while it is behind (a press goes to the newest part),
  // and what it says once the stream has ended.
  const char* live;
  const char* goToLive;
  const char* skipIntro;
  const char* skipCredits;
  const char* skipMuted;
  const char* twitchMuted;
  ChatStrings chat;
  SponsorBlockStrings sponsorBlock;
  const char* skipFloating;
  const char* skipFloatingHint;
  const char* skipIntroProvider;
  const char* skipBar;
  const char* skipAutomatic;
  const char* liveEnded;
  const char* waitingDownload;  // ... a partial download, for data its download hasn't brought yet
  const char* playbackFailed;
  const char* gpuMemoryWarningTitle;
  const char* gpuMemoryWarningDetail;
  // In a window on a PC when the app can't start.
  const char* startOtherCard;
  const char* startDriver;
  const char* libraryWarningTitle;
  const char* libraryWarningDetail;
  const char* updateSteamosTitle;
  const char* updateSteamosDetail;
  const char* discEncrypted;  // instead of playbackFailed: an encrypted Blu-ray disc image
  const char* partialFailed;  // instead of playbackFailed: a partial download
  const char* serverUnreachable;  // ... a link whose server couldn't be reached
  const char* serverRefused;      // ... a link whose server answered with an error
  const char* notVideo;           // ... what arrived isn't a video (a web page, a damaged file)
  const char* photoFailed;    // a photo that can't be read or decoded
  const char* format;
  const char* projections[8];  // by Projection value
  const char* stereo[3];
  const char* passthrough;
  const char* passthroughHint;
  const char* recenter;
  const char* settings;
  const char* back;
  const char* noVideos;
  const char* noSubtitleFiles;
  const char* chooseSubtitleFile;
  const char* noAudio;
  const char* subtitles;
  const char* off;
  const char* on;
  const char* track;
  const char* subtitles3d;
  const char* subtitlesCurved;
  const char* subtitlesInPicture;  // why subtitles3d is greyed out
  const char* subtitleFromFile;
  SubtitleSearchStrings subtitleSearch;
  const char* space;
  const char* paste;
  const char* deleteTitle;
  const char* deleteFailed;
  const char* cancel;
  const char* ok;
  const char* quitTitle;
  const char* quit;
  const char* picture;
  const char* brightness;
  const char* contrast;
  const char* saturation;
  const char* zoom;
  const char* reset;
  const char* projectionShort[8];   // format tiles
  const char* stereoShort[3];
  // Tooltips of icon buttons.
  const char* tipDelete;
  const char* tipPrevious;
  const char* tipNext;
  const char* tipPlay;
  const char* tipPause;
  const char* tipStop;
  const char* tipMute;
  // Loop part's (MenuCommand::CycleLoop): what its next press does.
  const char* tipLoopFrom;
  const char* tipLoopTo;
  const char* tipLoopOff;
  const char* tipSlideshow;
  const char* deletePhotoTitle;
  const char* tipDeletePhoto;
  const char* sortModes[14];  // by FolderListing::Order
  const char* sortFields[7];  // name, date, size, rating, plays, last played, date added
  const char* tipTop;
  const char* tipBottom;
  const char* tipGallery;
  const char* tipList;
  const char* pinFolder;
  const char* unpinFolder;
  const char* folderUnavailable;
  const char* previousPlaces;
  const char* morePlaces;
  const char* browsingEnvironment;
  const char* playbackEnvironment;
  const char* sameAsBrowsing;
  const char* environment;      // list: what surrounds the flat screen (Environment)
  const char* environments[kEnvironmentCount];  // in Environment order
  const char* recenterIn;  // printf format with one %d (seconds)
  const char* subtitleSize;
  const char* subtitleRaise;
  const char* subtitleDistance;
  const char* chapter;
  const char* streamQuality;
  const char* bestQuality;
  // After a size, when a video's sizes differ in what they show: its VR
  // picture, or a flat one.
  const char* streamVr;
  const char* streamFlat;
  const char* flatAtThisQuality;  // a VR video opened at a size that is its flat picture
  const char* qualityWithSound;  // separate sound failed; the remaining sizes may be lower
  const char* flatWithSound;     // only the flat picture has working sound
  const char* automaticQuality;
  const char* originalQuality;
  const char* defaultQuality;
  const char* automaticCap;
  const char* directPlay;
  const char* remux;
  const char* audioConversion;
  const char* videoTranscode;
  const char* changingStream;  // printf: requested quality or track
  const char* tipSearchFolder;
  const char* clear;
  const char* noMatches;  // printf format: the search words
  const char* matches;    // printf format: matches, total
  const char* greenScreenHint;
  const char* greenScreenOwnMask;
  const char* passthroughGroup;  // video settings: the group with the mask and the green screen
  const char* opacity;
  const char* opacityHint;
  const char* opacityOverlay;  // printf format with one %d (percent), shown as a twist changes it
  const char* packedMask;
  const char* packedMaskHint;
  const char* secondLayer;  // a packed mask's hideable second layer (shown while on)
  const char* secondLayerHint;
  const char* keyStrength;
  const char* keySoftness;
  const char* keySpill;
  const char* keyShrink;
  const char* greenScreenResetHint;
  // The background key's Background row (VideoSettings::colourKeyed()): its
  // choices, each with a tooltip, and what its button says: the choice, a
  // colour picked, or (Automatic) that the video is being checked. A swatch
  // beside it shows the colour removed.
  const char* keyBackground;
  const char* keyBackgroundHint;
  const char* keySources[3];  // Automatic, Green screen, Solid colour …
  const char* keySourceHints[3];
  const char* keyPicked;
  const char* keyChecking;
  // Picking its colour: what the strip says, and under it, or instead why
  // the last press took none (KeyPickNote).
  const char* keyPick;
  const char* keyPickDetail;
  const char* keyPickUneven;
  const char* keyPickUnreadable;
  const char* halfSbs;  // format tile: flat 3D with half-squeezed eyes
  const char* halfTb;
  const char* halfPackedHint;
  const char* display;       // video settings: the section of the settings for every video
  const char* videoMipmaps;  // choice: which videos are sampled through mipmaps, the others at full size
  const char* videoMipmapsChoices[3];  // Off, 2D only (flat mono videos), All videos
  const char* antiShimmer;   // choice: how much fine lines are smoothed with mipmaps off
  const char* antiShimmerLevels[3];  // off, on, strong
  const char* antiShimmerHint;       // what it does; Strong's cost
  const char* antiShimmerFrameHint;  // ... on the Frame, where Strong costs more
  const char* antiShimmerMipmaps;    // not used while Video mipmaps is All videos
  const char* antiShimmer2dMipmaps;  // ... used only for VR and 3D videos while it is 2D only
  const char* sharpen;       // followed by the strength
  const char* toneLook;      // toggle: tone curve and vignette
  const char* toneLookHint;
  const char* tvGamma;       // global toggle: BT.1886 conversion
  const char* tvGammaHint;
  const char* deinterlace;   // global toggle: interlaced video without comb lines
  const char* deinterlaceHint;
  const char* eyeResolution;       // eye image size (video and menus), followed by the factor and pixels
  const char* resolutionOverride;  // printf format: this run's eye image pixels are the command line's
  const char* resolutionLimited;   // printf format: the scale SteamVR or the GPU allowed
  const char* resolutionChanged;   // printf format: 1× is now the panel's pixels; the nearest size
  const char* refreshRate;         // choice: the headset's refresh rate (Frame)
  const char* refreshRateChoice;   // printf format: a rate in Hz
  const char* foveation;           // choice: how much less detail away from where you look
  const char* foveationLevels[5];  // off, low, medium, high, custom
  const char* foveationHint;
  const char* showFoveation;
  const char* showFoveationHint;
  const char* frameReuse;  // toggle: frames that would look like the last one are not drawn
  const char* frameReuseHint;
  const char* sharpArea;
  const char* sharpBins[2];
  const char* sharpSizeHint;
  const char* foveationRing;
  const char* foveationOutside;
  const char* foveationRates[2];
  const char* foveationSame;
  const char* advancedSettings;
  const char* sharpBinsUsage;
  const char* foveationRingUsage;
  const char* refreshRateHelp;
  const char* refreshRateUsage;
  const char* refreshRateUnavailable;
  const char* refreshRateOffered;
  const char* refreshRateCurrent;
  const char* refreshRateRequested;
  const char* refreshRateChanged;
  const char* unknownOption;
  const char* tipParent;
  const char* done;
  const char* readingFolder;
  const char* groupMenu;  // settings group titles
  const char* general;    // Settings' first section: everything but Stash
  const char* stereoFocus;
  const char* groupScreen;  // the flat screen's size, distance, elevation and curve
  const char* image;        // video settings: the image group, for all videos
  const char* thisVideo;    // ... its sections: the running video's settings (and display)
  const char* thisVideoClosed;  // ... greyed out while no video is open: why
  const char* performance;  // ... the group with the eye images' size and the refresh rate
  const char* greenScreenOn;
  const char* videoSettings;
  const char* tabMainMenu;
  const char* quitApp;
  const char* fileExplorer;
  const char* placeHome;
  const char* placeVideos;
  const char* placeFileSystem;
  const char* sortBy;
  const char* backspace;
  const char* shift;
  const char* symbolKeys;  // the keyboard's key to its symbols
  const char* letterKeys;  // ... and back to the letters
  const char* hide;
  const char* groupPlayback;
  const char* showEndTime;
  const char* endsAt;  // strftime: local time
  const char* resume;  // the setting
  const char* resumeHint;
  const char* seekPreview;
  const char* seekPreviewHintFrame;
  const char* showPerformance;  // the setting: the performance readout (performance_readout.h)
  const char* showPerformanceHint;
  const char* vibration;  // the setting: controllers buzz on clicks, seeks and grabs
  const char* vibrationHint;
  const char* showControllerModels;
  const char* showControllerModelsHint;
  const char* groupControllers;  // the settings' group with the two above
  // The readout's lines; printf formats where marked.
  const char* perfHeadset;        // printf: frames drawn per second, the headset's rate
  const char* perfVideo;          // printf: new video frames per second, the file's rate
  const char* perfVideoUnknown;   // printf: ... the file's rate not known
  const char* perfNoVideo;
  const char* perfPaused;
  const char* perfWaiting;        // loading or seeking
  const char* perfDropped;        // printf: drops in the last seconds, seconds, drops since, perfSince*
  const char* perfSinceOpen;
  const char* perfSinceSeek;
  const char* perfSize;           // printf: eye image pixels across
  const char* perfGpu;            // printf: GPU milliseconds per headset frame
  const char* perfSharp;          // printf: the sharp area, degrees across and down
  const char* perfSoftware;       // mpv's decoder is software
  const char* perfDirect;         // the eyes sample decoded frames (docs/vulkan-renderer.md 11)
  const char* perfMpv;            // ... mpv draws them
  const char* showHiddenItems;  // hidden files and shares, in every list
  const char* thumbnails;  // the setting
  const char* thumbnailsHint;
  const char* menuDistance;  // how far away the menu opens (Settings::menuDistance)
  const char* menuDistanceHint;
  const char* menuTilt;  // the menu opens tilted sideways as the head is (Settings::menuTilt)
  const char* menuTiltHint;
  // The menu over 3D video in front of what is behind it (menu_depth.h), and
  // the nearest it comes.
  const char* menuDepth;
  const char* menuDepthHint;
  const char* menuNearest;
  const char* menuNearestHint;
  const char* library;  // Pinned, the videos in pinned folders
  const char* tipSearchLibrary;
  const char* libraryEmpty;
  const char* libraryEmptyStash;  // ... where to find scenes when synced
  const char* libraryNoMatches;  // printf format: the search words
  const char* libraryShowsNone;  // what Show leaves of the videos is nothing
  const char* lengthColumn;      // the File explorer's and the Library's lists' Length heading
  const char* libraryCount;      // printf format: videos
  const char* libraryCountOne;   // ... one
  const char* libraryMatches;    // printf format: matches, videos
  const char* libraryCountSoFar;  // printf format: videos (a pin's first look still runs)
  const char* libraryShows[4];    // All, Not played, Played, Rated
  const char* libraryUpToDate;    // printf format: how long ago the last look was
  const char* libraryLooking;     // printf format: percent
  const char* libraryLookingUnknown;
  const char* libraryLookWaits;   // a look waits for no video to be open
  const char* tipLookAgain;
  const char* tipLookingNow;
  const char* tipLookWaits;
  const char* tipShuffleVideos;
  const char* libraryNoPinsTitle;
  const char* libraryNoPinsText;
  const char* libraryNoPinsStash;  // ... with Stash on
  const char* openFileExplorer;
  const char* screenDistance;
  const char* screenSize;       // its height, from bottom to top
  const char* screenElevation;  // its centre above the eyes
  const char* screenCurve;
  const char* hideBars;
  const char* screenHint;  // how the controllers change them too
  const char* fixedScreen;
  const char* useRecommendedSeat;
  const char* inRecommendedSeat;
  const char* seatedEyeHeight;
  const char* seatedEyeHeightHint;
  const char* resetSeatHeight;
  const char* screenResetHint;
  StashStrings stash;
  InfoStrings info;
  StashSceneStrings stashScene;
  StashWriteBackStrings stashWriteBack;
  FocusStrings focus;
  const char* tipAdvanced;
  const char* tipMipmaps;
  const char* tipMipmapsFrame;
  const char* tipSharpen;
  const char* tipSharpenFrame;
  const char* tipAntiShimmerFrame;
  const char* tipResolution;
  const char* tipResolutionFrame;
  const char* tipRefreshRate;
  const char* tipFoveationOffFrame;
  const char* tipSharpArea;
  const char* tipFoveationRing;
  const char* tipFoveationOutside;
  const char* tipKey[4];  // strength, shrink, edges, spill
  const char* tipScreenSize;
  const char* tipScreenElevation;
  const char* tipScreenCurve;
  const char* tipHideBars;
  const char* tipRating;
  const char* tipVolume;
  const char* tipSortColumn;
  const char* tipHideKeyboard;
  const char* tipHideServerKeyboard;
  const char* language;
  const char* automaticLanguage;
  const char* languageName;  // native name, shown in every language's chooser
  const char* languageHint;
  FocusStatusStrings focusStatus;
  ReleaseUpdateStrings releaseUpdate;
  DiagnosticsStrings diagnostics;
  NetworkStrings network;
  StashFoldersStrings stashFolders;
  KeyboardStrings keyboard;
  ViewpointStrings viewpoint;
  AutoPassthroughStrings autoPassthrough;
  DriveStrings drives;
  OfflineStrings offline;
  SoftwareDecodingStrings softwareDecoding;
  PlacesStrings places;
  AccentStrings accent;
  PresetStrings presets;
  StashSetupStrings stashSetup;
  SetupStrings setup;
  ControllerStrings controls;
  DeleteStrings deletion;
  AfterVideoStrings afterVideo;
  ColourBalanceStrings colourBalance;
  SoundStrings sound;
  WhatsNewStrings whatsNew;
  ScriptStrings scripts;
  MovieTvStrings movieTv;
  RemoteControlStrings remoteControl;
  RelayStrings relay;
  AppLockStrings appLock;
  JobStrings jobs;
  ControlsPageStrings controlsPage;
  GestureStrings gestures;
  GesturePageStrings gesturePage;
  DecoderBusyStrings decoderBusy;
};

const Strings& strings();
// Choice 0 is Automatic. Persist codes, not positions, in settings.conf.
int languageCount();
const char* languageCode(int choice);
std::string subtitleLanguageCode(int choice);  // explicit choices, with a hyphen before the region
std::string languageName(int choice);
int languageChoice();
void setLanguage(const std::string& code);
// The media server's name wherever the strings name it: "Stash" as they are
// written, another server's ("XBVR"), or every kind's ("Stash or XBVR")
// while none is set up. Main thread; strings read before keep their text.
void setServerName(const std::string& name);
// The strings as they are written, naming Stash: for what only Stash has
// (its login and API key), whichever server strings() names. Main thread.
const Strings& stashOwnStrings();
// ... and naming `name` in Stash's place: for what is said of a kind of
// server that isn't the one in use (its fields, before it is). Main thread.
const Strings& stringsNamed(const char* name);
// The code of the language shown, Automatic resolved ("de", "pt_BR").
const char* shownLanguageCode();

// A time as a clock shows it: "4:05", or "1:04:05" from an hour on.
std::string clockTime(double seconds);
// The viewpoint's place along an axis, in tenths of a percent of the
// sphere's radius (kViewpointUnits): "15 % closer", "10.5 % back" or
// "Centered"; the number alone, "−10.5"; its row's name and tooltip.
std::string viewpointText(ViewAxis axis, int units);
std::string viewpointNumber(int units);
const char* viewpointLabel(ViewAxis axis);
const char* viewpointTip(ViewAxis axis);
