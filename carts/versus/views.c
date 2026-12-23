/* views.c：画の型（README.md §06「画の型」）。
 *
 * 上演は 20 分のオーディオビジュアルのセットなので、卓の画面（型 0、gfx.c）のほかに、同じ曲と掛け合いに応える
 * 全画面の型を持ち、16 チャンネル目の CC で切り替える（拍の頭で。止まっているときはすぐ）。名前と見立ては仮 [P]：
 *   1 柱  全画面の帯の柱。自分の音の帯 16 本を真ん中の行から上下に伸ばし、聞いたほかの席の音をその席の色で重ねる。
 *         縦の階調はラスタのパレット。
 *   2 輪  MIDI の輪。台数分の席を円に並べ、打った音の便りが輪を次の席へ回る（DR-017 の輪そのもの）。真ん中は
 *         8 ステップの呼び（内の 4 重）と返し（外の 4 重）の文字盤で、針が小節を 1 周する。
 *   3 縞  ラスタの縞。席ごとの色の帯が小節に合わせて上下に揺れ、打つと跳ねて光る。帯は画素を描かず、HBlank の
 *         割込みで地の色を行ごとに替えるだけ。真ん中に呼ぶ席の札（10 倍の字。色は行ごとの金属の階調）。
 *   4 波  全画面のスコープ。自分の音の波形の残光 5 本（新しい線ほど明るい）と、聞いたほかの席の音の線 2 本。
 *         横の目盛りはラスタの行、縦の目盛りは線。
 *   5 升  大きなステップの格子。8 ステップ×4 段で、段の上半分が呼び、下半分が返し。再生の線はグラフィック
 *         カーソル（升の幅。色の番号を $F と XOR）。
 *   6 字  大きな字。呼ぶ席の札（10 倍）、いま鳴った音の名前（6 倍）、番の札と速さ（3 倍）。
 *   （7 線・8 残・9 拡はこのファイルの後ろ、10 道（3D）は views3d.c）
 *
 * 頁：どの型も、VRAM の空いた所に置いた 2 つの頁（256×192）の片方に描き、上・基本・下の 3 つの分割画面の開始
 * 番地を、その頁の続いた行に向けて 1 枚に見せる。新しい型は見えていない頁に全部を描き、描き終えたら頁を替える
 * （描いている途中を見せない）。色の表を先に替え、次のフレームで頁を替える（表は 1 フレーム遅れて効くため）。
 * 同じ型でも約 4 秒ごとに裏の頁へ描き直して替えるので、ベンドで VRAM や字が崩れても戻る（README.md §06 の崩れ
 * から戻す、と同じ考え）。卓の画面に戻るときは、表示のレジスタと卓の画面を全部描き直す（gfx_reinit）。
 *
 * 切り替えは拍の頭にそろえる：頼まれたら、拍の 3 クロック前（view_cue）で描き始め、描き終えた次の次のフレームで
 * 頁を替える。
 */
#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "fc85.h"
#include "vs.h"

#define PAGE0    32768U                 /* 型の頁の語番地（卓の画面・字の型・見張りより後ろ。2 頁で 57,344 まで） */
#define PWORDS   (MW * VIEW_ROWS)       /* 1 頁 12,288 語 */
#define REFRESH  240U                   /* 同じ型を裏の頁に描き直して替える間（フレーム、約 4 秒） */
#define WHITE    0xFFFU
#define BLACK    0x000U

uint8_t v_view;                         /* 見せている型（VIEW_*） */
uint8_t v_view_want;                    /* 頼まれた型 */
uint16_t v_view_flips;                  /* 頁を替えた数（試験） */
uint16_t v_view_frames;                 /* 型の列を描き終えた数（試験） */
static uint8_t s_arm, s_go;             /* 頼まれた／拍の頭が来る */
static uint8_t s_next = 0xFF;           /* 裏の頁に描いている型（0xFF はなし） */
static uint8_t s_page;                  /* 見せている頁 */
static uint8_t s_flip;                  /* 描き終えた：1 は色の表を替える、2 は頁を替える */
static uint8_t s_step, s_fstep;         /* 裏の頁に描く段、今のフレームの段 */
static uint8_t s_tab;                   /* 色の表を組む型 */
static uint16_t s_age;                  /* 今の頁を見せてからのフレーム */
static uint8_t s_key;                   /* 頁を描いたときの席と台数 */
static uint8_t s_pflip;                 /* 3D の型：見えていない頁に 1 枚を描き終えた（次の空きで頁を替える） */
static uint8_t s_ahead;                 /* 場面：その次の 1 枚を、頁を替える前に書き始めた（いま見せている頁に描く） */
static uint8_t s_pnext;                 /* その 1 枚も書き終えた */
static uint16_t s_3d;                   /* 3D の型と場面：今の 1 枚の段 */

static unsigned page_addr(unsigned p)
{
    return p ? PAGE0 + PWORDS : PAGE0;
}

static uint8_t key_now(void)
{
    return (uint8_t)((v_seat & 3U) | ((unsigned)v_units << 2));
}

static unsigned slen(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}

/* 席の色：体、陰、差し色（raster.c の s_seat_pal。席がないときは灰） */
static uint16_t c_body(unsigned k)
{
    return k < 4 ? s_seat_pal[k][0] : 0x667U;
}
static uint16_t c_shade(unsigned k)
{
    return k < 4 ? s_seat_pal[k][1] : 0x334U;
}
static uint16_t c_acc(unsigned k)
{
    return k < 4 ? s_seat_pal[k][2] : 0xAABU;
}

static unsigned caller(void)
{
    return g_look.seat_a < 4 ? g_look.seat_a : (v_seat & 3U);
}
static unsigned answerer(void)
{
    return g_look.seat_b < 4 ? g_look.seat_b : (v_seat & 3U);
}

/* 共通の光 */
static uint8_t s_fl[4];                 /* 席ごとの打った光（0〜12） */
static uint8_t s_beat;                  /* 拍の光（0〜8） */
static uint8_t s_wseat = 0xFF, s_wtype; /* いちばん新しく鳴った音の席と種類（字の型） */

/* 光（0〜12）を 4 段に */
static unsigned fl_lv(unsigned f)
{
    return (f + 3U) >> 2;
}

/* ---------------------------------------------------------------- 起動のときに作る色の表
 * 68000 の 1 行は約 500 クロックしかないので、色の混ぜ（lerp12）は毎フレーム呼ばず、席の色から起動のときに引く表を
 * 作っておく（卓の画面の raster.c と同じ考え）。毎フレームの色の表は、ここから引いて並べるだけ */

static uint16_t s_chrome[4][2][10];     /* 金属の縦の階調：上が白、席の色を通って、下に差し色が返る。[1] は拍で明るく */
static uint16_t s_bgsh[4][8];           /* 地：黒から席の陰へ（0〜7） */
static uint16_t s_bar6[4][4][6];        /* 縞の帯（4 行ずつ 6 段）：打った光の 4 段 */
static uint16_t s_word6[4][4][6];       /* 字の型の鳴った音の名前（8 行ずつ 6 段）：打った光の 4 段 */
static uint8_t s_st_u[VIEW_ROWS / 2U];  /* 縞の 2 行ごとの、真ん中からの隔たり（0〜6） */
static void wr_prep(void);
static void ec_prep(void);
static void zm_prep(void);

COLD void view_init(void)
{
    for (unsigned k = 0; k < 4; k++) {
        uint16_t b = c_body(k), s = c_shade(k), a = c_acc(k);
        const uint16_t ch[10] = {WHITE, lerp12(WHITE, b, 5), lerp12(WHITE, b, 10), b, lerp12(b, s, 9),
                                 lerp12(s, BLACK, 6), lerp12(s, a, 7), lerp12(b, a, 10), lerp12(a, WHITE, 6),
                                 lerp12(a, WHITE, 11)};
        for (unsigned i = 0; i < 10; i++) {
            s_chrome[k][0][i] = ch[i];
            s_chrome[k][1][i] = lerp12(ch[i], WHITE, 7);
        }
        for (unsigned j = 0; j < 8; j++)
            s_bgsh[k][j] = lerp12(BLACK, s, (int)j);
        /* 縞の帯：暗い縁、体、光、差し色、陰、暗い縁 */
        const uint16_t bar[6] = {lerp12(s, BLACK, 8), b, lerp12(a, WHITE, 10), lerp12(b, a, 8), s,
                                 lerp12(s, BLACK, 10)};
        const uint16_t word[6] = {lerp12(a, WHITE, 8), a, lerp12(a, b, 8), b, lerp12(b, s, 8), s};
        music_step();
        for (unsigned f = 0; f < 4; f++)
            for (unsigned i = 0; i < 6; i++) {
                s_bar6[k][f][i] = f ? lerp12(bar[i], WHITE, (int)(4U * f)) : bar[i];
                s_word6[k][f][i] = f ? lerp12(word[i], WHITE, (int)(4U * f)) : word[i];
            }
    }
    for (unsigned s = 0; s < VIEW_ROWS / 2U; s++) {
        int d = 2 * (int)s - 96;
        unsigned u = (unsigned)(d < 0 ? -d : d) >> 4;
        s_st_u[s] = (uint8_t)(u > 6 ? 6 : u);
    }
    wr_prep();
    ec_prep();
    zm_prep();
    v3_init();
}

/* ---------------------------------------------------------------- 色の表を組む道具 */

static uint16_t *s_tw, *s_tend, *s_tf;
static unsigned s_tn;
#define T_MAXIRQ 60U

/* 行 y で n 色を替える割込みを足す（行は増える順。最初の割込みは y ≥ 4）。入らなければ 0 */
static int t_at(unsigned y, unsigned n)
{
    if (s_tn >= T_MAXIRQ || s_tw + 3U + 2U * n > s_tend)
        return 0;
    if (s_tn == 0)
        *s_tf = (uint16_t)RASTER_FOR(y);
    else
        *s_tw++ = (uint16_t)RASTER_FOR(y);
    *s_tw++ = (uint16_t)(n - 1U);
    s_tn++;
    return 1;
}
#define T_PUT(i, c) (*s_tw++ = (uint16_t)((i) * 2U), *s_tw++ = (uint16_t)(c))

/* views3d.c から：割込みを足し、色の対（番号×2、色）を n 組書く所を返す */
uint16_t *view_t_at(unsigned y, unsigned n)
{
    if (!t_at(y, n))
        return 0;
    uint16_t *p = s_tw;
    s_tw += 2U * n;
    return p;
}

/* scenes.c から：いま組んでいる表の、次に書く所（2 つの表のどちらか） */
const uint16_t *view_t_pos(void)
{
    return s_tw;
}

/* views3d.c から：見せている頁（0 か 1） */
unsigned view_page(void)
{
    return s_page;
}

