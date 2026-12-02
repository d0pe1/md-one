#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# What does a Plaits engine cost on pi32v2 WITH THE FPU ON?
#
#   scripts/measure-plaits-cycles.sh            # hardware float
#   SOFT=1 scripts/measure-plaits-cycles.sh     # soft float, the old way
#
# docs/BRAIDS_PORT.md ruled Plaits out at 270-405 MIPS required against a
# measured 204. That table was built against libcompiler_rt.a -- SOFT float --
# and __addsf3 in the SDK's own copy is ONE HUNDRED AND THIRTY INSTRUCTIONS
# (__mulsf3 99, __divsf3 111). The chip has a hardware FPU; only the compiler
# flag was missing. Run this both ways and the difference is what that verdict
# was actually measuring.
#
# The structure is measure-braids-cycles.sh's, down to the breakpoint trick,
# because the two numbers have to be comparable. See that file for why each
# step is the way it is.
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
TC="${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}"
EMU="${FM1_EMU:-$HOME/fm1lab/emu-target/release/fm1-emu}"
H="$ROOT/references/fm1-emu/probes/harness"
EUR="$ROOT/references/eurorack"
W="$ROOT/dsp/build/probe_plaits/${1:-wavetable}"
CXX="$TC/pi32v2/bin/clang++"

[ -x "$CXX" ] || { echo "no pi32v2 toolchain at $TC"; exit 2; }
[ -x "$EMU" ] || { echo "no emulator at $EMU"; exit 2; }
[ -d "$EUR/plaits" ] || { echo "no Plaits at $EUR (clone-references.ps1)"; exit 2; }

mkdir -p "$W"

# PLAITS IS NOT VENDORED. It is built straight out of references/eurorack,
# because this is a MEASUREMENT and vendoring is for shipping. If the number
# says it fits, scripts/vendor-mi.sh is the next step; if it does not there is
# nothing to vendor. docs/BRAIDS_PORT.md records the original probe being
# deliberately left out of the tree for the same reason.
#
# -DTEST takes stmlib's portable paths instead of its ARM ssat/usat inline
# assembly, which this chip cannot execute -- the switch the original
# measurement used.
#
# dsp/target/fpshim is DECLARATIONS ONLY for <math.h>. Nothing in it links:
# compiled -Os the wavetable engine's undefined symbols are exactly three, and
# none of them is a libm call.
FLAGS="-target pi32v2 -Os -ffreestanding -nostdlib -fno-builtin -fno-exceptions
       -fno-rtti -fno-threadsafe-statics -DTEST -w
       -I$ROOT/dsp/target/fpshim -DFM1_FASTMATH_PROVIDE_LIBM -I$ROOT/dsp/mi/shim -I$EUR -I$H"

if [ "${SOFT:-0}" = 1 ]; then
    MODE="SOFT float (libcompiler_rt, the old measurement)"
else
    FLAGS="$FLAGS -mcpu=r3 -mfprev1 -ffp-contract=off"
    MODE="HARDWARE float (-mcpu=r3 -mfprev1)"
fi

# Which engine. ENG is the file stem; CLASS is derived by title-casing it,
# which is Plaits' own convention (wavetable_engine.cc -> WavetableEngine).
ENG="${1:-wavetable}"
# Plaits' class names are title-cased stems -- except FMEngine, which is
# an initialism and does not fit the rule. Named, not guessed.
case "$ENG" in
  fm)   CLASS=FMEngine ;;
  *)    CLASS=$(echo "${ENG}_engine" | awk -F_ '{for(i=1;i<=NF;i++) printf toupper(substr($i,1,1)) substr($i,2); print ""}') ;;
esac
# The resonator engines are the only ones that pull in more than their
# own .cc: string and modal are thin shells over physical_modelling/.
EXTRA=""
case "$ENG" in
  string) EXTRA="$EUR/plaits/dsp/physical_modelling/string_voice.cc
                 $EUR/plaits/dsp/physical_modelling/string.cc
                 $EUR/plaits/dsp/physical_modelling/resonator.cc
                 $EUR/stmlib/utils/random.cc
                 $ROOT/dsp/mi/fm1_fastmath.c" ;;
  modal)  EXTRA="$EUR/plaits/dsp/physical_modelling/modal_voice.cc
                 $EUR/plaits/dsp/physical_modelling/resonator.cc
                 $EUR/stmlib/utils/random.cc
                 $ROOT/dsp/mi/fm1_fastmath.c" ;;
esac
FLAGS="$FLAGS -DPLAITS_ENGINE_HEADER=\"plaits/dsp/engine/${ENG}_engine.h\" -DPLAITS_ENGINE_CLASS=$CLASS"
SRC="$EUR/plaits/dsp/engine/${ENG}_engine.cc $EXTRA
     $EUR/plaits/resources.cc $EUR/stmlib/dsp/units.cc"

