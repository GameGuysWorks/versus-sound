/* perform.h：PERFORM の部品（main.c・synth.c・screen.c・irq.S）の間の約束。説明は README.md。 */
#ifndef PERFORM_H
#define PERFORM_H

#include <stdint.h>

#ifdef SYNTH_GUEST               /* 対戦のソフトに組み込む音源（carts/versus/band.c）：表は決闘のプログラムのものを番地で読む */
#include "guest_data.h"
#else
#include "data.h"
#endif
#include "hw.h"
#include "midi.h"

enum { NOSC = 16 };

/* 部（画面の段の順）。MIDI のチャンネルとの対応は README.md §03 */
enum { PT_BASS, PT_LEAD, PT_PAD, PT_TEX, PT_DRUM, NPART };

/* 画面の太鼓の印（8 つ） */
enum { PADI_KICK, PADI_SUB, PADI_SNARE, PADI_CLAP, PADI_CH, PADI_OH, PADI_PERC, PADI_BREAK, NPADI };

/* 画面が読む様子（synth.c が書き、screen.c が 1 フレームに 1 回読む） */
struct view {
    uint8_t act[NPART];          /* 部の動き（0〜255。音を出すと上がり、画面が下げる） */
    uint8_t pad[NPADI];          /* 太鼓の印の光（0〜255） */
    uint8_t kick;                /* キックの拍の光 */
    uint8_t dirty_prog;          /* 部ごとのビット：音色の名前を描き直す */
    uint8_t dirty_wave;          /* 部ごとのビット：波形を描き直す */
    uint8_t dirty_notes;         /* 部ごとのビット：鳴っている音が変わった */
    uint8_t note[NPART][4];      /* 鳴っている音（0xFF はなし）。画面の鍵の印 */
    uint8_t grain_pos;           /* TEX の粒の位置（0〜255。領域の中） */
    uint8_t grain_on;            /* TEX が粒で鳴っている */
    uint16_t midi_msgs;          /* 受けたメッセージの数 */
};
extern struct view g_view;

/* 波形の絵の元（screen.c が描く） */
struct wave_view {
    const uint8_t *data;         /* CPU から読める byte の列（ROM か Staging RAM）。0 なら描かない */
    uint16_t len;                /* byte の数（256 の倍数） */
    uint8_t region_start;        /* 粒の領域（len を 256 に分けた位置。始めと長さ） */
    uint8_t region_len;
};

/* synth.c */
void synth_init(void);
void synth_midi(const midi_msg_t *m);
#if defined(SYNTH_GUEST) || defined(SYNTH_SMALL)   /* 対戦のカートリッジに入る 2 つ：刻みの外の関数は小さく組む（窓の残りのため） */
#define SIZED __attribute__((cold, noinline))
#else                                       /* 単独のカートリッジ：速く（MIDI がいっぱいに来てもあふれない） */
#define SIZED
#endif

void synth_hold_give(volatile uint8_t *p);          /* 鳴らしたまま次のプログラムへ渡す声（carts/prog.h） */
void synth_hold_take(const volatile uint8_t *p);
void synth_fast(void);           /* FAST_LINES ラスタごと（約 0.5 ms） */
void synth_tick(void);           /* TICK_LINES ラスタごと（約 4 ms） */
int synth_background(void);      /* 波形の写しなど。仕事をしたら 1 */
int synth_bg_pending(void);      /* 背景の仕事があるかもしれない */
int synth_fast_needed(void);      /* 細かい刻みで動かすものがある */
int synth_fab_busy(void);        /* Fabric のチャネル 1 で源を写している */
void synth_all_off(int now);     /* 全部の音を離す（now なら止める） */
const char *synth_prog_name(unsigned part, uint8_t *prog);
void synth_wave_view(unsigned part, struct wave_view *w);
int synth_doc(void);             /* 子基板がある */
unsigned synth_rec_level(void);  /* 録っている入力の大きさ（|値−128| の山、0〜128） */

