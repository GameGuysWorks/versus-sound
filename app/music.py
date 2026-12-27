"""曲を作る側：SNN（snn/ の live.py をそのまま同じプロセスで動かす）か、曲の表（runtime/mix.seq）。

どちらも、ホストが 20 ms 先に知らせる MIDI のクロック（F8 の番号つき）で進み、音符を F8 の番号で席 0 の MIDI IN に置く
（engine.midi_tick）。だから、Python が少し遅れても音のタイミングは崩れない。
"""
import os
import sys
import threading

from engine import ROOT, rt

SNN = os.path.join(ROOT, "snn", "tools")
DESK = os.path.join(ROOT, "show", "desk-lcxl.json")
# 上演の始めの設定（本体の trials/uzdoom の既定と同じ）
START = dict(genre="trap", extra="botanica", overlay_mode="fused", grain=0.55, root="E", scale="minor", seed=20261227,
             style="nes", temp=1.0, groove="loop")     # loop：くり返して展開する型。前の鳴らし方は "draw"
START_KNOBS = {"snn": 1.0}                    # 太鼓と低音の、骨組みのほかを SNN が決める（本体の package.py の SNN_DEFAULT と同じ）


class Out:
    """音符の行き先：F8 の番号で席 0 へ。最後の音色とつまみを覚えておき、差し直した後に送り直す。"""

    name = "fc85"

    def __init__(self, engine):
        self.e, self.tick, self.muted = engine, 0.0, False
        self.keep, self.hits, self.count = {}, [0] * 17, 0
        self.log = []                        # テストと記録：(F8 の番号, byte 列)。None なら覚えない

    def send(self, msg):
        msg = bytes(msg)
        st = msg[0]
        hi = st & 0xF0
        if hi == 0xC0:
            self.keep[(st,)] = msg
        elif hi == 0xB0 and msg[1] < 120:
            self.keep[(st, msg[1])] = msg
        elif hi == 0xE0:
            self.keep[(st,)] = msg
        elif hi == 0x90 and msg[2] > 0:
            self.hits[(st & 15) + 1] += 1
        self.count += 1
        if self.log is not None and len(self.log) < 200000:
            self.log.append((self.tick, msg))
        if not self.muted:
            self.e.midi_tick(self.tick, msg)

    def close(self):
        pass


class Stop(Exception):
    pass


