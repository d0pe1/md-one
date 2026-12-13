#!/usr/bin/env python3
"""Where does the ~4-point post-note transient live: the voice, or the rack?"""
import sys, time
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B


def gcc(idx):
    """channel (0-based), cc for a global index -- the paging in 599fc3e."""
    page, slot = divmod(idx, 118)
    return 4 + page, (slot + 1 if slot < 31 else slot + 2)


br = B.Bridge()
m, send = br.mido.Message, br.out.send


def trace(tag, n=22, dt=0.12):
    for v in range(3):
        send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
    t0 = time.time()
    rows = []
    for i in range(n):
        t = br.telemetry(clear=False)
        rows.append((time.time() - t0,
                     B.pct_x10(t["load_ticks"], t["load_frames"], t)))
        time.sleep(dt)
    print(tag)
    print("   " + "  ".join("%.1f" % (p / 10.0) for _, p in rows))


def setg(idx, val):
    ch, cc = gcc(idx)
    send(m("control_change", channel=ch, control=cc, value=val))


mode = sys.argv[1]
if mode == "nofx":
    for n in range(4):
        setg(3 + n * 25, 0)          # G_FX(n, G_FX_TYPE) = FX_NONE
    time.sleep(1.0)
elif mode == "quiet":
    for v in range(3):
        send(m("control_change", channel=v, control=7, value=20))   # LEVEL
    time.sleep(1.0)
trace("after-note trace (%s)" % mode)
br.close()
