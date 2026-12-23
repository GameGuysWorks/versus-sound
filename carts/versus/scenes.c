/* scenes.c：章ごとの場面（ゲーム × 音のソフトの画面。README.md §06「場面」、DR-029）。
 *
 * どの場面も同じ決まり：呼ぶ席が 1 小節打つと、その音が物になってちょうど 1 小節かけて返す席に届き、返す席が次の小節の
 * 同じ所で打つ（合う・遅れる・外す）。ゲームの場は、そのまま音のソフトの画面（ステップの並び、針の計りなど）になる。
 *
 * 描き方：
 *  - 地の絵と描く物の絵は ROM にあり（scenes.py が作る）、場面に入るときに 68000 が Staging RAM に写し、Data Fabric の
 *    DMA で VRAM に運ぶ。地の絵は先に見えていない頁に書いて頁を替え、描く物はその後で運ぶ（替わるのを待たせない）。
 *  - 置き場は、型を見せている間は使わない卓の画面の所。語番地 0〜12,287 が地の写しで、その後ろと、頁の後ろの空きに
 *    描く物。卓の画面に戻るときは gfx_reinit が全部描き直す。
 *  - 毎回の 1 枚：前にその頁に描いた所を地の写しから CPY で戻し、描く物を、型の AND と絵の OR の 2 回の SCPY で写す。
 *    VRAM の中だけで済むので、68000 は番地を 18 語書くだけ。升・輪・火花・針は図形の命令で描く。
 *  - 頁の上でめったに変わらない所（上の帯、型の窓、鍵の灯）は、地の写しに描いて、2 つの頁に写す。
 *  - VRAM が崩れても戻るよう、地の写しと描く物を ROM から少しずつ運び直す（1 枚に 2 行、約 10 秒で全部）。
 *  - 色はラスタの割込みの表（ROM に組んである）を写し、拍や崩れで替わる色だけを書く。
 */
#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "fc85.h"
#include "vs.h"
#include "scene.h"

#define BUDGET   20U                    /* 1 段の 68000 の手間（ラスタの本数、約 1.3 ms） */
#define LOADROWS 14U                    /* 運ぶ 1 段の行 */
#define HEALROWS 2U

/* ---------------------------------------------------------------- 頁と、描いた所 */

#define BX_MAX 72U
struct box {
    uint8_t w0, w1, y0, y1;             /* 語の列、行（どちらも含む） */
};
static struct box s_bx[2][BX_MAX];
static uint8_t s_bn[2];
static uint8_t s_pok[2];                /* 頁に地がある */
static uint8_t s_pi;                    /* 描いている頁 */
unsigned sc_pi;
unsigned sc_pg;
uint8_t sc_fine[2];                     /* 頁ごとの横の細かい送り（0〜3 画素。行 0〜161） */
struct sctp sc_tp[2], sc_tv;             /* 頁ごとの、色の表に要ること。いま見せている頁のもの */
static uint16_t s_at[2];                /* 頁ごとの、様子を読んだ時（ラスタ） */
uint16_t sc_lead = 900;                 /* 様子を読んでから見えるまでのラスタ（ならしたもの） */
static uint16_t s_l0;
static const struct scene *s_sc;
static const struct spr *s_spr;
uint8_t sc_u, sc_i;                       /* 1 枚の仕事の番号と、その中の番号 */
int sc_cy0, sc_cy1;                /* 描く物を置ける行（sc_cy1 は含まない） */
#if SC_PROF
uint32_t v_scsum[16];                   /* 仕事ごとのラスタの和（0〜11 は描く仕事、12 運び直し、13 頭、14 戻す、15 枚数） */
#define PROF(i, n) (v_scsum[i] += (n))
#else
#define PROF(i, n) ((void)(i), (void)(n))
#endif
uint16_t v_scmax;                       /* 1 枚の段の数（いちばん多いとき） */
uint16_t v_scboxes;                     /* 1 枚で戻した所の数（いちばん多いとき） */

static unsigned lines(void)
{
    int d = (int)(REG_VIDEO_LINE & 0x1FFU) - (int)s_l0;
    return (unsigned)(d < 0 ? d + 262 : d);
}

