# SPDX-License-Identifier: MIT
#
# Host-side DSP harness for the FM-1 laboratory.
#
#   make            build render, bench and the tests
#   make test       run the deterministic tests
#   make bench      run the budget benchmark
#   make modbench   per-block cost of the voice modulation destinations
#   make demo       render a sine and an FM tone into build/
#   make target     compile dsp/shared/ for pi32v2 and check the target rules
#   make clean
#
# dsp/shared/ is the code that also goes on the device: integer only.
# dsp/host/   is host-only and may use float and libm (the reference).

CC      ?= cc
CXX     ?= c++
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Wconversion -Wshadow
LDLIBS  ?= -lm
BUILD   := build

SHARED  := shared/fm1_osc.c
HOSTLIB := host/wav.c host/ref_osc.c

# --- vendored Mutable Instruments Braids and Plaits (MIT) -------------------
# Warnings are NOT tightened here: this is upstream code we keep byte-identical
# so it can be re-pulled. Our own adapters are dsp/mi/fm1_braids.cc and
# dsp/mi/fm1_plaits.cc.
MI_DIR   := mi
# Plaits' string model, shapes 48 and up. Four files and a generated table
# against Braids' five, because scripts/vendor-plaits.sh takes StringVoice
# rather than the whole StringEngine and emits the one table it references
# instead of copying all 76 KB of upstream's resources.cc. The two trees share
# stmlib/utils/random.cc below.
PL_SRC   := $(MI_DIR)/fm1_plaits.cc \
            $(MI_DIR)/plaits/dsp/physical_modelling/string_voice.cc \
            $(MI_DIR)/plaits/dsp/physical_modelling/string.cc \
            $(MI_DIR)/plaits/resources.cc \
            $(MI_DIR)/stmlib/dsp/units.cc
MI_SRC   := $(MI_DIR)/fm1_braids.cc \
            $(MI_DIR)/braids/analog_oscillator.cc \
            $(MI_DIR)/braids/digital_oscillator.cc \
            $(MI_DIR)/braids/macro_oscillator.cc \
            $(MI_DIR)/braids/resources.cc \
            $(MI_DIR)/stmlib/utils/random.cc \
            $(PL_SRC)
MI_INC   := -I$(MI_DIR) -I$(MI_DIR)/stmlib/..
# -DTEST is MI's own "this is not an STM32" switch, needed from the moment
# Plaits arrives: without it stmlib/dsp/dsp.h's Clip16/ClipU16/Sqrt are ARM
# ssat/usat/vsqrt inline assembly. firmware/tools/build.py carries the same
# flag and argues there why it is also safe for Braids.
#
# NO fm1_fastmath.c here, deliberately. On the device that file supplies fabsf
# and sqrtf because there is no libm; the host has a real one, and defining
# FM1_FASTMATH_PROVIDE_LIBM would collide with it. fabsf is exact everywhere,
# so host and device still agree bit for bit -- and the half of fm1_fastmath.c
# that could be wrong in an interesting way is tested on its own by
# $(BUILD)/test_fastmath below.
MI_FLAGS := -O2 -Wall -fno-exceptions -fno-rtti -DTEST

