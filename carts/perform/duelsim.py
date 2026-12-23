#!/usr/bin/env python3
"""決闘（README.md §11）の試しと見本：PERFORM の仮想機を何台か、エミュレータの窓口で MIDI の輪につなぐ。

並べ手の台本（時刻 µs、byte の列）を 1 台目の MIDI IN に置き、1 フレームずつ全部の台を進めながら、各台の MIDI OUT
（スルーと自分の便り）を次の台の IN へ、最後の台の OUT のうち席のチャンネル（5〜8）の便りを 1 台目の IN へ戻す
（UZDoom の舞台の `fc85ring on 5-8` と同じ）。次の台へは、前の台がそのフレームに送り終えた byte をフレームの頭に
置くので、輪を 1 段渡るごとに最大 1 フレーム（約 16.7 ms）遅れる（MIDI のクロック 1 つより短い）。

    py duelsim.py [--seconds 12] [--out build/duel]     # 見本の決闘を流して、席ごとの WAV・PNG と、送った便りの数
    py duelsim.py --movie roll [--seconds 18]           # 席 A の画面と 2 台の音を build/duel/roll.mp4 に（ffmpeg）

試験（test_rom.py の TestDuel）もこれを使う。
"""

import argparse
import os
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import midiseq  # noqa: E402

CH_BASS, CH_LEAD, CH_PAD, CH_TEX, CH_DRUM, CH_CTRL = 0, 1, 2, 3, 9, 15
SEAT_CH0 = 4                     # 席 s の便りは 5＋s チャンネル目（0 から数えて 4＋s）


def data_len(st):
    if st >= 0xF0:
        return {0xF1: 1, 0xF2: 2, 0xF3: 1}.get(st, 0)
    return 1 if (st & 0xE0) == 0xC0 else 2


class Assembler:
    """MIDI の byte の列を、ランニングステータスを開いたメッセージに組み立てる（リアルタイムと SysEx は外す）"""

    def __init__(self):
        self.st = 0
        self.data = []
        self.sysex = False

    def feed(self, b):
        out = []
        if b >= 0xF8:
            return out
        if b & 0x80:
            self.sysex = b == 0xF0
            self.st = b if (b < 0xF0 or b in (0xF1, 0xF2, 0xF3)) else 0
            self.data = []
            return out
        if self.sysex or not self.st:
            return out
        self.data.append(b)
        if len(self.data) == data_len(self.st):
            out.append([self.st] + self.data)
            self.data = []
            if self.st >= 0xF0:
                self.st = 0
        return out


def control(seq, t, cc, v):
    seq.cc(t, CH_CTRL, cc, v)


def duel_setup(seq, t=0, units=2, turn_bars=1, form=1, skill=127, follow=2, glitch=(0, 0, 0, 0)):
    """決闘を入れる 16 チャンネル目の CC（README.md §11.2）"""
    control(seq, t, 90, 127)                     # 決闘
    control(seq, t + 3000, 102, 0)               # 席を数える
    control(seq, t + 4000, 103, units)
    control(seq, t + 5000, 91, turn_bars)
    control(seq, t + 6000, 92, form)
    control(seq, t + 7000, 93, follow)
    for s in range(4):
        control(seq, t + 8000 + s * 1000, 110 + s, skill)
        control(seq, t + 12000 + s * 1000, 86 + s, glitch[s])


# LEAD の句（16 分の位置、鍵、16 分の長さ）。呼ぶ小節（0、2、4、…）で句 0・2・0・2 … を弾く
PHRASES = [
    [(0, 64, 3), (4, 67, 2), (6, 71, 2), (8, 74, 4), (12, 71, 2), (14, 69, 2)],
    [(0, 76, 2), (2, 74, 2), (4, 71, 4), (10, 67, 2), (12, 69, 4)],
    [(0, 71, 2), (3, 72, 1), (4, 74, 4), (8, 76, 2), (10, 79, 2), (12, 76, 4)],
    [(0, 67, 6), (8, 64, 2), (10, 66, 2), (12, 67, 2), (14, 71, 2)],
]
T0 = 200_000                     # 曲の頭（µs）
BAR_US = 2_000_000               # 120 BPM の 1 小節


def demo_song(bars=6, bpm=120, t0=T0, **setup):
    """見本：E の短調。LEAD は 1 小節ごとに違う 16 分の句、BASS・PAD・太鼓は通しで"""
    s = midiseq.Seq()
    duel_setup(s, **setup)
    clk = 60e6 / bpm / 24
    six = clk * 6
    s.add(t0 - 1000, [0xFA])
    for k in range(bars * 96 + 24):
        s.add(t0 + k * clk, [0xF8])
    phrases = PHRASES
    for bar in range(bars):
        tb = t0 + bar * 16 * six
        for st, n, d in phrases[bar % len(phrases)]:
            s.note(tb + st * six, CH_LEAD, n, 100, d * six * 0.9)
        for b in range(4):
            s.note(tb + b * 4 * six, CH_BASS, (40, 40, 36, 38)[bar % 4], 100, 3 * six)
            s.hit(tb + b * 4 * six, CH_DRUM, 36, 110)
            s.hit(tb + (b * 4 + 2) * six, CH_DRUM, 42, 70)
        for iv in (0, 3, 7):
            s.note(tb, CH_PAD, 52 + iv, 70, 15 * six)
    return s


