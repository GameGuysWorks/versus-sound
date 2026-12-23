#!/usr/bin/env python3
"""VERSUS（仮の題）の試験。`py -m unittest` で走る。

1. 組めて、見出しが正しい。
2. エミュレータの窓口（fc85-api）で動かす：起動して内の時計で進み、画面を描き続ける（1 秒に 45 回より多く）。
   MIDI のクロック（$FA と $F8）で拍が進み、曲の位置（$F2）に従う。呼ぶ小節でノートを MIDI OUT に送り、音が
   鳴る。受けた byte をそのまま OUT に流す（ソフトのスルー）。席を数える CC で席が決まり、値に 1 を足して流す。
3. 画面（README.md §06）：番の札が小節ごとに REC・STBY・MON・PLAY と替わり、止めると STOP。呼ぶ小節で呼びの
   格子が埋まり、返しの格子に的が立ち、返す小節で合った打が升を埋める（VRAM を読んで確かめる）。便りの窓に
   送った便りの行が出る（字は文字 ROM の形）。再生の線が小節の中を進む。ベンド点（DOC・映像のクロック、DOC の
   線、文字 ROM の線）を通したあとも回り続け、戻すと字の型と画面の字が文字 ROM と合う。
   見える音：鳴らした音で帯の柱と自分の席の計りと出口の計りが立ち、VRAM の柱と重ねた音と山の印が高さの値と
   合い、止めると全部が下りる。ベースの席の呼ぶ小節で、自分の節が帯の柱を 27 行のうち 20 行より上に立て、打の
   間も 8 行より上に残る。ラスタの色：割込みは 1 フレームに 48 回までで、画面に 16 色を大きく超える色が出て、
   同じ番号の柱と番の札の地が縦の階調になる。
   画の型（README.md §06「画の型」）：CC 109 で型 1〜6 に拍の頭で替わり、どの型も 1 秒に 45 回より多く描き、
   割込みは 1 フレームに 60 回まで。席ごとの CC（114＋席）は自分の席の CC だけを聞く。0 で卓の画面に戻ると、
   字が描き直される。型を見せたままベンド点を通しても描き続け、裏の頁に描き直して替える。
6. 曲（SNN）の便りを自分で鳴らす（DR-042）：1〜4・10〜14 チャンネルの便りを、席の受け持ちの部だけが決まった声で
   鳴らす。便りはどの台もそのまま流す。受け持ちは CC 96〜99 で替わり、席が替わると音源の控えも作り直す。掛け合いの音は
   曲の使わない声で鳴る。便りの窓には鳴らしたノートだけが出る。
5. 決闘との行き来（DR-036）：CC 118 で同じカートリッジの中の決闘へ移り、2 台で掛け合い、戻って対戦を続ける。
4. 2 台の仮想機を鎖につなぐ（ホスト → 1 台目の IN、1 台目の OUT → 2 台目の IN）：席が 0 と 1 に決まり、同じ
   小節を数え、2 台目が 1 台目の呼ぶ型を聞いて（呼びの格子が RX で埋まり、便りの窓に RX の行が出て、見える音の
   席 0 の計りと、席 0 の色の重ねた音が立つ）、返す小節で自分の席のノートを送る。1 台目の見える音に 2 台目の
   計りも重ねた音も立たない（鎖の上の席には届かない）。遊んでいる間も 1 秒に 38 回より多く描く。
   輪に閉じる（2 台目の OUT のチャンネルの便りをホストの役で 1 台目に戻す）と、1 台目も 2 台目の便りを聞き、
   2 台目は一周して戻った自分の便りを捨てる（回り続けない）。
窓口のプログラムか Boot ROM がなければ 2〜4 は飛ばす（emulator/ で `cargo build --release -p fc85-api`、
`py firmware/boot/build.py`、`py firmware/charrom/build.py`）。

骨組みは fc85 の sdk/template/test_rom.py（MIT）。
"""

import os
import struct
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import build  # noqa: E402

ROOT = build.find_root()
if ROOT:
    sys.path.insert(0, os.path.join(ROOT, "sdk", "tools"))

CLOCK_US = 20833                # 120 BPM のクロック（24 回で 1 拍）
FRAME_US = 16683                # 1 フレーム（約 59.94 Hz）

# 画面（vs.h と同じ値）
MW = 64
VRAM_HUD, VRAM_BASE, VRAM_MON = 0, 1024, 10368
VRAM_FONT, VRAM_FONTD = 27392, 28928
GRIDA_Y, GRIDB_Y, GRID_X, ROW_H = 40, 82, 44, 8
VIS_Y = 114
VIS_BASE, MTR_BASE = VIS_Y + 29, VIS_Y + 20       # 帯の柱と席の計りの下の行
VIS_N = 21                                        # 柱：帯 16、席の計り 4、出口 1
VIS_X = [44 + 12 * b for b in range(16)] + [2 + 10 * k for k in range(4)] + [241]
VIS_YB = [VIS_BASE] * 16 + [MTR_BASE] * 4 + [VIS_BASE]
M_CUE, M_REC, M_MON, M_PLAY, M_STBY, M_STOP = range(6)
C_CELL, C_ON, C_DIM, C_WARN, C_ERR, C_TGT, C_TEXT = 2, 3, 4, 5, 6, 7, 15
C_VBAR, C_VPEAK, C_M0 = 2, 3, 8                   # 見える音の段の色の番号（ラスタで段ごとに色が替わる）
C_GHOST = [5, 6, 7, 12]                           # 聞いたほかの席 0〜3 の音を重ねる色の番号
VIS_COL = [C_VBAR] * 16 + [C_M0 + k for k in range(4)] + [C_VBAR]
VIS_ROWS = 27                                     # 帯の柱の高さ（行。gen_data.py）
R_CALL = 1                                        # 役（main.c）：呼ぶ
CC_VIEW, CC_VIEW0, VIEW_COUNT = 109, 114, 18      # 画の型（vs.h）
CC_VOL0 = 25                                      # 席ごとの音の大きさ（25〜28）
VIEW_3D = (10, 11, 12, 13, 14, 15, 16, 17)                # 3D の型と章の場面（2 つの頁を交互に描く）
VIEW_RALLY, VIEW_DIVE, VIEW_DRIVE, VIEW_CLASH, VIEW_RANGE, VIEW_TAPE = 12, 13, 14, 15, 16, 17    # 章の場面（scenes.c、sc_*.c）
VIEW_WIRE, VIEW_ECHO, VIEW_ZOOM = 7, 8, 9
SEAT_CH0 = 4                                      # 席 0 のチャンネル（0 から数えて。席 0〜3 は 5〜8 チャンネル）
BOOT = 110                                        # 起動して画面を描き始めるまでより長いフレームの数（約 74）
CC_PARTS0 = 96                                    # 席ごとの、曲の受け持ちの部（96〜99）
P_BASS, P_LEAD, P_PAD, P_TEX, P_DRUM = 1, 2, 4, 8, 16
J_GOOD, J_LATE, J_MISS, J_EXTRA = 1, 2, 3, 4


def have_emulator():
    from fc85emu import find_api
    return bool(ROOT and find_api(ROOT)
                and os.path.isfile(os.path.join(ROOT, "firmware", "boot", "build", "boot.bin")))


def build_rom(tmp):
    """組んで道を返す。環境変数 CART_ROM があれば、その組んだ ROM を使う（tools/check.py が組に分けて並べるとき）"""
    if os.environ.get("CART_ROM"):
        return os.environ["CART_ROM"]
    path = os.path.join(tmp, "rom.bin")
    if build.main(["-o", path]) != 0:
        raise AssertionError("組めない")
    return path


