# ESP32-C5 RF notes

Measured 2026-12-22 on one ESP32-C5HF4 rev 1.0, ESP-IDF v5.5.7, PlutoSDR over
antennas. Levels are relative; absolute output power has not been measured.

- 2304, 2305, 2306, 2308 and 2310 MHz locked 9/9 each. 2300 MHz locked 2/9 and
  2303 MHz 0/9. The PLL calibration register looks normal on failures, so
  software cannot detect them.
- 4FSK at 100 baud works by rewriting the PLL fraction without recalibrating:
  167 symbols, 0 errors, 244 Hz tone spacing (4 steps). Odd steps do nothing, so
  the real resolution is 122 Hz.
- The C5 and Pluto disagree by 18 to 23 ppm (41 to 52 kHz), rising as the board
  heats. Drift reached about 116 Hz/s. Which oscillator is off is unknown.
- 2305 MHz arrived 15 to 21 dB weaker than 2395 MHz. This includes both antennas
  and the room, so it is not a measure of the board alone.
- The TX chain heats the chip even at low output, and its bias survives a USB
  reset. Firmware clears it at boot, stops at 70 C, and times out the carrier.

## Build and test

ESP-IDF must be run from PowerShell; it exits silently from Git Bash.

    . C:\Espressif\tools\Microsoft.v5.5.7.PowerShell_profile.ps1
    idf.py -C firmware -B C:/esp/build/esp32-horus -p COM16 flash
    .venv\Scripts\python.exe tools\lock_test.py
    .venv\Scripts\python.exe tools\tone_quality.py

## Cabled measurement, 2026-12-22

IPEX port, about 10 ft LMR-240 and 60 dB of attenuation into the Pluto (about
61 dB total). The IPEX path is reported as selected; not yet verified.

- Estimated power at the IPEX port at full drive: -17 dBm at 2305 MHz and
  -11 dBm at 2395 MHz, within several dB (scale from `tools/noise_cal.py`). That
  is about 30 dB below what the C5 should produce. Do not use these figures as
  board output power.
- At 2462 MHz, 1 Mb/s Wi-Fi packets (nominally near +20 dBm) were just as weak:
  about -17 dBm, versus -15 dBm for our tone at full drive. So the shortfall is
  not specific to our tone. The cause is not yet found: IPEX seating, antenna
  selection, attenuators, cable, or the assumed Pluto scale.
- 2305 MHz was 7 dB below 2395 and 11 dB below 2440 MHz. Repeat this once the
  shortfall is explained.
- Output stops rising for attenuation settings below 5 dB (20 steps).

## Horus Binary v3, 2026-12-22

`horus [packets] [interval s] [attenuation]` on the serial console sends dummy
telemetry as 4FSKTEST, on 2305 MHz unless `freq` was used. It did not then start by
itself at boot. `off` stops it. `tools/horus_rx.py` sends, records and decodes.

- horusdemodlib 0.6.1 decoded 4 of 4 packets over the bench cable, given a tone
  spacing of 244 Hz. Bits recovered from three earlier packets matched the encoder
  exactly.
- With no tone spacing set, horusdemodlib decoded none. Removing the drift in
  software let that mode decode 2 of 3, so drift is a main cause.
- Packets are 48 bytes, 98 on air, 3.9 s at 100 baud. One every 8 s held 53 C.
- Packets carry the v3 "nohub" flag. horusdemodlib 0.6.1 predates that field, so
  do not rely on it to prevent uploads.

## 270 Hz tones by fast switching, 2026-12-22

This replaces the 244 Hz results above, including the conclusion about drift.

- The synthesizer is switched between neighbouring 122 Hz steps at 4 kHz (first-order
  sigma-delta, `radio_c5_tick`). Tick at most 11 us late, 10 us busy.
- `phy_write_rfpll_sdm` holds the synthesizer during the write and kicks the phase by
  up to about 0.6 cycle. At 4 kHz this destroyed the signal. Writing only the changed
  low bytes (PLL registers 4 and 5) takes effect at once with no visible kick.
