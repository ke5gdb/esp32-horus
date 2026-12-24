"""Capture IQ from a PlutoSDR and report the strongest spectral peaks.

Receive only. Example: python tools/pluto_rx.py --freq 2305e6 --offset 100e3
"""
import argparse, os
import numpy as np

# Any libiio 0.23+ works; this copy ships with Universal Radio Hacker.
LIBIIO_DIR = os.environ.get("LIBIIO_DIR", r"C:\Program Files\Universal Radio Hacker\_internal")
if os.name == "nt" and os.path.isdir(LIBIIO_DIR):
    os.environ["PATH"] = LIBIIO_DIR + os.pathsep + os.environ["PATH"]
    os.add_dll_directory(LIBIIO_DIR)
import iio

p = argparse.ArgumentParser()
p.add_argument("--uri", default="ip:192.168.2.1")
p.add_argument("--freq", type=float, default=2305e6, help="frequency of interest, Hz")
p.add_argument("--offset", type=float, default=100e3, help="tune this far below, to avoid the DC spike")
p.add_argument("--rate", type=int, default=2_500_000)
p.add_argument("--gain", type=float, default=30)
p.add_argument("--n", type=int, default=1 << 20)
p.add_argument("--save", help="write complex64 IQ to this file")
a = p.parse_args()

ctx = iio.Context(a.uri)
phy, rx = ctx.find_device("ad9361-phy"), ctx.find_device("cf-ad9361-lpc")
ch = phy.find_channel("voltage0", False)
lo = phy.find_channel("altvoltage0", True)
ch.attrs["sampling_frequency"].value = str(a.rate)
ch.attrs["rf_bandwidth"].value = str(int(a.rate * 0.8))
ch.attrs["gain_control_mode"].value = "manual"
ch.attrs["hardwaregain"].value = str(a.gain)
lo.attrs["frequency"].value = str(int(a.freq - a.offset))
for n in ("voltage0", "voltage1"):
    rx.find_channel(n).enabled = True
buf = iio.Buffer(rx, a.n)
for _ in range(3):  # discard samples from before the settings took effect
    buf.refill()
raw = np.frombuffer(buf.read(), dtype=np.int16).astype(np.float32) / 2048
x = raw[0::2] + 1j * raw[1::2]
f0 = float(lo.attrs["frequency"].value)
if a.save:
    x.astype(np.complex64).tofile(a.save)

w = np.blackman(len(x))
s = 20 * np.log10(np.abs(np.fft.fftshift(np.fft.fft(x * w))) / w.sum() + 1e-12)
f = np.fft.fftshift(np.fft.fftfreq(len(x), 1 / a.rate))
s[np.abs(f) < 2000] = -200
print(f"LO {f0/1e6:.6f} MHz, rate {a.rate}, bin {a.rate/len(x):.2f} Hz, "
      f"peak sample {np.abs(raw).max():.3f} FS, median bin {np.median(s):.1f} dBFS")
for _ in range(5):
    i = int(np.argmax(s))
    print(f"{(f0+f[i])/1e6:.6f} MHz  {s[i]:.1f} dBFS")
    s[np.abs(f - f[i]) < 5000] = -200
