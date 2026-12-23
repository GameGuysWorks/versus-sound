#!/usr/bin/env python3
"""ホスト（fc85host.dll）を組む。

    py host/build.py            → runtime/fc85host.dll

g++（w64devkit など。環境変数 CXX か PATH）か、なければ Visual Studio の cl を使う。fc85emu.dll は動かすときに読むので、
組むときには要らない。音の操作や曲・ROM を直すだけなら、組み直さなくてよい（runtime の包みに組んだものが入っている）。
"""
import os
import shutil
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(os.path.dirname(HERE), "runtime", "fc85host.dll")
SRC = ["fc85host.cpp", "fc85_wasapi.cpp"]


def vcvars():
    vw = os.path.expandvars(r"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe")
    if not os.path.isfile(vw):
        return None
    d = subprocess.run([vw, "-latest", "-property", "installationPath"], capture_output=True, text=True).stdout.strip()
    p = os.path.join(d, "VC", "Auxiliary", "Build", "vcvars64.bat")
    return p if d and os.path.isfile(p) else None


def main():
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    tmp = OUT + ".new"
    cxx = os.environ.get("CXX") or shutil.which("g++")
    if cxx:
        cmd = [cxx, "-std=c++17", "-O2", "-Wall", "-shared", "-static", "-o", tmp, *SRC, "-lole32", "-lavrt", "-lwinmm", "-luuid"]
        r = subprocess.run(cmd, cwd=HERE).returncode
    else:
        bat = vcvars()
        if not bat:
            sys.exit("C++ のコンパイラがない（g++ を PATH に入れるか、Visual Studio の C++ を入れる）")
        obj = os.path.join(os.path.dirname(HERE), "build", "host")
        os.makedirs(obj, exist_ok=True)
        line = (f'call "{bat}" >nul && cl /nologo /utf-8 /std:c++17 /O2 /EHsc /MT /LD {" ".join(SRC)} '
                f'/Fo"{obj}\\\\" /Fe"{tmp}" /link /IMPLIB:"{obj}\\fc85host.lib" ole32.lib avrt.lib uuid.lib')
        r = subprocess.run(line, cwd=HERE, shell=True).returncode
    if r:
        sys.exit(r)
    os.replace(tmp, OUT)
    print("組んだ：runtime/fc85host.dll", os.path.getsize(OUT), "byte")


if __name__ == "__main__":
    main()
