"""Retune repeatedly in short bursts and count how often the PLL really locks.

Also checks odd fine steps and the attenuation control. Aborts if the firmware
stops the carrier for heat or timeout, since later readings would be invalid.
"""
import argparse, re, time
import numpy as np
from sweep import C5, Pluto

p = argparse.ArgumentParser()
p.add_argument("--freqs", type=float, nargs="+", default=[2300, 2303, 2304, 2305, 2306, 2308, 2310, 2395])
p.add_argument("--tries", type=int, default=10)
p.add_argument("--att", type=int, default=80)
p.add_argument("--gain", type=float, default=50)
p.add_argument("--budget", type=float, default=35)
a = p.parse_args()
c5, sdr = C5(), Pluto(gain=a.gain)
t0 = time.time()


def status():
    return re.search(r"carrier=(\d).*temp=(\S+) stop=(\S+)", c5.cmd("status")).groups()


def check():
    on, temp, stop = status()
    if on != "1":
        raise SystemExit(f"carrier stopped by firmware ({stop}, {temp} C); results after this are invalid")


try:
    print("start temp", status()[1])
    res = {m: [] for m in a.freqs}
    for _ in range(a.tries):
        if time.time() - t0 > a.budget:
            break
        for m in a.freqs:
            hz = int(m * 1e6)
            sdr.tune(hz - 300e3)
            code = re.search(r"cal=0x(\S+)", c5.cmd(f"freq {hz}")).group(1)
            c5.cmd(f"on {a.att} 5")
            f, s = sdr.spectrum(sdr.capture(1 << 15))
            check()
            c5.cmd("off")
            near = np.abs(f - 300e3 - 20e-6 * hz) < 30e3
            res[m].append((s[near].max() > np.median(s) + 25, code, s[near].max()))
    for m, r in res.items():
        lv = [x[2] for x in r if x[0]]
        print(f"{m:7.1f} MHz: {sum(x[0] for x in r)}/{len(r)}  level {np.median(lv) if lv else float('nan'):6.1f} dBFS  "
              + " ".join(f"{x[1]}{'+' if x[0] else '-'}" for x in r))
    print("temp", status()[1], "elapsed %.0f s" % (time.time() - t0))

    sdr.tune(2305e6 - 300e3)
    c5.cmd("freq 2305000000")
    c5.cmd(f"on {a.att} 20")

    def freq():
        x = sdr.capture(1 << 16)
        w = np.hanning(len(x))
        s = np.abs(np.fft.fft(x * w, 1 << 19))
        fr = np.fft.fftfreq(1 << 19, 1 / sdr.rate)
        s[np.abs(fr - 345e3) > 40e3] = 0
        return time.time(), fr[np.argmax(s)]

    r0, out = freq(), []
    for n in (1, 2, 3, 4, 5, 6, 7):
        c5.cmd(f"step {n}"); m = freq()
        c5.cmd("step 0"); r1 = freq()
        out.append(f"{n}:{m[1] - np.interp(m[0], [r0[0], r1[0]], [r0[1], r1[1]]):.0f}/{n * 61.035:.0f}")
        r0 = r1
    check()
    print("steps, measured/expected Hz:", " ".join(out))

    lv = []
    for att in (120, 100, 80, 60, 40, 20, 0):
        c5.cmd(f"on {att} 5")
        f, s = sdr.spectrum(sdr.capture(1 << 15))
        lv.append(f"-{att / 4:.0f}dB:{s[np.abs(f - 345e3) < 40e3].max():.1f}")
    check()
    print("level vs attenuation:", " ".join(lv), "ADC peak %.2f" % sdr.peak)
finally:
    print("end", status(), c5.cmd("off"))
