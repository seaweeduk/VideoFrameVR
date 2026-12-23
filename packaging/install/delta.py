# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Reconstruct a release tar and installer helper from a verified update download."""

import gzip
import hashlib
import json
import os
import re
import stat


MAX_TAR = 2 * 1024 ** 3
MAX_HELPER = 16 * 1024 ** 2
MAX_HEADER = 1024 ** 2


def _installed_file(current, name):
    # Walk relative to open directories so even an intermediate symlink can't
    # redirect a read outside the installed release.
    parts = name.split("/")
    if any(part in ("", ".", "..") for part in parts):
        raise ValueError("Invalid update source path")
    flags = os.O_RDONLY | os.O_NOFOLLOW
    directory = os.open(current, flags | os.O_DIRECTORY)
    try:
        for part in parts[:-1]:
            child = os.open(part, flags | os.O_DIRECTORY, dir_fd=directory)
            os.close(directory)
            directory = child
        fd = os.open(parts[-1], flags | os.O_NONBLOCK, dir_fd=directory)
    finally:
        os.close(directory)
    if not stat.S_ISREG(os.fstat(fd).st_mode):
        os.close(fd)
        raise ValueError("Update source is not a regular file")
    return os.fdopen(fd, "rb")


def _length(value, limit, minimum=1):
    if type(value) is not int or not minimum <= value <= limit:
        raise ValueError("Invalid update length")
    return value


def _transfer(source, size, digest, output=None):
    while size:
        block = source.read(min(size, 1024 ** 2))
        if not block:
            raise ValueError("Truncated update or installed file")
        digest.update(block)
        if output is not None:
            output.write(block)
        size -= len(block)


def _decode(source, open_base, archive, helper, *, app_id, architecture, base, target):
    """Read one JSON line, the helper, then the literal bytes between copies."""
    line = source.readline(MAX_HEADER)
    if not line.endswith(b"\n"):
        raise ValueError("Missing or oversized update header")
    header = json.loads(line)
    metadata = header["metadata"]
    if (header["format"] != 1 or metadata["schema"] != 1 or header["base"] != base
            or metadata["version"] != target or base == target or metadata["app_id"] != app_id
            or metadata["architecture"] != architecture):
        raise ValueError("Update does not match the requested releases")
    for version in (base, target):
        if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._+-]{0,95}", version) or version.lower() == "latest":
            raise ValueError("Invalid update version")
    if (not re.fullmatch(r"[0-9a-f]{64}", metadata["archive_sha256"])
            or not isinstance(metadata["built_at"], str) or not metadata["built_at"]):
        raise ValueError("Invalid installer metadata")
    _length(metadata["archive_size"], MAX_TAR)
    total = _length(header["tar_size"], MAX_TAR)
    digest = hashlib.sha256()
    _transfer(source, _length(header["helper_size"], MAX_HELPER), digest, helper)
    if digest.hexdigest() != metadata["helper_sha256"]:
        raise ValueError("Installer helper checksum mismatch")

    digest = hashlib.sha256()
    position = 0
    remaining = MAX_TAR
    for name, size, expected, ranges in header["copies"]:
        remaining -= _length(size, remaining)
        with open_base(name) as installed:
            check = hashlib.sha256()
            _transfer(installed, size, check)
            if installed.read(1) or check.hexdigest() != expected:
                raise ValueError("Installed file differs from the published release")
            for start, offset, length in ranges:
                _length(start, total, position)
                _length(offset, size, 0)
                _length(length, min(size - offset, total - start))
                _transfer(source, start - position, digest, archive)
                installed.seek(offset)
                _transfer(installed, length, digest, archive)
                position = start + length
    _transfer(source, total - position, digest, archive)
    if source.read(1) or digest.hexdigest() != header["tar_sha256"]:
        raise ValueError("Release tar checksum mismatch")
    return metadata


def apply(patch, current, archive, helper, *, app_id, architecture, base, target):
    """Write new files in the caller's staging directory. The tar is uncompressed."""
    with gzip.open(patch, "rb") as source, archive.open("xb") as tar, helper.open("xb") as pyz:
        return _decode(source, lambda name: _installed_file(current, name), tar, pyz,
                       app_id=app_id, architecture=architecture, base=base, target=target)
