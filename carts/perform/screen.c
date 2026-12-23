/* screen.c：PERFORM の画面（撮って映すための、太く読みやすい表示）。説明は README.md §06。
 *
 * 画面は段に分ける：頭（題・録音・入力の針）、BASS・LEAD・PAD・TEX の 4 段、太鼓の段（8 つの印）。
 * 動きはできるだけパレットで見せ、ACRTC の描画を減らす（音が先）：
 *   - 段ごとの色（パレットの 1〜3）を HBlank の割込み（irq.S）で段の区切りのラスタに替える。部の名前は色 2 で
 *     描いてあり、音が出るとその段の色 2 が明るくなる。
 *   - 太鼓の印はパレットの 6〜13。叩くとその色が光って消えていく。キックで枠の色 15 が脈打つ。
 * ACRTC で描くのは、音色の名前、鳴っている音の名前、波形の絵（変わったときだけ。少しずつ）。
 * 字は文字 ROM にある英字・数字・空白だけを使う（記号の字形はまだない。シャープは S と書く）。
 */
#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "fc85.h"
#include "perform.h"
#include "video.h"

enum { C_BG = 0, C_DIM = 1, C_BRIGHT = 2, C_WAVE = 3, C_TEXT_DIM = 4, C_TEXT = 5, C_PAD0 = 6, C_MARK = 14,
       C_FRAME = 15 };

static volatile uint8_t s_pal_back;     /* 次の VBlank で、変わらない色も書く */
enum { PAL_TEXT_DIM = 0x778, PAL_TEXT = 0xFFF, PAL_MARK = 0xFF8 };
enum { LANE_H = 30, LANE_Y0 = 16, DRUM_Y = 136, WAVE_X = 180, WAVE_W = 64, WAVE_H = 22, NOTE_X = 40 };

#define LANE_Y(k) (LANE_Y0 + (k) * LANE_H)

/* 段の色（暗い・明るい（動き）・波形）。明るいは動きで mid から full へ */
static const uint16_t s_lane_dim[LANES] = {0x333, 0x400, 0x440, 0x043, 0x304, 0x024};
static const uint16_t s_lane_mid[LANES] = {0xAAA, 0xA42, 0xAA3, 0x3A8, 0x84A, 0x48A};
static const uint16_t s_lane_full[LANES] = {0xFFF, 0xF84, 0xFF8, 0x8FE, 0xD8F, 0x8DF};
static const uint16_t s_lane_wave[LANES] = {0x6F6, 0xF62, 0xFD2, 0x2E9, 0xB5F, 0x4AF};
static const uint16_t s_pad_lit[NPADI] = {0xF22, 0xF80, 0xEEE, 0xF5C, 0xFF3, 0xBF3, 0x3FF, 0xA6F};
static const char *const s_pad_name[NPADI] = {"BD", "SUB", "SD", "CLP", "CH", "OH", "PRC", "BRK"};
static const char *const s_part_name[NPART] = {"BASS", "LEAD", "PAD ", "TEX ", "DRUM"};
static const char *const s_part_ch[NPART] = {"CH1", "CH2", "CH3", "CH4", "CH10"};

struct view g_view;
volatile uint8_t g_lane_idx;
volatile uint16_t g_lane_next = 0xFFFF;
uint8_t g_lane_line[LANES];
volatile uint16_t g_lane_col[LANES][3];
void (*g_video_prev)(void);

static uint8_t s_drawn_notes[NPART][4];
static uint8_t s_wave_job = 0xFF;       /* 描いている波形の段 */
static uint8_t s_wave_step;
static uint8_t s_wave_y[WAVE_W / 2];    /* 描く棒の高さ（-WAVE_H/2〜） */
static uint8_t s_wave_wait[NPART];      /* 描き直すまでのフレーム */
static uint8_t s_jobs;                  /* このフレームに描いた仕事の数 */
static uint8_t s_rec_drawn = 0xFF;
static uint8_t s_meter_drawn;
static uint8_t s_grain_drawn = 0xFF;
static uint8_t s_grain_wait;

