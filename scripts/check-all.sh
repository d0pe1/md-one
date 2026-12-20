#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
#
# Build everything, then RUN it. The single gate before a commit.
#
# This exists because three separate consumers -- dsp/target/probe_drone.cc,
# dsp/host/render_drone.cc and firmware/src/drone.c -- sat broken for days
# after P_DRIFT_DEPTH was split into P_FM and P_MOD. The engine and its header
# were updated; nothing built the three files that used them, so nothing
# noticed. Two build scripts were separately compiling the engine as C++98
# while the firmware shipped it as C++11.
#
# `make test` covers dsp/ only. This covers the whole tree, and the last stage
# is the one the others cannot replace: the firmware is loaded into the
# emulator and has to actually boot and make a sound. Compiling is not
# verifying.
#
# Usage: scripts/check-all.sh [--quick]
#   --quick   skip the emulator stage (everything else still runs)
set -uo pipefail

R=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
TC=${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}
SDK=${AC79_SDK:-$HOME/fw-AC79_AIoT_SDK}
EMU=${FM1_LIVE:-$HOME/fm1lab/emu-target/release/fm1-live}
EMU_WIN=$R/references/fm1-emu/target/release/fm1-live.exe
H=$R/references/fm1-emu/probes/harness
MI=$R/dsp/mi
W=$R/dsp/build/checkall

QUICK=0
[ "${1:-}" = "--quick" ] && QUICK=1

pass=0; fail=0
stage() { printf '\n== %s\n' "$1"; }
ok()    { printf '  ok    %s\n' "$1"; pass=$((pass + 1)); }
bad()   { printf '  FAIL  %s\n' "$1"; fail=$((fail + 1)); }

run() { # run <label> <command...>
    local label=$1; shift
    if "$@" > "$W/last.log" 2>&1; then
        ok "$label"
    else
        bad "$label"
        grep -iE "error|fail" "$W/last.log" | head -6 | sed 's/^/        /'
    fi
}

mkdir -p "$W"
echo "MD-One -- full build and run check"
echo "toolchain $TC"

# --- 1. the mathematics ----------------------------------------------------
stage "dsp tests"
run "make test (oscillator, comb, mix bus, page map)" make -C "$R/dsp" -s test

# --- 2. the chip's rules ---------------------------------------------------
stage "target rules"
run "make target (no float, no 64-bit divide, pi32v2 clean)" \
    make -C "$R/dsp" -s target

# --- 3. the host tools -----------------------------------------------------
# render_drone.cc is not covered by `make test`, and was broken for days.
stage "host tools"
run "render_drone builds"  make -C "$R/dsp" -s build/render_drone
run "render_braids builds" make -C "$R/dsp" -s build/render_braids

# --- 3b. the host probes ---------------------------------------------------
# The saw probe is the only measurement tool here that checks ITSELF: it reads
# a known-flat pass-through first and exits non-zero if that does not come
# back at 0.00 dB. That self-check is the gate. The tables it prints
# afterwards are measurements, not assertions, and nothing here reads them.
stage "host probes"
run "saw_probe self-check (flat path reads flat)" \
    make -C "$R/dsp" -s sawprobe

# THE ONLY NONLINEARITY INSIDE A FEEDBACK LOOP IN THIS ENGINE, and the only
# code in dsp/ that reaches the FPU. Twelve claims, picked before it was
# written: clean is bit-identical, a quiet signal is untouched even at full
# dirt (the curve has unity slope at the origin, so DIRT cannot turn into
# RESONANCE), the harmonics are odd and climb with playing level, the peak
# squashes without vanishing the way FILTER.md gap 3 did, and an impulse at
# full resonance and full dirt still dies. Two real bugs were caught here
# before anything had been heard: a 1.5x small-signal gain that rang the
# filter for ever, and a truncating cast bleeding 30 LSB a pass out of the
# ringing -- gotcha 10, on schedule.
run "filter dirt probe (no device)" \
    make -C "$R/dsp" -s dirt

