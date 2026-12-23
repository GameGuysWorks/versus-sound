/* sound.c：音（README.md §05）。
 *
 * 本体ごとに、席で受け持つ音域と楽器を分ける（ほかの本体の音と混ぜて曲になる前提）：
 *   席 0 太鼓（キック・スネア・ハット・クラップ）、席 1 ベース、席 2 声（ADPCM の切れ端）、席 3 旋律。
 * 節の種類 1〜4 を、その席の楽器の 4 つの音に読み替える。外した音（sour）は音程を外して鳴らす：太鼓は音程を
 * 上げ下げ、ベースと旋律は半音ずらし、声は標本化を落として低く遅く。
 *
 * DOC（16 のオシレータを走査、55.6 kHz）は曲の音源（band.c、DR-042）と分ける。掛け合いの音は、その台の曲が使わない
 * 声の頭 v_band_own（曲がベース・粒・太鼓の台は 8、リード・和音の台は 0）から：
 *   太鼓の席：＋0・1 キック、＋2・3 スネアとクラップ、＋4・5 ハット（どれも 1 回の音。左右の組で中央）。
 *   ベースと旋律の席：＋0・1 音色 A（ベースののこぎり・旋律の矩形。左右で少しずらす）、＋2・3 音色 B（ベースの
 *   1 オクターブ下の正弦・旋律の 1 オクターブ上）。
 * 波形 RAM も曲の音源の像が入っているので、掛け合いの波形はその台の曲が読まない頁に重ねる（own_waves）。
 * 音量の包絡とベースの頭の音程の落ち（ザップ）は約 4 ms（ラスタ 64 本）ごとに 68000 が書く。
 *
 * 見える音（README.md §06）：68000 も DSP も、DOC が混ぜた音を数の列として聞けない（DOC の出口はアナログで、
 * Audio IN は外の音のため）。そこで、鳴らしている DOC のオシレータを約 4 ms ごとに読む：制御（止まったか）と
 * DATA（いま読んだ波形の値）。|DATA−128|×音量 が声の大きさで、太鼓の減りも音色の波形の揺れも DOC の値そのもの。
 * 帯の形は gen_data.py が同じ波形から測った表（vis_drum・vis_tone）で、鳴らした音程の帯へずらして重ねる。声の
 * 切れ端（ADPCM）は読める値がないので、gen_data.py がフレームごとに測った帯の高さ（vis_vox）を鳴らした時から引く。
 */
#include <stdint.h>

#include "adpcm.h"
#include "doc.h"
#include "fabric.h"
#include "fc85.h"
#include "vs.h"
#include "band.h"

#define CA_IDLE      15U
#define SZ(t, r)     ((uint8_t)(((t) << 3) | (r)))
#define VOX_STAGING  0x5000U        /* 声の ADPCM を置く Staging RAM の byte 番地 */
#define WAVE_STAGING 0x0000U        /* 波形の像を運ぶ間だけ置く */
#define ADPCM_CH     0U

uint8_t v_doc;
uint16_t v_hits;
uint8_t v_last_type, v_last_sour;

struct tone {
    uint8_t on;
    uint8_t vol;        /* 今の音量の上位 */
    uint16_t lvl;       /* 8.8 */
    uint8_t dec;        /* 減衰のずらし（大きいほど長い） */
    uint8_t zap;        /* 頭の音程の落ちの残り（刻み） */
    uint16_t fc;
    uint8_t det;        /* 右の声のずれ（FC の 1/256 単位） */
    uint8_t mul;        /* 0：同じ、1：1 オクターブ下、2：上 */
};
static struct tone s_t[2];      /* 0：音色 A、1：音色 B */

static uint8_t s_ob = 8;        /* 掛け合いの声の頭（v_band_own） */
static uint8_t s_pg;            /* 掛け合いの波形を置いた頁のずれ */
static uint8_t s_seat_now = 0xFF;
static uint8_t s_reseat;        /* 受け持つ部が替わった（snd_parts） */

