/* sc_drive.c：3 章の場面「走る道 × 打ち込みの機械」（README.md §06「場面」、DR-029）。共通の仕組みは scene.h。
 *
 * 夜明けの道を 2 台が走る。前の機械（呼ぶ席）が 4 本の筋に結晶を落とし、道の流れに乗って 1 小節（奥行き 120）で手前の
 * 機械（返す席）に届く。筋は音の 4 つの段、下の計器盤は 4 段 × 8 ステップの打ち込みの機械で、落とした結晶がそのまま
 * 升に入り、返すと返した席の色に替わる。掛け合いの終わりの半拍で、前と後ろが入れ替わる。
 *
 * 描き方：道の所（行 18〜145）は 1 枚ごとに地の写しから全部写し（d3_early。写す間に 68000 が様子を進める）、その上に鉄塔と
 * 電線、樽、結晶、機械を遠い順に置く。流れる物の位置はどれも曲の位置だけで決まる表（scene_drive.py）で、縞は色の表の
 * 割込みの行、鉄塔と電線は ROM にある線の命令の列をそのまま流す。盤と上の帯は地の写しに描き、替わった所だけ頁に写す。
 * 機械の絵の色は番号 8〜10 が手前の席、12〜14 が奥の席。前と後ろが入れ替わる所で、色の表の側の席を入れ替える。 */
#include "scene.h"

#define TOP      18
#define DASH     146
#define NEARY    129                    /* 手前の機械の下の地面の行 */
#define CRYY     113                    /* 手前に届いた結晶の行 */
#define CELLX(s) (84 + 14 * (int)(s))
#define CELLY(r) (DASH + 6 + 9 * (int)(r))
#define ARRIVE   240                    /* 結晶が手前に届く（奥行き 0.5 の数） */
#define GONEQ    267

enum { C_NONE, C_FLY, C_HIT, C_GONE };
struct d3cry {
    uint8_t st, type;
};
struct d3man {
    int16_t x, tx, vx;                  /* 横の位置：手前にいるときの真ん中からの画素×16 */
    uint16_t f_fire, f_hurt;
    uint8_t fire, hurt;
};
static struct d3cry d3_c[SLOTS];
static struct d3man d3_m[2];            /* 左の席、右の席 */
static const int16_t d3_lane[4] = {-73 * 16, -24 * 16, 24 * 16, 73 * 16};
static uint16_t d3_s;                   /* 掛け合いの頭から進んだ道（奥行き 0.5 の数。1 小節 240） */
static uint16_t d3_ex;
static uint8_t d3_vd[SLOTS];
static uint8_t d3_i;                    /* 入れ替わりの道（0〜32） */
static uint8_t d3_rot, d3_rt;           /* 結晶の回り（0〜2） */
static uint8_t d3_jk;                   /* 判定の字：1 GOOD、2 LATE、3 MISS */
static uint16_t d3_jf;
static int16_t d3_jx;
static uint8_t d3_hon, d3_won, d3_lon;  /* 割った星と輪、道を走る波、落とした光 */
static uint16_t d3_hf, d3_wf, d3_lf;
static int16_t d3_hx;
static uint16_t d3_sc[4];               /* 席ごとの点（10 点が 1） */
static int16_t d3_r0, d3_r1;            /* 地の写しが ROM の絵に戻った行（d3_r1 は含まない） */
static struct {
    uint8_t seat0, seat1, txt, lead;
    uint8_t needle, bpm, names, nseat;
    uint8_t step, face, lv[2];
    uint8_t cell[SLOTS];                /* 升：段×16＋色 */
    uint8_t dig[2][4];
} d3_h;                                 /* 地の写しに描いてある上の帯と盤 */

static void d3_fresh(void)
{
    for (unsigned s = 0; s < SLOTS; s++)
        d3_c[s].st = d3_vd[s] = 0;
    for (unsigned k = 0; k < 2; k++) {
        d3_m[k].x = d3_m[k].tx = 0;
        d3_m[k].vx = 0;
        d3_m[k].fire = d3_m[k].hurt = 0;
    }
    for (unsigned k = 0; k < 4; k++)
        d3_sc[k] = 0;
    d3_ex = 0xFFFF;
    d3_s = 0;
    d3_i = d3_jk = d3_hon = d3_won = d3_lon = 0;
}

