"""The people: a body, what they wear, how they stand (sculpt.py's solids).

All sizes in metres, at rest (sculpt.skeleton). Nobody's likeness: one plain
face for the men and one for the women, their proportions changed a little.
"""
import numpy as np

from sculpt import (Box, Capsule, Cut, Ellipsoid, F, Figure, Half, Join, Loft, Offset, Part, Pose, noise, rot, skeleton)

# The paints (Figure's picture keeps their numbers; a set of colours gives each its own).
PAINTS = ["skin", "hair", "top", "shirt", "trousers", "shoes", "sole", "vest", "stripe", "bag", "eye", "iris", "lips", "metal", "hat", "dark"]
P = {n: i for i, n in enumerate(PAINTS)}
SIDES = (("l", -1), ("r", 1))


class Build:
    """The body's proportions."""

    def __init__(self, woman=False, girth=1.0, belly=0.0, shoulder=None, head=1.0):
        self.woman, self.girth, self.belly, self.head = woman, girth, belly, head
        self.shoulder = shoulder or (0.150 if woman else 0.170)
        self.hip = 0.092 if woman else 0.094
        self.bones = skeleton(self.shoulder, self.hip)

    def torso(self, rows, out=0.0):
        """Rows (y, half width, front, back[, cx, cz]) by the girth and the belly, `out` further out."""
        r = []
        for row in rows:
            y, rx, f, b = row[:4]
            belly = self.belly * np.exp(-((y - 1.05) / 0.13) ** 2)
            r.append((y, rx * self.girth + out + belly * 0.35, f * self.girth + out + belly, b * self.girth + out) + tuple(row[4:]))
        return r


def head(b, hair="short", garment="skin"):
    w = 0.94 if b.woman else 1.0
    face = Loft([(1.546, .016, .012, .02, 0, .066), (1.552, .026 * w, .018, .03, 0, .062), (1.570, .044 * w, .032, .05, 0, .053), (1.592, .056 * w, .047, .06, 0, .040),
                 (1.622, .0635 * w, .062, .07, 0, .024), (1.655, .0675 * w, .068, .07, 0, .012), (1.690, .0700 * w, .080, .07, 0, .004), (1.725, .064, .078, .07),
                 (1.752, .046, .055, .06)], n=2.35, round_=.012)
    skull = Ellipsoid((0, 1.690, -.014), (.0745, .084, .096))
    n = .82 if b.woman else 1.0
    nose = Join([Capsule((0, 1.668, .082), (0, 1.622, .1035 if not b.woman else .1005), .0055 * n, .0095 * n), Ellipsoid((.0095 * n, 1.6165, .0935), (.0085 * n, .0075 * n, .011)),
                 Ellipsoid((-.0095 * n, 1.6165, .0935), (.0085 * n, .0075 * n, .011))], .008)
    chin = Ellipsoid((0, 1.560, .070), (.020 * w, .013, .015))
    lips = Ellipsoid((0, 1.5885, .0815), (.021, .0085, .0085))
    parts = [Part(garment, "head", face, .02), Part(garment, "head", skull, .035), Part(garment, "head", chin, .02)]
    brow = .0065 if b.woman else .0085
    for s in (-1, 1):
        parts.append(Part(garment, "head", Ellipsoid((.043 * s * w, 1.632, .055 if b.woman else .056), (.021, .018, .021)), .030 if b.woman else .022))
        parts.append(Part(garment, "head", Capsule((.012 * s, 1.6835, .0795), (.043 * s, 1.684, .066), brow, brow * .8), .014))
    parts.append(Part(garment, "head", nose, .010))
    parts.append(Part(garment, "head", lips, .010))
    solid = parts
    # The sockets, cut into all of the face at once.
    class Face:
        def __init__(self, ps):
            self.ps = ps

        def __call__(self, p):
            from sculpt import smin, smax
            d = self.ps[0].solid(p)
            for q in self.ps[1:]:
                d = smin(d, q.solid(p), q.k)
            for s in (-1, 1):
                d = smax(d, -Ellipsoid((.0315 * s, 1.6635, .096), (.0165, .0085, .0200))(p), .014)
            return d
    out = [Part(garment, "head", Face(solid), .02)]
    for s in (-1, 1):
        ear = Cut(Ellipsoid((.0755 * s, 1.652, -.006), (.0075, .0300, .0175), rot(x=8, y=18 * s)), Ellipsoid((.0835 * s, 1.655, -.002), (.0055, .018, .010)), .004)
        out.append(Part(garment, "head", ear, .006))
    neck = .050 if b.woman else .058
    out.append(Part(garment, "neck", Loft([(1.42, neck * 1.15, neck, neck * 1.1, 0, -.022), (1.50, neck, neck * .92, neck, 0, -.018), (1.56, neck * .98, neck * .95, neck, 0, -.010),
                                           (1.62, neck * .95, neck * .9, neck, 0, -.006)], n=2.1, round_=.01), .025))
    return out


