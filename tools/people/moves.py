"""How the figures move: clips of the skeleton (sculpt.py), worked out from
formulas as the figures are; nobody's capture, nobody's animation.

A figure is one mesh in the pose it was made in, and each clip is what the
bones do over time. The feet stay where they stand (the legs are bent to
them), a hand in a pocket stays in it, a phone at the ear.
"""
import numpy as np

from sculpt import Pose, rot


def unit(v):
    return v / (np.linalg.norm(v) + 1e-12)


def turn_between(a, b, share=1.0):
    """The rotation `share` of the way from a to b."""
    return a @ about(vector(a.T @ b) * share)


def about(v):
    """The rotation about v by its length (radians)."""
    angle = np.linalg.norm(v)
    if angle < 1e-9:
        return np.eye(3)
    x, y, z = v / angle
    k = np.array([[0, -z, y], [z, 0, -x], [-y, x, 0]])
    return np.eye(3) + np.sin(angle) * k + (1 - np.cos(angle)) * (k @ k)


def vector(r):
    """about() undone."""
    angle = np.arccos(np.clip((np.trace(r) - 1) / 2, -1, 1))
    axis = np.array([r[2, 1] - r[1, 2], r[0, 2] - r[2, 0], r[1, 0] - r[0, 1]])
    if angle < 1e-6:
        return axis / 2
    return axis / np.linalg.norm(axis) * angle


class Rig:
    """The bones by their own turns and places beside their parents."""

    def __init__(self, pose):
        self.names = list(pose.bones)
        self.parent = {n: pose.bones[n][0] for n in self.names}
        self.turn, self.move = {}, {}
        for n in self.names:
            r, o, _ = pose.world[n]
            up = self.parent[n]
            if up is None:
                self.turn[n], self.move[n] = r.copy(), o.copy()
            else:
                pr, po, _ = pose.world[up]
                self.turn[n], self.move[n] = pr.T @ r, pr.T @ (o - po)

    def copy(self):
        out = object.__new__(Rig)
        out.names, out.parent = self.names, self.parent
        out.turn, out.move = dict(self.turn), dict(self.move)
        return out

    def world(self, n):
        up = self.parent[n]
        if up is None:
            return self.turn[n], self.move[n]
        pr, po = self.world(up)
        return pr @ self.turn[n], po + pr @ self.move[n]

    def add(self, n, x=0.0, y=0.0, z=0.0):
        """A little more of a turn, in the parent's axes."""
        self.turn[n] = rot(x, y, z) @ self.turn[n]

    def bend(self, upper, lower, end, to, facing=None):
        """The two bones bent so that `end` is at `to`, the joint between them
        the way it already points; `facing`: the end bone's own turn in the world."""
        ru, s = self.world(upper)
        rl, e = self.world(lower)
        re, w = self.world(end)
        a, b = np.linalg.norm(e - s), np.linalg.norm(w - e)
        d = np.linalg.norm(to - s)
        d = min(max(d, abs(a - b) + 1e-4), (a + b) * .9995)
        u0, u1 = unit(w - s), unit(to - s)
        pole = (e - s) - u0 * ((e - s) @ u0)
        turn = about(np.cross(u0, u1) / (np.linalg.norm(np.cross(u0, u1)) + 1e-12) * np.arccos(np.clip(u0 @ u1, -1, 1)))
        pole = unit(turn @ pole)
        along = (a * a - b * b + d * d) / (2 * d)
        e1 = s + u1 * along + pole * np.sqrt(max(a * a - along * along, 0))
        w1 = s + u1 * d

        def frame(v, side):
            v = unit(v)
            h = unit(np.cross(v, side))
            return np.stack([v, h, np.cross(v, h)], 1)

        normal0, normal1 = unit(np.cross(e - s, w - e)), unit(np.cross(e1 - s, w1 - e1))
        wu = frame(e1 - s, normal1) @ frame(e - s, normal0).T @ ru
        wl = frame(w1 - e1, normal1) @ frame(w - e, normal0).T @ rl
        pu = self.world(self.parent[upper])[0] if self.parent[upper] else np.eye(3)
        self.turn[upper] = pu.T @ wu
        self.turn[lower] = wu.T @ wl
        self.turn[end] = wl.T @ (re if facing is None else facing)


