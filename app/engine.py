"""ホスト（runtime/fc85host.dll）の Python の口。fc85 を 2 台、実時間で回して音を出す。

    from engine import Engine
    e = Engine.start(audio=1)        # 1：ふつうに鳴らす、0：装置なし、3：書き出し（pull で取る）
    e.clock(120); e.midi(0, [0xBF, 7, 110])

関数はどのスレッドから呼んでもよい。中身と約束は host/fc85host.cpp。
"""
import ctypes as C
import json
import os
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
RUNTIME = os.path.join(ROOT, "runtime")
RATE, W, H = 48000, 320, 240
STOP, START, CONT, SYNC, TEMPO = range(5)


def rt(name):
    return os.path.join(RUNTIME, name)


CART = None     # 始めるときに決めた ROM の道（main.py の --cart・--wide）


def wide_path():
    """演奏のカートリッジ（同じ音源で、ROM に広い空きがある）：carts/perform で組んだものがあればそれ。"""
    own = os.path.join(ROOT, "carts", "perform", "build", "rom.bin")
    return own if os.path.isfile(own) else rt("perform.bin")


def cart_path():
    """差す ROM：決めてあればそれ。なければ対戦の ROM（carts/versus で組んだものか、runtime に入っているもの）。"""
    if CART:
        return CART
    own = os.path.join(ROOT, "carts", "versus", "build", "rom.bin")
    return own if os.path.isfile(own) else rt("versus.bin")


def read(path):
    with open(path, "rb") as f:
        return f.read()


