/* raster.c：ラスタのパレット（README.md §06）。
 *
 * 16 色のパレットを、HBlank の割込みで段ごと・行ごとに替える。同じ番号が段ごとに別の色になり、同じ番号の
 * 一色の画素も、行ごとに色を替えれば縦の階調になる（描き直さない。1 フレームに 16 色を大きく超える色が出る）：
 *   - 上の帯（VBlank のフックで 16 色、あと 5 行ごとに地）：自分の席の陰から黒へ下る地の階調、便りの灯。
 *   - 番の札とスコープの段（6 行ごと）：札の地の艶（上が明るく下が暗い）と、地の暗い階調。札の明るさと光は
 *     番と判定で替わる。スコープの 3 本の線（いちばん新しい線を明るく、古い線を暗く。毎フレーム回すだけで残光）。
 *   - 見出しの帯（3〜4 行ごと）：呼ぶ席・返す席の色の帯。上の縁が明るい。小節の頭で白く光って戻る。
 *   - 格子の段（呼び・返しの 4 段ずつ）：打った升と空の升の上半分を明るく、下半分を暗く（艶）。打った升の色は、
 *     その格子の席の色を段ごとに明るさを変えたもの。打つとその段が光って戻る。8〜15 は、再生の線（グラフィック
 *     カーソル。番号を $F と XOR）が升に重なったときの色。
 *   - 見える音の段（3 行ごと）：帯の柱（一色）を、下の席の陰から体の色、差し色、上の端は白へ。席の計り（8〜11）
 *     は席ごとの色の階調で、掛け合いの 2 つの席を明るく、ほかを暗く、いない席をもっと暗く。聞いたほかの席の音を
 *     重ねる色（5〜7 と 12。自分のほかの 3 つの席）は、その席の体の色を暗くしたもので、段の上と下の割込みで
 *     書く。床（地）は下ほど席の色に光り、自分が打つと明るくなる。
 *   - 下画面（便りの窓）：行ごとに字の色（色 15）を送った席の色にする。窓は縦にスクロールするので、行の境は
 *     毎フレーム動く。
 *
 * 割込みが読む表は 2 つあり、主の処理が裏の表を整え、VBlank のフックが表を替える。HBlank の割込みの入口は
 * hbl.S（表の形もそこに書いた。表の今の場所は USP に置く）。比べるラスタは替えたい行の 2 つ前（video.h）。
 * 1 回の割込みで書く色は 8 つまで（それより多いと、後ろの色が次の行の写しに間に合わない）。段の境は前と後ろに
 * 空の行を置き、色を多く書く割込みは、遅れても見えない色を後ろに置く。
 *
 * 68000 の手間：割込み 1 回は約 300 クロックと色 1 つに約 36 クロックかかるので、割込みは 1 フレームに 42 回
 * （表は 418 語）に抑える（階調の段を 3〜6 行にする）。表の形（どの行で、どの番号を）は席（自分・呼ぶ・返す・台数）が変わったとき
 * だけ組み、毎フレームは光と残光で替わった色の語だけを書き替え、下画面の行の色を足す。色は起動のときに混ぜて
 * 表にしておき、毎フレームは引くだけにする（68000 の掛け算は遅い）。
 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "video.h"
#include "vs.h"

/* 席ごとの色：体（主の色）、陰、差し色、（使わない）、（使わない）。UZDoom の対戦の舞台の人物と大きな画面の
 * 席の色に合わせる（席 0 緑、1 赤、2 青、3 黄。trials/uzdoom の fc85_versus.zs と fc85_bridge.cpp の
 * SEAT_RGB）[P] */
const uint16_t s_seat_pal[4][5] = {
    {0x2D4, 0x162, 0xFE3, 0x223, 0xFFF},
    {0xE23, 0x812, 0xFC2, 0x223, 0xFFF},
    {0x29F, 0x137, 0x2FE, 0x223, 0xFF6},
    {0xFB1, 0x940, 0xF3B, 0x223, 0x6FF},
};

