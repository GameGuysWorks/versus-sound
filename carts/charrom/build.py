#!/usr/bin/env python3
"""上演用の文字 ROM：fc85 の文字 ROM（firmware/charrom/build/char.bin）に、kanji.txt の漢字を足したもの。

    py carts/charrom/build.py [-o 道] [--png 道] [--tsv 道]

既定は build/charrom/char.bin。fc85 の文字 ROM で、まだ描いていない枠（市松模様 AA 54 AA 54 AA 54 AA 00）だけを
書き換える。fc85 の側でその枠に字が入っていたら、fc85 の字を残して知らせる。--png は足した字の見本の絵（8 倍）、
--tsv は足した字を fc85 の docs/design/glyphs-v0.1.tsv と同じ形で書く（fc85 に渡すとき）。
fc85 の文字 ROM は MIT（fc85 の LICENSE）。fc85 は読むだけで、組み直さない。
"""

import argparse
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
FC85 = os.environ.get("FC85_DIR") or os.path.normpath(os.path.join(ROOT, "..", "fc85"))
SRC = os.path.join(FC85, "firmware", "charrom", "build", "char.bin")
ART = os.path.join(HERE, "kanji.txt")
OUT = os.path.join(ROOT, "build", "charrom", "char.bin")
ROM_SIZE = 0x8000
KANJI_BASE = 0x1F80
PLACEHOLDER = bytes([0xAA, 0x54, 0xAA, 0x54, 0xAA, 0x54, 0xAA, 0x00])


def kuten_offset(ku, ten):
    if 16 <= ku <= 47 and 1 <= ten <= 94:
        return KANJI_BASE + ((ku - 16) * 94 + (ten - 1)) * 8
    if 1 <= ku <= 8 and 1 <= ten <= 94:
        return 0x0800 + ((ku - 1) * 94 + (ten - 1)) * 8
    raise ValueError(f"区点 {ku}-{ten} は文字 ROM の枠でない")


def read_art(path=ART):
    """[(区, 点, 字, 注, 8 バイト)]"""
    with open(path, encoding="utf-8") as f:
        lines = [ln.rstrip("\n") for ln in f]
    out, i = [], 0
    while i < len(lines):
        ln = lines[i].strip()
        i += 1
        if not ln or ln.startswith("#"):
            continue
        head = ln.split(None, 2)
        ku, ten = (int(x) for x in head[0].split("-"))
        ch = head[1] if len(head) > 1 else ""
        note = head[2] if len(head) > 2 else ""
        rows = lines[i:i + 7]
        i += 7
        if len(rows) != 7 or any(len(r) != 7 or set(r) - {"#", "."} for r in rows):
            raise ValueError(f"{head[0]} {ch}：7 行 7 字（# と .）でない")
        g = bytes(sum(0x80 >> c for c, p in enumerate(r) if p == "#") for r in rows) + b"\x00"
        out.append((ku, ten, ch, note, g))
    return out


def build(src=SRC, art=ART):
    with open(src, "rb") as f:
        rom = bytearray(f.read())
    if len(rom) != ROM_SIZE:
        raise ValueError(f"{src} が 32 KiB でない")
    added, kept, seen = [], [], set()
    for ku, ten, ch, note, g in read_art(art):
        if (ku, ten) in seen:
            raise ValueError(f"区点 {ku}-{ten} が 2 回ある")
        seen.add((ku, ten))
        off = kuten_offset(ku, ten)
        if bytes(rom[off:off + 8]) != PLACEHOLDER:
            kept.append((ku, ten, ch))
            continue
        rom[off:off + 8] = g
        added.append((ku, ten, ch, note, g))
    return bytes(rom), added, kept


def write_png(added, path):
    from PIL import Image, ImageDraw
    cols, sc, pad = 16, 8, 4
    rows = (len(added) + cols - 1) // cols
    im = Image.new("RGB", (cols * (8 * sc + pad), rows * (8 * sc + pad)), (20, 20, 20))
    d = ImageDraw.Draw(im)
    for n, (_ku, _ten, _ch, _note, g) in enumerate(added):
        x0, y0 = (n % cols) * (8 * sc + pad), (n // cols) * (8 * sc + pad)
        d.rectangle([x0, y0, x0 + 8 * sc - 1, y0 + 8 * sc - 1], fill=(40, 40, 60))
        for r in range(8):
            for c in range(8):
                if g[r] & (0x80 >> c):
                    d.rectangle([x0 + c * sc, y0 + r * sc, x0 + c * sc + sc - 1, y0 + r * sc + sc - 1], fill=(230, 230, 230))
    im.save(path)


def write_tsv(added, path):
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("# ingame-emulation の上演用の文字 ROM に足した漢字（carts/charrom/kanji.txt から）。fc85 の glyphs-v0.1.tsv と同じ形。\n")
        f.write("kuten\tjisx0201\tunicode\tchar\tglyph\n")
        for ku, ten, ch, note, g in added:
            f.write(f"{ku:02d}-{ten:02d}\t\tU+{ord(ch):04X}\t{ch}\t{' '.join(f'{b:02X}' for b in g)}\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description="上演用の文字 ROM を組む")
    ap.add_argument("-o", "--output", default=OUT)
    ap.add_argument("--png", help="足した字の見本の絵")
    ap.add_argument("--tsv", help="足した字を fc85 の字形の表の形で")
    args = ap.parse_args(argv)
    if not os.path.isfile(SRC):
        print(f"fc85 の文字 ROM がない：{SRC}（fc85 の根で py firmware/charrom/build.py）")
        return 1
    rom, added, kept = build()
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(rom)
    for ku, ten, ch in kept:
        print(f"fc85 の字を残した：{ku:02d}-{ten:02d} {ch}")
    print(f"{args.output}：漢字 {len(added)} 字を足した")
    if args.png:
        write_png(added, args.png)
    if args.tsv:
        write_tsv(added, args.tsv)
    return 0


def rom_path():
    """舞台と見本帳が読む文字 ROM：上演用を組んで、その道を返す（組めなければ fc85 のもの）"""
    try:
        srcs = [SRC, ART, os.path.abspath(__file__)]
        if not os.path.isfile(OUT) or os.path.getmtime(OUT) < max(os.path.getmtime(p) for p in srcs):
            rom, _added, _kept = build()
            os.makedirs(os.path.dirname(OUT), exist_ok=True)
            with open(OUT, "wb") as f:
                f.write(rom)
        return OUT
    except (OSError, ValueError) as e:
        print(f"上演用の文字 ROM を組めない（fc85 のものを使う）：{e}", file=sys.stderr)
        return SRC


if __name__ == "__main__":
    sys.exit(main())
