"""Estimate the Pluto's dBFS-to-dBm offset from its thermal noise floor.

Assumes the input is terminated near room temperature. Accuracy is limited by
the assumed noise figure, so treat the result as good to several dB.
"""
import numpy as np
from sweep import Pluto

NF_DB = 5  # assumed; the plausible range is about 3 to 10 dB
for gain in (50, 60, 70):
    sdr = Pluto(gain=gain)
    for hz in (2305e6, 2395e6):
        sdr.tune(hz)
        x = sdr.capture(1 << 16)
        w = np.blackman(len(x))
        p = np.abs(np.fft.fft(x * w)) ** 2 / (w**2).sum() / sdr.rate  # FS^2/Hz
        f = np.abs(np.fft.fftfreq(len(x), 1 / sdr.rate))
        d = 10 * np.log10(np.median(p[(f > 50e3) & (f < 700e3)]) / np.log(2))
        off = d - (-174 + NF_DB)
        print(f"gain {gain} {hz / 1e6:.0f} MHz: noise {d:.1f} dBFS/Hz -> dBm = dBFS - {off:.0f}")
    del sdr
