/* sc_tape.c：7 章の場面「成績の画面 × 録音の機械」（README.md §06「場面」、DR-029）。共通の仕組みは scene.h。
 *
 * テープの録音機。左の輪から右の輪へテープが走り、大きく見えるテープの面が掛け合いの場になる。呼ぶ席の音は録音の頭
 * （REC）で 4 本の筋に録られ、1 小節で再生の頭（PLAY）に届き、返す席がそこで打つ。合うと白、遅れると黄になり、外すと音が
 * 抜けた穴になって、テープの回りがよろける。2 人はテープの上を歩いていて、打つ所に合わせて跳んで着地する。掛け合いの
 * 終わりの半拍で、返した人が呼んだ人を跳び越えて入れ替わる。演奏が止まると、輪が遅くなって止まり、2 人がこちらを向く。
 *
 * 画面の数はどれも本物：輪の巻きの太さと残りの時間は、この場面に入ってから走ったテープ（長さは F7_BARS 小節）と曲の
 * 速さから、成績はこの場面で数えた 2 つの席の判定、つまみは席の音の大きさ（CC 25〜28）とうまさ（CC 110〜113）、
 * 計りはいまの音の大きさ。
 *
 * 描き方：輪は 1 枚ごとに、地の写しの巻き（f7_rows が 68000 の表から行ごとに塗る）を写し、回る つばの絵を OR で足す。
 * つばの絵は 60 度ぶんの 9 つだけで、残りは上下を逆に写す（scene_tape.py）。この場面は番号 5 が黄、7 が白。 */
#include "scene.h"

#define PXQ      214U                   /* クロック×256 → 画素（1 小節で 80 画素）：掛けて 16 bit 落とす */
#define SEENQ    49900U                 /* 録音の頭から右の端まで（クロック×256） */
#define BEATQ    6144U
#define HOPQ     2560                   /* 跳んでいる長さ */
#define NSEG     10U                    /* 計りの段 */
#define YELLOW   5U
#define WHITE    7U

enum { N_NONE, N_REC, N_GOOD, N_LATE, N_MISS };
enum { P_STEP = 0, P_AIR = 1, P_HURT = 4, P_FRONT = 5 };

struct f7set {                          /* 掛け合い 1 つの、テープの上の音 */
    uint32_t base;                      /* 頭のテープの位置 */
    uint8_t side, pad;                  /* 呼んだ側 */
    uint8_t type[SLOTS], st[SLOTS];
};
static struct f7set f7_n[2];
static uint32_t f7_t, f7_used;          /* 録音の頭にあるテープの位置、走った長さ（クロック×256） */
static uint16_t f7_ang[2];              /* 輪の角度（65536 で 120 度） */
static uint16_t f7_ex, f7_v;            /* 掛け合いの番号、1 フレームに走る長さ */
static uint8_t f7_c, f7_on;             /* いまの組、走っている */
static uint8_t f7_r[2], f7_dr[2];       /* 巻きの半径と、地の写しに塗り直している行（64 は済み） */
static uint8_t f7_vd[SLOTS];
static uint16_t f7_ct[4][4];            /* 席ごとの数：呼んだ、合った、遅れた、外した */
static struct {
    uint16_t f_fire, f_hurt;
    uint8_t fire, hurt, lv, pad;
} f7_m[2];
static uint8_t f7_hop;                  /* 跳んでいる高さ（呼ぶ人か返す人） */
static uint8_t f7_jk;                   /* 判定の字：1 GOOD、2 LATE、3 MISS */
static uint16_t f7_jf;
static uint8_t f7_hon, f7_ht;           /* 合った星 */
static uint8_t f7_lon, f7_lt;           /* 録った光と、その筋 */
static uint16_t f7_hf, f7_lf;
static int16_t f7_r0, f7_r1;            /* 地の写しが ROM の絵に戻った行（f7_r1 は含まない） */
static struct {
    uint8_t seat[2], face[2], lamp[2], vol[2], skill[2], seg[2];
    uint8_t clk[4], txt;
    uint16_t sec;
    uint8_t num[4][2][3];
} f7_h;                                 /* 地の写しに描いてある物 */