static void d3_inval(unsigned y0, unsigned y1)
{
    if (y1 == 0) {                      /* 字だけ */
        d3_h.txt = 1;
        return;
    }
    if ((int)y0 < d3_r0)
        d3_r0 = (int16_t)y0;
    if ((int)y1 > d3_r1)
        d3_r1 = (int16_t)y1;
}

/* ---------------------------------------------------------------- 打 */

/* 結晶を割った：星と輪、道の先へ走る波 */
static void d3_break(unsigned s)
{
    d3_c[s].st = C_HIT;
    d3_hon = d3_won = 1;
    d3_hf = d3_wf = (uint16_t)bios_frame;
    d3_hx = (int16_t)(128 + (d3_lane[(d3_c[s].type - 1U) & 3U] >> 4));
}

static void d3_note(unsigned seat, unsigned type, unsigned sour)
{
    if (type < 1 || type > 4)
        return;
    unsigned k = sc_side(seat), slot = (v_clk * 683U) >> 13;
    unsigned ans = (unsigned)v_bar & 1U;
    d3_m[k].fire = 1;
    d3_m[k].f_fire = (uint16_t)bios_frame;
    if (ans && !sour && d3_c[slot & 7U].st == C_FLY && d3_c[slot & 7U].type == type)
        d3_break(slot & 7U);
}

/* ---------------------------------------------------------------- 盤と上の帯（地の写し） */

#define HIT(a, b) (d3_r1 > (int)(a) && d3_r0 <= (int)(b))

static void d3_topbar(void)
{
    unsigned all = d3_h.txt || HIT(5, 12);
    for (unsigned k = 0; k < 2; k++) {
        uint8_t *sh = k ? &d3_h.seat1 : &d3_h.seat0;
        int x = k ? 148 : 4;
        if (all || *sh != D.seat[k]) {
            char u[3] = {'U', (char)('1' + D.seat[k]), 0};
            *sh = D.seat[k];
            sc_str(x, 5, u, 9U + 4U * k, 0);
            if (all)
                g_text(BG, x + 24 + 32, 5, "0");
        }
        unsigned v = d3_sc[D.seat[k] & 3U];
        for (int i = 3; i >= 0; i--) {
            unsigned q = divu16(v, 10), c = v - q * 10U;
            v = q;
            if (!all && d3_h.dig[k][i] == c)
                continue;
            char t[2] = {(char)('0' + c), 0};
            d3_h.dig[k][i] = (uint8_t)c;
            g_text(BG, x + 24 + 8 * i, 5, t);
            sc_dirty2(x + 24 + 8 * i, 5, x + 31 + 8 * i, 12);
        }
        if (all)
            sc_dirty2(x + 56, 5, x + 63, 12);
    }
    if (all || d3_h.lead != D.call) {
        d3_h.lead = D.call;
        g_fill(BG + MW * 5U + (D.call ? 19U : 55U), 8, 8, 0);
        sc_put_bg(D3_LEAD, D.call ? 220 : 76, 5);
        sc_dirty2(76, 5, 107, 12);
        sc_dirty2(220, 5, 251, 12);
    }
}

/* 速さの計り */
static void d3_dial(void)
{
    unsigned bpm = sc_bpm ? sc_bpm : game_ext_bpm();
    if (bpm > 250U)
        bpm = 250U;
    unsigned k = bpm < 62U ? 0U : ((bpm - 60U) * 59U) >> 8;     /* 60〜200 → 0〜31 */
    if (sc_bt > 4U)
        k++;
    if (d3_won)
        k++;
    if (k > 31U)
        k = 31;
    unsigned all = d3_h.txt || HIT(DASH + 5, DASH + 43);
    if (all || d3_h.needle != k) {
        const uint8_t *a = d3_needle[d3_h.needle & 31U], *b = d3_needle[k];
        g_color(0);
        g_line(30, DASH + 24, a[0], a[1]);
        g_color(5);
        g_line(30, DASH + 24, b[0], b[1]);
        g_color(3);
        g_rect(29, DASH + 23, 31, DASH + 25);
        d3_h.needle = (uint8_t)k;
        sc_dirty2(16, DASH + 10, 44, DASH + 34);
    }
    if (d3_h.txt || HIT(DASH + 30, DASH + 37) || d3_h.bpm != bpm) {
        char d[4];
        d3_h.bpm = (uint8_t)bpm;
        sc_num3(d, bpm);
        if (d[0] == '0')
            d[0] = ' ';
        sc_str(18, DASH + 30, d, 7, 0);
    }
}

