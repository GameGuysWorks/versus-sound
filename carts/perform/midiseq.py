#!/usr/bin/env python3
"""MIDI の台本を組んで、エミュレータの MIDI IN に流す（試験と見本の曲で使う）。

台本は（時刻 µs、byte の列）の組の並び。エミュレータの `midi` の手順に `delay_us` を付けて置き、
`run` で進める。`delay_us` は 10 秒までなので、長い台本は 1 秒ずつ置いては進める（Seq.play）。
"""

# 部の MIDI のチャンネル（0 から数える。README の表は 1 から）
CH_BASS, CH_LEAD, CH_PAD, CH_TEX, CH_DRUM = 0, 1, 2, 3, 9
CH_KICK, CH_SNARE, CH_PERC, CH_HAT, CH_CTRL = 10, 11, 12, 13, 15

# 映像の 1 フレーム（262 ライン × 63.5 µs）
FRAME_US = 262 * 63.5


class Seq:
    def __init__(self, running_status=False):
        self.ev = []
        self.running_status = running_status

    def add(self, t_us, data):
        self.ev.append((int(round(t_us)), [int(b) & 0xFF for b in data]))

    def note(self, t, ch, n, vel, dur):
        """dur µs 後に離す。離すのは半分を「ベロシティ 0 の押す」で送る（両方の形を試す）"""
        self.add(t, [0x90 | ch, n, vel])
        off = [0x90 | ch, n, 0] if (n + ch) % 2 else [0x80 | ch, n, 64]
        self.add(t + dur, off)

    def hit(self, t, ch, n, vel):
        self.add(t, [0x90 | ch, n, vel])

    def cc(self, t, ch, c, v):
        self.add(t, [0xB0 | ch, c, v])

    def prog(self, t, ch, p):
        self.add(t, [0xC0 | ch, p])

    def bend(self, t, ch, value):
        v = max(-8192, min(8191, int(value))) + 8192
        self.add(t, [0xE0 | ch, v & 0x7F, v >> 7])

    def end(self):
        return max((t for t, _ in self.ev), default=0)

    def stream(self):
        """時刻の順の（時刻、byte の列）。running_status なら同じ状態の byte を省く"""
        out = []
        last = None
        for t, d in sorted(self.ev, key=lambda x: x[0]):
            st = d[0]
            if st >= 0xF8:
                out.append((t, d))             # リアルタイムの byte は状態を変えない
                continue
            if st >= 0xF0:
                last = None                    # SysEx・システムの共通は状態を消す
                out.append((t, d))
                continue
            if self.running_status and st == last:
                out.append((t, d[1:]))
            else:
                out.append((t, d))
            last = st
        return out

    def play(self, emu, tail_us=0, window_us=1_000_000, after=None, before=None, step_frames=None, run_args=None):
        """台本を流しきるまで進める。窓（window_us）ごとに before(emu, 窓の頭の µs) を呼んでから byte を置き、
        step_frames フレームずつ（省けば窓の全部を 1 回で）進めて、そのたびに after(emu, 進めた結果) を呼ぶ。
        進めた結果の列を返す"""
        stream = self.stream()
        base = emu.call("midi", **{"in": []})["now_us"]
        end = (stream[-1][0] if stream else 0) + tail_us
        results = []
        k = 0
        t0 = 0
        while t0 <= end:
            if before:
                before(emu, t0)
            now = emu.call("midi", **{"in": []})["now_us"] - base
            t1 = t0 + window_us
            # 同じ時刻の byte は 1 回で置く
            while k < len(stream) and stream[k][0] < t1:
                t = stream[k][0]
                data = []
                while k < len(stream) and stream[k][0] == t:
                    data += stream[k][1]
                    k += 1
                emu.call("midi", **{"in": data, "delay_us": max(0, int(t - now))})
            frames = max(1, int(round((t1 - now) / FRAME_US)))
            step = step_frames or frames
            while frames > 0:
                r = emu.call("run", frames=min(step, frames), **(run_args or {}))
                frames -= min(step, frames)
                results.append(r)
                if after:
                    after(emu, r)
            t0 = t1
        return results


def flood(seconds=4.0, bpm=180):
    """負荷の台本：全部の部に 16 分、CC の掃引、ピッチベンド、64 分の連打、クロック、SysEx。
    すべての音は離す（最後に止まらない音がないかを見る）"""
    s = Seq(running_status=True)
    six = 60_000_000 / bpm / 4                 # 16 分（µs）
    n16 = int(seconds * 1_000_000 / six)
    for k in range(n16):
        t = k * six
        s.note(t, CH_BASS, 36 + (k * 7) % 12, 90 + k % 30, six * 0.8)
        s.note(t, CH_LEAD, 60 + (k * 5) % 24, 70 + k % 50, six * 0.6)
        for j, iv in enumerate((0, 4, 7)):
            s.note(t + j * 300, CH_PAD, 55 + (k // 4) % 12 + iv, 60 + j * 10, six * 0.9)
        s.note(t, CH_TEX, 48 + (k * 3) % 36, 80, six * 0.7)
        s.hit(t, CH_DRUM, (36, 42, 38, 42)[k % 4], 100 + k % 27)
        if k % 2:
            s.hit(t + six / 2, CH_DRUM, 35, 90)
        if k % 8 == 4:
            s.hit(t, CH_DRUM, 60 + k % 8, 110)         # 割った一片
        # 64 分の連打（ハイハット）
        for r in range(4):
            s.hit(t + r * six / 4, CH_DRUM, 42, 60 + r * 15)
    # CC の掃引（20 ms ごと、running status）
    step = 20_000
    for j in range(int(seconds * 1_000_000 / step)):
        t = j * step
        v = (j * 3) % 128
        s.cc(t, CH_BASS, 74, v)
        s.cc(t + 50, CH_LEAD, 74, 127 - v)
        s.cc(t + 100, CH_PAD, 10, v)
        s.cc(t + 150, CH_TEX, 107, v)
        s.bend(t + 200, CH_LEAD, (v - 64) * 128)
        if j % 10 == 0:
            s.cc(t + 300, CH_PAD, 7, 64 + v // 2)
    # クロック（24 ppq）と SysEx
    for j in range(int(seconds * bpm / 60 * 24)):
        s.add(j * 60_000_000 / bpm / 24 + 7, [0xF8])
    for j in range(int(seconds)):
        s.add(j * 1_000_000 + 333, [0xF0, 0x7D, 1, 2, 3, 4, 5, 0xF7])
    s.bend(seconds * 1_000_000, CH_LEAD, 0)
    return s
