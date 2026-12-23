#!/usr/bin/env python3
"""ベンドの見本帳：対戦のカートリッジを 4 台の輪で鳴らし、ベンドの型ごとに短い動画（席 0 の画面と 4 台の音の和）を録る。

    py bendcat.py [--pick 名前,…] [--beats 8] [--out build/bendcat]

build/bendcat/<名前>.mp4（画と音）、<名前>.png（真ん中のコマ）、catalog.json（名前・命令・工場出荷との違い）を書く。
どの型も同じ時点（小節 2 の頭。4 台が一度ずつ呼んだ後）の状態から始め、全部の台に同じベンドを当てる。
崩れの段と拍で動く型は、上演の台本（trials/uzdoom/mod/fc85cues-vs.txt）の glitch・bendpat・livebend をそのまま読む。
つまみは、録る間に 0 から 1 まで回す（同じ名前の行はみな）。型は舞台と同じく始めに色副搬送波を元の値の外の発振器にする。
文字 ROM は舞台と同じ上演用（carts/charrom）。ffmpeg（PATH）と numpy・Pillow が要る。
"""

import argparse
import json
import math
import os
import re
import shutil
import subprocess
import sys
import wave

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import look  # noqa: E402

CUES = os.path.join(HERE, "..", "..", "trials", "uzdoom", "mod", "fc85cues-vs.txt")
BEAT_US = 500000                # 120 BPM


