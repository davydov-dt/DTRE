"""Who there is: the driver and the people of the platforms, summer and winter."""
import numpy as np

import moves
import wardrobe as W
from sculpt import Capsule, Ellipsoid, F, Figure, Part, Pose, noise, reach


def rgb(h):
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


# --- the poses --------------------------------------------------------------
def both(name, x, y=0, z=0):
    """The same on both sides, a mirror's image."""
    return {name + "_l": (x, y, z), name + "_r": (x, -y, -z)}


def hanging(l=(4, 0, -4), r=(-3, 0, 5), elbow=(-14, -12)):
    """The arms down, a little bent, the palms to the thighs."""
    return {"arm_l": l, "arm_r": r, "fore_l": (elbow[0], 0, 2), "fore_r": (elbow[1], 0, -2)}


def easy(side=1, nod=0, look=6):
    """The weight on one leg, the other knee let go."""
    s = side
    t = {"pelvis": (0, 0, 3.0 * s), "chest": (-1, 2 * s, -4.5 * s), "neck": (4 + nod * .5, 0, 1.0 * s), "head": (-1 + nod * .5, look * s, 1.5 * s)}
    here, free = ("l", "r") if s > 0 else ("r", "l")
    k = 1 if free == "r" else -1
    t.update({"thigh_" + here: (0, 0, -5.0 * s), "shin_" + here: (0, 0, 1.0 * s), "foot_" + here: (0, 0, 1.5 * s)})
    t.update({"thigh_" + free: (-9, 10 * k, 1.5 * k - 3.0 * s), "shin_" + free: (15, 0, 0), "foot_" + free: (-6, 0, 0)})
    return t


def even(wide=2.5, nod=0, look=-5):
    t = {"chest": (-2, 0, 0), "neck": (4 + nod * .5, 0, 0), "head": (-1 + nod * .5, look, 0)}
    t.update(both("thigh", -1, -4, -wide))
    t.update(both("shin", 2, 0, wide * .4))
    t.update(both("foot", -1, 0, wide * .6))
    return t


def close(nod=0, look=8):
    """The feet together, one a little ahead."""
    t = {"pelvis": (0, 4, 1.5), "chest": (-1, -3, -2.5), "neck": (5 + nod * .5, 0, .5), "head": (-1 + nod * .5, look, 0)}
    t.update({"thigh_l": (1, -3, .5), "thigh_r": (-7, 6, 0), "shin_l": (0, 0, 0), "shin_r": (10, 0, 0), "foot_l": (-1, 0, 0), "foot_r": (-3, 0, 0)})
    return t


def grounded(pose, bones):
    """Down or up so that the lower sole is on the ground."""
    low = min(pose.to_pose("foot_" + side, (x * s, 0, z))[1] for side, s in W.SIDES for x in (.05, .13) for z in (-.08, .2))
    return Pose(pose.turns, pose.move - [0, low, 0], bones)


class Person:
    def __init__(self, name, build, parts, turns, folds, spec, paints, seasons=(), move=(0, 0, 0)):
        self.name, self.build, self.parts, self.folds, self.spec, self.paints, self.seasons = name, build, parts, folds, spec, paints, seasons
        self.pose = grounded(Pose(turns, move, build.bones), build.bones)
        self.poses = []  # those the bones' shares are fitted to besides (moves.fitted)
        self.clips = []
        self.graph = "person"  # the graph that plays them: <graph>.animgraph.json5

    def figure(self, pose=None):
        return Figure(self.parts, pose or self.pose, self.folds)


# --- the driver -------------------------------------------------------------
SKIN = dict(skin="d9a688", hair="4a3a2c", eye="f3f1ec", iris="5a4a38", lips="b9786a", sole="0e0e0f", dark="16161a", metal="b8b8b4", stripe="d6dbde", vest="ff6a13", shirt="f2f2ee", bag="333333", hat="232a3c",
            shoes="17171a", top="8fb0d4", trousers="272d3d")