/* views3d.c から：組んでおいた表（最初の割込みの比べるラスタ first、残りの nw 語、割込み nirq 個）をそのまま
 * 写す。表が空のときだけ。写した所を返す（入らなければ 0） */
/* w が 0 なら写さない（前にこの表に写したものがそのまま残っているとき。色だけ書き替える） */
uint16_t *view_t_blk(uint16_t first, const uint16_t *w, unsigned nw, unsigned nirq)
{
    if (s_tn || !nirq || nirq > T_MAXIRQ || s_tw + nw + 1U > s_tend)
        return 0;
    *s_tf = first;
    uint16_t *d = s_tw;
    if (w)
        for (unsigned i = 0; i < nw; i++)
            d[i] = w[i];
    s_tw += nw;
    s_tn = nirq;
    return d;
}

/* ---------------------------------------------------------------- 1 柱 */

#define BR_X0   8
#define BR_P    15
#define BR_W    13
#define BR_CY   100                     /* 真ん中の行（上の柱はこの行の上、下の柱はこの行から） */
#define BR_U    3U                      /* 見える音の 1 行（2 dB）を 3 行に */
#define BR_HOLD 18U
#define BR_BAND 6U                      /* 色の段（行） */
struct bcol {
    uint8_t h, g, k, p, ph;             /* 描いてある柱、重ねた音の上の端、その席、山の印、山の止まり */
};
static struct bcol s_br[VIS_BANDS];
static uint8_t s_br_seen[2], s_br_half;

/* 柱 x の高さ [lo, hi)（見える音の行）を上下に塗る */
static void br_span(int x, unsigned lo, unsigned hi)
{
    int a = (int)(lo * BR_U), b = (int)(hi * BR_U);
    g_rect(x, BR_CY - b, x + BR_W - 1, BR_CY - a - 1);
    g_rect(x, BR_CY + a, x + BR_W - 1, BR_CY + b - 1);
}

/* 山の印：高さ p の行の外側の 2 行（柱の上の端から 1 行空ける） */
static void br_peak(int x, unsigned p)
{
    int b = (int)((p + 1U) * BR_U);
    g_rect(x, BR_CY - b, x + BR_W - 1, BR_CY - b + 1);
    g_rect(x, BR_CY + b - 2, x + BR_W - 1, BR_CY + b - 1);
}

/* 柱の色（真ん中は陰と体、離れると差し色、端は白）と地（真ん中ほど席の陰。打つと明るく。光の 4 段）。6 行ごと。
 * 自分の席が替わったときに作る */
static uint16_t s_br_col[32];
static uint16_t s_br_bg[4][32];
static uint16_t s_br_c3, s_br_gh[4];
static uint8_t s_br_ck = 0xFF;

static void br_prep(unsigned own)
{
    if (s_br_ck == own)
        return;
    s_br_ck = (uint8_t)own;
    uint16_t b = c_body(own), s = c_shade(own), a = c_acc(own);
    for (unsigned i = 0; i < 32; i++) {
        int yc = (int)(i * BR_BAND) + 3, d = yc - BR_CY;
        unsigned u = (unsigned)(d < 0 ? -d : d) / BR_U;
        uint16_t c;
        if (u <= 8)
            c = lerp12(lerp12(s, b, 8), b, (int)u * 2);
        else if (u <= 18)
            c = lerp12(b, a, (int)(u - 8U) * 16 / 10);
        else
            c = lerp12(a, WHITE, (int)(u - 18U) * 8 / 9);
        s_br_col[i] = c;
        for (unsigned f = 0; f < 4; f++)
            s_br_bg[f][i] = lerp12(BLACK, s, u < 30U ? (int)(((30U - u) * (1U + f)) >> 4) : 0);
    }
    s_br_c3 = lerp12(a, WHITE, 10);
    for (unsigned k = 0; k < 4; k++)
        s_br_gh[k] = lerp12(c_body(k), BLACK, 5);
}

static void br_full(unsigned pg)
{
    br_prep(v_seat & 3U);
    for (unsigned i = 0; i < VIS_BANDS; i++) {
        const struct bcol *c = &s_br[i];
        int x = BR_X0 + BR_P * (int)i;
        if (c->h) {
            g_color(2);
            br_span(x, 0, c->h);
        }
        if (c->g > c->h) {
            g_color(8U + (c->k & 3U));
            br_span(x, c->h, c->g);
        }
        if (c->p) {
            g_color(3);
            br_peak(x, c->p);
        }
    }
    char u[3] = {'U', (char)('1' + (v_seat & 3U)), 0};
    g_text(pg, 4, 182, u);
}

/* 帯を偶数と奇数に分け、1 フレームおきに半分ずつ描く（卓の画面の見える音と同じ。1 フレームに描く矩形を減らす） */
static void br_frame(void)
{
    unsigned half = s_br_half;
    s_br_half ^= 1U;
    uint8_t t[VIS_BANDS], gt[VIS_BANDS], gk[VIS_BANDS];
    snd_bands(t, half);
    unsigned heard = snd_ghost(gt, gk, half);
    uint8_t fr = (uint8_t)bios_frame;
    unsigned e = (uint8_t)(fr - s_br_seen[half]);
    s_br_seen[half] = fr;
    e = e == 0 ? 1U : e > 8 ? 8U : e;
    for (unsigned i = half; i < VIS_BANDS; i += 2) {
        struct bcol *c = &s_br[i];
        unsigned h = t[i], g = heard ? gt[i] : 0U;
        if (g <= h)
            g = 0;
        unsigned h0 = c->h, g0 = c->g, p0 = c->p;
        if (!(h | g | h0 | g0 | p0))
            continue;
        unsigned k0 = c->k, k = g ? gk[i] : k0;
        unsigned top = g ? g : h, top0 = g0 ? g0 : h0, pk = p0;
        if (top >= pk) {
            if (top) {
                pk = top;
                c->ph = BR_HOLD;
            }
        } else if (c->ph) {
            c->ph = (uint8_t)(c->ph > e ? c->ph - e : 0U);
        } else {
            pk--;
        }
        if (h == h0 && g == g0 && k == k0 && pk == p0)
            continue;
        int x = BR_X0 + BR_P * (int)i;
        if (top < top0) {
            g_color(0);
            br_span(x, top, top0);
        }
        if (pk != p0 && p0) {
            g_color(0);
            br_peak(x, p0);
        }
        if (g) {
            g_color(8U + (k & 3U));
            if (k != k0 || !g0) {
                br_span(x, h, g);
            } else {
                if (h < h0)
                    br_span(x, h, g < h0 ? g : h0);
                if (g > g0)
                    br_span(x, g0 > h ? g0 : h, g);
            }
        }
        if (h > h0) {
            g_color(2);
            br_span(x, h0, h);
        }
        if (pk != p0 && pk) {
            g_color(3);
            br_peak(x, pk);
        }
        c->h = (uint8_t)h;
        c->g = (uint8_t)g;
        c->k = (uint8_t)k;
        c->p = (uint8_t)pk;
    }
}

static void br_table(uint16_t *top)
{
    unsigned own = v_seat & 3U;
    br_prep(own);
    const uint16_t *bg = s_br_bg[s_fl[own] >> 2];       /* 光 0〜12 を 0〜3 に */
    for (unsigned k = 0; k < 4; k++)
        top[8 + k] = s_br_gh[k];
    top[3] = s_br_c3;
    top[2] = s_br_col[0];
    top[0] = bg[0];
    for (unsigned i = 1; i < 32; i++) {
        if (!t_at(i * BR_BAND, 2))
            break;
        T_PUT(2, s_br_col[i]);
        T_PUT(0, bg[i]);
    }
}

/* ---------------------------------------------------------------- 2 輪 */

#define RG_CX   128
#define RG_CY   96
#define RG_R    80                      /* 輪と席の点 */
#define RG_ORB  67                      /* 便りが回る道 */
#define RG_NODE 11
#define RG_HAND0 9
#define RG_HAND1 59
#define PK_N    8
#define PK_T    16                      /* 便りが次の席に着くまでのフレーム */
static const uint8_t s_rg_call[4] = {13, 19, 25, 31};
static const uint8_t s_rg_echo[4] = {38, 44, 50, 56};
static const uint8_t s_rg_ang[4][4] = {{128, 0, 0, 0}, {128, 0, 0, 0}, {128, 213, 43, 0}, {128, 192, 0, 64}};
static uint16_t s_rg_sh[SLOTS];         /* 描いた輻の様子 */
static uint16_t s_rg_hand = 0xFFFFU;    /* 描いた針の角 */
static uint8_t s_rg_who = 0xFF;         /* 真ん中に書いた呼ぶ席 */
struct pkt {
    uint8_t on, seat, t, drawn;
    uint16_t a, da;                     /* 角（8.8） */
    int16_t x, y;                       /* 描いた所 */
};
static struct pkt s_pk[PK_N];

static int rg_x(unsigned a, unsigned r)
{
    return RG_CX + (int)(muls16((int16_t)r, icos((uint8_t)a)) >> 14);
}
static int rg_y(unsigned a, unsigned r)
{
    return RG_CY + (int)(muls16((int16_t)r, isin((uint8_t)a)) >> 14);
}

static void rg_dot(unsigned a, unsigned r, unsigned col)
{
    int x = rg_x(a, r), y = rg_y(a, r);
    g_color(col);
    g_rect(x - 2, y - 2, x + 2, y + 2);
}

static uint16_t rg_state(const struct gridv *gv, unsigned s)
{
    return (uint16_t)(gv->a[s] | (gv->tgt[s] << 3) | (gv->hit[s] << 6) | (gv->hitk[s] << 9) | (gv->verdict[s] << 11));
}

/* ステップ s の輻（呼び 4 つと返し 4 つの点）を今の様子で */
static void rg_spoke(const struct gridv *gv, unsigned s)
{
    unsigned a = 192U + 32U * s;
    for (unsigned r = 0; r < 4; r++) {
        rg_dot(a, s_rg_call[r], gv->a[s] == r + 1U ? 3U : 2U);
        unsigned col = 2;
        if (gv->hit[s] == r + 1U)
            col = gv->hitk[s] == K_GOOD ? 4U : gv->hitk[s] == K_LATE ? 5U : 6U;
        else if (gv->tgt[s] == r + 1U)
            col = gv->verdict[s] == J_MISS ? 6U : 7U;
        rg_dot(a, s_rg_echo[r], col);
    }
    s_rg_sh[s] = rg_state(gv, s);
}

static void rg_hand(unsigned a)
{
    g_line(rg_x(a, RG_HAND0), rg_y(a, RG_HAND0), rg_x(a, RG_HAND1), rg_y(a, RG_HAND1));
}