static void f7_clear(struct f7set *s)
{
    for (unsigned i = 0; i < SLOTS; i++)
        s->st[i] = N_NONE;
}

static void f7_fresh(void)
{
    f7_clear(&f7_n[0]);
    f7_clear(&f7_n[1]);
    f7_t = 4U * BARQ;
    f7_used = 0;
    f7_on = f7_c = 0;
    f7_v = 0;
    f7_ang[0] = 0;
    f7_ang[1] = 0x5000U;
    f7_r[0] = f7_pack[64];
    f7_r[1] = f7_pack[0];
    f7_dr[0] = f7_dr[1] = 64;
    for (unsigned s = 0; s < 4; s++)
        for (unsigned i = 0; i < 4; i++)
            f7_ct[s][i] = 0;
    for (unsigned s = 0; s < SLOTS; s++)
        f7_vd[s] = 0;
    for (unsigned k = 0; k < 2; k++)
        f7_m[k].fire = f7_m[k].hurt = f7_m[k].lv = 0;
    f7_jk = f7_hon = f7_lon = f7_hop = 0;
    f7_h.sec = 0xFFFF;
}

static void f7_inval(unsigned y0, unsigned y1)
{
    if (y1 == 0) {                      /* 字だけ */
        f7_h.txt = 1;
        return;
    }
    if ((int)y0 < f7_r0)
        f7_r0 = (int16_t)y0;
    if ((int)y1 > f7_r1)
        f7_r1 = (int16_t)y1;
}

static void f7_note(unsigned seat, unsigned type, unsigned sour)
{
    unsigned k = sc_side(seat), slot = ((v_clk * 683U) >> 13) & 7U;
    f7_m[k].fire = 1;
    f7_m[k].f_fire = (uint16_t)bios_frame;
    struct f7set *n = &f7_n[f7_c];
    if (((unsigned)v_bar & 1U) && !sour && n->st[slot] == N_REC && n->type[slot] == type) {
        f7_hon = 1;                     /* 判定を待たずに、打った所で光らせる */
        f7_hf = (uint16_t)bios_frame;
        f7_ht = (uint8_t)(type - 1U);
    }
}

/* ---------------------------------------------------------------- テープと輪 */

static void f7_advance(void)
{
    uint32_t t0 = f7_t;
    if (D.run) {
        if (!f7_on || D.ex != f7_ex) {
            struct f7set *s = &f7_n[f7_c];
            if (f7_on && D.ex == (uint16_t)(f7_ex + 1U)) {
                uint32_t b = s->base + 2U * BARQ;
                f7_c ^= 1U;
                s = &f7_n[f7_c];
                s->base = b;
            } else {                    /* 始めと、曲の位置が飛んだとき：録った音を消す */
                f7_clear(&f7_n[f7_c ^ 1U]);
                s->base = f7_t - (uint32_t)D.p;
            }
            f7_clear(s);
            s->side = D.call;
            f7_ex = D.ex;
            f7_on = 1;
            for (unsigned i = 0; i < SLOTS; i++)
                f7_vd[i] = 0;
        }
        f7_t = f7_n[f7_c].base + (uint32_t)D.p;
        f7_v = sc_bpm ? (uint16_t)((sc_bpm * 437U) >> 8) : 200U;    /* 1 フレーム：BPM × 24 × 256 ÷ 3600 */
    } else {                            /* 止まった：輪が遅くなって止まる */
        f7_on = 0;
        for (unsigned i = sc_dt; i && f7_v; i--) {
            f7_v = (uint16_t)(f7_v > 2U ? f7_v - 2U : 0U);
            f7_t += f7_v;
        }
    }
    uint32_t d = f7_t - t0;
    if (d > 8192U)
        d = 0;
    f7_used += d;
    /* 巻きの半径：残りは 64 分の何か */
    uint32_t q = f7_used >> 8;
    unsigned left = q < F7_BARS * CLK_BAR ? divu16((F7_BARS * CLK_BAR - q) * 64U, F7_BARS * CLK_BAR) : 0U;
    for (unsigned k = 0; k < 2; k++) {
        unsigned r = f7_pack[k ? 64U - left : left];
        if (r != f7_r[k]) {
            f7_r[k] = (uint8_t)r;
            f7_dr[k] = 0;
        }
        f7_ang[k] = (uint16_t)(f7_ang[k] - divu16(mulu16((uint16_t)d, 102), (uint16_t)r));
    }
}

