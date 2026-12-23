"""3 章の場面「走る道 × 打ち込みの機械」の絵と表（README.md §06「場面」、DR-029）。scenes.py が呼ぶ。

目は高さ 9 で水平に前を見る（焦点 170、地平は行 74）。前を走る機械（呼ぶ席）が道の筋に結晶を落とし、1 小節（奥行き 120）
かけて手前の機械（返す席）に届く。流れる物の位置は、どれも曲の位置だけで決まる表にしておく：
  - 縞は 8 分音符 1 つ（奥行き 15）、樽は 1 拍（30）、鉄塔は 3 つで 1 小節（40）で一回り。位相は奥行き 0.5 ごと。
  - 縞は色の表の割込みの行と色、鉄塔と電線は ACRTC の線の命令、樽と結晶は大きさの番号と置く所。
機械・人・結晶・樽は、開発のときに同じ透視で大きさごとに描いて ROM に入れる。色は番号 8〜10 が手前の席、12〜14 が奥の席で、
前と後ろが入れ替わるときは色の表の側で入れ替える（絵は 1 組で済む）。
"""
import math
import random

import numpy as np
from PIL import Image

import scenes as S
import trooper
from scenes import H, MW, W, Bank, Pic, Tab, ellipse, fac, mix, ramp, rgb12, text_pic

F, EYE, HOR = 170.0, 9.0, 74
TOP, DASH = 18, 146
ZN, ZF = 28.0, 148.0
SEG = 7.5                                                   # 縞 1 本の奥行き
NSTR, NBAR, NPYL = 30, 60, 80                               # 位相の数（奥行き 0.5 ごと）
Z_TAB = 76.5                                                # これより遠い道は、流れない色の帯
AMOVE, APLL, AM = 0x8000, 0x9800, 0x0040
NE, FA = (8, 9, 10), (12, 13, 14)
LIGHT = np.array([-0.35, 0.85, -0.4]) / np.linalg.norm([-0.35, 0.85, -0.4])


def pr(x, y, z):
    return 128 + F * x / z, HOR + F * (EYE - y) / z


# ---------------------------------------------------------------- 機械（浮く二輪。後ろから見る）
def box(a, b, wa, wb, d):
    a, b = np.array(a, float), np.array(b, float)
    s = np.array([1.0, 0, 0])
    n = np.cross(b - a, s)
    n /= np.linalg.norm(n)
    v = []
    for c, w in ((a, wa), (b, wb)):
        v += [c - n * w / 2 - s * d / 2, c + n * w / 2 - s * d / 2, c + n * w / 2 + s * d / 2, c - n * w / 2 + s * d / 2]
    return np.array(v), [(0, 1, 2, 3), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 0, 4, 7)]


def craft_parts(roll, z):
    parts = [(np.array([[-2.0, 0.6, 0], [2.0, 0.6, 0], [-1.3, 2.3, 0.4], [1.3, 2.3, 0.4], [0, 0.8, 9.5], [0, 1.6, 8.0]]),
              [(0, 1, 3, 2), (0, 2, 5, 4), (1, 3, 5, 4), (2, 3, 5), (0, 1, 4)], "body")]
    for sx in (-1, 1):
        parts.append((*box((2.6 * sx, 1.0, -0.4), (2.3 * sx, 1.1, 5.5), 1.7, 1.2, 1.7), "pod"))
    c, s = math.cos(roll), math.sin(roll)
    rot = np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])
    return [((v * 1.45) @ rot.T + np.array([0, 0.9, z]), f, k) for v, f, k in parts]


