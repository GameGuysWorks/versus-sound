/* vs.h：VERSUS（仮の題）の部品の間の約束（README.md）。
 *
 * 画面は「機械どうしの掛け合い」を、1985 年の音楽のワークステーションの画面として見せる（README.md §06）。
 * ACRTC の分割画面で 3 つに分ける：上の帯（字）、基本画面（番の札、点、スコープ、呼びと返しのステップの格子、
 * 見える音（帯 16 本の柱と席の計り））、下の帯（MIDI の便りを 16 進で流す窓。縦のハードのスクロール）。色は
 * HBlank の割込みでパレットを段と行ごとに替え、縦の階調を付ける（raster.c）。音は DOC（太鼓・ベース・旋律）と ADPCM（声の
 * 切れ端）。MIDI は ACIA の割込みを自分で受け、受けた byte をそのまま OUT に流し（ソフトのスルー）、自分の便りは
 * 便りの区切りで足す（midiio.c）。
 */
#ifndef VS_H
#define VS_H

#include <stdint.h>

#include "data.h"

/* ---------------------------------------------------------------- 画面（画面の y は 0〜191） */
#define TOP_RASTER   43U                /* 画面の y＝0 のラスタ（video.h の VIDEO_TOP_RASTER） */
#define HUD_H        16U                /* 上の帯（上画面、DN 0） */
#define BASE_H       146U               /* 基本画面（DN 1） */
#define MON_H        30U                /* 下の帯（下画面、DN 2。便りの 3 行） */
#define MON_LINES    3U
#define BASE_Y0      HUD_H              /* 16 */
#define MON_Y0       (HUD_H + BASE_H)   /* 162 */
#define RASTER_FOR(y) (TOP_RASTER + (unsigned)(y) - 2U)   /* その y から色を替えるとき比べるラスタ */

/* 基本画面の中の段（基本画面の行。画面の y は BASE_Y0 を足す） */
#define ST_Y         0U                 /* 番の札・点・スコープ（30 行） */
#define CAPA_Y       30U                /* 呼びの格子の見出し（10 行） */
#define GRIDA_Y      40U                /* 呼びの格子（4 段×8 行） */
#define CAPB_Y       72U                /* 返しの格子の見出し */
#define GRIDB_Y      82U                /* 返しの格子 */
#define VIS_Y        114U               /* 見える音（32 行） */
#define ROW_H        8U                 /* 格子の 1 段（升は 6 行。上下 1 行ずつ空ける） */
#define CELL_H       6U
#define GRID_X       44                 /* 格子の左（語の境目） */
#define STEP_PX      24                 /* 1 ステップの幅 */
#define CELL_W       20                 /* 升の幅（5 語） */

/* 見える音の段（基本画面の行） */
#define VIS_BASE     (VIS_Y + 29U)      /* 帯の柱の下の行（143） */
#define VIS_RULE     (VIS_Y + 30U)      /* 下の罫（144） */
#define VIS_X0       GRID_X             /* 帯 b の柱は x＝44＋12b から 11 画素（格子の 1 ステップに 2 本。間は 1 画素） */
#define VIS_PITCH    12
#define VIS_W        11
#define MTR_BASE     (VIS_Y + 20U)      /* 席の計り（左の 4 本）の下の行（134） */
#define MTR_ROWS     15U
#define MTR_X0       2                  /* 席 k の計りは x＝2＋10k から 8 画素 */
#define MTR_PITCH    10
#define MTR_W        8
#define MTR_LAB      (VIS_Y + 22U)      /* 席の番号の字（136〜142） */
#define OUT_X0       241                /* 出口の計り（右の 1 本。8 画素） */
#define VIS_N        (16U + 4U + 1U)    /* 柱の数：帯 16、席 4、出口 1 */