/* 席ごとの音の大きさ（操作の CC 25〜28）。鳴っている音色にもすぐ効く。声の切れ端（ADPCM）は音量を持たないので、
 * ほとんど 0 のときだけ鳴らさない */
uint8_t v_vol[4] = {127, 127, 127, 127};
static inline unsigned with_vol(unsigned seat, unsigned v)
{
    return mulu16((uint16_t)v, (uint16_t)(v_vol[seat & 3U] + 1U)) >> 7;
}
unsigned snd_vol(unsigned seat, unsigned v)
{
    return with_vol(seat, v);
}

/* 見える音：声 i は 0 キック、1 スネアとクラップ、2 ハット、3 音色 A、4 音色 B（掛け合い）、5〜8 曲の声（band_voice） */
#define NV 9U
#define NOWN 5U
#define BAND_GAIN 3U                    /* 曲の声の見せる大きさの足し（行）。掛け合いの音より小さく鳴る [P] */
uint8_t v_vlev[NV];
uint8_t v_vox_rows;
static uint8_t s_vvol[NV];              /* 書いた音量（0 は鳴っていない） */
static const uint8_t *s_vprof[NV];      /* 帯の形（vis_drum・vis_tone の 1 行） */
static int8_t s_vsh[NV];                /* 形をずらす帯の数 */
static uint8_t s_vox_k, s_vox_on, s_vox_slow;
static uint16_t s_vox_f;                /* 声の切れ端のフレーム×2 */
static const uint8_t *s_vox_r;          /* 今のフレームの帯の高さ（鳴っていなければ NULL） */
static uint8_t s_vox_rmax;              /* その中のいちばん高い帯 */
/* 声の切れ端の下げ方：いちばん高かったフレームを止めておき、VIS_HOLD フレームのあと全体を下げる */
static const uint8_t *s_vox_show;
static uint8_t s_vox_show_slow, s_vox_top, s_vox_q, s_vox_hold;

/* 席（楽器）と声ごとの、見せる大きさの足し（行。2 dB／行）。ふつうの節の打（強さ 100）が楽器によらず 20 行より
 * 上に届くように、小さく鳴る声を持ち上げる [P] */
static const uint8_t s_vgain[4][NOWN] = {
    {0, 0, 2, 0, 0},            /* 太鼓：ハットは 3/4 の音量で鳴らす */
    {0, 0, 0, 1, 1},            /* ベース */
    {0, 0, 0, 0, 0},            /* 声（DOC は使わない） */
    {0, 0, 0, 3, 3},            /* 旋律：パルスは強さの 3/2（ほかの楽器は 2 倍）、上の矩形は 1/3 */
};
static const uint8_t s_rx_gain[4] = {0, 0, 0, 0};       /* ほかの席の音の足し（席ごと） */

/* 見せる高さ（1/4 行）：声ごとに、鳴った高さへすぐ上げ、VIS_HOLD フレーム止めてから 1 フレームに高さの 1/16
 * （VIS_FALL_Q／4 行より少なくしない）ずつ下げる。27 行から 8 行までは約 0.4 秒で落ち、低い所は 0.5 秒ほど残る
 * ので、まばらな打の間も空にならない。帯の柱はこの高さから帯の形の減りを引くだけなので、下げ方を帯ごとに持た
 * なくてよい（68000 の手間）。DOC の大きさは約 4 ms ごとに読むので、フレームの間のいちばん大きな値を使う */
static uint8_t s_vq[NV], s_vhold[NV];
static uint8_t s_vpk[NV];               /* 前のフレームからのいちばん大きな v_vlev */

/* ほかの席の音（MIDI で聞いたノート。README.md §06）：席ごとの高さ（1/16 行）と帯の形（vis_rx の 1 行）。高さは
 * 自分の音と同じく VIS_HOLD フレーム止めてから下げる */
