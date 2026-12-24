"""Genre grooves that loop and develop: the frozen SNN decides through its deviation, a per-genre grammar says where it may (numpy only).

`GrooveGen` has the interface of genre.GenreGen and is chosen with `live.py --groove loop`.  Differences:
- A phrase is 8 bars: a two-bar loop is stated, answered with a change, thinned or thickened, and broken at its end; then a new one.
- For every 16th the SNN (base network, drum head) gives a wish: how much more than its habit it wants a hit here.  The wish moves
  the genre's own onset rates (aggregates over many songs, docs/impl/groove.md; no pattern of any one song), so the skeleton stays.
- `trap` is one genre with a width: `flavor` 0 (few hats, long 808) .. 0.5 .. 1 (dense hats, more claps); `vary` says how far each
  phrase wanders from the knob by itself.  For dnb and baile the same two knobs go from plain to cut up.
- With every genre weight at 0 there is no genre: rhythm, bass and lead all come from the base SNN (game music only).
- Between genres the parts change hands one after another at half-bar lines instead of being blended.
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
STYLES = ("game", "baile", "trap", "dnb")     # the order in which the parts change hands
GROUP_AT = {"back": 0.35, "bass": 0.5, "lead": 0.55, "perc": 0.7, "hat": 0.75}
GROUP = {KICK: "back", SNARE: "back", CLAP: "back", RIM: "perc", PERC: "perc", SHAKER: "hat", HAT: "hat", OHAT: "hat"}
PHRASE, LOOP = 128, 32                        # 16ths

# Sound of each genre on the perform cartridge (README §02): bass program, CCs of the bass, CCs of the drum part.
# heavy: the drum part's 808 (ch 11), driven, doubles the bass note: the weight and the attack that stand in for a kick.
_DRUM = {30: 110, 33: 110, 34: 110, 37: 0, 86: 18, 87: 70}
_808 = {**_DRUM, 30: 127, 33: 100, 37: 127, 86: 48, 87: 40}
TONES = {
    "game": dict(prog=2, bass={7: 100, 65: 0, 5: 20}, drum=_DRUM, heavy=False),
    "trap": dict(prog=2, bass={7: 127, 65: 0, 5: 0}, drum=_808, heavy=True),
    "baile": dict(prog=2, bass={7: 127, 65: 0, 5: 0}, drum=_808, heavy=True),
    "dnb": dict(prog=6, bass={7: 110, 65: 0, 5: 30}, drum={**_DRUM, 30: 120, 34: 112}, heavy=False),
}
# Lead: program, volume, and the PAD program and volume that doubles it (None: no doubling).  Trap has three, along its width.
LEADS = {"game": (0, 92, None), "baile": (0, 84, None), "dnb": (0, 84, None)}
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
BAILE_FIGS = (((3, 6, 12), (3, 6, 12)), ((3, 6, 12), (3, 6, 11, 14)), ((3, 6, 11, 14), (3, 6, 12)), ((3, 6, 11, 14), (3, 6, 11, 14)))

# Half-bar cells of a break: K kick, S snare, g ghost, o open hat, . only the hats go on.  Own patterns.
DNB_1 = ("K...S...", "K...S..g", "K..KS...", "K.K.S..g", "K.K.S.Kg", "K..KS..g", "K...S.g.", "..KKS..g", "Kg..S..g", "K.K.SgKg")
DNB_2 = ("..K.S...", "..K.S..g", "K.K.S...", ".gKKS..g", ".gK.S..g", ".gK.S.og", "Kg.KS...", ".gKKSgKg", "..KgS.Kg", ".gK...Sg")
DNB_CUT = ("SgKSgKSg", "K.SK.SK.", "S.S.S.S.", "KKgSKKgS", "SgSgSgSg", ".gK...S.", "K..S..K.")
SLICE = {"K": 60, "S": 64, "g": 63, "o": 67, ".": 62}      # the same cell on the cartridge's own break (keys 60..67)


def logit(p):
    p = np.clip(p, 1e-3, 1 - 1e-3)
    return np.log(p / (1 - p))


class Context:
    """What a grammar may use for one 16th."""

    def __init__(self, gen):
        self.g = gen
        self.rng = gen.rng

    def set(self, dev, knobs, bass_pick):
        self.dev, self.k, self.pick = dev, knobs, bass_pick

    def want(self, p, dev=0.0, weight=0.6, push=0.0):
        """A rate, moved by the SNN's wish and by a knob's push (both in logits)."""
        if p <= 0.0 or p >= 0.985:
            return p >= 0.985
        return self.rng.random() < 1.0 / (1.0 + np.exp(-(logit(p) + weight * float(dev) + push)))


class Out:
    """One 16th of a grammar: hits and velocities (lanes x 6 slots), the bass onset, or raw drum events (break slices)."""

    def __init__(self):
        self.hit = np.zeros((len(LANES), 6), np.uint8)
        self.vel = np.full((len(LANES), 6), 100)
        self.bass = False
        self.hold = 4
        self.slices = None

    def put(self, lane, vel, slot=0):
        self.hit[lane, slot], self.vel[lane, slot] = 1, int(min(127, max(1, vel)))


class Grammar:
    change = 0.45                             # the chance that a bass note leaves the root

    def __init__(self):
        self.fresh, self.pit, self.mem, self.phrase, self.point = True, {}, {}, 0, 0.5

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
        return draw() if self.edited(T) else self.mem[i]

    def pitch(self, i, root, c):
        if i not in self.pit:
            self.pit[i] = root if i == 0 or c.rng.random() > self.change else c.pick()
        return self.pit[i]


class Trap(Grammar):
    """The 808 on a six-step lattice carries it, clap on 8 and 24, straight hats with bursts, no kick of its own."""

    def plan(self, T, c):
        r, f = c.rng, self.point
        self.r808 = TRAP_808[0] * (1 - f) + TRAP_808[1] * f
        self.rclap = TRAP_CLAP[0] * (1 - f) + TRAP_CLAP[1] * f
        # the hats' base is part of the width: quarters and eighths at the thin end, running sixteenths at the dense end
        w = np.array([max(0.0, 0.7 - 1.6 * f), 1.0, max(0.0, 1.6 * f - 0.6)])
        self.hats = int(r.choice(3, p=w / w.sum()))
        self.odd = (0.04, 0.10 + 0.22 * f, 0.72)[self.hats]
        self.lane = {OHAT: r.random() < 0.55 + 0.3 * f, PERC: r.random() < 0.45, RIM: r.random() < 0.3}
        self.rolls = {int(x): ((0, 2, 4), (0, 3), (0, 2, 4), (0, 1, 2, 3, 4, 5))[int(r.integers(4))]
                      for x in r.choice([5, 6, 7, 13, 14, 15, 22, 23, 29, 30, 31], size=int(r.integers(1, 4)), replace=False)}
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
                        s=c.want(self.rclap[i], max(d[SNARE], d[CLAP]), 0.6, orn),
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
        self.fig = BAILE_FIGS[0] if c.rng.random() > 0.35 + 0.6 * self.point else BAILE_FIGS[int(c.rng.integers(4))]
        self.nk = self.nb = 0
        self.last = -9
        self.lane = {PERC: c.rng.random() < 0.4 + 0.6 * self.point, RIM: c.rng.random() < 0.6}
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
        self.bon = {0} | {int(x) for x in c.rng.choice([6, 11, 14, 16, 19, 22, 26, 27, 30], size=n, replace=False)}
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
        sc = np.array([self.score(x, half, c.g.seen) - 2.5 * self.hist[-4:].count(x) for x in pool])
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
        elif c.want(0.18, d[HAT], 0.5, k["ornament"]):
            o.put(HAT, 52)
        if self.rush and q >= 12:
            for s in (0, 3) if q < 14 else (0, 2, 4):
                o.put(SNARE, 74 + 10 * (q - 12), s)
        o.bass, o.hold = i in self.bon, 14
        if self.slices:
            o.slices = [(0.0, SLICE[ch], {"K": 118, "S": 124, "g": 84, "o": 104, ".": 92}[ch], 0.95, "snare")]
            o.slices += [(s / 6, 64, int(o.vel[SNARE, s]), 0.15, "snare") for s in range(1, 6) if o.hit[SNARE, s]]
        return o


class GrooveGen(GR.GenreGen):
    """See the module text.  step() returns what GenreGen.step returns; `yore`, `tone_of`, `heavy` and `slide` are for the player."""

    def __init__(self, model, head, genre=None, seed=0, mix=None, voice=None, flavor=0.5, vary=0.6, warm=64):
        self.weights = {s: 0.0 for s in STYLES}
        self.owner = {g: None for g in GROUP_AT}
        self.play = {"trap": Trap(), "baile": Baile(), "dnb": Dnb()}
        self.flavor, self.vary, self.root = float(flavor), float(vary), "E"
        super().__init__(model, head, genre=genre, seed=seed, mix=mix, voice=voice)
        self.ctx = Context(self)
        self.idx = {d: i for i, d in enumerate(model.descriptors)}
        n = len(LANES)
        self.habit, self.nseen, self.seen = np.zeros((16, n)), np.zeros(16), np.zeros((16, n))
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

    # -- who plays what ------------------------------------------------------------------------------
    def set_mix(self, mix):
        """The three genre weights as they are (not normalised): what is missing to 1 is `game`."""
        w = np.maximum(np.asarray(mix, dtype=F32), 0.0)
        if w.shape != (len(GR.STYLES),):
            raise ValueError(f"mix needs {len(GR.STYLES)} weights")
        s = float(w.sum())
        if s > 1.0:
            w = w / s
        self.weights = {**dict(zip(GR.STYLES, (float(x) for x in w))), "game": max(0.0, 1.0 - s)}
        if s > 0.02:                              # the heads and the overlay keep the last genre colour when there is none
            self.mix = (w / w.sum()).astype(F32)
        elif not hasattr(self, "mix") or float(np.sum(self.mix)) < 0.5:
            self.mix = np.ones(len(GR.STYLES), F32) / len(GR.STYLES)
        self.genre_idx = int(np.argmax(self.mix))
        self.genre = GR.STYLES[self.genre_idx]

    def _owners(self):
        """The parts change hands one after another; asked at half-bar lines."""
        for g, u in GROUP_AT.items():
            c, who = 0.0, STYLES[-1]
            for s in STYLES:
                c += self.weights.get(s, 0.0)
                if c > u:
                    who = s
                    break
            if who != self.owner[g]:
                if who in self.play and who not in self.owner.values():
                    self.play[who].fresh = True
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
        return next(t for top, t in TRAP_LEADS if self.play["trap"].point < top)

    # -- one 16th ------------------------------------------------------------------------------------
    def _knobs(self, desc):
        v = lambda name, mid, gain: float(np.clip(gain * (float(desc[self.idx[name]]) - mid), -2.0, 2.0)) if name in self.idx else 0.0
        return dict(ornament=v("drum_density", 0.264, 5.0), low=v("bass_density", 0.376, 3.0), sync=v("syncopation", 0.264, 2.5),
                    four=float(desc[self.idx["kick_on_beat"]]) if "kick_on_beat" in self.idx else 0.0, flavor=self.flavor, vary=self.vary)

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
        ll = 64 if self.owner["lead"] == "dnb" else 32
        i, n = T % ll, T % PHRASE
        if n == 0:
            self.leadmem = {}
        answer = n >= PHRASE - 16 or (64 <= n < 72)     # an answer in the middle of the phrase and at its end
        if i in self.leadmem and not answer:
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
            self._owners()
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

        k = self._knobs(desc)
        c = self.ctx
        c.set(dev, k, lambda: self._pitch(vbp, temp, bass_mask))
        key = (self.root, None if bass_mask is None else np.asarray(bass_mask).tobytes())
        if key != self._key:                      # another key or scale: the loops keep their rhythm and take new notes
            self._key = key
            for p in self.play.values():
                p.pit = {}
        outs, game = {}, None
        for s in set(self.owner.values()):
            if s == "game":
                game = self._game(o, T, temp, bass_mask, k["four"])
                outs[s] = game[0]
            else:
                p = self.play[s]
                if p.fresh or T % PHRASE == 0:
                    p.begin(T, c)
                outs[s] = p.step(T, c)

        # the bass: one voice, of the genre that owns it
        who = self.owner["bass"]
        self.slide = False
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
        if k["four"] >= 0.9 and self.owner["back"] != "game":
            hits[KICK, 0] = q % 4 == 0
            vels[KICK, 0] = 118
        if bs == ONSET and self.heavy and hits[KICK].any():
            hits[KICK] = 0                        # the 808 and the kick are one voice of the cartridge: the 808 strikes for both
        back = outs[self.owner["back"]]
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
        flags = np.array([hits[KICK].any(), hits[SNARE].any() or hits[CLAP].any(), hits[HAT].any() or hits[OHAT].any()], F32)
        self.prev = m.events_to_input(flags, bs, bp, ls, lp)
        self.prev_lf = hits.any(-1).astype(np.uint8)
        self.past = np.concatenate([hits.reshape(1, len(LANES) * 6), self.past[:-1]], axis=0)
        self.last_events = pevs
        self.t += 1
        return tuple(int(x) for x in flags), (bs, bp), (ls, lp), pevs
