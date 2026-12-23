/* sc_rally.c：1 章の場面「打ち合い × ステップの並び」（README.md §06「場面」、DR-029）。共通の仕組みは scene.h。
 *
 * 台の面が 8 ステップ × 4 つの音の升。呼んだ音は玉になり、1 小節に 4 回弾んで渡る。通った升が光るので、台の上に並んだ
 * 玉がそのまま打ち込みの形になる。返す席は玉の来る列へ寄って、同じ拍で打ち返す。外すと玉は台から落ちる。
 * 奥の壁の 8 つの窓は近い 8 小節の型、手前は席ごとの針の計りと、この小節の鍵。 */
#include "scene.h"

#define R1_WX(i)  (32 * (int)(i))       /* 型の窓の左 */
#define R1_WY     22
#define R1_PY     152                   /* 手前の盤の頭の行 */
#define R1_FALL   26U
enum { B_NONE, B_FLY, B_DONE, B_FALL };

struct r1ball {
    uint8_t on, row;
    uint16_t f0;
};
struct r1man {
    int16_t z, tz;                      /* 奥行き 0〜256（1 段 85） */
    uint16_t f_fire, f_hurt;            /* 撃った・外したフレーム */
    uint8_t fire, hurt, row, late;
};
static struct r1ball r1_b[SLOTS];
static struct r1man s_m[2];
static uint16_t s_ex;                   /* 見た掛け合い */
static int16_t s_wbar;                  /* 窓に描いている小節 */
static uint8_t s_hist[8][SLOTS];        /* 窓の音：段（1〜4）＋色×16 */
static uint8_t s_wdirty;                /* 描き直す窓 */
static uint8_t s_vd[SLOTS];
static uint8_t s_jk, s_jside;           /* 判定の字：1 GOOD、2 LATE、3 MISS */
static uint16_t s_jf;
static struct {
    uint8_t ok, role, seat0, seat1, face0, face1, bpm, beat, lamp;
    uint8_t key[SLOTS];
    int16_t bar;
} s_hud;                                /* 地の写しに描いてある上の帯と盤 */
static uint8_t s_lv[2];                 /* 針（0〜31 の 8 倍） */
static uint8_t s_bo[SLOTS], s_nb;       /* 描く玉（奥の段から） */
static union {
    uint8_t b[32];
    uint32_t l[8];
} s_cellu, s_cshowu;
#define s_cell s_cellu.b
#define s_cshow s_cshowu.b
/* 升の色：今の値と、地の写しに描いてある値 */

static void r1_fresh(void)
{
    for (unsigned s = 0; s < SLOTS; s++) {
        r1_b[s].on = B_NONE;
        s_vd[s] = 0;
    }
    for (unsigned k = 0; k < 2; k++) {
        s_m[k].z = s_m[k].tz = 128;
        s_m[k].fire = s_m[k].hurt = 0;
        s_lv[k] = 0;
    }
    for (unsigned i = 0; i < 8; i++)
        for (unsigned s = 0; s < SLOTS; s++)
            s_hist[i][s] = 0;
    s_ex = 0xFFFF;
    s_wbar = -1;
    s_wdirty = 0xFF;
    s_jk = 0;
}

static void r1_inval(unsigned y0, unsigned y1)
{
    if (y1 - y0 >= 192U)                /* 運んだばかり：升はどれも空の色 */
        for (unsigned i = 0; i < 8; i++)
            s_cshowu.l[i] = 0x02020202UL;
    if (y0 < 48U && y1 > 20U)
        s_wdirty = 0xFF;
    if (y0 < 16U || y1 > (unsigned)R1_PY)       /* 行 0〜0 は「字を描き直せ」 */
        s_hud.ok = 0;
    if (y0 < (unsigned)R1_PY && y1 > 60U)
        for (unsigned n = 0; n < 32; n++)       /* 光っている升は、地と一緒に空の色に戻った */
            if (s_cshow[n] != 2U && r1_cellbox[n][1] < y1 && r1_cellbox[n][3] >= y0)
                s_cshow[n] = 0xFF;
}

