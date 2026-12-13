#!/usr/bin/env python3
"""Bench harness: drive MIDI at the FM-1 and read its own counters around it."""
import sys, time, argparse
sys.path.insert(0, r"C:\temp\GitHub\fm1-laboratory\tools")
import fm1_bridge as B


def show(tag, t):
    last = B.pct_x10(t["load_ticks"], t["load_frames"], t)
    peak = B.pct_x10(t["load_peak"], t["load_peak_frames"], t)
    print("%-26s last %7d %s%%  peak %7d %s%%  blocks %6d late %d  "
          "midi %4d  drain %7d/%d"
          % (tag, t["load_ticks"], B.fmt_x10(last),
             t["load_peak"], B.fmt_x10(peak),
             t["load_blocks"], t["late_blocks"], t["midi_rx"],
             t["midi_svc_peak"], t["midi_burst_peak"]))


def pace(a, fn):
    step = 60.0 / a.bpm / a.div
    n = int(a.secs / step)
    t0 = time.time()
    for i in range(n):
        fn(i)
        d = t0 + (i + 1) * step - time.time()
        if d > 0:
            time.sleep(d)
    print("  %d steps in %.2f s" % (n, time.time() - t0))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode")
    ap.add_argument("--secs", type=float, default=5.0)
    ap.add_argument("--bpm", type=float, default=145.0)
    ap.add_argument("--voices", type=int, default=3)
    ap.add_argument("--div", type=float, default=4.0)
    ap.add_argument("--cc", type=int, default=21)
    ap.add_argument("--note", type=int, default=48)
    a = ap.parse_args()

    br = B.Bridge()
    try:
        show("before (cleared)", br.telemetry(clear=True))
        m, send = br.mido.Message, br.out.send

        if a.mode == "idle":
            time.sleep(a.secs)

        elif a.mode == "held":
            for v in range(a.voices):
                send(m("note_on", channel=v, note=a.note + 4 * v, velocity=100))
            time.sleep(a.secs)

        elif a.mode == "notes":
            def f(i):
                for v in range(a.voices):
                    nt = a.note + 4 * v
                    send(m("note_off", channel=v, note=nt))
                    send(m("note_on", channel=v, note=nt, velocity=100))
            pace(a, f)

        elif a.mode == "noteon":           # note-ons only, no note-off
            def f(i):
                for v in range(a.voices):
                    send(m("note_on", channel=v, note=a.note + 4 * v, velocity=100))
            pace(a, f)

        elif a.mode == "noteoff":          # note-offs only
            def f(i):
                for v in range(a.voices):
                    send(m("note_off", channel=v, note=a.note + 4 * v))
            pace(a, f)

        elif a.mode == "strike":           # CC 31: osc.Strike() only
            def f(i):
                for v in range(a.voices):
                    send(m("control_change", channel=v, control=31, value=1))
            pace(a, f)

        elif a.mode == "cc":               # same message rate, plain params
            def f(i):
                for v in range(a.voices):
                    send(m("control_change", channel=v, control=a.cc,
                           value=(i * 7) & 127))
                    send(m("control_change", channel=v, control=a.cc + 1,
                           value=(i * 5) & 127))
            pace(a, f)

        elif a.mode == "melody":           # note-ons that change pitch too
            def f(i):
                for v in range(a.voices):
                    send(m("note_off", channel=v, note=a.note + 4 * v + (i - 1) % 5))
                    send(m("note_on", channel=v, note=a.note + 4 * v + i % 5,
                           velocity=100))
            pace(a, f)

        show("after  %s" % a.mode, br.telemetry(clear=False))
    finally:
        br.close()


main()
