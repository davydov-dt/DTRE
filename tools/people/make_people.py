"""Makes the figures of packs/people: the driver and the people of the platforms.

    python tools/people/make_people.py [--only NAME] [--jobs N] [--out DIR]

Everything is worked out here from formulas: the bodies and the clothes are
solids (sculpt.py, wardrobe.py), what they are painted with too (paint.py);
nothing is taken from anywhere. The solids are made triangles (mesh.py), three
levels of them, each with a picture of its own.

Wanted: numpy, scikit-image, Pillow, fast-simplification, xatlas
(python -m pip install them; the game does not need any of this).

A figure's file, NAME.figure (all numbers little-endian; a name is u8 its
length, then its letters):

    "ORFG", u32 version (2)
    f32 x 3   where the eyes are, metres, the origin on the ground between the feet, z forward
    name      the graph that plays its clips (<graph>.animgraph.json5 beside it)
    u32       sets of colours, then u8 x 3 x 16 (sRGB) by set
    u32       bones, and by bone, the parents first:
      name, i32 the parent (-1 none)
      f32 x 3   its place beside the parent, f32 x 4 its turn (x y z w), as the figure was made
    u32       levels, and by level, the finest first:
      u32 x 3   the picture's side, corners, triangles
      u16 x 2   by corner: the texture's place, 65535 = 1
      i16 x 3   by corner: the place, 1 = 1/8192 m
      i8 x 3    by corner: the normal, 127 = 1
      u8 x 4    by corner: the bones it goes with
      u8 x 4    by corner: how much with each, 255 together
      u16 x 3   by triangle: its corners, counter-clockwise from outside
      u32       the picture's length, then a PNG: red the paints (the low four
                bits one, the high four another), green the other's share
                (255 = 1), blue the tone (128 = 1)
    u32       clips, and by clip:
      name, f32 seconds, f32 the way one turn of a gait covers (0: none),
      u32 whether its end is its beginning, u32 keys (evenly spaced, the last at the end)
      u32       events, and by event: f32 seconds, name
      u8 x 2    by bone: whether it turns, whether it moves: 0 as it was made,
                1 one key for all the clip, 2 every key
      i16 x 4   by turning bone, by key: x y z w, 32767 = 1
      i16 x 3   by moving bone, by key: metres, 1 = 1/8192

The graphs of packs/people are written by hand (docs/graphs.md).
"""
import argparse
import io
import json
import os
import struct
import sys
import time
from concurrent.futures import ProcessPoolExecutor

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import mesh  # noqa: E402
import moves  # noqa: E402
import people  # noqa: E402
import wardrobe  # noqa: E402
from sculpt import Volume  # noqa: E402

LEVELS = ((5000, 512), (1400, 256), (340, 128))  # triangles, the picture's side
VERSION = 2


def png(level):
    from PIL import Image
    share = np.round(level.share * 255 / 15) * 15
    tone = np.clip(np.round(level.tone * 128 / 4) * 4, 0, 255)
    rgb = np.stack([level.paint, share, tone], -1).astype(np.uint8)
    out = io.BytesIO()
    Image.fromarray(rgb).save(out, "PNG", optimize=True)
    return out.getvalue()


def text(s):
    return struct.pack("<B", len(s.encode())) + s.encode()


def skeleton(pose):
    rig = moves.Rig(pose)
    out = [struct.pack("<I", len(rig.names))]
    for n in rig.names:
        up = rig.names.index(rig.parent[n]) if rig.parent[n] else -1
        out.append(text(n) + struct.pack("<i3f4f", up, *rig.move[n], *moves.quaternion(rig.turn[n])))
    return b"".join(out)


def shares(w):
    """By corner: four bones and their shares, 255 together."""
    order = np.argsort(-w, 1, kind="stable")[:, :4]
    part = np.take_along_axis(w, order, 1)
    whole = np.floor(part * 255 + .5).astype(int)
    whole[:, 0] += 255 - whole.sum(1)
    order[whole == 0] = 0
    return order.astype("u1").tobytes() + whole.astype("u1").tobytes()


