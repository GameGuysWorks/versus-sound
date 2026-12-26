# AGENTS.md：このプロジェクトで作業するエージェントへ

Claude Code・Codex など、どのエージェントにも共通の手引き。人向けの始め方は `README.md`。

## 始める前に読む

1. `README.md`：動かし方と、曲げ方・型・音色の足し方（書き方の見本つき）。
2. `docs/show.md`：上演で何がいつ起き、卓のどこを触るか（章ごとの図と表）。練習の順番と当日の手順は `docs/practice.md`。
3. `docs/handoff.md`：作品の狙い、今の章立て、決まっていること、ここでできること・できないこと。
4. `docs/proposals/README.md`：できたものの渡し方。
5. 音色や太鼓を作るとき：`carts/versus/AGENTS.md`。

## これは何か

fc85（架空の 1985年のゲーム機）2 台の上演の、音だけを切り出したプロジェクト。曲げ方・型・音色・章の動きを足してもらい、良いものを本体（上演のプロジェクト。非公開）に取り込む。
取り込みは道具がファイルの差分で行うので、次を守る。

- `origin.json` を手で直さない・消さない（写しの元の版。本体の側の道具が書く）。
- 写したファイル（`show/cues.txt`・`show/desk-lcxl.json`・`carts/`・`snn/`・`host/fc85_*`）は、名前を変えず、動かさず、関係のない行を整形しない。
- 文字は UTF-8、改行は LF（`.bat` だけ CRLF）。

## 守ること

- 会話と文書は日本語。
- **決めるのは人。** 曲・章立て・名前・見せ方・卓の配置。エージェントが選んだ値や案には [P] を付け、提案メモに書く。
- 卓の配置の案は、`show/layouts/xl.json`（今の本番）を直さず、別の名前の JSON で作る（`app/layout.py` の頭が書き方）。
- ここで作れない機能（カートリッジの大きな直し、fc85 の回路など）は、似たものをほかの所で作って済ませず、要望として提案メモに書く（`docs/handoff.md` §06 の分け方）。
- 既存の曲・録音・サンプル・人の声は使わない。
- 音の変化は、fc85 の線のベンド（`wire`・`dial`・`bendpat`）かカートリッジの中の音で作る。出てきた音に後から効果を掛けない。
- 音を止めない。替わり目は、混ぜるか、動かしてつなぐ。
- `runtime/`・`takes/`・`config.json` は git に入れない。ローカルの絶対パスや個人情報を書かない（このリポジトリは公開）。
- push・プルリクエスト・リリースは外に出る操作なので、人に聞いてから。

## 作業の流れ

1. `git config core.hooksPath tools/hooks`（クローンした後に一度。個人情報の走査）、`git pull`、枝を切る（`git switch -c sound-<短い名前>`）。1 つの枝に 1 つの案。
2. 直す前の章を書き出しておく（下の `--render`）。
3. 作る。ほとんどは `show/cues.txt` だけでできる。
4. 直した後を同じ章・同じ長さで書き出し、大きさ（山と平均）、途切れ、狙った所が変わったかを数で比べる。**良いかどうかは耳で決めるので、人に聞いてもらう。**
5. `py tools/check.py`。「問題なし」になるまで直す。
6. 提案メモを `docs/proposals/` に書く。
7. 人に聞かせる。良ければコミットし、人に聞いてから push とプルリクエスト。
   このリポジトリに書けないときは fork から出す（`gh repo fork --remote`）。git を使わない人は、フォルダごと zip で送る。

## コマンド

