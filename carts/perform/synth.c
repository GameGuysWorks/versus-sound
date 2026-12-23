/* synth.c：PERFORM の音。DOC（ES5503）の 16 オシレータを部と太鼓に分け、68000 が包絡・音程・粒を回す。
 *
 * オシレータ o は DOC の出力のチャンネル CA o に置く（偶数 L、奇数 R。1 つの CA に 1 つ。止めたオシレータも
 * 自分の CA にいるので、鳴っているオシレータと CA を分け合わない。guarantees.md §03 の 16）。
 *   0・1 キック（組）  2・3 スネア・クラップ・ブレイク（組）  4・5 パーカッションとハット（1 つずつ）
 *   6・7 BASS（組）  8・9 LEAD（組か 2 声）  10〜13 PAD（4 声か組 2 つ）  14・15 TEX（組か粒 2 つ）
 * 組は同じ音を L と R で鳴らし、音量の差で定位を決める（中央も置ける）。
 *
 * DOC の窓は MOVE.B の 1 回の読み書きだけで触る（値は前に書いた値を覚えておき、読んで書き直さない）。制御は
 * 周波数・音量・番地・大きさの後に書く。頭から鳴らし直すときは、H を立て、1 走査より長く待ち、1 回のモードで
 * 下ろす（止まっていたオシレータは頭から始まる）。繰り返しの音の位相もそろえるときは、さらに 1 走査待って
 * 繰り返しのモードにする（ES5503.md）。その間は割込みを止める（短い。約 50 µs）。
 * 時間は main.c がラスタで数えて synth_fast（約 0.5 ms）と synth_tick（約 4 ms）を呼ぶ。値はすべて [P]。
 */
#include <stdint.h>

#include "bios.h"
#include "doc.h"
#include "fabric.h"
#include "fc85.h"
#include "midi.h"
#include "perform.h"

#define SZ(t, r) ((uint8_t)(((t) << 3) | (r)))
#define CTL(mode, o) ((uint8_t)((mode) | ((unsigned)(o) << DOC_CTL_CA_SH)))
#define ENV_OFF ((uint16_t)ATT_MAX << 8)

enum { ST_OFF, ST_ATK, ST_DEC, ST_SUS, ST_REL };

/* Staging RAM の byte 番地。SYNTH_GUEST（対戦のソフトの中。carts/versus/band.c）は、画面の描く列と声の ADPCM の間を借りる */
#ifdef SYNTH_GUEST
enum { STG_CHUNK = 0x0000, STG_BUILD = 0x4000, STG_MORPH = 0x7000 };
#else
enum { STG_REC0 = 0x0000, STG_REC1 = 0x2000, STG_RENDER = 0x4000, STG_BUILD = 0x6000, STG_MORPH = 0xF000 };
#endif
#ifdef SYNTH_GUEST
#define TICKED __attribute__((section(".data.hot"), noinline))   /* 刻みの関数は Main RAM に（carts/versus/vs.h の HOT） */
#else
#define TICKED
#endif
#define STG_PTR(a) ((uint8_t *)(STAGING + (uint32_t)(a)))

/* 部の CC（README.md §04） */
enum {
    CC_MOD = 1, CC_GLIDE_T = 5, CC_DATA = 6, CC_LEVEL = 7, CC_PAN = 10, CC_EXPR = 11,
    CC_BRANGE = 20, CC_DETUNE = 21,
    CC_HOLD = 64, CC_GLIDE_SW = 65,
    CC_SERIES = 70, CC_WENV = 71, CC_REL = 72, CC_ATK = 73, CC_MORPH = 74, CC_DEC = 75, CC_VRATE = 76,
    CC_VDEPTH = 77, CC_SUS = 79,
    CC_CRATE = 80, CC_CBITS = 81, CC_RPITCH = 82, CC_RLEVEL = 83, CC_RPOS = 84, CC_DUCK = 85,
    CC_PEAMT = 86, CC_PETIME = 87,
    CC_RPN_L = 100, CC_RPN_M = 101,
    CC_REC0 = 102, CC_REC1 = 103, CC_GSRC = 104, CC_GSTART = 105, CC_GLEN = 106, CC_GPOS = 107,
    CC_GSIZE = 108, CC_GDENS = 109, CC_GDUR = 110, CC_SCAN = 111, CC_SPEED = 112,
    CC_SOUND_OFF = 120, CC_RESET = 121, CC_NOTES_OFF = 123,
};
/* 太鼓（ch 10）の CC：音程 20〜24、減衰 25〜29、音量 30〜34、808 の歪み 37、定位 40・41、PERC と HAT の左右 42 */
enum { DC_TUNE = 20, DC_DEC = 25, DC_LVL = 30, DC_DRIVE = 37, DC_PAN_K = 40, DC_PAN_S = 41, DC_SWAP = 42 };
/* 太鼓の組（CC の並び）：KICK、SNARE、PERC、HAT、BREAK。減衰の 29 は OH */
enum { DG_KICK, DG_SNARE, DG_PERC, DG_HAT, DG_BREAK };
/* 操作（ch 16）の CC */
enum { XC_MASTER = 7, XC_DUCK_DEPTH = 20, XC_DUCK_REL = 21, XC_DUCK_KICK = 22, XC_REC_TH = 23, XC_REC_RATE = 24 };
/* MIDI のチャンネル（0 から） */
enum { CH_BASS = 0, CH_LEAD = 1, CH_PAD = 2, CH_TEX = 3, CH_DRUM = 9, CH_KICK = 10, CH_SNARE = 11, CH_PERC = 12,
       CH_HAT = 13, CH_CTRL = 15 };

/* ------------------------------------------------------------------ 音色 */

/* 波形の取り方 */
enum {
    W_MORPH,   /* 細かい列（ROM）の 1 つを部のモーフの頁に写す。CC 74 で滑らかに動く */
    W_COARSE,  /* 波形 RAM の粗い列。包絡で頁を進める（CC 71） */
    W_FIXED,   /* 決まった表（s_fixed） */
    W_GRAIN,   /* 粒（TEX）。源の領域から窓を選び、重ねて鳴らす */
    W_LOOP,    /* 源の窓を繰り返す（TEX。ノートごとに頭から＝スタッター） */
    W_SCAN,    /* 波形 RAM のどこでも 256 byte の窓（TEX。CC 111・112） */
};
enum { F_DUO = 1, F_UNI = 2, F_RESET = 4, F_GLIDE = 8 };

struct patch {
    char name[10];
    uint8_t wave, src;
    uint8_t morph, wenv;
    uint8_t atk, dec, sus, rel;
    uint8_t det, glide;
    uint8_t pe_amt, pe_time;
    uint8_t flags;
    int8_t oct;            /* 半音 */
};

/* 粗い列（頁と数） */
enum { CS_ANALOG, CS_PULSE, CS_FM, CS_BASIC, CS_SYNC, CS_GLYPH, CS_CODE, NCS };
static const uint8_t s_cs_page[NCS] = {PG_C_ANALOG, PG_C_PULSE, PG_C_FM, PG_C_BASIC, PG_C_SYNC, PG_C_GLYPH, PG_C_CODE};
static const uint8_t s_cs_n[NCS] = {PGN_C_ANALOG, PGN_C_PULSE, PGN_C_FM, PGN_C_BASIC, PGN_C_SYNC, PGN_C_GLYPH,
                                    PGN_C_CODE};

/* 決まった表 */
enum { FX_SINE, FX_NOISE, FX_METAL, FX_COW, FX_TRI };
struct fixed {
    uint8_t page, size;
    uint16_t base;         /* ノート 60 の FC */
};
static const struct fixed s_fixed[] = {
    [FX_SINE] = {PG_C_BASIC, SZ(0, 2), FC_C4},
    [FX_NOISE] = {PG_NOISE, SZ(2, 7), FCN_NOISE >> 2},
    [FX_METAL] = {PG_METAL, SZ(3, 7), FCN_METAL >> 3},
    [FX_COW] = {PG_COWBELL, SZ(0, 2), FC_C4},
    [FX_TRI] = {PG_C_BASIC + 2, SZ(0, 2), FC_C4},
};

/* TEX の源（8 KiB ずつ） */
enum { SRC_REC0, SRC_REC1, SRC_FOLEY, SRC_BREAK, NSRC };
static const uint8_t s_src_page[NSRC] = {PG_REC0, PG_REC1, PG_FOLEY, PG_BREAK};
static uint16_t s_src_fcn[NSRC] = {FCN_REC, FCN_REC, FCN_FOLEY, FCN_BREAK};

/*                    名前        波形      源           morph wenv atk dec sus rel det glide pe   pet  flags        oct */
static const struct patch s_bass[] = {
    {"SUB      ", W_FIXED, FX_SINE, 0, 0, 0, 70, 110, 22, 0, 24, 0, 0, F_GLIDE, 0},
    {"SAW BASS ", W_MORPH, SER_ANALOG, 80, 0, 0, 60, 90, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"SQR BASS ", W_MORPH, SER_PULSE, 0, 0, 0, 60, 95, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"SUB 808  ", W_FIXED, FX_SINE, 0, 0, 0, 92, 0, 60, 0, 40, 18, 22, F_GLIDE | F_RESET, 0},
    {"ACID     ", W_COARSE, CS_ANALOG, 16, 100, 0, 52, 60, 18, 0, 22, 0, 0, F_GLIDE, 0},
    {"FM BASS  ", W_MORPH, SER_FM, 44, 0, 0, 58, 80, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"REESE    ", W_MORPH, SER_ANALOG, 110, 0, 0, 80, 120, 30, 44, 30, 0, 0, F_GLIDE, 0},
    {"FOLD BASS", W_MORPH, SER_FOLD, 30, 0, 0, 60, 90, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"PULSE SWP", W_COARSE, CS_PULSE, 0, 90, 0, 60, 80, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"GLYPH BAS", W_COARSE, CS_GLYPH, 0, 0, 0, 60, 90, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"CODE BASS", W_COARSE, CS_CODE, 32, 0, 0, 60, 90, 20, 0, 20, 0, 0, F_GLIDE, 0},
    {"FM PLUCK ", W_COARSE, CS_FM, 0, 110, 0, 50, 30, 20, 0, 16, 7, 10, F_GLIDE, 0},
    {"IMAGE BAS", W_MORPH, SER_IMAGE, 20, 0, 0, 60, 90, 20, 0, 20, 0, 0, F_GLIDE, 0},
};
static const struct patch s_lead[] = {
    {"SQUARE   ", W_MORPH, SER_BASIC, 94, 0, 0, 70, 100, 40, 6, 24, 0, 0, F_GLIDE, 0},
    {"SAW LEAD ", W_MORPH, SER_ANALOG, 120, 0, 0, 70, 100, 40, 10, 24, 0, 0, F_GLIDE, 0},
    {"SYNC LEAD", W_MORPH, SER_SYNC, 60, 0, 0, 70, 100, 40, 4, 24, 0, 0, F_GLIDE, 0},
    {"BELL     ", W_MORPH, SER_FM, 70, 0, 0, 82, 0, 70, 0, 0, 0, 0, F_RESET, 0},
    {"VOX      ", W_MORPH, SER_VOX, 30, 0, 30, 70, 110, 50, 8, 30, 0, 0, F_GLIDE, 0},
    {"ARP PULSE", W_MORPH, SER_PULSE, 70, 0, 0, 50, 40, 30, 0, 0, 0, 0, F_RESET, 0},
    {"DUO SAW  ", W_MORPH, SER_ANALOG, 100, 0, 0, 70, 100, 40, 16, 0, 0, 0, F_DUO, 0},
    {"HOLLOW   ", W_MORPH, SER_BASIC, 32, 0, 10, 70, 110, 50, 6, 20, 0, 0, F_GLIDE, 0},
    {"SYNC SWP ", W_COARSE, CS_SYNC, 0, 110, 0, 66, 70, 40, 6, 20, 0, 0, F_GLIDE, 0},
    {"FOLD LEAD", W_MORPH, SER_FOLD, 80, 0, 0, 70, 100, 40, 6, 24, 0, 0, F_GLIDE, 0},
    {"GLYPH LD ", W_COARSE, CS_GLYPH, 64, 0, 0, 70, 100, 40, 6, 24, 0, 0, F_GLIDE, 0},
    {"CODE LEAD", W_COARSE, CS_CODE, 96, 0, 0, 70, 100, 40, 6, 24, 0, 0, F_GLIDE, 0},
    {"FM BELLS ", W_MORPH, SER_FM, 110, 0, 0, 86, 0, 80, 0, 0, 0, 0, F_DUO | F_RESET, 12},
    {"IMAGE LD ", W_MORPH, SER_IMAGE, 40, 0, 0, 70, 100, 40, 6, 24, 0, 0, F_GLIDE, 0},
};
static const struct patch s_pad[] = {
    {"STRINGS  ", W_MORPH, SER_ANALOG, 70, 0, 70, 80, 120, 84, 24, 0, 0, 0, F_UNI, 0},
    {"HOLLOW   ", W_MORPH, SER_BASIC, 50, 0, 60, 80, 120, 76, 10, 0, 0, 0, 0, 0},
    {"VOX PAD  ", W_MORPH, SER_VOX, 60, 0, 80, 80, 120, 84, 14, 0, 0, 0, 0, 0},
    {"GLASS    ", W_MORPH, SER_FM, 50, 0, 20, 88, 70, 80, 8, 0, 0, 0, 0, 0},
    {"WARM     ", W_MORPH, SER_ANALOG, 30, 0, 60, 80, 120, 80, 12, 0, 0, 0, F_UNI, 0},
    {"GLYPH PAD", W_COARSE, CS_GLYPH, 32, 0, 50, 80, 110, 80, 10, 0, 0, 0, 0, 0},
    {"FOLD PAD ", W_MORPH, SER_FOLD, 40, 0, 60, 80, 120, 80, 12, 0, 0, 0, 0, 0},
    {"CHOIR    ", W_MORPH, SER_VOX, 100, 0, 76, 80, 120, 86, 18, 0, 0, 0, F_UNI, 0},
    {"SWEEP    ", W_COARSE, CS_ANALOG, 0, 127, 70, 100, 100, 86, 12, 0, 0, 0, 0, 0},
    {"CODE PAD ", W_COARSE, CS_CODE, 64, 0, 50, 80, 110, 80, 10, 0, 0, 0, 0, 0},
    {"PULSE PAD", W_MORPH, SER_PULSE, 40, 0, 60, 80, 120, 80, 16, 0, 0, 0, F_UNI, 0},
    {"IMAGE PAD", W_MORPH, SER_IMAGE, 100, 0, 60, 80, 120, 80, 10, 0, 0, 0, 0, 0},
};
static const struct patch s_tex[] = {
    {"NOISE WSH", W_FIXED, FX_NOISE, 0, 0, 80, 80, 110, 90, 0, 0, 0, 0, 0, 0},
    {"BOWL GRN ", W_GRAIN, SRC_REC0, 0, 0, 40, 80, 120, 90, 0, 0, 0, 0, 0, 0},
    {"STONE GRN", W_GRAIN, SRC_REC1, 0, 0, 40, 80, 120, 90, 0, 0, 0, 0, 0, 0},
    {"FOLEY GRN", W_GRAIN, SRC_FOLEY, 0, 0, 40, 80, 120, 90, 0, 0, 0, 0, 0, 0},
    {"BREAK GRN", W_GRAIN, SRC_BREAK, 0, 0, 30, 80, 120, 80, 0, 0, 0, 0, 0, 0},
    {"STUTTER  ", W_LOOP, SRC_BREAK, 0, 0, 0, 70, 127, 30, 0, 0, 0, 0, F_RESET, 0},
    {"DATA SCAN", W_SCAN, 0, 0, 0, 10, 80, 110, 60, 0, 0, 0, 0, 0, 0},
    {"METAL DRN", W_FIXED, FX_METAL, 0, 0, 70, 80, 110, 90, 0, 0, 0, 0, 0, -12},
    {"GLYPH DRN", W_COARSE, CS_GLYPH, 96, 0, 70, 80, 110, 90, 20, 0, 0, 0, 0, 0},
    {"REC LOOP ", W_LOOP, SRC_REC0, 0, 0, 0, 70, 127, 40, 0, 0, 0, 0, F_RESET, 0},
    {"FOLEY LP ", W_LOOP, SRC_FOLEY, 0, 0, 0, 70, 127, 40, 0, 0, 0, 0, F_RESET, 0},
};

