/* sc_dive.c：2 章の場面「潜る × 波形の編集」（README.md §06「場面」、DR-029）。共通の仕組みは scene.h。
 *
 * 画面は左へ流れる波形の編集の画面。前の人（呼ぶ席）が録音の頭で、いま鳴っている音を波形の歯として書いていく。上の
 * 歯は左の席、下の歯は右の席の音の大きさ。呼んだ音は、音の段の高さにすき間のある門になる。後ろの人（返す席）は再生の
 * 頭で、1 小節（160 画素）あとに門に着く。合えば門が自分の色に替わり、外すと門の中の玉が残って、人物が回る。
 *
 * 流し方：地の写しの行 0〜161 は、横に 256 画素で一回りする輪。1 語（4 画素）進むごとに、右の端に来る 1 列を ROM から
 * 運んだ列の絵で書き替える。1 枚ごとに、輪を 2 つに分けた CPY で頁に写してから、頁に人物などを描く（頁の行 0〜161 は
 * 毎回全部写すので、描いた所を覚えて戻さない）。写しは 1 枚の頭で先に頼み（d2_early）、その間に様子を進める。頼んだ後で
 * 輪に書いた所は、頁にも写す（d2_patch・d2_patches）。4 画素より細かい送りは ACRTC の横のスムーズスクロール（SDA）で、頁の
 * 語 0 の左の 0〜3 画素が隠れる。表示の幅と VRAM の幅が同じ（64 語）なので、右の端のその数だけの画素には、1 行下の
 * 語 0 の、隠れている画素が出る。そこに右の端の続きの列を、MASK で隠れた画素だけに書く（d2_edge）。 */
#include "scene.h"

#define TOP      16
#define BOT      162
#define PLAYX    72                     /* 再生の頭（返す人） */
#define RECX     232                    /* 録音の頭（呼ぶ人）。間の 160 画素が 1 小節 */
#define GATEY(t) (44 + 18 * (int)(t))   /* 音の段 1〜4 の門の真ん中の行 */
#define GAP      13
#define GW       18U                    /* 門の歯の幅（画素） */
#define OVW      176U                   /* 下の帯：4 小節（640 画素）を 176 列に */
#define OVY      177
#define NBUB     8U

enum { G_NONE, G_OPEN, G_FLASH, G_DONE, G_MISS };
struct d2gate {
    uint32_t wx;                        /* 世界の横の位置（画素） */
    uint16_t f0;
    uint8_t st, type, side, ov;         /* 呼んだ側、下の帯の列 */
};
struct d2man {
    int16_t y, ty, vy;                  /* 行×16 */
    uint16_t f_fire, f_hurt;
    uint8_t fire, hurt;
};
struct d2bub {
    uint32_t wx;
    int16_t y;                          /* 行×16 */
    uint8_t age, on;
};
static struct d2gate d2_g[16];          /* 掛け合い 2 つぶん（番号の偶奇で 8 つずつ） */
static struct d2man d2_m[2];
static struct d2bub d2_b[NBUB];
static uint8_t d2_pt[256], d2_pb[256];  /* 輪の列ごとの、上と下の歯の長さ */
static uint8_t d2_ov[OVW], d2_oc[OVW];  /* 下の帯の列の高さと色 */
static uint32_t d2_w;                   /* 画面の左の端の、世界の位置 */
static uint32_t d2_wp;                  /* 次に波形を書く列 */
static uint8_t d2_k;                    /* 輪の列 ＝ (世界の位置 ＋ d2_k) & 255 */
static uint8_t d2_new;
static uint16_t d2_px;                  /* 掛け合いの中の位置（画素） */
static uint16_t d2_ex;
static uint8_t d2_vd[SLOTS];
static uint8_t d2_oxr, d2_oxl;          /* 下の帯の、録音の頭と画面の左の端の列 */
static uint8_t d2_ovr;                  /* 描き直す下の帯の列（OVW なら済み） */
static int16_t d2_numbar;               /* 目盛りに番号を書いた小節 */
static int16_t d2_x[2];                 /* 人物の横の位置（画面） */
static uint8_t d2_f;                    /* いまの頁の細かい送り */
static uint8_t d2_jk;                   /* 判定の字：1 GOOD、2 LATE、3 MISS */
static uint16_t d2_jf;
static uint32_t d2_jw;
static int16_t d2_jy;
static uint16_t d2_hf;                  /* 音の輪（返したフレーム） */
static uint8_t d2_hon, d2_hc, d2_hy;
static struct {
    uint16_t f;
    uint32_t wx;
    uint8_t on, y;
} d2_st[2];                             /* 書く・抜くの星 */
static struct {
    uint8_t seat0, seat1, ok, face0, face1, step;       /* seat0 は偶数番地に：2 つの席の比べは 1 語にまとめられる */
    int16_t bar;
} d2_hud;

