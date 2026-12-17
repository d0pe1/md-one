/* SPDX-License-Identifier: MIT
 *
 * HOW MUCH OF THE CONVERTER A PATCH ACTUALLY USES.
 *
 * WHY THIS EXISTS. The hiss on the main TRS output is analog and
 * downstream of the DAC -- R'LYEH measured exactly that on this same
 * silicon and the same board, with a pre-DAC tap: 8-12 kHz sits at
 * -126 dBFS in the render buffer, which is the measurement floor. Nothing
 * in the DSP makes it. That has two consequences and they decide what this
 * file does:
 *
 *   * NO AMOUNT OF DSP WORK REMOVES IT. It is born after the last sample
 *     we write. Turning MASTER down makes it MORE audible, not less,
 *     because MASTER is applied before the point where the noise appears.
 *   * THE ONLY LEVER IS HOW MUCH SIGNAL WE HAND THE CONVERTER. Every dB a
 *     patch leaves unused is paid for twice: once in the converter's own
 *     resolution, and again in whatever analog stage has to make it back
 *     up, which lifts its noise floor along with the signal.
 *
 * SO THE QUESTION IS NOT "IS THERE NOISE" BUT "WHO IS QUIET". MD-One
 * already has the control R'LYEH had to add -- G_GAIN, "OUT GAIN", unity
 * to +12.0 dB, linear in decibels, stored in g[] and therefore carried per
 * patch, default 0 so nothing that already exists changes loudness. What
 * is missing is knowing what to set it to, which is a measurement and not
 * an opinion. This is the measurement.
 *
 * WHY A SURVEY AND NOT ONE NUMBER. R'LYEH tried a global +6 dB first and
 * its output tests refused it: a loud patch went from -3.6 dB of headroom
 * to asking the ceiling for +2.4. The calibration is not generous, it is
 * correct, and it is correct FOR THE LOUD CASE. Any room that exists
 * belongs to quiet patches only -- which is a claim about a DISTRIBUTION,
 * so a distribution is what gets printed.
 *
 * READ THE CREST FACTOR, NOT JUST THE PEAK. A patch with 1 dB of peak
 * headroom and 12 dB of crest has no room at the top and is still quiet on
 * average; turning OUT GAIN up on it buys nothing but clipping. That is
 * the case a peak reading alone gets wrong, so both are printed and the
 * recommendation is made from the peak.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

#include "../engine/fm1_drone.h"

#define SR     44100u
#define BLOCK  256u

static int16_t *buf;

/* The OUT GAIN step that gets `peak_db` closest to -1 dBFS without going
 * over, asked of the engine's own table rather than recomputed from the
 * formula beside it -- a second statement of the curve is free to disagree
 * with the first the day either one moves. */
static uint8_t gain_for(double peak_db)
{
    double want = -1.0 - peak_db;               /* dB of boost we could use */
    uint8_t best = 0;
    if (want <= 0.0) return 0;
    for (uint32_t v = 0; v < 128u; v++) {
        double g = 20.0 * log10((double)FM1_GAIN_Q12[v] / 4096.0);
        if (g <= want) best = (uint8_t)v;
    }
    return best;
}

struct Result { double peak_db, rms_db, clip_pct; uint8_t gain; };

static Result measure(fm1::Drone &d, uint32_t secs, uint32_t restrike_ms)
{
    uint32_t frames = SR * secs;
    uint32_t rs = restrike_ms ? restrike_ms * SR / 1000u : 0u;
    uint32_t next = rs;
    double   sum = 0.0;
    int32_t  pk = 0;
    uint32_t clipped = 0;

    for (uint32_t i = 0; i < frames; i += BLOCK) {
        uint32_t n = (frames - i < BLOCK) ? frames - i : BLOCK;
        if (rs && i >= next) {
            for (uint8_t v = 0; v < FM1_VOICES; v++) d.Strike(v);
            next += rs;
        }
        /* CLEARED EVERY BLOCK, because Drone::Render ADDS into the buffer
         * rather than writing it: the master chain ends in
         * `out[i] = sat(out[i] + s)`. render_drone.cc never noticed --
         * it renders successive slices of one calloc'd buffer, so every
         * region it hands over is already zero. Reusing a single block
         * buffer without clearing accumulates instead, and the first
         * version of this file did exactly that: it reported all eighty
         * patches pinned at 0.0 dBFS with 87% of samples at the rail,
         * which is a runaway sum and not a loudness measurement. */
        memset(buf, 0, sizeof(int16_t) * 2u * n);
        d.Render(buf, n);
        for (uint32_t k = 0; k < n * 2u; k++) {
            int32_t s = buf[k];
            if (s < 0) s = -s;
            if (s > pk) pk = s;
            /* AT THE RAIL, which is the number that decides. A patch
             * pinned here is not "loud", it is being shaped by
             * fm1_soft_clip on those samples -- and that shaping is what
             * ducks a delay tail under a loud dry signal. */
            if (s >= 32767) clipped++;
            sum += (double)buf[k] * (double)buf[k];
        }
    }
    Result r;
    r.peak_db = pk ? 20.0 * log10((double)pk / 32768.0) : -144.0;
    r.rms_db  = 20.0 * log10(sqrt(sum / (double)(frames * 2u)) / 32768.0);
    r.clip_pct = 100.0 * (double)clipped / (double)(frames * 2u);
    r.gain    = gain_for(r.peak_db);
    return r;
}

