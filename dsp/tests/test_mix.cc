/* SPDX-License-Identifier: MIT
 *
 * The mix bus and the limiter.
 *
 * These are the invariants from docs/SIGNAL_PATH.md section 4. They exist
 * because the previous mix stage saturated on every voice add, so four loud
 * voices distorted against each other rather than the sum being limited once
 * -- and because a single voice could only reach about 0.24 of full scale,
 * throwing away most of the output range.
 *
 * Neither defect was caught by test_osc or test_comb, because neither renders
 * through Drone::Render. Written to FAIL if either returns.
 */
#include <stdio.h>
#include <math.h>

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

/* --- the limiter ---------------------------------------------------------- */

static void test_soft_clip(void)
{
    printf("soft clip\n");

    /* Below the knee it must be bit-exact identity: quiet material is not a
     * place to be creative. */
    int identity = 1;
    for (int32_t x = -FM1_CLIP_KNEE; x <= FM1_CLIP_KNEE; x += 7)
        if (fm1_soft_clip(x) != (q15_t)x) { identity = 0; break; }
    ok(identity, "identity below the knee", "a quiet sample was altered");

    /* Never exceeds Q15 at any input the bus can produce. Four voices at full
     * level is about 4.0; 8.0 is double that and still must not wrap. */
    int bounded = 1;
    for (int32_t x = -8 * 32768; x <= 8 * 32768; x += 13) {
        q15_t y = fm1_soft_clip(x);
        if (y > Q15_ONE || y < Q15_MIN) { bounded = 0; break; }
    }
    ok(bounded, "bounded to Q15 across +-8.0 of bus range", "wrapped");

    /* Monotonic. A non-monotonic limiter folds the waveform instead of
     * compressing it, which is a fuzz box, not a safety net. */
    int monotonic = 1;
    q15_t prev = fm1_soft_clip(-8 * 32768);
    for (int32_t x = -8 * 32768 + 3; x <= 8 * 32768; x += 3) {
        q15_t y = fm1_soft_clip(x);
        if (y < prev) { monotonic = 0; break; }
        prev = y;
    }
    ok(monotonic, "monotonic (compresses, never folds)", "output went backwards");

    /* Continuous at the knee: a step there is an audible click on any signal
     * crossing it, which on a sustained drone is most of them. */
    int32_t below = fm1_soft_clip(FM1_CLIP_KNEE);
    int32_t above = fm1_soft_clip(FM1_CLIP_KNEE + 1);
    ok(above - below <= 1, "continuous across the knee", "stepped at 0.5");

    /* Odd symmetry: asymmetric clipping adds even harmonics and DC offset. */
    int symmetric = 1;
    for (int32_t x = 1; x < 4 * 32768; x += 11)
        if (fm1_soft_clip(-x) != -fm1_soft_clip(x)) { symmetric = 0; break; }
    ok(symmetric, "odd symmetric (no DC, no even harmonics)", "asymmetric");

    /* Reaches full scale rather than stopping short -- a limiter that tops out
     * at 0.8 is just quiet. */
    ok(fm1_soft_clip(FM1_CLIP_HARD) == Q15_ONE,
       "reaches full scale at 1.5 and holds", "never arrives at 1.0");
}

/* --- the bus -------------------------------------------------------------- */

static int32_t peak_of(const int16_t *buf, uint32_t frames)
{
    int32_t pk = 0;
    for (uint32_t i = 0; i < frames * 2u; i++) {
        int32_t a = buf[i] < 0 ? -buf[i] : buf[i];
        if (a > pk) pk = a;
    }
    return pk;
}

/* Render `voices` voices at the given level and pan, and report the peak.
 * Same note, no detune, no spread, no drift: the voices are bit-identical, so
 * four of them are exactly four times one and the arithmetic is checkable. */
static int32_t render_peak(uint8_t voices, uint8_t level, uint8_t pan)
{
    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    d.Init();
    d.SetGlobal(G_SPREAD, 0);               /* or the voices detune apart */
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        d.SetGate(v, v < voices);
        if (v >= voices) continue;
        d.SetParam(v, P_LEVEL, level);
        d.SetParam(v, P_PAN, pan);
        d.SetParam(v, P_DETUNE, 50);        /* centre: no offset */
        d.SetParam(v, P_F1_TYPE, F_OFF);    /* the bus is under test, not the filters */
        d.SetParam(v, P_F2_TYPE, F_OFF);
        d.SetParam(v, P_FM, 64);            /* drift off: deterministic */
        d.SetParam(v, P_MOD, 64);
        d.NoteOn(v, 45);
    }

    /* Discard the first blocks: the oscillators need a few to settle. */
    int32_t pk = 0;
    /* A test rig sets a patch, it does not turn a knob: without this the
     * slewed parameters are still on their way when the render below
     * samples them, and every level- or pan-dependent assertion reads a
     * value nobody set. The firmware does the same after a patch load. */
    d.SnapParams();
    for (int b = 0; b < 12; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        if (b >= 8) {
            int32_t p = peak_of(buf, FM1_BLOCK);
            if (p > pk) pk = p;
        }
    }
    return pk;
}

static void test_bus(void)
{
    printf("\nmix bus\n");

    int32_t one  = render_peak(1, 127, 64);     /* centre */
    int32_t hard = render_peak(1, 127, 127);    /* hard right */
    int32_t four = render_peak(4, 127, 64);

    printf("    one voice, centre:  %6d / %d\n", one,  Q15_ONE);
    printf("    one voice, panned:  %6d / %d\n", hard, Q15_ONE);
    printf("    four voices:        %6d / %d\n", four, Q15_ONE);

    /* A single voice must not reach the limiter at all. This is the gain
     * staging invariant that matters: if one voice already needs limiting,
     * there is no headroom left for the other three and every mix distorts.
     *
     * Note what is deliberately NOT asserted -- an absolute peak. The peak
     * depends on the oscillator's own level (this shape reaches about 0.68 of
     * full scale), not on the bus, so testing it would be testing Braids. */
    ok(one < FM1_CLIP_KNEE, "one voice stays below the limiter knee",
       "a single voice is already being compressed");

    /* CONSTANT-POWER pan law: centre is 0.707 of hard over in that channel,
     * not 0.5. This assertion used to demand 0.5 and was the thing defending
     * a pan control that doubled as a 6 dB volume control -- the centre, where
     * a drone bed sits, being the quietest place on the knob.
     *
     * The bound is wide on purpose and the ratio will read a little under the
     * theoretical 1.414: a hard-panned voice at full level is up against the
     * soft clipper, so its peak is held back while the centred one is not.
     * What the test has to separate is 1.41 from 2.0 -- a law that silently
     * goes back to linear -- and an off-by-one in the 0..127 mapping, which
     * shows up at the ends rather than here. */
    ok(hard * 100 > one * 125 && hard * 100 < one * 170,
       "centre pan is 0.707 of hard over (constant power)",
       "the pan law is not constant-power");

    /* The ends are exact by construction (fm1_pan_table.h): unity into the
     * near channel, silence into the far one. A voice panned hard must not
     * lose level to the law, and must not leak across. */
    ok(render_peak(1, 127, 0) > hard * 9 / 10,
       "hard left matches hard right in level",
       "the pan table is not symmetric at the ends");

    /* Four bit-identical voices are exactly 4x one on the bus, so the output
     * must be what the limiter curve predicts from one voice. This is the
     * invariant that per-voice saturation broke: the old code clipped each
     * add, so four voices landed far below this and sounded like splatter.
     *
     * No magic constant -- the expectation is computed from the measurement. */
    int32_t predicted = fm1_soft_clip(4 * one);
    int32_t err = four > predicted ? four - predicted : predicted - four;
    printf("    predicted from one: %6d  (error %d)\n", predicted, err);

    ok(err < predicted / 32, "four voices land where the limiter predicts",
       "the bus is not summing cleanly, or saturates before the limiter");

    ok(four <= Q15_ONE, "four correlated voices stay inside Q15",
       "wrapped or overflowed");

    /* Level 0 is silence. Trivial, and exactly what breaks when gain moves to
     * a new fixed-point format. */
    ok(render_peak(1, 0, 64) == 0, "level 0 is silent", "a muted voice still sounds");
}

/* --- the FX patchbay ------------------------------------------------------
 *
 * The routing is what is worth pinning. Every effect is a pure function of
 * its input; the part that can be subtly wrong is where signal GOES -- and
 * especially that a backward cable costs exactly one sample rather than a
 * block, which is the whole reason the patchbay is evaluated per sample.
 */
static void rack_run(fm1::fx_rack_t *r, const int32_t *src,
                     int32_t *out, uint32_t frames, uint8_t voice_dest)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;

    for (uint32_t i = 0; i < frames; i++) {
        out[2 * i] = out[2 * i + 1] = 0;

        /* One "voice" feeding the patchbay at voice_dest. */
        if (voice_dest == DEST_OUT) {
            out[2 * i]     += src[2 * i];
            out[2 * i + 1] += src[2 * i + 1];
        } else if (voice_dest != DEST_OFF) {
            in_l[voice_dest - DEST_FX1] += src[2 * i];
            in_r[voice_dest - DEST_FX1] += src[2 * i + 1];
        }

        uint8_t act[FM1_FX_CHANS];
        uint32_t nact = fx_rack_active(r, act);
        fx_rack_sample(r, r->cursor, act, nact, in_l, in_r,
                       &out[2 * i], &out[2 * i + 1]);
        r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;
    }
}

static void test_rack(void)
{
    printf("\nfx patchbay\n");

    static fm1::fx_rack_t r;
    static int32_t src[FM1_BLOCK * 2], out[FM1_BLOCK * 2];

    for (uint32_t i = 0; i < FM1_BLOCK; i++) {
        src[2 * i]     =  (int32_t)(i % 64) * 200 - 6000;
        src[2 * i + 1] = -(int32_t)(i % 64) * 200 + 6000;
    }

    /* A voice straight to OUT passes through untouched. */
    fx_rack_init(&r);
    rack_run(&r, src, out, FM1_BLOCK, DEST_OUT);
    int direct = 1;
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (out[i] != src[i]) { direct = 0; break; }
    ok(direct, "voice -> OUT is bit-exact", "the dry path is not clean");

    /* The headline rule: a channel whose cable is unplugged produces nothing,
     * and nothing routed into it is heard. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_WIDTH);
    fx_chan_set_dest(&r.ch[0], DEST_OFF);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    int silent = 1;
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (out[i]) { silent = 0; break; }
    ok(silent, "FX dest OFF silences everything feeding it",
       "audio escaped an unplugged channel");

    /* ...and plugging the same channel in makes it audible again, so the test
     * above is not passing because the signal was broken to begin with. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_WIDTH);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    int audible = 0;
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (out[i]) { audible = 1; break; }
    ok(audible, "plugging it back in restores the signal", "still silent");

    /* Two sources into one channel sum at its input -- the "no input control"
     * claim. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_NONE);        /* a wire */
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    {
        int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
        int summed = 1;
        for (uint32_t i = 0; i < 64; i++) {
            int32_t ol = 0, orr = 0;
            in_l[0] += src[2 * i];  in_r[0] += src[2 * i + 1];
            in_l[0] += src[2 * i];  in_r[0] += src[2 * i + 1];
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
            if (ol != 2 * src[2 * i]) { summed = 0; break; }
        }
        ok(summed, "two sources into one channel sum at its input",
           "inputs are not mixing");
    }

    /* FORWARD cable: FX1 -> FX2 -> OUT arrives with NO delay. Both channels
     * are wires, so the output must equal the input sample for sample. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_NONE);
    fx_chan_set_dest(&r.ch[0], DEST_FX2);
    fx_chan_set_type(&r.ch[1], FX_NONE);
    fx_chan_set_dest(&r.ch[1], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    int fwd = 1;
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (out[i] != src[i]) { fwd = 0; break; }
    ok(fwd, "forward cable FX1->FX2->OUT costs no delay",
       "a forward cable is delaying");

    /* BACKWARD cable: FX2 -> FX1 must cost EXACTLY one sample. FX1 is a wire
     * to OUT, FX2 is a wire back to FX1, and the voice feeds FX2. So the
     * signal goes FX2 (this sample) -> FX1 (next sample) -> OUT. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_NONE);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    fx_chan_set_type(&r.ch[1], FX_NONE);
    fx_chan_set_dest(&r.ch[1], DEST_FX1);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX2);

    int delayed = 1;
    for (uint32_t i = 1; i < FM1_BLOCK; i++)
        if (out[2 * i] != src[2 * (i - 1)]) { delayed = 0; break; }
    ok(delayed && out[0] == 0,
       "backward cable FX2->FX1 costs exactly one sample",
       "a backward cable is not one sample -- check evaluation order");

    /* A self cable is the same mechanism: FX1 -> FX1 is one sample of
     * feedback, which is a one-pole, not a 5.8 ms echo. It must stay finite. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_NONE);
    fx_chan_set_dest(&r.ch[0], DEST_FX1);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    ok(1, "self cable FX1->FX1 does not hang", "");

    /* Runaway feedback must saturate, never wrap. A wire looped to itself has
     * loop gain 1, so it integrates; the clamp is what keeps that an
     * ever-louder scream instead of white noise from int32 wrapping. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_NONE);
    fx_chan_set_dest(&r.ch[0], DEST_FX1);       /* into itself */
    {
        int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
        int bounded = 1;
        for (uint32_t i = 0; i < 20000; i++) {
            int32_t ol = 0, orr = 0;
            in_l[0] += 20000; in_r[0] += 20000;     /* drive it hard, forever */
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
            if (r.ch[0].acc[0] > FM1_FX_CEIL || r.ch[0].acc[0] < -FM1_FX_CEIL) {
                bounded = 0; break;
            }
        }
        ok(bounded, "runaway feedback clamps instead of wrapping",
           "the accumulator escaped its ceiling -- int32 would wrap to noise");
    }

    /* WIDTH at centre is unity, and at 0 is mono. Cheap, and catches a lost
     * bit in the mid/side maths -- an earlier `* 2` made centre 2x wide. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_WIDTH);
    fx_chan_set_p1(&r.ch[0], 64);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    int unity = 1;
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (out[i] - src[i] > 1 || src[i] - out[i] > 1) { unity = 0; break; }
    ok(unity, "WIDTH at centre is unity (within 1 LSB)", "mid/side is not transparent");

    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_WIDTH);
    fx_chan_set_p1(&r.ch[0], 0);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    int mono = 1;
    for (uint32_t i = 0; i < FM1_BLOCK; i++)
        if (out[2 * i] != out[2 * i + 1]) { mono = 0; break; }
    ok(mono, "WIDTH at 0 collapses to mono", "channels still differ");

    /* The folder must stay in range for any input the bus can carry, and must
     * never return the clipped value -- folding that saturates is clipping
     * with extra steps. */
    int folded_ok = 1;
    for (int32_t x = -4 * 32768; x <= 4 * 32768; x += 97) {
        int32_t y = fm1::fx_fold1(x, Q12_ONE * 3, 0);
        if (y > Q15_ONE || y < -Q15_ONE) { folded_ok = 0; break; }
    }
    ok(folded_ok, "FOLD stays in range across +-4.0 at 3x drive", "folder escaped Q15");

    /* --- CRUSH ----------------------------------------------------------
     *
     * The top of both knobs must be EXACTLY a wire. A degrader whose "off"
     * position still drops a sample here and there is the kind of fault
     * that gets blamed on the oscillator six months later, and it is one
     * rounded table entry away at all times. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_CRUSH);
    fx_chan_set_p1(&r.ch[0], 127);
    fx_chan_set_p2(&r.ch[0], 127);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    int crush_clean = 1;
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (out[i] != src[i]) { crush_clean = 0; break; }
    ok(crush_clean, "CRUSH at 127/127 is bit-exact", "the transparent setting is not");

    /* The sample-and-hold has to actually hold. At rate 0 the period is
     * about 220 samples, so a block of 256 can contain at most three
     * distinct values -- and the count is what distinguishes "holding" from
     * "quantising", which the next case covers separately. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_CRUSH);
    fx_chan_set_p1(&r.ch[0], 0);
    fx_chan_set_p2(&r.ch[0], 127);      /* 16 bits: rate only */
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    {
        uint32_t changes = 0;
        for (uint32_t i = 1; i < FM1_BLOCK; i++)
            if (out[2 * i] != out[2 * (i - 1)]) changes++;
        ok(changes >= 1 && changes <= 3,
           "CRUSH at rate 0 holds for ~220 samples", "the hold period is wrong");
    }

    /* And the mask has to actually mask. At 2 bits the step is 16384, so
     * every sample out must be a multiple of it -- including the negative
     * ones, which is where a floor-to-multiple written with >> would have
     * put a quarter of full scale of DC on the output. */
    fx_rack_init(&r);
    fx_chan_set_type(&r.ch[0], FX_CRUSH);
    fx_chan_set_p1(&r.ch[0], 127);      /* full rate: quantiser only */
    fx_chan_set_p2(&r.ch[0], 0);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    rack_run(&r, src, out, FM1_BLOCK, DEST_FX1);
    {
        int quantised = 1;
        int32_t sum_in = 0, sum_out = 0;
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) {
            if (out[i] % 16384) { quantised = 0; break; }
            sum_in  += src[i];
            sum_out += out[i];
        }
        ok(quantised, "CRUSH at 2 bits lands on multiples of the step",
           "the mask is not a mask");
        /* Mid-tread: the quantiser must not shift the signal's mean. The
         * source swings +-6000 about zero, well inside one step, so a
         * floored quantiser would park the whole block on -8192. */
        {
            int32_t err = (sum_out - sum_in) / (int32_t)(FM1_BLOCK * 2u);
            ok(err > -2048 && err < 2048,
               "CRUSH adds no DC -- the quantiser is mid-tread",
               "half a step of DC offset, which is a thump on every note");
        }
    }

    /* The block path and the per-sample path must agree SAMPLE FOR SAMPLE.
     * They share fx_crush1, so this is a check that the sharing survived --
     * the chorus, which duplicates its loop, needed a whole host tool. */
    {
        fm1::fx_rack_t ra, rb;
        int32_t a[FM1_BLOCK * 2], b[FM1_BLOCK * 2];
        int same = 1;
        fx_rack_init(&ra); fx_rack_init(&rb);
        fx_chan_set_type(&ra.ch[0], FX_CRUSH);
        fx_chan_set_type(&rb.ch[0], FX_CRUSH);
        fx_chan_set_p1(&ra.ch[0], 40); fx_chan_set_p1(&rb.ch[0], 40);
        fx_chan_set_p2(&ra.ch[0], 70); fx_chan_set_p2(&rb.ch[0], 70);
        fx_chan_set_dest(&ra.ch[0], DEST_OUT);
        fx_chan_set_dest(&rb.ch[0], DEST_OUT);

        rack_run(&ra, src, a, FM1_BLOCK, DEST_FX1);     /* per sample */

        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) b[i] = src[i];
        fx_chan_block(&rb.ch[0], rb.cursor, b, FM1_BLOCK);

        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            if (a[i] != b[i]) { same = 0; break; }
        ok(same, "CRUSH: the block path and the per-sample path agree",
           "fx_chan_block and fx_chan_tick have drifted apart");
    }
}

/* --- the delay ------------------------------------------------------------
 *
 * Its own function rather than another paragraph of test_rack, because it
 * needs more frames than a block: the SHORTEST delay this offers is 441
 * samples and test_rack's buffers are 256.
 */
#define DT_FRAMES 4096

/* The long stages need to see past 1.4 seconds, so the tap search gets its
 * own buffer rather than growing the one every other case uses. */
#define DT_LONG 70000u

static int32_t dt_out[DT_FRAMES * 2];
static int32_t dt_long[DT_LONG * 2];

/* Drive one channel for `frames` samples through the PER-SAMPLE path.
 * `amp` is the impulse at frame 0; everything after it is silence. */
static void delay_impulse(fm1::fx_rack_t *r, int32_t amp, uint32_t frames)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;

    for (uint32_t i = 0; i < frames; i++) {
        dt_out[2 * i] = dt_out[2 * i + 1] = 0;
        if (i == 0) { in_l[0] += amp; in_r[0] += amp; }
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact = fx_rack_active(r, act);
        fx_rack_sample(r, r->cursor, act, nact, in_l, in_r,
                       &dt_out[2 * i], &dt_out[2 * i + 1]);
        r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;
    }
}

/* As delay_impulse, into the long buffer. */
static void delay_impulse_long(fm1::fx_rack_t *r, int32_t amp, uint32_t frames)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;

    for (uint32_t i = 0; i < frames; i++) {
        dt_long[2 * i] = dt_long[2 * i + 1] = 0;
        if (i == 0) { in_l[0] += amp; in_r[0] += amp; }
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact = fx_rack_active(r, act);
        fx_rack_sample(r, r->cursor, act, nact, in_l, in_r,
                       &dt_long[2 * i], &dt_long[2 * i + 1]);
        r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;
    }
}

static uint32_t dt_long_peak(uint32_t from, uint32_t to)
{
    uint32_t best = from;
    int32_t  mag = -1;
    for (uint32_t i = from; i < to; i++) {
        int32_t v = dt_long[2 * i];
        if (v < 0) v = -v;
        if (v > mag) { mag = v; best = i; }
    }
    return best;
}

/* THE LONG TIMES, AND THE RATES THAT REACH THEM.
 *
 * 371 ms was the whole range until the line learned to run slower for
 * longer times (fm1_route.h FM1_FX_DSPAN). What has to hold now is that the
 * tap still lands where the knob CLAIMS across all three rates -- a stage
 * that reads at the wrong scale is a delay whose time is silently wrong by
 * a factor of two or four, which sounds plausible and is not.
 *
 * Tolerance is a few samples at the full rate and a few line steps at the
 * slower ones: a quarter-rate line can only place a tap to within four
 * input samples, which is 0.09 ms and far below anything audible. */
static void test_delay_long(void)
{
    static fm1::fx_rack_t r;
    const uint8_t KNOB[] = { 0, 40, 80, 100, 115, 127 };
    uint32_t i;

    printf("\ndelay: the long times\n");

    for (i = 0; i < sizeof KNOB / sizeof KNOB[0]; i++) {
        uint32_t want = (uint32_t)(fm1_fx_delay_q8((int32_t)KNOB[i] << 8) >> 8);
        uint32_t got, tol;
        uint32_t sh = fm1_fx_delay_stage((int32_t)want, 0u);

        fx_rack_init(&r);
        fx_chan_set_p1(&r.ch[0], KNOB[i]);
        fx_chan_set_p2(&r.ch[0], 0);         /* one echo, no tail */
        fx_chan_set_type(&r.ch[0], FX_DELAY);
        fx_chan_set_dest(&r.ch[0], DEST_OUT);
        delay_impulse_long(&r, 20000, want + 2000u < DT_LONG ? want + 2000u
                                                             : DT_LONG);
        got = dt_long_peak(1, want + 1500u < DT_LONG ? want + 1500u : DT_LONG);
        tol = (1u << sh) * 3u + 2u;

        printf("    knob %3u: want %6u got %6u (rate FS>>%u, tol %u)\n",
               KNOB[i], want, got, sh, tol);
        ok(got + tol >= want && got <= want + tol,
           "the tap lands on the time the knob claims",
           "a rate stage is reading at the wrong scale");
    }

    /* And the top of the knob has to be past a quarter note at 120 BPM --
     * 500 ms -- which is the whole reason any of this changed. */
    {
        uint32_t top = (uint32_t)(fm1_fx_delay_q8(127 << 8) >> 8);
        printf("    longest: %u samples (%u ms)\n", top, top * 1000u / 44100u);
        ok(top * 1000u / 44100u >= 1400u,
           "the longest delay is past 1.4 s",
           "a quarter note at 120 BPM is 500 ms and this used to stop at 371");
    }
}

/* Where the biggest sample of one side of dt_long sits. */
static uint32_t dt_long_peak_side(int side, uint32_t from, uint32_t to)
{
    uint32_t best = from;
    int32_t  mag = -1;
    for (uint32_t i = from; i < to; i++) {
        int32_t v = dt_long[2 * i + side];
        if (v < 0) v = -v;
        if (v > mag) { mag = v; best = i; }
    }
    return best;
}

/* DELAY SPREAD: where the right tap lands, at every knob position.
 *
 * One mono line and two taps -- the left always at TIME, the right at a
 * fraction of it. That fraction IS the control, so this measures it
 * directly: send one impulse, find each side's peak, and read the ratio off
 * the two positions. That measurement is what this test has always been
 * worth; what changed is that there are 128 of them rather than three.
 *
 * SPREAD replaced MODE, so the three things that could silently break are
 * (docs/dsp/DELAY.md D7):
 *
 *   1. the sweep is monotone and has no step where the old three positions
 *      were -- a continuous knob built out of a quantiser reads as three
 *      plateaux and a cliff, which is exactly what MODE was;
 *   2. knob 0 and knob 64 land on the OLD SINGLE and PING-PONG positions
 *      exactly, or every patch ever dialled moves its stereo image. An
 *      unset slot is 64, so the second one is also the default;
 *   3. the right tap GLIDES to a new ratio rather than jumping to it
 *      (test_delay_spread_slew below).
 *
 * Measured at TIME knob 40, where a tap is about 2130 samples and one Q8
 * ratio unit is about eight of them -- fine enough for the steps to be
 * visible and coarse enough that the peak search is unambiguous. */
#define DT_SPR_KNOB 40u

static uint32_t dt_spr_pos[128];        /* right-tap peak, per knob position */