static void d2_fresh(void)
{
    for (unsigned i = 0; i < 16; i++)
        d2_g[i].st = G_NONE;
    for (unsigned k = 0; k < 2; k++) {
        d2_m[k].y = d2_m[k].ty = (int16_t)((80 + 16 * (int)k) * 16);
        d2_m[k].vy = 0;
        d2_m[k].fire = d2_m[k].hurt = 0;
        d2_st[k].on = 0;
    }
    for (unsigned i = 0; i < NBUB; i++)
        d2_b[i].on = 0;
    for (unsigned i = 0; i < OVW; i++) {
        d2_ov[i] = 0;
        d2_oc[i] = 3;
    }
    for (unsigned s = 0; s < SLOTS; s++)
        d2_vd[s] = 0;
    d2_ex = 0xFFFF;
    d2_jk = d2_hon = 0;
    d2_new = 1;
}

static void d2_inval(unsigned y0, unsigned y1)
{
    if (y1 - y0 >= 192U)
        d2_new = 1;
    d2_hud.ok = 0;                      /* 0〜0 は字だけ描き直す */
}

/* ---------------------------------------------------------------- 打 */

static void d2_star(unsigned i, uint32_t wx, unsigned type)
{
    d2_st[i].on = 1;
    d2_st[i].f = (uint16_t)bios_frame;
    d2_st[i].wx = wx;
    d2_st[i].y = (uint8_t)GATEY(type);
}

/* 門を抜けた：門が返した席の色で光る */
static void d2_pass(struct d2gate *g)
{
    g->st = G_FLASH;
    g->f0 = 0;                          /* 0：まだ描いていない */
    d2_hon = 1;
    d2_hf = (uint16_t)bios_frame;
    d2_hc = (uint8_t)(8U + 4U * (g->side ^ 1U));
    d2_hy = (uint8_t)GATEY(g->type);
    d2_star(1, g->wx, g->type);
}

static void d2_note(unsigned seat, unsigned type, unsigned sour)
{
    if (type < 1 || type > 4)
        return;
    unsigned k = sc_side(seat), slot = (v_clk * 683U) >> 13;
    unsigned ans = (unsigned)v_bar & 1U;
    d2_m[k].fire = 1;
    d2_m[k].f_fire = (uint16_t)bios_frame;
    if (ans) {
        struct d2gate *g = &d2_g[(((unsigned)v_bar >> 1) & 1U) * 8U + (slot & 7U)];
        if (g->st == G_OPEN && g->type == type && !sour)
            d2_pass(g);
    }
}

/* ---------------------------------------------------------------- 輪（地の写し）に描く */

/* 世界の語 ww の列の絵。ahead は画面の左の端の語からの数 */
static unsigned d2_col(unsigned ww, unsigned ahead)
{
    unsigned c = ((unsigned)d2_px >> 2) + ahead;        /* 掛け合い（80 語）の中の語。小節の線は 40 語ごと */
    while (c >= 40U)
        c -= 40U;
    if (c == 18U)
        return d2_spr[D2_COL5].img;
    while (c >= 5U)
        c -= 5U;
    if (c == 3U)
        return d2_spr[D2_COL4].img;
    unsigned h = (ww * 29U >> 2) & 7U;
    return d2_spr[h < 4U ? D2_COL0 + h : D2_COL0].img;
}

/* 輪の行 y から rows 行を頁へ。off 語ずらして（外したときの乱れ） */
static void d2_ring(unsigned y, unsigned rows, unsigned off)
{
    unsigned s = (((unsigned)(d2_w >> 2)) + (d2_k >> 2) + off) & 63U, a = y * MW;
    g_copy_rect(sc_pg + a, BG + a + s, 64U - s, rows);
    if (s)
        g_copy_rect(sc_pg + a + 64U - s, BG + a, s, rows);
}

/* 輪の写しを頼んだ後で描き替えた所（世界の列 a から n 列）：頁にも写す */
static struct {
    uint8_t w, n, y, rows;              /* 輪の語、語の数、行 */
} d2_pc[6];
static uint8_t d2_pn;
static void d2_patch(uint32_t a, unsigned n, unsigned y, unsigned rows)
{
    unsigned q = ((unsigned)a + d2_k) & 255U;
    if (d2_pn >= 6U)
        return;
    d2_pc[d2_pn].w = (uint8_t)(q >> 2);
    d2_pc[d2_pn].n = (uint8_t)(((q & 3U) + n + 3U) >> 2);
    d2_pc[d2_pn].y = (uint8_t)y;
    d2_pc[d2_pn++].rows = (uint8_t)rows;
}

static void d2_patches(void)
{
    unsigned s = (((unsigned)(d2_w >> 2)) + (d2_k >> 2)) & 63U;
    for (unsigned i = 0; i < d2_pn; i++) {
        unsigned w = d2_pc[i].w, n = d2_pc[i].n, a = d2_pc[i].y * MW, pw = (w - s) & 63U;
        while (n && pw < 64U) {
            unsigned m = n > 64U - w ? 64U - w : n;     /* 輪の継ぎ目で分ける */
            if (m > 64U - pw)
                m = 64U - pw;
            g_copy_rect(sc_pg + a + pw, BG + a + w, m, d2_pc[i].rows);
            n -= m;
            pw += m;
            w = (w + m) & 63U;
        }
    }
}

