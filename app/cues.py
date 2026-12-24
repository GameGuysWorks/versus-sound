"""上演の台本（show/cues.txt）を読む。

台本は本体の舞台（UZDoom）と同じもので、書き方も同じ（台本の頭の注）。ここでは音に関わる行だけを使い、画の行（カメラ、明かり、
VJ の卓など）は読み飛ばす。2 台だけの形なので、頭に duo を付けた行を読み、trio の行は読まない。
"""
import re

# 画だけの手順（音のプロジェクトでは何もしない）
VISUAL = set("""mix cam cut bank vj cycle walk stop place face control console fov switch save load host sound room
tint blackout pulse hit big viz osc comp audioin light flicker react glow door fade logo letterbox overlay say white
vjface vjview""".split())
# 外側の、画だけの行
VISUAL_TOP = set("""shot path bank cambeat vjchan vjlight vjturn face vj group onload ledname oscmap compmap switch""".split())
# 音と fc85 への手順：仮想機の時刻で 1 拍前に置く（画の手順は、聞こえている所が頭に来たときに行う）
PRE = set("""seq midi seat seats pat glitch fix restore ring view cart act bend audioin power choose lane snn handover
prog""".split())


def num(s, d=0.0):
    """文字の頭の数（ZScript の ToDouble と同じ読み方）。"""
    m = re.match(r"\s*[-+]?(\d+\.?\d*([eE][-+]?\d+)?|\.\d+([eE][-+]?\d+)?)", str(s))
    return float(m.group(0)) if m else d


def byte(s):
    try:
        v = int(s, 16) if s.lower().startswith("0x") else int(s)
    except ValueError:
        return None
    return v if 0 <= v <= 255 else None


def fmt(v):
    return f"{v:.0f}" if abs(v) >= 1000 else f"{v:g}"


class Wire:
    def __init__(self, name, line):
        self.name, self.line = name, line
        self.to, self.prio, self.gate, self.tail, self.cmds = "", 10.0, "", "", ""


class Dial(Wire):
    """つまみの線。kind は 0 命令、1 区切り、2 値だけ。"""

    def __init__(self, name, line):
        super().__init__(name, line)
        self.kind, self.body, self.zones, self.nums, self.log = 0, "", [], [], False
        self.raw, self.anchor, self.dirty, self.on, self.zone = 0.0, 0.0, False, False, 0

    def u(self):
        if self.anchor <= 0:
            return self.raw
        return min(1.0, max(0.0, (self.raw - self.anchor) / (1 - self.anchor))) if self.anchor < 0.98 else 0.0

    def value(self):
        n = self.nums
        if len(n) > 2:
            return n[min(int(self.u() * len(n)), len(n) - 1)]
        return lerp(n[0], n[1], self.u(), self.log) if len(n) == 2 else 0.0


def lerp(lo, hi, u, log=False):
    return lo * (hi / lo) ** u if log and lo > 0 and hi > 0 else lo + (hi - lo) * u


class Pat:
    """ベンドの型（bendpat）：拍と命令の並び。"""

    def __init__(self, name, length, bar):
        self.name, self.len, self.bar, self.ev = name, max(length, 0.25), bar, []


class Chapter:
    def __init__(self, name, bars, auto, title):
        self.name, self.bars, self.auto, self.title = name, bars, auto, title
        self.rows = []          # (小節, 間（0 は 1 回）, 終わり（-1 なし）, 手順, 1 拍前に置くか, 行)


class Flow:
    def __init__(self, name, title):
        self.name, self.title, self.quant, self.chapters = name, title, 8, []

    def find(self, w):
        for i, c in enumerate(self.chapters):
            if c.name.lower() == w.lower():
                return i
        return int(w) - 1 if w.isdigit() and 1 <= int(w) <= len(self.chapters) else -1