#define WHITE   0xFFFU
#define BLACK   0x000U
#define DIMTXT  0x778U
#define PANEL   0x112U
#define WARN    0xF80U
#define ERRC    0xF2DU
#define NOSEAT  0x667U

/* 色の混ぜ（k は 0〜16）。68000 の掛け算は遅いので、（差×k）÷16 の表を起動のときに作って引く */
static int8_t s_lt[17][31];

static void lerp_init(void)
{
    for (int k = 0; k <= 16; k++)
        for (int d = -15; d <= 15; d++)
            s_lt[k][d + 15] = (int8_t)((d * k) >> 4);
}

uint16_t lerp12(uint16_t a, uint16_t b, int k)
{
    if (k <= 0)
        return a;
    if (k > 16)
        k = 16;
    const int8_t *t = s_lt[k] + 15;
    int ar = a >> 8, ag = (a >> 4) & 15, ab = a & 15;
    int r = ar + t[(int)(b >> 8) - ar];
    int g = ag + t[(int)((b >> 4) & 15) - ag];
    int bl = ab + t[(int)(b & 15) - ab];
    return (uint16_t)((r << 8) | (g << 4) | bl);
}

/* 明るく（k＞0、白へ）か暗く（k＜0、黒へ） */
static uint16_t shade12(uint16_t c, int k)
{
    return k >= 0 ? lerp12(c, WHITE, k) : lerp12(c, BLACK, -k);
}

/* 段の行（画面の y）。割込みはその行の色を替える */
#define HUD_E    2U                     /* 上の帯の地（5 行ごと） */
#define ST_BANDS 5U                     /* 番の札の段の階調（6 行ずつ） */
#define CAP_BANDS 3U                    /* 見出しの帯の階調 */
#define VIS_E    10U                    /* 見える音の段の割込み（VIS_Y−1 から 3 行ずつ） */
#define MTR_E0   2U                     /* 席の計りの色を書く割込み（MTR_E0〜MTR_E1） */
#define MTR_E1   7U
static const uint8_t s_cap_dy[CAP_BANDS] = {0, 3, 7};          /* 見出しの帯の頭の 1 行前から */
static const int8_t s_bprof[ST_BANDS] = {7, 3, 0, -3, -7};      /* 番の札の艶 */
static const int8_t s_capk[CAP_BANDS] = {9, 0, -9};             /* 見出しの帯：上の縁が明るく、下へ暗く */

/* 席ごとの色の組（席 0〜3 と「なし」）。起動のときに混ぜておき、毎フレームは引くだけにする */
#define FL_MAX  12U
#define HEAD_MAX 8U
#define GLOW_MAX 4U
struct seatcol {
    uint16_t top[4][FL_MAX + 1U];       /* 格子の段 r の打った升（光の強さごと）：上半分 */
    uint16_t low[4][FL_MAX + 1U];       /* 下半分 */
    uint16_t text[4][FL_MAX + 1U];      /* 格子の段 r の名前 */
    uint16_t body, cell_top, cell_low, cell15, tgt, tgt15, mon;
    uint16_t tr_hi, tr_lo, ink_dim;
    uint16_t blk[3][ST_BANDS];          /* 番の札の地（暗い・中・明るい）の艶 */
    uint16_t hud[HUD_E + 1U];           /* 上の帯の地 */
    uint16_t st_bg[ST_BANDS];           /* 番の札の段の地 */
    uint16_t cap[HEAD_MAX + 1U][CAP_BANDS];     /* 見出しの帯（小節の頭の光ごと） */
    uint16_t vbar[VIS_E];               /* 帯の柱 */
    uint16_t vbg[GLOW_MAX + 1U][VIS_E]; /* 床（打った光ごと） */
    uint16_t vpeak;
    uint16_t gh[4];                     /* ほかの席として重ねる音の柱（割込み 0・1・8・9 で書く。暗い席の色） */
    uint16_t m_on[VIS_E], m_dim[VIS_E]; /* 席の計り（この席の色）：掛け合いの席、ほかの席 */
};
static struct seatcol s_sc[5];
static uint16_t s_rule[9], s_rx[9], s_tx[9];