/* 世界の列 a から n 列の歯を、山の色 c1 と中の色 c2 で */
HOT static void d2_paint(uint32_t a, unsigned n, unsigned c1, unsigned c2)
{
    for (unsigned r = 0; r < 2; r++) {
        g_color(r ? c2 : c1);
        uint16_t *p = g_room(12U * n);
        uint8_t q = (uint8_t)((unsigned)a + d2_k);
        for (unsigned i = n; i; i--, q++) {
            uint16_t t = d2_pt[q], b = d2_pb[q];
            if (r) {
                t = (uint16_t)((t + 1U) >> 1);
                b = (uint16_t)((b + 1U) >> 1);
            }
            *p++ = ACRTC_AMOVE;
            *p++ = q;
            *p++ = (uint16_t)-TOP;
            *p++ = ACRTC_ALINE | G_AM;
            *p++ = q;
            *p++ = (uint16_t)(1 - TOP - t);
            *p++ = ACRTC_AMOVE;
            *p++ = q;
            *p++ = (uint16_t)-(BOT - 1);
            *p++ = ACRTC_ALINE | G_AM;
            *p++ = q;
            *p++ = (uint16_t)(b - BOT);
        }
        g_end(p);
    }
    d2_patch(a, n, TOP, BOT - TOP);
}

/* 下の帯の列 c（描いた所は呼ぶ側が d2_ovmark で覚える） */
HOT static void d2_ovcol(unsigned c)
{
    uint16_t x = (uint16_t)(4U + c), a = d2_ov[c];
    g_color(0);
    uint16_t *p = g_room(6);
    p[0] = ACRTC_AMOVE;
    p[1] = p[4] = x;
    p[2] = (uint16_t)-(OVY - 10);
    p[3] = ACRTC_ALINE | G_AM;
    p[5] = (uint16_t)-(OVY + 10);
    g_end(p + 6);
    if (!a)
        return;
    g_color(d2_oc[c]);
    p = g_room(6);
    p[0] = ACRTC_AMOVE;
    p[1] = p[4] = x;
    p[2] = (uint16_t)(a - OVY);
    p[3] = ACRTC_ALINE | G_AM;
    p[5] = (uint16_t)(-OVY - a);
    g_end(p + 6);
}

static void d2_ovmark(unsigned a, unsigned b)   /* 列 a〜b（回り込んだら帯の全部） */
{
    if (a > b)
        a = 0, b = OVW - 1U;
    sc_dirty2(4 + (int)a, OVY - 10, 4 + (int)b, OVY + 10);
}

static unsigned d2_ovx(unsigned lw)     /* 4 小節の中の位置（画素）→ 列 */
{
    while (lw >= 640U)
        lw -= 640U;
    return divu16(lw * 11U, 40);
}

static unsigned d2_level(unsigned k)
{
    return sc_level(D.seat[k]);
}

/* 録音の頭が進んだ列に、いまの音の大きさで歯を書く。g は頭がいま書いている門（なければ 0） */
HOT static void d2_write(uint32_t to, const struct d2gate *g)
{
    unsigned n = (unsigned)(to - d2_wp), lt = d2_level(0) >> 4, lb = d2_level(1) >> 4, top = 0;
    if (n > 32U)
        n = 32U, d2_wp = to - 32U;
    while (n) {
        unsigned in = 0, m = n;
        if (g && d2_wp < g->wx) {
            if (m > (unsigned)(g->wx - d2_wp))
                m = (unsigned)(g->wx - d2_wp);
        } else if (g && d2_wp < g->wx + GW) {
            unsigned j = (unsigned)(g->wx + GW - d2_wp);
            in = 1;
            if (m > j)
                m = j;
        }
        uint8_t w = (uint8_t)d2_wp, q = (uint8_t)((unsigned)d2_wp + d2_k);
        const uint16_t *e = in ? d2_env + (d2_wp - g->wx) : 0;
        int16_t gt = 0, gb = 0;
        if (in) {
            gt = (int16_t)(GATEY(g->type) - GAP - TOP);
            gb = (int16_t)(BOT - GATEY(g->type) - GAP);
        }
        for (unsigned i = m; i; i--, w++, q++) {
            const uint8_t *l = d2_land[w];
            int16_t t = (int16_t)(l[0] + lt), b = (int16_t)(l[1] + lb);
            if (e) {
                uint16_t k = *e++;
                if (gt > t)
                    t = (int16_t)(t + (int16_t)(mulu16((uint16_t)(gt - t), k) >> 8));
                if (gb > b)
                    b = (int16_t)(b + (int16_t)(mulu16((uint16_t)(gb - b), k) >> 8));
            }
            d2_pt[q] = (uint8_t)t;
            d2_pb[q] = (uint8_t)b;
            if (t < b)
                t = b;
            if ((unsigned)t > top)
                top = (unsigned)t;
        }
        d2_paint(d2_wp, m, in ? 10U + 4U * g->side : 1U, in ? 9U + 4U * g->side : 2U);
        d2_wp += m;
        n -= m;
    }
    if (top) {                          /* 下の帯：録音の頭の列 */
        unsigned x = d2_ovx((D.ex & 1U) * 320U + d2_px + RECX);
        unsigned c = d2_oxr, c0 = c;
        for (unsigned i = 0; i < 6U && c != x; i++) {
            if (++c >= OVW)
                c = 0;
            d2_ov[c] = (uint8_t)(1U + ((top * 24U) >> 8));
            d2_oc[c] = (uint8_t)(g && d2_wp <= g->wx + GW + 2U ? 9U + 4U * g->side : 1U);
            d2_ovcol(c);
        }
        if (c != c0)
            d2_ovmark(c0, c);
        d2_oxr = (uint8_t)x;
    }
}