static void r1_note(unsigned seat, unsigned type, unsigned sour)
{
    if (type < 1 || type > 4)
        return;
    unsigned k = sc_side(seat), slot = (v_clk * 683U) >> 13, sub = v_clk - slot * 12U;
    unsigned ans = (unsigned)v_bar & 1U;
    struct r1man *m = &s_m[k];
    m->fire = 1;
    m->f_fire = (uint16_t)bios_frame;
    m->row = (uint8_t)(type - 1U);
    m->tz = (int16_t)(85 * (int)(type - 1U));
    m->late = ans && sub >= 2U;
    if (ans) {
        struct r1ball *b = &r1_b[slot & 7U];
        if (b->on == B_FLY && b->row == type - 1U && !sour)
            b->on = B_DONE;
    }
    if (!sour) {
        s_hist[(unsigned)v_bar & 7U][slot & 7U] = (uint8_t)(type | (m->late ? 7U : 9U + 4U * k) << 4);
        s_wdirty |= (uint8_t)(1U << ((unsigned)v_bar & 7U));
    }
}

/* 地の写しに描く：型の窓 1 つ */
static void r1_window(unsigned i)
{
    sc_put_bg(R1_WIN, R1_WX(i), R1_WY);
    for (unsigned s = 0; s < SLOTS; s++) {
        unsigned h = s_hist[i][s];
        if (!h)
            continue;
        int x = R1_WX(i) + 4 + 3 * (int)s, y = R1_WY + 2 + 5 * (4 - (int)(h & 15U));
        g_color(h >> 4);
        g_rect(x, y, x + 1, y + 2);
    }
}

/* 地の写しに描く：上の帯と盤（変わった所だけ） */
static void r1_hud(void)
{
    unsigned all = !s_hud.ok;
    s_hud.ok = 1;
    unsigned f0 = sc_face(s_m[0].hurt, s_m[0].fire, s_m[0].f_fire, s_jk == 1U && s_jside == 0U);
    unsigned f1 = sc_face(s_m[1].hurt, s_m[1].fire, s_m[1].f_fire, s_jk == 1U && s_jside == 1U);
    if (all || s_hud.seat0 != D.seat[0] || s_hud.seat1 != D.seat[1]) {
        s_hud.seat0 = D.seat[0];
        s_hud.seat1 = D.seat[1];
        char u[3] = {'U', (char)('1' + D.seat[0]), 0};
        g_text(BG, 20, 4, u);
        g_text(BG, 48, 184 - 6, u);
        u[1] = (char)('1' + D.seat[1]);
        g_text(BG, 220, 4, u);
        g_text(BG, 224, 184 - 6, u);
        sc_dirty2(0, 0, 255, 14);
        sc_dirty2(48, 178, 239, 185);
    }
    if (all || s_hud.face0 != f0) {
        s_hud.face0 = (uint8_t)f0;
        g_fill(BG + MW * 2U + 1U, 4, 12, 0);
        sc_put_bg(R1_FACE0OK + f0, 4, 2);
        sc_dirty2(4, 2, 19, 13);
    }
    if (all || s_hud.face1 != f1) {
        s_hud.face1 = (uint8_t)f1;
        g_fill(BG + MW * 2U + 60U, 3, 12, 0);
        sc_put_bg(R1_FACE1OK + f1, 240, 2);
        sc_dirty2(240, 2, 251, 13);
    }
    unsigned role = D.run ? 1U + D.ans : 0U;
    if (all || s_hud.role != role) {
        static const char *const w[3] = {"READY ", "CALL  ", "ANSWER"};
        s_hud.role = (uint8_t)role;
        g_text(BG, 88, 4, w[role]);
        sc_dirty2(88, 4, 135, 11);
    }
    int bar = D.run ? v_bar + 1 : 0;
    if (all || s_hud.bar != bar) {
        s_hud.bar = (int16_t)bar;
        char d[8] = {'B', 'A', 'R', ' '};
        sc_num3(d + 4, (unsigned)bar);
        g_text(BG, 148, 4, d);
        sc_dirty2(148, 4, 203, 11);
    }
    unsigned bpm = sc_bpm ? sc_bpm : game_ext_bpm();
    if (bpm > 250U)
        bpm = 250U;
    if (all || s_hud.bpm != bpm) {
        s_hud.bpm = (uint8_t)bpm;
        char d[4];
        sc_num3(d, bpm);
        g_color(0);
        g_rect(80, R1_PY + 4, 129, R1_PY + 19);
        g_color(7);
        for (unsigned i = d[0] == '0'; i < 3; i++)
            big_char(80 + 16 * (int)i, R1_PY + 4, d[i], 2);
        sc_dirty2(80, R1_PY + 4, 129, R1_PY + 19);
    }
    if (all || s_hud.beat != D.beat) {
        s_hud.beat = D.beat;
        for (unsigned k = 0; k < 4; k++) {
            int x = 140 + 9 * (int)k;
            g_color(k == D.beat ? 7U : 2U);
            g_rect(x, R1_PY + 8, x + 6, R1_PY + 14);
        }
        sc_dirty2(140, R1_PY + 8, 174, R1_PY + 14);
    }
    for (unsigned s = 0; s < SLOTS; s++) {      /* 鍵：この小節の音と、いまのステップの灯 */
        unsigned c = 2, cb = 9U + 4U * D.call, rb = 9U + 4U * (D.call ^ 1U);
        if (D.run) {
            if (!D.ans)
                c = sc_gv.a[s] ? cb : 2U;
            else if (r1_b[s].on == B_DONE)
                c = rb;
            else if (sc_gv.tgt[s])
                c = r1_b[s].on == B_FALL ? 6U : cb + 1U;
        }
        unsigned key = c | (s == D.step ? 0x80U : 0U);
        if (!all && s_hud.key[s] == key)
            continue;
        s_hud.key[s] = (uint8_t)key;
        int x = 80 + 12 * (int)s;
        g_color(c);
        g_rect(x + 1, 177, x + 8, 183);
        g_color(key & 0x80U ? 7U : 0U);
        g_rect(x, 173, x + 9, 174);
        sc_dirty2(x, 173, x + 9, 183);
    }
}

