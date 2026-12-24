"""Hop between frequencies and count how often the carrier is on frequency."""
import sys, time
import numpy as np
from sweep import C5, Pluto

rounds = int(sys.argv[1])
mhz = [float(x) for x in sys.argv[2:]]
c5, sdr = C5(), Pluto(gain=40, rate=2_400_000)
fs = float(sdr.ch.attrs["sampling_frequency"].value)
n = 1 << 14
w, f = np.blackman(n), np.fft.fftfreq(n, 1 / fs)
log = {m: [] for m in mhz}
try:
    c5.cmd("off")
    for _ in range(rounds):
        for m in mhz:
            sdr.tune(m * 1e6 - 300e3)
            cal = c5.cmd(f"freq {int(m * 1e6)}").split("cal=")[1][:4]
            c5.cmd("tone 0")
            while c5.cmd("on 80 4").startswith("ERR"):  # too hot to start
                time.sleep(2)
            marks = ""
            for _ in range(4):  # repeated looks, to see a late lock
                x = sdr.capture(n)
                s = np.abs(np.fft.fft(x * w)) / w.sum()
                s[np.abs(f) < 3000] = 0
                k = int(np.argmax(s))
                marks += "+" if abs(f[k] - 300e3) < 5e3 and s[k] > 0.005 else "-"
            if "carrier=1" not in c5.cmd("status"):
                marks += "(stopped)"
            c5.cmd("off")
            time.sleep(0.4)
            log[m].append(cal[2:] + marks)
    for m, v in log.items():
        print(f"{m:7.1f} MHz: good at once {sum(x.endswith('++++') for x in v)}/{len(v)}:", " ".join(v))
    print(c5.cmd("status"))
finally:
    print(c5.cmd("off"))
