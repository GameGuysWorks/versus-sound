/* prog.c：対戦のカートリッジ（carts/versus）の中の決闘として動くときの、対戦との行き来（carts/prog.h。DR-036）。
 * 単独のカートリッジ（演者の fc85）として組んだときは、CC_PROG を聞いても何もしない。 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "perform.h"
#include "../prog.h"

extern char _start[];

/* main の頭で：席と台数を受け取る */
void prog_boot(void)
{
    if (!prog_waiting())
        return;
    unsigned u = PROG_BOX->units;
    v_seat = (uint8_t)(PROG_BOX->seat & 3U);
    if (u >= 1U && u <= 4U)
        v_units = (uint8_t)u;
#ifdef SYNTH_SMALL
    synth_hold_take(PROG_BOX->hold);
#endif
    prog_done();
}

/* CC_PROG：対戦へ */
void prog_control(unsigned v)
{
    /* カートリッジの窓の頭の見出しの入口が自分なら、ほかのプログラムは入っていない */
    if (v >= 64U || *(const volatile uint32_t *)0x00400008UL == (uint32_t)_start)
        return;
    PROG_DRAIN(mio_idle());
#ifdef SYNTH_SMALL
    synth_hold_give(PROG_BOX->hold);
#endif
    prog_go(PROG_VERSUS, v_seat, v_units);
}
