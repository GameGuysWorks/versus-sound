/* gfx.c：画面（README.md §06）。
 *
 * 「機械どうしの掛け合い」を、1985 年の音楽のワークステーションの画面として見せる。ACRTC の分割画面で 3 つ：
 *   - 上画面（DN 0、16 行）：自分の席の札、台数、小節、時計（INT・EXT・STP と速さ）、便りの灯（RX・TX）。
 *   - 基本画面（DN 1、146 行）：番の札（REC・MON・PLAY・STBY・CUE・STOP。3 倍の字）、点（2 倍の字）、
 *     スコープ（自分の音の波形。ACRTC の折れ線を 3 本、ラスタのパレットで明るさを回して残光にする）、
 *     呼びの格子と返しの格子（8 ステップ×打つ種類 4。呼ぶ側が打つと上の格子が埋まり、返す側の格子が下で
 *     埋まる。返しの的、合った・遅れた・外れた・余計を升の形と色で）、見える音（自分の音の帯 16 本の柱と山の
 *     印、柱の上に聞いたほかの席の音をその席の暗い色で重ね、左に席ごとの計り 4 本、右に出口の計り。柱は一色の
 *     矩形で、縦の階調はラスタのパレット）。
 *   - 下画面（DN 2、30 行）：MIDI の便り（RX・TX）を 16 進と言葉で 1 行ずつ。12 行の輪を VRAM に置き、SAR2 を
 *     毎フレーム少しずつ進めて縦にスクロールする（ハードのスクロール。描くのは新しい行だけ）。
 * 再生の線は ACRTC のグラフィックカーソル（色の番号を $F と XOR する本機の回路）で、レジスタを書くだけで動く。
 * 見える音の柱は、1 回の描きで半分ずつ（音が立ち上がった描きは全部）、高さの変わった所だけを ACRTC の AFRCT で
 * 足すか地の色で消す。
 *
 * 描き方：1 頁の画面に、変わった所だけを描く（字、升の列、スコープ、便りの行）。描く列は Staging RAM に 2 つの
 * 区切り（$8000・$C000）を交互に書き、ACRTC のコマンドの DMA（CCR の CDM、Data Fabric のチャネル 1、port 0 →
 * port 1）で流す。68000 が次の区切りを書く間に、ACRTC が前の区切りを描く。列に DWT・DRD・DMOD を入れない。
 *
 * 崩れから戻す（ベンド点。README.md §06）：
 *   - 画面を段（上の帯、番の札とスコープ、呼びの格子、返しの格子、見える音、便りの窓）に分け、約 0.4 秒ごとに
 *     1 つの段を描き直す（約 2.4 秒で全部）。描き直しは裏の組み立て場（VRAM_BACK）に今の様子から描き、CPY で表に写すので、
 *     崩れていなければ見た目は変わらない（ちらつかない）。描き直しは描きの初めに積み、ACRTC が写している間に
 *     68000 がほかの列を組む。
 *   - 字の型（明るい字と暗い字）は、文字 ROM から少しずつ読み直す（約 2.4 秒で全部）。文字 ROM の線を崩すと
 *     字が崩れ、戻すと字も戻る。大きな字（番の札、点）は描くたびに文字 ROM を読む。
 *   - VRAM の使わない所に決まった 4 語を置き、約 0.4 秒ごとに読み返す。違っていれば（映像のクロックを止めると
 *     VRAM が崩れる）、表示のレジスタを書き直し、字の型を読み直して全部を描き直す。DMA が 8 フレームより
 *     終わらなければ（崩れた列で止まっている）打ち切って同じようにする。
 *
 * 68000 の手間：欄の字は値が変わったフレームだけ組み、ラスタの色は起動のときに混ぜた表から引く。1 フレームに
 * 1 つの列を作り、毎フレームに近い回数で描き直す（README.md §06）。列は主のループの 1 回に 1 つの仕事ずつ組み、
 * することのない仕事は同じ回で飛ばす。
 */
#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "fabric.h"
#include "fc85.h"
#include "vs.h"

#define W_RWPH   (ACRTC_WPR | ACRTC_P_RWPH)
#define W_RWPL   (ACRTC_WPR | ACRTC_P_RWPL)
#define AM       0x0040U                /* 領域の外は描かない（AREA 010） */
#define CPY_DOWN 0x0100U                /* DSD＝001：先は X＋、行は下へ */

#define CMD_CH    1U
#define SEG_WORDS 7680U
/* 列がこの語数を超えたら、DMA が空いていれば先に流す（ACRTC の描きを 68000 の組み立てと重ねる） */
#define KICK_WORDS 64
static const uint16_t s_seg_addr[2] = {0x8000U, 0xC000U};

uint16_t v_cmd_words, v_cmd_max, v_draws, v_dma_err, v_repaints, v_vram_lost;
uint16_t v_cursor_x;            /* 再生の線の x（試験が読む） */
uint8_t v_mode = 0xFF;          /* 描いてある番の札（M_*） */
uint16_t v_prof[11];            /* 仕事ごとにかかったラスタのいちばん多いとき（重さを見る。10 は画の型） */
struct look g_look;

static uint8_t s_seg;                   /* 書いている区切り */
static uint16_t *s_lbase, *s_lp, *s_lend;
static uint8_t s_dma;                   /* DMA が走っている */
static uint32_t s_dma_frame;
static uint16_t s_frame_words;
static unsigned s_color = 0xFFFF;
static unsigned s_org = 0xFFFF;
static uint8_t s_reinit;                /* 表示のレジスタを書き直す */

static inline uint16_t rwph(unsigned dn, unsigned a)
{
    return (uint16_t)((dn << 14) | ((a >> 12) & 0xFFU));
}
static inline uint16_t lo12(unsigned a)
{
    return (uint16_t)((a & 0xFFFU) << 4);
}
static inline uint16_t sah(unsigned a)
{
    return (uint16_t)((a >> 12) & 0xFFU);
}

/* ---------------------------------------------------------------- 描く列と DMA */

static void seg_open(void)
{
    s_lbase = (uint16_t *)(STAGING + s_seg_addr[s_seg]);
    s_lp = s_lbase;
    s_lend = s_lbase + SEG_WORDS;
}

/* DMA を打ち切る（終わらないとき）。表示のレジスタと画面を後で戻す */
static void dma_abort(void)
{
    acrtc_abort();
    fab_stop(CMD_CH);
    acrtc_write_reg(ACRTC_CCR, (uint16_t)(acrtc_read_reg(ACRTC_CCR) & ~ACRTC_CCR_CDM));
    s_dma = 0;
    v_dma_err++;
    s_reinit = 1;
    s_seg ^= 1;
    seg_open();
    s_seg ^= 1;
    seg_open();
}

/* DMA が終わったかを見る。終わっていれば CDM を下ろす。1 はまだ走っている */
static int dma_busy(void)
{
    if (!s_dma)
        return 0;
    unsigned st = fab_status(CMD_CH);
    uint16_t sr = REG_ACRTC_SR;
    if (st & (FAB_ST_DONE | FAB_ST_ERROR)) {
        if (sr & ACRTC_SR_CER) {
            acrtc_abort();
            v_dma_err++;
        } else if ((sr & (ACRTC_SR_WFE | ACRTC_SR_CED)) != (ACRTC_SR_WFE | ACRTC_SR_CED)) {
            goto busy;
        }
        fab_stop(CMD_CH);
        acrtc_write_reg(ACRTC_CCR, (uint16_t)(acrtc_read_reg(ACRTC_CCR) & ~ACRTC_CCR_CDM));
        s_dma = 0;
        return 0;
    }
busy:
    if (bios_frame - s_dma_frame > 8U) {    /* 映像が戻ってからも終わらない：崩れた列で止まっている */
        dma_abort();
        return 0;
    }
    return 1;
}

/* 今の区切りを流し、もう 1 つの区切りに書き始める（DMA が止まっているときだけ呼ぶ） */
static void kick(void)
{
    unsigned n = (unsigned)(s_lp - s_lbase);
    if (!n)
        return;
    __asm__ volatile("" ::: "memory");
    acrtc_write_reg(ACRTC_CCR, (uint16_t)(acrtc_read_reg(ACRTC_CCR) | ACRTC_CCR_CDM));
    const struct fab_xfer x = {.src = PORT_STAGING, .dst = PORT_ACRTC, .src_addr = s_seg_addr[s_seg],
                               .count = (uint16_t)n, .src_step = 2, .format = FMT_16_16, .trigger = TRG_NOW};
    fab_set(CMD_CH, &x);
    fab_start(CMD_CH);
    s_dma = 1;
    s_dma_frame = bios_frame;
    s_frame_words = (uint16_t)(s_frame_words + n);
    s_seg ^= 1;
    seg_open();
}

/* n 語を書ける所（区切りが満ちたら、前の DMA を待って流す。1 フレームの列は区切りより短いので、ふつうは
 * 待たない） */
static uint16_t *room(unsigned n)
{
    if (s_lp + n > s_lend) {
        while (dma_busy()) {
        }
        kick();
    }
    return s_lp;
}

/* 画の型（views.c）が列に語を直に書く */
HOT_INL uint16_t *g_room(unsigned n)
{
    return room(n);
}

HOT_INL void g_end(uint16_t *p)
{
    s_lp = p;
}

/* 列の頭：色と原点の写しを捨てる（その列で必ず書く） */
void g_reset(void)
{
    s_color = 0xFFFF;
    s_org = 0xFFFF;
}

/* ---------------------------------------------------------------- 描く道具（列に足す） */

HOT_INL void g_color(unsigned c)
{
    if (c == s_color)
        return;
    uint16_t *p = room(4);
    uint16_t v = (uint16_t)((c & 15U) * 0x1111U);
    p[0] = ACRTC_WPR | ACRTC_P_CL0;
    p[1] = v;
    p[2] = ACRTC_WPR | ACRTC_P_CL1;
    p[3] = v;
    s_lp = p + 4;
    s_color = c;
}

/* 図形の原点（ORG）を語番地 addr に、描ける所を rows 行に。座標は原点からの x と行（下へ） */
static void g_org_rows(unsigned addr, unsigned rows)
{
    if (addr == s_org)
        return;
    uint16_t *p = room(11);
    p[0] = ACRTC_ORG;
    p[1] = rwph(1, addr);
    p[2] = lo12(addr);
    p[3] = ACRTC_WPR | ACRTC_P_ADR_XMIN;
    p[4] = 0;
    p[5] = ACRTC_WPR | ACRTC_P_ADR_YMIN;
    p[6] = (uint16_t)-(int)(rows - 1U);
    p[7] = ACRTC_WPR | ACRTC_P_ADR_XMAX;
    p[8] = 255;
    p[9] = ACRTC_WPR | ACRTC_P_ADR_YMAX;
    p[10] = 0;
    s_lp = p + 11;
    s_org = addr;
}

static void g_org(unsigned addr)
{
    g_org_rows(addr, BASE_H);
}

/* 画の型の頁（256×192） */
void g_page(unsigned addr)
{
    g_org_rows(addr, VIEW_ROWS);
}

