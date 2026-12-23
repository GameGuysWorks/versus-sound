/* band.h：対戦のソフトの中の曲の音源（band.c。README.md §05「曲の音源」、DR-042）。
 * 演奏のソフトの表の名前（data.h の PG_KICK など）は対戦の表と重なるので、ここでは出さない。 */
#ifndef BAND_H
#define BAND_H

#include <stdint.h>

#include "midi.h"

#define CC_PARTS0    96U        /* 96〜99：席 0〜3 が鳴らす部（bit 0 ベース、1 リード、2 和音、3 粒、4 太鼓）。決闘と同じ番号 */

#define BAND_DRUM    0x10U      /* v_band_parts の太鼓 */

extern uint8_t v_band_parts, v_band_own;
extern uint16_t v_band_notes;

void band_init(unsigned seat);
int band_seat(unsigned seat);            /* 席の受け持ちにそろえる。替わったら 1 */
void band_set_mask(unsigned s, unsigned mask);
void band_wave(uint16_t at, uint16_t bytes);
int band_midi(const midi_msg_t *m);
void band_poll(unsigned lines);
void band_tick(void);
unsigned band_voice(unsigned k, uint8_t *vol, uint8_t *note);
int band_running(void);          /* 曲が鳴っている（止まってから約 1 秒まで） */
void synth_hold_give(volatile uint8_t *p);          /* carts/prog.h。中身は carts/perform/synth.c */
void synth_hold_take(const volatile uint8_t *p);
void band_off(void);

#endif
