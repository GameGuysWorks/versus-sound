/* views3d.c：3D の画の型（README.md §06「画の型」）。10 走る道、11 対決。名前と見立ては仮 [P]。
 *
 * 対決（下の「対決」の節）：夕暮れの鉄の闘技場で、呼ぶ席と返す席の化身（箱の手足の人形）が向き合う。呼ぶ席の打が
 * 形の弾になって飛び、返しの小節で受けると波紋と火花、外すと食らう。化身は姿を 3 段に決めて ACRTC の命令の写しに
 * しておき、毎回は置いて写すだけ（新しい姿は、前の姿を見せたまま何枚かかけて書く）。面は行ごとの AFRCT でなく、
 * 線を折り返してつないだ折れ線 1 本で塗る。
 *
 * 走る道：夜明け前の道を 2 台の機械が走る。前を走るのが呼ぶ席、後ろが返す席。呼ぶ席が打つと、その音の筋（打の
 * 種類 1〜4 が道の 4 つの筋）に結晶を落とす。結晶は道と一緒に 1 小節かけて後ろの機械に流れ着き、返す席が合わせて
 * 打つと割れて、道の色の波が奥へ走る。外すと後ろの機械の色が崩れる。前と後ろは掛け合いごとに入れ替わる。
 *
 * 描き方：
 *  - 空・山・街・道は頁を描くときに一度だけ描く（地）。流れて見えるのは縞の色だけで、HBlank の割込みで道の 4 色を
 *    縞の境の行ごとに替える（道は 1 小節に 96 流れ、縞は 8 ごと）。当たったときの波も色だけ。
 *  - 2 台と結晶は 68000 で透視し（近い機械は頂点ごとに割り、遠い機械は 1 つの倍率）、面を遠い順に、凸の多角形を
 *    行に分けた AFRCT で塗る（ACRTC に塗りつぶしの多角形はない）。同じ幅の行が続けば 1 つの AFRCT にまとめる。
 *  - 2 つの頁を交互に描いて替える（描きかけを見せない）。頁ごとに、前にその頁に描いた所を、地の写し（VRAM の
 *    空き。語番地 57,344 からの 128 行＝画面の行 64〜191）から CPY で戻してから描く。
 *  - 鉄塔と電線は XOR の線（APLL・ALINE を EOR で）。同じ線をもう一度描けば消えるので、地の写しに要らない。
 *    頁ごとに描いた列を覚えておき、次にその頁を描くとき、まず同じ列を流して消す。
 *  - 68000 の 1 段は約 1.3 ms（ラスタ 20 本）で区切り、1 枚を何段かに分けて組む（音の時刻を遅らせない）。
 */
#include <stdint.h>
#include <string.h>

#include "acrtc.h"
#include "bios.h"
#include "fc85.h"
#include "vs.h"
#include "mesh3d.h"

#define WHITE   0xFFFU
#define BLACK   0x000U
#define STORE   57344U                  /* 地の写し：画面の行 ST_Y0〜191（VRAM の空き、8,192 語） */
#define ST_Y0   64
#define BUDGET  20U                     /* 1 段の 68000 の手間（ラスタの本数、約 1.3 ms） */
#define AM      G_AM
#define EOR     ACRTC_OPM_EOR

/* カメラ：目は (0, 9, 0)、水平に +z を見る。焦点 170、地平は行 74。長さは q4（1/16） */
#define CX      128
#define HZ      74
#define EYE     (9 * 16)
#define PF      696320UL                /* 170 × 4096 */
#define ZMIN    64

static unsigned pr_r(int z)
{
    if (z < ZMIN)
        z = ZMIN;
    return divu16(PF, (uint16_t)z);
}
static int pr_x(int x, unsigned r)
{
    return CX + (int)((muls16((int16_t)x, (int16_t)r) + 2048) >> 12);
}
static int pr_y(int y, unsigned r)
{
    return HZ + (int)((muls16((int16_t)(EYE - y), (int16_t)r) + 2048) >> 12);
}

/* ---------------------------------------------------------------- 段の手間 */

static unsigned s_l0;
static unsigned lines(void)
{
    int d = (int)(REG_VIDEO_LINE & 0x1FFU) - (int)s_l0;
    return (unsigned)(d < 0 ? d + 262 : d);
}

static uint16_t s_rng = 0x5EED;
static unsigned rnd(void)
{
    s_rng = (uint16_t)(s_rng * 25173U + 13849U);
    return s_rng >> 4;
}

/* ---------------------------------------------------------------- 頁ごとの覚え */

#define DB_MAX  16U
#define XB_MAX  640U
struct dbox {
    uint8_t w0, w1, y0, y1;             /* 語の列、行 */
};
struct hud {
    uint8_t ok, a, b;
    uint16_t sc;
};
static struct dbox s_db[2][DB_MAX];     /* 描いた所（次にこの頁を描くとき地の写しから戻す） */
static uint8_t s_dn[2];
static uint8_t s_pok[2];                /* 地が描いてある */
static uint16_t s_xb[2][XB_MAX];        /* 描いた XOR の列（次にこの頁を描くとき同じ列で消す） */
static uint16_t s_xn[2];
static struct hud s_hud[2];
static uint8_t s_pi;                    /* 描いている頁 */
static unsigned s_pg, s_shown;          /* その語番地、見せている頁の語番地 */
static int s_top = ST_Y0;               /* 塗る行のいちばん上 */
static int s_sty = ST_Y0, s_syb = 191;  /* 地の写しの頭の行と、戻す行のいちばん下（型ごと） */

static void dirty(int x0, int y0, int x1, int y1)
{
    if (y0 < s_sty)
        y0 = s_sty;
    if (y1 > s_syb)
        y1 = s_syb;
    if (x0 < 0)
        x0 = 0;
    if (x1 > 255)
        x1 = 255;
    if (x1 < x0 || y1 < y0)
        return;
    unsigned w0 = (unsigned)x0 >> 2, w1 = (unsigned)x1 >> 2;
    struct dbox *b = s_db[s_pi];
    unsigned n = s_dn[s_pi];
    for (unsigned i = 0; i < n; i++, b++)
        if (w0 <= b->w1 + 1U && b->w0 <= w1 + 1U && (unsigned)y0 <= b->y1 + 2U && b->y0 <= (unsigned)y1 + 2U)
            goto merge;
    if (n < DB_MAX) {
        b->w0 = (uint8_t)w0;
        b->w1 = (uint8_t)w1;
        b->y0 = (uint8_t)y0;
        b->y1 = (uint8_t)y1;
        s_dn[s_pi] = (uint8_t)(n + 1U);
        return;
    }
    b--;
merge:
    if (w0 < b->w0)
        b->w0 = (uint8_t)w0;
    if (w1 > b->w1)
        b->w1 = (uint8_t)w1;
    if ((unsigned)y0 < b->y0)
        b->y0 = (uint8_t)y0;
    if ((unsigned)y1 > b->y1)
        b->y1 = (uint8_t)y1;
}

static void restore(void)
{
    const struct dbox *b = s_db[s_pi];
    for (unsigned i = s_dn[s_pi]; i; i--, b++) {
        unsigned off = (unsigned)b->y0 * MW + b->w0;
        g_copy_rect(s_pg + off, STORE + off - (unsigned)s_sty * MW, b->w1 - b->w0 + 1U, b->y1 - b->y0 + 1U);
    }
    s_dn[s_pi] = 0;
}

/* 描ける所のいちばん上の行（ADR の YMAX） */
static void area_top(unsigned y)
{
    uint16_t *p = g_room(2);
    p[0] = ACRTC_WPR | ACRTC_P_ADR_YMAX;
    p[1] = (uint16_t)-(int)y;
    g_end(p + 2);
}

/* 1 枚の頭：この頁に地がなければ見せている頁を写し（1 を返す）、あれば前に描いた所を消す */
static int pg_begin(void)
{
    unsigned pi = s_pi;
    int copied = 0;
    g_reset();
    g_page(s_pg);
    if (!s_pok[pi]) {                   /* この頁に地がない：見せている頁（地だけ）を写す */
        g_copy_rect(s_pg, s_shown, MW, VIEW_ROWS);
        s_pok[pi] = 1;
        s_dn[pi] = 0;
        copied = 1;
    } else {
        if (s_xn[pi]) {                 /* 前に描いた XOR の線を消す */
            unsigned n = s_xn[pi];
            g_color(4);
            uint16_t *p = g_room(n);
            const uint16_t *q = s_xb[pi];
            for (unsigned i = 0; i < n; i++)
                p[i] = q[i];
            g_end(p + n);
        }
        restore();
        area_top(0);                    /* XOR の列が上を 17 行にしたのを戻す（上の帯を描く） */
    }
    s_xn[pi] = 0;
    return copied;
}

/* ---------------------------------------------------------------- 塗る */

static int32_t slope(int dx, int dy)
{
    if (dx < 128 * dy && dx > -128 * dy)
        return (int32_t)divs16((int32_t)dx << 8, (int16_t)dy) << 8;
    return ((int32_t)dx << 16) / dy;
}

/* 傾き d（16.16）で n 行ぶん。ふつうの傾きは 8.8 で割ったものなので 16 bit の掛け算で */
static int32_t adv(int32_t d, int n)
{
    int32_t h = d >> 8;
    if (h >= -32768 && h < 32768 && !(d & 0xFF))
        return muls16((int16_t)h, (int16_t)n) << 8;
    return d * n;
}

/* 塗りの書き先：ふつうは描く列。機械の面は、まず機械ごとの写しに書き（色の命令も）、写しから列へ流す */
static uint16_t *s_out, *s_oend;        /* 写しに書いているときの書き先（0 なら列） */
static uint8_t s_ocol, s_ofull;
static int16_t s_cpx, s_cpy;            /* 写しの CP（ACRTC の座標。y は上へ） */
static uint16_t *s_cwb;                 /* 書いている写しの頭 */
static unsigned s_ckat;                 /* 次の区切りを置く語数 */
static void ck_mark(const uint16_t *p);

static uint16_t *f_room(unsigned n)
{
    if (!s_out)
        return g_room(n);
    if (s_out + n > s_oend) {
        s_ofull = 1;
        return 0;
    }
    return s_out;
}

static void f_end(uint16_t *p)
{
    if (s_out)
        s_out = p;
    else
        g_end(p);
}

static void f_color(unsigned c)
{
    if (!s_out) {
        g_color(c);
        return;
    }
    if (c == s_ocol)
        return;
    uint16_t *p = f_room(4);
    if (!p)
        return;
    uint16_t v = (uint16_t)((c & 15U) * 0x1111U);
    p[0] = ACRTC_WPR | ACRTC_P_CL0;
    p[1] = v;
    p[2] = ACRTC_WPR | ACRTC_P_CL1;
    p[3] = v;
    s_out = p + 4;
    s_ocol = (uint8_t)c;
}

/* 凸の多角形（画面の n 頂点、x と y の組）を行ごとの AFRCT で塗る（今の色）。上の行から下の行の手前まで（隣の
 * 面と行を重ねない）。half なら偶数の行だけ（影）。行は s_top〜191。
 * 2 つの辺がそろって続く区間ごとに、行の環をまわす（68000 の手間は 1 行に約 110 クロック）。AFRCT は左右どちら
 * 向きでも塗るので、左右は入れ替えない。両辺が縦の区間は 1 つの矩形 */
static void fill_poly(const int16_t *xy, unsigned n, unsigned half)
{
    unsigned it = 0;
    int ymin = xy[1], ymax = xy[1];
    for (unsigned i = 1; i < n; i++) {
        int y = xy[2 * i + 1];
        if (y < ymin) {
            ymin = y;
            it = i;
        }
        if (y > ymax)
            ymax = y;
    }
    int ylo = ymin < s_top ? s_top : ymin, yhi = ymax > 192 ? 192 : ymax;
    if (ylo >= yhi)
        return;
    uint16_t *p = f_room(6U * (unsigned)(yhi - ylo));
    if (!p)
        return;
    unsigned ia = it, ib = it, na = 0, nb = 0;
    int ya = ymin, yb = ymin, y = ymin;
    int32_t xa = 0, dxa = 0, xb = 0, dxb = 0;
    while (y < yhi) {
        while (ya <= y) {                   /* 辺 A：番号の増える向き */
            if (++na > n)
                goto done;
            unsigned j = ia + 1U == n ? 0U : ia + 1U;
            int y0 = xy[2 * ia + 1], y1 = xy[2 * j + 1];
            if (y1 > y0) {
                int x0 = xy[2 * ia];
                dxa = slope(xy[2 * j] - x0, y1 - y0);
                xa = ((int32_t)x0 << 16) + 0x8000;
            }
            ya = y1;
            ia = j;
        }
        while (yb <= y) {                   /* 辺 B：番号の減る向き */
            if (++nb > n)
                goto done;
            unsigned j = ib ? ib - 1U : n - 1U;
            int y0 = xy[2 * ib + 1], y1 = xy[2 * j + 1];
            if (y1 > y0) {
                int x0 = xy[2 * ib];
                dxb = slope(xy[2 * j] - x0, y1 - y0);
                xb = ((int32_t)x0 << 16) + 0x8000;
            }
            yb = y1;
            ib = j;
        }
        int ye = ya < yb ? ya : yb;
        if (ye > yhi)
            ye = yhi;
        if (y < ylo) {                      /* 上を切った：切った所まで辺を進める */
            int yt = ye < ylo ? ye : ylo;
            xa += adv(dxa, yt - y);
            xb += adv(dxb, yt - y);
            y = yt;
            continue;
        }
        if (s_out) {                        /* 写し：CP をたどる相対の命令で（流すときは頭の AMOVE だけで位置が決まる） */
            for (; y < ye; y++, xa += dxa, xb += dxb) {
                if (half && (y & 1))
                    continue;
                int l = (int)(xa >> 16), r = (int)(xb >> 16), cy = -y;
                if ((unsigned)(p - s_cwb) >= s_ckat)
                    ck_mark(p);
                p[0] = ACRTC_RMOVE;
                p[1] = (uint16_t)(l - s_cpx);
                p[2] = (uint16_t)(cy - s_cpy);
                p[3] = ACRTC_RFRCT | AM;
                p[4] = (uint16_t)(r - l);
                p[5] = 0;
                p += 6;
                s_cpx = (int16_t)l;         /* 1 行の FRCT の後の CP は、始めの列の 1 つ上の行 */
                s_cpy = (int16_t)(cy + 1);
            }
            continue;
        }
        uint16_t ny = (uint16_t)-y;
        if (!dxa && !dxb && !half) {        /* 両辺が縦 */
            p[0] = ACRTC_AMOVE;
            p[1] = (uint16_t)(xa >> 16);
            p[2] = ny;
            p[3] = ACRTC_AFRCT | AM;
            p[4] = (uint16_t)(xb >> 16);
            p[5] = (uint16_t)(1 - ye);
            p += 6;
            y = ye;
            continue;
        }
        unsigned k = (unsigned)(ye - y);
        if (half) {
            for (; k; k--, y++, ny--, xa += dxa, xb += dxb) {
                if (y & 1)
                    continue;
                p[0] = ACRTC_AMOVE;
                p[1] = (uint16_t)(xa >> 16);
                p[2] = ny;
                p[3] = ACRTC_AFRCT | AM;
                p[4] = (uint16_t)(xb >> 16);
                p[5] = ny;
                p += 6;
            }
            continue;
        }
        y = ye;
        do {
            p[0] = ACRTC_AMOVE;
            p[1] = (uint16_t)(xa >> 16);
            p[2] = ny;
            p[3] = ACRTC_AFRCT | AM;
            p[4] = (uint16_t)(xb >> 16);
            p[5] = ny;
            p += 6;
            ny--;
            xa += dxa;
            xb += dxb;
        } while (--k);
    }
done:
    f_end(p);
}

/* 楕円（影）：偶数の行だけ。256×√(1−(i/16)²) */
static const uint8_t s_ell[17] = {255, 255, 254, 251, 248, 243, 237, 230, 222, 212, 200, 186, 169, 149, 124, 89, 0};
static void fill_ell(int cx, int cy, int rx, int ry)
{
    if (rx < 1 || ry < 1)
        return;
    int y0 = cy - ry, y1 = cy + ry;
    if (y0 < s_top)
        y0 = s_top;
    if (y1 > 191)
        y1 = 191;
    y0 += y0 & 1;
    if (y0 > y1)
        return;
    uint16_t *p = g_room(3U * (unsigned)(y1 - y0 + 2));
    for (int y = y0; y <= y1; y += 2) {
        int d = y - cy;
        unsigned k = divu16((uint32_t)(d < 0 ? -d : d) << 4, (uint16_t)ry);
        int h = (int)(mulu16((uint16_t)rx, s_ell[k > 16U ? 16U : k]) >> 8);
        p[0] = ACRTC_AMOVE;
        p[1] = (uint16_t)(cx - h);
        p[2] = (uint16_t)-y;
        p[3] = ACRTC_AFRCT | AM;
        p[4] = (uint16_t)(cx + h);
        p[5] = (uint16_t)-y;
        p += 6;
    }
    g_end(p);
    dirty(cx - rx, y0, cx + rx, y1);
}

/* ---------------------------------------------------------------- 色 */

static uint16_t s_sky[10][4];           /* 空の 6 行ごとの帯：空、山、街、星・雲・窓 */
static uint16_t s_far[6][4];            /* 遠い道の 3 行ごとの帯：草、道、路肩、白線 */
static uint16_t s_rd[4][2][4];          /* 縞：霞の 4 段×偶奇×（草、道、路肩、白線） */
static uint16_t s_wv[4][4];             /* 波：席ごとに道の色を光の色へ（1〜4 段） */
static uint16_t s_wm[4];                /* 波：白線を白へ */
static uint16_t s_vc[4][4];             /* 機械の色：明るい、体、暗い、光 */
#define C_DARK  0x101U                  /* 鉄塔と影（色 4〜7） */

static uint16_t ramp(const uint16_t *col, const uint8_t *at, unsigned v)
{
    unsigned i = 0;
    while (v > at[i + 1])
        i++;
    unsigned span = at[i + 1] - at[i];
    return lerp12(col[i], col[i + 1], (int)(((v - at[i]) * 16U + span / 2U) / span));
}