/* 語番地 addr から words 語・rows 行を色 c で埋める（CLR） */
static void g_clear(unsigned addr, unsigned words, unsigned rows, unsigned c)
{
    uint16_t *p = room(8);
    p[0] = W_RWPH;
    p[1] = rwph(1, addr);
    p[2] = W_RWPL;
    p[3] = lo12(addr);
    p[4] = ACRTC_CLR;
    p[5] = (uint16_t)((c & 15U) * 0x1111U);
    p[6] = (uint16_t)(words - 1U);
    p[7] = (uint16_t)-(int)(rows - 1U);
    s_lp = p + 8;
}

/* src から dst へ words 語・rows 行を写す。op が 0 なら CPY（置き換え）、ほかは SCPY の演算 */
static void g_copy(unsigned dst, unsigned src, unsigned words, unsigned rows, unsigned op)
{
    uint16_t *p = room(9);
    p[0] = W_RWPH;
    p[1] = rwph(1, dst);
    p[2] = W_RWPL;
    p[3] = lo12(dst);
    p[4] = op ? (uint16_t)(ACRTC_SCPY | CPY_DOWN | op) : (uint16_t)(ACRTC_CPY | CPY_DOWN);
    p[5] = sah(src);
    p[6] = lo12(src);
    p[7] = (uint16_t)(words - 1U);
    p[8] = (uint16_t)-(int)(rows - 1U);
    s_lp = p + 9;
}

HOT_INL void g_line(int x0, int y0, int x1, int y1)
{
    uint16_t *p = room(6);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)x0;
    p[2] = (uint16_t)-y0;
    p[3] = ACRTC_ALINE | AM;
    p[4] = (uint16_t)x1;
    p[5] = (uint16_t)-y1;
    s_lp = p + 6;
}

HOT_INL void g_rect(int x0, int y0, int x1, int y1)
{
    uint16_t *p = room(6);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)x0;
    p[2] = (uint16_t)-y0;
    p[3] = ACRTC_AFRCT | AM;
    p[4] = (uint16_t)x1;
    p[5] = (uint16_t)-y1;
    s_lp = p + 6;
}

/* 矩形の縁（ARCT） */
void g_box(int x0, int y0, int x1, int y1)
{
    uint16_t *p = room(6);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)x0;
    p[2] = (uint16_t)-y0;
    p[3] = ACRTC_ARCT | AM;
    p[4] = (uint16_t)x1;
    p[5] = (uint16_t)-y1;
    s_lp = p + 6;
}

void g_fill(unsigned addr, unsigned words, unsigned rows, unsigned c)
{
    g_clear(addr, words, rows, c);
}

/* 語番地 addr から words 語・rows 行に、列に続けて書く語を DWT で書く（DDM は 0 なので、語は列から ACRTC の
 * FIFO に入る）。語を書く所を返す。呼ぶ側が words×rows 語を書いて g_end */
uint16_t *g_dwt(unsigned addr, unsigned words, unsigned rows)
{
    uint16_t *p = room(7U + words * rows);
    p[0] = W_RWPH;
    p[1] = rwph(1, addr);
    p[2] = W_RWPL;
    p[3] = lo12(addr);
    p[4] = ACRTC_DWT;
    p[5] = (uint16_t)(words - 1U);
    p[6] = (uint16_t)-(int)(rows - 1U);
    return p + 7;
}

HOT_INL void g_copy_rect(unsigned dst, unsigned src, unsigned words, unsigned rows)
{
    g_copy(dst, src, words, rows, 0);
}

void g_copy_op(unsigned dst, unsigned src, unsigned words, unsigned rows, unsigned op)
{
    g_copy(dst, src, words, rows, op);
}

/* 今の区切りに、DMA を待たずに書ける語の数 */
unsigned g_left(void)
{
    return (unsigned)(s_lend - s_lp);
}

/* 円（CRCL。中心 x, y、半径 r） */
void g_circle(int x, int y, int r)
{
    uint16_t *p = room(5);
    p[0] = ACRTC_AMOVE;
    p[1] = (uint16_t)x;
    p[2] = (uint16_t)-y;
    p[3] = ACRTC_CRCL | AM;
    p[4] = (uint16_t)r;
    s_lp = p + 5;
}

/* ---------------------------------------------------------------- 字 */

static const uint8_t *glyph(uint8_t code)
{
    static uint8_t g[8];
    const volatile uint8_t *s = (const volatile uint8_t *)(CHAR_ROM + 16UL * code);
    for (unsigned r = 0; r < 8; r++)
        g[r] = s[2 * r];        /* 上位レーン（偶数番地）の byte */
    return g;
}

/* 大きな字：点の横の並びを矩形で塗る（今の色で。描くたびに文字 ROM を読む） */
void big_char(int x, int y, char c, int sc)
{
    const uint8_t *g = glyph((uint8_t)c);
    int y0 = y;
    for (unsigned r = 0; r < 8; r++, y0 += sc) {
        unsigned b = g[r];
        int px = x;
        while (b & 0xFFU) {
            if (!(b & 0x80U)) {
                b <<= 1;
                px += sc;
                continue;
            }
            int x0 = px;
            while (b & 0x80U) {
                b <<= 1;
                px += sc;
            }
            g_rect(x0, y0, px - 1, y0 + sc - 1);
        }
    }
}

/* 字形の 4 bit（bit 3 が左）を、左の画素が下位ニブルの語の型（$F が点） */
static const uint16_t nib_mask[16] = {
    0x0000, 0xF000, 0x0F00, 0xFF00, 0x00F0, 0xF0F0, 0x0FF0, 0xFFF0,
    0x000F, 0xF00F, 0x0F0F, 0xFF0F, 0x00FF, 0xF0FF, 0x0FFF, 0xFFFF,
};

/* 字の型の 1 切れ（8 字）を文字 ROM から読み直す：明るい字（色 15）と暗い字（色 4）の 2 つの型に DWT を FIFO で
 * 送る（DMA が止まっているときだけ。コマンドの DMA の列に DWT を入れない） */
#define FONT_CHUNKS 12U
static void font_chunk(unsigned k)
{
    static uint16_t buf[7 + 16 * 8];
    static uint8_t rows[8][8];
    unsigned idx0 = k * 8U;
    for (unsigned i = 0; i < 8; i++) {
        const uint8_t *g = glyph((uint8_t)(32U + idx0 + i));
        for (unsigned r = 0; r < 8; r++)
            rows[i][r] = g[r];
    }
    for (unsigned dim = 0; dim < 2; dim++) {
        unsigned a = (dim ? VRAM_FONTD : VRAM_FONT) + (idx0 >> 5) * 8U * MW + (idx0 & 31U) * 2U;
        uint16_t ink = dim ? (uint16_t)(C_DIM * 0x1111U) : (uint16_t)(C_TEXT * 0x1111U);
        uint16_t *w = buf;
        *w++ = W_RWPH;
        *w++ = rwph(1, a);
        *w++ = W_RWPL;
        *w++ = lo12(a);
        *w++ = ACRTC_DWT;
        *w++ = 15;
        *w++ = (uint16_t)-7;
        for (unsigned r = 0; r < 8; r++)
            for (unsigned i = 0; i < 8; i++) {
                uint8_t b = rows[i][r];
                *w++ = (uint16_t)(nib_mask[b >> 4] & ink);
                *w++ = (uint16_t)(nib_mask[b & 15] & ink);
            }
        acrtc_send(buf, (unsigned)(w - buf));
    }
}

/* VRAM の見張り：使わない所に決まった 4 語を書いておき、ときどき読み返す。映像のクロックを止めると VRAM の
 * 中身は崩れる（リフレッシュが止まる）ので、違っていたら表示のレジスタと画面を全部描き直す。FIFO で読み書き
 * するので、DMA が止まっているときだけ呼ぶ */
#define VRAM_SENT VRAM_WORDS
static const uint16_t s_sent[4] = {0x5A3CU, 0xC3A5U, 0x0FF0U, 0x9669U};

COLD static void sentinel_write(void)
{
    if (acrtc_write_rect(VRAM_SENT, 4, 1, ACRTC_DWT))
        acrtc_send(s_sent, 4);
    acrtc_wait();
}

static int sentinel_ok(void)
{
    if (!acrtc_read_rect(VRAM_SENT, 4, 1))
        return 0;
    int ok = 1;
    for (unsigned i = 0; i < 4; i++) {
        uint16_t w;
        if (!acrtc_get(&w))
            return 0;
        ok &= w == s_sent[i];
    }
    acrtc_abort();                      /* FIFO で読む DRD は最後の語の後で止まったままになる（ABT で抜ける） */
    return ok;
}

static unsigned font_addr(char c, unsigned dim)
{
    unsigned idx = (unsigned)(uint8_t)c - 32U;
    if (idx >= 96)
        idx = 0;
    return (dim ? VRAM_FONTD : VRAM_FONT) + (idx >> 5) * 8U * MW + (idx & 31U) * 2U;
}

/* 頁 base の (x, y) に明るい字（色 15）を字の型から写す。x は 4 の倍数 */
void g_text(unsigned base, int x, int y, const char *s)
{
    unsigned a = base + (unsigned)y * MW + (unsigned)x / 4U;
    for (; *s; s++, a += 2U)
        g_copy(a, font_addr(*s, 0), 2, 8, 0);
}

/* ---------------------------------------------------------------- 字の欄 */

enum { FS_BRIGHT, FS_DIM, FS_CHIP };
enum { SC_HUD, SC_BASE };
struct fdef {
    uint8_t scr, x, y, len, style;
};
enum {
    F_U, F_OF, F_N, F_BARL, F_BAR, F_CLK, F_BPM, F_RX, F_TX,
    F_SCL,
    F_AU, F_AL, F_AN, F_AS,
    F_BU, F_BL, F_BML, F_BM, F_BOF, F_BE, F_BCL, F_BC,
    F_LA0, F_LA1, F_LA2, F_LA3, F_LB0, F_LB1, F_LB2, F_LB3,
    F_COUNT
};
#define FMAX 6
static const struct fdef s_fdef[F_COUNT] = {
    [F_U] = {SC_HUD, 4, 4, 2, FS_CHIP},
    [F_OF] = {SC_HUD, 28, 4, 2, FS_DIM},
    [F_N] = {SC_HUD, 48, 4, 1, FS_BRIGHT},
    [F_BARL] = {SC_HUD, 64, 4, 3, FS_DIM},
    [F_BAR] = {SC_HUD, 92, 4, 3, FS_BRIGHT},
    [F_CLK] = {SC_HUD, 124, 4, 3, FS_DIM},
    [F_BPM] = {SC_HUD, 152, 4, 3, FS_BRIGHT},
    [F_RX] = {SC_HUD, 188, 4, 2, FS_DIM},
    [F_TX] = {SC_HUD, 220, 4, 2, FS_DIM},
    [F_SCL] = {SC_BASE, 108, ST_Y + 3, 5, FS_DIM},
    [F_AU] = {SC_BASE, 4, CAPA_Y + 1, 2, FS_CHIP},
    [F_AL] = {SC_BASE, 28, CAPA_Y + 1, 6, FS_DIM},
    [F_AN] = {SC_BASE, 84, CAPA_Y + 1, 2, FS_BRIGHT},
    [F_AS] = {SC_BASE, 212, CAPA_Y + 1, 3, FS_BRIGHT},
    [F_BU] = {SC_BASE, 4, CAPB_Y + 1, 2, FS_CHIP},
    [F_BL] = {SC_BASE, 28, CAPB_Y + 1, 4, FS_DIM},
    [F_BML] = {SC_BASE, 72, CAPB_Y + 1, 5, FS_DIM},
    [F_BM] = {SC_BASE, 116, CAPB_Y + 1, 1, FS_BRIGHT},
    [F_BOF] = {SC_BASE, 128, CAPB_Y + 1, 2, FS_DIM},
    [F_BE] = {SC_BASE, 148, CAPB_Y + 1, 1, FS_BRIGHT},
    [F_BCL] = {SC_BASE, 172, CAPB_Y + 1, 5, FS_DIM},
    [F_BC] = {SC_BASE, 216, CAPB_Y + 1, 2, FS_BRIGHT},
    [F_LA0] = {SC_BASE, 8, GRIDA_Y, 3, FS_BRIGHT},
    [F_LA1] = {SC_BASE, 8, GRIDA_Y + 8, 3, FS_BRIGHT},
    [F_LA2] = {SC_BASE, 8, GRIDA_Y + 16, 3, FS_BRIGHT},
    [F_LA3] = {SC_BASE, 8, GRIDA_Y + 24, 3, FS_BRIGHT},
    [F_LB0] = {SC_BASE, 8, GRIDB_Y, 3, FS_BRIGHT},
    [F_LB1] = {SC_BASE, 8, GRIDB_Y + 8, 3, FS_BRIGHT},
    [F_LB2] = {SC_BASE, 8, GRIDB_Y + 16, 3, FS_BRIGHT},
    [F_LB3] = {SC_BASE, 8, GRIDB_Y + 24, 3, FS_BRIGHT},
};
static char s_fwant[F_COUNT][FMAX], s_fshown[F_COUNT][FMAX];
static uint8_t s_fdirty[F_COUNT];       /* 出す字が替わった欄（字の仕事はこの欄だけを見る） */

