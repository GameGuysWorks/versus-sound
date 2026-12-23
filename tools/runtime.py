#!/usr/bin/env python3
"""runtime/（動かすのに要る、組んだもの）をそろえる。

    py tools/runtime.py                 足りないものを言う
    py tools/runtime.py collect         隣のリポジトリ（ingame-emulation・fc85・midi-seqgen）から集める（元の作り手の機械で）
    py tools/runtime.py unpack <zip>    もらった包みの runtime を取り出す

runtime/ は git に入れない（組んだもの、ROM、SNN の学ばせた重み）。共同開発者には tools/pack.py の zip で渡す。
"""
import hashlib
import json
import os
import shutil
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RT = os.path.join(ROOT, "runtime")
NEAR = os.path.dirname(ROOT)
MAIN = os.environ.get("INGAME_DIR") or os.path.join(NEAR, "ingame-emulation")
FC85 = os.environ.get("FC85_DIR") or os.path.join(NEAR, "fc85")
SNN = os.environ.get("SNN_DIR") or os.path.join(NEAR, "midi-seqgen")

# 置く名前 → (元, 要るか, 何か)
FILES = {
    "fc85emu.dll": (os.path.join(MAIN, "build", "fc85-target", "release", "fc85emu.dll"), True, "fc85 のエミュレータ（MIT）"),
    "fc85host.dll": (None, True, "この作品の音のホスト（host/build.py で組む）"),
    "boot.bin": (os.path.join(FC85, "firmware", "boot", "build", "boot.bin"), True, "fc85 の Boot ROM（MIT）"),
    "char.bin": (os.path.join(MAIN, "build", "charrom", "char.bin"), True, "文字 ROM（carts/charrom で組んだもの）"),
    "versus.bin": (os.path.join(MAIN, "carts", "versus", "build", "rom.bin"), True, "対戦のカートリッジ（carts/versus）"),
    "perform.bin": (os.path.join(MAIN, "carts", "perform", "build", "rom.bin"), False, "演奏のカートリッジ（carts/perform。--wide で使う）"),
    "mix.seq": (os.path.join(MAIN, "carts", "perform", "build", "mix.seq"), False, "曲の表（carts/perform/mix.py。SNN がないとき）"),
    "LICENSE-fc85.txt": (os.path.join(FC85, "LICENSE"), False, "fc85 の MIT の表示"),
    "model/snn_np.npz": (os.path.join(SNN, "build", "model", "snn_np.npz"), False, "SNN の重み（midi-seqgen）"),
    "model/synth_head.npz": (os.path.join(SNN, "build", "model", "synth_head.npz"), False, "SNN のジャンルの太鼓の重み"),
    "model/synth_voice.npz": (os.path.join(SNN, "build", "model", "synth_voice.npz"), False, "SNN のベース・リードの重み"),
}


def missing(needed_only=False):
    return [n for n, (_, need, _w) in FILES.items() if (need or not needed_only) and not os.path.isfile(os.path.join(RT, n))]


def sha(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def collect():
    for name, (src, _need, what) in FILES.items():
        to = os.path.join(RT, name)
        if src and os.path.isfile(src):
            os.makedirs(os.path.dirname(to), exist_ok=True)
            shutil.copyfile(src, to)
        elif src:
            print(f"  元がない：{name}（{what}）")
    write_index()


def write_index():
    idx = {n: {"sha256": sha(os.path.join(RT, n)), "what": FILES[n][2]} for n in FILES if os.path.isfile(os.path.join(RT, n))}
    with open(os.path.join(RT, "index.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(idx, f, ensure_ascii=False, indent=1)
        f.write("\n")


def unpack(path):
    with zipfile.ZipFile(path) as z:
        for i in z.infolist():
            parts = i.filename.split("/")
            if i.is_dir() or "runtime" not in parts:
                continue
            rel = parts[parts.index("runtime") + 1:]
            if not rel or any(p in ("", ".", "..") or ":" in p or "\\" in p for p in rel):
                continue
            to = os.path.join(RT, *rel)
            os.makedirs(os.path.dirname(to), exist_ok=True)
            with z.open(i) as r, open(to, "wb") as w:
                shutil.copyfileobj(r, w)


def main():
    a = sys.argv[1:]
    if a[:1] == ["collect"]:
        collect()
    elif a[:1] == ["unpack"] and len(a) == 2:
        unpack(a[1])
    elif a:
        sys.exit(__doc__)
    m = missing()
    for n in FILES:
        print(("  ない  " if n in m else "  ある  ") + n + "  " + FILES[n][2])
    if missing(True):
        sys.exit("足りない：もらった zip を py tools/runtime.py unpack <zip> で取り出す（README の「はじめに」）")


if __name__ == "__main__":
    main()