static const struct patch *const s_patches[4] = {s_bass, s_lead, s_pad, s_tex};
static const uint8_t s_npatch[4] = {sizeof s_bass / sizeof s_bass[0], sizeof s_lead / sizeof s_lead[0],
                                    sizeof s_pad / sizeof s_pad[0], sizeof s_tex / sizeof s_tex[0]};

/* ------------------------------------------------------------------ 太鼓 */

enum {
    DK_NONE, DK_KICK, DK_808, DK_SNARE, DK_SNARE2, DK_CLAP, DK_RIM, DK_TOM, DK_COW, DK_CLAVE,
    DK_CH, DK_PH, DK_OH, DK_CRASH, DK_RIDE, DK_TAMB, DK_SHAKE, DK_SLICE, DK_SLOOP, DK_BREAK, NDK
};
enum { DS_KICK, DS_SNARE, DS_PERC, DS_HAT };

struct dkind {
    uint8_t slot, group, page, size, mode, padi;
    uint8_t dec_cc;        /* 減衰を読む CC（0 なら dec_def） */
    uint8_t dec_def;
    int8_t semi;
    uint16_t base;         /* そのままの高さの FC */
};
#define ONE DOC_CTL_ONESHOT
#define FREE DOC_CTL_FREE
static const struct dkind s_dk[NDK] = {
    [DK_KICK] = {DS_KICK, DG_KICK, PG_KICK, SZ(4, 7), ONE, PADI_KICK, DC_DEC + 0, 0, 0, FCN_KICK >> 4},
    [DK_808] = {DS_KICK, DG_KICK, PG_C_BASIC, SZ(0, 2), FREE, PADI_SUB, DC_DEC + 0, 0, 0, FC_C4},
    [DK_SNARE] = {DS_SNARE, DG_SNARE, PG_SNARE, SZ(4, 7), ONE, PADI_SNARE, DC_DEC + 1, 0, 0, FCN_SNARE >> 4},
    [DK_SNARE2] = {DS_SNARE, DG_SNARE, PG_SNARE, SZ(4, 7), ONE, PADI_SNARE, DC_DEC + 1, 0, 4, FCN_SNARE >> 4},
    [DK_CLAP] = {DS_SNARE, DG_SNARE, PG_CLAP, SZ(3, 7), ONE, PADI_CLAP, DC_DEC + 1, 0, 0, FCN_CLAP >> 3},
    [DK_RIM] = {DS_PERC, DG_PERC, PG_RIM, SZ(2, 7), ONE, PADI_PERC, DC_DEC + 2, 0, 0, FCN_RIM >> 2},
    [DK_TOM] = {DS_PERC, DG_PERC, PG_KICK, SZ(4, 7), ONE, PADI_PERC, DC_DEC + 2, 0, 12, FCN_KICK >> 4},
    [DK_COW] = {DS_PERC, DG_PERC, PG_COWBELL, SZ(0, 2), FREE, PADI_PERC, 0, 52, 0, FC_C4},
    [DK_CLAVE] = {DS_PERC, DG_PERC, PG_RIM, SZ(2, 7), ONE, PADI_PERC, DC_DEC + 2, 0, 7, FCN_RIM >> 2},
    [DK_CH] = {DS_HAT, DG_HAT, PG_METAL, SZ(3, 7), FREE, PADI_CH, DC_DEC + 3, 0, 0, FCN_METAL >> 3},
    [DK_PH] = {DS_HAT, DG_HAT, PG_METAL, SZ(3, 7), FREE, PADI_CH, 0, 30, -2, FCN_METAL >> 3},
    [DK_OH] = {DS_HAT, DG_HAT, PG_METAL, SZ(3, 7), FREE, PADI_OH, DC_DEC + 4, 0, 0, FCN_METAL >> 3},
    [DK_CRASH] = {DS_HAT, DG_HAT, PG_NOISE, SZ(2, 7), FREE, PADI_OH, 0, 98, -5, FCN_NOISE >> 2},
    [DK_RIDE] = {DS_HAT, DG_HAT, PG_METAL, SZ(3, 7), FREE, PADI_OH, 0, 94, -7, FCN_METAL >> 3},
    [DK_TAMB] = {DS_HAT, DG_HAT, PG_NOISE, SZ(2, 7), FREE, PADI_CH, 0, 48, 0, FCN_NOISE >> 2},
    [DK_SHAKE] = {DS_HAT, DG_HAT, PG_NOISE, SZ(2, 7), FREE, PADI_CH, 0, 34, -3, FCN_NOISE >> 2},
    [DK_SLICE] = {DS_SNARE, DG_BREAK, PG_BREAK, SZ(2, 7), ONE, PADI_BREAK, DC_DEC + 1, 0, 0, FCN_BREAK >> 2},
    [DK_SLOOP] = {DS_SNARE, DG_BREAK, PG_BREAK, SZ(2, 7), FREE, PADI_BREAK, DC_DEC + 1, 0, 0, FCN_BREAK >> 2},
    [DK_BREAK] = {DS_SNARE, DG_BREAK, PG_BREAK, SZ(5, 7), ONE, PADI_BREAK, DC_DEC + 1, 0, 0, FCN_BREAK >> 5},
};

/* ch 10 のノート → 太鼓（GM の並びに寄せる）。60〜67 はブレイクの 16 分 8 つ、68 は 2 拍、72〜79 は切れ端の繰り返し、\n * 71 はクラベス */
static uint8_t drum_of_note(uint8_t n, uint8_t *slice)
{
    *slice = 0;
    if (n >= 60 && n <= 67) {
        *slice = (uint8_t)(n - 60);
        return DK_SLICE;
    }
    if (n >= 72 && n <= 79) {
        *slice = (uint8_t)(n - 72);
        return DK_SLOOP;
    }
    switch (n) {
    case 35: return DK_808;
    case 36: return DK_KICK;
    case 37: return DK_RIM;
    case 38: return DK_SNARE;
    case 39: return DK_CLAP;
    case 40: return DK_SNARE2;
    case 41: case 43: case 45: case 47: case 48: case 50: return DK_TOM;
    case 42: return DK_CH;
    case 44: return DK_PH;
    case 46: return DK_OH;
    case 49: case 57: return DK_CRASH;
    case 51: case 59: return DK_RIDE;
    case 54: return DK_TAMB;
    case 56: return DK_COW;
    case 68: return DK_BREAK;
    case 70: case 69: return DK_SHAKE;
    case 71: return DK_CLAVE;               /* GM の 75 は切れ端の繰り返しと重なるので 71 に */
    default: return DK_NONE;
    }
}

/* タムの音程（キックの音を上げる）：41 低い〜50 高い */
static int8_t tom_semi(uint8_t n)
{
    switch (n) {
    case 41: return 7;
    case 43: return 10;
    case 45: return 13;
    case 47: return 16;
    case 48: return 19;
    default: return 22;
    }
}

/* ------------------------------------------------------------------ 状態 */

struct voice {
    uint8_t part;          /* 持ち主の部（0xFF は使わない・組の右側） */
    uint8_t n;             /* オシレータの数（1 か 2） */
    uint8_t ch, note;
    uint8_t stage, gate, held;
    uint8_t mode;          /* DOC のモード（FREE・ONESHOT） */
    uint8_t ptr, size;
    uint8_t vel_att, rnd_att, xatt;
    uint8_t pan_l, pan_r;
    uint8_t sus;
    uint8_t kind;          /* 太鼓の種類か 0 */
    uint8_t wbase, wn;     /* 粗い列の頁と数 */
    uint8_t wcc;           /* 頁を決めたときの CC 74（0xFF は決め直す） */
    uint16_t amp, env;
    uint16_t atk, dec, rel;
    uint16_t base;         /* 音程 0 の FC */
    int16_t pitch, target; /* 1/64 半音（音程 0 からの差。グライドする） */
    int16_t rnd_pitch, det;
    uint16_t pe_pos, pe_speed;
    int16_t pe_depth;
    uint16_t wenv;         /* 波形の包絡（65535 → 0） */
    uint16_t age;
    uint16_t gt, glen, ginc; /* 粒の包絡 */
    int16_t lastp;         /* 前に FC を書いた音程（同じなら FC を計算しない） */
};

struct part {
    const struct patch *pp;
    uint8_t prog;
    uint8_t cc[128];
    uint8_t nv;
    uint8_t v[4];
    uint8_t stack[8], ns;  /* 押している鍵（1 声の部） */
    uint8_t mono;
    uint8_t att, pan_l, pan_r;
    uint16_t lfo;
    int16_t last_pitch;    /* グライドの元 */
    uint8_t have_last;
    /* モーフの頁（BASS・LEAD・PAD） */
    uint8_t mpage, mcur, mser, mpos, mbits, mrate, mwait, mvalid;
};

static uint8_t s_doc;
static uint16_t s_fc[NOSC];
static uint8_t s_vol[NOSC], s_ptr[NOSC], s_siz[NOSC], s_ctl[NOSC];
static struct voice s_v[NOSC];
static struct part s_p[NPART];
static int16_t s_bend[16];
static uint8_t s_brange[16];
static int16_t s_boff[16];             /* ベンドの量（1/64 半音）。ベンドか幅が変わったときに計算する */
static int16_t s_vib[8];               /* 部のビブラート（1/64 半音） */
static uint8_t s_patt[8], s_pduck[8];  /* 部の減衰と、ダックの減衰（部の番号 & 7） */
static struct part *const s_pp[NPART] = {&s_p[0], &s_p[1], &s_p[2], &s_p[3], &s_p[4]};
static uint8_t s_rpn[16][2];
static uint8_t s_xcc[128];             /* ch 16 の CC */
static uint8_t s_master_att;
static uint16_t s_duck, s_duck_target; /* 8.8 の減衰 */
static uint16_t s_age;
static uint16_t s_rng = 0xACE1;
static uint8_t s_perc_osc = 4, s_hat_osc = 5;
static uint8_t s_slice_cur;