class Clip:
    def __init__(self, name, seconds, loop, rigs, stride=0.0, events=()):
        self.name, self.seconds, self.loop, self.rigs, self.stride, self.events = name, seconds, loop, rigs, stride, events


def ease(x):
    x = np.clip(x, 0, 1)
    return x * x * x * (x * (x * 6 - 15) + 10)


def hold(t, start, full, leave, end):
    """0, up to 1 between `start` and `full`, down between `leave` and `end`."""
    return ease((t - start) / (full - start)) * (1 - ease((t - leave) / (end - leave)))


def breath(t, period):
    """0..1: in quicker than out, a little rest after."""
    x = (t / period) % 1
    return ease(x / .40) * (1 - ease((x - .44) / .50))


def slow(t, seconds, seed):
    """Smooth, by chance, -1..1, the same again after `seconds`."""
    r = np.random.RandomState(seed)
    out, sum_ = 0.0, 0.0
    for k in range(1, 5):
        w = 1 / k
        out += w * np.sin(2 * np.pi * (k * t / seconds + r.rand()))
        sum_ += w
    return out / sum_ * 1.4


class Standing:
    """One who stands: what the clips below change of the pose at rest."""

    def __init__(self, pose, pocketed=(), phone=None, wide_head=0.0):
        self.rest = Rig(pose)
        self.feet = {s: self.rest.world("foot_" + s) for s in ("l", "r")}
        # The leg let go, which the weight goes to: the one bent more (+: the right).
        knee = {s: np.linalg.norm(vector(self.rest.turn["shin_" + s])) for s in ("l", "r")}
        self.free = np.sign(knee["r"] - knee["l"]) if abs(knee["r"] - knee["l"]) > .05 else np.random.RandomState(len(pocketed) + 3).choice([-1, 1])
        self.pocketed, self.phone, self.wide_head = pocketed, phone, wide_head
        self.pockets = {}
        rp, op = self.rest.world("pelvis")
        for s in pocketed:
            r, o = self.rest.world("hand_" + s)
            self.pockets[s] = rp.T @ (o - op), rp.T @ r
        self.long = {s: np.linalg.norm(self.rest.world("thigh_" + s)[1] - self.feet[s][1]) for s in ("l", "r")}

    def at(self, over=0.0, air=0.0, sway=(0, 0), yaw=0.0, nod=0.0, lean=0.0, ear=0.0, forward=0.0, arms=0.0, seed=0):
        """`over` 0..1: the weight taken to the leg let go; `air` 0..1: breathed
        in; `yaw`, `nod`: the look, degrees; `ear` 0..1: the phone taken to it;
        `forward`: the body leant; `arms`: how they swing, degrees."""
        rig = self.rest.copy()
        # The weight: the hips over that leg, their other side let down, the
        # shoulders held level.
        w = over * self.free
        rig.add("pelvis", 0, 0, 2.6 * w)
        rig.add("chest", 0, 0, -3.4 * w)
        rig.add("head", 0, 0, .8 * w)
        rig.move["pelvis"] = self.rest.move["pelvis"] + np.array([.042 * w + sway[0], -.007 * 4 * abs(over) * max(1 - over, 0), sway[1]])
        # The look: the eyes' way shared by the neck, the head, a little by the back.
        rig.add("pelvis", forward * .5, yaw * .04, 0)
        rig.add("chest", forward * .5, yaw * .16, lean * .3)
        rig.add("neck", nod * .35, yaw * .34, lean * .35)
        rig.add("head", nod * .65, yaw * .46, lean * .35)
        # The breath: the chest up and out, the shoulders with it.
        rig.add("chest", -1.1 * air, 0, 0)
        rig.add("neck", .7 * air, 0, 0)
        for s, k in (("l", -1), ("r", 1)):
            rig.add("clavicle_" + s, 0, 0, 1.3 * k * air)
            rig.add("arm_" + s, .5 * air + arms * k, 0, -.6 * k * air)
        # No higher than the legs reach, then the legs to the feet.
        most = 0.0
        for s in ("l", "r"):
            away = rig.world("thigh_" + s)[1] - self.feet[s][1]
            tall = np.sqrt(max(max(self.long.values()) ** 2 - away[0] ** 2 - away[2] ** 2, 0))
            most = max(most, away[1] - tall)
        rig.move["pelvis"][1] -= max(most, 0)
        for s in ("l", "r"):
            r, o = self.feet[s]
            rig.bend("thigh_" + s, "shin_" + s, "foot_" + s, o, r)
        for s in self.pocketed:
            rp, op = rig.world("pelvis")
            o, r = self.pockets[s]
            rig.bend("arm_" + s, "fore_" + s, "hand_" + s, op + rp @ o, rp @ r)
        if ear > 0 and self.phone:
            self.to_ear(rig, ear)
        return rig

    def to_ear(self, rig, share):
        """The hand with the phone at the ear, `share` of the way there."""
        s = self.phone
        k = 1 if s == "r" else -1
        rh, oh = rig.world("head")
        skull = np.array([.0, 1.57, 0.0])  # the head's joint in the figure at rest
        at = np.array([(.090 + self.wide_head) * k, 1.622, .034]) - skull
        up = unit(np.array([.10 * k, .80, -.50]))  # from the mouth to the ear
        x = np.array([1.0, 0, 0])
        y = -unit(up - x * (up @ x))
        hand = rh @ np.stack([x, y, np.cross(x, y)], 1)
        wrist = oh + rh @ at - hand @ np.array([-.024 * k, -.083, .010])
        # The elbow hangs, a little out and ahead.
        far = rig.copy()
        rs, os = far.world("clavicle_" + s)
        shoulder = os + rs @ far.move["arm_" + s]
        pole = unit(np.array([.75 * k, -1.0, .30]))
        a = np.linalg.norm(far.move["fore_" + s])
        b = np.linalg.norm(far.move["hand_" + s])
        d = np.linalg.norm(wrist - shoulder)
        to = unit(wrist - shoulder)
        pole = unit(pole - to * (pole @ to))
        along = (a * a - b * b + d * d) / (2 * d)
        elbow = shoulder + to * along + pole * np.sqrt(max(a * a - along * along, 0))

        def frame(v, side):
            v = unit(v)
            h = unit(side - v * (side @ v))
            return np.stack([v, h, np.cross(v, h)], 1)

        # As sculpt.reach has it: at rest the elbow's hinge is x.
        hinge = -unit(np.cross(elbow - shoulder, wrist - elbow))
        upper = frame(elbow - shoulder, hinge) @ frame(far.move["fore_" + s], x).T
        lower = frame(wrist - elbow, hinge) @ frame(far.move["hand_" + s], x).T
        # The hand's turn about the forearm: half of it is the forearm's.
        axis = unit(wrist - elbow)
        rest = lower.T @ hand
        v = vector(rest)
        along_fore = unit(far.move["hand_" + s])
        lower = lower @ about(along_fore * (v @ along_fore) * .5)
        far.turn["arm_" + s] = rs.T @ upper
        far.turn["fore_" + s] = upper.T @ lower
        far.turn["hand_" + s] = lower.T @ hand
        for n in ("arm_" + s, "fore_" + s, "hand_" + s):
            rig.turn[n] = turn_between(rig.turn[n], far.turn[n], share)


