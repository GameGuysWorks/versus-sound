/* roll.c：決闘の場面「縦の撃ち合い × ピアノロール」（README.md §11.4、DR-029 の 5 章）。
 *
 * 白い紙のピアノロールの上と下に鍵盤があり、2 人が向き合う。呼ぶ席が弾いた音は、その鍵から音符の棒になって出て、ちょうど
 * 1 つの番をかけて相手の鍵に届く。返しの形（ECHO・OCTAVE・RETRO・INVERT・THIRD）で変わる音は、返す番に入ると、棒が
 * 返す鍵へ横に動く（RETRO は届く順も逆になる）。返す席が弾けば棒は受け止められ、外せば棒が通り抜けて、鍵から怪物が出る。
 * 画面の物はどれも決闘（duel.c）の本物の様子：棒の長さは音の長さ、右の余白の線は強さ、上の帯の道具は今の返しの形。
 *
 * 描き方：
 *  - 頁は 2 枚（語番地 0 と 12,288）。1 枚ごとに、地の写し（24,576）を頁に写し、その上に描いて、見せる頁を替える。頁 0 は
 *    BIOS と卓の画面（screen.c）の場所で、決闘を抜けるときは頁 1 を見せたまま卓の画面を頁 0 に描き直してから替える。
 *  - 描く列は Staging RAM の 2 つの区切り（$8000・$B000）に書き、ACRTC のコマンドの DMA（Data Fabric のチャネル 1）で流す。
 *    68000 は ACRTC を待たない（音の刻みが先。1 回の仕事は約 1 ms まで）。チャネル 1 は synth.c が源の写し直しにも使うので、
 *    そちらが使っている間は流さない。
 *  - 拍の線・影・外した列の裏返しは、番号の OR と EOR だけで描く（番号の決め方は scene_roll.py）。
 *  - 映像のクロックが止まって VRAM が崩れても戻るよう、地の写しと描く物を ROM から少しずつ運び直し、止まっていたときは
 *    初めから運び直す。
 */
#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "fabric.h"
#include "fc85.h"
#include "perform.h"
#include "roll_data.h"
#include "video.h"

enum { MW = 64, PAGE1 = 12288, BG = 24576 };
enum { SEG_WORDS = 6000, KICK_WORDS = 64, LOADROWS = 10, HEALROWS = 2, CMD_CH = 1 };
enum { MAXROD = 48, SPAN = R5_Y1 - R5_Y0, FLIGHT = SPAN - 24 };        /* 紙の丈、鍵から受ける所まで（画素） */
enum { AM = 0x40 };                     /* 領域の外は描かない */
enum { C_INK = 0, C_YL = 4, C_VISOR = 11, C_WH = 15 };
_Static_assert(R5_NLANE == LANES, "段の数");

/* 32 bit ÷ 16 bit（商が 16 bit に収まるときだけ） */
static inline unsigned udivw(uint32_t a, unsigned n)
{
    __asm__("divu.w %1,%0" : "+d"(a) : "dmi"((uint16_t)n) : "cc");
    return (uint16_t)a;
}

/* ---------------------------------------------------------------- 描く列と DMA */

static const uint16_t s_seg_addr[2] = {0x8000U, 0xB000U};
static uint8_t s_seg;
static uint16_t *s_lbase, *s_lp;
static uint8_t s_dma, s_hold;           /* DMA が動いている、頁が替わるまで流さない */
static uint32_t s_dma_frame;
static unsigned s_color;
uint16_t v_roll_pics, v_roll_err, v_roll_words, v_roll_loads;    /* 描いた枚数、DMA の誤り、1 枚の語の数、運んだ回数（試験） */
uint16_t v_roll_max[10];                /* 仕事ごとの、いちばん長くかかったラスタの数（unit() の番号。試験） */
uint8_t v_roll_view = 1;                /* 決闘の間の画：1 この場面、0 卓の画面の格子 */

static void seg_open(void)
{
    s_lbase = s_lp = (uint16_t *)(STAGING + s_seg_addr[s_seg]);
}

static void cdm(unsigned on)
{
    uint16_t v = acrtc_read_reg(ACRTC_CCR);
    acrtc_write_reg(ACRTC_CCR, (uint16_t)(on ? v | ACRTC_CCR_CDM : v & ~ACRTC_CCR_CDM));
}

static int dma_busy(void)
{
    if (!s_dma)
        return 0;
    unsigned st = fab_status(CMD_CH);
    uint16_t sr = REG_ACRTC_SR;
    int err = 0;
    if (st & (FAB_ST_DONE | FAB_ST_ERROR)) {
        if (sr & ACRTC_SR_CER)
            err = 1;
        else if ((sr & (ACRTC_SR_WFE | ACRTC_SR_CED)) != (ACRTC_SR_WFE | ACRTC_SR_CED))
            return 1;
    } else if (bios_frame - s_dma_frame > 8U) {
        err = 1;                        /* 崩れた列で止まっている */
    } else {
        return 1;
    }
    if (err) {
        acrtc_abort();
        v_roll_err++;
    }
    fab_stop(CMD_CH);
    cdm(0);
    s_dma = 0;
    return 0;
}

int roll_dma(void)
{
    return s_dma;
}

static int flipped(void);

