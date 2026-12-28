# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Offline acoustic occlusion by furniture in a packed room."""

from array import array
import ctypes
from itertools import accumulate
from math import cos, dist, floor, hypot, sin, sqrt
from pathlib import Path
import struct


_CELL = .25  # metres
_MARGIN = .32  # ignore the speaker cabinet or upholstery at either endpoint


def _mesh(data, vertices, indices):
    # The audio bake needs only positions and indices.
    # Use the SDK's native library, including on Python before 3.14.
    length, = struct.unpack("<I4x", data.read(8))
    size = vertices * 32 + indices * 4
    if max(length, size) > 128 * 1024 * 1024:
        raise ValueError("Room mesh too large")
    zstd = ctypes.CDLL("libzstd.so.1")
    zstd.ZSTD_decompress.restype = ctypes.c_size_t
    frame = data.read(length)
    buf = ctypes.create_string_buffer(size)
    if length != len(frame) or zstd.ZSTD_decompress(buf, ctypes.c_size_t(size), frame, ctypes.c_size_t(length)) != size:
        raise ValueError("Corrupt room mesh")
    planes = memoryview(buf).cast("B")
    xyz = bytearray(12 * vertices)
    for j in range(12):
        column = planes[j * vertices:(j + 1) * vertices]
        xyz[j::12] = bytes(v & 255 for v in accumulate(column))
    zigzag = bytearray(4 * indices)
    for j in range(4):
        offset = vertices * 32 + j * indices
        zigzag[j::4] = planes[offset:offset + indices]
    faces = array("I", accumulate((d >> 1) ^ -(d & 1) for d, in struct.iter_unpack("<I", zigzag)))
    return struct.iter_unpack("<3f", xyz), faces.tobytes()


def _triangles(path):
    with path.open("rb") as data:
        magic, count, vertices, indices, _, _ = struct.unpack("<4s5I", data.read(24))
        if magic != b"VRP1" or not count or indices % 3:
            raise ValueError(f"Unknown room format: {path}")
        eyes = list(struct.iter_unpack("<32x3f32x", data.read(76 * count)))
        data.seek(12 * count * count, 1)  # seat markers
        points, faces = _mesh(data, vertices, indices)

    # Test the seating area only. The bake handles the shell and rake.
    # Include the car bonnets at the drive-in.
    xs, ys, zs = zip(*eyes)
    reach = 3 if path.stem == "drive_in" else 2
    left, right = min(xs) - reach, max(xs) + reach
    low, high = min(ys) - 1.4, max(ys) + .5
    front, back = min(zs) - reach, max(zs) + reach
    inside = [(x, y, z) if left <= x <= right and low <= y <= high and front <= z <= back
              else None for x, y, z in points]
    for i, j, k in struct.iter_unpack("<III", faces):
        if inside[i] and inside[j] and inside[k]:
            yield inside[i], inside[j], inside[k]


def _cells(a, b, c):
    # Include both cells at a shared face, even for a ray on a grid edge.
    return range(floor((min(a, b, c) - 1e-7) / _CELL),
                 floor((max(a, b, c) + 1e-7) / _CELL) + 1)


def _axis(origin, delta, start):
    i = floor((origin + delta*start) / _CELL)
    if not delta:
        return i, 0, 2, 0  # no crossing within the segment [0, 1]
    step = 1 if delta > 0 else -1
    t = ((i + (delta > 0))*_CELL - origin) / delta
    return i, step, t, _CELL / abs(delta)


class Visibility:
    def __init__(self, room_path):
        self.cells = {}
        for a, b, c in _triangles(Path(room_path)):
            x, y, z = a
            u, v, w = b[0] - x, b[1] - y, b[2] - z
            p, q, r = c[0] - x, c[1] - y, c[2] - z
            tri = (x, y, z, u, v, w, p, q, r)
            xs, ys, zs = map(_cells, a, b, c)
            for i in xs:
                for j in ys:
                    for k in zs:
                        self.cells.setdefault((i, j, k), []).append(tri)

    def blocked(self, a, b):
        return self.intersect(a, b) is not None

    def patches(self, eye):
        # Equal solid-angle samples of the furniture visible from this
        # seat. The projected area divided by r² is 4 pi / count.
        count = 96
        for j in range(count):
            y = (2*j+1)/count - 1
            r = sqrt(1-y*y)
            angle = j * 2.39996323  # golden angle
            direction = (r*cos(angle), y, r*sin(angle))
            result = self.intersect(eye, tuple(x+2.5*d for x, d in zip(eye, direction)), True)
            if result:
                t, normal = result
                point = tuple(x+2.5*t*d for x, d in zip(eye, direction))
                yield point, normal, 4/count

    def intersect(self, a, b, nearest=False):
        """Intersect the interior of a segment with two-sided triangles."""
        length = dist(a, b)
        if length <= 2 * _MARGIN:
            return None
        start = _MARGIN / length
        end = 1 - start
        x, y, z = a
        dx, dy, dz = b[0] - x, b[1] - y, b[2] - z

        # Walk the cells in order of crossing their boundary planes.
        i, si, ti, di = _axis(x, dx, start)
        j, sj, tj, dj = _axis(y, dy, start)
        k, sk, tk, dk = _axis(z, dz, start)
        found = None
        while True:
            for ax, ay, az, u, v, w, p, q, r in self.cells.get((i, j, k), ()):
                # Möller-Trumbore, with the two triangle edges stored above.
                hx, hy, hz = dy*r - dz*q, dz*p - dx*r, dx*q - dy*p
                det = u*hx + v*hy + w*hz
                if abs(det) < 1e-12:
                    continue
                sx, sy, sz = x - ax, y - ay, z - az
                s = (sx*hx + sy*hy + sz*hz) / det
                if not 0 <= s <= 1:
                    continue
                cx, cy, cz = sy*w - sz*v, sz*u - sx*w, sx*v - sy*u
                t = (dx*cx + dy*cy + dz*cz) / det
                distance = (p*cx + q*cy + r*cz) / det
                if 0 <= t <= 1 - s and start < distance < end:
                    if not nearest:
                        return True
                    end = distance
                    normal = (v*r-w*q, w*p-u*r, u*q-v*p)
                    scale = (1 if det > 0 else -1)/hypot(*normal)
                    found = distance, tuple(x*scale for x in normal)
            if ti < tj and ti < tk:
                if ti >= end:
                    return found
                i += si
                ti += di
            elif tj < tk:
                if tj >= end:
                    return found
                j += sj
                tj += dj
            else:
                if tk >= end:
                    return found
                k += sk
                tk += dk