/* 決闘の画（太鼓の段を置き換える。README.md §11） */
enum { DUEL_TEXT_Y = DRUM_Y + 3, DUEL_CALL_Y = DRUM_Y + 14, DUEL_ANS_Y = DRUM_Y + 31, DUEL_ROW_H = 15,
       DUEL_PROG_Y = DRUM_Y + 49 };
static const uint16_t s_duel_col[NPADI] = {0x223, 0xFE9, 0x4F6, 0xFC3, 0xF33, 0xC5F, 0x8BF, 0x669};
static uint8_t s_area_mode;             /* 太鼓の段に描いてあるもの：0 太鼓の印、1 決闘 */
static uint8_t s_area_step;             /* 描き直しの段（0 は済み）。起動の時は draw_static が太鼓を描く */
static uint8_t s_head_mode;             /* 頭の題：0 PERFORM、1 決闘の席と役 */
static uint8_t s_head_seat = 0xFF;      /* 頭に描いた席 */

/* 4 bit の RGB を a（0〜255）で混ぜる */
/* x から y へ i/15 だけ寄せた色（起動のときに表を作るのに使う） */
static uint16_t mix(uint16_t x, uint16_t y, int i)
{
    uint16_t out = 0;
    for (unsigned sh = 0; sh < 12; sh += 4) {
        int cx = (x >> sh) & 15, cy = (y >> sh) & 15;
        int c = cx + ((cy - cx) * i) / 15;
        out = (uint16_t)(out | ((unsigned)(c & 15) << sh));
    }
    return out;
}

/* 色の段（16 段）。起動のときに作り、フレームごとには表を引くだけにする */
static uint16_t s_ramp_bright[NPART][16], s_ramp_wave[NPART][16], s_ramp_pad[NPADI][16], s_ramp_frame[16];

/* VBlank のフック（割込みの中）：次のフレームの段の色を頭から、太鼓の色、枠の色 */
static uint16_t s_pad_col[NPADI];
static uint16_t s_frame_col;

static void vbl_hook(void)
{
    /* 頭の段の色はここで書く（その区切りは表示の前のラスタで、HBlank の割込みが来ない） */
    REG_PALETTE(C_DIM) = g_lane_col[0][0];
    REG_PALETTE(C_BRIGHT) = g_lane_col[0][1];
    REG_PALETTE(C_WAVE) = g_lane_col[0][2];
    g_lane_idx = 1;
    g_lane_next = g_lane_line[1];
    /* 録音中は表示の頭から録り続ける（irq.S の VBlank の録りの中でここに来たときは、戻ってから irq.S が
     * 次のラスタを書き直す） */
    if (g_rec_on) {
        g_rec_cmp = HW_DISP_FIRST;
        REG_VIDEO_LINE_CMP = HW_DISP_FIRST;
    } else {
        REG_VIDEO_LINE_CMP = g_lane_line[1];
    }
    if (g_roll_show) {                  /* 決闘の場面（roll.c） */
        for (unsigned k = 0; k < 12; k++)
            REG_PALETTE(4U + k) = g_roll_pal[k];
        return;
    }
    if (s_pal_back) {                   /* 場面から戻った：卓の画面では変わらない色（毎フレーム書くと録音の標本が減る） */
        s_pal_back = 0;
        REG_PALETTE(C_TEXT_DIM) = PAL_TEXT_DIM;
        REG_PALETTE(C_TEXT) = PAL_TEXT;
        REG_PALETTE(C_MARK) = PAL_MARK;
    }
    for (unsigned k = 0; k < NPADI; k++)
        REG_PALETTE(C_PAD0 + k) = s_pad_col[k];
    REG_PALETTE(C_FRAME) = s_frame_col;
}

static uint8_t s_prog_half[4];          /* 1：番号を描いた（次に名前） */

