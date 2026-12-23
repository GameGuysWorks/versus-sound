/* sc_clash.c：4 章の場面「対決 × 音の計り」（README.md §06「場面」、DR-029）。共通の仕組みは scene.h。
 *
 * 街の見える広間で 2 人が向かい合う。呼ぶ席が打つと、音の種類の形（八面・箱・三角・六角）の弾が山なりに飛び、1 小節で
 * 相手に届く。返す席が同じ拍で打てば光の盾で受け、外すと当たって飛ばされる。画面の物はどれも音の計り：上の帯の体力は
 * 17 段の音量計（黄色がいまの音の大きさ）、奥の街並みは 32 本の帯の柱、床の輪の中は 2 つの席の音のリサージュ、下は
 * この掛け合いの 8 ステップ。
 *
 * 描き方：街の柱・上の帯・下の升は地の写しに描き、替わった所だけ頁に写す（柱は高さが替わった行だけを、VRAM に置いた街の
 * 模様から写す）。人物・弾・盾は頁に置く。盾・波紋・火花は ROM にある線の命令の列（scene_clash.py）。床の映り込みは地の
 * 絵に焼いてあり、足もとより下の行の色の表で席の色にする。 */
#include "scene.h"

#define HUDH   20
#define CITYTOP (C4_HZ - C4_CITYH - 3)  /* 街の行の頭（山の印を含む） */
#define SEGN   17U
#define SEGX(k, i) ((k) ? 146 + 5 * (int)(i) : 22 + 5 * (int)(i))
#define CELLX(s) (32 + 24 * (int)(s))
#define CELLY  (C4_STRIPY + 2)
#define ARRIVE 240                      /* 弾が届く（道の表の数） */
#define PATHN  268
#define HPMAX  (16U * SEGN)
#define LN     20U                      /* リサージュの点 */

enum { S_NONE, S_FLY, S_HIT, S_GONE };
struct c4shot {
    uint8_t st, type;
};
struct c4man {
    uint16_t f_fire, f_hurt, f_hit;
    uint8_t fire, hurt, hit, pad;
};
static union {
    struct c4shot s[SLOTS];
    uint32_t l[SLOTS / 2U];
} c4_su;
#define c4_s c4_su.s
static struct c4man c4_m[2];            /* 左、右 */
static uint16_t c4_ex;
static union {
    uint8_t v[SLOTS];
    uint32_t l[SLOTS / 4U];
} c4_vdu;
#define c4_vd c4_vdu.v
union c4sig {                           /* 下の升の様子：替わったかをまとめて比べる */
    uint8_t b[4];
    uint32_t l[SLOTS / 2U + SLOTS / 4U + 1U];
};
static uint16_t c4_hp[4];               /* 席ごとの体力（1/16 段） */
static uint8_t c4_jk, c4_js;            /* 判定の字：1 GUARD、2 LATE、3 MISS。どちらの側 */
static uint16_t c4_jf;
static uint8_t c4_gon, c4_glate, c4_gs; /* 受けた光、遅れて、どちらの側 */
static uint16_t c4_gf;
static uint8_t c4_rot, c4_rt;
static uint8_t c4_lv[2];                /* 音の大きさ（0〜255） */
static struct {
    uint8_t h, p, ph, pad;              /* 描いてある柱の高さ（0xFF は描き直す）、山の印、山の止まり */
} c4_c[32];
static uint8_t c4_b[18];                /* 帯の高さ（見える音の行。[16] はいつも 0） */
static uint8_t c4_half, c4_gen, c4_own; /* 次に進める半分、聞いた便りの番号、自分の音の高さ */
static uint16_t c4_seen[2];
static int16_t c4_r0, c4_r1;            /* 地の写しが ROM の絵に戻った行（c4_r1 は含まない） */
static struct {
    uint8_t txt, step;
    uint8_t seat[2], face[2];
    uint8_t seg[2][SEGN + 1U];
    uint16_t lev[2];                    /* 体力と音の大きさ */
    union c4sig sig;
    uint8_t cell[SLOTS];
    int16_t bar;
} c4_h;                                 /* 地の写しに描いてある上の帯と下の升 */

