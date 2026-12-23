/* midiio.c：MIDI の入出力（README.md §03・§04）。
 *
 * ACIA（HD6850）の割込み（レベル 5、ベクタ 29）を BIOS から引き取り、受けと送りを両方ここで受ける。
 *
 * - 受けた byte は、主のループが読むリング（mio_rx）と、送るためのスルーの列の両方に入れる。スルーは byte を
 *   そのまま流す（リアルタイムの byte も、SysEx も）。ただ 1 つの例外は席を数える CC（16 チャンネル目の
 *   CC_ENUM）で、値に 1 を足して流す（鎖の次の本体が次の席になる）。
 * - 自分の便り（mio_send）は、主のループが列に積む。送る側は、スルーの流れを 1 byte ずつ追って「便りの区切り」
 *   （SysEx の外で、データの byte を待っていない所）でだけ自分の便りを差し込む。差し込んだ後にスルーの流れが
 *   ランニングステータスのデータで続くなら、そのステータスを 1 byte 付け直す（下流が読み違えないように）。
 *   自分の便りの途中でも、リアルタイムの byte（クロックなど）は先に通す。
 * - 送りは ACIA の送信の割込み（TIE）で回す：送るものがあれば制御に TIE を立て、なくなれば下ろす。
 *   ACIA は送信のデータのレジスタとシフトレジスタの 2 段なので、続けて 2 byte まで入る。
 *
 * - 輪（ホスト → 1 台目 → … → 最後の台 → ホスト → 1 台目）に閉じると、自分の便りが一周して戻ってくる。自分の席の
 *   チャンネル（席 s はチャンネル s＋5）の便りは、ステータスとそのデータ（ランニングステータスの続きも）を、
 *   受けにもスルーにも入れずに捨てる（回り続けないように。主のループも自分のチャンネルは読まない）。
 *   リアルタイムの byte は捨てない。鎖のときは自分の便りは上から来ないので、捨てるものはない。
 *   輪の戻りから、クロックとシステムの便りと 16 チャンネル目を外すのはホストの役（README.md §03）。
 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "vs.h"

#define ACIA_TIE   0x20U
#define CR_RX      (ACIA_RIE | ACIA_8N1 | ACIA_DIV16)    /* $95：受けの割込みだけ（BIOS と同じ） */
#define CR_RXTX    (CR_RX | ACIA_TIE)                    /* $B5：送りの割込みも */

/* 受けたもの（割込みが head、主のループが tail） */
static volatile uint8_t s_rx[256];
static volatile uint8_t s_rx_head;
static volatile uint8_t s_rx_tail;
/* スルーの列（割込みの中だけ） */
static uint8_t s_th[256];
static uint8_t s_th_head, s_th_tail;
/* 自分の便り：4 byte ずつ（長さ、ステータス、データ 2）。主のループが head、割込みが tail */
static volatile uint8_t s_own[256];
static volatile uint8_t s_own_head;
static volatile uint8_t s_own_tail;

/* 受けの流れ（席を数える CC を見つける。s_in_drop は今の便りが自分の席のもの） */
static uint8_t s_in_status, s_in_got, s_in_d1, s_in_sysex, s_in_drop;
/* 送った流れ（区切りを知る） */
static uint8_t s_out_rs, s_out_need, s_out_sysex, s_need_rs;
/* 送っている自分の便り */
static uint8_t s_own_buf[3], s_own_pos, s_own_left;
static uint8_t s_tie;

uint16_t v_rx_bytes, v_tx_bytes, v_own_msgs, v_rx_lost, v_own_lost, v_thru_lost, v_rx_ovrn, v_rx_looped;

/* ステータスのデータの byte 数 */
static uint8_t need_of(uint8_t s)
{
    if (s < 0xF0U) {
        uint8_t h = s & 0xF0U;
        return (h == 0xC0U || h == 0xD0U) ? 1U : 2U;
    }
    if (s == 0xF2U)
        return 2;
    if (s == 0xF1U || s == 0xF3U)
        return 1;
    return 0;
}

