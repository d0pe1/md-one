#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Rank candidate BOWED coefficient sets against the 96 kHz reference.
#
#   scripts/compare-braids-ref.sh bowed     # once, to generate 96 kHz tables
#   scripts/bowsweep.sh                     # then as often as you like
#   NOTES="33 45 57" scripts/bowsweep.sh
#
# WHY THIS EXISTS. bowed's two filters both sit at the loop rate and both
# land an octave and a fifth low at 44.1 kHz, and the obvious corrections
# are easy to derive and easy to believe in. They are also a net loss --
# see the block at the head of RenderBowed. This is the harness that
# established that, and it is here so the next idea costs one line instead
# of a day.
#
# Every candidate is built from THIS tree via FM1_BOWED_OVERRIDE, so no
# variant can drift from another while they are being compared, and the
# shipping source never has to be edited to test one.
#
# The score is the rms harmonic-envelope error from harmonic_envelope.py,
# which normalises to each file's whole envelope rather than its
# fundamental -- a point that matters here, because the filters under test
# have a zero at DC and swing harmonic 1 hardest of all.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
B="$ROOT/dsp/build/ref"
MI="$ROOT/dsp/mi"
PY="${JIELI_VENV:-$HOME/.jieli/venv}/bin/python"
CXX="${CXX:-c++}"
SRC="$MI/fm1_braids.cc $MI/braids/analog_oscillator.cc $MI/braids/digital_oscillator.cc
     $MI/braids/macro_oscillator.cc $MI/stmlib/utils/random.cc
     $ROOT/dsp/host/core_id_host.c"
INC="-I$MI -I$MI/stmlib/.."
FLAGS="-O2 -w -fno-exceptions -fno-rtti"

cp "$B/resources_96k.h" "$B/resources.h"
$CXX $FLAGS $INC -I"$B" -DRENDER_SR=96000 -DFM1_BRAIDS_CHUNK=24 \
     -DFM1_VOWEL_SR=96000 -DFM1_BOWED_SR=96000 \
     -o "$B/sw_ref" "$ROOT/dsp/host/render_braids.cc" $SRC \
     "$B/resources_96k.cc" "$ROOT/dsp/host/wav.c" || exit 1

#        name                 bridge g,pole      body g,p1,p2        comp
SETS=(
  "shipped              14008 18022   6553 6948 -2959   131072"
  "tuning-only          14008 18022   6553 6948 -2959    80096"
  "body-only            14008 18022  11976 5692 -2018    80096"
  "bridge-only          22657  8917   6553 6948 -2959    24500"
  "bridge+body          22657  8917  11976 5692 -2018    24500"
)
for s in "${SETS[@]}"; do
  set -- $s
  name=$1; bg=$2; bp=$3; qg=$4; q1=$5; q2=$6; cp=$7
  $CXX $FLAGS $INC -DRENDER_SR=44100 -DFM1_BOWED_SR=44100 \
       -DFM1_BOWED_OVERRIDE=1 \
       -DFM1_BOWED_BG=$bg -DFM1_BOWED_BP=$bp \
       -DFM1_BOWED_QG=$qg -DFM1_BOWED_Q1=$q1 -DFM1_BOWED_Q2=$q2 \
       -DFM1_BOWED_CP=${cp}u \
       -o "$B/sw_our" "$ROOT/dsp/host/render_braids.cc" $SRC \
       "$MI/braids/resources.cc" "$ROOT/dsp/host/wav.c" || exit 1
  printf '%-14s' "$name"
  tot=0; cnt=0
  for NOTE in ${NOTES:-21 27 33 39 45 51 57 63 69}; do
    "$B/sw_ref" --shape bowed --note $NOTE --timbre 16384 --color 16384 \
        --sec 3 --out "$B/sw_r.wav" >/dev/null 2>&1
    "$B/sw_our" --shape bowed --note $NOTE --timbre 16384 --color 16384 \
        --sec 3 --out "$B/sw_o.wav" >/dev/null 2>&1
    r=$("$PY" "$ROOT/scripts/harmonic_envelope.py" "$B/sw_r.wav" "$B/sw_o.wav" \
        --note $NOTE --n 24 | awk '/TOTAL/{print $2}')
    printf ' %6s' "$r"
    tot=$(echo "$tot $r" | awk '{print $1+$2}'); cnt=$((cnt+1))
  done
  echo "   | mean $(echo "$tot $cnt" | awk '{printf "%.1f", $1/$2}')"
done
