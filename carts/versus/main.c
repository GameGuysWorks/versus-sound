/* main.c：VERSUS（仮の題）。fc85 を何台か MIDI の鎖でつなぎ、フレーズを投げ合って対戦する（README.md）。
 *
 * 1 台が 1 人の役者（席）。拍は MIDI のクロック（なければ内の時計）で数え、2 小節で 1 回の掛け合い：
 * 呼ぶ小節（呼ぶ席が曲の表の型を打ち、ノートを送る）と返す小節（返す席が聞いた型を返す。出来は CPU が決める）。
 * 呼ぶ席と返す席は掛け合いごとに回る（README.md §02）。
 *
 * 主のループは止まらない：時間（VIDEO_LINE）を数え、受けた MIDI を読み、約 4 ms ごとに音の包絡を進め、
 * フレームが変わったら画面の変わった所を描く列を少しずつ作る（gfx.c）。
 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "midi.h"
#include "vs.h"
#include "band.h"
#include "../prog.h"

FC85_CART("VERSUS          "); /* 題（16 字。仮の題） */

/* ---------------------------------------------------------------- 状態（試験がラベルで読む） */
uint8_t v_seat = 0;             /* 自分の席 0〜3 */
uint8_t v_units = 2;            /* 台数 1〜4 */
uint8_t v_section;              /* 展開 0〜3（型の難しさ） */
uint8_t v_bpm = 120;            /* 内の時計の速さ */
uint8_t v_play;                 /* 進めている */
uint8_t v_ext;                  /* 外のクロックに従っている */
uint8_t v_backing = 1;          /* 番でない小節に薄い伴奏を鳴らす */
uint8_t v_skill[4] = {110, 100, 112, 96};
int16_t v_bar;                  /* 小節（内の時計で始めたときは −1 から） */
uint8_t v_clk;                  /* 小節の中のクロック 0〜95 */
uint32_t v_ticks;               /* 数えたクロックの数 */
uint8_t v_role;                 /* R_* */
uint8_t v_caller, v_resp, v_pat;
uint16_t v_score, v_good, v_late, v_miss, v_extra;
uint16_t v_chain;               /* 続けて合った数（遅れは数えずに続け、外すと 0） */
uint8_t v_bar_good, v_bar_exp;  /* 今の返しの小節で合った数・打つ数 */
uint16_t v_rx_notes;            /* 受けたほかの席のノート */
uint8_t v_heard_n;              /* 聞き取った打の数（今の掛け合い） */
uint8_t v_heard[SLOTS];
uint8_t v_exp[SLOTS];           /* 返す型 */
uint8_t v_out[SLOTS];           /* CPU が決めた出来 O_* */
uint8_t v_judge[SLOTS];         /* 返した判定 J_* */
uint32_t v_lines;               /* 起動からのラスタの数 */
uint32_t v_frames;

/* 型（1 小節 8 枠。0 は休み、1〜4 は種類）。展開 v_section ごとに 4 つ */
static const uint8_t s_pats[16][SLOTS] = {
    {1, 0, 0, 0, 2, 0, 0, 0}, {1, 0, 2, 0, 1, 0, 2, 0}, {1, 0, 0, 3, 2, 0, 0, 0}, {2, 0, 2, 0, 1, 0, 0, 0},
    {1, 0, 3, 1, 2, 0, 3, 0}, {1, 1, 0, 2, 0, 0, 2, 0}, {3, 3, 2, 0, 3, 3, 2, 0}, {1, 0, 2, 4, 0, 2, 4, 0},
    {1, 3, 2, 3, 1, 1, 2, 4}, {4, 0, 4, 2, 0, 4, 2, 1}, {1, 2, 1, 2, 3, 3, 4, 0}, {2, 0, 1, 1, 2, 3, 4, 4},
    {1, 3, 1, 3, 2, 4, 2, 4}, {4, 4, 1, 0, 4, 4, 2, 2}, {1, 2, 3, 4, 4, 3, 2, 1}, {3, 1, 3, 2, 3, 1, 4, 4},
};