def craft(p, z, roll, g):
    """絵 p の真ん中（x 128、地面は z の行）に機械を描く"""
    d = p.d
    if z < 70:                                              # 影
        p.pat([pr(5.0 * math.cos(a), 0, z + 4.5 + 5.5 * math.sin(a)) for a in np.linspace(0, 2 * math.pi, 20)], 6)
    faces = []
    for v, fs, kind in craft_parts(roll, z):
        cen = v.mean(0)
        for f in fs:
            q = v[list(f)]
            n = np.cross(q[1] - q[0], q[2] - q[0])
            n /= np.linalg.norm(n)
            fc = q.mean(0)
            if np.dot(n, fc - cen) < 0:
                n = -n
            if np.dot(n, np.array([0, EYE, 0]) - fc) <= 0:
                continue
            s = float(np.dot(n, LIGHT))
            c = g[0] if s > 0.72 and kind == "pod" else g[1] if s > -0.1 else g[2]
            faces.append((q[:, 2].mean(), [pr(*r) for r in q], c))
    for _z, pts, c in sorted(faces, key=lambda t: -t[0]):
        d.polygon(pts, fill=c)
        if z < 60:
            d.line(pts + [pts[0]], fill=6)
    c, s = math.cos(roll), math.sin(roll)
    for sx in (-1, 1):                                      # 噴射口
        q = []
        for x, y in ((-0.72, 0.36), (0.72, 0.36), (0.72, 1.72), (-0.72, 1.72)):
            x, y = (2.55 * sx + x) * 1.45, y * 1.45
            q.append(pr(x * c - y * s, 0.9 + x * s + y * c, z - 0.5))
        d.polygon(q, fill=7)
        if z < 40:
            m = [((a[0] + b[0]) / 2, (a[1] + b[1]) / 2) for a, b in ((q[0], q[2]), (q[1], q[3]))]
            d.rectangle([m[0][0] - 1, m[0][1] - 1, m[0][0] + 2, m[0][1] + 1], fill=5)


def rider(p, z, roll, grp, pose, h=None):
    h = h or max(11, fac(F * 6.6 / z))
    im, m = trooper.sprite(pose, "back", grp, h)
    x, y = pr(-roll * 3, 3.7, z)
    p.im.paste(im, (fac(x - im.width / 2), fac(y) - im.height + 1), m)


# ---------------------------------------------------------------- 結晶（縦の軸で回る正八面体）と、道の上の影
def crystal(r, a, g, shade=True):
    n = int(r * 4 + 12)
    p = Pic(n * 2, n * 2)
    w, h = r * 0.95, r * 1.18
    if shade and r > 2.6:
        p.pat(ellipse(n, n + 1.37 * r, r * 0.9, max(1.0, r * 0.26), 16), 6)
    v = [(math.cos(a + k * math.pi / 2), math.sin(a + k * math.pi / 2)) for k in range(4)]
    t, b = (n, n - h), (n, n + h)
    if r > 3.6:
        hull = [t, (n + w * max(q[0] for q in v), n), b, (n + w * min(q[0] for q in v), n)]
        hull = [(n + (x - n) * (1 + 1.3 / r), n + (y - n) * (1 + 1.5 / r)) for x, y in hull]
        p.d.polygon(hull, fill=6)
    for k in range(4):
        q0, q1 = v[k], v[(k + 1) % 4]
        mx, mz = q0[0] + q1[0], q0[1] + q1[1]
        if mz >= 0:                                         # 奥の面
            continue
        s = -mx / math.hypot(mx, mz)                        # 光は左から
        e0, e1 = (n + w * q0[0], n), (n + w * q1[0], n)
        p.d.polygon([t, e0, e1], fill=g[0] if s > -0.2 else g[1])
        p.d.polygon([b, e0, e1], fill=g[1] if s > -0.2 else g[2])
    return p.im, n


RAD = (2.3, 3.3, 4.7, 6.6, 8.8, 11.4, 15.0)                 # 結晶の大きさ


def cry_size(z):
    r = 323.0 / z
    return min(range(len(RAD)), key=lambda i: abs(math.log(RAD[i] / r)))


# ---------------------------------------------------------------- 樽
BARH = (32, 25, 19, 14, 10, 7)


def bar_size(z):
    h = 5.2 * F / z
    return min(range(len(BARH)), key=lambda i: abs(math.log(BARH[i] / h)))


def barrel(h):
    im, _ = trooper.barrel(h)
    t = {9: 4, 10: 15, 8: 5, 7: 7, 6: 6, 255: 255}
    a = np.vectorize(lambda v: t[int(v)])(np.array(im)).astype(np.uint8)
    yy, xx = np.mgrid[0:a.shape[0], 0:a.shape[1]]
    a[(a == 5) & ((xx + yy) % 2 == 0)] = 4                  # 明るい所は胴の色との網目
    return Image.fromarray(a)


# ---------------------------------------------------------------- 鉄塔と電線：線の命令の列
def clip(a, b, x0=0.0, y0=TOP + 0.0, x1=255.0, y1=DASH - 1.0):
    t0, t1 = 0.0, 1.0
    dx, dy = b[0] - a[0], b[1] - a[1]
    for p, q in ((-dx, a[0] - x0), (dx, x1 - a[0]), (-dy, a[1] - y0), (dy, y1 - a[1])):
        if abs(p) < 1e-9:
            if q < 0:
                return None
            continue
        r = q / p
        if p < 0:
            t0 = max(t0, r)
        else:
            t1 = min(t1, r)
    if t0 >= t1:
        return None
    return (a[0] + dx * t0, a[1] + dy * t0), (a[0] + dx * t1, a[1] + dy * t1)


