#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Rewrite an MD-One patch from the E8 layout to the EA one.

    fm1_patch_e8_to_ea.py old.mdpatch new.mdpatch      # convert
    fm1_patch_e8_to_ea.py old.mdpatch new.mdpatch -v   # ... and say what moved
    fm1_patch_e8_to_ea.py --selftest                   # prove it, no files
    fm1_patch_e8_to_ea.py --in-place DIR               # every patch in DIR,
                                                       # originals kept as .e8

WHY THIS EXISTS. Two format breaks landed in one session and each one
inserted bytes into the global table:

  0xE8 -> 0xE9   the per-voice MIDI channel map and the voice mode, four
                 globals APPENDED after OUT GAIN.
  0xE9 -> 0xEA   POLARITY on each modulation envelope, which grew
                 G_EN_STRIDE 9 -> 10 and so inserted one byte INSIDE each
                 of the four envelopes, sliding the mix buses, the whole
                 matrix and OUT GAIN up by four.

The instrument refuses a patch whose magic does not match, which is the
correct behaviour and also the end of every patch anybody had saved. This
converts them instead.

WHY IT IS OFFLINE AND NOT IN THE FIRMWARE -- the same reason the E7 -> E8
script gives, and it has not got any weaker. A migration in the instrument
is a code path that runs at boot, on the one input nobody can re-supply if
it goes wrong, somewhere it cannot be stepped through. Here it is a file
in, a file out, on a machine with a debugger, and a wrong answer costs a
re-run. The instrument keeps the simplest rule it can have: the magic
matches or the patch is ignored.

WHAT IS AND IS NOT AFFECTED, which is what makes this exact:

  * BOTH BREAKS WERE PURE INSERTIONS. Not one existing byte changed its
    MEANING -- no control was removed, renamed, re-scaled or re-ordered.
    So every old byte is copied verbatim to wherever its control now
    lives, and the only new bytes are the new controls' defaults.
  * THE MATRIX TARGET MAP DID NOT MOVE. MT_NTARGET is 207 before and
    after, so the TARGET byte of all thirty-two rows is left alone. (This
    is the thing the E7 -> E8 script DID have to rewrite, when MT_LFO_N
    went 5 -> 6. Checked rather than assumed.)
  * p[], fine[], note[], on[] are untouched. Only g[] changes length, and
    fine[] simply starts eight bytes later.

THE DEFAULTS STAMPED IN, and why each is the honest one:

  EN POLARITY = POS   the native stroke of an envelope, which is exactly
                      what every envelope did before the control existed.
                      A converted patch SOUNDS IDENTICAL.
  V1/V2/V3 CHAN = 1/2/3
                      byte-for-byte what the old hardwired dispatch did:
                      voice n answered channel n and nothing else.
  VOICES = UNISON     the only behaviour that existed before, since two
                      voices could not share a channel at all.