/* ---------------------------------------------------------------- 小さな道具 */
static uint16_t s_rnd = 0xACE1;
uint16_t rnd16(void)
{
    uint16_t x = s_rnd;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    s_rnd = x;
    return x;
}

static unsigned mod_u(unsigned a, unsigned n)
{
    uint32_t r = a;
    __asm__("divu.w %1,%0\n\tswap %0" : "+d"(r) : "dmi"((uint16_t)n) : "cc");
    return (uint16_t)r;
}

static unsigned slot_of(unsigned clk)
{
    return (clk * 683U) >> 13;      /* clk ÷ 12（clk < 96） */
}

/* ---------------------------------------------------------------- 時間（ラスタを数える） */
#define LINES_2S 31400U             /* 約 2 秒 */
static uint32_t s_last_frame;
static uint32_t s_int_acc;          /* 内の時計：ラスタ×64 */
static uint16_t s_int_step;         /* 1 クロックのラスタ×64 */
static uint32_t s_rt_line;          /* 最後にリアルタイムの byte を受けたラスタ */
static uint32_t s_clk_line;         /* 最後のクロックのラスタ */
static uint16_t s_lpc = 327;        /* 外のクロックの間（ラスタ） */
static uint8_t s_armed;             /* 次のクロックで位置を s_arm_pos にする */
static uint16_t s_arm_pos;
static uint8_t s_placed;            /* 曲の位置（$FA か $F2）を一度でも聞いた */
static uint8_t s_host_stop;         /* ホストが止めた（内の時計に替えない） */

static void set_tempo(unsigned bpm)
{
    v_bpm = (uint8_t)bpm;
    s_int_step = divu16(2511840UL, (uint16_t)bpm);  /* 15,699 Hz × 60 ÷ 24 × 64 ÷ BPM */
}

static void clock_tick(void);

/* 起動からのラスタの数：VBlank の数（bios_frame）×262＋VBlank からのラスタ。主のループが 1 フレームより長く
 * 止まっても数えこぼさない。s_vbl_line は bios_frame が増えるラスタ（起動のときに測り、少し前にずらす） */
static uint16_t s_vbl_line;

static uint32_t abs_line(void)
{
    uint32_t f;
    unsigned l;
    do {
        f = bios_frame;
        l = REG_VIDEO_LINE & 0x1FFU;
    } while (f != bios_frame);
    int d = (int)l - (int)s_vbl_line;
    if (d < 0)
        d += 262;
    uint32_t fr = f - s_last_frame;
    return (fr << 8) + (fr << 2) + (fr << 1) + (unsigned)d;     /* fr × 262 */
}

/* 起動の仕事の間の曲の番（小さく呼べるように） */
COLD void music_step(void)
{
    music_poll();
}

COLD static void time_init(void)
{
    while ((REG_VIDEO_LINE & 0x1FFU) < 230U)
        music_step();
    uint32_t f = bios_frame;
    while (bios_frame == f) {
    }
    unsigned l = REG_VIDEO_LINE & 0x1FFU;
    s_vbl_line = (uint16_t)(l >= 3 ? l - 3U : l + 259U);
    s_last_frame = bios_frame;      /* 数え始め */
    v_lines = abs_line();
}

static void time_poll(void)
{
    uint32_t now = abs_line();
    if ((int32_t)(now - v_lines) <= 0)
        return;                     /* VBlank の割込みの直前の数ラスタは戻って見えるので待つ */
    uint32_t dl = now - v_lines;
    v_lines = now;
    int d = dl > 4000U ? 4000 : (int)dl;
    if (!v_play)
        return;
    if (v_ext) {
        if (!s_host_stop && v_lines - s_rt_line > LINES_2S) {
            v_ext = 0;              /* 外のクロックが途絶えた：内の時計で続ける */
            s_int_acc = 0;
        }
        return;
    }
    s_int_acc += (uint32_t)d * 64U;
    unsigned guard = 4;
    while (s_int_acc >= s_int_step && guard--) {
        s_int_acc -= s_int_step;
        clock_tick();
    }
    if (s_int_acc >= s_int_step)
        s_int_acc = 0;
}