- Tones between steps: within 4 Hz of target, strongest spur -31 dBc or better.
- 4FSK: 167 symbols, 0 errors, 270.2 Hz spacing, 2.1 Hz rms residual.
- Horus: 3/3 packets decoded at 270 Hz. The decoder with no spacing set also works now.
- Drift in a packet was 61, 116 and 102 Hz: down for 2 s, then partly back.
- Noise added to those three recorded packets (18 trials per point, `tools/margin.py`),
  spacing 270, SNR in 2.5 kHz, as sent / drift removed: -8 dB 0/0, -6 dB 4/9,
  -5 dB 15/15, -4 dB 17/17, -2 dB 18/17. No spacing set: -5 dB 8/12, -4 dB 13/12, -2 dB 16/15,
  0 dB 18/17. Drift costs roughly half a dB at most, so it is not corrected.
- All of this is at room temperature with the board already warm.

## GPS wiring, 2026-12-22

| C5 pin | u-blox pin |
|---|---|
| IO10, input | TIMEPULSE / PPS |
| IO9, UART receive | TXD |
| IO8, UART transmit | RXD |

GPS test (`gps` on the console), 2026-12-22: 9600 baud, u-blox 7 firmware 1.00 (59842),
PROTVER 14.00, NAV-PVT supported. Airborne <1g (model 6) is acknowledged and reads
back; it is set in RAM only, so firmware must set it at every start.

## RF level after repairing a tombstoned part, 2026-12-22

The user found and fixed a tombstoned RF part (possibly a balun). This replaces the
low levels above. Same cable and 60 dB of attenuation assumed.

- Gain at the same drive: +30 dB at 2305, +24 at 2395, +22 at 2440 MHz.
- With the old scale, full drive is now about +15 dBm at 2305 MHz, within several
  dB; not calibrated. Without attenuators this exceeds the Pluto's input limit.
- 2305 is 4 dB below 2440 MHz (was 11).
- The last 5 dB of drive adds about 1 dB. Attenuation 20 (5 dB) is a sensible maximum.
- Second harmonic at 5 dB attenuation, uncalibrated: -66 dBc at 4610, -52 dBc at 4790 MHz.

### Drive level, heat and drift after the repair, 2305 MHz

- Same drive as before (attenuation 80): +5 to +7 C after 6 s, was +9 C. Not hotter.
- Heating rises with output (`tools/drive_map.py`, 2.5 s bursts): attenuation 80 +3 C,
  60 +5, 44 +6, 28 +8, 20 +9, 0 +10. Levels relative to full: 80 -18.6 dB, 60 -11.6,
  44 -7.1, 28 -2.1, 20 -0.6. Attenuation 160 heats like full drive (reason unknown): avoid.
- Horus, three packets per setting, 270 Hz: attenuation 80, 44, 28 and 20 all decoded
  3/3 (20 with 15 s spacing, gain and clipping checked, drift 230-300 Hz).
- An earlier run at 20 gave 1/3 with 600-1400 Hz of drift. It is suspect: SDR++ had
  opened the Pluto during this session (67 dB gain, 4 MS/s). Not reproduced. Close
  SDR++ before measuring; `horus_rx.py` now warns if the settings change.
- Drift per packet: about 130-220 Hz at 44, 160-260 at 28. So the "roughly half a dB"
  cost of drift above holds only for the low-power packets it was measured on.
- At 28 with 8 s spacing the chip reached 70 C, right at the cutoff. At 20 it reached 69 C
  even with 15 s spacing. Use longer gaps.

## Tracker behaviour, 2026-12-22

- Transmits from power-up (now on two bands, see below). **Keep a load, antenna or attenuators connected whenever it has power.**
  `off` stops it until `horus 100000 15` or a restart.
- Packets carry real GPS data. Without a usable 3D fix the position is sent as 0, 0.
  Battery voltage is measured just before each packet.
- The GPS is switched to UBX NAV-PVT with NMEA off. Airborne mode is sent first, read back
  every 10 s and set again if lost. `gps` shows `airborne=1` only if it was read back in the last
  25 s. Tested 2026-12-24 by setting the default model on purpose: back to airborne in 6 s,
  without losing the fix. High altitude itself cannot be tested on the bench.
- Indoors: 5 satellites at 15-30 dB-Hz, PPS working, 3D fix reported but not marked
  good by the module (its accuracy limits), so not used. A good fix is still untested.
- Satellite signal strength did not visibly change with the transmitter running
  (`tools/gps_watch.py`, 30 s each way, bench cable, not an antenna).
- Chip at 57 C between packets and up to 66 C after them, open on the bench.
- Temperature limits, replacing the 70 C cutoff above: transmission starts only at 70 C
  or below and is cut short only above 80 C.

## GPS frequency correction, 2026-12-22

