"""A sculpted figure to what the game draws: triangles by level, a picture."""
import numpy as np
from skimage import measure

import moves
import paint as painter
from sculpt import F, Volume


class Lens:
    """The head and the hands made larger (and back), so that they keep more
    of the triangles and of the picture than their size gives them: near the
    centre `by` times, from there out by and by as they are, only further off."""

    def __init__(self, centre, inner, outer, by):
        self.c = np.asarray(centre, float)
        r = np.linspace(0, outer, 1024)
        t = np.clip((outer - r) / (outer - inner), 0, 1)
        slope = 1 + (by - 1) * t * t * (3 - 2 * t)
        self.r, self.big = r, np.concatenate([[0], np.cumsum((slope[1:] + slope[:-1]) * .5 * r[1])])

    def _move(self, p, xs, ys):
        d = p - self.c
        r = np.linalg.norm(d, axis=1)
        to = np.where(r < xs[-1], np.interp(r, xs, ys), r + ys[-1] - xs[-1])
        return self.c + d * (to / np.maximum(r, 1e-9))[:, None]

    def __call__(self, p):
        return self._move(p, self.r, self.big)

    def back(self, p):
        return self._move(p, self.big, self.r)


def lenses(figure, head=2.0, hand=1.5):
    pose, out = figure.pose, []
    for bone, at, inner, outer, by in (("head", (0, 1.665, .01), .12, .22, head), ("hand_l", (-.197, .83, .01), .08, .14, hand), ("hand_r", (.197, .83, .01), .08, .14, hand)):
        c = pose.to_pose(bone, at)[None]
        for l in out:
            c = l(c)
        out.append(Lens(c[0], inner, outer, by))
    return out


def onto(figure, p, times=3, most=.012):
    """Points moved to the surface along its slope."""
    p = np.asarray(p, F).copy()
    for _ in range(times):
        d = figure.distance(p)
        n = figure.normal(p, .003)
        p -= n * np.clip(d, -most, most)[:, None].astype(F)
    return p


def surface(figure, volume):
    v, f, _, _ = measure.marching_cubes(volume.d, 0.0)
    v = v * volume.step + volume.low
    n = np.cross(v[f[:, 1]] - v[f[:, 0]], v[f[:, 2]] - v[f[:, 0]])
    out = figure.normal(v[f].mean(1)[::97], .004)
    if (n[::97] * out).sum() < 0:
        f = f[:, ::-1]
    # Loose crumbs left out: the pieces by the least corner each reaches.
    label = np.arange(len(v))
    while True:
        least = label[f].min(1)
        new = label.copy()
        for k in range(3):
            np.minimum.at(new, f[:, k], least)
        new = new[new]
        if (new == label).all():
            break
        label = new
    count = np.bincount(label[f[:, 0]], minlength=len(v))
    return v, f[count[label[f[:, 0]]] > 400]


def weld(v, f, near):
    """The corners nearer than `near` made one."""
    _, first, back = np.unique(np.round(v / near).astype(np.int64), axis=0, return_index=True, return_inverse=True)
    f = back.reshape(-1)[f]
    f = f[(f[:, 0] != f[:, 1]) & (f[:, 1] != f[:, 2]) & (f[:, 0] != f[:, 2])]
    return v[first].astype(F), f.astype(np.int32)


