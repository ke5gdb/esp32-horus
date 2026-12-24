"""Level, harmonic-free spur and heating against drive, using bursts of about 0.4 s."""
import re, sys, time
import numpy as np
from sweep import C5, Pluto

hz = float(sys.argv[1]) * 1e6
atts = [int(x) for x in sys.argv[2:]]
c5, sdr = C5(), Pluto(gain=40, rate=2_400_000)
fs, n = float(sdr.ch.attrs["sampling_frequency"].value), 1 << 15
w, f = np.blackman(n), np.fft.fftfreq(n, 1 / fs)
temp = lambda: float(re.search(r"temp=(\S+)", c5.cmd("status")).group(1))
try:
    c5.cmd("off"), c5.cmd(f"freq {hz:.0f}")
    sdr.tune(hz - 300e3)
    for att in atts:
        a = temp()
        t0 = time.time()
        while c5.cmd(f"on {att} 2").startswith("ERR"):
            time.sleep(1.5)
            a, t0 = temp(), time.time()
        s = np.abs(np.fft.fft(sdr.capture(n) * w)) / w.sum()
        s[np.abs(f - 300e3) > 20e3] = 0
        time.sleep(max(0, t0 + 0.4 - time.time()))
        r = c5.cmd("status")
        b = float(re.search(r"temp=(\S+)", r).group(1))
        c5.cmd("off")
        print(f"att {att:3d}: {20 * np.log10(s.max()):6.1f} dBFS, ADC {sdr.peak:.2f}, {a:.0f} C {b - a:+.0f}", "" if "carrier=1" in r else "STOPPED", flush=True)
        time.sleep(1.2)
finally:
    print(c5.cmd("off"))
