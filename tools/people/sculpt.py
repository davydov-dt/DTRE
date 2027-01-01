"""Solids of formulas (signed distances, metres) and the skeleton they hang on.

Everything is modelled standing at rest: x to the figure's right, y up, z the
way it faces, the feet at y = 0, the arms hanging. A solid belongs to a bone;
a pose turns the bones about their joints, and the solids go with them, so
one body stands, walks and sits, and where two bones meet the surface is
blended anew in every pose.
"""
import numpy as np

F = np.float32


def smin(a, b, k):
    """The lower of two distances, the crease between them filled over `k` metres."""
    if k <= 0:
        return np.minimum(a, b)
    h = np.maximum(k - np.abs(a - b), 0) / k
    return np.minimum(a, b) - h * h * k * 0.25


def smax(a, b, k):
    return -smin(-a, -b, k)


def curve(ys, vs, n=256):
    """Monotone cubic through the points (no overshoot), as a table."""
    ys, vs = np.asarray(ys, float), np.asarray(vs, float)
    if len(ys) == 1:
        return ys[0], 1.0, np.full(n, vs[0], F)
    h = np.diff(ys)
    d = np.diff(vs) / h
    m = np.zeros(len(ys))
    for i in range(1, len(ys) - 1):
        if d[i - 1] * d[i] > 0:
            w1, w2 = 2 * h[i] + h[i - 1], h[i] + 2 * h[i - 1]
            m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i])
    m[0], m[-1] = d[0], d[-1]
    t = np.linspace(ys[0], ys[-1], n)
    i = np.clip(np.searchsorted(ys, t, side="right") - 1, 0, len(h) - 1)
    s = (t - ys[i]) / h[i]
    out = (vs[i] * (1 + 2 * s) * (1 - s) ** 2 + h[i] * m[i] * s * (1 - s) ** 2
           + vs[i + 1] * s * s * (3 - 2 * s) + h[i] * m[i + 1] * s * s * (s - 1))
    return ys[0], (n - 1) / (ys[-1] - ys[0]), out.astype(F)


def at(table, y):
    y0, per, v = table
    k = np.clip((y - y0) * per, 0, len(v) - 1.001)
    i = k.astype(np.int32)
    f = (k - i).astype(F)
    return v[i] * (1 - f) + v[i + 1] * f


class Loft:
    """Sections stacked along y: half width, how far it goes forward and back
    from the line (cx, cz), `n` how square they are (2: an ellipse)."""

    def __init__(self, rows, n=2.2, round_=0.008, axis=None):
        # rows: (y, half width, front, back[, cx[, cz]])
        rows = sorted(rows, key=lambda r: r[0])
        ys = [r[0] for r in rows]
        col = lambda k, d=0.0: curve(ys, [r[k] if len(r) > k else d for r in rows])
        self.lo, self.hi = ys[0], ys[-1]
        self.rx, self.zf, self.zb, self.cx, self.cz = col(1), col(2), col(3), col(4), col(5)
        self.n, self.round = n, round_
        self.axis = axis  # (origin, 3x3: its rows the loft's x, y, z) for one that does not stand
        r = max(max(r[1], r[2], r[3]) for r in rows)
        off = max(max(abs(r[4]) if len(r) > 4 else 0, abs(r[5]) if len(r) > 5 else 0) for r in rows)
        self.reach = r + off

    def __call__(self, p):
        if self.axis is not None:
            p = (p - self.axis[0].astype(F)) @ self.axis[1].T.astype(F)
        y = p[:, 1]
        rx = np.maximum(at(self.rx, y), 1e-4)
        x = p[:, 0] - at(self.cx, y)
        z = p[:, 2] - at(self.cz, y)
        rz = np.maximum(np.where(z > 0, at(self.zf, y), at(self.zb, y)), 1e-4)
        length = np.sqrt(x * x + z * z) + 1e-7
        ax, az = np.abs(x) / rx, np.abs(z) / rz
        k = (ax ** self.n + az ** self.n) ** (1.0 / self.n) + 1e-7
        side = np.where(k > 1e-3, length * (1 - 1 / k), -np.minimum(rx, rz))
        side = np.maximum(side, -np.minimum(rx, rz))
        end = np.maximum(self.lo - y, y - self.hi)
        r = self.round
        a, b = side + r, end + r
        return np.minimum(np.maximum(a, b), 0) + np.sqrt(np.maximum(a, 0) ** 2 + np.maximum(b, 0) ** 2) - r