/* 目盛りの小節の番号：小節の線が録音の頭を過ぎたら、その右に */
static void d2_number(void)
{
    int bar = (int)(D.ex * 2U) + (d2_px >= 164U ? 1 : 0);
    unsigned lx = d2_px >= 164U ? 160U : 0U;
    if (bar == d2_numbar || d2_px < lx + 12U)
        return;
    d2_numbar = (int16_t)bar;
    char d[4];
    sc_num3(d, (unsigned)bar + 1U);
    unsigned q = ((unsigned)d2_w - d2_px + lx + RECX + 4U + d2_k + 4U) & 0xF8U;     /* 8 の倍数：輪の継ぎ目をまたがない */
    d2_patch(q - d2_k, 24, 0, TOP);
    for (unsigned i = 0; i < 3; i++, q = (q + 8U) & 255U) {
        char c[2] = {d[i], 0};
        g_text(BG, (int)q, 3, c);
    }
}

/* ---------------------------------------------------------------- 下の帯の字 */

static void d2_strip(void)
{
    unsigned all = !d2_hud.ok, grin = d2_jk == 1U || d2_jk == 2U;
    unsigned f0 = sc_face(d2_m[0].hurt, d2_m[0].fire, d2_m[0].f_fire, grin && D.call != 0U);
    unsigned f1 = sc_face(d2_m[1].hurt, d2_m[1].fire, d2_m[1].f_fire, grin && D.call != 1U);
    d2_hud.ok = 1;
    if (all) {
        g_fill(BG + MW * BOT, MW, 1, 0x3U);
        sc_dirty2(0, BOT, 255, BOT);
    }
    if (all || d2_hud.seat0 != D.seat[0] || d2_hud.seat1 != D.seat[1]) {
        d2_hud.seat0 = D.seat[0];
        d2_hud.seat1 = D.seat[1];
        char u[3] = {'U', (char)('1' + D.seat[0]), 0};
        g_text(BG, 184, 181, u);
        u[1] = (char)('1' + D.seat[1]);
        g_text(BG, 236, 181, u);
        sc_dirty2(184, 181, 251, 188);
    }
    if (all || d2_hud.face0 != f0) {
        d2_hud.face0 = (uint8_t)f0;
        g_fill(BG + MW * 165U + 46U, 4, 15, 0);
        sc_put_bg(D2_FACE0OK + f0, 184, 165);
        sc_dirty2(184, 165, 199, 179);
    }
    if (all || d2_hud.face1 != f1) {
        d2_hud.face1 = (uint8_t)f1;
        g_fill(BG + MW * 165U + 59U, 4, 15, 0);
        sc_put_bg(D2_FACE1OK + f1, 236, 165);
        sc_dirty2(236, 165, 251, 179);
    }
    int bar = D.run ? v_bar + 1 : 0;
    if (all || d2_hud.bar != bar) {
        d2_hud.bar = (int16_t)bar;
        char d[4];
        sc_num3(d, (unsigned)bar);
        g_text(BG, 204, 167, d);
        sc_dirty2(204, 167, 227, 174);
    }
    if (all || d2_hud.step != D.step) {
        unsigned old = d2_hud.step;
        d2_hud.step = D.step;
        for (unsigned s = 0; s < SLOTS; s++) {
            if (!all && s != old && s != D.step)
                continue;
            int x = 202 + 4 * (int)s;
            g_color(s == D.step ? 7U : 3U);
            g_rect(x, 183, x + 2, 186);
        }
        sc_dirty2(202, 183, 232, 186);
    }
}

/* ---------------------------------------------------------------- 1 枚の頭 */