/* VRAM（語番地。どの画面も 1 行 64 語） */
#define MW           64U
#define VRAM_HUD     0U                                   /* 上画面 16 行 */
#define VRAM_BASE    (VRAM_HUD + MW * HUD_H)              /* 1024：基本画面 146 行 */
#define VRAM_MON     (VRAM_BASE + MW * BASE_H)            /* 10368：下画面の輪 12 枠×10 行 */
#define MON_SLOTS    8U                                   /* 輪の枠（行）の数。頭の 4 枠を後ろに写す */
#define MON_ROWS     ((MON_SLOTS + 4U) * 10U)             /* 120 */
#define VRAM_BACK    (VRAM_MON + MW * MON_ROWS)           /* 18048：裏の組み立て場（基本画面と同じ形） */
#define VRAM_FONT    (VRAM_BACK + MW * BASE_H)            /* 27392：字の型（明るい字。32 字×8 行×3 段） */
#define VRAM_FONTD   (VRAM_FONT + MW * 24U)               /* 28928：字の型（暗い字） */
#define VRAM_WORDS   (VRAM_FONTD + MW * 24U)              /* 30464 */

/* パレットの番号。8〜15 は、格子の段ではグラフィックカーソル（番号を $F と XOR）の色にもなる。見える音の段では
 * 同じ番号を別の色に使う（ラスタで替える） */
enum {
    C_BG = 0,       /* 地（上の帯・番の札の段・見出し・見える音の段では、ラスタで縦の階調） */
    C_RULE = 1,     /* 枠と罫（拍で光る） */
    C_CELL = 2,     /* 空の升 */
    C_ON = 3,       /* 打った升・札の地の席の色（段ごとにラスタで替える） */
    C_DIM = 4,      /* 暗い字 */
    C_WARN = 5,     /* 遅れた返し */
    C_ERR = 6,      /* 外した返し */
    C_TGT = 7,      /* 返す的の縁 */
    C_TR0 = 8,      /* スコープの線 3 本（8〜10。明るさを回す） */
    C_BLOCK = 13,   /* 番の札の地 */
    C_INK = 14,     /* 番の札の字 */
    C_TEXT = 15,    /* 字 */
    /* 見える音の段 */
    C_VBAR = 2,     /* 帯の柱と出口の計り（行ごとに色を替えて縦の階調） */
    C_VPEAK = 3,    /* 山の印 */
    C_M0 = 8,       /* 席 0〜3 の計り（8〜11。席の色の縦の階調） */
    C_G0 = 5,       /* 聞いたほかの席 0〜2 の音の柱（5〜7。席 3 は C_G3）。自分の柱より暗い席の色 */
    C_G3 = 12,
};

/* ---------------------------------------------------------------- 拍と役 */
#define CLK_BAR      96U        /* 1 小節の MIDI クロック（4/4、1 拍 24） */
#define CLK_SLOT     12U        /* 8 分の 1 枠 */
#define SLOTS        8U
#define LATE_CLK     3U         /* 遅れて打つときのずれ（32 分） */
#define JUDGE_CLK    7U         /* 判定を出す枠の中のクロック */

enum { R_GROOVE, R_CALL, R_ANSWER, R_LISTEN, R_WATCH };
enum { J_NONE, J_GOOD, J_LATE, J_MISS, J_EXTRA };
enum { O_NONE, O_GOOD, O_LATE, O_WRONG, O_DROP, O_EXTRA };    /* CPU が決めた返しの出来 */

/* 操作のチャンネル（16 チャンネル目）のコントロールチェンジ（README.md §03） */
#define CTL_STATUS   0xBFU
#define CC_ENUM      102U       /* 席を数える：受けた値を自分の席にし、値＋1 を次へ流す */
#define CC_UNITS     103U       /* 台数 1〜4 */
#define CC_SECTION   104U       /* 展開（節の難しさ）0〜3 */
#define CC_TEMPO     105U       /* 内の時計の速さ：BPM＝60＋値 */
#define CC_RUN       106U       /* 64 以上で内の時計で進める、未満で止める */
#define CC_SEAT      107U       /* 席を直に決める（数を足さずに流す） */
#define CC_BACKING   108U       /* 64 以上で、番でない小節に薄い伴奏を鳴らす（既定は鳴らす） */
#define CC_SKILL0    110U       /* 110〜113：席 0〜3 のうまさ（0〜127） */
#define CC_VOL0      25U        /* 25〜28：席 0〜3 の音の大きさ（0〜127。どの席も 4 つとも覚える） */
#define CC_ALL_OFF   120U