class TestRom(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = build_rom(cls.tmp.name)
        with open(cls.bin, "rb") as f:
            cls.image = f.read()

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_header(self):
        magic, version, _reserved, entry, size = struct.unpack(">4sHHLL", self.image[:16])
        self.assertEqual(magic, b"CART")
        self.assertEqual(version, 1)
        self.assertEqual(size, len(self.image))
        self.assertEqual(entry % 2, 0)
        self.assertTrue(0x400000 + 0x20 <= entry < 0x400000 + size)
        self.assertEqual(self.image[16:32], b"VERSUS          ")


needs_emulator = unittest.skipUnless(have_emulator(), "fc85-api か Boot ROM がない")


class Machine:
    """仮想機 1 台と、ラベルで読む道具"""

    def __init__(self, cart):
        from fc85emu import Emulator
        self.emu = Emulator(ROOT)
        self.emu.__enter__()
        self.emu.call("load", cart=cart)

    def close(self):
        self.emu.__exit__(None, None, None)

    def call(self, *a, **k):
        return self.emu.call(*a, **k)

    def u(self, label, n=1, signed=False):
        v = int(self.call("peek", addr=label, len=n)["hex"], 16)
        if signed and v >= 1 << (8 * n - 1):
            v -= 1 << (8 * n)
        return v

    def midi(self, data, delay=0):
        """MIDI IN に置き、送り終えた OUT を返す（[(us, byte)]）"""
        r = self.call("midi", **{"in": list(data), "delay_us": int(delay)})
        return [(o["us"], o["byte"]) for o in r["out"]], r["now_us"]

    def take_out(self):
        return self.midi([])[0]

    def run(self, frames, tc=None, **k):
        r = self.call("run", frames=frames, stop_on_bus_error=True, **k)
        if tc:
            tc.assertEqual(r["stop"], "frames")
            tc.assertEqual(r["bus_errors"], 0)
            tc.assertEqual(r["doc_rule_warnings"], 0)
            tc.assertEqual(r["acrtc_rule_warnings"], 0)
        return r

    def clocks(self, n, start=True):
        """$FA（start）と n 個のクロックを 120 BPM の間で置く"""
        if start:
            self.midi([0xFA])
        for k in range(n):
            self.midi([0xF8], delay=400 + k * CLOCK_US)

    _ck = None                          # 次に置くクロックの時刻（play）

    def play(self, frames, tc=None):
        """120 BPM のクロックを 2 フレーム先まで置き続けながら frames 進める（初めに $FA。長く流すとき）"""
        for _ in range(frames):
            now = self.midi([])[1]
            if self._ck is None:
                self.midi([0xFA])
                self._ck = now + 400
            elif self._ck < now:                    # クロックを置かずに進めた（崩しの試験）：今から置き直す
                self._ck = now + 400
            while self._ck < now + 2 * FRAME_US:
                self.midi([0xF8], delay=self._ck - now)
                self._ck += CLOCK_US
            self.run(1, tc)

    def text(self, label, n):
        return bytes.fromhex(self.call("peek", addr=label, len=n)["hex"]).decode("ascii")

    def vram(self, addr, n):
        """語番地 addr から n 語"""
        h = self.call("peek", space="vram", addr=addr * 2, len=n * 2)["hex"]
        return [int(h[i:i + 4], 16) for i in range(0, len(h), 4)]

    def pixels(self, addr, n):
        """語番地 addr から n 語の画素の番号（左の画素が下位ニブル）"""
        return [(w >> (4 * k)) & 15 for w in self.vram(addr, n) for k in range(4)]

    def cell(self, grid, step, row, line=1):
        """格子（0 呼び、1 返し）の升（6 行）の line 行目（0 から）の 20 画素"""
        y = (GRIDB_Y if grid else GRIDA_Y) + ROW_H * row + 1 + line
        return self.pixels(VRAM_BASE + y * MW + (GRID_X + 24 * step) // 4, 5)

    def px(self, x, y):
        """基本画面の (x, y) の画素の番号"""
        return self.pixels(VRAM_BASE + y * MW + x // 4, 1)[x % 4]

    def settle(self, tc):
        """描いている列を流し終えるまで進める（VRAM が v_vis などと合う）"""
        for _ in range(10):
            if self.u("s_state") == 0 and self.u("s_dma") == 0:
                return
            self.run(1, tc)
        tc.fail("描き終わらない")

    def vis(self):
        """見える音の列（gfx.c の struct vcol、6 byte ずつ）：(柱, 山の印, 重ねた音の上の端, その席)"""
        raw = bytes.fromhex(self.call("peek", addr="v_vis", len=VIS_N * 6)["hex"])
        return [tuple(raw[6 * i:6 * i + 4]) for i in range(VIS_N)]

    def bars(self):
        v = self.vis()
        return [c[0] for c in v], [c[1] for c in v]

    def screen_rgb(self):
        """表示の範囲（256×192）の画素の (R, G, B) の行の列（PNG を開く）"""
        import base64
        import zlib
        png = base64.b64decode(self.call("screenshot", area="active", scale=1)["png_base64"])
        pos, idat, w = 8, b"", 0
        while pos < len(png):
            n, kind = struct.unpack(">I4s", png[pos:pos + 8])
            body = png[pos + 8:pos + 8 + n]
            if kind == b"IHDR":
                w, h, depth, ctype = struct.unpack(">IIBB", body[:10])
                bpp = {2: 3, 6: 4}[ctype]
            elif kind == b"IDAT":
                idat += body
            pos += 12 + n
        raw = zlib.decompress(idat)
        stride, prev, rows = w * bpp, bytearray(w * bpp), []
        for y in range(h):
            f, line = raw[y * (stride + 1)], bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
            for i in range(stride):
                a = line[i - bpp] if i >= bpp else 0
                b, c = prev[i], (prev[i - bpp] if i >= bpp else 0)
                if f == 1:
                    line[i] = (line[i] + a) & 255
                elif f == 2:
                    line[i] = (line[i] + b) & 255
                elif f == 3:
                    line[i] = (line[i] + (a + b) // 2) & 255
                elif f == 4:
                    p = a + b - c
                    pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                    line[i] = (line[i] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
            rows.append([tuple(line[x * bpp:x * bpp + 3]) for x in range(w)])
            prev = line
        return rows

    def glyphs_ok(self, base, x, y, s, ink, bg=0):
        """語番地 base の (x, y) から字の列 s が文字 ROM の形と色 ink（地は bg）で描かれている"""
        rom = bytes.fromhex(self.call("peek", space="char_rom", addr=0, len=128 * 8)["hex"])
        for r in range(8):
            px = self.pixels(base + (y + r) * MW + x // 4, 2 * len(s))
            for i, ch in enumerate(s):
                g = rom[8 * ord(ch) + r]
                want = [ink if g & (0x80 >> k) else bg for k in range(8)]
                if px[8 * i:8 * i + 8] != want:
                    return False
        return True

    def font_ok(self, offset=0):
        """VRAM の字の型（明るい字・暗い字）が文字 ROM の形と合う（offset は文字 ROM の線を 1 にした番地の足し）"""
        rom = bytes.fromhex(self.call("peek", space="char_rom", addr=offset, len=128 * 8)["hex"])
        for base, ink in ((VRAM_FONT, C_TEXT), (VRAM_FONTD, C_DIM)):
            for band in range(3):
                for r in range(8):
                    px = self.pixels(base + (band * 8 + r) * MW, MW)
                    for i in range(32):
                        g = rom[8 * (32 + band * 32 + i) + r]
                        if px[8 * i:8 * i + 8] != [ink if g & (0x80 >> k) else 0 for k in range(8)]:
                            return False
        return True

    def mon_lines(self):
        """便りの窓の輪の 8 行（RAM の字）"""
        t = self.text("v_mon_txt", 8 * 32)
        return [t[32 * i:32 * i + 32].rstrip() for i in range(8)]


def note_ons(out, status=None):
    """OUT の byte の列からノートオン（ステータス, ノート）を拾う（ランニングステータスも開く）"""
    res, rs, data = [], 0, []
    for _us, b in out:
        if b >= 0xF8:
            continue
        if b & 0x80:
            rs, data = (b if b < 0xF0 else 0), []
            continue
        if not rs:
            continue
        data.append(b)
        need = 1 if (rs & 0xF0) in (0xC0, 0xD0) else 2
        if len(data) == need:
            if (rs & 0xF0) == 0x90 and data[1] > 0 and (status is None or rs == status):
                res.append((rs, data[0]))
            data = []
    return res


@needs_emulator
class TestPlay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = build_rom(cls.tmp.name)
        cls.m = Machine(cls.bin)
        cls.boot = cls.m.run(120)
        cls.m.call("save_state", slot="boot")

    @classmethod
    def tearDownClass(cls):
        cls.m.close()
        cls.tmp.cleanup()

    def setUp(self):
        self.m.call("load_state", slot="boot")
        self.m.take_out()
        self.m.call("audio", keep=False)

    def test_boot_runs_on_its_own_clock(self):
        r = self.boot
        self.assertEqual(r["stop"], "frames")
        self.assertEqual(r["bus_errors"], 0)
        self.assertEqual(r["doc_rule_warnings"], 0)
        self.assertEqual(r["acrtc_rule_warnings"], 0)
        m = self.m
        t0, d0 = m.u("v_ticks", 4), m.u("v_draws", 2)
        m.run(120, self)
        ticks, draws = m.u("v_ticks", 4) - t0, m.u("v_draws", 2) - d0
        self.assertTrue(92 <= ticks <= 100, ticks)        # 120 BPM：2 秒で 96 クロック
        self.assertGreaterEqual(draws, 90)                # 画面を描き続ける（45 回／秒より多く）
        self.assertEqual(m.u("v_dma_err", 2), 0)
        self.assertEqual(m.u("v_vram_lost", 2), 0)
        self.assertEqual(m.u("v_ext"), 0)
        self.assertTrue(m.font_ok(), "字の型が文字 ROM と合わない")
        self.assertTrue(m.glyphs_ok(VRAM_HUD, 64, 4, "BAR", C_DIM))      # 上の帯の字
        self.assertTrue(m.glyphs_ok(VRAM_HUD, 4, 4, "U1", C_TEXT, C_ON))    # 席の札（席の色の地）

    def test_midi_clock_counts_beats(self):
        m = self.m
        m.midi([0xFA])
        for k in range(24):
            m.midi([0xF8], delay=400 + k * CLOCK_US)
        m.run(40, self)
        self.assertEqual(m.u("v_ext"), 1)
        self.assertEqual(m.u("v_bar", 2, signed=True), 0)
        self.assertEqual(m.u("v_clk"), 23)
        m.midi([0xF8])
        m.run(3, self)
        self.assertEqual(m.u("v_clk"), 24)                # 2 拍目の頭

    def test_song_position(self):
        m = self.m
        m.midi([0xF2, 16, 0, 0xFB, 0xF8])                 # 16 分 16 個＝1 小節の頭から続ける
        m.run(4, self)
        self.assertEqual(m.u("v_bar", 2, signed=True), 1)
        self.assertEqual(m.u("v_clk"), 0)

    def test_join_waits_for_position(self):
        # 輪の途中から入った本体：クロックだけが来て、曲の位置（$FA・$F2）を聞くまでは前置きの小節（CUE）を繰り返し、
        # ノートを送らない。$F2 を聞いたらその位置から数える
        m = Machine(self.bin)
        try:
            m.run(BOOT, self)
            m.take_out()
            n = 3 * 96
            for k in range(n):
                m.midi([0xF8], delay=400 + k * CLOCK_US)
            m.run((n * CLOCK_US) // FRAME_US + 20, self)
            self.assertEqual(m.u("v_ext"), 1)
            self.assertEqual(m.u("v_bar", 2, signed=True), -1)
            self.assertEqual(m.u("v_mode"), M_CUE)
            self.assertEqual(note_ons(m.take_out()), [], "位置を聞く前にノートを送った")
            m.midi([0xF2, 16, 0, 0xF8])                     # 16 分 16 個＝1 小節の頭
            m.run(4, self)
            self.assertEqual(m.u("v_bar", 2, signed=True), 1)
            self.assertEqual(m.u("v_clk"), 0)
        finally:
            m.close()

    def test_stop_and_fallback(self):
        m = self.m
        m.midi([0xFA, 0xF8, 0xFC])
        m.run(10, self)
        self.assertEqual(m.u("v_play"), 0)
        self.assertEqual(m.u("v_mode"), M_STOP)          # 番の札は STOP
        t0 = m.u("v_ticks", 4)
        m.run(150, self)                                  # 止めたら内の時計に替えない
        self.assertEqual(m.u("v_ticks", 4), t0)
        m.midi([0xFB, 0xF8])
        m.run(150, self)                                  # 続けて、クロックが 2 秒より途絶えたら内の時計
        self.assertEqual(m.u("v_play"), 1)
        self.assertEqual(m.u("v_ext"), 0)
        self.assertGreater(m.u("v_ticks", 4), t0 + 5)

    def test_call_bar_sends_notes_and_sounds(self):
        m = self.m
        m.midi([0xFA])
        for k in range(96):                               # 1 小節（席 0 が呼ぶ）
            m.midi([0xF8], delay=400 + k * CLOCK_US)
        m.run(125, self)
        self.assertEqual(m.u("v_role"), 1)                # R_CALL のまま小節の終わり
        out = m.take_out()
        notes = note_ons(out, 0x90 + SEAT_CH0)
        self.assertEqual([n for _s, n in notes], [60, 61])     # 型 0：枠 0 に種類 1、枠 4 に種類 2
        self.assertTrue(any(b == 0x80 + SEAT_CH0 for _u, b in out), "ノートオフがない")
        self.assertEqual(sum(1 for _u, b in out if b == 0xF8), 96, "クロックが流れていない")
        a = m.call("audio")
        self.assertGreater(max(a["peak"]), 0.1)           # 太鼓（席 0）が鳴る

    def test_soft_thru_passes_bytes(self):
        m = self.m
        m.midi([0xBF, 106, 0])                            # 内の時計を止める（自分の便りを出さない）
        m.run(4, self)
        m.take_out()
        data = [0xB3, 7, 100, 0xF8, 0x93, 40, 50, 41, 51, 0xF0, 0x7D, 1, 2, 0xF7, 0xC2, 5, 0xE1, 0, 64]
        m.midi(data)
        m.run(6, self)
        out = [b for _u, b in m.take_out()]
        self.assertEqual(out, data)
        self.assertEqual(m.u("v_thru_lost", 2), 0)
        self.assertEqual(m.u("v_rx_lost", 2), 0)

    def test_seat_enumeration(self):
        m = self.m
        m.midi([0xBF, 106, 0, 0xBF, 102, 2, 0xBF, 103, 3])
        m.run(8, self)                                    # 席が替わると、音の波形を置き直す（約 40 ms）
        self.assertEqual(m.u("v_seat"), 2)
        self.assertEqual(m.u("v_units"), 3)
        out = [b for _u, b in m.take_out()]
        self.assertEqual(out, [0xBF, 106, 0, 0xBF, 102, 3, 0xBF, 103, 3])   # 次の本体は席 3

    # ---- 画面（README.md §06）

    def test_turn_indicator(self):
        m = self.m
        want = {0: M_REC, 1: M_STBY, 2: M_MON, 3: M_PLAY}  # 2 台の組の席 0
        for bar, mode in want.items():
            m.midi([0xF2, (bar * 16) & 0x7F, (bar * 16) >> 7, 0xFB])   # 小節 bar の頭から
            m.clocks(48, start=False)
            m.run(65, self)
            self.assertEqual(m.u("v_bar", 2, signed=True), bar)
            self.assertEqual(m.u("v_mode"), mode, f"小節 {bar}")
            px = m.pixels(VRAM_BASE + 14 * MW, 26)        # 札の中ほどの行
            self.assertIn(13, px)                         # 地（C_BLOCK）
            self.assertIn(14, px)                         # 3 倍の字（C_INK）

    def test_call_bar_fills_the_grids(self):
        m = self.m
        m.clocks(97)                                      # 呼ぶ小節と、次の小節の頭
        m.run(125, self)
        self.assertEqual(m.u("v_bar", 2, signed=True), 1)
        # 型 0：枠 0 に種類 1、枠 4 に種類 2。呼びの格子の升が埋まる
        self.assertEqual(set(m.cell(0, 0, 0)), {C_ON})
        self.assertEqual(set(m.cell(0, 4, 1)), {C_ON})
        self.assertEqual(set(m.cell(0, 1, 0)), {C_CELL})
        self.assertEqual(set(m.cell(0, 0, 1)), {C_CELL})
        # 返す小節：返しの格子に的の縁が立つ
        for step, row in ((0, 0), (4, 1)):
            t = m.cell(1, step, row, line=3)              # 縁は 2 重の枠
            self.assertEqual(t[:2] + t[-2:], [C_TGT] * 4)
            self.assertEqual(set(t[2:-2]), {C_CELL})
            self.assertEqual(set(m.cell(1, step, row, line=0)), {C_TGT})
        self.assertEqual(set(m.cell(1, 1, 0)), {C_CELL})

    def test_answer_bar_fills_the_echo_grid(self):
        m = self.m
        m.midi([0xF2, 48, 0, 0xFB])                       # 小節 3 の頭から（席 0 が返す）
        m.clocks(96, start=False)
        m.run(125, self)
        self.assertEqual((m.u("v_bar", 2, signed=True), m.u("v_clk")), (3, 95))
        self.assertEqual(m.u("v_mode"), M_PLAY)
        exp = bytes.fromhex(m.call("peek", addr="v_exp", len=8)["hex"])
        judge = bytes.fromhex(m.call("peek", addr="v_judge", len=8)["hex"])
        self.assertIn(J_GOOD, judge)
        for s in range(8):
            j, e = judge[s], exp[s]
            if j == J_GOOD:
                self.assertEqual(set(m.cell(1, s, e - 1)), {C_ON}, s)          # 合った：升を埋める
            elif j == J_LATE:
                self.assertEqual(set(m.cell(1, s, e - 1)[8:]), {C_WARN}, s)    # 遅れ：右に寄せて
            elif j == J_MISS:
                self.assertEqual(m.cell(1, s, e - 1)[0], C_ERR, s)              # 外した：的の縁が赤く
            elif j == J_EXTRA:
                self.assertTrue(any(C_ERR in m.cell(1, s, r) for r in range(4)), s)
        self.assertGreater(m.u("v_score", 2), 0)

    def test_monitor_shows_messages(self):
        m = self.m
        m.clocks(96)
        m.run(125, self)
        lines = m.mon_lines()
        hits = [i for i, t in enumerate(lines) if t.startswith("TX 94 3C 78  U1 NOTE BD")]
        self.assertTrue(hits, lines)
        self.assertIn("RX FA" + " " * 8 + "START", lines)
        row = VRAM_MON + hits[-1] * 10 * MW                # 輪のその行（字は文字 ROM の形）
        self.assertTrue(m.glyphs_ok(row, 0, 0, "TX", C_DIM))
        self.assertTrue(m.glyphs_ok(row, 24, 0, "94 3C 78", C_TEXT))
        self.assertTrue(m.glyphs_ok(row, 104, 0, "U1 NOTE BD", C_TEXT))
        # 窓はハードのスクロールで新しい行に追いつく（輪の頭の行＝（行の数−3）×10）
        n = m.u("s_mon_n", 2)
        top = int(m.call("peek", addr="g_look", len=36)["hex"][52:56], 16)
        self.assertEqual(top, ((n - 3) * 10) % 80)

    def test_cursor_follows_the_bar(self):
        m = self.m
        m.clocks(12)
        m.run(15, self)
        x0 = m.u("v_cursor_x", 2)
        self.assertTrue(60 <= x0 <= 70, x0)               # 12 クロック目：44＋11×2＋α
        m.clocks(24, start=False)
        m.run(30, self)
        x1 = m.u("v_cursor_x", 2)
        self.assertEqual(x1 - x0, 48)                     # 1 拍（24 クロック）で 48 画素

    # ---- 見える音とラスタの色（README.md §06）

    def check_bars(self, v):
        """柱 i が v[i]＝(高さ, 山の印, 重ねた音の上の端, その席) のとおりに VRAM に描かれている"""
        m = self.m
        for i, (h, p, g, k) in enumerate(v):
            x, yb = VIS_X[i] + 1, VIS_YB[i]
            top = max(h, g)
            if h:
                self.assertEqual(m.px(x, yb), VIS_COL[i], i)                  # 柱の下の行
                self.assertEqual(m.px(x, yb - h + 1), VIS_COL[i], i)          # 柱の上の行
            if g:
                self.assertLess(i, 16, i)                                       # 重ねた音は帯の柱だけ
                self.assertGreater(g, h, i)
                self.assertEqual(m.px(x, yb - h), C_GHOST[k & 3], i)          # 重ねた音の下と上の行
                self.assertEqual(m.px(x, yb - g + 1), C_GHOST[k & 3], i)
            if not top:
                self.assertEqual(m.px(x, yb), 0, i)
            self.assertEqual(m.px(x, yb - top), 0, i)                          # 列の上は地
            if p:
                self.assertGreaterEqual(p, top, i)
                self.assertEqual(m.px(x, yb - p - 1), C_VPEAK, i)              # 山の印（2 行）
                self.assertEqual(m.px(x, yb - p - 2), C_VPEAK, i)
                self.assertEqual(m.px(x, yb - p - 3), 0, i)

    def test_visualizer_follows_own_sound(self):
        m = self.m
        m.clocks(52)                                      # 呼ぶ小節の半ば（枠 4 のスネアの直後）
        m.run(64, self)
        m.settle(self)
        v = m.vis()
        h = [c[0] for c in v]
        self.assertGreater(max(h[:16]), 3, h)             # 自分の音の帯が立つ
        self.assertGreater(h[16], 0, h)                   # 自分の席（席 0）の計り
        self.assertGreater(h[20], 0, h)                   # 出口の計り
        self.assertEqual(h[17:20], [0, 0, 0], h)          # 1 台だけ：ほかの席は聞こえない
        self.assertEqual([c[2] for c in v], [0] * VIS_N)  # 重ねた音もない
        self.check_bars(v)

    def test_bass_phrase_fills_the_bars(self):
        """2 台の席 1（ベース）の呼ぶ小節（小節 2）：自分の節で帯の柱が高く立ち、打の間も空にならない"""
        m = self.m
        m.midi([0xBF, 103, 2, 0xBF, 107, 1])              # 内の時計のまま、台数 2・席 1
        m.run(6, self)
        for _ in range(400):
            if m.u("v_bar", 2, signed=True) >= 2:
                break
            m.run(3, self)
        self.assertEqual((m.u("v_seat"), m.u("v_role")), (1, R_CALL))
        tops = []
        while m.u("v_bar", 2, signed=True) == 2:
            tops.append(max(m.bars()[0][:16]))
            m.run(3, self)
        self.assertGreater(len(tops), 30)
        self.assertGreaterEqual(max(tops), 20, tops)                         # 27 行のうち 20 行より上
        self.assertGreaterEqual(sum(t >= 8 for t in tops), 0.8 * len(tops), tops)  # 打の間も 8 行より上に残る
        m.settle(self)
        self.check_bars(m.vis())

    def test_visualizer_falls_back_when_quiet(self):
        m = self.m
        m.clocks(52)
        m.run(64, self)
        self.assertGreater(max(m.bars()[0]), 0)
        m.midi([0xFC])                                    # 止める：音が消え、柱と山の印が下りる
        m.run(150, self)
        m.settle(self)
        v = m.vis()
        self.assertEqual(v, [(0, 0, 0, v[i][3]) for i in range(VIS_N)])
        self.check_bars(v)

    def test_raster_gradients(self):
        m = self.m
        m.clocks(52)
        m.run(64, self)
        m.settle(self)
        self.assertLessEqual(m.u("v_raster_irqs", 2), 48)          # 割込みは 1 フレームに 48 回まで
        rgb = m.screen_rgb()
        self.assertGreater(len({c for row in rgb for c in row}), 32)    # 16 色を大きく超える
        h, _p = m.bars()
        i = max(range(16), key=lambda k: h[k])                      # いちばん高い帯の柱：同じ番号で縦の階調
        x, yb = VIS_X[i] + 1, VIS_YB[i]
        col = {rgb[16 + y][x] for y in range(yb - h[i] + 1, yb + 1)}
        self.assertGreaterEqual(len(col), min(4, h[i] // 3), (h[i], col))
        self.assertEqual((m.px(2, 4), m.px(2, 26)), (13, 13))       # 番の札の地（同じ番号）の上と下
        self.assertNotEqual(rgb[16 + 4][2], rgb[16 + 26][2])        # 艶：上と下で明るさが違う

    def switch_view(self, v, limit=60):
        """CC 109 で型 v を頼み、替わるまで進める（拍の頭で替わる）"""
        m = self.m
        m.midi([0xBF, CC_VIEW, v])
        for _ in range(limit):
            m.play(1, self)
            if m.u("v_view") == v:
                return
        self.fail(f"型 {v} に替わらない")

    def test_views(self):
        m = self.m
        m.play(60, self)                                            # 外のクロックで鳴らしながら
        for v in range(1, VIEW_COUNT):
            self.switch_view(v)
            self.assertEqual(m.u("v_view_want"), v)
            f0, irq = m.u("v_view_frames", 2), 0
            for _ in range(12):
                m.play(5, self)
                irq = max(irq, m.u("v_raster_irqs", 2))
            # 1 秒に 45 回より多く描く（3D の型は 1 枚を何フレームかに分けて描くので、5 枚より多く）
            self.assertGreater((m.u("v_view_frames", 2) - f0) & 0xFFFF, 5 if v in VIEW_3D else 45, v)
            self.assertLessEqual(irq, 60, v)                        # 割込みは 1 フレームに 60 回まで
            rgb = m.screen_rgb()
            self.assertGreater(len({c for row in rgb for c in row}), 6, v)
        # 席ごとの CC（114＋席）：自分の席（0）だけが替わる
        m.midi([0xBF, CC_VIEW0 + 1, 2])
        m.play(40, self)
        self.assertEqual(m.u("v_view"), VIEW_COUNT - 1)
        m.midi([0xBF, CC_VIEW0, 2])
        for _ in range(60):
            m.play(1, self)
            if m.u("v_view") == 2:
                break
        self.assertEqual(m.u("v_view"), 2)
        # 卓の画面に戻す：表示のレジスタと画面を描き直す
        self.switch_view(0)
        m.play(90, self)
        m.settle(self)
        self.assertTrue(m.glyphs_ok(VRAM_HUD, 64, 4, "BAR", C_DIM), "卓の画面の字が戻らない")
        self.assertTrue(m.glyphs_ok(VRAM_BASE, 108, 3, "SCORE", C_DIM), "卓の画面の字が戻らない")

    @staticmethod
    def thin(rgb, y0=20, y1=150):
        """1 画素の幅の線や字の数（基本画面を拡大していれば 0）"""
        n = 0
        for y in range(y0, y1):
            r = rgb[y]
            n += sum(1 for x in range(1, len(r) - 1) if r[x] != r[x - 1] and r[x] != r[x + 1])
        return n

    def test_fx_views(self):
        """線の型の DSP（起動の突合せ、毎フレーム DSP で回す）、残の型の Temporal RAM（記録し続け、崩しても止まら
        ない）、拡の型の拡大（卓の画面に戻ると拡大を解く）"""
        m = self.m
        self.assertEqual(m.u("v_dsp_ok"), 1)
        self.assertEqual(m.u("v_dsp_checks", 2), 0)                 # 突合せは線の型を見せてから
        m.play(60, self)
        self.switch_view(VIEW_WIRE)
        r0, e0 = m.u("v_dsp_runs", 2), m.u("v_dsp_err", 2)
        m.play(60, self)
        self.assertEqual(m.u("v_dsp_checks", 2), 1)
        self.assertEqual(m.u("v_dsp_xerr", 2), 0)                   # DSP と 68000 の答えが同じ
        self.assertGreater((m.u("v_dsp_runs", 2) - r0) & 0xFFFF, 50)
        self.assertEqual(m.u("v_dsp_err", 2), e0)
        self.assertEqual(m.u("v_dsp_on"), 1)
        self.switch_view(0)                                         # 卓の画面に戻ると DSP を止める（重さ）
        m.play(30, self)
        self.assertEqual(m.u("v_dsp_on"), 0)
        self.switch_view(VIEW_WIRE)
        m.play(30, self)
        self.assertEqual(m.u("v_dsp_on"), 1)
        self.switch_view(VIEW_ECHO)
        n0 = m.u("v_echo_recs", 2)
        m.play(120, self)
        self.assertGreater((m.u("v_echo_recs", 2) - n0) & 0xFFFF, 90)   # ほぼ毎フレーム記録する
        self.assertEqual(m.u("v_fx_err", 2), 0)
        self.assertEqual(self.thin(m.screen_rgb()), 0)              # 2 倍に拡大している
        try:
            for cmd, frames in (("mode bend", 1), ("clock video 0", 30), ("clock video off", 10)):
                m.call("bend", cmd=cmd)
                r = m.call("run", frames=frames)
                self.assertEqual(r["stop"], "frames", cmd)
                self.assertEqual(r["bus_errors"], 0, cmd)
        finally:
            m.call("bend", cmd="mode normal")
        n1 = m.u("v_echo_recs", 2)
        m.play(120, self)
        self.assertGreater((m.u("v_echo_recs", 2) - n1) & 0xFFFF, 60)   # 崩した後も記録し続ける
        self.switch_view(VIEW_ZOOM)
        m.play(30, self)
        self.assertEqual(self.thin(m.screen_rgb()), 0)              # 4 倍
        self.switch_view(0)
        m.play(90, self)
        m.settle(self)
        self.assertGreater(self.thin(m.screen_rgb()), 20)           # 卓の画面は拡大しない（細い字と罫）

    def test_view_survives_bends(self):
        m = self.m
        m.play(60, self)
        self.switch_view(5)
        m.play(30, self)
        flips0, f0 = m.u("v_view_flips", 2), m.u("v_view_frames", 2)
        try:
            for cmd, frames in (("mode bend", 1), ("clock video 0", 30), ("clock video off", 10),
                                ("char A1=A2,A2=A1,D6=0", 60), ("char normal", 10)):
                m.call("bend", cmd=cmd)
                r = m.call("run", frames=frames)
                self.assertEqual(r["stop"], "frames", cmd)
                self.assertEqual(r["bus_errors"], 0, cmd)
        finally:
            m.call("bend", cmd="mode normal")
        r = m.call("run", frames=300)
        self.assertEqual(r["bus_errors"], 0)
        self.assertEqual(m.u("v_view"), 5)
        self.assertGreater((m.u("v_view_frames", 2) - f0) & 0xFFFF, 200)       # 描き続ける
        self.assertGreater((m.u("v_view_flips", 2) - flips0) & 0xFFFF, 0)     # 裏の頁に描き直して替えた

    def test_bend_points_survive(self):
        m = self.m
        m.run(30, self)
        for cmd, frames in (("mode bend", 1), ("clock doc 4e6", 30), ("clock doc off", 10),
                            ("clock video 0", 30), ("clock video off", 10),
                            ("clock doc 10e3", 20), ("clock doc off", 10),
                            ("docbus A0=1", 20), ("docbus normal", 10),
                            ("char A1=A2,A2=A1,D6=0", 90)):
            m.call("bend", cmd=cmd)
            r = m.call("run", frames=frames)
            self.assertEqual(r["stop"], "frames", cmd)
            self.assertEqual(r["bus_errors"], 0, cmd)
        self.assertFalse(m.font_ok(), "文字 ROM の線を崩しても字の型が変わらない")
        m.call("bend", cmd="char normal")
        d0, t0 = m.u("v_draws", 2), m.u("v_ticks", 4)
        r = m.call("run", frames=300)
        self.assertEqual(r["bus_errors"], 0)
        try:
            self.assertGreater(m.u("v_draws", 2) - d0, 200)     # 描き続ける
            self.assertGreater(m.u("v_ticks", 4) - t0, 230)     # 拍も進む
            self.assertGreaterEqual(m.u("v_vram_lost", 2), 1)   # 崩れた VRAM を見つけた
            self.assertTrue(m.font_ok(), "字の型が戻らない")
            self.assertTrue(m.glyphs_ok(VRAM_HUD, 64, 4, "BAR", C_DIM), "上の帯の字が戻らない")
            self.assertTrue(m.glyphs_ok(VRAM_BASE, 108, 3, "SCORE", C_DIM), "点の見出しが戻らない")
        finally:
            m.call("bend", cmd="mode normal")

    def test_font_follows_char_bend(self):
        """文字 ROM の線を替えると、見張りが見つけて字の型をすぐ読み直し、戻すとすぐ戻る（拍の間の字化け。DR-027）"""
        m = self.m
        m.run(30, self)
        b0 = m.u("v_font_bends", 2)
        try:
            m.call("bend", cmd="mode bend")
            m.call("bend", cmd="char A10=1")             # ASCII が半角カナの枠（番地に 0x400 を足す）
            r = m.call("run", frames=30)
            self.assertEqual(r["bus_errors"], 0)
            self.assertTrue(m.font_ok(0x400), "文字 ROM の線 A10=1 の読みに字の型が替わらない（30 フレーム）")
            m.call("bend", cmd="char normal")
            m.call("run", frames=30)
            self.assertTrue(m.font_ok(), "戻しても字の型が戻らない（30 フレーム）")
            self.assertGreaterEqual((m.u("v_font_bends", 2) - b0) & 0xFFFF, 2)
        finally:
            m.call("bend", cmd="char normal")
            m.call("bend", cmd="mode normal")


def ring_return(state, data):
    """輪の戻り（ホストの役）：席のチャンネル（5〜8）の便りだけを、ステータス付きで返す（曲の便りは戻さない）"""
    out = []
    for b in data:
        if b >= 0xF8:
            continue
        if b & 0x80:
            state["buf"] = []
            state["status"] = b if b < 0xF0 else 0
            continue
        st = state.get("status", 0)
        if not st:
            continue
        need = 1 if (st & 0xF0) in (0xC0, 0xD0) else 2
        state["buf"].append(b)
        if len(state["buf"]) == need:
            if SEAT_CH0 <= (st & 0x0F) < SEAT_CH0 + 4:
                out += [st] + state["buf"]
            state["buf"] = []
    return out


@needs_emulator
class TestChain(unittest.TestCase):
    """ホスト → 1 台目 → 2 台目（→ 輪ならホストを通って 1 台目へ）。1 フレームずつ交互に進め、1 台目の OUT を時刻どおりに
    2 台目の IN に置く。輪のときは、2 台目の OUT からホストが外すものを外し、次のフレームの頭に 1 台目の IN に置く"""

    def play_pair(self, ring):
        with tempfile.TemporaryDirectory() as tmp:
            cart = build_rom(tmp)
            a, b = Machine(cart), Machine(cart)
            try:
                a.run(BOOT, self)
                b.run(BOOT, self)
                a.take_out()
                b.take_out()
                a.midi([0xBF, 102, 0, 0xFA])               # 席を数え、頭から
                clocks = 4 * 96 + 2                        # 4 小節（掛け合い 2 回）
                t0 = a.midi([])[1] + 2000
                next_k = 0
                out_a, out_b = [], []
                back = []                                  # 輪で 1 台目に戻す byte
                rs = {}
                seen = {}
                r = dict(rx_meter=0, up_meter=0, ghost_b=0, ghost_a=0)
                d0 = [m.u("v_draws", 2) for m in (a, b)]
                frames = (clocks * CLOCK_US) // FRAME_US + 30
                for _ in range(frames):
                    pos = (a.u("v_bar", 2, signed=True), a.u("v_clk"))
                    if pos < (1, 0):                       # 1 台目が呼ぶ小節：2 台目の席 0 の計りが RX で立つ
                        vb = b.vis()
                        r["rx_meter"] = max(r["rx_meter"], vb[16][0])
                        r["ghost_b"] = max([r["ghost_b"]] + [c[2] for c in vb[:16] if c[3] == 0])    # 席 0 の音を重ねる
                    va = a.vis()
                    r["up_meter"] = max(r["up_meter"], va[17][0])
                    r["ghost_a"] = max([r["ghost_a"]] + [c[2] for c in va[:16] if c[3] == 1])
                    if pos >= (0, 60) and "listen" not in seen:
                        # 2 台目は聞く小節：番の札は MON、呼びの格子が RX で埋まり、便りの窓に RX の行
                        seen["listen"] = (b.u("v_mode"), set(b.cell(0, 0, 0)), b.mon_lines())
                    if pos >= (1, 60) and "answer" not in seen:
                        seen["answer"] = b.u("v_mode")
                    if pos >= (2, 60) and "a_listen" not in seen:
                        # 2 台目が呼ぶ小節：輪なら 1 台目の呼びの格子が RX で埋まる
                        seen["a_listen"] = (a.u("v_mode"), set(a.cell(0, 0, 0)), a.mon_lines())
                    now = a.midi([])[1]
                    if back:
                        a.midi(back)
                        back = []
                    while next_k < clocks and t0 + next_k * CLOCK_US < now + FRAME_US:
                        a.midi([0xF8], delay=max(0, t0 + next_k * CLOCK_US - now))
                        next_k += 1
                    a.run(1, self)
                    oa = a.take_out()
                    out_a += oa
                    nb = b.midi([])[1]
                    for us, byte in oa:
                        b.midi([byte], delay=max(0, us - nb))
                    b.run(1, self)
                    ob = b.take_out()
                    out_b += ob
                    if ring:
                        back = ring_return(rs, [x for _u, x in ob])
                r["seen"] = seen
                r["seat"] = (a.u("v_seat"), b.u("v_seat"))
                r["bars"] = (a.u("v_bar", 2, signed=True), b.u("v_bar", 2, signed=True))
                r["rx_notes"] = (a.u("v_rx_notes", 2), b.u("v_rx_notes", 2))
                r["looped"] = (a.u("v_rx_looped", 2), b.u("v_rx_looped", 2))
                r["own_msgs"] = (a.u("v_own_msgs", 2), b.u("v_own_msgs", 2))
                r["out_a"], r["out_b"], r["clocks"] = out_a, out_b, clocks
                r["draws"] = [(m.u("v_draws", 2) - d) & 0xFFFF for m, d in zip((a, b), d0)]
                r["frames"] = frames
                r["lost"] = [(m.u("v_thru_lost", 2), m.u("v_own_lost", 2), m.u("v_rx_lost", 2)) for m in (a, b)]
                return r
            finally:
                a.close()
                b.close()

    def check_common(self, r):
        out_b = r["out_b"]
        self.assertEqual(r["seat"], (0, 1))
        self.assertEqual(r["bars"][0], r["bars"][1])
        self.assertGreater(r["rx_notes"][1], 0, "2 台目が 1 台目のノートを受けていない")
        self.assertGreater(len(note_ons(out_b, 0x90 + SEAT_CH0)), 0, "1 台目のノートが 2 台目を通っていない")
        self.assertGreater(len(note_ons(out_b, 0x91 + SEAT_CH0)), 0, "2 台目が返す小節でノートを送っていない")
        self.assertEqual(sum(1 for _u, x in out_b if x == 0xF8), r["clocks"], "クロックが鎖を通っていない")
        mode, cell, lines = r["seen"]["listen"]
        self.assertEqual(mode, M_MON)
        self.assertEqual(cell, {C_ON}, "呼びの格子が RX で埋まらない")
        self.assertTrue(any(t.startswith("RX 94 3C 78  U1 NOTE BD") for t in lines), lines)
        self.assertEqual(r["seen"]["answer"], M_PLAY)
        self.assertGreater(r["rx_meter"], 3, "2 台目の見える音に 1 台目の音が出ない")
        self.assertGreater(r["ghost_b"], 3, "2 台目の見える音に 1 台目の音が重ならない")
        for d in r["draws"]:                               # 遊んでいる間も 1 秒に 38 回より多く描く（曲の音源と同居。DR-042）
            self.assertGreater(d, r["frames"] * 38 / 60)
        for lost in r["lost"]:
            self.assertEqual(lost, (0, 0, 0))

    def test_two_units_call_and_answer(self):
        r = self.play_pair(ring=False)
        self.check_common(r)
        self.assertEqual(r["up_meter"], 0)                 # 鎖の上の席には下の席の便りが届かない
        self.assertEqual(r["ghost_a"], 0)
        self.assertEqual(r["rx_notes"][0], 0)
        self.assertEqual(r["looped"], (0, 0))              # 鎖では自分の便りは戻ってこない

    def test_two_units_ring(self):
        r = self.play_pair(ring=True)
        self.check_common(r)
        # 輪なら 1 台目にも 2 台目の便りが届く：計りと重ねた音が立ち、2 台目の呼びで 1 台目の呼びの格子が RX で埋まる
        self.assertGreater(r["rx_notes"][0], 0, "輪で 1 台目が 2 台目のノートを受けていない")
        self.assertGreater(r["up_meter"], 3, "1 台目の見える音に 2 台目の計りが立たない")
        self.assertGreater(r["ghost_a"], 3, "1 台目の見える音に 2 台目の音が重ならない")
        mode, cell, lines = r["seen"]["a_listen"]
        self.assertEqual(mode, M_MON)
        self.assertEqual(cell & {C_ON}, {C_ON}, "輪で 1 台目の呼びの格子が埋まらない")
        self.assertTrue(any(t.startswith(("RX 95 ", "RX 85 ")) for t in lines), lines)
        # 一周して戻った自分の便りは捨てる：1 台目は 2 台目の便りを 2 台目へ流し、2 台目はそれを捨てる。
        # 2 台目の OUT の席 1 のチャンネルのステータスは、2 台目が出した便りの数と同じ（回り続けない）
        self.assertGreater(r["looped"][1], 0, "2 台目に自分の便りが戻っていない")
        st_b1 = sum(1 for _u, x in r["out_b"] if 0x80 <= x < 0xF0 and (x & 0x0F) == SEAT_CH0 + 1)
        self.assertLessEqual(abs(st_b1 - r["own_msgs"][1]), 2, (st_b1, r["own_msgs"][1]))
        self.assertGreater(len(note_ons(r["out_a"], 0x91 + SEAT_CH0)), 0, "1 台目が 2 台目の便りを流していない")


@needs_emulator
class TestBand(unittest.TestCase):
    """曲（SNN）の便りを対戦のソフトが鳴らす（band.c、README.md §05）。声は DOC の出来事（run の voices）で見る"""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.m = Machine(build_rom(cls.tmp.name))
        cls.m.run(BOOT)
        cls.m.midi([0xBF, 106, 0])                        # 内の時計を止める（掛け合いの音を出さない）
        cls.m.run(20)
        cls.m.call("save_state", slot="idle")

    @classmethod
    def tearDownClass(cls):
        cls.m.close()
        cls.tmp.cleanup()

    def setUp(self):
        self.m.call("load_state", slot="idle")
        self.m.take_out()
        self.m.call("audio", keep=False)

    def seat(self, k):
        self.m.midi([0xBF, 103, 2, 0xBF, 107, k])
        self.m.run(10, self)
        self.assertEqual(self.m.u("v_seat"), k)
        self.m.take_out()

    def hit(self, data, frames=12):
        """便りを入れ、鳴り始めたオシレータの番号の集まりを返す"""
        self.m.midi(data)
        r = self.m.run(frames, self, voices=True)
        return {v["osc"] for v in r["voices"] if v["on"]}

    NOTES = {P_BASS: ([0x90, 36, 100], {6, 7}), P_LEAD: ([0x91, 67, 100], {8, 9}), P_PAD: ([0x92, 60, 100], {10, 11, 12, 13}),
             P_TEX: ([0x93, 60, 100], {14, 15}), P_DRUM: ([0x99, 36, 100], {0, 1})}

    def check_parts(self, mask):
        self.assertEqual(self.m.u("v_band_parts"), mask)
        for p, (msg, osc) in self.NOTES.items():
            n0, on = self.m.u("v_band_notes", 2), self.hit(msg)
            if mask & p:
                self.assertTrue(on and on <= osc, (p, on))
                self.assertEqual((self.m.u("v_band_notes", 2) - n0) & 0xFFFF, 1, p)
            else:
                self.assertEqual(on, set(), p)
            self.assertEqual([b for _u, b in self.m.take_out()], msg, "受け持たない部の便りも、鳴らした便りも、そのまま流す")
            self.hit([msg[0] & 0x8F, msg[1], 0], 30)
            self.m.take_out()

    def test_parts_split_by_seat(self):
        self.seat(0)
        self.check_parts(P_BASS | P_TEX | P_DRUM)
        self.seat(1)
        self.check_parts(P_LEAD | P_PAD)

    def test_parts_change_by_cc(self):
        self.seat(0)
        self.m.midi([0xBF, CC_PARTS0, 31])                # 1 台で全部
        self.m.run(10, self)
        self.m.take_out()
        self.check_parts(31)
        self.m.midi([0xBF, CC_PARTS0, 0, 0xBF, CC_PARTS0 + 1, 31])     # 席 1 の分は席 0 には効かない
        self.m.run(10, self)
        self.m.take_out()
        self.check_parts(0)

    def test_music_sounds_and_stops(self):
        self.seat(1)
        self.m.midi([0x91, 67, 110])
        self.m.run(20, self)
        self.assertGreater(max(self.m.call("audio")["peak"]), 0.02)
        lines = self.m.mon_lines()
        self.assertTrue(any("LEAD NOTE" in t for t in lines), lines)
        self.m.midi([0x81, 67, 0])
        self.m.run(240, self)
        self.m.call("audio", keep=False)
        self.m.run(20, self)
        self.assertLess(max(self.m.call("audio")["peak"]), 0.01)

    def test_own_sounds_beside_the_music(self):
        """曲を鳴らしながらの掛け合い：自分の音は曲の使わない声（席 0 は 8〜13）で鳴り、曲の声と重ならない"""
        self.seat(0)
        self.assertEqual(self.m.u("v_band_own"), 8)
        self.m.midi([0xBF, 103, 1])
        now = self.m.midi([])[1]
        self.m.midi([0xFA])
        for k in range(96):
            self.m.midi([0xF8], delay=400 + k * CLOCK_US)
            if k % 12 == 0:
                self.m.midi([0x99, 36, 100], delay=400 + k * CLOCK_US + 2000)
        self.assertGreater(now, 0)
        r = self.m.run(125, self, voices=True)
        on = [v["osc"] for v in r["voices"] if v["on"]]
        self.assertTrue(set(on) <= set(range(16)), on)
        self.assertGreaterEqual(sum(o == 0 for o in on), 8)         # 曲のキック 8 つ
        self.assertTrue(set(on) & set(range(8, 14)), on)            # 呼ぶ小節の太鼓
        self.assertFalse(set(on) & {14, 15}, on)
        self.assertGreater(len(note_ons(self.m.take_out(), 0x90 + SEAT_CH0)), 0)

    def test_seat_change_resets_the_voices(self):
        """席 0 の掛け合いの音が使った声 8〜13 を、席 1 になって曲が使う：波形の大きさも音程も曲のものになる"""
        self.seat(0)
        self.m.midi([0xFA])
        for k in range(96):
            self.m.midi([0xF8], delay=400 + k * CLOCK_US)
        self.m.run(125, self)
        self.m.midi([0xBF, 106, 0])
        self.m.run(10, self)
        self.seat(1)
        self.m.midi([0x91, 67, 100])
        a = [v for v in self.m.run(12, self, voices=True)["voices"] if v["on"] and v["osc"] == 8]
        fresh = Machine(self.m_rom())
        try:
            fresh.run(BOOT)
            fresh.midi([0xBF, 106, 0, 0xBF, 103, 2, 0xBF, 107, 1])
            fresh.run(30)
            fresh.midi([0x91, 67, 100])
            b = [v for v in fresh.run(12, voices=True)["voices"] if v["on"] and v["osc"] == 8]
        finally:
            fresh.close()
        self.assertTrue(a and b)
        self.assertEqual(*[(x[-1]["wave_size"], x[-1]["wave_ptr"]) for x in (a, b)])

    def m_rom(self):
        return os.environ.get("CART_ROM") or os.path.join(self.tmp.name, "rom.bin")


@needs_emulator
class TestProgram(unittest.TestCase):
    """同じカートリッジの中の決闘（carts/perform）との行き来（carts/prog.h、DR-036）。2 台を輪につなぎ、CC 118 で決闘へ
    移って掛け合い、戻って対戦を続ける。輪は carts/perform の duelsim.py"""

    @classmethod
    def setUpClass(cls):
        p = os.path.join(os.path.dirname(HERE), "perform")
        if p not in sys.path:
            sys.path.append(p)
        cls.tmp = tempfile.TemporaryDirectory()
        cart = build_rom(cls.tmp.name)
        cls.ms = [Machine(cart) for _ in range(2)]
        for m in cls.ms:
            m.run(BOOT)
            m.take_out()

    @classmethod
    def tearDownClass(cls):
        for m in cls.ms:
            m.close()
        cls.tmp.cleanup()

    def ring(self, seconds, first, clocks=True, ret=range(SEAT_CH0, SEAT_CH0 + 4), song=None):
        """並べ手の便り first（と、120 BPM のクロック）を 1 台目に入れて、輪を seconds 秒進める"""
        import duelsim
        import midiseq
        if song is None:
            song = midiseq.Seq()
            for k, msg in enumerate(first):
                song.add(1000 * (k + 1), msg)
            if clocks:
                for k in range(int(seconds * 1e6 / CLOCK_US)):
                    song.add(20000 + k * CLOCK_US, [0xF8])
        r = duelsim.Ring([m.emu for m in self.ms], ret_channels=ret)
        r.run(song, seconds)
        for i, rs in enumerate(r.results):
            for x in rs:
                self.assertEqual((x["stop"], x["bus_errors"], x["doc_rule_warnings"], x["acrtc_rule_warnings"]),
                                 ("frames", 0, 0, 0), f"席 {i}")
        return r

    def both(self, label, n=1):
        return tuple(m.u(label, n) for m in self.ms)

    def moved(self, label, n, frames=30):
        """label の数が frames の間にいくつ進むか（そのプログラムが回っているか）"""
        a = self.both(label, n)
        self.ring(frames * FRAME_US / 1e6, [], clocks=False)
        return tuple(y - x for x, y in zip(a, self.both(label, n)))

    def rally(self):
        """対戦：4 小節で、どちらの席も自分の席のチャンネルにノートを送る"""
        r = self.ring(8.5, [[0xBF, 102, 0], [0xBF, 103, 2], [0xFA]])
        self.assertEqual(self.both("v_seat"), (0, 1))
        for i in range(2):
            self.assertTrue(any(m[0] == 0x90 + SEAT_CH0 + i and m[2] for _f, m in r.out[i]), f"席 {i} が鳴らない")

    def test_duel_and_back(self):
        import duelsim
        self.rally()
        # 今いる方の番号は何もしない
        f0 = self.both("v_frames", 4)
        self.ring(0.5, [[0xBF, 118, 0]])
        self.assertTrue(all(y > x for x, y in zip(f0, self.both("v_frames", 4))), "対戦が始まり直した")
        # 決闘へ：便りは 1 台目が 2 台目へ流し、どちらも 1 秒以内に決闘が回る。席と台数は引き継ぐ
        self.ring(1.0, [[0xBF, 118, 127]])
        for d in self.moved("D_v_ticks", 4):
            self.assertTrue(90 < d < 160, d)                # 刻みは 1 フレームに約 4 つ
        self.assertEqual(self.both("D_v_seat"), (0, 1))
        self.assertEqual(self.both("D_v_units"), (2, 2))
        self.assertEqual(self.both("D_v_duel"), (0, 0))     # 決闘は CC 90 で入る
        # 掛け合い：線で聞いた呼びを返し、うまさが満点なら判定は全部 GOOD
        ring = self.ring(16.3, None, song=duelsim.demo_song(bars=9, form=0))
        judged = [[m[2] for _f, m in ring.out[s] if m[0] == 0xB4 + s and m[1] == 20] for s in range(2)]
        self.assertEqual(judged, [[J_GOOD] * 12] * 2)
        self.assertEqual(self.both("D_v_score", 2), (1200, 1200))
        # 対戦へ戻る：決闘の間は 1 台目が線を流すので、1 つの便りで 2 台とも戻る
        self.ring(1.6, [[0xBF, 118, 0]])
        for d in self.moved("v_frames", 4):
            self.assertTrue(25 < d <= 31, d)
        self.assertEqual(self.both("v_seat"), (0, 1))
        self.assertEqual(self.both("v_units"), (2, 2))
        self.assertTrue(all(m.font_ok() for m in self.ms), "字の型が戻らない")
        self.rally()


@needs_emulator
class TestScenes(unittest.TestCase):
    """章の場面（README.md §06「場面」）：2 台を輪につないで遊ばせ、場面が掛け合いのとおりに進み、間に合って描くことを見る。
    輪は look.py の Chain（掛け合いをホストのクロックで回す）"""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.cart = build_rom(cls.tmp.name)

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def play(self, view, bars, each):
        """型 view に替え、bars 小節のあいだ 1 フレームごとに each(台, 小節, クロック) を呼ぶ。1 秒に描いた枚数を返す"""
        import look
        c = look.Chain(self.cart, 2, ring=True)
        try:
            c.run_until(0, 60)
            c.send([0xBF, CC_VIEW, view])
            for _ in range(200):
                c.step()
                if all(m.u("v_view") == view and not m.u("s_ld") for m in c.m):
                    break
            else:
                self.fail(f"場面 {view} を運び終わらない")
            f0, w0, n = [m.u("v_view_frames", 2) for m in c.m], [m.warnings for m in c.m], 0
            bar0 = c.m[0].pos()[0]
            while c.m[0].pos()[0] < bar0 + bars:
                c.step()
                n += 1
                for m in c.m:
                    each(m, *m.pos())
            for m, w in zip(c.m, w0):
                self.assertEqual(m.warnings, w)
                self.assertEqual((m.u("v_dma_err", 2), m.u("v_vram_lost", 2)), (0, 0))
                self.assertEqual((m.u("v_thru_lost", 2), m.u("v_own_lost", 2), m.u("v_rx_lost", 2)), (0, 0, 0))
                self.assertLessEqual(m.u("v_raster_irqs", 2), 60)
            return [((m.u("v_view_frames", 2) - f) & 0xFFFF) * 60 / n for m, f in zip(c.m, f0)]
        finally:
            c.close()

    def test_rally(self):
        """1 章：呼びの音が玉になって飛び（1）、返す小節で打ち返される（2）か落ちる（3）"""
        fly, done = set(), set()

        def each(m, bar, clk):
            b = bytes.fromhex(m.call("peek", addr="r1_b", len=32)["hex"])
            on = [b[4 * s] for s in range(8)]
            if bar % 2 == 0 and 60 < clk < 90:
                fly.add(on.count(1))
                self.assertEqual(on.count(3), 0, "呼ぶ小節で玉が落ちている")
            if bar % 2 == 1 and clk > 60:
                done.add(on.count(2) + on.count(3))
        fps = self.play(VIEW_RALLY, 4, each)
        self.assertGreaterEqual(max(fly), 3)
        self.assertGreaterEqual(max(done), 2)
        for f in fps:
            self.assertGreater(f, 26)      # ほぼ 2 フレームに 1 枚

    def test_dive(self):
        """2 章：呼びの音が門になり（1）、返す小節で返した人の色に替わる（2 光る、3 替わった）か玉が残る（4）。画面は流れ続ける"""
        gates, done, pos = set(), set(), {}

        def each(m, bar, clk):
            b = bytes.fromhex(m.call("peek", addr="d2_g", len=160)["hex"])     # struct d2gate（10 byte）× 16
            st = [b[10 * i + 6] for i in range(((bar >> 1) & 1) * 8, ((bar >> 1) & 1) * 8 + 8)]
            if bar % 2 == 0 and 60 < clk < 90:
                gates.add(st.count(1))
                self.assertEqual(st.count(4), 0, "呼ぶ小節で門が外れている")
            if bar % 2 == 1 and clk > 60:
                done.add(sum(st.count(k) for k in (2, 3, 4)))
            pos.setdefault(m, []).append((m.u("d2_w", 4), bar * 96 + clk))
        fps = self.play(VIEW_DIVE, 4, each)
        self.assertGreaterEqual(max(gates), 3)
        self.assertGreaterEqual(max(done), 2)
        for p in pos.values():
            w = [a for a, _k in p]
            self.assertEqual(w, sorted(w))                                      # 戻らない
            self.assertAlmostEqual(w[-1] - w[0], (p[-1][1] - p[0][1]) * 160 / 96, delta=16)     # 1 小節に 160 画素
        for f in fps:
            self.assertGreater(f, 26)      # ほぼ 2 フレームに 1 枚

    def test_drive(self):
        """3 章：呼びの音が結晶になり（1）、返す小節で割れる（2）か通り過ぎる（1 のまま奥へ抜けて 3）。道は曲の位置のとおりに
        進み、掛け合いの終わりの半拍で前と後ろ（手前の席の色）が入れ替わる"""
        fly, done, near = set(), set(), {}

        def each(m, bar, clk):
            b = bytes.fromhex(m.call("peek", addr="d3_c", len=16)["hex"])      # struct d3cry（2 byte）× 8
            st = [b[2 * s] for s in range(8)]
            if bar % 2 == 0 and 60 < clk < 90:
                fly.add(st.count(1))
                self.assertEqual(st.count(2) + st.count(3), 0, "呼ぶ小節で結晶が割れている")
            if bar % 2 == 1 and clk > 60:
                done.add(st.count(2))
            if 20 < clk < 80:
                self.assertAlmostEqual(m.u("d3_s", 2), ((bar % 2) * 96 + clk) * 240 / 96, delta=24)     # 1 小節に 240
                self.assertEqual(m.u("d3_i"), 0, "掛け合いの途中で入れ替わっている")
                pg = bytes.fromhex(m.call("peek", addr="sc_tv", len=2)["hex"])
                near.setdefault(bar // 2, set()).add(pg[1] & 3)
        fps = self.play(VIEW_DRIVE, 4, each)
        self.assertGreaterEqual(max(fly), 3)
        self.assertGreaterEqual(max(done), 2)
        self.assertTrue(all(len(s) == 1 for s in near.values()), near)
        self.assertGreater(len(set.union(*near.values())), 1, "手前の席が入れ替わらない")
        for f in fps:
            self.assertGreater(f, 26)      # ほぼ 2 フレームに 1 枚

    def test_clash(self):
        """4 章：呼びの音が弾になり（1）、返す小節で盾に当たる（2）か体に当たる（3）。撃つのは番の席だけ。街の柱は音で伸び縮み
        し、受けると体力が増えて、外すと減る"""
        fly, done, town, hp = set(), set(), {}, {}

        def each(m, bar, clk):
            b = bytes.fromhex(m.call("peek", addr="c4_su", len=16)["hex"])     # struct c4shot（2 byte）× 8
            st = [b[2 * s] for s in range(8)]
            if bar % 2 == 0 and 60 < clk < 90:
                fly.add(st.count(1))
                self.assertEqual(st.count(2) + st.count(3), 0, "呼ぶ小節で弾が消えている")
            if bar % 2 == 1 and clk > 60:
                done.add(st.count(2) + st.count(3))
            if bar % 2 == 0 and 2 < clk < 90:
                k = m.u("sc_duo", 4) & 0xFFFF                                  # 席 2 つ、呼ぶ側、返す小節か
                self.assertEqual(k & 0xFF, 0)
                p = bytes.fromhex(m.call("peek", addr="c4_m", len=20)["hex"])  # struct c4man（10 byte）× 2
                self.assertEqual(p[10 * (1 - (k >> 8)) + 6], 0, "番でない側が撃っている")
            c = bytes.fromhex(m.call("peek", addr="c4_c", len=128)["hex"])
            town.setdefault(m, set()).add(max(c[4 * i] for i in range(32)))
            self.assertTrue(all(c[4 * i] <= 46 or c[4 * i] == 0xFF for i in range(32)))
            hp.setdefault(m, set()).add(m.call("peek", addr="c4_hp", len=8)["hex"])
        fps = self.play(VIEW_CLASH, 4, each)
        self.assertGreaterEqual(max(fly), 3)
        self.assertGreaterEqual(max(done), 2)
        for t in town.values():
            self.assertGreater(max(x for x in t if x != 0xFF) - min(t), 12)
        for h in hp.values():
            self.assertGreater(len(h), 2)
        for f in fps:
            self.assertGreater(f, 26)      # ほぼ 2 フレームに 1 枚

    def test_range(self):
        """6 章：呼びの音の山に怪物が乗り（1）、返す小節で砕ける（2）か通り過ぎる。脇の山は鳴っている音の帯から決まり、
        山並みは曲の位置のとおりに流れて、掛け合いの終わりの半拍で前と後ろ（手前の席の色）が入れ替わる"""
        fly, done, near, sides, cols = set(), set(), {}, set(), {}

        def each(m, bar, clk):
            b = bytes.fromhex(m.call("peek", addr="f6_r", len=128)["hex"])     # struct f6row（8 byte）× 16
            st = [b[8 * s + 1] for s in range(8)]
            if bar % 2 == 0 and 60 < clk < 90:
                fly.add(st.count(1))
                self.assertEqual(st.count(2), 0, "呼ぶ小節で怪物が砕けている")
            if bar % 2 == 1 and clk > 60:
                done.add(st.count(2))
            for i in range(16):
                w = b[8 * i:8 * i + 8]
                self.assertLessEqual(w[1], 2)
                if w[0] and w[3]:
                    for k in (0, 1):
                        if w[6 + k] != 0xFF:
                            self.assertTrue(w[4 + k] < 16 and 1 <= w[6 + k] <= 3, w.hex())
                            sides.add(w[4 + k])
            if 20 < clk < 80:
                self.assertAlmostEqual(m.u("f6_s", 2), ((bar % 2) * 96 + clk) * 240 / 96, delta=24)     # 1 小節に 240
                self.assertEqual(m.u("f6_i"), 0, "掛け合いの途中で入れ替わっている")
                pg = bytes.fromhex(m.call("peek", addr="sc_tv", len=2)["hex"])
                near.setdefault(bar // 2, set()).add(pg[1] & 3)
            h = bytes.fromhex(m.call("peek", addr="f6_h", len=42)["hex"])[10:]     # 下の帯の 32 本
            cols.setdefault(m, set()).add(max(v for v in h if v != 0xFF) if min(h) != 0xFF else 0)
        fps = self.play(VIEW_RANGE, 4, each)
        self.assertGreaterEqual(max(fly), 3)
        self.assertGreaterEqual(max(done), 2)
        self.assertGreaterEqual(len(sides), 4, "脇の山がいつも同じ所")
        self.assertTrue(all(len(s) == 1 for s in near.values()), near)
        self.assertGreater(len(set.union(*near.values())), 1, "手前の席が入れ替わらない")
        for c in cols.values():
            self.assertGreater(max(c) - min(c), 4)
        for f in fps:
            self.assertGreater(f, 26)      # ほぼ 2 フレームに 1 枚

    def test_tape(self):
        """7 章：呼んだ音がテープに録られ（1）、返す小節で合う・遅れる・抜ける（2〜4）になる。成績の数は 2 台で同じで、呼んだ数は
        返した判定の和と合う。テープは曲の長さだけ走り、巻きは左が細く、右が太くなる"""
        rec, last, used, rad = set(), {}, {}, {}

        def each(m, bar, clk):
            c = m.u("f7_c")
            b = bytes.fromhex(m.call("peek", addr="f7_n", len=44)["hex"])[22 * c:22 * c + 22]     # struct f7set（22 byte）× 2
            st = [b[14 + s] for s in range(8)]
            if bar % 2 == 0 and 60 < clk < 90:
                rec.add(st.count(1))
                self.assertEqual(sum(1 for v in st if v > 1), 0, "呼ぶ小節で返っている")
            if bar % 2 == 1 and clk == 88:
                self.assertLessEqual(st.count(1), 1, "返す小節の終わりに、判定のない音が残っている")
            n = bytes.fromhex(m.call("peek", addr="f7_ct", len=16)["hex"])
            ct = [[int.from_bytes(n[8 * s + 2 * i:8 * s + 2 * i + 2], "big") for i in range(4)] for s in (0, 1)]
            self.assertLessEqual(sum(ct[1][1:]), ct[0][0])          # 席 1 の判定は、席 0 が呼んだ数まで
            self.assertLessEqual(sum(ct[0][1:]), ct[1][0])
            if clk == 40:       # 呼んだ数は返す小節で、判定の数は次の呼ぶ小節で比べる（途中の数は線の遅れの分だけ違う）
                last.setdefault(bar, {})[m] = tuple(c[0] for c in ct) if bar % 2 else tuple(v for c in ct for v in c[1:])
            used.setdefault(m, []).append((bar * 96 + clk, m.u("f7_used", 4) / 256))
            r = bytes.fromhex(m.call("peek", addr="f7_r", len=2)["hex"])
            rad.setdefault(m, []).append((r[0], r[1]))
        fps = self.play(VIEW_TAPE, 6, each)
        self.assertGreaterEqual(max(rec), 3)
        self.assertTrue(last)
        for bar, v in last.items():
            self.assertEqual(len(set(v.values())), 1, f"{bar} 小節目の成績が 2 台で違う：{list(v.values())}")
        self.assertGreater(sum(next(iter(last[max(last)].values()))), 6)
        for m, u in used.items():
            self.assertAlmostEqual(u[-1][1] - u[60][1], u[-1][0] - u[60][0], delta=6)
            self.assertLess(rad[m][-1][0], rad[m][0][0])
            self.assertGreater(rad[m][-1][1], rad[m][0][1])
        for f in fps:
            self.assertGreater(f, 26)      # ほぼ 2 フレームに 1 枚

    def test_volume(self):
        """席の音の大きさ（16 チャンネル目の CC 25〜28）：席 0 だけを 0 にすると、席 0 の音の大きさ（DOC の声）が消え、送るノートは
        変わらず、席 1 は鳴り続ける。ほかの席の分も覚える"""
        import look
        c = look.Chain(self.cart, 2, ring=True)
        try:
            for vol in (127, 0):
                c.send([0xBF, CC_VOL0, vol])
                c.run_until(4 if vol else 8, 20)
                top, rx0 = [0, 0], c.m[1].u("v_rx_notes", 2)
                end = c.m[0].pos()[0] + 2
                while c.m[0].pos()[0] < end:
                    c.step()
                    for k, m in enumerate(c.m):
                        top[k] = max([top[k]] + list(bytes.fromhex(m.call("peek", addr="v_vlev", len=5)["hex"])))
                self.assertEqual([bytes.fromhex(m.call("peek", addr="v_vol", len=2)["hex"])[0] for m in c.m], [vol, vol])
                self.assertGreater(c.m[1].u("v_rx_notes", 2), rx0)
                self.assertGreater(top[1], 40)
                if vol:
                    self.assertGreater(top[0], 40)
                else:
                    self.assertLess(top[0], 4)
        finally:
            c.close()


if __name__ == "__main__":
    unittest.main()