/* 粒 */
static struct {
    uint8_t on, note, vel_att;
    uint16_t cnt;
    uint8_t next;
    int16_t scan;          /* 位置の動き（byte） */
} s_gr;

static void tex_grain_off(void);

#ifndef SYNTH_GUEST
/* 録音と、源の写し（REC0・REC1） */
volatile uint8_t g_rec_on, g_rec_done, g_rec_th, g_rec_step = REC_LINES, g_rec_peak;
volatile uint16_t g_rec_left, g_rec_wait, g_rec_cmp;
static uint8_t *s_rec_base;            /* 録っている先の頭（画面の針のため） */
static uint16_t s_rec_total;
uint8_t g_rec_slot;
static uint8_t s_slot_lines[2] = {REC_LINES, REC_LINES};
static uint8_t s_render_want[2];       /* 写し直す（録った・崩す CC が変わった） */
static uint8_t s_render_slot = 0xFF;   /* 写している源 */
static uint16_t s_render_pos;
static uint8_t s_render_dma;           /* Fabric の ch 1 で運んでいる */
static uint8_t s_crush_rate[2], s_crush_bits[2]; /* 写したときの崩し */
#endif

static uint8_t s_morph_busy = 0xFF;    /* Fabric の ch 0 で運んでいる部 */
static uint8_t s_morph_rr;
static uint16_t s_fast_mask;           /* 細かい刻みで音程を動かす声（bit i） */
static uint8_t s_bg = 1;               /* 背景の仕事があるかもしれない */
static uint8_t s_morph_waiting;
static uint8_t s_vol_dirty = 0x1F;     /* 部の音量・定位・ダックが変わった部（bit p）：その部の声の音量を計算し直す */
static uint16_t s_bend_dirty;          /* ベンドが変わったチャンネル（bit ch） */
static uint8_t s_vib_on;               /* ビブラートが動いている部（bit p） */
static uint16_t s_grain_live;          /* 鳴っている粒の声（bit i） */

#define NO_PITCH ((int16_t)0x7FFF)

/* ------------------------------------------------------------------ 小さな道具 */

/* 16 bit × 16 bit → 32 bit（MULU.W・MULS.W。GCC が __mulsi3 を呼ばないよう、命令を決めて書く） */
static inline uint32_t mulu16(uint16_t a, uint16_t b)
{
    uint32_t r = a;
    __asm__("mulu.w %1,%0" : "+d"(r) : "d"(b) : "cc");
    return r;
}

static inline int32_t muls16(int16_t a, int16_t b)
{
    int32_t r = a;
    __asm__("muls.w %1,%0" : "+d"(r) : "d"(b) : "cc");
    return r;
}

static inline uint16_t divu16(uint32_t num, uint16_t den)
{
    uint32_t r = num;
    __asm__("divu.w %1,%0" : "+d"(r) : "d"(den) : "cc");
    return (uint16_t)r;                    /* 商が 16 bit に入るときだけ使う */
}

static uint16_t rnd16(void)
{
    uint16_t x = s_rng;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    s_rng = x;
    return x;
}

/* -r〜r の乱数 */
static int16_t rnd_pm(uint16_t r)
{
    if (r == 0)
        return 0;
    return (int16_t)((mulu16(rnd16(), (uint16_t)(2 * r + 1)) >> 16) - r);
}

static inline uint8_t att_clip(unsigned a)
{
    return a > ATT_MAX ? ATT_MAX : (uint8_t)a;
}

/* 1/64 半音の差 off で、音程 0 の FC が base の音の FC（768 で 1 オクターブ） */
static uint16_t fc_of(uint16_t base, int16_t off)
{
    int32_t o = (int32_t)off + 768L * 16;
    if (o < 0)
        o = 0;
    uint16_t q = divu16((uint32_t)o, 768);
    uint16_t r = (uint16_t)((uint32_t)o - mulu16(q, 768));
    uint32_t m = mulu16(base, exp2_tab[r]);  /* base×2^(r/768)×2^15 */
    int sh = 31 - (int)q;                    /* 2^(q−16) を掛けて 2^15 で割る */
    if (sh > 0) {
        if (sh >= 32)
            return 1;
        m >>= sh;
    } else if (sh < 0) {
        if (m > (0xFFFFUL >> -sh))
            return 0xFFFF;
        m <<= -sh;
    }
    if (m < 1)
        m = 1;
    if (m > 0xFFFF)
        m = 0xFFFF;
    return (uint16_t)m;
}

/* ------------------------------------------------------------------ DOC */

static inline void o_fc(unsigned o, uint16_t fc)
{
    if (s_fc[o] == fc)
        return;
    s_fc[o] = fc;
    REG_DOC_FREQ_LO(o) = (uint8_t)fc;
    REG_DOC_FREQ_HI(o) = (uint8_t)(fc >> 8);
}

static inline void o_vol(unsigned o, uint8_t v)
{
    if (s_vol[o] == v)
        return;
    s_vol[o] = v;
    REG_DOC_VOLUME(o) = v;
}

static void o_wave(unsigned o, uint8_t ptr, uint8_t size)
{
    if (s_ptr[o] != ptr) {
        s_ptr[o] = ptr;
        REG_DOC_POINTER(o) = ptr;
    }
    if (s_siz[o] != size) {
        s_siz[o] = size;
        REG_DOC_SIZE(o) = size;
    }
}

static void o_ctl(unsigned o, uint8_t c)
{
    s_ctl[o] = c;
    REG_DOC_CONTROL(o) = c;
}

/* 制御を MOVE.B で 1 回読む（GCC が BTST・TST にしないよう、命令を決めて書く。DR-030） */
static inline uint8_t o_read_ctl(unsigned o)
{
    uint8_t v;
    __asm__ volatile("move.b %1,%0" : "=d"(v) : "m"(REG_DOC_CONTROL(o)));
    return v;
}

#if defined(SYNTH_GUEST) || defined(SYNTH_SMALL)
/* 前のプログラムから鳴ったまま受け取った声（bit k がオシレータ 6＋k。carts/prog.h）。音源がその声を使うと s_fc に音程が入る */
#define HOLD_OSC 6U
static uint8_t s_hold;
static uint16_t s_hold_t;
SIZED static int held(unsigned o)
{
    o -= HOLD_OSC;
    return o < 8U && ((s_hold >> o) & 1U) && s_fc[HOLD_OSC + o] == 0xFFFF;
}
#define HELD(o) (s_hold && held(o))

SIZED void synth_hold_give(volatile uint8_t *p)
{
    for (unsigned o = HOLD_OSC; o < HOLD_OSC + 8U; o++) {
        *p++ = (s_ctl[o] & (DOC_CTL_HALT | DOC_CTL_SWAP)) == DOC_CTL_FREE ? s_vol[o] : 0;    /* 繰り返して鳴る声だけ */
        *p++ = s_ctl[o];
    }
}

SIZED void synth_hold_take(const volatile uint8_t *p)
{
    for (unsigned k = 0; k < 8U; k++, p += 2)
        if (p[0]) {
            s_hold = (uint8_t)(s_hold | (1U << k));
            s_vol[HOLD_OSC + k] = p[0];
        }
}
#else
#define HELD(o) 0
#endif

static void o_halt(unsigned o)
{
    o_vol(o, 0);
    o_ctl(o, CTL(DOC_CTL_HALT | DOC_CTL_FREE, o));
}

/* 組（n 個）の制御をそろえて書く。L と R の間に割込みが入って位相がずれないよう、この 2 回の書込みの間
 * だけ割込みを止める（約 10 µs） */
static void o_ctl_n(unsigned o, unsigned n, uint8_t mode)
{
    uint16_t sr = fc85_irq_disable();
    for (unsigned k = 0; k < n; k++)
        o_ctl(o + k, CTL(mode, o + k));
    fc85_irq_restore(sr);
}

/* オシレータ o〜o+n−1 を頭から鳴らす（mode は FREE か ONESHOT）。周波数・音量・番地は先に書いておく。
 * 止める → 1 走査待つ → 1 回のモードで動かす（位相が 0 から）→ FREE なら 1 走査待って繰り返しへ。
 * 走査の待ちの間は割込みを止めない（MIDI の ACIA は 320 µs ごとに読まないと byte を落とす） */
static void o_restart(unsigned o, unsigned n, uint8_t mode)
{
    o_ctl_n(o, n, DOC_CTL_HALT | DOC_CTL_ONESHOT);
    perf_scan_wait();
    o_ctl_n(o, n, DOC_CTL_ONESHOT);
    if (mode == DOC_CTL_FREE) {
        perf_scan_wait();
        o_ctl_n(o, n, DOC_CTL_FREE);
    }
}

/* 止まっていれば（1 回のモードが終わったなど）鳴らし、鳴っていればそのまま */
static void o_go(unsigned o, uint8_t mode)
{
    uint8_t want = CTL(mode, o);
    uint8_t now = o_read_ctl(o);
    if (now != want)
        o_ctl(o, want);
}

int synth_doc(void)
{
    return s_doc;
}

/* ------------------------------------------------------------------ 部の値 */

/* ベンドの量：±8192 × 幅（半音）÷ 128 ＝ 1/64 半音 */
static void bend_update(unsigned ch)
{
    s_boff[ch] = (int16_t)(muls16(s_bend[ch], (int16_t)s_brange[ch]) >> 7);
    s_bend_dirty = (uint16_t)(s_bend_dirty | (1U << ch));
}

static void part_levels(unsigned p)
{
    struct part *P = &s_p[p];
    P->att = att_clip((unsigned)cc2att[P->cc[CC_LEVEL]] + cc2att[P->cc[CC_EXPR]] + s_master_att);
    P->pan_l = pan_att_l[P->cc[CC_PAN]];
    P->pan_r = pan_att_r[P->cc[CC_PAN]];
    s_patt[p] = P->att;
}

static void voice_pan(struct voice *v)
{
    const struct part *P = &s_p[v->part];
    v->pan_l = P->pan_l;
    v->pan_r = P->pan_r;
}

static const uint8_t s_cc_default[128] = {
    [CC_LEVEL] = 100, [CC_PAN] = 64, [CC_EXPR] = 127, [CC_BRANGE] = 2, [CC_VRATE] = 70, [CC_DUCK] = 127,
    [CC_CBITS] = 127, [CC_GSTART] = 0, [CC_GLEN] = 127, [CC_GPOS] = 0, [CC_GSIZE] = 40, [CC_GDENS] = 70,
    [CC_GDUR] = 70, [CC_SPEED] = 64, [CC_SCAN] = 64,
};

SIZED static void part_reset_cc(unsigned p)
{
    struct part *P = &s_p[p];
    for (unsigned i = 0; i < 128; i++)
        P->cc[i] = s_cc_default[i];
    if (p == PT_DRUM) {
        for (unsigned i = 0; i < 5; i++) {
            P->cc[DC_TUNE + i] = 64;
            P->cc[DC_LVL + i] = 110;
        }
        P->cc[DC_DEC + 0] = 92;
        P->cc[DC_DEC + 1] = 116;
        P->cc[DC_DEC + 2] = 116;
        P->cc[DC_DEC + 3] = 40;
        P->cc[DC_DEC + 4] = 80;
        P->cc[DC_PAN_K] = 64;
        P->cc[DC_PAN_S] = 64;
        P->cc[DC_SWAP] = 64;
        P->cc[CC_PEAMT] = 18;              /* 808：18 半音から約 90 ms で下りる */
        P->cc[CC_PETIME] = 70;
        P->cc[CC_DUCK] = 0;
        P->cc[CC_LEVEL] = 110;
    }
    part_levels(p);
}

/* 音色の値を CC に入れる */
static void patch_to_cc(unsigned p)
{
    struct part *P = &s_p[p];
    const struct patch *pp = P->pp;
    P->cc[CC_MORPH] = pp->morph;
    P->cc[CC_WENV] = pp->wenv;
    P->cc[CC_ATK] = pp->atk;
    P->cc[CC_DEC] = pp->dec;
    P->cc[CC_SUS] = pp->sus;
    P->cc[CC_REL] = pp->rel;
    P->cc[CC_DETUNE] = pp->det;
    P->cc[CC_GLIDE_T] = pp->glide;
    P->cc[CC_PEAMT] = pp->pe_amt;
    P->cc[CC_PETIME] = pp->pe_time;
    P->cc[CC_GLIDE_SW] = 0;
    if (pp->wave == W_MORPH)
        P->cc[CC_SERIES] = (uint8_t)((pp->src * 128U + 64U) / SERIES_ROM);   /* その列の真ん中 */
    if (pp->wave == W_GRAIN) {
        P->cc[CC_RPOS] = 48;               /* 粒の位置と音程を少し散らしておく（CC 84・82 で変えられる） */
        P->cc[CC_RPITCH] = 4;
    }
}

