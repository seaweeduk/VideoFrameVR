# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Install, update and uninstall VideoFrameVR for one user. Python standard library only.

build_installer.py packs this file, windows.py, delta.py, steam_client.py,
install_steam_shortcut.py and config.json into helper.pyz and embeds it, with
one release archive, in a single .desktop file.
"""

import argparse
import base64
from contextlib import contextmanager, suppress
from datetime import datetime, timezone
import errno
import fcntl
import hashlib
import json
import locale
import os
from pathlib import Path, PurePosixPath
import pkgutil
import platform
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
import traceback
import urllib.request
import uuid

import install_steam_shortcut as steam
import steam_client
from windows import NoWindow, ask, message, progress, wait

CONFIG = json.loads(pkgutil.get_data(__name__, "config.json"))
APP_ID = CONFIG["app_id"]
APP_NAME = CONFIG["app_name"]
REPOSITORY = CONFIG["repository"]
HOME = Path.home()
ROOT = HOME / "Applications" / APP_NAME
DATA = Path(os.environ.get("XDG_DATA_HOME") or HOME / ".local/share")
MENU_ENTRY = DATA / "applications" / (APP_ID + ".desktop")
LOG = Path(os.environ.get("XDG_STATE_HOME") or HOME / ".local/state") / (APP_ID + "-installer.log")
LOG_NAME = str(LOG).replace(str(HOME), "~", 1)


def xdg(variable, default):
    """A base folder as the app reads it: the variable only when it's an absolute path."""
    value = os.environ.get(variable, "")
    return Path(value) if value.startswith("/") else HOME / default


# What the app saves: settings and saved logins, history and Stash data, its
# logs; and its cache, which it rebuilds. Offline videos are in an "Offline
# videos" folder at the top of a drive, listed in offline.json.
APP_DATA = xdg("XDG_DATA_HOME", ".local/share") / APP_ID
SAVED = [xdg("XDG_CONFIG_HOME", ".config") / APP_ID, APP_DATA, xdg("XDG_STATE_HOME", ".local/state") / APP_ID]
CACHE = xdg("XDG_CACHE_HOME", ".cache") / APP_ID


def find_steam():
    """Steam's folder: the one ~/.steam/root points to, else a usual place (Ubuntu's package uses its own)."""
    places = [HOME / ".steam/root", HOME / ".steam/steam", HOME / ".local/share/Steam",
              HOME / ".steam/debian-installation"]
    for place in places:
        if (place / "userdata").is_dir():
            return place.resolve()
    return HOME / ".local/share/Steam"


STEAM = find_steam()
# Flatpak Steam's sandbox can't open apps in ~/Applications, so it isn't supported.
FLATPAK_STEAM = HOME / ".var/app/com.valvesoftware.Steam/.local/share/Steam"
LAUNCHER = ROOT / (APP_ID + ".sh")
HELPER = ROOT / "helper.pyz"
ARTWORK = ROOT / "current/share" / APP_ID / "steam"
# Steam Linux Runtime 4.0, which launch.sh enters: its app ID, folder and name in Steam.
RUNTIME = {"aarch64": ("4185400", "SteamLinuxRuntime_4-arm64", "Steam Linux Runtime 4.0 - Arm64"),
           "x86_64": ("4183110", "SteamLinuxRuntime_4", "Steam Linux Runtime 4.0")}
UID = os.getuid()
# The Frame's Desktop Mode is a nested Plasma session with its own runtime
# directory and session bus, so reach the user's systemd manager explicitly.
SYSTEMD_ENV = {**os.environ, "XDG_RUNTIME_DIR": f"/run/user/{UID}",
               "DBUS_SESSION_BUS_ADDRESS": f"unix:path=/run/user/{UID}/bus"}


class InstallError(Exception):
    """A message for the person installing, without technical detail."""


class NotEnoughSpace(InstallError):
    """Downloading a full installer won't help."""


class CannotStart(InstallError):
    """The new version doesn't start here, so the installed one stays."""


def log(*lines):
    """Best effort: a disk that can't be written to must not hide what went wrong."""
    with suppress(OSError):
        LOG.parent.mkdir(parents=True, exist_ok=True)
        if LOG.exists() and LOG.stat().st_size > 1024 ** 2:
            LOG.unlink()
        stamp = datetime.now(timezone.utc).strftime("%Y-%m-%d %H:%M:%S")
        with LOG.open("a", errors="backslashreplace") as output:
            for line in lines:
                output.write(f"{stamp} {line}\n")


def machine():
    return {"arm64": "aarch64", "aarch64": "aarch64", "amd64": "x86_64"}.get(
        platform.machine().lower(), platform.machine().lower())


def wrong_device(metadata):
    """What to tell somebody whose computer this installer isn't for, or None."""
    devices = {"aarch64": "the Steam Frame", "x86_64": "desktop PCs"}
    made_for, here = metadata["architecture"], machine()
    if made_for == here:
        return None
    text = "This installer is for " + devices.get(made_for, made_for + " computers") + ". "
    if here not in devices:
        return text + "It can't install on this computer."
    return (text + "For " + devices[here].removeprefix("the ") + ", download "
            + f"Install-{APP_NAME}-{metadata['version']}-{here}.desktop.")


