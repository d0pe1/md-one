#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Fire program changes at an MD-One with a clock running, and report what the
instrument says it did with them.

IT NEVER TOUCHES FLASH. It sends MIDI clock, Start/Stop, Song Position and
Program Change, reads telemetry, and -- with --patch -- sends ONE patch into
the instrument's live state, which is what the plugin does when it answers a
program change. That is a sound change and nothing more: the stored patch is
untouched, and power-cycling restores it. Nothing here writes the flash.

WHY IT EXISTS. The commit path -- a program change lands, the instrument waits
for the next bar line, and the patch takes effect there -- has four pieces that
are each tested alone and have never met: the transport (34 host assertions),
the staging buffer, the plugin's bank, and Live. This closes the smallest loop
that proves the firmware half: a clock, a program change at a known offset from
a bar line, and the instrument's own account of when it arrived and when it
committed.

WHAT IT CANNOT TELL YOU. The host's clock is Python's, and Windows will not
schedule it better than a millisecond or two. That jitter is in the pulses this
tool sends, so it is in the bar line the instrument derives from them. It is
NOT in the instrument's own numbers: pc_arrive_lag and pc_commit_lag are
measured on the device against the pulse it last received, so they describe the
firmware's behaviour whatever the host's timing did. Read the lags; treat the
absolute placement as approximate until Live is the clock.

