"""Record the receiver's I/Q stream and check it for losses."""
import argparse, struct, time, zlib
import numpy as np
from rx_timing import Receiver

RATE, SAMPLES = 50_000, 128
SIZE = 16 + SAMPLES * 4 + 4


class Stream:
    """Yields (first sample number, I/Q as complex -1..1, listening, peak)."""

    def __init__(self, rx):
        self.s, self.bad, self.lost, self.next = rx.s, 0, 0, None
        self.buffer = bytearray()
        rx.s.timeout = 0.1
        rx.s.write(b"stop\n")
        time.sleep(0.2)
        rx.s.reset_input_buffer()
        rx.s.write(b"stream\n")

    def read(self):
        self.buffer += self.s.read(max(self.s.in_waiting, 1))
        out = []
        while True:
            i = self.buffer.find(b"HRX1")
            if i < 0:
                del self.buffer[:-3]
                return out
            if len(self.buffer) < i + SIZE:
                return out
            f = bytes(self.buffer[i:i + SIZE])
            if zlib.crc32(f[:-4]) != struct.unpack("<I", f[-4:])[0]:
                self.bad += 1
                del self.buffer[:i + 4]
                continue
            del self.buffer[:i + SIZE]
            sequence, first, listening, peak = struct.unpack("<IIHH", f[4:16])
            if self.next is not None and sequence != self.next:
                self.lost += sequence - self.next
            self.next = sequence + 1
            v = np.frombuffer(f, "<i2", SAMPLES * 2, 16).astype(np.float32) / 32768
            out.append((first, v[0::2] + 1j * v[1::2], listening / 1000, peak))

    def close(self):
        self.s.write(b"stop\n")


def record(rx, seconds):
    st, parts, t0 = Stream(rx), [], time.time()
    while time.time() - t0 < seconds:
        parts += st.read()
    took = time.time() - t0
    st.close()
    x = np.zeros(parts[-1][0] - parts[0][0] + SAMPLES, np.complex64)
    for first, v, _, _ in parts:
        x[first - parts[0][0]:][:SAMPLES] = v
    print(f"{len(x) / RATE:.2f} s of signal in {took:.2f} s, {st.lost} frames lost, {st.bad} damaged, "
          f"listening {np.mean([p[2] for p in parts]) * 100:.1f} % (worst frame {min(p[2] for p in parts) * 100:.0f}), "
          f"largest sample {max(p[3] for p in parts)} of 511")
    return x


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("out")
    a.add_argument("--mhz", type=int, default=2305)
    a.add_argument("--gain", type=int, default=30)
    a.add_argument("--shift", type=int, default=0)
    a.add_argument("--seconds", type=float, default=35)
    a = a.parse_args()
    rx = Receiver()
    print(rx.cmd(f"tune {a.mhz - 1} {a.gain}"))
    print(rx.cmd(f"shift {a.shift}"))
    np.save(a.out, record(rx, a.seconds))
