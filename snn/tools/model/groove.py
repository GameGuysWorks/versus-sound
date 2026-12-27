"""Genre grooves that loop and develop: the frozen SNN decides through its deviation, a per-genre grammar says where it may (numpy only).

`GrooveGen` has the interface of genre.GenreGen and is chosen with `live.py --groove loop`.  Differences:
- A phrase is 8 bars: a two-bar loop is stated, answered with a change, thinned or thickened, and broken at its end; then a new one.
- For every 16th the SNN (base network, drum head) gives a wish: how much more than its habit it wants a hit here.  The wish moves
  the genre's own onset rates (aggregates over many songs, docs/impl/groove.md; no pattern of any one song), so the skeleton stays.
- `trap` is one genre with a width: `flavor` 0 (few hats, long 808) .. 0.5 .. 1 (dense hats, more claps); `vary` says how far each
  phrase wanders from the knob by itself.  For dnb and baile the same two knobs go from plain to cut up.
- `snn` 0 .. 1 is how much of the drums and the bass the network decides.  The genre keeps its skeleton and how often each step
  sounds; at 1 it is the network's wish, hardly the dice, that says when, and which cells, figures, lanes, rolls and bass notes.
  0 plays what earlier versions played.
- `wild` 0 .. 1 takes the music away from its genre, whichever it is: where the network wants nothing a hit of the pattern is left out,
  where it wants one badly another is put in (on the network's own sixth of the 16th), and more and more bars are played afresh
  instead of repeated.  The head of the bar stays.
- With every genre weight at 0 there is no genre: rhythm, bass and lead all come from the base SNN (game music only).
- Between genres the parts change hands one after another at half-bar lines instead of being blended.
- `bloom` 0 .. 1 is the grain part: the rhythm steps back (hats, percussion, kick and snare, 808, lead, in this order) and the PAD
  chords and grains of extra.py's fused overlay come to the front.  The parts leave over two bars and come back together at a bar line.
- The lead is the base SNN's (game music) with a share of the head trained on synthetic phrases (`LEAD_GAME`).

The SNN itself is not changed: same sizes, same weights.  The heads read the spikes of both layers.
"""
import numpy as np

from model import genre as GR, snn_np as S

REST, ONSET, HOLD = S.REST, S.ONSET, S.HOLD
F32 = np.float32
LANES = GR.LANES
KICK, SNARE, CLAP, RIM, HAT, OHAT, SHAKER, PERC = (LANES.index(n) for n in
                                                   ("kick", "snare", "clap", "rim", "hat", "ohat", "shaker", "perc"))
LEAD_GAME = 0.75                              # share of the game-music readout in the lead of a genre [P]
STYLES = ("game", "minimal", "baile", "trap", "dnb")      # the order in which the parts change hands
GENRES = (*GR.STYLES, "minimal")              # the genre weights a player sets: the three the heads know, and one of rules only
GROUP_AT = {"back": 0.35, "bass": 0.5, "lead": 0.55, "perc": 0.7, "hat": 0.75}
GROUP = {KICK: "back", SNARE: "back", CLAP: "back", RIM: "perc", PERC: "perc", SHAKER: "hat", HAT: "hat", OHAT: "hat"}
PHRASE, LOOP = 128, 32                        # 16ths
GRAIN = "grain"                               # who plays a part that has stepped back
FRONT_AT = {"hat": 0.2, "perc": 0.4, "back": 0.5, "bass": 0.7, "lead": 0.85}      # how far bloom is open when a part leaves
FRONT_STEP = 0.3                              # and how much it opens at each half-bar line
FRONT = 0.5                                   # from here on the grains are in front (no kick, no snare)

# Sound of each genre on the perform cartridge (README §02): bass program, CCs of the bass, CCs of the drum part.
# heavy: the drum part's 808 (ch 11), driven, doubles the bass note: the weight and the attack that stand in for a kick.
_DRUM = {30: 110, 32: 110, 33: 110, 34: 110, 37: 0, 86: 18, 87: 70}
_808 = {**_DRUM, 30: 127, 33: 100, 37: 127, 86: 48, 87: 40}
SNN_GAIN = 11.0                               # at snn = 1 the wish counts 12 times as much as at 0
WISHES = (*((x,) for x in range(len(LANES))), (SNARE, CLAP), (RIM, PERC, SNARE))      # the wishes a grammar reads: a lane's, or the largest of some
TONES = {
    "game": dict(prog=2, bass={7: 100, 65: 0, 5: 20}, drum=_DRUM, heavy=False),
    "trap": dict(prog=2, bass={7: 127, 65: 0, 5: 0}, drum=_808, heavy=True),
    "baile": dict(prog=2, bass={7: 127, 65: 0, 5: 0}, drum=_808, heavy=True),
    "dnb": dict(prog=6, bass={7: 110, 65: 0, 5: 30}, drum={**_DRUM, 30: 120, 34: 112}, heavy=False),
    "minimal": dict(prog=7, bass={7: 127, 65: 0, 5: 0}, drum={**_DRUM, 30: 127, 32: 127, 33: 127}, heavy=False),
    GRAIN: dict(prog=0, bass={7: 44, 65: 0, 5: 30}, drum={**_DRUM, 30: 90, 34: 120}, heavy=False),
}
# Lead: program, volume, and the PAD program and volume that doubles it (None: no doubling).  Trap has three, along its width.
LEADS = {"game": (0, 92, None), "baile": (0, 84, None), "dnb": (0, 84, None), "minimal": (3, 122, None), GRAIN: (7, 124, None)}
LEAD_CCS = {"minimal": {79: 0, 75: 66, 72: 52}, GRAIN: {79: 0, 75: 64, 72: 74}}      # BELL and HOLLOW, plucked: no sustain, a short or slow release
MINIMAL_PAD = (4, {7: 118, 73: 0, 72: 70, 79: 0, 75: 88})      # WARM(UNI) as a struck chord that dies away
TRAP_LEADS = ((0.36, (3, 100, None)), (0.68, (5, 127, (3, 112))), (9.0, (6, 127, (4, 112))))


def _r(text):
    return np.array([int(x) for x in text.split()]) / 100