static void d3_boxes(unsigned s, unsigned c)
{
    if (s >= SLOTS)
        return;
    int x = CELLX(s);
    g_color(c);
    for (unsigned r = 0; r < 4; r++)
        g_box(x - 1, CELLY(r) - 1, x + 11, CELLY(r) + 7);
    sc_dirty2(x - 1, CELLY(0) - 1, x + 11, CELLY(3) + 7);
}

static void d3_steps(void)
{
    unsigned all = HIT(CELLY(0) - 1, CELLY(3) + 7);
    if (d3_h.nseat != D.seat[D.call]) {
        d3_h.nseat = D.seat[D.call];
        d3_h.names = 0xF;
    }
    if (d3_h.txt)
        d3_h.names = 0xF;
    for (unsigned r = 0; r < 4; r++)
        if (HIT(CELLY(r) - 1, CELLY(r) + 6))
            d3_h.names |= (uint8_t)(1U << r);
    for (unsigned r = 0; r < 4; r++)    /* 段の名前：1 枚に 1 つずつ */
        if (d3_h.names >> r & 1U) {
            const char *w = scr_voice(D.seat[D.call], r + 1U);     /* 頭の 2 字（席 3 の声は 4 字まである） */
            char q[3] = {w[0] ? w[0] : ' ', w[0] && w[1] ? w[1] : ' ', 0};
            sc_str(64, CELLY(r) - 1, q, 13, 6);
            d3_h.names &= (uint8_t)~(1U << r);
            break;
        }
    for (unsigned s = 0; s < SLOTS; s++) {
        const struct d3cry *c = &d3_c[s];
        unsigned key = 0, t = c->type;
        if (c->st != C_NONE && c->st < 4U) {
            unsigned v = d3_vd[s];
            key = t << 4 | (v == J_MISS ? 5U : v == J_LATE ? 7U : c->st == C_HIT || v == J_GOOD ? 9U : D.ans ? 14U : 13U);
        }
        unsigned old = d3_h.cell[s];
        if (key == old && !(all && key))
            continue;
        d3_h.cell[s] = (uint8_t)key;
        int x = CELLX(s);
        if (old && old >> 4 != key >> 4) {
            int y = CELLY((old >> 4) - 1U);
            g_color(s & 3U ? 2U : 4U);
            g_rect(x, y, x + 10, y + 6);
            sc_dirty2(x, y, x + 10, y + 6);
        }
        if (key) {
            int y = CELLY(t - 1U);
            g_color(key & 15U);
            g_rect(x, y, x + 10, y + 6);
            sc_dirty2(x, y, x + 10, y + 6);
        }
    }
    if (all || d3_h.step != D.step) {   /* いまのステップの枠 */
        if (d3_h.step != D.step)
            d3_boxes(d3_h.step, 6);
        d3_h.step = D.step;
        d3_boxes(D.step, 3);
    }
}

static void d3_right(void)
{
    unsigned all = HIT(DASH + 11, 191);
    const struct d3man *m = &d3_m[D.call ^ 1U];
    unsigned f = m->hurt ? 2U : m->fire && (uint16_t)(sc_fr - m->f_fire) < 7U ? 3U : d3_jk == 1U || d3_jk == 2U ? 1U : 0U;
    if (d3_h.face != f || HIT(DASH + 12, DASH + 39)) {
        d3_h.face = (uint8_t)f;
        sc_put_bg(D3_FACEOK + f, 212, DASH + 12);
    }
    for (unsigned k = 0; k < 2; k++) {  /* 音の大きさ：左が呼ぶ席、右が返す席 */
        unsigned seat = D.seat[k ? D.call ^ 1U : D.call], old = d3_h.lv[k];
        unsigned v = sc_level(seat);
        v = v >> 4 > 8U ? 8U : v >> 4;
        if (v + 1U < old)
            v = old - 1U;               /* 落ちるのはゆっくり */
        if (v == old && !all)
            continue;
        d3_h.lv[k] = (uint8_t)v;
        int x = k ? 248 : 200;
        for (unsigned i = all ? 0U : v < old ? v : old; i < (all ? 8U : v > old ? v : old); i++) {
            int y = 185 - 4 * (int)i;
            g_color(i >= v ? 6U : i >= 6U ? 7U : k ? 9U : 13U);
            g_rect(x, y, x + 3, y + 2);
        }
        sc_dirty2(x, 157, x + 3, 187);
    }
}