/* 書いた列を流す。前の列か synth.c がチャネル 1 を使っていれば 0 */
static int kick(void)
{
    unsigned n = (unsigned)(s_lp - s_lbase);
    if (!n)
        return 1;
    if (dma_busy() || synth_fab_busy() || (s_hold && !flipped()))
        return 0;
    s_hold = 0;
    __asm__ volatile("" ::: "memory");
    cdm(1);
    const struct fab_xfer x = {.src = PORT_STAGING, .dst = PORT_ACRTC, .src_addr = s_seg_addr[s_seg], .count = (uint16_t)n,
                               .src_step = 2, .format = FMT_16_16, .trigger = TRG_NOW};
    fab_set(CMD_CH, &x);
    fab_start(CMD_CH);
    s_dma = 1;
    s_dma_frame = bios_frame;
    v_roll_words = (uint16_t)(v_roll_words + n);
    s_seg ^= 1U;
    seg_open();
    return 1;
}

/* n 語を書ける所。1 枚の列は区切りより短い（満ちたら描かずに捨てる：待つと音の刻みが止まる） */
static uint16_t *room(unsigned n)
{
    if ((unsigned)(s_lp - s_lbase) + n > SEG_WORDS)
        s_lp = s_lbase;
    return s_lp;
}

static uint16_t *at(uint16_t *p, unsigned a)
{
    p[0] = ACRTC_WPR | ACRTC_P_RWPH;
    p[1] = (uint16_t)(0x4000U | a >> 12);
    p[2] = ACRTC_WPR | ACRTC_P_RWPL;
    p[3] = (uint16_t)(a << 4);
    return p + 4;
}

static uint16_t *src(uint16_t *p, unsigned cmd, unsigned a, unsigned words, unsigned rows)
{
    p[0] = (uint16_t)(cmd | 0x0100U);
    p[1] = (uint16_t)(a >> 12);
    p[2] = (uint16_t)(a << 4);
    p[3] = (uint16_t)(words - 1U);
    p[4] = (uint16_t)(1U - rows);
    return p + 5;
}

static void copy(unsigned dst, unsigned s, unsigned words, unsigned rows)
{
    s_lp = src(at(room(9), dst), ACRTC_CPY, s, words, rows);
}

static uint16_t *dwt(unsigned a, unsigned words, unsigned rows)
{
    uint16_t *p = at(room(7U + words * rows), a);
    p[0] = ACRTC_DWT;
    p[1] = (uint16_t)(words - 1U);
    p[2] = (uint16_t)(1U - rows);
    return p + 3;
}

static void color(unsigned c)
{
    if (c == s_color)
        return;
    uint16_t *p = room(2);
    p[0] = ACRTC_WPR | ACRTC_P_CL0;
    p[1] = (uint16_t)((c << 4 | c) * 0x101U);
    s_lp = p + 2;
    s_color = c;
}

/* 原点を頁 a に、描ける行を y0〜y1 に */
static void page(unsigned a, int y0, int y1)
{
    uint16_t *p = room(11);
    p[0] = ACRTC_ORG;
    p[1] = (uint16_t)(0x4000U | a >> 12);
    p[2] = (uint16_t)(a << 4);
    p[3] = ACRTC_WPR | ACRTC_P_ADR_XMIN;
    p[4] = 0;
    p[5] = ACRTC_WPR | ACRTC_P_ADR_YMIN;
    p[6] = (uint16_t)-y1;
    p[7] = ACRTC_WPR | ACRTC_P_ADR_XMAX;
    p[8] = 255;
    p[9] = ACRTC_WPR | ACRTC_P_ADR_YMAX;
    p[10] = (uint16_t)-y0;
    s_lp = p + 11;
    s_color = 0xFFFFU;
}

static uint16_t *box(uint16_t *p, unsigned op, int x0, int y0, int x1, int y1)
{
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)x0;
    p[2] = (uint16_t)-y0;
    p[3] = (uint16_t)(ACRTC_AFRCT | AM | op);
    p[4] = (uint16_t)x1;
    p[5] = (uint16_t)-y1;
    return p + 6;
}

static void rect(unsigned op, int x0, int y0, int x1, int y1)
{
    s_lp = box(room(6), op, x0, y0, x1, y1);
}

/* 描く物 id の基準の点を (x, y) に。行 y0〜y1 の外は切る */
static void put(unsigned base, unsigned id, int x, int y, int y0, int y1)
{
    const struct spr *s = &r5_spr[id];
    x += s->ox;
    y += s->oy;
    if (s->sh == 2U) {
        x += 1;
        s += (x >> 1) & 1;
    } else {
        x += 2;
    }
    int wx = x >> 2, w = s->w, h = s->h;
    unsigned skip = 0;
    if (wx < 0) {
        skip = (unsigned)-wx;
        w += wx;
        wx = 0;
    }
    if (wx + w > MW)
        w = MW - wx;
    if (y < y0) {
        skip += (unsigned)(y0 - y) << 6;
        h -= y0 - y;
        y = y0;
    }
    if (y + h > y1 + 1)
        h = y1 + 1 - y;
    if (w <= 0 || h <= 0)
        return;
    unsigned d = base + ((unsigned)y << 6) + (unsigned)wx;
    uint16_t *p = room(18);
    if (s->msk)
        p = src(at(p, d), ACRTC_SCPY | ACRTC_OPM_AND, s->msk + skip, (unsigned)w, (unsigned)h);
    s_lp = src(at(p, d), s->msk || s->glow ? ACRTC_SCPY | ACRTC_OPM_OR : ACRTC_CPY, s->img + skip, (unsigned)w, (unsigned)h);
}

