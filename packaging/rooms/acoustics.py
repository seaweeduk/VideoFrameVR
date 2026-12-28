# SPDX-FileCopyrightText: VideoFrameVR contributors (https://github.com/seaweeduk/VideoFrameVR)
# SPDX-License-Identifier: GPL-3.0-only

"""Place the loudspeakers and bake the early sound field at each seat."""

from math import acos, atan2, cos, degrees, dist, exp, hypot, log1p, radians, sin, sqrt
from pathlib import Path
import struct
import sys

from visibility import Visibility


# Half width, back wall, front wall, ceiling, screen centre height,
# front speaker offset. Dimensions in metres.
# Coordinates are relative to the same reference eye as each room file.
HALLS = {
    "hills": (4.1, 4.1, -3.9, 2.96, 1.22, 2.31),
    "lodge": (4.3, 2.7, -12.5, 3, 2.26, 6.76),
    "treehouse": (4.7, 9.46, -11.2, 4.4, .914, 5.85),
    "station": (2.65, 3, -1.83, 3.22, 1.53, 2.211),
    "screening": (4, 3.5, -5.26, 2.32, .4, 3.18),
    "cinema": (9.4, 8.4, -13.46, 7.532, 1.94, 6.6),
    "independent_cinema": (6.15, 5.05, -11.268, 4.47, 1.2225, 4.15),
    "grand_cinema": (15, 14.795, -18.455, 16.01, 5.39, 11.2),
    "drive_in": (24, 18, -20, 24, 7.25, 8),
}
CINEMAS = ("cinema", "independent_cinema", "grand_cinema")
SCREEN_CHANNELS = (0, 1, 2, 3, 9, 10)


def outdoor(angle):
    # Virtual full-range speakers around the entire lot. Fit the rear pair
    # just inside its far edge, with clearance above the parked cars.
    radius = HALLS["drive_in"][1] - .25 - 1
    radius /= cos(radians(35))
    return radius*sin(radians(angle)), 1.8, .25-radius*cos(radians(angle))


# Side, rear and overhead cabinets on one side, in metres.
def arrays(name):
    if name == "station":
        return [(2.54, 1.93, .936)], [(1.6, 1.75, 2.89)], (1.12, 3.12, [-.82, 1.98])
    if name == "hills":
        return [(3.0, 1.7, .9)], [(1.7, 1.8, 3.6)], (2.1, 2.81, [-.22, 2.4])
    if name == "lodge":
        # Two in the rear corners of the porch roof and two on the cabin wall.
        return [(3.9, 2.5, 2.2)], [(1.7, 2.4, 2.55)], (2.5, 2.85, [-1.8, 1.8])
    if name == "treehouse":
        # Sling the sides from the deck stays and hut posts, the backs from
        # the woven wall and the heights from the rigging and rafters.
        sides = [(4.45, .55, 1.1), (2.25, 1.55, 6.8)]
        # Both seating areas have their own front, middle and rear heights.
        front, middle, rear = [-3, 5.2], [0, 6.25], [2.7, 8.1]
        return sides, [(1.65, 1.55, 8.8)], (1.5, 2.4, front + middle + rear)
    if name == "screening":
        return [(3.965, .762, 1.746)], [(1.68, .762, 3.465)], (1.63, 2.309, [-1.07, 2.722])
    if name == "cinema":
        zs = [-9.245 + 2.55*i for i in range(7)]
        sides = [(9.089, 2.33 + .40533*z, z) for z in zs[1:]]
        return sides, [(x, 4.81, 7.838) for x in (3.375, 6.075)], (3.55, 7.439, zs)
    if name == "independent_cinema":
        zs = [-11.268 + (i + .5)*16.318/6 for i in range(6)]
        sides = [(6.0405, 1.665 + i*.43, z) for i, z in enumerate((-3.989, -1.269, 1.451, 4.170))]
        return sides, [(2.825, 2.61, 4.858)], (2.89, 4.47, zs)
    if name == "grand_cinema":
        zs = [-18.455 + (i + .5)*33.25/8 for i in range(2, 8)]
        zs[-1] += .265
        sides = [(14.62, max(1.35, (z + 7.925)*.425 + 1.25), z) for z in zs]
        return sides, [(7.5, 8.45, 14.415)], (7.5, 15.65, zs[::2])
    if name == "drive_in":
        return [outdoor(100)], [outdoor(145)], (8, 14.25, [-13.75, .25, 14.25])
    raise ValueError(name)


