#!/usr/bin/env python3
"""見て確かめる：エミュレータで動かし、画面の写真と音を build/look/ に書く。

    py look.py            → build/look/*.png と *.wav

仮想機を MIDI の鎖につなぐ（ホスト → 席 0 → 席 1 → …。test_rom.py の TestChain と同じ形で、1 フレームずつ順に
進め、前の本体の OUT を時刻どおりに次の IN に置く）。ホストは 120 BPM の MIDI クロックを送る。

  - 2 台の鎖：席 0 が呼ぶ小節（call.png。REC）と、同じときの席 1（listen.png。MON、呼びを RX で受けて格子が
    埋まる）、席 1 が返す小節（answer.png。PLAY）と、同じときの席 0（watch.png。STBY。鎖の上の席には下の席の
    便りが届かない）、席 0 が返す小節（answer0.png）。
  - 4 台の鎖：同じときの席 0〜3 の画面を 2×2 に並べた four.png（大きな画面の 4 分割の見当）と、席ごとの
    seat0〜3.png。見える音がいちばん賑やかなフレーム（vis.png。自分の音の帯の柱と、RX で聞いたほかの席の
    計り）と、ほかの席の計りがいちばん立ったフレーム（vis_rx.png。鎖の下の席ほど、上の席の計りが立つ）。
    8 小節の音を席ごとに録って足す（seat0〜3.wav と mix.wav。本番では、何台かの音の和が上演の音楽になる）。
  - `--views`：4 台の輪（最後の席の OUT のチャンネルの便りを席 0 に戻す）で、画の型（README §06「画の型」）を
    CC 109 で 1 つずつ替え、替わってから 120 フレームの描いた数・割込み・警告を書き、席ごとに撮る
    （view-<型>.png は 2×2、views.png は席 0 の型を並べたもの）。
  - `--movie <型>[,<型>…]`：2 台の輪で、型を見せている 1 台目の画面（毎秒 60 枚）と 2 台の音の和を、型ごとに
    `<型>.mp4` に録る（`--bars` 小節。ffmpeg と Pillow が要る）。画も音もエミュレータの出したもので、描き足さない。
four.png を組むには Pillow が要る（なければ飛ばす）。
"""

import argparse
import array
import os
import sys
import wave

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import build  # noqa: E402

ROOT = build.find_root()
sys.path.insert(0, os.path.join(ROOT, "sdk", "tools"))


def rel(p):
    try:
        return os.path.relpath(p, HERE)
    except ValueError:              # 別のドライブ
        return p


CLOCK_US = 20833                # 120 BPM のクロック（24 回で 1 拍）
FRAME_US = 16683                # 1 フレーム（約 59.94 Hz）
CHAR = None                     # 文字 ROM の道（None は fc85 のもの。bendcat.py は上演用の carts/charrom）


class Machine:
    def __init__(self, cart):
        from fc85emu import Emulator
        self.emu = Emulator(ROOT)
        self.emu.__enter__()
        self.emu.call("load", cart=cart, **({"char": CHAR} if CHAR else {}))

    def close(self):
        self.emu.__exit__(None, None, None)

    def call(self, *a, **k):
        return self.emu.call(*a, **k)

    def u(self, label, n=1, signed=False):
        v = int(self.call("peek", addr=label, len=n)["hex"], 16)
        if signed and v >= 1 << (8 * n - 1):
            v -= 1 << (8 * n)
        return v

    def pos(self):
        return self.u("v_bar", 2, signed=True), self.u("v_clk")

    warnings = 0                    # DOC と ACRTC の決まりの警告の和

    def run(self, frames):
        r = self.call("run", frames=frames, stop_on_bus_error=True)
        if r["stop"] != "frames" or r["bus_errors"]:
            raise RuntimeError(f"止まった：{r['stop']}")
        self.warnings += r["doc_rule_warnings"] + r["acrtc_rule_warnings"]
        return r

    def midi(self, data, delay=0):
        r = self.call("midi", **{"in": list(data), "delay_us": int(delay)})
        return [(o["us"], o["byte"]) for o in r["out"]], r["now_us"]

    def shot(self, path):
        self.call("screenshot", area="active", scale=2, path=path)
        print("写真", rel(path))


