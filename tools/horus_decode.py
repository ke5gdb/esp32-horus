"""Decode 48 kHz 16-bit IQ with horusdemodlib and print each packet."""
import sys, warnings
warnings.filterwarnings("ignore")
from horusdemodlib.demod import HorusLib, Mode
from horusdemodlib.decoder import decode_packet

# 270 Hz is the usual Horus spacing. Giving it helps with weak signals.
good = 0


def frame(fr):
    global good
    if not fr.crc_pass:  # normal: every packet length is tried in turn
        return
    good += 1
    d = decode_packet(fr.data)
    keys = ("callsign", "sequence_number", "time", "latitude", "longitude", "altitude", "speed", "ascent_rate", "satellites", "temperature", "battery_voltage")
    print(f"CRC OK, {len(fr.data)} bytes, SNR {fr.snr:.0f} dB:", {k: v for k, v in d.items() if k in keys or k.startswith("cal_")} or d)


with HorusLib(mode=Mode.BINARY, stereo_iq=True, sample_rate=48000, rate=100,
              tone_spacing=270, callback=frame) as h:
    h.set_estimator_limits(100, 6000)
    h.add_samples(open(sys.argv[1], "rb").read())
print(f"{good} packets decoded with good CRC")