/* 輪 k の巻きの行 i から n 行を地の写しに塗る：窓の奥、巻き、艶、軸 */
static void f7_rows(unsigned k, unsigned i, unsigned n)
{
    int cx = k ? F7_CX1 : F7_CX0, y = F7_CY - 32 + (int)i;
    const uint8_t *hw = f7_hw[f7_r[k] - F7_R0];
    for (; n; n--, i++, y++) {
        unsigned m = i < 32U ? i : 63U - i;
        int w = f7_hole[m], a = f7_glint[m][0], b = f7_glint[m][1];
        g_color(0);
        g_rect(cx - w, y, cx + w - 1, y);
        w = hw[m];
        if (w) {
            g_color(1);
            g_rect(cx - w, y, cx + w - 1, y);
        }
        if (b > w)
            b = w;
        if (a < b) {
            g_color(2);
            if (i < 32U)
                g_rect(cx + a, y, cx + b - 1, y);
            else
                g_rect(cx - b, y, cx - 1 - a, y);
        }
        w = f7_hub[m];
        if (w) {
            g_color(k ? 12U : 8U);
            g_rect(cx - w, y, cx + w - 1, y);
        }
    }
}

/* 頁に輪を置く：地の写しの巻きを写し、つばを OR で足す */
static void f7_reels(void)
{
    int wow = 0;                        /* 外した：回りがよろける */
    unsigned r = D.call ^ 1U, t = (uint16_t)(sc_fr - f7_m[r].f_hurt);
    if (f7_m[r].hurt && t < 26U)
        wow = muls16((int16_t)(isin((uint8_t)(t * 20U)) >> 8), (int16_t)((26U - t) * 4U));
    for (unsigned k = 0; k < 2; k++) {
        unsigned at = (F7_CY - 32U) * MW + ((k ? F7_CX1 : F7_CX0) - 32U) / 4U;
        unsigned j = (uint16_t)(f7_ang[k] + (uint16_t)wow) >> 12, up = j > 8U;
        g_copy_rect(sc_pg + at, BG + at, 16, 64);
        uint16_t a = (uint16_t)(f7_spr[F7_REEL0 + (up ? 16U - j : j)].img + (up ? 63U * MW : 0U));
        at += sc_pg;
        uint16_t *p = g_room(9);
        p[0] = ACRTC_WPR | ACRTC_P_RWPH;
        p[1] = (uint16_t)(0x4000U | at >> 12);
        p[2] = ACRTC_WPR | ACRTC_P_RWPL;
        p[3] = (uint16_t)(at << 4);
        p[4] = ACRTC_SCPY | 0x0100U | ACRTC_OPM_OR;
        p[5] = (uint16_t)(a >> 12);
        p[6] = (uint16_t)(a << 4);
        p[7] = 15;
        p[8] = up ? 63U : (uint16_t)-63;        /* 上下を逆に読む */
        g_end(p + 9);
    }
}

static void f7_early(void)
{
    f7_advance();
    g_page(BG);
    int a = f7_r0 - (F7_CY - 32), b = f7_r1 - (F7_CY - 32);     /* 地の写しが戻った行の巻き */
    if (a < 0)
        a = 0;
    if (b > 64)
        b = 64;
    for (unsigned k = 0; k < 2; k++) {
        if (b - a > 8)
            f7_dr[k] = 0;
        else if (a < b)
            f7_rows(k, (unsigned)a, (unsigned)(b - a));
        if (f7_dr[k] < 64U) {
            f7_rows(k, f7_dr[k], 4);
            f7_dr[k] = (uint8_t)(f7_dr[k] + 4U);
        }
    }
    sc_restore();
    f7_reels();
}

/* ---------------------------------------------------------------- 地の写し：残りの時間、成績、つまみと計り */

#define HIT(a, b) (f7_r1 > (int)(a) && f7_r0 <= (int)(b))

