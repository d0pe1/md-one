/* SPDX-License-Identifier: MIT
 *
 * DOES THE DIRT DO WHAT DIRT IS FOR?
 *
 * docs/BUG_FAMILIES.md item 9 is the reason this file exists and the reason it measures
 * what it measures. The first reverb in this engine passed seven assertions
 * -- it made a tail, honoured DECAY and DAMP, decorrelated its sides, stayed
 * bounded, agreed across both code paths -- and sounded like "a broken
 * chirpy resonator mess", because nothing measured echo density. A saturator
 * can fail the same way: it is trivial to write one that adds harmonics, is
 * bounded, is stable, and still sounds like a fuzz pedal bolted to the side
 * of a clean filter.
 *
 * So the axis is picked FIRST, and it is four things:
 *
 *   1. CLEAN IS UNTOUCHED. dirt 0 is bit-identical to the filter that
 *      shipped. Not "close" -- identical, sample for sample. Every FILTER.md
 *      claim A1..A14 rests on that code path and none of them are re-run
 *      here; this is what entitles them to stay true.
 *   2. IT IS ODD-SYMMETRIC. Third and fifth harmonics, no second, no DC.
 *      A second harmonic means the curve is asymmetric, and asymmetry
 *      INSIDE a feedback loop is a DC offset the integrator accumulates
 *      every pass -- gotcha 10 in a different hat.
 *   3. IT RESPONDS TO LEVEL. This is the one that separates character from
 *      a distortion box. If a quiet note and a loud note come out with the
 *      same harmonic ratio, the effect is a waveshaper and the player
 *      cannot play it. The ratio must CLIMB with input amplitude.
 *   4. THE RESONANCE SQUASHES, IT DOES NOT COLLAPSE. FILTER.md gap 3 was
 *      exactly this failure the other way round: a hard ceiling in the
 *      middle of the loop made the resonant peak FALL as the player played
 *      harder, +38.06 dB at amplitude 200 against +14.48 at 8000. Dirt must
 *      compress the peak, not delete it.
 *
 * Plus the obvious safety one: it must stay bounded and must not ring for
 * ever. Gap 5 already records a 5-10 LSB limit cycle at RES 127 on the clean
 * filter; dirt must not grow it.
 */
#include "../engine/fm1_drone.h"      /* pulls fm1_filter.h, and fm1_tpt.h under it */

#include <stdio.h>
#include <string.h>
#include <math.h>
#include <string>

using namespace fm1;

#define SR      44100.0
#define SETTLE  8000
#define WINDOW  16384

static int failures = 0;

static void check(const char *what, bool ok)
{
    printf("  %s  %s\n", ok ? "ok   " : "FAIL ", what);
    if (!ok) ++failures;
}

/* One filter, configured, with the dirt set on both stages. */
static void setup(fm1_filter_t *f, uint8_t cut, uint8_t res, uint8_t poles,
                  int dirt)
{
    fm1_filter_init(f);
    fm1_filter_set_mode(f, F_LP);
    fm1_filter_set_poles(f, poles);
    fm1_filter_set_cut(f, cut);
    fm1_filter_set_res(f, res);
    fm1_tpt_set_dirt(&f->t1, dirt);
    fm1_tpt_set_dirt(&f->t2, dirt);
}

/* Run a sine through and return the Goertzel magnitude at `harm` times the
 * fundamental. A Goertzel rather than a peak count, for the reason R'LYEH
 * re-learned four times: measure the thing you are claiming, not a signal
 * that happens to move with it. */
static double harmonic(fm1_filter_t *f, double hz, double amp, int harm)
{
    const double w = 2.0 * M_PI * (hz * harm) / SR;
    const double c = 2.0 * cos(w);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    double ph = 0.0, step = 2.0 * M_PI * hz / SR;

    for (int i = 0; i < SETTLE; i++) {
        fm1_filter_tick(f, (q15_t)(int32_t)(amp * sin(ph)));
        ph += step;
    }
    for (int i = 0; i < WINDOW; i++) {
        int32_t y = fm1_filter_tick(f, (q15_t)(int32_t)(amp * sin(ph)));
        ph += step;
        s0 = (double)y + c * s1 - s2;
        s2 = s1; s1 = s0;
    }
    return sqrt(s1 * s1 + s2 * s2 - c * s1 * s2) / (WINDOW / 2.0);
}

