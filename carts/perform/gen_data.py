#!/usr/bin/env python3
"""PERFORM の表と波形を作る（build.py が組む前に呼ぶ）。

    py gen_data.py [出力のフォルダ]     → data.c と data.h（既定は build/）

外の音や絵は使わない。波形・太鼓・ブレイク・身の回りの物の音（フォーリー）は、ここの式と乱数（種を固定）で
作る。同じ版のこのファイルからは、いつも同じ byte の列になる。値の決め方はすべて [P]。

波形 RAM（64 KiB＝256 頁）の配置は README.md §05。68000 のコードは data.h の名前だけを使う。
"""

import math
import os
import random
import sys

HERE = os.path.dirname(os.path.abspath(__file__))

# ---------------------------------------------------------------- 機械の数（sdk/docs/bios-abi.md §06）
DOC_HZ = 8_000_000
OSCS = 16
SR = DOC_HZ / 8 / (OSCS + 2)          # 55,555.6 Hz（16 個を走査）
LINE_HZ = 15700.0                     # ラスタ 1 本（262 本 × 約 59.92 Hz）
TICK_LINES = 64                       # 包絡の刻み（約 245 Hz）
TICK_HZ = LINE_HZ / TICK_LINES
FAST_LINES = 8                        # 音程の細かい刻み（約 1,963 Hz）
FAST_HZ = LINE_HZ / FAST_LINES
ATT_DB = 0.5                          # 減衰の 1 段（dB）
ATT_MAX = 127

FINE = 64                             # 細かい列の表の数（ROM）
TABLE = 256                           # 1 周期の表の byte

# ---------------------------------------------------------------- 波形 RAM の配置（頁）
LAYOUT = [
    # 名前, 頁, 頁の数, 中身
    ("REC0", 0, 32, "録音 0（初めはフォーリーの鉢）"),
    ("REC1", 32, 32, "録音 1（初めは小石と息）"),
    ("BREAK", 64, 32, "ブレイク（170 BPM の 2 拍、16 分 8 つ）"),
    ("FOLEY", 96, 32, "フォーリー 4 つ（2 KiB ずつ）"),
    ("KICK", 128, 16, "キック"),
    ("SNARE", 144, 16, "スネア"),
    ("CLAP", 160, 8, "クラップ"),
    ("METAL", 168, 8, "金属の輪（ハット）"),
    ("RIM", 176, 4, "リム"),
    ("NOISE", 180, 4, "雑音の輪"),
    ("MORPH", 184, 6, "モーフの頁（BASS・LEAD・PAD に 2 頁ずつ。実行時に書く）"),
    ("COWBELL", 190, 1, "カウベルの 1 周期"),
    ("SILENT", 191, 1, "中央の値（無音）"),
    ("C_ANALOG", 192, 16, "粗い列 ANALOG"),
    ("C_PULSE", 208, 8, "粗い列 PULSE"),
    ("C_FM", 216, 8, "粗い列 FM"),
    ("C_BASIC", 224, 8, "粗い列 BASIC"),
    ("C_SYNC", 232, 8, "粗い列 SYNC"),
    ("C_GLYPH", 240, 8, "粗い列 GLYPH（実行時に文字 ROM から書く）"),
    ("C_CODE", 248, 8, "粗い列 CODE（実行時にカートリッジの命令から書く）"),
]

# 1 回で鳴らす音の標本化（T＝R のとき、1 標本の進みは FC÷512。周波数＝SR×FC÷512）
NATIVE_FC = {"KICK": 128, "SNARE": 170, "CLAP": 128, "RIM": 256, "METAL": 256, "NOISE": 256,
             "BREAK": 107, "FOLEY": 107}
REC_LINES = 2                          # 録る間隔（ラスタ 2 本ごと＝7,850 Hz。HBlank の割込みで A/D を読む）
REC_RATE = LINE_HZ / REC_LINES


def rate_of(fc):
    return SR * fc / 512.0


def fcn_of_rate(rate):
    """標本化の周波数 rate の音を、R＝7・T＝0 でそのままの高さに鳴らす FC（T のときは右へ T ずらす）。
    1 走査の進みは FC÷2^(16−T) byte。"""
    return int(round(rate * 65536 / SR))


# ---------------------------------------------------------------- 小さな道具
def clamp8(x):
    """-1〜1 → 1〜255（中央 128。0 はオシレータを止める印なので使わない）。"""
    v = int(round(128 + x * 127))
    return 1 if v < 1 else 255 if v > 255 else v


def normalize(xs, peak=0.98):
    m = max(1e-9, max(abs(x) for x in xs))
    return [x * peak / m for x in xs]


