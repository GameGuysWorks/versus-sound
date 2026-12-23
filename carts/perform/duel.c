/* duel.c：決闘（README.md §11、DR-022）。2 台（4 台まで）の PERFORM を MIDI の輪でつなぎ、旋律を投げ合う。
 *
 * 決闘は 16 チャンネル目の CC 90 で入れる（入れなければ、今までの PERFORM のまま。このファイルは何もしない）。
 * 拍は MIDI のクロック（4 分音符に 24。$FA で頭から、$F2 で途中から）で数える。番は L 小節（CC 91）。
 * 掛け合い k は「呼ぶ番」と「返す番」の 2 つで、呼ぶ席 c＝k mod 台数、返す席 r＝(k＋1) mod 台数。2 台なら
 * A が呼ぶ → B が返す → B が呼ぶ → A が返す、と回る。
 *
 * - 呼ぶ席（CALL）：並べ手の LEAD（ch 2）を自分の LEAD で鳴らし、鳴らした音を自分の席のチャンネル（5＋席）で
 *   送る。乱れ（CC 86〜89）があると音程を外して鳴らし、外した音のまま送る（崩れが線を伝わる）。
 * - 返す席は、呼ぶ番の間（LISTEN）に線から呼びを聞き取り、返す番（ANSWER）に、聞いた呼びを形（CC 92）で
 *   変え、うまさ（CC 110〜113）で崩して鳴らし、送る。並べ手の LEAD は使わない。線が切れれば返しは鳴らない。
 * - 呼んだ席は返す番の間（JUDGE）に、線から聞いた返しを、自分の呼びを同じ形で変えたものと比べて判定し、
 *   自分の席のチャンネルで CC 22（番の中の 16 分の位置）と CC 20（判定）、番の終わりに CC 21（出来）を送る。
 *   返した席はその判定を聞いて自分の点にする。
 * - 旋律を持っていない席（LISTEN・JUDGE・ほか）は、聞いている旋律に、調（CC 94・95）の中で CC 93 度下の音を
 *   自分の LEAD で重ねる（和声。線で聞いた音から作るので、線が切れれば消える。重ねた音は送らない）。
 * - 並べ手のほかの部（BASS・PAD・TEX・太鼓）は、席ごとの部の組（CC 96〜99）にある部だけを鳴らす。
 *
 * 時刻はクロックの数（番の中で 0〜L×96−1）。呼びは 16 分（6 クロック）にそろえて覚える。値はすべて [P]。
 */
#include <stdint.h>

#include "bios.h"
#include "fc85.h"
#include "perform.h"
#include "../prog.h"

enum { CLK_BAR = 96, CLK_STEP = 6, MAXEV = 48, MAXBARS = 4, LATE_CLK = 3 };
enum { CH_LEAD = 1 };
/* 16 チャンネル目の CC（DC_*）と席のチャンネルの CC（SC_*）は perform.h */

/* 返しの形 */
enum { F_AUTO, F_ECHO, F_OCTAVE, F_RETRO, F_INVERT, F_THIRD, NFORM };
static const uint8_t s_auto[4] = {F_ECHO, F_RETRO, F_INVERT, F_THIRD};
static const char *const s_form_name[NFORM] = {"AUTO  ", "ECHO  ", "OCTAVE", "RETRO ", "INVERT", "THIRD "};

/* 調の音階（半音） */
static const uint8_t s_scales[3][7] = {
    {0, 2, 3, 5, 7, 8, 10},     /* 0 短調（エオリア） */
    {0, 2, 4, 5, 7, 9, 11},     /* 1 長調 */
    {0, 2, 3, 5, 7, 9, 10},     /* 2 ドリア */
};

