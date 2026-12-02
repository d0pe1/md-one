#!/usr/bin/env bash
# Vendor the minimal Mutable Instruments Plaits source set into dsp/mi/plaits.
#
# Run by hand, like scripts/vendor-mi.sh -- vendoring is not part of a build.
#
# PROVENANCE, and it is the same argument as scripts/vendor-mi.sh: source is
# pichenettes/eurorack upstream, MIT under Emilie Gillet's copyright, licence
# header in every file, copied unmodified. NOT VCVRack/AudibleInstruments
# (GPL-3.0-or-later) and not any fork. See docs/LICENSE_REGISTER.md.
#
# This is a SECOND script rather than a flag on vendor-mi.sh because the two
# share nothing but a licence: different file sets, different stmlib layouts
# (Plaits uses stmlib/dsp/, Braids stmlib/utils/), different generated tables,
# and different patches. vendor-mi.sh applies dsp/mi/patches/*.patch
# unfiltered, so a Plaits patch sitting in that directory would be pushed at a
# Braids-only tree and abort the vendor.
#
# --- WHY THIS COPIES NINE FILES AND NOT NINETY -----------------------------
#
# scripts/measure-plaits-cycles.sh builds the STRING engine out of eight
# translation units including plaits/resources.cc, which is 76,484 B of object
# -- more than our firmware image's slack would like. That is because a PROBE
# links a whole engine; this vendors a VOICE.
#
# The set below was MEASURED, not read off the include graph: every candidate
# was compiled for pi32v2 and its undefined symbols listed. StringVoice's
# closure is
#
#     string_voice.o   1,748 B   needs String::*, lut_pitch_ratio_*, Random
#     string.o         3,628 B   needs lut_svf_shift, lut_pitch_ratio_*, fabsf
#     units.o          2,512 B   needs nothing (it IS lut_pitch_ratio_*)
#     random.o           408 B   needs nothing
#
# -- about 8.3 KB of code, plus ONE table. Everything else in resources.cc is
# wavetables, chord tables and FM patches belonging to engines we are not
# taking. resources.cc is therefore GENERATED here rather than copied, exactly
# as braids/resources.cc is: see scripts/gen-plaits-resources.sh, which emits
# lut_svf_shift and nothing else, 1,028 B.
#
# Note what is NOT in that list: sqrtf. The whole libm this path needs is
# fabsf, which dsp/mi/fm1_fastmath.c provides as a sign-bit clear.
#
# WE TAKE StringVoice, NOT StringEngine. StringEngine is three StringVoices
# with a round-robin allocator so that a new note does not cut the ringing
# one. The FM-1's drone engine already has three independent voices with their
# own envelopes, so that allocator would be a second, worse copy of something
# we have -- at 3x the cost and 3x the RAM. One String per drone voice is
# ~5.2 KB of pool against the 17,152 B the Braids MacroOscillator beside it
# already costs.
#
# --- THE SAMPLE RATE, AND WHY IT IS NOT A REPEAT OF BRAIDS -----------------
#
# Braids cost us weeks of rate bugs (vowel, vowel_fof, bowed, the struck bell)
# because its constants are baked into digital_oscillator.cc where no table
# generator can see them. Plaits is the opposite: every rate dependency on
# this path is SYMBOLIC in plaits/dsp/dsp.h's two constants. Audited file by
# file, the whole list is
#
#     string.cc:57    dc_blocker_.Init(1.0f - 20.0f / kSampleRate)
#     string.cc:126   stretch_correction = (160.0f / kSampleRate) * delay
#     engine.h:42     NoteToFrequency -> a0, = (440/8) / kCorrectedSampleRate
#
# and that is all of it. string_voice.cc contains no absolute time or
# frequency at all -- its cutoffs are multiples of f0, and even its noise
# burst length is `1.0f / f0`, which is a count of SAMPLES that follows the
# rate for free. So dsp/mi/patches/0005-plaits-sample-rate.patch changes two
# numbers and the port is calibrated.
#
# One thing moves in our favour: kDelayLineSize is 1024 samples, so the lowest
# note the delay line can hold is 44100/1024 = 43.1 Hz here against 46.9 Hz at
# Plaits' own rate. Below that String falls back to its own upsampler.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="${EURORACK:-$ROOT/references/eurorack}"
DEST="$ROOT/dsp/mi"

[ -d "$SRC/plaits" ] || { echo "no eurorack clone at $SRC"; exit 2; }
SHA="$(git -C "$SRC" rev-parse HEAD)"

mkdir -p "$DEST/plaits/dsp/engine" "$DEST/plaits/dsp/noise" \
         "$DEST/plaits/dsp/physical_modelling" \
         "$DEST/stmlib/dsp" "$DEST/stmlib/utils"