def under(solid, hat):
    """The hair without what a hat presses down."""
    return Cut(solid, Half((0, 1.716, 0), (0, 1, 0)), .004) if hat else solid


def hair_short(b, hat=False):
    cap = under(Ellipsoid((0, 1.6950, -.0130), (.0895, .0930, .1060)), hat)
    face = Box((0, 1.628, .094), (.0600, .0960, .074), .036)
    solid = Cut(cap, face, .010)
    solid = Cut(solid, Half((0, 1.610, -.09), (0, -1, -.18)), .012)
    for s in (-1, 1):
        solid = Cut(solid, Ellipsoid((.083 * s, 1.640, .000), (.02, .041, .027)), .008)
        solid = Cut(solid, Box((.075 * s, 1.60, .02), (.03, .035, .035), .012), .008)
    return [Part("hair", "head", solid, .01)]


def hair_long(b, tail=False, hat=False):
    cap = under(Ellipsoid((0, 1.6945, -.0140), (.0900, .0955, .1090)), hat)
    face = Box((0, 1.622, .096), (.0540, .1010, .074), .040)
    parts = [Part("hair", "head", Cut(cap, face, .012), .02)]
    if tail:
        knot = Ellipsoid((0, 1.700, -.118), (.030, .030, .030))
        lock = Loft([(1.50, .010, .008, .010, 0, -.150), (1.55, .024, .018, .020, 0, -.150), (1.63, .027, .022, .024, 0, -.146), (1.70, .020, .018, .02, 0, -.128)], round_=.004)
        parts += [Part("hair", "head", knot, .02), Part("hair", "head", lock, .02)]
    else:
        back = Loft([(1.455, .070, .010, .020, 0, -.082), (1.50, .088, .020, .030, 0, -.075), (1.58, .092, .036, .042, 0, -.060), (1.66, .086, .040, .050, 0, -.045), (1.72, .07, .04, .045, 0, -.04)],
                    n=2.4, round_=.006)
        parts.append(Part("hair", "head", back, .03))
        for s in (-1, 1):
            lock = Loft([(1.480, .010, .016, .020, .072 * s, -.022), (1.55, .017, .026, .030, .074 * s, -.018), (1.64, .015, .036, .036, .073 * s, -.012), (1.70, .012, .03, .03, .066 * s, -.01)], round_=.004)
            parts.append(Part("hair", "head", lock, .025))
    return parts


def hair_bun(b, hat=False):
    cap = under(Ellipsoid((0, 1.6945, -.0140), (.0895, .0945, .1085)), hat)
    face = Box((0, 1.622, .096), (.0550, .1005, .074), .040)
    solid = Cut(Cut(cap, face, .012), Half((0, 1.600, -.09), (0, -1, -.2)), .012)
    for s in (-1, 1):
        solid = Cut(solid, Ellipsoid((.083 * s, 1.640, .000), (.02, .036, .022)), .008)
    knot = Ellipsoid((0, 1.660 if hat else 1.722, -.122), (.036, .030 if hat else .034, .032))
    return [Part("hair", "head", solid, .02), Part("hair", "head", knot, .012)]


def cap_visor(b, garment="hat"):
    dome = Cut(Ellipsoid((0, 1.706, -.012), (.0885, .0905, .1070)), Half((0, 1.709, 0), (0, -1, .06)), .006)
    band = Loft([(1.702, .0885, .1050, .1020, 0, -.010), (1.728, .0880, .1040, .1020, 0, -.010)], n=2.1, round_=.004)
    visor = Cut(Ellipsoid((0, 1.718, .092), (.0720, .020, .0800), rot(x=-15)), Ellipsoid((0, 1.699, .086), (.090, .020, .105), rot(x=-15)), .003)
    visor = Cut(visor, Half((0, 0, .070), (0, 0, -1)), .004)
    return [Part(garment, "head", dome, .004), Part(garment, "head", band, .006), Part(garment, "head", visor, .010)]


def cap_flat(b, garment="hat"):
    """A flat cap."""
    crown = Ellipsoid((0, 1.742, .008), (.0980, .034, .1270), rot(x=-9))
    band = Loft([(1.700, .0865, .1030, .1010, 0, -.010), (1.740, .0880, .1060, .1020, 0, -.010)], n=2.1, round_=.006)
    visor = Ellipsoid((0, 1.708, .108), (.060, .0055, .040), rot(x=-20))
    return [Part(garment, "head", crown, .02), Part(garment, "head", band, .012), Part(garment, "head", visor, .010)]


