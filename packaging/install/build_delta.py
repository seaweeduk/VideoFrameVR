#!/usr/bin/env python3
# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Build an incremental update from a published app archive and a new installer."""

import argparse
import base64
import gzip
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import sys
import tarfile

import delta


BLOCK = 64 * 1024
WINDOW = 1024 ** 2


def installer(path):
    metadata = None
    helper = bytearray()
    archive = bytearray()
    with path.open("rb") as source:
        for line in source:
            if line.startswith(b"#@"):
                if metadata is not None:
                    raise ValueError("Duplicate installer metadata")
                metadata = json.loads(line[2:])
            elif line.startswith(b"#H"):
                helper.extend(base64.b64decode(line[2:].strip(), validate=True))
            elif line.startswith(b"#A"):
                archive.extend(base64.b64decode(line[2:].strip(), validate=True))
    if (not metadata or metadata["archive_size"] != len(archive)
            or metadata["archive_sha256"] != hashlib.sha256(archive).hexdigest()
            or metadata["helper_sha256"] != hashlib.sha256(helper).hexdigest()):
        raise ValueError("Invalid installer payload")
    return metadata, helper, gzip.decompress(archive)


def contents(raw, member):
    return raw[member.offset_data:member.offset_data + member.size]


def index(raw):
    """Index regular files relative to the release directory, ignoring links."""
    files = {}
    with tarfile.open(fileobj=io.BytesIO(raw), mode="r:") as tar:
        top = PurePosixPath(tar.getmembers()[0].name).parts[0]
        for member in tar:
            path = PurePosixPath(member.name)
            if path.is_absolute() or ".." in path.parts or path.parts[0] != top:
                raise ValueError("Invalid release archive path")
            if member.isfile():
                name = str(path.relative_to(top))
                if name in files or member.issparse() or name == ".":
                    raise ValueError("Invalid release archive member")
                files[name] = member
    release = json.loads(contents(raw, files["RELEASE.json"]))
    if release["channel"] != "github":
        raise ValueError("Expected a GitHub release archive")
    return release, files


def binary_ranges(old, new, start):
    """Follow shifts in the executable and merge consecutive matching blocks."""
    ranges = []
    shift = 0
    for pos in range(0, len(new), BLOCK):
        block = new[pos:pos + BLOCK]
        offset = pos + shift
        if offset < 0 or not old.startswith(block, offset):
            offset = old.find(block, max(0, offset - WINDOW), offset + WINDOW + len(block))
            if offset < 0:
                continue
            shift = offset - pos
        if ranges:
            destination, source, length = ranges[-1]
            if destination + length == start + pos and source + length == offset:
                ranges[-1][2] += len(block)
                continue
        ranges.append([start + pos, offset, len(block)])
    return ranges


def copy_plan(old, raw, files):
    copies = []
    for name, member in files.items():
        previous = old.get(name)
        if not previous:
            continue
        data = contents(raw, member)
        ranges = []
        if data == previous:
            ranges = [[member.offset_data, 0, len(data)]]
        elif name == "bin/videoframevr":
            ranges = binary_ranges(previous, data, member.offset_data)
        # Check the installed release identity even though its version changed.
        if ranges or name == "RELEASE.json":
            copies.append([name, len(previous), hashlib.sha256(previous).hexdigest(), ranges])
    return copies


def encode(base, metadata, helper, raw, copies):
    header = {"format": 1, "base": base, "metadata": metadata, "helper_size": len(helper),
              "tar_size": len(raw), "tar_sha256": hashlib.sha256(raw).hexdigest(), "copies": copies}
    patch = io.BytesIO()
    with gzip.GzipFile(fileobj=patch, mode="wb", compresslevel=6, mtime=0) as output:
        output.write(json.dumps(header, separators=(",", ":")).encode() + b"\n")
        output.write(helper)
        # Preserve headers, padding, links and all other bytes verbatim.
        position = 0
        for _, _, _, ranges in copies:
            for start, _, length in ranges:
                output.write(memoryview(raw)[position:start])
                position = start + length
        output.write(memoryview(raw)[position:])
    return patch.getvalue()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path, help="Previous release's app .tar.gz")
    parser.add_argument("installer", type=Path, help="New release's .desktop installer")
    parser.add_argument("--output", type=Path, required=True, help="Output file")
    args = parser.parse_args()

    with gzip.open(args.archive, "rb") as source:
        raw = source.read()
    base, files = index(raw)
    old = {name: contents(raw, member) for name, member in files.items()}
    del raw
    metadata, helper, raw = installer(args.installer)
    target, files = index(raw)
    app_id = json.loads(Path(__file__).with_name("config.json").read_text())["app_id"]
    if (base["app_id"] != app_id or base["architecture"] not in ("x86_64", "aarch64")
            or target["app_id"] != app_id or target["architecture"] != base["architecture"]
            or target["version"] == base["version"]
            or any(metadata[key] != target[key] for key in ("app_id", "architecture", "version"))):
        parser.error("Expected distinct versions of the same app and architecture")

    patch = encode(base["version"], metadata, helper, raw, copy_plan(old, raw, files))
    tar, pyz = io.BytesIO(), io.BytesIO()
    with gzip.GzipFile(fileobj=io.BytesIO(patch), mode="rb") as source:
        result = delta._decode(source, lambda name: io.BytesIO(old[name]), tar, pyz, app_id=app_id,
                               architecture=base["architecture"], base=base["version"], target=target["version"])
    if result != metadata or tar.getvalue() != raw or pyz.getvalue() != helper:
        raise ValueError("Update failed round-trip verification")
    if len(patch) >= metadata["archive_size"]:
        print("Skipping update: no smaller than the full archive", file=sys.stderr)
        return 3
    args.output.write_bytes(patch)
    print(args.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