static uint16_t s_gx_lv[4];
static uint8_t s_gx_hold[4];
static const uint8_t *s_gx_prof[4];
uint8_t v_snd_gen;                      /* 聞いたノートで 1 つ進む（見える音が両方の半分をすぐ描く） */
static const uint8_t s_gx_dec[4] = {12, 12, 12, 8};     /* 1 フレームに下げる（1/16 行）：旋律は長く鳴るので遅く */

static void voice_set(unsigned i, const uint8_t *prof, int sh, uint8_t vol)
{
    s_vprof[i] = prof;
    s_vsh[i] = (int8_t)sh;
    s_vvol[i] = vol;
}

/* ノートの帯（半オクターブ。帯 0 の中心が VIS_NOTE0） */
static int note_band(int n)
{
    int b = 0;
    for (n -= (int)VIS_NOTE0 - 3; n >= 6; n -= 6)
        b++;
    return b;
}

static void osc_ctl(unsigned o, uint8_t v)
{
    REG_DOC_CONTROL(o) = v;
}

/* DOC の走査（約 18 µs）を 2 回より長く待つ：オシレータ 15 の制御を MOVE.B で読む */
static void scan_wait(void)
{
    uint8_t x;
    for (unsigned i = 0; i < 8; i++)
        __asm__ volatile("move.b %1,%0" : "=d"(x) : "m"(REG_DOC_CONTROL(15)));
    (void)x;
}

static void osc_regs(unsigned o, uint16_t fc, uint8_t vol, uint8_t page, uint8_t size)
{
    REG_DOC_FREQ_LO(o) = (uint8_t)fc;
    REG_DOC_FREQ_HI(o) = (uint8_t)(fc >> 8);
    REG_DOC_VOLUME(o) = vol;
    REG_DOC_POINTER(o) = page;
    REG_DOC_SIZE(o) = size;
}

/* 組 o・o+1 を頭から鳴らす（mode は 1 回か繰り返し） */
static void pair_start(unsigned o, uint8_t page, uint8_t size, uint16_t fc, uint16_t fc_r, uint8_t vol, uint8_t mode)
{
    osc_ctl(o, (uint8_t)(DOC_CTL_HALT | mode | (o << DOC_CTL_CA_SH)));
    osc_ctl(o + 1, (uint8_t)(DOC_CTL_HALT | mode | ((o + 1) << DOC_CTL_CA_SH)));
    scan_wait();
    osc_regs(o, fc, vol, page, size);
    osc_regs(o + 1, fc_r, vol, page, size);
    osc_ctl(o, (uint8_t)(mode | (o << DOC_CTL_CA_SH)));
    osc_ctl(o + 1, (uint8_t)(mode | ((o + 1) << DOC_CTL_CA_SH)));
}

static void pair_halt(unsigned o)
{
    osc_ctl(o, (uint8_t)(DOC_CTL_HALT | (o << DOC_CTL_CA_SH)));
    osc_ctl(o + 1, (uint8_t)(DOC_CTL_HALT | ((o + 1) << DOC_CTL_CA_SH)));
}

static void drum(unsigned o, uint8_t page, uint8_t t, uint16_t fc, uint8_t vol)
{
    pair_start(s_ob + o, (uint8_t)(page + s_pg), SZ(t, t), fc, fc, vol, DOC_CTL_ONESHOT);
}

/* ---------------------------------------------------------------- 音色（繰り返しの 1 周期） */

static uint16_t fc_note(int n)
{
    if (n < 0)
        n = 0;
    if (n > 127)
        n = 127;
    return note_fc[n];
}

static uint16_t fc_mul(uint16_t fc, uint8_t mul)
{
    return mul == 1 ? (uint16_t)(fc >> 1) : mul == 2 ? (uint16_t)(fc << 1) : fc;
}

