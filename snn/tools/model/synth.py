"""Synthetic genre drum patterns on the 96-tick bar grid (6 slots per 16th), numpy only.

Genre grammars are hand-written from the structural statistics extracted from the reference folders
(see docs/impl/synth.md; no reference file is read here and no reference pattern is copied).
Targets for the SNN's 6-slot readout head: 8 lanes x 96 ticks per bar, with velocities and gates.

Styles (3): dnb (amen/liquid/jungle), trap (trap/drill/jerk), baile (classic/tchu/montagem).
Baile applies the cumbia/baile "yore": every note not on a quarter-note beat head is moved earlier
by yore ticks (default 2 ticks = 1/12 beat on the 96-tick bar).
"""
import argparse

import numpy as np

STYLES = ("dnb", "trap", "baile")
SUBSTYLES = {
    "dnb": ("amen", "liquid", "jungle"),
    "trap": ("trap", "drill", "jerk"),
    "baile": ("classic", "tchu", "montagem"),
}
LANES = ("kick", "snare", "clap", "rim", "hat", "ohat", "shaker", "perc")
KEYS = {"kick": 36, "snare": 38, "clap": 39, "rim": 37, "hat": 42, "ohat": 46, "shaker": 69, "perc": 54}
VEL = {"X": 122, "x": 104, "o": 86, "-": 60}
LANE_VEL_OFFSET = {"kick": 0, "snare": 0, "clap": -4, "rim": 2, "hat": 0, "ohat": 2, "shaker": -20, "perc": -6}
LANE_DUR_TICKS = {"kick": 2.0, "snare": 2.2, "clap": 1.8, "rim": 1.0, "hat": 1.0, "ohat": 2.5,
                  "shaker": 0.8, "perc": 1.2}
# helper: 16 cells each 6 chars


def pat(*cells):
    """A 16-cell, 6-slot lane pattern (each argument is one 16th cell)."""
    assert len(cells) == 16
    assert all(len(c) == 6 for c in cells)
    return tuple(cells)


def from16(s):
    """A 16-char 16th-grid pattern -> 16 cells of 6 slots (`X`, `x`, `o`, `-`, `.`)."""
    assert len(s) == 16
    return tuple((c + ".....") if c != "." else "......" for c in s)


def from_grid(grid):
    """grid: dict lane -> 16-char string or 16 tuple of 6-char cells."""
    out = {}
    for ln, v in grid.items():
        if isinstance(v, str):
            out[ln] = from16(v)
        else:
            out[ln] = tuple(v)
    return out


# -- motif pools ------------------------------------------------------------------------------------
DnB = {
    "kicks": [from16("X.x.......xx...."), from16("..xx......x....."), from16("X.x.....x.x....."),
              from16("X.......X.x...x."), from16("X..x......xx...."), from16("X.x.......x.x...")],
    "snares": [from16("....X..x.x..X..x"), from16("....X..x.x..X..."), from16("....X...x...X..x"),
               from16("....X..o.x..X..x"), from16("....X..x.o..X...")],
    "hat": [from16("x.x.x.x.x.x.x.x."), from16("x.x.x.x.x.x.x.o."), from16("x.x.x.x.x.x.o.x.")],
    "ohat": [from16("..o...o...o...o."), from16("......o.......o.")],
    "perc": [from16("........o......."), from16("....o.......o...")],
}

TRAP = {
    # Kick patterns: mostly on-beat/half-time shapes first, syncopated ones mixed in with weight;
    # a phrase picks one base motif and varies it in some bars instead of redrawing every bar.
    "kicks": [from16("X.......X......."), from16("X.......X...x..."), from16("X...X...X......."),
              from16("X...X.......x..."), from16("X...X...X...X..."), from16("X.....x...x....."),
              from16("X..x....X.....x."), from16("X.....x.X......."), from16("X........x..x..."),
              from16("X...X.....x.....")],
    "kick_w": [0.48, 0.13, 0.09, 0.07, 0.02, 0.05, 0.04, 0.04, 0.05, 0.03],
    "snares": [from16("........X......."), from16("........X.....o."), from16("........X..o....")],
    "claps": [from16("........x......."), from16("........X......."), from16("....o...x......."),
              from16("........X.....o.")],
}