def dc_remove(xs):
    m = sum(xs) / len(xs)
    return [x - m for x in xs]


def to_bytes(xs):
    return bytes(clamp8(x) for x in xs)


def soft(x, k=1.0):
    return math.tanh(k * x) / math.tanh(k) if k > 0 else x


class Biquad:
    """RBJ の 2 次の濾波器。"""

    def __init__(self, kind, f, q, fs):
        w = 2 * math.pi * f / fs
        cw, sw = math.cos(w), math.sin(w)
        al = sw / (2 * q)
        if kind == "lp":
            b = [(1 - cw) / 2, 1 - cw, (1 - cw) / 2]
        elif kind == "hp":
            b = [(1 + cw) / 2, -(1 + cw), (1 + cw) / 2]
        else:  # bp（山の高さ 1）
            b = [al, 0.0, -al]
        a = [1 + al, -2 * cw, 1 - al]
        self.b = [x / a[0] for x in b]
        self.a = [1.0, a[1] / a[0], a[2] / a[0]]
        self.z = [0.0, 0.0]

    def run(self, xs):
        b0, b1, b2 = self.b
        _, a1, a2 = self.a
        z1, z2 = self.z
        out = []
        for x in xs:
            y = b0 * x + z1
            z1 = b1 * x - a1 * y + z2
            z2 = b2 * x - a2 * y
            out.append(y)
        self.z = [z1, z2]
        return out


def filt(kind, f, q, fs, xs):
    return Biquad(kind, f, q, fs).run(xs)


