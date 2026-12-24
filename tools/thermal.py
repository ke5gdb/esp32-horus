"""Check that a reset during transmission shuts the transmitter down."""
import re, subprocess, sys, time
from sweep import C5


def watch(c5, label, secs):
    t0, v = time.time(), []
    while time.time() - t0 < secs:
        r = c5.cmd("status")
        v.append(re.search(r"temp=(\S+)", r).group(1))
        time.sleep(2)
    print(f"{label:24s}", " ".join(v), "|", r, flush=True)


c5 = C5()
try:
    watch(c5, "idle", 4)
    print(c5.cmd("on 80 20"))
    watch(c5, "carrier, 20 dB down", 8)
    c5.s.close()
    subprocess.run([sys.executable, "-m", "esptool", "--chip", "esp32c5", "--port", "COM16", "chip-id"],
                   check=True, capture_output=True)
    print("reset while transmitting")
    time.sleep(3)
    c5 = C5()
    watch(c5, "after reset", 16)
finally:
    print(c5.cmd("off"))