/* 欄 f を描く（base は上の帯なら VRAM_HUD、基本画面なら VRAM_BASE。裏に組むときは VRAM_BACK）。force なら
 * 全部を描く。描いた字の数 */
static unsigned field_draw(unsigned f, unsigned base, int force)
{
    const struct fdef *d = &s_fdef[f];
    char *want = s_fwant[f], *shown = s_fshown[f];
    unsigned row = base + d->y * MW, n = 0;
    if (d->style == FS_CHIP) {
        int same = !force;
        for (unsigned i = 0; i < d->len && same; i++)
            same = want[i] == shown[i];
        if (same)
            return 0;
        int blank = 1;
        for (unsigned i = 0; i < d->len; i++)
            blank &= want[i] == ' ';
        g_clear(row + (d->x - 4U) / 4U, d->len * 2U + 2U, 8, blank ? C_BG : C_ON);
        for (unsigned i = 0; i < d->len; i++) {
            shown[i] = want[i];
            if (want[i] != ' ')
                g_copy(row + d->x / 4U + i * 2U, font_addr(want[i], 0), 2, 8, ACRTC_OPM_OR);
        }
        return d->len + 1U;
    }
    for (unsigned i = 0; i < d->len; i++) {
        if (!force && want[i] == shown[i])
            continue;
        shown[i] = want[i];
        g_copy(row + d->x / 4U + i * 2U, font_addr(want[i], d->style == FS_DIM), 2, 8, 0);
        n++;
    }
    return n;
}

static void fset(unsigned f, const char *s)
{
    char *w = s_fwant[f];
    unsigned len = s_fdef[f].len;
    uint8_t d = 0;
    for (unsigned i = 0; i < len; i++) {
        char c = *s ? *s++ : ' ';
        if (w[i] != c) {
            w[i] = c;
            d = 1;
        }
    }
    s_fdirty[f] |= d;
}

static void fnum(unsigned f, unsigned v)
{
    static const uint16_t pw[5] = {10000, 1000, 100, 10, 1};
    char *w = s_fwant[f];
    unsigned len = s_fdef[f].len;
    uint8_t d = 0;
    for (unsigned i = 5U - len; i < 5; i++) {
        char c = '0';
        while (v >= pw[i]) {
            v -= pw[i];
            c++;
        }
        if (*w != c) {
            *w = c;
            d = 1;
        }
        w++;
    }
    s_fdirty[f] |= d;
}

static void fblank(unsigned f)
{
    fset(f, "");
}

/* ---------------------------------------------------------------- 格子の様子 */

static uint8_t s_a[SLOTS];      /* 呼びの格子：種類（0 は空） */
static uint8_t s_tgt[SLOTS];    /* 返しの的：種類 */
static uint8_t s_hit[SLOTS];    /* 返しの打：種類 */
static uint8_t s_hitk[SLOTS];   /* 返しの打の形 K_* */
static uint8_t s_dirty[2];      /* 描き直す列（ステップのビット） */
static uint8_t s_src_a;         /* SRC_* */
static uint8_t s_answer_bar;    /* 返しの小節（MATCH を出す） */
static uint8_t s_rx_good;       /* 聞いた判定の GOOD の数 */
static uint8_t s_rx_heard;      /* 返す席の判定を聞いた（この小節） */

/* 席ごとの 4 つの音の名前（格子の段と便りの窓。仮） */
static const char s_voice[4][4][4] = {
    {"BD", "SD", "HH", "CP"},
    {"E2", "E3", "B2", "D3"},
    {"HA", "HEY", "HO", "YEA"},
    {"E4", "G4", "B4", "D5"},
};

/* 画の型が読む格子の様子と言葉 */
void scr_gridv(struct gridv *g)
{
    g->a = s_a;
    g->tgt = s_tgt;
    g->hit = s_hit;
    g->hitk = s_hitk;
    g->verdict = g_look.verdict;
}

const char *scr_voice(unsigned seat, unsigned type)
{
    return seat < 4 && type >= 1 && type <= 4 ? s_voice[seat][type - 1U] : "";
}

static void column(unsigned g, unsigned s)
{
    int x0 = GRID_X + STEP_PX * (int)s, x1 = x0 + CELL_W - 1;
    int gy = g ? (int)GRIDB_Y : (int)GRIDA_Y;
    unsigned on = g ? 0U : s_a[s];
    const int hb = (int)CELL_H - 1;
    for (unsigned r = 0; r < 4; r++) {
        int y0 = gy + (int)(ROW_H * r) + 1;
        g_color(on == r + 1U ? C_ON : C_CELL);
        g_rect(x0, y0, x1, y0 + hb);
    }
    if (!g)
        return;
    if (s_tgt[s]) {
        int y0 = gy + (int)(ROW_H * (s_tgt[s] - 1U)) + 1;
        unsigned j = g_look.verdict[s];
        g_color(j == J_MISS ? C_ERR : C_TGT);
        g_box(x0, y0, x1, y0 + hb);
        g_box(x0 + 1, y0 + 1, x1 - 1, y0 + hb - 1);
    }
    if (s_hit[s]) {
        int y0 = gy + (int)(ROW_H * (s_hit[s] - 1U)) + 1;
        switch (s_hitk[s]) {
        case K_GOOD:
            g_color(C_ON);
            g_rect(x0, y0, x1, y0 + hb);
            break;
        case K_LATE:            /* 遅れ：升の右に寄せて */
            g_color(C_WARN);
            g_rect(x0 + 8, y0, x1, y0 + hb);
            break;
        default:                /* 外れ・余計：割れた升 */
            g_color(C_ERR);
            g_rect(x0, y0, x1, y0 + hb);
            g_color(C_CELL);
            g_rect(x0, y0 + 2, x1, y0 + 3);
            break;
        }
    }
}

/* ---------------------------------------------------------------- 番の札と点 */

static const char *const s_mode_word[6] = {"CUE", "REC", "MON", "PLAY", "STBY", "STOP"};
#define BLOCK_W 26U                     /* 語（104 画素） */
#define BLOCK_Y (ST_Y + 2U)
#define BLOCK_H 26U
#define SCORE_X 108
#define SCORE_Y (ST_Y + 12U)
static uint8_t s_mode_want;
static char s_score_want[5], s_score_shown[5];

static unsigned mode_now(void)
{
    if (!v_play)
        return M_STOP;
    if (v_bar < 0)
        return M_CUE;
    switch (v_role) {
    case R_CALL: return M_REC;
    case R_LISTEN: return M_MON;
    case R_ANSWER: return M_PLAY;
    default: return M_STBY;
    }
}

const char *scr_mode_word(void)
{
    return s_mode_word[mode_now()];
}

static unsigned slen(const char *s)
{
    unsigned n = 0;
    while (s[n])
        n++;
    return n;
}

/* 番の札を 1 段描く（step 0 で地、1 から字を 1 つずつ）。終わったら 0 */
static int mode_draw(unsigned base, unsigned m, unsigned step)
{
    const char *w = s_mode_word[m < 6 ? m : 0];
    unsigned n = slen(w);
    if (step == 0) {
        g_clear(base + BLOCK_Y * MW, BLOCK_W, BLOCK_H, C_BLOCK);
        return 1;
    }
    unsigned i = step - 1U;
    if (i >= n)
        return 0;
    int x0 = (int)(BLOCK_W * 4U - n * 24U) / 2;
    g_color(C_INK);
    big_char(x0 + (int)i * 24, (int)BLOCK_Y + 1, w[i], 3);
    return i + 1U < n;
}

static void score_digit(unsigned base, unsigned i)
{
    g_clear(base + SCORE_Y * MW + (SCORE_X + 16U * i) / 4U, 4, 16, C_BG);
    g_color(C_TEXT);
    big_char(SCORE_X + 16 * (int)i, (int)SCORE_Y, s_score_want[i], 2);
    s_score_shown[i] = s_score_want[i];
}

/* ---------------------------------------------------------------- スコープ */

#define SC_N   30
#define SC_X0  193
#define SC_CY  ((int)ST_Y + 14)
struct scope {
    const uint8_t *src;
    uint16_t len, pos, adv;
    uint8_t step, loop, decay;
    uint16_t amp;
};
static struct scope s_scp[2];           /* 0 は自分の音、1 は聞いたほかの席の音（画の型の波） */
static int8_t s_tr_buf[4][SC_N];        /* 3 本の線と、次の線を組む所 */
static int8_t *s_tr[3] = {s_tr_buf[0], s_tr_buf[1], s_tr_buf[2]};
static int8_t *s_tr_next = s_tr_buf[3];
static uint8_t s_tr_flat[3] = {1, 1, 1};

/* 源 c の次の線を n 点で out に組む（SC_N 点のときと同じ幅を n 点に分ける）。振れ（−128〜127）× 音量 × gain ÷
 * 2^15。平らなら 1 */
