#!/usr/bin/env python3
"""PERFORM の見本の曲（約 30 秒、128 BPM、16 小節）を MIDI でエミュレータに流し、音（WAV）と画面（PNG の列と
MP4）に書く。

  py demo.py [--out 道] [--no-video] [--fps-div N]

全部の部（BASS・LEAD・PAD・TEX・太鼓・808）を使い、4 小節ごとに音色を替える。CC の掃引（モーフ、波形の包絡、
粒の位置、崩し）、グライド、ピッチベンド、ダック、ハットとスネアの連打（1/32・1/64）、ブレイクの切れ端、
Audio IN からの録音（6 小節目に入れ物 1 に録り、9〜12 小節目に粒で鳴らす）を含む。
書くもの（--out、既定 build/demo）：demo.wav、frames/*.png、demo.mp4（ffmpeg が PATH にあれば）、
shot_*.png（区切りの画面）。終わりに予算と取りこぼしの数を出す。
"""

import argparse
import math
import os
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import build  # noqa: E402
from midiseq import (CH_BASS, CH_CTRL, CH_DRUM, CH_KICK, CH_LEAD, CH_PAD, CH_TEX,  # noqa: E402
                     FRAME_US, Seq)

BPM = 128
BEAT = 60_000_000 / BPM
BAR = BEAT * 4
S16 = BEAT / 4
BARS = 16
REC_BAR = 6                                     # この小節の頭で Audio IN を入れ物 1 に録る

# 4 小節の和音（Am・F・C・G）：BASS の根音、PAD の和音、808 の根音
ROOTS = [45, 41, 48, 43]
CHORDS = [(57, 60, 64), (57, 60, 65), (55, 60, 64), (55, 59, 62)]
SUB808 = [33, 29, 36, 31]

# 音色（README の表の番号）
B_SUB, B_SAW, B_ACID, B_REESE = 0, 1, 4, 6
L_SYNC, L_ARP, L_GLYPH = 2, 5, 10
P_HOLLOW, P_VOXPAD, P_GLASS = 1, 2, 3
T_STONE, T_FOLEY, T_STUTTER = 2, 3, 5


def t_of(bar, step=0.0):
    return bar * BAR + step * S16


