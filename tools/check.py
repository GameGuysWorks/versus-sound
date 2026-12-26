"""渡す前の確かめ：構文、JSON、台本、卓の配置、2 つの章の書き出し（鳴るか、遅れた音符がないか）。

    py tools/check.py            全部（約 20 秒）
    py tools/check.py --quick    書き出しなし（1 秒）
"""
import ast
import json
import os
import re
import subprocess
import sys
import tempfile
import wave

sys.dont_write_bytecode = True
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "app"))
SKIP = {"build", "runtime", "takes", ".git", "__pycache__"}
RENDERS = [("c1", "snn"), ("c4", "table")]


def layouts(cues):
    """卓の配置（show/layouts）の誤りと、例題（本体の舞台の計算と同じ答えになるか）"""
    import layout
    show = os.path.join(ROOT, "show")
    _roles, names = layout.role_list(cues, os.path.join(show, "desk-lcxl.json"), os.path.join(show, "desk-names.json"))
    bad, n = [], 0
    for f in sorted(os.listdir(os.path.join(show, "layouts"))):
        d = layout.load(os.path.join(show, "layouts", f))
        n += 1
        bad += [f"show/layouts/{f}：{x}" for x in layout.check(d, names)[0]]
        if layout.dump(d) != open(os.path.join(show, "layouts", f), encoding="utf-8").read():
            print(f"  注意：show/layouts/{f} は、画面で残すと書き方（空白や並び）が変わる")
    with open(os.path.join(ROOT, "tools", "layout-cases.json"), encoding="utf-8") as fh:
        c = json.load(fh)
    p, now = layout.Player(c["layout"]), {}
    for k, (msg, want) in enumerate(c["steps"], 1):
        see = msg.startswith("see ")
        st, n1, v = bytes.fromhex(msg.removeprefix("see "))
        kind, v = {0xB0: "cc", 0x90: "note", 0x80: "note"}.get(st & 0xF0), 0 if st & 0xF0 == 0x80 else v
        if see:
            now[(kind, n1)] = v
            continue
        i = p.find(kind, n1, (st & 15) + 1)
        r = None if i is None else p.out(i, v, now.get(p.rows[i]["do"], 0))
        got = ""
        if r:
            now[r[:2]] = r[2]
            got = bytes([0xBF if r[0] == "cc" else 0x9F if r[2] else 0x8F, r[1], r[2]]).hex(" ").upper()
        if got != want:
            bad.append(f"卓の配置の例題 {k}（{msg}）：{got or 'なし'}（正解 {want or 'なし'}）")
    print(f"卓の配置 {n}、例題 {len(c['steps'])}")
    return bad


def main():
    bad = []
    for d, ds, fs in os.walk(ROOT):
        ds[:] = [x for x in ds if x not in SKIP]
        for f in fs:
            p = os.path.join(d, f)
            rel = os.path.relpath(p, ROOT)
            if not f.endswith((".py", ".json", ".txt", ".md", ".js", ".c", ".h", ".cpp")):
                continue
            try:
                t = open(p, encoding="utf-8").read()
                if f.endswith(".py"):
                    ast.parse(t)
                elif f.endswith(".json"):
                    json.loads(t)
            except (SyntaxError, ValueError) as x:
                bad.append(f"{rel}：{x}")
                continue
            if re.search(r"(?i)\b[a-z]:[\\/]+(users|work|home)[\\/]", t):
                bad.append(f"{rel}：この機械だけの道が書いてある")
    import cues
    c = cues.load(os.path.join(ROOT, "show", "cues.txt"))
    bad += [f"show/cues.txt {ln} 行：{m}" for ln, m in c.errors]
    print(f"台本：場面 {len(c.scenes)}、線 {len(c.wires)}、つまみの線 {len(c.dials)}、ベンドの型 {len(c.pats)}、誤り {len(c.errors)}")
    bad += layouts(c)
    import docfig
    old = docfig.check()
    for x in old:
        print(f"  注意：{x}")
    print("上演の流れの図と表：" + (f"台本と違う所 {len(old)}" if old else "台本のとおり"))
    if "--quick" not in sys.argv:
        with tempfile.TemporaryDirectory() as tmp:
            ps = []
            for ch, src in RENDERS:
                out = os.path.join(tmp, ch + ".wav")
                ps.append((ch, src, out, subprocess.Popen(
                    [sys.executable, "-B", os.path.join(ROOT, "app", "main.py"), "--render", out, "--chapter", ch, "--source", src, "--seconds", "16"],
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding="utf-8", errors="replace")))
            for ch, src, out, p in ps:
                log = p.communicate()[0]
                if p.returncode or not os.path.isfile(out):
                    bad.append(f"{ch}（{src}）を書き出せない：\n{log}")
                    continue
                with wave.open(out) as w:
                    b = w.readframes(w.getnframes())
                peak = max(abs(x) for x in memoryview(b).cast("h")) if b else 0
                late = int((re.search(r"遅れた音符 (\d+)", log) or [0, 0])[1])
                print(f"{ch}（{src}）：山 {peak}、遅れた音符 {late}")
                if peak < 1000:
                    bad.append(f"{ch}（{src}）が鳴っていない（山 {peak}）")
                if late:
                    bad.append(f"{ch}（{src}）：遅れた音符 {late}")
                bad += [f"{ch}：{x.strip()}" for x in log.splitlines() if "読めない" in x or "舞台の誤り" in x]
    for x in bad:
        print("  " + x)
    print("問題なし" if not bad else f"直す所 {len(bad)}")
    return 1 if bad else 0


if __name__ == "__main__":
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    sys.exit(main())
