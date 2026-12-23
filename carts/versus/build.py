#!/usr/bin/env python3
"""この ROM を組む。

    py build.py            → build/rom.bin（$400000 から）と build/rom.lst
    py build.py -o X.bin   → X.bin と X.lst

先に gen_data.py が音と表（build/data.c・data.h、聞くための build/vox-*.wav）を書き、このフォルダの .c と .S
（GNU as。大文字の S）と build/data.c を、SDK の実行時ライブラリと一緒に GCC で組む（sdk/tools/m68kgcc.py、
sdk/docs/c.md）。build/rom.elf・rom.map・rom.dis（逆アセンブル）も書く。
その前に、線の型の DSP のプログラム（xform.dsp。fc85 の SAMPLE 6 の写し）を SDK の dspasm で組み、角と透視の表
（build/dsptab.inc）と一緒に build/xform.h（DSP のコードの語の列と、68000 の版の表）に書く（fx.c が読む）。

リポジトリの根（sdk/ があるところ）は、--root、環境変数 FC85_ROOT、上のフォルダ、`fc85-root` の順に探す
（sdk/tools/fc85emu.py の find_root と同じ）。

窓（1 MiB）の上の端には、決闘のプログラム（carts/perform を別の番地で組んだもの。build/duel.bin）を入れる（DR-036。
行き来は carts/prog.h）。rom.lst には決闘の記号も D_ を頭に付けて足す。

骨組みは fc85 の sdk/template/build.py（MIT）。
"""

import argparse
import json
import math
import os
import re
import struct
import subprocess
import sys

sys.dont_write_bytecode = True  # fc85 の道具を読んでも、fc85 の側に __pycache__ を書かない

HERE = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(HERE, "build")
OUTPUT = os.path.join(HERE, "build", "rom.bin")
OPT = "-O2"         # C の最適化
CART_BASE, CART_MAX = 0x400000, 0x100000
PERFORM = os.path.join(os.path.dirname(HERE), "perform")
CFLAGS = ["-Wa,-W"] # C に足す引数。アセンブラの警告を止める（RAM に置く関数の区画 .data.hot の属性。scene.h の HOT）


def find_root(start=HERE):
    """リポジトリの根。fc85emu.find_root を読む前に要るので、同じ探し方をここにも書く。"""
    env = os.environ.get("FC85_ROOT")
    if env and os.path.isfile(os.path.join(env, "sdk", "m68kasm", "m68kasm.py")):
        return os.path.abspath(env)
    d = os.path.abspath(start)
    while True:
        if os.path.isfile(os.path.join(d, "sdk", "m68kasm", "m68kasm.py")):
            return d
        marker = os.path.join(d, "fc85-root")
        if os.path.isfile(marker):
            with open(marker, encoding="utf-8") as f:
                p = os.path.normpath(os.path.join(d, f.read().strip()))
            if os.path.isfile(os.path.join(p, "sdk", "m68kasm", "m68kasm.py")):
                return p
        up = os.path.dirname(d)
        if up == d:
            return None
        d = up


def c_sources():
    """このフォルダの .c と .S（名前の順）。"""
    return sorted(os.path.join(HERE, n) for n in os.listdir(HERE) if n.endswith((".c", ".S")))


def char_rom(root):
    """fc85 の文字 ROM（場面の絵の中の字に使う。読むだけ）"""
    return os.path.join(root, "firmware", "charrom", "build", "char.bin")


def make_data(root):
    """gen_data.py を回す（gen_data.py が data.c より新しいときだけ）。mesh3d.py（3D の画の型の形の表
    build/mesh3d.h）と scenes.py（場面の絵と表）も同じように。組む .c の道を返す。"""
    src = os.path.join(HERE, "gen_data.py")
    data_c = os.path.join(DATA_DIR, "data.c")
    data_h = os.path.join(DATA_DIR, "data.h")
    sys.path.insert(0, HERE)
    if (not os.path.isfile(data_c) or not os.path.isfile(data_h)
            or os.path.getmtime(data_c) < os.path.getmtime(src)):
        import gen_data
        gen_data.generate(DATA_DIR)
    msrc, mesh_h = os.path.join(HERE, "mesh3d.py"), os.path.join(DATA_DIR, "mesh3d.h")
    if not os.path.isfile(mesh_h) or os.path.getmtime(mesh_h) < os.path.getmtime(msrc):
        import mesh3d
        mesh3d.generate(DATA_DIR)
    ssrc = [os.path.join(HERE, n) for n in ("scenes.py", "scene_drive.py", "scene_clash.py", "scene_range.py", "scene_tape.py", "trooper.py")]
    scene_c = os.path.join(DATA_DIR, "scene_data.c")
    if not os.path.isfile(scene_c) or os.path.getmtime(scene_c) < max(os.path.getmtime(p) for p in ssrc):
        import scenes
        scenes.generate(DATA_DIR, char_rom(root))
    return [data_c, scene_c]


