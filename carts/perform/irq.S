/* irq.S：PERFORM の時間に厳しい小さな処理（GNU as。番地は hw.h）。
 *
 * perf_idle      主のループの待ち。ラスタが lines 回変わるか、MIDI の byte が来るまで回る（エミュレータの
 *                budget では idle の範囲として空きに数える。test_rom.py）。
 * perf_scan_wait DOC の走査より長く待つ（オシレータ 15 の制御を MOVE.B で読む。DOC の時計に合わせて待つ
 *                ので、DOC のクロックをベンドしても走査の長さについていく）。
 * perf_hbl_irq   レベル 6（映像）の割込みの入口。HBlank の保留があれば消し、(1) 録音中なら DOC の A/D を
 *                MOVE.B で 1 回読んで Staging RAM に書き、(2) 段の区切りのラスタならパレットの 1〜3 を替え、
 *                次に比べるラスタを決めて RTE で戻る。HBlank の保留がなければ（VBlank）BIOS の処理へつなぐ
 *                （sdk/c/video_irq.S と同じつなぎ方。bios-abi.md の「処理を差し替える」）。HBlank の処理の
 *                間に VBlank の保留が立っても、保留は消すまで線を下げないので、RTE の後にまた割り込む。
 *
 * 録音は 2 本（g_rec_step）ごとの HBlank で A/D を読む（7,850 Hz）。68000 の割込みの出入りだけで約 100
 * クロックかかるので、1 標本の処理を短くする（約 450 クロック、2 本の約 45 %）：
 *   - 書く先の番地は USP に置く（BIOS は USP を読みも書きもしない。bios-abi.md §11）。
 *   - 次に比べるラスタは、割込みに入ってすぐ、前に比べたラスタ（g_rec_cmp）＋間隔で書く（読んだラスタから
 *     決めると、処理の長さの分だけ間隔が延び、比べるラスタを過ぎて書くと次のフレームまで来ない）。
 *   - 割込みが遅れて間隔を過ぎていたら、抜けた標本の数（最大 3）だけ今の値を繰り返して書く。
 *   - 入力の針は、録っている間は C の側が書いた値から測る（割込みでは測らない）。
 * HBlank の割込みは表示のあるラスタ（43〜234）にしか来ないので、表示の最後の標本を録ったら、割込みの中で
 * VBlank の間（約 4.4 ms）をラスタを数えて録り続ける。その間はマスクを 4 に下げ、MIDI の ACIA（レベル 5）と
 * VBlank（レベル 6）の割込みを通す（ACIA は 320 µs ごとに読まないと byte を落とす）。録る間（8 KB で約 1 秒）
 * は CPU の約 6 割を録音が使い、主のループは残りで回る。
 * A/D は読むと次の変換を始め、前の変換の結果を返す（30 µs 以上あける。2 本は約 127 µs）。
 */
#include "hw.h"

        .section .text.perf_idle,"ax",@progbits
        .globl  perf_idle
        .globl  perf_idle_end
        .type   perf_idle,@function
/* unsigned perf_idle(unsigned line, unsigned lines)：0＝ラスタが lines 回変わったか MIDI が来た、
 * 1＝ラスタが IDLE_SPINS 回の間変わらなかった（映像が止まっている） */
perf_idle:
        move.l  %d2,-(%sp)
        move.l  8(%sp),%d0              /* 見ているラスタ */
        move.l  12(%sp),%d2             /* 待つ変わり目の数 */
        move.w  #IDLE_SPINS,%d1
1:      cmp.w   (HW_VIDEO_LINE).l,%d0
        beq.s   2f
        move.w  (HW_VIDEO_LINE).l,%d0
        subq.w  #1,%d2
        ble.s   4f
        move.w  #IDLE_SPINS,%d1
2:      movea.w (g_mio_head).l,%a0       /* 受けのリング（midiio.c） */
        cmpa.w  (g_mio_tail).l,%a0
        bne.s   4f
        dbra    %d1,1b
        moveq   #1,%d0
        bra.s   5f
4:      moveq   #0,%d0
5:      move.l  (%sp)+,%d2
        rts
perf_idle_end:
        .size   perf_idle,.-perf_idle

/* perf_acia_isr：レベル 5（ACIA。MIDI）の入口。決闘のスルーも自分の便りの送りもないとき（g_mio_thru と g_mio_tie
 * が 0）は、BIOS の irq_acia と同じ軽さで受けのリング（midiio.c の g_mio_buf、256 byte）に書くだけにする（大量の
 * MIDI のとき主のループの時間を減らさない）。あるときは C の perf_acia_isr_c（midiio.c）へ跳ぶ */
        .section .text.perf_acia_isr,"ax",@progbits
        .globl  perf_acia_isr
        .type   perf_acia_isr,@function