/* 升の色は地の写しに持ち、替わった升だけ塗り直す（毎回塗ると、升の数だけ 68000 と ACRTC が重い） */
static void r1_cellf(unsigned n)
{
    const uint16_t *q = r1_cellcmd + r1_cellat[n];
    const uint8_t *b = r1_cellbox[n];
    unsigned k = b[4];
    g_color(s_cell[n]);
    uint16_t *p = g_room(6U * k);
    uint32_t *d = (uint32_t *)(void *)p;
    const uint32_t *w = (const uint32_t *)(const void *)q;
    for (unsigned i = k; i; i--) {
        *d++ = *w++;
        *d++ = *w++;
        *d++ = *w++;
    }
    g_end(p + 6U * k);
    sc_dirty2(b[0], b[1], b[2], b[3]);
}

static void r1_cells(void)
{
    for (unsigned i = 0; i < 8; i++)
        s_cellu.l[i] = 0x02020202UL;
    unsigned g = 8U + 4U * D.call;
    for (unsigned s = 0; s < SLOTS; s++) {      /* 玉の升：いまの 1 つと、通ったばかりの 2 つ */
        int32_t u = D.p - (int32_t)(s * SLOTQ);
        if (r1_b[s].on != B_FLY || u < 0 || u > BARQ)
            continue;
        int q = (int)(mulu16((uint16_t)u, 23) >> 16);   /* 0〜8 */
        uint8_t *c = s_cell + 8U * r1_b[s].row;
        for (int d = 2; d >= 0; d--)
            if (q - d >= 0 && q - d < 8)
                c[D.call ? 7 - (q - d) : q - d] = (uint8_t)(d ? g + 2U : g + 1U);
    }
    unsigned k = D.call ^ 1U;                   /* 打ち返した列が、打った側から順に光る */
    const struct r1man *m = &s_m[k];
    if (m->fire && D.ans) {
        int j = ((int)(uint16_t)(sc_fr - m->f_fire) * 5) >> 3;
        uint8_t *c = s_cell + 8U * m->row;
        for (int d = 0; d < 2; d++)
            if (j - d >= 0 && j - d < 8)
                c[k ? 7 - (j - d) : j - d] = (uint8_t)(d ? 8U + 4U * k : 5U);
    }
    for (unsigned i = 0; i < 8; i++)
        if (s_cellu.l[i] != s_cshowu.l[i])
            for (unsigned n = 4U * i; n < 4U * i + 4U; n++)
                if (s_cell[n] != s_cshow[n]) {
                    s_cshow[n] = s_cell[n];
                    r1_cellf(n);
                }
}