def chain(pts, out):
    """折れ線を画面で切り、続いた所を 1 つの APLL に"""
    cur = []

    def flush():
        if len(cur) > 1:
            out.extend([AMOVE, cur[0][0], -cur[0][1] & 0xFFFF, APLL | AM, len(cur) - 1])
            for x, y in cur[1:]:
                out.extend([x, -y & 0xFFFF])
        cur.clear()
    for a, b in zip(pts, pts[1:]):
        s = clip(a, b)
        if not s:
            flush()
            continue
        q = [(int(round(x)), int(round(y))) for x, y in s]
        if not cur:
            cur.append(q[0])
        elif cur[-1] != q[0]:
            flush()
            cur.append(q[0])
        if q[1] != cur[-1]:
            cur.append(q[1])
        if s[1] != tuple(b):
            flush()
    flush()


def pylons(ph):
    out = []
    zs = [k * 40 + 40 - ph / 2 for k in range(6)]
    zs = [z for z in zs if 26 < z < 236]
    for sx in (-1, 1):
        x = 30 * sx
        for e in (-5, 5):                                   # 電線：遠い塔から手前へ、間は 1 度たるむ
            pts = []
            for z in sorted(zs, reverse=True):
                if pts:
                    pts.append(pr(x + e, 16.8, z + 20))
                pts.append(pr(x + e, 19, z))
            if zs and min(zs) > 40:
                pass
            chain(pts, out)
        for z in zs:
            a, b, t = pr(x - 1.6, 0, z), pr(x + 1.6, 0, z), pr(x, 24, z)
            l, r = pr(x - 5, 19, z), pr(x + 5, 19, z)
            chain([a, t, b], out)
            if z < 150:
                chain([l, r, t, l], out)
                m, n = pr(x - 1.0, 12, z), pr(x + 1.0, 12, z)
                chain([b, m, n, a], out)
            else:
                chain([l, r], out)
    return out