/* 小節の中の位置（クロック×256＋クロックの中の割合）：画面の再生の線（グラフィックカーソル）を動かす */
uint16_t game_phase(void)
{
    unsigned frac;                  /* クロックの中の割合（0〜255） */
    if (!v_play) {
        frac = 0;
    } else if (v_ext) {
        uint32_t since = v_lines - s_clk_line;
        frac = since >= s_lpc ? 255U : divu16(since << 8, s_lpc);
    } else {
        frac = (unsigned)divu16((s_int_acc >> 2) << 8, (uint16_t)(s_int_step >> 2));
        if (frac > 255)
            frac = 255;
    }
    return (uint16_t)(((unsigned)v_clk << 8) + frac);
}

/* 外のクロックの速さ：15,699 Hz × 60 ÷ 24 ÷ クロックの間（ラスタ） */
unsigned game_ext_bpm(void)
{
    if (!v_ext)
        return v_bpm;
    return s_lpc ? divu16(39248UL, s_lpc) : 0U;
}

/* ---------------------------------------------------------------- 役と型 */
static uint8_t s_off_note, s_off_t;     /* ノートオフを送るまでのクロック */
static uint8_t s_was_answer;

static const uint8_t *pat_of(int bar)
{
    unsigned k = (unsigned)(bar >> 1);
    return s_pats[(v_section & 3U) * 4U + (k & 3U)];
}

unsigned game_call_at(int bar, unsigned slot)
{
    return bar < 0 ? 0U : pat_of(bar)[slot & 7U];
}

/* 小節 bar の呼ぶ席・返す席 */
static void seats_of(int bar, uint8_t *caller, uint8_t *resp)
{
    unsigned n = v_units;
    unsigned k = (unsigned)(bar >> 1);
    *caller = (uint8_t)mod_u(k, n);
    *resp = (uint8_t)mod_u(k + 1U, n);
}

/* 自分の便りを送り、画面の便りの窓に書く */
static void tx(uint8_t status, uint8_t d1, uint8_t d2)
{
    mio_send(status, d1, d2, 2);
    scr_midi(1, status, d1, d2, 2);
}

static void send_note(unsigned type, unsigned vel)
{
    if (s_off_t)
        tx((uint8_t)(0x80U | (SEAT_CH0 + v_seat)), s_off_note, 0);
    uint8_t note = (uint8_t)(NOTE_BASE + type - 1U);
    tx((uint8_t)(0x90U | (SEAT_CH0 + v_seat)), note, (uint8_t)vel);
    s_off_note = note;
    s_off_t = 6;
}

/* 打つ。grid は画面の格子（0 呼び、1 返し、2 どちらでもない） */
static void do_hit(unsigned type, unsigned vel, unsigned sour, unsigned send, unsigned grid)
{
    snd_hit(type, vel, sour);
    if (send)
        send_note(type, vel);
    scr_hit(type, snd_vol(v_seat, vel), sour, grid);
}

/* CPU が返しの出来を決める（席のうまさと展開で外しやすさが変わる） */
static void decide_answer(void)
{
    const uint8_t *src = v_heard_n ? v_heard : pat_of(v_bar - 1);
    unsigned bad = (127U - (v_skill[v_seat] & 127U)) * 2U + v_section * 8U;
    v_bar_exp = 0;
    for (unsigned s = 0; s < SLOTS; s++) {
        uint8_t e = src[s];
        v_exp[s] = e;
        v_judge[s] = J_NONE;
        unsigned r = rnd16() & 255U;
        if (e) {
            v_bar_exp++;
            if (r < bad) {
                unsigned q = rnd16() & 3U;
                v_out[s] = q < 2 ? O_LATE : q == 2 ? O_WRONG : O_DROP;
            } else {
                v_out[s] = O_GOOD;
            }
        } else {
            v_out[s] = r < bad / 4U ? O_EXTRA : O_NONE;
        }
    }
    v_bar_good = 0;
}