static void tone_start(unsigned i, uint8_t page, int note, uint8_t vol, uint8_t dec, uint8_t zap, uint8_t det,
                       uint8_t mul, unsigned sour)
{
    struct tone *t = &s_t[i];
    uint16_t fc = fc_note(note);
    if (sour)
        fc = (uint16_t)(fc + (fc >> 4));            /* 約 1 半音（1.0625）上ずる */
    t->fc = fc;
    t->vol = vol;
    t->lvl = (uint16_t)vol << 8;
    t->dec = dec;
    t->zap = zap;
    t->det = det;
    t->mul = mul;
    t->on = 1;
    uint16_t f = fc_mul(fc, mul);
    if (zap)
        f = (uint16_t)(f + (f >> 1));
    unsigned o = s_ob + 2U * i;
    vol = (uint8_t)with_vol(v_seat, vol);
    pair_start(o, (uint8_t)(page + s_pg), SZ(2, 2), f, (uint16_t)(f + ((f * (uint32_t)det) >> 8)), vol, DOC_CTL_FREE);
    voice_set(3U + i, vis_tone[(page - PG_SAW) >> 2], note_band(note) + (mul == 1 ? -2 : mul == 2 ? 2 : 0), vol);
}

static void tone_tick(unsigned i)
{
    struct tone *t = &s_t[i];
    if (!t->on)
        return;
    unsigned o = s_ob + 2U * i;
    uint16_t l = t->lvl;
    l = (uint16_t)(l - (l >> t->dec) - 16U);    /* 前の l は 0x200 より大きいので負にならない */
    if (l <= 0x200U) {                          /* 符号付きで比べると、音量 128 以上を 1 回目で止めてしまう */
        t->on = 0;
        pair_halt(o);
        s_vvol[3U + i] = 0;
        return;
    }
    t->lvl = l;
    uint8_t v = (uint8_t)with_vol(v_seat, l >> 8);
    if (v != s_vvol[3U + i]) {
        REG_DOC_VOLUME(o) = v;
        REG_DOC_VOLUME(o + 1) = v;
        s_vvol[3U + i] = v;
    }
    if (t->zap) {
        t->zap--;
        uint16_t f = fc_mul(t->fc, t->mul);
        f = (uint16_t)(f + ((f >> 1) * (uint16_t)t->zap >> 2));
        uint16_t fr = (uint16_t)(f + ((f * (uint32_t)t->det) >> 8));
        REG_DOC_FREQ_LO(o) = (uint8_t)f;
        REG_DOC_FREQ_HI(o) = (uint8_t)(f >> 8);
        REG_DOC_FREQ_LO(o + 1) = (uint8_t)fr;
        REG_DOC_FREQ_HI(o + 1) = (uint8_t)(fr >> 8);
    }
}

/* ---------------------------------------------------------------- 楽器 */

/* 太鼓：1 キック、2 スネア、3 ハット、4 クラップ */
static void hit_drum(unsigned type, unsigned vel, unsigned sour)
{
    static const int8_t sour_sh[4] = {-1, 1, -1, -1};          /* 外した音程の帯のずれ（FC の比の 2·log2） */
    uint8_t v = (uint8_t)(vel > 127 ? 255 : vel * 2U);
    unsigned t = (type - 1U) & 3U;
    switch (type) {
    case 1:
        drum(0, PG_KICK, 4, sour ? 96 : 128, v);            /* 外すと低く鈍く */
        break;
    case 2:
        drum(2, PG_SNARE, 4, sour ? 181 : 128, v);          /* 外すと 6 半音上 */
        break;
    case 3:
        v = (uint8_t)(v * 3U / 4U);
        drum(4, PG_HAT, 3, sour ? 190 : 256, v);
        break;
    default:
        drum(2, PG_CLAP, 4, sour ? 90 : 128, v);
        break;
    }
    static const uint8_t voice[4] = {0, 1, 2, 1};
    voice_set(voice[t], vis_drum[t], sour ? sour_sh[t] : 0, v);
}

static const uint8_t s_bass_notes[4] = {40, 52, 47, 50};    /* E2 E3 B2 D3 */
static const uint8_t s_lead_notes[4] = {64, 67, 71, 74};    /* E4 G4 B4 D5 */