/* CC 70（列を選ぶ）→ 細かい列の番号 */
static uint8_t series_of(const struct part *P)
{
    unsigned s = (P->cc[CC_SERIES] * SERIES_ROM) >> 7;
    return (uint8_t)(s >= SERIES_ROM ? SERIES_ROM - 1 : s);
}

/* ------------------------------------------------------------------ 声 */

static void set_fast(unsigned i, int on)
{
    if (on)
        s_fast_mask = (uint16_t)(s_fast_mask | (1U << i));
    else
        s_fast_mask = (uint16_t)(s_fast_mask & ~(1U << i));
}

static void voice_kill(unsigned i)
{
    struct voice *v = &s_v[i];
    v->stage = ST_OFF;
    v->gate = 0;
    v->held = 0;
    s_fast_mask = (uint16_t)(s_fast_mask & ~(1U << i));
    s_grain_live = (uint16_t)(s_grain_live & ~(1U << i));
    if (!s_doc)
        return;
    for (unsigned k = 0; k < v->n; k++)
        if (!HELD(i + k))
            o_halt(i + k);
}

/* 部 p の声の並びを決める（音色の DUO・UNI・粒で変わる） */
static void part_layout(unsigned p)
{
    struct part *P = &s_p[p];
    for (unsigned k = 0; k < P->nv; k++)
        voice_kill(P->v[k]);
    const struct patch *pp = P->pp;
    unsigned first, count, pair;
    switch (p) {
    case PT_BASS: first = 6; count = 1; pair = 1; break;
    case PT_LEAD: first = 8; count = (pp->flags & F_DUO) ? 2 : 1; pair = !(pp->flags & F_DUO); break;
    case PT_PAD: first = 10; count = (pp->flags & F_UNI) ? 2 : 4; pair = (pp->flags & F_UNI) != 0; break;
    default: first = 14; count = pp->wave == W_GRAIN ? 2 : 1; pair = pp->wave != W_GRAIN; break;
    }
    unsigned span = count * (pair ? 2 : 1);
    for (unsigned o = first; o < first + span; o++) {
        s_v[o].part = 0xFF;
        s_v[o].n = 0;
    }
    P->nv = (uint8_t)count;
    for (unsigned k = 0; k < count; k++) {
        unsigned i = first + k * (pair ? 2 : 1);
        P->v[k] = (uint8_t)i;
        s_v[i].part = (uint8_t)p;
        s_v[i].n = (uint8_t)(pair ? 2 : 1);
        s_v[i].stage = ST_OFF;
    }
    P->mono = (p == PT_BASS) || (p == PT_LEAD && !(pp->flags & F_DUO)) || p == PT_TEX;
    P->ns = 0;
    if (p == PT_TEX)
        tex_grain_off();
}

SIZED static void set_program(unsigned p, uint8_t prog)
{
    struct part *P = &s_p[p];
    uint8_t n = s_npatch[p];
    while (prog >= n)
        prog = (uint8_t)(prog - n);
    P->prog = prog;
    P->pp = &s_patches[p][prog];
    patch_to_cc(p);
    part_layout(p);
    P->mvalid = 0;                     /* モーフの頁を写し直す */
    s_bg = 1;
    g_view.dirty_prog |= (uint8_t)(1U << p);
    g_view.dirty_wave |= (uint8_t)(1U << p);
}

/* 声の波形（頁と大きさ）を決める */
static void voice_wave(struct voice *v, const struct part *P)
{
    const struct patch *pp = P->pp;
    switch (pp->wave) {
    case W_MORPH:
        v->ptr = (uint8_t)(P->mpage + P->mcur);
        v->size = SZ(0, 2);
        v->base = FC_C4;
        v->wn = 0;
        break;
    case W_COARSE: {
        v->wbase = s_cs_page[pp->src];
        v->wn = s_cs_n[pp->src];
        v->wcc = 0xFF;
        unsigned idx = (P->cc[CC_MORPH] * v->wn) >> 7;
        v->ptr = (uint8_t)(v->wbase + idx);
        v->size = SZ(0, 2);
        v->base = FC_C4;
        break;
    }
    case W_FIXED:
        v->ptr = s_fixed[pp->src].page;
        v->size = s_fixed[pp->src].size;
        v->base = s_fixed[pp->src].base;
        v->wn = 0;
        break;
    case W_SCAN:
        v->ptr = (uint8_t)(P->cc[CC_SCAN] * 2);
        v->size = SZ(0, 2);
        v->base = FC_C4;
        v->wn = 0;
        break;
    case W_LOOP: {
        unsigned t = P->cc[CC_GSIZE] >> 4;
        if (t > 5)
            t = 5;
        unsigned src = pp->src;
        unsigned at = (unsigned)P->cc[CC_GSTART] * 64U + ((unsigned)P->cc[CC_GPOS] * 64U);
        unsigned pg = (at >> 8) & 31U & ~((1U << t) - 1U);
        v->ptr = (uint8_t)(s_src_page[src] + pg);
        v->size = SZ(t, 7);
        v->base = (uint16_t)(s_src_fcn[src] >> t);
        v->wn = 0;
        break;
    }
    default:
        break;
    }
}

/* 声の音程（1/64 半音）。グライドした音程と、ベンド・ビブラート・音程の包絡・乱れを足す */
static inline int16_t voice_pitch_total(const struct voice *v)
{
    int32_t p = v->pitch + v->rnd_pitch + s_boff[v->ch & 15] + s_vib[v->part & 7];
    if (v->pe_pos < 0xFF00U)
        p += (int32_t)(muls16(v->pe_depth, (int16_t)pe_curve[v->pe_pos >> 8]) >> 8);
    if (p < -12000)
        p = -12000;
    if (p > 12000)
        p = 12000;
    return (int16_t)p;
}

static inline void voice_freq(unsigned i)
{
    struct voice *v = &s_v[i];
    int16_t p = voice_pitch_total(v);
    if (p == v->lastp)
        return;
    v->lastp = p;
    if (v->n == 2) {
        o_fc(i, fc_of(v->base, (int16_t)(p - v->det)));
        o_fc(i + 1, fc_of(v->base, (int16_t)(p + v->det)));
    } else {
        o_fc(i, fc_of(v->base, (int16_t)(p + v->det)));
    }
}

/* 音量：包絡＋ベロシティ＋乱れ＋部の音量＋ダック＋定位（片側ずつ） */
static inline void voice_volume(unsigned i)
{
    struct voice *v = &s_v[i];
    unsigned p = v->part & 7U;
    unsigned a = (v->env >> 8) + v->vel_att + v->rnd_att + v->xatt + s_patt[p];
    if (i >= 2)                           /* キックはダックしない */
        a += s_pduck[p];
    if (v->n == 2) {
        o_vol(i, att2vol[att_clip(a + v->pan_l)]);
        o_vol(i + 1, att2vol[att_clip(a + v->pan_r)]);
    } else {
        o_vol(i, att2vol[att_clip(a + ((i & 1) ? v->pan_r : v->pan_l))]);
    }
}

/* 声 i を鳴らし始める（部の音） */
static void voice_start(unsigned i, uint8_t ch, uint8_t note, uint8_t vel, int legato)
{
    struct voice *v = &s_v[i];
    struct part *P = &s_p[v->part];
    const struct patch *pp = P->pp;
    int16_t pitch = (int16_t)(((int)note - 60 + pp->oct) * 64);
    int glide = 0;
    if (P->mono && P->have_last && P->cc[CC_GLIDE_T] > 0 &&
        ((legato && (pp->flags & F_GLIDE)) || P->cc[CC_GLIDE_SW] >= 64))
        glide = 1;
    v->ch = ch;
    v->note = note;
    v->gate = 1;
    v->held = 1;
    v->age = ++s_age;
    v->vel_att = vel2att[vel];
    v->target = pitch;
    v->pitch = glide ? P->last_pitch : pitch;
    v->lastp = NO_PITCH;
    P->last_pitch = pitch;
    P->have_last = 1;
    set_fast(i, glide);
    uint8_t rp = P->cc[CC_RPITCH];
    v->rnd_pitch = rnd_pm((uint16_t)(rp * 3));
    v->rnd_att = (uint8_t)(mulu16(rnd16() >> 8, P->cc[CC_RLEVEL]) >> 13);   /* 0〜約 16 dB */
    v->xatt = 0;
    v->kind = 0;
    voice_pan(v);
    if (v->n == 1) {
        unsigned det = P->cc[CC_DETUNE] >> 1;
        v->det = (int16_t)((i & 1) ? (int)det : -(int)det);
    } else {
        v->det = (int16_t)(P->cc[CC_DETUNE] >> 1);
    }
    v->atk = atk_tab[P->cc[CC_ATK]];
    v->dec = rate_tab[P->cc[CC_DEC]];
    v->rel = rate_tab[P->cc[CC_REL]];
    v->sus = cc2att[P->cc[CC_SUS]];
    v->wenv = 0xFFFF;
    if (pp->pe_amt && P->cc[CC_PEAMT]) {
        v->pe_depth = (int16_t)(P->cc[CC_PEAMT] * 64);
        v->pe_speed = pe_speed[P->cc[CC_PETIME]];
        v->pe_pos = 0;
        set_fast(i, 1);
    } else {
        v->pe_pos = 0xFFFF;
    }
    if (legato && v->stage != ST_OFF && v->stage != ST_REL) {
        /* つないで弾いた（1 声）：包絡は続け、音程だけ動かす */
        return;
    }
    int was_on = v->stage != ST_OFF;
    voice_wave(v, P);
    v->mode = DOC_CTL_FREE;
    if (was_on && v->stage != ST_OFF) {
        /* 鳴っている声を奪った：今の大きさから立ち上げる（クリックを小さく） */
        v->amp = att2amp[att_clip(v->env >> 8)];
    } else {
        v->amp = 0;
    }
    v->env = (uint16_t)amp2att[v->amp >> 8] << 8;
    v->stage = ST_ATK;
    if (!s_doc)
        return;
    for (unsigned k = 0; k < v->n; k++)
        o_wave(i + k, v->ptr, v->size);
    voice_freq(i);
    voice_volume(i);
    if (!was_on || (pp->flags & F_RESET) || pp->wave == W_LOOP)
        o_restart(i, v->n, DOC_CTL_FREE);
    else
        for (unsigned k = 0; k < v->n; k++)
            o_go(i + k, DOC_CTL_FREE);
}

static void voice_release(unsigned i)
{
    struct voice *v = &s_v[i];
    v->gate = 0;
    if (v->stage != ST_OFF)
        v->stage = ST_REL;
}

/* 刻み（約 4 ms）を何刻み分まとめて進めるか。細かい刻みの FN と同じ考え */
#ifdef SYNTH_GUEST
static uint8_t s_tn = 1;
#define TN s_tn
#else
#define TN 1U
#endif

/* 1 刻みの包絡。終われば 0 */
static inline int voice_env(struct voice *v)
{
    switch (v->stage) {
    case ST_ATK: {
        uint32_t a = (uint32_t)v->amp + mulu16(v->atk, TN);
        if (a >= 0xFFFF) {
            v->amp = 0xFFFF;
            v->env = 0;
            v->stage = ST_DEC;
        } else {
            v->amp = (uint16_t)a;
            v->env = (uint16_t)amp2att[v->amp >> 8] << 8;
        }
        break;
    }
    case ST_DEC: {
        uint16_t s = (uint16_t)v->sus << 8;
        uint32_t e = (uint32_t)v->env + mulu16(v->dec, TN);
        if (e >= s) {
            v->env = s;
            v->stage = ST_SUS;
            if (v->sus >= ATT_MAX)
                return 0;
        } else {
            v->env = (uint16_t)e;
        }
        break;
    }
    case ST_SUS:
        if (v->sus >= ATT_MAX)
            return 0;
        v->env = (uint16_t)v->sus << 8;
        break;
    case ST_REL: {
        uint32_t e = (uint32_t)v->env + mulu16(v->rel, TN);
        if (e >= ENV_OFF)
            return 0;
        v->env = (uint16_t)e;
        break;
    }
    default:
        return 0;
    }
    if (v->wenv) {
        uint32_t w = mulu16(v->dec, 2U * TN);
        v->wenv = w >= v->wenv ? 0 : (uint16_t)(v->wenv - w);
    }
    return 1;
}

/* ------------------------------------------------------------------ 鍵（部） */

static void stack_remove(struct part *P, uint8_t note)
{
    unsigned j = 0;
    for (unsigned k = 0; k < P->ns; k++)
        if (P->stack[k] != note)
            P->stack[j++] = P->stack[k];
    P->ns = (uint8_t)j;
}

