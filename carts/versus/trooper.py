"""対戦の場面（scenes.py）の人物と怪物のドット絵を描く。すべて自作の形で、外の絵の画素は使わない。

ユーザーが 2026-12-22 に選んだ姿：目のない、4 頭身ほどの、角のある甲冑の兵士（DR-029）。表情の代わりに面の光で見せる
（撃つと白く光り、外すと消える）。座標は足もとが原点、上が正、右が前で、高さは約 40 目盛り。どの大きさでも骨組みから描き、
縮めない。

色の番号（どの場面も同じ）：5 白、6 墨、7 黄、8〜10 左の席（明・中・暗）、12〜14 右の席、11 面の光、15 肌。255 は透ける。
"""
import math

from PIL import Image, ImageChops, ImageDraw

BK, WH, YL, VI, SK = 6, 5, 7, 11, 15
SH = {0: (8, 9, 10), 1: (12, 13, 14)}
_c = {}


class Pix:
    def __init__(self, w, h):
        self.w, self.h = w, h
        self.im = Image.new("L", (w, h), 255)

    def mask(self):
        return Image.new("L", (self.w, self.h), 0)

    def part(self, m, base, shade=None, light=None, out=True, sw=1):
        if out:
            # 角を落とした縁（上下左右だけ）
            c = self.mask()
            for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                c = ImageChops.lighter(c, ImageChops.offset(m, dx, dy))
            self.im.paste(BK, (0, 0), ImageChops.lighter(c, m))
        self.im.paste(base, (0, 0), m)
        if shade is not None:
            s = ImageChops.subtract(m, ImageChops.offset(m, -sw, -sw))
            self.im.paste(shade, (0, 0), s)
        if light is not None:
            s = ImageChops.subtract(m, ImageChops.offset(m, sw, sw))
            self.im.paste(light, (0, 0), s)


class Art:
    def __init__(self, s, w=64, up=52, dn=14):
        self.s = s
        self.W, self.H = int(w * s) + 4, int((up + dn) * s) + 4
        self.ox, self.oy = self.W // 2, int(up * s) + 2
        self.px = Pix(self.W, self.H)
        self.sw = 2 if s > 1.5 else 1
        self.big = s > 1.5
        self.xf(0, (0, 0))

    def xf(self, deg, piv, off=(0, 0)):
        a = math.radians(deg)
        self.c, self.n, self.piv, self.off = math.cos(a), math.sin(a), piv, off

    def P(self, x, y):
        x, y = x - self.piv[0], y - self.piv[1]
        u = x * self.c + y * self.n + self.piv[0] + self.off[0]
        v = -x * self.n + y * self.c + self.piv[1] + self.off[1]
        return self.ox + u * self.s, self.oy - v * self.s

    def mask(self):
        return self.px.mask()

    def poly(self, pts, m=None):
        m = m or self.mask()
        ImageDraw.Draw(m).polygon([self.P(*p) for p in pts], fill=255)
        return m

    def ell(self, x, y, rx, ry, m=None, n=40):
        return self.poly([(x + rx * math.cos(2 * math.pi * k / n), y + ry * math.sin(2 * math.pi * k / n)) for k in range(n)], m)

    def rrect(self, x0, y0, x1, y1, r, m=None):
        pts = []
        for cx, cy, a in ((x1 - r, y1 - r, 0), (x0 + r, y1 - r, 90), (x0 + r, y0 + r, 180), (x1 - r, y0 + r, 270)):
            for k in range(5):
                q = math.radians(a + k * 22.5)
                pts.append((cx + r * math.cos(q), cy + r * math.sin(q)))
        return self.poly(pts, m)

    def cap(self, x0, y0, x1, y1, w, m=None):
        a = math.atan2(y1 - y0, x1 - x0)
        pts = []
        for cx, cy, b in ((x1, y1, a - math.pi / 2), (x0, y0, a + math.pi / 2)):
            for k in range(7):
                q = b + math.pi * k / 6
                pts.append((cx + w / 2 * math.cos(q), cy + w / 2 * math.sin(q)))
        return self.poly(pts, m)

    def part(self, m, base, shade=None, light=None, out=True):
        self.px.part(m, base, shade, light, out, self.sw)

    def fill(self, m, c, clip=None):
        self.px.im.paste(c, (0, 0), ImageChops.multiply(m, clip) if clip else m)

    def rim(self, m, c, clip=None):
        o = self.mask()
        for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
            o = ImageChops.lighter(o, ImageChops.offset(m, dx, dy))
        self.fill(ImageChops.subtract(o, m), c, clip)

    def ln(self, x0, y0, x1, y1, c, w=0.8):
        ImageDraw.Draw(self.px.im).line([self.P(x0, y0), self.P(x1, y1)], fill=c, width=max(1, int(round(w * self.s))))


