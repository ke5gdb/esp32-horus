"""Sweep the ESP32-C5 carrier and measure it with a PlutoSDR.

Prints the calibration value, carrier level with the transmitter on and off, and the
frequency error. Levels are relative (dBFS), not calibrated power.
"""
import argparse, os, re, time
import numpy as np
import serial

LIBIIO_DIR = os.environ.get("LIBIIO_DIR", r"C:\Program Files\Universal Radio Hacker\_internal")
if os.name == "nt" and os.path.isdir(LIBIIO_DIR):
    os.environ["PATH"] = LIBIIO_DIR + os.pathsep + os.environ["PATH"]
    os.add_dll_directory(LIBIIO_DIR)
import iio


class C5:
    def __init__(self, port="COM16"):
        self.s = serial.Serial()
        self.s.port, self.s.baudrate, self.s.timeout = port, 115200, 0.1
        self.s.dtr = self.s.rts = False
        self.s.open()
        time.sleep(0.3)
        self.s.reset_input_buffer()

    def cmd(self, text, timeout=4):
        self.s.reset_input_buffer()
        self.s.write((text + "\r\n").encode())
        buf, end = "", time.time() + timeout
        while time.time() < end:
            buf += self.s.read(256).decode(errors="replace")
            m = re.search(r"^.*?((?:OK|ERR) [^\r\n]*)[\r\n]", buf, re.S)
            if m:
                return m.group(1)
        raise TimeoutError(f"no reply to {text!r}; got {buf!r}")


class Pluto:
    def __init__(self, uri="ip:192.168.2.1", rate=2_500_000, gain=30, n=1 << 17):
        self.rate, self.n = rate, n
        self.ctx = iio.Context(uri)
        self.phy, self.rx = self.ctx.find_device("ad9361-phy"), self.ctx.find_device("cf-ad9361-lpc")
        ch = self.phy.find_channel("voltage0", False)
        self.ch, self.lo = ch, self.phy.find_channel("altvoltage0", True)
        ch.attrs["sampling_frequency"].value = str(rate)
        ch.attrs["rf_bandwidth"].value = str(int(rate * 0.8))
        ch.attrs["gain_control_mode"].value = "manual"
        ch.attrs["hardwaregain"].value = str(gain)
        for c in ("voltage0", "voltage1"):
            self.rx.find_channel(c).enabled = True

    def tune(self, hz):
        self.lo.attrs["frequency"].value = str(int(hz))
        self.f0 = float(self.lo.attrs["frequency"].value)

    def capture(self, n=None):
        buf = iio.Buffer(self.rx, n or self.n)
        for _ in range(3):
            buf.refill()
        raw = np.frombuffer(buf.read(), dtype=np.int16).astype(np.float32) / 2048
        del buf
        self.peak = np.abs(raw).max()
        return raw[0::2] + 1j * raw[1::2]

    def spectrum(self, x):
        w = np.blackman(len(x))
        s = 20 * np.log10(np.abs(np.fft.fftshift(np.fft.fft(x * w))) / w.sum() + 1e-12)
        f = np.fft.fftshift(np.fft.fftfreq(len(x), 1 / self.rate))
        return f, s


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--freqs", type=float, nargs="+", default=[2412, 2399, 2380, 2360, 2340, 2320, 2305], help="MHz")
    p.add_argument("--att", type=int, default=80)
    p.add_argument("--gain", type=float, default=30)
    a = p.parse_args()
    c5, sdr = C5(), Pluto(gain=a.gain)
    print("  MHz    cal  on dBFS  off dBFS  error kHz  ADC peak")
    try:
        for mhz in a.freqs:
            hz = int(round(mhz * 1e6))
            sdr.tune(hz - 300e3)
            c5.cmd("off")
            r = c5.cmd(f"freq {hz}")
            cal = re.search(r"cal=(\S+)", r).group(1)
            f, s_off = sdr.spectrum(sdr.capture())
            c5.cmd(f"on {a.att}")
            _, s_on = sdr.spectrum(sdr.capture())
            near = np.abs(f - 300e3) < 200e3
            i = np.flatnonzero(near)[np.argmax(s_on[near])]
            print(f"{mhz:7.1f}  {cal}  {s_on[i]:6.1f}  {s_off[near].max():7.1f}  "
                  f"{(sdr.f0 + f[i] - hz) / 1e3:9.2f}  {sdr.peak:.3f}")
    finally:
        print(c5.cmd("off"))


if __name__ == "__main__":
    main()
