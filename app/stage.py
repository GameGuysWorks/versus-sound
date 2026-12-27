"""舞台の、音に関わる動き：台本の場面と章の流れ、叩くベンド、崩す・直す、ベンドの型、卓の割り当て。

本体の ZScript（trials/uzdoom/mod/zscript の fc85_cues.zs・fc85_bends.zs・fc85_versus.zs）を Python に移したもの。名前と順番を
なるべくそろえてあるので、こちらで試して良かった事は本体にも移せる。違う所：
  - 時計は仮想機が作った音の長さ（engine.made）。止まれば舞台も待つ。書き出し（audio=3）でも同じに動く
  - 画の手順は何もしない（cues.VISUAL）
  - 画面のつまみは「全部戻す」で 0 に戻る（本物の卓のつまみは、本体と同じに、その位置を 0 とみなす）
"""
import math
import re
import threading
import time

import cues as C
import music
from engine import CONT, START, STOP, SYNC, cart_path, read

BEAT = 24
PAT_AHEAD = 48
VIEWS = "desk bars ring stripe scope grid type wire echo zoom road duel rally dive drive clash range tape roll".split()
VIEW_COUNT = 18
TARGETS = ["A と B", "A（太鼓・低音）", "B（旋律・和音）"]
SEATS = (0, 1)