static void view_notes(unsigned p)
{
    struct part *P = &s_p[p];
    for (unsigned k = 0; k < 4; k++) {
        uint8_t n = 0xFF;
        if (k < P->nv) {
            const struct voice *v = &s_v[P->v[k]];
            if (v->stage != ST_OFF && v->gate)
                n = v->note;
        }
        if (g_view.note[p][k] != n) {
            g_view.note[p][k] = n;
            g_view.dirty_notes |= (uint8_t)(1U << p);
        }
    }
}

static void tex_grain_on(uint8_t note, uint8_t vel);
static void tex_grain_off(void);

static void part_note_on(unsigned p, uint8_t ch, uint8_t note, uint8_t vel)
{
    struct part *P = &s_p[p];
    g_view.act[p] = (uint8_t)(128 + vel);
    if (P->pp->wave == W_GRAIN) {
        stack_remove(P, note);
        if (P->ns < sizeof P->stack)
            P->stack[P->ns++] = note;
        tex_grain_on(note, vel);
        return;
    }
    if (P->mono) {
        unsigned i = P->v[0];
        int legato = P->ns > 0 && s_v[i].gate;
        stack_remove(P, note);
        if (P->ns >= sizeof P->stack)
            stack_remove(P, P->stack[0]);
        P->stack[P->ns++] = note;
        voice_start(i, ch, note, vel, legato);
        view_notes(p);
        return;
    }
    /* 何声か：同じ鍵 → 空き → 離した中で古いもの → いちばん古いもの */
    unsigned best = 0xFF;
    for (unsigned k = 0; k < P->nv; k++) {
        unsigned i = P->v[k];
        if (s_v[i].stage != ST_OFF && s_v[i].note == note && s_v[i].ch == ch) {
            best = i;
            break;
        }
    }
    if (best == 0xFF)
        for (unsigned k = 0; k < P->nv; k++)
            if (s_v[P->v[k]].stage == ST_OFF) {
                best = P->v[k];
                break;
            }
    if (best == 0xFF) {
        uint16_t oldest = 0;
        for (unsigned k = 0; k < P->nv; k++) {
            unsigned i = P->v[k];
            uint16_t age = (uint16_t)(s_age - s_v[i].age);
            if (!s_v[i].gate)
                age = (uint16_t)(age | 0x8000U);
            if (best == 0xFF || age > oldest) {
                best = i;
                oldest = age;
            }
        }
    }
    voice_start(best, ch, note, vel, 0);
    view_notes(p);
}

static void part_note_off(unsigned p, uint8_t ch, uint8_t note)
{
    struct part *P = &s_p[p];
    if (P->pp->wave == W_GRAIN) {
        stack_remove(P, note);
        if (P->ns == 0)
            tex_grain_off();
        else
            s_gr.note = P->stack[P->ns - 1];
        return;
    }
    if (P->mono) {
        unsigned i = P->v[0];
        struct voice *v = &s_v[i];
        stack_remove(P, note);
        if (v->note != note || !v->gate)
            return;
        if (P->ns > 0) {
            /* 押したままの前の鍵へ戻る（つないで） */
            voice_start(i, ch, P->stack[P->ns - 1], 100, 1);
        } else if (P->cc[CC_HOLD] >= 64) {
            v->held = 0;
        } else {
            voice_release(i);
        }
        view_notes(p);
        return;
    }
    for (unsigned k = 0; k < P->nv; k++) {
        unsigned i = P->v[k];
        struct voice *v = &s_v[i];
        if (v->gate && v->note == note && v->ch == ch) {
            if (P->cc[CC_HOLD] >= 64)
                v->held = 0;
            else
                voice_release(i);
        }
    }
    view_notes(p);
}

/* ------------------------------------------------------------------ 太鼓 */

static unsigned slot_voice(unsigned slot)
{
    switch (slot) {
    case DS_KICK: return 0;
    case DS_SNARE: return 2;
    case DS_PERC: return s_perc_osc;
    default: return s_hat_osc;
    }
}

static void duck_trigger(uint8_t vel)
{
    unsigned depth = (unsigned)(mulu16(s_xcc[XC_DUCK_DEPTH], 15) >> 5);   /* 0〜59（約 30 dB） */
    depth = (unsigned)(mulu16((uint16_t)depth, vel) >> 7);
    uint16_t t = (uint16_t)(depth << 8);
    if (t > s_duck_target || s_duck == 0)
        s_duck_target = t;
}

/* 太鼓を鳴らす。semi_abs が 0x7FFF でなければ、その音程（1/64 半音、音程 0 からの差）で */
static void drum_hit(uint8_t ch, uint8_t kind, uint8_t note, uint8_t vel, uint8_t slice, int16_t pitch_abs)
{
    const struct dkind *d = &s_dk[kind];
    struct part *D = &s_p[PT_DRUM];
    unsigned i = slot_voice(d->slot);
    struct voice *v = &s_v[i];
    g_view.pad[d->padi] = 255;
    g_view.act[PT_DRUM] = (uint8_t)(128 + vel);
    if (d->slot == DS_KICK) {
        g_view.kick = 255;
        if (s_xcc[XC_DUCK_KICK] >= 64)
            duck_trigger(vel);
    }
    v->part = PT_DRUM;
    v->ch = ch;
    v->note = note;
    v->kind = kind;
    v->gate = 1;
    v->held = 1;
    v->age = ++s_age;
    v->vel_att = vel2att[vel];
    v->rnd_att = 0;
    v->rnd_pitch = 0;
    v->xatt = cc2att[D->cc[DC_LVL + d->group]];
    v->det = 0;
    v->mode = d->mode;
    v->base = d->base;
    v->size = d->size;
    v->ptr = d->page;
    v->wn = 0;
    v->wenv = 0;
    uint8_t dv = d->dec_cc ? D->cc[d->dec_cc] : d->dec_def;
    v->dec = rate_tab[dv];
    v->rel = rate_tab[dv > 40 ? dv - 40 : 0];
    v->sus = ATT_MAX;
    v->atk = 0xFFFF;
    v->amp = 0xFFFF;
    v->env = 0;
    v->stage = ST_DEC;
    v->pe_pos = 0xFFFF;
    int16_t pitch = (int16_t)((D->cc[DC_TUNE + d->group] - 64) * 16 + d->semi * 64);
    if (kind == DK_TOM)
        pitch = (int16_t)(pitch + tom_semi(note) * 64);
    if (kind == DK_808) {
        /* サイン（粗い列 BASIC の頭。歪みの CC で三角へ寄せる）を、音程の包絡を付けて */
        v->ptr = (uint8_t)(PG_C_BASIC + (D->cc[DC_DRIVE] >> 5));
        pitch = (int16_t)((31 - 60) * 64 + (D->cc[DC_TUNE] - 64) * 16);
        v->pe_depth = (int16_t)(D->cc[CC_PEAMT] * 64);
        v->pe_speed = pe_speed[D->cc[CC_PETIME]];
        v->pe_pos = v->pe_depth ? 0 : 0xFFFF;
    }
    if (kind == DK_SLICE || kind == DK_SLOOP) {
        v->ptr = (uint8_t)(PG_BREAK + slice * 4);
        s_slice_cur = slice;
    }
    if (pitch_abs != 0x7FFF)
        pitch = pitch_abs;
    v->pitch = v->target = pitch;
    set_fast(i, v->pe_pos != 0xFFFF);
    v->lastp = NO_PITCH;
    /* 定位：組はバランス、1 つのオシレータはその側 */
    if (d->slot == DS_KICK || d->slot == DS_SNARE) {
        uint8_t pan = D->cc[d->slot == DS_KICK ? DC_PAN_K : DC_PAN_S];
        v->pan_l = pan_att_l[pan];
        v->pan_r = pan_att_r[pan];
        v->n = 2;
    } else {
        v->pan_l = v->pan_r = 0;
        v->n = 1;
    }
    if (!s_doc)
        return;
    for (unsigned k = 0; k < v->n; k++)
        o_wave(i + k, v->ptr, v->size);
    voice_freq(i);
    voice_volume(i);
    if (d->mode == DOC_CTL_ONESHOT || kind == DK_808 || kind == DK_SLOOP)
        o_restart(i, v->n, d->mode);
    else
        o_go(i, DOC_CTL_FREE);       /* ハット・カウベルなどは繰り返しの表を鳴らし続け、包絡で打つ */
}

static void drum_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    uint8_t slice;
    switch (ch) {
    case CH_DRUM: {
        uint8_t k = drum_of_note(note, &slice);
        if (k != DK_NONE)
            drum_hit(ch, k, note, vel, slice, 0x7FFF);
        break;
    }
    case CH_KICK:
        drum_hit(ch, DK_808, note, vel, 0, (int16_t)((note - 60) * 64));
        break;
    case CH_SNARE:
        drum_hit(ch, DK_SNARE, note, vel, 0, (int16_t)((note - 60) * 64));
        break;
    case CH_PERC:
        drum_hit(ch, DK_TOM, note, vel, 0, (int16_t)((note - 60) * 64));
        break;
    default:
        drum_hit(ch, DK_CH, note, vel, 0, (int16_t)((note - 60) * 64));
        break;
    }
}

static void drum_note_off(uint8_t ch, uint8_t note)
{
    /* 切れ端の繰り返し（72〜79）と、ch 11〜14 の音は鍵を離すと離す。ほかは鳴りきる */
    for (unsigned i = 0; i < 6; i++) {
        struct voice *v = &s_v[i];
        if (v->part != PT_DRUM || v->stage == ST_OFF || v->ch != ch || v->note != note || !v->gate)
            continue;
        v->gate = 0;
        if (v->kind == DK_SLOOP || ch != CH_DRUM)
            v->stage = ST_REL;
    }
}

/* ------------------------------------------------------------------ 粒（TEX） */

static unsigned tex_src(void)
{
    const struct part *T = &s_p[PT_TEX];
    if (T->pp->wave == W_GRAIN && T->cc[CC_GSRC] == 0)
        return T->pp->src;
    return T->cc[CC_GSRC] >> 5;
}

static void tex_grain_on(uint8_t note, uint8_t vel)
{
    s_gr.note = note;
    s_gr.vel_att = vel2att[vel];
    if (!s_gr.on) {
        s_gr.on = 1;
        s_gr.cnt = 0;
    }
    g_view.grain_on = 1;
}

static void tex_grain_off(void)
{
    s_gr.on = 0;
    g_view.grain_on = 0;
}

/* 粒を 1 つ始める（流れ k のオシレータ） */
static void grain_start(unsigned i)
{
    struct part *T = &s_p[PT_TEX];
    struct voice *v = &s_v[i];
    unsigned src = tex_src();
    unsigned t = T->cc[CC_GSIZE] >> 4;
    if (t > 5)
        t = 5;
    unsigned start = (unsigned)T->cc[CC_GSTART] * 64U;           /* 0〜8128 byte */
    unsigned len = ((unsigned)T->cc[CC_GLEN] + 1U) * 64U;          /* 64〜8192 byte */
    int32_t pos = (int32_t)((mulu16((uint16_t)T->cc[CC_GPOS], (uint16_t)len)) >> 7) + s_gr.scan;
    pos += rnd_pm((uint16_t)((mulu16((uint16_t)len, T->cc[CC_RPOS])) >> 8));
    while (pos < 0)
        pos += len;
    while (pos >= (int32_t)len)
        pos -= len;
    unsigned at = (start + (unsigned)pos) & 8191U;
    unsigned pg = (at >> 8) & ~((1U << t) - 1U);
    v->part = PT_TEX;
    v->n = 1;
    v->ptr = (uint8_t)(s_src_page[src] + pg);
    v->size = SZ(t, 7);
    v->base = (uint16_t)(s_src_fcn[src] >> t);
    v->ch = CH_TEX;
    v->note = s_gr.note;
    v->pitch = (int16_t)((s_gr.note - 60) * 64);
    v->rnd_pitch = rnd_pm((uint16_t)(T->cc[CC_RPITCH] * 3));
    v->rnd_att = (uint8_t)(mulu16(rnd16() >> 8, T->cc[CC_RLEVEL]) >> 13);
    v->vel_att = s_gr.vel_att;
    v->det = 0;
    v->pe_pos = 0xFFFF;
    v->xatt = 0;
    v->pan_l = T->pan_l;
    v->pan_r = T->pan_r;
    v->glen = (uint16_t)(grain_len[T->cc[CC_GDUR]] * (TICK_LINES / FAST_LINES));
    v->gt = 0;
    v->ginc = divu16(0x1FFFEUL, (uint16_t)(v->glen > 2 ? v->glen : 2));
    v->amp = 0;
    v->env = ENV_OFF;
    v->stage = ST_ATK;
    v->gate = 1;
    v->kind = 1;
    v->lastp = NO_PITCH;
    s_grain_live = (uint16_t)(s_grain_live | (1U << i));
    g_view.grain_pos = (uint8_t)((at * 256U) >> 13);
    g_view.act[PT_TEX] = 200;
    if (!s_doc)
        return;
    o_vol(i, 0);
    o_wave(i, v->ptr, v->size);
    voice_freq(i);
    o_restart(i, 1, DOC_CTL_FREE);
}

