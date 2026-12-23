"""4 章の場面「対決 × 音の計り」の絵と表（README.md §06「場面」、DR-029）。scenes.py が呼ぶ。

鉄の広間で 2 人が向かい合う。床だけが奥行きのある画で、ほかは平らなドット絵。奥の街並みは音の帯の柱で、機械が動いている間に、
高さが替わった所だけ ROM の街の模様から写す。床への映り込みは地の絵に焼いておく：床の番号は 0〜3 だけにし、映り込みは
左の人が 8、右の人が 12 を足した番号にして、足もとより下の行の色の表で色を決める（そこには人物の絵がかからない）。
弾の道、受けたときの盾・波紋・火花は、位相ごとの表と ACRTC の線の命令の列にしておく。
"""
import math
import random

import numpy as np
from PIL import Image

import scenes as S
import trooper
from scene_drive import chain
from scenes import H, W, Bank, Cam, Pic, Tab, ellipse, fac, mix, ramp, rgb12, text_pic

HUD, HZ, FOOT, STRIP = 20, 89, 142, 178
CITY = 46                                                   # 柱のいちばん高い所（行の数）
CAM = Cam(36, -145, 3, 200, 128, 100)
MANX, MANH = 52, 80                                         # 左の人の真ん中（右は鏡）、背の高さ
SHOTX, HITX, SHOTY = 90, 170, 91                            # 弾の出る所と、受ける所（左から右へ飛ぶとき）
GX, GY = 178, 101                                           # 盾の真ん中（右の人が受けるとき）
SHAPE = ("octa", "cube", "tetra", "hex")
NFX = 12                                                    # 受けたときの絵の段（2 フレームずつ）


def pj(x, y, z):
    return CAM.p(x, y, z)


# ---------------------------------------------------------------- 弾（音の 4 つの形の立体）
def solid(kind, r):
    if kind == "cube":
        v = np.array([[x, y, z] for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)], float) * r * 0.66
        f = [(0, 1, 3, 2), (4, 5, 7, 6), (0, 1, 5, 4), (2, 3, 7, 6), (0, 2, 6, 4), (1, 3, 7, 5)]
    elif kind == "octa":
        v = np.array([[r, 0, 0], [-r, 0, 0], [0, r * 1.15, 0], [0, -r * 1.15, 0], [0, 0, r], [0, 0, -r]], float)
        f = [(a, b, c) for a in (0, 1) for b in (2, 3) for c in (4, 5)]
    elif kind == "tetra":
        v = np.array([[1, 1, 1], [1, -1, -1], [-1, 1, -1], [-1, -1, 1]], float) * r * 0.74
        f = [(0, 1, 2), (0, 1, 3), (0, 2, 3), (1, 2, 3)]
    else:                                                   # 六角の両錐
        v = [[0, r * 1.3, 0], [0, -r * 1.3, 0]] + [[r * 0.8 * math.cos(k * math.pi / 3), 0, r * 0.8 * math.sin(k * math.pi / 3)] for k in range(6)]
        v = np.array(v, float)
        f = [(0, 2 + k, 2 + (k + 1) % 6) for k in range(6)] + [(1, 2 + k, 2 + (k + 1) % 6) for k in range(6)]
    return v, f


def bullet(kind, r, a, g):
    p = Pic(28, 28)
    v, fs = solid(kind, r)
    ca, sa, cb, sb = math.cos(a), math.sin(a), math.cos(0.5 + a * 0.7), math.sin(0.5 + a * 0.7)
    v = v @ np.array([[ca, 0, sa], [0, 1, 0], [-sa, 0, ca]]).T @ np.array([[1, 0, 0], [0, cb, -sb], [0, sb, cb]]).T
    q = []
    for f in fs:
        n = np.cross(v[f[1]] - v[f[0]], v[f[2]] - v[f[0]])
        n = n / np.linalg.norm(n)
        if np.dot(n, v[list(f)].mean(0)) < 0:
            n = -n
        if n[2] < 0:                                        # 手前（z が負）の面だけ
            s = float(np.dot(n, np.array([-0.5, 0.7, -0.5])))
            q.append(([(14 + v[i][0], 14 - v[i][1]) for i in f], g[0] if s > 0.62 else g[1] if s > 0.05 else g[2]))
    for pts, _c in q:                                       # 縁
        for dx, dy in ((-1, 0), (1, 0), (0, -1), (0, 1)):
            p.d.polygon([(x + dx, y + dy) for x, y in pts], fill=6)
    for pts, c in q:
        p.d.polygon(pts, fill=c)
    return p.im


