/* sc_range.c：6 章の場面「荒れ地を飛ぶ × 周波数の山並み」（README.md §06「場面」、DR-029）。共通の仕組みは scene.h。
 *
 * 横が音の高さ（50 Hz〜10 kHz）、奥から手前が時間の、音の山並みの上を 2 機が飛ぶ。1 ステップごとに、いま鳴っている音の
 * 帯の高い所が地平で山になり、1 小節（奥行き 120）かけて手前へ流れてくる。前の機械（呼ぶ席）が打った音の山には頂に怪物が
 * 乗り、手前の機械（返す席）が 1 小節あとの同じ所で打つと砕ける。外すと怪物が機械に当たる。掛け合いの終わりの半拍で、
 * 前と後ろが入れ替わる。下の目盛りはいまの音の 32 本の帯、月は 2 つの席の音を斜めの 2 つの軸にした計り。
 *
 * 描き方：地面の所（行 62〜165）は 1 枚ごとに地の写しから全部写し（f6_early）、山と怪物と機械を遠い順に置く。山は大きさ
 * 9 つの絵で、遠さと音の大きさのどちらも小さい絵を選ぶことで見せる。置く所は曲の位置で引く表（scene_range.py）。地面の
 * 縞は色の表の割込みの行で流す。機械の絵の色は番号 8〜10 が手前の席、12〜14 が奥の席（入れ替わる所で色の側を替える）。 */
#include "scene.h"

#define NEARY    162                    /* 手前の地面の行 */
#define HITY     100                    /* 手前に届いた怪物の真ん中の行 */
#define ARRIVE   240                    /* 山が手前に届く（奥行き 0.5 の数） */
#define GONEQ    267
#define NROW     16U                    /* 山の列：掛け合いの 16 ステップ */
#define EXQ      480                    /* 掛け合い 1 つの奥行き */
#define MTMAX    8U                     /* いちばん小さい山 */
#define LN       24U                    /* 月の線の点 */
#define NCOL     32U
#define COLH     13U

enum { C_NONE, C_FLY, C_HIT };
struct f6row {
    uint8_t on, st, type, got;          /* 流れている、怪物、音の種類、脇の山を決めた */
    uint8_t band[2], add[2];            /* 脇の山 2 つ：帯と、小さくする段（0xFF はなし） */
};
struct f6man {
    int16_t x, tx, vx;                  /* 横の位置：手前にいるときの真ん中からの画素×16 */
    uint16_t f_fire, f_hurt;
    uint8_t fire, hurt;
};
static struct f6row f6_r[NROW];
static struct f6man f6_m[2];            /* 左の席、右の席 */
static const int16_t f6_lane[4] = {-88 * 16, -29 * 16, 88 * 16, 29 * 16};     /* 種類 1〜4 の山の所（低い、中低、高い、中高） */
static uint16_t f6_s;                   /* 掛け合いの頭から進んだ奥行き（0.5 の数。1 小節 240） */
static uint16_t f6_ex;
static uint8_t f6_n;                    /* いちばん新しい列 */
static uint8_t f6_vd[SLOTS];
static uint8_t f6_i;                    /* 入れ替わりの道（0〜32） */
static uint8_t f6_drawn;                /* 描いた機械（1 前、2 後ろ） */
static uint8_t f6_jk;                   /* 判定の字：1 GOOD、2 LATE、3 MISS */
static uint16_t f6_jf;
static int16_t f6_jx;
static uint8_t f6_hon, f6_lon, f6_low;  /* 砕いた星と輪、打った光、低い音の光 */
static uint16_t f6_hf, f6_lf, f6_wf;
static int16_t f6_hx;
static uint8_t f6_b[18];                /* 帯の高さ（見える音の行。[16] はいつも 0） */
static uint8_t f6_top[16];              /* この列の間のいちばん高い所 */
static uint8_t f6_half, f6_gen, f6_own; /* 次に読む半分、聞いた便りの番号、自分の音の高さ */
static uint8_t f6_all;                  /* 音が立った：下の柱を全部進める */
static int16_t f6_r0, f6_r1;            /* 地の写しが ROM の絵に戻った行（f6_r1 は含まない） */
static struct {
    uint8_t seat[2], face[2];
    uint8_t txt, beat, pk, pkt;
    uint16_t bar;
    uint8_t col[NCOL];
} f6_h;                                 /* 地の写しに描いてある上の帯と、下の帯の柱 */