def sources(name):
    _, _, front, _, elevation, spacing = HALLS[name]
    sides, rears, (width, height, zs) = arrays(name)
    tower = (spacing, elevation, front + .2)
    centre = (0, elevation, front + .2)
    if name == "station":
        tower = (spacing, elevation, -4)
        centre = (0, elevation, -4)
    if name == "screening":
        tower = (spacing, -.14, -4.646)
        centre = (0, elevation, -5)
    if name == "hills":
        # Two towers beside the TV. Dialogue comes from the picture itself.
        tower = (spacing, .95, -3.43)
    if name == "lodge":
        # Two slim boxes on the outer side of the screen's posts.
        tower = (spacing, 2.1, -12.62)

    def pair(group):
        return [[(-x, y, z) for x, y, z in group], group]

    def overhead(rows):
        return [[(x, height, z) for z in rows] for x in (-width, 0, width)]

    # Fixed zones, including when the listener sits outside the arrays.
    # Interpolate channels without a dedicated cabinet between their neighbours.
    split = round(len(zs)/3)
    middle = overhead(zs[split:-split] or [sum(zs)/len(zs)])
    inner = tuple((a+b)/2 for a, b in zip(centre, tower))
    wide = sides[0] if len(sides) > 1 else tuple((a+b)/2 for a, b in zip(tower, sides[0]))
    side, rear = pair(sides), pair(rears)
    surrounds = [s+r for s, r in zip(side, rear)]
    if name == "drive_in":
        wide = outdoor(60)
        surrounds = pair([outdoor(110)])
    elif name == "treehouse":
        wide = (4.3, .55, -2.5)
    return (pair([tower]) + [[centre], [centre]] + side + rear + [[(0, *rears[0][1:])]]
            + pair([inner]) + pair([wide]) + [middle[1]] + overhead(zs[:split])
            + overhead(zs[-split:]) + [middle[0], middle[2]]
            + surrounds)


def reference(name, layout):
    # Dolby reference listening position: centreline, two thirds back.
    # Use the seating rake to find the ear height at that depth.
    if name == "drive_in":
        return 0, .10, .25  # centre of the viewing area
    if name not in CINEMAS:
        return layout[0][1]
    _, back, front, *_ = HALLS[name]
    z = (front + 2*back)/3
    rows = sorted({(p[2], p[1]) for _, p in layout})
    for (a, ya), (b, yb) in zip(rows, rows[1:]):
        if a <= z <= b:
            return 0, ya + (yb-ya)*(z-a)/(b-a), z
    raise ValueError("Reference position outside the seating rake")


def cabinets(name, channel, group, ref, eye, layout):
    # Express the reflected field relative to one calibrated direct channel
    # at the listener. Never delay the direct feeds: unequal arrival times
    # comb-filter dialogue carried by both stereo speakers.
    levels = []
    for p in group:
        low, high = coverage(name, channel, p, eye, ref, layout)
        distance = dist(p, eye)
        levels.append((distance/343, hypot(low, high)/distance, p))
    norm = sqrt(sum(level**2 for _, level, _ in levels))
    return sorted((t, level/norm, p) for t, level, p in levels)