def played(name, seconds, keys, loop, make, events=()):
    """`make(t)` at evenly spaced times, the last at the end; a loop's end is its beginning."""
    rigs = [make(seconds * k / keys) for k in range(keys)]
    rigs.append(rigs[0] if loop else make(seconds))
    return Clip(name, seconds, loop, rigs, 0.0, events)


def standing(pose, seed, pocketed=(), phone=None, wide_head=0.0):
    """The clips of one who waits: breathes, changes the leg, looks about; one
    with a phone reads it, talks on it."""
    who = Standing(pose, pocketed, phone, wide_head)
    r = np.random.RandomState(seed)
    long, breaths = 16.0, 4
    per = long / breaths
    sway = lambda t, k: (.0045 * slow(t, long, seed + k), .0040 * slow(t, long, seed + k + 1))
    out = []

    def stand(t):
        return who.at(air=breath(t, per), sway=sway(t, 1), yaw=2.6 * slow(t, long, seed + 5), nod=1.4 * slow(t, long, seed + 6), over=.14 * slow(t, long, seed + 7), arms=.7 * slow(t, long, seed + 8))

    out.append(played("stand", long, 96, True, stand))

    def shift(t):
        over = hold(t, .4, 1.9, 9.2, 10.9)
        return who.at(air=breath(t, 3.8), sway=sway(t, 1), over=over, yaw=-5 * hold(t, 1.2, 2.4, 7.5, 9.0) + 2 * slow(t, long, seed + 9), nod=2 * hold(t, .3, 1.2, 1.6, 2.6), arms=1.6 * np.sin(np.pi * np.clip(t / 1.9, 0, 1)))

    out.append(played("shift", 11.4, 90, False, shift))
    for name, side in (("look_left", -1), ("look_right", 1)):
        far = 46 + 14 * r.rand()

        def look(t, side=side, far=far):
            on = hold(t, .3, 1.25, 3.6, 4.7)
            back = hold(t, 2.1, 2.7, 3.1, 3.8)  # a second glance
            return who.at(air=breath(t, 4.2), sway=sway(t, 1), yaw=side * (far * on - 11 * back), nod=-3 * on + 3 * back, lean=-1.5 * side * on, forward=1.6 * on)

        out.append(played(name, 5.0, 50, False, look))
    if phone:
        k = 1 if phone == "r" else -1
        seconds = 15.0

        def talk(t):
            on = hold(t, .2, 1.25, 13.6, 14.7)
            speaks = max(0.0, slow(t, 7.0, seed + 20))
            nod = -20 * on + 4.0 * speaks * np.sin(2 * np.pi * t / .9) * on
            return who.at(air=breath(t, 3.4), sway=sway(t, 1), over=.85 * hold(t, 5.0, 6.6, 11.0, 12.6), yaw=on * (12 * slow(t, seconds, seed + 21) - 6 * k), nod=nod, lean=5 * k * on, ear=on)

        out.append(played("talk", seconds, 120, False, talk))
    return out