/* 地の写しに字を n 個（x は 4 の倍数） */
static void text(int x, int y, const char *s, unsigned n, unsigned fg, unsigned bg)
{
    static const uint16_t nib[16] = {0x0000, 0xF000, 0x0F00, 0xFF00, 0x00F0, 0xF0F0, 0x0FF0, 0xFFF0,
                                     0x000F, 0xF00F, 0x0F0F, 0xFF0F, 0x00FF, 0xF0FF, 0x0FFF, 0xFFFF};
    uint16_t *p = dwt(BG + ((unsigned)y << 6) + ((unsigned)x >> 2), n << 1, 8);
    uint16_t b = (uint16_t)((bg << 4 | bg) * 0x101U), f = (uint16_t)(((fg << 4 | fg) * 0x101U) ^ b);
    for (unsigned r = 0; r < 16; r += 2)
        for (unsigned i = 0; i < n; i++) {
            unsigned g = *(const volatile uint8_t *)(CHAR_ROM + ((uint32_t)(uint8_t)s[i] << 4) + r);
            *p++ = (uint16_t)(b ^ (f & nib[g >> 4]));
            *p++ = (uint16_t)(b ^ (f & nib[g & 15U]));
        }
    s_lp = p;
}

/* ---------------------------------------------------------------- 決闘の様子（duel.c が呼ぶ） */

enum { S_FLY, S_GOOD, S_LATE, S_MISS, S_WRONG };
static uint16_t r5_pos2[MAXROD];        /* 返す番の中の、届く時刻 */
static uint8_t r5_col[MAXROD], r5_col2[MAXROD], r5_st[MAXROD];         /* 鍵の列（呼び、返し）、様子 */
static uint8_t s_nimg;                  /* 返しの形の分かった音の数 */
static uint8_t s_caller, s_side[2];     /* 呼ぶ側（0 下、1 上）、側ごとの席 */
struct man {
    int16_t x, tx;                      /* 画素の 16 倍 */
    uint8_t fire, hurt, kon, kcol;      /* 残りのフレーム：撃つ、よろける、鍵の灯。鍵の列 */
    uint8_t good, pad;                  /* 受けた数（0〜99） */
};
static struct man s_m[2];
static struct {
    uint8_t kind, side, col, age;       /* 判定（S_*）、返す側、列、フレーム（0xFF はなし） */
} s_fx;
static uint8_t s_mon_on, s_mon_col, s_mon_side, s_mon_age;
static uint32_t s_clk_line;
static uint16_t s_per = 327;            /* クロック 1 つのラスタの数（120 BPM で 327） */

static unsigned key_of(unsigned note)
{
    int c = (int)note - 60;             /* C4 から 2 オクターブ。外の音はオクターブで折る */
    while (c < 0)
        c += 12;
    while (c >= R5_NC)
        c -= 12;
    return (unsigned)c;
}

static int key_x(unsigned c)
{
    return R5_X0 + (int)((c << 3) + c);
}

void roll_clock(void)
{
    uint32_t d = v_lines - s_clk_line;
    s_clk_line = v_lines;
    if (d > 80U && d < 1400U)
        s_per = (uint16_t)((s_per * 7U + (uint16_t)d + 4U) >> 3);
}

/* 向き合う席。組が替わったら、受けた数を数え直す */
static void pair(unsigned ca, unsigned an)
{
    unsigned top = (ca & 1U) == (an & 1U) ? ca > an : ca & 1U;     /* 偶数の席が下 */
    s_caller = (uint8_t)top;
    if (s_side[top] != ca || s_side[top ^ 1U] != an) {
        s_side[top] = (uint8_t)ca;
        s_side[top ^ 1U] = (uint8_t)an;
        s_m[0].good = s_m[1].good = 0;
    }
}

void roll_turn(void)
{
    if (v_phase == 0) {
        pair(v_caller, v_resp);
        s_nimg = 0;
    }
}

void roll_reset(void)
{
    for (unsigned k = 0; k < 2; k++)
        s_m[k].good = 0;
    s_fx.age = s_mon_age = 0xFF;
    s_mon_on = 0;
}

void roll_call(unsigned i, unsigned note)
{
    if (i >= MAXROD)
        return;
    r5_col[i] = (uint8_t)key_of(note);
    r5_st[i] = S_FLY;
}

void roll_image(unsigned i, unsigned pos, unsigned note)
{
    if (i >= MAXROD)
        return;
    r5_pos2[i] = (uint16_t)pos;
    r5_col2[i] = (uint8_t)key_of(note);
    s_nimg = (uint8_t)(i + 1U);
}

/* 番を持つ席が鳴らした */
void roll_note(unsigned note)
{
    struct man *m = &s_m[v_phase ? s_caller ^ 1U : s_caller];
    m->fire = 7;
    m->kon = 12;
    m->kcol = (uint8_t)key_of(note);
    m->tx = (int16_t)((key_x(m->kcol) + 4) << 4);
    if (!v_phase)
        m->hurt = 0;
}

void roll_judge(unsigned step, unsigned j)
{
    unsigned k = s_caller ^ 1U;
    if (j == J_EXTRA)
        return;
    for (unsigned i = 0; i < s_nimg; i++) {
        unsigned p = (step << 2) + (step << 1);
        if (r5_st[i] != S_FLY || r5_pos2[i] < p || r5_pos2[i] >= p + 6U)
            continue;
        unsigned st = j == J_GOOD ? S_GOOD : j == J_LATE ? S_LATE : j == J_MISS ? S_MISS : S_WRONG;
        r5_st[i] = (uint8_t)st;
        s_fx.kind = (uint8_t)st;
        s_fx.side = (uint8_t)k;
        s_fx.col = r5_col2[i];
        s_fx.age = 0;
        if (st == S_GOOD && s_m[k].good < 99U)
            s_m[k].good++;
        if (st >= S_MISS)
            s_m[k].hurt = 26;
        if (st == S_MISS) {
            s_mon_on = 1;
            s_mon_col = r5_col2[i];
            s_mon_side = (uint8_t)k;
            s_mon_age = 0;
        }
        return;
    }
}