/* 描いた所を覚える（次にこの頁を描くとき戻す）。続けて描いた物とだけまとめる（全部の組を比べると 68000 が重い） */
HOT static void dirty_pg(unsigned pi, int x0, int y0, int x1, int y1)
{
    if (y0 < 0)
        y0 = 0;
    if (y1 > 191)
        y1 = 191;
    if (x0 < 0)
        x0 = 0;
    if (x1 > 255)
        x1 = 255;
    if (x1 < x0 || y1 < y0)
        return;
    uint8_t w0 = (uint8_t)((unsigned)x0 >> 2), w1 = (uint8_t)((unsigned)x1 >> 2), a0 = (uint8_t)y0, a1 = (uint8_t)y1;
    unsigned n = s_bn[pi];
    struct box *b = &s_bx[pi][n];
    if (n) {
        b--;
        if (n >= BX_MAX || (w0 <= b->w1 && b->w0 <= w1 && a0 <= b->y1 && b->y0 <= a1)) {
            if (w0 < b->w0)
                b->w0 = w0;
            if (w1 > b->w1)
                b->w1 = w1;
            if (a0 < b->y0)
                b->y0 = a0;
            if (a1 > b->y1)
                b->y1 = a1;
            return;
        }
        b++;
    }
    b->w0 = w0;
    b->w1 = w1;
    b->y0 = a0;
    b->y1 = a1;
    s_bn[pi] = (uint8_t)(n + 1U);
}

void sc_dirty(int x0, int y0, int x1, int y1)
{
    dirty_pg(s_pi, x0, y0, x1, y1);
}

/* 地の写しを描き替えた所：2 つの頁に写す */
HOT void sc_dirty2(int x0, int y0, int x1, int y1)
{
    dirty_pg(0, x0, y0, x1, y1);
    dirty_pg(1, x0, y0, x1, y1);
}

/* 覚えた所を地の写しから戻す。early で先に呼んでもよい（begin が地の写しを描き替えた所は、後でもう 1 回写す） */
HOT void sc_restore(void)
{
    unsigned n = s_bn[s_pi];
    const struct box *b = s_bx[s_pi];
    if (n > v_scboxes)
        v_scboxes = (uint16_t)n;
    uint16_t pg = (uint16_t)sc_pg, *p = g_room(9U * n);
    for (; n; n--, b++) {
        uint16_t off = (uint16_t)(((unsigned)b->y0 << 6) + b->w0), a = (uint16_t)(pg + off);
        *p++ = ACRTC_WPR | ACRTC_P_RWPH;
        *p++ = (uint16_t)(0x4000U | a >> 12);
        *p++ = ACRTC_WPR | ACRTC_P_RWPL;
        *p++ = (uint16_t)(a << 4);
        *p++ = ACRTC_CPY | 0x0100U;
        *p++ = (uint16_t)(off >> 12);
        *p++ = (uint16_t)(off << 4);
        *p++ = (uint16_t)(b->w1 - b->w0);
        *p++ = (uint16_t)(b->y0 - b->y1);
    }
    g_end(p);
    s_bn[s_pi] = 0;
}

/* ---------------------------------------------------------------- 描く物 */

/* 描く物 id の基準の点を (x, y) に置く。頁 base に。描いた所は呼ぶ側で覚える（戻り：置いた外形は s_ex*） */
int sc_ex0, sc_ex1, sc_ey0, sc_ey1;
HOT int sc_at(unsigned base, unsigned id, int x, int y)
{
    const struct spr *s = &s_spr[id];
    x += s->ox;
    y += s->oy;
    if (s->sh == 4U) {
        s += x & 3;
    } else if (s->sh == 2U) {
        x += 1;
        s += (x >> 1) & 1;
    } else {
        x += 2;
    }
    int wx = x >> 2, w = s->w, h = s->h;
    uint16_t skip = 0;
    if (wx < 0) {
        skip = (uint16_t)-wx;
        w += wx;
        wx = 0;
    }
    if (wx + w > (int)MW)
        w = (int)MW - wx;
    if (y < sc_cy0) {
        int d = sc_cy0 - y;
        skip = (uint16_t)(skip + ((unsigned)d << 6));
        h -= d;
        y = sc_cy0;
    }
    if (y + h > sc_cy1)
        h = sc_cy1 - y;
    if (w <= 0 || h <= 0)
        return 0;
    uint16_t dst = (uint16_t)(base + ((unsigned)y << 6) + (unsigned)wx);
    uint16_t dh = (uint16_t)(0x4000U | dst >> 12), dl = (uint16_t)(dst << 4), ax = (uint16_t)(w - 1), ay = (uint16_t)(1 - h);
    uint16_t *p = g_room(18), a = s->msk;
    if (a) {                            /* 描く所を 0 に（AND） */
        a = (uint16_t)(a + skip);
        *p++ = ACRTC_WPR | ACRTC_P_RWPH;
        *p++ = dh;
        *p++ = ACRTC_WPR | ACRTC_P_RWPL;
        *p++ = dl;
        *p++ = ACRTC_SCPY | 0x0100U | ACRTC_OPM_AND;
        *p++ = (uint16_t)(a >> 12);
        *p++ = (uint16_t)(a << 4);
        *p++ = ax;
        *p++ = ay;
    }
    a = (uint16_t)(s->img + skip);
    *p++ = ACRTC_WPR | ACRTC_P_RWPH;
    *p++ = dh;
    *p++ = ACRTC_WPR | ACRTC_P_RWPL;
    *p++ = dl;
    *p++ = s->msk || s->glow ? ACRTC_SCPY | 0x0100U | ACRTC_OPM_OR : ACRTC_CPY | 0x0100U;
    *p++ = (uint16_t)(a >> 12);
    *p++ = (uint16_t)(a << 4);
    *p++ = ax;
    *p++ = ay;
    g_end(p);
    sc_ex0 = wx << 2;
    sc_ex1 = sc_ex0 + (w << 2) - 1;
    sc_ey0 = y;
    sc_ey1 = y + h - 1;
    return 1;
}