HOT static int scope_compute_n(const struct scope *c, int8_t *out, unsigned n, unsigned gain)
{
    if (!c->amp) {
        for (unsigned i = 0; i < n; i++)
            out[i] = 0;
        return 1;
    }
    int16_t k = (int16_t)(c->amp * gain);
    unsigned len = c->len;
    const uint8_t *src = c->src;
    int nz = 0;
    if (n == SC_N) {                    /* 卓の画面のスコープ：添字は 16 ビットのまま（毎回の描きで回るので軽く） */
        unsigned idx = c->pos, step = c->step;
        for (unsigned i = 0; i < SC_N; i++, idx += step) {
            int b;
            if (c->loop)
                b = src[idx & (len - 1U)];
            else
                b = idx < len ? src[idx] : 128;
            int d = (int)(muls16((int16_t)(b - 128), k) >> 15);
            out[i] = (int8_t)d;
            nz |= d;
        }
        return !nz;
    }
    uint16_t inc = divu16(mulu16(c->step, SC_N * 256U), (uint16_t)n);
    uint32_t idx = (uint32_t)c->pos << 8;
    for (unsigned i = 0; i < n; i++, idx += inc) {
        unsigned ix = (unsigned)(idx >> 8);
        int b;
        if (c->loop)
            b = src[ix & (len - 1U)];
        else
            b = ix < len ? src[ix] : 128;
        int d = (int)(muls16((int16_t)(b - 128), k) >> 15);
        out[i] = (int8_t)d;
        nz |= d;
    }
    return !nz;
}

static int scope_compute(int8_t *out)
{
    return scope_compute_n(&s_scp[0], out, SC_N, 11U);
}

static void scope_advance_c(struct scope *c)
{
    if (!c->amp)
        return;
    if (c->loop) {
        c->pos = (uint16_t)((c->pos + c->adv) & (c->len - 1U));
        c->amp = (uint16_t)((c->amp * c->decay) >> 8);
        if (c->amp < 10)
            c->amp = 0;
    } else {
        c->pos = (uint16_t)(c->pos + c->adv);
        if (c->pos >= c->len)
            c->amp = 0;
    }
}

HOT static void polyline(const int8_t *ys)
{
    uint16_t *p = room(5 + 2U * SC_N);
    *p++ = ACRTC_AMOVE;
    *p++ = (uint16_t)SC_X0;
    *p++ = (uint16_t)-(SC_CY + ys[0]);
    *p++ = ACRTC_APLL | AM;
    *p++ = (uint16_t)(SC_N - 1U);
    for (unsigned i = 1; i < SC_N; i++) {
        *p++ = (uint16_t)(SC_X0 + 2 * (int)i);
        *p++ = (uint16_t)-(SC_CY + ys[i]);
    }
    s_lp = p;
}

/* 描いたら 1 */
static int scope_frame(void)
{
    int8_t *nt = s_tr_next;
    int flat = scope_compute(nt);
    scope_advance_c(&s_scp[0]);
    if (flat && s_tr_flat[0] && s_tr_flat[1] && s_tr_flat[2])
        return 0;                       /* 静か：線はそのまま（明るさも回さない） */
    unsigned t = g_look.trace == 2 ? 0U : g_look.trace + 1U;     /* いちばん古い線の場所に描く */
    g_color(C_BG);
    polyline(s_tr[t]);
    s_tr_next = s_tr[t];
    s_tr[t] = nt;
    s_tr_flat[t] = (uint8_t)flat;
    g_color(C_TR0 + t);
    polyline(nt);
    g_look.trace = (uint8_t)t;
    return 1;
}

/* 席 seat の楽器の波形（DOC の波形 RAM に運んだのと同じ像）を、スコープの源 c にする */
static void scope_arm(struct scope *c, unsigned seat, unsigned type, unsigned vel, unsigned sour)
{
    unsigned amp = vel * 2U > 255U ? 255U : vel * 2U;
    unsigned t = (type - 1U) & 3U;
    switch (seat & 3U) {
    case 0: {
        static const uint8_t pg[4] = {PG_KICK, PG_SNARE, PG_HAT, PG_CLAP};
        static const uint16_t adv[4] = {232, 232, 463, 232};
        static const uint16_t adv_sour[4] = {174, 328, 343, 164};
        c->src = wave_image + pg[t] * 256U;
        c->len = t == 2 ? 2048U : 4096U;
        c->adv = sour ? adv_sour[t] : adv[t];
        c->step = (uint8_t)(c->adv / SC_N + 1U);
        c->loop = 0;
        break;
    }
    case 1:
        c->src = wave_image + PG_SAW * 256U;
        c->len = 1024;
        c->step = 68;
        c->adv = sour ? 230 : 40;
        c->loop = 1;
        c->decay = 205;
        break;
    case 2:
        c->src = wave_image + PG_VOX * 256U;
        c->len = 1024;
        c->step = 34;
        c->adv = sour ? 12 : 56;
        c->loop = 1;
        c->decay = 226;
        break;
    default:
        c->src = wave_image + PG_PULSE * 256U;
        c->len = 1024;
        c->step = 68;
        c->adv = sour ? 210 : 24;
        c->loop = 1;
        c->decay = 228;
        break;
    }
    c->pos = 0;
    c->amp = (uint16_t)amp;
}

static void scope_trigger(unsigned type, unsigned vel, unsigned sour)
{
    scope_arm(&s_scp[0], v_seat, type, vel, sour);
}

/* 画の型の波が読む：源 which（0 自分、1 聞いた音）の次の線を n 点で。平らなら 1。gain に SCOPE_NORM を足すと、
 * 音量によらず振れをそろえる（音量は scope_level で読んで明るさにする） */
int scope_sample(unsigned which, int8_t *out, unsigned n, unsigned gain)
{
    const struct scope *c = &s_scp[which & 1U];
    if (gain & SCOPE_NORM) {
        struct scope t = *c;
        if (t.amp)
            t.amp = 255;
        return scope_compute_n(&t, out, n, gain & 0xFFU);
    }
    return scope_compute_n(c, out, n, gain);
}

unsigned scope_level(unsigned which)
{
    return s_scp[which & 1U].amp;
}

void scope_tick(unsigned which)
{
    scope_advance_c(&s_scp[which & 1U]);
}

/* ---------------------------------------------------------------- 見える音 */

/* 柱 i：0〜15 は自分の音の帯、16〜19 は席 0〜3 の計り、20 は出口の計り。高さは行。下がり方（止まってから 3/4 行
 * ずつ）は sound.c が声ごとに持つので、ここは目当ての高さをそのまま描く。帯の柱の上には、聞いたほかの席の音を
 * その席の暗い色で重ねる（自分の柱より高い所だけが見える）。山の印は列（重ねた音を含む）の上に 2 行（1 行
 * 空ける）で、PEAK_HOLD フレーム止まってから 2 フレームに 1 行下がる */
#define PEAK_HOLD 18U
struct vcol {
    uint8_t h, p, g, k;                 /* 描いてある柱、山の印（0 はなし）、重ねた音の上の端（柱より高いときだけ。
                                         * ほかは 0）、その席 */
    uint8_t ph, pad;                    /* 山の印の止まり */
};
struct vcol v_vis[VIS_N];               /* 試験が読む（6 byte ずつ） */
static uint8_t s_vis_tick;
static uint8_t s_rx_lv[4];              /* 聞いたほかの席の計り（1/16 行） */
static const uint8_t s_rx_dec[4] = {20, 8, 10, 5};      /* 1 フレームに下げる（1/16 行。太鼓は速く） */
static const uint8_t s_gcol[4] = {C_G0, C_G0 + 1, C_G0 + 2, C_G3};

/* 柱 i の左の x、幅 − 1、下の行、色 */
struct vgeo {
    uint16_t x;
    uint8_t wd, yb, col, pad;
};
#define VB_(b) {VIS_X0 + VIS_PITCH * (b), VIS_W - 1, VIS_BASE, C_VBAR, 0}
#define MB_(k) {MTR_X0 + MTR_PITCH * (k), MTR_W - 1, MTR_BASE, C_M0 + (k), 0}
static const struct vgeo s_vgeo[VIS_N] = {
    VB_(0), VB_(1), VB_(2),  VB_(3),  VB_(4),  VB_(5),  VB_(6),  VB_(7), VB_(8), VB_(9), VB_(10),
    VB_(11), VB_(12), VB_(13), VB_(14), VB_(15), MB_(0), MB_(1), MB_(2), MB_(3),
    {OUT_X0, 7, VIS_BASE, C_VBAR, 0}};

/* 柱 i の行 [yb − top, yb − bot]（下からの高さ。top ≥ bot）を塗る */
HOT static void vis_rect(unsigned i, int top, int bot)
{
    const struct vgeo *gm = &s_vgeo[i];
    int x0 = gm->x, yb = gm->yb;
    g_rect(x0, yb - top, x0 + gm->wd, yb - bot);
}

/* 柱 i を今の様子で描く（描き直しの裏の組み立て場で。地は消してある） */
static void vis_draw_full(unsigned i)
{
    const struct vcol *c = &v_vis[i];
    int h = c->h, p = c->p;
    if (h) {
        g_color(s_vgeo[i].col);
        vis_rect(i, h - 1, 0);
    }
    if (c->g > h) {
        g_color(s_gcol[c->k & 3U]);
        vis_rect(i, c->g - 1, h);
    }
    if (p) {
        g_color(C_VPEAK);
        vis_rect(i, p + 2, p + 1);
    }
}

/* 列には語を直に書く（g_rect を呼ぶより速い） */
#define E_COLOR(c)                                                                                         \
    do {                                                                                                   \
        if ((c) != s_color) {                                                                              \
            uint16_t v_ = (uint16_t)(((c) & 15U) * 0x1111U);                                               \
            *p++ = ACRTC_WPR | ACRTC_P_CL0;                                                                \
            *p++ = v_;                                                                                     \
            *p++ = ACRTC_WPR | ACRTC_P_CL1;                                                                \
            *p++ = v_;                                                                                     \
            s_color = (c);                                                                                 \
        }                                                                                                  \
    } while (0)
#define E_RECT(top, bot)                                                                                   \
    do {                                                                                                   \
        *p++ = ACRTC_AMOVE;                                                                                \
        *p++ = x;                                                                                          \
        *p++ = (uint16_t)((top) - yb);                                                                     \
        *p++ = ACRTC_AFRCT | AM;                                                                           \
        *p++ = x1;                                                                                         \
        *p++ = (uint16_t)((bot) - yb);                                                                     \
    } while (0)

static uint8_t s_vis_seen[2];           /* 半分ごとに、前に進めたフレーム */

/* 柱を進める。halves は 1 が偶数の柱、2 が奇数の柱、3 が両方（左から順に）。列ごとに、消す（地）→ 重ねた音 →
 * 伸ばす → 山の印、の順に、色が替わった行だけを描く。山の印はいつも列の上の端より上にある */