/* ---------------------------------------------------------------- 運ぶ */

static uint8_t s_ld;                    /* 運んでいる絵の番号（R5_NLOAD なら運び終えた） */
static uint16_t s_lrow;
static uint8_t s_hi;
static uint16_t s_hrow;

/* 絵 k を行 *row から n 行。終わったら 0 */
static int carry(unsigned k, uint16_t *row, unsigned n)
{
    const struct scload *l = &r5_load[k];
    unsigned left = l->rows - *row;
    if (n > left)
        n = left;
    const uint32_t *w = (const uint32_t *)(const void *)(l->w + ((uint32_t)*row << 6));
    uint16_t *q = dwt((k ? l->at : BG) + ((unsigned)*row << 6), MW, n);      /* 絵 0 は地の写し */
    uint32_t *d = (uint32_t *)(void *)q;
    for (unsigned c = n << 3; c; c--) {
        *d++ = *w++;
        *d++ = *w++;
        *d++ = *w++;
        *d++ = *w++;
    }
    s_lp = q + (n << 6);
    *row = (uint16_t)(*row + n);
    return *row < l->rows;
}

/* ---------------------------------------------------------------- 地の写しに描く上の帯と、鍵盤の横の札 */

/* 品目：顔 2、席の札 2、受けた数 2、道具 5、形の名、小節、拍、隙間。描いた値（0xFFFF は描き直す） */
enum { H_FACE = 0, H_SEAT = 2, H_GOOD = 4, H_ICON = 6, H_FORM = 11, H_BAR, H_BEAT, H_GAP, NHUD };
static uint16_t s_h[NHUD];
static uint8_t s_hn, s_hheal;           /* 次に見る品目、次に描き直させる品目 */

static void hud_inval(void)
{
    for (unsigned i = 0; i < NHUD; i++)
        s_h[i] = 0xFFFFU;
}

static void num(char *d, unsigned v, unsigned n)
{
    while (n--) {
        unsigned q = 0;
        while (v >= 10U) {
            v -= 10U;
            q++;
        }
        d[n] = (char)('0' + v);
        v = q;
    }
}

static unsigned hud_want(unsigned i)
{
    unsigned on = v_role > R_CUE;
    if (i < H_SEAT) {
        const struct man *m = &s_m[i];
        return m->hurt ? 2U : m->fire ? 3U : s_fx.age < 30U && s_fx.side == i && s_fx.kind == S_GOOD ? 1U : 0U;
    }
    if (i < H_GOOD)
        return s_side[i - H_SEAT];
    if (i < H_ICON)
        return s_m[i - H_GOOD].good;
    if (i < H_FORM)
        return on && v_cur_form == i - H_ICON + 1U;
    switch (i) {
    case H_FORM: return on ? v_cur_form : 0U;
    case H_BAR: return on ? (unsigned)(uint16_t)(v_bar + 1) : 0U;
    case H_BEAT: return on ? 1U + (((unsigned)v_clk * 171U) >> 12) : 0U;       /* クロック ÷ 24 */
    default: return 0;
    }
}

/* 変わった品目を 1 つ描く。見終わったら 0 */
static int hud(void)
{
    static const uint8_t gap[5][2] = {{36, 39}, {120, 123}, {172, 195}, {220, 227}, {236, 255}};
    char d[3];
    unsigned i, v;
    for (i = s_hn, v = 0; i < NHUD; i++) {
        v = hud_want(i);
        if (s_h[i] != v)
            break;
    }
    if (i == NHUD)
        return 0;
    s_hn = (uint8_t)(i + 1U);
    s_h[i] = (uint16_t)v;
    if (i < H_SEAT) {
        put(BG, (i ? R5_FACE1OK : R5_FACE0OK) + v, i ? 20 : 4, 1, 0, 14);
    } else if (i < H_ICON) {
        unsigned k = i & 1U;
        int y = k ? R5_KT + 2 : R5_KB + 2;
        if (i < H_GOOD) {
            d[0] = 'U';
            d[1] = (char)('1' + v);
            text(236, y, d, 2, k ? 12 : 8, 2);
        } else {
            num(d, v, 2);
            text(236, y + 10, d, 2, C_WH, 2);
        }
    } else if (i < H_FORM) {
        put(BG, R5_ICON00 + ((i - H_ICON) << 1) + v, R5_ICONX + (int)((i - H_ICON) << 4), 2, 0, 14);
    } else if (i == H_FORM) {
        text(124, 4, v ? duel_form_name(v) : "      ", 6, C_WH, C_INK);
    } else if (i == H_BAR) {
        num(d, v, 3);
        text(196, 4, d, 3, C_YL, C_INK);
    } else if (i == H_BEAT) {
        d[0] = (char)('0' + v);
        text(228, 4, d, 1, C_YL, C_INK);
    } else {
        page(BG, 0, 14);
        color(C_INK);
        for (unsigned k = 0; k < 5; k++)
            rect(0, gap[k][0], 0, gap[k][1], 14);
    }
    return 1;
}