static void c4_fresh(void)
{
    for (unsigned s = 0; s < SLOTS; s++)
        c4_s[s].st = c4_vd[s] = 0;
    for (unsigned k = 0; k < 2; k++) {
        c4_m[k].fire = c4_m[k].hurt = c4_m[k].hit = 0;
        c4_lv[k] = 0;
    }
    for (unsigned k = 0; k < 4; k++)
        c4_hp[k] = 12U * 16U;
    c4_ex = 0xFFFF;
    c4_jk = c4_gon = 0;
}

static void c4_inval(unsigned y0, unsigned y1)
{
    if (y1 == 0) {                      /* 字だけ */
        c4_h.txt = 1;
        return;
    }
    if (y0 < C4_HZ && y1 > CITYTOP)
        for (unsigned i = 0; i < 32; i++)
            c4_c[i].h = 0xFF;
    if ((int)y0 < c4_r0)
        c4_r0 = (int16_t)y0;
    if ((int)y1 > c4_r1)
        c4_r1 = (int16_t)y1;
}

/* ---------------------------------------------------------------- 打 */

static void c4_guard(unsigned s, unsigned k, unsigned late)
{
    c4_s[s].st = S_HIT;
    c4_gon = 1;
    c4_glate = (uint8_t)late;
    c4_gs = (uint8_t)k;
    c4_gf = (uint16_t)bios_frame;
    c4_m[k].hit = 1;
    c4_m[k].f_hit = c4_gf;
}

static void c4_note(unsigned seat, unsigned type, unsigned sour)
{
    if (type < 1 || type > 4)
        return;
    unsigned k = sc_side(seat), slot = (v_clk * 683U) >> 13, sub = v_clk - slot * 12U, ans = (unsigned)v_bar & 1U;
    if (!ans) {
        c4_m[k].fire = 1;
        c4_m[k].hurt = 0;               /* 飛ばされていても、起きて撃つ */
        c4_m[k].f_fire = (uint16_t)bios_frame;
    } else if (!sour && c4_s[slot & 7U].st == S_FLY && c4_s[slot & 7U].type == type) {
        c4_guard(slot & 7U, k, sub >= 2U);
    }
}

/* ---------------------------------------------------------------- 上の帯と下の升（地の写し） */

#define HIT(a, b) (c4_r1 > (int)(a) && c4_r0 <= (int)(b))

static void c4_hud(void)
{
    unsigned all = HIT(3, 16);
    for (unsigned k = 0; k < 2; k++) {
        const struct c4man *m = &c4_m[k];
        unsigned f = sc_face(m->hurt, m->fire, m->f_fire, c4_jk && c4_jk < 3U && c4_js == k);
        if (all || c4_h.face[k] != f) {
            c4_h.face[k] = (uint8_t)f;
            g_fill(BG + MW * 3U + (k ? 59U : 1U), 4, 14, 0);
            sc_put_bg((k ? C4_FACE1OK : C4_FACE0OK) + f, k ? 236 : 4, 3);
            sc_dirty2(k ? 236 : 4, 3, k ? 251 : 19, 16);
        }
        unsigned hp = (c4_hp[D.seat[k] & 3U] + 8U) >> 4, lv = c4_lv[k] >> 4;
        if (!all && c4_h.lev[k] == (hp << 8 | lv))
            continue;
        c4_h.lev[k] = (uint16_t)(hp << 8 | lv);
        for (unsigned i = 0; i < SEGN; i++) {       /* 真ん中の札の側から数える */
            unsigned c = lv && i == lv ? 7U : i < hp ? 9U + 4U * k : 2U;
            if (!all && c4_h.seg[k][i] == c)
                continue;
            c4_h.seg[k][i] = (uint8_t)c;
            int x = SEGX(k, k ? i : SEGN - 1U - i);
            g_color(c);
            g_rect(x, 5, x + 3, 12);
            sc_dirty2(x, 5, x + 3, 12);
        }
    }
    int bar = D.run ? v_bar + 1 : 0;
    if (all || c4_h.txt || c4_h.bar != bar) {
        char d[4];
        c4_h.bar = (int16_t)bar;
        sc_num3(d, (unsigned)bar);
        g_color(6);
        g_rect(116, 5, 139, 12);
        unsigned i = bar >= 100 ? 0U : bar >= 10 ? 1U : 2U;
        sc_str(116 + 4 * (int)i, 5, d + i, 7, 6);
        sc_dirty2(116, 5, 139, 12);
    }
}