HOT static void vis_cols(unsigned halves)
{
    uint8_t t[VIS_N], gt[VIS_BANDS], gk[VIS_BANDS], es[2];
    unsigned own = 0, heard = 0, seat = v_seat & 3U;
    uint8_t fr = (uint8_t)bios_frame;
    for (unsigned hf = 0; hf < 2; hf++) {
        if (!(halves & (1U << hf)))
            continue;
        own = snd_bands(t, hf);
        heard = snd_ghost(gt, gk, hf);
        unsigned e = (uint8_t)(fr - s_vis_seen[hf]);
        s_vis_seen[hf] = fr;
        es[hf] = (uint8_t)(e == 0 ? 1U : e > 4 ? 4U : e);
        for (unsigned k = hf; k < 4; k += 2) {
            unsigned l = k == seat ? (own * 9U) >> 4 : s_rx_lv[k] >> 4;     /* VIS_ROWS 行 → MTR_ROWS 行 */
            t[16 + k] = (uint8_t)(l > MTR_ROWS ? MTR_ROWS : l);
        }
    }
    t[20] = (uint8_t)own;
    unsigned first = halves == 2U, step = halves == 3U ? 1U : 2U;
    uint16_t *p = room((step == 1U ? VIS_N : 11U) * 60U);       /* 柱 1 本に 60 語まで */
    struct vcol *c = v_vis + first;
    const struct vgeo *gm = s_vgeo + first;
    const uint8_t *tp = t + first;
    for (unsigned i = first; i < VIS_N; i += step, c += step, gm += step, tp += step) {
        unsigned h = *tp, g = 0, h0 = c->h, g0 = c->g, p0 = c->p;
        if (heard && i < VIS_BANDS) {
            g = gt[i];
            if (g <= h)
                g = 0;                              /* 柱に隠れる */
        }
        if (!(h | g | h0 | g0 | p0))
            continue;                               /* 何もない列 */
        unsigned k0 = c->k, k = g ? gk[i] : k0;
        unsigned top = g ? g : h, top0 = g0 ? g0 : h0, pk = p0;
        if (top >= pk) {
            if (top) {
                pk = top;
                c->ph = PEAK_HOLD;
            }
        } else if (c->ph) {
            unsigned e = es[i & 1U];
            c->ph = (uint8_t)(c->ph > e ? c->ph - e : 0U);
        } else {
            pk--;
        }
        if (h == h0 && g == g0 && k == k0 && pk == p0)
            continue;
        c->h = (uint8_t)h;
        c->g = (uint8_t)g;
        c->k = (uint8_t)k;
        c->p = (uint8_t)pk;
        uint16_t x = gm->x, x1 = (uint16_t)(x + gm->wd), yb = gm->yb;
        if (top < top0) {
            E_COLOR(C_BG);
            E_RECT(top0 - 1, top);
        }
        if (pk != p0 && p0) {
            E_COLOR(C_BG);
            E_RECT(p0 + 2, p0 + 1);
        }
        if (g) {
            unsigned gc = s_gcol[k & 3U];
            E_COLOR(gc);
            if (k != k0 || !g0) {
                E_RECT(g - 1, h);                   /* 席が替わったか、前は重ねた音が見えなかった：全部 */
            } else {
                if (h < h0)
                    E_RECT((g < h0 ? g : h0) - 1, h);   /* 柱が縮んで見えた所 */
                if (g > g0)
                    E_RECT(g - 1, g0 > h ? g0 : h);     /* 伸びた所 */
            }
        }
        if (h > h0) {
            unsigned bc = gm->col;
            E_COLOR(bc);
            E_RECT(h - 1, h0);
        }
        if (pk != p0 && pk) {
            E_COLOR(C_VPEAK);
            E_RECT(pk + 2, pk + 1);
        }
    }
    s_lp = p;
}

/* 1 回の描きで半分を進める（柱 1 本は約 25 回／秒で動く）。音が立ち上がったとき（自分の音の高さが 2 行より
 * 上がったか、ほかの席のノートを聞いたとき）は、全部の柱を左から順に進める（半分だけ伸びて櫛の歯に見えない
 * ように。描いている途中の画面も、左から伸びていくだけに見える） */
static uint8_t s_vis_rows, s_vis_gen;

HOT static void vis_frame(void)
{
    unsigned r = snd_rows();
    if (r > s_vis_rows + 2U || s_vis_gen != v_snd_gen) {
        s_vis_gen = v_snd_gen;
        vis_cols(3U);
    } else {
        vis_cols(1U << (++s_vis_tick & 1U));
    }
    s_vis_rows = (uint8_t)r;
}

/* ---------------------------------------------------------------- 便りの窓（下画面） */

struct mon_ev {
    uint8_t tx, st, d1, d2, len;
};
#define MONQ 8U
static struct mon_ev s_monq[MONQ];
static uint8_t s_monq_head, s_monq_tail;
static uint16_t s_mon_n;                /* 書いた行の数 */
static uint8_t s_mon_lag;               /* スクロールが追いつくまでの行 */
static uint8_t s_mon_top_hw;            /* 下画面に見せている輪の行（色の表と 1 フレームずらす） */
char v_mon_txt[MON_SLOTS][32];          /* 輪の枠の字（試験が読む） */
uint16_t v_mon_lost;

static char *put_str(char *p, const char *s)
{
    while (*s)
        *p++ = *s++;
    return p;
}

static char *put_hex(char *p, unsigned v)
{
    static const char hx[] = "0123456789ABCDEF";
    *p++ = hx[(v >> 4) & 15U];
    *p++ = hx[v & 15U];
    return p;
}

static char *put_dec(char *p, unsigned v)
{
    char t[5];
    unsigned n = 0;
    do {
        unsigned q = divu16(v, 10);
        t[n++] = (char)('0' + (v - q * 10U));
        v = q;
    } while (v && n < 5);
    while (n)
        *p++ = t[--n];
    return p;
}

HOT static void mon_compose(char *o, const struct mon_ev *e, uint8_t *seat)
{
    for (unsigned i = 0; i < 32; i++)
        o[i] = ' ';
    char *p = o;
    p = put_str(p, e->tx ? "TX " : "RX ");
    p = put_hex(p, e->st);
    if (e->len >= 1) {
        *p++ = ' ';
        p = put_hex(p, e->d1);
    }
    if (e->len >= 2) {
        *p++ = ' ';
        p = put_hex(p, e->d2);
    }
    p = o + 13;
    uint8_t st = e->st, hi = st & 0xF0U, mc = st & 15U;
    uint8_t ch = mc == 15U ? 15U : (uint8_t)(mc - SEAT_CH0);     /* 席の番号（4〜14 と 252〜255 は曲のチャンネル） */
    *seat = e->tx ? (uint8_t)(v_seat & 3U) : ch < 4 && st < 0xF0U ? ch : ch == 15 && st < 0xF0U ? 4U : 5U;
    if (st >= 0xF0U) {
        switch (st) {
        case 0xFA: put_str(p, "START"); break;
        case 0xFB: put_str(p, "CONTINUE"); break;
        case 0xFC: put_str(p, "STOP"); break;
        case 0xF2:
            p = put_str(p, "SONG POS ");
            put_dec(p, e->d1 | ((unsigned)e->d2 << 7));
            break;
        default: break;
        }
        return;
    }
    if (ch < 4) {
        *p++ = 'U';
        *p++ = (char)('1' + ch);
        *p++ = ' ';
    } else if (ch != 15U) {                 /* この台が鳴らす曲のノート（band.c） */
        static const char *const part[4] = {"BASS ", "LEAD ", "PAD ", "TEX "};
        p = put_str(p, mc < 4U ? part[mc] : "DRUM ");
    }
    if (hi == 0x90U && e->d2) {
        p = put_str(p, "NOTE ");
        unsigned t = (unsigned)e->d1 - NOTE_BASE;
        if (ch < 4 && t < 4)
            put_str(p, s_voice[ch][t]);
        else
            put_dec(p, e->d1);
    } else if (hi == 0x80U || hi == 0x90U) {
        put_str(p, "OFF");
    } else if (hi == 0xB0U) {
        if (ch == 15) {
            static const char *const nm[] = {"SEAT", "UNITS", "SECTION", "TEMPO", "RUN", "SEAT", "BACKING"};
            unsigned cc = e->d1;
            p = put_str(p, "CTL ");
            if (cc >= CC_ENUM && cc <= CC_BACKING)
                p = put_str(p, nm[cc - CC_ENUM]);
            else if (cc >= CC_SKILL0 && cc < CC_SKILL0 + 4U) {
                p = put_str(p, "SKILL U");
                *p++ = (char)('1' + cc - CC_SKILL0);
            } else if (cc == CC_ALL_OFF || cc == 123U)
                p = put_str(p, "ALL OFF");
            else
                p = put_dec(put_str(p, "CC "), cc);
            *p++ = ' ';
            put_dec(p, cc == CC_TEMPO ? 60U + e->d2 : e->d2);
        } else if (e->d1 == CC_JUDGE) {
            static const char *const jn[5] = {"", "GOOD", "LATE", "MISS", "OOPS"};
            unsigned j = e->d2 & 7U;
            p = put_str(p, "STEP ");
            *p++ = (char)('1' + ((e->d2 >> 3) & 7U));
            *p++ = ' ';
            put_str(p, j < 5 ? jn[j] : "");
        } else if (e->d1 == CC_BARSCORE) {
            p = put_str(p, "MATCH ");
            put_dec(p, divu16((uint32_t)e->d2 * 100U, 127));
        } else {
            p = put_str(p, "CC ");
            put_dec(p, e->d1);
        }
    }
}

/* 輪の枠 slot の行を、語番地 ring（輪の頭）に描く */
static void mon_draw_slot(unsigned ring, unsigned slot)
{
    unsigned row = ring + slot * 10U * MW;
    const char *t = v_mon_txt[slot];
    g_clear(row, MW, 10, C_BG);
    for (unsigned i = 0; i < 32; i++)
        if (t[i] != ' ')
            g_copy(row + i * 2U, font_addr(t[i], i < 2), 2, 8, 0);
}

static int mon_step(void)
{
    if (s_monq_head == s_monq_tail)
        return 0;
    if (s_mon_n >= MON_LINES && s_mon_lag >= 30)
        return 0;                       /* スクロールが追いつくまで待つ（見えている行を上書きしない） */
    const struct mon_ev *e = &s_monq[s_monq_tail & (MONQ - 1U)];
    unsigned slot = s_mon_n & (MON_SLOTS - 1U);
    uint8_t seat;
    mon_compose(v_mon_txt[slot], e, &seat);
    s_monq_tail++;
    g_look.mon_seat[slot] = seat;
    mon_draw_slot(VRAM_MON, slot);
    if (slot < 4)
        mon_draw_slot(VRAM_MON + MON_SLOTS * 10U * MW, slot);
    if (s_mon_n >= MON_LINES)
        s_mon_lag = (uint8_t)(s_mon_lag + 10U);
    s_mon_n++;
    return 1;
}

/* ---------------------------------------------------------------- 欄の中身（変わったフレームだけ組む） */

static uint8_t s_cver;                  /* 格子・判定・席が変わるたびに増やす */
static uint8_t s_cforce = 1;
static uint8_t s_fields_go;

/* 欄に出す値が前のフレームと同じなら 0（68000 の手間を省く） */
static uint16_t s_bpm_show;            /* 出す速さ（外のクロックの揺れで字がちらつかないよう、2 以上変わったら替える） */

static int compose_needed(void)
{
    static uint8_t last[14];
    unsigned b = game_ext_bpm();
    if (!v_ext || b > s_bpm_show + 1U || b + 1U < s_bpm_show)
        s_bpm_show = (uint16_t)b;
    unsigned bpm = s_bpm_show;
    uint8_t k[14] = {
        v_seat, v_units, v_play, v_ext, s_cver, v_bar_good,
        (uint8_t)v_bar, (uint8_t)((uint16_t)v_bar >> 8), (uint8_t)bpm, (uint8_t)(bpm >> 8),
        (uint8_t)v_chain, (uint8_t)(v_chain >> 8), (uint8_t)v_score, (uint8_t)(v_score >> 8),
    };
    int same = !s_cforce;
    for (unsigned i = 0; i < sizeof k; i++) {
        if (k[i] != last[i]) {
            same = 0;
            last[i] = k[i];
        }
    }
    s_cforce = 0;
    return !same;
}