perf_acia_isr:
        tst.b   (g_mio_thru).l
        bne.s   9f
        tst.b   (g_mio_tie).l
        bne.s   9f
        movem.l %d0-%d1/%a0,-(%sp)
        move.b  (HW_MIDI_STATUS).l,%d0
        bpl.s   8f                      /* IRQ のビットが 0 */
        move.b  (HW_MIDI_DATA).l,%d1    /* 状態→データの順に読んで解除する（DR-028） */
        btst    #0,%d0                  /* RDRF */
        beq.s   8f
        lea     g_mio_buf,%a0
        move.w  (g_mio_head).l,%d0
        move.b  %d1,0(%a0,%d0.w)
        addq.w  #1,%d0
        andi.w  #255,%d0
        cmp.w   (g_mio_tail).l,%d0
        beq.s   7f
        move.w  %d0,(g_mio_head).l
        bra.s   8f
7:      addq.w  #1,(HW_MIDI_LOST).l
8:      movem.l (%sp)+,%d0-%d1/%a0
        rte
9:      jmp     perf_acia_isr_c
        .size   perf_acia_isr,.-perf_acia_isr

        .section .text.perf_scan_wait,"ax",@progbits
        .globl  perf_scan_wait
        .type   perf_scan_wait,@function
perf_scan_wait:
        moveq   #SCAN_READS-1,%d1
1:      move.b  (HW_DOC_CTL15).l,%d0
        dbra    %d1,1b
        rts
        .size   perf_scan_wait,.-perf_scan_wait

        .section .text.perf_hbl_irq,"ax",@progbits
        .globl  perf_hbl_irq
        .type   perf_hbl_irq,@function
perf_hbl_irq:
        movem.l %d0-%d1/%a0,-(%sp)
        move.w  (HW_VIDEO_IRQ).l,%d0
        btst    #9,%d0                  /* HBL の保留 */
        beq     90f
        andi.w  #0x0007,%d0             /* 許可はそのまま */
        ori.w   #0x0200,%d0             /* HBL だけを消す（VBL の保留は BIOS に残す） */
        move.w  %d0,(HW_VIDEO_IRQ).l
        move.w  (HW_VIDEO_LINE).l,%d1   /* 今のラスタ（ふつうは比べたラスタの次） */
        cmpi.b  #2,g_rec_on
        bne     20f

        /* ---- 録っている：次に比べるラスタを先に書く */
10:     moveq   #0,%d0
        move.b  g_rec_step,%d0
        add.w   g_rec_cmp,%d0
        cmp.w   %d1,%d0
        bls     30f                     /* 遅れた */
        cmpi.w  #HW_DISP_LAST,%d0
        bhi     40f                     /* 表示の外：VBlank を録る */
        move.w  %d0,g_rec_cmp
        move.w  %d0,(HW_VIDEO_CMP).l
        bsr.w   rec_put
        /* 段の区切り（録音中も色を替える） */
        cmp.w   g_lane_next,%d1
        bcc     50f
        movem.l (%sp)+,%d0-%d1/%a0
        rte

        /* ---- 入力を待っている（g_rec_on＝1）か、録っていない */
20:     tst.b   g_rec_on
        beq     50f
        moveq   #0,%d0
        move.b  (HW_DOC_ADC).l,%d0
        subi.w  #128,%d0
        bpl.s   21f
        neg.w   %d0
21:     cmp.b   g_rec_peak,%d0          /* 入力の山（画面の針） */
        bls.s   22f
        move.b  %d0,g_rec_peak
22:     cmp.b   g_rec_th,%d0
        bcc.s   23f
        subq.w  #1,g_rec_wait
        bne.s   24f
        clr.b   g_rec_on                /* 来なかった */
        move.b  #3,g_rec_done
        bra     50f
23:     move.b  #2,g_rec_on             /* 録り始める（次の標本から） */
24:     moveq   #0,%d0                  /* 待つ間も間隔で比べる */
        move.b  g_rec_step,%d0
        add.w   %d1,%d0
        cmpi.w  #HW_DISP_LAST,%d0
        bls.s   25f
        move.w  #HW_DISP_FIRST,%d0      /* 待つ間は VBlank を飛ばす */
25:     move.w  %d0,g_rec_cmp
        move.w  %d0,(HW_VIDEO_CMP).l
        bra     50f

        /* ---- 遅れた：抜けた標本の数（最大 3）だけ今の値を繰り返す。次は今のラスタの間隔の後 */
30:     move.w  %d1,%d0
        sub.w   g_rec_cmp,%d0           /* 前に比べたラスタからの本数 */
        cmpi.b  #4,g_rec_step
        bne.s   31f
        lsr.w   #1,%d0
31:     lsr.w   #1,%d0                  /* 抜けた数 */
        cmpi.w  #3,%d0
        bls.s   32f
        moveq   #3,%d0
32:     bra.s   35f
34:     move.w  %d0,-(%sp)
        bsr.w   rec_put
        move.w  (%sp)+,%d0
        tst.b   g_rec_on
        beq     50f
35:     dbra    %d0,34b
        moveq   #0,%d0
        move.b  g_rec_step,%d0
        add.w   %d1,%d0
        cmpi.w  #HW_DISP_LAST,%d0
        bhi.s   41f                     /* 表示の外：VBlank を録る */
        move.w  %d0,g_rec_cmp
        move.w  %d0,(HW_VIDEO_CMP).l
        bra     50f

        /* ---- 表示の最後の標本：録ってから VBlank の間を録る */
