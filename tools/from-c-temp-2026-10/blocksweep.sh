#!/usr/bin/env bash
# Cycles per block as a function of WHERE in the run the block sits.
set -uo pipefail
ROOT="$1"; shift
TC="$HOME/.jieli/toolchain"
EMU="$HOME/fm1lab/emu-target/release/fm1-emu"
H="$ROOT/references/fm1-emu/probes/harness"
MI="$ROOT/dsp/mi"; ENG="$ROOT/dsp/engine"; W="$ROOT/dsp/build/probe_drone"
CXX="$TC/pi32v2/bin/clang++"
EXTRA="$*"
mkdir -p "$W"
FLAGS="-target pi32v2 -Os -ffreestanding -nostdlib -fno-builtin -fno-exceptions
       -fno-rtti -fno-threadsafe-statics -std=c++11
       -I$MI/shim -I$MI -I$MI/stmlib/.. -I$H"
SRC="$ENG/fm1_drone.cc $MI/fm1_braids.cc $MI/braids/analog_oscillator.cc
     $MI/braids/digital_oscillator.cc $MI/braids/macro_oscillator.cc
     $MI/braids/resources.cc $MI/stmlib/utils/random.cc"
COMMON="$W/crt0.o"
"$CXX" $FLAGS -c "$H/crt0.S" -o "$W/crt0.o" || exit 1
for s in $SRC; do
  o="$W/$(basename "${s%.*}").o"
  "$CXX" $FLAGS -c "$s" -o "$o" 2>"$W/err.txt" || { echo "FAIL $s"; head -8 "$W/err.txt"; exit 1; }
  COMMON="$COMMON $o"
done
run() {
  local blocks=$1 tag="bs$1"
  "$CXX" $FLAGS $EXTRA -DBLOCKS="$blocks" -c "$ROOT/dsp/target/probe_drone.cc" \
      -o "$W/p_$tag.o" 2>"$W/e_$tag.txt" || { echo "PROBE FAIL" >&2; head -8 "$W/e_$tag.txt" >&2; return 1; }
  "$TC/pi32v2/bin/ld" -T "$ROOT/dsp/target/probe.ld" -e _start $COMMON "$W/p_$tag.o" \
      -o "$W/p_$tag.elf" 2>"$W/l_$tag.txt" || { echo "LINK FAIL" >&2; head -5 "$W/l_$tag.txt" >&2; return 1; }
  "$TC/common/bin/objcopy" -O binary -j .text "$W/p_$tag.elf" "$W/t_$tag.bin"
  "$TC/common/bin/objcopy" -O binary -j .data "$W/p_$tag.elf" "$W/d_$tag.bin" 2>/dev/null || : > "$W/d_$tag.bin"
  python3 - "$W/t_$tag.bin" "$W/d_$tag.bin" "$W/x_$tag.bin" <<'PY'
import sys
t=open(sys.argv[1],'rb').read(); d=open(sys.argv[2],'rb').read()
open(sys.argv[3],'wb').write(b'\0'*0x120+t+d)
PY
  local halt
  halt=$("$TC/common/bin/objdump" -d "$W/p_$tag.elf" | sed -n '/^_start:/,/^$/p' \
         | grep -oE '^ *[0-9a-f]+:' | tail -1 | tr -d ' :')
  timeout 300 "$EMU" --bin "$W/x_$tag.bin" --entry 0x02000120 --steps 4000000000 \
      --break-pc "0x$halt" 2>&1 | head -4 | grep -oE '\[[0-9]+\]' | tr -d '[]' | head -1
}
prev=""; prevb=""
for b in "$@"; do :; done
for b in 0 8 16 32 48 64 80 96 128 160 192; do
  n=$(run $b) || { echo "$b FAILED"; continue; }
  if [ -n "$prev" ]; then
    python3 -c "print(f'blocks {$prevb:>4}-{$b:<4} {($n-$prev)/($b-$prevb):12.0f} cycles/block')"
  fi
  prev=$n; prevb=$b
done
