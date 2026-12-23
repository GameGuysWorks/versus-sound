#!/usr/bin/env python3
"""対戦の場面（章ごとのゲーム × 音のソフトの画面。README.md §06「場面」、DR-029）の絵と表を作る。

    py scenes.py [出力のフォルダ]     → scene_data.c と scene_data.h（既定は build/）、見るための scene-*.png

build.py が組む前に呼ぶ。場面ごとに次を作り、scenes.c が読む：
  - 地の絵：256×192、4bpp の番号の絵。場面に入るとき VRAM に運び、描いた所を戻す写しにもする。
  - 描く物（スプライト）：絵と、描く所の型の組。VRAM の空き（型を見せている間は使わない卓の画面の所と、頁の後ろ）に
    詰めて置き、機械は型を AND、絵を OR で写す（SCPY 2 回）。横は語（4 画素）の境にしか置けないので、動きの細かい物は
    ずらした絵を 2 つか 4 つ持つ。
  - 色の表：ラスタの割込みで替える 16 色（hbl.S の表の形のまま）と、毎フレーム替える色の場所。
  - 透視と動きの表。

絵はすべてここの式と trooper.py で描く（外の素材は使わない）。
"""
import math
import os
import random
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import numpy as np  # noqa: E402
from PIL import Image, ImageChops, ImageDraw  # noqa: E402

import trooper  # noqa: E402

W, H, MW = 256, 192, 64
TOP_RASTER = 43                         # vs.h
MAX_IRQ, MAX_COL, MAX_WORDS = 60, 8, 500
CHAR_ROM = None                         # 字の型（fc85 の文字 ROM）。build.py が道を渡す

YY, XX = np.mgrid[0:H, 0:W]


# ---------------------------------------------------------------- 色
def rgb12(c):
    """(r, g, b) 0〜255 → 12 bit"""
    v = [max(0, min(15, int(round(x / 17.0)))) for x in c]
    return v[0] << 8 | v[1] << 4 | v[2]


def mix(a, b, t):
    t = max(0.0, min(1.0, t))
    return tuple(a[i] + (b[i] - a[i]) * t for i in range(3))


def ramp(stops, t):
    t = max(stops[0][0], min(stops[-1][0], t))
    for (p0, c0), (p1, c1) in zip(stops, stops[1:]):
        if t <= p1:
            return mix(c0, c1, (t - p0) / max(1e-9, p1 - p0))
    return stops[-1][1]


# 席ごとの色：明・中・暗・面の光。舞台の人物の席の色（緑・赤・青・黄。raster.c の s_seat_pal）に合わせる
SEAT_RGB = (((170, 221, 187), (34, 204, 85), (0, 102, 68), (68, 204, 255)),
            ((238, 187, 187), (255, 68, 68), (153, 17, 51), (68, 204, 255)),
            ((187, 204, 238), (51, 136, 255), (17, 51, 153), (68, 204, 255)),
            ((238, 221, 170), (255, 187, 34), (153, 85, 0), (68, 204, 255)))
SKIN = (255, 170, 119)


class Tab:
    """色の表：行 → {番号: 色}。dyn で名前を付けた色は、語の位置を C に渡して毎フレーム替える"""

    def __init__(self):
        self.top = [0] * 16
        self.rows = {}
        self.names = {}

    def set(self, y, i, c, name=None):
        self.rows.setdefault(int(y), {})[i] = rgb12(c) if isinstance(c, tuple) else c
        if name:
            self.names.setdefault(name, []).append((int(y), i))

    def words(self):
        """(最初に比べるラスタ, 語の列, 割込みの数, {名前: 語の位置の列})"""
        ys = sorted(self.rows)
        assert len(ys) <= MAX_IRQ, f"割込みが多すぎる：{len(ys)}"
        w, at = [], {}
        for k, y in enumerate(ys):
            cs = self.rows[y]
            assert len(cs) <= MAX_COL, f"行 {y} の色が多すぎる：{len(cs)}"
            if k:
                w.append(TOP_RASTER + y - 2)
            w.append(len(cs) - 1)
            for i, c in cs.items():
                at[(y, i)] = len(w) + 1
                w += [i * 2, c]
        assert len(w) <= MAX_WORDS, f"色の表が長すぎる：{len(w)}"
        return TOP_RASTER + ys[0] - 2, w, len(ys), {n: [at[q] for q in qs] for n, qs in self.names.items()}


