/* SPDX-License-Identifier: MIT
 *
 * Adapter between Mutable Instruments' Plaits string model and the FM-1.
 *
 * This file is ours. The DSP it drives is Emilie Gillet's, vendored unmodified
 * under MIT in dsp/mi/plaits (see dsp/mi/PROVENANCE_PLAITS.md and
 * scripts/vendor-plaits.sh). Same arrangement as dsp/mi/fm1_braids.h, and for
 * the same reason: the vendored tree stays byte-identical to upstream and can
 * be re-pulled without losing our changes.
 *
 * --- WHY THIS EXISTS, AND WHY IT DID NOT UNTIL NOW ------------------------
 *
 * docs/BRAIDS_PORT.md ruled Plaits out: "It links. It does not run." The
 * measurement behind that verdict linked libcompiler_rt.a, so every float
 * add was a 130-instruction __addsf3 call. The chip has a hardware FPU and
 * the compiler flag to reach it was simply missing from firmware/tools/
 * build.py. Re-measured with -mcpu=r3 -mfprev1 the string engine costs about
 * 23 MIPS of the device's 204, and the whole libm it needs is fabsf.
 *
 * ON THE DEVICE IT IS CHEAPER THAN THAT SOUNDS. Three voices of this shape
 * sounding measure 23.1% of the audio budget on FM-1_971, against TRIPLE
 * SAW's 22.5% -- six tenths of a point, where the emulator predicted three.
 * The emulator overstates it because Braids' digital shapes read 55 KB of
 * wavetables out of XIP flash while this reads 5 KB of delay lines out of
 * RAM, which an instruction count cannot see. docs/BRAIDS_PORT.md carries
 * both tables and the warning not to rank shapes with the emulator again.
 *
 * --- IT IS A StringVoice, NOT A StringEngine ------------------------------
 *
 * Plaits' StringEngine is THREE StringVoices behind a round-robin allocator,
 * so a newly struck note does not cut off the one still ringing. The FM-1's
 * drone engine already has three independent voices with their own envelopes;
 * that allocator would be a second, worse copy of something we have, at three
 * times the cost and three times the RAM. One String per drone voice.
 *
 * --- THE THREE-KNOBS-INTO-TWO PROBLEM -------------------------------------
 *
 * Plaits gives the string three macro controls; Braids gives two, and the
 * engine's parameter block, CC map, patch format and screen all speak Braids'
 * two. Upstream's StringEngine maps them
 *
 *     harmonics  -> structure     the bridge non-linearity
 *     timbre^2   -> brightness    excitation colour and harmonic content
 *     morph      -> damping       how long it rings
 *
 * We keep the bottom two, in the same order and with the same squaring, and
 * STRUCTURE is the one that has nowhere to go. It is fixed at kStringStructure
 * below.
 *
 * THAT IS A GAP, NOT A DESIGN. The honest fix is a third oscillator parameter
 * -- P_STRUCT -- and the moment to add it is the PATCH_MAGIC bump the macros
 * work already needs, because both are patch-format changes and doing them in
 * one migration is cheaper than two. Until then this comment is the record of
 * what the shape cannot currently reach.
 *
 * --- SAMPLE RATE: NOT A REPEAT OF BRAIDS ----------------------------------
 *
 * Braids' rate bugs came from constants baked into digital_oscillator.cc where
 * no table generator could see them. Every rate dependency on this path is
 * symbolic in plaits/dsp/dsp.h instead, so the whole correction is two
 * numbers -- dsp/mi/patches/0005-plaits-sample-rate.patch, whose preamble
 * carries the file-by-file audit that establishes it.
 *
 * In particular there is NO chunk-size correction here, and fm1_braids.h's
 * alternating 12/10 has no counterpart. Braids needed it because the struck
 * bell's decay runs once per RENDER CALL, so the call rate is an audible time
 * constant. Nothing in String works that way: everything outside its sample
 * loop is parameter computation, and the one genuinely per-block object --
 * stmlib::ParameterInterpolator smoothing the delay time -- smooths over
 * `size` samples either way, so at 24 samples it is 24 samples here as it is
 * upstream. It lasts 9% longer in wall-clock and that is the whole effect.
 */
#ifndef FM1_PLAITS_H
#define FM1_PLAITS_H

#include <stdint.h>
#include <stddef.h>

#include "plaits/dsp/physical_modelling/string_voice.h"
#include "stmlib/dsp/limiter.h"