/* 録音（synth.c が始め、irq.S が録る） */
extern volatile uint8_t g_rec_on;        /* 0 なし、1 入力を待つ、2 録っている */
extern volatile uint8_t g_rec_done;      /* 1 録り終えた、3 入力が来なかった（synth.c が消す） */
extern volatile uint8_t g_rec_th;        /* 録り始める入力の大きさ（|値−128|） */
extern volatile uint8_t g_rec_step;      /* 録る間隔（ラスタ 2 か 4） */
extern volatile uint8_t g_rec_peak;      /* 入力を待つ間の入力の山（画面が下げる） */
extern volatile uint16_t g_rec_cmp;      /* 次に比べるラスタ（irq.S） */
extern volatile uint16_t g_rec_left;     /* 録る残りの標本の数。書く先の番地は USP（irq.S） */
extern volatile uint16_t g_rec_wait;     /* 入力を待つ残りの標本の数 */
extern uint8_t g_rec_slot;               /* 録っている先（0、1、2＝両方） */

/* 画面の段の色（screen.c が書き、irq.S が区切りのラスタで写す） */
extern volatile uint8_t g_lane_idx;
extern volatile uint16_t g_lane_next;    /* 次の区切りのラスタ（なければ $FFFF） */
extern uint8_t g_lane_line[LANES];
extern volatile uint16_t g_lane_col[LANES][3];
extern void (*g_video_prev)(void);

/* screen.c */
void screen_init(void);
void screen_start(void);
void screen_frame(void);         /* 1 フレームに 1 回（色の計算） */
int screen_work(int video_ok);   /* 描く仕事を少しずつ。仕事をしたら 1 */
int screen_pending(void);        /* 描く仕事があるかもしれない */
int screen_desk_step(unsigned n);        /* 卓の画面を初めから描く仕事の n 番目。続きがあれば 1 */
void screen_desk_back(void);             /* 卓の画面に戻った：色と、変わる所を描き直す */

/* 決闘（duel.c。README.md §11） */
enum {                           /* 16 チャンネル目の CC（carts/versus と同じ番号は同じ働き） */
    DC_PROG0 = 80,               /* 80〜83：席 0〜3 の LEAD の音色＋1（0 は並べ手のまま） */
    DC_GLITCH0 = 86,             /* 86〜89：席 0〜3 の呼びの乱れ */
    DC_DUEL = 90,                /* 64 以上で決闘 */
    DC_TURN = 91,                /* 番の小節の数 1〜4 */
    DC_FORM = 92,                /* 返しの形（0 は回す、1 ECHO、2 OCTAVE、3 RETRO、4 INVERT、5 THIRD） */
    DC_FOLLOW = 93,              /* 和声：何度下か（0 はなし） */
    DC_KEY = 94,                 /* 調の主音 0〜11 */
    DC_SCALE = 95,               /* 0 短調、1 長調、2 ドリア */
    DC_PARTS0 = 96,              /* 96〜99：席 0〜3 の部の組（bit は PT_*） */
    DC_ENUM = 102,               /* 席を数える：受けた値を自分の席にし、値＋1 を次へ流す */
    DC_UNITS = 103,              /* 台数 1〜4 */
    DC_SEAT = 107,               /* 席を直に決める */
    DC_VIEW = 109,               /* 決闘の間の画：0 卓の画面の格子、DC_VIEW_ROLL ピアノロールの場面。ほかの値は聞き流す */
    DC_SKILL0 = 110,             /* 110〜113：席 0〜3 のうまさ */
};
enum { DC_VIEW_ROLL = 18 };      /* carts/versus の画の型の番号の続き */
enum { SC_JUDGE = 20, SC_SCORE = 21, SC_STEP = 22 };          /* 席のチャンネル（5＋席）の CC */
enum { R_OFF, R_CUE, R_CALL, R_LISTEN, R_ANSWER, R_JUDGE, R_WATCH };
enum { J_NONE, J_GOOD, J_LATE, J_MISS, J_EXTRA, J_WRONG };
enum { DROW_CALL, DROW_ANS, DROW_PROG };
/* 決闘の画の色（パレットの 6〜13。決闘の間は太鼓の印の色を使う） */
enum { DCOL_CELL = 6, DCOL_CALL, DCOL_GOOD, DCOL_LATE, DCOL_MISS, DCOL_EXTRA, DCOL_PLAY, DCOL_PROG };
enum { DV_ROLE = 1, DV_FORM = 2, DV_SCORE = 4, DV_GRID = 8 };
#define DUEL_Q 32U
struct duel_cell {
    uint8_t row, step, note, col;
};
struct duel_view {               /* duel.c が書き、screen.c が読む（どちらも主のループ） */
    uint8_t on;                  /* 決闘の画 */
    uint8_t dirty;               /* DV_* */
    uint8_t role, form, seat, holder, cells;
    uint16_t score;
    uint8_t clear;               /* 消す行（bit は DROW_*） */
    uint8_t q_head, q_tail;
    struct duel_cell q[DUEL_Q];  /* 格子に描く打 */
};
extern struct duel_view g_duel;
void duel_init(void);
int duel_pass(midi_msg_t *m);    /* 1：音（synth_midi）に渡す */
void duel_realtime(uint8_t b);   /* クロック・スタート・コンティニュー・ストップ */
const char *duel_form_name(unsigned f);
/* 覚えた音（呼び・返し）。flags は EV_* */
struct dev {
    uint16_t pos;
    uint8_t note, vel, dur, flags;
};
enum { EV_OPEN = 1, EV_MATCHED = 2, EV_DROP = 4 };             /* まだ離していない、判定した、弾き落とす */
extern struct dev duel_call[];   /* 自分の呼び（CALL）か、聞いた呼び（LISTEN・WATCH） */
extern uint8_t v_units, v_ncall, v_role, v_phase, v_caller, v_resp, v_cur_form, v_clk;
extern int16_t v_bar;
extern uint16_t v_tc, v_tlen;
extern uint32_t v_lines;         /* 起動からのラスタの数（main.c） */

