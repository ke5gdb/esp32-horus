"""Decode 48 kHz 16-bit IQ from standard input as it arrives; one JSON line per packet.

Run by horus_station.py, in a Python that has horusdemodlib. Nothing is uploaded.
"""
import json, sys, warnings
warnings.filterwarnings("ignore")
from horusdemodlib.demod import HorusLib, Mode
from horusdemodlib.decoder import decode_packet


def frame(fr):
    if fr.crc_pass:
        tones = [float(fr.extended_stats.f_est[i]) for i in range(4)]
        print(json.dumps({"tones": tones, "snr": fr.snr, "packet": decode_packet(fr.data)}, default=str), flush=True)


iq = "audio" not in sys.argv
with HorusLib(mode=Mode.BINARY, stereo_iq=iq, sample_rate=48000, rate=100, tone_spacing=270, callback=frame) as h:
    h.set_estimator_limits(100, 6000)
    print("{}", flush=True)  # ready
    while data := sys.stdin.buffer.read(9600):
        h.add_samples(data)