/* 受けた byte を追い、流す byte を返す（席を数える CC だけ値を変える）。自分の席の便りは −1（捨てる） */
static int in_track(uint8_t b)
{
    if (b >= 0xF8U)
        return b;
    if (b & 0x80U) {
        s_in_sysex = (b == 0xF0U);
        s_in_got = 0;
        if (b >= 0xF0U)
            s_in_status = (b >= 0xF1U && b <= 0xF3U) ? b : 0;
        else
            s_in_status = b;
        s_in_drop = b < 0xF0U && (b & 0x0FU) == SEAT_CH0 + (v_seat & 3U);
        if (s_in_drop) {
            v_rx_looped++;
            return -1;
        }
        return b;
    }
    if (s_in_drop)
        return -1;              /* 自分の便りのデータ（ランニングステータスの続きも） */
    if (s_in_sysex || !s_in_status)
        return b;
    uint8_t need = need_of(s_in_status);
    if (s_in_got == 0) {
        s_in_d1 = b;
        if (need > 1) {
            s_in_got = 1;
            return b;
        }
    } else if (s_in_status == CTL_STATUS && (s_in_d1 == CC_ENUM || s_in_d1 == CC_SEAT)) {
        /* 席はここで決める（主のループの on_control も同じ値を書く）。主のループが読む前に上の席の便りが続けて
           来ても、古い席の番号で「自分の便り」と見て捨てないように（数え直した直後の小節の頭のノート） */
        v_seat = (uint8_t)(b & 3U);
        if (s_in_d1 == CC_ENUM)
            b = b < 127U ? (uint8_t)(b + 1U) : 127U;
    }
    s_in_got = 0;
    if (s_in_status >= 0xF0U)
        s_in_status = 0;
    return b;
}

/* 送った byte で、送った流れの区切りを進める */
static void out_track(uint8_t b)
{
    if (b >= 0xF8U)
        return;
    if (b & 0x80U) {
        if (b == 0xF0U) {
            s_out_sysex = 1;
            s_out_rs = 0;
            s_out_need = 0;
        } else if (b == 0xF7U) {
            s_out_sysex = 0;
            s_out_need = 0;
        } else if (b >= 0xF0U) {
            s_out_sysex = 0;
            s_out_rs = 0;
            s_out_need = need_of(b);
        } else {
            s_out_sysex = 0;
            s_out_rs = b;
            s_out_need = need_of(b);
        }
        return;
    }
    if (s_out_sysex)
        return;
    if (s_out_need) {
        s_out_need--;
        return;
    }
    if (s_out_rs)               /* ランニングステータスで次の便りが始まった */
        s_out_need = (uint8_t)(need_of(s_out_rs) - 1U);
}

/* 次に送る byte（なければ −1）。割込みの中か、レベル 5 を止めて呼ぶ */
static int tx_next(void)
{
    if (s_own_left) {
        if (s_th_head != s_th_tail && s_th[s_th_tail] >= 0xF8U) {
            uint8_t b = s_th[s_th_tail++];
            return b;           /* リアルタイムは自分の便りの途中でも先に */
        }
        s_own_left--;
        return s_own_buf[s_own_pos++];
    }
    if (s_th_head != s_th_tail) {
        uint8_t b = s_th[s_th_tail];
        if (b < 0x80U) {
            if (s_need_rs && !s_out_sysex && s_out_need == 0) {
                s_need_rs = 0;
                if (s_out_rs)
                    return s_out_rs;    /* 列からは取らない。次にこのデータを送る */
            }
        } else if (b < 0xF8U) {
            s_need_rs = 0;
        }
        s_th_tail++;
        out_track(b);
        return b;
    }
    if (!s_out_sysex && s_out_need == 0 && s_own_head != s_own_tail) {
        uint8_t t = s_own_tail;
        uint8_t len = s_own[t];
        s_own_buf[0] = s_own[(uint8_t)(t + 1U)];
        s_own_buf[1] = s_own[(uint8_t)(t + 2U)];
        s_own_buf[2] = s_own[(uint8_t)(t + 3U)];
        s_own_tail = (uint8_t)(t + 4U);
        s_own_pos = 1;
        s_own_left = len;       /* ステータスの後のデータの数 */
        s_need_rs = 1;
        return s_own_buf[0];
    }
    return -1;
}

