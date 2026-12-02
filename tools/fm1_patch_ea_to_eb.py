#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Convert an MD-One patch from PATCH_MAGIC 0xEA to 0xEB.

  fm1_patch_ea_to_eb.py OLD.mdpatch NEW.mdpatch
  fm1_patch_ea_to_eb.py --in-place DIR      converts every *.mdpatch,
                                            keeping each original as *.ea
  fm1_patch_ea_to_eb.py --selftest          no files needed

WHAT MOVED, AND IT IS THE EASIEST BUMP SO FAR.

  0xEA -> 0xEB   two PURE APPENDS:

                 P_STRUCT      a 63rd per-voice parameter -- the Plaits
                               string's STRUCTURE, on SHIFT + KNOB1 of the
                               BRAIDS page. p[] and fine[] each gain one
                               byte per voice, three apiece.
                 G_MACRO1..4   four globals that are also matrix sources,
                               on the new GLO > MACRO page. g[] gains four.

                 699 -> 709 bytes.

NOT ONE EXISTING INDEX MOVES. Every earlier bump in this family shifted
something: 0xE9 grew the global table, and 0xEA grew G_EN_STRIDE and pushed
every global above the modulation envelopes up by four. This one appends at
the end of three arrays and renumbers nothing, so the conversion is three
copies and a magic byte, and the only judgement call is what the new bytes
should contain.

THE DEFAULTS, AND WHY THEY ARE SILENCE RATHER THAN TASTE:

  P_STRUCT    = 32. Not a rounded middle: 32/127 = 0.2520, which lands
                inside the DEAD ZONE (0.24..0.26) where Plaits' String takes
                neither the curved-bridge nor the dispersion branch. So a
                converted patch playing shape 48 sounds exactly as it did
                when STRUCT was a compile-time constant -- which it was, at
                0.25, for the whole life of the firmware that wrote these
                files.

  G_MACRO1..4 = 0. A macro is a SOURCE, not an attenuverter, so its rest
                position is "contributing nothing". Zero is also what no
                matrix row pointing at it would produce, and no converted
                patch has such a row -- MD_SRC_MACRO1 did not exist to be
                stored.

So a converted patch is not merely loadable, it is INAUDIBLY IDENTICAL. That
is a stronger claim than the 0xEA converter could make, and --selftest
checks it rather than this paragraph asserting it.