def simplify(figure, v, f, triangles):
    import fast_simplification
    ls = lenses(figure)
    w = v
    for l in ls:
        w = l(w)
    used, back = np.unique(f, return_inverse=True)
    w, f = w[used], back.reshape(f.shape)
    a, b, welded = w.astype(F), f.astype(np.int32), False
    while len(b) > triangles * 1.02:
        had = len(b)
        a, b = fast_simplification.simplify(a, b, target_count=max(triangles, len(b) // 3), agg=3)
        if len(b) <= had * .9:
            continue
        # Stuck. The coarsest: torn into sheets by its thin parts, their edges
        # are sewn. Else a rougher threshold (it may eat a whole sheet).
        if triangles < 600 and not welded:
            a, b, welded = *weld(a, b, .008), True
            continue
        a, b = fast_simplification.simplify(a, b, target_count=max(triangles, len(b) // 3), agg=4 if welded else 7)
        if len(b) > had * .97:
            break
    had, has = (np.ptp(q[np.unique(t)], axis=0) for q, t in ((w, f), (a, b)))
    if (has < had * .85).any():
        raise SystemExit("the simpler figure has lost a part of itself")
    a = np.asarray(a, float)
    for l in reversed(ls):
        a = l.back(a)
    b = np.asarray(b)
    b = b[(b[:, 0] != b[:, 1]) & (b[:, 1] != b[:, 2]) & (b[:, 0] != b[:, 2])]
    return a, b


def smoothed(p, f, times):
    e = np.concatenate([f[:, [0, 1]], f[:, [1, 2]], f[:, [2, 0]]])
    e = np.concatenate([e, e[:, ::-1]])
    n = np.maximum(np.bincount(e[:, 0], minlength=len(p)), 1)[:, None]
    for _ in range(times):
        p = .5 * p + .5 * np.stack([np.bincount(e[:, 0], p[e[:, 1], k], len(p)) for k in range(3)], 1) / n
    return p


def unwrap(figure, v, f, size, padding=3):
    """Texture coordinates (0..1), the corners at a seam doubled. The charts
    are found on the figure smoothed (its folds would cut it into hundreds)."""
    import xatlas
    w = v
    for l in lenses(figure, 2.0, 1.25):
        w = l(w)
    w = smoothed(w, f, 12 if len(f) > 3000 else 5 if len(f) > 1000 else 2).astype(np.float32)
    chart = xatlas.ChartOptions()
    chart.max_iterations = 4
    chart.max_cost = 8.0
    chart.normal_deviation_weight = 1.0
    pack = xatlas.PackOptions()
    pack.padding = padding
    pack.resolution = 0
    lo, hi, best = size * .15, size * 1.2, None
    for _ in range(10):  # as large as one picture of the size holds
        pack.texels_per_unit = (lo + hi) / 2
        atlas = xatlas.Atlas()
        atlas.add_mesh(w, f.astype(np.uint32))
        atlas.generate(chart, pack)
        if atlas.atlas_count <= 1 and max(atlas.width, atlas.height) <= size:
            m, i, uv = atlas[0]
            best = (np.asarray(m), np.asarray(i), np.asarray(uv, float) * [atlas.width / size, atlas.height / size])
            lo = pack.texels_per_unit
        else:
            hi = pack.texels_per_unit
    return best


def raster(uv, f, size):
    """By texel: the triangle there (-1 none) and its shares of the corners."""
    tri = np.full((size, size), -1, np.int32)
    bary = np.zeros((size, size, 3), F)
    t = uv[f] * size
    for k, (a, b, c) in enumerate(t):
        x0, y0 = np.floor(np.minimum(np.minimum(a, b), c) - .5).astype(int)
        x1, y1 = np.ceil(np.maximum(np.maximum(a, b), c) + .5).astype(int)
        x0, y0, x1, y1 = max(x0, 0), max(y0, 0), min(x1, size - 1), min(y1, size - 1)
        det = (b[0] - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (b[1] - a[1])
        if abs(det) < 1e-9 or x1 < x0 or y1 < y0:
            continue
        xs, ys = np.meshgrid(np.arange(x0, x1 + 1) + .5, np.arange(y0, y1 + 1) + .5)
        v = ((xs - a[0]) * (c[1] - a[1]) - (c[0] - a[0]) * (ys - a[1])) / det
        w = ((b[0] - a[0]) * (ys - a[1]) - (xs - a[0]) * (b[1] - a[1])) / det
        u = 1 - v - w
        # A little past the edges: the texels a filter reads there too.
        on = (u > -.02) & (v > -.02) & (w > -.02)
        sub = (slice(y0, y1 + 1), slice(x0, x1 + 1))
        put = on & (tri[sub] < 0)
        tri[sub][put] = k
        bary[sub][put] = np.stack([u, v, w], -1)[put]
    return tri, bary


def openness(volume, p, n):
    ao = np.ones(len(p), F)
    for h, w in ((.010, .45), (.025, .55), (.06, .55), (.14, .45)):
        ao -= .5 * w * np.clip(h - volume.sample(p + n * h), 0, None) / h
    return np.clip(ao, .2, 1)


FINER = 2  # the picture is worked out this much finer, the edges between the paints blended


def picture(figure, spec, volume, v, normals, uv, f, size):
    """size x size: the paint of each texel, a second one with its share (the
    edge between two), and the tone, which holds the folds' and the hollows' shade."""
    fine = size * FINER
    tri, bary = raster(uv, f, fine)
    on = tri >= 0
    corner = f[tri[on]]
    b = bary[on][:, :, None]
    p = (v[corner] * b).sum(1)
    low = (normals[corner] * b).sum(1)
    low /= np.linalg.norm(low, axis=1, keepdims=True) + 1e-9
    p = onto(figure, p, 2, .010)
    high = figure.normal(p, .0022)
    who, tone = painter.of(figure, spec, p)
    ao = openness(volume, p, high)
    # The folds the triangles do not have: lit from above as the sky and the sun mostly do.
    fold = 1 + .42 * np.clip(high[:, 1] - low[:, 1], -.8, .8) + .10 * np.clip((high * low).sum(1) - 1, -1, 0)
    flat = np.isin(who, [painter.P["eye"], painter.P["iris"]])
    shade = tone * np.where(flat, 1, fold * (.30 + .70 * ao ** 1.2))
    out_p = np.zeros((fine, fine), np.uint8)
    out_t = np.ones((fine, fine), F)
    out_p[on], out_t[on] = who, shade
    # Spread past the edges: the filter and the mips read there.
    have = on.copy()
    for _ in range(FINER * (3 + size // 64)):
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0)):
            new = np.roll(have, (dy, dx), (0, 1)) & ~have
            out_p[new] = np.roll(out_p, (dy, dx), (0, 1))[new]
            out_t[new] = np.roll(out_t, (dy, dx), (0, 1))[new]
            have |= new
        if have.all():
            break
    parts = lambda x: x.reshape(size, FINER, size, FINER).swapaxes(1, 2).reshape(size, size, -1)
    ps = parts(out_p)
    count = np.stack([(ps == k).sum(2) for k in range(len(painter.P))], -1)
    first = count.argmax(2)
    np.put_along_axis(count, first[..., None], -1, 2)
    second = count.argmax(2)
    share = np.maximum(np.take_along_axis(count, second[..., None], 2)[..., 0], 0) / ps.shape[2]
    second = np.where(share > 0, second, first)
    return (first | second << 4).astype(np.uint8), np.minimum(share, .5).astype(F), parts(out_t).mean(2), on.mean()


def weights(figure, p):
    """By point: how much of each bone it goes with (at most 4)."""
    names = list(figure.pose.bones)
    who = figure.garment_at(p)
    d = np.full((len(p), len(names)), 1.0, F)
    for part in figure.parts:
        g = figure.garments.index(part.garment)
        on = np.flatnonzero(who == g)
        if len(on):
            k = names.index(part.bone)
            d[on, k] = np.minimum(d[on, k], part.solid(figure.pose.to_rest(part.bone, p[on])))
    w = np.exp(-(d - d.min(1, keepdims=True)) / .013)
    w[w < .02] = 0
    order = np.argsort(-w, 1)[:, 4:]
    np.put_along_axis(w, order, 0, 1)
    return w / w.sum(1, keepdims=True)


def moved(figure, other, p, w):
    """The points of `figure` where they are in the pose of `other`."""
    names = list(figure.pose.bones)
    out = np.zeros_like(p, float)
    for k, bone in enumerate(names):
        on = np.flatnonzero(w[:, k] > 0)
        if len(on):
            out[on] += w[on, k][:, None] * other.pose.to_pose(bone, figure.pose.to_rest(bone, p[on]))
    return out


class Level:
    pass


def colours(level, table):
    """The picture in the colours of a set (linear), for a look at it here."""
    c = (np.asarray(table, float) / 255) ** 2.2
    share = level.share[..., None]
    return (c[level.paint & 15] * (1 - share) + c[level.paint >> 4] * share) * level.tone[..., None]


def level(figure, spec, volume, v, f, triangles, size, poses=()):
    """One level: its triangles, its picture, how much of each bone every
    corner goes with (at most 4). `poses`: figures the shares are fitted to."""
    a, b = simplify(figure, v, f, triangles)
    if triangles > 600:
        a = onto(figure, a, 2, .006).astype(float)
    made = unwrap(figure, a, b, size, 3 if size >= 256 else 2)
    if made is None:
        raise SystemExit("the picture does not hold the figure")
    m, i, uv = made
    p = a[m]
    n = figure.normal(p, .005)
    out = Level()
    out.size = size
    out.uv, out.f = uv, i
    out.paint, out.share, out.tone, out.filled = picture(figure, spec, volume, p, n, uv, i, size)
    out.places, out.normals = p, n
    w = weights(figure, a)
    if poses:
        # Where the solids themselves are in those poses.
        w = moves.fitted(figure, a, w, [(o.pose, onto(o, moved(figure, o, a, w), 3, .012).astype(float)) for o in poses])
    out.weights = w[m]
    return out