static void c4_stepbox(unsigned s, unsigned c)
{
    if (s >= SLOTS)
        return;
    int x = CELLX(s);
    g_color(c);
    g_box(x, CELLY, x + 18, CELLY + 10);
    sc_dirty2(x, CELLY, x + 18, CELLY + 10);
}

static void c4_strip(void)
{
    unsigned all = HIT(CELLY, CELLY + 10), cs = D.call, rs = cs ^ 1U;
    for (unsigned k = 0; k < 2; k++)
        if (all || c4_h.txt || c4_h.seat[k] != D.seat[k]) {
            char u[3] = {'U', (char)('1' + D.seat[k]), 0};
            c4_h.seat[k] = D.seat[k];
            sc_str(k ? 232 : 8, CELLY + 1, u, 9U + 4U * k, 0);
        }
    if (all || c4_h.step != D.step) {   /* いまのステップの枠 */
        if (c4_h.step != D.step)
            c4_stepbox(c4_h.step, 2);
        c4_h.step = D.step;
        c4_stepbox(D.step, 3);
    }
    union c4sig g;
    g.b[0] = D.ans;
    g.b[1] = D.call;
    g.b[2] = g.b[3] = 0;
    for (unsigned i = 0; i < SLOTS / 2U; i++)
        g.l[1U + i] = c4_su.l[i];
    for (unsigned i = 0; i < SLOTS / 4U; i++)
        g.l[1U + SLOTS / 2U + i] = c4_vdu.l[i];
    unsigned same = !all;
    for (unsigned i = 0; i < sizeof g.l / 4U; i++)
        if (g.l[i] != c4_h.sig.l[i]) {
            c4_h.sig.l[i] = g.l[i];
            same = 0;
        }
    if (same)
        return;
    for (unsigned s = 0; s < SLOTS; s++) {
        const struct c4shot *c = &c4_s[s];
        unsigned key = 0;
        if (c->st != S_NONE) {
            unsigned v = c4_vd[s], q;   /* 塗り（左・右・遅れ）、待っている輪郭（左・右） */
            if (v == J_MISS)
                key = C4_ICONX;
            else {
                q = v == J_LATE ? 2U : c->st == S_HIT || v == J_GOOD ? rs : D.ans ? 3U + cs : cs;
                key = C4_ICON00 + 5U * (c->type - 1U) + q;
            }
        }
        if (c4_h.cell[s] == key && !(all && key))
            continue;
        c4_h.cell[s] = (uint8_t)key;
        int x = CELLX(s) + 4;
        if (key)
            sc_put_bg(key, x, CELLY + 1);
        else {
            g_fill(BG + MW * (unsigned)(CELLY + 1) + ((unsigned)x >> 2), 3, 9, 0);
            sc_dirty2(x, CELLY + 1, x + 11, CELLY + 9);
        }
    }
}

/* ---------------------------------------------------------------- 街：32 本の帯の柱（地の写し） */

/* 帯 half, half＋2, … の今の高さ（自分の音と聞いた音の高い方）。戻りは自分の音の高さ */
static unsigned c4_bands(unsigned half)
{
    uint8_t gt[16], gk[16];
    unsigned own = snd_bands(c4_b, half);
    if (snd_ghost(gt, gk, half))
        for (unsigned i = half; i < 16; i += 2)
            if (gt[i] > c4_b[i])
                c4_b[i] = gt[i];
    return own;
}

