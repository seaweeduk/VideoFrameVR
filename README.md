<h1 align="center">
  <img src=".github/readme/hero.jpg" alt="VideoFrameVR. Video player for Steam Frame and Linux. The app’s logo lights up the screen in Grand cinema.">
</h1>

<p align="center">
  <a href="https://github.com/seaweeduk/VideoFrameVR/releases/latest"><b>Download</b></a> ·
  <a href="#install">Install</a> ·
  <a href="#report-a-problem">Report a problem</a> ·
  <a href="#request-a-feature">Request a feature</a>
</p>

<p align="center">
  <a href="https://seaweeduk.github.io/VideoFrameVR/discord/">
    <img src="https://img.shields.io/badge/Join%20the%20Discord-5865F2?style=for-the-badge&amp;logo=discord&amp;logoColor=white" alt="Join the Discord">
  </a>
</p>

**VideoFrameVR is a native VR video player for Linux and Steam Frame.**
Watch 8K video on Steam Frame without a PC, or use any SteamVR-compatible
headset with your Linux PC. Enjoy 2D and 3D films in the virtual environment
of your choice.

On Steam Frame, we optimise playback for a sharp picture and smooth motion,
even at 8K. We aim to keep power use low so the fan stays quiet and you have
enough battery life to get through most full-length movies.

- **180°, 360°, fisheye and flat video** in 2D or 3D, including unencrypted 2D
  and 3D Blu-ray images (`.iso`). Play local files, use microSD or USB, or
  browse SMB and SFTP shares without mounting them.
- **3D environments.** Choose a seat facing a 27-metre cinema screen
  or settle into a sofa overlooking Los Angeles.
  Press play and the lights dim as colours from the film spill across the room.
- **Spatial audio** keeps dialogue anchored to the screen as you turn your head.
  With **Room reflections** on, the sound changes with the environment and your seat.
- **Hardware decoding** on Steam Frame: 8K at 60 fps in HEVC (8-bit and 10-bit)
  and H.264. Keep SteamOS up to date. AV1 (8-bit and 10-bit) needs 0.5.10 or later.
- **Eye-tracked foveated rendering** on Steam Frame keeps the picture sharp where
  you look. It defaults to 3780 × 3780 pixels per eye at 120 Hz, with
  resolutions up to 4608 × 4608.
