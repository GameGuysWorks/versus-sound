"""画面（web/）の口：HTTP で画面のファイルを渡し、WebSocket で卓の便りを受け、今の様子と fc85 の画を送る。外の部品は使わない。

既定では、この機械のブラウザからだけ開ける（127.0.0.1）。--lan を付けると、同じ LAN のほかの機械（タブレットなど）からも開ける。

便り（JSON）は handle の表を見る。送るもの：
  {"t":"def",…}    台本を読んだとき：章、線、つまみの線、ベンドの型、卓の役の名前
  {"t":"lay",…}    卓の配置（どの口にどの役か）。選んだとき、直したとき
  {"t":"s",…}      50 ms ごと：時計、章、計り、LED、卓の値
  {"t":"log",…}    知らせ
  バイナリ         fc85 の画：1 byte の席の番号の後に、320×240 の R・G・B（圧縮は WebSocket の permessage-deflate）
"""
import base64
import collections
import hashlib
import json
import mimetypes
import os
import socket
import struct
import threading
import time
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import unquote, urlsplit

import layout
from engine import ROOT, cart_path
from leds import Leds
from stage import TARGETS

WEB = os.path.join(ROOT, "web")
TAKES = os.path.join(ROOT, "takes")
GUID = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"


class Client:
    """つないでいる画面 1 つ。送るのは専用のスレッド（遅い画面があっても、ほかを待たせない。画は最新のものだけ）。"""

    def __init__(self, sock, deflate):
        self.sock, self.deflate = sock, deflate
        self.cv = threading.Condition()
        self.q, self.slot, self.open = collections.deque(), {}, True
        threading.Thread(target=self._send, daemon=True).start()

    def text(self, obj):
        with self.cv:
            if len(self.q) < 500:
                self.q.append(json.dumps(obj, ensure_ascii=False, separators=(",", ":")).encode())
            self.cv.notify()

    def latest(self, key, op, data):
        with self.cv:
            self.slot[key] = (op, data)
            self.cv.notify()

    def _frame(self, op, data):
        b0 = 0x80 | op
        if self.deflate and len(data) > 1024:
            z = zlib.compressobj(1, zlib.DEFLATED, -15)
            data = (z.compress(data) + z.flush(zlib.Z_SYNC_FLUSH))[:-4]
            b0 |= 0x40
        n = len(data)
        h = bytes([b0, n]) if n < 126 else bytes([b0, 126]) + struct.pack(">H", n) if n < 65536 else bytes([b0, 127]) + struct.pack(">Q", n)
        self.sock.sendall(h + data)

    def _send(self):
        try:
            while self.open:
                with self.cv:
                    while self.open and not self.q and not self.slot:
                        self.cv.wait(1)
                    out = [(1, d) for d in self.q] + list(self.slot.values())
                    self.q.clear()
                    self.slot = {}
                for op, d in out:
                    self._frame(op, d)
        except OSError:
            pass
        self.close()

    def close(self):
        self.open = False
        try:
            self.sock.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass

    def _recv(self, n):
        b = b""
        while len(b) < n:
            c = self.sock.recv(n - len(b))
            if not c:
                raise OSError("closed")
            b += c
        return b

    def read(self):
        """文字の便りを 1 つ。閉じたら None。"""
        msg = b""
        while True:
            a, b = self._recv(2)
            n = b & 127
            if n == 126:
                n = struct.unpack(">H", self._recv(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._recv(8))[0]
            if n > 1 << 20 or not b & 128:
                raise OSError("bad frame")
            key = self._recv(4)
            d = self._recv(n)
            d = bytes(x ^ key[i & 3] for i, x in enumerate(d))
            op = a & 15
            if op == 8:
                return None
            if op == 9:
                with self.cv:
                    self.slot["pong"] = (10, d)
                    self.cv.notify()
                continue
            if op == 10:
                continue
            if a & 0x40:
                d = zlib.decompressobj(-15).decompress(d + b"\0\0\xff\xff", 1 << 20)
            msg += d
            if a & 0x80:
                return msg.decode("utf-8", "replace")


class App:
    def __init__(self, engine, stage, board, midi=None, fps=25):
        self.e, self.s, self.board, self.midi, self.fps = engine, stage, board, midi, fps
        self.leds = Leds(stage)
        self.clients, self.lock = set(), threading.Lock()
        self.rec = None                     # 録り：{path, t0, moves}
        self.vol = 1.0
        self.def_gen, self.lay_gen, self.log_n = -1, -1, 0
        self.quit = threading.Event()

    # ---- 受けた便り
    def handle(self, m):
        s, t = self.s, m.get("t")
        if t == "desk":
            s.desk("note" if m["k"] == "note" else "cc", int(m["n"]) & 127, min(127, max(0, int(m["v"]))))
        elif t == "in":                     # 画面の口（配置の何番目か）
            self.board.play(int(m["i"]), min(127, max(0, int(m["v"]))))
        elif t == "lay":
            self.board.edit(m)
        elif t == "do":
            s.say("› " + str(m["s"])[:400])
            s.do(str(m["s"])[:2000])
        elif t == "lane":
            with s.lock:
                s.hold(str(m["n"]), bool(m["on"]))
        elif t == "dial":
            with s.lock:
                s.turn_dial(str(m["n"]), float(m["v"]), "web")
        elif t == "pat":
            with s.lock:
                s.toggle_pattern(int(m["seat"]) & 1, str(m["n"]))
        elif t == "jump":
            s.jump(str(m["c"]))
        elif t == "next":
            with s.lock:
                k = s.flow.find(str(m["c"])) if s.flow else -1
                s.next(k) if k >= 0 else s.jump(str(m["c"]))
        elif t == "sandbox":
            s.sandbox()
        elif t == "part":
            s.part([int(x) & 255 for x in m["b"]][:3])
        elif t == "mute":
            s.mute(bool(m["on"]))
        elif t == "src":
            s.set_source("table" if m["v"] == "table" else "snn")
            self.def_gen = -1
        elif t == "vol":
            self.vol = min(1.0, max(0.0, float(m["v"])))
            self.e.volume(self.vol)
        elif t == "bpm":
            with s.lock:
                s.clock_glide(min(240.0, max(40.0, float(m["v"]))), 0)
        elif t == "rec":
            self.record(bool(m["on"]))
        elif t == "midi" and self.midi:
            self.midi.open(str(m["name"]))
        elif t == "reset":
            self.e.stats_reset()

    def record(self, on):
        s = self.s
        with s.lock:
            if on and not self.rec:
                self.rec = {"name": time.strftime("take-%Y%m%d-%H%M%S"), "t0": self.e.time(), "moves": []}
                r = self.rec
                s.on_desk = lambda k, n, v: r["moves"].append([round(self.e.time() - r["t0"], 3), k, n, v])
                r["start"] = {"desk": [[k, n, v] for (k, n), v in s.desk_v.items()], "chapter": self._chapter(), "bpm": s.bpm(),
                              "layout": self.board.name,
                              "source": s.src.kind}
                self.e.rec_start()
                return s.say("録り始めた")
            if on or not self.rec:
                return
            r, self.rec, s.on_desk = self.rec, None, None
        sec = self.e.rec_stop(os.path.join(TAKES, r["name"] + ".wav"))
        with open(os.path.join(TAKES, r["name"] + ".json"), "w", encoding="utf-8", newline="\n") as f:
            json.dump({"about": "録ったときの卓の動き：[秒, 種類, 番号, 値]", "seconds": round(sec, 2), "start": r["start"],
                       "moves": r["moves"]}, f, ensure_ascii=False)
        s.say(f"録った：takes/{r['name']}.wav（{sec:.0f} 秒、卓の動き {len(r['moves'])}）")

    # ---- 送る様子
    def _chapter(self):
        s = self.s
        return s.flow.chapters[s.chap].name if s.flow and s.chap >= 0 else None

    def definition(self):
        c = self.s.cues
        f = c.flows.get("vs2") or next((x for x in c.flows.values() if x.chapters), None)
        show = os.path.join(ROOT, "show")
        roles, _names = layout.role_list(c, os.path.join(show, "desk-lcxl.json"), os.path.join(show, "desk-names.json"))
        return {"t": "def", "roles": roles,
                "chapters": [{"n": x.name, "title": x.title, "bars": x.bars} for x in f.chapters] if f else [],
                "wires": [{"n": w.name, "to": w.to, "c": w.cmds} for w in c.wires.values()],
                "dials": [{"n": d.name, "to": d.to, "k": d.kind, "z": len(d.zones), "c": d.body or " ; ".join(d.zones) or " ".join(map(str, d.nums))}
                          for d in c.dials.values()],
                "pats": [{"n": p.name, "len": p.len} for p in c.pats.values()],
                "ctl": {f"{'note' if k == 'note' else 'cc'} {n}": act for k, n, act in c.ctl},
                "songs": list(getattr(self.s.src, "songs", {})),
                "errors": [[a, b] for a, b in c.errors], "source": self.s.src.kind,
                "rom": cart_path().replace(ROOT + os.sep, "").replace(os.sep, "/")}

    def state(self):
        s, e = self.s, self.e
        with s.lock:
            led = self.leds.tick()
            if self.midi:
                self.midi.lights(led)
            m = e.meters()
            o = {"t": "s", "show": "open" if s.eager else s.show, "bpm": round(s.bpm(), 1), "tick": round(e.tick_heard(), 2),
                 "chap": self._chapter(), "bar": round(s.chap_bar, 3) if s.flow else None,
                 "arm": s.flow.chapters[s.arm_to].name if s.flow and s.arm_to >= 0 else None,
                 "armBar": s.arm_bar, "auto": s.arm_auto,
                 "led": {f"{k} {n}": [c, lv] for (k, n), (c, lv) in led.items()},
                 "desk": {f"cc {n}": v for (k, n), v in s.desk_v.items() if k == "cc"},
                 "text": s.src.texts(), "target": TARGETS[s.target],
                 "main": [round(x, 4) for x in m["main"]], "seats": [[round(x, 3) for x in y] for y in m["seats"]],
                 "bands": [round(x, 2) for x in m["bands"]],
                 "depth": s.depth, "pats": s.pat_on, "power": [e.powered(k) for k in (0, 1)],
                 "wires": {w.name: e.lane_seats(w.name) for w in s.cues.wires.values()},
                 "dials": {d.name: [round(d.u(), 3), int(d.on), d.zone, round(d.value(), 2) if d.kind == 2 else 0] for d in s.cues.dials.values()},
                 "fix": [s.hits, s.misses], "mute": s.out.muted, "vol": self.vol,
                 "rec": round(e.time() - self.rec["t0"], 1) if self.rec else None,
                 "parts": s.part_log()}
            if self.midi:
                o["midi"] = self.midi.status()
        return o

    def all(self, fn):
        with self.lock:
            cs = list(self.clients)
        for c in cs:
            fn(c)

    def loop(self):
        last, n, frames = 0.0, 0, {}
        while not self.quit.is_set():
            time.sleep(max(0.002, last + 1 / self.fps - time.monotonic()))
            last = time.monotonic()
            if not self.clients:
                self.state()                # LED と「押した」の見張りは、画面がなくても続ける（本物の卓の光）
                self.log_n = self.s.log_n
                continue
            n += 1
            if self.def_gen != self.s.cues_gen:
                self.def_gen = self.s.cues_gen
                d = self.definition()
                self.all(lambda c: c.text(d))
            if self.lay_gen != self.board.gen:
                self.lay_gen = self.board.gen
                d = self.board.state()
                self.all(lambda c: c.text(d))
            st = self.state()
            if n % 12 == 0:
                st["stats"] = self.e.stats()
            js = json.dumps(st, ensure_ascii=False, separators=(",", ":")).encode()
            self.all(lambda c: c.latest("s", 1, js))
            new = [x for x in self.s.log if x[0] > self.log_n]
            if new:
                self.log_n = new[-1][0]
                self.all(lambda c: c.text({"t": "log", "l": new}))
            for seat in (0, 1):
                k, px = self.e.screen(seat)
                if px and frames.get(seat) != k:
                    frames[seat] = k
                    b = bytes([seat]) + rgb(px)
                    self.all(lambda c, b=b, seat=seat: c.latest(seat, 2, b))

    def hello(self, c):
        c.text(self.definition())
        c.text(self.board.state())
        c.text({"t": "log", "l": [x for x in self.s.log if x[0] <= self.log_n][-60:]})
        for seat in (0, 1):
            _k, px = self.e.screen(seat)
            if px:
                c.latest(seat, 2, bytes([seat]) + rgb(px))


def rgb(px):
    """R・G・B・A → R・G・B。"""
    out = bytearray(len(px) // 4 * 3)
    out[0::3], out[1::3], out[2::3] = px[0::4], px[1::4], px[2::4]
    return bytes(out)


def make_handler(app, lan):
    class H(BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *a):
            pass

        def _ok_host(self):
            """ほかのサイトのページから操られないように、Host と Origin を見る。"""
            host = self.headers.get("Host", "")
            name = host.rsplit(":", 1)[0].strip("[]")
            if name not in ("127.0.0.1", "localhost", "::1") and not (lan and name.replace(".", "").isdigit()):
                return False
            org = self.headers.get("Origin")
            return org is None or urlsplit(org).netloc == host

        def do_GET(self):
            if not self._ok_host():
                return self.send_error(403)
            path = unquote(urlsplit(self.path).path)
            if path == "/ws":
                return self._ws()
            base, rel = (TAKES, path[7:]) if path.startswith("/takes/") else (WEB, path.lstrip("/") or "index.html")
            full = os.path.realpath(os.path.join(base, rel))
            if not full.startswith(os.path.realpath(base) + os.sep) or not os.path.isfile(full):
                return self.send_error(404)
            with open(full, "rb") as f:
                b = f.read()
            self.send_response(200)
            ty = mimetypes.guess_type(full)[0] or "application/octet-stream"
            if full.endswith(".js"):
                ty = "text/javascript"
            self.send_header("Content-Type", ty + ("; charset=utf-8" if ty.startswith("text/") else ""))
            self.send_header("Content-Length", str(len(b)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(b)

        def _ws(self):
            key = self.headers.get("Sec-WebSocket-Key")
            if not key:
                return self.send_error(400)
            z = "permessage-deflate" in self.headers.get("Sec-WebSocket-Extensions", "")
            acc = base64.b64encode(hashlib.sha1((key + GUID).encode()).digest()).decode()
            self.send_response(101)
            self.send_header("Upgrade", "websocket")
            self.send_header("Connection", "Upgrade")
            self.send_header("Sec-WebSocket-Accept", acc)
            if z:
                self.send_header("Sec-WebSocket-Extensions", "permessage-deflate; server_no_context_takeover; client_no_context_takeover")
            self.end_headers()
            self.wfile.flush()
            self.connection.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            c = Client(self.connection, z)
            app.hello(c)
            with app.lock:
                app.clients.add(c)
            held = {}                       # この画面が押したままのもの：切れたら離す
            try:
                while (msg := c.read()) is not None:
                    try:
                        m = json.loads(msg)
                        if m.get("t") == "desk" and m.get("k") == "note":
                            held[("desk", m["n"])] = m["v"]
                        elif m.get("t") == "lane":
                            held[("lane", m["n"])] = m["on"]
                        app.handle(m)
                    except (ValueError, KeyError, TypeError, OSError, RuntimeError) as x:
                        app.s.say(f"画面の便りが読めない：{type(x).__name__}: {x}")
            except OSError:
                pass
            finally:
                with app.lock:
                    app.clients.discard(c)
                for (t, n), v in held.items():
                    if v:
                        app.handle({"t": "desk", "k": "note", "n": n, "v": 0} if t == "desk" else {"t": "lane", "n": n, "on": False})
                c.close()
                self.close_connection = True

    return H


class Server(ThreadingHTTPServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        pass


def serve(app, port, lan=False):
    srv = Server(("0.0.0.0" if lan else "127.0.0.1", port), make_handler(app, lan))
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    threading.Thread(target=app.loop, daemon=True).start()
    return srv
