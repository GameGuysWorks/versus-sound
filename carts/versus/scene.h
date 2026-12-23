/* scene.h：章の場面の共通の仕組み（scenes.c）と、場面ごとの中身（sc_*.c）のつなぎ。
 *
 * 場面は struct scene を 1 つ出す。共通の側が、絵を運び、1 枚の頭で前に描いた所を戻し、unit を手間の区切りまで続けて
 * 呼ぶ。場面の側は、begin で様子を進めて地の写し（BG）を描き足し、unit で頁 sc_pg に描く。描いた所は sc_dirty（または
 * sc_put、sc_acc_end）で覚える。 */
#ifndef SCENE_H
#define SCENE_H

#include <stdint.h>

#include "acrtc.h"
#include "bios.h"
#include "fc85.h"
#include "vs.h"
#include "scene_data.h"

#define SC_PROF 0                       /* 1 で、仕事ごとの 68000 の手間を v_scsum に足す（測るときだけ） */

#define BG       0U                     /* 地の写し（語番地） */
#define BARQ     24576                  /* 1 小節（クロック×256） */
#define SLOTQ    3072
#define LOOK     448                    /* 描いてから見えるまでの約 2 フレームぶん、先の位置を描く（クロック×256。速さがわかるまで） */

struct scene {
    const struct scload *load;
    const struct spr *spr;
    uint8_t nload;
    uint8_t skip0, skip1;               /* 地の写しのこの行は、描き足す側が地ごと描き直す（ROM の絵に戻さない） */
    void (*fresh)(void);                /* 新しく入る */
    void (*early)(void);                /* 0 でなければ begin の前に。ここで頼んだ描きは、68000 が begin を進める間に始まる */
    void (*begin)(void);                /* 1 枚の頭：様子を進め、地の写しを描き替える */
    int (*unit)(void);                  /* 1 つの仕事。続きは 1 */
    void (*table)(uint16_t *top);
    void (*note)(unsigned seat, unsigned type, unsigned sour);  /* 番の席の打（呼ぶ小節は呼ぶ席、返す小節は返す席だけ） */
    void (*inval)(unsigned y0, unsigned y1);    /* 地の写しのこの行を ROM の絵に戻した：描き足した物を描き直す */
};

struct duo {
    uint8_t seat[2];                    /* 左と右の席 */
    uint8_t call;                       /* 呼ぶ側（0 左、1 右） */
    uint8_t ans;                        /* 返す小節 */
    uint8_t run, clk, beat, step;       /* 進んでいる、小節の中のクロック、拍、ステップ */
    int32_t p;                          /* 掛け合いの頭からの位置（クロック×256。先の位置） */
    uint16_t ex;                        /* 掛け合いの番号 */
};
extern struct duo sc_duo;
#define D sc_duo

/* 頁と、描いた所 */
extern unsigned sc_pg, sc_pi;           /* 描いている頁の語番地と番号 */
extern uint8_t sc_fine[2];              /* 頁ごとの横の細かい送り（0〜3 画素左へ。行 0〜161）。頁を替えるときに効く */
/* 頁ごとの、色の表に要ること。begin が sc_tp[sc_pi] に書き、頁を見せるときに sc_tv に写る。次の 1 枚は頁が替わる前に
 * 書き始めるので、色の表は sc_tv だけを読む */
struct sctp {
    uint8_t ph, seats;                  /* 縞の位相（0〜29）、席（2 bit ずつ） */
} __attribute__((aligned(2)));
extern struct sctp sc_tp[2], sc_tv;
extern int sc_cy0, sc_cy1;              /* 描く物を置ける行（sc_cy1 は含まない） */
extern int sc_ex0, sc_ex1, sc_ey0, sc_ey1;      /* sc_at が置いた外形 */
extern uint8_t sc_u, sc_i;              /* 1 枚の仕事の番号と、その中の番号（頭で 0） */
void sc_dirty(int x0, int y0, int x1, int y1);
void sc_restore(void);
void sc_dirty2(int x0, int y0, int x1, int y1);         /* 地の写しを描き替えた所：2 つの頁に写す */
int sc_at(unsigned base, unsigned id, int x, int y);    /* 描く物 id を頁 base に。所は sc_e* に（置いたら 1） */
void sc_put(unsigned id, int x, int y);                 /* いまの頁に置いて、所を覚える */
void sc_put_bg(unsigned id, int x, int y);              /* 地の写しに置く */
void sc_acc_new(void);                                  /* いくつかの物をまとめて 1 つの所として覚える */
void sc_acc(int x0, int y0, int x1, int y1);
void sc_put_acc(unsigned id, int x, int y);
void sc_acc_end(void);
void sc_ring(int x, int y, unsigned a, unsigned b, int rx, int ry);

/* 掛け合い */
extern uint16_t sc_fr;                  /* 様子を進めたフレーム */
extern uint8_t sc_dt;                   /* 前の 1 枚からのフレーム */
extern uint8_t sc_bt;                   /* 拍の光（8〜0） */
extern uint8_t sc_bpm;                  /* 続いた 4 拍の長さから測った速さ（まだなら 0） */
extern struct gridv sc_gv;
extern uint8_t sc_rxseat;
unsigned sc_side(unsigned seat);
void sc_seat_top(uint16_t *top);
void sc_num3(char *d, unsigned v);
void sc_str(int x, int y, const char *s, unsigned c, unsigned bg);      /* 地の写しに字の並び（地の色 bg、字の色 c） */
unsigned sc_level(unsigned seat);       /* 席の音の大きさ（0〜255。自分の席と、便りを聞いた席。ほかは 0） */
uint8_t sc_follow(unsigned c, unsigned l);      /* 計りの動き：c から l へ、速く上がってゆっくり下がる */
unsigned sc_face(unsigned hurt, unsigned fire, uint16_t f_fire, unsigned grin);     /* 顔の絵：0 ふつう、1 笑う、2 食らった、3 撃った */

/* 色の表：前に写した中身が残っていれば写さない。sc_tag は 2 つの表ごとの覚え（写したばかりなら 0xFF） */
extern uint8_t *sc_tag;
uint16_t *sc_tab(const struct sctab *t);

extern const struct scene sc_rally;     /* sc_rally.c：1 章 */
extern const struct scene sc_dive;      /* sc_dive.c：2 章 */
extern const struct scene sc_drive;     /* sc_drive.c：3 章 */
extern const struct scene sc_clash;     /* sc_clash.c：4 章 */
extern const struct scene sc_range;     /* sc_range.c：6 章 */
extern const struct scene sc_tape;      /* sc_tape.c：7 章 */

#endif