static void test_delay_spread(void)
{
    static fm1::fx_rack_t r;
    const uint32_t want =
        (uint32_t)(fm1_fx_delay_q8((int32_t)DT_SPR_KNOB << 8) >> 8);
    const uint32_t span = want + 2000u < DT_LONG ? want + 2000u : DT_LONG;
    uint32_t v, step[127], sorted[127], med;
    uint32_t i, j, mono = 1, wide = 0, lmoved = 0;

    printf("\ndelay: SPREAD places the right tap (left tap %u samples)\n", want);

    for (v = 0; v < 128u; v++) {
        uint32_t lp;

        /* Slots BEFORE the type, which is how the delay gets measured:
         * fx_chan_set_type is the only thing that snaps d_q8 onto its
         * target, and set_p1 on an already-running delay slews there over
         * seconds. Set the type first and the first echo lands wherever the
         * glide happens to have reached. The slots survive the change and
         * are replayed, SPREAD included. */
        fx_rack_init(&r);
        fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)DT_SPR_KNOB << 8); /* TIME */
        fx_chan_set_slot_q8(&r.ch[0], 2, 0);                    /* no tail */
        fx_chan_set_slot_q8(&r.ch[0], 4, (int32_t)v << 8);      /* SPREAD */
        fx_chan_set_type(&r.ch[0], FX_DELAY);
        fx_chan_set_dest(&r.ch[0], DEST_OUT);

        delay_impulse_long(&r, 20000, span);
        lp = dt_long_peak_side(0, 1, span);
        dt_spr_pos[v] = dt_long_peak_side(1, 1, span);

        /* The left tap is where the feedback is taken from, so the loop
         * period is TIME at every spread. */
        if (!(lp + 4u >= want && lp <= want + 4u)) lmoved = 1;
    }

    printf("    right tap, knob 0..127:");
    for (v = 0; v < 128u; v++) {
        if (v % 16u == 0u) printf("\n      %3u:", v);
        printf(" %5u", dt_spr_pos[v]);
    }
    printf("\n");

    ok(!lmoved,
       "the left tap stays on TIME at every SPREAD",
       "SPREAD moved the tap the feedback loop is measured from");

    for (v = 0; v + 1u < 128u; v++) {
        if (dt_spr_pos[v + 1u] > dt_spr_pos[v]) mono = 0;
        step[v] = dt_spr_pos[v] >= dt_spr_pos[v + 1u]
                ? dt_spr_pos[v] - dt_spr_pos[v + 1u] : 0u;
        if (step[v] > want / 64u) wide = 1;
    }
    for (v = 0; v < 127u; v++) sorted[v] = step[v];
    for (i = 1; i < 127u; i++) {           /* insertion sort, 127 entries */
        uint32_t t = sorted[i];
        for (j = i; j > 0u && sorted[j - 1u] > t; j--) sorted[j] = sorted[j - 1u];
        sorted[j] = t;
    }
    med = sorted[63];

    printf("    steps: median %u, largest %u, limit TIME/64 = %u\n",
           med, sorted[126], want / 64u);
    ok(mono,
       "the right tap moves one way across the whole SPREAD knob",
       "the sweep is not monotone: a quantiser or a non-monotone table");
    ok(!wide,
       "and never by more than TIME/64 in one step",
       "the knob steps the tap far enough to be heard as a jump, not a sweep");

    /* No discontinuity where the three old MODE positions were. 42 and 43
     * are where the old DUAL ratio (171/256) now lands, 64 is the old
     * PING-PONG anchor, and 85 sits beside the old quantiser's second
     * boundary -- the four DELAY.md D7 names. */
    {
        const uint32_t AT[] = { 42u, 43u, 64u, 85u };
        uint32_t k, bad = 0;
        printf("    step at the old MODE positions:");
        for (k = 0; k < 4u; k++) {
            printf(" %u:%u", AT[k], step[AT[k] - 1u]);
            if (step[AT[k] - 1u] * 2u > med * 3u) bad = 1;
        }
        printf("  (limit 1.5 x median = %u.%u)\n", med * 3u / 2u,
               (med * 3u % 2u) * 5u);
        ok(!bad,
           "and no step at the old MODE positions is 1.5x the median step",
           "the old three-position quantiser is still in there somewhere");
    }

    /* THE TWO POSITIONS THAT MAY NOT MOVE. Every patch ever saved holds a
     * byte in slot 4; 0 was SINGLE and 64 -- the unset default -- was
     * PING-PONG, so those two tap positions are a compatibility contract
     * and not a preference. Measured, not read back out of the setter. */
    printf("    knob   0: right %5u, want %5u (the old SINGLE)\n",
           dt_spr_pos[0], want);
    ok(dt_spr_pos[0] + 4u >= want && dt_spr_pos[0] <= want + 4u,
       "SPREAD 0 is exactly where MODE = SINGLE was",
       "every patch with SPREAD at the bottom just changed its stereo image");
    printf("    knob  64: right %5u, want %5u (the old PING-PONG, "
           "and the unset default)\n", dt_spr_pos[64], want / 2u);
    ok(dt_spr_pos[64] + 4u >= want / 2u && dt_spr_pos[64] <= want / 2u + 4u,
       "SPREAD 64 is exactly where MODE = PING-PONG was",
       "an unset slot is 64: every patch written before SPREAD just moved");
    printf("    knob 127: right %5u, want %5u (T/4, the new top)\n",
           dt_spr_pos[127], want / 4u);
    ok(dt_spr_pos[127] + 4u >= want / 4u && dt_spr_pos[127] <= want / 4u + 4u,
       "SPREAD 127 is T/4",
       "the top of the knob is not the quarter the panel prints");

    /* The same two anchors as EXACT RATIOS rather than as tap positions
     * within four samples. The measurement above is the one that matters --
     * it is the sound -- but it cannot tell 256 from 255, and 255 is a
     * stereo image that has moved on every patch ever saved. */
    {
        fm1::fx_chan_t c;
        const struct { uint8_t v; uint16_t r; } A[] = {
            { 0u, 256u }, { 64u, 128u }, { 127u, 64u }
        };
        uint32_t k, exact = 1;
        printf("    the ratio, exactly: ");
        for (k = 0; k < 3u; k++) {
            printf("%u -> %u/256%s", A[k].v, fm1_fx_dly_spread(A[k].v),
                   k < 2u ? ", " : "\n");
            if (fm1_fx_dly_spread(A[k].v) != A[k].r) exact = 0;
        }
        ok(exact,
           "SPREAD 0, 64 and 127 are exactly 256, 128 and 64 in Q8",
           "the anchors are off by a unit: every saved patch has moved");

        /* And the untouched default, which is the same 128 by a different
         * route: fx_chan_init's own value, not the knob's. */
        fm1::fx_chan_init(&c);
        fm1::fx_chan_set_type(&c, FX_DELAY);
        printf("    a delay nobody has touched: %u/256\n", c.d_rmul);
        ok(c.d_rmul == 128u,
           "a delay nobody has set SPREAD on is still ping-pong",
           "the default moved: every patch written before SPREAD changed");

        /* What the screen says, from the same mapper -- the fault this
         * directory exists to catch is a panel printing a number the engine
         * is not delivering, and SPREAD prints a RATIO, so it is checkable
         * against the ratio itself. */
        printf("    the screen reads: T/%u.%u, T/%u.%u, T/%u.%u\n",
               fm1_fx_dly_spread_d10(0) / 10u, fm1_fx_dly_spread_d10(0) % 10u,
               fm1_fx_dly_spread_d10(64) / 10u, fm1_fx_dly_spread_d10(64) % 10u,
               fm1_fx_dly_spread_d10(127) / 10u, fm1_fx_dly_spread_d10(127) % 10u);
        ok(fm1_fx_dly_spread_d10(0) == 10u && fm1_fx_dly_spread_d10(64) == 20u
           && fm1_fx_dly_spread_d10(127) == 40u,
           "and the panel prints T/1.0, T/2.0 and T/4.0 at those three",
           "the screen and the tap ratio disagree");
    }
}

/* SPREAD GLIDES, AND AT WHAT RATE.
 *
 * The ratio is continuous now, so the right tap has to arrive the way the
 * left one does -- by walking. Slewing the RATIO instead would move the tap
 * by TIME/256 samples a unit, which at the longest TIME is 256 samples per
 * knob step and a tear (docs/dsp/DELAY.md 2.4, 6.5); and applying it at
 * once, which is what MODE did, is the same tear in one go.
 *
 * Measured the way test_delay_glide measures TIME's: snap the tap with a
 * type change, move the knob to the far end, run the per-sample path with
 * silence until the tap arrives, and watch every step on the way. At TIME
 * 127 the right tap travels 65504 - 16376 = 49128 samples, which is the
 * longest journey this control has. */
static void test_delay_spread_slew(void)
{
    static fm1::fx_rack_t r;
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    const long LIMIT = 44100L * 30;
    int dir;

    printf("\ndelay: SPREAD glides the right tap, it does not step it\n");

    for (dir = 0; dir < 2; dir++) {
        int32_t from, to, worst = 0;
        long n;

        fx_rack_init(&r);
        fx_chan_set_slot_q8(&r.ch[0], 1, 127 << 8);        /* the longest TIME */
        fx_chan_set_slot_q8(&r.ch[0], 2, 0);
        fx_chan_set_slot_q8(&r.ch[0], 4, dir ? (127 << 8) : 0);
        fx_chan_set_type(&r.ch[0], FX_DELAY);
        fx_chan_set_dest(&r.ch[0], DEST_OUT);
        from = r.ch[0].d_rq8;
        fx_chan_set_slot_q8(&r.ch[0], 4, dir ? 0 : (127 << 8));
        to = r.ch[0].d_rtgt;

        ok(r.ch[0].d_rq8 == from,
           "moving SPREAD does not move the tap on the spot",
           "the knob writes the read position directly: that is the tear");

        for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;
        for (n = 0; n < LIMIT && r.ch[0].d_rq8 != to; n++) {
            int32_t ol = 0, orr = 0, was = r.ch[0].d_rq8, d;
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
            d = r.ch[0].d_rq8 - was;
            if (d < 0) d = -d;
            if (d > worst) worst = d;
        }

        printf("    %s: %6d -> %6d samples in %7ld samples = %6.3f s,"
               " biggest step %d/256 of a sample\n",
               dir ? "T/4 -> T/1" : "T/1 -> T/4", from >> 8, to >> 8,
               n, (double)n / 44100.0, worst);
        ok(r.ch[0].d_rq8 == to && n <= 44100L * 4,
           "a full SPREAD sweep finishes inside four seconds",
           "the right tap's slew rate is too slow to be a gesture");
        ok(n >= 44100L / 2,
           "and it is a glide, not a jump",
           "the right tap arrives at once: a delay read at a new point tears");
        ok(worst <= FM1_FX_DSLEW,
           "and no single sample moves it further than the left tap moves",
           "the right tap is slewing faster than FM1_FX_DSLEW allows");
    }
}

/* One DFT bin of the left channel of dt_long, by Goertzel. `k` must be a
 * whole bin index, which is the entire reason the window below is a whole
 * number of loop periods: the comb peaks then land dead centre and there is
 * no leakage to correct for and no window to apologise for. Host-side, so
 * double and libm are fine -- the integer rule is for the engine. */
static double dt_long_bin(long n, long k)
{
    double w = 2.0 * M_PI * (double)k / (double)n;
    double cw = cos(w), sw = sin(w), c = 2.0 * cw;
    double s1 = 0.0, s2 = 0.0;
    for (long i = 0; i < n; i++) {
        double s0 = (double)dt_long[2 * i] + c * s1 - s2;
        s2 = s1; s1 = s0;
    }
    double re = s1 - s2 * cw, im = s2 * sw;
    return 2.0 * sqrt(re * re + im * im) / (double)n;
}

/* HICUT: THE KNOB THAT WAS DRAWN AND NEVER WIRED.
 *
 * Slot 3 of a delay is labelled DAMP in FM1_FX_PN and printed as a
 * percentage, and until this was fixed it reached fx_chan_set_p3, which
 * acts only for FX_LP and FX_HP. The damping one-pole in the feedback path
 * stayed wherever fx_chan_init left it -- every repeat this instrument has
 * ever made had the same tone, whatever the panel said.
 *
 * SO THIS MEASURES THE SPECTRUM AND NOT A STORED BYTE. The byte was always
 * stored correctly; a test that read it back would have passed for the whole
 * life of the bug. What has to move is the sound of the repeats.
 *
 * The setup is DELAY.md 5.0(1): TIME forced to 4096 samples at stage 0, so
 * the 65536-sample capture is exactly 16 whole loop periods and comb peak m
 * is bin 16*m. 4096 is not a table entry, so d_q8/d_tgt/d_sh are set
 * directly -- the public setter is for test_delay_long, where the table is
 * what is being tested. FEEDBACK 64 so the tail is 90 dB down well inside
 * the window and nothing is truncated into leakage.
 *
 * The three bins: 107.7 Hz for the level the damping must NOT move (a
 * one-pole's DC gain is 1, so if this walks with the knob the filter has
 * been put on the output or it is normalising), and 1076.7 / 8074.9 Hz for
 * the tilt it must. */
#define DD_T    4096            /* the loop period, samples */
#define DD_LAPS 8
#define DD_N    (DD_T * (DD_LAPS + 1))

/* Energy of one repeat above about 4 kHz.
 *
 * Three cascaded one-pole high-passes at 4 kHz -- 18 dB an octave, which is
 * enough to make this a band measurement rather than a level measurement,
 * and it is a reference filter in double so none of the engine's own
 * arithmetic is in the answer. The whole response is filtered once and then
 * cut into laps, so the filter's own settling is outside lap 1. */
static double dd_hp[DD_N];

static void dd_highpass(void)
{
    const double a = 1.0 / (1.0 + 2.0 * M_PI * 4000.0 / 44100.0);
    double y[3] = { 0, 0, 0 }, px[3] = { 0, 0, 0 };
    for (long i = 0; i < DD_N; i++) {
        double x = (double)dt_long[2 * i];
        for (int s = 0; s < 3; s++) {
            double o = a * (y[s] + x - px[s]);
            px[s] = x; y[s] = o; x = o;
        }
        dd_hp[i] = x;
    }
}

static double dd_lap_db(int lap)
{
    double e = 0.0;
    for (long i = (long)lap * DD_T; i < (long)(lap + 1) * DD_T; i++)
        e += dd_hp[i] * dd_hp[i];
    return 10.0 * log10(e / (double)DD_T + 1e-12);
}

static void test_delay_damp(void)
{
    static fm1::fx_rack_t r;
    const uint8_t KNOB[] = { 0, 32, 64, 96, 127 };
    const unsigned NK = sizeof KNOB / sizeof KNOB[0];
    double lap[5][DD_LAPS + 1], fall[5], lo[5];
    unsigned i;
    int j, darken = 1, opens = 1, level = 1;

    printf("\ndelay: HICUT moves the damping in the feedback path\n");
    printf("    %-9s %9s %9s %9s %9s %9s  %10s\n", "knob",
           "lap 1", "lap 2", "lap 4", "lap 6", "lap 8", "8 minus 1");

    for (i = 0; i < NK; i++) {
        fx_rack_init(&r);
        fx_chan_set_slot_q8(&r.ch[0], 0, 127 << 8);              /* MIX: wet */
        fx_chan_set_slot_q8(&r.ch[0], 2, 110 << 8);              /* FEEDBACK */
        fx_chan_set_slot_q8(&r.ch[0], 3, (int32_t)KNOB[i] << 8); /* HICUT */
        fx_chan_set_slot_q8(&r.ch[0], 4, 0);                     /* SINGLE */
        fx_chan_set_type(&r.ch[0], FX_DELAY);
        fx_chan_set_dest(&r.ch[0], DEST_OUT);
        r.ch[0].d_tgt = r.ch[0].d_q8 = DD_T << 8;
        r.ch[0].d_sh  = 0;

        delay_impulse_long(&r, 20000, (uint32_t)DD_N);
        /* The level the damping must NOT move, measured on a comb peak:
         * DD_N is a whole number of loop periods, so bin DD_LAPS+1 per lap
         * lands dead centre. A one-pole is unity at DC. */
        lo[i] = 20.0 * log10(dt_long_bin(DD_N, (DD_LAPS + 1) * 10) + 1e-12);
        dd_highpass();
        for (j = 1; j <= DD_LAPS; j++) lap[i][j] = dd_lap_db(j);
        fall[i] = lap[i][DD_LAPS] - lap[i][1];
        printf("    HICUT %3u %+9.1f %+9.1f %+9.1f %+9.1f %+9.1f  %+10.1f dB\n",
               KNOB[i], lap[i][1], lap[i][2], lap[i][4], lap[i][6],
               lap[i][DD_LAPS], fall[i]);
    }

    /* D9. At EVERY setting, every repeat is darker than the one before it.
     * A delay whose repeats brighten has its damping outside the loop, or
     * inverted, or is feeding the loop something the input never had. */
    for (i = 0; i < NK; i++)
        for (j = 2; j <= DD_LAPS; j++)
            if (lap[i][j] >= lap[i][j - 1]) darken = 0;
    ok(darken,
       "the repeats darken above 4 kHz, every lap, at every HICUT",
       "the damping is bypassed, inverted, or outside the feedback loop");

    /* And the knob is what sets how fast. Checked at every step, because a
     * map with a plateau in it passes an end-to-end check. */
    for (i = 1; i < NK; i++)
        if (fall[i] <= fall[i - 1] + 3.0) opens = 0;
    ok(opens,
       "every step of HICUT slows that darkening, by 3 dB or more",
       "slot 3 is not reaching c->damp: the knob is drawn and not wired");

    printf("    HICUT 0 loses %+.1f dB over eight laps, HICUT 127 %+.1f dB:"
           " a span of %.1f dB\n", fall[0], fall[4], fall[4] - fall[0]);
    ok(fall[4] - fall[0] > 25.0,
       "HICUT spans more than 25 dB of repeat brightness over eight laps",
       "the knob moves something, but not enough of it to be the damping");

    /* The thing it must not do: a one-pole's DC gain is 1, so the level down
     * at the fundamental is none of this knob's business. If it walks, the
     * filter has been put on the output or it is normalising. */
    printf("    level at 107.7 Hz across the knob: ");
    for (i = 0; i < NK; i++) {
        printf("%+.2f ", lo[i]);
        if (fabs(lo[i] - lo[NK - 1]) > 1.0) level = 0;
    }
    printf("dB\n");
    ok(level,
       "HICUT leaves the level at 108 Hz alone, within 1 dB",
       "the damping is on the output or it is normalising, not in the loop");
}

/* THE TIME GLIDE, END TO END, IN SECONDS.
 *
 * FM1_FX_DSLEW was set when the line stopped at 16376 samples and a full
 * sweep crossed in 2.9 s. The line now reaches 65504 and the same constant
 * dragged the same sweep out to 11.8 s, which is not a glide, it is the
 * knob being ignored for ten seconds.
 *
 * Measured the only way that means anything: put the knob at one end, snap
 * the tap there with a type change, move the knob to the other end and run
 * the per-sample path with silence until d_q8 reaches d_tgt. Both
 * directions, because the stage hysteresis makes them different journeys. */
static void test_delay_glide(void)
{
    static fm1::fx_rack_t r;
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    const long LIMIT = 44100L * 30;
    int dir;

    printf("\ndelay: TIME glides across the whole range in about three seconds\n");

    for (dir = 0; dir < 2; dir++) {
        int32_t from, to;
        long n;

        fx_rack_init(&r);
        fx_chan_set_slot_q8(&r.ch[0], 1, dir ? (127 << 8) : 0);
        fx_chan_set_type(&r.ch[0], FX_DELAY);
        fx_chan_set_dest(&r.ch[0], DEST_OUT);
        from = r.ch[0].d_q8;
        fx_chan_set_slot_q8(&r.ch[0], 1, dir ? 0 : (127 << 8));
        to = r.ch[0].d_tgt;

        for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;
        for (n = 0; n < LIMIT && r.ch[0].d_q8 != to; n++) {
            int32_t ol = 0, orr = 0;
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        }

        printf("    %s: %6d -> %6d samples in %7ld samples = %6.3f s\n",
               dir ? "127 -> 0" : "0 -> 127", from >> 8, to >> 8,
               n, (double)n / 44100.0);
        ok(r.ch[0].d_q8 == to && n <= 44100L * 4,
           "a full TIME sweep finishes inside four seconds",
           "FM1_FX_DSLEW is still set for the 371 ms line this used to be");
        ok(n >= 44100L / 2,
           "and it is still a glide, not a jump",
           "the slew has been removed: a delay read at a new point clicks");
    }
}

/* Where the biggest sample of one side sits, searching from `from`. */
static uint32_t dt_peak_at(int side, uint32_t from, uint32_t to)
{
    uint32_t best = from;
    int32_t  mag = -1;
    for (uint32_t i = from; i < to; i++) {
        int32_t v = dt_out[2 * i + side];
        if (v < 0) v = -v;
        if (v > mag) { mag = v; best = i; }
    }
    return best;
}

static void test_delay(void)
{
    static fm1::fx_rack_t r;
    printf("\ndelay\n");

    /* TIME 0 is 441 samples, 10 ms. The left tap sits there and the right
     * at half of it -- that is the ping-pong, and it is the one thing about
     * this effect that cannot be read off a meter. */
    fx_rack_init(&r);
    fx_chan_set_p1(&r.ch[0], 0);
    fx_chan_set_p2(&r.ch[0], 0);        /* no feedback: one echo, no tail */
    fx_chan_set_type(&r.ch[0], FX_DELAY);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    delay_impulse(&r, 20000, 2048);
    {
        uint32_t pl = dt_peak_at(0, 1, 2048);
        uint32_t pr = dt_peak_at(1, 1, 2048);
        printf("    TIME 0: left tap at %u, right tap at %u (expect 441/220)\n",
               pl, pr);
        ok(pl >= 440 && pl <= 442, "DELAY's left tap lands on the stated time",
           "the time knob and the tap disagree");
        ok(pr >= 219 && pr <= 222, "and the right tap at half of it",
           "the ping-pong bounce is in the wrong place");
    }

    /* FEEDBACK has to decay and the repeats have to be spaced by TIME, not
     * by half of it -- the loop is taken from the left tap only. */
    fx_rack_init(&r);
    fx_chan_set_p1(&r.ch[0], 0);
    fx_chan_set_p2(&r.ch[0], 100);
    fx_chan_set_type(&r.ch[0], FX_DELAY);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    delay_impulse(&r, 20000, DT_FRAMES);
    {
        uint32_t p1 = dt_peak_at(0, 1, 700);
        uint32_t p2 = dt_peak_at(0, 700, 1150);
        int32_t  a1 = dt_out[2 * p1], a2 = dt_out[2 * p2];
        if (a1 < 0) a1 = -a1;
        if (a2 < 0) a2 = -a2;
        printf("    repeats at %u (%d) and %u (%d)\n", p1, a1, p2, a2);
        ok(p2 >= p1 + 439 && p2 <= p1 + 443,
           "DELAY repeats are spaced by TIME", "the feedback tap is wrong");
        /* The ratio here is well below the 0.75 the FEEDBACK knob sets, and
         * that is the damping doing its job rather than a fault: an impulse
         * is all high frequency and the one-pole in the loop is at 4186 Hz,
         * so the SECOND pass of a click keeps about a third of it. A tone
         * at drone pitch loses almost nothing. The bound is loose on
         * purpose -- what it has to catch is a repeat that vanished or one
         * that grew. */
        ok(a2 < a1 && a2 > a1 / 8,
           "and each repeat is quieter than the last but still there",
           "feedback is not decaying, or has vanished");
    }

    /* Maximum feedback, driven continuously, must stay bounded. The line is
     * int16 and anything that walked out of it would wrap into noise, which
     * is the one failure mode that is not fun. */
    fx_rack_init(&r);
    fx_chan_set_p1(&r.ch[0], 20);
    fx_chan_set_p2(&r.ch[0], 127);
    fx_chan_set_type(&r.ch[0], FX_DELAY);
    fx_chan_set_dest(&r.ch[0], DEST_OUT);
    {
        int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
        int32_t worst = 0;
        int bounded = 1;
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
        for (uint32_t i = 0; i < 200000; i++) {
            int32_t ol = 0, orr = 0;
            in_l[0] += 32768; in_r[0] += 32768;     /* 1.0, for ever */
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
            if (ol < 0) ol = -ol;
            if (ol > worst) worst = ol;
            if (ol > 5 * 32768) { bounded = 0; break; }
        }
        printf("    worst output under continuous 1.0 at full feedback: %d\n", worst);
        ok(bounded, "DELAY at full feedback saturates instead of wrapping",
           "the line escaped int16 -- a scream became white noise");
    }

    /* The HEADROOM the whole int16 scheme exists to protect, pinned at both
     * ends of it. fx_line_pack scales by four and soft-clips, so the line
     * is EXACT to 2.0 and knees from there to a ceiling of 4.0 -- which is
     * "about 4.0 with four voices at full level", the number fm1_rack.h
     * gives for the bus. What must not happen is the fault that header
     * records twice, for the comb and then for its own filters: a hard
     * clip at Q15, inside the loop, eighteen decibels down and invisible. */
    {
        static const struct { int32_t in; const char *what; } hd[2] = {
            { 2 * 32768, "DELAY is exact to 2.0, the line's linear range" },
            { 4 * 32768, "and knees to the bus ceiling above it, not to Q15" },
        };
        for (int k = 0; k < 2; k++) {
            int32_t peak;
            fx_rack_init(&r);
            fx_chan_set_p1(&r.ch[0], 0);
            fx_chan_set_p2(&r.ch[0], 0);
            fx_chan_set_type(&r.ch[0], FX_DELAY);
            fx_chan_set_dest(&r.ch[0], DEST_OUT);
            delay_impulse(&r, hd[k].in, 1024);
            peak = dt_out[2 * dt_peak_at(0, 1, 1024)];
            if (peak < 0) peak = -peak;
            printf("    %d.0 in, %d out (%d%%)\n", hd[k].in / 32768, peak,
                   (int)((int64_t)peak * 100 / hd[k].in));
            /* 2.0 within 0.1%; 4.0 must still deliver at least 3.0, which a
             * Q15 line would have returned as 1.0. */
            ok(k == 0 ? (peak > hd[k].in - 64 && peak <= hd[k].in + 64)
                      : (peak >= 3 * 32768 && peak <= 4 * 32768 + 64),
               hd[k].what,
               "the line's scaling is not what fx_line_pack documents");
        }
    }

    /* And the two paths agree, as for every other effect here. The delay
     * has 32 KiB of state, so this also checks the cursor arithmetic: the
     * block path indexes from w0 + i, the per-sample path from the rack's
     * own cursor, and those have to be the same positions. */
    {
        static fm1::fx_rack_t ra, rb;
        static int32_t a[DT_FRAMES * 2], b[DT_FRAMES * 2];
        int same = 1;
        uint32_t bad = 0;

        fx_rack_init(&ra); fx_rack_init(&rb);
        for (int k = 0; k < 2; k++) {
            fm1::fx_rack_t *rr = k ? &rb : &ra;
            fx_chan_set_p1(&rr->ch[0], 30);
            fx_chan_set_p2(&rr->ch[0], 90);
            fx_chan_set_type(&rr->ch[0], FX_DELAY);
            fx_chan_set_dest(&rr->ch[0], DEST_OUT);
        }

        delay_impulse(&ra, 20000, DT_FRAMES);
        for (uint32_t i = 0; i < DT_FRAMES * 2u; i++) a[i] = dt_out[i];

        for (uint32_t i = 0; i < DT_FRAMES * 2u; i++) b[i] = 0;
        b[0] = b[1] = 20000;
        for (uint32_t off = 0; off < DT_FRAMES; off += FM1_BLOCK) {
            fx_chan_block(&rb.ch[0], rb.cursor, &b[2 * off], FM1_BLOCK);
            rb.cursor = (rb.cursor + FM1_BLOCK) & FM1_FX_LMASK;
        }
        for (uint32_t i = 0; i < DT_FRAMES * 2u; i++)
            if (a[i] != b[i]) { same = 0; bad = i; break; }
        if (!same) printf("    first difference at sample %u: %d vs %d\n",
                          bad, a[bad], b[bad]);
        ok(same, "DELAY: the block path and the per-sample path agree",
           "fx_chan_block and fx_chan_tick have drifted apart");
    }
}

/* --- the reverb -----------------------------------------------------------
 *
 * Streaming measurements rather than a captured buffer: at DECAY 127 the
 * tail runs for twenty seconds, which is 880,000 frames and not something
 * to hold in a test's .bss.
 */
struct rv_stat {
    int32_t  peak;          /* biggest sample anywhere */
    int64_t  energy;        /* sum of |L| over the whole run */
    int64_t  tail;          /* sum of |L| over the LAST tenth of it */
    int64_t  slope;         /* sum of |L[n] - L[n-1]|: how bright it is */
    uint32_t diff;          /* frames where L and R disagree */
};

/* Impulse at frame 0 (amp), then `frames` of silence through the per-sample
 * path. `hold` drives a constant instead, for the runaway check. */
static void rv_run(fm1::fx_rack_t *r, int32_t amp, uint32_t frames,
                   int hold, rv_stat *st)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    int32_t prev = 0;

    for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
    st->peak = 0; st->energy = 0; st->tail = 0; st->slope = 0; st->diff = 0;

    for (uint32_t i = 0; i < frames; i++) {
        int32_t ol = 0, orr = 0, m;
        if (hold || i == 0) { in_l[0] += amp; in_r[0] += amp; }
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact = fx_rack_active(r, act);
        fx_rack_sample(r, r->cursor, act, nact, in_l, in_r, &ol, &orr);
        r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;

        if (ol != orr) st->diff++;
        m = ol < 0 ? -ol : ol;
        if (m > st->peak) st->peak = m;
        st->energy += m;
        if (i >= frames - frames / 10) st->tail += m;
        st->slope += (ol - prev) < 0 ? -(int64_t)(ol - prev) : (ol - prev);
        prev = ol;
    }
}

/* TYPE FIRST, THEN THE SLOTS -- which is the order the engine itself uses
 * (ApplyGlobal sets a type, then parameters arrive).
 *
 * It used to be the other way round and that broke the moment the reverb's
 * controls became slots: fx_chan_set_type replays a reverb's slots from
 * c->p[], so anything set beforehand was overwritten by the defaults.
 * DECAY 10 and DECAY 120 then measured identical, which is what test_verb
 * reported. */
static void rv_patch(fm1::fx_rack_t *r, uint8_t decay, uint8_t damp)
{
    fx_rack_init(r);
    fx_chan_set_type(&r->ch[0], FX_VERB);
    fx_chan_set_slot_q8(&r->ch[0], 2, (int32_t)decay << 8);   /* DECAY */
    fx_chan_set_slot_q8(&r->ch[0], 3, (int32_t)damp  << 8);   /* DAMP  */
    fx_chan_set_dest(&r->ch[0], DEST_OUT);
}

/* --- the two faults in docs/dsp/REVERB.md section 5 that are fixed --------
 *
 * Both of these are BEHAVIOUR tests with a stated bound, and both were
 * written by first reverting the fix and watching them fail. The numbers in
 * the comments are what the reverted build printed.
 *
 * The rooms, by the knob value that selects each one. fm1_fx_room spreads
 * four bands over 0..127 and these are the middles of them, the same four
 * the probe uses. */
static const struct { uint8_t knob; const char *n; } rv_rooms[4] = {
    {  10, "ROOM"    }, {  45, "PLATE"   },
    {  75, "HALL"    }, { 110, "SHIMMER" },
};

static void rv_room(fm1::fx_rack_t *r, uint8_t room, uint8_t decay, uint8_t p2)
{
    fx_rack_init(r);
    fx_chan_set_type(&r->ch[0], FX_VERB);
    fx_chan_set_slot_q8(&r->ch[0], 1, (int32_t)room  << 8);   /* ROOM  */
    fx_chan_set_slot_q8(&r->ch[0], 2, (int32_t)decay << 8);   /* DECAY */
    fx_chan_set_slot_q8(&r->ch[0], 3, (int32_t)p2    << 8);   /* DAMP / SHIMMER */
    fx_chan_set_dest(&r->ch[0], DEST_OUT);
}