/* 席のチャンネル（席 s は 5＋s チャンネル目。決闘と同じ。1〜4・10〜14 は曲。band.h）で送る便り */
#define SEAT_CH0     4U
#define NOTE_BASE    60U        /* 打つ：ノート 60＋種類−1（種類 1〜4） */
#define CC_JUDGE     20U        /* 返しの判定：値＝枠×8＋J_* */
#define CC_BARSCORE  21U        /* 返しの小節の出来（0〜127） */

/* ---------------------------------------------------------------- main.c */
extern uint8_t v_seat, v_units, v_section, v_bpm, v_play, v_ext;
extern uint8_t v_skill[4];
extern int16_t v_bar;
extern uint8_t v_clk;
extern uint8_t v_role, v_caller, v_resp, v_pat;
extern uint16_t v_score, v_chain;
extern uint8_t v_heard_n;
extern uint8_t v_exp[SLOTS];
extern uint8_t v_bar_good, v_bar_exp;
extern uint32_t v_lines;
static inline unsigned clk_in_beat(void)
{
    unsigned c = v_clk;
    return c - 24U * ((c * 683U) >> 14);    /* v_clk mod 24 */
}
unsigned game_call_at(int bar, unsigned slot);  /* 型の表で小節 bar に呼ぶはずの音（人物の先回り。0 はなし） */
uint16_t game_phase(void);      /* 小節の中の位置（クロック×256＋クロックの中の割合。0〜24575） */
extern uint16_t v_mus_line;     /* 曲の番を前に進めたラスタ */
void music_run(unsigned rl);
void music_step(void);
/* 曲の番。長い仕事の区切りごとに呼ぶ。前から約 0.6 ms たっていなければ、比べるだけで戻る */
static inline void music_poll(void)
{
    unsigned rl = REG_VIDEO_LINE & 0x1FFU;
    if ((uint16_t)(rl - v_mus_line) >= 10U)     /* フレームの頭で小さくなったときも通す（数え直すのは music_run） */
        music_run(rl);
}
unsigned game_ext_bpm(void);    /* 外のクロックの速さ（BPM） */

/* ---------------------------------------------------------------- midiio.c */
void mio_init(void);
int mio_idle(void);                                  /* 送るものが残っていない */
void prog_boot(void);                                /* prog.c：決闘のプログラムとの行き来 */
void prog_control(unsigned v);
int mio_rx(void);                                   /* 受けた byte。なければ −1 */
void mio_send(uint8_t status, uint8_t d1, uint8_t d2, uint8_t len);
extern uint16_t v_rx_bytes, v_tx_bytes, v_own_msgs, v_rx_lost, v_own_lost, v_thru_lost;

