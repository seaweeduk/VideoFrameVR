<p align="center">
  <a href="https://videoframevr.com/#gh-light-mode-only"><img src="https://github.com/user-attachments/assets/bbd1732c-dbf7-426b-97f6-ca832857de85" width="330" alt="VideoFrameVR website"></a>
  <a href="https://videoframevr.com/#gh-dark-mode-only"><img src="https://github.com/user-attachments/assets/94daa393-7b5a-44e3-8973-a4bd832c5953" width="330" alt="VideoFrameVR website"></a>
</p>

<p align="center"><b>A free, native VR video player for Linux and Steam&nbsp;Frame.</b></p>

<p align="center">
  <a href="https://videoframevr.com"><b>videoframevr.com</b></a> ·
  <a href="https://github.com/seaweeduk/VideoFrameVR/releases/latest"><b>Download</b></a> ·
  <a href="#install">Install</a> ·
  <a href="guide/user-guide.md">User&nbsp;guide</a> ·
  <a href="#report-a-problem">Report&nbsp;a&nbsp;problem</a> ·
  <a href="#request-a-feature">Request&nbsp;a&nbsp;feature</a>
</p>

<p align="center">
  <a href="https://videoframevr.com/discord/">
    <img src="https://img.shields.io/badge/Join%20the%20Discord-5865F2?style=for-the-badge&amp;logo=discord&amp;logoColor=white" alt="Join the Discord">
  </a>
</p>

https://github.com/user-attachments/assets/967a491f-b3a5-4df2-ad52-dd09fa5132f9

Use any SteamVR-compatible headset with your Linux PC, or watch 8K video on
Steam Frame without a PC. Enjoy 2D and 3D films in the virtual environment of
your choice, and VR videos in 180° and 360°.

We optimise playback for a sharp picture and smooth motion. On Steam Frame, we
also aim to keep power use low so the fan stays quiet and you have enough
battery life for most full-length movies.

- **Local files, drives and network shares.** Open videos from local folders,
  microSD cards, USB drives, or SMB and SFTP shares without mounting them, or
  save copies to watch offline. Plays 2D and 3D flat, 180°, 360°, fisheye and
  unencrypted Blu-ray `.iso` files.
- **3D environments and spatial audio.** Pick a cinema seat, visit a desert
  drive-in or relax on a sofa overlooking Los Angeles. Spatial audio keeps
  dialogue anchored to the screen as you turn your head, with optional room
  reflections for the room and your seat.
- **Stereo focus.** Make close-ups in 3D 180° and fisheye videos easier on your
  eyes. It can follow your gaze with eye tracking on Steam Frame, or the
  direction of your head on any headset.
- **Hardware decoding.** Smooth playback up to 8K on Steam Frame and on Linux
  PCs with a supported graphics card. On Steam Frame, eye-tracked foveated
  rendering also keeps the picture sharp where you look.
- **HDR video.** Plays HDR10 and HLG, tone-mapped scene by scene for your
  headset's display.