/* A RANDOM PATCH, seeded so a surprising row can be reproduced.
 *
 * Deliberately NOT uniform over every parameter: a patch with every knob
 * random is mostly silence and noise, and surveying that would describe a
 * population nobody plays. The ranges below are the ones the shipped
 * presets move in, which is the population the recommendation is for. */
static uint32_t rng;
static uint32_t nxt(void) { rng = rng * 1103515245u + 12345u; return rng >> 16; }
static uint8_t  pick(uint8_t lo, uint8_t hi)
{ return (uint8_t)(lo + nxt() % (uint32_t)(hi - lo + 1u)); }

static void randomise(fm1::Drone &d, int struck)
{
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        d.SetParam(v, P_SHAPE,  pick(0, 46));
        d.SetParam(v, P_TIMBRE, pick(0, 127));
        d.SetParam(v, P_COLOR,  pick(0, 127));
        d.SetParam(v, P_DETUNE, pick(48, 80));
        /* ONE LEAD AND TWO SUPPORTING, which is what every shipped
         * preset does: 104/72/58, 96/76/64, 104/92/22, 96/80/56. Three
         * voices at pick(80,127) was the first version of this and it
         * railed all eighty patches at exactly 0.0 dBFS with 0.4 dB of
         * crest -- a population nobody would ever dial, measured to four
         * significant figures. Gotcha 8. */
        static const uint8_t LVL_LO[3] = { 90, 55, 20 };
        static const uint8_t LVL_HI[3] = { 110, 80, 60 };
        d.SetParam(v, P_LEVEL,  pick(LVL_LO[v % 3], LVL_HI[v % 3]));
        d.SetParam(v, P_PAN,    pick(0, 127));
        /* A DRONE HAS NO STRIKES IN IT, which is the distinction R'LYEH's
         * survey drew and the reason its two populations sat 10-16 dB
         * apart. Sustain high and release long is what makes a voice a
         * drone rather than an event. */
        d.SetParam(v, P_SUSTAIN, struck ? pick(0, 40)  : pick(100, 127));
        d.SetParam(v, P_RELEASE, struck ? pick(20, 60) : pick(90, 127));
        /* BOTH POPULATIONS ARE GATED ON. Strike() re-excites the
         * impulse-driven shapes and does NOT open the envelope -- a
         * struck population built from Strike alone measured -144 dBFS,
         * i.e. silence, across all forty. What makes one of these a
         * struck patch is the ENVELOPE (low sustain, short release) plus
         * the restrike in measure(), not the gate. */
        d.NoteOn(v, (uint8_t)(36 + 7 * v), 100);
    }
}

int main(int argc, char **argv)
{
    uint32_t n = 40;
    if (argc > 1) n = (uint32_t)atoi(argv[1]);
    buf = (int16_t *)malloc(sizeof(int16_t) * 2u * BLOCK);
    if (!buf) return 1;

    printf("OUT GAIN headroom survey -- %u drone patches, %u struck\n\n", n, n);
    printf("  The hiss on the TRS is analog and downstream (R'LYEH measured\n"
           "  -126 dBFS pre-DAC on this silicon). The only lever is how much\n"
           "  of the converter a patch uses. OUT GAIN reaches +12.0 dB and is\n"
           "  stored per patch; this says who has room for it.\n\n");

    struct { const char *name; int struck; } POP[] = { { "drone", 0 },
                                                       { "struck", 1 } };
    for (unsigned p = 0; p < 2; p++) {
        double pk_sum = 0, pk_min = 999, pk_max = -999, cr_sum = 0, cl_sum = 0;
        uint32_t with_room = 0, gain_sum = 0, at_rail = 0;

        rng = 20261217u + p;                    /* seeded: reproducible */
        for (uint32_t i = 0; i < n; i++) {
            fm1::Drone d;
            d.Init();
            randomise(d, POP[p].struck);
            Result r = measure(d, 4u, POP[p].struck ? 1000u : 0u);
            double crest = r.peak_db - r.rms_db;
            pk_sum += r.peak_db; cr_sum += crest; cl_sum += r.clip_pct;
            if (r.clip_pct > 0.01) at_rail++;
            if (r.peak_db < pk_min) pk_min = r.peak_db;
            if (r.peak_db > pk_max) pk_max = r.peak_db;
            if (r.gain > 0) { with_room++; gain_sum += r.gain; }
        }
        printf("  %-7s peak %6.1f dBFS mean (%.1f .. %.1f), crest %4.1f dB mean\n",
               POP[p].name, pk_sum / n, pk_min, pk_max, cr_sum / n);
        printf("          %u of %u clip (mean %.2f%% of samples at the rail)\n",
               at_rail, n, cl_sum / n);
        printf("          %u of %u have room for OUT GAIN", with_room, n);
        if (with_room)
            printf(", mean step %u (+%.1f dB)",
                   gain_sum / with_room,
                   20.0 * log10((double)FM1_GAIN_Q12[gain_sum / with_room] / 4096.0));
        printf("\n\n");
    }

    /* THE LOUD CASE IS THE ONE THAT DECIDES. A global boost is admissible
     * only if the loudest patch in the population still has room for it,
     * which is the test R'LYEH's output suite applied and failed. */
    printf("  A global boost is admissible only up to the LOUDEST patch's\n"
           "  headroom -- anything beyond buys quiet patches a better noise\n"
           "  floor by clipping loud ones. That is why OUT GAIN is stored\n"
           "  per patch rather than raised once for everybody.\n");

    free(buf);
    return 0;
}
