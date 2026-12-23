# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## 前提

- 会話は日本語で行う。始めに `README.md` を読む。
- fc85 2 台の上演の、音だけを切り出したプロジェクト。直したものは、本体（ingame-emulation）の `tools/split.py` が元の版との差分にして取り込む。だから：
  - `origin.json` を手で直さない・消さない（写しの元の版。本体の側の道具が書く）。
  - 写したファイル（`show/cues.txt`・`show/desk-lcxl.json`・`carts/`・`snn/`・`host/fc85_*`）は、名前を変えず、動かさず、関係のない行を整形しない。
  - 文字は UTF-8、改行は LF（`.bat` だけ CRLF）。
- 曲・章立て・名前・見せ方を決めるのは人。エージェントが選んだ値には [P] を付ける。
- 既存の曲・録音・サンプルは使わない。
- 音の変化は fc85 の線のベンド（`wire`・`dial`・`bendpat`）かカートリッジの中の音で作る。出てきた音に後から効果を掛けない。
- `runtime/`・`takes/`・`config.json` は git に入れない。ローカルの絶対パスや個人情報を書かない。

## コマンド

- 動かす：`py app/main.py [--no-browser] [--source snn|table] [--margin ms]`。画面は http://127.0.0.1:8785/ 。
- 鳴らさずに確かめる：`py app/main.py --render 道.wav --chapter c4 --seconds 30`（決定的に近い。実時間より速い。別々の章は並べて回せる）。
- 台本の誤りだけを見る：`py app/cues.py`。
- 渡す前：`py tools/check.py`（構文、JSON、台本、2 つの章の書き出し。約 20 秒）。`--quick` は書き出しなし。
- 音色を足すとき：`carts/versus` の空きは 350 バイト。`carts/perform`（同じ `synth.c`、空き約 700 KB）で組み、`py app/main.py --wide` で鳴らす。`#ifdef SYNTH_GUEST` は対戦のカートリッジの中だけの枝。
- ホストの DLL：`py host/build.py`。カートリッジ：`carts/versus` で `py build.py` と `py -m unittest`（隣の fc85 と 68000 の GCC が要る）。
- 渡す zip：`py tools/pack.py`（`build/pack/`）。GitHub のリリースに上げるのは `--release`（人に聞いてから。push 済みのコミットだけ）。

## 仕組み

- 時計は音の側にある。`host/fc85host.cpp` のスレッドが、音の装置の時計で席 0（A）を進め、席 1（B）がそれを追う。MIDI のクロック（F8、1 拍 24、1 小節 96）もホストが打つ。
- Python は間に合わせる側。ホストは F8 を 20 ms 先に知らせ（`engine.wait_clock`）、音符とベンドは F8 の番号を指定して置く（`midi_tick`・`bend_at`）。だから Python が少し遅れてもタイミングは崩れない。直すときも「今すぐ」でなく番号で置く。
- `tick_now` は作り終えた所、`tick_heard` は今聞こえている所。人の操作（直す、章の小節）は `tick_heard`、先に置くものは `tick_now` で考える。
- `app/stage.py` は本体の ZScript（`fc85_cues.zs`・`fc85_bends.zs`・`fc85_versus.zs`）の写しで、名前と順番をそろえてある。振る舞いを変えたら、本体の側も直すことになるので、変えたことを書き残す。
- ベンドは名前つきの層（lane）で重なる。同じ線を取り合うときは `prio` の大きい方が勝つ。計算は `host/fc85_bendmix.h`。
- 画面の口は `ctl`（台本）と `show/desk-lcxl.json`（SNN のつまみ）から作る。文字だけが `show/desk-names.json`。