/* ---------------------------------------------------------------- 状態（試験がラベルで読む） */
uint8_t v_duel;                 /* 決闘を入れた */
uint8_t v_units = 2;            /* 台数 1〜4 */
uint8_t v_turn_bars = 2;        /* 番の小節の数 */
uint8_t v_form;                 /* 返しの形（F_*。0 は掛け合いごとに回す） */
uint8_t v_follow = 2;           /* 和声：何度下か（0 はなし） */
uint8_t v_key = 4;              /* 調の主音（0＝C。既定 E） */
uint8_t v_scale;                /* 0 短調、1 長調、2 ドリア */
uint8_t v_parts[4] = {0x11, 0x0C, 0x00, 0x00};   /* 席ごとの部の組（bit は PT_*）。既定は A＝BASS・太鼓、B＝PAD・TEX */
uint8_t v_skill[4] = {118, 112, 118, 112};
uint8_t v_glitch[4];            /* 呼びの乱れ */
uint8_t v_lprog[4] = {2, 1, 5, 10};              /* 席ごとの LEAD の音色＋1（0 は並べ手のまま） */
int16_t v_bar = -2;
uint8_t v_clk = CLK_BAR - 1U;
uint8_t v_play = 1;
uint8_t v_role, v_phase, v_caller, v_resp, v_cur_form;
uint16_t v_tc, v_tlen;          /* 番の中のクロック、番の長さ */
uint16_t v_score, v_chain;      /* 自分の返しの点、続けて合った数 */
uint16_t v_dj[6];               /* 自分の返しが受けた判定の数（J_*） */
uint16_t v_judged[6];           /* 自分が下した判定の数 */
uint16_t v_sent, v_wire_notes, v_answer_notes;
uint8_t v_ncall, v_nans;
uint8_t v_last_score;           /* 最後に送った出来 */

struct duel_view g_duel;

static int16_t s_turn = -1;
static uint16_t s_bar_base;     /* 番の中で今の小節の頭のクロック */
static uint8_t s_armed, s_placed;
static uint16_t s_arm_pos;
struct dev duel_call[MAXEV];             /* 自分の呼び（CALL）か、聞いた呼び（LISTEN・WATCH） */
static struct dev s_ans[MAXEV];         /* 返す音（ANSWER）か、待つ返し（JUDGE） */
static uint8_t s_ai;                    /* 返しの次の音 */
static uint8_t s_cur = 0xFF;            /* 返しで鳴らしている音 */
static uint16_t s_cur_off;
static uint8_t s_map_src[8], s_map_dst[8], s_map_n;   /* 呼びの乱れ：並べ手の鍵 → 鳴らした鍵 */
static uint8_t s_sh_src = 0xFF, s_sh = 0xFF;          /* 和声：聞いた鍵、重ねた鍵 */
static uint8_t s_rx_step;               /* 判定の CC 22 */
static uint8_t s_bar_good, s_bar_exp;   /* 判定した返しの番の出来 */

/* ---------------------------------------------------------------- 小さな道具 */
static uint16_t s_rng = 0x5EED;
static uint16_t rnd16(void)
{
    uint16_t x = s_rng;
    x ^= (uint16_t)(x << 7);
    x ^= (uint16_t)(x >> 9);
    x ^= (uint16_t)(x << 8);
    s_rng = x;
    return x;
}

static unsigned udiv(unsigned a, unsigned n)
{
    uint32_t r = a;
    __asm__("divu.w %1,%0" : "+d"(r) : "dmi"((uint16_t)n) : "cc");
    return (uint16_t)r;
}

static unsigned umod(unsigned a, unsigned n)
{
    uint32_t r = a;
    __asm__("divu.w %1,%0\n\tswap %0" : "+d"(r) : "dmi"((uint16_t)n) : "cc");
    return (uint16_t)r;
}

static unsigned step_of(unsigned pos)
{
    return udiv(pos, CLK_STEP);
}

static unsigned clamp_note(int n)
{
    while (n < 0)
        n += 12;
    while (n > 127)
        n -= 12;
    return (unsigned)n;
}

/* 調の中の度（オクターブ×7＋音階の何番目）。音階にない音は下の音階の音に寄せる */
static unsigned deg_of(unsigned note, unsigned *alter)
{
    unsigned r = note + 132U - v_key;           /* 正の数にする（オクターブは 11 だけずれる） */
    unsigned oct = udiv(r, 12);
    unsigned pc = r - ((oct << 3) + (oct << 2));
    const uint8_t *sc = s_scales[v_scale < 3 ? v_scale : 0];
    unsigned i = 6;
    while (i > 0 && sc[i] > pc)
        i--;
    *alter = pc - sc[i];
    return (oct << 3) - oct + i;
}

static unsigned note_of(int deg, unsigned alter)
{
    if (deg < 0)
        deg = 0;
    unsigned oct = udiv((unsigned)deg, 7);
    unsigned i = (unsigned)deg - ((oct << 3) - oct);
    const uint8_t *sc = s_scales[v_scale < 3 ? v_scale : 0];
    int n = (int)((oct << 3) + (oct << 2)) + sc[i] + (int)alter + (int)v_key - 132;
    return clamp_note(n);
}