static void du_init(void);
COLD void v3_init(void)
{
    static const uint16_t sky[5] = {0x013, 0x125, 0x436, 0xC76, 0xFB7};
    static const uint8_t sky_at[5] = {0, 102, 184, 235, 255};
    static const uint16_t cl[3] = {0x324, 0x757, 0xFA8};
    static const uint8_t cl_at[3] = {0, 153, 255};
    for (unsigned b = 0; b < 10; b++) {
        unsigned v = b * 255U / 9U;
        s_sky[b][0] = ramp(sky, sky_at, v);
        s_sky[b][1] = lerp12(0x436, 0x325, (int)(b * 16U / 9U));
        s_sky[b][2] = lerp12(0x112, 0x001, (int)(b * 16U / 9U));
        s_sky[b][3] = b < 3 ? 0xBBDU : ramp(cl, cl_at, v);
    }
    static const uint16_t g[2] = {0x122, 0x133}, r[2] = {0x334, 0x446}, rb[2] = {0xC34, 0xEEE},
                          mk[2] = {0x334, 0xEED};
    const uint16_t haze = 0x967;
    for (unsigned l = 0; l < 4; l++)
        for (unsigned s = 0; s < 2; s++) {
            int k = (int)(2U * l);
            s_rd[l][s][0] = lerp12(g[s], haze, k);
            s_rd[l][s][1] = lerp12(r[s], haze, k);
            s_rd[l][s][2] = lerp12(rb[s], haze, k);
            s_rd[l][s][3] = lerp12(mk[s], haze, k);
        }
    static const uint8_t fk[6] = {14, 12, 11, 10, 9, 8};
    for (unsigned b = 0; b < 6; b++) {
        s_far[b][0] = lerp12(g[0], haze, fk[b]);
        s_far[b][1] = lerp12(r[0], haze, fk[b]);
        s_far[b][2] = lerp12(0xD89, haze, fk[b]);
        s_far[b][3] = s_far[b][1];
    }
    for (unsigned k = 0; k < 4; k++) {
        uint16_t b = s_seat_pal[k][0], s = s_seat_pal[k][1], a = s_seat_pal[k][2];
        s_vc[k][0] = lerp12(b, WHITE, 7);
        s_vc[k][1] = b;
        s_vc[k][2] = lerp12(s, BLACK, 6);
        s_vc[k][3] = lerp12(a, WHITE, 6);
        for (unsigned l = 0; l < 4; l++)
            s_wv[k][l] = lerp12(0x334, s_vc[k][3], (int)(4U * l + 4U));
    }
    for (unsigned l = 0; l < 4; l++)
        s_wm[l] = lerp12(0x99A, WHITE, (int)(4U * l + 4U));
    du_init();
}

/* ---------------------------------------------------------------- 走る道：様子 */

#define R_SEG   128U                    /* 縞の長さ（q4、8） */
#define BAR_Q4  1536U                   /* 1 小節に流れる道（q4、96） */
#define SLOT_Q4 192U
#define Z_NEAR  (26 * 16)
#define Z_LEAD  (Z_NEAR + (int)BAR_Q4)  /* 122 */
#define Z_FAR   1288                    /* これより遠い行は縞にしない（行 93 より上） */
#define Y_STRP  93
#define PY_SP   1024U                   /* 鉄塔の間（q4、64） */
#define SW_N    24U                     /* 前と後ろの入れ替え（フレーム） */
#define HOVER   14                      /* 機械の浮く高さ（q4） */
#define CRY_Y   42                      /* 結晶の高さ（q4） */

static const int16_t s_lane[4] = {-12 * 16, -4 * 16, 4 * 16, 12 * 16};

struct car {
    uint8_t seat;
    uint8_t sw;                         /* 入れ替えの残りのフレーム */
    int8_t roll;                        /* 傾き（256 で 1 回り） */
    int16_t x, tx, sx;                  /* 横（q4）、行き先、入れ替えの膨らみ */
    int16_t z, z0, z1;
    int16_t bx0, by0, bx1, by1;         /* 描いた外形（崩れの行） */
};
struct cry {
    uint8_t on;                         /* 0 なし、1 流れている、2 割れた・過ぎた */
    uint8_t lane, age;
    uint16_t w;                         /* 道の上の位置（q4。z＝w−流れ） */
};
struct burst {
    uint8_t on, big;
    int16_t x, z;
    uint16_t f0;
};
static struct car s_car[2];
static struct cry s_cry[SLOTS];
static struct burst s_bu[4];
static uint8_t s_bun;
static uint8_t s_lead;                  /* 前を走る機械（0 か 1） */
static uint16_t s_scroll;               /* 道の流れた量（q4、65,536 で 1 回り） */
static uint16_t s_fr;                   /* 様子を進めたフレーム */
static uint16_t s_exch = 0xFFFF;        /* 掛け合いの番号（小節÷2） */
static uint8_t s_vd[SLOTS];             /* 見た判定 */
static uint8_t s_tx;                    /* 字：0 なし、1 GOOD、2 LATE、3 MISS */
static uint16_t s_tx_f0;
static uint8_t s_gl;                    /* 崩れ */
static uint16_t s_gl_f0;
static uint8_t s_bt, s_bnum;            /* 拍の光、小節の中の拍 */

static unsigned caller3(void)
{
    return g_look.seat_a < 4 ? g_look.seat_a : (v_seat & 3U);
}
static unsigned answerer3(void)
{
    unsigned b = g_look.seat_b < 4 ? g_look.seat_b : ((v_seat + 1U) & 3U);
    return b;
}

static unsigned grp(unsigned car)
{
    return car ? 12U : 8U;
}

static int16_t ease_mix(int a, int b, unsigned t, unsigned n)
{
    unsigned u = (t << 8) / n;
    unsigned e = (u * u * (768U - 2U * u)) >> 16;
    return (int16_t)(a + (((b - a) * (int)e) >> 8));
}

static void tb_clear(void);
COLD static void rd_fresh(void)
{
    s_sty = ST_Y0;
    s_syb = 191;
    s_lead = 0;
    for (unsigned k = 0; k < 2; k++) {
        struct car *c = &s_car[k];
        c->seat = (uint8_t)(k ? answerer3() : caller3());
        c->x = c->tx = c->sx = 0;
        c->z = k ? Z_NEAR : Z_LEAD;
        c->sw = 0;
        c->roll = 0;
        c->bx0 = c->bx1 = CX;
        c->by0 = c->by1 = 120;
    }
    for (unsigned s = 0; s < SLOTS; s++) {
        s_cry[s].on = 0;
        s_vd[s] = 0;
    }
    for (unsigned i = 0; i < 4; i++)
        s_bu[i].on = 0;
    s_exch = 0xFFFF;
    s_tx = s_gl = 0;
    s_fr = (uint16_t)bios_frame;
    s_pok[0] = s_pok[1] = 0;
    s_hud[0].ok = s_hud[1].ok = 0;
    tb_clear();
}

static void rd_hit(unsigned s, unsigned v)
{
    struct cry *c = &s_cry[s];
    struct car *n = &s_car[s_lead ^ 1U];
    struct burst *b = &s_bu[s_bun];
    s_bun = (uint8_t)((s_bun + 1U) & 3U);
    b->on = 1;
    b->big = v == J_GOOD;
    b->x = c->on ? s_lane[c->lane] : n->x;
    b->z = c->on == 1 ? (int16_t)(c->w - s_scroll) : (int16_t)Z_NEAR;
    if (b->z < Z_NEAR - 64)
        b->z = Z_NEAR - 64;
    b->f0 = s_fr;
    c->on = 2;
    s_tx = (uint8_t)(v == J_GOOD ? 1U : 2U);
    s_tx_f0 = s_fr;
}

static void rd_update(void)
{
    uint16_t fr = (uint16_t)bios_frame;
    unsigned dt = (uint16_t)(fr - s_fr);
    s_fr = fr;
    if (dt > 8U)
        dt = 8U;
    int run = v_play && v_bar >= 0;
    unsigned ph = game_phase();
    if (run)
        s_scroll = (uint16_t)((unsigned)v_bar * BAR_Q4 + (ph >> 4));
    else
        s_scroll = (uint16_t)(s_scroll + 10U * dt);
    s_bnum = (uint8_t)(run ? (ph >> 8) / 24U : 0xFFU);

    /* 役：前は呼ぶ席、後ろは返す席。そっくり入れ替わったら、動いて入れ替える */
    unsigned ca = caller3(), an = answerer3();
    struct car *L = &s_car[s_lead], *N = &s_car[s_lead ^ 1U];
    if (N->seat == ca && L->seat == an && ca != an) {
        s_lead ^= 1U;
        L->z0 = L->z;
        L->z1 = Z_NEAR;
        L->sw = SW_N;
        N->z0 = N->z;
        N->z1 = Z_LEAD;
        N->sw = SW_N;
        L = &s_car[s_lead];
        N = &s_car[s_lead ^ 1U];
    } else {
        L->seat = (uint8_t)ca;
        N->seat = (uint8_t)an;
    }

    struct gridv gv;
    scr_gridv(&gv);
    if (run) {
        unsigned clk = ph >> 8;
        unsigned ex = (unsigned)v_bar >> 1;
        if (ex != s_exch) {             /* 新しい掛け合い */
            s_exch = (uint16_t)ex;
            for (unsigned s = 0; s < SLOTS; s++) {
                s_cry[s].on = 0;
                s_vd[s] = 0;
            }
        }
        uint16_t base = (uint16_t)(ex * 2U * BAR_Q4 + (unsigned)Z_LEAD);
        int ans = v_bar & 1;
        for (unsigned s = 0; s < SLOTS; s++) {
            struct cry *c = &s_cry[s];
            unsigned t = gv.a[s];
            if (t >= 1U && t <= 4U && !c->on) {
                c->on = 1;
                c->lane = (uint8_t)(t - 1U);
                c->age = 0;
                c->w = (uint16_t)(base + s * SLOT_Q4);
                if (!ans)
                    L->tx = s_lane[t - 1U];
            }
            unsigned v = gv.verdict[s];
            if (v != s_vd[s]) {
                s_vd[s] = (uint8_t)v;
                if (v == J_GOOD || v == J_LATE) {
                    rd_hit(s, v);
                } else if (v == J_MISS) {
                    s_tx = 3;
                    s_tx_f0 = fr;
                    s_gl = 1;
                    s_gl_f0 = fr;
                }
            }
            if (c->on == 1) {
                unsigned a = c->age + dt;
                c->age = (uint8_t)(a > 255U ? 255U : a);
                if ((int16_t)(c->w - s_scroll) < 8 * 16)
                    c->on = 2;
            }
        }
        if (ans) {                      /* 返す機械は次の的の筋へ寄る */
            for (unsigned s = 0; s < SLOTS; s++)
                if (gv.tgt[s] >= 1U && gv.tgt[s] <= 4U && s * CLK_SLOT + 9U > clk) {
                    N->tx = s_lane[gv.tgt[s] - 1U];
                    break;
                }
        }
    } else {
        for (unsigned s = 0; s < SLOTS; s++)
            s_cry[s].on = 0;
        s_exch = 0xFFFF;
    }

    for (unsigned k = 0; k < 2; k++) {
        struct car *c = &s_car[k];
        for (unsigned i = 0; i < dt; i++)
            c->x = (int16_t)(c->x + ((c->tx - c->x) >> 2));
        int d = (c->tx - c->x) >> 3;
        c->roll = (int8_t)(d > 16 ? -16 : d < -16 ? 16 : -d);
        int zt = k == s_lead ? Z_LEAD : Z_NEAR;
        if (c->sw) {
            c->sw = (uint8_t)(c->sw > dt ? c->sw - dt : 0U);
            unsigned t = SW_N - c->sw;
            c->z = ease_mix(c->z0, c->z1, t, SW_N);
            int sway = (isin((uint8_t)((t << 7) / SW_N)) * 10) >> 10;     /* 10 × sin(πu)（q4） */
            c->sx = (int16_t)(k == s_lead ? -sway : sway);
        } else {
            c->z = (int16_t)zt;
            c->sx = 0;
        }
    }
    for (unsigned i = 0; i < 4; i++)
        if (s_bu[i].on && (uint16_t)(fr - s_bu[i].f0) >= 72U)
            s_bu[i].on = 0;
    if (s_tx && (uint16_t)(fr - s_tx_f0) >= 32U)
        s_tx = 0;
    if (s_gl && (uint16_t)(fr - s_gl_f0) >= 16U)
        s_gl = 0;
}

/* ---------------------------------------------------------------- 走る道：上の帯 */

static void rd_hud(void)
{
    unsigned a = s_car[s_lead].seat, b = s_car[s_lead ^ 1U].seat;
    uint16_t sc = v_score;
    struct hud *h = &s_hud[s_pi];
    if (h->ok && h->a == a && h->b == b && h->sc == sc)
        return;
    h->ok = 1;
    h->a = (uint8_t)a;
    h->b = (uint8_t)b;
    h->sc = sc;
    unsigned pg = s_pg;
    g_fill(pg, MW, 15, 0);
    g_color(1);
    g_rect(0, 15, 255, 15);
    g_color(grp(s_lead) + 1U);
    g_rect(4, 4, 11, 11);
    g_color(grp(s_lead ^ 1U) + 1U);
    g_rect(164, 4, 171, 11);
    for (unsigned k = 0; k < 4; k++) {
        g_color(4U + k);
        g_rect(104 + 12 * (int)k, 5, 111 + 12 * (int)k, 10);
    }
    char u[3] = {'U', (char)('1' + a), 0};
    g_text(pg, 16, 4, u);
    g_text(pg, 36, 4, "LEAD");
    u[1] = (char)('1' + b);
    g_text(pg, 176, 4, u);
    char d[6];
    unsigned v = sc;
    for (int i = 4; i >= 0; i--) {
        unsigned q = v / 10U;
        d[i] = (char)('0' + (v - 10U * q));
        v = q;
    }
    d[5] = 0;
    g_text(pg, 212, 4, d);
}

/* ---------------------------------------------------------------- 走る道：地（頁を描くとき） */

static void rd_sky(void)
{
    g_color(1);                         /* 山 */
    for (int x = 0; x < 256; x += 2) {
        int s = 5 * isin((uint8_t)(((x * 365) >> 8) + 41)) + 3 * isin((uint8_t)((x * 1147) >> 8))
                + 2 * isin((uint8_t)(((x * 2816) >> 8) + 81));
        int h = 7 * 16384 + s;          /* q14 */
        int ax = x - 128;
        if (ax < 0)
            ax = -ax;
        h = (int)((muls16((int16_t)(h >> 7), (int16_t)(154 + (ax * 102 >> 7))) + 128) >> 15);   /* ×(0.6＋0.4|x−128|/128) */
        if (h < 1)
            h = 1;
        g_rect(x, HZ - h, x + 1, HZ - 1);
    }
    g_color(3);                         /* 星 */
    s_rng = 0x1234;
    for (unsigned i = 0; i < 40; i++) {
        int x = (int)(rnd() & 255U), y = 17 + (int)(rnd() % 17U);
        if (x > 118 && x < 138)
            continue;
        g_rect(x, y, x, y);
    }
    static const uint8_t cloud[5][3] = {{38, 60, 90}, {44, 190, 110}, {52, 90, 140}, {58, 200, 80}, {62, 30, 70}};
    for (unsigned i = 0; i < 5; i++) {  /* 雲：1 行おき */
        int cy = cloud[i][0], cx = cloud[i][1], w = cloud[i][2] / 2;
        g_rect(cx - w * 2 / 3, cy - 3, cx + w * 2 / 3, cy - 3);
        g_rect(cx - w, cy - 1, cx + w, cy - 1);
        g_rect(cx - w * 4 / 5, cy + 1, cx + w * 4 / 5, cy + 1);
        g_rect(cx - w / 3, cy + 3, cx + w / 3, cy + 3);
    }
}

static void rd_city(void)
{
    g_color(2);
    static const int16_t spire[14] = {121, 74, 123, 40, 125, 30, 127, 24, 129, 30, 131, 40, 133, 74};
    s_top = 0;
    fill_poly(spire, 7, 0);
    g_rect(126, 19, 127, 24);
    g_rect(118, 46, 136, 48);
    g_rect(114, 60, 140, 62);
    s_rng = 0x4321;
    int x = 70;
    while (x < 186) {
        int w = 3 + (int)(rnd() % 6U), h = 2 + (int)(rnd() % 8U) + ((x > 103 && x < 151) ? 6 : 0);
        if (x < 116 || x > 137)
            g_rect(x, HZ - h, x + w, HZ - 1);
        x += w + (int)(rnd() % 3U);
    }
    g_color(3);                         /* 窓 */
    for (unsigned i = 0; i < 70; i++) {
        int wx = 70 + (int)(rnd() % 116U), wy = 36 + (int)(rnd() % 37U);
        if (wy < 62 && (wx < 122 || wx > 132))
            continue;
        g_rect(wx, wy, wx, wy);
    }
}

/* 道の行 y0〜y1：路肩（色 2）、道（1）、白線（3）。行 y の 1 の長さは (y−74)÷9 画素 */
static void rd_road(int y0, int y1)
{
    for (unsigned pass = 0; pass < 3; pass++) {
        g_color(pass == 0 ? 2U : pass == 1 ? 1U : 3U);
        uint16_t *p = g_room(18U * (unsigned)(y1 - y0 + 1));
        for (int y = y0; y <= y1; y++) {
            int d = y - HZ;
            if (pass < 2) {
                int h = pass == 0 ? 2 * d : (d * 455) >> 8;
                p[0] = ACRTC_AMOVE;
                p[1] = (uint16_t)(CX - h);
                p[2] = (uint16_t)-y;
                p[3] = ACRTC_AFRCT | AM;
                p[4] = (uint16_t)(CX + h - 1);
                p[5] = (uint16_t)-y;
                p += 6;
            } else {
                int o = (d * 228) >> 8, hw = (d * 7) >> 8;
                for (int k = -1; k <= 1; k++) {
                    int xc = CX + k * o;
                    p[0] = ACRTC_AMOVE;
                    p[1] = (uint16_t)(xc - hw);
                    p[2] = (uint16_t)-y;
                    p[3] = ACRTC_AFRCT | AM;
                    p[4] = (uint16_t)(xc + hw);
                    p[5] = (uint16_t)-y;
                    p += 6;
                }
            }
        }
        g_end(p);
    }
}

/* ---------------------------------------------------------------- 走る道：物 */

/* 機械ごとの、透視した形の写し。x・z・傾きが前と同じなら頂点と面の並びをそのまま使い、浮き沈みは画面の縦の
 * ずれ dy で足す（68000 で 1 頂点に約 1,300 クロックかかるので、まっすぐ走る間は透視しない） */
struct cview {
    uint8_t ok, fn;
    int8_t roll;
    int16_t x, z;
    int16_t bx0, bx1, by0, by1;         /* ずらす前の外形 */
    int16_t sv[2 * VEH_NV];             /* 頂点の画面の x, y（ずらす前） */
    uint8_t fq[VEH_NF];                 /* 見える面（遠い順） */
};
static struct cview s_cv[2];
static int16_t s_sz[VEH_NV];            /* 頂点の z（q4。並べるときだけ） */
static int16_t s_fk[VEH_NF];
static uint8_t s_fi;
static int16_t s_cdx, s_cdy;            /* 描いている機械の、写しからの横のずれと浮き沈み（画面の画素） */

static int car_bob(unsigned k)
{
    return isin((uint8_t)(s_fr * 5U + k * 80U)) >> 12;
}

/* 傾きは 4 ごとに丸める（写しを使い回せるように） */
static int roll_q(int r)
{
    return (((r + 18) >> 2) << 2) - 16;
}

/* 透視をやり直すか。遠い機械（1 つの倍率）は横に動いても絵は横にずれるだけ。近い機械は 1.5 まで横にずらして
 * 使う。z と丸めた傾きが違えばやり直す */
static int car_stale(const struct car *c, unsigned k, int weak)
{
    const struct cview *v = &s_cv[k];
    if (!v->ok || v->z != c->z || v->roll != roll_q(c->roll))
        return 1;
    int dx = c->x + c->sx - v->x;
    return !weak && (dx > 24 || dx < -24);
}