/* ---------------------------------------------------------------- sound.c */
void snd_init(void);
void snd_tick(void);                                 /* 約 4 ms ごと */
void snd_frame(void);                                /* 1 フレームに 1 回（ADPCM） */
void snd_hit(unsigned type, unsigned vel, unsigned sour);   /* 自分の席の楽器で鳴らす */
void snd_all_off(void);
void snd_seat(void);                                 /* 席が替わったら、声と波形を置き直す */
void snd_parts(void);                                /* 受け持つ部が替わった（band_set_mask の後に） */
unsigned snd_bands(uint8_t *out, unsigned half);     /* 帯 half, half＋2, … の高さ（0〜VIS_ROWS 行）。戻りは snd_rows と同じ */
unsigned snd_rows(void);                             /* いちばん大きな声の高さ（0〜VIS_ROWS 行） */
void snd_rx_note(unsigned ch, unsigned type, unsigned vel); /* ほかの席のノートを聞いた（見える音の帯の形） */
unsigned snd_ghost(uint8_t *out, uint8_t *who, unsigned half);  /* ほかの席の音の帯 half, half＋2, … と席。なければ 0 */
#define GHOST_DIM    2U                              /* ほかの席の音は、同じ強さの自分の音より 2 行（4 dB）低く見せる */
#define VIS_HOLD     5U                              /* 見える音の高さが下がり始めるまでのフレーム */
#define VIS_FALL_Q   1U                              /* そのあと 1 フレームに高さの 1/16 を下げる。少なくともこれだけ（1/4 行） */
extern uint8_t v_doc;
extern uint8_t v_vol[4];                             /* 席ごとの音の大きさ（CC_VOL0） */
unsigned snd_vol(unsigned seat, unsigned v);         /* 強さ v に席の音の大きさを掛ける（見せる側も同じに） */
extern uint8_t v_vlev[9];                            /* DOC の声ごとの大きさ（0〜255）：掛け合いの 5 つと曲の 4 つ */
extern uint8_t v_vox_rows;                           /* 声の切れ端のいちばん高い帯（行。止めて下げている高さを含む） */
extern uint8_t v_snd_gen;                            /* ほかの席のノートを聞くと 1 つ進む */

/* ---------------------------------------------------------------- gfx.c（画面） */
enum { M_CUE, M_REC, M_MON, M_PLAY, M_STBY, M_STOP };       /* 番の札（README.md §06。言葉は仮） */
enum { SRC_NONE, SRC_TX, SRC_RX, SRC_ROM };                 /* 呼びの格子の出どころ */
enum { K_GOOD = 1, K_LATE, K_ERR };                          /* 返しの格子の打の形 */
void gfx_init(void);
int gfx_poll(void);                                  /* 主のループから。DMA の終わりを見る */
void gfx_vblank(void);                               /* フレームが変わったとき */
int gfx_building(void);
void gfx_build_step(void);                           /* このフレームの描く列を少しずつ作る */
void scr_bar(void);                                  /* 小節の頭（main の状態から格子と札を組む） */
void scr_call(unsigned slot, unsigned type, unsigned src);     /* 呼びの格子に打を置く */
void scr_answer(unsigned slot, unsigned type, unsigned kind);  /* 返しの格子に打を置く */
void scr_judge(unsigned slot, unsigned j);           /* 返しの判定（自分のか、聞いたもの） */
void scr_hit(unsigned type, unsigned vel, unsigned sour, unsigned grid);   /* 自分の音（スコープと段の光） */
void scr_beat(unsigned downbeat);
void scr_midi(unsigned tx, uint8_t status, uint8_t d1, uint8_t d2, unsigned len);   /* 便りの窓に 1 行 */
void scr_dirty(void);                                /* 席・台数・時計が変わった */
void scr_rx_note(unsigned ch, unsigned type, unsigned vel);    /* ほかの席のノートを聞いた（席の計り） */
void scr_repaint_all(void);
extern uint16_t v_draws, v_dma_err, v_repaints, v_vram_lost;
extern uint8_t v_mode;