/* 調の中で d 度ずらす（音階にない音は、ずれの半音を保つ） */
static unsigned deg_shift(unsigned note, int d)
{
    unsigned alter;
    int deg = (int)deg_of(note, &alter) + d;
    return note_of(deg, alter);
}

static unsigned seat(void)
{
    return v_seat & 3U;
}

static uint8_t seat_ch(void)
{
    return (uint8_t)(4U + seat());
}

static void to_synth(uint8_t status, uint8_t d1, uint8_t d2)
{
    midi_msg_t m;
    m.status = status;
    m.d1 = d1;
    m.d2 = d2;
    m.len = (status & 0xE0U) == 0xC0U ? 1 : 2;
    synth_midi(&m);
}

static void lead_on(unsigned note, unsigned vel)
{
    to_synth(0x91U, (uint8_t)note, (uint8_t)vel);
}

static void lead_off(unsigned note)
{
    to_synth(0x81U, (uint8_t)note, 0);
}

static void lead_release(void)
{
    to_synth(0xB1U, 123, 0);
}

static void tx(uint8_t ty, uint8_t d1, uint8_t d2)
{
    mio_send((uint8_t)(ty | seat_ch()), d1, d2, 2);
    v_sent++;
}

/* ---------------------------------------------------------------- 画面へ */
static void cell(unsigned row, unsigned step, unsigned note, unsigned col)
{
    uint8_t h = g_duel.q_head;
    if ((uint8_t)(h - g_duel.q_tail) >= DUEL_Q)
        return;
    struct duel_cell *c = &g_duel.q[h & (DUEL_Q - 1U)];
    c->row = (uint8_t)row;
    c->step = (uint8_t)step;
    c->note = (uint8_t)note;
    c->col = (uint8_t)col;
    g_duel.q_head = (uint8_t)(h + 1U);
}

static void view_clear(uint8_t rows)
{
    g_duel.q_tail = g_duel.q_head;      /* 前の打は古い */
    g_duel.clear |= rows;
}

static void view_role(void)
{
    g_duel.role = v_role;
    g_duel.form = v_cur_form;
    g_duel.seat = (uint8_t)seat();
    g_duel.holder = v_phase ? v_resp : v_caller;
    unsigned cells = (unsigned)v_turn_bars << 4;
    if (cells != g_duel.cells) {
        g_duel.cells = (uint8_t)cells;
        g_duel.dirty |= DV_GRID;
        view_clear(7);
    }
    g_duel.dirty |= DV_ROLE | DV_FORM;
}

static unsigned jcol(unsigned j)
{
    switch (j) {
    case J_GOOD: return DCOL_GOOD;
    case J_LATE: return DCOL_LATE;
    case J_EXTRA: return DCOL_EXTRA;
    default: return DCOL_MISS;
    }
}

/* ---------------------------------------------------------------- 覚える */
static uint16_t snap(uint16_t tc)
{
    unsigned s = udiv((unsigned)tc + 3U, CLK_STEP);
    unsigned p = (s << 2) + (s << 1);
    if (p >= v_tlen)
        p = v_tlen - CLK_STEP;
    return (uint16_t)p;
}

static void rec_on(struct dev *list, uint8_t *n, uint16_t pos, unsigned note, unsigned vel)
{
    if (*n >= MAXEV)
        return;
    if (*n && list[*n - 1].pos == pos && (list[*n - 1].flags & EV_OPEN)) {
        list[*n - 1].note = (uint8_t)note;      /* 同じ 16 分に重ねて来た：後の音にする */
        list[*n - 1].vel = (uint8_t)vel;
        return;
    }
    struct dev *e = &list[(*n)++];
    e->pos = pos;
    e->note = (uint8_t)note;
    e->vel = (uint8_t)vel;
    e->dur = 0;
    e->flags = EV_OPEN;
}

static void rec_off(struct dev *list, uint8_t n, unsigned note)
{
    for (int i = (int)n - 1; i >= 0; i--) {
        struct dev *e = &list[i];
        if ((e->flags & EV_OPEN) && e->note == note) {
            unsigned d = v_tc > e->pos ? (unsigned)v_tc - e->pos : 1U;
            e->dur = (uint8_t)(d > 255 ? 255 : d < 3 ? 3 : d);
            e->flags = (uint8_t)(e->flags & ~EV_OPEN);
            return;
        }
    }
}

