# Changelog

<!--
Shown in the app's What's new, so the format is strict (cmake/changelog.cmake
checks it in release builds). Newest release first:

## 0.2.0 · 2026-11-09
### New
- A line for both devices
- [Frame] A line for the Steam Frame only
### Improved
- [Desktop] A line for the desktop only

Sections, each only if it has lines, in this order: New, Improved, Fixed,
Removed. Every line starts "- ", then optionally "[Frame] " or "[Desktop] ".
-->

## 1.1.0 · 2026-12-28
### New
- Update Relay, then choose Show chat on the playback bar for live Twitch chat and emotes
- Hold grip to move chat, and push the stick sideways to resize it
- Watch films among the trees in Treehouse
- Watch films above the Earth at night in Space station
- Hide selected servers, folders and shares with App lock in Settings → General
- Choose an environment from pictures in Settings → General for Browsing or Playback
- The playback bar shows when your film ends. Switch off Show end time in Settings → General
- [Frame] Choose Update available for Relay updates, or make them automatic in Settings → Relay
- Deinterlace in Video settings → Display removes comb lines from DVDs and TV recordings
- [Desktop] Try Smooth edges in 3D environments in Video settings → Display with a strong graphics card
### Improved
- [Frame] The app starts much sooner
- [Frame] Many performance improvements: VR videos, films and 3D environments use less power
- Many YouTube videos open sooner once you update Relay too
- [Desktop] Skip repeated frames now saves power. If movement looks uneven, turn it off in Video settings → Display
- Some settings moved: subtitles are in Video settings, controller options in Controls
- To see the Funscripts tab, turn on Play funscripts on a device in Settings → General
- Use learned eye tracking now starts off. If you liked it, turn it back on in Focus (all videos)
### Fixed
- [Frame] Some videos froze after you skipped a few times, or played sound without a picture
- Some 3D Blu-rays showed the wrong length, jumped to the wrong place or dropped to 2D
- Looking straight up while lying down could turn the screen or menu upside down
- Without a connection, playback stopped after each episode of a downloaded season
- The app forgot how you sorted Plex, Jellyfin and Emby libraries and Pinned
- Plex users without Plex Pass couldn't download original files
- Many other fixes for playback, sound, resuming and network connections
- [Desktop] Playback could stutter badly on NVIDIA cards when other apps kept the computer busy
- [Desktop] Slow camera pans could hitch in some videos with sound
- [Desktop] Some 3D Blu-rays paused briefly between parts of the film

## 1.0.1 · 2026-12-23
### Fixed
- The dialog could close when you tried to enter a Jellyfin, Emby or Plex address manually

## 1.0.0 · 2026-12-23
### New
- Watch films and TV from Plex, Jellyfin or Emby. Add a server in Settings → Media servers
- [Frame] Watch YouTube and Twitch without a PC. Install VideoFrameVR Relay in Settings → Relay
- [Desktop] Watch YouTube and Twitch with VideoFrameVR Relay. Pair your PC in Settings → Relay
- Two new environments: a living room in Hollywood Hills and a snowy porch at Snow Lodge
- Download films and episodes to watch offline. Your progress syncs when you reconnect
- Use the pencil beside Settings to rearrange the sidebar and hide shortcuts
- Skip intros and credits marked by your server, or skip YouTube sponsors with SponsorBlock
- Keep both Stash and XBVR set up and switch between them in Settings → Media servers
- Rewind a live stream and press LIVE to catch up
- Set Video mipmaps to 2D only to keep Anti-shimmer for VR and 3D
- Share logs privately from Settings → Help and get a code for your bug report
### Improved
- [Frame] High-resolution VR videos use less GPU power
- [Frame] 10-bit AV1 videos play smoothly at 8K
- Each video remembers your audio and subtitle choices
- Open Info while watching to browse the cast, read a synopsis or visit a channel
- Reflections move with the picture in all five cinemas
- With Spatial audio on, playback resumes sooner after a skip
- Over 3D video, the menu now stays at least 40 cm away by default
- [Frame] The battery now shows next to Quit by default
### Fixed
- Some 3D Blu-rays played in 2D, had garbled sound or resumed in the wrong place
- Some full-resolution 3D films looked squeezed or stretched
- [Frame] Some videos juddered, went black after a skip or jumped past the point you chose
- [Frame] Some 8K videos wouldn't open after another video had played
- The app could crash when you closed a slow network stream
- Surround speakers moved when you changed seats and voices echoed too much in large cinemas
- [Frame] Briefly lifting the headset could interrupt playback or send the video backwards
- Stopping during a skip could lose your place
### Removed
- Pinned replaces Library. Find videos available only through Stash or XBVR in Scenes

