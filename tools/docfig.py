"""上演の流れの図（docs/img/*.svg）と、docs/show.md の章ごとの表を作る。

    py tools/docfig.py            図と表を書き直す
    py tools/docfig.py --check    今の台本と食い違っていないかだけを見る（tools/check.py が呼ぶ）

章の長さ・テンポ・ジャンル・崩れる所は台本（show/cues.txt）の flow vs2 から、卓の並びと役の名前は show/layouts/xl.json と
show/desk-names.json から読む。手で書くのは、下の AUTO（台本がすることの短い説明）と HAND（あなたの手）だけ。
小節は台本と同じく 0 から数えて書き、図と表には画面の数字（1 から）で出す。
"""
import html
import os
import sys

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "app"))
import cues as C  # noqa: E402
import layout  # noqa: E402

IMG = os.path.join(ROOT, "docs", "img")
DOC = os.path.join(ROOT, "docs", "show.md")

# 台本がすること：(小節, 図の字, 表の文)。小節は、その章の流れにある小節でないと誤りになる
AUTO = {
    "c1": [
        (0, "粒と和音だけ", "120 BPM。粒と和音だけで静かに始まる。広間は真っ暗"),
        (8, "4 つ打ち", "ゲームのリズム（4 つ打ち）が入り、広間が明るくなる"),
        (20, "速くなる", "4 小節で 120 → 150 BPM。23 からジャンルが替わり始める"),
        (24, "Trap", "Trap になる。画面いっぱいの打ち合いが始まる"),
        (48, "型が太く", "型の幅が真ん中へ。リードが太くなる"),
    ],
    "c2": [
        (0, "Trap", "150 BPM の Trap。厚くゆるやかに。部屋は青緑"),
        (40, "粒の区間", "リズムが退いて、粒と和音だけになる。2 台とも音程がゆっくり揺れる。画は「潜る」"),
        (56, "リズム戻る", "リズムが戻り、揺れが止まる"),
        (80, "太鼓が消える", "太鼓が消えて、低音・リード・粒だけになる。灯りも落ちている"),
        (96, "太鼓戻る", "太鼓と灯りが戻る"),
        (104, "密になる", "8 小節かけて、型が密になっていく"),
    ],
    "c3": [
        (0, "Baile", "130 BPM のヨレたバイレファンキ。部屋は夕焼けの色"),
        (31, "落ちる", "台本が 1 小節だけ 1 オクターブ落とす。広間は真っ暗"),
        (32, "走る道", "型の幅が広がる。画は「走る道」"),
        (56, "粒に溶ける", "リズムが退いて、粒に溶ける"),
        (60, "速くなる", "4 小節で 130 → 172 BPM。粒のまま速くなる"),
        (63, "入れ替え", "台本が 1 小節、音色の線を入れ替える。広間は真っ暗"),
        (64, "DnB", "DnB が入る。ここから 172 BPM"),
        (96, "太く", "型の幅がさらに広がる"),
        (112, "粒の区間", "粒だけになる"),
        (127, "落ちる", "台本が 1 オクターブ落とす。広間は真っ暗"),
        (128, "2 周目", "DnB の 2 周目。走る道が戻る"),
    ],
    "c4": [
        (0, "密な Trap", "150 BPM の密な Trap。赤い警報の光"),
        (8, "A 崩れる", "**A が崩れる**（太鼓・低音の側）"),
        (24, "B 崩れる", "**B が崩れる**（旋律・和音の側）"),
        (40, "A 崩れる", "**A が崩れる**。揺れ方も激しくなる"),
        (56, "粒の区間", "粒に崩れる。画面の字は化け続ける"),
        (64, "B 崩れる", "**B が崩れる**（粒の区間の途中）"),
        (72, "対決", "リズムが戻り、画は「対決」。その直前の 1 小節は真っ暗"),
        (80, "A・B 崩れる", "**2 台とも崩れる**。灯りが 2 小節消える"),
    ],
    "c5": [
        (0, "決闘", "150 BPM の Trap。2 台が旋律を投げ合う。広間は真っ暗で、2 人の卓だけが明るい"),
        (16, "A の呼びが乱れる", "A の呼びが 8 小節だけ乱れる（直すボタンでは戻らない。25 で戻る）"),
        (24, "太鼓・低音が退く", "太鼓と低音が退いて、投げ合う旋律と粒だけになる"),
        (40, "密に戻る", "太鼓と低音が密になって戻る。B の返しが外れやすくなる"),
        (64, "明るくなる", "B の返しがうまくなり、部屋が青く明るくなって、次の章へ上る"),
    ],
    "c6": [
        (0, "密な Trap", "150 BPM の密な Trap。色が 8 小節ごとに替わる"),
        (44, "速くなる", "4 小節で 150 → 172 BPM。47 から 2 小節は闇"),
        (47, "落ちる", "台本が 1 オクターブ落とす"),
        (48, "DnB", "DnB。画は「荒れ地」。いちばんの山"),
        (72, "粒の区間", "粒だけになる"),
        (80, "B 崩れる", "B が崩れる（89 で台本が戻す）"),
        (88, "DnB 戻る", "リズムが戻り、B も元に戻る"),
        (95, "刻む", "台本が 1 小節刻む。真っ暗"),
        (96, "総ざらい", "今までの画が 4 小節ずつ全部出る。拍で明るむ"),
    ],
    "c7": [
        (0, "遅くなる", "8 小節で 172 → 112 BPM。ゲームのリズムに戻る。画は成績"),
        (14, "リズムが退く", "リズムが順に退いて、粒と和音だけになっていく"),
        (16, "1 章の画", "1 章の打ち合いの画が、揺れながら戻る"),
        (24, "夜明けの青", "成績の画。27 で自動で 8 章へ"),
    ],
    "c8": [
        (0, "粒と和音だけ", "112 BPM。粒と和音だけ。画は広間の奥まで引いていく"),
        (4, "消えていく", "10 秒かけて音が消えていく"),
        (7.5, "起動音", "2 台のカートリッジが抜かれ、起動の画面と小さな起動音"),
        (10, "ロゴ", "今の部屋に引いた画に、ロゴが浮かぶ"),
        (16, "暗転", "真っ暗になって終わる"),
    ],
}