static void put_text(int x, int y, const char *s, unsigned fg, unsigned bg)
{
    bios_puts(x, y, s, fg, bg);
}

static void draw_pad(unsigned k)
{
    int x = (int)k * 32;
    acrtc_color(C_PAD0 + k);
    acrtc_fill(x + 1, DRUM_Y + 14, x + 30, DRUM_Y + 53, 0);
    unsigned len = 0;
    while (s_pad_name[k][len])
        len++;
    put_text(x + 16 - (int)len * 4, DRUM_Y + 30, s_pad_name[k], C_TEXT, C_PAD0 + k);
}

static void draw_drum_label(void)
{
    put_text(4, DRUM_Y + 3, "DRUM", C_BRIGHT, C_BG);
    put_text(40, DRUM_Y + 3, "CH10", C_TEXT_DIM, C_BG);
}

/* 卓の画面の動かない所。小さな仕事に分ける（決闘の場面から戻るときは、音の刻みの合間に進める） */
SIZED int screen_desk_step(unsigned n)
{
    if (n == 0) {
        acrtc_color(C_BG);
        acrtc_fill(0, 0, 255, 191, 0);
    } else if (n == 1) {
        put_text(4, 4, "FC85 PERFORM", C_TEXT, C_BG);
        acrtc_color(C_FRAME);
        acrtc_fill(0, 14, 255, 14, 0);
    } else if (n < 6) {
        unsigned k = n - 2U;
        int y = LANE_Y(k);
        acrtc_color(C_DIM);
        acrtc_fill(0, y + LANE_H - 1, 255, y + LANE_H - 1, 0);
        acrtc_box(WAVE_X - 2, y + 2, WAVE_X + WAVE_W + 1, y + 3 + WAVE_H + 1, 0);
        put_text(4, y + 4, s_part_name[k], C_BRIGHT, C_BG);
        put_text(4, y + 16, s_part_ch[k], C_TEXT_DIM, C_BG);
    } else if (n == 6) {
        draw_drum_label();
    } else if (n < 7 + NPADI) {
        draw_pad(n - 7U);
    } else {
        acrtc_color(C_FRAME);
        acrtc_box(0, 0, 255, 191, 0);
        return 0;
    }
    return 1;
}

static void draw_static(void)
{
    for (unsigned n = 0; screen_desk_step(n); n++) {
    }
}

static void lanes_desk(void)
{
    for (unsigned k = 0; k < LANES; k++) {
        unsigned y = k == 0 ? 0 : (k < 5 ? LANE_Y(k - 1) : DRUM_Y);
        g_lane_line[k] = (uint8_t)(VIDEO_TOP_RASTER + y - 2U);
        g_lane_col[k][0] = s_lane_dim[k];
        g_lane_col[k][1] = s_lane_mid[k];
        g_lane_col[k][2] = s_lane_wave[k];
    }
}

/* 卓の画面の動かない所を描いた後：段の色を戻し、変わる所を描き直させる */
void screen_desk_back(void)
{
    uint16_t sr = fc85_irq_disable();
    lanes_desk();
    s_pal_back = 1;
    fc85_irq_restore(sr);
    for (unsigned p = 0; p < NPART; p++) {
        s_prog_half[p & 3U] = 0;
        for (unsigned k = 0; k < 4; k++)
            s_drawn_notes[p][k] = 0xFE;
    }
    s_wave_job = 0xFF;
    s_rec_drawn = 0xFF;
    s_grain_drawn = 0xFF;
    s_meter_drawn = 0;
    s_area_mode = s_area_step = 0;
    s_head_mode = 0;
    s_head_seat = 0xFF;
    g_view.dirty_prog = 0x1F;
    g_view.dirty_wave = 0x1F;
    g_view.dirty_notes = 0x0F;
}