## 0.12.0 · 2026-12-13
### New
- [Frame] Spatial audio keeps a film's sound at the screen as you turn your head
- [Desktop] Using headphones? Spatial audio in Video settings → Audio keeps sound at the screen
- Watch films in five 3D environments, from a home cinema to a desert drive-in
- The film's colours light up your surroundings, and the house lights dim as it starts
- Flat films start in Home cinema; choose another in Settings → General → Around the screen
- Pick your seat with the menu open, or sit higher or lower with grip and a stick
- Info replaces Scene on the playback strip and shows any video's picture and sound details
- [Desktop] Turn off Show on monitor in Settings → General → Appearance to keep the PC window black
### Improved
- [Frame] Videos use up to 15% less GPU and 7% less CPU, a third less GPU for HDR 180° and 360°
- [Frame] Flat videos stutter less, and 24 and 30 fps films skip needless redraws
- [Frame] Sharpen uses up to 55% less GPU and 1.5 W less power
- Use learned eye tracking is on by default and helps SteamVR's calibration in every app
- [Frame] 180° and 360° videos redraw less while you lean, turn or refocus
- Automatic stereo focus uses less CPU, and 360° cubemap videos less GPU
### Fixed
- Stash could refuse to connect, saying it wasn't Stash, when a filename had odd characters
- [Frame] After the headset slept, 8K videos could fail to start until Steam's helper was ended
- Send to Stash said Stash's existing ratings stay unchanged, but your ratings replace them
- Scrolling a list slowly made the controller buzz over and over
### Removed
- [Frame] Use learned eye tracking under Foveation: the sharp area follows SteamVR's eye tracking

## 0.11.0 · 2026-12-07
### New
- SteamVR around the screen: light shafts, stars and a tiled floor in your SteamVR colours
- With SteamVR around the screen, the room becomes SteamVR's theatre while a picture is open
- Afterglow around the screen: a sunset sky that gives way to the light of the picture
- Hide black bars in Video settings, on by default, leaves out films' black bars
- Raise or lower the flat screen: Elevation in Video settings, or Screen up and Screen down
### Improved
- Films, photos, VR video and the menu take less GPU work to draw
- The night sky has new mountains over a still lake, and takes far less work to draw
- The flat screen can be cinema sized, and a held stick speeds up as you keep pushing
- [Frame] HDR10 and HLG videos use less power
### Fixed
- [Frame] Videos could judder slightly: some new pictures or head turns showed a refresh late
- The flat screen's edges looked jagged when it was tilted or curved
- After Stop, the menu stood in front of an empty screen or in black, not the night sky
- With the menu closed, the trigger at a corner of the flat screen resized it, not moved it
- A short push of the stick with grip held didn't move the viewpoint in 180° and 360° videos

## 0.10.0 · 2026-12-03
### New
- In 3D videos the menu opens in front of what you're looking at (Settings → General → Menu)
- Lock the app with a PIN in Settings → General → App lock
- Viewpoint height and Viewpoint sideways move you up, down or sideways in 180° and 360° videos
- [Frame] Show the headset's battery next to Quit, in Settings → Appearance
- Loop a part of a video from the playback bar, with brackets on the timeline showing it
- Shuffle play in the Library and in any folder
### Improved
- [Frame] The app starts faster and saves power while the menu is open
- Videos resume sooner, from just before where you left off
### Fixed
- Distant things stretched when you looked up in 180° and 360° videos
- Use learned eye tracking could drift from where you looked, so it now starts off
- [Frame] Seeking while paused could leave blocky patches in some videos
- The menu's Back and Forward buttons ignored your Skip setting
- Several Stash and Library fixes, such as saved tags disappearing until the next sync

## 0.9.0 · 2026-11-30
### New
- Your controllers show in your hands while the menu is open, lit by the menu and the video
- Maximum volume in Video settings → Display: quiet videos can play up to 200 % louder
- Audio timing, beside it, moves the sound earlier or later for Bluetooth headphones
### Improved
- Previous, Next and the slideshow follow the order a folder is sorted in the file browser
- Motion distance starts at 75 cm, unless you already chose your own
### Fixed
- Flat 2:1 videos with no format in their name, like TV episodes, opened as 180° 3D
- Names with numbers sorted out of order, with ep10 before ep2
- A photo that couldn't be read stayed on Loading … for ever
- [Frame] After the headset slept, a new video could show nothing or the last video's picture
- Several Stash fixes: renaming pinned lists, syncing after a failure and images that won't load
- Several menu fixes, such as the menu no longer answering after Save as preset

## 0.8.0 · 2026-11-27
### New
- Let other apps control playback: apps made for DeoVR's remote control can drive the app
- [Frame] Timeline previews: point at the timeline to see the video at that moment
- Videos a browser is still downloading show in the file browser and play as they arrive
- Choose the pointer's colour in Settings → Appearance
- Preview in 3D: timeline previews of 3D videos show each eye its own picture
### Improved
- The menu pointer holds steady when your hand is still
- The pointer's dot is larger, with a dark rim, and its beam stops short of it
- Links remember their format, rating and where you stopped, even under a new address
- Timeline previews bend with the menu, and show 180° and 360° videos as their thumbnails do
- [Frame] Thumbnails appear faster
- A link or stream that runs out of data now says Buffering … instead of freezing
- The menu's Teal colour is now Sky blue, matching the pointer's colours
### Fixed
- Links showed their address and key as their title instead of the file's name
- [Desktop] Videos stayed on Loading … when there wasn't enough GPU memory to play them
- A video opened after another with the same title kept Loading … as its title

