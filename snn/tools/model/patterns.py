"""Genre pattern layer outside the SNN: a 96-tick grid (1 F8 = 1/24 beat) with drum lanes and swing.

The SNN still runs one step per 16th note (and still makes the bass and lead notes). The rhythm is
taken from a named template in patterns.json on a much finer grid: one bar is 96 ticks, one 16th is
6 ticks (the same ticks as the fc85 song table's F8 numbers). That grid holds 16ths, 32nds
(every 3 ticks) and 16th triplets (every 4 ticks) without rounding.

Each template lane is one drum and a row of `bars * 16` cells of 6 characters (one cell per 16th):

  X  hit, p 0.97, velocity 120      x  hit, p 0.82, velocity 105
  o  hit, p 0.55, velocity 88       -  soft hit / ghost, p 0.18, velocity 64
  .  rest (nothing)
  ?  at the first tick of the 16th: 1 if the SNN wanted that drum lane (prob from the model's logits)

A lane whose `model` is 0 (kick), 1 (snare/clap) or 2 (hat/ohat) is mixed with the SNN by
`strength`: 1 is the template as written (the genre's backbone), lower lets the SNN in without
breaking that backbone. The `X` hits and the sub-step ornaments (slots 1..5) always keep the
template's probability; the other hits at the start of a 16th blend the template's probability with
the SNN's, and at a 16th where the lane is empty (`.`) the SNN may add its own hit with probability
(1 - strength) x the SNN's probability, at a velocity that follows that probability. A template's
own `strength` (patterns.json, default 1) is used when none is given.

What goes back to the SNN as its drum feedback is only the template's backbone (`X` at the first
tick of a 16th) that actually sounded. The optional hits and ornaments are not fed back: the SNN
was trained on its own sparse drums, and when the template's dense hits (a hat almost every 16th)
came back as "a hat just sounded" its own drum probabilities sank to almost zero. With the backbone
alone the SNN keeps a real say in the optional hits and empty 16ths while the groove stays. The
returned `flags` still say which model lanes sounded in this 16th (for descriptors), while
`feedback` is the 3-lane backbone vector for the SNN's previous-event input. `swing` delays all
events of odd 16th cells by 0..2 ticks, still inside the cell.

Templates are agent-written provisional patterns [P] (docs/decisions.md DR-006/DR-007/DR-009/DR-010); no
reference song, MIDI, FLP or sample is included.

numpy only, like snn_np.py: live.py imports this without torch.
"""
import json
import os

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
PATTERNS_PATH = os.path.join(HERE, "patterns.json")
TICKS_PER_16TH = 6
TICKS_PER_BAR = 96
CELL_CHARS = 6
CHAR_P = {"X": 0.97, "x": 0.82, "o": 0.55, "-": 0.18, ".": 0.0}
CHAR_VEL = {"X": 120, "x": 105, "o": 88, "-": 64, ".": 0, "?": 100}
STATE_REST, STATE_ONSET, STATE_HOLD = 0, 1, 2