static void rg_who(unsigned pg)
{
    unsigned w = caller();
    char u[3] = {'U', (char)('1' + w), 0};
    g_text(pg, RG_CX - 8, RG_CY - 4, u);
    s_rg_who = (uint8_t)w;
}

static void pk_spawn(unsigned seat)
{
    unsigned n = v_units;
    if (n < 2 || n > 4 || seat >= n)
        return;
    for (unsigned i = 0; i < PK_N; i++) {
        struct pkt *p = &s_pk[i];
        if (p->on)
            continue;
        unsigned a0 = s_rg_ang[n - 1U][seat] + 10U, a1 = s_rg_ang[n - 1U][seat + 1U < n ? seat + 1U : 0U] - 10U;
        unsigned span = (a1 - a0) & 255U;
        p->on = 1;
        p->seat = (uint8_t)seat;
        p->t = 0;
        p->a = (uint16_t)(a0 << 8);
        p->da = (uint16_t)(span << 4);          /* PK_T＝16 で着く */
        return;
    }
}

static void rg_full(unsigned pg)
{
    struct gridv gv;
    scr_gridv(&gv);
    g_color(1);
    for (int r = RG_R - 1; r <= RG_R + 1; r++)     /* 3 画素の太さ（部屋の大きな画面で読めるように） */
        g_circle(RG_CX, RG_CY, r);
    unsigned n = v_units;
    for (unsigned k = 0; k < n && n <= 4; k++) {
        unsigned a = s_rg_ang[n - 1U][k];
        int x = rg_x(a, RG_R), y = rg_y(a, RG_R);
        g_color(8U + k);
        g_rect(x - RG_NODE, y - RG_NODE, x + RG_NODE - 1, y + RG_NODE - 1);
        g_color(14);
        big_char(x - 8, y - 8, (char)('1' + k), 2);
    }
    for (unsigned s = 0; s < SLOTS; s++)
        rg_spoke(&gv, s);
    rg_who(pg);
    for (unsigned i = 0; i < PK_N; i++)
        s_pk[i].drawn = 0;
    s_rg_hand = 0xFFFFU;
}

static void rg_frame(unsigned pg)
{
    struct gridv gv;
    scr_gridv(&gv);
    /* 便り：消して進めて描く */
    unsigned n = v_units;
    for (unsigned i = 0; i < PK_N; i++) {
        struct pkt *p = &s_pk[i];
        if (p->drawn) {
            g_color(0);
            g_rect(p->x - 3, p->y - 3, p->x + 2, p->y + 2);
            p->drawn = 0;
        }
        if (!p->on)
            continue;
        if (++p->t > PK_T || n < 2 || p->seat >= n) {
            p->on = 0;
            if (n >= 2 && p->seat < n) {
                unsigned to = p->seat + 1U < n ? p->seat + 1U : 0U;     /* 着いた席が光る */
                if (s_fl[to] < 8)
                    s_fl[to] = 8;
            }
            continue;
        }
        p->a = (uint16_t)(p->a + p->da);
        int x = rg_x(p->a >> 8, RG_ORB), y = rg_y(p->a >> 8, RG_ORB);
        g_color(8U + p->seat);
        g_rect(x - 3, y - 3, x + 2, y + 2);
        p->x = (int16_t)x;
        p->y = (int16_t)y;
        p->drawn = 1;
    }
    /* 針を消し、針が通った輻を直す */
    unsigned want = v_play && v_bar >= 0 ? (192U + divu16(game_phase(), 96)) & 255U : 0xFFFFU;
    if (s_rg_hand != 0xFFFFU && want != s_rg_hand) {
        g_color(0);
        rg_hand(s_rg_hand);
        unsigned s = ((s_rg_hand - 192U) & 255U) >> 5;
        rg_spoke(&gv, s);
        rg_spoke(&gv, (s + 1U) & 7U);
    }
    for (unsigned s = 0; s < SLOTS; s++)
        if (rg_state(&gv, s) != s_rg_sh[s])
            rg_spoke(&gv, s);
    if (caller() != s_rg_who) {
        g_fill(pg + (RG_CY - 4U) * MW + (RG_CX - 8U) / 4U, 4, 8, 0);
        rg_who(pg);
    }
    if (want != 0xFFFFU) {
        g_color(15);
        rg_hand(want);
    }
    s_rg_hand = (uint16_t)want;
}

static void rg_table(uint16_t *top)
{
    unsigned ca = caller(), an = answerer();
    top[1] = lerp12(0x334U, WHITE, s_beat);
    top[2] = 0x223U;
    top[3] = lerp12(c_body(ca), WHITE, 3);
    top[4] = lerp12(c_body(an), WHITE, 3);
    top[5] = 0xF80U;
    top[6] = 0xF2DU;
    top[7] = lerp12(c_shade(an), c_body(an), 6);
    for (unsigned k = 0; k < 4; k++)
        top[8 + k] = lerp12(k < v_units ? c_body(k) : 0x334U, WHITE, s_fl[k]);
    top[15] = lerp12(c_acc(ca), WHITE, 8);
    /* 地：上と下ほど呼ぶ席の陰 */
    const uint16_t *bg = s_bgsh[ca];
    top[0] = bg[7];
    for (unsigned i = 1; i < 12; i++) {
        unsigned y = i * 16U;
        int d = (int)y + 8 - RG_CY;
        unsigned u = (unsigned)(d < 0 ? -d : d) >> 4;       /* 0〜5 */
        if (!t_at(y, 1))
            break;
        T_PUT(0, bg[u + 1U]);
    }
}

/* ---------------------------------------------------------------- 3 縞 */

#define ST_TY   56                      /* 札の上の行（80 行） */
#define ST_BAR  24U                     /* 帯の高さ（行） */
static uint8_t s_st_kick[4];
static uint8_t s_st_who = 0xFF;
static uint8_t s_st_ph;
static const uint8_t s_st_off[4][4] = {{0, 0, 0, 0}, {0, 128, 0, 0}, {0, 85, 171, 0}, {0, 64, 128, 192}};

static void st_who(unsigned pg)
{
    unsigned w = caller();
    g_fill(pg + ST_TY * MW, MW, 80, 0);
    g_color(15);
    big_char(48, ST_TY, 'U', 10);
    big_char(128, ST_TY, (char)('1' + w), 10);
    s_st_who = (uint8_t)w;
}

static void st_full(unsigned pg)
{
    st_who(pg);
    char u[3] = {'U', (char)('1' + (v_seat & 3U)), 0};
    g_text(pg, 4, 182, u);
}

static void st_frame(unsigned pg)
{
    if (caller() != s_st_who)
        st_who(pg);
}

static void st_table(uint16_t *top)
{
    unsigned n = v_units >= 1 && v_units <= 4 ? v_units : 1U;
    unsigned ang = v_play && v_bar >= 0 ? divu16(game_phase(), 96) : s_st_ph;
    unsigned ca = caller();
    /* 2 行ごとの地の色（呼ぶ席の陰。真ん中から離れるほど明るい）に、席ごとの帯（4 行ずつ 6 段）を重ねる */
    uint16_t col[VIEW_ROWS / 2U];
    const uint16_t *bg = s_bgsh[ca];
    for (unsigned s = 0; s < VIEW_ROWS / 2U; s++)
        col[s] = bg[s_st_u[s]];
    for (unsigned k = 0; k < n; k++) {
        int a = 44 + (int)s_st_kick[k] + (int)s_beat;
        int y = 96 + (int)(muls16((int16_t)a, isin((uint8_t)(ang + s_st_off[n - 1U][k]))) >> 14);
        int s0 = (y - (int)(ST_BAR / 2U)) >> 1;
        const uint16_t *p = s_bar6[k][fl_lv(s_fl[k])];
        for (unsigned i = 0; i < ST_BAR / 2U; i++) {
            int s = s0 + (int)i;
            if (s >= 0 && s < (int)(VIEW_ROWS / 2U))
                col[s] = p[i >> 1];
        }
    }
    /* 札（色 15）：80 行を 8 行ずつ金属の階調に。ほかは白 */
    const uint16_t *ch = s_chrome[ca][s_beat > 5];
    top[0] = col[1];
    top[15] = WHITE;
    uint16_t l0 = col[1], l15 = WHITE;
    for (unsigned s = 2; s < VIEW_ROWS / 2U; s++) {
        uint16_t c0 = col[s];
        unsigned r = s - ST_TY / 2U;
        uint16_t c15 = r < 40U ? ch[r >> 2] : WHITE;
        if (c0 == l0 && c15 == l15)
            continue;
        if (!t_at(2U * s, (c0 != l0) + (c15 != l15)))
            break;
        if (c0 != l0)
            T_PUT(0, c0);
        if (c15 != l15)
            T_PUT(15, c15);
        l0 = c0;
        l15 = c15;
    }
}

/* ---------------------------------------------------------------- 4 波 */

#define SP_N    64U
#define SP_CY   96
#define SP_GAIN (80U | SCOPE_NORM)      /* 振れは音量によらず ±80 行にそろえ、音量は明るさで見せる */
#define SP_OWN  5U
#define SP_RX   2U
#define SP_HOLD 8U                      /* 音が止んでから線を残すフレーム。そのあと 16 フレームで地に沈め、消す */
static int8_t s_sp_b[SP_OWN + 1U][SP_N];
static int8_t *s_sp[SP_OWN] = {s_sp_b[0], s_sp_b[1], s_sp_b[2], s_sp_b[3], s_sp_b[4]};
static int8_t *s_sp_nx = s_sp_b[5];
static uint8_t s_sp_flat[SP_OWN] = {1, 1, 1, 1, 1};     /* 描いていない線 */
static uint8_t s_sp_new, s_sp_idle;
static int8_t s_sx_b[SP_RX + 1U][SP_N];
static int8_t *s_sx[SP_RX] = {s_sx_b[0], s_sx_b[1]};
static int8_t *s_sx_nx = s_sx_b[2];
static uint8_t s_sx_flat[SP_RX] = {1, 1};
static uint8_t s_sx_new, s_sx_idle;
static uint8_t s_sx_seat = 0xFF;

static void sp_line(const int8_t *ys)
{
    uint16_t *p = g_room(5U + 2U * SP_N);
    *p++ = ACRTC_AMOVE;
    *p++ = 2;
    *p++ = (uint16_t)-(SP_CY + ys[0]);
    *p++ = ACRTC_APLL | G_AM;
    *p++ = (uint16_t)(SP_N - 1U);
    for (unsigned i = 1; i < SP_N; i++) {
        *p++ = (uint16_t)(2U + 4U * i);
        *p++ = (uint16_t)-(SP_CY + ys[i]);
    }
    g_end(p);
}