/* 画面の様子（gfx.c が書き、raster.c が色の表を作るのに読む） */
struct look {
    uint8_t seat_a, seat_b;         /* 呼び・返しの格子の席（0xFF はなし） */
    uint8_t flash[2][4];            /* 格子の段の光（0〜12） */
    uint8_t block;                  /* 番の札の明るさ（0 暗い、1 中、2 明るい） */
    uint8_t block_flash;            /* 札の光（0〜12） */
    uint8_t block_kind;             /* 光の色：0 白、1 遅れ、2 外し */
    uint8_t beat;                   /* 罫の光（0〜8） */
    uint8_t trace;                  /* いちばん新しいスコープの線（0〜2） */
    uint8_t step;                   /* 今のステップ（0〜7。0xFF は止まっている） */
    uint8_t verdict[SLOTS];         /* ステップの判定（J_*。外した的の縁を赤く） */
    uint8_t rx_led, tx_led;         /* 便りの灯（0〜8） */
    uint16_t mon_top;               /* 下画面の輪のいちばん上の行（0〜79） */
    uint8_t mon_seat[MON_SLOTS];    /* 輪の枠の字の色：0〜3 は席、4 は操作、5 は白 */
    uint8_t head;                   /* 小節の頭で見出しの帯を光らせる（0〜8） */
    uint8_t glow;                   /* 自分が打つと見える音の段の床を光らせる（0〜4） */
    uint8_t shown_a, shown_b;       /* 描き終えた画面の呼び・返しの席（色の表はこちらに合わせる。字と升を描き
                                     * 終えるまで、前の席の色のまま） */
};
extern struct look g_look;

/* よく回る関数は Main RAM に置く（カートリッジの ROM は 1 語ごとに 1 クロック待つ。始めに .data と一緒に写る） */
#define HOT __attribute__((section(".data.hot"), noinline))
#define COLD __attribute__((cold))      /* 起動の 1 回だけ走る関数：小さく組む（カートリッジの窓の残りのため） */
#define HOT_INL __attribute__((section(".data.hot")))      /* 同じファイルの中では埋め込んでよいもの */

/* 描く列の道具 */
void g_color(unsigned c);
void g_line(int x0, int y0, int x1, int y1);
void g_rect(int x0, int y0, int x1, int y1);
void g_box(int x0, int y0, int x1, int y1);
void g_circle(int x, int y, int r);
void g_fill(unsigned addr, unsigned words, unsigned rows, unsigned c);
void g_page(unsigned addr);                          /* 原点を画の型の頁に（256×192 を描ける） */
void g_reset(void);                                  /* 列の頭：色と原点の写しを捨てる */
void g_text(unsigned base, int x, int y, const char *s);    /* 明るい字（色 15）。x は 4 の倍数 */
void big_char(int x, int y, char c, int sc);         /* 大きな字（今の色。sc 倍） */
uint16_t *g_room(unsigned n);                        /* 列に n 語を直に書く所 */
void g_end(uint16_t *p);
uint16_t *g_dwt(unsigned addr, unsigned words, unsigned rows);  /* 語番地 addr に DWT で書く。語を書く所（g_end まで） */
void g_copy_rect(unsigned dst, unsigned src, unsigned words, unsigned rows);   /* VRAM の中で写す（CPY） */
void g_copy_op(unsigned dst, unsigned src, unsigned words, unsigned rows, unsigned op);    /* 演算つき（SCPY。ACRTC_OPM_*。0 は CPY） */
unsigned g_left(void);                               /* 列の今の区切りに書ける語の数 */
#define G_AM         0x0040U                         /* 図形の命令に足す：領域の外は描かない */
void gfx_reinit(void);
int scope_sample(unsigned which, int8_t *out, unsigned n, unsigned gain);  /* 0 自分の音、1 聞いた音 */
#define SCOPE_NORM 0x100U                            /* scope_sample：音量によらず振れをそろえる */
unsigned scope_level(unsigned which);                /* 今の音量（0〜255） */
void scope_tick(unsigned which);
struct gridv {
    const uint8_t *a, *tgt, *hit, *hitk, *verdict;
};
void scr_gridv(struct gridv *g);
const char *scr_voice(unsigned seat, unsigned type);
const char *scr_mode_word(void);

