"""共同開発者に渡す zip を作る：コミットしたファイルの全部と runtime/（組んだもの、ROM、SNN の重み）。

    py tools/pack.py [--no-snn] [--dirty] [--release]      build/pack/versus-sound-<日付>-<版>.zip

--no-snn は SNN の重みを入れない（受け取った人は曲の表で鳴らす）。--dirty はコミットしていない直しがあっても作る。
解いて start.bat で動く（Python と numpy が要る）。git で取った人は tools/runtime.py fetch で、リリースの zip から runtime だけを取り出す。

--release は、作った zip を GitHub のリリースに上げる（gh。push 済みのコミットだけ。タグは zip と同じ名前、落とす名前は
いつも versus-sound.zip）。書けるアカウントのトークンを環境変数 GH_TOKEN で渡してもよい。上げるのは人に聞いてから。
"""
import os
import shutil
import subprocess
import sys
import time
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import runtime  # noqa: E402

NOTES = """fc85 2 台の上演の、音だけのプロジェクト。`versus-sound.zip` を解いて `start.bat` を開くと、ブラウザに卓が出る。

要るもの：Windows 10・11（64 bit）、Python 3.10 以上、numpy（なければ `start.bat` が入れるか聞く）。

zip には、組んだもの（fc85 のエミュレータ、音のホスト、ROM）と SNN の重みが入っている。許諾の表示は `LICENSE-fc85.txt` と
`CREDITS-snn.md`。下の Source code には組んだものが入っていない。

上演の流れと、1 人でする練習の手引き：[docs/show.md](https://github.com/GameGuysWorks/versus-sound/blob/master/docs/show.md)、
[docs/practice.md](https://github.com/GameGuysWorks/versus-sound/blob/master/docs/practice.md)（zip の `docs/` にも同じ物がある）。
"""


def git(*a):
    return subprocess.run(["git", "-C", ROOT, "-c", "core.quotepath=off", *a], capture_output=True, check=True).stdout.decode("utf-8")


def release(out, name):
    """落とす道がいつも同じになるように、名前を versus-sound.zip にして上げる。"""
    head = git("rev-parse", "HEAD").strip()
    git("fetch", "origin")
    if not git("branch", "-r", "--contains", head).strip():
        sys.exit("今のコミットが origin にない。push してから --release")
    asset = os.path.join(os.path.dirname(out), "versus-sound.zip")
    shutil.copyfile(out, asset)
    repo = "/".join(runtime.URL.split("/")[3:5])
    try:
        subprocess.run(["gh", "release", "create", name, asset, "--repo", repo, "--target", head, "--title", name, "--notes", NOTES], check=True)
    finally:
        os.remove(asset)


def main():
    dirty = git("status", "--porcelain").strip()
    if dirty and "--dirty" not in sys.argv:
        sys.exit("コミットしていない直しがある（--dirty で構わず作る）：\n" + dirty)
    if runtime.missing(True):
        sys.exit("runtime/ が足りない：" + "、".join(runtime.missing(True)))
    runtime.write_index()
    bad = runtime.leaks()
    if bad:
        sys.exit("この機械の道が残っている（py tools/runtime.py collect で消える）：" + "、".join(bad))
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

    if "--release" in sys.argv:
        if dirty or skip:
            sys.exit("--dirty・--no-snn の zip は上げない")
        release(out, name)


if __name__ == "__main__":
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    main()