def _validate(name, p):
    if not isinstance(p.get("bars"), int) or p["bars"] < 1:
        raise ValueError(f"pattern {name}: bars must be a positive integer")
    n_cells = p["bars"] * 16
    sw = p.get("swing", 0.0)
    if not isinstance(sw, (int, float)) or not 0.0 <= sw <= 1.0:
        raise ValueError(f"pattern {name}: swing must be 0..1")
    st = p.get("strength", 1.0)
    if not isinstance(st, (int, float)) or not 0.0 <= st <= 1.0:
        raise ValueError(f"pattern {name}: strength must be 0..1")
    lanes = p.get("lanes")
    if not isinstance(lanes, list) or not lanes:
        raise ValueError(f"pattern {name}: lanes must be a non-empty list")
    seen = set()
    for ln in lanes:
        ln_name = ln.get("name")
        if not isinstance(ln_name, str) or not ln_name or ln_name in seen:
            raise ValueError(f"pattern {name}: lane names must be unique strings, got {ln_name!r}")
        seen.add(ln_name)
        if not isinstance(ln.get("key"), int) or not 0 <= ln["key"] <= 127:
            raise ValueError(f"pattern {name}: lane {ln_name}: key must be a MIDI note 0..127")
        if "model" in ln and (not isinstance(ln["model"], int) or ln["model"] not in (0, 1, 2)):
            raise ValueError(f"pattern {name}: lane {ln_name}: model must be 0, 1 or 2")
        gate = ln.get("gate", 1.0)
        if not isinstance(gate, (int, float)) or not 0 < gate <= TICKS_PER_16TH:
            raise ValueError(f"pattern {name}: lane {ln_name}: gate must be in (0, {TICKS_PER_16TH}] ticks")
        pat = ln.get("pat")
        if not isinstance(pat, list) or len(pat) != n_cells:
            raise ValueError(f"pattern {name}: lane {ln_name}: pat must be {n_cells} cells (bars * 16)")
        for i, cell in enumerate(pat):
            if not isinstance(cell, str) or len(cell) != CELL_CHARS:
                raise ValueError(f"pattern {name}: lane {ln_name}: cell {i} must be {CELL_CHARS} characters")
            bad = set(cell) - set(CHAR_P) - {"?"}
            if bad:
                raise ValueError(f"pattern {name}: lane {ln_name}: cell {i} has unknown characters {sorted(bad)}")
            for j, ch in enumerate(cell):
                if ch == "?" and (j != 0 or "model" not in ln):
                    raise ValueError(f"pattern {name}: lane {ln_name}: cell {i}: "
                                     "'?' needs a lane with model and only works at the first tick")
    for voice in ("bass", "lead"):
        v = p.get(voice, {})
        if not isinstance(v, dict):
            raise ValueError(f"pattern {name}: {voice} must be an object")
        hold = v.get("hold", 1)
        if not isinstance(hold, int) or hold < 1:
            raise ValueError(f"pattern {name}: {voice}.hold must be an integer >= 1")
        if "glide" in v and (not isinstance(v["glide"], int) or not 0 <= v["glide"] <= 127):
            raise ValueError(f"pattern {name}: {voice}.glide must be a MIDI CC value 0..127")
        overlap = v.get("overlap", 1.0)
        if not isinstance(overlap, (int, float)) or not 0 <= overlap <= 4:
            raise ValueError(f"pattern {name}: {voice}.overlap must be 0..4 ticks")


def _load():
    with open(PATTERNS_PATH, encoding="utf-8") as f:
        raw = json.load(f)
    for name, p in raw.items():
        _validate(name, p)
    return raw


PATTERNS = _load()


def names():
    return tuple(PATTERNS)


def resolve(name):
    """None or 'none' -> None; otherwise a validated template (raises KeyError)."""
    if name in (None, "", "none"):
        return None
    if name not in PATTERNS:
        raise KeyError(f"unknown pattern {name!r}; choose one of {', '.join(names())} or none")
    return PATTERNS[name]


def default_swing(name):
    p = resolve(name)
    return float(p.get("swing", 0.0)) if p else 0.0


def default_strength(name):
    """The template's own strength (the SNN's share): 1 = template as written, lower = more SNN."""
    p = resolve(name)
    return float(p.get("strength", 1.0)) if p else 1.0


def swing_ticks(name, swing=None):
    """Odd 16ths are delayed by this many ticks (0..2)."""
    p = resolve(name)
    if p is None:
        return 0
    s = default_swing(name) if swing is None else float(swing)
    s = min(1.0, max(0.0, s))
    return int(s * 2 + 0.5)


def voice(name, which):
    p = resolve(name)
    if p is None:
        return {"hold": 1, "overlap": 0.0}
    return dict(p.get(which, {}))


def hold_steps(name, which):
    v = voice(name, which)
    return int(v.get("hold", 1))


def glide_cc(name, which):
    v = voice(name, which)
    return int(v.get("glide", 0))


def overlap_ticks(name, which):
    v = voice(name, which)
    return float(v.get("overlap", 1.0)) if "glide" in v else 0.0


class Hold:
    """Keeps a voice sounding for at least n 16ths after each onset unless a new onset comes."""

    def __init__(self, n=1):
        self.n = int(n)
        self.age = 0

    def apply(self, state, pitch, prev_pitch):
        if self.n <= 1:
            return state, pitch
        if state == STATE_ONSET:
            self.age = 1
            return state, pitch
        if state == STATE_HOLD:
            if self.age > 0:
                self.age += 1
            return state, pitch
        # REST: keep holding the previous note until it has lasted n steps
        if self.age > 0 and self.age < self.n and prev_pitch >= 0:
            self.age += 1
            return STATE_HOLD, prev_pitch
        self.age = 0
        return STATE_REST, -1