/* 柱 n から m−1 まで：高さと山の印を進め、替わった行だけを列に直に書く。帯 b の柱は 2b と、隣の帯との間の 2b＋1 */
static void c4_cols(unsigned n, unsigned m, unsigned e)
{
    uint8_t th[18];
    unsigned img = c4_spr[C4_CITY].img, x0 = n, top = 0;
    int last = -1;
    for (unsigned i = n >> 1; i <= m >> 1; i++)
        th[i] = c4_hmap[c4_b[i] > 27U ? 27U : c4_b[i]];
    g_color(4);
    uint16_t *p = g_room(31U * (m - n));
#define C_AT(a)  (*p++ = ACRTC_WPR | ACRTC_P_RWPH, *p++ = (uint16_t)(0x4000U | (a) >> 12), *p++ = ACRTC_WPR | ACRTC_P_RWPL, *p++ = (uint16_t)((a) << 4))
#define C_CLR(a, r) (C_AT(a), *p++ = ACRTC_CLR, *p++ = 0, *p++ = 1, *p++ = (uint16_t)(1U - (r)))
    for (; n < m; n++) {
        unsigned h = th[n >> 1], h0 = c4_c[n].h, k0 = c4_c[n].p, k = k0;
        if (n & 1U)
            h = (h + th[(n >> 1) + 1U]) >> 1;
        if (h < c4_town[n])
            h = c4_town[n];
        unsigned at = BG + MW * C4_HZ + 2U * n;     /* 柱の足もとの下の行 */
        if (h0 == 0xFFU) {
            unsigned a = BG + MW * (unsigned)CITYTOP + 2U * n;
            C_CLR(a, (unsigned)(C4_HZ - CITYTOP));
            h0 = k0 = k = 0;
        }
        if (h >= k) {
            k = h;
            c4_c[n].ph = 14;
        } else if (c4_c[n].ph) {
            c4_c[n].ph = (uint8_t)(c4_c[n].ph > e ? c4_c[n].ph - e : 0U);
        } else {
            k = k > h + 2U ? k - 2U : h;
        }
        if (h == h0 && k == k0)
            continue;
        if (k != k0 && k0) {            /* 前の山の印 */
            unsigned a = at - MW * (k0 + 3U);
            C_CLR(a, 1U);
        }
        if (h < h0) {
            unsigned a = at - MW * h0;
            C_CLR(a, h0 - h);
        } else if (h > h0) {            /* 伸びた行を街の模様から */
            unsigned a = at - MW * h, s = img + MW * (C4_CITYH - h) + 2U * (n & 7U);
            C_AT(a);
            *p++ = ACRTC_CPY | 0x0100U;
            *p++ = (uint16_t)(s >> 12);
            *p++ = (uint16_t)(s << 4);
            *p++ = 1;
            *p++ = (uint16_t)(1U - (h - h0));
        }
        if (k != k0) {
            uint16_t x = (uint16_t)(8U * n + 1U), y = (uint16_t)((int)k + 3 - C4_HZ);
            *p++ = ACRTC_AMOVE;
            *p++ = x;
            *p++ = y;
            *p++ = ACRTC_AFRCT | G_AM;
            *p++ = (uint16_t)(x + 4U);
            *p++ = y;
        }
        c4_c[n].h = (uint8_t)h;
        c4_c[n].p = (uint8_t)k;
        if (last < 0)
            x0 = n;
        last = (int)n;
        if (k0 > k)
            k = k0;
        if (k > top)
            top = k;
    }
    g_end(p);
    if (last >= 0)
        sc_dirty2(8 * (int)x0, C4_HZ - 3 - (int)top, 8 * last + 7, C4_HZ - 1);
}