static void r1_begin(void)
{
    unsigned rs = D.call ^ 1U;
    if (D.run) {
        if (D.ex != s_ex) {             /* 新しい掛け合い */
            s_ex = D.ex;
            for (unsigned s = 0; s < SLOTS; s++) {
                if (r1_b[s].on != B_FALL)
                    r1_b[s].on = B_NONE;
                s_vd[s] = 0;
            }
        }
        if (v_bar != s_wbar) {          /* 新しい小節の窓を空に */
            unsigned i = (unsigned)v_bar & 7U;
            s_wbar = v_bar;
            for (unsigned s = 0; s < SLOTS; s++)
                if (s > D.step || !s_hist[i][s] || D.step == 0xFF)
                    s_hist[i][s] = 0;
            s_wdirty |= (uint8_t)(1U << i);
        }
        int next = -1;
        for (unsigned s = 0; s < SLOTS; s++) {
            struct r1ball *b = &r1_b[s];
            unsigned t = sc_gv.a[s];
            if (t >= 1U && t <= 4U && b->on == B_NONE) {
                b->on = B_FLY;
                b->row = (uint8_t)(t - 1U);
            }
            unsigned v = sc_gv.verdict[s];
            if (v != s_vd[s]) {
                s_vd[s] = (uint8_t)v;
                if (v == J_GOOD || v == J_LATE) {
                    if (b->on == B_FLY)
                        b->on = B_DONE;
                    s_jk = v == J_GOOD ? 1U : 2U;
                } else if (v == J_MISS) {
                    if (b->on == B_FLY)
                        b->on = B_FALL;
                    b->f0 = sc_fr;
                    s_jk = 3;
                    s_m[rs].hurt = 1;
                    s_m[rs].f_hurt = sc_fr;
                }
                if (v == J_GOOD || v == J_LATE || v == J_MISS) {
                    s_jside = (uint8_t)rs;
                    s_jf = sc_fr;
                }
            }
            /* 返す席は次に届く玉の段へ寄る（届く 1 拍前から） */
            int32_t u = D.p - (int32_t)(s * SLOTQ);
            if (b->on == B_FLY && next < 0 && u > BARQ - 2 * SLOTQ && u < BARQ + SLOTQ / 2)
                next = b->row;
            if (b->on == B_FLY && u > BARQ + SLOTQ)     /* 判定が来なかった */
                b->on = B_FALL, b->f0 = sc_fr;
        }
        if (next >= 0)
            s_m[rs].tz = (int16_t)(85 * next);
    } else {
        for (unsigned s = 0; s < SLOTS; s++)
            r1_b[s].on = B_NONE;
        s_ex = 0xFFFF;
    }
    for (unsigned s = 0; s < SLOTS; s++)
        if (r1_b[s].on == B_FALL && (uint16_t)(sc_fr - r1_b[s].f0) >= R1_FALL)
            r1_b[s].on = B_DONE;
    s_nb = 0;                           /* 描く玉を奥の段から */
    for (int row = 3; row >= 0; row--)
        for (unsigned s = 0; s < SLOTS; s++)
            if ((r1_b[s].on == B_FLY || r1_b[s].on == B_FALL) && r1_b[s].row == row)
                s_bo[s_nb++] = (uint8_t)s;
    for (unsigned k = 0; k < 2; k++) {
        struct r1man *m = &s_m[k];
        for (unsigned i = 0; i < sc_dt; i++)
            m->z = (int16_t)(m->z + ((m->tz - m->z) >> 2));
        if (m->fire && (uint16_t)(sc_fr - m->f_fire) >= 14U)
            m->fire = 0;
        if (m->hurt && (uint16_t)(sc_fr - m->f_hurt) >= 24U)
            m->hurt = 0;
        unsigned l = sc_level(D.seat[k]);
        unsigned c = s_lv[k];
        s_lv[k] = sc_follow(c, l);
    }
    if (s_jk && (uint16_t)(sc_fr - s_jf) >= 26U)
        s_jk = 0;

    /* めったに変わらない所は地の写しに */
    g_page(BG);
    sc_cy0 = 0;
    sc_cy1 = 192;
    r1_hud();
    r1_cells();
    for (unsigned i = 0, n = 0; i < 8 && n < 2; i++)    /* 窓は 1 枚に 2 つまで */
        if (s_wdirty & (1U << i)) {
            s_wdirty = (uint8_t)(s_wdirty & ~(1U << i));
            r1_window(i);
            n++;
        }
    g_page(sc_pg);
}