static void hit_bass(unsigned type, unsigned vel, unsigned sour)
{
    int n = s_bass_notes[(type - 1U) & 3U];
    uint8_t v = (uint8_t)(vel > 127 ? 255 : vel * 2U);
    tone_start(0, PG_SAW, n, v, 4, 3, 3, 0, sour);
    tone_start(1, PG_SINE, n, (uint8_t)(v * 3U / 4U), 5, 0, 0, 1, sour);
}

static void hit_lead(unsigned type, unsigned vel, unsigned sour)
{
    int n = s_lead_notes[(type - 1U) & 3U];
    uint8_t v = (uint8_t)(vel > 127 ? 200 : vel * 3U / 2U);
    tone_start(0, PG_PULSE, n, v, 5, 0, 4, 0, sour);
    tone_start(1, PG_SQUARE, n, (uint8_t)(v / 3U), 4, 0, 2, 2, sour);
}

static void hit_vox(unsigned type, unsigned sour)
{
    const struct vox_def *d = &vox_defs[(type - 1U) & 3U];
    adpcm_play((uint16_t)(VOX_STAGING + d->off), d->len, sour ? ADPCM_CTL_4K : ADPCM_CTL_8K);
    s_vox_k = (uint8_t)((type - 1U) & 3U);
    s_vox_slow = (uint8_t)(sour != 0);
    s_vox_f = 0;
    s_vox_on = 1;
}

void snd_hit(unsigned type, unsigned vel, unsigned sour)
{
    if (type < 1 || type > 4)
        return;
    snd_seat();
    v_hits++;
    v_last_type = (uint8_t)type;
    v_last_sour = (uint8_t)sour;
    if (v_seat == 2) {
        if (v_vol[2] < 4U)
            return;
        hit_vox(type, sour);
        return;
    }
    if (!v_doc)
        return;
    if (v_seat == 0)
        hit_drum(type, with_vol(0, vel), sour);
    else if (v_seat == 1)
        hit_bass(type, vel, sour);
    else
        hit_lead(type, vel, sour);
}

/* 掛け合いの声だけ止める */
static void own_off(void)
{
    if (v_doc)
        for (unsigned o = 0; o < 6; o += 2)
            pair_halt(s_ob + o);
    s_t[0].on = s_t[1].on = 0;
    for (unsigned i = 0; i < NV; i++)
        s_vvol[i] = 0;
    for (unsigned k = 0; k < 4; k++)
        s_gx_lv[k] = 0;
    s_vox_on = 0;
    adpcm_stop();
}

void snd_all_off(void)
{
    own_off();
    if (v_doc)
        band_off();
}

/* 掛け合いの波形を、この台の曲が読まない頁に重ねる：太鼓（56 頁）は曲の録音の頁（0〜）、音色（24 頁）は曲の太鼓の頁
 * （128〜。太鼓を受け持つ台では録音の頁）。Fabric は ch 0（ch 1 は画面の描く列が使っている） */
static void own_waves(void)
{
    unsigned drum_seat = (v_seat & 3U) == 0;
    uint16_t src = drum_seat ? 0U : PG_SAW << 8, n = drum_seat ? (PG_HAT + 8U) << 8 : WAVE_BYTES - (PG_SAW << 8);
    uint16_t at = drum_seat || (v_band_parts & BAND_DRUM) ? 0U : 0x8000U;
    s_pg = (uint8_t)((uint16_t)(at - src) >> 8);
    fab_to_staging(WAVE_STAGING, wave_image + src, n);
    doc_load_wave(0, at, WAVE_STAGING, n);
}

void snd_parts(void)
{
    s_reseat = 1;
    snd_seat();
}

/* 席（楽器）か受け持つ部が替わったら、声の頭と波形を置き直す（約 20 ms。替わらなければ何もしない） */
void snd_seat(void)
{
    if (!v_doc || (s_seat_now == v_seat && !s_reseat))
        return;
    s_reseat = 0;
    own_off();
    (void)band_seat(v_seat);
    if (s_seat_now != 0xFF) {                   /* 前に重ねた頁を曲の音源の像に戻す */
        band_wave(0x0000, 0x3800);
        band_wave(0x8000, 0x1800);
    }
    s_seat_now = v_seat;
    s_ob = v_band_own;
    own_waves();
}