# TEMPO SYNC, and two of its nine checks are aimed at the probe itself,
# because that probe was wrong three times before it was right. It measured
# SILENCE (an impulse train leaves the line mostly zero, so a moved tap
# reads the gap between echoes); then a sine whose frequency fitted the
# jump an exact 55 times, so the tap landed on an IDENTICAL phase; then a
# jump across a rate-stage boundary, where the read is `d_q8 >> sh` and
# doubling both leaves the tap on the same line position, so there is no
# step to find at all. Every one of those passed the assertion it was
# supposed to be testing.
#
# What caught them was a level guard and a NEGATIVE CONTROL: the same jump
# with the crossfade poked off, which MUST show a click or the metric is
# blind and a green result beside it means nothing. It reads 10016 bare
# against 268 faded, with the signal's own steps at 306.
run "delay tempo-sync probe (no device)" \
    make -C "$R/dsp" -s sync

# And the rest merely have to still compile. A probe that no longer builds is
# a probe nobody reaches for on the day they need it -- which is how
# comb_peaks.cc and fx_equiv.cc came to have no build rule at all, and how
# fx_equiv went on referring to a G_FX_MIX that no longer exists.
for p in filter_resp verb_probe comb_peaks fx_equiv; do
    run "$p builds" make -C "$R/dsp" -s "build/$p"
done

# --- 4. the probes ---------------------------------------------------------
# Every measured number in docs/ comes from these. A probe that stops
# compiling silently leaves the last figure it produced looking current.
stage "target probes"
PF="-target pi32v2 -Os -ffreestanding -nostdlib -fno-builtin -fno-exceptions
    -fno-rtti -fno-threadsafe-statics -std=c++11
    -I$MI/shim -I$MI -I$MI/stmlib/.. -I$H -I$R/dsp/engine"
# probe_plaits.cc needs three more things, and they are listed here rather
# than excluded from the glob above: references/eurorack for Plaits itself
# (references/ is already a dependency -- $H is in it), dsp/target/fpshim
# for the <math.h> Braids never needed, -DTEST for stmlib's portable paths
# instead of its ARM ssat/usat, and the FPU flags, without which every
# float in it is a link error. A probe that cannot be compiled is a probe
# that rots, which is what this loop exists to prevent.
PF="$PF -I$R/references/eurorack -I$R/dsp/target/fpshim -DTEST -DFM1_FASTMATH_PROVIDE_LIBM
    -mcpu=r3 -mfprev1 -ffp-contract=off"
# Globbed, not listed. A named list is a list someone forgets to extend, and
# the probe left off it is the one that rots -- which is the failure this
# script exists to catch. probe_svf and probe_fm were both missing from the
# list this replaced.
for f in "$R"/dsp/target/probe_*.cc; do
    [ -f "$f" ] || continue
    p=$(basename "$f" .cc)
    run "$p.cc compiles" \
        "$TC/pi32v2/bin/clang++" $PF -c "$f" -o "$W/$p.o"
done

# --- 4b. the host-side protocol ---------------------------------------------
#
# ADDED BECAUSE IT HAD BEEN FAILING SINCE 2026-11-24 AND NOBODY KNEW.
#
# tools/fm1_bridge.py carries an offline selftest: it builds a synthetic
# telemetry frame, packs it exactly as br_send does, parses it back and
# checks every field. It needs no device, runs in a tenth of a second, and
# was run by nothing at all -- so when BR_TELE_REV went 6 -> 7 and then
# 7 -> 8, the fixture stayed at rev 6 and the assertion simply rotted.
#
# This is the second time in this tree that an unrun check has gone stale
# in the dark: compare-braids-ref.sh had not LINKED for a month while
# `make` reported it up to date. The lesson both times is the same -- a
# test that nothing runs is documentation with a false claim in it.
stage "host protocol"
run "fm1_bridge telemetry selftest (no device)" \
    python3 "$R/tools/fm1_bridge.py" bench --selftest

# AND THE PATCH MIGRATIONS, for the same reason and with a worse consequence.
# The telemetry selftest rotting cost a wrong number on a screen. A migration
# that rots costs somebody their patches -- it is run ONCE, by a person who
# has just flashed a firmware that will not load their library, and there is
# no second attempt if it is wrong. Each one walks a synthetic image of its
# own old format and needs no device.
for m in "$R"/tools/fm1_patch_*_to_*.py; do
    [ -f "$m" ] || continue
    run "$(basename "$m" .py) selftest (no device)" python3 "$m" --selftest
done