def icon(kind, c, hollow=False, bg=0):
    """下の帯の升に入れる形（11×9）"""
    p = Pic(12, 9, bg)
    pts = {"octa": [(5, 0), (9, 4), (5, 8), (1, 4)], "cube": [(1, 1), (8, 1), (8, 7), (1, 7)], "tetra": [(5, 0), (9, 8), (1, 8)],
           "hex": [(3, 0), (7, 0), (9, 4), (7, 8), (3, 8), (1, 4)]}[kind]
    p.d.polygon(pts, fill=None if hollow else c, outline=c)
    return p.im


# ---------------------------------------------------------------- 動かない絵
def city():
    """柱の模様：8 本ぶん（64 画素）を街の幅に繰り返す。いちばん高い柱の、上から下まで"""
    p = Pic(64, CITY, 0)
    for i in range(8):
        x = i * 8
        p.d.rectangle([x, 0, x + 6, CITY], fill=1)
        for y in range(2, CITY - 2, 4):
            for wx in (x + 1, x + 3, x + 5):
                if (wx * 7 + y * 3 + i * 5) % 7 < 3:
                    p.d.point((wx, y), fill=3)
    p.pat([(0, CITY - 5), (64, CITY - 5), (64, CITY), (0, CITY)], 2, 4)
    return p.im


def background():
    p = Pic(fill=0)
    d = p.d
    rng = random.Random(21)
    for tx in (18, 84, 150, 226):                           # 煙（柱の届かない行に）
        for j in range(5):
            cx, cy, r = tx + j * 6 + rng.randint(-1, 2), 40 - j * 5, 3 + j * 1.6
            p.pat(ellipse(cx, cy, r * 1.3, r * 0.7, 12), 2, 2 if j < 2 else 4)
    d.rectangle([0, HZ - CITY - 3, W, H], fill=0)
    for z in list(range(-60, 120, 16)) + list(range(120, 700, 50)):     # 床の継ぎ目
        a = pj(0, 0, z)[1]
        if a > HZ:
            d.line([(0, a), (W, a)], fill=2)
    for x in range(-420, 421, 35):
        d.line([pj(x, 0, -80), pj(x, 0, 900)], fill=2)
    for r in (64, 68, 26):                                  # 輪
        q = [pj(r * math.cos(a), 0, r * math.sin(a) + 6) for a in np.linspace(0, 2 * math.pi, 72)]
        d.line(q, fill=1)
    for k in range(32):
        a = k * math.pi / 16
        r0 = 60 if k % 2 else 55
        d.line([pj(r0 * math.cos(a), 0, r0 * math.sin(a) + 6), pj(64 * math.cos(a), 0, 64 * math.sin(a) + 6)], fill=1)
    for x in (MANX, W - MANX):
        p.pat(ellipse(x, FOOT - 1, 27, 5, 24), 6)
    a = np.array(p.im)
    for g in (0, 1):                                        # 映り込み
        im, _ = trooper.sprite("E", "side", g, MANH, g == 0)
        s = np.array(im)
        x0 = fac((MANX if g == 0 else W - MANX) - im.width / 2)
        for k in range(STRIP - FOOT - 1):
            y = FOOT + 1 + k
            row = s[max(0, s.shape[0] - 2 - k)]
            for x in range(s.shape[1]):
                if row[x] != 255 and (x + y) % 2 == 0 and a[y, x0 + x] < 4:
                    a[y, x0 + x] |= 12 if g else 8
        a[FOOT + 1:STRIP][a[FOOT + 1:STRIP] == 6] = 4       # 影は番号 4 に（6 は人物の縁のまま）
    p.im = Image.fromarray(a)
    d = S.ImageDraw.Draw(p.im)
    # 上の帯：体力の計りの枠と、小節の札
    d.rectangle([0, 0, W, HUD - 1], fill=0)
    d.line([(0, HUD - 1), (W, HUD - 1)], fill=3)
    for x in (22, 146):
        d.rectangle([x - 2, 3, x + 87, 14], fill=1)
        d.rectangle([x - 1, 4, x + 86, 13], fill=6)
    q = [(114, 2), (141, 2), (145, 9), (141, 16), (114, 16), (110, 9)]
    d.polygon(q, fill=6, outline=7)
    # 下の帯：8 つのステップ
    d.rectangle([0, STRIP, W, H], fill=0)
    d.line([(0, STRIP), (W, STRIP)], fill=1)
    for i in range(8):
        d.rectangle([32 + i * 24, STRIP + 2, 50 + i * 24, H - 2], outline=2)
    return p.im