# 線の型（views.c の 7）の DSP：回して透視する（xform.dsp・xform.inc。fx.c に 68000 の同じ式）。
# 透視の倍率 k＝F÷(D＋z)。頂点は回した後も |z|＜128 に収める（表は z＋128 で引く）。値は [P]
PERSP_F = 230
PERSP_D = 340


def sin_table():
    return [round(32767 * math.sin(2 * math.pi * k / 256)) for k in range(256)]


def persp_table():
    return [max(0, min(32767, round(32768 * PERSP_F / (PERSP_D + i - 128)))) for i in range(256)]


def c_table(ctype, name, values):
    lines = [f"static const {ctype} {name}[{len(values)}] = {{"]
    for i in range(0, len(values), 12):
        lines.append("    " + ", ".join(str(v) for v in values[i:i + 12]) + ",")
    lines.append("};")
    return lines


def write_new(name, text):
    """build/ に書く。同じ中身なら書かず、替えるときは置き換えで（並べて組んだとき、書きかけを読ませない）。"""
    path = os.path.join(DATA_DIR, name)
    if os.path.isfile(path):
        with open(path, encoding="utf-8") as f:
            if f.read() == text:
                return
    tmp = f"{path}.{os.getpid()}"
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    os.replace(tmp, path)


def build_dsp(root):
    """xform.dsp を dspasm で組み、build/xform.h（DSP のプログラムと、68000 の版の表）を書く。"""
    sys.path.insert(0, os.path.join(root, "sdk", "dspasm"))
    import dspasm
    sin, persp = sin_table(), persp_table()
    tab = ["; build.py が作った。手で直さない。xform.dsp の後ろで INCLUDE する（TBLR で読む）。"]
    for name, vals in (("SINTAB", sin), ("PERSP", persp)):
        tab.append(name)
        for i in range(0, 256, 16):
            tab.append("        DATA    " + ",".join(str(v) for v in vals[i:i + 16]))
    write_new("dsptab.inc", "\n".join(tab) + "\n")
    asm = dspasm.Assembler(include_dirs=[HERE, DATA_DIR, os.path.join(root, "sdk", "include")])
    try:
        img = asm.assemble_file(os.path.join(HERE, "xform.dsp"))
    except dspasm.AsmError as e:
        print(f"エラー（DSP）: {e}", file=sys.stderr)
        return False
    text = dspasm.c_array_text(img, "xform_code", "xform.dsp").rstrip("\n").split("\n")
    text += ["", f"/* 68000 の版（fx.c）の表。DSP の表と同じ（透視 k＝{PERSP_F}÷({PERSP_D}＋z)） */"]
    text += c_table("int16_t", "xf_sin", sin) + c_table("uint16_t", "xf_persp", persp)
    write_new("xform.h", "\n".join(text) + "\n")
    return True


def newest(*dirs):
    """元のファイルのいちばん新しい時刻"""
    return max(os.path.getmtime(os.path.join(d, n)) for d in dirs for n in os.listdir(d)
               if n.endswith((".c", ".h", ".S", ".py", ".ld")))


def build_duel(root):
    """決闘のプログラムを、窓の上の端にぴったり終わる番地で組む（元が新しいときだけ）。(像の道, 番地) を返す。"""
    out, info = os.path.join(DATA_DIR, "duel.bin"), os.path.join(DATA_DIR, "duel.json")
    src = max(newest(PERFORM, os.path.join(root, "sdk", "c"), os.path.join(root, "sdk", "c", "include"),
                     os.path.join(root, "sdk", "include")),
              *(os.path.getmtime(p) for p in (os.path.join(os.path.dirname(HERE), "prog.h"),
                                              os.path.join(HERE, "scenes.py"), os.path.join(HERE, "trooper.py"))))
    if all(os.path.isfile(p) for p in (out, info)) and min(os.path.getmtime(out), os.path.getmtime(info)) >= src:
        with open(info, encoding="utf-8") as f:
            return out, json.load(f)["base"]
    tmp = os.path.join(DATA_DIR, f"duel-{os.getpid()}.bin")     # 並べて組んでも、書きかけを読ませない
    base = CART_BASE + CART_MAX // 2
    for _ in range(2):      # 1 回目は大きさを知るため
        r = subprocess.run([sys.executable, "-B", os.path.join(PERFORM, "build.py"), "--root", root, "--base", hex(base),
                            "-o", tmp], stdout=subprocess.DEVNULL)
        if r.returncode:
            return None
        base = (CART_BASE + CART_MAX - os.path.getsize(tmp)) & ~0xFF
    stem = os.path.splitext(tmp)[0]
    for ext in (".elf", ".map", ".dis", ".ld", ".lst", ".bin"):
        os.replace(stem + ext, os.path.join(DATA_DIR, "duel" + ext))
    write_new("duel.json", json.dumps({"base": base}) + "\n")
    os.utime(info)
    return out, base