def atomic_write(path, content, mode=0o644):
    fd, temporary = tempfile.mkstemp(prefix=".tmp-", dir=path.parent)
    try:
        with os.fdopen(fd, "wb") as output:
            output.write(content)
            output.flush()
            os.fsync(output.fileno())
        os.chmod(temporary, mode)
        os.replace(temporary, path)
    finally:
        Path(temporary).unlink(missing_ok=True)


# Installer file: a .desktop entry whose comment lines carry the payload.
#   #@ metadata JSON    #H helper.pyz in base64    #A release archive in base64

def read_metadata(path):
    with open(path, "rb") as source:
        for line in source:
            if line.startswith(b"#@"):
                return json.loads(line[2:])
    raise InstallError("This file is not a VideoFrameVR installer. Download it again.")


def decode(path, prefix, output, digest, progress=None, total=1):
    sha = hashlib.sha256()
    done = 0
    with open(path, "rb") as source:
        for line in source:
            if line.startswith(prefix):
                try:
                    block = base64.b64decode(line[2:])
                except ValueError:
                    break  # cut off or changed, so the digest won't match
                sha.update(block)
                output.write(block)
                done += len(block)
                if progress:
                    progress(done / total)
    if sha.hexdigest() != digest:
        raise InstallError("The installer file is damaged. Download it again.")


@contextmanager
def locked():
    ROOT.mkdir(parents=True, exist_ok=True)
    with (ROOT / ".lock").open("w") as lock:
        try:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            raise InstallError(APP_NAME + " is already being installed or updated. Wait for it to finish.") from None
        yield


def flush():
    """Wait until everything is on the drive with the app. os.sync() would wait for other drives too."""
    subprocess.run(["sync", "-f", str(ROOT)], check=True)


def need_space(size):
    """Raises NotEnoughSpace unless the files fit and the drive isn't full afterwards."""
    size += 64 * 1024 ** 2
    if shutil.disk_usage(ROOT).free < size:
        flush()  # Btrfs doesn't count deleted files as free before
        free = shutil.disk_usage(ROOT).free
        if free < size:
            raise NotEnoughSpace(f"{APP_NAME} needs {-(-size // 10 ** 6)} MB of free space. "
                                 f"{free // 10 ** 6} MB is free.")


def safe_extract(archive, staging, progress, *, compressed=True):
    """Extract regular files first, then symlinks that stay inside the release. Never extractall."""
    with tarfile.open(archive, "r:gz" if compressed else "r:") as tar:
        members = tar.getmembers()
        top = PurePosixPath(members[0].name).parts[0] if members else None
        total = sum(member.size for member in members) or 1
        for member in members:
            name = PurePosixPath(member.name)
            if (name.is_absolute() or ".." in name.parts or not name.parts or name.parts[0] != top
                    or not (member.isfile() or member.isdir() or member.issym())):
                raise InstallError("The installer file is damaged. Download it again.")
            if member.issym():
                target = (staging / member.name).parent / member.linkname
                if PurePosixPath(member.linkname).is_absolute() or not os.path.normpath(target).startswith(str(staging / top) + "/"):
                    raise InstallError("The installer file is damaged. Download it again.")
        need_space(total)
        done = 0
        for member in members:
            destination = staging / member.name
            if member.isdir():
                destination.mkdir(parents=True, exist_ok=True)
            elif member.isfile():
                destination.parent.mkdir(parents=True, exist_ok=True)
                with tar.extractfile(member) as source, destination.open("xb") as output:
                    shutil.copyfileobj(source, output)
                destination.chmod(0o755 if member.mode & 0o111 else 0o644)
                done += member.size
                progress(done / total)
        for member in members:
            if member.issym():
                (staging / member.name).symlink_to(member.linkname)
        return staging / top


def release_info(directory, metadata):
    info = json.loads((directory / "RELEASE.json").read_text())
    if (info.get("app_id") != APP_ID or info.get("version") != metadata["version"]
            or info.get("architecture") != metadata["architecture"]
            or not os.access(directory / "launch.sh", os.X_OK)):
        raise InstallError("The installer file is damaged. Download it again.")
    return info


def in_use(directory):
    prefix = str(directory.resolve()) + "/"
    for proc in Path("/proc").glob("[0-9]*"):
        try:
            if os.readlink(proc / "exe").startswith(prefix):
                return True
        except OSError:
            continue
    return False


def own_releases():
    """The release folders as activate() names them. Whatever else is there belongs to the person."""
    return [path for path in (ROOT / "releases").glob("*")
            if re.fullmatch(r".+-[0-9a-f]{16}(-[0-9a-f]{8})?", path.name)]


def unfinished():
    """What an install or update that was cut off left behind, by the names tempfile and activate() give."""
    return [path for path in ROOT.iterdir() if
            # tempfile's folders are private. One with such a name that isn't was made by the person.
            re.fullmatch(r"\.(stage|download)-[a-z0-9_]{8}", path.name) and not path.lstat().st_mode & 0o77
            or re.fullmatch(r"\.tmp-[a-z0-9_]{8}", path.name) and path.is_file()
            or re.fullmatch(r"\.current-[0-9a-f]{32}", path.name) and path.is_symlink()]