/* ふだんは 1 枚に帯の半分を読み、街の左か右の半分を進める。音が立ち上がったときは全部（柱が櫛の歯に伸びないように） */
static void c4_city(void)
{
    unsigned half = c4_half, own = c4_bands(half), e = (uint16_t)(sc_fr - c4_seen[half]);
    c4_half ^= 1U;
    c4_seen[half] = sc_fr;
    e = e == 0 ? 1U : e > 8U ? 8U : e;
    if (own > c4_own + 2U || v_snd_gen != c4_gen || c4_c[0].h == 0xFFU) {
        c4_gen = v_snd_gen;
        c4_bands(half ^ 1U);
        c4_cols(0, 16, e);
        c4_cols(16, 32, e);
    } else {
        c4_cols(16U * half, 16U * half + 16U, e);
    }
    c4_own = (uint8_t)own;
}

/* ---------------------------------------------------------------- 1 枚の頭 */

static void c4_events(void)
{
    if (D.ex != c4_ex) {
        c4_ex = D.ex;
        for (unsigned s = 0; s < SLOTS; s++)
            c4_s[s].st = c4_vd[s] = 0;
    }
    if (!D.run)
        return;
    unsigned r = D.call ^ 1U;
    uint16_t *hp = &c4_hp[D.seat[r] & 3U];
    for (unsigned s = 0; s < SLOTS; s++) {
        struct c4shot *c = &c4_s[s];
        unsigned t = sc_gv.a[s];
        if (c->st == S_NONE && t >= 1U && t <= 4U && D.p >= (int32_t)(s * SLOTQ)) {
            c->st = S_FLY;
            c->type = (uint8_t)t;
        }
        unsigned v = sc_gv.verdict[s];
        if (v == c4_vd[s] || !D.ans)
            continue;
        c4_vd[s] = (uint8_t)v;
        if (v == J_GOOD || v == J_LATE) {
            if (c->st == S_FLY)
                c4_guard(s, r, v == J_LATE);
            c4_jk = v == J_GOOD ? 1U : 2U;
            *hp = (uint16_t)(*hp + (v == J_GOOD ? 16U : 5U));
            if (*hp > HPMAX)
                *hp = HPMAX;
        } else if (v == J_MISS) {
            c->st = S_GONE;
            c4_jk = 3;
            c4_m[r].hurt = 1;
            c4_m[r].f_hurt = sc_fr;
            *hp = (uint16_t)(*hp > 43U + 16U ? *hp - 43U : 16U);    /* 1 段は残す */
        } else {
            continue;
        }
        c4_js = (uint8_t)r;
        c4_jf = sc_fr;
    }
}

static void c4_begin(void)
{
    static const uint8_t shake[6] = {3, 0, 3, 0, 2, 1};
    g_page(BG);
    sc_cy0 = 0;
    sc_cy1 = 192;
    c4_events();
    for (unsigned k = 0; k < 2; k++) {
        struct c4man *m = &c4_m[k];
        if (m->fire && (uint16_t)(sc_fr - m->f_fire) >= 12U)
            m->fire = 0;
        if (m->hit && (uint16_t)(sc_fr - m->f_hit) >= 6U)
            m->hit = 0;
        if (m->hurt && (uint16_t)(sc_fr - m->f_hurt) >= 28U)
            m->hurt = 0;
        c4_lv[k] = sc_follow(c4_lv[k], sc_level(D.seat[k]));
    }
    c4_rt = (uint8_t)(c4_rt + sc_dt);
    if (c4_rt >= 4U) {
        c4_rt = 0;
        c4_rot = (uint8_t)(c4_rot >= 2U ? 0U : c4_rot + 1U);
    }
    if (c4_jk && (uint16_t)(sc_fr - c4_jf) >= 26U)
        c4_jk = 0;
    if (c4_gon && (uint16_t)(sc_fr - c4_gf) >= 2U * C4_NFX)
        c4_gon = 0;
    c4_hud();
    c4_strip();
    c4_city();
    c4_h.txt = 0;
    c4_r0 = 999;
    c4_r1 = 0;
    unsigned t = (uint16_t)(sc_fr - c4_jf);
    sc_fine[sc_pi] = c4_jk == 3U && t < 12U ? shake[t >> 1] : 0U;       /* 当たった：画面が揺れる */
    g_page(sc_pg);
    sc_cy0 = HUDH;
    sc_cy1 = C4_STRIPY;
}