static void rec_close(struct dev *list, uint8_t n)
{
    for (unsigned i = 0; i < n; i++) {
        struct dev *e = &list[i];
        if (e->flags & EV_OPEN) {
            unsigned d = v_tlen - e->pos;
            e->dur = (uint8_t)(d > 255 ? 255 : d);
            e->flags = (uint8_t)(e->flags & ~EV_OPEN);
        }
    }
}

static void sort_by_pos(struct dev *list, unsigned n)
{
    for (unsigned i = 1; i < n; i++) {
        struct dev t = list[i];
        unsigned j = i;
        while (j > 0 && list[j - 1].pos > t.pos) {
            list[j] = list[j - 1];
            j--;
        }
        list[j] = t;
    }
}

/* 呼びを形 f で変えて dst に書く（返す席と判定する席で同じ結果になる） */
static unsigned transform(const struct dev *src, unsigned n, struct dev *dst, unsigned f)
{
    unsigned alter0 = 0;
    int deg0 = n ? (int)deg_of(src[0].note, &alter0) : 0;
    for (unsigned i = 0; i < n; i++) {
        struct dev e = src[i];
        e.flags = 0;
        switch (f) {
        case F_OCTAVE:
            e.note = (uint8_t)clamp_note(e.note + 12);
            break;
        case F_RETRO: {
            int p = (int)v_tlen - (int)e.pos - (int)e.dur;
            if (p < 0)
                p = 0;
            e.pos = snap((uint16_t)p);
            break;
        }
        case F_INVERT: {
            unsigned alter;
            int d = (int)deg_of(e.note, &alter);
            e.note = (uint8_t)note_of(2 * deg0 - d, alter);
            break;
        }
        case F_THIRD:
            e.note = (uint8_t)deg_shift(e.note, 2);
            break;
        default:
            break;
        }
        dst[i] = e;
        roll_image(i, e.pos, e.note);
    }
    sort_by_pos(dst, n);
    return n;
}

/* ---------------------------------------------------------------- 和声 */
static void follow_off(void)
{
    if (s_sh != 0xFF)
        lead_off(s_sh);
    s_sh = 0xFF;
    s_sh_src = 0xFF;
}

static void follow_on(unsigned note, unsigned vel)
{
    if (!v_follow)
        return;
    follow_off();
    unsigned n = deg_shift(note, -(int)v_follow);
    lead_on(n, (vel >> 1) + (vel >> 3));
    s_sh = (uint8_t)n;
    s_sh_src = (uint8_t)note;
}

/* ---------------------------------------------------------------- 番 */
static void answer_off(void)
{
    if (s_cur != 0xFF) {
        lead_off(s_cur);
        tx(0x80U, s_cur, 0);
        s_cur = 0xFF;
    }
}

static void build_answer(void)
{
    v_nans = (uint8_t)transform(duel_call, v_ncall, s_ans, v_cur_form);
    unsigned bad = (127U - (v_skill[seat()] & 127U)) << 1;
    for (unsigned i = 0; i < v_nans; i++) {
        struct dev *e = &s_ans[i];
        unsigned r = rnd16() & 255U;
        if (r >= bad)
            continue;
        unsigned q = rnd16() & 3U;
        if (q < 2) {
            e->pos = (uint16_t)(e->pos + LATE_CLK);            /* 32 分遅れる */
        } else if (q == 2) {
            e->note = (uint8_t)clamp_note(e->note + ((rnd16() & 1U) ? 1 : -1));   /* 半音外す */
        } else {
            e->flags |= EV_DROP;                                 /* 弾き落とす */
        }
    }
    sort_by_pos(s_ans, v_nans);
    s_ai = 0;
    s_cur = 0xFF;
}

static void build_expected(void)
{
    v_nans = (uint8_t)transform(duel_call, v_ncall, s_ans, v_cur_form);
    s_bar_good = 0;
    s_bar_exp = v_nans;
}

static void judge(unsigned step, unsigned j)
{
    v_judged[j < 6 ? j : 0]++;
    roll_judge(step, j);
    if (j == J_GOOD)
        s_bar_good++;
    tx(0xB0U, SC_STEP, (uint8_t)step);
    tx(0xB0U, SC_JUDGE, (uint8_t)j);
}