static void compose(void)
{
    char b[4] = {'U', (char)('1' + (v_seat & 3U)), 0, 0};
    fset(F_U, b);
    fset(F_OF, "OF");
    b[0] = (char)('0' + v_units);
    b[1] = 0;
    fset(F_N, b);
    fset(F_BARL, "BAR");
    fnum(F_BAR, v_bar < 0 ? 0U : (unsigned)v_bar);
    fset(F_CLK, !v_play ? "STP" : v_ext ? "EXT" : "INT");
    unsigned bpm = s_bpm_show;
    fnum(F_BPM, bpm > 999 ? 999U : bpm);
    fset(F_RX, "RX");
    fset(F_TX, "TX");
    fset(F_SCL, "SCORE");
    /* 呼びの格子 */
    unsigned sa = g_look.seat_a, sb = g_look.seat_b;
    if (sa < 4) {
        b[0] = 'U';
        b[1] = (char)('1' + sa);
        b[2] = 0;
        fset(F_AU, b);
        fset(F_AL, "PHRASE");
        fnum(F_AN, v_pat + 1U);
        static const char *const src[4] = {"", "TX", "RX", "ROM"};
        fset(F_AS, src[s_src_a & 3U]);
    } else {
        fblank(F_AU);
        fset(F_AL, "PHRASE");
        fset(F_AN, "");
        fblank(F_AS);
    }
    for (unsigned r = 0; r < 4; r++)
        fset(F_LA0 + r, sa < 4 ? s_voice[sa][r] : "");
    /* 返しの格子 */
    if (sb < 4) {
        b[0] = 'U';
        b[1] = (char)('1' + sb);
        b[2] = 0;
        fset(F_BU, b);
    } else {
        fblank(F_BU);
    }
    fset(F_BL, "ECHO");
    if (s_answer_bar && sb < 4 && (sb == v_seat || s_rx_heard)) {   /* 聞こえない席の出来は出さない */
        unsigned exp = 0, good = 0;
        for (unsigned s = 0; s < SLOTS; s++)
            exp += s_tgt[s] != 0;
        good = sb == v_seat ? v_bar_good : s_rx_good;
        fset(F_BML, "MATCH");
        fnum(F_BM, good > 9 ? 9U : good);
        fset(F_BOF, "OF");
        fnum(F_BE, exp > 9 ? 9U : exp);
    } else {
        fblank(F_BML);
        fblank(F_BM);
        fblank(F_BOF);
        fblank(F_BE);
    }
    if (sb == v_seat && v_bar >= 0) {
        fset(F_BCL, "CHAIN");
        fnum(F_BC, v_chain > 99 ? 99U : v_chain);
    } else {
        fblank(F_BCL);
        fblank(F_BC);
    }
    for (unsigned r = 0; r < 4; r++)
        fset(F_LB0 + r, sb < 4 ? s_voice[sb][r] : "");
    /* 点 */
    unsigned v = v_score;
    static const uint16_t pw[5] = {10000, 1000, 100, 10, 1};
    for (unsigned i = 0; i < 5; i++) {
        char c = '0';
        while (v >= pw[i]) {
            v -= pw[i];
            c++;
        }
        s_score_want[i] = c;
    }
}

/* ---------------------------------------------------------------- 描き直し（裏に組んで写す） */

enum { RP_HUD, RP_STATUS, RP_TOP, RP_BOT, RP_VIS, RP_MON, RP_COUNT };
static uint8_t s_rp_mask, s_rp_cur = 0xFF, s_rp_step, s_rp_next;
static uint8_t s_font_k, s_font_due, s_font_all, s_sent_due;
static uint8_t s_font_redraw;           /* 文字 ROM の読みが替わった：読み直し終えたら字を描き直す */
static uint16_t s_tick;
uint16_t v_font_bends;                  /* 文字 ROM の読みが替わった回（試験が読む） */

/* 文字 ROM の見張り（2026-12-21 [P]）：決まった字の行を 1 フレームに 1 つずつ読み、前と違えば（ベンドで文字 ROM の
 * 線が替わった）字の型を急いで読み直して、欄・札・点・画の型の字を描き直す。字化けを拍に合わせて見せるため
 * （ふだんの読み直しは 2.4 秒で 1 周なので、拍の間のベンドはほとんど映らなかった）。毎フレーム 6 つ読むと、遊ぶ
 * 間に描ける回が 1 % ほど減ったので、1 つずつにした。字は '0' の行 2、'A' の行 3、'M' の行 4（番地の線 A1・A2 の
 * 入れ替えでも変わる行） */
#define PROBES 3U
static const uint16_t s_probe_at[PROBES] = {16U * '0' + 2U * 2U, 16U * 'A' + 2U * 3U, 16U * 'M' + 2U * 4U};
static uint8_t s_probe[PROBES], s_probe_i, s_probe_set;
static uint8_t s_probe_hold;            /* 描き直した後、しばらく見張らない（浮かせた線は読むたびに変わるので、重さを抑える） */

static void probe_all(void)
{
    for (unsigned i = 0; i < PROBES; i++)
        s_probe[i] = ((const volatile uint8_t *)CHAR_ROM)[s_probe_at[i]];
}

static int font_probe(void)
{
    if (!s_probe_set) {
        s_probe_set = 1;
        probe_all();
        return 0;
    }
    unsigned i = s_probe_i;
    s_probe_i = (uint8_t)(i + 1U >= PROBES ? 0U : i + 1U);
    if (((const volatile uint8_t *)CHAR_ROM)[s_probe_at[i]] == s_probe[i])
        return 0;
    probe_all();                        /* 替わった：ほかの字の行も今の読みにそろえる */
    return 1;
}

COLD static void font_redraw(void)
{
    for (unsigned f = 0; f < F_COUNT; f++) {
        for (unsigned i = 0; i < FMAX; i++)
            s_fshown[f][i] = 0;
        s_fdirty[f] = 1;
    }
    v_mode = 0xFF;
    for (unsigned i = 0; i < 5; i++)
        s_score_shown[i] = 0;
    view_refresh();
}

/* 段 sec の描き直しの 1 段。終わったら 0 */
static int repaint_part(unsigned sec, unsigned step)
{
    const unsigned bk = VRAM_BACK;
    g_org(bk);
    switch (sec) {
    case RP_HUD:
        if (step == 0) {
            g_org(bk);
            g_clear(bk, MW, HUD_H, C_BG);
            g_color(C_RULE);
            g_rect(0, HUD_H - 1, 255, HUD_H - 1);
            g_color(12);
            g_rect(208, 5, 213, 10);
            g_color(13);
            g_rect(240, 5, 245, 10);
            return 1;
        }
        if (step == 1) {
            for (unsigned f = F_U; f <= F_TX; f++)
                field_draw(f, bk, 1);
            return 1;
        }
        g_copy(VRAM_HUD, bk, MW, HUD_H, 0);
        return 0;
    case RP_STATUS:
        if (step == 0) {
            g_org(bk);
            g_clear(bk + ST_Y * MW, MW, CAPA_Y - ST_Y, C_BG);
            g_color(C_RULE);
            g_box(190, (int)ST_Y + 1, 253, (int)ST_Y + 28);
            field_draw(F_SCL, bk, 1);
            return 1;
        }
        if (step <= 5) {            /* 番の札：地と字（4 字まで） */
            mode_draw(bk, s_mode_want, step - 1U);
            v_mode = s_mode_want;
            return 1;
        }
        if (step == 6) {
            for (unsigned i = 0; i < 5; i++)
                score_digit(bk, i);
            return 1;
        }
        if (step == 7) {
            for (unsigned k = 1; k <= 3; k++) {
                unsigned t = (unsigned)(g_look.trace + k) % 3U;     /* 古い順 */
                g_color(C_TR0 + t);
                polyline(s_tr[t]);
            }
            return 1;
        }
        g_copy(VRAM_BASE + ST_Y * MW, bk + ST_Y * MW, MW, CAPA_Y - ST_Y, 0);
        return 0;
    case RP_TOP:
    case RP_BOT: {
        unsigned g = sec == RP_BOT;
        unsigned y0 = g ? CAPB_Y : CAPA_Y, y1 = g ? VIS_Y : CAPB_Y;
        if (step == 0) {
            g_org(bk);
            g_clear(bk + y0 * MW, MW, y1 - y0, C_BG);
            return 1;
        }
        if (step == 1) {
            unsigned f0 = g ? F_BU : F_AU, f1 = g ? F_BC : F_AS;
            for (unsigned f = f0; f <= f1; f++)
                field_draw(f, bk, 1);
            for (unsigned r = 0; r < 4; r++)
                field_draw((g ? F_LB0 : F_LA0) + r, bk, 1);
            return 1;
        }
        if (step < 10) {
            column(g, step - 2U);
            s_dirty[g] = (uint8_t)(s_dirty[g] & ~(1U << (step - 2U)));
            return 1;
        }
        g_copy(VRAM_BASE + y0 * MW, bk + y0 * MW, MW, y1 - y0, 0);
        return 0;
    }
    case RP_VIS:                        /* 見える音：罫と席の番号、柱と印（今の高さで組んで、同じ列で写す） */
        if (step == 0) {
            g_org(bk);
            g_clear(bk + VIS_Y * MW, MW, BASE_H - VIS_Y, C_BG);
            g_color(C_RULE);
            g_rect(0, (int)VIS_RULE, 255, (int)VIS_RULE);
            for (unsigned k = 0; k < 4; k++) {
                g_color(C_M0 + k);
                big_char(MTR_X0 + MTR_PITCH * (int)k, (int)MTR_LAB, (char)('1' + k), 1);
            }
            return 1;
        }
        for (unsigned i = 0; i < VIS_N; i++)
            vis_draw_full(i);
        g_copy(VRAM_BASE + VIS_Y * MW, bk + VIS_Y * MW, MW, BASE_H - VIS_Y, 0);
        return 0;
    default:                            /* RP_MON */
        if (step == 0) {
            g_clear(bk, MW, MON_ROWS, C_BG);
            return 1;
        }
        if (step <= MON_SLOTS) {
            if (step - 1U < s_mon_n)
                mon_draw_slot(bk, step - 1U);
            return 1;
        }
        g_copy(bk + MON_SLOTS * 10U * MW, bk, MW, 40, 0);
        g_copy(VRAM_MON, bk, MW, MON_ROWS, 0);
        return 0;
    }
}

static int repaint_step(void)
{
    if (s_rp_cur == 0xFF) {
        if (!s_rp_mask)
            return 0;
        unsigned k = 0;
        while (!(s_rp_mask & (1U << k)))
            k++;
        s_rp_cur = (uint8_t)k;
        s_rp_step = 0;
    }
    if (repaint_part(s_rp_cur, s_rp_step++))
        return 1;
    s_rp_mask = (uint8_t)(s_rp_mask & ~(1U << s_rp_cur));
    s_rp_cur = 0xFF;
    v_repaints++;
    g_org(VRAM_BASE);
    return 0;                           /* 1 フレームに 1 段 */
}