BAILE = {
    # Quantized (pre-yore) reggaeton/baile backbone: kick on beat heads, rim on the 3-3-2
    # offbeat 16ths (3, 6, 11, 14), with baile variants.  yore then moves every non-beat-head
    # note earlier by yore_ticks (2 ticks = 1/12 beat on the 96-tick bar).
    "kicks": [from16("X...X...X...X..."), from16("X...x...X...X..."), from16("X...X..x....X..."),
              from16("X...x...X...X...")],
    "rims": [from16("...X..X....X..X."), from16("...X..X....X..X."), from16("...X..X..o.X..X."),
             from16("...X..X....X..Xo"), from16("...x..x....x..x.")],
    "claps": [from16("...X..X....X..X."), from16("....x.......x..."), from16("...o..o....o..o.")],
    "snares": [from16("...x..x....x..x."), from16("...o..o....o..o.")],
    "hats": [from16("x.x.x.x.x.x.x.x."), from16("xxxxxxxxxxxxxxxx"), from16("x..x..x.x..x..x.")],
    "shakers": [from16("xxxxxxxxxxxxxxxx"), from16("x.x.x.x.x.x.x.x."), from16("x..x..x.x..x..x.")],
    "perc": [from16("x..x..x..x..x..."), from16("x..x....x..x...."), from16("x..x..x.x..x..x."),
             from16("x..x..x....x..x.")],
}


def _rng_for(style, seed):
    return np.random.default_rng([int(seed) & 0xFFFFFFFF, sum(map(ord, style)) * 7919 + 13])


def _weighted(rng, items, weights=None):
    if weights is None:
        i = int(rng.integers(0, len(items)))
    else:
        w = np.asarray(weights, float)
        i = int(rng.choice(len(items), p=w / w.sum()))
    return items[i]


def _apply_swing(rng, cells, prob=0.0, max_shift=1, lanes=None):
    """Shift some odd 16ths' slot-0 hit to slot 1/2 (swing), keeping other slots as they are."""
    if prob <= 0:
        return cells
    out = []
    for i, c in enumerate(cells):
        if i % 2 == 1 and c[0] in "Xxo-" and rng.random() < prob:
            sh = int(rng.integers(1, max_shift + 1))
            c = "......"[:sh] + c[0] + c[1:6 - sh]
        out.append(c)
    return tuple(out)


def _cells_to_events(cells, lane, rng, velocity_jitter=6, ghost_drop=0.0):
    ev = []
    for cell_i, cell in enumerate(cells):
        for slot, ch in enumerate(cell):
            if ch == ".":
                continue
            if ch == "-" and rng.random() < ghost_drop:
                continue
            v = VEL[ch] + LANE_VEL_OFFSET[lane] + int(rng.integers(-velocity_jitter, velocity_jitter + 1))
            v = int(max(1, min(127, v)))
            dur = LANE_DUR_TICKS[lane]
            if cell.count(ch) > 1 and slot > 0:
                dur = min(dur, 1.0)
            ev.append((cell_i * 6 + slot, lane, v, dur))
    return ev


# -- generative ornament helpers -------------------------------------------------------------------
HAT_ORNAMENTS = [
    ("single", [0], 0.72),
    ("32nd", [0, 3], 0.13),
    ("triplet", [0, 2, 4], 0.06),
    ("double", [0, 2], 0.03),
    ("offbeat", [3], 0.03),
    ("roll3", [0, 2, 3], 0.03),
]


def _gen_hat_cell(rng, kind, v="x"):
    """kind selects ornament distribution profile."""
    if kind == "straight":
        w = [0.88, 0.07, 0.02, 0.02, 0.01, 0.0]
    elif kind == "busy":
        w = [0.65, 0.17, 0.10, 0.03, 0.02, 0.03]
    elif kind == "roll":
        w = [0.10, 0.25, 0.30, 0.05, 0.05, 0.25]
    elif kind == "finer":
        w = [0.46, 0.27, 0.16, 0.06, 0.03, 0.02]
    elif kind == "sparse":
        w = [0.96, 0.03, 0.01, 0.0, 0.0, 0.0]
    else:
        w = [0.80, 0.10, 0.05, 0.02, 0.01, 0.02]
    _, slots, _ = _weighted(rng, HAT_ORNAMENTS, w)
    cell = ["."] * 6
    for j, s in enumerate(slots):
        cell[s] = v if j == 0 else ("o" if rng.random() < 0.3 else v)
    return "".join(cell)