/* REVERB.md 2.2: NOTHING IN THE TANK REMOVES DC.
 *
 * Every element is unity at z = 1 -- the damping low pass by definition, the
 * six allpasses because (1-g)/(1-g) is 1, the delays trivially -- so an
 * offset that ARRIVES is multiplied by the decay gain and added to itself
 * for ever, settling at x/(1-krt). At DECAY 127 that is fifty times.
 *
 * The source here is an explicit 2% offset on the input, which is what a
 * saw or a pulse that is not DC-corrected actually looks like. Measured as
 * the output's mean against its own RMS, so a quiet reverb with a quiet
 * rumble still fails, and taken over the LAST second of a six-second run so
 * that the accumulation has had time to happen.
 *
 * Reverted (the two fx_rv_dc calls taken back out of fx_rv1) this printed:
 *
 *     ROOM -18.3   PLATE -15.8   HALL -8.6   SHIMMER -11.6 dB
 *
 * HALL worst, because its loop is the longest and it accumulates for the
 * most laps before anything else limits it: DC was 37% of the tail. With
 * the blocker in they read
 *
 *     ROOM -62.7   PLATE -60.7   HALL -68.9   SHIMMER -61.1 dB
 *
 * so the bound is -55: six decibels below the worst fixed figure and
 * thirty-seven above the worst broken one. */
static void test_verb_dc(void)
{
    static fm1::fx_rack_t r;
    const long n = 44100L * 6, meas = 44100L;

    printf("\nreverb: DC does not accumulate in the loop (REVERB.md 2.2)\n");
    for (int k = 0; k < 4; k++) {
        int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
        double sum = 0.0, sq = 0.0, db;

        /* DECAY 127 is the worst case: the longest loop gain, so the
         * biggest multiplier on whatever DC gets in. DAMP 0 so the only
         * thing that could remove it is the blocker. */
        rv_room(&r, rv_rooms[k].knob, 127, 0);
        for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

        for (long i = 0; i < n; i++) {
            int32_t ol = 0, orr = 0;
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact;
            /* 220 Hz at 0.6 full scale, riding on 2% of DC. */
            int32_t s = (int32_t)(20000.0 * sin(2.0 * M_PI * 220.0
                                                * (double)i / 44100.0))
                      + 400;
            in_l[0] += s; in_r[0] += s;
            nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
            if (i < n - meas) continue;
            sum += (double)ol;
            sq  += (double)ol * (double)ol;
        }
        {
            double m = (double)meas;
            double dc = fabs(sum / m), rms = sqrt(sq / m);
            db = 20.0 * log10(dc / (rms + 1e-9) + 1e-12);
        }
        printf("    %-8s DC at the output after 6 s: %6.1f dB below the tail\n",
               rv_rooms[k].n, db);
        ok(db < -55.0,
           "the loop does not accumulate the offset it is fed",
           "DC is recirculating -- the in-loop blocker after the damping "
           "filter is missing or is in the wrong place (REVERB.md 2.2)");
    }
}

/* REVERB.md 2.3 and T5: THE WET LEVEL MUST NOT FOLLOW THE DECAY KNOB.
 *
 * DECAY says how LONG the tail is. If it also says how loud, the control is
 * unusable: the mix that is right at one setting is wrong at every other.
 *
 * DRIVEN WITH NOISE, and that is not a detail. The 1/sqrt(1-G^2) law is a
 * statement about laps that are mutually uncorrelated, and a steady sine
 * does not decorrelate them -- it sits on one tooth of the tank's comb, and
 * which tooth depends on the room's loop length. Measured on a 220 Hz sine
 * the four rooms disagree by a factor of eight and HALL reads flat; measured
 * on noise they agree to 0.06 dB. Fitting anything to the sine is fitting
 * the comb. (That is what FM1_RV_DSTR used to be.)
 *
 * Reverted (sqrt(1-krt^2) in FM1_RV_DCOMP and the old fitted FM1_RV_DSTR
 * of 4096/3200/0/1800) against the same measurement now:
 *
 *                 ROOM   PLATE   HALL   SHIMMER
 *     before       3.4     1.3    8.5      3.5
 *     after        1.1     1.2    5.3      0.8
 *
 * HALL being the one that took none of the correction at all, on the
 * strength of a sine measurement and an explanation about early reflections
 * that this reverb has no taps for.
 *
 * TWO BOUNDS, and the second one is an admission rather than a target.
 * Three rooms are held to 3.0 dB, which they clear by two. HALL is held to
 * 6.0, which it clears by less than one, because its input gain is 2.7
 * times the other rooms' and the compensation works by feeding MORE input
 * at short decay -- so HALL runs out of headroom before it runs out of
 * fault, and 1024 is as much correction as it can take without clipping.
 * See the measured table above FM1_RV_DSTR. Closing the rest needs
 * FM1_RV_GAIN[RV_G_HALL] lowered, which moves HALL's level and is a
 * separate change; until then this bound records where it got to. */
static void test_verb_level(void)
{
    static fm1::fx_rack_t r;
    static const uint8_t D[] = { 20, 40, 60, 80, 100, 127 };
    const long n = 44100L * 5, meas = 44100L * 2;
    uint32_t seed;

    printf("\nreverb: the wet level does not follow DECAY (REVERB.md 2.3)\n");
    for (int k = 0; k < 4; k++) {
        double lo = 1e9, hi = -1e9;
        printf("    %-8s", rv_rooms[k].n);
        for (uint32_t j = 0; j < sizeof D / sizeof D[0]; j++) {
            int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
            double sq = 0.0, dsq = 0.0, db;

            /* DAMP 0 for the three plain rooms so the loop's only loss is
             * the decay gain; SHIMMER's third slot is SHIMMER, not DAMP,
             * and 0 is the setting that leaves its loop comparable. */
            rv_room(&r, rv_rooms[k].knob, D[j], 0);
            for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;
            seed = 12345u;

            for (long i = 0; i < n; i++) {
                int32_t ol = 0, orr = 0, s;
                uint8_t act[FM1_FX_CHANS];
                uint32_t nact;
                seed = seed * 1664525u + 1013904223u;
                s = (int32_t)(int16_t)(seed >> 16) / 4;   /* ~ -12 dBFS */
                in_l[0] += s; in_r[0] += s;
                nact = fx_rack_active(&r, act);
                fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
                r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
                if (i < n - meas) continue;        /* let the tank fill */
                sq  += (double)ol * (double)ol;
                dsq += (double)s * (double)s;
            }
            db = 20.0 * log10(sqrt(sq / dsq) + 1e-9);
            if (db < lo) lo = db;
            if (db > hi) hi = db;
            printf(" %6.1f", db);
        }
        printf("   spread %4.1f dB\n", hi - lo);
        /* HALL's bound is looser, and the comment above says why. */
        ok(hi - lo < (rv_rooms[k].knob == 75 ? 6.0 : 3.0),
           "the room's wet level holds across the whole DECAY knob",
           "the level follows the decay -- FM1_RV_DCOMP's model or "
           "FM1_RV_DSTR's strength is wrong (REVERB.md 2.3)");
    }
}

/* AND THE FOUR ROOMS MUST AGREE WITH EACH OTHER.
 *
 * test_verb_level above asks whether ONE room holds its level across the
 * DECAY knob. All four passed it comfortably and the instrument was still
 * wrong, because every one of them was flat at a DIFFERENT level: the owner
 * reported HALL "a lot louder than the other verbs", and said HALL was the
 * one closest to right. Four internally-flat rooms eight decibels apart is
 * a reverb whose ROOM knob is also a volume knob, and no per-room test can
 * see it. This one compares them.
 *
 * DRIVEN WITH NOISE, for exactly the reason test_verb_level gives: on a
 * steady 220 Hz sine the four rooms sit on different teeth of their own
 * combs and the measurement is of the comb, not of the level. The tone
 * figures and the noise figures disagree by ten decibels at DECAY 100 and
 * the owner's ear agrees with the noise.
 *
 * Written by reverting FM1_RV_OTRIM to all-4096 and watching it fail. The
 * six-point mean per room, and the bound on how far apart they may be:
 *
 *                   ROOM   PLATE    HALL  SHIMMER   spread of the means
 *     all 4096    -10.58   -9.12   -2.02  -11.12          9.10 dB   FAIL
 *     FM1_RV_OTRIM  -2.02   -2.02   -2.02   -2.02         0.00 dB   ok
 *
 * TWO BOUNDS, and the second is an admission like test_verb_level's.
 *
 * The MEANS are held to 1.0 dB. That is the number the fix is about and it
 * clears it by a full decibel.
 *
 * The WORST SINGLE DECAY SETTING is held to 3.5 dB, which is looser than it
 * looks like it should be, and all of the slack is HALL's: HALL alone still
 * swings 5.4 dB across the knob (test_verb_level's own looser bound, and
 * the measured table above FM1_RV_DSTR says why -- it runs out of headroom
 * before it runs out of fault). Three rooms matched to HALL's MEAN
 * therefore cannot also match HALL at its extremes. Worst case is DECAY
 * 127, where HALL reads 0.8 against the other three at -1.8, -2.1 and -2.5:
 * 3.3 dB. Reverted it is 12.4. Closing the rest is FM1_RV_DSTR[HALL]'s
 * problem, not this table's.
 */
static void test_verb_match(void)
{
    static fm1::fx_rack_t r;
    static const uint8_t D[] = { 20, 40, 60, 80, 100, 127 };
    const uint32_t ND = (uint32_t)(sizeof D / sizeof D[0]);
    const long n = 44100L * 5, meas = 44100L * 2;
    double db[4][6];
    double mlo = 1e9, mhi = -1e9, worst = 0.0;
    uint32_t worst_at = 0;

    printf("\nreverb: the four rooms sit at the SAME level as each other\n");
    for (int k = 0; k < 4; k++) {
        double mean = 0.0;
        printf("    %-8s", rv_rooms[k].n);
        for (uint32_t j = 0; j < ND; j++) {
            int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
            double sq = 0.0, dsq = 0.0;
            uint32_t seed = 12345u;

            /* The same excitation and the same third slot as
             * test_verb_level, so the two tables are comparable line for
             * line: DAMP 0 for the plain rooms, and 0 is also the SHIMMER
             * setting that leaves its loop comparable. */
            rv_room(&r, rv_rooms[k].knob, D[j], 0);
            for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

            for (long i = 0; i < n; i++) {
                int32_t ol = 0, orr = 0, s;
                uint8_t act[FM1_FX_CHANS];
                uint32_t nact;
                seed = seed * 1664525u + 1013904223u;
                s = (int32_t)(int16_t)(seed >> 16) / 4;   /* ~ -12 dBFS */
                in_l[0] += s; in_r[0] += s;
                nact = fx_rack_active(&r, act);
                fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
                r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
                if (i < n - meas) continue;        /* let the tank fill */
                sq  += (double)ol * (double)ol;
                dsq += (double)s * (double)s;
            }
            db[k][j] = 20.0 * log10(sqrt(sq / dsq) + 1e-9);
            mean += db[k][j];
            printf(" %6.1f", db[k][j]);
        }
        mean /= (double)ND;
        if (mean < mlo) mlo = mean;
        if (mean > mhi) mhi = mean;
        printf("   mean %5.1f dB\n", mean);
    }

    /* How far apart the four are at each single setting of the knob. */
    for (uint32_t j = 0; j < ND; j++) {
        double lo = db[0][j], hi = db[0][j];
        for (int k = 1; k < 4; k++) {
            if (db[k][j] < lo) lo = db[k][j];
            if (db[k][j] > hi) hi = db[k][j];
        }
        if (hi - lo > worst) { worst = hi - lo; worst_at = j; }
    }

    printf("    room-to-room: means within %4.1f dB; worst single setting "
           "%4.1f dB at DECAY %d\n", mhi - mlo, worst, D[worst_at]);

    ok(mhi - mlo < 1.0,
       "the four rooms are the same loudness as each other",
       "the ROOM knob is also a volume knob -- FM1_RV_OTRIM no longer "
       "matches the rooms to HALL (REVERB.md 2.3)");
    /* The slack is HALL's own 5.4 dB swing across DECAY; see above. */
    ok(worst < 3.5,
       "and stay within HALL's own DECAY swing at every setting",
       "a room has drifted from HALL at one end of the DECAY knob -- "
       "check FM1_RV_DSTR before FM1_RV_OTRIM");
}

/* REVERB.md 6.0, FINDING 1: THE TWO TANK LFOs MUST NOT LOCK.
 *
 * FM1_RV_INC1 and FM1_RV_INC2 were 97390 and 58434, which are 19478 x 5 and
 * 19478 x 3 -- an exact 5:3. Both LFOs came back to their starting phase
 * every five cycles of the first, 9.99 s, for ever, while the comment above
 * them claimed they were "mutually irrational enough that the two never
 * settle into a pattern". On a held drone that is a ten-second cycle in the
 * texture of the tail.
 *
 * Two assertions, because either alone can be satisfied by a bad pair:
 *
 *   the EXACT one -- reduce the two increments by their gcd and the
 *   numerator is how many cycles of LFO1 pass before the pair repeats
 *   exactly. 5 is a defect; the bound here is 1000 cycles, 2000 seconds.
 *
 *   the APPROXIMATE one -- advance both 32-bit accumulators sample by
 *   sample for two minutes of network time and assert that no sample past
 *   the first cycle of LFO1 brings BOTH back within 1/256 of a cycle of
 *   zero. That is the test the old pair fails at 9.99 s and the new pair
 *   survives: its first 1/256 re-phase is at 314 s.
 *
 * Integer only, deliberately: it is the same arithmetic fx_rv1 does. */
static uint32_t rv_gcd(uint32_t a, uint32_t b)
{ while (b) { uint32_t t = a % b; a = b; b = t; } return a; }

static void test_verb_lfo_lock(void)
{
    const uint32_t i1 = FM1_RV_INC1, i2 = FM1_RV_INC2;
    const uint32_t g  = rv_gcd(i1, i2);
    const uint32_t eps = 0x01000000u;             /* 2^32 / 256 */
    const long     nsec = 120;                    /* of network time */
    const long     nmax = 22050L * nsec;
    const long     kmin = (long)(4294967296.0 / (double)i1);  /* one LFO1 cycle */
    uint32_t p1 = 0, p2 = 0;
    long lock = 0;

    printf("\nreverb: the two tank LFOs do not lock (REVERB.md 6.0, finding 1)\n");
    printf("    INC1 %u  INC2 %u  gcd %u -> %u : %u in lowest terms\n",
           i1, i2, g, i1 / g, i2 / g);
    ok(i1 / g >= 1000u,
       "the rate pair has no small-integer ratio",
       "the two LFOs repeat their phase relationship within 1000 cycles of "
       "LFO1 -- 97390:58434 was 5:3, a ten-second loop in the tail");

    for (long k = 1; k <= nmax; k++) {
        uint32_t d1, d2;
        p1 += i1; p2 += i2;
        if (k < kmin) continue;
        d1 = p1 < 0x80000000u ? p1 : 0u - p1;
        d2 = p2 < 0x80000000u ? p2 : 0u - p2;
        if (d1 < eps && d2 < eps) { lock = k; break; }
    }
    if (lock) printf("    both LFOs back within 1/256 cycle after %.2f s\n",
                     (double)lock / 22050.0);
    else      printf("    no re-phase within 1/256 cycle in %ld s\n", nsec);
    ok(lock == 0,
       "no common period under two minutes",
       "the pair comes back into phase within two minutes -- a tail long "
       "enough to hear it will breathe at that rate (REVERB.md 6.0)");
}

/* REVERB.md 6.0, FINDING 2: THE del2 TAP MUST NEVER SIT ON THE CLAMP.
 *
 * fx_rv_frac clamps the integer offset to len - 2, so the LFO may ask for at
 * most len - 2 - tap2 samples: 67 in the hall, 69 in the plate and the room.
 * The literal in fx_rv1 was 100, so the tap ran into the clamp and stopped
 * moving for 38.3% of every cycle in the hall and 36.9% in the other two --
 * flat-topped, with only the fraction still cycling, so the read saw-toothed
 * between len-2 and len-1 instead of sweeping.
 *
 * Walks a whole LFO cycle at 65,536 points per room and asserts the offset
 * fx_rv1 computes is inside fx_rv_frac's range at every one of them -- and
 * that the excursion is still nearly all of the headroom, so that the
 * assertion above cannot be satisfied by turning the modulation off. */
static void test_verb_tap_sweep(void)
{
    static const char *nm[fm1::RV_G_NGEO] = { "HALL ", "PLATE", "ROOM " };

    printf("\nreverb: the del2 tap sweeps without clamping "
           "(REVERB.md 6.0, finding 2)\n");
    for (int g = 0; g < fm1::RV_G_NGEO; g++) {
        const int32_t len = fm1::FX_RV_L[g][fm1::RV_DEL2];
        const int32_t tap = fm1::FX_RV_TAP2[g];
        const int32_t lim = len - 2;                 /* fx_rv_frac's clamp */
        const long    n   = 65536;
        int32_t omin = lim, omax = 0;
        long pinned = 0;

        for (long i = 0; i < n; i++) {
            uint32_t ph = (uint32_t)(((uint64_t)i << 32) / (uint64_t)n);
            /* EXACTLY the expression in fx_rv1. */
            int32_t o_q8 = (tap << 8)
                         + ((fm1::fx_rv_lfo(ph) * FM1_RV_MD2) >> 7);
            int32_t o = o_q8 >> 8;
            if (o > lim || o < 1) pinned++;
            if (o < omin) omin = o;
            if (o > omax) omax = o;
        }
        printf("    %s len %4d tap %4d headroom %3d: sweeps %d..%d, "
               "clamp at %d, pinned %.1f%%\n",
               nm[g], len, tap, lim - tap, omin, omax, lim,
               100.0 * (double)pinned / (double)n);
        ok(pinned == 0,
           "the tap stays inside the line across the whole LFO cycle",
           "the del2 tap is flat-topped against fx_rv_frac's clamp -- "
           "FM1_RV_MD2 is bigger than len - 2 - tap2 (REVERB.md 6.0)");
        ok(omax - omin >= (lim - tap) - 3,
           "and still uses the excursion the geometry allows",
           "the tap no longer sweeps what it could -- the clamp was fixed "
           "by throwing the modulation away");
    }
}

static void test_verb(void)
{
    static fm1::fx_rack_t r;
    rv_stat a, b;
    printf("\nreverb\n");

    /* The ten lines are carved out of the shared line at literal offsets,
     * and fm1_drone.cc static_asserts the total as a literal because C++
     * will not read a `static const` array in a constant expression. This
     * is the other half of that assertion: that the literal is still the
     * truth. 8180 of 16384 since the network went to half rate. */
    {
        int hall  = fm1::FX_RV_B[fm1::RV_G_HALL][FM1_RV_NLINE - 1]
                  + fm1::FX_RV_L[fm1::RV_G_HALL][FM1_RV_NLINE - 1];
        int plate = fm1::FX_RV_B[fm1::RV_G_PLATE][FM1_RV_NLINE - 1]
                  + fm1::FX_RV_L[fm1::RV_G_PLATE][FM1_RV_NLINE - 1];
        ok(hall == 8180 && hall <= (int)FM1_FX_LINE,
           "the hall's ten lines fit the channel line, at the asserted total",
           "FX_RV_B/FX_RV_L moved -- update the literal in fm1_drone.cc");
        /* The shimmer's pitch buffer is stacked straight on top of the
         * plate's lines, so FX_SH_B and the plate's total are one number
         * written in two places. */
        ok(plate == 5062 && (int)FX_SH_B == plate &&
           plate + (int)FX_SH_N <= (int)FM1_FX_LINE,
           "the plate's lines end exactly where the pitch buffer begins",
           "FX_SH_B and the plate geometry have drifted apart -- the "
           "shimmer is writing over the reverb");
    }

    /* A short room and a long one, from the same impulse. The TAIL figure
     * is the last tenth of the run, so a decay that has already finished
     * scores near zero and one that is still going does not. */
    rv_patch(&r, 10, 0);
    rv_run(&r, 20000, 44100, 0, &a);
    rv_patch(&r, 120, 0);
    rv_run(&r, 20000, 44100, 0, &b);
    printf("    DECAY 10: energy %lld, last 100 ms %lld\n",
           (long long)a.energy, (long long)a.tail);
    printf("    DECAY 120: energy %lld, last 100 ms %lld\n",
           (long long)b.energy, (long long)b.tail);
    ok(a.energy > 0 && b.energy > 0, "REVERB makes a tail at all",
       "the network is silent -- check the injection and the cursors");
    ok(b.tail > a.tail * 8,
       "and DECAY 120 is still sounding a second in where DECAY 10 is not",
       "the decay knob does not change the decay");

    /* Bright against damped, measured as the average step between samples:
     * a dark signal moves slowly. Same decay, so the only difference is the
     * one pole in each line. */
    rv_patch(&r, 100, 0);
    rv_run(&r, 20000, 44100, 0, &a);
    rv_patch(&r, 100, 120);
    rv_run(&r, 20000, 44100, 0, &b);
    {
        /* Normalised by the energy, or this would just be measuring that
         * the damped version is quieter -- which it also is. */
        int ra = a.energy ? (int)(a.slope * 100 / a.energy) : 0;
        int rb = b.energy ? (int)(b.slope * 100 / b.energy) : 0;
        printf("    brightness: DAMP 0 -> %d, DAMP 120 -> %d\n", ra, rb);
        ok(rb < ra, "DAMP darkens the tail", "the damping knob does nothing");
    }

    /* Stereo. The two sides are built from different pairs of lines, so a
     * reverb that came out mono would mean the output taps collapsed. */
    rv_patch(&r, 100, 40);
    rv_run(&r, 20000, 8192, 0, &a);
    ok(a.diff > 4096, "REVERB's two sides are decorrelated",
       "the output taps are producing the same signal");

    /* The level. A reverb whose wet is louder than its dry cannot be set
     * with the MIX knob, which is the whole reason fx_rv1 quarters its
     * input. Driven with a constant 1.0, the wet must stay in the same
     * neighbourhood rather than integrating. */
    rv_patch(&r, 100, 40);
    rv_run(&r, 32768, 200000, 1, &a);
    printf("    continuous 1.0 at DECAY 100: peak %d (%d%% of input)\n",
           a.peak, (int)((int64_t)a.peak * 100 / 32768));
    ok(a.peak > 32768 / 8 && a.peak < 3 * 32768,
       "REVERB's wet level is in the same neighbourhood as its dry",
       "the network is integrating, or the injection is too quiet to hear");

    /* And it must stay bounded at the longest decay, driven for ever. The
     * lines are int16 and anything escaping them wraps into noise. */
    rv_patch(&r, 127, 0);
    rv_run(&r, 32768, 200000, 1, &a);
    printf("    continuous 1.0 at DECAY 127: peak %d\n", a.peak);
    ok(a.peak < 5 * 32768, "REVERB at full decay saturates instead of wrapping",
       "the network escaped the line");

    /* --- DENSITY ---------------------------------------------------------
     *
     * The test this suite did not have, and the only one that would have
     * caught what was actually wrong.
     *
     * The first reverb here was a four-line feedback delay network. Every
     * assertion above passed on it -- it made a tail, DECAY changed the
     * decay, DAMP darkened it, the sides decorrelated, it stayed bounded,
     * both paths agreed -- and it sounded like "a broken chirpy resonator
     * mess", because four bare delay lines in a loop are four echo trains
     * and nothing here measured whether the echoes had merged.
     *
     * CREST FACTOR does measure it. Peak over RMS in a 10 ms window: a
     * diffuse tail is noise and scores about 3.5, the Gaussian figure; a
     * handful of separate echoes against near-silence scores 8, 15, 20.
     * Two hundred milliseconds in, a reverb has had every chance to
     * diffuse, and anything still spiky there will be heard as metal.
     */
    {
        int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
        const long at = 200 * 44100 / 1000;     /* 200 ms */
        const long win = 441;                   /*  10 ms */
        double sq = 0.0, crest;
        int32_t peak = 0;

        rv_patch(&r, 100, 0);
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
        for (long i = 0; i < at + win; i++) {
            int32_t ol = 0, orr = 0, a;
            uint8_t act[FM1_FX_CHANS];
            uint32_t nact;
            if (i == 0) { in_l[0] += 20000; in_r[0] += 20000; }
            nact = fx_rack_active(&r, act);
            fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
            r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
            if (i < at) continue;
            a = ol < 0 ? -ol : ol;
            if (a > peak) peak = a;
            sq += (double)ol * (double)ol;
        }
        crest = peak / sqrt(sq / (double)win);
        printf("    crest factor 200 ms in: %.2f (noise is ~3.5)\n", crest);
        ok(crest < 5.0,
           "REVERB's tail is diffuse, not a train of echoes",
           "crest is high -- the echoes have not merged, and this is what "
           "'chirpy resonator' sounds like");
    }

    /* --- the other two rooms ---------------------------------------------
     *
     * PLATE and SHIMMER share fx_rv1 with HALL and differ only in their
     * geometry, their diffusion and their input gain -- so what has to be
     * checked is the things that are NOT shared, and both of them have
     * already been wrong once.
     *
     * The plate indexes a different, shorter set of lines. Carrying the
     * hall's AP1 smear offset of 100 into a 71-sample AP1 walked off the
     * end of the channel and dropped a core on the first host run.
     *
     * The shimmer adds a second path round the same loop. Summing it into
     * the diffuser output put the total loop gain at 1.34 and it climbed
     * to the rail in six seconds; it is a crossfade on one tap now, so the
     * loop gain stays krt^2 whatever SHIMMER is set to. */
    {
        /* PLATE and SHIMMER are ROOMS now, not types -- one REVERB with a
         * ROOM slot. The knob value that selects each is what changes
         * here; the topology under test did not. */
        static const struct { uint8_t room; const char *n; } room[2] = {
            { 48,  "PLATE"   },      /* fm1_fx_room -> RV_PLATE   */
            { 120, "SHIMMER" },      /* fm1_fx_room -> RV_SHIMMER */
        };
        for (int k = 0; k < 2; k++) {
            int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
            int32_t peak = 0, early = 0;
            int bounded = 1;

            fx_rack_init(&r);
            fx_chan_set_p1(&r.ch[0], 127);      /* longest decay */
            fx_chan_set_p2(&r.ch[0], 127);      /* darkest / most shimmer */
            fx_chan_set_type(&r.ch[0], FX_VERB);
            fx_chan_set_slot_q8(&r.ch[0], 1, (int32_t)room[k].room << 8);
            fx_chan_set_dest(&r.ch[0], DEST_OUT);
            for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;

            /* Thirty seconds of continuous full scale. A loop gain over 1
             * shows up as the LAST second being louder than the first. */
            for (long i = 0; i < 44100L * 30; i++) {
                int32_t ol = 0, orr = 0, a;
                uint8_t act[FM1_FX_CHANS];
                uint32_t nact;
                in_l[0] += 32768; in_r[0] += 32768;
                nact = fx_rack_active(&r, act);
                fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
                r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
                a = ol < 0 ? -ol : ol;
                if (i == 44100L * 2) early = peak;
                if (a > peak) peak = a;
                if (a > 5 * 32768) { bounded = 0; break; }
            }
            printf("    %s at DECAY 127: peak after 2 s %d, after 30 s %d\n",
                   room[k].n, early, peak);
            ok(bounded, "the room stays bounded under continuous full scale",
               "it escaped -- check the loop gain");
            ok(peak < early + early / 2,
               "and is not still growing thirty seconds in",
               "the loop gain is above 1: this is the shimmer-summed-into-"
               "the-loop fault, or a decay mapped past unity");
        }
    }

    /* --- the budget --------------------------------------------------- */
    {
        uint32_t ch;
        int capped = 1, others_free = 1, releases = 1;

        /* Fill channels with reverbs until the rack says no. A patch that
         * asks for more CPU than exists does not degrade, it drops out. */
        fx_rack_init(&r);
        for (ch = 0; ch < FM1_FX_CHANS; ch++)
            fx_rack_set_type(&r, ch, FX_VERB);
        {
            uint32_t n = 0;
            for (ch = 0; ch < FM1_FX_CHANS; ch++)
                if (FX_IS_VERB(r.ch[ch].type)) n++;
            printf("    asked for %d reverbs, got %u (cap is %d)\n",
                   FM1_FX_CHANS, n, FM1_RV_MAX);
            capped = (n == FM1_RV_MAX);
        }
        ok(capped, "the rack loads only as many reverbs as it can run",
           "the cap is not being enforced -- a patch can be built that "
           "drops out, with nothing on the panel to say why");

        /* Everything else still fits anywhere. The cap is on reverbs, not
         * on effects. */
        for (ch = 0; ch < FM1_FX_CHANS; ch++) {
            fx_rack_set_type(&r, ch, FX_DELAY);
            if (r.ch[ch].type != FX_DELAY) others_free = 0;
        }
        ok(others_free, "and refuses nothing else", "the cap is too broad");

        /* Taking one out frees the slot again -- the count is live, not a
         * high-water mark. */
        fx_rack_init(&r);
        fx_rack_set_type(&r, 0, FX_VERB);
        fx_rack_set_type(&r, 1, FX_VERB);
        fx_rack_set_type(&r, 2, FX_VERB);       /* over the cap: refused */
        if (r.ch[2].type == FX_VERB) releases = 0;
        fx_rack_set_type(&r, 0, FX_NONE);       /* give one back */
        fx_rack_set_type(&r, 2, FX_VERB);       /* now it fits */
        if (r.ch[2].type != FX_VERB) releases = 0;
        ok(releases, "and frees the slot again when one is removed",
           "the count is a high-water mark rather than what is loaded");
    }

    /* Both paths, as for every other effect. The reverb carries its own
     * cursors and ignores w0 entirely, so this is checking the state
     * rather than the cursor arithmetic -- but it is the same promise. */
    {
        static fm1::fx_rack_t ra, rb;
        static int32_t pa[DT_FRAMES * 2], pb[DT_FRAMES * 2];
        int same = 1;
        uint32_t bad = 0;

        rv_patch(&ra, 80, 50);
        rv_patch(&rb, 80, 50);
        delay_impulse(&ra, 20000, DT_FRAMES);       /* per sample */
        for (uint32_t i = 0; i < DT_FRAMES * 2u; i++) pa[i] = dt_out[i];

        for (uint32_t i = 0; i < DT_FRAMES * 2u; i++) pb[i] = 0;
        pb[0] = pb[1] = 20000;
        for (uint32_t off = 0; off < DT_FRAMES; off += FM1_BLOCK) {
            fx_chan_block(&rb.ch[0], rb.cursor, &pb[2 * off], FM1_BLOCK);
            rb.cursor = (rb.cursor + FM1_BLOCK) & FM1_FX_LMASK;
        }
        for (uint32_t i = 0; i < DT_FRAMES * 2u; i++)
            if (pa[i] != pb[i]) { same = 0; bad = i; break; }
        if (!same) printf("    first difference at sample %u: %d vs %d\n",
                          bad, pa[bad], pb[bad]);
        ok(same, "REVERB: the block path and the per-sample path agree",
           "fx_chan_block and fx_chan_tick have drifted apart");
    }
}