/* 細かい刻みを何刻み分まとめて進めるか。演奏のソフトは 1 つずつ。対戦の側（band.c）は画を描きながらなので、間を空けて
 * まとめて進める（速さは同じで、段が粗い） */
#ifdef SYNTH_GUEST
static uint8_t s_fn = 1, s_gn;
#define FN s_fn
#define GN s_gn                         /* 粒の分。音程が細かく動く間も、粒は約 4 ms より細かくしない */
#define GRAIN_MIN 16U                   /* 粒の間のいちばん短い所（約 8 ms） */
#else
#define FN 1U
#define GN 1U
#endif

/* 細かい刻み：粒の包絡（三角）と、次の粒 */
static void grain_fast(void)
{
    struct part *T = &s_p[PT_TEX];
    if (T->pp->wave != W_GRAIN)
        return;
#ifdef SYNTH_GUEST
    static uint8_t acc;
    acc = (uint8_t)(acc + s_fn);
    if (acc < 8U)
        return;
    s_gn = acc;
    acc = 0;
#endif
    for (unsigned k = 0; k < T->nv; k++) {
        unsigned i = T->v[k];
        struct voice *v = &s_v[i];
        if (v->stage == ST_OFF)
            continue;
        uint16_t half = v->glen >> 1;
        uint32_t inc = mulu16(v->ginc, GN);
        if (v->gt < half) {
            uint32_t a = (uint32_t)v->amp + inc;
            v->amp = a > 0xFFFF ? 0xFFFF : (uint16_t)a;
        } else {
            v->amp = v->amp > inc ? (uint16_t)(v->amp - inc) : 0;
        }
        v->gt = (uint16_t)(v->gt + GN);
        if (v->gt >= v->glen || (v->gt > half && v->amp == 0)) {
            v->stage = ST_OFF;
            s_grain_live = (uint16_t)(s_grain_live & ~(1U << i));
            if (s_doc)
                o_halt(i);
            continue;
        }
        uint16_t e = (uint16_t)amp2att[v->amp >> 8] << 8;
        if (e != v->env) {
            v->env = e;
            if (s_doc)
                voice_volume(i);
        }
    }
    if (!s_gr.on)
        return;
    if (s_gr.cnt >= GN) {
        s_gr.cnt = (uint16_t)(s_gr.cnt - GN);
        return;
    }
    s_gr.cnt = grain_gap[127 - T->cc[CC_GDENS]];
#ifdef SYNTH_GUEST
    if (s_gr.cnt < GRAIN_MIN)           /* 声は 2 つなので、これより詰めても長い粒を切るだけ */
        s_gr.cnt = GRAIN_MIN;
#endif
    unsigned k = s_gr.next;
    if (k >= T->nv)
        k = 0;
    s_gr.next = (uint8_t)(k + 1);
    grain_start(T->v[k]);
}

/* ------------------------------------------------------------------ 録音と源の写し */

#ifdef SYNTH_GUEST                 /* 対戦のソフトの中では録らない */
static inline void rec_start(uint8_t slot) { (void)slot; }
static inline void render_request(unsigned slot) { (void)slot; }
#else

static void rec_start(uint8_t slot)
{
    if (!s_doc || g_rec_on)
        return;
    uint16_t sr = fc85_irq_disable();
    g_rec_slot = slot;
    s_rec_base = STG_PTR(slot == 1 ? STG_REC1 : STG_REC0);
    __asm__ volatile("move.l %0,%%usp" : : "a"(s_rec_base));   /* irq.S が書く先（BIOS は USP を使わない） */
    g_rec_left = s_rec_total = slot == 2 ? 16384U : 8192U;
    g_rec_step = s_xcc[XC_REC_RATE] >= 64 ? 4 : 2;
    g_rec_th = (uint8_t)(s_xcc[XC_REC_TH] >> 1);
    g_rec_wait = 0xFFFF;
    /* 比べるラスタを今の間隔の後にして録り始める（irq.S が続ける）。HBlank の割込みは表示のあるラスタにしか
     * 来ないので、表示の外なら表示の頭から */
    unsigned next = REG_VIDEO_LINE + g_rec_step;
    if (next < HW_DISP_FIRST || next > HW_DISP_LAST)
        next = HW_DISP_FIRST;
    g_rec_cmp = (uint16_t)(next - g_rec_step);       /* irq.S は前に比べたラスタ＋間隔を次にする */
    uint8_t dummy;                                   /* A/D の変換を始めておく（最初の標本が前の変換の値にならない） */
    __asm__ volatile("move.b %1,%0" : "=d"(dummy) : "m"(REG_DOC_ADC));
    (void)dummy;
    g_rec_done = 0;
    g_rec_on = g_rec_th ? 1 : 2;
    REG_VIDEO_LINE_CMP = (uint16_t)(next & 0xFFU);
    fc85_irq_restore(sr);
}

/* 録っている入力の大きさ：録った終わりの 32 標本の山（入力を待つ間は割込みが測った山） */
unsigned synth_rec_level(void)
{
    if (g_rec_on != 2)
        return g_rec_peak;
    unsigned pos = s_rec_total - g_rec_left;
    unsigned peak = 0;
    for (unsigned k = pos >= 32 ? pos - 32 : 0; k < pos; k += 2) {
        uint8_t s = s_rec_base[k];
        unsigned d = s >= 128 ? s - 128U : 128U - s;
        if (d > peak)
            peak = d;
    }
    return peak;
}

/* 源 slot（0・1）を、崩しの CC に合わせて Staging の元から波形 RAM に写し直す */
static void render_request(unsigned slot)
{
    s_render_want[slot] = 1;
    s_bg = 1;
}

/* 背景の仕事：写しを少しずつ進める。仕事をしたら 1 */
static int render_service(void)
{
    if (!s_doc)
        return 0;
    if (s_render_dma) {
        unsigned st = fab_status(1);
        if (!(st & (FAB_ST_DONE | FAB_ST_ERROR)))
            return 0;
        s_render_dma = 0;
        s_render_slot = 0xFF;
        g_view.dirty_wave |= 1U << PT_TEX;
        return 1;
    }
    if (g_rec_on)
        return 0;                     /* 録っている間は写さない（元を書いている） */
    const struct part *T = &s_p[PT_TEX];
    if (s_render_slot == 0xFF) {
        for (unsigned s = 0; s < 2; s++) {
            if (!s_render_want[s])
                continue;
            s_render_want[s] = 0;
            s_render_slot = (uint8_t)s;
            s_render_pos = 0;
            s_crush_rate[s] = (uint8_t)(1U + (T->cc[CC_CRATE] >> 2));   /* 1〜32 標本を保つ */
            s_crush_bits[s] = (uint8_t)(1U + (T->cc[CC_CBITS] >> 4));   /* 1〜8 bit */
            break;
        }
        if (s_render_slot == 0xFF)
            return 0;
    }
    unsigned s = s_render_slot;
    const uint8_t *src = STG_PTR(s ? STG_REC1 : STG_REC0);
    uint8_t rate = s_crush_rate[s];
    uint8_t bits = s_crush_bits[s];
    uint16_t stg = s ? STG_REC1 : STG_REC0;
    if (rate > 1) {
        /* 標本を rate 個ずつ保つ（標本化を下げる）。128 byte ずつ（1 回約 1 ms） */
        uint8_t *dst = STG_PTR(STG_RENDER);
        unsigned end = s_render_pos + 128U;
        uint8_t hold = src[s_render_pos - (s_render_pos % rate)];
        unsigned c = s_render_pos % rate;
        for (unsigned k = s_render_pos; k < end; k++) {
            if (c == 0)
                hold = src[k];
            dst[k] = hold;
            if (++c >= rate)
                c = 0;
        }
        s_render_pos = (uint16_t)end;
        if (s_render_pos < 8192U)
            return 1;
        stg = STG_RENDER;
    }
    /* 運ぶ（bit を減らすのは Fabric の MASK と XOR。0 にならないよう半段の値を立てる） */
    struct fab_xfer x = {
        .src = PORT_STAGING, .dst = PORT_DOC, .src_addr = stg, .dst_addr = (uint16_t)(s_src_page[s] << 8),
        .count = 8192, .src_step = 1, .dst_step = 1, .format = FMT_8_8, .trigger = TRG_NOW,
    };
    if (bits < 8) {
        x.clear = (uint16_t)(0xFFU >> bits);
        x.flip = (uint16_t)(0x80U >> bits);
    }
    if (roll_dma())
        return 0;                     /* 決闘の場面が描く列を流している（roll.c）：終わってから */
    fab_set(1, &x);
    fab_start(1);
    s_render_dma = 1;
    return 1;
}

int synth_fab_busy(void)
{
    return s_render_dma;
}

static void rec_service(void)
{
    uint8_t d = g_rec_done;
    if (!d)
        return;
    g_rec_done = 0;
    if (d == 1) {
        uint8_t lines = g_rec_step;
        if (g_rec_slot != 1) {
            s_slot_lines[0] = lines;
            s_src_fcn[SRC_REC0] = lines == 4 ? FCN_REC_SLOW : FCN_REC;
            render_request(0);
        }
        if (g_rec_slot != 0) {
            s_slot_lines[1] = lines;
            s_src_fcn[SRC_REC1] = lines == 4 ? FCN_REC_SLOW : FCN_REC;
            render_request(1);
        }
    }
}
#endif

/* ------------------------------------------------------------------ モーフの頁 */

SIZED static int morph_service(void)
{
    if (!s_doc)
        return 0;
    if (s_morph_busy != 0xFF) {
        unsigned st = fab_status(0);
        if (!(st & (FAB_ST_DONE | FAB_ST_ERROR)))
            return 0;
        struct part *P = &s_p[s_morph_busy];
        P->mcur ^= 1;
        uint8_t page = (uint8_t)(P->mpage + P->mcur);
        if (P->pp->wave == W_MORPH)
            for (unsigned k = 0; k < P->nv; k++) {
                unsigned i = P->v[k];
                s_v[i].ptr = page;
                for (unsigned j = 0; j < s_v[i].n; j++)
                    o_wave(i + j, page, SZ(0, 2));
            }
        g_view.dirty_wave |= (uint8_t)(1U << s_morph_busy);
        s_morph_busy = 0xFF;
        return 1;
    }
    for (unsigned n = 0; n < 3; n++) {
        unsigned p = s_morph_rr;
        s_morph_rr = (uint8_t)(s_morph_rr >= 2 ? 0 : s_morph_rr + 1);
        struct part *P = &s_p[p];
        if (P->pp->wave != W_MORPH)
            continue;
        if (P->mwait) {
            s_morph_waiting = 1;           /* 次の刻みでまた見る */
            continue;
        }
        uint8_t ser = series_of(P);
        uint8_t want = (uint8_t)(P->cc[CC_MORPH] >> 1);
        uint8_t rate = (uint8_t)(1U + (P->cc[CC_CRATE] >> 2));
        uint8_t bits = (uint8_t)(1U + (P->cc[CC_CBITS] >> 4));
        if (P->mvalid && ser == P->mser && want == P->mpos && rate == P->mrate && bits == P->mbits)
            continue;
        uint8_t pos = want;
        if (P->mvalid && ser == P->mser) {
            /* 1 回に 2 段まで動かす（滑らかに） */
            if (want > P->mpos + 2)
                pos = (uint8_t)(P->mpos + 2);
            else if (want + 2 < P->mpos)
                pos = (uint8_t)(P->mpos - 2);
        }
        const uint8_t *src = fine_series[ser][pos];
        uint16_t stg = (uint16_t)(STG_MORPH + p * 256U);
        uint8_t *dst = STG_PTR(stg);
        if (rate > 1) {
            uint8_t hold = src[0];
            unsigned c = 0;
            for (unsigned k = 0; k < 256; k++) {
                if (c == 0)
                    hold = src[k];
                dst[k] = hold;
                if (++c >= rate)
                    c = 0;
            }
        } else {
            const uint32_t *s4 = (const uint32_t *)src;
            uint32_t *d4 = (uint32_t *)dst;
            for (unsigned k = 0; k < 64; k++)
                d4[k] = s4[k];
        }
        struct fab_xfer x = {
            .src = PORT_STAGING, .dst = PORT_DOC, .src_addr = stg,
            .dst_addr = (uint16_t)((P->mpage + (P->mcur ^ 1)) << 8),
            .count = 256, .src_step = 1, .dst_step = 1, .format = FMT_8_8, .trigger = TRG_NOW,
        };
        if (bits < 8) {
            x.clear = (uint16_t)(0xFFU >> bits);
            x.flip = (uint16_t)(0x80U >> bits);
        }
        fab_set(0, &x);
        fab_start(0);
        P->mser = ser;
        P->mpos = pos;
        P->mrate = rate;
        P->mbits = bits;
        P->mvalid = 1;
        P->mwait = 2;
        s_morph_busy = (uint8_t)p;
        return 1;
    }
    return 0;
}

