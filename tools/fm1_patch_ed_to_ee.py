#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Convert an MD-One patch from PATCH_MAGIC 0xED to 0xEE.

  fm1_patch_ed_to_ee.py OLD.mdpatch NEW.mdpatch
  fm1_patch_ed_to_ee.py --in-place DIR      converts every *.mdpatch,
                                            keeping each original as *.ed
  fm1_patch_ed_to_ee.py --selftest          no files needed

NOTHING MOVED. NOTHING GREW. TWO BYTES CHANGED THEIR MINDS.

  0xED -> 0xEE   SYNC stops being the subdivision and becomes a switch.
                 The subdivision moves onto the TIME knob it modifies --
                 the delay's, and each LFO's RATE.

                 723 bytes in, 723 bytes out.

THIS IS THE FIRST CONVERTER THAT A RULER CANNOT CHECK. Every bump before it
changed the length -- 699, 709, 719, 723 -- so a patch from the wrong era
was caught by its size before anything read a byte of it. This one leaves
the image exactly as long as it was and exactly as it was laid out, and
alters what two of its bytes MEAN. The magic byte is the only thing between
an old patch and a wrong one, which is why the check below is strict about
it and refuses 0xEC and 0xEE alike rather than "trying anyway".

HOW A 0xED PATCH READS WRONG ON 0xEE, concretely, because "semantic break"
is a phrase that hides the damage:

    saved at 1/8T   SYNC byte was 59    59 < 64, so the switch reads OFF
                                        -> the delay comes back FREE
    saved at 1/2D   SYNC byte was 100   100 >= 64, so the switch reads ON
                                        -> synced, to whatever division the
                                           TIME knob happens to sit on

Neither of those fails to load. Both play. That is the whole argument for
the bump.

THE CONVERSION IS LOSSLESS FOR EVERYTHING AUDIBLE. While SYNC was on, the
TIME byte was not being used for anything -- the tempo decided the time and
the knob was inert -- so moving the division into it destroys nothing that
was being heard. A patch that was NOT synced is left completely untouched:
its SYNC byte is somewhere in 0..8, which is below the new switch's
threshold anyway, so it already reads as OFF without being rewritten.

ONLY DELAY CHANNELS, AND THIS IS THE DANGEROUS PART. An FX channel's slots
mean whatever its TYPE says they mean. Slot P2 is TIME on a delay and RATE
on a chorus; P6 is SYNC on a delay and unused on everything else. So a
converter that rewrote the pair on every channel would quietly overwrite a
chorus's rate with a delay subdivision. The type byte is read first and
nothing is touched unless it says FX_DELAY (8). The selftest below carries
that as an explicit negative control, because it is the one way this file
could destroy something a length check would call fine.

THE LFOs HAVE NO SUCH AMBIGUITY. An LFO's RATE is a rate in every patch
that has ever existed, so all four are converted unconditionally.
"""
import sys

MAGIC_OLD = 0xED
MAGIC_NEW = 0xEE

NV = 3
NPARAM = 64
NG = 332                # unchanged: no global was added or removed

HEAD = 1 + NV + NV      # magic, note[], on[]
LEN_IMG = HEAD + NV * NPARAM + NG + NV * NPARAM         # 723

# --- THE LAYOUT, TAKEN FROM THE HEADERS AND NOT FROM MEMORY ---------------
#
# Printed by compiling dsp/engine/fm1_params.h and asking it, rather than
# re-deriving G_FX_BASE + n * G_FX_STRIDE + G_FX_P1 + k here. A second
# statement of an offset is a second chance to be wrong about it, and the
# whole failure mode of this file is writing a correct byte to a wrong
# index.
#
#   G_FX_BASE 3, G_FX_STRIDE 25, G_FX_P1 9    FX_DELAY = 8 of 10 types
#   G_LFO_BASE 103, G_LFO_STRIDE 10, RATE 0, SYNC 9
FX_PAIRS = [                # (type index, TIME index, SYNC index)
    (3,  13, 17),
    (28, 38, 42),
    (53, 63, 67),
    (78, 88, 92),
]
LFO_PAIRS = [               # (RATE index, SYNC index)
    (103, 112),
    (113, 122),
    (123, 132),
    (133, 142),
]

FX_NTYPES = 10
FX_DELAY = 8

FM1_SY_N = 14               # OFF plus thirteen real subdivisions
SYNC_ON_AT = 64             # fm1_fx_sync_on: v >= 64

FM1_SY_NAME = [
    "OFF",
    "1/32", "1/16T", "1/16", "1/8T", "1/16D",
    "1/8",  "1/4T",  "1/8D", "1/4",  "1/4D",
    "1/2",  "1/2D",  "1 BAR",
]


def old_div(v):
    """0xED's fm1_fx_sync_div: the knob to one of fourteen bands."""
    n = (v * FM1_SY_N) // 128
    return n if n < FM1_SY_N else FM1_SY_N - 1