/* 送りを進め、右の端に来た列を書き替える */
HOT static void d2_scroll(void)
{
    uint32_t nw = d2_w;
    if (D.run) {
        d2_px = (uint16_t)divu16((uint32_t)D.p * 5U, 768);
        nw = (uint32_t)D.ex * 320U + d2_px;
    }
    if (d2_new) {                       /* 運んだばかり：目盛りが拍に合うように、輪の頭を決める */
        unsigned r = (unsigned)d2_px & ~3U;
        while (r >= 160U)
            r -= 160U;
        d2_k = (uint8_t)(r - ((unsigned)nw & ~3U));
        d2_w = nw;
        d2_new = 0;
        d2_wp = nw + RECX;
        d2_ovr = 0;
        d2_numbar = -1;
        d2_oxr = (uint8_t)d2_ovx((D.ex & 1U) * 320U + d2_px + RECX);
        d2_oxl = (uint8_t)d2_ovx((D.ex & 1U) * 320U + d2_px);
        for (unsigned a = RECX / 4; a < 64U; a++)       /* 録音の頭より右は、まだ何もない */
            g_copy_rect(BG + ((((unsigned)(nw >> 2) + a) + (d2_k >> 2)) & 63U), d2_col((unsigned)(nw >> 2) + a, a), 1, BOT);
        return;
    }
    int32_t adv = (int32_t)(nw - d2_w);
    if (adv < 0 || adv > 64) {          /* 頭出し、止めて始めた：輪はそのまま、数え方だけを合わせる */
        unsigned d = (unsigned)adv & 3U;
        d2_k = (uint8_t)(d2_w + d2_k + d - nw);
        d2_w = nw - d;
        d2_wp = nw + RECX;
        d2_numbar = -1;
        for (unsigned i = 0; i < 16; i++)
            d2_g[i].st = G_NONE;
        for (unsigned i = 0; i < NBUB; i++)
            d2_b[i].on = 0;
        d2_st[0].on = d2_st[1].on = d2_jk = 0;
    }
    unsigned w0 = (unsigned)(d2_w >> 2), w1 = (unsigned)(nw >> 2);
    d2_w = nw;
    for (unsigned ww = w0 + 1U; ww <= w1; ww++)
        g_copy_rect(BG + ((ww + 63U + (d2_k >> 2)) & 63U), d2_col(ww + 63U, 63U - (w1 - ww)), 1, BOT);
}

HOT static void d2_events(void)
{
    unsigned base = (D.ex & 1U) * 8U;
    uint32_t wex = d2_w - d2_px;        /* この掛け合いの頭 */
    if (D.ex != d2_ex) {
        d2_ex = D.ex;
        for (unsigned s = 0; s < SLOTS; s++) {
            d2_g[base + s].st = G_NONE;
            d2_vd[s] = 0;
        }
    }
    const struct d2gate *last = 0;
    for (unsigned s = 0; s < SLOTS; s++) {
        struct d2gate *g = &d2_g[base + s];
        unsigned t = sc_gv.a[s];
        uint32_t wx = wex + 20U * s + RECX;
        if (g->st == G_NONE && t >= 1U && t <= 4U && wx <= d2_w + RECX && wx >= d2_w) {
            g->st = G_OPEN;
            g->type = (uint8_t)t;
            g->side = D.call;
            g->wx = wx;
            g->ov = (uint8_t)d2_ovx((D.ex & 1U) * 320U + 20U * s + RECX);
            if (d2_wp > wx)             /* 音は頭が少し過ぎてから届く：そこから書き直す */
                d2_wp = wx;
            d2_star(0, wx, t);
        }
        unsigned v = sc_gv.verdict[s];
        if (v != d2_vd[s] && D.ans) {
            d2_vd[s] = (uint8_t)v;
            if (v == J_GOOD || v == J_LATE) {
                if (g->st == G_OPEN)
                    d2_pass(g);
                d2_jk = v == J_GOOD ? 1U : 2U;
            } else if (v == J_MISS) {
                if (g->st == G_OPEN)
                    g->st = G_MISS;
                d2_jk = 3;
                d2_m[D.call ^ 1U].hurt = 1;
                d2_m[D.call ^ 1U].f_hurt = sc_fr;
            }
            if (v == J_GOOD || v == J_LATE || v == J_MISS) {
                d2_jf = sc_fr;
                d2_jw = (d2_w + (v == J_MISS ? PLAYX - 4 : PLAYX + 40)) & ~3UL;
                d2_jy = (int16_t)(d2_m[D.call ^ 1U].y >> 4);
            }
        }
        if (g->st != G_NONE)
            last = g;
    }
    if (D.run)
        d2_write(d2_w + RECX, last);
    for (unsigned i = 0; i < 16; i++) {         /* 抜けた門：白く光ってから、返した席の色に */
        struct d2gate *g = &d2_g[i];
        if (g->st != G_FLASH)
            continue;
        unsigned c = 8U + 4U * (g->side ^ 1U);
        if (!g->f0) {
            g->f0 = (uint16_t)(sc_fr | 1U);
            d2_paint(g->wx, GW, c, 5);
            for (unsigned j = 0; j < 5U; j++) {
                unsigned q = g->ov + j;
                if (q >= OVW)
                    q -= OVW;
                d2_oc[q] = (uint8_t)(c + 1U);
                d2_ovcol(q);
            }
            d2_ovmark(g->ov, g->ov + 4U < OVW ? g->ov + 4U : 0U);
        } else if ((uint16_t)(sc_fr - g->f0) >= 6U) {
            d2_paint(g->wx, GW, c + 2U, c + 1U);
            g->st = G_DONE;
        }
    }
}