# Onset rates per 16th of a two-bar loop (percent of loops with a hit there), at the two ends of the width of trap
TRAP_808 = (_r("95 0 11 0 6 0 61 0 6 0 11 0 86 0 11 0  4 0 31 0 72 0 17 0 28 0 54 0 30 0 32 0"),
            _r("99 0 8 0 7 0 54 0 9 0 11 0 77 0 19 0  15 0 32 0 59 0 20 0 33 0 47 0 27 0 28 0"))
TRAP_CLAP = (_r("5 0 15 0 5 0 12 0 99 0 5 0 12 0 32 0  8 0 46 0 20 0 10 0 99 0 18 0 28 5 35 0"),
             _r("0 0 35 0 3 0 9 0 99 0 5 0 8 0 56 0  8 0 53 0 8 0 17 0 99 0 20 0 24 8 44 0"))
TRAP_OPEN = {0: 0.35, 4: 0.25, 12: 0.2, 20: 0.5, 28: 0.4}
BAILE_808 = _r("95 0 0 25 19 0 19 0 12 6 44 0 69 0 0 6  69 0 0 25 25 0 19 0 31 6 19 12 62 6 19 12")
BAILE_KICK = _r("99 0 7 7 0 4 9 0 30 5 19 0 0 13 14 2  86 0 1 7 0 4 8 1 33 2 23 7 0 11 12 4")
MINIMAL_KICK = _r("99 0 0 10 0 0 26 12 22 0 44 12 0 0 12 0  92 0 0 12 0 0 30 14 16 0 48 10 0 0 16 6")
MINIMAL_BASS = _r("92 0 0 14 0 0 26 0 0 0 34 0 0 0 20 0  12 0 0 26 0 0 30 0 0 0 38 0 0 12 0 0")
BAILE_FIGS = (((3, 6, 12), (3, 6, 12)), ((3, 6, 12), (3, 6, 11, 14)), ((3, 6, 11, 14), (3, 6, 12)), ((3, 6, 11, 14), (3, 6, 11, 14)))

# Half-bar cells of a break: K kick, S snare, g ghost, o open hat, . only the hats go on.  Own patterns.
DNB_1 = ("K...S...", "K...S..g", "K..KS...", "K.K.S..g", "K.K.S.Kg", "K..KS..g", "K...S.g.", "..KKS..g", "Kg..S..g", "K.K.SgKg")
DNB_2 = ("..K.S...", "..K.S..g", "K.K.S...", ".gKKS..g", ".gK.S..g", ".gK.S.og", "Kg.KS...", ".gKKSgKg", "..KgS.Kg", ".gK...Sg")
DNB_CUT = ("SgKSgKSg", "K.SK.SK.", "S.S.S.S.", "KKgSKKgS", "SgSgSgSg", ".gK...S.", "K..S..K.")
SLICE = {"K": 60, "S": 64, "g": 63, "o": 67, ".": 62}      # the same cell on the cartridge's own break (keys 60..67)

# The grain part: the small sounds (rim, clap, tambourine, cowbell, claves), and the PAD programs its phrases go through
CLICKS, CLICK_W = (37, 39, 54, 56, 71), (0.30, 0.12, 0.20, 0.17, 0.21)
CLICK_SLOTS = (0.36, 0.12, 0.10, 0.16, 0.10, 0.16)         # most of them off the grid
GRAIN_PADS = ((1, 88), (2, 122), (3, 127), (8, 127), (11, 74))      # HOLLOW, VOX PAD, GLASS, SWEEP, IMAGE PAD, at one loudness


def logit(p):
    p = np.clip(p, 1e-3, 1 - 1e-3)
    return np.log(p / (1 - p))


class Context:
    """What a grammar may use for one 16th."""

    def __init__(self, gen):
        self.g = gen
        self.rng = gen.rng

    def set(self, dev, knobs, bass_pick):
        self.raw, self.k, self.pick = dev, knobs, bass_pick
        self.dev = dev if self.g.gain <= 1.0 else [self.top(x) for x in range(len(LANES))]

    def want(self, p, dev=0.0, weight=0.6, push=0.0):
        """A rate, moved by the SNN's wish and by a knob's push (both in logits)."""
        if p <= 0.0 or p >= 0.985:
            return p >= 0.985
        return self.rng.random() < self.rate(p, dev, weight, push)

    def rate(self, p, dev, weight, push=0.0):
        """The stronger the wish, the further the rate's own logit is stretched, so that on average the step sounds as often as before."""
        g, a = self.g.gain, 0.39 * weight * weight
        x = logit(p) + push
        if g > 1.0:
            x *= np.sqrt((1.0 + a * g * g) / (1.0 + a))
        return 1.0 / (1.0 + np.exp(-np.clip(x + weight * g * float(dev), -30.0, 30.0)))

    def top(self, *lanes):
        """The largest wish of some lanes; above snn = 0 measured against its own mean and width, so that the rates hold everywhere."""
        m = max(self.raw[x] for x in lanes)
        if self.g.gain <= 1.0:
            return m
        mean, var = self.g.width[lanes]
        return float(np.clip((m - mean) / np.sqrt(max(var, 0.05)), -3.0, 3.0))

    def bar(self, lane):
        """The wish for a lane over the last bar, about as wide as the wish for one step."""
        return float(np.clip(2.5 * self.g.seen[:, lane].mean(), -3.0, 3.0))

    def chance(self, p, lane):
        """A choice for a whole phrase: the dice at snn = 0, then more and more the last bar's wish."""
        r = self.rng.random()
        return r < p if self.g.gain <= 1.0 else r < self.rate(p, self.bar(lane), 0.6)

    def lean(self, p, score):
        """Probabilities p, tilted by what the network wants."""
        if self.g.gain <= 1.0:
            return p
        q = np.asarray(p, np.float64) * np.exp(np.clip(min(self.g.gain - 1.0, 5.0) * np.asarray(score, np.float64), -30.0, 30.0))
        return q / q.sum()


class Out:
    """One 16th of a grammar: hits and velocities (lanes x 6 slots), the bass onset, or raw drum events (break slices)."""

    def __init__(self):
        self.hit = np.zeros((len(LANES), 6), np.uint8)
        self.vel = np.full((len(LANES), 6), 100)
        self.bass = False
        self.hold = 4
        self.slices = None
        self.raw = []                         # the grain part's clicks: (fraction, key, velocity, length, lane)

    def put(self, lane, vel, slot=0):
        self.hit[lane, slot], self.vel[lane, slot] = 1, int(min(127, max(1, vel)))