static void f6_fresh(void)
{
    for (unsigned i = 0; i < NROW; i++)
        f6_r[i].on = 0;
    for (unsigned s = 0; s < SLOTS; s++)
        f6_vd[s] = 0;
    for (unsigned k = 0; k < 2; k++) {
        f6_m[k].x = f6_m[k].tx = 0;
        f6_m[k].vx = 0;
        f6_m[k].fire = f6_m[k].hurt = 0;
    }
    for (unsigned b = 0; b < 16; b++)
        f6_b[b] = f6_top[b] = 0;
    f6_ex = 0xFFFF;
    f6_s = 0;
    f6_n = 0xFF;
    f6_i = f6_jk = f6_hon = f6_lon = f6_low = 0;
}

static void f6_inval(unsigned y0, unsigned y1)
{
    if (y1 == 0) {                      /* 字だけ */
        f6_h.txt = 1;
        return;
    }
    if ((int)y0 < f6_r0)
        f6_r0 = (int16_t)y0;
    if ((int)y1 > f6_r1)
        f6_r1 = (int16_t)y1;
}

/* ---------------------------------------------------------------- 打 */

static void f6_break(struct f6row *r)
{
    r->st = C_HIT;
    f6_hon = 1;
    f6_hf = (uint16_t)bios_frame;
    f6_hx = (int16_t)(128 + (f6_lane[(r->type - 1U) & 3U] >> 4));
}

static void f6_note(unsigned seat, unsigned type, unsigned sour)
{
    if (type < 1 || type > 4)
        return;
    unsigned k = sc_side(seat), slot = ((v_clk * 683U) >> 13) & 7U;
    unsigned ans = (unsigned)v_bar & 1U;
    f6_m[k].fire = 1;
    f6_m[k].f_fire = (uint16_t)bios_frame;
    if (type == 1U) {                   /* 低い音で地面が光る */
        f6_low = 1;
        f6_wf = (uint16_t)bios_frame;
    }
    if (ans && !sour && f6_r[slot].st == C_FLY && f6_r[slot].type == type)
        f6_break(&f6_r[slot]);
}

/* ---------------------------------------------------------------- 音の帯 */

/* 帯の半分の今の高さ（自分の音と聞いた音の高い方）。音が立ったら 1 枚で全部 */
static void f6_bands(void)
{
    uint8_t gt[16], gk[16];
    unsigned h = f6_half, own = snd_bands(f6_b, h), heard = snd_ghost(gt, gk, h);
    unsigned both = own > f6_own + 2U || v_snd_gen != f6_gen;
    f6_all = (uint8_t)both;
    f6_half = (uint8_t)(h ^ 1U);
    f6_own = (uint8_t)own;
    f6_gen = v_snd_gen;
    for (unsigned r = 0;; r++) {
        for (unsigned b = h; b < 16; b += 2) {
            if (heard && gt[b] > f6_b[b])
                f6_b[b] = gt[b];
            if (f6_b[b] > f6_top[b])
                f6_top[b] = f6_b[b];
        }
        if (!both || r)
            return;
        h ^= 1U;
        snd_bands(f6_b, h);
        heard = snd_ghost(gt, gk, h);
    }
}

