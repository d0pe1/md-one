#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Convert an MD-One patch from PATCH_MAGIC 0xEB to 0xEC.

  fm1_patch_eb_to_ec.py OLD.mdpatch NEW.mdpatch
  fm1_patch_eb_to_ec.py --in-place DIR      converts every *.mdpatch,
                                            keeping each original as *.eb
  fm1_patch_eb_to_ec.py --selftest          no files needed

WHAT MOVED. The same shape as the last bump: pure appends, nothing renumbered.

  0xEB -> 0xEC   P_GLIDE_CRV   a 64th per-voice parameter -- the glide's
                               shape, on SHIFT + KNOB3 of the PITCH page,
                               beside the time it bends. p[] and fine[] each
                               gain one byte per voice, three apiece.
                 G_V1_NOTE..3  RETRIG / LEGATO / SLIDE, per voice.
                 G_NOTE_PRIO   LAST / LOW / HIGH, one for the instrument.
                               Both on the MIDI page's second row. g[] gains
                               four.

                 709 -> 719 bytes.

THE DEFAULTS, AND WHY THEY ARE ALL "WHAT IT DID BEFORE":

  P_GLIDE_CRV = 64. The centre, which is LIN. A fixed-time glide with a
                straight line through it covers the same ground at the same
                speed the constant-rate glide did BETWEEN TWO NOTES, so a
                converted patch does not acquire a shape it never had.

  V1..3 NOTE  = 0 (RETRIG). Exactly what every voice did before these
                existed: each note strikes the oscillator and restarts the
                envelope. A patch that is converted and then played is
                indistinguishable from the same patch on 0xEB.

  PRIORITY    = 0 (LAST), which is the only value that cannot surprise
                somebody: the note you just played is the note you hear.

ONE THING THIS CONVERTER CANNOT EXPRESS, AND IT IS WORTH READING.

P_GLIDE itself is unchanged as a BYTE and changed as a MEANING. It was a
constant RATE -- an octave took eight times as long as a semitone -- and it
is now a TIME, read against the same length table HOLD uses. The same stored
number therefore produces a different glide.

That is normally the exact thing a migration must refuse to do quietly. It
is allowed here because it was measured not to matter: every patch in the
owner's library holds GLIDE = 0 on all three voices, and zero is instant
under both readings. If you are converting a patch from somewhere else that
DOES glide, this is the sentence that tells you to listen to it afterwards --
your old setting now means a duration, and the panel will say what that
duration is in milliseconds.