/* --- the mixer meters ----------------------------------------------------- */

static void test_meters(void)
{
    printf("\nmixer meters\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        d.SetGate(v, v < 2);                    /* voices 1 and 2 only */
        d.SetParam(v, P_FM, 64);
        d.SetParam(v, P_MOD, 64);
        d.SetParam(v, P_LEVEL, v == 0 ? 127 : 40);
        if (v < 2) d.NoteOn(v, 45);
    }
    /* A test rig sets a patch, it does not turn a knob: without this the
     * slewed parameters are still on their way when the render below
     * samples them, and every level- or pan-dependent assertion reads a
     * value nobody set. The firmware does the same after a patch load. */
    d.SnapParams();
    for (int b = 0; b < 16; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
    }

    uint8_t m0 = d.Meter(0), m1 = d.Meter(1), m2 = d.Meter(2);
    printf("    meters: %3d %3d %3d %3d\n", m0, m1, m2, d.Meter(3));

    ok(m0 > 0, "a sounding voice reads on its meter", "meter stayed at zero");
    ok(m2 == 0, "a silent voice reads zero", "a gated-off voice is metering");

    /* The meter must follow the fader, or it is describing something other
     * than what the channel contributes. */
    ok(m0 > m1, "a louder voice reads higher than a quieter one",
       "the meter does not track LEVEL");

    /* And it must FALL. A peak meter that latches looks plausible for a few
     * seconds and then lies forever. */
    for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, 0);
    for (int b = 0; b < 4; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
    }
    uint8_t after = d.Meter(0);
    ok(after < m0, "the meter falls once the voice stops", "the meter latched");

    /* The ladder must be ordered and reach the top, or segments are dead. */
    int ladder = (FM1_METER_STEPS[FM1_METER_SEGS - 1] == 127);
    for (int i = 1; i < FM1_METER_SEGS; i++)
        if (FM1_METER_STEPS[i] <= FM1_METER_STEPS[i - 1]) ladder = 0;
    ok(ladder, "the meter ladder ascends and reaches full scale",
       "a segment is unreachable or out of order");

    for (int b = 0; b < 200; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
    }
    ok(d.Meter(0) == 0, "and reaches zero", "the meter never settles");
    ok(!d.Clipping(0), "the clip flag releases", "the channel is red forever");

    /* Drive a voice into full scale through a resonant comb and check the red
     * actually arrives -- a clip indicator that never fires is decoration. */
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    d.SetParam(0, P_LEVEL, 127);
    /* A resonant LOWPASS with its corner on the note, not a comb and no
     * longer a bandpass: the comb normalises its own resonant gain
     * (fm1_comb_set_feedback) so it cannot drive a channel past full scale by
     * design, and as of FILTER.md B2 neither can F_BP -- the bandpass tap is
     * k*v1 now, whose peak is 1.000 at every resonance, instead of the raw v1
     * whose peak was Q. The lowpass peak is still +32.1 dB at RES 127 (Q2),
     * which is the gain this rig needs and the reason the spec says the whole
     * instrument downstream has to be designed for that number.
     *
     * The corner goes on knob 37, not 45: knob position p tunes to MIDI note
     * p + 8 (FM1_TPT_CUT_OFFSET), so 37 is where the peak lands on note 45. */
    d.SetParam(0, P_F1_TYPE, F_LP);
    d.SetParam(0, P_F1_CUT, 37);        /* the note being played */
    d.SetParam(0, P_F1_RES, 127);
    d.SetParam(0, P_F1_MIX, 127);
    d.SetParam(0, P_F2_TYPE, F_LP);     /* a second one, in series */
    d.SetParam(0, P_F2_CUT, 37);
    d.SetParam(0, P_F2_RES, 127);
    d.SetParam(0, P_F2_MIX, 127);
    d.SetParam(0, P_FM, 64);
    d.SetParam(0, P_MOD, 64);
    d.NoteOn(0, 45);
    int sawRed = 0; uint8_t hottest = 0;
    /* A test rig sets a patch, it does not turn a knob: without this the
     * slewed parameters are still on their way when the render below
     * samples them, and every level- or pan-dependent assertion reads a
     * value nobody set. The firmware does the same after a patch load. */
    d.SnapParams();
    for (int b = 0; b < 400 && !sawRed; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        if (d.Meter(0) > hottest) hottest = d.Meter(0);
        if (d.Clipping(0)) sawRed = 1;
    }
    printf("    hottest with resonant LP: %d / 127\n", hottest);
    ok(sawRed, "a channel driven to full scale reports clipping",
       "the clip indicator never fires");
}

/* --- the channel EQ and drive --------------------------------------------- */

/* Energy at a given note, by running the band through its own SVF and summing
 * the band-pass output. Crude, but it answers the only question these tests
 * ask: did this band get louder or quieter? */
static int32_t band_energy(const int16_t *buf, uint32_t n, uint8_t note)
{
    /* Trapezoidal, like everything else now. This analyser was the last
     * Chamberlin left anywhere, which is a nice illustration of why the
     * sweep was worth doing: a measurement tool with the fs/6 ceiling would
     * have reported a high band as quieter than it is. */
    fm1_tpt_t s;
    fm1_tpt_init(&s);
    fm1_tpt_set_pitch(&s, (int32_t)note << 7);
    fm1_tpt_set_res(&s, 90);

    int64_t sum = 0;
    for (uint32_t i = 0; i < n; i++) {
        fm1_tpt_out_t o = fm1_tpt_tick(&s, buf[2 * i]);
        sum += (int64_t)o.bp * o.bp;
    }
    return (int32_t)(sum >> 20);
}

/* Render one voice with an EQ setting and return the block. */
static void render_eq(int16_t *buf, uint8_t band, uint8_t mode,
                      uint8_t freq, uint8_t gain, uint8_t drive)
{
    static fm1::Drone d;
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 1; v < FM1_VOICES; v++) d.SetGate(v, 0);
    d.SetParam(0, P_FM, 64);
    d.SetParam(0, P_MOD, 64);
    d.SetParam(0, P_LEVEL, 100);
    d.SetParam(0, P_DRIVE, drive);
    d.SetParam(0, P_EQ(band, P_EQ_MODE), mode);
    d.SetParam(0, P_EQ(band, P_EQ_FRQ),  freq);
    d.SetParam(0, P_EQ(band, P_EQ_GAIN), gain);
    d.NoteOn(0, 45);

    /* A test rig sets a patch, it does not turn a knob: without this the
     * slewed parameters are still on their way when the render below
     * samples them, and every level- or pan-dependent assertion reads a
     * value nobody set. The firmware does the same after a patch load. */
    d.SnapParams();
    for (int b = 0; b < 10; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
    }
}

static void test_eq(void)
{
    printf("\nchannel EQ\n");

    static int16_t flat[FM1_BLOCK * 2], cut[FM1_BLOCK * 2], boost[FM1_BLOCK * 2];

    /* Flat must be BIT-EXACTLY flat. An EQ at centre that colours the signal
     * is worse than no EQ, because every patch inherits it invisibly.
     *
     * Tested on the block directly rather than through Drone, because two
     * renders of the same patch are NOT bit-identical: Braids drives its
     * jitter from a process-global RNG that Init() does not reset. Nothing
     * here can A/B two renders sample by sample. */
    {
        fm1_eq_t e;
        fm1_eq_init(&e);
        int flatbits = 1;
        for (int32_t x = -Q15_ONE; x <= Q15_ONE; x += 37)
            if (fm1_eq_tick(&e, (q15_t)x) != (q15_t)x) { flatbits = 0; break; }
        ok(flatbits, "an EQ with every band at centre is a bit-exact no-op",
           "a flat EQ is colouring the signal");
    }

    render_eq(flat, EQ_MID, EQB_PEAK, 72, 64, 0);

    /* A mid boost must raise energy at the band, a cut must lower it. The
     * expectation is relative to the same render with the gain centred, so
     * nothing depends on the oscillator's absolute level. */
    int32_t e_flat = band_energy(flat, FM1_BLOCK, 72);
    render_eq(boost, EQ_MID, EQB_PEAK, 72, 120, 0);
    render_eq(cut,   EQ_MID, EQB_PEAK, 72,   0, 0);
    int32_t e_boost = band_energy(boost, FM1_BLOCK, 72);
    int32_t e_cut   = band_energy(cut,   FM1_BLOCK, 72);
    printf("    mid band energy: cut %d, flat %d, boost %d\n", e_cut, e_flat, e_boost);

    ok(e_boost > e_flat, "a mid boost adds energy at the band", "boost did nothing");
    ok(e_cut   < e_flat, "a mid cut removes it", "cut did nothing");

    /* The low band's pass mode is a HIGH-pass: it must remove the bottom. */
    render_eq(cut, EQ_LOW, EQB_PASS, 80, 64, 0);
    int32_t lo_flat = band_energy(flat, FM1_BLOCK, 30);
    int32_t lo_hp   = band_energy(cut,  FM1_BLOCK, 30);
    printf("    low energy: flat %d, highpassed %d\n", lo_flat, lo_hp);
    ok(lo_hp < lo_flat, "LOW in pass mode is a high-pass",
       "the low band's pass mode kept the lows");

    /* ...and the high band's is a LOW-pass, removing the top. */
    render_eq(cut, EQ_HIGH, EQB_PASS, 50, 64, 0);
    int32_t hi_flat = band_energy(flat, FM1_BLOCK, 100);
    int32_t hi_lp   = band_energy(cut,  FM1_BLOCK, 100);
    printf("    high energy: flat %d, lowpassed %d\n", hi_flat, hi_lp);
    ok(hi_lp < hi_flat, "HIGH in pass mode is a low-pass",
       "the high band's pass mode kept the highs");
}

static void test_saturator(void)
{
    printf("\ndrive\n");

    ok(fm1_saturate(0) == 0, "silence in, silence out", "the saturator has an offset");

    int symmetric = 1, monotonic = 1, bounded = 1;
    int32_t prev = fm1_saturate(-Q15_ONE);
    for (int32_t x = -Q15_ONE; x <= Q15_ONE; x += 7) {
        int32_t y = fm1_saturate(x);
        if (y > Q15_ONE || y < -Q15_ONE) bounded = 0;
        if (y < prev) monotonic = 0;
        if (fm1_saturate(-x) != -y) symmetric = 0;
        prev = y;
    }
    ok(bounded,   "bounded to Q15", "the saturator overflowed");
    ok(monotonic, "monotonic", "the curve folds instead of compressing");
    ok(symmetric, "odd symmetric (odd harmonics only, no DC)", "asymmetric");

    /* Full scale in, full scale out: a drive stage that loses level is just a
     * quiet drive stage. */
    ok(fm1_saturate(Q15_ONE) == Q15_ONE, "unity at full scale", "the curve loses level");

    /* ...and it must compress in between, or it is a wire. */
    ok(fm1_saturate(Q15_ONE / 2) > Q15_ONE / 2,
       "gain below full scale (the curve bends)", "the saturator is linear");
}

/* --- the VCA envelope ----------------------------------------------------- */

static int32_t max_step(const int16_t *buf, uint32_t frames)
{
    int32_t worst = 0;
    for (uint32_t i = 1; i < frames; i++) {
        int32_t d = buf[2 * i] - buf[2 * (i - 1)];
        if (d < 0) d = -d;
        if (d > worst) worst = d;
    }
    return worst;
}

/* THE CURVE KNOB BENDS BOTH WAYS.
 *
 * Exponential leaves fast and trails; logarithmic creeps and arrives at
 * speed; linear sits between them at the centre of the knob. Measured as the
 * share of the segment spent falling the FIRST tenth, which separates the
 * three without a reference recording.
 *
 * The durations are checked too. The logarithm grows geometrically from a
 * seed, so the seed sets how long the segment takes: too small a seed and
 * the same knob position would quietly make a release several times longer
 * than the exponential it is meant to mirror. */
static void test_env_curves(void)
{
    const struct { const char *name; uint8_t knob; } C[3] = {
        { "LOG", 0 }, { "LIN", 64 }, { "EXP", 127 },
    };
    uint32_t first[3], total[3], share[3];
    uint32_t i;

    printf("\nVCA envelope: the curve knob bends both ways\n");

    ok(fm1_env_curve_signed(64) == 0,
       "the centre of the knob is the straight line",
       "the detent and the neutral shape have come apart");
    ok(fm1_env_curve_signed(127) == 127 && fm1_env_curve_signed(0) == -127,
       "both ends reach their pure curve",
       "an end stops short, so the knob's maximum is not what it names");

    for (i = 0; i < 3; i++) {
        fm1_env_t e;
        uint32_t n = 0;
        int32_t  start;

        fm1_env_init(&e);
        fm1_env_set_release(&e, 70);
        fm1_env_set_curve_r(&e, C[i].knob);
        /* Straight to a full sustain, then let go: the release is where the
         * shape is easiest to hear and easiest to measure. */
        fm1_env_gate(&e, 1);
        e.level = FM1_ENV_ONE;
        e.stage = ENV_SUSTAIN;
        fm1_env_tick(&e);
        fm1_env_gate(&e, 0);

        start = e.level;
        first[i] = 0;
        while (e.stage != ENV_IDLE && n < 44100u * 20u) {
            fm1_env_tick(&e);
            n++;
            if (!first[i] && e.level <= start - start / 10) first[i] = n;
        }
        total[i] = n;
        share[i] = total[i] ? first[i] * 100u / total[i] : 0;
        printf("    %s: first tenth %6u, whole fall %6u samples (%2u%% of it)\n",
               C[i].name, first[i], total[i], share[i]);
        ok(total[i] > 0 && total[i] < 44100u * 20u,
           "the release ends rather than crawling for ever",
           "a curve left the segment unable to reach its target");
    }

    ok(share[2] < share[1],
       "exponential falls its first tenth quicker than linear does",
       "the exponential end stopped bending");
    ok(share[0] > share[1],
       "logarithmic takes LONGER over its first tenth than linear",
       "the knob below centre does not bend the other way -- the whole point");
    ok(share[1] >= 5u && share[1] <= 15u,
       "linear spends about a tenth of the fall on the first tenth",
       "the centre of the knob is not a straight line");

    /* And the log segment is not secretly a much longer one. */
    ok(total[0] < total[1] * 3u,
       "a logarithmic release is the same order of length as a linear one",
       "the seed is wrong, so CURVE is retiming the envelope behind the knob");
}

/* --- the rack's LOWPASS against the voice's ------------------------------
 *
 * Three claims, all of them about what comes out rather than about what a
 * setter happens to write:
 *
 *   1 and 2. THE RACK'S 24 dB LOWPASS IS THE VOICE'S 24 dB LOWPASS. Same
 *   trapezoidal stages, same table, same CUT unit -- so at the same knobs
 *   the two must produce the same audio, and "FX LOWPASS sounds nothing
 *   like the filter on the voice" is a bug report, not taste. Two faults
 *   used to break it and each shows at a different resonance:
 *
 *     RES 0   catches a second stage that never hears the knob at all.
 *             fx_chan_set_p2_q8 tuned tpt[] and left tpt2[] frozen at
 *             whatever P2 held when the TYPE was chosen -- the default 64,
 *             Q = 1.4 -- so a filter the player had set to ZERO resonance
 *             carried a 3 dB peak it could not turn off. Measured against
 *             the voice at CUT 60: +5.85 dB at 440 Hz.
 *
 *     RES 64  catches the missing two-thirds rule. Two cascaded resonant
 *             sections multiply their peaks, so the voice filter derates
 *             its second stage to res*2/3 (fm1_filter_set_res_raw) and the
 *             rack did not. A cascade is a steeper filter, not a louder
 *             one (FILTER.md 2.4, claim Q3).
 *
 *   3. THE BUS'S HEADROOM SURVIVES THE FILTER. The FX bus carries
 *   FM1_FX_CEIL = 8.0, which is the whole reason it is int32, and
 *   fx_lphp1 used to hand every sample back through a Q15 saturator: an
 *   18 dB hard clip on a channel the panel calls LOWPASS. A wide-open
 *   lowpass at 4x full scale measured -5.35 dB with its output pinned at
 *   32768 -- a filter that gets quieter the harder it is driven.
 */
static void fx_lp_fill(int32_t *x, int n, double amp)
{
    /* Eight harmonics of 110 Hz at 1/h, the saw the host probe uses. Rich
     * enough that a difference anywhere in the band shows up in the error
     * energy below. */
    for (int i = 0; i < n; i++) {
        double s = 0.0;
        for (int h = 1; h <= 8; h++)
            s += sin(2.0 * M_PI * 110.0 * h * i / 44100.0) / h;
        x[i] = (int32_t)(amp * s);
    }
}

static void test_rack_filter(void)
{
    static fm1::fx_chan_t c;
    static int32_t src[8192];
    enum { N = 8192 };

    printf("\nFX rack LOWPASS vs the voice LOWPASS\n");

    fx_lp_fill(src, N, 9000.0);

    for (int pass = 0; pass < 2; pass++) {
        const uint8_t res = pass ? 64 : 0;
        fm1::fm1_filter_t f;
        double es = 0.0, ee = 0.0;

        fm1_filter_init(&f);
        fm1_filter_set_mode(&f, F_LP);
        fm1_filter_set_poles(&f, FP_24);
        fm1_filter_set_cut(&f, 84);
        fm1_filter_set_res(&f, res);

        fx_chan_init(&c);
        fx_chan_set_type(&c, FX_LP);
        fx_chan_set_p3(&c, 127);            /* 24 dB */
        fx_chan_set_p1(&c, 84);
        fx_chan_set_p2(&c, res);

        for (int i = 0; i < N; i++) {
            int32_t v = fm1_filter_tick(&f, (q15_t)src[i]);
            int32_t k = fx_lphp1(&c, 0, src[i], 1);
            if (i < 1024) continue;         /* let both settle */
            es += (double)v * v;
            ee += (double)(k - v) * (k - v);
        }
        {
            double db = 10.0 * log10((ee + 1e-12) / (es + 1e-12));
            char what[80];
            printf("    RES %3u: rack-vs-voice error energy %+7.1f dB\n",
                   res, db);
            snprintf(what, sizeof what,
                     "the rack's 24 dB lowpass IS the voice's, at RES %u", res);
            ok(db < -40.0, what,
               res == 0 ? "RES 0 differs: the second stage is not hearing P2"
                        : "RES 64 differs: the second stage is not derated "
                          "to two thirds the way the voice's is");
        }
    }

    /* And the headroom. Four times full scale into a wide-open 12 dB
     * lowpass: the bus carries it, so the filter must too. */
    {
        int32_t peak_in = 0, peak_out = 0;
        fx_lp_fill(src, N, 4.0 * 32767.0 / 1.2);    /* ~4x FS after the sum */
        fx_chan_init(&c);
        fx_chan_set_type(&c, FX_LP);
        fx_chan_set_p3(&c, 64);             /* 12 dB */
        fx_chan_set_p1(&c, 127);            /* wide open */
        fx_chan_set_p2(&c, 0);
        for (int i = 0; i < N; i++) {
            int32_t a = src[i] < 0 ? -src[i] : src[i];
            int32_t y = fx_lphp1(&c, 0, src[i], 1);
            int32_t b = y < 0 ? -y : y;
            if (i < 1024) continue;
            if (a > peak_in)  peak_in  = a;
            if (b > peak_out) peak_out = b;
        }
        printf("    wide open at %d in -> %d out (%.2fx)\n",
               peak_in, peak_out, (double)peak_out / (double)peak_in);
        ok(peak_out > peak_in - peak_in / 20 && peak_out < peak_in + peak_in / 20,
           "a wide-open rack lowpass passes the bus's headroom, not Q15",
           "the return path is clipping at 32767 -- an 18 dB hard clip "
           "inside a channel the panel calls LOWPASS");
    }
}

static void test_env(void)
{
    printf("\nVCA envelope\n");

    /* Walk the whole AHDSR and check each stage actually happens, in order.
     * A stage that is silently skipped is the classic envelope bug: it still
     * sounds like an envelope, just not the one on the panel. */
    {
        fm1_env_t e;
        fm1_env_init(&e);
        fm1_env_set_attack(&e, 10);
        fm1_env_set_hold(&e, 40);
        fm1_env_set_decay(&e, 20);
        fm1_env_set_sustain(&e, 64);
        fm1_env_set_release(&e, 10);

        int seen[ENV_STAGES] = { 0 };
        int32_t peak = 0;
        fm1_env_gate(&e, 1);
        for (int i = 0; i < 44100 * 4; i++) {
            seen[e.stage] = 1;
            int32_t l = fm1_env_tick(&e);
            if (l > peak) peak = l;
            if (e.stage == ENV_SUSTAIN && i > 1000) break;
        }
        printf("    stages seen: A%d H%d D%d S%d, peak %d%%\n",
               seen[ENV_ATTACK], seen[ENV_HOLD], seen[ENV_DECAY],
               e.stage == ENV_SUSTAIN, 100 * peak / FM1_ENV_ONE);

        ok(seen[ENV_ATTACK], "ATTACK runs", "the attack stage was skipped");
        ok(seen[ENV_HOLD],   "HOLD runs",   "the hold stage was skipped");
        ok(seen[ENV_DECAY],  "DECAY runs",  "the decay stage was skipped");
        ok(e.stage == ENV_SUSTAIN, "and it settles in SUSTAIN",
           "the envelope never reached sustain");
        ok(peak == FM1_ENV_ONE, "the peak reaches full scale",
           "the attack stalls short of unity");

        /* Sustain must hold at the knob, not at full. */
        int32_t want = (64 * FM1_ENV_ONE) / 127;
        int32_t got = fm1_env_tick(&e);
        ok(got == want, "SUSTAIN holds at its level, not at full",
           "the sustain level is being ignored");

        /* And release must take it to zero and then idle. */
        fm1_env_gate(&e, 0);
        for (int i = 0; i < 44100 * 4 && e.stage != ENV_IDLE; i++) fm1_env_tick(&e);
        ok(e.stage == ENV_IDLE && e.level == 0,
           "RELEASE reaches zero and the voice goes idle",
           "the envelope never fully closes");
        ok(fm1_env_idle(&e), "and reports idle so the voice can be skipped",
           "a finished voice still costs cycles");
    }

    /* HOLD must actually hold -- flat, at the top, for as long as asked.
     * Without it a slow swell has no peak, only a corner where the attack
     * and decay curves meet. */
    {
        fm1_env_t e;
        fm1_env_init(&e);
        fm1_env_set_attack(&e, 0);
        fm1_env_set_hold(&e, 60);
        fm1_env_set_decay(&e, 0);
        fm1_env_set_sustain(&e, 0);
        fm1_env_gate(&e, 1);

        int held = 0, flat = 1;
        for (int i = 0; i < 44100 * 4; i++) {
            fm1_env_tick(&e);
            if (e.stage == ENV_HOLD) {
                held++;
                if (e.level != FM1_ENV_ONE) flat = 0;
            } else if (held) break;
        }
        printf("    hold 60 held for %d samples (%.0f ms), flat %d\n",
               held, held * 1000.0 / 44100.0, flat);
        ok(held > 100, "HOLD holds for a measurable time", "hold did nothing");
        ok(flat, "and holds FLAT at full scale", "the hold stage is drifting");
    }

    /* A slow setting must actually be slower. Catches a rate table that is
     * backwards or flat -- which listening would not reveal for twenty
     * seconds, by which time you are debugging the wrong thing. */
    {
        fm1_env_t fast, slow;
        fm1_env_init(&fast); fm1_env_init(&slow);
        fm1_env_set_attack(&fast, 20);
        fm1_env_set_attack(&slow, 100);
        fm1_env_gate(&fast, 1); fm1_env_gate(&slow, 1);
        for (int i = 0; i < 44100; i++) { fm1_env_tick(&fast); fm1_env_tick(&slow); }
        printf("    after 1 s: attack 20 -> %d%%, attack 100 -> %d%%\n",
               100 * fast.level / FM1_ENV_ONE, 100 * slow.level / FM1_ENV_ONE);
        ok(fast.level > slow.level, "a higher ATTACK is a slower attack",
           "the rate table is backwards or flat");
    }

    /* The reason this block exists. Closing the gate must not produce a step
     * bigger than the waveform's own slew -- the old `if (!gate) continue`
     * cut mid-waveform, which is a click on every single mute. */
    {
        static fm1::Drone d;
        static int16_t buf[FM1_BLOCK * 2];

        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        for (uint8_t v = 1; v < FM1_VOICES; v++) d.SetGate(v, 0);
        d.SetParam(0, P_FM, 64);
        d.SetParam(0, P_MOD, 64);
        d.SetParam(0, P_LEVEL, 127);
        d.SetParam(0, P_RELEASE, 30);
        d.NoteOn(0, 45);

        int32_t natural = 0;
        /* A test rig sets a patch, it does not turn a knob: without this the
     * slewed parameters are still on their way when the render below
     * samples them, and every level- or pan-dependent assertion reads a
     * value nobody set. The firmware does the same after a patch load. */
    d.SnapParams();
        for (int b = 0; b < 12; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            if (b >= 8) {
                int32_t m = max_step(buf, FM1_BLOCK);
                if (m > natural) natural = m;
            }
        }

        d.SetGate(0, 0);
        int32_t release = 0;
        for (int b = 0; b < 8; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            int32_t m = max_step(buf, FM1_BLOCK);
            if (m > release) release = m;
        }
        printf("    largest sample step: sounding %d, releasing %d\n",
               natural, release);

        ok(release <= natural, "closing the gate adds no step of its own",
           "the release is clicking -- it is cutting, not fading");
    }
}

/* Parameter slewing.
 *
 * The assertion that matters is ARRIVAL. A one-pole written as
 * `s += (t - s) >> 3` stops moving once the gap drops below eight, so
 * without a snap the last fraction of every change never lands: the
 * instrument sits permanently a little flat, a little dark, a little quiet.
 * It is invisible from outside because GetParam returns the target, which is
 * exactly what makes it worth a test.
 *
 * This is the same trap the envelope set -- test the STEP, not the distance
 * (SIGNAL_PATH.md section 8) -- and it is why the engine snaps when the step
 * rounds to zero rather than when the gap looks small.
 */