class Snn:
    """live.py の Runner を別のスレッドで回す。"""

    kind = "snn"

    def __init__(self, engine, out, lockstep=False, start=None, knobs=None):
        sys.dont_write_bytecode = True
        for p in (SNN, os.path.join(SNN, "live")):
            if p not in sys.path:
                sys.path.insert(0, p)
        import live
        from model import genre as GR, snn_np as S
        self.live, self.e, self.out = live, engine, out
        GR.DEFAULT_VOICE = rt("model/synth_voice.npz")
        a = {**START, **(start or {})}
        model = S.load(rt("model/snn_np.npz"))
        head = GR.Head(rt("model/synth_head.npz"))
        self.kn = kn = live.Knobs(model, a["style"], a["temp"], a["root"], a["scale"], 120.0, genre=a["genre"], extra=a["extra"],
                                  grain=a["grain"], overlay_mode=a["overlay_mode"])
        for k, v in (START_KNOBS if knobs is None else knobs).items():
            kn.set(k, v)
        kn.changes.clear()
        self.player = live.Player(model, kn, a["seed"], genre=a["genre"], head=head, extra=a["extra"], groove=a["groove"])
        self.lockstep = lockstep
        self.go, self.idle = threading.Event(), threading.Event()
        self.quit, self.error = False, None
        outer = self

        class Ctl(live.Control):
            def apply(self, knobs, step, clock=None):
                super().apply(knobs, step, None)
                if clock is not None and not clock:
                    outer._clock(clock)

        self.ctl = Ctl(DESK, kn.ranges)
        self.run = live.Runner(self.player, kn, self.ctl, [out], None, quiet=True)
        for _part, msg in self.player.setup():
            out.send(msg)
        self.th = threading.Thread(target=self._main, daemon=True, name="snn")
        self.th.start()

    def _clock(self, clock):
        """クロックの便りを 1 つだけ取り、その F8 の番号を音符の行き先に覚えさせる。"""
        if self.quit:
            raise Stop
        ev = self.e.wait_clock(0 if self.lockstep else 5)
        if ev is None:
            if self.lockstep:                # 書き出し：作る側が次の区切りを作るまで待つ
                self.idle.set()
                self.go.wait()
                self.go.clear()
            return
        b, self.out.tick = ev
        clock.append((0xF2, b[1] | b[2] << 7) if b[0] == 0xF2 else b[0])

    def _main(self):
        try:
            self.run.run_external()
        except Stop:
            pass
        except Exception as x:               # noqa: BLE001  （曲だけが止まる。知らせに出す）
            import traceback
            traceback.print_exc()
            self.error = f"SNN が止まった：{type(x).__name__}: {x}"
        self.idle.set()

    def step(self):
        """書き出し：来ているクロックをみな片付けるまで待つ。"""
        if self.th.is_alive():
            self.idle.clear()
            self.go.set()
            self.idle.wait()

    def feed(self, msg):
        self.ctl.feed(msg)

    def close(self):
        self.quit = True
        self.go.set()
        self.th.join(2)

    def ccs(self):
        """つまみの今の値を、卓の CC の値（0〜127）で。画面のつまみの始めの位置に使う。"""
        kn, o = self.kn, {}
        for cc, name in self.ctl.cc.items():
            if name == "root":
                o[cc] = round((self.live.ROOTS.index(kn.root) + 0.5) * 128 / 12) if kn.root in self.live.ROOTS else 0
            elif name == "scale":
                n = len(self.live.SCALE_NAMES)
                o[cc] = round((self.live.SCALE_NAMES.index(kn.scale) + 0.5) * 128 / n)
            elif name == "roll_rate":
                o[cc] = round((kn.v[name] + 0.5) * 128 / 5)
            else:
                lo, hi = kn.ranges[name]
                o[cc] = min(127, max(0, round(64 + (max(kn.v[name], lo) - (lo + hi) / 2) / ((hi - lo) / 2) * 63)))
        return o

    def texts(self):
        """つまみの今の値の文字（番号 → 文字）。"""
        kn, o = self.kn, {}
        for cc, name in self.ctl.cc.items():
            if name in ("root", "scale"):
                o[cc] = str(getattr(kn, name))
            elif name == "roll_rate":
                o[cc] = self.live.ROLL_LABELS.get(int(kn.v[name]), "OFF")
            elif name in ("lead_prog", "bass_prog"):
                o[cc] = f"{int(kn.v[name])}" if kn.v[name] >= 0 else "おまかせ"
            else:
                o[cc] = f"{kn.v[name]:.2f}"
        return o


ALL_OFF = [bytes([0xB0 | ch, 123, 0]) for ch in (0, 1, 2, 3, 10, 11, 12, 13)]