static void bar_start(void)
{
    if (s_was_answer && v_bar_exp) {   /* 前の返しの出来を送る */
        unsigned v = divu16((uint32_t)v_bar_good * 127U, v_bar_exp);
        tx((uint8_t)(0xB0U | (SEAT_CH0 + v_seat)), CC_BARSCORE, (uint8_t)v);
    }
    s_was_answer = 0;
    if (v_bar < 0) {
        v_role = R_GROOVE;
        scr_bar();
        return;
    }
    seats_of(v_bar, &v_caller, &v_resp);
    v_pat = (uint8_t)((v_section & 3U) * 4U + (((unsigned)v_bar >> 1) & 3U));
    if ((v_bar & 1) == 0) {
        v_heard_n = 0;
        for (unsigned s = 0; s < SLOTS; s++)
            v_heard[s] = 0;
        if (v_seat == v_caller)
            v_role = R_CALL;
        else if (v_seat == v_resp)
            v_role = R_LISTEN;
        else
            v_role = R_WATCH;
    } else {
        if (v_seat == v_resp) {
            v_role = R_ANSWER;
            decide_answer();
            s_was_answer = 1;
        } else {
            v_role = R_WATCH;
        }
    }
    scr_bar();
}

static void judge(unsigned slot, unsigned j)
{
    v_judge[slot] = (uint8_t)j;
    switch (j) {
    case J_GOOD:
        v_good++;
        v_score = (uint16_t)(v_score + 100U);
        v_bar_good++;
        v_chain++;
        break;
    case J_LATE:
        v_late++;
        v_score = (uint16_t)(v_score + 40U);
        break;
    case J_MISS:
        v_miss++;
        v_chain = 0;
        break;
    default:
        v_extra++;
        v_chain = 0;
        break;
    }
    scr_judge(slot, j);
    tx((uint8_t)(0xB0U | (SEAT_CH0 + v_seat)), CC_JUDGE, (uint8_t)(slot * 8U + j));
}

/* 番でない小節の薄い伴奏（席の楽器で） */
static void backing(unsigned slot)
{
    if (!v_backing)
        return;
    if (v_seat == 0) {
        if (slot == 0 || slot == 4)
            do_hit(1, 44, 0, 0, 2);
        else if (slot & 1U)
            do_hit(3, 56, 0, 0, 2);
    } else if (v_seat == 1) {
        if (slot == 0)
            do_hit(1, 44, 0, 0, 2);
        else if (slot == 3 || slot == 6)
            do_hit(3, 36, 0, 0, 2);
    }
}

