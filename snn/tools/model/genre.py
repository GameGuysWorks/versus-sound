"""Genre-mode generation with the frozen SNN and the 6-slot drum readout head (numpy only).

The base model is build/model/snn_np.npz (as snn_np.py) and the head is build/model/synth_head.npz
(export_head.py writes it from build/model/synth_head.pt).  One step is one 16th; the head outputs
8 lanes x 6 slots inside the 16th.  No torch on this path (live.py imports this).
"""
import json
import math
import os

import numpy as np

from model import synth as Y, snn_np as S

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DEFAULT_HEAD = os.path.join(ROOT, "build", "model", "synth_head.npz")
DEFAULT_VOICE = os.path.join(ROOT, "build", "model", "synth_voice.npz")
STYLES = Y.STYLES
LANES = Y.LANES
KEYS = Y.KEYS
DUR_TICKS = Y.LANE_DUR_TICKS
F32 = np.float32
REST, ONSET, HOLD = S.REST, S.ONSET, S.HOLD

try:
    _erf_v = np.vectorize(math.erf, otypes=[np.float64])
except Exception:  # pragma: no cover
    _erf_v = None


def _gelu(x):
    x64 = np.asarray(x, dtype=np.float64)
    e = _erf_v(x64 / math.sqrt(2.0))
    return (0.5 * x64 * (1.0 + e)).astype(F32)


class Head:
    """numpy readout head; weights and meta come from build/model/synth_head.npz."""

    def __init__(self, path=None):
        d = np.load(path or DEFAULT_HEAD, allow_pickle=False)
        self.meta = json.loads(str(d["meta"]))
        self.hist = int(self.meta["hist"])
        self.in_dim = int(self.meta["in_dim"])
        self.styles = list(self.meta["styles"])
        self.lanes = list(self.meta["lanes"])
        self.l0w = d["l0_w"].astype(F32)
        self.l0b = d["l0_b"].astype(F32)
        self.l2w = d["l2_w"].astype(F32)
        self.l2b = d["l2_b"].astype(F32)
        self.hw = d["hit_w"].astype(F32)
        self.hb = d["hit_b"].astype(F32)
        self.vw = d["vel_w"].astype(F32)
        self.vb = d["vel_b"].astype(F32)

    def forward(self, x):
        x = np.asarray(x, dtype=F32)
        if x.ndim == 1:
            x = x[None]
        h = _gelu(x @ self.l0w.T + self.l0b)
        h = _gelu(h @ self.l2w.T + self.l2b)
        hit = h @ self.hw.T + self.hb
        vel = (1.0 / (1.0 + np.exp(-np.clip(h @ self.vw.T + self.vb, -40, 40)))) * 127.0
        return hit.astype(F32), vel.astype(F32)


def _voice_prev(bs, bp, ls, lp):
    """One-hot previous voice state/pitch vector (3 + 36 + 3 + 48 = 90)."""
    v = np.zeros(90, F32)
    v[int(bs)] = 1.0
    if bp >= 0:
        v[3 + int(bp)] = 1.0
    v[39 + int(ls)] = 1.0
    if lp >= 0:
        v[42 + int(lp)] = 1.0
    return v


class VoiceHead:
    """numpy bass/lead readout head (build/model/synth_voice.npz, export_voice.py)."""

    def __init__(self, path=None):
        d = np.load(path or DEFAULT_VOICE, allow_pickle=False)
        self.meta = json.loads(str(d["meta"]))
        self.in_dim = int(self.meta["in_dim"])
        self.styles = list(self.meta["styles"])
        self.l0w = d["l0_w"].astype(F32)
        self.l0b = d["l0_b"].astype(F32)
        self.l2w = d["l2_w"].astype(F32)
        self.l2b = d["l2_b"].astype(F32)
        self.bs = d["bs_w"].astype(F32), d["bs_b"].astype(F32)
        self.bp = d["bp_w"].astype(F32), d["bp_b"].astype(F32)
        self.ls = d["ls_w"].astype(F32), d["ls_b"].astype(F32)
        self.lp = d["lp_w"].astype(F32), d["lp_b"].astype(F32)

    def forward(self, x):
        x = np.asarray(x, dtype=F32)
        if x.ndim == 1:
            x = x[None]
        h = _gelu(x @ self.l0w.T + self.l0b)
        h = _gelu(h @ self.l2w.T + self.l2b)
        def lin(p):
            w, b = p
            return (h @ w.T + b).astype(F32)
        return lin(self.bs), lin(self.bp), lin(self.ls), lin(self.lp)


