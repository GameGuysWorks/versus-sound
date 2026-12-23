/* PERFORM：上演の音源のカートリッジ。MIDI で弾く、部が分かれたシンセとドラムマシン（README.md）。
 * build.py が gen_data.py で表と波形（build/data.c）を作り、GCC で組む（sdk/docs/c.md）。
 *
 * 主のループは割込みを待たずに回る。VIDEO_LINE（今のラスタ）の差で時間を数え、MIDI を読み、8 本ごとに
 * synth_fast（グライド・音程の包絡・粒）、64 本ごとに synth_tick（包絡・音量・ビブラート・ダック）を呼ぶ。
 * 残りの時間で波形の写しと画面を少しずつ進め、することがなければ perf_idle（irq.S）で待つ。
 * 映像が止まって（ベンド）ラスタが進まないときは、perf_idle の回る数で時間を代わりに数える（音は続く。
 * 画面は描かない）。
 *
 * 部品：synth.c（音）、screen.c（画面）、irq.S（待ち・HBlank の割込み・走査の待ち）。番地とビットの名前は
 * fc85.h、BIOS は bios.h、ROM が守ることは sdk/docs/guarantees.md。値はすべて [P]。
 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "midi.h"
#include "perform.h"
#include "video.h"

FC85_CART("PERFORM         ");

/* irq.S の番地が fc85.h・bios.h と同じか */
_Static_assert(HW_PALETTE == PALETTE, "PALETTE");
_Static_assert(HW_VIDEO_IRQ == VIDEO_IRQ, "VIDEO_IRQ");
_Static_assert(HW_VIDEO_LINE == VIDEO_LINE, "VIDEO_LINE");
_Static_assert(HW_VIDEO_CMP == VIDEO_LINE_CMP, "VIDEO_LINE_CMP");
_Static_assert(HW_DOC_ADC == DOC_ADC, "DOC_ADC");
_Static_assert(HW_DOC_CTL15 == DOC_CONTROL + 2UL * 15, "DOC_CONTROL");
_Static_assert(HW_MIDI_STATUS == MIDI_STATUS && HW_MIDI_DATA == MIDI_DATA, "MIDI_STATUS/DATA");
_Static_assert(HW_MIDI_LOST == 0x100656UL, "bios_midi_lost");
_Static_assert(HW_DISP_FIRST == VIDEO_TOP_RASTER && HW_DISP_LAST == VIDEO_TOP_RASTER + 191, "表示のラスタ");
_Static_assert(HW_RASTERS == VIDEO_RASTERS, "VIDEO_RASTERS");

enum {
    RASTERS = 262,            /* 1 フレームのラスタ（VIDEO_RASTERS） */
    SENSE_TICKS = 80,         /* アクティブセンシングが途切れたとみなす刻み（約 330 ms） */
    MIDI_PER_LOOP = 16,       /* 1 回りに組み立てるメッセージの上限 */
    MIDI_BEFORE_TICK = 2,     /* 刻みが来ていても先に組み立てるメッセージの数 */
    CATCH_UP = 8,             /* 遅れた刻みを取り戻す上限（約 33 ms）。これより遅れたら捨てる */
};

/* Main RAM（試験がラベルで読む） */
uint32_t v_ticks;             /* synth_tick の数 */
uint32_t v_fast;              /* synth_fast の数 */
uint32_t v_fallback;          /* 映像が止まって、代わりに数えた刻み */
uint32_t v_loops;             /* 主のループの回った数 */
uint32_t v_lines;             /* 起動からのラスタの数 */
uint16_t v_late;              /* 刻みが 1 つ以上遅れた（続けて取り戻した）数 */
uint16_t v_drop;              /* 遅れすぎて捨てた刻みの数 */
uint16_t v_sense;             /* アクティブセンシングで止めた数 */

/* MIDI の組立て。SDK の midi_read と同じ規則（ランニングステータス、リアルタイムは途中に入ってよい、
 * システムコモンと SysEx はステータスを消す）を、受けのリング（midiio.c の g_mio_buf。tail はここが書く）から
 * 直に読んで行う。1 byte あたりの呼出しを省くため（大量の MIDI の重さが約半分になる） */
static uint8_t s_st, s_d1, s_got, s_sysex;

/* 組み立てたメッセージが 1 つできたら 1。リアルタイムは 0xFE（アクティブセンシング）と 0xFF（リセット）だけ
 * 返し、クロック・スタート・コンティニュー・ストップは、ここで決闘の拍に渡して読み進める（1 回りに組み立てる
 * メッセージの数に入れない。大量の MIDI のときに刻みを先にする決まりで、読む速さが落ちないように）。システム
 * コモンは 0xF2（曲の位置）だけ組み立てる */
