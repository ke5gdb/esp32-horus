"""Chip temperature rise during 6 s of carrier at several drive settings."""
import re, time
from sweep import C5

c5 = C5()
temp = lambda: float(re.search(r"temp=(\S+)", c5.cmd("status")).group(1))
try:
    print(c5.cmd("off"), c5.cmd("freq 2305000000"))
    for att in (80, 20, 160, 80, 20):
        start = temp()
        c5.cmd(f"on {att} 8")
        t0, v = time.time(), []
        for t in range(1, 7):
            time.sleep(max(0, t0 + t - time.time()))
            v.append(temp() - start)
        ok = "carrier=1" in c5.cmd("status")
        c5.cmd("off")
        print(f"attenuation {att / 4:4.0f} dB: start {start:.1f} C, rise after 1..6 s:",
              " ".join(f"{x:+.0f}" for x in v), "" if ok else "STOPPED EARLY", flush=True)
        time.sleep(6)
finally:
    print(c5.cmd("off"))
