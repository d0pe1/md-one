#!/usr/bin/env bash
set -uo pipefail
ROOT=/mnt/c/temp/GitHub/fm1-laboratory
TC="$HOME/.jieli/toolchain"; EMU="$HOME/fm1lab/emu-target/release/fm1-emu"
W="$ROOT/dsp/build/probe_drone"
for b in 0 8 16 32 48 64 80 96 128 160 192; do
  tag="bs$b"
  halt=$("$TC/common/bin/objdump" -d "$W/p_$tag.elf" | sed -n '/^_start:/,/^$/p' \
         | grep -oE '^ *[0-9a-f]+:' | tail -1 | tr -d ' :')
  timeout 600 "$EMU" --bin "$W/x_$tag.bin" --entry 0x02000120 --steps 4000000000 \
      --break-pc "0x$halt" > "$W/out_$tag.txt" 2>&1
  n=$(grep -oE 'pc=0x[0-9a-f]+ \[[0-9]+\]' "$W/out_$tag.txt" | grep -oE '[0-9]+\]' | tr -d ']' | head -1)
  echo "$b $n"
done