static void seatcol_init(void)
{
    for (unsigned b = 0; b <= 8; b++) {
        s_rule[b] = lerp12(0x224U, 0x88DU, (int)(b * 2U));
        s_rx[b] = lerp12(0x221U, 0xFC3U, (int)(b * 2U));    /* RX の灯 */
        s_tx[b] = lerp12(0x121U, 0x3F6U, (int)(b * 2U));    /* TX の灯 */
    }
    for (unsigned k = 0; k < 5; k++) {
        struct seatcol *p = &s_sc[k];
        uint16_t body = k < 4 ? s_seat_pal[k][0] : NOSEAT;
        uint16_t shade = k < 4 ? s_seat_pal[k][1] : 0x334U;
        uint16_t acc = k < 4 ? s_seat_pal[k][2] : 0xAABU;
        uint16_t deep = lerp12(shade, BLACK, 6);
        p->body = body;
        for (unsigned r = 0; r < 4; r++) {
            uint16_t on = lerp12(body, WHITE, (int)(r * 2U));
            for (unsigned f = 0; f <= FL_MAX; f++) {
                uint16_t o = f ? lerp12(on, WHITE, (int)f) : on;
                p->top[r][f] = lerp12(o, WHITE, 4);
                p->low[r][f] = lerp12(o, deep, 5);
                p->text[r][f] = lerp12(o, WHITE, f ? 12 : 7);
            }
        }
        uint16_t cell = lerp12(PANEL, shade, 5);
        p->cell_top = lerp12(cell, WHITE, 2);
        p->cell_low = lerp12(cell, BLACK, 6);
        p->cell15 = lerp12(cell, WHITE, 6);
        p->tgt = lerp12(shade, body, 6);
        p->tgt15 = lerp12(body, WHITE, 8);
        p->mon = lerp12(body, WHITE, 5);
        p->tr_hi = lerp12(body, WHITE, 7);
        p->tr_lo = lerp12(shade, BLACK, 4);
        p->ink_dim = lerp12(body, WHITE, 6);
        const uint16_t blk3[3] = {lerp12(PANEL, shade, 8), lerp12(shade, body, 6), body};
        for (unsigned b = 0; b < 3; b++)
            for (unsigned i = 0; i < ST_BANDS; i++)
                p->blk[b][i] = shade12(blk3[b], s_bprof[i]);
        /* 上の帯：席の陰から黒へ */
        for (unsigned i = 0; i <= HUD_E; i++)
            p->hud[i] = lerp12(shade, BLACK, (int)(5U + 4U * i));
        /* 番の札の段の地：席の陰を混ぜた紺から黒へ */
        uint16_t sb = lerp12(PANEL, shade, 5);
        for (unsigned i = 0; i < ST_BANDS; i++)
            p->st_bg[i] = lerp12(sb, BLACK, (int)(i * 16U / (ST_BANDS - 1U)));
        /* 見出しの帯：小節の頭の光は白へ */
        for (unsigned h = 0; h <= HEAD_MAX; h++) {
            music_step();
            for (unsigned i = 0; i < CAP_BANDS; i++) {
                int ck = s_capk[i];
                uint16_t c = ck >= 0 ? lerp12(shade, body, ck) : lerp12(shade, BLACK, -ck);
                p->cap[h][i] = lerp12(c, WHITE, (int)(h * 3U / 2U));
            }
        }
        /* 見える音の段：割込み e は行 VIS_Y−1＋3e から。柱は下の行 VIS_BASE が陰と体の間、8 行で体、18 行で差し色、
         * 上の端は差し色を白に寄せる（暗い部屋のモニタでも上の端が光って見えるように） */
        for (unsigned e = 0; e < VIS_E; e++) {
            music_step();
            int row = (int)VIS_Y - 1 + 3 * (int)e + 1;      /* 3 行の真ん中 */
            int u = (int)VIS_BASE - row;                    /* 柱の下からの高さ */
            if (u < 0)
                u = 0;
            uint16_t c;
            if (u <= 8)
                c = lerp12(lerp12(shade, body, 8), body, u * 2);
            else if (u <= 18)
                c = lerp12(body, acc, (u - 8) * 16 / 10);
            else
                c = lerp12(acc, WHITE, (u - 18) * 8 / 9);
            p->vbar[e] = c;
            int fl = row - ((int)VIS_Y + 8);                 /* 床の光：下ほど席の陰へ */
            if (fl < 0)
                fl = 0;
            for (unsigned g = 0; g <= GLOW_MAX; g++)
                p->vbg[g][e] = lerp12(BLACK, shade, fl * (int)(4U + 2U * g) / 24);
            /* 席の計り：下の行 MTR_BASE が陰、上が明るい体。MTR_E1 は計りの下の端と番号の字 */
            int mu = (int)MTR_BASE - row;
            if (mu < 0)
                mu = 0;
            uint16_t m = e >= MTR_E1 ? body
                         : mu <= 6 ? lerp12(shade, body, mu * 16 / 6) : lerp12(body, WHITE, (mu - 6) * 9 / 10);
            p->m_on[e] = m;
            p->m_dim[e] = lerp12(m, lerp12(PANEL, shade, 6), 11);
        }
        p->vpeak = lerp12(acc, WHITE, 10);
        p->gh[0] = lerp12(body, BLACK, 2);
        p->gh[1] = lerp12(body, BLACK, 5);
        p->gh[2] = lerp12(body, BLACK, 7);
        p->gh[3] = lerp12(shade, BLACK, 4);
    }
}

