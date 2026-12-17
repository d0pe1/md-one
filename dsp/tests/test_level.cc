/* SPDX-License-Identifier: MIT
 *
 * OUT GAIN: the instrument's only control above unity.
 *
 * The complaint was that the levels never reach the reds in a DAW. The
 * measurement behind this file (host/probe_gain.cc, `make gain`) says why:
 * the `drift` preset as voiced peaks at -2.0 dBFS and sits at -13.4 dBFS
 * RMS, and NOTHING in the instrument could raise it. G_MASTER's maximum of
 * 127 is read as unity by the engine, and the physical MASTER knob is a
 * 10-bit ADC squared into Q12 (firmware/src/platform.c), whose maximum of
 * 4088 is also unity. Two volume controls, both of which only go down.
 *
 * G_GAIN is the answer and this file is its contract. Four claims, in the
 * order that matters:
 *
 *   1. at its default the engine renders BIT-IDENTICALLY to before, so no
 *      stored patch changes,
 *   2. it reaches +12 dB and that is enough to put a normal patch at 0 dBFS,
 *   3. driven past full scale the output stays BOUNDED and MONOTONIC -- it
 *      bends into fm1_soft_clip's knee rather than wrapping,
 *   4. the taper is even in decibels, so the useful range is not crammed
 *      into the last few degrees of the control.
 *
 * Written to FAIL if the master stage goes back to a single attenuating
 * multiply: claims 2 and 3 are unreachable without the boost, and claim 1 is
 * what stops the boost from silently rescaling every patch on the way in.
 */
#include <stdio.h>
#include <math.h>
#include <stddef.h>

#include "../shared/fm1_fixed.h"
#include "../engine/fm1_drone.h"

static int failures = 0;

static void ok(int cond, const char *what, const char *detail)
{
    printf("  %-54s %s\n", what, cond ? "ok" : "FAIL");
    if (!cond) {
        printf("  %-54s    %s\n", "", detail);
        failures++;
    }
}

#define SR    44100u
#define BLOCK 256u

/* --- the taper ------------------------------------------------------------
 *
 * Integer only, as the rest of dsp/ is: the decibel claims are checked as
 * ratios in Q12 rather than by calling log10. 10^(12/20) is 3.98107, which
 * in Q12 is 16306 -- and 16306/4096 landing between 16290 and 16320 pins
 * +12 dB to better than a hundredth of a dB.
 */
static void test_taper(void)
{
    printf("OUT GAIN taper\n");

    ok(FM1_GAIN_Q12[0] == 4096,
       "0 is unity, exactly",
       "the default is not 1.0, so every patch changes level");

    ok(FM1_GAIN_Q12[127] >= 16290 && FM1_GAIN_Q12[127] <= 16320,
       "127 is +12.0 dB",
       "the maximum boost is not the one that was designed");

    int mono = 1, step_min = 1 << 30, step_max = 0;
    for (int v = 0; v < 127; v++) {
        int d = (int)FM1_GAIN_Q12[v + 1] - (int)FM1_GAIN_Q12[v];
        if (d <= 0) mono = 0;
        if (d < step_min) step_min = d;
        if (d > step_max) step_max = d;
    }
    ok(mono, "every step is a real increase",
       "the control has a flat spot, or goes backwards");

    /* Linear in dB means every step is the same RATIO, so the step SIZE
     * grows with the value -- but only by the total ratio, 3.98x. An
     * amplitude-linear control would have every step the same size and
     * would spend half its travel below +6 dB; a badly tapered one would
     * have a much wider spread than this. */
    ok(step_max * 1000 <= step_min * 4100,
       "the taper is even in dB, not in amplitude",
       "the top of the control moves much faster than the bottom");

    /* Half way up must be half the decibels, not half the amplitude. +6 dB
     * is 2.0, i.e. 8192 in Q12; amplitude-linear would read about 10200. */
    ok(FM1_GAIN_Q12[64] > 8100 && FM1_GAIN_Q12[64] < 8300,
       "the middle of the control is +6 dB",
       "the useful range is crammed into the last few degrees");
}

/* --- the combined multiply ------------------------------------------------
 *
 * The master stage folds MASTER and OUT GAIN into ONE Q9 multiply so the
 * audio ISR keeps the single multiply it always had. The whole no-change
 * guarantee rests on that fold being EXACT for an untouched OUT GAIN:
 *
 *     mg = (m * FM1_GAIN_Q12[0]) >> 10 = (m * 4096) >> 10 = 4m
 *     (s * 4m) >> 9  ==  (s * m) >> 7     for every s and every m
 *
 * Checked exhaustively over m rather than argued, and over negative s as
 * well: both shifts floor, and floor is where a "the same by algebra"
 * claim about signed fixed point usually turns out to be wrong.
 */
