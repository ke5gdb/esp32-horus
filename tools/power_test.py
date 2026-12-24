"""Conducted level versus frequency and attenuation, in short bursts.

Levels are dBFS at a fixed PlutoSDR gain. Differences are meaningful; absolute
power is not calibrated.
"""
import argparse, re, time
import numpy as np
from sweep import C5, Pluto

p = argparse.ArgumentParser()
p.add_argument("--gain", type=float, default=50)
p.add_argument("--rounds", type=int, default=3)
a = p.parse_args()
c5, sdr = C5(), Pluto(gain=a.gain)
t0 = time.time()


def level(target, expect):
    """Peak level near `expect` Hz; the receiver sits 300 kHz below target."""
    sdr.tune(target - 300e3)
    f, s = sdr.spectrum(sdr.capture(1 << 14))
    near = np.abs(sdr.f0 + f - expect) < 40e3
    return s[near].max(), np.median(s)


def burst(hz, att, harmonic=1):
    c5.cmd("off")
    c5.cmd(f"freq {hz}")
    c5.cmd(f"on {att} 5")
    r = level(hz * harmonic, hz * harmonic)
    st = c5.cmd("status")
    c5.cmd("off")
    if "carrier=1" not in st:
        raise SystemExit("firmware stopped the carrier: " + st)
    return r


try:
    print(c5.cmd("status"))
    freqs = [2304, 2305, 2307, 2310, 2320, 2330, 2340, 2350, 2360, 2380, 2395, 2410, 2440, 2480]
    lv = {m: [] for m in freqs}
    for _ in range(a.rounds):
        for m in freqs:
            lv[m].append(burst(m * 1_000_000, 80)[0])
    ref = np.median(lv[2440])
    print("level vs frequency, attenuation 20 dB:")
    for m, v in lv.items():
        print(f"  {m}: {np.median(v):6.1f} dBFS ({np.median(v) - ref:+5.1f} vs 2440)  spread {np.ptp(v):.1f}")
    for m in (2305, 2395):
        print(f"power control {m}:", " ".join(f"-{q / 4:g}:{burst(m * 1_000_000, q)[0]:.1f}" for q in (120, 80, 60, 40, 30, 20, 10, 0)),
              f"| ADC peak {sdr.peak:.2f}")
    for m in (2305, 2395):
        h, n = burst(m * 1_000_000, 20, 2)
        print(f"2nd harmonic {2 * m} MHz at -5 dB: {h:.1f} dBFS (noise {n:.1f}); carrier {burst(m * 1_000_000, 20)[0]:.1f}")
    print(c5.cmd("status"), "elapsed %.0f s" % (time.time() - t0))
finally:
    print(c5.cmd("off"))