static void f7_clock(void)
{
    static const uint8_t at[4] = {104, 116, 132, 144};
    unsigned all = HIT(F7_WINY, F7_WINY + 12), bpm = sc_bpm ? sc_bpm : 120U;
    uint32_t q = f7_used >> 8, left = q < F7_BARS * CLK_BAR ? F7_BARS * CLK_BAR - q : 0U;
    unsigned s = divu16(left * 5U + 2U * bpm - 1U, (uint16_t)(2U * bpm));
    if (s > f7_h.sec && s < f7_h.sec + 3U)      /* 速さの測りの揺れで戻さない */
        s = f7_h.sec;
    if (!all && s == f7_h.sec)
        return;
    f7_h.sec = (uint16_t)s;
    unsigned m = divu16(s, 60), e = s - m * 60U, t = divu16(e, 10);
    uint8_t d[4] = {(uint8_t)divu16(m, 10), 0, (uint8_t)t, (uint8_t)(e - t * 10U)};
    d[1] = (uint8_t)(m - d[0] * 10U);
    for (unsigned i = 0; i < 4; i++)
        if (all || f7_h.clk[i] != d[i]) {
            f7_h.clk[i] = d[i];
            sc_put_bg(F7_CLK0 + d[i], at[i], F7_WINY);
        }
}

static void f7_score(void)
{
    for (unsigned i = 0; i < 4; i++) {
        int x = 12 + 128 * (int)(i & 1U), y = F7_SCORE + 1 + 10 * (int)(i >> 1);
        unsigned all = HIT(y, y + 7);
        for (unsigned k = 0; k < 2; k++) {
            char d[4];
            uint8_t *o = f7_h.num[i][k];
            sc_num3(d, f7_ct[D.seat[k] & 3U][i]);
            for (unsigned j = 0; j < 3; j++) {
                uint8_t v = (uint8_t)(d[j] - '0');
                if (all || o[j] != v) {
                    o[j] = v;
                    sc_put_bg((k ? F7_NUM10 : F7_NUM00) + v, x + (k ? 72 : 0) + 8 * (int)j, y);
                }
            }
        }
    }
}

static void f7_knob(unsigned k, int x, unsigned v)
{
    sc_put_bg(F7_TRACK, x, F7_FADY);
    sc_put_bg(F7_KNOB0 + k, x, F7_FADY + F7_FADH - 7 - (int)((v * (F7_FADH - 6U)) >> 7));
}

static void f7_mixer(void)
{
    unsigned all = HIT(F7_MIX, 191);
    for (unsigned k = 0; k < 2; k++) {
        int x = 128 * (int)k;
        unsigned seat = D.seat[k] & 3U;
        if (all || f7_h.txt || f7_h.seat[k] != seat) {
            f7_h.seat[k] = (uint8_t)seat;
            char u[3] = {'U', (char)('1' + seat), 0};
            sc_str(x + 8, F7_MIX + 24, u, 9U + 4U * k, 0);
        }
        unsigned f = sc_face(f7_m[k].hurt, f7_m[k].fire, f7_m[k].f_fire, (f7_jk == 1U || f7_jk == 2U) && k != D.call);
        if (all || f7_h.face[k] != f) {
            f7_h.face[k] = (uint8_t)f;
            sc_put_bg((k ? F7_FACE1OK : F7_FACE0OK) + f, x + 8, F7_MIX + 5);
        }
        if (all || f7_h.vol[k] != v_vol[seat]) {
            f7_h.vol[k] = v_vol[seat];
            f7_knob(k, x + 36, v_vol[seat]);
        }
        if (all || f7_h.skill[k] != v_skill[seat]) {
            f7_h.skill[k] = v_skill[seat];
            f7_knob(k, x + 84, v_skill[seat] & 127U);
        }
        unsigned l = f7_m[k].lv = sc_follow(f7_m[k].lv, sc_level(seat));
        unsigned n = (l * 11U + 80U) >> 8;
        if (n > NSEG)
            n = NSEG;
        if (all || f7_h.seg[k] != n) {
            f7_h.seg[k] = (uint8_t)n;
            g_copy_rect(BG + (F7_FADY + 1U) * MW + ((unsigned)x + 64U) / 4U, f7_spr[F7_MTR].img + 3U * n * MW, 2, 30);
            sc_dirty2(x + 64, F7_FADY + 1, x + 71, F7_FADY + 30);
        }
    }
}