HIP, TORSO, HK = 15.6, 11.6, 1.0          # 腰の高さ、胴の長さ、頭の倍率
TOTAL = 39.5

# 足（前 x, 上がり）（後ろ x, 上がり）、腰の沈み、胴の傾き、頭の傾き、手（前、奥。腰からの位置）、銃の角度（None は持たない）
SIDE = {
    "A": dict(f=((6.8, 0), (-6.0, 2.2)), dn=1.0, lean=10, tilt=4, h=((8.4, 5.6), (12.2, 6.8)), gun=4),
    "B": dict(f=((1.6, 0), (-3.6, 4.4)), dn=0.0, lean=8, tilt=2, h=((8.2, 6.0), (12.0, 7.2)), gun=4),
    "C": dict(f=((-6.0, 2.2), (6.8, 0)), dn=1.0, lean=10, tilt=4, h=((8.4, 5.6), (12.2, 6.8)), gun=4),
    "D": dict(f=((-3.6, 4.4), (1.6, 0)), dn=0.0, lean=8, tilt=2, h=((8.2, 6.0), (12.0, 7.2)), gun=4),
    "E": dict(f=((6.2, 0), (-5.8, 0)), dn=1.6, lean=5, tilt=2, h=((7.4, 7.0), (12.4, 7.6)), gun=0),
    "F": dict(f=((6.6, 0), (-6.6, 0)), dn=2.2, lean=-4, tilt=-3, h=((6.4, 7.6), (11.4, 8.8)), gun=6),
    "G": dict(f=((7.0, 3.0), (-4.4, 0)), dn=1.4, lean=-24, tilt=-26, h=((9.6, 13.4), (-8.6, 13.0)), gun=None),
    "W": dict(f=((4.4, 0), (-4.4, 0)), dn=0.2, lean=0, tilt=-4, h=((5.4, 19.5), (4.6, 1.2)), gun=80),
    "Y": dict(f=((2.2, 1.6), (-1.6, -0.4)), dn=0.0, lean=72, tilt=8, h=((6.6, 12.6), (6.0, 17.6)), gun=70),
}
SIDE["U"] = dict(SIDE["Y"], lean=54, tilt=2)                 # 泳いで上がる・下がる
SIDE["N"] = dict(SIDE["Y"], lean=92, tilt=14)
MOOD = {"G": "miss", "F": "fire"}


def rot(p, deg, piv):
    a = math.radians(deg)
    x, y = p[0] - piv[0], p[1] - piv[1]
    return x * math.cos(a) + y * math.sin(a) + piv[0], -x * math.sin(a) + y * math.cos(a) + piv[1]


def plate(a, m, seat, d=2.6, back=False):
    """甲冑：席の薄い色を地に、左上だけ白、右下は暗い"""
    sh = SH[seat]
    if back:
        a.part(m, sh[2], BK if a.big else None)
        return
    a.part(m, sh[0], sh[2] if a.s > 0.6 else None)
    if a.s > 0.55:
        q = max(1, int(round(d * a.s)))
        o = max(1, int(round(0.5 * a.s))) if a.big else 0
        hi = ImageChops.multiply(m, ImageChops.offset(m, -q, -q))
        if o:
            hi = ImageChops.multiply(hi, ImageChops.offset(m, o, o))
        a.fill(hi, WH)


def visor(a, pts, mood, seat, gx, y0, y1, clip):
    """面：目は描かない。撃つと白く光り、外すと消える"""
    v = a.poly(pts)
    a.rim(v, BK, clip)
    a.fill(v, {"miss": SH[seat][2], "fire": WH}.get(mood, VI), clip)
    if mood in ("ok", "good") and a.s > 1.3:                 # 細いつや 1 本
        w = 0.9 if mood == "ok" else 2.4
        a.fill(a.poly([(gx, y1), (gx - w, y1), (gx - w - 1.4, y0), (gx - 1.4, y0)]), WH, v)