def _gen_hat_bar(rng, profile, fill=False):
    cells = []
    for i in range(16):
        if fill and i >= 12:
            if rng.random() < 0.9:
                cells.append(_gen_hat_cell(rng, "roll", "x"))
            else:
                cells.append("......")
            continue
        on8 = (i % 2 == 0)
        p = {"straight": 0.72 if on8 else 0.26, "busy": 0.80 if on8 else 0.40,
             "finer": 0.86 if on8 else 0.52, "sparse": 0.65 if on8 else 0.18,
             "half": 0.75 if on8 else 0.12}.get(profile, 0.65)
        if rng.random() < p:
            if profile == "finer":
                k = "finer" if rng.random() < 0.75 else "busy"
            else:
                k = "busy" if (profile == "busy" and rng.random() < 0.22) or rng.random() < 0.08 else "straight"
            if profile == "sparse":
                k = "sparse"
            cells.append(_gen_hat_cell(rng, k, "x"))
        else:
            cells.append("......")
    return tuple(cells)


def _gen_fill(rng, style, ev, bar_start, last_cells=(12, 16), density=1.0):
    """Add a drum fill in the last beat(s) of a bar; returns appended (tick,lane,vel,dur)."""
    out = []
    kind = _weighted(rng, ["snare_roll", "hat_roll", "perc_flurry", "both"])
    if style == "baile":
        kind = _weighted(rng, ["perc_flurry", "snare_roll", "both", "hat_roll"],
                         [0.35, 0.25, 0.2, 0.2])
    c0, c1 = last_cells
    if kind in ("snare_roll", "both"):
        start_cell = int(rng.integers(c0, max(c0 + 1, c1 - 1)))
        if rng.random() < 0.55:
            for c in range(start_cell, c1):
                for j, s in enumerate((0, 2, 4)):
                    if rng.random() < 0.62 * density:
                        out.append((bar_start + c * 6 + s, "snare",
                                    int(rng.integers(55, 95) + 10 * (j == 0)), 1.0))
        else:
            for c in range(start_cell, c1):
                for s in range(6):
                    if rng.random() < 0.50 * density:
                        out.append((bar_start + c * 6 + s, "snare", int(rng.integers(48, 100)), 0.8))
    if kind in ("hat_roll", "both"):
        for c in range(c0, min(c1, c0 + 2)):
            for s in range(6):
                if rng.random() < 0.36 * density:
                    out.append((bar_start + c * 6 + s, "hat", int(rng.integers(70, 108)), 0.8))
    if kind in ("perc_flurry", "both"):
        for c in range(c0, c1):
            if rng.random() < 0.30 * density:
                s = int(rng.integers(0, 6))
                out.append((bar_start + c * 6 + s, "perc", int(rng.integers(70, 110)), 1.0))
        if style == "baile" and rng.random() < 0.6:
            for c in rng.choice(np.arange(c0, c1), size=1, replace=False):
                out.append((bar_start + int(c) * 6 + 3, "perc", int(rng.integers(75, 110)), 1.0))
    return out


# -- per-genre bar generation ----------------------------------------------------------------------
def _mutate_cells(rng, cells, p_drop=0.06, p_add=0.04, add_char="o"):
    out = []
    for c in cells:
        c = list(c)
        if c[0] != "." and rng.random() < p_drop:
            c[0] = "."
        elif c[0] == "." and rng.random() < p_add:
            c[0] = add_char
        # small chance of a 32nd pickup inserted at slot 3 in a non-empty cell
        if c[0] != "." and rng.random() < 0.05:
            c[3] = "o" if c[0] in "Xx" else c[3]
        out.append("".join(c))
    return tuple(out)


def gen_dnb(rng, bars, substyle):
    events = []
    ghost_drop = 0.28
    for b in range(bars):
        bar0 = b * 96
        fill = (b % 4 == 3)
        kicks = _weighted(rng, DnB["kicks"])
        snares = _weighted(rng, DnB["snares"])
        if rng.random() < 0.12:
            kicks = _mutate_cells(rng, kicks, 0.08, 0.03, "x")
        if b % 2 == 1 and rng.random() < 0.4:
            snares = _weighted(rng, DnB["snares"])
        hats = _weighted(rng, DnB["hat"])
        if substyle == "jungle" or rng.random() < 0.08:
            hc = [list(c) for c in hats]
            for i in range(16):
                if rng.random() < 0.08:
                    hc[i] = list("o..o.." if rng.random() < 0.5 else "x...o.")
                elif hc[i][0] != "." and rng.random() < 0.04:
                    hc[i][3] = "o"
            hats = tuple("".join(c) for c in hc)
        snares = _mutate_cells(rng, snares, 0.02, 0.00, "o")
        for cells, lane in ((kicks, "kick"), (snares, "snare"), (hats, "hat")):
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(cells, lane, rng, 5,
                                                                               ghost_drop if lane == "snare" else 0.0)]
        if rng.random() < 0.10:
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in
                       _cells_to_events(_weighted(rng, DnB["ohat"]), "ohat", rng, 5)]
        if rng.random() < 0.10:
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in
                       _cells_to_events(_weighted(rng, DnB["perc"]), "perc", rng, 5)]
        if fill:
            events += _gen_fill(rng, "dnb", events, bar0, (13, 16), 0.42)
            if rng.random() < 0.25:
                for c in (10, 11):
                    if rng.random() < 0.4:
                        events.append((bar0 + c * 6 + 3, "snare", int(rng.integers(50, 80)), 1.0))
    return events