static const struct seatcol *sc_of(unsigned seat)
{
    return &s_sc[seat < 4 ? seat : 4U];
}

/* ---------------------------------------------------------------- 表 */

#define MAX_W 512U

struct cop {
    uint16_t first;
    uint16_t top[16];
    uint16_t key;                       /* 組んだときの席（0xFFFF はまだ組んでいない） */
    uint16_t irqs;                      /* 下画面より前の割込みの数 */
    /* 毎フレーム書き替える色の語と、前に書いた光（替わらなければ書かない） */
    uint16_t *blk[ST_BANDS], *ink, *tr;
    uint16_t *cap[2][CAP_BANDS];
    uint16_t *row[2][4][3];             /* 打った升の上半分・名前・下半分 */
    uint16_t *vbg[VIS_E];
    uint16_t *mon;                      /* 下画面の割込みを書き始める所 */
    uint16_t c_blk;
    uint8_t c_hd, c_glow, c_fl[2][4];
    uint16_t w[MAX_W];
};

static struct cop s_cop[2];
static struct cop *volatile s_run;
static struct cop *volatile s_ready;
uint16_t v_raster_words, v_raster_irqs;     /* 表の語の数と、1 フレームの割込みの数（試験と重さ） */
bios_hook_t vs_video_prev;
void vs_hbl_isr(void);

static inline void set_usp(uint16_t *p)
{
    __asm__ volatile("move.l %0,%%usp" ::"a"(p) : "memory");
}

static void vbl_hook(void)
{
    struct cop *c = s_ready;
    s_run = c;
    for (unsigned i = 0; i < 16; i++)
        REG_PALETTE(i) = c->top[i];
    set_usp(c->w);
    video_hblank_at(c->first);
}