/* ---------------------------------------------------------------- 1 枚の頭 */

static void f7_events(void)
{
    if (!D.run)
        return;
    struct f7set *n = &f7_n[f7_c];
    unsigned r = D.call ^ 1U, cs = D.seat[D.call] & 3U, rs = D.seat[r] & 3U;
    for (unsigned s = 0; s < SLOTS; s++) {
        unsigned t = sc_gv.a[s];
        if (n->st[s] == N_NONE && t >= 1U && t <= 4U && D.p >= (int32_t)(SLOTQ * s)) {
            n->st[s] = N_REC;
            n->type[s] = (uint8_t)t;
            f7_ct[cs][0]++;
            if (!D.ans) {
                f7_lon = 1;
                f7_lt = (uint8_t)(t - 1U);
                f7_lf = sc_fr;
            }
        }
        unsigned v = sc_gv.verdict[s];
        if (v == f7_vd[s] || !D.ans)
            continue;
        f7_vd[s] = (uint8_t)v;
        if (v != J_GOOD && v != J_LATE && v != J_MISS)
            continue;
        f7_ct[rs][v == J_GOOD ? 1 : v == J_LATE ? 2 : 3]++;
        f7_jk = v == J_GOOD ? 1U : v == J_LATE ? 2U : 3U;
        f7_jf = sc_fr;
        if (n->st[s] == N_REC)
            n->st[s] = v == J_GOOD ? N_GOOD : v == J_LATE ? N_LATE : N_MISS;
        if (v == J_MISS) {
            f7_m[r].hurt = 1;
            f7_m[r].f_hurt = sc_fr;
        } else if (!f7_hon) {
            f7_hon = 1;
            f7_hf = sc_fr;
            f7_ht = (uint8_t)((n->type[s] - 1U) & 3U);
        }
    }
}

/* 次に打つ所で着地するように跳ぶ高さ。呼ぶ人は型の表、返す人はテープの上の音を見る */
static void f7_hops(void)
{
    f7_hop = 0;
    if (!D.run)
        return;
    int p = D.ans ? (int)D.p - BARQ : (int)D.p;
    unsigned s = p < 0 ? 0U : divu16((unsigned)p, SLOTQ) + 1U;
    if (s >= SLOTS)
        return;
    int left = (int)s * SLOTQ - p;
    if (left >= HOPQ || left <= 0 || !(D.ans ? f7_n[f7_c].st[s] == N_REC : game_call_at(v_bar, s) != 0U))
        return;
    unsigned q = (unsigned)left >> 5;
    f7_hop = (uint8_t)(mulu16((uint16_t)(q * (80U - q)), 123) >> 14);
}

static void f7_begin(void)
{
    g_page(BG);
    sc_cy0 = 0;
    sc_cy1 = 192;
    f7_events();
    f7_hops();
    for (unsigned k = 0; k < 2; k++) {
        if (f7_m[k].fire && (uint16_t)(sc_fr - f7_m[k].f_fire) >= 12U)
            f7_m[k].fire = 0;
        if (f7_m[k].hurt && (uint16_t)(sc_fr - f7_m[k].f_hurt) >= 26U)
            f7_m[k].hurt = 0;
    }
    f7_clock();
    f7_score();
    f7_mixer();
    for (unsigned k = 0; k < 2; k++) {          /* 録音と再生の灯 */
        unsigned on = D.run && D.ans == k;
        if (HIT(F7_TAPEB, F7_SCORE) || f7_h.lamp[k] != on) {
            f7_h.lamp[k] = (uint8_t)on;
            sc_put_bg(F7_LAMP0 + on, k ? F7_PLAYX + 20 : F7_RECX - 24, F7_TAPEB + 3);
        }
    }
    f7_h.txt = 0;
    f7_r0 = 999;
    f7_r1 = 0;
    if (f7_jk && (uint16_t)(sc_fr - f7_jf) >= 26U)
        f7_jk = 0;
    if (f7_hon && (uint16_t)(sc_fr - f7_hf) >= 18U && (uint16_t)(sc_fr - f7_hf) < 0x8000U)
        f7_hon = 0;
    if (f7_lon && (uint16_t)(sc_fr - f7_lf) >= 6U)
        f7_lon = 0;
    g_page(sc_pg);
    sc_cy1 = F7_SCORE;
}

