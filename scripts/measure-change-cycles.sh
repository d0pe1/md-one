#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# WHAT DOES CHANGING A PARAMETER COST? -- on the FM-1's pi32v2.
#
#   scripts/measure-change-cycles.sh
#
# Every other measurement here is cost PER SAMPLE. The owner's report is the
# other kind: "setting settings ... i can hear discontinuity pops ... not
# while not moving anything on the same patch". Steady state is fine; the
# CHANGE is not. So this prices the change.
#
# Method, the same as measure-drone-cycles.sh: build dsp/target/probe_change.cc
# twice at the same SCENE and the same REPS, once with EVENT=0 (nothing moves)
# and once with the event under test, and subtract. Everything outside the
# event -- the scene, the renders, the slew walk -- is bit-identical in the two
# binaries, so the difference is the event.
#
# CAVEAT: the emulator retires one instruction per cycle and models NO CACHE.
# These are instruction counts, and the device has measured about 2x them. For
# the 32 KiB line clear the figure is a floor twice over, because the clear
# also evicts a 24 KB D-cache that the next block then has to refill.
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TC="${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}"
EMU="${FM1_EMU:-$HOME/fm1lab/emu-target/release/fm1-emu}"
H="$ROOT/references/fm1-emu/probes/harness"
MI="$ROOT/dsp/mi"
ENG="$ROOT/dsp/engine"
W="$ROOT/dsp/build/probe_change"
CXX="$TC/pi32v2/bin/clang++"
REPS="${REPS:-8}"

[ -x "$CXX" ] || { echo "no pi32v2 toolchain at $TC"; exit 2; }
[ -x "$EMU" ] || { echo "no emulator at $EMU"; exit 2; }
mkdir -p "$W"

FLAGS="-target pi32v2 -Os -ffreestanding -nostdlib -fno-builtin -fno-exceptions
       -fno-rtti -fno-threadsafe-statics -std=c++11
       -I$MI/shim -I$MI -I$MI/stmlib/.. -I$H"
SRC="$ENG/fm1_drone.cc $MI/fm1_braids.cc $MI/braids/analog_oscillator.cc
     $MI/braids/digital_oscillator.cc $MI/braids/macro_oscillator.cc
     $MI/braids/resources.cc $MI/stmlib/utils/random.cc"

echo "building shared objects..." >&2
COMMON="$W/crt0.o"
"$CXX" $FLAGS -c "$H/crt0.S" -o "$W/crt0.o" 2>/dev/null || exit 1
for s in $SRC; do
    o="$W/$(basename "${s%.*}").o"
    "$CXX" $FLAGS -c "$s" -o "$o" 2>"$W/err.txt" || {
        echo "COMPILE FAIL $s"; head -8 "$W/err.txt"; exit 1; }
    COMMON="$COMMON $o"
done

run() {   # run <event> <scene> <vslope> -> instructions
    local ev=$1 sc=$2 vs=$3 tag="e${1}_s${2}_${3}"
    "$CXX" $FLAGS -DREPS="$REPS" -DEVENT="$ev" -DSCENE="$sc" -DVSLOPE="$vs" \
           -c "$ROOT/dsp/target/probe_change.cc" -o "$W/probe_$tag.o" \
           2>"$W/err_$tag.txt" || {
        echo "COMPILE FAIL probe $tag" >&2; head -8 "$W/err_$tag.txt" >&2; return 1; }

    "$TC/pi32v2/bin/ld" -T "$ROOT/dsp/target/probe.ld" -e _start \
        $COMMON "$W/probe_$tag.o" -o "$W/p_$tag.elf" 2>"$W/ld_$tag.txt" || {
        echo "LINK FAIL $tag" >&2; head -8 "$W/ld_$tag.txt" >&2; return 1; }

    "$TC/common/bin/objcopy" -O binary -j .text "$W/p_$tag.elf" "$W/t_$tag.bin"
    "$TC/common/bin/objcopy" -O binary -j .data "$W/p_$tag.elf" "$W/d_$tag.bin" 2>/dev/null || : > "$W/d_$tag.bin"
    python3 - "$W/t_$tag.bin" "$W/d_$tag.bin" "$W/x_$tag.bin" <<'PY'
import sys
t = open(sys.argv[1], 'rb').read(); d = open(sys.argv[2], 'rb').read()
assert len(t) % 4 == 0
open(sys.argv[3], 'wb').write(b'\0' * 0x120 + t + d)
PY

    local halt
    halt=$("$TC/common/bin/objdump" -d "$W/p_$tag.elf" 2>/dev/null \
           | sed -n '/^_start:/,/^$/p' | grep -oE '^ *[0-9a-f]+:' | tail -1 | tr -d ' :')
    timeout 120 "$EMU" --bin "$W/x_$tag.bin" --entry 0x02000120 --steps 4000000000 \
        --break-pc "0x$halt" 2>&1 | head -4 > "$W/run_$tag.txt"
    local n
    n=$(grep -oE '\[[0-9]+\]' "$W/run_$tag.txt" | tr -d '[]' | head -1)
    [ -n "$n" ] || { echo "NO COUNT $tag" >&2; return 1; }
    timeout 120 "$EMU" --bin "$W/x_$tag.bin" --entry 0x02000120 --steps $((n + 8)) \
        --dump 0x01C10000 8 > "$W/dump_$tag.txt" 2>&1
    grep -qE '0x01c10000: 50524f42 [0-9a-f]+ 00000000' "$W/dump_$tag.txt" || {
        echo "PROBE DID NOT COMPLETE ($tag)" >&2; return 1; }
    echo "$n"
}