/* 列 r の脇の山：この列の間に高かった帯を 2 つ（呼んだ山と、お互いの近くは避ける） */
static void f6_sides(struct f6row *r)
{
    static const uint8_t at[4] = {2, 6, 13, 9};
    int ban = r->st != C_NONE ? at[(r->type - 1U) & 3U] : 99, ban2 = 99;
    for (unsigned k = 0; k < 2; k++) {
        unsigned best = 4, bi = 99;
        for (int b = 0; b < 16; b++) {
            int d = b - ban, e = b - ban2;
            if ((unsigned)(d + 2) < 5U || (unsigned)(e + 3) < 7U)
                continue;
            if (f6_top[b] > best) {
                best = f6_top[b];
                bi = (unsigned)b;
            }
        }
        r->band[k] = (uint8_t)bi;
        r->add[k] = bi == 99U ? 0xFFU : best >= 25U ? 1U : best >= 14U ? 2U : 3U;
        ban2 = (int)bi;
        if (bi == 99U)
            ban2 = 99;
    }
    for (unsigned b = 0; b < 16; b++)
        f6_top[b] = f6_b[b];
    r->got = 1;
}

/* ---------------------------------------------------------------- 上の帯と下の柱（地の写し） */

#define HIT(a, b) (f6_r1 > (int)(a) && f6_r0 <= (int)(b))

/* 上の帯の白い字：字の型から写す（x は 4 の倍数） */
static void f6_num(int x, const char *s, int n)
{
    g_text(BG, x, 4, s);
    sc_dirty2(x, 4, x + 8 * n - 1, 11);
}

static void f6_hud(void)
{
    unsigned all = f6_h.txt || HIT(0, 14);
    for (unsigned k = 0; k < 2; k++) {
        const struct f6man *m = &f6_m[k];
        if (all || f6_h.seat[k] != D.seat[k]) {
            char u[3] = {'U', (char)('1' + D.seat[k]), 0};
            f6_h.seat[k] = D.seat[k];
            sc_str(k ? 218 : 22, 4, u, 9U + 4U * k, 0);
        }
        unsigned f = sc_face(m->hurt, m->fire, m->f_fire, (f6_jk == 1U || f6_jk == 2U) && k != D.call);
        if (all || f6_h.face[k] != f) {
            f6_h.face[k] = (uint8_t)f;
            sc_put_bg((k ? F6_FACE1OK : F6_FACE0OK) + f, k ? 236 : 4, 1);
        }
    }
    unsigned bar = v_bar >= 0 ? (unsigned)v_bar + 1U : 0U;
    if (bar > 999U)
        bar -= divu16(bar, 1000) * 1000U;
    if (all || f6_h.bar != bar) {
        char d[4];
        f6_h.bar = (uint16_t)bar;
        sc_num3(d, bar);
        f6_num(172, d, 3);
    }
    if (all || f6_h.beat != D.beat) {
        char d[2] = {D.beat < 4U ? (char)('1' + D.beat) : ' ', 0};
        f6_h.beat = D.beat;
        f6_num(204, d, 1);
    }
    /* いちばん高い帯の音の高さ：読めるように、間をあけて替える */
    f6_h.pkt = (uint8_t)(f6_h.pkt > sc_dt ? f6_h.pkt - sc_dt : 0);
    if (f6_h.pkt && !all)
        return;
    unsigned best = 2, pk = 99;
    for (unsigned b = 0; b < 16; b++)
        if (f6_b[b] > best) {
            best = f6_b[b];
            pk = b;
        }
    if (pk == 99U)                      /* 静かな間は前の数字のまま */
        pk = f6_h.pk;
    if (all || pk != f6_h.pk) {
        char d[5] = {' ', ' ', ' ', '0', 0};
        f6_h.pk = (uint8_t)pk;
        f6_h.pkt = 8;
        if (pk < 16U) {
            unsigned v = f6_hz[pk];
            for (int i = 3; i >= 0; i--) {
                unsigned q = divu16(v, 10);
                d[i] = v || i == 3 ? (char)('0' + (v - q * 10U)) : ' ';
                v = q;
            }
        }
        f6_num(104, d, 4);
    }
}

/* いまの音の 32 本の柱：帯 b の柱は 2b と、隣の帯との間の 2b＋1。替わった柱だけ、棒の絵を高さのぶんずらして写す。
 * 音が立ったときは全部、ほかは 1 枚に左右の半分ずつ */
