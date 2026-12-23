#!/usr/bin/env python3
"""対戦の上演（carts/versus、UZDoom の舞台 FC85VS）で、輪の外の「演者の fc85」にこのカートリッジを差して流す曲の表を
書く（UZDoom の橋渡しのシーケンサ fc85seq が、輪と同じ MIDI のクロックで流す。DR-019）[P]。

  py mix.py [--out build/mix.seq]            曲の表を書き、曲ごとの重さ（MIDI の byte の混み）を出す
  py mix.py --render house,dnb [--loops 2]   曲をエミュレータで鳴らして build/mix/<曲>.wav に書く（取りこぼしも出す）

上演の音楽を、対戦のカートリッジの 1985年の掛け合いから、前の版（取材の映像）の見本の曲（demo.py）のような今の音へ
移すための曲。人物たちの掛け合い（席 0 太鼓、1 ベース、2 声、3 旋律。E・G・B・D の音）がそのまま上に乗るよう、
E のマイナーで 4 つの和音（Em9・Cmaj7・G6・Dadd9）を回す。

| 曲 | 小節 | 目安の速さ | 中身 |
|---|---|---|---|
| drone | 8 | 112〜120 | 太鼓なし。PAD の和音（2 小節ずつ）、粒のフォーリー、サブ、まばらな物音（Botanica の向き） |
| pulse | 8 | 120 | 4 つ打ちのキックとダック、裏のサブ。5 小節目からハットとクラップ |
| house | 16 | 124〜132 | ハウス：4 つ打ち、裏の開いたハット、16 分のハット、グライドするのこぎりのベース、ダックする VOX PAD、9 小節目からアルペジオ |
| half | 16 | 140（半分の 70 に聞こえる） | ハーフタイム：3 拍目のスネア、808 のグライド、32 分と 3 連のハットの連打、鐘の旋律、切れ端の連打 |
| dnb | 16 | 170 | DnB：自作のブレイクの切れ端を並べ替え、2 ステップのキックとスネア、REESE のベース、弦 |
| outro | 8 | 112 | 太鼓なし。WARM の和音、GLYPH の持続音を bit と標本化で崩していく、FM の鐘 |
| duel | 16 | 120 | 決闘（README.md §11）の並べ手の曲。輪の頭（fc85seq seat 0）に流す。毎小節の LEAD の句、4 小節ずつの和音 |

時刻は F8 の番号（4 分音符に 24、1 小節 96。小数も）で書く。速さはホストのクロックに付いてくるので、曲は速さを
持たない（目安だけ）。曲は繰り返して鳴らすので、音は曲の終わりより前に離す。頭で音色と CC を置き直す。
書き方は UZDoom の橋渡しの SeqLoad（trials/uzdoom/engine/src/fc85/fc85_bridge.cpp）：
  song 名前 小節の数
  F8 の番号 byte の 16 進 …
"""

import argparse
import math
import os
import random
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

from midiseq import (CH_BASS, CH_CTRL, CH_DRUM, CH_LEAD, CH_PAD, CH_TEX, Seq)  # noqa: E402

PPQ = 24
BAR = 4 * PPQ
S16 = PPQ / 4

# 4 小節の和音：根音（BASS）、サブ（808 と SUB の 1 オクターブ下）、PAD の 4 声
ROOT = [40, 36, 43, 38]                     # E2 C2 G2 D2
SUB = [28, 24, 31, 26]                      # E1 C1 G1 D1
CHORD = [(52, 55, 59, 62), (48, 52, 55, 59), (50, 55, 59, 64), (50, 54, 57, 64)]   # Em7・Cmaj7・G6・Dadd9
TONES = [(64, 67, 71, 74, 78), (64, 67, 71, 72, 76), (62, 67, 71, 74, 76), (62, 66, 69, 74, 76)]   # 旋律の音

# 音色（README §02.2 の番号）
B_SUB, B_SAW, B_808, B_ACID, B_REESE = 0, 1, 3, 4, 6
L_SYNC, L_BELL, L_ARP, L_FMBELL = 2, 3, 5, 12
P_STRINGS, P_HOLLOW, P_VOXPAD, P_GLASS, P_WARM = 0, 1, 2, 3, 4
T_NOISE, T_FOLEY, T_STUTTER, T_GLYPHDRN = 0, 3, 5, 8