# Equivalent finishes, not measurements of the virtual sets. Energy
# absorption at 500 Hz and 4 kHz: Fabrisorb 1" (A and A-Mod), Cinema Black
# tile (midband NRC proxy), heavy carpet on foam and empty upholstered seats.
PANEL = (.71, .98)
BACKING = (.93, .95)
TILE = (.85, .95)
CARPET = (.57, .73)
SEATS = (.80, .70)
HARD = (.04, .07)


def blend(a, b, fraction):
    return tuple(x + fraction*(y-x) for x, y in zip(a, b))


def pressure(absorption, specular):
    return tuple(sqrt((1-alpha)*fraction) for alpha, fraction in zip(absorption, specular))


def decks(name, layout):
    if name == "station":
        return [(-1.04, 0)]
    if name == "hills":
        return [(-3.9, 0)]
    if name == "lodge":
        return [(-2.7, 0)]
    if name == "treehouse":
        return [(-3.25, -1.18), (4.42, -.13)]
    # Front edge and height of each carpeted platform. The apron extends
    # from the first platform to the screen wall.
    if name == "screening":
        return [(-5.26, -1.51), (-1.22, -1.19), (.75, -.55)]
    if name == "drive_in":
        return [(-20, -1.13)]
    rows = sorted({(z, y) for _, (_, y, z) in layout})
    if name == "grand_cinema":
        return [(z - (1.375 if i == 5 else 1.005), y - (1.359 if i == 5 else 1.199))
                for i, (z, y) in enumerate(rows)]
    step = .72 if name == "cinema" else 1.025
    return [(z - step, y - 1.193 if name == "cinema" else y - 1.19) for z, y in rows]


def room(name, floor, layout):
    # Diffuse mean flight time 4V/(c S), integrating the stepped section.
    if name in ("drive_in", "lodge", "treehouse"):
        return 0, 0, 0, 0
    half, back, front, top, *_ = HALLS[name]
    end = back
    area = 0
    for z, height in reversed(floor):
        area += (end - z) * (top - height)
        end = z
    area += (end - front) * (top - floor[0][1])
    volume = 2*half * area
    plan = 2*half*(back - front)
    ends = 4*half*(top - floor[0][1])  # includes the riser faces
    surface = 2*area + 2*plan + ends
    # Estimate treatment coverage separately from the exposed finish. Include atmospheric
    # losses at 20 C, 50% RH, in dB/m converted to energy attenuation.
    coverage = .78 if name == "grand_cinema" else .70 if name in CINEMAS else .48
    seating = blend(CARPET, SEATS, min(1, len(layout)*.65/plan))
    finishes = [(plan, seating), (plan, blend(HARD, TILE, coverage)),
                (2*area, blend(HARD, PANEL, coverage)), (ends, blend(HARD, BACKING, coverage))]
    if name == "station":
        finishes = [(plan, blend(HARD, CARPET, .54)), (plan, blend(HARD, TILE, .5)),
                    (2*area, blend(HARD, PANEL, .35)), (ends, blend(HARD, PANEL, .22))]
    if name == "hills":
        # Open pool side, rug and deep sofas on stone, lined cedar, glass, slate and books.
        finishes = [(plan, blend(blend(HARD, CARPET, .65), SEATS, .25)), (plan, blend(HARD, TILE, .60)),
                    (area, (1., 1.)), (area, (.12, .10)), (ends, (.22, .30))]
    def decay(band, loss):
        # Eyring: each encounter retains 1 - alpha of the incident energy.
        # The low-absorption approximation is poor here (mean alpha ~0.6).
        alpha = sum(s*material[band] for s, material in finishes) / surface
        absorption = -surface*log1p(-alpha)
        return .161*volume / (absorption + 4*volume*loss*.23026)
    return volume, 4*volume/(343*surface), decay(0, .0027), decay(1, .029)


