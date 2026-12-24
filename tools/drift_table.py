"""Turn the drift of the full 5.8 GHz packets in recordings into the firmware's tables.

Give each recording as file=T1,T2,... with the starting chip temperature of each full
packet, from the console log. Add --cancelled if drift cancelling was on.
"""
import os, re, sys
import numpy as np
from scipy.signal import savgol_filter

FS, SPS, SPACING = 48000, 480, 270
curves, temps = [], []
for arg in sys.argv[1:]:
    if arg.startswith("--"):
        continue
    path, given = arg.rsplit("=", 1)
    before = len(curves)
    raw = np.fromfile(path, np.int16).astype(np.float32)
    x = raw[0::2] + 1j * raw[1::2]
    power = np.convolve(np.abs(x) ** 2, np.ones(SPS) / SPS, "same")
    on = np.flatnonzero(np.diff(np.r_[0, power > power.max() / 4, 0].astype(int)))
    for start, end in zip(on[0::2], on[1::2]):
        if not 3.9 * FS < end - start < 3.95 * FS:
            continue
        best = None
        for off in range(0, SPS, 24):
            n = (end - start - off) // SPS
            seg = x[start + off : start + off + n * SPS].reshape(n, SPS)[:, 24:-24]
            s = np.abs(np.fft.fft(seg * np.hanning(432), 16384, axis=1))
            q = (s.max(1) / np.sqrt((s**2).mean(1))).mean()
            if best is None or q > best[0]:
                best = q, np.fft.fftfreq(16384, 1 / FS)[s.argmax(1)]
        d = np.unwrap(best[1] / SPACING * 2 * np.pi) / (2 * np.pi) * SPACING
        t = (np.arange(len(d)) + 0.5) / 100
        d = savgol_filter(d, 21, 3)
        d -= np.polyval(np.polyfit(t[:12], d[:12], 2), 0)
        curves.append(np.interp(np.arange(33) * 0.125, t, d, left=0))
    temps += [float(v) for v in given.split(",")]
    assert len(temps) == len(curves), f"{path}: {len(curves) - before} full packets"
c, temps = np.array(curves), np.array(temps)
if "--cancelled" in sys.argv:  # what was recorded is what the firmware's table left over
    text = open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "firmware", "main", "drift.c")).read()
    table = lambda name: np.array(re.search(name + r"\[\] = \{(?:\s*//.*)?([^}]*)\}", text).group(1).replace(",", " ").split(), float)
    slope = table("drift_5g_slope") if "drift_5g_slope" in text else np.zeros(33)
    c = c + table("drift_5g_hz") + slope / 10 * (np.clip(temps, 50, 62)[:, None] - 55)
fit = np.polyfit(temps - 55, c, 1) if np.ptp(temps) > 2 else np.array([0 * c[0], c.mean(0)])
left = c - fit[1] - fit[0] * (temps[:, None] - 55)
print(len(c), "packets from", temps.min(), "to", temps.max(), "C; largest left over per packet, Hz:", np.abs(left).max(1).round())
print("at 55 C, Hz:", ", ".join(f"{v:.0f}" for v in fit[1]))
print("change per 10 C, Hz:", ", ".join(f"{v * 10:.0f}" for v in fit[0]))