static void clk_event(void)
{
    unsigned c = v_clk;
    unsigned slot = slot_of(c);
    unsigned sub = c - slot * 12U;
    if (s_off_t && --s_off_t == 0)
        tx((uint8_t)(0x80U | (SEAT_CH0 + v_seat)), s_off_note, 0);
    if (sub == 0 && (slot & 1U) == 0)
        scr_beat(slot == 0);
    if (c == 21 || c == 45 || c == 69 || c == 93)
        view_cue();                     /* 拍の 3 クロック前：頼まれた画の型を描き始め、拍の頭で替える */
    switch (v_role) {
    case R_CALL: {
        const uint8_t *p = s_pats[v_pat];
        if (sub == 0 && p[slot]) {
            do_hit(p[slot], slot == 0 ? 120U : 100U, 0, 1, 0);
            scr_call(slot, p[slot], SRC_TX);
        }
        break;
    }
    case R_ANSWER: {
        unsigned o = v_out[slot], e = v_exp[slot];
        if (sub == 0) {
            if (o == O_GOOD) {
                do_hit(e, slot == 0 ? 120U : 100U, 0, 1, 1);
                scr_answer(slot, e, K_GOOD);
            } else if (o == O_WRONG) {
                unsigned t = (e & 3U) + 1U;
                do_hit(t, 90, 1, 1, 1);
                scr_answer(slot, t, K_ERR);
            } else if (o == O_EXTRA) {
                unsigned t = (rnd16() & 3U) + 1U;
                do_hit(t, 70, 1, 1, 1);
                scr_answer(slot, t, K_ERR);
            }
        } else if (sub == LATE_CLK && o == O_LATE) {
            do_hit(e, 100, 0, 1, 1);
            scr_answer(slot, e, K_LATE);
        } else if (sub == JUDGE_CLK) {
            if (o == O_GOOD)
                judge(slot, J_GOOD);
            else if (o == O_LATE)
                judge(slot, J_LATE);
            else if (o == O_WRONG || o == O_DROP)
                judge(slot, J_MISS);
            else if (o == O_EXTRA)
                judge(slot, J_EXTRA);
        }
        break;
    }
    default:
        if (sub == 0)
            backing(slot);
        break;
    }
}

static void clock_tick(void)
{
    s_clk_line = v_lines;
    v_ticks++;
    if (s_armed) {
        s_armed = 0;
        s_placed = 1;
        unsigned pos = s_arm_pos;
        int bar = 0;
        while (pos >= CLK_BAR) {
            pos -= CLK_BAR;
            bar++;
        }
        v_bar = (int16_t)bar;
        v_clk = (uint8_t)pos;
        if (v_clk == 0)
            bar_start();
        else
            scr_dirty();
        clk_event();
        return;
    }
    if (++v_clk >= CLK_BAR) {
        v_clk = 0;
        /* 外のクロックで動いていて、まだ曲の位置を聞いていない（輪の途中から入った本体）：数え違えた小節で呼んだり
           返したりしないよう、$FA か $F2 が来るまで前置きの小節（CUE）を繰り返す */
        if (!(v_ext && !s_placed && v_bar == -1))
            v_bar++;
        bar_start();
    }
    clk_event();
}

/* ---------------------------------------------------------------- MIDI を受ける */
static midi_parser_t s_parser;

static void on_note(unsigned ch, unsigned note, unsigned vel)
{
    if (ch > 3 || ch == v_seat || vel == 0)
        return;
    unsigned type = note - (NOTE_BASE - 1U);
    if (type < 1 || type > 4)
        return;
    v_rx_notes++;
    scr_rx_note(ch, type, snd_vol(ch, vel));
    if (v_bar < 0)
        return;
    if ((v_bar & 1) == 0 && ch == v_caller) {
        unsigned slot = slot_of(v_clk + 6U > 95U ? 95U : v_clk + 6U);
        if (v_role == R_LISTEN && !v_heard[slot]) {
            v_heard[slot] = (uint8_t)type;
            v_heard_n++;
        }
        scr_call(slot, type, SRC_RX);
    }
}