/* 表の 1 つの割込み：「書く数 − 1」、n 組の（パレットの番地の offset、色）、次に比べるラスタ */
#define ENTRY(n)    (*w++ = (uint16_t)((n) - 1U), s_irqs++)
#define PUT(i, c)   (*w++ = (uint16_t)((i) * 2U), *w++ = (uint16_t)(c))
#define PUTP(i, p)  (*w++ = (uint16_t)((i) * 2U), (p) = w, *w++ = 0)    /* 色は毎フレーム書く */
#define NEXT(y)     (*w++ = (uint16_t)RASTER_FOR(y))
static unsigned s_irqs;

/* 格子の段（g：0 呼び、1 返し）：段の頭の 1 行前に 7 組（段 0 は地を黒に戻す 8 組目）、升の下半分（段の頭から 4 行目）に\n * 2 組 */
static uint16_t *grid_row(uint16_t *w, struct cop *c, unsigned g, unsigned r, const struct seatcol *p, unsigned y)
{
    uint16_t **pr = c->row[g][r];
    ENTRY(r == 0 ? 8U : 7U);
    PUTP(C_ON, pr[0]);
    PUT(C_CELL, p->cell_top);
    PUTP(C_TEXT, pr[1]);
    PUT(C_TGT, p->tgt);
    PUT(C_TGT ^ 15U, p->tgt15);
    PUT(C_ON ^ 15U, WHITE);
    PUT(C_CELL ^ 15U, p->cell15);
    if (r == 0)
        PUT(C_BG, BLACK);                   /* 見出しの帯の終わり（空の行。遅れても見えない） */
    NEXT(y + 4U);
    ENTRY(2);
    PUTP(C_ON, pr[2]);
    PUT(C_CELL, p->cell_low);
    return w;
}

/* 見出しの帯の 2 つ目の割込みから（頭の割込みは呼ぶ側）。extra は 2 色ずつ足す色 */
static uint16_t *caption(uint16_t *w, uint16_t **pc, unsigned y, const uint16_t (*extra)[2], unsigned ne)
{
    for (unsigned i = 1; i < CAP_BANDS; i++) {
        NEXT(y + s_cap_dy[i]);
        unsigned n = 2U * (i - 1U) < ne ? 2U : 0U;
        ENTRY(1U + n);
        PUTP(C_BG, pc[i]);
        for (unsigned k = 0; k < n; k++)
            PUT(extra[2U * (i - 1U) + k][0], extra[2U * (i - 1U) + k][1]);
    }
    return w;
}

static uint16_t seat_key(void)
{
    return (uint16_t)((v_seat & 3U) | ((g_look.shown_a & 15U) << 4) | ((g_look.shown_b & 15U) << 8) |
                      ((v_units & 15U) << 12));
}

