/* midiio.c：MIDI の受けと送り（README.md §11。carts/versus の midiio.c と同じ形。DR-017・DR-022）。
 *
 * ACIA（HD6850）の割込み（レベル 5、ベクタ 29）を BIOS から引き取る。入口は irq.S の perf_acia_isr で、決闘でない
 * 間（スルーも送りもない）は受けのリングに書くだけ（BIOS の処理と同じ軽さ）。決闘の間はここの perf_acia_isr_c が
 * 受けと送りを両方受ける。
 *
 * - 受けた byte は受けのリング（g_mio_buf、256 byte。主のループの midi_next と irq.S の perf_idle が読む。満杯なら
 *   捨てて BIOS と同じ bios_midi_lost に数える）と、決闘の間は送るためのスルーの列にも入れる。スルーは byte を
 *   そのまま流す（リアルタイムの byte も、SysEx も）。ただ 1 つの例外は席を数える CC（16 チャンネル目の CC 102）で、
 *   値に 1 を足して流す（鎖の次の本体が次の席になる）。
 * - 自分の便り（mio_send。決闘の duel.c が積む）は、スルーの流れの「便りの区切り」（SysEx の外で、データの byte を
 *   待っていない所）でだけ差し込む。差し込んだ後にスルーの流れがランニングステータスのデータで続くなら、その
 *   ステータスを 1 byte 付け直す。自分の便りの途中でも、リアルタイムの byte（クロックなど）は先に通す。
 * - 送りは ACIA の送信の割込み（TIE）で回す：送るものがあれば制御に TIE を立て、なくなれば下ろす。
 * - 輪に閉じると自分の便りが一周して戻ってくる。自分の席のチャンネル（席 s は 5＋s チャンネル目。1〜4 は部の
 *   チャンネルなので、carts/versus と違う）の便りは、受けにもスルーにも入れずに捨てる。
 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "perform.h"

#define ACIA_TIE   0x20U
#define CR_RX      (ACIA_RIE | ACIA_8N1 | ACIA_DIV16)    /* $95：受けの割込みだけ（BIOS と同じ） */
#define CR_RXTX    (CR_RX | ACIA_TIE)                    /* $B5：送りの割込みも */
#define CTL_CC     0xBFU                                 /* 16 チャンネル目の CC */

volatile uint8_t v_seat;          /* 自分の席 0〜3（CC 102 か CC 107。決闘のときだけ意味がある） */

/* 受けのリング（256 byte。BIOS の 64 byte のリングより長くして、大量の MIDI の山を受け止める）。割込みが head、
   主のループ（main.c の midi_next）が tail を書く。irq.S の perf_idle も head と tail を比べる */
uint8_t g_mio_buf[256];
volatile uint16_t g_mio_head;
volatile uint16_t g_mio_tail;

/* スルーの列（割込みの中だけ） */
static uint8_t s_th[256];
static uint8_t s_th_head, s_th_tail;
/* 自分の便り：4 byte ずつ（データの数、ステータス、データ 2）。主のループが head、割込みが tail */
static volatile uint8_t s_own[256];
static volatile uint8_t s_own_head;
static volatile uint8_t s_own_tail;

/* 受けの流れ（席を数える CC を見つける。s_in_drop は今の便りが自分の席のもの） */
static uint8_t s_in_status, s_in_got, s_in_d1, s_in_sysex, s_in_drop;
/* 送った流れ（区切りを知る） */
static uint8_t s_out_rs, s_out_need, s_out_sysex, s_need_rs;
/* 送っている自分の便り */
static uint8_t s_own_buf[3], s_own_pos, s_own_left;
uint8_t g_mio_tie;               /* 送りの割込み（TIE）を立てている（irq.S も読む） */

uint16_t v_tx_bytes, v_own_msgs, v_own_lost, v_thru_lost, v_rx_ovrn, v_rx_looped;

/* スルーは決闘の間だけ（16 チャンネル目の CC 90 を割込みの中で見て切り替える）。決闘でないときは受けるだけに
   して、割込みを BIOS と同じくらい軽くする（大量の MIDI と録音の時間を保つ） */
uint8_t g_mio_thru;              /* スルーしている（irq.S も読む） */

