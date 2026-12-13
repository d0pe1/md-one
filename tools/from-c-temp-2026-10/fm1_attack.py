#!/usr/bin/env python3
"""Sample `last` through a long ATTACK: the envelope stage, priced live."""
import sys, time
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B

CC = {"ATTACK": 51, "HOLD": 52, "DECAY": 53, "SUSTAIN": 54, "RELEASE": 55}
br = B.Bridge()
m, send = br.mido.Message, br.out.send
for v in range(3):
    for k, val in (("ATTACK", 120), ("HOLD", 0), ("DECAY", 110),
                   ("SUSTAIN", 127), ("RELEASE", 20)):
        send(m("control_change", channel=v, control=CC[k], value=val))
time.sleep(0.5)
t0 = time.time()
for v in range(3):
    send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
for i in range(50):
    t = br.telemetry(clear=False)
    print("t=%5.2f  last %6s%%" % (time.time() - t0,
          B.fmt_x10(B.pct_x10(t["load_ticks"], t["load_frames"], t))))
    time.sleep(0.12)
br.close()