/* 玉の今の所。画面の外なら 0 */
static int s_bxp, s_byp, s_hop;
static int r1_where(unsigned s, int32_t back)
{
    const struct r1ball *b = &r1_b[s];
    int32_t u = D.p - (int32_t)(s * SLOTQ) - back;
    if (u < 0)
        return 0;
    if (b->on == B_FALL)
        u = BARQ + 220 * (int32_t)(uint16_t)(sc_fr - b->f0);
    else if (u > BARQ + SLOTQ)
        return 0;
    unsigned h = (unsigned)u;           /* 1 弾みは 6144 */
    while (h >= 6144U)
        h -= 6144U;
    const int16_t *q = r1_ball[b->row][(h * 85U) >> 14];
    int x = (int)(muls16((int16_t)(u - BARQ / 2), q[0]) >> 16);
    s_bxp = D.call ? 128 - x : 128 + x;
    s_byp = q[1];
    s_hop = (int)h;
    if (b->on == B_FALL) {
        int t = (int)(uint16_t)(sc_fr - b->f0);
        s_byp = r1_ball[b->row][0][1] + ((t * t * 60) >> 10);
    }
    return 1;
}

static void r1_shadow(unsigned s)
{
    if (r1_b[s].on == B_FLY && r1_where(s, 0))
        sc_at(sc_pg, R1_SHADE, s_bxp, r1_shade[r1_b[s].row]);    /* 所は玉と一緒に覚える */
}

static void r1_ballf(unsigned s)
{
    const struct r1ball *b = &r1_b[s];
    unsigned k = D.call;
    if (b->on != B_FLY && b->on != B_FALL)
        return;
    sc_acc_new();
    if (b->on == B_FLY) {               /* 残像 2 つ */
        if (r1_where(s, 1000))
            sc_put_acc(R1_ECHO01 + 12U * k, s_bxp, s_byp);
        if (r1_where(s, 500))
            sc_put_acc(R1_ECHO00 + 12U * k, s_bxp, s_byp);
    }
    if (!r1_where(s, 0))
        return;
    sc_put_acc((b->row < 2 ? R1_BALL00 : R1_BALL01) + 12U * k, s_bxp, s_byp);
    if (b->on == B_FLY)                 /* 影の所 */
        sc_acc(s_bxp - 6, r1_shade[b->row] - 3, s_bxp + 7, r1_shade[b->row] + 3);
    if (b->on == B_FLY && s_hop < 1500) {       /* 弾んだ所の輪 */
        int r = 5 + s_hop / 170;
        g_color(8U + 4U * k);
        sc_ring(s_bxp, r1_shade[b->row], 5, 1, r, (r * 29) >> 6);
    }
    sc_acc_end();
}