SIZED void screen_init(void)
{
    static const uint16_t pal[16] = {0x000, 0x333, 0xFFF, 0x6F6, PAL_TEXT_DIM, PAL_TEXT, 0x112, 0x112,
                                     0x112, 0x112, 0x112, 0x112, 0x112, 0x112, PAL_MARK, 0x335};
    bios_set_pal(pal);
    lanes_desk();
    for (int i = 0; i < 16; i++) {
        for (unsigned p = 0; p < NPART; p++) {
            s_ramp_bright[p][i] = mix(s_lane_mid[p + 1], s_lane_full[p + 1], i);
            s_ramp_wave[p][i] = mix(mix(s_lane_dim[p + 1], s_lane_wave[p + 1], 8), s_lane_wave[p + 1], i);
        }
        for (unsigned k = 0; k < NPADI; k++)
            s_ramp_pad[k][i] = mix(0x112, s_pad_lit[k], i);
        s_ramp_frame[i] = mix(0x335, 0xF43, i);
    }
    for (unsigned k = 0; k < NPADI; k++)
        s_pad_col[k] = 0x112;
    s_frame_col = 0x335;
    draw_static();
    screen_desk_back();
}

/* 割込みを入れる：HBlank（段の色と録音）と VBlank のフック */
SIZED void screen_start(void)
{
    uint16_t sr = fc85_irq_disable();
    g_video_prev = fc85_set_vector(VEC_AUTO1 + IRQ_VIDEO - 1U, perf_hbl_irq);
    REG_VIDEO_LINE_CMP = g_lane_line[1];
    REG_VIDEO_IRQ = (uint16_t)((REG_VIDEO_IRQ & VIRQ_VBL_EN) | VIRQ_HBL_EN | VIRQ_LINE_CMP | VIRQ_HBL);
    bios_vbl_hook = vbl_hook;
    fc85_irq_restore(sr);
}

/* 1 フレームに 1 回：色を決め、光を下げる */
void screen_frame(void)
{
    s_jobs = 0;
    if (g_roll_show)
        roll_frame();
    for (unsigned p = 0; p < NPART; p++) {
        unsigned a = g_view.act[p];
        if (!g_roll_show) {
            g_lane_col[p + 1][1] = s_ramp_bright[p][a >> 4];
            g_lane_col[p + 1][2] = s_ramp_wave[p][a >> 4];
        }
        g_view.act[p] = (uint8_t)(a > 12 ? a - 12 : 0);
        if (s_wave_wait[p])
            s_wave_wait[p]--;
    }
    for (unsigned k = 0; k < NPADI; k++) {
        unsigned a = g_view.pad[k];
        s_pad_col[k] = s_area_mode ? s_duel_col[k] : s_ramp_pad[k][a >> 4];
        g_view.pad[k] = (uint8_t)(a > 24 ? a - 24 : 0);
    }
    unsigned kk = g_view.kick;
    s_frame_col = s_ramp_frame[kk >> 4];
    g_view.kick = (uint8_t)(kk > 20 ? kk - 20 : 0);
    /* 頭の色 2：録音の間は赤く */
    if (!g_roll_show)
        g_lane_col[0][1] = g_rec_on ? (g_rec_on == 1 ? 0xF80 : 0xF22) : 0xFFF;
    if (s_grain_wait)
        s_grain_wait--;
}

/* ------------------------------------------------------------------ 描く仕事 */

static const char s_note_names[12][2] = {{'C', ' '}, {'C', 'S'}, {'D', ' '}, {'D', 'S'}, {'E', ' '}, {'F', ' '},
                                         {'F', 'S'}, {'G', ' '}, {'G', 'S'}, {'A', ' '}, {'A', 'S'}, {'B', ' '}};

static void note_text(uint8_t n, char *out)
{
    if (n > 127) {
        out[0] = out[1] = out[2] = ' ';
        return;
    }
    unsigned o = 0, k = n;
    while (k >= 12) {
        k -= 12;
        o++;
    }
    out[0] = s_note_names[k][0];
    out[1] = s_note_names[k][1];
    out[2] = (char)('0' + (o == 0 ? 0 : o - 1));
}