/* 鳴らしている声のオシレータを読む（約 4 ms ごと）。大きさは山を取って、読むたびに 1/8 と 1 ずつ下げる（8 以下は 0） */
/* 声 i の大きさを、オシレータ o の今の値と書いた音量 vol から測る。vol が 0 なら下げるだけ。止まっていたら 1 */
static inline int meter(unsigned i, unsigned o, unsigned vol)
{
    unsigned lv = v_vlev[i];
    int halted = 0;
    if (!(lv | vol))
        return 0;
    lv = lv > 8U ? lv - (lv >> 3) - 1U : 0U;
    if (vol) {
        if (REG_DOC_CONTROL(o) & DOC_CTL_HALT) {
            halted = 1;                         /* 1 回の音が終わった */
        } else {
            unsigned d = REG_DOC_DATA(o);
            unsigned a = d >= 128U ? d - 128U : 128U - d;
            unsigned l = mulu16((uint16_t)a, (uint16_t)vol) >> 7;
            if (l > lv)
                lv = l > 255U ? 255U : l;
        }
    }
    v_vlev[i] = (uint8_t)lv;
    if (lv > s_vpk[i])
        s_vpk[i] = (uint8_t)lv;
    return halted;
}

static uint8_t s_bnote[4];              /* 曲の声の帯の形を決めたノート */
static uint8_t s_brr;                   /* 曲の声は 1 刻みに 1 つずつ見る（約 16 ms で一回り）。自分の音は 2 刻みに 1 回 */
HOT static void meter_own(void)
{
    if (v_seat & 1U) {                          /* 掛け合いの音色（席 1・3） */
        if (meter(3, s_ob, s_vvol[3]))
            s_vvol[3] = 0;
        if (meter(4, s_ob + 2U, s_vvol[4]))
            s_vvol[4] = 0;
    } else {                                    /* 太鼓（席 0） */
        for (unsigned i = 0; i < 3; i++)
            if (meter(i, s_ob + 2U * i, s_vvol[i]))
                s_vvol[i] = 0;
    }
}

/* 曲の声：形は太鼓の帯か、ノートへずらした音色の帯 */
HOT static void meter_band(void)
{
    static const uint8_t shape[2][4] = {{0, 1, 2, 0x80 | 0}, {0x80 | 1, 0x80 | 0, 0x80 | 0, 0x80 | 3}};
    static uint8_t quiet;                       /* 曲が止まって約 0.8 秒たてば、下がりきっているので見ない */
    if (band_running())
        quiet = 0;
    else if (quiet >= 200U)
        return;
    else
        quiet++;
    unsigned k = s_brr = (uint8_t)((s_brr + 1U) & 3U);
    uint8_t vol, note;
    unsigned o = band_voice(k, &vol, &note);
    (void)meter(NOWN + k, o, vol);
    if (vol && note != s_bnote[k]) {
        uint8_t sh = shape[v_band_own == 0][k];
        s_bnote[k] = note;
        s_vprof[NOWN + k] = (sh & 0x80U) ? vis_tone[sh & 7U] : vis_drum[sh];
        s_vsh[NOWN + k] = (int8_t)((sh & 0x80U) ? note_band(note) : 0);
    }
}

void snd_tick(void)
{
    if (!v_doc)
        return;
    snd_seat();
    tone_tick(0);
    tone_tick(1);
    static uint8_t odd;
    odd ^= 1U;
    if (odd) {                  /* 1 つおきに：曲の刻みと、自分の音の大きさ */
        band_tick();
        meter_band();
    } else {
        meter_own();
        meter_band();
    }
}