40:     bsr.w   rec_put
        tst.b   g_rec_on
        beq.s   50f
41:     bsr.w   rec_vblank
        tst.b   g_rec_on
        beq.s   50f
        moveq   #0,%d0
        move.b  g_rec_step,%d0
        add.w   %d1,%d0
        move.w  %d0,g_rec_cmp
        move.w  %d0,(HW_VIDEO_CMP).l
        movem.l (%sp)+,%d0-%d1/%a0
        rte

        /* ---- 段の区切り（録っていなければ、次の区切りで比べる） */
50:     bsr.w   lanes
        tst.b   g_rec_on
        bne.s   51f
        move.w  g_lane_next,%d0
        cmpi.w  #HW_DISP_LAST,%d0
        bhi.s   51f
        move.w  %d0,(HW_VIDEO_CMP).l
51:     movem.l (%sp)+,%d0-%d1/%a0
        rte
90:     movem.l (%sp)+,%d0-%d1/%a0
        move.l  g_video_prev,-(%sp)     /* BIOS の処理へ（VBlank の保留を消して RTE） */
        rts

/* 録る 1 標本：A/D を読み（0 は 1 にする。波形の 0 はオシレータを止める印）、USP の番地に書く。残りが 0 に
 * なったら録り終える。%d0・%a0 を壊す */
rec_put:
        move.b  (HW_DOC_ADC).l,%d0
        bne.s   1f
        moveq   #1,%d0
1:      move.l  %usp,%a0
        move.b  %d0,(%a0)+
        move.l  %a0,%usp
        subq.w  #1,g_rec_left
        bne.s   2f
        clr.b   g_rec_on                /* 録り終えた */
        move.b  #1,g_rec_done
2:      rts

/* VBlank の間（表示のないラスタ）を、ラスタを数えて録る。次の標本が表示のラスタに入るところで返す
 * （%d1＝最後に録ったラスタ）。マスクを 4 に下げ、ACIA と VBlank の割込みを通す。ラスタが REC_SPINS 回の間
 * 変わらなければ（映像のクロックが止まった）録音をやめる */
rec_vblank:
        move.w  %sr,-(%sp)
        movem.l %d2-%d3,-(%sp)
        move.w  #0x2400,%sr
1:      moveq   #0,%d2
        move.b  g_rec_step,%d2
        subq.w  #1,%d2
2:      move.w  (HW_VIDEO_LINE).l,%d0
        move.w  #REC_SPINS,%d3
3:      cmp.w   (HW_VIDEO_LINE).l,%d0
        bne.s   4f
        dbra    %d3,3b
        clr.b   g_rec_on                /* 映像が止まった：録ったところまでで終える */
        move.b  #1,g_rec_done
        bra.s   9f
4:      dbra    %d2,2b
        move.w  (HW_VIDEO_LINE).l,%d1
        bsr.w   rec_put
        tst.b   g_rec_on
        beq.s   9f
        /* 次の標本（%d1＋間隔）が表示のラスタなら返す。表示の中に入っていても返す（入れ子の HBlank の
         * 割込みが表示の頭を録った後など） */
        cmpi.w  #HW_DISP_LAST,%d1
        bhi.s   1b                      /* まだ下の VBlank（235〜261） */
        moveq   #0,%d0
        move.b  g_rec_step,%d0
        add.w   %d1,%d0
        cmpi.w  #HW_DISP_FIRST,%d0
        bcs.s   1b
9:      movem.l (%sp)+,%d2-%d3
        move.w  (%sp)+,%sr
        rts

/* 今のラスタ（%d1）が段の区切りを過ぎていれば、パレットの 1〜3 をその段の色にし、g_lane_next を次の区切り
 * にする（なければ $FFFF）。%d0・%a0 を壊す */
lanes:
        move.l  %d2,-(%sp)
1:      moveq   #0,%d0
        move.b  g_lane_idx,%d0
        cmpi.b  #LANES,%d0
        bcc.s   8f
        lea     g_lane_line,%a0
        moveq   #0,%d2
        move.b  (%a0,%d0.w),%d2
        move.w  %d2,g_lane_next
        cmp.w   %d2,%d1
        bcs.s   9f
        add.w   %d0,%d0                 /* 段×6 byte（3 色） */
        move.w  %d0,%d2
        add.w   %d0,%d0
        add.w   %d2,%d0
        lea     g_lane_col,%a0
        adda.w  %d0,%a0
        move.w  (%a0)+,(HW_PALETTE+2).l
        move.w  (%a0)+,(HW_PALETTE+4).l
        move.w  (%a0)+,(HW_PALETTE+6).l
        addq.b  #1,g_lane_idx
        bra.s   1b
8:      move.w  #0xFFFF,g_lane_next
9:      move.l  (%sp)+,%d2
        rts
        .size   perf_hbl_irq,.-perf_hbl_irq

