/* SPDX-License-Identifier: MIT
 *
 * Render the Plaits string to a WAV on the host, at the FM-1's sample rate.
 *
 *   build/render_plaits --note 60 --timbre 20000 --color 20000 --sec 4
 *
 * The same vertical slice dsp/host/render_braids.cc is: the same vendored MI
 * DSP that compiles for pi32v2, through our adapter, at 44.1 kHz, so it can
 * be heard and measured without a device in the loop.
 *
 * WHAT THIS IS ACTUALLY FOR, and it is one question above all others: IS THE
 * PITCH RIGHT. Braids arrived an octave and a third out because its tables
 * were generated for 96 kHz, and three separate shapes then turned out to be
 * wrong in ways nobody heard for a month. Plaits takes its pitch from a
 * single constant -- a0 in plaits/dsp/dsp.h, which
 * dsp/mi/patches/0005-plaits-sample-rate.patch sets -- so one measured
 * fundamental settles the whole question. scripts/check-plaits-pitch.sh does
 * the measuring; this only makes the sound.
 *
 * --strike is as much to listen to as to measure. At 0 the string is
 * continuously excited and drones; set, the adapter switches the dust off for
 * one period and lets the noise burst through, so the note gets a real
 * attack. Both are upstream code paths (see PlaitsStringVoice::Strike), and
 * sequencing them is the only behaviour in this port that is ours rather than
 * Emilie's -- which makes it the part most worth hearing.
 */
#include "../mi/fm1_plaits.h"
#include "wav.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SR    44100u
#define BLOCK 256u          /* the FM-1's audio ISR block */

static void usage(void)
{
    fprintf(stderr,
        "usage: render_plaits [--note N] [--timbre 0..32767] [--color 0..32767]\n"
        "                     [--vel 0..127] [--sec S] [--strike MS] [--out FILE]\n"
        "  --timbre  BRIGHT: excitation colour and harmonic content\n"
        "  --color   DAMP:   how long it rings; near the top it never decays\n"
        "  --strike  re-pluck every MS milliseconds; 0 = drone, never plucked\n");
}

int main(int argc, char **argv)
{
    const char *out = "plaits_string.wav";
    int note = 48, timbre = 16384, color = 16384, vel = 100;
    int secs = 4, strike_ms = 0;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        int last = (i + 1 >= argc);
        if      (!strcmp(a, "--note")   && !last) note      = atoi(argv[++i]);
        else if (!strcmp(a, "--timbre") && !last) timbre    = atoi(argv[++i]);
        else if (!strcmp(a, "--color")  && !last) color     = atoi(argv[++i]);
        else if (!strcmp(a, "--vel")    && !last) vel       = atoi(argv[++i]);
        else if (!strcmp(a, "--sec")    && !last) secs      = atoi(argv[++i]);
        else if (!strcmp(a, "--strike") && !last) strike_ms = atoi(argv[++i]);
        else if (!strcmp(a, "--out")    && !last) out       = argv[++i];
        else { usage(); return 2; }
    }

    uint32_t frames = SR * (uint32_t)secs;
    int16_t *buf = (int16_t *)malloc((size_t)frames * sizeof *buf);
    if (!buf) { fprintf(stderr, "render_plaits: out of memory\n"); return 1; }

    fm1::PlaitsStringVoice v;
    v.Init();
    v.set_pitch(fm1::plaits_pitch_from_midi(note));
    v.set_parameters((int16_t)timbre, (int16_t)color);
    v.set_accent((uint8_t)vel);

    /* On the block boundary nearest each interval, which is how the firmware
     * does it: MIDI note-on is handled in the main loop and the audio ISR
     * sees the flag on its next block. Same as render_braids. */
    uint32_t strike_frames = (strike_ms > 0)
                           ? (uint32_t)strike_ms * SR / 1000u : 0u;
    uint32_t next_strike = 0;
    int strikes = 0;

    for (uint32_t i = 0; i < frames; i += BLOCK) {
        if (strike_frames && i >= next_strike) {
            v.Strike();
            next_strike += strike_frames;
            strikes++;
        }
        uint32_t n = (frames - i < BLOCK) ? frames - i : BLOCK;
        v.Render(buf + i, n);
    }

    /* Reported, not asserted. The limiter leaves 0.8 of headroom in the
     * steady state, so a peak at full scale means its attack was outrun --
     * worth knowing, not worth failing on, and the clamp in the adapter has
     * already made sure it is a clamp rather than a wrapped sign flip. */
    int32_t peak = 0;
    for (uint32_t i = 0; i < frames; i++) {
        int32_t a = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (a > peak) peak = a;
    }

    int rc = wav_write(out, buf, frames, SR, 1);
    if (rc == 0)
        printf("%s: %u frames at %u Hz, note %d, peak %d (%.1f%% of full "
               "scale), %d strike%s\n",
               out, frames, SR, note, (int)peak, 100.0 * peak / 32767.0,
               strikes, strikes == 1 ? "" : "s");
    else
        fprintf(stderr, "render_plaits: could not write %s\n", out);

    free(buf);
    return rc;
}