# ---------------------------------------------------------------- 色の表
SKY = [(0, (8, 6, 20)), (0.45, (34, 12, 40)), (0.75, (96, 26, 40)), (0.92, (196, 70, 38)), (1.0, (255, 170, 80))]
SKYR = list(range(HUD, HZ - 2, 5))
FLR = [89, 92, 95, 99, 104, 110, 117, 124, 131, 138, 145, 153, 161, 169]


def sky(y, lv):
    v = (y - HUD) / (HZ - HUD)
    return mix(ramp(SKY, v), (255, 240, 200), lv / 3 * (0.3 + 0.35 * v))


def floor(y, lv):
    v = (y - HZ) / (STRIP - HZ)
    return mix(ramp([(0, (150, 60, 40)), (0.12, (70, 30, 34)), (0.5, (30, 16, 26)), (1, (14, 10, 16))], v), (255, 50, 40), lv / 3 * 0.55)


def ring(y, lit):
    v = (y - HZ) / (STRIP - HZ)
    return (187, 255, 102) if lit else mix((102, 187, 34), (51, 136, 17), v)


def table():
    t = Tab()
    for i, c in {0: (22, 22, 30), 1: (190, 190, 205), 2: (44, 40, 54), 3: (90, 90, 110), 4: (255, 40, 30), 5: (255, 255, 255), 6: (0, 0, 0),
                 7: (255, 204, 68), 15: (255, 255, 255)}.items():
        t.top[i] = rgb12(c)
    for y in SKYR:
        v = (y - HUD) / (HZ - HUD)
        t.set(y, 0, sky(y, 0), "sky")
        t.set(y, 1, mix((46, 16, 34), (14, 6, 12), v * 1.1))
        t.set(y, 2, mix((62, 26, 44), (255, 150, 80), v ** 2.2))
    t.set(HUD, 3, (255, 190, 90))
    t.set(HUD, 15, S.SKIN)
    for y in FLR:
        v = (y - HZ) / (STRIP - HZ)
        t.set(y, 0, floor(y, 0), "floor")
        t.set(y, 1, ring(y, 0), "ring")
        t.set(y, 2, mix((120, 50, 40), (46, 28, 36), v ** 0.6))
    t.set(FLR[4], 3, (187, 255, 136), "scope")
    for i in range(8, 16):                                  # 足もとより下：映り込み
        t.set(FOOT + 1, i, 0, "mirror")
    t.set(FLR[9], 4, (6, 4, 8))
    for i, c in {0: (12, 10, 16), 1: (76, 72, 92), 2: (44, 42, 56), 3: (200, 190, 220)}.items():
        t.set(STRIP - 1, i, c, "edge" if i == 3 else None)
    for i in (9, 10, 13, 14):
        t.set(STRIP + 1, i, 0, "icon")
    return t