/* 表の形を組む（席が変わったときだけ）。毎フレーム替わる色は 0 で置き、patch が書く */
static void build_full(struct cop *c)
{
    const struct seatcol *own = sc_of(v_seat & 3U);
    const struct seatcol *sa = sc_of(g_look.shown_a), *sb = sc_of(g_look.shown_b);
    uint16_t *t = c->top;
    s_irqs = 0;
    t[C_BG] = own->hud[0];
    t[C_CELL] = PANEL;
    t[C_ON] = own->body;
    t[C_DIM] = DIMTXT;
    for (unsigned i = 5; i < 12; i++)
        t[i] = 0;
    t[14] = 0;
    t[C_TEXT] = WHITE;

    uint16_t *w = c->w;
    /* 上の帯の地（5 行ごと） */
    c->first = (uint16_t)RASTER_FOR(5);
    for (unsigned i = 1; i <= HUD_E; i++) {
        ENTRY(1);
        PUT(C_BG, own->hud[i]);
        NEXT(i < HUD_E ? 5U * (i + 1U) : BASE_Y0);
    }

    /* 番の札とスコープの段：札の艶と地の階調（6 行ごと） */
    for (unsigned i = 0; i < ST_BANDS; i++) {
        if (i == 0) {
            ENTRY(6);
            PUTP(C_BLOCK, c->blk[0]);
            PUTP(C_INK, c->ink);
            PUT(C_BG, own->st_bg[0]);
            c->tr = w;                      /* スコープの 3 本（番号も毎フレーム替わる） */
            for (unsigned k = 0; k < 3; k++)
                PUT(C_TR0 + k, 0);
        } else {
            ENTRY(2);
            PUTP(C_BLOCK, c->blk[i]);
            PUT(C_BG, own->st_bg[i]);
        }
        NEXT(i + 1U < ST_BANDS ? BASE_Y0 + ST_Y + 6U * (i + 1U) : BASE_Y0 + CAPA_Y - 1U);
    }

    /* 呼びの見出しの帯（呼ぶ席の色。小節の頭で光る）と、格子の段に共通の色 */
    static const uint16_t xa[4][2] = {
        {C_ERR ^ 15U, 0xFAFU}, {C_WARN ^ 15U, 0xFD8U}, {C_DIM ^ 15U, 0x334U}, {C_RULE ^ 15U, 0x99AU}};
    ENTRY(4);
    PUTP(C_BG, c->cap[0][0]);
    PUT(C_ON, sa->body);
    PUT(C_WARN, WARN);
    PUT(C_ERR, ERRC);
    w = caption(w, c->cap[0], BASE_Y0 + CAPA_Y - 1U, xa, 4);
    for (unsigned r = 0; r < 4; r++) {
        unsigned y = BASE_Y0 + GRIDA_Y + r * ROW_H;
        NEXT(y - 1U);
        w = grid_row(w, c, 0, r, sa, y);
    }
    /* 返しの見出しの帯（再生の線が横切る：地は白く、字は帯の色に） */
    NEXT(BASE_Y0 + CAPB_Y - 1U);
    ENTRY(5);
    PUTP(C_BG, c->cap[1][0]);
    PUT(C_ON, sb->body);
    PUT(C_TEXT, WHITE);
    PUT(C_ON ^ 15U, WHITE);
    PUT(C_CELL ^ 15U, 0x99AU);
    w = caption(w, c->cap[1], BASE_Y0 + CAPB_Y - 1U, xa, 0);
    for (unsigned r = 0; r < 4; r++) {
        unsigned y = BASE_Y0 + GRIDB_Y + r * ROW_H;
        NEXT(y - 1U);
        w = grid_row(w, c, 1, r, sb, y);
    }

    /* 見える音の段：柱・床・席の計りの縦の階調（3 行ごと） */
    const uint16_t *mg[4];
    for (unsigned k = 0; k < 4; k++) {
        if (k >= v_units)
            mg[k] = s_sc[4].m_dim;                          /* いない席 */
        else if (g_look.shown_a >= 4 || k == g_look.shown_a || k == g_look.shown_b)
            mg[k] = s_sc[k].m_on;                           /* 掛け合いの 2 つの席 */
        else
            mg[k] = s_sc[k].m_dim;
    }
    static const uint8_t gcol[4] = {C_G0, C_G0 + 1U, C_G0 + 2U, C_G3};
    for (unsigned e = 0; e < VIS_E; e++) {
        NEXT(BASE_Y0 + VIS_Y - 1U + 3U * e);
        unsigned nm = e >= MTR_E0 && e <= MTR_E1 ? 4U : 0U;
        unsigned gi = e == 0 ? 0U : e == 1 ? 1U : e == VIS_E - 2U ? 2U : e == VIS_E - 1U ? 3U : 4U;
        unsigned ng = gi < 4U ? 3U : 0U;        /* 自分のほかの 3 つの席（計りの色を書く割込みには入れない） */
        ENTRY((e == 0 ? 3U : 2U) + nm + ng);
        PUT(C_VBAR, own->vbar[e]);
        PUTP(C_BG, c->vbg[e]);
        if (e == 0)
            PUT(C_VPEAK, own->vpeak);
        for (unsigned k = 0; k < nm; k++)
            PUT(C_M0 + k, mg[k][e]);
        if (ng)
            for (unsigned k = 0; k < 4; k++)
                if (k != (v_seat & 3U))
                    PUT(gcol[k], s_sc[k].gh[gi]);
    }
    c->mon = w;
    c->irqs = (uint16_t)s_irqs;
    /* 光の写しを捨てる（次の patch で全部書く） */
    c->c_blk = 0xFFFFU;
    c->c_hd = c->c_glow = 0xFF;
    for (unsigned g = 0; g < 2; g++)
        for (unsigned r = 0; r < 4; r++)
            c->c_fl[g][r] = 0xFF;
}