void snd_frame(void)
{
    adpcm_update();
    const uint8_t *gain = s_vgain[v_seat & 3U];
    for (unsigned i = 0; i < NV; i++) {         /* 声ごとの見せる高さ：すぐ上げ、止めてから下げる */
        unsigned r = vis_hmap[s_vpk[i]];
        s_vpk[i] = v_vlev[i];
        if (r) {
            r += i < NOWN ? gain[i] : BAND_GAIN;
            if (r > VIS_ROWS)
                r = VIS_ROWS;
            r <<= 2;
        }
        unsigned q = s_vq[i];
        if (r >= q) {
            if (r) {
                q = r;
                s_vhold[i] = VIS_HOLD;
            }
        } else if (s_vhold[i]) {
            s_vhold[i]--;
        } else {
            unsigned f = q >> 4;
            if (f < VIS_FALL_Q)
                f = VIS_FALL_Q;
            q = q > r + f ? q - f : r;
        }
        s_vq[i] = (uint8_t)q;
    }
    for (unsigned k = 0; k < 4; k++) {          /* 聞いたほかの席の音も同じく */
        if (s_gx_hold[k]) {
            s_gx_hold[k]--;
            continue;
        }
        unsigned l = s_gx_lv[k];
        s_gx_lv[k] = (uint16_t)(l > s_gx_dec[k] ? l - s_gx_dec[k] : 0U);
    }
    s_vox_r = 0;
    unsigned m = 0;
    if (s_vox_on) {
        const struct vis_vox *d = &vis_vox_def[s_vox_k];
        unsigned f = s_vox_f >> 1;
        if (f >= d->frames) {
            s_vox_on = 0;
        } else {
            const uint8_t *r = vis_vox + (d->first + f) * VIS_BANDS;
            s_vox_r = r;
            for (unsigned b = 0; b < VIS_BANDS; b++)
                if (r[b] > m)
                    m = r[b];
            s_vox_f = (uint16_t)(s_vox_f + (s_vox_slow ? 1U : 2U));  /* 4 kHz で鳴らすと半分の速さ */
        }
    }
    s_vox_rmax = (uint8_t)m;
    unsigned q = s_vox_q, r4 = m << 2;          /* いちばん高いフレームを止めておき、止まりのあと下げる */
    if (r4 && r4 >= q) {
        q = r4;
        s_vox_hold = VIS_HOLD;
        s_vox_show = s_vox_r;
        s_vox_show_slow = s_vox_slow;
        s_vox_top = (uint8_t)m;
    } else if (s_vox_hold) {
        s_vox_hold--;
    } else {
        unsigned f = q >> 4;
        if (f < VIS_FALL_Q)
            f = VIS_FALL_Q;
        q = q > f ? q - f : 0U;
    }
    s_vox_q = (uint8_t)q;
    q >>= 2;
    v_vox_rows = (uint8_t)(m > q ? m : q);
}

/* 声の切れ端の帯 r（遅く鳴らすと 1 オクターブ下）を att 行下げて out に重ねる（half から 1 つおき） */
static void vox_max(uint8_t *out, const uint8_t *r, unsigned slow, unsigned att, unsigned half)
{
    r += half + (slow ? 2U : 0U);
    uint8_t *o = out + half;
    unsigned n = (slow ? VIS_BANDS - 2U : VIS_BANDS) >> 1;
    do {
        unsigned a = *r;
        if (a > att) {
            a -= att;
            if (a > *o)
                *o = (uint8_t)a;
        }
        o += 2;
        r += 2;
    } while (--n);
}

/* out[b] を h − p[b − sh] まで上げる（b は half から 1 つおき、b − sh が帯の中の所だけ）。68000 で短くなるよう
 * byte の比べだけで回す */