# ---------------------------------------------------------------- 受けたときの絵：盾、波紋、火花（右の人が受ける）
def guard(step, flip):
    """→ 3 つの組（盾の線、波紋、火花）の命令の列"""
    out = [[], [], []]
    fx = (lambda x: 255 - x) if flip else (lambda x: x)
    u = step / NFX

    def add(k, pts):
        chain([(fx(x), y) for x, y in pts], out[k])
    if step < 9:                                            # 盾：左に膨らむ弧を 2 本
        for r in (27, 23) if step < 7 else (27,):
            add(0, [(GX - r * math.cos(a) * 0.72, GY + 1.3 * r * math.sin(a)) for a in np.linspace(-1.15, 1.15, 11)])
    for lag in (0, 2):                                      # 波紋：縦に長い楕円
        w = step - lag
        if 0 <= w < 8:
            r = 5 + 4.4 * w
            q = [(HITX + 0.24 * r * math.cos(a), GY + r * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 17)]
            if w < 4:
                add(1, q)
            else:
                for i in range(0, 16, 2):
                    add(1, q[i:i + 2])
    rng = random.Random(9)
    for _ in range(12):                                     # 火花
        a, v = rng.uniform(1.75, 4.55), rng.uniform(34, 74)
        g = 30 * u * u
        p0, p1 = v * max(0.0, u - 0.14), v * u
        if step < 10 and v * u > 3:
            add(2, [(HITX + p0 * math.cos(a), GY - p0 * math.sin(a) + g * 0.8), (HITX + p1 * math.cos(a), GY - p1 * math.sin(a) + g)])
    return out


def bound(w):
    """命令の列の外形（x0, y0, x1, y1）。空なら右が左より小さい"""
    xs, ys, i = [], [], 0
    while i < len(w):
        n = w[i + 4]
        q = [w[i + 1], w[i + 2]] + w[i + 5:i + 5 + 2 * n]
        xs += q[0::2]
        ys += [-v & 0xFFFF for v in q[1::2]]
        i += 5 + 2 * n
    return [min(xs), min(ys), max(xs), max(ys)] if xs else [255, 255, 0, 0]