class Rhythm:
    """Samples one 16th's drum events from a template (all lanes, ticks inside the 16th).

    sample(step16, snn_p) takes the SNN's drum probabilities, shape (3,) or (batch, 3), and returns
    (events, flags, feedback): events is a list (one per batch item) of
    `(frac, key, velocity, dur_frac, lane_name)` sorted by time (frac and dur_frac are fractions of
    a 16th inside this 16th's cell); flags is the model's own 3-lane 16th flags for the lanes that
    sounded (shape (batch, 3)); feedback is the 3-lane vector for the SNN's previous-event input
    (the backbone `X` hits that actually sounded, shape (batch, 3)).
    """

    def __init__(self, name, seed=0, strength=None, swing=None, batch=1):
        self.name = None if resolve(name) is None else name
        self.pat = resolve(self.name)
        if strength is None:
            self.strength = default_strength(self.name)
        else:
            self.strength = float(strength)
        self.swing = swing                     # None: the template's default, else 0..1
        self.batch = int(batch)
        self.rng = np.random.default_rng([int(seed) & 0xFFFFFFFF, 0x51A7E])
        if self.pat is None:
            self.bars = 1
            self.cells = 0
            self.lanes = []
            self.bass_hold = self.lead_hold = 1
        else:
            self.bars = self.pat["bars"]
            self.cells = self.bars * 16
            self.lanes = self.pat["lanes"]
            self.bass_hold = hold_steps(self.name, "bass")
            self.lead_hold = hold_steps(self.name, "lead")

    @property
    def swing_ticks(self):
        if self.pat is None:
            return 0
        return swing_ticks(self.name, self.swing)

    def set_swing(self, swing):
        self.swing = swing

    def sample(self, step16, snn_p):
        if self.pat is None:
            raise ValueError("Rhythm.sample needs a pattern; pattern 'none' keeps the SNN's own drums")
        p_snn = np.asarray(snn_p, dtype=np.float64)
        if p_snn.ndim == 1:
            p_snn = p_snn[None, :]
        B = p_snn.shape[0]
        cell_idx = step16 % self.cells
        odd = (step16 % 2) == 1
        sh = self.swing_ticks
        strength = min(1.0, max(0.0, self.strength))
        events = [[] for _ in range(B)]
        flags = np.zeros((B, 3), np.int64)
        feedback = np.zeros((B, 3), np.int64)
        for b in range(B):
            ev = events[b]
            for ln in self.lanes:
                cell = ln["pat"][cell_idx]
                key, gate = ln["key"], float(ln.get("gate", 1.0))
                model = ln.get("model")
                lane = ln["name"]
                for slot, ch in enumerate(cell):
                    vel = None
                    if ch == ".":
                        if slot == 0 and model is not None and strength < 1.0:
                            # the SNN may add its own hit in a 16th the template leaves empty
                            p_s = float(p_snn[b, model])
                            p = (1.0 - strength) * p_s
                            vel = int(round(70 + 50 * p_s))
                        else:
                            continue
                    elif ch == "?":
                        p = float(p_snn[b, model]) if model is not None else 0.0
                    else:
                        pt = CHAR_P[ch]
                        if slot == 0 and model is not None and ch != "X":
                            # the optional hits of a 16th follow the SNN as the strength goes down
                            p = strength * pt + (1.0 - strength) * float(p_snn[b, model])
                        else:
                            # the backbone (`X`) and the sub-step ornaments stay the template's
                            p = pt
                    if p <= 0.0 or self.rng.random() >= p:
                        continue
                    slot2 = min(CELL_CHARS - 1, slot + sh) if odd else slot
                    frac = slot2 / 6.0
                    dur = min(gate, CELL_CHARS - slot2) / 6.0
                    ev.append((frac, key, vel if vel is not None else int(CHAR_VEL[ch]), dur, lane))
                    if model is not None:
                        flags[b, model] = 1
                        if slot == 0 and ch == "X":
                            feedback[b, model] = 1
            ev.sort(key=lambda x: x[0])
        return events, flags, feedback
