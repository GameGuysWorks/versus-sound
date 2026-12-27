"""卓の LED の光り方（本体の fc85_led.zs の Look を移したもの）。台本の led xl の行を読んで、口ごとに色と明るさを決める。

決まり：消えている＝押しても何も起きない、薄い＝待っている、明るい＝効いている・鳴っている、点滅＝今が押し時・次の頭を待っている。
"""
import math

XL = {("note", 41 + i): 24 + i for i in range(4)} | {("note", 57 + i): 28 + i for i in range(4)} \
    | {("note", 73 + i): 32 + i for i in range(4)} | {("note", 89 + i): 36 + i for i in range(4)}


class Leds:
    def __init__(self, stage):
        self.s, self.gen = stage, -1
        self.hits, self.flash, self.state, self.press, self.seen = {}, {}, {}, {}, {}

    def _setup(self):
        self.gen = self.s.cues_gen
        for e in self.s.cues.leds:
            k = (e["type"], e["num"])
            if k not in self.state:
                on = e["args"][-1:] == ["on"]
                self.state[k] = 1 if e["mode"] == "part" or e["mode"] == "toggle" and on else 0

    def blink(self):
        c = self.s.e.tick_heard()
        if c >= 0 and self.s.bpm() > 0:
            return (c / 24) % 1 < 0.5
        return (self.s.now() * 2) % 1 < 0.5

    def flashes(self, n):
        c = self.s.e.tick_heard()
        if c < 0 or self.s.bpm() <= 0:
            return self.blink()
        b = (c / self.s.cues.bar % 1) * self.s.cues.bar / 24
        return b < n and b % 1 < 0.4

    @staticmethod
    def level(v):
        return 1 if v < 10 else 2 if v < 70 else 3

    def look(self, e, k):
        """(明るさ 0〜3, 色の番号)。"""
        s, m, a, t = self.s, e["mode"], e["args"], self.s.now()
        v = s.desk_v.get(k, 0)
        if m == "value":
            return self.level(v), 0
        if m == "center":
            d = abs(v - 64)
            return 1 if d < 8 else 2 if d < 40 else 3, 0
        if m == "press":
            on = a and s.desk_v.get(("cc", int(a[0])), 0) >= 64      # press CC：そのつまみが上がっている間は中くらい
            return (3 if t - self.press.get(k, -9) < 0.3 else 2 if on else 1), 0
        if m == "toggle":
            return (3, 0) if self.state[k] else (3, 1) if len(e["colors"]) > 1 else (1, 0)
        if m == "glitch":
            return (3 if s.depth[int(a[0]) & 1] else 1), 0
        if m == "fix":
            if not s.depth[int(a[0]) & 1]:
                return 0, 0
            heard, bpm, bar = s.e.tick_heard(), s.bpm(), s.cues.bar
            if heard < 0 or bpm <= 0:
                return 3, 0
            ms = (heard - math.floor(heard / bar + 0.5) * bar) * 60000 / (bpm * 24)
            return (3 if abs(ms) <= s.cues.fixwindow else 1), 0
        if m == "restore":
            return (3 if any(s.depth) or any(s.pat_on) or any(d.on for d in s.cues.dials.values() if d.kind != 2) else 0), 0
        if m == "next":
            n = s.next_state()
            if n in (0, 4):
                return 0, 0
            if n == 3:
                return 3, 0
            if n == 2:
                return (3 if self.blink() else 0), 0
            return (3 if s.flow.chapters[s.chap].bars - s.chap_bar <= 8 and self.flashes(1) else 1), 0
        if m == "cancel":
            n = s.next_state()
            return (3 if n == 3 and not s.arm_auto else 1 if s.flow and s.chap >= 0 and n != 4 else 0), 0
        if m == "part":
            n = s.out.hits[int(a[0]) if a else 0]
            if n != self.hits.get(k):
                self.hits[k], self.flash[k] = n, t
            if not self.state[k]:
                return (3, 1) if len(e["colors"]) > 1 else (0, 0)
            return (3 if t - self.flash.get(k, -9) < 0.11 else 1), 0
        if m == "genre":
            tot = sum(s.genre_w.values())
            u = s.genre_w.get(e["num"], 0) / tot if tot > 0 else 0
            return (1 if u < 0.05 else 2 if u < 0.45 else 3), 0
        if m == "front":                     # 粒の区間（live.py の bloom）
            u = s.desk_v.get(("cc", int(a[0])), 0) / 127
            return (1 if u < 0.05 else 2 if u < 0.75 else 3), 0
        if m == "snn":
            return self.level(s.desk_v.get(("cc", int(a[0])), 0)), 0
        if m == "with":
            on = False
            for w in a:
                d = s.cues.dial(w)
                on = on or (d.u() > 0.01 if d else s.e.lane_seats(w) != 0)
            return (max(2, self.level(v)) if on else 1), 0
        if m == "pat":
            seats = (0, 1) if a[0] == "ring" else (int(a[0]) & 1,)
            return (3 if any((s.pat_on[x] or "").lower() == a[1].lower() for x in seats) else 1), 0
        if m == "hold":
            return (3 if a and s.e.lane_seats(a[0]) else 1), 0
        if m == "dial":
            d = s.cues.dial(a[0]) if a else None
            u = d.u() if d else 0
            return (1 if u <= 0.01 or d.kind == 1 and d.zone == 0 else 2 if u < 0.5 else 3), 0
        if m == "target":
            return (1 if s.target == 0 else 3 if self.flashes(s.target) else 0), 0
        return 1, 0

    def pressed(self, kind, n):
        k = (kind, n)
        self.press[k] = self.s.now()
        if k in self.state:
            self.state[k] ^= 1

    def tick(self):
        """今の光り方：(種類, 番号) → (色の名前, 明るさ 0〜3)。"""
        if self.gen != self.s.cues_gen:
            self._setup()
        out = {}
        for e in self.s.cues.leds:
            k = (e["type"], e["num"])
            v = self.s.desk_v.get(k, 0)
            if e["type"] == "note" and v > 0 and self.seen.get(k, 0) == 0:
                self.pressed(*k)
            self.seen[k] = v
            lv, c = self.look(e, k)
            out[k] = (e["colors"][min(c, len(e["colors"]) - 1)], lv)
        return out


def xl_value(color, lv):
    """Launch Control XL の色の値（赤と緑の明るさ）。"""
    if lv <= 0:
        return 12
    r = lv if color != "green" else 0
    g = lv if color in ("green", "amber", "yellow") else 0
    if color == "yellow":
        r = max(lv - 1, 1)
    return 16 * g + r + 12