/* 機械の頂点 from〜to を回して透視する（浮き沈みなし）。遠い機械は真ん中の 1 つの倍率で */
static void car_verts(const struct car *c, unsigned k, unsigned from, unsigned to, int weak)
{
    int rq = roll_q(c->roll);
    int sn = isin((uint8_t)rq), cs = icos((uint8_t)rq);
    int bx = c->x + c->sx;
    unsigned rw = weak ? pr_r(c->z + 7 * 16) : 0;
    const int16_t *v = veh_v + 3U * from;
    int16_t *sv = s_cv[k].sv;
    for (unsigned i = from; i < to; i++, v += 3) {
        int vx = v[0], vy = v[1];
        if (rq) {
            int x2 = (int)((muls16((int16_t)vx, (int16_t)cs) - muls16((int16_t)vy, (int16_t)sn)) >> 14);
            vy = (int)((muls16((int16_t)vx, (int16_t)sn) + muls16((int16_t)vy, (int16_t)cs)) >> 14);
            vx = x2;
        }
        int z = c->z + v[2];
        unsigned r = weak ? rw : pr_r(z);
        sv[2 * i] = (int16_t)pr_x(bx + vx, r);
        sv[2 * i + 1] = (int16_t)pr_y(HOVER + vy, r);
        s_sz[i] = (int16_t)z;
    }
}

/* 見える面を遠い順に並べ、外形を覚える（写しに） */
static void car_faces(const struct car *c, unsigned k)
{
    struct cview *cv = &s_cv[k];
    const int16_t *sv = cv->sv;
    unsigned n = 0;
    for (unsigned f = 0; f < VEH_NF; f++) {
        const struct m3face *F = &veh_f[f];
        const int16_t *a = sv + 2U * F->v[0], *b = sv + 2U * F->v[1], *d = sv + 2U * F->v[2];
        int32_t cr = muls16((int16_t)(b[0] - a[0]), (int16_t)(d[1] - a[1]))
                     - muls16((int16_t)(b[1] - a[1]), (int16_t)(d[0] - a[0]));
        if (cr <= 0 && !(F->flags & 1U))
            continue;
        int key = s_sz[F->v[0]] + s_sz[F->v[1]] + s_sz[F->v[2]];
        unsigned i = n++;
        while (i && s_fk[i - 1] < key) {
            s_fk[i] = s_fk[i - 1];
            cv->fq[i] = cv->fq[i - 1];
            i--;
        }
        s_fk[i] = (int16_t)key;
        cv->fq[i] = (uint8_t)f;
    }
    cv->fn = (uint8_t)n;
    int x0 = 999, y0 = 999, x1 = -999, y1 = -999;
    for (unsigned i = 0; i < VEH_NV; i++) {
        int x = sv[2 * i], y = sv[2 * i + 1];
        if (x < x0)
            x0 = x;
        if (x > x1)
            x1 = x;
        if (y < y0)
            y0 = y;
        if (y > y1)
            y1 = y;
    }
    cv->bx0 = (int16_t)x0;
    cv->bx1 = (int16_t)x1;
    cv->by0 = (int16_t)y0;
    cv->by1 = (int16_t)y1;
    cv->x = (int16_t)(c->x + c->sx);
    cv->z = c->z;
    cv->roll = (int8_t)roll_q(c->roll);
    cv->ok = 1;
}

/* 描く前に：写しからの横のずれ、浮き沈みのずれと、ずらした外形 */
static void car_place(struct car *c, unsigned k)
{
    const struct cview *cv = &s_cv[k];
    unsigned rc = pr_r(c->z + 7 * 16);
    s_cdx = (int16_t)((muls16((int16_t)(c->x + c->sx - cv->x), (int16_t)rc) + 2048) >> 12);
    s_cdy = (int16_t)-(int)((muls16((int16_t)car_bob(k), (int16_t)rc) + 2048) >> 12);
    c->bx0 = (int16_t)(cv->bx0 + s_cdx);
    c->bx1 = (int16_t)(cv->bx1 + s_cdx);
    c->by0 = (int16_t)(cv->by0 + s_cdy);
    c->by1 = (int16_t)(cv->by1 + s_cdy);
    s_fi = 0;
}

/* 面の塗りの写し（機械ごと。CP をたどる RMOVE・RFRCT と色の命令なので、位置によらない）。形が前と同じなら、
 * 頭の AMOVE で写しの置き場所を決めて、中身はそのまま列へ写すだけ（面を塗り直すより何倍も速い）。流すのは
 * 区切りごとに段を分けるので、区切りの頭の CP と色を控え、区切りごとに AMOVE と色から始める（段の間にほかの
 * 描きが CP と色を変える） */
#define CW_MAX  3000U
#define CK_STEP 480U
#define CK_MAX  (CW_MAX / CK_STEP + 2U)
struct ckp {
    uint16_t off;
    int16_t x, y;
    uint8_t col;
};
static uint16_t s_cw[2][CW_MAX];
static struct ckp s_ck[2][CK_MAX];
static uint16_t s_cwn[2], s_rp;
static uint8_t s_ckn[2], s_ck_k;

static void ck_mark(const uint16_t *p)
{
    unsigned k = s_ck_k, n = s_ckn[k];
    if (n >= CK_MAX) {
        s_ckat = 0xFFFFU;
        return;
    }
    struct ckp *c = &s_ck[k][n];
    c->off = (uint16_t)(p - s_cwb);
    c->x = s_cpx;
    c->y = s_cpy;
    c->col = s_ocol;
    s_ckn[k] = (uint8_t)(n + 1U);
    s_ckat = c->off + CK_STEP;
}

static void car_rec_begin(unsigned k)
{
    s_out = s_cwb = s_cw[k];
    s_oend = s_cw[k] + CW_MAX;
    s_ocol = 0xFF;
    s_ofull = 0;
    s_cpx = s_cpy = 0;
    s_ck_k = (uint8_t)k;
    s_ckn[k] = 0;
    ck_mark(s_out);
}

static void car_rec_end(unsigned k)
{
    s_cwn[k] = (uint16_t)(s_out - s_cw[k]);
    s_out = 0;
    if (s_ofull)                        /* 入りきらなかった：次は描き直す */
        s_cv[k].ok = 0;
}

static void car_face(unsigned k, unsigned f)
{
    const struct m3face *F = &veh_f[f];
    const int16_t *sv = s_cv[k].sv;
    int16_t xy[10];
    for (unsigned i = 0; i < F->n; i++) {
        const int16_t *q = sv + 2U * F->v[i];
        xy[2 * i] = q[0];
        xy[2 * i + 1] = q[1];
    }
    f_color(grp(k) + F->shade);
    fill_poly(xy, F->n, 0);
}

/* 写しを列へ。1 回に 1 つの区切り（約 480 語）。流し終えたら 1 */
static int car_replay(unsigned k)
{
    unsigned i = s_rp, nck = s_ckn[k];
    if (i >= nck)
        return 1;
    const struct ckp *c = &s_ck[k][i];
    unsigned e = i + 1U < nck ? s_ck[k][i + 1U].off : s_cwn[k];
    unsigned n = e - c->off;
    uint16_t *d = g_room(n + 7U);
    if (c->col != 0xFF) {
        uint16_t v = (uint16_t)((c->col & 15U) * 0x1111U);
        d[0] = ACRTC_WPR | ACRTC_P_CL0;
        d[1] = v;
        d[2] = ACRTC_WPR | ACRTC_P_CL1;
        d[3] = v;
        d += 4;
    }
    d[0] = ACRTC_AMOVE;                 /* y は負で書くので、下へ dy ずらすには −dy を足す */
    d[1] = (uint16_t)(c->x + s_cdx);
    d[2] = (uint16_t)(c->y - s_cdy);
    memcpy(d + 3, s_cw[k] + c->off, 2U * n);
    g_end(d + 3 + n);
    g_reset();                          /* 色の写しは今の色と違う */
    s_rp = (uint16_t)(i + 1U);
    return s_rp >= nck;
}

/* 噴射の炎（近い機械だけ。推進器の後ろの面の真ん中から下へ、1 行おき）と、外形 */
static void car_after(const struct car *c, unsigned k)
{
    int x0 = c->bx0, x1 = c->bx1, y1 = c->by1;
    if (c->z < 48 * 16) {
        const int16_t *sv = s_cv[k].sv;
        g_color(grp(k) + 3U);
        for (unsigned p = 0; p < 2; p++) {
            unsigned b = p ? 14U : 6U;  /* 推進器の後ろの面の頂点 */
            int cx = ((sv[2 * b] + sv[2 * b + 2] + sv[2 * b + 4] + sv[2 * b + 6]) >> 2) + s_cdx;
            int cy = ((sv[2 * b + 1] + sv[2 * b + 3] + sv[2 * b + 5] + sv[2 * b + 7]) >> 2) + s_cdy;
            int ln = 6 + (int)((s_fr * 7U + p * 3U) & 7U);
            int16_t tri[6] = {(int16_t)(cx - 4), (int16_t)cy, (int16_t)(cx + 4), (int16_t)cy, (int16_t)cx,
                              (int16_t)(cy + ln)};
            fill_poly(tri, 3, 1);
            if (cy + ln > y1)
                y1 = cy + ln;
        }
    }
    dirty(x0, c->by0, x1, y1);
}

static void car_shadow(const struct car *c)
{
    int z = c->z + 72;                  /* 機械の真ん中の下（4.5） */
    unsigned r = pr_r(z);
    int cx = pr_x(c->x + c->sx, r), cy = pr_y(0, r);
    int rx = (int)((51U * r + 2048U) >> 12);                /* 横 3.2 */
    int ly = (int)((88U * r + 2048U) >> 12);                /* 奥 5.5 を地に寝かせる（×目の高さ÷z） */
    int ry = (int)divu16(mulu16((uint16_t)ly, 144U), (uint16_t)z);
    fill_ell(cx, cy, rx, ry);
}

/* 縦の軸で回る正八面体を横から見た形：中心 cx, cy、横の半径 w、縦の半径 h の菱形を、前の頂点（中心から fx）を
 * 通る縦の折れ線で左右に分けた 4 つの面（上左・上右・下左・下右、色 col）。面ごとに行の AFRCT で。左からの光で、
 * 左の面が明るい。前の頂点が左右に動くので、回って見える */
static void octa(int cx, int cy, int w, int h, int fx, const uint8_t *col)
{
    unsigned st = divu16((uint32_t)w << 8, (uint16_t)h);   /* 行ごとの半幅（8.8） */
    int16_t fs = divs16((int32_t)fx << 8, (int16_t)h);     /* 行ごとの折れ目（8.8） */
    for (unsigned q = 0; q < 4; q++) {
        unsigned bot = q >> 1, right = q & 1U;
        g_color(col[q]);
        uint16_t *p = g_room(6U * (unsigned)h);
        int y = bot ? cy + 1 : cy - h + 1;
        int k = bot ? h - 1 : 1;            /* 頂からの行の数 */
        int n = bot ? h - 1 : h;
        int32_t a = (int32_t)mulu16((uint16_t)k, (uint16_t)st), f = muls16(fs, (int16_t)k);
        for (; n > 0; n--, y++) {
            int hw = (int)(a >> 8), sx = (int)(f >> 8);
            if (bot) {
                a -= st;
                f -= fs;
            } else {
                a += st;
                f += fs;
            }
            int l = right ? cx + sx + 1 : cx - hw, r = right ? cx + hw : cx + sx;
            if (l > r || y < s_top || y > 191)
                continue;
            p[0] = ACRTC_AMOVE;
            p[1] = (uint16_t)l;
            p[2] = (uint16_t)-y;
            p[3] = ACRTC_AFRCT | AM;
            p[4] = (uint16_t)r;
            p[5] = (uint16_t)-y;
            p += 6;
        }
        g_end(p);
    }
}

/* 結晶：正八面体を回して透視する。面の陰は光との向きで */
static void cry_draw(unsigned s, int shadow)
{
    const struct cry *c = &s_cry[s];
    int z = (int16_t)(c->w - s_scroll);
    int x = s_lane[c->lane];
    unsigned r0 = pr_r(z);
    if (shadow) {
        if (z > 72 * 16)                /* 遠い結晶の影は点なので描かない */
            return;
        int rx = (int)((21U * r0 + 2048U) >> 12);
        int ry = (int)divu16(mulu16((uint16_t)rx, 144U), (uint16_t)z);
        fill_ell(pr_x(x, r0), pr_y(0, r0), rx, ry);
        return;
    }
    unsigned age = c->age;
    int rad = age >= 5U ? 27 : (int)(27U * (age + 1U) / 6U);
    int cy0 = CRY_Y + (isin((uint8_t)(s_fr * 6U + s * 32U)) >> 11);
    int pix = (int)(mulu16((uint16_t)rad, (uint16_t)r0) >> 12);   /* 画面の半径 */
    int cx = pr_x(x, r0), cy = pr_y(cy0, r0);
    /* 回る角 a の、前の頂点の角からのずれ δ（±32、4 回の対称）。半幅＝cos δ、前の頂点＝sin δ */
    int dl = (int)(((s_fr * 3U + s * 37U + 32U) & 63U)) - 32;
    int w = (int)(mulu16((uint16_t)pix, (uint16_t)icos((uint8_t)dl)) >> 14) + 1;
    int fx = (int)(muls16((int16_t)pix, (int16_t)isin((uint8_t)dl)) >> 14);
    int h = pix + 1 + (pix >> 2);
    unsigned g = grp(s_lead);
    uint8_t col[4];
    col[0] = (uint8_t)(g + 0U);         /* 上左：光 */
    col[1] = (uint8_t)(g + 1U);         /* 上右 */
    col[2] = (uint8_t)(g + 1U);         /* 下左 */
    col[3] = (uint8_t)(g + 2U);         /* 下右：陰 */
    if (pix <= 2)                       /* 点のような遠さ：上と下の 2 色 */
        col[1] = col[0], col[2] = col[3];
    octa(cx, cy, w, h, fx, col);
    dirty(cx - w, cy - h, cx + w, cy + h);
}

/* 輪（APLL の 16 本） */
static void ring(int cx, int cy, int rx, int ry)
{
    uint16_t *p = g_room(37);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)(cx + rx);
    p[2] = (uint16_t)-cy;
    p[3] = ACRTC_APLL | AM;
    p[4] = 16;
    p += 5;
    for (unsigned k = 1; k <= 16; k++) {
        uint8_t a = (uint8_t)(k * 16U);
        p[0] = (uint16_t)(cx + (int)(muls16((int16_t)rx, (int16_t)icos(a)) >> 14));
        p[1] = (uint16_t)-(cy + (int)(muls16((int16_t)ry, (int16_t)isin(a)) >> 14));
        p += 2;
    }
    g_end(p);
    dirty(cx - rx - 1, cy - ry - 1, cx + rx + 1, cy + ry + 1);
}

/* 割れた結晶の輪と破片、判定の字 */
static const int8_t s_shard[6][3] = {{-2, 3, 2}, {2, 3, 3}, {-1, 4, 5}, {3, 2, 1}, {-3, 2, 4}, {1, 4, 2}};
static void rd_fx(void)
{
    unsigned gn = grp(s_lead ^ 1U);
    for (unsigned i = 0; i < 4; i++) {
        const struct burst *b = &s_bu[i];
        if (!b->on)
            continue;
        unsigned age = (uint16_t)(s_fr - b->f0);
        int z = b->z;
        unsigned r = pr_r(z);
        int cx = pr_x(b->x, r), cy = pr_y(0, r);
        for (unsigned lag = 0; lag < 8; lag += 4) {
            if (age < lag || age - lag >= 21U)
                continue;
            unsigned a = age - lag;
            int rr = (int)(24U + 7U * a);
            if (!b->big)
                rr = (rr * 5) >> 3;
            int rx = (int)((mulu16((uint16_t)rr, (uint16_t)r) + 2048U) >> 12);
            int ry = (int)divu16(mulu16((uint16_t)rx, 144U), (uint16_t)z);
            g_color(a < 7U ? gn + 3U : gn);
            ring(cx, cy, rx, ry + 1);
        }
        if (age < 27U) {
            for (unsigned k = 0; k < 6; k++) {
                const int8_t *v = s_shard[(k + i) % 6U];
                int16_t ag = (int16_t)age;
                int dx = (int)muls16(v[0], ag);
                int px = b->x + (k & 1U ? dx : -dx);
                int py = CRY_Y + (int)muls16(v[1], ag) - (int)(mulu16((uint16_t)(age * age), 45U) >> 8);
                int pz = z + (int)muls16(v[2], ag);
                if (py < 0)
                    continue;
                unsigned rk = pr_r(pz);
                int sx = pr_x(px, rk), sy = pr_y(py, rk);
                int q = (int)((9U * rk + 2048U) >> 12);
                if (q < 1)
                    q = 1;
                int16_t tri[6] = {(int16_t)sx, (int16_t)(sy - q), (int16_t)(sx + q), (int16_t)(sy + q),
                                  (int16_t)(sx - q), (int16_t)(sy + q / 2)};
                g_color(k & 1U ? gn : gn + 3U);
                fill_poly(tri, 3, 0);
                dirty(sx - q, sy - q, sx + q, sy + q);
            }
        }
    }
    if (s_tx) {
        const struct car *n = &s_car[s_lead ^ 1U];
        unsigned age = (uint16_t)(s_fr - s_tx_f0);
        int cx = (n->bx0 + n->bx1) >> 1, y = n->by0 - 12 - (int)(age >> 1);
        static const char *const w[3] = {"GOOD", "LATE", "MISS"};
        const char *t = w[s_tx - 1U];
        int sc = s_tx == 3 ? 2 : 1;
        int x = cx - 16 * sc;
        if (x < 0)
            x = 0;
        if (x > 255 - 32 * sc)
            x = 255 - 32 * sc;
        if (y < ST_Y0)
            y = ST_Y0;
        g_color(s_tx == 3 ? gn + 3U : (age & 2U) ? gn : gn + 3U);
        for (unsigned i = 0; i < 4; i++)
            big_char(x + 8 * sc * (int)i, y, t[i], sc);
        dirty(x, y, x + 32 * sc - 1, y + 8 * sc - 1);
    }
}

