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
            weights = numbers(row[4:7], 3) if len(row) > 4 else (1, .5, .5)
            if min(weights) < 0 or weights[0] > 1 or sum(weights[1:]) > 1.00001:
                raise ValueError("Invalid house or screen lighting weights")
            # Optional horizontal direction of a rounded edge. Zero
            # in the packed data means matte, including older rooms.
            edge = 0
            if len(row) > 7:
                if row[7] not in ("metal", "leather"):
                    raise ValueError("Expected metal or leather and an angle")
                angle, = numbers(row[8:], 1)
                edge = (128 if row[7] == "metal" else 1) + round((angle % 360) * 126 / 360)
            positions.append(xyz + tuple(round(w * 255) for w in weights) + (edge,))
        if row[0] == "vt":
            u, v = numbers(row[1:], 2)
            if not (0 <= u <= 1 and 0 <= v <= 1):
                raise ValueError("UV outside the baked atlas")
            uv.append((u, 1 - v))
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


def seats(path, vertices, indices):
    # A triangle lies inside its axis-aligned box. Its box distance, rounded
    # down a little for float conversion, is safe even on an edge or a corner.
    boxes = []
    for i in range(0, len(indices), 3):
        axes = zip(*(vertices[j][:3] for j in indices[i:i + 3]))
        boxes.append([(min(a), max(a)) for a in axes])
    ids = set()
    for seat in json.loads(path.read_text()):
        name = seat["id"]
        eye = numbers(seat["eye"], 3)
        centre = numbers(seat["target"], 3)
        extent = numbers(seat["half_extent"], 3)
        if not re.fullmatch("[a-z0-9_-]{1,31}", name) or name in ids or min(extent) <= 0:
            raise ValueError(f"Invalid seat: {name}")
        if not ids and any(eye):
            raise ValueError("Place the default seat at the origin")
        ids.add(name)
        def distance(box):
            return math.sqrt(sum(max(lo - x, x - hi, 0) ** 2 for x, (lo, hi) in zip(eye, box)))
        radius = min(map(distance, boxes)) - .001
        # The forward view only uses this radius when every ray points
        # towards -Z and both eyes are at most 15 cm behind the seat origin.
        forward = min(distance(b) for b in boxes if b[2][0] <= eye[2] + .151) - .001
        if radius <= 0:
            raise ValueError(f"Geometry intersects {name}'s eye position or needs subdividing")
        yield struct.pack("<32s11f", name.encode(), *eye, *centre, *extent, radius, forward)


def pack(base):
    vertices, indices = mesh(base.with_suffix(".obj"))
    w, h, rgba = atlas(base.with_suffix(".tga"))
    places = list(seats(base.with_suffix(".json"), vertices, indices))
    if not places:
        raise ValueError("Missing default seat")
    with base.with_suffix(".room").open("wb") as out:
        out.write(struct.pack("<4s5I", b"VRR2", len(places), len(vertices), len(indices), w, h))
        out.writelines(places)
        out.writelines(struct.pack("<5f4B", *v) for v in vertices)
        out.write(struct.pack(f"<{len(indices)}I", *indices))
        out.write(rgba)
    print(f"{len(places)} seats, {len(vertices)} vertices, {len(indices) // 3} triangles, {w}x{h}")


if __name__ == "__main__":
    if len(sys.argv) != 2:
        sys.exit("Usage: python3 pack.py PATH/NAME (without extension)")
    pack(Path(sys.argv[1]))
