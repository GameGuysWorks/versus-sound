/* start.S：対戦のカートリッジの入口（見出しの入口の番地は build.py がここに書き替える。DR-036・DR-042）。
 *
 * 1. 決闘との行き来（carts/prog.h）で来たのなら、鳴らしたまま渡された声（オシレータ 6〜13）の音量と制御を戻す。BIOS は起動で
 *    この 2 つだけを消し、音程と波形の番地と波形 RAM は残すので、移る間も和音とベースが鳴り続ける（切れ目は十数 ms）。
 * 2. 行き先が決闘なら、そのまま決闘の入口へ。
 * 3. 対戦なら、SDK の crt0.S の _start と同じ仕事（.data を写し、.bss を 0 に）を、長い語をまとめて速くする
 *    （約 0.22 秒が 0.05 秒に）。終わりを数十 byte 越えて書くが、.bss の後ろはスタックの底まで空いている。
 */
        .equ    PROG_BOX,0x0011EFE0
        .equ    PROG_MAGIC,0x50524F47
        .equ    DOC_VOLUME,0x00210080
        .equ    DOC_CONTROL,0x00210140
        .equ    HOLD_OSC,6

        .section .text.prog_entry,"ax",@progbits
        .globl  prog_entry
        .type   prog_entry,@function
prog_entry:
        lea     __stack_top,%sp
        lea     PROG_BOX,%a0
        move.l  #PROG_MAGIC,%d1
        cmp.l   (%a0)+,%d1
        bne.s   3f
        move.l  (%a0)+,%d0
        not.l   %d0
        cmp.l   %d0,%d1
        bne.s   3f
        move.b  (%a0),%d2               /* 行き先 */
        addq.l  #4,%a0                  /* → hold：音量と制御が 8 組 */
        lea     DOC_CONTROL+2*HOLD_OSC,%a1
        moveq   #8-1,%d0
1:      move.b  (%a0)+,%d1
        beq.s   2f                      /* 0 は渡していない声 */
        move.b  %d1,DOC_VOLUME-DOC_CONTROL(%a1)
        move.b  (%a0),(%a1)
2:      addq.l  #1,%a0
        addq.l  #2,%a1
        dbra    %d0,1b
        tst.b   %d2
        beq.s   3f
        movea.l duel_image+8,%a2        /* 決闘のプログラムの見出しの入口 */
        jmp     (%a2)

3:      lea     __data_load,%a0
        lea     __data_start,%a1
        lea     __data_end,%a2
4:      move.l  (%a0)+,(%a1)+
        move.l  (%a0)+,(%a1)+
        move.l  (%a0)+,(%a1)+
        move.l  (%a0)+,(%a1)+
        cmpa.l  %a2,%a1
        bcs.s   4b
        lea     __bss_start,%a1
        lea     __bss_end,%a2
        moveq   #0,%d0
5:      move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        move.l  %d0,(%a1)+
        cmpa.l  %a2,%a1
        bcs.s   5b
        jmp     main                    /* 戻らない */
        .size   prog_entry,.-prog_entry