/* ---------------------------------------------------------------- views.c（画の型） */
enum { VIEW_DESK, VIEW_BARS, VIEW_RING, VIEW_STRIPE, VIEW_SCOPE, VIEW_GRID, VIEW_TYPE, VIEW_WIRE, VIEW_ECHO,
       VIEW_ZOOM, VIEW_ROAD, VIEW_DUEL, VIEW_RALLY, VIEW_DIVE, VIEW_DRIVE, VIEW_CLASH, VIEW_RANGE, VIEW_TAPE,
       VIEW_COUNT };
#define VIEW_ISSC(v) ((v) >= VIEW_RALLY)                       /* 章の場面（scenes.c） */
#define VIEW_PAGED(v) ((v) >= VIEW_ROAD)                       /* 2 つの頁を交互に描いて替える型（views3d.c と scenes.c） */
#define CC_VIEW      109U       /* 画の型（全部の席） */
#define CC_VIEW0     114U       /* 114〜117：席 0〜3 だけの画の型 */
#define VIEW_ROWS    192U
extern uint8_t v_view, v_view_want;
extern uint16_t v_view_flips;
void view_init(void);                                /* 起動：型の色の表（raster_init の後） */
void view_request(unsigned view);                    /* 次の拍の頭で替える（止まっているときはすぐ） */
void gfx_flipped(void);                              /* gfx.c：頁を替えた時を覚える */
int view_drawing(void);                              /* この列は画の型を描く */
int view_build(void);                                /* 1 段描く。このフレームの列が終わったら 0 */
void view_frame(int idle);                           /* 毎フレーム（idle は前の列を描き終えた） */
int view_ahead(void);                                /* 場面：次の 1 枚を、頁を替える前に書き始める（だめなら 0） */
void view_flip(void);                                /* そのとき：描き終えた 1 枚の頁を見せる */
void view_reinit(void);
void view_refresh(void);
void view_hit(unsigned type, unsigned vel, unsigned sour);
void view_rx(unsigned ch, unsigned type, unsigned vel);
void view_beat(unsigned downbeat);
void view_cue(void);                                 /* 拍の 3 クロック前：頼まれた型を描き始める */
unsigned view_tab(void);                             /* 色の表を組む型 */
unsigned view_table(uint16_t *top, uint16_t *w, uint16_t *first, unsigned max_words);
void view_aux(void);                                 /* コマンドの DMA が止まっている間に（gfx_poll）：残の型の記録 */
uint16_t *view_t_at(unsigned y, unsigned n);         /* 色の表に行 y で n 色を替える割込みを足し、色の対を書く所（入らなければ 0） */
uint16_t *view_t_blk(uint16_t first, const uint16_t *w, unsigned nw, unsigned nirq);   /* 組んでおいた表を写す */
const uint16_t *view_t_pos(void);                    /* いま組んでいる表の、次に書く所 */
unsigned view_page(void);                            /* 見せている頁 */

/* ---------------------------------------------------------------- views3d.c（3D の型。views.c が呼ぶ） */
void v3_init(void);                                  /* 起動：色の表 */
void v3_fresh(unsigned view);                        /* 新しく入る型の様子を空に */
int v3_full(unsigned view, unsigned pg, unsigned pi, unsigned step);    /* 頁 pg（番号 pi）に地を描く 1 段。続きは 1 */
int v3_frame(unsigned view, unsigned pg, unsigned pi, unsigned shown, unsigned step);   /* 見えていない頁に 1 枚の 1 段 */
void v3_table(unsigned view, uint16_t *top);
void v3_beat(unsigned downbeat);
void v3_text(void);                                  /* 文字 ROM が替わった：字を描き直す */