def remove_unused(paths):
    """Remove all folders but the current and running releases. A failure never stops an update."""
    current = (ROOT / "current").resolve()
    for path in paths:
        if path.resolve() != current and not in_use(path):
            try:
                shutil.rmtree(path)  # refuses files and links
            except OSError as error:
                log("Could not remove " + str(path) + ": " + str(error))


def clean_up():
    """Make room for an update. Only while holding the install lock."""
    remove_unused([*own_releases(), *unfinished()])


def installed():
    """The installed version and build time, or None."""
    try:
        receipt = json.loads((ROOT / "install.json").read_text())
        return receipt if all(isinstance(receipt[key], str) for key in ("version", "built_at")) else None
    except (OSError, ValueError, LookupError, TypeError):
        return None


def install(path, progress=lambda fraction: None):
    """Install the release inside an installer file and make it current."""
    with locked():
        clean_up()
        return install_file(path, progress)


def install_file(path, progress, *, target=None):
    metadata = read_metadata(path)
    if (metadata.get("app_id") != APP_ID or metadata.get("schema") != 1
            or (target is not None and metadata.get("version") != target)):
        raise InstallError("This file is not a VideoFrameVR installer. Download it again.")
    if wrong := wrong_device(metadata):
        raise InstallError(wrong)
    need_space(metadata["archive_size"] + metadata.get("installed_size", 0))
    log("Installing " + metadata["version"] + " from " + str(path))
    with tempfile.TemporaryDirectory(prefix=".stage-", dir=ROOT) as temporary:
        staging = Path(temporary)
        helper = staging / "helper.pyz"
        with helper.open("wb") as output:
            decode(path, b"#H", output, metadata["helper_sha256"])
        archive = staging / "release.tar.gz"
        with archive.open("wb") as output:
            decode(path, b"#A", output, metadata["archive_sha256"],
                   lambda f: progress(0.3 * f), metadata["archive_size"])
        extracted = safe_extract(archive, staging, lambda f: progress(0.3 + 0.65 * f))
        release_info(extracted, metadata)
        version = activate(extracted, helper, metadata)
    progress(1)
    return version


def starts(release):
    """Whether a release starts here, as far as saying its version. It opens no window."""
    # In an in-app update, the installed release's libraries would hide that one is missing.
    installed_libraries = str((ROOT / "releases").resolve()) + "/"
    libraries = [path for path in os.environ.get("LD_LIBRARY_PATH", "").split(":")
                 if not path.startswith(installed_libraries)]
    environment = {**os.environ, "LD_LIBRARY_PATH": ":".join(libraries), "WAYLAND_DISPLAY": "none"}
    environment.pop("DISPLAY", None)
    with open(os.memfd_create("output"), "w+", errors="replace") as output:
        try:
            failed = subprocess.run([release / "launch.sh", "--version"], stdin=subprocess.DEVNULL, stdout=output,
                                    stderr=output, env=environment, timeout=60).returncode
        except (OSError, subprocess.TimeoutExpired) as error:
            failed = error
        if failed:
            output.seek(0)
            log(f"{release.name} doesn't start: {failed}", *output.read().splitlines()[-20:])
    return not failed


def activate(extracted, helper, metadata):
    """Publish a verified, staged release while holding the install lock."""
    # A new version that doesn't start never replaces one that does. If the installed one
    # doesn't start either, the reason isn't the new one, and nothing is lost by going on.
    # Nothing starts without Steam's runtime; an in-app update already runs inside it.
    runtime = "container" in os.environ or runtime_installed()
    if (runtime and not starts(extracted) and starts(ROOT / "current")
            and not starts(extracted)):  # again, in case the computer was only busy
        raise CannotStart(APP_NAME + " " + metadata["version"] + " can't start on this device. "
                          "The installed version stays.")
    releases = ROOT / "releases"
    releases.mkdir(exist_ok=True)
    destination = releases / (metadata["version"] + "-" + metadata["archive_sha256"][:16])
    if destination.exists():
        # On a retry, current can already point here even while the old app runs.
        # Keep both copies until the launcher has switched to the replacement.
        destination = destination.with_name(destination.name + "-" + uuid.uuid4().hex[:8])
    extracted.rename(destination)
    flush()  # so that the old version is only replaced by a complete one, even if the power goes
    helper.chmod(0o755)
    os.replace(helper, HELPER)
    # Resolve current once, so an update never mixes two releases in one run.
    atomic_write(LAUNCHER, ('#!/bin/sh\nrelease=$(LD_PRELOAD= readlink -f -- ' + shlex.quote(str(ROOT / "current")) + ')\n'
                                'export VIDEOFRAMEVR_UPDATE_HELPER=' + shlex.quote(str(HELPER)) + '\n'
                                'export VIDEOFRAMEVR_LAUNCHER=' + shlex.quote(str(LAUNCHER)) + '\n'
                                'exec "$release/launch.sh" "$@"\n').encode(), 0o755)
    link = ROOT / (".current-" + uuid.uuid4().hex)
    link.symlink_to("releases/" + destination.name)
    os.replace(link, ROOT / "current")
    atomic_write(ROOT / "install.json", json.dumps(
        {"version": metadata["version"], "built_at": metadata["built_at"]}).encode())
    remove_unused(own_releases())
    write_menu_entry()
    log("Installed " + metadata["version"])
    renew_artwork()
    return metadata["version"]