static void f6_spec(void)
{
    static const uint8_t hm[29] = {0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13, 13, 13};
    static uint8_t side;
    unsigned b = 0, e = 16, img = f6_spr[F6_COL].img, at = BG + (F6_DASH + 1U) * MW;
    int lo = 99, hi = 0;
    if (HIT(F6_DASH + 1, F6_DASH + 14)) {
        for (unsigned n = 0; n < NCOL; n++)
            f6_h.col[n] = 0xFF;
    } else if (!f6_all) {
        side ^= 8U;
        b = side;
        e = b + 8U;
    }
    uint16_t *p = g_room(9U * NCOL);
    const uint8_t *v = f6_b + b;
    uint8_t *c = f6_h.col + 2U * b;
    unsigned h = hm[*v > 28U ? 28U : *v];
    at += 4U * b;
    for (int n = (int)(2U * b); n < (int)(2U * e); n += 2) {
        v++;
        unsigned h1 = hm[*v > 28U ? 28U : *v], q = h;
        for (unsigned k = 0; k < 2; k++, c++, at += 2U) {
            if (*c != q) {
                uint16_t a = (uint16_t)(img + (q << 6));
                *c = (uint8_t)q;
                *p++ = ACRTC_WPR | ACRTC_P_RWPH;
                *p++ = (uint16_t)(0x4000U | at >> 12);
                *p++ = ACRTC_WPR | ACRTC_P_RWPL;
                *p++ = (uint16_t)(at << 4);
                *p++ = ACRTC_CPY | 0x0100U;
                *p++ = (uint16_t)(a >> 12);
                *p++ = (uint16_t)(a << 4);
                *p++ = 1;
                *p++ = (uint16_t)-13;
                if (n < lo)
                    lo = n;
                hi = n;
            }
            q = (h + h1) >> 1;
        }
        h = h1;
    }
    g_end(p);
    if (lo < 99)
        sc_dirty2(8 * lo, F6_DASH + 1, 8 * hi + 15, F6_DASH + 14);
}

/* ---------------------------------------------------------------- 1 枚の頭 */

static void f6_early(void)
{
    g_copy_rect(sc_pg + F6_TOP * MW, BG + F6_TOP * MW, MW, F6_DASH - F6_TOP);
}

static void f6_events(void)
{
    if (D.ex != f6_ex) {
        f6_ex = D.ex;
        for (unsigned s = 0; s < SLOTS; s++)
            f6_vd[s] = 0;
    }
    if (!D.run)
        return;
    unsigned n = divu16(f6_s, 30);
    if (n > NROW - 1U)
        n = NROW - 1U;
    if (n != f6_n) {                    /* 新しい列。前の列が音を読む前に終わっていたら、いま決める */
        if (f6_n < NROW && f6_r[f6_n].on && !f6_r[f6_n].got)
            f6_sides(&f6_r[f6_n]);
        f6_n = (uint8_t)n;
        f6_r[n].on = 1;
        f6_r[n].st = C_NONE;
        f6_r[n].got = 0;
    }
    unsigned r = D.call ^ 1U;
    for (unsigned s = 0; s < SLOTS; s++) {
        struct f6row *c = &f6_r[s];
        unsigned t = sc_gv.a[s];
        if (c->on && c->st == C_NONE && t >= 1U && t <= 4U && (int)f6_s >= 30 * (int)s && (int)f6_s < 30 * (int)s + ARRIVE) {
            c->st = C_FLY;
            c->type = (uint8_t)t;
            if (!D.ans) {
                f6_lon = 1;
                f6_lf = sc_fr;
            }
        }
        unsigned v = sc_gv.verdict[s];
        if (v == f6_vd[s] || !D.ans)
            continue;
        f6_vd[s] = (uint8_t)v;
        if (v == J_GOOD || v == J_LATE) {
            if (c->st == C_FLY)
                f6_break(c);
            f6_jk = v == J_GOOD ? 1U : 2U;
        } else if (v == J_MISS) {
            f6_jk = 3;
            f6_m[r].hurt = 1;
            f6_m[r].f_hurt = sc_fr;
        } else {
            continue;
        }
        f6_jf = sc_fr;
        f6_jx = (int16_t)(128 + (f6_m[r].x >> 4));
    }
    struct f6row *w = &f6_r[f6_n];
    if (!w->got && (int)f6_s - 30 * (int)f6_n >= 8)
        f6_sides(w);
}