def surfaces(name, floor):
    if name == "treehouse":
        for _, y in floor:
            yield 1, y, (.48, .21)
        return
    if name == "station":
        half, back, front, top, *_ = HALLS[name]
        for side in (-half, half):
            yield 0, side, (.53, .39)
        yield 1, 0, (.47, .29)
        yield 1, top, (.45, .27)
        yield 2, front, (.72, .62)
        yield 2, back, (.49, .33)
        return
    if name == "hills":
        # Open to the pool on the right. A rug on stone, plaster and glass to
        # the left, cedar, slate and bookshelves.
        yield 0, -4.1, (.40, .22)
        yield 1, 0, (.33, .11)
        yield 1, 2.96, (.35, .17)
        yield 2, 4.1, (.28, .14)
        yield 2, -3.9, (.28, .14)
        return
    if name == "lodge":
        # Rugs on the deck, rough boards overhead, logs behind.
        yield 1, 0, (.50, .22)
        yield 1, 3, (.50, .30)
        yield 2, 2.7, (.50, .28)
        return
    half, back, front, top, *_ = HALLS[name]
    if name == "drive_in":
        yield 1, floor[0][1], pressure((.15, .35), (.60, .35))  # rough gravel
        return
    sides = pressure(PANEL, (.65, .50))
    ceiling = pressure(TILE, (.80, .55))
    rear = pressure(BACKING, (.55, .25))
    yield 0, -half, sides
    yield 0, half, sides
    yield 1, top, ceiling
    yield 2, front, rear
    yield 2, back, rear
    for _, y in floor:
        yield 1, y, pressure(CARPET, (.45, .25))


def clear(a, b, floor):
    # A ray crossing a riser must clear its upper lip in both directions.
    if a[2] > b[2]:
        a, b = b, a
    for z, y in floor[1:]:
        if a[2] < z < b[2] and a[1] + (b[1]-a[1]) * (z-a[2])/(b[2]-a[2]) < y - .001:
            return False
    return True


def coverage(name, channel, source, hit, ref, layout):
    if name not in CINEMAS or channel == 3:
        return 1, 1
    if channel not in SCREEN_CHANNELS:
        # Aim the side arrays across the rake, and the back array down
        # the auditorium. The ceiling zones face the seats below them.
        x, y, z = source
        if y >= HALLS[name][3] - .5:
            target = (x, ref[1], z)
        elif z >= arrays(name)[1][0][2] - .01:
            front = min(layout, key=lambda seat: seat[1][2])[1]
            target = (x, front[1], front[2])
        else:
            _, elevation, row = min((abs(q[2]-z), q[1], q[2]) for _, q in layout)
            target = (-x, elevation, row)
        axis = tuple(a-b for a, b in zip(target, source))
        ray = tuple(a-b for a, b in zip(hit, source))
        cosine = sum(a*b for a, b in zip(axis, ray)) / (dist(source, target)*dist(source, hit))
        angle = degrees(acos(max(-1, min(1, cosine))))
        return .5**((angle/70)**2), .5**((angle/50)**2)
    # Screen horns aimed at the reference seat. Approximate a 90 x 50
    # degree pattern at -6 dB, with a wider low-frequency lobe.
    x, y, z = (b-a for a, b in zip(source, hit))
    u, v, w = (b-a for a, b in zip(source, ref))
    yaw = degrees(atan2(x, z) - atan2(u, w))
    pitch = degrees(atan2(y, hypot(x, z)) - atan2(v, hypot(u, w)))
    offset = (yaw/45)**2 + (pitch/(20 if pitch > 0 else 30))**2
    return .5**(.35*offset), .5**offset


def treehouse_scatter(eye, source, visibility):
    # Rough bark, the thatched eave and the weave scatter from small areas.
    # The open sides and the valley give no return.
    direct = dist(source, eye)
    for point, low, high in [((5.36, .45, -6.16), .16, .055),
                             ((0, 2.03, 4.06), .43, .07),
                             ((0, 1.46, 9.46), .22, .075)]:
        r, s = dist(eye, point), dist(source, point)
        delay = (r+s-direct)/343
        if delay < .0005 or visibility.blocked(source, point) or visibility.blocked(point, eye):
            continue
        gain = .32 * direct/(r+s) * min(1, 3/r)
        direction = [(x-y)/r for x, y in zip(point, eye)]
        yield (*direction, delay, gain*low, gain*high)