class Capsule:
    def __init__(self, a, b, ra, rb=None):
        self.a, self.b = np.asarray(a, F), np.asarray(b, F)
        self.ra, self.rb = ra, ra if rb is None else rb

    def __call__(self, p):
        ba = self.b - self.a
        t = np.clip(((p - self.a) @ ba) / max(float(ba @ ba), 1e-9), 0, 1)
        d = p - self.a - t[:, None] * ba
        return np.sqrt((d * d).sum(1)) - (self.ra + (self.rb - self.ra) * t)


class Ellipsoid:
    def __init__(self, c, r, turn=None):
        self.c, self.r = np.asarray(c, F), np.asarray(r, F)
        self.turn = None if turn is None else np.asarray(turn, F)

    def __call__(self, p):
        q = p - self.c
        if self.turn is not None:
            q = q @ self.turn.T
        k0 = np.sqrt(((q / self.r) ** 2).sum(1)) + 1e-7
        k1 = np.sqrt(((q / (self.r * self.r)) ** 2).sum(1)) + 1e-7
        return k0 * (k0 - 1) / k1


class Box:
    """A box with rounded edges: centre, half sizes, the rounding."""

    def __init__(self, c, half, r, turn=None):
        self.c, self.h, self.r = np.asarray(c, F), np.asarray(half, F), r
        self.turn = None if turn is None else np.asarray(turn, F)

    def __call__(self, p):
        q = p - self.c
        if self.turn is not None:
            q = q @ self.turn.T
        q = np.abs(q) - (self.h - self.r)
        return np.minimum(q.max(1), 0) + np.sqrt((np.maximum(q, 0) ** 2).sum(1)) - self.r


class Offset:
    def __init__(self, solid, by):
        self.s, self.by = solid, by

    def __call__(self, p):
        return self.s(p) - self.by


class Cut:
    """`solid` less what is inside `by` (both in the same bone's rest space)."""

    def __init__(self, solid, by, k=0.004):
        self.s, self.by, self.k = solid, by, k

    def __call__(self, p):
        return smax(self.s(p), -self.by(p), self.k)


class Join:
    def __init__(self, solids, k=0.01):
        self.solids, self.k = solids, k

    def __call__(self, p):
        d = self.solids[0](p)
        for s in self.solids[1:]:
            d = smin(d, s(p), self.k)
        return d


class Half:
    """The half space the normal points into (what a Cut takes away)."""

    def __init__(self, point, normal):
        self.p = np.asarray(point, F)
        n = np.asarray(normal, float)
        self.n = (n / np.linalg.norm(n)).astype(F)

    def __call__(self, p):
        return (self.p - p) @ self.n


def rot(x=0.0, y=0.0, z=0.0):
    """Degrees: x nods forward (+: the front goes down), y turns to the right, z leans."""
    x, y, z = np.radians([x, y, z])
    cx, sx, cy, sy, cz, sz = np.cos(x), np.sin(x), np.cos(y), np.sin(y), np.cos(z), np.sin(z)
    rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    return ry @ rx @ rz


# The bones: the parent and the joint at rest (a man of 1.77 m in his shoes).
def skeleton(shoulder=0.178, hip=0.094):
    s = {"pelvis": (None, (0, 0.96, 0)), "chest": ("pelvis", (0, 1.12, -0.005)), "neck": ("chest", (0, 1.485, -0.018)),
         "head": ("neck", (0, 1.57, 0.0))}
    for side, x in (("l", -1), ("r", 1)):
        s["clavicle_" + side] = ("chest", (0.03 * x, 1.44, -0.01))
        s["arm_" + side] = ("clavicle_" + side, (shoulder * x, 1.435, -0.014))
        s["fore_" + side] = ("arm_" + side, ((shoulder + 0.020) * x, 1.150, -0.022))
        s["hand_" + side] = ("fore_" + side, ((shoulder + 0.026) * x, 0.898, -0.004))
        s["thigh_" + side] = ("pelvis", (hip * x, 0.93, 0.0))
        s["shin_" + side] = ("thigh_" + side, (hip * 0.98 * x, 0.500, 0.004))
        s["foot_" + side] = ("shin_" + side, (hip * 0.98 * x, 0.085, -0.012))
    return s


class Pose:
    """Joint turns by bone (degrees: rot()); `drop` moves the pelvis."""

    def __init__(self, turns=None, move=(0, 0, 0), bones=None):
        self.bones = bones or skeleton()
        self.turns, self.move = turns or {}, np.asarray(move, float)
        self.world = {}
        for name, (parent, joint) in self.bones.items():
            joint = np.asarray(joint, float)
            turn = self.turns.get(name, (0, 0, 0))
            r = turn if isinstance(turn, np.ndarray) else rot(*turn)
            if parent is None:
                self.world[name] = (r, joint + self.move, joint)
            else:
                pr, po, pj = self.world[parent]
                self.world[name] = (pr @ r, po + pr @ (joint - pj), joint)

    def to_rest(self, bone, p):
        r, o, j = self.world[bone]
        return ((p - o.astype(F)) @ r.astype(F)) + j.astype(F)

    def to_pose(self, bone, p):
        r, o, j = self.world[bone]
        return (np.asarray(p, float) - j) @ r.T + o