HOT static void d2_people(void)
{
    unsigned c = D.call, r = c ^ 1U;
    int u = D.run && D.ans ? (int)D.p - 2 * BARQ + SLOTQ : 0;       /* 最後の半拍で、前と後ろが入れ替わる */
    int dx = 0;
    if (u > 0)
        dx = u >= SLOTQ ? 160 : 80 - (int)(muls16(80, isin((uint8_t)(64U + divu16((unsigned)u, SLOTQ / 128)))) >> 15);
    d2_x[c] = (int16_t)(RECX - dx);
    d2_x[r] = (int16_t)(PLAYX + dx);
    if (D.run) {
        unsigned nb = D.ans && D.p >= 2 * BARQ - 2 * SLOTQ, from = 0;    /* 次の掛け合いの頭を呼ぶ人は、もう後ろにいる */
        if (nb) {
            unsigned t = game_call_at(v_bar + 1, 0);
            if (t)
                d2_m[r].ty = (int16_t)(GATEY(t) * 16);
        } else if (!D.ans) {
            int32_t p = D.p + SLOTQ + SLOTQ / 4;        /* 呼ぶ人：型の表の次の音へ先回り */
            from = divu16((uint32_t)p, SLOTQ);
            unsigned t = from < SLOTS ? game_call_at(v_bar, from) : 0U;
            if (t)
                d2_m[c].ty = (int16_t)(GATEY(t) * 16);
        }
        for (unsigned i = 0; i < 16 && !nb; i++) {      /* 返す人：次に着く門へ */
            const struct d2gate *g = &d2_g[i];
            int32_t d = (int32_t)(g->wx - d2_w) - PLAYX;
            if (g->st == G_OPEN && g->side == c && d >= -3 && d < 27) {
                d2_m[r].ty = (int16_t)(GATEY(g->type) * 16);
                break;
            }
        }
    }
    for (unsigned k = 0; k < 2; k++) {
        struct d2man *m = &d2_m[k];
        int y0 = m->y;
        for (unsigned i = 0; i < sc_dt; i++)
            m->y = (int16_t)(m->y + ((m->ty - m->y) >> 2));
        m->vy = (int16_t)(m->y - y0);
        if (m->fire && (uint16_t)(sc_fr - m->f_fire) >= 14U)
            m->fire = 0;
        if (m->hurt && (uint16_t)(sc_fr - m->f_hurt) >= 26U)
            m->hurt = 0;
    }
    static uint8_t tick, who;
    tick = (uint8_t)(tick + sc_dt);
    for (unsigned i = 0; i < NBUB; i++) {
        struct d2bub *b = &d2_b[i];
        if (!b->on) {
            if (tick >= 9U && !d2_m[who].hurt) {        /* 背の噴射から泡 */
                tick = 0;
                b->on = 1;
                b->age = 0;
                b->wx = (d2_w + (unsigned)(d2_x[who] - (d2_x[who] < 152 ? 38 : 26))) & ~3UL;
                b->y = (int16_t)(d2_m[who].y + 96 + (int)(rnd16() & 63U));
                who ^= 1U;
            }
            continue;
        }
        b->age = (uint8_t)(b->age + sc_dt);
        b->y = (int16_t)(b->y - (int)sc_dt * (3 + (b->age >> 3)));
        if (b->age > 44U || (int32_t)(b->wx - d2_w) < -4)
            b->on = 0;
    }
}

static void d2_early(void)
{
    d2_pn = 0;
    d2_scroll();
    d2_ring(0, BOT, 0);
}

HOT static void d2_begin(void)
{
    g_page(BG);
    sc_cy0 = BOT;
    sc_cy1 = 192;
    d2_events();
    if (D.run)
        d2_number();
    d2_people();
    unsigned x = d2_ovx((D.ex & 1U) * 320U + d2_px), c0 = d2_oxl;
    for (unsigned i = 0; i < 6U && d2_oxl != x; i++) {  /* 画面から出た列は暗く */
        d2_oc[d2_oxl] = 3;
        d2_ovcol(d2_oxl);
        d2_oxl = (uint8_t)(d2_oxl + 1U >= OVW ? 0U : d2_oxl + 1U);
    }
    if (c0 != x)
        d2_ovmark(c0, x);
    d2_oxl = (uint8_t)x;
    static uint16_t heal;
    if ((uint16_t)(sc_fr - heal) >= 480U) {             /* 帯を描き直す（崩れから戻す。約 8 秒ごと） */
        heal = sc_fr;
        d2_ovr = 0;
        d2_hud.ok = 0;
    }
    if (d2_ovr < OVW) {
        d2_ovcol(d2_ovr);
        d2_ovmark(d2_ovr, d2_ovr);
        d2_ovr++;
    }
    d2_strip();
    if (d2_jk && (uint16_t)(sc_fr - d2_jf) >= 26U)
        d2_jk = 0;
    if (d2_hon && (uint16_t)(sc_fr - d2_hf) >= 34U)
        d2_hon = 0;
    d2_f = (uint8_t)(d2_w & 3U);
    sc_fine[sc_pi] = d2_f;
    g_page(sc_pg);
    sc_cy0 = TOP;
    sc_cy1 = BOT;
}

/* ---------------------------------------------------------------- 頁に描く */

/* 世界の位置 → 頁の横の位置（細かい送りの前） */
static int d2_sx(uint32_t wx)
{
    return (int)(int32_t)(wx - d2_w) + d2_f;
}

