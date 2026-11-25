#!/usr/bin/env python3
"""Compare the HARMONIC ENVELOPE of two renders of the same note.

  python scripts/harmonic_envelope.py ref.wav ours.wav [--f0 110] [--n 32]

WHY THIS EXISTS, NEXT TO compare_partials.py.

compare_partials.py finds the twelve loudest local maxima and pairs them up.
That is the right question for a shape with a few strong partials -- is this
one in tune, is that one the right level -- and it is the WRONG question for a
waveguide. A bowed string has thirty live harmonics whose relative levels
follow a comb set by where the bow sits. Which twelve of the thirty come out
loudest is decided by a few dB, so two renders that are both clean harmonic
series on the same fundamental get reported as "6 of 12 matched, 6 partials
present in ours but not the reference" -- which reads as missing partials and
is nothing of the kind. Both had all thirty. They were ranked differently.

So this tool does not search. It is TOLD the fundamental and measures every
harmonic from 1 to N whether it is prominent or not, which is what a question
about spectral SHAPE needs. The envelope is also printed relative to each
file's own fundamental, so a level offset and a shape difference can be told
apart instead of being summed into one "level off by 25.8 dB".

The fundamental is refined per file before measuring. The two renders run at
different sample rates and their delay lines quantise the period differently,
so they can sit a few cents apart; measuring ours at the reference's exact
harmonics would then read the skirt of each peak rather than the peak, and
the error would grow with harmonic number -- a pitch difference wearing a
spectral-tilt costume.

Stdlib only, like its sibling: the Goertzel is short enough to write out and
a dependency here would have to be installed in the JieLi venv.
"""
import cmath
import math
import sys
import wave