# AND THE PROGRAM-CHANGE SENDER'S ARITHMETIC. It places a program change a
# given number of milliseconds past a bar line, which is a pulse index and a
# remainder -- and getting that split wrong moves the event a whole 17 ms
# pulse without anything looking wrong. The firmware would then be blamed for
# a boundary the test never actually aimed at.
run "fm1_pc_test selftest (no device)" \
    python3 "$R/tools/fm1_pc_test.py" --selftest

# AND THE ONE TOOL HERE THAT EDITS SOMEBODY ELSE'S BINARY FILE IN PLACE.
# live_midi_prefs_prune.py rewrites Ableton's Preferences.cfg -- an
# undocumented format, reverse-engineered, holding every preference on a
# performance rig. Its selftest builds a file in that format, prunes it, and
# checks the record renumbering, the count fields and that the region after
# the lists survives byte for byte. The last one matters most: the final
# record IS one of the entries being removed, and the first version of that
# check compared the last 512 bytes of each file, which a CORRECT prune
# fails. No preferences file is touched here.
run "live_midi_prefs_prune selftest (no file)" \
    python3 "$R/tools/live_midi_prefs_prune.py" --selftest

# The installer is the one command in this repo that cannot be undone, and
# with two FM-1s on the bench it can undo the WRONG one. Its offline selftest
# covers the guard that makes --expect compulsory when more than one unit is
# plugged in -- including the case that nearly shipped broken: "FM-1" ends in
# a digit, so a unit seen as both "MD-One FM-1" and "MD-One FM-1 7" was
# counted as two instruments and would have refused a legitimate install.
run "fm1_install selftest (no device)" \
    python3 "$R/firmware/tools/fm1_install.py" --selftest

# WHICH INSTRUMENT, with two FM-1s on the bench belonging to two projects.
# Deliberately free of JUCE so it needs no plugin host, no DAW and no device:
# a bare g++ and the gate can run every case that is miserable to arrange on
# a bench -- a second MD-One, a flash part that lies about its ID, two units
# claiming the same ID, a saved unit left at home.
run "unit identity and pick selftest (no device)" \
    bash -c 'g++ -std=c++17 -O1 -Wall -Wextra -o "$1/unitpick" \
                 "$2/plugin/src/Fm1UnitPick.cpp" "$2/plugin/src/Fm1Protocol.cpp" \
                 "$2/plugin/tests/unitpick_selftest.cpp" \
             && "$1/unitpick"' _ "$W" "$R"

# WHETHER A CONNECT SENDS THE SET'S PATCH -- the only decision in the plugin
# that changes what an instrument sounds like with nobody pressing anything.
# Every branch of it runs here, including the measured nine-byte drift from
# two real dumps of FM-1_971 taken two hours apart, so "a day of knob-turning
# counts as a difference" stays a checked fact rather than a comment.
run "send-on-connect decision selftest (no device)" \
    bash -c 'g++ -std=c++17 -O1 -Wall -Wextra -o "$1/sendonconnect" \
                 "$2/plugin/src/Fm1SendOnConnect.cpp" \
                 "$2/plugin/tests/sendonconnect_selftest.cpp" \
             && "$1/sendonconnect"' _ "$W" "$R"

# THE DESCRIPTOR, DECODED THE WAY THE PLUGIN DECODES IT. CMake has had this
# as a ctest since the plugin existed, which meant it ran when somebody built
# the plugin and never in the gate -- so the one binary that reads the
# firmware's descriptor byte for byte was the one thing here nobody checked on
# every change. It links the same JUCE-free `mdone_protocol` sources CMake
# does, and it is where a label set, a value set and the widget each control
# resolves to are asserted against hand-built descriptor bytes.
run "plugin protocol selftest (no device, no JUCE)"     bash -c 'g++ -std=c++17 -O1 -o "$1/protosel"                  "$2/plugin/tests/protocol_selftest.cpp"                  "$2/plugin/src/Fm1Bank.cpp" "$2/plugin/src/Fm1Protocol.cpp"                  "$2/plugin/src/Fm1Telemetry.cpp"                  "$2/plugin/src/Fm1ParameterDirectory.cpp"                  "$2/plugin/src/Fm1Value.cpp" "$2/plugin/src/Fm1Layout.cpp"              && "$1/protosel"' _ "$W" "$R"

