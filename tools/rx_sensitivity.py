"""Find the receiver gain and filter that give the best signal to noise ratio.

Uses a weak steady tone from the tracker, and measures it and the noise beside it.
"""
import argparse, time
import numpy as np
from rx_stream import Stream, RATE
from rx_timing import Receiver
from sweep import C5

a = argparse.ArgumentParser()
a.add_argument("--mhz", type=int, default=2305)
a.add_argument("--att", type=int, default=120)
a.add_argument("--shift", type=int, default=5000)
a.add_argument("--gains", type=int, nargs="+", default=[30, 45, 60, 66, 72, 78, 82])
a.add_argument("--filters", type=int, nargs="+", default=[-1, 0, 32, 60], help="-1 leaves it as calibrated")
a = a.parse_args()
rx, tx = Receiver(), C5()
N = 5000


def measure():
    st, x, peak = Stream(rx), [], 0
    t0 = time.time()
    while len(x) * 128 < 4 * N + 1000 and time.time() - t0 < 3:
        for _, v, _, p in st.read():
            x.append(v)
            peak = max(peak, p)
    st.close()
    time.sleep(0.1)
    rx.s.reset_input_buffer()
    rx.s.timeout = 3
    x = np.concatenate(x)[1000:]
    s = np.mean([np.abs(np.fft.fft(x[i:i + N] * np.hanning(N))) ** 2 for i in range(0, len(x) - N + 1, N)], 0)
    s /= (np.hanning(N) ** 2).sum() * RATE  # power per Hz
    f = np.fft.fftfreq(N, 1 / RATE)
    near = np.abs(f) < 9e3
    k = np.argmax(np.where(near, s, 0))
    return 10 * np.log10(np.median(s[near])), 10 * np.log10(s[np.abs(f - f[k]) < 100].sum() * RATE / N), \
        10 * np.log10(s[np.abs(np.abs(f - f[k]) - 3300) < 300].max() / s[k]), peak, f[k]


def sweep():
    out = {}
    for fl in a.filters:
        rx.cmd(f"tune {a.mhz - 1} 40")
        if fl >= 0:
            rx.cmd(f"filter {fl}")
        rx.cmd(f"shift {a.shift}")
        for g in a.gains:
            rx.cmd(f"gain {g}")
            out[fl, g] = measure()
    return out


try:  # noise with the tracker silent, because its own phase noise is larger
    print(tx.cmd("off"), "|", tx.cmd(f"freq {a.mhz}000000"), "|", tx.cmd("idle"))
    quiet = sweep()
    print(tx.cmd(f"on {a.att} 60"), "|", tx.cmd("tone 1000"))
    loud = sweep()
    print("filter gain  signal  noise/Hz  SNR in 2.5k  copy  peak  tone Hz")
    for key, (n, *_) in quiet.items():
        _, s, copy, peak, f = loud[key]
        print(f"{key[0]:5d} {key[1]:4d}  {s:6.1f}  {n:7.1f}  {s - n - 34:8.1f}  {copy:8.1f} {peak:5d} {f:+7.0f}")
finally:
    print(tx.cmd("off"), "|", tx.cmd("horus 2000000000 30"))