/* ---------------------------------------------------------------- 頁に描く */

static uint16_t *f7_box(uint16_t *p, unsigned c, int x0, int y0, int x1, int y1)
{
    *p++ = ACRTC_WPR | ACRTC_P_CL0;
    *p++ = (uint16_t)(c * 0x1111U);
    *p++ = ACRTC_AMOVE;
    *p++ = (uint16_t)x0;
    *p++ = (uint16_t)-y0;
    *p++ = ACRTC_AFRCT | G_AM;
    *p++ = (uint16_t)x1;
    *p++ = (uint16_t)-y1;
    return p;
}

/* テープの面：拍の線、録った音、頭の線 */
static void f7_strip(void)
{
    g_color(2);
    const struct f7set *c = &f7_n[f7_c];
    uint16_t in = (uint16_t)(f7_t - c->base);
    unsigned b = divu16(in, BEATQ), off = mulu16((uint16_t)(in - b * BEATQ), PXQ) >> 16;
    uint16_t *p = g_room(8U * 12U);
    int x = F7_RECX + (int)off + 7 * 20;
    for (unsigned n = b + 1U; x >= 8; x -= 20, n++)             /* 右ほど前の拍 */
        if (x < 248)
            p = f7_box(p, (n & 3U) == 0U ? 4U : 2U, x, F7_TAPEY, x, F7_TAPEB - 1);
    g_end(p);
    for (unsigned k = 0; k < 2; k++) {
        const struct f7set *s = &f7_n[k];
        unsigned l = s->side ? 12U : 8U;
        p = g_room(24U * SLOTS);
        for (unsigned i = 0; i < SLOTS; i++) {
            uint32_t age = f7_t - s->base - mulu16((uint16_t)i, SLOTQ);
            if (s->st[i] == N_NONE || age > SEENQ)
                continue;
            int x1 = F7_RECX + (int)(mulu16((uint16_t)age, PXQ) >> 16), x0 = x1 - 8, y = F7_TAPEY + F7_TRK * (int)(s->type[i] - 1U);
            if (x0 < F7_RECX)
                x0 = F7_RECX;
            if (x0 > 247)
                continue;
            int xe = x1 > 247 ? 247 : x1, xm = x1 - 4 < x0 ? x0 : x1 - 4;
            unsigned a, h;
            switch (s->st[i]) {
            case N_REC: a = l + 1U, h = l; break;
            case N_GOOD: a = h = WHITE; break;
            case N_LATE: a = h = YELLOW; break;
            default: a = h = 6; break;
            }
            p = f7_box(p, a, x0, y + 1, xe, y + 3);
            if (xm <= 247)
                p = f7_box(p, a, xm, y, xe, y + 4);
            if (h != a && x1 < 248)
                p = f7_box(p, h, x1 - 1, y, x1, y + 4);
        }
        g_end(p);
    }
    p = g_room(16);
    p = f7_box(p, WHITE, F7_RECX, F7_TAPEY - 2, F7_RECX, F7_TAPEB);
    p = f7_box(p, WHITE, F7_PLAYX, F7_TAPEY - 2, F7_PLAYX, F7_TAPEB);
    p[0] = ACRTC_WPR | ACRTC_P_CL0;     /* g_color の覚えと合わせる */
    p[1] = 0x2222U;
    g_end(p + 2);
    sc_dirty(8, F7_TAPEY - 2, 247, F7_TAPEB);
}

