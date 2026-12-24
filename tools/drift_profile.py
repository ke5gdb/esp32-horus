"""Carrier drift during each Horus packet in a recording made by horus_rx.py.

Every tone is a multiple of the spacing, so the tone frequency modulo the spacing
follows the carrier without needing to decode the data.
"""
import argparse, os
import numpy as np

p = argparse.ArgumentParser()
p.add_argument("file", nargs="?", default=os.path.join(os.environ.get("TEMP", "/tmp"), "horus_iq.raw"))
p.add_argument("--spacing", type=float, default=270)
a = p.parse_args()
FS, SPS = 48000, 480
raw = np.fromfile(a.file, np.int16).astype(np.float32)
x = raw[0::2] + 1j * raw[1::2]
power = np.convolve(np.abs(x) ** 2, np.ones(SPS) / SPS, "same")
on = np.flatnonzero(np.diff(np.r_[0, power > power.max() / 4, 0].astype(int)))
for start, end in zip(on[0::2], on[1::2]):
    if end - start < 3 * FS:
        continue
    best = None
    for off in range(0, SPS, 24):  # symbol timing with the purest tones
        n = (end - start - off) // SPS
        seg = x[start + off : start + off + n * SPS].reshape(n, SPS)[:, 24:-24]
        sp = np.abs(np.fft.fft(seg * np.hanning(seg.shape[1]), 16384, axis=1))
        q = (sp.max(1) / np.sqrt((sp**2).mean(1))).mean()
        if best is None or q > best[0]:
            best = q, np.fft.fftfreq(16384, 1 / FS)[sp.argmax(1)]
    phase = np.unwrap(best[1] / a.spacing * 2 * np.pi)
    drift = phase / (2 * np.pi) * a.spacing
    t = (np.arange(len(drift)) + 0.5) / 100
    points = [0.05, 0.1, 0.2, 0.35, 0.5, 0.75, 1, 1.5, 2, 2.5, 3, 3.5, 3.85]
    ref = np.median(drift[:4])
    print(f"packet at {start / FS:.2f} s, {len(drift) / 100:.2f} s long; drift from start, Hz:")
    print("  " + ", ".join(f"{q:g}s {np.median(drift[np.abs(t - q) < 0.045]) - ref:+.0f}" for q in points))
