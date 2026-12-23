"""7 章の場面「成績の画面 × 録音の機械」の絵と表（README.md §06「場面」、DR-029）。scenes.py が呼ぶ。

テープの録音機。左の輪から右の輪へテープが走り、下に大きく見えるテープの面が掛け合いの場になる：呼ぶ席の音が録音の頭
（REC）で 4 本の筋に録られ、1 小節で再生の頭（PLAY）に届いて、返す席がそこで打つ。
輪の回る絵は、窓のあいたつばを 7.5 度ごとに 9 つ（0〜60 度）だけ持つ。残りの 60〜120 度は、上下を逆に写して出す（つばは
3 回対称で、水平の軸で折り返しても同じ形）。つばは型を持たず、地の写し（窓から見える巻きと、軸の明るい色）に番号を OR で
足す。そのため、この場面だけ番号 5 と 7 を入れ替える（5 が黄、7 が白）：
  地 0（窓の奥）・1（巻いたテープ）・2（巻きの艶）に、3（金属）か 7（白い縁）を OR しても、いつも 3 か 7 になる。
  軸は地が 8（左の席の明るい色）か 12（右の席）で、1 を足すと中の色、2 を足すと暗い色。
"""
import math

import numpy as np

import scenes as S
import trooper
from scenes import H, W, Bank, Pic, Tab, ellipse, fac, mix, ramp, rgb12, text_pic

YL, WH = 5, 7                                               # この場面の黄と白
CX, CY, R = (44, 212), 44, 40                               # 輪の真ん中（窓の絵の左上は 32 引いた所）、半径
R0, R1, RHUB, RWIN = 17, 31, 13, 31                         # 巻きの半径（少ない、多い）、軸、窓の外の縁
TAPEY, NTRK, TRK = 93, 4, 6                                 # テープの面の頭の行、筋の数と間隔
TAPEB = TAPEY + NTRK * TRK                                  # 面の終わりの次の行
RECX, PLAYX = 88, 168                                       # 録音と再生の頭
FLOOR = 91                                                  # 人物の足の行
SCORE, MIX = 128, 148                                       # 成績の段、調整の卓の段
WINY = 7                                                    # 残りの時間の窓の数字の行
NIMG = 9
BARS = 32                                                   # テープの長さ（小節）
FADY, FADH = 151, 34                                        # つまみの溝の頭と長さ


def swap(im):
    """番号 5 と 7 を入れ替える（ほかの場面と同じ番号で描いた絵を、この場面の番号に）"""
    return im.point(lambda v: 7 if v == 5 else 5 if v == 7 else v)


# ---------------------------------------------------------------- 輪
PY, PX = np.mgrid[0:64, 0:64]
DX, DY = PX - 31.5, PY - 31.5
RR = np.hypot(DX, DY)


def flange(j):
    """つばの絵 64×64（0 は地のまま）。角度は 7.5 度 × j"""
    a0 = math.radians(7.5 * j)
    win = (RR > 15.6) & (RR < RWIN)
    for k in range(3):                                      # 3 本の腕：外ほど太い
        a = a0 + k * 2 * math.pi / 3
        u, v = DX * math.cos(a) + DY * math.sin(a), -DX * math.sin(a) + DY * math.cos(a)
        win &= ~((u > 0) & (np.abs(v) < 3.4 + np.maximum(0, u - 14) * 0.34))
    im = np.where(win, 0, 3).astype(np.uint8)
    edge = np.zeros_like(win)                               # 光は左から（上下に折り返しても変わらない向き）
    edge[:, 1:] = ~win[:, 1:] & win[:, :-1]
    im[edge] = 7
    ang = np.abs(np.arctan2(DY, DX))
    sheen = ((ang < 0.16) | (ang > math.pi - 0.30)) & (im == 3) & ((PX + PY) % 2 == 0)
    im[sheen] = 7
    im[RR >= 32] = 0
    im[(RR >= RWIN) & (RR < 32)] = 3
    # 軸：明るい地に、中の色の円板、暗い縁と 3 つの切り欠き
    hub = RR < RHUB
    im[hub] = 1
    im[hub & (RR > RHUB - 1.3)] = 2
    im[hub & (RR < RHUB - 1.3) & (RR > RHUB - 2.6)] = 0
    for k in range(3):
        a = a0 + math.pi / 3 + k * 2 * math.pi / 3
        u, v = DX * math.cos(a) + DY * math.sin(a), -DX * math.sin(a) + DY * math.cos(a)
        im[(u > 4.0) & (u < RHUB - 2.6) & (np.abs(v) < 1.7)] = 2
    im[(RR > 5.2) & (RR < 6.6) & (ang > 2.0)] = 0
    im[RR < 3.6] = 2
    im[RR < 2.0] = 0
    return im


