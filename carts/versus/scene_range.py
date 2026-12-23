"""6 章の場面「荒れ地を飛ぶ × 周波数の山並み」の絵と表（README.md §06「場面」、DR-029）。scenes.py が呼ぶ。

目は高さ 15 で水平に前を見る（焦点 170、地平は行 70）。横は音の高さで、下の目盛り（50 Hz〜10 kHz）から 8 本の線が地平へ延びる。
前を飛ぶ機械（呼ぶ席）が打つと、地平に山が立ち、頂に怪物が乗って、1 小節（奥行き 120）で手前の機械（返す席）に届く。
山は大きさ 9 つの絵で、遠さと音の大きさのどちらも、小さい絵を選ぶことで見せる（掛け算の要る面の計算をしない）。
地面の縞は 3 章と同じく、色の表の割込みの行を曲の位置で動かす。色は番号 8〜10 が手前の席、12〜14 が奥の席。
"""
import math
import random

import numpy as np
from PIL import Image

import scene_drive as R3
import scenes as S
import trooper
from scenes import H, W, Bank, Pic, Tab, ellipse, fac, mix, ramp, rgb12, text_pic

F, HOR, ZN, ZF = 170.0, 70, 28.0, 148.0
HUD, TOP, DASH = 16, 62, 166                                # 上の帯の下、毎回写す所の頭、下の目盛りの頭
GND = 92.0                                                  # 手前（ZN）の地面が地平から下へ何行か
EYE = GND * ZN / F
ALT = 4.4                                                   # 機械の高さ
SEG = 7.5
NSTR, YSTR = 30, 97                                         # 縞の位相の数、ここから下が動く縞
MH = (44, 33, 25, 19, 14, 10, 8, 6, 4)                      # 山の高さ（画素）。終わりの 2 つは小さい音の山が遠くにあるとき
OH = (36, 27, 20, 15, 11, 8)                                # 怪物の高さ
SUMMIT = 41.0                                               # 手前に来た山の高さ（画素）
NE, FA = (8, 9, 10), (12, 13, 14)
MOON = (196, 40, 21)
AXIS = ("50", "100", "200", "500", "1K", "2K", "5K", "10K")


def pr(x, y, z):
    return 128 + F * x / z, HOR + F * (EYE - y) / z


# ---------------------------------------------------------------- 山
def mountain(h):
    """高さ h の山の絵：左から光が当たる面、陰の面、尾根、等高線。→（絵、麓の真ん中の x、麓の行）"""
    k = h
    n = int(h * 1.9) + 8
    p = Pic(n, int(h * 1.16) + 6)
    cx, by = n / 2, h + 2.0

    def q(x, y):
        return cx + x * k, by - y * k
    pk, l1, l2, bl = q(0.02, 1.0), q(-0.22, 0.70), q(-0.46, 0.36), q(-0.86, 0.0)
    r1, r2, br = q(0.20, 0.74), q(0.48, 0.40), q(0.84, 0.02)
    c1, c2, f1, f2 = q(0.06, 0.62), q(-0.10, 0.26), q(-0.34, -0.09), q(0.30, -0.10)
    d = p.d
    if h > 14:
        hull = [pk, l1, l2, bl, f1, f2, br, r2, r1]
        for dx, dy in ((-1, 0), (1, 0), (0, -1)):
            d.polygon([(x + dx, y + dy) for x, y in hull], fill=6)
    d.polygon([pk, l1, c1], fill=4)
    d.polygon([l1, l2, c2, c1], fill=3)
    d.polygon([l2, bl, f1, c2], fill=3)
    d.polygon([pk, c1, r1], fill=2)
    d.polygon([c1, c2, r2, r1], fill=2)
    d.polygon([c2, f1, f2, br, r2], fill=2)
    if h > 18:
        a, b = q(-0.36, 0.52), q(-0.20, 0.44)
        d.polygon([l1, a, b, c1], fill=4)                   # 光る面の続き
        p.pat([l2, bl, f1, c2], 2, 4)                       # 麓は暗く
        p.pat([c2, f1, f2, br, r2], 6, 4)
        e, g = q(0.34, 0.60), q(0.20, 0.30)
        d.polygon([r1, e, g, c1], fill=2)
        d.line([c1, g, q(0.42, 0.0)], fill=6)               # 陰の側の谷
        for v, (x0, x1) in ((0.30, (-0.50, 0.54)), (0.55, (-0.31, 0.36)), (0.80, (-0.14, 0.15))):     # 等高線（音の計りの目盛り）
            y = q(0, v)[1]
            for x in range(int(q(x0, 0)[0]), int(q(x1, 0)[0]) + 1):
                if x % 3 != 2:
                    yy = int(round(y + 0.05 * k * math.sin(x * 9.0 / k)))
                    if 0 <= yy < p.im.height and 0 <= x < n and p.im.getpixel((x, yy)) in (2, 3, 4):
                        p.im.putpixel((x, yy), 5 if v > 0.5 else 4)
    elif h > 9:
        d.line([pk, c1, c2], fill=4)
    return p.im, cx, by