def arrivals(name, eye, source, channel, floor, patches, ref, layout, decay, visibility):
    direct = dist(source, eye)
    front = channel in SCREEN_CHANNELS
    _, _, screen, top, *_ = HALLS[name]
    at_ear = sqrt(sum(x*x for x in coverage(name, channel, source, eye, ref, layout))/2)
    if name == "treehouse":
        yield from treehouse_scatter(eye, source, visibility)
    for axis, plane, (bass, treble) in surfaces(name, floor):
        if front and axis == 2 and plane == screen:
            continue  # Baffled screen array.
        if (source[axis]-plane)*(eye[axis]-plane) <= 0:
            continue
        if (axis != 1 or plane == top) and abs(source[axis] - plane) < .4:
            continue
        image = list(source)
        image[axis] = 2*plane - source[axis]
        t = (plane-eye[axis]) / (image[axis]-eye[axis])
        hit = tuple(a + t*(b-a) for a, b in zip(eye, image))
        if name == "treehouse" and plane == floor[1][1] and hypot(hit[0], hit[2]-7.07) > 2.65:
            continue
        if name == "treehouse" and plane == floor[0][1]:
            # A grazing ray from the sail misses the boards. Only the rim
            # scatters it back, from the edge of the oval deck.
            radius = hypot(hit[0]/4.7, (hit[2]-.1)/3.35)
            if radius > 1.5:
                continue
            if radius > 1:
                hit = (hit[0]/radius, plane, .1+(hit[2]-.1)/radius)
                scale = 1 + dist(hit, source)/dist(eye, hit)
                image = [a+scale*(b-a) for a, b in zip(eye, hit)]
                bass /= radius**2
                treble /= radius**3
        if name == "station" and hit[2] < (floor[0][0] if axis == 1 and plane == 0 else screen) - 1e-6:
            continue
        if name == "hills" and axis == 2 and plane == screen and abs(hit[0]) > 2.75:
            continue
        # The snow around the porch swallows sound.
        if name == "lodge" and (abs(hit[0]) > 4.3 or not -2.7 < hit[2] < 2.71):
            continue
        ground = next((y for z, y in reversed(floor) if hit[2] >= z), floor[0][1])
        if hit[1] < ground - .001 or (axis == 1 and plane != top and plane != ground):
            continue
        if not clear(source, hit, floor) or not clear(hit, eye, floor):
            continue
        length = dist(image, eye)
        delay = (length-direct)/343
        if delay < .0005:
            continue
        low, high = coverage(name, channel, source, hit, ref, layout)
        # Furniture blocks the specular path. Keep a weaker low-frequency
        # contribution for wavelengths comparable with the obstacle.
        if visibility.blocked(source, hit) or visibility.blocked(hit, eye):
            low *= .35
            high *= .08
        # Later returns from treated walls lose coherence. Let the diffuse
        # field carry the decay instead of replaying whole syllables.
        gain = .32 * direct / (length * at_ear)
        if decay:
            gain *= .001**(max(0, delay - .025)/decay)
        direction = [(x-y)/length for x, y in zip(image, eye)]
        yield (*direction, delay, gain*bass*low, gain*treble*high*exp(-.00334*(length-direct)))

    # Lambertian scattering from nearby furniture. Accumulate visible
    # patches into two lateral returns, retaining their energy and direction.
    sides = [[], []]
    for point, normal, area in patches:
        r, s = dist(point, eye), dist(source, point)
        delay = (r+s-direct)/343
        cosine = sum(n*(a-b) for n, a, b in zip(normal, source, point))/s
        if delay < .0005 or cosine <= 0 or visibility.blocked(source, point):
            continue
        direction = [(x-y)/r for x, y in zip(point, eye)]
        sides[point[0] > eye[0]].append((area*cosine*(direct/s)**2, (*direction, delay)))
    for side in sides:
        if not side:
            continue
        energy = sum(e for e, _ in side)
        x, y, z, delay = (sum(e*p[j] for e, p in side)/energy for j in range(4))
        length = hypot(x, y, z)
        if length > 0:
            gain = .32 * sqrt(energy * (1-SEATS[0]))
            if name == "treehouse" and eye[2] >= floor[1][0]:
                # The mattress and loose bedding absorb more than a chair.
                gain *= .5
            yield (x/length, y/length, z/length, delay, gain, gain*.6)