static void sp_grid(void)
{
    g_color(1);
    for (int x = 32; x < 256; x += 32)
        g_line(x, 8, x, 183);
}

/* 源 which の次の線を組む。鳴っていれば、いちばん古い線を消して新しい線をその場所に入れ、2 + 線の番号を返す
 * （描くのは呼ぶ側）。止んでいれば線を残し（色の表が沈める）、沈み切ったら古い線から 1 フレームに 1 本消して 1 を
 * 返す。何もしなければ 0 */
static unsigned sp_next(unsigned which, int8_t **tr, int8_t **nx, uint8_t *flat, uint8_t *newest, uint8_t *idle,
                        unsigned n)
{
    int8_t *nt = *nx;
    int f = scope_sample(which, nt, SP_N, SP_GAIN);
    scope_tick(which);
    if (f) {
        if (*idle < 255U)
            (*idle)++;
        if (*idle < SP_HOLD + 16U)
            return 0;
        unsigned t = *newest;
        for (unsigned k = 0; k < n; k++) {
            t = t + 1U >= n ? 0U : t + 1U;      /* 古い順 */
            if (!flat[t]) {
                g_color(0);
                sp_line(tr[t]);
                flat[t] = 1;
                return 1;
            }
        }
        return 0;
    }
    *idle = 0;
    unsigned t = *newest + 1U >= n ? 0U : *newest + 1U;
    if (!flat[t]) {
        g_color(0);
        sp_line(tr[t]);
    }
    *nx = tr[t];
    tr[t] = nt;
    flat[t] = 0;
    *newest = (uint8_t)t;
    return 2U + t;
}

/* 地への沈み（0〜16）：止んでからのフレームと、今の音量（小さいほど暗く。半分まで） */
static int sp_fade(unsigned idle, unsigned which)
{
    int f = idle <= SP_HOLD ? 0 : idle >= SP_HOLD + 16U ? 16 : (int)(idle - SP_HOLD);
    f += (int)((255U - scope_level(which)) >> 5);
    return f > 16 ? 16 : f;
}

static void sp_full(unsigned pg)
{
    sp_grid();
    for (unsigned k = 1; k <= SP_RX; k++) {
        unsigned r = (s_sx_new + k) & 1U;
        if (s_sx_flat[r])
            continue;
        g_color(5U + r);
        sp_line(s_sx[r]);
    }
    unsigned t = s_sp_new;
    for (unsigned k = 0; k < SP_OWN; k++) {         /* 古い順（いちばん新しい線を最後に） */
        t = t + 1U >= SP_OWN ? 0U : t + 1U;
        if (s_sp_flat[t])
            continue;
        g_color(8U + t);
        sp_line(s_sp[t]);
    }
    char u[3] = {'U', (char)('1' + (v_seat & 3U)), 0};
    g_text(pg, 4, 182, u);
}

static void sp_frame(void)
{
    unsigned a = sp_next(0, s_sp, &s_sp_nx, s_sp_flat, &s_sp_new, &s_sp_idle, SP_OWN);
    unsigned b = sp_next(1, s_sx, &s_sx_nx, s_sx_flat, &s_sx_new, &s_sx_idle, SP_RX);
    if (a | b)
        sp_grid();
    if (b >= 2) {
        g_color(5U + b - 2U);
        sp_line(s_sx[b - 2U]);
    }
    if (a >= 2) {
        g_color(8U + a - 2U);
        sp_line(s_sp[a - 2U]);
    }
}

static void sp_table(uint16_t *top)
{
    unsigned own = v_seat & 3U, rx = s_sx_seat < 4 ? s_sx_seat : own;
    uint16_t b = c_body(own), s = c_shade(own), a = c_acc(own);
    uint16_t bg = 0x001U;
    const uint16_t age[SP_OWN] = {lerp12(a, WHITE, 8), a, b, lerp12(b, s, 9), lerp12(s, BLACK, 5)};
    int fo = sp_fade(s_sp_idle, 0), fx = sp_fade(s_sx_idle, 1);
    unsigned k = s_sp_new;                          /* いちばん新しい線から古い線へ。止むと地に沈む */
    for (unsigned t = 0; t < SP_OWN; t++) {
        top[8 + k] = fo ? lerp12(age[t], bg, fo) : age[t];
        k = k ? k - 1U : SP_OWN - 1U;
    }
    top[5 + s_sx_new] = lerp12(lerp12(c_body(rx), WHITE, 4), bg, fx);
    top[5 + (s_sx_new ^ 1U)] = lerp12(lerp12(c_body(rx), BLACK, 7), bg, fx);
    top[1] = lerp12(0x123U, 0x569U, s_beat * 2);
    uint16_t gr = lerp12(0x123U, 0x457U, s_beat * 2), gc = lerp12(0x246U, 0x8BEU, s_beat * 2);
    top[0] = bg;
    static const uint8_t gy[5] = {32, 64, 96, 128, 160};
    for (unsigned i = 0; i < 5; i++) {
        if (!t_at(gy[i], 1))
            break;
        T_PUT(0, i == 2 ? gc : gr);
        if (!t_at(gy[i] + 2U, 1))
            break;
        T_PUT(0, bg);
    }
}

/* ---------------------------------------------------------------- 5 升 */

#define GD_X0   32
#define GD_P    28
#define GD_W    26
#define GD_Y0   28                      /* 格子の上の行 */
#define GD_RP   40                      /* 段の間 */
#define GD_CH   17                      /* 呼びの升の行 */
#define GD_EY   19                      /* 返しの升の始まり（段の頭から） */
#define GD_Y1   (GD_Y0 + 3 * GD_RP + GD_EY + GD_CH - 1)
static uint16_t s_gd_sh[SLOTS];
static uint16_t s_gd_hd = 0xFFFFU;

static void gd_col(const struct gridv *gv, unsigned s)
{
    int x0 = GD_X0 + GD_P * (int)s, x1 = x0 + GD_W - 1;
    for (unsigned r = 0; r < 4; r++) {
        int y = GD_Y0 + GD_RP * (int)r;
        g_color(gv->a[s] == r + 1U ? 3U : 2U);      /* 呼びの空きは呼ぶ席の暗い色（2）、返しの空きは返す席の（1） */
        g_rect(x0, y, x1, y + GD_CH - 1);
        g_color(1);
        g_rect(x0, y + GD_EY, x1, y + GD_EY + GD_CH - 1);
    }
    if (gv->tgt[s]) {
        int y = GD_Y0 + GD_RP * (int)(gv->tgt[s] - 1U) + GD_EY;
        g_color(gv->verdict[s] == J_MISS ? 6U : 7U);
        g_box(x0, y, x1, y + GD_CH - 1);
        g_box(x0 + 1, y + 1, x1 - 1, y + GD_CH - 2);
    }
    if (gv->hit[s]) {
        int y = GD_Y0 + GD_RP * (int)(gv->hit[s] - 1U) + GD_EY;
        switch (gv->hitk[s]) {
        case K_GOOD:
            g_color(4);
            g_rect(x0, y, x1, y + GD_CH - 1);
            break;
        case K_LATE:
            g_color(5);
            g_rect(x0 + 10, y, x1, y + GD_CH - 1);
            break;
        default:
            g_color(6);
            g_rect(x0, y, x1, y + GD_CH - 1);
            g_color(1);
            g_rect(x0, y + 7, x1, y + 9);
            break;
        }
    }
    s_gd_sh[s] = rg_state(gv, s);
}

static uint16_t gd_hkey(void)
{
    return (uint16_t)(caller() | (answerer() << 2) | ((unsigned)v_pat << 4) | ((g_look.seat_a < 4) << 8));
}

/* 見出し：呼ぶ席の札 ＞ 返す席の札、型の番号。段の名前（呼ぶ席の音、返す席の音） */
static void gd_head(unsigned pg)
{
    unsigned ca = caller(), an = answerer();
    g_fill(pg, MW, GD_Y0 - 2U, 0);
    for (unsigned r = 0; r < 4; r++) {
        int y = GD_Y0 + GD_RP * (int)r;
        g_fill(pg + (unsigned)(y + 5) * MW, 7, 8, 0);
        g_fill(pg + (unsigned)(y + GD_EY + 5) * MW, 7, 8, 0);
        g_text(pg, 4, y + 5, scr_voice(ca, r + 1U));
        g_text(pg, 4, y + GD_EY + 5, scr_voice(an, r + 1U));
    }
    g_color(3);
    g_rect(4, 3, 43, 22);
    g_color(4);
    g_rect(76, 3, 115, 22);
    g_color(0);
    big_char(8, 5, 'U', 2);
    big_char(24, 5, (char)('1' + ca), 2);
    big_char(80, 5, 'U', 2);
    big_char(96, 5, (char)('1' + an), 2);
    g_color(15);
    for (int i = 0; i < 8; i++) {                   /* 呼ぶ席から返す席への矢印（文字 ROM に ＞ がない） */
        int w = (i < 4 ? i : 7 - i) * 4 + 2;
        g_rect(54, 5 + 2 * i, 54 + w, 6 + 2 * i);
    }
    g_text(pg, 132, 9, "PHRASE");
    unsigned p = v_pat + 1U;
    big_char(188, 5, (char)('0' + (p >= 10 ? 1 : 0)), 2);
    big_char(204, 5, (char)('0' + (p >= 10 ? p - 10U : p)), 2);
    s_gd_hd = gd_hkey();
}

static void gd_full(unsigned pg)
{
    struct gridv gv;
    scr_gridv(&gv);
    gd_head(pg);
    for (unsigned s = 0; s < SLOTS; s++)
        gd_col(&gv, s);
}

static void gd_frame(unsigned pg)
{
    struct gridv gv;
    scr_gridv(&gv);
    if (gd_hkey() != s_gd_hd)
        gd_head(pg);
    for (unsigned s = 0; s < SLOTS; s++)
        if (rg_state(&gv, s) != s_gd_sh[s])
            gd_col(&gv, s);
}

/* 再生の線：今のステップの升の幅（毎フレーム） */
static void gd_cursor(void)
{
    if (v_play && v_bar >= 0) {
        unsigned st = (((unsigned)game_phase() >> 8) * 683U) >> 13;     /* クロック ÷ 12 */
        unsigned x = GD_X0 + GD_P * (st & 7U);
        unsigned c = 32U + (x >> 1) - 1U;
        acrtc_write_reg(ACRTC_GCRX, (uint16_t)(((c + 12U) << 8) | c));
        acrtc_write_reg(ACRTC_CDR, ACRTC_CDR_GRAPHIC | ACRTC_CDR_CON1);
    } else {
        acrtc_write_reg(ACRTC_CDR, ACRTC_CDR_GRAPHIC);
    }
}

