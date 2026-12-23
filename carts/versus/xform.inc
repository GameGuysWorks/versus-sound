; xform.inc：線の型の 68000（fx.c）と DSP（xform.dsp）の約束。dspasm が INCLUDE する。fx.c の XF_* と同じ値にする。
;
; fc85 の sdk/samples/showcase/protocol.inc（SAMPLE 6。MIT License、Copyright (c) 2026 gameguys-jp）を写し、
; 画面の中心を画の型の頁（256×192）の真ん中にした。値はこの ROM の [P]。
;
; 1 フレームに 1 回、68000 が Staging RAM に入力の塊を置き、Data Fabric のチャネル 1 で DSP の入力 FIFO
; （port 3）へ送り、続けて同じチャネルで出力 FIFO（port 4）から Staging RAM へ受け取る（チャネル 0 は声の
; ADPCM が使う。FIFO は 64 語なので、入力 53 語・出力 33 語までは順に運んでも詰まらない）。
;
; 入力（16 bit の語）：HEAD、角 A（X 軸）、角 B（Y 軸）、角 C（Z 軸）、頂点の数 N、続けて x・y・z を N 組
;   HEAD＝HEAD_MAGIC<<8｜番号（0〜255）。角は 256 で 1 回り。座標は整数（回した後も |z|＜128 に収める）
; 出力：X・Y（ACRTC の論理座標。X は右、Y は上が正で、頁の左上が 0,0）を N 組、最後に
;   TAIL＝TAIL_MAGIC<<8｜番号
; 計算（どちらも 16 bit×16 bit の積の和を 15 bit 右へ。端数は負の向きに切り捨てる）：
;   X 軸：y1＝(y·cA − z·sA)>>15、z1＝(y·sA ＋ z·cA)>>15
;   Y 軸：x2＝(x·cB ＋ z1·sB)>>15、z2＝(z1·cB − x·sB)>>15
;   Z 軸：x3＝(x2·cC − y1·sC)>>15、y3＝(x2·sC ＋ y1·cC)>>15
;   透視：k＝PERSP[(z2＋128)&255]（Q15）、X＝((x3·k)>>15)＋CX、Y＝((y3·k)>>15)−CY
; sA・cA は正弦の表 SIN[A]・SIN[(A＋64)&255]（Q15、±32767）。fx.c に同じ式の 68000 の版がある（DSP が
; 答えないとき）。

HEAD_MAGIC      EQU     $53
TAIL_MAGIC      EQU     $AC
IN_HEAD_WORDS   EQU     5               ; HEAD、A、B、C、N
MAX_VERTS       EQU     16
CX              EQU     128             ; 頁の真ん中（論理座標）
CY              EQU     96              ; Y＝py−CY（頁の行は −Y）
