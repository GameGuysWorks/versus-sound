#!/usr/bin/env python3
"""PERFORM の試験。`py -m unittest` で走る。

1. 組めて、見出しが正しい。
2. エミュレータの窓口（fc85-api）で動かす：起動、どの部も鳴る、離すと止まる、プログラムと CC が効く、
   大量の MIDI（midiseq.flood）でバスエラー・規約の警告・落ちた MIDI・止まらない音がない、画面が音で変わる、
   Audio IN を録る、ベンド点で止まらない。
   窓口のプログラムか Boot ROM がなければ飛ばす（emulator/ で `cargo build --release -p fc85-api`、
   `py firmware/boot/build.py`、`py firmware/charrom/build.py`）。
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
import midiseq  # noqa: E402

ROOT = build.find_root()
if ROOT:
    sys.path.insert(0, os.path.join(ROOT, "sdk", "tools"))

BIOS_MIDI_LOST = 0x100656        # bios.h の bios_midi_lost


def have_emulator():
    from fc85emu import find_api
    return bool(ROOT and find_api(ROOT)
                and os.path.isfile(os.path.join(ROOT, "firmware", "boot", "build", "boot.bin")))


class TestRom(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = os.path.join(cls.tmp.name, "rom.bin")
        if build.main(["-o", cls.bin]) != 0:
            raise AssertionError("組めない")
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
        self.assertEqual(self.image[16:32], b"PERFORM         ")


# エミュレータがなければ飛ばす（飾りを点の付いた名前で書くと、pre-commit がメールアドレスと見誤る）
needs_emulator = unittest.skipUnless(have_emulator(), "fc85-api か Boot ROM がない")


@needs_emulator
class TestPlay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        from fc85emu import Emulator
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = os.path.join(cls.tmp.name, "rom.bin")
        if build.main(["-o", cls.bin]) != 0:
            raise AssertionError("組めない")
        cls.emu = Emulator(ROOT)
        cls.emu.__enter__()
        cls.emu.call("load", cart=cls.bin)
        r = cls.emu.call("run", frames=90, stop_on_bus_error=True)
        cls.boot = r
        cls.emu.call("save_state", slot="boot")
        syms = {s["name"]: s["addr"] for s in cls.emu.call("symbols", prefix="perf_idle")["found"]}
        cls.idle = [[syms["perf_idle"], syms["perf_idle_end"]]]

    @classmethod
    def tearDownClass(cls):
        cls.emu.__exit__(None, None, None)
        cls.tmp.cleanup()

    # ---- 道具
    def setUp(self):
        self.emu.call("load_state", slot="boot")
        self.emu.call("audio", keep=False)

    def call(self, *a, **k):
        return self.emu.call(*a, **k)

    def midi(self, *b, delay=0):
        self.call("midi", **{"in": list(b), "delay_us": int(delay)})

    def run_ok(self, frames, **k):
        r = self.call("run", frames=frames, stop_on_bus_error=True, **k)
        self.assertEqual(r["stop"], "frames")
        self.assertEqual(r["bus_errors"], 0)
        self.assertEqual(r["doc_rule_warnings"], 0)
        self.assertEqual(r["acrtc_rule_warnings"], 0)
        return r

    def u(self, label, n=4):
        return int(self.call("peek", addr=label, len=n)["hex"], 16)

    def oscs(self):
        return self.call("doc")["oscillators"]

    def sounding(self):
        return [i for i, o in enumerate(self.oscs()) if o["on"] and o["vol"] > 0]

    # ---- 試験
    def test_boot(self):
        r = self.boot
        self.assertEqual(r["stop"], "frames")
        self.assertEqual(r["bus_errors"], 0)
        self.assertEqual(r["doc_rule_warnings"], 0)
        self.assertEqual(r["acrtc_rule_warnings"], 0)
        t0 = self.u("v_ticks")
        r = self.run_ok(60, idle=self.idle)
        ticks = self.u("v_ticks") - t0
        self.assertTrue(230 <= ticks <= 260, ticks)           # 約 4 ms ごと
        self.assertLess(r["budget"]["cpu_busy"], 0.4)         # 何も鳴らない間
        self.assertEqual(self.sounding(), [])

    def test_each_part_sounds(self):
        cases = [
            ("bass", [0x90, 36, 100], {6, 7}),
            ("lead", [0x91, 72, 100], {8, 9}),
            ("pad", [0x92, 60, 100, 0x92, 64, 100], {10, 11, 12, 13}),
            ("tex", [0x93, 60, 100], {14, 15}),
            ("kick", [0x99, 36, 120], {0, 1}),
            ("808", [0x9A, 36, 120], {0, 1}),
            ("snare", [0x99, 38, 120], {2, 3}),
            ("hat", [0x99, 42, 120], {4, 5}),
            ("tom", [0x9C, 60, 120], {4, 5}),
            ("break", [0x99, 68, 120], {2, 3}),
        ]
        for name, msg, want in cases:
            with self.subTest(part=name):
                self.call("load_state", slot="boot")
                self.call("audio", keep=False)
                self.midi(*msg)
                r = self.run_ok(12, voices=True)
                on = {v["osc"] for v in r.get("voices", []) if v["on"]} | set(self.sounding())
                self.assertTrue(on & want, (name, on))
                self.assertTrue(on <= want, (name, on))
                a = self.call("audio", keep=False)
                self.assertGreater(max(a["peak"]), 1000, name)

    def test_note_off_stops_voices(self):
        self.midi(0x90, 36, 100, 0x91, 72, 100, 0x92, 60, 100, 0x92, 64, 100, 0x92, 67, 100, 0x93, 60, 100,
                  0x9A, 36, 100)
        self.run_ok(20)
        self.assertTrue(len(self.sounding()) >= 8)
        # 半分は「ベロシティ 0 の押す」で離す（ランニングステータス）
        self.midi(0x80, 36, 64, 0x81, 72, 64, 0x92, 60, 0, 64, 0, 67, 0, 0x83, 60, 0, 0x8A, 36, 0)
        self.run_ok(180)
        self.assertEqual(self.sounding(), [])

    def test_program_and_cc_take_effect(self):
        self.midi(0x90, 40, 100)
        self.run_ok(6)
        ptr0 = self.oscs()[6]["wave_ptr"]
        vol0 = self.oscs()[6]["vol"]
        self.midi(0xC0, 6, 0x90, 40, 100)                     # REESE
        self.run_ok(6)
        self.assertNotEqual(self.oscs()[6]["wave_ptr"], ptr0)
        self.midi(0xB0, 7, 30)                                # 音量
        self.run_ok(3)
        self.assertLess(self.oscs()[6]["vol"], vol0)
        self.midi(0xB0, 10, 0)                                # 定位：左
        self.run_ok(3)
        o = self.oscs()
        self.assertGreater(o[6]["vol"], 0)
        self.assertEqual(o[7]["vol"], 0)
        f0 = o[6]["freq"]
        self.midi(0xE0, 0x7F, 0x7F)                           # ベンド＋2 半音
        self.run_ok(3)
        self.assertAlmostEqual(self.oscs()[6]["freq"] / f0, 2 ** (2 / 12), delta=0.01)
        # モーフ（CC74）は波形 RAM の頁を書き直す
        self.midi(0xE0, 0, 0x40, 0xC1, 0, 0x91, 69, 100)
        self.run_ok(10)
        p = self.oscs()[8]["wave_ptr"]
        w0 = self.call("peek", space="wave", addr=p * 256, len=256)["hex"]
        self.midi(0xB1, 74, 127)
        self.run_ok(20)
        p = self.oscs()[8]["wave_ptr"]
        self.assertNotEqual(self.call("peek", space="wave", addr=p * 256, len=256)["hex"], w0)
        # 808 は半音階（ch 11）
        self.midi(0x9A, 36, 120)
        self.run_ok(30)
        f36 = self.oscs()[0]["freq"]
        self.midi(0x9A, 48, 120)
        self.run_ok(30)
        self.assertAlmostEqual(self.oscs()[0]["freq"] / f36, 2.0, delta=0.02)

    def test_flood(self):
        """全部の部に 16 分（180 BPM）、64 分の連打、CC の掃引、ベンド、クロック、SysEx を 3 秒"""
        s = midiseq.flood(3.0)
        nbytes = sum(len(d) for _, d in s.stream())
        lost0 = self.u(BIOS_MIDI_LOST, 2)
        for t, d in s.stream():
            self.midi(*d, delay=t)
        r = self.run_ok(200, idle=self.idle)
        self.assertEqual(self.call("midi", **{"in": []})["pending_in"], 0)
        self.assertEqual(self.u(BIOS_MIDI_LOST, 2), lost0, "MIDI のリングがあふれた")
        self.assertGreater(r["budget"]["acrtc_busy"], 0.0)      # 画面も少しは描く
        self.run_ok(180)
        self.assertEqual(self.sounding(), [], f"止まらない音（{nbytes} byte の後）")

    def test_screen_changes_with_activity(self):
        h0 = self.run_ok(2)["screen_hash"]
        self.assertEqual(self.run_ok(2)["screen_hash"], h0)    # 何もなければ変わらない
        self.midi(0x99, 36, 127, 0x90, 40, 100, 0xC1, 3)
        h1 = self.run_ok(4)["screen_hash"]
        self.assertNotEqual(h1, h0)
        self.call("screenshot", path=os.path.join(self.tmp.name, "play.png"))

    def test_record_audio_in(self):
        self.call("audio_in", tone={"hz": 440, "amp": 0.5, "ms": 1000}, clear=True)
        self.call("audio_in", tone={"hz": 440, "amp": 0.5, "ms": 500})
        self.midi(0x9F, 0, 100)                               # ch 16 の鍵 0：入れ物 0 に録る
        for k in range(20):                                   # 録る間も MIDI を受ける
            self.midi(0x90, 36 + k, 100, 0x80, 36 + k, 0, delay=30000 + k * 40000)
        lost0 = self.u(BIOS_MIDI_LOST, 2)
        self.run_ok(90)
        self.assertEqual(self.u("g_rec_on", 1), 0)
        self.assertEqual(self.u(BIOS_MIDI_LOST, 2), lost0)
        w = bytes.fromhex(self.call("peek", space="wave", addr=0, len=8192)["hex"])
        self.assertNotIn(0, w)
        zc = [i for i in range(1, len(w)) if w[i - 1] < 128 <= w[i]]
        self.assertGreater(len(zc), 300)
        period = (zc[-1] - zc[0]) / (len(zc) - 1)
        expect = 262 * 60 / 1.001 / 2 / 440                   # 7,852 Hz で 440 Hz の 1 周期
        self.assertAlmostEqual(period, expect, delta=expect * 0.02)

    def test_prog_is_ignored_alone(self):
        """単独のカートリッジでは、対戦との行き来の CC 118（carts/prog.h）で何も起きない"""
        t0 = self.u("v_ticks")
        self.midi(0xBF, 118, 127)
        self.run_ok(20)
        self.midi(0xBF, 118, 0)
        self.run_ok(20)
        self.assertTrue(130 < self.u("v_ticks") - t0 < 190, self.u("v_ticks") - t0)

    def test_no_thru_without_duel(self):
        """決闘でなければ MIDI OUT に何も出さない（スルーしない。受けの割込みは軽い道）"""
        self.midi(0x90, 36, 100, 0xF8, 0xBF, 102, 0, 0x80, 36, 0)
        self.run_ok(10)
        self.assertEqual(self.call("midi", **{"in": []})["out"], [])
        self.assertEqual(self.u("g_mio_thru", 1), 0)

    def test_bend_points_survive(self):
        self.midi(0x90, 36, 100, 0x92, 60, 100, 0x99, 36, 100)
        self.run_ok(10)
        for cmd, frames in (("mode bend", 1), ("clock doc 4e6", 30), ("clock doc off", 10),
                            ("clock video 0", 30), ("clock video off", 10),
                            ("clock doc 10e3", 20), ("clock doc off", 10),
                            ("docbus A0=1", 20), ("docbus normal", 10)):
            self.call("bend", cmd=cmd)
            r = self.call("run", frames=frames)
            self.assertEqual(r["stop"], "frames", cmd)
            self.assertEqual(r["bus_errors"], 0, cmd)
        t0 = self.u("v_ticks")
        self.midi(0xB0, 123, 0, 0xB2, 123, 0, 0x91, 72, 100)
        self.call("run", frames=60)
        self.assertGreater(self.u("v_ticks") - t0, 200)       # 主のループは回っている
        self.assertIn(8, self.sounding())                     # 新しい音が鳴る


@needs_emulator
class TestDuel(unittest.TestCase):
    """決闘（README.md §11）：2 台を MIDI の輪につなぐ（duelsim.py。A の OUT → B の IN、B の席のチャンネル → A）"""

    @classmethod
    def setUpClass(cls):
        from fc85emu import Emulator
        cls.tmp = tempfile.TemporaryDirectory()
        cls.bin = os.path.join(cls.tmp.name, "rom.bin")
        if build.main(["-o", cls.bin]) != 0:
            raise AssertionError("組めない")
        cls.emus = [Emulator(ROOT) for _ in range(2)]
        for e in cls.emus:
            e.__enter__()
            e.call("load", cart=cls.bin)
            e.call("run", frames=90, stop_on_bus_error=True)
            e.call("save_state", slot="boot")

    @classmethod
    def tearDownClass(cls):
        for e in cls.emus:
            e.__exit__(None, None, None)
        cls.tmp.cleanup()

    def setUp(self):
        for e in self.emus:
            e.call("load_state", slot="boot")
            e.call("midi", **{"in": []})

    def u(self, i, label, n=2):
        return int(self.emus[i].call("peek", addr=label, len=n)["hex"], 16)

    def play(self, seconds, cut=(), after=None, **setup):
        import duelsim
        ring = duelsim.Ring(self.emus, cut=cut)
        ring.run(duelsim.demo_song(bars=int(seconds / 2) + 1, **setup), seconds, after=after)
        for i, rs in enumerate(ring.results):
            for r in rs:
                self.assertEqual(r["stop"], "frames", f"席 {i}")
                self.assertEqual(r["bus_errors"], 0, f"席 {i}")
                self.assertEqual(r["doc_rule_warnings"], 0, f"席 {i}")
                self.assertEqual(r["acrtc_rule_warnings"], 0, f"席 {i}")
        return ring

    def judgements(self, ring, seat):
        return [m[2] for _, m in ring.out[seat] if m[0] == 0xB4 + seat and m[1] == 20]

    def test_answers_from_the_wire(self):
        """呼びを線で聞いて返す。返しの形は掛け合いごとに ECHO・RETRO・INVERT・THIRD と回り、うまさが満点なら
        判定は全部 GOOD。席の部の組（A は BASS と太鼓、B は PAD と TEX）と、聞いた旋律への和声"""
        import duelsim
        seen = {"pad_a": 0, "bass_b": 0, "harm_b": 0}

        def after(ring, f):
            if f % 10:
                return
            oa = self.emus[0].call("doc")["oscillators"]
            ob = self.emus[1].call("doc")["oscillators"]
            on = lambda o, k: o[k]["on"] and o[k]["vol"] > 0      # noqa: E731
            seen["pad_a"] += any(on(oa, k) for k in range(10, 14))
            seen["bass_b"] += any(on(ob, k) for k in (6, 7))
            if duelsim.bar_of(f) == 0 and 30 < f % 120 < 100:
                seen["harm_b"] += on(ob, 8) or on(ob, 9)          # A が呼ぶ間、B の LEAD は和声を重ねる

        ring = self.play(16.3, form=0, after=after)
        calls = [duelsim.notes_by_bar(ring.out[s], 4 + s) for s in range(2)]
        forms = [1, 3, 4, 5]                                       # 形を回す順（duel.c の s_auto）
        for k in range(4):
            caller, resp = k % 2, (k + 1) % 2
            call = calls[caller].get(2 * k, [])
            self.assertEqual(call, [n for _, n, _ in duelsim.PHRASES[(2 * k) % 4]], f"掛け合い {k} の呼び")
            self.assertEqual(calls[resp].get(2 * k + 1, []), duelsim.transform(call, forms[k]), f"掛け合い {k} の返し")
        self.assertEqual(self.judgements(ring, 0), [1] * 12)       # A は返しを 2 回判定した（6 つずつ）
        self.assertEqual(self.judgements(ring, 1), [1] * 12)
        self.assertEqual(self.u(0, "v_score"), 1200)
        self.assertEqual(self.u(1, "v_score"), 1200)
        self.assertEqual(seen["pad_a"], 0)
        self.assertEqual(seen["bass_b"], 0)
        self.assertGreater(seen["harm_b"], 3)

    def test_glitch_travels_down_the_wire(self):
        """A の乱れ（CC 86）で外れた呼びを、B はそのまま返す（判定は GOOD のまま）"""
        import duelsim
        ring = self.play(4.4, glitch=(127, 0, 0, 0))
        sent = duelsim.notes_by_bar(ring.out[0], 4).get(0, [])
        self.assertEqual(len(sent), 6)
        self.assertNotEqual(sent, [n for _, n, _ in duelsim.PHRASES[0]])
        self.assertEqual(duelsim.notes_by_bar(ring.out[1], 5).get(1, []), sent)
        self.assertEqual(self.judgements(ring, 0), [1] * 6)

    def test_cut_wire_silences_the_answer(self):
        """A の席のチャンネルを線から外すと、B は返せず、A の判定は全部 MISS"""
        import duelsim
        ring = self.play(4.4, cut=(4,))
        self.assertEqual(len(duelsim.notes_by_bar(ring.out[0], 4).get(0, [])), 6)
        self.assertEqual(duelsim.notes_by_bar(ring.out[1], 5).get(1, []), [])
        self.assertEqual(self.judgements(ring, 0), [3] * 6)

    # ---- 決闘の場面「縦の撃ち合い × ピアノロール」（roll.c）
    def pixel(self, i, x, y):
        from PIL import Image
        p = os.path.join(self.tmp.name, f"px{i}.png")
        self.emus[i].call("screenshot", area="active", scale=1, path=p)
        with Image.open(p) as im:
            return im.convert("RGB").getpixel((x, y))

    def store_ok(self, i):
        """地の写し（紙の行）と描く物が、ROM の絵と同じ"""
        e = self.emus[i]
        for sym, at, off, words in (("r5_bg", 24576, 40 * 64, 128 * 64), ("r5_m0", 36864, 0, 200 * 64)):
            a = next(s["addr"] for s in e.call("symbols", prefix=sym)["found"] if s["name"] == sym)
            for k in range(0, words, 512):
                rom = e.call("peek", addr=a + 2 * (off + k), len=1024)["hex"]
                if e.call("peek", space="vram", addr=2 * (at + off + k), len=1024)["hex"] != rom:
                    return False
        return True

    def test_roll_scene(self):
        """決闘の間はピアノロールの場面：押した鍵が光り、受けた数が 2 台とも判定と同じで、描く仕事が音の刻みを遅らせない"""
        import duelsim
        seen = {}

        def after(ring, f):
            if f == 78:                                    # 小節 0 の 9 つ目の 16 分（74）を A が弾いた後
                seen["key"] = [self.pixel(i, 12 + 9 * 14 + 5, 184) for i in (0, 1)]
                seen["pics"] = [self.u(i, "v_roll_pics") for i in (0, 1)]
                seen["frame"] = f
            if f == int(duelsim.T0 * 60e-6) + 60 * 4 + 20:     # 返す小節が 2 つ済んだ後（2 小節目の頭と 4 小節目の頭）
                seen["mid"] = [self.good(i) for i in (0, 1)]

        ring = self.play(9.0, skill=127, after=after)
        for r, g, b in seen["key"]:
            self.assertTrue(g > r + 60 and g > b + 40, (r, g, b))          # 席 A の緑
        self.assertEqual(seen["mid"], [[0, 6], [0, 6]])
        for i in (0, 1):
            self.assertEqual(self.good(i), [6, 6], f"席 {i}")
            self.assertEqual(self.u(i, "g_roll_show", 1), 1)
            fps = (self.u(i, "v_roll_pics") - seen["pics"][i]) * 59.94 / (ring.frame - seen["frame"])
            self.assertGreater(fps, 15.0, f"席 {i} の 1 秒の枚数")
            self.assertEqual(self.u(i, "v_roll_err"), 0)
            self.assertEqual(self.u(i, "v_drop"), 0)
            job = memoryview(bytes.fromhex(self.emus[i].call("peek", addr="v_roll_max", len=20)["hex"]))
            job = [int.from_bytes(job[k:k + 2], "big") for k in range(0, 20, 2)]
            self.assertLess(max(job), 64, f"1 つの仕事が刻みより長い：{job}")
            self.assertTrue(self.store_ok(i), f"席 {i} の地か絵が崩れた")

    def good(self, i):
        """側ごと（0 下、1 上）の受けた数。struct man の 9 つ目の byte"""
        b = bytes.fromhex(self.emus[i].call("peek", addr="s_m", len=20)["hex"])
        return [b[8], b[18]]

    def one(self, frames, *msgs):
        """1 台目だけに送って進める"""
        for m in msgs:
            self.emus[0].call("midi", **{"in": list(m)})
        r = self.emus[0].call("run", frames=frames, stop_on_bus_error=True)
        self.assertEqual(r["bus_errors"], 0)
        self.assertEqual(r["acrtc_rule_warnings"], 0)
        return r

    def test_roll_view_switch(self):
        """CC 109 と決闘の入り切りで場面と卓の画面が替わり、抜けた後の卓の画面は、場面に入らなかったときと同じ"""
        off, on, desk, roll = (0xBF, 90, 0), (0xBF, 90, 127), (0xBF, 109, 0), (0xBF, 109, 18)
        self.one(60, desk, on)
        self.assertEqual(self.u(0, "g_roll_show", 1), 0)
        self.one(90, off)
        plain = self.one(60)["screen_hash"]
        self.one(60, roll, on)
        self.assertEqual(self.u(0, "g_roll_show", 1), 1)
        self.one(60, (0xBF, 109, 5))                       # 対戦のカートリッジの型の番号は聞き流す
        self.assertEqual(self.u(0, "g_roll_show", 1), 1)
        self.one(90, off)
        self.assertEqual(self.u(0, "g_roll_show", 1), 0)
        self.assertEqual(self.one(60)["screen_hash"], plain)
        for k in range(120):                               # 運ぶ・抜ける途中でも替える
            self.one(1 + (k * 7) % 11, (desk, roll, off, on)[(k * 5 + k // 9) % 4])
        self.one(90, roll, on)
        self.assertEqual(self.u(0, "g_roll_show", 1), 1)
        self.assertTrue(self.store_ok(0))
        self.one(90, off)
        self.assertEqual(self.one(60)["screen_hash"], plain)

    def test_roll_survives_video_stop(self):
        """映像のクロックを止めて VRAM が崩れても、戻れば運び直して続く"""
        e = self.emus[0]
        self.one(60, (0xBF, 90, 127))
        n = self.u(0, "v_roll_loads")
        for cmd, frames in (("mode bend", 1), ("clock video 0", 60), ("clock video off", 90)):
            e.call("bend", cmd=cmd)
            e.call("run", frames=frames)
        self.assertGreater(self.u(0, "v_roll_loads"), n)
        self.assertEqual(self.u(0, "g_roll_show", 1), 1)
        self.assertTrue(self.store_ok(0))
        p = self.u(0, "v_roll_pics")
        e.call("run", frames=60)
        self.assertGreater(self.u(0, "v_roll_pics") - p, 15)


if __name__ == "__main__":
    unittest.main()
