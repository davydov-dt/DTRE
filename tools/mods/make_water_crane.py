"""The model of the example mod sdk/mods/examples/water_crane: a water crane
for steam engines, its arm and its leather sleeve held by bones, with its
clips. openRTS's own, made here; needs nothing but Python.

    python tools/mods/make_water_crane.py sdk/mods/examples/water_crane/models/crane.glb

What the game takes from a glTF's animation (docs/animation.md): the clip's
name, whether it is a loop, its events (`extras`).
"""
import json
import math
import struct
import sys

ARM, SLEEVE, HIGH = 2.6, 1.5, 3.3  # metres
# name, parent, place in the model
BONES = [("column", None, (0, 0, 0)), ("arm", 0, (0, HIGH, 0)), ("sleeve1", 1, (0, HIGH - .10, ARM)), ("sleeve2", 2, (0, HIGH - .10 - SLEEVE / 3, ARM)), ("sleeve3", 3, (0, HIGH - .10 - SLEEVE * 2 / 3, ARM))]
IRON, RED, LEATHER = 0, 1, 2
MATERIALS = [("iron", (.10, .13, .12), .55, .4), ("red", (.42, .05, .03), .5, .2), ("leather", (.16, .09, .05), .8, 0)]


class Mesh:
    def __init__(self):
        self.at, self.normal, self.bones, self.shares, self.index = [], [], [], [], {m: [] for m in range(len(MATERIALS))}

    def turned(self, rings, material, around, held, sides=18):
        """A body turned about an axis: `rings` of (along it, radius), `around`
        gives the axis's point and its two sides, `held` the bones by the way
        along."""
        first = len(self.at)
        for k, (along, radius) in enumerate(rings):
            a, b = rings[max(k - 1, 0)], rings[min(k + 1, len(rings) - 1)]
            slope = math.atan2(a[1] - b[1], b[0] - a[0] + 1e-9)
            o, u, v, w = around(along)
            for i in range(sides + 1):
                t = 2 * math.pi * i / sides
                side = [u[j] * math.cos(t) + v[j] * math.sin(t) for j in range(3)]
                self.at.append(tuple(o[j] + side[j] * radius for j in range(3)))
                self.normal.append(tuple(side[j] * math.cos(slope) + w[j] * math.sin(slope) for j in range(3)))
                bones, shares = held(along)
                self.bones.append(bones)
                self.shares.append(shares)
        for k in range(len(rings) - 1):
            for i in range(sides):
                a = first + k * (sides + 1) + i
                b = a + sides + 1
                self.index[material] += [a, b, a + 1, a + 1, b, b + 1]


def one(bone):
    return lambda along: ((bone, 0, 0, 0), (1.0, 0, 0, 0))


def sleeve(along):
    """Softly from a bone to the next."""
    x = min(max(along / (SLEEVE / 3) - .5, 0), 2)
    k = min(int(x), 1)
    f = x - k
    return (2 + k, 3 + k, 0, 0), (1 - f, f, 0, 0)


def upright(y0, x=0.0, z=0.0, down=False):
    s = -1 if down else 1
    return lambda along: ((x, y0 + along * s, z), (0, 0, s), (1, 0, 0), (0, s, 0))


def lying(y, z0):
    return lambda along: ((0, y, z0 + along), (1, 0, 0), (0, 1, 0), (0, 0, 1))


def made():
    m = Mesh()
    m.turned([(0, .34), (.10, .34), (.16, .24), (.9, .17), (1.0, .20), (1.06, .17), (HIGH - .35, .14), (HIGH - .3, .19), (HIGH - .18, .19)], IRON, upright(0), one(0))
    m.turned([(0, .17), (.05, .19), (.30, .19), (.38, .12), (.44, .05), (.52, .05), (.54, .001)], RED, upright(HIGH - .18), one(1))
    m.turned([(-.7, .001), (-.69, .10), (-.45, .10), (-.44, .045), (.1, .045), (.12, .10), (ARM - .1, .085), (ARM + .06, .085), (ARM + .12, .05), (ARM + .13, .001)], RED, lying(HIGH, 0), one(1))
    m.turned([(0, .10), (.12, .11), (.13, .11)], IRON, upright(HIGH, z=ARM, down=True), one(1))
    rings = [(k * SLEEVE / 24, .092 + .008 * (k % 2) + .012 * k / 24) for k in range(25)]
    m.turned(rings + [(SLEEVE, .085), (SLEEVE - .06, .08)], LEATHER, upright(HIGH - .10, z=ARM, down=True), sleeve)
    return m


def about(axis, degrees):
    s = math.sin(math.radians(degrees) / 2)
    return tuple(a * s for a in axis) + (math.cos(math.radians(degrees) / 2),)


def hangs(t, seconds, by, lag):
    """The sleeve's sway in the wind, the same again after `seconds`."""
    x = 2 * math.pi * t / seconds
    return by * (math.sin(x - lag) + .4 * math.sin(3 * x - lag * 2 + 1))


