/* fx.c：画の型の DSP と Temporal RAM（README.md §06「画の型」）。
 *
 * 線の型（7）：頂点を DSP（xform.dsp。fc85 の SAMPLE 6 の写し）で回して透視する。Data Fabric のチャネル 1 で
 * 入力の塊を Staging RAM から DSP の入力 FIFO（port 3）へ送り、続けて同じチャネルで出力 FIFO（port 4）から
 * Staging RAM へ受け取る（チャネル 0 は声の ADPCM が使う。チャネル 1 は画面のコマンドの DMA と分け合うので、
 * その DMA が止まっている、描く列を組む間に呼ぶ）。答えが来ない、尾の語が合わない、FIFO の印が立ったときは、
 * DSP をリセットして FIFO を初期化し（4 回続けばプログラムも読み込み直す）、そのフレームは 68000 の同じ式で回す。
 * 線の型を初めて見せたときに、いくつかの角で DSP と 68000 の答えを突き合わせる（v_dsp_xerr。試験が読む）。DSP は線の型を見せて
 * いる間だけ動かし、ほかの型ではリセットに留める（使わない間に崩れた FIFO を持ち越さない）。
 *
 * 残の型（8）：今の矩形（64×32 画素）を ACRTC の DRD で読んで Temporal RAM に記録し（1 語を上位・下位の 2 byte
 * に分けて 2 回、1 フレーム 1024 byte、64 KiB に 64 フレーム）、何フレームか前の記録を DWT と DMOD の OR で別の
 * 矩形に描き戻す（fc85 の SAMPLE 8 と同じ手順）。描き戻すときに Fabric の XOR で色の番号の上の 2 bit を替え、
 * 残像ごとに別の色の組で見せる。1 回の転送に 2 ms ほどかかるので、待たずに、コマンドの DMA が止まっている
 * 間に 1 段ずつ進める（fx_poll）。進めている間は、gfx.c が次の列を組まない（ACRTC の FIFO と DMA を分け合う）。
 *
 * ACRTC は FIFO が空でコマンドが終わっているときだけ書く（待たない。崩れて終わらなければ、数フレームで打ち切る）。
 */
#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "dsp.h"
#include "fabric.h"
#include "fc85.h"
#include "temporal.h"
#include "vs.h"
#include "xform.h"

#define AUX_CH       1U                 /* 画面のコマンドの DMA と同じチャネル */
#define XF_IN        0x7E00U            /* Staging RAM の byte 番地：声の ADPCM（〜$60D8）と列の区切り（$8000〜）の間 */
#define XF_OUT       0x7F00U
#define XF_HEAD      0x53U              /* xform.inc と同じ値 */
#define XF_TAIL      0xACU
#define XF_CX        128
#define XF_CY        96
#define XF_TRIES     1500U              /* Fabric の DONE を見る回数（1 回 約 4 µs） */
#define RELOAD_EVERY 4U
#define EC_WORDS     (FX_EC_W * FX_EC_H)
#define EC_BYTES     (2U * EC_WORDS)
#define EC_TIMEOUT   4U                 /* 段が終わらないとき打ち切るまでのフレーム */

uint8_t v_dsp_ok;                       /* DSP にプログラムを読み込めた */
uint16_t v_dsp_runs;                    /* DSP で回したフレーム */
uint16_t v_dsp_err;                     /* DSP の誤り（68000 で回した） */
uint16_t v_dsp_xerr;                    /* 突合せで食い違った語 */
uint16_t v_dsp_checks;                  /* 突合せをした回数（線の型を初めて見せたときに 1） */
uint16_t v_fx_err;                      /* 残の型の打切り */
uint16_t v_echo_recs;                   /* 記録したフレーム */
uint8_t v_dsp_on;                       /* DSP を動かしている（線の型の間だけ。ほかはリセットに留めて軽くする） */
static uint8_t s_seq, s_err_run;

/* ---------------------------------------------------------------- 線の型：回して透視する */

static void dsp_restart(void)
{
    fab_stop(AUX_CH);
    dsp_reset();
    REG_FABRIC_PORT_RESET = (uint16_t)((1U << PORT_DSP_IN) | (1U << PORT_DSP_OUT));
    dsp_clear_flags();
    dsp_start(DSP_CTRL_BIO_INPUT);
    v_dsp_on = 1;
}