def seats(path):
    with path.open("rb") as data:
        magic, count, *_ = struct.unpack("<4s5I", data.read(24))
        if magic != b"VRP1":
            raise ValueError(f"Unknown seat format: {path}")
        for _ in range(count):
            tag, x, y, z, *_ = struct.unpack("<32s11f", data.read(76))
            yield tag.rstrip(b"\0").decode("ascii"), (x, y, z)


def numbers(values):
    return ",".join(f"{v:.8e}f" for v in values)


def bake(out, name, tag, eye, layout, visibility):
    env = {"screening": "screening_room", "lodge": "snow_lodge"}.get(name, name)
    floor = decks(name, layout)
    ref = reference(name, layout)
    patches = list(visibility.patches(eye))
    volume, mean, decay, high_decay = room(name, floor, layout)
    out.write('{"%s","%s",%s,{\n' % (env, tag, numbers((decay, high_decay, mean))))
    for i, sources_for_channel in enumerate(sources(name)):
        group = cabinets(name, i, sources_for_channel, ref, eye, layout)
        first = group[0][0]
        position = [0., 0., 0.]
        total = diffuse = 0
        paths = []
        for travel, gain, source in group:
            # One binaural filter per array: weight unit directions by early
            # energy. Only reflected paths retain separate arrival times.
            distance = dist(source, eye)
            weight = gain**2 / (1+(travel-first)/.005)
            for j in range(3):
                position[j] += weight*(source[j]-eye[j])/distance
            total += weight/distance
            if i == 3:
                continue
            if decay:
                # Barron & Lee revised theory, relative to direct energy.
                # Q estimated from nominal horn coverage, lower for surrounds.
                q = 10 if i in SCREEN_CHANNELS else 6
                diffuse += gain**2 * 312*decay/volume * distance**2 * exp(-.04*distance/decay)/q
            for x, y, z, t, lo, hi in arrivals(name, eye, source, i, floor, patches, ref, layout,
                                                decay, visibility):
                paths.append((x, y, z, t+travel-first, gain*lo, gain*hi))
        position = group[0][2] if len(group) == 1 else tuple(x+y/total for x, y in zip(eye, position))
        paths = sorted(paths, key=lambda p: p[4]**2+p[5]**2, reverse=True)[:8]
        # The total reflected energy estimate includes the paths kept above.
        # Subtract their midband energy before synthesising the scattered field.
        diffuse = max(0, diffuse - sum(p[4]**2 for p in paths))
        out.write("{{%s},%s,%d,{" % (numbers(position), numbers([sqrt(diffuse)]), len(paths)))
        for path in paths:
            out.write("{{%s},%s}," % (numbers(path[:3]), numbers(path[3:])))
        out.write("}},\n")
    out.write("}},\n")


if __name__ == "__main__":
    with Path(sys.argv[1]).open("w") as out:
        for env in ("steamvr", "night_sky", "afterglow"):
            out.write('{"%s","",0,0,0,{}},\n' % env)
        for path in map(Path, sys.argv[2:]):
            if path.stem in HALLS:
                layout = list(seats(path))
                visibility = Visibility(path)
                for tag, eye in layout:
                    bake(out, path.stem, tag, eye, layout, visibility)