def driver(winter=False, how="stand"):
    b = W.Build(girth=1.02)
    paints = dict(SKIN)
    if winter:
        paints.update(top="2b3550", hat="1c212e")
        parts = W.head(b) + W.hair_short(b, hat=True) + W.hat_ushanka(b)
        parts += W.top(b, hem=.76, out=.022, arm=.010, collar=.060)
        parts += W.vest(b, .034)
        spec = dict(woman=False, beard="stubble", top_look="jacket", hem=.76)
    else:
        parts = W.head(b) + W.hair_short(b, hat=True) + W.cap_visor(b)
        parts += W.top(b, hem=.86, out=.0, collar=.018, loose=0)
        parts += W.vest(b, .013)
        spec = dict(woman=False, beard="stubble", top_look="shirt", hem=.86, crease=True)
    curl = (16, 18)
    # On foot: one mesh for every pose, made standing evenly with the arms
    # held out: a sleeve that touches the side would be sewn to it.
    turns, move = {**even(1.5), **hanging((0, 0, -27), (0, 0, 27), (-6, -6))}, (0, 0, 0)
    if how == "sit":
        move = (0, -.43, 0)
        turns = {"pelvis": (-6, 0, 0), "chest": (5, 0, 0), "neck": (5, 0, 0), "head": (-2, 0, 0), "thigh_l": (-79, -7, -2), "thigh_r": (-81, 9, 2), "shin_l": (74, 0, 0), "shin_r": (66, 0, 0), "foot_l": (9, 0, 0),
                 "foot_r": (14, 0, 0)}
        out = .03 if winter else 0
        turns = reach(turns, b.bones, "l", (-.215 - out, .765, .335), (-.55, -1, -.25), 0, (-24, 0, 0), move)
        turns = reach(turns, b.bones, "r", (.225 + out, .775, .360), (.55, -1, -.25), 0, (-20, 0, 0), move)
        curl = (34, 44)
    parts += W.trousers(b, under=.88) + W.shoes(b, "winter" if winter else "shoe") + W.hands(b, curl)
    folds = {"top": W.together(W.sleeves(b, .0050 if winter else .0045), W.cloth(.003)), "trousers": W.together(W.legs_folds(b, .0042), W.cloth(.0028, .06, 4)), "hair": W.strands(), "vest": W.cloth(.0035, .075, 2.4, 5)}
    if winter:
        folds["hat"] = fur
    d = Person("driver" + ("_sit" if how == "sit" else "") + ("_winter" if winter else ""), b, parts, turns, folds, spec, [paints], move=move)
    if how == "sit":
        d.pose = Pose(turns, move, b.bones)
        d.graph, d.clips = "driver_sit", moves.sitting(d.pose)
        return d
    stands = grounded(Pose({**easy(1), **hanging()}, (0, 0, 0), b.bones), b.bones)
    going, way = moves.planted(walk(b, 24), .58)
    slow, near = moves.planted(walk(b, 24, .55), .60)
    fast, far = moves.planted(run(b, 20), .28)
    d.graph = "driver"
    d.poses = [stands] + [moves.pose_of(r, b.bones) for r in going[::3] + fast[::4]]
    d.clips = moves.standing(stands, 11) + [moves.steps("stroll", slow, near, .8, (.06, .56)), moves.steps("walk", going, way, 1.6, (.06, .56)), moves.steps("run", fast, far, 5.0, (.04, .54))]
    return d


def fur(p, rest, fig):
    q = rest["head"]
    return .0035 * noise(q * F(75), 6) + .0025 * noise(q * F(160), 7)


# A man's walk by share of the step's cycle, from his heel's strike: the turns
# of the hip, the knee and the ankle in degrees, the curves any textbook of
# gait has.
HIP = [30, 28, 22, 14, 6, -2, -8, -11, -8, 2, 14, 24, 31, 33, 32, 30]
KNEE = [4, 13, 17, 13, 8, 5, 5, 8, 17, 36, 55, 61, 50, 28, 8, 4]
LEAN = 9  # of the pelvis in those curves: the thigh from the vertical is so much less
FOOT = [0, -7, -2, 3, 6, 8, 10, 9, 0, -14, -6, 2, 5, 5, 3, 0]


# And his run, from the foot's strike: it is off the ground from RUN_OFF on,
# both of them for a while.
RUN_HIP = [36, 21, 1, -15, -17, -5, 18, 40, 49, 45, 36]
RUN_KNEE = [22, 41, 35, 22, 34, 78, 102, 94, 62, 28, 22]
RUN_FOOT = [4, 8, -6, -24, -22, -12, -4, 2, 4, 5, 4]
RUN_OFF, RUN_LEAN = .29, 9


def swing(table, t):
    """The cycle's curve at `t` (0..1), smooth and closed."""
    n = len(table) - 1  # the last is the first again
    t = (t % 1) * n
    i, f = int(t), t - int(t)
    p = [table[(i + k) % n] for k in (-1, 0, 1, 2)]
    return .5 * (2 * p[1] + (p[2] - p[0]) * f + (2 * p[0] - 5 * p[1] + 4 * p[2] - p[3]) * f * f + (3 * p[1] - p[0] - 3 * p[2] + p[3]) * f ** 3)