def head(a, view, seat, mood, cx, cy, k=1.0):
    sh = SH[seat]

    def T(pts):
        return [(cx + x * k, cy + y * k) for x, y in pts]
    if view == "side":
        m = a.poly(T([(-5.4, 0.8), (-4.9, 3.6), (-3.0, 5.5), (0.2, 6.1), (3.2, 5.4), (5.2, 3.4), (5.9, 1.6), (5.6, -2.0), (4.6, -4.6), (1.6, -5.4), (-2.6, -4.6), (-4.6, -3.4)]))
        plate(a, m, seat, 5.0 * k)
        jaw = a.poly(T([(0.2, -1.8), (7, -1.8), (6, -7), (-0.8, -7)]))
        a.fill(jaw, sh[0], ImageChops.multiply(m, ImageChops.offset(m, -a.sw, -a.sw)))
        a.part(a.poly(T([(-0.6, 2.2), (6.3, 1.8), (5.2, 3.8), (0.0, 4.2)])), sh[1], sh[2] if a.big else None, out=a.big)
        visor(a, T([(0.8, 1.7), (6.2, 1.5), (5.9, -0.7), (4.4, -1.9), (1.6, -1.2)]), mood, seat, cx + 5.0 * k, cy - 2 * k, cy + 1.8 * k, m)
        a.part(a.poly(T([(-3.6, 1.2), (-1.4, 1.2), (-0.8, 0), (-1.4, -2.2), (-3.6, -2.2), (-4.2, -0.6)])), sh[1], sh[2] if a.big else None, out=a.s > 0.9)
        if a.s > 1.3:
            for y in (-3.2, -4.2):
                a.ln(cx + 3.0 * k, cy + y * k, cx + 4.9 * k, cy + y * k, BK, 0.45)
        return
    m = a.poly(T([(-5.4, 0.6), (-4.9, 3.4), (-2.9, 5.5), (0, 6.1), (2.9, 5.5), (4.9, 3.4), (5.4, 0.6), (5.0, -2.6), (2.8, -5.4), (-2.8, -5.4), (-5.0, -2.6)]))
    plate(a, m, seat, 4.2 * k)
    if view == "back":
        a.fill(a.poly(T([(-7, -2.2), (7, -2.2), (7, -8), (-7, -8)])), sh[2], m)
        a.fill(a.poly(T([(-1.0, 7), (1.0, 7), (1.2, -2.2), (-1.2, -2.2)])), sh[1], ImageChops.multiply(m, ImageChops.offset(m, 0, a.sw)))
        return
    inner = ImageChops.multiply(m, ImageChops.offset(m, -a.sw, 0))
    a.fill(a.poly(T([(-7, -2.2), (7, -2.2), (7, -8), (-7, -8)])), sh[0], ImageChops.multiply(inner, ImageChops.offset(m, a.sw, 0)))
    a.part(a.poly(T([(-5.0, 2.9), (0, 1.9), (5.0, 2.9), (3.6, 4.4), (0, 3.7), (-3.6, 4.4)])), sh[1], sh[2] if a.big else None, out=a.big)
    visor(a, T([(-4.6, 2.2), (0, 1.3), (4.6, 2.2), (4.2, -0.4), (1.5, -2.0), (-1.5, -2.0), (-4.2, -0.4)]), mood, seat, cx + 3.6 * k, cy - 2 * k, cy + 2.2 * k, m)
    if a.s > 1.3:
        for y in (-3.3, -4.3):
            a.ln(cx - 1.3 * k, cy + y * k, cx + 1.3 * k, cy + y * k, BK, 0.45)