def sigmoid(x):
    x64 = np.asarray(x, dtype=np.float64)
    return 1.0 / (1.0 + np.exp(-np.clip(x64, -40.0, 40.0)))


class GenreGen:
    """One 16th step of the base SNN + sampler of the 6-slot head (numpy, batch 1).

    step(desc, z, style, temp, bass_mask, lead_mask) returns
      ((kick, snare_clap, hat_ohat) flags, (bass_state, bass_pitch),
       (lead_state, lead_pitch), [(frac, key, vel, dur_frac, lane), ...])
    The returned flags/events are for the current 16th; the base SNN gets those flags as its
    drum feedback for the next step.
    """

    def __init__(self, model, head, genre=None, seed=0, yore=None, mix=None, voice=None):
        self.m = model
        self.head = head
        self._fixed_yore = yore
        self.rng = np.random.default_rng(seed)
        self.state = model.init_state()
        self.t = 0
        self.prev = np.zeros(model.n_event, F32)
        self.bs = self.ls = REST
        self.bp = self.lp = -1
        if voice is None:
            try:
                voice = VoiceHead()
            except OSError:
                voice = None
        self.voice = voice
        self.prev_voice = _voice_prev(REST, -1, REST, -1)
        self.prev_lf = np.zeros(len(LANES), np.uint8)
        self.past = np.zeros((head.hist, len(LANES) * 6), np.uint8)
        self.last_events = None
        if mix is None:
            if genre not in STYLES:
                raise KeyError(f"unknown genre {genre!r}; choose one of {', '.join(STYLES)}")
            mix = np.zeros(len(STYLES), F32)
            mix[STYLES.index(genre)] = 1.0
        self.mix = np.asarray(mix, dtype=F32)
        self.set_mix(self.mix)

    def set_mix(self, mix):
        w = np.asarray(mix, dtype=F32)
        if w.shape != (len(STYLES),):
            raise ValueError(f"mix needs {len(STYLES)} weights")
        s = float(w.sum())
        self.mix = (w / s if s > 0 else np.ones(len(STYLES), F32) / len(STYLES)).astype(F32)
        self.genre_idx = int(np.argmax(self.mix))
        self.genre = STYLES[self.genre_idx]
        self.yore = float(self._fixed_yore) if self._fixed_yore is not None else 2.0 * float(self.mix[2])

    def restart(self):
        self.t = 0
        self.prev_lf[:] = 0
        self.past[:] = 0

    def _draw(self, lg):
        p = np.exp(lg - lg.max())
        c = np.cumsum(p)
        return int(min(len(c) - 1, np.searchsorted(c, self.rng.random() * c[-1], side="right")))

    def _state(self, logits, prev_state, temp):
        lg = logits.astype(np.float64) / temp
        if prev_state == REST:
            lg[HOLD] = -np.inf
        return self._draw(lg)

    def _vstate(self, logits, prev_state, temp):
        lg = logits.astype(np.float64) / temp
        if prev_state == REST:
            lg[HOLD] = -np.inf
        return int(np.argmax(lg))

    def _pitch(self, logits, temp, mask):
        lg = logits.astype(np.float64) / temp
        if mask is not None:
            lg = np.where(mask, lg, -np.inf)
        return self._draw(lg)

    def step(self, desc, z, style, temp=1.0, bass_mask=None, lead_mask=None, mix=None):
        if mix is not None:
            self.set_mix(mix)
        m = self.m
        pos = m.pos_input(self.t)
        x = np.concatenate([self.prev, pos, np.asarray(desc, F32), np.asarray(z, F32),
                            np.asarray(style, F32)])
        lg, spikes, self.state = m.step(x, self.state)
        o = m.split(lg)
        if self.voice is not None:
            vf = np.concatenate([np.concatenate(spikes).astype(F32), pos, self.mix, self.prev_voice])
            vbs, vbp, vls, vlp = self.voice.forward(vf)
            bs = self._vstate(vbs[0], self.bs, temp)
            ls = self._vstate(vls[0], self.ls, temp)
            bp_new = self._pitch(vbp[0], temp, bass_mask)
            lp_new = self._pitch(vlp[0], temp, lead_mask)
        else:
            bs = self._state(o["bass_state"], self.bs, temp)
            ls = self._state(o["lead_state"], self.ls, temp)
            bp_new = self._pitch(o["bass_pitch"], temp, bass_mask)
            lp_new = self._pitch(o["lead_pitch"], temp, lead_mask)
        bp = bp_new if bs == ONSET else self.bp if bs == HOLD else -1
        lp = lp_new if ls == ONSET else self.lp if ls == HOLD else -1
        self.bs, self.ls, self.bp, self.lp = bs, ls, bp, lp
        self.prev_voice = _voice_prev(bs, bp, ls, lp)
        g = self.mix
        feat = np.concatenate([np.concatenate(spikes).astype(F32), pos, g,
                               self.prev_lf.astype(F32), self.past.reshape(-1).astype(F32)])
        hl, vel = self.head.forward(feat)
        prob = sigmoid(hl[0])
        hits = (self.rng.random(len(LANES) * 6) < prob).astype(np.uint8).reshape(len(LANES), 6)
        vels = np.clip(np.rint(vel[0]), 40, 127).astype(int).reshape(len(LANES), 6)
        pevs = []
        for li, lane in enumerate(LANES):
            for s in range(6):
                if hits[li, s]:
                    frac = s / 6.0
                    dur = min(0.999 - frac, DUR_TICKS[lane] / 6.0)
                    pevs.append((frac, int(KEYS[lane]), int(vels[li, s]), float(max(0.05, dur)), lane))
        flags = np.array([int(hits[0].any()),
                          int(hits[1].any() or hits[2].any()),
                          int(hits[4].any() or hits[5].any())], F32)
        self.prev = m.events_to_input(flags, bs, bp, ls, lp)
        self.prev_lf = hits.any(-1).astype(np.uint8)
        self.past = np.concatenate([hits.reshape(1, len(LANES) * 6), self.past[:-1]], axis=0)
        self.last_events = pevs
        self.t += 1
        return tuple(int(v) for v in flags), (bs, bp), (ls, lp), pevs