def reach(turns, bones, side, wrist, elbow, twist=0.0, hand=(0, 0, 0), move=(0, 0, 0)):
    """`turns` with the arm of `side` brought so that its wrist is at `wrist`,
    the elbow towards `elbow` (a direction); `twist`: the palm turned about
    the forearm (+: up, for a hand held in front)."""
    out = dict(turns)
    pose = Pose(turns, move, bones)
    arm, fore = "arm_" + side, "fore_" + side
    s0, e0, w0 = (np.asarray(bones[n][1], float) for n in (arm, fore, "hand_" + side))
    parent = pose.world["clavicle_" + side][0]
    s = pose.world[arm][1]
    a, b = np.linalg.norm(e0 - s0), np.linalg.norm(w0 - e0)
    to = np.asarray(wrist, float) - s
    d = min(np.linalg.norm(to), (a + b) * .999)
    to = to / np.linalg.norm(to)
    w = s + to * d
    pole = np.asarray(elbow, float)
    pole = pole - to * (pole @ to)
    pole /= np.linalg.norm(pole)
    along = (a * a - b * b + d * d) / (2 * d)
    e = s + to * along + pole * np.sqrt(max(a * a - along * along, 0))

    def frame(v, hinge):
        v = v / np.linalg.norm(v)
        h = hinge - v * (hinge @ v)
        h /= np.linalg.norm(h)
        return np.stack([v, h, np.cross(v, h)], 1)

    hinge = -np.cross(e - s, w - e)
    if np.linalg.norm(hinge) < 1e-6:
        hinge = np.array([1.0, 0, 0])
    hinge /= np.linalg.norm(hinge)
    x = np.array([1.0, 0, 0])
    world_arm = frame(e - s, hinge) @ frame(e0 - s0, x).T
    world_fore = frame(w - e, hinge) @ frame(w0 - e0, x).T
    sign = 1 if side == "l" else -1
    out[arm] = parent.T @ world_arm
    out[fore] = world_arm.T @ world_fore @ rot(y=sign * twist * .45)
    out["hand_" + side] = rot(y=sign * twist * .55) @ rot(*hand)
    return out


class Part:
    """A solid on a bone, in one garment; `k`: how softly it joins the rest of it."""

    def __init__(self, garment, bone, solid, k=0.02):
        self.garment, self.bone, self.solid, self.k = garment, bone, solid, k


# --- noise for the cloth ----------------------------------------------------
def _hash(ix, iy, iz, seed):
    h = (ix * 374761393 + iy * 668265263 + iz * 2147483647 + seed * 1274126177) & 0xFFFFFFFF
    h = ((h ^ (h >> 13)) * 1274126177) & 0xFFFFFFFF
    return ((h ^ (h >> 16)) & 0xFFFF).astype(F) / 32767.5 - 1.0


def noise(p, seed=0):
    """Smooth noise, -1..1, a cell a unit."""
    i = np.floor(p).astype(np.int64)
    f = (p - i).astype(F)
    f = f * f * f * (f * (f * 6 - 15) + 10)
    out = 0
    for dx in (0, 1):
        for dy in (0, 1):
            for dz in (0, 1):
                w = (f[:, 0] if dx else 1 - f[:, 0]) * (f[:, 1] if dy else 1 - f[:, 1]) * (f[:, 2] if dz else 1 - f[:, 2])
                out = out + w * _hash(i[:, 0] + dx, i[:, 1] + dy, i[:, 2] + dz, seed)
    return out


class Rest:
    """The points in the bones' rest spaces, each worked out when asked for."""

    def __init__(self, pose, p):
        self.pose, self.p, self.made = pose, p, {}

    def __getitem__(self, bone):
        if bone not in self.made:
            self.made[bone] = self.pose.to_rest(bone, self.p)
        return self.made[bone]

    get = __getitem__