# THE 240000000 IS DELIBERATELY NOT 360000000, AND MUST STAY.
#
# The core runs at 360 MHz (firmware/hal/fm1_clk.h, read off PLL2 on
# 2026-12-01); this constant is not a statement about it. The column it
# feeds divides an EMULATOR INSTRUCTION COUNT by it, and the only way
# that column is ever turned into a device figure is to multiply by the
# measured 1.92x -- which cancels this constant exactly. Change it to
# 360000000 and every %BUDGET ever recorded in docs/ stops comparing,
# while the device estimates derived from them silently drop by a third.
# See the warning on the Plaits table in docs/BRAIDS_PORT.md for what
# that rescaling does to a verdict.
BUDGET=$(( 240000000 / 44100 * 256 ))
echo
echo "Change-event cost on pi32v2, $REPS repetitions differenced against EVENT=0"
echo "Block budget: 256 frames at 44.1 kHz = $BUDGET instructions at 1 IPC"
echo "(the device has measured about 2x the emulator's count: halve the headroom)"
echo
printf '  %-38s %12s %9s\n' EVENT INSTR/EVENT '%BLOCK'
printf '  %-38s %12s %9s\n' -------------------------------------- ------------ ---------

# THE FIRST FOUR ROWS AND voice_SLOPE ARE NOT ISOLATED, and the table says so
# rather than pretending: those events change what the channel IS, so the
# blocks rendered after them cost a different amount per sample, and that
# difference lands in the subtraction alongside the setter. FX_DELAY alone is
# about 42,000 instructions a block more than FX_NONE (docs/MEASUREMENTS.md), and
# half the repetitions render it. The DIRECT_ rows at the bottom render
# nothing and are the figures to quote for a setter's own cost.
#
# name            event scene vslope
TABLE="
FX_type_NONE<->DELAY|1|0|FP_24
FX_type_NONE<->VERB|2|0|FP_24
FX_type_DELAY<->LP|3|0|FP_24
FX_LP_RES_12dB|4|1|FP_24
FX_LP_RES_24dB|4|2|FP_24
FX_LP_CUT_24dB|6|2|FP_24
reverb_ROOM|7|3|FP_24
reverb_DECAY|8|3|FP_24
one_voice_F1_RES_24dB|9|0|FP_24
all_voice_filter_RES_24dB|10|0|FP_24
all_voice_filter_RES_12dB|10|0|FP_12
all_voice_filter_CUT_24dB|12|0|FP_24
all_voice_filter_CUT_12dB|12|0|FP_12
voice_SLOPE_12<->24|14|0|FP_24
DIRECT_voice_set_res_24dB|20|0|FP_24
DIRECT_voice_set_res_12dB|21|0|FP_24
DIRECT_voice_set_cut_p|22|0|FP_24
DIRECT_rack_lphp_set_res_24dB|23|0|FP_24
DIRECT_rack_lphp_set_res_12dB|24|0|FP_24
DIRECT_fx_chan_set_type|25|0|FP_24
DIRECT_line_clear_32KiB_s16|26|0|FP_24
DIRECT_line_clear_32KiB_s32|29|0|FP_24
DIRECT_load_DELAY_dirty_line|27|0|FP_24
DIRECT_load_REVERB_dirty_line|28|0|FP_24
"

declare -A BASE
for row in $TABLE; do
    IFS='|' read -r name ev sc vs <<<"$row"
    # Events 19+ call the setter directly and are differenced against the
    # same empty loop (EVENT=19), not against the knob path (EVENT=0).
    bev=0; [ "$ev" -ge 19 ] && bev=19
    key="${bev}_${sc}_${vs}"
    if [ -z "${BASE[$key]:-}" ]; then
        b=$(run "$bev" "$sc" "$vs") || { echo "  baseline $key FAILED"; continue; }
        BASE[$key]="$b"
    fi
    n=$(run "$ev" "$sc" "$vs") || { printf '  %-38s FAILED\n' "$name"; continue; }
    python3 - "$name" "${BASE[$key]}" "$n" "$REPS" "$BUDGET" <<'PY'
import sys
name, b, n, reps, budget = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
per = (n - b) / reps
print(f"  {name:<38s} {per:12.0f} {100.0*per/budget:8.2f}%")
PY
done