class Table:
    """曲の表（carts/perform/mix.py が書く mix.seq）を流す。手順の seq cut・play・keep・stop で曲を替える。

    約束は本体の橋渡し（fc85_bridge.cpp の SeqPump）と同じ：cut は次の決まった小節の頭で切り、play は今の曲の終わりで替える。"""

    kind = "table"

    def __init__(self, engine, out, lockstep=False, path=None):
        self.e, self.out, self.lockstep = engine, out, lockstep
        self.lock = threading.RLock()
        self.songs = {}
        self.load(path or rt("mix.seq"))
        self.cur = self.next = None          # next は "" で止める、None で繰り返す
        self.base, self.pos, self.cut, self.cut_to, self.start = 0.0, 0, -1.0, None, -1.0
        self.tick, self.quit, self.error = -1, False, None
        self.go, self.idle = threading.Event(), threading.Event()
        self.th = threading.Thread(target=self._main, daemon=True, name="table")
        self.th.start()

    def load(self, path):
        cur = None
        with open(path, encoding="utf-8") as f:
            for ln in f:
                w = ln.split("#")[0].split()
                if not w:
                    continue
                if w[0] == "song":
                    cur = self.songs[w[1].lower()] = (float(w[2]) * 96, [])
                elif cur and w[0] != "end":
                    cur[1].append((float(w[0]), bytes(int(x, 16) for x in w[1:])))
        for _n, (_l, ev) in self.songs.items():
            ev.sort(key=lambda x: x[0])

    def _main(self):
        while not self.quit:
            ev = self.e.wait_clock(0 if self.lockstep else 5)
            if ev is None:
                if self.lockstep:
                    self.idle.set()
                    self.go.wait()
                    self.go.clear()
                continue
            with self.lock:
                self._clock(ev[0][0], ev[1])
        self.idle.set()

    step = Snn.step

    def close(self):
        self.quit = True
        self.go.set()
        self.th.join(2)

    def feed(self, msg):
        pass

    def ccs(self):
        return {}

    def texts(self):
        return {}

    def _off(self, tick):
        for m in ALL_OFF:
            self._put(tick, m)

    def _put(self, tick, m):
        self.out.tick = tick
        self.out.send(m)

    def _clock(self, st, tick):
        if st in (0xFA, 0xFC):
            if self.cur:
                if self.cut >= 0:
                    self.cur = self.cut_to
                self.cut, self.next = -1.0, None
                self._off(tick)
                self.start = 0.0 if st == 0xFA and self.cur else -1.0
                if st == 0xFC:
                    self.cur = None
            return
        if st != 0xF8:
            return
        self.tick = tick
        if not self.cur:
            return
        if self.start >= 0:
            if self.start < tick:
                self.start = -(-tick // 96) * 96.0
            if tick < self.start:
                return
            self.base, self.pos, self.start = self.start, 0, -1.0
        if 0 <= self.cut <= tick:
            self._off(self.cut)
            self.cur, self.base, self.pos, self.cut = self.cut_to, self.cut, 0, -1.0
            if not self.cur:
                return
        for _ in range(4):
            length, ev = self.songs[self.cur]
            while self.pos < len(ev) and self.base + ev[self.pos][0] < tick + 1:
                self._put(self.base + ev[self.pos][0], ev[self.pos][1])
                self.pos += 1
            if self.pos < len(ev) or self.base + length >= tick + 1:
                break
            self.base, self.pos = self.base + length, 0
            if self.next is not None:
                self.cur, self.next = self.next or None, None
                if not self.cur:
                    self._off(self.base)
                    break

    def _head(self, q):
        return -(-(self.tick + 1) // (96 * q)) * 96.0 * q

    def command(self, w):
        """手順 seq の語。戻り値は誤りの文か None。"""
        v = w[0].lower()
        with self.lock:
            if v == "stop":
                if len(w) > 1 and w[1].lower() == "now":
                    if self.cur and self.start < 0:
                        self.cut, self.cut_to = self._head(1), None
                    else:
                        self.cur, self.start = None, -1.0
                elif self.cur:
                    self.next = ""
                return None
            if v not in ("play", "cut", "keep") or len(w) < 2:
                return None if v in ("load", "seat") else "seq cut|play|keep 曲 [小節]、stop [now]"
            name = w[1].lower()
            if name not in self.songs:
                return f"曲 {w[1]} がない（{', '.join(self.songs)}）"
            q = int(w[2]) if len(w) > 2 else 4 if v == "play" else 1
            if v == "keep" and self.cur and (self.cut_to if self.cut >= 0 else self.cur) == name:
                self.next = None
            elif not self.cur or self.start >= 0:
                self.cur, self.next = name, None
                self.start = self.start if self.start >= 0 else max(self._head(q), 0.0)
            elif v == "play":
                self.next = name
            else:
                self.cut, self.cut_to = self._head(q), name
        return None


def have_snn():
    need = [rt("model/" + n) for n in ("snn_np.npz", "synth_head.npz", "synth_voice.npz")] + [os.path.join(SNN, "live", "live.py")]
    if not all(os.path.isfile(p) for p in need):
        return False
    try:
        import numpy  # noqa: F401
    except ImportError:
        return False
    return True


def make(engine, out, lockstep=False, want=None):
    """want：snn・table・None（SNN が使えれば SNN）。"""
    if want == "table" or want is None and not have_snn():
        return Table(engine, out, lockstep)
    return Snn(engine, out, lockstep)