/* 鉄塔（左右に 64 ごと）と電線：XOR の列を頁の覚えに書き、描く列に写す */
static void rd_pylons(void)
{
    uint16_t *q = s_xb[s_pi];
    unsigned n = 0;
    q[n++] = ACRTC_WPR | ACRTC_P_ADR_YMAX;
    q[n++] = (uint16_t)-17;
    int z0 = (int)PY_SP - (int)(s_scroll & (PY_SP - 1U));
    int16_t tip[2][2][2];               /* 前の鉄塔の腕の先（左右×内外×x, y） */
    int have = 0;
    for (unsigned j = 0; j < 6; j++) {
        int z = z0 + (int)(j * PY_SP);
        if (z < 36 * 16) {              /* 近い鉄塔はほとんど画面の外（ACRTC は外の画素もたどるので描かない） */
            have = 0;
            continue;
        }
        unsigned r = pr_r(z);
        int yb = pr_y(0, r), yt = pr_y(24 * 16, r), ya = pr_y(19 * 16, r), ym = pr_y(12 * 16, r);
        int ol = (int)((26U * r + 2048U) >> 12), oa = (int)((80U * r + 2048U) >> 12);
        int om = (int)((16U * r + 2048U) >> 12);
        unsigned rm = 0;
        int ymid = 0;
        if (have) {                     /* 電線のたるみ：前の鉄塔との真ん中 */
            rm = pr_r(z - (int)(PY_SP / 2U));
            ymid = pr_y(269, rm);
        }
        for (unsigned sd = 0; sd < 2; sd++) {
            int xc = pr_x(sd ? 480 : -480, r);
            if (n + 48U > XB_MAX)
                break;
            if (xc + oa >= -64 && xc - oa <= 320) {
                q[n++] = ACRTC_AMOVE;
                q[n++] = (uint16_t)(xc - ol);
                q[n++] = (uint16_t)-yb;
                q[n++] = ACRTC_APLL | AM | EOR;
                q[n++] = 2;
                q[n++] = (uint16_t)xc;
                q[n++] = (uint16_t)-yt;
                q[n++] = (uint16_t)(xc + ol);
                q[n++] = (uint16_t)-yb;
                q[n++] = ACRTC_AMOVE;
                q[n++] = (uint16_t)(xc - oa);
                q[n++] = (uint16_t)-ya;
                q[n++] = ACRTC_APLL | AM | EOR;
                q[n++] = 3;
                q[n++] = (uint16_t)(xc + oa);
                q[n++] = (uint16_t)-ya;
                q[n++] = (uint16_t)xc;
                q[n++] = (uint16_t)-yt;
                q[n++] = (uint16_t)(xc - oa);
                q[n++] = (uint16_t)-ya;
                q[n++] = ACRTC_AMOVE;
                q[n++] = (uint16_t)(xc - om);
                q[n++] = (uint16_t)-ym;
                q[n++] = ACRTC_ALINE | AM | EOR;
                q[n++] = (uint16_t)(xc + om);
                q[n++] = (uint16_t)-ym;
            }
            for (unsigned io = 0; io < 2; io++) {
                int tx = io ? xc + oa : xc - oa;
                if (have && z > 50 * 16) {
                    int xm = pr_x((sd ? 480 : -480) + (io ? 80 : -80), rm);
                    q[n++] = ACRTC_AMOVE;
                    q[n++] = (uint16_t)tip[sd][io][0];
                    q[n++] = (uint16_t)-tip[sd][io][1];
                    q[n++] = ACRTC_APLL | AM | EOR;
                    q[n++] = 2;
                    q[n++] = (uint16_t)xm;
                    q[n++] = (uint16_t)-ymid;
                    q[n++] = (uint16_t)tx;
                    q[n++] = (uint16_t)-ya;
                }
                tip[sd][io][0] = (int16_t)tx;
                tip[sd][io][1] = (int16_t)ya;
            }
        }
        have = 1;
    }
    s_xn[s_pi] = (uint16_t)n;
    g_color(4);
    uint16_t *p = g_room(n);
    for (unsigned i = 0; i < n; i++)
        p[i] = q[i];
    g_end(p + n);
}

/* ---------------------------------------------------------------- 走る道：1 枚を段に分けて */

enum { U_BEGIN, U_SHADOW, U_OBJ, U_FX, U_PYLON, U_TABLE, U_DONE };
static void tb_build(unsigned slot);
struct obj {
    uint8_t kind, idx;                  /* 0 機械、1 結晶 */
    int16_t z;
};
static struct obj s_ob[2 + SLOTS];
static uint8_t s_on, s_oi, s_ph, s_u;

static void rd_objects(void)
{
    unsigned n = 0;
    for (unsigned k = 0; k < 2; k++) {
        s_ob[n].kind = 0;
        s_ob[n].idx = (uint8_t)k;
        s_ob[n].z = (int16_t)(s_car[k].z + 7 * 16);
        n++;
    }
    for (unsigned s = 0; s < SLOTS; s++)
        if (s_cry[s].on == 1) {
            s_ob[n].kind = 1;
            s_ob[n].idx = (uint8_t)s;
            s_ob[n].z = (int16_t)(s_cry[s].w - s_scroll);
            n++;
        }
    for (unsigned i = 1; i < n; i++) {  /* 遠い順 */
        struct obj o = s_ob[i];
        unsigned j = i;
        while (j && s_ob[j - 1].z < o.z) {
            s_ob[j] = s_ob[j - 1];
            j--;
        }
        s_ob[j] = o;
    }
    s_on = (uint8_t)n;
    s_oi = 0;
    s_ph = 0;
}

uint16_t v_v3hit[4];                    /* 重さを見る。走る道：機械ごとの、写しを使った数と描き直した数。
                                         * 対決：姿の写しを使った数、書いた数、いちばん長い写しの語数 */

/* 物を 1 つ進める。描き終えたら 1 */
static int rd_obj_step(void)
{
    const struct obj *o = &s_ob[s_oi];
    if (o->kind) {
        cry_draw(o->idx, 0);
        return 1;
    }
    unsigned k = o->idx;
    struct car *c = &s_car[k];
    int weak = c->z > 60 * 16;
    switch (s_ph) {
    case 0:
        if (!car_stale(c, k, weak)) {   /* 形は前と同じ：写しをずらして流すだけ */
            v_v3hit[k * 2U]++;
            car_place(c, k);
            s_rp = 0;
            s_ph = 5;
            return 0;
        }
        /* FALLTHROUGH */
    case 1:
    case 2:
        if (weak) {
            car_verts(c, k, 0, VEH_NV, 1);
            s_ph = 3;
        } else {
            car_verts(c, k, s_ph * 10U, s_ph * 10U + 10U, 0);
            s_ph++;
        }
        return 0;
    case 3:
        v_v3hit[k * 2U + 1U]++;
        car_faces(c, k);
        car_place(c, k);
        car_rec_begin(k);
        s_ph = 4;
        return 0;
    case 4:                             /* 面を写しに塗る */
        if (s_fi < s_cv[k].fn) {
            car_face(k, s_cv[k].fq[s_fi++]);
            return 0;
        }
        car_rec_end(k);
        s_rp = 0;
        s_ph = 5;
        return 0;
    default:
        if (!car_replay(k))
            return 0;
        car_after(c, k);
        return 1;
    }
}

static int rd_unit(void);
uint8_t v_v3dbg;                        /* 試し：1 鉄塔、2 機械、4 結晶、8 効果、16 影を描かない */
uint16_t v_v3prof[8];                   /* 仕事ごとのいちばん長いラスタ（重さを見る）：始め、影、頂点、面、効果、鉄塔、
                                         * 結晶、表。対決は 2 化身の頭より奥、3 頭より手前、5 姿の写しを書く */
uint16_t v_v3steps;                     /* 1 枚の段の数（いちばん多いとき） */
uint32_t v_v3sum[9];                    /* 仕事ごとのラスタの和（8 は描いた枚数） */
static void prof3(unsigned i, unsigned l)
{
    unsigned d = lines() - l;
    if (d > v_v3prof[i])
        v_v3prof[i] = (uint16_t)d;
    v_v3sum[i] += d;
}

static int rd_frame(unsigned step)
{
    if (step == 0)
        s_u = U_BEGIN;
    if (step + 1U > v_v3steps)
        v_v3steps = (uint16_t)(step + 1U);
    for (;;) {
        if (s_u != U_BEGIN && lines() > BUDGET)
            return 1;
        unsigned l = lines();
        unsigned pu = s_u == U_OBJ ? (s_oi < s_on && s_ob[s_oi].kind ? 6U : s_ph < 4 ? 2U : 3U)
                      : s_u == U_BEGIN ? 0U : s_u == U_SHADOW ? 1U : s_u == U_FX ? 4U : s_u == U_PYLON ? 5U : 7U;
        if (s_u == U_PYLON)
            v_v3sum[8]++;
        int r = rd_unit();
        prof3(pu, l);
        if (r >= 0)
            return r;
    }
}

/* 1 つの仕事。段を終えるなら 0 か 1、続けるなら −1 */
static int rd_unit(void)
{
    {
        switch (s_u) {
        case U_BEGIN: {
            unsigned pi = s_pi;
            if (pg_begin()) {
                s_hud[pi].ok = s_hud[pi ^ 1U].ok;
                s_hud[pi].a = s_hud[pi ^ 1U].a;
                s_hud[pi].b = s_hud[pi ^ 1U].b;
                s_hud[pi].sc = s_hud[pi ^ 1U].sc;
            }
            rd_update();
            rd_hud();
            area_top(ST_Y0);
            s_top = ST_Y0;
            rd_objects();
            s_u = U_SHADOW;
            return 1;
        }
        case U_SHADOW:
            g_color(4);                 /* 影の色は 4（fill_ell は今の色） */
            for (unsigned i = 0; i < s_on && !(v_v3dbg & 16U); i++) {
                const struct obj *o = &s_ob[i];
                if (o->kind)
                    cry_draw(o->idx, 1);
                else
                    car_shadow(&s_car[o->idx]);
            }
            s_u = U_OBJ;
            break;
        case U_OBJ:
            if (s_oi >= s_on) {
                s_u = U_FX;
                break;
            }
            if ((v_v3dbg & (s_ob[s_oi].kind ? 4U : 2U)) || rd_obj_step()) {
                s_oi++;
                s_ph = 0;
            }
            break;
        case U_FX:
            if (!(v_v3dbg & 8U))
                rd_fx();
            s_u = U_PYLON;
            break;
        case U_PYLON:
            if (!(v_v3dbg & 1U))
                rd_pylons();
            s_u = U_TABLE;
            break;
        case U_TABLE:                   /* この頁を見せる間の色の表 */
            tb_build(s_pi);
            s_u = U_DONE;
            return 0;
        default:
            return 0;
        }
    }
    return -1;
}

/* ---------------------------------------------------------------- 走る道：色の表 */

/* 表は頁を描き終えたときに、その頁を見せる間のぶんを組んでおき、毎フレームは写すだけ（毎フレーム組むと 68000 の
 * 4 分の 1 を食った）。崩れの乱した色だけ毎フレーム替える */
#define TC_MAX  490U
enum { TC_ROAD = 1, TC_DUEL };          /* 表を組んだ型（2 つの型が同じ置き場を使う） */
struct tcache {
    uint8_t ok, ng, pkey;               /* ok：組んだ型。0 は空 */
    uint16_t first, nw, nirq;
    uint16_t pnw, pirq;                 /* 空と遠い道の頭（2 台の席が同じなら組み直さない） */
    uint16_t g[24];                     /* 乱す色の語の位置 */
    uint16_t w[TC_MAX];
};
static struct tcache s_tc[2];
static struct tcache *s_ct;

/* 写し（色の表と機械の形）を捨てる */
static void tb_clear(void)
{
    s_tc[0].ok = s_tc[1].ok = 0;
    s_cv[0].ok = s_cv[1].ok = 0;
}

/* views.c の t_at と同じ形で、写しに書く */
static uint16_t *tc_at(unsigned y, unsigned n)
{
    struct tcache *t = s_ct;
    if (t->nirq >= 60U || t->nw + 2U + 2U * n > TC_MAX)
        return 0;
    if (t->nirq == 0)
        t->first = (uint16_t)RASTER_FOR(y);
    else
        t->w[t->nw++] = (uint16_t)RASTER_FOR(y);
    t->w[t->nw++] = (uint16_t)(n - 1U);
    t->nirq++;
    uint16_t *p = t->w + t->nw;
    t->nw = (uint16_t)(t->nw + 2U * n);
    return p;
}

static void put(uint16_t *p, unsigned i0, const uint16_t *c, unsigned n)
{
    for (unsigned i = 0; i < n; i++) {
        p[2 * i] = (uint16_t)((i0 + i) * 2U);
        p[2 * i + 1] = c[i];
    }
}

/* 頁 slot を見せる間の表を組む（今の様子から） */
static void tb_build(unsigned slot)
{
    struct tcache *t = &s_tc[slot];
    s_ct = t;
    t->ng = 0;
    unsigned s0 = s_car[0].seat & 3U, s1 = s_car[1].seat & 3U;
    uint16_t *p;
    if (t->ok == TC_ROAD && t->pkey == (uint8_t)(s0 << 2 | s1)) {
        t->nw = t->pnw;
        t->nirq = t->pirq;
    } else {
        t->ok = TC_ROAD;
        t->pkey = (uint8_t)(s0 << 2 | s1);
        t->nw = 0;
        t->nirq = 0;
        p = tc_at(16, 16);
        put(p, 0, s_sky[0], 4);
        static const uint16_t dark[4] = {C_DARK, C_DARK, C_DARK, C_DARK};
        put(p + 8, 4, dark, 4);
        put(p + 16, 8, s_vc[s0], 4);
        put(p + 24, 12, s_vc[s1], 4);
        for (unsigned b = 1; b < 10; b++)
            put(tc_at(16U + 6U * b, 4), 0, s_sky[b], 4);
        for (unsigned b = 0; b < 6; b++)
            put(tc_at(75U + 3U * b, 4), 0, s_far[b], 4);
        t->pnw = t->nw;
        t->pirq = t->nirq;
    }
    /* 縞：境の z＝j×8−u（q4）の行から近い側。遠い側から */
    struct sev {
        uint8_t y, par, wv, lvl;
    } ev[14];
    unsigned ne = 0;
    unsigned u = s_scroll & (R_SEG - 1U), qn = s_scroll >> 7;
    unsigned jmax = ((unsigned)Z_FAR + u - 1U) >> 7;
    unsigned gnear = s_car[s_lead ^ 1U].seat & 3U;
    int last = Y_STRP - 1;
    for (unsigned j = jmax + 1U; j >= 1U && ne < 14U; j--) {
        /* 境 j（z＝j×8−u）より近い行は、境 j−1 までの縞（番号 qn＋j−1）。いちばん上は行 93 から */
        int zb = (int)(j * R_SEG) - (int)u;
        int y = j > jmax ? Y_STRP : 75 + (int)divu16(24480UL, (uint16_t)zb);
        if (y > 191)
            break;
        if (y <= last)
            continue;
        int zs = j > jmax ? Z_FAR : zb - (int)(R_SEG / 2U);   /* 縞の真ん中 */
        unsigned wv = 0;
        for (unsigned i = 0; i < 4; i++) {
            const struct burst *b = &s_bu[i];
            if (!b->on)
                continue;
            unsigned age = (uint16_t)(s_fr - b->f0);
            int zw = b->z + 29 * (int)age;
            int d = zs - zw;
            if (d < (int)R_SEG && d > -(int)R_SEG) {
                unsigned a = age >= 72U ? 0U : 4U - age / 18U;
                if (!b->big)
                    a >>= 1;
                if (a > wv)
                    wv = a;
            }
        }
        ev[ne].y = (uint8_t)y;
        ev[ne].par = (uint8_t)((qn + j - 1U) & 1U);
        ev[ne].wv = (uint8_t)wv;
        ev[ne].lvl = (uint8_t)(zs > 960 ? 3 : zs > 720 ? 2 : zs > 512 ? 1 : 0);
        ne++;
        last = y;
    }
    /* 崩れ：外した機械の行を 6 行ごとに、3 行だけ色を乱す */
    uint8_t gy[16];
    unsigned ng = 0;
    if (s_gl) {
        const struct car *n = &s_car[s_lead ^ 1U];
        int y = n->by0 < Y_STRP + 1 ? Y_STRP + 1 : n->by0;
        for (; y + 3 <= n->by1 && y + 3 <= 191 && ng < 16U; y += 6) {
            gy[ng++] = (uint8_t)y;
            gy[ng++] = (uint8_t)(y + 3);
        }
    }
    unsigned gb = grp(s_lead ^ 1U);
    unsigned si = 0, gi = 0;
    while (si < ne || gi < ng) {
        int ys = si < ne ? ev[si].y : 999, yg = gi < ng ? gy[gi] : 999;
        int y = ys < yg ? ys : yg;
        unsigned nc = (ys == y ? 4U : 0U) + (yg == y ? 3U : 0U);
        p = tc_at((unsigned)y, nc);
        if (!p)
            return;
        if (ys == y) {
            const struct sev *e = &ev[si++];
            uint16_t c[4];
            const uint16_t *rd = s_rd[e->lvl][e->par];
            c[0] = rd[0];
            c[1] = e->wv ? s_wv[gnear][e->wv - 1U] : rd[1];
            c[2] = rd[2];
            c[3] = e->wv ? s_wm[e->wv - 1U] : rd[3];
            put(p, 0, c, 4);
            p += 8;
        }
        if (yg == y) {
            uint16_t c[3];
            if (gi & 1U) {
                c[0] = s_vc[gnear][0];
                c[1] = s_vc[gnear][1];
                c[2] = s_vc[gnear][2];
            } else {
                c[0] = c[1] = c[2] = 0;
                for (unsigned i = 0; i < 3 && t->ng < 24U; i++)
                    t->g[t->ng++] = (uint16_t)((p - t->w) + 2U * i + 1U);
            }
            put(p, gb, c, 3);
            gi++;
        }
    }
}

static void rd_table(uint16_t *top)
{
    unsigned s0 = s_car[0].seat & 3U, s1 = s_car[1].seat & 3U;
    top[0] = BLACK;
    top[1] = 0x334;
    top[9] = s_vc[s0][1];
    top[13] = s_vc[s1][1];
    top[15] = WHITE;
    for (unsigned k = 0; k < 4; k++)
        top[4 + k] = k == s_bnum ? (s_bt ? 0xFD6U : 0x963U) : 0x223U;
    if (s_bt)
        s_bt--;
    unsigned slot = view_page() & 1U;
    const struct tcache *t = &s_tc[slot];
    if (t->ok != TC_ROAD)
        tb_build(slot);
    uint16_t *d = view_t_blk(t->first, t->w, t->nw, t->nirq);
    if (d)
        for (unsigned i = 0; i < t->ng; i++)
            d[t->g[i]] = (uint16_t)(rnd() & 0xFFFU);
}

/* ================================================================ 対決
 *
 * 鉄の闘技場で、呼ぶ席と返す席の化身が音で打ち合う。呼ぶ席が打つと、その打の種類（1〜4）の形の弾が相手へ飛び、
 * 返しの小節の同じ拍で届く。返せば波紋と火花、外せば食らって床が赤く光り、体力が減る。上に体力の帯と小節の札、
 * 下に小節の 8 つの升。
 * 化身は箱の手足。局所の座標（x 前、y 上、z 横で手前が負。q4）で骨を組み、化身ごとに 1 つの倍率の透視（22° 振り、
 * 8° 見下ろす）で画面に落とす。箱は見える面（手前の横の面、上か下の面、端）を 3 段の陰で塗り、遠い順に重ねる。
 * 空・街・床・輪は地（頁を描くときに一度）で、空と床の色は HBlank の色の表。
 */

#define D_HZ     88                     /* 地平の行 */
#define D_STRIP  176                    /* 下の帯（小節の升）の行 */
#define D_STY    48                     /* 動く物の行のいちばん上（地の写しは 48〜175 の 128 行） */
#define D_YG     154                    /* 足の行 */
#define D_FX     55                     /* 化身の立つ所（画面の真ん中からの画素） */
#define D_KX     308                    /* 局所の長さ（q4）を画面（q4）へ（q8）：1.30×cos22° */
#define D_KZ     125                    /* 1.30×sin22° */
#define D_KY     330                    /* 1.30×cos8° */
#define D_KPX    17                     /* 奥行きの縦のずれ：1.30×sin8°×sin22° */
#define D_KPZ    43                     /* 1.30×sin8°×cos22° */
#define D_NB     20

enum { DA_NONE, DA_JAB, DA_CROSS, DA_KICK, DA_UPPER, DA_GUARD, DA_HIT };