static void end_turn(void)
{
    switch (v_role) {
    case R_CALL:
        rec_close(duel_call, v_ncall);
        if (s_map_n) {
            for (unsigned i = 0; i < s_map_n; i++)
                tx(0x80U, s_map_dst[i], 0);
            s_map_n = 0;
        }
        break;
    case R_LISTEN:
        rec_close(duel_call, v_ncall);
        break;
    case R_WATCH:
        if (!v_phase)
            rec_close(duel_call, v_ncall);
        break;
    case R_ANSWER:
        answer_off();
        break;
    case R_JUDGE:
        for (unsigned i = 0; i < v_nans; i++)
            if (!(s_ans[i].flags & EV_MATCHED)) {
                s_ans[i].flags |= EV_MATCHED;
                judge(step_of(s_ans[i].pos), J_MISS);
            }
        if (s_bar_exp) {
            unsigned v = udiv(((unsigned)s_bar_good << 7) - s_bar_good, s_bar_exp);
            v_last_score = (uint8_t)v;
            tx(0xB0U, SC_SCORE, (uint8_t)v);
        }
        break;
    default:
        break;
    }
    follow_off();
    if (v_role != R_OFF)
        lead_release();
}

static void turn_start(int t)
{
    end_turn();
    s_turn = (int16_t)t;
    unsigned k = (unsigned)t >> 1;
    unsigned n = v_units ? v_units : 1U;
    v_phase = (uint8_t)(t & 1);
    v_caller = (uint8_t)umod(k, n);
    v_resp = (uint8_t)umod(k + 1U, n);
    v_cur_form = v_form ? v_form : s_auto[k & 3U];
    unsigned me = seat();
    if (v_phase == 0) {
        v_ncall = 0;
        v_nans = 0;
        v_role = me == v_caller ? R_CALL : me == v_resp ? R_LISTEN : R_WATCH;
        view_clear(7);
    } else {
        if (me == v_resp) {
            v_role = R_ANSWER;
            build_answer();
        } else if (me == v_caller) {
            v_role = R_JUDGE;
            build_expected();
        } else {
            v_role = R_WATCH;
            v_nans = (uint8_t)transform(duel_call, v_ncall, s_ans, v_cur_form);       /* 返しの形を画面に */
        }
        view_clear(4);
    }
    roll_turn();
    view_role();
}

static void bar_start(int mid)
{
    if (v_bar < 0) {
        if (v_role != R_CUE) {
            end_turn();
            v_role = R_CUE;
            s_turn = -1;
            view_role();
        }
        return;
    }
    unsigned L = v_turn_bars;
    unsigned t = udiv((unsigned)v_bar, L);
    unsigned b = umod((unsigned)v_bar, L);
    s_bar_base = (uint16_t)((b << 6) + (b << 5));
    v_tlen = (uint16_t)((L << 6) + (L << 5));
    if ((int)t != s_turn && (b == 0 || mid))
        turn_start((int)t);
}

/* ---------------------------------------------------------------- クロックごと */
static void clk_event(void)
{
    v_tc = (uint16_t)(s_bar_base + v_clk);
    if (v_role <= R_CUE)
        return;
    unsigned tc = v_tc;
    if (umod(tc, CLK_STEP) == 0)
        cell(DROW_PROG, step_of(tc), 0, DCOL_PROG);
    if (v_role == R_ANSWER) {
        if (s_cur != 0xFF && tc >= s_cur_off)
            answer_off();
        while (s_ai < v_nans && s_ans[s_ai].pos <= tc) {
            struct dev *e = &s_ans[s_ai++];
            if (e->flags & EV_DROP)
                continue;
            answer_off();
            lead_on(e->note, e->vel);
            tx(0x90U, e->note, e->vel);
            s_cur = e->note;
            s_cur_off = (uint16_t)(e->pos + e->dur);
            v_answer_notes++;
            roll_note(e->note);
            cell(DROW_ANS, step_of(e->pos), e->note, DCOL_PLAY);
        }
    } else if (v_role == R_JUDGE) {
        for (unsigned i = 0; i < v_nans; i++) {
            struct dev *e = &s_ans[i];
            if (!(e->flags & EV_MATCHED) && e->pos + 7U < tc) {
                e->flags |= EV_MATCHED;
                judge(step_of(e->pos), J_MISS);
                cell(DROW_ANS, step_of(e->pos), e->note, DCOL_MISS);
            }
        }
    }
}