# あなたの手：(小節, 長さ, 使う口, 必ずか, 文)。「必ず」のほかは、機械に卓を操らせた通しの見本をもとにした案 [P]
NEXT = "**▶（次の章へ）を長押し**。▶ が小節の頭で光り始めたら、いつ押してもよい"
HAND = {
    "c1": [
        (0, 8, [], 0, "触らない。粒と和音だけの始まりを聞かせる"),
        (47, 1, ["note 59"], 0, "「片側」を 1 小節押して、49 の頭で離す"),
        (48, 0, ["cc 77"], 0, "太鼓の「飾り」を少し上げる（3 割 → 3 割半）"),
        (55, .5, ["note 90"], 0, "「刻む」を 2 拍押す"),
        (55.75, 0, ["note 89"], 0, "「粒の区間」を 1 回押す。2 小節でリズムが退く"),
        (63.25, 0, ["note 89"], 0, "「粒の区間」をもう 1 回押す。65 の頭でリズムが戻る。**押し忘れるとリズムが戻らない**"),
        (64, 8, ["cc 107"], 1, NEXT),
    ],
    "c2": [
        (0, 0, ["cc 80"], 0, "リードの「展開」を 3 割に。旋律が少しずつ変わる"),
        (16, 12, ["cc 34", "cc 18"], 0, "「揺れの速さ」を 1 割半に置く。「揺れ」を 8 小節かけて 3 割まで上げ、25 から 4 小節で 0 に戻す"),
        (56, 0, ["cc 77"], 0, "リズムが戻る所。「飾り」を 3 割に"),
        (64, 0, ["note 76"], 0, "「作り直す」を 1 回押す。ここから別の句になる"),
        (79, 1, ["note 92"], 0, "「太鼓の連打」を 1 小節押し、81 の頭で離す。太鼓が消える前の山になる"),
        (84, 4, ["cc 83", "cc 19"], 0, "「つなぎの刻み」を真ん中に置いて、「音色の線」を 3 割に。89 の頭で両方 0 に戻す"),
        (104, 0, ["cc 77", "cc 78"], 0, "密になる所。「飾り」とベースの「密度」を 4 割に上げる"),
        (111, .5, ["note 90"], 0, "「刻む」を 2 拍押す"),
        (112, 8, ["cc 107"], 1, NEXT),
    ],
    "c3": [
        (0, 0, ["cc 77", "cc 78", "cc 79", "cc 80"], 0, "「飾り」3 割、ベースとリードの「密度」4 割。リードの「展開」は 0 に戻す"),
        (7.5, .5, ["note 90"], 0, "「刻む」を 2 拍押す"),
        (15, 1, ["note 91"], 0, "「入れ替え」を 1 小節押す"),
        (23.5, .5, ["note 58"], 0, "「1 oct 下」を 2 拍押す"),
        (55, 1, ["note 59"], 0, "「片側」を 1 小節押し、57 の頭で離して粒に溶かす"),
        (79, 1, ["cc 82"], 0, "「落とす」を 1 小節かけて上まで上げ、81 の頭で一気に下へ戻す"),
        (87, 1, ["note 90", "note 91"], 0, "1 拍目と 3 拍目に「刻む」、4 拍目に「入れ替え」"),
        (95, 1, ["note 92"], 0, "「太鼓の連打」を 1 小節押し、97 の頭で離す"),
        (99, 13, ["cc 30"], 0, "「変化」を 8 小節かけて 5 割まで上げ、113 の頭で左いっぱいに戻す。SNN が DnB の型から外れていく"),
        (136, 4, ["cc 54"], 0, "**曲げの山。**「砕く」を 2 小節かけて真ん中（5 割）まで上げ、141 の頭で左いっぱいに戻す"),
        (143, .5, ["note 91"], 0, "「入れ替え」を 2 拍押す"),
        (144, 8, ["cc 107"], 1, NEXT),
    ],
    "c4": [
        (4, 4, ["cc 54"], 0, "「砕く」を 4 割に。9 の頭で 0 に戻す"),
        (12, 0, ["note 107"], 1, "**13 の頭で「直す A」**（右の Solo）。崩れを 4 小節聞かせてから戻す"),
        (23, 1, ["note 60"], 0, "「ひと吠え」を 1 小節押す。25 で B が崩れる前の合図になる"),
        (28, 0, ["note 108"], 1, "**29 の頭で「直す B」**（右の Record Arm）"),
        (44, 0, ["note 107"], 1, "**45 の頭で「直す A」**"),
        (50, 5, ["cc 20", "cc 84"], 0, "**曲げの山。**「高さ」を 3 割に置き、「吠える」を 2 小節で 7 割まで上げる。次の 2 小節で「高さ」を 9 割まで上げ、55 で「吠える」を 0 に戻す"),
        (68, 0, ["note 108"], 1, "**69 の頭で「直す B」**"),
        (92, 0, ["note 107", "note 108"], 1, "**93 の頭で「直す A」と「直す B」を同時に**"),
        (95, 1, ["note 58"], 0, "「1 oct 下」を 1 小節押す"),
        (104, 8, ["cc 107"], 1, NEXT),
    ],
    "c5": [
        (0, 0, ["cc 79", "cc 77", "cc 78"], 0, "リードの「密度」を 6 割半に。このリードを A が投げるので、薄いと投げるものがなくなる。「飾り」3 割、ベース 4 割"),
        (40, 0, ["cc 77"], 0, "太鼓が戻る所。「飾り」を 3 割半に"),
        (56, 0, ["cc 79"], 0, "リードの「密度」を 7 割半に。終わりへ上げる"),
        (63, 1, ["note 92"], 0, "「太鼓の連打」を 1 小節押し、65 の頭で離す"),
        (72, 8, ["cc 107"], 1, NEXT),
    ],
    "c6": [
        (4, 0, ["cc 77", "cc 78", "cc 79"], 0, "「飾り」とベース・リードの「密度」を 4 割半に"),
        (7.5, .5, ["note 91"], 0, "「入れ替え」を 2 拍押す"),
        (15, 1, ["note 59"], 0, "「片側」を 1 小節押す"),
        (23.5, .5, ["note 90"], 0, "「刻む」を 2 拍押す"),
        (31, 1, ["note 60"], 0, "「ひと吠え」を 1 小節押す"),
        (39, .5, ["note 92"], 0, "「太鼓の連打」を 2 拍押す"),
        (55, 1, ["note 90", "note 91"], 0, "前半の 2 拍「刻む」、後半の 2 拍「入れ替え」"),
        (71, 1, ["cc 82"], 0, "「落とす」を 1 小節かけて上まで上げ、73 の頭で一気に下へ戻す"),
        (83, 4, ["cc 83", "cc 19"], 0, "「つなぎの刻み」を 8 割、「音色の線」を 7 割に。88 の頭で両方 0 に戻す"),
        (97, 14, ["cc 30"], 0, "「変化」を 4 小節かけて 6 割まで上げ、112 の頭で左いっぱいに戻す"),
        (103, 1, ["note 60"], 0, "「ひと吠え」を 1 小節押す"),
        (111.5, .5, ["note 90", "note 91"], 0, "3 拍目に「刻む」、4 拍目に「入れ替え」"),
        (115, 4, ["cc 54", "cc 82"], 0, "**曲げの山。**「砕く」を真ん中（5 割）に置き、「落とす」を 4 小節かけて上まで上げる。120 の頭で両方 0 に戻す"),
        (119, 1, ["note 58"], 0, "「1 oct 下」を 1 小節押す"),
        (120, 8, ["cc 107"], 1, NEXT),
    ],
    "c7": [
        (0, 2, ["cc 104"], 0, "「全部戻す」（▲）を 1 回押す。6〜8 列に残っている曲がりを消す"),
        (2, 2, ["cc 77", "cc 78", "cc 79"], 0, "「飾り」とベース・リードの「密度」を 3 割に下げる。ここから先は触らない"),
        (18, 8, [], 1, "**▶ は押さない。** 27 で自動で 8 章へ移る"),
    ],
    "c8": [
        (0, 16, [], 1, "**何も触らない。** 音が消えて、ロゴが出て、暗くなるまで待つ"),
    ],
}