/* 2 人：テープの上を歩く。u は入れ替わりの道（0〜32） */
static void f7_people(void)
{
    int u = D.run && D.ans ? (int)D.p - 2 * BARQ + SLOTQ : 0;
    unsigned e = 0, jump = 0;
    if (u > 0) {
        unsigned q = u >= SLOTQ ? 128U : divu16((unsigned)u, SLOTQ / 128);      /* 0〜128 */
        e = 40U - (unsigned)((int)muls16(40, isin((uint8_t)(64U + q))) >> 15);  /* 0〜80 */
        jump = (unsigned)muls16(26, isin((uint8_t)q)) >> 15;
        if (q >= 128U)
            jump = 0;
    }
    for (unsigned j = 0; j < 2; j++) {
        unsigned k = j ? D.call ^ 1U : D.call;          /* 0 呼ぶ人、1 返す人（手前） */
        int x = j ? F7_PLAYX - (int)e : F7_RECX + (int)e, h = 0;
        unsigned pose;
        if (!D.run) {
            pose = f7_v ? P_STEP : P_FRONT;
        } else if (f7_m[k].hurt) {      /* よろけて、テープに少し流される */
            unsigned t = (uint16_t)(sc_fr - f7_m[k].f_hurt);
            pose = P_HURT;
            x += (int)muls16(14, isin((uint8_t)(t * 5U))) >> 15;
        } else {
            pose = D.step & 3U;
            if (j == D.ans && f7_hop) {
                h = f7_hop;
                pose = P_AIR;
            } else if (f7_m[k].fire && (uint16_t)(sc_fr - f7_m[k].f_fire) < 6U) {
                pose = P_STEP;          /* 着地 */
            }
        }
        if (j && jump) {
            h = (int)jump;
            pose = P_AIR;
        }
        sc_put((k ? F7_MAN10 : F7_MAN00) + pose, x, F7_FLOOR - h);
    }
}

static void f7_effects(void)
{
    if (f7_lon)                         /* 録った光 */
        sc_put(F7_STAR2, F7_RECX, F7_TAPEY + 2 + F7_TRK * (int)f7_lt);
    if (f7_hon) {
        unsigned t = (uint16_t)(sc_fr - f7_hf);
        if (t > 0x8000U)
            t = 0;
        int y = F7_TAPEY + 2 + F7_TRK * (int)f7_ht;
        sc_acc_new();
        for (unsigned i = 0; i < 2; i++) {
            int v = (int)t - 4 * (int)i;
            if (v < 0 || v > 11)
                continue;
            int rx = 10 + 3 * v, ry = rx >> 1;
            if (y + ry >= F7_SCORE - 1)
                ry = F7_SCORE - 2 - y;
            g_color(i ? YELLOW : WHITE);
            sc_ring(F7_PLAYX, y, 4, 1, rx, ry);
        }
        if (t < 9U)
            sc_put_acc(t < 3U ? F7_STAR0 : t < 6U ? F7_STAR1 : F7_STAR2, F7_PLAYX, y);
        sc_acc_end();
    }
    if (f7_jk) {
        int t = (int)(uint16_t)(sc_fr - f7_jf);
        sc_put(f7_jk == 1U ? F7_GOOD : f7_jk == 2U ? F7_LATE : F7_MISS, F7_PLAYX + (f7_jk == 3U ? 12 : 4), 46 - (t >> 2));
    }
}

static int f7_unit(void)
{
    switch (sc_u++) {
    case 0:
        f7_strip();
        return 1;
    case 1:
        f7_people();
        return 1;
    case 2:
        f7_effects();
        return 1;
    default:
        return 0;
    }
}

/* ---------------------------------------------------------------- 色の表 */

static void f7_table(uint16_t *top)
{
    unsigned fr = (uint16_t)bios_frame, r = D.call ^ 1U;
    for (unsigned i = 0; i < 16; i++)
        top[i] = f7_tab.top[i];
    sc_seat_top(top);
    unsigned bad = f7_m[r].hurt && (uint16_t)(fr - f7_m[r].f_hurt) < 14U && (fr & 2U);
    if (bad)                            /* 外した人の色が乱れる */
        top[9U + 4U * r] = (uint16_t)(rnd16() & 0xFFFU);
    uint16_t *d = sc_tab(&f7_tab);
    if (!d || (!bad && sc_tag[0] == 0))
        return;
    sc_tag[0] = (uint8_t)bad;           /* テープの色も乱れる */
    for (unsigned i = 0; i < 3; i++) {
        unsigned at = f7_tab_tape[i];
        d[at] = bad ? (uint16_t)(rnd16() & 0xF77U) : f7_tab.w[at];
    }
}

const struct scene sc_tape = {f7_load, f7_spr, F7_NLOAD, 0, 0, f7_fresh, f7_early, f7_begin, f7_unit, f7_table, f7_note, f7_inval};