def gun(a, x, y, deg, seat, L=1.0):
    """長めの銃。(x, y) は握り"""
    sh = SH[seat]

    def Q(u, v):
        c, n = math.cos(math.radians(deg)), math.sin(math.radians(deg))
        return x + u * L * c - v * n, y + u * L * n + v * c
    a.part(a.poly([Q(-5.0, 1.4), Q(-1, 1.8), Q(-1, -0.8), Q(-5.0, -1.8)]), sh[2])          # 床尾
    a.part(a.poly([Q(6.0, 1.9), Q(13.0, 1.9), Q(13.0, -0.5), Q(6.0, -0.5)]), sh[0], sh[2] if a.big else None)     # 筒
    a.part(a.poly([Q(11.4, 2.5), Q(13.6, 2.5), Q(13.6, -1.1), Q(11.4, -1.1)]), sh[0])
    a.part(a.poly([Q(-1.6, 2.6), Q(8.0, 2.6), Q(8.0, -1.4), Q(-1.6, -1.4)]), BK)              # 銃身は墨
    if a.s > 0.6:
        a.fill(a.poly([Q(-1.2, 2.6), Q(7.6, 2.6), Q(7.6, 1.7), Q(-1.2, 1.7)]), sh[0])
    if a.s > 0.9:
        a.fill(a.poly([Q(1.6, 1.0), Q(3.4, 1.0), Q(3.4, 0.0), Q(1.6, 0.0)]), YL)


def leg(a, hip, foot, seat, back):
    """腰から足首へ、膝を前に折った 2 節"""
    sh = SH[seat]
    ax, ay = foot[0] - 0.4, foot[1] + 2.8
    dx, dy = ax - hip[0], ay - hip[1]
    d, L = math.hypot(dx, dy), 7.1
    q = math.sqrt(max(0.0, L * L - min(d / 2, L) ** 2))
    kx, ky = hip[0] + dx / 2 - dy / d * q, hip[1] + dy / 2 + dx / d * q
    a.part(a.cap(hip[0], hip[1], kx, ky, 5.0), sh[2] if back else sh[1], None if back else sh[2])
    ux, uy = ax - kx, ay - ky
    n = math.hypot(ux, uy) or 1
    px, py = -uy / n, ux / n
    shin = a.poly([(kx + px * 2.5, ky + py * 2.5), (ax + px * 2.7, ay + py * 2.7), (ax - px * 2.7, ay - py * 2.7), (kx - px * 2.3, ky - py * 2.3)])
    a.poly([(foot[0] - 3.2, foot[1]), (foot[0] + 5.0, foot[1]), (foot[0] + 4.6, foot[1] + 2.0), (foot[0] + 2.0, foot[1] + 3.8), (foot[0] - 3.0, foot[1] + 3.8)], shin)
    plate(a, shin, seat, 2.4, back)
    if a.s > 0.9:
        plate(a, a.poly([(kx - 1.8, ky + 2.2), (kx + 2.4, ky + 1.8), (kx + 2.8, ky - 0.8), (kx + 0.6, ky - 2.2), (kx - 2.0, ky - 1.2)]), seat, 1.6, back)
    if a.big and not back:
        a.ln(foot[0] - 2.8, foot[1] + 0.8, foot[0] + 4.6, foot[1] + 0.8, sh[2], 0.6)