void sc_put(unsigned id, int x, int y)
{
    if (sc_at(sc_pg, id, x, y))
        sc_dirty(sc_ex0, sc_ey0, sc_ex1, sc_ey1);
}

/* いくつかの物をまとめて 1 つの所として覚える：acc_new、put_acc…、acc_end */
static int s_ax0, s_ax1, s_ay0, s_ay1;
void sc_acc_new(void)
{
    s_ax0 = s_ay0 = 999;
    s_ax1 = s_ay1 = -1;
}
void sc_acc(int x0, int y0, int x1, int y1)
{
    if (x0 < s_ax0)
        s_ax0 = x0;
    if (x1 > s_ax1)
        s_ax1 = x1;
    if (y0 < s_ay0)
        s_ay0 = y0;
    if (y1 > s_ay1)
        s_ay1 = y1;
}
void sc_put_acc(unsigned id, int x, int y)
{
    if (sc_at(sc_pg, id, x, y))
        sc_acc(sc_ex0, sc_ey0, sc_ex1, sc_ey1);
}
void sc_acc_end(void)
{
    sc_dirty(s_ax0, s_ay0, s_ax1, s_ay1);
}

/* 地の写しに置く */
void sc_put_bg(unsigned id, int x, int y)
{
    if (sc_at(BG, id, x, y))
        sc_dirty2(sc_ex0, sc_ey0, sc_ex1, sc_ey1);
}

/* 楕円の線（横の半径 rx、横：縦の 2 乗の比 a：b）。所は acc に足す */
void sc_ring(int x, int y, unsigned a, unsigned b, int rx, int ry)
{
    uint16_t *p = g_room(7);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)x;
    p[2] = (uint16_t)-y;
    p[3] = ACRTC_ELPS | G_AM;
    p[4] = (uint16_t)a;
    p[5] = (uint16_t)b;
    p[6] = (uint16_t)rx;
    g_end(p + 7);
    sc_acc(x - rx, y - ry - 1, x + rx, y + ry + 1);
}

/* ---------------------------------------------------------------- 運ぶ */

static uint8_t s_ld;                    /* 0 運び終えた、1〜 運んでいる絵の番号＋1 */
static uint16_t s_lrow;
static uint8_t s_hi;                    /* 運び直している絵 */
static uint16_t s_hrow;

HOT static void rows_out(unsigned at, const uint16_t *w, unsigned rows)
{
    uint32_t *d = (uint32_t *)(void *)g_room(8U + rows * MW);
    uint16_t *q = g_dwt(at, MW, rows);
    const uint32_t *s = (const uint32_t *)(const void *)w;
    d = (uint32_t *)(void *)q;
    for (unsigned n = rows * (MW / 8U); n; n--) {
        *d++ = *s++;
        *d++ = *s++;
        *d++ = *s++;
        *d++ = *s++;
    }
    g_end(q + rows * MW);
}

