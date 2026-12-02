#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# IS THE PLAITS STRING IN TUNE AT 44.1 kHz?
#
#   scripts/check-plaits-pitch.sh            # or: make -C dsp plaits-pitch
#
# This is the one measurement that settles the sample-rate question, and it
# exists because the last port got it wrong in a way nobody heard for a month.
#
# Braids ships tables generated for 96 kHz. Replayed at 44.1 kHz its pitch was
# a constant 13.47 semitones sharp, which was fixable with an offset -- but
# everything calibrated in SECONDS stayed 2.18x fast, so the struck bell rang
# a third as long as it should and VOWEL's formants sat 2.177x high. Those
# were found one at a time, by spectrum, months apart.
#
# Plaits cannot fail that way and this script is how we know rather than
# assume. All of its pitch comes from ONE constant --
#
#     a0 = (440 / 8) / kCorrectedSampleRate
#
# -- so if the fundamental of a named note is right, every note is right, and
# dsp/mi/patches/0005-plaits-sample-rate.patch carries the audit showing the
# only other two rate-dependent lines on this path are in the same header.
#
# THE FAILURE THIS CATCHES IS 48000/44100 = 1.088, which is 1.47 semitones --
# an eighth of an octave. Far too small to notice on one note and impossible
# to miss against a tuner, which is exactly why it gets a script.
#
# Method: render four octaves, take a long window well after the attack, and
# find the fundamental by AUTOCORRELATION rather than by the loudest FFT bin.
# A struck string's loudest partial is frequently not its first -- that is
# what made scripts/compare_partials.py the wrong instrument for the bowed
# investigation -- and autocorrelation answers "what is the period" instead of
# "what is the biggest peak".
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/dsp/build/render_plaits"
W="$ROOT/dsp/build/plaits_pitch"

[ -x "$BIN" ] || { echo "no $BIN -- run: make -C dsp build/render_plaits"; exit 2; }
mkdir -p "$W"

# Four octaves. The bottom one is deliberately close to where String's
# 1024-sample delay line runs out (44100/1024 = 43.1 Hz) and the top one is
# well clear of it, so a failure confined to the upsampler fallback shows up
# as one bad row rather than as a wrong constant.
NOTES="36 48 60 72"

for n in $NOTES; do
    "$BIN" --note "$n" --timbre 18000 --color 20000 --sec 3 \
           --out "$W/n$n.wav" > /dev/null || exit 1
done

python3 - "$W" $NOTES <<'PY'
import struct, sys, math, wave

w, notes = sys.argv[1], [int(x) for x in sys.argv[2:]]
fails = 0

print("note   expected        measured       error")
print("----   ------------    ------------   ---------")

for n in notes:
    with wave.open("%s/n%d.wav" % (w, n)) as f:
        sr = f.getframerate()
        raw = f.readframes(f.getnframes())
    x = list(struct.unpack("<%dh" % (len(raw) // 2), raw))

    # A window well past the attack, and a whole number of low periods long.
    start = sr                      # one second in
    seg = x[start:start + sr // 2]
    mean = sum(seg) / len(seg)
    seg = [v - mean for v in seg]

    expected = 440.0 * (2.0 ** ((n - 69) / 12.0))

    # Autocorrelation over the lag range that could hold this note, +-6
    # semitones -- wide enough that a 1.47-semitone rate error lands inside it
    # and is MEASURED, not clipped to the edge of the search.
    lo = int(sr / (expected * 2.0 ** (6 / 12.0)))
    hi = int(sr / (expected * 2.0 ** (-6 / 12.0))) + 1
    best, best_lag = -1e30, lo
    for lag in range(lo, hi):
        s = 0.0
        for i in range(0, len(seg) - lag, 4):     # every 4th sample: ample
            s += seg[i] * seg[i + lag]
        if s > best:
            best, best_lag = s, lag

    # Parabolic interpolation on the three points around the peak, so the
    # answer is not quantised to whole samples -- at note 72 one sample of lag
    # is already 0.3 of a semitone and would swamp the tolerance.
    def ac(lag):
        return sum(seg[i] * seg[i + lag] for i in range(0, len(seg) - lag, 4))
    if lo < best_lag < hi - 1:
        y0, y1, y2 = ac(best_lag - 1), best, ac(best_lag + 1)
        denom = y0 - 2 * y1 + y2
        delta = 0.5 * (y0 - y2) / denom if denom != 0 else 0.0
    else:
        delta = 0.0
    measured = sr / (best_lag + delta)

    cents = 1200.0 * math.log2(measured / expected)
    # 25 cents: far tighter than the 147 the rate error would cause, and loose
    # enough for a physical model whose delay line is quantised in samples.
    ok = abs(cents) < 25.0
    fails += not ok
    print("%4d   %8.2f Hz    %8.2f Hz   %+7.1f cents  %s"
          % (n, expected, measured, cents, "ok" if ok else "FAIL"))

print()
if fails:
    print("%d of %d notes out of tune." % (fails, len(notes)))
    print("48000/44100 is +147 cents; if that is what you see, "
          "dsp/mi/patches/0005-plaits-sample-rate.patch did not apply.")
    sys.exit(1)
print("all %d in tune -- the 44.1 kHz constant is right" % len(notes))
PY