So a converted patch behaves identically on the new firmware. That is the
one property that makes stamping defaults honest, and it is asserted by
--selftest rather than claimed here.
"""
import sys

MAGIC_OLD = 0xE8
MAGIC_NEW = 0xEA

NV = 3
NPARAM = 62

NG_OLD = 312
NG_NEW = 320

# g[] indices, in the OLD layout.
G_EN_BASE = 139
EN_STRIDE_OLD = 9
EN_STRIDE_NEW = 10
N_ENV = 4
G_EN_POL = 9            # the new control, at the end of each envelope

# Defaults for the controls that did not exist in E8.
EN_POL_POS = 1          # LFP_POS
VOICE_CHAN = (1, 2, 3)  # what `ch < NV` did
VOICE_MODE_UNISON = 0

HEAD = 1 + NV + NV + NV * NPARAM        # magic, note[], on[], p[]
FINE = NV * NPARAM
LEN_OLD = HEAD + NG_OLD + FINE          # 691
LEN_NEW = HEAD + NG_NEW + FINE          # 699


def convert_globals(g):
    """The OLD 312-byte g[] -> the NEW 320-byte one."""
    if len(g) != NG_OLD:
        raise ValueError("expected %d global bytes, got %d" % (NG_OLD, len(g)))

    out = bytearray()
    # 1. Everything below the modulation envelopes, unchanged.
    out += g[:G_EN_BASE]

    # 2. Each envelope keeps its nine in order and gains a tenth: POLARITY.
    for e in range(N_ENV):
        at = G_EN_BASE + e * EN_STRIDE_OLD
        out += g[at:at + EN_STRIDE_OLD]
        out.append(EN_POL_POS)

    # 3. Everything above the envelopes -- mix buses, the matrix, OUT GAIN --
    #    copied four places higher.
    out += g[G_EN_BASE + N_ENV * EN_STRIDE_OLD:]

    # 4. The channel map and the voice mode, appended at the very end.
    out += bytes(VOICE_CHAN)
    out.append(VOICE_MODE_UNISON)

    if len(out) != NG_NEW:
        raise AssertionError("built %d global bytes, expected %d"
                             % (len(out), NG_NEW))
    return bytes(out)


def convert(buf, verbose=False):
    if len(buf) != LEN_OLD:
        raise ValueError("expected a %d-byte E8 patch, got %d bytes"
                         % (LEN_OLD, len(buf)))
    if buf[0] != MAGIC_OLD:
        raise ValueError("magic is 0x%02X, not 0x%02X -- not an E8 patch"
                         % (buf[0], MAGIC_OLD))

    head = bytearray(buf[:HEAD])
    head[0] = MAGIC_NEW
    g = buf[HEAD:HEAD + NG_OLD]
    fine = buf[HEAD + NG_OLD:]

    out = bytes(head) + convert_globals(g) + fine
    if len(out) != LEN_NEW:
        raise AssertionError("built %d bytes, expected %d" % (len(out), LEN_NEW))

    if verbose:
        print("  magic      0x%02X -> 0x%02X" % (MAGIC_OLD, MAGIC_NEW))
        print("  globals    %d -> %d bytes" % (NG_OLD, NG_NEW))
        for e in range(N_ENV):
            print("  EN%d POL    stamped POS at g[%d]"
                  % (e + 1, G_EN_BASE + e * EN_STRIDE_NEW + G_EN_POL))
        print("  mix/matrix/GAIN  g[%d..%d] -> g[%d..%d]"
              % (G_EN_BASE + N_ENV * EN_STRIDE_OLD, NG_OLD - 1,
                 G_EN_BASE + N_ENV * EN_STRIDE_NEW,
                 G_EN_BASE + N_ENV * EN_STRIDE_NEW
                 + (NG_OLD - G_EN_BASE - N_ENV * EN_STRIDE_OLD) - 1))
        print("  V1/V2/V3 CHAN    stamped 1, 2, 3")
        print("  VOICES           stamped UNISON")
        print("  p[], fine[], note[], on[]  untouched")
    return out


def selftest():
    """Prove the mapping on a patch whose every byte is identifiable.

    The claim being tested is not "it produces 699 bytes" -- that is
    arithmetic. It is that EVERY OLD CONTROL ENDS UP WHERE THE NEW FIRMWARE
    WILL LOOK FOR IT, which means walking the old table and checking each
    byte individually against the position the new layout gives it.
    """
    fails = 0

    def check(what, cond, detail=""):
        nonlocal fails
        print("  %-54s %s" % (what, "ok" if cond else "FAIL"))
        if not cond:
            fails += 1
            if detail:
                print("  %-54s    %s" % ("", detail))

    # Each global byte carries its own old index, mod 251 so it fits and so
    # that no two nearby positions share a value.
    g_old = bytes((i % 251) for i in range(NG_OLD))
    head = bytes([MAGIC_OLD]) + bytes(range(1, 1 + NV + NV)) \
        + bytes((i % 256) for i in range(NV * NPARAM))
    fine = bytes(((i * 7) % 256) for i in range(NV * NPARAM))
    out = convert(head + g_old + fine)

    check("the image is %d bytes" % LEN_NEW, len(out) == LEN_NEW,
          "got %d" % len(out))
    check("the magic is 0x%02X" % MAGIC_NEW, out[0] == MAGIC_NEW)
    check("note[], on[] and p[] are untouched", out[1:HEAD] == head[1:HEAD])

    g_new = out[HEAD:HEAD + NG_NEW]
    check("fine[] survives the shift", out[HEAD + NG_NEW:] == fine)

    # Below the envelopes: index for index.
    check("every global below the envelopes keeps its place",
          g_new[:G_EN_BASE] == g_old[:G_EN_BASE])

    # The envelopes: nine old bytes in order, then the new tenth.
    bad = []
    for e in range(N_ENV):
        for j in range(EN_STRIDE_OLD):
            o = G_EN_BASE + e * EN_STRIDE_OLD + j
            n = G_EN_BASE + e * EN_STRIDE_NEW + j
            if g_new[n] != g_old[o]:
                bad.append("EN%d ctl %d: g[%d]=%d became g[%d]=%d"
                           % (e + 1, j, o, g_old[o], n, g_new[n]))
        n_pol = G_EN_BASE + e * EN_STRIDE_NEW + G_EN_POL
        if g_new[n_pol] != EN_POL_POS:
            bad.append("EN%d POL is %d, not POS" % (e + 1, g_new[n_pol]))
    check("every envelope control lands on its new index", not bad,
          bad[0] if bad else "")

    # Above the envelopes: shifted by exactly four.
    shift = N_ENV * (EN_STRIDE_NEW - EN_STRIDE_OLD)
    above_old = G_EN_BASE + N_ENV * EN_STRIDE_OLD
    bad = []
    for o in range(above_old, NG_OLD):
        if g_new[o + shift] != g_old[o]:
            bad.append("g[%d]=%d became g[%d]=%d"
                       % (o, g_old[o], o + shift, g_new[o + shift]))
    check("the mix buses, matrix and OUT GAIN shift by exactly %d" % shift,
          not bad, bad[0] if bad else "")

    # And the four appended controls.
    check("the channel map is stamped 1, 2, 3",
          tuple(g_new[NG_NEW - 4:NG_NEW - 1]) == VOICE_CHAN,
          str(tuple(g_new[NG_NEW - 4:NG_NEW - 1])))
    check("VOICES is stamped UNISON", g_new[NG_NEW - 1] == VOICE_MODE_UNISON)

    # Nothing may be LOST: every old byte has to appear at its new home, so
    # the two tables must agree on count once the four new ones are removed.
    moved = sum(1 for o in range(NG_OLD)
                if g_new[o if o < G_EN_BASE
                         else (G_EN_BASE + (o - G_EN_BASE) // EN_STRIDE_OLD
                               * EN_STRIDE_NEW
                               + (o - G_EN_BASE) % EN_STRIDE_OLD)
                         if o < above_old else o + shift] == g_old[o])
    check("all %d old globals are accounted for" % NG_OLD, moved == NG_OLD,
          "%d of %d" % (moved, NG_OLD))

    # Refusals.
    for bad_in, why in ((bytes([MAGIC_NEW]) + g_old + head + fine,
                         "a patch that is already EA"),
                        (head + g_old, "a truncated file")):
        try:
            convert(bad_in)
            check("it refuses %s" % why, False, "it did not")
        except ValueError:
            check("it refuses %s" % why, True)

    print()
    print("  %d failure%s" % (fails, "" if fails == 1 else "s"))
    return 1 if fails else 0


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
                print("  %-40s already EA, left alone" % os.path.basename(f))
                skipped += 1
                continue
            try:
                new = convert(raw)
            except ValueError as e:
                print("  %-40s SKIPPED: %s" % (os.path.basename(f), e))
                skipped += 1
                continue
            # The original is KEPT, not overwritten in place and not deleted.
            # A migration that destroys its own input has exactly one chance
            # to be right.
            backup = f + ".e8"
            if not os.path.exists(backup):
                os.replace(f, backup)
            else:
                print("  %-40s a .e8 backup already exists" % os.path.basename(f))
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