class Ring:
    """仮想機の輪。emus は fc85emu.Emulator（load して起動を済ませたもの）。cut は、台と台の間で外す席の
    チャンネル（0 から数える。線を切った試し。並べ手の便りとクロックは通す）"""

    def __init__(self, emus, ret_channels=range(SEAT_CH0, SEAT_CH0 + 4), cut=()):
        self.emus = emus
        self.ret = set(ret_channels)
        self.cut = set(cut)
        self.cut_asm = [Assembler() for _ in emus]
        self.asm = [Assembler() for _ in emus]
        self.ret_asm = Assembler()
        self.back = []                           # 1 台目へ戻す byte
        self.out = [[] for _ in emus]            # 台ごとの送った便り（フレーム、メッセージ）
        self.frame = 0
        self.results = [[] for _ in emus]

    def run(self, seq, seconds, after=None):
        stream = seq.stream()
        a = self.emus[0]
        base = a.call("midi", **{"in": []})["now_us"]
        k = 0
        frames = int(seconds * 1e6 / midiseq.FRAME_US)
        for _ in range(frames):
            now = a.call("midi", **{"in": []})["now_us"] - base
            t1 = now + midiseq.FRAME_US
            if self.back:
                a.call("midi", **{"in": self.back})
                self.back = []
            while k < len(stream) and stream[k][0] < t1:
                t = stream[k][0]
                data = []
                while k < len(stream) and stream[k][0] == t:
                    data += stream[k][1]
                    k += 1
                a.call("midi", **{"in": data, "delay_us": max(0, int(t - now))})
            carry = None
            for i, e in enumerate(self.emus):
                if carry:
                    e.call("midi", **{"in": carry})
                r = e.call("run", frames=1, stop_on_bus_error=True)
                self.results[i].append(r)
                got = [o["byte"] for o in e.call("midi", **{"in": []})["out"]]
                for b in got:
                    for m in self.asm[i].feed(b):
                        self.out[i].append((self.frame, m))
                carry = self.cut_wire(i, got) if self.cut else got
            for b in carry or []:
                for m in self.ret_asm.feed(b):
                    if m[0] < 0xF0 and (m[0] & 15) in self.ret:
                        self.back += m
            if after:
                after(self, self.frame)
            self.frame += 1

    def cut_wire(self, i, got):
        """台 i の OUT から、切った席のチャンネルの便りを外す（ほかは組み立て直して流す）"""
        out = []
        for b in got:
            if b >= 0xF8:
                out.append(b)
                continue
            for m in self.cut_asm[i].feed(b):
                if not (m[0] < 0xF0 and (m[0] & 15) in self.cut):
                    out += m
        return out


def notes_on(msgs, ch):
    return [(f, m[1]) for f, m in msgs if (m[0] & 0xF0) == 0x90 and (m[0] & 15) == ch and m[2] > 0]