def side(a, pose, seat, mood):
    p, sh = SIDE[pose], SH[seat]
    hip = (0.0, HIP - p["dn"])
    fly = pose in "YUN"
    lean = p["lean"]
    (fx, fl), (bx, bl) = p["f"]
    a.xf(lean if fly else 0, hip)
    leg(a, (-0.8, hip[1]), (bx, bl), seat, True)

    def up(q):                                               # 腰からの位置 → 世界
        return q[0], hip[1] + q[1]
    a.xf(lean, hip)
    sx, sy = 0.2, hip[1] + TORSO - 2.4                       # 肩
    gx, gy = up(p["h"][0])
    ox, oy = up(p["h"][1])
    # 奥の腕
    a.part(a.cap(sx + 1.6, sy, ox, oy, 3.0), sh[2])
    # 背の箱
    a.part(a.poly([(-3.6, hip[1] + 1.8), (-7.6, hip[1] + 3.0), (-8.0, hip[1] + 9.0), (-6.4, hip[1] + 11.0), (-3.4, hip[1] + 11.0)]), sh[0], sh[2])
    a.xf(lean if fly else 0, hip)
    leg(a, (0.6, hip[1]), (fx, fl), seat, False)
    a.xf(lean, hip)
    # 胴：胸が張り、腰が細い
    y = hip[1]
    m = a.poly([(-3.8, y - 1.6), (-3.6, y + 3.2), (-5.0, y + 8.0), (-3.8, y + TORSO - 0.6), (2.6, y + TORSO - 0.4), (5.6, y + 8.2), (5.4, y + 5.0), (3.6, y + 2.8), (3.8, y - 1.6)])
    a.part(m, sh[1], sh[2], sh[0] if a.big else None)
    a.fill(a.poly([(-9, y + 0.2), (9, y + 0.2), (9, y + 3.0), (-9, y + 3.0)]), sh[2], m)
    if a.s > 0.9:
        a.fill(a.poly([(1.4, y - 0.2), (3.6, y - 0.2), (3.6, y + 1.4), (1.4, y + 1.4)]), YL, m)
    if a.big:
        a.fill(a.poly([(1.2, y + 5.2), (9, y + 5.8), (9, y + 6.3), (1.2, y + 5.8)]), sh[2], m)
    # 頭：首の所を胴と一緒に動かし、傾きは別に
    nx, ny = rot((0.8, y + TORSO + 4.6 * HK), lean, hip)
    if fly:
        nx, ny = nx - 1.2, ny + 1.6
    a.xf(p["tilt"], (nx, ny))
    head(a, "side", seat, mood, nx, ny, HK)
    a.xf(lean, hip)
    if p["gun"] is not None:
        g_ = math.radians(p["gun"] + (lean if not fly else 0))
        gun(a, gx - 1.5 * math.sin(g_), gy + 1.5 * math.cos(g_), math.degrees(g_), seat, 0.95)
        if pose not in "WYUN":
            a.part(a.poly([(ox - 1.5, oy + 0.2), (ox + 1.4, oy + 0.2), (ox + 1.2, oy - 1.9), (ox - 1.3, oy - 1.9)]), sh[2])
    # 前の腕：肌の上腕、暗い手袋
    ex, ey = (sx + gx) / 2 - 1.4, (sy + gy) / 2 - 1.8
    if pose in "GW":
        ex, ey = (sx + gx) / 2 + 1.2, (sy + gy) / 2 - 0.6
    a.part(a.cap(sx, sy, ex, ey, 3.4), SK)
    a.part(a.cap(ex, ey, gx, gy, 3.4), sh[2], None, sh[1] if a.big else None)
    # 肩当て：角のある板
    plate(a, a.poly([(sx - 4.6, sy - 0.6), (sx - 3.8, sy + 2.8), (sx - 0.6, sy + 4.0), (sx + 2.8, sy + 2.8), (sx + 4.0, sy - 0.4), (sx + 2.4, sy - 2.2), (sx - 3.2, sy - 2.2)]), seat, 2.6)
    if a.big:
        a.ln(sx - 3.6, sy - 0.8, sx + 3.0, sy - 0.8, sh[2], 0.5)