def groove():
    s = Seq(running_status=True)
    # 始めの設定
    s.prog(0, CH_BASS, B_SUB)
    s.prog(0, CH_LEAD, L_ARP)
    s.prog(0, CH_PAD, P_HOLLOW)
    s.prog(0, CH_TEX, T_FOLEY)
    s.cc(0, CH_LEAD, 10, 44)
    s.cc(0, CH_PAD, 7, 84)
    s.cc(0, CH_TEX, 7, 90)
    s.cc(0, CH_DRUM, 41, 58)                    # スネア・クラップを少し左
    for bar in range(BARS):
        sec = bar // 4
        ci = bar % 4
        root, chord = ROOTS[ci], CHORDS[ci]
        t0 = t_of(bar)
        # ---- 区切りごとの音色の替え
        if bar == 4:
            s.prog(t0 - 2000, CH_BASS, B_SAW)
            s.cc(t0 - 1500, CH_BASS, 65, 127)    # グライド
            s.cc(t0 - 1200, CH_BASS, 5, 40)
        if bar == 8:
            s.prog(t0 - 2000, CH_BASS, B_REESE)
            s.prog(t0 - 1800, CH_LEAD, L_SYNC)
            s.prog(t0 - 1600, CH_PAD, P_VOXPAD)
            s.prog(t0 - 1400, CH_TEX, T_STONE)  # 6 小節目に録った音を粒で
            s.cc(t0 - 1200, CH_CTRL, 20, 80)     # ダック（キックで PAD・TEX・BASS を下げる）
            s.cc(t0 - 1000, CH_LEAD, 10, 64)
        if bar == 12:
            s.prog(t0 - 2000, CH_BASS, B_ACID)
            s.prog(t0 - 1800, CH_LEAD, L_GLYPH)
            s.prog(t0 - 1600, CH_PAD, P_GLASS)
            s.prog(t0 - 1400, CH_TEX, T_STUTTER)
            s.cc(t0 - 1000, CH_LEAD, 10, 90)
        # ---- 太鼓
        for b in range(4):
            tb = t0 + b * BEAT
            last_beat = (bar in (7, 15) and b == 3)
            if sec < 3 and not last_beat:
                s.hit(tb, CH_DRUM, 36, 120 if b == 0 else 108)
            if sec == 3 and not last_beat:
                # 808（ch 11、半音階）：1 拍目と 3 拍目の裏、和音の根音
                if b in (0, 2):
                    s.note(tb, CH_KICK, SUB808[ci], 124, BEAT * (1.4 if b == 0 else 0.9))
                if b == 1:
                    s.note(tb + 2 * S16, CH_KICK, SUB808[ci] + 12, 96, S16 * 1.5)
            if bar >= 2 and b in (1, 3) and not last_beat:
                s.hit(tb, CH_DRUM, 39, 110)
                if sec >= 2:
                    s.hit(tb + 200, CH_DRUM, 38, 96)
            if bar >= 4:
                s.hit(tb + 2 * S16, CH_DRUM, 46, 78)
        for k in range(16):
            if bar in (11, 15) and k >= 12:
                continue                          # 連打に替える
            if not (k % 4 == 2 and bar >= 4):
                s.hit(t0 + k * S16, CH_DRUM, 42, 92 if k % 2 else 58)
            if k in (3, 10) and bar >= 1:
                s.hit(t0 + k * S16, CH_DRUM, 37, 70)
        if bar in (8, 9, 10, 11):
            # ブレイクの切れ端（60〜67）を 8 分で並べ替える
            order = [0, 1, 2, 5, 4, 1, 6, 3] if bar % 2 == 0 else [0, 3, 2, 1, 4, 7, 6, 5]
            for j, sl in enumerate(order):
                s.hit(t0 + j * 2 * S16 + S16, CH_DRUM, 60 + sl, 84)
        if bar == 7:
            for j, n in enumerate((50, 48, 45, 43)):
                s.hit(t0 + 12 * S16 + j * S16, CH_DRUM, n, 104)
        if bar == 11:
            # ハットの 1/32（170 BPM の 1/64 と同じ間隔）
            for j in range(8):
                s.hit(t0 + 12 * S16 + j * S16 / 2, CH_DRUM, 42, 70 + j * 6)
        if bar == 15:
            # スネアの連打：16 分 → 32 分 → 64 分
            t = t0 + 8 * S16
            for j in range(4):
                s.hit(t + j * S16, CH_DRUM, 38, 80 + j * 4)
            t += 4 * S16
            for j in range(4):
                s.hit(t + j * S16 / 2, CH_DRUM, 38, 92 + j * 4)
            t += 2 * S16
            for j in range(8):
                s.hit(t + j * S16 / 4, CH_DRUM, 38, 104 + j * 3)
        # ---- BASS
        if sec == 0:
            for k in (2, 6, 10, 14):
                s.note(t0 + k * S16, CH_BASS, root, 104, S16 * 1.6)
        elif sec == 1:
            pat = [0, 0, 12, 0, 0, 7, 0, 12]
            for j, iv in enumerate(pat):
                s.note(t0 + j * 2 * S16, CH_BASS, root - 12 + iv, 100 + (j % 2) * 10, S16 * 2.2)  # 重ねてグライド
            for j in range(16):
                s.cc(t0 + j * S16 + 400, CH_BASS, 74, int(40 + 60 * (0.5 - 0.5 * math.cos((bar * 16 + j) / 16 * math.pi))))
        elif sec == 2:
            s.note(t0, CH_BASS, root - 12, 110, BAR * 0.95)
            s.cc(t0 + 300, CH_BASS, 74, 90 + ci * 9)
        else:
            pat = [0, 12, 0, 0, 12, 0, 7, 0, 0, 12, 0, 3, 0, 12, 10, 0]
            for j, iv in enumerate(pat):
                s.note(t0 + j * S16, CH_BASS, root - 12 + iv, 90 + (j % 3) * 12, S16 * 0.6)
            for j in range(8):
                s.cc(t0 + j * 2 * S16 + 300, CH_BASS, 71, 30 + ((bar - 12) * 8 + j) * 3)
        # ---- PAD（1 小節ずつ和音。少し早く離して重ならないように）
        for j, n in enumerate(chord):
            s.note(t0 + j * 400, CH_PAD, n, 70 + j * 6, BAR - 30_000)
        # ---- LEAD
        if sec == 1 or sec == 3:
            arp = [chord[0] + 12, chord[1] + 12, chord[2] + 12, chord[1] + 24]
            for k in range(16):
                n = arp[(k + bar) % 4] + (12 if (k // 4) % 2 and sec == 3 else 0)
                s.note(t0 + k * S16, CH_LEAD, n, 80 + (k % 4 == 0) * 30, S16 * 0.5)
            if sec == 3:
                for j in range(16):
                    s.cc(t0 + j * S16 + 500, CH_LEAD, 74, (bar - 12) * 32 + j * 2)
        elif sec == 2:
            mel = [(0, 76, 3), (4, 74, 2), (6, 72, 2), (8, 76, 6), (14, 79, 2)] if bar % 2 == 0 else \
                  [(0, 77, 4), (4, 76, 4), (8, 72, 4), (12, 71, 4)]
            for st, n, ln in mel:
                s.note(t0 + st * S16, CH_LEAD, n, 100, ln * S16 - 4000)
            # 1 小節の終わりで 2 半音下から持ち上げる
            for j in range(8):
                s.bend(t0 + 14 * S16 + j * 8000, CH_LEAD, -8192 + j * 1170)
            s.bend(t0 + BAR - 2000, CH_LEAD, 0)
        # ---- TEX
        if sec == 0 and ci == 0:
            s.note(t0, CH_TEX, 60, 96, BAR * 4 - 50_000)
        if sec == 0:
            for j in range(16):
                s.cc(t0 + j * S16 + 700, CH_TEX, 107, (bar * 16 + j) * 2 % 128)
        if sec == 1 and ci == 0:
            s.prog(t0 - 1000, CH_TEX, 0)          # NOISE WSH の立ち上がり
            s.cc(t0 - 800, CH_TEX, 7, 60)
            s.note(t0 + BAR * 3, CH_TEX, 72, 90, BAR - 40_000)
        if sec == 2:
            if ci == 0:
                s.note(t0, CH_TEX, 60, 100, BAR * 4 - 50_000)
                s.cc(t0 + 600, CH_TEX, 7, 100)
                s.cc(t0 + 700, CH_TEX, 84, 90)    # 粒の位置を散らす
                s.cc(t0 + 800, CH_TEX, 82, 10)
            for j in range(8):
                s.cc(t0 + j * 2 * S16 + 900, CH_TEX, 107, (ci * 8 + j) * 4)
        if sec == 3:
            for k in (0, 3, 6, 8, 10, 11, 14, 15):
                s.note(t0 + k * S16, CH_TEX, 60 + (k % 3) * 5, 96, S16 * 0.8)
            s.cc(t0 + 1200, CH_TEX, 81, [127, 70, 40, 20][ci])      # bit を落とす
            s.cc(t0 + 1300, CH_TEX, 80, [127, 110, 70, 50][ci])     # 標本化を落とす
    # 6 小節目：Audio IN を入れ物 1 に録る（ch 16 の鍵 1）
    s.hit(t_of(REC_BAR), CH_CTRL, 1, 100)
    # 終わり：全部離して、最後の一打
    tend = t_of(BARS)
    for ch in (CH_BASS, CH_LEAD, CH_PAD, CH_TEX):
        s.cc(tend - 3000, ch, 123, 0)
    s.cc(tend - 2000, CH_CTRL, 20, 0)
    s.hit(tend, CH_DRUM, 36, 127)
    s.hit(tend + 300, CH_DRUM, 49, 110)
    s.note(tend, CH_PAD, 45, 90, 1_200_000)
    s.note(tend + 300, CH_PAD, 57, 80, 1_200_000)
    return s


def input_chord(seconds_from, seconds=1.0, rate=48000):
    """Audio IN に入れる音（自分で作った鐘のような和音。1 秒ずつ）"""
    out = []
    freqs = [(220.0, 0.45), (277.18, 0.25), (329.63, 0.25), (440.0, 0.12), (660.0, 0.06)]
    for i in range(int(seconds * rate)):
        t = seconds_from + i / rate
        env = math.exp(-t * 1.2) * min(1.0, t * 40)
        v = sum(a * math.sin(2 * math.pi * f * t * (1 + 0.004 * math.sin(2 * math.pi * 5 * t))) for f, a in freqs)
        x = int(max(-32767, min(32767, 0.42 * env * v * 32767)))
        out += [x, x]
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=os.path.join(HERE, "build", "demo"))
    ap.add_argument("--no-video", action="store_true", help="画面の列と MP4 を書かない")
    ap.add_argument("--fps-div", type=int, default=2, help="何フレームごとに画面を撮るか（既定 2＝約 30 枚／秒）")
    a = ap.parse_args(argv)

    root = build.find_root()
    if not root:
        print("fc85 の根が見つからない（fc85-root）", file=sys.stderr)
        return 1
    sys.path.insert(0, os.path.join(root, "sdk", "tools"))
    from fc85emu import Emulator

    os.makedirs(a.out, exist_ok=True)
    rom = os.path.join(a.out, "rom.bin")
    if build.main(["-o", rom]) != 0:
        return 1
    frames_dir = os.path.join(a.out, "frames")
    if not a.no_video:
        shutil.rmtree(frames_dir, ignore_errors=True)
        os.makedirs(frames_dir)

    seq = groove()
    stats = {"n": 0, "cpu": 0.0, "cpu_max": 0.0, "acrtc": 0.0, "bus": 0, "doc": 0, "acrtc_w": 0, "shot": 0}
    shots = {int(t_of(b) / FRAME_US / a.fps_div) + 30: f"shot_bar{b:02d}.png" for b in (1, 5, 9, 13)}

    with Emulator(root) as emu:
        emu.call("load", cart=rom)
        emu.call("run", frames=90)
        syms = {s["name"]: s["addr"] for s in emu.call("symbols", prefix="perf_idle")["found"]}
        idle = [[syms["perf_idle"], syms["perf_idle_end"]]]
        emu.call("audio", keep=False)

        def peek(label, n):
            return int(emu.call("peek", addr=label, len=n)["hex"], 16)

        lost0 = peek(0x100656, 2)
        ticks0, late0, drop0 = peek("v_ticks", 4), peek("v_late", 2), peek("v_drop", 2)

        def before(e, t0):
            # 録る小節の頭の前後 2 秒に Audio IN の音を入れる（溜まりは 1 秒まで）
            rec = t_of(REC_BAR)
            if rec - 1_000_000 <= t0 < rec + 1_500_000:
                e.call("audio_in", samples=input_chord(max(0.0, (t0 - rec) / 1e6)))

        def after(e, r):
            b = r["budget"]
            stats["n"] += 1
            stats["cpu"] += b["cpu_busy"]
            stats["cpu_max"] = max(stats["cpu_max"], b["cpu_busy_max"])
            stats["acrtc"] += b["acrtc_busy"]
            stats["bus"] += r["bus_errors"]
            stats["doc"] += r["doc_rule_warnings"]
            stats["acrtc_w"] += r["acrtc_rule_warnings"]
            if not a.no_video:
                k = stats["shot"]
                p = os.path.join(frames_dir, f"{k:05d}.png")
                e.call("screenshot", path=p, area="view", scale=2)
                if k in shots:
                    shutil.copyfile(p, os.path.join(a.out, shots[k]))
                stats["shot"] += 1

        seq.play(emu, tail_us=1_600_000, before=before, after=after, step_frames=a.fps_div,
                 run_args={"idle": idle})
        wav = os.path.join(a.out, "demo.wav")
        au = emu.call("audio", path=wav, keep=False)
        lost = peek(0x100656, 2) - lost0
        ticks, late = peek("v_ticks", 4) - ticks0, peek("v_late", 2) - late0
        drop = peek("v_drop", 2) - drop0
        on = [i for i, o in enumerate(emu.call("doc")["oscillators"]) if o["on"] and o["vol"]]
        rec_ok = bytes.fromhex(emu.call("peek", space="wave", addr=0x2000, len=8192)["hex"])

    n = max(1, stats["n"])
    print(f"音：{wav}（{au['seconds']:.1f} 秒、山 {au['peak']}、RMS {[round(x) for x in au['rms']]}）")
    print(f"予算：CPU 平均 {stats['cpu'] / n:.2f}、いちばん重いフレーム {stats['cpu_max']:.2f}、"
          f"ACRTC 平均 {stats['acrtc'] / n:.3f}")
    print(f"音の刻み {ticks}（{ticks / (au['seconds'] or 1):.0f}／秒）、遅れて取り戻した {late}、捨てた {drop}、"
          f"MIDI の取りこぼし {lost}")
    print(f"バスエラー {stats['bus']}、DOC の規約 {stats['doc']}、ACRTC の規約 {stats['acrtc_w']}、"
          f"終わりに鳴っているオシレータ {on}")
    print(f"入れ物 1（録音）：最小 {min(rec_ok)}、最大 {max(rec_ok)}")

    if not a.no_video:
        mp4 = os.path.join(a.out, "demo.mp4")
        ff = shutil.which("ffmpeg")
        if ff:
            fps = f"{60000 // a.fps_div}/1001"
            cmd = [ff, "-y", "-loglevel", "error", "-framerate", fps, "-i", os.path.join(frames_dir, "%05d.png"),
                   "-i", wav, "-c:v", "libx264", "-pix_fmt", "yuv420p", "-crf", "18", "-c:a", "aac", "-b:a", "192k",
                   "-shortest", mp4]
            subprocess.run(cmd, check=True)
            print(f"映像：{mp4}")
        else:
            print("ffmpeg がないので MP4 は書かない")
    return 0


if __name__ == "__main__":
    sys.exit(main())
