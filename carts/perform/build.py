#!/usr/bin/env python3
"""この ROM を組む。

    py build.py            → build/rom.bin（$400000 から）と build/rom.lst
    py build.py -o X.bin   → X.bin と X.lst
    py build.py --base 0x4B4000 -o X.bin   → 窓の途中の番地で動く形（carts/versus が決闘として中に入れる。DR-036）

このフォルダに .c があれば C の ROM：先に gen_data.py が表と波形 RAM の像（build/data.c・data.h）を書き、
このフォルダの .c と .S（GNU as。大文字の S）と build/data.c を、SDK の実行時ライブラリと一緒に GCC で組む
（sdk/tools/m68kgcc.py、sdk/docs/c.md）。build/rom.elf・rom.map・rom.dis（逆アセンブル）も書く。
.c がなければアセンブラの ROM：main.s を sdk/m68kasm/m68kasm.py で組む。INCLUDE と INCBIN は、このフォルダ、
build/、sdk/include から探す。

リポジトリの根（sdk/ があるところ）は、--root、環境変数 FC85_ROOT、上のフォルダ、`fc85-root` の順に探す
（sdk/tools/fc85emu.py の find_root と同じ）。
"""

import argparse
import os
import sys

sys.dont_write_bytecode = True  # fc85 の道具を読んでも、fc85 の側に __pycache__ を書かない

HERE = os.path.dirname(os.path.abspath(__file__))
DATA_DIR = os.path.join(HERE, "build")   # gen_data.py が書く data.c・data.h（PERFORM の表と波形）
CART_BASE = 0x400000
CART_MAX = 0x100000
SOURCE = "main.s"
OUTPUT = os.path.join(HERE, "build", "rom.bin")
OPT = "-O2"         # C の最適化（-O2 なども使える）。音の刻みの重さが -Os の約 7 割になる
CFLAGS = []         # C に足す引数（例：["-DDEBUG"]）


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
    """このフォルダの .c と .S（名前の順）。大文字と小文字を区別する（.s は m68kasm の書き方）。"""
    return sorted(os.path.join(HERE, n) for n in os.listdir(HERE) if n.endswith((".c", ".S")))


def is_c():
    return any(n.endswith(".c") for n in os.listdir(HERE))


def char_rom(root):
    """fc85 の文字 ROM（場面の絵の中の字に使う。読むだけ）"""
    return os.path.join(root, "firmware", "charrom", "build", "char.bin")


def make_data(root):
    """gen_data.py を回す（gen_data.py が data.c より新しいときだけ）。決闘の場面の絵と表（scene_roll.py。道具と人物は
    carts/versus と同じ物）も同じように。組む .c の道を返す。"""
    src = os.path.join(HERE, "gen_data.py")
    data_c = os.path.join(DATA_DIR, "data.c")
    data_h = os.path.join(DATA_DIR, "data.h")
    if (not os.path.isfile(data_c) or not os.path.isfile(data_h)
            or os.path.getmtime(data_c) < os.path.getmtime(src)):
        sys.path.insert(0, HERE)
        import gen_data
        gen_data.generate(DATA_DIR)
    versus = os.path.join(os.path.dirname(HERE), "versus")
    rsrc = [os.path.join(HERE, "scene_roll.py"), os.path.join(versus, "scenes.py"), os.path.join(versus, "trooper.py")]
    roll_c = os.path.join(DATA_DIR, "roll_data.c")
    if not os.path.isfile(roll_c) or os.path.getmtime(roll_c) < max(os.path.getmtime(p) for p in rsrc):
        if HERE not in sys.path:
            sys.path.insert(0, HERE)
        import scene_roll
        scene_roll.generate(DATA_DIR, char_rom(root))
    return [data_c, roll_c]


def link_at(root, out, base):
    """リンカの設定（SDK の fc85.ld）の、ROM の始まりだけを base にした写しを out の横に書く。その道を返す。"""
    with open(os.path.join(root, "sdk", "c", "fc85.ld"), encoding="utf-8") as f:
        text = f.read()
    was = f"ORIGIN = {CART_BASE:#x}, LENGTH = 0x100000"
    if text.count(was) != 1:
        raise SystemExit("エラー: SDK の fc85.ld の ROM の行が見つからない")
    path = os.path.splitext(out)[0] + ".ld"
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text.replace(was, f"ORIGIN = {base:#x}, LENGTH = {CART_BASE + CART_MAX - base:#x}"))
    return path


def build_c(root, out, base=CART_BASE):
    sys.path.insert(0, os.path.join(root, "sdk", "tools"))
    import m68kgcc
    from m68kgcc import ToolchainError, build
    if base != CART_BASE:
        m68kgcc.LINKER_SCRIPT = link_at(root, out, base)   # この中の build だけに効く
    data = make_data(root)
    small = ["-DSYNTH_SMALL"] if base != CART_BASE else []      # 対戦のカートリッジに入れるときは小さく（synth.c の SIZED）
    try:
        return build(c_sources() + data, out, root, include_dirs=[HERE, DATA_DIR], cflags=CFLAGS + small, opt=OPT)
    except ToolchainError as e:
        print(f"エラー: {e}", file=sys.stderr)
        return None


def build_asm(root, out):
    sys.path.insert(0, os.path.join(root, "sdk", "m68kasm"))
    from m68kasm import AsmError, Assembler
    asm = Assembler(include_dirs=[HERE, os.path.join(HERE, "build"), os.path.join(root, "sdk", "include")],
                    base=CART_BASE, fill=0xFF)
    try:
        image = asm.assemble_file(os.path.join(HERE, SOURCE))
    except AsmError as e:
        print(f"エラー: {e}", file=sys.stderr)
        return None
    if len(image) > CART_MAX:
        print(f"エラー: {len(image)} バイトはカートリッジの窓（1 MiB）に入らない", file=sys.stderr)
        return None
    with open(out, "wb") as f:
        f.write(image)
    with open(os.path.splitext(out)[0] + ".lst", "w", encoding="utf-8", newline="\n") as f:
        f.write(asm.listing_text())
    for w in asm.warnings:
        print(f"注意: {w}", file=sys.stderr)
    return len(image)


def main(argv=None):
    ap = argparse.ArgumentParser(description="この ROM を組む")
    ap.add_argument("-o", "--output", default=OUTPUT)
    ap.add_argument("--root", help="リポジトリの根（sdk/ があるところ）")
    ap.add_argument("--base", type=lambda v: int(v, 0), default=CART_BASE, help="ROM を置く番地（既定は窓の頭）")
    args = ap.parse_args(argv)
    root = os.path.abspath(args.root) if args.root else find_root()
    if root is None:
        print("エラー: リポジトリの根が見つからない（--root、FC85_ROOT、fc85-root のどれかで示す）",
              file=sys.stderr)
        return 1
    out = os.path.abspath(args.output)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    size = build_c(root, out, args.base) if is_c() else build_asm(root, out)
    if size is None:
        return 1
    print(f"{os.path.basename(out)}: {size} バイト")
    return 0


if __name__ == "__main__":
    sys.exit(main())