static void f6_people(void)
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
    f6_i = (uint8_t)i;
    if (D.run) {
        /* 返す人：次に届く怪物が背に隠れない所で待ち、1 ステップ前にその山へ */
        static const int16_t wait[4] = {44 * 16, 44 * 16, -44 * 16, -44 * 16};
        unsigned got = 0;
        for (unsigned s = 0; s < SLOTS; s++) {
            int q = (int)f6_s - 30 * (int)s;
            if (f6_r[s].on && f6_r[s].st == C_FLY && q >= 0 && q < ARRIVE + 5) {
                f6_m[r].tx = (q > ARRIVE - 32 ? f6_lane : wait)[f6_r[s].type - 1U];
                got = 1;
                break;
            }
        }
        if (!got && D.ans && D.p >= 2 * BARQ - 2 * SLOTQ) {     /* 次は呼ぶ人：頭の音の所へ */
            unsigned t = game_call_at(v_bar + 1, 0);
            if (t)
                f6_m[r].tx = f6_lane[(t - 1U) & 3U];
            f6_m[c].tx = 0;
        } else if (!D.ans) {            /* 呼ぶ人：型の表の次の音へ先回り */
            unsigned from = divu16((uint32_t)D.p + SLOTQ + SLOTQ / 4, SLOTQ);
            unsigned t = from < SLOTS ? game_call_at(v_bar, from) : 0U;
            if (t)
                f6_m[c].tx = f6_lane[(t - 1U) & 3U];
        }
    }
    for (unsigned k = 0; k < 2; k++) {
        struct f6man *m = &f6_m[k];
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

static void f6_begin(void)
{
    g_page(BG);
    sc_cy0 = 0;
    sc_cy1 = 192;
    if (D.run)
        f6_s = (uint16_t)(mulu16((uint16_t)D.p, 5) >> 9);
    f6_bands();
    f6_events();
    f6_people();
    f6_hud();
    f6_spec();
    f6_h.txt = 0;
    f6_r0 = 999;
    f6_r1 = 0;
    if (f6_jk && (uint16_t)(sc_fr - f6_jf) >= 26U)
        f6_jk = 0;
    if (f6_hon && (uint16_t)(sc_fr - f6_hf) >= 20U)
        f6_hon = 0;
    if (f6_lon && (uint16_t)(sc_fr - f6_lf) >= 6U)
        f6_lon = 0;
    if (f6_low && (uint16_t)(sc_fr - f6_wf) >= 12U)
        f6_low = 0;
    unsigned c = D.seat[D.call] & 3U, r = D.seat[D.call ^ 1U] & 3U;
    sc_tp[sc_pi].ph = (uint8_t)(f6_s - mulu16(divu16(f6_s, 30), 30));
    sc_tp[sc_pi].seats = (uint8_t)(f6_i > 16U ? c | r << 2 : r | c << 2);
    f6_drawn = 0;
    g_page(sc_pg);
    sc_cy0 = F6_TOP;
    sc_cy1 = F6_DASH;
}

/* ---------------------------------------------------------------- 頁に描く */

/* 月の中：右上がりの軸が自分の音、右下がりの軸が聞いた音。線は 1 枚おきに組む（組むのは掛け算が多い） */
static void f6_moon(void)
{
    static uint16_t w[3U + 2U * LN];
    static uint8_t odd;
    odd ^= 1U;
    if (odd && !w[0])
        return;
    if (!odd) {
        int8_t a[LN] = {0}, b[LN] = {0};
        unsigned la = scope_level(0), lb = scope_level(1);
        int fa = la < 12U || scope_sample(0, a, LN, la < 64U ? 31U : divu16(2020, (uint16_t)la));
        int fb = lb < 12U || scope_sample(1, b, LN, lb < 64U ? 31U : divu16(2020, (uint16_t)lb));
        w[0] = 0;
        if (fa && fb)
            return;
        uint16_t *p = w;
        *p++ = ACRTC_AMOVE;
        for (unsigned i = 0; i < LN; i++) {
            int u = a[i], v = b[i];     /* どちらも ±8（音がなければ 0 が入っている） */
            *p++ = (uint16_t)(F6_MX + u + v);
            *p++ = (uint16_t)(u - v - F6_MY);
            if (i == 0) {
                *p++ = ACRTC_APLL | G_AM;
                *p++ = LN - 1U;
            }
        }
    }
    g_color(5);
    uint16_t *q = g_room(3U + 2U * LN);
    for (unsigned i = 0; i < 3U + 2U * LN; i++)
        q[i] = w[i];
    g_end(q + 3U + 2U * LN);
    sc_dirty(F6_MX - 18, F6_MY - 18, F6_MX + 18, F6_MY + 18);
}

/* sc_at と同じことを、列 p に続けて書く（上には はみ出さない物だけ）。戻りは次に書く所 */
static uint16_t *f6_emit(uint16_t *p, unsigned id, int x, int y)
{
    const struct spr *s = &f6_spr[id];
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
    if (y + h > F6_DASH)
        h = F6_DASH - y;
    if (w <= 0 || h <= 0)
        return p;
    uint16_t dst = (uint16_t)(sc_pg + ((unsigned)y << 6) + (unsigned)wx), a = (uint16_t)(s->msk + skip);
    uint16_t dh = (uint16_t)(0x4000U | dst >> 12), dl = (uint16_t)(dst << 4), ax = (uint16_t)(w - 1), ay = (uint16_t)(1 - h);
    *p++ = ACRTC_WPR | ACRTC_P_RWPH;
    *p++ = dh;
    *p++ = ACRTC_WPR | ACRTC_P_RWPL;
    *p++ = dl;
    *p++ = ACRTC_SCPY | 0x0100U | ACRTC_OPM_AND;
    *p++ = (uint16_t)(a >> 12);
    *p++ = (uint16_t)(a << 4);
    *p++ = ax;
    *p++ = ay;
    a = (uint16_t)(s->img + skip);
    *p++ = ACRTC_WPR | ACRTC_P_RWPH;
    *p++ = dh;
    *p++ = ACRTC_WPR | ACRTC_P_RWPL;
    *p++ = dl;
    *p++ = ACRTC_SCPY | 0x0100U | ACRTC_OPM_OR;
    *p++ = (uint16_t)(a >> 12);
    *p++ = (uint16_t)(a << 4);
    *p++ = ax;
    *p++ = ay;
    return p;
}

/* 列 1 つ：脇の山 2 つ、呼んだ山、頂の怪物 */
static void f6_rowf(const struct f6row *r, unsigned q)
{
    const uint8_t *e = f6_row[q];
    unsigned m = e[1];
    int16_t px = (int16_t)f6_px[q];
    uint16_t *p = g_room(18U * 4U);
    if (r->got)
        for (unsigned k = 0; k < 2; k++) {
            if (r->add[k] > 8U)
                continue;
            unsigned j = m + r->add[k];
            if (j > MTMAX)              /* 遠くの小さい音は、近づいてから見える */
                continue;
            p = f6_emit(p, F6_MT0 + j, 128 + (int)(muls16((int16_t)(2 * r->band[k] - 15), px) >> 6), e[0]);
        }
    if (r->st != C_NONE) {
        int x = 128 + (int)(muls16((int16_t)(f6_lane[(r->type - 1U) & 3U] >> 3), px) >> 10);
        p = f6_emit(p, F6_MT0 + m, x, e[0]);
        if (r->st == C_FLY)
            p = f6_emit(p, F6_MON0 + e[2], x, (int)e[0] - (int)e[3] + 3 + (((sc_fr >> 3) + r->type) & 1U ? 1 : 0));
    }
    g_end(p);
}

/* 機械と乗り手。i は入れ替わりの道の上の所（0 手前、32 奥） */
static void f6_ride(unsigned k, unsigned i, int side)
{
    const struct f6man *m = &f6_m[k];
    const uint8_t *q = f6_path[i];
    int x = 128 + (int)(muls16(m->x, q[1]) >> 12) + (side ? -(int)q[3] : (int)q[3]), y = q[2];
    if (q[0]) {
        sc_at(sc_pg, F6_PASS0 + q[0] - 1U, x, y);
        if (k == D.call && f6_lon && !f6_i)     /* 打った光 */
            sc_at(sc_pg, F6_STAR2, x, y - 6);
        return;
    }
    unsigned roll = 0, pose = m->fire ? 1U : 0U;
    int lim = (int)sc_dt * 20;
    if (m->hurt) {                      /* 外した：左右に振れて沈む */
        unsigned t = (uint16_t)(sc_fr - m->f_hurt);
        roll = 1U + ((t >> 2) & 1U);
        x += isin((uint8_t)(t * 28U)) >> (12 + (t >> 3));
        y += t < 13U ? (int)(t >> 1) : (int)((26U - t) >> 1);
        pose = 2;
    } else if (m->vx < -lim) {
        roll = 1;
    } else if (m->vx > lim) {
        roll = 2;
    }
    x = (x + 2) & ~3;                   /* 機械と乗り手がずれないように、先に語の境へ */
    y += isin((uint8_t)(sc_fr * 3U)) >> 13;
    sc_at(sc_pg, F6_CAR0 + roll, x, y);
    if (!roll) {                        /* 噴射の炎 */
        int f = 3 + (int)(sc_fr & 3U) * 2;
        g_color(7);
        g_rect(x - 25, y - 11, x - 21, y - 11 + f);
        g_rect(x + 21, y - 11, x + 25, y - 11 + f);
        g_color(5);
        g_rect(x - 24, y - 13, x - 22, y - 12 + (f >> 1));
        g_rect(x + 22, y - 13, x + 24, y - 12 + (f >> 1));
    }
    sc_at(sc_pg, F6_RIDER0 + pose, x, y);
}

/* 砕いた星と輪、飛ぶかけら、判定の字 */
static void f6_effects(void)
{
    if (f6_hon) {
        unsigned t = (uint16_t)(sc_fr - f6_hf);
        if (t > 0x8000U)
            t = 0;
        for (unsigned i = 0; i < 2; i++) {
            int u = (int)t - 4 * (int)i;
            if (u < 0 || u > 14)
                continue;
            int rx = 14 + 3 * u;
            if (HITY - ((rx * 5) >> 3) <= F6_TOP)
                continue;
            g_color(i ? 7U : u < 6 ? 5U : 12U);
            sc_ring(f6_hx, HITY, 41, 16, rx, (rx * 5) >> 3);
        }
        if (t < 9U)
            sc_at(sc_pg, t < 3U ? F6_STAR0 : t < 6U ? F6_STAR1 : F6_STAR2, f6_hx, HITY);
        int g = (int)((t * t) >> 3), h = (int)(t * 3U), y = HITY - 2 * (int)t + g;    /* かけら 6 つ */
        sc_at(sc_pg, F6_BIT0, f6_hx - h, y);
        sc_at(sc_pg, F6_BIT1, f6_hx + h, y);
        sc_at(sc_pg, F6_BIT2, f6_hx - (h >> 1), y - (int)t);
        sc_at(sc_pg, F6_BIT0, f6_hx + (h >> 1), y - (int)t);
        sc_at(sc_pg, F6_BIT1, f6_hx - (h >> 1), y + 8 + (int)t);
        sc_at(sc_pg, F6_BIT2, f6_hx + (h >> 1), y + 8 + (int)t);
    }
    if (f6_jk) {
        int t = (int)(uint16_t)(sc_fr - f6_jf), x = f6_jx + (f6_jx < 128 ? 40 : -40);
        sc_at(sc_pg, f6_jk == 1U ? F6_GOOD : f6_jk == 2U ? F6_LATE : F6_MISS, x, 92 - (t >> 1));
    }
}

/* 遠い順：列の間に、その奥行きの機械をはさむ */
static int f6_scene(void)
{
    unsigned n = f6_n < NROW ? f6_n : 0U, k = sc_i, next = 999, who = 0;
    unsigned q = k < 9U ? (unsigned)((int)f6_s - 30 * (int)n) + 30U * k : 999U;
    for (unsigned j = 0; j < 2; j++) {  /* まだ描いていない機械の、遠い方（0 は呼ぶ人、1 は返す人） */
        unsigned d = f6_pathq[j ? f6_i : 32U - f6_i];
        if (!(f6_drawn >> j & 1U) && d < next) {
            next = d;
            who = j;
        }
    }
    if (next < q) {
        f6_drawn |= (uint8_t)(1U << who);
        f6_ride(who ? D.call ^ 1U : D.call, who ? f6_i : 32U - f6_i, !who);
        return 1;
    }
    if (k >= 9U)
        return 0;
    for (unsigned j = k < 4U ? 3U : 2U; j; j--) {   /* 遠い列は小さいので 3 つ、近い列は 2 つずつ */
        const struct f6row *r = &f6_r[(n - k) & (NROW - 1U)];
        if (r->on && q <= GONEQ)
            f6_rowf(r, q);
        k++;
        q += 30U;
        if (k >= 9U || q > next)
            break;
    }
    sc_i = (uint8_t)k;
    return 1;
}

static int f6_unit(void)
{
    switch (sc_u) {
    case 0:
        f6_moon();
        sc_u++;
        break;
    case 1:
        if (!f6_scene())
            sc_i = 0, sc_u++;
        break;
    case 2:
        f6_effects();
        sc_u++;
        break;
    default:
        return 0;
    }
    return 1;
}

/* ---------------------------------------------------------------- 色の表 */

static void f6_table(uint16_t *top)
{
    unsigned fr = (uint16_t)bios_frame;
    for (unsigned i = 0; i < 16; i++)
        top[i] = f6_tab.top[i];
    sc_seat_top(top);
    uint16_t *d = sc_tab(&f6_tab);
    if (!d)
        return;
    uint8_t *tag = sc_tag;
    unsigned seats = sc_tv.seats, ph = sc_tv.ph;      /* 席は手前・奥 */
    if (tag[1] != seats) {
        const uint16_t *a = sc_seat[seats & 3U], *b = sc_seat[seats >> 2 & 3U];
        tag[1] = (uint8_t)seats;
        for (unsigned i = 0; i < 3; i++) {
            d[f6_tab_seat[i]] = a[i];
            d[f6_tab_seat[3 + i]] = b[i];
        }
    }
    const struct f6man *m = &f6_m[D.call ^ 1U];
    if (m->hurt && f6_i < 16U && (uint16_t)(fr - m->f_hurt) < 12U && (fr & 2U)) {   /* 当たった機械の色が乱れる */
        d[f6_tab_seat[1]] = (uint16_t)(rnd16() & 0xFFFU);
        tag[1] = 0xFF;
    }
    unsigned t = (uint16_t)(fr - f6_wf), hot = !f6_low || t >= 10U ? 0U : t < 5U ? 2U : 1U;
    if (tag[0] != ph || tag[2] != hot) {        /* 流れる縞。低い音で光る */
        const uint16_t *s = f6_stripe[hot][ph];
        uint16_t *q = d + F6_SAT;
        for (unsigned i = F6_SN; i; i--)
            *q++ = *s++;
        tag[0] = (uint8_t)ph;
        tag[2] = (uint8_t)hot;
    }
    unsigned lit = sc_bt > 3U;
    if (tag[3] != lit) {                /* 月と目盛りの縁が拍で光る */
        tag[3] = (uint8_t)lit;
        d[f6_tab_moon[0]] = lit ? 0xBFFU : 0x5BBU;
        d[f6_tab_rim[0]] = lit ? 0xEDFU : 0x99BU;
    }
}

const struct scene sc_range = {f6_load, f6_spr, F6_NLOAD, 0, 0, f6_fresh, f6_early, f6_begin, f6_unit, f6_table, f6_note, f6_inval};
