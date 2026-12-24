"""Can separate receiver captures be joined? Uses a steady tone from the tracker.

Prints how long each capture cycle takes and how far the phase of each capture is from
a smooth line through all of them.
"""
import argparse, re, time
import numpy as np
import serial
from sweep import C5

CPU, RATE = 240e6, 4e6


class Receiver:
    def __init__(self, port="COM19"):
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, 115200, 3
        self.s.dtr = self.s.rts = False
        self.s.open()
        time.sleep(0.3)
        self.s.write(b"\n")
        time.sleep(0.1)
        self.s.reset_input_buffer()

    def cmd(self, text):
        self.s.write((text + "\n").encode())
        reply = self.s.readline().decode(errors="replace").strip()
        if not reply.startswith("OK"):
            raise RuntimeError(f"{text!r}: {reply!r}")
        return reply

    def data(self, text):
        size = int(self.cmd(text).split()[2])
        data = self.s.read(size)
        if len(data) != size:
            raise RuntimeError(f"{text!r}: {len(data)} of {size} bytes")
        return data

    def raw(self, n):
        w = np.frombuffer(self.data(f"raw {n}"), np.uint32).astype(np.int64)
        s = lambda v: np.where(v > 511, v - 1024, v)
        return s(w & 1023) - 1j * s(w >> 10 & 1023)


def analyse(data, samples):
    r = np.frombuffer(data, np.dtype([("t", "<u4", 3), ("z", "<i4", (4, 2))]))
    t = np.unwrap(r["t"].astype(np.float64), period=2**32, axis=0)
    t = (t - t[0, 0]) / CPU
    z = r["z"][..., 0] + 1j * r["z"][..., 1]
    start, period = t[:, 0], np.diff(t[:, 0])
    print(f"  samples {samples}: capture {np.median(t[:, 1] - t[:, 0]) * 1e6:.1f} us (spread {np.ptp(t[:, 1] - t[:, 0]) * 1e6:.2f}), "
          f"cycle {np.median(period) * 1e6:.1f} us (max {period.max() * 1e6:.1f}), listening {samples / RATE / np.median(period) * 100:.0f} %")
    step = np.angle(np.sum(z[:, 1:] * np.conj(z[:, :-1])))
    f = step / (2 * np.pi * samples / 4 / RATE)  # coarse, from inside the captures
    # The 1 MHz shift restarts with every capture; undo that using the trigger time.
    y = z.sum(1) * np.exp(-2j * np.pi * (RATE / 4 * start % 1))
    grid = np.arange(-1500, 1500, 0.5)
    near = [abs(np.sum(y / abs(y) * np.exp(-2j * np.pi * (f + g) * start))) for g in grid]
    f += grid[int(np.argmax(near))]
    p = np.angle(y * np.exp(-2j * np.pi * f * start))
    p = np.unwrap(p)
    p -= np.polyval(np.polyfit(start, p, 4), start)
    print(f"  tone {f:+.0f} Hz, level {20 * np.log10(np.abs(z).mean() / (samples / 4) / 512):.1f} dBFS, coherence {max(near) / len(y):.3f}, "
          f"phase error {np.degrees(p.std()):.1f} deg rms, {np.degrees(np.abs(p).max()):.0f} max")
    return p


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("--mhz", type=int, default=2305)
    a.add_argument("--att", type=int, default=80)
    a.add_argument("--gain", type=int, default=30)
    a = a.parse_args()
    rx, tx = Receiver(), C5()
    try:
        print(rx.cmd(f"tune {a.mhz - 1} {a.gain}"))
        print(tx.cmd("off"), "|", tx.cmd(f"freq {a.mhz}000000"), "|", tx.cmd(f"on {a.att} 40"), "|", tx.cmd("tone 1000"))
        time.sleep(1)
        x = rx.raw(16380)
        s = 20 * np.log10(np.abs(np.fft.fft(x * np.hanning(len(x)))) / len(x) * 2 / 512 + 1e-9)
        f = np.fft.fftfreq(len(x), 1 / RATE)
        k = np.argmax(np.where(np.abs(f) > 5e3, s, -200))
        print(f"raw: peak {s[k]:.1f} dBFS at {f[k] / 1e3:+.1f} kHz, median {np.median(s):.1f}, largest sample {max(np.abs(x.real).max(), np.abs(x.imag).max()):.0f} of 511")
        for n in (1008, 2000, 3008):
            for _ in range(2):
                p = analyse(rx.data(f"timing {n} 800"), n)
        print("  last run, phase in deg:", np.degrees(p[:24]).round().astype(int))
    finally:
        print(tx.cmd("off"), "|", tx.cmd("horus 2000000000 30"))