static void clock_tick(void)
{
    roll_clock();
    if (s_armed) {
        s_armed = 0;
        s_placed = 1;
        unsigned pos = s_arm_pos;
        int bar = 0;
        while (pos >= CLK_BAR) {
            pos -= CLK_BAR;
            bar++;
        }
        v_bar = (int16_t)bar;
        v_clk = (uint8_t)pos;
        if (v_duel) {
            bar_start(1);
            clk_event();
        }
        return;
    }
    int newbar = 0;
    if (++v_clk >= CLK_BAR) {
        v_clk = 0;
        /* 曲の位置（$FA か $F2）をまだ聞いていない：数え違えた小節で呼ばないよう、前置きの小節を繰り返す */
        if (!(!s_placed && v_bar == -1))
            v_bar++;
        newbar = 1;
    }
    if (!v_duel)
        return;                         /* 決闘でなければ数えるだけ */
    if (newbar)
        bar_start(0);
    clk_event();
}

/* ---------------------------------------------------------------- 線から聞く */
static void judge_heard(unsigned note)
{
    unsigned tc = v_tc;
    int best = -1;
    unsigned bd = 7;
    for (unsigned i = 0; i < v_nans; i++) {
        struct dev *e = &s_ans[i];
        if (e->flags & EV_MATCHED)
            continue;
        unsigned d = e->pos > tc ? e->pos - tc : tc - e->pos;
        if (d < bd) {
            bd = d;
            best = (int)i;
        }
    }
    unsigned j, step;
    if (best < 0) {
        j = J_EXTRA;
        step = step_of(snap((uint16_t)tc));
    } else {
        struct dev *e = &s_ans[best];
        e->flags |= EV_MATCHED;
        step = step_of(e->pos);
        j = e->note != note ? J_WRONG : bd <= 2 ? J_GOOD : J_LATE;
    }
    judge(step, j);
    cell(DROW_ANS, step, note, jcol(j));
}

static void wire_note(unsigned s, unsigned note, unsigned vel)
{
    unsigned holder = v_phase ? v_resp : v_caller;
    if (vel == 0) {
        if (s != holder)
            return;
        if (v_role == R_LISTEN || (v_role == R_WATCH && !v_phase))
            rec_off(duel_call, v_ncall, note);
        if (s_sh_src == note)
            follow_off();
        return;
    }
    v_wire_notes++;
    if (s != holder)
        return;
    roll_note(note);
    switch (v_role) {
    case R_LISTEN:
        rec_on(duel_call, &v_ncall, snap(v_tc), note, vel);
        roll_call(v_ncall - 1U, note);
        cell(DROW_CALL, step_of(snap(v_tc)), note, DCOL_CALL);
        follow_on(note, vel);
        break;
    case R_JUDGE:
        judge_heard(note);
        follow_on(note, vel);
        break;
    case R_WATCH:
        if (!v_phase) {
            rec_on(duel_call, &v_ncall, snap(v_tc), note, vel);
            roll_call(v_ncall - 1U, note);
        }
        cell(v_phase ? DROW_ANS : DROW_CALL, step_of(snap(v_tc)), note, v_phase ? DCOL_PLAY : DCOL_CALL);
        follow_on(note, vel);
        break;
    default:
        break;
    }
}

static void wire_cc(unsigned s, unsigned cc, unsigned v)
{
    if (cc == SC_STEP) {
        s_rx_step = (uint8_t)v;
        return;
    }
    if (cc != SC_JUDGE || v_phase == 0 || s != v_caller)
        return;
    if (v_role == R_ANSWER) {
        if (v < 6)
            v_dj[v]++;
        if (v == J_GOOD) {
            v_score = (uint16_t)(v_score + 100U);
            v_chain++;
        } else if (v == J_LATE) {
            v_score = (uint16_t)(v_score + 40U);
        } else {
            v_chain = 0;
        }
        g_duel.score = v_score;
        g_duel.dirty |= DV_SCORE;
    } else if (v_role != R_WATCH) {
        return;
    }
    unsigned note = 60;
    for (unsigned i = 0; i < v_nans; i++)
        if (step_of(s_ans[i].pos) == s_rx_step) {
            note = s_ans[i].note;
            break;
        }
    cell(DROW_ANS, s_rx_step, note, jcol(v));
    roll_judge(s_rx_step, v);
}