def hat_knit(b, garment="hat", bobble=False):
    dome = Cut(Ellipsoid((0, 1.702, -.016), (.0900, .1030, .1090)), Half((0, 1.695, 0), (0, -1, .14)), .010)
    fold = Loft([(1.683, .0905, .1080, .1080, 0, -.014), (1.700, .0945, .1120, .1110, 0, -.014), (1.722, .0935, .1100, .1100, 0, -.014)], n=2.1, round_=.010)
    fold.axis = (np.array([0, 1.70, 0.0]) - rot(x=-7).T @ np.array([0, 1.70, 0.0]) * 0, np.eye(3))
    fold.axis = None
    parts = [Part(garment, "head", dome, .01), Part(garment, "head", fold, .004)]
    if bobble:
        parts.append(Part(garment, "head", Ellipsoid((0, 1.815, -.02), (.028, .026, .028)), .006))
    return parts


def hat_ushanka(b, garment="hat"):
    crown = Loft([(1.700, .0960, .1100, .1130, 0, -.014), (1.76, .0970, .1110, .1130, 0, -.014), (1.800, .0800, .0900, .0950, 0, -.014), (1.812, .05, .06, .06, 0, -.014)], n=2.4, round_=.012)
    flap = Loft([(1.698, .080, .012, .016, 0, .092), (1.725, .084, .014, .016, 0, .092), (1.755, .078, .012, .016, 0, .092)], n=2.6, round_=.010)
    parts = [Part(garment, "head", crown, .02), Part(garment, "head", flap, .012)]
    for s in (-1, 1):
        ear = Loft([(1.612, .010, .028, .030, .083 * s, -.006), (1.65, .016, .042, .046, .088 * s, -.008), (1.72, .014, .046, .056, .090 * s, -.008)], n=2.4, round_=.010)
        parts.append(Part(garment, "head", ear, .02))
    # The flap behind, from ear to ear.
    back = Loft([(1.612, .080, .100, .104, 0, -.008), (1.66, .092, .110, .116, 0, -.012), (1.73, .096, .112, .120, 0, -.014)], n=2.3, round_=.012)
    back = Cut(back, Half((0, 0, -.016), (0, 0, 1)), .012)
    parts.append(Part(garment, "head", back, .02))
    return parts


def scarf(b, garment="hat"):
    ring = Loft([(1.462, .092, .088, .086, 0, -.012), (1.492, .098, .096, .092, 0, -.010), (1.528, .086, .084, .084, 0, -.006), (1.545, .074, .072, .074, 0, -.004)], n=2.1, round_=.014)
    end = Loft([(1.22, .034, .010, .014, .045, .136), (1.33, .032, .012, .014, .040, .132), (1.44, .028, .014, .016, .030, .106), (1.50, .02, .014, .016, .02, .082)], n=2.8, round_=.006)
    return [Part(garment, "neck", ring, .02), Part(garment, "chest", end, .012)]


def hands(b, curl=(18, 18), show=(True, True), garment="skin", fat=1.0):
    parts = []
    k = (.90 if b.woman else 1.0) * fat
    for (side, s), c, on in zip(SIDES, curl, show):
        if not on:
            continue
        x = (b.shoulder + .026) * s
        bone = "hand_" + side
        palm = Box((x, .855, .002), (.0145 * k, .046, .0405 * k), .0135 * k)
        wrist = Loft([(.875, .0195 * k, .029 * k, .027 * k, x, 0), (.94, .024 * k, .029 * k, .028 * k, x, -.002)], round_=.006)
        parts += [Part(garment, bone, palm, .012), Part(garment, bone, wrist, .018)]
        inward = -s
        for i, (z, long, r) in enumerate(((.0300, .070, .0086), (.0102, .078, .0090), (-.0098, .072, .0086), (-.0280, .058, .0078))):
            a = np.radians(c * (1 + .12 * i))
            p0 = np.array([x, .818, z * k])
            d1 = np.array([inward * np.sin(a * .7), -np.cos(a * .7), 0.0])
            d2 = np.array([inward * np.sin(a * 2.0), -np.cos(a * 2.0), 0.0])
            d3 = np.array([inward * np.sin(a * 3.0), -np.cos(a * 3.0), 0.0])
            p1, p2 = p0 + d1 * long * .48, p0 + d1 * long * .48 + d2 * long * .30
            p3 = p2 + d3 * long * .22
            finger = Join([Capsule(p0, p1, r * k * 1.05, r * k), Capsule(p1, p2, r * k, r * k * .95), Capsule(p2, p3, r * k * .95, r * k * .8)], .004)
            parts.append(Part(garment, bone, finger, .004))
        a = np.radians(c)
        t0, t1 = np.array([x + inward * .004, .878, .026 * k]), np.array([x + inward * .014, .838, .052 * k])
        t2 = t1 + np.array([inward * np.sin(a) * .5, -np.cos(a) * .95, .22]) * .034
        parts.append(Part(garment, bone, Join([Capsule(t0, t1, .0135 * k, .0110 * k), Capsule(t1, t2, .0108 * k, .0088 * k)], .005), .010))
    return parts


