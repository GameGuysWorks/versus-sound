#!/usr/bin/env python3
"""決闘の場面「縦の撃ち合い × ピアノロール」（README.md §11.4、DR-029 の 5 章）の絵と表を作る。

    py scene_roll.py [出力のフォルダ]     → roll_data.c と roll_data.h（既定は build/）

build.py が組む前に呼ぶ。絵を作る道具と人物は、対戦のカートリッジ（carts/versus の scenes.py・trooper.py）と同じ物を
使う。roll.c が読む：
  - 地の絵：256×192、4bpp。白い紙のピアノロール。上と下に鍵盤、いちばん上に道具の帯。
  - 描く物：人物、怪物、字、道具の絵。VRAM の 36,864 語から後ろに詰める。

番号の決め方（ACRTC の演算で済ませるため）：1 が白い鍵の列の紙、2 が黒い鍵の列の紙。拍の線は 4 を OR（5・6 になる）、
影は 3 を OR（3 か 7）、外した列の裏返しは 3 を EOR（1 と 2 が入れ替わる）。1〜3 はラスタの割込みで段ごとに替える。
"""
import os
import sys

sys.dont_write_bytecode = True
HERE = os.path.dirname(os.path.abspath(__file__))
VERSUS = os.path.join(os.path.dirname(HERE), "versus")
if VERSUS not in sys.path:
    sys.path.append(VERSUS)                                 # 同じ名前（build.py など）は、このフォルダを先に

import scenes as S  # noqa: E402
import trooper  # noqa: E402
from scenes import H, W, Bank, Out, Pic, rgb12, text_pic  # noqa: E402

INK, YL, WH, VISOR = 0, 4, 15, 11
AT, ROWS = 36864, 448                                       # 描く物の置き場
BARH, KH = 14, 22
KT, KB = BARH + 1, H - KH                                   # 上の鍵盤、下の鍵盤の頭
Y0, Y1 = KT + KH, KB                                        # 紙
X0, CW, NC = 12, 9, 24
BLACK = {1, 3, 6, 8, 10}
MAN = 38
ICONX, ICONW = 40, 16
SEATS = (((170, 221, 187), (34, 187, 85), (0, 102, 68)), ((238, 187, 187), (255, 68, 51), (153, 17, 51)),
         ((187, 204, 238), (51, 119, 255), (17, 51, 153)), ((255, 221, 136), (238, 153, 0), (136, 68, 0)))
PAPER = ((Y0, (12, 12, 11)), (72, (13, 13, 12)), (123, (12, 12, 12)), (150, (11, 11, 13)))     # 舞台の大きな画面で白く飛ばない明るさ


def remap(im):
    """ほかの場面と同じ番号（5 白、6 黒、7 黄、15 肌）で描いた絵を、この場面の番号に"""
    return im.point(lambda v: {5: WH, 6: INK, 7: YL, 15: 12}.get(v, v))


def background():
    p = Pic(fill=1)
    d = p.d
    for c in range(NC):
        x = X0 + c * CW
        if c % 12 in BLACK:
            d.rectangle([x, Y0, x + CW - 1, Y1 - 1], fill=2)
        if c % 12 in (0, 5):
            d.line([(x, Y0), (x, Y1)], fill=3)
    for x in (X0 - 1, X0 + NC * CW):
        d.line([(x, Y0), (x, Y1)], fill=3)
    whites = NC // 12 * 7
    for ky, top in ((KT, True), (KB, False)):               # 鍵盤（1 白い鍵、2 横の板、3 鍵の陰）
        d.rectangle([0, ky, W, ky + KH - 1], fill=INK)
        for i in range(whites):
            a, b = X0 + i * NC * CW / whites, X0 + (i + 1) * NC * CW / whites - 2
            d.rectangle([a, ky + 1, b, ky + KH - 2], fill=1)
            y = ky + 1 if top else ky + KH - 3              # 鍵の手前の縁
            d.rectangle([a, y, b, y + 1], fill=3)
        for c in range(NC):
            if c % 12 in BLACK:
                x = X0 + c * CW
                a, b = (ky + 9, ky + KH - 1) if top else (ky, ky + 12)
                d.rectangle([x, a, x + CW - 1, b], fill=INK)
                d.line([(x + 3, a + 2), (x + 3, b - 2)], fill=2)
        d.rectangle([0, ky, X0 - 2, ky + KH - 1], fill=2)
        d.rectangle([X0 + NC * CW + 1, ky, W, ky + KH - 1], fill=2)
    d.rectangle([0, 0, W, BARH], fill=INK)
    return p.im


def icon(k, on):
    """道具の絵 12×11：返しの形（写す、1 オクターブ上、逆に並べる、上下を返す、3 度上）"""
    p = Pic(12, 11, YL if on else WH)
    d = p.d
    if k == 0:                                              # 写す：重なった 2 枚
        d.rectangle([2, 2, 6, 6], outline=INK)
        d.rectangle([5, 4, 9, 8], fill=INK)
    elif k == 1:                                            # 上へ：線の上へ矢印
        d.polygon([(5, 1), (6, 1), (9, 4), (2, 4)], fill=INK)
        d.rectangle([5, 4, 6, 7], fill=INK)
        d.rectangle([2, 9, 9, 9], fill=INK)
    elif k == 2:                                            # 逆に：左への矢印
        d.polygon([(1, 5), (5, 1), (5, 9)], fill=INK)
        d.rectangle([5, 4, 10, 6], fill=INK)
    elif k == 3:                                            # 上下を返す：線をはさんだ 2 つの三角
        d.polygon([(2, 3), (9, 3), (6, 0), (5, 0)], fill=INK)
        d.rectangle([1, 5, 10, 5], fill=INK)
        d.polygon([(2, 7), (9, 7), (6, 10), (5, 10)], outline=INK)
    else:                                                   # 3 度上：重ねた 2 つの音
        d.rectangle([4, 1, 9, 3], fill=INK)
        d.rectangle([2, 6, 7, 8], fill=INK)
        d.line([(9, 3), (9, 9)], fill=INK)
    return p.im