/* 地の写しを ROM から運び直す（1 枚に 2 行。上の帯は 1 枚に 1 品目ずつ描き直す） */
static void heal(void)
{
    if (s_hi == 0 && s_hrow < R5_KT)
        s_hrow = R5_KT;
    if (s_hi == 0 && (s_hrow < R5_Y0 || s_hrow >= R5_Y1 - 1)) {        /* 鍵盤の横の札に掛かる */
        unsigned k = s_hrow < R5_Y0;
        s_h[H_SEAT + k] = s_h[H_GOOD + k] = 0xFFFFU;
    }
    s_h[s_hheal] = 0xFFFFU;
    if (++s_hheal >= NHUD)
        s_hheal = 0;
    if (!carry(s_hi, &s_hrow, HEALROWS)) {
        s_hrow = 0;
        if (++s_hi >= R5_NLOAD)
            s_hi = 0;
    }
}

/* ---------------------------------------------------------------- 1 枚 */

struct rod {
    int16_t x, y0, y1;                  /* 左の端、上の行、下の行 */
    uint8_t c, len;                     /* 席の色の頭、強さの線の長さ */
};
static struct rod s_r[MAXROD];
static uint8_t s_nr, s_ri, s_pass;
static uint8_t s_back, s_u;             /* 描いている頁（0・1）、仕事の番号 */
static uint8_t s_on;                    /* 番が回っている */
static uint16_t s_fr;
static uint32_t s_adv;                  /* 所を決めたときのラスタの数 */
static uint16_t s_lead = 2U * VIDEO_RASTERS;    /* 所を決めてから見えるまでのラスタの数（ならした値） */
static int32_t s_t;                     /* 番の中の時刻（クロック×256。見えるころの時刻） */
static uint16_t s_k;                    /* クロック 1 つの画素（×256） */

static unsigned base(void)
{
    return s_back ? PAGE1 : 0U;
}

/* 時刻の差 d（クロック×256）→ 画素 */
static int px(int32_t d)
{
    if (d > 0x1FFFF)
        d = 0x1FFFF;
    if (d < -0x1FFFF)
        d = -0x1FFFF;
    return (int)(((int32_t)(int16_t)(d >> 3) * (int16_t)(s_k >> 1)) >> 12);
}

static int ease(int x, int tx, unsigned near)
{
    int d = tx - x;
    if (d > -24 && d < 24)
        return tx;
    return x + (near ? d >> 1 : d >> 2);
}

/* 様子を進める */
static void advance(void)
{
    uint16_t fr = (uint16_t)bios_frame;
    unsigned dt = (uint16_t)(fr - s_fr);
    s_fr = fr;
    if (dt > 8U)
        dt = 8;
    s_adv = v_lines;
#define DOWN(v) ((v) = (uint8_t)((v) > dt ? (v) - dt : 0U))
#define UP(v)   ((v) = (uint8_t)((v) + dt < 0xFFU ? (v) + dt : 0xFFU))
    for (unsigned k = 0; k < 2; k++) {
        DOWN(s_m[k].fire);
        DOWN(s_m[k].hurt);
        DOWN(s_m[k].kon);
    }
    UP(s_fx.age);
    UP(s_mon_age);
    if (s_mon_age > 32U)
        s_mon_on = 0;
    s_on = v_role > R_CUE && v_tlen;
    if (!s_on) {
        pair(0, v_units > 1U);          /* 始まるのを待つ間は、初めの掛け合いの 2 人 */
        s_t = 0;
        for (unsigned k = 0; k < 2; k++)
            s_m[k].tx = 120 << 4;
    } else {
        uint32_t g = v_lines - s_clk_line + s_lead;     /* 描いた画が見えるころの時刻 */
        if (g > 2000U)
            g = 2000U;
        s_t = ((int32_t)v_tc << 8) + (int32_t)udivw((uint32_t)g << 8, s_per);
        s_k = (uint16_t)udivw((uint32_t)FLIGHT << 8, v_tlen);
        /* 返す人は次に届く棒の鍵へ走る。呼ぶ番の間は、初めの音の鍵の前で待つ */
        struct man *m = &s_m[s_caller ^ 1U];
        if (!v_phase) {
            if (v_ncall)
                m->tx = (int16_t)((key_x(r5_col[0]) + 4) << 4);
        } else {
            unsigned best = 0xFFFFU, tc = v_tc;
            for (unsigned i = 0; i < s_nimg; i++)
                if (r5_st[i] == S_FLY && r5_pos2[i] < best && r5_pos2[i] + 5U > tc) {
                    best = r5_pos2[i];
                    m->tx = (int16_t)((key_x(r5_col2[i]) + 4) << 4);
                }
        }
    }
    for (unsigned k = 0; k < 2; k++)
        for (unsigned i = dt; i; i--)
            s_m[k].x = (int16_t)ease(s_m[k].x, s_m[k].tx, s_m[k].fire || k != s_caller);
}

/* 拍の線：呼ぶ席の鍵から流れる。小節の頭は太い */
static void lines(void)
{
    if (!s_on)
        return;
    int step = px(24L << 8), b = (int)udivw((uint32_t)s_t, 24U << 8);
    int h = px(s_t - (int32_t)(b * (24 << 8)));
    color(4);
    uint16_t *p = room(6U * 16U);
    for (unsigned n = 0; h < SPAN && n < 16; n++, b--, h += step) {
        int y = s_caller ? R5_Y0 + h : R5_Y1 - 1 - h;
        p = box(p, ACRTC_OPM_OR, 0, y, R5_X0 + R5_NC * R5_CW - 1, (b & 3) == 0 ? y + 1 : y);
    }
    s_lp = p;
}