def ease(x):
    x = min(max(x, 0), 1)
    return x * x * (3 - 2 * x)


def walk(b, count, size=1.0):
    """A cycle of steps, `size` of the ordinary ones, in the air as yet: the
    feet are put on the ground by moves.planted()."""
    frames = []
    bend = .4 + .6 * size
    for k in range(count):
        t = k / count
        turns = {}
        for side, s, at in (("l", -1, t), ("r", 1, t + .5)):
            hip, knee, foot = swing(HIP, at) * size, swing(KNEE, at) * bend, swing(FOOT, at) * bend
            turns["thigh_" + side] = (LEAN - hip, 4 * s, 0)
            turns["shin_" + side] = (knee * .95, 0, 0)
            # The sole is flat on the ground while the body goes over it.
            flat = ease((at % 1) / .10) * (1 - ease(((at % 1) - .30) / .16))
            turns["foot_" + side] = (-foot * .8 * (1 - flat) - (LEAN - hip + knee * .95 + 2) * flat, 0, 0)
            a = np.cos(2 * np.pi * (at - .04))  # the arm against the leg
            turns["arm_" + side] = (4 + 19 * a * size, 0, 5.5 * s)
            turns["fore_" + side] = (-19 + 10 * a * size, 0, -4 * s)
        sway = np.cos(2 * np.pi * t) * size
        turns["pelvis"] = (2, 5 * sway, 2.2 * np.sin(2 * np.pi * t))
        turns["chest"] = (1.5, -9 * sway, -2.6 * np.sin(2 * np.pi * t))
        turns["neck"] = (2, 2 * sway, .4 * np.sin(2 * np.pi * t))
        turns["head"] = (-1, 2 * sway, 0)
        frames.append(grounded(Pose(turns, (0, 0, 0), b.bones), b.bones))
    return frames


def run(b, count):
    """As walk(): at a run, the body let fly between the feet."""
    frames = []
    for k in range(count):
        t = k / count
        turns = {}
        for side, s, at in (("l", -1, t), ("r", 1, t + .5)):
            hip, knee, foot = swing(RUN_HIP, at), swing(RUN_KNEE, at), swing(RUN_FOOT, at)
            turns["thigh_" + side] = (RUN_LEAN * .6 - hip, 3 * s, 0)
            turns["shin_" + side] = (knee, 0, 0)
            flat = ease((at % 1) / .05) * (1 - ease(((at % 1) - .15) / .10))
            turns["foot_" + side] = (-foot * (1 - flat) - (RUN_LEAN * .6 - hip + knee + 3) * flat, 0, 0)
            a = np.cos(2 * np.pi * (at - .02))
            turns["arm_" + side] = (8 + 33 * a, -14 * s, 9 * s)
            turns["fore_" + side] = (-82 + 14 * a, 0, -9 * s)
        sway = np.cos(2 * np.pi * t)
        turns["pelvis"] = (4, 8 * sway, 1.6 * np.sin(2 * np.pi * t))
        turns["chest"] = (RUN_LEAN - 2, -15 * sway, -2 * np.sin(2 * np.pi * t))
        turns["neck"] = (-3, 4 * sway, 0)
        turns["head"] = (-5, 3 * sway, 0)
        pose = grounded(Pose(turns, (0, 0, 0), b.bones), b.bones)
        # Off the ground after either foot's push until the other's strike.
        off = ((t % .5) - RUN_OFF) / (.5 - RUN_OFF)
        up = .055 * np.sin(np.pi * off) if off > 0 else 0.0
        frames.append(Pose(turns, pose.move + [0, up, 0], b.bones))
    return frames


# --- the people of the platforms ----------------------------------------------
class Pocket:
    """A hand in the trousers' or the jacket's pocket: the cloth over it."""

    def __init__(self, at):
        self.s = Ellipsoid(at, (.026, .056, .034))

    def __call__(self, p):
        return self.s(p)


def pockets(turns, b, sides=("l", "r"), at=(.150, .985, .055), garment="top", out=0.0):
    parts = []
    for side in sides:
        s = -1 if side == "l" else 1
        turns = reach(turns, b.bones, side, ((at[0] + out) * s, at[1], at[2]), (.75 * s, -.2, -1), 0, (0, 0, 0))
        parts.append(Part(garment, "pelvis", Pocket(((at[0] - .022 + out) * s, at[1] - .075, at[2] + .020 + out * .5)), .05))
    return turns, parts


