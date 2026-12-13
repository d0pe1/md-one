#!/usr/bin/env python3
"""Price the VCA envelope's stage, with NO MIDI inside either window.

ATTACK 127 is ~7 s, so after one note-on the voices sit in ENV_ATTACK for
seconds; SUSTAIN 127 + ATTACK 0 puts them in ENV_SUSTAIN just as long.
Same three voices sounding both times.
"""
import sys, time
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B

CC = {"ATTACK": 51, "HOLD": 52, "DECAY": 53, "SUSTAIN": 54, "RELEASE": 55}
br = B.Bridge()
m, send = br.mido.Message, br.out.send


def setall(**kw):
    for v in range(3):
        for k, val in kw.items():
            send(m("control_change", channel=v, control=CC[k], value=val))


def window(tag, wait):
    br.telemetry(clear=True)
    time.sleep(wait)
    t = br.telemetry(clear=False)
    print("%-28s last %6s%%  peak %6s%%  blocks %5d  midi %d"
          % (tag, B.fmt_x10(B.pct_x10(t["load_ticks"], t["load_frames"], t)),
             B.fmt_x10(B.pct_x10(t["load_peak"], t["load_peak_frames"], t)),
             t["load_blocks"], t["midi_rx"]))


# --- A: three voices SUSTAINING -------------------------------------------
setall(ATTACK=0, HOLD=0, DECAY=0, SUSTAIN=127, RELEASE=20)
time.sleep(0.4)
for v in range(3):
    send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
time.sleep(1.5)
window("3 voices, ENV_SUSTAIN", 4.0)

# --- B: three voices in a long ATTACK -------------------------------------
setall(ATTACK=127, HOLD=0, DECAY=0, SUSTAIN=127, RELEASE=20)
time.sleep(0.4)
for v in range(3):
    send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
time.sleep(0.3)
window("3 voices, ENV_ATTACK", 4.0)

# --- C: nothing sounding ---------------------------------------------------
setall(ATTACK=0, HOLD=0, DECAY=4, SUSTAIN=0, RELEASE=0)
time.sleep(0.4)
for v in range(3):
    send(m("note_on", channel=v, note=48 + 4 * v, velocity=100))
time.sleep(1.5)
window("3 voices, ENV_IDLE (skipped)", 4.0)
br.close()