struct dpose {
    int8_t lean, head, dx;
    int16_t a[4][2];                    /* 手前の腕、奥の腕、手前の脚、奥の脚（付け根、先。度。0 が下、90 が前） */
};
static const struct dpose d_pose[7] = {
    {8, 4, 0, {{45, 125}, {25, 115}, {22, 4}, {-24, -12}}},         /* 構え */
    {16, 8, 4, {{90, 90}, {20, 112}, {30, 8}, {-30, -14}}},         /* 突き */
    {22, 10, 5, {{35, 140}, {93, 93}, {32, 10}, {-32, -16}}},       /* 振り */
    {-14, -6, 0, {{30, 120}, {-12, 60}, {96, 92}, {-6, -6}}},       /* 蹴り */
    {-6, -10, 3, {{155, 178}, {18, 100}, {12, 0}, {-36, -20}}},     /* 突き上げ */
    {-6, 0, -2, {{68, 172}, {58, 168}, {18, 2}, {-30, -18}}},       /* 受け */
    {-30, -24, -8, {{-28, -6}, {-42, -16}, {14, 26}, {-38, -10}}},  /* 食らう */
};
static const uint8_t d_env[7][3] = {    /* 型の立ち上がり・保ち・戻り（フレーム） */
    {1, 0, 1}, {3, 4, 13}, {3, 4, 13}, {4, 5, 15}, {3, 4, 14}, {3, 5, 16}, {2, 6, 28},
};

struct dfig {
    uint8_t seat, act, hp;              /* 体力 0〜64 */
    uint8_t jk;                         /* 判定の字：0 なし、1 GUARD、2 LATE、3 MISS */
    uint16_t f0, jf0;                   /* 型と字の始まりのフレーム */
};
struct dshot {
    uint8_t on, type, from;
    int32_t t0;                         /* 打った時刻（クロック×256） */
};
struct dfx {
    uint8_t on, kind, to;               /* 1 受け、2 遅れ、3 食らう。to は受けた化身 */
    int16_t x, y;
    uint16_t f0;
};
struct dhud {
    uint8_t ok, hp0, hp1, bar, cl, s0, s1;
} __attribute__((aligned(2)));          /* 写しが long で動くので偶数の番地に */
struct dbx {
    int16_t ax, ay, bx, by, z;          /* 両端の真ん中（局所、q4） */
    int16_t ux, uy;                     /* 骨の向き（q14） */
    int16_t wa, wb, d;                  /* 両端の幅と厚み（q4） */
    int16_t dep;                        /* 奥行き（遠いほど大きい） */
    uint8_t kind;                       /* 0 体、1 手足、2 肩、3 頭、4 胸の核 */
};
struct dpz {
    int lean, head, dx, bob;
    int a[4][2];
};

static struct dfig s_dfig[2];
static struct dshot s_dsh[SLOTS];
static struct dfx s_dfx[4];
static uint8_t s_dfxn, s_dcaller;
static uint8_t s_dseen[SLOTS], s_dvd[SLOTS];
static uint16_t s_dex = 0xFFFF;
static uint16_t s_dgood_f0, s_dmiss_f0;
static uint8_t s_dgood, s_dmiss;
static uint8_t s_dbeat;                 /* 2 拍で 1 回りの角 */
static int32_t s_dT = -1;               /* 曲の時刻（クロック×256）。止まっているときは −1 */
static struct dhud s_dhud[2];
static uint8_t s_dsk[2][20];            /* 頁ごとに描いた下の帯の鍵 */
static int16_t s_dlp[2][4][2];          /* 打の出どころ（画面）：化身×打の種類 */
static int16_t s_dgp[2][2], s_dbp[2][2];   /* 受けの所、体の所（画面） */

static struct dbx s_dbx[D_NB];
static uint8_t s_dbn, s_dord[D_NB];
static int16_t s_dend[4][2];            /* 手足の先（局所、q4）：手前の手、奥の手、手前の足、奥の足 */
static int s_dfs, s_dcx;                /* 描いている化身の向き（±1）と立つ所の x */
static int16_t s_dLx, s_dLy;            /* 局所の光（q8） */
static int s_dbb[4];                    /* 描いている化身の外形 */

static uint16_t s_dsky[4][18], s_dflo[4][17], s_dring[2][17], s_dsmk[18], s_dseam[17];
static uint16_t s_dpo_sky[18], s_dpo_flo[17], s_dpo_ring[17], s_dpo_bcn;

static int ml(int l, int c)             /* 長さ l × 向き c（q14） */
{
    return (int)(muls16((int16_t)l, (int16_t)c) >> 14);
}

static uint8_t dg(int a)                /* 度を 256 で 1 回りに */
{
    return (uint8_t)((muls16((int16_t)a, 182) + 128) >> 8);
}

static int mixw(int a, int b, int w)    /* a から b へ w（0〜256） */
{
    return a + (int)(muls16((int16_t)(b - a), (int16_t)w) >> 8);
}

COLD static void du_init(void)
{
    static const uint16_t sky[5] = {0x013, 0x213, 0x623, 0xC42, 0xFA5};
    static const uint8_t sky_at[5] = {0, 115, 191, 235, 255};
    static const uint16_t flo[4] = {0x943, 0x422, 0x212, 0x101};
    static const uint8_t flo_at[4] = {0, 31, 128, 255};
    for (unsigned b = 0; b < 18; b++) {
        unsigned v = b * 255U / 18U;
        uint16_t c = ramp(sky, sky_at, v);
        for (unsigned l = 0; l < 4; l++)
            s_dsky[l][b] = lerp12(c, 0xFEC, (int)(l * (5U + v * 7U / 255U) / 3U));
        unsigned v2 = (v * v) >> 8;
        s_dsmk[b] = lerp12(0x423, 0xF95, (int)((v2 * v) >> 12));
    }
    for (unsigned f = 0; f < 17; f++) {
        unsigned y = f < 4 ? 3U * f : 12U + 6U * (f - 4U);
        unsigned v = y * 255U / 88U;
        uint16_t c = ramp(flo, flo_at, v);
        for (unsigned l = 0; l < 4; l++)
            s_dflo[l][f] = lerp12(c, 0xF42, (int)(3U * l));
        s_dring[0][f] = lerp12(0xF94, 0xA42, (int)(v >> 4));
        s_dring[1][f] = 0xFDAU;
        s_dseam[f] = lerp12(0x732, 0x312, (int)(v >> 4) + 2);
    }
}

/* ---------------------------------------------------------------- 対決：骨と箱 */

static int d_w(unsigned act, unsigned dt)       /* 型の重み（0〜256） */
{
    const uint8_t *e = d_env[act];
    if (dt < e[0])
        return (int)divu16((uint32_t)(dt + 1U) << 8, (uint16_t)(e[0] + 1U));
    dt -= e[0];
    if (dt < e[1])
        return 256;
    dt -= e[1];
    if (dt >= e[2])
        return 0;
    unsigned u = 256U - divu16((uint32_t)dt << 8, e[2]);
    return (int)(mulu16((uint16_t)u, (uint16_t)u) >> 8);
}

static void d_pose_at(unsigned act, int w, struct dpz *p)
{
    const struct dpose *s = &d_pose[0], *t = &d_pose[act];
    p->lean = mixw(s->lean, t->lean, w);
    p->head = mixw(s->head, t->head, w);
    p->dx = mixw(s->dx, t->dx, w) * 16;
    p->bob = 0;                         /* 拍の揺れは写しを置く所で */
    for (unsigned i = 0; i < 4; i++)
        for (unsigned j = 0; j < 2; j++)
            p->a[i][j] = mixw(s->a[i][j], t->a[i][j], w);
}

static void db_add(int ax, int ay, int bx, int by, int z, int ux, int uy, int wa, int wb, int d, unsigned kind)
{
    if (s_dbn >= D_NB)
        return;
    struct dbx *b = &s_dbx[s_dbn++];
    b->ax = (int16_t)ax;
    b->ay = (int16_t)ay;
    b->bx = (int16_t)bx;
    b->by = (int16_t)by;
    b->z = (int16_t)z;
    b->ux = (int16_t)ux;
    b->uy = (int16_t)uy;
    b->wa = (int16_t)wa;
    b->wb = (int16_t)wb;
    b->d = (int16_t)d;
    b->dep = (int16_t)((-3 * (ax + bx) + 15 * z) >> 4);   /* −x×0.375＋z×0.94 */
    b->kind = (uint8_t)kind;
}

/* 姿から箱を組み、遠い順に並べる */
static void d_build(const struct dpz *p)
{
    s_dbn = 0;
    uint8_t lean = dg(p->lean);
    int us = isin(lean), uc = icos(lean);       /* 上の向き */
    int ext = -32767;                           /* 脚の縦の長さ（腰の高さ） */
    for (unsigned i = 2; i < 4; i++) {
        int e = ml(272, icos(dg(p->a[i][0]))) + ml(272, icos(dg(p->a[i][1])));
        if (e > ext)
            ext = e;
    }
    int hx = p->dx, hy = ext + 24 - p->bob;
    int mx = hx + ml(160, us), my = hy + ml(160, uc);
    int nx = hx + ml(384, us), ny = hy + ml(384, uc);
    db_add(hx - ml(32, us), hy - ml(32, uc), mx, my, 0, us, uc, 120, 136, 176, 0);     /* 腰 */
    db_add(mx, my, nx, ny, 0, us, uc, 160, 128, 256, 0);                               /* 胸 */
    int px = nx - ml(40, us), py = ny - ml(40, uc);
    for (int z = -168; z <= 168; z += 336)                                             /* 肩 */
        db_add(px - ml(40, us), py - ml(40, uc), px + ml(32, us), py + ml(32, uc), z, us, uc, 120, 96, 96, 2);
    for (unsigned i = 2; i < 4; i++) {                                                 /* 脚 */
        int z = i == 2 ? -80 : 80;
        uint8_t a1 = dg(p->a[i][0]), a2 = dg(p->a[i][1]);
        int d1x = isin(a1), d1y = -icos(a1), d2x = isin(a2), d2y = -icos(a2);
        int kx = hx + ml(272, d1x), ky = hy + ml(272, d1y);
        int ax = kx + ml(272, d2x), ay = ky + ml(272, d2y);
        db_add(hx, hy, kx, ky, z, d1x, d1y, 100, 84, 96, 1);
        db_add(kx, ky, ax, ay, z, d2x, d2y, 84, 64, 84, 1);
        int fx = icos(a2), fy = isin(a2);                                              /* 足の前 */
        db_add(ax - ml(24, fx), ay - ml(24, fy), ax + ml(96, fx), ay + ml(96, fy), z, fx, fy, 56, 44, 72, 1);
        s_dend[i][0] = (int16_t)(ax + ml(64, fx));
        s_dend[i][1] = (int16_t)(ay + ml(64, fy));
    }
    for (unsigned i = 0; i < 2; i++) {                                                 /* 腕 */
        int z = i == 0 ? -136 : 136;
        uint8_t a1 = dg(p->a[i][0]), a2 = dg(p->a[i][1]);
        int d1x = isin(a1), d1y = -icos(a1), d2x = isin(a2), d2y = -icos(a2);
        int sx = nx - ml(48, us), sy = ny - ml(48, uc);
        int ex = sx + ml(192, d1x), ey = sy + ml(192, d1y);
        int wx = ex + ml(192, d2x), wy = ey + ml(192, d2y);
        db_add(sx, sy, ex, ey, z, d1x, d1y, 76, 62, 76, 1);
        db_add(ex, ey, wx, wy, z, d2x, d2y, 62, 56, 64, 1);
        db_add(wx - ml(8, d2x), wy - ml(8, d2y), wx + ml(56, d2x), wy + ml(56, d2y), z, d2x, d2y, 68, 68, 68, 1);
        s_dend[i][0] = (int16_t)(wx + ml(32, d2x));
        s_dend[i][1] = (int16_t)(wy + ml(32, d2y));
    }
    uint8_t hl = dg(p->lean + p->head);
    int qx = nx + ml(136, isin(hl)), qy = ny + ml(136, icos(hl));
    db_add(qx, qy, qx, qy, 0, 0, 0, 0, 0, 0, 3);                                        /* 頭 */
    int cx = mx + ml(112, us) + ml(86, uc), cy = my + ml(112, uc) - ml(86, us);
    db_add(cx, cy, cx, cy, -40, 0, 0, 0, 0, 0, 4);                                      /* 胸の核 */
    for (unsigned i = 0; i < s_dbn; i++) {      /* 遠い順（挿し入れ） */
        unsigned j = i;
        int16_t dp = s_dbx[i].dep;
        while (j && s_dbx[s_dord[j - 1]].dep < dp) {
            s_dord[j] = s_dord[j - 1];
            j--;
        }
        s_dord[j] = (uint8_t)i;
    }
}

static void d_set(unsigned k)
{
    s_dfs = k ? -1 : 1;
    s_dcx = k ? CX + D_FX : CX - D_FX;
    s_dLx = (int16_t)(k ? 154 : -59);           /* 光（−0.45, 0.75, −0.5）を化身の局所に */
    s_dLy = 192;
}

/* 局所の長さ（q4）を、立つ所からの画面の q4 に */
static void d_v(int x, int y, int z, int *sx, int *sy)
{
    int32_t X = muls16((int16_t)x, D_KX) + muls16((int16_t)z, D_KZ);
    int32_t Y = muls16((int16_t)y, D_KY) - muls16((int16_t)x, D_KPX) + muls16((int16_t)z, D_KPZ);
    int xx = (int)(X >> 8);
    *sx = s_dfs > 0 ? xx : -xx;
    *sy = -(int)(Y >> 8);
}

/* ---------------------------------------------------------------- 線の列で塗る
 *
 * 凸の多角形を、短い向きに並べた水平か垂直の線を折り返しでつないだ折れ線 1 本（APLL）で塗る。行ごとの AFRCT は
 * 1 行ごとに MOVE（56 サイクル）が要るが、折れ線は 1 本に点 2 つ（16 サイクルずつ）で済む。線は縦か横にそろえる
 * ので、隣の線と隙間なく並ぶ（斜めの縞は端の丸めで 1 画素の穴が開く）。縦長の面は縦の線で（線の数が少ない方）。
 * 線の端は fill_poly と同じ辺のたどり方なので、隣の面とも合う。写しに書くときは CP からの差（RMOVE・RPLL）で */

static int iabs(int v)
{
    return v < 0 ? -v : v;
}

/* xy：画素の点 n 個（x、y の組。3〜5 点、順に回る）。今の色で */
static void zz_poly(const int16_t *xy, unsigned n)
{
    int16_t t[10];
    int x0 = xy[0], x1 = xy[0], y0 = xy[1], y1 = xy[1];
    for (unsigned i = 1; i < n; i++) {
        int x = xy[2 * i], y = xy[2 * i + 1];
        if (x < x0)
            x0 = x;
        if (x > x1)
            x1 = x;
        if (y < y0)
            y0 = y;
        if (y > y1)
            y1 = y;
    }
    int tr = x1 - x0 < y1 - y0;         /* 縦長：縦の線（x と y を入れ替えて行として数える） */
    const int16_t *v = xy;
    if (tr) {
        for (unsigned i = 0; i < n; i++) {
            t[2 * i] = xy[2 * i + 1];
            t[2 * i + 1] = xy[2 * i];
        }
        v = t;
    }
    int ymin = tr ? x0 : y0, ymax = tr ? x1 : y1;
    if (ymax <= ymin)                   /* 1 本の線ほど：行を 1 つにする */
        ymax = ymin + 1;
    unsigned it = 0;
    for (unsigned i = 1; i < n; i++)
        if (v[2 * i + 1] < v[2 * it + 1])
            it = i;
    unsigned rows = (unsigned)(ymax - ymin);
    uint16_t *w = f_room(5U + 4U * rows);
    if (!w)
        return;
    int rel = s_out != 0;
    uint16_t *o = w + 5;
    int prev = 0, first = 1, par = 0;   /* 前の点の行の中の位置、始めの行か、この行は右から（折り返し） */
    unsigned ia = it, ib = it, na = 0, nb = 0;
    int ya = ymin, yb = ymin, y = ymin;
    int32_t xa = ((int32_t)v[2 * it] << 16) + 0x8000, dxa = 0, xb = xa, dxb = 0;
    while (y < ymax) {
        while (ya <= y && na <= n) {        /* 辺 A：番号の増える向き */
            na++;
            unsigned j = ia + 1U == n ? 0U : ia + 1U;
            int ay0 = v[2 * ia + 1], ay1 = v[2 * j + 1];
            if (ay1 > ay0) {
                dxa = slope(v[2 * j] - v[2 * ia], ay1 - ay0);
                xa = ((int32_t)v[2 * ia] << 16) + 0x8000;
            }
            ya = ay1;
            ia = j;
        }
        while (yb <= y && nb <= n) {        /* 辺 B：番号の減る向き */
            nb++;
            unsigned j = ib ? ib - 1U : n - 1U;
            int by_0 = v[2 * ib + 1], by_1 = v[2 * j + 1];
            if (by_1 > by_0) {
                dxb = slope(v[2 * j] - v[2 * ib], by_1 - by_0);
                xb = ((int32_t)v[2 * ib] << 16) + 0x8000;
            }
            yb = by_1;
            ib = j;
        }
        int ye = ya < yb ? ya : yb;
        if (ye > ymax || ye <= y)
            ye = ymax;
        if (first) {                        /* 始めの行：始めの点へ MOVE。あとは前の点からの差（RPLL） */
            first = 0;
            int l = (int)(xa >> 16), r = (int)(xb >> 16);
            int16_t X = (int16_t)(tr ? y : l), Y = (int16_t)-(tr ? l : y);
            w[0] = rel ? ACRTC_RMOVE : ACRTC_AMOVE;
            w[1] = (uint16_t)(rel ? X - s_cpx : X);
            w[2] = (uint16_t)(rel ? Y - s_cpy : Y);
            w[3] = ACRTC_RPLL | AM;
            o[0] = (uint16_t)(tr ? 0 : r - l);
            o[1] = (uint16_t)(tr ? l - r : 0);
            o += 2;
            prev = r;
            par = 1;
            y++;
            xa += dxa;
            xb += dxb;
        }
        int cnt = ye - y;
        if (cnt <= 0)
            continue;
        y = ye;
        /* 行の頭の辺 p と尻の辺 q。行ごとに入れ替わる（折り返し）ので 2 行ずつ回す。asm の空の文は、GCC が
         * 終わりの値を掛け算（__mulsi3）で出すのを止める */
        int pb = par;                       /* 1：行の頭は辺 B */
        int32_t p = pb ? xb : xa, dp = pb ? dxb : dxa, q = pb ? xa : xb, dq = pb ? dxa : dxb;
#define ZZ_ROW(S, E)                                                        \
        do {                                                                \
            int s_ = (int)((S) >> 16), e_ = (int)((E) >> 16);               \
            if (tr) {               /* 縦の線：右へ 1 つ、線の頭へ、尻へ（ACRTC の y は上向き） */ \
                o[0] = 1;                                                   \
                o[1] = (uint16_t)(prev - s_);                               \
                o[2] = 0;                                                   \
                o[3] = (uint16_t)(s_ - e_);                                 \
            } else {                /* 横の線：下へ 1 つ、線の頭へ、尻へ */ \
                o[0] = (uint16_t)(s_ - prev);                               \
                o[1] = 0xFFFFU;                                             \
                o[2] = (uint16_t)(e_ - s_);                                 \
                o[3] = 0;                                                   \
            }                                                               \
            o += 4;                                                         \
            prev = e_;                                                      \
            p += dp;                                                        \
            q += dq;                                                        \
            __asm__("" : "+d"(p), "+d"(q));                                 \
        } while (0)
        par ^= cnt & 1;
        for (;;) {
            ZZ_ROW(p, q);
            if (!--cnt)
                break;
            ZZ_ROW(q, p);
            if (!--cnt)
                break;
        }
#undef ZZ_ROW
        if (pb) {                           /* 進めた辺を A・B に戻す */
            xb = p;
            xa = q;
        } else {
            xa = p;
            xb = q;
        }
    }
    if (first)
        return;
    w[4] = (uint16_t)((unsigned)(o - (w + 5)) >> 1);
    if (rel) {
        s_cpx = (int16_t)(tr ? ymax - 1 : prev);
        s_cpy = (int16_t)-(tr ? prev : ymax - 1);
    }
    f_end(o);
}

