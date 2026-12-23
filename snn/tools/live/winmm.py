"""MIDI ports through Windows' own MIDI API (winmm.dll), with ctypes only: nothing to install.

The fc85 emulator (--midi-in) and ingame-emulation's UZDoom bridge (fc85_midi_device) use the same API.
A WinMM device can be opened by one program at a time; to share one, put a virtual port (loopMIDI) between.

    from winmm import inputs, outputs, MidiOut, MidiIn
    print(outputs())                        # [(0, 'Microsoft GS Wavetable Synth'), ...]
    out = MidiOut("loopMIDI")               # a number or part of the name (case ignored)
    out.send(bytes([0x90, 60, 100]))
    inp = MidiIn("Launch Control XL", callback=lambda msg, ms: print(msg.hex()))
"""
import ctypes
import sys
from ctypes import wintypes

if sys.platform != "win32":
    raise ImportError("winmm is Windows only")

_w = ctypes.WinDLL("winmm")
HANDLE = ctypes.c_void_p
MIM_DATA = 0x3C3
CALLBACK_FUNCTION = 0x30000


class _OutCaps(ctypes.Structure):
    _fields_ = [("wMid", wintypes.WORD), ("wPid", wintypes.WORD), ("vDriverVersion", wintypes.UINT),
                ("szPname", wintypes.WCHAR * 32), ("wTechnology", wintypes.WORD), ("wVoices", wintypes.WORD),
                ("wNotes", wintypes.WORD), ("wChannelMask", wintypes.WORD), ("dwSupport", wintypes.DWORD)]


class _InCaps(ctypes.Structure):
    _fields_ = [("wMid", wintypes.WORD), ("wPid", wintypes.WORD), ("vDriverVersion", wintypes.UINT),
                ("szPname", wintypes.WCHAR * 32), ("dwSupport", wintypes.DWORD)]


_PROC = ctypes.WINFUNCTYPE(None, HANDLE, wintypes.UINT, ctypes.c_size_t, ctypes.c_size_t, ctypes.c_size_t)

_w.midiOutGetNumDevs.restype = wintypes.UINT
_w.midiInGetNumDevs.restype = wintypes.UINT
_w.midiOutGetDevCapsW.argtypes = [ctypes.c_size_t, ctypes.POINTER(_OutCaps), wintypes.UINT]
_w.midiInGetDevCapsW.argtypes = [ctypes.c_size_t, ctypes.POINTER(_InCaps), wintypes.UINT]
_w.midiOutOpen.argtypes = [ctypes.POINTER(HANDLE), wintypes.UINT, ctypes.c_size_t, ctypes.c_size_t, wintypes.DWORD]
_w.midiOutShortMsg.argtypes = [HANDLE, wintypes.DWORD]
_w.midiOutReset.argtypes = [HANDLE]
_w.midiOutClose.argtypes = [HANDLE]
_w.midiInOpen.argtypes = [ctypes.POINTER(HANDLE), wintypes.UINT, _PROC, ctypes.c_size_t, wintypes.DWORD]
for f in ("midiInStart", "midiInStop", "midiInReset", "midiInClose"):
    getattr(_w, f).argtypes = [HANDLE]
for f in ("midiOutGetNumDevs", "midiInGetNumDevs"):
    getattr(_w, f).argtypes = []


def outputs():
    out = []
    for i in range(_w.midiOutGetNumDevs()):
        c = _OutCaps()
        if _w.midiOutGetDevCapsW(i, ctypes.byref(c), ctypes.sizeof(c)) == 0:
            out.append((i, c.szPname))
    return out


def inputs():
    out = []
    for i in range(_w.midiInGetNumDevs()):
        c = _InCaps()
        if _w.midiInGetDevCapsW(i, ctypes.byref(c), ctypes.sizeof(c)) == 0:
            out.append((i, c.szPname))
    return out


def _find(devs, want, kind):
    if isinstance(want, int) or str(want).isdigit():
        for i, name in devs:
            if i == int(want):
                return i, name
    else:
        for i, name in devs:
            if str(want).lower() in name.lower():
                return i, name
    raise OSError(f"no MIDI {kind} device {want!r}; there are: {devs}")


class MidiOut:
    def __init__(self, want):
        self.id, self.name = _find(outputs(), want, "output")
        self.h = HANDLE()
        r = _w.midiOutOpen(ctypes.byref(self.h), self.id, 0, 0, 0)
        if r:
            raise OSError(f"midiOutOpen({self.name}) failed: MMRESULT {r} (is another program holding it?)")

    def send(self, msg):
        """One short message (1 to 3 bytes; SysEx is not sent)."""
        b = bytes(msg) + b"\0\0"
        _w.midiOutShortMsg(self.h, b[0] | b[1] << 8 | b[2] << 16)

    def close(self):
        if self.h:
            _w.midiOutReset(self.h)
            _w.midiOutClose(self.h)
            self.h = None


class MidiIn:
    """Calls callback(message bytes, milliseconds since start) on WinMM's own thread, for each short message."""

    def __init__(self, want, callback):
        self.id, self.name = _find(inputs(), want, "input")
        self.cb = callback

        def proc(h, msg, inst, p1, p2):
            if msg == MIM_DATA:
                st = p1 & 0xFF
                n = 1 if st >= 0xF4 else 2 if st & 0xF0 in (0xC0, 0xD0) or st in (0xF1, 0xF3) else 3
                self.cb(bytes([st, (p1 >> 8) & 0x7F, (p1 >> 16) & 0x7F][:n]), p2)

        self._proc = _PROC(proc)                    # keep a reference: WinMM calls it later
        self.h = HANDLE()
        r = _w.midiInOpen(ctypes.byref(self.h), self.id, self._proc, 0, CALLBACK_FUNCTION)
        if r:
            raise OSError(f"midiInOpen({self.name}) failed: MMRESULT {r} (is another program holding it?)")
        _w.midiInStart(self.h)

    def close(self):
        if self.h:
            _w.midiInStop(self.h)
            _w.midiInReset(self.h)
            _w.midiInClose(self.h)
            self.h = None


if __name__ == "__main__":
    print("inputs: ", inputs())
    print("outputs:", outputs())