/* 棒の所を決める（1 回に n 本） */
static int rods_at(unsigned n)
{
    int32_t tl = (int32_t)v_tlen << 8;
    for (; n && s_ri < v_ncall && s_ri < MAXROD; n--, s_ri++) {
        unsigned i = s_ri;
        const struct dev *e = &duel_call[i];
        int32_t pos = (int32_t)e->pos << 8;
        int h, len, x = key_x(r5_col[i]), end = SPAN;
        if (!v_phase) {
            h = px(s_t - pos);
            len = (e->flags & EV_OPEN) ? h : px((int32_t)e->dur << 8);
        } else {
            if (i >= s_nimg)
                continue;
            int32_t p2 = (int32_t)r5_pos2[i] << 8;
            len = px((int32_t)e->dur << 8);
            if (p2 == pos)
                h = px(s_t + tl - pos);
            else if (s_t >= p2)
                h = FLIGHT + px(s_t - p2);
            else {
                int d0 = px(tl - pos);
                h = d0 + (int)udivw((uint32_t)(uint16_t)(FLIGHT - d0) * (uint16_t)(s_t >> 4), (unsigned)(p2 >> 4));
            }
            int x2 = key_x(r5_col2[i]);
            x = s_t >= (16L << 8) || s_t >= p2 ? x2 : x + (int)(((int32_t)(int16_t)(x2 - x) * (int16_t)(s_t >> 4)) >> 8);
            if (r5_st[i] == S_GOOD || r5_st[i] == S_LATE)
                end = FLIGHT;           /* 受け止めた */
        }
        int t = h - len;
        if (h > end)
            h = end;
        if (t < 0)
            t = 0;
        if (h < 2 || t >= h)
            continue;
        struct rod *r = &s_r[s_nr++];
        r->x = (int16_t)x;
        r->y0 = (int16_t)(s_caller ? R5_Y0 + t : R5_Y1 - h);
        r->y1 = (int16_t)(s_caller ? R5_Y0 + h - 1 : R5_Y1 - 1 - t);
        r->c = (uint8_t)(8U + (s_caller << 2) + (r5_st[i] >= S_MISS ? 1U : 0U));
        r->len = (uint8_t)(4U + (e->vel >> 3));
    }
    return s_ri < v_ncall && s_ri < MAXROD;
}

/* 棒の塗り 1 回（同じ色で続けて）：影、縁、地、光、頭、強さの線 */
static void rods_pass(unsigned pass)
{
    static const uint8_t col[6] = {3, C_INK, 1, 0, C_WH, 1};
    uint16_t *p;
    if (pass < 2U || pass == 4U)
        color(col[pass]);
    for (unsigned i = 0; i < s_nr; i++) {
        const struct rod *r = &s_r[i];
        int x = r->x, y0 = r->y0, y1 = r->y1;
        if (pass >= 2U && pass != 4U)
            color(r->c + col[pass]);
        p = room(6);
        switch (pass) {
        case 0: p = box(p, ACRTC_OPM_OR, x + 4, y0 + 4, x + 11, y1 + 4); break;
        case 1: p = box(p, 0, x, y0 - 1, x + 8, y1 + 1); break;
        case 2: p = box(p, 0, x + 1, y0, x + 7, y1); break;
        case 3: p = box(p, 0, x + 2, y0, x + 3, y1); break;
        case 4: p = box(p, 0, x + 2, s_caller ? y1 - 1 : y0, x + 6, s_caller ? y1 : y0 + 1); break;
        default: {
            int y = s_caller ? y1 : y0;
            p = box(p, 0, 255 - r->len, y - 1, 254, y);
            break;
        }
        }
        s_lp = p;
    }
}

/* 押した鍵（行の区切りの外なので、領域を広げて描く） */
static void keys(void)
{
    page(base(), 0, 191);
    for (unsigned k = 0; k < 2; k++) {
        const struct man *m = &s_m[k];
        if (!m->kon)
            continue;
        int x = key_x(m->kcol), y = k ? R5_KT : R5_KB;
        color(9U + (k << 2));
        rect(0, x, y + 1, x + 8, y + R5_KH - 2);
        color(8U + (k << 2));
        rect(0, x + 1, y + 1, x + 2, y + R5_KH - 2);
    }
    page(base(), R5_Y0, R5_Y1 - 1);
}

static void man(unsigned k)
{
    const struct man *m = &s_m[k];
    int x = m->x >> 4, d = m->tx - m->x, y = k ? R5_Y0 + R5_MAN + 1 : R5_Y1 - 2;
    unsigned pose = m->hurt ? 6U : m->fire > 1U ? 5U : d > 20 || d < -20 ? (unsigned)(x >> 3) & 3U : 4U;
    put(base(), R5_SHADOW, x + 5, y + 4, R5_Y0, R5_Y1 - 1);
    put(base(), (k ? R5_MAN10 : R5_MAN00) + (pose << 1), x, y, R5_Y0, R5_Y1 - 1);
    if (m->fire > 3U && (v_phase ? k != s_caller : k == s_caller))
        put(base(), m->fire > 5U ? R5_STAR0 : R5_STAR1, key_x(m->kcol) + 4, k ? R5_Y0 + R5_MAN + 4 : R5_Y1 - R5_MAN - 4, R5_Y0, R5_Y1 - 1);
}

