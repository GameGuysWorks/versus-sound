"""Procedural development of the SNN/VoiceHead lead line (numpy-free, stdlib only).

The frozen VoiceHead repeats short chord-tone motifs for the lead.  This layer keeps the
generated lead rhythm and pitches as its source but develops them over 2-bar blocks:
  * a diatonic sequence offset (scale steps) per block, scaled by `var` (0 = raw);
  * echo fills on REST steps (dotted-8th delay, an octave-down second echo on some blocks)
    when `var >= 0.4`;
  * an octave-down block every 8 blocks when `var >= 0.6`;
  * a one-step upper-neighbour turn on held notes (returning the next step) on some blocks
    when `var >= 0.7`.

`step(t, state, pitch_abs, var)` takes the raw lead state (0 REST, 1 ONSET, 2 HOLD) and
absolute MIDI pitch (or None) for one 16th step and returns the transformed pair.  All pitches
are folded into the given scale/pitch pool (same MIDI range as the model's lead readout).
"""
REST, ONSET, HOLD = 0, 1, 2

# Diatonic offsets (scale steps) for 2-bar blocks (32 sixteenths each); one octave of
# E-minor chord tones cycles through G/Bm/C/Am etc. when added to the raw motif.
SEQ = (0, 2, 4, 2, 5, 3, 1, 0, -2, 0, 2, 4, 3, 5, 2, 0)


class LeadDeveloper:
    """Transform a streaming raw lead line; deterministic and stateful across steps."""

    def __init__(self, pitches=None, lo=64, hi=91):
        self.pitches = list(pitches) if pitches is not None else list(range(48, 96))
        if not self.pitches:
            raise ValueError("pitches must not be empty")
        self.lo, self.hi = int(lo), int(hi)
        self.octave = max(1, sum(1 for p in self.pitches if self.pitches[0] <= p < self.pitches[0] + 12))
        self.reset()

    def set_pitches(self, pitches):
        pitches = list(pitches)
        if not pitches:
            raise ValueError("pitches must not be empty")
        if pitches != self.pitches:
            self.pitches = pitches
            self.octave = max(1, sum(1 for p in pitches if pitches[0] <= p < pitches[0] + 12))
            self.reset()

    def reset(self):
        self.echo = {}      # step -> pitch (first echo)
        self.echo2 = {}     # step -> pitch (second, lower echo)
        self.ret = {}       # step -> base pitch after a neighbour turn
        self.last_var = 0.0

    def _degree(self, pitch):
        """Index of pitch in the pool (nearest lower member if the raw pitch is chromatic)."""
        p = int(pitch)
        if p in self.pitches:
            return self.pitches.index(p)
        lo = 0
        for i, q in enumerate(self.pitches):
            if q <= p:
                lo = i
            else:
                break
        return lo

    def shift(self, pitch, steps):
        """Move pitch by `steps` pool members, wrapping by octaves into the pool."""
        if not steps:
            q = int(pitch)
            while q > self.hi:
                q -= 12
            while q < self.lo:
                q += 12
            return q
        i = self._degree(pitch) + int(steps)
        n = len(self.pitches)
        octv = self.octave
        while i < 0:
            i += octv
        while i >= n:
            i -= octv
        q = self.pitches[i]
        while q > self.hi:
            q -= 12
        while q < self.lo:
            q += 12
        return q

    def step(self, t, state, pitch_abs, var=1.0):
        t = int(t)
        state = int(state)
        v = max(0.0, min(1.0, float(var)))
        if v <= 0.0:
            self.echo.clear()
            self.echo2.clear()
            self.ret.clear()
            self.last_var = 0.0
            return state, (int(pitch_abs) if pitch_abs is not None else None)
        if self.last_var <= 0.0:
            self.reset()
        self.last_var = v
        block = t // 32
        off = int(round(SEQ[block % len(SEQ)] * v))

        if state == REST:
            e1 = self.echo.pop(t, None)
            e2 = self.echo2.pop(t, None)
            self.ret.pop(t, None)
            p = e1 if e1 is not None else e2
            if p is not None:
                return ONSET, p
            return REST, None
        if pitch_abs is None:
            return REST, None

        q = self.shift(pitch_abs, off)
        if v >= 0.6 and block % 8 == 5:
            q = self.shift(q, -self.octave)
        if t in self.ret:
            return ONSET, self.ret.pop(t)
        if v >= 0.7 and block % 4 == 2 and state == HOLD and t % 4 == 3:
            self.ret[t + 1] = q
            return ONSET, self.shift(q, 1)
        if state == ONSET and v >= 0.4 and block % 4 in (1, 3):
            self.echo[t + 3] = q
            if block % 4 == 3 and v >= 0.8:
                self.echo2[t + 6] = self.shift(q, -self.octave) if (t // 6) % 2 == 0 else q
        return state, q
