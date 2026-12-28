# VideoFrameVR user guide

[Back to README](../README.md) ·
[Plex, Jellyfin and Emby](#plex-jellyfin-and-emby) ·
[Stash and XBVR](#stash-and-xbvr) ·
[YouTube and Twitch](#youtube-and-twitch-with-videoframevr-relay) ·
[Tips and tricks](#tips-and-tricks) ·
[App lock](#app-lock) ·
[Other settings](#other-settings)

---

## Plex, Jellyfin and Emby

Add your server in **Settings → Media servers**. Minimum server versions:

- **Plex Media Server:** 1.43.3.10861
- **Jellyfin:** 12.0.0
- **Emby Server:** 4.9.5.0

### Offline downloads

Choose **Download** on a film or episode to save it to **Offline**. Your watch
progress syncs when you reconnect.

- Downloads need permission from the server and a direct connection.
- You can download original files from your own Plex server without Plex Pass.
  For a shared server, Plex decides whether you can download.
- Choose a drive for new downloads at the top of **Offline**.
- To watch downloaded episodes in order without a connection, choose **Play the
  next video** on the playback bar. Playback stops at a missing episode or at
  the end of the season.

### Plex away from home

Watching Plex away from home needs Remote Access on the server and either a
Plex Pass or a Remote Watch Pass. The server owner's Plex Pass can cover shared
viewers.

### Privacy

Your server sees your searches and playback. With HTTP, others on the network
can see your sign-in too. See
[Media servers and privacy](../packaging/release/media-servers.txt) for full
details.

---

## Stash and XBVR

Add [Stash](https://stashapp.cc) 0.31 or newer or
[XBVR](https://github.com/xbapps/xbvr) in **Settings → Media servers**, then
open **Scenes**.

You can browse your local copy even when the server is switched off. See
[Tips and tricks](#tips-and-tricks) for linking local folders for
faster skipping and sending ratings, plays and tag edits back to Stash.

---

## YouTube and Twitch with VideoFrameVR Relay

[VideoFrameVR Relay](https://github.com/seaweeduk/VideoFrameVR-Relay) is an
optional companion that adds YouTube and Twitch to VideoFrameVR. On a PC
(Windows or Linux), it also lets you send links and files to your headset.

### Setup

In VideoFrameVR, open **Settings → Relay** and turn on **Use Relay**.

- **Steam Frame without a PC:** Choose **Set up** beside **This Frame**, then
  **Install** and **Use this Frame**. VideoFrameVR downloads and installs Relay
  for you.
- **PC VR or Steam Frame with a PC:**
  1. [Download Relay for Windows or Linux](https://github.com/seaweeduk/VideoFrameVR-Relay/releases/latest)
     and install it.
  2. In the headset, choose **Add PC**, then **Pair** beside your PC.
  3. Enter the six digits shown on the PC. Choose **Pair** in the headset, then
     **Pair** on the PC.

Pair only a PC you trust. It can see what's playing, including the paths of
local files, and control playback. The connection is encrypted.

Update both VideoFrameVR and Relay for live chat, **No Shorts** and saved
Twitch language preferences. See
[Updating and uninstalling](../README.md#updating-and-uninstalling).

### Live Twitch chat panel

During a live Twitch stream, choose **Show chat** on the playback bar. The chat
panel appears down to your right.

- **Move:** Point at the panel, hold **grip** and move your hand until the
  panel follows.
- **Resize or change distance:** While holding **grip**, push the **stick**
  sideways to resize the panel, or up and down to move it closer or farther
  away.
- **With the menu open:** Use the **trigger** to drag the panel, or drag a
  corner to resize it.
- **Text size:** **Chat text size** sits beside the chat button on the playback
  bar.

### Searching VR videos and filtering

- **YouTube VR videos:** Search YouTube, open **Any format** and choose
  **All VR**, **VR180** or **360°**. This works on Steam Frame without a PC.
- **Filters:** Choose **No Shorts** in YouTube **Subscriptions** or on a
  channel page. Filter YouTube searches by length or choose **Live now**. The
  language you choose in Twitch's **Top streams** also applies to categories.
- **SponsorBlock:** See [Tips and tricks](#tips-and-tricks) to turn it
  on and choose categories. While on, Relay sends SponsorBlock the first five
  hex digits of a hash of the YouTube video ID.

---

## Tips and tricks

- **Recenter.** Click either **stick** to bring the screen or video in front of
  you. The other controller shortcuts are in **Settings → Controls**, where you
  can also change them.
- **Change seats and eye height in a cinema.** With the menu open, point off
  the menu at another seat and pull the **trigger** to move there; the
  recommended seat shows a star. Hold **grip** and push either **stick** up or
  down to sit higher or lower in all cinemas (kept after **Recenter**), or use
  **Use recommended seat** and **Seated eye height** in **Settings → General →
  Around the screen**.
- **Customise the sidebar.** Choose the pencil icon (**Edit sidebar**) beside
  **Settings** at the bottom of the sidebar to reorder or hide sections,
  folders, libraries and pinned lists, and to rename folders. Hiding a folder
  or list keeps it pinned.
- **Set up SponsorBlock categories and Twitch muted sections.** In
  **Settings → Relay**, under **Playback**, choose **Manage** beside
  **SponsorBlock for YouTube** to turn it on and set most categories to **Skip
  automatically**, **Floating prompt**, **Playback bar only** or **Off** (seek
  back into a skipped section to watch it). Right above it, **Muted sections on
  Twitch** skips muted parts of past broadcasts.
- **Optional settings for Plex, Jellyfin and Emby.** In **Settings → Media
  servers**, choose **Manage** beside a server to set **Default quality**,
  **Skip intro** and **Skip credits** (Jellyfin needs a plugin such as Intro
  Skipper), and **Allowed connections** on Plex. **Skip credits** appears once
  you've played something with marked credits from that server.
- **Faster skipping and sending changes back with Stash.** In
  **Settings → Media servers**, choose **Manage** beside Stash or XBVR. If you
  also have the videos in a folder, link it under **Play from a folder** to
  skip faster. **Send to Stash** can send your ratings, plays and tag edits
  back. Back up Stash's database before you turn it on.
- **Level the horizon and shift your viewpoint in 180°/360° video.** Off the
  menu, hold the **trigger** to drag the picture around you, and twist your
  wrist while dragging to level a tilted horizon. Hold **grip** and push either
  **stick** to shift your viewpoint up, down, left or right; **Recenter** puts
  it back in the middle.
- **Grip button combos and wrist-twist gestures.** By default, hold **grip**
  and **trigger** and twist your wrist to adjust volume. In **Settings →
  Controls**, switch between **Buttons**, **With grip held** and **Gestures**
  below the controllers to give buttons a second action or add your own
  wrist-twist gestures.
- **Audio timing for Bluetooth headphones.** In **Video settings → Audio &
  subtitles**, raise **Audio timing** until voices match lips on Bluetooth
  headphones, or use **Timing correction** under **This video** for a single
  file.

---

## App lock

In **Settings → General → App lock**, choose **Set a PIN**. If you already have
a PIN, choose **Choose what to lock**.

- Pick **Whole app**, or choose individual sources such as servers, folders,
  drives or shares.
- Press the padlock or quit the app to hide those sources again. Their
  downloads also disappear from **Offline**.
- The PIN only controls access inside VideoFrameVR.

### Forgotten PIN

Close VideoFrameVR and delete the line starting with `app_lock_pin=` from
`~/.config/videoframevr/settings.conf`. The app then opens with everything
shown, and forgets which sources the PIN was hiding.

---

## Other settings

- **Remote control.** Turn on **Let other apps control playback** in
  **Settings → General → Remote control** to use DeoVR-compatible remote apps
  to open videos, seek, pause and follow playback. While it is on, any device
  on your network can control playback with no sign-in.
- **Funscripts.** To show the **Funscripts** tab, turn on **Play funscripts on
  a device** in **Settings → General**.
- **Controller hints.** To see controller tips again, turn **Show hints** off
  and back on in **Settings → Controls**.
- **Desktop PC edge smoothing.** If edges in 3D environments shimmer as you
  turn your head, try **Smooth edges in 3D environments** in
  **Video settings → Display**. It is off by default and needs a powerful
  graphics card.
