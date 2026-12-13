#!/usr/bin/env python3
"""Bisect the ~4-point post-note transient by voice and by knob."""
import sys, time
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B

br = B.Bridge()
m, send = br.mido.Message, br.out.send


def trace(tag, voices=(0, 1, 2), n=22, dt=0.12):
    for v in voices:
        send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
    rows = []
    for i in range(n):
        t = br.telemetry(clear=False)
        rows.append(B.pct_x10(t["load_ticks"], t["load_frames"], t))
        time.sleep(dt)
    print("%-26s %s" % (tag, " ".join("%.1f" % (p / 10.0) for p in rows)))


def cc(v, c, val):
    send(m("control_change", channel=v, control=c, value=val))


what = sys.argv[1]
if what == "v0only":
    trace("note on v0 only", voices=(0,))
elif what == "v1only":
    trace("note on v1 only", voices=(1,))
elif what == "v2only":
    trace("note on v2 only", voices=(2,))
elif what == "v0_res0":
    cc(0, 71, 0)                       # F1 RES -> 0 on voice 0
    time.sleep(0.8)
    trace("v0, F1 RES 0", voices=(0,))
elif what == "v0_sus127":
    cc(0, 54, 127)                     # SUSTAIN -> 127 on voice 0
    time.sleep(0.8)
    trace("v0, SUSTAIN 127", voices=(0,))
elif what == "v0_res0_sus127":
    cc(0, 71, 0)
    cc(0, 54, 127)
    time.sleep(0.8)
    trace("v0, RES 0 + SUS 127", voices=(0,))
br.close()