COLD static void on_control(unsigned cc, unsigned v)
{
    switch (cc) {
    case CC_ENUM:
    case CC_SEAT:
        v_seat = (uint8_t)(v & 3U);
        break;
    case CC_UNITS:
        v_units = (uint8_t)(v < 1 ? 1 : v > 4 ? 4 : v);
        break;
    case CC_SECTION:
        v_section = (uint8_t)(v & 3U);
        break;
    case CC_TEMPO:
        set_tempo(60U + v);
        break;
    case CC_RUN:
        if (v >= 64) {
            if (!v_play || v_ext) {
                v_play = 1;
                v_ext = 0;
                s_host_stop = 0;
                s_int_acc = 0;
            }
        } else {
            v_play = 0;
            s_host_stop = 1;
            snd_all_off();
        }
        break;
    case CC_BACKING:
        v_backing = (uint8_t)(v >= 64);
        break;
    case CC_VIEW:
        view_request(v);
        return;
    case CC_PROG:
        prog_control(v);            /* 64 以上なら戻らない */
        return;
    case CC_ALL_OFF:
    case 123:
        snd_all_off();
        break;
    default:
        if (cc >= CC_PARTS0 && cc < CC_PARTS0 + 4U) {
            band_set_mask(cc - CC_PARTS0, v);
            snd_parts();
        } else if (cc >= CC_SKILL0 && cc < CC_SKILL0 + 4U)
            v_skill[cc - CC_SKILL0] = (uint8_t)v;
        else if (cc >= CC_VOL0 && cc < CC_VOL0 + 4U)
            v_vol[cc - CC_VOL0] = (uint8_t)(v & 127U);
        else if (cc >= CC_VIEW0 && cc < CC_VIEW0 + 4U && cc - CC_VIEW0 == v_seat)
            view_request(v);
        return;
    }
    scr_dirty();
}

static void on_cc(unsigned ch, unsigned cc, unsigned v)
{
    if (ch == 15) {
        on_control(cc, v);
        return;
    }
    if (ch > 3 || ch == v_seat || v_bar < 0)
        return;
    if (cc == CC_JUDGE && ch == v_resp && (v_bar & 1) == 1) {
        unsigned slot = (v >> 3) & 7U, j = v & 7U;
        if (j >= J_GOOD && j <= J_EXTRA)
            scr_judge(slot, j | 0x80U);     /* 聞いた判定（返しの格子にも打を置く） */
    }
}

/* 遊びの便り（クロック、席のチャンネル、操作）の列。曲の番（music_poll）が受けて積み、主のループ（midi_poll）が順に読む */
#define GQ 32U
static midi_msg_t s_gq[GQ];
static uint8_t s_gq_head, s_gq_tail;

/* 曲の番：MIDI を受けて、曲の便りはその場で鳴らし、曲の刻みを進める。画を描く長い仕事の区切りでも呼ぶので、打が描画を
 * 待たない（主のループの 1 回は、場面によって 10 ms を越える）。遊びの様子には触らない */
uint16_t v_mus_line;
void music_run(unsigned rl)
{
    static uint16_t acc;
    int d = (int)rl - (int)v_mus_line;  /* VBlank ごとに必ず呼ぶので、1 フレームより空かない */
    if (d < 0)
        d += 262;
    if (d < 10)
        return;
    v_mus_line = (uint16_t)rl;
    while ((uint8_t)(s_gq_head - s_gq_tail) < GQ) {
        int b = mio_rx();
        if (b < 0)
            break;
        midi_msg_t *m = &s_gq[s_gq_head & (GQ - 1U)];
        if (!midi_parse(&s_parser, (uint8_t)b, m))
            continue;
        if (m->status < 0xF0U) {
            int bm = band_midi(m);      /* 鳴らしたノートだけ便りの窓に出す */
            if (bm) {
                if (bm > 1)
                    scr_midi(0, m->status, m->d1, m->d2, 2);
                continue;
            }
        }
        s_gq_head++;
    }
    band_poll((unsigned)d);
    acc = (uint16_t)(acc + d);
    if (acc >= 64U) {                   /* 約 4 ms */
        acc = acc >= 256U ? 0U : (uint16_t)(acc - 64U);
        snd_tick();
    }
}