def shoes(b, kind="shoe"):
    parts = []
    k = .90 if b.woman else 1.0
    high = {"shoe": .0, "sneaker": .006, "winter": .0, "boot": .10, "tall": .24}[kind]
    for side, s in SIDES:
        x = b.hip * .98 * s
        turn = rot(y=7 * s)
        lie = np.array([[1, 0, 0], [0, 0, 1], [0, 1, 0.0]]) @ turn.T
        origin = np.array([x, 0, 0.0])
        fat = 1.10 if kind in ("winter", "boot", "tall") else 1.04 if kind == "sneaker" else 1.0
        upper = Loft([(-.082 * k, .010, .020, .02, 0, .035), (-.074 * k, .024 * fat, .046, .03, 0, .035), (-.045 * k, .0345 * fat, .062, .035, 0, .035), (.000, .0365 * fat, .064, .035, 0, .035),
                      (.045 * k, .0385 * fat, .052, .035, 0, .035), (.090 * k, .0440 * fat, .034 * fat, .035, 0, .035), (.140 * k, .0455 * fat, .020 * fat, .035, 0, .035),
                      (.180 * k, .0360 * fat, .012 * fat, .032, 0, .033), (.200 * k, .016, .006, .02, 0, .030)], n=2.3, round_=.006, axis=(origin, lie))
        upper = Cut(upper, Half((0, .012, 0), (0, -1, 0)), .002)
        low = high < .05
        ankle = Loft([(.05, .033 * fat, .036 * fat, .042 * fat, x, -.022), (.085, .033 * fat, .036 * fat, .040 * fat, x, -.020), (.100, .032 * fat, .035 * fat, .038 * fat, x, -.018)] if low else
                     [(.05, .036 * fat, .040 * fat, .046 * fat, x, -.022), (.10 + high * .6, .042 * fat, .043 * fat, .050 * fat, x, -.018), (.112 + high, .045 * fat, .046 * fat, .053 * fat, x, -.014)], round_=.005)
        parts += [Part("shoes", "foot_" + side, upper, .02), Part("shoes", "foot_" + side if high < .05 else "shin_" + side, ankle, .03)]
        g = .004 if kind in ("shoe", "sneaker") else .006
        sole = Loft([(-.085 * k, .014, .02, .03, 0, 0), (-.076 * k, .027 * fat + g, .022, .03, 0, 0), (-.04 * k, .0345 * fat + g, .022, .03, 0, 0), (.02 * k, .0330 * fat + g, .020, .03, 0, 0),
                     (.09 * k, .0450 * fat + g, .018, .03, 0, 0), (.145 * k, .0465 * fat + g, .018, .03, 0, 0), (.186 * k, .0365 * fat + g, .018, .03, 0, 0), (.206 * k, .018 + g, .018, .03, 0, 0)],
                    n=6, round_=.003, axis=(origin, lie))
        sole = Cut(sole, Half((0, .0005, 0), (0, -1, 0)), .001)
        parts.append(Part("sole", "foot_" + side, sole, .004))
    return parts


def waist(solid, y):
    return Cut(solid, Half((0, y, 0), (0, 1, 0)), .003)


def trousers(b, tight=0.0, garment="trousers", short=False, belt=False, under=1.0):
    """`belt`: over a shirt tucked in; otherwise they end `under` a top."""
    w = b.woman
    t = tight
    if w:
        hips = b.torso([(.80, .160, .098, .118), (.90, .172, .102, .124), (.98, .164, .100, .112), (1.06, .140, .094, .092)])
    else:
        hips = b.torso([(.80, .158, .098, .112), (.90, .166, .104, .122), (.98, .163, .106, .112), (1.06, .156, .104, .098)])
    if belt:
        hips = [r[:1] + tuple(v + (.012 if r[0] > .95 else .006) for v in r[1:4]) + r[4:] for r in hips]
    parts = [Part(garment, "pelvis", waist(Loft(hips, n=2.5, round_=.02), 1.030 if belt else under), .05)]
    g = b.girth
    for side, s in SIDES:
        x = b.hip * s
        thigh = [(.455, .030, .034, .030, x * .98, .004), (.475, .052 - t, .056 - t, .054 - t, x * .98, .004), (.50, .0625 - t, .065 - t, .064 - t, x * .98, .004), (.56, .068 - t, .071 - t, .070 - t, x * .99, .004), (.68, .077 - t * .8, .080 - t, .082 - t * .8, x, .002),
                 (.80, .083 * g - t * .4, .086 * g - t * .4, .092 * g - t * .4, x * .97, 0), (.90, .074 * g, .084 * g, .098 * g, x * .93, 0), (.97, .055 * g, .07 * g, .08 * g, x * .90, 0)]
        shin = [(.075, .056 - t * 1.3, .062 - t * 1.3, .062 - t * 1.2, x * .98, -.010), (.12, .055 - t * 1.4, .057 - t * 1.4, .061 - t * 1.2, x * .98, -.010), (.25, .057 - t * 1.2, .054 - t * 1.1, .066 - t, x * .98, -.008),
                (.38, .061 - t, .057 - t, .073 - t * .9, x * .98, -.004), (.50, .0625 - t, .065 - t, .064 - t, x * .98, .004), (.525, .052 - t, .056 - t, .054 - t, x * .98, .004), (.545, .030, .034, .030, x * .98, .004)]
        if short:
            thigh = [(.53, .083, .086, .086, x * .99, .004)] + [r for r in thigh if r[0] > .6]
        parts.append(Part(garment, "thigh_" + side, waist(Loft(thigh, n=2.15, round_=.012), under + .01), .045))
        if not short:
            parts.append(Part(garment, "shin_" + side, Loft(shin, n=2.1, round_=.004), .022))
    return parts