def clips():
    out = []
    for name, yaw, by in (("aside", 0, 1.2), ("out", 90, 2.0)):
        times = [k * 6 / 36 for k in range(37)]
        out.append((name, times, {1: [about((0, 1, 0), yaw) for _ in times], 2: [about((1, 0, 0), hangs(t, 6, by, 0)) for t in times],
                                  3: [about((1, 0, 0), hangs(t, 6, by * 1.4, .5)) for t in times], 4: [about((1, 0, 0), hangs(t, 6, by * 1.8, 1.0)) for t in times]}, dict(loop=True)))
    times = [k * 3 / 45 for k in range(46)]
    jolt = lambda t, lag, by: by * math.exp(-1.5 * max(t - lag, 0)) * math.sin(6 * max(t - lag, 0)) * (1 - t / 3)
    out.append(("jolt", times, {2: [about((0, 0, 1), jolt(t, 0, 16)) for t in times], 3: [about((0, 0, 1), jolt(t, .08, 14)) for t in times],
                                4: [about((0, 0, 1), jolt(t, .16, 12)) for t in times]}, dict(loop=False, events=[dict(name="clank", time=.05)])))
    return out


def write(path):
    mesh, blob, views, accessors = made(), bytearray(), [], []

    def put(rows, form, component, kind, target=None, limits=False):
        while len(blob) % 4:
            blob.append(0)
        begin = len(blob)
        for row in rows:
            blob.extend(struct.pack("<" + form, *row))
        view = dict(buffer=0, byteOffset=begin, byteLength=len(blob) - begin)
        if target:
            view["target"] = target
        views.append(view)
        entry = dict(bufferView=len(views) - 1, componentType=component, count=len(rows), type=kind)
        if limits:
            entry["min"], entry["max"] = [min(c) for c in zip(*rows)], [max(c) for c in zip(*rows)]
        accessors.append(entry)
        return len(accessors) - 1

    f32 = [[struct.unpack("<f", struct.pack("<f", x))[0] for x in p] for p in mesh.at]
    attributes = dict(POSITION=put(f32, "3f", 5126, "VEC3", 34962, True), NORMAL=put(mesh.normal, "3f", 5126, "VEC3", 34962),
                      JOINTS_0=put(mesh.bones, "4B", 5121, "VEC4", 34962), WEIGHTS_0=put(mesh.shares, "4f", 5126, "VEC4", 34962))
    primitives = [dict(attributes=attributes, indices=put([(i,) for i in index], "H", 5123, "SCALAR", 34963), material=m) for m, index in mesh.index.items()]
    back = put([(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -x, -y, -z, 1) for _, _, (x, y, z) in BONES], "16f", 5126, "MAT4")
    nodes = []
    for k, (name, up, at) in enumerate(BONES):
        beside = [a - b for a, b in zip(at, BONES[up][2])] if up is not None else at
        node = dict(name=name, translation=[round(x, 5) for x in beside])
        children = [i for i, b in enumerate(BONES) if b[1] == k]
        if children:
            node["children"] = children
        nodes.append(node)
    nodes.append(dict(name="crane", mesh=0, skin=0))
    animations = []
    for name, times, turns, said in clips():
        at = put([(t,) for t in times], "f", 5126, "SCALAR", None, True)
        samplers, channels = [], []
        for bone, keys in turns.items():
            samplers.append(dict(input=at, output=put(keys, "4f", 5126, "VEC4"), interpolation="LINEAR"))
            channels.append(dict(sampler=len(samplers) - 1, target=dict(node=bone, path="rotation")))
        animations.append(dict(name=name, samplers=samplers, channels=channels, extras=said))
    while len(blob) % 4:
        blob.append(0)
    document = dict(asset=dict(version="2.0", generator="openRTS tools/mods/make_water_crane.py"), scene=0, scenes=[dict(nodes=[0, len(BONES)])], nodes=nodes,
                    meshes=[dict(name="crane", primitives=primitives)], skins=[dict(joints=list(range(len(BONES))), inverseBindMatrices=back, skeleton=0)],
                    materials=[dict(name=n, pbrMetallicRoughness=dict(baseColorFactor=[*c, 1], roughnessFactor=r, metallicFactor=k)) for n, c, r, k in MATERIALS],
                    animations=animations, accessors=accessors, bufferViews=views, buffers=[dict(byteLength=len(blob))])
    text = json.dumps(document, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    with open(path, "wb") as f:
        f.write(struct.pack("<4sII", b"glTF", 2, 12 + 8 + len(text) + 8 + len(blob)))
        f.write(struct.pack("<I4s", len(text), b"JSON") + text)
        f.write(struct.pack("<I4s", len(blob), b"BIN\0") + blob)
    print(f"{path}: {len(mesh.at)} vertices, {sum(len(i) for i in mesh.index.values()) // 3} triangles, {(28 + len(text) + len(blob)) / 1024:.0f} KB")


if __name__ == "__main__":
    write(sys.argv[1])