/* ---------------------------------------------------------------- 1 枚の頭 */

static void d3_early(void)
{
    g_copy_rect(sc_pg + TOP * MW, BG + TOP * MW, MW, DASH - TOP);
}

static void d3_events(void)
{
    if (D.ex != d3_ex) {
        d3_ex = D.ex;
        for (unsigned s = 0; s < SLOTS; s++)
            d3_c[s].st = d3_vd[s] = 0;
    }
    if (!D.run)
        return;
    unsigned r = D.call ^ 1U, sc = D.seat[D.call] & 3U, sr = D.seat[r] & 3U;
    for (unsigned s = 0; s < SLOTS; s++) {
        struct d3cry *c = &d3_c[s];
        unsigned t = sc_gv.a[s];
        if (c->st == C_NONE && t >= 1U && t <= 4U && (int)d3_s >= 30 * (int)s) {
            c->st = C_FLY;
            c->type = (uint8_t)t;
            d3_sc[sc]++;
            if (!D.ans) {
                d3_lon = 1;
                d3_lf = sc_fr;
            }
        }
        unsigned v = sc_gv.verdict[s];
        if (v == d3_vd[s] || !D.ans)
            continue;
        d3_vd[s] = (uint8_t)v;
        if (v == J_GOOD || v == J_LATE) {
            if (c->st == C_FLY)
                d3_break(s);
            d3_jk = v == J_GOOD ? 1U : 2U;
            d3_sc[sr] = (uint16_t)(d3_sc[sr] + (v == J_GOOD ? 10U : 5U));
        } else if (v == J_MISS) {
            d3_jk = 3;
            d3_m[r].hurt = 1;
            d3_m[r].f_hurt = sc_fr;
        } else {
            continue;
        }
        d3_jf = sc_fr;
        d3_jx = (int16_t)(128 + (d3_m[r].x >> 4));
    }
    for (unsigned k = 0; k < 4; k++)
        if (d3_sc[k] > 9999U)
            d3_sc[k] = 0;
}

static void d3_people(void)
{
    unsigned c = D.call, r = c ^ 1U, i = 0;
    int u = D.run && D.ans ? (int)D.p - 2 * BARQ + SLOTQ : 0;   /* 最後の半拍で、前と後ろが入れ替わる */
    if (u > 0) {
        i = u >= SLOTQ ? 32U : 16U - (unsigned)(int)(muls16(16, isin((uint8_t)(64U + divu16((unsigned)u, SLOTQ / 128)))) >> 15);
        if (i == 16U)                   /* ちょうど並ぶ所は飛ばす（色の組が重ならないように） */
            i = 17;
        if (i > 32U)
            i = 32;
    }
    d3_i = (uint8_t)i;
    if (D.run) {
        /* 返す人：次に届く結晶が背に隠れない所で待ち、1 ステップ前にその筋へ */
        static const int16_t wait[4] = {0, 24 * 16, -24 * 16, 0};
        unsigned got = 0;
        for (unsigned s = 0; s < SLOTS; s++) {
            int q = (int)d3_s - 30 * (int)s;
            if (d3_c[s].st == C_FLY && q < ARRIVE + 5) {
                d3_m[r].tx = (q > ARRIVE - 32 ? d3_lane : wait)[d3_c[s].type - 1U];
                got = 1;
                break;
            }
        }
        if (!got && D.ans && D.p >= 2 * BARQ - 2 * SLOTQ) {     /* 次は呼ぶ人：頭の音の筋へ */
            unsigned t = game_call_at(v_bar + 1, 0);
            if (t)
                d3_m[r].tx = d3_lane[(t - 1U) & 3U];
            d3_m[c].tx = 0;
        } else if (!D.ans) {            /* 呼ぶ人：型の表の次の音へ先回り */
            unsigned from = divu16((uint32_t)D.p + SLOTQ + SLOTQ / 4, SLOTQ);
            unsigned t = from < SLOTS ? game_call_at(v_bar, from) : 0U;
            if (t)
                d3_m[c].tx = d3_lane[(t - 1U) & 3U];
        }
    }
    for (unsigned k = 0; k < 2; k++) {
        struct d3man *m = &d3_m[k];
        int x0 = m->x;
        for (unsigned j = 0; j < sc_dt; j++)
            m->x = (int16_t)(m->x + ((m->tx - m->x) >> 2));
        m->vx = (int16_t)(m->x - x0);
        if (m->fire && (uint16_t)(sc_fr - m->f_fire) >= 12U)
            m->fire = 0;
        if (m->hurt && (uint16_t)(sc_fr - m->f_hurt) >= 26U)
            m->hurt = 0;
    }
}