def front(a, pose, seat, mood, back):
    sh = SH[seat]
    lift = {"A": (3.2, 0), "C": (0, 3.2), "G": (0, 2.4)}.get(pose, (0, 0))
    aim = pose in "EF"
    y = HIP - (1.0 if aim else 0.2)
    for i, q in enumerate((-1, 1)):
        fx, fy = q * (4.6 if aim else 3.9), lift[i]
        kx, ky = q * 3.6, (y + fy) / 2 + 0.8
        a.part(a.cap(q * 2.7, y, kx, ky, 5.0), sh[1], sh[2])
        m = a.poly([(kx - 2.5, ky), (kx + 2.5, ky), (fx + 2.6, fy + 3.0), (fx + 3.0, fy), (fx - 3.0, fy), (fx - 2.6, fy + 3.0)])
        plate(a, m, seat, 2.4)
        if a.s > 0.9:
            plate(a, a.poly([(kx - 2.3, ky + 1.6), (kx + 2.3, ky + 1.6), (kx + 1.9, ky - 1.0), (kx, ky - 2.0), (kx - 1.9, ky - 1.0)]), seat, 1.6)
        if a.big:
            a.ln(fx - 2.6, fy + 0.8, fx + 2.6, fy + 0.8, sh[2], 0.6)
    raised = {"G": (-1, 1), "W": (1,)}.get(pose, ())
    sy = y + TORSO - 2.4
    if back and not raised:
        gun(a, 7.6, y + 6.4, 90, seat, 1.0)
    m = a.poly([(-3.9, y - 1.6), (-3.7, y + 3.0), (-6.4, y + 8.2), (-5.4, y + TORSO - 0.6), (5.4, y + TORSO - 0.6), (6.4, y + 8.2), (3.7, y + 3.0), (3.9, y - 1.6)])
    a.part(m, sh[1], sh[2], sh[0] if a.big else None)
    a.fill(a.poly([(-9, y + 0.2), (9, y + 0.2), (9, y + 3.0), (-9, y + 3.0)]), sh[2], m)
    if back:
        a.part(a.poly([(-3.6, y + 2.6), (3.6, y + 2.6), (4.2, y + 9.0), (3.0, y + 11.6), (-3.0, y + 11.6), (-4.2, y + 9.0)]), sh[0], sh[2])
        a.fill(a.poly([(-1.8, y + 5.0), (1.8, y + 5.0), (1.8, y + 7.0), (-1.8, y + 7.0)]), VI)
    else:
        if a.s > 0.9:
            a.fill(a.poly([(-1.3, y - 0.2), (1.3, y - 0.2), (1.3, y + 1.4), (-1.3, y + 1.4)]), YL, m)
        if a.big:
            a.fill(a.poly([(-0.3, y + 4.4), (0.3, y + 4.4), (0.3, y + 10), (-0.3, y + 10)]), sh[2], m)
            a.fill(a.poly([(-5, y + 6.2), (0, y + 5.0), (5, y + 6.2), (5, y + 5.6), (0, y + 4.4), (-5, y + 5.6)]), sh[2], m)
    a.xf({"G": 14, "A": 2, "C": -2}.get(pose, 0), (0, y + TORSO))
    head(a, "back" if back else "front", seat, mood, 0, y + TORSO + 4.6 * HK, HK)
    a.xf(0, (0, 0))
    hold = not back and pose in "ABCD"
    if hold:                                                 # 銃を胸の前に斜めに
        gun(a, -4.0, y + 2.6, 34, seat, 0.86)
    for q in (-1, 1):
        s0 = (7.0 * q, sy - 0.4)
        if q in raised:
            e, h = (10.4 * q, sy + 2.6), (9.4 * q, sy + 9.4)
        elif back:
            e, h = (9.2 * q, y + 4.4), ((7.4, y + 6.4) if q > 0 else (-6.6, y + 1.4))
        elif aim:
            e, h = (8.6 * q, y + 4.4), (2.4 * q, y + 5.2)
        elif hold:
            e, h = (9.0 * q, y + 3.8), ((-4.0, y + 2.6) if q < 0 else (4.4, y + 6.8))
        else:
            e, h = (9.2 * q, y + 4.0), (6.0 * q, y + 0.8)
        a.part(a.cap(*s0, *e, 3.4), SK)
        a.part(a.cap(*e, *h, 3.4), sh[2], None, sh[1] if a.big else None)
        plate(a, a.poly([(q * 4.4, sy - 1.0), (q * 4.8, sy + 2.6), (q * 7.4, sy + 3.6), (q * 10.2, sy + 1.6), (q * 10.6, sy - 1.4), (q * 8.8, sy - 2.4)]), seat, 2.4)
    if pose == "W" and not back:
        gun(a, 9.4, sy + 9.4, 90, seat, 0.8)
        a.part(a.ell(9.4, sy + 9.4, 1.9, 1.9), sh[2])
    if aim and not back:                                     # こちらへ向いた銃口
        a.part(a.ell(0, y + 5.4, 3.0, 2.9), sh[0], sh[2])
        a.part(a.ell(0, y + 5.4, 1.7, 1.6), BK if pose == "E" else YL, out=False)


def sprite(pose, view, seat, h, flip=False):
    """人物 1 つ →（絵、描く所の型）。pose：A〜D 歩く、E 構え、F 撃つ、G 食らう、W 銃を上げる、Y 泳ぐ・飛ぶ、
    U・N その上がる・下がる。
    view：side・front・back。h は高さ（画素）。flip は右向き"""
    key = (pose, view, seat, h, flip)
    if key in _c:
        return _c[key]
    a = Art(h / TOTAL, 72, 56, 16)
    if view == "side":
        side(a, pose, seat, MOOD.get(pose, "ok"))
    else:
        front(a, pose, seat, MOOD.get(pose, "ok"), view == "back")
    im = a.px.im
    x0, y0, x1, y1 = im.point(lambda v: 0 if v == 255 else 255).getbbox()
    if pose not in "YUN":                                        # 体の真ん中が絵の真ん中に来るように
        r = max(a.ox - x0, x1 - a.ox)
        x0, x1 = a.ox - r, a.ox + r
    im = im.crop((x0, y0, x1, y1))
    if view == "side" and not flip:
        im = im.transpose(Image.FLIP_LEFT_RIGHT)
    _c[key] = (im, im.point(lambda v: 0 if v == 255 else 255))
    return _c[key]