static void d2_heads(unsigned i)
{
    unsigned k = i ? D.call : D.call ^ 1U;
    int x = (i ? RECX : PLAYX) + d2_f;
    g_color(8U + 4U * k);
    g_line(x, TOP, x, BOT - 1);
    sc_cy0 = 0;
    sc_at(sc_pg, k ? D2_HEAD1 : D2_HEAD0, x, TOP - 6);
    sc_cy0 = TOP;
}

HOT static void d2_man(unsigned k)
{
    static const uint8_t id[2][2][3] = {{{D2_MAN00Y, D2_MAN00U, D2_MAN00N}, {D2_MAN01Y, D2_MAN01U, D2_MAN01N}},
                                        {{D2_MAN10Y, D2_MAN10U, D2_MAN10N}, {D2_MAN11Y, D2_MAN11U, D2_MAN11N}}};
    const struct d2man *m = &d2_m[k];
    int x = d2_x[k] + d2_f, y = m->y >> 4;
    unsigned big = d2_x[k] < 152;
    if (m->hurt) {
        unsigned t = (uint16_t)(sc_fr - m->f_hurt);
        sc_at(sc_pg, (k ? D2_HURT10 : D2_HURT00) + ((t >> 2) & 3U), x, y + (int)(t < 13U ? t : 26U - t));
        return;
    }
    y += isin((uint8_t)(sc_fr * 2U + 90U * k)) >> 14;
    int lim = (int)sc_dt * 18;
    unsigned pose = m->vy < -lim ? 1U : m->vy > lim ? 2U : 0U;
    int tx = x - (big ? 21 : 15), ty = y + (big ? 5 : 3) - (pose == 1U ? -6 : pose == 2U ? 5 : 0);
    int n = big ? 20 : 13;                              /* 背の噴射 */
    if (sc_fr & 2U)
        n += n >> 2;
    g_color(7);
    uint16_t *p = g_room(30);
    uint16_t X = (uint16_t)tx, Y = (uint16_t)-ty, n2 = (uint16_t)(n >> 1), n3 = (uint16_t)(n - (n >> 2));
#define D2_FL(l, dy) (*p++ = ACRTC_AMOVE, *p++ = (uint16_t)(X - (l)), *p++ = (uint16_t)(Y + (dy)), \
                      *p++ = ACRTC_ALINE | G_AM, *p++ = X, *p++ = (uint16_t)(Y + (dy)))
    D2_FL((uint16_t)n, 0);
    D2_FL(n3, 1);
    D2_FL(n3, -1);
    D2_FL(n2, 2);
    D2_FL(n2, -2);
    g_end(p);
    g_color(5);
    p = g_room(6);
    D2_FL(n2, 0);
    g_end(p);
    sc_at(sc_pg, id[k][big][pose], x, y);
}

/* 返した所から広がる音の輪 */
static void d2_sonar(void)
{
    if (!d2_hon)
        return;
    int t = (int)(uint16_t)(sc_fr - d2_hf);
    int x = PLAYX + d2_f - (t >> 1);
    for (int i = 0; i < 3; i++) {
        int u = t - 5 * i;
        if (u < 0 || u >= 24)
            continue;
        int r = 5 + ((u * 13) >> 3);
        g_color(u < 5 ? 5U : d2_hc);
        sc_ring(x, d2_hy, 3, 10, (r * 35) >> 6, r);
    }
}

/* 右の端：1 行下の語 0 の、隠れている画素に、続きの列を書く */
static void d2_edge(void)
{
    if (!d2_f)
        return;
    uint16_t *p = g_room(2);
    p[0] = ACRTC_WPR | ACRTC_P_MASK;
    p[1] = (uint16_t)((1U << (4U * d2_f)) - 1U);
    g_end(p + 2);
    unsigned src = d2_col((unsigned)(d2_w >> 2) + 64U, 64);
    p = g_room(11);
    unsigned dst = sc_pg + MW;
    p[0] = ACRTC_WPR | ACRTC_P_RWPH;
    p[1] = (uint16_t)(0x4000U | dst >> 12);
    p[2] = ACRTC_WPR | ACRTC_P_RWPL;
    p[3] = (uint16_t)(dst << 4);
    p[4] = ACRTC_SCPY | 0x0100U | ACRTC_OPM_REP;
    p[5] = (uint16_t)(src >> 12);
    p[6] = (uint16_t)(src << 4);
    p[7] = 0;
    p[8] = (uint16_t)-(BOT - 2);
    p[9] = ACRTC_WPR | ACRTC_P_MASK;
    p[10] = 0xFFFF;
    g_end(p + 11);
}

/* 下の帯：いま見えている所の枠 */
static void d2_frame(void)
{
    int x = 4 + d2_oxl, e = x + 69;
    g_color(5);
    g_line(x, 165, x, 189);
    int b = e > 179 ? 179 : e;
    g_line(x, 165, b, 165);
    g_line(x, 189, b, 189);
    sc_dirty(x, 165, x, 189);
    sc_dirty(x, 165, b, 165);
    sc_dirty(x, 189, b, 189);
    if (e > 179) {
        e -= 176;
        g_line(4, 165, e, 165);
        g_line(4, 189, e, 189);
        sc_dirty(4, 165, e, 165);
        sc_dirty(4, 189, e, 189);
    }
    g_line(e, 165, e, 189);
    sc_dirty(e, 165, e, 189);
}