/* 画素の点の多角形（3〜4 点） */
static void zz_px(const int16_t *xy, unsigned n)
{
    zz_poly(xy, n);
}

static unsigned d_tone(int32_t d)       /* 法線と光（q22）：明るい 0、中 1、暗い 2 */
{
    return d > 1468006 ? 0U : d > -419430 ? 1U : 2U;
}

static void d_face(int x0, int y0, int x1, int y1, int x2, int y2, int x3, int y3, unsigned c)
{
    int16_t q[8] = {(int16_t)((x0 + 8) >> 4), (int16_t)((y0 + 8) >> 4), (int16_t)((x1 + 8) >> 4),
                    (int16_t)((y1 + 8) >> 4), (int16_t)((x2 + 8) >> 4), (int16_t)((y2 + 8) >> 4),
                    (int16_t)((x3 + 8) >> 4), (int16_t)((y3 + 8) >> 4)};
    f_color(c);
    zz_poly(q, 4);
}

/* 箱：手前の横の面（中の陰）、目に向く上か下の面、骨が横を向いていれば端の面 */
static void d_box(const struct dbx *b, unsigned g)
{
    int Ax, Ay, Bx, By, Nax, Nay, Nbx, Nby, Zx, Zy;
    d_v(b->ax, b->ay, b->z, &Ax, &Ay);
    d_v(b->bx, b->by, b->z, &Bx, &By);
    int nx = b->uy, ny = -b->ux;                /* 骨に直交（q14） */
    d_v(ml(b->wa >> 1, nx), ml(b->wa >> 1, ny), 0, &Nax, &Nay);
    d_v(ml(b->wb >> 1, nx), ml(b->wb >> 1, ny), 0, &Nbx, &Nby);
    d_v(0, 0, b->d >> 1, &Zx, &Zy);
    int ox = s_dcx << 4, oy = D_YG << 4;
    Ax += ox, Bx += ox, Ay += oy, By += oy;
    {                                           /* 外形 */
        int px = iabs(Nax) > iabs(Nbx) ? iabs(Nax) : iabs(Nbx), py = iabs(Nay) > iabs(Nby) ? iabs(Nay) : iabs(Nby);
        px += iabs(Zx) + 16;
        py += iabs(Zy) + 16;
        int x0 = ((Ax < Bx ? Ax : Bx) - px) >> 4, x1 = ((Ax > Bx ? Ax : Bx) + px) >> 4;
        int y0 = ((Ay < By ? Ay : By) - py) >> 4, y1 = ((Ay > By ? Ay : By) + py) >> 4;
        if (x0 < s_dbb[0])
            s_dbb[0] = x0;
        if (y0 < s_dbb[1])
            s_dbb[1] = y0;
        if (x1 > s_dbb[2])
            s_dbb[2] = x1;
        if (y1 > s_dbb[3])
            s_dbb[3] = y1;
    }
    d_face(Ax - Nax - Zx, Ay - Nay - Zy, Ax + Nax - Zx, Ay + Nay - Zy, Bx + Nbx - Zx, By + Nby - Zy,
           Bx - Nbx - Zx, By - Nby - Zy, g + 1U);
    int32_t kn = muls16((int16_t)nx, 371) + muls16((int16_t)ny, 139);   /* 目の向き（局所）との内積の符号 */
    if (kn) {
        int32_t dl = muls16((int16_t)nx, s_dLx) + muls16((int16_t)ny, s_dLy);
        int sax = Nax, say = Nay, sbx = Nbx, sby = Nby;
        if (kn < 0) {
            dl = -dl;
            sax = -sax, say = -say, sbx = -sbx, sby = -sby;
        }
        d_face(Ax + sax - Zx, Ay + say - Zy, Ax + sax + Zx, Ay + say + Zy, Bx + sbx + Zx, By + sby + Zy,
               Bx + sbx - Zx, By + sby - Zy, g + d_tone(dl));
    }
    int32_t ku = muls16(b->ux, 371) + muls16(b->uy, 139);
    if (ku > 3000000 || ku < -3000000) {
        int Ex = ku > 0 ? Bx : Ax, Ey = ku > 0 ? By : Ay;
        int Nx = ku > 0 ? Nbx : Nax, Ny = ku > 0 ? Nby : Nay;
        int32_t dl = muls16(b->ux, s_dLx) + muls16(b->uy, s_dLy);
        if (ku < 0)
            dl = -dl;
        d_face(Ex - Nx - Zx, Ey - Ny - Zy, Ex + Nx - Zx, Ey + Ny - Zy, Ex + Nx + Zx, Ey + Ny + Zy,
               Ex - Nx + Zx, Ey - Ny + Zy, g + d_tone(dl));
    }
}

/* 縦の軸で回る立方体を少し上から：上の面（明るい）と、手前に向く横の面 */
static void d_cube(int cx, int cy, int r, uint8_t a, unsigned g)
{
    int R = (r * 23) >> 4, h = (r * 22) >> 4;
    int ty = cy - (h >> 1);
    int16_t xy[8], px[4], py[4];
    for (unsigned i = 0; i < 4; i++) {
        uint8_t t = (uint8_t)(a + 32U + 64U * i);
        px[i] = (int16_t)(cx + ml(R, icos(t)));
        py[i] = (int16_t)(ty + ((ml(R, isin(t)) * 5) >> 4));
        xy[2 * i] = px[i];
        xy[2 * i + 1] = py[i];
    }
    g_color(g);
    zz_px(xy, 4);
    for (unsigned i = 0; i < 4; i++) {
        unsigned j = (i + 1U) & 3U;
        uint8_t m = (uint8_t)(a + 64U + 64U * i);
        if (isin(m) <= 0)
            continue;
        xy[0] = px[i];
        xy[1] = py[i];
        xy[2] = px[j];
        xy[3] = py[j];
        xy[4] = px[j];
        xy[5] = (int16_t)(py[j] + h);
        xy[6] = px[i];
        xy[7] = (int16_t)(py[i] + h);
        g_color(g + (icos(m) < 0 ? 1U : 2U));
        zz_px(xy, 4);
    }
}

/* 縦の軸で回る正八面体（高さは r×hk÷4） */
static void d_octa(int cx, int cy, int r, uint8_t a, unsigned g, int hk)
{
    int dl = (int)((a + 32U) & 63U) - 32;
    int w = ml(r, icos((uint8_t)dl)) + 1, fx = ml(r, isin((uint8_t)dl));
    uint8_t col[4] = {(uint8_t)g, (uint8_t)(g + 1U), (uint8_t)(g + 1U), (uint8_t)(g + 2U)};
    octa(cx, cy, w, (r * hk) >> 2, fx, col);
}

/* 縦の軸で回る正四面体（頂を上に） */
static void d_tetra(int cx, int cy, int r, uint8_t a, unsigned g)
{
    int16_t px[3], py[3], xy[6];
    int by = cy + (r >> 1);
    for (unsigned i = 0; i < 3; i++) {
        uint8_t t = (uint8_t)(a + 85U * i);
        px[i] = (int16_t)(cx + ml(r, icos(t)));
        py[i] = (int16_t)(by + ((ml(r, isin(t)) * 5) >> 4));
    }
    for (unsigned i = 0; i < 3; i++) {
        unsigned j = i == 2 ? 0U : i + 1U;
        uint8_t m = (uint8_t)(a + 85U * i + 43U);
        if (isin(m) <= 0)
            continue;
        xy[0] = (int16_t)cx;
        xy[1] = (int16_t)(cy - r);
        xy[2] = px[i];
        xy[3] = py[i];
        xy[4] = px[j];
        xy[5] = py[j];
        g_color(g + (icos(m) < 0 ? 0U : 2U));
        zz_px(xy, 3);
    }
}

/* 弾や升の形（打の種類 1〜4） */
static void d_shape(unsigned t, int cx, int cy, int r, uint8_t a, unsigned g)
{
    switch (t) {
    case 1: d_octa(cx, cy, r, a, g, 5); break;
    case 2: d_cube(cx, cy, r - 1, a, g); break;
    case 3: d_tetra(cx, cy, r, a, g); break;
    default: d_octa(cx, cy, r - 1, a, g, 7); break;
    }
}

/* ---------------------------------------------------------------- 対決：姿の写し
 *
 * 化身の箱を毎回塗り直すと 68000 が間に合わない（1 体 16 箱で 1 フレームの数倍）。1985年のゲームの動きの絵のように、
 * 姿を型ごとに 3 段（構え、途中、打ち切り）に決め、段ごとに箱の縞の命令を写しに書いておき（CP からの差なので
 * 位置によらない）、毎回は頭の AMOVE で置いて写すだけにする。拍の上下の揺れは置く所をずらす。頭は回るので毎回
 * 描き、写しは頭より奥の箱と手前の箱の 2 つに分けて、間に頭を描く。写しは化身ごとに DC_SLOTS 個で、使っていない
 * 順に書き替える */

#define DC_SLOTS 8U
#define DC_W     2000U
struct dslot {
    uint8_t key, ok;                    /* key：型×3＋段（構えは 0） */
    uint16_t age, n, split;             /* 語の数、頭の前で分ける所 */
    int16_t spx, spy;                   /* 分ける所の CP（ACRTC の座標、立つ所が原点のとき） */
    uint8_t scol;
    int16_t hx, hy;                     /* 頭の所（立つ所からの画素） */
    int16_t bb[4];                      /* 外形（立つ所からの画素） */
};
static struct dslot s_dsl[2][DC_SLOTS];
static uint16_t s_dcw[2][DC_SLOTS][DC_W];
static uint16_t s_dage;
static uint8_t s_dfst, s_dsi;           /* 化身を描く段、使う写し */
static uint8_t s_du, s_dfk, s_dfi, s_dfo[2];   /* 1 枚の段、描いている化身の番、箱の番、重ねる順 */

static unsigned d_key(unsigned k)
{
    const struct dfig *f = &s_dfig[k];
    unsigned act = f->act;
    if (!act)
        return 0;
    int w = d_w(act, (uint16_t)(s_fr - f->f0));
    unsigned lv = w < 64 ? 0U : w < 200 ? 1U : 2U;
    return lv ? act * 3U + lv : 0U;
}

/* 写しに 1 つ書く（頭は分ける所の印だけ） */
static void d_rec_item(unsigned k, unsigned i, struct dslot *sl)
{
    const struct dbx *b = &s_dbx[i];
    unsigned g = k ? 12U : 8U;
    if (b->kind < 3) {
        d_box(b, g);
        return;
    }
    int sx, sy;
    d_v(b->ax, b->ay, b->z, &sx, &sy);
    if (b->kind == 3) {
        sl->split = (uint16_t)(s_out - s_cwb);
        sl->spx = s_cpx;
        sl->spy = s_cpy;
        sl->scol = s_ocol;
        sl->hx = (int16_t)((sx + 8) >> 4);
        sl->hy = (int16_t)((sy + 8) >> 4);
        return;
    }
    int cx = (s_dcx << 4) + sx, cy = (D_YG << 4) + sy;     /* 胸の核：小さな菱形 */
    d_face(cx, cy - 40, cx + 28, cy, cx, cy + 40, cx - 28, cy, g + 3U);
}

/* 写しの [a, e) を立つ所から (dx, dy) ずらして流す。CP と色は書き始めの所のもの */
static void d_replay(unsigned k, unsigned a, unsigned e, int cpx, int cpy, unsigned col, int dx, int dy)
{
    unsigned n = e - a;
    if (!n)
        return;
    uint16_t *d = g_room(n + 7U);
    if (col != 0xFFU) {
        uint16_t v = (uint16_t)((col & 15U) * 0x1111U);
        d[0] = ACRTC_WPR | ACRTC_P_CL0;
        d[1] = v;
        d[2] = ACRTC_WPR | ACRTC_P_CL1;
        d[3] = v;
        d += 4;
    }
    d[0] = ACRTC_AMOVE;
    d[1] = (uint16_t)(cpx + dx);
    d[2] = (uint16_t)(cpy - dy);
    memcpy(d + 3, s_dcw[k][s_dsi] + a, 2U * n);
    g_end(d + 3 + n);
    g_reset();
}

static void d_head(unsigned k, int cx, int cy)
{
    unsigned g = k ? 12U : 8U;
    if (k == 0)
        d_cube(cx, cy, 9, (uint8_t)(s_fr * 2U), g);
    else
        d_octa(cx, cy, 10, (uint8_t)(s_fr * 2U + 40U), g, 5);
}

static void d_scrpt(int x, int y, int z, int16_t *out)
{
    int sx, sy;
    d_v(x, y, z, &sx, &sy);
    out[0] = (int16_t)(s_dcx + ((sx + 8) >> 4));
    out[1] = (int16_t)(D_YG + ((sy + 8) >> 4));
}

/* 化身 k の姿 key を、写し si に書き始める（d_set(k) の後で） */
static void d_rec_begin(unsigned k, unsigned key, unsigned si)
{
    struct dslot *sl = &s_dsl[k][si];
    sl->key = (uint8_t)key;
    sl->ok = 0;
    sl->age = s_dage;
    sl->split = 0xFFFF;
    unsigned act = key / 3U, lv = key - act * 3U;
    struct dpz p;
    d_pose_at(act, lv == 1U ? 144 : lv ? 256 : 0, &p);
    d_build(&p);
    s_out = s_cwb = s_dcw[k][si];
    s_oend = s_out + DC_W;
    s_ocol = 0xFF;
    s_ofull = 0;
    s_ckat = 0xFFFFU;
    s_cpx = (int16_t)s_dcx;
    s_cpy = (int16_t)-D_YG;
    s_dbb[0] = s_dbb[1] = 999;
    s_dbb[2] = s_dbb[3] = -999;
    s_dfi = 0;
}

/* 書き終えた：語の数と外形を残し、列に戻す */
static void d_rec_end(unsigned k, unsigned si)
{
    struct dslot *sl = &s_dsl[k][si];
    sl->n = (uint16_t)(s_out - s_cwb);
    s_out = 0;
    if (sl->split > sl->n)
        sl->split = sl->n;
    sl->ok = 1;                         /* 入りきらなかった写しも、入った所までは描ける。次は書き直す */
    if (s_ofull)
        sl->key = 0xFF;
    sl->bb[0] = (int16_t)(s_dbb[0] - s_dcx);
    sl->bb[1] = (int16_t)(s_dbb[1] - D_YG);
    sl->bb[2] = (int16_t)(s_dbb[2] - s_dcx);
    sl->bb[3] = (int16_t)(s_dbb[3] - D_YG);
    if (sl->n > v_v3hit[2])
        v_v3hit[2] = sl->n;             /* いちばん長い写し（重さを見る） */
}

/* 新しい姿の写しは、見せている姿を描き続けながら、1 枚に DJ_ITEMS の箱ずつ書く（書く間に止まらない）。
 * 書いている間は列に戻すので、書く状態（書き先、CP、色、外形、箱の番）をここに預ける。骨（s_dbx）は書き終えるまで
 * ほかで組まない */
#define DJ_ITEMS 8U
static uint8_t s_jk = 0xFF, s_jsl, s_jcol, s_jfull, s_jfi, s_djn;
static uint16_t *s_jout, *s_jend, *s_jcwb;
static int16_t s_jcpx, s_jcpy;
static int s_jbb[4];
static uint8_t s_dshow[2];              /* 化身ごとに、見せている写し */
static uint8_t s_dready;                /* 構えの写しを書いた化身（bit。初めて対決に替えるときに書く） */

static void j_save(void)
{
    s_jout = s_out;
    s_jend = s_oend;
    s_jcwb = s_cwb;
    s_jcol = s_ocol;
    s_jfull = s_ofull;
    s_jcpx = s_cpx;
    s_jcpy = s_cpy;
    for (unsigned i = 0; i < 4; i++)
        s_jbb[i] = s_dbb[i];
    s_jfi = s_dfi;
    s_out = 0;
}

static void j_load(void)
{
    d_set(s_jk);
    s_out = s_jout;
    s_oend = s_jend;
    s_cwb = s_jcwb;
    s_ocol = s_jcol;
    s_ofull = s_jfull;
    s_ckat = 0xFFFFU;
    s_cpx = s_jcpx;
    s_cpy = s_jcpy;
    for (unsigned i = 0; i < 4; i++)
        s_dbb[i] = s_jbb[i];
    s_dfi = s_jfi;
}

/* 化身 k の姿 key を書き始める。写しは見せているもの以外で、いちばん使っていないもの */
static void j_start(unsigned k, unsigned key)
{
    unsigned lru = 0xFF;
    for (unsigned i = 0; i < DC_SLOTS; i++) {
        if (i == s_dshow[k])
            continue;
        if (lru == 0xFF || (uint16_t)(s_dage - s_dsl[k][i].age) > (uint16_t)(s_dage - s_dsl[k][lru].age))
            lru = i;
    }
    s_jk = (uint8_t)k;
    s_jsl = (uint8_t)lru;
    d_set(k);
    d_rec_begin(k, key, lru);
    j_save();
    v_v3hit[1]++;
}

/* 書いている写しに箱を 1 つ書く。書き終えたら 1 */
static int j_step(void)
{
    j_load();
    unsigned k = s_jk;
    if (s_dfi < s_dbn) {
        d_rec_item(k, s_dord[s_dfi], &s_dsl[k][s_jsl]);
        s_dfi++;
        j_save();
        return 0;
    }
    d_rec_end(k, s_jsl);
    s_jk = 0xFF;
    return 1;
}

/* ---------------------------------------------------------------- 対決：様子 */

COLD static void du_fresh(void)
{
    s_sty = D_STY;
    s_syb = D_STRIP - 1;
    s_out = 0;                          /* 書きかけの写しを捨てる */
    s_dfst = 0;
    s_dfk = 2;
    /* 姿の写しは残す（化身の番と姿だけで決まり、席や色によらない）。書きかけの写しは捨てる（ok が 0 のまま。
     * 下で骨を組み直す） */
    s_jk = 0xFF;
    s_djn = 0;
    for (unsigned k = 0; k < 2; k++) {
        struct dfig *f = &s_dfig[k];
        f->seat = (uint8_t)(k ? answerer3() : caller3());
        f->act = 0;
        f->hp = 40;
        f->jk = 0;
    }
    s_dcaller = 0;
    for (unsigned s = 0; s < SLOTS; s++) {
        s_dsh[s].on = 0;
        s_dseen[s] = s_dvd[s] = 0;
    }
    for (unsigned i = 0; i < 4; i++)
        s_dfx[i].on = 0;
    s_dex = 0xFFFF;
    s_dgood = s_dmiss = 0;
    s_fr = (uint16_t)bios_frame;
    s_pok[0] = s_pok[1] = 0;
    s_dhud[0].ok = s_dhud[1].ok = 0;
    tb_clear();
    s_dbeat = 0;
    static const uint8_t lim[4] = {0, 1, 2, 0};     /* 打の種類ごとの手足（突き・振り・蹴り・突き上げ） */
    for (unsigned k = 0; k < 2; k++) {
        d_set(k);
        for (unsigned t = 1; t <= 4; t++) {
            struct dpz p;
            d_pose_at(t, 256, &p);
            d_build(&p);
            const int16_t *e = s_dend[lim[t - 1]];
            d_scrpt(e[0], e[1], lim[t - 1] == 1 ? 136 : -100, s_dlp[k][t - 1]);
        }
        d_scrpt(144, 800, -32, s_dgp[k]);
        d_scrpt(32, 704, 0, s_dbp[k]);
    }
}

