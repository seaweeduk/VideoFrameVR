# Installer

`build_installer.py` turns a release archive from
[packaging/release](../release/README.md) into the one-file installer that users
download:

```sh
python3 packaging/install/build_installer.py path/to/videoframevr-<version>-aarch64.tar.gz [--output DIR]
```

It prints the path of `Install-VideoFrameVR-<version>-<architecture>.desktop`.
Attach that file to the GitHub release; the in-app updater looks for that name.

The installer is a desktop entry with `installer.py` and the release archive
embedded in it, so installing needs no network. It needs only Python 3 and
zenity, which SteamOS includes. If zenity can't open a window, `windows.py` tries
kdialog, then a notification. If the installer itself can't start or is stopped,
the bootstrap in the desktop entry says so. It installs to:

```
~/Applications/VideoFrameVR/
  videoframevr.sh    launcher that Steam and the menu entry run
  helper.pyz         updater, Add to Steam and Uninstall
  current -> releases/<version>-<archive hash>/
~/.local/share/applications/videoframevr.desktop
```

If Steam Linux Runtime 4.0 is missing, the installer has Steam download it and
waits in a window that can be closed at any time. The app is installed and added to
Steam before that. Started without the runtime, `launch.sh` asks Steam for it again.

The Steam shortcut is added through the running Steam client when it offers its
debugging interface on `127.0.0.1:8080`, as Steam on the Steam Frame always does
(`steam_client.py`). Steam then adds it to the signed-in account, with its
artwork and the VR flag, without restarting. A shortcut added some other way
(such as Desktop Mode's **Add to Steam**) is found by its launcher path and
completed: VR flag, icon and artwork if it has none, and the app's name if it
still has the file's. What a person chose stays.

Otherwise the installer edits `shortcuts.vdf` for the account that signed in
last. Steam rewrites that file when it exits, so the installer can only change
it while Steam is stopped; that's why adding to Steam then restarts it. A
shortcut that is already there is never a reason for a restart.
Problems go to `~/.local/state/videoframevr-installer.log`.

Before a new version replaces an installed one, `launch.sh --version` has to end
with 0. If it doesn't, but the installed version's does, the installed one stays.

## Smaller in-app updates

The full installer is required for every release. When the previous release
already supports incremental updates, you can also publish a patch per architecture.
Use its original app archive and the new installer, for example:

```sh
python3 packaging/install/build_delta.py videoframevr-v1.0.0-aarch64.tar.gz \
  Install-VideoFrameVR-v1.0.1-aarch64.desktop \
  --output Update-VideoFrameVR-v1.0.0-to-v1.0.1-aarch64.delta
```

The builder checks that applying the patch reproduces the new archive's
uncompressed contents and the new installer helper. Exit status 3 means the
patch wouldn't save space. Upload successful patches beside the installers
and include them in `SHA256SUMS`.

The updater looks for one patch from the installed tag to the new tag for
this architecture. It verifies the download against the release asset's
SHA-256 digest and reconstructs the new release in a temporary directory.
If the patch is missing, the files it needs have changed or verification fails,
the updater downloads the full installer. Neither path carries local changes
to program files into the new version.