class SeatFilter:
    """OUT の byte から、席のチャンネル（5〜8）の便りだけを取り出す（輪を閉じるホストの役。DR-017・DR-042）。フレームをまたいだ
    便りとランニングステータスは、次に渡された byte と続けて組み立てる"""

    def __init__(self):
        self.cur, self.status = [], 0

    def feed(self, out):
        msgs = []
        for us, b in out:
            if b >= 0xF8:
                continue
            if b & 0x80:
                self.status = b if b < 0xF0 else 0
                self.cur = [b]
            elif self.status:
                if not self.cur:
                    self.cur = [self.status]
                self.cur.append(b)
            else:
                continue
            need = 2 if (self.status & 0xE0) == 0xC0 else 3
            if self.status and len(self.cur) == need:
                if 4 <= (self.status & 0x0F) < 8:
                    msgs.append((us, self.cur))
                self.cur = []
        return msgs


class Chain:
    """ホスト → 1 台目 → 2 台目 → …。1 フレームずつ順に進める。ring なら、最後の台の OUT から席のチャンネルの便り
    だけを 1 台目に戻す（輪に閉じる）"""

    def __init__(self, cart, n, ring=False):
        self.m = [Machine(cart) for _ in range(n)]
        self.ring = ring
        self.back = []
        self.filt = SeatFilter()
        for x in self.m:
            x.run(100)
            x.midi([])
        for x in self.m:
            x.call("audio", keep=False)
        self.m[0].midi([0xBF, 102, 0, 0xBF, 103, n, 0xFA])     # 席を数え、台数を決め、頭から
        self.t0 = self.m[0].midi([])[1] + 2000
        self.k = 0

    def close(self):
        for x in self.m:
            x.close()

    def send(self, data):
        """ホストから 1 台目へ（鎖を通って全部の台に届く）"""
        self.m[0].midi(list(data))

    def step(self):
        a = self.m[0]
        now = a.midi([])[1]
        for us, msg in self.back:
            a.midi(msg)
        self.back = []
        while self.t0 + self.k * CLOCK_US < now + FRAME_US:
            a.midi([0xF8], delay=max(0, self.t0 + self.k * CLOCK_US - now))
            self.k += 1
        a.run(1)
        for prev, nxt in zip(self.m, self.m[1:]):
            out, _ = prev.midi([])
            nb = nxt.midi([])[1]
            for us, byte in out:
                nxt.midi([byte], delay=max(0, us - nb))
            nxt.run(1)
        if self.ring and len(self.m) > 1:
            self.back = self.filt.feed(self.m[-1].midi([])[0])

    def run_until(self, bar, clk, limit=4000):
        for _ in range(limit):
            if self.m[0].pos() >= (bar, clk):
                return
            self.step()
        raise RuntimeError(f"小節 {bar} の {clk} に来ない")


def mix(paths, out):
    total = None
    params = None
    for p in paths:
        with wave.open(p, "rb") as w:
            params = w.getparams()
            a = array.array("h", w.readframes(w.getnframes()))
        if total is None:
            total = [0] * len(a)
        n = min(len(total), len(a))
        total = [total[i] + a[i] for i in range(n)]
    peak = max(1, max(abs(x) for x in total))
    g = min(1.0, 30000 / peak)
    data = array.array("h", (int(x * g) for x in total))
    with wave.open(out, "wb") as w:
        w.setparams(params)
        w.writeframes(data.tobytes())
    print("音", rel(out))


