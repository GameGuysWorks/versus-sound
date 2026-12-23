/* prog.c：同じカートリッジの中の決闘のプログラムとの行き来（carts/prog.h、README.md §07 の「決闘」。DR-036）。 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "vs.h"
#include "band.h"
#include "../prog.h"

/* main の頭で：決闘から戻ってきたのなら、席と台数と、鳴ったままの声を受け取る（決闘へ行く途中は start.S が決闘の入口へ
 * 飛ばすので、ここには来ない） */
void prog_boot(void)
{
    if (!prog_waiting())
        return;
    unsigned u = PROG_BOX->units;
    v_seat = (uint8_t)(PROG_BOX->seat & 3U);
    if (u >= 1U && u <= 4U)
        v_units = (uint8_t)u;
    synth_hold_take(PROG_BOX->hold);
    prog_done();
}

/* CC_PROG：決闘へ */
void prog_control(unsigned v)
{
    if (v < 64U)
        return;
    PROG_DRAIN(mio_idle());
    synth_hold_give(PROG_BOX->hold);
    prog_go(PROG_DUEL, v_seat, v_units);
}