# 太鼓（ch 10）
K, RIM, SN, CLAP, CH, OH, RIDE, SHAKER, CLAVE = 36, 37, 38, 39, 42, 46, 51, 69, 71
SLICE = 60                                  # ブレイクの切れ端 60〜67


class Song:
    def __init__(self, name, bars, bpm):
        self.name, self.bars, self.bpm = name, bars, bpm
        self.len = bars * BAR
        self.ev = []                        # (F8 の番号, 順, byte の列)
        self.k = 0

    def add(self, t, data):
        t = max(0.0, min(float(t), self.len - 0.25))
        self.ev.append((round(t, 3), self.k, [int(b) & 0xFF for b in data]))
        self.k += 1

    def note(self, t, ch, n, vel, dur):
        end = min(t + dur, self.len - 0.5)  # 繰り返すので、曲の終わりより前に離す
        self.add(t, [0x90 | ch, n, vel])
        self.add(max(end, t + 0.5), [0x80 | ch, n, 0])

    def hit(self, t, ch, n, vel):
        self.add(t, [0x90 | ch, n, vel])

    def cc(self, t, ch, c, v):
        self.add(t, [0xB0 | ch, c, max(0, min(127, int(round(v))))])

    def prog(self, t, ch, p):
        self.add(t, [0xC0 | ch, p])

    def bend(self, t, ch, value):
        v = max(-8192, min(8191, int(value))) + 8192
        self.add(t, [0xE0 | ch, v & 0x7F, v >> 7])

    def events(self):
        return [(t, d) for t, _, d in sorted(self.ev, key=lambda e: (e[0], e[1]))]

    def setup(self, bass=None, lead=None, pad=None, tex=None, duck=0, vols=None):
        """曲の頭：部の音を止めて CC を戻し、音色を置く（繰り返しの頭でも置き直す）"""
        for ch in (CH_BASS, CH_LEAD, CH_PAD, CH_TEX):
            self.cc(0, ch, 123, 0)
            self.cc(0, ch, 121, 0)
        for ch, p in ((CH_BASS, bass), (CH_LEAD, lead), (CH_PAD, pad), (CH_TEX, tex)):
            if p is not None:
                self.prog(0, ch, p)
        self.cc(0, CH_CTRL, 20, duck)
        for ch, v in (vols or {}).items():
            self.cc(0, ch, 7, v)


def t_of(bar, step=0.0):
    return bar * BAR + step * S16


# ---------------------------------------------------------------- 曲

def drone():
    s = Song("drone", 8, 116)
    s.setup(bass=B_SUB, pad=P_HOLLOW, tex=T_FOLEY, lead=L_FMBELL,
            vols={CH_PAD: 92, CH_TEX: 84, CH_BASS: 70, CH_LEAD: 60})
    s.cc(0, CH_TEX, 109, 74)                 # 粒の濃さ
    s.cc(0, CH_TEX, 110, 64)                 # 粒の長さ
    s.cc(0, CH_TEX, 84, 70)                  # 粒の位置を散らす
    s.cc(0, CH_PAD, 72, 90)                  # 離しを長く
    s.cc(0, CH_LEAD, 10, 40)
    rnd = random.Random(85)
    for half in range(4):                    # 2 小節ずつ和音
        ci = half
        t0 = t_of(half * 2)
        for j, n in enumerate(CHORD[ci]):
            s.note(t0 + j * 1.5, CH_PAD, n, 66 + j * 5, 2 * BAR - 6)
        s.note(t0, CH_BASS, SUB[ci] + 12, 64, 2 * BAR - 8)
        # 鐘：和音の上の音を 2 つ、まばらに
        for k, st in enumerate((6, 22)):
            s.note(t0 + st * S16, CH_LEAD, TONES[ci][rnd.randrange(5)] + 12, 52 + k * 8, 3 * S16)
    s.note(0, CH_TEX, 64, 90, s.len)
    for j in range(8 * 16):                  # モーフと粒の位置をゆっくり動かす（16 分ごと）
        t = j * S16
        s.cc(t + 1, CH_PAD, 74, 40 + 40 * (0.5 - 0.5 * math.cos(j / 64 * math.pi)))
        if j % 2 == 0:
            s.cc(t + 2, CH_TEX, 107, (j * 3) % 128)
    # まばらな物音（リム、クラベス、シェイカー。決まった種の乱数）
    for j in range(8 * 16):
        if rnd.random() < 0.13:
            s.hit(j * S16, CH_DRUM, rnd.choice((RIM, CLAVE, SHAKER)), 30 + rnd.randrange(30))
    return s