/* DSP をリセットに留める（線の型でないとき。プログラムは残り、次の fx_xform が動かし直す） */
void fx_park(void)
{
    if (v_dsp_on) {
        dsp_reset();
        v_dsp_on = 0;
    }
}

static void dsp_reload(void)
{
    fab_stop(AUX_CH);
    v_dsp_ok = dsp_load(xform_code, xform_code_WORDS, 0) == 0;
    if (v_dsp_ok)
        dsp_restart();
}

/* 1 回の転送をして待つ（DSP が答えなければ打ち切る）。DONE で 1 */
static int run(const struct fab_xfer *x)
{
    fab_set(AUX_CH, x);
    fab_start(AUX_CH);
    for (unsigned i = 0; i < XF_TRIES; i++) {
        unsigned st = fab_status(AUX_CH);
        if (st & (FAB_ST_DONE | FAB_ST_ERROR)) {
            fab_stop(AUX_CH);
            return !(st & FAB_ST_ERROR);
        }
    }
    fab_stop(AUX_CH);
    return 0;
}

/* 積の和を 15 bit 右へ（負の向きに切り捨て）。DSP の SACH ,1 と同じ */
static int16_t shr15(int32_t p)
{
    return (int16_t)((int32_t)((uint32_t)p << 1) >> 16);
}

static void xf68(const int16_t *v, unsigned n, unsigned a, unsigned b, unsigned c, int16_t *out)
{
    int16_t sa = xf_sin[a & 255U], ca = xf_sin[(a + 64U) & 255U];
    int16_t sb = xf_sin[b & 255U], cb = xf_sin[(b + 64U) & 255U];
    int16_t sc = xf_sin[c & 255U], cc = xf_sin[(c + 64U) & 255U];
    for (unsigned i = 0; i < n; i++, v += 3, out += 2) {
        int16_t x = v[0], y = v[1], z = v[2];
        int16_t y1 = shr15(muls16(y, ca) - muls16(z, sa));
        int16_t z1 = shr15(muls16(y, sa) + muls16(z, ca));
        int16_t x2 = shr15(muls16(x, cb) + muls16(z1, sb));
        int16_t z2 = shr15(muls16(z1, cb) - muls16(x, sb));
        int16_t x3 = shr15(muls16(x2, cc) - muls16(y1, sc));
        int16_t y3 = shr15(muls16(x2, sc) + muls16(y1, cc));
        int16_t k = (int16_t)xf_persp[(unsigned)(z2 + 128) & 255U];
        out[0] = (int16_t)(shr15(muls16(x3, k)) + XF_CX);
        out[1] = (int16_t)(shr15(muls16(y3, k)) - XF_CY);
    }
}

static int dsp_xform(const int16_t *v, unsigned n, unsigned a, unsigned b, unsigned c, int16_t *out)
{
    volatile uint16_t *in = (volatile uint16_t *)(STAGING + XF_IN);
    volatile uint16_t *o = (volatile uint16_t *)(STAGING + XF_OUT);
    s_seq = (uint8_t)(s_seq + 1U);
    uint16_t tail = (uint16_t)((XF_TAIL << 8) | s_seq);
    in[0] = (uint16_t)((XF_HEAD << 8) | s_seq);
    in[1] = (uint16_t)a;
    in[2] = (uint16_t)b;
    in[3] = (uint16_t)c;
    in[4] = (uint16_t)n;
    for (unsigned i = 0; i < 3U * n; i++)
        in[5 + i] = (uint16_t)v[i];
    o[2U * n] = 0;                      /* 古い尾の語を受け取らない */
    const struct fab_xfer tx = {.src = PORT_STAGING, .dst = PORT_DSP_IN, .src_addr = XF_IN,
                                .count = (uint16_t)(5U + 3U * n), .src_step = 2, .format = FMT_16_16,
                                .trigger = TRG_NOW};
    const struct fab_xfer rx = {.src = PORT_DSP_OUT, .dst = PORT_STAGING, .dst_addr = XF_OUT,
                                .count = (uint16_t)(2U * n + 1U), .dst_step = 2, .format = FMT_16_16,
                                .trigger = TRG_NOW};
    int ok = run(&tx) && run(&rx) && !(dsp_status() & (DSP_ST_UNDERRUN | DSP_ST_OVERRUN)) && o[2U * n] == tail;
    if (!ok) {
        v_dsp_err++;
        if (++s_err_run % RELOAD_EVERY == 0)
            dsp_reload();
        else
            dsp_restart();
        return 0;
    }
    s_err_run = 0;
    for (unsigned i = 0; i < 2U * n; i++)
        out[i] = (int16_t)o[i];
    v_dsp_runs++;
    return 1;
}