def gen_trap(rng, bars, substyle):
    events = []
    if substyle == "drill":
        kicks_pool, claps_pool = TRAP["kicks"], TRAP["claps"]
        hat_profile = "busy"
    elif substyle == "jerk":
        kicks_pool, claps_pool = TRAP["kicks"], TRAP["claps"]
        hat_profile = "finer"
    else:
        kicks_pool, claps_pool = TRAP["kicks"], TRAP["claps"]
        hat_profile = "straight"
    base_kicks = _weighted(rng, kicks_pool, TRAP["kick_w"] if kicks_pool is TRAP["kicks"] else None)
    base_claps = _weighted(rng, claps_pool)
    base_snares = _weighted(rng, TRAP["snares"])
    for b in range(bars):
        bar0 = b * 96
        fill = (b % 4 == 3)
        kicks = base_kicks if (not fill and rng.random() < 0.80) else \
            _weighted(rng, kicks_pool, TRAP["kick_w"] if kicks_pool is TRAP["kicks"] else None)
        kicks = _mutate_cells(rng, kicks, 0.02, 0.01, "x")
        claps = base_claps if rng.random() < 0.80 else _weighted(rng, claps_pool)
        snares = base_snares if rng.random() < 0.80 else _weighted(rng, TRAP["snares"])
        if substyle == "drill":
            # drill has some claps/snares at beat 2/4 syncopations (a minority of bars)
            r = rng.random()
            if r < 0.14:
                claps = from16("....x.......X...")
            elif r < 0.28:
                snares = from16("....X...x...X...")
        # layer snare and clap sometimes
        lay = rng.random()
        for cells, lane in ((kicks, "kick"),):
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(cells, lane, rng, 4)]
        if lay < 0.50:
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(claps, "clap", rng, 5)]
        elif lay < 0.94:
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(snares, "snare", rng, 5)]
            if rng.random() < 0.30:
                events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(claps, "clap", rng, 5)]
        else:
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(snares, "snare", rng, 5)]
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(claps, "clap", rng, 5)]
        # hats: generative per cell + occasional roll bursts
        prof = hat_profile if not fill else "busy"
        hats = _gen_hat_bar(rng, prof, fill=False)
        events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(hats, "hat", rng, 6, 0.08)]
        roll_cells = []
        if rng.random() < 0.15:
            roll_cells.append(int(rng.integers(4, 15)))
        if fill:
            roll_cells += [12, 13, 14, 15]
        for c in roll_cells:
            for s in range(6):
                if rng.random() < (0.55 if substyle == "jerk" else 0.40):
                    events.append((bar0 + c * 6 + s, "hat", int(rng.integers(70, 112)), 0.8))
        # open hats / rim / perc accompaniment
        if rng.random() < 0.45:
            oh_cells = rng.choice([2, 6, 10, 14, 8, 12], size=int(rng.integers(1, 2)), replace=False)
            for c in oh_cells:
                events.append((bar0 + int(c) * 6, "ohat", int(rng.integers(80, 112)), 2.2))
        if rng.random() < 0.20:
            for c in rng.choice([3, 7, 11, 14, 15], size=1, replace=False):
                events.append((bar0 + int(c) * 6 + int(rng.choice([0, 3])), "rim",
                               int(rng.integers(75, 105)), 1.0))
        if rng.random() < 0.25:
            for c in rng.choice([1, 5, 9, 13, 6, 14], size=1, replace=False):
                events.append((bar0 + int(c) * 6 + int(rng.choice([0, 3])), "perc",
                               int(rng.integers(70, 105)), 1.0))
        if fill:
            events += _gen_fill(rng, "trap", events, bar0, (12, 16), 0.65)
    return events