/* 受けた光：広がる輪と、飛ぶ線 */
static void burst(void)
{
    static const int8_t dir[10][2] = {{16, 0}, {13, 9}, {5, 15}, {-5, 15}, {-13, 9}, {-16, 0}, {-13, -9}, {-5, -15}, {5, -15}, {13, -9}};
    if (s_fx.age > 15U || s_fx.kind == S_MISS)
        return;
    int x = key_x(s_fx.col) + 4, y = s_fx.side ? R5_Y0 + 24 : R5_Y1 - 1 - 24, r = 5 + (int)s_fx.age * 2;
    color(s_fx.kind == S_GOOD ? C_VISOR : C_YL);
    uint16_t *p = room(14);
    for (unsigned i = 0; i < 2; i++) {
        p[0] = ACRTC_AMOVE;
        p[1] = (uint16_t)x;
        p[2] = (uint16_t)-y;
        p[3] = ACRTC_ELPS | AM;
        p[4] = 5;
        p[5] = 3;
        p[6] = (uint16_t)(r + (int)i);
        p += 7;
    }
    s_lp = p;
    color(C_INK);
    p = room(60);
    for (unsigned i = 0; i < 10; i++) {
        int dx = dir[i][0] * (int16_t)r, dy = dir[i][1] * (int16_t)r;
        p[0] = ACRTC_AMOVE;
        p[1] = (uint16_t)(x + (dx >> 5));
        p[2] = (uint16_t)-(y + (dy >> 5));
        p[3] = ACRTC_ALINE | AM;
        p[4] = (uint16_t)(x + ((dx * 5) >> 6));
        p[5] = (uint16_t)-(y + ((dy * 5) >> 6));
        p += 6;
    }
    s_lp = p;
}

static void verdict(void)
{
    static const uint8_t id[5] = {0, R5_GOOD, R5_LATE, R5_MISS, R5_WRONG};
    if (s_mon_on) {                     /* 外した鍵から出る怪物 */
        int u = s_mon_age < 8U ? (int)s_mon_age * 4 : s_mon_age > 24U ? (32 - (int)s_mon_age) * 4 : 32;
        put(base(), s_mon_side ? R5_MONSTER0 : R5_MONSTER1, key_x(s_mon_col) + 4, s_mon_side ? R5_Y0 + u - 2 : R5_Y1 + 31 - u, R5_Y0, R5_Y1 - 1);
    }
    if (s_fx.age >= 34U || s_fx.kind == S_FLY)
        return;
    int x = s_m[s_fx.side].x >> 4, y = s_fx.side ? R5_Y0 + 14 : R5_Y1 - 30;
    if (s_fx.kind == S_MISS)
        y = s_fx.side ? R5_Y0 + 54 : R5_Y1 - 54;
    else
        x += x > 150 ? -36 : 36;
    if (x < 44)
        x = 44;
    if (x > 200)
        x = 200;
    put(base(), id[s_fx.kind], x, y, R5_Y0, R5_Y1 - 1);
}

/* 1 枚の仕事を 1 つ。続きは 1 */
static int unit(void)
{
    switch (s_u++) {
    case 0:
        heal();
        s_hn = 0;
        return 1;
    case 1:                             /* 上の帯。済んだら、地を頁に */
        if (hud()) {
            s_u = 1;
            return 1;
        }
        advance();
        copy(base(), BG, MW, 192);
        page(base(), R5_Y0, R5_Y1 - 1);
        s_nr = s_ri = s_pass = 0;
        return 1;
    case 2:
        lines();
        if (s_mon_on && s_mon_age < 16U && !(s_mon_age & 4U)) {        /* 外した列が裏返る */
            int x = key_x(s_mon_col);
            color(3);
            rect(ACRTC_OPM_EOR, x, R5_Y0, x + 8, R5_Y1 - 1);
        }
        return 1;
    case 3:
        if (s_on && rods_at(3))
            s_u = 3;
        return 1;
    case 4:
        if (s_nr) {
            rods_pass(s_pass);
            if (++s_pass < 6U)
                s_u = 4;
        }
        return 1;
    case 5:
        keys();
        return 1;
    case 6:
        man(s_caller);                  /* 返す人を手前に */
        return 1;
    case 7:
        man(s_caller ^ 1U);
        return 1;
    case 8:
        burst();
        return 1;
    default:
        verdict();
        return 0;
    }
}

/* ---------------------------------------------------------------- 場面の出し入れ */

enum { ST_OFF, ST_LOADBG, ST_SHOW, ST_RUN, ST_LEAVE, ST_DESK };
enum { PH_IDLE, PH_BUILD, PH_DRAIN };
static uint8_t s_st, s_ph, s_front;     /* 場面の段、1 枚の段、見せている頁 */
static uint8_t s_free;                  /* 替えたのが表示の外：前の頁はもう映らない */
static uint32_t s_flipf;
static uint8_t s_desk;
uint8_t g_roll_show;                    /* この場面の頁と色を見せている（screen.c の色の書込みが見る） */
uint16_t g_roll_pal[12];                /* 番号 4〜15 */

static int want(void)
{
    return g_duel.on && v_roll_view;
}

static void flip(unsigned pg)
{
    unsigned l = REG_VIDEO_LINE;
    acrtc_write_reg(ACRTC_SAR1L, pg ? PAGE1 : 0U);
    s_front = (uint8_t)pg;
    s_flipf = bios_frame;
    s_free = l > VIDEO_TOP_RASTER + 192U || l < VIDEO_TOP_RASTER - 6U;
    s_hold = 1;
}

