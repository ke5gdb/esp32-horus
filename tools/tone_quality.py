"""Drift-tolerant checks of fine steps and 4FSK."""
import argparse, time
import numpy as np
from sweep import C5, Pluto

TEST = bytes.fromhex("1b1b1b1bd82ca2563f4c08a2ba6f84076d82ca2563f4c08a2ba6f84076"[:58])
SYMS = np.array([(b >> s) & 3 for b in TEST for s in (6, 4, 2, 0)])
STEP = 48e6 / 3 / 2**18

p = argparse.ArgumentParser()
p.add_argument("--mhz", type=float, default=2305)
p.add_argument("--att", type=int, default=80)
p.add_argument("--gain", type=float, default=50)
p.add_argument("--spacing", type=float, default=270, help="4FSK tone spacing, Hz")
a = p.parse_args()
c5, sdr = C5(), Pluto(gain=a.gain, rate=2_500_000)
FS = sdr.rate / 100


def narrow(x, center):
    x = x * np.exp(-2j * np.pi * center * np.arange(len(x)) / sdr.rate)
    for d in (10, 10):
        h = np.hamming(8 * d + 1) * np.sinc(np.arange(-4 * d, 4 * d + 1) / d)
        x = np.convolve(x, h / h.sum(), "same")[::d]
    return x


def peak(x):
    n = len(x) * 4
    s = np.abs(np.fft.fft(x * np.hanning(len(x)), n)) + 1e-12
    k = int(np.argmax(s))
    al, b, g = np.log(s[k - 1]), np.log(s[k]), np.log(s[(k + 1) % n])
    return np.fft.fftfreq(n, 1 / FS)[k] + 0.5 * (al - g) / (al - 2 * b + g) * FS / n


try:
    hz = int(a.mhz * 1e6)
    print(c5.cmd("off"), "|", c5.cmd(f"freq {hz}"), "|", c5.cmd(f"on {a.att}"))
    sdr.tune(hz - 100e3)
    f, s = sdr.spectrum(sdr.capture(1 << 18))
    s[np.abs(f) < 3000] = -200
    fc = f[np.argmax(s)]

    # Alternate every test step with step 0 so drift cancels.
    fc += peak(narrow(sdr.capture(1 << 17), fc))
    log, rows = [], []
    t0 = time.time()

    def measure(n):
        c5.cmd(f"step {n}")
        v = peak(narrow(sdr.capture(1 << 17), fc))
        return time.time() - t0, v

    r0 = measure(0)
    for n in (1, 2, 4, 8, 12, -4):
        m, r1 = measure(n), measure(0)
        ref = np.interp(m[0], [r0[0], r1[0]], [r0[1], r1[1]])
        rows.append((n, n * STEP, m[1] - ref))
        r0 = r1
    print("fine steps, drift removed (step: expected / measured Hz):")
    print("  " + "; ".join(f"{n}: {e:.1f}/{m:.1f}" for n, e, m in rows))

    # The same for offsets between steps, which need the fast switching.
    def tone(hz):
        c5.cmd(f"tone {hz}")
        x = narrow(sdr.capture(1 << 18), fc)
        return time.time() - t0, peak(x), x

    print("tones between steps, drift removed (expected / measured Hz, strongest spur dBc):")
    r0 = tone(0)
    for hz in (30.5, 61, 100, 270, 540, 810):
        m, r1 = tone(hz), tone(0)
        ref = np.interp(m[0], [r0[0], r1[0]], [r0[1], r1[1]])
        x = m[2][100:-100]
        s = np.abs(np.fft.fftshift(np.fft.fft(x * np.blackman(len(x)))))
        f = np.fft.fftshift(np.fft.fftfreq(len(x), 1 / FS))
        spur = s[(np.abs(f - m[1]) > 100) & (np.abs(f) < 8000)].max() / s.max()
        print(f"  {hz}: {hz:.1f}/{m[1] - ref:.1f}, {20 * np.log10(spur):.0f} dBc")
        r0 = r1

    fc += r0[1]
    print(c5.cmd(f"fsk 100 {a.spacing}"))
    y = narrow(sdr.capture(1 << 22), fc)
    sps = int(FS / 100)
    best = None
    for off in range(0, sps, 10):
        seg = y[off:off + (len(y) - off) // sps * sps].reshape(-1, sps)[:, 20:-20]
        sp = np.abs(np.fft.fft(seg * np.hanning(seg.shape[1]), 4096, axis=1))
        q = (sp.max(1) / np.sqrt((sp**2).mean(1))).mean()
        if best is None or q > best[0]:
            best = q, off, np.fft.fftfreq(4096, 1 / FS)[sp.argmax(1)]
    fr = best[2]
    t = np.arange(len(fr)) / 100
    fits = []
    for r in range(len(SYMS)):
        sy = np.resize(np.roll(SYMS, -r), len(fr))
        A = np.c_[np.ones_like(t), t, sy]
        c, *_ = np.linalg.lstsq(A, fr, rcond=None)
        res = fr - A @ c
        fits.append((np.sqrt((res**2).mean()), r, c, np.count_nonzero(np.abs(res) > a.spacing / 2)))
    rms, r, c, bad = min(fits, key=lambda z: z[0])
    print(f"4FSK: {len(fr)} symbols, {bad} errors, spacing {c[2]:.1f} Hz (expect {a.spacing:.1f}), "
          f"drift {c[1]:+.0f} Hz/s, residual {rms:.1f} Hz rms")

    print(c5.cmd("status"))  # carrier=0 here would invalidate the run
finally:
    print(c5.cmd("off"))