static void du_hit(unsigned s, unsigned v)
{
    unsigned to = s_dcaller ^ 1U;
    struct dfig *f = &s_dfig[to];
    struct dfx *x = &s_dfx[s_dfxn];
    s_dfxn = (uint8_t)((s_dfxn + 1U) & 3U);
    x->on = 1;
    x->kind = (uint8_t)(v == J_GOOD ? 1U : v == J_LATE ? 2U : 3U);
    x->to = (uint8_t)to;
    const int16_t *pt = v == J_MISS ? s_dbp[to] : s_dgp[to];
    x->x = pt[0];
    x->y = pt[1];
    x->f0 = s_fr;
    s_dsh[s].on = 0;
    f->act = (uint8_t)(v == J_MISS ? DA_HIT : DA_GUARD);
    f->f0 = s_fr;
    f->jk = x->kind;
    f->jf0 = s_fr;
    int hp = f->hp + (v == J_GOOD ? 3 : v == J_LATE ? 1 : -10);
    f->hp = (uint8_t)(hp < 4 ? 4 : hp > 64 ? 64 : hp);
    if (v == J_MISS) {
        s_dmiss = 1;
        s_dmiss_f0 = s_fr;
    } else if (v == J_GOOD) {
        s_dgood = 1;
        s_dgood_f0 = s_fr;
    }
}

static void du_update(void)
{
    uint16_t fr = (uint16_t)bios_frame;
    s_fr = fr;
    int run = v_play && v_bar >= 0;
    unsigned ph = game_phase();
    s_dT = run ? (int32_t)v_bar * 24576L + (int32_t)ph : -1;
    s_dbeat = run ? (uint8_t)divu16(mulu16((uint16_t)((ph >> 8) % 48U), 256U), 48U) : (uint8_t)(fr * 3U);

    unsigned ca = caller3(), an = answerer3();
    if (s_dfig[0].seat == ca && s_dfig[1].seat == an)
        s_dcaller = 0;
    else if (s_dfig[0].seat == an && s_dfig[1].seat == ca)
        s_dcaller = 1;
    else {
        s_dfig[s_dcaller].seat = (uint8_t)ca;
        s_dfig[s_dcaller ^ 1U].seat = (uint8_t)an;
    }

    struct gridv gv;
    scr_gridv(&gv);
    if (run) {
        unsigned ex = (unsigned)v_bar >> 1;
        if (ex != s_dex) {              /* 新しい掛け合い */
            s_dex = (uint16_t)ex;
            for (unsigned s = 0; s < SLOTS; s++) {
                s_dseen[s] = 0;
                s_dvd[s] = 0;
                s_dsh[s].on = 0;
            }
        }
        int ans = v_bar & 1;
        int32_t base = (int32_t)ex * 2L * 24576L;
        for (unsigned s = 0; s < SLOTS; s++) {
            unsigned t = gv.a[s];
            if (t >= 1U && t <= 4U && !s_dseen[s]) {
                struct dshot *h = &s_dsh[s];
                s_dseen[s] = 1;
                h->on = 1;
                h->type = (uint8_t)t;
                h->from = s_dcaller;
                h->t0 = base + (int32_t)(s * CLK_SLOT * 256U);
                if (!ans && s_dT - h->t0 < (int32_t)(3U * CLK_SLOT * 256U)) {
                    struct dfig *f = &s_dfig[s_dcaller];
                    f->act = (uint8_t)t;
                    f->f0 = fr;
                }
            }
            unsigned v = gv.verdict[s];
            if (v != s_dvd[s]) {
                s_dvd[s] = (uint8_t)v;
                if (ans && (v == J_GOOD || v == J_LATE || v == J_MISS))
                    du_hit(s, v);
            }
            if (s_dsh[s].on && s_dT - s_dsh[s].t0 > 2L * 24576L)
                s_dsh[s].on = 0;
        }
    } else {
        for (unsigned s = 0; s < SLOTS; s++)
            s_dsh[s].on = 0;
        s_dex = 0xFFFF;
    }
    for (unsigned k = 0; k < 2; k++) {
        struct dfig *f = &s_dfig[k];
        if (f->act && !d_w(f->act, (uint16_t)(fr - f->f0)) && (uint16_t)(fr - f->f0) > 8U)
            f->act = 0;
        if (f->jk && (uint16_t)(fr - f->jf0) >= 28U)
            f->jk = 0;
    }
    for (unsigned i = 0; i < 4; i++)
        if (s_dfx[i].on && (uint16_t)(fr - s_dfx[i].f0) >= 26U)
            s_dfx[i].on = 0;
}

/* ---------------------------------------------------------------- 対決：上の帯と下の帯 */

static void d_poly_outline(const int16_t *xy, unsigned n)
{
    uint16_t *p = g_room(5U + 2U * n);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)xy[0];
    p[2] = (uint16_t)-xy[1];
    p[3] = ACRTC_APLL | AM;
    p[4] = (uint16_t)n;
    unsigned w = 5;
    for (unsigned i = 1; i <= n; i++) {
        unsigned j = i == n ? 0U : i;
        p[w++] = (uint16_t)xy[2 * j];
        p[w++] = (uint16_t)-xy[2 * j + 1];
    }
    g_end(p + w);
}

static void du_hud(void)
{
    struct dhud *h = &s_dhud[s_pi];
    int run = v_play && v_bar >= 0;
    uint8_t bar = (uint8_t)(run ? ((unsigned)v_bar + 1U) % 100U : 0U);
    if (h->ok && h->hp0 == s_dfig[0].hp && h->hp1 == s_dfig[1].hp && h->bar == bar && h->cl == s_dcaller
        && h->s0 == s_dfig[0].seat && h->s1 == s_dfig[1].seat)
        return;
    h->ok = 1;
    h->hp0 = s_dfig[0].hp;
    h->hp1 = s_dfig[1].hp;
    h->bar = bar;
    h->cl = s_dcaller;
    h->s0 = s_dfig[0].seat;
    h->s1 = s_dfig[1].seat;
    int top = s_top;
    s_top = 0;
    g_fill(s_pg, MW, 16, 0);
    g_color(3);
    g_rect(0, 15, 255, 15);
    for (unsigned k = 0; k < 2; k++) {
        int x0 = k ? 148 : 24, x1 = k ? 232 : 108;
        g_color(1);
        g_rect(x0 - 2, 3, x1 + 2, 12);
        g_color(6);
        g_rect(x0 - 1, 4, x1 + 1, 11);
        g_color(2);
        g_rect(x0, 5, x1, 10);
        int n = (int)(mulu16(s_dfig[k].hp, 84U) >> 6);
        g_color(4U + k);
        if (n > 0)
            g_rect(k ? x0 : x1 - n, 5, k ? x0 + n : x1, 10);
        g_color(k == s_dcaller ? 4U + k : 3U);
        int lx = k ? 238 : 4;
        big_char(lx, 4, 'U', 1);
        big_char(lx + 8, 4, (char)('1' + (s_dfig[k].seat & 3U)), 1);
    }
    static const int16_t hexa[12] = {116, 1, 140, 1, 145, 7, 140, 14, 116, 14, 111, 7};
    g_color(6);
    fill_poly(hexa, 6, 0);
    g_color(7);
    d_poly_outline(hexa, 6);
    if (bar) {
        unsigned tn = divu16(bar, 10U);
        int x = tn ? 120 : 124;
        if (tn)
            big_char(x, 4, (char)('0' + tn), 1);
        big_char(tn ? x + 8 : x, 4, (char)('0' + bar - 10U * tn), 1);
    }
    s_top = top;
}

/* 升の小さな形（打の種類 1〜4） */
static unsigned d_icon(unsigned t, int cx, int cy, int16_t *xy)
{
    switch (t) {
    case 1:
        xy[0] = (int16_t)cx, xy[1] = (int16_t)(cy - 4), xy[2] = (int16_t)(cx + 4), xy[3] = (int16_t)cy;
        xy[4] = (int16_t)cx, xy[5] = (int16_t)(cy + 4), xy[6] = (int16_t)(cx - 4), xy[7] = (int16_t)cy;
        return 4;
    case 2:
        xy[0] = (int16_t)(cx - 3), xy[1] = (int16_t)(cy - 3), xy[2] = (int16_t)(cx + 3), xy[3] = (int16_t)(cy - 3);
        xy[4] = (int16_t)(cx + 3), xy[5] = (int16_t)(cy + 3), xy[6] = (int16_t)(cx - 3), xy[7] = (int16_t)(cy + 3);
        return 4;
    case 3:
        xy[0] = (int16_t)cx, xy[1] = (int16_t)(cy - 4), xy[2] = (int16_t)(cx + 4), xy[3] = (int16_t)(cy + 3);
        xy[4] = (int16_t)(cx - 4), xy[5] = (int16_t)(cy + 3);
        return 3;
    default:
        xy[0] = (int16_t)(cx - 2), xy[1] = (int16_t)(cy - 4), xy[2] = (int16_t)(cx + 2), xy[3] = (int16_t)(cy - 4);
        xy[4] = (int16_t)(cx + 4), xy[5] = (int16_t)cy, xy[6] = (int16_t)(cx + 2), xy[7] = (int16_t)(cy + 4);
        xy[8] = (int16_t)(cx - 2), xy[9] = (int16_t)(cy + 4), xy[10] = (int16_t)(cx - 4), xy[11] = (int16_t)cy;
        return 6;
    }
}

static void du_strip(void)
{
    struct gridv gv;
    scr_gridv(&gv);
    int run = v_play && v_bar >= 0;
    unsigned ans = run ? ((unsigned)v_bar & 1U) : 0U;
    unsigned step = run ? divu16(game_phase() >> 8, CLK_SLOT) : 0xFFU;
    uint8_t key[20];
    key[0] = (uint8_t)(run ? (ans << 4 | step) : 0xFFU);
    key[1] = (uint8_t)(s_dcaller | (s_dfig[0].seat << 2) | (s_dfig[1].seat << 4));
    for (unsigned i = 0; i < SLOTS; i++) {
        key[2 + i] = gv.a[i];
        key[10 + i] = ans ? gv.verdict[i] : 0U;
    }
    key[18] = key[19] = 0;
    if (!memcmp(key, s_dsk[s_pi], sizeof key))
        return;
    memcpy(s_dsk[s_pi], key, sizeof key);
    int top = s_top;
    s_top = 0;
    g_fill(s_pg + D_STRIP * MW, MW, VIEW_ROWS - D_STRIP, 0);
    g_color(1);
    g_rect(0, D_STRIP, 255, D_STRIP);
    unsigned cc = s_dcaller ? 12U : 8U, ac = s_dcaller ? 8U : 12U;
    for (unsigned i = 0; i < SLOTS; i++) {
        int x = 40 + 22 * (int)i;
        g_color(i == step ? 7U : 2U);
        g_box(x, D_STRIP + 3, x + 17, D_STRIP + 13);
        unsigned t = gv.a[i];
        if (!run || t < 1U || t > 4U)
            continue;
        int16_t xy[12];
        unsigned n = d_icon(t, x + 9, D_STRIP + 8, xy);
        if (!ans) {
            g_color(cc);
            fill_poly(xy, n, 0);
            continue;
        }
        unsigned v = gv.verdict[i];
        if (v == J_MISS) {
            g_color(3);
            g_line(x + 4, D_STRIP + 5, x + 13, D_STRIP + 11);
            g_line(x + 13, D_STRIP + 5, x + 4, D_STRIP + 11);
        } else if (v == J_GOOD || v == J_LATE) {
            g_color(v == J_GOOD ? ac : 3U);
            fill_poly(xy, n, 0);
        } else {
            g_color(cc);
            d_poly_outline(xy, n);
        }
    }
    s_top = top;
}

/* ---------------------------------------------------------------- 対決：地（頁を描くとき） */

static int d_fx_x(int x, int den)       /* 床の点（x、奥行きの分母 z＋145）の画面の x */
{
    return CX + divs16(muls16((int16_t)x, 200), (int16_t)den);
}

static void du_city(void)
{
    s_rng = 0x0B1D;
    int x = -4;
    g_color(1);
    while (x < 260) {
        int edge = x < 128 ? x : 256 - x;
        int hmax = edge < 60 ? 34 : edge < 100 ? 20 : 12;
        unsigned kind = rnd() % 100U;
        if (kind < 22U) {               /* 煙突 */
            int w = 4 + (int)(rnd() % 3U), h = hmax - 6 + (int)(rnd() % 15U);
            int16_t p[8] = {(int16_t)x, D_HZ, (int16_t)(x + 1), (int16_t)(D_HZ - h), (int16_t)(x + w - 1),
                            (int16_t)(D_HZ - h), (int16_t)(x + w), D_HZ};
            fill_poly(p, 4, 0);
            g_rect(x - 1, D_HZ - h - 2, x + w + 1, D_HZ - h);
            x += w + 2 + (int)(rnd() % 5U);
        } else if (kind < 34U && edge > 40) {   /* 冷やしの塔：くびれた形なので行ごとに */
            int w = 22 + (int)(rnd() % 9U), h = 14 + (int)(rnd() % 7U);
            for (int k = 0; k <= h; k++) {
                int v = 2 * k * 64 / h - 64;    /* −64〜64 */
                int r = (w * (40 + ((v * v * 24) >> 12))) >> 7;
                g_rect(x + w / 2 - r, D_HZ - k, x + w / 2 + r, D_HZ - k);
            }
            x += w + 2 + (int)(rnd() % 7U);
        } else if (kind < 46U) {        /* 鉄塔 */
            int w = 8 + (int)(rnd() % 5U), h = hmax + (int)(rnd() % 13U);
            for (int k = 0; k + 4 <= h; k += 4) {
                int a0 = (w * k) / (2 * h), a1 = (w * (k + 4)) / (2 * h);
                g_line(x + a0, D_HZ - k, x + w - a1, D_HZ - k - 4);
                g_line(x + w - a0, D_HZ - k, x + a1, D_HZ - k - 4);
            }
            g_line(x, D_HZ, x + w / 2, D_HZ - h);
            g_line(x + w, D_HZ, x + w / 2, D_HZ - h);
            g_color(4);
            g_rect(x + w / 2, D_HZ - h - 1, x + w / 2, D_HZ - h - 1);
            g_color(1);
            x += w + 1 + (int)(rnd() % 4U);
        } else {                        /* 建物と窓 */
            int w = 8 + (int)(rnd() % 13U), hl = hmax - 14 < 5 ? 5 : hmax - 14;
            int h = hl + (int)(rnd() % (unsigned)(hmax - hl + 1));
            g_rect(x, D_HZ - h, x + w, D_HZ - 1);
            if (rnd() & 1U)
                g_rect(x + 2, D_HZ - h - 3, x + 5, D_HZ - h);
            g_color(3);
            for (int wy = D_HZ - h + 3; wy < D_HZ - 2; wy += 3)
                for (int wx = x + 2; wx < x + w - 1; wx += 3)
                    if (rnd() % 100U < 13U)
                        g_rect(wx, wy, wx, wy);
            g_color(1);
            x += w + (int)(rnd() % 4U);
        }
    }
}

static void du_smoke(void)
{
    /* 煙と湯気：街の高い所から右へ流れる、1 行おきの楕円（色 2） */
    static const uint8_t src[6][2] = {{14, 52}, {40, 60}, {66, 70}, {196, 66}, {222, 56}, {244, 50}};
    g_color(2);
    for (unsigned i = 0; i < 6; i++)
        for (unsigned j = 0; j < 5; j++) {
            int cx = src[i][0] + 4 * (int)j, cy = src[i][1] - 3 - 5 * (int)j;
            int r = 3 + (int)((j * 13U) >> 3);
            fill_ell(cx, cy, r, (r * 11) >> 4);
        }
    for (int y = D_HZ - 5; y < D_HZ; y += 2)    /* 地平の霞 */
        g_rect(0, y, 255, y);
}

static void du_floor(void)
{
    g_color(4);
    static const int16_t zs[] = {-32, -18, -4, 10, 24, 38, 52, 66, 80, 94, 108, 122, 160, 200, 240, 280, 360, 440, 560, 700};
    for (unsigned i = 0; i < sizeof zs / sizeof zs[0]; i++) {
        int y = D_HZ + divs16(9600, (int16_t)(zs[i] + 145));
        if (y > D_HZ && y < D_STRIP)
            g_rect(0, y, 255, y);
    }
    for (int x = -420; x <= 420; x += 30)
        g_line(d_fx_x(x, 65), D_HZ + divs16(9600, 65), d_fx_x(x, 1045), D_HZ + divs16(9600, 1045));
}

static void du_rings(void)
{
    static const uint8_t rr[3] = {64, 68, 26};
    g_color(3);
    for (unsigned k = 0; k < 3; k++) {
        int16_t xy[64];
        for (unsigned i = 0; i < 32; i++) {
            uint8_t t = (uint8_t)(i * 8U);
            int den = ml(rr[k], isin(t)) + 151;
            xy[2 * i] = (int16_t)d_fx_x(ml(rr[k], icos(t)), den);
            xy[2 * i + 1] = (int16_t)(D_HZ + divs16(9600, (int16_t)den));
        }
        d_poly_outline(xy, 32);
    }
    for (unsigned i = 0; i < 16; i++) {         /* 内と外の輪の間の破線 */
        uint8_t t = (uint8_t)(i * 16U);
        int c = icos(t), s = isin(t);
        for (int r = 28; r < 64; r += 9) {
            int d0 = ml(r, s) + 151, d1 = ml(r + 4, s) + 151;
            g_line(d_fx_x(ml(r, c), d0), D_HZ + divs16(9600, (int16_t)d0),
                   d_fx_x(ml(r + 4, c), d1), D_HZ + divs16(9600, (int16_t)d1));
        }
    }
}

/* ---------------------------------------------------------------- 対決：弾と当たり */

static void d_shot_pos(const struct dshot *h, int32_t dt, int *x, int *y)
{
    int u = dt <= 0 ? 0 : dt >= 24576L ? 256 : (int)divu16((uint32_t)dt, 96U);
    const int16_t *a = s_dlp[h->from][h->type - 1U], *b = s_dgp[h->from ^ 1U];
    *x = a[0] + (int)(muls16((int16_t)(b[0] - a[0]), (int16_t)u) >> 8);
    *y = a[1] + (int)(muls16((int16_t)(b[1] - a[1]), (int16_t)u) >> 8) - ml(22, isin((uint8_t)(u >> 1)));
}

