/* hw.h：irq.S（GNU as）と C が一緒に使う番地と数。
 *
 * fc85.h の名前は C の書き方（UL、キャスト）なので、アセンブラからは読めない。ここに数で写し、C の側
 * （main.c）で fc85.h・bios.h・video.h の値と同じかを _Static_assert で確かめる（sdk/c/video_irq.S と同じやり方）。
 */
#ifndef PERFORM_HW_H
#define PERFORM_HW_H

#define HW_PALETTE      0x270000    /* fc85.h の PALETTE（$0RGB×16、語） */
#define HW_VIDEO_IRQ    0x270022    /* VIDEO_IRQ */
#define HW_VIDEO_LINE   0x270024    /* VIDEO_LINE */
#define HW_VIDEO_CMP    0x270026    /* VIDEO_LINE_CMP */
#define HW_DOC_ADC      0x2101C4    /* DOC + 2×0xE2（DOC_ADC） */
#define HW_DOC_CTL15    0x21015E    /* DOC + 2×(0xA0＋15)（オシレータ 15 の制御。読むだけ） */
#define HW_MIDI_STATUS  0x260014    /* MIDI_STATUS（ACIA の状態） */
#define HW_MIDI_DATA    0x260016    /* MIDI_DATA */
#define HW_MIDI_LOST    0x100656    /* bios_midi_lost（受けのリングが満杯で捨てた数） */

/* 表示のあるラスタ（DISP1 が出る。HBlank の割込みはこの間だけ来る。仕様書 §07）。video.h の VIDEO_TOP_RASTER と
 * 192 本 */
#define HW_DISP_FIRST   43
#define HW_DISP_LAST    234
#define HW_RASTERS      262

#define IDLE_SPINS      52          /* ラスタが変わらないまま回る数の上限（1 回り約 78 クロック、約 0.5 ms。映像が
                                       止まったときの代わりの時計） */
#define REC_SPINS       300         /* 録音で VBlank の間を待つとき、ラスタが変わらないまま回る数の上限（約 1 ms） */
#define SCAN_READS      8           /* DOC の走査（約 18 µs）を 2 回待つ読みの数（1 回は命令と DOC の待ちで約 5 µs。測った値） */
#define LANES           6           /* 画面の段（頭、BASS、LEAD、PAD、TEX、DRUM）。色を替える区切り */

#endif