def run_sequence(model, head, genre=None, bars=8, desc=None, z=None, style=None, temp=1.0,
                 root=None, scale="minor", seed=0, yore=None, mix=None):
    """Run numpy GenreGen for bars*16 steps and return a seq dict for generate.to_events."""
    desc = model.defaults if desc is None else desc
    z = np.zeros(model.n_z, F32) if z is None else z
    style = model.style_vec("nes") if style is None else style
    bm = model.scale_mask(root, scale, "bass") if root else None
    lm = model.scale_mask(root, scale, "lead") if root else None
    gen = GenreGen(model, head, genre, seed=seed, yore=yore, mix=mix)
    drums, bs, bp, ls, lp, drum_events = [], [], [], [], [], []
    for t in range(bars * 16):
        dr, b, l, pevs = gen.step(desc, z, style, temp, bm, lm)
        drums.append(dr)
        bs.append(b[0]); bp.append(b[1]); ls.append(l[0]); lp.append(l[1])
        for frac, key, vel, dur_frac, lane in pevs:
            tick = t * 6 + int(round(frac * 6))
            drum_events.append((tick, key, vel, dur_frac * 6.0, lane))
    pat = gen.genre
    return {"pattern": pat, "genre": pat, "mix": [float(x) for x in gen.mix],
            "yore_ticks": float(gen.yore),
            "drum_events": drum_events, "drums": np.array(drums, np.int64),
            "bass_state": np.array(bs, np.int64), "bass_pitch": np.array(bp, np.int64),
            "lead_state": np.array(ls, np.int64), "lead_pitch": np.array(lp, np.int64)}