/* The DC the filter is sitting on after a long settle: an asymmetric curve
 * inside a lowpass shows up here first and worst. */
static double dc_offset(fm1_filter_t *f, double hz, double amp)
{
    double ph = 0.0, step = 2.0 * M_PI * hz / SR, sum = 0.0;

    for (int i = 0; i < SETTLE; i++) {
        fm1_filter_tick(f, (q15_t)(int32_t)(amp * sin(ph)));
        ph += step;
    }
    for (int i = 0; i < WINDOW; i++) {
        sum += fm1_filter_tick(f, (q15_t)(int32_t)(amp * sin(ph)));
        ph += step;
    }
    return sum / WINDOW;
}

/* Peak gain at the resonant corner, which is what "the resonance" means. */
static double peak_db(uint8_t cut, uint8_t res, uint8_t poles, int dirt,
                      double hz, double amp)
{
    fm1_filter_t f;
    double pk = 0.0, ph = 0.0, step = 2.0 * M_PI * hz / SR;

    setup(&f, cut, res, poles, dirt);
    for (int i = 0; i < SETTLE; i++) {
        fm1_filter_tick(&f, (q15_t)(int32_t)(amp * sin(ph)));
        ph += step;
    }
    for (int i = 0; i < WINDOW; i++) {
        double y = fabs((double)fm1_filter_tick(&f, (q15_t)(int32_t)(amp * sin(ph))));
        ph += step;
        if (y > pk) pk = y;
    }
    return 20.0 * log10(pk / amp);
}


/* WHERE THE RESONANT PEAK ACTUALLY IS, found rather than assumed.
 *
 * The first version of this probe measured "the peak" at a hard-coded 440 Hz
 * and read 2.83 dB at RES 120 -- a resonant filter cannot do that, so the
 * number was evidence about the probe and not about the filter. CUT is a
 * knob position, not a frequency, and FILTER.md gap 1 is an entire entry
 * about the corner not being where the knob says it is. Sweep for it. */
static double find_corner(uint8_t cut, uint8_t res, uint8_t poles)
{
    double best = 0.0, best_hz = 100.0;

    for (int c = 0; c < 120; c++) {
        const double hz = 40.0 * pow(2.0, c / 12.0);
        if (hz > 16000.0) break;

        fm1_filter_t f;
        double ph = 0.0, step = 2.0 * M_PI * hz / SR, pk = 0.0;

        setup(&f, cut, res, poles, 0);
        for (int i = 0; i < 6000; i++) {
            fm1_filter_tick(&f, (q15_t)(int32_t)(2000.0 * sin(ph)));
            ph += step;
        }
        for (int i = 0; i < 4000; i++) {
            double y = fabs((double)fm1_filter_tick(&f, (q15_t)(int32_t)(2000.0 * sin(ph))));
            ph += step;
            if (y > pk) pk = y;
        }
        if (pk > best) { best = pk; best_hz = hz; }
    }
    return best_hz;
}

