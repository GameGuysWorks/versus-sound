/* band.c：対戦のソフトの中で曲を鳴らす（README.md §05「曲の音源」、DR-042）。
 *
 * 演奏のソフトの音源（carts/perform/synth.c）を、録音のほかはそのまま組み込む（SYNTH_GUEST）。波形と音色の表は、同じ
 * カートリッジの窓の上の端にある決闘のプログラムのもの（carts/versus/build.py が番地を渡す。guest_data.h）を読む。
 *
 * 曲（SNN か曲の表）は輪の頭に 1〜4・10〜14 チャンネル目で来て、どの台も同じ便りを聞く。台ごとに受け持つ部だけを鳴らす：
 * 席 0 はベースと太鼓、席 1 はリード・和音・粒（決闘と同じ分け方）。16 チャンネル目の CC 96〜99 で替えられる。
 * 掛け合いの音（sound.c）は、その台が使わない声（band_own）で鳴らす。
 */
#define SYNTH_GUEST 1
#include "../perform/synth.c"

#include "band.h"

struct view g_view;             /* 音源が書く様子（部の動き、太鼓の光）。場面と見える音が読む */
uint8_t v_band_parts;           /* 鳴らす部（bit は PT_*） */
uint8_t v_band_own;             /* 掛け合いの音を鳴らす声の頭（0 か 8） */
uint16_t v_band_notes;          /* 鳴らした曲のノートの数 */

static uint8_t s_mask[4] = {(1U << PT_BASS) | (1U << PT_TEX) | (1U << PT_DRUM), (1U << PT_LEAD) | (1U << PT_PAD), 0, 0};
static uint8_t s_acc, s_bgt, s_run;    /* s_run：何か鳴っている（刻みを回す）。ノートで 120（約 1 秒）に戻す */

#define UPPER ((1U << PT_LEAD) | (1U << PT_PAD))     /* 声 8〜13 を使う部（粒は 14・15。掛け合いの声は 8〜13 まで） */

/* DOC の走査（約 18 µs）を 2 回より長く待つ：オシレータ 15 の制御を MOVE.B で読む */
void perf_scan_wait(void)
{
    uint8_t x;
    for (unsigned i = 0; i < SCAN_READS; i++)
        __asm__ volatile("move.b %1,%0" : "=d"(x) : "m"(REG_DOC_CONTROL(15)));
    (void)x;
}

static void set_parts(uint8_t mask)
{
    v_band_parts = mask;
    v_band_own = (mask & UPPER) ? 0U : 8U;
}

/* 席の受け持ちにそろえる。替わったら 1（掛け合いの波形を置き直す。sound.c）。音源は DOC に書いた値を控えていて、同じ
 * 値なら書かない。今まで掛け合いの音が使っていた声は控えと違うので、控えを作り直す（掛け合いの音を止めた後に呼ぶ） */
int band_seat(unsigned seat)
{
    uint8_t m = s_mask[seat & 3U];
    if (m == v_band_parts)
        return 0;
    synth_all_off(1);
    for (unsigned o = 0; o < NOSC; o++) {
        s_ctl[o] = CTL(DOC_CTL_HALT, o);
        REG_DOC_CONTROL(o) = s_ctl[o];
        REG_DOC_VOLUME(o) = 0;
        s_vol[o] = 0;
        s_fc[o] = 0xFFFF;
        s_ptr[o] = s_siz[o] = 0xFF;
    }
    set_parts(m);
    return 1;
}

/* CC 96〜99：席 s の受け持つ部 */
void band_set_mask(unsigned s, unsigned mask)
{
    s_mask[s & 3U] = (uint8_t)(mask & ((1U << NPART) - 1U));
}

/* 波形 RAM の [at, at＋bytes) を曲の音源の像に戻す（at は 256 の倍数） */
void band_wave(uint16_t at, uint16_t bytes)
{
    fab_to_staging(0x0000, &wave_ram_image[at], bytes);
    doc_load_wave(0, at, 0x0000, bytes);
}