static int midi_next(midi_msg_t *m)
{
    unsigned t = g_mio_tail;
    unsigned h = g_mio_head;
    while (t != h) {
        uint8_t b = g_mio_buf[t];
        t = (t + 1U) & 255U;
        if (b >= 0xF8U) {
            if (b >= 0xFEU) {
                g_mio_tail = (uint16_t)t;
                m->status = b;
                m->d1 = m->d2 = 0;
                m->len = 0;
                return 1;
            }
            duel_realtime(b);
            continue;
        }
        if (b & 0x80U) {
            s_got = 0;
            s_sysex = b == 0xF0U;
            s_st = (b < 0xF0U || b == 0xF2U) ? b : 0;   /* ほかのシステムコモンのデータは読み捨てる */
            continue;
        }
        if (s_sysex || s_st == 0)
            continue;
        uint8_t ty = s_st & 0xF0U;
        if (s_got == 0 && ty != MIDI_PROGRAM && ty != MIDI_CHAN_AT) {
            s_d1 = b;
            s_got = 1;
            continue;
        }
        m->status = s_st;
        if (s_got) {
            m->d1 = s_d1;
            m->d2 = b;
            m->len = 2;
        } else {
            m->d1 = b;
            m->d2 = 0;
            m->len = 1;
        }
        s_got = 0;
        if (s_st >= 0xF0U)
            s_st = 0;                        /* システムコモンはランニングステータスにしない */
        g_mio_tail = (uint16_t)t;
        return 1;
    }
    g_mio_tail = (uint16_t)t;
    return 0;
}

int main(void)
{
    prog_boot();
    mio_init();                          /* MIDI の割込みを引き取る（受けのリング、スルーと送り。midiio.c）。先にして、起動の間に来た
                                          * 便り（決闘の始まりの合図など）も、終わってから読む */
    duel_init();
    screen_init();
    synth_init();
    screen_start();
    unsigned line = REG_VIDEO_LINE;
    unsigned acc_fast = 0, acc_tick = 0;
    uint32_t frame = bios_frame;
    unsigned video_ok = 1;
    uint8_t sensing = 0;
    uint16_t quiet = 0;
    uint16_t last_head = g_mio_head;
    for (;;) {
        v_loops++;
        /* MIDI */
        midi_msg_t m;
        for (unsigned n = 0; n < MIDI_PER_LOOP && midi_next(&m); n++) {
            if (m.status == 0xFE)
                sensing = 1;
            else if (duel_pass(&m))          /* 決闘の拍と線（duel.c）。決闘でなければ全部を音に渡す */
                synth_midi(&m);
            /* 刻みが来たら、残りは刻みの後に（音を鳴らし始める仕事は 1 つ約 0.3〜0.5 ms） */
            if (n + 1 >= MIDI_BEFORE_TICK) {
                unsigned l = REG_VIDEO_LINE;
                unsigned d = l >= line ? l - line : l + RASTERS - line;
                if (acc_tick + d >= TICK_LINES)
                    break;
            }
        }
        /* 時間（ラスタの差） */
        unsigned now = REG_VIDEO_LINE;
        if (now != line) {
            unsigned d = now >= line ? now - line : now + RASTERS - line;
            if (d > RASTERS)
                d = 8;
            line = now;
            v_lines += d;
            acc_fast += d;
            acc_tick += d;
            if (!video_ok)
                roll_lost();
            video_ok = 1;
        }
        /* 1 フレームに 1 回：色（軽い。刻みが遅れていても回し、重い時も画面の光は動かす） */
        uint32_t f = bios_frame;
        if (f != frame) {
            frame = f;
            screen_frame();
        }
        int fast = synth_fast_needed();
        if (!fast) {
            acc_fast = 0;
        } else if (acc_fast >= FAST_LINES) {
            acc_fast -= FAST_LINES;
            if (acc_fast >= 4 * FAST_LINES)
                acc_fast = 0;
            synth_fast();
            v_fast++;
        }
        if (acc_tick >= TICK_LINES) {
            acc_tick -= TICK_LINES;
            if (acc_tick >= TICK_LINES) {
                /* 遅れた：次の回りで続けて取り戻す（包絡の時間を保つ）。遅れすぎたら捨てる */
                v_late++;
                if (acc_tick >= CATCH_UP * TICK_LINES) {
                    v_drop = (uint16_t)(v_drop + acc_tick / TICK_LINES);
                    acc_tick = 0;
                }
            }
            synth_tick();
            v_ticks++;
            /* アクティブセンシング：一度来たあとで約 330 ms 何も来なければ、全部の音を離す */
            uint16_t head = g_mio_head;
            if (head != last_head) {
                last_head = head;
                quiet = 0;
            } else if (sensing && ++quiet > SENSE_TICKS) {
                synth_all_off(0);
                sensing = 0;
                v_sense++;
            }
            continue;
        }

        /* 背景の仕事：波形の写し、画面 */
        if (synth_bg_pending() && synth_background())
            continue;
        if (video_ok && screen_pending() && screen_work((int)video_ok))
            continue;
        /* 待つ（次の刻みまで、または MIDI が来るまで） */
        unsigned need = fast ? FAST_LINES - acc_fast : TICK_LINES - acc_tick;
        if (perf_idle(line, need)) {
            /* ラスタが進まない（映像のクロックが止まった）：回った数で時間を代わりに数える */
            video_ok = 0;
            if (g_rec_on) {
                g_rec_on = 0;                /* HBlank が来ない：録ったところまでで終える */
                g_rec_done = 1;
            }
            acc_fast += FAST_LINES;
            acc_tick += FAST_LINES;
            v_fallback++;
        }
    }
}