int main(void)
{
    printf("filter dirt\n");

    /* The configuration everything below is measured at: a resonance big
     * enough to lean on the ceiling, driven at the frequency it really
     * peaks at rather than the one the knob claims. */
    const uint8_t CUT = 72, RES = 110, POLES = FP_12;
    const int     DIRT = 80;
    const double  CORNER = find_corner(CUT, RES, POLES);
    printf("    CUT %d RES %d: the peak is really at %.1f Hz\n", CUT, RES, CORNER);

    /* --- 1. clean is untouched ------------------------------------------ */
    {
        fm1_filter_t a, b;
        bool same = true;
        double ph = 0.0, step = 2.0 * M_PI * 220.0 / SR;

        setup(&a, 60, 100, FP_24, 0);
        fm1_filter_init(&b);
        fm1_filter_set_mode(&b, F_LP);
        fm1_filter_set_poles(&b, FP_24);
        fm1_filter_set_cut(&b, 60);
        fm1_filter_set_res(&b, 100);   /* never told about dirt at all */

        for (int i = 0; i < 40000 && same; i++) {
            q15_t x = (q15_t)(int32_t)(12000.0 * sin(ph));
            ph += step;
            if (fm1_filter_tick(&a, x) != fm1_filter_tick(&b, x)) same = false;
        }
        check("dirt 0 is bit-identical to the filter that shipped", same);
    }

    /* --- 1b. a QUIET signal is untouched even at full dirt --------------
     *
     * The curve has unity slope at the origin, so the ceiling is something
     * the signal has to grow INTO. A knob that changes a quiet note is a
     * knob that is changing loop gain -- which is exactly the bug the first
     * version of fm1_tpt_dirty had, and this is the test that catches it. */
    {
        fm1_filter_t clean, dirty;
        double ph = 0.0, step = 2.0 * M_PI * CORNER / SR, worst = 0.0;

        setup(&clean, CUT, RES, POLES, 0);
        setup(&dirty, CUT, RES, POLES, 127);
        for (int i = 0; i < 30000; i++) {
            q15_t x = (q15_t)(int32_t)(60.0 * sin(ph));
            ph += step;
            double d = fabs((double)fm1_filter_tick(&clean, x)
                          - (double)fm1_filter_tick(&dirty, x));
            if (d > worst) worst = d;
        }
        printf("    quiet sine at the corner, dirt 127: worst deviation %.1f LSB\n", worst);
        check("a quiet signal is left alone even at full dirt", worst <= 4.0);
    }

    /* --- 2. odd-symmetric: 3rd and 5th, no 2nd, no DC ------------------- */
    {
        /* 5000, NOT full scale, and the first run of this probe got it
         * wrong at 16000. The clean filter's own resonant gain here is
         * 13.4 dB, so a 16000 input leaves at about 75,000 and the output
         * limiter HARD-CLIPS it -- FILTER.md records 10.5 % of samples
         * clipped at the owner's settings. Measured there, "clean" is a
         * square wave: it read h3 = 9841 against the dirty filter's 381,
         * and the probe duly reported that dirt REMOVES third harmonic.
         *
         * It does, and that is a real and good property -- the dirt catches
         * the resonance before the output limiter can square it off, so
         * soft saturation replaces hard clipping. But it is not the claim
         * THIS test is making. To measure what the dirt ADDS, the reference
         * has to be a filter that is still linear. */
        const double amp = 5000.0;
        double c2, c3, d2, d3, d5, cdc, ddc;
        fm1_filter_t f;

        setup(&f, CUT, RES, POLES, 0);    c2  = harmonic(&f, CORNER, amp, 2);
        setup(&f, CUT, RES, POLES, 0);    c3  = harmonic(&f, CORNER, amp, 3);
        setup(&f, CUT, RES, POLES, 0);    cdc = dc_offset(&f, CORNER, amp);
        setup(&f, CUT, RES, POLES, DIRT); d2  = harmonic(&f, CORNER, amp, 2);
        setup(&f, CUT, RES, POLES, DIRT); d3  = harmonic(&f, CORNER, amp, 3);
        setup(&f, CUT, RES, POLES, DIRT); d5  = harmonic(&f, CORNER, amp, 5);
        setup(&f, CUT, RES, POLES, DIRT); ddc = dc_offset(&f, CORNER, amp);

        printf("    at the corner @ %.0f: clean h2 %.1f h3 %.1f dc %.2f\n",
               amp, c2, c3, cdc);
        printf("                          dirty h2 %.1f h3 %.1f h5 %.1f dc %.2f\n",
               d2, d3, d5, ddc);

        /* Against CLEAN, not against zero. The clean filter carries its own
         * small second harmonic and its own DC; the claim here is about what
         * the DIRT adds, and a test that cannot tell those apart blames the
         * wrong code -- which is what the first version of this did. */
        check("dirt adds third harmonic", d3 > c3 * 3.0 + 1.0);
        check("dirt adds fifth harmonic", d5 > 1.0);
        check("it adds far less second than third (odd symmetry)",
              (d2 - c2) < (d3 - c3) * 0.25);
        /* ONE-SIDED, because the claim is one-sided. u - u^3/3 is odd, the
         * rounding either side of zero is symmetric and the two saturation
         * branches are the same magnitude, so the curve CANNOT manufacture
         * DC from a symmetric signal -- and the measurement agrees: it takes
         * DC away (19.9 -> 15.2 LSB at the corner), because gently
         * compressing a state that is already sitting off-centre pulls it
         * back. Asserting |delta| would have failed the filter for being
         * better than the reference.
         *
         * The ~20 LSB the CLEAN filter carries is not from any of this. It
         * is the integrator's own truncation bias (fm1_tpt_trunc24), and it
         * is FILTER.md 4.5's territory, recorded here because the number is
         * now printed on every run and somebody will ask. */
        check("it adds no DC -- nothing for the integrator to accumulate",
              (ddc - cdc) < 2.0);
    }

    /* --- 3. it responds to level ---------------------------------------- */
    {
        double ratio[3];
        const double amps[3] = { 1200.0, 5000.0, 20000.0 };

        for (int i = 0; i < 3; i++) {
            fm1_filter_t f;
            setup(&f, CUT, RES, POLES, DIRT);
            const double h1 = harmonic(&f, CORNER, amps[i], 1);
            setup(&f, CUT, RES, POLES, DIRT);
            const double h3 = harmonic(&f, CORNER, amps[i], 3);
            ratio[i] = h1 > 0.0 ? h3 / h1 : 0.0;
            printf("    amp %5.0f: h3/h1 = %.4f\n", amps[i], ratio[i]);
        }
        check("harder playing means more harmonics -- playable, not a waveshaper",
              ratio[1] > ratio[0] * 1.5 && ratio[2] > ratio[1] * 1.5);
    }

    /* --- 4. the resonance squashes, it does not collapse ---------------- */
    {
        const double quiet = peak_db(CUT, RES, POLES, DIRT, CORNER, 400.0);
        const double loud  = peak_db(CUT, RES, POLES, DIRT, CORNER, 16000.0);
        const double cq    = peak_db(CUT, RES, POLES, 0,    CORNER, 400.0);
        const double cl    = peak_db(CUT, RES, POLES, 0,    CORNER, 16000.0);

        printf("    peak at %.0f Hz, RES %d: clean %.2f -> %.2f dB | dirty %.2f -> %.2f dB\n",
               CORNER, RES, cq, cl, quiet, loud);

        check("dirt compresses the peak as level rises", loud < quiet - 1.0);

        /* THE RESONANCE HAS TO SURVIVE BEING PLAYED. Stated as "still a
         * peak", not as a dB budget against the quiet reading, because the
         * budget was arbitrary and this is not: below 0 dB the resonant
         * lowpass has stopped being resonant at exactly the moment somebody
         * leaned on it, which is the shape of FILTER.md gap 3 and the whole
         * reason that gap was worth fixing. Measured at dirt 80 -- the knob
         * goes higher, and past some setting it is SUPPOSED to swallow the
         * peak; the claim is that a usable setting exists, not that every
         * setting is usable. */
        check("...and the resonance survives being played hard (still a peak)",
              loud > 0.0);
    }

    /* --- 5. bounded, and it stops ---------------------------------------- */
    {
        fm1_filter_t f;
        int32_t worst = 0, tail = 0;

        setup(&f, 80, 127, FP_24, 127);
        for (int i = 0; i < 2000; i++) {
            int32_t y = fm1_filter_tick(&f, (q15_t)(i < 4 ? 32000 : 0));
            if (y > worst)  worst = y;
            if (-y > worst) worst = -y;
        }
        for (int i = 0; i < (int)(SR * 4); i++) {
            int32_t y = fm1_filter_tick(&f, 0);
            if (i > (int)(SR * 3)) {
                if (y > tail)  tail = y;
                if (-y > tail) tail = -y;
            }
        }
        printf("    impulse at RES 127, dirt 127: peak %d, tail after 3 s %d LSB\n",
               worst, tail);
        check("an impulse at full dirt and full resonance stays bounded",
              worst < 32768);
        check("...and does not grow gap 5's limit cycle past its recorded floor",
              tail <= 16);
    }

    printf("\n%s\n", failures == 0 ? "all passed"
                                   : (std::to_string(failures) + " FAILED").c_str());
    return failures == 0 ? 0 : 1;
}