static void band_max(uint8_t *out, const uint8_t *p, int sh, uint8_t h, unsigned half)
{
    int b = (int)half, hi = sh < 0 ? (int)VIS_BANDS - 1 + sh : (int)VIS_BANDS - 1;
    if (b < sh)
        b += (sh - b + 1) & ~1;
    if (b > hi)
        return;
    uint8_t *o = out + b;
    p += b - sh;
    unsigned n = (unsigned)((hi - b) >> 1);
    do {
        uint8_t a = *p;
        if (a < h) {
            uint8_t v = (uint8_t)(h - a);
            if (v > *o)
                *o = v;
        }
        o += 2;
        p += 2;
    } while (n--);
}

unsigned snd_bands(uint8_t *out, unsigned half)
{
    unsigned m = v_vox_rows;
    for (unsigned b = half; b < VIS_BANDS; b += 2)
        out[b] = 0;
    for (unsigned i = 0; i < NV; i++) {
        uint8_t h = (uint8_t)(s_vq[i] >> 2);
        const uint8_t *p = s_vprof[i];
        if (!h || !p)
            continue;
        if (h > m)
            m = h;
        band_max(out, p, s_vsh[i], h, half);
    }
    if (s_vox_r)                                /* 声の切れ端：今のフレームの帯 */
        vox_max(out, s_vox_r, s_vox_slow, 0, half);
    unsigned vq = s_vox_q >> 2;                 /* 止めておいたフレームを下げたもの */
    if (vq && s_vox_show && vq > s_vox_rmax)
        vox_max(out, s_vox_show, s_vox_show_slow, s_vox_top - vq, half);
    return m;
}

unsigned snd_rows(void)
{
    unsigned m = v_vox_rows;
    for (unsigned i = 0; i < NV; i++) {
        unsigned h = s_vq[i] >> 2;
        if (h > m)
            m = h;
    }
    return m;
}

/* ほかの席 ch のノート（種類 1〜4、強さ）を聞いた：その席の楽器の帯の形と高さを置く（鳴らしはしない） */
void snd_rx_note(unsigned ch, unsigned type, unsigned vel)
{
    if (ch >= 4 || type < 1 || type > 4)
        return;
    unsigned h = vis_hmap[vel > 127U ? 255U : vel * 2U] + s_rx_gain[ch];
    h = h > VIS_ROWS + GHOST_DIM ? VIS_ROWS : h > GHOST_DIM ? h - GHOST_DIM : 0U;
    h <<= 4;
    if (h >= s_gx_lv[ch]) {
        s_gx_lv[ch] = (uint16_t)h;
        s_gx_hold[ch] = VIS_HOLD;
        s_gx_prof[ch] = vis_rx[(ch << 2) + type - 1U];
        v_snd_gen++;
    }
}

/* ほかの席の音の帯 half, half＋2, … の高さ（行）と、いちばん高い席。どの席も聞いていなければ 0 を返す */
unsigned snd_ghost(uint8_t *out, uint8_t *who, unsigned half)
{
    unsigned any = 0;
    for (unsigned b = half; b < VIS_BANDS; b += 2)
        out[b] = 0;
    for (unsigned k = 0; k < 4; k++) {
        uint8_t h = (uint8_t)(s_gx_lv[k] >> 4);
        if (!h)
            continue;
        any = 1;
        const uint8_t *p = s_gx_prof[k] + half;
        uint8_t *o = out + half, *w = who + half;
        unsigned n = VIS_BANDS / 2U;
        do {
            uint8_t a = *p;
            if (a < h) {
                uint8_t v = (uint8_t)(h - a);
                if (v > *o) {
                    *o = v;
                    *w = (uint8_t)k;
                }
            }
            o += 2;
            w += 2;
            p += 2;
        } while (--n);
    }
    return any;
}

void snd_init(void)
{
    v_doc = (uint8_t)doc_present();
    if (v_doc) {
        doc_set_oscillators(16);
        band_init(v_seat);              /* 声を止め、波形 RAM の全部に曲の音源の像を入れる */
        s_ob = v_band_own;              /* 決闘から鳴ったままの曲の声を、own_off が止めないように */
        snd_seat();
    }
    fab_to_staging(VOX_STAGING, vox_data, VOX_BYTES);
    adpcm_init(ADPCM_CH);
}