# ---------------------------------------------------------------- 絵
class Pic:
    """番号の絵（255 は透ける）"""

    def __init__(self, w=W, h=H, fill=255):
        self.im = Image.new("L", (w, h), fill)
        self.d = ImageDraw.Draw(self.im)

    def pat(self, pts, c, keep=2):
        """網目の塗り：keep が 2 なら半分、4 なら 4 分の 1"""
        w, h = self.im.size
        m = Image.new("L", (w, h), 0)
        ImageDraw.Draw(m).polygon([(float(x), float(y)) for x, y in pts], fill=255)
        yy, xx = np.mgrid[0:h, 0:w]
        g = ((yy + xx) % 2 == 0) if keep == 2 else ((yy % 2 == 0) & ((xx + yy // 2) % 2 == 0))
        self.im.paste(c, (0, 0), ImageChops.multiply(m, Image.fromarray(g.astype(np.uint8) * 255)))


def ellipse(x, y, rx, ry, n=18):
    return [(x + rx * math.cos(a), y + ry * math.sin(a)) for a in np.linspace(0, 2 * math.pi, n, endpoint=False)]


def glyph(ch):
    with open(CHAR_ROM, "rb") as f:
        f.seek(ord(ch) * 8)
        return f.read(8)


def text_pic(s, c, sc=1, line=6):
    """縁のある字の絵"""
    p = Pic(8 * sc * len(s) + 2, 8 * sc + 2)
    for k, ch in enumerate(s):
        for y, b in enumerate(glyph(ch)):
            for x in range(8):
                if b & (0x80 >> x):
                    x0, y0 = 1 + (8 * k + x) * sc, 1 + y * sc
                    p.d.rectangle([x0, y0, x0 + sc - 1, y0 + sc - 1], fill=c)
    if line is not None:
        a = np.array(p.im)
        on = a == c
        near = np.zeros_like(on)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                near |= np.roll(np.roll(on, dy, 0), dx, 1)
        a[near & ~on] = line
        p.im = Image.fromarray(a)
    return p.im


def put_text(im, x, y, s, c, sc=1):
    t = text_pic(s, c, sc, None)
    im.paste(t, (x - 1, y - 1), t.point(lambda v: 0 if v == 255 else 255))


def pack4(a):
    """番号の行列（行×画素。画素は 4 の倍数）→ 語（左の画素が下位のニブル）"""
    a = a.reshape(a.shape[0], -1, 4).astype(np.uint16)
    return a[:, :, 0] | a[:, :, 1] << 4 | a[:, :, 2] << 8 | a[:, :, 3] << 12


# ---------------------------------------------------------------- VRAM の置き場
# (語番地, 行の数)。0〜12,287 は地の写し。27,392〜30,463 は字の型、その後ろの 1 行は見張りなので触らない
REGIONS = ((12288, 236), (57344, 128), (30528, 35))


class Bank:
    """描く物を集めて、64 語の幅の置き場に詰める"""

    def __init__(self, scene):
        self.scene = scene
        self.items = []                 # (名前, ずらしの数, 横の原点, 縦の原点, [絵の行列])
        self.ids = {}

    def add(self, name, im, ax, ay, shifts=1, solid=False, glow=False):
        """im：番号の絵（255 は透ける）。(ax, ay) は絵の中の基準の点。glow は型を持たず、番号を OR で足すだけ"""
        a = np.array(im)
        if not solid:
            ys, xs = np.nonzero(a != 255)
            x0, x1, y0, y1 = xs.min(), xs.max() + 1, ys.min(), ys.max() + 1
            a = a[y0:y1, x0:x1]
            ax, ay = ax - x0, ay - y0
        self.ids[name] = len(self.items)
        self.items.append((name, shifts, int(round(-ax)), int(round(-ay)), a, solid, glow))

    def man(self, name, pose, view, grp, h, flip, shifts=1):
        im, _ = trooper.sprite(pose, view, grp, h, flip)
        self.add(name, im, im.width / 2, im.height - 1, shifts)

    def layout(self):
        """→（表の行、置き場ごとの語の行列）"""
        rects, recs = [], []
        for name, sh, ox, oy, a, solid, glow in self.items:
            step = 4 // sh
            vs = []
            for s in range(sh):
                px = s * step
                w = (a.shape[1] + px + 3) // 4
                img = np.full((a.shape[0], w * 4), 255, np.uint8)
                img[:, px:px + a.shape[1]] = a
                on = img != 255
                v = dict(img=pack4(np.where(on, img, 0)), w=w, h=a.shape[0], glow=glow)
                if not solid and not glow:
                    v["msk"] = pack4(np.where(on, 0, 15))
                vs.append(v)
                for k in ("img", "msk"):
                    if k in v:
                        rects.append((v, k))
            recs.append((name, sh, ox, oy, vs))
        rects.sort(key=lambda r: (-r[0]["h"], -r[0]["w"]))
        mem = [np.zeros((rows, MW), np.uint16) for _a, rows in REGIONS]
        occ = [np.zeros((rows, MW), bool) for _a, rows in REGIONS]
        same = {}                       # 同じ中身（左右の席の型など）は 1 つで済ませる
        for v, k in rects:
            w, h = v["w"], v["h"]
            key = (w, h, v[k].tobytes())
            if key in same:
                v[k + "_at"] = same[key]
                continue
            for r, o in enumerate(occ):
                if h > o.shape[0]:
                    continue
                c = np.zeros((o.shape[0] + 1, MW + 1), int)
                c[1:, 1:] = o.cumsum(0).cumsum(1)
                free = c[h:, w:] - c[:-h, w:] - c[h:, :-w] + c[:-h, :-w] == 0
                hit = np.argwhere(free)
                if len(hit):
                    y, x = hit[0]
                    o[y:y + h, x:x + w] = True
                    mem[r][y:y + h, x:x + w] = v[k]
                    v[k + "_at"] = same[key] = REGIONS[r][0] + int(y) * MW + int(x)
                    break
            else:
                raise SystemExit(f"{self.scene}：描く物が VRAM の空きに入らない（{sum(x['w'] * x['h'] for x, _ in rects)} 語、同じ中身も数えて）")
        used = [int(np.nonzero(o.any(1))[0].max()) + 1 if o.any() else 0 for o in occ]
        self.words = sum(int(o.sum()) for o in occ)
        return recs, [(REGIONS[r][0], mem[r][:used[r]]) for r in range(len(REGIONS)) if used[r]]


# ---------------------------------------------------------------- 透視（見下ろす角だけ）
class Cam:
    def __init__(self, y, z, pitch, f, cx, cy):
        self.y, self.z, self.f, self.cx, self.cy = y, z, f, cx, cy
        self.c, self.s = math.cos(math.radians(pitch)), math.sin(math.radians(pitch))

    def depth(self, y, z):
        return -(y - self.y) * self.s + (z - self.z) * self.c

    def p(self, x, y, z):
        d = max(0.5, self.depth(y, z))
        v = (y - self.y) * self.c + (z - self.z) * self.s
        return self.cx + self.f * x / d, self.cy - self.f * v / d


# ---------------------------------------------------------------- C に書く
class Out:
    def __init__(self):
        self.h = ["/* scenes.py が作った。手で直さない。 */", "#ifndef SCENE_DATA_H", "#define SCENE_DATA_H", "#include <stdint.h>", "",
                  "struct spr {", "    uint16_t img, msk;                  /* VRAM の語番地。型が 0 なら透けない */",
                  "    uint8_t w, h;                       /* 語、行 */", "    int8_t ox, oy;                      /* 基準の点から絵の左上へ */",
                  "    uint8_t sh, glow;                   /* ずらした絵の数（続けて並ぶ）、OR で足すだけ */", "};",
                  "struct scload {", "    uint16_t at, rows;", "    const uint16_t *w;", "};",
                  "struct sctab {", "    uint16_t first, nw, nirq;", "    const uint16_t *w;", "    uint16_t top[16];", "};", ""]
        self.c = ["/* scenes.py が作った。手で直さない。 */", '#include "scene_data.h"', ""]

    def arr(self, ctype, name, vals, dims=None):
        vals = [int(v) for v in vals]
        d = dims or f"[{len(vals)}]"
        self.h.append(f"extern const {ctype} {name}{d};")
        self.c.append(f"const {ctype} {name}{d} = {{")
        ns = [int(v) for v in d[1:-1].split("][")]
        q = ns[-1] if len(ns) > 1 else 16
        for i in range(0, len(vals), q):
            t = ", ".join(str(v) for v in vals[i:i + q])
            if len(ns) > 1:                                 # 次元ごとに括弧で包む
                t = "{" + t + "}"
                n = q
                for m in ns[-2:0:-1]:
                    n *= m
                    t = ("{" if i % n == 0 else "") + t + ("}" if (i + q) % n == 0 else "")
            self.c.append("    " + t + ",")
        self.c.append("};")

    def define(self, name, v):
        self.h.append(f"#define {name} {v}")

    def tab(self, name, t, dyn=True):
        first, w, nirq, at = t.words()
        self.arr("uint16_t", name + "_w", w)
        self.h.append(f"extern const struct sctab {name};")
        self.c.append(f"const struct sctab {name} = {{{first}, {len(w)}, {nirq}, {name}_w, {{{', '.join(str(v) for v in t.top)}}}}};")
        if dyn:
            for n, q in at.items():
                self.arr("uint16_t", f"{name}_{n}", q)
        return len(w), nirq

    def bank(self, pre, bank, bg):
        """描く物の表と、VRAM に運ぶ絵。地の絵はいつも最初"""
        recs, mem = bank.layout()
        n = 0
        rows = []
        for name, sh, ox, oy, vs in recs:
            self.define(f"{pre}_{name}", n)
            for v in vs:
                assert -128 <= ox < 128 and -128 <= oy < 128, name
                rows.append(f"    {{{v['img_at']}, {v.get('msk_at', 0)}, {v['w']}, {v['h']}, {ox}, {oy}, {sh}, {int(v['glow'])}}},")
                n += 1
        self.h.append(f"extern const struct spr {pre.lower()}_spr[{n}];")
        self.c += [f"const struct spr {pre.lower()}_spr[{n}] = {{"] + rows + ["};"]
        self.arr("uint16_t", f"{pre.lower()}_bg", pack4(np.array(bg)).reshape(-1))
        ld = [(0, H, f"{pre.lower()}_bg")]
        for k, (at, m) in enumerate(mem):
            self.arr("uint16_t", f"{pre.lower()}_m{k}", m.reshape(-1))
            ld.append((at, m.shape[0], f"{pre.lower()}_m{k}"))
        self.h.append(f"extern const struct scload {pre.lower()}_load[{len(ld)}];")
        self.define(f"{pre}_NLOAD", len(ld))
        self.c += [f"const struct scload {pre.lower()}_load[{len(ld)}] = {{"] + [f"    {{{a}, {r}, {q}}}," for a, r, q in ld] + ["};"]
        return bank.words, sum(m.shape[0] for _a, m in mem)


def fac(x):
    return int(math.floor(x + 0.5))


# ---------------------------------------------------------------- 1 章：打ち合い × ステップの並び
# 台の面が 8 ステップ × 4 つの音の升で、呼んだ音が玉になって 1 小節かけて渡る。奥の壁は近い 8 小節の型、手前は針の計りと鍵
R_HUD, R_WALL, R_PANEL = 16, 58, 152
R_CAM = Cam(112, -88, 43, 193, 128, 98)
R_HX, R_DZ, R_PX = 72.0, 20.0, 84.0


def r_quad(x0, x1, z0, z1):
    return [R_CAM.p(x0, 0, z0), R_CAM.p(x1, 0, z0), R_CAM.p(x1, 0, z1), R_CAM.p(x0, 0, z1)]


def r_cell(i, k, m=1.1):
    x0 = -R_HX + 18 * i
    return r_quad(x0 + m, x0 + 18 - m, R_DZ * k + m, R_DZ * (k + 1) - m)


def r_window(d, x, y):
    d.rectangle([x, y, x + 27, y + 23], fill=6, outline=2)
    for sx in range(1, 8):
        for sy in range(1, 4):
            d.point((x + 2 + sx * 3, y + 1 + sy * 5 + 1), fill=2)


def r_background():
    p = Pic(fill=0)
    d = p.d
    for y in range(17, 58, 7):                              # れんがの目地
        d.line([(0, y), (W, y)], fill=4)
        for x in range((y // 7) % 2 * 9, W, 18):
            d.line([(x, y), (x, y + 7)], fill=4)
    rng = random.Random(3)
    for _ in range(70):                                     # 池の泡と照り
        x, y = rng.randrange(W), rng.randrange(62, 150)
        d.line([(x, y), (x + rng.randrange(3, 12), y)], fill=7 if rng.random() < 0.12 else 3)
    d.rectangle([0, 20, W, 47], fill=4)                     # 窓の枠の帯
    d.line([(0, 20), (W, 20)], fill=2)
    d.line([(0, 47), (W, 47)], fill=6)
    for i in range(8):
        r_window(d, 2 + 32 * i, 22)
    d.rectangle([0, 50, W, 57], fill=2)
    d.line([(0, 50), (W, 50)], fill=3)
    for x in range(6, W, 12):
        d.rectangle([x, 53, x + 1, 54], fill=6)
    p.pat(ellipse(128, 149, 116, 4, 28), 6)                 # 台の下の陰
    top = r_quad(-R_HX - 14, R_HX + 14, -3, 4 * R_DZ + 3)
    front = [top[0], top[1], (top[1][0] - 2, top[1][1] + 6), (top[0][0] + 2, top[0][1] + 6)]
    d.polygon(front, fill=4)
    d.line([front[3], front[2]], fill=6)
    d.polygon(top, fill=1)
    d.line(top + [top[0]], fill=3)
    for k in range(4):
        for i in range(8):
            d.polygon(r_cell(i, k), fill=2)
    for sx in (-1, 1):                                      # 人物の走る溝
        a, b = R_CAM.p(sx * R_PX, 0, 1), R_CAM.p(sx * R_PX, 0, 4 * R_DZ - 1)
        d.line([a, b], fill=6)
        d.line([(a[0] + 1, a[1]), (b[0] + 1, b[1])], fill=3)
    d.rectangle([0, R_PANEL, W, H], fill=0)                 # 手前の盤：針の計り 2 つ、鍵 8 つ
    d.line([(0, R_PANEL), (W, R_PANEL)], fill=3)
    for x0 in (8, 184):
        d.rectangle([x0 - 2, R_PANEL + 3, x0 + 66, H - 3], fill=6)
        d.rectangle([x0, R_PANEL + 5, x0 + 64, H - 5], fill=1)
        cx, cy = x0 + 32, H + 8
        for k in range(11):
            a = math.radians(-46 + 92 * k / 10)
            r0, r1 = 34, (38 if k % 2 else 40)
            d.line([(cx + r0 * math.sin(a), cy - r0 * math.cos(a)), (cx + r1 * math.sin(a), cy - r1 * math.cos(a))],
                   fill=6 if k < 8 else 14)
        arc = [(cx + 33 * math.sin(a), cy - 33 * math.cos(a)) for a in np.linspace(math.radians(-46), math.radians(46), 24)]
        d.line(arc[:17], fill=6)
        d.line(arc[16:], fill=14)
        d.rectangle([x0 + 24, H - 8, x0 + 40, H - 5], fill=6)
    for i in range(8):
        x = 80 + i * 12
        d.rectangle([x, H - 16, x + 9, H - 6], fill=2)
        d.line([(x, H - 5), (x + 9, H - 5)], fill=6)
    d.rectangle([0, 0, W - 1, R_HUD - 1], fill=0)
    d.line([(0, R_HUD - 1), (W, R_HUD - 1)], fill=2)
    return p.im


def r_tab(glitch):
    t = Tab()
    top = {1: (120, 120, 140), 2: (60, 58, 76), 3: (120, 116, 140), 4: (30, 28, 40), 5: (255, 255, 255), 7: (255, 196, 70),
           15: (255, 255, 255)}
    for i, c in top.items():
        t.top[i] = rgb12(c)
    for y in range(R_HUD, R_WALL, 6):
        v = (y - R_HUD) / (R_WALL - R_HUD)
        t.set(y, 0, ramp([(0, (51, 34, 34)), (0.5, (102, 68, 51)), (1, (119, 85, 51))], v))
        t.set(y, 4, ramp([(0, (34, 17, 17)), (0.5, (68, 34, 34)), (1, (85, 51, 34))], v))
        t.set(y, 2, mix((136, 136, 136), (68, 68, 85), v))
    t.set(R_HUD, 15, SKIN)
    t.set(R_HUD, 3, (150, 90, 60), "lamp")
    ya, yb = R_CAM.p(0, 0, 4 * R_DZ)[1], R_CAM.p(0, 0, 0)[1]
    y = R_WALL
    while y < R_PANEL:                                      # 池と台：灯の下ほど明るい
        w = max(0.0, 1 - abs((y - (ya + yb) / 2) / (yb - ya)) * 1.1)
        t.set(y, 0, r_pool(y, 0), "pool")
        t.set(y, 1, mix((68, 68, 85), (119, 119, 136), w))
        t.set(y, 2, mix((34, 34, 51), (51, 51, 85), w), "cell")
        t.set(y, 3, mix((85, 153, 51), (204, 221, 204), w))
        if y == R_WALL:
            t.set(y, 4, (34, 34, 51))
        if glitch:                                          # 外した席の行：3 色を乱す（番号も色も機械が書く）
            for k in range(3):
                t.set(y, 8 + k, 0, "gl%d" % k)
        y += 6
    y0 = R_PANEL - 1
    t.set(y0, 3, (90, 88, 104))
    if glitch:
        for k in range(3):
            t.set(y0, 8 + k, 0, "gl%d" % k)
    for y in range(R_PANEL + 1, H, 7):
        v = (y - R_PANEL) / (H - R_PANEL)
        t.set(y, 0, mix((40, 38, 50), (20, 18, 28), v))
        t.set(y, 1, mix((255, 236, 190), (226, 172, 96), v))
    t.set(R_PANEL + 1, 2, (64, 62, 80))
    return t


R_NPH = 16                                                  # 池の揺れの 1 回り


def r_pool(y, ph):
    v = (y - R_WALL) / (R_PANEL - R_WALL)
    a = 2 * math.pi * ph / R_NPH
    wv = 0.5 + 0.5 * math.sin(y * 0.33 - a) * math.sin(y * 0.11 + a)
    return mix(ramp([(0, (17, 51, 17)), (0.5, (17, 68, 17)), (1, (0, 34, 17))], v), (34, 119, 17), wv * 0.55)


def rally(o, info):
    P = "R1"
    b = Bank("rally")
    zs = [10 + 60 * i / 32 for i in range(33)]
    size = [0 if z < 40 else 1 for z in zs]
    hs = (41, 35)
    for g in (0, 1):
        for k, h in enumerate(hs):
            for p in "EFGABC":
                b.man(f"MAN{g}{k}{p}", p, "side", g, h, g == 0)
    for g in (0, 1):                                        # 玉 2 つの大きさ、残像、影
        q = trooper.SH[g]
        for k, r in enumerate((5.0, 4.2)):
            p = Pic(24, 24)
            p.d.polygon(ellipse(12, 12, r + 1, r + 1, 20), fill=6)
            p.d.polygon(ellipse(12, 12, r, r, 20), fill=q[2])
            p.d.polygon(ellipse(12 - r * 0.16, 12 - r * 0.2, r * 0.8, r * 0.78, 16), fill=q[1])
            p.d.polygon(ellipse(12 - r * 0.25, 12 - r * 0.32, r * 0.5, r * 0.46, 12), fill=q[0])
            p.d.point((int(12 - r * 0.3), int(12 - r * 0.4)), fill=5)
            b.add(f"BALL{g}{k}", p.im, 12, 12, 4)
        for k, keep in enumerate((2, 4)):
            p = Pic(24, 24)
            p.pat(ellipse(12, 12, 4.6, 4.6, 14), q[1], keep)
            b.add(f"ECHO{g}{k}", p.im, 12, 12, 2)
    p = Pic(24, 12)
    p.pat(ellipse(12, 6, 4.6, 2.2, 12), 6)
    b.add("SHADE", p.im, 12, 6, 2)
    for k, (r, c) in enumerate(((13, 5), (11, 7), (8, 7))):    # 打った星
        p = Pic(40, 40)
        pts = []
        for j in range(14):
            a, q = 0.3 + j * math.pi / 7, r if j % 2 == 0 else r * 0.5
            pts.append((20 + q * math.cos(a), 20 + q * math.sin(a)))
        p.d.polygon(pts, fill=c, outline=6)
        b.add(f"STAR{k}", p.im, 20, 20, 1)
    for n, s, c, sc in (("GOOD", "GOOD", 5, 1), ("LATE", "LATE", 7, 1), ("MISS", "MISS", 5, 2)):
        t = text_pic(s, c, sc)
        b.add(n, t, t.width / 2, t.height, 1)
    for g in (0, 1):
        for m in ("ok", "good", "miss", "fire"):
            im, _ = trooper.face(g, m, 11)
            b.add(f"FACE{g}{m.upper()}", im, 0, 0, 1)
    bg = r_background()
    b.add("WIN", bg.crop((0, 22, 32, 46)), 0, 0, 1, solid=True)
    info["rally"] = o.bank(P, b, bg)
    for n, gl in (("r1_tab", False), ("r1_tabg", True)):
        info["rally"] += o.tab(n, r_tab(gl))
    ys = [y for y in range(R_WALL, R_PANEL, 6)]
    o.arr("uint16_t", "r1_pool", [rgb12(r_pool(y, ph)) for ph in range(R_NPH) for y in ys], f"[{R_NPH}][{len(ys)}]")
    ya, yb = R_CAM.p(0, 0, 4 * R_DZ)[1], R_CAM.p(0, 0, 0)[1]
    cell = []
    for lv in range(4):                                     # 升は拍の頭で少し光る
        for y in ys:
            w = max(0.0, 1 - abs((y - (ya + yb) / 2) / (yb - ya)) * 1.1)
            cell.append(rgb12(mix(mix((34, 34, 51), (51, 51, 85), w), (170, 187, 221), 0.07 * lv)))
    o.arr("uint16_t", "r1_cell", cell, f"[4][{len(ys)}]")
    o.define("R1_NROW", len(ys))
    o.define("R1_ROW0", R_WALL)
    # 人物の立つ所：奥行き 0〜32 → 真ん中からの横、足の行、大きさ
    man = []
    for z, s in zip(zs, size):
        x, y = R_CAM.p(R_PX, 0, z)
        man += [fac(x - 128), fac(y) + 2, s]
    o.arr("uint8_t", "r1_man", man, "[33][3]")
    # 玉：音の段 × 弾みの 0〜32（1 弾み）→ 横の倍率（(U−12288)×k÷65536 が画素。U は 1 小節 24576）、行
    ball, sh = [], []
    for k in range(4):
        z = R_DZ * (k + 0.5)
        for j in range(33):
            y = 3.0 + 13 * math.sin(math.pi * j / 32)
            sc = R_CAM.f / R_CAM.depth(y, z)
            ball += [fac(R_PX / 12288 * sc * 65536), fac(R_CAM.p(0, y, z)[1])]
        sh.append(fac(R_CAM.p(0, 0, z)[1]))
    o.arr("int16_t", "r1_ball", ball, "[4][33][2]")
    o.arr("uint8_t", "r1_shade", sh)
    # 升 32 個：行ごとの塗りの命令（AMOVE と AFRCT。6 語）と、外形（左・上・右・下、行の数）
    at, cmd, bx = [], [], []
    for k in range(4):
        for i in range(8):
            m = Image.new("L", (W, H), 0)
            ImageDraw.Draw(m).polygon(r_cell(i, k), fill=1)
            a = np.array(m)
            ys_, xs_ = np.nonzero(a.any(1))[0], np.nonzero(a.any(0))[0]
            at.append(len(cmd))
            for y in ys_:
                q = np.nonzero(a[y])[0]
                cmd += [0x8000, q[0], -int(y) & 0xFFFF, 0xC000, q[-1], -int(y) & 0xFFFF]
            bx += [xs_[0], ys_[0], xs_[-1], ys_[-1], len(ys_)]
    o.arr("uint16_t", "r1_cellat", at, "[32]")
    o.arr("uint16_t", "r1_cellcmd", cmd)
    o.arr("uint8_t", "r1_cellbox", bx, "[32][5]")
    # 針：強さ 0〜31 → 針の先（計りの左からの x、行）。根元は軸の近く
    nd = []
    for lv in range(32):
        a = math.radians(-44 + 84 * lv / 31)
        nd += [fac(32 + 14 * math.sin(a)), min(H - 9, fac(H + 8 - 14 * math.cos(a))), fac(32 + 37 * math.sin(a)), fac(H + 8 - 37 * math.cos(a))]
    o.arr("uint8_t", "r1_needle", nd, "[32][4]")


# ---------------------------------------------------------------- 2 章：潜る × 波形の編集
# 上の歯（左の席の音）が岩の天井、下の歯（右の席の音）が池の底。前の人が録音の頭、後ろの人が再生の頭で、間はちょうど
# 1 小節（160 画素）。地の写しの行 0〜161 は、横に 256 画素で一回りする輪：機械が右の端に新しい列を足していく
D2_TOP, D2_BOT, D2_PLAY, D2_REC = 16, 162, 72, 232
D2_ROWS = list(range(D2_TOP, D2_BOT - 4, 5))
D2_NPH = 64
D2_WATER = [(0, 2, 3), (0, 2, 4), (0, 3, 4), (0, 3, 5), (0, 4, 5), (0, 4, 6), (0, 4, 6), (0, 3, 6), (0, 3, 5), (0, 2, 5), (0, 2, 4),
            (0, 1, 3), (0, 1, 2)]


def d2_v(y):
    v = (y - D2_TOP) / (D2_BOT - D2_TOP)
    return v, 1 - abs(v - 0.5) * 2                          # 真ん中が 1


def d2_up(y, ph):
    """水の揺らぎ：この行を 1 段明るくするか"""
    a = 2 * math.pi * ph / D2_NPH
    return (0.5 + 0.5 * math.sin(y * 0.16 + 2 * a) * math.sin(y * 0.05 - a)) * d2_v(y)[1] > 0.42


def d2_water(y, ph):
    lv = D2_WATER[min(len(D2_WATER) - 1, int(d2_v(y)[0] * len(D2_WATER)))]
    up = 1 if d2_up(y, ph) else 0
    return tuple(17 * (c + (up if i else 0)) for i, c in enumerate(lv))


def d2_tip(y):
    v, mid = d2_v(y)
    if v < 0.5:
        return ramp([(0, (119, 51, 34)), (0.2, (187, 85, 34)), (0.5, (238, 153, 68)), (1, (255, 221, 153))], mid)
    return ramp([(0, (34, 119, 17)), (0.2, (85, 187, 17)), (0.5, (153, 238, 34)), (1, (238, 255, 136))], mid)


def d2_tab():
    t = Tab()
    for i, c in {0: (10, 18, 26), 1: (90, 120, 130), 2: (150, 190, 190), 3: (40, 60, 70), 4: (90, 150, 160), 5: (255, 255, 255),
                 6: (0, 6, 12), 7: (255, 200, 90), 15: (255, 255, 255)}.items():
        t.top[i] = rgb12(c)
    for y in D2_ROWS:
        v, mid = d2_v(y)
        t.set(y, 0, d2_water(y, 0), "water")
        t.set(y, 1, mix(d2_tip(y), (51, 17, 34) if v < 0.5 else (0, 51, 34), 0.5))
        t.set(y, 2, d2_tip(y), "tip")
        t.set(y, 3, mix((30, 92, 108), (70, 160, 160), mid))
    t.set(D2_TOP, 15, SKIN)
    for i, c in {0: (6, 12, 20), 1: (120, 160, 120), 2: (170, 204, 136), 3: (44, 66, 76), 15: (255, 255, 255)}.items():
        t.set(D2_BOT, i, c)
    return t


def d2_column(kind):
    """右の端に足す 1 語（4 画素）の列：0〜3 水だけ（粒の置き方が違う）、4 拍の目盛り、5 小節の線"""
    p = Pic(4, D2_BOT, 0)
    d = p.d
    for y in (D2_TOP - 1, D2_TOP + 1, D2_BOT - 2):
        d.line([(0, y), (3, y)], fill=1)
    if 0 < kind < 4:
        rng = random.Random(20 + kind)
        for _ in range(2):
            d.point((rng.randrange(4), rng.randrange(D2_TOP + 22, D2_BOT - 22)), fill=3 if rng.random() < 0.7 else 4)
    if kind == 4:
        d.line([(0, D2_TOP - 5), (0, D2_TOP - 2)], fill=1)
    if kind == 5:
        d.line([(0, D2_TOP - 10), (0, D2_TOP - 2)], fill=5)
        for y in range(D2_TOP + 4, D2_BOT - 4, 4):
            d.point((0, y), fill=4)
    return p.im


def d2_background():
    """始めの 1 枚：何も呼ばれていない録音（低い波形）と、下の帯の枠"""
    p = Pic(fill=0)
    d = p.d
    rng = random.Random(4)
    for w in range(64):
        k = 5 if w % 40 == 18 else 4 if w % 5 == 3 else rng.randrange(4)
        p.im.paste(d2_column(k), (4 * w, 0))
    for x in range(W):
        a = 2 * math.pi * x / W
        for top in (1, 0):
            h = 13 + (3 if top else 4) * math.sin(a * 2 + top) + 2 * math.sin(a * 7 + 2 * top) - rng.randrange(6)
            for hh, c in ((h, 1), (h * 0.5, 2)):
                d.line([(x, D2_TOP), (x, D2_TOP + hh)] if top else [(x, D2_BOT - 1 - hh), (x, D2_BOT - 1)], fill=c)
    d.rectangle([0, D2_BOT, W, H], fill=0)
    d.line([(0, D2_BOT), (W, D2_BOT)], fill=3)
    return p.im


def dive(o, info):
    P = "D2"
    b = Bank("dive")
    for g in (0, 1):
        for k, (h, tilt) in enumerate(((36, 1), (47, 2))):     # 前（遠い）と後ろ（近い）
            for pose, sh in (("Y", 4), ("U", tilt), ("N", tilt)):
                im, _ = trooper.sprite(pose, "side", g, h, True)
                b.add(f"MAN{g}{k}{pose}", im, im.width / 2, im.height / 2, sh)
        im, _ = trooper.sprite("G", "side", g, 37, True)
        for q in range(4):                                  # 外して回る
            r = im.rotate(-90 * q, expand=True)
            b.add(f"HURT{g}{q}", r, r.width / 2, r.height / 2, 1)
        c = trooper.SH[g]
        for k, r in enumerate((4.3, 5.1)):                  # 門の中の玉
            p = Pic(16, 16)
            p.d.polygon(ellipse(8, 8, r + 1.4, r + 1.4, 20), fill=6)
            p.d.polygon(ellipse(8, 8, r, r, 20), fill=c[1])
            p.d.polygon(ellipse(7, 7, r * 0.5, r * 0.5, 10), fill=5)
            b.add(f"PEARL{g}{k}", p.im, 8, 8, 1)
    p = Pic(92, 48)                                         # 灯の光（水に足す）
    p.pat([(0, 24), (84, 2), (91, 24), (84, 46)], 3, 4)
    p.pat([(0, 24), (46, 14), (50, 24), (46, 34)], 3, 2)
    b.add("BEAM", p.im, 0, 24, 1, glow=True)
    for k, (r, c) in enumerate(((12, 5), (10, 7), (7, 7))):    # 書く・抜くの星
        p = Pic(32, 32)
        pts = []
        for j in range(14):
            a, q = 0.3 + j * math.pi / 7, r if j % 2 == 0 else r * 0.5
            pts.append((16 + q * math.cos(a), 16 + q * math.sin(a)))
        p.d.polygon(pts, fill=c, outline=6)
        b.add(f"STAR{k}", p.im, 16, 16, 1)
    for n, s, c, sc in (("GOOD", "GOOD", 7, 1), ("LATE", "LATE", 7, 1), ("MISS", "MISS", 5, 2)):
        t = text_pic(s, c, sc)
        b.add(n, t, t.width / 2, t.height, 1)
    for k, (r, c) in enumerate(((1.3, 4), (2.2, 4), (3.0, 3))):    # 泡
        p = Pic(8, 8)
        p.d.polygon(ellipse(3.5, 3.5, r, r, 8), outline=c)
        b.add(f"BUB{k}", p.im, 4, 4, 1)
    for g in (0, 1):                                        # 再生と録音の頭の目印（帯の黒に足す）
        p = Pic(9, 6)
        for y, q in enumerate((4, 4, 3, 2, 1, 0)):
            p.d.line([(4 - q, y), (4 + q, y)], fill=trooper.SH[g][0])
        b.add(f"HEAD{g}", p.im, 4, 0, 4, glow=True)
    for n in "LR":
        b.add("CH" + n, text_pic(n, 6, 1, None), 0, 0, 4)
    for g in (0, 1):
        for m in ("ok", "good", "miss", "fire"):
            im, _ = trooper.face(g, m, 13)
            b.add(f"FACE{g}{m.upper()}", im, 0, 0, 1)
    for k in range(6):
        b.add(f"COL{k}", d2_column(k), 0, 0, 1, solid=True)
    info["dive"] = o.bank(P, b, d2_background())
    info["dive"] += o.tab("d2_tab", d2_tab())
    n = len(D2_ROWS)
    o.define("D2_NROW", n)
    o.define("D2_NPH", D2_NPH)
    o.arr("uint16_t", "d2_watert", [rgb12(d2_water(y, ph)) for ph in range(D2_NPH) for y in D2_ROWS], f"[{D2_NPH}][{n}]")
    o.arr("uint16_t", "d2_tipt", [rgb12(mix(d2_tip(y), (255, 255, 255), 0.09 * lv)) for lv in range(4) for y in D2_ROWS], f"[4][{n}]")
    rng = random.Random(7)                                  # 何も鳴らないときの波形：上と下の歯の長さ（256 画素で一回り）
    land = []
    for x in range(W):
        a = 2 * math.pi * x / W
        land += [fac(15 + 4 * math.sin(a) + 2 * math.sin(3 * a) - rng.randrange(7)), fac(16 + 4 * math.sin(a + 2.2) + 2 * math.sin(3 * a + 1.2) - rng.randrange(7))]
    o.arr("uint8_t", "d2_land", [max(3, v) for v in land], "[256][2]")
    # 呼んだ音の歯：打ってから何画素目かの、閉じ方（256 で門のすき間まで）
    o.arr("uint16_t", "d2_env", [round(256 * math.exp(-max(0, j - 1) / 6.5)) for j in range(18)])


def drive(o, info):
    import scene_drive                                      # 3 章：走る道 × 打ち込みの機械（別のファイル）
    scene_drive.S.CHAR_ROM = CHAR_ROM
    scene_drive.drive(o, info)


def clash(o, info):
    import scene_clash                                      # 4 章：対決 × 音の計り（別のファイル）
    scene_clash.S.CHAR_ROM = CHAR_ROM
    scene_clash.clash(o, info)


def wild(o, info):
    import scene_range                                      # 6 章：荒れ地を飛ぶ × 周波数の山並み（別のファイル）
    scene_range.S.CHAR_ROM = CHAR_ROM
    scene_range.range6(o, info)


def ending(o, info):
    import scene_tape                                       # 7 章：成績の画面 × 録音の機械（別のファイル）
    scene_tape.S.CHAR_ROM = CHAR_ROM
    scene_tape.tape(o, info)


SCENES = (rally, dive, drive, clash, wild, ending)


def generate(out_dir=None, char_rom=None, verbose=False):
    global CHAR_ROM
    CHAR_ROM = char_rom or CHAR_ROM
    out_dir = out_dir or os.path.join(HERE, "build")
    o, info = Out(), {}
    pal = []
    for k in range(4):
        pal += [rgb12(c) for c in SEAT_RGB[k]]
    o.arr("uint16_t", "sc_seat", pal, "[4][4]")
    for f in SCENES:
        f(o, info)
    o.h.append("#endif")
    for name, ls in (("scene_data.h", o.h), ("scene_data.c", o.c)):
        with open(os.path.join(out_dir, name), "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(ls) + "\n")
    if verbose:
        for k, v in info.items():
            print(k, "描く物 %d 語（置き場 %d 行）、色の表（語、割込み）" % v[:2], v[2:])
    return info


if __name__ == "__main__":
    import build
    root = build.find_root()
    generate(sys.argv[1] if len(sys.argv) > 1 else None, build.char_rom(root), True)