int synth_bg_pending(void)
{
#ifdef SYNTH_GUEST
    return s_bg;
#else
    return s_bg || g_rec_done;
#endif
}

int synth_background(void)
{
#ifndef SYNTH_GUEST
    rec_service();
#endif
    s_morph_waiting = 0;
    if (morph_service())
        return 1;
#ifndef SYNTH_GUEST
    if (render_service())
        return 1;
#endif
    /* することがなく、待っているものもなければ、次に何か変わるまで呼ばない */
#ifdef SYNTH_GUEST
    if (!s_morph_waiting && s_morph_busy == 0xFF)
#else
    if (!s_morph_waiting && s_morph_busy == 0xFF && !s_render_dma && s_render_slot == 0xFF &&
        !s_render_want[0] && !s_render_want[1])
#endif
        s_bg = 0;
    return 0;
}

/* ------------------------------------------------------------------ 刻み */

/* 0＝要らない、1＝粒だけ、2＝音程が動いている */
int synth_fast_needed(void)
{
    return s_fast_mask ? 2 : s_gr.on || s_grain_live;
}

TICKED void synth_fast(void)
{
    if (!s_doc)
        return;
    uint16_t mask = s_fast_mask;
    for (unsigned i = 0; mask; i++, mask >>= 1) {
        if (!(mask & 1U))
            continue;
        struct voice *v = &s_v[i];
        if (v->stage == ST_OFF) {
            s_fast_mask = (uint16_t)(s_fast_mask & ~(1U << i));
            continue;
        }
        int busy = 0;
        if (v->pitch != v->target) {
            const struct part *P = v->part < NPART ? &s_p[v->part] : &s_p[PT_BASS];
            unsigned n = FN;
            do {
                int16_t d = (int16_t)(v->target - v->pitch);
                int16_t step = (int16_t)(muls16(d, (int16_t)slew_tab[P->cc[CC_GLIDE_T]]) >> 15);
                if (step == 0)
                    step = d > 0 ? 1 : -1;
                v->pitch = (int16_t)(v->pitch + step);
            } while (--n && v->pitch != v->target);
            busy = 1;
        }
        if (v->pe_pos < 0xFF00U) {
            uint32_t q = (uint32_t)v->pe_pos + mulu16(v->pe_speed, FN);
            v->pe_pos = q >= 0xFF00U ? 0xFFFF : (uint16_t)q;
            busy = 1;
        }
        voice_freq(i);
        if (!busy)
            s_fast_mask = (uint16_t)(s_fast_mask & ~(1U << i));
    }
    if (s_gr.on || s_grain_live)
        grain_fast();
}

/* ダックの包絡 */
static void duck_tick(void)
{
    if (s_duck_target) {
        /* 2 刻み（約 8 ms）で深さまで下げる */
        uint16_t half = (uint16_t)((s_duck_target >> 1) + 1);
        uint32_t d = (uint32_t)s_duck + mulu16(half, TN);
        if (d >= s_duck_target) {
            s_duck = s_duck_target;
            s_duck_target = 0;
        } else {
            s_duck = (uint16_t)d;
        }
        return;
    }
    if (s_duck) {
        uint32_t r = mulu16(rate_tab[s_xcc[XC_DUCK_REL]], TN);
        s_duck = s_duck > r ? (uint16_t)(s_duck - r) : 0;
    }
}

#if defined(SYNTH_GUEST) || defined(SYNTH_SMALL)
/* 受け取った声：新しいノートが 1 つでも声を取るか、約 1 秒たったら、残りを消していく */
SIZED static void hold_tick(void)
{
    s_hold_t = (uint16_t)(s_hold_t + TN);
    for (unsigned k = 0; k < 8U; k++) {
        unsigned o = HOLD_OSC + k;
        if (!((s_hold >> k) & 1U))
            continue;
        if (s_fc[o] != 0xFFFF) {
            s_hold_t = 256;
        } else if (s_hold_t < 256U) {
            continue;
        } else if (s_vol[o] > 4U) {
            o_vol(o, (uint8_t)(s_vol[o] - (s_vol[o] >> 5) - 1U));
            continue;
        } else {
            o_halt(o);
        }
        s_hold = (uint8_t)(s_hold & ~(1U << k));
    }
}
#endif

TICKED void synth_tick(void)
{
    if (!s_doc)
        return;
#if defined(SYNTH_GUEST) || defined(SYNTH_SMALL)
    if (s_hold)
        hold_tick();
#endif
    uint16_t d0 = s_duck;
    duck_tick();
    if (s_duck != d0)
        s_vol_dirty = 0x1F;
    unsigned vdirty = s_vol_dirty;
    unsigned pdirty = s_bend_dirty;
    s_vol_dirty = 0;
    s_bend_dirty = 0;
    /* 部のビブラート（三角） */
    for (unsigned p = 0; p < PT_DRUM; p++) {
        struct part *P = &s_p[p];
        P->mwait = P->mwait > TN ? (uint8_t)(P->mwait - TN) : 0U;
        unsigned depth = P->cc[CC_MOD] > P->cc[CC_VDEPTH] ? P->cc[CC_MOD] : P->cc[CC_VDEPTH];
        if (depth) {
            P->lfo = (uint16_t)(P->lfo + mulu16(lfo_tab[P->cc[CC_VRATE]], TN));
            int16_t tri = (int16_t)(P->lfo >> 1);              /* 0〜32767 */
            tri = (int16_t)((P->lfo & 0x8000U) ? 32767 - (tri - 16384) * 2 : (tri - 8192) * 2);
            s_vib[p] = (int16_t)(muls16((int16_t)(tri >> 7), (int16_t)depth) >> 8);  /* ±約 64（1 半音） */
            s_vib_on = (uint8_t)(s_vib_on | (1U << p));
        } else if (s_vib_on & (1U << p)) {
            s_vib[p] = 0;                                       /* 止めた：最後に 1 回だけ音程を戻す */
            s_vib_on = (uint8_t)(s_vib_on & ~(1U << p));
            for (unsigned k = 0; k < P->nv; k++)
                s_v[P->v[k]].lastp = NO_PITCH;
        }
    }
    if (vdirty) {
        uint16_t dk = (uint16_t)(s_duck >> 8);
        for (unsigned p = 0; p < NPART; p++)
            s_pduck[p] = (uint8_t)(mulu16(dk, s_p[p].cc[CC_DUCK]) >> 7);
    }
    /* TEX の位置の動き（CC 112、64 で止まる） */
    {
        struct part *T = &s_p[PT_TEX];
        int16_t sp = (int16_t)(T->cc[CC_SPEED] - 64);
        if (sp) {
            s_gr.scan = (int16_t)(s_gr.scan + muls16(sp, TN));
            if (s_gr.scan > 16384 || s_gr.scan < -16384)
                s_gr.scan = 0;
        }
    }
    for (unsigned i = 0; i < NOSC; i++) {
        struct voice *v = &s_v[i];
        if (v->n == 0 || v->stage == ST_OFF)
            continue;
        if (v->part == PT_TEX && s_p[PT_TEX].pp->wave == W_GRAIN)
            continue;                   /* 粒は細かい刻みで */
        /* 1 回のモードが終わって止まった音（太鼓）は声を空ける */
        if (v->mode == DOC_CTL_ONESHOT && (o_read_ctl(i) & DOC_CTL_HALT)) {
            v->stage = ST_OFF;
            continue;
        }
        uint16_t e0 = v->env;
        if (!voice_env(v)) {
            voice_kill(i);
            if (v->part < PT_DRUM)
                view_notes(v->part);
            continue;
        }
        if (v->part < PT_DRUM) {
            const struct part *P = s_pp[v->part];
            if (v->wn && !v->wenv && v->wcc == P->cc[CC_MORPH]) {
                /* 包絡が終わり、基の位置も動いていない：頁はそのまま */
            } else if (v->wn) {
                /* 粗い列：基の位置（CC 74）＋包絡（CC 71） */
                v->wcc = v->wenv ? 0xFF : P->cc[CC_MORPH];
                unsigned idx = (unsigned)(mulu16(P->cc[CC_MORPH], v->wn) >> 7);
                uint16_t w = (uint16_t)(mulu16((uint16_t)(v->wenv >> 8), P->cc[CC_WENV]) >> 7);   /* 0〜252 */
                idx += (unsigned)(mulu16(w, v->wn) >> 8);
                if (idx >= v->wn)
                    idx = v->wn - 1U;
                uint8_t pg = (uint8_t)(v->wbase + idx);
                if (pg != v->ptr) {
                    v->ptr = pg;
                    for (unsigned k = 0; k < v->n; k++)
                        o_wave(i + k, pg, v->size);
                }
            } else if (P->pp->wave == W_SCAN) {
                uint8_t pg = (uint8_t)(P->cc[CC_SCAN] * 2 + (s_gr.scan >> 4));
                if (pg != v->ptr) {
                    v->ptr = pg;
                    for (unsigned k = 0; k < v->n; k++)
                        o_wave(i + k, pg, v->size);
                }
            }
            if (!v->held && v->gate && P->cc[CC_HOLD] < 64)
                voice_release(i);
        }
        /* 音程と音量は、元が変わった声だけ計算し直す */
        unsigned pt = v->part & 7U;
        if (v->lastp == NO_PITCH || ((pdirty >> (v->ch & 15U)) & 1U) || ((s_vib_on >> pt) & 1U))
            voice_freq(i);
        if (v->env != e0 || ((vdirty >> pt) & 1U))
            voice_volume(i);
    }
}

/* ------------------------------------------------------------------ MIDI */

SIZED void synth_all_off(int now)
{
    for (unsigned p = 0; p < NPART; p++) {
        s_p[p].ns = 0;
        s_p[p].cc[CC_HOLD] = 0;
    }
    tex_grain_off();
    for (unsigned i = 0; i < NOSC; i++) {
        if (s_v[i].n == 0 && s_v[i].part != PT_DRUM)
            continue;
        if (now)
            voice_kill(i);
        else
            voice_release(i);
    }
    for (unsigned p = 0; p < PT_DRUM; p++)
        view_notes(p);
}

static int part_of_channel(uint8_t ch)
{
    switch (ch) {
    case CH_BASS: return PT_BASS;
    case CH_LEAD: return PT_LEAD;
    case CH_PAD: return PT_PAD;
    case CH_TEX: return PT_TEX;
    case CH_DRUM: case CH_KICK: case CH_SNARE: case CH_PERC: case CH_HAT: return PT_DRUM;
    default: return -1;
    }
}

