"""Compare our carrier with Espressif's own tone and Wi-Fi packets at 2462 MHz."""
import re, time
import numpy as np
from sweep import C5, Pluto

CH, HZ, GAIN, CAL = 11, 2462e6, 40, 36  # CAL: rough dBFS to dBm offset at gain 40
c5, sdr = C5(), Pluto(gain=GAIN, rate=25_000_000)
sdr.ch.attrs["rf_bandwidth"].value = "20000000"
print("RX port:", sdr.ch.attrs["rf_port_select"].value, "| gain", sdr.ch.attrs["hardwaregain"].value)
sdr.tune(HZ - 1e6)


def measure(label):
    pw = []
    for _ in range(8):
        x = sdr.capture(1 << 16)
        x = x - x.mean()
        pw.append((np.abs(x[: len(x) // 250 * 250].reshape(-1, 250)) ** 2).mean(1))
    pw = 10 * np.log10(np.concatenate(pw) + 1e-15)
    top = np.percentile(pw, 95)
    print(f"{label:22s} burst level {top:6.1f} dBFS, floor {np.percentile(pw, 2):6.1f}, "
          f"~{top - CAL + 61:+.0f} dBm at IPEX, ADC peak {sdr.peak:.2f}", flush=True)


def wait_done():
    buf, end = "", time.time() + 12
    while "DONE" not in buf and time.time() < end:
        buf += c5.s.read(256).decode(errors="replace")
    print("  finished" if "DONE" in buf else f"  NO DONE: {buf[-300:]!r}")


def cool(limit=58, wait=14):
    end = time.time() + wait
    while True:
        t = float(re.search(r"temp=(\S+)", c5.cmd("status")).group(1))
        if t <= limit or time.time() > end:
            print(f"[{t:.0f} C]", end=" ")
            return
        time.sleep(1)


try:
    measure("transmitter off")
    cool(); print(c5.cmd(f"ref packets {CH}")); time.sleep(0.3); measure("Wi-Fi packets 1 Mb/s"); wait_done()
    cool(); print(c5.cmd(f"ref tone {CH}")); time.sleep(0.3); measure("Espressif tone"); wait_done()
    cool(); print(c5.cmd(f"freq {int(HZ)}"), "|", c5.cmd("on 0 5")); measure("our tone, att 0")
    print(c5.cmd("status"))
finally:
    print(c5.cmd("off"))