# --- 4b. the documentation -------------------------------------------------
#
# The code is checked by everything above. The PROSE describing it was checked
# by nobody, and on 2026-12-20 -- with the repository public -- CAPABILITIES.md
# still advertised a patch format two bumps out of date, while its own line 261
# declared that any document saying so was stale. Four files quoted four
# different gate counts.
#
# A document cannot notice that the code moved. This stage notices for it, and
# only for facts with one machine-readable source: the patch magic and image
# size, the global count, the migration chain, and whether a link resolves. It
# deliberately does not grade prose about DSP behaviour -- that is what the
# probes measure.
stage "docs"
run "fm1_doc_check matchers (no repository)" \
    python3 "$R/tools/fm1_doc_check.py" --selftest
run "documentation agrees with the code" \
    python3 "$R/tools/fm1_doc_check.py"

# --- 5. the firmware -------------------------------------------------------
stage "firmware"
PKG=$R/firmware/build/dinghy.fwsc
# Delete the package FIRST. Without this a failed compile leaves the previous
# run's .fwsc in place, the emulator stage happily boots it, and a broken
# build reports "1 FAILED, 11 passed" -- where the 11 includes "the firmware
# boots and makes a sound", which was true of a binary that no longer exists.
# Seen exactly once, which was enough.
rm -f "$PKG"
if [ ! -d "$SDK" ]; then
    bad "AC79 SDK not found at $SDK (set AC79_SDK)"
else
    run "build.py (compile, link, brick checks, package)" \
        env JIELI_TOOLCHAIN="$TC" AC79_SDK="$SDK" \
            python3 "$R/firmware/tools/build.py"
fi


# --- 6. does it actually run? ----------------------------------------------
stage "emulator"
if [ "$QUICK" = 1 ]; then
    printf '  skipped (--quick)\n'
elif [ ! -f "$PKG" ]; then
    bad "no package to run (the firmware stage produced no $PKG)"
else
    RAW=$W/boot.pcm
    rm -f "$RAW"

    # fm1-live links ALSA, so a Linux build needs alsa-lib headers. Rather
    # than install a system package to run a test, fall back to the Windows
    # binary: WSL executes .exe directly, it only needs its arguments as
    # Windows paths.
    emu_run() { # emu_run <ms>
        if [ -x "$EMU" ]; then
            FM1_BENCH_WAV="$RAW" timeout 300 "$EMU" \
                --fwsc "$PKG" --bench "$1" --midi none
        elif [ -x "$EMU_WIN" ]; then
            # WSLENV is not optional here. WSL does NOT forward arbitrary
            # environment variables to Windows processes, so without naming it
            # the emulator never sees FM1_BENCH_WAV: it runs, it renders audio
            # (the log still reports the frame count), and it writes nothing.
            # That failure looks exactly like a silent firmware.
            WSLENV=FM1_BENCH_WAV \
            FM1_BENCH_WAV="$(wslpath -w "$RAW")" timeout 300 "$EMU_WIN" \
                --fwsc "$(wslpath -w "$PKG")" --bench "$1" --midi none
        else
            return 127
        fi
    }

    # FM1_BENCH_WAV is an environment variable, not a flag, and despite the
    # name it writes RAW interleaved int16 -- no WAV header. See
    # references/fm1-emu/crates/fm1-live/src/main.rs:310.
    emu_run 3000 > "$W/emu.log" 2>&1
    rc=$?
    if [ "$rc" = 127 ]; then
        bad "no fm1-live binary (looked for $EMU and $EMU_WIN)"
        printf '        cd references/fm1-emu && cargo build --release -p fm1-live\n'
    elif [ "$rc" = 0 ]; then
        ok "firmware boots and runs 3 s of emulated time"
    else
        bad "emulator exited $rc"
        tail -5 "$W/emu.log" | sed 's/^/        /'
    fi

    if [ ! -s "$RAW" ]; then
        bad "no audio captured -- it booted but produced nothing"
    else
        if python3 "$R/scripts/check-audio.py" "$RAW"; then
            ok "audio is present, bounded and not clipped"
        else bad "audio assertions failed"
        fi
    fi
fi

# --- verdict ---------------------------------------------------------------
printf '\n'
if [ "$fail" -eq 0 ]; then
    printf '%d passed, nothing failed\n' "$pass"
else
    printf '%d FAILED, %d passed\n' "$fail" "$pass"
fi
exit $(( fail ? 1 : 0 ))