class Engine:
    def __init__(self, dll):
        self.d = d = dll
        i, f, s, b = C.c_int, C.c_double, C.c_char_p, C.c_char_p
        P = C.c_void_p
        for name, res, args in (
                ("fh_start", i, [s, b, i, b, i, b, i, i, i, i, i, i]), ("fh_stop", None, []), ("fh_error", s, []),
                ("fh_version", s, []), ("fh_pull", i, [P, i]), ("fh_cart", None, [i, b, i]), ("fh_power", None, [i, i]),
                ("fh_powered", i, [i]), ("fh_pad", None, [i, i, i]), ("fh_midi", None, [i, b, i]),
                ("fh_midi_tick", None, [f, b, i]), ("fh_midi_clear", None, []), ("fh_ring", None, [i, i]),
                ("fh_clock", None, [i, f]), ("fh_clock_left", i, []), ("fh_bpm", f, []), ("fh_tick_now", f, []), ("fh_tick_heard", f, []),
                ("fh_time", f, []), ("fh_made", f, []), ("fh_wait_clock", i, [P, C.POINTER(f), i]),
                ("fh_bend", None, [i, s]), ("fh_bend_at", i, [i, f, s]), ("fh_bend_clear", None, [i, f]),
                ("fh_lane", i, [i, s, f, s, f, f, i]), ("fh_lane_on", None, [i, s, i]), ("fh_lanes_off", None, []),
                ("fh_lane_seats", i, [s]), ("fh_level", None, [i, i, f, f]), ("fh_limit", None, [i, f, f]),
                ("fh_volume", None, [f]), ("fh_screen", C.c_int64, [i, P]), ("fh_meters", i, [P]),
                ("fh_rec_start", None, []), ("fh_rec_stop", i, []), ("fh_rec_take", i, [P, i]),
                ("fh_stats", i, [P, i]), ("fh_stats_reset", None, []), ("fh_message", i, [P, i])):
            fn = getattr(d, name)
            fn.restype, fn.argtypes = res, args
        self.units = 0
        self._px = [C.create_string_buffer(W * H * 4) for _ in range(4)]
        self._m = (C.c_float * 64)()

    @classmethod
    def start(cls, audio=1, units=2, margin=16, extra=20, lead=20):
        missing = [n for n in ("fc85host.dll", "fc85emu.dll", "boot.bin", "char.bin") if not os.path.isfile(rt(n))]
        if missing:
            raise RuntimeError("runtime に " + "・".join(missing) + " がない（README の「はじめに」）")
        e = cls(C.CDLL(rt("fc85host.dll")))
        boot, chars = read(rt("boot.bin")), read(rt("char.bin"))
        rom = read(cart_path())
        if e.d.fh_start(rt("fc85emu.dll").encode(), boot, len(boot), chars, len(chars), rom, len(rom), units, audio,
                        margin, extra, lead) < 0:
            raise RuntimeError(e.d.fh_error().decode("utf-8", "replace"))
        e.units, e.audio = units, audio
        return e

    def stop(self):
        self.d.fh_stop()

    def pull(self, pairs):
        """書き出し（audio=3）：pairs 組の音を作らせて、L・R の s16 の byte で返す。"""
        buf = C.create_string_buffer(pairs * 4)
        self.d.fh_pull(buf, pairs)
        return buf.raw

    # -- 仮想機
    def cart(self, seat, data):
        self.d.fh_cart(seat, data, len(data))

    def power(self, seat, on):
        self.d.fh_power(seat, int(on))

    def powered(self, seat):
        return bool(self.d.fh_powered(seat))

    def pad(self, seat, a, b=0):
        self.d.fh_pad(seat, a, b)

    # -- MIDI とクロック
    def midi(self, seat, msg):
        msg = bytes(msg)
        self.d.fh_midi(seat, msg, len(msg))

    def midi_tick(self, tick, msg):
        msg = bytes(msg)
        self.d.fh_midi_tick(tick, msg, len(msg))

    def ring(self, on, channels=None):
        """最後の席の OUT から、channels（1〜16）の便りを輪の頭に戻す。"""
        mask = sum(1 << (c - 1) for c in channels) if channels else 0x7FFF
        self.d.fh_ring(int(on), mask)

    def clock(self, bpm):
        self.d.fh_clock(TEMPO, bpm)

    def clock_cmd(self, what):
        self.d.fh_clock(what, 0)

    def bpm(self):
        return self.d.fh_bpm()

    def tick_now(self):
        return self.d.fh_tick_now()

    def tick_heard(self):
        return self.d.fh_tick_heard()

    def time(self):
        """聞こえている所の時刻（秒。始めてからの音の長さ）。"""
        return self.d.fh_time()

    def made(self):
        """仮想機が作った所の時刻（秒）。舞台の時計はこれで進む。"""
        return self.d.fh_made()

    def wait_clock(self, timeout_ms):
        """次のクロックの便り (byte 列, F8 の番号) か None。"""
        b = (C.c_uint8 * 3)()
        t = C.c_double()
        n = self.d.fh_wait_clock(b, C.byref(t), timeout_ms)
        return (bytes(b[:n]), t.value) if n else None

    def clock_left(self):
        return self.d.fh_clock_left()

    # -- ベンド
    def bend(self, seat, cmd):
        self.d.fh_bend(seat, cmd.encode())

    def bend_at(self, seat, tick, cmd):
        return bool(self.d.fh_bend_at(seat, tick, cmd.encode()))

    def bend_clear(self, seat, tick=-1):
        self.d.fh_bend_clear(seat, tick)

    def lane(self, mask, name, prio, cmds, gate=0, tail=0, on=-1):
        return bool(self.d.fh_lane(mask, name.encode(), prio, cmds.encode(), gate, tail, on))

    def lane_on(self, mask, name, on):
        self.d.fh_lane_on(mask, name.encode(), int(on))

    def lanes_off(self):
        self.d.fh_lanes_off()

    def lane_seats(self, name):
        return self.d.fh_lane_seats(name.encode())

    # -- 音の大きさ
    def gain(self, seat, v, sec=0):
        self.d.fh_level(seat, 0, v, sec)

    def fader(self, seat, v, sec=0):
        self.d.fh_level(seat, 1, v, sec)

    def fade(self, seat, v, sec=0):
        self.d.fh_level(seat, 2, v, sec)

    def limit(self, seat, db, fb_db=0):
        self.d.fh_limit(seat, db, fb_db)

    def volume(self, v):
        self.d.fh_volume(v)

    # -- 画と計り
    def screen(self, seat):
        """(フレームの番号, R・G・B・A の byte)。まだなければ (-1, None)。"""
        n = self.d.fh_screen(seat, self._px[seat])
        return (n, self._px[seat].raw[:W * H * 4]) if n >= 0 else (-1, None)

    def meters(self):
        n = self.d.fh_meters(self._m)
        v = list(self._m[:n])
        k = 2 + 4 * self.units
        return {"main": v[:2], "seats": [v[2 + 4 * s:6 + 4 * s] for s in range(self.units)], "bands": v[k:]}

    def stats(self):
        b = C.create_string_buffer(1024)
        self.d.fh_stats(b, 1024)
        return json.loads(b.value.decode())

    def stats_reset(self):
        self.d.fh_stats_reset()

    def messages(self):
        out, b = [], C.create_string_buffer(2048)
        while len(out) < 50 and self.d.fh_message(b, 2048):
            out.append(b.value.decode("utf-8", "replace"))
        return out

    # -- 録音
    def rec_start(self):
        self.d.fh_rec_start()

    def rec_stop(self, path):
        n = self.d.fh_rec_stop()
        b = C.create_string_buffer(max(n, 1) * 4)
        n = self.d.fh_rec_take(b, n)
        write_wav(path, b.raw[:n * 4])
        return n / RATE


def write_wav(path, data):
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(data)
