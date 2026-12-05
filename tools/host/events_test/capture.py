#!/usr/bin/env python3
"""Record a sensor trace from the Cardputer over USB serial.

Turn tracing on in the firmware first (type /trace, Enter), then:

    python tools/host/events_test/capture.py /dev/cu.usbmodem101 traces/pickup.csv [SECONDS]

Ctrl-C (or SECONDS) to stop. Only CSV lines (I/M/B/K/T/E) are kept. Needs pyserial.
Don't reset the board from here: on USB-Serial-JTAG the port re-enumerates.
"""
import sys
import time
import serial

port, out = sys.argv[1], sys.argv[2]
end = time.time() + float(sys.argv[3]) if len(sys.argv) > 3 else None
n = 0
with serial.Serial(port, 115200, timeout=0.5) as s, open(out, "w") as f:
    try:
        while end is None or time.time() < end:
            line = s.readline().decode(errors="replace").strip()
            if len(line) > 2 and line[0] in "IMBKTE" and line[1] == ",":
                f.write(line + "\n")
                n += 1
                if line[0] == "E":
                    print(line)
    except KeyboardInterrupt:
        pass
print(f"wrote {n} lines to {out}")