/* ---------------------------------------------------------------- 頁に描く */

/* 床の輪の中：横が自分の音、縦が聞いた音。片方だけなら、4 分の 1 ずらした同じ音。線は 1 枚おきに組み、間の 1 枚は
 * 同じ列をもう 1 度流す（組むのは掛け算が多い） */
static void c4_scope(void)
{
    static uint16_t w[3U + 2U * LN];
    static uint8_t odd;
    odd ^= 1U;
    if (odd && !w[0])
        return;
    if (!odd) {
        w[0] = 0;
        int8_t a[LN], b[LN];
        unsigned la = scope_level(0), lb = scope_level(1);      /* 小さくなった音も見えるように、振れを持ち上げる */
        int fa = la < 12U || scope_sample(0, a, LN, la < 64U ? 110U : divu16(7000, (uint16_t)la));
        int fb = lb < 12U || scope_sample(1, b, LN, lb < 64U ? 110U : divu16(7000, (uint16_t)lb));
        if (fa && fb)
            return;
        const int8_t *x = fa ? b : a, *y = fb ? a : b;
        unsigned o = fa || fb ? LN / 4U : 0U;
        uint16_t *p = w;
        *p++ = ACRTC_AMOVE;
        for (unsigned i = 0; i < LN; i++) {
            unsigned j = i + o >= LN ? i + o - LN : i + o;
            *p++ = (uint16_t)(C4_SCX + x[i]);
            *p++ = (uint16_t)-(C4_SCY + (y[j] >> 2));
            if (i == 0) {
                *p++ = ACRTC_APLL | G_AM;
                *p++ = LN - 1U;
            }
        }
    }
    g_color(3);
    uint16_t *q = g_room(3U + 2U * LN);
    for (unsigned i = 0; i < 3U + 2U * LN; i++)
        q[i] = w[i];
    g_end(q + 3U + 2U * LN);
    sc_dirty(C4_SCX - 31, C4_SCY - 8, C4_SCX + 31, C4_SCY + 8);
}

static void c4_manf(unsigned k)
{
    const struct c4man *m = &c4_m[k];
    int back = 0, y = C4_FOOT;
    unsigned pose = 0;
    if (m->hurt) {                      /* 飛ばされて、戻る */
        int t = (int)(uint16_t)(sc_fr - m->f_hurt);
        pose = 2;
        back = t < 6 ? 3 * t : t < 18 ? 18 : 18 - 2 * (t - 18);
        if (back < 0)
            back = 0;
        if (t < 14)
            y -= (t * (14 - t)) >> 3;
    } else if (m->fire) {
        unsigned t = (uint16_t)(sc_fr - m->f_fire);
        pose = t < 8U;
        back = t < 4U ? 4 : 0;
        if (t < 9U)                     /* 残像 */
            sc_put(k ? C4_ECHO1 : C4_ECHO0, k ? 256 - C4_MANX + 12 : C4_MANX - 12, y);
    } else if (m->hit) {
        back = 4;
    }
    sc_put((k ? C4_MAN10 : C4_MAN00) + pose, k ? 256 - C4_MANX + back : C4_MANX - back, y);
}