def half(r):
    """半径 r の円の、行ごとの半分の幅（真ん中から右へ何画素）"""
    return [int(np.count_nonzero(RR[i, 32:] < r)) for i in range(64)]


GLINT = [(fac(abs(i - 31.5) * 0.80), fac(abs(i - 31.5) * 1.42)) for i in range(64)]     # 艶のくさび（上は右、下は左）


def disc(im, cx, r, light):
    """地の写しの巻き：C の側（f7_disc）と同じ描き方"""
    hw, hp, hh = half(32), half(r), half(RHUB)
    for i in range(64):
        y = CY - 32 + i
        for w, c in ((hw[i], 0), (hp[i], 1)):
            for x in range(cx - w, cx + w):
                im.putpixel((x, y), c)
        g0, g1 = GLINT[i][0], min(GLINT[i][1], hp[i])
        for x in range(g0, g1):
            im.putpixel((cx + x if i < 32 else cx - 1 - x, y), 2)
        for x in range(cx - hh[i], cx + hh[i]):
            im.putpixel((x, y), light)


# ---------------------------------------------------------------- 動かない絵
def background():
    p = Pic(fill=4)
    d = p.d
    # 盤：上の光る縁、下の陰、ねじ、継ぎ目
    d.line([(0, 0), (W, 0)], fill=WH)
    d.line([(0, SCORE - 1), (W, SCORE - 1)], fill=6)
    for x, y in ((5, 6), (250, 6), (5, 88), (250, 88)):
        d.ellipse([x - 3, y - 3, x + 3, y + 3], fill=3, outline=6)
        d.line([(x - 2, y + 1), (x + 2, y - 1)], fill=6)
    for k, cx in enumerate(CX):
        p.pat(ellipse(cx + 3, CY + 4, R + 1, R + 1, 48), 6, 2)              # 落ちる影
        d.polygon(ellipse(cx - 0.5, CY - 0.5, R + 1, R + 1, 60), fill=6)
        d.polygon(ellipse(cx - 0.5, CY - 0.5, R, R, 60), fill=3)
        d.arc([cx - R, CY - R, cx + R - 1, CY + R - 1], 130, 290, fill=WH)
        d.arc([cx - R + 3, CY - R + 3, cx + R - 4, CY + R - 4], 320, 70, fill=WH)
        disc(p.im, cx, (R1, R0)[k], (8, 12)[k])
    # テープが輪から下りる道と、両端の柱
    for x0, x1 in ((2, 4), (251, 253)):
        d.rectangle([x0, CY + 6, x1, TAPEY], fill=1)
        d.line([(x0 - 1, CY + 6), (x0 - 1, TAPEY)], fill=6)
        d.line([(x1 + 1, CY + 6), (x1 + 1, TAPEY)], fill=6)
    # テープの面：4 本の筋
    d.rectangle([0, TAPEY - 2, W, TAPEB + 1], fill=6)
    d.rectangle([0, TAPEY - 1, W, TAPEB], fill=1)
    for k in range(NTRK + 1):
        d.line([(0, TAPEY - 1 + TRK * k), (W, TAPEY - 1 + TRK * k)], fill=2)
    for x in (0, 248):                                      # 両端の柱（縦の円柱）
        d.rectangle([x, TAPEY - 6, x + 7, TAPEB + 5], fill=3, outline=6)
        d.line([(x + 2, TAPEY - 5), (x + 2, TAPEB + 4)], fill=WH)
        d.line([(x + 5, TAPEY - 5), (x + 5, TAPEB + 4)], fill=6)
    # 頭の箱（面の下から当たる）
    for x, s in ((RECX, "REC"), (PLAYX, "PLAY")):
        w = 4 * len(s) + 4
        d.rectangle([x - w, TAPEB + 1, x + w - 1, SCORE - 2], fill=6)
        S.put_text(p.im, x - 4 * len(s), TAPEB + 2, s, 4)
    # 残りの時間の窓
    d.rectangle([100, WINY - 4, 155, WINY + 16], fill=6)
    d.rectangle([99, WINY - 5, 156, WINY + 17], outline=3)
    d.line([(99, WINY + 17), (156, WINY + 17)], fill=WH)
    for y in (4, 8):
        d.rectangle([127, WINY + y, 128, WINY + y + 1], fill=YL)
    # 成績の段
    d.rectangle([0, SCORE, W, H], fill=0)
    for (x, y), s in zip(((12, 1), (140, 1), (12, 11), (140, 11)), ("CALL", "GOOD", "LATE", "MISS")):
        S.put_text(p.im, x + 32, SCORE + y, s, {"LATE": YL}.get(s, WH))
    d.line([(127, SCORE + 2), (127, MIX - 3)], fill=2)
    d.line([(0, MIX - 1), (W, MIX - 1)], fill=2)
    # 調整の卓：席ごとに、音の大きさとうまさのつまみ、真ん中に計り
    for k in (0, 1):
        x = 128 * k
        for fx, s in ((x + 40, "VOL"), (x + 88, "SKILL")):
            p.im.paste(track(), (fx - 4, FADY))
            S.put_text(p.im, fx + 6 - 4 * len(s), H - 7, s, 4)
        d.rectangle([x + 63, FADY, x + 72, FADY + 31], fill=6)
        p.im.paste(meter().crop((0, 0, 8, 30)), (x + 64, FADY + 1))
    d.line([(127, MIX + 2), (127, H - 2)], fill=2)
    return p.im