/* 絵 k を行 *row から 1 段（列に空きがなければ何もしない）。終わったら 0 */
static int carry(unsigned k, uint16_t *row, unsigned at, unsigned rows)
{
    const struct scload *l = &s_sc->load[k];
    unsigned left = l->rows - *row, n = left < rows ? left : rows;
    if (g_left() < 16U + n * MW)
        return 1;                       /* 前の DMA を待つ（主の処理は止めない） */
    rows_out(at + *row * MW, l->w + *row * MW, n);
    *row = (uint16_t)(*row + n);
    return *row < l->rows;
}

/* 描く物を運ぶ 1 段。まず見せている頁の地を地の写しへ */
static int load_step(void)
{
    if (s_ld == 1U) {
        s_ld = 2;
        s_lrow = 0;
        g_copy_rect(BG, view_page() ? sc_pg + MW * VIEW_ROWS : sc_pg - MW * VIEW_ROWS, MW, VIEW_ROWS);
        return 1;
    }
    if (carry(s_ld - 1U, &s_lrow, s_sc->load[s_ld - 1U].at, LOADROWS))
        return 1;
    s_lrow = 0;
    if (++s_ld > s_sc->nload)
        s_ld = 0;
    return s_ld != 0;
}

/* 運び直す：1 枚に 2 行 */
static void heal(void)
{
    const struct scload *l = &s_sc->load[s_hi];
    unsigned y = s_hrow;
    if (s_hi == 0 && y >= s_sc->skip0 && y < s_sc->skip1) {
        s_hrow = s_sc->skip1;
        if (s_hrow >= l->rows)          /* 地の全部を場面が描き直す：描く物へ */
            s_hrow = 0, s_hi = s_sc->nload > 1U;
        else
            s_sc->inval(y, s_sc->skip1);
        return;
    }
    int more = carry(s_hi, &s_hrow, l->at, HEALROWS);
    if (s_hi == 0 && s_hrow != y) {
        sc_dirty2(0, (int)y, 255, (int)s_hrow - 1);
        s_sc->inval(y, s_hrow);
    }
    if (!more) {
        s_hrow = 0;
        if (++s_hi >= s_sc->nload)
            s_hi = 0;
    }
}

/* ---------------------------------------------------------------- 掛け合い（どの場面も使う） */

struct duo sc_duo;
uint16_t sc_fr;                   /* 様子を進めたフレーム */
uint8_t sc_dt;                    /* 前の 1 枚からのフレーム */
uint8_t sc_bt;                    /* 拍の光（8〜0） */
struct gridv sc_gv;
uint8_t sc_rxseat;                       /* 便りを聞いたほかの席 */

static void duo_seats(unsigned ca, unsigned an)
{
    if (an == ca)
        an = (ca + 1U) & 3U;
    unsigned right = (ca & 1U) == (an & 1U) ? ca > an : ca & 1U;    /* 偶数の席が左、奇数の席が右 */
    D.call = (uint8_t)right;
    D.seat[right] = (uint8_t)ca;
    D.seat[right ^ 1U] = (uint8_t)an;
}

HOT static void duo_update(void)
{
    uint16_t fr = (uint16_t)bios_frame;
    unsigned dt = (uint16_t)(fr - sc_fr);
    sc_fr = fr;
    sc_dt = (uint8_t)(dt > 8U ? 8U : dt);
    unsigned ca = g_look.seat_a < 4 ? g_look.seat_a : (v_seat & 3U);
    unsigned an = g_look.seat_b < 4 ? g_look.seat_b : ca + 1U < v_units ? ca + 1U : 0U;      /* 待つ間は、台数の中の次の席 */
    duo_seats(ca, an);
    D.run = v_play && v_bar >= 0;
    s_at[s_pi] = (uint16_t)v_lines;
    unsigned ph = game_phase();
    if (D.run) {
        D.ans = (uint8_t)(v_bar & 1);
        D.clk = (uint8_t)(ph >> 8);
        D.step = (uint8_t)(((ph >> 8) * 683U) >> 13);
        D.beat = (uint8_t)(D.step >> 1);
        /* 見えるときの位置を描く：測ったラスタ × 1 ラスタのクロック（速さ × 1.668 ÷ 256、×256） */
        unsigned look = sc_bpm ? (unsigned)(mulu16((uint16_t)(mulu16((uint16_t)(sc_lead >> 2), sc_bpm) >> 6), 427U) >> 8) : LOOK;
        D.p = (int32_t)ph + (int32_t)look + (D.ans ? BARQ : 0);
        D.ex = (uint16_t)((unsigned)v_bar >> 1);
    } else {
        D.ans = 0;
        D.clk = D.step = D.beat = 0xFF;
        D.p = 0;
        D.ex = 0xFFFF;
    }
    scr_gridv(&sc_gv);
    scope_tick(0);
    scope_tick(1);
}

