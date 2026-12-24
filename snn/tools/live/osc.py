"""A minimal OSC sender (UDP), for ingame-emulation's UZDoom bridge: nothing to install.

The bridge (`+set fc85_osc_port 9085`) turns `/fc85/<word> args...` into the console command
`fc85<word> args...` (ingame-emulation docs/impl/uzdoom-stage.md §03; handoff-midi.md §05). So a MIDI
message for seat 4 goes as `/fc85/seat 4 midi 144 60 100` -> `fc85seat 4 midi 144 60 100`.
"""
import socket
import struct


def _pad(b):
    return b + b"\0" * (4 - len(b) % 4)


def message(address, *args):
    tags, data = ",", b""
    for a in args:
        if isinstance(a, int):
            tags += "i"
            data += struct.pack(">i", a)
        elif isinstance(a, float):
            tags += "f"
            data += struct.pack(">f", a)
        else:
            tags += "s"
            data += _pad(str(a).encode())
    return _pad(address.encode()) + _pad(tags.encode()) + data


def parse(packet):
    """(address, args) of one message (for tests)."""
    def string(p):
        e = packet.index(b"\0", p)
        return packet[p:e].decode(), (e // 4 + 1) * 4
    addr, p = string(0)
    tags, p = string(p)
    args = []
    for t in tags[1:]:
        if t == "i":
            args.append(struct.unpack(">i", packet[p:p + 4])[0])
            p += 4
        elif t == "f":
            args.append(struct.unpack(">f", packet[p:p + 4])[0])
            p += 4
        else:
            s, p = string(p)
            args.append(s)
    return addr, args


class OscSeat:
    """Sends MIDI messages to one seat of the bridge (or to the ring's head with seat=None, as /fc85/midi)."""

    def __init__(self, host, port, seat=4):
        self.addr = (host, int(port))
        self.seat = seat
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.name = f"osc {host}:{port} seat {seat}"

    def send(self, msg):
        b = [int(x) for x in msg]
        pkt = message("/fc85/midi", *b) if self.seat is None else message("/fc85/seat", self.seat, "midi", *b)
        self.sock.sendto(pkt, self.addr)

    def close(self):
        self.sock.close()


class StageCue:
    """Sends stage cue steps as `/fc85/do word...` -> the console `fc85do word...` (one step of the
    cue language, e.g. `hit 0`: seat 0's character plays its firing frames; uzdoom-stage.md §05)."""

    def __init__(self, host, port):
        self.addr = (host, int(port))
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.name = f"stage cues {host}:{port}"

    def cue(self, words):
        args = [int(w) if str(w).lstrip("-").isdigit() else str(w) for w in words]
        self.sock.sendto(message("/fc85/do", *args), self.addr)

    def close(self):
        self.sock.close()