/* roll.c：決闘の場面「縦の撃ち合い × ピアノロール」（README.md §11.4） */
extern uint8_t v_roll_view;
extern uint8_t g_roll_show;      /* 場面の頁と色を見せている */
extern uint16_t g_roll_pal[12];  /* 番号 4〜15 */
void roll_clock(void);           /* duel.c から：クロック、番の頭、決闘の始め、呼びの i 番目の音、その返しの形、鳴らした、判定 */
void roll_turn(void);
void roll_reset(void);
void roll_call(unsigned i, unsigned note);
void roll_image(unsigned i, unsigned pos, unsigned note);
void roll_note(unsigned note);
void roll_judge(unsigned step, unsigned j);
int roll_active(void);           /* screen.c から：場面が画面と ACRTC を使っている */
int roll_work(void);
void roll_frame(void);           /* 段の色を決める（1 フレームに 1 回） */
void roll_lost(void);            /* 映像が止まって、戻った */
int roll_dma(void);              /* Fabric のチャネル 1 を使っている */

/* midiio.c */
extern uint8_t g_mio_buf[256];   /* 受けのリング（割込みが head、main.c が tail を書く） */
extern volatile uint16_t g_mio_head, g_mio_tail;
extern uint8_t g_mio_thru, g_mio_tie;
void mio_init(void);
void mio_send(uint8_t status, uint8_t d1, uint8_t d2, uint8_t len);
void mio_thru(int on);           /* 決闘の間のスルー */
void perf_acia_isr(void);        /* irq.S：ACIA の割込みの入口 */
void prog_boot(void);           /* prog.c：対戦のカートリッジの中の決闘として動くときの行き来（carts/prog.h） */
void prog_control(unsigned v);
int mio_idle(void);
extern volatile uint8_t v_seat;

/* irq.S */
unsigned perf_idle(unsigned line, unsigned lines);
void perf_scan_wait(void);
void perf_hbl_irq(void);

#endif