static void d_shots(void)
{
    if (s_dT < 0)
        return;
    for (unsigned s = 0; s < SLOTS; s++) {
        const struct dshot *h = &s_dsh[s];
        if (!h->on || s_dT < h->t0)
            continue;
        unsigned g = h->from ? 12U : 8U;
        int x = 0, y = 0;
        int16_t tr[10];                 /* 尾：少し前の 4 か所 */
        unsigned n = 0;
        for (int k = 4; k >= 0; k--) {
            int32_t dt = s_dT - h->t0 - (int32_t)k * 700L;
            if (dt < 0)
                continue;
            d_shot_pos(h, dt, &x, &y);
            tr[2 * n] = (int16_t)x;
            tr[2 * n + 1] = (int16_t)y;
            n++;
        }
        if (n >= 2) {
            g_color(g + 3U);
            uint16_t *p = g_room(5U + 2U * n);
            p[0] = ACRTC_AMOVE;
            p[1] = (uint16_t)tr[0];
            p[2] = (uint16_t)-tr[1];
            p[3] = ACRTC_APLL | AM;
            p[4] = (uint16_t)(n - 1U);
            for (unsigned i = 1; i < n; i++) {
                p[3 + 2 * i] = (uint16_t)tr[2 * i];
                p[4 + 2 * i] = (uint16_t)-tr[2 * i + 1];
            }
            g_end(p + 3 + 2 * n);
            dirty(tr[0] < x ? tr[0] : x, tr[1] < y ? tr[1] : y, tr[0] > x ? tr[0] : x, tr[1] > y ? tr[1] : y);
        }
        d_shape(h->type, x, y, 6, (uint8_t)(s_fr * 5U + s * 40U), g);
        dirty(x - 8, y - 9, x + 8, y + 9);
    }
}

static const int8_t d_spk[12][2] = {
    {60, -100}, {100, -60}, {120, 10}, {90, 70}, {40, -120}, {-30, -110},
    {-80, -80}, {-110, 0}, {70, -30}, {20, 60}, {110, -110}, {-60, 50},
};

static void d_fx(void)
{
    for (unsigned i = 0; i < 4; i++) {
        const struct dfx *e = &s_dfx[i];
        if (!e->on)
            continue;
        int a = (int)(uint16_t)(s_fr - e->f0);
        int cx = e->x, cy = e->y;
        int x0 = cx, y0 = cy, x1 = cx, y1 = cy;
        if (e->kind != 3) {             /* 波紋：縦の楕円が広がる */
            int big = e->kind == 1 ? 16 : 7;
            for (int lag = 0; lag <= 4; lag += 4) {
                int b = a - lag;
                if (b < 0 || b > 22)
                    continue;
                int ry = ((5 + ((b * 3) >> 1)) * big) >> 4;
                if (ry < 2)
                    ry = 2;
                int rx = (ry >> 2) + 1;
                int16_t xy[32];
                for (unsigned k = 0; k < 16; k++) {
                    uint8_t t = (uint8_t)(k * 16U);
                    xy[2 * k] = (int16_t)(cx + ml(rx, icos(t)));
                    xy[2 * k + 1] = (int16_t)(cy + ml(ry, isin(t)));
                }
                g_color(b < 7 && e->kind == 1 ? 5U : 7U);
                d_poly_outline(xy, 16);
                if (cx - rx < x0)
                    x0 = cx - rx;
                if (cx + rx > x1)
                    x1 = cx + rx;
                if (cy - ry < y0)
                    y0 = cy - ry;
                if (cy + ry > y1)
                    y1 = cy + ry;
            }
        }
        if (a < 18) {                   /* 火花：受けた化身の後ろへ */
            unsigned n = e->kind == 2 ? 6U : 12U;
            int bias = e->to ? 50 : -50;
            g_color(a < 6 ? 5U : 7U);
            uint16_t *p = g_room(6U * n);
            for (unsigned k = 0; k < n; k++) {
                int dx = d_spk[k][0] + bias, dy = d_spk[k][1];
                int b0 = a > 3 ? a - 3 : 0;
                int sx0 = cx + (int)(muls16((int16_t)dx, (int16_t)(b0 * 9)) >> 10);
                int sy0 = cy + (int)(muls16((int16_t)dy, (int16_t)(b0 * 9)) >> 10) + ((b0 * b0) >> 4);
                int sx1 = cx + (int)(muls16((int16_t)dx, (int16_t)(a * 9)) >> 10);
                int sy1 = cy + (int)(muls16((int16_t)dy, (int16_t)(a * 9)) >> 10) + ((a * a) >> 4);
                p[0] = ACRTC_AMOVE;
                p[1] = (uint16_t)sx0;
                p[2] = (uint16_t)-sy0;
                p[3] = ACRTC_ALINE | AM;
                p[4] = (uint16_t)sx1;
                p[5] = (uint16_t)-sy1;
                p += 6;
                if (sx1 < x0)
                    x0 = sx1;
                if (sx1 > x1)
                    x1 = sx1;
                if (sy1 < y0)
                    y0 = sy1;
                if (sy1 > y1)
                    y1 = sy1;
            }
            g_end(p);
        }
        dirty(x0 - 1, y0 - 1, x1 + 1, y1 + 1);
    }
    for (unsigned k = 0; k < 2; k++) {  /* 判定の字 */
        const struct dfig *f = &s_dfig[k];
        if (!f->jk)
            continue;
        static const char *const w[3] = {"GUARD", "LATE", "MISS"};
        const char *t = w[f->jk - 1U];
        int sc = f->jk == 3 ? 2 : 1, n = f->jk == 1 ? 5 : 4;
        int age = (int)(uint16_t)(s_fr - f->jf0);
        int x = s_dgp[k][0] - 4 * sc * n, y = s_dgp[k][1] - 34 - (age >> 1);
        if (x < 0)
            x = 0;
        if (x > 255 - 8 * sc * n)
            x = 255 - 8 * sc * n;
        if (y < D_STY)
            y = D_STY;
        g_color(f->jk == 3 ? 5U : (age & 2) ? 7U : 5U);
        for (int i = 0; i < n; i++)
            big_char(x + 8 * sc * i, y, t[i], sc);
        dirty(x, y, x + 8 * sc * n - 1, y + 8 * sc - 1);
    }
}

/* ---------------------------------------------------------------- 対決：色の表 */

/* 化身の色：席の色を夕暮れの灰に寄せて落ち着かせ、明るい・中・暗いの段をはっきり。光は席の光の色 */
static void d_tones(unsigned s, uint16_t *c)
{
    uint16_t m = lerp12(s_seat_pal[s][0], 0x987, 6);
    c[0] = lerp12(m, 0xFEC, 7);
    c[1] = m;
    c[2] = lerp12(m, 0x113, 9);
    c[3] = lerp12(s_seat_pal[s][2], WHITE, 5);
}

/* 表は 2 つの席の色が同じなら組み直さない（中身は決まった形）。毎フレームは写して、光る所の色だけ差し替える */
static void du_tb_build(unsigned slot)
{
    struct tcache *t = &s_tc[slot];
    unsigned s0 = s_dfig[0].seat & 3U, s1 = s_dfig[1].seat & 3U;
    uint8_t key = (uint8_t)(0x80U | s0 << 2 | s1);
    if (t->ok == TC_DUEL && t->pkey == key)
        return;
    s_ct = t;
    t->ok = TC_DUEL;
    t->pkey = key;
    t->nw = 0;
    t->nirq = 0;
    t->ng = 0;
    uint16_t c[16] = {s_dsky[0][0], 0x213, s_dsmk[0], 0xFB5, 0xF21, 0xFFD, 0x101, 0xFC4};
    d_tones(s0, c + 8);
    d_tones(s1, c + 12);
    uint16_t *p = tc_at(16, 16);
    put(p, 0, c, 16);
    s_dpo_sky[0] = (uint16_t)(p - t->w + 1);
    s_dpo_bcn = (uint16_t)(p - t->w + 9);
    for (unsigned b = 1; b < 18; b++) {
        p = tc_at(16U + 4U * b, 2);
        p[0] = 0;
        p[1] = s_dsky[0][b];
        p[2] = 4;
        p[3] = s_dsmk[b];
        s_dpo_sky[b] = (uint16_t)(p - t->w + 1);
    }
    for (unsigned f = 0; f < 17; f++) {
        p = tc_at(f < 4 ? 88U + 3U * f : 100U + 6U * (f - 4U), 3);
        p[0] = 0;
        p[1] = s_dflo[0][f];
        p[2] = 6;
        p[3] = s_dring[0][f];
        p[4] = 8;
        p[5] = s_dseam[f];
        s_dpo_flo[f] = (uint16_t)(p - t->w + 1);
        s_dpo_ring[f] = (uint16_t)(p - t->w + 3);
    }
    uint16_t sc[7] = {0x101, 0x445, 0x323, 0xFC4, 0xFD7, c[8], c[12]};
    static const uint8_t si[7] = {0, 1, 2, 3, 7, 8, 12};
    p = tc_at(D_STRIP, 7);
    for (unsigned i = 0; i < 7; i++) {
        p[2 * i] = (uint16_t)(si[i] * 2U);
        p[2 * i + 1] = sc[i];
    }
}

static void du_table(uint16_t *top)
{
    unsigned s0 = s_dfig[0].seat & 3U, s1 = s_dfig[1].seat & 3U;
    static const uint16_t hud[16] = {0x112, 0xBBD, 0x223, 0x557, 0, 0, BLACK, 0xFC4,
                                     0x557, 0x557, 0x557, 0x557, 0x557, 0x557, 0x557, WHITE};
    for (unsigned i = 0; i < 16; i++)
        top[i] = hud[i];
    uint16_t t0[4], t1[4];
    d_tones(s0, t0);
    d_tones(s1, t1);
    top[4] = t0[0];
    top[5] = t1[0];
    uint16_t fr = (uint16_t)bios_frame;
    unsigned gl = 0, mlv = 0;
    if (s_dgood) {
        unsigned a = (uint16_t)(fr - s_dgood_f0);
        if (a >= 8U)
            s_dgood = 0;
        else
            gl = 3U - (a * 3U >> 3);
    }
    if (s_dmiss) {
        unsigned a = (uint16_t)(fr - s_dmiss_f0);
        if (a >= 12U)
            s_dmiss = 0;
        else
            mlv = 3U - (a >> 2);
    }
    unsigned slot = view_page() & 1U;
    const struct tcache *t = &s_tc[slot];
    if (t->ok != TC_DUEL)               /* 替わり目は、前の型（走る道）が組んだ表が残っている */
        du_tb_build(slot);
    uint16_t *d = view_t_blk(t->first, t->w, t->nw, t->nirq);
    if (d) {
        if (gl)
            for (unsigned b = 0; b < 18; b++)
                d[s_dpo_sky[b]] = s_dsky[gl][b];
        if (mlv)
            for (unsigned f = 0; f < 17; f++)
                d[s_dpo_flo[f]] = s_dflo[mlv][f];
        if (s_bt)
            for (unsigned f = 0; f < 17; f++)
                d[s_dpo_ring[f]] = s_dring[1][f];
        d[s_dpo_bcn] = (fr & 32U) ? 0xF21U : 0x511U;
    }
    if (s_bt)
        s_bt--;
}

/* ---------------------------------------------------------------- 対決：1 枚を段に分けて */

enum { DU_BEGIN, DU_SHADOW, DU_FIG, DU_JOB, DU_FX, DU_TABLE, DU_DONE };

static int du_unit(void)
{
    switch (s_du) {
    case DU_BEGIN: {
        unsigned pi = s_pi;
        if (pg_begin()) {
            s_dhud[pi] = s_dhud[pi ^ 1U];
            memcpy(s_dsk[pi], s_dsk[pi ^ 1U], sizeof s_dsk[0]);
        }
        du_update();
        s_top = 0;
        du_hud();
        du_strip();
        area_top(D_STY);
        s_top = D_STY;
        s_dfo[0] = (uint8_t)(s_dcaller ^ 1U);   /* 打つ側を後に（手前に）重ねる */
        s_dfo[1] = s_dcaller;
        s_dfk = 0;
        s_dfst = 0;
        s_du = DU_SHADOW;
        return 1;
    }
    case DU_SHADOW:
        g_color(6);
        fill_ell(CX - D_FX, D_YG + 2, 24, 5);
        fill_ell(CX + D_FX, D_YG + 2, 24, 5);
        s_du = DU_FIG;
        break;
    case DU_FIG: {
        if (s_dfk >= 2) {
            s_du = DU_JOB;
            break;
        }
        unsigned k = s_dfo[s_dfk];
        struct dslot *sl = &s_dsl[k][s_dsi];
        int sw = isin(s_dbeat), dy = -(int)((mulu16((uint16_t)(sw < 0 ? -sw : sw), 2U) + 8192U) >> 14);
        switch (s_dfst) {
        case 0: {                       /* 写しを探す。なければ書き始め、書き終えるまで前の姿を見せる */
            unsigned key = d_key(k);
            s_dage++;
            for (unsigned i = 0; i < DC_SLOTS; i++) {
                struct dslot *c = &s_dsl[k][i];
                if (c->ok && c->key == key) {
                    c->age = s_dage;
                    s_dsi = s_dshow[k] = (uint8_t)i;
                    d_set(k);
                    s_dfst = 2;
                    v_v3hit[0]++;
                    return -1;
                }
            }
            if (s_jk == 0xFF)
                j_start(k, key);
            if (s_dsl[k][s_dshow[k]].ok) {
                s_dsi = s_dshow[k];
                s_dsl[k][s_dsi].age = s_dage;
                d_set(k);
                s_dfst = 2;
                return -1;
            }
            s_dfst = 1;                 /* 見せる姿がない：書いている写しを今書き終える */
            break;
        }
        case 1:
            if (s_jk == 0xFF || j_step())
                s_dfst = 0;             /* 書き終えた：探し直す */
            break;
        case 2:                         /* 頭より奥の箱と頭 */
            if (sl->ok) {
                d_replay(k, 0, sl->split, s_dcx, -D_YG, 0xFFU, 0, dy);
                d_head(k, s_dcx + sl->hx, D_YG + sl->hy + dy);
            }
            s_dfst = 3;
            break;
        default:                        /* 頭より手前の箱 */
            if (sl->ok) {
                d_replay(k, sl->split, sl->n, sl->spx, sl->spy, sl->scol, 0, dy);
                int hx = s_dcx + sl->hx, hy = D_YG + sl->hy + dy;
                int x0 = s_dcx + sl->bb[0], x1 = s_dcx + sl->bb[2], y0 = D_YG + sl->bb[1] + dy;
                if (hx - 13 < x0)
                    x0 = hx - 13;
                if (hx + 13 > x1)
                    x1 = hx + 13;
                if (hy - 15 < y0)
                    y0 = hy - 15;
                dirty(x0, y0, x1, D_YG + sl->bb[3] + 1);
            }
            s_dfk++;
            s_dfst = 0;
            break;
        }
        break;
    }
    case DU_JOB:                        /* 新しい姿の写しを少し書き進める */
        if (s_jk == 0xFF || s_djn >= DJ_ITEMS) {
            s_djn = 0;
            s_du = DU_FX;
            break;
        }
        s_djn++;
        j_step();
        break;
    case DU_FX:
        d_shots();
        d_fx();
        s_du = DU_TABLE;
        break;
    case DU_TABLE:
        du_tb_build(s_pi);
        s_du = DU_DONE;
        return 0;
    default:
        return 0;
    }
    return -1;
}

static int du_frame(unsigned step)
{
    if (step == 0)
        s_du = DU_BEGIN;
    if (step + 1U > v_v3steps)
        v_v3steps = (uint16_t)(step + 1U);
    for (;;) {
        if (s_du != DU_BEGIN && lines() > BUDGET)
            return 1;
        unsigned l = lines();
        unsigned pu = s_du == DU_BEGIN ? 0U : s_du == DU_SHADOW ? 1U : s_du == DU_FIG ? (s_dfst == 1U ? 5U : s_dfst < 3U ? 2U : 3U)
                      : s_du == DU_JOB ? 5U
                      : s_du == DU_FX ? 4U : 7U;
        if (s_du == DU_TABLE)
            v_v3sum[8]++;
        int r = du_unit();
        prof3(pu, l);
        if (r >= 0)
            return r;
    }
}

COLD static int du_full(unsigned pg, unsigned pi, unsigned step)
{
    s_pg = pg;
    s_pi = (uint8_t)pi;
    s_top = 0;
    switch (step) {
    case 0: du_city(); return 1;
    case 1: du_smoke(); return 1;
    case 2: du_floor(); return 1;
    case 3: du_rings(); return 1;
    default:
        if (s_dready != 3U) {           /* 初めて対決に替えるとき：2 人の構えの写しを、箱 1 つずつ書く（替える前の型を
                                         * 見せている間に。起動を遅らせず、替えた直後に絵が止まらない） */
            if (s_jk == 0xFF) {
                j_start(s_dready & 1U, 0);
                return 1;
            }
            unsigned k = s_jk, si = s_jsl;
            if (j_step()) {
                s_dshow[k] = (uint8_t)si;
                s_dready |= (uint8_t)(1U << k);
            }
            return 1;
        }
        s_dhud[pi].ok = 0;
        memset(s_dsk[pi], 0xEE, sizeof s_dsk[0]);
        du_hud();
        du_strip();
        g_copy_rect(STORE, pg + D_STY * MW, MW, D_STRIP - D_STY);
        s_pok[pi] = 1;
        s_pok[pi ^ 1U] = 0;
        s_dn[pi] = 0;
        s_xn[pi] = 0;
        du_tb_build(pi);
        return 0;
    }
}

/* ---------------------------------------------------------------- views.c から */

COLD void v3_fresh(unsigned view)
{
    if (view == VIEW_DUEL)
        du_fresh();
    else
        rd_fresh();
}

COLD int v3_full(unsigned view, unsigned pg, unsigned pi, unsigned step)
{
    if (view == VIEW_DUEL)
        return du_full(pg, pi, step);
    s_pg = pg;
    s_pi = (uint8_t)pi;
    s_top = 0;
    switch (step) {
    case 0:
        rd_sky();
        return 1;
    case 1:
        rd_city();
        return 1;
    case 2: rd_road(75, 94); return 1;
    case 3: rd_road(95, 114); return 1;
    case 4: rd_road(115, 134); return 1;
    case 5: rd_road(135, 154); return 1;
    case 6: rd_road(155, 174); return 1;
    case 7: rd_road(175, 191); return 1;
    default:
        s_hud[pi].ok = 0;
        rd_hud();
        g_copy_rect(STORE, pg + ST_Y0 * MW, MW, VIEW_ROWS - ST_Y0);
        s_pok[pi] = 1;
        s_pok[pi ^ 1U] = 0;
        s_dn[pi] = 0;
        s_xn[pi] = 0;
        tb_build(pi);
        return 0;
    }
}

int v3_frame(unsigned view, unsigned pg, unsigned pi, unsigned shown, unsigned step)
{
    s_l0 = REG_VIDEO_LINE & 0x1FFU;
    s_pg = pg;
    s_pi = (uint8_t)pi;
    s_shown = shown;
    return view == VIEW_DUEL ? du_frame(step) : rd_frame(step);
}

void v3_table(unsigned view, uint16_t *top)
{
    if (view == VIEW_DUEL)
        du_table(top);
    else
        rd_table(top);
}

void v3_beat(unsigned downbeat)
{
    s_bt = downbeat ? 8U : 5U;
}

void v3_text(void)
{
    s_hud[0].ok = s_hud[1].ok = 0;
    s_dhud[0].ok = s_dhud[1].ok = 0;
}
