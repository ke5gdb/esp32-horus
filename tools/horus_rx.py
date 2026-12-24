"""Receive Horus v3 from the C5 with the Pluto and decode it with horusdemodlib.

Capture runs here; decoding runs in a Python that has horusdemodlib installed.
Decoding is offline and nothing is uploaded.
"""
import argparse, os, subprocess, time
import numpy as np
from scipy.signal import firwin, upfirdn
from sweep import C5, Pluto, iio

HERE = os.path.dirname(os.path.abspath(__file__))
p = argparse.ArgumentParser()
p.add_argument("--decoder-python", default=os.path.join(HERE, "..", "..", "horus-gui-ke5gdb", "venv", "Scripts", "python.exe"))
p.add_argument("--count", type=int, default=4)
p.add_argument("--interval", type=int, default=8)
p.add_argument("--listen", type=float, help="only receive, for this many seconds, sending no commands")
p.add_argument("--mhz", type=float, default=2305)
p.add_argument("--gain", type=float, default=30)
p.add_argument("--out", default=os.path.join(os.environ.get("TEMP", "/tmp"), "horus_iq.raw"))
a = p.parse_args()

DEC = 50
hz = int(a.mhz * 1e6)
c5, sdr = C5(), Pluto(gain=a.gain, rate=2_400_000)
sdr.tune(hz - 200e3)
if not a.listen:
    print(c5.cmd("off"))
secs = a.listen or (a.count - 1) * a.interval + 6
buf = iio.Buffer(sdr.rx, 1 << 18)
for _ in range(5):
    buf.refill()
if not a.listen:
    print(c5.cmd(f"horus {a.count} {a.interval}"))  # after capture starts, so none is missed
parts, t0 = [], time.time()
while time.time() - t0 < secs:
    buf.refill()
    parts.append(np.frombuffer(buf.read(), dtype=np.int16).copy())
took = time.time() - t0
del buf
print(c5.s.read(4000).decode(errors="replace").replace("rf>", "").strip())
print(c5.cmd("status"))
raw = np.concatenate(parts).astype(np.float32) / 2048
x = raw[0::2] + 1j * raw[1::2]
found = {k: float(sdr.ch.attrs[k].value.split()[0]) for k in ("hardwaregain", "sampling_frequency")}
print(f"ADC peak {np.abs(raw).max():.3f} of 1, samples near full scale {np.count_nonzero(np.abs(raw) > 0.95)}, "
      f"gain {found['hardwaregain']:.0f} dB")
if found["hardwaregain"] != a.gain or abs(found["sampling_frequency"] - sdr.rate) > 10 or float(sdr.lo.attrs["frequency"].value) != sdr.f0:
    print("WARNING: another program changed the Pluto's settings; do not trust this run")
print(f"captured {len(x) / sdr.rate:.1f} s of signal in {took:.1f} s (less means dropped samples)")

# Put the dial frequency at +1.5 kHz, so the tones start near +2.5 kHz and have room
# to be off either way, and decimate to 48 kHz.
x = x * np.exp(-2j * np.pi * ((200e3 - 1500) * np.arange(len(x)) / sdr.rate % 1))
y = upfirdn(firwin(801, 10e3, fs=sdr.rate), x, 1, DEC)
y = y / np.abs(y).max() * 0.5 * 32767
iq = np.empty(2 * len(y), np.int16)
iq[0::2], iq[1::2] = y.real, y.imag
iq.tofile(a.out)
r = subprocess.run([a.decoder_python, os.path.join(HERE, "horus_decode.py"), a.out], capture_output=True, text=True, timeout=60)
print(r.stdout, r.stderr[-1500:])