static void gd_table(uint16_t *top)
{
    unsigned ca = caller(), an = answerer();
    top[0] = 0x001U;
    top[1] = lerp12(BLACK, c_shade(an), 7);         /* 返しの空き */
    top[2] = lerp12(BLACK, c_shade(ca), 7);         /* 呼びの空き */
    top[3] = c_body(ca);
    top[4] = c_body(an);
    top[5] = 0xF80U;
    top[6] = 0xF2DU;
    top[7] = lerp12(c_shade(an), c_body(an), 6);
    top[8] = lerp12(c_body(an), WHITE, 8);          /* 再生の線が重なった色（$F と XOR）：7 */
    top[9] = 0xF9EU;                                /* 6 */
    top[10] = 0xFC8U;                               /* 5 */
    top[13] = lerp12(c_shade(ca), WHITE, 5);        /* 2 */
    top[14] = lerp12(c_shade(an), WHITE, 5);        /* 1 */
    for (unsigned r = 0; r < 4; r++) {
        unsigned y = GD_Y0 + GD_RP * r;
        unsigned fa = g_look.flash[0][r], fb = g_look.flash[1][r];
        if (!t_at(y - 1U, r == 0 ? 4U : 2U))
            break;
        uint16_t c3 = lerp12(c_body(ca), WHITE, (int)fa);
        T_PUT(3, c3);
        T_PUT(12, lerp12(c3, WHITE, 10));
        if (r == 0) {
            T_PUT(15, 0xAABU);                      /* 段の名前と、カーソルが地に重なった色 */
            T_PUT(11, lerp12(c_body(an), WHITE, 10));
        }
        if (!t_at(y + GD_EY - 1U, 2))
            break;
        uint16_t c4 = lerp12(c_body(an), WHITE, (int)fb);
        T_PUT(4, c4);
        T_PUT(11, lerp12(c4, WHITE, 10));
    }
}

/* ---------------------------------------------------------------- 6 字 */

#define TY_AY   6                       /* 呼ぶ席の札（10 倍、80 行） */
#define TY_BY   98                      /* 鳴った音の名前（6 倍、48 行） */
#define TY_CY   162                     /* 番の札と速さ（3 倍、24 行） */
static uint8_t s_ty_a = 0xFF, s_ty_b = 0xFF;
static const char *s_ty_m;
static uint16_t s_ty_bpm = 0xFFFFU;

static void ty_a(unsigned pg)
{
    unsigned w = caller();
    g_fill(pg + TY_AY * MW, MW, 80, 0);
    g_color(13);
    big_char(48, TY_AY, 'U', 10);
    big_char(128, TY_AY, (char)('1' + w), 10);
    s_ty_a = (uint8_t)w;
}

static uint8_t ty_bkey(void)
{
    return s_wseat < 4 ? (uint8_t)((s_wseat << 3) | s_wtype) : 0xFEU;
}

static void ty_b(unsigned pg)
{
    g_fill(pg + TY_BY * MW, MW, 48, 0);
    const char *w = s_wseat < 4 ? scr_voice(s_wseat, s_wtype) : "";
    unsigned n = slen(w);
    int x = (int)(256U - n * 48U) / 2;
    g_color(12);
    for (unsigned i = 0; i < n; i++)
        big_char(x + 48 * (int)i, TY_BY, w[i], 6);
    s_ty_b = ty_bkey();
}

static unsigned ty_bpm_now(void)
{
    unsigned b = v_ext ? game_ext_bpm() : v_bpm;
    if (s_ty_bpm != 0xFFFFU && b <= s_ty_bpm + 1U && b + 1U >= s_ty_bpm)
        return s_ty_bpm;                            /* 外のクロックの揺れでは書き直さない */
    return b > 999U ? 999U : b;
}

static void ty_c(unsigned pg)
{
    g_fill(pg + TY_CY * MW, MW, 24, 0);
    const char *m = scr_mode_word();
    g_color(15);
    for (unsigned i = 0; m[i]; i++)
        big_char(8 + 24 * (int)i, TY_CY, m[i], 3);
    unsigned b = ty_bpm_now();
    char d[3] = {(char)('0' + b / 100U), (char)('0' + (b / 10U) % 10U), (char)('0' + b % 10U)};
    for (unsigned i = 0; i < 3; i++)
        big_char(176 + 24 * (int)i, TY_CY, d[i], 3);
    s_ty_m = m;
    s_ty_bpm = (uint16_t)b;
}

static void ty_full(unsigned pg)
{
    ty_a(pg);
    ty_b(pg);
    ty_c(pg);
}

/* 1 フレームに 1 行だけ書き直す */
static void ty_frame(unsigned pg)
{
    if (caller() != s_ty_a)
        ty_a(pg);
    else if (ty_bkey() != s_ty_b)
        ty_b(pg);
    else if (scr_mode_word() != s_ty_m || ty_bpm_now() != s_ty_bpm)
        ty_c(pg);
}

static void ty_table(uint16_t *top)
{
    unsigned ca = caller(), ws = s_wseat < 4 ? s_wseat : ca;
    const uint16_t *ch = s_chrome[ca][s_beat > 5];
    const uint16_t *wb = s_word6[ws][fl_lv(s_fl[ws])];
    const uint16_t *bg = s_bgsh[ca];
    top[0] = bg[4];
    top[13] = ch[0];
    top[12] = wb[0];
    top[15] = WHITE;
    for (unsigned i = 1; i < 10; i++) {             /* 呼ぶ席の札：8 行ごと */
        if (!t_at(TY_AY + 8U * i, 2))
            return;
        T_PUT(13, ch[i]);
        T_PUT(0, bg[i < 5 ? 4U - i : 0U]);
    }
    for (unsigned i = 1; i < 6; i++) {              /* 鳴った音の名前：8 行ごと。打つと光る */
        if (!t_at(TY_BY + 8U * i, 1))
            return;
        T_PUT(12, wb[i]);
    }
    if (t_at(TY_CY - 4U, 1))
        T_PUT(0, bg[3]);
}

/* ---------------------------------------------------------------- 7 線
 * 呼ぶ席の立体（席ごとに形を替える）を DSP で回して透視し、線で描く。回りは小節に合わせ（1 小節で 1 回り）、
 * 打つと膨らんで跳ねる。残像は 4 つのビットの面で：フレームごとに面を 1 つ替え、4 フレーム前にその面に描いた
 * 線を同じ線の AND で消してから、今の線を OR で描く。色の番号は面の組で、いちばん新しい面ほど明るい（色の表を
 * フレームごとに回す）。 */

#define WR_MAXV 12U
#define WR_MAXE 18U
struct shape {
    uint8_t nv, ne;
    const int8_t *v;                    /* x, y, z（回した後も |z|＜128） */
    const uint8_t *e;                   /* 辺の頂点の組 */
};
static const int8_t wr_cube_v[] = {-58, -58, -58, 58, -58, -58, 58, 58, -58, -58, 58, -58,
                                   -58, -58, 58,  58, -58, 58,  58, 58, 58,  -58, 58, 58};
static const uint8_t wr_cube_e[] = {0, 1, 1, 2, 2, 3, 3, 0, 4, 5, 5, 6, 6, 7, 7, 4, 0, 4, 1, 5, 2, 6, 3, 7};
static const int8_t wr_octa_v[] = {100, 0, 0, -100, 0, 0, 0, 100, 0, 0, -100, 0, 0, 0, 100, 0, 0, -100};
static const uint8_t wr_octa_e[] = {0, 4, 4, 1, 1, 5, 5, 0, 2, 0, 2, 4, 2, 1, 2, 5, 3, 0, 3, 4, 3, 1, 3, 5};
static const int8_t wr_hex_v[] = {80, 55, 0, 40, 55, 69, -40, 55, 69, -80, 55, 0, -40, 55, -69, 40, 55, -69,
                                  80, -55, 0, 40, -55, 69, -40, -55, 69, -80, -55, 0, -40, -55, -69, 40, -55, -69};
static const uint8_t wr_hex_e[] = {0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 0, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 6,
                                   0, 6, 1, 7, 2, 8, 3, 9, 4, 10, 5, 11};
static const int8_t wr_bip_v[] = {85, 0, 0, 26, 0, 81, -69, 0, 50, -69, 0, -50, 26, 0, -81, 0, 100, 0, 0, -100, 0};
static const uint8_t wr_bip_e[] = {0, 1, 1, 2, 2, 3, 3, 4, 4, 0, 5, 0, 5, 1, 5, 2, 5, 3, 5, 4, 6, 0, 6, 1, 6, 2, 6, 3,
                                   6, 4};
static const struct shape wr_shapes[4] = {
    {8, 12, wr_cube_v, wr_cube_e},
    {6, 12, wr_octa_v, wr_octa_e},
    {12, 18, wr_hex_v, wr_hex_e},
    {7, 15, wr_bip_v, wr_bip_e},
};

static int16_t s_wr_xy[4][WR_MAXV * 2];  /* 面ごとに描いた頂点（論理座標） */
static uint8_t s_wr_on[4];              /* 面に描いた形（0 はなし、ほかは形＋1） */
static uint8_t s_wr_ph;                 /* 次に描く面 */
static uint8_t s_wr_kick;               /* 打ったときの膨らみ（0〜12） */
static uint16_t s_wr_t, s_wr_c;         /* フレーム、Z 軸の角（打つと進む） */
static uint8_t s_wr_age[4][16];         /* いちばん新しい面ごとの、色の番号の古さ（0〜3、4 は地） */
static uint16_t s_wr_ramp[4][3][5];     /* 席、ふだん・拍・打った光、古さ 0〜4 の色 */

static void wr_prep(void)
{
    for (unsigned nw = 0; nw < 4; nw++)
        for (unsigned i = 0; i < 16; i++) {
            unsigned age = 4;
            for (unsigned b = 0; b < 4; b++)
                if (i & (1U << b)) {
                    unsigned g = (nw - b) & 3U;
                    if (g < age)
                        age = g;
                }
            s_wr_age[nw][i] = (uint8_t)age;
        }
    for (unsigned k = 0; k < 4; k++) {
        uint16_t b = c_body(k), s = c_shade(k), a = c_acc(k);
        const uint16_t r[5] = {lerp12(a, WHITE, 9), lerp12(b, a, 6), lerp12(b, s, 10), lerp12(s, BLACK, 7), BLACK};
        for (unsigned i = 0; i < 5; i++) {
            s_wr_ramp[k][0][i] = r[i];
            s_wr_ramp[k][1][i] = i < 4 ? lerp12(r[i], WHITE, 4) : r[i];
            s_wr_ramp[k][2][i] = i < 2 ? WHITE : i < 4 ? lerp12(r[i], WHITE, 6) : r[i];
        }
    }
}