def new_div(v):
    """0xEE's fm1_sy_from_knob: the TIME knob to one of thirteen."""
    n = (v * (FM1_SY_N - 1)) // 128
    if n >= FM1_SY_N - 1:
        n = FM1_SY_N - 2
    return n + 1


def knob_for(d):
    """The lowest TIME knob value that selects subdivision `d`.

    FOUND BY ASKING new_div, not by inverting it. The inverse of a
    truncating divide is a ceiling and an off-by-one away from a patch that
    converts to the neighbouring note value -- which would sound almost
    right, and that is worse than sounding wrong.
    """
    for v in range(128):
        if new_div(v) == d:
            return v
    raise AssertionError("no knob position selects subdivision %d" % d)


def _convert_pair(g, time_i, sync_i):
    """One SYNC/TIME pair, in place. Returns the division moved, or 0."""
    d = old_div(g[sync_i])
    if d == 0:
        return 0                        # not synced: leave both bytes alone
    g[time_i] = knob_for(d)
    g[sync_i] = 127                     # unambiguously ON, not merely over 64
    return d


def convert(buf, verbose=False):
    if len(buf) != LEN_IMG:
        raise ValueError("expected %d bytes, got %d -- is this an ED patch?"
                         % (LEN_IMG, len(buf)))
    if buf[0] != MAGIC_OLD:
        raise ValueError("first byte is 0x%02X, not PATCH_MAGIC 0x%02X"
                         % (buf[0], MAGIC_OLD))

    out = bytearray(buf)
    out[0] = MAGIC_NEW

    g_off = HEAD + NV * NPARAM
    g = memoryview(out)[g_off:g_off + NG]

    moved = []
    for n, (type_i, time_i, sync_i) in enumerate(FX_PAIRS):
        if g[type_i] % FX_NTYPES != FX_DELAY:
            continue                   # not a delay: these bytes are not ours
        d = _convert_pair(g, time_i, sync_i)
        if d:
            moved.append("FX%d %s" % (n + 1, FM1_SY_NAME[d]))

    for n, (rate_i, sync_i) in enumerate(LFO_PAIRS):
        d = _convert_pair(g, rate_i, sync_i)
        if d:
            moved.append("LFO%d %s" % (n + 1, FM1_SY_NAME[d]))

    if len(out) != LEN_IMG:
        raise AssertionError("produced %d bytes, expected %d"
                             % (len(out), LEN_IMG))
    if verbose:
        print("  magic   0x%02X -> 0x%02X" % (MAGIC_OLD, MAGIC_NEW))
        print("  length  %d bytes, unchanged" % LEN_IMG)
        if moved:
            print("  moved   " + ", ".join(moved))
        else:
            print("  moved   nothing was synced; only the magic changed")
    return bytes(out)