unsigned sc_side(unsigned seat)
{
    return seat == D.seat[1] ? 1U : 0U;
}

void sc_seat_top(uint16_t *top)
{
    for (unsigned k = 0; k < 2; k++) {
        const uint16_t *c = sc_seat[D.seat[k] & 3U];
        top[8 + 4 * k] = c[0];
        top[9 + 4 * k] = c[1];
        top[10 + 4 * k] = c[2];
    }
    top[11] = sc_seat[0][3];
}

/* 色の表：raster.c の 2 つの表に、前に写した中身が残っている。同じ表なら写さず、替わった色だけを書く。
 * tag は 2 つの表ごとの覚え（何を書いてあるか） */
struct tabmem {
    const uint16_t *at;
    const struct sctab *t;
    uint8_t tag[4];
};
static struct tabmem s_tm[2];
uint8_t *sc_tag;                        /* いま組んでいる表の覚え */

static void tab_forget(void)
{
    s_tm[0].at = s_tm[1].at = 0;
    s_tm[0].t = s_tm[1].t = 0;
}

uint16_t *sc_tab(const struct sctab *t)
{
    const uint16_t *at = view_t_pos();
    struct tabmem *m = s_tm[0].at == at ? &s_tm[0] : s_tm[1].at == at ? &s_tm[1] : !s_tm[0].at ? &s_tm[0] : &s_tm[1];
    int same = m->at == at && m->t == t;
    sc_tag = m->tag;
    if (!same) {
        m->at = at;
        m->t = t;
        for (unsigned i = 0; i < 4; i++)
            m->tag[i] = 0xFF;
    }
    return view_t_blk(t->first, same ? 0 : t->w, t->nw, t->nirq);
}

void sc_num3(char *d, unsigned v)
{
    unsigned h = divu16(v, 100);
    v -= h * 100U;
    unsigned t = divu16(v, 10);
    d[0] = (char)('0' + h);
    d[1] = (char)('0' + t);
    d[2] = (char)('0' + (v - t * 10U));
    d[3] = 0;
}

/* ================================================================ 場面で分け合う部品 */

void sc_str(int x, int y, const char *s, unsigned c, unsigned bg)
{
    int n = 0;
    while (s[n])
        n++;
    g_color(bg);
    g_rect(x, y, x + 8 * n - 1, y + 7);
    g_color(c);
    for (int i = 0; i < n; i++)
        if (s[i] != ' ')
            big_char(x + 8 * i, y, s[i], 1);
    sc_dirty2(x, y, x + 8 * n - 1, y + 7);
}

unsigned sc_level(unsigned seat)
{
    return seat == (v_seat & 3U) ? scope_level(0) : seat == sc_rxseat ? scope_level(1) : 0U;
}

uint8_t sc_follow(unsigned c, unsigned l)
{
    return (uint8_t)(l > c ? c + ((l - c + 1U) >> 1) : c - ((c - l + 7U) >> 3));
}

unsigned sc_face(unsigned hurt, unsigned fire, uint16_t f_fire, unsigned grin)
{
    return hurt ? 2U : fire && (uint16_t)(sc_fr - f_fire) < 8U ? 3U : grin ? 1U : 0U;
}

/* ================================================================ 場面の表と、views.c から */

static const struct scene *const s_scenes[] = {&sc_rally, &sc_dive, &sc_drive, &sc_clash, &sc_range, &sc_tape};     /* VIEW_RALLY から順に */

static const struct scene *scene_of(unsigned view)
{
    return s_scenes[view - VIEW_RALLY];
}

void sc_fresh(unsigned view)
{
    s_sc = scene_of(view);
    s_spr = s_sc->spr;
    sc_fr = (uint16_t)bios_frame;
    duo_update();
    s_sc->fresh();
}

/* 見えていない頁 pg に地の絵を運ぶ */
int sc_full(unsigned view, unsigned pg, unsigned pi, unsigned step)
{
    s_sc = scene_of(view);
    s_spr = s_sc->spr;
    if (step == 0)
        s_lrow = 0;
    if (carry(0, &s_lrow, pg, LOADROWS))
        return 1;
    s_pok[pi] = 1;
    s_pok[pi ^ 1U] = 0;
    sc_fine[0] = sc_fine[1] = 0;
    s_bn[0] = s_bn[1] = 0;
    s_ld = 1;
    tab_forget();
    s_hi = 0;
    s_hrow = 0;
    s_sc->inval(0, 192);
    return 0;
}