def guest_data():
    """曲の音源（band.c が組み込む carts/perform/synth.c）の表の見出し build/guest_data.h を書き、決闘のプログラムの中の表の番地を
    リンカに渡す引数を返す。元は carts/perform/build/data.h と build/duel.lst"""
    with open(os.path.join(PERFORM, "build", "data.h"), encoding="utf-8") as f:
        head = f.read()
    with open(os.path.join(DATA_DIR, "duel.lst"), encoding="utf-8") as f:
        syms = dict(re.findall(r"^  (\w+) \$([0-9A-F]+)$", f.read(), re.M))
    names = re.findall(r"^extern const \w+ (\w+)\[", head, re.M)
    lines = ["/* build.py が作った。手で直さない。曲の音源の表：決闘のプログラムの中のものを D_ を付けた名前で読む */"]
    lines += [f"#define {n} D_{n}" for n in names]
    write_new("guest_data.h", "\n".join(lines) + "\n" + head.rstrip("\n") + "\nextern const uint8_t D_synth_midi[];\n")
    return [f"-Wl,--defsym=D_{n}=0x{syms[n]}" for n in names + ["synth_midi"]]


def join_duel(out, duel, base):
    """対戦の像の後ろを $FF で埋め、決闘の像を base に置く。見出しの大きさを全体に直し、記号の表も足す。"""
    with open(out, "rb") as f:
        rom = bytearray(f.read())
    with open(duel, "rb") as f:
        d = f.read()
    room = base - CART_BASE - len(rom)
    if room < 0:
        print(f"エラー: 対戦と決闘を合わせると、カートリッジの窓（1 MiB）を {-room} バイト越える", file=sys.stderr)
        return None
    rom += b"\xff" * room + d
    struct.pack_into(">L", rom, 0x0C, len(rom))
    with open(os.path.splitext(out)[0] + ".lst", encoding="utf-8") as f:
        struct.pack_into(">L", rom, 0x08, int(re.search(r"^  prog_entry \$([0-9A-F]+)$", f.read(), re.M)[1], 16))   # start.S
    with open(out, "wb") as f:
        f.write(rom)
    with open(os.path.join(DATA_DIR, "duel.lst"), encoding="utf-8") as f:
        names = [ln[2:] for ln in f.read().split("SYMBOLS\n", 1)[1].splitlines() if ln.startswith("  ")]
    with open(os.path.splitext(out)[0] + ".lst", "a", encoding="utf-8", newline="\n") as f:
        f.write("".join(f"  D_{n}\n" for n in names))
    print(f"決闘 {len(d)} バイト（{base:#x} から）、残り {room} バイト")
    return len(rom)


def build_c(root, out):
    sys.path.insert(0, os.path.join(root, "sdk", "tools"))
    from m68kgcc import ToolchainError, build
    if not build_dsp(root):
        return None
    data = make_data(root)
    duel = build_duel(root)
    if not duel:
        return None
    try:
        build(c_sources() + data, out, root, include_dirs=[HERE, DATA_DIR],
              cflags=CFLAGS + [f"-Wl,--defsym=duel_image={duel[1]:#x}", "-Wl,-u,prog_entry"] + guest_data(), opt=OPT)
        return join_duel(out, *duel)
    except ToolchainError as e:
        print(f"エラー: {e}", file=sys.stderr)
        return None


def main(argv=None):
    ap = argparse.ArgumentParser(description="この ROM を組む")
    ap.add_argument("-o", "--output", default=OUTPUT)
    ap.add_argument("--root", help="リポジトリの根（sdk/ があるところ）")
    args = ap.parse_args(argv)
    root = os.path.abspath(args.root) if args.root else find_root()
    if root is None:
        print("エラー: リポジトリの根が見つからない（--root、FC85_ROOT、fc85-root のどれかで示す）",
              file=sys.stderr)
        return 1
    out = os.path.abspath(args.output)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    os.makedirs(DATA_DIR, exist_ok=True)
    size = build_c(root, out)
    if size is None:
        return 1
    print(f"{os.path.basename(out)}: {size} バイト")
    return 0


if __name__ == "__main__":
    sys.exit(main())