# --- our drone engine (MIT, written here) -----------------------------------
ENG_DIR := engine
ENG_SRC := $(ENG_DIR)/fm1_drone.cc
ENG_HDR := $(wildcard $(ENG_DIR)/*.h) $(wildcard shared/*.h)

.PHONY: sync all test bench modbench demo target clean table braids braids-all braids-bench braids-ram plaits plaits-pitch drone drone-all gain fresp envshape verb sawprobe combpeaks fxequiv dirt
all: $(BUILD)/render $(BUILD)/bench $(BUILD)/test_osc $(BUILD)/render_braids

$(BUILD):
	mkdir -p $(BUILD)

# The generated sine table is a build input; regenerate it if the generator moved.
shared/fm1_sine_table.h: ../scripts/gen_sine_table.py
	python3 ../scripts/gen_sine_table.py

table: shared/fm1_sine_table.h

$(BUILD)/render: host/render.c $(SHARED) host/wav.c shared/fm1_sine_table.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ host/render.c $(SHARED) host/wav.c

$(BUILD)/bench: host/bench.c $(SHARED) shared/fm1_sine_table.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ host/bench.c $(SHARED)

$(BUILD)/test_osc: tests/test_osc.c $(SHARED) host/ref_osc.c shared/fm1_sine_table.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/test_osc.c $(SHARED) host/ref_osc.c $(LDLIBS)

# THE WHOLE LIBM PLAITS NEEDS, measured rather than listed: fabsf and sqrtf.
# Tested on the host because the ALGORITHM is the half that can be wrong in an
# interesting way; the device's codegen is exercised by the Plaits probe
# linking against it (scripts/measure-plaits-cycles.sh).
$(BUILD)/test_fastmath: tests/test_fastmath.c mi/fm1_fastmath.c mi/fm1_fastmath.h | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/test_fastmath.c mi/fm1_fastmath.c $(LDLIBS)

fastmath: $(BUILD)/test_fastmath
	./$(BUILD)/test_fastmath

$(BUILD)/test_comb: tests/test_comb.c $(ENG_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/test_comb.c $(LDLIBS)

# The envelope's block step against its own per-sample form. Header only: the
# claim is an equivalence inside fm1_env.h and linking the engine would only
# put Braids between the question and the answer.
$(BUILD)/test_env: tests/test_env.cc $(ENG_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) -o $@ tests/test_env.cc

# The held-key list. Header only, for the same reason test_env is: the claim
# is inside fm1_notestack.h and linking the engine would put Braids between
# the question and the answer. It is in `test:` below as well -- a test that
# builds and never runs is how the telemetry selftest rotted for a month.
$(BUILD)/test_notestack: tests/test_notestack.cc $(ENG_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) -o $@ tests/test_notestack.cc

# The MIDI transport, same deal: a pulse counter and a boundary, no audio and
# no instrument. The property it guards -- that arrival jitter does not move
# the commit -- is one nobody can hear going wrong by a few milliseconds, only
# by a whole bar, so it has to be arithmetic a test can read rather than
# something checked by ear on a rig.
$(BUILD)/test_transport: tests/test_transport.cc $(ENG_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) -o $@ tests/test_transport.cc

# Unlike the two C tests, this one links the whole engine: the bus and the
# limiter exist only inside Drone::Render, and having no test that went
# through it is what let the per-voice saturation defect survive this long.
$(BUILD)/test_mix: tests/test_mix.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ tests/test_mix.cc $(ENG_SRC) $(MI_SRC)

# OUT GAIN. Links the whole engine for the same reason test_mix does: the
# master stage exists only inside Drone::Render, and the claim that matters
# -- that the control's default renders BIT-IDENTICALLY to before it existed
# -- can only be made by rendering through it. -lm for the dBFS reporting;
# the engine itself stays integer.
$(BUILD)/test_level: tests/test_level.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ tests/test_level.cc $(ENG_SRC) $(MI_SRC) $(LDLIBS)

# Pure data and pure logic: no engine, no Braids, no libm. The expensive
# assertion here is reachability -- that every parameter in fm1_params.h can
# be found by a human turning a knob.
$(BUILD)/test_pages: tests/test_pages.c $(ENG_HDR) | $(BUILD)
	$(CC) $(CFLAGS) -o $@ tests/test_pages.c

# The MIDI CC address space. Links fm1_drone_c.cc -- which nothing on the
# host built until now -- because fm1_drone_midi_cc IS the thing under test:
# the map alone cannot tell you whether a CC reaches a parameter, only
# whether a table says it should. Everything here is driven through the real
# handler and read back through the real getter.
$(BUILD)/test_ccmap: tests/test_ccmap.cc $(ENG_DIR)/fm1_drone_c.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ tests/test_ccmap.cc $(ENG_DIR)/fm1_drone_c.cc $(ENG_SRC) $(MI_SRC)

# The (block, instance, control) address space. Links the engine for the same
# reason test_ccmap does: the claim is that a triple SET lands on exactly one
# of the 494 parameters and reads back through the real getter, which the
# address table alone cannot say. fm1_blocks.h's static asserts cover the
# counts; this covers the bijection they cannot express.
$(BUILD)/test_blocks: tests/test_blocks.cc $(ENG_DIR)/fm1_drone_c.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ tests/test_blocks.cc $(ENG_DIR)/fm1_drone_c.cc $(ENG_SRC) $(MI_SRC)

# The second-worker seam and its host double: the harness the render split is
# verified with, tested before anything depends on it. Links the engine only
# for the seam's storage (fm1_par / fm1_par_bind live in fm1_drone.cc so that
# nothing else needed a build change), not for any DSP.
#
# -pthread, and `make test-race` builds the same thing under ThreadSanitizer:
# "the output is the same" and "there is no data race" are different
# questions and neither answers the other.
$(BUILD)/test_par: tests/test_par.cc tests/par_double.cc shared/fm1_par.h $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -pthread -o $@ tests/test_par.cc $(ENG_SRC) $(MI_SRC)

$(BUILD)/test_par_tsan: tests/test_par.cc tests/par_double.cc shared/fm1_par.h $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) -O1 -g -fsanitize=thread -fno-exceptions -fno-rtti $(MI_INC) -pthread 	    -o $@ tests/test_par.cc $(ENG_SRC) $(MI_SRC)

# WHERE A NOTE LANDS INSIDE THE BLOCK. Links the whole engine for the reason
# test_mix does: the claim is about rendered audio -- the onsets in the
# output, not a number in a queue -- and nothing short of Drone::Render can
# produce one. -lm for the millisecond reporting; the engine stays integer.
$(BUILD)/test_jitter: tests/test_jitter.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ tests/test_jitter.cc $(ENG_SRC) $(MI_SRC) $(LDLIBS)

# The render split: the same scene, every worker mode, byte-identical or it
# is wrong. This is the test the split is allowed to ship on.
$(BUILD)/test_split: tests/test_split.cc tests/par_double.cc shared/fm1_par.h $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -pthread -o $@ tests/test_split.cc $(ENG_SRC) $(MI_SRC)

$(BUILD)/test_split_tsan: tests/test_split.cc tests/par_double.cc shared/fm1_par.h $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) -O1 -g -fsanitize=thread -fno-exceptions -fno-rtti $(MI_INC) -pthread -o $@ tests/test_split.cc $(ENG_SRC) $(MI_SRC)

.PHONY: test-race
test-race: $(BUILD)/test_par_tsan $(BUILD)/test_split_tsan
	./$(BUILD)/test_par_tsan
	@echo
	./$(BUILD)/test_split_tsan

test: $(BUILD)/test_osc $(BUILD)/test_comb $(BUILD)/test_env $(BUILD)/test_notestack $(BUILD)/test_transport $(BUILD)/test_mix $(BUILD)/test_level $(BUILD)/test_pages $(BUILD)/test_ccmap $(BUILD)/test_blocks $(BUILD)/test_jitter $(BUILD)/test_par $(BUILD)/test_split
	./$(BUILD)/test_osc
	@echo
	./$(BUILD)/test_comb
	@echo
	./$(BUILD)/test_env
	@echo
	./$(BUILD)/test_notestack
	@echo
	./$(BUILD)/test_transport
	@echo
	./$(BUILD)/test_mix
	@echo
	./$(BUILD)/test_level
	@echo
	./$(BUILD)/test_pages
	@echo
	./$(BUILD)/test_ccmap
	@echo
	./$(BUILD)/test_blocks
	@echo
	./$(BUILD)/test_jitter
	@echo
	./$(BUILD)/test_par
	@echo
	./$(BUILD)/test_split

bench: $(BUILD)/bench
	./$(BUILD)/bench

demo: $(BUILD)/render
	./$(BUILD)/render --hz 220 --sec 2 --out $(BUILD)/sine-220.wav
	./$(BUILD)/render --hz 220 --pm 110 --index 12000 --sec 2 --out $(BUILD)/fm-220x110.wav

# --- Braids ----------------------------------------------------------------
# Headers are listed explicitly: the pitch correction lives in fm1_braids.h, so
# a rule that depends only on .cc files silently keeps a stale binary after an
# edit there -- which cost a debugging cycle once already.
#
# shared/ IS IN THIS LIST, and leaving it out cost a month. Both vendored
# patches reach into it -- 0001 includes shared/fm1_core.h from random.h, 0002
# includes shared/fm1_clock.h from digital_oscillator.cc -- so an edit there
# changes what these targets compile while make sees nothing newer than the
# binary. That is exactly what happened: render_braids stopped LINKING on
# 2026-10-23 (ee3ff32, which introduced fm1_host_core_id) and make went on
# reporting "up to date", so check-all.sh's "render_braids builds" check passed
# every run for a month without ever compiling it. Deleting the binary was the
# only thing that exposed it.
MI_HDR := $(MI_DIR)/fm1_braids.h $(wildcard $(MI_DIR)/braids/*.h) \
          $(wildcard $(MI_DIR)/stmlib/*.h) $(wildcard $(MI_DIR)/stmlib/utils/*.h) \
          $(wildcard shared/*.h)

# fm1_host_core_id lives in the engine, and these two targets do not link it.
# host/core_id_host.c carries it for them; see the comment in that file.
MI_HOST  := host/core_id_host.c

$(BUILD)/render_braids: host/render_braids.cc host/wav.c host/wav.h $(MI_HOST) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/render_braids.cc $(MI_SRC) $(MI_HOST) host/wav.c

# The same slice for Plaits' string. Its reason for existing is the pitch:
# Plaits takes all of it from one constant, so one measured fundamental
# settles whether the 44.1 kHz patch is right. scripts/check-plaits-pitch.sh
# does the measuring.
$(BUILD)/render_plaits: host/render_plaits.cc host/wav.c host/wav.h $(MI_HOST) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/render_plaits.cc $(MI_SRC) $(MI_HOST) host/wav.c

plaits: $(BUILD)/render_plaits
	./$(BUILD)/render_plaits --note 48 --timbre 20000 --color 24000 --sec 4 \
	    --out $(BUILD)/plaits_string_drone.wav
	./$(BUILD)/render_plaits --note 48 --timbre 20000 --color 18000 --sec 4 \
	    --strike 700 --out $(BUILD)/plaits_string_plucked.wav

plaits-pitch: $(BUILD)/render_plaits
	../scripts/check-plaits-pitch.sh

# One drone note, for listening and for checking the pitch correction.
$(BUILD)/bench_braids: host/bench_braids.cc $(MI_HOST) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/bench_braids.cc $(MI_SRC) $(MI_HOST)

braids-bench: $(BUILD)/bench_braids
	./$(BUILD)/bench_braids

$(BUILD)/footprint: host/footprint.cc $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/footprint.cc $(MI_SRC)

braids-ram: $(BUILD)/footprint
	./$(BUILD)/footprint

# --- the drone engine -------------------------------------------------------
$(BUILD)/render_drone: host/render_drone.cc host/wav.c host/wav.h \
                       $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/render_drone.cc $(ENG_SRC) $(MI_SRC) host/wav.c

drone: $(BUILD)/render_drone
	./$(BUILD)/render_drone --preset drift --sec 20 --out $(BUILD)/drone-drift.wav

# Where the level goes: peak dBFS per gain configuration, engine only. Answers
# "is the instrument quiet, or is the signal chain after it quiet?", which a
# DAW meter at the far end of a jack and a mixer preamp cannot.
$(BUILD)/probe_gain: host/probe_gain.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/probe_gain.cc $(ENG_SRC) $(MI_SRC) -lm

gain: $(BUILD)/probe_gain
	./$(BUILD)/probe_gain

drone-all: $(BUILD)/render_drone
	@for p in $$(./$(BUILD)/render_drone --list | awk '{print $$1}'); do \
	    ./$(BUILD)/render_drone --preset $$p --sec 20 --restrike 4000 \
	        --out $(BUILD)/drone-$$p.wav; \
	done

braids: $(BUILD)/render_braids
	./$(BUILD)/render_braids --shape triple_saw --note 36 --timbre 20000 --sec 4 \
	    --out $(BUILD)/braids-triple_saw-36.wav

# Audition every candidate drone shape at the same note.
braids-all: $(BUILD)/render_braids
	@for s in $$(./$(BUILD)/render_braids --list); do \
	    ./$(BUILD)/render_braids --shape $$s --note 36 --timbre 20000 --sec 3 \
	        --out $(BUILD)/braids-$$s.wav; \
	done

# What a VOICE MODULATION DESTINATION costs per block, empty and routed.
#
# Two numbers, because it is two questions. An unrouted destination must cost
# a compare -- an empty matrix is what a new patch is, and sixteen
# destinations a voice may not stay cheap by assumption. A routed one costs
# whatever its setter costs, and the resonances are the ones worth knowing
# about: at 24 dB a resonance change re-solves the cascade correction.
#
# The slope is the argument, FP_12 (1) or FP_24 (2), because the two differ by
# a factor of five on exactly that destination.
modbench: $(BUILD)/modbench
	./$(BUILD)/modbench 1
	./$(BUILD)/modbench 2

$(BUILD)/modbench: host/modbench.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/modbench.cc $(ENG_SRC) $(MI_SRC)

target:
	./target/check.sh

clean:
	rm -rf $(BUILD)

# What the voice filter actually does, against what the knob says: passband
# gain and the real -3 dB corner per CUT setting, per slope. This is what
# showed the Chamberlin SVF dying at note 115 with the panel reading 12.5 kHz.
$(BUILD)/filter_resp: host/filter_resp.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/filter_resp.cc $(ENG_SRC) $(MI_SRC) -lm

fresp: $(BUILD)/filter_resp
	./$(BUILD)/filter_resp

# DOES THE DIRT DO WHAT DIRT IS FOR? Four claims, picked before the code was
# written: clean is bit-identical, the curve is odd-symmetric (no 2nd, no DC
# inside a feedback loop), the harmonics CLIMB with playing level, and the
# resonance squashes without collapsing the way FILTER.md gap 3 did.
$(BUILD)/dirt_probe: host/dirt_probe.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/dirt_probe.cc $(ENG_SRC) $(MI_SRC) -lm

dirt: $(BUILD)/dirt_probe
	./$(BUILD)/dirt_probe

# TEMPO SYNC: does the echo land on the beat, and does the subdivision
# change without a click. Needs the MI sources only because fm1_rack.h
# reaches the engine headers; it drives the rack alone, no voices.
$(BUILD)/sync_probe: host/sync_probe.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/sync_probe.cc $(ENG_SRC) $(MI_SRC) -lm

sync: $(BUILD)/sync_probe
	./$(BUILD)/sync_probe

# HOW MUCH OF THE DAC A PATCH USES. Not a gate stage -- it reports a
# distribution rather than asserting a claim, and the number it produces is
# an input to a decision about OUT GAIN, not a pass or a fail.
$(BUILD)/headroom: host/headroom.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/headroom.cc $(ENG_SRC) $(MI_SRC) -lm

headroom: $(BUILD)/headroom
	./$(BUILD)/headroom

# ANALOG against DIGITAL: the fall itself, sampled every tenth of the way
# down, so "same time, different shape" is checked rather than claimed.
$(BUILD)/env_shape: host/env_shape.cc $(ENG_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) -o $@ host/env_shape.cc

envshape: $(BUILD)/env_shape
	./$(BUILD)/env_shape

# Echo density, decay envelope and wet level for the reverb. The first
# reverb here passed every test in the suite and still sounded like a
# chirpy resonator, because nothing measured how DENSE the tail was.
$(BUILD)/verb_probe: host/verb_probe.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/verb_probe.cc $(ENG_SRC) $(MI_SRC) -lm

verb: $(BUILD)/verb_probe
	./$(BUILD)/verb_probe

# The standard measurement. One additive saw carries 40+ harmonics at exactly
# 1/n, so a single pass reads a block's transfer function at every one of them
# against a source whose level there is KNOWN rather than estimated. Reusable:
# saw_response() takes any one-sample-in/one-sample-out block, so filters,
# reverbs and every other effect get measured the same way. Self-checks
# against a pass-through first -- if that is not 0.00 dB at every harmonic,
# nothing the tool says about anything else means a thing.
#
# Headers only: the voice filter is header-inline, so this links no engine
# object and stays fast to rebuild.
$(BUILD)/saw_probe: host/saw_probe.cc $(ENG_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) -o $@ host/saw_probe.cc -lm

sawprobe: $(BUILD)/saw_probe
	./$(BUILD)/saw_probe

# Which harmonics a comb peaks at, per feedback sign. Header-only like
# saw_probe: fm1_comb.h is inline, so no engine object is linked.
$(BUILD)/comb_peaks: host/comb_peaks.cc $(ENG_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) -o $@ host/comb_peaks.cc -lm

combpeaks: $(BUILD)/comb_peaks
	./$(BUILD)/comb_peaks

# Block-form against per-sample-form rack: one checksum per build. Links the
# whole engine, like verb_probe, because the rack only exists inside
# Drone::Render. Build it again with -DFM1_FX_FORCE_SLOW and compare.
$(BUILD)/fx_equiv: host/fx_equiv.cc $(ENG_SRC) $(ENG_HDR) $(MI_SRC) $(MI_HDR) | $(BUILD)
	$(CXX) $(MI_FLAGS) $(MI_INC) -o $@ host/fx_equiv.cc $(ENG_SRC) $(MI_SRC) -lm

fxequiv: $(BUILD)/fx_equiv
	./$(BUILD)/fx_equiv