def pulse():
    s = Song("pulse", 8, 120)
    s.setup(bass=B_SUB, pad=P_HOLLOW, tex=T_FOLEY, duck=70,
            vols={CH_PAD: 88, CH_TEX: 70, CH_BASS: 96})
    s.cc(0, CH_PAD, 85, 127)
    s.cc(0, CH_TEX, 109, 60)
    for bar in range(8):
        ci = bar % 4
        t0 = t_of(bar)
        for b in range(4):
            s.hit(t0 + b * PPQ, CH_DRUM, K, 112 if b == 0 else 100)
        for st in (2, 6, 10, 14):            # 裏のサブ
            s.note(t0 + st * S16, CH_BASS, SUB[ci] + 12, 100, S16 * 1.5)
        for j, n in enumerate(CHORD[ci]):
            s.note(t0 + j, CH_PAD, n, 70 + j * 4, BAR - 4)
        if bar >= 4:
            for st in range(0, 16, 2):
                s.hit(t0 + st * S16 + S16, CH_DRUM, CH, 70 if st % 4 else 50)
            for b in (1, 3):
                s.hit(t0 + b * PPQ, CH_DRUM, CLAP, 96)
        s.cc(t0 + 3, CH_PAD, 74, 50 + bar * 6)
    s.note(0, CH_TEX, 64, 80, s.len)
    return s


def house():
    s = Song("house", 16, 128)
    s.setup(bass=B_SAW, lead=L_ARP, pad=P_VOXPAD, tex=T_FOLEY, duck=85,
            vols={CH_PAD: 84, CH_LEAD: 76, CH_BASS: 100, CH_TEX: 66})
    s.cc(0, CH_BASS, 65, 127)                # グライド
    s.cc(0, CH_BASS, 5, 30)
    s.cc(0, CH_LEAD, 10, 44)
    s.cc(0, CH_DRUM, 41, 58)
    for bar in range(16):
        ci = bar % 4
        root, chord = ROOT[ci], CHORD[ci]
        t0 = t_of(bar)
        last = bar in (7, 15)
        for b in range(4):
            if not (last and b == 3):
                s.hit(t0 + b * PPQ, CH_DRUM, K, 120 if b == 0 else 108)
            s.hit(t0 + b * PPQ + 2 * S16, CH_DRUM, OH, 76)
            if b in (1, 3) and not (last and b == 3):
                s.hit(t0 + b * PPQ, CH_DRUM, CLAP, 108)
        for k in range(16):
            if k % 4 == 2 or (bar == 11 and k >= 12) or (last and k >= 12):
                continue
            s.hit(t0 + k * S16, CH_DRUM, CH, 90 if k % 2 else 54)
            if bar >= 8 and k % 2:
                s.hit(t0 + k * S16 + S16 / 2, CH_DRUM, SHAKER, 40)
        for k in (3, 10):
            s.hit(t0 + k * S16, CH_DRUM, RIM, 64)
        if bar == 11:                         # ハットの 32 分
            for j in range(8):
                s.hit(t0 + 12 * S16 + j * S16 / 2, CH_DRUM, CH, 64 + j * 7)
        if last:                              # スネアの連打：16 分 → 32 分
            for j in range(4):
                s.hit(t0 + 12 * S16 + j * S16 / 2, CH_DRUM, SN, 80 + j * 8)
            for j in range(4):
                s.hit(t0 + 14 * S16 + j * S16 / 2, CH_DRUM, SN, 104 + j * 6)
        # ベース：裏で鳴らし、7・15 の 16 分でオクターブへ滑る
        for st, iv in ((2, 0), (6, 0), (7, 12), (10, 0), (14, 0), (15, 7)):
            s.note(t0 + st * S16, CH_BASS, root + iv, 104 if iv == 0 else 90, S16 * (1.6 if iv == 0 else 0.9))
        s.cc(t0 + 1, CH_BASS, 74, 44 + 50 * (0.5 - 0.5 * math.cos(bar / 8 * math.pi)))
        # PAD：小節ごとの和音（ダックで 4 分ごとに引っ込む）
        for j, n in enumerate(chord):
            s.note(t0 + j * 0.5, CH_PAD, n, 72 + j * 4, BAR - 3)
        # アルペジオ（9 小節目から）
        if bar >= 8:
            arp = [chord[1] + 12, chord[2] + 12, chord[3] + 12, chord[2] + 12, chord[0] + 24, chord[3] + 12]
            for k in range(16):
                s.note(t0 + k * S16, CH_LEAD, arp[(k + bar * 3) % 6], 70 + (k % 4 == 0) * 34, S16 * 0.55)
            for k in range(8):
                s.cc(t0 + k * 2 * S16 + 1, CH_LEAD, 74, 30 + (bar - 8) * 10 + k * 2)
        if bar % 4 == 0:
            s.note(t0, CH_TEX, 69, 76, 2 * BAR)
    return s