- **[Plex, Jellyfin and Emby](#films-and-tv)**: resume films and series and
  skip marked intros and credits. Play the original or let the server adjust the
  quality to your connection.
- **[YouTube and Twitch](#videoframevr-relay)** with the optional VideoFrameVR Relay.
  Search in the headset, browse subscriptions and see who's live. Read a live
  Twitch stream's chat on a floating tablet that you can move and resize.
  **SponsorBlock** can skip sponsored segments on YouTube automatically.
- **[Stash](https://stashapp.cc) and [XBVR](https://github.com/xbapps/xbvr) integration** (optional): filter scenes by performer,
  studio or tag, with covers and moving previews. Browse your library even when
  the server is off. You can choose to send your ratings and plays back.
- **Offline downloads.** Save videos to the headset, a microSD card or a USB drive
  to watch without a connection.
- **Stereo focus** makes close-ups in 3D 180° and fisheye videos more comfortable
  to watch. On Steam Frame it can follow your gaze.
- **Passthrough**: VR videos with their own alpha mask (DeoVR) or a green screen
  put the people in them into your room.
- **Presets and per-video settings.** Choose Low (Steam Frame only), Balanced or High,
  or save your own preset. Each video remembers its format, picture, audio and
  subtitle tracks, stereo focus and passthrough settings.
- **Your own controls.** Change what the controller buttons and gestures do in
  **Settings → Controls**.
- **Remote control.** Use DeoVR-compatible remote apps to open videos, seek,
  pause and follow playback. Turn it on in **Settings → General**. While it's on,
  any device on your network can control playback.

Native C++ with Vulkan rendering straight into OpenXR, mpv and FFmpeg for
decoding (the Steam Frame's hardware decoder, NVDEC on NVIDIA, or VA-API on AMD), and Cairo
and Pango for the menus.

<table>
  <tr>
    <td width="50%"><img src=".github/readme/stash.webp" alt="Stash scenes with official covers, and filters by performer, tag and cast down the side"></td>
    <td width="50%"><img src=".github/readme/video-settings.webp" alt="Video settings. Display shows the High preset at 3780 pixels per eye and 120 Hz, with controls for screen position, image and foveation."></td>
  </tr>
  <tr>
    <td align="center">Stash, filtered by tag, performer or cast</td>
    <td align="center">Steam Frame video settings</td>
  </tr>
  <tr>
    <td><img src=".github/readme/home-cinema.webp" alt="Leather recliners with cup holders beside softly lit wall panels in the six-seat Home cinema"></td>
    <td><img src=".github/readme/drive-in.webp" alt="The Carina Nebula on an outdoor screen beyond parked convertibles in the desert at dusk"></td>
  </tr>
  <tr>
    <td align="center">Home cinema</td>
    <td align="center">Drive-in</td>
  </tr>
  <tr>
    <td><img src=".github/readme/hollywood-hills.webp" alt="A sunset on the screen beside a pool overlooking Los Angeles at night"></td>
    <td><img src=".github/readme/cinema.webp" alt="Red seats rising towards the projector in Cinema with the lights dimmed"></td>
  </tr>
  <tr>
    <td align="center">Hollywood Hills</td>
    <td align="center">Cinema</td>
  </tr>
</table>

## AI disclosure

This app was written with the help of the latest frontier AI models from
Anthropic and OpenAI, using [OpenCode](https://github.com/anomalyco/opencode).

## Install

Get the installer from [Releases](https://github.com/seaweeduk/VideoFrameVR/releases).
There's one file for each device:

| Device      | File                                             |
| ----------- | ------------------------------------------------ |
| Steam Frame | `Install-VideoFrameVR-<version>-aarch64.desktop` |
| Desktop PC  | `Install-VideoFrameVR-<version>-x86_64.desktop`  |

If Steam asks to download Steam Linux Runtime 4.0, choose **Install**. VideoFrameVR
is ready when that has finished.

### Steam Frame

1. In the dashboard, choose **+**, then **Desktop**.
2. Download the installer in a browser there. If the browser asks, choose **Keep**.
   It may save the file with `.download` at the end of its name.
3. When the download has finished, open the file from the **Downloads** folder,
   not from the browser.
4. If asked, choose **Launch**, then **Continue**. Never choose **Open**, which
   doesn't install anything.
5. Choose **Install**. VideoFrameVR is added to your Steam library.

If nothing opens, remove `.download` from the end of the file's name, if it's
there, and try again.

### Desktop PC

You need Steam (not the Flatpak or Snap version), SteamVR, Python 3 and Zenity.
Sign in to Steam before you install. Video decoding uses
NVDEC on NVIDIA cards. AMD support is experimental and has not been verified on
AMD hardware. It requires Mesa 26.1+ with radeonsi, RADV and the Mesa VA-API driver.
Supported codecs and resolutions depend on the GPU. Other cards decode on the CPU,
but still need a driver with OpenGL 4.5 and Vulkan 1.2.

1. Download the installer and open it. If it opens as text, open a terminal in
   the same folder and run `gio launch` followed by the installer's file name.
2. Choose **Install**.
3. If asked, choose **Add to Steam** or **Restart Steam**. If you choose
   **Later**, right-click VideoFrameVR in the application menu and choose
   **Add to Steam library** when you're ready.

If VideoFrameVR closes at startup on a PC with both integrated graphics and a
graphics card, it may be using the wrong one. Right-click it in Steam, choose
**Properties** and enter the line for your card in **Launch Options**. Then
start it from Steam. If that doesn't help, clear the field again.

- NVIDIA: `__NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia %command%`
- AMD: `DRI_PRIME=1 %command%`

### First run

Add folders and servers, or choose **Set up later**. Local files play offline
without an account. **Pinned** lists the videos in folders you pin in
**File explorer**. For Stash (0.31 or newer) and XBVR, add the server in
**Settings → Media servers**, then open **Scenes**.

### Films and TV

Add your server in **Settings → Media servers**. The minimum versions are
Plex Media Server 1.43.3.10861, Jellyfin 12.0.0 and Emby Server 4.9.5.0.

Choose **Download** on a film or episode to watch it in **Offline**.
Your progress syncs when you reconnect. Downloads need permission from
the server and a direct connection. You can download original files from
your own Plex server without Plex Pass. For a shared Plex server, VideoFrameVR
requires your own Plex Pass.

Plex away from home needs Remote Access and a Plex Pass or Remote Watch
Pass. The server owner's Plex Pass can cover shared viewers.

Your server sees searches and playback. With HTTP, others on the network
can see your sign-in too. See [Media servers and privacy](packaging/release/media-servers.txt).

### VideoFrameVR Relay

On Steam Frame, you can watch YouTube and Twitch by setting up Relay directly
within VideoFrameVR, without a PC. VideoFrameVR downloads and installs Relay
for you.

[VideoFrameVR Relay](https://github.com/seaweeduk/VideoFrameVR-Relay) can also
run on your PC, letting you send links and files to your headset.

In **Settings → Relay**, turn on **Use Relay**.

- **Steam Frame:** Choose **Set up** beside **This Frame**, then **Install**
  and **Use this Frame**.
- **PC VR or Steam Frame with a PC:** [Download Relay for Windows or Linux](https://github.com/seaweeduk/VideoFrameVR-Relay/releases/latest).
  In the headset, choose **Add PC**, then **Pair**
  beside your PC. Enter the six digits shown on the PC. Choose **Pair** in
  the headset, then **Pair** on the PC.

Pair only a PC you trust. It can see what's playing, including the paths of
local files, and control playback. The connection is encrypted.

During a live Twitch stream, choose **Show chat** on the playback bar, then look
down to your right. To move the chat, point at it, hold grip and move your hand.
While you hold it, the stick changes its size.

To find 360° and VR180 videos, search YouTube, open **Any format** and choose
**All VR**, **VR180** or **360°**. This works on Steam Frame without a PC.

Choose **No Shorts** in your YouTube subscriptions or on a channel's page. You can
search YouTube by length, and filter Twitch's **Top streams** by language.

### Updating and uninstalling

When a new version is out, the app shows **Update available**. Choose it, then
**Update now**. On Steam Frame, this updates Relay too.

Relay on a PC updates separately. It tells you when a new version is out.

To uninstall, right-click VideoFrameVR in the application menu, or open the
installer again, and choose **Uninstall**. Your settings and history are kept.
To delete them too, choose **Remove everything**. Offline videos are always kept.

### Forgotten PIN

If you forget the PIN of **Settings → General → App lock**, close the app and
delete the line that starts with `app_lock_pin=` from
`~/.config/videoframevr/settings.conf`. The app then opens with everything
shown, and forgets which sources the PIN was hiding.

## Report a problem

1. Open **Settings → Help → Share logs → Send to developer**.
2. [Open a bug report](https://github.com/seaweeduk/VideoFrameVR/issues/new?template=bug_report.yml)
   and enter the six-character code. No file to attach.

The app hides the credentials, paths, filenames and server names it recognises.
Only the developer can read the report, which includes recent logs and selected
playback settings. It expires after 7 days.

**Save ZIP locally** saves logs and settings in Downloads without sending
anything. Check the ZIP before you share it. GitHub issue attachments are public.

If Relay is installed on your Steam Frame, both options include the Relay
logs stored on that headset when available. They may include YouTube and
Twitch titles, IDs and channel names, even for failed playback attempts.
If the Relay logs make the report too large to send, the app sends just the
player report.

If the app won't start, you can save the ZIP from a terminal:

```sh
~/Applications/VideoFrameVR/videoframevr.sh --save-diagnostics
```

## Request a feature

[Open a feature request](https://github.com/seaweeduk/VideoFrameVR/issues/new?template=feature_request.yml)
and say what you'd like to do and why the app doesn't let you today.

## Discord

[Join the Discord](https://seaweeduk.github.io/VideoFrameVR/discord/) to get
help, share ideas or chat about the app.

## License

VideoFrameVR is free software under the GNU General Public License, version 3.
See [LICENSE](LICENSE). Each release has source archives with the exact source
used to build it.

It is a modified version of [tuxVRdome](https://github.com/tzyvkq9eoyrg/tuxVRdome)
by PandaSoda45, forked at commit `4c14ef8` (12 October 2026) and modified by
seaweeduk since then.

Q10C carrier-image and TP10 descriptor support includes adaptations from
[FramePlayerX](https://github.com/remotesojourner/frameplayerx) by remotesojourner,
under Apache-2.0. FramePlayerX is also credited for mount-path parsing and
unescaping, removable-drive detection, the SteamOS-specific automount policy
and the SteamVR launch-dashboard workaround.
See [provenance and notices](packaging/frameplayerx/README.md) for the scope and
VideoFrameVR's changes, including direct decoder-buffer sampling.

The Steam client helper includes adaptations from
[Frame Control](https://github.com/saphid/frame-control) by saphid, under MIT.
See [Frame Control provenance and license](packaging/frame-control/README.md).

The SteamVR look recreates the look of Valve's SteamVR home environment and its
theatre mode. It is written for VideoFrameVR, which is not affiliated with or
endorsed by Valve.

The floor's light from the screen in SteamVR's look uses the lookup tables of
[ltc_code](https://github.com/selfshadow/ltc_code) by Eric Heitz, Jonathan Dupuy,
Stephen Hill and David Neubelt, from "Real-Time Polygonal-Light Shading with
Linearly Transformed Cosines" (SIGGRAPH 2016).
See [LTC tables provenance and license](packaging/ltc/README.md).

Its Rainbow Speed turns colours with OkHSL conversions adapted from
[ok_color.h](https://bottosson.github.io/misc/ok_color.h) by Björn Ottosson,
under MIT. See [OkHSL provenance and license](packaging/okhsl/README.md).

The Steam Frame build's hardware video decoder is FFmpeg's V4L2 decoder as
rewritten by John Cox in [rpi-ffmpeg](https://github.com/jc-kynesim/rpi-ffmpeg),
under LGPL-2.1-or-later with five files under MIT, with VideoFrameVR's changes
for the headset.
See [decoder provenance and changes](packaging/frame/ffmpeg/README.md).

Third-party components bundled with a release, and their licences, are listed in
the `THIRD-PARTY-NOTICES` file inside it and under `share/licenses/`.

Plex, Plex Pass, Plex.tv and Plex Media Server are trademarks of Plex and
used under a license. The Emby name and logo belong to Emby, LLC.
VideoFrameVR is an independent client and is not affiliated with or
endorsed by Plex, the Jellyfin Project or Emby, LLC.

If you turn on [SponsorBlock](https://sponsor.ajay.app/), Relay sends it the
first five hex digits of a hash of the YouTube video ID to look up skip times.
Relay and VideoFrameVR filter the data and convert the times for playback.
The data and these adaptations are licensed under
[CC BY-NC-SA 4.0](https://creativecommons.org/licenses/by-nc-sa/4.0/).

[Screenshot credits](.github/readme/CREDITS.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). To build the app yourself, see
[BUILDING.md](BUILDING.md).
