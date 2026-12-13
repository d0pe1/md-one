#!/usr/bin/env python3
"""Hold the voices sounding with ZERO MIDI traffic, and read the load."""
import sys, time
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B

br = B.Bridge()
m, send = br.mido.Message, br.out.send


def show(tag):
    t = br.telemetry(clear=False)
    print("%-22s last %s%%  peak %s%%  blocks %5d  midi %d"
          % (tag, B.fmt_x10(B.pct_x10(t["load_ticks"], t["load_frames"], t)),
             B.fmt_x10(B.pct_x10(t["load_peak"], t["load_peak_frames"], t)),
             t["load_blocks"], t["midi_rx"]))


# SUSTAIN (CC 54) to full on every voice, so a held note never decays away.
for v in range(3):
    send(m("control_change", channel=v, control=54, value=127))
    send(m("control_change", channel=v, control=53, value=127))   # DECAY long
time.sleep(0.5)
for v in range(3):
    send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
time.sleep(3.0)

br.telemetry(clear=True)
print("-- cleared; three voices sounding, nothing sent for 8 s --")
time.sleep(8.0)
show("held, no MIDI")
br.close()