static void r1_manf(unsigned k)
{
    const struct r1man *m = &s_m[k];
    const uint8_t *q = r1_man[(unsigned)(m->z < 0 ? 0 : m->z > 256 ? 256 : m->z) >> 3];
    int x = k ? 128 + q[0] : 128 - q[0], y = q[1];
    int d = m->tz - m->z;
    static const uint8_t walk[4] = {3, 4, 5, 4};
    unsigned pose;
    if (m->hurt)
        pose = 2;
    else if (m->fire && (uint16_t)(sc_fr - m->f_fire) < 9U)
        pose = 1;
    else if (d > 12 || d < -12)
        pose = walk[(sc_fr >> 2) & 3U];
    else {
        pose = 0;
        if (D.run && sc_bt > 4U)
            y++;                        /* 拍で少し沈む */
    }
    sc_put(R1_MAN00E + 12U * k + 6U * q[2] + pose, x, y);
}

/* 打った光：星、輪、火花 */
static void r1_flash(unsigned k)
{
    const struct r1man *m = &s_m[k];
    unsigned t = (uint16_t)(sc_fr - m->f_fire);
    if (!m->fire || t >= 13U)
        return;
    const uint8_t *q = r1_man[(85U * m->row) >> 3];
    int x = k ? 128 + q[0] - 19 : 128 - q[0] + 19, y = q[1] - 19;
    sc_acc_new();
    if (t < 9U)
        sc_put_acc(R1_STAR0 + (t < 3U ? 0U : t < 6U ? 1U : 2U), x, y);
    int r = 6 + (int)((t * 105U) >> 6);
    g_color(t < 4U ? 5U : m->late ? 7U : 8U + 4U * k);
    sc_ring(x, y, 1, 5, (r * 29) >> 6, r);
    uint8_t a = (uint8_t)(m->f_fire * 37U);
    for (unsigned i = 0; i < 6; i++, a = (uint8_t)(a + 43U)) {
        int c = icos(a), s = isin(a), r1 = r + 3 + (int)(i & 3U) * 2;
        int ax = x + (int)(muls16((int16_t)c, (int16_t)(r1 - 5)) >> 15), ay = y + (int)(muls16((int16_t)s, (int16_t)(r1 - 5)) >> 15);
        int bx = x + (int)(muls16((int16_t)c, (int16_t)r1) >> 15), by = y + (int)(muls16((int16_t)s, (int16_t)r1) >> 15);
        g_line(ax, ay, bx, by);
    }
    sc_acc(x - r - 10, y - r - 10, x + r + 10, y + r + 10);
    sc_acc_end();
}

static void r1_verdict(void)
{
    if (!s_jk)
        return;
    unsigned k = s_jside, t = (uint16_t)(sc_fr - s_jf);
    const uint8_t *q = r1_man[(unsigned)s_m[k].tz >> 3];
    int x = k ? 128 + q[0] - 6 : 128 - q[0] + 6, y = q[1] - 42 - (int)(t >> 1);
    int w = s_jk == 3U ? 34 : 18;
    if (x < w)
        x = w;
    if (x > 254 - w)
        x = 254 - w;
    sc_put(s_jk == 1U ? R1_GOOD : s_jk == 2U ? R1_LATE : R1_MISS, x, y);
}

static void r1_needlef(unsigned k)
{
    const uint8_t *q = r1_needle[s_lv[k] >> 3];
    int x = k ? 184 : 8;
    g_color(6);
    g_line(x + q[0], q[1], x + q[2], q[3]);
    g_line(x + q[0] + 1, q[1], x + q[2] + 1, q[3]);
    int l = q[0] < q[2] ? q[0] : q[2], r = q[0] < q[2] ? q[2] : q[0];
    sc_dirty(x + l, q[3], x + r + 1, q[1]);
}