class Cues:
    def __init__(self, text):
        self.errors = []
        self.ctl = []                       # (種類 note・cc・knob, 番号, 動作)
        self.wires, self.dials = {}, {}
        self.glitch, self.pats = [], {}
        self.scenes, self.flows = {}, {}
        self.leds = []                      # {type, num, colors, mode, args}（卓 xl の行だけ）
        self.fixwindow, self.bar = 150.0, 96.0
        self._parse(text)

    def err(self, line, msg):
        self.errors.append((line, msg))

    def wire(self, n):
        return self.wires.get(n.lower())

    def dial(self, n):
        return self.dials.get(n.lower())

    def pat(self, n):
        return self.pats.get(n.lower())

    def _head(self, w, t):
        """先と prio=・gate=・tail= を読み、残りの語を返す。"""
        w.to, k = t[2].lower(), 3
        while k < len(t):
            m = re.match(r"(?i)(prio|gate|tail)=(.*)", t[k])
            if not m:
                break
            setattr(w, m[1].lower(), num(m[2]) if m[1].lower() == "prio" else m[2])
            k += 1
        return t[k:]

    def _parse(self, text):
        block = obj = None                  # 今の塊（shot・path は skip）
        for no, raw in enumerate(text.splitlines(), 1):
            s = raw.split("#", 1)[0].replace("\t", " ").strip()
            if not s:
                continue
            t = s.split()
            v = t[0].lower()
            if v in ("duo", "trio", "board") and len(t) > 1:      # board：FPGA の板で動かすときだけの行（本体の側）
                if v != "duo":
                    continue
                t = t[1:]
                s = " ".join(t)
                v = t[0].lower()
            if v == "end":
                block = obj = None
            elif block == "skip":
                pass
            elif block == "bendpat":
                self._pat_row(obj, no, v, t, s)
            elif block == "flow":
                self._flow_row(obj, no, v, t, s)
            elif block == "scene":
                obj.append((no, s))
            elif v in ("shot", "path"):
                block = "skip"
            elif v == "scene" and len(t) > 1:
                block, obj = "scene", []
                self.scenes[t[1].lower()] = obj
            elif v == "flow" and len(t) > 1:
                block, obj = "flow", Flow(t[1], " ".join(t[2:]))
                self.flows[t[1].lower()] = obj
            elif v == "bendpat" and len(t) > 2:
                block, obj = "bendpat", Pat(t[1], num(t[2]), len(t) > 3 and t[3].lower() == "bar")
                self.pats[t[1].lower()] = obj
            elif v in VISUAL_TOP:
                pass
            elif v in ("wire", "dial") and len(t) > 3:
                self._bend_row(v, no, t, s)
            elif v == "ctlchan":
                pass
            elif v == "ctl" and len(t) > 3:
                k = t[1].lower()
                if k in ("note", "cc", "knob"):
                    self.ctl.append((k, int(num(t[2])), " ".join(t[3:])))
                else:
                    self.err(no, "ctl の種類は note か cc か knob：" + s)
            elif v == "glitch" and len(t) > 2:
                lv = int(num(t[1]))
                if 1 <= lv <= 16:
                    self.glitch += [""] * (lv - len(self.glitch))
                    self.glitch[lv - 1] = " ".join(t[2:])
                else:
                    self.err(no, "崩れの段は 1〜16：" + s)
            elif v == "fixwindow" and len(t) > 1:
                self.fixwindow = num(t[1])
            elif v == "meter" and len(t) > 1:
                self.bar = num(t[1]) * 24
            elif v == "leddev":
                pass
            elif v == "led" and len(t) > 5 or v == "led" and len(t) == 5:
                if t[1].lower() == "xl":
                    self.leds.append({"type": t[2].lower(), "num": int(num(t[3])), "colors": t[4].lower().split("/"),
                                      "mode": t[5].lower() if len(t) > 5 else "fixed", "args": t[6:]})
            else:
                self.err(no, "読めない：" + s)
        if block:
            self.err(0, "end がない")
        self._check()

    def _bend_row(self, v, no, t, s):
        name = t[1]
        if self.wire(name) or self.dial(name):
            return self.err(no, "その名前はもうある：" + s)
        if v == "wire":
            w = Wire(name, no)
            rest = self._head(w, t)
            if not rest:
                return self.err(no, "wire 名前 pic|snd|side|席 [prio= gate= tail=] 命令 | …：" + s)
            w.cmds = " ".join(rest)
            self.wires[name.lower()] = w
            return
        d = Dial(name, no)
        if t[2].lower() == "num":
            d.kind = 2
            d.log = any(x.lower() == "log" for x in t[3:])
            d.nums = [num(x) for x in t[3:] if x.lower() != "log"]
            if len(d.nums) < 2:
                return self.err(no, "dial 名前 num 値 値…：" + s)
        else:
            rest = self._head(d, t)
            if not rest:
                return self.err(no, "dial 名前 先 [prio= gate= tail=] 命令の型 か pick 命令 ; …：" + s)
            if rest[0].lower() == "pick":
                d.kind = 1
                d.zones = [z.strip() for z in " ".join(rest[1:]).split(";")]
                if len(d.zones) < 2:
                    return self.err(no, "pick の区切り（;）は 2 つから：" + s)
            else:
                d.body = " ".join(rest)
        self.dials[name.lower()] = d

    def _pat_row(self, p, no, v, t, s):
        import math
        if v in ("ramp", "sine") and len(t) >= (7 if v == "ramp" else 8):
            b0, b1, n = num(t[1]), num(t[2]), max(2, int(num(t[3])))
            tail = 2 if v == "ramp" else 3
            head, z = " ".join(t[4:-tail]), [num(x) for x in t[-tail:]]
            for k in range(n):
                f = k / (n - 1)
                val = lerp(z[0], z[1], f, True) if v == "ramp" else z[0] + z[1] * math.sin(2 * math.pi * z[2] * f)
                p.ev.append((b0 + (b1 - b0) * f, f"{head} {fmt(val)}"))
        elif len(t) >= 2 and re.match(r"[.\d]", t[0]):
            p.ev.append((num(t[0]), " ".join(t[1:])))
        else:
            return self.err(no, "bendpat の中は 拍 命令…、ramp …、sine …：" + s)
        p.ev.sort(key=lambda e: e[0])

    def _flow_row(self, f, no, v, t, s):
        if v == "at":
            return                          # 時刻の流れ（見本）は、ここでは使わない
        if v == "quant":
            f.quant = max(1, int(num(t[1]))) if len(t) > 1 else 8
        elif v == "chapter" and len(t) > 2 and num(t[2]) > 0:
            auto = len(t) > 3 and t[3].lower() == "auto"
            f.chapters.append(Chapter(t[1], num(t[2]), auto, " ".join(t[4 if auto else 3:])))
        elif v in ("bar", "every") and len(t) > 2 and f.chapters:
            k, at, ev, until = 2, num(t[1]), 0.0, -1.0
            if v == "every":
                ev = at
                while k < len(t) and re.match(r"(?i)(from|until)=", t[k]):
                    a, b = t[k].split("=", 1)
                    if a.lower() == "from":
                        at = num(b)
                    else:
                        until = num(b)
                    k += 1
            if k >= len(t) or v == "every" and ev <= 0:
                return self.err(no, "bar 小節 手順… か every 間 [from=小節] [until=小節] 手順…：" + s)
            verb = t[k].lower()
            if verb == "wait":
                return self.err(no, "章の中で wait は使えない（小節で書く）：" + s)
            f.chapters[-1].rows.append((at, ev, until, " ".join(t[k:]), verb in PRE, no))
        else:
            self.err(no, "章の流れの中は quant・chapter・bar・every：" + s)

    def _check(self):
        for i, g in enumerate(self.glitch):
            for c in g.split("|"):
                w = c.split()
                if len(w) > 1 and w[0].lower() == "pat" and not self.pat(w[1]):
                    self.err(0, f"崩れの段 {i + 1} のベンドの型がない：{w[1]}")
        for kind, n, act in self.ctl:
            w = act.split()
            if len(w) > 1 and w[0].lower() == "hold" and not self.wire(w[1]):
                self.err(0, f"卓の hold の線（wire）がない：{w[1]}")
            if len(w) > 1 and w[0].lower() == "dial" and not self.dial(w[1]):
                self.err(0, f"卓の dial がない：{w[1]}")


def load(path):
    with open(path, encoding="utf-8") as f:
        return Cues(f.read())


if __name__ == "__main__":
    import os
    import sys
    p = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "show", "cues.txt")
    c = load(p)
    for ln, m in c.errors:
        print(f"{ln} 行：{m}")
    print(f"場面 {len(c.scenes)}、流れ {len(c.flows)}、線 {len(c.wires)}、つまみの線 {len(c.dials)}、ベンドの型 {len(c.pats)}、"
          f"卓の割り当て {len(c.ctl)}、LED {len(c.leds)}、誤り {len(c.errors)}")
    sys.exit(1 if c.errors else 0)
