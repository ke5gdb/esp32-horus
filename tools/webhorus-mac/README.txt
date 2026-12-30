WebHorus with the ESP32-C5 receiver, for a Mac
==============================================

Needs Google Chrome or Microsoft Edge (Safari cannot use USB serial) and Python 3.
To check for Python, open Terminal and run:  python3 --version
If it is missing, macOS offers to install it. That needs internet.

Start
  1. Unzip this folder onto the Mac.
  2. Open Terminal, type "bash " (with the space), drag start.command into the
     window and press Return. (macOS may block a double click on a download.)
  3. Chrome opens http://localhost:8073. Leave Terminal open while you use it.

Receive
  1. Plug in the receiver. Give it an antenna for the band.
  2. In the settings, select "Horus Binary (ESP32-C5 receiver)".
  3. Under "ESP32 Receiver Configuration" set:
       Dial frequency  2305 or 5762 MHz
       PPM             -1.8 for the first receiver. Another board needs its own value.
       Gain            72. Use about 45 if the tracker is within a few metres.
  4. Press Start and choose "USB JTAG/serial debug unit".

SNR graph
  "SNR in 3 kHz" is the signal against the noise. "Tone steadiness (decoder)" is the
  decoder's own figure; drift and level changes lower it.

"Upload to SondeHub" is off. Switch it on, and enter your callsign, to upload.
Decoding works without internet. Map pictures and uploads need it.