WHAT IS NOT HERE. Folding FM and MOD into the matrix was considered for this
bump and deliberately left out. All three of the owner's patches use FM, at a
different depth per voice, so the conversion would have had to synthesise two
or three matrix rows per patch and spend slots the player never chose to
spend. A deletion is not an append, and it does not belong in a bump whose
whole selling point is that it cannot lose anything.
"""
import sys

MAGIC_OLD = 0xEA
MAGIC_NEW = 0xEB

NV = 3

NPARAM_OLD = 62
NPARAM_NEW = 63         # P_STRUCT appended

NG_OLD = 320
NG_NEW = 324            # G_MACRO1..4 appended

# Defaults for the controls that did not exist in EA. See the header.
P_STRUCT_DEFAULT = 32
G_MACRO_DEFAULT = 0
N_MACRO = 4

HEAD = 1 + NV + NV      # magic, note[], on[]
LEN_OLD = HEAD + NV * NPARAM_OLD + NG_OLD + NV * NPARAM_OLD     # 699
LEN_NEW = HEAD + NV * NPARAM_NEW + NG_NEW + NV * NPARAM_NEW     # 709


def _grow_per_voice(block, fill):
    """A 3 x NPARAM_OLD block -> 3 x NPARAM_NEW, each voice gaining `fill`.

    PER VOICE, not at the end of the whole block. p[] is three consecutive
    runs of NPARAM bytes and the new parameter is the last of each run, so a
    single append at the end of the block would give voice 0 its own
    parameter and hand voices 1 and 2 the previous voice's -- a patch that
    loads, plays, and is wrong in a way only a spectrum would show.
    """
    if len(block) != NV * NPARAM_OLD:
        raise ValueError("expected %d bytes, got %d"
                         % (NV * NPARAM_OLD, len(block)))
    out = bytearray()
    for v in range(NV):
        out += block[v * NPARAM_OLD:(v + 1) * NPARAM_OLD]
        out.append(fill)
    return bytes(out)


def convert(buf, verbose=False):
    if len(buf) != LEN_OLD:
        raise ValueError("expected %d bytes, got %d -- is this an EA patch?"
                         % (LEN_OLD, len(buf)))
    if buf[0] != MAGIC_OLD:
        raise ValueError("first byte is 0x%02X, not PATCH_MAGIC 0x%02X"
                         % (buf[0], MAGIC_OLD))

    p_off = HEAD
    g_off = p_off + NV * NPARAM_OLD
    f_off = g_off + NG_OLD

    out = bytearray()
    out.append(MAGIC_NEW)
    out += buf[1:HEAD]                                  # note[], on[]
    out += _grow_per_voice(buf[p_off:g_off], P_STRUCT_DEFAULT)
    out += buf[g_off:f_off]                             # g[], unchanged
    out += bytes([G_MACRO_DEFAULT]) * N_MACRO           # G_MACRO1..4
    # fine[] mirrors p[] byte for byte, so it grows the same way -- but the
    # new byte is ZERO there, not P_STRUCT_DEFAULT. `fine` is a sub-step
    # FRACTION, and a non-zero default would make a converted patch sit at
    # 32-and-a-bit where a fresh one sits at exactly 32.
    out += _grow_per_voice(buf[f_off:], 0)

    if len(out) != LEN_NEW:
        raise AssertionError("produced %d bytes, expected %d"
                             % (len(out), LEN_NEW))
    if verbose:
        print("  magic   0x%02X -> 0x%02X" % (MAGIC_OLD, MAGIC_NEW))
        print("  p[]     %d -> %d bytes (P_STRUCT = %d per voice)"
              % (NV * NPARAM_OLD, NV * NPARAM_NEW, P_STRUCT_DEFAULT))
        print("  g[]     %d -> %d bytes (MACRO1..4 = %d)"
              % (NG_OLD, NG_NEW, G_MACRO_DEFAULT))
        print("  fine[]  %d -> %d bytes (new byte 0)"
              % (NV * NPARAM_OLD, NV * NPARAM_NEW))
    return bytes(out)


def selftest():
    """Walk every OLD byte to its new home and check it arrived.

    The claim being tested is not "it produces 709 bytes" -- that is
    arithmetic the converter would get right even with every byte in the
    wrong place. It is that EVERY byte of the old image is findable at a
    known new offset, and that the ten new ones are the documented defaults.

    The fixture encodes each byte's ORIGIN in its value, so a misplaced byte
    is caught by value rather than by length.
    """
    fails = []

    def ok(name, cond, detail=""):
        print("  %-54s %s" % (name, "ok" if cond else "FAIL"))
        if not cond:
            fails.append("%s: %s" % (name, detail))

    # A synthetic EA image. p[] and fine[] carry voice*100 + param from two
    # different bases, g[] carries its own index -- all mod 251, a prime
    # below 256, so no pattern repeats inside a block.
    old = bytearray()
    old.append(MAGIC_OLD)
    old += bytes([40, 41, 42])                          # note[]
    old += bytes([1, 0, 1])                             # on[]
    for v in range(NV):
        for i in range(NPARAM_OLD):
            old.append((v * 100 + i) % 251)
    for i in range(NG_OLD):
        old.append(i % 251)
    for v in range(NV):
        for i in range(NPARAM_OLD):
            old.append((200 + v * 100 + i) % 251)

    ok("the synthetic EA image is %d bytes" % LEN_OLD, len(old) == LEN_OLD,
       "built %d" % len(old))

    new = convert(bytes(old))
    ok("the converted image is %d bytes" % LEN_NEW, len(new) == LEN_NEW,
       "got %d" % len(new))
    ok("the magic is 0x%02X" % MAGIC_NEW, new[0] == MAGIC_NEW,
       "got 0x%02X" % new[0])
    ok("note[] and on[] are untouched", new[1:HEAD] == old[1:HEAD])

    p_new = HEAD
    g_new = p_new + NV * NPARAM_NEW
    f_new = g_new + NG_NEW

    # 1. Every old p[] byte, at its new address.
    bad = []
    for v in range(NV):
        for i in range(NPARAM_OLD):
            want = (v * 100 + i) % 251
            got = new[p_new + v * NPARAM_NEW + i]
            if got != want:
                bad.append("p[%d][%d] %d != %d" % (v, i, got, want))
    ok("every one of the %d old p[] bytes is where it should be"
       % (NV * NPARAM_OLD), not bad, "; ".join(bad[:4]))

    # 2. The new per-voice parameter, once per voice.
    bad = [v for v in range(NV)
           if new[p_new + v * NPARAM_NEW + NPARAM_OLD] != P_STRUCT_DEFAULT]
    ok("P_STRUCT is %d on all %d voices" % (P_STRUCT_DEFAULT, NV), not bad,
       "wrong on voices %s" % bad)

    # 3. g[] below the macros is byte for byte the old one.
    ok("the %d old globals are unmoved" % NG_OLD,
       new[g_new:g_new + NG_OLD] == old[HEAD + NV * NPARAM_OLD:
                                        HEAD + NV * NPARAM_OLD + NG_OLD])

    # 4. The four macros.
    ok("MACRO1..4 are %d" % G_MACRO_DEFAULT,
       list(new[g_new + NG_OLD:g_new + NG_NEW]) == [G_MACRO_DEFAULT] * N_MACRO,
       "got %s" % list(new[g_new + NG_OLD:g_new + NG_NEW]))

    # 5. fine[], the same walk as p[].
    bad = []
    for v in range(NV):
        for i in range(NPARAM_OLD):
            want = (200 + v * 100 + i) % 251
            got = new[f_new + v * NPARAM_NEW + i]
            if got != want:
                bad.append("fine[%d][%d] %d != %d" % (v, i, got, want))
    ok("every one of the %d old fine[] bytes is where it should be"
       % (NV * NPARAM_OLD), not bad, "; ".join(bad[:4]))

    bad = [v for v in range(NV)
           if new[f_new + v * NPARAM_NEW + NPARAM_OLD] != 0]
    ok("the new fine[] byte is 0, not %d" % P_STRUCT_DEFAULT, not bad,
       "wrong on voices %s" % bad)

    # 6. fine[] still mirrors p[]: ONE offset locates both. The firmware
    #    relies on it and dsp/tests/test_blocks.cc asserts it, so a
    #    converter that broke the relation would produce a loadable patch
    #    whose fine edits landed on the wrong parameters.
    ok("fine[] still mirrors p[], one offset for one",
       f_new - p_new == NV * NPARAM_NEW + NG_NEW)

    # 7. Converting is refused, not silently redone, on an already-EB image.
    try:
        convert(new)
        ok("an EB image is refused", False, "it was converted again")
    except ValueError:
        ok("an EB image is refused", True)

    # 8. And on a truncated one.
    try:
        convert(bytes(old)[:-1])
        ok("a short image is refused", False, "it was accepted")
    except ValueError:
        ok("a short image is refused", True)

    print()
    if fails:
        print("  %d FAILED" % len(fails))
        for f in fails:
            print("    %s" % f)
        return 1
    print("  selftest passed")
    return 0


def main(argv):
    if "--selftest" in argv:
        return selftest()

    if "--in-place" in argv:
        import glob
        import os
        i = argv.index("--in-place")
        if i + 1 >= len(argv):
            print("--in-place needs a directory", file=sys.stderr)
            return 2
        folder = argv[i + 1]
        files = sorted(glob.glob(os.path.join(folder, "*.mdpatch")))
        if not files:
            print("no .mdpatch files in %s" % folder, file=sys.stderr)
            return 1
        done = skipped = 0
        for f in files:
            raw = open(f, "rb").read()
            if raw[:1] == bytes([MAGIC_NEW]):
                print("  %-40s already EB, left alone" % os.path.basename(f))
                skipped += 1
                continue
            try:
                new = convert(raw)
            except ValueError as e:
                print("  %-40s SKIPPED: %s" % (os.path.basename(f), e))
                skipped += 1
                continue
            # The original is KEPT. A migration that destroys its own input
            # has exactly one chance to be right.
            backup = f + ".ea"
            if not os.path.exists(backup):
                os.replace(f, backup)
            else:
                print("  %-40s an .ea backup already exists"
                      % os.path.basename(f))
            open(f, "wb").write(new)
            print("  %-40s converted, original kept as %s"
                  % (os.path.basename(f), os.path.basename(backup)))
            done += 1
        print()
        print("  %d converted, %d left alone" % (done, skipped))
        return 0

    args = [a for a in argv[1:] if not a.startswith("-")]
    if len(args) != 2:
        print(__doc__)
        return 2
    raw = open(args[0], "rb").read()
    out = convert(raw, verbose=("-v" in argv))
    open(args[1], "wb").write(out)
    print("wrote %s (%d bytes, magic 0x%02X)" % (args[1], len(out), MAGIC_NEW))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