/* 音色の番号と名前。字は 1 つ約 0.2 ms かかるので、番号と名前を別の仕事にする */
static int job_prog(void)
{
    uint8_t d = g_view.dirty_prog;
    if (!d)
        return 0;
    for (unsigned p = 0; p < 4; p++) {
        if (!(d & (1U << p)))
            continue;
        uint8_t prog;
        const char *name = synth_prog_name(p, &prog);
        int y = LANE_Y(p) + 4;
        if (!s_prog_half[p]) {
            char num[3] = {(char)('0' + prog / 10), (char)('0' + prog % 10), 0};
            put_text(NOTE_X, y, num, C_TEXT_DIM, C_BG);
            s_prog_half[p] = 1;
        } else {
            put_text(NOTE_X + 20, y, name, C_TEXT, C_BG);
            s_prog_half[p] = 0;
            g_view.dirty_prog = (uint8_t)(g_view.dirty_prog & ~(1U << p));
        }
        return 1;
    }
    g_view.dirty_prog = 0;
    return 0;
}

/* 押している鍵（4 つまで）。変わった欄を 1 つずつ描く */
static int job_notes(void)
{
    uint8_t d = g_view.dirty_notes;
    if (!d)
        return 0;
    for (unsigned p = 0; p < 4; p++) {
        if (!(d & (1U << p)))
            continue;
        for (unsigned k = 0; k < 4; k++) {
            uint8_t n = g_view.note[p][k];
            if (s_drawn_notes[p][k] == n)
                continue;
            s_drawn_notes[p][k] = n;
            char s[4];
            note_text(n, s);
            s[3] = 0;
            put_text(NOTE_X + (int)k * 32, LANE_Y(p) + 16, s, C_BRIGHT, C_BG);
            return 1;
        }
        g_view.dirty_notes = (uint8_t)(g_view.dirty_notes & ~(1U << p));
    }
    return 0;
}

/* 波形の絵：32 本の棒（2 ドットずつ）。1 回に 8 本ずつ描く */
static void wave_prepare(unsigned p)
{
    struct wave_view w;
    synth_wave_view(p, &w);
    if (!w.data) {
        for (unsigned k = 0; k < WAVE_W / 2; k++)
            s_wave_y[k] = 128;
        return;
    }
    unsigned per = w.len / (WAVE_W / 2);             /* 1 本の byte の数 */
    if (w.len <= 256) {
        /* 1 本は per 標本の平均（1 標本ずつ拾うと、字形の表は字の同じ列ばかり拾って平らに見える） */
        for (unsigned k = 0; k < WAVE_W / 2; k++) {
            unsigned sum = 0;
            for (unsigned j = 0; j < per; j++)
                sum += w.data[k * per + j];
            s_wave_y[k] = (uint8_t)(sum / per);
        }
        return;
    }
    /* 長い音：1 本の中の大きさの山（中央からの差）を、16 byte おきに見て */
    for (unsigned k = 0; k < WAVE_W / 2; k++) {
        const uint8_t *s = w.data + k * per;
        unsigned peak = 0;
        for (unsigned j = 0; j < per; j += 16) {
            unsigned d = s[j] >= 128 ? s[j] - 128U : 128U - s[j];
            if (d > peak)
                peak = d;
        }
        s_wave_y[k] = (uint8_t)(128 + peak);
    }
}