/* ---------------------------------------------------------------- 並べ手の音 */
static void call_on(midi_msg_t *m)
{
    unsigned src = m->d1, n = src;
    unsigned g = v_glitch[seat()];
    if (g) {
        uint16_t r = rnd16();
        if ((r & 127U) < g) {
            unsigned d = 1U + umod(r >> 8, 3);
            n = clamp_note((r & 0x80U) ? (int)n + (int)d : (int)n - (int)d);
        }
        if (((r >> 4) & 511U) < (g >> 1))
            n = clamp_note((r & 0x8000U) ? (int)n + 12 : (int)n - 12);
    }
    if (s_map_n < 8) {
        s_map_src[s_map_n] = (uint8_t)src;
        s_map_dst[s_map_n] = (uint8_t)n;
        s_map_n++;
    }
    m->d1 = (uint8_t)n;
    uint16_t pos = snap(v_tc);
    rec_on(duel_call, &v_ncall, pos, n, m->d2);
    roll_call(v_ncall - 1U, n);
    roll_note(n);
    tx(0x90U, (uint8_t)n, m->d2);
    cell(DROW_CALL, step_of(pos), n, DCOL_CALL);
}

static void call_off(midi_msg_t *m)
{
    unsigned src = m->d1;
    for (unsigned i = 0; i < s_map_n; i++)
        if (s_map_src[i] == src) {
            unsigned n = s_map_dst[i];
            s_map_n--;
            s_map_src[i] = s_map_src[s_map_n];
            s_map_dst[i] = s_map_dst[s_map_n];
            m->status = (uint8_t)(0x80U | CH_LEAD);
            m->d1 = (uint8_t)n;
            m->d2 = 0;
            rec_off(duel_call, v_ncall, n);
            tx(0x80U, (uint8_t)n, 0);
            return;
        }
}

static int part_bit(unsigned ch)
{
    switch (ch) {
    case 0: return 1 << PT_BASS;
    case 1: return 1 << PT_LEAD;
    case 2: return 1 << PT_PAD;
    case 3: return 1 << PT_TEX;
    case 9: case 10: case 11: case 12: case 13: return 1 << PT_DRUM;
    default: return 0;
    }
}

static const uint8_t s_part_ch[NPART] = {0, 1, 2, 3, 9};

static void set_lead_prog(void)
{
    unsigned p = v_lprog[seat()];
    if (p)
        to_synth(0xC1U, (uint8_t)(p - 1U), 0);
    /* 席の定位：A は左寄り、B は右寄り、C・D は中ほど */
    static const uint8_t pan[4] = {40, 88, 56, 72};
    to_synth(0xB1U, 10, pan[seat()]);
}

static void duel_set(int on)
{
    if (on == v_duel)
        return;
    mio_thru(on);                       /* 輪の次の本体へ流す（この便りと、続けて来ていたものも） */
    if (on) {
        v_duel = 1;
        roll_reset();
        lead_release();
        set_lead_prog();
        /* 席の組にない部を離す */
        for (unsigned p = 0; p < NPART; p++)
            if (p != PT_LEAD && !(v_parts[seat()] & (1U << p)))
                to_synth((uint8_t)(0xB0U | s_part_ch[p]), 123, 0);
        s_turn = -1;
        bar_start(1);
    } else {
        end_turn();
        v_role = R_OFF;
        v_duel = 0;
        s_turn = -1;
    }
    g_duel.on = v_duel;
    view_role();
}

static void control(unsigned cc, unsigned v)
{
    if (cc >= DC_PROG0 && cc < DC_PROG0 + 4U) {
        v_lprog[cc - DC_PROG0] = (uint8_t)v;
        if (v_duel && cc - DC_PROG0 == seat())
            set_lead_prog();
        return;
    }
    if (cc >= DC_GLITCH0 && cc < DC_GLITCH0 + 4U) {
        v_glitch[cc - DC_GLITCH0] = (uint8_t)v;
        return;
    }
    if (cc >= DC_PARTS0 && cc < DC_PARTS0 + 4U) {
        unsigned s = cc - DC_PARTS0;
        unsigned old = v_parts[s];
        v_parts[s] = (uint8_t)v;
        if (v_duel && s == seat())
            for (unsigned p = 0; p < NPART; p++)
                if ((old & (1U << p)) && !(v & (1U << p)) && p != PT_LEAD)
                    to_synth((uint8_t)(0xB0U | s_part_ch[p]), 123, 0);
        return;
    }
    if (cc >= DC_SKILL0 && cc < DC_SKILL0 + 4U) {
        v_skill[cc - DC_SKILL0] = (uint8_t)v;
        return;
    }
    switch (cc) {
    case DC_DUEL:
        duel_set(v >= 64);
        break;
    case DC_TURN:
        v_turn_bars = (uint8_t)(v < 1 ? 1 : v > MAXBARS ? MAXBARS : v);
        if (v_duel) {
            s_turn = -1;
            bar_start(1);
        }
        break;
    case DC_FORM:
        v_form = (uint8_t)(v < NFORM ? v : 0);
        break;
    case DC_FOLLOW:
        v_follow = (uint8_t)(v > 7 ? 7 : v);
        if (!v_follow)
            follow_off();
        break;
    case DC_KEY:
        v_key = (uint8_t)umod(v, 12);
        break;
    case DC_SCALE:
        v_scale = (uint8_t)(v < 3 ? v : 0);
        break;
    case DC_ENUM:
    case DC_SEAT:
        v_seat = (uint8_t)(v & 3U);     /* 割込みも同じ値を書く */
        if (v_duel) {
            set_lead_prog();
            s_turn = -1;
            bar_start(1);
        }
        break;
    case DC_VIEW:
        if (v == 0 || v == DC_VIEW_ROLL)
            v_roll_view = v != 0;
        break;
    case CC_PROG:
        prog_control(v);                /* 対戦のカートリッジの中なら、対戦へ（戻らない） */
        break;
    case DC_UNITS:
        v_units = (uint8_t)(v < 1 ? 1 : v > 4 ? 4 : v);
        break;
    default:
        break;
    }
}

