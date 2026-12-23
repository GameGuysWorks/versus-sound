/* hbl.S：レベル 6（映像）の割込みの入口。ラスタのパレット（raster.c）の HBlank を短い命令で済ませる。
 *
 * 形は carts/mailplane/hbl.S と同じ：VIDEO_IRQ の HBL の保留だけを W1C で消し、表を読んで色を書き、VBlank の
 * 保留がなければ BIOS を通らずに RTE で戻る。VBlank の保留があれば BIOS の処理（vs_video_prev。bios-abi.md の
 * 「処理を差し替える」）へ飛ぶ。
 *
 * 表の今の場所は USP に置く（BIOS は USP を使わない。bios-abi.md §03。このカートリッジはずっと
 * スーパーバイザで走る）。番地を Main RAM に読み書きするより速い（1 フレームに 42 回の割込み）。
 * 表（raster.c が作り、VBlank のフックが USP に置く）は、割込み 1 回ごとに：
 *   書く数 − 1、（パレットの番地の offset、色）× 書く数、次に比べるラスタ
 */

#define PALETTE        0x270000
#define VIDEO_IRQ      0x270022
#define VIDEO_LINE_CMP 0x270026

        .section .text.vs_hbl_isr,"ax",@progbits
        .globl  vs_hbl_isr
        .type   vs_hbl_isr,@function
vs_hbl_isr:
        movem.l %d0-%d2/%a0-%a1,-(%sp)
        move.w  VIDEO_IRQ,%d0
        btst    #9,%d0                  /* HBL の保留 */
        beq.s   2f
        move.w  %d0,%d1
        andi.w  #0x0007,%d1             /* 許可（bit 2–0）はそのまま */
        ori.w   #0x0200,%d1             /* HBL だけを消す。VBL（bit 8）は 0 を書くので残る */
        move.w  %d1,VIDEO_IRQ
        move.l  %usp,%a0
        lea     PALETTE,%a1
        move.w  (%a0)+,%d1
1:      move.w  (%a0)+,%d2
        move.w  (%a0)+,0(%a1,%d2.w)
        dbra    %d1,1b
        move.w  (%a0)+,VIDEO_LINE_CMP
        move.l  %a0,%usp
        btst    #8,%d0                  /* VBL も保留なら BIOS へ */
        bne.s   2f
        movem.l (%sp)+,%d0-%d2/%a0-%a1
        rte
2:      movem.l (%sp)+,%d0-%d2/%a0-%a1
        move.l  vs_video_prev,-(%sp)
        rts
        .size   vs_hbl_isr,.-vs_hbl_isr