static void cross_check(void);

int fx_xform(const int16_t *v, unsigned n, unsigned a, unsigned b, unsigned c, int16_t *out)
{
    if (n > FX_MAXV)
        n = FX_MAXV;
    if (v_dsp_ok && !(fab_status(AUX_CH) & FAB_ST_BUSY)) {
        if (!v_dsp_on)
            dsp_restart();
        if (!v_dsp_checks)
            cross_check();
        if (dsp_xform(v, n, a, b, c, out))
            return 1;
    }
    xf68(v, n, a, b, c, out);
    return 0;
}

/* いくつかの角で DSP と 68000 の答えを突き合わせる（線の型を初めて見せたフレームに 1 回。起動を遅らせない） */
static void cross_check(void)
{
    static const int16_t cube[8 * 3] = {-70, -70, -70, 70, -70, -70, 70, 70, -70, -70, 70, -70,
                                        -70, -70, 70,  70, -70, 70,  70, 70, 70,  -70, 70, 70};
    static const uint8_t ang[][3] = {{0, 0, 0}, {17, 200, 33}, {90, 45, 250}, {128, 64, 7}, {201, 3, 160}};
    uint16_t runs = v_dsp_runs;
    for (unsigned t = 0; t < sizeof ang / sizeof ang[0]; t++) {
        int16_t d[16], m[16];
        if (!v_dsp_ok || !dsp_xform(cube, 8, ang[t][0], ang[t][1], ang[t][2], d))
            continue;
        xf68(cube, 8, ang[t][0], ang[t][1], ang[t][2], m);
        for (unsigned i = 0; i < 16; i++)
            if (d[i] != m[i])
                v_dsp_xerr++;
    }
    v_dsp_runs = runs;                  /* 回したフレームには数えない */
    v_dsp_checks++;
}

/* 起動：DSP にプログラムを読み込んで、リセットに留める */
COLD void fx_init(void)
{
    dsp_reload();
    fx_park();
}

/* ---------------------------------------------------------------- 残の型：記録と描き戻し */

enum { AX_IDLE, AX_CAP_HI, AX_CAP_LO, AX_PLAY_HI, AX_PLAY_LO, AX_END };
static uint8_t s_ax, s_ax_run, s_ax_play;
static uint16_t s_ax_t0, s_ax_src, s_ax_flip;
static uint32_t s_ax_now, s_ax_to;
static uint16_t s_tbase;                /* 今のフレームを記録する Temporal RAM の番地 */

int fx_busy(void)
{
    return s_ax != AX_IDLE;
}

void fx_echo_reset(void)
{
    tmp_reset(0);
    s_tbase = 0;
}

static int acrtc_free(uint16_t sr)
{
    return (sr & (ACRTC_SR_WFE | ACRTC_SR_CED)) == (ACRTC_SR_WFE | ACRTC_SR_CED);
}

static void set_ddm(int on)
{
    uint16_t ccr = acrtc_read_reg(ACRTC_CCR);
    acrtc_write_reg(ACRTC_CCR, on ? (uint16_t)(ccr | ACRTC_CCR_DDM) : (uint16_t)(ccr & ~ACRTC_CCR_DDM));
}

static void fail(void)
{
    fab_stop(AUX_CH);
    acrtc_abort();
    set_ddm(0);
    s_ax = AX_IDLE;
    s_ax_run = 0;
    v_fx_err++;
}