static void d3_begin(void)
{
    g_page(BG);
    sc_cy0 = 0;
    sc_cy1 = 192;
    if (D.run)
        d3_s = (uint16_t)(mulu16((uint16_t)D.p, 5) >> 9);
    d3_events();
    d3_people();
    d3_rt = (uint8_t)(d3_rt + sc_dt);
    if (d3_rt >= 5U) {
        d3_rt = 0;
        d3_rot = (uint8_t)(d3_rot >= 2U ? 0U : d3_rot + 1U);
    }
    d3_topbar();
    d3_dial();
    d3_steps();
    d3_right();
    d3_h.txt = 0;
    d3_r0 = 999;
    d3_r1 = 0;
    if (d3_jk && (uint16_t)(sc_fr - d3_jf) >= 26U)
        d3_jk = 0;
    if (d3_hon && (uint16_t)(sc_fr - d3_hf) >= 20U)
        d3_hon = 0;
    if (d3_won && (uint16_t)(sc_fr - d3_wf) >= 34U)
        d3_won = 0;
    if (d3_lon && (uint16_t)(sc_fr - d3_lf) >= 6U)
        d3_lon = 0;
    unsigned c = D.seat[D.call] & 3U, r = D.seat[D.call ^ 1U] & 3U;
    sc_tp[sc_pi].ph = (uint8_t)(d3_s - mulu16(divu16(d3_s, 30), 30));
    sc_tp[sc_pi].seats = (uint8_t)((d3_i > 16U ? c | r << 2 : r | c << 2) | r << 4 | c << 6);
    g_page(sc_pg);
    sc_cy0 = TOP;
    sc_cy1 = DASH;
}

/* ---------------------------------------------------------------- 道に描く */

/* 鉄塔と電線：ROM にある命令の列 */
HOT static void d3_poles(void)
{
    unsigned ph = d3_s - mulu16(divu16(d3_s, 80), 80), n = (unsigned)(d3_pylat[ph + 1U] - d3_pylat[ph]);
    const uint32_t *w = (const uint32_t *)(const void *)(d3_pyl + d3_pylat[ph]);
    g_color(6);
    uint16_t *p = g_room(n);
    uint32_t *d = (uint32_t *)(void *)p;
    for (unsigned i = n >> 3; i; i--) {
        *d++ = *w++;
        *d++ = *w++;
        *d++ = *w++;
        *d++ = *w++;
    }
    const uint16_t *a = (const uint16_t *)(const void *)w;
    uint16_t *b = (uint16_t *)(void *)d;
    for (unsigned i = n & 7U; i; i--)
        *b++ = *a++;
    g_end(p + n);
}

static void d3_barrels(unsigned i)
{
    static const uint8_t id[6] = {D3_BAR0, D3_BAR1, D3_BAR2, D3_BAR3, D3_BAR4, D3_BAR5};
    const uint8_t *b = d3_bar[d3_s - mulu16(divu16(d3_s, 60), 60)][i];
    if (b[0] > 5U)
        return;
    sc_at(sc_pg, id[b[0]], 128 - (int)b[1], b[2]);
    sc_at(sc_pg, id[b[0]], 128 + (int)b[1], b[2]);
}