def sitting(pose, seed=5):
    """The clips of the driver at the desk."""
    rest = Rig(pose)
    hands = {s: rest.world("hand_" + s) for s in ("l", "r")}
    long = 15.0

    def at(air=0.0, yaw=0.0, nod=0.0, forward=0.0, roll=0.0, right=(0, 0, 0), wrist=0.0):
        rig = rest.copy()
        rig.add("chest", -1.0 * air + forward, yaw * .14, roll)
        rig.add("neck", .6 * air + nod * .4 - forward * .4, yaw * .36, 0)
        rig.add("head", nod * .6 - forward * .5, yaw * .50, 0)
        for s, k in (("l", -1), ("r", 1)):
            rig.add("clavicle_" + s, 0, 0, 1.2 * k * air)
            r, o = hands[s]
            if s == "r":
                o, r = o + np.asarray(right, float), r @ rot(wrist, 0, 0)
            rig.bend("arm_" + s, "fore_" + s, "hand_" + s, o, r)
        return rig

    out = [played("sit", long, 90, True, lambda t: at(air=breath(t, 3.75), yaw=3 * slow(t, long, seed), nod=1.6 * slow(t, long, seed + 1), forward=.7 * slow(t, long, seed + 2), roll=.5 * slow(t, long, seed + 3)))]

    def look(t):
        left, right = hold(t, .4, 1.3, 2.7, 3.7), hold(t, 3.4, 4.4, 5.9, 7.0)
        return at(air=breath(t, 3.8), yaw=-44 * left + 48 * right, nod=-2 * (left + right), roll=0)

    out.append(played("sit_look", 7.4, 66, False, look))

    def dials(t):
        on = hold(t, .3, .9, 2.4, 3.1)
        return at(air=breath(t, 3.6), yaw=on * (10 - 20 * ease((t - 1.2) / .7)), nod=17 * on, forward=1.5 * on)

    out.append(played("sit_dials", 3.5, 36, False, dials))

    def lever(t):
        on = hold(t, .3, 1.1, 1.8, 2.8)
        return at(air=breath(t, 3.6), yaw=7 * on, nod=11 * on, forward=2.2 * on, right=(-.012 * on, .012 * np.sin(np.pi * np.clip(on, 0, 1)), .050 * on), wrist=-9 * on)

    out.append(played("sit_lever", 3.2, 32, False, lever))
    return out


