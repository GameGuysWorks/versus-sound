"""The spiking model's generation step with numpy only (no torch), for the machine that plays (DR-005).

The weights and the constants come from build/model/snn_np.npz, which export_np.py writes from the
trained snn.pt (and checks against torch). This file computes the same step as snn.SeqSNN.step and
generate.Generator.step, for one sequence at a time; the encoder is not needed (the knobs set z).

    from model import snn_np as S
    m = S.load()
    gen = S.Generator(m, seed=0)
    drums, (bass_state, bass_pitch), (lead_state, lead_pitch) = gen.step(desc, z, style, temp, bass_mask, lead_mask)
"""
import json
import os

import numpy as np

from model import patterns as P

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_PATH = os.path.join(ROOT, "build", "model", "snn_np.npz")
REST, ONSET, HOLD = 0, 1, 2
SCALES = {"chromatic": list(range(12)), "major": [0, 2, 4, 5, 7, 9, 11], "minor": [0, 2, 3, 5, 7, 8, 10],
          "dorian": [0, 2, 3, 5, 7, 9, 10], "phrygian": [0, 1, 3, 5, 7, 8, 10],
          "minor_pent": [0, 3, 5, 7, 10], "harmonic": [0, 2, 3, 5, 7, 8, 11]}
NOTE = {"C": 0, "C#": 1, "D": 2, "D#": 3, "E": 4, "F": 5, "F#": 6, "G": 7, "G#": 8, "A": 9, "A#": 10, "B": 11}
DRUM_KEYS = (36, 38, 42)
LINE_BYTES = 312
F32 = np.float32


class Layer:
    """One recurrent ALIF layer (snn.ALIF): w_in (n_in, n), w_rec (n, n) with no self-connection."""

    def __init__(self, d, name):
        self.w_in = d[f"{name}_w_in"]
        self.b = d[f"{name}_b"]
        self.w_rec = d[f"{name}_w_rec"]
        self.alpha = d[f"{name}_alpha"]
        self.rho = d[f"{name}_rho"]
        self.beta = d[f"{name}_beta"]
        self.n = len(self.b)

    def init_state(self):
        z = np.zeros(self.n, F32)
        return z, z.copy(), z.copy()

    def __call__(self, x, state):
        v, a, s = state
        i = (x @ self.w_in + self.b) + s @ self.w_rec
        theta_prev = F32(1.0) + self.beta * a
        a = self.rho * a + (F32(1.0) - self.rho) * s
        v = self.alpha * v + (F32(1.0) - self.alpha) * i - s * theta_prev
        theta = F32(1.0) + self.beta * a
        s = ((v - theta) / theta > 0).astype(F32)
        return s, (v, a, s)