/* TDRE のとき：1 byte 送るか、送るものがなければ TIE を下ろす */
static void tx_service(void)
{
    int b = tx_next();
    if (b >= 0) {
        REG_MIDI_DATA = (uint8_t)b;
        v_tx_bytes++;
        if (!s_tie) {
            REG_MIDI_CTRL = CR_RXTX;
            s_tie = 1;
        }
    } else if (s_tie) {
        REG_MIDI_CTRL = CR_RX;
        s_tie = 0;
    }
}

__attribute__((interrupt_handler)) void vs_acia_isr(void)
{
    uint8_t st = REG_MIDI_STATUS;
    if (st & (ACIA_ST_RDRF | ACIA_ST_OVRN)) {
        uint8_t b = REG_MIDI_DATA;              /* 状態→データの順（DR-028） */
        if (st & ACIA_ST_OVRN)
            v_rx_ovrn++;
        v_rx_bytes++;
        int f = in_track(b);
        if (f >= 0) {
            uint8_t h = s_rx_head;
            if ((uint8_t)(h + 1U) != s_rx_tail) {
                s_rx[h] = b;    /* 受けには元の byte（席を数える CC も） */
                s_rx_head = (uint8_t)(h + 1U);
            } else {
                v_rx_lost++;
            }
            if ((uint8_t)(s_th_head + 1U) != s_th_tail)
                s_th[s_th_head++] = (uint8_t)f;
            else
                v_thru_lost++;
        }
        if (!(st & ACIA_ST_TDRE)) {
            if (!s_tie) {
                REG_MIDI_CTRL = CR_RXTX;
                s_tie = 1;
            }
            return;
        }
    }
    if (st & ACIA_ST_TDRE)
        tx_service();
}

int mio_rx(void)
{
    uint8_t t = s_rx_tail;
    if (t == s_rx_head)
        return -1;
    uint8_t b = s_rx[t];
    s_rx_tail = (uint8_t)(t + 1U);
    return b;
}

static inline uint16_t mask5(void)
{
    uint16_t sr;
    __asm__ volatile("move.w %%sr,%0\n\tori.w #0x0500,%%sr" : "=d"(sr) : : "memory", "cc");
    return sr;
}

void mio_send(uint8_t status, uint8_t d1, uint8_t d2, uint8_t len)
{
    uint16_t sr = mask5();
    uint8_t h = s_own_head;
    if ((uint8_t)(h - s_own_tail) <= 248U) {
        s_own[h] = len;
        s_own[(uint8_t)(h + 1U)] = status;
        s_own[(uint8_t)(h + 2U)] = d1;
        s_own[(uint8_t)(h + 3U)] = d2;
        s_own_head = (uint8_t)(h + 4U);
        v_own_msgs++;
    } else {
        v_own_lost++;
    }
    if (REG_MIDI_STATUS & ACIA_ST_TDRE)
        tx_service();
    else if (!s_tie) {
        REG_MIDI_CTRL = CR_RXTX;
        s_tie = 1;
    }
    fc85_irq_restore(sr);
}

/* 送るものが残っていない（スルーも自分の便りも出し終えた） */
int mio_idle(void)
{
    return s_th_head == s_th_tail && !s_own_left && s_own_head == s_own_tail && (REG_MIDI_STATUS & ACIA_ST_TDRE);
}

void mio_init(void)
{
    uint16_t sr = fc85_irq_disable();
    fc85_set_vector(VEC_AUTO1 + IRQ_ACIA - 1U, (bios_hook_t)vs_acia_isr);
    /* 前に BIOS が受けかけた byte は読み捨てる（状態→データの順） */
    if (REG_MIDI_STATUS & ACIA_ST_RDRF) {
        uint8_t b = REG_MIDI_DATA;
        (void)b;
    }
    REG_MIDI_CTRL = CR_RX;
    s_tie = 0;
    fc85_irq_restore(sr);
}