def gen_baile(rng, bars, substyle):
    events = []
    B = BAILE
    for b in range(bars):
        bar0 = b * 96
        fill = (b % 4 == 3)
        kw = [0.55, 0.12, 0.18, 0.15] if substyle != "montagem" else [0.55, 0.15, 0.20, 0.10]
        kicks = _weighted(rng, B["kicks"], kw)
        kicks = _mutate_cells(rng, kicks, 0.02, 0.0, "x")
        events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(kicks, "kick", rng, 4)]
        # the reggaeton/baile 3-3-2 offbeat pattern (before yore: cells 3,6,11,14)
        main_lane = _weighted(rng, ["rim", "snare", "clap"], [0.40, 0.35, 0.25])
        if main_lane == "rim":
            main_cells = _weighted(rng, B["rims"])
        elif main_lane == "snare":
            main_cells = _weighted(rng, B["snares"])
        else:
            main_cells = _weighted(rng, B["claps"])
        main_cells = _mutate_cells(rng, main_cells, 0.04, 0.0, "o")
        events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(main_cells, main_lane, rng, 6)]
        # layer clap/snare, usually on the same offbeat or as a lighter backbeat
        if rng.random() < 0.35:
            layer_lane = "clap" if main_lane != "clap" else "snare"
            layer_cells = _weighted(rng, [from16("...o..o....o..o."), from16("....o.......o...")])
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(layer_cells, layer_lane, rng, 7)]
        # straight 16th/8th shaker and hat before yore
        if rng.random() < 0.22:
            sc = _weighted(rng, B["shakers"], [0.25, 0.55, 0.20])
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(sc, "shaker", rng, 6)]
        if rng.random() < 0.55:
            hc = _weighted(rng, B["hats"], [0.55, 0.25, 0.20])
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(hc, "hat", rng, 6)]
        # percussion: syncopated 16th base pattern, yore moves its non-head hits
        if rng.random() < 0.55:
            pc = _weighted(rng, B["perc"], [0.35, 0.25, 0.25, 0.15])
            if rng.random() < 0.25:
                pc = _mutate_cells(rng, pc, 0.05, 0.0, "o")
            events += [(bar0 + t, ln, v, d) for t, ln, v, d in _cells_to_events(pc, "perc", rng, 6)]
        if rng.random() < 0.22:
            _c = int(rng.choice([1, 5, 9, 13, 2, 6, 10, 14]))
            events.append((bar0 + _c * 6, "rim", int(rng.integers(78, 104)), 1.0))
        if rng.random() < 0.20:
            events.append((bar0 + int(rng.choice([2, 6, 10, 14])) * 6, "ohat",
                           int(rng.integers(72, 100)), 1.8))
        if fill:
            events += _gen_fill(rng, "baile", events, bar0, (12, 16), 0.70)
    return events


def _apply_yore(events, yore, total_ticks):
    """Cumbia/baile 'yore': move every note that is not on a quarter-note beat head earlier."""
    if not yore:
        return events
    out = []
    for tick, lane, vel, dur in events:
        if tick % 24 != 0:
            tick = (tick - yore) % total_ticks
        out.append((tick, lane, vel, dur))
    return out


# -- synthetic bass and lead (same synthetic dataset, 16th-state targets) --------------------------
_EM = (0, 2, 3, 5, 7, 8, 10)   # E natural minor intervals