# The library pictures of 0.1.0 to 1.0.1, by SHA-256.
OLD_ARTWORK = {
    "cover.png": "e3081f7f8ad16116088fc57b09a159308c0395e93893148a1f4cfbb919e29ed9",
    "wide.png": "b8693b01a4c262b6f1030f4963d474a0b9e396a163f4d375d03fe1c6d524c034",
    "hero.png": "45ac5b2816726bd1f569b2b25a7df7f377b9a45b0bea2dae36ca0650977be597",
    "logo.png": "7aa399372ba26b4b3d67c473a6f04dfa1d1333b7c4ed04ec298224ecab6220c5",
    "icon-256.png": "cb0de7d3d1c249b3489a7f24a324546e0f825de08958f04129e2927cb4724a27",
}


def renew_artwork():
    """Replace our own earlier pictures in the Steam library. Pictures a person chose stay as they are."""
    for config in STEAM.glob("userdata/[0-9]*/config"):
        try:
            appid = steam.find_shortcut(STEAM, config.parent.name, LAUNCHER)[1]
            for suffix, name in steam.ARTWORK.items():
                path = config / "grid" / f"{appid}{suffix}.png"
                if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == OLD_ARTWORK[name]:
                    atomic_write(path, (ARTWORK / name).read_bytes())
                    log("Renewed " + str(path))
        except Exception as error:  # an update never fails because of a picture
            log("Could not renew the pictures in Steam: " + str(error))


def write_menu_entry():
    def run(*arguments):
        return " ".join('"' + str(argument) + '"' for argument in arguments)
    MENU_ENTRY.parent.mkdir(parents=True, exist_ok=True)
    atomic_write(MENU_ENTRY, (
        "[Desktop Entry]\nType=Application\nName=" + APP_NAME + "\nGenericName=VR Media Player\n"
        "Exec=" + run(LAUNCHER) + "\nIcon=" + str(ROOT / "current/share/icons/hicolor/256x256/apps" / (APP_ID + ".png"))
        + "\nTerminal=false\nCategories=AudioVideo;Video;Player;\nActions=add-to-steam;save-diagnostics;uninstall;\n\n"
        "[Desktop Action add-to-steam]\nName=Add to Steam library\nExec=" + run("python3", HELPER, "add-to-steam") + "\n\n"
        "[Desktop Action save-diagnostics]\nName=Save diagnostics\nExec=" + run("python3", HELPER, "save-diagnostics") + "\n\n"
        "[Desktop Action uninstall]\nName=Uninstall\nExec=" + run("python3", HELPER, "uninstall") + "\n").encode())


def runtime_installed():
    """Whether launch.sh would find the runtime. The same search, so that Done is true and nothing that works is refused."""
    libraries = [HOME / ".steam/root", HOME / ".steam/steam", DATA / "Steam", HOME / ".local/share/Steam"]
    for place in libraries.copy():
        for folder in ("steamapps", "config"):
            with suppress(OSError):
                text = (place / folder / "libraryfolders.vdf").read_text(errors="surrogateescape")
                libraries += [Path(re.sub(r"\\(.)", r"\1", path)) for path in
                              re.findall(r'^\s*"(?:path|\d+)"\s*"(/(?:[^"\\]|\\.)*)"', text, re.MULTILINE)]
    name = RUNTIME[machine()][1]
    return any(os.access(library / "steamapps/common" / name / "run", os.X_OK) for library in libraries)


# Steam shortcut. When the running Steam offers its client interface (always on
# the Steam Frame), Steam itself adds or removes the shortcut, for the account
# that is signed in, without a restart (steam_client.py).
#
# Otherwise shortcuts.vdf is edited. Steam keeps shortcuts in memory and rewrites
# that file when it exits, so the file is changed only while Steam is stopped. On
# SteamOS the desktop runs inside Steam's service, so a separate systemd job stops
# Steam, changes the file and starts Steam again; the desktop closes meanwhile. On
# other desktops Steam is an ordinary program: it is asked to quit and started
# again, only when the person has agreed to that.

def require_steam():
    if (STEAM / "userdata").is_dir():
        return
    if (FLATPAK_STEAM / "userdata").is_dir():
        raise InstallError(APP_NAME + " needs the regular Steam. The Flatpak version of Steam can't open apps "
                           "installed outside its sandbox. Install Steam from your distribution or from "
                           "store.steampowered.com, then try again.")
    raise InstallError("Steam was not found. Open Steam and sign in, then try again.")


def in_steam():
    if steam_client.available():
        try:
            return steam_client.find(LAUNCHER) is not None
        except Exception as error:
            # Steam saves shortcuts.vdf when a shortcut changes, so it's the next best answer.
            log("Steam shortcut lookup through Steam failed: " + str(error))
    try:
        return steam.find_shortcut(STEAM, None, LAUNCHER)[1] is not None
    except Exception as error:
        log("Steam shortcut lookup failed: " + str(error))
        return False


def through_steam(remove=False):
    """Add (or complete) or remove the shortcut through the running Steam. False
    when Steam doesn't offer that or it failed; the file is changed instead then."""
    if not steam_client.available():
        return False
    try:
        if remove:
            steam_client.remove(LAUNCHER)
            log("Removed the Steam shortcut through Steam")
        else:
            appid, added, problems = steam_client.add(LAUNCHER, APP_NAME, ARTWORK, STEAM)
            log(("Added" if added else "Completed") + " the Steam shortcut through Steam: appid " + str(appid), *problems)
        return True
    except Exception:
        log("Changing the Steam shortcut through Steam failed:", *traceback.format_exc().splitlines())
        return False