| すること | コマンド |
|---|---|
| 動かす（画面は http://127.0.0.1:8785/ 。台本は保存すると効く。音が鳴る） | `py app/main.py [--no-browser] [--source snn\|table] [--margin ms]` |
| 鳴らさずに WAV に書き出す（決定的に近い。実時間より速い。別々の章は並べて回せる） | `py app/main.py --render 前.wav --chapter c4 --seconds 30` |
| 台本の誤りだけを見る | `py app/cues.py` |
| 卓の配置の一覧と誤り／表と、今の本番から替わった所 | `py app/layout.py`／`py app/layout.py <名前>` |
| 上演の流れの図と表（`docs/img/*.svg`、`docs/show.md` の表）を台本から書き直す。`flow vs2` や卓の配置を直したら回す | `py tools/docfig.py`（文は中の `AUTO`・`HAND`） |
| 渡す前の確かめ（構文、JSON、台本、卓の配置、2 つの章の書き出し。約 20 秒） | `py tools/check.py`（`--quick` は書き出しなし） |
| 音色を足すとき（空きの広い演奏のカートリッジで鳴らす） | `carts/perform` で `py -3 build.py`、`py app/main.py --wide` |
| ホストの DLL を組む | `py host/build.py` |
| カートリッジを組む・試す（隣の fc85 と 68000 の GCC が要る） | `carts/versus` で `py -3 build.py`・`py -m unittest` |

- `py` で「python3 が見つからない」のような誤りが出る PC では、`py -3` にする。
- `carts/versus` の空きは 350 バイトしかない。足す音色は `carts/perform`（同じ `synth.c`、空き約 700 KB）で作る。`#ifdef SYNTH_GUEST` は対戦のカートリッジの中だけの枝。

## 仕組み

- 時計は音の側にある。`host/fc85host.cpp` のスレッドが、音の装置の時計で席 0（A）を進め、席 1（B）がそれを追う。MIDI のクロック（F8、1 拍 24、1 小節 96）もホストが打つ。
- Python は間に合わせる側。ホストは F8 を 20 ms 先に知らせ（`engine.wait_clock`）、音符とベンドは F8 の番号を指定して置く（`midi_tick`・`bend_at`）。だから Python が少し遅れてもタイミングは崩れない。直すときも「今すぐ」でなく番号で置く。
- `tick_now` は作り終えた所、`tick_heard` は今聞こえている所。人の操作（直す、章の小節）は `tick_heard`、先に置くものは `tick_now` で考える。
- `app/stage.py` は本体の ZScript（`fc85_cues.zs`・`fc85_bends.zs`・`fc85_versus.zs`）の写しで、名前と順番をそろえてある。本体へは自動で入らないので、振る舞いを変えたら提案メモに書く（本体の側で同じに直す）。
- ベンドは名前つきの層（lane）で重なる。同じ線を取り合うときは `prio` の大きい方が勝つ。計算は `host/fc85_bendmix.h`。
- 卓は 2 段：**役**（`cc 13`・`note 41` などの番号。何をするかは台本の `ctl`・`led` と `show/desk-lcxl.json`、文字は `show/desk-names.json`）と、**配置**（どの口にどの役を置くか。`show/layouts/*.json`）。
  口の便りは `app/layout.py` の `Player` が役の便りに替えてから `stage.desk` に入る。本体の舞台も同じ JSON を読み、同じ計算をする（例題 `tools/layout-cases.json` を両方で回す）。
  `Player` の振る舞いを変えたら、例題を足して、提案メモに書く。
- 台本やコードの注にある `DR-0xx`・`OI-0xx`・`docs/impl/…`・`docs/story/…`・`trials/…` は、本体（非公開）の文書と道。ここにはない。
- 台本の中の画の行（`cam`・`light`・`view` など）は、本体の画で使うので消さない。
- 行の頭の `duo` は 2 台だけの形（本番）、`trio` は 3 台の形だけで読む行。足すときは、どちらも付けないか `duo`。

## 元の作り手の側だけのもの

`py tools/runtime.py collect`（`runtime/` を集め直す）、`py tools/pack.py [--release]`（zip を作る・リリースに上げる。push 済みのコミットだけ。人に聞いてから）、本体の `tools/split.py`。