- PPS on IO10 is timed by MCPWM capture at 160 MHz (6.25 ns). The crystal error is the
  slope over the last 16 s of pulses (`firmware/main/pps.c`).
- The correction was worked out once before each packet and never changed during one
  (since 2026-12-23 it also follows during packets, see "Live correction" below).
  It is held when PPS drops out, and saved to flash when it moves by over 0.5 ppm.
- The C5 crystal is about +1.7 to +2.0 ppm (4 kHz at 2305). The signal looked 48 kHz
  high on the Pluto, so the Pluto itself was about 19 ppm off. Confirmed and corrected, see below.
- Each packet reports it as "cal", which horusdemodlib shows as:
  `cal_0_0` crystal error being corrected, ppb (positive = crystal fast, radio moved down);
  `cal_0_1` seconds since the last PPS pulse (-1 none);
  `cal_0_2` 0 = no correction, 1 = holding an old value, 2 = live.
- Reported temperature is the chip, read just before transmitting. It is not air
  temperature. ESP-IDF changes the sensor range by itself, so cold is handled.
- `tools/frame_check.py` decodes the last packet over serial, without a radio.

## PlutoSDR calibration, 2026-12-22

- With the C5 GPS-corrected, its lowest tone read 2305.0443 MHz: the Pluto is 19.2 ppm
  off. `xo_correction` was blank in its config.txt (built-in 40000030). Set to 39999261, then refined to 39999274 (see below).
  Original file: `backup/pluto_config_original.txt`. To undo, blank the line and eject.
- Frequencies measured with the Pluto before this read about 44 kHz high at 2305 MHz.
- Refined against the GPS-corrected C5 with `tools/freq_check.py`. Packets then started
  within 30 Hz of target and sagged to 110-175 Hz low as the chip heated. Steady tones
  read up to about 375 Hz high while the chip cooled. Not yet checked after a Pluto restart.

## Dial frequency convention

Flight frequencies are the USB dial frequency: the lowest Horus tone is sent 1 kHz above
`freq`, so 2305.000 MHz on the dial gives tones at 1000, 1270, 1540 and 1810 Hz. The test
commands `on`, `tone`, `step` and `fsk` do not add this offset.

## Two bands, 2026-12-23

- Two slots, sent in turn, each with its own frequency, callsign, drive and sequence
  count: `slot <n> <Hz> <callsign> <attenuation>`, kept in flash. Built-in default is
  4FSKTEST on both; this board is set to KE5GDB-24 (2305.1 MHz, 28; 2305.0 until
  2026-12-24 because of local spectrum conflicts, so older measurements are at 2305.0) and KE5GDB-58
  (5762 MHz, 50; 5800 MHz until 2026-12-23, so the measurements below are at 5800).
- `phy_set_channel_rfpll_freq_new(MHz, 3, kHz)` switches band and calibrates. At 5 GHz
  frequency = (sdm + 2^24) * 36e6 / 2^18, so usable steps are 275 Hz.
- 68/68 changes from 2305 to 5800 MHz locked. 5650-5920 MHz also tested. One earlier
  drive measurement at 5800 gave flat levels as if off frequency; not reproduced.
- Attenuation at 5.8 GHz is linear up to 120. From about 140 it wraps to full power
  on both bands, so firmware limits it to 120.
- 5.8 GHz heats the chip about twice as fast. At 28 a packet adds 20 C or more, at 50
  about 17 C for 6 dB less output. Less amplifier bias lost as much output as heat.
- Between packets the receiver is off and the synthesizer is back at 2.4 GHz, and the CPU
  runs at 80 MHz. With only the first two changes idle fell from about 62 to 50 C.
- Both bands every 15 s overheats (80 C cutoff) once warm. Every 30 s peaks at 70-77 C.
- Drift at 5.8 GHz is about 1000 Hz per packet and nearly repeatable. It is cancelled as
  a smooth ramp that depends on the starting chip temperature (`drift_5g_hz` and
  `drift_5g_slope`; `drift 0` turns it off). What remains is under 75 Hz.
- Full 5.8 GHz packets decoded: 0/6 without cancelling, 4/4 with it. A first version
  without the temperature term left up to 325 Hz and was marginal.
- The curve was measured at attenuation 50, 30 s interval, starting at 52-59 C on an open
  bench. It is not valid in the cold: outside 50-62 C it uses the nearest limit. Redo it
  for flight conditions with `tools/horus_rx.py --mhz 5762` and `tools/drift_table.py`.