def legs(b, garment="skin", grow=0.0):
    """Bare legs (or stockings)."""
    parts = []
    k = .92 if b.woman else 1.0
    for side, s in SIDES:
        x = b.hip * s
        parts.append(Part(garment, "thigh_" + side, Loft([(.47, .050 * k + grow, .053 * k + grow, .050 * k + grow, x * .98, .004), (.56, .056 * k + grow, .060 * k + grow, .058 * k + grow, x, .004),
                                                         (.70, .070 * k + grow, .073 * k + grow, .074 * k + grow, x, .002), (.85, .08 * k + grow, .08 * k + grow, .085 * k + grow, x, 0)], n=2.05, round_=.02), .03))
        parts.append(Part(garment, "shin_" + side, Loft([(.07, .031 * k + grow, .036 * k + grow, .036 * k + grow, x * .98, -.014), (.13, .032 * k + grow, .035 * k + grow, .038 * k + grow, x * .98, -.014), (.25, .042 * k + grow, .040 * k + grow, .053 * k + grow, x * .98, -.012),
                                                        (.35, .048 * k + grow, .044 * k + grow, .064 * k + grow, x * .98, -.008), (.46, .046 * k + grow, .048 * k + grow, .050 * k + grow, x * .98, .002), (.53, .044 * k + grow, .046 * k + grow, .046 * k + grow, x * .98, .004)],
                                                       n=2.05, round_=.02), .03))
    return parts


CHEST_MAN = [(1.05, .158, .110, .102), (1.15, .163, .112, .106), (1.25, .175, .118, .116, 0, 0), (1.34, .182, .117, .121, 0, -.002), (1.41, .164, .098, .110, 0, -.006), (1.455, .118, .074, .088, 0, -.012),
             (1.490, .078, .060, .072, 0, -.016), (1.505, .066, .054, .066, 0, -.017)]
HIPS_MAN = [(.80, .164, .106, .118), (.90, .169, .110, .125), (1.0, .165, .112, .114), (1.10, .160, .111, .103), (1.16, .160, .110, .102)]
CHEST_WOMAN = [(1.05, .128, .090, .084), (1.13, .130, .096, .088), (1.22, .143, .116, .098), (1.285, .153, .134, .104), (1.35, .154, .118, .106, 0, -.002), (1.41, .140, .090, .098, 0, -.006), (1.455, .102, .068, .080, 0, -.012),
               (1.490, .068, .054, .066, 0, -.016), (1.505, .058, .048, .060, 0, -.017)]
HIPS_WOMAN = [(.80, .172, .106, .124), (.90, .178, .108, .128), (.98, .165, .104, .112), (1.06, .140, .094, .092), (1.13, .132, .092, .086), (1.16, .132, .092, .086)]