static void wr_lines(const int16_t *xy, const struct shape *sh, unsigned op)
{
    uint16_t *p = g_room(6U * sh->ne);
    const uint8_t *e = sh->e;
    for (unsigned i = 0; i < sh->ne; i++, e += 2) {
        const int16_t *a = xy + 2U * e[0], *b = xy + 2U * e[1];
        p[0] = ACRTC_AMOVE;
        p[1] = (uint16_t)a[0];
        p[2] = (uint16_t)a[1];
        p[3] = (uint16_t)(ACRTC_ALINE | G_AM | op);
        p[4] = (uint16_t)b[0];
        p[5] = (uint16_t)b[1];
        p += 6;
    }
    g_end(p);
}

/* 面 q の線を消す（AND）か描く（OR） */
static void wr_plane(unsigned q, int draw)
{
    if (!s_wr_on[q])
        return;
    g_color(draw ? 1U << q : ~(1U << q) & 15U);
    wr_lines(s_wr_xy[q], &wr_shapes[s_wr_on[q] - 1U], draw ? ACRTC_OPM_OR : ACRTC_OPM_AND);
}

static void wr_full(unsigned pg)
{
    for (unsigned q = 0; q < 4; q++)
        wr_plane(q, 1);
    char u[3] = {'U', (char)('1' + (v_seat & 3U)), 0};
    g_text(pg, 4, 182, u);
    g_text(pg, 228, 182, v_dsp_ok ? "DSP" : "68K");
}

static void wr_frame(void)
{
    unsigned q = s_wr_ph, k = caller();
    wr_plane(q, 0);
    const struct shape *sh = &wr_shapes[k];
    int16_t v[WR_MAXV * 3];
    int sc = 256 + 3 * (int)s_wr_kick;
    for (unsigned i = 0; i < 3U * sh->nv; i++)
        v[i] = (int16_t)((sh->v[i] * sc) >> 8);
    unsigned b = v_play && v_bar >= 0 ? game_phase() / 96U : s_wr_t;     /* 1 小節で 1 回り */
    unsigned a = 24U + (s_wr_t >> 2);
    fx_xform(v, sh->nv, a, b, s_wr_c, s_wr_xy[q]);
    s_wr_on[q] = (uint8_t)(k + 1U);
    wr_plane(q, 1);
    s_wr_ph = (uint8_t)((q + 1U) & 3U);
    s_wr_t++;
}

static void wr_table(uint16_t *top)
{
    unsigned k = caller();
    const uint16_t *r = s_wr_ramp[k][s_fl[k] > 6 ? 2 : s_beat > 5 ? 1 : 0];
    const uint8_t *ag = s_wr_age[s_wr_ph];      /* 表は次のフレームに効く。そのときいちばん新しいのは今描く面 */
    for (unsigned i = 1; i < 16; i++)
        top[i] = r[ag[i]];
    const uint16_t *bg = s_bgsh[k];
    top[0] = BLACK;
    static const uint8_t gy[3] = {100, 140, 170};
    for (unsigned i = 0; i < 3; i++) {
        if (!t_at(gy[i], 1))
            break;
        T_PUT(0, bg[2U + 2U * i]);       /* 床：下ほど席の陰（1 段おきに。続いた段は 4 bit の色で同じになる） */
    }
}

/* ---------------------------------------------------------------- 8 残
 * 基本画面を 2 倍に拡大し（ZFR）、64×32 画素の矩形を 2×2 に並べる。左上が今（自分の音の波と聞いた音の波、小節の
 * 中の位置）で、ほかの 3 つは Temporal RAM に記録した d・2d・3d フレーム前の今（d は半拍、6〜21 フレーム）。
 * 描き戻しは 1 フレームに 1 つ（3 フレームで一回り）。残像 k は色の番号に 4k を XOR した組（4k〜4k＋3）で描き、
 * 輪の上で k 席先の席の色で見せる（呼びが輪を回って届く先）。上の帯と下の帯は拡大しないので、そこに札。
 * 今の矩形も描き戻しも、拡大で見えない頁の行（96 行目から）に描いてから、見える矩形に写す（2 回に分けて書く
 * 描き戻しの途中や、消してから描くまでを見せない）。 */

#define EC_X1   64                      /* 右の列の x（画素） */
#define EC_Y0   20                      /* 上の段の行（頁の行。基本画面は 16 行目から） */
#define EC_Y1   54
#define EC_YS   96                      /* 見えない下書きの行（拡大した基本画面は 88 行目まで） */
#define EC_CY   16                      /* 矩形の中の波の真ん中 */
#define EC_N    32U
#define EC_GAIN (11U | SCOPE_NORM)
static uint8_t s_ec_have;               /* この型に入ってから記録したフレーム（64 まで） */
static uint8_t s_ec_k;                  /* 次に描き戻す残像（1〜3） */
static uint8_t s_ec_d = 15;             /* 残像の間（フレーム） */
static uint8_t s_ec_due;                /* この列を流したら記録する */
static uint8_t s_ec_copy;               /* 描き直しで、見せている頁から残像を写す */
static uint8_t s_ec_show;               /* 下書きに描き戻した残像（次の列で見える矩形に写す。0 はなし） */
static uint16_t s_ec_col[4][4][4];      /* 残像 k、席、[地, 枠, 聞いた音, 自分の音] */

static void ec_prep(void)
{
    for (unsigned k = 0; k < 4; k++)
        for (unsigned j = 0; j < 4; j++) {
            music_step();
            uint16_t b = c_body(j), s = c_shade(j), a = c_acc(j);
            int dim = (int)k * 3;
            s_ec_col[k][j][0] = lerp12(BLACK, s, 3);
            s_ec_col[k][j][1] = lerp12(lerp12(s, b, 6), BLACK, dim);
            s_ec_col[k][j][2] = lerp12(lerp12(b, BLACK, 4), BLACK, dim);
            s_ec_col[k][j][3] = lerp12(k ? a : lerp12(a, WHITE, 10), BLACK, dim);
        }
}

static unsigned ec_addr(unsigned pg, unsigned k)
{
    return pg + (k & 2U ? EC_Y1 : EC_Y0) * MW + (k & 1U ? EC_X1 / 4U : 0U);
}

/* 下書き：0 は今、1 は描き戻し */
static unsigned ec_scratch(unsigned pg, unsigned w)
{
    return pg + EC_YS * MW + (w ? EC_X1 / 4U : 0U);
}

static unsigned ec_delay(void)
{
    unsigned bpm = v_ext ? game_ext_bpm() : v_bpm;
    unsigned d = bpm ? 1800U / bpm : 15U;           /* 半拍のフレーム */
    return d < 6 ? 6U : d > 21 ? 21U : d;
}

/* 今の矩形を下書きに：消して、枠、聞いた音の波（色 2）、自分の音の波（色 3）、小節の中の位置。それから見える
 * 矩形に写す */
static void ec_now(unsigned pg)
{
    int8_t ys[EC_N];
    g_fill(ec_scratch(pg, 0), FX_EC_W, FX_EC_H, 0);
    g_color(1);
    g_box(0, EC_YS, 63, EC_YS + 31);
    if (v_play && v_bar >= 0)
        g_rect(1, EC_YS + 29, 1 + (int)(game_phase() / 400U), EC_YS + 30);
    for (unsigned w = 2; w-- > 0;) {
        int f = scope_sample(w, ys, EC_N, EC_GAIN);
        scope_tick(w);
        if (f)
            continue;
        g_color(3U - w);
        uint16_t *p = g_room(5U + 2U * EC_N);
        *p++ = ACRTC_AMOVE;
        *p++ = 1;
        *p++ = (uint16_t)-(EC_YS + EC_CY + ys[0]);
        *p++ = ACRTC_APLL | G_AM;
        *p++ = (uint16_t)(EC_N - 1U);
        for (unsigned i = 1; i < EC_N; i++) {
            *p++ = (uint16_t)(1U + 2U * i);
            *p++ = (uint16_t)-(EC_YS + EC_CY + ys[i]);
        }
        g_end(p);
    }
    g_copy_rect(ec_addr(pg, 0), ec_scratch(pg, 0), FX_EC_W, FX_EC_H);
}

static void ec_full(unsigned pg)
{
    ec_now(pg);
    unsigned sp = page_addr(s_page);
    for (unsigned k = 1; k < 4; k++) {
        if (s_ec_copy) {
            g_copy_rect(ec_addr(pg, k), ec_addr(sp, k), FX_EC_W, FX_EC_H);
        } else {
            g_color(4U * k + 1U);
            int x = k & 1U ? EC_X1 : 0, y = k & 2U ? EC_Y1 : EC_Y0;
            g_box(x, y, x + 63, y + 31);
        }
    }
    char u[3] = {'U', (char)('1' + (v_seat & 3U)), 0};
    g_text(pg, 4, 4, "NOW");             /* 札は仮 [P]：残像の遅れ（フレーム） */
    for (unsigned k = 1; k < 4; k++) {
        unsigned f = k * s_ec_d;
        char t[4] = {'D', (char)('0' + f / 10U), (char)('0' + f % 10U), 0};
        g_text(pg, k & 1U ? 132 : 4, k & 2U ? 172 : 4, t);
    }
    g_text(pg, 236, 4, u);
}

static void ec_frame(unsigned pg)
{
    s_ec_d = (uint8_t)ec_delay();
    if (s_ec_show) {
        g_copy_rect(ec_addr(pg, s_ec_show), ec_scratch(pg, 1), FX_EC_W, FX_EC_H);
        s_ec_show = 0;
    }
    ec_now(pg);
    s_ec_due = 1;
}

/* 列を流し終えた：今の矩形を記録し、残像を 1 つ描き戻す */
static void ec_aux(void)
{
    if (!s_ec_due)
        return;
    unsigned pg = page_addr(s_page), k = s_ec_k, d = s_ec_d;
    unsigned back = s_ec_have > k * d ? k * d : 0U;
    if (!fx_echo(ec_scratch(pg, 0), ec_scratch(pg, 1), back, 4U * k))
        return;
    s_ec_due = 0;
    s_ec_show = back ? (uint8_t)k : 0U;
    if (s_ec_have < FX_EC_RECS)
        s_ec_have++;
    s_ec_k = (uint8_t)(k >= 3 ? 1U : k + 1U);
}