void scr_repaint_all(void)
{
    s_rp_mask = (1U << RP_COUNT) - 1U;
    s_font_all = 1;
}

/* ---------------------------------------------------------------- 1 フレームの列 */

enum { G_IDLE, G_BUILD, G_DRAIN };
/* 描き直し（大きな消しと写し）は描きの初めに積む：ACRTC がそれを描いている間に 68000 がほかの列を組める。
 * 描き直しは今の様子を描くので、そのあとの仕事が前の様子からの違いを重ねても合う */
enum { J_BEGIN, J_REPAINT, J_SCOPE, J_VIS, J_FIELDS, J_MODE, J_SCORE, J_CELLS, J_MON, J_END };
static uint8_t s_state;
static uint16_t s_flip_frame;           /* 場面の頁を替えたフレーム */
static uint8_t s_hold;                  /* 場面の次の 1 枚を、前の 1 枚の頁を替える前に書いている：頁を替えるまで流さない */
static uint8_t s_job, s_sub;
static uint8_t s_draw_a = 0xFF, s_draw_b = 0xFF;

int gfx_building(void)
{
    return s_state == G_BUILD;
}

static unsigned now_line(void)
{
    return REG_VIDEO_LINE & 0x1FFU;
}

static void prof(unsigned i, unsigned l0)
{
    int d = (int)now_line() - (int)l0;
    if (d < 0)
        d += 262;
    if ((uint16_t)d > v_prof[i])
        v_prof[i] = (uint16_t)d;
}

static uint8_t s_quick;                 /* 今の仕事は何もしなかった（同じ回で次の仕事に進む） */

static void build_step(unsigned vw)
{
    s_quick = 0;
    if (vw) {               /* 画の型の頁を描く（views.c） */
        if (!view_build())
            s_state = G_DRAIN;
        return;
    }
    switch (s_job) {
    case J_BEGIN:
        s_color = 0xFFFF;
        s_org = 0xFFFF;
        s_draw_a = g_look.seat_a;       /* この描きが字と升を描く席（描き終えたら色の表をこれに替える） */
        s_draw_b = g_look.seat_b;
        g_org(VRAM_BASE);
        s_mode_want = (uint8_t)mode_now();
        s_fields_go = (uint8_t)compose_needed();
        if (s_fields_go)
            compose();
        s_job++;
        s_sub = 0;
        break;
    case J_SCOPE:
        s_quick = (uint8_t)!scope_frame();
        s_job++;
        s_sub = 0;
        break;
    case J_VIS:
        vis_frame();
        s_job++;
        break;
    case J_FIELDS: {                    /* 変わった字（1 段に 12 字まで） */
        unsigned n = 0;
        if (!s_fields_go) {
            s_quick = 1;
            s_job++;
            break;
        }
        while (s_sub < F_COUNT && n < 12) {
            unsigned f = s_sub++;
            if (!s_fdirty[f])
                continue;
            s_fdirty[f] = 0;
            n += field_draw(f, s_fdef[f].scr == SC_HUD ? VRAM_HUD : VRAM_BASE, 0);
        }
        if (s_sub >= F_COUNT) {
            s_job++;
            s_sub = 0;
        }
        break;
    }
    case J_MODE:                        /* 番の札が変わった：地と字を 1 つずつ */
        if (s_mode_want == v_mode && s_sub == 0) {
            s_quick = 1;
            s_job++;
            break;
        }
        if (!mode_draw(VRAM_BASE, s_mode_want, s_sub++)) {
            v_mode = s_mode_want;
            s_job++;
            s_sub = 0;
        }
        break;
    case J_SCORE: {                     /* 変わった桁を 1 つずつ */
        unsigned i = 0;
        while (i < 5 && s_score_want[i] == s_score_shown[i])
            i++;
        if (i < 5) {
            score_digit(VRAM_BASE, i);
        } else {
            s_quick = 1;
            s_job++;
        }
        break;
    }
    case J_CELLS: {                     /* 変わった升の列を 2 つずつ */
        unsigned n = 0;
        for (unsigned g = 0; g < 2 && n < 2; g++)
            for (unsigned s = 0; s < SLOTS && n < 2; s++)
                if (s_dirty[g] & (1U << s)) {
                    s_dirty[g] = (uint8_t)(s_dirty[g] & ~(1U << s));
                    column(g, s);
                    n++;
                }
        if (!n) {
            s_quick = 1;
            s_job++;
        }
        break;
    }
    case J_MON:
        s_quick = (uint8_t)!mon_step();
        s_job++;
        break;
    case J_REPAINT:
        if (s_rp_cur == 0xFF && !s_rp_mask) {
            s_quick = 1;
            s_job++;
            break;
        }
        if (!repaint_step())
            s_job++;
        break;
    default:
        s_state = G_DRAIN;
        break;
    }
}

/* 主のループの 1 回に 1 つの仕事。何もしなかった仕事は同じ回で次に進む（ループの 1 回の手間を省く） */
void gfx_build_step(void)
{
    unsigned l0 = now_line(), j, vw = (unsigned)view_drawing();
    do {
        j = s_job;
        build_step(vw);
    } while (s_quick && s_state == G_BUILD);
    prof(vw ? 10U : j < 10 ? j : 9U, l0);
    if (!s_hold && (s_state == G_DRAIN ? s_lp != s_lbase : s_lp - s_lbase > KICK_WORDS) && !dma_busy())
        kick();
}

/* 表示のレジスタ */
static const uint16_t s_screen[][2] = {
    {ACRTC_SSW0, HUD_H},
    {ACRTC_SSW, BASE_H},
    {ACRTC_SSW2, MON_H},
    {ACRTC_MWR0, MW},
    {ACRTC_SAR0H, 0},
    {ACRTC_SAR0L, VRAM_HUD},
    {ACRTC_MWR1, MW},
    {ACRTC_SAR1H, 0},
    {ACRTC_SAR1L, VRAM_BASE},
    {ACRTC_MWR2, MW},
    {ACRTC_SAR2H, 0},
    {ACRTC_SAR2L, VRAM_MON},
    {ACRTC_ZFR, 0},
    /* 再生の線：グラフィックカーソルを格子の段だけに（色の番号を $F と XOR）。横は毎フレーム書く */
    {ACRTC_GCRX, (uint16_t)((34U << 8) | 32U)},
    {ACRTC_GCRYS, TOP_RASTER - 3U + BASE_Y0 + GRIDA_Y},
    {ACRTC_GCRYE, TOP_RASTER - 3U + BASE_Y0 + VIS_Y - 1U},
    {ACRTC_CDR, ACRTC_CDR_GRAPHIC},
    {ACRTC_DCR, ACRTC_DCR_BASE | ACRTC_DCR_UPPER | ACRTC_DCR_LOWER},
};

COLD static void screen_regs(void)
{
    for (unsigned i = 0; i < sizeof s_screen / sizeof s_screen[0]; i++)
        acrtc_write_reg(s_screen[i][0], s_screen[i][1]);
}

/* DMA が止まっている間に：VRAM の見張りを読み返すか、字の型を 1 切れ読み直す */
static void chores(void)
{
    if (s_sent_due) {
        s_sent_due = 0;
        if (!sentinel_ok()) {
            v_vram_lost++;
            sentinel_write();
            s_reinit = 1;
        }
    } else if (s_font_due || s_font_all) {
        s_font_due = 0;
        for (unsigned n = s_font_redraw ? 3U : 1U; n; n--) {    /* 化けたときは 1 回に 3 切れ（4 フレームで全部） */
            font_chunk(s_font_k);
            if (++s_font_k >= FONT_CHUNKS) {
                s_font_k = 0;
                s_font_all = 0;
                if (s_font_redraw) {
                    s_font_redraw = 0;
                    s_probe_hold = 6;
                    font_redraw();
                }
                break;
            }
        }
    }
}

/* 1 枚の列を全部渡した：頁が替わるのを待つ間に、次の 1 枚の列を書き始める（場面だけ）。68000 と ACRTC が重なって働き、
 * ほぼ 2 フレームに 1 枚にそろう。書き始めを遅らせると、重い 1 枚が間に合わない（測った。README §06「場面」） */
static int ahead(void)
{
    if (s_reinit || s_font_all || fx_busy() || !view_ahead())
        return 0;
    s_hold = 1;
    s_state = G_BUILD;
    s_job = J_BEGIN;
    v_cmd_words = s_frame_words;
    if (s_frame_words > v_cmd_max)
        v_cmd_max = s_frame_words;
    v_draws++;
    s_frame_words = 0;
    return 1;
}

/* views.c から：頁を替えた */
void gfx_flipped(void)
{
    s_flip_frame = (uint16_t)bios_frame;
}

int gfx_poll(void)
{
    if (dma_busy()) {
        return s_state != G_DRAIN || s_lp != s_lbase || s_hold || !ahead();
    }
    if (s_hold) {                       /* 前の 1 枚を描き終えて、頁が替わるのを待っている */
        if (!s_font_all)                /* 字を全部読み直すのは、書きかけの 1 枚がないとき */
            chores();
        return 0;
    }
    if (s_state == G_DRAIN) {
        if (s_lp != s_lbase) {
            kick();
            return 1;
        }
        if (ahead())
            return 0;
        v_cmd_words = s_frame_words;
        if (s_frame_words > v_cmd_max)
            v_cmd_max = s_frame_words;
        v_draws++;
        g_look.shown_a = s_draw_a;
        g_look.shown_b = s_draw_b;
        s_state = G_IDLE;
        chores();
    }
    if (s_state == G_IDLE)
        view_aux();                     /* 残の型の記録と描き戻し（チャネル 1 を借りる。進めている間は次の列を流さない） */
    return 0;
}

/* ---------------------------------------------------------------- 毎フレーム */

static uint16_t s_rx_seen, s_tx_seen;

