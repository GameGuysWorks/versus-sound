#!/usr/bin/env python3
"""共同開発者に渡す zip を作る：コミットしたファイルの全部と runtime/（組んだもの、ROM、SNN の重み）。

    py tools/pack.py [--no-snn] [--dirty]      build/pack/versus-sound-<日付>-<版>.zip

--no-snn は SNN の重みを入れない（受け取った人は曲の表で鳴らす）。--dirty はコミットしていない直しがあっても作る。
解いて start.bat で動く（Python と numpy が要る）。GitHub から取った人は tools/runtime.py unpack でこの zip から runtime だけを取り出す。
"""
import os
import subprocess
import sys
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import runtime  # noqa: E402


def git(*a):
    return subprocess.run(["git", "-C", ROOT, "-c", "core.quotepath=off", *a], capture_output=True, check=True).stdout.decode("utf-8")


def main():
    dirty = git("status", "--porcelain").strip()
    if dirty and "--dirty" not in sys.argv:
        sys.exit("コミットしていない直しがある（--dirty で構わず作る）：\n" + dirty)
    if runtime.missing(True):
        sys.exit("runtime/ が足りない：" + "、".join(runtime.missing(True)))
    runtime.write_index()
    skip = "--no-snn" in sys.argv
    name = f"versus-sound-{time.strftime('%Y%m%d')}-{git('rev-parse', '--short=7', 'HEAD').strip()}" + ("-dirty" if dirty else "")
    out = os.path.join(ROOT, "build", "pack", name + ".zip")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    fs = git("ls-files").splitlines()
    fs += ["runtime/" + n for n in [*runtime.FILES, "index.json"]
           if os.path.isfile(os.path.join(ROOT, "runtime", n)) and not (skip and n.startswith("model/"))]
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        for f in fs:
            z.write(os.path.join(ROOT, *f.split("/")), f"{name}/{f}")
    print(f"作った：build/pack/{name}.zip（{os.path.getsize(out) / 1e6:.1f} MB、{len(fs)} 個）" + ("" if skip else "。SNN の重みを含む：渡す相手を確かめる"))


if __name__ == "__main__":
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    main()