def look_at_phone(turns, b, side="r", out=0.0):
    s = -1 if side == "l" else 1
    return reach(turns, b.bones, side, ((.070 + out) * s, 1.275, .240 + out), (.35 * s, -1, -.25), 74, (0, 0, 24 * s))


FOLDS = lambda b, sleeve=.0045, leg=.0045, body=.0035: {"top": W.together(W.sleeves(b, sleeve), W.cloth(body)), "trousers": W.together(W.legs_folds(b, leg), W.cloth(.0028, .06, 4)), "hair": W.strands()}
C = lambda **k: {**SKIN, **k}


def crowd():
    out = []
    add = out.append
    warm, cold, mild = ("summer",), ("winter",), ("spring", "autumn")

    # --- summer
    b = W.Build()
    t, more = pockets({**easy(-1), **hanging()}, b)
    parts = W.head(b) + W.hair_short(b) + W.top(b, hem=.84, sleeve="short", open_neck=.012, out=.004) + W.arms(b) + W.trousers(b, .008, under=.86) + W.shoes(b, "sneaker") + W.hands(b, show=(False, False)) + more
    add(Person("man_checked", b, parts, t, FOLDS(b), dict(woman=False, beard="stubble", top_look="check", hem=.84, jeans=True), [
        C(top="a8413c", trousers="3d5275", shoes="d8d8d4", sole="efefea", hair="2e2620"), C(top="5d7fa8", trousers="2f3a4e", shoes="4a4a4c", sole="d8d8d0", hair="6b5136"),
        C(top="6d8a5c", trousers="6a6455", shoes="7a5a3c", sole="2a2018", hair="3b2f27", skin="c99474")], warm))

    b = W.Build(girth=.94)
    t = look_at_phone({**easy(1, nod=26, look=-4), **hanging()}, b, "r")
    parts = W.head(b) + W.hair_short(b) + W.top(b, hem=.83, sleeve="short", open_neck=.004, out=.006) + W.arms(b) + W.trousers(b, .014, under=.85) + W.shoes(b, "sneaker") + W.hands(b, (14, 48)) + W.phone(b, "r") + W.backpack(b, .004)
    add(Person("man_phone", b, parts, t, FOLDS(b, body=.0045), dict(woman=False, top_look="print", hem=.83, jeans=True, bag="pack"), [
        C(top="e9e7e1", shirt="2b3a55", trousers="2c3442", shoes="d9d9d6", sole="f0f0ea", bag="35383d", hair="5a4030"), C(top="2d2f34", shirt="c7c2b4", trousers="55677f", shoes="2b2b2d", sole="dcdcd4", bag="5b2f2c", hair="221c18"),
        C(top="c9a44a", shirt="7a4a2a", trousers="3b3f45", shoes="b23a32", sole="f0f0ea", bag="2f4a3c", hair="8a6a42")], warm))

    b = W.Build(girth=1.06, belly=.050)
    t = {**even(3.5, look=9), **hanging((6, 0, -7), (2, 0, 7), (-18, -5))}
    parts = W.head(b) + W.hair_short(b, hat=True) + W.cap_flat(b) + W.top(b, hem=.80, out=.012, arm=.004, collar=.024) + W.trousers(b, under=.82) + W.shoes(b) + W.hands(b, (20, 74)) + W.bag_hand(b, "r", "case")
    add(Person("man_old", b, parts, t, FOLDS(b, .0055), dict(woman=False, beard="stubble", top_look="jacket", hem=.80, lining=.98, bag="case"), [
        C(top="8a8168", shirt="c9d2d6", trousers="4b4a45", hat="6a6250", bag="5a4636", hair="b9b4ab"), C(top="5a6670", shirt="d8cfbc", trousers="33363c", hat="3c4046", bag="2e4a63", hair="9a958c"),
        C(top="6e4f3a", shirt="b7b9a6", trousers="3a3c36", hat="4a3a2c", bag="3a3a3c", hair="cfcac0", skin="cf9a7c")], warm + mild))

    b = W.Build(girth=1.0, belly=.012)
    t = {**easy(1, look=-8), **hanging((3, 0, -4), (0, 0, 6), (-12, -5))}
    parts = W.head(b) + W.hair_short(b) + W.top(b, hem=.97, collar=.020) + W.trousers(b, belt=True) + W.shoes(b) + W.hands(b, (18, 72)) + W.bag_hand(b, "r", "hand")
    add(Person("man_office", b, parts, t, FOLDS(b, .005), dict(woman=False, top_look="shirt", hem=.97, crease=True, belt=True, bag="hand"), [
        C(top="e8ebee", trousers="2e3138", bag="4a2f20", hair="33291f"), C(top="b9cbe0", trousers="3b4252", bag="1f2023", hair="57442f"), C(top="d9cdd6", trousers="55504a", bag="5b4632", hair="1f1a17", skin="c48e6e")], warm))

    b = W.Build(woman=True)
    t = {**close(look=10), **hanging((2, 0, -5), (2, 0, 6), (-22, -14))}
    t = reach(t, b.bones, "l", (-.185, 1.02, .115), (-.6, -.3, -1), 20)
    parts = W.head(b) + W.hair_long(b) + W.top(b, hem=1.0, sleeve="short", open_neck=.030) + W.arms(b) + W.skirt(b, .52) + W.legs(b) + W.shoes(b) + W.hands(b, (52, 14)) + W.bag_shoulder(b, "l", .012)
    f = FOLDS(b)
    f["trousers"] = W.pleats(.010, .055, 8, 5)
    add(Person("woman_skirt", b, parts, t, f, dict(woman=True, top_look="plain", hem=1.0, legs="skirt", bag="shoulder"), [
        C(top="f0ede6", trousers="3f5f86", shoes="c9a27c", sole="8a6a4c", bag="7a4a32", hair="6b4527", lips="b4564e", iris="4a6a5a"), C(top="c8515a", trousers="2b2d33", shoes="2a2a2c", bag="1d1d20", hair="2a1d18", lips="b1443f"),
        C(top="8fb8a0", trousers="d9cfb6", shoes="e6e0d4", sole="b0a890", bag="c2a06a", hair="b98f55", lips="b86a60", iris="5b7a8c")], warm))

    b = W.Build(woman=True, girth=.98)
    t = look_at_phone({**easy(-1, nod=22, look=5), **hanging((5, 0, -6), (3, 0, 6))}, b, "l")
    parts = W.head(b) + W.hair_long(b, tail=True) + W.top(b, hem=.90, sleeve="short", open_neck=.012, out=.003) + W.arms(b) + W.trousers(b, .016, under=.92) + W.shoes(b, "sneaker") + W.hands(b, (46, 14)) + W.phone(b, "l") + W.bag_shoulder(b, "r", .006)
    add(Person("woman_jeans", b, parts, t, FOLDS(b), dict(woman=True, top_look="stripes", hem=.90, jeans=True, bag="shoulder"), [
        C(top="f1eee8", shirt="33425e", trousers="47628a", shoes="f0efe9", sole="f4f4ee", bag="8a5a3a", hair="8a5e34", lips="b4645a", iris="4a5f73"), C(top="d98aa0", shirt="f3e9e4", trousers="2e3542", shoes="d7d7d4", sole="f0f0ea", bag="2a2b30", hair="2f211b", lips="b55a58"),
        C(top="e6d36a", shirt="f5f2e6", trousers="7f95ad", shoes="efece4", sole="f0f0ea", bag="4c6a5a", hair="c49a5e", lips="b76a62", iris="58788a")], warm))

    b = W.Build(woman=True, girth=1.14, belly=.035)
    t = {**even(3, look=-10), **hanging((4, 0, -8), (0, 0, 8), (-10, -5))}
    parts = W.head(b) + W.hair_bun(b) + W.top(b, hem=.82, out=.010, arm=.003, collar=.012) + W.skirt(b, .40, 1.05, under=.84) + W.legs(b) + W.shoes(b) + W.hands(b, (22, 74)) + W.bag_hand(b, "r", "case")
    f = FOLDS(b, .0055)
    f["trousers"] = W.pleats(.010, .06, 9, 6)
    add(Person("woman_older", b, parts, t, f, dict(woman=True, top_look="coat", hem=.82, legs="skirt", bag="case"), [
        C(top="7a5a78", trousers="3a3a44", shoes="33302e", bag="8b2f33", hair="a59d94", lips="a86a62"), C(top="4f7a78", trousers="5b5348", shoes="4a3a30", bag="3a4f6b", hair="c9c3ba", lips="a8645c"), C(top="b05c4a", trousers="35322f", shoes="2b2826", bag="6b6a4a", hair="8a6a50", lips="ab5f56")],
        warm + mild))

    b = W.Build(woman=True, girth=1.03)
    t, more = pockets({**easy(1, look=-7), **hanging()}, b, at=(.105, 1.005, .135), garment="top", out=.010)
    parts = W.head(b) + W.hair_long(b, tail=True) + W.top(b, hem=.84, out=.016, arm=.006, collar=.034) + W.trousers(b, .016, under=.86) + W.shoes(b, "sneaker") + W.hands(b, show=(False, False)) + more + W.backpack(b, .014)
    add(Person("woman_hoodie", b, parts, t, FOLDS(b, .0065, body=.0055), dict(woman=True, top_look="hood", hem=.84, jeans=True, bag="pack"), [
        C(top="8d99a6", trousers="2f3b52", shoes="e8e6e0", sole="f0f0ea", bag="6a3f58", hair="59402b", lips="b56a60"), C(top="b98a94", trousers="3a3c42", shoes="333336", sole="e6e6de", bag="2f5a6a", hair="201815", lips="b25c58"),
        C(top="4d6a58", trousers="6f86a0", shoes="d8d4c8", sole="f0f0ea", bag="38383c", hair="a87c46", lips="b76c62", iris="5a7a88")], ("summer", "spring", "autumn")))

    # --- spring and autumn
    b = W.Build(girth=1.0)
    t, more = pockets({**easy(1, look=8), **hanging()}, b, at=(.140, 1.000, .095), garment="top", out=.012)
    parts = W.head(b) + W.hair_short(b) + W.top(b, hem=.80, out=.016, arm=.006, collar=.040) + W.trousers(b, .008, under=.82) + W.shoes(b, "sneaker") + W.hands(b, show=(False, False)) + more
    add(Person("man_jacket", b, parts, t, FOLDS(b, .0065), dict(woman=False, beard="full", top_look="jacket", hem=.80, jeans=True), [
        C(top="3a3f3a", trousers="3f5474", shoes="6a4a32", sole="2a2018", hair="3a2a20"), C(top="7a2f2c", trousers="2c2f36", shoes="d0d0cc", sole="f0f0ea", hair="1d1815"), C(top="31486b", trousers="6b6656", shoes="33312e", sole="d8d8d0", hair="7a5a38")], mild))

    b = W.Build(woman=True, girth=1.0)
    t = {**close(look=-9), **hanging((3, 0, -5), (0, 0, 6), (-16, -5))}
    parts = W.head(b) + W.hair_long(b) + W.top(b, hem=.60, out=.014, arm=.005, collar=.030) + W.legs(b, "trousers", .004) + W.shoes(b, "boot") + W.hands(b, (16, 72)) + W.bag_hand(b, "r", "hand") + W.scarf(b, "scarf")
    f = FOLDS(b, .0055, body=.005)
    f["scarf"] = W.cloth(.006, .03, 1.5, 8)
    add(Person("woman_coat", b, parts, t, f, dict(woman=True, top_look="coat", hem=.60, legs="stockings", bag="hand"), [
        C(top="b08a5e", trousers="2a2a2e", shoes="2a211c", bag="7a2f34", hair="4a3020", lips="ac4c48"), C(top="4a5568", trousers="26262a", shoes="1f1f22", bag="b0854e", hair="a47a48", lips="b0605a", iris="58788a"), C(top="8a2f3a", trousers="2b2b30", shoes="2b2422", bag="33343a", hair="241a16", lips="a9443f")],
        mild))

    # --- winter
    b = W.Build(girth=1.02)
    t, more = pockets({**easy(-1, look=6), **hanging()}, b, at=(.155, 1.005, .115), garment="top", out=.030)
    parts = W.head(b) + W.hair_short(b, hat=True) + W.hat_knit(b) + W.top(b, hem=.78, out=.034, arm=.016, collar=.060) + W.trousers(b, under=.80) + W.shoes(b, "winter") + W.hands(b, show=(False, False)) + more
    f = FOLDS(b)
    f["top"] = W.quilt(.011, .078)
    f["hat"] = W.knit()
    add(Person("man_down", b, parts, t, f, dict(woman=False, beard="stubble", top_look="down", hem=.78, jeans=True), [
        C(top="22262d", trousers="33415a", shoes="3a2c22", hat="4a4d52", hair="2e2620"), C(top="3d5a4a", trousers="2e3034", shoes="232326", hat="1e2024", hair="5a4430"), C(top="8a3b2c", trousers="3b3f48", shoes="4a3a2c", hat="2b2f3a", hair="3b2f27")], cold))

    b = W.Build(girth=1.03, belly=.015)
    t = {**even(2.5, look=8), **hanging((4, 0, -7), (0, 0, 7), (-14, -5))}
    parts = W.head(b) + W.hair_short(b, hat=True) + W.cap_flat(b) + W.top(b, hem=.56, out=.022, arm=.010, collar=.034) + W.scarf(b, "scarf") + W.trousers(b) + W.shoes(b, "winter") + W.hands(b, (18, 72), garment="gloves", fat=1.10) + W.bag_hand(b, "r", "hand")
    f = FOLDS(b, .006, body=.005)
    f["scarf"] = W.cloth(.006, .03, 1.5, 8)
    add(Person("man_coat", b, parts, t, f, dict(woman=False, beard="full", top_look="coat", hem=.56, crease=True, bag="hand"), [
        C(top="3a3b40", trousers="26282d", shoes="1c1c1e", hat="2c2d31", bag="7a3a34", hair="8f8a82"), C(top="5b4a3a", trousers="33302c", shoes="2a201a", hat="45382c", bag="5a6a4a", hair="3a2d22"), C(top="2c3648", trousers="2a2b30", shoes="1c1c1e", hat="22252c", bag="a08a5a", hair="54412e")], cold))

    b = W.Build(girth=1.08, belly=.03)
    t = {**easy(1, look=-6), **hanging((5, 0, -8), (0, 0, 8), (-20, -5))}
    parts = W.head(b) + W.hair_short(b, hat=True) + W.hat_ushanka(b) + W.top(b, hem=.74, out=.030, arm=.014, collar=.056) + W.trousers(b, under=.76) + W.shoes(b, "winter") + W.hands(b, (22, 72), garment="gloves", fat=1.12) + W.bag_hand(b, "r", "case")
    f = FOLDS(b, .0065, body=.006)
    f["hat"] = fur
    add(Person("man_ushanka", b, parts, t, f, dict(woman=False, beard="stubble", top_look="jacket", hem=.74, bag="case"), [
        C(top="4a5240", trousers="33342f", shoes="26221e", hat="3b2e24", bag="3a4a63", hair="8a857c"), C(top="2d3a52", trousers="2b2d33", shoes="1f1f21", hat="1f1d1c", bag="6a4a34", hair="3a2d22"), C(top="5e4a3c", trousers="3d3b38", shoes="2a211b", hat="6b6258", bag="33343a", hair="b0aaa0")], cold))

    b = W.Build(girth=.98)
    t = look_at_phone({**easy(-1, nod=24, look=4), **hanging((4, 0, -8), (4, 0, 8))}, b, "r", .02)
    parts = W.head(b) + W.hair_short(b, hat=True) + W.hat_knit(b) + W.top(b, hem=.80, out=.026, arm=.012, collar=.060) + W.trousers(b, .010, under=.82) + W.shoes(b, "winter") + W.hands(b, (18, 48)) + W.phone(b, "r") + W.backpack(b, .026)
    f = FOLDS(b, .0065, body=.0055)
    f["hat"] = W.knit()
    add(Person("man_winter_phone", b, parts, t, f, dict(woman=False, top_look="jacket", hem=.80, jeans=True, bag="pack"), [
        C(top="c2722e", trousers="2b3140", shoes="54402e", hat="2c3a4c", bag="2c2e33", hair="4a3626"), C(top="35506e", trousers="33363c", shoes="2a2a2c", hat="a8332e", bag="4a4d42", hair="251d18"), C(top="4a4d52", trousers="46597a", shoes="7a5a3a", hat="c9a040", bag="3a2f4a", hair="6a4e32")], cold))

    b = W.Build(woman=True, girth=1.02)
    t, more = pockets({**close(look=9), **hanging()}, b, at=(.130, 1.000, .115), garment="top", out=.026)
    parts = W.head(b) + W.hair_long(b, hat=True) + W.hat_knit(b, bobble=True) + W.top(b, hem=.52, out=.030, arm=.014, collar=.060) + W.legs(b, "trousers", .006) + W.shoes(b, "boot") + W.hands(b, show=(False, False)) + more
    f = FOLDS(b)
    f["top"] = W.quilt(.011, .082)
    f["hat"] = W.knit()
    add(Person("woman_down", b, parts, t, f, dict(woman=True, top_look="down", hem=.52, legs="stockings"), [
        C(top="7c2f45", trousers="26262a", shoes="2a2320", hat="e4ddd0", hair="6b4527", lips="b0504c"), C(top="d9d4c8", trousers="2b2c31", shoes="5a4632", hat="b8737c", hair="2a1d18", lips="b1524e"), C(top="2c3a55", trousers="222226", shoes="1e1e20", hat="d8a83c", hair="b98f55", lips="b0605a", iris="58788a")], cold))

    b = W.Build(woman=True, girth=.99)
    t = look_at_phone({**easy(1, nod=22, look=-4), **hanging((4, 0, -8), (4, 0, 8))}, b, "l", .018)
    parts = W.head(b) + W.hair_long(b, hat=True) + W.top(b, hem=.84, out=.026, arm=.012, collar=.052) + W.scarf(b, "scarf") + W.hat_knit(b) + W.trousers(b, .018, under=.86) + W.shoes(b, "tall") + W.hands(b, (46, 16)) + W.phone(b, "l")
    f = FOLDS(b)
    f["top"] = W.quilt(.009, .070)
    f["hat"] = W.knit()
    f["scarf"] = W.cloth(.006, .03, 1.5, 8)
    add(Person("woman_winter_phone", b, parts, t, f, dict(woman=True, top_look="down", hem=.84, jeans=True), [
        C(top="5a7f8c", trousers="2d3546", shoes="4a3424", hat="efe9de", bag="efe9de", hair="8a5e34", lips="b3554f"), C(top="26282e", trousers="4a5f80", shoes="1f1f21", hat="a23a3a", bag="a23a3a", hair="201815", lips="ad4742"), C(top="a88a9a", trousers="2b2c30", shoes="6a5138", hat="6a5a78", bag="6a5a78", hair="c49a5e", lips="b46860", iris="5b7a8c")], cold))

    b = W.Build(woman=True, girth=1.16, belly=.03)
    t = {**even(3, look=-8), **hanging((4, 0, -9), (0, 0, 9), (-14, -5))}
    parts = W.head(b) + W.hair_bun(b, hat=True) + W.hat_knit(b) + W.top(b, hem=.46, out=.022, arm=.010, collar=.040) + W.scarf(b, "scarf") + W.legs(b, "trousers", .006) + W.shoes(b, "boot") + W.hands(b, (20, 72), garment="gloves", fat=1.10) + W.bag_hand(b, "r", "case", "scarf")
    f = FOLDS(b, .006, body=.005)
    f["hat"] = W.knit(.0012)
    add(Person("woman_winter_older", b, parts, t, f, dict(woman=True, top_look="coat", hem=.46, legs="stockings"), [
        C(top="4a3f55", trousers="2a2a2e", shoes="2a2522", hat="8a6a72", bag="8a6a72", hair="b9b2a8", lips="a4605a"), C(top="4e5a4c", trousers="2f2c2a", shoes="33291f", hat="c9bfa8", bag="7a3a34", hair="8a7a6a", lips="a65f58"), C(top="6a3a34", trousers="2b2826", shoes="24201d", hat="4a4a52", bag="4a5a78", hair="cfc9c0", lips="a45a54")], cold))
    return out


