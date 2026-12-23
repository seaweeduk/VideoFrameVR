# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Pack a triangulated OBJ, a baked RGBA TGA and a seat list into one .room."""

import json
import math
import re
import struct
import sys
from pathlib import Path


def numbers(row, count):
    values = tuple(map(float, row))
    if len(values) != count or not all(math.isfinite(v) for v in values):
        raise ValueError(f"Expected {count} finite values, got {row}")
    return values


def mesh(path):
    positions, uv, vertices, indices = [], [], {}, []
    for line in path.read_text().splitlines():
        row = line.partition("#")[0].split()
        if not row:
            continue
        if row[0] == "v":
            xyz = numbers(row[1:4], 3)
            if row[4:5] == ["bytes"]:
                # A room with shaders of its own fills these in.
                attributes = tuple(map(int, row[5:]))
                if len(attributes) != 16 or min(attributes) < 0 or max(attributes) > 255:
                    raise ValueError("Expected sixteen attribute bytes")
                positions.append(xyz + attributes)
                continue
            # Keep the overall response separate so dimly lit surfaces
            # still have eight bits of precision for the direction of light.
            house, accent, *zones = numbers(row[4:14], 10) if len(row) > 4 else (1, 0, *([0] * 8))
            total = sum(zones)
            if min(house, accent, *zones) < 0 or house > 2 or accent > 1 or total > 2.00001:
                raise ValueError("Invalid house, accent or screen lighting weights")
            tint = numbers(row[14:17], 3) if len(row) > 14 else (1, 1, 1)
            # Rounded edges encode direction. Planes share the last code.
            planes = ("satin", "lacquer", "brushed", "fabric")
            edge = 0
            gloss = 0
            if len(row) > 17 and row[17] in planes:
                if len(row) != 20 or row[18] not in ("x", "y"):
                    raise ValueError("Expected finish, x or y and highlight strength")
                edge = 255
                gloss, = numbers(row[19:], 1)
            elif len(row) > 17:
                if row[17] not in ("metal", "leather"):
                    raise ValueError(f"Unknown finish: {row[17]}")
                angle, gloss = numbers(row[18:], 2)
                edge = (128 if row[17] == "metal" else 1) + round((angle % 360) * 126 / 360)
            if min(*tint, gloss) < 0 or max(*tint, gloss) > 1:
                raise ValueError("Tint and highlight strength must be between 0 and 1")
            weights = (round(house * 127.5), round(accent * 255), round(min(total, 2) * 127.5), edge)
            shares = tuple(round(w * 255 / total) if total else 0 for w in zones)
            strength = round(gloss * 255)
            if edge == 255:
                strength = round(math.sqrt(gloss) * 31) | (planes.index(row[17]) << 5)
                if row[18] == "x":
                    strength |= 128
            positions.append(xyz + weights + shares + tuple(round(w * 255) for w in tint) + (strength,))
        if row[0] == "vt":
            u, v = numbers(row[1:], 2)
            if not (0 <= u <= 1 and 0 <= v <= 1):
                raise ValueError("UV outside the baked atlas")
            uv.append((round(u * 65535), round((1 - v) * 65535)))
        if row[0] == "f":
            if len(row) != 4:
                raise ValueError("Triangulate the mesh before exporting")
            for corner in row[1:]:
                p, t = map(int, corner.split("/")[:2])
                if not (1 <= p <= len(positions) and 1 <= t <= len(uv)):
                    raise ValueError(f"Invalid vertex or UV index: {corner}")
                position = positions[p - 1]
                vertex = position[:3] + uv[t - 1] + position[3:]
                indices.append(vertices.setdefault(vertex, len(vertices)))
    if not indices:
        raise ValueError("No triangles")
    return list(vertices), indices


def atlas(path):
    data = path.read_bytes()
    skip, palette, kind, w, h, bits, flags = struct.unpack_from("<BBB9xHHBB", data)
    if palette or kind != 2 or bits != 32 or flags & 0xd0 or not (0 < w <= 4096 and 0 < h <= 4096):
        raise ValueError("Expected uncompressed 32-bit TGA, at most 4096 per side")
    pixels = bytearray(data[18 + skip:18 + skip + w * h * 4])
    if len(pixels) != w * h * 4:
        raise ValueError("Incomplete image")
    pixels[0::4], pixels[2::4] = pixels[2::4], pixels[0::4]
    if not flags & 0x20:
        pixels = b"".join(pixels[i:i + w * 4] for i in range((h - 1) * w * 4, -1, -w * 4))
    return w, h, pixels


def f32(x):
    # Match the packed mesh and the player's single-precision intersections,
    # including which triangle wins on a shared edge.
    return struct.unpack_from("<f", struct.pack("<f", x))[0]