def top(b, garment="top", hem=.80, out=0.0, sleeve="long", arm=0.0, collar=0.0, k=.05, square=2.35, open_neck=0.0, loose=.010):
    """A shirt, a jacket, a coat: the trunk down to `hem`, sleeves long, short or none."""
    chest, hips = (CHEST_WOMAN, HIPS_WOMAN) if b.woman else (CHEST_MAN, HIPS_MAN)
    hips = [r for r in hips if r[0] >= hem - 1e-6]
    if hem < hips[0][0] - 1e-6:  # a coat: down over the thighs
        base = (HIPS_WOMAN if b.woman else HIPS_MAN)[0]
        hips = [(hem, base[1] * 1.05, base[2] * 1.10, base[3] * 1.06)] + hips
    elif hips[0][0] > hem + 1e-3:
        first = hips[0]
        hips = [(hem,) + first[1:]] + hips
    loose = max(loose - out, 0) if hem < .95 else 0
    hips = [r[:1] + tuple(v + loose * np.clip((1.12 - r[0]) / .12, 0, 1) for v in r[1:4]) + r[4:] for r in hips]
    parts = [Part(garment, "pelvis", Loft(b.torso(hips, out), n=square, round_=.007), .07),
             Part(garment, "chest", Loft(b.torso(chest, out), n=square, round_=.010), .07)]
    if open_neck:
        cut = Ellipsoid((0, 1.505, .050), (.062 + open_neck * .3, .045 + open_neck, .070))
        parts[1].solid = Cut(parts[1].solid, cut, .006)
    a, fat = arm + out * .8, (.90 if b.woman else 1.0) * (1 + (b.girth - 1) * .5)
    for side, s in SIDES:
        x = b.shoulder * s
        parts.append(Part(garment, "arm_" + side, Ellipsoid((x * .95, 1.408, -.014), (.050 * fat + a, .054 * fat + a, .056 * fat + a)), .05))
        if sleeve is None:
            continue
        x2 = (b.shoulder + .020) * s
        x3 = (b.shoulder + .026) * s
        if sleeve == "short":
            up = [(1.225, .058 * fat + a, .062 * fat + a, .062 * fat + a, x * 1.06, -.018), (1.30, .056 * fat + a, .060 * fat + a, .060 * fat + a, x * 1.03, -.017), (1.43, .050 * fat + a, .056 * fat + a, .056 * fat + a, x, -.014)]
            parts.append(Part(garment, "arm_" + side, Loft(up, n=2.1, round_=.004), .04))
            continue
        up = [(1.105, .022, .024, .024, x2, -.022), (1.125, .036 * fat + a, .038 * fat + a, .038 * fat + a, x2, -.022), (1.15, .0420 * fat + a, .0445 * fat + a, .0440 * fat + a, x2, -.022), (1.22, .045 * fat + a, .048 * fat + a, .048 * fat + a, x * .6 + x2 * .4, -.020), (1.33, .048 * fat + a, .053 * fat + a, .053 * fat + a, x, -.016),
              (1.42, .044 * fat + a, .050 * fat + a, .050 * fat + a, x, -.014)]
        low = [(.905, .029 * fat + a, .035 * fat + a, .033 * fat + a, x3, -.004), (.93, .031 * fat + a, .036 * fat + a, .035 * fat + a, x3, -.006), (1.04, .038 * fat + a, .041 * fat + a, .041 * fat + a, x2 * .4 + x3 * .6, -.014),
               (1.13, .0415 * fat + a, .0445 * fat + a, .0440 * fat + a, x2, -.021), (1.15, .0420 * fat + a, .0445 * fat + a, .0440 * fat + a, x2, -.022), (1.175, .036 * fat + a, .038 * fat + a, .038 * fat + a, x2, -.022), (1.195, .022, .024, .024, x2, -.022)]
        parts.append(Part(garment, "arm_" + side, Loft(up, n=2.1, round_=.012), .045))
        parts.append(Part(garment, "fore_" + side, Loft(low, n=2.1, round_=.005), .018))
    if collar:
        neck = .050 if b.woman else .058
        r = neck + .012 + out * .5
        ring = Loft([(1.462, r + .024, r + .016, r + .016, 0, -.018), (1.49, r + .010, r + .008, r + .006, 0, -.017), (1.49 + collar, r + .005, r + .006, r + .002, 0, -.012)], n=2.1, round_=.004)
        hole = Loft([(1.40, neck + .004, neck + .002, neck + .002, 0, -.02), (1.6, neck + .006, neck + .010, neck + .004, 0, -.008)], n=2.1, round_=.001)
        lean = Half((0, 1.49 + collar * .55, .07), (0, .8, .42))  # lower in front
        parts.append(Part(garment, "neck", Cut(Cut(ring, hole, .003), lean, .004), .016))
    return parts


def arms(b, garment="skin"):
    """Bare forearms and elbows under short sleeves."""
    parts = []
    k = .84 if b.woman else 1.0
    for side, s in SIDES:
        x, x2, x3 = b.shoulder * s, (b.shoulder + .020) * s, (b.shoulder + .026) * s
        parts.append(Part(garment, "arm_" + side, Loft([(1.13, .036 * k, .038 * k, .038 * k, x2, -.022), (1.22, .040 * k, .044 * k, .042 * k, x * .6 + x2 * .4, -.020), (1.33, .044 * k, .050 * k, .046 * k, x, -.016), (1.42, .044 * k, .05 * k, .05 * k, x, -.014)], n=2.05, round_=.014), .03))
        parts.append(Part(garment, "fore_" + side, Loft([(.895, .021 * k, .028 * k, .026 * k, x3, -.003), (.95, .026 * k, .031 * k, .030 * k, x3, -.006), (1.06, .037 * k, .040 * k, .038 * k, x2 * .4 + x3 * .6, -.015), (1.14, .037 * k, .040 * k, .039 * k, x2, -.021), (1.17, .035 * k, .038 * k, .038 * k, x2, -.022)],
                                                       n=2.05, round_=.012), .03))
    return parts