- At 5762 MHz the 5800 MHz drift curve still works: 5/5 full packets decoded, up to
  105 Hz left over. The Pluto saw about 3.5 dB less signal than at 5800 MHz (one
  comparison, cause not investigated), still about 54 dB above the background.
- **The fixed drift curve is not reliable.** After the board was handled and rewired for
  battery sensing, 1 of 8 cancelled 5762 MHz packets decoded live, at the usual starting
  temperature (47-51 C). Leftover drift went from -860 Hz to +1100 Hz, then levelled off
  at 220-330 Hz peak to peak after about 8 minutes. The crystal moved 2.5 kHz meanwhile.
  Likely the crystal's own temperature matters, not just the chip's. With the smooth
  drift removed afterwards, the first 4 packets decoded at all timings. 2305 MHz decoded 2/2 in the
  same period. The GPS had no satellites, so the trim was held.
- Cost of no correction, from 9 recorded 5.8 GHz packets (859-1250 Hz of drift): they
  decode at 1 of 126 start timings. With half of that drift left nearly all decode, but
  about 230-330 Hz the other way (overcorrection) fails. So the table is better applied
  at 65 %: ordinary packets still decode at every timing and several failures recover.
- **Flashed 2026-12-23:** learning
  the drift from GPS pulses. `gps.c` asks for 1 kHz pulses while locked (UBX CFG-TP5, no
  GPS restart), `pps.c` records them during a 5.8 GHz packet, `drift.c` fits the table
  plus a parabola, and the next packet uses it. Without usable pulses it falls back to the table at 65 %. One pulse per second
  is too coarse. Simulated on recorded packets with 30 ns pulse noise: all decode.
- On the air the module accepts 1 kHz and kept its fix through the flash. With a learned
  curve 4 of 7 complete 5762 MHz packets decoded live, 105-376 Hz peak to peak left over.
  Better than 1 of 8, not reliable. The drift differs from packet to packet, which
  learning from earlier packets cannot follow. The 5762 MHz level also varied 3-5 dB
  within packets (earlier about 1 dB); removing that in software did not help decoding.
- **Live correction during packets (2026-12-23, after a second heatsink), both bands.**
  Before a packet the crystal is measured for 0.5 s; during it `drift_track` compares the
  1 kHz pulses with the learned curve every 10 ms and steers out the rest, at most 1 Hz
  per 0.5 ms. `drift 2` is on (default), `drift 1` learned curve only, `drift 0` nothing.
  Console: `trace` prints what was measured and corrected in the last packet.
  - The module moves its pulses once a second, mostly by a few ns but sometimes over 20.
    Jumps over 8 ns are ignored, otherwise they look like 100s of Hz of drift.
  - Decoded live: 5762 MHz 8 of 9, 2305 MHz 4 of 5. Settled packets have 90-190 Hz left at
    5762 and 20-30 Hz at 2305 (371 Hz in one packet before).
  - The 5762 MHz miss was the first packet after a restart (410 Hz left): the learned curve
    is not kept over a restart, and the table no longer fits with the new heatsink.
  - The 2305 MHz miss had only 26 Hz left, but its top tone jumped by about 200 Hz during
    the first 130 ms. Not reproduced in 6 later packets and NOT explained. Ruled out: the
    order of the synthesizer byte writes at a 256-step boundary (tones stay within 3 Hz).
- When replaying packets, spread start timings over at least 100 ms. Older counts in these
  notes used 10 ms or less, so they look more all-or-nothing than reality.
- **Use the mask estimator in horus-gui** (tone spacing 270). Without it these recordings
  decode far worse, even a 2305 MHz packet: 0 of 8 start timings against 8 of 8. All counts above are with the mask on.
- Packets no longer carry the "nohub" flag. 4FSKTEST is not uploaded by decoders; the
  KE5GDB callsigns will be, if uploading is on.

## Pips between packets, 2026-12-23: flashed and tested

