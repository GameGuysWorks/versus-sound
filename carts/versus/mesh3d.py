#!/usr/bin/env python3
"""3D の画の型（views3d.c の走る道）の機械の形の表を build/mesh3d.h に書く（build.py が呼ぶ）。
対決の化身は箱を骨から組むので、表は要らない（views3d.c の d_build）。

座標は x 右、y 上、z 奥（カメラは −z の側から +z を見る）。値は世界の単位の 16 倍（Q4）の整数。
面は外から見て、(v1−v0)×(v2−v0) が外を向く順に並べ直す。この順なら、画面（y は下向き）の 2 次元の外積
(x1−x0)(y2−y0)−(y1−y0)(x2−x0) が正のとき、面はカメラの方を向いている（views3d.c の p_visible）。
陰の段（0 明るい、1 中、2 暗い）は、光の向き LIGHT と外向きの法線の内積から決める（動かない形だけ）。
形と大きさと光は [P]（docs の見本：走る道と対決の 2 回目の見本と同じ形）。
"""

import math
import os

LIGHT = (-0.35, 0.85, -0.4)        # 上と後ろから（走る道の車）


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def dot(a, b):
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]


def unit(a):
    n = math.sqrt(dot(a, a)) or 1.0
    return (a[0] / n, a[1] / n, a[2] / n)


def orient(verts, faces, center=None):
    """面ごとに、法線が中心から外を向く順に並べ直す。(面, 外向きの単位法線) の列"""
    if center is None:
        n = len(verts)
        center = tuple(sum(v[i] for v in verts) / n for i in range(3))
    out = []
    for f in faces:
        p = [verts[i] for i in f]
        nrm = cross(sub(p[1], p[0]), sub(p[2], p[0]))
        mid = tuple(sum(q[i] for q in p) / len(p) for i in range(3))
        if dot(nrm, sub(mid, center)) < 0:
            f = tuple(reversed(f))
            nrm = (-nrm[0], -nrm[1], -nrm[2])
        out.append((tuple(f), unit(nrm)))
    return out


def shade(nrm, light=LIGHT, th=(0.3, -0.3)):
    d = dot(nrm, unit(light))
    return 0 if d > th[0] else 1 if d > th[1] else 2


def q4(v, s=1.0):
    return tuple(int(round(c * s * 16)) for c in v)


# ---------------------------------------------------------------- 走る道の車（後ろから見る。1.45 倍）
VEH_S = 1.45


def vehicle():
    parts = []
    body = [(-2.0, 0.6, 0), (2.0, 0.6, 0), (-1.3, 2.3, 0.4), (1.3, 2.3, 0.4), (0, 0.8, 9.5), (0, 1.6, 8.0)]
    parts.append(("body", body, [(0, 1, 3, 2), (0, 2, 5, 4), (1, 3, 5, 4), (2, 3, 5), (0, 1, 4)], None))
    for sx in (-1, 1):
        cx, cy = 2.45 * sx, 1.05
        pod = []
        for z, h in ((-0.4, 0.85), (5.5, 0.6)):
            pod += [(cx - h, cy - h, z), (cx + h, cy - h, z), (cx + h, cy + h, z), (cx - h, cy + h, z)]
        parts.append(("pod", pod, [(0, 1, 2, 3), (4, 5, 6, 7), (0, 1, 5, 4), (1, 2, 6, 5), (2, 3, 7, 6),
                                   (3, 0, 4, 7)], None))
    cab = [(-0.9, 2.35, 1.6), (0.9, 2.35, 1.6), (0.6, 1.9, 5.2), (-0.6, 1.9, 5.2), (0, 2.9, 2.6)]
    parts.append(("cab", cab, [(0, 1, 4), (1, 2, 4), (2, 3, 4), (3, 0, 4), (0, 1, 2, 3)], None))
    verts, faces = [], []
    for kind, pv, pf, _ in parts:
        base = len(verts)
        verts += pv
        for k, (f, nrm) in enumerate(orient(pv, pf)):
            # 操縦席と、推進器の後ろの面（噴射口）は光の色（3）
            sh = 3 if kind == "cab" or (kind == "pod" and k == 0) else shade(nrm)
            faces.append((tuple(base + i for i in f), sh, 0))
    # 尾の鰭：薄い板 1 枚（両面。陰は中）
    base = len(verts)
    verts += [(0, 2.3, 0.2), (0, 4.0, -0.4), (0, 2.4, 3.0)]
    faces.append(((base, base + 1, base + 2), 1, 1))
    return [q4(v, VEH_S) for v in verts], faces


def c_faces(name, faces):
    """struct m3face の表。flags の bit 0 は両面"""
    lines = [f"static const struct m3face {name}[{len(faces)}] = {{"]
    for f, sh, fl in faces:
        vs = ", ".join(str(i) for i in f) + "".join(", 0" for _ in range(5 - len(f)))
        lines.append(f"    {{{len(f)}, {sh}, {fl}, {{{vs}}}}},")
    lines.append("};")
    return lines


def c_verts(name, verts):
    lines = [f"static const int16_t {name}[{3 * len(verts)}] = {{"]
    for i in range(0, len(verts), 4):
        lines.append("    " + " ".join(f"{x}, {y}, {z}," for x, y, z in verts[i:i + 4]))
    lines.append("};")
    return lines


def generate(outdir):
    out = ["/* mesh3d.py が作った。手で直さない。 */", "#ifndef MESH3D_H", "#define MESH3D_H", "",
           "struct m3face {", "    uint8_t n, shade, flags;", "    uint8_t v[5];", "};", ""]
    vv, vf = vehicle()
    out += [f"#define VEH_NV {len(vv)}U", f"#define VEH_NF {len(vf)}U"]
    out += c_verts("veh_v", vv) + c_faces("veh_f", vf) + [""]
    out += ["#endif"]
    with open(os.path.join(outdir, "mesh3d.h"), "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(out) + "\n")


if __name__ == "__main__":
    generate(os.path.join(os.path.dirname(os.path.abspath(__file__)), "build"))