def bar_of(frame, t0=T0):
    """便りを送ったフレームの小節（小節の頭の音は 1〜2 フレーム遅れて出るので、0.1 秒ずらして数える）"""
    return int((frame * midiseq.FRAME_US - t0 + 100_000) // BAR_US)


def notes_by_bar(msgs, ch):
    out = {}
    for f, n in notes_on(msgs, ch):
        out.setdefault(bar_of(f), []).append(n)
    return out


# 調の中の度（duel.c の deg_of・note_of と同じ。E の短調）
SCALE_MINOR = [0, 2, 3, 5, 7, 8, 10]


def deg_of(note, key=4, scale=SCALE_MINOR):
    o, pc = divmod(note + 132 - key, 12)
    i = max(j for j in range(7) if scale[j] <= pc)
    return o * 7 + i, pc - scale[i]


def note_of(deg, alter, key=4, scale=SCALE_MINOR):
    o, i = divmod(max(deg, 0), 7)
    n = o * 12 + scale[i] + alter + key - 132
    while n < 0:
        n += 12
    while n > 127:
        n -= 12
    return n


def transform(notes, form):
    """返しの形（duel.c の transform の音の高さと並び。1 ECHO、2 OCTAVE、3 RETRO、4 INVERT、5 THIRD）"""
    if form == 2:
        return [n + 12 for n in notes]
    if form == 3:
        return list(reversed(notes))
    if form == 4:
        d0 = deg_of(notes[0])[0]
        return [note_of(2 * d0 - d, a) for d, a in map(deg_of, notes)]
    if form == 5:
        return [note_of(d + 2, a) for d, a in map(deg_of, notes)]
    return list(notes)


def movie(emus, song, seconds, out, skip=0.0, scale=3):
    """1 台目の画面と、全部の台の音の和を mp4 に。skip は、録る前に進める秒"""
    import array
    import subprocess
    import wave
    from PIL import Image
    tmp, png = out + "-tmp.mp4", out + "-tmp.png"
    ff = []

    def after(ring, f):
        if f < int(skip * 60):
            return
        if not ff:
            for e in emus:
                e.call("audio", keep=False)
        emus[0].call("screenshot", area="active", scale=1, path=os.path.abspath(png))
        with Image.open(png) as im:
            im = im.convert("RGB")
        if not ff:
            ff.append(subprocess.Popen(
                ["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % im.size, "-r", "60000/1001",
                 "-i", "-", "-vf", f"scale=iw*{scale}:ih*{scale}:flags=neighbor", "-c:v", "libx264", "-crf", "14", "-pix_fmt", "yuv420p",
                 tmp], stdin=subprocess.PIPE))
        ff[0].stdin.write(im.tobytes())

    ring = Ring(emus)
    ring.run(song, seconds, after=after)
    ff[0].stdin.close()
    ff[0].wait()
    total, params = None, None
    for i, e in enumerate(emus):
        w = f"{out}-{i}.wav"
        e.call("audio", path=os.path.abspath(w))
        with wave.open(w, "rb") as f:
            params = f.getparams()
            a = array.array("h", f.readframes(f.getnframes()))
        os.remove(w)
        total = list(a) if total is None else [x + y for x, y in zip(total, a)]
    g = min(1.0, 30000 / max(1, max(map(abs, total))))
    with wave.open(out + ".wav", "wb") as f:
        f.setparams(params)
        f.writeframes(array.array("h", (int(x * g) for x in total)).tobytes())
    subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", tmp, "-i", out + ".wav", "-c:v", "copy", "-c:a", "aac", "-b:a", "192k",
                    "-shortest", "-movflags", "+faststart", out + ".mp4"], check=True)
    for x in (tmp, png, out + ".wav"):
        os.remove(x)
    return ring


def main(argv=None):
    ap = argparse.ArgumentParser(description="2 台の PERFORM の決闘を流す")
    ap.add_argument("--seconds", type=float, default=12.0)
    ap.add_argument("--out", default=os.path.join(HERE, "build", "duel"))
    ap.add_argument("--rom", default=os.path.join(HERE, "build", "rom.bin"))
    ap.add_argument("--movie", choices=("roll", "desk"), help="決闘の画面と音を録る（roll ピアノロールの場面、desk 卓の画面の格子）")
    ap.add_argument("--skill", type=int, default=100, help="--movie のうまさ（0〜127）")
    args = ap.parse_args(argv)
    import build
    root = build.find_root()
    sys.path.insert(0, os.path.join(root, "sdk", "tools"))
    from fc85emu import Emulator
    os.makedirs(args.out, exist_ok=True)
    emus = [Emulator(root) for _ in range(2)]
    try:
        for e in emus:
            e.__enter__()
            e.call("load", cart=os.path.abspath(args.rom))
            e.call("run", frames=90)
            e.call("audio", keep=False)
        if args.movie:
            song = demo_song(bars=int(args.seconds / 2) + 1, form=0, skill=args.skill)
            control(song, 20_000, 109, 18 if args.movie == "roll" else 0)
            movie(emus, song, args.seconds, os.path.join(args.out, args.movie), skip=T0 / 1e6)
            print("映像", os.path.join(args.out, args.movie + ".mp4"))
            return 0
        ring = Ring(emus)
        shots = {}

        def after(r, f):
            if f % 60 == 59:
                for i, e in enumerate(r.emus):
                    p = os.path.join(args.out, f"seat{i}-{f + 1:04d}.png")
                    e.call("screenshot", path=os.path.abspath(p))
                    shots.setdefault(i, []).append(p)

        ring.run(demo_song(bars=int(args.seconds / 2) + 1), args.seconds, after=after)
        for i, e in enumerate(emus):
            w = os.path.join(args.out, f"seat{i}.wav")
            e.call("audio", path=os.path.abspath(w))
            calls = notes_on(ring.out[i], SEAT_CH0 + i)
            print(f"席 {i}：送った音 {len(calls)}、判定 "
                  f"{[m[2] for _, m in ring.out[i] if m[0] == 0xB0 | (SEAT_CH0 + i) and m[1] == 20]}")
    finally:
        for e in emus:
            e.__exit__(None, None, None)
    return 0


if __name__ == "__main__":
    sys.exit(main())