static void test_slew(void)
{
    printf("\nparameter slew\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int blocks_to_arrive = -1;

    d.Init();
    d.SetGate(0, 1);
    d.NoteOn(0, 45);

    /* A full-scale jump on a continuous parameter: 0 -> 127. */
    d.SetParam(0, P_LEVEL, 0);
    d.SnapParams();
    d.SetParam(0, P_LEVEL, 127);

    ok(d.GetParam(0, P_LEVEL) == 127,
       "GetParam reports the target immediately", "it reported something else");

    /* The property that matters is not how long it takes but how big the
     * biggest single jump is. A zipper IS a step: smoothing works when no
     * block moves the value far enough to click, however many blocks that
     * takes. Timing is a comfort question; step size is the bug. */
    int biggest = 0, prev = d.CurrentParam(0, P_LEVEL);
    for (int b = 0; b < 400; b++) {
        int cur;
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        cur = d.CurrentParam(0, P_LEVEL);
        if (cur - prev > biggest) biggest = cur - prev;
        prev = cur;
        if (cur == 127 && blocks_to_arrive < 0) { blocks_to_arrive = b + 1; break; }
    }

    printf("    0 -> 127 arrived after %d blocks (%d ms), biggest step %d/127\n",
           blocks_to_arrive, blocks_to_arrive * 1000 * (int)FM1_BLOCK / 44100,
           biggest);

    ok(blocks_to_arrive > 0, "a slewed parameter ARRIVES at its target",
       "it stalled short -- the shift rounds to zero near the end");
    ok(biggest < 127, "and does not jump there in one block",
       "it is not being slewed at all");
    /* A full-scale jump is the worst case anyone can ask for, and 1/8 of it
     * per block is what a shift of 3 means by definition. The assertion is
     * that nothing exceeds it. */
    ok(biggest <= 16, "no block moves it more than 1/8 of full scale",
       "a step that large is still a click");
    ok(blocks_to_arrive < 60, "and it finishes inside a third of a second",
       "the tail is not being snapped");

    /* An enum must not slide: there is nothing between COMB and RESO, and a
     * filter easing through BANDPASS on the way would be audible nonsense. */
    d.SetParam(0, P_F1_TYPE, F_NOTCH);
    ok(d.CurrentParam(0, P_F1_TYPE) == F_NOTCH,
       "an enum lands immediately, without a block of lag",
       "a mode change was slewed");

    /* And a patch load lands as a unit. */
    d.SetParam(0, P_LEVEL, 10);
    d.SnapParams();
    ok(d.CurrentParam(0, P_LEVEL) == 10,
       "SnapParams lands everything at once", "a snapped value was still moving");
}

/* The LFOs.
 *
 * What is worth pinning is not the shapes -- four lines of arithmetic each --
 * but the two things that would stay invisible until a patch sounded wrong:
 *
 *   - the SLOW end has to actually move. At 0.01 Hz the per-block increment
 *     is a small integer, and a generator that rounded it to zero would give
 *     an LFO sitting perfectly still while claiming a hundred-second cycle.
 *   - the continuous shapes must not JUMP. A triangle that wraps badly is a
 *     click in everything it modulates, and at these rates you would wait a
 *     minute between occurrences while hunting it.
 */
static void test_lfo(void)
{
    printf("\nLFOs\n");

    static fm1_lfo_t l;
    int bounded = 1, i;

    /* Every mode stays inside Q15 at full amount, including the random ones
     * whose endpoints come from a 32-bit generator. */
    for (uint8_t m = 0; m < LFO_NMODES; m++) {
        fm1_lfo_init(&l, 12345u + m);
        fm1_lfo_set_mode(&l, m);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_rate(&l, 100);
        for (i = 0; i < 20000; i++) {
            int32_t v = fm1_lfo_block(&l);
            if (v > Q15_ONE || v < Q15_MIN) { bounded = 0; break; }
        }
    }
    ok(bounded, "every mode stays inside Q15 at full amount", "wrapped");

    /* Amount 0 is silence, in every mode: an LFO reaching nothing must reach
     * nothing, not almost nothing. */
    {
        int silent = 1;
        for (uint8_t m = 0; m < LFO_NMODES; m++) {
            fm1_lfo_init(&l, 999u + m);
            fm1_lfo_set_mode(&l, m);
            fm1_lfo_set_amount(&l, 0);
            fm1_lfo_set_rate(&l, 90);
            for (i = 0; i < 2000; i++)
                if (fm1_lfo_block(&l) != 0) { silent = 0; break; }
        }
        ok(silent, "amount 0 is exactly zero in every mode", "it leaked");
    }

    /* The slowest rate must still arrive. One block is 5.805 ms, so a 100 s
     * cycle is about 17,000 blocks -- run two cycles' worth and require the
     * thing to have visited both ends of its travel. */
    {
        int32_t lo = 32767, hi = -32768;
        fm1_lfo_init(&l, 7u);
        fm1_lfo_set_mode(&l, LFO_TRI);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_rate(&l, 0);
        for (i = 0; i < 40000; i++) {
            int32_t v = fm1_lfo_block(&l);
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        printf("    slowest rate over 40000 blocks (232 s): %d .. %d\n", lo, hi);
        ok(hi > 20000 && lo < -20000,
           "the slowest rate still traverses its range",
           "the increment rounded to zero: the LFO never moves");
    }

    /* The continuous shapes step smoothly: no block may move more than a
     * fraction of the range, or it is a click in whatever it reaches. */
    {
        static const uint8_t SMOOTH_MODES[] = { LFO_TRI, LFO_SMOOTH };
        int ok_all = 1;
        for (uint32_t k = 0; k < sizeof SMOOTH_MODES; k++) {
            int32_t prev;
            int jumps = 0;
            fm1_lfo_init(&l, 4242u + k);
            fm1_lfo_set_mode(&l, SMOOTH_MODES[k]);
            fm1_lfo_set_amount(&l, 127);
            fm1_lfo_set_rate(&l, 60);
            prev = fm1_lfo_block(&l);
            for (i = 0; i < 20000; i++) {
                int32_t v = fm1_lfo_block(&l);
                int32_t d = v > prev ? v - prev : prev - v;
                if (d > 4000) jumps++;
                prev = v;
            }
            if (jumps) {
                ok_all = 0;
                printf("    mode %u: %d jumps\n", SMOOTH_MODES[k], jumps);
            }
        }
        ok(ok_all, "TRI and SMOOTH never step more than 1/8 of range",
           "a discontinuity -- that is a click in everything it modulates");
    }

    /* S&H holds: within a cycle the value must not change at all. That is the
     * entire difference between it and SMOOTH. */
    {
        int32_t prev;
        int changes = 0;
        fm1_lfo_init(&l, 31337u);
        fm1_lfo_set_mode(&l, LFO_SH);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_rate(&l, 40);
        prev = fm1_lfo_block(&l);
        for (i = 0; i < 4000; i++) {
            int32_t v = fm1_lfo_block(&l);
            if (v != prev) changes++;
            prev = v;
        }
        printf("    S&H changed %d times in 4000 blocks\n", changes);
        ok(changes > 0 && changes < 400,
           "S&H holds between cycles rather than moving every block",
           "it is not holding, or it never steps at all");
    }
}

/* The RATE knob, moved while the LFO is already running.
 *
 * Reported from the bench: "if you change speeds, the lfo will finish it's
 * current cycle at the previously set speed, which means i sometimes have to
 * wait 30+s until the speed upgrades". It only happened with JITTER turned
 * up, because the setter wrote the new rate into base_inc and then refused to
 * put it into inc -- the increment the phase is actually advanced by -- until
 * the next cycle boundary re-derived it. At 0.01 Hz that boundary is up to a
 * hundred seconds away.
 *
 * The four things that have to be true at once, and the reason the obvious
 * one-line fix is not enough on its own:
 *
 *   1. the new rate is audible within a block or two,
 *   2. nothing steps at the moment of the change -- it is a phase
 *      accumulator, so changing inc may change the FREQUENCY only,
 *   3. JITTER still wanders the period afterwards, and
 *   4. the bend the current cycle was already running with is CARRIED, not
 *      flattened back to nominal.
 */
#define FM1_BLOCKS_PER_SEC 172.266

static void test_lfo_rate_change(void)
{
    printf("\nLFO rate changes mid-cycle\n");

    static fm1_lfo_t l;
    int i;

    /* 1. LATENCY. The owner's exact scenario: slowest rate, JITTER full, part
     * way into a cycle, move RATE. A RAMP's output climbs by a fixed step per
     * block, so "has the speed changed yet" is just "how big is the step" --
     * about 3 at rate 0 and about 1600 at rate 100. */
    {
        int32_t prev, v;
        int n = 0;

        fm1_lfo_init(&l, 2024u);
        fm1_lfo_set_mode(&l, LFO_RAMP);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_jitter(&l, 127);
        fm1_lfo_set_rate(&l, 0);            /* 0.01 Hz -- a 100 second cycle */

        /* One full cycle so JITTER has really rolled, then part way into the
         * next one. This is the state the knob gets moved in. */
        for (i = 0; i < 20000; i++) (void)fm1_lfo_block(&l);
        prev = fm1_lfo_block(&l);

        fm1_lfo_set_rate(&l, 100);          /* 4.2 Hz */
        for (i = 1; i <= 60000; i++) {
            v = fm1_lfo_block(&l);
            if (v - prev > 100) { n = i; break; }
            prev = v;
        }
        if (!n) n = 60001;
        printf("    rate 0 -> 100 with JITTER 127 took effect after "
               "%d blocks (%.2f s)\n", n, (double)n / FM1_BLOCKS_PER_SEC);
        ok(n <= 2, "a RATE change is audible within two blocks",
           "the new rate is parked in base_inc until the cycle ends");
    }

    /* 2. NO DISCONTINUITY. A TRIANGLE moves by the same amount every block,
     * so the step across the change can be compared directly with the steps
     * either side of it. Same run and same JITTER state on both sides, which
     * is the only way the comparison is fair. */
    {
        int32_t prev, v, d;
        int32_t before_max = 0, at_change, after_max = 0;

        fm1_lfo_init(&l, 55u);
        fm1_lfo_set_mode(&l, LFO_TRI);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_jitter(&l, 127);
        fm1_lfo_set_rate(&l, 30);

        prev = fm1_lfo_block(&l);
        for (i = 0; i < 4000; i++) {
            v = fm1_lfo_block(&l);
            d = v > prev ? v - prev : prev - v;
            if (d > before_max) before_max = d;
            prev = v;
        }

        fm1_lfo_set_rate(&l, 80);
        v = fm1_lfo_block(&l);
        at_change = v > prev ? v - prev : prev - v;
        prev = v;

        for (i = 0; i < 4000; i++) {
            v = fm1_lfo_block(&l);
            d = v > prev ? v - prev : prev - v;
            if (d > after_max) after_max = d;
            prev = v;
        }
        printf("    largest block-to-block step: %d before, %d AT the rate "
               "change, %d after\n", before_max, at_change, after_max);
        ok(at_change <= after_max,
           "the rate change itself is not a step in the output",
           "the phase jumped -- that is a click in everything it modulates");
    }

    /* 3. JITTER SURVIVES. Cycle lengths measured AFTER a rate change: the
     * fix must not have left the increment pinned to nominal. */
    {
        uint32_t prevp;
        int len[8], nlen = 0, run = 0;
        int lo = 1 << 30, hi = 0;

        fm1_lfo_init(&l, 777u);
        fm1_lfo_set_mode(&l, LFO_TRI);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_jitter(&l, 127);
        fm1_lfo_set_rate(&l, 70);
        for (i = 0; i < 2000; i++) (void)fm1_lfo_block(&l);
        fm1_lfo_set_rate(&l, 55);           /* the change under test */

        prevp = l.phase;
        for (i = 0; i < 40000 && nlen < 8; i++) {
            (void)fm1_lfo_block(&l);
            run++;
            if (l.phase < prevp) { len[nlen++] = run; run = 0; }
            prevp = l.phase;
        }
        for (i = 1; i < nlen; i++) {        /* skip [0]: a partial cycle */
            if (len[i] < lo) lo = len[i];
            if (len[i] > hi) hi = len[i];
        }
        printf("    cycle lengths after the change:");
        for (i = 1; i < nlen; i++) printf(" %d", len[i]);
        printf(" blocks (spread %d)\n", hi - lo);
        ok(nlen == 8 && hi - lo > lo / 8,
           "JITTER still wanders the period after a RATE change",
           "the rate change flattened the jitter to nominal");
    }

    /* 4. THE BEND IS CARRIED. A cycle running slow should still be running
     * slow at the new rate, not snap back to nominal half way through. inc
     * over base_inc is that deviation, and it must survive the knob. */
    {
        uint32_t ratio_before, ratio_after;
        int32_t diff;

        fm1_lfo_init(&l, 31415u);
        fm1_lfo_set_mode(&l, LFO_TRI);
        fm1_lfo_set_amount(&l, 127);
        fm1_lfo_set_jitter(&l, 127);
        fm1_lfo_set_rate(&l, 60);

        /* Run until the current cycle is bent by a clear margin, so the
         * test is not measuring a deviation that happens to be nothing. */
        for (i = 0; i < 40000; i++) {
            (void)fm1_lfo_block(&l);
            ratio_before = (uint32_t)(((uint64_t)l.inc << 15) / l.base_inc);
            diff = (int32_t)ratio_before - 32768;
            if (diff > 2000 || diff < -2000) break;
        }
        ratio_before = (uint32_t)(((uint64_t)l.inc << 15) / l.base_inc);
        fm1_lfo_set_rate(&l, 90);
        ratio_after  = (uint32_t)(((uint64_t)l.inc << 15) / l.base_inc);
        diff = (int32_t)ratio_after - (int32_t)ratio_before;
        if (diff < 0) diff = -diff;
        printf("    jitter deviation across the change: %.1f%% -> %.1f%% "
               "of nominal period\n",
               32768.0 * 100.0 / ratio_before, 32768.0 * 100.0 / ratio_after);
        ok(diff <= 64,
           "the cycle's JITTER deviation is carried across a RATE change",
           "the deviation was lost -- the cycle snapped back to nominal");
    }
}

/* The modulation matrix.
 *
 * A screen can show a cable and a moving bar without one sample changing, so
 * the assertion that matters is that modulation reaches the AUDIO. Pitch is
 * the destination to prove it on: a frequency change shows up as a change in
 * zero crossings, which needs no spectrum and no reference recording.
 */
static int count_crossings(const int16_t *buf, uint32_t frames)
{
    int n = 0;
    for (uint32_t i = 2; i < frames * 2u; i += 2)       /* left channel */
        if ((buf[i] >= 0) != (buf[i - 2] >= 0)) n++;
    return n;
}

/* Fill one matrix slot. The tests that used to write a per-voice DEPTH and
 * SOURCE pair now write a global row, which is the same routing said once
 * instead of per voice.
 *
 * `amt` is bipolar about 64 like the knob, so 127 is full positive and 64
 * is the centre detent -- unchanged from the DEPTH it replaces. */
static void mod_slot(fm1::Drone &d, int slot, int src, int tgt,
                     int crv, int amt)
{
    /* The INDEX is a fm1_gidx_t and only the VALUE is a byte. Slot 20 starts
     * at 259, so a uint8_t here would have written the effect patchbay and
     * quietly tested nothing. */
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_SRC), (uint8_t)src);
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_TGT), (uint8_t)tgt);
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_CRV), (uint8_t)crv);
    d.SetGlobal((fm1_gidx_t)G_MD(slot, G_MD_AMT), (uint8_t)amt);
}

/* The target byte for voice `v`'s destination `dest`. */
static int mt_voice(int v, int dest) { return MT_VBASE + v * MD_NDEST + dest; }

static void crossing_range(fm1::Drone &d, int blocks, int *lo, int *hi)
{
    static int16_t buf[FM1_BLOCK * 2];
    *lo = 1 << 30;
    *hi = 0;
    for (int b = 0; b < blocks; b++) {
        int c;
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        c = count_crossings(buf, FM1_BLOCK);
        if (c < *lo) *lo = c;
        if (c > *hi) *hi = c;
    }
}

static void test_mod_matrix(void)
{
    printf("\nmodulation matrix\n");

    static fm1::Drone d;
    int lo, hi, steady;

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
    d.SetParam(0, P_SHAPE, 3);              /* SINE_TRIANGLE: clean crossings */
    d.SetParam(0, P_F1_TYPE, F_OFF);
    d.SetParam(0, P_F2_TYPE, F_OFF);
    d.SetParam(0, P_FM, 64);                /* drift off: the matrix alone */
    d.SetParam(0, P_MOD, 64);
    d.SetParam(0, P_LEVEL, 127);
    d.NoteOn(0, 45);
    d.SnapParams();

    /* Unrouted first. If the pitch is not steady to begin with, nothing
     * measured afterwards can be attributed to the matrix. */
    crossing_range(d, 8, &lo, &hi);             /* settle */
    crossing_range(d, 60, &lo, &hi);
    printf("    unrouted:                  crossings %d..%d\n", lo, hi);
    steady = hi - lo;
    ok(steady <= 2, "an unrouted voice holds its pitch",
       "something else is already moving it");

    /* Route LFO1 into pitch at full depth. */
    d.SetGlobal(G_LFO(0, G_LFO_MODE), LFO_TRI);
    d.SetGlobal(G_LFO(0, G_LFO_RATE), 90);
    d.SetGlobal(G_LFO(0, G_LFO_AMT), 127);
    mod_slot(d, 0, 1, mt_voice(0, MD_PITCH), MC_LIN, 127);
    d.SnapParams();

    crossing_range(d, 200, &lo, &hi);
    printf("    LFO1 -> PITCH, full depth: crossings %d..%d\n", lo, hi);
    ok(hi - lo > steady * 4 && hi > lo * 5 / 4,
       "modulation reaches the audio",
       "the pitch never moved -- the matrix is drawn but not wired");

    /* And pulling the cable stops it, rather than leaving the voice stuck
     * wherever the LFO happened to be when the source was cleared. */
    mod_slot(d, 0, MD_SRC_NONE, mt_voice(0, MD_PITCH), MC_LIN, 127);
    d.SnapParams();
    crossing_range(d, 8, &lo, &hi);             /* settle */
    crossing_range(d, 60, &lo, &hi);
    printf("    unrouted again:            crossings %d..%d\n", lo, hi);
    ok(hi - lo <= 2, "unrouting stops it", "the modulation is stuck on");

    /* --- the filter destinations ------------------------------------------
     *
     * These take a different path from everything else: a cutoff cannot be
     * read out of a variable at render time, it has to be pushed back
     * through its setter so the coefficient is recomputed -- and in COMB
     * mode the delay tuning with it. So they are worth their own assertion
     * rather than being assumed to work because pitch does.
     *
     * This is also docs/ROADMAP.md's own done-condition for Phase 2, stated
     * as "a slow LFO into comb tune audibly evolves a drone over a minute
     * without touching anything". Measured in amplitude rather than
     * crossings: a comb sweeping its tuning moves peaks and notches across
     * the harmonics, which changes how much gets through. */
    {
        static int16_t buf[FM1_BLOCK * 2];
        int32_t plo = 1 << 30, phi = 0;
        int32_t base_lo, base_hi;

        d.SetParam(0, P_SL(0, P_SL_TYPE), SL_COMB);
        d.SetParam(0, P_SL(0, P_SL_MIX),  127);
        d.SetParam(0, P_SL(0, P_SL_P2),   100);  /* resonant enough to matter */
        d.SetParam(0, P_SL(0, P_SL_P1),   64);
        d.SnapParams();
        for (int b = 0; b < 16; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        for (int b = 0; b < 60; b++) {
            int32_t p;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            p = peak_of(buf, FM1_BLOCK);
            if (p < plo) plo = p;
            if (p > phi) phi = p;
        }
        base_lo = plo;
        base_hi = phi;
        printf("    comb, unrouted:            peak %d..%d\n", base_lo, base_hi);

        d.SetGlobal(G_LFO(1, G_LFO_MODE), LFO_TRI);
        d.SetGlobal(G_LFO(1, G_LFO_RATE), 70);
        d.SetGlobal(G_LFO(1, G_LFO_AMT), 127);
        mod_slot(d, 1, 2 /* LFO2 */, mt_voice(0, MD_SL1P1), MC_LIN, 127);
        d.SnapParams();

        plo = 1 << 30; phi = 0;
        for (int b = 0; b < 300; b++) {
            int32_t p;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            p = peak_of(buf, FM1_BLOCK);
            if (p < plo) plo = p;
            if (p > phi) phi = p;
        }
        printf("    LFO2 -> COMB TUNE:         peak %d..%d\n", plo, phi);
        ok(phi - plo > (base_hi - base_lo) * 2,
           "a modulated comb tune changes the sound",
           "the filter destinations are not wired through their setters");
    }
}

/* A VOICE MUST SOUND THE SAME WHATEVER THE OTHER VOICES ARE DOING.
 *
 * This is the invariant the second core rests on. If voice 3's output
 * depends on what voices 1 and 2 did, then it depends on the ORDER they
 * rendered in -- and the moment a split puts them on different cores that
 * order stops being fixed. The same patch would sound different with the
 * split on, intermittently, and no hash-based test could hold it to
 * anything.
 *
 * It was NOT true until now. Braids draws from stmlib::Random at a dozen
 * sites in digital_oscillator.cc, and that generator was ONE static word
 * shared by every voice: how many draws voice 1 made decided what voice 3
 * got. Each voice carries its own stream now (DroneVoice::rng, swapped in
 * around the render), and the state word itself is per-core
 * (dsp/mi/patches/0001-random-per-core.patch) so two cores cannot step it
 * at once.
 *
 * Measured on a shape that actually draws. The ANALOG oscillator never
 * does -- so TRIPLE SAW, which every cycle figure in docs/ was taken with,
 * would have passed this test before the fix and after it.
 */
static void test_voice_independence(void)
{
    printf("\na voice does not depend on the other voices\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    static int16_t alone[64][FM1_BLOCK * 2];
    const uint8_t NOISY = 41;           /* FILTERED NOISE: draws every sample */
    int blocks = 64, b, differing = 0;
    uint32_t i;

    /* Voice 3 by itself, with 1 and 2 silent. */
    auto setup = [&](int others) {
        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            d.SetParam(v, P_SHAPE, NOISY);
            d.SetParam(v, P_F1_TYPE, F_OFF);
            d.SetParam(v, P_F2_TYPE, F_OFF);
            d.SetParam(v, P_FM, 64);
            d.SetParam(v, P_MOD, 64);
            /* Only the LAST voice reaches the output either way: the others
             * are routed nowhere, so any difference in the sum is voice 3's
             * own output changing, not theirs being added. */
            d.SetParam(v, P_OUT(0, P_OUT_DEST),
                       v == FM1_VOICES - 1 ? DEST_OUT : DEST_OFF);
            {
                int on = (v == FM1_VOICES - 1) || others;
                d.SetGate(v, (uint8_t)on);
                if (on) d.NoteOn(v, (uint8_t)(45 + v * 5));
            }
        }
        d.SnapParams();
    };

    setup(0);
    for (b = 0; b < blocks; b++) {
        for (i = 0; i < FM1_BLOCK * 2u; i++) alone[b][i] = 0;
        d.Render(alone[b], FM1_BLOCK);
    }

    /* The same voice, with two more noisy voices rendering beside it and
     * drawing from the generator. Before the fix those draws moved voice
     * 3's sequence along and this came back different. */
    setup(1);
    for (b = 0; b < blocks; b++) {
        for (i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        for (i = 0; i < FM1_BLOCK * 2u; i++)
            if (buf[i] != alone[b][i]) { differing++; break; }
    }

    printf("    %d of %d blocks differ with two other noisy voices running\n",
           differing, blocks);
    ok(differing == 0,
       "a voice renders identically whatever else is sounding",
       "its noise stream is shared, so the render ORDER is audible -- "
       "which a split across two cores would make non-deterministic");
}

/* WHAT THE GLOBAL MATRIX CAN REACH THAT THE PER-VOICE ONE COULD NOT.
 *
 * Every assertion here is a routing that was unbuildable before: a master
 * level, a mix bus, every voice from one row, two rows summing into one
 * destination, and a curve that moves a source's CENTRE rather than its
 * swing. The old block had nine fixed per-voice destinations and nothing
 * else existed as far as it was concerned.
 *
 * Measured through the AUDIO, not by reading the accumulator back. An
 * accumulator that holds the right number and reaches nothing is exactly the
 * failure a matrix has -- the old one shipped with five sources that could
 * not be selected, and a test of its internals would have passed.
 */
static void test_matrix_reach(void)
{
    printf("\nwhat the global matrix reaches\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    /* A plain tone on every voice, no filters, nothing else moving: any
     * change measured below has one cause. */
    auto plain = [&](void) {
        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            d.SetParam(v, P_SHAPE, 3);
            d.SetParam(v, P_F1_TYPE, F_OFF);
            d.SetParam(v, P_F2_TYPE, F_OFF);
            d.SetParam(v, P_FM, 64);
            d.SetParam(v, P_MOD, 64);
            d.SetGate(v, v == 0);
        }
        d.NoteOn(0, 45);
        /* LFO1: a slow triangle at full amount, the source for everything
         * below. Slow enough that a 200-block run sees a whole cycle. */
        d.SetGlobal(G_LFO(0, G_LFO_MODE), LFO_TRI);
        d.SetGlobal(G_LFO(0, G_LFO_RATE), 90);
        d.SetGlobal(G_LFO(0, G_LFO_AMT), 127);
        d.SnapParams();
    };

    /* Peak-to-peak of the per-block peak, which is what an amplitude
     * modulation looks like from outside: a level that is being moved has a
     * wide spread, one that is not is flat. */
    auto peak_spread = [&](int blocks) {
        int32_t lo = 1 << 30, hi = 0;
        for (int b = 0; b < blocks; b++) {
            int32_t p;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            p = peak_of(buf, FM1_BLOCK);
            if (p < lo) lo = p;
            if (p > hi) hi = p;
        }
        return hi - lo;
    };

    /* --- MASTER, which no per-voice destination could ever be ------------ */
    {
        int32_t flat, swung;
        plain();
        flat = peak_spread(200);
        mod_slot(d, 0, MD_SRC_LFO1, MT_GBASE + MT_GLO_MASTER, MC_LIN, 127);
        d.SnapParams();
        swung = peak_spread(200);
        printf("    master:   unrouted %d, LFO1 -> MASTER %d\n", flat, swung);
        ok(swung > flat * 4 && swung > 2000,
           "the matrix reaches the master level",
           "a global target is summed but never applied");
    }

    /* --- A MIX BUS. Same shape, one level further up the signal path.
     *     The voice has to be routed INTO the bus for this to mean
     *     anything, which is itself the thing being tested: a bus nobody
     *     feeds would read as a dead modulation. */
    {
        int32_t flat, swung;
        plain();
        d.SetParam(0, P_OUT(0, P_OUT_DEST), DEST_MIX1);
        d.SetParam(0, P_OUT(0, P_OUT_GAIN), 127);
        d.SnapParams();
        flat = peak_spread(200);
        mod_slot(d, 0, MD_SRC_LFO1,
                 MT_MBASE + 0 * MT_MIX_N + MT_MIX_LVL, MC_LIN, 127);
        d.SnapParams();
        swung = peak_spread(200);
        printf("    mix bus:  unrouted %d, LFO1 -> MIX1 LVL %d\n", flat, swung);
        ok(swung > flat * 4 && swung > 2000,
           "the matrix reaches a mix bus level",
           "the bus reads g_ directly instead of through ModGlobal");
    }

    /* --- ALL VOICES from ONE row ----------------------------------------
     *
     * The gesture the slot count was chosen around. Three voices sounding,
     * one row, and every one of them has to move -- including voice 3,
     * which is the one a bug that writes only t.inst would miss. */
    {
        int lo, hi, steady, swung;

        /* VOICE 3 ALONE, both times. Comparing one voice against three
         * mixed would compare two different signals and call the difference
         * modulation -- the first version of this test did exactly that and
         * read 9 against 17 for a routing that works. */
        plain();
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, 0);
        d.SetGate(FM1_VOICES - 1, 1);
        d.NoteOn(FM1_VOICES - 1, 45);
        d.SnapParams();
        crossing_range(d, 8, &lo, &hi);
        crossing_range(d, 60, &lo, &hi);
        steady = hi - lo;

        /* The row names ALL, and only the last voice is sounding. If the
         * loop stopped at voice 1 this hears nothing at all. */
        mod_slot(d, 0, MD_SRC_LFO1, MT_ABASE + MD_PITCH, MC_LIN, 127);
        d.SnapParams();
        crossing_range(d, 8, &lo, &hi);
        crossing_range(d, 200, &lo, &hi);
        swung = hi - lo;
        printf("    all:      voice %d steady %d, via ALL %d\n",
               FM1_VOICES, steady, swung);
        ok(swung > steady * 3 && swung > 6,
           "one ALL row moves the LAST voice too",
           "the ALL loop stops at the first voice");
    }

    /* --- TWO ROWS INTO ONE DESTINATION SUM ------------------------------
     *
     * The property that makes this a matrix rather than a list of cables.
     * Two rows at opposite amounts into the same place must CANCEL -- which
     * also proves the accumulator is cleared each block rather than
     * accumulating forever. */
    {
        int lo, hi, one, both;
        plain();
        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_PITCH), MC_LIN, 127);
        d.SnapParams();
        crossing_range(d, 8, &lo, &hi);
        crossing_range(d, 200, &lo, &hi);
        one = hi - lo;

        /* 1 is as far below the centre of 64 as 127 is above it. */
        mod_slot(d, 1, MD_SRC_LFO1, mt_voice(0, MD_PITCH), MC_LIN, 1);
        d.SnapParams();
        crossing_range(d, 8, &lo, &hi);
        crossing_range(d, 200, &lo, &hi);
        both = hi - lo;
        printf("    sum:      one row %d, plus its inverse %d\n", one, both);
        ok(both < one / 2,
           "two rows into one destination sum, and opposites cancel",
           "rows overwrite instead of adding, or the accumulator never clears");
    }

    /* --- UNI, the curve that moves a source's CENTRE ---------------------
     *
     * An amount knob scales a swing; it cannot shift one. So a bipolar LFO
     * always closes a filter as far as it opens it, and "an LFO that only
     * ever opens this" was unbuildable. UNI is that, and the test is that
     * the AVERAGE moves while LIN's does not. */
    {
        int32_t lin = 0, uni = 0;
        auto mean_peak = [&](int blocks) {
            int64_t s = 0;
            for (int b = 0; b < blocks; b++) {
                for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
                d.Render(buf, FM1_BLOCK);
                s += peak_of(buf, FM1_BLOCK);
            }
            return (int32_t)(s / blocks);
        };

        plain();
        d.SetParam(0, P_LEVEL, 64);        /* room to move both ways */
        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_LEVEL), MC_LIN, 127);
        d.SnapParams();
        (void)mean_peak(8);
        lin = mean_peak(200);

        d.SetGlobal((fm1_gidx_t)G_MD(0, G_MD_CRV), MC_UNI);
        d.SnapParams();
        (void)mean_peak(8);
        uni = mean_peak(200);
        printf("    curve:    LIN mean %d, UNI mean %d\n", lin, uni);
        ok(uni > lin + lin / 8,
           "UNI lifts a bipolar source so it only ever opens",
           "the curve is applied after the amount, or not at all");
    }
}