def steam_service_active():
    try:
        return subprocess.run(["systemctl", "--user", "is-active", "--quiet", "steam.service"],
                              env=SYSTEMD_ENV).returncode == 0
    except OSError:
        return False


def steam_restart():
    """What changing the shortcut does to Steam: None (Steam is closed), "service"
    (SteamOS: Steam and the desktop restart) or "desktop" (Steam restarts)."""
    if not steam.steam_running():
        return None
    return "service" if steam_service_active() else "desktop"


def restart_note(remove=False):
    goal = "remove it from" if remove else "add it to"
    kind = steam_restart()
    if kind == "service":
        return "Steam restarts to " + goal + " your library, which closes this desktop."
    if kind == "desktop":
        return ("Steam needs to restart to " + goal + " your library. "
                "This also closes SteamVR and any game that's running.")
    return ""


def change_steam(remove):
    """Check everything that can fail before Steam is stopped, then run the job."""
    require_steam()
    try:
        steam.change_shortcut(LAUNCHER, ARTWORK, APP_NAME, STEAM, remove=remove, dry_run=True)
    except (OSError, ValueError) as error:
        log("Steam shortcut check failed: " + str(error))
        if not remove:
            raise InstallError(NOT_ADDED) from None
        raise InstallError("Unable to remove " + APP_NAME + " from Steam. Details are in " + LOG_NAME + ".") from None
    command = [sys.executable, str(HELPER), "steam-job", "remove" if remove else "add"]
    kind = steam_restart()
    if kind is None:
        return subprocess.run(command).returncode == 0
    if kind == "desktop":
        if not shutil.which("steam"):
            raise InstallError("Close Steam, then try again.")
        with progress("Restarting Steam…"):
            return subprocess.run(command).returncode == 0
    # --wait reports failures that happen before Steam stops. When Steam stops,
    # this process may end with the desktop; the job continues on its own.
    return subprocess.run(["systemd-run", "--user", "--quiet", "--collect", "--wait",
                           "--unit", APP_ID + "-steam-" + uuid.uuid4().hex[:8]] + command,
                          env=SYSTEMD_ENV).returncode == 0