class Stage:
    def __init__(self, engine, cues_path, source=None, lockstep=False, standby=True, auto=False):
        self.e, self.path, self.lockstep = engine, cues_path, lockstep
        self.standby, self.auto = standby, auto
        self.lock = threading.RLock()
        self.log = []                       # (通し番号, 秒, 文)
        self.log_n = 0
        self.desk_v = {}                    # 卓の今の値：("cc"|"note", 番号) → 0〜127
        self.on_desk = None                 # 卓の便りを記録する関数（録り）
        self.cues, self.cues_gen = None, 0
        self.made = set()                   # 決めた層の名前
        # ベンド
        self.target = 0
        self.last_touch = 0.0
        self.mask_snd, self.mask_side = 3, 2
        self.wires_dirty = False
        # 崩す・直す、型
        self.depth, self.hits, self.misses = [0, 0], 0, 0
        self.pat_on, self.pat_next = [None, None], [0.0, 0.0]
        self.long = []                      # (口, 時刻, 動作)
        self.cc_last = {}
        # 場面と流れ
        self.scene = self.scene_name = None
        self.pc, self.wait_until = 0, 0.0
        self.flow, self.chap, self.arm_to = None, -1, -1
        self.arm_bar, self.arm_auto = 0.0, False
        self.chap_bar = 0.0
        self.show = "free"
        self.eager = False                  # 待つ所に着く前に「始める」を押した：着いたら始める
        self.queue = []                     # 待たせた手順（atbar）
        self.turn, self.cho = {}, {}
        self.seed = 20261227
        self.glide = None                   # テンポ：(元, 先, 始め, 長さ)
        self.morph = {}                     # SNN のつまみ：cc → [元, 先, 始め, 長さ, 送った値]
        self.view_now = 0
        self.away = False
        # 曲の大きさ（16 チャンネル目の CC 7）
        self.mus = [1.0, 1.0, 0.0, 0.0]     # 元, 先, 始め, 長さ
        self.mus_gain, self.mus_off, self.mus_sent, self.mus_again = 1.2, True, -1, 0.0
        self.replay = []                    # (時刻, byte 列)
        self.genre_w = {}                   # LED：ジャンルの重み
        self.touch_src = {}                 # つまみの線 → web か midi
        self.pulses = []
        self.paused = 0                     # 黙らせる間、止めてあるクロックの速さ
        self.parts = {}                     # 手で変えた部の音色とつまみ：(ステータス, CC の番号か None) → 値
        self.out = music.Out(engine)
        if not lockstep:
            self.out.log = None
        self.src = None
        self.reload()
        self.set_source(source)
        self.start_scene("setup")

    # ---- 曲
    def set_source(self, want=None):
        with self.lock:
            if self.src:
                self.src.close()
            self.out.tick = 0.0
            self.src = music.make(self.e, self.out, self.lockstep, want)
            for cc, v in self.src.ccs().items():
                self.desk_v[("cc", cc)] = v
            self.genre_w = {cc: self.desk_v.get(("cc", cc), 0) / 127 for cc in (17, 33, 53)}
            self.say("曲：" + ("SNN（snn/）" if self.src.kind == "snn" else "曲の表（mix.seq）"))
            if self.e.bpm() > 0:
                self.e.clock_cmd(SYNC)

    def ext(self):
        return self.src.kind == "snn"

    # ---- 知らせ
    def say(self, s):
        self.log_n += 1
        self.log.append((self.log_n, round(self.now(), 2), s))
        del self.log[:-300]

    def now(self):
        return self.e.made()

    def bpm(self):
        return self.e.bpm()

    # ---- 台本
    def reload(self):
        """台本を読む（読み直す）。誤りがあっても、読めた分で動く。"""
        with self.lock:
            c = C.load(self.path)
            for ln, m in c.errors:
                self.say(f"台本 {ln} 行：{m}")
            old = self.cues
            for n in self.made:
                self.e.lane(3, n, 0, "", 0, 0, 0)
            self.made.clear()
            self.cues = c
            self.cues_gen += 1
            self.wires_dirty = True
            if old:                         # 流れの途中なら、同じ名前の章に移す
                for n, d in c.dials.items():
                    if n in old.dials:
                        o = old.dials[n]
                        d.raw, d.anchor, d.dirty = o.raw, o.anchor, True
                if self.flow:
                    f = c.flows.get(self.flow.name.lower())
                    k = f.find(self.flow.chapters[self.chap].name) if f and self.chap >= 0 else -1
                    if k >= 0:
                        rel = (self.chap_acc - self.chap_head) / c.bar
                        self.flow, self.chap = f, k
                        rows = f.chapters[k].rows
                        self.chap_done = [r[1] <= 0 and r[0] < rel for r in rows]
                        self.chap_next = [r[0] if r[1] <= 0 else r[0] + max(0, math.ceil((rel - r[0]) / r[1])) * r[1] for r in rows]
                        if self.arm_to >= len(f.chapters):
                            self.arm_to = -1
                    else:
                        self.flow, self.chap = None, -1
            self.say(f"台本を読んだ（場面 {len(c.scenes)}、線 {len(c.wires)}、つまみの線 {len(c.dials)}、ベンドの型 {len(c.pats)}、誤り {len(c.errors)}）")

    # ---- 叩くベンド（fc85_bends.zs）
    def mask_of(self, to):
        if to == "pic":
            return 3
        if to == "snd":
            return self.mask_snd
        if to == "side":
            return self.mask_side
        m = 0
        for p in to.split(","):
            m |= 1 << int(C.num(p))
        return m & 3

    def set_target(self, w):
        w = w.lower()
        self.target = {"all": 0, "aux": 1, "ring": 2}.get(w, (self.target + 1) % 3)
        self.mask_snd = (3, 1, 2)[self.target]
        self.mask_side = (2, 1, 2)[self.target]
        for d in self.cues.dials.values():
            if d.to in ("snd", "side"):
                d.dirty = True
        self.say("曲げる相手：" + TARGETS[self.target])

    def _num(self, w):
        if not w:
            return 0.0
        d = self.cues.dial(w)
        return d.value() if d else C.num(w)

    def expand(self, s, u):
        """命令の型の %(下,上[,log]) と $名前(下,上[,log]) を値にする。後ろの ~ は席ごとに 1 % ずつずらす。"""
        def one(m):
            v = u
            if m[1] != "%":
                d = self.cues.dial(m[1][1:])
                v = d.u() if d else 0.0
            w = m[2].split(",")
            val = C.lerp(C.num(w[0]), C.num(w[1]), v, len(w) > 2 and w[2].lower() == "log") if len(w) >= 2 else 0.0
            if not m[3]:
                return f"{val:.6g}"
            return "{" + "/".join(f"{val * k:.6g}" for k in (1, 0.99, 0.98, 1.01, 1.02)) + "}"
        return re.sub(r"(%|\$\w+)\(([^)]*)\)(~?)", one, s)

    def _define(self, w):
        if not self.e.lane(3, w.name, w.prio, self.expand(w.cmds, 1), self._num(w.gate), self._num(w.tail), -1):
            self.say(f"台本 {w.line} 行：wire の命令が読めない：{w.cmds}")
        self.made.add(w.name)

    def _send_dial(self, d):
        u, c = d.u(), ""
        if d.kind == 1:
            d.zone = min(int(u * len(d.zones)), len(d.zones) - 1)
            c = self.expand(d.zones[d.zone], u)
        elif u > 0.01:
            c = self.expand(d.body, u)
        if not c:
            if d.on:
                self.e.lane(3, d.name, d.prio, "", 0, 0, 0)
            d.on = False
            return
        m = self.mask_of(d.to)
        if not self.e.lane(m, d.name, d.prio, c, self._num(d.gate), self._num(d.tail), 1):
            self.say(f"台本 {d.line} 行：dial の命令が読めない：{c}")
        if 3 & ~m:
            self.e.lane(3 & ~m, d.name, d.prio, "", 0, 0, 0)
        self.made.add(d.name)
        d.on = True

    def turn_dial(self, name, u, src="step"):
        d = self.cues.dial(name)
        if not d:
            return self.say(f"つまみのベンドがない：{name}")
        d.raw = min(1.0, max(0.0, u))
        d.anchor = min(d.anchor, d.raw)
        self.touch_src[d.name] = src
        d.dirty = True
        if d.kind != 2:
            self.last_touch = self.now()

    def bends_off(self):
        self.e.lanes_off()
        self.pulses.clear()
        for d in self.cues.dials.values():
            if d.kind == 2:
                continue
            if self.touch_src.get(d.name) == "midi":
                d.anchor = d.raw
            else:
                d.raw = d.anchor = 0.0
                for k, n, act in self.cues.ctl:
                    if k == "knob" and act.lower().split()[:2] == ["dial", d.name.lower()]:
                        self.desk_v[("cc", n)] = 0
            d.dirty = True

    def hold(self, name, on):
        w = self.cues.wire(name)
        if not w:
            return self.say(f"線（wire）がない：{name}")
        self.last_touch = self.now()
        self.e.lane_on(self.mask_of(w.to) if on else 3, w.name, on)

    def pulse(self, name, beats):
        w = self.cues.wire(name)
        if not w:
            return self.say(f"線（wire）がない：{name}")
        m, now = self.mask_of(w.to), self.e.tick_now()
        if now >= 0 and self.bpm() > 0:
            t0 = math.ceil((now + 1) / 24) * 24
            for s in SEATS:
                if m >> s & 1:
                    self.e.bend_at(s, t0, f"lane {w.name} on")
                    self.e.bend_at(s, t0 + beats * 24, f"lane {w.name} off")
            return
        self.e.lane_on(m, w.name, True)
        self.pulses.append((self.now() + max(0.03, beats / 2), m, w.name))

    def _bends_tick(self):
        cu = self.cues
        for d in cu.dials.values():         # 値だけのつまみが動いたら、それを読む線とつまみも決め直す
            if d.kind == 2 and d.dirty:
                d.dirty = False
                self.wires_dirty = True
                n = d.name.lower()
                for o in cu.dials.values():
                    if n in (o.gate.lower(), o.tail.lower()) or f"${n}(" in o.body.lower():
                        o.dirty = o.dirty or o.on
        if self.wires_dirty:
            self.wires_dirty = False
            for w in cu.wires.values():
                self._define(w)
        for d in cu.dials.values():
            if d.kind != 2 and d.dirty:
                d.dirty = False
                self._send_dial(d)
        for p in [p for p in self.pulses if self.now() >= p[0]]:
            self.e.lane_on(p[1], p[2], False)
            self.pulses.remove(p)

    def idle_bars(self):
        return (self.now() - self.last_touch) * (self.bpm() or 120) * 24 / (60 * self.cues.bar)

    # ---- 崩す・直す、ベンドの型（fc85_versus.zs の FC85Play）
    def normal(self, seat):
        self.e.bend(seat, "mode normal")
        self.e.bend(seat, "factory")

    def stop_pattern(self, seat, tick=-1):
        self.pat_on[seat] = None
        self.e.bend_clear(seat, tick)

    def start_pattern(self, seat, name):
        self.stop_pattern(seat)
        if name.lower() in ("off", "stop"):
            return self.normal(seat)
        p = self.cues.pat(name)
        if not p:
            return self.say(f"ベンドの型がない：{name}")
        now = self.e.tick_now()
        if now < 0 or self.bpm() <= 0:
            return
        self.pat_on[seat], self.pat_next[seat] = p.name, self._pat_head(p, now)
        self.e.bend(seat, "clock sc 3579545")
        self.e.bend(seat, "mode bend")
        self._patterns()

    @staticmethod
    def _pat_head(p, now):
        unit = 96 if p.bar else 24
        return math.ceil(now / unit) * unit

    def _patterns(self):
        now = self.e.tick_now()
        if now < 0:
            return
        for s in SEATS:
            p = self.cues.pat(self.pat_on[s]) if self.pat_on[s] else None
            if not p:
                self.pat_on[s] = None
                continue
            n = p.len * 24
            if self.pat_next[s] < now - n or self.pat_next[s] > now + PAT_AHEAD + n:
                self.pat_next[s] = self._pat_head(p, now)
            for _ in range(8):
                if self.pat_next[s] >= now + PAT_AHEAD:
                    break
                for b, c in p.ev:
                    if b < p.len:
                        self.e.bend_at(s, self.pat_next[s] + b * 24, c)
                self.pat_next[s] += n

    def toggle_pattern(self, seat, name):
        on = (self.pat_on[seat] or "").lower() == name.lower()
        self.start_pattern(seat, "off" if on else name)

    def glitch(self, seat):
        g = self.cues.glitch
        if not g:
            return
        lv = self.depth[seat] = min(self.depth[seat] + 1, len(g))
        self.stop_pattern(seat)
        pat = ""
        for c in g[lv - 1].split("|"):
            c = c.strip()
            if c.lower().startswith("pat "):
                pat = c[4:].strip()
            elif c:
                self.e.bend(seat, c)
        self.e.bend(seat, "mode bend")
        if pat:
            self.start_pattern(seat, pat)
        self.say(f"崩す {'AB'[seat]} → 段 {lv}" + (f"（型 {pat}）" if pat else ""))

    def fix(self, seat):
        if self.depth[seat] == 0:
            return
        heard, bpm = self.e.tick_heard(), self.bpm()
        if heard < 0 or bpm <= 0:
            self.stop_pattern(seat)
            self.normal(seat)
            self.depth[seat] = 0
            return self.say(f"直す {'AB'[seat]}（クロックなし）")
        bar = self.cues.bar
        head = math.floor(heard / bar + 0.5) * bar
        ms = (heard - head) * 60000 / (bpm * 24)
        if abs(ms) <= self.cues.fixwindow:
            timed = self.e.tick_now() < head
            self.stop_pattern(seat, head if timed else -1)
            if timed and self.e.bend_at(seat, head, "mode normal"):
                self.e.bend_at(seat, head, "factory")
            else:
                self.normal(seat)
            self.depth[seat] = 0
            self.hits += 1
            self.say(f"直す {'AB'[seat]}、ずれ {ms:+.0f} ms → 直った")
        else:
            self.misses += 1
            self.say(f"直す {'AB'[seat]}、ずれ {ms:+.0f} ms → 外れ（小節の頭 ±{self.cues.fixwindow:.0f} ms で押す）")
            self.glitch(seat)

    def restore(self, seat=-1):
        for s in SEATS:
            if seat in (-1, s):
                self.depth[s] = 0
                self.stop_pattern(s)
                self.normal(s)

    # ---- 卓（FC85Play.Tick）
    def desk(self, kind, n, v, src="web"):
        """卓の便り：kind は note・cc、v は 0〜127（note の 0 は離した）。"""
        with self.lock:
            if self.on_desk:
                self.on_desk(kind, n, v)
            self.desk_v[(kind, n)] = v
            st = 0x9F if kind == "note" and v else 0x8F if kind == "note" else 0xBF
            if kind == "cc":
                self.morph.pop(n, None)
                if n in self.genre_w:
                    self.genre_w[n] = v / 127
            self.src.feed(bytes([st, n, v]))
            if kind == "note" and v:
                self._genre_note(n)
                for e in self.cues.leds:        # 粒の区間のボタン：流れが送る CC と同じ値を覚える
                    if e["mode"] == "front" and (e["type"], e["num"]) == (kind, n):
                        k = ("cc", int(e["args"][0]))
                        self.morph.pop(k[1], None)
                        self.desk_v[k] = 0 if self.desk_v.get(k, 0) >= 64 else 127
            key = (kind, n)
            if v == 0 or kind == "cc" and v < 64:
                self.long = [x for x in self.long if x[0] != key]
            if kind == "note" and v == 0:       # snncc：離したら、そのつまみの今の値に戻す（本体の SnnHoldEnd）
                for k, num, act in self.cues.ctl:
                    w = act.split()
                    if k == "note" and num == n and len(w) > 2 and w[0].lower() == "snncc":
                        self.steps(f"snn cc {w[1]} {self.cc_last.get(int(w[1]), 0)}")
            fire = kind == "note" and v > 0
            if kind == "cc":
                fire = v >= 64 and self.cc_last.get(n, 0) < 64
                self.cc_last[n] = v
            for k, num, act in self.cues.ctl:
                if num != n or (k == "note") != (kind == "note"):
                    continue
                w = act.split()
                if k == "knob":
                    if w[0].lower() == "dial" and len(w) > 1:
                        self.turn_dial(w[1], v / 127, src)
                    else:
                        self.act(act.replace("$v", str(v)).replace("$u", f"{v / 127:.3f}"))
                elif w[0].lower() == "hold" and len(w) > 1:
                    self.hold(w[1], v > 0 if kind == "note" else v >= 64)
                elif fire and w[0].lower() == "long" and len(w) > 2:
                    self.long.append((key, self.now() + C.num(w[1]), " ".join(w[2:])))
                elif fire:
                    self.act(act)

    def _genre_note(self, n):
        k = {121: 17, 122: 33, 123: 53}.get(n)
        if k:
            for cc in self.genre_w:
                self.genre_w[cc] = float(cc == k)
                self.desk_v[("cc", cc)] = 127 if cc == k else 0

    def act(self, a):
        w = a.split()
        v = w[0].lower() if w else ""
        seat = min(1, max(0, int(C.num(w[1])))) if len(w) > 1 else 0
        if v == "glitch":
            self.glitch(seat)
        elif v == "fix":
            self.fix(seat)
        elif v == "scene" and len(w) > 1:
            self.start_scene(w[1])
        elif v == "do":
            self.steps(" ".join(w[1:]))
        elif v == "snncc" and len(w) > 2:
            self.steps(f"snn cc {w[1]} {w[2]}")
        elif v not in ("big", "seat+", "hold"):
            self.say(f"卓の動作が読めない：{a}")

    # ---- 場面
    def start_scene(self, name):
        s = self.cues.scenes.get(name.lower())
        if s is None:
            return self.say(f"場面 {name} がない")
        self.scene, self.scene_name, self.pc, self.wait_until = s, name, 0, 0.0

    def _run_scene(self):
        for _ in range(1000):
            if not self.scene or self.now() < self.wait_until:
                return
            if self.pc >= len(self.scene):
                self.scene = None
                return
            no, s = self.scene[self.pc]
            self.pc += 1
            self.step(s, no)

    # ---- 章の流れ（DR-023）
    def _go_home(self, c):
        if not self.away or any(r[3].lower().startswith("scene duel") for r in c.rows):
            return False
        self.steps("handover home & seat 0 gain 1 1 & seat 1 gain 1 1 & seq stop now & seq seat 4 & midi 0xBF 90 127 & prog main"
                   " & ring on 5-8 & seat 4 replay 900")
        return True

    def flow_start(self, f, k):
        home = self._go_home(f.chapters[k])
        self.flow, self.chap, self.arm_to, self.arm_auto = f, -1, -1, False
        self.flow_t0 = self.now()
        self.chap_acc = self.chap_lead = 0.0
        self.chap_t = self.now()
        hh, bpm = self.e.tick_heard(), self.bpm()
        self.chap_bpm = bpm or 120
        self.chap_heard = hh >= 0 and bpm > 0
        self.chap_last = hh
        head = 0.0
        bar = self.cues.bar
        if self.chap_heard:
            self.chap_lead = max(self.e.tick_now() - hh, 0.0)
            head = math.ceil((hh + self.chap_lead + BEAT) / bar) * bar - hh
        if home:
            head += bar
        self.seed = 20261227
        self.cho.clear()
        self.show = "live"
        self._chap_start(k, head)

    def _chap_clock(self):
        t = self.now()
        dt, self.chap_t = t - self.chap_t, t
        hh, bpm, bar = self.e.tick_heard(), self.bpm(), self.cues.bar
        if hh >= 0 and bpm > 0:
            if not self.chap_heard or hh < self.chap_last - 1:
                frac = (self.chap_acc - self.chap_head) % bar
                self.chap_head += frac if frac < bar / 2 else frac - bar
                d = max(hh, 0.0)
            else:
                d = hh - self.chap_last
            self.chap_heard, self.chap_last, self.chap_bpm = True, hh, bpm
            self.chap_lead = max(self.e.tick_now() - hh, 0.0)
        else:
            d = self.chap_bpm * 24 / 60 * dt
            self.chap_heard, self.chap_lead = False, 0.0
        self.chap_acc += min(max(d, 0.0), bar)

    def _chap_start(self, k, head):
        c = self.flow.chapters[k]
        self.chap, self.chap_head, self.arm_to, self.arm_auto = k, head, -1, False
        self.chap_done = [False] * len(c.rows)
        self.chap_next = [r[0] for r in c.rows]
        if (c.auto or self.auto) and k + 1 < len(self.flow.chapters):
            self.arm_to, self.arm_bar, self.arm_auto = k + 1, c.bars, True
        self.say(f"章 {k + 1}/{len(self.flow.chapters)} {c.name} {c.title}（目安 {c.bars:g} 小節）")
        self._run_chapter()

    def _run_chapter(self):
        f, bar = self.flow, self.cues.bar
        self._chap_clock()
        if not 0 <= self.chap < len(f.chapters):
            return
        c, k0 = f.chapters[self.chap], self.chap
        heard = self.chap_acc - self.chap_head
        now = heard + self.chap_lead
        self.chap_bar = heard / bar
        if self.arm_to >= 0 and now >= self.arm_bar * bar - BEAT:
            return self._chap_start(self.arm_to, self.chap_head + self.arm_bar * bar)
        for i, (at, every, until, line, pre, no) in enumerate(c.rows):
            pos = now + BEAT if pre else heard
            for _ in range(4):
                if every <= 0:
                    if self.chap_done[i] or pos < at * bar:
                        break
                    self.chap_done[i] = True
                else:
                    nb = self.chap_next[i]
                    if until >= 0 and nb >= until or pos < nb * bar:
                        break
                    self.chap_next[i] = nb + every
                self.step(line, no)
                if self.flow is not f or self.chap != k0:
                    return
                if every <= 0:
                    break

    def next(self, to=-1):
        if not self.flow or self.chap < 0:
            return self.say("章の流れが動いていない")
        n = len(self.flow.chapters)
        to = self.chap + 1 if to < 0 else to
        if to >= n:
            return self.say("最後の章")
        self._chap_clock()
        bar = self.cues.bar
        q = self.flow.quant * bar
        now = self.chap_acc + self.chap_lead - self.chap_head
        self.arm_to, self.arm_bar, self.arm_auto = to, (math.floor((now + BEAT) / q) + 1) * q / bar, False
        self.say(f"次の章 {self.flow.chapters[to].name} は {self.arm_bar:g} 小節目から")

    def jump(self, chapter, flow="vs2"):
        """画面の章のボタン：その章の頭から始める。2 台の電源が切れていれば入れてから。"""
        with self.lock:
            f = self.cues.flows.get(flow)
            k = f.find(chapter) if f else -1
            if k < 0:
                return self.say(f"章がない：{chapter}")
            self.eager = False
            if self.show in ("standby", "over", "open") or not all(self.e.powered(s) for s in SEATS):
                self.show = "open"
                self.mute(False)
                self.scene_name, self.pc, self.wait_until = "jump", 0, 0.0
                self.scene = [(0, x) for x in (
                    "seat 0 cart main", "seat 1 cart main", "seat 0 gain 1", "seat 1 gain 1", "seat 0 fade 1 0", "seat 1 fade 1 0",
                    "wait 3", "seat 4 fade 1 0", "seat 4 replay", f"flow {flow} {chapter}")]
            else:
                self.scene = None
                self.flow_start(f, k)

    def sandbox(self):
        """画面の「試す」：流れを止め、2 台を動かして、曲の音源が鳴る状態で待つ（音色を選ぶ、線を試す）。"""
        with self.lock:
            self.flow, self.chap, self.arm_to = None, -1, -1
            self.show, self.away, self.eager = "free", False, False
            self.glide, self.queue = None, []
            self.morph.clear()
            self.mute(False)
            self.scene_name, self.pc, self.wait_until = "sandbox", 0, 0.0
            up = [] if all(self.e.powered(s) for s in SEATS) and self.now() > 4 else ["seat 0 cart main", "seat 1 cart main", "wait 3"]
            self.scene = [(0, x) for x in ["bends off", "restore all"] + up + [
                "seat 0 gain 1", "seat 1 gain 1", "seat 0 fade 1 0", "seat 1 fade 1 0", "midi 0xBF 118 0", "wait 1",
                "midi 0xBF 102 0 0xBF 103 2 0xBF 104 1", "seat 4 start", "seat 4 fade 1 0", "seat 4 gain 1.2", "seat 4 replay"]
                + ([] if self.bpm() > 0 else ["clock 120"])]

    def mute(self, on):
        """曲（SNN・曲の表）を黙らせる。章の流れの外（「試す」）では、クロックも止めて掛け合いの音もなくし、弾いた音だけにする。"""
        with self.lock:
            self.out.muted = on
            if on and not self.flow and self.bpm() > 0:
                self.paused, self.glide = self.glide[1] if self.glide else self.bpm(), None
                self.e.clock_cmd(STOP)
            elif not on and self.paused:
                self.e.clock(self.paused)
                self.paused = 0
            if on:
                self.e.d.fh_midi_clear()
                for m in music.ALL_OFF:
                    self.e.midi(0, m)

    def part(self, b):
        """画面の「音色・試し弾き」：部のチャンネルへ直に。音色とつまみは覚えておき、台本に書く形で見せる。"""
        hi = b[0] & 0xF0
        if hi not in (0x80, 0x90, 0xB0, 0xC0, 0xE0) or b[0] & 15 == 15 and hi != 0xB0:
            return
        with self.lock:
            if hi == 0xC0:
                b = b[:2]
                self.parts = {k: v for k, v in self.parts.items() if k[0] & 15 != b[0] & 15}   # 音色の CC は音色の値に戻る
                self.parts[(b[0], None)] = b[1]
                self.out.keep[(b[0],)] = bytes(b)
            elif hi == 0xB0 and b[1] < 120:
                self.parts[(b[0], b[1])] = b[2]
                self.out.keep[(b[0], b[1])] = bytes(b)
            self.e.midi(0, b)

    def part_log(self):
        return [f"midi 0x{st:02X} {v}" if cc is None else f"midi 0x{st:02X} {cc} {v}" for (st, cc), v in self.parts.items()]

    def go(self):
        """▶ の長押し：待っていれば始め、上演中は次の章へ、終わっていれば待つ所へ。"""
        if self.show == "standby":
            self.start_scene("opening")
        elif self.show == "over":
            self.start_scene("standby")
        elif self.show == "free" and not self.flow:
            self.eager = True
            if self.scene_name not in ("setup", "standby") or not self.scene:
                self.start_scene("standby")
        elif self.show != "open":
            self.next()

    def finish(self):
        if self.flow and 0 <= self.chap < len(self.flow.chapters) - 1:
            self.next(len(self.flow.chapters) - 1)

    def next_state(self):
        """次の章のボタンの LED：0 なし、1 章の中、2 押すのを待っている、3 決まって待っている、4 最後の章。"""
        if self.show in ("standby", "over"):
            return 2
        if not self.flow or self.chap < 0:
            return 0
        if self.arm_to >= 0:
            return 3
        if self.chap + 1 >= len(self.flow.chapters):
            return 4
        return 2 if self.chap_bar >= self.flow.chapters[self.chap].bars else 1

    # ---- 待たせる・選ぶ・なめらかに
    def at_bar(self, line):
        now = self.e.tick_now()
        if now < 0 or self.bpm() <= 0:
            return self.steps(line)
        head = line.split()[0]
        self.queue = [q for q in self.queue if q[1].split()[0] != head]
        self.queue.append((math.ceil((now + 1) / self.cues.bar) * self.cues.bar - BEAT + 1, line))

    def choose(self, key, idle, items):
        n = min(len(items), 30)
        if not n or idle >= 0 and self.idle_bars() < idle:
            return
        used, last = self.cho.get(key, (set(), -1))
        if len(used) >= n:
            used = {last} if n > 1 and last >= 0 else set()
        left = [i for i in range(n) if i not in used]
        self.seed = (self.seed * 1103515245 + 12345) & 0x7FFFFFFF
        i = left[(self.seed >> 12) % len(left)]
        self.cho[key] = (used | {i}, i)
        self.steps(items[i])

    def _glide_now(self):
        c = self.e.tick_heard()
        return c if c >= 0 and self.bpm() > 0 else self.now() * 48

    def clock_glide(self, bpm, bars):
        a = self.bpm()
        if a > 0 and bars > 0 and abs(a - bpm) > 0.05:
            self.glide = (a, bpm, self._glide_now(), bars * self.cues.bar)
        else:
            self.glide = None
            self.e.clock(bpm)

    def snn_morph(self, lst, bars):
        for kv in lst.split(","):
            if "=" in kv:
                cc, v = kv.split("=")
                cc = int(C.num(cc)) & 127
                a = self.genre_w[cc] * 127 if cc in self.genre_w else self.desk_v.get(("cc", cc), 0)
                self.morph[cc] = [a, min(127, max(0, C.num(v))), self._glide_now(), max(bars * self.cues.bar, 1), -1]

    def _glides(self):
        t = self._glide_now()
        if self.glide:
            a, b, t0, ln = self.glide
            u = (t - t0) / ln
            if u >= 1 or u < -0.5:
                self.glide, u = None, 1
            self.e.clock(a + (b - a) * min(1, max(0, u)))
        for cc, m in list(self.morph.items()):
            u = (t - m[2]) / m[3]
            u = 1 if u < -0.5 else min(1, max(0, u))
            v = int(m[0] + (m[1] - m[0]) * u + 0.5)
            if v != m[4]:
                m[4] = v
                self.src.feed(bytes([0xBF, cc, v]))
                self.desk_v[("cc", cc)] = v
                if cc in self.genre_w:
                    self.genre_w[cc] = v / 127
            if u >= 1:
                self.morph.pop(cc, None)

    # ---- 曲の大きさ（2 台だけの形。DR-042）
    def _music_level(self):
        a, b, t0, ln = self.mus
        return a + (b - a) * (min(1, max(0, (self.now() - t0) / ln)) if ln > 0 else 1)

    def music_fade(self, to, sec):
        self.mus = [self._music_level(), min(1, max(0, to)), self.now(), sec]

    def music_replay(self, ms):
        t = self.now() + ms / 1000
        if self.ext():
            self.replay = [(t + 0.002 * i, m) for i, m in enumerate(list(self.out.keep.values()))]
        self.mus_again = t + 0.03

    def _music_tick(self):
        t = self.now()
        if self.mus_again and t >= self.mus_again:
            self.mus_again, self.mus_sent = 0.0, -1
        while self.replay and self.replay[0][0] <= t:
            self.e.midi(0, self.replay.pop(0)[1])
        v = 0 if self.mus_off else min(127, max(0, int(110 * self._music_level() * self.mus_gain / 1.2 + 0.5)))
        if v != self.mus_sent:
            self.mus_sent = v
            self.e.midi(0, [0xBF, 7, v])

    # ---- 手順
    def do(self, line):
        """外から（画面の入力の欄など）：手順を & でつないだもの。"""
        with self.lock:
            self.steps(line)

    def steps(self, line):
        for s in line.split("&"):
            if s.strip():
                self.step(s.strip())

    def _seat(self, a):
        """手順 seat 席 命令…。席 4（曲）は、2 台だけの形の読み替えで、曲の大きさなどにする。"""
        s, v = a[0], a[1].lower()
        x = [C.num(y) for y in a[2:]]
        if s == "4":
            if v in ("start", "stop"):
                self.mus_off = v == "stop"
            elif v == "fade" and x:
                self.music_fade(x[0], x[1] if len(x) > 1 else 0)
            elif v == "gain" and x:
                self.mus_gain = max(x[0], 0.01)
            elif v == "replay":
                self.music_replay(x[0] if x else 0)
            return
        if s not in ("0", "1"):
            return
        i = int(s)
        sec = x[1] if len(x) > 1 else 0
        if v == "bend":
            self.e.bend(i, " ".join(a[2:]))
        elif v == "cart" and len(a) > 2:
            self.e.cart(i, b"" if a[2].lower() == "none" else read(cart_path()))
        elif v == "power" and len(a) > 2:
            self.e.power(i, a[2].lower() != "off")
        elif v == "pad" and x:
            self.e.pad(i, int(x[0]))
        elif v == "midi":
            b = [C.byte(y) for y in a[2:]]
            if None not in b:
                self.e.midi(i, b)
        elif v == "gain" and x:
            self.e.gain(i, x[0], sec)
        elif v == "fader" and x:
            self.e.fader(i, x[0], sec)
        elif v == "fade" and x:
            self.e.fade(i, x[0], sec)
        elif v == "limit":
            self.e.limit(i, x[0] if x else 0, x[1] if len(x) > 1 else 0)
        elif v not in ("start", "stop", "warm", "feed", "replay"):
            self.say(f"席の命令が読めない：{' '.join(a)}")

    def step(self, line, no=0):
        t = line.split()
        v, a = t[0].lower(), t[1:]
        n, a0 = len(a), a[0].lower() if len(t) > 1 else ""
        rest = " ".join(a)
        if v in ("duo", "trio", "board"):
            if v == "duo" and n:
                self.step(rest, no)
        elif v in C.VISUAL:
            pass
        elif v == "wait":
            self.wait_until = self.now() + (0.25 if a0 == "boot" else C.num(a0))
        elif v == "scene" and n:
            self.start_scene(a[0])
        elif v == "setupend" and n >= 2:
            self.start_scene(a[0] if self.standby else a[1])
        elif v == "show" and n:
            self.show = a0
            if a0 == "standby":
                self.away = False
        elif v == "flow" and n:
            if a0 == "stop":
                self.flow, self.chap, self.arm_to = None, -1, -1
            else:
                f = self.cues.flows.get(a0)
                k = f.find(a[1]) if f and n > 1 else 0
                if not f or not f.chapters or k < 0:
                    self.say(f"流れがない：{rest}")
                else:
                    self.flow_start(f, k)
        elif v == "next":
            if a0 == "cancel":
                if not self.arm_auto:
                    self.arm_to = -1
            else:
                self.next()
        elif v == "goto" and n:
            k = self.flow.find(a[0]) if self.flow else -1
            self.next(k) if k >= 0 else self.say(f"章がない：{a[0]}")
        elif v == "go":
            self.go()
        elif v == "start":
            if self.show in ("standby", "over"):
                self.go()
        elif v == "finish":
            self.finish()
        elif v == "ring" and n:
            m = re.match(r"(\d+)-(\d+)", a[1]) if n > 1 else None
            self.e.ring(a0 != "off", range(int(m[1]), int(m[2]) + 1) if m else None)
        elif v == "seat" and n >= 2:
            self._seat(a)
        elif v == "seats":
            pass                            # いつも 2 台
        elif v == "midi" and n:
            b = [C.byte(x) for x in a]
            if None in b:
                self.say(f"MIDI の byte が読めない：{rest}")
            else:
                self.e.midi(0, b)
        elif v == "clock" and n >= 2:
            self.clock_glide(C.num(a[0]), C.num(a[1]))
        elif v == "clock" and n:
            if a0 == "sync":
                self.e.clock_cmd(SYNC)
            else:
                self.glide = None
                if a0 in ("stop", "start", "cont"):
                    self.e.clock_cmd({"stop": STOP, "start": START, "cont": CONT}[a0])
                else:
                    self.e.clock(C.num(a0))
        elif v == "seq" and n:
            if not self.ext():
                err = self.src.command(a)
                if err:
                    self.say(err)
        elif v == "handover":
            if a0 == "home":
                for s in SEATS:
                    self.e.fade(s, 1, 0.5)
                self.music_fade(1, 0.5)
        elif v == "prog" and n:
            self.away = a0 == "duel"
            self.e.midi(0, [0xBF, 118, 127 if self.away else 0])
        elif v in ("pat", "pattoggle") and n >= 2:
            w = a[1].lower()
            for s in SEATS if a0 in ("4", "ring") else [min(1, int(C.num(a0)))]:
                if a0 == "4" and (w == "drift" and s == 0 or w == "stutter" and s == 1):
                    continue
                (self.start_pattern if v == "pat" else self.toggle_pattern)(s, w)
        elif v in ("glitch", "fix") and n:
            for s in SEATS if a0 == "4" else [min(1, int(C.num(a0)))]:
                (self.glitch if v == "glitch" else self.fix)(s)
        elif v == "restore":
            self.restore(-1 if a0 in ("", "all") else int(C.num(a0)))
        elif v == "dial" and n >= 2:
            self.turn_dial(a[0], C.num(a[1]))
        elif v == "bends":
            self.bends_off()
        elif v == "lane" and n >= 2:
            self.pulse(a[0], C.num(a[1]))
        elif v == "bend" and n:
            self.e.bend(0, rest)
        elif v == "target":
            self.set_target(a0 or "next")
        elif v == "atbar" and n:
            self.at_bar(rest)
        elif v in ("choose", "vchoose") and n >= 2:
            if v == "vchoose":
                return                      # 画の手順だけ
            idle = C.num(a[1][5:]) if a[1].lower().startswith("idle=") else -1
            self.choose(a[0], idle, [x.strip() for x in " ".join(a[2 if idle >= 0 else 1:]).split("|")])
        elif v == "turn" and n >= 3:
            items = [x.strip() for x in " ".join(a[2:]).split("|")]
            if a[1].lower() == "at":       # 流れが替えたので、次に押したらその番号（0 から）の次へ
                self.turn[a[0]] = max(int(C.num(a[2])), 0)
                return
            k = self.turn[a[0]] = (self.turn.get(a[0], 0) + (-1 if a[1].lower() == "prev" else 1)) % len(items)
            self.steps(items[k])
        elif v == "snn" and n >= 2:
            if a0 == "morph":
                self.snn_morph(a[1], C.num(a[2]) if n > 2 else 8)
            elif a0 == "note":
                k = int(C.num(a[1])) & 127
                self.src.feed(bytes([0x9F, k, 127]))
                self.src.feed(bytes([0x8F, k, 0]))
                self._genre_note(k)
            elif n >= 3:
                cc, x = int(C.num(a[1])) & 127, int(C.num(a[2])) & 127
                self.morph.pop(cc, None)     # 卓で回したのと同じに、動いている途中の morph を止める
                self.src.feed(bytes([0xBF, cc, x]))
                self.desk_v[("cc", cc)] = x
                if cc in self.genre_w:
                    self.genre_w[cc] = x / 127
        elif v == "view" and n:
            self.view(a[0], a[1] if n > 1 else "")
        elif v == "act" and n:
            self.act(rest)
        else:
            self.say((f"台本 {no} 行：" if no else "") + f"読めない手順：{line}")

    def view(self, w, seat=""):
        if w.lower() == "again":
            return self.e.midi(0, [0xBF, 109, self.view_now])
        idx = [VIEWS.index(x) if x in VIEWS else int(C.num(x)) for x in w.lower().split(",") if x not in ("next", "prev")]
        if w.lower() in ("next", "prev"):
            k = (self.view_now + (1 if w.lower() == "next" else -1)) % VIEW_COUNT
        else:
            k = idx[(idx.index(self.view_now) + 1) % len(idx)] if self.view_now in idx else idx[0]
        if seat:
            return self.e.midi(0, [0xBF, 114 + min(3, int(C.num(seat))), k])
        self.view_now = k
        self.e.midi(0, [0xBF, 109, k])

    # ---- 進める（10 ms ごとに）
    def tick(self):
        with self.lock:
            t = self.now()
            for x in [x for x in self.long if t >= x[1]]:
                self.long.remove(x)
                self.act(x[2])
            self._glides()
            if self.flow:
                self._run_chapter()
            self._music_tick()
            now = self.e.tick_now()
            for q in [q for q in self.queue if now < 0 or now >= q[0] or q[0] >= now + self.cues.bar * 2]:
                self.queue.remove(q)
                self.steps(q[1])
            self._run_scene()
            if self.eager and self.show == "standby" and not self.scene:
                self.eager = False
                self.go()
            self._bends_tick()
            self._patterns()
            for m in self.e.messages():
                self.say(m)
            if self.src.error:
                self.say(self.src.error)
                self.src.error = None

    def run(self, quit_event):
        while not quit_event.is_set():
            try:
                self.tick()
            except Exception as x:          # noqa: BLE001  （台本の 1 行の誤りで全体を止めない）
                import traceback
                traceback.print_exc()
                self.say(f"舞台の誤り：{type(x).__name__}: {x}")
                time.sleep(0.2)
            time.sleep(0.01)