class Model:
    def __init__(self, path=None):
        d = np.load(path or DEFAULT_PATH, allow_pickle=False)
        self.meta = json.loads(str(d["meta"]))
        self.l1 = Layer(d, "l1")
        self.l2 = Layer(d, "l2")
        self.w_out = d["out_w"]
        self.b_out = d["out_b"]
        m = self.meta
        self.styles = m["styles"]
        self.descriptors = m["descriptors"]
        self.defaults = [m["descriptor_defaults"][k] for k in self.descriptors]
        self.n_event, self.n_pos, self.n_z, self.n_style = m["n_event"], m["n_pos"], m["n_z"], m["n_style"]
        self.bass_lo, self.bass_n, self.lead_lo, self.lead_n = m["bass_lo"], m["bass_n"], m["lead_lo"], m["lead_n"]
        self.n_state = m["n_state"]
        self.n_drum = m["n_drum"]

    def init_state(self):
        return self.l1.init_state(), self.l2.init_state()

    def step(self, x, state):
        """x (n_in,) one step's input; returns logits (n_event,), the spikes of both layers, the new state."""
        s1, st1 = self.l1(x, state[0])
        s2, st2 = self.l2(np.concatenate([s1, x]), state[1])
        return np.concatenate([s1, s2]) @ self.w_out + self.b_out, (s1, s2), (st1, st2)

    def pos_input(self, t):
        p = np.zeros(self.n_pos, F32)
        p[t % 16] = 1
        p[16 + (t // 16) % 4] = 1
        return p

    def events_to_input(self, drums, bs, bp, ls, lp):
        x = np.zeros(self.n_event, F32)
        o = 0
        x[o:o + self.n_drum] = drums
        o += self.n_drum
        x[o + bs] = 1
        o += self.n_state
        if bp >= 0:
            x[o + bp] = 1
        o += self.bass_n
        x[o + ls] = 1
        o += self.n_state
        if lp >= 0:
            x[o + lp] = 1
        return x

    def split(self, lg):
        o, out = 0, {}
        for name, n in (("drums", self.n_drum), ("bass_state", self.n_state), ("bass_pitch", self.bass_n),
                        ("lead_state", self.n_state), ("lead_pitch", self.lead_n)):
            out[name] = lg[o:o + n]
            o += n
        return out

    def style_vec(self, spec):
        v = np.zeros(self.n_style, F32)
        for part in spec.split(","):
            name, _, w = part.partition(":")
            v[self.styles.index(name)] = float(w or 1)
        return v / v.sum()

    def scale_mask(self, root, scale, part):
        lo, n = (self.bass_lo, self.bass_n) if part == "bass" else (self.lead_lo, self.lead_n)
        keep = {(NOTE[root] + d) % 12 for d in SCALES[scale]}
        return np.array([(lo + i) % 12 in keep for i in range(n)])


def load(path=None):
    return Model(path)


class Generator:
    """Steps the model one 16th at a time; the knobs can change between steps (generate.Generator, batch 1).

    With a patterns.Rhythm, the drums of each 16th come from the high-resolution pattern layer
    (the SNN's drum feedback gets the template's backbone hits that actually sounded); the SNN still
    makes the bass and lead, with the pattern's minimum hold lengths applied.
    """

    def __init__(self, model, seed=0, rhythm=None):
        self.m = model
        self.rng = np.random.default_rng(seed)
        self.rhythm = rhythm
        self.bh = P.Hold(rhythm.bass_hold if rhythm is not None else 1)
        self.lh = P.Hold(rhythm.lead_hold if rhythm is not None else 1)
        self.last_events = None
        self.state = model.init_state()
        self.t = 0
        self.prev = np.zeros(model.n_event, F32)
        self.bs = self.ls = REST
        self.bp = self.lp = -1

    def _draw(self, lg):
        p = np.exp(lg - lg.max())
        c = np.cumsum(p)
        return int(min(len(c) - 1, np.searchsorted(c, self.rng.random() * c[-1], side="right")))

    def _state(self, logits, prev_state, temp):
        lg = logits.astype(np.float64) / temp
        if prev_state == REST:
            lg[HOLD] = -np.inf                     # a note can only be held if one sounds
        return self._draw(lg)

    def _pitch(self, logits, temp, mask):
        lg = logits.astype(np.float64) / temp
        if mask is not None:
            lg = np.where(mask, lg, -np.inf)
        return self._draw(lg)

    def step(self, desc, z, style, temp=1.0, bass_mask=None, lead_mask=None, drum_bias=None):
        m = self.m
        x = np.concatenate([self.prev, m.pos_input(self.t), np.asarray(desc, F32), np.asarray(z, F32),
                            np.asarray(style, F32)])
        lg, _, self.state = m.step(x, self.state)
        o = m.split(lg)
        dl = o["drums"].astype(np.float64)
        if drum_bias is not None:
            dl = dl + np.asarray(drum_bias, dtype=np.float64)
        p_drums = 1 / (1 + np.exp(-dl / temp))
        if self.rhythm is None:
            drums = (self.rng.random(m.n_drum) < p_drums).astype(int)
            events = None
            feedback = drums
        else:
            evs, flags, feedback = self.rhythm.sample(self.t, p_drums)
            events, drums, feedback = evs[0], flags[0], feedback[0]
        bs = self._state(o["bass_state"], self.bs, temp)
        ls = self._state(o["lead_state"], self.ls, temp)
        bp_new = self._pitch(o["bass_pitch"], temp, bass_mask)
        lp_new = self._pitch(o["lead_pitch"], temp, lead_mask)
        bp = bp_new if bs == ONSET else self.bp if bs == HOLD else -1
        lp = lp_new if ls == ONSET else self.lp if ls == HOLD else -1
        if self.rhythm is not None:
            bs, bp = self.bh.apply(bs, bp, self.bp)
            ls, lp = self.lh.apply(ls, lp, self.lp)
        self.bs, self.ls, self.bp, self.lp = bs, ls, bp, lp
        self.prev = m.events_to_input(feedback, bs, bp, ls, lp)
        self.last_events = events
        self.t += 1
        return tuple(int(v) for v in drums), (bs, bp), (ls, lp)
