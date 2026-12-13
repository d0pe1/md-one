#!/usr/bin/env python3
"""Strike three notes, then watch `last` block load settle."""
import sys, time
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B

br = B.Bridge()
m, send = br.mido.Message, br.out.send
t = br.telemetry(clear=True)
print("t=-0.0  last %s%%" % B.fmt_x10(B.pct_x10(t["load_ticks"], t["load_frames"], t)))
t0 = time.time()
for v in range(3):
    send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
for i in range(40):
    t = br.telemetry(clear=False)
    print("t=%5.2f  last %6s%%   peak %6s%%"
          % (time.time() - t0,
             B.fmt_x10(B.pct_x10(t["load_ticks"], t["load_frames"], t)),
             B.fmt_x10(B.pct_x10(t["load_peak"], t["load_peak_frames"], t))))
    time.sleep(0.25)
br.close()