/* ---------------------------------------------------------------- scenes.c（章の場面。views.c が呼ぶ） */
void sc_fresh(unsigned view);
int sc_full(unsigned view, unsigned pg, unsigned pi, unsigned step);    /* 頁 pg に地の絵を運ぶ 1 段。続きは 1 */
int sc_frame(unsigned view, unsigned pg, unsigned pi, unsigned step);   /* 見えていない頁に 1 枚の 1 段 */
void sc_table(unsigned view, uint16_t *top);
void sc_beat(unsigned downbeat);
void sc_note(unsigned view, unsigned seat, unsigned type, unsigned sour);   /* 自分か、聞いたほかの席の打 */
void sc_text(void);
int sc_ready(void);                                  /* 絵を運び終えた */
void sc_shown(unsigned pi);                          /* 頁 pi を見せた */
extern uint8_t sc_fine[2];

/* ---------------------------------------------------------------- fx.c（線の型の DSP、残の型の Temporal RAM） */
void fx_init(void);                                  /* 起動：DSP にプログラムを読み込み、68000 の版と突き合わせる */
void fx_park(void);                                  /* DSP をリセットに留める（線の型でないとき） */
/* 頂点 n 個（x, y, z）を角 a・b・c（256 で 1 回り）で回して透視し、out に ACRTC の論理座標 (X, Y) を n 組書く。
 * DSP が答えれば 1、68000 で回したら 0。チャネル 1 を使うので、コマンドの DMA が止まっているときに呼ぶ */
int fx_xform(const int16_t *v, unsigned n, unsigned a, unsigned b, unsigned c, int16_t *out);
void fx_echo_reset(void);                            /* Temporal RAM のポインタを 0 に */
/* 語番地 now の矩形（64×32 画素）を記録し、back フレーム前の記録を語番地 to の矩形に描き戻す（back が 0 なら記録
 * だけ）。色の番号に flip を XOR する（下位 4 bit を画素ごとに）。始めたら 1 */
int fx_echo(uint32_t now, uint32_t to, unsigned back, unsigned flip);
void fx_poll(void);                                  /* 記録と描き戻しを 1 段進める */
int fx_busy(void);                                   /* 記録と描き戻しの途中（gfx は次の列を流さない） */
#define FX_MAXV      16U
#define FX_EC_W      16U                             /* 残の型の矩形：16 語（64 画素）×32 行 */
#define FX_EC_H      32U
#define FX_EC_RECS   64U                             /* Temporal RAM に入る記録の数 */
extern uint8_t v_dsp_ok, v_dsp_on;
extern uint16_t v_dsp_runs, v_dsp_err, v_dsp_xerr, v_fx_err, v_echo_recs;

/* ---------------------------------------------------------------- raster.c */
void raster_init(void);
void raster_frame(void);
extern const uint16_t s_seat_pal[4][5];
extern uint16_t v_raster_words, v_raster_irqs, v_raster_lines, v_raster_lmax;
uint16_t lerp12(uint16_t a, uint16_t b, int k);      /* 色の混ぜ（k は 0〜16） */

/* ---------------------------------------------------------------- 小さな道具 */
static inline int32_t muls16(int16_t a, int16_t b)
{
    int32_t r = a;
    __asm__("muls.w %1,%0" : "+d"(r) : "dmi"(b) : "cc");
    return r;
}

static inline uint32_t mulu16(uint16_t a, uint16_t b)
{
    uint32_t r = a;
    __asm__("mulu.w %1,%0" : "+d"(r) : "dmi"(b) : "cc");
    return r;
}

/* 32 bit ÷ 16 bit（商が 16 bit に入るときだけ） */
static inline int16_t divs16(int32_t num, int16_t den)
{
    int32_t r = num;
    __asm__("divs.w %1,%0" : "+d"(r) : "dmi"(den) : "cc");
    return (int16_t)r;
}

static inline uint16_t divu16(uint32_t num, uint16_t den)
{
    uint32_t r = num;
    __asm__("divu.w %1,%0" : "+d"(r) : "dmi"(den) : "cc");
    return (uint16_t)r;
}

static inline int16_t isin(uint8_t a) { return sin_tab[a]; }
static inline int16_t icos(uint8_t a) { return sin_tab[(uint8_t)(a + 64U)]; }

uint16_t rnd16(void);

#endif