static void d3_crys(unsigned front)
{
    static const uint8_t id[7][3] = {{D3_CRY00, D3_CRY01, D3_CRY02}, {D3_CRY10, D3_CRY11, D3_CRY12}, {D3_CRY20, D3_CRY21, D3_CRY22},
                                     {D3_CRY30, D3_CRY31, D3_CRY32}, {D3_CRY40, D3_CRY41, D3_CRY42}, {D3_CRY50, D3_CRY51, D3_CRY52},
                                     {D3_CRY60, D3_CRY61, D3_CRY62}};
    static const uint8_t m3[10] = {0, 1, 2, 0, 1, 2, 0, 1, 2, 0};
    for (int s = 7; s >= 0; s--) {
        struct d3cry *c = &d3_c[s];
        if (c->st != C_FLY)
            continue;
        int q = (int)d3_s - 30 * s;
        if (q < 0)
            q = 0;
        if (q > GONEQ) {
            c->st = C_GONE;
            continue;
        }
        if ((q > ARRIVE) != front)
            continue;
        const uint8_t *e = d3_cry[q];
        unsigned l = c->type - 1U;
        int x = l == 0U ? -(int)e[3] : l == 1U ? -(int)e[2] : l == 2U ? e[2] : e[3];
        sc_at(sc_pg, id[e[0]][m3[(unsigned)s + d3_rot]], 128 + x, e[1]);
    }
}

/* 機械と乗り手。i は入れ替わりの道の上の所（0 手前、32 奥） */
static void d3_ride(unsigned k, unsigned i, int side)
{
    static const uint8_t id[6] = {0, D3_PASS0, D3_PASS1, D3_PASS2, D3_PASS3, D3_PASS4};
    const struct d3man *m = &d3_m[k];
    const uint8_t *q = d3_path[i];
    int x = 128 + (int)(muls16(m->x, q[1]) >> 12) + (side ? -(int)q[3] : (int)q[3]), y = q[2];
    if (q[0]) {
        sc_at(sc_pg, id[q[0]], x, y);
        return;
    }
    unsigned roll = 0, pose = m->fire ? 1U : 0U;
    int lim = (int)sc_dt * 20;
    if (m->hurt) {                      /* 外した：左右に振れる */
        unsigned t = (uint16_t)(sc_fr - m->f_hurt);
        roll = 1U + ((t >> 2) & 1U);
        x += isin((uint8_t)(t * 28U)) >> (12 + (t >> 3));
        pose = 2;
    } else if (m->vx < -lim) {
        roll = 1;
    } else if (m->vx > lim) {
        roll = 2;
    }
    x = (x + 2) & ~3;                   /* 機械と乗り手がずれないように、先に語の境へ */
    y += isin((uint8_t)(sc_fr * 3U)) >> 14;
    sc_at(sc_pg, D3_CAR0 + roll, x, y);
    if (!roll && (sc_fr & 2U)) {        /* 噴射のちらつき */
        g_color(5);
        g_rect(x - 25, y - 17, x - 21, y - 13);
        g_rect(x + 21, y - 17, x + 25, y - 13);
    }
    sc_at(sc_pg, D3_RIDER0 + pose, x, y);
}

/* 割った星、道の上の輪、飛ぶかけら、判定の字 */
static void d3_effects(void)
{
    if (d3_hon) {
        unsigned t = (uint16_t)(sc_fr - d3_hf);
        if (t > 0x8000U)
            t = 0;
        for (unsigned i = 0; i < 2; i++) {
            int u = (int)t - 4 * (int)i;
            if (u < 0 || u > 14)        /* 盤にかかる前に消す */
                continue;
            int rx = 12 + 3 * u;
            g_color(i ? 7U : u < 6 ? 5U : 12U);
            sc_ring(d3_hx, NEARY + 2, 16, 1, rx, rx >> 2);
        }
        if (t < 9U)
            sc_at(sc_pg, t < 3U ? D3_STAR0 : t < 6U ? D3_STAR1 : D3_STAR2, d3_hx, CRYY);
        int g = (int)((t * t) >> 3), h = (int)(t * 3U);     /* かけら 4 つ */
        sc_at(sc_pg, D3_CRY00, d3_hx - h, CRYY - 2 * (int)t + g);
        sc_at(sc_pg, D3_CRY02, d3_hx + h, CRYY - 2 * (int)t + g);
        sc_at(sc_pg, D3_CRY11, d3_hx - (h >> 1), CRYY - 3 * (int)t + g);
        sc_at(sc_pg, D3_CRY10, d3_hx + (h >> 1), CRYY - 3 * (int)t + g);
    }
    if (d3_jk) {
        int t = (int)(uint16_t)(sc_fr - d3_jf), x = d3_jx;
        if (x < 34)
            x = 34;
        if (x > 222)
            x = 222;
        sc_at(sc_pg, d3_jk == 1U ? D3_GOOD : d3_jk == 2U ? D3_LATE : D3_MISS, x, 66 - (t >> 1));
    }
}

