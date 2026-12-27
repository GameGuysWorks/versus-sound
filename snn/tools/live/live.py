"""Play the spiking model live: generate one 16th at a time, send it as MIDI, and read knobs from a controller.

python -P tools/live/live.py --list                                  # MIDI devices
python -P tools/live/live.py --out loopMIDI [--control "Launch Control XL"] [--map tools/live/lcxl.json]
                             [--bpm 140 | --clock-in NAME] [--clock-out] [--style nes] [--root E --scale minor]
                             [--seed 0] [--bars N] [--bass-prog 2 --lead-prog 0] [--record build/live/take.mid]
python -P tools/live/live.py --osc 127.0.0.1:9085 [--seat 4] ...    # to ingame-emulation's UZDoom bridge
python -P tools/live/live.py --osc 127.0.0.1:9085@4 --osc 127.0.0.1:9085@5 --route tools/live/routes.example.json
python -P tools/live/live.py --sim tools/live/demo_moves.json --record build/live/demo.mid   # no clock
                             [--pattern none|dnb|trap|baile] [--swing 0..1] [--pattern-strength 0..1]
                             [--genre none|dnb|trap|baile] [--head build/model/synth_head.npz]
                             [--extra none|botanica] [--grain 0..1]
                             [--groove draw|loop]    # how --genre plays: every 16th drawn / loops that develop

Needs numpy only: the model is build/model/snn_np.npz, which tools/model/export_np.py writes from the
trained snn.pt (and checks against torch) on the machine that trained it.

Output: bass on channel 1, lead on 2, PAD on 3, TEX on 4, drums on 10 (perform cartridge's table,
README §02: the model's own drums are 36 kick, 38 snare, 42 closed hat; a pattern may also use
clap 39, rim 37, open hat 46, shaker 69, ...), as generate.py writes them. `--extra botanica`
runs the procedural experimental layer outside the SNN (solo, or with `--genre` as an overlay of
PAD, TEX and grain break-chop hits); `--grain 0..1` varies it (0 sparse STONE GRN, 1 dense FOLEY GRN).
Several outputs can be given at once (--out more than once, and --osc host:port[@seat] more than once,
for several fc85 units). A `--route` JSON assigns logical parts to output indices (all --out first,
then all --osc): keys are `bass`, `lead`, `drums`, `drum:<lane>` (e.g. `drum:clap`), `pad`, `tex`
(the last two in --extra mode), `default`; values are one index or a list of indices. Without
--route every output gets every part. Optional `init` lists raw [channel, cc, value] messages per
output (0-based channel) for panning or a program change at startup. MIDI clock and start/stop go
to all outputs.

Timing: with the internal clock, the step after the one sounding is generated (under 1 ms on the CPU)
while the sounding one plays, so a knob acts from the next 16th. With --clock-in, a step is sent on
every 6th MIDI clock (24 a beat) after a Start (or from the first clock seen). A Song Position (F2)
that disagrees with the count re-aligns the runner at the next bar line of that count.

Controller: the map (JSON) gives CC numbers -> parameters and note numbers -> buttons; see lcxl.json.
Parameters: the six descriptors (0..1), z0..z3 (-2..+2), temp (0.5..1.5), swing (0..1), style:<name>
weights (0..1), root (12 steps), scale (the scales of generate.py), bpm (60..200, internal clock only),
grain (0..1, experimental layer, read at phrase boundaries), overlay (0..1; >= 0.5 lets the fused/
independent botanica overlay play, below releases its PAD/TEX/chops and stops adding them), tex_mode
(0..3, fused overlay TEX source), lead_var (0..1; develops the raw VoiceHead lead: diatonic sequence
per 2-bar block, dotted-8th echo fills, octave-down blocks, upper-neighbour turns), lead_prog (0..13)
and bass_prog (0..12) (program changes sent when the knob is set), lead_morph / lead_crush /
lead_vibrato (0..1 -> lead CC 74 / CC 80,81 / CC 1), roll_rate (0 off, 1..4 = drum roll at
1/24, 1/32, 1/48, 1/96 notes; repeats the current snare/clap/hat keys on the 96-tick grid,
mirroring the 24-PPQN clock's F8 ticks, with the last hit held while the knob stays up).
A program change stops that part's note and resets its timbre CCs; the player re-sends active lead FX
and retriggers a held note under the new timbre. Program/FX knobs do nothing until set, so the old
paths (without moves or --knob touching them) send no extra messages.
The optional genre pattern layer (--pattern, tools/model/patterns.py) plays drums on a 96-tick bar
grid (1 F8 = 1/24 beat) with swing, richer drum keys, bass/lead minimum note lengths and 808 glide
(CC5/CC65); swing is the knob "swing". `--extra botanica --genre ...` layers PAD/TEX/chop on the
SNN genre output (channels 3/4 and free drum keys 60..67) while the "overlay" knob is on.
`--groove loop` (tools/model/groove.py, docs/impl/groove.md) plays the genres as loops that are answered, thinned
and broken over 8 bars, with the SNN's wish moving each genre's own onset rates.  There the genre weights at 0
mean no genre (the base SNN's game-music rhythm; four to the floor with kick_on_beat >= 0.6), there is a fourth
genre, genre:minimal (knob and button genre_minimal; rules only, the heads were not trained on it), the sounds follow
the genre (808 layer on channel 11, lead doubled on PAD; a turn of lead_prog/bass_prog holds until the next
genre), and three more knobs work: flavor (0..1, the place in the genre's width: trap 0 sparse .. 1 dense),
vary (0..1, how far each phrase wanders from it) and bloom (0..1, the grain part: the rhythm steps back part by
part and the overlay's PAD chords and grains come to the front; back to 0, everything returns at the next bar
line).  There grain at the very bottom turns the overlay off outside the grain part.  snn (0..1) is how much of the
drums and the bass the network decides instead of the genre's own rates (0: as before); wild (0..1) lets it leave the
pattern of any genre: hits dropped and put in, bars played afresh instead of repeated.
Buttons: mute_drums, mute_bass, mute_lead, hold (loop the last whole bar from the next bar line), reset
(start the network's state afresh: a new phrase), overlay_toggle (flip the botanica overlay 0/1),
tex_mode_cycle (0 -> 1 -> 2 -> 3 -> 0), and genre_dnb / genre_trap / genre_baile (set the colour mix
to that pure genre; genre_none: all weights 0), bloom_toggle (--groove loop: into the grain part and out of it),
and phrase (--groove loop: the 8-bar phrases count from the next
bar line, or from this one when it has just begun; the stage presses it at the head of a chapter).  The live controller map is tools/live/lcxl.json (see docs/impl/live.md §03).

--board COMx has a Tang Nano 20K compute the network's steps (third_party/fc85-snn, docs/impl/live.md §08): 8-bit
weights, so the same seed gives another tune, and the knobs act one 16th later.  Only the named port is opened.
If it cannot be opened or the board does not answer at the start, the PC computes as without --board; if the
board stops answering later, the PC goes on with the board's own arithmetic.

--sim plays without a clock, with knob moves from a JSON file (see demo_moves.json), for tests and for
renders (tools/model/render.py).
Ctrl+C stops: the sounding notes are released and CC 123 is sent on the three channels.
"""
import argparse
import heapq
import json
import os
import queue
import random
import struct
import sys
import time

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.dirname(HERE))
sys.path.insert(0, HERE)

import numpy as np  # noqa: E402
from model import snn_np as S, patterns as P, genre as GR, groove as GV, extra as EX, lead as LD  # noqa: E402  (numpy only: no torch on the machine that plays)

REST, ONSET, HOLD = S.REST, S.ONSET, S.HOLD
CH_BASS, CH_LEAD, CH_DRUM = 0, 1, 9
CH_PAD, CH_808 = 2, 10                       # --groove loop: the PAD doubles the lead, the drum part's 808 the bass
VEL = 100
ROOTS = ["C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"]
SCALE_NAMES = list(S.SCALES)
BUTTONS = ("mute_drums", "mute_bass", "mute_lead", "hold", "reset",
           "overlay_toggle", "tex_mode_cycle",
           "genre_dnb", "genre_trap", "genre_baile", "genre_minimal", "genre_none", "phrase", "bloom_toggle",
           "shot", "shot_fill", "shot_beat")
MOMENTARY = ("reset", "phrase", "shot", "shot_fill")
# Shots: TEX (ch 4) program 9 REC LOOP plays REC0 from its head on each key (carts/perform README §02.2),
# with a stage cue (fc85do words, e.g. "hit 0": a character's firing frames) at the same 16th.
CH_TEX, SHOT_PROG = 3, 9
SHOT_FILL = (13, 14, 15)                     # 16ths of the bar for shot_fill (the last three)
SHOT_BEAT = (4, 12)                          # 16ths of the bar for shot_beat (beats 2 and 4)
# The stage's `hit` aims for 3 tics (86 ms) before the firing frame, and seat 4's sound leaves about 40 ms
# after its MIDI: the cue goes 3 MIDI clocks (54 ms at 140 BPM) before the shot's note [P, by eye].
SHOT_CUE_TICKS = -3
ACTION_BUTTONS = ("overlay_toggle", "tex_mode_cycle", "bloom_toggle",
                  "genre_dnb", "genre_trap", "genre_baile", "genre_minimal", "genre_none")
# Rolled drum lanes: snare/clap and closed/open hats (kick, rim, crash, ride and overlay chops stay).
ROLL_KEYS = frozenset((38, 39, 40, 42, 44, 46))
# roll_rate stage -> spacing in 1/96-note ticks (1 F8 each): 1/24, 1/32, 1/48, 1/96 notes.
ROLL_TICKS = {1: 4, 2: 3, 3: 2, 4: 1}
ROLL_LABELS = {1: "1/24", 2: "1/32", 3: "1/48", 4: "1/96"}