void gfx_vblank(void)
{
    int aux = fx_busy();                /* 残の型が ACRTC とチャネル 1 を使っている */
    /* 前の 1 枚の頁を見せて、書いておいた列を流し始める。1 枚は 2 フレームより短くしない（間をそろえる） */
    if (s_hold && (uint16_t)((uint16_t)bios_frame - s_flip_frame) >= 2U && !dma_busy()) {
        s_hold = 0;
        view_flip();
    }
    if (s_reinit && !s_dma && s_state == G_IDLE && !aux) {
        s_reinit = 0;
        acrtc_abort();
        screen_regs();
        for (unsigned k = 0; k < FONT_CHUNKS; k++)     /* 字の型は描き直しが写す元なので先に全部 */
            font_chunk(k);
        scr_repaint_all();
        s_font_all = 0;
        for (unsigned f = 0; f < F_COUNT; f++) {
            for (unsigned i = 0; i < FMAX; i++)
                s_fshown[f][i] = 0;
            s_fdirty[f] = 1;
        }
        v_mode = 0xFF;
        for (unsigned i = 0; i < 5; i++)
            s_score_shown[i] = 0;
        s_cforce = 1;
        view_reinit();                  /* 画の型を見せていれば、その頁を描き直して表示のレジスタを向け直す */
    }
    view_frame(s_state == G_IDLE && !s_dma && !aux);    /* 画の型の切り替え、頁を替える、型のレジスタ */
    if (v_view != VIEW_DESK) {
        /* 卓の画面は見えていない：再生の線と便りの窓のスクロールは書かない */
    } else if (v_play && v_bar >= 0) {      /* 再生の線（グラフィックカーソル）：小節の中の位置で x を決める */
        unsigned ph = game_phase();
        unsigned x = GRID_X + (ph >> 7);            /* 44〜235 */
        unsigned c = 32U + (x >> 1) - 1U;
        acrtc_write_reg(ACRTC_GCRX, (uint16_t)(((c + 2U) << 8) | c));
        acrtc_write_reg(ACRTC_CDR, ACRTC_CDR_GRAPHIC | ACRTC_CDR_CON1);
        v_cursor_x = (uint16_t)x;
        g_look.step = (uint8_t)((((ph >> 8) * 683U) >> 13));    /* クロック ÷ 12 */
    } else {
        acrtc_write_reg(ACRTC_CDR, ACRTC_CDR_GRAPHIC);
        g_look.step = 0xFF;
    }
    /* 便りの窓：色の表（前のフレームに組んだもの）と同じ行を見せ、スクロールを進める */
    if (v_view == VIEW_DESK)
        acrtc_write_reg(ACRTC_SAR2L, (uint16_t)(VRAM_MON + s_mon_top_hw * MW));
    if (s_mon_lag) {
        unsigned d = 1U + (s_mon_lag >> 3);
        if (d > s_mon_lag)
            d = s_mon_lag;
        s_mon_lag = (uint8_t)(s_mon_lag - d);
        unsigned t = g_look.mon_top + d;
        if (t >= MON_SLOTS * 10U)
            t -= MON_SLOTS * 10U;
        g_look.mon_top = (uint16_t)t;
    }
    s_mon_top_hw = (uint8_t)g_look.mon_top;
    /* 光を戻す */
    for (unsigned g = 0; g < 2; g++)
        for (unsigned r = 0; r < 4; r++)
            if (g_look.flash[g][r])
                g_look.flash[g][r]--;
    if (g_look.block_flash)
        g_look.block_flash--;
    if (g_look.beat)
        g_look.beat--;
    if (g_look.head)
        g_look.head--;
    if (g_look.glow && (s_tick & 1U))
        g_look.glow--;
    for (unsigned k = 0; k < 4; k++) {          /* 聞いたほかの席の計りを下げる */
        unsigned l = s_rx_lv[k];
        s_rx_lv[k] = (uint8_t)(l > s_rx_dec[k] ? l - s_rx_dec[k] : 0U);
    }
    if (v_rx_bytes != s_rx_seen) {
        s_rx_seen = v_rx_bytes;
        g_look.rx_led = 8;
    } else if (g_look.rx_led) {
        g_look.rx_led--;
    }
    if (v_tx_bytes != s_tx_seen) {
        s_tx_seen = v_tx_bytes;
        g_look.tx_led = 8;
    } else if (g_look.tx_led) {
        g_look.tx_led--;
    }
    unsigned m = v_mode;                /* 描いてある札の言葉に合わせる */
    g_look.block = (uint8_t)(m == M_REC || m == M_PLAY ? 2U : m == M_MON || m == M_CUE ? 1U : 0U);
    if (s_probe_hold)
        s_probe_hold--;
    else if (!s_font_redraw && font_probe()) {  /* 文字 ROM の読みが替わった（ベンド）：頭から急いで読み直す */
        s_font_all = 1;
        s_font_k = 0;
        s_font_redraw = 1;
        v_font_bends++;
    }
    /* 少しずつ描き直す：字の型を 12 フレームに 1 切れ（約 2.4 秒で全部）、段を 24 フレームに 1 つ（約 2 秒で
     * 全部） */
    s_tick++;
    if (s_tick == 6 || s_tick == 18)
        s_font_due = 1;
    if (s_tick == 12)
        s_sent_due = 1;                 /* VRAM の見張り（24 フレームに 1 回） */
    if (s_tick >= 24) {
        s_tick = 0;
        s_rp_mask = (uint8_t)(s_rp_mask | (1U << s_rp_next));
        if (++s_rp_next >= RP_COUNT)
            s_rp_next = 0;
    }
    if (s_state == G_IDLE && !aux) {
        s_state = G_BUILD;
        s_job = J_BEGIN;
        s_frame_words = 0;
    }
}

/* ---------------------------------------------------------------- main.c から */

void scr_bar(void)
{
    if (v_bar < 0) {
        g_look.seat_a = g_look.seat_b = 0xFF;
        for (unsigned s = 0; s < SLOTS; s++)
            s_a[s] = s_tgt[s] = s_hit[s] = s_hitk[s] = g_look.verdict[s] = 0;
        s_src_a = SRC_NONE;
        s_answer_bar = 0;
    } else if ((v_bar & 1) == 0) {      /* 呼ぶ小節：新しい掛け合い */
        g_look.seat_a = v_caller;
        g_look.seat_b = v_resp;
        for (unsigned s = 0; s < SLOTS; s++)
            s_a[s] = s_tgt[s] = s_hit[s] = s_hitk[s] = g_look.verdict[s] = 0;
        s_src_a = v_caller == v_seat ? SRC_TX : SRC_NONE;
        s_answer_bar = 0;
    } else {                            /* 返す小節：呼びを的にする */
        g_look.seat_a = v_caller;
        g_look.seat_b = v_resp;
        if (v_role == R_ANSWER) {
            for (unsigned s = 0; s < SLOTS; s++)
                s_a[s] = v_exp[s];
            if (!v_heard_n)
                s_src_a = SRC_ROM;
        }
        for (unsigned s = 0; s < SLOTS; s++) {
            s_tgt[s] = s_a[s];
            s_hit[s] = s_hitk[s] = g_look.verdict[s] = 0;
        }
        s_answer_bar = 1;
        s_rx_good = 0;
        s_rx_heard = 0;
    }
    s_dirty[0] = s_dirty[1] = 0xFF;
    s_cver++;
    if (v_bar >= 0)
        g_look.head = 8;                /* 見出しの帯を光らせる */
}

void scr_call(unsigned slot, unsigned type, unsigned src)
{
    if (slot >= SLOTS || type < 1 || type > 4)
        return;
    s_a[slot] = (uint8_t)type;
    if (s_src_a == SRC_NONE) {
        s_src_a = (uint8_t)src;
        s_cver++;
    }
    s_dirty[0] = (uint8_t)(s_dirty[0] | (1U << slot));
    g_look.flash[0][type - 1U] = 12;
}

void scr_answer(unsigned slot, unsigned type, unsigned kind)
{
    if (slot >= SLOTS || type < 1 || type > 4)
        return;
    s_hit[slot] = (uint8_t)type;
    s_hitk[slot] = (uint8_t)kind;
    s_dirty[1] = (uint8_t)(s_dirty[1] | (1U << slot));
}

void scr_judge(unsigned slot, unsigned j)
{
    unsigned rx = j & 0x80U;
    j &= 7U;
    if (slot >= SLOTS)
        return;
    if (rx) {                           /* 聞いた判定：返しの格子に打を置く */
        unsigned t = s_tgt[slot];
        s_rx_heard = 1;
        if (j == J_GOOD && t) {
            s_hit[slot] = (uint8_t)t;
            s_hitk[slot] = K_GOOD;
            s_rx_good++;
            g_look.flash[1][t - 1U] = 12;
        } else if (j == J_LATE && t) {
            s_hit[slot] = (uint8_t)t;
            s_hitk[slot] = K_LATE;
        } else if (j == J_EXTRA) {
            s_hit[slot] = 1;
            s_hitk[slot] = K_ERR;
        }
    } else {
        g_look.block_flash = (uint8_t)(j == J_GOOD ? 5U : j == J_LATE ? 9U : 12U);
        g_look.block_kind = (uint8_t)(j == J_GOOD ? 0U : j == J_LATE ? 1U : 2U);
    }
    g_look.verdict[slot] = (uint8_t)j;
    s_dirty[1] = (uint8_t)(s_dirty[1] | (1U << slot));
    s_cver++;
}

void scr_hit(unsigned type, unsigned vel, unsigned sour, unsigned grid)
{
    if (type < 1 || type > 4)
        return;
    if (grid < 2) {
        g_look.flash[grid][type - 1U] = 12;
        if (!g_look.block_flash || g_look.block_kind == 0) {
            g_look.block_flash = sour ? 12U : 4U;
            g_look.block_kind = sour ? 2U : 0U;
        }
    }
    g_look.glow = vel >= 100U ? 4U : 2U;
    scope_trigger(type, vel, sour);
    view_hit(type, vel, sour);
}

void scr_beat(unsigned downbeat)
{
    g_look.beat = downbeat ? 8U : 5U;
    view_beat(downbeat);
}

void scr_rx_note(unsigned ch, unsigned type, unsigned vel)
{
    if (ch >= 4)
        return;
    unsigned l = (vel * 121U) >> 6;             /* 0〜127 → 0〜240（MTR_ROWS 行の 1/16） */
    if (l > s_rx_lv[ch])
        s_rx_lv[ch] = (uint8_t)l;
    snd_rx_note(ch, type, vel);                 /* 見える音の帯に、その席の音を重ねる */
    scope_arm(&s_scp[1], ch, type, vel, 0);     /* 画の型の波：聞いた音の線 */
    view_rx(ch, type, vel);
}

/* 表示のレジスタと卓の画面を全部描き直す（画の型から卓の画面に戻るとき） */
void gfx_reinit(void)
{
    s_reinit = 1;
}

void scr_midi(unsigned tx, uint8_t status, uint8_t d1, uint8_t d2, unsigned len)
{
    if ((uint8_t)(s_monq_head - s_monq_tail) >= MONQ) {
        v_mon_lost++;
        return;
    }
    struct mon_ev *e = &s_monq[s_monq_head & (MONQ - 1U)];
    e->tx = (uint8_t)tx;
    e->st = status;
    e->d1 = d1;
    e->d2 = d2;
    e->len = (uint8_t)len;
    s_monq_head++;
}

void scr_dirty(void)
{
    s_cver++;
}

/* ---------------------------------------------------------------- 起動 */

COLD void gfx_init(void)
{
    acrtc_wait();
    screen_regs();
    /* VRAM を全部消す（FIFO で） */
    const uint16_t w[8] = {W_RWPH, rwph(1, 0), W_RWPL, lo12(0), ACRTC_CLR, 0, MW - 1U,
                           (uint16_t)-(int)(VRAM_WORDS / MW - 1U)};
    acrtc_send(w, 8);
    acrtc_wait();
    for (unsigned k = 0; k < FONT_CHUNKS; k++) {
        music_step();
        font_chunk(k);
    }
    acrtc_wait();
    sentinel_write();
    for (unsigned s = 0; s < MON_SLOTS; s++) {
        for (unsigned i = 0; i < 32; i++)
            v_mon_txt[s][i] = ' ';
        g_look.mon_seat[s] = 5;
    }
    g_look.seat_a = g_look.seat_b = 0xFF;
    g_look.shown_a = g_look.shown_b = 0xFF;
    g_look.step = 0xFF;
    s_seg = 0;
    seg_open();
    s_state = G_IDLE;
    s_rp_mask = (1U << RP_COUNT) - 1U;
}