static void ec_table(uint16_t *top)
{
    unsigned ca = caller(), n = v_units ? v_units : 1U;
    for (unsigned k = 0; k < 4; k++) {
        unsigned j = (ca + k) % n;
        const uint16_t *c = s_ec_col[k][j & 3U];
        for (unsigned i = 0; i < 4; i++)
            top[4U * k + i] = c[i];
    }
    if (s_fl[ca] > 6)
        top[3] = WHITE;
    if (s_beat > 5)
        top[1] = lerp12(top[1], WHITE, 6);
    uint16_t e3 = top[15];
    top[15] = WHITE;                    /* 上の帯の札 */
    if (t_at(HUD_H, 1))
        T_PUT(15, e3);
    if (t_at(HUD_H + BASE_H, 1))        /* 下の帯の札 */
        T_PUT(15, WHITE);
}

/* ---------------------------------------------------------------- 9 拡
 * 基本画面を 4 倍に拡大し（ZFR）、自分の音の帯 16 本を 1 本 1 語（4 画素、16 ドット）の滝にする。新しい行を上に
 * 足し、古い行は下へ流れる（3 クロックに 1 行で、1 小節が 32 行。拍ごとに横の線）。行は 38 行の輪で、2 回ずつ
 * 書いて（輪の行 r と r＋38）、基本画面の開始番地（SAR1）を 1 行ずつ上へずらす。帯の 4 画素は、左 2 つが自分の
 * 音の強さ（色 1〜7）、3 つ目は聞いたほかの席の音が強ければその席の色（8〜11）、右の 1 つは隙間。下へ行くほど
 * 古いので、16 ラスタごとに色の表を暗くする。上の帯と下の帯は拡大しないので、そこに札と目盛り。 */

#define ZM_N    38U                     /* 輪の行（見えるのは 36.5 行） */
#define ZM_Q    3U                      /* 1 行のクロック */
static uint8_t s_zm_h[ZM_N][VIS_BANDS];  /* 行ごとの帯：bit 2–0 強さ、bit 6–4 聞いた席＋1 */
static uint8_t s_zm_beat[ZM_N];
static uint8_t s_zm_top;                /* SAR1 が指す輪の行 */
static uint8_t s_zm_new = 0xFF;         /* 次のフレームに SAR1 を向ける行（0xFF はなし） */
static uint8_t s_zm_q = 0xFF, s_zm_div;
static uint16_t s_zm_ramp[4][9][7];     /* 席、古さの段、強さ 1〜7 の色 */
static uint16_t s_zm_gh[4];             /* 聞いた席の色 */

static void zm_prep(void)
{
    for (unsigned k = 0; k < 4; k++)
        s_zm_gh[k] = lerp12(c_body(k), BLACK, 6);
    for (unsigned k = 0; k < 4; k++) {
        uint16_t b = c_body(k), s = c_shade(k), a = c_acc(k);
        const uint16_t r[7] = {lerp12(BLACK, s, 9), s, lerp12(s, b, 8), b, lerp12(b, a, 8), a, lerp12(a, WHITE, 9)};
        for (unsigned f = 0; f < 9; f++, music_step())
            for (unsigned i = 0; i < 7; i++)
                s_zm_ramp[k][f][i] = f ? lerp12(r[i], BLACK, (int)f + (int)f / 2) : r[i];
    }
}

static uint16_t zm_word(uint8_t e, unsigned beat)
{
    unsigned c = e & 7U, h = (e >> 4) & 7U;
    unsigned c0 = c ? c : beat ? 12U : 0U;
    unsigned c2 = h ? 7U + h : c0;
    unsigned g = beat ? 12U : 13U;
    return (uint16_t)(c0 | (c0 << 4) | (c2 << 8) | (g << 12));
}

/* 輪の行 r（頁の 2 か所）を書く */
static void zm_row(unsigned pg, unsigned r)
{
    for (unsigned t = 0; t < 2; t++) {
        uint16_t *p = g_dwt(pg + (HUD_H + r + t * ZM_N) * MW, VIS_BANDS, 1);
        for (unsigned b = 0; b < VIS_BANDS; b++)
            *p++ = zm_word(s_zm_h[r][b], s_zm_beat[r]);
        g_end(p);
    }
}

static void zm_full(unsigned pg)
{
    for (unsigned t = 0; t < 2; t++) {
        uint16_t *p = g_dwt(pg + (HUD_H + t * ZM_N) * MW, VIS_BANDS, ZM_N);
        for (unsigned r = 0; r < ZM_N; r++)
            for (unsigned b = 0; b < VIS_BANDS; b++)
                *p++ = zm_word(s_zm_h[r][b], s_zm_beat[r]);
        g_end(p);
    }
    g_color(14);
    for (unsigned b = 0; b < VIS_BANDS; b++)    /* 下の帯：帯の目盛り（拡大しないので 16 ドットごと） */
        g_rect(16 * (int)b + 4, 163, 16 * (int)b + 7, 165);
    char u[3] = {'U', (char)('1' + (v_seat & 3U)), 0};
    g_text(pg, 4, 4, "X4");
    g_text(pg, 4, 172, "LO");
    g_text(pg, 236, 172, "HI");
    g_text(pg, 120, 172, u);
}

static void zm_frame(unsigned pg)
{
    unsigned adv, beat = 0;
    if (v_play && v_bar >= 0) {
        unsigned q = (game_phase() >> 8) / ZM_Q;
        adv = q != s_zm_q;
        s_zm_q = (uint8_t)q;
        beat = (q & 7U) == 0;
    } else {
        s_zm_q = 0xFF;
        adv = ++s_zm_div >= ZM_Q;
        if (adv)
            s_zm_div = 0;
    }
    if (!adv || s_zm_new != 0xFF)
        return;
    uint8_t t[VIS_BANDS], gt[VIS_BANDS], gk[VIS_BANDS];
    snd_bands(t, 0);
    snd_bands(t, 1);
    unsigned heard = snd_ghost(gt, gk, 0);
    heard |= snd_ghost(gt, gk, 1);
    unsigned r = s_zm_top ? s_zm_top - 1U : ZM_N - 1U;
    for (unsigned b = 0; b < VIS_BANDS; b++) {
        unsigned q = ((unsigned)t[b] * 8U) / (VIS_ROWS + 1U);
        unsigned e = q;
        if (heard && gt[b] >= t[b] + 4U)        /* 聞いた音が自分の音より 4 行（8 dB）強い帯 */
            e |= (unsigned)(gk[b] + 1U) << 4;
        s_zm_h[r][b] = (uint8_t)e;
    }
    s_zm_beat[r] = (uint8_t)beat;
    zm_row(pg, r);
    s_zm_new = (uint8_t)r;
}

static void zm_table(uint16_t *top)
{
    unsigned own = v_seat & 3U;
    const uint16_t (*rp)[7] = s_zm_ramp[own];
    for (unsigned i = 0; i < 7; i++)
        top[1 + i] = rp[0][i];
    for (unsigned k = 0; k < 4; k++)            /* 聞いたほかの席：その席の色を暗く（重ねた音） */
        top[8 + k] = s_zm_gh[k];
    top[12] = lerp12(c_shade(own), WHITE, s_beat > 5 ? 8 : 4);
    top[13] = lerp12(BLACK, c_shade(own), 5);
    top[14] = 0x667U;
    for (unsigned f = 1; f < 9; f++) {          /* 下ほど古い：16 ラスタごとに暗く */
        if (!t_at(HUD_H + 16U * f, 7))
            break;
        for (unsigned i = 0; i < 7; i++)
            T_PUT(1 + i, rp[f][i]);
    }
}

/* ---------------------------------------------------------------- 切り替え */

static void start(unsigned view)
{
    s_next = (uint8_t)view;
    s_step = 0;
    s_fstep = 0;
    s_pflip = 0;                        /* 3D の型の描きかけの 1 枚は捨てる（頁を描き直す） */
    s_3d = 0;
}

void view_request(unsigned view)
{
    if (view >= VIEW_COUNT)
        return;
    v_view_want = (uint8_t)view;
    s_arm = 1;
    s_go = 0;
}

/* 拍の 3 クロック前（main.c）：頼まれていれば描き始める */
void view_cue(void)
{
    if (s_arm)
        s_go = 1;
}

void view_beat(unsigned downbeat)
{
    s_beat = downbeat ? 8U : 5U;
    v3_beat(downbeat);
    sc_beat(downbeat);
}

void view_hit(unsigned type, unsigned vel, unsigned sour)
{
    unsigned k = v_seat & 3U;
    if (VIEW_ISSC(v_view))
        sc_note(v_view, k, type, sour);
    s_fl[k] = vel >= 100U ? 12U : 8U;
    s_wseat = (uint8_t)k;
    s_wtype = (uint8_t)type;
    s_st_kick[k] = 36;
    if (v_view == VIEW_RING)
        pk_spawn(k);
    s_wr_kick = 12;
    s_wr_c = (uint16_t)(s_wr_c + (vel >= 100U ? 10U : 6U));
}

void view_rx(unsigned ch, unsigned type, unsigned vel)
{
    if (ch >= 4)
        return;
    if (VIEW_ISSC(v_view))
        sc_note(v_view, ch, type, 0);
    s_fl[ch] = vel >= 100U ? 12U : 8U;
    s_wseat = (uint8_t)ch;
    s_wtype = (uint8_t)type;
    s_sx_seat = (uint8_t)ch;
    s_st_kick[ch] = 36;
    if (v_view == VIEW_RING)
        pk_spawn(ch);
    if (s_wr_kick < 8)
        s_wr_kick = 8;
    s_wr_c = (uint16_t)(s_wr_c + 4U);
}

int view_drawing(void)
{
    return s_next != 0xFF || v_view != VIEW_DESK;
}

unsigned view_tab(void)
{
    return s_tab;
}

/* 見せている頁と型に合わせて表示のレジスタ（分割画面の 3 つの開始番地を頁の続いた行に） */
static void set_regs(void)
{
    unsigned a = page_addr(s_page);
    unsigned v = v_view;
    uint16_t fine = VIEW_ISSC(v) ? (uint16_t)((unsigned)sc_fine[s_page] << 8) : 0U;     /* 横の細かい送り（SDA） */
    acrtc_write_reg(ACRTC_SAR0H, fine);
    acrtc_write_reg(ACRTC_SAR1H, fine);
    acrtc_write_reg(ACRTC_SAR0L, (uint16_t)a);
    acrtc_write_reg(ACRTC_SAR1L, (uint16_t)(a + MW * (HUD_H + (v == VIEW_ZOOM ? s_zm_top : 0U))));
    acrtc_write_reg(ACRTC_SAR2L, (uint16_t)(a + MW * (HUD_H + BASE_H)));
    acrtc_write_reg(ACRTC_ZFR, v == VIEW_ZOOM ? 0x3300U : v == VIEW_ECHO ? 0x1100U : 0U);   /* 基本画面の拡大 */
    acrtc_write_reg(ACRTC_GCRYS, (uint16_t)(TOP_RASTER - 3U + GD_Y0));
    acrtc_write_reg(ACRTC_GCRYE, (uint16_t)(TOP_RASTER - 3U + GD_Y1));
    acrtc_write_reg(ACRTC_CDR, ACRTC_CDR_GRAPHIC);
}