def char_rom():
    """上演用の文字 ROM（fc85 の文字 ROM に漢字を足したもの。carts/charrom）を組んで、その道。舞台と同じ"""
    import importlib.util
    spec = importlib.util.spec_from_file_location("charrom_build", os.path.join(HERE, "..", "charrom", "build.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m.rom_path()


def run_loose(self, frames):
    """バスエラーでも止めずに進め、数を数える（ACRTC の線などで起きる）"""
    r = self.call("run", frames=frames, stop_on_bus_error=False)
    self.bus_errors = getattr(self, "bus_errors", 0) + r.get("bus_errors", 0)
    return r


look.Machine.run = run_loose


# ---- 台本を読む ----

def read_cues():
    with open(CUES, encoding="utf-8") as f:
        lines = [ln.split("#", 1)[0].rstrip() for ln in f]
    pats, glitch, live = {}, {}, {}
    i = 0
    while i < len(lines):
        t = lines[i].split()
        if t and t[0] == "bendpat":
            name, beats, bar = t[1], float(t[2]), "bar" in t[3:]
            body = []
            i += 1
            while i < len(lines) and lines[i].split()[:1] != ["end"]:
                if lines[i].strip():
                    body.append(lines[i].split())
                i += 1
            pats[name] = (beats, bar, body)
        elif t and t[0] == "glitch" and len(t) > 2:
            parts = [p.strip() for p in lines[i].split(None, 2)[2].split("|")]
            glitch[int(t[1])] = parts
        elif t and t[0] == "livebend":       # 同じ名前の行は 1 つのつまみでみな動かす
            head, off = lines[i].split("|", 1)
            h = head.split()
            log = h[4] == "log"
            tmpl = re.sub(r"\{([^/}]*)[^}]*\}", r"\1", " ".join(h[5 if log else 4:]))     # {席 0/席 1/…} は席 0 の値
            live.setdefault(h[1], []).append((float(h[2]), float(h[3]), log, tmpl, off.strip()))
        i += 1
    return pats, glitch, live


def num(v):
    return str(int(round(v))) if abs(v) >= 100 else f"{v:.4g}"


def expand(body):
    """bendpat の中身を (拍, 命令) の列に"""
    ev = []
    for t in body:
        if t[0] in ("ramp", "sine"):
            b0, b1, n = float(t[1]), float(t[2]), int(t[3])
            head = " ".join(t[4:-2] if t[0] == "ramp" else t[4:-3])
            for k in range(n):
                u = k / (n - 1) if n > 1 else 0.0
                b = b0 + (b1 - b0) * u
                if t[0] == "ramp":
                    v0, v1 = float(t[-2]), float(t[-1])
                    v = v0 * (v1 / v0) ** u if v0 > 0 and v1 > 0 else v0 + (v1 - v0) * u
                else:
                    mid, width, cnt = float(t[-3]), float(t[-2]), float(t[-1])
                    v = mid + width * math.sin(2 * math.pi * cnt * u)
                ev.append((b, f"{head} {num(v)}"))
        else:
            ev.append((float(t[0]), " ".join(t[1:])))
    return sorted(ev, key=lambda e: e[0])


# ---- 見本の表 ----

def catalog(pats, glitch, live):
    c = [("base", "工場出荷（基準）", {})]
    for lv in (1, 2, 3):
        parts = glitch[lv]
        cmds = [p for p in parts if p != "factory" and not p.startswith("pat ")]
        pat = [p.split()[1] for p in parts if p.startswith("pat ")]
        c.append((f"glitch{lv}", f"崩れの段 {lv}", {"cmds": cmds, "pat": pat[0] if pat else None}))
    for name in pats:
        c.append((f"pat-{name}", f"ベンドの型 {name}", {"pat": name}))
    for name in live:
        c.append((f"knob-{name}", f"つまみ {name}（0→1）", {"knob": name}))
    one = [
        ("clock-doc-sweep", "DOC のクロック 8→2 MHz", {"sweep": ("clock doc %", 8e6, 2e6, True)}),
        ("clock-doc-over", "DOC のクロック 13 MHz（速すぎ）", {"cmds": ["clock doc 13e6"]}),
        ("clock-adpcm-low", "MSM5205 のクロック 192 kHz", {"cmds": ["clock adpcm 192000"]}),
        ("clock-audio-half", "音声クロック 4 MHz（DSP 合成・本体 DAC）", {"cmds": ["clock audio 4e6"]}),
        ("wire-base", "線の型（工場出荷）", {"view": 7}),
        ("clock-dsp-over", "DSP のクロック 30 MHz（線の型で）", {"cmds": ["clock dsp 30e6"], "view": 7, "ref": "wire-base"}),
        ("fifo-dspin-wire", "FIFO（DSP の入口）EMPTY=1（線の型で）", {"cmds": ["fifo dsp_in empty=1"], "view": 7, "ref": "wire-base"}),
        ("howl-amix", "吠える＋音を映像に", {"cmds": ["fb doc 6800", "amix r=0.5 g=0.2 b=0.6"]}),
        ("howl-vcosc", "吠える＋音で色を揺らす", {"cmds": ["fb doc 6800", "vco sc 300"]}),
        ("howl-vcovideo", "吠える＋音で絵を揺らす", {"cmds": ["fb doc 6800", "vco video 30000"]}),
        ("clock-video-sweep", "映像のクロック 21.48→18 MHz", {"sweep": ("clock video %", 21.47727e6, 18e6, True)}),
        ("clock-video-over", "映像のクロック 30 MHz", {"cmds": ["clock video 30e6"]}),
        ("char-lines", "文字 ROM の線（A1⇔A2、D6 浮き）", {"cmds": ["char A1=A2,A2=A1,D6=Z"]}),
        ("docbus-a0", "DOC 波形 RAM の線 A0=1", {"cmds": ["docbus A0=1"]}),
        ("docbus-d5", "DOC 波形 RAM の線 D5=1", {"cmds": ["docbus D5=1"]}),
        ("docbus-swap", "DOC 波形 RAM の線 A3⇔A4、D7 浮き", {"cmds": ["docbus A3=A4,A4=A3,D7=Z"]}),
        ("docca-swap", "DOC のチャネルの線 CA0⇔CA1", {"cmds": ["docca CA0=CA1,CA1=CA0"]}),
        ("docca-ca0", "DOC のチャネルの線 CA0=1", {"cmds": ["docca CA0=1"]}),
        ("adpcm-d3", "MSM5205 の線 D3=0", {"cmds": ["adpcm D3=0"]}),
        ("adpcm-reset", "MSM5205 の線 RESET 浮き", {"cmds": ["adpcm RESET=Z"]}),
        ("vdata-swap", "表示のデータ線の入替え", {"cmds": ["vdata D3=D4,D4=D3,D9=D10,D10=D9"]}),
        ("vdata-float", "表示のデータ線 D12 浮き", {"cmds": ["vdata D12=Z"]}),
        ("rgb-swap", "RGB の線 R3⇔B3", {"cmds": ["rgb R3=B3,B3=R3"]}),
        ("rgb-stuck", "RGB の線 G3=1、B0 浮き", {"cmds": ["rgb G3=1,B0=Z"]}),
        ("acrtcbus", "ACRTC のデータ線 D0 浮き", {"cmds": ["acrtcbus D0=Z"]}),
        ("csync-h", "同期の入力 HSYNC=1", {"cmds": ["csync hsync=1"]}),
        ("csync-v", "同期の入力 VSYNC=1", {"cmds": ["csync vsync=1"]}),
        ("fifo-dspin", "FIFO（DSP の入口）EMPTY=1", {"cmds": ["fifo dsp_in empty=1"]}),
        ("fifo-adpcm-full", "FIFO（ADPCM）FULL=0", {"cmds": ["fifo adpcm full=0"]}),
        ("fifo-adpcm-empty", "FIFO（ADPCM）EMPTY=0", {"cmds": ["fifo adpcm empty=0"]}),
        ("sig-one", "DOC の出口の片側（SIG−を切る）", {"cmds": ["sig one"]}),
        ("fb-doc", "音の帰還（DOC の加算へ 4.7 kΩ）", {"cmds": ["fb doc 4700"]}),
        ("amix", "音を映像に（R 0.3、B 0.1）", {"cmds": ["amix r=0.3 g=0 b=0.1"]}),
        ("amix-strong", "音を映像に（R・G・B 0.8）", {"cmds": ["amix r=0.8 g=0.8 b=0.8"]}),
        ("vmix", "映像を音に（0.5）", {"cmds": ["vmix 0.5"]}),
        ("vco-sc", "音で色を揺らす（1000 Hz/V）", {"cmds": ["vco sc 1000"]}),
        ("vco-video", "音で絵を揺らす（100 kHz/V）", {"cmds": ["vco video 100000"]}),
        ("vco-video-strong", "音で絵を揺らす（1 MHz/V）", {"cmds": ["vco video 1000000"]}),
        # 2026-12-21：色を保つ（色副搬送波を外の発振器で元の値に）、色の番号の線、色の洗い、字化けの番地、音の別の部分
        ("video-sc", "映像のクロック 21.2 MHz＋色副搬送波を保つ", {"cmds": ["clock video 21.2e6", "clock sc 3579545"]}),
        ("vcovideo-sc", "音で絵を揺らす（1 MHz/V）＋色副搬送波を保つ", {"cmds": ["vco video 1000000", "clock sc 3579545"]}),
        ("vdata-nib", "表示のデータ線：画素の色の番号の bit 0⇔3", {"cmds": ["vdata D0=D3,D3=D0,D4=D7,D7=D4,D8=D11,D11=D8,D12=D15,D15=D12"]}),
        ("vdata-hi", "表示のデータ線：色の番号の bit 3=1", {"cmds": ["vdata D3=1,D7=1,D11=1,D15=1"]}),
        ("vdata-b1", "表示のデータ線：色の番号の bit 1=0", {"cmds": ["vdata D1=0,D5=0,D9=0,D13=0"]}),
        ("rgb-magenta", "RGB の線 R3=1、B3=1", {"cmds": ["rgb R3=1,B3=1"]}),
        ("rgb-red", "RGB の線 R3=1、R2=1、G3=0", {"cmds": ["rgb R3=1,R2=1,G3=0"]}),
        ("rgb-grain", "RGB の線 R0・G0・B0・R1 浮き", {"cmds": ["rgb R0=Z,G0=Z,B0=Z,R1=Z"]}),
        ("rgb-cyan", "RGB の線 R3=0、G3=1、B3=1", {"cmds": ["rgb R3=0,G3=1,B3=1"]}),
        ("char-kana", "文字 ROM の線 A10=1（半角カナへ）", {"cmds": ["char A10=1"]}),
        ("char-hira", "文字 ROM の線 A12=1（ひらがなへ）", {"cmds": ["char A12=1"]}),
        ("char-kanji", "文字 ROM の線 A13・A12=1（漢字の 21〜22 区へ）", {"cmds": ["char A13=1,A12=1"]}),
        ("char-kanji2", "文字 ROM の線 A14・A13・A12=1（漢字の 43〜44 区へ）", {"cmds": ["char A14=1,A13=1,A12=1"]}),
        ("char-kanji3", "文字 ROM の線 A14=1（漢字の 27〜28 区へ）", {"cmds": ["char A14=1"]}),
        ("char-half", "文字 ROM の線 A13・A12=A5（半分の字が漢字へ）", {"cmds": ["char A13=A5,A12=A5"]}),
        ("sync-acrtc", "同期化の段 ACRTC 0", {"cmds": ["sync acrtc 0"]}),
        ("sync-doc", "同期化の段 DOC 1＋DOC のクロック 8.003 MHz（外）", {"cmds": ["clock doc 8.003e6", "sync doc 1"]}),
        ("fb-motor", "音の帰還 9 kΩ・10 µF（モーターボーティング）", {"cmds": ["fb doc 9000 10e-6"]}),
        ("fb-squeal", "音の帰還 7 kΩ・4.7 nF（高い鳴き）", {"cmds": ["fb doc 7000 4.7e-9"]}),
        ("docca-float", "DOC のチャネルの線 CA1 浮き", {"cmds": ["docca CA1=Z"]}),
        ("docca-merge", "DOC のチャネルの線 CA2=CA1（声が重なる）", {"cmds": ["docca CA2=CA1"]}),
        ("docbus-page", "DOC 波形 RAM の線 A13⇔A14（表の頁）", {"cmds": ["docbus A13=A14,A14=A13"]}),
        ("docbus-a12", "DOC 波形 RAM の線 A12=1", {"cmds": ["docbus A12=1"]}),
        ("adpcm-chop", "MSM5205 の RESET を D0 に", {"cmds": ["adpcm RESET=D0"]}),
        ("doc-crunch", "DOC のクロック 11 MHz", {"cmds": ["clock doc 11e6"]}),
    ]
    return c + one


# ---- 録る ----

class Rig:
    def __init__(self, cart):
        self.c = look.Chain(cart, 4, ring=True)
        self.c.run_until(2, 0)
        for m in self.c.m:
            m.call("save_state", slot="base")
        self.saved = (self.c.k, list(self.c.back))

    def close(self):
        self.c.close()

    def reset(self):
        self.c.k, self.c.back = self.saved[0], list(self.saved[1])
        for m in self.c.m:
            m.call("load_state", slot="base")
            m.call("bend", cmd="factory")
            m.call("bend", cmd="mode bend")
            m.call("audio", keep=False)
            m.bus_errors = 0

    def bend(self, cmd):
        for m in self.c.m:
            m.call("bend", cmd=cmd)

    def record(self, spec, frames, fdir, pats, live):
        self.reset()
        for cmd in spec.get("cmds", []):
            self.bend(cmd)
        if "view" in spec:
            self.c.send([0xBF, 109, spec["view"]])
        ev, plen = [], 0.0
        if spec.get("pat"):
            beats, _bar, body = pats[spec["pat"]]
            ev, plen = expand(body), beats
            self.bend("clock sc 3579545")       # 舞台の型の始め（FC85Play.StartPattern）と同じ
        sweeps = [spec["sweep"]] if spec.get("sweep") else []
        if spec.get("knob"):
            # 舞台でつまみを回すと、ほかのつまみの 0 のときの命令もみな送る（hue の 0 は色副搬送波を元の値に）
            for name, rows in live.items():
                if name != spec["knob"]:
                    for row in rows:
                        self.bend(row[4])
            sweeps = [(tmpl, lo, hi, log) for lo, hi, log, tmpl, _off in live[spec["knob"]]]
        last_sweep = None
        n = 0
        for f in range(frames):
            b0, b1 = f * look.FRAME_US / BEAT_US, (f + 1) * look.FRAME_US / BEAT_US
            if ev:
                for b, cmd in ev:
                    k = math.ceil((b0 - b) / plen) if b0 > b else 0
                    t = b + k * plen
                    while t < b1:
                        if t >= b0:
                            self.bend(cmd)
                        t += plen
            if sweeps:
                u = min(1.0, (f / frames) * 1.05)
                step = round(u * 40) / 40
                if step != last_sweep:
                    last_sweep = step
                    for tmpl, lo, hi, log in sweeps:
                        v = lo * (hi / lo) ** step if log and lo > 0 and hi > 0 else lo + (hi - lo) * step
                        self.bend(tmpl.replace("%", num(v)))
            self.c.step()
            if f % 2 == 1:
                self.c.m[0].call("screenshot", area="view", scale=2, path=os.path.join(fdir, f"{n:04d}.png"))
                n += 1
        wavs = []
        for i, m in enumerate(self.c.m):
            p = os.path.join(fdir, f"seat{i}.wav")
            m.call("audio", path=p)
            wavs.append(p)
        return wavs, n, sum(getattr(m, "bus_errors", 0) for m in self.c.m)


def read_wav(p):
    import numpy as np
    with wave.open(p, "rb") as w:
        return np.frombuffer(w.readframes(w.getnframes()), dtype="<i2").astype(np.float64)


def mix_wavs(paths, out):
    import numpy as np
    a = [read_wav(p) for p in paths]
    n = min(len(x) for x in a)
    s = sum(x[:n] for x in a)
    g = min(1.0, 30000 / max(1.0, float(np.abs(s).max())))
    with wave.open(paths[0], "rb") as w:
        params = w.getparams()
    with wave.open(out, "wb") as w:
        w.setparams(params)
        w.writeframes((s * g).astype("<i2").tobytes())
    return s


def frames_array(fdir, every=6):
    import numpy as np
    from PIL import Image
    names = sorted(f for f in os.listdir(fdir) if f.endswith(".png"))
    return [np.asarray(Image.open(os.path.join(fdir, f)).convert("RGB"), dtype=np.float64) for f in names[::every]]


def raw_mix(fdir):
    """席ごとの音（frames/<名前>/seat*.wav）をそのまま足す（大きさを比べるので、そろえない）"""
    a = [read_wav(os.path.join(fdir, f"seat{i}.wav")) for i in range(4)]
    n = min(len(x) for x in a)
    return sum(x[:n] for x in a)


def bands_db(s, rate=48000):
    """左右を平均し、40 Hz〜16 kHz を対数で 24 の帯に分けた力（dB）"""
    import numpy as np
    x = s.reshape(-1, 2).mean(axis=1)
    n, hop = 4096, 2048
    win = np.hanning(n)
    p = np.zeros(n // 2 + 1)
    for i in range(0, len(x) - n, hop):
        p += np.abs(np.fft.rfft(x[i:i + n] * win)) ** 2
    f = np.fft.rfftfreq(n, 1 / rate)
    edges = np.geomspace(40, 16000, 25)
    return np.array([10 * np.log10(p[(f >= lo) & (f < hi)].sum() + 1e-3) for lo, hi in zip(edges, edges[1:])])


def measure(fdir, ref_dir):
    """工場出荷（か ref）と比べる：画は 6 コマおきの画素の差の平均、音は大きさの差（dB）と音色の差（帯ごとの dB の差の平均。
    両方とも元の最大より 60 dB 下の帯は数えない）。時刻が少しずれても音色の差は大きくならない"""
    import numpy as np
    a, b = frames_array(fdir), frames_array(ref_dir)
    k = min(len(a), len(b))
    img = float(np.mean([np.abs(a[i] - b[i]).mean() for i in range(k)]))
    s, r = raw_mix(fdir), raw_mix(ref_dir)
    rms = float(np.sqrt(np.mean(s ** 2)))
    level = 20 * math.log10(max(1.0, rms) / max(1.0, float(np.sqrt(np.mean(r ** 2)))))
    da, db = bands_db(s), bands_db(r)
    floor = max(da.max(), db.max()) - 60
    live_bands = (da > floor) | (db > floor)
    tone = float(np.mean(np.abs(da - db)[live_bands])) if live_bands.any() else 0.0
    return {"rms": round(rms), "img_diff": round(img, 2), "level_db": round(level, 1), "tone_db": round(tone, 1)}


def merge(dirs, out, cat):
    """何か所かで録った見本を out に集め、工場出荷（か ref）と比べた数を catalog.json に書く"""
    os.makedirs(out, exist_ok=True)
    where, bus = {}, {}
    for d in dirs:
        jp = os.path.join(d, "catalog.json")
        if os.path.isfile(jp):
            with open(jp, encoding="utf-8") as f:
                for row in json.load(f):
                    bus[row["name"]] = row.get("bus_errors", 0)
        for name, _t, _s in cat:
            if name not in where and os.path.isfile(os.path.join(d, f"{name}.mp4")):
                where[name] = d
    rows = []
    for name, title, spec in cat:
        if name not in where:
            continue
        d = where[name]
        ref = spec.get("ref", "base")
        row = {"name": name, "title": title, "spec": spec, "bus_errors": bus.get(name, 0)}
        row.update(measure(os.path.join(d, "frames", name), os.path.join(where[ref], "frames", ref)))
        if name == ref:
            row.update(img_diff=0, level_db=0, tone_db=0)
        for ext in ("mp4", "png"):
            shutil.copyfile(os.path.join(d, f"{name}.{ext}"), os.path.join(out, f"{name}.{ext}"))
        rows.append(row)
        print(name, {k: v for k, v in row.items() if k not in ("spec", "title")}, flush=True)
    with open(os.path.join(out, "catalog.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(rows, f, ensure_ascii=False, indent=1)
    missing = [n for n, _t, _s in cat if n not in where]
    if missing:
        print("見本がない：", ",".join(missing))
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description="ベンドの型ごとに短い動画を録る")
    ap.add_argument("--out", default=os.path.join(HERE, "build", "bendcat"))
    ap.add_argument("--pick", help="録る型（名前をコンマで。既定は全部）")
    ap.add_argument("--beats", type=float, default=8, help="1 本の長さ（拍。120 BPM）")
    ap.add_argument("--rom", help="組んだカートリッジ（何か所かで並べて録るとき、組立てがぶつからないように先に組んで渡す）")
    ap.add_argument("--merge", nargs="+", metavar="DIR", help="録らずに、DIR で録った見本を --out に集めて比べ直す")
    args = ap.parse_args(argv)
    pats, glitch, live = read_cues()
    cat = catalog(pats, glitch, live)
    look.CHAR = char_rom()
    if args.merge:
        return merge(args.merge, args.out, cat)
    if not shutil.which("ffmpeg"):
        print("ffmpeg が PATH にない")
        return 1
    os.makedirs(args.out, exist_ok=True)
    cart = args.rom or os.path.join(args.out, "rom.bin")
    if not args.rom and look.build.main(["-o", cart]) != 0:
        return 1
    pick = set(args.pick.split(",")) if args.pick else None
    need = {spec.get("ref", "base") for name, _t, spec in cat if not pick or name in pick}
    frames = int(round(args.beats * BEAT_US / look.FRAME_US))
    rig = Rig(cart)
    results = []
    try:
        for name, title, spec in cat:
            if pick and name not in pick and name not in need:
                continue
            fdir = os.path.join(args.out, "frames", name)
            shutil.rmtree(fdir, ignore_errors=True)
            os.makedirs(fdir)
            wavs, n, bus = rig.record(spec, frames, fdir, pats, live)
            wav = os.path.join(args.out, f"{name}.wav")
            mix_wavs(wavs, wav)
            mp4 = os.path.join(args.out, f"{name}.mp4")
            subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-framerate", "29.97",
                            "-i", os.path.join(fdir, "%04d.png"), "-i", wav, "-c:v", "libx264", "-pix_fmt", "yuv420p",
                            "-crf", "23", "-c:a", "aac", "-b:a", "128k", "-shortest", "-movflags", "+faststart", mp4],
                           check=True)
            shutil.copyfile(os.path.join(fdir, f"{n // 2:04d}.png"), os.path.join(args.out, f"{name}.png"))
            row = {"name": name, "title": title, "spec": spec, "bus_errors": bus}
            ref = spec.get("ref", "base")
            if name != ref and os.path.isdir(os.path.join(args.out, "frames", ref)):
                row.update(measure(fdir, os.path.join(args.out, "frames", ref)))
            results.append(row)
            print(name, {k: v for k, v in row.items() if k not in ("spec", "title")}, flush=True)
    finally:
        rig.close()
    with open(os.path.join(args.out, "catalog.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(results, f, ensure_ascii=False, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