def _scale_pitch(base, deg):
    return base + 12 * (deg // 7) + _EM[deg % 7]


def _voice_index(midi, lo, n):
    while midi < lo:
        midi += 12
    while midi >= lo + n:
        midi -= 12
    return int(midi - lo)


def _voice_arrays(events, T, lo, n):
    st = np.zeros(T, np.int64)
    pi = np.full(T, -1, np.int64)
    ev = sorted((int(s), int(l), int(p)) for s, l, p in events if 0 <= s < T and l > 0)
    for i, (s, l, p) in enumerate(ev):
        e = min(T, s + l)
        if i + 1 < len(ev):
            e = min(e, ev[i + 1][0])
        if e <= s:
            continue
        st[s] = 1
        pi[s] = _voice_index(p, lo, n)
        if e > s + 1:
            st[s + 1:e] = 2
            pi[s + 1:e] = pi[s]
    return st, pi


VOICE_MOTIFS = {
    "dnb": {
        "bass": 28, "lead": 64,
        "bass_m": [
            [(0,2,0),(2,2,0),(6,1,0),(8,2,7),(10,1,7),(12,2,4),(14,2,4),
             (16,2,0),(18,2,0),(22,1,0),(24,3,7),(28,2,4),(30,2,4)],
            [(0,3,0),(3,1,0),(6,2,4),(8,2,0),(10,2,7),(12,2,0),(14,2,4),
             (16,2,0),(18,1,4),(20,2,7),(22,2,4),(24,2,0),(26,2,0),(28,2,7),(30,2,0)],
            [(0,2,0),(2,2,4),(4,2,0),(8,2,7),(10,2,4),(12,2,0),
             (16,2,0),(18,2,4),(20,2,7),(22,2,4),(24,2,0),(26,2,4),(28,2,7),(30,2,0)],
        ],
        "lead_m": [
            [(0,2,7),(4,2,9),(8,1,11),(12,4,7),(20,2,10),(24,2,12),(28,4,9)],
            [(0,4,7),(6,2,9),(8,2,11),(16,2,9),(20,1,7),(22,2,9),(24,4,11)],
            [(2,2,7),(6,2,9),(8,4,11),(16,2,7),(20,2,9),(24,2,11),(28,4,7)],
        ],
    },
    "trap": {
        "bass": 28, "lead": 64,
        "bass_m": [
            [(0,14,0),(14,2,4),(16,12,0),(28,4,4)],
            [(0,12,0),(12,4,7),(16,10,0),(26,4,4),(30,2,0)],
            [(0,16,0),(16,12,7),(28,2,0),(30,2,4)],
            [(0,10,0),(10,2,4),(12,4,0),(16,10,0),(26,2,7),(28,4,0)],
        ],
        "lead_m": [
            [(0,2,7),(4,1,9),(6,2,7),(12,2,11),(16,2,9),(20,2,7),(24,4,11),(30,2,14)],
            [(0,2,7),(2,1,9),(4,2,11),(10,2,9),(16,4,9),(22,2,11),(24,2,9),(28,4,7)],
        ],
    },
    "baile": {
        "bass": 40, "lead": 64,
        "bass_m": [
            [(0,2,0),(3,1,4),(6,2,0),(8,1,7),(10,1,0),(12,2,4),(14,1,0),
             (16,2,0),(19,1,4),(22,2,0),(24,1,7),(26,1,4),(28,2,0),(30,1,4)],
            [(0,1,0),(2,1,0),(4,2,4),(7,1,0),(8,1,7),(10,2,4),(12,1,0),(14,1,4),
             (16,1,0),(18,1,4),(20,2,7),(22,1,4),(24,2,0),(27,1,4),(28,1,7),(30,1,0)],
            [(0,2,0),(3,1,0),(6,1,0),(8,2,4),(10,2,7),(12,1,4),(14,2,0),
             (16,2,0),(19,1,0),(22,1,0),(24,2,4),(26,2,7),(28,2,0),(30,1,4)],
        ],
        "lead_m": [
            [(1,1,7),(3,1,9),(6,2,7),(10,1,11),(12,2,9),(17,1,7),(19,1,9),
             (22,2,11),(28,2,9),(30,1,7)],
            [(0,2,7),(4,1,9),(8,2,9),(12,1,7),(14,2,9),(18,1,11),(20,2,9),
             (24,2,9),(28,1,11),(30,2,14)],
            [(2,1,7),(4,1,9),(6,1,7),(10,2,11),(16,2,7),(18,1,9),(22,2,11),
             (28,2,11),(30,1,14)],
        ],
    },
}


RICH_LEAD_MOTIFS = {
    "dnb": [
        [(0,2,7),(2,1,8),(4,2,9),(8,1,10),(10,1,11),(12,2,12),(16,2,13),(20,2,11),(22,1,10),(24,4,8),(30,2,9)],
        [(0,3,10),(4,2,8),(6,2,9),(8,1,10),(10,1,11),(12,2,12),(16,2,13),(20,1,12),(22,2,11),(24,4,10),(30,2,7)],
        [(0,4,9),(4,2,8),(6,2,7),(8,2,11),(12,2,10),(16,2,9),(20,2,12),(22,1,11),(24,4,8),(30,2,7)],
        [(2,2,7),(4,1,9),(6,2,11),(10,2,13),(12,2,12),(16,2,10),(20,2,8),(22,1,7),(24,2,9),(28,4,10)],
        [(0,2,11),(2,1,12),(4,2,13),(8,2,12),(10,1,11),(12,4,9),(18,2,10),(20,2,8),(24,2,7),(28,4,9)],
    ],
    "trap": [
        [(0,2,7),(4,1,8),(6,2,7),(10,1,10),(12,2,9),(16,2,8),(20,1,7),(22,1,10),(24,4,12),(30,2,11)],
        [(0,2,9),(2,1,10),(4,2,11),(8,2,13),(12,1,12),(14,2,11),(16,4,10),(22,2,8),(24,2,7),(28,4,9)],
        [(0,4,7),(4,2,9),(8,1,10),(10,1,11),(12,2,12),(16,2,13),(20,2,12),(22,1,10),(24,2,9),(28,4,8)],
        [(2,2,8),(4,1,9),(6,2,10),(10,2,11),(12,2,12),(16,4,13),(22,1,12),(24,2,10),(28,2,8),(30,2,7)],
        [(0,2,11),(2,2,12),(6,1,13),(8,2,12),(12,2,10),(16,2,8),(20,2,7),(22,1,9),(24,4,11),(30,4,8)],
    ],
    "baile": [
        [(0,1,7),(2,1,9),(4,2,11),(8,1,12),(10,1,11),(13,1,9),(16,2,8),(20,1,10),(22,2,9),(26,1,11),(28,2,13),(30,1,12)],
        [(1,1,8),(3,1,10),(6,2,9),(10,1,10),(12,2,11),(17,1,9),(19,1,8),(22,2,7),(28,2,10),(30,1,11)],
        [(0,2,9),(4,1,11),(8,2,12),(10,1,11),(12,1,10),(16,2,8),(20,1,7),(22,1,9),(24,2,11),(28,2,12),(30,1,13)],
        [(2,1,7),(4,2,9),(7,1,10),(10,2,11),(12,1,8),(14,1,9),(16,2,10),(19,2,12),(22,1,13),(24,2,11),(28,2,9),(30,1,7)],
        [(0,1,11),(4,1,10),(6,2,8),(10,1,9),(12,1,10),(16,1,11),(18,1,12),(20,2,13),(24,2,10),(28,2,8),(30,1,7)],
    ],
}


def generate_voices(style, seed=0, bars=8, sub=None, rich=False):
    """Synthetic monophonic bass/lead targets on the 16th grid (T=bars*16), E natural minor.

    Returns dict with bass_state/bass_pitch (36 values, MIDI 24..59) and
    lead_state/lead_pitch (48 values, MIDI 48..95); states are 0 rest, 1 onset, 2 hold.
    The same style/seed as generate() is meant to be paired with those drums.  With rich=True
    the lead motif pool uses RICH_LEAD_MOTIFS (more scale degrees and contours; bass unchanged).
    """
    if style not in VOICE_MOTIFS:
        raise KeyError(f"unknown style {style!r}")
    rng = _rng_for(style + ":voices", seed)
    T = bars * 16
    cfg = VOICE_MOTIFS[style]
    out = {}
    for which, n in (("bass", 36), ("lead", 48)):
        pool = RICH_LEAD_MOTIFS[style] if (rich and which == "lead") else cfg[which + "_m"]
        base = cfg[which]
        lo = 24 if which == "bass" else 48
        events = []
        blocks = (T + 31) // 32
        cur = int(rng.integers(0, len(pool)))
        nxt = int(rng.integers(0, len(pool)))
        for bi in range(blocks):
            if bi > 0 and (bi % 2 == 0 or rng.random() < 0.25):
                cur, nxt = nxt, int(rng.integers(0, len(pool)))
            motif = pool[cur if bi % 2 == 0 else nxt]
            t0 = bi * 32
            for s, l, deg in motif:
                d = deg
                if rng.random() < 0.06:
                    d = max(0, d + int(rng.choice([-1, 1])))
                events.append((t0 + s, l, _scale_pitch(base, d)))
        st, pi = _voice_arrays(events, T, lo, n)
        out[which + "_state"] = st
        out[which + "_pitch"] = pi
    out["style"] = style
    out["bars"] = bars
    return out


# -- public generation -----------------------------------------------------------------------------
def generate(style, seed=0, bars=8, yore=None, sub=None):
    """One synthetic phrase (bars * 16 sixteenths).  Returns dict:

    style, substyle, bpm, bars, yore, lanes,
    events: [(tick96, lane, vel, dur_ticks)] sorted,
    grid: uint8 (bars*16, 8, 6) hit mask (cell16, lane, slot6),
    vel: uint8 same shape (0 when no hit).
    Baile yore defaults to 2 ticks (1/12 beat); dnb/trap to 0.
    """
    if style not in STYLES:
        raise KeyError(f"unknown style {style!r}; choose one of {', '.join(STYLES)}")
    rng = _rng_for(style, seed)
    if style == "dnb":
        sub = _weighted(rng, ["amen", "liquid", "jungle"], [0.5, 0.25, 0.25])
        ev = gen_dnb(rng, bars, sub)
        bpm = float(rng.integers(168, 179))
    elif style == "trap":
        sub = "trap" if sub is None else sub
        if sub not in ("trap", "drill", "jerk"):
            raise KeyError(f"trap substyle {sub!r}")
        ev = gen_trap(rng, bars, sub)
        bpm = {"trap": 150, "drill": 142, "jerk": 146}[sub] + float(rng.integers(-5, 6))
    elif style == "baile":
        sub = _weighted(rng, ["classic", "tchu", "montagem"], [0.4, 0.4, 0.2])
        ev = gen_baile(rng, bars, sub)
        bpm = 132 + float(rng.integers(-7, 15))
    else:
        raise KeyError(style)
    if yore is None:
        yore = 2 if style == "baile" else 0
    ev = _apply_yore(ev, int(yore), bars * 96)
    # de-duplicate exact same tick/lane (keep louder / first)
    best = {}
    for tick, lane, vel, dur in ev:
        if 0 <= tick < bars * 96:
            k = (tick, lane)
            if k not in best or vel > best[k][0]:
                best[k] = (vel, dur)
    grid = np.zeros((bars * 16, len(LANES), 6), np.uint8)
    vel_grid = np.zeros((bars * 16, len(LANES), 6), np.uint8)
    out = []
    for (tick, lane), (vel, dur) in sorted(best.items()):
        cell, slot = divmod(tick, 6)
        li = LANES.index(lane)
        grid[cell, li, slot] = 1
        vel_grid[cell, li, slot] = vel
        out.append((tick, lane, int(vel), float(dur)))
    return {"style": style, "substyle": sub, "bpm": bpm, "bars": bars, "yore": int(yore),
            "events": out, "grid": grid, "vel": vel_grid}


# -- simple MIDI writer for listening --------------------------------------------------------------
def write_midi_drums(res, path, ppq=480):
    bpm = res["bpm"]
    data = bytearray(b"\x00\xff\x51\x03" + int(60e6 / bpm).to_bytes(3, "big"))
    ticks = []
    for tick, lane, vel, dur in res["events"]:
        key = KEYS[lane]
        on = tick  # in 1/96 bar units; 1 bar = 4 beats = 4*ppq
        t_on = round(on * 4 * ppq / 96)
        t_off = t_on + max(12, round(dur * 4 * ppq / 96))
        ticks.append((t_on, 1, bytes([0x99, key, vel])))
        ticks.append((t_off, 0, bytes([0x89, key, 0])))
    ticks.sort(key=lambda x: (x[0], x[1]))
    last = 0
    for tick, _o, msg in ticks:
        d = tick - last
        vlq = [d & 0x7F]
        d >>= 7
        while d:
            vlq.append(0x80 | (d & 0x7F))
            d >>= 7
        data += bytes(reversed(vlq)) + msg
        last = tick
    data += b"\x00\xff\x2f\x00"
    with open(path, "wb") as f:
        f.write(b"MThd" + (6).to_bytes(4, "big") + (0).to_bytes(2, "big") + (1).to_bytes(2, "big")
                + ppq.to_bytes(2, "big"))
        f.write(b"MTrk" + len(data).to_bytes(4, "big") + data)


def main():
    ap = argparse.ArgumentParser(description="synthetic genre drum phrase on the 96-tick bar grid")
    ap.add_argument("--style", required=True, choices=STYLES)
    ap.add_argument("--sub", choices=("amen", "liquid", "jungle", "trap", "drill", "jerk",
                                      "classic", "tchu", "montagem"),
                    help="substyle (default: chosen by the generator)")
    ap.add_argument("--seed", type=int, default=0)
    ap.add_argument("--bars", type=int, default=8)
    ap.add_argument("--yore", type=int, default=None,
                    help="ticks moved earlier for non-beat-head notes (default: 2 for baile, else 0)")
    ap.add_argument("--midi", default="synth.mid")
    a = ap.parse_args()
    r = generate(a.style, a.seed, a.bars, yore=a.yore, sub=a.sub)
    write_midi_drums(r, a.midi)
    print(f"wrote {a.midi}: {a.style}/{r['substyle']} {r['bpm']:.0f} BPM, {a.bars} bars, "
          f"{len(r['events'])} hits ({len(r['events']) / a.bars:.1f}/bar), yore {r['yore']} ticks")


if __name__ == "__main__":
    main()
