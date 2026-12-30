# esp32-horus

A Horus Binary v3 balloon tracker on an ESP32-C5, using its Wi-Fi radio as a 4FSK
transmitter on two bands: 2305.100 MHz and 5762.000 MHz (USB dial frequencies, lowest
tone 1 kHz above).

- One packet every 15 s, alternating bands, with a short pip on each band every second in between.
- u-blox 7 GPS in high altitude mode (airborne, up to 50 km), checked every 10 s.
- Frequency corrected from the GPS time pulse, before and during packets.
- Battery voltage and chip temperature in the telemetry.

**It transmits as soon as it has power.** Keep an antenna or attenuators connected, and
check that you may transmit on these frequencies. The default callsign is 4FSKTEST; set
your own with `slot` on the serial console.

| Folder | Contents |
|---|---|
| `firmware/` | the tracker |
| `receiver/` | experimental receiver on a second ESP32-C5 |
| `tools/` | Python scripts for measuring and decoding, mostly with a PlutoSDR |
| `NOTES.md` | wiring, measurements, known problems |

## How the clock correction works

The ESP32-C5's radio gets its frequency from a 48 MHz crystal. An error of just 1 ppm puts
the signal 2.3 kHz off at 2305 MHz and 5.8 kHz off at 5762 MHz, and the crystal drifts as
the chip heats up during a packet. The GPS time pulse is used to measure and remove that error.

1. **Measure.** The GPS sends 1000 pulses a second, only while it is locked. The C5
   timestamps them with a 160 MHz counter that runs from the same crystal as the radio.
   If the crystal is fast, the counter gains ticks against GPS time. The slope of that
   gain over the last 16 s is the crystal error.
2. **Correct before a packet.** The radio is tuned the opposite way by the same proportion.
   A final 0.5 s measurement just before sending catches the most recent drift.
3. **Correct during a packet.** An expected heating curve, learned from recent packets,
   is applied from the start. Every 10 ms the pulses show what the curve missed, and that is
   steered out in steps of at most 1 Hz per 0.5 ms, so the decoder sees no jumps.
   Sudden pulse shifts of over 8 ns come from the GPS module, not the crystal, and are ignored.

**Without GPS lock** the last measured error is held (it is also saved in flash), and the
learned curve is used for up to 10 minutes, then a weaker built-in one. Expect more drift.

Each packet reports the correction:

| Field | Meaning |
|---|---|
| `cal_0_0` | crystal error being corrected, in ppb; positive means the crystal is fast |
| `cal_0_1` | seconds since the last pulse, -1 if there has been none |
| `cal_0_2` | 0 = no correction, 1 = holding an old value, 2 = live |

Hz = ppb x frequency in GHz: 436 ppb is 1005 Hz at 2305 MHz and 2512 Hz at 5762 MHz.
The code is in `firmware/main/pps.c` (measuring), `drift.c` (curve and tracking) and `main.c`.

## Build

ESP-IDF 5.5, from PowerShell (it exits silently from Git Bash):

    idf.py -C firmware -B C:/esp/build/esp32-horus -p COM16 flash

Tools: `pip install -r tools/requirements.txt`. Decoding also needs a Python with
horusdemodlib; see `--decoder-python` in `tools/horus_rx.py`.

## Licences

`firmware/` contains the Horus v3 encoder from RS41ng and is under GPL-2.0
(`firmware/LICENSE.md`). `receiver/` builds on ESP-SDR and is under GPL-3.0-or-later
(`receiver/LICENSE`). They are separate programs.