class Figure:
    """Parts in a pose: the distance to it, which garment is there, its folds."""

    def __init__(self, parts, pose, folds=None, seed=1):
        self.parts, self.pose, self.seed = parts, pose, seed
        self.folds = folds or {}
        self.garments = []
        for p in parts:
            if p.garment not in self.garments:
                self.garments.append(p.garment)

    # Points far from a solid are not asked of it: by cells of this size.
    CELL = 0.05

    def layers(self, p, folds=True):
        p = np.asarray(p, F)
        many = len(p) > 4000
        if many:
            cells = np.floor(p / self.CELL).astype(np.int64)
            key = (cells[:, 0] + 512) * 1048576 + (cells[:, 1] + 512) * 1024 + cells[:, 2] + 512
            _, first, back = np.unique(key, return_index=True, return_inverse=True)
            centres = ((cells[first] + .5) * self.CELL).astype(F)
            reach = self.CELL * .87 * 1.8 + .09
        out = {}
        for part in self.parts:
            if many:
                far = part.solid(self.pose.to_rest(part.bone, centres))
                on = np.flatnonzero((far < reach)[back])
                d = far[back] - reach * .5
                d = np.maximum(d, .04)
                if len(on):
                    d[on] = part.solid(self.pose.to_rest(part.bone, p[on]))
            else:
                d = part.solid(self.pose.to_rest(part.bone, p))
            had = out.get(part.garment)
            out[part.garment] = d if had is None else smin(had, d, part.k)
        if folds:
            for garment, f in self.folds.items():
                if garment in out:
                    near = np.flatnonzero(np.abs(out[garment]) < 0.03)
                    if len(near):
                        out[garment][near] -= f(p[near], Rest(self.pose, p[near]), self)
        return out

    def distance(self, p, folds=True):
        d = None
        for v in self.layers(p, folds).values():
            d = v if d is None else np.minimum(d, v)
        return d

    def garment_at(self, p):
        """By point: the index in `garments` of the nearest."""
        ls = self.layers(p)
        return np.argmin(np.stack([ls[g] for g in self.garments]), 0)

    def normal(self, p, e=0.002):
        p = np.asarray(p, F)
        n = np.empty_like(p)
        for k in range(3):
            step = np.zeros(3, F)
            step[k] = e
            n[:, k] = self.distance(p + step) - self.distance(p - step)
        return n / (np.linalg.norm(n, axis=1, keepdims=True) + 1e-9)


class Volume:
    """The distance on a grid, worked out only near the surface."""

    def __init__(self, figure, low, high, step=0.006):
        self.low, self.step = np.asarray(low, float), step
        self.n = np.ceil((np.asarray(high) - self.low) / step).astype(int) // 8 * 8 + 9
        nx, ny, nz = self.n
        block = 8
        bx, by, bz = [(k - 1) // block for k in self.n]
        c = np.stack(np.meshgrid(np.arange(bx), np.arange(by), np.arange(bz), indexing="ij"), -1).reshape(-1, 3)
        centre = self.low + (c * block + block / 2) * step
        d = np.concatenate([figure.distance(s, folds=False) for s in np.array_split(centre.astype(F), max(1, len(centre) // 200000))])
        self.d = np.empty(self.n, F)
        coarse = d.reshape(bx, by, bz)
        big = np.repeat(np.repeat(np.repeat(coarse, block, 0), block, 1), block, 2)
        self.d[:-1, :-1, :-1] = big
        self.d[-1], self.d[:, -1], self.d[:, :, -1] = self.d[-2], self.d[:, -2], self.d[:, :, -2]
        reach = block * step * 0.87 * 1.7 + 0.03
        near = np.abs(coarse) < reach
        mark = np.zeros(self.n, bool)
        for i, j, k in np.argwhere(near):
            mark[i * block:(i + 1) * block + 1, j * block:(j + 1) * block + 1, k * block:(k + 1) * block + 1] = True
        cells = np.argwhere(mark)
        pts = (self.low + cells * step).astype(F)
        val = np.concatenate([figure.distance(s) for s in np.array_split(pts, max(1, len(pts) // 150000))])
        self.d[mark] = val

    def sample(self, p):
        q = np.clip((np.asarray(p, float) - self.low) / self.step, 0, self.n - 1.001)
        i = q.astype(int)
        f = (q - i).astype(F)
        x, y, z = i.T
        fx, fy, fz = f.T
        d = self.d
        a = d[x, y, z] * (1 - fx) + d[x + 1, y, z] * fx
        b = d[x, y + 1, z] * (1 - fx) + d[x + 1, y + 1, z] * fx
        c = d[x, y, z + 1] * (1 - fx) + d[x + 1, y, z + 1] * fx
        e = d[x, y + 1, z + 1] * (1 - fx) + d[x + 1, y + 1, z + 1] * fx
        return (a * (1 - fy) + b * fy) * (1 - fz) + (c * (1 - fy) + e * fy) * fz