One 100 ms carrier per second on each slot's frequency, half a second apart, to follow on a
waterfall. On the lowest Horus tone (dial + 1 kHz), GPS corrected, at the slot's drive.
None from 1 s before a packet until 0.3 s after it, so both bands pause about 6 s in every 15.
Skipped above 60 C. `pip <ms>` sets the length (20-200, 0 = off) and is kept in flash;
`pip` alone also shows pips sent, pips skipped for heat and the longest retune time.
In a simulation of the schedule: 18 pips per band every 30 s, about 46 % more air time.
Measured on the cable, one minute per band:
- Longest retune 0.9 ms over 1540 pips. No sweep or stray signal within about 10 kHz.
- A pip drifts about 25 Hz at 2305 and 115-145 Hz at 5762 MHz while it lasts.
- With GPS lock, 2 of 2 packets decoded on each band (small sample).
- Chip warmer: 5762 MHz packets 56 -> 72-73 C (was 51-54 -> 69-71). About 9 % of pips skipped.
- Successive pips wander by about 600 Hz at 2305 and 1.5 kHz at 5762 MHz: their correction is the
  16 s average of the crystal error, which lags the heating. Packets measure just before
  sending, pips do not.
- Received level jumped by 10 dB or more between pips on both bands, 2305 too, which was steady
  before. Cause not found; suspect the RF connection.
- Two satellites received equally with TX off and TX plus pips on: no GPS desense seen.

## Battery sensing

300k from battery + to IO1 (ADC1 channel 0), 100k from IO1 to GND. `battery.c` averages
32 calibrated readings before each packet and sends the result; the console also shows a
reading taken mid-packet. First check, not simultaneous with the meter: 4.94 V idle and
4.84-4.87 V on air, against 5.02 and 4.90 V (4 x 1.255 and 1.225 V at IO1).

## Second C5 as a receiver, 2026-12-23

Firmware in `receiver/` (board on COM19), based on the capture registers found by ESP-SDR
(GPL-3.0-or-later, so the GPL applies if this is published). COM19's original flash is
`backup/esp32c5_rx_original_flash.bin`.

    idf.py -C receiver -B C:/esp/build/horus-receiver -p COM19 flash
    .venv\Scripts\python.exe tools\horus_station.py --mhz 2305 5762 --gain 72 45

- The C5 cannot capture continuously. The firmware repeats 0.27 ms captures at 4 MS/s and
  joins them by CPU clock: phase error at a join is 1 to 2 degrees. It listens 84 % of the time.
- On the chip: shift by 1 MHz, sum 20, 32-tap filter, 50 kS/s 16-bit I/Q over USB. Gaps are
  bridged with a straight line; left empty they put copies of the signal 3.3 kHz to each
  side at -17 dB (about -40 dB now).
- **`horus_station.py` takes whole MHz only, so it cannot receive the tracker at 2305.1 MHz yet.**
- The tuner takes whole MHz, 1 MHz below the wanted frequency. `shift` does the rest.
- Manual gain needs an off-to-on pulse to take effect. Sensitivity levels off from gain 72.
  The narrowest analog filter gains 1 to 2 dB. On the bench 5762 MHz needs less (45).
- This board's crystal is about 2 ppm off the GPS-corrected tracker. `horus_station.py` learns
  it from each packet.
- 5762 MHz packets drifted 570 to 1120 Hz and did not decode as received. `drift_follower.py`
  tracks the drift and removes it; about 10 Hz is left. It also helps at 2305 MHz.
- Recorded packets with noise added, 10 trials each, SNR in 2.5 kHz, plain / following:
  2305 MHz -4 dB 3/6, -3 dB 2/10, 0 dB 6/9; 5762 MHz -4 dB 0/7, -3 dB 0/9, 0 dB 0/10.
- `--wav` saves upper sideband audio, which decodes by itself. The C5's USB port cannot act
  as a sound card; live audio would need a virtual cable on the PC.
