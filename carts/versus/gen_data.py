#!/usr/bin/env python3
"""VERSUS（仮の題）の音と表を作る（build.py が組む前に呼ぶ）。

    py gen_data.py [出力のフォルダ]     → data.c と data.h（既定は build/）、聞くための vox-*.wav

外の音は使わない。太鼓・音色の 1 周期・声の切れ端は、ここの式と種を固定した乱数で作る。同じ版のこのファイル
からは、いつも同じ byte の列になる。値の決め方はすべて [P]。

- 波形 RAM の像（太鼓 4 つ、1 周期の音色 6 つ）。起動したときに Staging RAM を通して波形 RAM に運ぶ。
- 声の切れ端（4 つ）：声門の脈を 3 つの共振（フォルマント）に通す簡単な合成で作り、fc85 の sdk/tools/adpcm.py で
  MSM5205 の 4 bit ADPCM にする。
- 音程の表（ノート → DOC の FC）と、正弦の表。
- 見える音（README.md §06）の表：上の太鼓・音色・声を組むときに帯（半オクターブ 16 本）に分けた形。機械は
  自分の出す音を数の列として聞けない（DOC の出口はアナログ）ので、帯の形はここで測り、大きさは鳴らしている
  DOC のオシレータの値（DATA と音量）から取る。
"""

import math
import os
import random
import struct
import sys
import wave

HERE = os.path.dirname(os.path.abspath(__file__))

# ---------------------------------------------------------------- 機械の数（sdk/docs/bios-abi.md §06）
DOC_HZ = 8_000_000
OSCS = 16
SR = DOC_HZ / 8 / (OSCS + 2)          # 55,555.6 Hz（16 個を走査）
TONE = 1024                           # 1 周期の表の byte（T＝R＝2）
VOX_RATE = 8000                       # 声の ADPCM の標本化
ADPCM_PEAK = 1850                     # 予測値（12 bit）の山（声が太鼓に埋もれないよう mailplane の 1500 より上げた）
ADPCM_LIMIT = 2000

# 波形 RAM の配置（頁＝256 byte）。表は大きさの倍数の番地から始まる
LAYOUT = [
    # 名前, 頁, 頁の数, 中身
    ("KICK", 0, 16, "キック（4 KiB、13.9 kHz）"),
    ("SNARE", 16, 16, "スネア（4 KiB、13.9 kHz）"),
    ("CLAP", 32, 16, "クラップ（4 KiB、13.9 kHz）"),
    ("HAT", 48, 8, "ハット（2 KiB、27.8 kHz）"),
    ("SAW", 56, 4, "のこぎり（1 周期 1 KiB）"),
    ("SQUARE", 60, 4, "矩形"),
    ("PULSE", 64, 4, "幅 1/4 の矩形"),
    ("VOX", 68, 4, "母音 a の形の 1 周期"),
    ("SINE", 72, 4, "正弦"),
]
WAVE_PAGES = 76


# ---------------------------------------------------------------- 小さな道具
def clamp8(x):
    """-1〜1 → 1〜255（中央 128。0 はオシレータを止める印なので使わない）。"""
    v = int(round(128 + x * 127))
    return 1 if v < 1 else 255 if v > 255 else v


def normalize(xs, peak=0.97):
    m = max(1e-9, max(abs(x) for x in xs))
    return [x * peak / m for x in xs]