# ---------------------------------------------------------------- 動かない絵
def background():
    p = Pic(fill=0)
    d = p.d
    rng = random.Random(5)
    pts = [(0, HOR)]
    for x in range(0, W + 1, 2):                            # 山
        h = 7 + 5 * math.sin(x * 0.035 + 1) + 3 * math.sin(x * 0.11) + 2 * math.sin(x * 0.27 + 2)
        pts.append((x, HOR - h * (0.6 + 0.4 * (abs(x - 128) / 128))))
    d.polygon(pts + [(W, HOR)], fill=1)
    for cy, cx, w, keep in ((34, 60, 90, 4), (44, 190, 110, 4), (52, 90, 140, 2), (58, 200, 80, 2), (63, 30, 70, 2)):
        p.pat(ellipse(cx, cy, w / 2, 2.2, 20), 3, keep)     # 雲
    d.polygon([(121, HOR), (123, 40), (125, 30), (127, 24), (129, 30), (131, 40), (133, HOR)], fill=2)      # 塔
    d.rectangle([126, 20, 127, 24], fill=2)
    d.rectangle([118, 46, 136, 48], fill=2)
    d.rectangle([114, 60, 140, 62], fill=2)
    for y in range(36, HOR - 2, 3):
        for x in range(122, 133, 2):
            if rng.random() < 0.18:
                d.point((x, y), fill=4)
    d.rectangle([126, 19, 127, 19], fill=5)                 # 頂の灯（この行だけ色 5 が赤）
    x = 70
    while x < 186:                                          # 街
        w = rng.randint(3, 8)
        h = rng.randint(2, 9) + (6 if abs(x - 127) < 24 else 0)
        if not 118 <= x <= 136:
            d.rectangle([x, HOR - h, x + w, HOR], fill=2)
            for wy in range(HOR - h + 1, HOR - 1, 2):
                if rng.random() < 0.3:
                    d.point((x + rng.randint(0, w), wy), fill=4)
        x += w + rng.randint(0, 2)
    for _ in range(40):                                     # 星
        sx, sy = rng.randrange(W), rng.randrange(TOP + 7, 36)
        if abs(sx - 127) >= 6 or sy >= 30:
            d.point((sx, sy), fill=5)

    def quad(x0, x1, c):
        d.polygon([pr(x0, 0, 11), pr(x1, 0, 11), pr(x1, 0, 3000), pr(x0, 0, 3000)], fill=c)
    d.rectangle([0, HOR + 1, W, DASH], fill=0)
    quad(-18, 18, 2)
    quad(-16, 16, 1)
    for lx in (-8, 0, 8):
        quad(lx - 0.25, lx + 0.25, 3)
    # 上の帯
    d.rectangle([0, 0, W, TOP - 1], fill=0)
    d.line([(0, TOP - 1), (W, TOP - 1)], fill=1)
    for k in range(4):                                      # 拍の灯（色 2〜5 を拍で替える）
        d.rectangle([112 + k * 8, 6, 117 + k * 8, 11], fill=2 + k)
    # 計器盤
    d.rectangle([0, DASH, W, H], fill=1)
    d.line([(0, DASH), (W, DASH)], fill=3)
    d.line([(0, DASH + 1), (W, DASH + 1)], fill=2)
    cx, cy, r = 30, DASH + 24, 19                           # 速さの計り
    d.ellipse([cx - r - 1, cy - r - 1, cx + r + 1, cy + r + 1], fill=6)
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=0, outline=3)
    for k in range(9):
        a = math.radians(-130 + 260 * k / 8)
        r0 = r - (4 if k % 2 == 0 else 2)
        d.line([(cx + r0 * math.sin(a), cy - r0 * math.cos(a)), (cx + (r - 1) * math.sin(a), cy - (r - 1) * math.cos(a))],
               fill=3 if k < 7 else 5)
    d.rectangle([60, DASH + 4, 196, H - 3], fill=6)         # 打ち込みの升
    for k in range(4):
        for i in range(8):
            x, y = 84 + i * 14, DASH + 6 + k * 9
            d.rectangle([x, y, x + 10, y + 6], fill=4 if i % 4 == 0 else 2)
    d.rectangle([207, DASH + 7, 244, H - 3], fill=6)        # 返す人の顔の窓
    d.rectangle([208, DASH + 8, 243, H - 4], fill=2)
    d.line([(208, DASH + 8), (243, DASH + 8)], fill=9)
    for k in range(8):                                      # 音の大きさ
        for x in (200, 248):
            d.rectangle([x, H - 7 - k * 4, x + 3, H - 5 - k * 4], fill=6)
    return p.im


# ---------------------------------------------------------------- 色の表
SKY = [(0, (17, 0, 34)), (0.35, (68, 0, 51)), (0.68, (170, 34, 51)), (0.9, (255, 119, 51)), (1.0, (255, 221, 102))]
HAZE = (204, 102, 68)


def road(par, z):
    far = max(0.0, min(1.0, (z - 60) / 260))
    r = (68, 68, 85) if par else (51, 51, 68)
    c = ((34, 136, 17) if par else (17, 102, 17), r, (255, 221, 51) if par else (34, 34, 34), (238, 238, 204) if par else r)
    return [mix(q, HAZE, far) for q in c]