## 0.7.0 · 2026-11-22
### New
- Settings → Controls: choose what each button does, and a second job with grip held
- Twist gestures: hold a button or two and turn your wrist to change Volume, Opacity and more
- Many new button jobs, such as Skip, Frame back, chapters, Rating up and Peek at the room
- Blu-ray, DVD and DVB subtitles show on 3D and 180°/360° video
### Improved
- New default button layouts, and the left stick seeks instead of turning the view
- The trigger moves and resizes the flat screen; the grip only moves the menu
### Fixed
- [Frame] Videos couldn't play while Steam held the video decoder; the app now offers to free it
- [Frame] A video could stop with an error if you seeked while it woke from sleep
- Settings and saved logins could be lost if the app crashed while saving them
- A thin line of a closed list could stay along the top of the playback bar
### Removed
- Bindings made in SteamVR's binding editor: choose buttons in Settings → Controls instead

## 0.6.0 · 2026-11-19
### New
- A new look for the whole menu, and fine values open a magnified scale for single steps
- Browse and play an XBVR library as well as Stash, in Settings → Stash / XBVR
- Play a video's funscript on a stroker through Intiface, in Settings → Funscripts
- [Frame] 8-bit AV1 videos play with hardware decoding on SteamOS 0.5.10 and later
- [Desktop] Draw the room in green, in Settings → View, for streaming apps that key out a colour
### Improved
- [Desktop] Passthrough shows the room through the headset's cameras where the runtime allows it
- Finding new videos in large network folders is much faster
- A server's folders are chosen in the file browser instead of typed
- The stick steps the value you point at, instead of turning the view or seeking
### Fixed
- [Frame] Some 8K videos didn't start after the SteamOS 0.5.10 update
- [Frame] A video the headset couldn't decode played its sound over an empty screen
- Stash's preview clips showed up in the Library as videos
- [Frame] Match the room changed the colours of videos without passthrough
- Stash covers could keep a grey band across them, or not appear on the Offline page
- Entries in the player's lists couldn't be picked where they covered the progress bar
### Removed
- The Transparent menu design: every panel is now matte

## 0.5.0 · 2026-11-14
### New
- The next video plays when one ends; a new button by Next has Shuffle and Repeat this video
- Stereo focus aimed with eye tracking learns where you really look from your menu clicks
- [Frame] Foveation uses the same learned eye tracking to stay sharp where you look
### Improved
- Stereo focus settings are simpler: one Show focus target switch and no State group
- Automatic focus, Remove background and videos from network shares use less power
- Controller beams fade out towards the pointer dot
### Fixed
- Automatic focus often read plain walls, ceilings and backgrounds as near
- [Frame] Match the room switched itself off in a dark room
- Cancelled downloads could leave files behind, and odd characters in names crashed the app
- In Stash, Scenes kept a pinned list's filters, and some expanded filter lists overlapped
- A Stash address you only tried in setup or Settings could appear in saved diagnostics

## 0.4.0 · 2026-11-12
### New
- Remove background handles solid-colour backgrounds too, found automatically or picked by you
- [Frame] Skip repeated frames saves power and keeps the headset cooler; it's on by default
- Connect to Stash servers that use a self-signed certificate
- [Desktop] Experimental hardware video decoding on AMD graphics cards
### Improved
- Automatic focus, Tone look and green screens use less power
- [Frame] 8-bit H.264 videos use less power
### Fixed
- [Frame] Some cropped or full-range 8K videos still would not play after waking from sleep
- The + and − buttons beside sliders changed values in steps too large for fine adjustments

## 0.3.0 · 2026-11-08
### New
- Support for a newer passthrough video format with two masked layers
- Turn off Mask's second layer to hide male genitalia in supported videos
### Improved
- Green screen videos are detected faster
### Fixed
- [Frame] Playback could freeze after several quick seeks
- [Frame] Some 8K HEVC and H.264 videos would not play after waking from sleep

## 0.2.0 · 2026-11-07
### New
- Play videos from SFTP servers: any computer or NAS you can reach over SSH
- Play Blu-ray disc images (.iso); 3D discs and their MKV rips play in full 3D
- [Frame] Opacity lets the room show through the video; hold a grip and twist to change it
- Warmth, Tint and Exposure in the Picture group
- [Frame] Match the room uses the headset's cameras to tint and light the video like your room
### Improved
- 180°, 360°, fisheye and cubemap videos play faster
- [Frame] 8-bit HEVC videos play faster still
### Fixed
- [Frame] The app could freeze when you switched away from some videos
- Brightness, Contrast and Saturation changed what Mask in the video or Green screen cut out
- Thumbnails of some .ts and .m2ts videos showed only their opening, often black