static int d3_unit(void)
{
    unsigned c = D.call, r = c ^ 1U, i = d3_i;
    switch (sc_u) {
    case 0:
        d3_poles();
        sc_u++;
        break;
    case 1:
        d3_barrels(sc_i);
        if (++sc_i >= 5U)
            sc_i = 0, sc_u++;
        break;
    case 2:                             /* 遠い方の機械 */
        if (i < 16U)
            d3_ride(c, 32U - i, 1);
        else
            d3_ride(r, i, 0);
        if (d3_lon && !i)               /* 落とした光 */
            sc_at(sc_pg, D3_STAR3, 128 + (int)(muls16(d3_m[c].x, d3_path[32][1]) >> 12), 82);
        sc_u++;
        break;
    case 3:
        d3_crys(0);
        sc_u++;
        break;
    case 4:
        if (i < 16U)
            d3_ride(r, i, 0);
        else
            d3_ride(c, 32U - i, 1);
        sc_u++;
        break;
    case 5:
        d3_crys(1);
        d3_effects();
        sc_u++;
        break;
    default:
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------- 色の表 */

HOT static void d3_table(uint16_t *top)
{
    unsigned fr = (uint16_t)bios_frame;
    for (unsigned i = 0; i < 16; i++)
        top[i] = d3_tab.top[i];
    sc_seat_top(top);
    for (unsigned k = 0; k < 4; k++)
        top[2 + k] = k == D.beat ? (sc_bt > 3U ? 0xFFDU : 0xFC4U) : 0x334U;
    uint16_t *d = sc_tab(&d3_tab);
    if (!d)
        return;
    uint8_t *tag = sc_tag;
    unsigned seats = sc_tv.seats, ph = sc_tv.ph;      /* 席は手前・奥・盤の返す席・呼ぶ席 */
    if (tag[1] != seats) {
        const uint16_t *a = sc_seat[seats & 3U], *b = sc_seat[seats >> 2 & 3U], *e = sc_seat[seats >> 4 & 3U], *f = sc_seat[seats >> 6];
        tag[1] = (uint8_t)seats;
        for (unsigned i = 0; i < 3; i++) {
            d[d3_tab_seat[i]] = a[i];
            d[d3_tab_seat[3 + i]] = b[i];
            d[d3_tab_dseat[i]] = e[i];
            d[d3_tab_dseat[3 + i]] = f[i];
        }
    }
    const struct d3man *m = &d3_m[D.call ^ 1U];
    if (m->hurt && d3_i < 16U && (uint16_t)(fr - m->f_hurt) < 12U && (fr & 2U)) {   /* 外した機械の色が乱れる */
        d[d3_tab_seat[1]] = (uint16_t)(rnd16() & 0xFFFU);
        tag[1] = 0xFF;
    }
    if (tag[0] != ph || d3_won || tag[2]) {     /* 縞と、返した所から道の先へ走る波 */
        const uint16_t *s = d3_stripe[ph];
        uint16_t *q = d + D3_SAT;
        for (unsigned i = D3_SN; i; i--)
            *q++ = *s++;
        tag[0] = (uint8_t)ph;
        tag[2] = d3_won;
        if (d3_won) {
            unsigned t = (uint16_t)(fr - d3_wf);
            int zw = 26 + (int)((t * 29U) >> 4);
            unsigned lv = t >= 32U ? 0U : 3U - (t >> 3);
            for (unsigned i = 0; i < 8; i++) {
                int z = (int)d3_stripez[ph][i] - zw;
                if (z > -8 && z < 8) {
                    d[d3_tab_road[2 * i]] = d3_wave[lv][0];
                    d[d3_tab_road[2 * i + 1]] = d3_wave[lv][1];
                }
            }
        }
    }
    unsigned lit = sc_bt > 3U;
    if (tag[3] != lit) {                /* 塔の灯と盤の縁が拍で光る */
        tag[3] = (uint8_t)lit;
        d[d3_tab_lamp[0]] = lit ? 0xF43U : 0x611U;
        d[d3_tab_rim[0]] = lit ? 0xEDFU : 0x98AU;
    }
}

const struct scene sc_drive = {d3_load, d3_spr, D3_NLOAD, 0, 0, d3_fresh, d3_early, d3_begin, d3_unit, d3_table, d3_note, d3_inval};
