"""卓：配置（show/layouts/ の JSON。書き方は layout.py）と、本物の MIDI コントローラ（なくてもよい。画面だけで全部できる）。

Board が今の配置を持ち、口に来た便りを役の便りに替えて舞台に渡す。画面の「配置を変える」の編集も、ここが受ける。
Desk が MIDI の装置を開け閉めし、来た便りを Board に渡し、LED を返す。装置と配置の選び方は config.json（この機械だけのもので、
git に入れない）が覚える。Windows の MIDI の装置は 1 つのアプリしか開けないので、DAW などで開いていると、ここでは開けない。
"""
import copy
import json
import os
import re
import sys
import threading

import layout as L
from engine import ROOT
from leds import xl_value

CONFIG = os.path.join(ROOT, "config.json")
FOLDER = os.path.join(ROOT, "show", "layouts")
BASE = "xl"                                 # 今の本番の配置
sys.path.insert(0, os.path.join(ROOT, "snn", "tools", "live"))
try:
    import winmm
except (ImportError, OSError):
    winmm = None


class Board:
    def __init__(self, stage):
        self.s, self.lock = stage, threading.RLock()
        try:
            with open(CONFIG, encoding="utf-8") as f:
                self.conf = json.load(f)
        except (OSError, ValueError):
            self.conf = {}
        self.gen = 0                        # 画面へ送り直す印
        self.adding = False                 # 触った口を足していく
        self.learning = None                # 次に来た便りを、この口の in にする
        self.dirty, self.stamp = False, 0
        self.name, self.d, self.p = "", {"controls": []}, L.Player({"controls": []})
        self._old_maps()
        if not self.use(self.conf.get("layout") or BASE):
            self.use(BASE)

    def save_conf(self):
        with open(CONFIG, "w", encoding="utf-8", newline="\n") as f:
            json.dump(self.conf, f, ensure_ascii=False, indent=1)

    def _old_maps(self):
        """前の版の「覚えさせる」（config.json の maps）を、配置のファイルに移す。"""
        for dev, m in self.conf.pop("maps", {}).items():
            cs = []
            for key, (to, n) in m.items():
                k, ch, num = key.split("/")
                cs.append({"in": f"{k} {num} ch {int(ch) + 1}", "kind": "pad" if to == "note" or 104 <= n <= 107 else "knob",
                           "at": [len(cs) % 8 + 1, len(cs) // 8 + 1], "do": f"{to} {n}"})
            if cs:
                self.d = {"title": f"{dev}（前の版で覚えたもの）", "device": dev, "controls": cs}
                self._write(self._free("learned"))
                self.conf["layout"] = self.name
                self.save_conf()

    # ---- ファイル
    @staticmethod
    def path(name):
        return os.path.join(FOLDER, name + ".json")

    def files(self):
        """[名前, 題, 装置]"""
        out = []
        for f in sorted(os.listdir(FOLDER), key=lambda f: (f != BASE + ".json", f)):
            if f.endswith(".json"):
                try:
                    d = L.load(os.path.join(FOLDER, f))
                    out.append([f[:-5], d.get("title") or f[:-5], d.get("device", "")])
                except (OSError, ValueError):
                    out.append([f[:-5], f[:-5] + "（読めない）", ""])
        return out

    @staticmethod
    def _free(stem):
        if not os.path.exists(Board.path(stem)):
            return stem
        k = 2
        while os.path.exists(Board.path(f"{stem}-{k}")):
            k += 1
        return f"{stem}-{k}"

    def _write(self, name):
        with open(self.path(name), "w", encoding="utf-8", newline="\n") as f:
            f.write(L.dump(self.d))
        self.name, self.dirty = name, False
        self.stamp = os.stat(self.path(name)).st_mtime_ns

    def use(self, name):
        with self.lock:
            try:
                self.stamp = os.stat(self.path(name)).st_mtime_ns
                d = L.load(self.path(name))
                bad = L.check(d, ())[0]
            except (OSError, ValueError, KeyError, TypeError, AttributeError) as x:
                bad = [str(x)]
            for x in bad:
                self.s.say(f"配置を読めない：show/layouts/{name}.json：{x}")
            if bad:
                return False
            self._set(d)
            self.name, self.dirty, self.adding, self.learning = name, False, False, None
            return True

    def watch(self):
        """今の配置のファイルが外（エディタやエージェント）で直されたら、読み直す。画面で直しかけなら触らない。"""
        try:
            t = os.stat(self.path(self.name)).st_mtime_ns
        except OSError:
            return
        if t != self.stamp and not self.dirty and self.use(self.name):
            self.s.say(f"配置を読み直した：{self.name}")

    def _set(self, d):
        for r in self.p.rows:               # 押したままの口は、離してから替える
            if r["on"] and r["do"] and not r["toggle"]:
                self.s.desk(*r["do"], r["lo"], "midi")
        self.d, self.p, self.gen = d, L.Player(d), self.gen + 1

    def fits(self, device):
        dev = self.d.get("device", "")
        return bool(dev) and dev.lower() in device.lower()

    # ---- 口の便り
    def play(self, i, v, src="web"):
        with self.lock:
            if not 0 <= i < len(self.p.rows):
                return
            r = self.p.out(i, v, self.s.desk_v.get(self.p.rows[i]["do"], 0), src == "web")
        if r:
            self.s.desk(*r, src)

    def got(self, kind, chan, n, v):
        """装置から来た便り。chan は 1〜16。"""
        with self.lock:
            if self.learning is not None:
                if kind == "cc" or v:
                    self._learn(kind, chan, n)
                return
            i = self.p.find(kind, n, chan)
            if self.adding:
                return self._touch(i, kind, chan, n, v)
        if i is not None:
            self.play(i, v, "midi")

    def _learn(self, kind, chan, n):
        i, self.learning = self.learning, None
        cs = self.d["controls"]
        if i >= len(cs):
            return
        k = self.p.find(kind, n, chan)
        if k is not None and k != i:        # ほかの口が使っていたら、入れ替える
            cs[k]["in"] = cs[i]["in"]
        cs[i]["in"] = f"{kind} {n} ch {chan}"
        self._edited()

    def _touch(self, i, kind, chan, n, v):
        """触った口を足す。CC は、初めはボタンと見て、途中の値が来たらつまみにする。"""
        cs = self.d["controls"]
        if i is None:
            if kind == "note" and not v:
                return
            row = max((c["at"][1] for c in cs), default=1)
            col = max((c["at"][0] for c in cs if c["at"][1] == row), default=0) + 1
            if col > 8:
                row, col = row + 1, 1
            cs.append({"in": f"{kind} {n} ch {chan}", "kind": "pad" if kind == "note" or v in (0, 127) else "knob", "at": [col, row], "do": ""})
            self._edited()
        elif kind == "cc" and cs[i]["kind"] == "pad" and v not in (0, 127) and not cs[i].get("do"):
            cs[i]["kind"] = "knob"
            self._edited()

    # ---- 画面からの編集
    def _edited(self):
        self.dirty = True
        self._set(self.d)

    def edit(self, m):
        op = m["op"]
        with self.lock:
            cs = self.d["controls"]
            if op == "use":
                if self.use(str(m["name"])):
                    self.conf["layout"] = self.name
                    self.save_conf()
            elif op == "revert":
                self.use(self.name or BASE)
            elif op == "swap":              # 2 つの口の役を入れ替える
                a, b = cs[int(m["a"])], cs[int(m["b"])]
                for k in ("do", "name", "range", "toggle"):
                    x, y = a.pop(k, None), b.pop(k, None)
                    if y is not None:
                        a[k] = y
                    if x is not None:
                        b[k] = x
                self._edited()
            elif op == "set":
                i = int(m["i"])
                keep, c = cs[i], dict(cs[i])
                for k, v in m["v"].items():
                    if k in L.KEYS and k != "in":
                        c.pop(k, None)
                        if v not in (None, "", False) or k == "do":
                            c[k] = v
                cs[i] = c
                bad = L.check(self.d, ())[0]
                if bad:
                    cs[i] = keep
                    self.s.say("その値にはできない：" + bad[0])
                else:
                    self._edited()
            elif op == "del":
                cs.pop(int(m["i"]))
                self._edited()
            elif op == "head":
                h = self.d.setdefault("columns", [])
                k = min(63, max(0, int(m["col"]) - 1))
                h += [""] * (k + 1 - len(h))
                h[k] = str(m["text"])[:24]
                self._edited()
            elif op == "title":
                self.d["title"] = str(m["text"])[:60]
                self._edited()
            elif op == "learn":
                self.learning = int(m["i"]) if m.get("on") else None
            elif op == "add":
                self.adding = bool(m["on"])
            elif op == "new":
                dev = re.sub(r"^\d+- ", "", str(m.get("device", "")))      # Windows が挿し直しで付ける番号は除く
                self.name, self.adding = "", True
                self.d = {"title": (dev or "新しい MIDI コン") + " の配置 [P]", "device": dev, "controls": []}
                self._edited()
            elif op == "save":
                self._save(bool(m.get("copy")))
            self.gen += 1

    def _save(self, copy_):
        self.adding, self.learning = False, None
        if self.name and not copy_ and not self.d.get("fixed"):
            self._write(self.name)
        else:
            stem = re.sub(r"-\d+$", "", self.name) or re.sub(r"[^a-z0-9]+", "-", self.d.get("device", "").lower()).strip("-")[:24] or "desk"
            self.d = copy.deepcopy(self.d)
            if self.d.pop("fixed", None):   # 本番の配置から作った案
                self.d["about"] = "xl からの案 [P]"
                if self.d["title"] == L.load(self.path(self.name)).get("title"):
                    self.d["title"] = "Launch Control XL の案 [P]"
            self._write(self._free(stem))
            self._set(self.d)
        self.conf["layout"] = self.name
        self.save_conf()
        self.s.say(f"配置を残した：show/layouts/{self.name}.json")

    def state(self):
        with self.lock:
            return {"t": "lay", "name": self.name, "d": copy.deepcopy(self.d), "files": self.files(), "dirty": self.dirty,
                    "adding": self.adding, "learn": self.learning, "warn": L.check(self.d, ())[1]}


class Desk:
    def __init__(self, stage, board):
        self.s, self.b = stage, board
        self.inp = self.out = None
        self.name, self.error = "", ""
        self.chans = {}                     # 口 → 最後に来たチャンネル（LED を同じチャンネルへ返す）
        self.last_chan = 15
        self.sent, self.sent_gen = {}, -1
        self.lists, self.list_at = [], -99.0
        want = self.b.conf.get("device", "")
        if want and any(want == n for n in self.devices()):
            self.open(want, False)

    def devices(self):
        t = self.s.now()
        if winmm and t - self.list_at > 3:
            self.lists, self.list_at = [n for _i, n in winmm.inputs()], t
        return self.lists

    def open(self, name, pick=True):
        """装置を開ける。pick なら、名前の合う配置に替える。"""
        self.close()
        self.name, self.error = name, ""
        self.b.conf["device"] = name
        self.b.save_conf()
        if not name:
            return
        try:
            self.inp = winmm.MidiIn(name, self._got)
        except OSError as x:
            self.error = str(x)
            self.s.say(f"MIDI の装置を開けない（ほかのアプリが使っている？）：{name}")
            return
        try:
            self.out = winmm.MidiOut(name)
        except OSError:
            self.out = None                 # 光らせられないだけ
        self.s.say(f"MIDI の装置を開いた：{name}")
        if pick and not self.b.dirty:
            fit = [f for f, _t, dev in self.b.files() if dev and dev.lower() in name.lower()]
            if fit and self.b.name not in fit:
                self.b.edit({"op": "use", "name": fit[0]})
            elif not fit:
                self.s.say("この MIDI コンに合う配置がない。「配置を変える」→「この MIDI コンの配置を作る」")

    def close(self):
        for x in (self.inp, self.out):
            if x:
                x.close()
        self.inp = self.out = None
        self.sent = {}

    def _got(self, msg, _ms):
        st, hi = msg[0], msg[0] & 0xF0
        if hi not in (0x80, 0x90, 0xB0) or len(msg) < 3:
            return
        kind, n, v = "cc" if hi == 0xB0 else "note", msg[1], 0 if hi == 0x80 else msg[2]
        self.chans[(kind, n)] = self.last_chan = st & 15
        self.b.got(kind, (st & 15) + 1, n, v)

    def lights(self, led):
        """役の光り方を、役を置いた口へ（変わったものだけ）。配置と違う装置へは送らない。"""
        li = self.b.d.get("lights")
        if not self.out or not li or not self.b.fits(self.name):
            return
        if self.sent_gen != self.b.gen:
            self.sent, self.sent_gen = {}, self.b.gen
        for r in list(self.b.p.rows):
            if not r["in"] or li != "xl" and not r["pad"]:
                continue
            kind, n, ch = r["in"]
            c, lv = led.get(r["do"], ("", 1 if r["do"] and li != "xl" else 0))
            v = xl_value(c, lv) if li == "xl" else li[lv]
            ch = ch - 1 if ch else self.last_chan if li == "xl" else self.chans.get((kind, n), 0)
            if self.sent.get((ch, kind, n)) != v:
                self.sent[(ch, kind, n)] = v
                self.out.send(bytes([(0x90 if kind == "note" else 0xB0) | ch, n, v]))

    def status(self):
        return {"list": self.devices(), "name": self.name if self.inp else "", "error": self.error}