def read_mono(path):
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            raise SystemExit(f"{path}: expected 16-bit PCM")
        ch, rate, n = w.getnchannels(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    s = [int.from_bytes(raw[i:i + 2], "little", signed=True)
         for i in range(0, len(raw), 2)]
    if ch > 1:
        s = [sum(s[i:i + ch]) / ch for i in range(0, len(s) - ch + 1, ch)]
    return s, rate


def window(sig, rate, seconds, start_frac=0.4):
    """A Hann-windowed slice from the sustained part of the note."""
    n = min(int(rate * seconds), len(sig))
    if n <= 0:
        raise SystemExit("empty signal")
    i0 = min(int(len(sig) * start_frac), max(0, len(sig) - n))
    seg = sig[i0:i0 + n]
    return [s * (0.5 - 0.5 * math.cos(2 * math.pi * i / n))
            for i, s in enumerate(seg)]


def goertzel(seg, rate, f):
    """|X(f)| by direct evaluation. O(n) per frequency, exact at any f."""
    w = cmath.exp(-2j * math.pi * f / rate)
    acc, p = 0j, 1 + 0j
    for s in seg:
        acc += s * p
        p *= w
    return abs(acc) * 2.0 / len(seg)


def refine_f0(seg, rate, f0, span_cents=60.0, steps=41, harmonics=6):
    """The f0 maximising summed harmonic energy, searched around a guess."""
    best, best_f = -1.0, f0
    for i in range(steps):
        c = -span_cents + 2 * span_cents * i / (steps - 1)
        f = f0 * (2.0 ** (c / 1200.0))
        e = sum(goertzel(seg, rate, f * n) for n in range(1, harmonics + 1))
        if e > best:
            best, best_f = e, f
    return best_f


def db(x, ref):
    return 20 * math.log10(x / ref) if x > 0 and ref > 0 else -999.0


def main():
    args = sys.argv[1:]
    f0_guess, nharm, secs = 110.0, 32, 1.0
    paths = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--f0":
            i += 1; f0_guess = float(args[i])
        elif a == "--n":
            i += 1; nharm = int(args[i])
        elif a == "--sec":
            i += 1; secs = float(args[i])
        elif a == "--note":
            i += 1; f0_guess = 440.0 * 2 ** ((int(args[i]) - 69) / 12.0)
        else:
            paths.append(a)
        i += 1
    if len(paths) != 2:
        raise SystemExit(__doc__)

    out = []
    for p in paths:
        sig, rate = read_mono(p)
        # Refine on a short slice; measure on the full one.
        f0 = refine_f0(window(sig, rate, min(0.25, secs)), rate, f0_guess)
        seg = window(sig, rate, secs)
        # Nyquist is per file -- a harmonic one of them cannot represent is
        # not a difference between them, so it is left blank rather than
        # reported as a hole.
        mags = [goertzel(seg, rate, f0 * n) if f0 * n < rate * 0.45 else None
                for n in range(1, nharm + 1)]
        out.append((p, rate, f0, mags))

    (pa, ra, fa, ma), (pb, rb, fb, mb) = out

    # NORMALISE TO THE WHOLE ENVELOPE, NOT TO THE FUNDAMENTAL.
    #
    # Dividing by harmonic 1 makes every other reading depend on one
    # measurement, and that one is the worst possible choice here: the
    # filters under test have a zero at DC, so moving a resonance swings the
    # fundamental hardest and drags the entire column with it. A build whose
    # envelope was right but whose fundamental was 10 dB down then reads as
    # "+10 dB on everything", which is a sentence about harmonic 1 wearing
    # the costume of a sentence about the timbre.
    #
    # So the reference level is the mean dB of the live harmonics. Harmonic
    # 1 is then reported as one number among the others, where it belongs.
    def ref_level(mags):
        live = [m for m in mags if m is not None and m > 0]
        if not live:
            return 1.0
        top = max(live)
        keep = [m for m in live if db(m, top) > -50.0]
        return math.exp(sum(math.log(m) for m in keep) / len(keep))

    la, lb = ref_level(ma), ref_level(mb)
    print(f"  A {pa}  ({ra} Hz, f0 {fa:.2f})")
    print(f"  B {pb}  ({rb} Hz, f0 {fb:.2f})")
    print(f"  pitch difference {1200 * math.log2(fb / fa):+.1f} cents")
    print("  levels are dB relative to each file's own mean harmonic")
    print()
    # Full scale for a 16-bit render, so "dBFS" means the same on both sides.
    fs = 32768.0
    print("    n     Hz     A dBFS   B dBFS      A rel    B rel     d rel")
    print("  ---- ------- -------- -------- ---------- -------- ---------")
    worst, worst_n = 0.0, 0
    live_pts = []
    for n in range(1, nharm + 1):
        a, b = ma[n - 1], mb[n - 1]
        if a is None and b is None:
            continue
        if a is None or b is None:
            side = "A" if b is None else "B"
            print(f"  {n:4d} {fa*n:7.1f}   -- above Nyquist in {side} --")
            continue
        ar, br = db(a, la), db(b, lb)
        d = br - ar
        # Only harmonics with something in them can be out of shape; a pair
        # that is 60 dB down on BOTH sides is agreement, not a discrepancy
        # between two noise floors.
        live = ar > -50.0 or br > -50.0
        if live:
            live_pts.append((n, d))
            if abs(d) > abs(worst):
                worst, worst_n = d, n
        mark = "" if live else "   (both buried)"
        print(f"  {n:4d} {fa*n:7.1f} {db(a,fs):8.1f} {db(b,fs):8.1f} "
              f"{ar:10.1f} {br:8.1f} {d:9.1f}{mark}")
    print()
    # THE TREND IS THE DIAGNOSIS, not the worst harmonic.
    #
    # A loop filter whose corner did not survive the rate change shows up as
    # a STRAIGHT LINE in d_rel against harmonic number: every harmonic a
    # little darker than the one below it. Comb scatter -- a bow or a pickup
    # a hair out of position, or the chaos a self-oscillating nonlinearity is
    # entitled to -- shows up as large individual deviations with NO slope.
    # They need opposite fixes, and the worst-single-harmonic number cannot
    # tell them apart: it is large in both cases.
    if len(live_pts) >= 3:
        k = len(live_pts)
        mx = sum(n for n, _ in live_pts) / k
        my = sum(d for _, d in live_pts) / k
        sxx = sum((n - mx) ** 2 for n, _ in live_pts)
        sxy = sum((n - mx) * (d - my) for n, d in live_pts)
        slope = sxy / sxx if sxx else 0.0
        resid = math.sqrt(sum((d - (my + slope * (n - mx))) ** 2
                              for n, d in live_pts) / k)
        print(f"  over {k} live harmonics:")
        print(f"    tilt          {slope:+.2f} dB per harmonic"
              f"   ({slope * (live_pts[-1][0] - 1):+.1f} dB across the range)")
        print(f"    offset        {my:+.1f} dB mean")
        print(f"    scatter       {resid:.1f} dB rms about the trend")
        # One number to rank builds by: the rms of the whole error column.
        rms = math.sqrt(sum(d * d for _, d in live_pts) / k)
        print(f"    TOTAL         {rms:.1f} dB rms error over {k} harmonics")
    print(f"  worst live harmonic: n={worst_n} at {worst:+.1f} dB")


if __name__ == "__main__":
    main()