def fit(xs, n):
    """長さ n にし、終わりを中央へ下ろす（1 回で鳴らす音の終わりでクリックしない）。"""
    xs = (xs + [0.0] * n)[:n]
    fade = min(64, n // 8)
    for i in range(fade):
        xs[n - 1 - i] *= i / fade
    return xs


# ---------------------------------------------------------------- 1 周期の表（加算合成）
SIN = [math.sin(2 * math.pi * i / TABLE) for i in range(TABLE)]
COS = [math.cos(2 * math.pi * i / TABLE) for i in range(TABLE)]


def additive(amps, cos_phase=False):
    """amps[k-1] が k 倍音の大きさ。"""
    out = [0.0] * TABLE
    tab = COS if cos_phase else SIN
    for k, a in enumerate(amps, start=1):
        if abs(a) < 1e-7:
            continue
        idx = 0
        for n in range(TABLE):
            out[n] += a * tab[idx]
            idx = (idx + k) & (TABLE - 1)
    return out


H = 48                                 # 帯域を限った波の倍音の数


def saw_amps(h=H):
    return [((-1) ** (k + 1)) * 2 / (math.pi * k) for k in range(1, h + 1)]


def square_amps(h=H):
    return [4 / (math.pi * k) if k % 2 else 0.0 for k in range(1, h + 1)]


def tri_amps(h=H):
    return [(8 / (math.pi * k) ** 2) * (-1) ** ((k - 1) // 2) if k % 2 else 0.0 for k in range(1, h + 1)]


def pulse_wave(w, h=H):
    """幅 w の矩形（直流を除く）。"""
    amps = [(2 / (math.pi * k)) * math.sin(math.pi * k * w) for k in range(1, h + 1)]
    out = additive(amps, cos_phase=True)
    return out


def oversampled(fn, over=8):
    """fn(t)（t は 0〜1）を over 倍で取り、平均して 256 点に（荒い帯域の制限）。"""
    out = []
    for n in range(TABLE):
        s = 0.0
        for j in range(over):
            s += fn((n + j / over) / TABLE)
        out.append(s / over)
    return out


def series_basic():
    keys = [additive([1.0]), additive(tri_amps()), additive(saw_amps()), additive(square_amps()),
            pulse_wave(0.125)]
    keys = [normalize(dc_remove(k)) for k in keys]
    out = []
    for i in range(FINE):
        x = i / (FINE - 1) * (len(keys) - 1)
        j = min(int(x), len(keys) - 2)
        f = x - j
        out.append([(1 - f) * a + f * b for a, b in zip(keys[j], keys[j + 1])])
    return out


def series_analog():
    """のこぎり波を共振のある 2 次の低域通過に通す。0 が暗く、63 が明るい。"""
    out = []
    saw = saw_amps(64)
    q = 2.8
    for i in range(FINE):
        c = 1.0 * (48.0 ** (i / (FINE - 1)))
        amps = []
        for k, a in enumerate(saw, start=1):
            r = k / c
            hm = 1 / math.sqrt((1 - r * r) ** 2 + (r / q) ** 2)
            amps.append(a * hm)
        out.append(additive(amps))
    return out


def series_pulse():
    out = []
    for i in range(FINE):
        w = 0.5 * (0.06 ** (i / (FINE - 1)))
        out.append(dc_remove(pulse_wave(w)))
    return out


def series_sync():
    out = []
    for i in range(FINE):
        r = 1.0 + 4.0 * (i / (FINE - 1)) ** 1.2
        out.append(dc_remove(oversampled(lambda t: 2 * ((r * t) % 1.0) - 1)))
    return out


def series_fm():
    out = []
    for i in range(FINE):
        idx = 9.0 * (i / (FINE - 1)) ** 1.5
        out.append(dc_remove(oversampled(
            lambda t: math.sin(2 * math.pi * t + idx * math.sin(2 * math.pi * 2 * t)), 4)))
    return out


VOWELS = [  # (F1, F2, F3) Hz
    (730, 1090, 2440), (530, 1840, 2480), (270, 2290, 3010), (570, 840, 2410), (300, 870, 2240)]


def series_vox():
    out = []
    f0 = 110.0
    rnd = random.Random(85)
    phases = [rnd.random() * 2 * math.pi for _ in range(40)]
    for i in range(FINE):
        x = i / (FINE - 1) * (len(VOWELS) - 1)
        j = min(int(x), len(VOWELS) - 2)
        f = x - j
        fm = [(1 - f) * a + f * b for a, b in zip(VOWELS[j], VOWELS[j + 1])]
        wave = [0.0] * TABLE
        for k in range(1, 41):
            hz = k * f0
            a = 0.0
            for g, F, B in zip((1.0, 0.6, 0.35), fm, (90, 110, 150)):
                a += g / math.sqrt(1 + ((hz - F) / B) ** 2)
            a /= k ** 0.3
            p = phases[k - 1]
            idx = 0
            for n in range(TABLE):
                wave[n] += a * math.sin(2 * math.pi * k * n / TABLE + p)
        out.append(wave)
    return out


def series_fold():
    def tri(t):
        t = t % 1.0
        return 4 * t - 1 if t < 0.5 else 3 - 4 * t

    def fold(v):
        while v > 1 or v < -1:
            v = 2 - v if v > 1 else -2 - v
        return v

    out = []
    for i in range(FINE):
        g = 1.0 + 7.0 * (i / (FINE - 1)) ** 1.3
        out.append(dc_remove(oversampled(lambda t: fold(g * tri(t)), 4)))
    return out


def image_rows():
    """自分で描いた 256×64 の絵（明るさ 0〜1）。上から空（左から明るくなる）、日、山の稜線、畑の畝（下ほど
    細かい縞）。1 行が 1 周期の表になる（IMAGE の列。モーフで絵を上から下へなめる）"""
    rows = []
    for y in range(FINE):
        row = []
        for x in range(TABLE):
            u = x / TABLE
            ridge = 30 + 6 * math.sin(2 * math.pi * 1.5 * u + 0.7) + 3 * math.sin(2 * math.pi * 4 * u + 2.1)
            if y < ridge:
                v = 0.15 + 0.6 * u                                   # 空
                d = math.hypot(x - 170, (y - 17) * 1.2)
                if d < 15:
                    v = 1.0                                          # 日
                elif d < 19:
                    v = max(v, 0.85 - (d - 15) * 0.1)                # 日のにじみ
            else:
                depth = (y - ridge) / max(1.0, FINE - ridge)        # 0（稜線）〜1（手前）
                lines = 2 + 14 * depth                               # 畝の数（手前ほど多い）
                v = 0.25 + 0.35 * (0.5 + 0.5 * math.cos(2 * math.pi * lines * (u - 0.5) / (0.4 + depth)))
                if y < ridge + 2:
                    v = 0.05                                         # 稜線の影
            row.append(v)
        rows.append(row)
    return rows


def series_image():
    out = []
    for row in image_rows():
        sm = [(row[i - 1] + 2 * row[i] + row[(i + 1) % TABLE]) / 4 for i in range(TABLE)]   # 角を少し丸める
        out.append(dc_remove([2 * v - 1 for v in sm]))
    return out


SERIES = [  # 番号は main.c の SER_* と同じ順
    ("BASIC", series_basic),
    ("ANALOG", series_analog),
    ("PULSE", series_pulse),
    ("SYNC", series_sync),
    ("FM", series_fm),
    ("VOX", series_vox),
    ("FOLD", series_fold),
    ("IMAGE", series_image),
]
COARSE = {"ANALOG": "C_ANALOG", "PULSE": "C_PULSE", "FM": "C_FM", "BASIC": "C_BASIC", "SYNC": "C_SYNC"}


# ---------------------------------------------------------------- 太鼓（1 回で鳴らす）
def render_kick(fs, n):
    out = []
    ph = 0.0
    rnd = random.Random(1)
    for i in range(n):
        t = i / fs
        f = 46 + 115 * math.exp(-t / 0.032) + 420 * math.exp(-t / 0.0035)
        ph += 2 * math.pi * f / fs
        a = (1 - math.exp(-t / 0.0007)) * math.exp(-t / 0.17)
        click = (rnd.random() * 2 - 1) * math.exp(-t / 0.0015) * 0.35
        out.append(soft(math.sin(ph) * a * 1.25 + click, 1.4))
    return fit(normalize(out), n)


def render_snare(fs, n, seed=2, tone=1.0, noise=1.0, decay=0.075):
    rnd = random.Random(seed)
    wn = [rnd.random() * 2 - 1 for _ in range(n)]
    hp = filt("hp", 1300, 0.7, fs, wn)
    bp = filt("bp", 4200, 0.9, fs, wn)
    out = []
    p1 = p2 = 0.0
    for i in range(n):
        t = i / fs
        f1 = 182 + 40 * math.exp(-t / 0.01)
        p1 += 2 * math.pi * f1 / fs
        p2 += 2 * math.pi * 334 / fs
        body = (math.sin(p1) * 0.7 * math.exp(-t / 0.045) + math.sin(p2) * 0.3 * math.exp(-t / 0.028)) * tone
        nz = (hp[i] * 0.8 + bp[i] * 0.5) * math.exp(-t / decay) * noise
        att = 1 - math.exp(-t / 0.0005)
        out.append(soft((body + nz) * att * 1.3, 1.6))
    return fit(normalize(out), n)


def render_clap(fs, n):
    rnd = random.Random(3)
    wn = [rnd.random() * 2 - 1 for _ in range(n)]
    bp = filt("bp", 1150, 1.4, fs, wn)
    out = []
    for i in range(n):
        t = i / fs
        e = 0.0
        for k, t0 in enumerate((0.0, 0.009, 0.018)):
            if t >= t0:
                e = max(e, math.exp(-(t - t0) / 0.0032) * (0.8 + 0.1 * k))
        if t >= 0.023:
            e = max(e, 0.9 * math.exp(-(t - 0.023) / 0.045))
        out.append(bp[i] * e)
    return fit(normalize([soft(x * 2.0, 1.2) for x in normalize(out)]), n)


def render_rim(fs, n):
    out = []
    rnd = random.Random(4)
    for i in range(n):
        t = i / fs
        x = (math.sin(2 * math.pi * 1650 * t) * math.exp(-t / 0.007)
             + 0.6 * math.sin(2 * math.pi * 490 * t) * math.exp(-t / 0.011)
             + (rnd.random() * 2 - 1) * math.exp(-t / 0.0008) * 0.5)
        out.append(x)
    return fit(normalize(out), n)


def periodic_filter(kind, f, q, fs, xs, passes=1):
    """輪の音を、つなぎ目が出ないように 3 周回してから最後の 1 周を取る。"""
    for _ in range(passes):
        bq = Biquad(kind, f, q, fs)
        bq.run(xs)
        bq.run(xs)
        xs = bq.run(xs)
    return xs


def render_metal(fs, n):
    base = fs / n
    freqs = [205.3, 304.4, 369.6, 522.7, 540.0, 800.0]
    out = [0.0] * n
    for f in freqs:
        for mult in (1.0, 2.13):           # 上の組（ハットらしい密度）
            k = max(1, round(f * mult * 2.0 / base))
            for i in range(n):
                out[i] += 1.0 if ((i * k) % n) < n // 2 else -1.0
    out = periodic_filter("hp", 6500, 0.7, fs, dc_remove(out), passes=2)
    return normalize(out)


def render_noise(n, seed=5):
    rnd = random.Random(seed)
    return normalize([rnd.random() * 2 - 1 for _ in range(n)])


def render_cowbell():
    amps = [0.0] * H
    for k in range(1, H + 1):
        # 2 倍と 3 倍の矩形（540 Hz と 810 Hz の 808 風。基音 270 Hz）
        if k % 2 == 0 and (k // 2) % 2 == 1:
            amps[k - 1] += 4 / (math.pi * (k // 2))
        if k % 3 == 0 and (k // 3) % 2 == 1:
            amps[k - 1] += 0.8 * 4 / (math.pi * (k // 3))
    return normalize(dc_remove(additive(amps)))


# ---------------------------------------------------------------- ブレイク（自作。170 BPM の 2 拍）
def simple_room(xs, fs, mix=0.22, seed=6):
    """短い部屋の響き（櫛形 4 本と全域通過 2 本）。"""
    combs = [int(fs * d) for d in (0.0297, 0.0371, 0.0411, 0.0437)]
    out = [0.0] * len(xs)
    for d in combs:
        buf = [0.0] * d
        j = 0
        g = 0.72
        lp = 0.0
        for i, x in enumerate(xs):
            y = buf[j]
            lp = lp * 0.4 + y * 0.6
            buf[j] = x + lp * g
            out[i] += y
            j = (j + 1) % d
    for d, g in ((int(fs * 0.005), 0.7), (int(fs * 0.0017), 0.7)):
        buf = [0.0] * d
        j = 0
        res = []
        for x in out:
            b = buf[j]
            y = -g * x + b
            buf[j] = x + g * y
            res.append(y)
            j = (j + 1) % d
        out = res
    return [x + mix * y * 0.25 for x, y in zip(xs, out)]


def render_break(fs, n):
    step = n // 8                              # 16 分音符 1 つ＝1,024 標本
    rnd = random.Random(170)
    kick = render_kick(fs, int(fs * 0.25))
    snare = render_snare(fs, int(fs * 0.24), seed=12, tone=0.8, noise=1.2, decay=0.09)
    ghost = filt("lp", 2500, 0.7, fs, render_snare(fs, int(fs * 0.12), seed=13, tone=0.5, decay=0.04))
    hat_src = render_noise(int(fs * 0.12), seed=14)
    hat = filt("hp", 4000, 0.8, fs, hat_src)
    hat = [x * math.exp(-i / fs / 0.022) for i, x in enumerate(hat)]
    ohat = filt("hp", 3500, 0.8, fs, render_noise(int(fs * 0.3), seed=15))
    ohat = [x * math.exp(-i / fs / 0.11) for i, x in enumerate(ohat)]
    # 歩：(歩, 音, 大きさ)。キックは 1 拍目と 2 拍目の後ろ、スネアは 2 拍目。ゴーストとハットで埋める
    hits = [(0, kick, 1.0), (0, hat, 0.45), (1, ghost, 0.28), (2, hat, 0.55), (2, kick, 0.55),
            (3, ghost, 0.35), (4, snare, 1.0), (4, hat, 0.4), (5, ghost, 0.22), (6, kick, 0.85),
            (6, hat, 0.5), (7, ohat, 0.45), (7, ghost, 0.3)]
    mix = [0.0] * (n + 4096)
    for st, snd, g in hits:
        off = st * step + int(rnd.random() * fs * 0.0025)        # 人の手のずれ（0〜2.5 ms 遅く）
        g *= 0.88 + 0.24 * rnd.random()
        for i, x in enumerate(snd):
            mix[off + i] += x * g
    # 最後の歩の尾を頭に回す（輪にしても切れ目が出にくい）
    for i in range(4096):
        mix[i] += mix[n + i] * 0.6
    mix = simple_room(mix[:n], fs, mix=0.3)
    hiss = [(rnd.random() * 2 - 1) * 0.004 for _ in range(n)]
    out = [soft(x * 1.6, 1.8) + h for x, h in zip(normalize(mix), hiss)]
    return normalize(out)


# ---------------------------------------------------------------- フォーリー（身の回りの物の音。自作）
def modal(fs, n, modes, strike=0.6, seed=0):
    """(周波数, 時定数, 大きさ) の減衰する正弦の和と、打つ音。"""
    rnd = random.Random(seed)
    out = []
    phs = [rnd.random() * 2 * math.pi for _ in modes]
    for i in range(n):
        t = i / fs
        x = 0.0
        for (f, tau, g), p in zip(modes, phs):
            if f < fs * 0.48:
                x += g * math.sin(2 * math.pi * f * t + p) * math.exp(-t / tau)
        x += (rnd.random() * 2 - 1) * math.exp(-t / 0.0012) * strike
        out.append(x * (1 - math.exp(-t / 0.0004)))
    return out


def place(dst, src, at, g=1.0):
    for i, x in enumerate(src):
        if 0 <= at + i < len(dst):
            dst[at + i] += x * g


def render_foley(fs, seg):
    """2 KiB ずつ 4 つ：木を叩く、ガラス、水の滴、紙。"""
    out = []
    # 0：木の箱を 2 回叩く
    a = [0.0] * seg
    knock = modal(fs, seg, [(410, 0.03, 1.0), (1130, 0.018, 0.6), (2370, 0.01, 0.35), (3200, 0.006, 0.2)], 0.5, 21)
    place(a, knock, 0)
    place(a, modal(fs, seg // 2, [(450, 0.025, 1.0), (1210, 0.015, 0.5), (2500, 0.008, 0.3)], 0.4, 22), seg // 2, 0.7)
    out += fit(normalize(a), seg)
    # 1：グラスを当てる
    b = modal(fs, seg, [(2210, 0.12, 1.0), (3420, 0.08, 0.6), (4980, 0.05, 0.4), (1290, 0.15, 0.2)], 0.3, 23)
    place(b, modal(fs, seg // 3, [(2260, 0.06, 0.6), (3500, 0.04, 0.4)], 0.2, 24), seg * 2 // 3, 0.5)
    out += fit(normalize(b), seg)
    # 2：水の滴（上がる正弦の粒）
    c = [0.0] * seg
    rnd = random.Random(25)
    for at, f0 in ((0, 700), (int(seg * 0.42), 900), (int(seg * 0.7), 620)):
        drop = []
        ph = 0.0
        for i in range(int(fs * 0.04)):
            t = i / fs
            f = f0 * (1 + 1.6 * (1 - math.exp(-t / 0.012)))
            ph += 2 * math.pi * f / fs
            drop.append(math.sin(ph) * math.exp(-t / 0.012) * (1 - math.exp(-t / 0.0006)))
        place(c, drop, at, 0.7 + 0.3 * rnd.random())
    out += fit(normalize(c), seg)
    # 3：紙をこする（帯域の雑音を粒で揺らす）
    d = render_noise(seg, 26)
    d = filt("bp", 3000, 0.8, fs, d)
    rnd = random.Random(27)
    env = []
    g = 0.0
    for i in range(seg):
        if i % 64 == 0:
            g = rnd.random() ** 3
        env.append(g)
    sm = 0.0
    e2 = []
    for x in env:
        sm = sm * 0.9 + x * 0.1
        e2.append(sm)
    out += fit(normalize([x * y for x, y in zip(d, e2)]), seg)
    return out


def render_bowl(fs, n):
    """REC0 の初め：金属の鉢を叩いて鳴らし続ける。"""
    a = modal(fs, n, [(523, 0.9, 1.0), (1411, 0.6, 0.55), (2600, 0.35, 0.35), (3900, 0.2, 0.2),
                      (528, 0.9, 0.8)], 0.25, 31)
    place(a, modal(fs, n // 2, [(523, 0.5, 0.4), (1411, 0.3, 0.3)], 0.1, 32), n // 2, 0.6)
    return normalize(a)


def render_pebbles(fs, n):
    """REC1 の初め：小石の粒と息、弦を弾く音（Karplus-Strong）。"""
    rnd = random.Random(41)
    out = [0.0] * n
    for _ in range(40):
        at = rnd.randrange(n)
        f = 1500 + rnd.random() * 3000
        place(out, modal(fs, 200, [(f, 0.004, 1.0), (f * 1.7, 0.003, 0.5)], 0.3, rnd.randrange(1000)), at,
              0.2 + 0.5 * rnd.random())
    breath = filt("bp", 1100, 0.6, fs, render_noise(n, 42))
    for i in range(n):
        t = i / n
        out[i] += breath[i] * 0.35 * math.sin(math.pi * t) ** 2
    period = int(fs / 196)
    buf = [rnd.random() * 2 - 1 for _ in range(period)]
    ks = []
    for i in range(int(fs * 0.5)):
        x = buf[i % period]
        buf[i % period] = 0.497 * (x + buf[(i + 1) % period])
        ks.append(x)
    place(out, ks, n // 3, 0.6)
    return normalize(out)


# ---------------------------------------------------------------- 音量・時間の表
def vol_level(v):
    """エミュレータの DOC の音量の特性（emulator/crates/chips/src/es5503.rs の volume_level。[V]）。"""
    K, W, P, LEAK = 22.1, 2.77, 1.104, 0.0042

    def g(x):
        return (W * math.log1p(math.exp((x - K) / W))) ** P

    if v == 0:
        return 0.0
    return g(v) * (1 + LEAK) / g(255) - LEAK


def att2vol():
    levels = [vol_level(v) for v in range(256)]
    out = []
    for a in range(ATT_MAX + 1):
        want = 10 ** (-a * ATT_DB / 20)
        best, err = 0, want
        for v in range(24, 256):
            e = abs(levels[v] - want)
            if e < err:
                best, err = v, e
        out.append(best if a < ATT_MAX else 0)
    return out


def db_to_att(db):
    return max(0, min(ATT_MAX, int(round(-db / ATT_DB))))


def gain_att(g):
    return ATT_MAX if g <= 0 else db_to_att(20 * math.log10(g))


def tables():
    t = {}
    t["att2vol"] = ("uint8_t", att2vol())
    t["vel2att"] = ("uint8_t", [ATT_MAX] + [gain_att((v / 127) ** 1.6) for v in range(1, 128)])
    t["cc2att"] = ("uint8_t", [ATT_MAX] + [gain_att((c / 127) ** 2) for c in range(1, 128)])
    # 片方の大きさ（バランス）：64 で両方 0 dB、0 で R を無音、127 で L を無音
    pl, pr = [], []
    for p in range(128):
        pl.append(0 if p <= 64 else gain_att((127 - p) / 63))
        pr.append(0 if p >= 64 else gain_att(p / 64))
    t["pan_att_l"] = ("uint8_t", pl)
    t["pan_att_r"] = ("uint8_t", pr)
    # 減衰・離し：60 dB を下げる時間 3 ms〜18 s。1 刻みの減衰（8.8）
    t["rate_tab"] = ("uint16_t", [max(1, min(32767, int(round(120 / (0.003 * 6000 ** (c / 127) * TICK_HZ) * 256))))
                                  for c in range(128)])
    # 立上り：1 ms〜5 s。1 刻みに足す大きさ（0〜65535）
    t["atk_tab"] = ("uint16_t", [max(1, min(65535, int(round(65535 / (0.001 * 5000 ** (c / 127) * TICK_HZ)))))
                                 for c in range(128)])
    # 指数で近づく係数（Q15、細かい刻み 1 つ）：時定数 1 ms〜3 s。0 は即座
    t["slew_tab"] = ("uint16_t", [32767 if c == 0 else
                                  max(1, min(32767, int(round(32768 * (1 - math.exp(
                                      -1 / (FAST_HZ * 0.001 * 3000 ** (c / 127))))))))
                                  for c in range(128)])
    # 振れ（ビブラート）の速さ：0.3〜12 Hz。1 刻みの位相（16 bit）
    t["lfo_tab"] = ("uint16_t", [int(round(65536 * (0.3 * 40 ** (c / 127)) / TICK_HZ)) for c in range(128)])
    t["amp2att"] = ("uint8_t", [ATT_MAX] + [gain_att(a / 255) for a in range(1, 256)])
    t["att2amp"] = ("uint16_t", [int(round(65535 * 10 ** (-a * ATT_DB / 20))) if a < ATT_MAX else 0
                                 for a in range(ATT_MAX + 1)])
    # 粒の長さ（刻みの数）：CC 0〜127 → 2〜245 刻み（8 ms〜1 s）
    t["grain_len"] = ("uint8_t", [max(2, min(245, int(round(2 * (122.5 ** (c / 127)))))) for c in range(128)])
    # 粒の間隔（細かい刻みの数）：CC 0〜127 → 4〜1,960（2 ms〜1 s）
    t["grain_gap"] = ("uint16_t", [max(4, int(round(4 * (490 ** (c / 127))))) for c in range(128)])
    # 2 の 1/768 乗（1/64 半音）の表（Q15）：1 オクターブの中の比
    t["exp2_tab"] = ("uint16_t", [int(round(32768 * 2 ** (i / 768))) for i in range(768)])
    # 音程の包絡の形（Q8。指数で 255 から 0 へ）と、CC から進む速さ（細かい刻みごとに 8.8）：5 ms〜1 s
    t["pe_curve"] = ("uint8_t", [int(round(255 * math.exp(-5.0 * i / 255))) if i < 255 else 0 for i in range(256)])
    t["pe_speed"] = ("uint16_t", [max(1, min(65535, int(round(65536 / (0.005 * 200 ** (c / 127) * FAST_HZ)))))
                                  for c in range(128)])
    return t


# ---------------------------------------------------------------- 組立て
def build_wave_ram():
    ram = bytearray(b"\x80" * 65536)
    pages = {name: (p, n) for name, p, n, _ in LAYOUT}

    def put(name, data):
        p, n = pages[name]
        if len(data) != n * 256:
            raise ValueError(f"{name}: {len(data)} byte（{n * 256} のはず）")
        ram[p * 256:(p + n) * 256] = data

    fs = {k: rate_of(v) for k, v in NATIVE_FC.items()}
    put("KICK", to_bytes(render_kick(fs["KICK"], 4096)))
    put("SNARE", to_bytes(render_snare(fs["SNARE"], 4096)))
    put("CLAP", to_bytes(render_clap(fs["CLAP"], 2048)))
    put("RIM", to_bytes(render_rim(fs["RIM"], 1024)))
    put("METAL", to_bytes(render_metal(fs["METAL"], 2048)))
    put("NOISE", to_bytes(render_noise(1024)))
    put("BREAK", to_bytes(render_break(fs["BREAK"], 8192)))
    put("FOLEY", to_bytes(render_foley(fs["FOLEY"], 2048)))
    put("REC0", to_bytes(render_bowl(REC_RATE, 8192)))
    put("REC1", to_bytes(render_pebbles(REC_RATE, 8192)))
    put("COWBELL", to_bytes(render_cowbell()))
    put("SILENT", bytes([128] * 256))
    fine = {}
    for name, fn in SERIES:
        fine[name] = [to_bytes(normalize(w)) for w in fn()]
    for name, cname in COARSE.items():
        p, n = pages[cname]
        for i in range(n):
            src = fine[name][round(i * (FINE - 1) / (n - 1))]
            ram[(p + i) * 256:(p + i + 1) * 256] = src
    # 実行時に書く頁（MORPH、C_GLYPH、C_CODE）は、初めは BASIC の正弦
    for name in ("MORPH", "C_GLYPH", "C_CODE"):
        p, n = pages[name]
        for i in range(n):
            ram[(p + i) * 256:(p + i + 1) * 256] = fine["BASIC"][0]
    if 0 in ram:
        raise ValueError("波形 RAM に 0（止める印）がある")
    return bytes(ram), fine


def c_array(ctype, name, values, per_line=16, fmt="{}"):
    lines = [f"const {ctype} {name}[{len(values)}] = {{"]
    for i in range(0, len(values), per_line):
        lines.append("    " + ", ".join(fmt.format(v) for v in values[i:i + per_line]) + ",")
    lines.append("};")
    return "\n".join(lines)


def generate(outdir):
    ram, fine = build_wave_ram()
    tabs = tables()
    os.makedirs(outdir, exist_ok=True)
    h = ["/* data.h：gen_data.py が書いた。手で直さない。 */", "#ifndef PERFORM_DATA_H", "#define PERFORM_DATA_H", "",
         "#include <stdint.h>", ""]
    h.append(f"#define FINE_N {FINE}")
    h.append(f"#define SERIES_ROM {len(SERIES)}")
    for i, (name, _) in enumerate(SERIES):
        h.append(f"#define SER_{name} {i}")
    for name, p, n, _ in LAYOUT:
        h.append(f"#define PG_{name} {p}")
        h.append(f"#define PGN_{name} {n}")
    h.append("/* そのままの高さの FC（R＝7、T＝0。表の大きさ T では右へ T ずらす） */")
    for k, v in NATIVE_FC.items():
        h.append(f"#define FCN_{k} {fcn_of_rate(rate_of(v))}")
    h.append(f"#define FCN_REC {fcn_of_rate(REC_RATE)}")
    h.append(f"#define FCN_REC_SLOW {fcn_of_rate(REC_RATE / 2)}")
    h.append(f"#define REC_LINES {REC_LINES}")
    h.append("/* 256 byte の 1 周期の表（T＝0、R＝2）で、ノート 60（261.6 Hz）の FC */")
    h.append(f"#define FC_C4 {int(round(261.6255653 * 2 ** 19 / SR))}")
    h.append(f"#define TICK_LINES {TICK_LINES}")
    h.append(f"#define FAST_LINES {FAST_LINES}")
    h.append(f"#define ATT_MAX {ATT_MAX}")
    h.append("")
    h.append("extern const uint8_t wave_ram_image[65536];")
    h.append(f"extern const uint8_t fine_series[{len(SERIES)}][{FINE}][256];")
    for name, (ctype, vals) in tabs.items():
        h.append(f"extern const {ctype} {name}[{len(vals)}];")
    h += ["", "#endif", ""]
    c = ["/* data.c：gen_data.py が書いた。手で直さない。 */", '#include "data.h"', ""]
    c.append(c_array("uint8_t", "wave_ram_image", list(ram), 32, "0x{:02X}"))
    c.append(f"const uint8_t fine_series[{len(SERIES)}][{FINE}][256] = {{")
    for name, _ in SERIES:
        c.append("    {")
        for tab in fine[name]:
            c.append("        {" + ",".join(f"0x{b:02X}" for b in tab) + "},")
        c.append("    },")
    c.append("};")
    for name, (ctype, vals) in tabs.items():
        c.append(c_array(ctype, name, vals))
    with open(os.path.join(outdir, "data.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(h))
    with open(os.path.join(outdir, "data.c"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(c) + "\n")
    return ram, fine, tabs


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    outdir = argv[0] if argv else os.path.join(HERE, "build")
    generate(outdir)
    print(f"data.c・data.h を {outdir} に書いた")
    return 0


if __name__ == "__main__":
    sys.exit(main())