COL = {"music": "#1d8a4c", "genre": "#b87400", "bend": "#c63f28", "side": "#6f6a00"}
BAND = {"粒と和音だけ": ("#f3d9a0", "#5b3f00"), "旋律と粒": ("#f3e3bd", "#5b3f00"), "低音・リード・粒": ("#ecd3b4", "#5b3f00"),
        "4 つ打ち": ("#b9d7e8", "#123a4d"), "ゲームのリズム": ("#b9d7e8", "#123a4d"), "Trap": ("#b5dfc3", "#0e4425"),
        "Baile": ("#f5bfa6", "#6a2208"), "DnB": ("#c9c0ec", "#2b1f6b"), "ミニマル": ("#dddddd", "#333333")}
SHORT = {"粒と和音だけ": "粒", "低音・リード・粒": "太鼓なし", "ゲームのリズム": "ゲーム"}
FONT = "'BIZ UDPGothic','Yu Gothic UI','Hiragino Sans','Noto Sans JP',sans-serif"
BG, INK, DIM, LINE, MUST = "#fcfbf7", "#24262a", "#74777c", "#cfccc2", "#b3123c"


def circ(n):
    return chr(0x245F + n)


def disp(b, end=False):
    """台本の小節（0 から）を、画面の数字に。途中なら拍も。"""
    n, r = int(b), b - int(b)
    return str(n + 1) + (f" の {int(r * 4) + 1} 拍目" if r else "")