def vest(b, out):
    """The hi-vis vest over what is worn: the trunk's shell without the arms."""
    parts = top(b, "vest", hem=.86, out=out, sleeve=None)[:2]
    holes = []
    for s in (-1, 1):
        # The armholes: all of the shoulder beyond a line from the neck's side to under the arm.
        holes.append(Capsule((s * (b.shoulder + .055), 1.52, -.012), (s * (b.shoulder + .040), 1.270, -.012), .092, .050))
    neckline = Join([Ellipsoid((0, 1.525, -.005), (.092, .068, .100)), Capsule((0, 1.49, .075), (0, 1.350, .135), .062, .006)], .012)
    body = parts[1].solid
    for h in holes:
        body = Cut(body, h, .005)
    parts[1].solid = Cut(body, neckline, .005)
    parts[0].k = parts[1].k = .05
    return parts


def skirt(b, hem=.52, wide=1.0, under=None):
    """`under`: cut off there under a loose top; none: over a shirt tucked in."""
    rows = [(hem, .185 * wide, .140 * wide, .150 * wide), (.70, .182, .126, .140), (.82, .176, .112, .130), (.92, .176, .108, .127), (1.0, .160, .102, .110), (1.08, .138, .094, .092)]
    return [Part("trousers", "pelvis", waist(Loft(b.torso(rows, .019 if under is None else .004), n=2.15, round_=.005), under or 1.045), .04)]


def backpack(b, out=0.0, garment="bag"):
    body = Join([Box((0, 1.235, -.195 - out), (.135, .195, .070), .045), Box((0, 1.165, -.262 - out), (.105, .100, .030), .022)], .012)
    parts = [Part(garment, "chest", body, .01)]
    straps = "strap"
    for s in (-1, 1):
        parts.append(Part(straps, "chest", StrapOver(b, s * .098, out), .006))
    return parts


class StrapOver:
    """A strap over a shoulder down the front to under the arm: the trunk's own surface a little out, a band of it."""

    def __init__(self, b, x, out):
        chest = CHEST_WOMAN if b.woman else CHEST_MAN
        self.s = Loft(b.torso(chest, out + .011), n=2.35, round_=.01)
        self.x, self.b = x, b

    def __call__(self, p):
        d = self.s(p)
        y = p[:, 1]
        bend = self.x * (1 + .34 * np.clip((1.36 - y) / .16, 0, 1) ** 2)
        band = np.abs(p[:, 0] - bend) - .019
        low = 1.17 - y
        return np.maximum(np.maximum(np.maximum(d, band), low), -(d + .020))


def bag_hand(b, side="r", kind="case", garment="bag"):
    s = 1 if side == "r" else -1
    x = (b.shoulder + .030) * s
    if kind == "case":  # a sports bag / a shopping bag
        solid = Join([Box((x, .575, 0), (.085, .125, .200), .035), ], .01)
        handle = Join([Capsule((x, .785, -.05), (x, .69, -.12), .007), Capsule((x, .785, .05), (x, .69, .12), .007), Capsule((x, .785, -.05), (x, .785, .05), .008)], .006)
    else:  # a handbag
        solid = Box((x, .60, 0), (.045, .100, .130), .022)
        handle = Join([Capsule((x, .790, -.03), (x, .69, -.09), .006), Capsule((x, .790, .03), (x, .69, .09), .006), Capsule((x, .790, -.03), (x, .790, .03), .007)], .006)
    return [Part(garment, "hand_" + side, Join([solid, handle], .008), .004)]


def bag_shoulder(b, side="l", out=0.0, garment="bag"):
    s = 1 if side == "r" else -1
    x = (.205 + out + (b.girth - 1) * .15) * s
    solid = Box((x, .93, .01), (.040, .095, .130), .022)
    return [Part(garment, "pelvis", solid, .01), Part("strap", "chest", ShoulderStrap(b, s, out), .004)]


class ShoulderStrap:
    def __init__(self, b, s, out):
        chest = CHEST_WOMAN if b.woman else CHEST_MAN
        self.s = Loft(b.torso(chest, out + .010), n=2.35, round_=.01)
        self.side = s
        self.x = b.shoulder * .72 * s

    def __call__(self, p):
        d = self.s(p)
        band = np.abs(p[:, 0] - self.x) - .014
        return np.maximum(np.maximum(d, band), -(d + .018))


def phone(b, side="r"):
    s = 1 if side == "r" else -1
    x = (b.shoulder + .026) * s
    return [Part("phone", "hand_" + side, Box((x - .024 * s, .815, .006), (.0045, .076, .037), .004), .002)]


# --- the folds --------------------------------------------------------------
def cloth(amount=.004, size=.05, long=3.0, seed=3):
    """Soft drapery: longer along the body than across it."""

    def f(p, rest, fig):
        q = rest.get("chest")
        if q is None:
            q = p
        d = noise(q * np.array([1 / size, 1 / (size * long), 1 / size], F), seed)
        e = noise(q * np.array([2.2 / size, 2.0 / (size * long), 2.2 / size], F) + 7, seed + 5)
        return amount * (d + .5 * e)

    return f


