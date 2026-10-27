#!/usr/bin/env python3
"""Build the `3V +4FX` configuration on the device as a PATCH, then measure.

The BENCH page is reachable only by turning ALGORITHM, so a scripted
before/after cannot use it. This reproduces drone_bench_apply(BM_MAX)
exactly -- same shape, same chain, same four effects, SUSTAIN 127 -- by
overlaying it onto the patch already on the instrument and loading that
back. Same base patch before and after, so the two readings compare.

    python -u scripts/bench-pipeline.py <patch.syx> [seconds]
"""
import sys, time, os

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import fm1_bridge as B

DEST_OFF, DEST_FX1, DEST_MIX1, DEST_OUT = 0, 1, 5, 9
# FX type indices as the device reports them (fm1_bridge.load_fx()).
FX_CHORUS, FX_LP, FX_DELAY, FX_VERB = 1, 5, 8, 9
KFX = [FX_VERB, FX_DELAY, FX_CHORUS, FX_LP]     # drone.c: kFx[4]


def build(base, nfo, pn, gn, fx=True):
    nv, np_, ng = nfo["voices"], nfo["params"], nfo["globals"]
    p = bytearray(base)
    o_note = 1
    o_on = o_note + nv
    o_p = o_on + nv
    o_g = o_p + nv * np_

    P = {n: i for i, n in pn.items()}
    G = {n: i for i, n in gn.items()}

    def sp(v, name, val):
        p[o_p + v * np_ + P[name]] = val

    def sg(name, val):
        p[o_g + G[name]] = val

    for f in range(4):
        sg("FX%d TYPE" % (f + 1), KFX[f] if fx else 0)
        sg("FX%d O1 TO" % (f + 1), DEST_OUT if fx else DEST_OFF)
        sg("FX%d O1 SEND" % (f + 1), 127)
        for o in (2, 3, 4):
            sg("FX%d O%d TO" % (f + 1, o), DEST_OFF)

    # ONE VOICE, FULL RACK: the decisive test that the pipelined rack is
    # really running on core 1 rather than quietly not running at all.
    #
    # With three voices core 0 always has the larger half and never waits,
    # so `core 1 wait` reads zero whatever core 1 is doing -- it cannot tell
    # a busy worker from an idle one. Starve core 0 instead: one voice here
    # against an idle voice plus the whole 28-point rack there, and core 0
    # MUST wait. If the rack were not executing, core 1 would finish first
    # again and the wait would stay at zero.
    one = os.environ.get("ONEVOICE") == "1"
    none_ = os.environ.get("NOVOICE") == "1"
    for v in range(nv):
        live = (not none_) and ((v == 0) or not one)
        p[o_note + v] = 36 + v * 5
        p[o_on + v] = 1 if live else 0
        if not live:
            sp(v, "LEVEL", 0)
            sp(v, "SUSTAIN", 0)
            sp(v, "OUT1 TO", DEST_OFF)
            continue
        sp(v, "LEVEL", 100)
        sp(v, "OUT1 TO", (DEST_FX1 + v) if fx else DEST_OUT)
        sp(v, "OUT1 SEND", 127)
        for o in (2, 3, 4):
            sp(v, "OUT%d TO" % o, DEST_OFF)
        sp(v, "SUSTAIN", 127)
        sp(v, "SHAPE", 9)               # TRIPLE SAW
        sp(v, "DETUNE", 60 + v * 3)
        sp(v, "ENV MODE", 0)            # DRONE
        sp(v, "F1 TYPE", 1)
        sp(v, "F2 TYPE", 1)
        sp(v, "F1 SLOPE", 2)            # 24 dB
        sp(v, "F2 SLOPE", 2)
        sp(v, "SL1 TYPE", 1)
        sp(v, "SL2 TYPE", 2)
        sp(v, "DRIVE", 80)
        for b in (1, 2, 3):
            sp(v, "EQ%d GAIN" % b, 90)
    return bytes(p)


def main():
    base_file = sys.argv[1]
    hold = float(sys.argv[2]) if len(sys.argv) > 2 else 8.0

    B.load_names()
    B.load_fx()
    br = B.Bridge("FM-1")
    nfo = br.info()
    base = open(base_file, "rb").read()
    if len(base) != nfo["bytes"]:
        raise SystemExit("patch is %d bytes, device wants %d"
                         % (len(base), nfo["bytes"]))

    fx = os.environ.get("NOFX", "") != "1"
    patch = build(base, nfo, B.P_NAME, B.G_NAME, fx)
    br.load(patch)
    print("3V %s patch loaded (both filters 24 dB, both slots, 3 EQ, drive, "
          "SUSTAIN 127)" % ("+4FX (VERB/DELAY/CHORUS/LP)" if fx
                            else "+CHAIN, rack unplugged"))

    pipe = os.environ.get("PIPE")
    if pipe is not None:
        br.pipe(pipe == "1")
        print("FX pipeline %s" % ("ON (+5.804 ms)" if pipe == "1" else "off"))

    # CLEAR AFTER the rebuild, never before: the rebuild's own transient is a
    # max-hold and would be the number it was meant to measure.
    time.sleep(1.0)
    br.telemetry(clear=True)
    print("peaks cleared; holding %.1f s with nothing touched" % hold)
    time.sleep(hold)
    t = br.telemetry()

    fs, tpu = t["fs"], t["ticks_per_us"]
    budget = (256 * tpu * 1000000) // fs
    for k in ("last", "peak"):
        v = t["load_ticks" if k == "last" else "load_peak"]
        print("  %-5s %8d ticks  %6.2f %%" % (k, v, 100.0 * v / budget))
    print("  budget %d ticks   blocks %d   late %d   uac missed %d"
          % (budget, t["load_blocks"], t["late_blocks"], t["uac_missed"]))
    print("  core 1 wait %d ticks = %.3f ms   cpu1 %s   split %d/%d"
          % (t["c1_wait_max"], t["c1_wait_max"] / (tpu * 1000.0),
             B.CPU1.get(t["cpu1"], "?"), t["split"],
             t["voices"] - t["split"]))
    if "pipe" in t:
        print("  FX pipe asked %d  live %d" % (t["pipe"], t["pipe_live"]))
    br.close()


main()
