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

## Build

ESP-IDF 5.5, from PowerShell (it exits silently from Git Bash):

    idf.py -C firmware -B C:/esp/build/esp32-horus -p COM16 flash

Tools: `pip install -r tools/requirements.txt`. Decoding also needs a Python with
horusdemodlib; see `--decoder-python` in `tools/horus_rx.py`.

## Licences

`firmware/` contains the Horus v3 encoder from RS41ng and is under GPL-2.0
(`firmware/LICENSE.md`). `receiver/` builds on ESP-SDR and is under GPL-3.0-or-later
(`receiver/LICENSE`). They are separate programs.