- **Your media servers.** Stream from
  [Plex, Jellyfin and Emby](guide/user-guide.md#plex-jellyfin-and-emby),
  resume where you left off and skip marked intros and credits. Browse
  [Stash and XBVR](guide/user-guide.md#stash-and-xbvr) with covers, moving
  previews and offline catalogues.
- **YouTube and Twitch.** Add the optional
  [VideoFrameVR Relay](guide/user-guide.md#youtube-and-twitch-with-videoframevr-relay)
  to search in the headset, skip YouTube sponsors with SponsorBlock and read
  live Twitch chat on a floating panel. Relay runs on your PC, or directly on
  Steam Frame.
- **Passthrough.** Bring VR videos with an alpha mask (DeoVR), a green screen
  or a solid background straight into your room. Passthrough switches on
  automatically for videos made for it.
- **No telemetry.** VideoFrameVR collects no usage data and needs no account.
  It checks GitHub for updates, talks to the servers and services you set up,
  and sends a problem report only when you choose **Send to developer**.

<details>
<summary>Formats, resolutions and more</summary>

- **Steam Frame decoding.** Hardware decoding plays 8-bit H.264 and 8-bit and
  10-bit HEVC up to 8K at 60 fps, plus 8-bit and 10-bit AV1 on SteamOS 0.5.10
  or later.
- **Steam Frame display.** Eye-tracked foveated rendering defaults to
  3780 × 3780 pixels per eye at 120 Hz and goes up to 4608 × 4608.
- **Environments, presets and per-video settings.** Choose separate views for
  **Browsing** and **Playback** in **Settings → General → Around the screen**.
  Pick **Low** on Steam Frame, **Balanced** or **High**, or save your own
  preset; each video remembers its format, picture, tracks, stereo focus and
  passthrough settings.
- **Custom controls and extras.** Remap controller buttons and wrist-twist
  gestures in **Settings → Controls**, turn on DeoVR-compatible remote control,
  or play Funscripts on a device through Intiface.
- **Built natively.** C++ with Vulkan rendering straight into OpenXR, mpv and
  FFmpeg for decoding, and Cairo and Pango for the menus.

</details>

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
  <tr>
    <td><img src=".github/readme/treehouse.webp" alt="A canvas screen above a wooden deck in the jungle on a sunny morning, with a waterfall in the distance"></td>
    <td><img src=".github/readme/space-station.webp" alt="Snowfields on a screen in the window of a space station, with the Earth below"></td>
  </tr>
  <tr>
    <td align="center">Treehouse</td>
    <td align="center">Space station</td>
  </tr>
</table>

## AI disclosure

This app was written with the help of the latest frontier AI models from
Anthropic and OpenAI, using [OpenCode](https://github.com/anomalyco/opencode).

## Install

Download the latest installer from
[Releases](https://github.com/seaweeduk/VideoFrameVR/releases/latest).
Pick the file for your device:

| Device      | File                                             |
| ----------- | ------------------------------------------------ |
| Steam Frame | `Install-VideoFrameVR-<version>-aarch64.desktop` |
| Desktop PC  | `Install-VideoFrameVR-<version>-x86_64.desktop`  |

Or run this in a terminal on either device. It downloads the right installer
and opens it:

```sh
curl -fsS https://videoframevr.com/i | sh
```

The steps below are also on the
[website](https://videoframevr.com/install/), in seven languages.

During installation, if Steam asks to download Steam Linux Runtime 4.0, choose
**Install**. You can close the installer's waiting window and open VideoFrameVR
once the download finishes.

### Steam Frame

1. In the dashboard, choose **+**, then **Desktop**.
2. Open a browser and download the `aarch64` installer. If the browser asks,
   choose **Keep**. Firefox leaves `.download` at the end of the finished
   file's name. It opens fine without renaming.
3. When the download finishes, open the file from the **Downloads** folder,
   not from the browser.
4. If asked, choose **Launch**, then **Continue**. Never choose **Open**, which
   doesn't install anything.
5. In the installer window, choose **Install**. If asked, choose **Add to
   Steam** to put VideoFrameVR in your Steam library.

Keep SteamOS up to date. AV1 hardware decoding needs SteamOS 0.5.10 or later.

### Desktop PC

You need the regular Steam package for Linux, SteamVR, Python 3 and Zenity.
Flatpak and Snap versions of Steam aren't supported. Sign in to Steam before
you install.

1. Download the `x86_64` installer and open it. If it opens as text, open a
   terminal in the same folder and run `gio launch` followed by the installer's
   file name.
2. Choose **Install**.
3. If asked, choose **Add to Steam** or **Restart Steam**. If you choose
   **Later**, right-click VideoFrameVR in the application menu and choose
   **Add to Steam library** when you're ready.

**PC with two graphics cards.** If VideoFrameVR asks you to use the same
graphics card as SteamVR, or closes at startup, right-click VideoFrameVR in
Steam and choose **Properties**. Enter the line for SteamVR's card in **Launch
Options**, then start the app from Steam. Clear the field again if that
doesn't help.

- NVIDIA: `__NV_PRIME_RENDER_OFFLOAD=1 __GLX_VENDOR_LIBRARY_NAME=nvidia %command%`
- AMD: `DRI_PRIME=1 %command%`

<details>
<summary>Graphics card and driver details</summary>

- **NVIDIA.** Hardware video decoding uses NVDEC.
- **AMD.** Experimental. Requires Mesa 26.1 or newer with radeonsi, RADV and
  the Mesa VA-API driver.
- **Other cards.** Video decodes on the CPU. The driver still needs OpenGL 4.5
  and Vulkan 1.2.
- Supported codecs and resolutions depend on your GPU. If VideoFrameVR reports
  a driver problem, update your graphics driver.
- Zenity handles prompts, progress and startup errors. The installer can also
  use KDialog for prompts.

</details>

## Guide and common tasks

On first run, VideoFrameVR walks you through adding folders and servers, or you
can choose **Set up later**. Local files play offline without an account.

Read the **[User guide](guide/user-guide.md)** for setup steps and tips:

- [Plex, Jellyfin and Emby](guide/user-guide.md#plex-jellyfin-and-emby): minimum
  versions, offline downloads, remote access and
  [privacy](packaging/release/media-servers.txt).
- [Stash and XBVR](guide/user-guide.md#stash-and-xbvr): setup and offline
  browsing.
- [YouTube and Twitch with Relay](guide/user-guide.md#youtube-and-twitch-with-videoframevr-relay):
  standalone Steam Frame setup, PC pairing, live Twitch chat panel and VR
  search.
- [Tips and tricks](guide/user-guide.md#tips-and-tricks): recentering,
  changing cinema seats, customising the sidebar, SponsorBlock categories,
  media server options and more.
- [App lock and forgotten PIN](guide/user-guide.md#app-lock): hiding sources
  with a PIN and resetting it if forgotten.
- [Other settings](guide/user-guide.md#other-settings): DeoVR-compatible remote
  control, Funscripts, controller hints and PC edge smoothing.

### Updating and uninstalling

**Update VideoFrameVR.** Choose **Update available → Update now** in the app.
On Steam Frame, this also updates Relay when it's listed, and the new Relay
starts on your next session. To skip the prompt for Relay, turn on **Update
Relay automatically** in **Settings → Relay**. If you use Relay on Steam Frame
and are updating from 1.0.1, open **Settings → Relay** after the restart,
choose **Manage** beside **This Frame**, and choose **Check for updates** or
**Update**.

**Update Relay on a PC.** Relay checks for updates when it starts. Choose
**Update** to download it. It installs when you quit, or you can choose
**Install now** in Relay's **Settings** once the download finishes. If you
installed Relay from a Linux archive, update it manually.

**Uninstall VideoFrameVR.** Right-click VideoFrameVR in the application menu,
or open the installer again, and choose **Uninstall**. Your settings and
history are kept. To delete them too, choose **Remove everything**. Offline
videos are always kept.

## Report a problem

1. Open **Settings → General → Help → Share logs → Send to developer**.
2. [Open a bug report](https://github.com/seaweeduk/VideoFrameVR/issues/new?template=bug_report.yml)
   and enter the six-character code. There is no file to attach.

The app hides the credentials, paths, file names and server names it
recognises. Only the developer can read the report, and it expires after
7 days.

**If the app won't start**, right-click VideoFrameVR in the application menu
and choose **Save diagnostics**, or run this in a terminal:

```sh
~/Applications/VideoFrameVR/videoframevr.sh --save-diagnostics
```

Both save a ZIP in **Downloads**. Check the ZIP before sharing it publicly,
because GitHub attachments are public and it includes available Relay logs even
when Relay is hidden with **App lock**.

<details>
<summary>What's in a report, Relay logs and saving a ZIP locally</summary>

- **Send to developer** sends recent logs and selected playback settings.
- **Save ZIP locally** (in **Share logs**) saves logs and settings in
  **Downloads** without sending anything. Review the ZIP before uploading it to
  a public issue.
- On Steam Frame, **Share logs** includes available Relay logs unless you hid
  Relay with **App lock** (and leaves them out if the report would be too
  large). Relay logs may contain YouTube and Twitch titles, IDs and channel
  names, even for failed playback attempts.

</details>

## Request a feature

[Open a feature request](https://github.com/seaweeduk/VideoFrameVR/issues/new?template=feature_request.yml)
and say what you'd like to do and why the app doesn't let you today.

## Discord

[Join the Discord](https://videoframevr.com/discord/) to get
help, share ideas or chat about the app.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). To build the app yourself, see
[BUILDING.md](BUILDING.md).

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