def stripes(ph):
    """位相 ph の縞：[(行, 奇偶, 真ん中の z)]。数はいつも同じ"""
    u = ph / 2
    ev = [(94, int(math.floor((Z_TAB + u) / SEG)), Z_TAB)]
    for j in range(20, 0, -1):
        z = j * SEG - u
        if z <= 0:
            break
        y = HOR + int(math.floor(1530 / z)) + 1
        if y < 96:
            ev[0] = (94, j - 1, z)
            continue
        if y > DASH - 3:
            break
        ev.append((y, j - 1, z))
    ev = [(y, j % 2, max(8.0, z - SEG / 2)) for y, j, z in ev]
    while len(ev) < 8:                                      # いちばん広い間に、同じ色の割込みを足す
        k = max(range(len(ev)), key=lambda i: (ev[i + 1][0] if i + 1 < len(ev) else DASH) - ev[i][0])
        y1 = ev[k + 1][0] if k + 1 < len(ev) else DASH
        ev.insert(k + 1, ((ev[k][0] + y1) // 2, ev[k][1], ev[k][2]))
    assert len(ev) == 8 and all(b[0] - a[0] >= 2 for a, b in zip(ev, ev[1:])) and ev[-1][0] <= DASH - 3, (ph, ev)
    return ev


def table(ph):
    t = Tab()
    for i, c in {0: (17, 17, 34), 1: (150, 150, 170), 7: (255, 204, 68), 15: (255, 255, 255)}.items():
        t.top[i] = rgb12(c)
    for y in range(TOP, HOR, 6):
        v = (y - TOP) / (HOR - TOP)
        t.set(y, 0, ramp(SKY, v))
        t.set(y, 1, mix((70, 56, 100), (54, 40, 76), v))
        t.set(y, 2, mix((18, 16, 34), (8, 8, 18), v))
        t.set(y, 3, ramp([(0, (40, 36, 70)), (0.6, (120, 80, 110)), (1, (255, 160, 120))], v))
    t.set(TOP, 4, (255, 210, 130))
    t.set(TOP, 5, (255, 40, 30), "lamp")
    t.set(TOP, 15, (0, 102, 68))                            # 樽の暗い所
    for i in NE + FA:
        t.set(TOP + 3, i, 0, "seat")
    t.set(TOP + 6, 5, (238, 238, 255))
    for k, y in enumerate(range(HOR + 1, 93, 3)):
        z = 1530 / (y + 1.5 - HOR)
        c = [mix(a, b, 0.5) for a, b in zip(road(0, z), road(1, z))]
        c[2] = mix((120, 100, 40), HAZE, min(1.0, (z - 60) / 260))
        for i in range(4):
            t.set(y, i, c[i])
        if k == 0:
            t.set(y, 4, (51, 187, 85))
            t.set(y, 5, (255, 255, 255))
    for y, par, z in stripes(ph):
        for i, c in enumerate(road(par, z)):
            t.set(y, i, c, "road" if i in (1, 3) else None)
    t.set(DASH, 0, (12, 10, 20))
    t.set(DASH, 1, (51, 45, 68))
    t.set(DASH, 2, (34, 30, 48))
    t.set(DASH, 3, (150, 140, 170), "rim")
    t.set(DASH, 4, (54, 50, 78))
    t.set(DASH, 5, (255, 255, 255))
    t.set(DASH, 15, (255, 255, 255))
    for i in NE + FA:
        t.set(DASH + 3, i, 0, "dseat")
    for k in range(1, 6):
        t.set(DASH + 3 + 7 * k, 1, mix((50, 44, 66), (22, 18, 32), k / 5))
    return t


def drive(o, info):
    P = "D3"
    b = Bank("drive")
    gy = lambda z: pr(0, 0, z)[1]                           # noqa: E731（地面の行）
    for k, roll in enumerate((0.0, 0.2, -0.2)):             # 手前の機械：水平、左へ、右へ
        p = Pic()
        craft(p, ZN, roll, NE)
        b.add(f"CAR{k}", p.im, 128, fac(gy(ZN)), 1)
    for k, pose in enumerate("EWG"):
        p = Pic()
        rider(p, ZN, 0, 0, pose, 41)
        b.add(f"RIDER{k}", p.im, 128, fac(gy(ZN)), 1)
    steps = []                                              # 入れ替わりの道：手前から奥へ 33
    sizes = ((36.0, 0), (50.0, 0), (72.0, 1), (102.0, 1), (ZF, 1))
    for k, (z, g) in enumerate(sizes):
        p = Pic()
        craft(p, z, 0.0, FA if g else NE)
        rider(p, z, 0, g, "E")
        b.add(f"PASS{k}", p.im, 128, fac(gy(z)), 4 if k == 4 else 1)
    for i in range(33):
        z = ZN * (ZF / ZN) ** (i / 32)
        k = 0 if z < 31.5 else 1 + min((j for j in range(5) if (sizes[j][1] == 1) == (i >= 16)), key=lambda j: abs(math.log(sizes[j][0] / z)))
        steps += [k, fac(256 * ZN / z) if i else 255, fac(gy(z)), fac(11 * math.sin(math.pi * i / 32) * F / z)]
    for k, r in enumerate(RAD):
        for q in range(3):
            im, n = crystal(r, math.pi / 6 * q + 0.12, FA)
            b.add(f"CRY{k}{q}", im, n, n, 4 if r < 4 else 2 if r < 10 else 1)
    for k, h in enumerate(BARH):
        im = barrel(h)
        b.add(f"BAR{k}", im, im.width / 2, im.height - 1, 2 if h > 12 else 4)
    for k, (r, c) in enumerate(((17, 5), (14, 7), (9, 7), (5, 5))):     # 割った星。小さいのは落としたとき
        p = Pic(48, 48)
        pts = []
        for j in range(16):
            a, q = 0.3 + j * math.pi / 8, r if j % 2 == 0 else r * 0.5
            pts.append((24 + q * math.cos(a), 24 + q * math.sin(a)))
        p.d.polygon(pts, fill=c, outline=6)
        b.add(f"STAR{k}", p.im, 24, 24, 1)
    for n, s, c, sc in (("GOOD", "GOOD", 7, 1), ("LATE", "LATE", 7, 1), ("MISS", "MISS", 5, 2)):
        t = text_pic(s, c, sc)
        b.add(n, t, t.width / 2, t.height, 1)
    t = Pic(32, 8, 0)
    S.put_text(t.im, 0, 0, "LEAD", 7)
    b.add("LEAD", t.im, 0, 0, 1, solid=True)
    for m in ("ok", "good", "miss", "fire"):                # 返す人の顔（窓の地ごと）
        im, k = trooper.face(0, m, 26)
        p = Pic(28, 28, 2)
        p.im.paste(im, ((28 - im.width) // 2, (28 - im.height) // 2), k)
        b.add(f"FACE{m.upper()}", p.im, 0, 0, 1, solid=True)
    bg = background()
    info["drive"] = o.bank(P, b, bg)
    # 色の表：位相で替わるのは縞の所だけ
    tabs = [table(ph) for ph in range(NSTR)]
    ws = [t.words() for t in tabs]
    n = len(ws[0][1])
    assert all(len(w[1]) == n and w[0] == ws[0][0] and w[2] == ws[0][2] for w in ws)
    diff = [i for i in range(n) if any(w[1][i] != ws[0][1][i] for w in ws)]
    a, e = diff[0], diff[-1] + 1
    info["drive"] += o.tab("d3_tab", tabs[0])
    o.define("D3_SAT", a)
    o.define("D3_SN", e - a)
    o.arr("uint16_t", "d3_stripe", [v for w in ws for v in w[1][a:e]], f"[{NSTR}][{e - a}]")
    o.arr("uint8_t", "d3_stripez", [fac(z) for ph in range(NSTR) for _y, _p, z in stripes(ph)], f"[{NSTR}][8]")
    wave = []
    for k in range(4):                                      # 返した波：道と白線の色（弱い方から）
        wave += [rgb12(mix((60, 60, 76), (68, 204, 255), 0.25 * (k + 1))), rgb12(mix((150, 150, 140), (255, 255, 255), 0.25 * (k + 1)))]
    o.arr("uint16_t", "d3_wave", wave, "[4][2]")
    o.arr("uint8_t", "d3_path", steps, "[33][4]")
    # 樽：位相ごとに、奥から手前へ 5 つの（大きさ、真ん中からの横、行）。見えない物は大きさ 255
    tb = []
    for ph in range(NBAR):
        for k in range(4, -1, -1):
            z = 24 + 30 * k + 30 - ph / 2 - 6
            x = 20.5 * F / z
            tb += [255, 0, 0] if x > 142 else [bar_size(z), fac(x), fac(gy(z))]
    o.arr("uint8_t", "d3_bar", tb, f"[{NBAR}][5][3]")
    # 結晶：落としてから 0〜267（240 で手前の機械）の、大きさ・行・筋 4 と 12 の横
    tc = []
    for q in range(268):
        z = ZF - q / 2
        tc += [cry_size(z), min(255, fac(HOR + F * (EYE - 2.6) / z)), fac(4 * F / z), min(255, fac(12 * F / z))]
    o.arr("uint8_t", "d3_cry", tc, "[268][4]")
    at, cmd = [], []
    for ph in range(NPYL):
        at.append(len(cmd))
        cmd += pylons(ph)
    at.append(len(cmd))
    o.arr("uint16_t", "d3_pylat", at)
    o.arr("uint16_t", "d3_pyl", cmd)
    info["pylon"] = (max(y - x for x, y in zip(at, at[1:])), len(cmd))
    nd = []                                                 # 速さの針：60〜200 を 32 に
    for k in range(32):
        a = math.radians(-130 + 260 * k / 31)
        nd += [fac(30 + 14 * math.sin(a)), fac(DASH + 24 - 14 * math.cos(a))]
    o.arr("uint8_t", "d3_needle", nd, "[32][2]")
    assert MW == 64
