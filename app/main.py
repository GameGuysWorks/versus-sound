"""fc85 2 台の上演の、音だけを鳴らす。ブラウザの画面が卓（Launch Control XL）の代わりになる。

    py app/main.py                      鳴らして、画面を開く（start.bat と同じ）
    py app/main.py --lan                同じ LAN のタブレットなどからも画面を開ける
    py app/main.py --source table       SNN の代わりに曲の表（runtime/mix.seq）で
    py app/main.py --wide               新しい音色を作るとき：ROM に空きの広い演奏のカートリッジで（README）
    py app/main.py --render 道.wav [--chapter c3] [--seconds 60]
                                        鳴らさずに、流れを WAV に書き出す（実時間より速い）

止めるのは、この窓で Ctrl+C か、窓を閉じる。
"""
import argparse
import os
import sys
import threading
import time
import webbrowser

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import engine  # noqa: E402
from engine import ROOT, Engine, write_wav  # noqa: E402
from stage import Stage  # noqa: E402

CUES = os.path.join(ROOT, "show", "cues.txt")


def render(a):
    e = Engine.start(audio=3)
    s = Stage(e, CUES, a.source, lockstep=True, standby=False, auto=True)
    out, shown = [], 0

    def go(sec):
        nonlocal shown
        for k in range(int(sec * 100)):
            out.append(e.pull(480))
            s.src.step()
            s.tick()
            for n, t, m in s.log:
                if n > shown:
                    shown = n
                    print(f"{t - 5:7.1f}  {m}", flush=True)
    t0 = time.time()
    go(5)                                   # 起動と場面 setup
    s.jump(a.chapter)
    del out[:]
    go(a.seconds)
    write_wav(a.render, b"".join(out))
    st = e.stats()
    print(f"書いた：{a.render}（{a.seconds:g} 秒を {time.time() - t0:.0f} 秒で。遅れた音符 {st['midi_late']}）")
    s.src.close()
    e.stop()


def watch(stage, board, quit_event):
    """台本と、今の卓の配置が保存されたら読み直す。"""
    def stamp():
        try:
            return os.stat(CUES).st_mtime_ns
        except OSError:
            return None
    last = stamp()
    while not quit_event.wait(0.5):
        board.watch()
        now = stamp()
        if now and now != last:
            last = now
            time.sleep(0.1)
            try:
                stage.reload()
            except (OSError, ValueError, IndexError) as x:
                stage.say(f"台本を読めない：{x}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8785)
    ap.add_argument("--lan", action="store_true", help="同じ LAN のほかの機械からも画面を開けるようにする")
    ap.add_argument("--no-browser", action="store_true")
    ap.add_argument("--source", choices=("snn", "table"))
    ap.add_argument("--audio", type=int, default=2, choices=(0, 1, 2), help="0 音なし、1 ふつう、2 遅れを小さく（既定）")
    ap.add_argument("--margin", type=int, default=16, help="音の溜まりの余裕（ms）。途切れるなら大きく")
    ap.add_argument("--auto", action="store_true", help="章が目安の小節で自ら次へ進む")
    ap.add_argument("--cart", help="対戦の ROM の道（既定は carts/versus で組んだものか runtime のもの）")
    ap.add_argument("--render", metavar="WAV")
    ap.add_argument("--chapter", default="c1")
    ap.add_argument("--seconds", type=float, default=60)
    ap.add_argument("--wide", action="store_true", help="演奏のカートリッジで（新しい音色を作るとき。ROM に約 700 KB の空き。A が全部を鳴らす）")
    a = ap.parse_args()
    engine.CART = a.cart or (engine.wide_path() if a.wide else None)
    if a.render:
        return render(a)
    import desk
    import server
    sys.setswitchinterval(0.001)
    e = Engine.start(audio=a.audio, margin=a.margin)
    s = Stage(e, CUES, a.source, auto=a.auto)
    quit_event = threading.Event()
    board = desk.Board(s)
    d = desk.Desk(s, board) if desk.winmm else None
    app = server.App(e, s, board, d)
    try:
        srv = server.serve(app, a.port, a.lan)
    except OSError as x:
        e.stop()
        sys.exit(f"ポート {a.port} を開けない（もう 1 つ動いていないか。--port で変えられる）：{x}")
    threading.Thread(target=watch, args=(s, board, quit_event), daemon=True).start()
    url = f"http://127.0.0.1:{a.port}/"
    print(f"鳴らしている。画面：{url}   止めるのは Ctrl+C", flush=True)
    if a.lan:
        import socket
        for ip in sorted({x[4][0] for x in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET)}):
            print(f"  LAN から：http://{ip}:{a.port}/")
    if not a.no_browser:
        webbrowser.open(url)
    th = threading.Thread(target=s.run, args=(quit_event,), daemon=True)
    th.start()
    try:
        while th.is_alive():
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    quit_event.set()
    app.quit.set()
    if app.rec:
        app.record(False)
    srv.shutdown()
    if d:
        d.close()
    s.src.close()
    e.stop()
    print("止めた")


if __name__ == "__main__":
    for st in (sys.stdout, sys.stderr):
        st.reconfigure(encoding="utf-8")
    try:
        main()
    except RuntimeError as x:
        sys.exit(str(x))