def fit(xs, n):
    """長さ n にし、終わりを中央へ下ろす（1 回で鳴らす音の終わりでクリックしない）。"""
    xs = (list(xs) + [0.0] * n)[:n]
    fade = min(96, n // 8)
    for i in range(fade):
        xs[n - 1 - i] *= i / fade
    return xs


class Biquad:
    """RBJ の 2 次の濾波器（lp・hp・bp）。"""

    def __init__(self, kind, f, q, fs):
        w = 2 * math.pi * f / fs
        cw, sw = math.cos(w), math.sin(w)
        al = sw / (2 * q)
        if kind == "lp":
            b = [(1 - cw) / 2, 1 - cw, (1 - cw) / 2]
        elif kind == "hp":
            b = [(1 + cw) / 2, -(1 + cw), (1 + cw) / 2]
        else:
            b = [al, 0.0, -al]
        a = [1 + al, -2 * cw, 1 - al]
        self.b = [x / a[0] for x in b]
        self.a = [1.0, a[1] / a[0], a[2] / a[0]]
        self.z1 = self.z2 = 0.0

    def step(self, x):
        b0, b1, b2 = self.b
        _, a1, a2 = self.a
        y = b0 * x + self.z1
        self.z1 = b1 * x - a1 * y + self.z2
        self.z2 = b2 * x - a2 * y
        return y

    def run(self, xs):
        return [self.step(x) for x in xs]


def white(n, seed):
    r = random.Random(seed)
    return [r.uniform(-1.0, 1.0) for _ in range(n)]


# ---------------------------------------------------------------- 太鼓
def kick(fs, n):
    """正弦の音程を 170 Hz から 46 Hz へ指数で下げ、頭にクリックを足す。"""
    out, ph = [], 0.0
    click = Biquad("bp", 2400, 0.8, fs).run(white(80, 11))
    for i in range(n):
        t = i / fs
        f = 46 + 124 * math.exp(-t / 0.035)
        ph += f / fs
        v = math.sin(2 * math.pi * ph) * math.exp(-t / 0.20)
        v = math.tanh(1.8 * v)
        if i < len(click):
            v += 0.35 * click[i] * (1 - i / len(click))
        out.append(v)
    return fit(normalize(out), n)


def snare(fs, n):
    """2 つの胴の音（185・330 Hz）と、帯域を通した雑音。"""
    nz = Biquad("hp", 1200, 0.7, fs).run(white(n, 23))
    nz = Biquad("lp", 6000, 0.7, fs).run(nz)
    out = []
    for i in range(n):
        t = i / fs
        body = (0.55 * math.sin(2 * math.pi * 185 * t) + 0.3 * math.sin(2 * math.pi * 330 * t)) * math.exp(-t / 0.045)
        out.append(body + 0.9 * nz[i] * math.exp(-t / 0.11))
    return fit(normalize(out), n)


def clap(fs, n):
    """3 つの短い雑音の束と、残りの尾。"""
    nz = Biquad("bp", 1250, 1.2, fs).run(white(n, 37))
    out = []
    for i in range(n):
        t = i / fs
        env = 0.0
        for k, t0 in enumerate((0.0, 0.011, 0.023)):
            if t >= t0:
                env = max(env, math.exp(-(t - t0) / 0.006) * (0.8 if k < 2 else 1.0))
        if t >= 0.023:
            env = max(env, 0.6 * math.exp(-(t - 0.023) / 0.12))
        out.append(nz[i] * env)
    return fit(normalize(out), n)


def hat(fs, n):
    """6 つの矩形を金属の比で重ね、高い所だけ通す（閉じたハット）。"""
    freqs = [205.3, 304.4, 369.6, 522.7, 540.0, 800.0]
    hp = Biquad("hp", 7000, 0.7, fs)
    bp = Biquad("bp", 10000, 0.9, fs)
    nz = white(n, 41)
    out = []
    for i in range(n):
        t = i / fs
        m = sum(1.0 if (t * f * 1.9) % 1.0 < 0.5 else -1.0 for f in freqs) / 6
        v = bp.step(hp.step(m + 0.4 * nz[i]))
        out.append(v * math.exp(-t / 0.028))
    return fit(normalize(out), n)


# ---------------------------------------------------------------- 1 周期の音色
def additive(amps, n=TONE):
    out = [0.0] * n
    for k, a in enumerate(amps, start=1):
        if abs(a) < 1e-9:
            continue
        for i in range(n):
            out[i] += a * math.sin(2 * math.pi * k * i / n)
    return out


H = 40


def saw():
    return additive([2 / (math.pi * k) * (-1) ** (k + 1) for k in range(1, H + 1)])


def square():
    return additive([4 / (math.pi * k) if k % 2 else 0.0 for k in range(1, H + 1)])


def pulse():
    n = TONE
    amps = [(2 / (math.pi * k)) * math.sin(math.pi * k * 0.25) for k in range(1, H + 1)]
    out = [0.0] * n
    for k, a in enumerate(amps, start=1):
        for i in range(n):
            out[i] += a * math.cos(2 * math.pi * k * i / n)
    return out


def vox():
    """110 Hz の声の母音 a の倍音の山（F1 800、F2 1200、F3 2500 Hz）を 1 周期に。"""
    f0 = 110.0
    amps = []
    for k in range(1, H + 1):
        f = k * f0
        g = sum(a / (1 + ((f - fc) / bw) ** 2) for fc, bw, a in ((800, 90, 1.0), (1200, 110, 0.6), (2500, 160, 0.3)))
        amps.append(g / k ** 0.3)
    return additive(amps)


def sine():
    return additive([1.0])


# ---------------------------------------------------------------- 声の切れ端（フォルマントの合成）
# 母音の F1・F2・F3（Hz）
VOWELS = {"a": (780, 1240, 2500), "e": (500, 1850, 2550), "i": (300, 2250, 2950), "o": (500, 880, 2500),
          "u": (330, 900, 2300)}


def formant_voice(fs, segs, dur, f0s, breath=0.0, seed=5):
    """segs：[(時刻, 母音か (F1,F2,F3), 声の強さ, 息の強さ)] を直線でつなぐ。f0s：[(時刻, Hz)]。"""
    n = int(fs * dur)
    rnd = random.Random(seed)

    def interp(points, t):
        if t <= points[0][0]:
            return points[0][1:]
        for (ta, *va), (tb, *vb) in zip(points, points[1:]):
            if t <= tb:
                u = (t - ta) / (tb - ta) if tb > ta else 1.0
                return tuple(a + (b - a) * u for a, b in zip(va, vb))
        return points[-1][1:]

    pts = []
    for t, v, g, b in segs:
        f1, f2, f3 = VOWELS[v] if isinstance(v, str) else v
        pts.append((t, f1, f2, f3, g, b))
    fpts = [(t, f) for t, f in f0s]
    ph = 0.0
    out = []
    bqs = [None, None, None]
    lp = 0.0
    for i in range(n):
        t = i / fs
        f1, f2, f3, g, b = interp(pts, t)
        (f0,) = interp(fpts, t)
        f0 *= 1 + 0.012 * math.sin(2 * math.pi * 5.5 * t) + rnd.uniform(-0.004, 0.004)
        ph += f0 / fs
        # 声門の脈：のこぎりを丸めたもの
        x = ph % 1.0
        src = (1.0 - 2 * x) * g
        lp += 0.35 * (src - lp)
        src = lp + (rnd.uniform(-1, 1) * (b + breath))
        # 共振を 2 標本ごとに計算し直す
        if i % 2 == 0:
            bqs = [Biquad("bp", min(f, fs * 0.45), q, fs) if bqs[k] is None else bqs[k]
                   for k, (f, q) in enumerate(((f1, 5.0), (f2, 7.0), (f3, 9.0)))]
            for k, (f, q) in enumerate(((f1, 5.0), (f2, 7.0), (f3, 9.0))):
                nb = Biquad("bp", min(f, fs * 0.45), q, fs)
                nb.z1, nb.z2 = bqs[k].z1, bqs[k].z2
                bqs[k] = nb
        y = 1.0 * bqs[0].step(src) + 0.7 * bqs[1].step(src) + 0.35 * bqs[2].step(src)
        out.append(y)
    # 頭と尾をなめらかに
    a = int(fs * 0.004)
    for i in range(min(a, n)):
        out[i] *= i / a
    r = int(fs * 0.03)
    for i in range(min(r, n)):
        out[n - 1 - i] *= i / r
    return normalize(out, 1.0)


def vox_ha(fs):
    return formant_voice(fs, [(0.0, "a", 0.0, 0.9), (0.035, "a", 0.2, 0.5), (0.06, "a", 1.0, 0.05),
                              (0.17, "a", 0.8, 0.05), (0.22, "a", 0.0, 0.1)], 0.23,
                         [(0.0, 190), (0.22, 150)])


def vox_hey(fs):
    return formant_voice(fs, [(0.0, "e", 0.0, 0.9), (0.03, "e", 0.3, 0.4), (0.055, "e", 1.0, 0.05),
                              (0.15, "e", 0.9, 0.04), (0.21, "i", 0.6, 0.04), (0.25, "i", 0.0, 0.1)], 0.26,
                         [(0.0, 210), (0.12, 220), (0.25, 190)], seed=7)


def vox_ho(fs):
    return formant_voice(fs, [(0.0, "o", 0.0, 0.8), (0.03, "o", 0.3, 0.4), (0.06, "o", 1.0, 0.04),
                              (0.18, "u", 0.8, 0.04), (0.23, "u", 0.0, 0.1)], 0.24,
                         [(0.0, 160), (0.23, 125)], seed=9)


def vox_yeah(fs):
    return formant_voice(fs, [(0.0, "i", 0.0, 0.1), (0.02, "i", 0.8, 0.05), (0.07, "e", 1.0, 0.04),
                              (0.16, "a", 1.0, 0.04), (0.25, "a", 0.6, 0.06), (0.29, "a", 0.0, 0.1)], 0.30,
                         [(0.0, 200), (0.1, 235), (0.29, 170)], seed=13)


VOICES = [("ha", vox_ha), ("hey", vox_hey), ("ho", vox_ho), ("yeah", vox_yeah)]


# ---------------------------------------------------------------- 見える音の帯
VIS_BANDS = 16
VIS_ROWS = 27                         # 帯の高さ（行。山の印の 3 行を足すと見える音の段の頭まで）
VIS_DB = 2.0                          # 1 行の dB（54 dB を 27 行に。小さな音と倍音も柱になる）
VIS_NOTE0 = 28                        # 帯 0 の中心（E1、41.2 Hz）。帯は半オクターブ（6 半音）ずつ
VIS_Q = 2.87                          # 半オクターブの帯を通す共振の Q
VIS_NONE = 255                        # その帯に音がない
VIS_LEAK = int(round(9.0 / VIS_DB))   # 隣の帯への漏れ（9 dB を行に）
BASS_NOTES = [40, 52, 47, 50]         # sound.c の s_bass_notes（E2 E3 B2 D3）
LEAD_NOTES = [64, 67, 71, 74]         # sound.c の s_lead_notes（E4 G4 B4 D5）


def note_band(n):
    """sound.c の note_band と同じ（帯 b の中心はノート VIS_NOTE0＋6b）"""
    return max(0, (n - (VIS_NOTE0 - 3)) // 6)


def band_hz(b):
    return 440.0 * 2 ** ((VIS_NOTE0 + 6 * b - 69) / 12)


def band_rms(xs, fs, frame=0):
    """帯ごとに共振で通した RMS。frame（標本の数）を渡すと、その長さごとの列の列"""
    res = []
    for b in range(VIS_BANDS):
        f = band_hz(b)
        if f > fs * 0.45:
            res.append(None)
            continue
        ys = Biquad("bp", f, VIS_Q, fs).run(xs)
        if not frame:
            res.append(math.sqrt(sum(y * y for y in ys) / len(ys)))
        else:
            res.append([math.sqrt(sum(y * y for y in ys[i:i + frame]) / frame) for i in range(0, len(ys), frame)])
    return res


def att_rows(a, amax):
    """いちばん強い帯からの減り（行）。帯の高さより減れば VIS_NONE"""
    if a is None or a <= 0 or amax <= 0:
        return VIS_NONE
    r = int(round(-20 * math.log10(a / amax) / VIS_DB))
    return VIS_NONE if r >= VIS_ROWS else max(0, r)


def level_rows(a, aref):
    if a is None or a <= 0:
        return 0
    r = int(round(VIS_ROWS + 20 * math.log10(a / aref) / VIS_DB))
    return max(0, min(VIS_ROWS, r))


def drum_profile(xs, fs):
    rms = band_rms(xs, fs)
    amax = max(a for a in rms if a is not None)
    return [att_rows(a, amax) for a in rms]


def tone_profile(xs):
    """1 周期の表の倍音を、基音の帯からの隔たり（2·log2 h の帯）に集める"""
    n = len(xs)
    pw = [0.0] * VIS_BANDS
    for h in range(1, 65):
        re = sum(x * math.cos(2 * math.pi * h * i / n) for i, x in enumerate(xs))
        im = sum(x * math.sin(2 * math.pi * h * i / n) for i, x in enumerate(xs))
        k = int(round(2 * math.log2(h)))
        if k < VIS_BANDS:
            pw[k] += re * re + im * im
    amp = [math.sqrt(p) for p in pw]
    amax = max(amp)
    att = [att_rows(a, amax) for a in amp]
    # 帯の濾波器は隣の帯にも漏れる（共振の裾）。倍音のない帯も、隣から VIS_LEAK 行下で光らせる
    out = []
    for k, a in enumerate(att):
        near = min(att[j] for j in (k - 1, k + 1) if 0 <= j < VIS_BANDS)
        lk = near + VIS_LEAK if near != VIS_NONE else VIS_NONE
        v = min(a, lk)
        out.append(VIS_NONE if v >= VIS_ROWS else v)
    return out


def vis_tables(parts, vox_decoded, fs_drum, fs_hat):
    """太鼓（帯の形）、音色（基音からの形）、声（フレームごとの帯の高さ）、大きさ → 行の表"""
    drums = [drum_profile(parts["KICK"], fs_drum), drum_profile(parts["SNARE"], fs_drum),
             drum_profile(parts["HAT"], fs_hat), drum_profile(parts["CLAP"], fs_drum)]
    tones = [tone_profile(parts[name]) for name in ("SAW", "SQUARE", "PULSE", "VOX", "SINE")]
    frame = VOX_RATE // 60
    vframes = []
    for dec in vox_decoded:
        xs = [v / 2048.0 for v in dec]
        vframes.append(band_rms(xs, VOX_RATE, frame))
    aref = max(max(fr) for bands in vframes for fr in bands if fr is not None)
    spec, defs = [], []
    for bands in vframes:
        n = max(len(fr) for fr in bands if fr is not None)
        defs.append((len(spec) // VIS_BANDS, n))
        for i in range(n):
            spec += [level_rows(fr[i] if fr is not None and i < len(fr) else None, aref) for fr in bands]
    hmap = [0] + [level_rows(lv / 255.0, 1.0) for lv in range(1, 256)]
    # ほかの席の音（MIDI で聞いたノート）：席ごと・種類ごとに、帯 0〜15 の減り（いちばん強い帯が 0）。音色は
    # sound.c と同じ 2 つの声を重ねる（ベース：のこぎり＋1 オクターブ下の正弦を 3/4、旋律：パルス＋1 オクターブ
    # 上の矩形を 1/3）。声の切れ端は、フレームごとの帯の大きさのいちばん大きいところ
    def combo(voices):
        out = []
        for b in range(VIS_BANDS):
            best = VIS_NONE
            for prof, sh, gain in voices:
                k = b - sh
                if 0 <= k < VIS_BANDS and prof[k] != VIS_NONE:
                    best = min(best, prof[k] + int(round(-20 * math.log10(gain) / VIS_DB)))
            out.append(best)
        lo = min(out)
        return [VIS_NONE if v == VIS_NONE or v - lo >= VIS_ROWS else v - lo for v in out]

    saw, sine, pulse, square = tones[0], tones[4], tones[2], tones[1]
    rx = [list(d) for d in drums]
    rx += [combo([(saw, note_band(n), 1.0), (sine, note_band(n) - 2, 0.75)]) for n in BASS_NOTES]
    for bands in vframes:
        peak = [max(fr) if fr is not None else 0.0 for fr in bands]
        top = max(peak)
        rx.append([att_rows(a, top) for a in peak])
    rx += [combo([(pulse, note_band(n), 1.0), (square, note_band(n) + 2, 1.0 / 3.0)]) for n in LEAD_NOTES]
    return drums, tones, spec, defs, hmap, rx


# ---------------------------------------------------------------- ADPCM
def find_root():
    sys.path.insert(0, HERE)
    import build
    return build.find_root()


def make_adpcm(adpcm, samples):
    lead_in = bytes([adpcm.UNDERRUN_BYTE]) * 4
    tail = bytes([adpcm.UNDERRUN_BYTE]) * 4
    body = [v * ADPCM_PEAK for v in samples]
    dec = adpcm.Decoder()
    for nb in adpcm.unpack(lead_in):
        dec.feed(nb)
    nib = adpcm.encode(body + [0.0] * int(VOX_RATE * 0.01), signal=dec.signal, step=dec.step, limit=ADPCM_LIMIT)
    if len(nib) % 2:
        nib.append(0)
    data = lead_in + adpcm.pack(nib) + tail
    decoded = adpcm.decode(adpcm.unpack(data))
    return data, decoded


# ---------------------------------------------------------------- 書く
def c_bytes(name, data, per=16):
    lines = [f"const uint8_t {name}[{len(data)}] __attribute__((aligned(2))) = {{"]
    for i in range(0, len(data), per):
        lines.append("    " + ", ".join(f"0x{b:02X}" for b in data[i:i + per]) + ",")
    lines.append("};")
    return lines


def note_fc(n):
    f = 440.0 * 2 ** ((n - 69) / 12)
    fc = int(round(f * 512 * TONE / SR))
    return max(1, min(0xFFFF, fc))


def generate(outdir):
    os.makedirs(outdir, exist_ok=True)
    fs_drum = SR * 128 / 512        # 13,888.9 Hz（FC 128、T＝R）
    fs_hat = SR * 256 / 512         # 27,777.8 Hz（FC 256）
    parts = {
        "KICK": kick(fs_drum, 4096),
        "SNARE": snare(fs_drum, 4096),
        "CLAP": clap(fs_drum, 4096),
        "HAT": hat(fs_hat, 2048),
        "SAW": normalize(saw(), 0.9),
        "SQUARE": normalize(square(), 0.8),
        "PULSE": normalize(pulse(), 0.85),
        "VOX": normalize(vox(), 0.9),
        "SINE": normalize(sine(), 0.95),
    }
    image = bytearray([128] * (WAVE_PAGES * 256))
    for name, page, pages, _ in LAYOUT:
        data = bytes(clamp8(x) for x in parts[name])
        assert len(data) == pages * 256, name
        image[page * 256:page * 256 + len(data)] = data
    assert 0 not in image

    root = find_root()
    sys.path.insert(0, os.path.join(root, "sdk", "tools"))
    import adpcm
    blob = bytearray()
    vdefs = []
    vdecoded = []
    for name, fn in VOICES:
        data, decoded = make_adpcm(adpcm, fn(VOX_RATE))
        vdecoded.append(decoded)
        if len(blob) % 2:
            blob.append(adpcm.UNDERRUN_BYTE)
        vdefs.append((name, len(blob), len(data)))
        blob += data
        with wave.open(os.path.join(outdir, f"vox-{name}.wav"), "wb") as w:
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(VOX_RATE)
            w.writeframes(struct.pack(f"<{len(decoded)}h", *[(v >> 2) * 64 for v in decoded]))
    if len(blob) % 2:
        blob.append(adpcm.UNDERRUN_BYTE)
    drums, tones, vspec, vsdefs, hmap, rxprof = vis_tables(parts, vdecoded, fs_drum, fs_hat)

    h = ["/* gen_data.py が作った。手で直さない。 */", "#ifndef VS_DATA_H", "#define VS_DATA_H", "#include <stdint.h>", ""]
    for name, page, pages, what in LAYOUT:
        h.append(f"#define PG_{name} {page}U    /* {what}、{pages} 頁 */")
    h += [f"#define WAVE_BYTES {len(image)}U", "extern const uint8_t wave_image[WAVE_BYTES];", "",
          "/* ノート 0〜127 → 1 KiB の表（T＝R＝2）の FC */", "extern const uint16_t note_fc[128];",
          "/* 正弦（1 周を 256、振幅 16384） */", "extern const int16_t sin_tab[256];", "",
          "/* 声の切れ端（MSM5205 の 4 bit ADPCM、8 kHz、ニブルは上位から） */", "enum {"]
    h += [f"    VOX_{n.upper()}," for n, _, _ in vdefs]
    h += ["    VOX_COUNT", "};", "struct vox_def { uint16_t off, len; };",
          "extern const struct vox_def vox_defs[VOX_COUNT];", f"#define VOX_BYTES {len(blob)}U",
          "extern const uint8_t vox_data[VOX_BYTES];", "",
          f"/* 見える音：帯 {VIS_BANDS} 本（半オクターブずつ、帯 0 の中心はノート {VIS_NOTE0}）、高さ {VIS_ROWS} 行"
          f"（1 行 {VIS_DB} dB） */",
          f"#define VIS_BANDS {VIS_BANDS}U", f"#define VIS_ROWS {VIS_ROWS}U", f"#define VIS_NOTE0 {VIS_NOTE0}U",
          f"#define VIS_NONE {VIS_NONE}U",
          "/* 太鼓（キック・スネア・ハット・クラップ）の帯ごとの減り（行。いちばん強い帯が 0） */",
          "extern const uint8_t vis_drum[4][VIS_BANDS];",
          "/* 1 周期の音色（SAW・SQUARE・PULSE・VOX・SINE の頁の順）の、基音の帯から k 本上の減り */",
          "extern const uint8_t vis_tone[5][VIS_BANDS];",
          "/* 声の切れ端のフレーム（1/60 秒）ごとの帯の高さ（行）。vis_vox_def は頭のフレームとフレームの数 */",
          "struct vis_vox { uint16_t first, frames; };",
          "extern const struct vis_vox vis_vox_def[VOX_COUNT];",
          f"extern const uint8_t vis_vox[{len(vspec)}];",
          "/* 大きさ（0〜255）→ 高さ（行） */", "extern const uint8_t vis_hmap[256];",
          "/* ほかの席（4）の種類（4）ごとの、帯 0〜15 の減り（行。いちばん強い帯が 0。聞いたノートの見立て） */",
          "extern const uint8_t vis_rx[16][VIS_BANDS];", "", "#endif"]

    c = ["/* gen_data.py が作った。手で直さない。 */", '#include "data.h"', ""]
    c += c_bytes("wave_image", image)
    c.append("")
    c.append("const uint16_t note_fc[128] = {")
    fcs = [note_fc(n) for n in range(128)]
    for i in range(0, 128, 12):
        c.append("    " + ", ".join(str(v) for v in fcs[i:i + 12]) + ",")
    c.append("};")
    c.append("")
    c.append("const int16_t sin_tab[256] = {")
    sins = [int(round(16384 * math.sin(2 * math.pi * i / 256))) for i in range(256)]
    for i in range(0, 256, 16):
        c.append("    " + ", ".join(str(v) for v in sins[i:i + 16]) + ",")
    c.append("};")
    c.append("")
    c.append("const struct vox_def vox_defs[VOX_COUNT] = {")
    for name, off, ln in vdefs:
        c.append(f"    {{{off}, {ln}}},  /* {name} */")
    c.append("};")
    c += c_bytes("vox_data", bytes(blob))
    c.append("")
    for name, rows in (("vis_drum", drums), ("vis_tone", tones), ("vis_rx", rxprof)):
        c.append(f"const uint8_t {name}[{len(rows)}][VIS_BANDS] = {{")
        for r in rows:
            c.append("    {" + ", ".join(str(v) for v in r) + "},")
        c.append("};")
    c.append("const struct vis_vox vis_vox_def[VOX_COUNT] = {")
    for (name, _o, _l), (first, n) in zip(vdefs, vsdefs):
        c.append(f"    {{{first}, {n}}},  /* {name} */")
    c.append("};")
    c += c_bytes("vis_vox", bytes(vspec))
    c += c_bytes("vis_hmap", bytes(hmap))

    with open(os.path.join(outdir, "data.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(h) + "\n")
    with open(os.path.join(outdir, "data.c"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(c) + "\n")
    return len(image), len(blob)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "build")
    print(generate(out))