void band_init(unsigned seat)
{
    synth_init();
    set_parts(s_mask[seat & 3U]);
    if (s_hold)
        s_run = 255;                /* 決闘から鳴ったまま受け取った声を消すまで、刻みを回す */
}

/* 曲の便りなら 1（受け持たない部でも）、この台が鳴らしたノートなら 2。16 チャンネル目は、曲の全体の音量とダックだけ */
int band_midi(const midi_msg_t *m)
{
    unsigned ch = m->status & 15U;
    if (ch == CH_CTRL) {
        if ((m->status & 0xF0U) != MIDI_CC || !(m->d1 == XC_MASTER || (m->d1 >= XC_DUCK_DEPTH && m->d1 <= XC_DUCK_KICK)))
            return 0;
        synth_midi(m);
        return 1;
    }
    int p = part_of_channel((uint8_t)ch);
    if (p < 0)
        return 0;
    unsigned on = (m->status & 0xF0U) == MIDI_NOTE_ON && m->d2;
    if (!((v_band_parts >> p) & 1U)) {
        /* 受け持たない太鼓のキックでも、和音を沈める（ダック） */
        if (on && p == PT_DRUM && (m->d1 == 35 || m->d1 == 36) && s_xcc[XC_DUCK_KICK] >= 64)
            duck_trigger(m->d2);
        return 1;
    }
    synth_midi(m);
    if (!on)
        return 1;
    v_band_notes++;
    s_run = 120;
    return 2;
}

/* 曲の番（main.c の music_poll）ごとに：進んだラスタの数を渡す。細かい刻み（グライドと音程の落ちは約 2 ms、粒だけなら
 * 約 4 ms ごとにまとめて）と、波形の用意 */
_Static_assert((FAST_LINES & (FAST_LINES - 1)) == 0, "FAST_LINES は 2 の冪");
void band_poll(unsigned lines)
{
    int need = synth_fast_needed();
    if (!need) {
        s_acc = 0;
    } else {
        unsigned a = s_acc + (lines > 128U ? 128U : lines);
        if (a >= (need > 1 ? 4U : 8U) * FAST_LINES) {
            s_fn = (uint8_t)(a / FAST_LINES);           /* 溜まった分をまとめて */
            a &= FAST_LINES - 1U;
            synth_fast();
        }
        s_acc = (uint8_t)a;
    }
    if (s_bgt) {                    /* 波形の用意は 1 刻みに 1 回 */
        s_bgt = 0;
        (void)synth_background();
    }
}

/* 約 8 ms ごと。音源の刻み（約 4 ms）を 2 つ分まとめて進める */
void band_tick(void)
{
    s_tn = 2;
    s_bgt = (uint8_t)synth_bg_pending();
    if (!s_run && !s_bgt)           /* 鳴っておらず、用意する波形もない */
        return;
    synth_tick();
    if (s_run && --s_run == 0) {             /* 約 1 秒ノートが来なければ、鳴っている声が残っているかを見る */
        for (unsigned i = 0; i < NOSC; i++)
            if (s_v[i].n && s_v[i].stage != ST_OFF) {
                s_run = 30;
                break;
            }
    }
}

/* 見える音のための曲の声 k（0〜3）：太鼓とベースの台はキック・スネア・ハット・ベース、和音の台はリード・和音 3 つ。
 * オシレータの番号を返し、書いた音量とノートを渡す */
unsigned band_voice(unsigned k, uint8_t *vol, uint8_t *note)
{
    static const uint8_t osc[2][4] = {{0, 2, 5, 6}, {8, 10, 12, 11}};
    unsigned o = osc[(v_band_parts & UPPER) != 0][k & 3U];
    *vol = s_run ? s_vol[o] : 0;
    *note = s_v[o].note;
    return o;
}

int band_running(void)
{
    return s_run;
}

void band_off(void)
{
    synth_all_off(1);
}