HOT static int d2_unit(void)
{
    switch (sc_u) {
    case 0:
        d2_patches();
        for (unsigned k = 0; k < 2; k++)                /* 外した人の行は横にずれて乱れる */
            if (d2_m[k].hurt && (uint16_t)(sc_fr - d2_m[k].f_hurt) < 16U)
                for (unsigned i = 0; i < 3; i++) {
                    unsigned r = rnd16();
                    d2_ring((unsigned)(d2_m[k].y >> 4) - 18U + (r & 31U), 3U + ((r >> 5) & 3U), 60U + ((r >> 8) & 7U));
                }
        sc_u++;
        break;
    case 1: {
        unsigned r = D.call ^ 1U;
        if (!d2_m[r].hurt)
            sc_at(sc_pg, D2_BEAM, d2_x[r] + 16 + d2_f, d2_m[r].y >> 4);
        sc_at(sc_pg, D2_CHL, 3 + d2_f, TOP + 3);
        sc_at(sc_pg, D2_CHR, 3 + d2_f, BOT - 11);
        sc_u++;
        break;
    }
    case 2:
        for (const struct d2gate *g = d2_g; g < d2_g + 16; g++)
            if (g->st == G_OPEN || g->st == G_MISS) {
                int x = d2_sx(g->wx);
                if (x > 0)
                    sc_at(sc_pg, (g->side ? D2_PEARL10 : D2_PEARL00) + ((sc_fr >> 3) & 1U), x, GATEY(g->type));
            }
        sc_u++;
        break;
    case 3:
        d2_heads(0);
        d2_heads(1);
        sc_u++;
        break;
    case 4:                             /* 前の人、後ろの人 */
        d2_man(sc_i ? D.call ^ 1U : D.call);
        if (++sc_i >= 2U)
            sc_i = 0, sc_u++;
        break;
    case 5:
        for (unsigned i = 0; i < NBUB; i++) {
            const struct d2bub *b = &d2_b[i];
            if (b->on)
                sc_at(sc_pg, D2_BUB0 + (b->age < 12U ? 0U : b->age < 28U ? 1U : 2U), d2_sx(b->wx), b->y >> 4);
        }
        sc_u++;
        break;
    case 6:
        for (unsigned i = 0; i < 2; i++) {
            unsigned t = (uint16_t)(sc_fr - d2_st[i].f);
            if (t > 0x8000U)
                t = 0;
            if (d2_st[i].on && t < 9U)
                sc_at(sc_pg, D2_STAR0 + (t < 3U ? 0U : t < 6U ? 1U : 2U), d2_sx(d2_st[i].wx), d2_st[i].y);
            else
                d2_st[i].on = 0;
        }
        d2_sonar();
        sc_u++;
        break;
    case 7:
        if (d2_jk) {
            int t = (int)(uint16_t)(sc_fr - d2_jf);
            sc_at(sc_pg, d2_jk == 1U ? D2_GOOD : d2_jk == 2U ? D2_LATE : D2_MISS, d2_sx(d2_jw), d2_jy - 16 - (t >> 1));
        }
        d2_edge();                      /* 頁の語 0 に描いた物の後で */
        sc_u++;
        break;
    case 8:
        d2_frame();
        sc_u++;
        break;
    default:
        return 0;
    }
    return 1;
}

static void d2_table(uint16_t *top)
{
    for (unsigned i = 0; i < 16; i++)
        top[i] = d2_tab.top[i];
    sc_seat_top(top);
    for (unsigned k = 0; k < 2; k++)
        if (d2_m[k].hurt && (uint16_t)((uint16_t)bios_frame - d2_m[k].f_hurt) < 12U && (bios_frame & 2U))
            top[9 + 4 * k] = (uint16_t)(rnd16() & 0xFFFU);
    uint16_t *d = sc_tab(&d2_tab);
    if (!d)
        return;
    uint8_t *tag = sc_tag;
    unsigned ph = ((unsigned)bios_frame >> 3) & (D2_NPH - 1U), lv = sc_bt >> 1;
    if (lv > 3U)
        lv = 3;
    if (tag[0] != ph) {                 /* 水の揺らぎ */
        const uint16_t *ip = d2_tab_water, *pc = d2_watert[ph];
        tag[0] = (uint8_t)ph;
        for (unsigned i = 0; i < D2_NROW; i++)
            d[ip[i]] = pc[i];
    }
    if (tag[1] != lv) {                 /* 拍で光る歯 */
        const uint16_t *ip = d2_tab_tip, *pc = d2_tipt[lv];
        tag[1] = (uint8_t)lv;
        for (unsigned i = 0; i < D2_NROW; i++)
            d[ip[i]] = pc[i];
    }
}

const struct scene sc_dive = {d2_load, d2_spr, D2_NLOAD, 0, 192, d2_fresh, d2_early, d2_begin, d2_unit, d2_table, d2_note, d2_inval};