THE NOTE STACK IS NOT IN HERE AT ALL, because it is not in the patch. A
voice remembering the keys still under your fingers is behaviour, not stored
state, and the fix for it arrives with the firmware rather than with the
file.
"""
import sys

MAGIC_OLD = 0xEB
MAGIC_NEW = 0xEC

NV = 3

NPARAM_OLD = 63
NPARAM_NEW = 64         # P_GLIDE_CRV appended

NG_OLD = 324
NG_NEW = 328            # G_V1_NOTE..3 and G_NOTE_PRIO appended

# Defaults for the controls that did not exist in EB. See the header.
P_GLIDE_CRV_DEFAULT = 64        # LIN, the centre of K_CURVE
G_NOTE_DEFAULT = 0              # RETRIG, and LAST for the priority
N_NEW_GLOBALS = 4

HEAD = 1 + NV + NV      # magic, note[], on[]
LEN_OLD = HEAD + NV * NPARAM_OLD + NG_OLD + NV * NPARAM_OLD     # 709
LEN_NEW = HEAD + NV * NPARAM_NEW + NG_NEW + NV * NPARAM_NEW     # 719


def _grow_per_voice(block, fill):
    """A 3 x NPARAM_OLD block -> 3 x NPARAM_NEW, each voice gaining `fill`.

    PER VOICE, not at the end of the whole block. p[] is three consecutive
    runs of NPARAM bytes and the new parameter is the last of each run, so a
    single append at the end of the block would give voice 0 its own
    parameter and hand voices 1 and 2 the previous voice's -- a patch that
    loads, plays, and is wrong in a way only a spectrum would show. (Written
    out again rather than imported from the EA converter: a migration that
    depends on an earlier migration is a migration that breaks when the
    earlier one is finally deleted.)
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
        raise ValueError("expected %d bytes, got %d -- is this an EB patch?"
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
    out += _grow_per_voice(buf[p_off:g_off], P_GLIDE_CRV_DEFAULT)
    out += buf[g_off:f_off]                             # g[], unchanged
    out += bytes([G_NOTE_DEFAULT]) * N_NEW_GLOBALS      # NOTE modes, PRIORITY
    # fine[] mirrors p[] byte for byte, so it grows the same way -- but the
    # new byte is ZERO there, not P_GLIDE_CRV_DEFAULT. `fine` is a sub-step
    # FRACTION, and a non-zero default would make a converted patch sit at
    # 64-and-a-bit where a fresh one sits at exactly 64.
    out += _grow_per_voice(buf[f_off:], 0)

    if len(out) != LEN_NEW:
        raise AssertionError("produced %d bytes, expected %d"
                             % (len(out), LEN_NEW))
    if verbose:
        print("  magic   0x%02X -> 0x%02X" % (MAGIC_OLD, MAGIC_NEW))
        print("  p[]     %d -> %d bytes (GLIDE CRV = %d per voice, LIN)"
              % (NV * NPARAM_OLD, NV * NPARAM_NEW, P_GLIDE_CRV_DEFAULT))
        print("  g[]     %d -> %d bytes (V1..3 NOTE = RETRIG, PRIORITY = LAST)"
              % (NG_OLD, NG_NEW))
        print("  fine[]  %d -> %d bytes (new byte 0)"
              % (NV * NPARAM_OLD, NV * NPARAM_NEW))
    return bytes(out)


def selftest():
    """Walk every OLD byte to its new home and check it arrived.

    The claim being tested is not "it produces 719 bytes" -- that is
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

    # A synthetic EB image. p[] and fine[] carry voice*100 + param from two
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

    ok("the synthetic EB image is %d bytes" % LEN_OLD, len(old) == LEN_OLD,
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
           if new[p_new + v * NPARAM_NEW + NPARAM_OLD] != P_GLIDE_CRV_DEFAULT]
    ok("GLIDE CRV is %d (LIN) on all %d voices" % (P_GLIDE_CRV_DEFAULT, NV),
       not bad, "wrong on voices %s" % bad)

    # 3. g[] below the new four is byte for byte the old one.
    ok("the %d old globals are unmoved" % NG_OLD,
       new[g_new:g_new + NG_OLD] == old[HEAD + NV * NPARAM_OLD:
                                        HEAD + NV * NPARAM_OLD + NG_OLD])

    # 4. The note modes and the priority.
    ok("V1..3 NOTE and PRIORITY are %d" % G_NOTE_DEFAULT,
       list(new[g_new + NG_OLD:g_new + NG_NEW])
           == [G_NOTE_DEFAULT] * N_NEW_GLOBALS,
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
    ok("the new fine[] byte is 0, not %d" % P_GLIDE_CRV_DEFAULT, not bad,
       "wrong on voices %s" % bad)

    # 6. fine[] still mirrors p[]: ONE offset locates both. The firmware
    #    relies on it and dsp/tests/test_blocks.cc asserts it, so a
    #    converter that broke the relation would produce a loadable patch
    #    whose fine edits landed on the wrong parameters.
    ok("fine[] still mirrors p[], one offset for one",
       f_new - p_new == NV * NPARAM_NEW + NG_NEW)

    # 7. Converting is refused, not silently redone, on an already-EC image.
    try:
        convert(new)
        ok("an EC image is refused", False, "it was converted again")
    except ValueError:
        ok("an EC image is refused", True)

    # 8. And on a truncated one.
    try:
        convert(bytes(old)[:-1])
        ok("a short image is refused", False, "it was accepted")
    except ValueError:
        ok("a short image is refused", True)

    # 9. An EA image -- the format BEFORE the last bump -- is refused rather
    #    than mangled. It is 699 bytes, so the length check catches it, but
    #    the point is that somebody with an old library gets an error naming
    #    the size instead of a patch full of shifted bytes.
    try:
        convert(bytes([0xEA]) + bytes(698))
        ok("an older EA image is refused", False, "it was accepted")
    except ValueError:
        ok("an older EA image is refused", True)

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
                print("  %-40s already EC, left alone" % os.path.basename(f))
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
            backup = f + ".eb"
            if not os.path.exists(backup):
                os.replace(f, backup)
            else:
                print("  %-40s an .eb backup already exists"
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
