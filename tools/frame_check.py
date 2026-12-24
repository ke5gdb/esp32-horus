"""Fetch the last packet over serial and decode it with horusdemodlib, without a radio."""
import os, subprocess, sys, tempfile
import numpy as np
from sweep import C5

HERE = os.path.dirname(os.path.abspath(__file__))
PYTHON = os.path.join(HERE, "..", "..", "horus-gui-ke5gdb", "venv", "Scripts", "python.exe")
data = bytes.fromhex(C5().cmd("frame").split()[2])
symbols = np.array([(b >> s) & 3 for b in data for s in (6, 4, 2, 0)])
f = np.repeat(1500 + 270 * symbols, 480)
x = 8000 * np.exp(2j * np.pi * np.cumsum(f) / 48000)
x = np.concatenate([np.zeros(24000), x, np.zeros(48000)])
x = x + np.random.default_rng(0).normal(scale=400, size=(len(x), 2)) @ [1, 1j]
iq = np.empty(2 * len(x), np.int16)
iq[0::2], iq[1::2] = x.real, x.imag
path = os.path.join(tempfile.gettempdir(), "horus_frame.raw")
iq.tofile(path)
print(len(data), "bytes on air")
r = subprocess.run([PYTHON, os.path.join(HERE, "horus_decode.py"), path], capture_output=True, text=True, timeout=60)
print(r.stdout, r.stderr[-800:])