THE EMULATOR CANNOT RUN THIS. references/fm1-emu feeds MIDI to the emulated
UART1 -- the DIN jack -- and this firmware reads USB MIDI only (usb.c is the
only source of midi_in_push). The emulator's USB block is stubbed registers
with no packet path, so there is nothing to send to. Hardware or nothing.
"""

import argparse
import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

PPQN = 24                       # MIDI clocks in a quarter note, always
BEATS_PER_BAR = 4               # this tool assumes 4/4, as the rig is
PULSES_PER_BAR = PPQN * BEATS_PER_BAR           # 96
PULSES_PER_SPP = 6              # a Song Position unit is a sixteenth

MAGIC_WITH_TRANSPORT = 0xEC     # the first patch format shipped with it

# The commit policies, as LOAD_BEGIN's optional third byte spells them.
# Keep in step with FM1_CQ_* in dsp/engine/fm1_transport.h.
POLICY = {"now": 0, "beat": 1, "bar": 2, "2bar": 3, "4bar": 4}

# ONE LOCK ON THE OUTPUT PORT. The clock runs on its own thread so that
# pulses keep flowing while a 719-byte patch goes out in seven acknowledged
# chunks -- which is what Live does, and the only way the commit boundary
# means anything. Two threads writing one rtmidi port is not safe, so every
# write takes this. Both critical sections are a single message long, so the
# clock and the transfer interleave instead of blocking each other.
PORT_LOCK = threading.Lock()


def pulse_seconds(bpm):
    """Seconds between two MIDI clocks. At 145 BPM this is 17.24 ms."""
    return 60.0 / (bpm * PPQN)


def spin_until(deadline):
    """Sleep most of the way, then spin.

    time.sleep alone overshoots by whole milliseconds on Windows, which at a
    17 ms pulse is a tenth of the gap. Spinning the last 2 ms costs one core
    for a fraction of each pulse and keeps the clock honest enough that the
    instrument's bar line means something.
    """
    while True:
        left = deadline - time.perf_counter()
        if left <= 0:
            return
        if left > 0.002:
            time.sleep(left - 0.002)


def schedule(bpm, bars, pc_bar, pc_offset_ms):
    """Which pulse index the program change is sent after, and how long after.

    Returned as (pulse, extra_seconds) so the caller can send the PC between
    two clocks rather than only on one -- which is where it really lands,
    because the thing sending it is a sequencer's own thread and not the clock.
    """
    per = pulse_seconds(bpm)
    at = pc_bar * PULSES_PER_BAR
    extra = pc_offset_ms / 1000.0
    whole = int(extra // per)
    return at + whole, extra - whole * per, bars * PULSES_PER_BAR


def stage(br, fb, patch, policy):
    """Send a patch with a commit policy, as the plugin does.

    THE POLICY BYTE IS THE WHOLE DIFFERENCE. fm1_bridge's own load() sends a
    two-byte LOAD_BEGIN, which the firmware reads as "Send" and answers by
    applying the patch at once, notes and gates re-struck. A third byte says
    "this is a live patch change": the image is held in the staging buffer
    and applied on the boundary the byte names, without restriking anything.
    Absent and present are different operations, which is why the policy is
    not a sentinel value in the two-byte form.
    """
    with PORT_LOCK:
        br.send(fb.C_LOAD_BEGIN,
                bytes([len(patch) & 0xFF, len(patch) >> 8, policy]))
    br.expect_ack("begin")
    for seq, off in enumerate(range(0, len(patch), fb.CHUNK)):
        part = patch[off:off + fb.CHUNK]
        with PORT_LOCK:
            br.send(fb.C_LOAD_DATA, bytes([seq, len(part)]) + part)
        br.expect_ack("chunk %d" % seq)
    c = fb.crc16(patch)
    with PORT_LOCK:
        br.send(fb.C_LOAD_END, bytes([c & 0xFF, c >> 8]))
    br.expect_ack("apply")


def run(args):
    import fm1_bridge as fb

    br = fb.Bridge(args.port)
    try:
        nfo = br.info()
        magic = nfo.get("magic") if isinstance(nfo, dict) else None
        print("  %s" % br.port)

        # THE TRAP THIS CHECK EXISTS FOR. An instrument running a firmware
        # from before the transport landed answers every byte below without
        # complaint: clock and Start are ignored, a program change is ignored,
        # and the telemetry frame is simply shorter. Nothing fails, and the
        # run looks like a feature that does not work rather than a feature
        # that is not there. Name it instead.
        if magic is not None and magic < MAGIC_WITH_TRANSPORT:
            print("  patch magic 0x%02X -- this firmware predates the commit "
                  "path." % magic)
            print("  It has no transport, ignores Song Position, and never "
                  "reports 49 PC.")
            print("  Flash a 0x%02X build before running this."
                  % MAGIC_WITH_TRANSPORT)
            return 2

        mido = br.mido
        out = br.out
        per = pulse_seconds(args.bpm)
        pc_pulse, pc_extra, total = schedule(
            args.bpm, args.bars, args.bar, args.offset_ms)

        print("  %g BPM, %.2f ms a pulse, %.0f ms a bar"
              % (args.bpm, per * 1000.0, per * PULSES_PER_BAR * 1000.0))
        print("  program %d on channel %d, %g ms into bar %d of %d"
              % (args.pc, args.channel, args.offset_ms, args.bar, args.bars))

        patch = None
        if args.patch:
            patch = open(args.patch, "rb").read()
            if not patch or patch[0] != MAGIC_WITH_TRANSPORT:
                print("  %s is not a 0x%02X patch (first byte 0x%02X) -- "
                      "migrate it first"
                      % (os.path.basename(args.patch), MAGIC_WITH_TRANSPORT,
                         patch[0] if patch else 0))
                return 2
            print("  staging %s (%d bytes) with commit policy %r"
                  % (os.path.basename(args.patch), len(patch), args.commit))

        br.telemetry(clear=True)

        # Start, then clocks, ON THEIR OWN THREAD. Start is what gives the
        # instrument its phase: clock alone leaves it running but unsynced,
        # and an unsynced commit fires immediately rather than on a boundary.
        # That is deliberate in the firmware -- see fm1_transport.h -- and it
        # is why this sends Start rather than only clocking.
        stop_flag = threading.Event()
        state = {}

        def clocker():
            with PORT_LOCK:
                out.send(mido.Message("start"))
            t0 = time.perf_counter()
            state["t0"] = t0
            i = 0
            while not stop_flag.is_set() and i <= total:
                spin_until(t0 + i * per)
                with PORT_LOCK:
                    out.send(mido.Message("clock"))
                i += 1
            with PORT_LOCK:
                out.send(mido.Message("stop"))

        th = threading.Thread(target=clocker, daemon=True)
        th.start()
        while "t0" not in state:
            time.sleep(0.0005)
        t0 = state["t0"]

        # The program change, at its offset past the bar line.
        spin_until(t0 + pc_pulse * per + pc_extra)
        with PORT_LOCK:
            out.send(mido.Message("program_change",
                                  program=args.pc,
                                  channel=args.channel - 1))
        sent_at = time.perf_counter() - t0
        print("  sent the program change %.1f ms in, %.3f bars"
              % (sent_at * 1000.0, sent_at / (per * PULSES_PER_BAR)))

        # Then the patch, exactly as the plugin would answer a 49 PC report:
        # immediately, while the clock keeps running underneath it.
        if patch is not None:
            stage(br, fb, patch, POLICY[args.commit])
            done_at = time.perf_counter() - t0
            print("  staged it by %.1f ms in, %.3f bars"
                  % (done_at * 1000.0, done_at / (per * PULSES_PER_BAR)))

        th.join(timeout=total * per + 5.0)

        t = br.telemetry()
        print()
        # pc_block returns ONE joined string, not lines. Iterating it printed
        # the report one character to a line, which looked like a protocol
        # fault rather than a display bug and cost a confusing first run.
        print(fb.pc_block(t))
        return 0
    finally:
        br.close()


def selftest():
    """The schedule arithmetic, with no device and no clock.

    Only the placement maths is checked here. Everything below it is the
    instrument's, and the instrument is the thing under test.
    """
    fails = []

    def eq(got, want, what):
        if got != want:
            fails.append("%s: got %r, wanted %r" % (what, got, want))
        print("  %-58s %s" % (what, "ok" if got == want else "FAILED"))

    print("fm1_pc_test selftest")

    # 145 BPM is the rig's tempo, and these are the numbers the docs quote.
    per = pulse_seconds(145)
    eq(round(per * 1000.0, 2), 17.24, "a pulse at 145 BPM is 17.24 ms")
    eq(round(per * PULSES_PER_BAR * 1000.0), 1655,
       "a bar at 145 BPM is 1655 ms")
    eq(round(per * PPQN * 1000.0), 414, "a beat at 145 BPM is 414 ms")

    eq(PULSES_PER_BAR, 96, "96 pulses to the bar in 4/4")
    eq(PULSES_PER_SPP, 6, "a Song Position unit is six pulses")

    # A program change asked for at the bar line goes on the bar line's pulse.
    p, extra, total = schedule(145, 4, 2, 0)
    eq(p, 192, "bar 2 at offset 0 is pulse 192")
    eq(round(extra, 6), 0.0, "and nothing is left over")
    eq(total, 384, "four bars is 384 pulses")

    # ClyphX sends from Live's main thread, so the realistic case is a program
    # change a few to tens of milliseconds LATE. 20 ms at 145 BPM is one whole
    # pulse (17.24) plus 2.76 ms, and the split has to keep both halves.
    p, extra, _ = schedule(145, 4, 1, 20)
    eq(p, 97, "20 ms past bar 1 is one pulse past pulse 96")
    eq(round(extra * 1000.0, 2), 2.76, "with 2.76 ms carried as the remainder")

    # The remainder must never reach a whole pulse, or the pulse index is wrong.
    worst = max(schedule(145, 4, 1, ms)[1] for ms in range(0, 200))
    eq(worst < per, True, "the remainder is always less than one pulse")

    # A late program change is the normal case and must not land in the past.
    eq(schedule(145, 4, 1, 50)[0] > 96, True,
       "a 50 ms late program change is after the bar line, not before it")

    print()
    if fails:
        for f in fails:
            print("  " + f)
        print("FAILED")
        return 1
    print("  all checks passed.")
    return 0


def main():
    ap = argparse.ArgumentParser(
        description="send program changes to an MD-One with a clock running")
    ap.add_argument("--selftest", action="store_true",
                    help="check the schedule arithmetic, no device needed")
    ap.add_argument("--port", default="MD-One",
                    help="substring of the port name (default: MD-One)")
    ap.add_argument("--bpm", type=float, default=145.0)
    ap.add_argument("--pc", type=int, default=0, help="program number, 0..127")
    ap.add_argument("--channel", type=int, default=1, help="1..16")
    ap.add_argument("--bar", type=int, default=1,
                    help="which bar to send the program change in")
    ap.add_argument("--bars", type=int, default=4,
                    help="how many bars to run (must outlast the commit)")
    ap.add_argument("--offset-ms", type=float, default=20.0,
                    dest="offset_ms",
                    help="how late after the bar line to send it "
                         "(ClyphX is a few to tens of ms)")
    ap.add_argument("--patch", help="a .mdpatch to stage, standing in for the "
                                    "plugin's answer to the program change")
    ap.add_argument("--commit", default="bar", choices=sorted(POLICY),
                    help="when the staged patch takes effect (default: bar)")
    a = ap.parse_args()

    if a.selftest:
        return selftest()

    if not 0 <= a.pc <= 127:
        print("program must be 0..127 -- MIDI has no other programs")
        return 2
    if not 1 <= a.channel <= 16:
        print("channel must be 1..16")
        return 2
    # The commit lands on a LATER bar line than the one the program change was
    # sent in, so a run that stops at that bar line never sees it happen.
    if a.bars <= a.bar:
        print("--bars must exceed --bar, or the run ends before the commit")
        return 2

    return run(a)


if __name__ == "__main__":
    sys.exit(main())