static void c4_shotf(unsigned s)
{
    static const uint8_t m3[10] = {0, 1, 2, 0, 1, 2, 0, 1, 2, 0};
    struct c4shot *c = &c4_s[s];
    if (c->st != S_FLY)
        return;
    int32_t u = D.p - (int32_t)(s * SLOTQ);
    if (u < 0)
        u = 0;
    int q = (int)((u * 5) >> 9);        /* 1 小節が 240 */
    if (q >= PATHN) {
        c->st = S_GONE;
        return;
    }
    unsigned g = D.call;
    /* 絵は音の種類ごとに 3 つの向き。1 つの向きに、ずらした絵が 2 つ続く */
    unsigned id = (g ? C4_SHOT100 : C4_SHOT000) + 2U * (3U * (c->type - 1U) + m3[s + c4_rot]);
    const uint8_t *e = c4_path[q];
    int x0 = 999, x1 = -1, y0 = 999, y1 = -1;
    if (q >= 40) {                      /* 通った跡の点 2 つ */
        g_color(9U + 4U * g);
        uint16_t *p = g_room(12);
        const uint8_t *w = e - 2 * 40;
        for (unsigned i = 0; i < 2; i++, w += 2 * 14) {
            int x = g ? 255 - w[0] : w[0], y = w[1];
            *p++ = ACRTC_AMOVE;
            *p++ = (uint16_t)x;
            *p++ = (uint16_t)-y;
            *p++ = ACRTC_AFRCT | G_AM;
            *p++ = (uint16_t)(x + 1);
            *p++ = (uint16_t)-(y + 1);
            if (x < x0)
                x0 = x;
            if (x + 1 > x1)
                x1 = x + 1;
            if (y < y0)
                y0 = y;
            if (y + 1 > y1)
                y1 = y + 1;
        }
        g_end(p);
    }
    if (sc_at(sc_pg, id, g ? 255 - e[0] : e[0], e[1]))
        sc_dirty(sc_ex0 < x0 ? sc_ex0 : x0, sc_ey0 < y0 ? sc_ey0 : y0, sc_ex1 > x1 ? sc_ex1 : x1, sc_ey1 > y1 ? sc_ey1 : y1);
}

/* 撃った星、受けた盾・波紋・火花、当たった星 */
static void c4_effects(void)
{
    const struct c4man *m = &c4_m[D.call];
    unsigned t = (uint16_t)(sc_fr - m->f_fire);
    if (m->fire && t < 9U)
        sc_put(t < 3U ? C4_STAR0 : t < 6U ? C4_STAR1 : C4_STAR2, D.call ? 253 - C4_SHOTX : C4_SHOTX + 2, C4_SHOTY);
    if (c4_gon) {
        t = (uint16_t)(sc_fr - c4_gf);
        if (t > 0x8000U)
            t = 0;
        unsigned st = t >> 1;
        if (st < C4_NFX) {
            unsigned e = (c4_gs ? 0U : C4_NFX) + st;    /* 表の前半は右の人が受ける絵 */
            for (unsigned k = 0; k < 3; k++) {
                unsigned a = c4_fxat[3U * e + k], n = c4_fxat[3U * e + k + 1U] - a;
                if (!n)
                    continue;
                g_color(k == 0 ? (c4_glate ? 7U : 11U) : st < 3U ? 5U : 7U);
                uint16_t *p = g_room(n);
                const uint16_t *w = c4_fx + a;
                for (unsigned i = n; i; i--)
                    *p++ = *w++;
                g_end(p);
            }
            const uint8_t *b = c4_fxb[e];
            sc_dirty(b[0], b[1], b[2], b[3]);
            sc_dirty(b[4], b[5], b[6], b[7]);
        }
    }
    for (unsigned k = 0; k < 2; k++) {
        t = (uint16_t)(sc_fr - c4_m[k].f_hurt);
        if (c4_m[k].hurt && t < 9U)
            sc_put(t < 3U ? C4_STAR0 : t < 6U ? C4_STAR1 : C4_STAR2, k ? 256 - C4_MANX - 12 : C4_MANX + 12, C4_GY - 4);
    }
    if (c4_jk) {
        int x = c4_js ? 256 - C4_MANX : C4_MANX;
        t = (uint16_t)(sc_fr - c4_jf);
        sc_put(c4_jk == 1U ? C4_GOOD : c4_jk == 2U ? C4_LATE : C4_MISS, x, 58 - (int)(t >> 1));
    }
}

