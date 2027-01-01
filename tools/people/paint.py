"""What colour each point is: a paint's number (wardrobe.PAINTS) and a tone.

Painted by formulas in the figure's rest space: eyes, brows, buttons, seams,
the vest's stripes, a pattern of the cloth.
"""
import numpy as np

from sculpt import F, noise
from wardrobe import P


def _near(v, at, wide):
    return np.abs(v - at) < wide


def face(q, n_seed, woman, beard, paint, tone, on):
    """The face of the points `on` (q: the head's rest space)."""
    x, y, z = q[:, 0], q[:, 1], q[:, 2]
    ax = np.abs(x)
    front = on & (z > .045)
    # Cheeks, nose and lips a little warmer, the sockets darker: by the tone only.
    tone[front] *= (1 - .10 * np.exp(-(((ax - .032) / .017) ** 2 + ((y - 1.671) / .0085) ** 2)))[front]
    # The eyes.
    ex, ey = (ax - .0312), (y - (1.6625 + .0008 * np.sign(ax - .0312)))
    lid = .0052 - 30 * ex * ex  # the opening's half height
    eye = front & (np.abs(ex) < .0132) & (ey < lid * 1.02) & (ey > -lid * .82)
    paint[eye] = P["eye"]
    tone[eye] = .92
    iris = eye & (ex ** 2 + (ey + .0002) ** 2 < .0056 ** 2)
    paint[iris] = P["iris"]
    tone[iris] = 1.0
    pupil = eye & (ex ** 2 + (ey + .0002) ** 2 < .0024 ** 2)
    paint[pupil] = P["dark"]
    lash = front & (np.abs(ex) < .0150) & (ey >= lid * 1.02) & (ey < lid * 1.02 + (.0022 if woman else .0013)) & (lid > -.0015)
    paint[lash] = P["dark"]
    fold = front & (np.abs(ex) < .0140) & _near(ey, lid + .0045, .0008)
    tone[fold] *= .86
    # The brows.
    b = 1.6815 + .0035 * np.sin(np.clip((ax - .012) / .040, 0, 1) * np.pi * .75) + (.002 if woman else 0)
    wide = (.0017 if woman else .0032) * np.clip((.054 - ax) / .018, .25, 1)
    brow = front & (ax > .0135) & (ax < .0525) & (np.abs(y - b) < wide * (1 + .35 * noise(q * F(700), 4)))
    paint[brow] = P["hair"]
    tone[brow] = .95
    # The mouth.
    bow = .0010 * np.cos(ax * 260) - .0002
    mid = 1.5880 + bow * .5 + .0009 * (ax / .022) ** 2
    half = np.clip(1 - (ax / (.0225 if woman else .0240)) ** 2, 0, 1)
    up = (.0048 if woman else .0032) * half
    low = (.0060 if woman else .0044) * half
    lips = front & (y < mid + up) & (y > mid - low) & (half > .02)
    paint[lips] = P["lips"]
    line = front & (np.abs(y - mid) < .0009) & (ax < .0235)
    tone[line] *= .55
    under = front & (np.abs(y - 1.5765) < .003) & (ax < .012)
    tone[under] *= .93
    nostril = front & ((ax - .0085) ** 2 + ((y - 1.6115) * 1.5) ** 2 < .0036 ** 2) & (z > .080)
    tone[nostril] *= .45
    if beard:
        soft = lambda v: np.clip(v, 0, 1)
        edge = 1.612 + .30 * np.clip(ax - .038, 0, .1) + .004 * noise(q * F(60), 8)
        jaw = soft((edge - y) / .012) * soft((z + .012) / .02) * soft((y - 1.535) / .012)
        lip = soft((.034 - ax) / .008) * soft((y - 1.5915) / .003) * soft((1.609 - y) / .004) * soft((z - .05) / .02)
        bare = soft((.029 - ax) / .005) * soft((.0085 - np.abs(y - 1.588)) / .003)
        there = np.maximum(jaw * (1 - bare), lip) * (on & (paint == P["skin"]))
        if beard == "stubble":
            tone *= 1 - .15 * there
        else:
            full = there > .45 + .25 * noise(q * F(300), 9)
            paint[full] = P["hair"]
            tone[full] = .95


