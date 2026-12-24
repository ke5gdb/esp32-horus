"""Live Horus receiver: ESP32-C5 (firmware in receiver/) to decoded packets.

    python tools/horus_station.py --mhz 2305
    python tools/horus_station.py --mhz 2305 5762     one receiver, taking turns

Frequencies are USB dial frequencies in whole MHz. With several, it moves on after each
packet, or after --dwell seconds without one. The receiver's own frequency error is
learnt from each packet, so the transmitter must be GPS corrected (--no-track if not).
"""
import argparse, json, os, queue, subprocess, threading, time, wave
import numpy as np
from scipy.signal import firwin, upfirdn
from drift_follower import DriftFollower
from rx_stream import Stream, RATE, SAMPLES
from rx_timing import Receiver

HERE = os.path.dirname(os.path.abspath(__file__))
TONES = 1405   # middle of the four tones, above the dial frequency
AUDIO = 1405   # where the decoder gets them, as in USB audio on the exact frequency
UP, DOWN = 24, 25  # 50 to 48 kHz

p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
p.add_argument("--port", default="COM19")
p.add_argument("--mhz", type=int, nargs="+", default=[2305])
p.add_argument("--gain", type=int, nargs="+", default=[72], help="0 to 82, one for all or one for each frequency; lower it if the peak reaches 511")
p.add_argument("--ppm", type=float, default=2.2, help="receiver frequency error to start with")
p.add_argument("--no-track", action="store_true", help="keep --ppm fixed")
p.add_argument("--dwell", type=float, default=35)
p.add_argument("--seconds", type=float, help="stop after this long")
p.add_argument("--wav", help="also save upper sideband audio, for other decoders")
p.add_argument("--iq", help="also save the unprocessed 50 kS/s I/Q (.npy), for tests")
p.add_argument("--decoder-python", default=os.path.join(HERE, "..", "..", "horus-gui-ke5gdb", "venv", "Scripts", "python.exe"))
a = p.parse_args()
if len(a.gain) != len(a.mhz):
    a.gain = a.gain[:1] * len(a.mhz)


class Resampler:
    """Continuous 50 to 48 kHz conversion of whole frames."""

    def __init__(self):
        self.h = firwin(24 * UP + 1, 0.92 / DOWN) * UP
        self.keep = np.zeros(DOWN * 2, np.complex64)
        self.rest = np.zeros(0, np.complex64)

    def __call__(self, x):
        x = np.concatenate([self.rest, x])
        n = len(x) // DOWN * DOWN
        self.rest, x = x[n:], x[:n]
        y = upfirdn(self.h, np.concatenate([self.keep, x]), UP, DOWN)
        self.keep = np.concatenate([self.keep, x])[-DOWN * 2:]
        return y[2 * UP:2 * UP + n // DOWN * UP]


rx = Receiver(a.port)
rx.cmd(f"tune {a.mhz[0] - 1} {a.gain[0]}")
decoder = subprocess.Popen([a.decoder_python, os.path.join(HERE, "horus_live.py")], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
packets = queue.Queue()
threading.Thread(target=lambda: [packets.put(json.loads(line)) for line in decoder.stdout], daemon=True).start()
audio = None
if a.wav:
    audio = wave.open(a.wav, "wb")
    audio.setnchannels(1), audio.setsampwidth(2), audio.setframerate(48000)

ppm, band, count = a.ppm, 0, 0
resample, follow = Resampler(), DriftFollower(target=AUDIO)
raw = []
track = []  # recent positions of the tones, every 50 ms


def tune(index):
    global band, since
    band, since = index % len(a.mhz), time.time()
    rx.s.write(f"tune {a.mhz[band] - 1} {a.gain[band]}\nshift {round(ppm * a.mhz[band]) + TONES}\n".encode())
    print(f"{time.strftime('%H:%M:%S')}  listening on {a.mhz[band]} MHz, receiver error {ppm:+.2f} ppm", flush=True)


packets.get()  # the decoder is ready; loading takes a while
stream = Stream(rx)
tune(0)
started = reported = time.time()
following, peak, listening, power = None, 0, [], []
try:
    while a.seconds is None or time.time() - started < a.seconds:
        for first, x, heard, top in stream.read():
            if following is not None and first != following:  # keep time over lost frames
                missing = (first - following) % 2**32
                x = np.concatenate([np.zeros(min(missing, RATE), np.complex64), x])
            following = (first + SAMPLES) % 2**32
            peak, _ = max(peak, top), listening.append(heard)
            power.append(np.mean(np.abs(x) ** 2))
            if a.iq:
                raw.append(x)
            x, where = follow(x)
            track = (track + where)[-80:]  # about one packet
            y = resample(x)
            v = np.empty(2 * len(y), np.float32)
            v[0::2], v[1::2] = y.real, y.imag
            v = np.clip(v * 32767, -32767, 32767).astype(np.int16)
            decoder.stdin.write(v.tobytes())
            if audio:
                audio.writeframes(v[0::2].tobytes())
        decoder.stdin.flush()
        while not packets.empty():
            r = packets.get()
            count += 1
            d, off, drift = r["packet"], np.mean(track), np.ptp(track)
            if not a.no_track:
                ppm += off / a.mhz[band]
            print(f"{time.strftime('%H:%M:%S')}  {d.get('callsign')} #{d.get('sequence_number')}  {d.get('latitude')}, {d.get('longitude')}  "
                  f"{d.get('altitude')} m  sats {d.get('satellites')}  {d.get('battery_voltage')} V  {d.get('temperature')} C  "
                  f"{off:+.0f} Hz, drift {drift:.0f}  peak {peak}", flush=True)
            tune(band + 1)
        if len(a.mhz) > 1 and time.time() - since > a.dwell:
            tune(band + 1)
        if time.time() - reported > 15:
            print(f"{time.strftime('%H:%M:%S')}  level {10 * np.log10(np.median(power)):.0f} dBFS, peak {peak} of 511, listening "
                  f"{100 * np.mean(listening):.0f} %, {stream.lost} frames lost", flush=True)
            reported, peak, listening, power = time.time(), 0, [], []
except KeyboardInterrupt:
    pass
finally:
    stream.close()
    decoder.stdin.close()
    decoder.wait(5)
    if audio:
        audio.close()
    if a.iq:
        np.save(a.iq, np.concatenate(raw))
    print(f"{count} packets, {stream.lost} frames lost, {stream.bad} damaged")
