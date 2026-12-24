"""Output level and chip heating for each drive setting, in short shuffled bursts."""
import random, re, sys, time
import numpy as np
from sweep import C5, Pluto

HZ = float(sys.argv[1]) * 1e6 if len(sys.argv) > 1 else 2305e6
atts = [int(x) for x in sys.argv[2:]] or [0, 8, 20, 28, 36, 44, 52, 60, 70, 80, 100, 120]
random.Random(1).shuffle(atts)
c5, sdr = C5(), Pluto(gain=35)
temp = lambda: float(re.search(r"temp=(\S+)", c5.cmd("status")).group(1))
rows = []
try:
    c5.cmd("off"), c5.cmd(f"freq {HZ:.0f}")
    sdr.tune(HZ - 300e3)
    for att in atts:
        a = temp()
        t0 = time.time()
        while c5.cmd(f"on {att} 5").startswith("ERR"):  # too hot to start
            time.sleep(2)
            a, t0 = temp(), time.time()
        f, s = sdr.spectrum(sdr.capture(1 << 14))
        near = np.abs(f - 300e3) < 60e3
        time.sleep(max(0, t0 + 2.5 - time.time()))
        b, on = temp(), "carrier=1" in c5.cmd("status")
        c5.cmd("off")
        rows.append((att, s[near].max(), a, b - a, on))
        time.sleep(3)
finally:
    print(c5.cmd("off"))
for att, level, a, rise, on in sorted(rows):
    print(f"att {att:3d} ({att / 4:4.1f} dB): level {level:6.1f} dBFS, start {a:.0f} C, rise {rise:+.0f} C", "" if on else "STOPPED")
