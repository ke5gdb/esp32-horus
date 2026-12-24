"""Watch the GPS with the transmitter off, then sending packets. Hides the position."""
import re, sys, time
from sweep import C5

half = float(sys.argv[1]) if len(sys.argv) > 1 else 30
c5 = C5()


def gps():
    c5.s.reset_input_buffer()
    c5.s.write(b"gps\r\n")
    text, end = "", time.time() + 3
    while "OK gps" not in text or not text.rstrip().endswith("rf>"):
        text += c5.s.read(400).decode(errors="replace")
        if time.time() > end:
            break
    for line in text.splitlines():
        if line.startswith(("signals", "OK gps", "PPS")):
            print("  " + line.replace("signals, satellite:dB-Hz (* = used):", "signals"), flush=True)


status = ""
end = time.time() + 20
while "carrier=1" not in status and time.time() < end:
    status = c5.cmd("status")
t0 = time.time()
print("off in mid-packet:", c5.cmd("off"), "|", c5.cmd("freq 2305000000"), f"| {time.time() - t0:.2f} s")
for label, command in (("transmitter off", "off"), ("sending packets", "horus 100000 15")):
    print(label, "|", c5.cmd(command))
    t0 = time.time()
    while time.time() - t0 < half:
        time.sleep(9.7)
        gps()
print(c5.cmd("status"))