def width(s, size):
    return sum(size if ord(c) > 0x2E7F else size * .56 for c in s)


class Svg:
    def __init__(self, w, h):
        self.w, self.h, self.o = w, h, []
        self.rect(0, 0, w, h, BG)

    def rect(self, x, y, w, h, fill="none", stroke=None, rx=0, sw=1, op=1):
        self.o.append(f'<rect x="{x:.1f}" y="{y:.1f}" width="{max(w, 0):.1f}" height="{h:.1f}" fill="{fill}"'
                      + (f' stroke="{stroke}" stroke-width="{sw}"' if stroke else "") + (f' rx="{rx}"' if rx else "")
                      + (f' opacity="{op}"' if op != 1 else "") + "/>")

    def line(self, x1, y1, x2, y2, c=LINE, w=1, dash=""):
        self.o.append(f'<line x1="{x1:.1f}" y1="{y1:.1f}" x2="{x2:.1f}" y2="{y2:.1f}" stroke="{c}" stroke-width="{w}"'
                      + (f' stroke-dasharray="{dash}"' if dash else "") + "/>")

    def circle(self, x, y, r, fill="none", stroke=None, sw=1, op=1):
        self.o.append(f'<circle cx="{x:.1f}" cy="{y:.1f}" r="{r}" fill="{fill}"'
                      + (f' stroke="{stroke}" stroke-width="{sw}"' if stroke else "") + (f' opacity="{op}"' if op != 1 else "") + "/>")

    def poly(self, pts, c, w=2):
        self.o.append('<polyline points="' + " ".join(f"{x:.1f},{y:.1f}" for x, y in pts) + f'" fill="none" stroke="{c}" stroke-width="{w}"/>')

    def text(self, x, y, s, size=13, c=INK, anchor="start", bold=False, op=1, halo=False):
        self.o.append(f'<text x="{x:.1f}" y="{y:.1f}" font-size="{size}" fill="{c}"' + (f' text-anchor="{anchor}"' if anchor != "start" else "")
                      + (' font-weight="700"' if bold else "") + (f' opacity="{op}"' if op != 1 else "")
                      + (f' stroke="{BG}" stroke-width="4" paint-order="stroke"' if halo else "") + f">{html.escape(s)}</text>")

    def badge(self, x, y, n, must, r=10):
        self.circle(x, y, r, MUST if must else "#ffffff", MUST if must else INK, 1.6)
        self.text(x, y + 4.4, str(n), 12 if n < 10 else 11, "#ffffff" if must else INK, "middle", True)

    def out(self, title):
        return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 {self.w} {self.h}" width="{self.w}" height="{self.h}" '
                f'font-family="{FONT}" role="img" aria-label="{html.escape(title)}"><title>{html.escape(title)}</title>\n'
                + "\n".join(self.o) + "\n</svg>\n")