static void test_fold_is_exact(void)
{
    printf("MASTER folded into one multiply\n");

    int exact = 1;
    for (int32_t m = 0; m <= 127 && exact; m++) {
        int32_t mg = (m * (int32_t)FM1_GAIN_Q12[0]) >> 10;
        if (mg != 4 * m) { exact = 0; break; }
        /* +-2^17 is four correlated voices on the bus, the range the
         * limiter's own comment names. Stepped by a prime so the sweep does
         * not land only on multiples of the shift. */
        for (int32_t s = -131072; s <= 131072; s += 37)
            if (((s * mg) >> 9) != ((s * m) >> 7)) { exact = 0; break; }
    }
    ok(exact, "Q9 fold == the old Q7 multiply, every MASTER, every sample",
       "an existing patch would come out at a different level");

    /* MASTER 127 has always meant unity -- the old code skipped the
     * multiply entirely there -- and the fold has to agree, or the one
     * value the panel calls 'full' would quietly lose 0.07 dB. */
    ok(((128 * (int32_t)FM1_GAIN_Q12[0]) >> 10) == 512,
       "MASTER 127 with OUT GAIN 0 is exactly unity",
       "the fold attenuates where the old code passed through");
}

/* --- the patch under test -------------------------------------------------
 *
 * The `drift` preset's three voices (host/render_drone.cc), which is the
 * material the complaint is about: a real patch, not a worst case.
 */
struct VS { uint8_t note, shape, timbre, color, detune, drate, fm, ctune, cfb, cmix, lvl, pan; };
static const VS kDrift[3] = {
    { 29, braids::MACRO_OSC_SHAPE_TRIPLE_SAW,   70, 64, 64, 14, 46, 64,  40, 30, 104, 26 },
    { 43, braids::MACRO_OSC_SHAPE_HARMONICS,    46, 80, 60, 22, 66, 52,  74, 56,  72, 46 },
    { 55, braids::MACRO_OSC_SHAPE_TRIPLE_SINE,  40, 64, 66,  8, 38, 40,  96, 72,  58, 86 },
};

static void build(fm1::Drone &d, int set_gain, uint8_t gain)
{
    d.Init();
    d.SetGlobal(G_SPREAD, 24);
    if (set_gain) d.SetGlobal(G_GAIN, gain);
    for (uint8_t i = 0; i < 3u && i < FM1_VOICES; i++) {
        const VS &s = kDrift[i];
        d.SetParam(i, P_SHAPE, s.shape);      d.SetParam(i, P_TIMBRE, s.timbre);
        d.SetParam(i, P_COLOR, s.color);      d.SetParam(i, P_DETUNE, s.detune);
        d.SetParam(i, P_DRIFT_RATE, s.drate); d.SetParam(i, P_FM, s.fm);
        d.SetParam(i, P_SL(0, P_SL_TYPE), SL_COMB);
        d.SetParam(i, P_F1_CUT, s.ctune);
        d.SetParam(i, P_SL(0, P_SL_P2),  s.cfb);
        d.SetParam(i, P_SL(0, P_SL_MIX), s.cmix);
        d.SetParam(i, P_LEVEL, s.lvl);
        d.SetParam(i, P_PAN,   s.pan);
        d.NoteOn(i, s.note);
    }
    d.SnapParams();
}

#define FRAMES (SR / 2u)        /* half a second, 22050 frames */
static int16_t bufA[FRAMES * 2u];
static int16_t bufB[FRAMES * 2u];

/* ONE engine, wiped to zero before every take.
 *
 * Not `fm1::Drone d;` on the stack, which is what the host probes use: a
 * fresh Drone picks up whatever was in that stack frame, Init() does not
 * write every byte of it, and two renders of the same scene then differ in
 * the last few LSBs. That is a real wart and worth its own look, but a
 * bit-identical comparison cannot be built on top of it -- so the take
 * starts from a KNOWN state rather than from an arbitrary one, and the
 * first assertion below checks that it really is reproducible. */
static fm1::Drone g_engine;

static void render(int set_gain, uint8_t gain, int16_t *dst)
{
    unsigned char *raw = (unsigned char *)(void *)&g_engine;
    for (size_t i = 0; i < sizeof g_engine; i++) raw[i] = 0;

    fm1::Drone &d = g_engine;
    build(d, set_gain, gain);
    for (uint32_t f = 0; f < FRAMES; f += BLOCK) {
        uint32_t n = FRAMES - f < BLOCK ? FRAMES - f : BLOCK;
        for (uint32_t i = 0; i < n * 2u; i++) dst[f * 2u + i] = 0;
        d.Render(dst + f * 2u, n);
    }
}

