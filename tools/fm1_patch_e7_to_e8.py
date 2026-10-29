#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Rewrite an MD-One patch from the E7 layout to the E8 one.

    fm1_patch_e7_to_e8.py old.syx new.syx      # convert
    fm1_patch_e7_to_e8.py old.syx new.syx -v   # ... and print what moved
    fm1_patch_e7_to_e8.py --selftest           # prove the mapping, no files

WHY THIS EXISTS. The LFOs took a ninth control -- SLEW -- and the ninth one
sits INSIDE the per-LFO stride, so `G_LFO_STRIDE` went 8 to 9. That inserts
four bytes into the middle of the global table and slides the four modulation
envelopes, the four mix buses, all thirty-two matrix rows and OUT GAIN up by
four places. `PATCH_MAGIC` moved from 0xE7 to 0xE8 and the instrument now
refuses an E7 image on sight, which is the correct behaviour and also the end
of every patch anybody has saved.

WHY IT IS OFFLINE AND NOT IN THE FIRMWARE. A migration in the instrument is a
code path that runs at boot, on the one input nobody can re-supply if it goes
wrong, in a place where it cannot be stepped through. Here it is a file in,
a file out, on a machine with a debugger, and a wrong answer costs a re-run.
The instrument keeps the simplest possible rule -- the magic matches or the
patch is ignored -- and gains no new way to fail.

WHAT CHANGES, exactly, and nothing else changes:

  1. magic         0xE7 -> 0xE8.
  2. g[103..134]   the four LFOs, EIGHT bytes each. Each keeps its eight in
                   order and gains a ninth at its end: SLEW, stamped at its
                   default of 127. 127 is FULL slew -- a ramp across the whole
                   cycle, which is precisely what LFO_SMOOTH did before the
                   control existed -- so a converted patch SOUNDS IDENTICAL.
                   That is the one property that makes a default honest here.
  3. g[135..307]   everything above the LFOs, copied four places higher.
  4. the matrix TARGET byte of all thirty-two rows, because MT_LFO_N went
     5 -> 6 and the modulator half of the target map moved under it:

         t  <  140   voices, ALL, FX, MIX, the three globals.  UNCHANGED.
         140..159    an LFO target. inst = (t-140)//5, sub = (t-140)%5, and
                     the new byte is 140 + inst*6 + sub -- so LFO1's five do
                     not move, LFO2's shift one, LFO3's two, LFO4's three.
         160..202    the envelope and VCA runs, +4.
         203+        was already past MT_NTARGET in the old map, i.e. a byte
                     no firmware could route. Set to 0 (unrouted) and
                     reported, rather than mapped to something plausible.

  The SOURCE, CURVE and AMOUNT bytes of every row are untouched: none of
  those enumerations moved.

The voice half of the patch -- note[], on[], p[] and fine[] -- is copied
byte for byte. Nothing in a voice changed.

NOTHING IS REINTERPRETED. No range moved, no default was re-dialled, no byte
means something new. This is a pure insertion, which is the only kind of
format change a converter can honour faithfully -- and the reason the E6->E7
bump that this one also carries is NOT offered here: that one DID change what
bytes meant (see the note on PATCH_MAGIC in firmware/src/drone.c), and a
converter that silently restored rows which were pointing at the wrong
parameter would be worse than refusing them.