COMMON_OBJS=""
build_common() {
    echo "building the shared objects once (resources.cc is 378 KB)..." >&2
    "$CXX" $FLAGS -c "$H/crt0.S" -o "$W/crt0.o" 2>/dev/null || return 1
    COMMON_OBJS="$W/crt0.o"
    local s o
    for s in $SRC; do
        o="$W/$(basename "${s%.*}").o"
        "$CXX" $FLAGS -c "$s" -o "$o" 2>"$W/err_common.txt" || {
            echo "COMPILE FAIL $s" >&2; head -8 "$W/err_common.txt" >&2; return 1; }
        COMMON_OBJS="$COMMON_OBJS $o"
    done
}

# build_and_run <blocks> -> prints instructions retired
build_and_run() {
    local blocks=$1 tag="b$1"

    "$CXX" $FLAGS -DBLOCKS="$blocks" \
           -c "$ROOT/dsp/target/probe_plaits.cc" -o "$W/probe_$tag.o" \
           2>"$W/err_$tag.txt" || {
        echo "COMPILE FAIL probe" >&2; head -8 "$W/err_$tag.txt" >&2; return 1; }

    local objs="$COMMON_OBJS $W/probe_$tag.o"
    local libs=""
    # SOFT float needs the helper bodies; HARDWARE float must link NOTHING,
    # and a stray libcompiler_rt would hide exactly the thing being measured.
    if [ "${SOFT:-0}" = 1 ]; then
        libs="$HOME/fw-AC79_AIoT_SDK/include_lib/newlib/pi32v2-lib/libcompiler_rt.a"
        [ -f "$libs" ] || { echo "no libcompiler_rt.a for SOFT mode" >&2; return 1; }
    fi

    "$TC/pi32v2/bin/ld" -T "$ROOT/dsp/target/probe.ld" -e _start $objs $libs \
        -o "$W/p_$tag.elf" 2>"$W/ld_$tag.txt" || {
        echo "LINK FAIL" >&2; head -8 "$W/ld_$tag.txt" >&2; return 1; }

    "$TC/common/bin/objcopy" -O binary -j .text "$W/p_$tag.elf" "$W/t_$tag.bin"
    "$TC/common/bin/objcopy" -O binary -j .data "$W/p_$tag.elf" "$W/d_$tag.bin" 2>/dev/null || : > "$W/d_$tag.bin"

    python3 - "$W/t_$tag.bin" "$W/d_$tag.bin" "$W/x_$tag.bin" <<'PY'
import sys
text = open(sys.argv[1], 'rb').read()
data = open(sys.argv[2], 'rb').read()
assert len(text) % 4 == 0, "text not 4-aligned; .data LMA would not follow"
open(sys.argv[3], 'wb').write(b'\0' * 0x120 + text + data)
PY

    local halt
    halt=$("$TC/common/bin/objdump" -d "$W/p_$tag.elf" 2>/dev/null \
           | sed -n '/^_start:/,/^$/p' | grep -oE '^ *[0-9a-f]+:' | tail -1 | tr -d ' :')
    [ -n "$halt" ] || { echo "no halt address" >&2; return 1; }

    timeout 120 "$EMU" --bin "$W/x_$tag.bin" --entry 0x02000120 --steps 4000000000 \
           --break-pc "0x$halt" 2>&1 | head -4 > "$W/run_$tag.txt"

    local n
    n=$(grep -oE '^break c0 pc=0x[0-9a-f]+ \[[0-9]+\]' "$W/run_$tag.txt" \
        | grep -oE '[0-9]+\]' | tr -d ']' | head -1)
    [ -n "$n" ] || { echo "NO COUNT; emulator said:" >&2; cat "$W/run_$tag.txt" >&2; return 1; }
    echo "$n"
}

echo "Plaits $CLASS, 24 frames a call -- $MODE"
echo

build_common || exit 1

n0=$(build_and_run 0)   || exit 1
n64=$(build_and_run 64) || exit 1

per_call=$(( (n64 - n0) / 64 ))
# A 256-frame block is 256/24 calls. The old table scaled the same way.
per_block=$(( per_call * 256 / 24 ))
# 256 frames at 44.1 kHz is 5.804 ms, so MIPS = insns / 5.804e-3 / 1e6.
mips=$(awk -v n="$per_block" 'BEGIN{printf "%.0f", n / 5804.0}')

printf '  baseline (BLOCKS=0)      %12s insns\n' "$n0"
printf '  with 64 calls            %12s insns\n' "$n64"
printf '  per 24-frame call        %12s insns\n' "$per_call"
printf '  per 256-frame block      %12s insns\n' "$per_block"
echo
printf '  MIPS REQUIRED            %12s\n' "$mips"
echo "  against the device's measured 204 (register-only) / 86 (with memory)"
echo
echo "  docs/BRAIDS_PORT.md's soft-float figure was 1,567,336 insns a block,"
echo "  270 MIPS. These are emulator INSTRUCTIONS at 1/cycle; the device"
echo "  averages ~2.9 cycles an instruction, so read this as a lower bound."