class Grammar:
    change = 0.45                             # the chance that a bass note leaves the root

    def __init__(self):
        self.fresh, self.pit, self.mem, self.phrase, self.point = True, {}, {}, 0, 0.5
        self.free = False                     # this bar is played afresh (wild)

    def begin(self, T, c):
        """A new phrase, or the first step after this genre came in."""
        self.pit, self.mem, self.phrase = {}, {}, T // PHRASE
        self.point = float(np.clip(c.k["flavor"] + c.k["vary"] * 0.9 * (c.rng.random() - 0.5), 0.0, 1.0))
        self.window = [int(x) * 4 for x in c.rng.integers(0, 7, 4)]
        self.fresh = False
        self.plan(T, c)

    def plan(self, T, c):
        pass

    def edited(self, T):
        """True inside the part of this two-bar round that answers the loop instead of repeating it."""
        n, i = T % PHRASE // LOOP, T % LOOP
        if n == 1:
            return i >= 24
        if n == 2:
            return self.window[2] <= i < self.window[2] + 8
        return n == 3 and i >= 20

    def cell(self, T, draw):
        """The loop's memory of this 16th; drawn on the first pass, redrawn (for this round only) where the round is edited."""
        i = T % LOOP
        if i not in self.mem:
            self.mem[i] = draw()
            return self.mem[i]
        return draw() if self.free or self.edited(T) else self.mem[i]

    def pitch(self, i, root, c):
        if i not in self.pit:
            self.pit[i] = root if i == 0 or c.rng.random() > self.change + (0.8 - self.change) * c.g.snn else c.pick()
        return c.pick() if self.free and i else self.pit[i]


class Trap(Grammar):
    """The 808 on a six-step lattice carries it, clap on 8 and 24, straight hats with bursts, no kick of its own."""

    def plan(self, T, c):
        r, f = c.rng, self.point
        self.r808 = TRAP_808[0] * (1 - f) + TRAP_808[1] * f
        self.rclap = TRAP_CLAP[0] * (1 - f) + TRAP_CLAP[1] * f
        # the hats' base is part of the width: quarters and eighths at the thin end, running sixteenths at the dense end
        w = np.array([max(0.0, 0.7 - 1.6 * f), 1.0, max(0.0, 1.6 * f - 0.6)])
        self.hats = int(r.choice(3, p=c.lean(w / w.sum(), 0.6 * c.bar(HAT) * np.arange(-1, 2))))
        self.odd = (0.04, 0.10 + 0.22 * f, 0.72)[self.hats]
        self.lane = {OHAT: c.chance(0.55 + 0.3 * f, OHAT), PERC: c.chance(0.45, PERC), RIM: c.chance(0.3, RIM)}
        at = [5, 6, 7, 13, 14, 15, 22, 23, 29, 30, 31]
        lean = None if c.g.gain <= 1.0 else c.lean(np.full(len(at), 1 / len(at)), [0.4 * c.g.seen[x % 16][HAT] for x in at])
        self.rolls = {int(x): ((0, 2, 4), (0, 3), (0, 2, 4), (0, 1, 2, 3, 4, 5))[int(r.integers(4))]
                      for x in r.choice(at, size=int(r.integers(1, 4)), replace=False, p=lean)}
        self.top = 7 if f > 0.3 else 5
        self.last, self.n = -9, 0
        self.gap = int(r.integers(3))              # what the third round leaves out: 0 hats, 1 the 808's second bar, 2 nothing

    def step(self, T, c):
        i, o, d, k = T % LOOP, Out(), c.dev, c.k
        n = T % PHRASE // LOOP
        if i == 0:
            self.last, self.n = -9, 0
        orn, low, syn = k["ornament"], k["low"], k["sync"]

        def draw():
            gap = i - self.last
            p = self.r808[i] * (0.0 if gap < 2 else 0.35 if gap < 4 else 0.9 if gap < 6 else 1.25)
            odd = i % 2 == 1
            return dict(b=i == 0 or (self.n < self.top and c.want(min(p, 0.97), d[KICK], 0.4, low + (syn if i % 8 else 0))),
                        s=c.want(self.rclap[i], c.top(SNARE, CLAP), 0.6, orn),
                        h=(c.want(self.odd, d[HAT], 0.4, orn) if odd else (self.hats > 0 or i % 4 == 0 or c.want(0.4, d[HAT]))),
                        o=self.lane[OHAT] and c.want(TRAP_OPEN.get(i, 0.0), d[OHAT], 0.6, orn),
                        p=self.lane[PERC] and not odd and c.want(0.2, d[PERC], 0.6, orn + syn),
                        r=self.lane[RIM] and not odd and c.want(0.14, d[RIM], 0.6, orn + syn))
        e = self.cell(T, draw)
        if e["b"] and i - self.last > 1 and not (n == 2 and self.gap == 1 and i >= 16):
            o.bass, o.hold = True, 16 if self.point < 0.6 else 10
            self.last, self.n = i, self.n + 1
        if i in (8, 24):
            o.put(CLAP, 124)
        elif e["s"]:
            o.put(SNARE, 92)
        if n == 2 and self.gap == 0 and i < 16:
            return o
        if e["h"]:
            o.put(HAT, 96 if i % 4 == 0 else 84 if i % 2 == 0 else 72)
        if i in self.rolls and (n % 2 == 1 or i >= 16) and orn > -1.2:
            for j, s in enumerate(self.rolls[i]):
                o.put(HAT, 66 + 8 * j, s)
        for lane, key in ((OHAT, "o"), (PERC, "p"), (RIM, "r")):
            if e[key]:
                o.put(lane, 88)
        if n == 3 and i >= 28 and orn > -1.2:
            for j, s in enumerate((0, 2, 4) if i >= 30 else (0,)):
                o.put(SNARE, 78 + 6 * j + 6 * (i - 28), s)
        return o


