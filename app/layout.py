"""音の卓の配置：MIDI コントローラのどの口（つまみ・フェーダー・ボタン）に、どの役を置くか（1 つの配置が 1 つの JSON）。

役は、台本の `ctl`・`led` と SNN の割り当て（desk-lcxl.json）が使う番号（`cc 13`、`note 41` など。Launch Control XL の factory template 8 の番号から
始まったので、今の本番の配置 xl.json では、口の番号と役の番号が同じ）。配置を替えても、台本と SNN の割り当ては直さなくてよい。

    py app/layout.py                    配置の一覧と誤り
    py app/layout.py xl-2               表と、今の本番（xl）から替わった所（提案メモに貼れる）

controls の 1 行が 1 つの口：
    in     口から来る便り：`cc 13`・`note 41`。チャンネルを決めるなら `cc 13 ch 3`（1〜16。書かなければどれでも）
    kind   knob（つまみ）・fader（フェーダー）・pad（ボタン）
    at     [列, 段]。画面で並べる場所（1 から）
    do     役。空なら何もしない
    name   画面に出す名前（書かなければ役の名前）
    range  [下, 上]：口の 0〜127 を、役のこの幅に縮める。上下を逆に書くと、逆に回る（既定 0・127）
    toggle true：ボタンを押すたびに入れ切り（既定は押している間だけ）
    rel    端のないつまみ（回した分だけを送るもの）：twos（1 と 127）・64（65 と 63）・sign（1 と 65）
    speed  rel のとき、1 目盛りで進む量（既定 2）
ほかは title・about・device（この文字を名前に含む装置を開いたら、この配置にする）・columns（列の見出し）・fixed（本番の配置。画面からは上書き
しない）・lights（光らせ方：xl ＝ Launch Control XL の色、[消, 薄, 中, 明] ＝ ボタンの口へ返す値、なし ＝ 光らせない）。

本体（UZDoom の舞台）も同じファイルを読む。計算（Player）は engine/src/fc85/fc85_desklayout.h と同じ [P]（DR-048）。
"""
import json
import os
import re
import sys

KINDS = ("knob", "fader", "pad")
RELS = ("twos", "64", "sign")
KIND_JA = {"knob": "つまみ", "fader": "フェーダー", "pad": "ボタン"}
MUST = {"cc 107": "次の章へ", "cc 104": "全部戻す"}     # ないと上演で困る役
KEYS = ("in", "kind", "at", "do", "name", "range", "toggle", "rel", "speed")


def parse_in(s):
    """`cc 13 ch 3` → ("cc", 13, 3)。チャンネルなしは 0。読めなければ None。"""
    m = re.fullmatch(r"(cc|note) (\d+)(?: ch (\d+))?", str(s or "").strip())
    if not m or int(m[2]) > 127 or m[3] and not 1 <= int(m[3]) <= 16:
        return None
    return m[1], int(m[2]), int(m[3] or 0)


def parse_do(s):
    p = parse_in(s)
    return (p[0], p[1]) if p and not p[2] else None


def load(path):
    with open(path, encoding="utf-8") as f:
        d = json.load(f)
    d.setdefault("controls", [])
    return d


def dump(d):
    """1 つの口を 1 行に（差分が読めるように）。"""
    rows = [json.dumps({k: c[k] for k in KEYS if c.get(k) not in (None, "", False) or k == "do"}, ensure_ascii=False) for c in d["controls"]]
    head = [f" {json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}," for k, v in d.items() if k != "controls" and v not in (None, "")]
    return "{\n" + "\n".join(head) + '\n "controls": [\n  ' + ",\n  ".join(rows) + "\n ]\n}\n"


