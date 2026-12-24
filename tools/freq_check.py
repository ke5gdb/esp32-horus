"""Measure the true frequency of the lowest Horus tone in packets sent by themselves.

Only listens. The answer is as good as the Pluto's own calibration.
"""
import argparse, time
import numpy as np
from scipy.signal import firwin, upfirdn
from sweep import Pluto, iio

p = argparse.ArgumentParser()
p.add_argument("--mhz", type=float, default=2305, help="dial frequency")
p.add_argument("--offset", type=float, default=1000, help="lowest tone above the dial frequency, Hz")
p.add_argument("--seconds", type=float, default=48)
p.add_argument("--gain", type=float, default=30)
a = p.parse_args()
DEC, HOP = 50, 480
hz = a.mhz * 1e6
sdr = Pluto(gain=a.gain, rate=2_400_000)
sdr.tune(hz - 200e3)
rate = float(sdr.ch.attrs["sampling_frequency"].value)
fs = rate / DEC
taps = firwin(801, 20e3, fs=rate)
buf = iio.Buffer(sdr.rx, 1 << 18)
for _ in range(5):
    buf.refill()
parts, peak, t0 = [], 0, time.time()
while time.time() - t0 < a.seconds:
    buf.refill()
    raw = np.frombuffer(buf.read(), dtype=np.int16).copy()
    peak = max(peak, np.abs(raw.astype(np.int32)).max())
    parts.append(raw)
del buf
settings = sdr.ch.attrs["hardwaregain"].value, float(sdr.lo.attrs["frequency"].value)
if float(settings[0].split()[0]) != a.gain or settings[1] != sdr.f0:
    print("WARNING: another program changed the Pluto's settings:", settings)
print(f"ADC peak {peak / 2048:.2f}, xo_correction {sdr.phy.attrs['xo_correction'].value}")
shift, n0, out = hz - sdr.f0, 0, []
for raw in parts:  # block by block; the filter edges cost a few samples each
    x = (raw[0::2] + 1j * raw[1::2]) / 2048
    n = n0 + np.arange(len(x))
    n0 += len(x)
    y = upfirdn(taps, x * np.exp(-2j * np.pi * ((shift / rate * n) % 1)), 1, DEC)
    out.append(y[8 : 8 + len(x) // DEC])
y = np.concatenate(out)
seg = y[: len(y) // HOP * HOP].reshape(-1, HOP)
s = np.abs(np.fft.fft(seg * np.hanning(HOP), 8192, axis=1))
f, level = np.fft.fftfreq(8192, 1 / fs)[s.argmax(1)], s.max(1)
on = np.r_[0, (level > level.max() / 3).astype(int), 0]
edges = np.flatnonzero(np.diff(on))
runs = []
for i, j in zip(edges[0::2], edges[1::2]):  # join runs split by weak blocks
    if runs and i - runs[-1][1] < 20:
        runs[-1][1] = j
    else:
        runs.append([i, j])
for i, j in runs:
    if not 380 < j - i < 405:
        continue
    lowest = [np.percentile(f[i + k : i + k + 98], 4) - a.offset for k in (0, 98, 196, 294)]
    print(f"packet at {i * HOP / fs:5.1f} s: lowest tone {(hz + a.offset + np.mean(lowest)) / 1e6:.6f} MHz, "
          f"error by quarter: " + " ".join(f"{v:+.0f}" for v in lowest) + " Hz")