# ---- 台本から読む
class Show:
    """flow vs2 を頭から通して、章ごとに、始まりの時刻・テンポ・ジャンルの帯・崩れる小節を出す。"""
    def __init__(self, cues):
        self.chs = cues.flows["vs2"].chapters
        self.info, self.bad = {}, []
        t, bpm = 0.0, 120.0
        g = {17: 0, 33: 0, 53: 0, 23: 0, 29: 20, 22: 0}
        for ch in self.chs:
            glides, marks, breaks, bars = [], [(0.0, dict(g))], [], set()
            for bar, every, _end, step, _early, _no in sorted(ch.rows, key=lambda r: r[0]):
                if every:
                    continue
                bars.add(bar)
                w = step.split()
                if w[0] in ("trio", "board"):
                    continue
                if w[0] == "duo":
                    w = w[1:]
                v = w[0].lower()
                if v == "clock" and w[1].replace(".", "").isdigit():
                    glides.append((bar, float(w[1]), float(w[2]) if len(w) > 2 else 0.0))
                elif v == "snn" and w[1] == "cc" and int(w[2]) in g:
                    g[int(w[2])] = int(w[3])
                    marks.append((bar if bar == int(bar) else int(bar) + 1, dict(g)))
                elif v == "snn" and w[1] == "morph":
                    kv = {int(a): float(b) for a, b in (x.split("=") for x in w[2].split(","))}
                    if any(k in g for k in kv):
                        g.update({k: x for k, x in kv.items() if k in g})
                        marks.append((0 if bar == 0 else bar + float(w[3]), dict(g)))
                elif v == "glitch":
                    breaks.append((bar, "AB"[int(w[1]) & 1]))
            temp, secs, now = [], [0.0], bpm
            for b in range(int(ch.bars) * 4):       # 1 拍ずつ
                x = b / 4
                for at, to, n in glides:
                    if x == at:
                        cur = (at, now, to, n)
                        if n == 0:
                            now = to
                    if n and at <= x < at + n:
                        now = cur[1] + (to - cur[1]) * (x - at) / n
                    elif n and x == at + n:
                        now = to
                temp.append(now)
                secs.append(secs[-1] + 60 / now)
            bands = []
            for b, st in sorted(marks, key=lambda m: m[0]):
                name = self.name(st)
                if bands and bands[-1][0] == b:
                    bands[-1] = (b, name)
                else:
                    bands.append((b, name))
            merged = []
            for b, name in bands:
                if not merged or merged[-1][1] != name:
                    merged.append((b, name))
            to = [round(v) for _a, v, _n in glides]
            if not glides or min(a for a, _v, _n in glides) > 0:
                to.insert(0, round(temp[0]))
            self.info[ch.name] = dict(ch=ch, bpm=" → ".join(str(v) for j, v in enumerate(to) if not j or to[j - 1] != v), start=t, secs=secs, tempo=temp, bands=merged, breaks=breaks)
            for b, _s, _t in AUTO[ch.name]:
                if b not in bars and b not in [x for x, _ in merged] and ch.name != "c8":
                    self.bad.append(f"{ch.name} の {b:g} 小節（{_s}）は、台本の流れにない")
            want = {(b, s) for b, s in breaks}
            got = {(b, s) for b, short, _ in AUTO[ch.name] if "崩れる" in short for s in "AB" if s in short}
            if want != got:
                self.bad.append(f"{ch.name} の崩れる所が台本と違う：台本 {sorted(want)}、図 {sorted(got)}")
            nx = [h for h in HAND[ch.name] if h[2] == ["cc 107"]]
            if not ch.auto and ch.name != self.chs[-1].name and (len(nx) != 1 or nx[0][0] + nx[0][1] != ch.bars):
                self.bad.append(f"{ch.name} の ▶ の小節が、章の長さ {ch.bars:g} と合わない")
            t, bpm = t + secs[-1], temp[-1]
        self.end = t

    @staticmethod
    def name(g):
        if g[22] >= 120:
            return "粒と和音だけ"
        if g[22] >= 90:
            return "旋律と粒"
        if g[22] >= 60:
            return "低音・リード・粒"
        k = max((17, 33, 53, 23), key=lambda n: g[n])
        if g[k] >= 64:
            return {17: "DnB", 33: "Trap", 53: "Baile", 23: "ミニマル"}[k]
        return "4 つ打ち" if g[29] >= 76 else "ゲームのリズム"


def mmss(s):
    return f"{int(s) // 60}:{int(s) % 60:02d}"


# ---- 卓の図
def desk(g, x0, y0, lay, names, use=None):
    """卓を描く。use は 役 → [(番号, 必ずか)]。None なら全部を濃く描く。"""
    cw, H = 118, 372
    g.rect(x0, y0, 1160, H, "#f1efe7", "#bdb9ab", 12, 1.5)
    top = y0 + 30
    heads = lay["columns"]
    for c in range(8):
        x = x0 + 14 + c * cw
        g.rect(x + 3, y0 + 8, cw - 6, H - 16, "#faf9f4", "#dedacd", 8)
        cls = "music" if c < 4 else "genre" if c == 4 else "bend"
        g.text(x + cw / 2, top - 4, f"{c + 1} {heads[c]}", 12, COL[cls], "middle", True)
    side = {1: (0, 178, "Device"), 2: (0, 214, "Mute"), 3: (0, 250, "Solo"), 4: (0, 286, "Record Arm"),
            5: (0, 34, "▲"), 6: (1, 34, "▼"), 7: (0, 88, "◀"), 8: (1, 88, "▶")}
    for ct in lay["controls"]:
        c, r = ct["at"]
        fn, kind = ct["do"], ct["kind"]
        num = fn.split()
        name = names[num[0]][num[1]][0]
        on = use is None or fn in use
        cls = "music" if c <= 4 else "genre" if c == 5 else "bend" if c <= 8 else "side"
        col, op = (COL[cls], 1) if on else ("#8b8d90", .5)
        ink = INK if on else "#8b8d90"
        if c <= 8:
            cx = x0 + 14 + (c - 1) * cw + cw / 2
            if kind == "knob":
                cy = top + 24 + (r - 1) * 56
                g.circle(cx, cy, 15, "#ffffff", col, 3 if on else 1.5, op)
                g.line(cx, cy, cx - 8, cy + 9, col, 2)
                g.text(cx, cy + 29, name, 11.5, ink, "middle", use is not None and on)
                bx, by = cx + 23, cy - 8
            elif kind == "fader":
                cy = top + 178
                g.rect(cx - 2, cy, 4, 58, "#d9d5c7")
                g.rect(cx - 12, cy + 40, 24, 11, "#ffffff", col, 2, 2.4 if on else 1.2, op)
                g.text(cx, cy + 74, name, 11.5, ink, "middle", use is not None and on)
                bx, by = cx + 25, cy + 24
            else:
                cy = top + 262 + (r - 5) * 34
                g.rect(cx - 50, cy, 100, 27, "#ffffff", col, 5, 2.4 if on else 1.2, op)
                g.text(cx, cy + 18, name, 12, ink, "middle", use is not None and on)
                bx, by = cx + 43, cy
        else:
            k, yy, cap = side[r]
            arrow = r >= 5
            w = 84 if arrow else 174
            x, cy = x0 + 968 + (90 if k else 0), y0 + yy
            g.rect(x, cy, w, 44 if arrow else 30, "#ffffff", col, 6, 2.4 if on else 1.2, op)
            if arrow:
                g.text(x + w / 2, cy + 18, cap, 14, ink, "middle", True)
                g.text(x + w / 2, cy + 36, name, 11, ink, "middle", use is not None and on)
            else:
                g.text(x + 10, cy + 20, name, 13, ink, "start", True)
                g.text(x + w - 8, cy + 20, cap, 10.5, DIM, "end")
            bx, by = x + w - 6, cy
        marks = (use or {}).get(fn, [])
        for i, (n, must) in enumerate(marks):
            row = kind == "pad"             # ボタンは横に、つまみは縦に並べる
            g.badge(bx - (len(marks) - 1 - i) * 21 if row else bx, by + (0 if row else i * 19), n, must, 9.5)
    return y0 + H


