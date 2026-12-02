/* SPDX-License-Identifier: MIT */
#include "fm1_plaits.h"

#include "plaits/dsp/engine/engine.h"   /* NoteToFrequency, and a0 with it */
#include "stmlib/utils/buffer_allocator.h"

namespace fm1 {

void PlaitsStringVoice::Init()
{
    stmlib::BufferAllocator allocator(arena_, sizeof arena_);
    voice_.Init(&allocator);

    /* The arena is sized to be EXACTLY consumed, so anything left over means
     * the delay lines changed size upstream and the constant in the header no
     * longer describes them. There is no assert() in this build and no way to
     * print, so the failure is made loud the only way it can be: if the arena
     * were ever too SMALL, Allocate returns NULL, StringVoice stores the null
     * pointer unchecked, and the first Render jumps to address zero --
     * precisely the fault dsp/target/probe_plaits.cc spent an afternoon on.
     * Catching it here costs one compile-time comparison.
     *
     * static_assert rather than a runtime check because both sides are
     * constants: this cannot become false at run time, only at vendor time. */
    static_assert(kPlaitsStringArenaFloats
                      == plaits::kDelayLineSize + plaits::kDelayLineSize / 4,
                  "Plaits' delay lines changed size -- re-derive "
                  "kPlaitsStringArenaFloats from string.h before shipping");

    limiter_.Init();

    for (size_t i = 0; i < kPlaitsChunk; i++) {
        temp_[i] = 0.0f;
        sig_[i]  = 0.0f;
        aux_[i]  = 0.0f;
        buf_[i]  = 0;
    }
    avail_ = 0;
    pos_   = 0;

    /* A0, quietly, rather than zero: f0 reaches String as a divisor
     * (remaining_noise_samples_ is 1.0f / f0) and a zero would be an
     * infinity on the first block if Render ran before set_pitch. */
    f0_         = plaits::NoteToFrequency(45.0f);
    brightness_ = 0.5f;
    damping_    = 0.5f;
    structure_  = kStringStructure;
    accent_     = 0.5f;

    pluck_remaining_ = 0;
    trigger_         = false;
}

void PlaitsStringVoice::set_pitch(int16_t pitch)
{
    /* NoteToFrequency CONSTRAINs the note itself, so no clamping here. */
    f0_ = plaits::NoteToFrequency((float)pitch * (1.0f / 128.0f));
}

void PlaitsStringVoice::set_parameters(int16_t timbre, int16_t color)
{
    const float t = (float)timbre * (1.0f / 32767.0f);
    /* Squared, as plaits::StringEngine squares its own timbre before passing
     * it as brightness. Without it the first two thirds of the knob are one
     * sound. */
    brightness_ = t * t;
    damping_    = (float)color * (1.0f / 32767.0f);
}

void PlaitsStringVoice::set_structure(int16_t structure)
{
    structure_ = (float)structure * (1.0f / 32767.0f);
}

void PlaitsStringVoice::set_accent(uint8_t velocity)
{
    accent_ = (float)velocity * (1.0f / 127.0f);
}

void PlaitsStringVoice::Strike()
{
    /* One period of excitation burst, which is the figure StringVoice::Render
     * computes for itself (`remaining_noise_samples_ = 1.0f / f0`). Mirrored
     * here rather than read, because it is private -- and the two agree by
     * construction since both derive from the same f0_.
     *
     * Capped. At the very bottom of the range one period is over a thousand
     * samples, and a burst that long stops being an attack and becomes the
     * sound; 1/f0 at the lowest note String's delay line can hold (43.1 Hz) is
     * 1024 samples, so the cap only bites below where the model is already
     * falling back to its upsampler. */
    const float period = 1.0f / f0_;
    size_t n = period > 1024.0f ? 1024u : (size_t)period;

    pluck_remaining_ = n;
    trigger_         = true;
}

void PlaitsStringVoice::RenderChunk(size_t n)
{
    /* String::Process accumulates -- `*out++ +=` -- and StringVoice sums the
     * excitation into aux the same way. Both must start at zero or the
     * previous chunk leaks into this one as a rising DC-like offset. */
    for (size_t i = 0; i < n; i++) {
        sig_[i] = 0.0f;
        aux_[i] = 0.0f;
    }

    /* Un-sustained only for as long as a Strike() still owes burst samples;
     * continuously excited the rest of the time. See Strike()'s note. */
    const bool sustain = (pluck_remaining_ == 0);

    voice_.Render(sustain, trigger_, accent_, f0_,
                  structure_, brightness_, damping_,
                  temp_, sig_, aux_, n);

    trigger_ = false;
    if (pluck_remaining_ != 0)
        pluck_remaining_ = pluck_remaining_ > n ? pluck_remaining_ - n : 0;

    /* Upstream's ChannelPostProcessor for a negative out_gain: limit at unity
     * pre-gain, then scale. Its own 0.8 of headroom is inside Process(). */
    limiter_.Process(1.0f, sig_, n);

    for (size_t i = 0; i < n; i++) {
        /* The limiter bounds this to +-0.8 in the steady state, but its peak
         * follower has an attack time, so a transient can outrun it for a few
         * samples. Clamp rather than let the cast wrap: a wrapped int16 is a
         * full-scale sign flip, which is the loudest possible way to be
         * wrong.
         *
         * HOW OFTEN THAT HAPPENS, MEASURED rather than hoped: over four
         * seconds at note 48, TIMBRE 20000, COLOR 24000, 34 samples of
         * 176,400 reach the clamp -- 0.019%, scattered, with RMS at
         * -10.6 dBFS. Braids' own PLUCKED shape through the same host render
         * clamps 13 samples at -15.4 dBFS, and TRIPLE SAW peaks at 98.4% of
         * full scale. So this sits in the middle of what the engine's
         * oscillators already do; it is not a level that wants correcting,
         * and the figures are here so that nobody corrects it. The gain is
         * upstream's too -- plaits/dsp/voice.cc scales a limited channel by
         * the full 32767. */
        float s = sig_[i] * 32767.0f;
        if (s >  32767.0f) s =  32767.0f;
        if (s < -32768.0f) s = -32768.0f;
        buf_[i] = (int16_t)s;
    }
}

void PlaitsStringVoice::Render(int16_t *out, size_t n)
{
    /* Same shape as BraidsVoice::Render: buffer across calls so the caller can
     * ask for any length, since the audio ISR hands us 256 frames and
     * StringVoice must never be asked for more than kMaxBlockSize. */
    size_t done = 0;
    while (done < n) {
        if (avail_ == 0) {
            RenderChunk(kPlaitsChunk);
            avail_ = kPlaitsChunk;
            pos_   = 0;
        }
        size_t take = n - done;
        if (take > avail_) take = avail_;
        for (size_t i = 0; i < take; i++) out[done + i] = buf_[pos_ + i];
        pos_   += take;
        avail_ -= take;
        done   += take;
    }
}

}  // namespace fm1