def clip(c, pose):
    made = moves.Rig(pose)
    names = made.names
    turns = {n: np.array([moves.quaternion(r.turn[n]) for r in c.rigs]) for n in names}
    places = {n: np.array([r.move[n] for r in c.rigs]) for n in names}
    out = [text(c.name), struct.pack("<ffIII", c.seconds, c.stride, int(c.loop), len(c.rigs), len(c.events))]
    for at, name in c.events:
        out.append(struct.pack("<f", at) + text(name))
    how = []
    for n in names:
        rest = moves.quaternion(made.turn[n])
        q = turns[n] * np.sign(turns[n] @ rest + 1e-12)[:, None]
        turns[n] = q
        still = np.abs(q - q[0]).max() < 1e-4
        turning = 0 if still and np.abs(q[0] - rest).max() < 1e-4 else 1 if still else 2
        still = np.abs(places[n] - places[n][0]).max() < 1e-4
        moving = 0 if still and np.abs(places[n][0] - made.move[n]).max() < 1e-4 else 1 if still else 2
        how.append((turning, moving))
    out.append(bytes(x for h in how for x in h))
    for n, (turning, _) in zip(names, how):
        if turning:
            out.append(np.round(turns[n][: 1 if turning == 1 else None] * 32767).astype("<i2").tobytes())
    for n, (_, moving) in zip(names, how):
        if moving:
            out.append(np.round(places[n][: 1 if moving == 1 else None] * 8192).astype("<i2").tobytes())
    return b"".join(out)


def make(name):
    started = time.time()
    person = next(p for p in people.everyone() if p.name == name)
    figure = person.figure()
    volume = Volume(figure, (-.55, -.02, -.55), (.55, 1.92, .72), .005)
    v, f = mesh.surface(figure, volume)
    eye = person.pose.to_pose("head", (0, 1.6635, .085))
    out = [b"ORFG", struct.pack("<I3f", VERSION, *eye), text(person.graph), struct.pack("<I", len(person.paints))]
    for paints in person.paints:
        out.append(bytes(c for name_ in wardrobe.PAINTS for c in people.rgb(paints[name_])))
    out.append(skeleton(person.pose))
    out.append(struct.pack("<I", len(LEVELS)))
    counts = []
    others = [person.figure(pose) for pose in person.poses]
    for triangles, size in LEVELS:
        level = mesh.level(figure, person.spec, volume, v, f, triangles, size, others)
        picture = png(level)
        counts.append((len(level.uv), len(level.f), len(picture)))
        out.append(struct.pack("<3I", size, len(level.uv), len(level.f)))
        out.append(np.clip(np.round(level.uv * 65535), 0, 65535).astype("<u2").tobytes())
        out.append(np.round(level.places * 8192).astype("<i2").tobytes())
        out.append(np.round(np.clip(level.normals, -1, 1) * 127).astype("i1").tobytes())
        out.append(shares(level.weights))
        out.append(level.f.astype("<u2").tobytes())
        out.append(struct.pack("<I", len(picture)) + picture)
    out.append(struct.pack("<I", len(person.clips)))
    moving = b"".join(clip(c, person.pose) for c in person.clips)
    out.append(moving)
    return name, b"".join(out), counts, len(moving), time.time() - started


def listing():
    rows = []
    for p in people.crowd():
        rows.append({"figure": p.name, "seasons": list(p.seasons), "colours": len(p.paints)})
    lines = ["// Who stands on the platforms, and in which seasons. Made by tools/people/make_people.py.", "{", '  "version": 1,', '  "platform": [']
    lines += ["    " + json.dumps(r) + ("," if r is not rows[-1] else "") for r in rows]
    return "\n".join(lines + ["  ]", "}", ""])


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    a = argparse.ArgumentParser()
    a.add_argument("--only")
    a.add_argument("--jobs", type=int, default=max(1, min(6, (os.cpu_count() or 2) // 2)))
    a.add_argument("--out", default=os.path.join(here, "..", "..", "packs", "people"))
    a = a.parse_args()
    os.makedirs(a.out, exist_ok=True)
    names = [p.name for p in people.everyone() if not a.only or a.only in p.name]
    total = 0
    with ProcessPoolExecutor(a.jobs) as pool:
        for name, data, counts, moving, seconds in pool.map(make, names):
            with open(os.path.join(a.out, name + ".figure"), "wb") as file:
                file.write(data)
            total += len(data)
            print(f"{name}: {len(data) / 1e6:.2f} MB, corners/triangles/picture {counts}, clips {moving / 1e3:.0f} KB, {seconds:.0f} s", flush=True)
    with open(os.path.join(a.out, "people.json5"), "w", encoding="utf-8", newline="\n") as file:
        file.write(listing())
    print(f"{len(names)} figures, {total / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