/* --- WHICH VOICE PARAMETER A MATRIX ROW ACTUALLY MOVES --------------------
 *
 * The voice-side twin of test_fx_target_slots below, and it exists for the
 * same reason: every other matrix test asks "did something move", and
 * something moving is what an off-by-one looks like from outside. A voice has
 * sixteen destinations now where it had nine, and seven of them were written
 * in one go -- which is exactly the shape of change that lands a setter on
 * the neighbouring parameter and still sounds plausible.
 *
 * EIGHT OBSERVABLES, one per destination that reaches a setter, each in its
 * own field of the voice (Drone::VoiceState). Distinct bases, so "which one
 * moved" is read rather than inferred, and a row is required to move its own
 * and NO other. The two cutoffs are in the list although they are not new:
 * they are the nearest neighbours of the two resonances, and "F1RES moved the
 * cutoff" is the single most likely way to get this wrong. */
#define VOBS_N 8
static const char *const VOBS_NAME[VOBS_N] = {
    "F1RES", "F2RES", "F1CUT", "F2CUT", "S1P1", "S1P2", "S2P1", "S2P2"
};
static const uint8_t VOBS_DEST[VOBS_N] = {
    MD_F1RES, MD_F2RES, MD_F1CUT, MD_F2CUT,
    MD_SL1P1, MD_SL1P2, MD_SL2P1, MD_SL2P2
};

static void voice_obs(const fm1::DroneVoice &v, int32_t *o)
{
    o[0] = v.f[0].res;      o[1] = v.f[1].res;
    o[2] = v.f[0].cut_p;    o[3] = v.f[1].cut_p;
    o[4] = v.sl[0].p1_q8;   o[5] = v.sl[0].p2;
    o[6] = v.sl[1].p1_q8;   o[7] = v.sl[1].p2;
}

/* Voice 0 with everything the eight observables live in switched on, every
 * one of them parked mid-range so modulation has room to move either way.
 * COMB and RESO specifically: their P2 setters are the ones that do work
 * (a divide into fm1_comb_set_feedback, the SVF's damping), so a row that
 * reaches P2 but drops it on the floor would still show here. */
static void voice_dest_scene(fm1::Drone &d)
{
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
    d.SetParam(0, P_SHAPE, 3);
    d.SetParam(0, P_F1_TYPE, F_LP);
    d.SetParam(0, P_F1_CUT, 64);
    d.SetParam(0, P_F1_RES, 64);
    d.SetParam(0, P_F2_TYPE, F_LP);
    d.SetParam(0, P_F2_CUT, 64);
    d.SetParam(0, P_F2_RES, 64);
    d.SetParam(0, P_SL(0, P_SL_TYPE), SL_COMB);
    d.SetParam(0, P_SL(0, P_SL_P1), 64);
    d.SetParam(0, P_SL(0, P_SL_P2), 64);
    d.SetParam(0, P_SL(0, P_SL_MIX), 127);
    d.SetParam(0, P_SL(1, P_SL_TYPE), SL_RESO);
    d.SetParam(0, P_SL(1, P_SL_P1), 64);
    d.SetParam(0, P_SL(1, P_SL_P2), 64);
    d.SetParam(0, P_SL(1, P_SL_MIX), 127);
    d.NoteOn(0, 45);
    d.SetGlobal(G_LFO(0, G_LFO_MODE), LFO_TRI);
    d.SetGlobal(G_LFO(0, G_LFO_RATE), 90);
    d.SetGlobal(G_LFO(0, G_LFO_AMT), 127);
    d.SnapParams();
}

/* Render `blocks` blocks and return the mean of the per-block peak. The
 * destinations without a state field of their own -- FM, MOD, DRIVE -- are
 * judged on this. */
static int32_t mean_peak_of(fm1::Drone &d, int16_t *buf, int blocks)
{
    int64_t s = 0;
    for (int b = 0; b < blocks; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        s += peak_of(buf, FM1_BLOCK);
    }
    return (int32_t)(s / blocks);
}

/* Render `blocks` blocks into a rolling checksum. Two scenes that differ only
 * in one matrix row must produce different audio, and a row at the CENTRE
 * DETENT must produce identical audio -- the second half is what stops this
 * passing on a row that happens to disturb the voice by existing. */
static uint32_t audio_sum(fm1::Drone &d, int16_t *buf, int blocks)
{
    uint32_t h = 2166136261u;
    for (int b = 0; b < blocks; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            h = (h ^ (uint32_t)(uint16_t)buf[i]) * 16777619u;
    }
    return h;
}

static void test_voice_dest_reach(void)
{
    printf("\nwhich voice parameter a matrix target moves\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int j, k, b;

    for (j = 0; j < VOBS_N; j++) {
        int32_t base[VOBS_N], now[VOBS_N];
        int mask = 0;

        voice_dest_scene(d);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        voice_obs(d.VoiceState(0), base);

        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, VOBS_DEST[j]), MC_LIN, 127);
        d.SnapParams();
        for (b = 0; b < 240; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            voice_obs(d.VoiceState(0), now);
            for (k = 0; k < VOBS_N; k++) if (now[k] != base[k]) mask |= 1 << k;
        }
        printf("    V1 %-5s moved:", VOBS_NAME[j]);
        for (k = 0; k < VOBS_N; k++)
            if (mask & (1 << k)) printf(" %s", VOBS_NAME[k]);
        if (!mask) printf(" nothing");
        printf("\n");
        ok(mask == (1 << j),
           "the row moves its own parameter and only that one",
           "a voice destination lands on the wrong setter, or on none");
    }

    /* --- UNROUTING PUTS THE BASE BACK -----------------------------------
     *
     * Every gate in the render block LATCHES: the setter runs while the row
     * is live and never again once it goes quiet. For a RESONANCE or a slot
     * P2 that would be unrecoverable -- neither carries a fine fraction, so
     * ApplyParam short-circuits on an unchanged byte and putting the knob
     * back where it already reads would do nothing. The player would be left
     * with a comb stuck on whatever feedback the LFO happened to stop at and
     * no way to fix it except to move the knob away and back. */
    {
        int32_t base[VOBS_N], now[VOBS_N];
        int stuck = 0;

        voice_dest_scene(d);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        voice_obs(d.VoiceState(0), base);

        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_F1RES), MC_LIN, 127);
        mod_slot(d, 1, MD_SRC_LFO1, mt_voice(0, MD_SL1P2), MC_LIN, 127);
        d.SnapParams();
        for (b = 0; b < 60; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        mod_slot(d, 0, MD_SRC_NONE, mt_voice(0, MD_F1RES), MC_LIN, 127);
        mod_slot(d, 1, MD_SRC_NONE, mt_voice(0, MD_SL1P2), MC_LIN, 127);
        d.SnapParams();
        for (b = 0; b < 4; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        voice_obs(d.VoiceState(0), now);
        for (k = 0; k < VOBS_N; k++) if (now[k] != base[k]) stuck++;
        printf("    after unrouting F1RES and S1P2: %d of %d observables "
               "still off their base\n", stuck, VOBS_N);
        ok(stuck == 0, "unrouting restores the knob's own value",
           "a latched setter leaves the parameter where the LFO stopped");
    }

    /* --- FM: the drift's reach into PITCH --------------------------------
     *
     * An attenuverter, so what it modulates is a DEPTH. With the knob at its
     * centre detent the drift reaches pitch not at all and the voice holds
     * its tuning; a row into FM opens that path and the pitch starts to
     * wander.
     *
     * MEASURED OVER A WINDOW OF BLOCKS AND HIGH UP THE KEYBOARD, neither of
     * which is arbitrary. The drift's whole reach is +-50 cents by design
     * (see the render) -- 2.9 % of the frequency -- and count_crossings has a
     * granularity of one crossing per block whatever the note is. At note 45
     * a block holds about 0.64 crossings, so the signal is 0.02 per block and
     * invisible: measured, the detent and the routed row both read a spread
     * of 5 to 7 and the test proved nothing either way.
     *
     * Both halves of the fix pull in the same direction. Summing a window of
     * 64 blocks grows the SIGNAL by 64 and the counting jitter only by 8,
     * because jitter is a random walk and the pitch deviation is not. Note
     * 100 is 2.6 kHz, which puts about 31 crossings in a block and 1960 in a
     * window, so +-2.9 % is +-57 against a jitter of about 8. */
    {
        int steady, swung, w;
        auto window_spread = [&](int windows) {
            int lo = 1 << 30, hi = 0;
            for (w = 0; w < windows; w++) {
                int c = 0, b2;
                for (b2 = 0; b2 < 64; b2++) {
                    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
                    d.Render(buf, FM1_BLOCK);
                    c += count_crossings(buf, FM1_BLOCK);
                }
                if (c < lo) lo = c;
                if (c > hi) hi = c;
            }
            return hi - lo;
        };

        voice_dest_scene(d);
        d.SetParam(0, P_F1_TYPE, F_OFF);     /* a clean waveform to count */
        d.SetParam(0, P_F2_TYPE, F_OFF);
        d.SetParam(0, P_SL(0, P_SL_MIX), 0);
        d.SetParam(0, P_SL(1, P_SL_MIX), 0);
        d.SetParam(0, P_FM, 64);             /* the detent: drift reaches 0 */
        d.SetParam(0, P_DRIFT_RATE, 127);
        d.NoteOn(0, 100);                    /* 2.6 kHz: see above */
        d.SnapParams();
        (void)window_spread(2);
        steady = window_spread(20);

        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_FM), MC_LIN, 127);
        d.SnapParams();
        (void)window_spread(2);
        swung = window_spread(20);
        printf("    FM:    detent spread %d crossings/window, "
               "LFO1 -> FM %d\n", steady, swung);
        ok(swung > steady * 2 && swung >= 4,
           "a row into FM opens the drift's path to pitch",
           "FM is read from the byte, so the attenuverter cannot be moved");
    }

    /* --- MOD: the same knob into TIMBRE ----------------------------------
     *
     * Timbre has no field to read -- it is pushed into the oscillator -- so
     * this is judged on the audio, two-sidedly: a row at full depth must
     * CHANGE the rendered samples, and the same row at the centre detent must
     * leave them bit-identical. Either half alone proves nothing. The first
     * passes for a row that merely disturbs the voice by existing; the second
     * passes for a destination that is not wired at all. */
    {
        uint32_t off, centre, deep;

        /* ONE SCENE BURNED FIRST, and it is not superstition: Drone::Init
         * does not reset DroneVoice::pitch_now, so the first scene an engine
         * renders after construction is not bit-identical to the next one
         * built the same way. Everything from the second on is stable. A
         * checksum comparison is the one kind of test that can see that, so
         * it is the one that has to step around it. */
        voice_dest_scene(d);
        d.SetParam(0, P_MOD, 64);
        d.SetParam(0, P_DRIFT_RATE, 127);
        d.SnapParams();
        (void)audio_sum(d, buf, 4);

        voice_dest_scene(d);
        d.SetParam(0, P_MOD, 64);
        d.SetParam(0, P_DRIFT_RATE, 127);
        d.SnapParams();
        off = audio_sum(d, buf, 60);

        voice_dest_scene(d);
        d.SetParam(0, P_MOD, 64);
        d.SetParam(0, P_DRIFT_RATE, 127);
        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_MOD), MC_LIN, 64);
        d.SnapParams();
        centre = audio_sum(d, buf, 60);

        voice_dest_scene(d);
        d.SetParam(0, P_MOD, 64);
        d.SetParam(0, P_DRIFT_RATE, 127);
        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_MOD), MC_LIN, 127);
        d.SnapParams();
        deep = audio_sum(d, buf, 60);

        printf("    MOD:   unrouted %08x, at detent %08x, full %08x\n",
               off, centre, deep);
        ok(centre == off, "a row at the centre detent changes nothing",
           "an unrouted destination is not silent");
        ok(deep != off, "a row into MOD reaches the audio",
           "MOD is read from the byte, so the attenuverter cannot be moved");
    }

    /* --- DRIVE: derived, so the one with no stored value to push ---------
     *
     * drive_q12 is computed from the knob rather than held, which is why the
     * render recomputes it per block instead of writing it back. With the
     * knob at 0 the saturator is BYPASSED, so a UNI row -- which only ever
     * adds -- must make the voice measurably louder and dirtier. LIN would
     * spend half its swing below zero where there is nothing to reach. */
    {
        int32_t clean, driven;

        voice_dest_scene(d);
        d.SetParam(0, P_F1_TYPE, F_OFF);
        d.SetParam(0, P_F2_TYPE, F_OFF);
        d.SetParam(0, P_SL(0, P_SL_MIX), 0);
        d.SetParam(0, P_SL(1, P_SL_MIX), 0);
        d.SetParam(0, P_DRIVE, 0);
        d.SetParam(0, P_LEVEL, 64);
        d.SnapParams();
        (void)mean_peak_of(d, buf, 8);
        clean = mean_peak_of(d, buf, 200);

        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_DRIVE), MC_UNI, 127);
        d.SnapParams();
        (void)mean_peak_of(d, buf, 8);
        driven = mean_peak_of(d, buf, 200);
        printf("    DRIVE: clean mean peak %d, LFO1 -> DRIVE %d\n",
               clean, driven);
        ok(driven > clean + clean / 8,
           "a row into DRIVE drives the voice",
           "drive_q12 is read from the base, so the matrix cannot reach it");
    }
}

/* --- UNPLUGGING A ROW MUST PUT THE KNOB BACK, FOR EVERY DESTINATION -------
 *
 * The gates in the render block all have the same shape -- run the setter
 * while the row is live -- and the ones WITHOUT an `else` latch: the setter
 * is called for the last time on the last block the row was routed, and the
 * parameter stays wherever the modulation left it for ever after. F1RES and
 * the two slot P2s had their `else` and the four others did not, so pulling
 * an LFO off a cutoff mid-sweep left the filter detuned by however much the
 * LFO happened to be deflected at that instant.
 *
 * NO SnapParams AFTER CLEARING, and that is the whole reason the fault
 * survived a test that looked like this one. SnapParams walks every
 * parameter and re-applies it through ApplyParam, which pushes the base
 * through the setter -- so it repairs the latch and the measurement reads
 * zero whether the gate restores or not. The player does not call
 * SnapParams; they clear a SOURCE and keep playing. So does this.
 *
 * Only the SOURCE is cleared, for the same reason: that is the one byte the
 * gesture touches. Rewriting the TARGET as well would route the row at a
 * different destination for a block, and rewriting the AMOUNT would take
 * the depth to zero, which is a different test. */
static void test_mod_unroute_restores(void)
{
    printf("\nunplugging a matrix row restores the voice parameter\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int j, b;
    int latched = 0;

    for (j = 0; j < VOBS_N; j++) {
        int32_t base[VOBS_N], now[VOBS_N];

        voice_dest_scene(d);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        voice_obs(d.VoiceState(0), base);

        mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, VOBS_DEST[j]), MC_LIN, 127);
        d.SnapParams();
        for (b = 0; b < 37; b++) {      /* an odd count, so the LFO stops
                                         * somewhere other than its centre */
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }

        /* THE GESTURE: the SOURCE goes to NONE and nothing else happens. */
        d.SetGlobal((fm1_gidx_t)G_MD(0, G_MD_SRC), (uint8_t)MD_SRC_NONE);

        for (b = 0; b < 4; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        voice_obs(d.VoiceState(0), now);

        printf("    %-5s base %6ld  after unrouting %6ld%s\n",
               VOBS_NAME[j], (long)base[j], (long)now[j],
               now[j] == base[j] ? "" : "   LATCHED");
        if (now[j] != base[j]) latched++;
        ok(now[j] == base[j],
           "clearing the SOURCE leaves the parameter on its own value",
           "the gate has no else branch, so the setter latched");
    }

    printf("    %d of %d destinations latched\n", latched, VOBS_N);
}

/* --- THE TARGET BYTE WRAPS NEGATIVE IN THE Q8 STORE ----------------------
 *
 * SetGlobal keeps every global as Q8 in an int16_t, so any TARGET of 128 or
 * more is `value << 8` past 32767 and lands negative -- 139, the largest
 * target that exists, is stored as -29952. It survives on two independent
 * facts: an arithmetic `>> 8` takes -29952 back to -117 whose low byte is
 * 139, and K_MODTGT is UNSMOOTHED so the accumulator is assigned the wrapped
 * value rather than slewed towards it.
 *
 * fm1_drone.cc static_asserts the first. The second has no compile-time
 * handle -- fm1_gparam_is_smoothed is a plain inline shared with C -- so it
 * is measured here instead: the whole target range is written and read back,
 * and a row is pointed at the LAST target and required to still reach the
 * thing it names. A slewed TARGET would fail the second half even though
 * every byte round-tripped. */
static void test_mod_target_wrap(void)
{
    printf("\nthe matrix TARGET byte survives the Q8 int16_t global store\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int t, bad = 0, wrapped = 0;

    d.Init();
    for (t = 0; t < MT_NTARGET; t++) {
        d.SetGlobal((fm1_gidx_t)G_MD(0, G_MD_TGT), (uint8_t)t);
        if (d.GetGlobal((fm1_gidx_t)G_MD(0, G_MD_TGT)) != (uint8_t)t) bad++;
        if ((t << 8) > 32767) wrapped++;
    }
    printf("    %d targets, %d of them stored negative, %d read back wrong\n",
           MT_NTARGET, wrapped, bad);
    ok(bad == 0, "every target byte round-trips through the Q8 store",
       "the int16_t wrap no longer reverses -- widen gtgt_/gacc_");

    /* AND THE LAST ONE STILL ROUTES. MT_NTARGET - 1 is the global GAIN, the
     * single target furthest past the wrap. */
    {
        int32_t quiet, loud;

        voice_dest_scene(d);
        d.SetGlobal(G_GAIN, 0);
        d.SnapParams();
        quiet = mean_peak_of(d, buf, 30);

        voice_dest_scene(d);
        d.SetGlobal(G_GAIN, 0);
        mod_slot(d, 0, MD_SRC_LFO1, MT_NTARGET - 1, MC_LIN, 127);
        d.SnapParams();
        loud = mean_peak_of(d, buf, 30);

        printf("    target %d (the last one) at GAIN 0: unrouted peak %ld, "
               "LFO1 -> it %ld\n", MT_NTARGET - 1, (long)quiet, (long)loud);
        ok(loud > quiet,
           "the highest target still reaches what it names",
           "the wrapped target byte does not arrive at the engine");
    }
}

/* --- A KNOB THAT CANNOT CHANGE THE SOUND MUST NOT LOOK LIKE ONE THAT CAN --
 *
 * On a reverb, two of the sixteen slots are live only in SOME rooms.
 * fx_chan_set_slot_q8 case 3 refuses to touch rv_klp when the room is
 * SHIMMER (its damping is pinned to FM1_RV_KLPS), and case 5 refuses to
 * touch rv_shim when the room is anything else (there is no shifter). Both
 * still store c->p[k], and FM1_FX_PN labels both for every room -- so in
 * SHIMMER the DAMP knob printed a percentage and did nothing, and in
 * ROOM/PLATE/HALL the SHIMMR knob did the same.
 *
 * That is the DELAY'S DEAD DAMP KNOB a second time, which this project has
 * already shipped once. fm1_fx_pname is the fix: the label now depends on
 * the ROOM the way FM1_FX_PN already depends on the TYPE, and the dead one
 * reads "----" -- the same four characters, the same greying, that every
 * slot a type does not use has always used.
 *
 * THE TEST IS THE EQUIVALENCE, not the label. For every room it MOVES the
 * knob and watches the coefficient it is supposed to steer, then requires
 * the label to be dashed exactly when the coefficient did not move. Pinning
 * a third slot, or unpinning one of these, fails this without anyone having
 * to remember to update a table. */
static void test_fx_label_matches_behaviour(void)
{
    printf("\na reverb slot is labelled only where it does something\n");

    static fm1::fx_chan_t c;
    uint8_t room;

    for (room = 0; room < RV_NROOM; room++) {
        static const uint8_t SLOT[2] = { 3, 5 };
        int i;

        for (i = 0; i < 2; i++) {
            uint8_t k = SLOT[i];
            int32_t a, b;
            int live, dashed;
            const char *nm;

            fm1::fx_chan_init(&c);
            fm1::fx_chan_set_type(&c, FX_VERB);
            fm1::fx_chan_set_slot_q8(&c, 1, (int32_t)(room * 32) << 8);

            fm1::fx_chan_set_slot_q8(&c, k, 10 << 8);
            a = (k == 3) ? c.rv_klp : c.rv_shim;
            fm1::fx_chan_set_slot_q8(&c, k, 120 << 8);
            b = (k == 3) ? c.rv_klp : c.rv_shim;

            live   = (a != b);
            nm     = fm1_fx_pname(FX_VERB, k, (uint8_t)(room * 32));
            dashed = (nm[0] == '-');

            printf("    %-7s slot %u  %-6s  coefficient %s\n",
                   FM1_RVROOM_NAME[room], (unsigned)k, nm,
                   live ? "moves" : "pinned");

            ok(live != dashed,
               "the label is dashed exactly when the knob is inert",
               "a reverb knob is drawn live in a room where it does nothing");

            /* THE STORED BYTE SURVIVES THE DASH. A dashed knob is one that
             * is not connected in this room, not one whose setting has been
             * discarded -- case 1 re-applies both from c->p the moment the
             * room moves. A dash that lost the value would be a worse lie
             * than the one being fixed. */
            ok(c.p[k] == 120,
               "a dashed slot still remembers what it was set to",
               "changing room would come back to the wrong value");
        }
    }
}

/* --- WHICH EFFECT SLOT A MATRIX ROW ACTUALLY MOVES ------------------------
 *
 * Every other global-matrix test asks "did something move", and something
 * moving is exactly what an off-by-one looks like from the outside. This one
 * asks WHICH.
 *
 * It is written against the NAMES, not against the slot numbers: a row
 * pointed at the target the screen calls FX1 CUTOFF must move the cutoff and
 * nothing else. The engine resolves an FX target as
 *
 *     p = G_FX(d.inst, G_FX_P1 + d.sub)
 *
 * so d.sub IS the slot index, and slot 0 is MIX for every type (FM1_FX_PN).
 * Before this was fixed the read used d.sub and the WRITE used a three-case
 * switch one place along it -- sub 0 read MIX's knob and pushed it into the
 * cutoff -- which no audio-level assertion could have told apart from a
 * working routing.
 *
 * The three observables below are where a LOWPASS keeps its first three
 * slots: fx_chan_set_slot_q8 puts slot 0 in `mix`, slot 1 through
 * fx_chan_set_p1_q8 into `p1`, slot 2 through fx_chan_set_p2_q8 into `p2`.
 * Distinct bases, so "which one moved" is readable rather than inferred. */
static const char *const FXSLOT_WHERE[3] = { "mix", "p1", "p2" };

static void fx_slot_state(const fm1::fx_chan_t &c, int32_t *o)
{
    o[0] = c.mix; o[1] = c.p1; o[2] = c.p2;
}

/* Route slot 0 at LFO1, full amount, to FX channel 0 slot `sub`; run long
 * enough for the LFO to be somewhere other than its start; return a bitmask
 * of which of the three observables left the base it was set to. */
static int fx_target_moves(fm1::Drone &d, int16_t *buf, int type, int sub,
                           const uint8_t *base)
{
    int32_t was[3], now[3];
    int mask = 0, k, b;

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
    d.SetParam(0, P_SHAPE, 3);
    d.NoteOn(0, 45);
    d.SetGlobal(G_FX(0, G_FX_TYPE), (uint8_t)type);
    for (k = 0; k < 3; k++)
        d.SetGlobal(G_FX(0, G_FX_P1 + k), base[k]);
    d.SetGlobal(G_LFO(0, G_LFO_MODE), LFO_TRI);
    d.SetGlobal(G_LFO(0, G_LFO_RATE), 90);
    d.SetGlobal(G_LFO(0, G_LFO_AMT), 127);
    d.SnapParams();

    /* One block with the row unplugged: the base the engine settled on,
     * which is what a moved parameter has to differ from. */
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
    d.Render(buf, FM1_BLOCK);
    fx_slot_state(d.FxChan(0), was);

    mod_slot(d, 0, MD_SRC_LFO1, MT_FBASE + 0 * MT_FX_N + sub, MC_LIN, 127);
    d.SnapParams();
    for (b = 0; b < 240; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        fx_slot_state(d.FxChan(0), now);
        for (k = 0; k < 3; k++) if (now[k] != was[k]) mask |= 1 << k;
    }
    return mask;
}

static void test_fx_target_slots(void)
{
    printf("\nwhich effect slot a matrix target moves\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    /* Three distinct bases away from the rails, so a push that lands on the
     * wrong slot cannot coincidentally equal what was already there. */
    static const uint8_t BASE[3] = { 30, 70, 100 };
    int sub, wrong = 0;

    for (sub = 0; sub < 3; sub++) {
        int mask = fx_target_moves(d, buf, FX_LP, sub, BASE);
        int k, listed = 0;
        printf("    target FX1 %-7s moved:", FM1_FX_PN[FX_LP][sub]);
        for (k = 0; k < 3; k++)
            if (mask & (1 << k)) { printf(" %s", FXSLOT_WHERE[k]); listed++; }
        if (!listed) printf(" nothing");
        printf("   (wanted %s)\n", FXSLOT_WHERE[sub]);
        if (mask != (1 << sub)) wrong++;
    }
    ok(!wrong, "an FX target moves the slot it is named after, and only it",
       "ModPushGlobals reads one slot and writes another: every FX "
       "modulation in every patch is on the wrong parameter");

    /* THE SLOTS THAT WERE OUT OF REACH ENTIRELY. A reverb keeps DECAY in
     * slot 2 and nothing but fx_chan_set_slot_q8 can set it, so with three
     * FX targets and a switch that ended at `c->mix` the matrix could not
     * touch a reverb's tail at all. rv_krt is the coefficient the tail
     * actually runs on -- the proof the push reached the DSP and not just
     * the patch table. */
    {
        static const uint8_t RB[3] = { 64, 64, 40 };
        int32_t was, lo = 1 << 30, hi = -(1 << 30);
        int b;

        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
        d.SetParam(0, P_SHAPE, 3);
        d.NoteOn(0, 45);
        d.SetGlobal(G_FX(0, G_FX_TYPE), FX_VERB);
        for (int k = 0; k < 3; k++) d.SetGlobal(G_FX(0, G_FX_P1 + k), RB[k]);
        d.SetGlobal(G_LFO(0, G_LFO_MODE), LFO_TRI);
        d.SetGlobal(G_LFO(0, G_LFO_RATE), 90);
        d.SetGlobal(G_LFO(0, G_LFO_AMT), 127);
        d.SnapParams();
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        was = d.FxChan(0).rv_krt;

        mod_slot(d, 0, MD_SRC_LFO1, MT_FBASE + 0 * MT_FX_N + 2, MC_LIN, 127);
        d.SnapParams();
        for (b = 0; b < 240; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            if (d.FxChan(0).rv_krt < lo) lo = d.FxChan(0).rv_krt;
            if (d.FxChan(0).rv_krt > hi) hi = d.FxChan(0).rv_krt;
        }
        printf("    reverb DECAY: base krt %d, under LFO %d..%d\n",
               (int)was, (int)lo, (int)hi);
        ok(hi > lo && lo <= was && hi >= was,
           "the matrix reaches a reverb's DECAY coefficient",
           "the reverb's tail is unreachable from the matrix");
    }

    /* EVERY SLOT, not three. The sixteenth slot is unused by every type
     * today and that is the point: the target has to EXIST so a type that
     * grows into it is reachable without another target-map migration. */
    {
        int reach = 0, sub2;
        for (sub2 = 0; sub2 < MT_FX_N; sub2++) {
            fm1_modtgt_t t = fm1_modtgt_decode(
                (uint8_t)(MT_FBASE + (FM1_FX_CHANS - 1) * MT_FX_N + sub2));
            if (t.cat == MTC_FX && t.inst == FM1_FX_CHANS - 1 &&
                t.sub == (uint8_t)sub2) reach++;
        }
        printf("    %d of %d slots of the last FX channel are addressable\n",
               reach, FM1_FX_NPARM);
        ok(reach == FM1_FX_NPARM,
           "every one of the sixteen effect slots is a matrix target",
           "the FX run is shorter than the slot block it addresses");
    }
}

/* GLIDE, HAAS and drift-as-a-source.
 *
 * These three exist because four parameters were found sitting on pages,
 * addressable over MIDI and saved into patches, wired to nothing at all.
 * The reachability test proves a parameter can be FOUND; only this kind
 * proves turning it does something. Written first for that reason.
 */
static void test_late_additions(void)
{
    printf("\nglide, haas, drift routing\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    /* --- GLIDE ---------------------------------------------------------- */
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
    d.SetParam(0, P_SHAPE, 3);
    d.SetParam(0, P_F1_TYPE, F_OFF);
    d.SetParam(0, P_F2_TYPE, F_OFF);
    d.SetParam(0, P_FM, 64);
    d.SetParam(0, P_MOD, 64);
    d.SetParam(0, P_GLIDE, 0);
    d.NoteOn(0, 45);
    d.SnapParams();

    {
        int lo, hi, settled, moved = 0;
        crossing_range(d, 8, &lo, &hi);
        crossing_range(d, 20, &lo, &hi);
        settled = hi;

        /* Glide off: an octave jump must land inside one block. */
        d.NoteOn(0, 57);
        crossing_range(d, 2, &lo, &hi);
        printf("    glide 0,   after a +12 jump: crossings %d (was %d)\n",
               hi, settled);
        ok(hi > settled * 3 / 2, "GLIDE 0 arrives immediately",
           "the pitch did not move -- or it is gliding when it should not");

        /* Glide on: the same jump must take time. */
        d.SetParam(0, P_GLIDE, 100);
        d.SnapParams();
        d.NoteOn(0, 45);
        crossing_range(d, 40, &lo, &hi);        /* let it arrive */
        crossing_range(d, 20, &lo, &hi);
        settled = hi;
        d.NoteOn(0, 57);
        crossing_range(d, 2, &lo, &hi);
        printf("    glide 100, after a +12 jump: crossings %d (was %d)\n",
               hi, settled);
        if (hi < settled * 3 / 2) moved = 1;
        ok(moved, "GLIDE delays the arrival",
           "the pitch jumped anyway -- glide is not applied");
    }

    /* --- HAAS ------------------------------------------------------------
     * A delay on one channel decorrelates it from the other. Comparing the
     * two channels sample by sample is enough: identical before, different
     * after, and nothing about the LEVEL changed. */
    {
        int32_t diff_off = 0, diff_on = 0, energy = 0;
        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
        d.SetParam(0, P_PAN, 64);               /* centre: L and R identical */
        d.SetParam(0, P_FM, 64);
        d.SetParam(0, P_MOD, 64);
        d.NoteOn(0, 45);
        d.SnapParams();

        for (int b = 0; b < 12; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i += 2) {
            int32_t x = buf[i] - buf[i + 1];
            diff_off += x < 0 ? -x : x;
            energy += buf[i] < 0 ? -buf[i] : buf[i];
        }

        d.SetGlobal(G_HAAS, 120);               /* well right of centre */
        d.SnapParams();
        for (int b = 0; b < 12; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i += 2) {
            int32_t x = buf[i] - buf[i + 1];
            diff_on += x < 0 ? -x : x;
        }

        printf("    L-R difference: haas off %d, haas on %d (energy %d)\n",
               diff_off, diff_on, energy);
        /* NOT zero, and deliberately so: centre is 64/127 left against
         * 63/127 right, one LSB of asymmetry that keeps the two gains
         * summing to what a panned voice has. That is 1/127 of the signal,
         * so the bound is a fraction of the energy rather than a constant --
         * which is also what makes it survive a change of test note. */
        ok(diff_off < energy / 50,
           "a centred voice is the same in both channels but for one LSB",
           "something is already decorrelating them");
        ok(diff_on > diff_off * 10, "HAAS decorrelates the channels",
           "the delay is not reaching the output");

        /* Both sides, and the centre. A one-directional widener always
         * pushes the image the same way, so two voices using it stack in
         * the same place instead of opening apart -- the bipolar range is
         * the feature, not a convenience. */
        {
            int32_t diff_left = 0, lead_r = 0, lead_l = 0;

            d.SetGlobal(G_HAAS, 8);             /* well LEFT of centre */
            d.SnapParams();
            for (int b = 0; b < 12; b++) {
                for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
                d.Render(buf, FM1_BLOCK);
            }
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i += 2) {
                int32_t x = buf[i] - buf[i + 1];
                diff_left += x < 0 ? -x : x;
            }
            printf("    L-R difference: haas left %d\n", diff_left);
            ok(diff_left > diff_off * 10, "HAAS works on the other side too",
               "only one direction is wired");

            /* And which channel is DELAYED must actually swap.
             *
             * The discriminator is the block right after the line clears: a
             * side change zeroes it, so for the first 29 ms the delayed
             * channel reads silence while the other plays normally. Measured
             * any later, both channels are running continuously and carry
             * the same energy -- which is how the first version of this test
             * managed to report the same sign for both extremes. */
            d.SetGlobal(G_HAAS, 64);            /* centre: clears, no delay */
            d.SnapParams();
            for (int b = 0; b < 12; b++) {
                for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
                d.Render(buf, FM1_BLOCK);
            }
            d.SetGlobal(G_HAAS, 127);           /* hard right, line clears */
            d.SnapParams();
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);           /* the ONE block that shows it */
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i += 2)
                lead_r += (buf[i] < 0 ? -buf[i] : buf[i])
                        - (buf[i + 1] < 0 ? -buf[i + 1] : buf[i + 1]);

            d.SetGlobal(G_HAAS, 64);
            d.SnapParams();
            for (int b = 0; b < 12; b++) {
                for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
                d.Render(buf, FM1_BLOCK);
            }
            d.SetGlobal(G_HAAS, 0);             /* hard left, line clears */
            d.SnapParams();
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i += 2)
                lead_l += (buf[i] < 0 ? -buf[i] : buf[i])
                        - (buf[i + 1] < 0 ? -buf[i + 1] : buf[i + 1]);

            printf("    L-R energy in the first block: +127 %d, 0 %d\n",
                   lead_r, lead_l);
            ok((lead_r > 0) != (lead_l > 0),
               "the two extremes delay opposite channels",
               "both ends of the knob do the same thing");
        }
    }

    /* --- DRIFT as a routable source --------------------------------------
     * Drift used to reach exactly two destinations, through Braids' own FM
     * and MOD attenuverters. Routed to PAN it should move the image, which
     * neither of those could ever do. */
    {
        int32_t bal_lo = 1 << 30, bal_hi = -(1 << 30);
        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
        d.SetParam(0, P_FM, 64);                /* the attenuverters closed: */
        d.SetParam(0, P_MOD, 64);               /* only the matrix is active */
        d.SetParam(0, P_DRIFT_RATE, 120);       /* fast, so the test is short */
        mod_slot(d, 0, MD_SRC_DRIFT, mt_voice(0, MD_PAN), MC_LIN, 127);
        d.NoteOn(0, 45);
        d.SnapParams();

        for (int b = 0; b < 200; b++) {
            int32_t l = 0, r = 0;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i += 2) {
                l += buf[i] < 0 ? -buf[i] : buf[i];
                r += buf[i + 1] < 0 ? -buf[i + 1] : buf[i + 1];
            }
            if (l + r > 1000) {
                int32_t bal = (l - r) * 100 / (l + r);
                if (bal < bal_lo) bal_lo = bal;
                if (bal > bal_hi) bal_hi = bal;
            }
        }
        printf("    DRIFT -> PAN: balance %d%%..%d%%\n", bal_lo, bal_hi);
        ok(bal_hi - bal_lo > 20, "DRIFT reaches the matrix",
           "routing the drift to pan did not move the image");
    }
}