/* 毎フレーム：光と残光で替わった色の語と、下画面の行の色 */
static void patch(struct cop *c)
{
    const struct seatcol *own = sc_of(v_seat & 3U);
    uint16_t *t = c->top;
    t[C_RULE] = s_rule[g_look.beat > 8 ? 8 : g_look.beat];
    t[12] = s_rx[g_look.rx_led > 8 ? 8 : g_look.rx_led];
    t[13] = s_tx[g_look.tx_led > 8 ? 8 : g_look.tx_led];

    /* 番の札：明るさ（番）と光（判定） */
    unsigned bl = g_look.block > 2 ? 2U : g_look.block;
    unsigned bk = bl | ((unsigned)g_look.block_flash << 2) | ((unsigned)g_look.block_kind << 8);
    if (bk != c->c_blk) {
        c->c_blk = (uint16_t)bk;
        uint16_t ink = bl ? BLACK : own->ink_dim;
        const uint16_t *bp = own->blk[bl];
        if (g_look.block_flash) {
            static const uint16_t fc[3] = {WHITE, WARN, ERRC};
            uint16_t f = fc[g_look.block_kind < 3 ? g_look.block_kind : 0];
            unsigned k = g_look.block_flash;
            for (unsigned i = 0; i < ST_BANDS; i++)
                *c->blk[i] = lerp12(bp[i], f, (int)k);
            if (k > 6)
                ink = BLACK;
        } else {
            for (unsigned i = 0; i < ST_BANDS; i++)
                *c->blk[i] = bp[i];
        }
        *c->ink = ink;
    }
    /* スコープの 3 本：いちばん新しい線を明るく */
    unsigned nt = g_look.trace;
    uint16_t *tr = c->tr;
    tr[0] = (uint16_t)((C_TR0 + nt) * 2U);
    tr[1] = own->tr_hi;
    tr[2] = (uint16_t)((C_TR0 + (nt == 0 ? 2U : nt - 1U)) * 2U);
    tr[3] = own->body;
    tr[4] = (uint16_t)((C_TR0 + (nt == 2 ? 0U : nt + 1U)) * 2U);
    tr[5] = own->tr_lo;
    /* 見出しの帯 */
    unsigned hd = g_look.head > HEAD_MAX ? HEAD_MAX : g_look.head;
    if (hd != c->c_hd) {
        c->c_hd = (uint8_t)hd;
        const uint16_t *ca = sc_of(g_look.shown_a)->cap[hd], *cb = sc_of(g_look.shown_b)->cap[hd];
        for (unsigned i = 0; i < CAP_BANDS; i++) {
            *c->cap[0][i] = ca[i];
            *c->cap[1][i] = cb[i];
        }
    }
    /* 格子の段の光 */
    for (unsigned g = 0; g < 2; g++) {
        const struct seatcol *p = sc_of(g ? g_look.shown_b : g_look.shown_a);
        for (unsigned r = 0; r < 4; r++) {
            unsigned fl = g_look.flash[g][r];
            if (fl > FL_MAX)
                fl = FL_MAX;
            if (fl == c->c_fl[g][r])
                continue;
            c->c_fl[g][r] = (uint8_t)fl;
            uint16_t **pr = c->row[g][r];
            *pr[0] = p->top[r][fl];
            *pr[1] = p->text[r][fl];
            *pr[2] = p->low[r][fl];
        }
    }
    /* 見える音の段の床 */
    unsigned gl = g_look.glow > GLOW_MAX ? GLOW_MAX : g_look.glow;
    if (gl != c->c_glow) {
        c->c_glow = (uint8_t)gl;
        const uint16_t *vbg = own->vbg[gl];
        for (unsigned e = 0; e < VIS_E; e++)
            *c->vbg[e] = vbg[e];
    }

    /* 下画面：行ごとの字の色。輪の行 top から MON_H 行が見える。1 行は 10 行で、字は頭の 8 行。行の色は、その
     * 行の頭の 1 行前（前の行の空の行）で替える。最初の行は下画面の 2 行前で替える */
    static const uint16_t ctl_col[2] = {0x99AU, 0xEEEU};
    uint16_t *w = c->mon;
    s_irqs = c->irqs;
    unsigned top = g_look.mon_top;          /* 0〜79 */
    unsigned s = divu16(top, 10), off = top - ((s << 3) + (s << 1));
    int ytop = (int)MON_Y0 - (int)off;      /* 行 s の頭の画面の y */
    if (off >= 8U) {                        /* 欠けた行は空の行しか見えない：次の行から */
        s++;
        ytop += 10;
    }
    unsigned y = MON_Y0 - 2U;
    for (;;) {
        NEXT(y);
        unsigned k = g_look.mon_seat[s & (MON_SLOTS - 1U)];
        ENTRY(1);
        PUT(C_TEXT, k < 4 ? s_sc[k].mon : ctl_col[k == 5]);
        ytop += 10;
        s++;
        if (ytop >= (int)(MON_Y0 + MON_H))
            break;
        y = (unsigned)(ytop - 1);
    }
    *w++ = c->first;
    v_raster_words = (uint16_t)(w - c->w);
    v_raster_irqs = (uint16_t)s_irqs;
}