def selftest():
    fails = []

    def ok(name, cond, detail=""):
        print("  [%s] %s" % ("ok" if cond else "FAIL", name))
        if not cond:
            if detail:
                print("         " + detail)
            fails.append(name)

    g_off = HEAD + NV * NPARAM

    def make(fill=None):
        """A patch whose every byte is its own index mod 251."""
        b = bytearray(LEN_IMG)
        b[0] = MAGIC_OLD
        for i in range(1, LEN_IMG):
            b[i] = i % 251
        if fill:
            for gi, val in fill.items():
                b[g_off + gi] = val
        return b

    # --- the plain shape -------------------------------------------------
    src = make()
    out = convert(bytes(src))
    ok("length is unchanged at 723", len(out) == LEN_IMG, "got %d" % len(out))
    ok("magic is 0xEE", out[0] == MAGIC_NEW)

    # --- EVERY SUBDIVISION SURVIVES THE MOVE -----------------------------
    #
    # The claim that matters: a patch synced at 1/8T comes back synced at
    # 1/8T. Walked over all thirteen rather than sampled, because the two
    # mappings have different denominators -- fourteen bands against
    # thirteen -- and a rounding slip would hit some divisions and not
    # others, which is exactly the bug that sampling misses.
    all_div = True
    for d in range(1, FM1_SY_N):
        knob = next(v for v in range(128) if old_div(v) == d)
        s = make({3: FX_DELAY, 17: knob, 112: knob})
        o = convert(bytes(s))
        g = o[g_off:g_off + NG]
        got_fx = new_div(g[13]) if g[17] >= SYNC_ON_AT else 0
        got_lfo = new_div(g[103]) if g[112] >= SYNC_ON_AT else 0
        if got_fx != d or got_lfo != d:
            all_div = False
            print("         %-6s delay -> %s, LFO -> %s"
                  % (FM1_SY_NAME[d], FM1_SY_NAME[got_fx],
                     FM1_SY_NAME[got_lfo]))
    ok("every subdivision converts to the same subdivision", all_div,
       "a patch would come back on the wrong note value")

    # --- A DELAY THAT WAS NOT SYNCED IS NOT TOUCHED ----------------------
    s = make({3: FX_DELAY, 17: 0, 13: 99})
    o = convert(bytes(s))
    ok("an unsynced delay keeps its TIME byte",
       o[g_off + 13] == 99 and o[g_off + 17] == 0,
       "a free-running delay had its time rewritten")

    # --- THE NEGATIVE CONTROL THAT MATTERS -------------------------------
    #
    # A CHORUS with a high P6. Under the old reading that byte would have
    # been "1 BAR"; on a chorus it is not a subdivision at all, and P2 is
    # the chorus RATE. If this check ever fails, the converter is
    # destroying patches rather than converting them.
    FX_CHORUS = 1
    s = make({3: FX_CHORUS, 17: 127, 13: 42})
    o = convert(bytes(s))
    ok("a chorus keeps its RATE and its P6",
       o[g_off + 13] == 42 and o[g_off + 17] == 127,
       "a non-delay channel was rewritten: this converter destroys patches")

    # --- NOTHING ELSE MOVED ----------------------------------------------
    #
    # Byte by byte over the whole image, with the pairs this file is
    # allowed to touch named explicitly. A misalignment bug cannot happen
    # here -- nothing is inserted -- but a wrong INDEX can, and that is
    # what this catches.
    s = make({3: FX_DELAY, 17: 127, 112: 127, 122: 127, 132: 127, 142: 127})
    o = convert(bytes(s))
    allowed = {0}
    for gi in (13, 17, 103, 112, 113, 122, 123, 132, 133, 142):
        allowed.add(g_off + gi)
    stray = [i for i in range(LEN_IMG) if o[i] != s[i] and i not in allowed]
    ok("no byte outside the SYNC/TIME pairs changed", not stray,
       "changed at %s" % stray[:8])

    # --- p[] AND fine[] ARE WHOLLY UNTOUCHED -----------------------------
    p_off = HEAD
    f_off = g_off + NG
    ok("p[] is byte-for-byte", o[p_off:g_off] == s[p_off:g_off])
    ok("fine[] is byte-for-byte", o[f_off:] == s[f_off:])

    # --- THE SELFTEST CAN TELL A NO-OP FROM A CONVERSION -----------------
    #
    # Everything above would pass on a converter that only rewrote the
    # magic, so this says out loud that bytes really did move.
    s = make({3: FX_DELAY, 17: 127})
    o = convert(bytes(s))
    ok("the selftest can tell a conversion from a magic-only rewrite",
       bytes(o[1:]) != bytes(s[1:]),
       "this selftest would pass on a converter that changes only byte 0")

    # --- REFUSALS --------------------------------------------------------
    try:
        convert(bytes(make())[:-1])
        ok("a short file is refused", False)
    except ValueError:
        ok("a short file is refused", True)

    for bad_magic in (0xEC, MAGIC_NEW):
        try:
            b = make()
            b[0] = bad_magic
            convert(bytes(b))
            ok("magic 0x%02X is refused" % bad_magic, False)
        except ValueError:
            ok("magic 0x%02X is refused" % bad_magic, True)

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
            os.replace(path, path[:-len(".mdpatch")] + ".ed")
            with open(path, "wb") as f:
                f.write(out)
            print("  %s converted (original kept as %s.ed)"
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