static inline void th_push(uint8_t b)
{
    if ((uint8_t)(s_th_head + 1U) != s_th_tail)
        s_th[s_th_head++] = b;
    else
        v_thru_lost++;
}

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
        s_in_drop = b < 0xF0U && (b & 0x0FU) == 4U + (v_seat & 3U);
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
    } else if (s_in_status == CTL_CC && (s_in_d1 == DC_ENUM || s_in_d1 == DC_SEAT)) {
        /* 席はここで決める（主のループより先に。数え直した直後に上の席の便りが続けて来ても、古い席の番号で
           「自分の便り」と見て捨てないように） */
        v_seat = (uint8_t)(b & 3U);
        if (s_in_d1 == DC_ENUM)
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
        if (s_th_head != s_th_tail && s_th[s_th_tail] >= 0xF8U)
            return s_th[s_th_tail++];   /* リアルタイムは自分の便りの途中でも先に */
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

/* TDRE のとき：1 byte 送り、まだ送るものがあるときだけ TIE を立てる（スルーが受けと同じ速さで流れている間は、
   受けの割込みの中で送るので、送りの割込みは来ない） */
static void tx_service(void)
{
    int b = tx_next();
    if (b >= 0) {
        REG_MIDI_DATA = (uint8_t)b;
        v_tx_bytes++;
    }
    int more = s_th_head != s_th_tail || s_own_left || s_own_head != s_own_tail;
    if (more && !g_mio_tie) {
        REG_MIDI_CTRL = CR_RXTX;
        g_mio_tie = 1;
    } else if (!more && g_mio_tie) {
        REG_MIDI_CTRL = CR_RX;
        g_mio_tie = 0;
    }
}

/* スルーか送りがあるときの割込み（irq.S の perf_acia_isr が跳んでくる） */
__attribute__((interrupt_handler)) void perf_acia_isr_c(void)
{
    uint8_t st = REG_MIDI_STATUS;
    if (st & (ACIA_ST_RDRF | ACIA_ST_OVRN)) {
        uint8_t b = REG_MIDI_DATA;              /* 状態→データの順（DR-028） */
        if (st & ACIA_ST_OVRN)
            v_rx_ovrn++;
        int f = in_track(b);
        if (f >= 0) {
            uint16_t h = g_mio_head;
            uint16_t nh = (uint16_t)((h + 1U) & 255U);
            if (nh != g_mio_tail) {
                g_mio_buf[h] = b;               /* 受けには元の byte（席を数える CC も） */
                g_mio_head = nh;
            } else {
                bios_midi_lost++;               /* BIOS と同じ数え（試験が読む） */
            }
            if (g_mio_thru)
                th_push((uint8_t)f);
        }
        if (s_th_head == s_th_tail && s_own_head == s_own_tail && !s_own_left)
            return;                             /* 送るものがない（決闘でないときはいつもここ） */
        if (!(st & ACIA_ST_TDRE)) {
            if (!g_mio_tie) {
                REG_MIDI_CTRL = CR_RXTX;
                g_mio_tie = 1;
            }
            return;
        }
    }
    if (st & ACIA_ST_TDRE)
        tx_service();
}

/* 送るものを積んだ後：送れるなら 1 byte 送り、送れなければ送りの割込みを待つ（レベル 5 を止めて呼ぶ） */
static void kick(void)
{
    if (REG_MIDI_STATUS & ACIA_ST_TDRE)
        tx_service();
    else if (!g_mio_tie) {
        REG_MIDI_CTRL = CR_RXTX;
        g_mio_tie = 1;
    }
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
    kick();
    fc85_irq_restore(sr);
}

/* スルーを始める・止める（決闘を入れる・切るとき。duel.c が主のループから呼ぶ）。始めるときは、決闘を入れた
 * 便り（CC 90）と、まだ読んでいない受けのリングの byte（その後に続けて来たもの）を、受けたときと同じに数えて
 * スルーの列に積んでから、割込みでのスルーに切り替える（割込みは、決闘でない間は受けるだけで流れを追わない） */
void mio_thru(int on)
{
    uint16_t sr = mask5();
    if (on && !g_mio_thru) {
        s_in_status = CTL_CC;               /* CC 90 の後：ランニングステータスは 16 チャンネル目の CC */
        s_in_got = 0;
        s_in_sysex = 0;
        s_in_drop = 0;
        th_push(CTL_CC);
        th_push(DC_DUEL);
        th_push(127);
        for (uint16_t t = g_mio_tail; t != g_mio_head; t = (uint16_t)((t + 1U) & 255U)) {
            int f = in_track(g_mio_buf[t]);
            if (f >= 0)
                th_push((uint8_t)f);
        }
        g_mio_thru = 1;
        kick();
    } else if (!on) {
        g_mio_thru = 0;                     /* 切る便りは割込みがもう流した */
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
    g_mio_head = g_mio_tail = 0;            /* 起動の前に BIOS のリングに来た byte は捨てる */
    fc85_set_vector(VEC_AUTO1 + IRQ_ACIA - 1U, (bios_hook_t)perf_acia_isr);
    REG_MIDI_CTRL = CR_RX;
    g_mio_tie = 0;
    g_mio_thru = 0;
    fc85_irq_restore(sr);
}
