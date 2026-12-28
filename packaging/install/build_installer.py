#!/usr/bin/env python3
# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Turn a release archive into the single installer file users download.

The file is a .desktop entry, so Dolphin can open it after KDE's trust prompt.
Its comment lines carry the installer code and the archive in base64.
"""

import argparse
import base64
from datetime import datetime, timezone
import hashlib
import io
import json
from pathlib import Path
import tarfile
import zipfile

HERE = Path(__file__).resolve().parent

# Runs from the Exec line, after windows.py: unpack the helper and start the install
# dialogs. The helper ends with 0 once the person has seen the outcome. Whatever else
# happens to it is told here, so opening the file never ends without a window.
BOOTSTRAP = (HERE / "windows.py").read_text() + '''
import sys

def start(path):
    import base64, hashlib, json
    helper = b""
    with open(path, "rb") as source:
        for line in source:
            if line.startswith(b"#@"):
                metadata = json.loads(line[2:])
            elif line.startswith(b"#H"):
                helper += base64.b64decode(line[2:])
            elif line.startswith(b"#A"):
                break
    if hashlib.sha256(helper).hexdigest() != metadata["helper_sha256"]:
        raise ValueError("Damaged helper")
    # In memory, so that it also starts when there is no room for temporary files.
    with open(os.memfd_create("helper.pyz"), "wb") as pyz:
        pyz.write(helper)
        pyz.flush()
        return subprocess.call([sys.executable, "-I", f"/proc/self/fd/{pyz.fileno()}", "gui", path],
                               pass_fds=[pyz.fileno()])

try:
    failed = start(sys.argv[1]) and "The installer stopped before it finished. Open it again."
except OSError as error:
    failed = f"The installer can't start: {error.strerror}."
except Exception:
    failed = "The installer file is damaged. Download it again."
if failed:
    message(failed, error=True)
    sys.exit(1)
'''

# Reads the bootstrap only, not the whole file. -I: no Python files or settings of the person's own.
EXEC = ("python3 -I -c \"import sys;exec(b''.join(l[2:] for l in open(sys.argv[1],'rb').readlines(65536)"
        " if l[:2]==b'#>'))\" %k")


def encoded(data, prefix):
    # 3072 bytes per line: each line decodes on its own.
    return "".join(prefix + base64.b64encode(data[i:i + 3072]).decode() + "\n"
                   for i in range(0, len(data), 3072))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="Release archive from packaging/release")
    parser.add_argument("--output", type=Path, help="Output folder; defaults to the archive's folder")
    args = parser.parse_args()
    config = json.loads((HERE / "config.json").read_text())
    with tarfile.open(args.archive) as tar:
        members = tar.getmembers()
        member = next(m for m in members if m.name.count("/") == 1 and m.name.endswith("/RELEASE.json"))
        release = json.load(tar.extractfile(member))
    if release["app_id"] != config["app_id"] or release["channel"] != "github":
        parser.error("The archive is not a GitHub release of " + config["app_name"])

    helper = io.BytesIO()
    helper.write(b"#!/usr/bin/env python3\n")
    with zipfile.ZipFile(helper, "w", zipfile.ZIP_DEFLATED) as package:
        package.writestr("__main__.py", "import installer\ninstaller.main()\n")
        package.write(HERE / "installer.py", "installer.py")
        package.write(HERE / "windows.py", "windows.py")
        package.write(HERE / "delta.py", "delta.py")
        package.write(HERE / "config.json", "config.json")
        package.write(HERE / "steam_client.py", "steam_client.py")
        for name in ["LICENSE", "README.md"]:
            package.write(HERE.parent / "frame-control" / name, "licenses/frame-control/" + name)
        package.write(HERE.parents[1] / "tools/install_steam_shortcut.py", "install_steam_shortcut.py")
    helper = helper.getvalue()
    archive = args.archive.read_bytes()
    metadata = {"schema": 1, "app_id": config["app_id"], "version": release["version"],
                "architecture": release["architecture"],
                "built_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
                "helper_sha256": hashlib.sha256(helper).hexdigest(),
                "archive_sha256": hashlib.sha256(archive).hexdigest(), "archive_size": len(archive),
                "installed_size": sum(m.size for m in members)}

    name = config["app_name"]
    output = (args.output or args.archive.parent) / f"Install-{name}-{release['version']}-{release['architecture']}.desktop"
    with output.open("w") as out:
        # A leading #! line stops KDE rewriting this large file when it marks it trusted.
        out.write("#!/usr/bin/env xdg-open\n[Desktop Entry]\nType=Application\n"
                  f"Name=Install {name}\nComment=Installs {name} {release['version']}\n"
                  f"Icon=system-software-install\nExec={EXEC}\nTerminal=false\n")
        out.write("#@" + json.dumps(metadata) + "\n")
        out.write("".join("#>" + line + "\n" for line in BOOTSTRAP.splitlines()))
        out.write(encoded(helper, "#H"))
        out.write(encoded(archive, "#A"))
    print(output)


if __name__ == "__main__":
    main()