SIZED static void control_part(unsigned p, uint8_t ch, uint8_t c, uint8_t val)
{
    struct part *P = &s_p[p];
    uint8_t old = P->cc[c];
    P->cc[c] = val;
    switch (c) {
    case CC_DUCK:
        s_vol_dirty = (uint8_t)(s_vol_dirty | (1U << p));
        break;
    case CC_LEVEL: case CC_EXPR: case CC_PAN:
        s_vol_dirty = (uint8_t)(s_vol_dirty | (1U << p));
        part_levels(p);
        if (p < PT_DRUM)
            for (unsigned k = 0; k < P->nv; k++)
                voice_pan(&s_v[P->v[k]]);
        break;
    case CC_BRANGE:                       /* 太鼓では DC_TUNE（キックの音程） */
        if (p == PT_DRUM)
            break;
        s_brange[ch] = val > 48 ? 48 : val;
        bend_update(ch);
        break;
    case CC_DATA:
        if (s_rpn[ch][0] == 0 && s_rpn[ch][1] == 0) {
            s_brange[ch] = val > 48 ? 48 : val;
            bend_update(ch);
        }
        break;
    case CC_RPN_L: s_rpn[ch][1] = val; break;
    case CC_RPN_M: s_rpn[ch][0] = val; break;
    case CC_HOLD:
        if (val < 64 && old >= 64)
            for (unsigned k = 0; k < P->nv; k++) {
                struct voice *v = &s_v[P->v[k]];
                if (v->gate && !v->held)
                    voice_release(P->v[k]);
            }
        break;
    case CC_ATK: case CC_DEC: case CC_SUS: case CC_REL:
        for (unsigned k = 0; k < P->nv; k++) {
            struct voice *v = &s_v[P->v[k]];
            v->atk = atk_tab[P->cc[CC_ATK]];
            v->dec = rate_tab[P->cc[CC_DEC]];
            v->rel = rate_tab[P->cc[CC_REL]];
            v->sus = cc2att[P->cc[CC_SUS]];
        }
        break;
    case CC_DETUNE:                       /* 太鼓では DC_TUNE＋1（スネアの音程） */
        if (p == PT_DRUM)
            break;
        for (unsigned k = 0; k < P->nv; k++) {
            unsigned i = P->v[k];
            struct voice *v = &s_v[i];
            unsigned det = val >> 1;
            v->det = (int16_t)(v->n == 1 && !(i & 1) ? -(int)det : (int)det);
            v->lastp = NO_PITCH;
        }
        break;
    case CC_MORPH: case CC_SERIES:
        if (p == PT_TEX)
            g_view.dirty_wave |= 1U << PT_TEX;
        break;
    case CC_CRATE: case CC_CBITS:
        if (p == PT_TEX && (val >> (c == CC_CRATE ? 2 : 4)) != (old >> (c == CC_CRATE ? 2 : 4))) {
            render_request(0);
            render_request(1);
        }
        break;
    case CC_REC0: case CC_REC1:
        if (p == PT_TEX && val >= 64 && old < 64)
            rec_start(c == CC_REC0 ? 0 : 1);
        break;
    case CC_GSRC: case CC_GSTART: case CC_GLEN:
        if (p == PT_TEX)
            g_view.dirty_wave |= 1U << PT_TEX;
        break;
    case CC_SOUND_OFF:
        for (unsigned k = 0; k < P->nv; k++)
            voice_kill(P->v[k]);
        if (p == PT_DRUM)
            for (unsigned i = 0; i < 6; i++)
                voice_kill(i);
        if (p == PT_TEX)
            tex_grain_off();
        P->ns = 0;
        break;
    case CC_NOTES_OFF:
        for (unsigned k = 0; k < P->nv; k++)
            voice_release(P->v[k]);
        if (p == PT_TEX)
            tex_grain_off();
        P->ns = 0;
        P->cc[CC_HOLD] = 0;
        break;
    case CC_RESET:
        P->cc[CC_MOD] = 0;
        P->cc[CC_EXPR] = 127;
        P->cc[CC_HOLD] = 0;
        s_bend[ch] = 0;
        bend_update(ch);
        s_vol_dirty = (uint8_t)(s_vol_dirty | (1U << p));
        part_levels(p);
        break;
    case DC_SWAP:
        if (p == PT_DRUM && ((val >= 64) != (old >= 64))) {
            voice_kill(4);
            voice_kill(5);
            s_perc_osc = val >= 64 ? 4 : 5;
            s_hat_osc = val >= 64 ? 5 : 4;
        }
        break;
    default:
        break;
    }
    if (p < PT_DRUM && (c == CC_MORPH || c == CC_SERIES || c == CC_CRATE || c == CC_CBITS)) {
        g_view.dirty_wave |= (uint8_t)(1U << p);
        s_bg = 1;
    }
}

static void control_ctrl(uint8_t c, uint8_t val)
{
    s_xcc[c] = val;
    switch (c) {
    case XC_MASTER:
        s_master_att = cc2att[val];
        s_vol_dirty = 0x1F;
        for (unsigned p = 0; p < NPART; p++)
            part_levels(p);
        break;
    case CC_SOUND_OFF:
        synth_all_off(1);
        break;
    case CC_NOTES_OFF:
        synth_all_off(0);
        break;
    default:
        break;
    }
}

SIZED void synth_midi(const midi_msg_t *m)
{
    uint8_t st = m->status;
    g_view.midi_msgs++;
    if (st >= 0xF0) {
        if (st == 0xFF)
            synth_all_off(1);           /* System Reset */
        return;                          /* クロック・スタート・ストップなどは見ない */
    }
    uint8_t ch = st & 15U;
    uint8_t ty = st & 0xF0U;
    int p = part_of_channel(ch);
    if (ch == CH_CTRL) {
        if (ty == MIDI_CC)
            control_ctrl(m->d1, m->d2);
        else if (ty == MIDI_NOTE_ON && m->d2) {
            if (m->d1 <= 2)
                rec_start(m->d1);
            else
                duck_trigger(m->d2);
        }
        return;
    }
    if (p < 0)
        return;
    switch (ty) {
    case MIDI_NOTE_ON:
        if (m->d2 == 0)
            goto off;
        if (p == PT_DRUM)
            drum_note_on(ch, m->d1, m->d2);
        else
            part_note_on((unsigned)p, ch, m->d1, m->d2);
        break;
    case MIDI_NOTE_OFF:
    off:
        if (p == PT_DRUM)
            drum_note_off(ch, m->d1);
        else
            part_note_off((unsigned)p, ch, m->d1);
        break;
    case MIDI_CC:
        if (m->d1 < 128)
            control_part((unsigned)p, ch, m->d1, m->d2);
        break;
    case MIDI_PROGRAM:
        if (p < PT_DRUM)
            set_program((unsigned)p, m->d1);
        break;
    case MIDI_PITCH_BEND:
        s_bend[ch] = (int16_t)((((int)m->d2 << 7) | m->d1) - 8192);
        bend_update(ch);
        break;
    default:
        break;                           /* アフタータッチは使わない */
    }
}

#ifndef SYNTH_GUEST
/* ------------------------------------------------------------------ 画面へ */

const char *synth_prog_name(unsigned part, uint8_t *prog)
{
    if (part >= PT_DRUM) {
        *prog = 0;
        return "KIT 1    ";
    }
    *prog = s_p[part].prog;
    return s_p[part].pp->name;
}

void synth_wave_view(unsigned part, struct wave_view *w)
{
    w->data = 0;
    w->len = 256;
    w->region_start = 0;
    w->region_len = 0;
    if (part >= PT_DRUM) {
        w->data = &wave_ram_image[PG_BREAK << 8];
        w->len = 8192;
        w->region_start = (uint8_t)(s_slice_cur * 32);
        w->region_len = 32;
        return;
    }
    const struct part *P = &s_p[part];
    const struct patch *pp = P->pp;
    switch (pp->wave) {
    case W_MORPH:
        w->data = fine_series[series_of(P)][P->cc[CC_MORPH] >> 1];
        break;
    case W_COARSE: {
        unsigned idx = ((unsigned)P->cc[CC_MORPH] * s_cs_n[pp->src]) >> 7;
        unsigned pg = s_cs_page[pp->src] + idx;
        if (pp->src == CS_GLYPH || pp->src == CS_CODE)
            w->data = STG_PTR(STG_BUILD + (pg - s_cs_page[pp->src] + (pp->src == CS_CODE ? 8U : 0U)) * 256U);
        else
            w->data = &wave_ram_image[pg << 8];
        break;
    }
    case W_FIXED:
        w->data = &wave_ram_image[(unsigned)s_fixed[pp->src].page << 8];
        break;
    case W_SCAN:
        w->data = &wave_ram_image[(unsigned)(uint8_t)(P->cc[CC_SCAN] * 2) << 8];
        break;
    default: {
        unsigned src = tex_src();
        if (src <= SRC_REC1)
            w->data = STG_PTR(src ? STG_REC1 : STG_REC0);
        else
            w->data = &wave_ram_image[(unsigned)s_src_page[src] << 8];
        w->len = 8192;
        w->region_start = (uint8_t)(P->cc[CC_GSTART] * 2);
        w->region_len = (uint8_t)((P->cc[CC_GLEN] + 1) * 2 - 1);
        break;
    }
    }
}

#endif
/* ------------------------------------------------------------------ 起動 */

/* 文字 ROM の字形（4 字で 256 標本。点を標本の高低に）と、このカートリッジの命令の byte を、粗い列の
 * GLYPH・CODE の頁に置く（Staging RAM の STG_BUILD に作り、画面もそこを読む） */
SIZED static void build_data_tables(void)
{
    static const char text[] = "FC85PERFORM1985LIVEWAVEDATAGLYPHTEXTSIGNAL0123456789";
    uint8_t *g = STG_PTR(STG_BUILD);
    int have_glyph = bios_version() >= 2;
    for (unsigned t = 0; t < 8; t++) {
        unsigned sum = 0;
        for (unsigned c = 0; c < 4; c++) {
            const volatile uint8_t *rows = 0;
            if (have_glyph) {
                int found = 0;
                rows = (const volatile uint8_t *)bios_glyph((uint8_t)text[(t * 4 + c) % (sizeof text - 1)], &found);
            }
            for (unsigned r = 0; r < 8; r++) {
                uint8_t bits = rows ? rows[r * 2] : (uint8_t)(r & 1 ? 0xF0 : 0x0F);
                for (unsigned b = 0; b < 8; b++) {
                    uint8_t s = (bits & (0x80U >> b)) ? 216 : 40;
                    g[t * 256 + c * 64 + r * 8 + b] = s;
                    sum += s;
                }
            }
        }
        /* 直流を除く（平均を 128 に） */
        int off = 128 - (int)(sum >> 8);
        for (unsigned k = 0; k < 256; k++) {
            int s = g[t * 256 + k] + off;
            g[t * 256 + k] = (uint8_t)(s < 1 ? 1 : s > 255 ? 255 : s);
        }
    }
#ifdef SYNTH_GUEST
    const uint8_t *code = D_synth_midi;     /* 決闘のプログラムの命令：どちらのソフトでも同じ音色に */
#else
    const uint8_t *code = (const uint8_t *)(uintptr_t)synth_midi;
#endif
    for (unsigned t = 0; t < 8; t++) {
        unsigned sum = 0;
        for (unsigned k = 0; k < 256; k++)
            sum += code[t * 512 + k];
        int off = 128 - (int)(sum >> 8);
        for (unsigned k = 0; k < 256; k++) {
            int s = code[t * 512 + k] + off;
            g[(8 + t) * 256 + k] = (uint8_t)(s < 1 ? 1 : s > 255 ? 255 : s);
        }
    }
    doc_load_wave(0, PG_C_GLYPH << 8, STG_BUILD, 2048);
    doc_load_wave(0, PG_C_CODE << 8, STG_BUILD + 2048, 2048);
}

SIZED void synth_init(void)
{
    s_doc = (uint8_t)doc_present();
    for (unsigned c = 0; c < 16; c++) {
        s_brange[c] = 2;
        s_rpn[c][0] = s_rpn[c][1] = 127;   /* RPN なし */
    }
    s_xcc[XC_MASTER] = 110;
    s_xcc[XC_DUCK_DEPTH] = 0;
    s_xcc[XC_DUCK_REL] = 80;                  /* 23 dB から約 0.3 秒で戻る */
    s_xcc[XC_DUCK_KICK] = 127;
    s_master_att = cc2att[110];
    for (unsigned i = 0; i < NOSC; i++) {
        s_v[i].part = 0xFF;
        s_v[i].pe_pos = 0xFFFF;
    }
    for (unsigned p = 0; p < NPART; p++) {
        s_p[p].pp = p < PT_DRUM ? &s_patches[p][0] : &s_tex[0];
        part_reset_cc(p);
    }
    s_p[PT_BASS].mpage = PG_MORPH;
    s_p[PT_LEAD].mpage = PG_MORPH + 2;
    s_p[PT_PAD].mpage = PG_MORPH + 4;
    if (s_doc) {
        /* 止めて、自分の CA に置く（DOC の走査は BIOS の 16 のまま） */
        for (unsigned o = 0; o < NOSC; o++) {
            s_fc[o] = 0xFFFF;
            s_ptr[o] = s_siz[o] = 0xFF;
            if (HELD(o))                    /* 前のプログラムから鳴ったまま */
                continue;
            REG_DOC_VOLUME(o) = 0;
            REG_DOC_CONTROL(o) = CTL(DOC_CTL_HALT, o);
            s_ctl[o] = CTL(DOC_CTL_HALT, o);
        }
#ifdef SYNTH_GUEST
        for (unsigned at = 0; at < 0x10000UL; at += 0x4000U) {
            fab_to_staging(STG_CHUNK, &wave_ram_image[at], 0x4000);
            doc_load_wave(1, (uint16_t)at, STG_CHUNK, 0x4000);
        }
#else
        /* 波形 RAM の像を 32 KiB ずつ Staging RAM へ写して運ぶ。前の半分の頭 16 KiB（REC0・REC1）は、
         * そのまま源の元として Staging に残す */
        fab_to_staging(0x0000, &wave_ram_image[0], 0x8000);
        doc_load_wave(0, 0x0000, 0x0000, 0x8000);
        fab_to_staging(0x8000, &wave_ram_image[0x8000], 0x8000);
        doc_load_wave(0, 0x8000, 0x8000, 0x8000);
#endif
        build_data_tables();
    }
    for (unsigned p = 0; p < PT_DRUM; p++)
        set_program(p, 0);
    s_p[PT_DRUM].nv = 0;
    s_v[0].n = 2;
    s_v[2].n = 2;
    s_v[4].n = 1;
    s_v[5].n = 1;
    for (unsigned i = 0; i < 6; i++)
        s_v[i].part = PT_DRUM;
    for (unsigned p = 0; p < NPART; p++)
        for (unsigned k = 0; k < 4; k++)
            g_view.note[p][k] = 0xFF;
}