HEEL, TOE = -.075, .165  # of the sole, along the foot


def planted(poses, down, clear=.012, of=.95):
    """A gait's poses round a cycle (the left foot comes down at its beginning,
    the right one at its middle) with the feet put on the ground: the one that
    stands goes back as evenly as the body goes on, about its heel, flat,
    about its toes, for `down` of the cycle; the other goes by as in the poses,
    no lower than `clear` metres in the middle. `of`: the steps this much of
    the poses' (the knees need the room). The hips are as high as the leg
    that stands holds them, its knee bent as in the pose. Gives the rigs and
    the way a cycle covers."""
    n = len(poses)
    rigs = [Rig(p) for p in poses]
    joint = np.asarray(poses[0].bones["foot_l"][1], float)
    ends = [np.array([0, -joint[1], z - joint[2]]) for z in (HEEL, TOE)]
    foot = {}  # by side: its turns and places by phase, from when it comes down
    for side, shift in (("l", 0), ("r", n // 2)):
        way = [rigs[(k + shift) % n].world("foot_" + side) for k in range(n)]
        foot[side] = [np.array([r for r, _ in way]), np.array([o for _, o in way])]

    def turned(side, at):
        """The foot's turn at a phase between the frames."""
        r = foot[side][0]
        x = (at % 1) * n
        i, f = int(x) % n, x - int(x)
        return r[i] @ about(vector(r[i].T @ r[(i + 1) % n]) * f)

    def between(side, at):
        o = foot[side][1]
        x = (at % 1) * n
        i, f = int(x) % n, x - int(x)
        return o[i] * (1 - f) + o[(i + 1) % n] * f

    def rests(side, at):
        """What it stands on, from the ankle: its heel or its toes, the lower."""
        arms = [turned(side, at) @ e for e in ends]
        k = 0 if arms[0][1] < arms[1][1] else 1
        return arms[k], TOE - HEEL if k else 0

    # The way of it, the same for both feet: from where the heel comes down to
    # where the other's does (or to the push, when that is before it).
    till = min(down, .5)
    stride = np.mean([(between(s, 0) + turned(s, 0) @ ends[0])[2] - (between(s, till) + turned(s, till) @ ends[1])[2] + TOE - HEEL for s in ("l", "r")]) / till * of
    # The heel where the poses have it, on the whole.
    first = np.mean([between(s, at)[2] + rests(s, at)[0][2] - rests(s, at)[1] + stride * at for s in ("l", "r") for at in np.linspace(0, till, 9)])

    def stands(side, at):
        """The ankle while the foot stands."""
        arm, on = rests(side, at)
        return np.array([between(side, at)[0], -arm[1], first - stride * at + on - arm[2]])

    def ankle(side, at):
        at %= 1
        if at <= down:
            return stands(side, at)
        # As in the pose, and what the ground asked of it let go of smoothly.
        s, e, long = (at - down) / (1 - down), .5 / n, 1 - down
        a, z = stands(side, down) - between(side, down), stands(side, 0) - between(side, 0)
        va = ((stands(side, down) - stands(side, down - e)) - (between(side, down + e) - between(side, down))) / e * long * .3
        vz = ((stands(side, e) - stands(side, 0)) - (between(side, 0) - between(side, -e))) / e * long * .3
        p = between(side, at) + a * (2 * s ** 3 - 3 * s * s + 1) + va * (s ** 3 - 2 * s * s + s) + z * (3 * s * s - 2 * s ** 3) + vz * (s ** 3 - s * s)
        p[0] = between(side, at)[0]
        p[1] = max(p[1], clear * np.sin(np.pi * s) - rests(side, at)[0][1])
        return p

    thigh = np.linalg.norm(np.asarray(poses[0].bones["shin_l"][1], float) - poses[0].bones["thigh_l"][1])
    shin = np.linalg.norm(joint - poses[0].bones["shin_l"][1])
    to, most, wants = [], [], []  # by frame: the ankles, how much higher the hips may be, how much they ought to
    for k, rig in enumerate(rigs):
        at = {"l": k / n, "r": (k / n + .5) % 1}
        to.append({s: ankle(s, at[s]) for s in ("l", "r")})
        room = [np.inf]
        for s in ("l", "r"):
            hip, end = (rig.world(b + s)[1] for b in ("thigh_", "foot_"))
            away = hip - to[-1][s]

            def height(length):
                return np.sqrt(max(length ** 2 - away[0] ** 2 - away[2] ** 2, 0)) - away[1]

            if at[s] <= down:
                room.append(height((thigh + shin) * .9985))
                wants.append((k / n, height(np.linalg.norm(end - hip)), .05 + ease(at[s] / .1) * (1 - ease((at[s] - down + .1) / .1))))
        most.append(min(room))

    def wave(t):
        return np.array([1] + [f(4 * np.pi * w * t) for w in (1, 2) for f in (np.cos, np.sin)])

    # Two waves a step at most over the poses' own; off the ground it goes on
    # as it was. Where the leg would not reach, it comes down there.
    t, up, weight = (np.array(v) for v in zip(*wants))
    m, most = np.array([wave(x) for x in t]), np.array(most)
    every = np.array([wave(k / n) for k in range(n)])
    pull = np.zeros(n)
    for _ in range(40):
        on = pull > 0
        g = m.T @ (m * weight[:, None]) + every[on].T @ (every[on] * pull[on][:, None]) + np.diag([0, 1, 1, 4, 4]) * .01 * n
        by = np.linalg.solve(g, m.T @ (up * weight) + every[on].T @ ((most[on] - .001) * pull[on]))
        high = every @ by
        pull[high > most] += 1
    up = high - max((high - most).max(), 0)
    high = np.array([r.move["pelvis"][1] for r in rigs]) + up
    for k, rig in enumerate(rigs):
        rig.move["pelvis"] = np.array([rig.move["pelvis"][0], high[k], rig.move["pelvis"][2]])
        for s, at in (("l", k / n), ("r", (k / n + .5) % 1)):
            if at > down:  # off the ground the knee is never quite straight
                hip = rig.world("thigh_" + s)[1]
                free = np.sin(np.pi * (at - down) / (1 - down)) ** .5
                far = (thigh + shin) * (.9985 - .0125 * free) / np.linalg.norm(to[k][s] - hip)
                to[k][s] = hip + (to[k][s] - hip) * min(far, 1)
            rig.bend("thigh_" + s, "shin_" + s, "foot_" + s, to[k][s], foot[s][0][(k - (0 if s == "l" else n // 2)) % n])
    return rigs, stride


def steps(name, rigs, stride, speed, soles):
    """A gait: rigs round a cycle; `soles`: when each foot comes down, a share of it."""
    seconds = stride / speed
    return Clip(name, seconds, True, rigs + [rigs[0]], stride, [(at * seconds, "step") for at in soles])


def quaternion(r):
    """x y z w of a rotation."""
    q = np.empty(4)
    t = np.trace(r)
    if t > 0:
        s = np.sqrt(t + 1) * 2
        q[:] = (r[2, 1] - r[1, 2]) / s, (r[0, 2] - r[2, 0]) / s, (r[1, 0] - r[0, 1]) / s, s / 4
    else:
        i = int(np.argmax(np.diag(r)))
        j, k = (i + 1) % 3, (i + 2) % 3
        s = np.sqrt(max(1 + r[i, i] - r[j, j] - r[k, k], 0)) * 2
        q[i], q[j], q[k], q[3] = s / 4, (r[j, i] + r[i, j]) / s, (r[k, i] + r[i, k]) / s, (r[k, j] - r[j, k]) / s
    return q / np.linalg.norm(q)


def pose_of(rig, bones):
    """A rig's pose for the figure's solids (sculpt.Pose)."""
    first = next(n for n, (up, _) in bones.items() if up is None)
    return Pose({n: rig.turn[n] for n in rig.names}, rig.move[first] - np.asarray(bones[first][1], float), bones)


def least(m, v):
    """The w >= 0 that brings m w nearest to v (a few unknowns): those that
    would go under nought are let go one after another, and taken back when
    they would help."""
    g, h = m.T @ m, m.T @ v
    n = len(h)
    w, on = np.zeros(n), np.zeros(n, dtype=bool)
    for _ in range(4 * n):
        pull = np.where(on, -1.0, h - g @ w)
        if pull.max() <= 1e-9 * (1 + abs(h).max()):
            break
        on[np.argmax(pull)] = True
        while on.any():
            k = np.flatnonzero(on)
            z = np.linalg.solve(g[np.ix_(k, k)] + np.eye(len(k)) * 1e-12, h[k])
            if z.min() > 0:
                w[:] = 0
                w[k] = z
                break
            # As far to it as the first of them comes to nought.
            under = z <= 0
            step = (w[k][under] / np.maximum(w[k][under] - z[under], 1e-15)).min()
            w[k] += step * (z - w[k])
            on[k[w[k] <= 1e-12]] = False
            w[~on] = 0
    return w


def fitted(figure, p, first, targets, most=4, near=.35):
    """The bones' shares of the points `p` of `figure` that bring them nearest
    to where they are in other poses (`targets`: (pose, points)); `first`: the
    shares to begin with, which the answer stays near to where nothing says
    otherwise."""
    names = list(figure.pose.bones)
    parents = [names.index(figure.pose.bones[n][0]) if figure.pose.bones[n][0] else -1 for n in names]
    beside = np.eye(len(names), dtype=bool)
    for i, up in enumerate(parents):
        if up >= 0:
            beside[i, up] = beside[up, i] = True
    # Where each bone alone would take each point, by pose.
    alone = np.stack([np.stack([pose.to_pose(n, figure.pose.to_rest(n, p)) for n in names], 1) for pose, _ in targets], 1)  # points x poses x bones x 3
    goal = np.stack([q for _, q in targets], 1)  # points x poses x 3
    out = np.zeros_like(first, dtype=float)
    for i in range(len(p)):
        may = np.flatnonzero((first[i] > 0) @ beside)
        for again in range(2):
            a = alone[i][:, may].transpose(0, 2, 1).reshape(-1, len(may))
            b = goal[i].reshape(-1)
            # A held one's place matters by itself, and that the shares make one.
            keep = near * .02 * np.sqrt(len(targets))
            m = np.concatenate([a - b[:, None], np.eye(len(may)) * keep, np.full((1, len(may)), 100.0)])
            v = np.concatenate([np.zeros(len(b)), first[i][may] * keep, [100.0]])
            w = least(m, v)
            order = np.argsort(-w)
            if (w > .01).sum() <= most:
                break
            may = np.sort(may[order[:most]])
        w[w < .01] = 0
        out[i, may] = w / w.sum()
    return out
