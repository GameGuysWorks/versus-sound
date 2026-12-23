/* prog.h：1 本のカートリッジに 2 つのプログラムを入れて、中で行き来する約束（DR-036）。
 *
 * 対戦のカートリッジ（carts/versus）の窓の上の端に、決闘のプログラム（carts/perform を別の番地で組んだもの）が入る
 * （carts/versus/build.py）。16 チャンネル目の CC_PROG で行き来する。2 つは同時に動かず、Main RAM も音も画面も
 * それぞれが全部使う。
 *
 * 行き方：行き先と席を RAM の 1 か所（PROG_BOX）に書き、リセットの入口（ベクタ 1）へ飛ぶ。BIOS が映像・音・MIDI・
 * 割込みを起動の直後の形に戻し（アプリの RAM には触らない）、カートリッジの入口（carts/versus/start.S）へ来る。行き先が決闘ならそこから決闘の入口へ。どちらも main の頭で
 * PROG_BOX を見て席と台数を受け取る。電源もカートリッジも触らないので、FPGA や実機でも同じ道を通れる（確かめたのは
 * エミュレータだけ）。
 *
 * 音は止めない（DR-042）：移る間（約 0.5〜0.8 秒）、CPU は音を触れないが、DOC は書かれた値のまま鳴り続けられる。曲の
 * ベース・リード・和音の声（オシレータ 6〜13）の音量と制御を PROG_BOX に残し、カートリッジの入口（carts/versus/start.S）が
 * BIOS に消されたその 2 つをすぐ戻す。和音が鳴ったまま次のプログラムが始まり、新しいノートが声を取るか、約 1 秒たつと
 * 消えていく（carts/perform/synth.c の hold_tick）。
 */
#ifndef PROG_H
#define PROG_H

#include <stdint.h>

#define CC_PROG      118U          /* 16 チャンネル目：0〜63 対戦、64〜127 決闘（今いる方なら何もしない） */
enum { PROG_VERSUS = 0, PROG_DUEL = 1 };

/* 受け渡しの場所：スタックの底（$11F000。sdk/c/fc85.ld の __heap_end）のすぐ下。どちらのプログラムもヒープを使わない。
 * 電源を入れた直後の RAM は不定なので、印を 2 つ（逆の値）で確かめる */
struct prog_box {
    uint32_t magic, inv;
    uint8_t prog, seat, units, zero;
    uint8_t hold[16];       /* 鳴らしたまま渡す声（オシレータ 6〜13）の音量と制御。音量 0 は渡さない */
};
#define PROG_BOX     ((volatile struct prog_box *)0x0011EFE0UL)
#define PROG_MAGIC   0x50524F47UL  /* 'PROG' */

static inline int prog_waiting(void)
{
    return PROG_BOX->magic == PROG_MAGIC && PROG_BOX->inv == ~PROG_MAGIC;
}

static inline void prog_done(void)
{
    PROG_BOX->magic = PROG_BOX->inv = 0;
}

/* 行き先を書いて、リセットの入口へ。戻らない */
static inline __attribute__((noreturn)) void prog_go(unsigned prog, unsigned seat, unsigned units)
{
    __asm__ volatile("move.w #0x2700,%%sr" : : : "memory", "cc");
    PROG_BOX->prog = (uint8_t)prog;
    PROG_BOX->seat = (uint8_t)seat;
    PROG_BOX->units = (uint8_t)units;
    PROG_BOX->zero = 0;
    PROG_BOX->magic = PROG_MAGIC;
    PROG_BOX->inv = ~PROG_MAGIC;
    __asm__ volatile("movea.l 4.w,%%a0\n\tjmp (%%a0)" : : : "a0", "memory");
    __builtin_unreachable();
}

/* 送りかけの MIDI（切り替えの便りを次の台へ流す分）が出終わるのを待つ。映像が止まっていても終わる（回る数で数える） */
#define PROG_DRAIN(idle)                                                                            \
    do {                                                                                            \
        for (unsigned n_ = 0; n_ < 4000U && !(idle); n_++) {}                                       \
        for (volatile unsigned n_ = 0; n_ < 400U; n_++) {}   /* 送りのシフトレジスタの 1 byte（320 us） */ \
    } while (0)

#endif
