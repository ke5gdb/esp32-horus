"""Many quick band changes with very short, low-drive bursts, counting lock failures."""
import sys, time
import numpy as np
from sweep import C5, Pluto

seconds, targets = float(sys.argv[1]), [float(x) for x in sys.argv[2:]]
check = targets[-1]  # only this one is measured; the others are just visited
c5, sdr = C5(), Pluto(gain=50, rate=2_400_000)
fs, n = float(sdr.ch.attrs["sampling_frequency"].value), 1 << 13
w, f = np.blackman(n), np.fft.fftfreq(n, 1 / fs)
sdr.tune(check * 1e6 - 300e3)
good, bad, t0 = 0, [], time.time()
try:
    c5.cmd("off")
    while time.time() - t0 < seconds:
        for m in targets:
            reply = c5.cmd(f"freq {int(m * 1e6)}")
        c5.cmd("tone 0")  # applies the GPS correction
        while c5.cmd("on 100 2").startswith("ERR"):
            time.sleep(1)
        s = np.abs(np.fft.fft(sdr.capture(n) * w)) / w.sum()
        on = "carrier=1" in c5.cmd("status")
        c5.cmd("off")
        ok = s[np.abs(f - 300e3) < 6e3].max() > 0.01
        good += ok
        if not ok:
            regs = c5.cmd("reg")
            bad.append((good + len(bad), reply.split("cal=")[1][:4], on, regs[8:]))
        elif good == 1:
            print("good regs:", reply.split("cal=")[1][:4], c5.cmd("reg")[8:])
    print(f"{check} MHz: {good} good, {len(bad)} bad;", c5.cmd("status"))
    for b in bad[:6]:
        print("  bad", *b)
finally:
    print(c5.cmd("off"))