def clash(o, info):
    P = "C4"
    b = Bank("clash")
    for g in (0, 1):
        for k, pose in enumerate("EFG"):
            im, _ = trooper.sprite(pose, "side", g, MANH, g == 0)
            b.add(f"MAN{g}{k}", im, im.width / 2, im.height - 1, 1)
        im, _ = trooper.sprite("E", "side", g, MANH, g == 0)      # 撃ったときの残像：地の番号に 8（右は 12）を足す網目
        q = np.array(im)
        yy, xx = np.mgrid[0:q.shape[0], 0:q.shape[1]]
        back = xx > im.width / 2 - 4 if g else xx < im.width / 2 + 4     # 前の半分は体に隠れる
        p = Image.fromarray(np.where((q != 255) & back & ((xx + yy) % 2 == 0), 12 if g else 8, 255).astype(np.uint8))
        b.add(f"ECHO{g}", p, im.width / 2, im.height - 1, 1, glow=True)
        for k, s in enumerate(SHAPE):
            for q in range(3):
                b.add(f"SHOT{g}{k}{q}", bullet(s, 6.2, q * (0.52 if s in ("octa", "cube") else 0.7), (NE, FA)[g]), 14, 14, 2)
    b.add("CITY", city(), 0, 0, 1, solid=True)
    for k, (r, c) in enumerate(((16, 5), (13, 7), (8, 7))):    # 撃つ・当たる星
        p = Pic(48, 48)
        pts = []
        for j in range(16):
            a, q = 0.3 + j * math.pi / 8, r if j % 2 == 0 else r * 0.48
            pts.append((24 + q * math.cos(a), 24 + q * math.sin(a)))
        p.d.polygon(pts, fill=c, outline=6)
        b.add(f"STAR{k}", p.im, 24, 24, 1)
    for n, s, c, sc in (("GOOD", "GUARD", 7, 1), ("LATE", "LATE", 7, 1), ("MISS", "MISS", 5, 2)):
        t = text_pic(s, c, sc)
        b.add(n, t, t.width / 2, t.height, 1)
    for g in (0, 1):
        for m in ("ok", "good", "miss", "fire"):
            im, _ = trooper.face(g, m, 13)
            b.add(f"FACE{g}{m.upper()}", im, 0, 0, 1)
    for k, s in enumerate(SHAPE):                           # 升の形：塗り（左、右、遅れ）と、待っている輪郭（左、右）
        for q, (c, h) in enumerate(((9, False), (13, False), (7, False), (10, True), (14, True))):
            b.add(f"ICON{k}{q}", icon(s, c, h), 0, 0, 1, solid=True)
    p = Pic(12, 9, 0)
    for w in (0, 1):
        p.d.line([(1 + w, 0), (8 + w, 8)], fill=5)
        p.d.line([(8 + w, 0), (1 + w, 8)], fill=5)
    b.add("ICONX", p.im, 0, 0, 1, solid=True)
    info["clash"] = o.bank(P, b, background())
    info["clash"] += o.tab("c4_tab", table())
    o.define("C4_NSKY", len(SKYR))
    o.define("C4_NFLR", len(FLR))
    o.arr("uint16_t", "c4_skyt", [rgb12(sky(y, lv)) for lv in range(4) for y in SKYR], f"[4][{len(SKYR)}]")
    o.arr("uint16_t", "c4_flrt", [rgb12(floor(y, lv)) for lv in range(4) for y in FLR], f"[4][{len(FLR)}]")
    o.arr("uint16_t", "c4_ringt", [rgb12(ring(y, lit)) for lit in (0, 1) for y in FLR], f"[2][{len(FLR)}]")
    pa = []                                                 # 弾の道：撃ってから 0〜267（240 で受ける所、その先は体へ）
    for q in range(268):
        u = q / 240
        pa += [fac(SHOTX + (HITX - SHOTX) * u), fac(SHOTY + (GY - SHOTY) * u - 27 * 4 * u * (1 - u) if u < 1 else GY + 20 * (u - 1))]
    o.arr("uint8_t", "c4_path", pa, "[268][2]")
    o.arr("uint8_t", "c4_hmap", [min(CITY, fac(CITY * (v / 27) ** 0.85)) for v in range(28)])     # 見える音の 0〜27 行 → 柱の行
    rng = random.Random(12)                                 # 何も鳴らないときの街の形
    o.arr("uint8_t", "c4_town", [6 + rng.randrange(7) + (4 if i % 5 == 2 else 0) for i in range(32)])
    at, cmd, box = [], [], []
    for flip in (0, 1):
        for st in range(NFX):
            g3 = guard(st, flip)
            for q in g3:
                at.append(len(cmd))
                cmd += q
            box += bound(g3[0] + g3[1]) + bound(g3[2])
    o.arr("uint8_t", "c4_fxb", box, f"[{2 * NFX}][8]")
    o.define("C4_NFX", NFX)
    at.append(len(cmd))
    o.arr("uint16_t", "c4_fxat", at)
    o.arr("uint16_t", "c4_fx", cmd)
    c, r = pj(0, 0, 6), pj(24, 0, 6)
    for n, v in (("HZ", HZ), ("CITYH", CITY), ("FOOT", FOOT), ("STRIPY", STRIP), ("MANX", MANX), ("SHOTX", SHOTX), ("SHOTY", SHOTY), ("GY", GY)):
        o.define("C4_" + n, v)
    o.define("C4_SCX", fac(c[0]))
    o.define("C4_SCY", fac(c[1]))
    o.define("C4_SRX", fac(r[0] - c[0]))
    o.define("C4_SRY", fac((pj(0, 0, -16)[1] - pj(0, 0, 28)[1]) / 2))
    info["clash fx"] = (max(y - x for x, y in zip(at, at[1:])), len(cmd))


NE, FA = (8, 9, 10), (12, 13, 14)