def check(d, roles):
    """(誤り, 気をつけること)。roles は役の番号の集まり（空なら役は見ない）。"""
    bad, warn, seen, used = [], [], {}, {}
    for i, c in enumerate(d["controls"], 1):
        at = f"{i} 番目の口（{c.get('in', '')}）"
        p = parse_in(c.get("in"))
        if not p:
            bad.append(f"{at}：in は `cc 番号`・`note 番号`（後ろに `ch 1〜16`）")
        elif p in seen:
            bad.append(f"{at}：{seen[p]} 番目と同じ口")
        else:
            seen[p] = i
        if c.get("kind") not in KINDS:
            bad.append(f"{at}：kind は knob・fader・pad")
        a = c.get("at")
        if not (isinstance(a, list) and len(a) == 2 and all(isinstance(x, int) and 1 <= x <= 64 for x in a)):
            bad.append(f"{at}：at は [列, 段]（1〜64）")
        r = c.get("range", [0, 127])
        if not (isinstance(r, list) and len(r) == 2 and all(isinstance(x, int) and 0 <= x <= 127 for x in r) and r[0] != r[1]):
            bad.append(f"{at}：range は [下, 上]（0〜127）")
        if c.get("rel") and c["rel"] not in RELS:
            bad.append(f"{at}：rel は twos・64・sign")
        if not isinstance(c.get("speed", 2), int) or not 1 <= c.get("speed", 2) <= 32:
            bad.append(f"{at}：speed は 1〜32")
        if c.get("do"):
            if not parse_do(c["do"]):
                bad.append(f"{at}：do は `cc 番号`・`note 番号`")
            elif roles and c["do"] not in roles:
                bad.append(f"{at}：その役がない：{c['do']}")
            else:
                used.setdefault(c["do"], []).append(i)
    li = d.get("lights")
    if li not in (None, "xl") and not (isinstance(li, list) and len(li) == 4 and all(isinstance(x, int) and 0 <= x <= 127 for x in li)):
        bad.append("lights は xl か [消, 薄, 中, 明]")
    warn += [f"「{t}」（{k}）がどの口にもない" for k, t in MUST.items() if k not in used]
    warn += [f"同じ役が {len(v)} つの口にある：{k}" for k, v in used.items() if len(v) > 1]
    return bad, warn


class Player:
    """口の便りを役の便りに替える。誤りのある口は使わない。"""

    def __init__(self, d):
        self.rows, self.at = [], {}
        for c in d["controls"]:
            i, o = parse_in(c.get("in")), parse_do(c.get("do"))
            r = c.get("range") or [0, 127]
            self.rows.append({"in": i, "do": o, "pad": c.get("kind") == "pad", "lo": r[0], "hi": r[1], "toggle": bool(c.get("toggle")),
                              "rel": c.get("rel"), "speed": c.get("speed", 2), "on": False})
            if i:
                self.at.setdefault(i, len(self.rows) - 1)

    def find(self, kind, num, chan):
        k = self.at.get((kind, num, chan))
        return self.at.get((kind, num, 0)) if k is None else k

    def out(self, i, v, now, web=False):
        """i 番目の口に値 v が来た → (種類, 番号, 値)。何も送らないなら None。now は役の今の値。web は画面の口（いつも絶対の値）。"""
        c = self.rows[i]
        if not c["do"]:
            return None
        kind, num = c["do"]
        if c["pad"] or kind == "note":
            on = v > 0 if c["in"] and c["in"][0] == "note" else v >= 64
            was, c["on"] = c["on"], on
            if on == was:
                return None
            if c["toggle"]:
                return (kind, num, c["lo"] if now == c["hi"] else c["hi"]) if on else None
            return kind, num, c["hi"] if on else c["lo"]
        if c["rel"] and not web:
            d = v - 64 if c["rel"] == "64" else v if v < 64 else v - 128 if c["rel"] == "twos" else 64 - v
            a, b = sorted((c["lo"], c["hi"]))
            x = min(b, max(a, now + d * c["speed"] * (1 if c["lo"] < c["hi"] else -1)))
            return (kind, num, x) if x != now else None
        return kind, num, int(c["lo"] + (c["hi"] - c["lo"]) * v / 127 + 0.5)


def label(c, names):
    n = names.get(c.get("do") or "", [""])[0]
    return c.get("name") or n or c.get("do") or "—"