def track():
    """つまみの溝と目盛り（20×34）。つまみを消すのにも使う"""
    p = Pic(20, FADH, 0)
    for k in range(0, 9):
        y = 3 + fac(k * 3.5)
        p.d.line([(1 if k % 4 == 0 else 3, y), (17 if k % 4 == 0 else 15, y)], fill=2)
    p.d.rectangle([8, 0, 11, FADH - 1], fill=6)
    return p.im


def meter():
    """計り：消えた 10 段の下に、点いた 10 段。写し始める行で高さを決める"""
    p = Pic(8, 60, 6)
    for k in range(20):
        p.d.rectangle([0, 3 * k, 7, 3 * k + 1], fill=2 if k < 10 else 1)
    return p.im


def knob(c):
    p = Pic(20, 7, 6)
    p.d.rectangle([1, 1, 18, 5], fill=3)
    p.d.line([(1, 1), (18, 1)], fill=7)
    p.d.line([(1, 3), (18, 3)], fill=c)
    return p.im


SEG = ("abcdef", "bc", "abged", "abgcd", "fgbc", "afgcd", "afgedc", "abc", "abcdefg", "abcdfg")


def digit(n):
    """残りの時間の数字（7 つの棒。8×13）"""
    p = Pic(8, 13, 6)
    at = dict(a=(1, 0, 5, 1), b=(5, 1, 6, 5), c=(5, 7, 6, 11), d=(1, 11, 5, 12), e=(0, 7, 1, 11), f=(0, 1, 1, 5), g=(1, 5, 5, 6))
    for s in SEG[n]:
        p.d.rectangle(at[s], fill=YL)
    return p.im


# ---------------------------------------------------------------- 色の表
METAL = [13, 12, 11, 10, 9, 10, 11, 12, 13, 12, 9, 8, 8, 7, 7, 6, 6, 5, 5]


def table():
    t = Tab()
    for i, c in {0: (12, 8, 12), 1: (120, 70, 40), 2: (170, 110, 70), 3: (238, 238, 238), 4: (200, 200, 190), YL: (255, 190, 70), 6: (14, 8, 12),
                 WH: (255, 255, 255), 15: S.SKIN}.items():
        t.top[i] = rgb12(c)
    for y in range(2, 90, 5):                               # 盤と輪：削った金属の階調
        v = y / 124
        k = METAL[min(len(METAL) - 1, int(v * len(METAL)))]
        t.set(y, 4, (17 * k, 17 * k, 17 * (k - 1)))
        t.set(y, 3, ramp([(0, (255, 255, 255)), (0.30, (204, 204, 204)), (0.40, (119, 119, 128)), (0.70, (187, 187, 187))], v))
        t.set(y, 1, ramp([(0, (136, 72, 40)), (0.36, (100, 50, 32)), (0.7, (58, 28, 24))], v))
        t.set(y, 2, ramp([(0, (221, 150, 96)), (0.36, (160, 96, 60)), (0.7, (112, 66, 48))], v))
    t.set(TAPEY - 3, 1, (136, 72, 40), "tape")              # テープの面
    t.set(TAPEY - 3, 2, (92, 46, 32))
    t.set(TAPEY - 3, 4, (112, 112, 104))
    t.set(TAPEY - 3, 3, (187, 187, 187))
    t.set(TAPEY + 8, 1, (119, 60, 36), "tape")
    t.set(TAPEY + 16, 1, (100, 50, 34), "tape")
    t.set(TAPEB + 1, 4, (85, 85, 80))
    t.set(TAPEB + 3, 4, (170, 170, 160))                    # 頭の箱の字
    t.set(SCORE - 1, 0, (40, 30, 40))
    t.set(SCORE - 1, 2, (104, 92, 110))
    t.set(SCORE + 10, 0, (32, 24, 34))
    t.set(MIX, 0, (46, 42, 54))
    t.set(MIX, 1, (255, 68, 68))
    t.set(MIX, 2, (92, 84, 104))
    t.set(MIX, 3, (221, 215, 210))
    t.set(MIX, 4, (170, 160, 180))
    t.set(FADY + 7, 1, (255, 204, 68))
    t.set(FADY + 16, 1, (68, 221, 120))
    t.set(FADY + 16, 0, (36, 32, 44))
    t.set(H - 9, 0, (26, 22, 34))
    return t