static int32_t peak_of(const int16_t *b)
{
    int32_t pk = 0;
    for (uint32_t i = 0; i < FRAMES * 2u; i++) {
        int32_t a = b[i] < 0 ? -(int32_t)b[i] : (int32_t)b[i];
        if (a > pk) pk = a;
    }
    return pk;
}

static double rms_of(const int16_t *b)
{
    double acc = 0.0;
    for (uint32_t i = 0; i < FRAMES * 2u; i++) acc += (double)b[i] * (double)b[i];
    return sqrt(acc / (double)(FRAMES * 2u));
}

/* --- the no-change guarantee ---------------------------------------------- */

static void test_default_is_identical(void)
{
    printf("the default changes nothing\n");

    /* The engine is deterministic from its seed, so the same scene rendered
     * twice is the same samples. Establish THAT first: without it, a
     * difference below would say nothing about OUT GAIN. */
    render(0, 0, bufA);
    render(0, 0, bufB);
    int same = 1;
    for (uint32_t i = 0; i < FRAMES * 2u; i++)
        if (bufA[i] != bufB[i]) { same = 0; break; }
    ok(same, "the same scene renders the same samples twice",
       "the engine is not deterministic, so nothing below is conclusive");

    /* Now the claim: a patch that never touches OUT GAIN, against one that
     * sets it explicitly to its default. Sample for sample. */
    render(1, 0, bufB);
    int identical = 1;
    uint32_t first = 0;
    for (uint32_t i = 0; i < FRAMES * 2u; i++)
        if (bufA[i] != bufB[i]) { identical = 0; first = i; break; }
    if (!identical)
        printf("    first difference at sample %u: %d vs %d\n",
               first, bufA[first], bufB[first]);
    ok(identical, "OUT GAIN at its default is bit-identical to no OUT GAIN",
       "adding the control silently rescaled an existing patch");

    ok(FM1_GDEF[G_GAIN].def == 0,
       "the stored default is 0",
       "an old patch's zero byte would not mean unity");
}

/* --- what the control buys ------------------------------------------------ */

static void test_reaches_full_scale(void)
{
    printf("reaching the reds\n");

    render(1, 0, bufA);
    int32_t p0 = peak_of(bufA);
    double  r0 = rms_of(bufA);

    render(1, 127, bufB);
    int32_t p1 = peak_of(bufB);
    double  r1 = rms_of(bufB);

    printf("    as voiced       peak %6d (%6.1f dBFS)  rms %6.1f dBFS\n",
           p0, 20.0 * log10((double)p0 / 32767.0), 20.0 * log10(r0 / 32767.0));
    printf("    OUT GAIN 127    peak %6d (%6.1f dBFS)  rms %6.1f dBFS\n",
           p1, 20.0 * log10((double)p1 / 32767.0), 20.0 * log10(r1 / 32767.0));

    ok(p0 < 32767,
       "as voiced, the patch cannot reach full scale",
       "the premise is wrong -- this patch was already clipping");

    ok(p1 == 32767,
       "with OUT GAIN up, it reaches full scale",
       "the boost is not enough to put a normal patch in the reds");

    /* Peak alone is not the complaint -- a drone that peaks at 0 and sits
     * 13 dB down still records quiet. The RMS has to move too. */
    ok(r1 > r0 * 2.5,
       "RMS rises by more than 8 dB",
       "the control moves the peak but not the loudness");
}

/* --- past full scale ------------------------------------------------------ */

static void test_overdrive_is_bounded_and_monotonic(void)
{
    printf("driven past full scale\n");

    /* Through the WHOLE engine, at rising boost. Not a model of the master
     * stage -- the thing itself, because a model that agrees with a broken
     * stage proves nothing. */
    static const uint8_t kSweep[] = { 0, 16, 32, 48, 64, 80, 96, 112, 127 };
    const int n = (int)(sizeof kSweep / sizeof *kSweep);

    int bounded = 1, mono_peak = 1, mono_rms = 1;
    int32_t prev_p = -1;
    double  prev_r = -1.0;

    for (int i = 0; i < n; i++) {
        render(1, kSweep[i], bufA);
        int32_t p = peak_of(bufA);
        double  r = rms_of(bufA);
        printf("    OUT GAIN %3d    peak %6d   rms %6.1f dBFS\n",
               kSweep[i], p, 20.0 * log10(r / 32767.0));
        if (p > 32767) bounded = 0;
        if (p < prev_p) mono_peak = 0;
        if (r < prev_r) mono_rms = 0;
        prev_p = p;
        prev_r = r;
    }

    ok(bounded, "the output never leaves +-32767 at any boost",
       "a sample wrapped -- the worst sound a digital instrument makes");
    ok(mono_peak, "peak never falls as the boost rises",
       "the output folded back on itself");
    ok(mono_rms, "RMS never falls as the boost rises",
       "more gain made the instrument quieter, which is a fold, not a clip");

    /* The curve the boost lands on, directly: fm1_soft_clip over every
     * input the bus can hand it after a +12 dB boost. 2^17 of bus times
     * 3.98 is about 2^19, so sweep well past that. Exhaustive-ish rather
     * than sampled, because "bounded and monotonic" is the one property
     * that a single bad branch is enough to break. */
    int clip_bounded = 1, clip_mono = 1;
    int32_t prev = fm1_soft_clip(-2000000);
    for (int32_t x = -2000000; x <= 2000000; x += 13) {
        int32_t y = fm1_soft_clip(x);
        if (y > Q15_ONE || y < -Q15_ONE) clip_bounded = 0;
        if (y < prev) clip_mono = 0;
        prev = y;
    }
    ok(clip_bounded, "fm1_soft_clip stays inside +-Q15_ONE out to 60x",
       "the limiter the boost feeds does not bound its own output");
    ok(clip_mono, "fm1_soft_clip is monotonic out to 60x",
       "the limiter folds, so hard driving sounds like destruction");
}