/* --- fine editing ---------------------------------------------------------
 *
 * These are ENCODERS, so 128 destinations was never a physical limit, only a
 * storage one. tgt is Q8 now: a coarse click is 256, a fine click is 1, and
 * Braids finally receives the width it has always taken.
 */
static void test_fine(void)
{
    fm1::Drone d;
    int i;

    printf("\nfine editing (15-bit targets on an encoder)\n");

    d.Init(1);
    d.SetParam(0, P_TIMBRE, 64);
    d.SnapParams();

    /* A fine click must NOT move the coarse value -- that is the whole
     * point of having one. */
    d.NudgeParam(0, P_TIMBRE, +1, 0);
    ok(d.GetParam(0, P_TIMBRE) == 64,
       "a fine click leaves the coarse value alone", "coarse moved");

    for (i = 0; i < 255; i++) d.NudgeParam(0, P_TIMBRE, +1, 0);
    ok(d.GetParam(0, P_TIMBRE) == 65,
       "256 fine clicks make exactly one coarse step", "not 65");

    /* Coarse after fine: round toward travel, so the click both MOVES and
     * lands on the grid. Centre has to stay reachable -- on every bipolar
     * control, centre is what OFF means. */
    d.Init(1); d.SetParam(0, P_TIMBRE, 64); d.SnapParams();
    for (i = 0; i < 90; i++) d.NudgeParam(0, P_TIMBRE, +1, 0);
    d.NudgeParam(0, P_TIMBRE, +1, 1);
    ok(d.GetParam(0, P_TIMBRE) == 65,
       "a coarse click up from off-grid lands on the grid above", "not 65");

    d.Init(1); d.SetParam(0, P_TIMBRE, 64); d.SnapParams();
    for (i = 0; i < 90; i++) d.NudgeParam(0, P_TIMBRE, +1, 0);
    d.NudgeParam(0, P_TIMBRE, -1, 1);
    ok(d.GetParam(0, P_TIMBRE) == 64,
       "a coarse click down from off-grid lands on the grid below", "not 64");

    /* On the grid it is just a step, with no click swallowed. */
    d.Init(1); d.SetParam(0, P_TIMBRE, 64); d.SnapParams();
    d.NudgeParam(0, P_TIMBRE, +1, 1);
    ok(d.GetParam(0, P_TIMBRE) == 65, "on-grid, a coarse click is one step", "not 65");

    /* Clamping from a fine position, both ends. */
    d.Init(1); d.SetParam(0, P_TIMBRE, 127); d.SnapParams();
    for (i = 0; i < 600; i++) d.NudgeParam(0, P_TIMBRE, +1, 0);
    ok(d.GetParam(0, P_TIMBRE) == 127, "fine cannot push past the maximum", "overran");
    d.SetParam(0, P_TIMBRE, 0); d.SnapParams();
    for (i = 0; i < 600; i++) d.NudgeParam(0, P_TIMBRE, -1, 0);
    ok(d.GetParam(0, P_TIMBRE) == 0, "fine cannot push below zero", "underran");

    /* Offered only where the bits reach something.
     *
     * The cutoffs were excluded at first, on the grounds that fm1_svf_f[] is
     * indexed by MIDI note so seven bits IS its resolution. True of the
     * table and false of the filter: braids::Svf interpolates its frequency
     * and always did, and the one-pole does now too. The conclusion looked at
     * the table instead of at what reads it.
     *
     * So this assertion flipped on purpose, and the reason is written down
     * rather than the expectation quietly edited to match. */
    ok(fm1::Drone::HasFine(P_TIMBRE) && fm1::Drone::HasFine(P_COLOR),
       "TIMBRE and COLOR carry their fine bits", "not offered");
    ok(fm1::Drone::HasFine(P_F1_CUT) && fm1::Drone::HasFine(P_F2_CUT),
       "and the cutoffs, now the filter interpolates them", "not offered");
    /* The envelope TIMES joined too, and this assertion flipped with them.
     * It used to read "an enum, a time and a mode do not", on the reasoning
     * that a time does not need sub-step resolution. That is wrong here for
     * the same reason it was wrong about the cutoffs: fm1_env_a[] sweeps
     * 0.4 ms to 32 s in 128 steps, so near the top one click moves a swell
     * by whole seconds. The range is what makes seven bits coarse, not the
     * kind of thing being measured. */
    ok(fm1::Drone::HasFine(P_ATTACK) && fm1::Drone::HasFine(P_DECAY) &&
       fm1::Drone::HasFine(P_RELEASE) && fm1::Drone::HasFine(P_HOLD),
       "and the envelope times, which span 0.4 ms to 32 s", "not offered");

    /* SUSTAIN is a LEVEL, not a time -- 128 steps across it is plenty, and
     * offering a 1/256 step would be a control that moves nothing audible. */
    ok(!fm1::Drone::HasFine(P_SHAPE) && !fm1::Drone::HasFine(P_SUSTAIN) &&
       !fm1::Drone::HasFine(P_ENV_MODE) && !fm1::Drone::HasFine(P_F1_TYPE),
       "an enum, a level and a mode do not", "offered where it does nothing");

    /* The coarse readout must keep saying what was dialled, through a render
     * and through the slew. */
    d.Init(1); d.SetParam(0, P_TIMBRE, 64); d.SnapParams();
    d.NudgeParam(0, P_TIMBRE, +40, 0);
    {
        int16_t buf[FM1_BLOCK * 2];
        for (i = 0; i < 8; i++) {
            for (int j = 0; j < FM1_BLOCK * 2; j++) buf[j] = 0;
            d.Render(buf, FM1_BLOCK);
        }
    }
    ok(d.GetParam(0, P_TIMBRE) == 64,
       "and the coarse readout still says what you dialled", "coarse drifted");
}

/* --- detune is symmetric about its centre -------------------------------
 *
 * Reported from the panel: 0 -> -1 cent stepped, 0 -> +1 did not, and
 * -1 -> -50 was smooth. A jump at the zero crossing and nowhere else.
 *
 * `(cents * 164) >> 7` is not a divide by 128. An arithmetic right shift
 * rounds toward negative infinity, so it truncates above zero and FLOORS
 * below it: +1 cent gave +1 pitch unit and -1 cent gave -2. The first click
 * below centre moved twice as far as the first click above.
 *
 * The property is simple enough to state exactly, so it is stated exactly.
 */
static void test_detune_symmetry(void)
{
    fm1::Drone d;
    int worst = 0, i;
    int16_t zero;

    printf("\ndetune (symmetric about centre)\n");

    d.Init(1);
    d.SetParam(0, P_OCTAVE, 4);
    d.SetGlobal(G_SPREAD, 0);          /* spread would tilt the voices */
    d.SetParam(0, P_DETUNE, 50);
    d.SnapParams();
    zero = d.PitchBase(0);

    for (i = 1; i <= 50; i++) {
        int up, dn, diff;
        d.SetParam(0, P_DETUNE, (uint8_t)(50 + i)); d.SnapParams();
        up = d.PitchBase(0) - zero;
        d.SetParam(0, P_DETUNE, (uint8_t)(50 - i)); d.SnapParams();
        dn = zero - d.PitchBase(0);
        diff = up > dn ? up - dn : dn - up;
        if (diff > worst) worst = diff;
    }
    printf("  worst up/down asymmetry over +-50 cents: %d pitch units\n", worst);
    ok(worst == 0, "detuning down matches detuning up, cent for cent",
       "the two sides of the centre detent disagree");

    /* And the first click either way is the same size -- the one the panel
     * actually caught. */
    d.SetParam(0, P_DETUNE, 51); d.SnapParams();
    {
        int up = d.PitchBase(0) - zero;
        int dn;
        d.SetParam(0, P_DETUNE, 49); d.SnapParams();
        dn = zero - d.PitchBase(0);
        ok(up == dn && up == 1,
           "the first cent either side is one pitch unit", "not 1 and 1");
    }

    /* The ends still reach +-50 cents: 64 units of 1/128 semitone. */
    d.SetParam(0, P_DETUNE, 100); d.SnapParams();
    ok(d.PitchBase(0) - zero == 64, "+50 cents is 64 pitch units", "span moved");
    d.SetParam(0, P_DETUNE, 0); d.SnapParams();
    ok(zero - d.PitchBase(0) == 64, "-50 cents is 64 pitch units", "span moved");

    /* AND THE FREQUENCY THE SLOTS TUNE FROM, which is the one that actually
     * broke. Symmetric pitch was not enough: PitchToHz quantised to whole
     * semitones, so one cent flat moved the comb an entire semitone while
     * fifty cents sharp moved it not at all. Different harmonics either side
     * of the centre detent, from a control that reads +-50 cents.
     *
     * Walk the whole knob and demand that no single click moves the comb
     * further than a click possibly can. One cent is about 0.058% of a
     * frequency; anything past a tenth of a percent is a boundary jump. */
    {
        int32_t base = (int32_t)(60 * 128);       /* note 60, on the grid */
        uint32_t prev = (uint32_t)fm1::Drone::PitchToHz(base - 64);
        uint32_t worst_num = 0, worst_den = 1;
        int c;

        for (c = -63; c <= 64; c++) {
            uint32_t h = (uint32_t)fm1::Drone::PitchToHz(base + c);
            uint32_t dd = h > prev ? h - prev : prev - h;
            /* compare dd/h against worst_num/worst_den without floats */
            if ((uint64_t)dd * worst_den > (uint64_t)worst_num * h) {
                worst_num = dd; worst_den = h;
            }
            prev = h;
        }
        printf("  worst single-step comb jump: %u/1e6 of the frequency\n",
               (unsigned)((uint64_t)worst_num * 1000000u / worst_den));
        ok((uint64_t)worst_num * 1000u < (uint64_t)worst_den,
           "the comb's tuning never jumps between adjacent detune steps",
           "a step moved the resonator more than a cent could");
    }

    /* THE FILTER TUNING, which had the same shape of fault one table over.
     *
     * The old fm1_svf_f[] was indexed by whole MIDI note, so anything that
     * reached it by flooring a pitch landed on a semitone grid -- the
     * resonator slot did (`key >> 7`, the comb's bug exactly) and so did the
     * 6 dB branch.
     *
     * Everything is trapezoidal now, and fm1_tpt_g interpolates within the
     * semitone, so this asks the same question of the tuning that actually
     * ships: no adjacent step may move the coefficient further than one
     * pitch unit possibly can. */
    {
        uint32_t prev = (uint32_t)fm1_tpt_g(60 * 128 - 64);
        uint32_t wn = 0, wd = 1;
        int c;
        for (c = -63; c <= 64; c++) {
            uint32_t h = (uint32_t)fm1_tpt_g(60 * 128 + c);
            uint32_t dd = h > prev ? h - prev : prev - h;
            if ((uint64_t)dd * wd > (uint64_t)wn * h) { wn = dd; wd = h; }
            prev = h;
        }
        printf("  worst single-step filter jump: %u/1e6 of the coefficient\n",
               (unsigned)((uint64_t)wn * 1000000u / wd));
        ok((uint64_t)wn * 1000u < (uint64_t)wd,
           "the filter corner never jumps between adjacent cutoff steps",
           "a step moved the corner more than a pitch unit could");
    }

    /* And it must still be RIGHT, not merely smooth: A4 is 440 Hz. */
    {
        uint32_t a4 = (uint32_t)fm1::Drone::PitchToHz(69 * 128);
        ok(a4 > (440u << 16) - 2000u && a4 < (440u << 16) + 2000u,
           "note 69 is still 440 Hz", "the interpolation moved concert pitch");
    }
}


/* --- the mix buses -------------------------------------------------------
 *
 * Four channels that sum whatever points at them, apply a level and a
 * BALANCE, and go to the main output. No destination of their own, so the
 * only thing that can go wrong is silently: a bus that drops its input, or
 * one that scales it wrongly, sounds like a routing mistake rather than a
 * bug.
 */
static int32_t bus_peak(uint8_t dest, uint8_t bus_level, uint8_t bus_pan,
                        int side)
{
    fm1::Drone d;
    int16_t buf[FM1_BLOCK * 2];
    int32_t pk = 0;

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 1; v < FM1_VOICES; v++) d.SetGate(v, 0);
    d.SetParam(0, P_SHAPE, braids::MACRO_OSC_SHAPE_CSAW);
    d.SetParam(0, P_LEVEL, 127);
    d.SetParam(0, P_PAN,   64);
    d.SetParam(0, P_DEST,  dest);
    d.SetGlobal(G_MIX(0, G_MIX_LEVEL), bus_level);
    d.SetGlobal(G_MIX(0, G_MIX_PAN),   bus_pan);
    d.NoteOn(0, 45);
    d.SnapParams();

    for (int b = 0; b < 40; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        for (uint32_t i = (side < 0 ? 0u : 1u); i < FM1_BLOCK * 2u; i += 2u) {
            int32_t a = buf[i] < 0 ? -(int32_t)buf[i] : (int32_t)buf[i];
            if (a > pk) pk = a;
        }
    }
    return pk;
}

static void test_mix_buses(void)
{
    int32_t direct, viabus, half, quiet;

    printf("\nmix buses\n");

    direct = bus_peak(DEST_OUT,  127, 64, -1);
    viabus = bus_peak(DEST_MIX1, 127, 64, -1);
    printf("    voice -> OUT:        %6d\n", direct);
    printf("    voice -> MIX1 (127): %6d\n", viabus);

    ok(viabus > direct * 9 / 10,
       "a voice routed to a bus still reaches the output",
       "the bus swallowed it");

    /* BALANCE, not pan: a bus already carries a stereo image, so its centre
     * must be unity rather than the 0.707 a mono voice gets placed at. */
    ok(viabus > direct * 9 / 10 && viabus < direct * 11 / 10,
       "a bus at centre is unity, not constant-power",
       "the bus pan law is attenuating the centre");

    half = bus_peak(DEST_MIX1, 64, 64, -1);
    ok(half < viabus * 6 / 10 && half > viabus * 4 / 10,
       "the bus level scales what passes through it", "it does not");

    /* Hard right: the left channel should lose the voice. */
    quiet = bus_peak(DEST_MIX1, 127, 127, -1);
    ok(quiet < viabus / 8, "balance hard over empties the far channel",
       "the far channel still has signal");

    /* Independence, stated the right way round. The first draft of this
     * asserted that a voice on MIX2 is NOT heard while bus 1 is open, which
     * is simply false -- it goes out through bus 2. What has to hold is that
     * bus 1's controls do not reach bus 2: with bus 1 shut completely, a
     * voice on bus 2 is still at full level. */
    {
        int32_t other = bus_peak(DEST_MIX2, 0, 64, -1);
        ok(other > direct * 7 / 10,
           "shutting one bus does not touch another",
           "the buses share a level");
    }
}


/* --- parallel cables -----------------------------------------------------
 *
 * Four outputs per voice, each with a destination and a gain. The point is
 * that one voice can be in two places at once -- a reverb and the dry mix --
 * which a single cable could not express at all.
 */
static int32_t cables_peak(const uint8_t *dest, const uint8_t *gain)
{
    fm1::Drone d;
    int16_t buf[FM1_BLOCK * 2];
    int32_t pk = 0;

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 1; v < FM1_VOICES; v++) d.SetGate(v, 0);
    d.SetParam(0, P_SHAPE, braids::MACRO_OSC_SHAPE_CSAW);
    /* Deliberately NOT full level. Two cables to the same place sum, and at
     * LEVEL 127 the pair lands on the soft clipper -- the first version of
     * this test read 1.79x instead of 2.0x and called the cables broken
     * when what it had actually measured was the limiter doing its job. */
    d.SetParam(0, P_LEVEL, 56);
    d.SetParam(0, P_PAN,   64);
    for (uint8_t c = 0; c < FM1_NODE_OUTS; c++) {
        d.SetParam(0, (uint8_t)P_OUT(c, P_OUT_DEST), dest[c]);
        d.SetParam(0, (uint8_t)P_OUT(c, P_OUT_GAIN), gain[c]);
    }
    d.NoteOn(0, 45);
    d.SnapParams();

    for (int b = 0; b < 40; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) {
            int32_t a = buf[i] < 0 ? -(int32_t)buf[i] : (int32_t)buf[i];
            if (a > pk) pk = a;
        }
    }
    return pk;
}

static void test_cables(void)
{
    uint8_t dst[FM1_NODE_OUTS], gn[FM1_NODE_OUTS];
    int32_t one, two, half, off;

    printf("\nparallel cables\n");

    dst[0] = DEST_OUT; dst[1] = DEST_OFF; dst[2] = DEST_OFF; dst[3] = DEST_OFF;
    gn[0] = gn[1] = gn[2] = gn[3] = 127;
    one = cables_peak(dst, gn);

    /* The same voice down two cables, both to the output: twice the signal,
     * because it is literally the same samples added to the same bus. */
    dst[1] = DEST_OUT;
    two = cables_peak(dst, gn);
    printf("    one cable:  %6d\n", one);
    printf("    two cables: %6d\n", two);
    ok(two > one * 18 / 10 && two < one * 22 / 10,
       "a second cable to the same place doubles it",
       "the extra cable is not carrying");

    /* And its gain is its own. */
    gn[1] = 64;
    half = cables_peak(dst, gn);
    ok(half > one * 13 / 10 && half < one * 17 / 10,
       "each cable has its own gain", "the gain is shared or ignored");

    /* Unplugged means unplugged, whatever the gain says. */
    dst[1] = DEST_OFF; gn[1] = 127;
    off = cables_peak(dst, gn);
    ok(off > one * 9 / 10 && off < one * 11 / 10,
       "--- unplugs the cable regardless of its gain",
       "an unplugged cable is still being heard");

    /* Cable 1 off, cable 3 on: the cables are independent, not a chain that
     * stops at the first gap. */
    dst[0] = DEST_OFF; dst[2] = DEST_OUT;
    ok(cables_peak(dst, gn) > one * 9 / 10,
       "a later cable works with an earlier one unplugged",
       "the cables are being treated as a list that ends at the first gap");
}


/* --- fine editing, as a BEHAVIOUR ----------------------------------------
 *
 * The existing fine test asserts which parameters Drone::HasFine names. That
 * is necessary and insufficient, and the gap shipped: ATTACK, HOLD, DECAY
 * and RELEASE were added to the list while fm1_env_set_attack still took a
 * uint8_t, so SHIFT offered a sub-step on a control that quantised to the
 * byte. The list said yes; nothing moved.
 *
 * So this one measures. Two envelopes a single fine step apart have to take
 * a DIFFERENT number of samples to get there, or the gesture is decoration.
 */
static long attack_samples(int32_t q8)
{
    fm1_env_t e;
    long n = 0;

    fm1_env_init(&e);
    fm1_env_set_attack_q8(&e, q8);
    fm1_env_set_sustain(&e, 127);
    fm1_env_gate(&e, 1);
    while (e.stage == ENV_ATTACK && n < 44100L * 60) { fm1_env_tick(&e); n++; }
    return n;
}

static void test_fine_moves_something(void)
{
    printf("\nfine editing actually moves the engine\n");

    /* Mid-knob, where one coarse step is a few tens of milliseconds and a
     * 1/256 step is well inside what the integer rate can represent. */
    {
        long a = attack_samples(80 << 8);
        long b = attack_samples((80 << 8) + 128);   /* half a coarse step */
        long c = attack_samples(81 << 8);
        printf("    ATTACK 80 = %ld, 80.5 = %ld, 81 = %ld samples\n", a, b, c);
        ok(b != a, "half a step of ATTACK changes the attack time",
           "the fine bits are being discarded");
        ok(b > a && b < c,
           "and lands between the two coarse steps either side",
           "the interpolation is not monotonic");
    }

    /* The whole point of fine here: at the slow end one coarse step is
     * SECONDS, which is why seven bits was too few to begin with. */
    {
        long a = attack_samples(120 << 8);
        long b = attack_samples((120 << 8) + 128);
        printf("    ATTACK 120 = %.2f s, 120.5 = %.2f s\n",
               (double)a / 44100.0, (double)b / 44100.0);
        ok(b != a, "and at the slow end, where a coarse step is seconds",
           "the fine bits are being discarded");
    }
}


/* --- the comb's feedback SIGN --------------------------------------------
 *
 * fm1_comb_set_feedback has always taken a signed coefficient and clamped it
 * at +-31000, but the slot only ever sent it the positive half -- so half
 * the comb was implemented and unreachable from the panel.
 *
 * The sign is not a subtler version of the same sound. Positive resonates at
 * every multiple of 1/delay; negative inverts each pass, so even multiples
 * cancel and the peaks land between them.
 */
static double comb_gain(int32_t fb, double delay, double hz)
{
    fm1_comb_t c;
    double ph = 0.0, step = 2.0 * 3.14159265358979 * hz / 44100.0;
    int32_t pk = 0;

    fm1_comb_init(&c);
    c.delay_q8 = (uint32_t)(delay * 256.0);
    fm1_comb_set_feedback(&c, fb);
    for (int i = 0; i < 60000; i++) {
        int32_t x = (int32_t)(8000.0 * sin(ph));
        ph += step;
        int32_t y = fm1_comb_tick(&c, (q15_t)x);
        if (i > 40000) { int32_t a = y < 0 ? -y : y; if (a > pk) pk = a; }
    }
    return (double)pk / 8000.0;
}

