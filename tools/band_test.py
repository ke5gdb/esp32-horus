"""Tune across both bands and check frequency, level and spurs, in short bursts."""
import sys, time
import numpy as np
from sweep import C5, Pluto

mhz = [float(x) for x in sys.argv[1:]] or [2305, 5650, 5760, 5800, 5840, 5920, 2305, 5800, 2305]
c5, sdr = C5(), Pluto(gain=40, rate=2_400_000)
fs = float(sdr.ch.attrs["sampling_frequency"].value)


def look(hz):
    x = sdr.capture(1 << 17)
    s = np.abs(np.fft.fft(x * np.blackman(len(x))))
    f = np.fft.fftfreq(len(x), 1 / fs)
    s[np.abs(f) < 3000] = 1e-9
    k = int(np.argmax(s))
    near = (np.abs(f - f[k]) > 150) & (np.abs(f - f[k]) < 20e3)
    level = 20 * np.log10(s[k] / np.blackman(len(x)).sum())
    return sdr.f0 + f[k] - hz, level, 20 * np.log10(s[near].max() / s[k])


try:
    print(c5.cmd("off"), "|", c5.cmd("trim"))
    for m in mhz:
        hz = int(m * 1e6)
        sdr.tune(hz - 300e3)
        c5.cmd("off")
        r = c5.cmd(f"freq {hz}")
        out = []
        for offset in (0, 270, 810):
            c5.cmd(f"tone {offset}")
            c5.cmd("on 80 4")
            time.sleep(0.05)
            out.append(look(hz))
        c5.cmd("off")
        print(f"{m:7.1f} MHz: " + "; ".join(f"{e:+7.0f} Hz {l:6.1f} dBFS spur {s:.0f}" for e, l, s in out), "|", r.split(" ", 2)[2], flush=True)
    print(c5.cmd("status"))
finally:
    print(c5.cmd("off"))