def near(tab, v):
    return min(range(len(tab)), key=lambda i: abs(math.log(tab[i] / v)))


# ---------------------------------------------------------------- 機械（3 章の浮く二輪に翼を付けて飛ばす）
def flyer(p, z, roll, g):
    d = p.d
    parts = R3.craft_parts(roll, z)
    c, s = math.cos(roll), math.sin(roll)
    rot = np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])
    faces = []
    for v, fs, kind in parts:
        v = v + np.array([0, ALT, 0])
        cen = v.mean(0)
        for f in fs:
            q = v[list(f)]
            n = np.cross(q[1] - q[0], q[2] - q[0])
            n = n / np.linalg.norm(n)
            fc = q.mean(0)
            if np.dot(n, fc - cen) < 0:
                n = -n
            if np.dot(n, np.array([0, EYE, 0]) - fc) <= 0:
                continue
            u = float(np.dot(n, R3.LIGHT))
            faces.append((q[:, 2].mean(), q, g[0] if u > 0.72 and kind == "pod" else g[1] if u > -0.1 else g[2]))
    for w in (-1, 1):                                       # 広げた翼：上の面と、後ろの縁
        a = np.array([[2.2 * w, 1.4, 6.0], [2.2 * w, 1.4, 0.4], [5.5 * w, 2.1, -1.0], [5.5 * w, 2.1, 1.4]]) * 1.45
        a = a @ rot.T + np.array([0, 0.9 + ALT, z])
        b = np.stack([a[1], a[2], a[2] - [0, 0.7, 0], a[1] - [0, 0.9, 0]])
        faces.append((a[:, 2].mean() + 1, a, g[0] if w * roll >= 0 and w < 0 else g[1]))
        faces.append((a[:, 2].mean() + 0.9, b, g[2]))
    for _z, q, col in sorted(faces, key=lambda t: -t[0]):
        pts = [pr(*r) for r in q]
        d.polygon(pts, fill=col)
        if z < 60:
            d.line(pts + [pts[0]], fill=6)
    for sx in (-1, 1):                                      # 噴射口と炎
        q = []
        for x, y in ((-0.72, 0.36), (0.72, 0.36), (0.72, 1.72), (-0.72, 1.72)):
            x, y = (2.55 * sx + x) * 1.45, y * 1.45
            q.append(pr(x * c - y * s, 0.9 + ALT + x * s + y * c, z - 0.5))
        mx, my = (q[0][0] + q[2][0]) / 2, (q[0][1] + q[2][1]) / 2
        if z < 40:                                          # 近いときは丸い噴射口
            d.polygon(q, fill=g[2], outline=6)
            d.polygon(ellipse(mx, my, 5.2, 5.2, 12), fill=7)
            d.polygon(ellipse(mx, my, 2.2, 2.2, 8), fill=5)
        else:
            d.polygon(q, fill=7)


def rider(p, z, roll, grp, pose, h=None):
    h = h or max(11, fac(F * 6.6 / z))
    im, m = trooper.sprite(pose, "back", grp, h)
    x, y = pr(-roll * 3, 3.7 + ALT, z)
    p.im.paste(im, (fac(x - im.width / 2), fac(y) - im.height + 1), m)


