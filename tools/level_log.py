"""Log received level over time while cabling is changed. Pulsed to limit heat."""
import argparse, re, time
import numpy as np
from sweep import C5, Pluto

p = argparse.ArgumentParser()
p.add_argument("--mhz", type=int, default=2440)
p.add_argument("--att", type=int, default=80)
p.add_argument("--secs", type=float, default=45)
p.add_argument("--gain", type=float, default=50)
a = p.parse_args()
hz = a.mhz * 1_000_000
c5, sdr = C5(), Pluto(gain=a.gain)
sdr.tune(hz - 300e3)
c5.cmd(f"freq {hz}")
t0, rows = time.time(), []
try:
    while time.time() - t0 < a.secs:
        r = c5.cmd(f"on {a.att} 2")
        f, s = sdr.spectrum(sdr.capture(1 << 14))
        ok = "carrier=1" in c5.cmd("status")
        c5.cmd("off")
        near = np.abs(f - 300e3 - 20e-6 * hz) < 40e3
        rows.append((time.time() - t0, s[near].max(), np.median(s), sdr.peak, ok))
        time.sleep(0.25)
    for t, l, n, pk, ok in rows:
        print(f"{t:5.1f}s {l:6.1f} dBFS {'#' * max(0, int((l + 100) / 1.5))}{'' if ok else '  CARRIER STOPPED'}{'  CLIPPING' if pk > 0.9 else ''}")
    print(c5.cmd("status"))
finally:
    print(c5.cmd("off"))