def half():
    s = Song("half", 16, 140)
    s.setup(bass=B_808, lead=L_BELL, pad=P_GLASS, tex=T_STUTTER, duck=60,
            vols={CH_PAD: 70, CH_LEAD: 72, CH_BASS: 116, CH_TEX: 74})
    s.cc(0, CH_BASS, 65, 127)                # 808 を重ねて弾くとグライド
    s.cc(0, CH_BASS, 5, 52)
    s.cc(0, CH_LEAD, 10, 84)
    s.cc(0, CH_TEX, 10, 40)
    kick = [0, 7, 10]                        # 16 分の位置（スネアは 3 拍目＝8）
    for bar in range(16):
        ci = bar % 4
        t0 = t_of(bar)
        for st in kick + ([14] if bar % 2 else []):
            s.hit(t0 + st * S16, CH_DRUM, K, 118 if st == 0 else 100)
        s.hit(t0 + 8 * S16, CH_DRUM, SN, 116)
        s.hit(t0 + 8 * S16 + 0.5, CH_DRUM, CLAP, 100)
        # ハット：8 分を基に、小節ごとに連打（32 分、3 連、64 分）
        roll = bar % 4
        for st in range(0, 16, 2):
            if roll == 1 and st >= 12:
                continue
            if roll == 3 and st >= 12:
                continue
            s.hit(t0 + st * S16, CH_DRUM, CH, 84 if st % 4 == 0 else 66)
        if roll == 1:                         # 32 分の連打
            for j in range(8):
                s.hit(t0 + 12 * S16 + j * S16 / 2, CH_DRUM, CH, 60 + j * 6)
        if roll == 3:                         # 3 連（4 分に 6 つ）
            for j in range(6):
                s.hit(t0 + 12 * S16 + j * 4, CH_DRUM, CH, 70 + (j % 3) * 14)
        if bar % 8 == 7:                      # 64 分の連打で次の頭へ
            for j in range(8):
                s.hit(t0 + 14 * S16 + j * S16 / 4, CH_DRUM, CH, 70 + j * 6)
        if bar % 2 == 0:
            s.hit(t0 + 14 * S16, CH_DRUM, OH, 70)
        # 808：根音を長く、7 の 16 分で 1 オクターブ上へ滑り、10 で根音に戻る
        sub = SUB[ci] + 12
        s.note(t0, CH_BASS, sub, 120, 8 * S16)
        s.note(t0 + 7 * S16, CH_BASS, sub + 12, 104, 3.2 * S16)
        s.note(t0 + 10 * S16, CH_BASS, sub, 112, 5 * S16)
        if bar % 4 == 3:
            s.note(t0 + 14 * S16, CH_BASS, sub + 7, 100, 1.8 * S16)
        # PAD：2 小節ずつ、薄く
        if bar % 2 == 0:
            for j, n in enumerate(CHORD[ci]):
                s.note(t0 + j, CH_PAD, n + 12, 60 + j * 4, 2 * BAR - 6)
        # 鐘の旋律（5〜8・13〜16 小節）
        if bar % 8 >= 4:
            tones = TONES[ci]
            for st, k, ln in ((0, 4, 3), (3, 2, 2), (6, 1, 2), (10, 3, 4), (14, 0, 2)):
                s.note(t0 + st * S16, CH_LEAD, tones[k] + 12, 88, ln * S16)
        # 切れ端の連打（9 小節目から。声の切り刻みの代わり）
        if bar >= 8:
            for st in (4, 5, 12, 13) if bar % 2 else (4, 12, 15):
                s.note(t0 + st * S16, CH_TEX, 64 + (st % 3) * 5, 90, S16 * 0.8)
    return s