int sc_frame(unsigned view, unsigned pg, unsigned pi, unsigned step)
{
    (void)view;
    s_l0 = REG_VIDEO_LINE & 0x1FFU;
    sc_pg = pg;
    s_pi = (uint8_t)pi;
    sc_pi = pi;
    static uint8_t st;                  /* 0 運ぶ、1 1 枚の頭、2 描く、3 頭の続き */
    if (step == 0) {
        st = s_ld ? 0U : 1U;
        g_reset();
    }
    if (step + 1U > v_scmax && !s_ld)
        v_scmax = (uint16_t)(step + 1U);
    for (;;) {
        music_poll();
        if (st == 0) {
            if (!load_step())
                st = 1;
            return 1;
        }
        if (st == 1) {
            unsigned a = lines();
            if (!s_pok[s_pi]) {         /* この頁はまだ空：地の写しから全部 */
                g_copy_rect(sc_pg, BG, MW, VIEW_ROWS);
                s_pok[s_pi] = 1;
                s_bn[s_pi] = 0;
            }
            heal();                     /* 地の写しを ROM の絵に戻し、描き足し、頁へ写す（この順） */
            duo_update();
            PROF(12, lines() - a);
            st = 3;
            if (s_sc->early) {
                s_sc->early();
                return 1;               /* 主の側が列を流す */
            }
        }
        if (st == 3) {
            unsigned b = lines();
            sc_u = sc_i = 0;
            music_poll();
            s_sc->begin();
            unsigned c = lines();
            music_poll();
            sc_restore();
            PROF(13, c - b);
            PROF(14, lines() - c);
            PROF(15, 1U);
            st = 2;
        } else {
            unsigned a = lines(), u = sc_u < 12U ? sc_u : 11U;
            int more = s_sc->unit();
            PROF(u, lines() - a);
            if (!more)
                return 0;
        }
        if (lines() > BUDGET)
            return 1;
    }
}

int sc_ready(void)
{
    return !s_ld;
}

/* 頁 pi を見せた：色の表をその頁に合わせ、様子を読んでからのラスタを測る */
void sc_shown(unsigned pi)
{
    unsigned d = (uint16_t)((uint16_t)v_lines - s_at[pi]);
    sc_tv = sc_tp[pi];
    if (d < 2048U)
        sc_lead = (uint16_t)(sc_lead - (sc_lead >> 3) + (d >> 3));
}

void sc_table(unsigned view, uint16_t *top)
{
    s_sc = scene_of(view);
    s_sc->table(top);
    if (sc_bt)
        sc_bt--;
}

/* 拍ごと（どの型を見せていても）。速さは続いた 4 拍の長さから測る（クロックの 1 つずつは揺れる） */
uint8_t sc_bpm;
void sc_beat(unsigned downbeat)
{
    static uint32_t at[4];
    static uint8_t i, n;
    sc_bt = downbeat ? 8U : 6U;
    uint32_t t = v_lines, d = t - at[i];
    at[i] = t;
    i = (uint8_t)((i + 1U) & 3U);
    if (n < 4U)
        n++;
    else if (d > 15200U && d < 65536U)
        sc_bpm = (uint8_t)divu16(3776160U + (d >> 1), (uint16_t)d);     /* 4 拍 × 60 秒 × 毎秒 15,734 ラスタ */
    else
        n = 0, sc_bpm = 0;              /* 止まっていた */
}

void sc_note(unsigned view, unsigned seat, unsigned type, unsigned sour)
{
    if (seat != (v_seat & 3U))
        sc_rxseat = (uint8_t)seat;
    if (!v_play || v_bar < 0 || seat != ((unsigned)v_bar & 1U ? v_resp : v_caller))
        return;                         /* 番でない席の伴奏 */
    struct duo k = sc_duo;              /* 小節の頭の音は、次の 1 枚が様子を進めるより先に来る：今の番で見せて、戻す */
    duo_seats(v_caller, v_resp);
    D.run = 1;
    scene_of(view)->note(seat, type, sour);
    sc_duo = k;
}

void sc_text(void)
{
    if (s_sc)
        s_sc->inval(0, 0);              /* 字の型が替わった：字だけ描き直す */
}