/* 新しく入る型の様子を空にする（同じ型の描き直しでは今の様子を描く） */
static void fresh(unsigned view)
{
    switch (view) {
    case VIEW_BARS:
        for (unsigned i = 0; i < VIS_BANDS; i++)
            s_br[i].h = s_br[i].g = s_br[i].p = s_br[i].ph = 0;
        break;
    case VIEW_RING:
        for (unsigned i = 0; i < PK_N; i++)
            s_pk[i].on = 0;
        break;
    case VIEW_WIRE:
        for (unsigned q = 0; q < 4; q++)
            s_wr_on[q] = 0;
        break;
    case VIEW_ECHO:
        fx_echo_reset();
        s_ec_have = 0;
        s_ec_k = 1;
        s_ec_due = 0;
        break;
    case VIEW_ZOOM:
        for (unsigned r = 0; r < ZM_N; r++) {
            s_zm_beat[r] = 0;
            for (unsigned b = 0; b < VIS_BANDS; b++)
                s_zm_h[r][b] = 0;
        }
        s_zm_top = 0;
        s_zm_new = 0xFF;
        break;
    default:
        if (VIEW_ISSC(view))
            sc_fresh(view);
        else if (VIEW_PAGED(view))
            v3_fresh(view);
        break;
    }
}

static int full(unsigned view, unsigned pg)
{
    if (VIEW_ISSC(view))
        return sc_full(view, pg, s_page ^ 1U, s_step - 1U);
    if (VIEW_PAGED(view))
        return v3_full(view, pg, s_page ^ 1U, s_step - 1U);
    switch (view) {
    case VIEW_BARS: br_full(pg); break;
    case VIEW_RING: rg_full(pg); break;
    case VIEW_STRIPE: st_full(pg); break;
    case VIEW_SCOPE: sp_full(pg); break;
    case VIEW_GRID: gd_full(pg); break;
    case VIEW_TYPE: ty_full(pg); break;
    case VIEW_WIRE: wr_full(pg); break;
    case VIEW_ECHO: ec_full(pg); break;
    case VIEW_ZOOM: zm_full(pg); break;
    default: break;
    }
    return 0;
}

static void frame(unsigned view, unsigned pg)
{
    switch (view) {
    case VIEW_BARS: br_frame(); break;
    case VIEW_RING: rg_frame(pg); break;
    case VIEW_STRIPE: st_frame(pg); break;
    case VIEW_SCOPE: sp_frame(); break;
    case VIEW_GRID: gd_frame(pg); break;
    case VIEW_TYPE: ty_frame(pg); break;
    case VIEW_WIRE: wr_frame(); break;
    case VIEW_ECHO: ec_frame(pg); break;
    case VIEW_ZOOM: zm_frame(pg); break;
    default: break;
    }
}

int view_build(void)
{
    if (s_flip)
        return 0;
    if (s_next != 0xFF) {
        unsigned pg = page_addr(s_page ^ 1U);
        if (s_step == 0) {
            g_reset();
            g_page(pg);
            if (!VIEW_ISSC(s_next))         /* 場面は頁の全部に地の絵を書く */
                g_fill(pg, MW, VIEW_ROWS, 0);
            s_key = key_now();
            s_ec_copy = s_next == v_view && s_next == VIEW_ECHO;
            s_ec_show = 0;              /* 下書きは見せている頁にある */
            if (s_next != v_view)
                fresh(s_next);
        }
        s_step++;
        if (full(s_next, pg))
            return 1;
        s_flip = 1;
        s_step = 0;
        return 0;
    }
    if (v_view == VIEW_DESK)
        return 0;
    unsigned pg = page_addr(s_page);
    if (VIEW_PAGED(v_view)) {           /* 見えていない頁に 1 枚を段に分けて描き、描き終えたら頁を替える */
        if (s_pflip && !s_ahead)
            return 0;
        unsigned hid = s_ahead ? s_page : s_page ^ 1U;
        if (VIEW_ISSC(v_view) ? sc_frame(v_view, page_addr(hid), hid, s_3d++)
                              : v3_frame(v_view, page_addr(hid), hid, pg, s_3d++))
            return 1;
        s_3d = 0;
        if (s_ahead)
            s_pnext = 1;
        else
            s_pflip = 1;
        v_view_frames++;
        return 0;
    }
    g_reset();
    g_page(pg);
    frame(v_view, pg);
    v_view_frames++;
    return 0;
}

static void page_flip(void)
{
    s_page ^= 1U;
    set_regs();
    gfx_flipped();
    if (VIEW_ISSC(v_view))
        sc_shown(s_page);
}

/* gfx.c から：1 枚を描き終えた。頁を替えるのを待つ間に、次の 1 枚の列を書き始めてよいか（場面だけ。型を替える頼みが
 * あれば、いつもの道で待つ）。1 なら、gfx.c は view_flip まで列を流さない */
int view_ahead(void)
{
    if (!s_pflip || s_ahead || s_arm || s_flip || s_next != 0xFF || !VIEW_ISSC(v_view) || !sc_ready())
        return 0;
    s_ahead = 1;
    return 1;
}

void view_flip(void)
{
    s_ahead = 0;
    s_pflip = s_pnext;
    s_pnext = 0;
    page_flip();
}

void view_frame(int idle)
{
    for (unsigned k = 0; k < 4; k++) {
        if (s_fl[k])
            s_fl[k]--;
        if (s_st_kick[k])
            s_st_kick[k] = (uint8_t)(s_st_kick[k] > 3 ? s_st_kick[k] - 3U : 0U);
    }
    if (s_beat)
        s_beat--;
    if (s_wr_kick)
        s_wr_kick--;
    s_st_ph++;
    if (v_view == VIEW_GRID && !s_flip)
        gd_cursor();
    if (!idle)
        return;
    if (s_zm_new != 0xFF) {             /* 拡の型：書き終えた新しい行を基本画面のいちばん上に */
        s_zm_top = s_zm_new;
        s_zm_new = 0xFF;
        if (v_view == VIEW_ZOOM && !s_flip)
            acrtc_write_reg(ACRTC_SAR1L, (uint16_t)(page_addr(s_page) + MW * (HUD_H + s_zm_top)));
    }
    if (s_pflip) {                      /* 3D の型の 1 枚を描き終えた：頁を替える。3D の型は空きのたびに 1 枚を描き
                                         * 終えるので、ここで返さずに、下の型の頼みと描き直しも見る */
        s_pflip = 0;
        page_flip();
    }
    if (s_flip == 1) {                  /* 描き終えた：先に色の表を替える（次のフレームから効く） */
        s_tab = s_next;
        s_flip = 2;
        return;
    }
    if (s_flip == 2) {                  /* 頁を替える */
        v_view = s_next;
        s_next = 0xFF;
        s_flip = 0;
        s_age = 0;
        v_view_flips++;
        page_flip();
        if (v_view != VIEW_WIRE)
            fx_park();
        return;
    }
    if (s_arm && (s_go || !v_play)) {
        s_arm = s_go = 0;
        unsigned want = v_view_want;
        if (want == VIEW_DESK) {
            s_next = 0xFF;
            if (v_view != VIEW_DESK) {
                v_view = VIEW_DESK;
                s_tab = VIEW_DESK;
                gfx_reinit();
                fx_park();              /* 線の型から戻ったとき、DSP を止める（回し続けると 1 コマ約 2.6 ms 重い） */
            }
        } else if (want != v_view) {
            if (want != s_next)
                start(want);
        } else {
            s_next = 0xFF;              /* 今の型に戻す（描きかけの頁は捨てる） */
        }
        return;
    }
    /* 裏の頁に描き直して替える（崩れから戻す、席と台数が変わった）。3D の型は毎フレーム頁を替えて前に描いた所を
     * 地の写しから戻すので、時間では描き直さない（地を描き直す間は動きが止まる） */
    if (v_view != VIEW_DESK && s_next == 0xFF
        && ((!VIEW_PAGED(v_view) && ++s_age >= REFRESH) || (!VIEW_ISSC(v_view) && key_now() != s_key)))
        start(v_view);
}

/* コマンドの DMA が止まっている（gfx_poll）：残の型の記録と描き戻しを始めるか、1 段進める */
void view_aux(void)
{
    if (fx_busy()) {
        fx_poll();
        return;
    }
    if (v_view == VIEW_ECHO && s_next == 0xFF && !s_flip)
        ec_aux();
}

/* 文字 ROM の読みが替わった（ベンド）：型を見せていれば、次の空きで裏の頁に描き直して替える（字化けを見せる） */
void view_refresh(void)
{
    if (VIEW_ISSC(v_view))
        sc_text();                      /* 場面も字だけ */
    else if (VIEW_PAGED(v_view))
        v3_text();                      /* 3D の型は字だけを描き直す（地を描き直すと動きが止まる） */
    else if (v_view != VIEW_DESK)
        s_age = REFRESH;
}

/* 表示のレジスタを書き直した（VRAM が崩れた）：型を見せていれば、頁を向け直して描き直す */
void view_reinit(void)
{
    if (v_view == VIEW_DESK)
        return;
    set_regs();
    s_flip = 0;
    start(v_view);
}

unsigned view_table(uint16_t *top, uint16_t *w, uint16_t *first, unsigned max_words)
{
    s_tw = w;
    s_tend = w + max_words;
    s_tf = first;
    s_tn = 0;
    for (unsigned i = 0; i < 16; i++)
        top[i] = BLACK;
    top[1] = 0x334U;
    top[4] = 0x778U;
    top[15] = WHITE;
    switch (s_tab) {
    case VIEW_BARS: br_table(top); break;
    case VIEW_RING: rg_table(top); break;
    case VIEW_STRIPE: st_table(top); break;
    case VIEW_SCOPE: sp_table(top); break;
    case VIEW_GRID: gd_table(top); break;
    case VIEW_TYPE: ty_table(top); break;
    case VIEW_WIRE: wr_table(top); break;
    case VIEW_ECHO: ec_table(top); break;
    case VIEW_ZOOM: zm_table(top); break;
    default:
        if (VIEW_ISSC(s_tab))
            sc_table(s_tab, top);
        else if (VIEW_PAGED(s_tab))
            v3_table(s_tab, top);
        break;
    }
    if (!s_tn && t_at(190, 1))          /* 表は空にしない（割込みは来る） */
        T_PUT(14, top[14]);
    *s_tw++ = *s_tf;
    v_raster_irqs = (uint16_t)s_tn;
    return (unsigned)(s_tw - w);
}