static int flipped(void)
{
    return s_free || bios_frame != s_flipf;
}

static void colors(void)
{
    for (unsigned i = 0; i < 12; i++)
        g_roll_pal[i] = r5_pal[i];
    for (unsigned k = 0; k < 2; k++)
        for (unsigned i = 0; i < 3; i++)
            g_roll_pal[4U + (k << 2) + i] = r5_seat[s_side[k] & 3U][i];
}

/* 段の色：拍の頭で紙が少し明るくなる */
void roll_frame(void)
{
    colors();
    unsigned lit = v_role > R_CUE && (v_clk < 5U || (v_clk >= 24U && v_clk < 27U) || (v_clk >= 48U && v_clk < 51U) || (v_clk >= 72U && v_clk < 75U));
    for (unsigned k = 0; k < R5_NLANE; k++)
        for (unsigned i = 0; i < 3; i++) {
            uint16_t c = r5_lane[k][i];
            if (lit && k && k + 1U < R5_NLANE && i < 2U)
                c = (uint16_t)(c + 0x111U);
            g_lane_col[k][i] = c;
        }
}

static void lanes_mine(void)
{
    uint16_t sr = fc85_irq_disable();
    for (unsigned k = 0; k < R5_NLANE; k++)
        g_lane_line[k] = (uint8_t)(VIDEO_TOP_RASTER + (k ? r5_laney[k] - 2U : 0U));
    roll_frame();
    g_roll_show = 1;
    fc85_irq_restore(sr);
}

/* 映像が止まっていた：VRAM は崩れている */
void roll_lost(void)
{
    if (s_st >= ST_LOADBG && s_st <= ST_RUN) {
        s_ld = 0;
        s_lrow = 0;
        s_lp = s_lbase;                 /* 描きかけの列は捨てる */
        s_st = ST_LOADBG;
        s_ph = PH_IDLE;
    }
}

int roll_active(void)
{
    return s_st != ST_OFF || want();
}

/* 次の 1 枚を始める */
static void next(void)
{
    s_back = s_front ^ 1U;
    s_u = 0;
    s_ph = PH_BUILD;
    v_roll_words = 0;
}

/* 仕事を 1 つ。することがなければ 0（ACRTC か次のフレームを待っている） */
int roll_work(void)
{
    if (dma_busy() && (s_st != ST_RUN || s_ph != PH_BUILD))
        return 0;
    switch (s_st) {
    case ST_OFF:
        s_seg = 0;
        s_hold = 0;
        seg_open();
        s_ld = 0;
        s_lrow = 0;
        s_front = 0;
        s_fx.age = 0xFF;
        s_mon_on = 0;
        for (unsigned k = 0; k < 2; k++)
            s_m[k].x = s_m[k].tx = 120 << 4;
        s_fr = (uint16_t)bios_frame;
        s_st = ST_LOADBG;
        return 1;
    case ST_LOADBG:                     /* 地の写しと描く物を運ぶ（卓の画面を見せたまま） */
        if (synth_fab_busy())
            return 0;
        if (!carry(s_ld, &s_lrow, LOADROWS)) {
            s_lrow = 0;
            if (++s_ld >= R5_NLOAD) {
                v_roll_loads++;
                s_st = ST_SHOW;
            }
        }
        kick();
        return 1;
    case ST_SHOW:
        s_hi = 0;
        s_hrow = 0;
        hud_inval();
        s_st = ST_RUN;
        next();
        return 1;
    case ST_RUN:
        if (s_ph == PH_BUILD) {
            unsigned l = REG_VIDEO_LINE, u = s_u;
            if (!unit())
                s_ph = PH_DRAIN;
            if (s_lp - s_lbase > KICK_WORDS)
                kick();
            unsigned e = REG_VIDEO_LINE;
            e = e >= l ? e - l : e + VIDEO_RASTERS - l;
            if (e > v_roll_max[u])
                v_roll_max[u] = (uint16_t)e;
            return 1;
        }
        if (s_ph == PH_DRAIN) {
            if (s_lp != s_lbase)
                return kick();
            flip(s_back);
            if (!g_roll_show)
                lanes_mine();
            v_roll_pics++;
            uint32_t d = v_lines - s_adv + VIDEO_RASTERS / 2U;
            if (d > 4U * VIDEO_RASTERS)
                d = 4U * VIDEO_RASTERS;
            s_lead = (uint16_t)((s_lead * 3U + (unsigned)d + 2U) >> 2);
            if (want())
                next();                 /* 頁が替わるのを待つ間に、次の列を書く */
            else
                s_st = ST_LEAVE;
        }
        return 1;
    case ST_LEAVE:                      /* 頁 1 を見せたまま、頁 0 に卓の画面を描き直す */
        if (!flipped())
            return 0;
        if (s_front == 0)
            copy(PAGE1, 0, MW, 192);
        if (s_front != 2) {
            page(0, 0, 191);            /* 原点を BIOS の画面に戻す */
            if (!kick()) {
                s_lp = s_lbase;
                return 0;
            }
            s_front = 2;                /* 写し終えたら替える */
            return 1;
        }
        flip(1);
        s_desk = 0;
        s_st = ST_DESK;
        return 1;
    default:
        if (!flipped())
            return 0;
        if (screen_desk_step(s_desk++))
            return 1;
        flip(0);
        g_roll_show = 0;
        screen_desk_back();
        s_st = ST_OFF;
        return 1;
    }
}