The offsets below are the only thing in this file that has to agree with the
firmware. They are checked against the device by `fm1_bridge.py info`, which
reports voices, NPARAM, NGPARAM and sizeof(patch_t) from the firmware itself;
--selftest checks the arithmetic.
"""

import argparse
import sys

# --- the two layouts -------------------------------------------------------
# patch_t in firmware/firmware/src/drone.c:
#   magic, note[NV], on[NV], p[NV][NPARAM], g[NGPARAM], fine[NV][NPARAM]
NV = 3
NPARAM = 62

OLD_MAGIC, NEW_MAGIC = 0xE7, 0xE8
OLD_NG, NEW_NG = 308, 312

G_OFF = 1 + NV + NV + NV * NPARAM           # 193: where g[] starts
OLD_SIZE = G_OFF + OLD_NG + NV * NPARAM     # 687
NEW_SIZE = G_OFF + NEW_NG + NV * NPARAM     # 691

# The LFO block, and what it grew.
G_LFO_BASE = 103
OLD_LFO_STRIDE, NEW_LFO_STRIDE = 8, 9
NLFO = 4
G_LFO_SLEW = 8                              # the appended offset
SLEW_DEFAULT = 127                          # FULL: today's LFO_SMOOTH exactly

# The matrix, in the NEW table. 32 rows of SRC, TGT, CRV, AMT.
NEW_MD_BASE = 183
MD_STRIDE, MD_TGT, MD_SLOTS = 4, 1, 32

# The modulator half of the target map, before and after.
MT_LBASE = 140                              # unchanged: the LFOs are first
OLD_MT_LFO_N, NEW_MT_LFO_N = 5, 6
OLD_MT_EBASE = MT_LBASE + NLFO * OLD_MT_LFO_N       # 160
OLD_MT_NTARGET = 203


def remap_target(t):
    """An E7 TARGET byte -> its E8 spelling. Returns (byte, note-or-None)."""
    if t < MT_LBASE:
        return t, None                      # voices, ALL, FX, MIX, globals
    if t < OLD_MT_EBASE:                    # inside the four LFO runs
        inst, sub = divmod(t - MT_LBASE, OLD_MT_LFO_N)
        return MT_LBASE + inst * NEW_MT_LFO_N + sub, None
    if t < OLD_MT_NTARGET:                  # the envelope and VCA runs
        return t + 4, None
    return 0, "target %d was past the end of the E7 map: unrouted" % t


def convert(old, verbose=False, out=sys.stdout):
    """E7 bytes -> E8 bytes. Raises ValueError on anything unexpected."""
    if len(old) != OLD_SIZE:
        raise ValueError("expected %d bytes (an E7 patch), got %d"
                         % (OLD_SIZE, len(old)))
    if old[0] != OLD_MAGIC:
        raise ValueError("first byte is 0x%02X, not PATCH_MAGIC 0x%02X"
                         % (old[0], OLD_MAGIC))

    head = old[:G_OFF]                              # magic, note, on, p
    g = bytearray(old[G_OFF:G_OFF + OLD_NG])
    tail = old[G_OFF + OLD_NG:]                     # fine[]

    # 2 + 3: widen the LFO block, then carry everything above it up by four.
    ng = bytearray(g[:G_LFO_BASE])
    for n in range(NLFO):
        lo = G_LFO_BASE + n * OLD_LFO_STRIDE
        ng += g[lo:lo + OLD_LFO_STRIDE]
        ng.append(SLEW_DEFAULT)
    ng += g[G_LFO_BASE + NLFO * OLD_LFO_STRIDE:]
    if len(ng) != NEW_NG:
        raise ValueError("internal: global table came out %d, want %d"
                         % (len(ng), NEW_NG))

    # 4: the matrix targets.
    notes, moved = [], 0
    for s in range(MD_SLOTS):
        i = NEW_MD_BASE + s * MD_STRIDE + MD_TGT
        was = ng[i]
        now, note = remap_target(was)
        ng[i] = now
        if note:
            notes.append("  row %-2d  %s" % (s + 1, note))
        elif now != was and was:
            moved += 1
            if verbose:
                notes.append("  row %-2d  target %d -> %d" % (s + 1, was, now))

    new = bytearray()
    new += head
    new[0] = NEW_MAGIC
    new += ng
    new += tail
    if len(new) != NEW_SIZE:
        raise ValueError("internal: image came out %d, want %d"
                         % (len(new), NEW_SIZE))

    if verbose:
        print("  magic 0x%02X -> 0x%02X, %d -> %d bytes"
              % (OLD_MAGIC, NEW_MAGIC, OLD_SIZE, NEW_SIZE), file=out)
        for n in range(NLFO):
            print("  LFO%d: g[%d..%d] -> g[%d..%d], SLEW %d appended at g[%d]"
                  % (n + 1,
                     G_OFF + G_LFO_BASE + n * OLD_LFO_STRIDE,
                     G_OFF + G_LFO_BASE + n * OLD_LFO_STRIDE + 7,
                     G_OFF + G_LFO_BASE + n * NEW_LFO_STRIDE,
                     G_OFF + G_LFO_BASE + n * NEW_LFO_STRIDE + 7,
                     SLEW_DEFAULT,
                     G_OFF + G_LFO_BASE + n * NEW_LFO_STRIDE + G_LFO_SLEW),
                  file=out)
        print("  everything above the LFOs: +4 (%d globals)"
              % (OLD_NG - (G_LFO_BASE + NLFO * OLD_LFO_STRIDE)), file=out)
        print("  %d matrix rows carried a target that moved" % moved, file=out)
    for n in notes:
        print(n, file=out)
    return bytes(new)


# --- checking the result ---------------------------------------------------

def old_index(new_i):
    """Where a NEW global index came from in the OLD table, or None if it is
    the inserted SLEW. The inverse of the insertion, written out separately
    so the check below is not the conversion restated."""
    if new_i < G_LFO_BASE:
        return new_i
    top = G_LFO_BASE + NLFO * NEW_LFO_STRIDE
    if new_i >= top:
        return new_i - 4
    inst, sub = divmod(new_i - G_LFO_BASE, NEW_LFO_STRIDE)
    if sub == G_LFO_SLEW:
        return None
    return G_LFO_BASE + inst * OLD_LFO_STRIDE + sub


def check(old, new, out=sys.stdout):
    """Every byte of the old patch, found again where the new layout puts it.

    Walks the NEW image and pulls each byte back through the inverse map, so
    a conversion that dropped or doubled a byte shows up as a mismatch rather
    than as a plausible-looking file."""
    bad = []
    if len(new) != NEW_SIZE:
        bad.append("size %d, want %d" % (len(new), NEW_SIZE))
    if new[0] != NEW_MAGIC:
        bad.append("magic 0x%02X, want 0x%02X" % (new[0], NEW_MAGIC))

    # The voice half is a straight copy, head and tail.
    if new[1:G_OFF] != old[1:G_OFF]:
        bad.append("note[], on[] or p[] moved")
    if new[G_OFF + NEW_NG:] != old[G_OFF + OLD_NG:]:
        bad.append("fine[] moved")

    tgt_idx = set(NEW_MD_BASE + s * MD_STRIDE + MD_TGT for s in range(MD_SLOTS))
    slews = kept = 0
    for i in range(NEW_NG):
        o = old_index(i)
        if o is None:
            slews += 1
            if new[G_OFF + i] != SLEW_DEFAULT:
                bad.append("g[%d] is not the SLEW default" % i)
            continue
        want = old[G_OFF + o]
        got = new[G_OFF + i]
        if i in tgt_idx:
            want, _ = remap_target(want)
        if got != want:
            bad.append("g[%d] (was g[%d]) is %d, want %d" % (i, o, got, want))
        else:
            kept += 1
    print("  %d of %d globals land where the old patch put them, "
          "%d new SLEW bytes" % (kept, OLD_NG, slews), file=out)
    for b in bad:
        print("  MISMATCH %s" % b, file=out)
    return not bad


def selftest(out=sys.stdout):
    """The mapping, on a patch built so that every byte names its own index.

    No device and no file: the claim is about arithmetic, and a synthetic
    patch makes a dropped or duplicated byte visible where a real one --
    which is mostly zeros and 64s -- would hide it."""
    ok = True

    def say(cond, what):
        nonlocal ok
        print("  %-58s %s" % (what, "ok" if cond else "FAIL"), file=out)
        if not cond:
            ok = False

    # Every byte is its own offset mod 251 -- a prime, so no period in the
    # image lines up with any stride in the table.
    old = bytearray((i % 251) & 0x7F for i in range(OLD_SIZE))
    old[0] = OLD_MAGIC
    # Give the matrix a target from every region of the old map.
    probes = [0, 1, 48, 49, 64, 65, 128, 129, 136, 137, 139,
              140, 144, 145, 149, 150, 154, 155, 159,
              160, 166, 187, 188, 202]
    for s, t in enumerate(probes):
        old[G_OFF + 179 + s * MD_STRIDE + MD_TGT] = t       # 179 = E7 G_MD_BASE

    new = convert(bytes(old))
    say(len(new) == NEW_SIZE, "the converted image is %d bytes" % NEW_SIZE)
    say(new[0] == NEW_MAGIC, "the magic is stamped 0x%02X" % NEW_MAGIC)
    say(check(bytes(old), new, out=out), "every old byte is found again")

    # The target map, spelled out rather than taken from the converter.
    want = {0: 0, 1: 1, 48: 48, 49: 49, 64: 64, 65: 65, 128: 128, 129: 129,
            136: 136, 137: 137, 139: 139,
            140: 140, 144: 144,                 # LFO1: unmoved
            145: 146, 149: 150,                 # LFO2: +1
            150: 152, 154: 156,                 # LFO3: +2
            155: 158, 159: 162,                 # LFO4: +3
            160: 164, 166: 170, 187: 191,       # the envelopes
            188: 192, 202: 206}                 # the VCAs
    hits = 0
    for s, t in enumerate(probes):
        got = new[G_OFF + NEW_MD_BASE + s * MD_STRIDE + MD_TGT]
        if got != want[t]:
            print("    target %d -> %d, want %d" % (t, got, want[t]), file=out)
        else:
            hits += 1
    say(hits == len(probes),
        "all %d probe targets land on the right new byte" % len(probes))

    # And a target the old firmware could not route at all.
    old2 = bytearray(old)
    old2[G_OFF + 179 + MD_TGT] = 250
    n2 = convert(bytes(old2))
    say(n2[G_OFF + NEW_MD_BASE + MD_TGT] == 0,
        "a target past the end of the E7 map comes back unrouted")

    # Refusals.
    for bad, why in ((bytes(OLD_SIZE), "a zero magic"),
                     (bytes(old)[:-1], "a short file"),
                     (bytes(new), "an E8 patch")):
        try:
            convert(bad)
            say(False, "%s is refused" % why)
        except ValueError:
            say(True, "%s is refused" % why)

    print("\n  %s" % ("passed" if ok else "FAILED"), file=out)
    return ok


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("src", nargs="?", help="the E7 patch to read")
    ap.add_argument("dst", nargs="?", help="where to write the E8 patch")
    ap.add_argument("-v", "--verbose", action="store_true")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()

    if a.selftest:
        print("the E7 -> E8 patch mapping")
        return 0 if selftest() else 1
    if not a.src or not a.dst:
        ap.error("need an input and an output, or --selftest")

    old = open(a.src, "rb").read()
    try:
        new = convert(old, verbose=a.verbose)
    except ValueError as e:
        print("%s: %s" % (a.src, e), file=sys.stderr)
        return 2
    if not check(old, new):
        print("the conversion did not check out; nothing written",
              file=sys.stderr)
        return 3
    open(a.dst, "wb").write(new)
    print("  wrote %s, %d bytes, magic 0x%02X" % (a.dst, len(new), new[0]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