def cut(key, a):
    im = a.px.im
    im = im.crop(im.point(lambda v: 0 if v == 255 else 255).getbbox())
    _c[key] = (im, im.point(lambda v: 0 if v == 255 else 255))
    return _c[key]


def face(seat, mood, h):
    """兜の正面（計器盤と上の帯）"""
    key = ("face", seat, mood, h)
    if key not in _c:
        a = Art(h / 12.2, 20, 18, 4)
        head(a, "front", seat, mood, 0, 6, 1.0)
        cut(key, a)
    return _c[key]


def monster(h, light, mid, dark, mood="ok"):
    """目のない怪物：甲羅、裂けた口、かぎ爪の脚（自作）"""
    key = ("mon", h, light, mid, dark)
    if key in _c:
        return _c[key]
    a = Art(h / 27.0, 50, 36, 6)
    for q in (-1, 1):                                        # かぎ爪の脚
        for x0, y0, x1, y1, x2, y2 in ((8, 11, 16.5, 14.5, 18.5, 1.5), (5, 8, 10.5, 8.0, 10.5, 0.2)):
            a.part(a.poly([(q * x0, y0 + 2), (q * x1, y1 + 1.6), (q * x2, y2), (q * (x1 - 2.6), y1 - 1.6), (q * x0, y0 - 1.6)]), dark)
    b = a.poly([(-13.0, 12.0), (-11.6, 18.0), (-7.0, 23.0), (0, 25.4), (7.0, 23.0), (11.6, 18.0), (13.0, 12.0), (8.6, 5.6), (4.0, 3.2), (-4.0, 3.2), (-8.6, 5.6)])
    a.part(b, mid, dark, light)
    if a.s > 0.35:
        for x in (-7.4, 0, 7.4):                             # 甲羅の筋
            a.fill(a.poly([(x * 0.55 - 0.9, 26), (x * 0.55 + 0.9, 26), (x + 0.5, 15.6), (x - 0.5, 15.6)]), dark, b)
    m = a.poly([(-10.8, 9.4), (-7.0, 13.6), (0, 15.4), (7.0, 13.6), (10.8, 9.4), (7.6, 6.2), (3.4, 4.8), (-3.4, 4.8), (-7.6, 6.2)])
    a.fill(m, BK, b)
    n = 7 if a.s > 0.7 else 4
    if a.s > 0.35:
        for i in range(n):                                   # 上の牙
            x = -9.0 + 18.0 * i / (n - 1)
            y = 15.8 - (abs(x) / 9.0) ** 1.6 * 4.4
            a.fill(a.poly([(x - 1.3, y), (x + 1.3, y), (x * 0.94, y - (5.2 if i % 2 == 0 else 3.6) * (1 - abs(x) / 22))]), WH, m)
        for i in range(n - 1):
            x = -5.4 + 10.8 * i / (n - 2)
            a.fill(a.poly([(x - 1.0, 5.0 + abs(x) * 0.3), (x + 1.0, 5.0 + abs(x) * 0.3), (x, 8.0 + abs(x) * 0.2)]), WH, m)
    return cut(key, a)


def barrel(h):
    key = ("bar", h)
    if key in _c:
        return _c[key]
    a = Art(h / 26.0, 30, 30, 4)
    a.part(a.rrect(-9, 0, 9, 23, 3), 9, 10, 8)
    m = a.mask()
    for y in (5.4, 16.4):
        a.part(a.rrect(-10, y, 10, y + 2.8, 1.2), 10, None)
    a.part(a.ell(0, 23, 8.4, 2.6), 8)
    if a.s > 0.6:
        a.part(a.poly([(-4.2, 8.6), (4.2, 8.6), (0, 15.2)]), YL)
    im = a.px.im
    im = im.crop(im.point(lambda v: 0 if v == 255 else 255).getbbox())
    _c[key] = (im, im.point(lambda v: 0 if v == 255 else 255))
    return _c[key]