static int r1_unit(void)
{
    switch (sc_u) {
    case 0:                             /* 近い小節の窓：いまの小節の縁と再生の線 */
        sc_cy1 = R1_PY;
        if (D.run) {
            int x = R1_WX((unsigned)v_bar & 7U) + 2;
            int px = x + 2 + (int)(game_phase() >> 10);
            g_color(7);
            g_box(x, R1_WY, x + 27, R1_WY + 23);
            g_color(5);
            g_line(px, R1_WY + 1, px, R1_WY + 23);
            sc_dirty(x, R1_WY, x + 27, R1_WY + 23);
        }
        sc_u++;
        break;
    case 1:
        for (unsigned i = 0; i < s_nb; i++)
            r1_shadow(s_bo[i]);
        sc_u++;
        break;
    case 2:                             /* 奥の人物から */
        r1_manf(s_m[0].z >= s_m[1].z ? sc_i : sc_i ^ 1U);
        if (++sc_i >= 2U)
            sc_i = 0, sc_u++;
        break;
    case 3:
        if (sc_i < s_nb)
            r1_ballf(s_bo[sc_i++]);
        else
            sc_i = 0, sc_u++;
        break;
    case 4:
        r1_flash(sc_i++);
        if (sc_i >= 2U)
            sc_i = 0, sc_u++;
        break;
    case 5:
        r1_verdict();
        sc_cy1 = 192;
        sc_u++;
        break;
    case 6:
        r1_needlef(sc_i++);
        if (sc_i >= 2U)
            sc_i = 0, sc_u++;
        break;
    default:
        return 0;
    }
    return 1;
}

static void r1_table(uint16_t *top)
{
    int gl = -1;
    for (unsigned k = 0; k < 2; k++)
        if (s_m[k].hurt && (uint16_t)((uint16_t)bios_frame - s_m[k].f_hurt) < 18U)
            gl = (int)k;
    const struct sctab *t = gl >= 0 ? &r1_tabg : &r1_tab;
    for (unsigned i = 0; i < 16; i++)
        top[i] = t->top[i];
    sc_seat_top(top);
    uint16_t *d = sc_tab(t);
    if (!d)
        return;
    uint8_t *tag = sc_tag;
    unsigned ph = ((unsigned)bios_frame >> 3) & 15U, lv = sc_bt >> 1;
    if (lv > 3U)
        lv = 3;
    if (tag[0] != ph) {                 /* 池の揺れ */
        const uint16_t *ip = gl >= 0 ? r1_tabg_pool : r1_tab_pool, *pc = r1_pool[ph];
        tag[0] = (uint8_t)ph;
        for (unsigned i = 0; i < R1_NROW; i++)
            d[ip[i]] = pc[i];
    }
    if (tag[1] != lv) {                 /* 拍で光る升と灯 */
        const uint16_t *ic = gl >= 0 ? r1_tabg_cell : r1_tab_cell, *cc = r1_cell[lv];
        tag[1] = (uint8_t)lv;
        for (unsigned i = 0; i < R1_NROW; i++)
            d[ic[i]] = cc[i];
        d[(gl >= 0 ? r1_tabg_lamp : r1_tab_lamp)[0]] = lv >= 2U ? 0xFB5 : 0x953;
    }
    if (gl >= 0) {                      /* 外した席の行の色を乱す */
        const uint16_t *c = sc_seat[D.seat[gl] & 3U];
        int y1 = r1_man[(unsigned)s_m[gl].tz >> 3][1], y0 = y1 - 42;
        static const uint16_t *const g[3] = {r1_tabg_gl0, r1_tabg_gl1, r1_tabg_gl2};
        for (unsigned j = 0; j <= R1_NROW; j++) {
            int y = R1_ROW0 + 6 * (int)j;
            int bad = j < R1_NROW && y + 5 >= y0 && y < y1 && (rnd16() & 1U);
            for (unsigned k = 0; k < 3; k++) {
                unsigned at = g[k][j];
                d[at - 1U] = (uint16_t)((8U + 4U * (unsigned)gl + k) * 2U);
                d[at] = bad ? (uint16_t)(rnd16() & 0xFFFU) : c[k];
            }
        }
    }
}

const struct scene sc_rally = {r1_load, r1_spr, R1_NLOAD, 20, 48, r1_fresh, 0, r1_begin, r1_unit, r1_table, r1_note, r1_inval};