def of(fig, spec, p):
    """(paint, tone) by point of the surface, `spec` the person's own choices."""
    p = np.asarray(p, F)
    who = fig.garment_at(p)
    names = fig.garments
    base = {"skin": "skin", "hair": "hair", "top": "top", "shirt": "shirt", "trousers": "trousers", "shoes": "shoes", "sole": "sole", "vest": "vest", "bag": "bag", "hat": "hat", "strap": "dark",
            "phone": "dark", "scarf": "bag", "gloves": "dark"}
    paint = np.array([P[base[n]] for n in names], np.uint8)[who]
    tone = np.ones(len(p), F)
    rest = {b: fig.pose.to_rest(b, p) for b in fig.pose.bones}
    is_ = {n: who == i for i, n in enumerate(names)}
    none = np.zeros(len(p), bool)
    head = rest["head"]
    if "skin" in is_:
        near = is_["skin"] & (head[:, 1] > 1.53) & (np.abs(head[:, 0]) < .11) & (np.abs(head[:, 2]) < .15)
        face(head, 1, spec["woman"], spec.get("beard"), paint, tone, near)
        nails = none
    if "hair" in is_:
        tone[is_["hair"]] *= (1 + .16 * noise(head * np.array([210, 34, 110], F), 5))[is_["hair"]]
    c, h = rest["chest"], rest["pelvis"]
    trunk = np.abs(c[:, 0]) < .30
    kind = spec.get("top_look", "plain")
    t = is_.get("top", none)
    front = t & (c[:, 2] > .02) & trunk & (c[:, 1] < 1.52)
    x, y = c[:, 0], c[:, 1]
    if kind in ("jacket", "coat", "uniform", "down"):
        zip_ = front & (np.abs(x) < .0045)
        paint[zip_] = P["metal"] if kind in ("jacket", "down") else P["top"]
        tone[zip_] = .8
        edge = front & (_near(np.abs(x), .017, .0018))
        tone[edge] *= .72
    if kind in ("coat", "uniform", "shirt"):
        row = front & (np.abs(((y - 1.03) / (.115 if kind == "coat" else .088)) % 1 - .5) < (.085 if kind == "coat" else .075))
        r = .0095 if kind == "coat" else .0058
        dy = (((y - 1.03) / (.115 if kind == "coat" else .088)) % 1 - .5) * (.115 if kind == "coat" else .088)
        off = .010 if kind == "coat" else 0.0
        button = front & ((x - off) ** 2 + dy ** 2 < r ** 2) & (y < 1.47)
        paint[button] = P["metal"] if kind == "uniform" else P["dark"] if kind == "coat" else P["top"]
        tone[button] = .9 if kind != "shirt" else .75
        if kind == "shirt":
            tone[front & (_near(np.abs(x), .016, .0014))] *= .78
        del row
    if kind in ("jacket", "uniform", "coat", "down"):
        # The side pockets' slits and the breast pocket.
        slit = front & _near(np.abs(x) - .30 * (y - 1.0), .098, .0022) & (y > .93) & (y < 1.08)
        tone[slit] *= .55
    if kind == "uniform":
        flap = front & (_near(np.abs(x), .088, .050)) & (_near(y, 1.335, .0018) | (_near(y, 1.300, .0016)))
        tone[flap] *= .70
    if spec.get("belt") and "trousers" in is_:
        belt = is_["trousers"] & (h[:, 1] > 1.000)
        paint[belt] = P["dark"]
        buckle = belt & (np.abs(h[:, 0]) < .022) & (h[:, 2] > 0) & (h[:, 1] > 1.004)
        paint[buckle] = P["metal"]
    if kind == "check":
        g = np.minimum(np.abs((x / .034) % 1 - .5), np.abs((y / .034) % 1 - .5))
        tone[t] *= np.where(g < .11, .72, np.where(g > .40, 1.12, 1.0))[t]
    if kind == "stripes":
        on = t & (((y / .036) % 1) < .42)
        paint[on] = P["shirt"]
    if kind == "print":
        spot = t & (noise(c * F(38), 31) > .30)
        paint[spot] = P["shirt"]
        spot = t & (noise(c * F(44) + 3, 33) > .52)
        tone[spot] *= .82
    if kind == "hood":
        pouch = front & (y < 1.085) & (y > .925) & (np.abs(x) < .125 - .25 * np.clip(y - .99, 0, 1))
        rim = pouch & ~((y < 1.082) & (y > .929) & (np.abs(x) < .122 - .25 * np.clip(y - .99, 0, 1)))
        tone[rim] *= .68
    if spec.get("lining"):  # an open jacket: what is under it down the middle
        wide = .030 + .16 * np.clip(y - 1.12, 0, .4) ** 1.2
        inside = front & (np.abs(x) < wide) & (y > spec["lining"])
        paint[inside] = P["shirt"]
        tone[inside] *= .92
        rim = front & _near(np.abs(x), wide + .002, .0035) & (y > spec["lining"])
        tone[rim] *= .62
    hem = t & (_near(rest["pelvis"][:, 1], spec.get("hem", .80) + .020, .0011)) & (np.abs(rest["pelvis"][:, 0]) < .24)
    tone[hem] *= .74
    for side, s in (("l", -1), ("r", 1)):
        f = rest["fore_" + side]
        cuff = t & _near(f[:, 1], .938, .0012) & (np.abs(f[:, 0] - .204 * s) < .07) & (np.abs(f[:, 2]) < .07)
        tone[cuff] *= .74
    # The trousers: seams, a belt, the pockets.
    tr = is_.get("trousers", none)
    if tr.any() and spec.get("legs", "trousers") == "trousers":
        for side, s in (("l", -1), ("r", 1)):
            for bone in ("thigh_" + side, "shin_" + side):
                q = rest[bone]
                part = tr & (np.abs(q[:, 0] - .093 * s) < .10) & (q[:, 1] < .90) & ((q[:, 1] > .50) == bone.startswith("thigh"))
                seam = part & (np.abs(q[:, 2] + .004) < .0013) & (q[:, 0] * s > .093)
                tone[seam] *= .80
                if spec.get("crease"):
                    fold = part & (np.abs(q[:, 0] - .092 * s) < .0022) & (np.abs(q[:, 2]) > .03)
                    tone[fold] *= 1.12
        belt = tr & (h[:, 1] > 1.020)
        paint[belt] = P["dark"]
        buckle = belt & (np.abs(h[:, 0]) < .018) & (h[:, 2] > 0)
        paint[buckle] = P["metal"]
        pocket = tr & (h[:, 2] > 0) & _near(np.abs(h[:, 0]) + .55 * (h[:, 1] - 1.0), .125, .0018) & (h[:, 1] > .90)
        tone[pocket] *= .70
        if spec.get("jeans"):
            fade = np.zeros(len(p), F)
            for side in ("l", "r"):
                q = rest["thigh_" + side]
                fade = np.maximum(fade, np.exp(-(((q[:, 1] - .72) / .13) ** 2)) * np.clip(q[:, 2] / .07, 0, 1) * (np.abs(q[:, 0] - (.093 if side == "r" else -.093)) < .055))
            tone[tr] *= (1 + .30 * fade + .05 * noise(p * F(170), 12))[tr]
    v = is_.get("vest", none)
    if v.any():
        hx, hy = h[:, 0], h[:, 1]
        belt = v & (_near(y, 1.085, .026) | _near(hy, .945, .026)) & (np.abs(x) < .32)
        up = v & (y > 1.085) & _near(np.abs(x), .100 - .06 * np.clip(y - 1.40, 0, 1), .026)
        for m in (belt, up):
            paint[m] = P["stripe"]
            tone[m] = .98
        mid = v & (c[:, 2] > 0) & (np.abs(x) < .0045) & (y < 1.40)
        tone[mid] *= .55
        trim = none
        del trim
    b = is_.get("bag", none)
    if b.any() and spec.get("bag") == "pack":
        lid = b & _near(c[:, 1], 1.335 + .02 * np.cos(c[:, 0] * 12), .0035)
        tone[lid] *= .55
        pocket = b & _near(c[:, 1], 1.245, .0025) & (np.abs(c[:, 0]) < .1)
        tone[pocket] *= .55
    if b.any() and spec.get("bag") in ("case", "hand"):
        for side, s in (("l", -1), ("r", 1)):
            q = rest["hand_" + side]
            seam = b & _near(q[:, 1], .655, .002) & (q[:, 1] < .7)
            tone[seam] *= .6
    ph = is_.get("phone", none)
    if ph.any():
        for side, s in (("l", -1), ("r", 1)):
            q = rest["hand_" + side]
            screen = ph & (np.abs(q[:, 1] - .815) < .068) & (np.abs(q[:, 2] - .006) < .0325) & (np.abs(q[:, 0] - .175 * s) * 1 < .03) & (q[:, 0] * s < (.180 if not spec["woman"] else .162))
            paint[screen] = P["shirt"]
            tone[screen] = 1.0
    # The weave: a little uneven everywhere but the skin.
    cloth_ = ~is_.get("skin", none) & (paint != P["eye"])
    tone[cloth_] *= (1 + .035 * noise(p * F(420), 41) + .03 * noise(p * F(60), 42))[cloth_]
    skin = paint == P["skin"]
    tone[skin] *= (1 + .025 * noise(p * F(90), 43))[skin]
    return paint, np.clip(tone, 0.2, 1.4)