def desk_svg(lay, names):
    g = Svg(1200, 520)
    g.text(20, 34, "音の卓（Launch Control XL、factory template 8）", 20, INK, bold=True)
    g.text(20, 58, "左の 5 列が曲、右の 3 列が基板を曲げる手。右端が崩す・直す・進める。", 13.5, DIM)
    y = desk(g, 20, 76, lay, names)
    x = 24
    for cls, s in (("music", "1〜4 列（緑）：SNN への注文。置いた所で効き続ける"), ("genre", "5 列（黄）：ジャンルと粒"),
                   ("bend", "6〜8 列（赤）：ボタンは押している間だけ。つまみは左いっぱい・下までで切れる"),):
        g.rect(x, y + 17, 12, 12, COL[cls], rx=3)
        g.text(x + 18, y + 28, s, 12.5)
        x += 34 + width(s, 12.5)
    g.rect(24, y + 41, 12, 12, COL["side"], rx=3)
    g.text(42, y + 52, "右端：崩す A・B、直す A・B（小節の頭で押す）、▲ 全部戻す、▼ 曲げる相手、◀ 次の章の取り消し、▶ 始める・次の章へ（長押し）", 12.5)
    return g.out("音の卓の配置")


def chapter_svg(show, n, lay, names):
    i = show.info[n]
    ch, bars = i["ch"], i["ch"].bars
    g = Svg(1200, 672)
    X0, X1 = 96, 1176
    px = lambda b: X0 + (X1 - X0) * b / bars            # noqa: E731
    k = [c.name for c in show.chs].index(n) + 1
    g.text(20, 32, f"{k} 章「{ch.title}」", 21, INK, bold=True)
    g.text(20 + width(f"{k} 章「{ch.title}」", 21) + 16, 32,
           f"始まり {mmss(i['start'])}　長さ {mmss(i['secs'][-1])}　{bars:g} 小節　{i['bpm']} BPM", 14, DIM)
    lx = 780
    g.badge(lx, 27, 1, 1, 9)
    g.text(lx + 14, 32, "必ずすること", 12.5)
    g.badge(lx + 120, 27, 1, 0, 9)
    g.text(lx + 134, 32, "おすすめ（しなくても進む）", 12.5)
    ys, grid = 60, len(g.o)
    step = 8 if bars > 30 else 2
    for b in range(0, int(bars) + 1, step):
        x = px(b)
        g.line(x, ys + 6, x, 999, "#e3e0d6")
        if b < bars:
            g.text(x + 2, ys + 2, str(b + 1), 11, DIM)
    g.text(20, ys + 2, "小節", 12, DIM)
    # 曲
    y = ys + 12
    g.text(20, y + 19, "曲", 13, bold=True)
    bands = i["bands"]
    for j, (b, name) in enumerate(bands):
        e = bands[j + 1][0] if j + 1 < len(bands) else bars
        fill, ink = BAND[name]
        g.rect(px(b), y, px(e) - px(b) - 1, 28, fill, rx=3)
        s = name if width(name, 12.5) < px(e) - px(b) - 8 else SHORT.get(name, name[:2])
        if width(s, 11) < px(e) - px(b) - 2:
            g.text((px(b) + px(e)) / 2, y + 19, s, 12.5 if s == name else 11, ink, "middle", True)
    # 台本
    y += 40
    g.text(20, y + 14, "台本がする", 13, bold=True)
    ends, words = [-1e9] * 4, []
    for b, s, _t in AUTO[n]:
        x, w = px(min(b, bars)), width(s, 11.5) + 10
        flip = x + w > X1 + 16
        a = x - w if flip else x
        lv = next((v for v in range(4) if ends[v] <= a), 3)
        ends[lv] = a + w
        red = "崩れる" in s
        g.line(x, y, x, y + lv * 19 + 16, MUST if red else "#8d8a80", 1.6 if red else 1)
        words.append((x - 4 if flip else x + 4, y + 13 + lv * 19, s, 11.5, MUST if red else INK, "end" if flip else "start", red, 1, True))
    for w in words:
        g.text(*w)
    # あなたの手
    y += 27 + 19 * max(1, sum(v > -1e8 for v in ends))
    g.rect(0, y - 6, 1200, 42, "#efece1")
    g.text(20, y + 20, "あなた", 14, bold=True)
    g.o[grid:] = [t.replace('y2="999.0"', f'y2="{y + 36:.1f}"') for t in g.o[grid:]]
    use, last = {}, -99
    for j, (b, ln, do, must, _t) in enumerate(HAND[n], 1):
        x, e = px(b), px(b + ln)
        if ln >= 2:
            g.rect(x, y + 4, e - x, 22, MUST if must else "#ffffff", MUST if must else INK, 11, 1.2, .22 if must else 1)
        cx = max(x + (11 if ln >= 2 else 0), last + 21)
        g.badge(cx, y + 15, j, must)
        last = cx
        for fn in do:
            use.setdefault(fn, []).append((j, must))
    yb = desk(g, 20, y + 52, lay, names, use)
    g.text(20, yb + 18, "番号は下の表の番号。色の付いた所だけを、この章で使う。", 12, DIM)
    g.h = int(yb + 30)
    g.o[0] = g.o[0].replace('height="672.0"', f'height="{g.h}"')
    return g.out(f"{k} 章「{ch.title}」の流れと、使う所")


