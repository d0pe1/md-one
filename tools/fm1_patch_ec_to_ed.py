#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Convert an MD-One patch from PATCH_MAGIC 0xEC to 0xED.

  fm1_patch_ec_to_ed.py OLD.mdpatch NEW.mdpatch
  fm1_patch_ec_to_ed.py --in-place DIR      converts every *.mdpatch,
                                            keeping each original as *.ec
  fm1_patch_ec_to_ed.py --selftest          no files needed

WHAT MOVED -- AND THIS TIME SOMETHING DID.

  0xEC -> 0xED   G_LFOn_SYNC   a tenth control on each LFO: OFF, or a
                               subdivision of the MIDI clock, on SHIFT +
                               KNOB1 over the RATE it overrides.

                 719 -> 723 bytes.

THE LAST THREE CONVERTERS WERE THREE COPIES AND A MAGIC BYTE. This one is
not, and the difference is the whole reason to read this file.

G_LFO_STRIDE grew from 9 to 10. g[] is stored FLAT BY INDEX, so the four new
bytes do not land at the end -- they land one per LFO, INSIDE the array, and
every global above the LFO block slides up by four:

    0..102     unchanged          MASTER, SPREAD, HAAS, the four FX channels
    103..138   -> 103..142        the four LFOs, 9 controls each -> 10
    139..327   -> 143..331        mod envelopes, mix buses, the matrix,
                                  OUT GAIN, the channel map, the macros,
                                  the note modes and PRIORITY

So a byte copied to the wrong side of index 139 does not produce a patch
that fails to load. It produces one that loads, plays, and has somebody's
reverb decay sitting in their LFO's slew. That is why the selftest below
walks EVERY old byte to its new home by index rather than spot-checking a
few, and why it carries a test that the test itself can tell an append from
an insertion.

NOTHING ON THE WIRE MOVED. A host addresses a control as (block, instance,
control), and the LFO block simply has one more control than it did -- every
index ever issued still means what it meant. It is only the stored image
that reshuffles. CC maps and automation lanes are fine.

THE DEFAULT IS OFF, on all four, and that is the compatibility decision: an
LFO with SYNC = 0 runs at RATE exactly as it always has, so a converted
patch is indistinguishable from the same patch on 0xEC. Nothing acquires a
tempo lock it was never given.