def ranges(m):
    """The knob parameters of model m and their ranges."""
    return {**{d: (0.0, 1.0) for d in m.descriptors}, **{f"z{i}": (-2.0, 2.0) for i in range(m.n_z)},
            "temp": (0.5, 1.5), "bpm": (60.0, 200.0), "swing": (0.0, 1.0),
            "grain": (0.0, 1.0), "tex_mode": (0.0, 3.0), "overlay": (0.0, 1.0),
            "roll_rate": (0.0, 4.0),
            "lead_var": (0.0, 1.0), "flavor": (0.0, 1.0), "vary": (0.0, 1.0), "bloom": (0.0, 1.0), "snn": (0.0, 1.0),
            "wild": (0.0, 1.0),
            "lead_prog": (0.0, 13.0), "bass_prog": (0.0, 12.0),
            "lead_morph": (0.0, 1.0), "lead_crush": (0.0, 1.0), "lead_vibrato": (0.0, 1.0),
            **{f"style:{s}": (0.0, 1.0) for s in m.styles},
            **{f"genre:{g}": (0.0, 1.0) for g in GV.GENRES}}


# -- knobs ----------------------------------------------------------------------------------------
class Knobs:
    def __init__(self, m, style, temp, root, scale, bpm, pattern="none", swing=None, pattern_strength=None,
                 genre="none", extra="none", grain=0.35, overlay_mode="fused", tex_mode=0):
        self.m = m
        self.ranges = ranges(m)
        self.pattern = "none" if P.resolve(pattern) is None else pattern
        self.genre = genre
        self.extra = extra
        if overlay_mode not in ("fused", "independent"):
            raise ValueError("overlay_mode must be fused or independent")
        self.overlay_mode = overlay_mode
        self.pattern_strength = (P.default_strength(self.pattern) if pattern_strength is None
                                 else float(pattern_strength))
        self.v = dict(zip(m.descriptors, m.defaults))
        self.v.update({f"z{i}": 0.0 for i in range(m.n_z)})
        self.v.update({"temp": temp, "bpm": bpm, "grain": min(1.0, max(0.0, float(grain))),
                       "tex_mode": float(int(min(3.0, max(0.0, round(float(tex_mode)))))),
                       "roll_rate": 0.0,
                       "overlay": 1.0, "lead_var": 0.0, "lead_prog": -1.0, "bass_prog": -1.0,
                       "lead_morph": 0.5, "lead_crush": 0.0, "lead_vibrato": 0.0, "flavor": 0.5, "vary": 0.6,
                       "bloom": 0.0, "snn": 0.0, "wild": 0.0,
                       "swing": P.default_swing(self.pattern) if swing is None else float(swing)})
        for g in GV.GENRES:
            self.v[f"genre:{g}"] = 1.0 if g == genre else 0.0
        sv = m.style_vec(style)
        self.v.update({f"style:{s}": float(sv[i]) for i, s in enumerate(m.styles)})
        self.root = root                     # None: no scale mask
        self.scale = scale
        self.on = {b: False for b in BUTTONS}
        self.changes = []                    # (step, name, value) for the take log
        self.touched = set()                 # knobs explicitly set (program/FX knobs stay silent until then)
        self._cache = None

    def set(self, name, value, step=0):
        if name == "root":
            self.root = ROOTS[int(value) % 12] if not isinstance(value, str) else value
        elif name == "scale":
            self.scale = SCALE_NAMES[int(value) % len(SCALE_NAMES)] if not isinstance(value, str) else value
        elif name in self.ranges:
            lo, hi = self.ranges[name]
            val = min(hi, max(lo, float(value)))
            if name in ("tex_mode", "lead_prog", "bass_prog", "roll_rate"):
                val = float(int(round(val)))
            self.v[name] = val
        else:
            raise KeyError(f"unknown parameter {name!r}")
        self.touched.add(name)
        self._cache = None
        self.changes.append((step, name, self.v.get(name, value) if name in self.ranges else getattr(self, name)))

    def set_cc(self, name, cc, step=0):
        """A controller value 0..127: the middle (64) is the middle of the range."""
        if name == "root":
            self.set(name, min(11, cc * 12 // 128), step)
        elif name == "scale":
            self.set(name, min(len(SCALE_NAMES) - 1, cc * len(SCALE_NAMES) // 128), step)
        elif name == "roll_rate":
            self.set(name, min(4, cc * 5 // 128), step)   # five equal bands: off, 1/24, 1/32, 1/48, 1/96
        else:
            lo, hi = self.ranges[name]
            self.set(name, (lo + hi) / 2 + (cc - 64) / 63 * (hi - lo) / 2, step)

    def press(self, name, step=0):
        if name not in BUTTONS:
            raise KeyError(f"unknown button {name!r}")
        if name == "overlay_toggle":
            val = 0.0 if self.v.get("overlay", 1.0) >= 0.5 else 1.0
            self.v["overlay"] = val
            self.changes.append((step, "overlay", val))
            return
        if name == "bloom_toggle":
            self.set("bloom", 0.0 if self.v["bloom"] >= 0.5 else 1.0, step)
            return
        if name == "tex_mode_cycle":
            val = float((int(round(self.v.get("tex_mode", 0))) + 1) % 4)
            self.v["tex_mode"] = val
            self.changes.append((step, "tex_mode", val))
            return
        if name.startswith("genre_") and name[6:] in (*GV.GENRES, "none"):
            target = name[6:]
            for g in GV.GENRES:
                self.set(f"genre:{g}", 1.0 if g == target else 0.0, step)
            return
        self.on[name] = not self.on[name] if name not in MOMENTARY else True
        self.changes.append((step, name, self.on[name]))

    def arrays(self):
        if self._cache is None:
            m = self.m
            desc = np.array([self.v[d] for d in m.descriptors], np.float32)
            z = np.array([self.v[f"z{i}"] for i in range(m.n_z)], np.float32)
            st = np.zeros(m.n_style, np.float32)
            for i, s in enumerate(m.styles):
                st[i] = self.v[f"style:{s}"]
            st = st / st.sum() if st.sum() > 0 else m.style_vec("nes")
            bm = m.scale_mask(self.root, self.scale, "bass") if self.root else None
            lm = m.scale_mask(self.root, self.scale, "lead") if self.root else None
            self._cache = (desc, z, st, bm, lm)
        return self._cache

    def genre_mix(self):
        w = np.array([self.v[f"genre:{g}"] for g in GR.STYLES], np.float32)
        s = float(w.sum())
        return w / s if s > 0 else w

    def genre_weights(self):
        """The weights as they are, for --groove loop: what is missing to 1 is `no genre`."""
        return np.array([self.v[f"genre:{g}"] for g in GV.GENRES], np.float32)

    def line(self):
        m = self.m
        d = " ".join(f"{self.v[k]:.2f}" for k in m.descriptors)
        z = " ".join(f"{self.v[f'z{i}']:+.1f}" for i in range(m.n_z))
        st = ",".join(f"{s}:{self.v[f'style:{s}']:.2f}" for s in m.styles if self.v[f"style:{s}"] > 0.005)
        m = "".join(c if self.on[f"mute_{n}"] else "-" for c, n in zip("DBL", ("drums", "bass", "lead")))
        m += " shot-beat" if self.on["shot_beat"] else ""
        extra = (f" | pattern {self.pattern} {self.pattern_strength:.2f} swing {self.v['swing']:.2f}"
                 if self.pattern != "none" else "")
        if self.genre != "none":
            extra += " | genre " + " ".join(f"{g}:{self.v[f'genre:{g}']:.2f}" for g in GV.GENRES)
        if self.extra != "none":
            kind = "overlay" if self.genre != "none" else "extra"
            mode = f" {self.overlay_mode}" if self.genre != "none" else ""
            tex = (f" tex {int(round(self.v.get('tex_mode', 0)))}"
                   if self.genre != "none" and self.overlay_mode == "fused" else "")
            ov = f" ov {'on' if self.v.get('overlay', 1.0) >= 0.5 else 'off'}" if self.genre != "none" else ""
            extra += f" | {kind} {self.extra}{mode} grain {self.v['grain']:.2f}{tex}{ov}"
        tone = ""
        if self.touched & {"lead_prog", "bass_prog", "lead_morph", "lead_crush", "lead_vibrato", "lead_var"}:
            def _prog(k):
                x = int(round(self.v[k]))
                return "-" if x < 0 else str(x)
            tone = (f" | tone lead {_prog('lead_prog')} bass {_prog('bass_prog')} "
                    f"morph {self.v['lead_morph']:.2f} crush {self.v['lead_crush']:.2f} "
                    f"vib {self.v['lead_vibrato']:.2f} var {self.v['lead_var']:.2f}")
        rr = int(round(self.v.get("roll_rate", 0.0)))
        roll = f" | roll {ROLL_LABELS.get(rr, 'off')}" if rr > 0 else ""
        return (f"knobs {d} | z {z} | temp {self.v['temp']:.2f} | {st} | {self.root or '-'} {self.scale} | "
                f"mute {m}{' | HOLD' if self.on['hold'] else ''}{extra}{roll}{tone}")


class Control:
    """Controller messages -> a queue, handled between steps on the main thread (via apply)."""

    def __init__(self, path, params):
        m = json.load(open(path, encoding="utf-8"))
        self.ch = None if m.get("channel") is None else int(m["channel"]) - 1
        self.cc = {int(k): v for k, v in m.get("cc", {}).items()}
        self.note = {int(k): v for k, v in m.get("note", {}).items()}
        for name in list(self.cc.values()):
            if name not in params and name not in ("root", "scale"):
                raise KeyError(f"{path}: unknown parameter {name!r}")
        for name in self.note.values():
            if name not in BUTTONS:
                raise KeyError(f"{path}: unknown button {name!r}")
        self.q = queue.Queue()

    def feed(self, msg, ms=0):
        self.q.put(bytes(msg))

    def apply(self, knobs, step, clock=None):
        """Handle everything that has come in. Clock bytes go to clock (a list) when given."""
        while True:
            try:
                msg = self.q.get_nowait()
            except queue.Empty:
                return
            st = msg[0]
            if st >= 0xF8:
                if clock is not None:
                    clock.append(st)
                continue
            if st == 0xF2:                   # song position (16ths): to the clock as (0xF2, position)
                if clock is not None and len(msg) >= 3:
                    clock.append((0xF2, msg[1] | (msg[2] << 7)))
                continue
            if self.ch is not None and (st & 0x0F) != self.ch:
                continue
            kind = st & 0xF0
            if kind == 0xB0 and msg[1] in self.cc:
                knobs.set_cc(self.cc[msg[1]], msg[2], step)
            elif kind == 0x90 and msg[2] > 0 and msg[1] in self.note:
                knobs.press(self.note[msg[1]], step)


# -- routing (several fc85 units) --------------------------------------------------------------------
class Routing:
    """Assigns logical parts (`bass`, `lead`, `drums`, `drum:<lane>`, `default`) to output indices.

    Output indices count the real sinks only (`--out` first, then `--osc`); the recorder is not one.
    A value is one index, a list of indices, or "all"/"*". Without a match every output gets the part,
    so one unit needs no route file. `init` is {index: [[channel, cc, value], ...]} sent at startup
    (channel is 0-based: 0 bass, 1 lead, 9 drums); it is for panning (CC10) or per-unit program changes.
    With no real output (a `--sim` take to `--record` only) the indices are kept but not range-checked,
    because nothing is sent anywhere.
    """

    def __init__(self, spec=None, n=1):
        self.n = int(n)
        self.check = self.n > 0
        self.spec = {}
        self.init = []
        raw = dict(spec or {})
        init = raw.pop("init", None)
        for k, v in raw.items():
            if str(k).startswith("_"):
                continue
            self.spec[str(k)] = self._parse(v, str(k))
        if init:
            if not isinstance(init, dict):
                raise ValueError("route init must be an object: output index -> [[channel, cc, value], ...]")
            for k, msgs in init.items():
                idx = int(k)
                if self.check and not 0 <= idx < self.n:
                    raise ValueError(f"route init: output {idx} is out of range 0..{self.n - 1}")
                if not isinstance(msgs, list):
                    raise ValueError(f"route init: output {idx} must be a list of [channel, cc, value]")
                for m in msgs:
                    if (not isinstance(m, (list, tuple)) or len(m) != 3
                            or not all(isinstance(x, int) and 0 <= x <= 127 for x in m)):
                        raise ValueError(f"route init: output {idx}: bad [channel, cc, value] {m!r}")
                    self.init.append((idx, bytes([0xB0 | m[0], m[1], m[2]])))

    def _parse(self, v, key):
        if v in ("all", "*"):
            return list(range(self.n))
        if isinstance(v, bool):
            raise ValueError(f"route {key}: bad target {v!r}")
        vals = [v] if isinstance(v, int) else list(v) if isinstance(v, (list, tuple)) else None
        if vals is None:
            raise ValueError(f"route {key}: target must be an index, a list of indices, or 'all'")
        out = []
        for x in vals:
            if not isinstance(x, int) or isinstance(x, bool) or x < 0:
                raise ValueError(f"route {key}: output index {x!r} must be a non-negative integer")
            if self.check and x >= self.n:
                raise ValueError(f"route {key}: output index {x} is out of range 0..{self.n - 1}")
            if x not in out:
                out.append(x)
        return out

    def resolve(self, part):
        if self.n <= 0:
            return []
        keys = []
        if part:
            keys.append(part)
            if part.startswith("drum:"):
                keys.append("drums")
        keys.append("default")
        for k in keys:
            if k in self.spec:
                return list(self.spec[k])
        return list(range(self.n))


# -- the player -------------------------------------------------------------------------------------
def _msg_prio(msg):
    hi = msg[0] & 0xF0
    if hi in (0xB0, 0xC0):
        return 0
    return 1 if hi == 0x80 else 2


class Player:
    def __init__(self, model, knobs, seed, genre=None, head=None, extra=None, overlay_mode=None,
                 progs=None, groove="draw"):
        self.m = model
        self.kn = knobs
        self.seed = seed
        self.genre = genre
        self.head = head
        self.extra = None if extra in (None, "", "none") else extra
        self.extra_active = set()
        self.extra_phrase_bars = 8
        self.extra_gen = None
        self.fused = None
        self.overlay = self.genre is not None and self.extra is not None
        self.overlay_mode = str(overlay_mode or getattr(knobs, "overlay_mode", "fused"))
        if self.overlay_mode not in ("fused", "independent"):
            raise ValueError("overlay_mode must be fused or independent")
        self.prog_sent = {int(ch): int(p) for ch, p in (progs or {}).items() if p is not None}
        self.fx_sent = {}
        self.overlay_on = knobs.v.get("overlay", 1.0) >= 0.5
        self.lead_dev = LD.LeadDeveloper() if self.genre is not None else None
        self.loops = self.genre is not None and groove == "loop"
        self.tone_sent = {}                  # (channel, cc or "prog") -> value sent by the genre's sounds
        self.tone_who = {}                   # channel -> the genre whose sound is on it
        self.doubled = {CH_808: None, CH_PAD: None}   # keys sounding on the doubling layers
        self._lead_key = None
        if self.genre is not None:
            self.rhythm = None
            self.gen = (GV.GrooveGen(model, head, genre, seed=seed, mix=knobs.genre_weights(),
                                     flavor=knobs.v["flavor"], vary=knobs.v["vary"]) if self.loops else
                        GR.GenreGen(model, head, genre, seed=seed, mix=knobs.genre_mix()))
            if self.overlay:
                if self.overlay_mode == "fused":
                    self.fused = EX.FusedOverlay(
                        self.extra, seed=seed, root=(knobs.root or "E"), scale=knobs.scale,
                        grain=knobs.v["grain"], tex_mode=knobs.v.get("tex_mode", 0))
                else:
                    self.extra_gen = EX.ExtraStream(
                        self.extra, seed=seed, root=(knobs.root or "E"), scale=knobs.scale,
                        phrase_bars=self.extra_phrase_bars, grain=knobs.v["grain"], overlay=True)
        elif self.extra is not None:
            self.rhythm = None
            self.gen = EX.ExtraStream(
                self.extra, seed=seed, root=(knobs.root or "E"), scale=knobs.scale,
                phrase_bars=self.extra_phrase_bars, grain=knobs.v["grain"])
        else:
            self.rhythm = (P.Rhythm(knobs.pattern, seed=seed, strength=knobs.pattern_strength,
                                    swing=knobs.v["swing"]) if knobs.pattern != "none" else None)
            self.gen = S.Generator(model, seed, rhythm=self.rhythm)
        self.k = 0                           # the step about to be made
        self.bar, self.last_bar, self.loop = [], None, None
        self.sounding = {CH_BASS: None, CH_LEAD: None}
        self.note_shift = {CH_BASS: 0.0, CH_LEAD: 0.0}
        self.roll_targets = [(38, VEL, "drums")]   # last roll-eligible drum hits (snare by default)
        self.gen_ms = []
        self.shot = dict(key=60, vel=127, length=4, cue="hit {seat}", seats=[0], cue_ticks=SHOT_CUE_TICKS)
        self.shot_steps = set()              # absolute steps with a shot still to come (shot_fill)
        self.shot_sounding = None            # (key, step of the note-off)
        self.shot_prog = False               # TEX program 9 sent
        self.shot_n = 0                      # shots fired (picks the seat in turn)
        self.shot_fired = None               # the step of the last shot (one shot a step)

    def setup(self):
        """Messages at the start of a set: [(part, bytes)], e.g. the 808 glide CCs."""
        out = []
        if (self.extra is not None and self.genre is None) or self.loops:
            return out
        if self.genre is not None:
            pat = self.gen.genre
        else:
            pat = self.kn.pattern
        for which, ch in (("bass", CH_BASS), ("lead", CH_LEAD)):
            cc = P.glide_cc(pat, which)
            if cc:
                out.append((which, bytes([0xB0 | ch, 65, 127])))
                out.append((which, bytes([0xB0 | ch, 5, cc])))
        return out

    def _develop_lead(self, state, pitch, t):
        """Run the raw VoiceHead lead through the procedural variation layer (lead_var 0..1)."""
        kn = self.kn
        dev = self.lead_dev
        if dev is None:
            return state, pitch
        lv = float(kn.v.get("lead_var", 0.0))
        if lv <= 0.0:
            dev.reset()
            return state, pitch
        key = (kn.root, kn.scale)
        if self._lead_key != key:
            if kn.root is None:
                pitches = list(range(self.m.lead_lo, self.m.lead_lo + self.m.lead_n))
            else:
                mask = self.m.scale_mask(kn.root, kn.scale, "lead")
                pitches = [self.m.lead_lo + i for i, ok in enumerate(mask) if ok]
            dev.set_pitches(pitches)
            self._lead_key = key
        pa = self.m.lead_lo + pitch if state != REST and pitch >= 0 else None
        s2, p2 = dev.step(t, state, pa, lv)
        if s2 == REST or p2 is None:
            return REST, -1
        return s2, int(p2) - self.m.lead_lo

    def make(self):
        """The next step: (drums, (bass state, pitch), (lead state, pitch), events) or extra events."""
        kn = self.kn
        if kn.on["reset"]:
            kn.on["reset"] = False
            self.seed += 1
            self.roll_targets = [(38, VEL, "drums")]
            if self.extra is not None and self.genre is None:
                self.gen = EX.ExtraStream(
                    self.extra, seed=self.seed, root=(kn.root or "E"), scale=kn.scale,
                    phrase_bars=self.extra_phrase_bars, grain=kn.v["grain"])
            elif self.genre is not None:
                if self.loops:
                    self.gen.reseed(self.seed)
                else:
                    t = self.gen.t
                    self.gen = GR.GenreGen(self.m, self.head, self.genre, seed=self.seed,
                                           mix=kn.genre_mix())
                    self.gen.t = t
                if self.lead_dev is not None:
                    self.lead_dev.reset()
                if self.overlay:
                    if self.loops and self.fused is not None:     # its notes go on; only what comes next is new
                        self.fused.rng = np.random.default_rng([self.seed & 0xFFFFFFFF, 0x46554E45])
                    elif self.overlay_mode == "fused":
                        self.fused = EX.FusedOverlay(
                            self.extra, seed=self.seed, root=(kn.root or "E"), scale=kn.scale,
                            grain=kn.v["grain"], tex_mode=kn.v.get("tex_mode", 0))
                    else:
                        self.extra_gen = EX.ExtraStream(
                            self.extra, seed=self.seed, root=(kn.root or "E"), scale=kn.scale,
                            phrase_bars=self.extra_phrase_bars, grain=kn.v["grain"], overlay=True)
            else:
                t = self.gen.t
                self.gen = S.Generator(self.m, self.seed, rhythm=self.rhythm)
                self.gen.t = t
        if kn.on["phrase"] and self.k % 16 <= 3:
            kn.on["phrase"] = False
            if self.loops:
                self.gen.t = self.k % 16
        t0 = time.perf_counter()
        desc, z, st, bm, lm = kn.arrays()
        if self.rhythm is not None:
            self.rhythm.set_swing(kn.v["swing"])
        if self.extra is not None and self.genre is None:
            self.gen.grain = kn.v["grain"]
            out = self.gen.next_step()
        elif self.genre is not None:
            if self.loops:
                self.gen.set_mix(kn.genre_weights())
                self.gen.flavor, self.gen.vary, self.gen.root = kn.v["flavor"], kn.v["vary"], kn.root or "E"
                self.gen.bloom, self.gen.grain, self.gen.snn, self.gen.wild = kn.v["bloom"], kn.v["grain"], kn.v["snn"], kn.v["wild"]
            else:
                self.gen.set_mix(kn.genre_mix())
            res = self.gen.step(desc, z, st, kn.v["temp"], bm, lm)
            lead2 = self._develop_lead(res[2][0], res[2][1], self.gen.t - 1)
            res = (res[0], res[1], lead2, res[3])
            out = (res[0], res[1], res[2], res[3])
            if self.overlay:
                want = kn.v.get("overlay", 1.0) >= 0.5
                if self.loops:
                    want = self.gen.grains or (want and kn.v["grain"] >= 0.02)
                extra_events = []
                if want != self.overlay_on:
                    if not want:
                        extra_events = [self._extra_off(ch, key) for ch, key in sorted(self.extra_active)]
                        self.extra_active.clear()
                    if self.overlay_mode == "fused":
                        self.fused.restart()
                        if self.loops:                       # the chords change at the bar line
                            self.fused.t = (self.gen.t - 1) % 32
                    else:
                        self.extra_gen.restart()
                    self.overlay_on = want
                if want:
                    if self.overlay_mode == "fused":
                        self.fused.grain = kn.v["grain"]
                        self.fused.tex_mode = int(round(kn.v.get("tex_mode", 0)))
                        self.fused.front, self.fused.fit = self.loops and self.gen.grains, self.loops
                        dr_in = [(int(round(frac * 6)), int(key), int(vel), lane)
                                 for frac, key, vel, dur, lane in res[3]]
                        bs_, bp_ = res[1]
                        ls_, lp_ = res[2]
                        bp_abs = self.m.bass_lo + bp_ if bs_ != REST and bp_ >= 0 else None
                        lp_abs = self.m.lead_lo + lp_ if ls_ != REST and lp_ >= 0 else None
                        extra_events = self.fused.step(dr_in, bs_, bp_abs, ls_, lp_abs, self.gen.mix)
                        if self.loops:
                            extra_events = self._thin_overlay(extra_events)
                    else:
                        self.extra_gen.grain = kn.v["grain"]
                        extra_events = self.extra_gen.next_step()
                out = (res[0], res[1], res[2], res[3], extra_events)
        else:
            out3 = self.gen.step(desc, z, st, kn.v["temp"], bm, lm)   # always, to keep the bar position
            events = self.gen.last_events if self.rhythm is not None else None
            out = (out3[0], out3[1], out3[2], events)
        self.gen_ms.append((time.perf_counter() - t0) * 1e3)
        was = self.loop
        if self.k % 16 == 0:
            if self.bar:
                self.last_bar = self.bar
            self.bar = []
            if kn.on["hold"] and self.loop is None and self.last_bar:
                self.loop = list(self.last_bar)
        if not kn.on["hold"]:
            self.loop = None
        if self.loop is not None:
            out = self.loop[self.k % 16]
        self.bar.append(out)
        if self.loops and self.overlay and (self.loop is not was or (self.loop is not None and self.k % 16 == 0)):
            # around a held bar and at each turn of it: the overlay's notes whose end is outside the bar
            out = (*out[:4], [self._extra_off(ch, key) for ch, key in sorted(self.extra_active)] + list(out[4]))
        self.k += 1
        return out

    def restart(self):
        """FA from the clock: from the top of a bar, with the pattern's note holds starting fresh."""
        self.gen.t, self.k = 0, 0
        self.roll_targets = [(38, VEL, "drums")]
        if self.lead_dev is not None:
            self.lead_dev.reset()
        if self.extra is not None and self.genre is None:
            self.gen.restart()
            self.extra_active.clear()
        elif self.genre is not None:
            self.gen.restart()
            if self.loops:                   # the step made before the start was never sent: its sounds go again
                self.tone_sent.clear()
                self.prog_sent.clear()
            if self.overlay:
                if self.overlay_mode == "fused":
                    self.fused.restart()
                else:
                    self.extra_gen.restart()
                self.extra_active.clear()
                self.overlay_on = self.kn.v.get("overlay", 1.0) >= 0.5
        else:
            for h in (self.gen.bh, self.gen.lh):
                h.age = 0

    def _thin_overlay(self, events):
        """--groove loop: the overlay leaves the PAD to the doubled lead, and chops the break only at the end of
        every fourth bar (never in dnb, which cuts its own).  In the grain part it plays all it has."""
        g = self.gen
        if g.grains:
            return events
        pad = g.lead_tone[2] is None
        chop = g.owner["back"] != "dnb" and (g.t - 1) % 64 >= 56
        keep = []
        for frac, msg, part in events:
            on = msg[0] & 0xF0 == 0x90
            if part == "pad" and on and not pad:
                continue
            if part == "drum:chop" and not chop and (on or (CH_DRUM, msg[1]) not in self.extra_active):
                continue
            keep.append((frac, msg, part))
        return keep

    @staticmethod
    def _extra_off(ch, key):
        part = {2: "pad", 3: "tex", 9: "drum:chop"}.get(int(ch), "pad")
        return (0.0, bytes([0x80 | int(ch), int(key), 0]), part)

    def _extra_events(self, events):
        kn = self.kn
        ev = []
        for frac, msg, part in events:
            hi = msg[0] & 0xF0
            if hi == 0x90:
                ch = msg[0] & 0x0F
                if ((ch == CH_BASS and kn.on["mute_bass"]) or
                        (ch == CH_LEAD and kn.on["mute_lead"]) or
                        (ch == CH_DRUM and kn.on["mute_drums"])):
                    continue
                self.extra_active.add((ch, msg[1]))
            elif hi == 0x80:
                self.extra_active.discard((msg[0] & 0x0F, msg[1]))
            ev.append((float(frac), bytes(msg), part))
        return ev

    def _update_roll_targets(self, raw):
        """Remember the snare/clap/hat hits of this step; roll_rate repeats the last ones."""
        targets = []
        for frac, key, vel, dur, part in raw:
            if key in ROLL_KEYS and all(key != k for k, _, _ in targets):
                targets.append((key, vel, part))
        if targets:
            self.roll_targets = targets

    def _base_events(self, drums, bass, lead, pevs):
        step = self.k - 1
        sw = self.rhythm.swing_ticks if self.rhythm is not None else 0
        base = sw / 6.0 if (step % 2 == 1 and sw) else 0.0
        ev = []
        if not self.kn.on["mute_drums"]:
            if pevs is None:
                raw = [(0.0, int(key), VEL, 0.5, "drums")
                       for c, key in enumerate(S.DRUM_KEYS) if drums[c]]
            else:
                raw = [(float(frac), int(key), int(vel), float(dur), f"drum:{lane}")
                       for frac, key, vel, dur, lane in pevs]
            self._update_roll_targets(raw)
            rate = int(round(self.kn.v.get("roll_rate", 0.0)))
            ticks = ROLL_TICKS.get(rate)
            if ticks:
                for frac, key, vel, dur, part in raw:
                    if key not in ROLL_KEYS:
                        ev.append((frac, bytes([0x90 | CH_DRUM, key, vel]), part))
                        ev.append((min(0.999, frac + dur), bytes([0x80 | CH_DRUM, key, 0]), part))
                gate = ticks / 12.0                 # half a roll step, so each hit retriggers cleanly
                for t in range(6):
                    if (step * 6 + t) % ticks:
                        continue
                    frac = t / 6.0
                    for key, vel, part in self.roll_targets:
                        ev.append((frac, bytes([0x90 | CH_DRUM, key, vel]), part))
                        ev.append((min(0.999, frac + gate), bytes([0x80 | CH_DRUM, key, 0]), part))
            else:
                for frac, key, vel, dur, part in raw:
                    ev.append((frac, bytes([0x90 | CH_DRUM, key, vel]), part))
                    ev.append((min(0.999, frac + dur), bytes([0x80 | CH_DRUM, key, 0]), part))
        if self.genre is not None:
            # genre mode: yore (baile) moves notes that start off a quarter-note beat head earlier
            # by yore/6 of a 16th; the same shift applies to the note's end, and a following onset
            # cuts it no later than its own (possibly early) onset.
            pat = self.gen.genre
            yore = self.gen.yore / 6.0
            on_at = -yore if (step % 4) != 0 else 0.0
            for ch, lo, (s, p), lane in ((CH_BASS, self.m.bass_lo, bass, "bass"),
                                         (CH_LEAD, self.m.lead_lo, lead, "lead")):
                vel, twin = VEL, None
                if self.loops:
                    twin = ((CH_808, 125) if self.gen.heavy else None) if ch == CH_BASS else \
                        (CH_PAD, 118) if self.gen.lead_tone[2] else None
                    vel = VEL if twin is None else 118 if ch == CH_BASS else 124
                cur = self.sounding[ch]
                pitch = lo + p if s != REST and p >= 0 else None
                if s == REST or pitch is None or self.kn.on[f"mute_{lane}"]:
                    new, strike = None, False
                elif s == ONSET or cur != pitch:
                    new, strike = pitch, True
                else:
                    new, strike = cur, False
                glide = (self.gen.slide and ch == CH_BASS) if self.loops else P.glide_cc(pat, lane) > 0
                overlap = 1.0 / 6.0 if self.loops else P.overlap_ticks(pat, lane) / 6.0
                if self.loops:
                    ev += self._double(CH_808 if ch == CH_BASS else CH_PAD, twin, new, strike, on_at, lane)
                if cur is not None and (new != cur or strike):
                    off_at = -self.note_shift[ch]
                    if strike:
                        off_at = min(off_at, on_at)
                    if strike and glide and new is not None and cur != new:
                        off_at += overlap
                    ev.append((off_at, bytes([0x80 | ch, cur, 0]), lane))
                if strike:
                    ev.append((on_at, bytes([0x90 | ch, new, vel]), lane))
                    self.note_shift[ch] = yore if (step % 4) != 0 else 0.0
                elif new is None:
                    self.note_shift[ch] = 0.0
                self.sounding[ch] = new
            ev.sort(key=lambda e: (e[0], e[1][0] & 0xF0 == 0x90))
            return ev
        for ch, lo, (s, p), lane in ((CH_BASS, self.m.bass_lo, bass, "bass"), (CH_LEAD, self.m.lead_lo, lead, "lead")):
            cur = self.sounding[ch]
            pitch = lo + p if s != REST and p >= 0 else None
            if s == REST or pitch is None or self.kn.on[f"mute_{lane}"]:
                new, strike = None, False
            elif s == ONSET or cur != pitch:
                new, strike = pitch, True
            else:
                new, strike = cur, False
            glide = P.glide_cc(self.kn.pattern, lane) > 0
            overlap = P.overlap_ticks(self.kn.pattern, lane) / 6.0
            if cur is not None and (new != cur or strike):
                off_at = base
                if strike and glide and new is not None and cur != new:
                    off_at = min(0.999, base + overlap)   # let the new note-on overlap for a glide
                ev.append((off_at, bytes([0x80 | ch, cur, 0]), lane))
            if strike:
                ev.append((base, bytes([0x90 | ch, new, VEL]), lane))
            self.sounding[ch] = new
        ev.sort(key=lambda e: (e[0], e[1][0] & 0xF0 == 0x90))
        return ev

    def _double(self, ch, twin, new, strike, on_at, lane):
        """The layer that doubles a voice: (channel, velocity) or None.  Its note ends just before the next one."""
        ev, cur = [], self.doubled[ch]
        if cur is not None and (strike or new is None or twin is None):
            ev.append((max(-0.9, on_at - 1.0 / 6.0), bytes([0x80 | ch, cur, 0]), lane))
            self.doubled[ch] = None
        if strike and twin is not None:
            ev.append((on_at, bytes([0x90 | ch, new, twin[1]]), lane))
            self.doubled[ch] = new
        return ev

    def _genre_sounds(self):
        """--groove loop: the programs and CCs of the genre that owns the bass and the lead, sent one MIDI clock
        ahead when they change.  A performer's lead_prog/bass_prog holds until the next genre."""
        kn, g = self.kn, self.gen
        who = {CH_BASS: g.tone_of, CH_LEAD: g.owner["lead"]}
        tone, (lprog, lvol, stack) = GV.TONES[g.tone_of], g.lead_tone
        drum, bass = dict(tone["drum"]), dict(tone["bass"])
        if stack is not None and tone["heavy"]:      # room for the thick lead
            drum[30], bass[7] = 108, 104
        want = {CH_BASS: (tone["prog"], bass, "bass"), CH_LEAD: (lprog, {7: lvol}, "lead"),
                CH_DRUM: (None, drum, "drums"),
                CH_PAD: ((stack[0], {7: stack[1], 73: 0, 72: 30}, "lead") if stack else (*g.pad_tone, "pad")),
                CH_TEX: (None, {7: self.fused.level if self.fused is not None else 100}, "tex")}
        want[CH_LEAD][1].update(GV.LEAD_CCS.get(who[CH_LEAD], {}))
        at = -1.0 / 6.0 if self.k > 1 else 0.0
        ev = []
        for ch, name in ((CH_BASS, "bass_prog"), (CH_LEAD, "lead_prog")):
            if self.tone_who.get(ch) not in (None, who[ch]):
                kn.touched.discard(name)
            self.tone_who[ch] = who[ch]
        for ch, (prog, ccs, part) in want.items():
            held = {CH_BASS: "bass_prog", CH_LEAD: "lead_prog"}.get(ch) in kn.touched
            if prog is not None and not held and self.tone_sent.get((ch, "prog"), self.prog_sent.get(ch)) != prog:
                ev.append((at, bytes([0xC0 | ch, prog]), part))
                for k in [k for k in self.tone_sent if k[0] == ch]:
                    del self.tone_sent[k]            # a program change resets the timbre's CCs
                self.tone_sent[(ch, "prog")] = self.prog_sent[ch] = prog
                if ch in self.sounding:
                    self.sounding[ch], self.note_shift[ch] = None, 0.0
                if ch == CH_LEAD:
                    self.fx_sent.clear()
                if ch == CH_PAD:
                    self.doubled[ch] = None
                    self.extra_active = {x for x in self.extra_active if x[0] != ch}
            for cc, val in ccs.items():
                if self.tone_sent.get((ch, cc)) != val:
                    ev.append((at, bytes([0xB0 | ch, cc, val]), part))
                    self.tone_sent[(ch, cc)] = val
        return ev

    def _tone_events(self):
        """Program changes and lead FX CCs for knobs that have been set (not sent before that)."""
        kn = self.kn
        ev = self._genre_sounds() if self.loops else []
        for ch, name, part, top in ((CH_BASS, "bass_prog", "bass", 12),
                                    (CH_LEAD, "lead_prog", "lead", 13)):
            if name not in kn.touched:
                continue
            prog = int(round(kn.v[name]))
            if prog < 0:
                continue
            prog = min(top, max(0, prog))
            if self.prog_sent.get(ch) != prog:
                ev.append((0.0, bytes([0xC0 | ch, prog]), part))
                self.prog_sent[ch] = prog
                for key in [x for x in self.tone_sent if x[0] == ch]:
                    del self.tone_sent[key]       # the genre's CCs of this part go again with the next step
                self.sounding[ch] = None          # a program change stops the part's sounding note
                self.note_shift[ch] = 0.0
                if ch == CH_LEAD:
                    self.fx_sent.clear()          # program change resets the timbre's CCs
        fx = {}
        if "lead_morph" in kn.touched:
            fx[74] = int(round(min(1.0, max(0.0, kn.v["lead_morph"])) * 127))
        if "lead_crush" in kn.touched:
            c = min(1.0, max(0.0, kn.v["lead_crush"]))
            fx[81] = int(round(127 - 107 * c))     # 127 = none .. 20 = heavy bit loss
            fx[80] = int(round(127 - 77 * c))      # 127 = none .. 50 = heavy sample-rate loss
        if "lead_vibrato" in kn.touched:
            fx[1] = int(round(min(1.0, max(0.0, kn.v["lead_vibrato"])) * 127))
        for cc in sorted(fx):
            val = fx[cc]
            if self.fx_sent.get(cc) != val:
                ev.append((0.0, bytes([0xB0 | CH_LEAD, cc, val]), "lead"))
                self.fx_sent[cc] = val
        return ev

    def events(self, out):
        """(fraction of the step, message, part) for one step; program/CC before note-offs before
        note-ons at the same moment. The part names route the message (`bass`, `lead`, `drums`,
        `drum:<lane>`, `pad`, `tex`)."""
        tone = self._tone_events()
        if self.extra is not None and self.genre is None:
            ev = self._extra_events(out)
        elif self.overlay:
            drums, bass, lead, pevs, extra_out = out
            ev = self._base_events(drums, bass, lead, pevs)
            ev += self._extra_events(extra_out)
            ev.sort(key=lambda e: (e[0], _msg_prio(e[1])))
        else:
            drums, bass, lead, pevs = out
            ev = self._base_events(drums, bass, lead, pevs)
        if tone:
            ev = sorted(tone + ev, key=lambda e: (e[0], _msg_prio(e[1])))
        shots = self._shot_events()
        if shots:
            ev = sorted(ev + shots, key=lambda e: (e[0], _msg_prio(e[1]) if isinstance(e[1], bytes) else 3))
        return ev

    def _fire(self, step):
        """One shot at the head of `step`: cut the one sounding, TEX REC LOOP on, and the stage cue."""
        sh, ev = self.shot, []
        if self.shot_sounding:
            ev.append((0.0, bytes([0x80 | CH_TEX, self.shot_sounding[0], 0]), "shot"))
        if not self.shot_prog or self.overlay or self.extra is not None:
            ev.append((0.0, bytes([0xC0 | CH_TEX, SHOT_PROG]), "shot"))   # the overlay may have changed it
            self.shot_prog = True
        ev.append((0.0, bytes([0x90 | CH_TEX, sh["key"], sh["vel"]]), "shot"))
        self.shot_sounding = (sh["key"], step + max(1, sh["length"]))
        self.shot_fired = step
        if sh["cue"]:
            seat = sh["seats"][self.shot_n % len(sh["seats"])]
            ev.append((sh["cue_ticks"] / 6.0, ("cue", sh["cue"].format(seat=seat).split()), "stage"))
        self.shot_n += 1
        return ev

    def shot_now(self):
        """For the live runners, at the head of the sounding step (after its own messages): a pressed
        `shot` fires now instead of with the next step made. Fractions are of the sounding step; a cue
        meant to go before the sound goes now and the sound waits instead."""
        if not self.kn.on["shot"]:
            return []
        self.kn.on["shot"] = False
        step = self.k - 1
        if self.shot_fired == step:
            return []
        lead = max(0, -self.shot["cue_ticks"]) / 6.0
        return [(0.0 if p == "stage" else max(0.0, f) + lead if lead else max(0.0, f), m, p)
                for f, m, p in self._fire(step)]

    def _shot_events(self):
        """Shots for the step being made: a `shot` pressed since (in --sim), the `shot_fill` 16ths and
        `shot_beat`, and the note-off `length` steps after a shot (part `shot`; stage cues part `stage`)."""
        kn = self.kn
        step = self.k - 1
        if kn.on["shot"]:
            kn.on["shot"] = False
            self.shot_steps.add(step)
        if kn.on["shot_fill"]:
            kn.on["shot_fill"] = False
            bar = step - step % 16 if step % 16 <= SHOT_FILL[0] else step - step % 16 + 16
            self.shot_steps.update(bar + p for p in SHOT_FILL)
        fire = (step in self.shot_steps or (kn.on["shot_beat"] and step % 16 in SHOT_BEAT)) \
            and self.shot_fired != step
        self.shot_steps.discard(step)
        if fire:
            return self._fire(step)
        if self.shot_sounding and step >= self.shot_sounding[1]:
            off = (0.0, bytes([0x80 | CH_TEX, self.shot_sounding[0], 0]), "shot")
            self.shot_sounding = None
            return [off]
        return []

    def release(self):
        shot = []
        if self.shot_sounding:
            shot = [bytes([0x80 | CH_TEX, self.shot_sounding[0], 0])]
            self.shot_sounding = None
        self.shot_steps.clear()
        self.shot_fired = None
        return shot + self._release()

    def _release(self):
        if self.loops:
            self.doubled = {CH_808: None, CH_PAD: None}
            on = sorted(self.extra_active) + [(ch, n) for ch, n in self.sounding.items() if n is not None]
            self.extra_active.clear()
            self.sounding = {CH_BASS: None, CH_LEAD: None}
            self.note_shift = {CH_BASS: 0.0, CH_LEAD: 0.0}
            return ([bytes([0x80 | ch, n, 0]) for ch, n in on]
                    + [bytes([0xB0 | ch, 123, 0]) for ch in (CH_BASS, CH_LEAD, CH_PAD, CH_TEX, CH_DRUM, CH_808)])
        if self.extra is not None and self.genre is None:
            ev = [bytes([0x80 | ch, key, 0]) for ch, key in sorted(self.extra_active)]
            self.extra_active.clear()
            self.sounding = {CH_BASS: None, CH_LEAD: None}
            self.note_shift = {CH_BASS: 0.0, CH_LEAD: 0.0}
            return ev + [bytes([0xB0 | ch, 123, 0]) for ch in (CH_BASS, CH_LEAD, 2, 3, CH_DRUM)]
        if self.overlay:
            ev = [bytes([0x80 | ch, key, 0]) for ch, key in sorted(self.extra_active)]
            ev += [bytes([0x80 | ch, n, 0]) for ch, n in self.sounding.items() if n is not None]
            self.extra_active.clear()
            self.sounding = {CH_BASS: None, CH_LEAD: None}
            self.note_shift = {CH_BASS: 0.0, CH_LEAD: 0.0}
            return ev + [bytes([0xB0 | ch, 123, 0]) for ch in (CH_BASS, CH_LEAD, 2, 3, CH_DRUM)]
        ev = [bytes([0x80 | ch, n, 0]) for ch, n in self.sounding.items() if n is not None]
        self.sounding = {CH_BASS: None, CH_LEAD: None}
        self.note_shift = {CH_BASS: 0.0, CH_LEAD: 0.0}
        return ev + [bytes([0xB0 | ch, 123, 0]) for ch in (CH_BASS, CH_LEAD, CH_DRUM)]


# -- outputs ----------------------------------------------------------------------------------------
class Record:
    """Keeps what was sent (seconds from the start) and writes a MIDI file and the knob log."""

    def __init__(self, path):
        self.path = path
        self.name = f"record {path}"
        self.ev = []
        self.t0 = None
        self.now = None                    # set by the player: the time of the message being sent

    def send(self, msg):
        if msg[0] < 0xF0:
            self.ev.append((self.now, bytes(msg)))

    def write(self, bpm, knobs, meta):
        ppq = 480
        data = bytearray(b"\x00\xff\x51\x03" + int(60e6 / bpm).to_bytes(3, "big"))
        last = 0
        for at, msg in sorted(self.ev, key=lambda e: e[0]):
            tick = max(last, round(at * bpm / 60 * ppq))
            d = tick - last
            vlq = [d & 0x7F]
            d >>= 7
            while d:
                vlq.append(0x80 | (d & 0x7F))
                d >>= 7
            data += bytes(reversed(vlq)) + msg
            last = tick
        data += b"\x00\xff\x2f\x00"
        os.makedirs(os.path.dirname(os.path.abspath(self.path)), exist_ok=True)
        with open(self.path, "wb") as f:
            f.write(b"MThd" + struct.pack(">IHHH", 6, 0, 1, ppq) + b"MTrk" + struct.pack(">I", len(data)) + data)
        log = dict(meta, changes=[[s, n, v] for s, n, v in knobs.changes])
        with open(os.path.splitext(self.path)[0] + ".json", "w", encoding="utf-8") as f:
            json.dump(log, f, ensure_ascii=False, indent=1)

    def close(self):
        pass


def line_peak(times_sizes):
    """Most bytes in any 0.1 s (3 per channel message)."""
    ev = sorted(times_sizes)
    best, j, acc = 0, 0, 0
    for i, (t, n) in enumerate(ev):
        acc += n
        while ev[j][0] <= t - 0.1:
            acc -= ev[j][1]
            j += 1
        best = max(best, acc)
    return best


# -- running ----------------------------------------------------------------------------------------
def sleep_until(t):
    while True:
        d = t - time.perf_counter()
        if d <= 0:
            return
        time.sleep(d - 0.0015) if d > 0.002 else None


class Runner:
    def __init__(self, player, knobs, control, sinks, record, clock_out=False, bars=None, quiet=False,
                 routing=None):
        self.p, self.kn, self.ctl, self.sinks, self.rec = player, knobs, control, sinks, record
        self.routing = routing
        self.clock_out = clock_out
        self.bars = bars
        self.quiet = quiet
        self.late = []
        self.resyncs = []                    # (song position, F8 tick restarted at) for each F2 that moved the count
        self.stage = None                    # osc.StageCue for the shots' stage cues
        self.cues = []                       # (time, words) stage cues sent
        self.shot_ons = []                   # times the shots' note-ons were sent
        self.sent = []                       # (time, bytes) logical channel messages, for the line rate
        self.sent_by_unit = {}               # output index -> [(time, bytes)] for the line rate per unit
        self.t_start = None

    def send(self, msg, at, sched=None, part=None, targets=None):
        if part == "stage":                  # ("cue", words): to the stage, not to a MIDI output
            if self.stage is not None:
                self.stage.cue(msg[1])
            self.cues.append((at, msg[1]))
            if sched is not None:
                self.late.append((at - sched) * 1e3)
            return
        if part == "shot" and msg[0] & 0xF0 == 0x90:
            self.shot_ons.append(at)
        if self.rec:
            self.rec.now = at - self.t_start
            self.rec.send(msg)
        if targets is not None:
            idxs = list(targets)
        elif part is not None and self.routing is not None:
            idxs = self.routing.resolve(part)
        else:
            idxs = range(len(self.sinks))
        for i in idxs:
            if 0 <= i < len(self.sinks):
                self.sinks[i].send(msg)
                if msg[0] < 0xF0:
                    self.sent_by_unit.setdefault(i, []).append((at, len(msg)))
        if msg[0] < 0xF0:
            self.sent.append((at, len(msg)))
        if sched is not None:
            self.late.append((at - sched) * 1e3)

    def status(self, bar):
        if self.quiet:
            return
        g = self.p.gen_ms[-16:]
        late = self.late[-64:]
        print(f"bar {bar:4d} | {self.kn.line()} | gen {max(g, default=0):.1f} ms"
              + (f" | late {max(late):.1f} ms" if late else ""), flush=True)

    def done(self):
        return self.bars is not None and self.p.k >= self.bars * 16

    def run_internal(self):
        """Our own clock at knobs bpm; the next step is made right after the sounding one is sent."""
        heap, n = [], 0
        t = time.perf_counter() + 0.3
        self.t_start = t
        if self.clock_out:
            self.send(b"\xfa", t)

        def push(at, msg, kind="msg", part=None):
            nonlocal n
            heapq.heappush(heap, (at, n, kind, msg, part))
            n += 1

        step_t = t
        dur = 60.0 / self.kn.v["bpm"] / 4
        out = self.p.make()
        for frac, msg, part in self.p.events(out):
            push(step_t + frac * dur, msg, part=part)
        push(step_t, None, "gen")
        while heap:
            at, _, kind, msg, part = heapq.heappop(heap)
            sleep_until(at)
            if kind == "msg":
                self.send(msg, time.perf_counter(), at, part=part)
                continue
            # "gen": the step at `at` has been sent; make the next one
            self.ctl.apply(self.kn, self.p.k) if self.ctl else None
            for frac, msg, part in self.p.shot_now():     # a shot pressed during the last step: now
                push(at + frac * dur, msg, part=part)
            if self.p.k % 16 == 0:
                self.status(self.p.k // 16)
            if self.done():
                break
            if self.clock_out:
                for i in range(6):
                    push(at + i * dur / 6, b"\xf8")
            dur = 60.0 / self.kn.v["bpm"] / 4
            step_t = at + dur
            out = self.p.make()
            for frac, msg, part in self.p.events(out):
                push(step_t + frac * dur, msg, part=part)
            push(step_t, None, "gen")
        # let the last step's drum note-offs go
        for at, _, kind, msg, part in sorted(heap):
            if kind == "msg":
                sleep_until(at)
                self.send(msg, time.perf_counter(), at, part=part)

    def run_external(self):
        """A step on every 6th MIDI clock after Start (FA) or from the first clock; Stop (FC) releases.

        Events with a negative fraction (yore notes of the next step) are held and sent in the
        earlier F8 phases (4/5) of the current step.  With --bars, the last step is still played
        through its six F8 phases before returning.

        Song position (F2, e.g. the stage's `fc85clock sync`) says which 16th the next F8 starts.
        When the count already agrees it changes nothing.  Otherwise (the runner joined a running
        clock) the notes are released, nothing is sent until the next bar line of that count, and
        the runner starts there from the top of a bar, as after FA.
        """
        clock = []
        tick, running = -1, True
        pending = []                         # (phase, message, part) of the step being played
        resync = None                        # F8 tick of the bar line to restart at after F2
        self.t_start = time.perf_counter()
        out = self.p.make()
        cur = self.p.events(out)
        total_steps = None if self.bars is None else self.bars * 16
        finished = False
        final_tick = None
        while not finished:
            self.ctl.apply(self.kn, self.p.k, clock)
            if not clock:
                time.sleep(0.0005)
                continue
            st = clock.pop(0)
            now = time.perf_counter()
            if isinstance(st, tuple):        # (0xF2, position): the next F8 starts that 16th
                pos = st[1]
                if tick + 1 != pos * 6:
                    for m in self.p.release():
                        self.send(m, now)
                    tick, pending, final_tick, cur = pos * 6 - 1, [], None, []
                    resync = -(-pos // 16) * 16 * 6
                    if resync == pos * 6:    # on a bar line already
                        self.p.restart()
                        cur = self.p.events(self.p.make())
                        resync = None
                    self.resyncs.append((pos, tick + 1 if resync is None else resync))
                continue
            if st == 0xFA:                   # start: from the top of a bar
                tick, running, pending, final_tick, resync = -1, True, [], None, None
                for m in self.p.release():
                    self.send(m, now)
                self.p.restart()
                cur = self.p.events(self.p.make())
            elif st == 0xFB:
                running = True
            elif st == 0xFC:
                running = False
                for m in self.p.release():
                    self.send(m, now)
                final_tick = None
            elif st == 0xF8 and running:
                tick += 1
                if resync is not None:       # after F2: silent until the bar line
                    if tick == resync - 1:
                        self.p.restart()
                        cur = self.p.events(self.p.make())
                        resync = None
                    continue
                phase = tick % 6
                if phase == 0:
                    pending = [(max(0, min(5, int(f * 6 + 0.5))), m, part)
                               for f, m, part in cur if f >= 0]
                    for _, m, part in [e for e in pending if e[0] == 0]:
                        self.send(m, now, part=part)
                    for f, m, part in self.p.shot_now():      # a shot pressed during the last step: now
                        ph = max(0, min(5, int(f * 6 + 0.5)))
                        if ph == 0:
                            self.send(m, now, part=part)
                        else:
                            pending.append((ph, m, part))
                    if self.p.k % 16 == 1:
                        self.status(self.p.k // 16)
                    if total_steps is not None and self.p.k >= total_steps:
                        # cur was the last step: no next make, but let its phases 1..5 play out
                        final_tick = tick + 5
                    else:
                        out = self.p.make()
                        cur = self.p.events(out)
                        for f, m, part in cur:
                            if f < 0:
                                pending.append((max(1, min(5, 6 + int(round(f * 6)))), m, part))
                else:
                    for _, m, part in [e for e in pending if e[0] == phase]:
                        self.send(m, now, part=part)
                if final_tick is not None and tick >= final_tick:
                    finished = True

    def run_sim(self, moves):
        """No clock: virtual time at the knobs' bpm; moves are applied at their bars (ramps every step)."""
        self.t_start = 0.0
        at = 0.0
        while not self.done():
            k = self.p.k
            for mv in moves:
                b0 = mv["bar"] * 16
                if "ramp" in mv:
                    b1 = mv["to_bar"] * 16
                    if b0 <= k <= b1:
                        for name, (v0, v1) in mv["ramp"].items():
                            self.kn.set(name, v0 + (v1 - v0) * (k - b0) / max(1, b1 - b0), k)
                elif k == b0:
                    for name, v in mv.get("set", {}).items():
                        self.kn.set(name, v, k)
                    for name in ([mv["press"]] if isinstance(mv.get("press"), str) else mv.get("press", [])):
                        self.kn.press(name, k)
                    if "cc" in mv and self.ctl:
                        ch = self.ctl.ch or 0
                        for num, val in mv["cc"]:
                            self.ctl.feed([0xB0 | ch, num, val])
                    if "note" in mv and self.ctl:
                        ch = self.ctl.ch or 0
                        for num in mv["note"]:
                            self.ctl.feed([0x90 | ch, num, 127])
            self.ctl.apply(self.kn, k) if self.ctl else None
            if k % 16 == 0:
                self.status(k // 16)
            dur = 60.0 / self.kn.v["bpm"] / 4
            for frac, msg, part in self.p.events(self.p.make()):
                self.send(msg, at + frac * dur, part=part)
            at += dur

    def stop(self):
        now = time.perf_counter() if self.t_start and self.t_start > 1 else (self.sent[-1][0] if self.sent else 0)
        for m in self.p.release():
            self.send(m, now)
        if self.clock_out:
            self.send(b"\xfc", now)


def on_board(model, port):
    """The model with its steps computed by the board at `port`; the model itself if there is no such board."""
    sys.path.insert(0, os.path.join(ROOT, "third_party", "fc85-snn"))
    try:
        import snn_link
        link = snn_link.SerialPort(port)
    except (ImportError, OSError) as e:
        print(f"SNN on this PC (no board at {port}): {e}", flush=True)
        return model
    board = snn_link.BoardModel(model, link, log=lambda s: print(s, flush=True))
    if board.failed:                             # never started: play exactly as without --board
        link.close()
        print(f"SNN on this PC (the board at {port} is not used)", flush=True)
        return model
    print(f"SNN on the board at {port}", flush=True)
    return board


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--list", action="store_true", help="list the MIDI devices")
    ap.add_argument("--out", action="append", default=[], help="MIDI output device (number or part of the name)")
    ap.add_argument("--osc", action="append", default=[],
                    help="host:port[@seat] of the UZDoom bridge's OSC (fc85_osc_port); repeat for several units")
    ap.add_argument("--seat", type=int, default=4, help="default seat for --osc without @seat (-1: the ring's head)")
    ap.add_argument("--route", help="JSON routing logical part -> output index (see Routing / routes.example.json)")
    ap.add_argument("--control", help="controller input device")
    ap.add_argument("--map", default=os.path.join(HERE, "lcxl.json"))
    ap.add_argument("--clock-in", help="follow MIDI clock from this input device (may be the controller)")
    ap.add_argument("--clock-out", action="store_true", help="also send MIDI clock (24 a beat), start and stop")
    ap.add_argument("--bpm", type=float, default=140)
    ap.add_argument("--style", default="nes")
    ap.add_argument("--temp", type=float, default=1.0)
    ap.add_argument("--root", default="E", help="key root, or 'none' for no scale mask")
    ap.add_argument("--scale", default="minor", choices=SCALE_NAMES)
    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--bars", type=int, help="stop after this many bars")
    ap.add_argument("--pattern", default="none", help="genre drum pattern: none, " + ", ".join(P.names()))
    ap.add_argument("--swing", type=float, help="delay odd 16ths by up to 2 ticks: 0..1 (default: the template's)")
    ap.add_argument("--pattern-strength", type=float, default=None,
                    help="1 = the template as written; lower lets the SNN decide the optional hits "
                         "and add its own (the X backbone and the ornaments stay); "
                         "default: the template's (patterns.json)")
    ap.add_argument("--genre", default="none",
                    help="SNN genre-mode drums with the 6-slot head: none, " + ", ".join(GR.STYLES))
    ap.add_argument("--groove", choices=("draw", "loop"), default="draw",
                    help="how --genre plays: draw (every 16th drawn from the heads) or loop (loops that are answered "
                         "and broken over 8 bars, one sound per genre; tools/model/groove.py)")
    ap.add_argument("--extra", default="none",
                    help="experimental procedural layer outside the SNN (solo, or with --genre as overlay): none, "
                         + ", ".join(EX.STYLES))
    ap.add_argument("--grain", type=float, default=EX.DEFAULT_GRAIN,
                    help="experimental botanica grain 0..1 (0 sparse STONE GRN .. 1 dense FOLEY GRN)")
    ap.add_argument("--overlay-mode", choices=("fused", "independent"), default=None,
                    help="overlay method for --extra with --genre: fused (SNN-following, default) or independent")
    ap.add_argument("--head", default=GR.DEFAULT_HEAD,
                    help="numpy head weights for --genre (export_head.py writes them)")
    ap.add_argument("--knob", action="append", default=[], help="starting value, e.g. drum_density=0.6")
    ap.add_argument("--bass-prog", type=int, help="program change for the bass at the start (README §02.2)")
    ap.add_argument("--lead-prog", type=int, help="program change for the lead at the start")
    ap.add_argument("--record", help="write what was sent to this MIDI file (and the knob moves to .json)")
    ap.add_argument("--sim", help="no clock: play the knob moves in this JSON file (with --record)")
    ap.add_argument("--model", help="the numpy model (default build/model/snn_np.npz; export_np.py writes it)")
    ap.add_argument("--board", help="COM port of the board that computes the SNN (Tang Nano 20K); default: this PC")
    ap.add_argument("--stage-osc", help="host:port of the stage's OSC (fc85_osc_port) for the shots' cues")
    ap.add_argument("--shot-cue", default="hit {seat}",
                    help="stage cue step sent with each shot ({seat} from --shot-seats; '' for none)")
    ap.add_argument("--shot-seats", default="0", help="seats whose characters shoot, in turn (e.g. 0,1)")
    ap.add_argument("--shot-key", type=int, default=60, help="TEX key of the shot (REC LOOP; 60 = as recorded)")
    ap.add_argument("--shot-len", type=int, default=4, help="16ths until the shot's note-off (REC0 is 1.04 s)")
    ap.add_argument("--shot-cue-ticks", type=int, default=SHOT_CUE_TICKS,
                    help="MIDI clocks (1/6 of a 16th) to move the stage cue from the shot's sound: -5..5 "
                         "(negative: the cue first, so the firing frame meets the sound)")
    ap.add_argument("--quiet", action="store_true")
    a = ap.parse_args()

    if a.list:
        import winmm
        print("MIDI inputs: ", winmm.inputs())
        print("MIDI outputs:", winmm.outputs())
        return 0
    moves, meta_sim = [], {}
    if a.sim:
        meta_sim = json.load(open(a.sim, encoding="utf-8"))
        moves = meta_sim.get("moves", [])
        for k in ("bpm", "style", "root", "scale", "seed", "bars", "temp", "pattern", "swing",
                  "pattern_strength", "genre", "groove", "extra", "grain", "overlay_mode", "tex_mode"):
            if k in meta_sim:
                setattr(a, k, meta_sim[k])
        if a.out or a.osc or a.control or a.clock_in or a.stage_osc:
            ap.error("--sim plays without a clock: give only --record")
    try:
        pattern = "none" if P.resolve(a.pattern) is None else a.pattern
    except KeyError as e:
        ap.error(str(e))
    genre = "none" if a.genre in (None, "", "none") else a.genre
    if genre != "none" and genre not in GR.STYLES:
        ap.error("--genre must be none, " + ", ".join(GR.STYLES))
    extra = "none" if a.extra in (None, "", "none") else a.extra
    if extra != "none" and extra not in EX.STYLES:
        ap.error("--extra must be none, " + ", ".join(EX.STYLES))
    grain = float(a.grain)
    if not 0.0 <= grain <= 1.0:
        ap.error("--grain must be 0..1")
    if genre != "none" and pattern != "none":
        ap.error("--genre cannot be combined with --pattern")
    if extra != "none" and pattern != "none":
        ap.error("--extra cannot be combined with --pattern")
    overlay_mode = a.overlay_mode or "fused"
    if a.overlay_mode is not None and not (extra != "none" and genre != "none"):
        ap.error("--overlay-mode is only used with --extra and --genre")
    swing = P.default_swing(pattern) if a.swing is None else float(a.swing)
    if not 0.0 <= swing <= 1.0:
        ap.error("--swing must be 0..1")
    strength = P.default_strength(pattern) if a.pattern_strength is None else float(a.pattern_strength)
    if not 0.0 <= strength <= 1.0:
        ap.error("--pattern-strength must be 0..1")
    seed = a.seed if a.seed is not None else random.randrange(1 << 30)
    model = S.load(a.model)
    print(f"model {a.model or S.DEFAULT_PATH} (from {model.meta['source']}, "
          f"sha256 {model.meta['source_sha256'][:12]})", flush=True)
    if a.board:
        model = on_board(model, a.board)
    head = None
    if genre != "none":
        try:
            head = GR.Head(a.head)
        except OSError as e:
            ap.error(f"--head {a.head}: {e}")
        print(f"genre {genre}, head {a.head}", flush=True)
    if extra != "none" and genre != "none":
        if overlay_mode == "fused":
            print(f"extra {extra} overlay on genre {genre} fused (grain {grain:g}, "
                  "PAD/TEX/chop following SNN)", flush=True)
        else:
            print(f"extra {extra} overlay on genre {genre} independent (grain {grain:g}, "
                  "8-bar phrases, PAD/TEX/chop)", flush=True)
    elif extra != "none":
        print(f"extra {extra} (outside SNN, grain {grain:g}, 8-bar phrases)", flush=True)
    if extra == "none":
        warm = S.Generator(model, 0)         # a few steps before the clock, so the first ones are not slow
        for _ in range(16):
            warm.step(model.defaults, np.zeros(model.n_z), model.style_vec("nes"))
    root = None if str(a.root).lower() == "none" else a.root
    knobs = Knobs(model, a.style, a.temp, root, a.scale, a.bpm, pattern=pattern, swing=swing,
                  pattern_strength=strength, genre=genre, extra=extra, grain=grain,
                  overlay_mode=overlay_mode, tex_mode=getattr(a, "tex_mode", 0))
    for kv in a.knob:
        k, v = kv.split("=")
        knobs.set(k, float(v) if k not in ("root", "scale") else v)
    knobs.changes.clear()
    control = Control(a.map, knobs.ranges) if (a.control or a.sim or a.clock_in) else None

    sinks, inputs = [], []
    try:
        if a.out or a.control or a.clock_in or a.clock_out:
            import winmm
        for o in a.out:
            sinks.append(winmm.MidiOut(o))
        for spec in a.osc:
            import osc
            seat = a.seat
            addr = spec
            if "@" in spec:
                addr, seat_text = spec.rsplit("@", 1)
                try:
                    seat = int(seat_text)
                except ValueError:
                    ap.error(f"--osc {spec}: seat after @ must be an integer")
            host, port = addr.rsplit(":", 1)
            try:
                port = int(port)
            except ValueError:
                ap.error(f"--osc {spec}: port must be an integer")
            sinks.append(osc.OscSeat(host, port, None if seat < 0 else seat))
        rec = Record(a.record) if a.record else None
        if not sinks and not rec:
            ap.error("nowhere to send: give --out, --osc or --record")
        try:
            if a.route:
                with open(a.route, encoding="utf-8") as f:
                    route_spec = json.load(f)
                routing = Routing(route_spec, len(sinks))
            else:
                routing = Routing({}, len(sinks))
        except (OSError, ValueError) as e:
            ap.error(f"--route {a.route}: {e}")
        if a.control:
            inputs.append(winmm.MidiIn(a.control, control.feed))
        if a.clock_in and (not a.control or a.clock_in != a.control):
            inputs.append(winmm.MidiIn(a.clock_in, control.feed))
        to = [f"[{i}] {s.name}" for i, s in enumerate(sinks)]
        if rec:
            to.append(f"(record) {rec.name}")
        print("sending to:", ", ".join(to), flush=True)
        if a.route:
            print("routes:", {k: v for k, v in routing.spec.items()}, flush=True)
        if inputs:
            print("listening to:", ", ".join(i.name for i in inputs), flush=True)
        print(f"seed {seed}; Ctrl+C stops", flush=True)

        player = Player(model, knobs, seed, genre=None if genre == "none" else genre, head=head,
                        extra=None if extra == "none" else extra, groove=a.groove,
                        progs={CH_BASS: a.bass_prog, CH_LEAD: a.lead_prog})
        try:
            seats = [int(x) for x in str(a.shot_seats).split(",") if x.strip()]
        except ValueError:
            ap.error("--shot-seats must be integers separated by commas")
        if not seats or not 0 <= a.shot_key <= 127 or a.shot_len < 1 or not -5 <= a.shot_cue_ticks <= 5:
            ap.error("--shot-seats, --shot-key 0..127, --shot-len >= 1, --shot-cue-ticks -5..5")
        player.shot.update(key=a.shot_key, length=a.shot_len, cue=a.shot_cue, seats=seats,
                           cue_ticks=a.shot_cue_ticks)
        run = Runner(player, knobs, control, sinks, rec, a.clock_out, a.bars, a.quiet, routing=routing)
        if a.stage_osc:
            import osc
            host, port = a.stage_osc.rsplit(":", 1)
            run.stage = osc.StageCue(host, int(port))
            print("stage cues to:", run.stage.name, flush=True)
        run.t_start = time.perf_counter()
        for ch, p, part in ((CH_BASS, a.bass_prog, "bass"), (CH_LEAD, a.lead_prog, "lead")):
            if p is not None:
                run.send(bytes([0xC0 | ch, p]), run.t_start, part=part)
        for part, msg in player.setup():
            run.send(msg, run.t_start, part=part)
        for idx, msg in routing.init:
            run.send(msg, run.t_start, targets=[idx])
        try:
            if a.sim:
                run.run_sim(moves)
            elif a.clock_in:
                run.run_external()
            else:
                run.run_internal()
        except KeyboardInterrupt:
            print("stopping", flush=True)
        finally:
            run.stop()
        g = sorted(player.gen_ms)
        if run.sent_by_unit:
            lp = max(line_peak(v) for v in run.sent_by_unit.values())
        else:
            lp = line_peak(run.sent)
        rep = {"steps": player.k, "seed": seed, "gen_ms_median": round(g[len(g) // 2], 2) if g else None,
               "gen_ms_max": round(g[-1], 2) if g else None,
               "line_peak_bytes_per_0.1s": lp, "line_limit": S.LINE_BYTES,
               "outputs": len(sinks),
               "pattern": knobs.pattern, "swing": round(knobs.v["swing"], 3),
               "pattern_strength": knobs.pattern_strength, "genre": genre,
               "groove": a.groove if genre != "none" else "none", "extra": extra,
               "grain": round(knobs.v["grain"], 3),
               "tex_mode": int(round(knobs.v.get("tex_mode", 0))),
               "overlay": bool(genre != "none" and extra != "none"),
               "overlay_mode": overlay_mode if (genre != "none" and extra != "none") else "none"}
        if hasattr(model, "port"):
            rep["snn"] = f"PC since the board stopped: {model.failed}" if model.failed else f"board {a.board}"
        if run.resyncs:
            rep["resyncs"] = run.resyncs
        if player.shot_n:
            rep["shots"] = player.shot_n
            rep["stage_cues"] = len(run.cues)
            lead = sorted(min((o - c for o in run.shot_ons if o >= c - 1e-6), default=0) * 1e3
                          for c, _ in run.cues)
            if lead:
                rep["cue_before_sound_ms"] = [round(lead[0], 1), round(lead[len(lead) // 2], 1), round(lead[-1], 1)]
        if run.late:
            lt = sorted(run.late)
            rep.update(late_ms_median=round(lt[len(lt) // 2], 2), late_ms_p99=round(lt[int(len(lt) * 0.99)], 2),
                       late_ms_max=round(lt[-1], 2))
        print(json.dumps(rep), flush=True)
        if rec:
            rec.write(knobs.v["bpm"] if a.sim else a.bpm, knobs,
                      dict(rep, style=a.style, root=a.root, scale=a.scale))
            print("wrote", rec.path, flush=True)
    finally:
        for i in inputs:
            i.close()
        for s in sinks:
            s.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