/* 段 st の ACRTC のコマンド（RWP と矩形）を空の FIFO に書き（7 語なので待たない）、転送を始める */
static void issue(unsigned st)
{
    uint32_t at = st <= AX_CAP_LO ? s_ax_now : s_ax_to;
    uint16_t cmd = st <= AX_CAP_LO ? ACRTC_DRD : st == AX_PLAY_HI ? ACRTC_DWT : (uint16_t)(ACRTC_DMOD | ACRTC_OPM_OR);
    struct fab_xfer x = {.count = EC_WORDS, .trigger = TRG_NOW};
    if (st <= AX_CAP_LO) {
        if (st == AX_CAP_HI)
            tmp_seek(s_tbase, tmp_rptr());
        x.src = PORT_ACRTC;
        x.dst = PORT_TEMPORAL_W;
        x.format = st == AX_CAP_HI ? FMT_16_8_HI : FMT_16_8_LO;
    } else {
        if (st == AX_PLAY_HI)
            tmp_seek(tmp_wptr(), s_ax_src);
        x.src = PORT_TEMPORAL_R;
        x.dst = PORT_ACRTC;
        x.format = FMT_8_16;
        x.shift = st == AX_PLAY_HI ? 8U : 0U;     /* 上位 byte は DWT で（下位は 0）、下位 byte は DMOD の OR で */
        x.flip = st == AX_PLAY_HI ? (uint16_t)(s_ax_flip << 8) : s_ax_flip;
    }
    REG_ACRTC_AR = ACRTC_FIFO;
    REG_ACRTC_DATA = ACRTC_WPR | ACRTC_P_RWPH;
    REG_ACRTC_DATA = (uint16_t)(0x4000U | ((at >> 12) & 0xFFU));
    REG_ACRTC_DATA = ACRTC_WPR | ACRTC_P_RWPL;
    REG_ACRTC_DATA = (uint16_t)((at & 0x0FFFU) << 4);
    REG_ACRTC_DATA = cmd;
    REG_ACRTC_DATA = FX_EC_W - 1U;
    REG_ACRTC_DATA = (uint16_t)-(int)(FX_EC_H - 1U);
    fab_set(AUX_CH, &x);
    fab_start(AUX_CH);
    s_ax_run = 1;
}

int fx_echo(uint32_t now, uint32_t to, unsigned back, unsigned flip)
{
    if (s_ax != AX_IDLE || (fab_status(AUX_CH) & FAB_ST_BUSY) || !acrtc_free(REG_ACRTC_SR))
        return 0;
    s_ax_now = now;
    s_ax_to = to;
    s_ax_play = back != 0;
    s_ax_src = (uint16_t)(s_tbase - back * EC_BYTES);
    s_ax_flip = (uint16_t)((flip & 15U) * 0x11U);
    s_ax_t0 = (uint16_t)bios_frame;
    set_ddm(1);
    s_ax = AX_CAP_HI;
    issue(AX_CAP_HI);
    return 1;
}

void fx_poll(void)
{
    if (s_ax == AX_IDLE)
        return;
    uint16_t sr = REG_ACRTC_SR;
    if (sr & ACRTC_SR_CER) {
        fail();
        return;
    }
    if (s_ax_run) {
        unsigned st = fab_status(AUX_CH);
        if (st & FAB_ST_ERROR) {
            fail();
            return;
        }
        if (!(st & FAB_ST_DONE))
            goto wait;
        fab_stop(AUX_CH);
        s_ax_run = 0;
        s_ax++;
        if (s_ax == AX_PLAY_HI && !s_ax_play)
            s_ax = AX_END;
        sr = REG_ACRTC_SR;
    }
    if (!acrtc_free(sr))                /* 書いた語が VRAM に入り終えるのを待つ */
        goto wait;
    if (s_ax == AX_END) {
        set_ddm(0);
        s_tbase = (uint16_t)(s_tbase + EC_BYTES);
        v_echo_recs++;
        s_ax = AX_IDLE;
        return;
    }
    issue(s_ax);
    return;
wait:
    if ((uint16_t)((uint16_t)bios_frame - s_ax_t0) > EC_TIMEOUT)
        fail();
}