def timeline_svg(show):
    g = Svg(1200, 420)
    X0, X1 = 86, 1180
    px = lambda s: X0 + (X1 - X0) * s / show.end            # noqa: E731
    g.text(20, 34, "20 分の流れ", 21, INK, bold=True)
    g.text(150, 34, f"起動の画面 約 11 秒 → 1〜8 章 {mmss(show.end)}。目安の長さで ▶ を押したときの時刻", 13.5, DIM)
    for m in range(0, int(show.end) // 60 + 1):
        x = px(m * 60)
        g.line(x, 62, x, 344, "#e3e0d6")
        g.text(x + 3, 60, f"{m}:00", 11, DIM)
    y = 72
    names = {"y": [(y, "章"), (y + 52, "曲"), (y + 100, "テンポ"), (y + 160, "崩れる"), (y + 200, "直す"), (y + 240, "進める")]}
    for yy, s in names["y"]:
        g.text(20, yy + 20, s, 13, bold=True)
    pts = []
    for k, ch in enumerate(show.chs):
        i = show.info[ch.name]
        s0, at = i["start"], lambda b, i=i: i["start"] + i["secs"][int(min(b, i["ch"].bars) * 4)]
        x, e = px(s0), px(s0 + i["secs"][-1])
        g.rect(x, y, e - x - 2, 38, "#30353b", rx=4)
        if e - x > 60:
            g.text((x + e) / 2, y + 17, f"{k + 1} {ch.title}", 14, "#ffffff", "middle", True)
            g.text((x + e) / 2, y + 32, f"{ch.bars:g} 小節", 11, "#c9ccd0", "middle")
        else:
            g.text((x + e) / 2, y + 17, str(k + 1), 14, "#ffffff", "middle", True)
            g.text((x + e) / 2, y + 32, ch.title if e - x > 40 else ch.title[:2], 11, "#c9ccd0", "middle")
        b = i["bands"]
        for j, (a, name) in enumerate(b):
            xa, xe = px(at(a)), px(at(b[j + 1][0]) if j + 1 < len(b) else s0 + i["secs"][-1])
            fill, ink = BAND[name]
            g.rect(xa, y + 50, xe - xa - 1, 32, fill, rx=3)
            short = SHORT.get(name, name)
            if width(short, 11.5) < xe - xa - 2:
                g.text((xa + xe) / 2, y + 71, short, 11.5, ink, "middle", True)
        for q, v in enumerate(i["tempo"]):
            pts.append((px(s0 + i["secs"][q]), y + 142 - (v - 105) * .52))
        for a, s in i["breaks"]:
            g.rect(px(at(a)) - 9, y + 164 + (0 if s == "A" else 0), 18, 20, "#ffffff", MUST, 4, 1.6) if not (
                a == 80 and ch.name == "c4" and s == "B") else None
            lab = "AB" if a == 80 and ch.name == "c4" else s
            if not (a == 80 and ch.name == "c4" and s == "B"):
                g.text(px(at(a)), y + 179, lab, 12, MUST, "middle", True)
        for b0, _ln, do, must, _t in HAND[ch.name]:
            if must and set(do) & {"note 107", "note 108"}:
                g.circle(px(at(b0)), y + 214, 7, MUST)
                g.text(px(at(b0)), y + 236, disp(b0), 11, MUST, "middle", True)
            if do == ["cc 107"]:
                xa = px(at(b0))
                g.rect(xa, y + 246, e - xa, 24, MUST, rx=12, op=.25)
                g.text((xa + e) / 2, y + 263, "▶", 14, MUST, "middle", True)
        if ch.auto:
            g.text((x + e) / 2, y + 263, "自動", 11.5, DIM, "middle")
    g.poly(pts, "#3b6f9c", 2.4)
    for n, bar, v in (("c1", 2, 120), ("c2", 2, 150), ("c3", 10, 130), ("c3", 76, 172), ("c4", 6, 150), ("c6", 56, 172), ("c7", 12, 112)):
        i = show.info[n]
        if round(i["tempo"][bar * 4]) != v:
            show.bad.append(f"{n} の {bar} 小節のテンポが {v} でない：図のテンポの数字を直す")
        g.text(px(i["start"] + i["secs"][bar * 4]), y + 134 - (v - 105) * .52, str(v), 12, "#3b6f9c", bold=True)
    x = 20
    for name in ("粒と和音だけ", "4 つ打ち", "Trap", "Baile", "DnB"):
        g.rect(x, 362, 14, 14, BAND[name][0], "#a8a597", 3)
        g.text(x + 20, 374, name, 12.5)
        x += 36 + width(name, 12.5)
    g.text(x + 10, 374, "太鼓なし＝低音・リード・粒だけ", 12.5)
    g.circle(26, 398, 7, MUST)
    g.text(40, 402, "直す：4 章だけ。その小節の頭で、崩れた方（A か B）の「直す」を押す", 12.5)
    g.rect(480, 388, 34, 20, MUST, rx=10, op=.25)
    g.text(497, 403, "▶", 13, MUST, "middle", True)
    g.text(522, 402, "進める：この間に ▶ を長押しすると、目安の長さちょうどで次の章に替わる", 12.5)
    return g.out("20 分の流れ")


# ---- 表
def table(show, n):
    ch = show.info[n]["ch"]
    rows = [(b, 0, disp(b) if b < ch.bars else "終わり", t, "") for b, _s, t in AUTO[n]]
    for j, (b, ln, do, must, t) in enumerate(HAND[n], 1):
        span = disp(b) + (f"〜{int(b + ln)}" if ln >= 2 else "")
        rows.append((b, 1, span, "", f"{circ(j)} " + ("🔴 " if must else "") + t))
    out = ["| 小節 | 台本がすること | あなたの手（番号は図、🔴 は必ず） |", "|---|---|---|"]
    out += [f"| {s} | {a} | {h} |" for _b, _k, s, a, h in sorted(rows, key=lambda r: r[:2])]
    return "\n".join(out)


def overview(show):
    out = ["| 章 | 始まり | 小節 | テンポ | 曲 |", "|---|---|---|---|---|"]
    for k, ch in enumerate(show.chs, 1):
        i = show.info[ch.name]
        seen = []
        for _b, name in i["bands"]:
            seen.append(name)
        out.append(f"| [{k} {ch.title}](#{ch.name}) | {mmss(i['start'])} | {ch.bars:g} | {i['bpm']} | " + " → ".join(seen) + " |")
    return "\n".join(out)


def build():
    cues = C.load(os.path.join(ROOT, "show", "cues.txt"))
    lay = layout.load(os.path.join(ROOT, "show", "layouts", "xl.json"))
    _roles, _n = layout.role_list(cues, os.path.join(ROOT, "show", "desk-lcxl.json"), os.path.join(ROOT, "show", "desk-names.json"))
    import json
    with open(os.path.join(ROOT, "show", "desk-names.json"), encoding="utf-8") as fh:
        names = json.load(fh)
    show = Show(cues)
    out = {os.path.join(IMG, "desk.svg"): desk_svg(lay, names), os.path.join(IMG, "timeline.svg"): timeline_svg(show)}
    for ch in show.chs:
        out[os.path.join(IMG, ch.name + ".svg")] = chapter_svg(show, ch.name, lay, names)
    if os.path.isfile(DOC):
        s = open(DOC, encoding="utf-8").read()
        for key, t in [("overview", overview(show))] + [(ch.name, table(show, ch.name)) for ch in show.chs]:
            a, b = f"<!-- {key}：tools/docfig.py が書く -->\n", f"\n<!-- /{key} -->"
            if s.count(a) != 1 or s.count(b) != 1:
                show.bad.append(f"docs/show.md に {key} の印がない")
                continue
            i = s.index(a) + len(a)
            s = s[:i] + t + s[s.index(b):]
        out[DOC] = s
    return out, show


def check():
    """食い違いの文の一覧（なければ空）。"""
    out, show = build()
    bad = list(show.bad)
    for p, s in out.items():
        if not os.path.isfile(p) or open(p, encoding="utf-8").read() != s:
            bad.append(f"{os.path.relpath(p, ROOT).replace(os.sep, '/')} が今の台本・配置と違う：py tools/docfig.py")
    return bad


def main():
    if "--check" in sys.argv:
        bad = check()
        print("\n".join(bad) or "図と表は台本のとおり")
        return 1 if bad else 0
    out, show = build()
    os.makedirs(IMG, exist_ok=True)
    for p, s in out.items():
        with open(p, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(s)
    print(f"書いた：{len(out)} 個。章の始まり " + "、".join(mmss(i["start"]) for i in show.info.values()) + f"、終わり {mmss(show.end)}")
    print("\n".join(show.bad))
    return 1 if show.bad else 0


if __name__ == "__main__":
    for st in (sys.stdout, sys.stderr):
        st.reconfigure(encoding="utf-8")
    sys.exit(main())