# ---------------------------------------------------------------- 動かない絵
def background():
    p = Pic(fill=0)
    d = p.d
    rng = random.Random(12)
    mx, my, mr = MOON
    for _ in range(60):
        x, y = rng.randrange(W), rng.randrange(HUD + 2, HOR - 12)
        if math.hypot(x - mx, y - my) > mr + 4:
            d.point((x, y), fill=5 if rng.random() < 0.3 else 3)
    d.ellipse([mx - mr, my - mr, mx + mr, my + mr], fill=6, outline=4)      # 月：左右の広がりの計り
    for k in range(-18, 19, 3):
        d.point((mx + fac(k * 0.7), my + fac(k * 0.7)), fill=3)
        d.point((mx + fac(k * 0.7), my - fac(k * 0.7)), fill=3)
    pts = [(0, HOR)]
    for x in range(0, W + 1, 2):                            # 地平の山影
        h = 4 + 3 * math.sin(x * 0.05 + 2) + 3 * abs(math.sin(x * 0.13)) + 2 * math.sin(x * 0.31)
        pts.append((x, HOR - max(1, h)))
    d.polygon(pts + [(W, HOR)], fill=2)
    d.rectangle([0, HOR + 1, W, H], fill=0)
    for i in range(8):                                      # 音の高さの線
        x = 16 + 32 * i
        for y in range(HOR + 4, DASH):
            u = (y - HOR) / GND
            if y > HOR + 22 or y % 2 == 0:
                d.point((fac(128 + (x - 128) * u), y), fill=1)
    # 上の帯
    d.rectangle([0, 0, W, HUD - 1], fill=0)
    d.line([(0, HUD - 1), (W, HUD - 1)], fill=2)
    S.put_text(p.im, 64, 4, "PEAK", 15)
    S.put_text(p.im, 144, 4, "HZ", 15)
    # 下の目盛り
    d.rectangle([0, DASH, W, H], fill=0)
    d.line([(0, DASH), (W, DASH)], fill=3)
    d.line([(0, DASH + 15), (W, DASH + 15)], fill=2)
    for i, s in enumerate(AXIS):
        d.line([(16 + 32 * i, DASH + 15), (16 + 32 * i, DASH + 17)], fill=3)
        S.put_text(p.im, 16 + 32 * i - 4 * len(s), H - 8, s, 4)
    return p.im


# ---------------------------------------------------------------- 色の表
SKY = [(0, (17, 0, 34)), (0.4, (68, 0, 68)), (0.75, (187, 34, 85)), (1, (255, 136, 85))]
HAZE = (221, 102, 85)
LOW = ((8, 62, 50), (24, 104, 52))                          # 谷の地面の 2 色
HOT = ((60, 130, 50), (170, 220, 70))                       # 低い音で光ったとき


def ground(par, z, hot):
    far = max(0.0, min(1.0, (z - 55) / 130))
    c = mix(LOW[par], HOT[par], hot / 2 * 0.5)
    return mix(c, HAZE, far * 0.85), mix((190, 150, 80) if par else (150, 110, 70), HAZE, far)


