"""Bake first and second order specular arrivals for each viewing position."""

from itertools import product
from math import dist, exp
from pathlib import Path
import struct
import sys


# Half width, back wall, front wall, ceiling, screen centre height,
# front speaker offset, RT60 in seconds and high frequency damping.
# Coordinates are relative to the same reference eye as each room file.
HALLS = {
    "hills": (4.1, 4.1, -3.9, 2.96, 1.22, 2.31, .28, .56),
    "screening": (4, 3.5, -5.2, 2.4, .4, 3.18, .34, .56),
    "cinema": (9.4, 8.4, -13.46, 7.76, 1.94, 6.6, .81, .43),
    "independent_cinema": (6.15, 5.05, -11.268, 4.86, 1.2225, 4.15, .57, .49),
    "grand_cinema": (15, 14.795, -18.455, 16.01, 5.39, 11.2, 1.14, .38),
    "drive_in": (24, 18, -20, 24, 7.25, 8, 0, 0),
    "night_sky": (8, 6, -4, 7, 0, 1.7, 0, 0),
    "steamvr": (5, 4, -4, 3, 0, 1.7, .42, .53),
    "afterglow": (9, 7, -5, 5, 0, 2, .65, .6),
}


def sources(name, eye):
    half, back, front, ceiling, elevation, spacing, _, _ = HALLS[name]
    # The cinema side arrays extend along the rake. Use the pair serving
    # this row. In the small room the actual four cabinets stay fixed.
    side = (half - .15, eye[1] + 1.45, min(eye[2] + 1.1, back - .5))
    rear = (.55 * half, eye[1] + 1.45, back - .15)
    tower = (spacing, elevation, front + .2)
    if name == "screening":
        tower = (spacing, -.14, -4.646)
        side = (3.965, .762, 1.746)
        rear = (1.68, .762, 3.465)
    if name == "drive_in":
        side = (5, 1, 1)
        rear = (4, 1, 6)
    centre = (0, elevation, front + .2)
    if name == "hills":
        # Two towers beside the TV. Dialogue comes from the picture itself.
        tower = (spacing, .95, -3.43)
        side = (3.0, 1.7, .9)
        rear = (1.7, 1.8, 3.6)
    def pair(p):
        return [(-p[0], p[1], p[2]), p]
    # FLC/FRC are between centre and the screen edges, unlike the wide
    # channels beyond them. Height arrays cover the seats below each row.
    inner = (spacing * .5, elevation, front + .2)
    wide = (half - .15, eye[1] + .6, eye[2] - half * .58)
    height = min(ceiling - .15, eye[1] + 4)
    reach = height - eye[1]
    left = max(-half + .15, eye[0] - .7 * reach)
    right = min(half - .15, eye[0] + .7 * reach)
    def overhead(z):
        return [(x, height, z) for x in (left, eye[0], right)]
    return (pair(tower) + [centre, centre] + pair(side) + pair(rear) + [(0, rear[1], rear[2])]
            + pair(inner) + pair(wide) + [(eye[0], height, eye[2])]
            + overhead(max(front + .15, eye[2] - reach))
            + overhead(min(back - .15, eye[2] + reach))
            + [(left, height, eye[2]), (right, height, eye[2])])


def arrivals(name, eye, source):
    half, back, front, top, *_ = HALLS[name]
    # Pressure coefficients below and above the absorption crossover.
    # Approximate the carpeted rake by the local floor at the listener.
    planes = [(1, eye[1] - 1.19, .46, .16)]
    if name == "hills":
        # A rug and deep sofas on stone, plaster and glass to the left, lined
        # cedar, slate and bookshelves. The right side opens onto the pool.
        planes = [(1, 0, .46, .16), (0, -half, .50, .28), (1, top, .42, .20),
                  (2, front, .24, .12), (2, back, .34, .16)]
    elif name not in ("drive_in", "night_sky"):
        planes += [(0, -half, .54, .29), (0, half, .54, .29),
                   (1, top, .47, .22), (2, front, .24, .09), (2, back, .39, .16)]
    direct = dist(source, eye)
    seen = set()
    for order in (1, 2):
        for walls in product(planes, repeat=order):
            image = list(source)
            low = high = .32
            for axis, plane, bass, treble in walls:
                image[axis] = 2 * plane - image[axis]
                low *= bass
                high *= treble
            # Perpendicular surfaces commute. Count each image once.
            key = tuple(round(v, 5) for v in image)
            distance = dist(image, eye)
            extra = distance - direct
            if key in seen or extra < .12 or extra > 100:
                continue
            seen.add(key)
            direction = [(x - y) / distance for x, y in zip(image, eye)]
            yield (*direction, extra / 343, low * direct / distance,
                   high * direct / distance * exp(-.005 * extra))


def seats(path):
    with path.open("rb") as data:
        magic, count, *_ = struct.unpack("<4s5I", data.read(24))
        if magic != b"VRR4":
            raise ValueError(f"Unknown seat format: {path}")
        for _ in range(count):
            tag, x, y, z, *_ = struct.unpack("<32s11f", data.read(76))
            yield tag.rstrip(b"\0").decode("ascii"), (x, y, z)


def numbers(values):
    return ",".join(f"{v:.8e}f" for v in values)


def bake(out, name, tag, eye):
    env = "screening_room" if name == "screening" else name
    out.write('{"%s","%s",%s,{\n' % (env, tag, numbers(HALLS[name][-2:])))
    for i, source in enumerate(sources(name, eye)):
        paths = list(arrivals(name, eye, source)) if i != 3 else []
        out.write("{{%s},%d,{" % (numbers(source), len(paths)))
        for path in paths:
            out.write("{{%s},%s}," % (numbers(path[:3]), numbers(path[3:])))
        out.write("}},\n")
    out.write("}},\n")


if __name__ == "__main__":
    with Path(sys.argv[1]).open("w") as out:
        for env in ("steamvr", "night_sky", "afterglow"):
            bake(out, env, "", (0, 0, 0))
        for room in map(Path, sys.argv[2:]):
            if room.stem in HALLS:
                for tag, eye in seats(room):
                    bake(out, room.stem, tag, eye)