static void build_table(struct cop *c)
{
    if (view_tab() != VIEW_DESK) {          /* 画の型の表（views.c。毎フレーム全部組む） */
        c->key = 0xFFFFU;                   /* 卓の画面に戻ったら形から組む */
        v_raster_words = (uint16_t)view_table(c->top, c->w, &c->first, MAX_W);
        return;
    }
    uint16_t key = seat_key();
    if (c->key != key) {
        build_full(c);
        c->key = key;
    }
    patch(c);
}

uint16_t v_raster_lines, v_raster_lmax;    /* 表を組むのにかかったラスタ（重さを見る） */

void raster_frame(void)
{
    if (s_ready != s_run)
        return;                 /* 前に作った表がまだ VBlank で替わっていない */
    struct cop *c = (s_run == &s_cop[0]) ? &s_cop[1] : &s_cop[0];
    s_ready = s_run;
    int l0 = (int)(REG_VIDEO_LINE & 0x1FFU);
    build_table(c);
    int d = (int)(REG_VIDEO_LINE & 0x1FFU) - l0;
    if (d < 0)
        d += 262;
    v_raster_lines = (uint16_t)d;
    if ((uint16_t)d > v_raster_lmax)
        v_raster_lmax = (uint16_t)d;
    s_ready = c;
}

COLD void raster_init(void)
{
    lerp_init();
    seatcol_init();
    s_cop[0].key = s_cop[1].key = 0xFFFFU;
    build_table(&s_cop[0]);
    s_run = s_ready = &s_cop[0];
    uint16_t sr = fc85_irq_disable();
    set_usp(s_run->w);
    bios_vbl_hook = vbl_hook;
    vs_video_prev = fc85_set_vector(VEC_AUTO1 + IRQ_VIDEO - 1U, vs_hbl_isr);
    REG_VIDEO_LINE_CMP = s_run->first;
    REG_VIDEO_IRQ = (uint16_t)((REG_VIDEO_IRQ & VIRQ_VBL_EN) | VIRQ_HBL_EN | VIRQ_LINE_CMP | VIRQ_HBL);
    fc85_irq_restore(sr);
}
