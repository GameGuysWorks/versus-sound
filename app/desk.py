"""本物の MIDI コントローラ（なくてもよい。画面だけで全部できる）。

Launch Control XL（mk2。factory template 8）は、つなぐだけで台本の割り当てのまま動き、LED も光る。ほかのコントローラは、画面の
「覚えさせる」で、画面の口を押してから本物のつまみを回すと覚える（config.json。この機械だけのもので、git に入れない）。
Windows の MIDI の装置は 1 つのアプリしか開けないので、DAW などで開いていると、ここでは開けない。
"""
import json
import os
import sys

from engine import ROOT
from leds import xl_value

CONFIG = os.path.join(ROOT, "config.json")
sys.path.insert(0, os.path.join(ROOT, "snn", "tools", "live"))
try:
    import winmm
except (ImportError, OSError):
    winmm = None


def is_xl(name):
    return "launch control xl" in name.lower()


class Desk:
    def __init__(self, stage):
        self.s = stage
        self.inp = self.out = None
        self.name, self.error = "", ""
        self.chan = 15                      # XL のテンプレートのチャンネル（来た便りから覚える）
        self.sent = {}
        self.learning = None                # None：していない、()：口を待つ、(種類, 番号)：便りを待つ
        self.lists, self.list_at = [], -99.0
        try:
            self.conf = json.load(open(CONFIG, encoding="utf-8"))
        except (OSError, ValueError):
            self.conf = {}
        self.conf.setdefault("maps", {})
        want = self.conf.get("device", "")
        if want and any(want == n for n in self.devices()):
            self.open(want)

    def devices(self):
        t = self.s.now()
        if winmm and t - self.list_at > 3:
            self.lists, self.list_at = [n for _i, n in winmm.inputs()], t
        return self.lists

    def _save(self):
        with open(CONFIG, "w", encoding="utf-8", newline="\n") as f:
            json.dump(self.conf, f, ensure_ascii=False, indent=1)

    def open(self, name):
        self.close()
        self.name, self.error = name, ""
        self.conf["device"] = name
        self._save()
        if not name:
            return
        try:
            self.inp = winmm.MidiIn(name, self._got)
            if is_xl(name):
                self.out = winmm.MidiOut(name)
        except OSError as x:
            self.error = str(x)
            self.s.say(f"MIDI の装置を開けない（ほかのアプリが使っている？）：{name}")
            return
        self.s.say(f"MIDI の装置を開いた：{name}")

    def close(self):
        for x in (self.inp, self.out):
            if x:
                x.close()
        self.inp = self.out = None
        self.sent = {}

    # ---- 便り
    def _got(self, msg, _ms):
        st, hi = msg[0], msg[0] & 0xF0
        if hi not in (0x80, 0x90, 0xB0) or len(msg) < 3:
            return
        kind, n, v = "cc" if hi == 0xB0 else "note", msg[1], 0 if hi == 0x80 else msg[2]
        key = f"{kind}/{st & 15}/{n}"
        m = self.conf["maps"].setdefault(self.name, {})
        if self.learning:
            if v == 0 and kind == "note":
                return
            m[key] = list(self.learning)
            self._save()
            self.s.say(f"覚えた：{key} → {self.learning[0]} {self.learning[1]}")
            self.learning = ()
            return
        if key in m:
            to, num = m[key]
            if to == "note" and kind == "cc":
                v = 127 if v >= 64 else 0   # つまみの CC で送るボタン
                if self.s.desk_v.get((to, num), 0) == v:
                    return
            self.s.desk(to, num, v, "midi")
        elif is_xl(self.name):
            self.chan = st & 15
            self.s.desk(kind, n, v, "midi")

    def learn(self, on):
        self.learning = () if on else None

    def want(self, kind, n):
        self.learning = ("note" if kind == "note" else "cc", n)

    def lights(self, led):
        """LED を本物の XL へ（変わったものだけ）。"""
        if not self.out:
            return
        for (kind, n), (c, lv) in led.items():
            v = xl_value(c, lv)
            if self.sent.get((self.chan, kind, n)) != v:
                self.sent[(self.chan, kind, n)] = v
                self.out.send(bytes([(0x90 if kind == "note" else 0xB0) | self.chan, n, v]))

    def status(self):
        ln = self.learning
        return {"list": self.devices(), "name": self.name if self.inp else "", "error": self.error,
                "learn": None if ln is None else list(ln)}