# plaits: the string path and the two headers it reaches through.
cp "$SRC/plaits/dsp/dsp.h"                              "$DEST/plaits/dsp/"
cp "$SRC/plaits/dsp/engine/engine.h"                    "$DEST/plaits/dsp/engine/"
cp "$SRC/plaits/dsp/noise/dust.h"                       "$DEST/plaits/dsp/noise/"
for f in delay_line.h string.h string.cc string_voice.h string_voice.cc; do
    cp "$SRC/plaits/dsp/physical_modelling/$f"          "$DEST/plaits/dsp/physical_modelling/"
done

# resources.h IS copied, unmodified, declaring all ~60 of Plaits' tables.
# Declarations cost nothing: an extern that is never referenced never reaches
# the linker, and one that IS referenced fails the link by name. That is the
# same guarantee dsp/mi/shim/cmath used to buy by being empty.
cp "$SRC/plaits/resources.h"                            "$DEST/plaits/"

# stmlib: Plaits uses the stmlib/dsp/ layout, Braids the older stmlib/utils/
# one. Both exist upstream and both are needed; they are different files, not
# two copies of one. stmlib.h and utils/random.* are already here from
# vendor-mi.sh and are shared.
# limiter.h is here because plaits/dsp/voice.cc registers StringEngine with a
# NEGATIVE out_gain, which in its ChannelPostProcessor means "run the limiter
# instead of a fixed gain". A string with damping at maximum crosses into
# infinite decay and keeps accumulating energy until String's own
# CONSTRAIN(s, -20, +20) catches it, so a plain x32767 would clip by 26 dB.
# One float of state and a fabsf; using Emilie's is better than inventing one.
for f in dsp.h filter.h limiter.h parameter_interpolator.h units.h units.cc; do
    cp "$SRC/stmlib/dsp/$f"                             "$DEST/stmlib/dsp/"
done
cp "$SRC/stmlib/utils/buffer_allocator.h"               "$DEST/stmlib/utils/"

# --- our local changes, re-applied -----------------------------------------
# Same rule as vendor-mi.sh: the copies above are byte-identical to upstream,
# and anything we need to change lives as a patch so a re-vendor cannot drop
# it silently. A patch that stops applying means upstream moved; make the
# change by hand and do NOT carry on without it.
#
# Globbed *plaits* rather than *, so this script and vendor-mi.sh each see
# only their own.
for p in "$ROOT"/dsp/mi/patches/*plaits*.patch; do
    [ -e "$p" ] || break
    if patch -p1 -d "$DEST" --forward --silent < "$p"; then
        echo "  applied: $(basename "$p")"
    else
        echo "  FAILED TO APPLY: $(basename "$p") -- re-make it by hand" >&2
        exit 1
    fi
done

{
    echo "# Vendored Mutable Instruments Plaits source"
    echo
    echo "Upstream: https://github.com/pichenettes/eurorack"
    echo "Commit:   $SHA"
    echo "Vendored: $(date -u +%Y-%m-%d) (UTC)"
    echo "Licence:  MIT, (c) Emilie Gillet -- header retained in every file"
    echo
    echo "The STRING path only. See \`scripts/vendor-plaits.sh\` for why this"
    echo "is nine files rather than the whole engine, and why it takes"
    echo "\`StringVoice\` rather than \`StringEngine\`."
    echo
    echo "Digests are of the **LF-normalised** content, not of upstream's raw"
    echo "bytes. Half of stmlib ships with CRLF line endings and this"
    echo "repository's \`.gitattributes\` normalises everything to LF on commit,"
    echo "so a raw \`sha256sum\` of upstream would never match what anyone can"
    echo "check after a clone. Stripping CR first makes the digest reproducible"
    echo "on both sides, which is the only thing it is for."
    echo
    echo '| File | SHA-256 (LF) |'
    echo '| --- | --- |'
    (cd "$DEST" && find plaits stmlib/dsp stmlib/utils/buffer_allocator.h -type f \
        ! -name 'resources.cc' | sort | while read -r f; do
        echo "| \`$f\` | \`$(tr -d '\r' < "$f" | sha256sum | cut -c1-16)…\` |"
    done)
    echo
    echo "**NOT copied:** \`plaits/resources.cc\`. Upstream's is 76 KB of"
    echo "wavetables and FM patches for engines we did not take; the string"
    echo "path needs exactly one of its tables. Run"
    echo "\`scripts/gen-plaits-resources.sh\` to emit that one."
} > "$DEST/PROVENANCE_PLAITS.md"

echo "vendored into dsp/mi/plaits from $SHA"
echo "  NOTE: resources.cc not copied -- run scripts/gen-plaits-resources.sh"
find "$DEST/plaits" -type f | wc -l | xargs echo "  files:"