# 自作のブレイク（170 BPM の 2 拍を 16 分 8 つに割った切れ端）の並べ方。1 小節は 2 回分
BREAKS = [
    [0, 1, 2, 3, 4, 5, 6, 7, 0, 1, 2, 3, 4, 5, 6, 7],
    [0, 1, 2, 5, 4, 5, 6, 3, 0, 0, 2, 3, 4, 7, 6, 5],
    [0, 1, 2, 3, 4, 5, 2, 3, 0, 1, 6, 7, 4, 4, 6, 7],
    [0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 4, 5, 4, 4, 4, 4],
]


def dnb():
    s = Song("dnb", 16, 170)
    s.setup(bass=B_REESE, lead=L_SYNC, pad=P_STRINGS, tex=T_NOISE, duck=40,
            vols={CH_PAD: 72, CH_LEAD: 70, CH_BASS: 104, CH_TEX: 0})
    s.cc(0, CH_DRUM, 34, 100)                 # ブレイクの音量
    for bar in range(16):
        ci = (bar // 2) % 4
        t0 = t_of(bar)
        order = BREAKS[bar % 4] if bar % 8 != 7 else BREAKS[3]
        for k, sl in enumerate(order):
            s.hit(t0 + k * S16, CH_DRUM, SLICE + sl, 96 + (k % 4 == 0) * 20)
        for st in (0, 10):
            s.hit(t0 + st * S16, CH_DRUM, K, 112)
        for st in (4, 12):
            s.hit(t0 + st * S16, CH_DRUM, SN, 100)
        for st in (2, 6, 10, 14):
            s.hit(t0 + st * S16, CH_DRUM, RIDE, 50)
        # REESE：2 小節ずつ根音、モーフを揺らす（9 小節目から 8 分でオクターブを跳ぶ）
        if bar % 2 == 0:
            s.note(t0, CH_BASS, ROOT[ci], 112, 2 * BAR - 4)
        if bar >= 8:
            for st in (6, 14):
                s.note(t0 + st * S16, CH_BASS, ROOT[ci] + 12, 96, S16 * 1.5)
        for j in range(8):
            s.cc(t0 + j * 2 * S16 + 1, CH_BASS, 74, 64 + 50 * math.sin((bar * 8 + j) / 16 * math.pi))
        # 弦（2 小節ずつ）と、旋律の短い刻み（9 小節目から）
        if bar % 2 == 0:
            for j, n in enumerate(CHORD[ci]):
                s.note(t0 + j, CH_PAD, n + 12, 64 + j * 3, 2 * BAR - 6)
        if bar >= 8:
            tones = TONES[ci]
            for st, k in ((0, 0), (3, 2), (6, 1)):
                s.note(t0 + st * S16, CH_LEAD, tones[k] + 12, 84, S16 * 1.2)
        # 8 小節ごとの終わりにノイズの上がり
        if bar % 8 == 7:
            s.note(t0, CH_TEX, 72, 100, BAR - 2)
            for j in range(16):
                s.cc(t0 + j * S16, CH_TEX, 7, 20 + j * 6)
            s.cc(t0 + BAR - 1, CH_TEX, 7, 0)
    return s


def outro():
    s = Song("outro", 8, 112)
    s.setup(bass=B_SUB, lead=L_FMBELL, pad=P_WARM, tex=T_GLYPHDRN,
            vols={CH_PAD: 90, CH_LEAD: 64, CH_BASS: 64, CH_TEX: 78})
    s.cc(0, CH_PAD, 72, 100)
    s.cc(0, CH_LEAD, 10, 30)
    for half_ in range(4):
        ci = half_
        t0 = t_of(half_ * 2)
        for j, n in enumerate(CHORD[ci]):
            s.note(t0 + j * 2, CH_PAD, n, 64 + j * 6, 2 * BAR - 6)
        s.note(t0, CH_BASS, SUB[ci] + 12, 60, 2 * BAR - 8)
        tones = TONES[ci]
        for k, st in enumerate((0, 6, 12, 20, 26)):
            s.note(t0 + st * S16, CH_LEAD, tones[(k * 2) % 5] + 12, 50 + k * 6, 4 * S16)
    s.note(0, CH_TEX, 52, 92, s.len)
    # 持続音を bit と標本化で崩していく（ソフトの崩し。8 小節で戻る）
    for j in range(64):
        t = j * 1.5 * S16
        f = j / 63
        s.cc(t + 2, CH_TEX, 81, 127 - 100 * f)
        s.cc(t + 3, CH_TEX, 80, 127 - 90 * f)
    return s


def duel():
    """決闘（README.md §11）の並べ手の曲：輪の頭（主。fc85seq seat 0）に流す。LEAD は毎小節 16 分の句を出し、呼ぶ番の
    本体だけがそれを弾いて線に送る（返す番は線から返す）。和音は 4 小節ずつ（2 小節の呼びと返しが同じ和音に乗る）。
    BASS と太鼓は席 A、PAD と TEX は席 B が鳴らす（部の組 CC 96〜99 の既定）[P]"""
    s = Song("duel", 16, 120)
    s.setup(bass=B_SAW, pad=P_STRINGS, tex=T_FOLEY, duck=40,
            vols={CH_PAD: 80, CH_TEX: 70, CH_BASS: 100})
    s.cc(0, CH_BASS, 74, 56)
    s.cc(0, CH_TEX, 109, 50)
    rnd = random.Random(1985)
    shapes = [(0, 3, 4, 6, 8, 12, 14), (0, 2, 4, 7, 10, 12), (0, 4, 6, 8, 11, 14), (0, 3, 6, 8, 10, 12, 15)]
    for bar in range(16):
        ci = bar // 4
        t0 = t_of(bar)
        last = bar % 4 == 3
        for b in range(4):
            s.hit(t0 + b * PPQ, CH_DRUM, K if b in (0, 2) else SN, 112 if b == 0 else 100)
            if b in (1, 3):
                s.hit(t0 + b * PPQ + 1, CH_DRUM, CLAP, 80)
        for st in range(0, 16, 2):
            s.hit(t0 + st * S16, CH_DRUM, CH, 74 if st % 4 else 52)
        if last:
            s.hit(t0 + 14 * S16, CH_DRUM, OH, 80)
            for j in range(3):
                s.hit(t0 + (13 + j) * S16, CH_DRUM, SN, 70 + j * 12)
        for st in (0, 3, 6, 8, 11, 14):            # 8 分の裏を跳ねるベース
            s.note(t0 + st * S16, CH_BASS, ROOT[ci] + (12 if st == 11 else 0), 108 if st == 0 else 92, S16 * 1.6)
        if bar % 4 == 0:
            for j, n in enumerate(CHORD[ci]):
                s.note(t0 + j, CH_PAD, n, 66 + j * 4, 4 * BAR - 6)
            s.note(t0, CH_TEX, 60 + ci * 2, 70, 4 * BAR - 8)
        # LEAD の句：和音の音から、小節ごとに違う形（決まった種の乱数。最後の音は長く）
        shape = shapes[(bar + bar // 4) % 4]
        tones = TONES[ci]
        k = rnd.randrange(3)
        for j, st in enumerate(shape):
            k = max(0, min(4, k + rnd.choice((-2, -1, 1, 1, 2))))
            ln = (shape[j + 1] - st) if j + 1 < len(shape) else 16 - st
            s.note(t0 + st * S16, CH_LEAD, tones[k] + 12, 96 if j == 0 else 84, S16 * min(ln, 4) * 0.85)
    return s


SONGS = [drone, pulse, house, half, dnb, outro, duel]


# ---------------------------------------------------------------- 書く・測る

def write_table(songs, path):
    lines = ["# 演者の fc85（carts/perform）の曲の表。carts/perform/mix.py が書く（手で直さない）",
             "# song 名前 小節の数 ／ F8 の番号（曲の頭から） byte の 16 進 …"]
    for s in songs:
        lines.append(f"song {s.name} {s.bars}   # 目安 {s.bpm} BPM")
        for t, d in s.events():
            lines.append(f"{t:g} " + " ".join(f"{b:02X}" for b in d))
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def load(s, bpm):
    """目安の速さで、0.1 秒ごとの byte の数のいちばん多いところ（31,250 bps で 0.1 秒に 312 byte）"""
    us = 60e6 / bpm / PPQ
    win = {}
    for t, d in s.events():
        k = int(t * us // 100_000)
        win[k] = win.get(k, 0) + len(d)
    return max(win.values()) if win else 0


def to_seq(s, bpm, loops):
    """F8 の番号を目安の速さの µs に直した台本（loops 回繰り返す）"""
    q = Seq(running_status=True)
    us = 60e6 / bpm / PPQ
    for n in range(loops):
        for t, d in s.events():
            q.add((n * s.len + t) * us, d)
    return q


def render(songs, out_dir, loops):
    import build
    root = build.find_root()
    if not root:
        print("fc85 の根が見つからない（fc85-root）", file=sys.stderr)
        return 1
    sys.path.insert(0, os.path.join(root, "sdk", "tools"))
    from fc85emu import Emulator
    os.makedirs(out_dir, exist_ok=True)
    rom = os.path.join(HERE, "build", "rom.bin")
    if not os.path.exists(rom) and build.main(["-o", rom]) != 0:
        return 1
    for s in songs:
        q = to_seq(s, s.bpm, loops)
        with Emulator(root) as emu:
            emu.call("load", cart=rom)
            emu.call("run", frames=90)
            emu.call("audio", keep=False)

            def peek(label, n):
                return int(emu.call("peek", addr=label, len=n)["hex"], 16)

            lost0, drop0 = peek(0x100656, 2), peek("v_drop", 2)
            q.play(emu, tail_us=1_000_000)
            wav = os.path.join(out_dir, f"{s.name}.wav")
            au = emu.call("audio", path=wav, keep=False)
            lost, drop = peek(0x100656, 2) - lost0, peek("v_drop", 2) - drop0
        print(f"{s.name}：{wav}（{au['seconds']:.1f} 秒、山 {au['peak']}、RMS {[round(x) for x in au['rms']]}、"
              f"MIDI の取りこぼし {lost}、捨てた刻み {drop}）")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--out", default=os.path.join(HERE, "build", "mix.seq"))
    ap.add_argument("--render", default="", help="エミュレータで鳴らす曲（, で区切る。all で全部）")
    ap.add_argument("--loops", type=int, default=1)
    a = ap.parse_args(argv)
    songs = [f() for f in SONGS]
    write_table(songs, a.out)
    print(f"曲の表：{a.out}")
    for s in songs:
        n = len(s.ev)
        print(f"  {s.name:6} {s.bars:2} 小節（目安 {s.bpm} BPM）：事 {n}、0.1 秒の byte の最大 {load(s, s.bpm)}／312")
    if a.render:
        want = [x.strip() for x in a.render.split(",") if x.strip()]
        pick = songs if want == ["all"] else [s for s in songs if s.name in want]
        return render(pick, os.path.join(HERE, "build", "mix"), a.loops)
    return 0


if __name__ == "__main__":
    sys.exit(main())