p[] AND fine[] ARE UNTOUCHED. No voice parameter changed, so the per-voice
blocks are copied whole -- which is why there is no _grow_per_voice here,
and why its absence is deliberate rather than an oversight.
"""
import sys

MAGIC_OLD = 0xEC
MAGIC_NEW = 0xED

NV = 3
NPARAM = 64             # unchanged: no voice parameter moved

NG_OLD = 328
NG_NEW = 332            # four LFO SYNC bytes, inserted and not appended

# The LFO block, in OLD coordinates: G_LFO_BASE and G_LFO_STRIDE from
# dsp/engine/fm1_params.h as they stood at 0xEC.
LFO_BASE = 103
LFO_STRIDE_OLD = 9
LFO_STRIDE_NEW = 10
NLFO = 4
LFO_END_OLD = LFO_BASE + NLFO * LFO_STRIDE_OLD          # 139
LFO_END_NEW = LFO_BASE + NLFO * LFO_STRIDE_NEW          # 143

G_LFO_SYNC_DEFAULT = 0          # OFF: the LFO keeps running at RATE

HEAD = 1 + NV + NV      # magic, note[], on[]
LEN_OLD = HEAD + NV * NPARAM + NG_OLD + NV * NPARAM     # 719
LEN_NEW = HEAD + NV * NPARAM + NG_NEW + NV * NPARAM     # 723


def _grow_globals(g):
    """g[] of NG_OLD bytes -> NG_NEW, each LFO gaining a SYNC byte.

    PER LFO, INSIDE THE ARRAY. Appending four bytes at the end of g[] would
    produce a file of exactly the right length whose every global above 139
    is off by four -- the failure this whole converter exists to avoid, and
    one that no length check can catch.
    """
    if len(g) != NG_OLD:
        raise ValueError("expected %d global bytes, got %d" % (NG_OLD, len(g)))
    out = bytearray()
    out += g[:LFO_BASE]                                 # everything below
    for n in range(NLFO):
        lo = LFO_BASE + n * LFO_STRIDE_OLD
        out += g[lo:lo + LFO_STRIDE_OLD]                # the nine it had
        out.append(G_LFO_SYNC_DEFAULT)                  # SYNC = OFF
    out += g[LFO_END_OLD:]                              # everything above
    if len(out) != NG_NEW:
        raise AssertionError("globals came to %d, expected %d"
                             % (len(out), NG_NEW))
    return bytes(out)


def convert(buf, verbose=False):
    if len(buf) != LEN_OLD:
        raise ValueError("expected %d bytes, got %d -- is this an EC patch?"
                         % (LEN_OLD, len(buf)))
    if buf[0] != MAGIC_OLD:
        raise ValueError("first byte is 0x%02X, not PATCH_MAGIC 0x%02X"
                         % (buf[0], MAGIC_OLD))

    p_off = HEAD
    g_off = p_off + NV * NPARAM
    f_off = g_off + NG_OLD

    out = bytearray()
    out.append(MAGIC_NEW)
    out += buf[1:HEAD]                                  # note[], on[]
    out += buf[p_off:g_off]                             # p[], untouched
    out += _grow_globals(buf[g_off:f_off])
    out += buf[f_off:]                                  # fine[], untouched

    if len(out) != LEN_NEW:
        raise AssertionError("produced %d bytes, expected %d"
                             % (len(out), LEN_NEW))
    if verbose:
        print("  magic   0x%02X -> 0x%02X" % (MAGIC_OLD, MAGIC_NEW))
        print("  p[]     %d bytes, unchanged" % (NV * NPARAM))
        print("  g[]     %d -> %d bytes (LFO stride %d -> %d, SYNC = OFF;"
              " globals %d.. moved up by %d)"
              % (NG_OLD, NG_NEW, LFO_STRIDE_OLD, LFO_STRIDE_NEW,
                 LFO_END_OLD, NLFO))
        print("  fine[]  %d bytes, unchanged" % (NV * NPARAM))
    return bytes(out)


def selftest():
    """Walk every OLD byte to its new home and check it arrived.

    BY INDEX, NOT BY SPOT CHECK. An insertion in the middle of g[] can only
    go wrong by misalignment, and misalignment is exactly what a handful of
    sampled bytes fails to notice.
    """
    fails = []

    def ok(name, cond, detail=""):
        print("  [%s] %s" % ("ok" if cond else "FAIL", name))
        if not cond:
            if detail:
                print("         " + detail)
            fails.append(name)

    # A patch whose every byte is its own index mod 251 -- distinct enough
    # that a byte landing one slot over is visible, and prime so the
    # pattern cannot line up with any stride in the file.
    src = bytearray(LEN_OLD)
    src[0] = MAGIC_OLD
    for i in range(1, LEN_OLD):
        src[i] = i % 251
    out = convert(bytes(src))

    ok("length 719 -> 723", len(out) == LEN_NEW, "got %d" % len(out))
    ok("magic is 0xED", out[0] == MAGIC_NEW)
    ok("note[] and on[] are carried", out[1:HEAD] == src[1:HEAD])

    p_off = HEAD
    g_off = p_off + NV * NPARAM
    f_old = g_off + NG_OLD
    f_new = g_off + NG_NEW

    ok("p[] is byte-for-byte", out[p_off:g_off] == src[p_off:g_off])
    ok("fine[] is byte-for-byte", out[f_new:] == src[f_old:])

    g_old = src[g_off:f_old]
    g_new = out[g_off:f_new]

    ok("globals below the LFOs did not move",
       g_new[:LFO_BASE] == g_old[:LFO_BASE])

    moved = True
    for n in range(NLFO):
        for j in range(LFO_STRIDE_OLD):
            a = g_old[LFO_BASE + n * LFO_STRIDE_OLD + j]
            b = g_new[LFO_BASE + n * LFO_STRIDE_NEW + j]
            if a != b:
                moved = False
                print("         LFO%d control %d: %d -> %d" % (n, j, a, b))
    ok("every LFO control landed on its new stride", moved)

    ok("all four SYNC bytes default to OFF",
       all(g_new[LFO_BASE + n * LFO_STRIDE_NEW + 9] == 0 for n in range(NLFO)),
       "a converted patch would acquire a tempo lock nobody set")

    ok("every global above the LFOs moved up by exactly four",
       all(g_new[LFO_END_NEW + k] == g_old[LFO_END_OLD + k]
           for k in range(NG_OLD - LFO_END_OLD)),
       "OUT GAIN, the matrix or the mix buses are reading a neighbour")

    # THE NEGATIVE CONTROL. The failure with the right length and the wrong
    # contents is four bytes APPENDED rather than inserted. If that does not
    # differ from what we produced, every assertion above is passing on a
    # converter that would silently shift 189 globals.
    ok("the selftest can tell an append from an insertion",
       bytes(g_old) + bytes(4) != bytes(g_new),
       "this selftest would pass on a converter that appends")

    try:
        convert(bytes(src)[:-1])
        ok("a short file is refused", False)
    except ValueError:
        ok("a short file is refused", True)

    try:
        bad = bytearray(src)
        bad[0] = 0xEB
        convert(bytes(bad))
        ok("a patch with the wrong magic is refused", False)
    except ValueError:
        ok("a patch with the wrong magic is refused", True)

    print("\n%d failures" % len(fails))
    return 1 if fails else 0


def main(argv):
    if "--selftest" in argv:
        return selftest()

    if "--in-place" in argv:
        import os
        i = argv.index("--in-place")
        if i + 1 >= len(argv):
            print("--in-place needs a directory", file=sys.stderr)
            return 2
        d = argv[i + 1]
        n = 0
        for name in sorted(os.listdir(d)):
            if not name.endswith(".mdpatch"):
                continue
            path = os.path.join(d, name)
            with open(path, "rb") as f:
                buf = f.read()
            if not buf or buf[0] != MAGIC_OLD:
                print("  skip %s (magic 0x%02X)" % (name, buf[0] if buf else 0))
                continue
            out = convert(buf)
            # The original is KEPT, under a new extension, BEFORE the new
            # one is written. A converter that destroys its input is one
            # power cut away from being why somebody lost a library.
            os.replace(path, path[:-len(".mdpatch")] + ".ec")
            with open(path, "wb") as f:
                f.write(out)
            print("  %s converted (original kept as %s.ec)"
                  % (name, name[:-len(".mdpatch")]))
            n += 1
        print("%d patch(es) converted" % n)
        return 0

    args = [a for a in argv[1:] if not a.startswith("-")]
    if len(args) != 2:
        print(__doc__)
        return 2
    with open(args[0], "rb") as f:
        buf = f.read()
    out = convert(buf, verbose=True)
    with open(args[1], "wb") as f:
        f.write(out)
    print("wrote %s (%d bytes)" % (args[1], len(out)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