def waiting(p):
    """The clips of one of the platforms: which hands are in the pockets,
    which holds a phone, is read off what they are made of."""
    pocketed = [side for side, s in W.SIDES if any(isinstance(part.solid, Pocket) and part.solid.s.c[0] * s > 0 for part in p.parts)]
    phone = next((part.bone[-1] for part in p.parts if part.garment == "phone"), None)
    # The hair and the hats are thicker than the head.
    wide = max([0.0] + [.012 if part.garment == "hat" else .006 for part in p.parts if part.garment == "hat" or (part.garment == "hair" and p.build.woman)])
    seed = sum(map(ord, p.name))
    p.clips = moves.standing(p.pose, seed, pocketed, phone, wide)
    p.graph = "person_phone" if phone else "person"
    if phone:
        # The arm goes from the breast to the ear: made held out, as the
        # driver's are, and tied to its bones by where it is in both.
        b, reads = p.build.bones, p.pose
        s = 1 if phone == "r" else -1
        out = reach(reads.turns, b, phone, (.46 * s, 1.20, .27), (.7 * s, -1, -.2), 40, (0, 0, 8 * s), reads.move)
        talks = moves.Standing(reads, pocketed, phone, wide).at(ear=1.0, nod=-20)
        p.pose = Pose(out, reads.move, b)
        p.poses = [reads, moves.pose_of(talks, b)]
    return p


def drivers():
    # At the desk the coat is off, the winter's too.
    return [driver(), driver(how="sit"), driver(True)]


def everyone():
    return drivers() + [waiting(p) for p in crowd()]