def tape(o, info):
    b = Bank("tape")
    for j in range(NIMG):
        b.add(f"REEL{j}", flange(j), 0, 0, 1, solid=True, glow=True)
    for g in (0, 1):
        for k, (pose, view) in enumerate((("A", "side"), ("B", "side"), ("C", "side"), ("D", "side"), ("G", "side"), ("W", "front"))):
            im, _ = trooper.sprite(pose, view, g, 44)
            b.add(f"MAN{g}{k}", swap(im), im.width / 2, im.height - 1, 1)
    for g in (0, 1):
        for m in ("ok", "good", "miss", "fire"):
            im, k = trooper.face(g, m, 14)
            p = Pic(16, 14, 0)
            p.im.paste(im, ((16 - im.width) // 2, 14 - im.height), k)
            b.add(f"FACE{g}{m.upper()}", swap(p.im), 0, 0, 1, solid=True)
    for k, (r, c) in enumerate(((17, WH), (14, YL), (9, YL))):
        p = Pic(48, 48)
        pts = []
        for j in range(16):
            a, q = 0.3 + j * math.pi / 8, r if j % 2 == 0 else r * 0.5
            pts.append((24 + q * math.cos(a), 24 + q * math.sin(a)))
        p.d.polygon(pts, fill=c, outline=6)
        b.add(f"STAR{k}", p.im, 24, 24, 1)
    for n, s, c, sc in (("GOOD", "GOOD", YL, 1), ("LATE", "LATE", YL, 1), ("MISS", "MISS", WH, 2)):
        t = text_pic(s, c, sc)
        b.add(n, t, t.width / 2, t.height, 1)
    for g in (0, 1):                                        # 成績の数字（席の中の色）
        for n in range(10):
            p = Pic(8, 8, 0)
            S.put_text(p.im, 0, 0, str(n), (9, 13)[g])
            b.add(f"NUM{g}{n}", p.im, 0, 0, 1, solid=True)
    for n in range(10):
        b.add(f"CLK{n}", digit(n), 0, 0, 1, solid=True)
    b.add("MTR", meter(), 0, 0, 1, solid=True)
    b.add("TRACK", track(), 0, 0, 1, solid=True)
    b.add("KNOB0", knob(9), 0, 0, 1, solid=True)
    b.add("KNOB1", knob(13), 0, 0, 1, solid=True)
    for k, c in enumerate((6, YL)):                         # 録音と再生の灯
        p = Pic(8, 6, 6)
        p.d.rectangle([1, 1, 6, 4], fill=c if k else 2)
        b.add(f"LAMP{k}", p.im, 0, 0, 1, solid=True)
    info["tape"] = o.bank("F7", b, background())
    info["tape"] += o.tab("f7_tab", table())
    o.arr("uint8_t", "f7_hw", [v for r in range(R0, R1 + 1) for v in half(r)[:32]], f"[{R1 - R0 + 1}][32]")
    o.arr("uint8_t", "f7_hole", half(32)[:32])
    o.arr("uint8_t", "f7_hub", half(RHUB)[:32])
    o.arr("uint8_t", "f7_glint", [v for g in GLINT[:32] for v in g], "[32][2]")
    # テープの残り（64 分の何か）→ 左の巻きの半径。右は残りを逆に引く（巻いた面の広さの和は変わらない）
    o.arr("uint8_t", "f7_pack", [fac(math.sqrt(R0 ** 2 + (R1 ** 2 - R0 ** 2) * k / 64)) for k in range(65)])
    for n, v in (("CX0", CX[0]), ("CX1", CX[1]), ("CY", CY), ("R0", R0), ("RHUB", RHUB), ("TAPEY", TAPEY), ("TAPEB", TAPEB), ("TRK", TRK), ("RECX", RECX),
                 ("PLAYX", PLAYX), ("FLOOR", FLOOR), ("SCORE", SCORE), ("MIX", MIX), ("WINY", WINY), ("BARS", BARS), ("FADY", FADY), ("FADH", FADH)):
        o.define("F7_" + n, v)
