"""Experimental genre layer outside the frozen SNN: procedural botanica MIDI (numpy only).

One style (`botanica`) with a continuous `grain` parameter (0 = sparse STONE GRN, 1 = dense
FOLEY GRN) and an `overlay=True` mode that keeps only the layers that do not collide with SNN
genres (PAD ch 2, TEX ch 3, and grain break-chop hits on ch 9: keys 60..67). 96 ticks per
bar (1 tick = 1/24 beat, 6 ticks per 16th, same grid as the live F8 clock). Geometric statistics
were read in aggregate from the user's reference projects (Fruity/Ableton note counts, durations,
off-grid ratios); no reference audio, samples, MIDI or project data is copied or used for training.

Layers / channels (follow the perform cartridge's MIDI table, README section 02):
  ch 0  bass  scale-root sub / long anchors
  ch 1  lead  organic plucks / sparse bells (monophonic)
  ch 2  pad   sustained quiet chords (PAD; default STRINGS, at most 2 notes)
  ch 3  tex   grain voice (TEX; program 2 STONE GRN or 3 FOLEY GRN + CC + held mono notes)
  ch 9  drums GM drum notes; grain also adds keys 60..67 (perform break chops)

`generate(style, seed, bars, root, scale, bpm, grain, overlay)` returns a seq dict with
`raw_events` [(tick96, channel, key, velocity, dur_ticks, lane), ...] and mono bass/lead state
arrays for generate.py --check's copy test.  `generate.py` turns raw_events into MIDI / a song table.
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from model import snn_np as S  # noqa: E402

STYLES = ("botanica",)
DEFAULT_GRAIN = 0.35
REST, ONSET = S.REST, S.ONSET
# SNN genre lanes use keys 36,37,38,39,42,46,54,69; the break-chop keys 60..67 are free to layer.
OVERLAY_DRUM_KEYS = frozenset(range(60, 68))
TICKS_PER_BAR = 96
TICKS_PER_BEAT = 24
TICKS_PER_16TH = 6
# reference-style pitch pools / lanes
DRUM_KEYS = {
    36: "kick", 37: "rim", 38: "snare", 39: "clap", 40: "snare",
    42: "hat", 44: "hat", 46: "ohat", 49: "crash", 51: "ride",
    54: "perc", 56: "perc", 60: "chop", 61: "chop", 62: "chop", 63: "chop",
    64: "chop", 65: "chop", 66: "chop", 67: "chop", 69: "shaker", 71: "clav",
}


def _rng_for(style, seed):
    return np.random.default_rng([int(seed) & 0xFFFFFFFF,
                                  sum(map(ord, style)) * 7919 + 101])


def _add(ev, tick, dur, ch, key, vel, lane, total):
    tick = int(round(tick))
    if tick < 0 or tick >= total:
        return
    dur = int(max(1, round(dur)))
    if tick + dur > total:
        dur = total - tick
    if dur <= 0:
        return
    ev.append((tick, int(ch), int(key), int(min(127, max(1, round(vel)))), dur, lane))


def _deg_pitch(root, scale, octave, deg):
    """Diatonic degree (`deg` may leave the octave) above root in 4/4 MIDI octaves (C1=24)."""
    iv = S.SCALES[scale]
    base = 24 + 12 * octave + S.NOTE[root]
    return base + 12 * (deg // len(iv)) + iv[deg % len(iv)]


def _scale_pool(root, scale, lo, hi):
    pcs = {(S.NOTE[root] + d) % 12 for d in S.SCALES[scale]}
    return [p for p in range(lo, hi + 1) if p % 12 in pcs]


def _jit(rng, tick, p=0.25, amt=1):
    if p > 0 and rng.random() < p:
        return tick + (amt if rng.random() < 0.5 else -amt)
    return tick


def _normalize_mono(notes):
    """notes: [(tick, dur, key, vel, lane)] -> non-overlapping sorted list."""
    notes = sorted(notes, key=lambda n: (n[0], n[2]))
    out = []
    for n in notes:
        tick, dur, key, vel, lane = n
        if tick < 0:
            continue
        dur = max(1, int(dur))
        if out and tick <= out[-1][0]:
            # keep the earlier onset; drop an exact same-tick duplicate
            if tick == out[-1][0]:
                continue
            tick = out[-1][0] + 1
        if out:
            prev = out[-1]
            if prev[0] + prev[1] > tick:
                prev = (prev[0], max(1, tick - prev[0]), prev[2], prev[3], prev[4])
                if prev[1] <= 0 or prev[0] + prev[1] <= prev[0]:
                    out.pop()
                else:
                    out[-1] = prev
        out.append((tick, dur, int(key), int(min(127, max(1, vel))), lane))
    return out


# -- motifs ------------------------------------------------------------------------------------
# (tick in two bars, duration ticks, scale degree offset from root around octave 4)
BOTANICA_LEAD = [
    [(0, 7, 7), (9, 4, 9), (15, 9, 8), (30, 4, 7), (36, 12, 9), (54, 5, 11), (63, 7, 9),
     (78, 4, 8), (84, 10, 7), (102, 4, 9), (111, 6, 10), (123, 6, 8), (138, 14, 7),
     (162, 8, 9), (174, 4, 11), (180, 10, 7)],
    [(0, 10, 8), (12, 4, 10), (21, 7, 9), (39, 6, 11), (48, 14, 7), (69, 3, 8), (75, 9, 10),
     (96, 5, 12), (108, 4, 10), (114, 10, 9), (132, 4, 8), (141, 8, 7), (156, 6, 9),
     (168, 14, 11)],
    [(3, 8, 7), (18, 5, 8), (27, 12, 9), (45, 4, 11), (54, 7, 10), (66, 4, 9), (72, 16, 7),
     (96, 6, 8), (105, 4, 9), (114, 9, 11), (129, 6, 10), (138, 4, 9), (147, 12, 7),
     (168, 5, 9), (177, 12, 8)],
    [(0, 6, 9), (6, 3, 10), (15, 9, 11), (30, 4, 9), (39, 12, 7), (57, 4, 8), (66, 8, 9),
     (81, 4, 10), (90, 9, 12), (108, 5, 10), (120, 12, 9), (138, 3, 8), (147, 6, 7),
     (162, 8, 8), (174, 4, 10), (183, 7, 11)],
]
GRANULAR_LEAD = [
    [(0, 8, 10), (24, 4, 12), (51, 6, 11), (78, 12, 9), (108, 4, 10), (132, 8, 13),
     (159, 5, 11), (180, 9, 9)],
    [(9, 5, 11), (30, 4, 9), (42, 10, 10), (72, 5, 12), (99, 4, 11), (120, 12, 9),
     (144, 4, 10), (165, 7, 12)],
    [(3, 6, 9), (27, 4, 11), (60, 12, 10), (87, 4, 12), (108, 5, 11), (135, 8, 13),
     (156, 4, 11), (180, 10, 9)],
]
BOTANICA_BASS = [
    [(0, 30, 0), (42, 24, 0), (72, 12, 4)],
    [(0, 24, 0), (30, 24, 0), (66, 18, 0)],
    [(0, 48, 0), (60, 12, 4)],
    [(6, 24, 0), (42, 30, 0)],
    [(0, 36, 0), (54, 18, 4), (78, 12, 0)],
]
GRANULAR_BASS = [
    [(0, 24, 0), (30, 18, 2), (60, 24, 4)],
    [(0, 24, 0), (30, 12, 0), (48, 30, 2)],
    [(6, 36, 0), (54, 18, 4), (78, 12, 0)],
    [(0, 42, 0), (54, 18, 4)],
]
BOTANICA_PERC_KEYS = [37, 39, 54, 56, 71]
BOTANICA_PERC_W = [0.28, 0.18, 0.20, 0.17, 0.17]
GRANULAR_DRUM_KEYS = [37, 38, 39, 42, 46, 54, 69, 71]


def _make_prog(rng):
    pools = [[0, 0, 5, 3], [0, 3, 5, 4], [0, 5, 3, 4], [0, 0, 3, 4], [0, 4, 5, 3]]
    prog = pools[int(rng.integers(len(pools)))]
    return prog


def _cc(msgs, tick, ch, num, val):
    msgs.append((int(round(tick)), bytes([0xB0 | int(ch), int(num),
                                           int(min(127, max(0, round(val))))])))


def _prog(msgs, tick, ch, prog):
    msgs.append((int(round(tick)), bytes([0xC0 | int(ch), int(prog & 0x7F)])))


def _curve(vals):
    return list(vals) + [vals[-1]]


def _at(vals, tick):
    x = min(len(vals) - 1.0, max(0.0, tick / float(TICKS_PER_BAR)))
    i = min(len(vals) - 2, int(x))
    if i < 0:
        return float(vals[0])
    f = x - i
    return vals[i] * (1.0 - f) + vals[i + 1] * f


def _lerp(a, b, t):
    return a + (b - a) * t


def _blend_weights(low, high, t, values):
    w = [(1.0 - t) * l + t * h for l, h in zip(low, high)]
    s = sum(w)
    return values, [x / s for x in w]


def _tex_grain_layer(rng, bars, root, scale, total, ev, grain=DEFAULT_GRAIN):
    """TEX (MIDI ch 4) as the perform cartridge's grain voice: program change + CC + held notes.

    grain 0..1 varies the character: 0 is sparse STONE GRN (program 2, long sparse grains, narrow
    CC density) and 1 is dense FOLEY GRN (program 3, short dense cloud, wider window/scatter).
    The program switches at 0.5; CC values follow the cartridge: 104 source, 105 start, 106 length,
    107 position, 108 window (>>4), 109 density (higher = denser), 110 grain length (higher =
    longer), 112 scan speed (64 stops), 84 position scatter.
    """
    t = min(1.0, max(0.0, float(grain)))
    msgs = []
    _prog(msgs, 0, 3, 2 if t < 0.5 else 3)
    wv, wp = _blend_weights([0.05, 0.15, 0.35, 0.45], [0.45, 0.40, 0.10, 0.05], t,
                           [24, 32, 40, 48])
    window = int(rng.choice(wv, p=wp))
    _cc(msgs, 0, 3, 104, 0)
    _cc(msgs, 0, 3, 105, 0)
    _cc(msgs, 0, 3, 106, 127)
    _cc(msgs, 0, 3, 108, window)
    _cc(msgs, 0, 3, 112, 64)
    probs = [_lerp(0.45, 0.18, t), _lerp(0.40, 0.55, t), _lerp(0.15, 0.27, t)]
    dens = [(_lerp(32, 42, t), _lerp(50, 60, t)),
            (_lerp(55, 75, t), _lerp(74, 94, t)),
            (_lerp(80, 100, t), _lerp(96, 120, t))]
    gdur = [(_lerp(96, 82, t), _lerp(116, 106, t)),
            (_lerp(78, 58, t), _lerp(98, 82, t)),
            (_lerp(62, 42, t), _lerp(80, 64, t))]
    jit_lo = _lerp(35, 50, t)
    jit_hi = _lerp(80, 100, t)
    levels = []
    cur = int(rng.choice(3, p=probs))
    for b in range(bars):
        if b == 0 or rng.random() >= 0.35:
            cur = int(rng.choice(3, p=probs))
        levels.append(cur)
    dens_v = _curve([int(rng.integers(int(round(dens[l][0])), int(round(dens[l][1])) + 1))
                     for l in levels])
    dur_v = _curve([int(rng.integers(int(round(gdur[l][0])), int(round(gdur[l][1])) + 1))
                    for l in levels])
    jit_v = _curve([int(rng.integers(int(round(jit_lo)), int(round(jit_hi)) + 1))
                    for _ in range(bars)])
    pos = []
    p = int(rng.integers(0, 40))
    for _ in range(bars):
        pos.append(p)
        p = (p + int(rng.choice([-28, -18, -10, 10, 18, 28]))) % 128
    pos_v = _curve(pos)
    last = {}
    for tick in range(0, total, TICKS_PER_BEAT):
        for num, vals in ((109, dens_v), (110, dur_v), (84, jit_v), (107, pos_v)):
            v = min(127, max(0, int(round(_at(vals, tick)))))
            if last.get(num) != v:
                _cc(msgs, tick, 3, num, v)
                last[num] = v
    # monophonic held TEX notes; the grain voice streams while a key is held
    pool = _scale_pool(root, scale, 52, 84)
    ci = int(rng.integers(len(pool)))
    notes = []
    t0 = int(rng.integers(0, max(1, int(round(_lerp(18, 6, t))))))
    prev_end = 0
    rest_p = _lerp(0.48, 0.16, t)
    rest_lo = max(1, int(round(_lerp(18, 8, t))))
    rest_hi = max(rest_lo + 1, int(round(_lerp(60, 26, t))))
    dur_vals, dur_p = _blend_weights(
        [1 / 6, 1 / 6, 1 / 6, 0.0, 1 / 6, 1 / 6, 0.0, 1 / 6],
        [1 / 7, 1 / 7, 1 / 7, 1 / 7, 1 / 7, 1 / 7, 1 / 7, 0.0],
        t, [12, 18, 24, 30, 36, 48, 60, 72])
    gap_vals, gap_p = _blend_weights(
        [1 / 6, 0.0, 1 / 6, 0.0, 1 / 6, 1 / 6, 1 / 6, 1 / 6],
        [2 / 7, 1 / 7, 1 / 7, 1 / 7, 1 / 7, 1 / 7, 0.0, 0.0],
        t, [0, 3, 6, 9, 12, 18, 24, 36])
    vel_lo = int(round(_lerp(38, 44, t)))
    vel_hi = int(round(_lerp(92, 105, t)))
    jit_p = _lerp(0.18, 0.30, t)
    tt = t0
    while tt < total:
        if rng.random() < rest_p:
            tt += int(rng.integers(rest_lo, rest_hi + 1))
            continue
        dur = int(rng.choice(dur_vals, p=dur_p))
        if tt >= total:
            break
        start = max(prev_end, _jit(rng, tt, jit_p, 2))
        start = max(0, start)
        if start >= total:
            break
        dur = min(dur, total - start)
        if dur < 4:
            break
        ci = int(np.clip(ci + rng.integers(-3, 4), 0, len(pool) - 1))
        vel = int(rng.integers(vel_lo, vel_hi + 1))
        notes.append((start, dur, pool[ci], vel, "tex"))
        prev_end = start + dur
        tt = prev_end + int(rng.choice(gap_vals, p=gap_p))
    for n in _normalize_mono(notes):
        _add(ev, n[0], n[1], 3, n[2], n[3], n[4], total)
    return msgs


def _gen_botanica(rng, bars, root, scale, grain=DEFAULT_GRAIN):
    t = min(1.0, max(0.0, float(grain)))
    total = bars * TICKS_PER_BAR
    ev = []
    prog = _make_prog(rng)
    bar_deg = [prog[b % len(prog)] for b in range(bars)]
    # pads (ch2): long quiet cords, mostly on bar starts, some bars silent
    for b in range(bars):
        if b > 0 and rng.random() < 0.16 + 0.24 * t:
            continue
        d = bar_deg[b]
        dur = int(rng.choice([72, 84, 90, 96]))
        degs = [d, d + 4] if rng.random() < 0.55 else [d, d + 2]
        for j, dd in enumerate(degs):
            pitch = _deg_pitch(root, scale, 3, dd)
            if j == len(degs) - 1 and rng.random() < 0.28:
                pitch += 12
            _add(ev, b * 96, dur, 2, pitch, int(rng.integers(46, 74)), "pad", total)
    # bass (ch0): monophonic, long sub notes with occasional rests
    bass = []
    bass_pool = BOTANICA_BASS
    bi = int(rng.integers(len(bass_pool)))
    for b in range(bars):
        if b > 0 and rng.random() < 0.14 + 0.06 * t:
            continue
        if b == 0 or (b % 2 == 0 and rng.random() < 0.30):
            bass_pool = GRANULAR_BASS if rng.random() < t else BOTANICA_BASS
            bi = int(rng.integers(len(bass_pool)))
        for tick, dur, rel in bass_pool[bi]:
            tt = b * 96 + _jit(rng, tick, 0.12 if tick else 0.0, 1)
            pitch = _deg_pitch(root, scale, 1, bar_deg[b] + rel)
            if pitch > 47:
                pitch -= 12
            bass.append((tt, dur, pitch, int(rng.integers(78, 112)), "bass"))
    for tt, d, p, v, ln in _normalize_mono(bass):
        _add(ev, tt, d, 0, p, v, ln, total)
    # lead (ch1): repeating two-bar organic pluck motif with variations
    lead = []
    motif_pool = BOTANICA_LEAD
    m = int(rng.integers(len(motif_pool)))
    for b0 in range(0, bars, 2):
        if b0 > 0 and rng.random() < 0.35:
            motif_pool = GRANULAR_LEAD if rng.random() < t else BOTANICA_LEAD
            m = int(rng.integers(len(motif_pool)))
        for tick, dur, deg in motif_pool[m]:
            if tick >= (min(b0 + 2, bars) - b0) * 96:
                continue
            if rng.random() < 0.10 + 0.05 * t:
                continue
            deg2 = deg + (int(rng.choice([-1, 1])) if rng.random() < 0.10 else 0)
            pitch = _deg_pitch(root, scale, 4, deg2)
            if pitch < 52:
                pitch += 12
            if pitch > 93:
                pitch -= 12
            tt = b0 * 96 + tick
            if rng.random() < 0.22:
                tt = _jit(rng, tt, 1.0, 1)
            dur2 = max(2, dur + int(rng.integers(-1, 2)))
            lead.append((tt, dur2, pitch, int(np.clip(round(rng.normal(84, 11)), 48, 112)), "lead"))
    for tt, d, p, v, ln in _normalize_mono(lead):
        _add(ev, tt, d, 1, p, v, ln, total)
    msgs = _tex_grain_layer(rng, bars, root, scale, total, ev, t)
    # drums (ch9): sparse organic accents, off-grid flams and a light 4-bar fill
    for b in range(bars):
        base = b * 96
        if rng.random() < 0.74:
            _add(ev, base, int(rng.choice([2, 3, 4])), 9, 36,
                 int(rng.integers(74, 106)), "kick", total)
        if rng.random() < 0.28:
            tt = base + _jit(rng, int(rng.choice([24, 48, 66, 78])), 0.5, 1)
            _add(ev, tt, 3, 9, 36, int(rng.integers(62, 98)), "kick", total)
        # organic accents (rim / clap / perc / cowbell / clav)
        for _ in range(int(rng.integers(2, 5))):
            cell = int(rng.integers(16))
            slot = int(rng.choice([0, 1, 2, 3, 4, 5],
                                  p=[0.36, 0.12, 0.10, 0.16, 0.10, 0.16]))
            tt = base + cell * 6 + slot
            key = int(rng.choice(BOTANICA_PERC_KEYS, p=BOTANICA_PERC_W))
            _add(ev, tt, int(rng.choice([1, 2, 2, 3])), 9, key,
                 int(rng.integers(50, 104)), DRUM_KEYS[key], total)
        # light shaker / hat run
        if rng.random() < 0.55:
            key = int(rng.choice([42, 69, 46], p=[0.4, 0.4, 0.2]))
            cell0 = int(rng.integers(0, 13))
            n = int(rng.integers(1, 4))
            for j in range(n):
                tt = base + (cell0 + j * int(rng.choice([1, 2]))) * 6
                tt = _jit(rng, tt, 0.22, 1)
                _add(ev, tt, int(rng.choice([1, 2, 3])), 9, key,
                     int(rng.integers(42, 88)), DRUM_KEYS[key], total)
        if (b % 4 == 3 and rng.random() < 0.65) or rng.random() < 0.18:
            tt = base + 72
            for j in range(int(rng.integers(4, 8))):
                tt += int(rng.choice([1, 2, 3]))
                key = int(rng.choice([37, 39, 54, 56, 71]))
                _add(ev, tt, 1, 9, key, int(52 + j * 7 + rng.integers(-6, 7)),
                     DRUM_KEYS[key], total)
        # high grain adds clipped grain ticks and break-chop stutters (keys 60..67)
        for _ in range(int(rng.poisson(1.2 * t))):
            cell = int(rng.integers(16))
            slot = int(rng.choice([0, 1, 2, 3, 4, 5], p=[0.28, 0.14, 0.11, 0.18, 0.10, 0.19]))
            key = int(rng.choice([37, 38, 39, 42, 46, 54, 69, 71]))
            _add(ev, base + cell * 6 + slot, int(rng.choice([1, 2, 2, 3])), 9, key,
                 int(rng.integers(44, 102)), DRUM_KEYS[key], total)
        if (b % 4 == 2 and rng.random() < 0.65 * t) or rng.random() < 0.22 * t:
            start = base + int(rng.choice([24, 36, 48, 60, 72]))
            n = int(rng.integers(4, 9))
            tt = start
            key = int(rng.integers(60, 68))
            for _ in range(n):
                tt += int(rng.choice([1, 2, 2, 3]))
                _add(ev, tt, 1, 9, key, int(rng.integers(58, 112)), "chop", total)
                if rng.random() < 0.35:
                    key = int(rng.integers(60, 68))
    return ev, msgs


def _states_from_raw(raw, ch, bars):
    """16th-grid states/pitches for the copy check (mono channels 0/1)."""
    T = bars * 16
    st = np.zeros(T, np.int64)
    pi = np.full(T, -1, np.int64)
    notes = sorted((tick, dur, key) for tick, c, key, vel, dur, lane in raw if c == ch)
    for tick, dur, key in notes:
        s = int(round(tick / TICKS_PER_16TH))
        e = int(round((tick + dur) / TICKS_PER_16TH))
        s = min(T - 1, max(0, s))
        e = min(T, max(s + 1, e))
        st[s] = 1
        pi[s] = int(key)
        if e > s + 1:
            st[s + 1:e] = 2
            pi[s + 1:e] = int(key)
    return st, pi


def check_grain(grain):
    try:
        g = float(grain)
    except (TypeError, ValueError) as e:
        raise ValueError("grain must be a number in 0..1") from e
    if not np.isfinite(g) or g < 0.0 or g > 1.0:
        raise ValueError("grain must be 0..1")
    return g


def generate(style, seed=0, bars=8, root="E", scale="minor", bpm=120.0,
             grain=DEFAULT_GRAIN, overlay=False):
    if style not in STYLES:
        raise KeyError(f"unknown experimental style {style!r}; choose one of {', '.join(STYLES)}")
    if scale not in S.SCALES:
        raise KeyError(f"unknown scale {scale!r}")
    if root not in S.NOTE:
        raise KeyError(f"unknown root {root!r}")
    grain = check_grain(grain)
    bars = max(1, int(bars))
    rng = _rng_for(style, seed)
    total = bars * TICKS_PER_BAR
    ev, msgs = _gen_botanica(rng, bars, root, scale, grain)
    if overlay:
        # keep only the layers SNN genres do not use: PAD (ch2), TEX (ch3) and free grain drum keys
        ev = [e for e in ev
              if e[1] in (2, 3) or (e[1] == 9 and e[2] in OVERLAY_DRUM_KEYS)]
        msgs = [(t, m) for t, m in msgs if (m[0] & 0x0F) == 3]
    ev.sort(key=lambda e: (e[0], e[1], e[2]))
    # drop exact duplicate drum key hits at the same tick
    seen = set()
    out = []
    for e in ev:
        tick, ch, key, vel, dur, lane = e
        if tick < 0 or tick >= total:
            continue
        k = (tick, ch, key)
        if k in seen:
            continue
        seen.add(k)
        out.append((int(tick), int(ch), int(key), int(vel), int(dur), lane))
    # raw_msgs: sorted stably by tick so the TEX program change at tick 0 precedes its CCs
    msgs = [(int(t), bytes(m)) for t, m in msgs if 0 <= int(t) < total]
    msgs.sort(key=lambda x: x[0])
    st_b, pi_b = _states_from_raw(out, 0, bars)
    st_l, pi_l = _states_from_raw(out, 1, bars)
    return {"pattern": style, "genre": style, "extra": style, "style": style,
            "bpm": float(bpm), "bars": bars, "seed": int(seed), "root": root, "scale": scale,
            "grain": grain, "overlay": bool(overlay),
            "yore_ticks": 0.0, "swing_ticks": 0, "raw_events": out, "raw_msgs": msgs,
            "bass_state": st_b, "bass_pitch": pi_b,
            "lead_state": st_l, "lead_pitch": pi_l}


def summary(seq):
    bars = max(1, seq["bars"])
    by_ch = {}
    for tick, ch, key, vel, dur, lane in seq["raw_events"]:
        by_ch[ch] = by_ch.get(ch, 0) + 1
    n = len(seq["raw_events"])
    pitched = [e for e in seq["raw_events"] if e[1] != 9]
    offgrid = sum(1 for e in pitched if e[0] % 6 != 0)
    return {"style": seq["style"], "bars": bars, "seed": seq["seed"],
            "grain": round(float(seq.get("grain", DEFAULT_GRAIN)), 3),
            "overlay": bool(seq.get("overlay", False)),
            "events": n, "events_per_bar": round(n / bars, 2),
            "channels": {str(k): round(v / bars, 2) for k, v in sorted(by_ch.items())},
            "msgs": len(seq.get("raw_msgs", [])),
            "pitched_events": len(pitched),
            "pitched_off_16th": round(offgrid / max(1, len(pitched)), 3)}


# -- fused overlay: pads, TEX grain and chops that follow the SNN output ---------------------------
class FusedOverlay:
    """SNN-following overlay for --overlay-mode fused (numpy only).

    Call ``step(drums, bass_state, bass_pitch, lead_state, lead_pitch, mix)`` once per 16th and it
    returns ``[(frac_in_16th, bytes, part), ...]`` for PAD (ch 2), TEX (ch 3) and grain chops
    (ch 9, keys 60..67).  It reads the SNN genre output it is layered on:
      - PAD chords take their root from the SNN bass (or lead) pitch class at the bar start, voiced
        with 2 notes inside the key/scale.
      - TEX held notes take their pitch from the SNN lead/bass pitch (octave-folded to 52..84);
        the rhythm and grain length follow the SNN genre mix (dnb short/busy, trap long/sparse,
        baile mid/offbeat-ish), and the note stops when the SNN falls silent.
      - CC 109/110/84/108/107 follow the genre mix, ``grain`` (coarseness), SNN drum activity
        (energy) and the SNN pitch contour (position CC 107).
      - Break-chop bursts (ch 9 keys 60..67) are triggered by SNN snare/clap/rim/perc hits; their
        probability and length grow with ``grain`` and the baile/dnb mix.
    ``grain`` may be changed between calls (live knob); it is read every step.
    ``tex_mode`` (0 normal STONE/FOLEY by grain, 1 REC0 grain=BOWL GRN program 1, 2 REC1 grain=
    STONE GRN program 2, 3 REC0 loop=REC LOOP program 9) is checked at beat boundaries (every
    4 steps); the recorded REC0/REC1 containers come from fc85 Audio IN (see freedoom_sounds.py).
    ``front`` (set between calls; --groove loop's grain part) puts these layers before the genre: the
    grains no longer wait for the SNN's notes but play on through chord tones, from the break's own grains
    into the sparse or dense ones, and the PAD holds three-note chords for two bars.
    ``fit`` (set by --groove loop) keeps the grains far enough apart for their length.  The cartridge has two
    grain voices, so a denser rate cuts each grain before it has swelled: 10 to 14 dB quieter (measured).
    ``level`` is the TEX volume (CC 7) the player should send: the sources differ in loudness.
    """
    TEX_PROGRAMS = (None, 1, 2, 9)
    FRONT_SOURCES = ((4, 1, 2), (4, 3, 1))      # BREAK GRN first, then BOWL and STONE, or FOLEY and BOWL; four bars each
    FRONT_LEVEL = {1: 122, 2: 127, 3: 125, 4: 98}

    def __init__(self, style="botanica", seed=0, root="E", scale="minor", grain=DEFAULT_GRAIN,
                 tex_mode=0):
        if style not in STYLES:
            raise KeyError(f"unknown experimental style {style!r}")
        if scale not in S.SCALES:
            raise KeyError(f"unknown scale {scale!r}")
        if root not in S.NOTE:
            raise KeyError(f"unknown root {root!r}")
        self.style = style
        self.seed = int(seed)
        self.root = root
        self.scale = scale
        self.grain = check_grain(grain)
        self.tex_mode = _norm_tex_mode(tex_mode)
        self.front = self.fit = False
        self._pool = _scale_pool(root, scale, 48, 84)
        self.restart()

    def restart(self):
        self.t = 0
        self.energy = 0.0
        self.silent_steps = 0
        self.tex_active = None              # (key, off_tick_abs)
        self.pad_active = []                # [(key, off_tick_abs), ...] (<= 2)
        self.future = {}                    # abs_step -> [(tick_in_step, prio, msg, part)]
        self.last_lead = None
        self.last_bass = None
        self.last_voice = None
        self.cc_last = {}                   # CC number -> last sent value
        self.cur_prog = None
        self.pos = 0
        self.front_t = 0                    # steps since the grains came to the front
        self.chord = None                   # the scale pitch the front chords stand on
        self.chop_busy_until = 0
        self.rng = np.random.default_rng([self.seed & 0xFFFFFFFF, 0x46554E45])  # "FUSE"

    @property
    def level(self):
        if self.front:
            return self.FRONT_LEVEL.get(self.cur_prog, 112)
        return int(round(_lerp(64, 124, check_grain(self.grain))))

    def _front_pitch(self, lead):
        """A pitch for the grains in front: mostly a tone of the chord, sometimes the lead's."""
        if lead is not None and self.rng.random() < 0.35:
            return _fold_pitch(int(lead), 52, 84)
        base = self.chord if self.chord is not None else self._pool[0]
        return _fold_pitch(self._degree_pitch(base, int(self.rng.choice((0, 0, 2, 4, 4, 7, 8)))), 52, 84)

    def _front_chord(self, root_pitch, start, add):
        """Three notes for two bars: the bass note's pitch, a third or fifth, and a tone above."""
        pc = int(root_pitch if root_pitch is not None else self._pool[0]) % 12
        base = next((p for p in self._pool if p % 12 == pc), self._pool[0])
        self.chord = base
        keys = [base]
        for deg in (4, 8) if self.rng.random() < 0.5 else (2, 6) if self.rng.random() < 0.5 else (4, 9):
            key = self._degree_pitch(base, deg)
            if key not in keys:
                keys.append(key)
        dur = int(self.rng.choice((150, 168, 186)))
        for key in keys:
            add(start, 2, bytes([0x92, int(key), int(self.rng.integers(92, 118))]), "pad")
        self.pad_active = [(int(key), start + dur) for key in keys]

    def _degree_pitch(self, base, deg):
        """A scale pitch `deg` scale steps above `base` (both in the configured key)."""
        if base in self._pool:
            i = self._pool.index(base)
            return self._pool[min(len(self._pool) - 1, i + deg)]
        interval = S.SCALES[self.scale][deg % len(S.SCALES[self.scale])]
        p = base + interval + 12 * (deg // len(S.SCALES[self.scale]))
        while p > 84:
            p -= 12
        if p <= base:
            p += 12
        return p

    def step(self, drums=(), bass_state=REST, bass_pitch=None, lead_state=REST, lead_pitch=None,
             mix=None):
        g = check_grain(self.grain)
        tm = _norm_tex_mode(self.tex_mode)
        w = _norm_mix(mix)
        front = bool(self.front)
        self.front_t = self.front_t + 1 if front else 0
        start = self.t * 6
        cur = self.future.pop(self.t, [])

        def add(tick_abs, prio, msg, part):
            tick_abs = int(round(tick_abs))
            step_i, off = divmod(tick_abs, 6)
            ent = (off, prio, bytes(msg), part)
            if step_i < self.t:
                return
            if step_i == self.t:
                cur.append(ent)
            else:
                self.future.setdefault(step_i, []).append(ent)

        drum_list = [(int(tk), int(k), int(v), str(ln)) for tk, k, v, ln in (drums or ())]
        bass_on = int(bass_state) != REST and bass_pitch is not None
        lead_on = int(lead_state) != REST and lead_pitch is not None
        if bass_on:
            self.last_bass = int(bass_pitch)
        if lead_on:
            self.last_lead = int(lead_pitch)
        voice_pitch = None
        if lead_on:
            voice_pitch = int(lead_pitch)
        elif bass_on:
            voice_pitch = int(bass_pitch)
        if voice_pitch is not None:
            self.last_voice = voice_pitch
        active = bool(drum_list) or bass_on or lead_on
        hits = len(drum_list) + (0.6 if bass_on else 0.0) + (0.6 if lead_on else 0.0)
        self.energy = min(1.0, self.energy * 0.78 + 0.22 * min(1.0, hits / 2.0))
        self.silent_steps = 0 if active else self.silent_steps + 1

        # -- TEX grain control (program + CC) at beat boundaries ---------------------------------
        # Done before the TEX note logic so a program change stops the old held note state and
        # a note can start under the new program at the same beat.
        if self.t % 4 == 0:
            beat = self.t // 4
            if tm == 0 and front:
                prog = self.FRONT_SOURCES[int(g >= 0.5)][self.front_t // 64 % 3]
            elif tm == 0:
                prog = 2 if g < 0.5 else 3
            else:
                prog = self.TEX_PROGRAMS[tm]
            if self.cur_prog is None or self.cur_prog != prog:
                add(start, 0, bytes([0xC3, prog]), "tex")
                if self.cur_prog is not None and self.tex_active is not None:
                    add(start, 1, bytes([0x83, self.tex_active[0], 0]), "tex")
                    self.tex_active = None
                self.cur_prog = prog
            dens = 92 * w[0] + 48 * w[1] + 78 * w[2] + (g - 0.5) * 30 + 18 * self.energy
            glen = 46 * w[0] + 86 * w[1] + 64 * w[2] + (0.5 - g) * 20 - 10 * self.energy
            scat = 85 * w[0] + 50 * w[1] + 75 * w[2] + (g - 0.5) * 24 + 10 * self.energy
            win = 30 * w[0] + 40 * w[1] + 26 * w[2] + (0.5 - g) * 12
            pitch_pos = voice_pitch if voice_pitch is not None else self.last_voice
            if pitch_pos is not None:
                target = ((int(pitch_pos) % 12) * 9 + beat * 5) % 128
            else:
                target = (self.pos + 12) % 128
            stepmax = 18 + int(round(14 * w[0] + 8 * w[2] + 6 * w[1]))
            self.pos = int(np.clip(self.pos + max(-stepmax, min(stepmax, target - self.pos)), 0, 127))
            vals = {109: int(round(np.clip(dens, 15, 120))),
                    110: int(round(np.clip(glen, 20, 120))),
                    84: int(round(np.clip(scat, 10, 120))),
                    108: int(round(np.clip(win, 24, 48))),
                    107: self.pos}
            if front:                            # one long breath over eight bars, and the grains travel through the sound
                swell = 0.5 - 0.5 * float(np.cos(2 * np.pi * self.front_t / 128.0))
                vals.update({110: int(round(_lerp(104, 48, g) - 16 * swell)),
                             84: int(round(_lerp(26, 78, g) + 24 * swell)), 108: int(round(_lerp(48, 34, g))),
                             112: 64 + (1 if self.front_t // 64 % 2 == 0 else -1) * int(round(_lerp(5, 18, g)))})
            elif self.cc_last.get(112, 64) != 64:
                vals[112] = 64
            if self.fit:
                vals[109] = min(vals[109] if not front else 127, int(112.8 - 0.776 * vals[110]))
            if not self.cc_last:
                for num, val in ((104, 0), (105, 0), (106, 127), (108, vals[108]), (112, 64)):
                    add(start, 0, bytes([0xB3, num, val]), "tex")
                for num in (109, 110, 84, 107):
                    add(start, 0, bytes([0xB3, num, vals[num]]), "tex")
                    self.cc_last[num] = vals[num]
                self.cc_last[108] = vals[108]
            else:
                for num in (108, 109, 110, 84, 107, 112):
                    if num in vals and self.cc_last.get(num) != vals[num]:
                        add(start, 0, bytes([0xB3, num, vals[num]]), "tex")
                        self.cc_last[num] = vals[num]

        # -- TEX: held mono grain note following the SNN lead/bass pitch -------------------------
        if self.tex_active is not None and self.tex_active[1] <= start:
            add(max(start, self.tex_active[1]), 1, bytes([0x83, self.tex_active[0], 0]), "tex")
            self.tex_active = None
        if self.tex_active is not None and self.silent_steps > 4 and not front:
            add(start, 1, bytes([0x83, self.tex_active[0], 0]), "tex")
            self.tex_active = None
        tex_source = None
        if lead_on:
            tex_source = int(lead_pitch)
        elif bass_on:
            tex_source = int(bass_pitch)
        elif self.last_voice is not None and self.silent_steps <= 4:
            tex_source = self.last_voice
        if front:
            if self.tex_active is None and self.rng.random() < _lerp(0.30, 0.75, g):
                key = self._front_pitch(lead_pitch if lead_on else None)
                long = self.rng.random() >= g
                dur = int(self.rng.choice((36, 48, 72, 96) if long else (12, 15, 18, 24, 36)))
                at = start + int(self.rng.choice((0, 0, 2, 3, 4)))
                add(at, 2, bytes([0x93, key, int(self.rng.integers(100, 127))]), "tex")
                self.tex_active = (key, at + dur)
        elif tex_source is not None and self.silent_steps <= 4:
            new_key = _fold_pitch(tex_source, 52, 84)
            trigger = False
            if self.tex_active is None:
                trigger = self.rng.random() < 0.85
            else:
                lead_onset = int(lead_state) == S.ONSET and lead_on
                bass_onset = int(bass_state) == S.ONSET and bass_on
                if lead_onset:
                    p = 0.25 + 0.55 * w[0] + 0.15 * w[1] + 0.40 * w[2] + 0.20 * g
                    trigger = self.rng.random() < min(0.95, p)
                elif bass_onset and self.tex_active[0] != new_key:
                    p = 0.10 + 0.20 * w[0] + 0.35 * w[1] + 0.30 * w[2] + 0.25 * g
                    trigger = self.rng.random() < min(0.85, p)
            if trigger:
                if self.tex_active is not None:
                    add(start, 1, bytes([0x83, self.tex_active[0], 0]), "tex")
                gi = int(self.rng.choice(3, p=w))
                choices = ((6, 12, 18), (24, 36, 48), (12, 18, 24, 30))[gi]
                dur = int(self.rng.choice(choices))
                dur = max(6, int(round(dur * (1.0 - 0.35 * g) / 6.0)) * 6)
                if tm == 3:                 # REC LOOP: short slices of the recorded sample
                    dur = min(dur, 18)
                vel = int(np.clip(round(self.rng.integers(48, 100) + 8 * g), 40, 112))
                add(start, 2, bytes([0x93, int(new_key), vel]), "tex")
                self.tex_active = (int(new_key), start + dur)
        if self.tex_active is not None:
            ot = self.tex_active[1]
            if start <= ot < start + 6:
                add(ot, 1, bytes([0x83, self.tex_active[0], 0]), "tex")
                self.tex_active = None

        # -- PAD: 2-note chord at the bar start, rooted on the SNN bass/lead pitch class --------
        if self.t % 16 == 0:
            keep = front and self.front_t > 16 and self.chord is not None and self.t % 32 == 16
            self.pad_keep = []
            for key, off_tick in self.pad_active:
                if keep and off_tick >= start + 6:
                    self.pad_keep.append((key, off_tick))
                else:
                    add(max(start, off_tick), 1, bytes([0x82, key, 0]), "pad")
            self.pad_active = []
            root_pitch = None
            if bass_on:
                root_pitch = int(bass_pitch)
            elif lead_on:
                root_pitch = int(lead_pitch)
            elif self.last_bass is not None:
                root_pitch = self.last_bass
            elif self.last_lead is not None:
                root_pitch = self.last_lead
            elif self.last_voice is not None:
                root_pitch = self.last_voice
            if keep:
                self.pad_active = self.pad_keep       # the second bar of a chord
            elif front:
                self._front_chord(root_pitch, start, add)
            elif root_pitch is not None and self.silent_steps < 8:
                pc = root_pitch % 12
                bases = [p for p in self._pool if p % 12 == pc]
                base = bases[0] if bases else 48 + pc
                deg = 4 if self.rng.random() < 0.55 else 2
                second = self._degree_pitch(base, deg)
                if second == base:
                    second = min(84, base + 12)
                dur = int(self.rng.choice([72, 84, 90, 96]))
                vel1 = int(self.rng.integers(46, 68))
                vel2 = int(self.rng.integers(46, 68))
                add(start, 2, bytes([0x92, int(base), vel1]), "pad")
                add(start, 2, bytes([0x92, int(second), vel2]), "pad")
                self.pad_active = [(int(base), start + dur), (int(second), start + dur)]
        else:
            still = []
            for key, off_tick in self.pad_active:
                if off_tick < start:
                    add(start, 1, bytes([0x82, key, 0]), "pad")
                elif off_tick < start + 6:
                    add(off_tick, 1, bytes([0x82, key, 0]), "pad")
                else:
                    still.append((key, off_tick))
            self.pad_active = still

        # -- chops: bursts triggered by SNN snare/clap/rim/perc hits -----------------------------
        p_base = 0.60 * w[0] + 0.35 * w[1] + 0.80 * w[2]
        cand = None
        if g > 0.0 and p_base > 0.0:
            for tk, k, v, ln in drum_list:
                if ln in ("snare", "clap", "rim", "perc") or k in (37, 38, 39, 40, 54):
                    if start + tk >= self.chop_busy_until:
                        cand = (tk, k, v, ln)
                        break
        if cand is not None:
            tk, k, v, ln = cand
            p = min(0.85, g * p_base * (0.65 + 0.45 * v / 127.0))
            if self.rng.random() < p:
                n = 2 + int(self.rng.integers(0, 2 + int(round(2 * g))))
                key = int(CHOP_KEYS[int(self.rng.integers(0, len(CHOP_KEYS)))])
                t_abs = start + tk
                for i in range(n):
                    if i > 0:
                        t_abs += int(self.rng.choice((1, 2, 2, 3)))
                    vel_hit = int(np.clip(round(v * 0.85 + self.rng.integers(-8, 12)), 48, 120))
                    add(t_abs, 2, bytes([0x99, key, vel_hit]), "drum:chop")
                    add(t_abs + 1, 1, bytes([0x89, key, 0]), "drum:chop")
                    if self.rng.random() < 0.35:
                        key = int(CHOP_KEYS[int(self.rng.integers(0, len(CHOP_KEYS)))])
                self.chop_busy_until = t_abs + 1

        self.t += 1
        cur.sort(key=lambda x: (x[0], x[1]))
        return [(off / 6.0, msg, part) for off, prio, msg, part in cur]


CHOP_KEYS = tuple(range(60, 68))


TEX_MODES = ("normal", "rec0_grain", "rec1_grain", "rec0_loop")


def _norm_tex_mode(value):
    if isinstance(value, str):
        key = value.strip().lower()
        if key in TEX_MODES:
            return TEX_MODES.index(key)
        raise ValueError(f"unknown tex_mode {value!r}; choose one of {', '.join(TEX_MODES)}")
    try:
        i = int(round(float(value)))
    except (TypeError, ValueError) as e:
        raise ValueError("tex_mode must be 0..3") from e
    if i < 0 or i > 3:
        raise ValueError("tex_mode must be 0..3")
    return i


def _norm_mix(mix):
    try:
        w = np.asarray([0.0, 1.0, 0.0] if mix is None else mix, dtype=np.float64)
    except (TypeError, ValueError):
        w = np.asarray([0.0, 1.0, 0.0], dtype=np.float64)
    if w.shape != (3,) or not np.all(np.isfinite(w)) or w.sum() <= 0:
        return np.asarray([0.0, 1.0, 0.0])
    w = np.clip(w, 0.0, None)
    return w / float(w.sum())


def _fold_pitch(pitch, lo, hi):
    p = int(pitch)
    while p < lo:
        p += 12
    while p > hi:
        p -= 12
    return p


def fuse_overlay(base_seq, style="botanica", seed=0, grain=DEFAULT_GRAIN,
                 root="E", scale="minor", tex_mode=0):
    """Run FusedOverlay over an SNN genre seq dict and return raw_events/raw_msgs for it."""
    T = len(base_seq["drums"])
    fused = FusedOverlay(style, seed, root, scale, grain, tex_mode=tex_mode)
    drums_by_step = [[] for _ in range(T)]
    for tick, key, vel, dur_ticks, lane in base_seq.get("drum_events", []):
        tick = int(tick)
        st = tick // 6
        if 0 <= st < T:
            drums_by_step[st].append((tick - st * 6, int(key), int(vel), lane))
    mix = base_seq.get("mix")
    pending = {}
    notes, msgs = [], []
    for t in range(T):
        bs = int(base_seq["bass_state"][t])
        bp = int(base_seq["bass_pitch"][t])
        ls = int(base_seq["lead_state"][t])
        lp = int(base_seq["lead_pitch"][t])
        bass_pitch = 24 + bp if bs != REST and bp >= 0 else None
        lead_pitch = 48 + lp if ls != REST and lp >= 0 else None
        evs = fused.step(drums_by_step[t], bs, bass_pitch, ls, lead_pitch, mix)
        for frac, msg, part in evs:
            tick = t * 6 + int(round(frac * 6))
            hi = msg[0] & 0xF0
            ch = msg[0] & 0x0F
            if hi == 0x90:
                lane = part if part in ("pad", "tex") else "chop"
                pending[(ch, msg[1])] = (tick, int(msg[2]), lane)
            elif hi == 0x80:
                rec = pending.pop((ch, msg[1]), None)
                if rec is not None:
                    st_tick, vel, lane = rec
                    notes.append((st_tick, ch, int(msg[1]), vel, max(1, tick - st_tick), lane))
            elif hi in (0xB0, 0xC0):
                msgs.append((tick, bytes(msg)))
    end_tick = T * 6
    for (ch, key), (st_tick, vel, lane) in pending.items():
        notes.append((st_tick, ch, key, vel, max(1, end_tick - st_tick), lane))
    notes.sort(key=lambda e: (e[0], e[1], e[2]))
    msgs.sort(key=lambda x: x[0])
    return {"pattern": style, "genre": style, "extra": style, "style": style,
            "bpm": float(base_seq.get("bpm", 120.0)), "bars": T // 16,
            "seed": int(seed), "root": root, "scale": scale, "grain": float(fused.grain),
            "tex_mode": int(fused.tex_mode),
            "overlay": True, "overlay_mode": "fused",
            "yore_ticks": 0.0, "swing_ticks": 0, "raw_events": notes, "raw_msgs": msgs}


class ExtraStream:
    """Streaming phrases for live.py --extra: each call to next_step() is one 16th.

    The first phrase uses ``seed``; the next starts after phrase_bars*16 steps with the next
    seed.  Each phrase is built by generate(), including its TEX program/CC messages; note-offs
    that land exactly on a phrase boundary are carried into the next phrase's first step.
    Pass ``overlay=True`` to stream only the overlay layers (PAD, TEX, grain chop/clav) for
    layering on top of SNN genres; ``grain`` is read when each phrase is built, so changing
    ``stream.grain`` between phrases varies the character live.
    Returns ``[(frac_in_16th, bytes, part), ...]`` sorted with program/CC first, then note-offs,
    then note-ons.  Parts: bass, lead, pad, tex, drum:<lane>.
    """
    PART = {0: "bass", 1: "lead", 2: "pad", 3: "tex"}

    def __init__(self, style, seed=0, root="E", scale="minor", phrase_bars=8,
                 grain=DEFAULT_GRAIN, overlay=False):
        if style not in STYLES:
            raise KeyError(f"unknown experimental style {style!r}")
        if scale not in S.SCALES:
            raise KeyError(f"unknown scale {scale!r}")
        if root not in S.NOTE:
            raise KeyError(f"unknown root {root!r}")
        self.style = style
        self.seed = int(seed)
        self.root = root
        self.scale = scale
        self.grain = check_grain(grain)
        self.overlay = bool(overlay)
        self.phrase_bars = max(1, int(phrase_bars))
        self.phrase_steps = self.phrase_bars * 16
        self.phrase_index = 0
        self.phrase_step = 0
        self.t = 0
        self.buckets = []
        self.carry = []
        self.next_tail = []
        self._load_phrase([])

    def _load_phrase(self, carry):
        seq = generate(self.style, self.seed + self.phrase_index, self.phrase_bars,
                       self.root, self.scale, grain=self.grain, overlay=self.overlay)
        self.phrase_index += 1
        total_ticks = self.phrase_bars * TICKS_PER_BAR
        buckets = [[] for _ in range(total_ticks)]
        tail = []
        for tick, ch, key, vel, dur_ticks, lane in seq["raw_events"]:
            ch = int(ch)
            part = self.PART[ch] if ch in self.PART else f"drum:{lane}"
            on = bytes([0x90 | ch, int(key), int(vel)])
            off = bytes([0x80 | ch, int(key), 0])
            end = int(tick + dur_ticks)
            buckets[int(tick)].append((2, on, part))
            if end < total_ticks:
                buckets[end].append((1, off, part))
            else:
                tail.append((1, off, part))
        for tick, msg in seq.get("raw_msgs", []):
            if 0 <= tick < total_ticks:
                ch = msg[0] & 0x0F
                part = self.PART.get(ch, "drums")
                buckets[int(tick)].append((0, bytes(msg), part))
        for b in buckets:
            b.sort(key=lambda x: x[0])
        self.buckets = buckets
        self.carry = list(carry)
        self.next_tail = tail
        self.phrase_step = 0

    def restart(self):
        self.phrase_index = 0
        self.phrase_step = 0
        self.t = 0
        self._load_phrase([])

    def next_step(self):
        if self.phrase_step >= self.phrase_steps:
            old_tail = self.next_tail
            self._load_phrase(old_tail)
        start = self.phrase_step * TICKS_PER_16TH
        local = []
        if self.phrase_step == 0:
            for prio, msg, part in self.carry:
                local.append((0.0, prio, msg, part))
        for tick in range(start, start + TICKS_PER_16TH):
            for prio, msg, part in self.buckets[tick]:
                local.append(((tick - start) / float(TICKS_PER_16TH), prio, msg, part))
        local.sort(key=lambda x: (x[0], x[1]))
        out = [(frac, msg, part) for frac, prio, msg, part in local]
        self.phrase_step += 1
        self.t += 1
        return out


if __name__ == "__main__":
    import argparse
    import json
    ap = argparse.ArgumentParser(description="procedural experimental botanica MIDI (numpy only)")
    ap.add_argument("--style", required=True, choices=STYLES)
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--bars", type=int, default=8)
    ap.add_argument("--root", default="E")
    ap.add_argument("--scale", default="minor")
    ap.add_argument("--bpm", type=float, default=120.0)
    ap.add_argument("--grain", type=float, default=DEFAULT_GRAIN)
    ap.add_argument("--overlay", action="store_true")
    a = ap.parse_args()
    s = generate(a.style, a.seed, a.bars, a.root, a.scale, a.bpm,
                 grain=a.grain, overlay=a.overlay)
    print(json.dumps(summary(s), ensure_ascii=False, indent=1))