static int c4_unit(void)
{
    switch (sc_u) {
    case 0:
        c4_scope();
        sc_u++;
        break;
    case 1:
        c4_manf(sc_i);
        if (++sc_i >= 2U)
            sc_i = 0, sc_u++;
        break;
    case 2:
        for (unsigned n = 0; n < 4; n++)
            c4_shotf(sc_i++);
        if (sc_i >= SLOTS)
            sc_i = 0, sc_u++;
        break;
    case 3:
        c4_effects();
        sc_u++;
        break;
    default:
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------- 色の表 */

static void c4_table(uint16_t *top)
{
    unsigned fr = (uint16_t)bios_frame, t;
    for (unsigned i = 0; i < 16; i++)
        top[i] = c4_tab.top[i];
    sc_seat_top(top);
    for (unsigned k = 0; k < 2; k++) {
        t = (uint16_t)(fr - c4_m[k].f_hurt);
        if (c4_m[k].hurt && t < 14U && (fr & 2U))       /* 当たった人の色が乱れる */
            top[9U + 4U * k] = t < 6U ? 0xFFFU : (uint16_t)(rnd16() & 0xFFFU);
    }
    uint16_t *d = sc_tab(&c4_tab);
    if (!d)
        return;
    uint8_t *tag = sc_tag;
    unsigned sk = 0, fl = 0, lit = sc_bt > 5U;
    t = (uint16_t)(fr - c4_gf);
    if (c4_gon && t < 16U) {            /* 受けた：空が光り、床の輪が灯る */
        sk = t < 4U ? 3U : t < 9U ? 2U : 1U;
        if (c4_glate)
            sk--;
        lit = 1;
    }
    t = (uint16_t)(fr - c4_jf);
    if (c4_jk == 3U && t < 20U)         /* 外した：床が赤く */
        fl = t < 5U ? 3U : t < 12U ? 2U : 1U;
    if (tag[0] != sk) {
        const uint16_t *c = c4_skyt[sk];
        tag[0] = (uint8_t)sk;
        for (unsigned i = 0; i < C4_NSKY; i++)
            d[c4_tab_sky[i]] = c[i];
    }
    if (tag[1] != fl) {
        const uint16_t *c = c4_flrt[fl];
        tag[1] = (uint8_t)fl;
        for (unsigned i = 0; i < C4_NFLR; i++)
            d[c4_tab_floor[i]] = c[i];
    }
    unsigned seats = (D.seat[0] & 3U) | (D.seat[1] & 3U) << 2 | lit << 4;
    if (tag[2] != seats) {
        const uint16_t *c = c4_ringt[lit];
        tag[2] = (uint8_t)seats;
        for (unsigned i = 0; i < C4_NFLR; i++)
            d[c4_tab_ring[i]] = c[i];
        for (unsigned k = 0; k < 2; k++) {
            const uint16_t *q = sc_seat[D.seat[k] & 3U];
            for (unsigned i = 0; i < 4; i += 2) {
                d[c4_tab_mirror[4U * k + i]] = q[2];    /* 映り込み：地の番号 0・2 は席の陰、1・3 は輪の色のまま */
                d[c4_tab_mirror[4U * k + i + 1U]] = c[C4_NFLR - 3U];
            }
            d[c4_tab_icon[2U * k]] = q[1];
            d[c4_tab_icon[2U * k + 1U]] = q[2];
        }
    }
    unsigned bt = sc_bt > 3U;
    if (tag[3] != bt) {                 /* いまのステップの枠が拍で光る */
        tag[3] = (uint8_t)bt;
        d[c4_tab_edge[0]] = bt ? 0xFFDU : 0xA9BU;
    }
}

const struct scene sc_clash = {c4_load, c4_spr, C4_NLOAD, CITYTOP, C4_HZ, c4_fresh, sc_restore, c4_begin, c4_unit, c4_table, c4_note, c4_inval};