class Baile(Grammar):
    """Boom cha-cha, boom-boom cha; everything off the beat comes early (DR-011).  The SNN places the 808 and the second kick."""

    def plan(self, T, c):
        # two bars of one figure at the plain end, mixed figures further on
        far = 0.35 + 0.6 * self.point
        if c.g.gain <= 1.0:
            self.fig = BAILE_FIGS[0] if c.rng.random() > far else BAILE_FIGS[int(c.rng.integers(4))]
        else:
            seen = c.g.seen[:, [SNARE, CLAP]].max(1)
            p = np.full(4, far / 4) + (1 - far) * (np.arange(4) == 0)
            self.fig = BAILE_FIGS[int(c.rng.choice(4, p=c.lean(p, [0.5 * sum(seen[q] for b in f for q in b if q > 6) / 2 for f in BAILE_FIGS])))]
        self.nk = self.nb = 0
        self.last = -9
        self.lane = {PERC: c.chance(0.4 + 0.6 * self.point, PERC), RIM: c.chance(0.6, RIM)}
        self.gap = int(c.rng.integers(3))

    def step(self, T, c):
        i, q, o, d, k = T % LOOP, T % 16, Out(), c.dev, c.k
        n = T % PHRASE // LOOP
        if q == 0:
            self.nk = self.nb = 0
        if i == 0:
            self.last = -9
        orn, low, syn = k["ornament"], k["low"], k["sync"]
        sn = q in self.fig[i // 16]

        def draw():
            b = i - self.last >= 2 and self.nb < 4 and c.want(min(0.97, BAILE_808[i] * 1.15), d[KICK], 0.5, low)
            kick = q == 0 or (self.nk < 2 and not sn and c.want(BAILE_KICK[i] * 1.3, d[KICK], 0.6, syn))
            return dict(b=b, k=kick or (q == 10 and self.nk == 0),
                        p=self.lane[PERC] and c.want({2: .1, 9: .25, 14: .35, 15: .2}.get(q, 0.05), d[PERC], 0.6, orn + syn),
                        h=q % 4 == 2 or c.want(0.3, d[SHAKER], 0.6, orn),
                        r=self.lane[RIM] and c.want({8: .2, 11: .25, 14: .3}.get(q, 0.0), d[RIM], 0.6, orn))
        e = self.cell(T, draw)
        if e["b"] and i - self.last > 1 and not (n == 2 and self.gap == 1):
            o.bass, o.hold = True, 3
            self.last, self.nb = i, self.nb + 1
        if e["k"]:
            self.nk += q > 0
            o.put(KICK, 122 if q == 0 else 108)
        if sn:
            o.put(CLAP if q == 12 else SNARE, 120 if q == 12 else 108)
        for lane, key, v in ((PERC, "p", 92), (SHAKER, "h", 62), (RIM, "r", 84)):
            if e[key]:
                o.put(lane, v)
        if n == 3 and i >= 24 and orn > -1.2 and c.want(0.7, d[SNARE], 0.6):
            o.put(SNARE, 84 + 5 * (i - 24))
        return o


class Dnb(Grammar):
    """A break cut into half bars.  The SNN picks the next cell; a cell just heard is less likely, cuts gather at the ends of 2, 4 and 8 bars."""
    change = 0.6

    def __init__(self):
        super().__init__()
        self.hist, self.now, self.rush, self.bon = [], DNB_1[0], False, {0}

    def plan(self, T, c):
        self.slices = c.rng.random() < 0.15 + 0.7 * self.point
        self.line(c)

    def line(self, c):
        """The bass onsets of the next two bars."""
        n = int(np.clip(round(2.5 + 1.5 * c.k["low"] + c.rng.random()), 1, 5))
        at = [6, 11, 14, 16, 19, 22, 26, 27, 30]
        p = None if c.g.gain <= 1.0 else c.lean(np.full(len(at), 1 / len(at)), [0.6 * c.g.seen[i % 16][KICK] for i in at])
        self.bon = {0} | {int(x) for x in c.rng.choice(at, size=n, replace=False, p=p)}
        self.pit = {a: b for a, b in self.pit.items() if a == 0}

    def score(self, cell, half, seen):
        s = 0.0
        for j, ch in enumerate(cell):
            d = seen[half * 8 + j]
            s += (d[KICK] if ch == "K" else max(d[SNARE], d[CLAP]) if ch in "Sg" else d[OHAT] if ch == "o"
                  else -0.3 * (d[KICK] + d[SNARE]))
        return s / 4

    def pick_cell(self, T, c):
        q, bar, r = T % 16, T // 16, c.rng
        half = q // 8
        cut = (1.0 if bar % 8 == 7 else 0.75 if bar % 4 == 3 else 0.35 if bar % 2 else 0.0) * min(1.0, 0.3 + 1.2 * self.point) * np.exp(0.5 * c.k["sync"])
        pool = DNB_CUT if half and r.random() < cut else DNB_2 if half else DNB_1
        plain = np.linspace(1.0, 0.0, len(pool)) if pool is not DNB_CUT else np.zeros(len(pool))
        sc = np.array([c.g.gain * self.score(x, half, c.g.seen) - 2.5 * max(1.0, 0.45 * c.g.gain) * self.hist[-4:].count(x) for x in pool])
        sc += plain * 4.0 * (0.5 - self.point)      # the plain cells come first in the lists
        p = np.exp(sc - sc.max())
        self.now = pool[int(r.choice(len(pool), p=p / p.sum()))]
        self.hist = [*self.hist[-7:], self.now]
        self.rush = bool(half and bar % 8 == 7 and c.k["ornament"] > -1.2)

    def step(self, T, c):
        q, o, d, k, r = T % 16, Out(), c.dev, c.k, c.rng
        if q % 8 == 0:
            self.pick_cell(T, c)
        i = T % LOOP
        if i == 0:
            self.line(c)
        ch = self.now[q % 8]
        if ch == "g" and k["ornament"] < -0.8:
            ch = "."
        if ch == "K":
            o.put(KICK, 122 if q in (0, 10) else 104)
        elif ch == "S":
            o.put(SNARE, 124)
        elif ch == "g":
            o.put(SNARE, r.integers(40, 58))
        if ch == "o":
            o.put(OHAT, 90)
        elif q % 2 == 0:
            o.put(HAT, 88 if q % 4 == 0 else 74)
        elif c.want(0.18, d[HAT], 0.5 if c.g.gain <= 1.0 else 0.2, k["ornament"]):
            o.put(HAT, 52)
        if self.rush and q >= 12:
            for s in (0, 3) if q < 14 else (0, 2, 4):
                o.put(SNARE, 74 + 10 * (q - 12), s)
        o.bass, o.hold = i in self.bon, 14
        if self.slices:
            o.slices = [(0.0, SLICE[ch], {"K": 118, "S": 124, "g": 84, "o": 104, ".": 92}[ch], 0.95, "snare")]
            o.slices += [(s / 6, 64, int(o.vel[SNARE, s]), 0.15, "snare") for s in range(1, 6) if o.hit[SNARE, s]]
        return o


class Minimal(Grammar):
    """Little, repeated, and slowly shifting.  Two or three kicks a bar and never a floor, soft off-beat hats, a rim for a backbeat;
    a cell of clicks and the lead go round in lengths that do not fit the bar.  Every two bars one step of each changes."""
    change = 0.25

    def plan(self, T, c):
        r, f = c.rng, self.point
        self.len = int(r.choice((5, 7, 9, 11)))
        self.lead_len = int(r.choice((10, 12, 14, 18, 20)))
        self.keys = [int(x) for x in r.choice((37, 54, 56, 71), size=2, replace=False)]
        self.ring, self.nk, self.nb, self.last = {}, 0, 0, -9
        self.gap = int(r.integers(3))             # what the third round leaves out: 0 the kick's second bar, 1 the hats, 2 nothing
        self.odd = 0.06 + 0.36 * f

    def step(self, T, c):
        i, q, o, d, k, r = T % LOOP, T % 16, Out(), c.dev, c.k, c.rng
        n = T % PHRASE // LOOP
        orn, low, syn = k["ornament"], k["low"], k["sync"]
        if q == 0:
            self.nk = 0
        if i == 0:
            self.nb, self.last = 0, -9
            if n:
                self.ring.pop(int(r.integers(self.len)), None)

        def draw():
            return dict(k=q == 0 or (self.nk < 2 and c.want(MINIMAL_KICK[i], d[KICK], 0.6, syn)),
                        b=self.nb < 4 and i - self.last > 2 and c.want(min(0.97, MINIMAL_BASS[i]), d[KICK], 0.5, low),
                        r=(q == 12 and c.want(0.8, d[SNARE], 0.5)) or (q == 4 and c.want(0.3, d[SNARE], 0.6, syn)),
                        h=(q % 4 == 2 and c.want(0.9, d[HAT], 0.4, orn)) or (q % 2 == 1 and c.want(self.odd, d[HAT], 0.6, orn)),
                        o=q == 14 and c.want(0.12, d[OHAT], 0.6, orn))
        e = self.cell(T, draw)
        if e["k"] and (q == 0 or self.nk < 2) and not (n == 2 and self.gap == 0 and i >= 16):
            self.nk += q > 0
            o.put(KICK, 127 if q == 0 else 112)
        if e["b"]:
            o.bass, o.hold = True, 3
            self.last, self.nb = i, self.nb + 1
        if e["r"]:
            o.put(RIM, 126 if q == 12 else 106)
        if e["h"] and not (n == 2 and self.gap == 1):
            o.put(HAT, 120 if q % 4 == 2 else 86)
        if e["o"]:
            o.put(OHAT, 90)
        j = T % PHRASE % self.len                 # the clicks' own round, from the second round on
        if j not in self.ring:
            self.ring[j] = (self.keys[int(r.random() < 0.35)], int(r.integers(82, 114))) if c.want(0.3 + 0.12 * self.point, d[PERC], 0.8, orn) else None
        if self.ring[j] and n:
            o.raw.append((0.0, *self.ring[j], 0.2, "perc"))
        return o


class Grain(Grammar):
    """The rhythm has stepped back: a few clicks off the grid where the SNN wants a hit, one long low note, and a run of
    clicks into every fifth bar.  When the rhythm is about to return, the break stutters up to the bar line."""
    pad = GRAIN_PADS[0]

    def plan(self, T, c):
        self.pad = GRAIN_PADS[int(c.rng.integers(len(GRAIN_PADS)))]
        self.run, self.bass, self.n = {}, {0: 30}, 0

    def pitch(self, i, root, c):
        """The chords stand on the bass: the key's root at the head of the phrase, then where the SNN goes."""
        at = (self.n, i)
        if at not in self.pit:
            self.pit[at] = root if at == (0, 0) or c.rng.random() < 0.4 else c.pick()
        return self.pit[at]

    def click(self, c, vel):
        return int(c.rng.choice(CLICKS, p=CLICK_W)), int(c.rng.choice(6, p=CLICK_SLOTS)), int(vel + c.rng.integers(-14, 15))

    def step(self, T, c):
        i, o, d, k, r = T % LOOP, Out(), c.dev, c.k, c.rng
        g, orn, w = k["grain"], k["ornament"], 0.8 if c.g.gain <= 1.0 else 0.3
        if i == 0:
            self.n = T % PHRASE // LOOP
            self.bass = [{0: 30}, {0: 15, 16: 14}, {0: 22, 24: 7}, {}][int(r.choice(4, p=(0.45, 0.25, 0.18, 0.12)))] if self.n else {0: 30}
        o.bass, o.hold = i in self.bass, self.bass.get(i, 14)

        def draw():
            return dict(a=self.click(c, 66) if c.want(0.07 + 0.12 * g, c.top(RIM, PERC, SNARE), w, 0.6 * orn) else None,
                        b=self.click(c, 54) if c.want(0.03 + 0.12 * g, d[HAT], w, 0.6 * orn) else None,
                        k=i % 16 == 0 and c.want(0.3, d[KICK], 0.5))
        e = draw() if r.random() < 0.3 else self.cell(T, draw)
        if c.g.returning:                         # the last steps before the bar line
            left = 16 - T % 16
            for s in (0, 2, 4) if left <= 2 else (0, 3) if left <= 6 else (0,):
                o.raw.append((s / 6, SLICE["S"] if left % 4 else SLICE["K"], min(120, 118 - 5 * left + s), 0.15, "chop"))
            return o
        if e["k"]:
            o.put(KICK, 74)
        if T % 64 == 60 and r.random() < 0.65:    # a run of clicks, quickening, into the next four bars
            at = int(r.integers(0, 8))
            for j in range(int(r.integers(4, 8))):
                self.run.setdefault(T + at // 6, []).append((at % 6, int(r.choice(CLICKS, p=CLICK_W)), 46 + 7 * j))
                at += int(r.choice((1, 2, 3, 3)))
        for key, slot, vel in [x for x in (e["a"], e["b"]) if x]:
            o.raw.append((slot / 6, key, max(30, vel), 0.3, "perc"))
        for slot, key, vel in self.run.pop(T, []):
            o.raw.append((slot / 6, key, vel, 0.15, "perc"))
        return o


class GrooveGen(GR.GenreGen):
    """See the module text.  step() returns what GenreGen.step returns; `yore`, `tone_of`, `heavy` and `slide` are for the player."""

    def __init__(self, model, head, genre=None, seed=0, mix=None, voice=None, flavor=0.5, vary=0.6, warm=64):
        self.weights = {s: 0.0 for s in STYLES}
        self.owner = {g: None for g in GROUP_AT}
        self.play = {"trap": Trap(), "baile": Baile(), "dnb": Dnb(), "minimal": Minimal(), GRAIN: Grain()}
        self.flavor, self.vary, self.root = float(flavor), float(vary), "E"
        self.bloom, self.grain, self.snn, self.wild, self.free = 0.0, 0.35, 0.0, 0.0, False      # what the player asks for; a bar played afresh
        self.front, self.age = None, 0            # how far the grain part is open now; steps since the start
        super().__init__(model, head, genre=genre, seed=seed, mix=mix, voice=voice)
        self.ctx = Context(self)
        self.idx = {d: i for i, d in enumerate(model.descriptors)}
        n = len(LANES)
        self.habit, self.nseen, self.seen = np.zeros((16, n)), np.zeros(16), np.zeros((16, n))
        self.width = {w: (0.0, 1.1) for w in WISHES}      # mean and variance of every wish, over the last four bars or so
        self.slide, self.blen, self.bhold, self._key = False, 0, 4, None
        self.leadmem, self.gamemem = {}, {}
        if warm:                                  # learn the habit before the clock starts
            z, st = np.zeros(model.n_z, F32), model.style_vec("nes")
            for _ in range(int(warm)):
                self.step(model.defaults, z, st)
            self.restart()

    def reseed(self, seed):
        """The reset button: a fresh network state and new loops, in the time of one step."""
        self.rng = np.random.default_rng(seed)
        self.state = self.m.init_state()
        self.prev = np.zeros(self.m.n_event, F32)
        self.prev_voice = GR._voice_prev(REST, -1, REST, -1)
        self._forget()

    def _forget(self):
        for p in self.play.values():
            p.fresh = True
        self.leadmem, self.gamemem = {}, {}
        self.bs = self.ls = REST
        self.bp = self.lp = -1

    def restart(self):
        super().restart()
        self._forget()
        self.front, self.age = None, 0

    # -- who plays what ------------------------------------------------------------------------------
    def set_mix(self, mix):
        """The genre weights as they are (not normalised; the last, minimal, may be left out): what is missing to 1 is `game`."""
        w = np.maximum(np.asarray(mix, dtype=F32), 0.0)
        if w.shape == (len(GR.STYLES),):
            w = np.append(w, F32(0))
        if w.shape != (len(GENRES),):
            raise ValueError(f"mix needs {len(GENRES)} weights")
        s = float(w.sum())
        if s > 1.0:
            w = w / s
        self.weights = {**dict(zip(GENRES, (float(x) for x in w))), "game": max(0.0, 1.0 - s)}
        w = w[:len(GR.STYLES)]
        if w.sum() > 0.02:                        # the heads and the overlay keep the last genre colour when there is none
            self.mix = (w / w.sum()).astype(F32)
        elif len(getattr(self, "mix", ())) != len(w) or float(np.sum(self.mix)) < 0.5:
            self.mix = np.ones(len(GR.STYLES), F32) / len(GR.STYLES)
        self.genre_idx = int(np.argmax(self.mix))
        self.genre = GR.STYLES[self.genre_idx]

    def _step_back(self, T):
        """Open the grain part a step further, or close it at a bar line.  True when the rhythm returns: a new phrase starts."""
        was, want = self.front, float(np.clip(self.bloom, 0.0, 1.0))
        if was is None or (want > was and self.age <= 16):      # at the start of a set there is nothing to hand over
            self.front = want
        elif want > was:
            self.front = min(want, was + FRONT_STEP)
        elif T % 16 == 0:
            self.front = want
        return was is not None and self.front < FRONT <= was

    @property
    def returning(self):
        """The rhythm comes back at the next bar line."""
        return self.bloom < FRONT <= (self.front or 0.0)

    @property
    def grains(self):
        """The grain part's PAD and grains are in front."""
        return (self.front or 0.0) >= FRONT

    def _owners(self):
        """The parts change hands one after another; asked at half-bar lines."""
        for g, u in GROUP_AT.items():
            c, who = 0.0, STYLES[-1]
            for s in STYLES:
                c += self.weights.get(s, 0.0)
                if c > u:
                    who = s
                    break
            if (self.front or 0.0) >= FRONT_AT[g]:
                who = GRAIN
            if who != self.owner[g]:
                if who in self.play and who not in self.owner.values():
                    self.play[who].fresh = True
                if g == "lead" and {GRAIN, "minimal"} & {who, self.owner[g]}:
                    self.leadmem = {}
                self.owner[g] = who

    @property
    def yore(self):
        return 2.0 if self.owner.get("back") == "baile" else 0.0

    @yore.setter
    def yore(self, v):
        pass                                      # GenreGen sets it from the weights; here it belongs to the genre of the drums

    @property
    def tone_of(self):
        return self.owner.get("bass") or "game"

    @property
    def heavy(self):
        return TONES[self.tone_of]["heavy"]

    @property
    def lead_tone(self):
        """(program, volume, (PAD program, volume) or None) of the genre that owns the lead."""
        who = self.owner.get("lead") or "game"
        if who != "trap":
            return LEADS[who]
        tone = next(t for top, t in TRAP_LEADS if self.play["trap"].point < top)
        return (*tone[:2], None) if self.grains else tone      # the PAD plays the grain part's chords

    @property
    def pad_tone(self):
        """(program, CCs) of the PAD when it does not double the lead."""
        if self.grains:
            prog, vol = self.play[GRAIN].pad
            return prog, {7: vol, 73: 74, 72: 88}
        return MINIMAL_PAD if self.owner.get("lead") == "minimal" else (0, {7: 100})

    @property
    def gain(self):
        """How far the SNN's wish moves the genre's rates."""
        return 1.0 + SNN_GAIN * self.snn

    # -- away from the genre -------------------------------------------------------------------------
    @property
    def bounds(self):
        """How badly the network must want a hit gone, or there, in widths of its wish."""
        return 2.2 - 2.0 * self.wild, 2.6 - 1.4 * self.wild

    def _stray(self, hits, vels, z, slots, q):
        """The network against the pattern, on every part that keeps time, whatever genre plays it."""
        out, put = self.bounds
        mine = [x for x in range(len(LANES)) if self.owner[GROUP[x]] != GRAIN]
        for x in mine:
            if hits[x].any() and z[x] < -out and not (q == 0 and x == KICK):
                hits[x] = 0
        for x in sorted((x for x in mine if z[x] > put and not hits[x].any() and x != (KICK if self.heavy else CLAP)), key=lambda x: -z[x])[:2]:
            s = int(np.argmax(slots[x]))
            for j in (s, *((s + 2, s + 4) if z[x] > put + 0.9 and x in (HAT, SNARE) else ())):      # wanted very badly: a burst
                if j < 6:
                    hits[x, j], vels[x, j] = 1, int(np.clip(66 + 14 * z[x], 60, 112))

    def _stray_slice(self, slices, z, q):
        """The same for the cartridge's own break: the piece the network wants, or none."""
        out, put = self.bounds
        best = max((KICK, SNARE, OHAT, HAT), key=lambda x: z[x])
        if z[best] > put - 0.4:
            key = {KICK: "K", SNARE: "S", OHAT: "o", HAT: "."}[best]
            return [(slices[0][0], SLICE[key], *slices[0][2:]), *slices[1:]]
        return [] if q and max(z[KICK], z[SNARE]) < 0.4 - out else slices

    # -- one 16th ------------------------------------------------------------------------------------
    def _knobs(self, desc):
        v = lambda name, mid, gain: float(np.clip(gain * (float(desc[self.idx[name]]) - mid), -2.0, 2.0)) if name in self.idx else 0.0
        return dict(ornament=v("drum_density", 0.264, 5.0), low=v("bass_density", 0.376, 3.0), sync=v("syncopation", 0.264, 2.5),
                    four=float(desc[self.idx["kick_on_beat"]]) if "kick_on_beat" in self.idx else 0.0, flavor=self.flavor, vary=self.vary,
                    grain=self.grain)

    def _root(self):
        """The bass's home note: the key's root from B0 (23) to A#1 (34)."""
        names = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
        pc = names.index(self.root) if self.root in names else 4
        n = 23 + (pc - 23) % 12
        while n < self.m.bass_lo:
            n += 12
        return n - self.m.bass_lo

    def _lead(self, o, vls, vlp, T, temp, lm, game):
        w = LEAD_GAME if not game else 1.0

        def mixed(a, b):
            n = lambda x: x - x.max() - np.log(np.exp(x - x.max()).sum())
            a = n(np.asarray(a, np.float64))
            return a if b is None or w >= 1.0 else w * a + (1 - w) * np.maximum(n(np.asarray(b, np.float64)), -6.0)
        ls = self._state(mixed(o["lead_state"], vls), self.ls, 0.8 * temp)
        lp = self._pitch(mixed(o["lead_pitch"], vlp), 0.9 * temp, lm) if ls == ONSET else self.lp if ls == HOLD else -1
        who = self.owner["lead"]
        if who in (GRAIN, "minimal") and ls == ONSET and self.rng.random() < 0.5:
            ls, lp = REST, -1                     # a thin lead
        ll = 64 if who in ("dnb", GRAIN) else 32
        i, n = T % ll, T % PHRASE
        if n == 0:
            self.leadmem = {}
        answer = n >= PHRASE - 16 or (64 <= n < 72)     # an answer in the middle of the phrase and at its end
        if who == "minimal":                      # a round of its own length; one step of it changes every two bars
            ll = self.play[who].lead_len
            i, answer = n % ll, False
            if n % LOOP == 0:
                self.leadmem.pop(int(self.rng.integers(ll)), None)
        if i in self.leadmem and not answer and not self.free:
            ls, lp = self.leadmem[i]
            if ls == HOLD:
                ls, lp = (HOLD, self.lp) if self.ls != REST else (REST, -1)
            if lp >= 0 and lm is not None and not lm[lp]:
                lp = self._pitch(o["lead_pitch"], 0.9 * temp, lm)       # the key was changed under the loop
        elif i not in self.leadmem:
            self.leadmem[i] = (ls, lp)
        return ls, lp

    def _game(self, o, T, temp, bm, four):
        """No genre: the base SNN's own drums and bass, two bars repeated, on four to the floor when kick_on_beat is up."""
        i, n = T % LOOP, T % PHRASE
        p = 1.0 / (1.0 + np.exp(-np.asarray(o["drums"], np.float64) / temp))
        bs = self._state(o["bass_state"], self.bs, temp)
        bp = self._pitch(o["bass_pitch"], temp, bm) if bs == ONSET else self.bp if bs == HOLD else -1
        new = ([bool(x) for x in self.rng.random(len(p)) < p], bs, bp)
        if n == 0:
            self.gamemem = {}
        if i not in self.gamemem:
            self.gamemem[i] = new
        elif n < PHRASE - 8:
            new = self.gamemem[i]
        dr, bs, bp = new
        if bs == HOLD:
            bs, bp = (HOLD, self.bp) if self.bs != REST else (REST, -1)
        out = Out()
        if (i % 4 == 0) if four >= 0.6 else dr[0]:
            out.put(KICK, 118)
        if dr[1]:
            out.put(SNARE, 108)
        if dr[2] or (four >= 0.6 and i % 4 == 2):
            out.put(HAT, 84)
        return out, bs, bp

    def step(self, desc, z, style, temp=1.0, bass_mask=None, lead_mask=None, mix=None):
        if mix is not None:
            self.set_mix(mix)
        m, T = self.m, self.t
        q = T % 16
        if T % 8 == 0 or self.owner["back"] is None:
            if self._step_back(T):
                T = self.t = 0
            self._owners()
        self.age += 1
        pos = m.pos_input(T)
        lg, spikes, self.state = m.step(np.concatenate([self.prev, pos, np.asarray(desc, F32), np.asarray(z, F32),
                                                        np.asarray(style, F32)]), self.state)
        o = m.split(lg)
        spk = np.concatenate(spikes).astype(F32)
        vls = vlp = None
        vbp = o["bass_pitch"]
        if self.voice is not None:
            _, vbp, vls, vlp = self.voice.forward(np.concatenate([spk, pos, self.mix, self.prev_voice]))
            vbp, vls, vlp = vbp[0], vls[0], vlp[0]
        hl, _ = self.head.forward(np.concatenate([spk, pos, self.mix, self.prev_lf.astype(F32), self.past.reshape(-1).astype(F32)]))
        wish = logit(GR.sigmoid(hl[0]).reshape(len(LANES), 6).max(1))
        dev = np.clip(wish - self.habit[q], -3.0, 3.0) if self.nseen[q] else np.zeros(len(LANES))
        self.habit[q] += max(1.0 / (1.0 + self.nseen[q]), 0.15) * (wish - self.habit[q])
        self.nseen[q] += 1
        self.seen[q] = dev
        for w, (mean, var) in self.width.items():
            x = max(dev[i] for i in w) - mean
            self.width[w] = mean + x / 64, var + (x * x - var) / 64

        k = self._knobs(desc)
        c = self.ctx
        wild = self.wild > 0.02
        if T % 16 == 0 or not wild:
            self.free = wild and self.rng.random() < 0.9 * self.wild
        z = [float(np.clip((dev[i] - self.width[(i,)][0]) / np.sqrt(max(self.width[(i,)][1], 0.05)), -3.0, 3.0)) for i in range(len(LANES))]
        c.set(dev, k, lambda: self._pitch(vbp, temp, bass_mask))
        key = (self.root, None if bass_mask is None else np.asarray(bass_mask).tobytes())
        if key != self._key:                      # another key or scale: the loops keep their rhythm and take new notes
            self._key = key
            for p in self.play.values():
                p.pit = {}
        outs, game = {}, None
        for s in dict.fromkeys(self.owner.values()):      # in the order of the parts: the same seed gives the same notes
            if s == "game":
                game = self._game(o, T, temp, bass_mask, k["four"])
                outs[s] = game[0]
            else:
                p = self.play[s]
                if p.fresh or T % PHRASE == 0:
                    p.begin(T, c)
                p.free = self.free and s != GRAIN
                outs[s] = p.step(T, c)

        # the bass: one voice, of the genre that owns it
        who = self.owner["bass"]
        self.slide = False
        if wild and who not in ("game", GRAIN) and q:
            if outs[who].bass:
                outs[who].bass = z[KICK] > -self.bounds[0]
            elif z[KICK] > self.bounds[1] and self.blen >= 2:
                outs[who].bass, outs[who].hold = True, 3
        if who == "game":
            bs, bp = game[1], game[2]
        elif outs[who].bass:
            bs, bp = ONSET, self.play[who].pitch(T % LOOP, self._root(), c)
            self.slide = bool(not self.heavy and self.bs != REST and bp != self.bp and self.rng.random() < 0.5)
            self.blen, self.bhold = 1, outs[who].hold
        else:
            self.blen += 1
            bs, bp = (HOLD, self.bp) if self.bs != REST and self.blen <= self.bhold else (REST, -1)
        ls, lp = self._lead(o, vls, vlp, T, temp, lead_mask, self.owner["lead"] == "game")
        self.bs, self.bp, self.ls, self.lp = bs, bp, ls, lp
        self.prev_voice = GR._voice_prev(bs, bp, ls, lp)

        # the drums: every lane from the genre that owns its group
        hits, vels = np.zeros((len(LANES), 6), np.uint8), np.full((len(LANES), 6), 100)
        for li in range(len(LANES)):
            src = outs[self.owner[GROUP[li]]]
            hits[li], vels[li] = src.hit[li], src.vel[li]
        back = outs[self.owner["back"]]
        if wild:
            self._stray(hits, vels, z, hl[0].reshape(len(LANES), 6), q)
            if back.slices:
                back.slices = self._stray_slice(back.slices, z, q)
        if k["four"] >= 0.9 and self.owner["back"] not in ("game", GRAIN):
            hits[KICK, 0] = q % 4 == 0
            vels[KICK, 0] = 118
        if bs == ONSET and self.heavy and hits[KICK].any():
            hits[KICK] = 0                        # the 808 and the kick are one voice of the cartridge: the 808 strikes for both
        early = -self.yore / 6.0 if T % 4 else 0.0
        pevs = []
        for li, lane in enumerate(LANES):
            if back.slices is not None and li in (SNARE, CLAP, HAT, OHAT):
                continue                          # the break has its own
            for s in range(6):
                if hits[li, s]:
                    dur = min(0.999 - s / 6.0, GR.DUR_TICKS[lane] / 6.0)
                    pevs.append((s / 6.0 + early, int(GR.KEYS[lane]), int(vels[li, s]), float(max(0.05, dur)), lane))
        if back.slices is not None:
            pevs += back.slices
        pevs += outs[self.owner["perc"]].raw
        flags = np.array([hits[KICK].any(), hits[SNARE].any() or hits[CLAP].any(), hits[HAT].any() or hits[OHAT].any()], F32)
        self.prev = m.events_to_input(flags, bs, bp, ls, lp)
        self.prev_lf = hits.any(-1).astype(np.uint8)
        self.past = np.concatenate([hits.reshape(1, len(LANES) * 6), self.past[:-1]], axis=0)
        self.last_events = pevs
        self.t += 1
        return tuple(int(x) for x in flags), (bs, bp), (ls, lp), pevs
