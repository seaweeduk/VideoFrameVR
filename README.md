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

**VideoFrameVR runs natively on the Steam Frame**. Watch 8K video at 120 Hz
without a PC, or use a **Linux PC** with SteamVR and any headset. PC hardware
decoding supports NVIDIA, with experimental AMD support on Mesa 26.1+.

- **180°, 360°, fisheye and flat video** in 2D or 3D. Play local files, use
  microSD or USB, or browse SMB and SFTP shares without mounting them.
- **Five 3D cinemas** for flat films. Try the six-seat home cinema, the 27-metre
  screen in Grand cinema or a convertible at the desert drive-in.
  The lights dim when you press play and colours from the film spill across the room.
- **Pick your seat** in any cinema, and adjust your seated height.
- **Spatial audio** plays films through virtual speakers around the screen, so
  dialogue stays at the screen as you turn your head. **Room reflections** let
  you hear how each cinema sounds from your seat.
- **Hardware decoding** on the Steam Frame: 8K 60 fps HEVC (8-bit and 10-bit)
  and H.264 without dropped frames, tested up to 150 Mbit/s over SMB. AV1
  (8-bit and 10-bit) needs SteamOS 0.5.10+.
  Video goes straight from the decoder to the GPU without a copy through the CPU.
- **Eye-tracked foveated rendering** keeps the picture sharp where you look.
  The Steam Frame defaults to 3780 × 3780 pixels per eye at 120 Hz, with settings
  up to 4608 × 4608. With **Use learned eye tracking** on in **Stereo focus**,
  quick clicks on menu buttons help SteamVR refine eye tracking for all your apps.
- **Presets and per-video settings**: Low, Balanced and High, or save your own.
  Advanced settings open up every rendering option, and each video remembers
  its own format, picture, stereo focus and passthrough.
- **Stereo focus** lines up the two eyes' images at the distance you're looking
  at, so close-ups in 3D 180° and fisheye video don't strain your eyes. On the
  Steam Frame it follows your gaze.
- **Passthrough**: videos with their own alpha mask (DeoVR) or a green screen
  put the people in them into your room.
- **Offline downloads** copy videos from SMB, SFTP or Stash to the headset, a microSD
  card or a USB drive, to watch without a network.
- **[Stash](https://stashapp.cc) and [XBVR](https://github.com/xbapps/xbvr) integration** (optional): browse and filter
  your scenes by performer, studio and tag, with covers and moving previews.
  Your library syncs to the app, so it works even while the server is off.
  Scenes stream straight from Stash, and ratings and play counts sync back.
- **Remote control** apps made for DeoVR's remote
  control can open videos, seek, pause and follow along.

Native C++ with Vulkan rendering straight into OpenXR, mpv and FFmpeg for
decoding (the Steam Frame's hardware decoder, NVDEC on NVIDIA, or VA-API on AMD), and Cairo
and Pango for the menus.

<table>
  <tr>
    <td width="50%"><img src=".github/readme/stash.webp" alt="Stash scenes with official covers, and filters by performer, tag and cast down the side"></td>
    <td width="50%"><img src=".github/readme/video-settings.webp" alt="Video settings with Display, This video and Audio tabs. Display shows the High preset at 3780 pixels per eye and 120 Hz, with controls for screen position, image and foveation."></td>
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
</table>

## Install

Get the installer from [Releases](https://github.com/seaweeduk/VideoFrameVR/releases).
There's one file for each device:

| Device      | File                                             |
| ----------- | ------------------------------------------------ |
| Steam Frame | `Install-VideoFrameVR-<version>-aarch64.desktop` |
| Desktop PC  | `Install-VideoFrameVR-<version>-x86_64.desktop`  |

### Steam Frame

1. Switch to Desktop Mode and download the installer.
2. Open it from your Downloads folder. If asked, choose **Launch**, then **Continue**.
3. Choose **Install**. VideoFrameVR is added to your Steam library.

### Desktop PC

You need Steam (not the Flatpak version), SteamVR and zenity. Video decoding uses
NVDEC on NVIDIA cards. AMD support is experimental and has not been verified on
AMD hardware. It requires Mesa 26.1+ with radeonsi, RADV and the Mesa VA-API driver.
Supported codecs and resolutions depend on the GPU. Other cards decode on the CPU.

1. Download the installer and open it.
2. Choose **Install**.
3. Choose **Add to Steam**, or **Restart Steam** if Steam is open.

If Steam asks to download Steam Linux Runtime 4.0, let it finish, then open the
installer again.

### Updating and uninstalling

When a new version is out, the app tells you. Choose **Update now**.

To uninstall, right-click VideoFrameVR in the application menu, or open the
installer again, and choose **Uninstall**. Your settings and history are kept.
To delete them too, choose **Remove everything**. Offline videos are always kept.

### Forgotten PIN

If you forget the PIN of **Settings → App lock**, close the app and delete the
line that starts with `app_lock_pin=` from `~/.config/videoframevr/settings.conf`.

## Report a problem

1. Open **Settings → Help → Share logs → Send to developer**.
2. [Open a bug report](https://github.com/seaweeduk/VideoFrameVR/issues/new?template=bug_report.yml)
   and enter the six-character code. No file to attach.

The app hides credentials, paths, filenames and server names. Only the developer
can read the report, which includes recent logs and selected playback settings.
It expires after 7 days.

**Save ZIP locally** saves a copy in Downloads without sending anything.
Review it before sharing. GitHub issue attachments are public.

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

[Screenshot credits](.github/readme/CREDITS.md).

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md). To build the app yourself, see
[BUILDING.md](BUILDING.md).

## AI disclosure

This app was written with the help of the latest frontier AI models from
Anthropic and OpenAI, using [OpenCode](https://github.com/anomalyco/opencode).