static void midi_poll(void)
{
    while (s_gq_tail != s_gq_head) {
        midi_msg_t m = s_gq[s_gq_tail & (GQ - 1U)];
        s_gq_tail++;
        uint8_t st = m.status;
        if (st >= 0xF8U) {
            s_rt_line = v_lines;
            switch (st) {
            case 0xF8: {
                uint32_t dl = v_lines - s_clk_line;
                if (dl < 2000)
                    s_lpc = (uint16_t)((s_lpc * 3U + (uint16_t)dl + 2U) >> 2);
                if (!v_ext) {
                    v_ext = 1;
                    s_int_acc = 0;
                }
                if (v_play)
                    clock_tick();
                break;
            }
            case 0xFA:
                v_play = 1;
                v_ext = 1;
                s_host_stop = 0;
                s_armed = 1;
                s_arm_pos = 0;
                scr_midi(0, st, 0, 0, 0);
                break;
            case 0xFB:
                v_play = 1;
                v_ext = 1;
                s_host_stop = 0;
                scr_midi(0, st, 0, 0, 0);
                break;
            case 0xFC:
                v_play = 0;
                v_ext = 1;
                s_host_stop = 1;
                snd_all_off();
                scr_midi(0, st, 0, 0, 0);
                break;
            default:
                break;
            }
            continue;
        }
        if (st == 0xF2U) {
            s_armed = 1;
            s_arm_pos = (uint16_t)(((unsigned)m.d1 | ((unsigned)m.d2 << 7)) * 6U);
            scr_midi(0, st, m.d1, m.d2, 2);
            continue;
        }
        if (st < 0xF0U)
            scr_midi(0, st, m.d1, m.d2, ((st & 0xE0U) == 0xC0U) ? 1U : 2U);
        unsigned ch = st & 15U;
        if (ch != 15U)
            ch = (ch - SEAT_CH0) & 0xFFU;       /* 席の番号（0〜3） */
        switch (st & 0xF0U) {
        case 0x90:
            on_note(ch, m.d1, m.d2);
            break;
        case 0xB0:
            on_cc(ch, m.d1, m.d2);
            break;
        default:
            break;
        }
    }
}

/* ---------------------------------------------------------------- パッド */
COLD static void pad_poll(void)
{
    uint16_t pressed;
    (void)bios_read_pad(&pressed);
    if (!pressed)
        return;
    if (pressed & PAD_RIGHT)
        on_control(CC_SEAT, (v_seat + 1U) & 3U);
    if (pressed & PAD_LEFT)
        on_control(CC_SEAT, (v_seat + 3U) & 3U);
    if (pressed & PAD_UP)
        on_control(CC_UNITS, v_units < 4 ? v_units + 1U : 4U);
    if (pressed & PAD_DOWN)
        on_control(CC_UNITS, v_units > 1 ? v_units - 1U : 1U);
    if (pressed & PAD_A)
        on_control(CC_SECTION, (v_section + 1U) & 3U);
    if (pressed & PAD_B)
        view_request(v_view_want + 1U < VIEW_COUNT ? v_view_want + 1U : 0U);
    if (pressed & PAD_START)
        on_control(CC_RUN, v_play ? 0U : 127U);
}

/* ---------------------------------------------------------------- 入口 */
int main(void)
{
    prog_boot();                        /* 決闘から戻ってきたのなら、席と鳴ったままの声を受け取る */
    midi_parser_init(&s_parser);
    mio_init();                         /* 受けをいちばん先に（起動の間に来た便りも、後で読む） */
    snd_init();                         /* 音を画より先に。画の色の表を作る間（約 0.4 秒）も曲の番を回す */
    v_bar = -2;                     /* 最初のクロックで −1 小節（1 小節の前置き）が始まる */
    v_clk = CLK_BAR - 1U;
    gfx_init();
    raster_init();
    view_init();                        /* 画の型の色の表（lerp の表は raster_init が作る） */
    fx_init();                          /* 線の型の DSP（読み込みと突合せ） */
    set_tempo(v_bpm);
    v_play = 1;
    time_init();
    uint32_t frame = bios_frame;
    for (;;) {
        time_poll();
        music_poll();
        midi_poll();
        uint32_t f = bios_frame;
        if (f != frame) {
            frame = f;
            v_frames++;
            pad_poll();
            snd_frame();
            music_poll();
            gfx_vblank();
            music_poll();
            raster_frame();
        }
        gfx_poll();
        if (gfx_building())
            gfx_build_step();
    }
}