const char *duel_form_name(unsigned f)
{
    return s_form_name[f < NFORM ? f : 0];
}

/* リアルタイムの byte（クロック、スタート、コンティニュー、ストップ）。main.c の midi_next が読んだときに呼ぶ */
void duel_realtime(uint8_t b)
{
    switch (b) {
    case 0xF8:
        if (v_play)
            clock_tick();
        break;
    case 0xFA:
        v_play = 1;
        s_armed = 1;
        s_arm_pos = 0;
        break;
    case 0xFB:
        v_play = 1;
        break;
    case 0xFC:
        v_play = 0;
        if (v_duel) {
            end_turn();
            s_turn = -1;
            v_role = R_CUE;
            view_role();
        }
        break;
    default:
        break;
    }
}

/* 主のループが組み立てたメッセージを 1 つずつ渡す。1 なら音（synth_midi）に渡す（m を書き換えることがある） */
int duel_pass(midi_msg_t *m)
{
    uint8_t st = m->status;
    if (st >= 0xF0U) {
        switch (st) {
        case 0xF2:
            s_armed = 1;
            s_arm_pos = (uint16_t)((((unsigned)m->d1 | ((unsigned)m->d2 << 7)) << 2) +
                                   (((unsigned)m->d1 | ((unsigned)m->d2 << 7)) << 1));
            return 0;
        default:
            return st == 0xFF;
        }
    }
    unsigned ch = st & 15U, ty = st & 0xF0U;
    if (ch == 15) {
        if (ty == 0xB0U)
            control(m->d1, m->d2);
        return 1;                       /* 操作の CC は音にも渡す（全体の音量、ダック、録音） */
    }
    if (ch >= 4 && ch <= 7) {           /* 席のチャンネル（自分のものは割込みが捨てている） */
        if (!v_duel)
            return 0;
        if (ty == 0x90U)
            wire_note(ch - 4U, m->d1, m->d2);
        else if (ty == 0x80U)
            wire_note(ch - 4U, m->d1, 0);
        else if (ty == 0xB0U)
            wire_cc(ch - 4U, m->d1, m->d2);
        return 0;
    }
    if (!v_duel)
        return 1;
    int bit = part_bit(ch);
    if (!bit)
        return 1;
    int on = ty == 0x90U && m->d2;
    int off = ty == 0x80U || (ty == 0x90U && !m->d2);
    unsigned mask = v_parts[seat()];
    if (ch == CH_LEAD && !(mask & (1U << PT_LEAD))) {
        if (ty == 0xC0U && v_lprog[seat()])
            return 0;                   /* 席の音色を保つ */
        if (on) {
            if (v_role != R_CALL)
                return 0;
            call_on(m);
            return 1;
        }
        if (off) {
            if (v_role != R_CALL)
                return 0;
            call_off(m);                /* 乱れで替えた鍵を離す（対応がなければ、そのまま離す） */
            return 1;
        }
        return 1;
    }
    if (on && !(mask & (unsigned)bit))
        return 0;
    return 1;
}

void duel_init(void)
{
    g_duel.cells = (uint8_t)(v_turn_bars << 4);
    g_duel.role = R_OFF;
}