- `IQS` sends the same stream format as ESP-SDR's ESP32-S3 firmware, for esp-sdr-bridge
  (https://github.com/z2labs/esp-sdr-bridge): 62.5 kS/s only, 8 or 16 bits, 1 kHz tuning,
  83 % listening. Other rates get `ERR args`, so choose 62.5 kS/s in the client; the bridge
  starts at 250 and stays silent until then. Gaps are bridged here too, not gap-free as on
  the S3, and signals far from the centre of the stream show false copies.
- Checked 2026-12-23 with the bridge's code, a small SpyServer client and upper sideband audio:
  one packet decoded on each band without the drift follower, no frames lost. SDR++ not tried.
- SpyServer and rtl_tcp send Hz in 32 bits (4295 MHz at most), and the bridge limits itself to
  2204-2804 MHz. 5762 MHz needs an offset added in the bridge; the test used 3500 MHz.
- Fixed: a 32-bit counter would have stopped the stream after about 6 hours. Checked with a
  build that starts just before that point, in both formats; not by a 6 hour run.
- Not measured: sensitivity of the C5 receiver against the Pluto.
- `tools/rx_timing.py` checks the joins and `tools/rx_sensitivity.py` the gain. Both stop
  the tracker's packets and start them again afterwards.
- Four-minute live run on both bands, on the bench: 15/15 complete packets decoded (8 at 2305,
  7 at 5762 MHz), no frames lost. The receiver's frequency error fell from about 2.2 to
  0.9 ppm during it, probably warm-up. At 5762 MHz the follower only searches +-4 kHz
  (0.7 ppm), so start with 2305 MHz or set `--ppm`.

### WebHorus with the C5 receiver, 2026-12-24

`webhorus/` is a clone of projecthorus/webhorus, branch `esp32-receiver`, nothing committed.
New mode "Horus Binary (ESP32-C5 receiver)"; needs Chrome or Edge on a computer.

    tools\webhorus.cmd

It opens http://127.0.0.1:4173 (not localhost, which selects Wenet mode). After changing the
source, run `npx vite build` first.

- `web/src/js/esp32.js` reads `IQS`, demodulates upper sideband (12 kHz wide, dial -5 to +7 kHz)
  and feeds the decoder directly. Gain is the receiver's index, 0-82, or automatic.
- This receiver needs about -2 ppm. The sign is opposite to `horus_station.py --ppm`.
- The decoder packages in `web/src/whl` come from horus.sondehub.org (0.2.16, same as the source).
- "Upload to SondeHub" is off by default in this copy only; put `checked` back in `index.html`
  before offering the change upstream.
- Tested in Edge with the page's serial port bridged to COM19: one packet decoded on each band,
  no samples lost. The browser's own port picker was not tested. An S3 with ESP-SDR should also
  work, untested.
- The tracker has the same USB ID. If it is chosen by mistake, it gets one unknown command and
  the page lets go of the port.
- 2026-12-24: the stream had a false carrier at its centre, 14 to 22 dB over the noise in 10 Hz, from
  always rounding down on the chip. In WebHorus that is dial + 1 kHz, the lowest tone. Fixed in
  `stream.c` (under 1 dB now, both bands); the page also removes any slow offset. Left: a weak
  line 240 Hz below the centre at 5762 MHz, 5 to 9 dB over the noise in 10 Hz.

### Receiver silent after power-up, SNR display, Mac zip, 2026-12-27

- After power-up (not after a reset through USB) the receiver got commands but its replies never
  got out: a packet stayed stuck in the USB block. `usb_reconnect()` in `receiver/main/main.c` now
  clears it and connects again. Tested with 5 full watchdog resets (`esptool --after
  watchdog_reset`): 5 of 5 answer, before 0 of 7. Not tested by pulling the plug.
  The page also restarts a receiver that gives no answer at all.
- `web/src/js/snr.js`: SNR from tone power against the noise of quiet moments, in 3 kHz, ESP32 mode
  only. The 2026-12-23 recordings read 60 dB. The decoder's own figure is the second line; it stops
  near 28 dB and falls with drift. With automatic gain or a transmitter that never pauses, strong
  signals read low (30 dB shows as 28.7).
- `localhost` no longer selects Wenet mode in this copy.
- Zip for a Mac: `npx vite build` in `webhorus/web`, then
  `.venv\Scripts\python.exe tools\make_mac_zip.py D:\webhorus-esp32-mac.zip`. Start script and
  instructions are in `tools/webhorus-mac/`. Not run on a Mac yet.

### Second receiver, 2026-12-27

- Seeed XIAO ESP32-C5: chip revision 1.2, 8 MB external flash, base MAC 10:BD:A3:F7:4E:C0, was COM23.
  The first receiver is D0:CF:13:E5:37:4C (COM19). Same firmware image.
- Its factory flash (Seeed test program, all 8 MB) is in `backup/esp32c5_rx2_original_flash.bin`.
- Bench: no damaged or lost frames, 83 % listening, answers after 3 of 3 full resets. No tracker
  signal received yet, ppm not measured, phase between captures not checked on this chip revision.
- It hears short bursts at high gain, see the quiet level and burst timing before blaming the board:
  100 ms windows against 102.4 ms Wi-Fi beacons look like a slow swing of the noise.