namespace fm1 {

/* How many samples to ask StringVoice::Render for at a time.
 *
 * 24 is plaits::kMaxBlockSize, the bound its own working buffers are sized
 * for. Unlike Braids there is no reason to go below it -- see the note on
 * chunk sizes in the header comment -- so we use the whole thing and pay the
 * call overhead once every 24 samples instead of once every 11. */
const size_t kPlaitsChunk = 24;

/* The String's two delay lines, which are all StringVoice allocates:
 * kDelayLineSize floats plus kDelayLineSize/4. stmlib::BufferAllocator is a
 * bump allocator with no per-allocation overhead and no alignment padding, so
 * this is exact rather than generous -- Init() checks what is left over and
 * the check is expected to read zero.
 *
 * A float array, not uint8_t: Allocate<float>() hands back the raw bump
 * pointer, so the arena's own alignment is the alignment the delay lines get.
 *
 * WHY EXACTNESS MATTERS HERE. dsp/target/probe_plaits.cc records what an
 * arena that is too small does: Allocate returns NULL, the engine stores the
 * null pointer without checking, and the first Render jumps to address zero.
 * There is no diagnostic between those two events, which is why Init() below
 * has an assertion rather than a comment. */
const size_t kPlaitsStringArenaFloats = plaits::kDelayLineSize
                                      + plaits::kDelayLineSize / 4;

/* The bridge non-linearity's DEFAULT, now that P_STRUCT exists and the
 * header note above is history.
 *
 * 0.25 is deliberately the DEAD ZONE: String::ProcessInternal treats
 * 0.24..0.26 as exactly zero non-linearity, taking neither the curved-bridge
 * nor the dispersion branch. That is the plain Karplus-Strong string, which
 * is both the most useful single point in the range and the cheapest -- the
 * dispersion branch adds an all-pass read and a filtered noise source per
 * sample. FM1_PDEF[P_STRUCT] defaults to 32, which is 32/127 = 0.2520 and
 * lands inside that zone, so a patch that never touches the knob sounds
 * exactly as shape 48 did when it shipped with this as a constant. */
const float kStringStructure = 0.25f;

/* Pitch is in 1/128 of a semitone, as Braids' is, so that the drone engine's
 * pitch arithmetic needs no second spelling. */
const int16_t kPlaitsPitchPerSemitone = 128;

class PlaitsStringVoice {
 public:
    void Init();

    /* MIDI note in 1/128 semitone (note 60 == 7680), matching BraidsVoice.
     * No sample-rate correction on the way in: plaits::NoteToFrequency derives
     * everything from a0, which the vendored dsp.h already holds at 44.1 kHz. */
    void set_pitch(int16_t pitch);

    /* TIMBRE and COLOR, 0..32767, the engine's existing two macro parameters.
     * TIMBRE is squared on the way in, as upstream's StringEngine squares its
     * own, so the useful part of the range is not crowded into the top third. */
    void set_parameters(int16_t timbre, int16_t color);

    /* STRUCTURE, 0..32767, from P_STRUCT. Below about 0.24 it curves the
     * bridge; above about 0.26 it disperses; between the two String runs
     * linear. Those are two different effects rather than two signs of one,
     * which is why the parameter is a plain 0..127 knob and not bipolar. */
    void set_structure(int16_t structure);

    /* MIDI velocity 0..127 -> Plaits' accent. Accent lifts brightness and
     * damping by a quarter of their remaining range and scales the excitation,
     * so a soft note is darker and shorter as well as quieter -- which is the
     * behaviour a string has and a wavetable does not. */
    void set_accent(uint8_t velocity);

    /* Pluck. The string is CONTINUOUSLY EXCITED by default, because three
     * always-on voices is what this engine is, and a continuously excited
     * string is the sound that justifies having one at all.
     *
     * Strike() does not replace that; it interrupts it. For the length of one
     * excitation burst -- 1/f0 samples, which is one period, the same figure
     * StringVoice computes for itself -- the dust is switched off and the
     * noise burst plays, so the note has a real attack transient. Then the
     * dust resumes underneath and the string keeps singing.
     *
     * Both are upstream code paths; what is ours is sequencing them. Upstream
     * picks one or the other from whether a trigger is patched. */
    void Strike();

    /* Any number of samples; chunked to kPlaitsChunk internally. */
    void Render(int16_t *out, size_t n);

 private:
    void RenderChunk(size_t n);

    plaits::StringVoice voice_;

    /* Upstream runs this engine through a LIMITER rather than a fixed output
     * gain -- plaits/dsp/voice.cc registers it with a negative out_gain, which
     * is ChannelPostProcessor's flag for exactly that. The reason is audible:
     * with damping above 0.95 String crossfades to infinite decay, and under
     * continuous excitation the energy climbs until its internal
     * CONSTRAIN(s, -20, +20) catches it. A plain scale to int16 would clip by
     * 26 dB there. stmlib::Limiter is one float of state and a fabsf. */
    stmlib::Limiter limiter_;

    float arena_[kPlaitsStringArenaFloats];

    /* StringVoice wants three buffers and ACCUMULATES into two of them:
     * String::Process does `*out++ +=` and the excitation is summed into aux.
     * They are cleared before every chunk, which is also why aux cannot simply
     * alias temp. Per voice, not shared: the drone engine renders voices on
     * both cores, so two of these can be live at once. */
    float temp_[kPlaitsChunk];
    float sig_[kPlaitsChunk];
    float aux_[kPlaitsChunk];

    int16_t buf_[kPlaitsChunk];     /* the chunk, converted, waiting to be served */
    size_t  avail_;
    size_t  pos_;

    float f0_;                      /* cycles per sample, not Hz */
    float brightness_;
    float damping_;
    float structure_;
    float accent_;

    /* Samples of excitation burst still owed to a Strike(). While this is
     * non-zero the voice runs un-sustained so the burst is the excitation. */
    size_t pluck_remaining_;
    bool   trigger_;                /* consumed by the next chunk */
};

/* MIDI note number -> Plaits-adapter pitch, same units as Braids'. */
inline int16_t plaits_pitch_from_midi(int note)
{
    return (int16_t)(note * kPlaitsPitchPerSemitone);
}

}  // namespace fm1

#endif  /* FM1_PLAITS_H */