def subtract(a, b):
    return tuple(f32(x - y) for x, y in zip(a, b))


def cross(a, b):
    return tuple(f32(f32(a[i] * b[j]) - f32(a[j] * b[i])) for i, j in ((1, 2), (2, 0), (0, 1)))


def dot(a, b):
    x, y, z = (f32(x * y) for x, y in zip(a, b))
    return f32(f32(x + y) + z)


def marker(eye, target, positions, indices, boxes):
    # Keep the ring on the sightline to the cushion, but at the depth of
    # the first visible surface when a chair back or armrest hides it.
    ray = subtract(target, eye)
    nearest = 1
    # Reject boxes outside the segment's bounds before doing vector math.
    # Pad the bounds for rounding at the ends and along triangle edges.
    (x0, x1), (y0, y1), (z0, z1) = (
        (min(a, b) - 1e-5, max(a, b) + 1e-5) for a, b in zip(eye, target))
    for i, (x, y, z) in enumerate(boxes):
        if (x[1] < x0 or x[0] > x1 or y[1] < y0 or y[0] > y1 or z[1] < z0 or z[0] > z1):
            continue
        # Möller-Trumbore, front faces only, barycentrics scaled by det.
        a, b, c = (positions[j] for j in indices[3 * i:3 * i + 3])
        ab, ac = subtract(b, a), subtract(c, a)
        p = cross(ray, ac)
        det = dot(ab, p)
        if det <= 1e-8:
            continue
        offset = subtract(eye, a)
        u = dot(offset, p)
        if u < 0 or u > det:
            continue
        q = cross(offset, ab)
        v = dot(ray, q)
        if v < 0 or f32(u + v) > det:
            continue
        t = f32(dot(ac, q) / det)
        if 0 < t < nearest:
            nearest = t
    return tuple(f32(x + f32(d * nearest)) for x, d in zip(eye, ray))


def seats(path, vertices, indices):
    # A triangle lies inside its axis-aligned box. Its box distance, rounded
    # down a little for float conversion, is safe even on an edge or a corner.
    boxes = []
    for i in range(0, len(indices), 3):
        axes = zip(*(vertices[j][:3] for j in indices[i:i + 3]))
        boxes.append([(min(a), max(a)) for a in axes])
    ids = set()
    places, eyes, targets = [], [], []
    for seat in json.loads(path.read_text()):
        name = seat["id"]
        eye = numbers(seat["eye"], 3)
        centre = numbers(seat["target"], 3)
        extent = numbers(seat["half_extent"], 3)
        if not re.fullmatch("[a-z0-9_-]{1,31}", name) or name in ids or min(extent) <= 0:
            raise ValueError(f"Invalid seat: {name}")
        if not ids and eye[0]:
            raise ValueError("Centre the default seat at X = 0")
        ids.add(name)
        def distance(box):
            return math.sqrt(sum(max(lo - x, x - hi, 0) ** 2 for x, (lo, hi) in zip(eye, box)))
        radius = min(map(distance, boxes)) - .001
        # The forward view only uses this radius when every ray points
        # towards -Z and both eyes are at most 15 cm behind the seat origin.
        forward = min(distance(b) for b in boxes if b[2][0] <= eye[2] + .151) - .001
        if radius <= 0:
            raise ValueError(f"Geometry intersects {name}'s eye position or needs subdividing")
        places.append(struct.pack("<32s11f", name.encode(), *eye, *centre, *extent, radius, forward))
        eyes.append(tuple(map(f32, eye)))
        targets.append(tuple(map(f32, centre)))
    if not places:
        raise ValueError("Missing default seat")
    # One row per viewing seat, one XYZ per destination in the same order.
    positions = [tuple(map(f32, v[:3])) for v in vertices]
    markers = []
    for i, eye in enumerate(eyes):
        for j, target in enumerate(targets):
            point = target if i == j else marker(eye, target, positions, indices, boxes)
            markers.append(struct.pack("<3f", *point))
    return places, markers


def pack(base):
    vertices, indices = mesh(base.with_suffix(".obj"))
    w, h, rgba = atlas(base.with_suffix(".tga"))
    places, markers = seats(base.with_suffix(".json"), vertices, indices)
    with base.with_suffix(".room").open("wb") as out:
        out.write(struct.pack("<4s5I", b"VRR4", len(places), len(vertices), len(indices), w, h))
        out.writelines(places)
        out.writelines(markers)
        out.writelines(struct.pack("<3f2H16B", *v) for v in vertices)
        out.write(struct.pack(f"<{len(indices)}I", *indices))
        out.write(rgba)
    print(f"{len(places)} seats, {len(vertices)} vertices, {len(indices) // 3} triangles, {w}x{h}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 pack.py PATH/NAME (without extension)")
    pack(Path(sys.argv[1]))