static int job_wave(int video_ok)
{
    if (s_wave_job == 0xFF) {
        uint8_t d = g_view.dirty_wave;
        for (unsigned p = 0; p < NPART; p++) {
            if (!(d & (1U << p)) || s_wave_wait[p])
                continue;
            if (p == PT_DRUM && (s_area_mode || s_area_step))
                continue;                       /* 太鼓の段は決闘の画か、描き直しの途中 */
            g_view.dirty_wave = (uint8_t)(g_view.dirty_wave & ~(1U << p));
            s_wave_job = (uint8_t)p;
            s_wave_step = 0;
            s_wave_wait[p] = 6;
            wave_prepare(p);
            break;
        }
        if (s_wave_job == 0xFF)
            return 0;
    }
    if (!video_ok)
        return 0;
    unsigned p = s_wave_job;
    int y0 = p < 4 ? LANE_Y(p) + 3 : DRUM_Y + 1;
    int x0 = p < 4 ? WAVE_X : 180;
    int h = p < 4 ? WAVE_H : 10;
    int mid = y0 + h / 2;
    unsigned k0 = s_wave_step * 8U;
    acrtc_color(C_BG);
    acrtc_fill(x0 + (int)k0 * 2, y0, x0 + (int)k0 * 2 + 15, y0 + h, 0);
    acrtc_color(C_WAVE);
    for (unsigned k = k0; k < k0 + 8; k++) {
        int dy = (int)(((int32_t)(int16_t)((int)s_wave_y[k] - 128) * (int16_t)h) >> 8);
        int x = x0 + (int)k * 2;
        if (dy >= 0)
            acrtc_fill(x, mid - dy, x + 1, mid, 0);
        else
            acrtc_fill(x, mid, x + 1, mid - dy, 0);
    }
    if (++s_wave_step >= (WAVE_W / 2) / 8)
        s_wave_job = 0xFF;
    return 1;
}

/* TEX の粒の位置の印（波形の下の線） */
static int job_grain(void)
{
    if (s_grain_wait)
        return 0;
    uint8_t pos = g_view.grain_on ? g_view.grain_pos : 0xFF;
    if (pos == s_grain_drawn)
        return 0;
    s_grain_wait = 3;
    int y = LANE_Y(3) + 3 + WAVE_H + 3;
    if (s_grain_drawn != 0xFF) {
        acrtc_color(C_BG);
        int x = WAVE_X + (s_grain_drawn >> 2);
        acrtc_fill(x - 1, y, x + 1, y + 1, 0);
    }
    s_grain_drawn = pos;
    if (pos != 0xFF) {
        acrtc_color(C_MARK);
        int x = WAVE_X + (pos >> 2);
        acrtc_fill(x - 1, y, x + 1, y + 1, 0);
    }
    return 1;
}