def four_up(paths, out):
    try:
        from PIL import Image
    except ImportError:
        print("Pillow がないので four.png は飛ばす")
        return
    ims = [Image.open(p).convert("RGB") for p in paths]
    w, h = ims[0].size
    gap = 8
    sheet = Image.new("RGB", (2 * w + gap, 2 * h + gap), (40, 40, 40))
    for i, im in enumerate(ims):
        sheet.paste(im, ((i % 2) * (w + gap), (i // 2) * (h + gap)))
    sheet.save(out)
    print("写真", rel(out))


VIEWS = ["desk", "bars", "ring", "stripe", "scope", "grid", "type", "wire", "echo", "zoom", "road", "duel", "rally", "dive", "drive", "clash", "range", "tape"]   # vs.h の VIEW_*（名前は仮）


def sheet(paths, out, cols):
    try:
        from PIL import Image
    except ImportError:
        print("Pillow がないので", rel(out), "は飛ばす")
        return
    ims = [Image.open(p).convert("RGB") for p in paths]
    w, h = ims[0].size
    gap = 8
    rows = (len(ims) + cols - 1) // cols
    sh = Image.new("RGB", (cols * w + (cols - 1) * gap, rows * h + (rows - 1) * gap), (40, 40, 40))
    for i, im in enumerate(ims):
        sh.paste(im, ((i % cols) * (w + gap), (i // cols) * (h + gap)))
    sh.save(out)
    print("写真", rel(out))


def views(cart, o, pick=None):
    """画の型：4 台の輪で、型を 1 つずつ CC 109 で切り替え、席ごとに撮る（view-<型>.png は 4 台の 2×2、
    views.png は席 0 の型を並べたもの）"""
    c = Chain(cart, 4, ring=True)
    try:
        c.run_until(2, 0)
        firsts = []
        for v, name in enumerate(VIEWS):
            if pick and name not in pick:
                continue
            c.send([0xBF, 109, v])
            for _ in range(240):            # 拍の頭で替わる
                c.step()
                if all(m.u("v_view") == v for m in c.m):
                    break
            # 120 フレームで、型の列を描いた数と、色の表の割込みのいちばん多い数を席ごとに測る
            f0 = [(m.u("v_view_frames", 2), m.u("v_draws", 2)) for m in c.m]
            irq = [0] * len(c.m)
            lines = [0] * len(c.m)                     # 色の表を組むのにかかったラスタ（平均を出す）
            for _ in range(120):
                c.step()
                for i, m in enumerate(c.m):
                    irq[i] = max(irq[i], m.u("v_raster_irqs", 2))
                    lines[i] += m.u("v_raster_lines", 2)
            rate = [((m.u("v_view_frames", 2) - a) & 0xFFFF, (m.u("v_draws", 2) - d) & 0xFFFF)
                    for m, (a, d) in zip(c.m, f0)]
            shots = []
            for i, m in enumerate(c.m):
                p = o(f"view-{name}-{i}.png")
                m.call("screenshot", area="active", scale=2, path=p)
                shots.append(p)
            four_up(shots, o(f"view-{name}.png"))
            firsts.append(shots[0])
            print(f"{name}: 120 フレームで描いた数（型の列, 描きの全部）{rate}、割込み {irq}、"
                  f"色の表のラスタ（平均） {[round(x / 120, 1) for x in lines]}、"
                  f"警告 {[m.warnings for m in c.m]}、頁を替えた数 {c.m[0].u('v_view_flips', 2)}")
            fx = {k: [m.u(k, 2) for m in c.m] for k in ("v_dsp_runs", "v_dsp_err", "v_dsp_checks", "v_dsp_xerr", "v_echo_recs", "v_fx_err")}
            print("  DSP と Temporal RAM", fx)
        sheet(firsts, o("views.png"), 4)
    finally:
        c.close()


def movie(cart, o, name, bars, scale=3, ring=2):
    """型 name の画面と音を <型>.mp4 に"""
    import subprocess
    from PIL import Image
    v = VIEWS.index(name)
    c = Chain(cart, ring, ring=True)
    try:
        c.run_until(1, 60)
        c.send([0xBF, 109, v])
        while any(m.u("v_view") != v for m in c.m) or c.m[0].pos()[1] > 90 or c.m[0].pos()[0] % 2:
            c.step()                        # 替わって、次の掛け合いの頭まで
        for m in c.m:
            m.call("audio", keep=False)
        tmp, png = o(name + "-画.mp4"), o(name + "-tmp.png")
        ff = None
        end = c.m[0].pos()[0] + bars
        n, f0 = 0, c.m[0].u("v_view_frames", 2)
        while c.m[0].pos()[0] < end:
            c.step()
            c.m[0].call("screenshot", area="active", scale=1, path=png)
            with Image.open(png) as im:
                im = im.convert("RGB")
            if ff is None:
                ff = subprocess.Popen(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "%dx%d" % im.size,
                                       "-r", "60000/1001", "-i", "-", "-vf", f"scale=iw*{scale}:ih*{scale}:flags=neighbor",
                                       "-c:v", "libx264", "-crf", "14", "-pix_fmt", "yuv420p", tmp], stdin=subprocess.PIPE)
            ff.stdin.write(im.tobytes())
            n += 1
        ff.stdin.close()
        ff.wait()
        wavs = []
        for i, m in enumerate(c.m):
            wavs.append(o(f"{name}-{i}.wav"))
            m.call("audio", path=wavs[-1])
        mix(wavs, o(name + ".wav"))
        subprocess.run(["ffmpeg", "-v", "error", "-y", "-i", tmp, "-i", o(name + ".wav"), "-c:v", "copy", "-c:a", "aac", "-b:a", "192k",
                        "-shortest", "-movflags", "+faststart", o(name + ".mp4")], check=True)
        for x in (tmp, png, o(name + ".wav"), *wavs):
            os.remove(x)
        d = (c.m[0].u("v_view_frames", 2) - f0) & 0xFFFF
        print("映像", rel(o(name + ".mp4")), f"（{n} フレーム、描いた枚数 {d}＝毎秒 {d * 60 / n:.1f} 枚、警告 {[m.warnings for m in c.m]}）")
    finally:
        c.close()


def main(argv=None):
    ap = argparse.ArgumentParser(description="画面の写真と音を build/look/ に書く")
    ap.add_argument("--out", default=os.path.join(HERE, "build", "look"))
    ap.add_argument("--bars", type=int, default=8, help="4 台の鎖で録る小節の数")
    ap.add_argument("--views", action="store_true", help="画の型の写真だけ（4 台の輪）")
    ap.add_argument("--pick", help="--views で撮る型（名前をコンマで。既定は全部）")
    ap.add_argument("--movie", help="型の画面と音を録る（名前をコンマで。2 台の輪）")
    args = ap.parse_args(argv)
    os.makedirs(args.out, exist_ok=True)
    cart = os.path.join(args.out, "rom.bin")
    if build.main(["-o", cart]) != 0:
        return 1
    o = lambda name: os.path.join(args.out, name)   # noqa: E731
    if args.views:
        views(cart, o, args.pick.split(",") if args.pick else None)
        return 0

    if args.movie:
        for name in args.movie.split(","):
            movie(cart, o, name, args.bars)
        return 0

    # 2 台の鎖
    c = Chain(cart, 2)
    try:
        s0, s1 = c.m
        c.run_until(0, 64)
        s0.shot(o("call.png"))
        s1.shot(o("listen.png"))
        c.run_until(1, 64)
        s1.shot(o("answer.png"))
        s0.shot(o("watch.png"))
        c.run_until(3, 64)
        s0.shot(o("answer0.png"))
        for i, m in enumerate(c.m):
            print(f"席 {i}", {k: m.u(k, 2) for k in ("v_good", "v_late", "v_miss", "v_extra", "v_score", "v_draws")})
    finally:
        c.close()

    # 4 台の鎖。進めながら、見える音がいちばん賑やかなフレーム（自分の帯の柱の和と、ほかの席の計りの和の 3 倍）を
    # 席を問わずに vis.png に、聞いたほかの席の音（重ねた音と計り）がいちばん多いフレームを vis_rx.png に撮る。
    # 席 1（ベース）の呼ぶ小節の半ばを bass.png に。見える音の写真は、見つけた次のフレームで撮る（音の立ち上がりの
    # フレームは、ACRTC がまだ描いている途中のことがあるので）
    c = Chain(cart, 4)
    try:
        best = (-1, 0, None)
        best_rx = (-1, 0, None)
        shots = []
        bass = False
        due = {}
        while c.m[0].pos() < (args.bars, 0):
            c.step()
            for name, i in due.items():
                c.m[i].call("screenshot", area="active", scale=2, path=o(name))
            due = {}
            pos = c.m[0].pos()
            if not bass and pos >= (2, 40):
                c.m[1].shot(o("bass.png"))
                bass = True
            if not shots and pos >= (3, 64):    # 掛け合い 2 回目の返す小節（席 1 が呼び、席 2 が返す）
                for i, m in enumerate(c.m):
                    p = o(f"seat{i}.png")
                    m.shot(p)
                    shots.append(p)
                four_up(shots, o("four.png"))
            for i, m in enumerate(c.m):
                v = bytes.fromhex(m.call("peek", addr="v_vis", len=21 * 6)["hex"])     # gfx.c の struct vcol
                h, g = v[0::6], v[2::6]
                meters = sum(h[16 + k] for k in range(4) if k != i)
                score = sum(h[:16]) + 3 * meters
                rx = meters + sum(g[:16])
                if score > best[0]:
                    best = (score, i, pos)
                    due["vis.png"] = i
                if rx > best_rx[0]:
                    best_rx = (rx, i, pos)
                    due["vis_rx.png"] = i
        for name, b in (("vis.png", best), ("vis_rx.png", best_rx)):
            print("写真", rel(o(name)), f"（席 {b[1]}、小節 {b[2][0]} の {b[2][1]}）")
        wavs = []
        for i, m in enumerate(c.m):
            p = o(f"seat{i}.wav")
            m.call("audio", path=p)
            wavs.append(p)
            print("音", rel(p))
        mix(wavs, o("mix.wav"))
    finally:
        c.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