def steam_job(remove):
    """Stop Steam, change the shortcut, start Steam. On SteamOS this runs outside the desktop session."""
    action = "Removing the Steam shortcut" if remove else "Adding the Steam shortcut"
    log(action)
    running = steam_restart()
    try:
        if running == "service":
            subprocess.run(["systemctl", "--user", "stop", "steam.service"], env=SYSTEMD_ENV,
                           check=True, timeout=60)
        elif running:
            subprocess.run(["steam", "-shutdown"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, timeout=60)
            log("Asked Steam to quit")
        until = time.monotonic() + 60
        while running and steam.steam_running() and time.monotonic() < until:
            time.sleep(0.5)
        if running and steam.steam_running():
            raise RuntimeError("Steam did not quit within 60 seconds")
        config, appid = steam.change_shortcut(LAUNCHER, ARTWORK, APP_NAME, STEAM, remove=remove)
        log(action + " done: account " + config.parent.name + ", appid " + str(appid))
    except Exception:
        log(action + " failed:", *traceback.format_exc().splitlines())
        raise SystemExit(1)
    finally:
        if running == "service":
            subprocess.run(["systemctl", "--user", "start", "steam.service"], env=SYSTEMD_ENV, timeout=60)
            log("Started Steam")
        elif running and not steam.steam_running():
            # Detached, so Steam outlives this job and the installer.
            subprocess.Popen(["steam"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                             stderr=subprocess.DEVNULL, start_new_session=True)
            log("Started Steam")


def remove_path(path):
    if path.is_dir() and not path.is_symlink():
        shutil.rmtree(path)
    elif path.exists() or path.is_symlink():
        path.unlink()


def uninstall(everything=False):
    relay = APP_DATA / "local-relay"
    releases = APP_DATA / "relay-releases"
    with locked():
        # An in-app update can leave the previous version running until restart.
        if in_use((ROOT / "releases").resolve()) or in_use(releases.resolve()):
            raise InstallError("Close " + APP_NAME + ", then try again.")
        log("Uninstalling" + (" and removing everything" if everything else ""))
        if not everything and not APP_DATA.is_symlink():
            # Keep local sign-ins and subscriptions in local-relay/data.
            remove_path(releases)
            if not relay.is_symlink():
                remove_path(relay / "tools")
                remove_path(relay / "cache")
        MENU_ENTRY.unlink(missing_ok=True)
        for path in (ROOT / "current", ROOT / "install.json", *own_releases(), *unfinished()):
            remove_path(path)
        store = ROOT / "releases"
        with suppress(OSError):  # stays when it holds anything else
            store.unlink() if store.is_symlink() else store.rmdir()
    log("Removed the app files")
    # Unless the cache shares a folder with what's kept (odd XDG settings or symlinks).
    cache = CACHE.resolve()
    if everything or not any(cache == kept or kept in cache.parents or cache in kept.parents
                             for kept in (path.resolve() for path in SAVED)):
        remove_path(CACHE)
        log("Removed the cache")
    if everything:
        for path in SAVED:
            remove_path(path)
        log("Removed the settings, history and logs")


def offline_folders():
    """The Offline videos folders: in the home folder, and on each drive downloads went to."""
    roots = [HOME]
    try:
        downloads = json.loads((APP_DATA / "offline.json").read_text()).get("downloads", [])
        roots += [Path(item["root"]) for item in downloads
                  if isinstance(item, dict) and isinstance(item.get("root"), str) and item["root"].startswith("/")]
    except (OSError, ValueError, AttributeError):
        pass
    folders = []
    for root in roots:
        folder = root / "Offline videos"
        if folder not in folders and (root != HOME or folder.is_dir()):
            folders.append(folder)
    return folders


# In-app updates: the newest published GitHub release that has an installer file.

def github(url, destination=None, progress=lambda received, total: None):
    """The JSON at `url`, or its bytes into `destination`; a total of 0 is unknown."""
    request = urllib.request.Request(url, headers={"User-Agent": APP_ID + "-updater"})
    with urllib.request.urlopen(request, timeout=20) as response:
        if not response.url.startswith("https://"):
            raise InstallError("The update address is not secure.")
        if destination is None:
            return json.loads(response.read(4 * 1024 ** 2))
        total = int(response.headers.get("Content-Length") or 0)
        received = reported = 0
        while block := response.read(64 * 1024):
            destination.write(block)
            received += len(block)
            if time.monotonic() - reported >= 0.5:
                reported = time.monotonic()
                progress(received, total)
        progress(received, total)


def newest_release():
    name = "Install-" + APP_NAME + "-{}-" + machine() + ".desktop"
    releases = [release for release in github(f"https://api.github.com/repos/{REPOSITORY}/releases?per_page=20")
                if not release.get("draft") and release.get("published_at")]
    for release in sorted(releases, key=lambda release: release["published_at"], reverse=True):
        for asset in release.get("assets", []):
            if asset.get("name") == name.format(release["tag_name"]):
                return release, asset["browser_download_url"]
    raise InstallError("No published release was found.")


def stage_delta(asset, staging, base, target, progress):
    import delta

    digest = asset.get("digest")
    if not isinstance(digest, str) or not re.fullmatch(r"sha256:[0-9a-fA-F]{64}", digest):
        raise ValueError("Missing or invalid delta digest")
    current = (ROOT / "current").resolve(strict=True)
    if current.parent != (ROOT / "releases").resolve():
        raise ValueError("Unexpected installed release path")
    patch = staging / "update.delta"
    with patch.open("wb") as output:
        github(asset["browser_download_url"], output, progress)
    sha = hashlib.sha256()
    with patch.open("rb") as source:
        for block in iter(lambda: source.read(1024 ** 2), b""):
            sha.update(block)
    if "sha256:" + sha.hexdigest() != digest.lower():
        raise ValueError("Delta digest mismatch")

    archive = staging / "release.tar"
    helper = staging / "helper.pyz"
    metadata = delta.apply(patch, current, archive, helper, app_id=APP_ID, architecture=machine(),
                           base=base, target=target)
    patch.unlink()
    extracted = safe_extract(archive, staging, lambda f: None, compressed=False)
    release_info(extracted, metadata)
    return extracted, helper, metadata


def update(current, release, url, progress):
    base, target = current["version"], release["tag_name"]
    name = f"Update-{APP_NAME}-{base}-to-{target}-{machine()}.delta"
    asset = next((a for a in release.get("assets", []) if a.get("name") == name), None)
    with locked():
        if installed() != current:
            raise InstallError("The installed version changed. Check for updates again.")
        clean_up()
        if asset:
            with tempfile.TemporaryDirectory(prefix=".stage-", dir=ROOT) as temporary:
                log("Installing " + name)
                try:
                    extracted, helper, metadata = stage_delta(asset, Path(temporary), base, target, progress)
                except NotEnoughSpace:
                    raise
                except Exception as error:
                    if isinstance(error, OSError) and error.errno in (errno.ENOSPC, errno.EDQUOT):
                        raise
                    log("Delta failed, downloading the full installer: " + str(error))
                else:
                    # Once activation starts, never retry with the full installer.
                    return activate(extracted, helper, metadata)
        with tempfile.TemporaryDirectory(prefix=".download-", dir=ROOT) as temporary:
            download = Path(temporary) / "installer.desktop"
            with download.open("wb") as output:
                github(url, output, progress)
            return install_file(download, lambda f: None, target=target)


def print_progress(received, total):
    print(json.dumps({"received": received, "total": total}), flush=True)


def helper_command(args):
    # The app stops a running helper with SIGTERM; exit through the cleanup path.
    signal.signal(signal.SIGTERM, lambda signum, frame: sys.exit(1))
    current = installed()
    version = current["version"] if current else ""
    try:
        if not current:
            raise InstallError(APP_NAME + " is not installed.")
        if args.command == "check":
            renew_artwork()  # after an update by an older version, which didn't
        release, url = newest_release()
        # Publication follows the build, so an older release never replaces a newer build.
        newer = release["tag_name"] != version and release["published_at"] > current["built_at"]
        if args.command == "check":
            status = "available" if newer else "current"
            version = release["tag_name"] if newer else version
        else:
            if newer:
                version = update(current, release, url,
                                 print_progress if args.progress else lambda received, total: None)
            status = "ready"
        print(json.dumps({"status": status, "version": version, "message": ""}))
    except Exception as error:
        log(args.command + " failed")
        status = "cannot-start" if isinstance(error, CannotStart) else "error"
        print(json.dumps({"status": status, "version": version, "message": failure(error)}))
        raise SystemExit(1)


def failure(error):
    if isinstance(error, InstallError):
        log("Stopped: " + str(error))
        return str(error)
    log("Failed:", *traceback.format_exc().splitlines())
    if isinstance(error, NoWindow):
        return APP_NAME + " can't open a window. Install zenity, then try again."
    if isinstance(error, OSError) and error.errno in (errno.ENOSPC, errno.EDQUOT):
        return "There is not enough free space. Free some storage and try again."
    if isinstance(error, OSError) and error.errno in (errno.EACCES, errno.EPERM, errno.EROFS) and error.filename:
        return APP_NAME + " can't write to " + str(Path(error.filename).parent) + "."
    return "Something went wrong. Details are in " + LOG_NAME + "."


ADD_LATER = ("To add it to Steam later, right-click " + APP_NAME + " in the application menu and choose "
             "Add to Steam library. If Steam is closed then, it doesn't need to restart.")
NOT_ADDED = "Unable to add " + APP_NAME + " to Steam. Details are in " + LOG_NAME + "."


def saved_shortcut():
    """The shortcut in the file Steam saves whenever one changes, or None."""
    try:
        return steam.find_entry(STEAM, None, LAUNCHER)[1]
    except Exception as error:
        log("Steam shortcut lookup failed: " + str(error))
        return None


def add_to_library(question, later):
    """Returns Done only when the library has the shortcut. Asks first only when Steam
    has to restart to add it, and never restarts for one that was already there."""
    require_steam()
    before = saved_shortcut()
    if not through_steam():
        entry, kind = saved_shortcut(), steam_restart()
        vr = entry and steam.get(entry, "OpenVR", 2) == b"\1\0\0\0"
        if not vr and not (before and kind == "desktop"):  # a desktop PC doesn't need the VR flag
            if before and kind:
                raise InstallError(NOT_ADDED)
            if kind and ask(question + "\n\n" + restart_note(), "Restart Steam" if kind == "desktop" else "Add to Steam",
                            "Later") != "ok":
                return later
            if not change_steam(remove=False) or not saved_shortcut():
                raise InstallError(NOT_ADDED)
    return "Done. " + APP_NAME + " is in your Steam library."


WAITING = {
    "en": '{app} is installed, but Steam still has to download "{runtime}". If Steam asks, choose Install.\n\n'
          "You can close this window. {app} stays installed and is ready when the download has finished.",
    "de": "{app} ist installiert, aber Steam muss noch „{runtime}“ herunterladen. Wenn Steam fragt, wähle "
          "Installieren.\n\nDu kannst dieses Fenster schließen. {app} bleibt installiert und ist bereit, sobald der "
          "Download fertig ist.",
    "es": "{app} está instalado, pero Steam aún tiene que descargar «{runtime}». Si Steam pregunta, elige "
          "Instalar.\n\nPuedes cerrar esta ventana. {app} seguirá instalado y estará listo cuando termine la descarga.",
    "fr": "{app} est installé, mais Steam doit encore télécharger « {runtime} ». Si Steam le demande, choisissez "
          "Installer.\n\nVous pouvez fermer cette fenêtre. {app} reste installé et sera prêt une fois le "
          "téléchargement terminé.",
    "ja": "{app}はインストールされましたが、Steamが「{runtime}」をダウンロードする必要があります。"
          "Steamで確認が表示されたら「インストール」を選んでください。\n\n"
          "このウィンドウは閉じてもかまいません。{app}はインストールされたままで、ダウンロードが終わると使えます。",
    "pt": "{app} está instalado, mas o Steam ainda precisa baixar “{runtime}”. Se o Steam perguntar, escolha "
          "Instalar.\n\nVocê pode fechar esta janela. {app} continua instalado e estará pronto quando o download terminar.",
    "zh": "{app} 已安装，但 Steam 还需要下载“{runtime}”。如果 Steam 询问，请选择“安装”。\n\n"
          "你可以关闭此窗口。{app} 会保持安装，下载完成后即可使用。",
}


def wait_for_runtime():
    """Has Steam download its runtime if it's missing. False if the person closed the window before
    it was there; launch.sh then asks Steam again."""
    if runtime_installed():
        return True
    app, _, name = RUNTIME[machine()]
    log("Waiting for Steam to download " + name)
    with suppress(OSError):
        subprocess.Popen(["steam", "steam://install/" + app], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         start_new_session=True)
    language = "en"
    with suppress(locale.Error):  # not on this computer; zenity then only takes ASCII
        locale.setlocale(locale.LC_ALL, "")
        language = locale.setlocale(locale.LC_MESSAGES)[:2]
    return wait(WAITING.get(language, WAITING["en"]).format(app=APP_NAME, runtime=name), runtime_installed)


def gui_install(path):
    metadata = read_metadata(path)
    if wrong := wrong_device(metadata):
        return message(wrong, error=True)  # not raised, which would write to the log
    current = installed()
    if current and current["version"] == metadata["version"]:
        text = APP_NAME + " " + metadata["version"] + " is already installed. Install it again?"
    elif current:
        text = "Update " + APP_NAME + " from " + current["version"] + " to " + metadata["version"] + "?"
    else:
        text = "Install " + APP_NAME + " " + metadata["version"] + "?"
    text += "\n\nYour settings and history are kept."
    choice = ask(text, "Install", "Cancel", "Uninstall" if current else None)
    if choice == "extra":
        return gui_uninstall()
    if choice != "ok":
        return
    require_steam()
    with progress("Installing " + APP_NAME + "…") as report:
        version = install(path, report)
    done = add_to_library(APP_NAME + " " + version + " is installed. Add it to your Steam library?",
                          "Done. Open " + APP_NAME + " from the application menu.\n\n" + ADD_LATER)
    if wait_for_runtime():
        message(done)


def gui_add_to_steam():
    message(add_to_library("Add " + APP_NAME + " to your Steam library?", ADD_LATER))


def gui_uninstall():
    steam_entry = in_steam()
    by_steam = steam_entry and steam_client.available()
    kind = steam_restart() if steam_entry and not by_steam else None
    text = ("Uninstall " + APP_NAME + "?\n\nUninstall keeps your settings and history. "
            "Remove everything deletes them too.")
    if kind == "service":
        text += "\n\n" + restart_note(remove=True)
    choice = ask(text, "Uninstall", "Cancel", "Remove everything", default_cancel=True)
    if choice == "cancel":
        return
    everything = choice == "extra"
    offline = [str(folder).replace(str(HOME), "~", 1) for folder in offline_folders()]
    if len(offline) == 1:
        kept = "\n\nYour offline videos are kept, in " + offline[0] + "."
    else:
        kept = ("\n\nYour offline videos are kept, in:\n" + "\n".join(offline)) if offline else ""
    if everything and ask("Remove " + APP_NAME + " and everything it saved? This can't be undone." + kept,
                          "Remove everything", "Cancel", default_cancel=True) != "ok":
        return
    if kind == "desktop" and ask(restart_note(remove=True) + " Restart Steam now?",
                                 "Restart Steam", "Later") != "ok":
        steam_entry = False
    uninstall(everything)
    still_listed = kind == "desktop" and not steam_entry
    if by_steam:
        still_listed = not through_steam(remove=True)
    elif steam_entry and not change_steam(remove=True):
        raise InstallError("Unable to remove " + APP_NAME + " from Steam. Details are in " + LOG_NAME + ".")
    finish_uninstall()
    if everything:
        text = APP_NAME + " and everything it saved are removed." + kept
        if not (by_steam and still_listed):  # kept when removing it through Steam failed: it has the details
            LOG.unlink(missing_ok=True)
    else:
        text = APP_NAME + " is uninstalled. Your settings and history are kept."
    if still_listed:
        text += ("\n\nIt's still listed in Steam. To remove it, right-click it in your Steam library and "
                 "choose Manage, then Remove non-Steam game from your library.")
    message(text)


def finish_uninstall():
    """Remove the helper and launcher last; the Steam job needs them."""
    with suppress(OSError):
        for path in (HELPER, LAUNCHER, ROOT / ".lock"):
            path.unlink(missing_ok=True)
        ROOT.rmdir()  # stays when it holds anything that isn't the app's


def gui_save_diagnostics():
    """Save a local ZIP of logs and settings and open its folder."""
    result = subprocess.run([str(LAUNCHER), "--save-diagnostics"], capture_output=True, text=True, timeout=120)
    lines = [line for line in result.stdout.splitlines() if line.startswith("/")]
    if result.returncode or not lines:
        raise RuntimeError("Could not save diagnostics: " + (result.stderr.strip() or "no file was written"))
    path = Path(lines[-1])
    subprocess.Popen(["xdg-open", str(path.parent)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    warning = next((line + "\n\n" for line in result.stderr.splitlines() if line.startswith("Relay logs ")), "")
    message("Saved " + path.name + " in " + str(path.parent) + ".\n\n"
            + warning + "Nothing was sent. Review the ZIP before sharing it. GitHub issue attachments are public.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=("gui", "install", "check", "update", "add-to-steam",
                                            "save-diagnostics", "uninstall", "steam-job"))
    parser.add_argument("argument", nargs="?", help="gui, install: installer file; steam-job: add or remove")
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--progress", action="store_true",
                        help="update: a JSON line about twice a second while downloading")
    args = parser.parse_args()
    if args.command in ("check", "update"):
        return helper_command(args)
    if args.command == "install":
        # Without dialogs (scripted installs): the same install, the
        # Steam shortcut left as it is.
        print("Installed " + install(Path(args.argument)))
        return
    if args.command == "steam-job":
        steam_job(args.argument == "remove")
        if args.argument == "remove":
            finish_uninstall()
        return
    try:
        if args.command == "gui":
            gui_install(args.argument)
        elif args.command == "add-to-steam":
            gui_add_to_steam()
        elif args.command == "save-diagnostics":
            gui_save_diagnostics()
        else:
            gui_uninstall()
    except Exception as error:
        message(failure(error), error=True)
        if args.command != "gui":  # the bootstrap would tell it again
            raise SystemExit(1)