def pleats(amount, size, long, seed):
    """A skirt's folds: none at the waist, deep at the hem."""
    f = cloth(amount, size, long, seed)
    return lambda p, rest, fig: f(p, rest, fig) * np.clip((.98 - p[:, 1]) / .25, .08, 1)


def crumple(q, seed, pitch, slant):
    """Folds that run round a limb, broken up: sharp below, soft above, come and go."""
    bent = q[:, 1] + slant * q[:, 2] + .5 * pitch * noise(q * F(.55 / pitch), seed) + .25 * pitch * noise(q * F(1.3 / pitch), seed + 1)
    wave = np.sin(bent * (2 * np.pi / pitch))
    wave = np.sign(wave) * np.abs(wave) ** .8 - .25 * np.sin(bent * (4 * np.pi / pitch) + 1)
    there = np.clip(.45 + .9 * noise(q * F(.42 / pitch), seed + 2), 0, 1)
    return wave * there


def sleeves(b, amount=.006, seed=9, pitch=.040):
    """Folds round the elbows, the shoulders' pits and the cuffs."""

    def f(p, rest, fig):
        out = np.zeros(len(p), F)
        for side, s in SIDES:
            for bone, y0, reach, k in (("arm_" + side, 1.16, .075, 1.0), ("fore_" + side, 1.12, .075, .9), ("fore_" + side, .945, .045, .8), ("arm_" + side, 1.34, .06, .5)):
                q = rest.get(bone)
                if q is None:
                    continue
                x = b.shoulder * s
                on = np.flatnonzero((np.abs(q[:, 1] - y0) < 2.4 * reach) & (np.abs(q[:, 0] - x * 1.08) < .11) & (np.abs(q[:, 2] + .015) < .12))
                if not len(on):
                    continue
                r = q[on]
                near = np.exp(-((r[:, 1] - y0) / reach) ** 2)
                # Deeper on the inside of the elbow, where the cloth is pressed together.
                inner = .65 + .5 * np.clip(r[:, 2] / .05, -1, 1)
                out[on] += k * amount * near * inner * crumple(r, seed + (3 if s > 0 else 0), pitch, .35 if y0 < 1.3 else -.35)
        return out

    return f


def legs_folds(b, amount=.005, seed=11, pitch=.050):
    def f(p, rest, fig):
        out = np.zeros(len(p), F)
        for side, s in SIDES:
            for bone, y0, reach, k in (("thigh_" + side, .55, .07, .8), ("shin_" + side, .44, .07, .8), ("shin_" + side, .115, .055, 1.5), ("thigh_" + side, .85, .06, .7)):
                q = rest.get(bone)
                if q is None:
                    continue
                on = np.flatnonzero((np.abs(q[:, 1] - y0) < 2.4 * reach) & (np.abs(q[:, 0] - b.hip * s) < .12) & (np.abs(q[:, 2]) < .14))
                if not len(on):
                    continue
                r = q[on]
                near = np.exp(-((r[:, 1] - y0) / reach) ** 2)
                inner = 1.0 if y0 < .2 else .65 + .5 * np.clip(-r[:, 2] / .06, -1, 1)
                out[on] += k * amount * near * inner * crumple(r, seed + (3 if s > 0 else 0), pitch, .45 if y0 < .8 else -.45)
        return out

    return f


def quilt(amount=.010, pitch=.075):
    """A down jacket: pads between level seams."""

    def f(p, rest, fig):
        q = rest["chest"]
        y = q[:, 1]
        for side in ("l", "r"):  # on the sleeves along the arm
            for bone in ("arm_" + side, "fore_" + side):
                r = rest.get(bone)
                if r is None:
                    continue
                s = -1 if side == "l" else 1
                d = np.sqrt((r[:, 0] - .19 * s) ** 2 + (r[:, 2] + .015) ** 2)
                on = (d < .082) & (r[:, 1] < (1.40 if bone.startswith("arm") else 1.15)) & (r[:, 1] > (1.15 if bone.startswith("arm") else .88))
                y = np.where(on, r[:, 1], y)
        seam = np.abs(np.sin(np.pi * y / pitch))
        return amount * (np.sqrt(seam) - .75) + .003 * noise(q * np.array([30, 9, 30], F), 4)

    return f


def together(*fs):
    return lambda p, rest, fig: sum(f(p, rest, fig) for f in fs)


def knit(amount=.0016, pitch=.011):
    def f(p, rest, fig):
        q = rest["head"]
        a = np.arctan2(q[:, 0], q[:, 2] + .014)
        return amount * np.sin(a * (2 * np.pi * .09 / pitch))

    return f


def strands(amount=.0022):
    def f(p, rest, fig):
        q = rest["head"]
        return amount * (noise(q * np.array([130, 26, 60], F), 21) + .6 * noise(q * np.array([260, 40, 120], F), 22)) + .003 * noise(q * F(45), 23)

    return f