/* --- reachability --------------------------------------------------------- */

static void test_reachable(void)
{
    printf("the control exists where a player can find it\n");

    /* THE CLAIM IS "NOTHING MOVED", NOT "GAIN IS LAST".
     *
     * This read `G_GAIN == NGPARAM - 1` while GAIN happened to be the final
     * global, which was a fine proxy right up to the moment four more were
     * appended after it -- at which point it failed while the thing it
     * exists to protect was perfectly intact. The danger was never GAIN
     * being last; it is GAIN's INDEX moving, because that index is a stored
     * patch byte and a CC number in somebody's controller map.
     *
     * So assert the index, as a literal. A test that recomputed it from the
     * enum would agree with whatever the enum produced, including a wrong
     * value -- which is recurring bug family 4 exactly. */
    /* 319, and it was 311 until the modulation envelopes took a tenth
     * control, then 315 until the LFOs took one for SYNC (0xEC -> 0xED).
     * THAT KIND OF MOVE IS LEGITIMATE and this assertion is not
     * trying to forbid it: growing a block's stride shifts every flat index
     * after it, which is why it costs a PATCH_MAGIC bump and why a host
     * addresses controls by (block, instance, control) instead. What the
     * line forbids is the move happening by ACCIDENT -- somebody inserting
     * a global mid-table and not noticing that every patch on every device
     * now reads one parameter as another. */
    ok(G_GAIN == 319,
       "OUT GAIN is still global 319",
       "an existing global index moved, so every stored patch is wrong");

    /* AND THE SAME MISTAKE WAS MADE AGAIN, ONE LINE LOWER.
     *
     * The paragraph above works out that `G_GAIN == NGPARAM - 1` was a
     * proxy for "nothing moved" which fails the moment anything is
     * appended -- and then this line was written as
     * `G_VOICE_MODE == NGPARAM - 1`, which is the identical proxy aimed at
     * the identical hazard. It fired when the four MACRO knobs were
     * appended, with the channel map exactly where it has always been.
     *
     * So: literals, the same answer as above. 320..323 is where the channel
     * map and the voice mode are, and a test that recomputes an index from
     * the enum agrees with whatever the enum says, including a wrong value.
     *
     * The lesson is not about these two lines. ANY assertion of the form
     * "X is last" is a claim about the FUTURE of the table rather than
     * about X, and this file now has two scars from it. */
    ok(G_V1_CH == 320 && G_V2_CH == 321 && G_V3_CH == 322
           && G_VOICE_MODE == 323,
       "the channel map and voice mode are still globals 320..323",
       "an existing global index moved, so every stored patch is wrong");

    ok(G_MACRO1 == 324 && G_MACRO4 == 327,
       "the macro knobs are still globals 324..327",
       "an existing global index moved, so every stored patch is wrong");

    ok(FM1_MTGLO_NAME[MT_GLO_GAIN] != 0 && MT_GLO_GAIN < MT_GLO_N,
       "the modulation matrix can reach it",
       "no LFO or envelope can swell the output");

    fm1_modtgt_t t = fm1_modtgt_decode((uint8_t)(MT_GBASE + MT_GLO_GAIN));
    ok(t.cat == MTC_GLOBAL && t.sub == MT_GLO_GAIN,
       "its matrix target decodes to itself",
       "the target byte names something else");
}

int main(void)
{
    printf("test_level: the output gain\n\n");
    test_taper();
    printf("\n");
    test_fold_is_exact();
    printf("\n");
    test_default_is_identical();
    printf("\n");
    test_reaches_full_scale();
    printf("\n");
    test_overdrive_is_bounded_and_monotonic();
    printf("\n");
    test_reachable();

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "passed",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