static void test_comb_polarity(void)
{
    const double D = 100.0, f0 = 44100.0 / D;
    double pos_h, neg_h, pos_m, neg_m;

    printf("\ncomb feedback polarity\n");
    pos_h = comb_gain( 29491, D, f0);          /* on the fundamental */
    neg_h = comb_gain(-29491, D, f0);
    pos_m = comb_gain( 29491, D, f0 * 0.5);    /* halfway to it */
    neg_m = comb_gain(-29491, D, f0 * 0.5);
    printf("    at %4.0f Hz:  + %.2fx   - %.2fx\n", f0, pos_h, neg_h);
    printf("    at %4.0f Hz:  + %.2fx   - %.2fx\n", f0 * 0.5, pos_m, neg_m);

    ok(pos_h > neg_h * 4.0,
       "positive feedback peaks on the harmonic", "it does not");
    ok(neg_m > pos_m * 4.0,
       "negative feedback peaks between them instead", "the sign does nothing");

    /* The slot has to be able to ASK for it, which is the part that was
     * missing: P2 is bipolar about 64 now. */
    {
        fm1_slot_t a, b;
        fm1_slot_init(&a); fm1_slot_init(&b);
        fm1_slot_set_type(&a, SL_COMB); fm1_slot_set_type(&b, SL_COMB);
        fm1_slot_set_p2(&a, 127);
        fm1_slot_set_p2(&b, 0);
        ok(a.comb.fb > 0 && b.comb.fb < 0,
           "and the slot can reach both signs", "P2 is still unipolar");
        fm1_slot_set_p2(&a, 64);
        ok(a.comb.fb == 0, "with the centre detent at no feedback",
           "64 is not neutral");
    }
}


/* --- fine editing on GLOBAL parameters -----------------------------------
 *
 * It was voice-only, which meant the effect rack's cutoff sat on whole knob
 * steps while the identical trapezoidal filter inside a voice had sub-step
 * resolution -- the same filter, coarse on one side of the instrument
 * because fine editing had been written for the other table.
 */
static void test_fine_global(void)
{
    printf("\nfine editing reaches the globals\n");

    ok(fm1::Drone::HasFineGlobal(G_FX(0, G_FX_P(2))) &&
       fm1::Drone::HasFineGlobal(G_FX(3, G_FX_P(3))),
       "an effect's first two type parameters carry a fraction",
       "they do not -- slot 1 is MIX, so the fine ones are 2 and 3");
    ok(fm1::Drone::HasFineGlobal(G_LFO(2, G_LFO_RATE)),
       "and an LFO's rate", "it does not");
    ok(!fm1::Drone::HasFineGlobal(G_FX(0, G_FX_TYPE)) &&
       !fm1::Drone::HasFineGlobal(G_LFO(0, G_LFO_MODE)) &&
       !fm1::Drone::HasFineGlobal(G_MASTER),
       "an enum and a plain level do not", "offered where it does nothing");

    /* And it MOVES something -- the rule this list has broken twice. */
    {
        fm1::fx_chan_t a, b;
        fm1::fx_chan_init(&a); fm1::fx_chan_init(&b);
        fm1::fx_chan_set_type(&a, FX_LP); fm1::fx_chan_set_type(&b, FX_LP);
        fm1::fx_chan_set_p1_q8(&a, 80 << 8);
        fm1::fx_chan_set_p1_q8(&b, (80 << 8) + 128);
        printf("    FX cutoff 80 -> g %d, 80.5 -> g %d\n",
               a.tpt[0].a2, b.tpt[0].a2);
        ok(a.tpt[0].a2 != b.tpt[0].a2,
           "half a step of FX cutoff retunes the filter",
           "the fraction is being discarded");
    }
    {
        fm1_lfo_t a, b;
        fm1_lfo_init(&a, 1); fm1_lfo_init(&b, 1);
        fm1_lfo_set_rate_q8(&a, 64 << 8);
        fm1_lfo_set_rate_q8(&b, (64 << 8) + 128);
        ok(a.inc != b.inc, "and half a step of LFO rate changes the rate",
           "the fraction is being discarded");
    }
}


/* --- the four modulation envelopes ---------------------------------------
 *
 * They exist because the matrix needed a source that is not the amplitude.
 * The VCA envelope could already be routed, but it IS the level, so opening
 * a filter with it meant shaping the volume to match -- one envelope, two
 * jobs, and they disagree.
 */
static void test_mod_envs(void)
{
    fm1::Drone d;
    int16_t buf[FM1_BLOCK * 2];
    int32_t rose = 0, fell = 0, idle_at_rest;

    printf("\nmodulation envelopes\n");
    d.Init();

    /* Free-running, so it should climb on its own with nothing played. */
    d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_FREE);
    d.SetGlobal(G_EN(0, G_EN_ATK),  60);
    d.SetGlobal(G_EN(0, G_EN_SUS),  127);
    d.SnapParams();
    for (int b = 0; b < 60; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
    }
    rose = d.EnvValue(0);
    printf("    EN1 free-running after 60 blocks: %d / 32767\n", rose);
    ok(rose > 30000, "a FREE envelope runs without a note",
       "it never started");

    /* One following a voice: silent until that voice is gated. */
    {
        fm1::Drone e;
        e.Init();
        e.SetGlobal(G_EN(1, G_EN_TRIG), ENT_V3);
        e.SetGlobal(G_EN(1, G_EN_ATK),  40);
        for (uint8_t v = 0; v < FM1_VOICES; v++) e.SetGate(v, 0);
        e.SnapParams();
        for (int b = 0; b < 40; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            e.Render(buf, FM1_BLOCK);
        }
        idle_at_rest = e.EnvValue(1);
        ok(idle_at_rest < 1000, "one bound to a voice waits for it",
           "it ran with the voice closed");

        e.NoteOn(2, 45);                /* voice 3 */
        e.SetGate(2, 1);
        for (int b = 0; b < 60; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            e.Render(buf, FM1_BLOCK);
        }
        printf("    EN2 bound to V3: %d before the gate, %d after\n",
               idle_at_rest, (int)e.EnvValue(1));
        ok(e.EnvValue(1) > 20000, "and runs when it opens", "it never started");
    }

    /* And it reaches a destination: the same envelope on a filter cutoff
     * has to move the cutoff, which is the whole reason these exist. */
    {
        fm1::Drone f;
        f.Init();
        f.SetGlobal(G_EN(2, G_EN_TRIG), ENT_FREE);
        f.SetGlobal(G_EN(2, G_EN_ATK),  50);
        f.SetParam(0, P_F1_TYPE, F_LP);
        f.SetParam(0, P_F1_CUT,  30);
        mod_slot(f, 0, MD_SRC_EN1 + 2, mt_voice(0, MD_F1CUT), MC_LIN, 127);
        f.NoteOn(0, 45);
        f.SnapParams();
        for (int b = 0; b < 80; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            f.Render(buf, FM1_BLOCK);
        }
        fell = f.EnvValue(2);
        ok(fell > 20000, "EN3 routed to a cutoff is live", "it is not running");
    }
}

/* --- the matrix must not be aliased onto the patchbay ---------------------
 *
 * A global parameter index is a uint16_t and the matrix lives at the top of
 * the table, so slot 20 starts at 259. Held in a uint8_t that is 3 --
 * G_FX1_TYPE -- and the slot then read its SOURCE from the first effect's
 * TYPE, its TARGET from that effect's first cable, and its AMOUNT from the
 * second cable, which decodes as full NEGATIVE depth. Any effect channel
 * carrying a type and a destination silently applied full-depth modulation
 * to voice 1: FX1 = HP into SUM wrote v_[0].mod[MD_PAN] = -32767 and hard
 * panned a voice nobody had routed anywhere.
 *
 * Written as BEHAVIOUR on purpose. The fault was a cast at a USE site, not a
 * declaration, so every sizeof and every static_assert on the type passed
 * the whole time it was live. What cannot pass is this: an effect channel
 * that is fed no signal cannot be heard, and with an empty matrix it cannot
 * move a voice either -- so the rendered audio must come back bit-identical
 * however the rack happens to be configured.
 */
static uint32_t fx_idle_sum(fm1::Drone &d, int type, int dest)
{
    static int16_t buf[FM1_BLOCK * 2];
    uint32_t sum = 0;

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0);
    d.SetParam(0, P_SHAPE, 3);              /* SINE_TRIANGLE, as elsewhere */
    d.SetParam(0, P_F1_TYPE, F_OFF);
    d.SetParam(0, P_F2_TYPE, F_OFF);
    d.SetParam(0, P_FM,  64);               /* drift off: the rack alone */
    d.SetParam(0, P_MOD, 64);
    d.SetParam(0, P_LEVEL, 100);            /* room to move either way */
    d.SetParam(0, P_PAN,   64);             /* centre, so a pan mod shows */
    d.SetParam(0, P_DEST, DEST_OUT);        /* straight out, never via FX1 */
    d.NoteOn(0, 45);

    /* The rack is given a type and a cable and NOTHING TO PROCESS. That is
     * the configuration the bug needed and the one a patch reaches by
     * loading an effect before routing a voice into it. */
    d.SetGlobal(G_FX(0, G_FX_TYPE), (uint8_t)type);
    d.SetGlobal(G_FX(0, G_FX_DEST), (uint8_t)dest);
    d.SnapParams();

    for (int b = 0; b < 24; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            sum = sum * 31u + (uint32_t)(uint16_t)buf[i];
    }
    return sum;
}

static void test_fx_does_not_modulate(void)
{
    printf("\nan idle effect channel does not reach the matrix\n");

    static fm1::Drone d;
    uint32_t ref;
    int moved = 0, first_t = 0, first_d = 0, t, dst;

    /* Warm up and throw it away. The FIRST render in a process differs from
     * every one after it -- the vendored oscillator carries static state
     * Init() does not reach -- so taking the reference from it would make
     * every later render "different" for a reason that has nothing to do
     * with the rack. */
    (void)fx_idle_sum(d, FX_NONE, DEST_OFF);
    ref = fx_idle_sum(d, FX_NONE, DEST_OFF);

    for (t = 1; t < FX_NTYPES; t++)
        for (dst = 1; dst < DEST_NDEST; dst++) {
            if (fx_idle_sum(d, t, dst) == ref) continue;
            if (!moved) { first_t = t; first_d = dst; }
            moved++;
        }

    printf("    %d of %d rack settings changed a render they do not touch\n",
           moved, (FX_NTYPES - 1) * (DEST_NDEST - 1));
    if (moved)
        printf("    first was TYPE %s -> %s\n",
               FM1_FXNAME[first_t], FM1_DESTNAME[first_d]);
    ok(!moved, "a rack channel fed nothing leaves the voices alone",
       "an effect channel is modulating a voice: a matrix slot is "
       "aliased onto the patchbay");

    /* The same read on the path the MATRIX page draws from. Every row is
     * empty, so every bar must be flat -- a screen that shows a slot
     * delivering depth nobody patched is the same defect seen from the
     * other side. */
    {
        int live = 0;
        uint8_t s;
        (void)fx_idle_sum(d, FX_HP, DEST_OUT);
        for (s = 0; s < FM1_MD_SLOTS; s++)
            if (d.ModValue(s) != 0) live++;
        printf("    %d of %d empty matrix rows report a value\n",
               live, (int)FM1_MD_SLOTS);
        ok(!live, "an empty matrix row delivers nothing",
           "ModValue is reading a row that was never written");
    }
}

/* --- the voice filter, against docs/dsp/FILTER.md -------------------------
 *
 * Five faults were measured in this block and every one of them was invisible
 * to the tests that existed, because those tests asked "does it still do what
 * it did yesterday" rather than "does it do what the specification says". The
 * numbers below come from FILTER.md section 2 and the acceptance table in
 * 3.4; none of them come from the implementation.
 *
 * TWO DRIVE LEVELS, always, because one cannot test both resonance and
 * stopband (FILTER.md 3.2). A resonant filter measured at full scale reads
 * the LIMITER, not the filter: the 24 dB peak at RES 127 measured +38.1 dB at
 * amplitude 200 and +14.5 dB at amplitude 8000, the same filter twice. Every
 * resonance assertion here therefore runs at QUIET (512) and at a quarter of
 * it (200) and requires the two to agree.
 */
#define SVF_SR 44100.0

/* One bin of a DFT, on a window holding a whole number of periods so the
 * sinusoid lands dead centre and nothing leaks. */
static double svf_goertzel(const double *x, long n, long k)
{
    double w = 2.0 * M_PI * (double)k / (double)n;
    double cw = cos(w), sw = sin(w), c = 2.0 * cw, s1 = 0.0, s2 = 0.0;
    for (long i = 0; i < n; i++) { double s0 = x[i] + c * s1 - s2; s2 = s1; s1 = s0; }
    double re = s1 - s2 * cw, im = s2 * sw;
    return 2.0 * sqrt(re * re + im * im) / (double)n;
}

static void svf_setup(fm1::fm1_filter_t *f, uint8_t mode, uint8_t cut,
                      uint8_t res, uint8_t poles)
{
    fm1_filter_init(f);
    fm1_filter_set_mode(f, mode);
    fm1_filter_set_poles(f, poles);
    fm1_filter_set_cut(f, cut);
    fm1_filter_set_res(f, res);
}

/* Gain in dB at one frequency, driven at `amp` Q15 peak. Two windows are run
 * and discarded before the third is measured -- at Q = 40 the ring is 7.7 ms
 * and a window here is at least 90 ms. `sat` comes back set if the output
 * ever reached Q15, which invalidates the reading (FILTER.md 3.2). */
static double svf_gain(uint8_t mode, uint8_t cut, uint8_t res, uint8_t poles,
                       double hz, double amp, int *sat)
{
    static double o[8192];
    fm1::fm1_filter_t f;
    long per = 64, win;
    double fe;

    while ((double)per * SVF_SR / hz < 4096.0 && per < 2048) per *= 2;
    win = lround((double)per * SVF_SR / hz);
    if (win > 8192) { win = 8192; per = lround((double)win * hz / SVF_SR); }
    fe = SVF_SR * (double)per / (double)win;

    svf_setup(&f, mode, cut, res, poles);
    for (int p = 0; p < 3; p++)
        for (long i = 0; i < win; i++) {
            double v = amp * sin(2.0 * M_PI * fe * (double)i / SVF_SR);
            long q = lround(v);
            if (q >  32767) q =  32767;
            if (q < -32768) q = -32768;
            int32_t y = fm1_filter_tick(&f, (q15_t)q);
            if (sat && (y >= 32767 || y <= -32768)) *sat = 1;
            if (p == 2) o[i] = (double)y;
        }
    return 20.0 * log10((svf_goertzel(o, win, per) + 1e-12) / amp);
}

/* The fine sweep A8 and A13 call for: 1 % steps either side of the corner. */
static double svf_peak(uint8_t mode, uint8_t cut, uint8_t res, uint8_t poles,
                       double amp, double *at, int *sat)
{
    double fc = 440.0 * pow(2.0, (cut + FM1_TPT_CUT_OFFSET - 69) / 12.0);
    double best = -1e9;
    for (int i = -40; i <= 40; i++) {
        double hz = fc * pow(1.01, i);
        if (hz > 0.45 * SVF_SR || hz < 20.0) continue;
        double db = svf_gain(mode, cut, res, poles, hz, amp, sat);
        if (db > best) { best = db; if (at) *at = hz / fc; }
    }
    return best;
}

static void test_voice_filter(void)
{
    static const uint8_t SLOPE[3] = { FP_6, FP_12, FP_24 };
    static const char   *SNAME[3] = { "6 dB", "12 dB", "24 dB" };
    char what[96], why[160];

    printf("\nvoice filter (docs/dsp/FILTER.md)\n");

    /* --- C1 / A3: -3.01 dB AT THE CORNER, AT EVERY SLOPE -----------------
     *
     * FILTER.md 2.2. Two Butterworth sections cascaded at the same corner are
     * -6.02 dB there, not -3.01, and their real -3 dB point sits at
     * (sqrt(2)-1)^(1/4) = 0.8022 of it -- 3.81 semitones flat. The spec
     * adopts the -3 dB convention for all three slopes, so SLOPE changes
     * steepness and nothing else; the cascade's stages are tuned above the
     * stated corner to pay for it, and because the correction is a constant
     * on g = tan(pi fc/fs) and not on pitch, it has to hold at every cutoff.
     * Measured before the compensation: 0.8014x at knob 60 and 0.8228x at
     * 108, which is why a fixed semitone offset would not have done. */
    for (int s = 0; s < 3; s++) {
        int bad = 0; double worst = 0; int wk = 0;
        for (int cut = 60; cut <= 108; cut += 12) {
            double fc = 440.0 * pow(2.0, (cut + FM1_TPT_CUT_OFFSET - 69) / 12.0);
            int sat = 0;
            double db = svf_gain(F_LP, (uint8_t)cut, 0, SLOPE[s], fc, 16000.0, &sat);
            if (fabs(db + 3.01) > fabs(worst)) { worst = db + 3.01; wk = cut; }
            if (fabs(db + 3.01) > 0.7 || sat) bad++;
        }
        snprintf(what, sizeof what, "%s lowpass is -3.01 dB at the stated corner", SNAME[s]);
        snprintf(why, sizeof why,
                 "worst %+.2f dB from -3.01 at knob %d: the corner is not where "
                 "the knob says it is", worst, wk);
        printf("    %-5s worst corner gain error %+.2f dB (knob %d)\n",
               SNAME[s], worst, wk);
        ok(!bad, what, why);
    }

    /* --- Q2 / Q3 / A8 / A9 / 4.6: THE RESONANT PEAK, AT TWO DRIVE LEVELS --
     *
     * Three claims in one measurement, because they are the same measurement:
     *
     *   Q2  the peak at RES 127 is +32.1 dB, with the peak within 5 % of fc;
     *   Q3  the 24 dB peak is within 1.5 dB of the 12 dB peak -- a cascade is
     *       a steeper filter, not a louder one. `res * 2 / 3` left stage two
     *       at Q = 2.02 and the 24 dB slope 6.1 dB hot (+38.06 vs +31.94);
     *   4.6 the answer must not depend on how hard the player is playing. A
     *       cascade that requantises to Q15 between stages puts a ceiling in
     *       the middle of a loop carrying 32 dB of gain, and the peak FELL
     *       from +38.06 to +14.48 dB between amplitude 200 and 8000.
     *
     * Both levels sit inside the output's headroom at +32 dB of gain
     * (512 * 40 = 20480 of 32767), so neither reading is the limiter's. */
    {
        double q12 = 0, q24 = 0, l12 = 0, l24 = 0, a12 = 0, a24 = 0;
        /* One flag per reading, never shared: a saturated 24 dB measurement
         * must not be able to condemn the 12 dB one, and a reading taken at
         * the Q15 ceiling is not evidence about the filter either way. */
        int s12 = 0, s24 = 0, t12 = 0, t24 = 0;
        q12 = svf_peak(F_LP, 84, 127, FP_12, 512.0, &a12, &s12);
        q24 = svf_peak(F_LP, 84, 127, FP_24, 512.0, &a24, &s24);
        l12 = svf_peak(F_LP, 84, 127, FP_12, 200.0, 0, &t12);
        l24 = svf_peak(F_LP, 84, 127, FP_24, 200.0, 0, &t24);
        printf("    RES 127 peak: 12 dB %+6.2f (amp 512) %+6.2f (amp 200) at %.3f fc\n",
               q12, l12, a12);
        printf("    RES 127 peak: 24 dB %+6.2f (amp 512) %+6.2f (amp 200) at %.3f fc\n",
               q24, l24, a24);

        snprintf(why, sizeof why, "12 dB peaks at %+.2f dB%s, not +32.1",
                 q12, s12 ? " (saturated, so the reading is the limiter)" : "");
        ok(fabs(q12 - 32.1) <= 1.5 && !s12,
           "12 dB peak gain at RES 127 is +32.1 dB", why);
        snprintf(why, sizeof why, "24 dB peaks at %+.2f dB%s, not +32.1",
                 q24, s24 ? " (saturated, so the reading is the limiter)" : "");
        ok(fabs(q24 - 32.1) <= 1.5 && !s24,
           "24 dB peak gain at RES 127 is +32.1 dB", why);
        snprintf(why, sizeof why,
                 "24 dB is %+.2f dB against the 12 dB slope's %+.2f: the second "
                 "stage is not derated enough and the peaks multiply", q24, q12);
        ok(fabs(q24 - q12) <= 1.5,
           "the 24 dB peak matches the 12 dB peak (slope != loudness)", why);
        /* FILTER.md 4.6's own test: A8 at both levels, agreeing within 3 dB.
         * Worth knowing what this clause can and cannot catch. Once the two
         * cascade stages are EQUAL, stage one's gain is the square root of
         * the pair's, so the signal between them can never be the first thing
         * to clip -- the output ceiling always arrives first. This therefore
         * guards the derating (which was what let stage one run 16 dB hotter
         * than the pair) rather than the hand-off format on its own. */
        snprintf(why, sizeof why,
                 "the peak moved %+.2f dB between amplitude 200 and 512: "
                 "something inside the filter is saturating", l24 - q24);
        ok(fabs(l24 - q24) <= 3.0 && fabs(l12 - q12) <= 3.0 && !t12 && !t24,
           "the peak is the same at both drive levels", why);
        snprintf(why, sizeof why, "peaks at %.3f fc / %.3f fc, not within 5 %% of fc",
                 a12, a24);
        ok(fabs(a12 - 1.0) <= 0.05 && fabs(a24 - 1.0) <= 0.05,
           "both slopes peak within 5 % of the stated corner", why);
    }

    /* --- B2 / A13: THE BANDPASS TAP IS NORMALISED ------------------------
     *
     * The raw v1 tap has a peak magnitude of exactly Q, so F_BP read
     * -3.01 dB at RES 0 and +31.92 dB at RES 127 -- RESONANCE acting as a
     * 35 dB volume control on a mode, and a guaranteed saturation downstream
     * of anyone who turned it up. k*v1 peaks at 1.000 at every k. */
    {
        static const uint8_t R[3] = { 0, 64, 127 };
        int bad = 0; double worst = 0; int wr = 0;
        for (int i = 0; i < 3; i++) {
            int sat = 0;
            double amp = R[i] > 32 ? 512.0 : 31128.0;
            double db = svf_peak(F_BP, 84, R[i], FP_12, amp, 0, &sat);
            printf("    BP peak at RES %3u (amp %5.0f): %+6.2f dB%s\n",
                   R[i], amp, db, sat ? "  SATURATED" : "");
            if (fabs(db) > fabs(worst)) { worst = db; wr = R[i]; }
            if (fabs(db) > 1.0 || sat) bad++;
        }
        snprintf(why, sizeof why,
                 "%+.2f dB at RES %d: F_BP is the raw v1 tap, whose peak is Q",
                 worst, wr);
        ok(!bad, "the bandpass peaks at 0.00 dB at every resonance", why);
    }

    /* --- Q4 / A10 / 4.5: NO SELF-OSCILLATION, NO LIMIT CYCLE -------------
     *
     * (a) with no excitation at all the output is exactly zero, which has
     *     always held -- the states do start clean.
     * (b) after an impulse the residual three seconds later is <= 16 LSB.
     *
     * (b) alone is not enough and that is the point of the third clause: the
     * measured fault was a 5 LSB (12 dB) / 10 LSB (24 dB) residual that was
     * INSIDE the 16 LSB bound and still wrong, because it was a sustained
     * OSCILLATION -- 3,394 zero crossings a second, sitting on the resonant
     * frequency, four seconds after the note. Inaudible alone, a whistle when
     * two filters do it at once. A settled DC remainder of an LSB crosses
     * zero at most once; a limit cycle crosses it thousands of times. */
    {
        int bad_zero = 0, bad_res = 0, bad_osc = 0;
        int worst_res = 0, worst_zc = 0;
        static const uint8_t RES[6] = { 0, 32, 64, 96, 112, 127 };
        for (int s = 1; s < 3; s++)
            for (int ri = 0; ri < 6; ri++) {
                const int r = RES[ri];
                fm1::fm1_filter_t f;
                int32_t pk = 0, prev = 0, zc = 0;
                svf_setup(&f, F_LP, 84, (uint8_t)r, SLOPE[s]);
                for (long i = 0; i < (long)(10.0 * SVF_SR); i++)
                    if (fm1_filter_tick(&f, 0) != 0) { bad_zero = 1; break; }
                (void)fm1_filter_tick(&f, 20000);
                for (long i = 0; i < (long)(3.0 * SVF_SR); i++)
                    (void)fm1_filter_tick(&f, 0);
                for (long i = 0; i < (long)SVF_SR; i++) {
                    int32_t y = fm1_filter_tick(&f, 0);
                    int32_t a = y < 0 ? -y : y;
                    if (a > pk) pk = a;
                    if ((y > 0 && prev <= 0) || (y < 0 && prev >= 0)) zc++;
                    prev = y;
                }
                if (pk > worst_res) worst_res = pk;
                if (zc > worst_zc) worst_zc = zc;
                if (pk > 16) bad_res = 1;
                if (zc > 2)  bad_osc = 1;
            }
        printf("    after an impulse: worst residual %d LSB, worst %d zero "
               "crossings/s\n", worst_res, worst_zc);
        ok(!bad_zero, "no input at all gives exactly zero for 10 s",
           "the filter makes sound with nothing going in");
        snprintf(why, sizeof why, "%d LSB still ringing three seconds later", worst_res);
        ok(!bad_res, "the residual after an impulse is <= 16 LSB", why);
        snprintf(why, sizeof why,
                 "%d zero crossings a second three seconds after the impulse: "
                 "a limit cycle, not a settled remainder", worst_zc);
        ok(!bad_osc, "and it is settled, not oscillating", why);
    }

    /* --- R1 / A5: THE CASCADE STILL HAS FOUR POLES -----------------------
     *
     * The guard on everything above: it is independent of the corner
     * convention, so it is the first thing to check when a slope misbehaves.
     * FULL drive, because this reads into the stopband. */
    for (int s = 0; s < 3; s++) {
        static const double WANT[3] = { 6.0, 12.0, 24.0 };
        static const double TOL [3] = { 0.5,  0.7,  1.5 };
        double fc = 440.0 * pow(2.0, (60 + FM1_TPT_CUT_OFFSET - 69) / 12.0);
        double a4 = svf_gain(F_LP, 60, 0, SLOPE[s], 4.0 * fc, 31128.0, 0);
        double a8 = svf_gain(F_LP, 60, 0, SLOPE[s], 8.0 * fc, 31128.0, 0);
        snprintf(what, sizeof what, "%s loses %.0f dB over the octave 4fc..8fc",
                 SNAME[s], WANT[s]);
        snprintf(why, sizeof why, "lost %.2f dB, not %.1f: wrong number of poles",
                 a4 - a8, WANT[s]);
        ok(fabs((a4 - a8) - WANT[s]) <= TOL[s], what, why);
    }

    /* --- T1 / A11: FULLY OPEN IS STILL TRANSPARENT -----------------------
     *
     * The cascade correction tunes its stages ABOVE the stated corner, and at
     * the top of the knob there is no table left to tune into, so it clamps
     * (FILTER.md 2.2). This is the assertion that the clamp is harmless:
     * knob 127 must still be out of the way across the audio band. */
    {
        static const double HZ[3] = { 1000.0, 8000.0, 12500.0 };
        int bad = 0; double worst = 0;
        for (int s = 0; s < 3; s++)
            for (int h = 0; h < 3; h++) {
                double db = svf_gain(F_LP, 127, 0, SLOPE[s], HZ[h], 16000.0, 0);
                if (fabs(db) > fabs(worst)) worst = db;
                if (fabs(db) > 0.5) bad++;
            }
        snprintf(why, sizeof why,
                 "%+.2f dB below 12.5 kHz with the knob fully open", worst);
        printf("    fully open, worst deviation below 12.5 kHz: %+.3f dB\n", worst);
        ok(!bad, "a fully open lowpass is transparent at every slope", why);
    }
}

int main(void)
{
    test_soft_clip();
    test_bus();
    test_mix_buses();
    test_cables();
    test_comb_polarity();
    test_mod_envs();
    test_rack();
    test_delay();
    test_verb();
    test_verb_lfo_lock();
    test_verb_tap_sweep();
    test_verb_dc();
    test_verb_level();
    test_verb_match();
    test_meters();
    test_eq();
    test_rack_filter();
    test_saturator();
    test_env();
    test_slew();
    test_lfo();
    test_lfo_rate_change();
    test_mod_matrix();
    test_fx_does_not_modulate();
    test_matrix_reach();
    test_voice_dest_reach();
    test_mod_unroute_restores();
    test_mod_target_wrap();
    test_fx_label_matches_behaviour();
    test_fx_target_slots();
    test_voice_independence();
    test_delay_long();
    test_delay_spread();
    test_delay_spread_slew();
    test_delay_damp();
    test_delay_glide();
    test_env_curves();
    test_late_additions();
    test_fine();
    test_fine_moves_something();
    test_fine_global();
    test_detune_symmetry();
    test_voice_filter();

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "passed",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