def stripes(ph):
    """位相 ph の縞：[(行, 奇偶, 真ん中の z)]。数はいつも 11"""
    u, k = ph / 2, F * EYE
    zt = k / (YSTR - HOR)
    ev = [(YSTR, int(math.floor((zt + u) / SEG)), zt)]
    for j in range(24, 0, -1):
        z = j * SEG - u
        if z <= 0:
            break
        y = HOR + int(math.floor(k / z)) + 1
        if y < YSTR + 2:
            if y > YSTR - 40 and z < zt + SEG:
                ev[0] = (YSTR, j - 1, z)
            continue
        if y > DASH - 3:
            break
        ev.append((y, j - 1, z))
    ev = [(y, j % 2, max(8.0, z - SEG / 2)) for y, j, z in ev]
    while len(ev) < 11:
        i = max(range(len(ev)), key=lambda i: (ev[i + 1][0] if i + 1 < len(ev) else DASH) - ev[i][0])
        y1 = ev[i + 1][0] if i + 1 < len(ev) else DASH
        ev.insert(i + 1, ((ev[i][0] + y1) // 2, ev[i][1], ev[i][2]))
    assert len(ev) == 11 and all(b[0] - a[0] >= 2 for a, b in zip(ev, ev[1:])) and ev[-1][0] <= DASH - 3, (ph, ev)
    return ev


def table(ph, hot=0):
    t = Tab()
    for i, c in {0: (14, 8, 26), 1: (120, 120, 140), 2: (60, 50, 84), 3: (120, 110, 150), 4: (150, 140, 180), 5: (255, 255, 255), 6: (0, 0, 0),
                 7: (255, 204, 68), 15: (255, 255, 255)}.items():
        t.top[i] = rgb12(c)
    for y in range(HUD, HOR - 1, 5):
        v = (y - HUD) / (HOR - HUD)
        t.set(y, 0, ramp(SKY, v))
        t.set(y, 2, mix((68, 30, 80), (110, 40, 90), v))
    t.set(HUD, 3, (130, 110, 170))
    t.set(HUD, 4, (90, 200, 200), "moon")
    t.set(HUD, 6, (4, 12, 20))
    for i in NE + FA:
        t.set(HUD + 5, i, 0, "seat")
    t.set(HOR - 4, 6, (6, 4, 14))
    z = lambda y: F * EYE / max(1.0, y - HOR)               # noqa: E731
    ys = [HOR + 1, HOR + 4, HOR + 8, HOR + 12, HOR + 17, HOR + 22]
    for y in ys:                                            # 遠い所：流れない。山の色は霞ませる
        far = max(0.0, 1 - (y - HOR) / 30)
        a, b = ground(0, z(y + 2), 0), ground(1, z(y + 2), 0)
        t.set(y, 0, mix(a[0], b[0], 0.5))
        t.set(y, 1, mix(a[1], b[1], 0.5))
        for i, c in ((2, (104, 34, 52)), (3, (204, 92, 46)), (4, (255, 190, 90)), (5, (255, 246, 200))):
            t.set(y, i, mix(c, HAZE, far * 0.7))
        if y == ys[0]:
            t.set(y, 15, S.SKIN)
    t.set(ys[-1], 5, (255, 255, 255))
    for y, par, zz in stripes(ph):
        a, b = ground(par, zz, hot)
        t.set(y, 0, a)
        t.set(y, 1, b)
    t.set(DASH - 1, 0, (10, 10, 22))
    t.set(DASH - 1, 1, (70, 66, 96))
    t.set(DASH - 1, 2, (70, 66, 96))
    t.set(DASH - 1, 3, (150, 150, 180), "rim")
    t.set(DASH - 1, 4, (150, 150, 180))
    t.set(DASH + 2, 5, (255, 255, 255))
    for k in range(3):                                      # 帯の柱は上ほど熱い色
        t.set(DASH + 2 + 4 * k, 7, ((255, 80, 60), (255, 204, 68), (80, 220, 110))[k])
    return t


def range6(o, info):
    P = "F6"
    b = Bank("range")
    gy = lambda z: pr(0, 0, z)[1]                           # noqa: E731
    for k, h in enumerate(MH):
        im, cx, by = mountain(h)
        b.add(f"MT{k}", im, cx, by, 1 if h > 18 else 4 if h == 8 else 2)
    for k, roll in enumerate((0.0, 0.2, -0.2)):             # 手前の機械：水平、左へ、右へ
        p = Pic()
        flyer(p, ZN, roll, NE)
        b.add(f"CAR{k}", p.im, 128, fac(gy(ZN)) - 24, 1)
    for k, pose in enumerate("EWG"):
        p = Pic()
        rider(p, ZN, 0, 0, pose, 40)
        b.add(f"RIDER{k}", p.im, 128, fac(gy(ZN)) - 24, 1)
    steps = []                                              # 入れ替わりの道：手前から奥へ 33
    sizes = ((36.0, 0), (50.0, 0), (72.0, 1), (102.0, 1), (ZF, 1))
    for k, (z, g) in enumerate(sizes):
        p = Pic()
        flyer(p, z, 0.0, FA if g else NE)
        rider(p, z, 0, g, "E")
        b.add(f"PASS{k}", p.im, 128, fac(gy(z)), 4 if k == 4 else 1)
    for i in range(33):
        z = ZN * (ZF / ZN) ** (i / 32)
        k = 0 if z < 31.5 else 1 + min((j for j in range(5) if (sizes[j][1] == 1) == (i >= 16)), key=lambda j: abs(math.log(sizes[j][0] / z)))
        steps += [k, fac(256 * ZN / z) if i else 255, fac(gy(z)) - (24 if k == 0 else 0), fac(11 * math.sin(math.pi * i / 32) * F / z)]
    for k, h in enumerate(OH):
        im, _ = trooper.monster(h, *FA)
        b.add(f"MON{k}", im, im.width / 2, im.height - 1, 1 if h > 18 else 2 if h > 12 else 4)
    for k, (r, c) in enumerate(((17, 5), (14, 7), (9, 7))):
        p = Pic(48, 48)
        pts = []
        for j in range(16):
            a, q = 0.3 + j * math.pi / 8, r if j % 2 == 0 else r * 0.5
            pts.append((24 + q * math.cos(a), 24 + q * math.sin(a)))
        p.d.polygon(pts, fill=c, outline=6)
        b.add(f"STAR{k}", p.im, 24, 24, 1)
    for k in range(3):                                      # 怪物のかけら
        p = Pic(8, 8)
        p.d.polygon([(3, 0), (7, 5), (0, 6)], fill=FA[k], outline=6)
        b.add(f"BIT{k}", p.im, 4, 4, 1)
    p = Pic(8, 28, 0)                                       # 下の帯の柱：上の半分は空。写し始める行で高さを決める
    p.d.rectangle([1, 14, 6, 27], fill=7)
    b.add("COL", p.im, 0, 0, 1, solid=True)
    for n, s, c, sc in (("GOOD", "GOOD", 7, 1), ("LATE", "LATE", 7, 1), ("MISS", "MISS", 5, 2)):
        t = text_pic(s, c, sc)
        b.add(n, t, t.width / 2, t.height, 1)
    for g in (0, 1):
        for m in ("ok", "good", "miss", "fire"):
            im, k = trooper.face(g, m, 13)
            p = Pic(16, 14, 0)                              # 上の帯の地ごと
            p.im.paste(im, ((16 - im.width) // 2, 14 - im.height), k)
            b.add(f"FACE{g}{m.upper()}", p.im, 0, 0, 1, solid=True)
    info["range"] = o.bank(P, b, background())
    tabs = [[table(ph, hot) for ph in range(NSTR)] for hot in range(3)]
    ws = [t.words() for r in tabs for t in r]
    n = len(ws[0][1])
    assert all(len(w[1]) == n and w[0] == ws[0][0] and w[2] == ws[0][2] for w in ws)
    diff = [i for i in range(n) if any(w[1][i] != ws[0][1][i] for w in ws)]
    a, e = diff[0], diff[-1] + 1
    info["range"] += o.tab("f6_tab", tabs[0][0])
    o.define("F6_SAT", a)
    o.define("F6_SN", e - a)
    o.arr("uint16_t", "f6_stripe", [v for w in ws for v in w[1][a:e]], f"[3][{NSTR}][{e - a}]")
    o.arr("uint8_t", "f6_path", steps, "[33][4]")
    o.arr("uint8_t", "f6_pathq", [fac(2 * (ZF - ZN * (ZF / ZN) ** (i / 32))) for i in range(33)])     # その奥行きを、山と同じ数え方で
    # 立ってから 0〜267（240 で手前の機械）の、麓の行・山の大きさ・怪物の大きさ・山の高さ（画素）と、帯の半分の幅（画素×64）
    tq, tk = [], []
    for q in range(268):
        z = ZF - q / 2
        m = near(MH, SUMMIT * ZN / max(z, ZN))
        tq += [min(255, fac(gy(z))), m, near(OH, 36.0 * ZN / max(z, ZN)), MH[m]]
        tk.append(fac(8 * ZN / z * 64))
    o.arr("uint8_t", "f6_row", tq, "[268][4]")
    o.arr("uint16_t", "f6_px", tk)
    for nme, v in (("HUDH", HUD), ("TOP", TOP), ("DASH", DASH), ("MX", MOON[0]), ("MY", MOON[1])):
        o.define("F6_" + nme, v)
    # 帯のいちばん高い所の音の高さ（Hz。字のまま 5 字）
    hz = [min(9999, round(40 * 2 ** (i * 0.53), -1 if i > 6 else 0)) for i in range(16)]
    o.arr("uint16_t", "f6_hz", hz)