def star(r, c):
    import math
    p = Pic(2 * r + 6, 2 * r + 6)
    m, pts = r + 3, []
    for j in range(16):
        a, q = 0.2 + j * math.pi / 8, r if j % 2 == 0 else r * 0.5
        pts.append((m + q * math.cos(a), m + q * math.sin(a)))
    p.d.polygon(pts, fill=c, outline=INK)
    return p.im


def roll(o, info):
    b = Bank("roll")
    for g, view in ((0, "back"), (1, "front")):             # 下の人は奥を、上の人は手前を向く
        for k, pose in enumerate("ABCDEFG"):
            im, _ = trooper.sprite(pose, view, g, MAN)
            b.add(f"MAN{g}{k}", remap(im), im.width / 2, im.height - 1, 2)
    im, _ = trooper.sprite("E", "front", 0, MAN)
    b.add("SHADOW", im.point(lambda v: 255 if v == 255 else 3), im.width / 2, im.height - 1, 2, glow=True)
    for g in (0, 1):
        m = remap(trooper.monster(30, *((8, 9, 10), (12, 13, 14))[g])[0])
        b.add(f"MONSTER{g}", m, m.width / 2, m.height - 1, 1)
        for n in ("ok", "good", "miss", "fire"):
            im, k = trooper.face(g, n, 12)
            p = Pic(16, 13, INK)
            p.im.paste(remap(im), ((16 - im.width) // 2, 13 - im.height), k)
            b.add(f"FACE{g}{n.upper()}", p.im, 0, 0, 1, solid=True)
    for n, sc in (("GOOD", 1), ("LATE", 1), ("MISS", 2), ("WRONG", 1)):
        t = text_pic(n, INK, sc, WH)
        b.add(n, t, t.width / 2, t.height / 2, 1)
    b.add("STAR0", star(9, WH), 12, 12, 1)
    b.add("STAR1", star(6, YL), 9, 9, 1)
    for k in range(5):
        for on in (0, 1):
            b.add(f"ICON{k}{on}", icon(k, on), 0, 0, 1, solid=True)
    old, S.REGIONS = S.REGIONS, ((AT, ROWS),)
    try:
        info["roll"] = o.bank("R5", b, background())
    finally:
        S.REGIONS = old
    o.arr("uint16_t", "r5_seat", [rgb12(c) for s in SEATS for c in s], "[4][3]")
    # 番号 4〜15 の色（8〜10・12〜14 は席の色で上書き）
    pal = {4: (255, 204, 34), 5: (144, 140, 136), 6: (110, 108, 112), 7: (85, 84, 96), VISOR: (0, 153, 238), WH: (255, 255, 255)}
    o.arr("uint16_t", "r5_pal", [rgb12(pal.get(i, (0, 0, 0))) for i in range(4, 16)])
    # 段の色（1〜3）：帯と上の鍵盤、紙が 4 段、下の鍵盤。黒い鍵の列は 3 段、影（3）は 6 段暗い
    lanes = [(0, (15, 15, 14), (5, 5, 6), (11, 11, 11))]
    lanes += [(y, c, tuple(v - 3 for v in c), tuple(v - 6 for v in c)) for y, c in PAPER]
    lanes.append((KB, (15, 15, 14), (5, 5, 6), (11, 11, 11)))
    o.arr("uint8_t", "r5_laney", [q[0] for q in lanes])
    o.arr("uint16_t", "r5_lane", [c[0] << 8 | c[1] << 4 | c[2] for q in lanes for c in q[1:]], f"[{len(lanes)}][3]")
    for n, v in (("KT", KT), ("KB", KB), ("KH", KH), ("Y0", Y0), ("Y1", Y1), ("X0", X0), ("CW", CW), ("NC", NC), ("MAN", MAN), ("ICONX", ICONX),
                 ("ICONW", ICONW), ("NLANE", len(lanes))):
        o.define("R5_" + n, v)


def generate(out_dir, char_rom, verbose=False):
    S.CHAR_ROM = char_rom
    o, info = Out(), {}
    roll(o, info)
    o.h.append("#endif")
    for name, ls in (("roll_data.h", o.h), ("roll_data.c", o.c)):
        t = "\n".join(ls).replace("scene_data.h", "roll_data.h").replace("SCENE_DATA_H", "ROLL_DATA_H").replace("scenes.py が", "scene_roll.py が")
        with open(os.path.join(out_dir, name), "w", encoding="utf-8", newline="\n") as f:
            f.write(t + "\n")
    if verbose:
        print("描く物 %d 語（置き場 %d 行）" % info["roll"])
    return info


if __name__ == "__main__":
    import build
    root = build.find_root()
    generate(sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "build"), build.char_rom(root), True)