/* 頭：録音の様子と入力の針 */
static int job_header(void)
{
    uint8_t r = g_rec_on;
    if (r != s_rec_drawn) {
        s_rec_drawn = r;
        const char *s = r == 1 ? "ARM REC" : r == 2 ? "REC    " : "       ";
        put_text(120, 4, s, C_BRIGHT, C_BG);
        if (r)
            put_text(152, 4, g_rec_slot == 2 ? "01" : g_rec_slot ? "1 " : "0 ", C_BRIGHT, C_BG);
        return 1;
    }
    unsigned lv = synth_rec_level();
    uint8_t m = (uint8_t)((lv > 127 ? 127 : lv) >> 2);   /* 0〜31 */
    if (m != s_meter_drawn) {
        acrtc_color(C_BG);
        acrtc_fill(176 + m * 2, 5, 247, 10, 0);
        if (m) {
            acrtc_color(C_WAVE);
            acrtc_fill(176, 5, 176 + m * 2 - 1, 10, 0);
        }
        s_meter_drawn = m;
        g_rec_peak = (uint8_t)(g_rec_peak > 6 ? g_rec_peak - 6 : 0);
        return 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ 決闘の画（README.md §11） */

static const char *const s_role_name[] = {"      ", "CUE   ", "CALL  ", "LISTEN", "ANSWER", "JUDGE ", "WATCH "};

/* 格子の升の幅（2 の何乗か）と左の余白 */
static unsigned duel_shift(unsigned *x0)
{
    unsigned cells = g_duel.cells;
    unsigned sh = cells <= 16 ? 4U : cells <= 32 ? 3U : 2U;
    unsigned w = cells << sh;
    *x0 = w < 256 ? (256 - w) >> 1 : 0;
    return sh;
}

/* 格子の行の地：升の色で塗り、拍の境に地の色の線 */
static void duel_row_bg(int y)
{
    unsigned x0, sh = duel_shift(&x0);
    unsigned w = (unsigned)g_duel.cells << sh;
    acrtc_color(C_BG);
    acrtc_fill(1, y, 254, y + DUEL_ROW_H - 1, 0);
    acrtc_color(DCOL_CELL);
    acrtc_fill((int)x0 + 1, y, (int)(x0 + w) - 2 > 254 ? 254 : (int)(x0 + w) - 2, y + DUEL_ROW_H - 1, 0);
    acrtc_color(C_BG);
    for (unsigned c = 4; c < g_duel.cells; c += 4) {
        int x = (int)(x0 + (c << sh)) - 1;
        acrtc_fill(x, y, x, y + DUEL_ROW_H - 1, 0);
    }
}

/* 太鼓の段を、太鼓の印か決闘の画に描き直す（モードが変わったとき、少しずつ） */
static int job_area(void)
{
    if (s_area_step == 0) {
        if (g_duel.on == s_area_mode)
            return 0;
        s_area_step = 1;
    }
    unsigned duel = g_duel.on;
    if (s_area_step == 1) {
        acrtc_color(C_BG);
        acrtc_fill(1, DRUM_Y + 1, 254, 190, 0);
        s_area_step = 2;
        return 1;
    }
    if (!duel) {
        if (s_area_step == 2)
            draw_drum_label();
        else
            draw_pad(s_area_step - 3U);
        if (++s_area_step > 2 + NPADI) {
            s_area_step = 0;
            s_area_mode = 0;
            g_view.dirty_wave |= (uint8_t)(1U << PT_DRUM);
        }
        return 1;
    }
    duel_row_bg(s_area_step == 2 ? DUEL_CALL_Y : DUEL_ANS_Y);
    if (++s_area_step > 3) {
        s_area_step = 0;
        s_area_mode = 1;
        g_duel.dirty |= DV_FORM | DV_SCORE;
        g_duel.clear = 4;
    }
    return 1;
}

/* 頭の題：決闘なら「SEAT A」と役 */
static int job_head(void)
{
    if (g_duel.on) {
        if (s_head_seat != g_duel.seat) {
            char s[7] = {'S', 'E', 'A', 'T', ' ', (char)('A' + (g_duel.seat & 3U)), 0};
            put_text(4, 4, s, C_TEXT, C_BG);
            put_text(52, 4, " ", C_TEXT, C_BG);
            s_head_seat = g_duel.seat;
            s_head_mode = 1;
            g_duel.dirty |= DV_ROLE;
            return 1;
        }
        if (g_duel.dirty & DV_ROLE) {
            unsigned r = g_duel.role < 7 ? g_duel.role : 0;
            put_text(60, 4, s_role_name[r], C_BRIGHT, C_BG);
            g_duel.dirty = (uint8_t)(g_duel.dirty & ~DV_ROLE);
            return 1;
        }
        return 0;
    }
    if (s_head_mode) {
        put_text(4, 4, "FC85 PERFORM", C_TEXT, C_BG);
        s_head_mode = 0;
        s_head_seat = 0xFF;
        return 1;
    }
    return 0;
}

static void score_text(uint16_t v, char *out)
{
    static const uint16_t pw[5] = {10000, 1000, 100, 10, 1};
    for (unsigned i = 0; i < 5; i++) {
        char c = '0';
        while (v >= pw[i]) {
            v = (uint16_t)(v - pw[i]);
            c++;
        }
        out[i] = c;
    }
    out[5] = 0;
}

static int job_duel(void)
{
    if (!s_area_mode || s_area_step)
        return 0;
    if (g_duel.dirty & DV_GRID) {
        g_duel.dirty = (uint8_t)(g_duel.dirty & ~DV_GRID);
        g_duel.clear |= 7;
    }
    uint8_t c = g_duel.clear;
    if (c & (1U << DROW_CALL)) {
        duel_row_bg(DUEL_CALL_Y);
        g_duel.clear = (uint8_t)(g_duel.clear & ~(1U << DROW_CALL));
        return 1;
    }
    if (c & (1U << DROW_ANS)) {
        duel_row_bg(DUEL_ANS_Y);
        g_duel.clear = (uint8_t)(g_duel.clear & ~(1U << DROW_ANS));
        return 1;
    }
    if (c & (1U << DROW_PROG)) {
        acrtc_color(C_BG);
        acrtc_fill(1, DUEL_PROG_Y, 254, DUEL_PROG_Y + 2, 0);
        g_duel.clear = (uint8_t)(g_duel.clear & ~(1U << DROW_PROG));
        return 1;
    }
    if (g_duel.dirty & DV_FORM) {
        put_text(4, DUEL_TEXT_Y, duel_form_name(g_duel.form), C_TEXT, C_BG);
        g_duel.dirty = (uint8_t)(g_duel.dirty & ~DV_FORM);
        return 1;
    }
    if (g_duel.dirty & DV_SCORE) {
        char s[6];
        score_text(g_duel.score, s);
        put_text(212, DUEL_TEXT_Y, s, C_TEXT, C_BG);
        g_duel.dirty = (uint8_t)(g_duel.dirty & ~DV_SCORE);
        return 1;
    }
    /* 格子の打を 4 つまで */
    int did = 0;
    for (unsigned n = 0; n < 4 && g_duel.q_tail != g_duel.q_head; n++) {
        const struct duel_cell *q = &g_duel.q[g_duel.q_tail & (DUEL_Q - 1U)];
        g_duel.q_tail = (uint8_t)(g_duel.q_tail + 1U);
        if (q->step >= g_duel.cells)
            continue;
        unsigned x0, sh = duel_shift(&x0);
        int x = (int)(x0 + ((unsigned)q->step << sh));
        int w = (1 << sh) - 2;
        if (q->row == DROW_PROG) {
            acrtc_color(q->col);
            acrtc_fill(x, DUEL_PROG_Y, x + w + 1, DUEL_PROG_Y + 2, 0);
        } else {
            int y = q->row == DROW_CALL ? DUEL_CALL_Y : DUEL_ANS_Y;
            unsigned pc = q->note;
            while (pc >= 12)
                pc -= 12;
            int h = 3 + (int)pc;
            acrtc_color(DCOL_CELL);
            acrtc_fill(x, y, x + w, y + DUEL_ROW_H - 1, 0);
            acrtc_color(q->col);
            acrtc_fill(x, y + DUEL_ROW_H - h, x + w, y + DUEL_ROW_H - 1, 0);
        }
        did = 1;
    }
    return did;
}

static int duel_pending(void)
{
    if (g_duel.on != s_area_mode || s_area_step)
        return 1;
    if (g_duel.on ? (s_head_seat != g_duel.seat || (g_duel.dirty & DV_ROLE)) : s_head_mode)
        return 1;
    return s_area_mode && (g_duel.dirty || g_duel.clear || g_duel.q_head != g_duel.q_tail);
}

int screen_pending(void)
{
    if (roll_active())
        return 1;
    if (s_jobs >= 3)
        return 0;
    return g_view.dirty_prog || g_view.dirty_notes || g_view.dirty_wave || s_wave_job != 0xFF ||
           g_rec_on != s_rec_drawn || g_rec_on || s_meter_drawn || g_view.grain_on || s_grain_drawn != 0xFF ||
           duel_pending();
}

int screen_work(int video_ok)
{
    if (roll_active())
        return video_ok && roll_work();
    if (!video_ok || s_jobs >= 3)
        return 0;
    int did = job_prog() || job_notes() || job_header() || job_area() || job_head() || job_duel() || job_grain() ||
              job_wave(video_ok);
    if (did)
        s_jobs++;
    return did;
}