def table(d, names):
    """列ごとに、上から順の表（Markdown）。"""
    cols = {}
    for c in sorted(d["controls"], key=lambda c: c["at"]):
        cols.setdefault(c["at"][0], []).append(c)
    heads = d.get("columns") or []
    out = ["| 列 | 口（上から） |", "|---|---|"]
    for k, cs in cols.items():
        t = heads[k - 1] if k <= len(heads) else ""
        out.append(f"| {k}{' ' + t if t else ''} | " + "、".join(f"{label(c, names)}{'（' + KIND_JA[c['kind']] + '）' if c['kind'] != 'knob' else ''}" for c in cs) + " |")
    return "\n".join(out)


def changes(old, new, names):
    """役ごとに、どこからどこへ動いたか。"""
    def where(d):
        w = {}
        for c in d["controls"]:
            if c.get("do"):
                w.setdefault(c["do"], []).append(f"{c['at'][0]} 列目の {c['at'][1]} 段目（{KIND_JA[c['kind']]}）" + "".join(
                    f"、{k} {c[k]}" for k in ("range", "toggle", "rel") if c.get(k)))
        return w
    a, b, out = where(old), where(new), []
    for k in dict.fromkeys([*a, *b]):
        x, y = "・".join(a.get(k, [])) or "なし", "・".join(b.get(k, [])) or "なし"
        if x != y:
            out.append(f"- {names.get(k, [k])[0]}（{k}）：{x} → {y}")
    return out


def main():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import cues
    show = os.path.join(here, "show")
    roles, names = role_list(cues.load(os.path.join(show, "cues.txt")), os.path.join(show, "desk-lcxl.json"), os.path.join(show, "desk-names.json"))
    folder = os.path.join(show, "layouts")
    if len(sys.argv) > 1:
        d = load(os.path.join(folder, sys.argv[1].removesuffix(".json") + ".json"))
        print(f"**{d.get('title', '')}**（{d.get('device', '')}）\n\n{table(d, names)}\n")
        ch = changes(load(os.path.join(folder, "xl.json")), d, names)
        print("今の本番から替わった所：\n\n" + "\n".join(ch) if ch else "今の本番と同じ")
        bad, warn = check(d, names)
        print("\n".join(["", *("誤り：" + x for x in bad), *("注意：" + x for x in warn)]))
        return 1 if bad else 0
    n = 0
    for f in sorted(os.listdir(folder)):
        d = load(os.path.join(folder, f))
        bad, warn = check(d, names)
        n += len(bad)
        print(f"{f[:-5]:12s} {d.get('title', '')}（口 {len(d['controls'])}、誤り {len(bad)}）")
        print("".join(f"  誤り：{x}\n" for x in bad) + "".join(f"  注意：{x}\n" for x in warn), end="")
    return 1 if n else 0


def role_list(cues, live_map, names_path):
    """役の一覧：([{fn, name, tip, group, cls, btn}], {fn: [名前, 説明]})。台本の ctl と SNN の割り当てにあるもの。名前のないものは「ほか」。"""
    with open(live_map, encoding="utf-8") as f:
        live = json.load(f)
    with open(names_path, encoding="utf-8") as f:
        text = json.load(f)
    acts = {}
    for k, n, act in cues.ctl:
        acts.setdefault(f"{'note' if k == 'note' else 'cc'} {n}", (k != "knob", act))
    for k in ("cc", "note"):
        for n, what in live[k].items():
            acts.setdefault(f"{k} {n}", (k == "note", "SNN：" + what))
    names = {f"{k} {n}": v for k in ("cc", "note") for n, v in text[k].items()}
    out, seen = [], set()
    for title, cls, fns in [*text["groups"], ["ほか", "", [x for x in acts]]]:
        for fn in fns:
            if fn in acts and fn not in seen:
                seen.add(fn)
                nm = names.setdefault(fn, [acts[fn][1], ""])
                out.append({"fn": fn, "name": nm[0], "tip": nm[1], "group": title, "cls": cls, "btn": acts[fn][0]})
    return out, {r["fn"]: names[r["fn"]] for r in out}


if __name__ == "__main__":
    for s in (sys.stdout, sys.stderr):
        s.reconfigure(encoding="utf-8")
    sys.exit(main())
