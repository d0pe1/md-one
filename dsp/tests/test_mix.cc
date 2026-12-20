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
/* The label sets, for the one assertion that asks whether a new source is
 * NAMED to a host as well as reachable on the knob. */
#include "../engine/fm1_enum.h"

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
 * ONE BOUND, and it is T5's own: peak-to-peak spread across the whole
 * DECAY range <= 1.0 dB, every room, no exemption.
 *
 * It used to read 3.0 dB for three rooms and 6.0 for HALL, written as "an
 * admission rather than a target". An admission that wide cannot see the
 * fault it was written for: the 8.5 dB HALL swing above would have needed
 * to shrink only to 5.9 to pass, and the 13 dB figure that started this
 * specification effort only to 2.9. A bound loose enough to pass the
 * defect is not a bound, it is a comment.
 *
 * HALL is the room that cannot reach 1.0 and the reason is structural, not
 * a tuning miss: its input gain is 2.7 times the other rooms' and the
 * compensation works by feeding MORE input at short decay, so HALL runs
 * out of headroom before it runs out of fault, and 1024 is as much
 * correction as it can take without clipping. See the measured table above
 * FM1_RV_DSTR. Closing it needs FM1_RV_GAIN[RV_G_HALL] lowered, which
 * moves HALL's level and is a separate change.
 *
 * Until that change is made this test FAILS in three rooms of four, and the
 * failures are the record: ROOM 1.2, PLATE 1.1, HALL 5.4, SHIMMER 0.8
 * against the spec's 1.0. ROOM and PLATE miss by two tenths; HALL misses by
 * four and a half decibels and is the only one with a mechanism behind it.
 * The bound does not move to meet any of them. */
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
        /* REVERB.md T5: "Peak-to-peak spread across the DECAY range
         * <= 1.0 dB for every room." No per-room exemption. */
        ok(hi - lo <= 1.0,
           "the room's wet level holds across the whole DECAY knob",
           "the level follows the decay -- FM1_RV_DCOMP's model or "
           "FM1_RV_DSTR's strength is wrong (REVERB.md 2.3, T5)");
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
 * TWO BOUNDS, and T5's third clause is the one that matters: "No room more
 * than 1.5 dB from any other room at the same DECAY -- switching rooms must
 * change the character, not the level."
 *
 * The MEANS are held to 1.0 dB. The spec's number for a room-to-room
 * difference is 1.5; this is kept at the tighter 1.0 because FM1_RV_OTRIM
 * already delivers it and a bound that is being met is not loosened to
 * match a ceiling.
 *
 * The WORST SINGLE DECAY SETTING is held to the spec's 1.5 dB. It used to
 * read 3.5, justified by the slack being HALL's own: HALL alone still
 * swings 5.4 dB across the knob (test_verb_level, and the measured table
 * above FM1_RV_DSTR says why -- it runs out of headroom before it runs out
 * of fault), so three rooms matched to HALL's MEAN cannot also match HALL
 * at its extremes. That is an accurate account of the mechanism and it is
 * not a reason to write 3.5 in the test: the spec says 1.5, the instrument
 * does 3.3 at DECAY 127 where HALL reads 0.8 against the other three at
 * -1.8, -2.1 and -2.5, and so this FAILS. Reverted it is 12.4. Closing it
 * is FM1_RV_DSTR[HALL]'s problem -- the same single fault as
 * test_verb_level's, seen from the other side -- and not this table's.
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
    /* REVERB.md T5: "No room more than 1.5 dB from any other room at the
     * same DECAY." HALL's own swing is why this does not yet hold. */
    ok(worst <= 1.5,
       "and stay within 1.5 dB of each other at every setting",
       "a room has drifted from HALL at one end of the DECAY knob -- "
       "check FM1_RV_DSTR before FM1_RV_OTRIM (REVERB.md T5)");
}

/* REVERB.md T6: THE LOOP MUST BE LINEAR, AND THE CLIPPING HIDES AS
 * COMPRESSION.
 *
 * Internal clipping in a reverb does not sound like distortion, because the
 * diffusers smear the clipped samples out into the tail. It sounds like a
 * compressor: the tail stops getting louder when the player plays harder,
 * and it dulls. "The reverb squashes when I play hard" is the report.
 *
 * The only practical way to see it is to ask the same question twenty
 * decibels quieter. A linear block answers the same in dB-RELATIVE terms --
 * drop the input 20 dB and the wet drops 20 dB -- and one that is railing
 * answers higher when driven quietly, because the quiet version has room to
 * ring and the loud one does not. dsp/host/verb_probe.cc's headroom() has
 * printed exactly this pair of numbers for some time; nothing asserted
 * them, which is how a 3.7 dB compression at long decay stayed in the
 * build. This is that measurement with a bound on it.
 *
 * DECAY 127 and DAMP 0, which T6 specifies and which is the worst case for
 * internal level: the longest loop gain, and nothing in the loop removing
 * anything.
 *
 * THREE BOUNDS, because the ends fail for different reasons. T6 states two
 * of them: -6 against -26 dBFS must come to 20.0 +- 0.3 dB, i.e. the two
 * input-relative figures must agree within 0.3, and a shortfall there is
 * the loop clipping; -26 against -46 must come to 20.0 +- 0.5, and a
 * shortfall THERE is the fixed-point floor, which wants more fractional
 * bits rather than less gain.
 *
 * The third is full scale against -20 dB -- headroom()'s own pair, held to
 * T6's clipping tolerance because it is T6's question asked six decibels
 * hotter. It is here because the spec's -6 dBFS is not where this reverb
 * clips: at -6 every room tracks to within 0.23 dB and the test is quiet,
 * and at full scale the PLATE reads 3.75 dB HOTTER when driven 20 dB down,
 * which is the compression the player hears. A test that only ever asks at
 * -6 dBFS cannot see a block that is clean at -6 and railing at 0, and an
 * instrument whose input is a bus that four voices share will be driven
 * there. If this bound is ever argued about, argue about THIS line and not
 * about the two above it.
 *
 * A 220 Hz tone rather than T6's saw, because that is what headroom() has
 * been measuring and because the comb tooth the tone sits on cancels in a
 * RATIO of two levels -- which is the whole measurement -- in a way it does
 * not cancel in test_verb_level's absolute figure. */
static double rv_wet_db(uint8_t room, uint8_t decay, uint8_t p2, double amp)
{
    static fm1::fx_rack_t r;
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    const long n = 44100L * 3, meas = 44100L * 2;
    double sq = 0.0;

    rv_room(&r, room, decay, p2);
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) in_l[i] = in_r[i] = 0;

    for (long i = 0; i < n; i++) {
        int32_t ol = 0, orr = 0;
        uint8_t act[FM1_FX_CHANS];
        uint32_t nact;
        int32_t s = (int32_t)(32000.0 * amp
                              * sin(2.0 * M_PI * 220.0 * (double)i / 44100.0));
        in_l[0] += s; in_r[0] += s;
        nact = fx_rack_active(&r, act);
        fx_rack_sample(&r, r.cursor, act, nact, in_l, in_r, &ol, &orr);
        r.cursor = (r.cursor + 1u) & FM1_FX_LMASK;
        if (i < n - meas) continue;            /* let the tank fill */
        sq += (double)ol * (double)ol;
    }
    /* Against the input's OWN rms, so the figure is input-relative and a
     * linear block returns the same number at every drive. */
    return 20.0 * log10(sqrt(sq / (double)meas)
                        / (32000.0 * amp / 1.4142136) + 1e-9);
}

static void test_verb_linear(void)
{
    printf("\nreverb: the loop is linear, not a limiter (REVERB.md T6)\n");
    for (int k = 0; k < 4; k++) {
        /* Full scale, then T6's own three. 0.5 of full scale is -6 dBFS
         * and each step down from there is a further 20 dB. */
        double d0  = rv_wet_db(rv_rooms[k].knob, 127, 0, 1.0);
        double d20 = rv_wet_db(rv_rooms[k].knob, 127, 0, 0.1);
        double d6  = rv_wet_db(rv_rooms[k].knob, 127, 0, 0.5);
        double d26 = rv_wet_db(rv_rooms[k].knob, 127, 0, 0.05);
        double d46 = rv_wet_db(rv_rooms[k].knob, 127, 0, 0.005);

        printf("    %-8s  0 %6.1f  -6 %6.1f  -26 %6.1f  -46 %6.1f   "
               "hot %+5.2f  top %+5.2f  bottom %+5.2f\n",
               rv_rooms[k].n, d0, d6, d26, d46,
               d0 - d20, d6 - d26, d26 - d46);
        ok(fabs(d0 - d20) <= 0.3,
           "the wet tracks the input 1:1 driven to full scale",
           "the loop compresses -- something in it is limiting, and the "
           "diffusers are smearing it so it reads as squash rather than "
           "as distortion (REVERB.md T6)");
        ok(fabs(d6 - d26) <= 0.3,
           "and tracks it at T6's own -6 against -26 dBFS",
           "the loop compresses at the level T6 names, which is six "
           "decibels below where it first bites (REVERB.md T6)");
        /* A shortfall at the BOTTOM is the fixed-point floor rather than
         * clipping, and wants more fractional bits in the loop rather
         * than less gain. Different fault, so a separate bound. */
        ok(fabs(d26 - d46) <= 0.5,
           "and still tracks it another 20 dB down",
           "the tail is running out of fractional bits, not out of "
           "headroom -- the loop needs more of them (REVERB.md T6)");
    }
}

/* REVERB.md T7: THE DELAY LENGTHS MUST BE PAIRWISE COPRIME.
 *
 * A line of length L rings at every multiple of fs/L. Two lines sharing a
 * factor g share every mode at a multiple of fs/g, and those shared modes
 * get two lines' worth of gain on every lap while everything around them
 * gets one. They outlive the rest of the tail, and a handful of them at
 * related frequencies is a PITCH. "It's got a ring", "it sounds metallic",
 * "there's a note in the reverb".
 *
 * The spec calls this "three lines of code, catches the entire class of
 * fault in 2.1, and the only test here that cannot give a soft answer", and
 * says to fail the build if it does not hold. Every length in FX_RV_L is
 * currently prime, so 2.1 is satisfied and this passes -- which is the
 * point. It is a regression guard, and 5.9 names exactly where it earns its
 * keep: "the next room added by hand is where it breaks". Halving an
 * existing table to get a second one is the specific way it breaks, because
 * half of 2113 is 1056.5 and the nearest integer is composite.
 *
 * FX_RV_TAP2 is in the set because del2 is read at its TAP, not at its
 * length -- the tap is the delay the loop actually sees (5.6 computes the
 * round trip from it), so the tap is the number whose modes matter. */
static uint32_t rv_gcd(uint32_t a, uint32_t b)
{
    while (b) { uint32_t t = a % b; a = b; b = t; }
    return a;
}

static void test_verb_coprime(void)
{
    static const char *LN[FM1_RV_NLINE + 1] = {
        "ap1", "ap2", "ap3", "ap4", "d1a", "d1b",
        "del1", "d2a", "d2b", "del2", "tap2"
    };
    static const char *GN[3] = { "HALL", "PLATE", "ROOM" };
    const uint32_t N = FM1_RV_NLINE + 1u;

    printf("\nreverb: every pair of delay lengths is coprime "
           "(REVERB.md T7)\n");
    for (uint32_t g = 0; g < 3u; g++) {
        uint32_t len[FM1_RV_NLINE + 1], worst = 1, wi = 0, wj = 0;
        uint32_t i, j;

        for (i = 0; i < FM1_RV_NLINE; i++) len[i] = fm1::FX_RV_L[g][i];
        len[FM1_RV_NLINE] = fm1::FX_RV_TAP2[g];

        for (i = 0; i < N; i++)
            for (j = i + 1u; j < N; j++) {
                uint32_t d = rv_gcd(len[i], len[j]);
                if (d > worst) { worst = d; wi = i; wj = j; }
            }

        if (worst == 1u)
            printf("    %-5s worst gcd over all %u pairs: 1\n",
                   GN[g], N * (N - 1u) / 2u);
        else
            printf("    %-5s gcd(%s=%u, %s=%u) = %u\n", GN[g],
                   LN[wi], len[wi], LN[wj], len[wj], worst);
        ok(worst == 1u,
           "the geometry's lines share no common factor",
           "two lines share a factor -- their mode combs line up and those "
           "modes get two lines' worth of gain every lap, which is the note "
           "in the tail (REVERB.md 2.1, T7)");
    }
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
 * Integer only, deliberately: it is the same arithmetic fx_rv1 does.
 * rv_gcd is the one above test_verb_coprime -- the same question about two
 * periods, asked of the LFO increments instead of the delay lengths. */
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
     * filter easing through BANDPASS on the way would be audible nonsense.
     *
     * ONE BLOCK, not zero. The apply happens in the audio interrupt now
     * (Drone::DrainPending) instead of under its feet -- see the PENDING
     * APPLIES comment in fm1_drone.h -- so the step is taken at the next
     * block boundary. What is asserted is unchanged and is the thing that
     * matters: ONE step, straight onto the target, with no value in between
     * ever in force. */
    d.SetParam(0, P_F1_TYPE, F_NOTCH);
    ok(d.CurrentParam(0, P_F1_TYPE) != F_NOTCH,
       "an enum is not applied by the main loop at all",
       "SetParam wrote filter state the audio interrupt could be reading");
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
    d.Render(buf, FM1_BLOCK);
    ok(d.CurrentParam(0, P_F1_TYPE) == F_NOTCH,
       "an enum lands in one block, without being slewed",
       "a mode change was slewed, or took more than one block");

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

/* --- SLEW: the ss&h ramp, as a fraction of the cycle -----------------------
 *
 * The claims, in the order they are worth making:
 *
 *   1. SLEW 0 is LFO_SH. Not "sounds like": the same integers, block for
 *      block, off the same generator.
 *   2. SLEW 127 is what LFO_SMOOTH was before this control existed. Also
 *      bit for bit, against the old expression written out below.
 *   3. SLEW DOES NOT TOUCH LFO_SH. A patch stored with S&H sounds the same
 *      at every setting of a control it never knew about.
 *   4. THE SHAPE IS INVARIANT UNDER RATE. This is the whole argument for
 *      the unit: the same slew at 0.11 Hz and at 2.2 Hz holds for the same
 *      FRACTION of its cycle, where a slew in milliseconds would smear the
 *      fast one and vanish on the slow one.
 *   5. THE TAPER IS FINE WHERE IT MATTERS. Counted, not asserted in prose.
 */

/* The LFO_SMOOTH arm EXACTLY as it stood before SLEW, and the tail of
 * fm1_lfo_block with it (BI polarity, the >> 7 amount scaling). Reading the
 * state out of the struct is what makes this a comparison against the old
 * ARITHMETIC rather than against a second simulation of the whole LFO. */
static int32_t lfo_old_smooth(const fm1_lfo_t *l)
{
    int32_t frac  = (int32_t)(l->phase >> 16);
    int32_t delta = (int32_t)l->nxt - (int32_t)l->cur;
    int32_t v = (int32_t)l->cur + (((delta >> 1) * (frac >> 1)) >> 14);
    if (v > Q15_ONE) v = Q15_ONE;
    if (v < Q15_MIN) v = Q15_MIN;
    return (v * (int32_t)l->amount) >> 7;
}

/* The leading HOLD of one whole cycle, as a count of blocks and as a count
 * of the blocks in that cycle. Steps to a wrap first so the cycle measured
 * is a complete one. */
static void lfo_hold_fraction(uint8_t rate, uint8_t slew, uint32_t seed,
                              int *hold, int *total)
{
    fm1_lfo_t l;
    uint32_t before;
    int32_t  first, v;
    int      n = 0, h = 0, counting = 0;

    fm1_lfo_init(&l, seed);
    fm1_lfo_set_mode(&l, LFO_SMOOTH);
    fm1_lfo_set_amount(&l, 127);
    fm1_lfo_set_rate(&l, rate);
    fm1_lfo_set_slew(&l, slew);

    first = 0;
    for (int i = 0; i < 400000; i++) {
        before = l.phase;
        v = fm1_lfo_block(&l);
        if (l.phase < before) {             /* a cycle boundary */
            if (counting) break;
            counting = 1;
            first = v;
            n = 1; h = 1;
            continue;
        }
        if (!counting) continue;
        n++;
        if (h == n - 1 && v == first) h++;  /* still in the leading run */
    }
    *hold = h;
    *total = n;
}

static void test_lfo_slew(void)
{
    printf("\nLFO SLEW -- the ramp as a fraction of the cycle\n");

    static fm1_lfo_t a, b;
    int i;

    /* 1. SLEW 0 IS LFO_SH, BIT FOR BIT.
     *
     * Same seed, same rate, and the random draw happens at the cycle wrap
     * in every mode -- so the two generators stay in lockstep and any
     * difference in the output is a difference in the SHAPE. */
    {
        int same = 1;
        fm1_lfo_init(&a, 0xA5A5u);
        fm1_lfo_init(&b, 0xA5A5u);
        fm1_lfo_set_mode(&a, LFO_SH);
        fm1_lfo_set_mode(&b, LFO_SMOOTH);
        fm1_lfo_set_slew(&b, 0);
        fm1_lfo_set_amount(&a, 127);
        fm1_lfo_set_amount(&b, 127);
        fm1_lfo_set_rate(&a, 70);
        fm1_lfo_set_rate(&b, 70);
        for (i = 0; i < 40000; i++)
            if (fm1_lfo_block(&a) != fm1_lfo_block(&b)) { same = 0; break; }
        ok(same, "SLEW 0 is S&H, block for block",
           "the bottom of the knob is not the hard step it claims to be");
    }

    /* 2. SLEW 127 IS THE OLD LFO_SMOOTH, BIT FOR BIT. */
    {
        int same = 1;
        fm1_lfo_init(&a, 0x1234u);
        fm1_lfo_set_mode(&a, LFO_SMOOTH);
        fm1_lfo_set_amount(&a, 127);
        fm1_lfo_set_rate(&a, 70);
        fm1_lfo_set_slew(&a, 127);
        for (i = 0; i < 40000; i++) {
            int32_t got = fm1_lfo_block(&a);
            if (got != lfo_old_smooth(&a)) { same = 0; break; }
        }
        printf("    at SLEW 127: slew_at %u, gain %u\n",
               (unsigned)a.slew_at, (unsigned)a.slew_g);
        ok(same && a.slew_at == 0u && a.slew_g == 1u,
           "SLEW 127 is the LFO_SMOOTH that shipped, block for block",
           "the top of the knob is not today's SMOOTH");
    }

    /* 3. SLEW DOES NOT REACH LFO_SH. */
    {
        int same = 1;
        fm1_lfo_init(&a, 0x77u);
        fm1_lfo_init(&b, 0x77u);
        fm1_lfo_set_mode(&a, LFO_SH);
        fm1_lfo_set_mode(&b, LFO_SH);
        fm1_lfo_set_amount(&a, 127);
        fm1_lfo_set_amount(&b, 127);
        fm1_lfo_set_rate(&a, 70);
        fm1_lfo_set_rate(&b, 70);
        fm1_lfo_set_slew(&a, 0);
        fm1_lfo_set_slew(&b, 127);
        for (i = 0; i < 20000; i++)
            if (fm1_lfo_block(&a) != fm1_lfo_block(&b)) { same = 0; break; }
        ok(same, "S&H is a hard step at every SLEW setting",
           "a patch saved with S&H changed character");
    }

    /* 4. THE SHAPE IS INVARIANT UNDER RATE.
     *
     * Rate 40 is 0.11 Hz (a nine-second cycle, about 1570 blocks) and rate
     * 90 is 2.2 Hz (79 blocks) -- a factor of twenty. A slew in
     * MILLISECONDS would hold for 95% of the slow cycle and 0% of the fast
     * one; as a fraction of the cycle both hold for the same share of it,
     * to within the one block the faster cycle can resolve. */
    {
        int h1, n1, h2, n2, p1, p2;
        lfo_hold_fraction(40, 64, 0xBEEFu, &h1, &n1);
        lfo_hold_fraction(90, 64, 0xBEEFu, &h2, &n2);
        p1 = h1 * 1000 / n1;
        p2 = h2 * 1000 / n2;
        printf("    SLEW 64 (25.4%% of a cycle): held %d/%d = %d.%d%% at "
               "0.11 Hz, %d/%d = %d.%d%% at 2.2 Hz\n",
               h1, n1, p1 / 10, p1 % 10, h2, n2, p2 / 10, p2 % 10);
        ok(p1 > 710 && p1 < 780 && p2 > 710 && p2 < 780,
           "the same SLEW holds the same FRACTION at both rates",
           "the ramp is a time, not a fraction: it changes with the rate");
    }

    /* 5. AND IT IS MONOTONIC: more slew, less hold. */
    {
        static const uint8_t V[] = { 0, 32, 64, 96, 127 };
        int mono = 1, prev = 1 << 20;
        for (i = 0; i < (int)(sizeof V); i++) {
            int h, n;
            lfo_hold_fraction(40, V[i], 0xBEEFu, &h, &n);
            printf("    SLEW %3u -> held %4d of %4d blocks\n",
                   (unsigned)V[i], h, n);
            if (h >= prev) mono = 0;
            prev = h;
        }
        ok(mono, "every step of the knob shortens the hold",
           "the taper is not monotonic");
    }

    /* 6. THE TAPER, COUNTED.
     *
     * The square law's whole justification is where its resolution goes, so
     * the numbers are printed and the two that matter are asserted. A
     * linear 0..127 would put 13 positions below 10% and 8 between 2% and
     * 8%; this puts 41 and 18.
     *
     * And the bottom step is not wasted: 0.0062% of a cycle is one block
     * and a sixteenth of the table's slowest rate (0.01 Hz, 17227 blocks),
     * which is the finest ramp a BLOCK-rate LFO can express at all. */
    {
        int below10 = 0, in2to8 = 0, distinct = 1, monotonic = 1;
        uint32_t prev = 0;
        for (i = 0; i <= 127; i++) {
            uint32_t mp = FM1_LFO_SLEW_MPCT(i);     /* thousandths of a % */
            if (mp < 10000u) below10++;
            if (mp >= 2000u && mp <= 8000u) in2to8++;
            if (i && FM1_LFO_SLEW_SPAN(i) == prev) distinct = 0;
            if (i && FM1_LFO_SLEW_SPAN(i) < prev)  monotonic = 0;
            prev = FM1_LFO_SLEW_SPAN(i);
        }
        printf("    the first ten positions: ");
        for (i = 0; i <= 9; i++) {
            uint32_t mp = FM1_LFO_SLEW_MPCT(i);
            printf("%u.%03u%% ", mp / 1000u, mp % 1000u);
        }
        printf("\n    positions below 10%%: %d (linear would give 13); "
               "between 2%% and 8%%: %d (linear: 8)\n", below10, in2to8);
        ok(below10 == 41 && in2to8 == 18,
           "the taper spends 41 of 128 positions under 10% of the cycle",
           "the resolution is not where the music is");
        ok(distinct && monotonic && FM1_LFO_SLEW_SPAN(127) == 65536u
               && FM1_LFO_SLEW_SPAN(1) == 4u,
           "128 distinct spans, rising, 4 .. 65536 in Q16",
           "two knob positions are the same slew, or the ends are wrong");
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
/* --- A BYPASSED FILTER IS NOT GIVEN COEFFICIENTS -------------------------
 *
 * The per-block gate used to ask only whether the matrix row was ROUTED. A
 * row aimed at the cutoff of a filter set to F_OFF therefore re-solved
 * coefficients every block for a filter that renders nothing.
 *
 * Two halves, and the second is the one that matters: skipping the work is
 * easy, and skipping it in a way the player cannot recover from is the trap
 * test_mod_unroute_restores below exists to catch. So the modulation must be
 * back on the FIRST block after the filter is switched on, not the next time
 * the knob happens to move. */
static void test_bypassed_filter_no_coeffs(void)
{
    fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int32_t first;
    int moved_off = 0, moved_on = 0, b;

    printf("\na bypassed filter gets no coefficients\n");

    /* F1 OFF, and a full-depth LFO aimed straight at its cutoff. */
    voice_dest_scene(d);
    d.SetParam(0, P_F1_TYPE, F_OFF);
    mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_F1CUT), MC_LIN, 127);
    d.SnapParams();

    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
    d.Render(buf, FM1_BLOCK);
    first = d.VoiceState(0).f[0].cut_p;

    for (b = 0; b < 240; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        if (d.VoiceState(0).f[0].cut_p != first) moved_off = 1;
    }
    printf("    F1 OFF, LFO full depth on F1CUT: cut_p %s over 240 blocks\n",
           moved_off ? "MOVED" : "never moved");
    ok(!moved_off,
       "a filter in bypass is never given a cutoff",
       "the matrix re-solves coefficients for a filter that does not run");

    /* Now switch it on. The very next block must pick the modulation up. */
    d.SetParam(0, P_F1_TYPE, F_LP);
    d.SnapParams();
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
    d.Render(buf, FM1_BLOCK);
    first = d.VoiceState(0).f[0].cut_p;
    for (b = 0; b < 240; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        if (d.VoiceState(0).f[0].cut_p != first) moved_on = 1;
    }
    printf("    F1 switched to LP:               cut_p %s\n",
           moved_on ? "moves again" : "STILL STUCK");
    ok(moved_on,
       "switching the filter on hands the modulation straight back",
       "the skip latches: a bypassed filter stays deaf after it is enabled");
}

/* --- INIT MUST PUT THE TABLE'S LFO DEFAULTS IN FORCE, NOT JUST RECORD THEM
 *
 * Init fills g_[] from FM1_GDEF and then calls fm1_lfo_init, which resets
 * every LFO to ITS OWN defaults. For almost every global the two agree, so
 * the gap was invisible -- except LFO3, whose MODE the table defaults to
 * SMOOTH while fm1_lfo_init leaves it on SINE. A fresh boot ran SINE while
 * the screen, the patch dump and every host read SMOOTH.
 *
 * The knob could not fix it either: ApplyGlobal short-circuits when g_[param]
 * already holds the value, so selecting SMOOTH did nothing at all.
 *
 * Which is why this compares BEHAVIOUR rather than reading g_[] -- g_[] is
 * the thing that was lying. The reference engine is forced through another
 * mode and back, the only route past the short-circuit, so it genuinely
 * holds what the table asks for. */
static void test_init_lfo_in_force(void)
{
    static int16_t buf[FM1_BLOCK * 2];

    printf("\nInit puts the table's LFO defaults in force\n");

    for (uint8_t n = 0; n < FM1_LFOS; n++) {
        fm1::Drone a, b;
        fm1_gidx_t m    = (fm1_gidx_t)G_LFO(n, G_LFO_MODE);
        uint8_t    want = FM1_GDEF[m].def;
        uint8_t    away = (uint8_t)(want == 0u ? 1u : 0u);
        int        same = 1, k;

        /* AMOUNT first, on both, because it defaults to ZERO -- without it
         * LfoValue is 0 whatever the wave and this test compares nothing.
         * It did, until the red run caught it. */
        a.Init();                       /* as the instrument boots */
        a.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_AMT), 127);
        a.SnapParams();

        b.Init();                       /* the same, but actually applied */
        b.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_AMT), 127);
        b.SetGlobal(m, away);
        b.SnapParams();
        b.SetGlobal(m, want);
        b.SnapParams();

        for (k = 0; k < 64 && same; k++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            a.Render(buf, FM1_BLOCK);
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            b.Render(buf, FM1_BLOCK);
            if (a.LfoValue(n) != b.LfoValue(n)) same = 0;
        }

        printf("    LFO%u default MODE %u: %s\n", (unsigned)(n + 1u),
               (unsigned)want, same ? "in force" : "RECORDED BUT NOT IN FORCE");
        ok(same, "Init puts the table's LFO mode in force",
           "g_[] claims a mode the engine does not hold, and the knob cannot fix it");
    }
}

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

    /* AND ONE PAST THE WRAP STILL ROUTES. The global GAIN, which WAS the
     * last target in the map and is now a hundred and forty down it -- the
     * modulator categories were appended above it. It is kept as the probe
     * rather than chased up to MT_NTARGET - 1 because what this test is
     * about is the WRAP, which begins at 128 and never ends, and because
     * the probe has to be something this scene can hear: the top of the map
     * is now VCA3 RELEASE, and a latched drone never releases. Every one of
     * the sixty-three above is swept in test_modulator_targets. */
    {
        int32_t quiet, loud;
        const int probe = MT_GBASE + MT_GLO_GAIN;

        voice_dest_scene(d);
        d.SetGlobal(G_GAIN, 0);
        d.SnapParams();
        quiet = mean_peak_of(d, buf, 30);

        voice_dest_scene(d);
        d.SetGlobal(G_GAIN, 0);
        mod_slot(d, 0, MD_SRC_LFO1, probe, MC_LIN, 127);
        d.SnapParams();
        loud = mean_peak_of(d, buf, 30);

        printf("    target %d (GAIN, past the wrap) at GAIN 0: unrouted peak "
               "%ld, LFO1 -> it %ld\n", probe, (long)quiet, (long)loud);
        ok(probe >= 128 && loud > quiet,
           "a target past the wrap still reaches what it names",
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
       fm1::Drone::HasFineGlobal(G_FX(3, G_FX_P(2))),
       "an effect's first type parameter carries a fraction",
       "it does not -- slot 0 is MIX, so the fine one is slot 1");
    /* NOT the second. Both its consumers take the byte: fx_lphp_set_res is
     * handed `v`, and the delay's feedback is p2 * 122 / 127 off the byte.
     * It was listed here, which is the rule above HasFine broken a third
     * time -- a SHIFT gesture that moves nothing. */
    ok(!fm1::Drone::HasFineGlobal(G_FX(0, G_FX_P(3))) &&
       !fm1::Drone::HasFineGlobal(G_FX(3, G_FX_P(3))),
       "but the second does NOT -- both its setters take the byte",
       "SHIFT is offered on a control with no sub-step to reach");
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


/* --- what an ENUM may do between two values: nothing ----------------------
 *
 * A control with whole positions must reach its new one in ONE step. Walking
 * it is not a smooth transition, it is a tour of every wrong answer between
 * here and there, taken while the instrument is sounding.
 *
 * The patchbay is where this was lost. FM1_GDEF declares every G_FX_P slot
 * K_NUM, because a slot's meaning depends on the channel's TYPE, and the
 * smoothing predicate read that declaration and believed it. The real kinds
 * are in FM1_FX_PKIND and nothing consulted them, so REVERB ROOM, LP SLOPE,
 * DELAY SPREAD and CRUSH BITS were all slewed.
 *
 * ASSERTED ON THE DERIVED STATE, not on the knob. The knob's accumulator is
 * allowed to do whatever it likes; what must not happen is the reverb's
 * geometry, the cascade's pole count, the delay's tap ratio or the
 * quantiser's step visiting a value nobody asked for. A test written against
 * the knob would have passed throughout.
 */
static int walk_probe(uint8_t type, uint8_t slot, uint8_t from, uint8_t to,
                      int tag, int *first_step)
{
    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int prev, extra = 0;

    d.Init();
    d.SetGate(0, 1);
    d.NoteOn(0, 45);
    d.SetGlobal(G_FX(0, G_FX_TYPE), type);
    d.SetGlobal(G_FX(0, G_FX_P1 + slot), from);
    d.SnapParams();

#define WP_READ (tag == 0 ? (int)d.FxChan(0).rv_geo :                        \
                 tag == 1 ? (int)d.FxChan(0).poles  :                        \
                 tag == 2 ? (int)d.FxChan(0).d_rmul : (int)d.FxChan(0).cr_step)

    prev = WP_READ;
    d.SetGlobal(G_FX(0, G_FX_P1 + slot), to);
    /* ONE WRITE AND ONE BLOCK. The write raises a bit and nothing more --
     * re-pointing a reverb's geometry from the main loop is the race the
     * PENDING APPLIES comment in fm1_drone.h describes -- and the audio
     * interrupt lands it at the top of the next block. The question here is
     * unchanged: did ONE step put the derived state exactly on target. */
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
    d.Render(buf, FM1_BLOCK);
    *first_step = WP_READ;              /* where ONE write put it */

    /* And nothing may move afterwards: a change that lands and then keeps
     * going is the same walk with a head start. */
    for (int b = 0; b < 120; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        if (WP_READ != *first_step) extra++;
    }
    (void)prev;
#undef WP_READ
    return extra;
}

static void test_fx_enum_slots_do_not_walk(void)
{
    struct { const char *name; uint8_t type, slot, from, to; int tag;
             const char *state; } C[] = {
        { "REVERB ROOM",  FX_VERB,  1, 0,   127, 0, "rv_geo"  },
        { "REVERB ROOM",  FX_VERB,  1, 127, 0,   0, "rv_geo"  },
        { "LP SLOPE",     FX_LP,    3, 0,   127, 1, "poles"   },
        { "DELAY SPREAD", FX_DELAY, 4, 0,   127, 2, "d_rmul"  },
        { "CRUSH BITS",   FX_CRUSH, 2, 127, 0,   3, "cr_step" },
    };

    printf("\nan enum-valued FX slot lands in one step\n");

    for (unsigned i = 0; i < sizeof C / sizeof C[0]; i++) {
        int landed = 0;
        int extra = walk_probe(C[i].type, C[i].slot, C[i].from, C[i].to,
                               C[i].tag, &landed);
        int want;
        {   /* What the slot's own setter gives for the target, reached
             * directly -- the one value the walk is allowed to visit. */
            static fm1::fx_chan_t q;
            fm1::fx_chan_init(&q);
            fm1::fx_chan_set_type(&q, C[i].type);
            fm1::fx_chan_set_slot_q8(&q, C[i].slot, (int32_t)C[i].to << 8);
            want = C[i].tag == 0 ? (int)q.rv_geo :
                   C[i].tag == 1 ? (int)q.poles  :
                   C[i].tag == 2 ? (int)q.d_rmul : (int)q.cr_step;
        }
        printf("    %-13s %3u -> %-3u  %s %d after one write, %d later move%s\n",
               C[i].name, C[i].from, C[i].to, C[i].state, landed, extra,
               extra == 1 ? "" : "s");
        ok(landed == want,
           "one write puts the derived state exactly on target",
           "it landed somewhere between, so the enum is being slewed");
        ok(extra == 0, "    and nothing moves it afterwards",
           "the accumulator is still walking it block by block");
    }
}


/* --- a trigger and a polarity are switches, not levels --------------------
 *
 * K_ENTRIG and K_LFOPOL were missing from the smoothing predicate's kind
 * list, so twelve globals -- four LFO TRIGs, four LFO POLs, four envelope
 * TRIGs -- were slewed. Moving an envelope's trigger from FREE to V3 spent
 * 45 ms following V1 and then V2, and an LFO going BI -> NEG inverted twice
 * on the way through POS.
 */
static void test_trigger_enums_land(void)
{
    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    printf("\na trigger and a polarity land in one step\n");

    d.Init();
    d.SnapParams();

    /* ONE WRITE AND ONE BLOCK, as test_slew and walk_probe: the apply is
     * the audio interrupt's job now (fm1_drone.h, PENDING APPLIES), and
     * what is under test is that the step is SINGLE, not that it is
     * instantaneous. A value that passed through V1 and V2 on the way would
     * still be caught, because it would be caught on the block it was in. */
#define TEL_BLOCK() do { \
        for (uint32_t i_ = 0; i_ < FM1_BLOCK * 2u; i_++) buf[i_] = 0; \
        d.Render(buf, FM1_BLOCK); \
    } while (0)

    d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_V3);
    TEL_BLOCK();
    ok(d.CurrentGlobal(G_EN(0, G_EN_TRIG)) == ENT_V3,
       "an envelope's TRIG reaches V3 without passing V1 and V2",
       "it was slewed through the voices in between");

    d.SetGlobal(G_LFO(0, G_LFO_POL), LFP_NEG);
    TEL_BLOCK();
    ok(d.CurrentGlobal(G_LFO(0, G_LFO_POL)) == LFP_NEG,
       "and an LFO's POL reaches NEG without inverting through POS",
       "it was slewed");

    d.SetGlobal(G_LFO(2, G_LFO_TRIG), ENT_V3);
    TEL_BLOCK();
    ok(d.CurrentGlobal(G_LFO(2, G_LFO_TRIG)) == ENT_V3,
       "and an LFO's TRIG likewise", "it was slewed");
#undef TEL_BLOCK

    /* And they stay put: a value that lands and then drifts is the same
     * walk with a head start. */
    {
        int moved = 0;
        for (int b = 0; b < 80; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            if (d.CurrentGlobal(G_EN(0, G_EN_TRIG)) != ENT_V3 ||
                d.CurrentGlobal(G_LFO(0, G_LFO_POL)) != LFP_NEG) moved = 1;
        }
        ok(!moved, "    and none of them moves again afterwards",
           "an accumulator is still walking toward them");
    }
}


/* --- a 7-bit CC must not destroy a fine edit ------------------------------
 *
 * SetParam stored `value << 8`, which is a coarse byte and a ZERO fraction,
 * and its early-return compared the FULL Q8 target. So a CC carrying the
 * value already in force did not look unchanged -- it fell through and wiped
 * the sub-step the player had dialled in with SHIFT. A DAW re-emitting its
 * state on transport start, or a flat automation lane, erased every fine
 * edit in the patch and nothing reported it.
 */
static void test_cc_keeps_the_fraction(void)
{
    static fm1::Drone d;

    printf("\na MIDI CC does not erase a fine edit\n");

    d.Init();
    d.SetParam(0, P_TIMBRE, 64);
    d.SetFine(0, P_TIMBRE, 200);
    d.SnapParams();

    /* The identical coarse value, exactly as a transport-start resend. */
    d.SetParam(0, P_TIMBRE, 64);
    printf("    TIMBRE 64 + 200/256, CC 64 re-sent -> %u + %u/256\n",
           d.GetParam(0, P_TIMBRE), d.GetFine(0, P_TIMBRE));
    ok(d.GetFine(0, P_TIMBRE) == 200,
       "a re-sent identical CC is a true no-op",
       "it wiped the fraction the player set with SHIFT");

    /* And a genuine move keeps it: the coarse gesture and the fine one are
     * independent controls, so a controller sweep must not quantise the
     * player's offset away. */
    d.SetParam(0, P_TIMBRE, 70);
    ok(d.GetParam(0, P_TIMBRE) == 70 && d.GetFine(0, P_TIMBRE) == 200,
       "and a real CC change moves the byte, not the fraction",
       "the fraction was discarded on a genuine move");

    /* Clamped at the top rather than wrapping past max. */
    d.SetParam(0, P_TIMBRE, 127);
    ok(d.GetParam(0, P_TIMBRE) == 127 && d.GetFine(0, P_TIMBRE) == 0,
       "and max plus a fraction clamps to max",
       "it ran past the top of the range");

    /* THE SAME ON A GLOBAL, which reaches the same CCs. */
    d.SetGlobal(G_FX(0, G_FX_TYPE), FX_LP);
    d.SetGlobal(G_FX(0, G_FX_P(2)), 80);
    d.NudgeGlobal(G_FX(0, G_FX_P(2)), 120, 0);     /* a fine edit */
    {
        uint8_t frac = d.GetFineGlobal(G_FX(0, G_FX_P(2)));
        d.SetGlobal(G_FX(0, G_FX_P(2)), 80);
        printf("    FX cutoff 80 + %u/256, CC 80 re-sent -> %u + %u/256\n",
               frac, d.GetGlobal(G_FX(0, G_FX_P(2))),
               d.GetFineGlobal(G_FX(0, G_FX_P(2))));
        ok(frac != 0 && d.GetFineGlobal(G_FX(0, G_FX_P(2))) == frac,
           "a global's fraction survives a re-sent CC too",
           "the global half still wipes it");
    }
}


/* --- HasFineGlobal is bounded above as well as below ----------------------
 *
 * It ended at `if (param >= G_LFO_BASE)` and applied the LFO's eight-wide
 * stride to every global above it. Thirty-four claimed a fraction; most were
 * enums or byte-only levels reached by that stride landing on them.
 */
static void test_fine_global_bounds(void)
{
    int claimed = 0;

    printf("\nfine resolution is claimed only where it is read\n");

    for (fm1_gidx_t p = 0; p < NGPARAM; p++)
        if (fm1::Drone::HasFineGlobal(p)) claimed++;
    printf("    %d of %d globals claim a fraction\n", claimed, (int)NGPARAM);

    ok(!fm1::Drone::HasFineGlobal(G_EN(0, G_EN_LOOP)) &&
       !fm1::Drone::HasFineGlobal(G_EN(1, G_EN_RCRV)) &&
       !fm1::Drone::HasFineGlobal(G_EN(2, G_EN_TRIG)),
       "an envelope's switches and curves do not",
       "the LFO stride is still running past its block");
    ok(!fm1::Drone::HasFineGlobal(G_MIX(2, G_MIX_LEVEL)) &&
       !fm1::Drone::HasFineGlobal(G_MD(0, G_MD_SRC)) &&
       !fm1::Drone::HasFineGlobal(G_MD(16, G_MD_SRC)) &&
       !fm1::Drone::HasFineGlobal(G_GAIN),
       "nor a mix bus, a matrix SOURCE or OUT GAIN",
       "a fraction is offered where only a byte is read");

    /* The four envelope TIMES do, because ApplyGlobal pushes them through
     * fm1_env_set_*_q8 from the accumulator -- and fifteen of the sixteen
     * were NOT offered it before, which is the same bound being wrong in
     * the other direction. */
    ok(fm1::Drone::HasFineGlobal(G_EN(0, G_EN_ATK)) &&
       fm1::Drone::HasFineGlobal(G_EN(3, G_EN_HOLD)) &&
       fm1::Drone::HasFineGlobal(G_EN(2, G_EN_DEC)) &&
       fm1::Drone::HasFineGlobal(G_EN(1, G_EN_REL)),
       "but a modulation envelope's four times do",
       "the engine reads their accumulator and SHIFT cannot reach it");
    ok(!fm1::Drone::HasFineGlobal(G_EN(0, G_EN_SUS)),
       "    and SUSTAIN, a level, does not", "offered where it does nothing");

    /* And it MOVES something, the rule this list keeps breaking. */
    {
        fm1_env_t a, b;
        fm1_env_init(&a); fm1_env_init(&b);
        fm1_env_set_decay_q8(&a, 40 << 8);
        fm1_env_set_decay_q8(&b, (40 << 8) + 128);
        ok(a.a_decay != b.a_decay,
           "    half a step of a mod envelope's DECAY changes the rate",
           "the fraction reaches nothing");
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

/* --- AN ENVELOPE ON A CUTOFF HAS TO MOVE THE CUTOFF ----------------------
 *
 * The gesture off the panel: EN1 from the modulators, TRIG set to V1, a row
 * with SOURCE EN1 and TARGET V1 F1CUT at full AMOUNT. Reported from the
 * device as "it doesn't want to move".
 *
 * test_mod_envs already built very nearly this scene and then asserted the
 * wrong end of it -- that the ENVELOPE was running -- which it was. Nothing
 * looked at the filter. test_matrix_reach proves a destination is REACHABLE
 * but samples it on ONE block, so a destination that is written and undone
 * within the same block reads as reached. What neither does is watch a
 * cutoff ACROSS blocks while a source climbs, which is the only way a
 * fight between the gate and its restore branch shows up.
 */
static void test_mod_env_moves_cutoff(void)
{
    fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int32_t first = 0, last = 0, lo = 0, hi = 0;
    int b;

    printf("\nan envelope source moves a filter cutoff over time\n");

    d.Init();
    d.SetParam(0, P_F1_TYPE, F_LP);
    d.SetParam(0, P_F1_CUT,  30);       /* low, so the sweep has room up */
    d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_V1);
    d.SetGlobal(G_EN(0, G_EN_ATK),  70);    /* slow enough to watch */
    d.SetGlobal(G_EN(0, G_EN_DEC),  90);
    d.SetGlobal(G_EN(0, G_EN_SUS), 127);
    mod_slot(d, 0, MD_SRC_EN1, mt_voice(0, MD_F1CUT), MC_LIN, 127);
    d.NoteOn(0, 45);
    d.SetGate(0, 1);
    d.SnapParams();

    for (b = 0; b < 48; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        last = d.VoiceState(0).f[0].cut_p;
        if (b == 0) { first = last; lo = hi = last; }
        if (last < lo) lo = last;
        if (last > hi) hi = last;
        if (b < 8 || (b % 8) == 0)
            printf("    block %2d  EN1 %6d   F1 cut_p %6ld\n",
                   b, (int)d.EnvValue(0), (long)last);
    }

    printf("    cut_p first %ld last %ld, span %ld\n",
           (long)first, (long)last, (long)(hi - lo));
    ok(d.EnvValue(0) > 20000, "EN1 triggered by V1 is running",
       "the envelope never started, so nothing downstream can move");
    ok(hi - lo > 256, "an envelope on F1CUT moves the cutoff",
       "the cutoff never moved: the matrix reaches it and something "
       "puts it straight back");


    /* THE LIVE GESTURE: the same patch reached from the panel instead of
     * from a patch load -- the voice is already droning and the row is
     * assigned under it, with no SnapParams to re-apply everything. */
    {
        fm1::Drone e;
        int32_t elo = 0, ehi = 0, now;
        e.Init();
        e.SetParam(0, P_F1_TYPE, F_LP);
        e.SetParam(0, P_F1_CUT,  30);
        e.NoteOn(0, 45);
        e.SetGate(0, 1);
        e.SnapParams();
        for (b = 0; b < 8; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            e.Render(buf, FM1_BLOCK);
        }
        /* now the player walks the matrix page */
        e.SetGlobal(G_EN(0, G_EN_TRIG), ENT_V1);
        e.SetGlobal(G_EN(0, G_EN_ATK),  70);
        e.SetGlobal(G_EN(0, G_EN_DEC),  90);
        e.SetGlobal(G_EN(0, G_EN_SUS), 127);
        mod_slot(e, 0, MD_SRC_EN1, mt_voice(0, MD_F1CUT), MC_LIN, 127);
        for (b = 0; b < 48; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            e.Render(buf, FM1_BLOCK);
            now = e.VoiceState(0).f[0].cut_p;
            if (b == 0) elo = ehi = now;
            if (now < elo) elo = now;
            if (now > ehi) ehi = now;
            if (b < 6 || (b % 8) == 0)
                printf("    live  block %2d  EN1 %6d  AMT acc %5d  "
                       "mod %6ld  cut_p %6ld\n",
                       b, (int)e.EnvValue(0),
                       (int)e.CurrentGlobal((fm1_gidx_t)G_MD(0, G_MD_AMT)),
                       (long)e.VoiceState(0).mod[MD_F1CUT], (long)now);
        }
        printf("    live span %ld\n", (long)(ehi - elo));
        ok(ehi - elo > 256, "assigned live from the panel, it still moves",
           "the cutoff is stuck when the row is plugged in under a "
           "sounding voice");
    }
}

/* --- A MODULATION ENVELOPE FOLLOWS THE NOTE, NOT THE GATE LEVEL ----------
 *
 * Reported from the device: EN1 with its trigger on V1 fires ONCE and never
 * again, while the voice's own VCA envelope retriggers on every note.
 *
 * The service loop compared a LEVEL -- `want != e->gate`, where want is the
 * voice's gate -- so it only ever saw a TRANSITION. In DRONE mode, which is
 * the default and the instrument's own idea of itself, a note latches and
 * the gate NEVER FALLS (fm1_env.h: "a note is a decision to sound, not a
 * gesture held down"); the engine never sees a note-off at all, because
 * DRONE and ANALOG differ only in what the firmware does with a key
 * release. So after the first note the inequality is never true again and
 * the modulation envelope is stuck wherever it settled. The VCA envelope
 * escapes because Drone::NoteOn calls fm1_env_gate(&d.env, 1)
 * UNCONDITIONALLY, and that forces stage = ENV_ATTACK whatever the gate.
 *
 * WHY NOTHING CAUGHT IT. Every existing modulation-envelope test drives the
 * voice in a way where the gate DOES fall, or plays exactly one note:
 * test_mod_envs gates V3 once and asserts the envelope merely started,
 * test_mod_env_moves_cutoff above plays one note, and the matrix tests use
 * LFO and DRIFT sources, which have no gate. A second note on a latched
 * voice -- the single most ordinary thing anyone does with this instrument
 * -- was not in any of them. SUSTAIN also has to be BELOW full for a
 * retrigger to be visible at all: fm1_env_gate restarts the attack from
 * wherever the level is, so at the shipped SUSTAIN 127 a restart is a step
 * of zero and even a correct engine shows nothing. That is the same blind
 * spot SetGate's comment already records for the voice envelope.
 */
static void test_mod_env_retrigger(void)
{
    static int16_t buf[FM1_BLOCK * 2];
    int b;

    printf("\na modulation envelope restarts on every note\n");

    /* --- DRONE: the engine simply never sees a note-off -------------- */
    {
        fm1::Drone d;
        int32_t settled, after, voice_before, voice_after;
        d.Init();
        d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_V1);
        d.SetGlobal(G_EN(0, G_EN_ATK), 40);
        d.SetGlobal(G_EN(0, G_EN_DEC), 60);
        /* SUSTAIN below full, or a restart is a step of zero and invisible. */
        d.SetGlobal(G_EN(0, G_EN_SUS), 20);
        d.SetParam(0, P_SUSTAIN, 20);
        /* AN ATTACK LONGER THAN A BLOCK, ~100 ms on the 0.4 ms .. 7 s
         * geometric sweep. The stage is now read one Render after the note
         * -- a note is queued and applied at a block boundary -- and at the
         * table default the attack is over inside those 5.8 ms, so the
         * envelope would read DECAY and the restart would be invisible. The
         * 70-block warm-up is 406 ms and still reaches SUSTAIN first. */
        d.SetParam(0, P_ATTACK, 52);
        d.SnapParams();

        d.NoteOn(0, 45);
        for (b = 0; b < 70; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        settled      = d.EnvValue(0);
        voice_before = d.EnvStage(0);

        /* THE GESTURE: a second note, with NO note-off between -- which is
         * exactly what DRONE mode delivers to the engine. */
        d.NoteOn(0, 50);
        /* ONE BLOCK BEFORE READING THE STAGE, because a note is queued now
         * and applied at the top of the next Render -- see the PENDING NOTE
         * EVENTS block in fm1_drone.h. This used to read the stage with no
         * render between, which was only ever true because NoteOn mutated
         * the envelope from the main loop: the assertion is the same one,
         * taken at the boundary the note actually lands on.
         *
         * Note that the attack is still visible AFTER that block has
         * rendered: DrainNotes runs before anything reads the envelope, so
         * the block itself is rendered with the restart in it. */
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        voice_after = d.EnvStage(0);
        for (b = 0; b < 5; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        after = d.EnvValue(0);

        printf("    DRONE  EN1 settled %6ld, six blocks after note 2 %6ld\n",
               (long)settled, (long)after);
        printf("    DRONE  voice env stage %d -> %d (ENV_ATTACK is %d)\n",
               (int)voice_before, (int)voice_after, (int)ENV_ATTACK);
        ok(voice_after == ENV_ATTACK,
           "the voice's own envelope restarts on the second note",
           "the voice envelope did not restart, so the scene is wrong");
        ok(after > settled + 1000,
           "and so does a modulation envelope bound to that voice",
           "EN1 is stuck: the trigger follows the gate LEVEL, and in DRONE "
           "mode the gate never falls, so there is no second edge");
    }

    /* --- the releasing modes still release, and still retrigger ------- */
    {
        fm1::Drone d;
        int32_t held, released, retrig;
        d.Init();
        d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_V1);
        d.SetGlobal(G_EN(0, G_EN_ATK), 40);
        d.SetGlobal(G_EN(0, G_EN_DEC), 60);
        d.SetGlobal(G_EN(0, G_EN_SUS), 90);
        d.SetGlobal(G_EN(0, G_EN_REL), 30);
        d.SnapParams();

        d.NoteOn(0, 45);
        for (b = 0; b < 70; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        held = d.EnvValue(0);

        d.NoteOff(0);               /* ANALOG / DIGITAL send this */
        for (b = 0; b < 40; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        released = d.EnvValue(0);

        d.NoteOn(0, 50);
        for (b = 0; b < 20; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
        }
        retrig = d.EnvValue(0);

        printf("    RELEASING  held %6ld, after note-off %6ld, "
               "after note 2 %6ld\n",
               (long)held, (long)released, (long)retrig);
        ok(held > 20000, "a held modulation envelope reaches its sustain",
           "it never got there");
        ok(released < held / 4, "a note-off still releases it",
           "the gate no longer falls: the release is unreachable again");
        ok(retrig > released + 5000, "and the next note starts it again",
           "it did not restart after a release");
    }

    /* --- FREE is unchanged, and LOOP still loops ---------------------- */
    {
        fm1::Drone d;
        int32_t free_run;
        int dipped = 0, prev = 0;
        d.Init();
        d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_FREE);
        d.SetGlobal(G_EN(0, G_EN_ATK),  50);
        d.SetGlobal(G_EN(0, G_EN_SUS), 127);
        /* EN2 loops, with a sustain of zero so it can actually arrive. */
        d.SetGlobal(G_EN(1, G_EN_TRIG), ENT_FREE);
        /* Slow enough that a cycle spans many blocks: these are sampled
         * once a block, so a loop faster than 5.8 ms is invisible here
         * however correctly it runs. */
        d.SetGlobal(G_EN(1, G_EN_ATK),  55);
        d.SetGlobal(G_EN(1, G_EN_DEC),  55);
        d.SetGlobal(G_EN(1, G_EN_SUS),   0);
        d.SetGlobal(G_EN(1, G_EN_LOOP),  1);
        d.SnapParams();
        for (b = 0; b < 400; b++) {
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            {
                int now = d.EnvValue(1);
                if (b > 4 && now < prev - 2000) dipped++;
                prev = now;
            }
        }
        free_run = d.EnvValue(0);
        printf("    FREE EN1 %6ld after 400 blocks;  LOOP EN2 restarted "
               "%d times\n", (long)free_run, dipped);
        ok(free_run > 30000, "a FREE modulation envelope still runs with no note",
           "FREE stopped working");
        ok(dipped >= 2, "and a LOOPing one still restarts itself",
           "LOOP stopped working");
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
     * knob 127 must still be out of the way across the audio band.
     *
     * IT USED TO STOP AT 12.5 kHz, WHICH IS THE FREQUENCY THE ORIGINAL FAULT
     * HID BEHIND. The reported bug -- "fully open sounds duller than switching
     * the filter off" -- was a filter 5.9 dB down at 12.5 kHz and 20.3 dB down
     * at 16 kHz, and a test that stopped below 16 kHz could watch the top
     * octave disappear and still print three passes. T1 is a claim about
     * every harmonic BELOW 16 kHz, so 16 kHz is the first point that has to be
     * in the set, not the last one left out.
     *
     * T2 / A14 IS A SEPARATE ASSERTION BECAUSE IT IS A SEPARATE CLAIM: it is
     * the structural requirement BEHIND T1, the one no filter design can meet
     * (FILTER.md 2.5). It used to read "the maximum cutoff must lie at or
     * above 20 kHz" and was asserted here as 0.5 dB at 20 kHz. BOTH HALVES OF
     * THAT WERE WRONG, and the measurement is what showed it:
     *
     *   - A lowpass is -3.01 dB AT its corner, and the knob-127 cascade cannot
     *     be compensated because there is no table above it, so it is -6.02 dB
     *     there. A corner at exactly 20 kHz would STILL be about 6 dB down at
     *     20 kHz. The table's 19845 Hz measures -7.39 dB; the 20000 Hz the old
     *     T2 demanded would have measured about -6. The assertion fails either
     *     way, so satisfying T2 would not have satisfied this test.
     *   - Being within 0.5 dB at 20 kHz on a four-pole needs x <= 0.494, i.e.
     *     a corner at 40.5 kHz -- nearly twice Nyquist. NO cutoff range at
     *     44.1 kHz can do it. The old bar was not strict, it was impossible.
     *
     * So T2 is now audible transparency and the probe reads 16 kHz and 18 kHz.
     * 1.5 dB at 18 kHz is DERIVED, not fitted: the gentlest slope here falls at
     * 6 dB/oct and 18 kHz is log2(18/16) = 0.170 octave above 16 kHz, so a
     * filter that meets 0.5 dB at 16 kHz and is merely continuing to roll off
     * at its asymptotic rate cannot be worse than 0.5 + 6*0.170 = 1.52 dB
     * there. Anything worse is cornered inside the band, which is the fault.
     *
     * IT STILL FAILS THE ORIGINAL 12543 Hz TABLE BY TWENTY AND THIRTY-THREE
     * DECIBELS: that table at knob 127 is -20.8 dB at 16 kHz and -34.8 dB at
     * 18 kHz on the 24 dB slope, and -9.2 dB at 18 kHz even on the 6 dB slope.
     * The 20 kHz figure is still printed beside the bars, because it is the
     * number that explains the shape -- it is just not a bar.
     */
    {
        static const double HZ[4] = { 1000.0, 8000.0, 12500.0, 16000.0 };
        int bad = 0, bad18 = 0; double worst = 0, worst18 = 0;
        printf("    fully open (knob 127, RES 0), deviation from bypass:\n");
        printf("    %-6s %9s %9s %9s %9s %9s %9s\n",
               "slope", "1 kHz", "8 kHz", "12.5 kHz", "16 kHz", "18 kHz",
               "20 kHz");
        for (int s = 0; s < 3; s++) {
            double d18 = svf_gain(F_LP, 127, 0, SLOPE[s], 18000.0, 16000.0, 0);
            double d20 = svf_gain(F_LP, 127, 0, SLOPE[s], 20000.0, 16000.0, 0);
            printf("    %-6s", SNAME[s]);
            for (int h = 0; h < 4; h++) {
                double db = svf_gain(F_LP, 127, 0, SLOPE[s], HZ[h], 16000.0, 0);
                printf(" %+9.2f", db);
                if (fabs(db) > fabs(worst)) worst = db;
                if (fabs(db) > 0.5) bad++;
            }
            printf(" %+9.2f %+9.2f\n", d18, d20);
            if (fabs(d18) > fabs(worst18)) worst18 = d18;
            if (fabs(d18) > 1.5) bad18++;
        }
        snprintf(why, sizeof why,
                 "%+.2f dB at or below 16 kHz with the knob fully open", worst);
        ok(!bad, "a fully open lowpass is transparent to 16 kHz", why);
        snprintf(why, sizeof why,
                 "%+.2f dB at 18 kHz: the top of the cutoff range sits inside "
                 "the band it is filtering (the 12543 Hz table scored -34.8)",
                 worst18);
        ok(!bad18, "and within 1.5 dB at 18 kHz (T2/A14: the range reaches)",
           why);
    }
}

/* --- P1 and P3, PER HARMONIC: A1 and A2 ------------------------------------
 *
 * Both claims were MEASURED ONLY until now, and measured by the one method
 * docs/dsp/README.md says never to use for anything: host/filter_resp.cc's
 * top_end(), which asks what the TOTAL RMS of a 110 Hz saw does as the cutoff
 * moves. A saw that low keeps nearly all of its energy in the first few
 * harmonics, so that figure barely moves however the filter is set -- it read
 * +0.1 dB while the filter was eating the top octave. No gate ran it, and if
 * one had, it would have been a gate on a number that cannot fail.
 *
 * The same 110 Hz saw, read the way the standard says. An ideal saw has
 * harmonic n at amplitude exactly 1/n, so one pass of an ADDITIVE saw gives
 * the filter's gain at 180 separate frequencies against a reference that is
 * known rather than estimated -- and every assertion below is on ONE HARMONIC
 * AT A TIME. Total energy appears nowhere in this function.
 *
 * The method is dsp/host/saw_probe.cc's, re-implemented here rather than
 * linked: tests/ stays self-contained, and the saw_probe helpers are static
 * inside a file with its own main().
 *
 *   A1  every harmonic below the corner is within +-0.10 dB of unity, at
 *       EVERY one of the 128 knob positions, every slope, RES in {0,64,127}.
 *   A2  no harmonic's level falls as the cutoff opens, at every one of the
 *       127 adjacent knob pairs, every slope, RES 0, FULL drive. A lowpass
 *       opening up cannot take anything away: every partial that was passing
 *       still passes and more join it.
 *
 * A1 and A2 are different claims and both are needed (FILTER.md 2.1). A1 can
 * hold at every static setting while A2 fails, if the cutoff map is not
 * monotonic; A2 can hold while A1 fails, if the whole passband sags slowly.
 */
#define SVF_SAW_F0    110.0     /* 180 harmonics, 110 Hz apart, to 19.8 kHz */
#define SVF_SAW_TGT   16384     /* analysis window, rounded to whole periods */
#define SVF_SAW_MAXH  192
#define SVF_SAW_MAXW  17000

/* THE TWO DRIVE LEVELS, AND WHY FULL IS NOT THE 31128 FILTER.md 3.2 NAMES.
 *
 * 3.2's levels are peak amplitudes, and 31128 is 0.95 FS -- which is right for
 * the sine sweep the rest of this file uses, because at RES 0 a lowpass hands
 * back no more peak than it was given. A SAW IS NOT A SINE. The filter rotates
 * the harmonics' phases relative to one another, and the sum of the rotated
 * set peaks HIGHER than the sum of the aligned one: measured across the whole
 * knob, 1.027x on the 6 dB slope, 1.090x on the 12 dB and 1.130x on the 24 dB
 * cascade at knob 124. A 31128 saw therefore reaches the Q15 ceiling at eight
 * knob positions on the 12 dB slope and fourteen on the 24 dB, and 3.2 is
 * explicit about what such a reading is worth: "if it reaches 32767 the
 * measurement is invalid and must say so rather than print a curve".
 *
 * 28000 is the loudest saw whose output stays inside Q15 at every knob, slope
 * and resonance (worst peak 31632). It costs 0.9 dB of stopband reach against
 * the nominal FULL and buys a measurement that is the filter rather than the
 * saturator -- and the saturation flag is still asserted on, so if that
 * headroom ever stops being true the test says so instead of printing a curve.
 */
#define SVF_SAW_FULL  28000.0
#define SVF_SAW_QUIET 512.0

/* THE FLOOR, AND WHY IT IS ABSOLUTE AND NOT RELATIVE.
 *
 * 3.2 says "discard any harmonic measured below -75 dB relative to its input
 * level", and read literally that rule does not bite on a saw: harmonic 167
 * goes in at 94 LSB, so -75 dB of ITS input is 0.017 LSB and a reading of
 * 0.03 LSB clears the bar. It is not evidence -- the output is an integer, and
 * a sinusoid three hundredths of a count tall exists in it only as dither from
 * its neighbours. Deep in a low-cutoff stopband every harmonic reads like that
 * and the dB figures wander over ten decibels of pure noise.
 *
 * The rule 3.2 is actually describing is absolute, which is what its own
 * worked example shows: the same -72 dB reading is good at drive 32000 and
 * meaningless at drive 500, "the signal has fallen below one LSB". So: a
 * harmonic is evidence while its measured OUTPUT is within 75 dB of full
 * scale, 32768 * 10^(-75/20) = 5.8 counts. Both forms are applied; the
 * absolute one is the one that does the work.
 */
#define SVF_SAW_FLOOR_DB  (-75.0)
#define SVF_SAW_FLOOR_LSB 5.8

static double svf_saw_src[SVF_SAW_MAXW];    /* the saw, peak-normalised to 1.0 */
static double svf_saw_out[SVF_SAW_MAXW];
static double svf_saw_amp[SVF_SAW_MAXH];    /* last reading, in output counts */
static long   svf_saw_win, svf_saw_per;
static int    svf_saw_nh;
static double svf_saw_f0, svf_saw_a1;       /* amplitude harmonic 1 goes in at */

/* THE EXACT DIGITAL REFERENCE, FILTER.md 2.3. Not used in any assertion --
 * A1 is a flatness claim and its bar is 0.00 dB -- but printed beside the
 * worst reading, because the one question a failing flatness test has to
 * answer is "is this the filter, or is it the band the claim was applied to".
 * The analogue magnitudes are only right while f is small against fs, so the
 * ratio is the WARPED one, x = tan(pi f/fs)/tan(pi fc/fs); the 24 dB case is
 * two Butterworth sections at the compensated corner 1.2465*fc, which is
 * FILTER.md 2.2's (sqrt(2)-1)^(-1/4). */
static double svf_ref_db(uint8_t poles, double f, double fc)
{
    double x = tan(M_PI * f / SVF_SR) / tan(M_PI * fc / SVF_SR);
    if (poles == FP_6)  return -10.0 * log10(1.0 + x * x);
    if (poles == FP_12) return -10.0 * log10(1.0 + x * x * x * x);
    x /= 1.2465;
    return -20.0 * log10(1.0 + x * x * x * x);
}

/* Build it once. f0 is a REQUEST: it is moved to the nearest frequency whose
 * period divides the window a whole number of times, so harmonic n lands dead
 * centre in bin n*periods and there is no leakage to correct for and no
 * window function to apologise for. */
static void svf_saw_build(void)
{
    double pk = 0.0;

    svf_saw_per = lround((double)SVF_SAW_TGT * SVF_SAW_F0 / SVF_SR);
    svf_saw_win = lround((double)svf_saw_per * SVF_SR / SVF_SAW_F0);
    svf_saw_f0  = SVF_SR * (double)svf_saw_per / (double)svf_saw_win;
    svf_saw_nh  = (int)floor(0.45 * SVF_SR / svf_saw_f0);
    if (svf_saw_nh > SVF_SAW_MAXH) svf_saw_nh = SVF_SAW_MAXH;
    while (svf_saw_nh > 1 && (long)svf_saw_nh * svf_saw_per >= svf_saw_win / 2)
        svf_saw_nh--;

    /* ADDITIVE, truncated below Nyquist. A naive ramp aliases, and every
     * partial above Nyquist folds back and lands ON the harmonics being read,
     * so the source would carry an error of unknown size at exactly the bins
     * that matter. Summing sines up to 0.45 fs cannot do that. */
    for (long i = 0; i < svf_saw_win; i++) {
        double t = (double)i / SVF_SR, s = 0.0;
        for (int n = 1; n <= svf_saw_nh; n++)
            s += sin(2.0 * M_PI * (double)n * svf_saw_f0 * t) / (double)n;
        svf_saw_src[i] = s;
        if (fabs(s) > pk) pk = fabs(s);
    }
    svf_saw_a1 = 1.0 / pk;
    for (long i = 0; i < svf_saw_win; i++) svf_saw_src[i] *= svf_saw_a1;
}

/* The filter's gain in dB at each of the first `nh` harmonics, driven at
 * `amp` Q15 peak. Two whole windows are run and discarded before the third is
 * measured: the signal is periodic over the window, so replaying it is a
 * seamless continuation with no seam to ring the filter. */
static void svf_saw_db(uint8_t mode, uint8_t cut, uint8_t res, uint8_t poles,
                       double amp, int nh, double *db, int *sat)
{
    fm1::fm1_filter_t f;

    svf_setup(&f, mode, cut, res, poles);
    for (int p = 0; p < 3; p++)
        for (long i = 0; i < svf_saw_win; i++) {
            long q = lround(svf_saw_src[i] * amp);
            if (q >  32767) q =  32767;
            if (q < -32768) q = -32768;
            int32_t y = fm1_filter_tick(&f, (q15_t)q);
            if (sat && (y >= 32767 || y <= -32768)) *sat = 1;
            if (p == 2) svf_saw_out[i] = (double)y;
        }

    for (int n = 1; n <= nh; n++) {
        double e = amp * svf_saw_a1 / (double)n;    /* what went IN, exactly */
        double m = svf_goertzel(svf_saw_out, svf_saw_win,
                                (long)n * svf_saw_per);
        svf_saw_amp[n - 1] = m;
        db[n - 1] = 20.0 * log10((m + 1e-12) / e);
    }
}

/* Is this reading the filter, or the converter? Both halves of FILTER.md 3.2. */
static int svf_saw_solid(int n, double db)
{
    return db > SVF_SAW_FLOOR_DB && svf_saw_amp[n] >= SVF_SAW_FLOOR_LSB;
}

static void test_voice_filter_passband(void)
{
    static const uint8_t SLOPE[3] = { FP_6, FP_12, FP_24 };
    static const char   *SNAME[3] = { "6 dB", "12 dB", "24 dB" };
    static const uint8_t RES[3]   = { 0, 64, 127 };
    static double db[SVF_SAW_MAXH], prev[SVF_SAW_MAXH], pamp[SVF_SAW_MAXH];
    char what[96], why[200];

    printf("\nvoice filter: the passband, per harmonic (FILTER.md A1, A2)\n");

    svf_saw_build();
    printf("    additive saw: f0 %.3f Hz, %ld periods in %ld samples, "
           "%d harmonics to %.0f Hz\n", svf_saw_f0, svf_saw_per, svf_saw_win,
           svf_saw_nh, (double)svf_saw_nh * svf_saw_f0);

    /* THE SELF-CHECK, FIRST AND ALWAYS. A measurement tool that has not been
     * pointed at a known-flat path is a number generator, not evidence
     * (docs/dsp/README.md). F_OFF returns its input unchanged, so every
     * harmonic must read 0.00 dB -- anything else here is the harness, and
     * nothing it says about the filter below would mean a thing. */
    {
        double worst = 0.0; int wn = 0;
        svf_saw_db(F_OFF, 127, 0, FP_12, SVF_SAW_FULL, svf_saw_nh, db, 0);
        for (int n = 0; n < svf_saw_nh; n++)
            if (fabs(db[n]) > fabs(worst)) { worst = db[n]; wn = n + 1; }
        printf("    self-check through F_OFF: worst %+.6f dB at harmonic %d\n",
               worst, wn);
        snprintf(why, sizeof why,
                 "%+.4f dB through a bypass: the harness is wrong, not the "
                 "filter", worst);
        ok(fabs(worst) <= 0.001, "the probe reads a bypass as 0.00 dB", why);
    }

    /* --- P1 / A1: THE PASSBAND IS FLAT AT EVERY KNOB POSITION -------------
     *
     * The PASSBAND SET is FILTER.md 3.3, and its edge is PER SLOPE: fc/16 on
     * the 6 dB slope, fc/4 on the 12 dB and 24 dB, at RES 0; fc/32 at any
     * resonance above 0.
     *
     * THE PER-SLOPE EDGE IS NOT SLACK, IT IS THE ONLY SATISFIABLE FORM OF THE
     * CLAIM. A one-pole is |H| = (1+x^2)^-1/2, so at x = 1/4 it is -0.2633 dB
     * BY CONSTRUCTION. This test first ran with a flat fc/4 set for all three
     * slopes, and the 6 dB slope read -0.255 dB at 550 Hz, knob 89, 0.248 fc --
     * against an exact bilinear reference of -0.255 dB, agreement to the
     * printed digit, scored as 161 failures out of 753. The spec was wrong, not
     * the filter, and 3.3 now derives the edge as the largest binary fraction
     * of fc at which a CORRECT filter of that slope is within 0.02 dB, one
     * fifth of A1's bar: x^(2P) = 1/256, so fc/16 for one pole and fc/4 for
     * two. The other four fifths of the bar are the implementation's budget,
     * which is the only thing this assertion is measuring.
     *
     * The tighter bound at resonance is a different thing again -- it is the
     * measurement trap in 2.1, the peak's skirt lifting the response BELOW the
     * corner (at Q = 3.1 the gain at 0.26 fc is +0.60 dB), which is correct
     * behaviour and not a passband error. P1 is a claim about DC, so it is read
     * far enough below the corner to be one.
     *
     * Drive is FULL at RES 0 and QUIET above RES 32 (3.2): at full scale a
     * resonant filter reads the LIMITER rather than the filter.
     *
     * Every knob position, 0..127, not a sample of them -- A1 "fails on any
     * single position", and an average across the knob hides exactly the fault
     * this is looking for. Positions whose corner sits below 4*110 Hz have no
     * harmonic in the set at all and contribute nothing; that is a property of
     * a 110 Hz spacing against a 13 Hz bottom end, and the count is printed so
     * the coverage is visible rather than assumed. The 6 dB slope's narrower
     * edge costs it knobs 62..84 for the same reason (fc/16 >= 110 Hz needs
     * fc >= 1760 Hz); the 12 dB and 24 dB sets are untouched. */
    for (int ri = 0; ri < 3; ri++) {
        double amp = RES[ri] > 32 ? SVF_SAW_QUIET : SVF_SAW_FULL;
        for (int s = 0; s < 3; s++) {
            /* FILTER.md 3.3, the per-slope passband edge, as a divisor of fc. */
            static const double EDGE[3] = { 16.0, 4.0, 4.0 };
            int bad = 0, tested = 0, lowest = 128, sat = 0;
            double worst = 0.0, wfc = 0.0; int wk = 0, wn = 0;

            for (int cut = 0; cut <= 127; cut++) {
                double fc = 440.0 * pow(2.0,
                                        (cut + FM1_TPT_CUT_OFFSET - 69) / 12.0);
                double top = RES[ri] ? fc / 32.0 : fc / EDGE[s];
                int np = (int)floor(top / svf_saw_f0);

                if (np < 1) continue;
                if (np > svf_saw_nh) np = svf_saw_nh;
                if (cut < lowest) lowest = cut;

                svf_saw_db(F_LP, (uint8_t)cut, RES[ri], SLOPE[s], amp,
                           np, db, &sat);
                for (int n = 0; n < np; n++) {
                    tested++;
                    if (fabs(db[n]) > fabs(worst)) {
                        worst = db[n]; wk = cut; wn = n + 1; wfc = fc;
                    }
                    if (fabs(db[n]) > 0.10) bad++;
                }
            }

            printf("    A1 %-5s RES %3u: %4d harmonics over knobs %3d..127, "
                   "worst %+.3f dB at %5.0f Hz (knob %d, %.3f fc; "
                   "the exact reference there is %+.3f dB)\n",
                   SNAME[s], RES[ri], tested, lowest, worst,
                   (double)wn * svf_saw_f0, wk,
                   (double)wn * svf_saw_f0 / wfc,
                   svf_ref_db(SLOPE[s], (double)wn * svf_saw_f0, wfc));
            snprintf(what, sizeof what,
                     "%s RES %u: every passband harmonic is unity",
                     SNAME[s], RES[ri]);
            snprintf(why, sizeof why,
                     "%+.3f dB at %.0f Hz, knob %d (%.3f fc) -- %d of %d "
                     "readings outside +-0.10 dB; the exact %s reference there "
                     "is %+.3f dB",
                     worst, (double)wn * svf_saw_f0, wk,
                     (double)wn * svf_saw_f0 / wfc, bad, tested, SNAME[s],
                     svf_ref_db(SLOPE[s], (double)wn * svf_saw_f0, wfc));
            ok(!bad && tested > 0, what, why);
            snprintf(what, sizeof what,
                     "%s RES %u: and the reading is not the Q15 ceiling",
                     SNAME[s], RES[ri]);
            ok(!sat, what,
               "the output reached 32767: this is the saturator's curve, not "
               "the filter's (FILTER.md 3.2)");
        }
    }

    /* --- P3 / A2: NO HARMONIC FALLS AS THE CUTOFF OPENS -------------------
     *
     * Per harmonic, not per sum. The claim is physical: every partial that was
     * passing still passes and more join it, so NOTHING may get quieter. The
     * sum-of-powers form the spec writes A2 in is the weaker test of the two
     * and it is the one that was being run badly -- a harmonic can lose 20 dB
     * without moving a total that the fundamental dominates.
     *
     * Readings below -75 dB of their input level are skipped on both sides of
     * a pair (FILTER.md 3.2): that is the converter floor, not the filter, and
     * the tolerance bands do not apply to it. At knob 0 the corner is 13 Hz
     * and every one of these harmonics is in that floor, so the sweep's lower
     * half contributes pairs only as each harmonic climbs out of it. */
    for (int s = 0; s < 3; s++) {
        int bad = 0, pairs = 0, have = 0, sat = 0, top = 0;
        double worst = 1e9, best = -1e9; int wk = 0, wn = 0;

        for (int cut = 0; cut <= 127; cut++) {
            svf_saw_db(F_LP, (uint8_t)cut, 0, SLOPE[s], SVF_SAW_FULL,
                       svf_saw_nh, db, &sat);
            if (have)
                for (int n = 0; n < svf_saw_nh; n++) {
                    double d;
                    if (!svf_saw_solid(n, db[n])) continue;
                    if (pamp[n] < SVF_SAW_FLOOR_LSB || prev[n] <= SVF_SAW_FLOOR_DB)
                        continue;
                    pairs++;
                    if (n + 1 > top) top = n + 1;
                    d = db[n] - prev[n];
                    if (d < worst) { worst = d; wk = cut; wn = n + 1; }
                    if (d > best) best = d;
                    if (d < -0.05) bad++;
                }
            for (int n = 0; n < svf_saw_nh; n++) {
                prev[n] = db[n];
                pamp[n] = svf_saw_amp[n];
            }
            have = 1;
        }

        /* The biggest rise is printed beside the smallest step on purpose. A
         * monotonicity test over readings that are all pinned at 0 dB passes
         * for the same reason the RMS test did -- because nothing it looked at
         * was moving. These steps move: the largest is tens of decibels. */
        printf("    A2 %-5s: %5d harmonic steps above the floor, reaching "
               "%.0f Hz; smallest %+.3f dB (knob %d->%d at %.0f Hz), "
               "largest %+.1f dB\n",
               SNAME[s], pairs, (double)top * svf_saw_f0, worst, wk - 1, wk,
               (double)wn * svf_saw_f0, best);
        snprintf(what, sizeof what,
                 "%s: no harmonic falls as the cutoff opens", SNAME[s]);
        snprintf(why, sizeof why,
                 "%.0f Hz lost %+.3f dB going from knob %d to %d -- %d of %d "
                 "steps lose more than 0.05 dB",
                 (double)wn * svf_saw_f0, worst, wk - 1, wk, bad, pairs);
        ok(!bad, what, why);
        snprintf(what, sizeof what,
                 "%s: and no reading was taken at the Q15 ceiling", SNAME[s]);
        ok(!sat, what,
           "the output reached 32767: a saturated reading is not evidence "
           "either way (FILTER.md 3.2)");
    }
}

/* --- THE FILTER MUST BE CLEAN AT RESONANCE AND FULL DRIVE ----------------
 *
 * The report: "resonance on the filters starts to crackle once above ~35,
 * like resonance specifically makes it stronger... little sharp artifacts in
 * the higher frequencies". Reproduced at the owner's exact settings -- F1,
 * 24 dB, 369 Hz, RES 83, MIX 100, no FX and no modulation.
 *
 * WHAT EVERY OTHER FILTER TEST IN THIS FILE MISSES. They drive at 16000 or at
 * the QUIET 512, because that is what a RESPONSE measurement wants -- 3.2
 * says in so many words that a saturated reading is not evidence, and
 * svf_gain and svf_saw_db both set a `sat` flag and throw the result away.
 * Every one of them is therefore blind by construction to what happens at the
 * one drive level the instrument actually runs at. A full-scale oscillator
 * into a filter with +6 dB of resonant peak produced 4,609 hard-clipped
 * samples a second and not one assertion here moved.
 *
 * SO THIS ONE ASSERTS CLEANLINESS, NOT PLACEMENT. The excitation is a saw
 * whose harmonics ALL lie below the corner -- six of them, 55 to 330 Hz,
 * against a 369 Hz cutoff -- so a linear filter of this shape puts NOTHING
 * above 330 Hz, whatever its resonance and whatever its slope. Every count
 * the probe reads at 1.1 kHz and above was manufactured by the block, and
 * the reference it is scored against is zero rather than a curve. That is
 * what makes the bar meaningful at a resonance where a transfer function
 * cannot be measured at this level at all.
 *
 * Two bands, because the two halves of the complaint are different sizes.
 * 1.1-5.5 kHz is distortion of any kind; 5.5-15 kHz is the "sharp artifacts
 * in the higher frequencies" specifically, and it is where a corner in the
 * waveform shows and a smooth knee does not. Measured at the owner's exact
 * settings, before and after:
 *
 *                    1.1-5.5 kHz      5.5-15 kHz    samples pinned at the rail
 *     hard clip        -35.5 dB         -57.8 dB         272 in 8820
 *     soft knee        -43.0 dB         -79.1 dB           0
 *
 * FULL DRIVE IS THE POINT and 16000 is not a weaker version of it. At half
 * scale the same grid reads -98 dB or better at every resonance below 127,
 * before AND after: the fault does not exist there. Nothing is gained by
 * adding a quiet case to this test, and a quiet case is what let it ship.
 *
 * WHERE THE BAR STOPS, AND WHY IT STOPS THERE. RES 30..83 is barred; RES 90
 * and up is measured and printed and NOT barred. That is the word length
 * speaking, not a convenience. The limiter is transparent to full scale and
 * bounded at full scale, so its soft range is finite -- +3.52 dB here -- and
 * it absorbs an overshoot only while the overshoot fits. This excitation
 * overshoots by +3.32 dB at RES 83 and more above it, so past RES 83 the
 * waveform reaches the flat top again. Nothing fixes that: the peak gain at
 * RES 127 is 40x, the output is Q15, and 40x does not fit in 1x. A bar there
 * would be a bar on arithmetic.
 *
 * AND THE PRICE, which is recorded rather than hidden. A knee that starts
 * below full scale bends material that would not have clipped. At HALF scale
 * the hard clip was clean to RES 110 and the knee is clean only to RES 90;
 * at RES 100 the 1.1-5.5 kHz figure goes from -100.5 dB to -54.4. That is
 * the trade, in one line: smooth low-order distortion on loud-but-unclipped
 * material, in exchange for the corner going out of ALL full-scale material
 * from RES 30 up. It is bounded by the last group below so it cannot grow,
 * which is how FILTER.md 5 gap 5 treats a known floor. */
#define CLN_WIN   8820L             /* 11 periods of 55 Hz, exactly */
#define CLN_PER   11L
#define CLN_SRCH  6                 /* harmonics 1..6: 55..330 Hz */
#define CLN_CUT   58                /* 369.99 Hz -- the owner's 369 */
#define CLN_LO1   20                /* 1.1 kHz */
#define CLN_LO2   100               /* 5.5 kHz */
#define CLN_HI2   272               /* 14.96 kHz */

static double cln_src[CLN_WIN];
static double cln_out[CLN_WIN];

/* The two band powers and the peak, in dB below the output fundamental.
 * `pinned` comes back with the number of samples sitting exactly on the Q15
 * rail -- the hard clip itself, counted rather than inferred. */
static void cln_run(uint8_t res, uint8_t poles, uint8_t mix, double amp,
                    double *lo_db, double *hi_db, long *pinned)
{
    fm1::fm1_filter_t f;
    double f0 = 44100.0 * (double)CLN_PER / (double)CLN_WIN, pk = 0.0;
    double fund, lo = 0.0, hi = 0.0, ref;

    for (long i = 0; i < CLN_WIN; i++) {
        double t = (double)i / 44100.0, s = 0.0;
        for (int n = 1; n <= CLN_SRCH; n++)
            s += sin(2.0 * M_PI * (double)n * f0 * t) / (double)n;
        cln_src[i] = s;
        if (fabs(s) > pk) pk = fabs(s);
    }
    for (long i = 0; i < CLN_WIN; i++) cln_src[i] *= amp / pk;

    svf_setup(&f, F_LP, CLN_CUT, res, poles);
    fm1_filter_set_mix(&f, mix);
    *pinned = 0;
    for (int p = 0; p < 3; p++)
        for (long i = 0; i < CLN_WIN; i++) {
            long q = lround(cln_src[i]);
            if (q >  32767) q =  32767;
            if (q < -32768) q = -32768;
            int32_t y = fm1_filter_tick(&f, (q15_t)q);
            if (p == 2) {
                cln_out[i] = (double)y;
                if (y >= 32767 || y <= -32768) (*pinned)++;
            }
        }

    fund = svf_goertzel(cln_out, CLN_WIN, CLN_PER);
    for (int n = CLN_LO1; n <  CLN_LO2; n++)
        { double m = svf_goertzel(cln_out, CLN_WIN, (long)n * CLN_PER); lo += m * m; }
    for (int n = CLN_LO2; n <= CLN_HI2; n++)
        { double m = svf_goertzel(cln_out, CLN_WIN, (long)n * CLN_PER); hi += m * m; }
    ref = fund * fund;
    *lo_db = 10.0 * log10((lo + 1e-30) / (ref + 1e-30));
    *hi_db = 10.0 * log10((hi + 1e-30) / (ref + 1e-30));
}

/* The barred band, the reported band: "above ~35", and the patch at 83. */
static const uint8_t CLN_RES[6]  = { 30, 35, 50, 60, 70, 83 };
/* Beyond the soft range. Measured and printed; only the half-scale cost of
 * the knee is bounded up here, and that bound is a recorded floor. */
static const uint8_t CLN_OVER[3] = { 90, 110, 127 };

/* Worst of a resonance set, with the resonance the worst came from. */
static void cln_worst(const uint8_t *res, int n, uint8_t poles, double amp,
                      double *wlo, double *whi, long *wpin, int *at)
{
    *wlo = *whi = -999.0; *wpin = 0; *at = res[0];
    for (int i = 0; i < n; i++) {
        double lo, hi; long pin;
        cln_run(res[i], poles, 127, amp, &lo, &hi, &pin);
        if (hi > *whi) { *whi = hi; *at = res[i]; }
        if (lo > *wlo) *wlo = lo;
        if (pin > *wpin) *wpin = pin;
    }
}

static void test_voice_filter_clean(void)
{
    static const uint8_t SLOPE[2] = { FP_12, FP_24 };
    static const char   *SNAME[2] = { "12 dB", "24 dB" };
    char what[96], why[220];
    double lo, hi; long pin; int at;

    printf("\nvoice filter: no splatter at resonance and full drive "
           "(docs/dsp/FILTER.md 4.5)\n");

    for (int s = 0; s < 2; s++) {
        cln_worst(CLN_RES, 6, SLOPE[s], 32767.0, &lo, &hi, &pin, &at);
        printf("    %-5s RES 30..83 at FULL drive: worst 1.1-5.5 kHz %+.1f dB, "
               "5.5-15 kHz %+.1f dB (RES %d), %ld on the rail\n",
               SNAME[s], lo, hi, at, pin);
        snprintf(what, sizeof what,
                 "%s: a full-scale saw gains no highs the filter removed", SNAME[s]);
        snprintf(why, sizeof why,
                 "worst %+.1f dB at 5.5-15 kHz and %+.1f dB at 1.1-5.5 kHz "
                 "(bars -70 and -36), %ld samples pinned at the Q15 rail: the "
                 "output is clipping, and a corner in the waveform is broadband",
                 hi, lo, pin);
        ok(hi <= -70.0 && lo <= -36.0 && pin == 0, what, why);
    }

    /* The owner's patch, named: 24 dB, 369 Hz, RES 83, MIX 100. MIX is half
     * of why this one is worth naming -- the wet used to be clipped BEFORE it
     * was blended, so a MIX that brought the result back inside full scale
     * could not undo what had already been done to it. */
    cln_run(83, FP_24, 100, 32767.0, &lo, &hi, &pin);
    printf("    the reported patch (24 dB, 369 Hz, RES 83, MIX 100): "
           "1.1-5.5 kHz %+.1f dB, 5.5-15 kHz %+.1f dB, %ld on the rail\n",
           lo, hi, pin);
    snprintf(why, sizeof why,
             "%+.1f dB at 5.5-15 kHz against a -70 dB bar, %ld samples "
             "pinned: this is the patch the crackle was reported on", hi, pin);
    ok(hi <= -70.0 && lo <= -40.0 && pin == 0,
       "the patch the crackle was reported on is clean", why);

    /* HALF SCALE, RES 30..83: untouched. A limiter that cures full drive by
     * compressing everything below it has moved the fault rather than removed
     * it -- which is exactly what a knee floored at half scale did here,
     * taking RES 83 at amplitude 16000 from -101 dB to -55. */
    cln_worst(CLN_RES, 6, FP_24, 16000.0, &lo, &hi, &pin, &at);
    printf("    half scale, RES 30..83, where the fault never existed: worst "
           "1.1-5.5 kHz %+.1f dB, 5.5-15 kHz %+.1f dB (RES %d)\n", lo, hi, at);
    snprintf(why, sizeof why,
             "worst %+.1f / %+.1f dB against -90 dB bars: the knee has started "
             "bending material that was never going to clip", lo, hi);
    ok(hi <= -90.0 && lo <= -90.0 && pin == 0,
       "and it has not started distorting half-scale material", why);

    /* ABOVE THE SOFT RANGE. Not a bar on the filter -- a CEILING on the price
     * of the knee, in the one place the knee costs anything the hard clip did
     * not: half scale above RES 90, where the old exit was still under the
     * rail. Measured -54.4 dB (RES 100) and -27.3 dB (RES 127) in the low
     * band against -100.5 and -23.5 for the clip. Recorded so it cannot
     * grow, the way FILTER.md 5 gap 5 treats the limit-cycle floor. */
    cln_worst(CLN_OVER, 3, FP_24, 16000.0, &lo, &hi, &pin, &at);
    printf("    half scale, RES 90..127, the price of the knee: worst "
           "1.1-5.5 kHz %+.1f dB, 5.5-15 kHz %+.1f dB (RES %d)\n", lo, hi, at);
    snprintf(why, sizeof why,
             "worst %+.1f / %+.1f dB against the recorded -24 / -55 dB "
             "ceiling: the knee is costing more than it did when this was "
             "measured, and the floor it replaced is not that far below",
             lo, hi);
    ok(hi <= -55.0 && lo <= -24.0,
       "and what it costs above the soft range has not grown", why);
}

/* --- THE DRY PATH IS AN IDENTITY -----------------------------------------
 *
 * docs/dsp/README.md states it without qualification: "A dry path is an
 * identity. At 0% wet, out must equal in, sample for sample." REVERB.md
 * calls its own version of it T1, the test that must be in the automated
 * suite and must be the first one that runs. Until this function existed
 * there was no such assertion anywhere in this directory, for any type --
 * and the owner reports a voice routed into a reverb channel at 0% WET
 * losing everything below about 750 Hz.
 *
 * WRITTEN AGAINST EVERY TYPE, not against the reverb. The fault being
 * hunted is a property of the blend, not of one block: a channel set to
 * fully dry that is not a wire colours a signal the player explicitly asked
 * it to leave alone, and there is no control on the panel that can undo
 * that. Whichever block does it, the test has to be able to name it.
 *
 * THE PROBE IS AN ADDITIVE SAW, which is what makes a FREQUENCY-dependent
 * fault visible. test_rack's existing dry-path case drives a 64-sample
 * ramp, and a ramp that repeats every 64 samples has no energy below
 * 689 Hz at all -- it cannot see the reported symptom even in principle.
 * Thirty-two harmonics of 43.07 Hz instead, which is bin 4 of a 4096-point
 * capture at 44.1 kHz, so every harmonic lands dead centre of a bin and the
 * per-frequency figures below need no window and no leakage correction.
 * Twenty-two of the thirty-two sit under 1 kHz, which is where the reported
 * fault lives; the right channel carries the saw INVERTED so that a block
 * which collapses the image to mono cannot pass by looking at one side.
 *
 * BIT-EXACT, AND NOTHING WEAKER. There is no block in this rack with a
 * defensible reason to need a tolerance here. At MIX 0 fx_chan_tick's blend
 * is `il + (((wl - il) * 0) >> 7)`, which is `il` for every type by
 * construction -- including the reverb, whose network runs at half rate but
 * whose half-rate plumbing (fx_rv_half) touches the WET path only. A
 * tolerance on this assertion would not be a concession to arithmetic; it
 * would be a hiding place, and this suite has already paid for one of those
 * once (the reverb bounds that shipped 3-6x looser than REVERB.md).
 */
#define DRY_N      4096u            /* the capture, in frames */
#define DRY_BIN0   4u               /* the fundamental, in bins: 43.07 Hz */
#define DRY_NH     32u              /* harmonics: 43 Hz .. 1378 Hz */
#define DRY_HZ(h)  (44100.0 * (double)(DRY_BIN0 * (h)) / (double)DRY_N)

static int32_t dry_src[DRY_N * 2];
static int32_t dry_out[DRY_N * 2];

/* One whole bin of one side of a stereo int32 buffer, by Goertzel. Host
 * side, so double and libm are fine -- the integer rule is for the engine.
 * dt_long_bin above is the same arithmetic nailed to dt_long. */
static double dry_bin(const int32_t *buf, int side, long k)
{
    double w = 2.0 * M_PI * (double)k / (double)DRY_N;
    double cw = cos(w), sw = sin(w), c = 2.0 * cw;
    double s1 = 0.0, s2 = 0.0;
    for (long i = 0; i < (long)DRY_N; i++) {
        double s0 = (double)buf[2 * i + side] + c * s1 - s2;
        s2 = s1; s1 = s0;
    }
    double re = s1 - s2 * cw, im = s2 * sw;
    return 2.0 * sqrt(re * re + im * im) / (double)DRY_N;
}

/* The saw: a_h = A/h, which peaks at about A * pi/2. A = 10000 puts that
 * near 0.48 of full scale -- loud enough that a loss is not rounding, quiet
 * enough that nothing on the way is saturating and the identity is the only
 * thing under test. */
static void dry_build(void)
{
    for (uint32_t i = 0; i < DRY_N * 2u; i++) dry_src[i] = 0;
    for (uint32_t h = 1; h <= DRY_NH; h++) {
        double a = 10000.0 / (double)h;
        double w = 2.0 * M_PI * (double)(DRY_BIN0 * h) / (double)DRY_N;
        for (uint32_t i = 0; i < DRY_N; i++) {
            double v = a * sin(w * (double)i);
            int32_t s = (int32_t)(v >= 0.0 ? v + 0.5 : v - 0.5);
            dry_src[2 * i]     += s;
            dry_src[2 * i + 1] -= s;        /* inverted: mid is zero */
        }
    }
}

static void test_dry_identity(void)
{
    static fm1::fx_rack_t r;
    static const uint8_t TYPE[] = {
        FX_NONE, FX_CHORUS, FX_FOLD, FX_DRIVE, FX_WIDTH,
        FX_LP, FX_HP, FX_CRUSH, FX_DELAY, FX_VERB
    };
    const unsigned NT = sizeof TYPE / sizeof TYPE[0];
    unsigned t;
    int32_t pk = 0;

    printf("\nthe dry path is an identity at MIX 0 "
           "(docs/dsp/README.md, REVERB.md T1)\n");

    dry_build();
    for (uint32_t i = 0; i < DRY_N * 2u; i++) {
        int32_t a = dry_src[i] < 0 ? -dry_src[i] : dry_src[i];
        if (a > pk) pk = a;
    }
    printf("    probe: %u harmonics of %.2f Hz (%.0f .. %.0f Hz), "
           "peak %d / %d\n", DRY_NH, DRY_HZ(1), DRY_HZ(1), DRY_HZ(DRY_NH),
           pk, Q15_ONE);

    /* Every type in fm1_route.h's FX_* enum, in order. The count is checked
     * against the enum so that a type added later cannot quietly skip the
     * one assertion the whole signal path rests on. */
    ok(NT == (unsigned)FX_NTYPES,
       "every FX_* type is covered by this test",
       "a type was added to fm1_route.h and not to TYPE[] here");

    printf("    %-8s %10s %10s %9s  %s\n",
           "type", "bad samps", "first", "worst", "verdict");

    for (t = 0; t < NT; t++) {
        uint32_t bad = 0, first = DRY_N * 2u;
        int32_t worst = 0;
        char what[80], why[160];

        fx_rack_init(&r);
        /* MIX before the type, the way test_delay_spread sets its slots:
         * fx_chan_set_type carries c->mix across, so this is 0% wet from
         * the first sample and no block gets a free warm-up at 100%. */
        fx_chan_set_slot_q8(&r.ch[0], 0, 0);            /* MIX: fully dry */
        fx_chan_set_type(&r.ch[0], TYPE[t]);
        fx_chan_set_dest(&r.ch[0], DEST_OUT);

        rack_run(&r, dry_src, dry_out, DRY_N, DEST_FX1);

        /* From sample ZERO. A dry path has no warm-up to be entitled to:
         * it is a wire, and a wire is correct on its first sample. */
        for (uint32_t i = 0; i < DRY_N * 2u; i++) {
            int32_t d = dry_out[i] - dry_src[i];
            if (!d) continue;
            if (bad == 0) first = i;
            bad++;
            if (d < 0) d = -d;
            if (d > worst) worst = d;
        }

        printf("    %-8s %10u %10s %9d  %s\n",
               FM1_FXNAME[TYPE[t]], bad,
               bad ? (first & 1u ? "R" : "L") : "-",
               worst, bad ? "NOT A WIRE" : "identity");
        if (bad) printf("    %-8s %10s first difference at frame %u\n",
                        "", "", first / 2u);

        snprintf(what, sizeof what,
                 "%s at MIX 0 is bit-exact, sample for sample",
                 FM1_FXNAME[TYPE[t]]);
        snprintf(why, sizeof why,
                 "%u of %u samples differ, worst by %d -- a channel at 0%% "
                 "WET is colouring the signal", bad, DRY_N * 2u, worst);
        ok(bad == 0, what, why);

        /* AND AGAIN ON THE PATH THAT SHIPS. fm1_drone.cc takes the BLOCK
         * form whenever no cable points backward (fx_rack_has_feedback),
         * which is every patch that does not deliberately loop a channel --
         * so the loop above is the path the firmware uses LEAST. The two
         * carry their own copy of the blend (FX_BLK, and the chorus a third
         * copy of it), and a wire that is only a wire on one of them is the
         * same fault with a narrower audience. */
        {
            static fm1::fx_chan_t bc;
            static int32_t blk[DRY_N * 2];
            uint32_t bbad = 0;
            int32_t bworst = 0;

            fx_chan_init(&bc);
            fx_chan_set_slot_q8(&bc, 0, 0);
            fx_chan_set_type(&bc, TYPE[t]);
            for (uint32_t i = 0; i < DRY_N * 2u; i++) blk[i] = dry_src[i];
            fx_chan_block(&bc, 0, blk, DRY_N);

            for (uint32_t i = 0; i < DRY_N * 2u; i++) {
                int32_t d = blk[i] - dry_src[i];
                if (!d) continue;
                bbad++;
                if (d < 0) d = -d;
                if (d > bworst) bworst = d;
            }
            snprintf(what, sizeof what,
                     "  and on the block path, which is the one that ships");
            snprintf(why, sizeof why,
                     "%s: %u of %u samples differ on fx_chan_block, worst "
                     "by %d", FM1_FXNAME[TYPE[t]], bbad, DRY_N * 2u, bworst);
            ok(bbad == 0, what, why);
        }

        /* WHERE it went, per harmonic, for anything that is not a wire.
         * The table is what makes the failure actionable: a flat loss is a
         * gain error, a loss that grows as the frequency falls is a
         * high-pass somewhere on the dry path, and a loss confined to the
         * top is an interpolator. Only printed on failure -- ten clean
         * types would otherwise be 320 lines of zeroes. */
        if (bad) {
            int lf = 0;
            double worst_db = 0.0;
            printf("      per harmonic, L channel (dB out minus in):\n");
            for (uint32_t h = 1; h <= DRY_NH; h++) {
                double in  = dry_bin(dry_src, 0, (long)(DRY_BIN0 * h));
                double out = dry_bin(dry_out, 0, (long)(DRY_BIN0 * h));
                double db  = 20.0 * log10((out + 1e-12) / (in + 1e-12));
                if (h % 8u == 1u) printf("       ");
                printf(" %6.0fHz %+7.2f", DRY_HZ(h), db);
                if (h % 8u == 0u) printf("\n");
                if (fabs(db) > fabs(worst_db)) worst_db = db;
                if (DRY_HZ(h) < 1000.0 && db < -0.01) lf++;
            }
            if (DRY_NH % 8u) printf("\n");
            printf("      worst %+.2f dB; %d of the harmonics below 1 kHz "
                   "are attenuated\n", worst_db, lf);
        }
    }
}

/* --- the chorus ----------------------------------------------------------
 *
 * docs/dsp/CHORUS.md section 5, and the first measurement this block has
 * ever had. It shipped with nothing: no number anywhere in dsp/tests touched
 * its delay, its comb, its level or its stability, which is how the one
 * undocumented error section 7 records -- the tap reads 4.08..8.40 ms where
 * the comment above it claims "4..20 ms" -- survived being read a hundred
 * times.
 *
 * Eight criteria are enforceable against the block as it stands: CA0, CA1,
 * CA2, CA3, CA7, CA8, CA8b and the section 7 equivalence, CA16. The other
 * eleven are written against controls fm1_rack.h does not have yet --
 * DELAY, FEEDBK, TONE, MODE, WIDTH, SHAPE, SLOWRT/SLOWDP, SPREAD -- so
 * there is nothing to set and nothing to measure. For the same reason CA7's
 * delay grid {4.41, 44, 180, 441, 2205} collapses to its one reachable
 * entry: the base delay is the constant 180 at fm1_rack.h:2078.
 *
 * Every tolerance below is the document's, unchanged. Nothing here prints a
 * number for a human to judge -- the numbers are printed BESIDE an assertion
 * that already decided, which is section 5.1's rule.
 */

#define CH_WIN   65536L         /* saw_probe's window: f0 = fs * M / 65536 */
#define CH_FULL  31128          /* 0.95 FS: CHORUS.md 5.0.4, FULL drive    */
#define CH_D     180            /* fm1_rack.h:2078, the one base delay     */
#define CH_SR    44100.0

static int32_t ch_src[CH_WIN];          /* the saw, as the rack is fed it */
static double  ch_srcd[CH_WIN];         /* the same integers, for Goertzel */
static double  ch_cap[CH_WIN];          /* what came back */
static double  ch_ref[512];             /* the source's own harmonics */

/* TYPE FIRST, THEN THE SLOTS, for the reason rv_patch gives. Slot 0 is MIX
 * on every type, 1 is RATE and 2 is DEPTH. Slot 4 is where FEEDBK will live
 * and today lands in c->p[4] and is read by nothing -- which is a thing CA1
 * and CA8 are entitled to assert rather than assume. */
static void ch_patch(fm1::fx_rack_t *r, uint8_t mix, uint8_t rate,
                     uint8_t depth, uint8_t feedbk)
{
    fx_rack_init(r);
    fx_chan_set_type(&r->ch[0], FX_CHORUS);
    fx_chan_set_slot_q8(&r->ch[0], 0, (int32_t)mix    << 8);
    fx_chan_set_slot_q8(&r->ch[0], 1, (int32_t)rate   << 8);
    fx_chan_set_slot_q8(&r->ch[0], 2, (int32_t)depth  << 8);
    fx_chan_set_slot_q8(&r->ch[0], 4, (int32_t)feedbk << 8);
    fx_chan_set_dest(&r->ch[0], DEST_OUT);
}

/* One stereo sample through the patchbay, the way rack_run and rv_run do it:
 * gather the plugged channels, hand the cursor over, advance it. */
static void ch_tick(fm1::fx_rack_t *r, int32_t l, int32_t rr,
                    int32_t *ol, int32_t *orr)
{
    int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
    uint8_t act[FM1_FX_CHANS];
    uint32_t nact;

    for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;
    in_l[0] = l; in_r[0] = rr;
    *ol = *orr = 0;
    nact = fx_rack_active(r, act);
    fx_rack_sample(r, r->cursor, act, nact, in_l, in_r, ol, orr);
    r->cursor = (r->cursor + 1u) & FM1_FX_LMASK;
}

/* An additive saw, bin-aligned: harmonic h sits exactly on bin M*h of a
 * CH_WIN-point transform, so there is no leakage, no window is needed, and
 * the reference is the source's own 1/h spectrum rather than an assumption
 * about it. CHORUS.md 5.0.2, and GRANULAR.md's fundamentals unchanged:
 * M = 163 is 109.69 Hz, M = 654 is 440.09 Hz, M = 82 is 55.17 Hz. */
static void ch_make_saw(long M, long nh, int32_t peak)
{
    static double t[CH_WIN];
    double pk = 0.0;
    long i, h;

    for (i = 0; i < CH_WIN; i++) t[i] = 0.0;
    for (h = 1; h <= nh; h++) {
        double w = 2.0 * M_PI * (double)(M * h) / (double)CH_WIN;
        for (i = 0; i < CH_WIN; i++) t[i] += sin(w * (double)i) / (double)h;
    }
    for (i = 0; i < CH_WIN; i++) if (fabs(t[i]) > pk) pk = fabs(t[i]);
    for (i = 0; i < CH_WIN; i++) {
        double v = t[i] * (double)peak / pk;
        ch_src[i]  = (int32_t)(v < 0.0 ? v - 0.5 : v + 0.5);
        ch_srcd[i] = (double)ch_src[i];
    }
    for (h = 1; h <= nh; h++) ch_ref[h] = svf_goertzel(ch_srcd, CH_WIN, M * h);
}

/* CHORUS.md 5.0.3: settle, and then a further FM1_FX_CWIN + D samples, so
 * that the tap is reading the test signal rather than the silence the line
 * booted with. Two whole passes is 2.97 s against a 1024-sample window and a
 * 180-sample tap, which is more than the document asks for and cheaper than
 * arguing about how much more is enough. The source is periodic over exactly
 * CH_WIN, so the measured pass starts on the same phase the settle did. */
static void ch_render(fm1::fx_rack_t *r, int right)
{
    for (long i = 0; i < 3 * CH_WIN; i++) {
        int32_t ol, orr, x = ch_src[i % CH_WIN];
        ch_tick(r, x, x, &ol, &orr);
        if (i >= 2 * CH_WIN) ch_cap[i - 2 * CH_WIN] = (double)(right ? orr : ol);
    }
}

/* Per-harmonic gain in dB against the source's own spectrum. 5.0.4's Q15
 * boundary rule lives here too: a measurement that reached the ceiling is
 * not a curve, it is a clip, and it must say so rather than print. */
static int ch_response(fm1::fx_rack_t *r, long M, long nh, double *db)
{
    double pk = 0.0;
    long h;

    ch_render(r, 0);
    for (long i = 0; i < CH_WIN; i++) if (fabs(ch_cap[i]) > pk) pk = fabs(ch_cap[i]);
    for (h = 1; h <= nh; h++) {
        double g = svf_goertzel(ch_cap, CH_WIN, M * h);
        db[h] = 20.0 * log10((g + 1e-12) / (ch_ref[h] + 1e-12));
    }
    return pk < 32767.0;                /* 0 = the result is not a result */
}

/* CA0 / CA1 / CA2 / CA3: the harness, the dry path, the fixed tap and the
 * constant. */
static void test_chorus_identity(void)
{
    static fm1::fx_rack_t r;
    static double db[512];
    char what[96], why[160];

    /* --- CA0: THE HARNESS, BEFORE ANY NUMBER IT PRINTS MEANS ANYTHING ----
     *
     * A pass-through must read 0.000 dB at every harmonic and a constant
     * 0.5x must read -6.0206 dB everywhere. This is not ceremony: it is what
     * separates "the chorus has a hole at 16 kHz" from "the window was not
     * full" and from "the fundamental was not on a bin". */
    printf("\nchorus: the harness measures a wire as a wire (CHORUS.md CA0)\n");
    {
        static const struct { long m, nh; const char *hz; } F[3] = {
            { 163, 180, "109.69" }, { 654,  45, "440.09" }, {  82, 359, "55.17" },
        };
        for (int k = 0; k < 3; k++) {
            double worst = 0.0, worst_half = -6.0206;
            ch_make_saw(F[k].m, F[k].nh, CH_FULL);
            fx_rack_init(&r);
            fx_chan_set_type(&r.ch[0], FX_NONE);
            fx_chan_set_slot_q8(&r.ch[0], 0, 127 << 8);
            fx_chan_set_dest(&r.ch[0], DEST_OUT);
            ch_render(&r, 0);
            for (long h = 1; h <= F[k].nh; h++) {
                double g = svf_goertzel(ch_cap, CH_WIN, F[k].m * h);
                double d = 20.0 * log10((g + 1e-12) / (ch_ref[h] + 1e-12));
                if (fabs(d) > fabs(worst)) worst = d;
            }
            /* And the same chain through a constant 0.5x gain, MEASURED
             * again rather than arithmetic done on the first answer -- a
             * self-check that agrees with itself by construction is not a
             * self-check. */
            for (long i = 0; i < CH_WIN; i++) ch_cap[i] *= 0.5;
            for (long h = 1; h <= F[k].nh; h++) {
                double g = svf_goertzel(ch_cap, CH_WIN, F[k].m * h);
                double d = 20.0 * log10((g + 1e-12) / (ch_ref[h] + 1e-12));
                if (fabs(d + 6.0206) > fabs(worst_half + 6.0206)) worst_half = d;
            }
            printf("    f0 %s Hz, %ld harmonics: wire %+.4f dB, half %+.4f dB\n",
                   F[k].hz, F[k].nh, worst, worst_half);
            snprintf(what, sizeof what, "CA0: a wire reads 0.000 dB at f0 %s Hz",
                     F[k].hz);
            snprintf(why, sizeof why,
                     "%+.4f dB through a pass-through channel: the measurement "
                     "is wrong before the chorus is", worst);
            ok(fabs(worst) <= 0.001, what, why);
            snprintf(what, sizeof what, "CA0: and a 0.5x block reads -6.0206 dB");
            snprintf(why, sizeof why, "%+.4f dB, not -6.0206", worst_half);
            ok(fabs(worst_half + 6.0206) <= 0.001, what, why);
        }
    }

    /* --- CA1: THE DRY PATH AT MIX 0 IS BIT EXACT ------------------------
     *
     * CHORUS.md 2.1: "At MIX 0 nothing in this block may run, round, pack or
     * filter the signal that reaches the output." No tolerance -- the pass
     * is `max abs(out - in)` EXACTLY ZERO, as integers, on a saw, on noise
     * and on a full-scale square, two seconds each, with the window
     * pre-filled and every other slot somewhere arbitrary.
     *
     * FEEDBK (slot 4) is swept to both ends alongside, which today asserts
     * that a slot the block does not read cannot colour the one path that
     * must not be coloured. */
    printf("\nchorus: MIX 0 is the live input, bit for bit (CHORUS.md CA1)\n");
    {
        static const struct { uint8_t rate, depth, fb; } S[4] = {
            {   0,   0,   0 }, {  64,  64, 127 },
            { 127, 127,   0 }, {  30,  96, 127 },
        };
        static const char *SIG[3] = { "saw", "noise", "full-scale square" };
        int32_t worst[3] = { 0, 0, 0 };

        ch_make_saw(163, 180, CH_FULL);
        for (int k = 0; k < 4; k++)
            for (int s = 0; s < 3; s++) {
                uint32_t rnd = 0x1234567u + (uint32_t)k;
                ch_patch(&r, 0, S[k].rate, S[k].depth, S[k].fb);
                /* Pre-fill: the whole window plus the tap, so nothing below
                 * is measured against a line still holding silence. */
                for (long i = 0; i < (long)FM1_FX_CWIN + CH_D; i++) {
                    int32_t ol, orr;
                    ch_tick(&r, ch_src[i % CH_WIN], ch_src[i % CH_WIN], &ol, &orr);
                }
                for (long i = 0; i < 2L * 44100L; i++) {
                    int32_t x, ol, orr, e;
                    if (s == 0) x = ch_src[i % CH_WIN];
                    else if (s == 1) {
                        rnd ^= rnd << 13; rnd ^= rnd >> 17; rnd ^= rnd << 5;
                        x = (int32_t)(rnd % 62257u) - 31128;
                    } else x = (i / 50) & 1 ? 32767 : -32767;
                    ch_tick(&r, x, x, &ol, &orr);
                    e = ol - x; if (e < 0) e = -e;
                    if (e > worst[s]) worst[s] = e;
                    e = orr - x; if (e < 0) e = -e;
                    if (e > worst[s]) worst[s] = e;
                }
            }
        for (int s = 0; s < 3; s++) {
            printf("    %-18s worst |out - in| = %d\n", SIG[s], worst[s]);
            snprintf(what, sizeof what, "CA1: MIX 0 passes a %s untouched", SIG[s]);
            snprintf(why, sizeof why,
                     "%d units of difference: the chorus is in the dry path",
                     worst[s]);
            ok(worst[s] == 0, what, why);
        }
    }

    /* --- CA2: AT DEPTH 0 THE WET IS THE INPUT, DELAYED BY D -------------
     *
     * DEPTH 0 is an exact zero in the arithmetic -- `(tri * 0 * 3) >> 8` --
     * so the tap sits on the integer sample 180 back and the block is
     * linear and time-invariant. Two things follow and both are asserted:
     * the tap is WHERE the comb arithmetic says it is, and the only thing
     * between in and out is the line's Q4 packing.
     *
     * The tolerance is the document's: +-0.25 dB per harmonic below 16 kHz,
     * +-0.1 dB on the total, harmonics below -75 dB of the strongest
     * discarded. */
    printf("\nchorus: DEPTH 0 is the input delayed by 180 samples (CA2)\n");
    {
        long peak_at = -1;
        int32_t pk = 0;

        /* Where the tap actually is. An impulse, and the one sample that
         * comes back. */
        ch_patch(&r, 127, 0, 0, 0);
        for (long i = 0; i < 2048; i++) {
            int32_t ol, orr;
            ch_tick(&r, i == 0 ? CH_FULL : 0, i == 0 ? CH_FULL : 0, &ol, &orr);
            if (ol > pk) { pk = ol; peak_at = i; }
        }
        printf("    the tap reads %ld samples back (%.2f ms)\n",
               peak_at, (double)peak_at * 1000.0 / CH_SR);
        snprintf(why, sizeof why,
                 "the tap landed at %ld samples, not %d: the comb is not where "
                 "section 1.5's table says it is", peak_at, CH_D);
        ok(peak_at == CH_D, "CA2: the base delay is exactly 180 samples", why);

        for (int k = 0; k < 2; k++) {
            static const struct { long m, nh; const char *hz; } F[2] = {
                { 163, 180, "109.69" }, { 82, 359, "55.17" },
            };
            double worst = 0.0, pin = 0.0, pout = 0.0, tot;
            long worst_h = 0, used = 0;
            int valid;

            ch_make_saw(F[k].m, F[k].nh, CH_FULL);
            ch_patch(&r, 127, 0, 0, 0);
            valid = ch_response(&r, F[k].m, F[k].nh, db);
            for (long h = 1; h <= F[k].nh; h++) {
                double f = (double)(F[k].m * h) * CH_SR / (double)CH_WIN;
                if (20.0 * log10(ch_ref[h] / ch_ref[1]) < -75.0) continue;
                pin  += ch_ref[h] * ch_ref[h];
                pout += ch_ref[h] * ch_ref[h] * pow(10.0, db[h] / 10.0);
                if (f >= 16000.0) continue;
                used++;
                if (fabs(db[h]) > fabs(worst)) { worst = db[h]; worst_h = h; }
            }
            tot = 10.0 * log10(pout / pin);
            printf("    f0 %s Hz: worst %+.3f dB at harmonic %ld of %ld, "
                   "total %+.4f dB\n", F[k].hz, worst, worst_h, used, tot);
            snprintf(what, sizeof what,
                     "CA2: the fixed tap is flat to 0.25 dB at f0 %s", F[k].hz);
            snprintf(why, sizeof why,
                     "%+.3f dB at %.0f Hz: the delayed copy is not the input",
                     worst, (double)(F[k].m * worst_h) * CH_SR / (double)CH_WIN);
            ok(valid && fabs(worst) <= 0.25, what, why);
            snprintf(what, sizeof what, "CA2: and its total is within 0.1 dB");
            snprintf(why, sizeof why, "%+.4f dB of broadband loss through the "
                     "Q4 line", tot);
            ok(valid && fabs(tot) <= 0.1, what, why);
        }
    }

    /* --- CA3: A CONSTANT IN GIVES THAT CONSTANT OUT ---------------------
     *
     * CHORUS.md 1.8 calls this "the sharpest test in this document", and it
     * is the one that does not care that most of section 2 is unbuilt: every
     * tap reads the same constant whatever the depth, the rate or the mix,
     * so anything that is not DC in the output is the block manufacturing
     * it. AC <= -80 dB of DC at every cell, and the DC gain exactly 1.0.
     *
     * 0.5 FS is 16384, which is a multiple of four and therefore survives
     * fx_line_pack's `>> 2` exactly -- so "exactly 1.0" is a fair demand
     * here and not a demand that the Q4 line be something it is not. */
    printf("\nchorus: a constant in gives that constant out (CHORUS.md CA3)\n");
    {
        static const uint8_t G[3] = { 0, 64, 127 };
        const long settle = 8L * 44100L, meas = 2L * 44100L;
        double worst_ac = -999.0;
        int32_t worst_dc = 0;
        int bad_dc = 0;

        for (int a = 0; a < 3; a++)
            for (int b = 0; b < 3; b++)
                for (int c = 0; c < 3; c++) {
                    double sum = 0.0, sq = 0.0, mean, ac, dbv;
                    int32_t ol, orr;
                    ch_patch(&r, G[a], G[b], G[c], 0);
                    for (long i = 0; i < settle; i++) ch_tick(&r, 16384, 16384, &ol, &orr);
                    for (long i = 0; i < meas; i++) {
                        ch_tick(&r, 16384, 16384, &ol, &orr);
                        int32_t e = ol - 16384;
                        sum += (double)ol; sq += (double)ol * (double)ol;
                        if ((e < 0 ? -e : e) > (worst_dc < 0 ? -worst_dc : worst_dc))
                            worst_dc = e;
                    }
                    mean = sum / (double)meas;
                    ac = sq / (double)meas - mean * mean;
                    ac = ac > 0.0 ? sqrt(ac) : 0.0;
                    dbv = 20.0 * log10((ac + 1e-12) / (fabs(mean) + 1e-12));
                    if (dbv > worst_ac) worst_ac = dbv;
                    if (fabs(mean - 16384.0) > 0.0) bad_dc = 1;
                }
        printf("    27 cells of MIX x RATE x DEPTH: worst AC %.1f dB, "
               "worst DC error %d\n", worst_ac, worst_dc);
        snprintf(why, sizeof why,
                 "%.1f dB of AC on a DC input: the block is making signal out "
                 "of a constant", worst_ac);
        ok(worst_ac <= -80.0, "CA3: AC is 80 dB below DC at every setting", why);
        snprintf(why, sizeof why,
                 "the constant came back %d units different: the DC gain is "
                 "not 1.0", worst_dc);
        ok(!bad_dc, "CA3: and the DC gain is exactly 1.0", why);
    }
}

/* CA7: the comb. */
static void test_chorus_comb(void)
{
    static fm1::fx_rack_t r;
    static double db[512];
    char what[96], why[176];

    /* --- CA7: THE COMB AGAINST ITS CLOSED FORM --------------------------
     *
     * With the modulation stopped the block is a feedforward comb and
     * CHORUS.md 1.5 gives its magnitude exactly:
     *
     *     |H| = |(1 - m) + m * e^{-jwD}|
     *
     * A saw has energy at every harmonic at exactly 1/n, so every harmonic
     * is a probe of that curve at a known frequency and the comparison is
     * per harmonic rather than "looks like a comb". L(w) is 1: there is no
     * TONE one-pole in the wet path yet.
     *
     * m is the crossfade the engine actually performs -- `(wl - il) * mix
     * >> 7`, so mix/128 -- and 32, 64 and 96 land on the document's 0.25,
     * 0.5 and 0.75 exactly. D is 180 and nothing else is reachable: the
     * other four entries of CA7's grid need the DELAY slot of section 2.4,
     * which does not exist.
     *
     * +-0.5 dB at every harmonic the closed form puts above -30 dB. Below
     * that the notch is deeper than the Q4 line's floor and the measurement
     * is of the floor, not of the comb. */
    printf("\nchorus: the comb matches its closed form (CHORUS.md CA7)\n");
    {
        static const struct { long m, nh; const char *hz; } F[2] = {
            { 163, 180, "109.69" }, { 82, 359, "55.17" },
        };
        static const uint8_t MX[3] = { 32, 64, 96 };

        for (int k = 0; k < 2; k++) {
            ch_make_saw(F[k].m, F[k].nh, CH_FULL);
            for (int j = 0; j < 3; j++) {
                double m = (double)MX[j] / 128.0;
                double worst = 0.0, deep = 0.0, deep_f = 0.0;
                long worst_h = 0, used = 0;
                int valid;

                ch_patch(&r, MX[j], 0, 0, 0);
                valid = ch_response(&r, F[k].m, F[k].nh, db);
                for (long h = 1; h <= F[k].nh; h++) {
                    double f = (double)(F[k].m * h) * CH_SR / (double)CH_WIN;
                    double w = 2.0 * M_PI * f / CH_SR;
                    double re = (1.0 - m) + m * cos(w * (double)CH_D);
                    double im = -m * sin(w * (double)CH_D);
                    double pred = 20.0 * log10(sqrt(re * re + im * im) + 1e-12);
                    if (db[h] < deep) { deep = db[h]; deep_f = f; }
                    if (pred <= -30.0) continue;
                    used++;
                    if (fabs(db[h] - pred) > fabs(worst)) {
                        worst = db[h] - pred; worst_h = h;
                    }
                }
                printf("    f0 %s Hz, m = %.2f: worst %+.3f dB at %.0f Hz over "
                       "%ld harmonics; deepest notch %.1f dB at %.0f Hz\n",
                       F[k].hz, m, worst,
                       (double)(F[k].m * worst_h) * CH_SR / (double)CH_WIN,
                       used, deep, deep_f);
                snprintf(what, sizeof what,
                         "CA7: comb at m = %.2f, f0 %s Hz, D = 180", m, F[k].hz);
                snprintf(why, sizeof why,
                         "%+.3f dB from |(1-m) + m e^-jwD| at %.0f Hz: the comb "
                         "is not the one the delay implies", worst,
                         (double)(F[k].m * worst_h) * CH_SR / (double)CH_WIN);
                ok(valid && fabs(worst) <= 0.5, what, why);
            }
        }
    }
}

/* CA8 and CA8b: the block stays bounded, and goes quiet. */
static void test_chorus_stable(void)
{
    static fm1::fx_rack_t r;
    char what[96], why[176];

    /* --- CA8: NOTHING IN, NOTHING OUT, FOR A MINUTE ---------------------
     *
     * Cleared state, no input, 60 s, every corner the block has: DEPTH and
     * RATE at both ends, MIX at both ends, and FEEDBK -- the slot section
     * 2.5 reserves -- at both ends too, because a control that is written
     * and never read is exactly the kind of thing that starts being read.
     * The pass is EXACTLY ZERO. A chorus that idles at one unit is a chorus
     * that idles at `1/(1-g)` units the day the loop arrives. */
    printf("\nchorus: it does not oscillate (CHORUS.md CA8)\n");
    {
        static const uint8_t E[2] = { 0, 127 };
        int32_t worst = 0;
        uint8_t wd = 0, wr = 0, wm = 0;

        for (int a = 0; a < 2; a++)
            for (int b = 0; b < 2; b++)
                for (int c = 0; c < 2; c++)
                    for (int d = 0; d < 2; d++) {
                        ch_patch(&r, E[a], E[b], E[c], E[d]);
                        for (long i = 0; i < 60L * 44100L; i++) {
                            int32_t ol, orr, p;
                            ch_tick(&r, 0, 0, &ol, &orr);
                            p = ol < 0 ? -ol : ol;
                            if ((orr < 0 ? -orr : orr) > p) p = orr < 0 ? -orr : orr;
                            if (p > worst) {
                                worst = p; wm = E[a]; wr = E[b]; wd = E[c];
                            }
                        }
                    }
        printf("    16 corners x 60 s of silence: peak %d\n", worst);
        snprintf(why, sizeof why,
                 "%d units out of a cleared line with nothing going in, at MIX "
                 "%u RATE %u DEPTH %u", worst, wm, wr, wd);
        ok(worst == 0, "CA8: 60 s of silence at every corner is silent", why);
    }

    /* --- CA8b: AND IT LETS GO ------------------------------------------
     *
     * A one-second burst at -6 dBFS and then silence. Three bounds, all the
     * document's: the peak never exceeds the burst by more than 11 dB (which
     * is section 1.6's +10.9 dB trimmed resonance, the ceiling the line can
     * carry), the tail is 60 dB down within three seconds, and it is
     * monotonically non-increasing after the first half second -- a tail
     * that grows anywhere is a loop, whatever its final level. */
    printf("\nchorus: a burst decays and does not come back (CA8b)\n");
    {
        static const uint8_t E[2] = { 0, 127 };
        const long burst = 44100L, win = 4410L;
        double worst_hdr = -999.0, worst_t60 = 0.0;
        int bad_mono = 0, bad_t60 = 0, bad_hdr = 0;

        ch_make_saw(163, 180, 16384);
        for (int c = 0; c < 2; c++)
            for (int d = 0; d < 2; d++) {
                double bsq = 0.0, prev = -1.0, hdr;
                int32_t bpk = 0, pk = 0;
                long first60 = -1, nw = 0;

                ch_patch(&r, 127, 64, E[c], E[d]);
                for (long i = 0; i < burst; i++) {
                    int32_t ol, orr, x = ch_src[i % CH_WIN], a;
                    ch_tick(&r, x, x, &ol, &orr);
                    a = x < 0 ? -x : x; if (a > bpk) bpk = a;
                    a = ol < 0 ? -ol : ol; if (a > pk) pk = a;
                    bsq += (double)ol * (double)ol;
                }
                bsq = sqrt(bsq / (double)burst);
                for (long w = 0; w < 40; w++) {           /* 4 s of silence */
                    double sq = 0.0, rms, dbv;
                    for (long i = 0; i < win; i++) {
                        int32_t ol, orr, a;
                        ch_tick(&r, 0, 0, &ol, &orr);
                        a = ol < 0 ? -ol : ol; if (a > pk) pk = a;
                        sq += (double)ol * (double)ol;
                    }
                    rms = sqrt(sq / (double)win);
                    dbv = 20.0 * log10((rms + 1e-12) / (bsq + 1e-12));
                    nw++;
                    if (w >= 5) {                         /* after 0.5 s */
                        if (prev >= 0.0 && rms > prev + 1e-9) bad_mono = 1;
                        prev = rms;
                    }
                    if (first60 < 0 && dbv <= -60.0) first60 = w;
                }
                hdr = 20.0 * log10(((double)pk + 1e-12) / ((double)bpk + 1e-12));
                if (hdr > worst_hdr) worst_hdr = hdr;
                if (hdr > 11.0) bad_hdr = 1;
                if (first60 < 0 || first60 > 29) bad_t60 = 1;
                {
                    double t = first60 < 0 ? 99.0 : (double)(first60 + 1) * 0.1;
                    if (t > worst_t60) worst_t60 = t;
                }
                (void)nw;
            }
        printf("    worst peak over the burst %+.2f dB, worst -60 dB at %.1f s\n",
               worst_hdr, worst_t60);
        snprintf(why, sizeof why,
                 "the burst came back %+.2f dB louder than it went in, against "
                 "the +10.9 dB the line can carry", worst_hdr);
        ok(!bad_hdr, "CA8b: the peak stays within 11 dB of the burst", why);
        snprintf(why, sizeof why,
                 "still above -60 dB after %.1f s: the tail is a loop, not a "
                 "delay", worst_t60);
        ok(!bad_t60, "CA8b: and is 60 dB down within three seconds", why);
        ok(!bad_mono, "CA8b: and never gets louder again after half a second",
           "a window of the tail was louder than the one before it");
        (void)what;
    }
}

/* CA16: the one effect in the rack with two implementations of its hot loop.
 *
 * fm1_rack.h:2078 and :2382 are the same arithmetic written twice --
 * fx_chan_tick and fx_chan_block -- and CHORUS.md 7 is explicit that this is
 * not optional: "both copies change together". dsp/host/fx_equiv.cc is the
 * tool that proves it over a sweep; this is the same assertion inside the
 * test binary, so a divergence fails the build rather than waiting for
 * somebody to run the tool. */
static void test_chorus_equiv(void)
{
    static int32_t src[2048 * 2], a[2048 * 2], b[2048 * 2];
    char what[96];

    printf("\nchorus: the block path and the per-sample path agree (CA16)\n");
    ch_make_saw(163, 180, CH_FULL);
    for (uint32_t i = 0; i < 2048; i++) {
        src[2 * i]     = ch_src[i];
        src[2 * i + 1] = ch_src[(i + 311) % CH_WIN];     /* not mono */
    }
    {
        static const struct { uint8_t mix, rate, depth; } S[5] = {
            {   0,  64,  64 }, {  64,   0,   0 }, {  64,  64,  64 },
            { 127, 127, 127 }, {  96,  30,  96 },
        };
        for (int k = 0; k < 5; k++) {
            static fm1::fx_rack_t ra, rb;
            long first = -1;

            ch_patch(&ra, S[k].mix, S[k].rate, S[k].depth, 0);
            ch_patch(&rb, S[k].mix, S[k].rate, S[k].depth, 0);
            rack_run(&ra, src, a, 2048, DEST_FX1);
            for (uint32_t i = 0; i < 2048u * 2u; i++) b[i] = src[i];
            for (uint32_t blk = 0; blk < 2048u / FM1_BLOCK; blk++)
                fx_chan_block(&rb.ch[0], blk * FM1_BLOCK,
                              &b[blk * FM1_BLOCK * 2u], FM1_BLOCK);
            for (uint32_t i = 0; i < 2048u * 2u; i++)
                if (a[i] != b[i]) { first = (long)i; break; }
            snprintf(what, sizeof what,
                     "CA16: MIX %u RATE %u DEPTH %u are sample-identical",
                     S[k].mix, S[k].rate, S[k].depth);
            ok(first < 0, what,
               "fx_chan_block and fx_chan_tick have drifted apart");
        }
    }
}

/* --- the insert resonator's tuning, against docs/dsp/COMB.md claim R1 -----
 *
 * SL_RESO is the one block in the voice that claims to TRACK THE NOTE, and
 * the unit it tracks in is not the unit the filter's tuning table is indexed
 * in: fm1_tpt_set_pitch takes a CUTOFF KNOB POSITION, and the table offsets
 * position p to MIDI note p + FM1_TPT_CUT_OFFSET so a fully open lowpass
 * clears the audio band (FILTER.md 2.5). Handing it the voice's raw pitch
 * therefore tunes the resonator a minor sixth above the note it advertises --
 * COMB.md 7 gap 4, measured at +7.994 to +8.004 semitones over five octaves.
 *
 * The tolerance is COMB.md's own: R1 / A17 says +-5 cents, which is where a
 * sustained tone starts beating audibly against its own excitation (2.2). It
 * is not widened here for any reason; 800 cents is 160 times it.
 *
 * Measured the same way the voice filter is, one block at a time with a sine
 * at a known bin, because a resonator peak is a frequency and not a state:
 * anything that re-breaks the tuning -- a second raw-pitch caller, a changed
 * offset, a regenerated table -- moves the peak and fails here. */
#define RESO_RES 127        /* the sharpest peak, so its position is defined */
#define RESO_AMP 512.0      /* QUIET: +32 dB of Q on 512 is still under Q15 */
#define RESO_Q   40.0       /* what RES 127 asks for, fm1_tpt_res_k */

/* Gain in dB at EXACTLY hz, through a slot in RESO with OFFSET centred.
 *
 * Not svf_gain's whole-periods-in-a-window DFT, and the difference matters
 * here: that window is capped at 8192 samples, so at the bottom of the
 * keyboard its bins are 5.4 Hz apart -- 143 cents at note 36 -- and a sweep
 * through them staircases. A peak cannot be located to five cents on a grid
 * whose rungs are a semitone and a half apart. So the drive frequency is
 * exact and the detection is quadrature against the drive's own phase, Hann
 * windowed so the image at -f cannot leak into the reading.
 *
 * Settled for eight time constants (Q/pi/f) before the window opens: at
 * RES 127 and note 36 the ring is 0.2 s, and a reading taken during the
 * attack is a reading of the attack. */
static double reso_gain(int note, double hz, int *sat)
{
    fm1_slot_t s;
    long tau = (long)(RESO_Q * SVF_SR / (M_PI * hz));
    long settle = 8 * tau, M = 8192;
    double re = 0.0, im = 0.0, wsum = 0.0;

    if (settle > 200000) settle = 200000;

    fm1_slot_init(&s);
    fm1_slot_set_type(&s, SL_RESO);
    fm1_slot_set_p1(&s, 64);                    /* OFFSET at its detent */
    fm1_slot_set_p2(&s, RESO_RES);
    fm1_slot_set_key(&s, (int16_t)(note * 128), 0);

    for (long i = 0; i < settle + M; i++) {
        double ph = 2.0 * M_PI * hz * (double)i / SVF_SR;
        long q = lround(RESO_AMP * sin(ph));
        int32_t y = fm1_slot_tick(&s, (q15_t)q);
        if (sat && (y >= 32767 || y <= -32768)) *sat = 1;
        if (i >= settle) {
            double w = 0.5 - 0.5 * cos(2.0 * M_PI * (double)(i - settle)
                                       / (double)M);
            re   += w * (double)y * cos(ph);
            im   += w * (double)y * sin(ph);
            wsum += w;
        }
    }
    return 20.0 * log10((2.0 * sqrt(re * re + im * im) / wsum + 1e-12)
                        / RESO_AMP);
}

/* Where the peak actually is, in CENTS from the note, by sweep and refine:
 * +-1200 cents at 20, then +-20 at 2, then +-2 at a half. The coarse step is
 * finer than the peak is wide (Q = 40 is 43 cents between its own -3 dB
 * points), so the first pass cannot step over it. */
static double reso_peak_cents(int note, int *sat)
{
    double f0 = 440.0 * pow(2.0, (note - 69) / 12.0);
    static const double STEP[3] = { 20.0, 2.0, 0.5 };
    static const double SPAN[3] = { 1200.0, 20.0, 2.0 };
    double at = 0.0;

    for (int pass = 0; pass < 3; pass++) {
        double best = -1e9, centre = at;
        for (double c = centre - SPAN[pass]; c <= centre + SPAN[pass] + 1e-9;
             c += STEP[pass]) {
            double hz = f0 * pow(2.0, c / 1200.0);
            if (hz > 0.45 * SVF_SR || hz < 20.0) continue;
            double db = reso_gain(note, hz, sat);
            if (db > best) { best = db; at = c; }
        }
    }
    return at;
}

static void test_reso_tracks_the_note(void)
{
    char what[96], why[160];
    int sat = 0;

    printf("\nslot resonator tuning (docs/dsp/COMB.md R1 / A17)\n");

    /* --- R1 / A17: the peak sits on the note, +-5 cents, at every note ----
     *
     * Ten notes over five octaves, because the fault this test exists for is
     * a CONSTANT offset and a constant offset is only recognisable as one
     * when it is the same at the bottom of the keyboard as at the top
     * (COMB.md 6: "a constant cents error across octaves identifies the
     * class"). A per-octave error would be a different bug entirely. */
    {
        double worst = 0.0;
        int wn = 36, bad = 0;

        for (int note = 36; note <= 90; note += 6) {
            double c = reso_peak_cents(note, &sat);
            if (fabs(c) > fabs(worst)) { worst = c; wn = note; }
            if (fabs(c) > 5.0) bad++;
        }
        printf("    A17 RES %d: worst %+.1f cents at note %d, %d of 10 notes "
               "outside +-5\n", RESO_RES, worst, wn, bad);
        snprintf(what, sizeof what,
                 "R1: the peak sits on the note within +-5 cents");
        snprintf(why, sizeof why,
                 "%+.1f cents (%+.2f semitones) at note %d; %d of 10 notes "
                 "are out -- a raw MIDI pitch reached a cutoff-knob setter",
                 worst, worst / 100.0, wn, bad);
        ok(!bad, what, why);
        ok(!sat, "and no reading was taken at the Q15 ceiling",
           "the slot clipped: the measurement is of the limiter, not the peak");
    }
}

/* --- WHAT A CHANGE COSTS ---------------------------------------------------
 *
 * The owner's report: "setting settings, especially in FX blocks and filters,
 * will sometimes underrun blocks ... not while not moving anything on the
 * same patch though." Steady state is fine, CHANGING is not -- so the faults
 * are in the setters, and they are faults of cost rather than of value.
 *
 * Nothing here is a cycle count: this is a host build and a host cannot be
 * asked what a pi32v2 does. What it CAN assert is the behaviour the saving
 * is made of, which is the durable half anyway -- a cycle budget moves every
 * time the engine does, and "the lowpass does not scrub 32 KiB it will never
 * read" does not.
 *
 * The figures that motivated each one, from scripts/measure-change-cycles.sh
 * against a 1,393,152-instruction block:
 *
 *     the 32 KiB line clear          49,155  ->  24,580   3.53% -> 1.76%
 *     loading a line-less type       68,822  ->   2,925   4.94% -> 0.21%
 *     loading a DELAY on a used line ~71,000 ->  26,178   ~5.1% -> 1.88%
 *     loading a REVERB on a used line ~98,000 -> 26,274   ~7.0% -> 1.89%
 *     a rack cascade resonance solve  4,883  ->       0   when RES has not moved
 *     a voice cascade resonance solve 3,970  ->       0   likewise, x6 filters
 *
 * and the device has measured about twice the emulator's instruction count,
 * against a steady-state peak of 96% (docs/MEASUREMENTS.md). The margin a gesture
 * has to fit inside is four points.
 */
static void test_change_cost(void)
{
    static fm1::fx_rack_t rk;
    printf("\nwhat a parameter change costs (the pop report)\n");

    fm1::fx_rack_init(&rk);
    fm1::fx_chan_t *c = &rk.ch[0];

    /* C1. THE CLEAR IS OWED, NOT AUTOMATIC.
     *
     * Seven of the ten effect types never read `line`. Scrubbing 32 KiB to
     * hand one of them a clean buffer costs the most expensive thing a knob
     * can cause and buys nothing -- and the ALGORITHM encoder walks past all
     * seven on the way to the three that do. */
    for (uint32_t i = 0; i < FM1_FX_LINE; i++) c->line.s16[i] = (int16_t)(i | 1);
    c->line_dirty = 1;
    fm1::fx_chan_set_type(c, FX_LP);
    {
        uint32_t bad = 0;
        for (uint32_t i = 0; i < FM1_FX_LINE; i++)
            if (c->line.s16[i] != (int16_t)(i | 1)) bad++;
        ok(bad == 0,
           "C1: LOWPASS does not scrub a buffer it will never read",
           "a type that reads no delay line still clears 32 KiB of one");
    }

    /* C2. AND IT IS STILL OWED WHERE IT WAS. The clear exists because a
     * delay switched on into a reverb's leftovers would replay them. Cheaper
     * must not mean absent: this is the invariant, not the optimisation. */
    fm1::fx_chan_set_type(c, FX_DELAY);
    {
        uint32_t bad = 0;
        for (uint32_t i = 0; i < FM1_FX_LINE; i++)
            if (c->line.s16[i] != 0) bad++;
        ok(bad == 0,
           "C2: DELAY still clears what another effect left behind",
           "a delay inherited stale samples and will replay them");
    }

    /* C3. AND NOT TWICE. A line nothing has written since it was zeroed is
     * already clean, whoever loads it next. */
    {
        static fm1::fx_chan_t f;
        fm1::fx_chan_init(&f);
        ok(f.line_dirty == 0, "C3: a fresh channel knows its line is clean",
                              "a fresh channel believes its line is dirty");
        f.line.s16[7] = 0x1234;         /* survives iff no clear happened */
        fm1::fx_chan_set_type(&f, FX_DELAY);
        ok(f.line.s16[7] == 0x1234,
           "    and a clean line is not cleared a second time",
           "a line that was already silent was scrubbed again");
    }

    /* C4. THE DIRT SURVIVES THE TYPES THAT DO NOT CLEAN IT. Passing a used
     * delay through a filter and back to a delay must still clear -- the
     * filter did not wash the buffer on the way past. */
    c->line.s16[123] = 0x4321;
    fm1::fx_chan_set_type(c, FX_CRUSH);
    fm1::fx_chan_set_type(c, FX_WIDTH);
    ok(c->line_dirty == 1,
       "C4: the line stays marked dirty across the types that ignore it",
       "a used line was forgotten about and will be replayed");
    fm1::fx_chan_set_type(c, FX_VERB);
    ok(c->line.s16[123] == 0,
       "    so the next effect that reads it still gets silence",
       "a reverb loaded on top of a delay's samples");

    /* C5. NOTHING A PLAYER SET MOVED. The controls and the cables used to be
     * saved, reset and restored around a full fx_chan_init; they are simply
     * never reset now. Same outcome, and this is what says so. */
    {
        static fm1::fx_chan_t g;
        fm1::fx_chan_init(&g);
        g.dest[0] = DEST_OUT; g.gain[0] = 99;
        fm1::fx_chan_set_slot_q8(&g, 0, 40 << 8);       /* MIX */
        fm1::fx_chan_set_p1_q8(&g, (100 << 8) + 77);    /* with a fraction */
        fm1::fx_chan_set_p2(&g, 33);
        fm1::fx_chan_set_slot_q8(&g, 5, 110 << 8);      /* a slot nothing reads */
        fm1::fx_chan_set_type(&g, FX_DELAY);
        ok(g.dest[0] == DEST_OUT && g.gain[0] == 99,
           "C5: the cables survive a type change",
           "a type change unplugged the channel");
        ok(g.p1 == 100 && g.p1_q8 == (100 << 8) + 77 &&
           g.p2 == 33 && g.mix == 40 && g.p[5] == 110,
           "    and so do the controls, fraction included",
           "a control moved when only the type was asked to");
        ok(g.type == FX_DELAY && g.fb == (33 * 122) / 127,
           "    and the new effect is derived from them",
           "the delay's feedback did not follow the P2 the player had set");
    }

    /* C6. AND THE REVERB'S SLOTS ARE STILL REPLAYED. They go through
     * fx_chan_set_slot_as now, because the type is published LAST -- an
     * audio interrupt must never see a reverb with no geometry loaded -- so
     * the dispatcher is told which effect it is configuring rather than
     * reading a c->type that has not been written yet. If that argument were
     * wrong the room would load at its default and the decay with it. */
    {
        static fm1::fx_chan_t h;
        fm1::fx_chan_init(&h);
        fm1::fx_chan_set_slot_q8(&h, 2, 110 << 8);      /* DECAY, before */
        fm1::fx_chan_set_type(&h, FX_VERB);
        ok(h.rv_dcy == 110 && h.rv_krt == fm1::fm1_rv_krt(110),
           "C6: a reverb loads with the DECAY the player had set",
           "the reverb's slots were replayed against the wrong type");
    }

    /* C7. THE RESONANCE SOLVE RUNS WHEN RESONANCE MOVES, AND NOT OTHERWISE.
     *
     * At 24 dB it is five integer square roots and two reciprocals, and the
     * modulation matrix pushes the setter EVERY BLOCK for as long as a row
     * is live -- including every block a slow LFO spends sitting on one
     * value. Poisoning the cached constants and checking they are still
     * poisoned is how "it did not run" is asserted without a cycle counter.
     */
    {
        fm1::fm1_filter_t f;
        fm1::fm1_filter_init(&f);
        fm1::fm1_filter_set_mode(&f, F_LP);
        fm1::fm1_filter_set_poles(&f, FP_24);
        fm1::fm1_filter_set_res(&f, 90);
        int32_t k0 = f.casc_k, g0 = f.casc_g;

        f.casc_k = 0; f.casc_g = 0;
        fm1::fm1_filter_set_res(&f, 90);
        ok(f.casc_k == 0 && f.casc_g == 0,
           "C7: an unchanged RESONANCE does not re-solve the voice cascade",
           "a routed-but-still LFO pays the cascade solve every block");

        fm1::fm1_filter_set_res(&f, 91);
        ok(f.casc_k != 0 && f.casc_k != k0 && f.casc_g != g0,
           "    and a changed one still does",
           "the guard swallowed a resonance move: the filter is stuck");

        /* THE GUARD IS ON set_res AND NOT ON set_res_raw, because SLOPE
         * re-enters the solve at an UNCHANGED resonance on purpose -- a
         * cascade is damped and tuned differently from a single section. */
        fm1::fm1_filter_set_poles(&f, FP_12);
        ok(f.casc_g == (1 << 24),
           "    while SLOPE still re-solves at an unchanged RESONANCE",
           "the guard reached set_res_raw and SLOPE stopped re-deriving");
    }

    /* C8. THE SAME TWO HALVES ON THE RACK'S FILTER, where the matrix pushes
     * through fx_chan_set_slot_q8 and bypasses the byte compare that
     * ApplyGlobal does for a knob. P2 has no fraction on this type -- the
     * setter takes the byte and nothing else -- so an unchanged byte is a
     * solve already done. */
    {
        static fm1::fx_chan_t q;
        fm1::fx_chan_init(&q);
        fm1::fx_chan_set_type(&q, FX_LP);
        fm1::fx_chan_set_p3(&q, 120);                   /* 24 dB */
        fm1::fx_chan_set_p2(&q, 90);
        int32_t g0 = q.casc_g;

        q.casc_g = 0;
        fm1::fx_chan_set_p2_q8(&q, (90 << 8) + 200);    /* same byte */
        ok(q.casc_g == 0,
           "C8: an unchanged rack RESONANCE byte does not re-solve either",
           "a live FX modulation row re-solves the cascade every block");

        fm1::fx_chan_set_p2(&q, 91);
        ok(q.casc_g != 0 && q.casc_g != g0,
           "    and a changed one still does",
           "the rack guard swallowed a resonance move");
    }
}

/* --- THE MAIN LOOP MAY NOT TOUCH THE ENGINE WHILE IT IS RENDERING ---------
 *
 * The owner's report: "menu changes and rendering in some menus still feels
 * like the main sample zapper" -- single-sample artefacts on changing a menu
 * or a parameter, with the SCHEDULE measured healthy (zero late blocks, ten
 * ticks of ISR entry lag, the 10 kHz tick at 1.6% of a block). A starved
 * interrupt does not sound like that; one block built out of a half-written
 * structure does.
 *
 * SetParam, SetGlobal, NudgeParam and NudgeGlobal used to call ApplyParam /
 * ApplyGlobal DIRECTLY whenever the parameter was not smoothed -- which is
 * every ENUM: ALGORITHM, a filter SLOPE, an FX TYPE, a reverb ROOM, CRUSH
 * BITS. Those applies re-point reverb line bases, clear the filter stages a
 * new pole count does not use and reallocate slot state. They ran from the
 * MAIN LOOP, unlocked, while the audio interrupt could land on any
 * instruction of them and render the rest of its block out of the wreckage.
 *
 * WHAT A HOST CAN AND CANNOT SAY ABOUT THAT.
 *
 * There is no interrupt here, so the instruction-level interleaving cannot
 * be reproduced, and there is no seam inside Drone::Render to inject one
 * at: Render chunks by FM1_BLOCK and every call is therefore a block
 * boundary. A half-and-half render is two blocks, not one interrupted one.
 *
 * So this does not try to catch the interleaving. It asserts the CONDITION
 * FOR IT, which is strictly stronger and does not depend on where a test
 * can place a preemption: a Set or a Nudge must write NOTHING that the
 * renderer reads. If the main loop never touches a DSP structure then there
 * is no interleaving to go wrong, at any granularity, on any schedule.
 *
 * The other half matters just as much and is what a careless fix breaks:
 * the change must still LAND, at the next block boundary, in one step, and
 * never be dropped.
 */

/* One sounding voice through a 12 dB lowpass. Nothing slewing (SnapParams),
 * nothing modulating (FM and MOD centred kills the drift, the matrix is
 * unrouted at Init), so the only thing that can move the output or the
 * state is a parameter apply. */
static void boundary_rig(fm1::Drone &d)
{
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 1; v < FM1_VOICES; v++) d.SetGate(v, 0);
    d.SetParam(0, P_LEVEL, 110);
    d.SetParam(0, P_PAN, 64);
    d.SetParam(0, P_DETUNE, 50);        /* centre: no offset */
    d.SetParam(0, P_FM, 64);            /* drift off: deterministic */
    d.SetParam(0, P_MOD, 64);
    d.SetParam(0, P_F1_TYPE, F_LP);
    d.SetParam(0, P_F1_CUT, 70);
    d.SetParam(0, P_F1_RES, 100);
    d.SetParam(0, P_F1_POLE, FP_12);
    d.SetParam(0, P_F2_TYPE, F_OFF);
    d.SetGate(0, 1);
    d.NoteOn(0, 45);
    d.SnapParams();
}

static void mb_zero(int16_t *b, uint32_t frames)
{
    for (uint32_t i = 0; i < frames * 2u; i++) b[i] = 0;
}

static void mb_block(fm1::Drone &d, int16_t *b)
{
    mb_zero(b, FM1_BLOCK);
    d.Render(b, FM1_BLOCK);
}

static int mb_differs(const int16_t *a, const int16_t *b, uint32_t frames)
{
    for (uint32_t i = 0; i < frames * 2u; i++) if (a[i] != b[i]) return 1;
    return 0;
}

/* EVERYTHING THE RENDERER READS that a test can see: the value in force for
 * every voice parameter and every global, plus the derived state of all four
 * effect channels -- the type, the reverb geometry, the cascade pole count,
 * the delay's tap ratio and the crusher's step, which are the four things
 * the enum slots resolve to and the four an apply rewrites. Summed into one
 * number, because the question is only ever "did any of it move". */
static uint32_t mb_state_hash(const fm1::Drone &d)
{
    uint32_t h = 2166136261u;
    uint32_t add[FM1_FX_CHANS * 5];
    uint32_t n = 0;

    for (uint8_t v = 0; v < FM1_VOICES; v++)
        for (uint8_t i = 0; i < NPARAM; i++)
            h = (h ^ d.CurrentParam(v, i)) * 16777619u;
    for (fm1_gidx_t i = 0; i < NGPARAM; i++)
        h = (h ^ d.CurrentGlobal(i)) * 16777619u;
    for (uint8_t c = 0; c < FM1_FX_CHANS; c++) {
        const fm1::fx_chan_t &x = d.FxChan(c);
        add[n++] = x.type;
        add[n++] = (uint32_t)x.rv_geo;
        add[n++] = (uint32_t)x.poles;
        add[n++] = (uint32_t)x.d_rmul;
        add[n++] = (uint32_t)x.cr_step;
    }
    for (uint32_t i = 0; i < n; i++) h = (h ^ add[i]) * 16777619u;
    return h;
}

/* Every kind the smoothing predicate excludes, reached through the call the
 * firmware actually makes. Four of them -- ROOM, FXPOLE, DMODE and BITS --
 * are the ones added to the unsmoothed set deliberately, because walking an
 * enum re-selected a reverb's geometry three times per knob turn; they must
 * stay unsmoothed AND stop being applied by the main loop, which is the
 * whole point of this test. */
static void mb_touch_every_enum(fm1::Drone &d)
{
    d.SetParam(0, P_SHAPE, 7);                      /* K_SHAPE: ALGORITHM */
    d.SetParam(0, P_F1_TYPE, F_NOTCH);              /* K_FTYPE  */
    d.SetParam(0, P_F1_POLE, FP_24);                /* K_POLES: SLOPE */
    d.SetParam(0, P_SL(0, P_SL_TYPE), SL_COMB);     /* K_SLOT   */
    d.SetParam(0, P_OUT2_DEST, DEST_FX2);           /* K_DEST   */
    d.SetGlobal(G_FX(1, G_FX_TYPE), FX_VERB);       /* K_FXTYPE */
    d.SetGlobal(G_FX(0, G_FX_P(2)), 100);           /* ROOM on channel 0 */
    d.SetGlobal(G_LFO(0, G_LFO_POL), LFP_NEG);      /* K_LFOPOL */
    d.SetGlobal(G_EN(0, G_EN_TRIG), ENT_V3);        /* K_ENTRIG */
    d.NudgeGlobal(G_MD(0, G_MD_TGT), 3, 1);         /* K_MODTGT, the encoder */
}

static void test_no_mid_block_apply(void)
{
    static fm1::Drone V, N;
    static int16_t vb[FM1_BLOCK * 2], nb[FM1_BLOCK * 2];
    int b;

    printf("\na parameter change may not reach a block already under way\n");

    boundary_rig(V);
    boundary_rig(N);
    for (b = 0; b < 12; b++) { mb_block(V, vb); mb_block(N, nb); }

    /* The rig has to be deterministic or nothing below means anything. */
    ok(!mb_differs(vb, nb, FM1_BLOCK) &&
       mb_state_hash(V) == mb_state_hash(N),
       "two identically set up engines are the same engine",
       "the rig is not deterministic");

    /* --- M1. THE RACE ITSELF. Ten parameter changes, one of every
     * unsmoothed kind, made exactly where the firmware makes them: from the
     * main loop, with the audio interrupt live. Not one of them may put
     * anything into force.
     *
     * This is the assertion that generalises. M2 and M3 below can only
     * observe what a block boundary exposes; this one says there is nothing
     * for an interrupt to land in the middle of in the first place. */
    {
        uint32_t before = mb_state_hash(V);
        mb_touch_every_enum(V);
        ok(mb_state_hash(V) == before,
           "M1: no Set or Nudge puts anything into force outside a render",
           "the main loop mutated DSP state the audio interrupt reads: an "
           "interrupt landing inside one of those applies renders a block "
           "from a half-written structure, and that is the click");
        ok(V.GetParam(0, P_SHAPE) == 7 &&
           V.GetGlobal(G_FX(1, G_FX_TYPE)) == FX_VERB,
           "    while the screen still reads back what was asked for",
           "the target did not move, so the UI would show stale values");
    }

    /* --- M2. AND THE BLOCK ALREADY SET UP IS THE OLD ONE. The render that
     * follows a change made "during" it -- the nearest a host gets to the
     * preemption -- must be identical to the one the untouched engine
     * produces, because nothing the main loop did reached the engine. */
    ok(!mb_differs(vb, nb, FM1_BLOCK),
       "M2: the block in the buffer is untouched by the changes",
       "a change reached audio that had already been rendered");

    /* --- M3. AND IT LANDS, at the next boundary, exactly once, with none
     * of it dropped. A fix that merely swallowed the change would pass M1.
     *
     * FM1_APPLY_PER_BLOCK of them per block: the applies moved into the
     * audio interrupt, where the margin over a 96% steady state is four
     * points, so the drain is budgeted. Nothing is lost -- the bits are
     * state, not a queue -- so ten changes need ceil(10/cap) blocks. */
    {
        uint32_t need = (10u + FM1_APPLY_PER_BLOCK - 1u) / FM1_APPLY_PER_BLOCK;
        uint32_t landed_at = 0;

        for (uint32_t k = 0; k < need + 4u; k++) {
            mb_block(V, vb);
            if (!landed_at &&
                V.CurrentParam(0, P_SHAPE) == 7 &&
                V.CurrentParam(0, P_F1_TYPE) == F_NOTCH &&
                V.CurrentParam(0, P_F1_POLE) == FP_24 &&
                V.CurrentParam(0, P_SL(0, P_SL_TYPE)) == SL_COMB &&
                V.CurrentParam(0, P_OUT2_DEST) == DEST_FX2 &&
                V.CurrentGlobal(G_FX(1, G_FX_TYPE)) == FX_VERB &&
                V.FxChan(1).type == FX_VERB &&
                V.CurrentGlobal(G_LFO(0, G_LFO_POL)) == LFP_NEG &&
                V.CurrentGlobal(G_EN(0, G_EN_TRIG)) == ENT_V3)
                landed_at = k + 1;
        }
        printf("    ten changes of ten kinds, %u per block: all in force "
               "after %u block%s (budget allows %u)\n",
               (unsigned)FM1_APPLY_PER_BLOCK, (unsigned)landed_at,
               landed_at == 1 ? "" : "s", (unsigned)need);
        ok(landed_at != 0 && landed_at <= need,
           "M3: every change lands, inside the budget, none dropped",
           "a parameter the player set never reached the engine, or the "
           "drain is trickling slower than it is budgeted for");
    }

    /* --- M4. THE COMMON CASE IS ONE CHANGE, AND ONE CHANGE IS ONE BLOCK.
     * A cap that made a single knob detent take two blocks would be lag the
     * player can feel; 5.8 ms is under the 60 ms repaint coalescing in
     * drone.c and 11.6 ms is not comfortably. */
    {
        mb_block(N, nb);
        N.SetParam(0, P_F1_POLE, FP_24);
        ok(N.CurrentParam(0, P_F1_POLE) == FP_12,
           "M4: a single SLOPE change is still not applied by the main loop",
           "the cheap path skipped the queue");
        mb_block(N, nb);
        ok(N.CurrentParam(0, P_F1_POLE) == FP_24,
           "    and one block puts it in force",
           "a single change took more than one block");
        mb_block(N, nb);
        ok(N.CurrentParam(0, P_F1_POLE) == FP_24,
           "    and nothing moves it again afterwards",
           "an accumulator is still walking the enum");
    }

    /* --- M5. THE AUDIO FOLLOWS. A change that lands in the state but not
     * in the sound is a different bug with the same symptom. */
    {
        static fm1::Drone A, B;
        static int16_t ab[FM1_BLOCK * 2], bb[FM1_BLOCK * 2];

        boundary_rig(A);
        boundary_rig(B);
        for (b = 0; b < 12; b++) { mb_block(A, ab); mb_block(B, bb); }
        A.SetParam(0, P_F1_POLE, FP_24);
        mb_block(A, ab);
        mb_block(B, bb);
        ok(mb_differs(ab, bb, FM1_BLOCK),
           "M5: and the audio of that block followed the change",
           "the slope reads 24 dB but the filter is still rendering 12");
    }

    /* --- M6. A PATCH LOAD IS NOT A KNOB TURN. patch_apply (drone.c) writes
     * all 308 globals and 62 parameters per voice and then calls SnapParams.
     * At FM1_APPLY_PER_BLOCK a block that would be hundreds of blocks of a
     * patch arriving in pieces, so SnapParams still lands everything itself
     * and clears what is owed behind it. */
    {
        static fm1::Drone d;
        int unlanded = 0;

        boundary_rig(d);
        for (uint8_t i = 0; i < NPARAM; i++)
            d.SetParam(0, i, FM1_PDEF[i].max);
        for (fm1_gidx_t i = 0; i < NGPARAM; i++)
            d.SetGlobal(i, FM1_GDEF[i].def);
        d.SnapParams();

        for (uint8_t i = 0; i < NPARAM; i++)
            if (d.CurrentParam(0, i) != d.GetParam(0, i)) unlanded++;
        for (fm1_gidx_t i = 0; i < NGPARAM; i++)
            if (d.CurrentGlobal(i) != d.GetGlobal(i)) unlanded++;
        printf("    after SnapParams, %d of %d parameters are not in force\n",
               unlanded, NPARAM + NGPARAM);
        ok(unlanded == 0,
           "M6: SnapParams still lands a whole patch without rendering",
           "a patch load now trickles into the engine block by block");

        /* And it left nothing owed, or the first hundred blocks after every
         * patch load would spend their budget re-applying what is already
         * in force. One block with nothing pending must change nothing. */
        {
            uint32_t h = mb_state_hash(d);
            static int16_t buf[FM1_BLOCK * 2];
            mb_block(d, buf);
            ok(mb_state_hash(d) == h,
               "    and left nothing pending behind it",
               "the drain is re-applying a patch that is already in force");
        }
    }
}

/* --- a NOTE may not reach a block already under way -------------------------
 *
 * The other half of the seam above, and the half that fires on every note
 * rather than only when a menu is touched.
 *
 * NoteOn, NoteOff, SetGate and Strike used to write, FROM THE MAIN LOOP:
 * DroneVoice::note, ::gate, ::pitch_now, ::strikes, the VCA envelope's gate
 * and stage, the oscillator's pitch and its strike flag, and -- through
 * ApplyPitch -- both filters' key and both slots' key and comb delay. The
 * audio interrupt was free to land on any instruction of that and render the
 * rest of its block through a structure half way between two notes. N0 below
 * measures what that is worth as a waveform discontinuity.
 *
 * WHAT A HOST CAN AND CANNOT SAY, exactly as test_no_mid_block_apply says it:
 * there is no interrupt here and no seam inside Drone::Render to inject one
 * at, so the instruction-level interleaving cannot be reproduced. What is
 * asserted instead is the CONDITION for it -- a note call must write NOTHING
 * the renderer reads -- which is strictly stronger and does not depend on
 * where a test can place a preemption.
 *
 * And the other half, which a careless fix breaks: the note must still LAND,
 * at the next boundary, exactly once, in the order it was played, with the
 * strikes counter and the edge-only gate behaving as they did.
 */

/* Everything a note event writes that the renderer reads and a test can
 * reach. Summed, because the question is only ever "did any of it move".
 *
 * Deliberately NOT the same set as mb_state_hash: that one watches p[] and
 * the effect channels, which a note never touches, and watches none of
 * this. A note that mutated the engine would have slipped straight past it. */
static uint32_t nb_note_hash(const fm1::Drone &d)
{
    uint32_t h = 2166136261u;
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        const fm1::DroneVoice &x = d.VoiceState(v);
        h = (h ^ (uint32_t)(uint16_t)x.note)       * 16777619u;
        h = (h ^ (uint32_t)x.gate)                 * 16777619u;
        h = (h ^ (uint32_t)x.strikes)              * 16777619u;
        h = (h ^ (uint32_t)(uint16_t)x.pitch_base) * 16777619u;
        h = (h ^ (uint32_t)x.pitch_now)            * 16777619u;
        h = (h ^ (uint32_t)x.env.gate)             * 16777619u;
        h = (h ^ (uint32_t)x.env.stage)            * 16777619u;
        h = (h ^ (uint32_t)x.env.level)            * 16777619u;
        for (uint8_t f = 0; f < FM1_FILTERS; f++)
            h = (h ^ (uint32_t)(uint16_t)x.f[f].key) * 16777619u;
        for (uint8_t s = 0; s < FM1_SLOTS; s++)
            h = (h ^ (uint32_t)(uint16_t)x.sl[s].key) * 16777619u;
    }
    return h;
}

/* The worst step between neighbouring samples of one channel. The signature
 * of a structure that changed under the render: a drone is a continuous
 * waveform and its sample-to-sample slope is bounded by its own bandwidth,
 * so a single large step is not a sound, it is a seam. */
static int32_t nb_worst_step(const int16_t *b, uint32_t frames)
{
    int32_t worst = 0;
    for (uint32_t i = 1; i < frames; i++) {
        int32_t s = (int32_t)b[i * 2] - (int32_t)b[(i - 1) * 2];
        if (s < 0) s = -s;
        if (s > worst) worst = s;
    }
    return worst;
}

static void test_no_mid_block_note(void)
{
    static fm1::Drone V, N;
    static int16_t vb[FM1_BLOCK * 2], nb[FM1_BLOCK * 2];
    int b;

    printf("\na note may not reach a block already under way\n");

    boundary_rig(V);
    boundary_rig(N);
    for (b = 0; b < 12; b++) { mb_block(V, vb); mb_block(N, nb); }

    ok(!mb_differs(vb, nb, FM1_BLOCK) && nb_note_hash(V) == nb_note_hash(N),
       "two identically set up engines are the same engine",
       "the rig is not deterministic");

    /* --- N0. WHAT THE ARTEFACT IS WORTH. A note applied part way through a
     * block against the same block rendered whole. Half a block, the note,
     * the other half -- which is the closest a host gets to the preemption,
     * and the exact shape the previous agent used for a parameter.
     *
     * This assertion is about the NOTE, not about the fix: it stays true
     * after it, and it is the reason the fix has to exist. A note is a
     * large discontinuity wherever it lands, so the only safe place for it
     * to land is a boundary, where the block it starts is built around it
     * instead of torn by it. */
    {
        static fm1::Drone T, C;
        static int16_t tb[FM1_BLOCK * 2], cb[FM1_BLOCK * 2];
        int32_t torn, clean;
        const uint32_t half = FM1_BLOCK / 2u;

        /* A TUNED COMB IN THE CHAIN, which is the structure a note actually
         * tears. ApplyPitch calls fm1_slot_set_key, and a comb derives its
         * DELAY LENGTH from the key: move it and the read tap jumps to a
         * different place in the line, which is a step with no slope at all.
         * The plain oscillator does not show this -- its phase is
         * continuous across a pitch change, so a bare retune is a glide,
         * not a seam. The owner plays through the combs. */
        for (uint8_t k = 0; k < 2; k++) {
            fm1::Drone &e = k ? C : T;
            boundary_rig(e);
            e.SetParam(0, P_SL(0, P_SL_TYPE), SL_COMB);
            e.SetParam(0, P_SL(0, P_SL_P1), 64);        /* unison */
            e.SetParam(0, P_SL(0, P_SL_P2), 120);       /* long tail */
            e.SetParam(0, P_SL(0, P_SL_MIX), 127);      /* all comb */
            e.SnapParams();
        }
        for (b = 0; b < 12; b++) { mb_block(T, tb); mb_block(C, cb); }

        mb_zero(tb, FM1_BLOCK);
        mb_zero(cb, FM1_BLOCK);
        T.Render(tb, half);
        T.NoteOn(0, 57);                    /* an octave up, and a strike */
        T.Render(tb + half * 2u, half);
        C.Render(cb, half);
        C.Render(cb + half * 2u, half);

        torn  = nb_worst_step(tb, FM1_BLOCK);
        clean = nb_worst_step(cb, FM1_BLOCK);
        printf("    worst neighbouring-sample step: undisturbed %ld, "
               "note applied at sample %u %ld (%ldx)\n",
               (long)clean, (unsigned)half, (long)torn,
               clean ? (long)(torn / clean) : 0L);
        printf("    the step AT sample %u itself: undisturbed %ld, "
               "note applied %ld\n", (unsigned)half,
               (long)(cb[half * 2] - cb[(half - 1) * 2]),
               (long)(tb[half * 2] - tb[(half - 1) * 2]));
        ok(torn > clean * 3,
           "N0: a note applied inside a block is a step nothing else makes",
           "the rig is not loud enough or the note is not changing anything, "
           "so the rest of this test is measuring nothing");
    }

    /* --- N1. THE RACE ITSELF. Every note call the firmware makes, made
     * where drone.c makes them -- from the main loop, with the audio
     * interrupt live. Not one of them may put anything into force. */
    {
        uint32_t before = nb_note_hash(V);
        V.NoteOn(0, 57);
        V.Strike(1);
        V.SetGate(2, 1);
        V.NoteOff(0);
        ok(nb_note_hash(V) == before,
           "N1: no note call puts anything into force outside a render",
           "the main loop mutated DSP state the audio interrupt reads: an "
           "interrupt landing inside ApplyPitch renders the rest of its "
           "block through a comb whose delay moved under it, and that is "
           "the crackle on every note");
        ok(V.NoteDrops() == 0,
           "    and nothing was refused",
           "the queue overflowed on four events");
    }

    /* --- N2. AND THE BLOCK ALREADY SET UP IS THE OLD ONE. */
    ok(!mb_differs(vb, nb, FM1_BLOCK),
       "N2: the block in the buffer is untouched by the notes",
       "a note reached audio that had already been rendered");

    /* --- N3. AND IT LANDS, at the next boundary, in ONE block, exactly
     * once. Unlike a parameter the drain is not budgeted: a bit left set is
     * a parameter still owed and costs nothing to owe, while a note held
     * back is the jitter this change exists to bound. */
    {
        static fm1::Drone d;
        static int16_t buf[FM1_BLOCK * 2];
        uint8_t s0;

        boundary_rig(d);
        for (b = 0; b < 4; b++) mb_block(d, buf);
        s0 = d.VoiceState(0).strikes;

        d.NoteOn(0, 57);
        ok(d.VoiceState(0).note == 45 && d.VoiceState(0).strikes == s0,
           "N3: a single note is still not applied by the main loop",
           "the cheap path skipped the queue");
        mb_block(d, buf);
        ok(d.VoiceState(0).note == 57 && d.VoiceState(0).strikes ==
               (uint8_t)(s0 + 1u) && d.VoiceState(0).gate == 1,
           "    and one block puts it in force",
           "a single note took more than one block, or did not strike");
        mb_block(d, buf);
        ok(d.VoiceState(0).strikes == (uint8_t)(s0 + 1u),
           "    and the next block does not apply it again",
           "the drain is re-reading an entry it has already consumed");
    }

    /* --- N4. ORDER. Two notes to one voice inside a single window are two
     * events, and a note-off must not overtake the note-on in front of it
     * -- that is a voice stuck on, which is the failure a coalescing
     * bitmask would have shipped. Both directions, from one state. */
    {
        static fm1::Drone a, c;
        static int16_t ab[FM1_BLOCK * 2], cb2[FM1_BLOCK * 2];

        boundary_rig(a);
        boundary_rig(c);
        for (b = 0; b < 4; b++) { mb_block(a, ab); mb_block(c, cb2); }

        a.NoteOn(0, 60);
        a.NoteOff(0);               /* played last: the voice ends up closed */
        c.NoteOff(0);
        c.NoteOn(0, 60);            /* played last: the voice ends up open */
        mb_block(a, ab);
        mb_block(c, cb2);
        ok(a.VoiceState(0).gate == 0 && a.VoiceState(0).env.gate == 0,
           "N4: note-on then note-off leaves the voice closed",
           "the drain reordered the pair: a note-off that overtakes its "
           "note-on is a voice that never stops");
        ok(c.VoiceState(0).gate == 1 && c.VoiceState(0).env.gate == 1,
           "    and note-off then note-on leaves it open",
           "the drain reordered the pair the other way");
        /* Both notes struck either way: two events, two strikes, whatever
         * the gate did. */
        ok(a.VoiceState(0).strikes == c.VoiceState(0).strikes,
           "    and both orders struck the voice the same number of times",
           "an event was coalesced away");
    }

    /* --- N5. THE STRIKES COUNTER. NoteOn bumps it; SetGate must not --
     * mute and solo move the gate without a note existing, and the
     * modulation envelopes retrigger off this counter in DRONE mode where
     * the gate never falls. */
    {
        static fm1::Drone d;
        static int16_t buf[FM1_BLOCK * 2];
        uint8_t s0;

        boundary_rig(d);
        for (b = 0; b < 4; b++) mb_block(d, buf);
        s0 = d.VoiceState(0).strikes;

        d.SetGate(0, 0);
        d.SetGate(0, 1);
        d.Strike(0);
        mb_block(d, buf);
        ok(d.VoiceState(0).strikes == s0,
           "N5: SetGate and Strike still do not strike the note counter",
           "a mute or a HIT now retriggers every modulation envelope bound "
           "to the voice");
        d.NoteOn(0, 45);
        mb_block(d, buf);
        ok(d.VoiceState(0).strikes == (uint8_t)(s0 + 1u),
           "    and NoteOn still does",
           "the modulation envelopes can no longer see a note in DRONE mode");
    }

    /* --- N6. apply_gates(), WHICH IS WHAT THE FIRMWARE ACTUALLY CALLS and
     * which this change may not edit. It loops every voice and calls
     * SetGate for each on every key press, every MUTE and every SOLO, so
     * the edge test is what stops it restarting the ATTACK of the voices
     * you did not touch. That test moved from SetGate into the drain --
     * same test, same byte, other side of the seam -- so this is the
     * assertion that it survived the move.
     *
     * A LOW SUSTAIN AND A SLOW ATTACK, because at the shipped SUSTAIN of
     * 127 a spurious re-gate is a step of zero and invisible, which is
     * exactly how it hid the first time. */
    {
        static fm1::Drone d;
        static int16_t buf[FM1_BLOCK * 2];
        uint8_t stage_before;

        boundary_rig(d);
        d.SetParam(0, P_SUSTAIN, 20);
        d.SetParam(0, P_ATTACK, 52);        /* ~60 ms: longer than a block */
        d.SnapParams();
        d.NoteOn(0, 45);
        for (b = 0; b < 40; b++) mb_block(d, buf);
        stage_before = d.VoiceState(0).env.stage;

        /* apply_gates, verbatim: every voice, unconditionally. Voice 0 is
         * already audible, so nothing about it may move. */
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, v == 0 ? 1 : 0);
        mb_block(d, buf);
        ok(stage_before == ENV_SUSTAIN &&
           d.VoiceState(0).env.stage == ENV_SUSTAIN,
           "N6: apply_gates over every voice does not re-gate a sounding one",
           "the edge test did not survive the move into the drain: every "
           "key press now swells the whole bed");

        /* And the voice it DOES change still changes. */
        d.SetGate(0, 0);
        mb_block(d, buf);
        ok(d.VoiceState(0).gate == 0 && d.VoiceState(0).env.gate == 0,
           "    and a real edge still reaches the envelope",
           "the edge test is swallowing changes, so MUTE does nothing");
    }

    /* --- N7. THE RELEASING MODES STILL RELEASE. The engine releases on a
     * note-off in every mode -- it is drone.c's voice_releases() that
     * decides whether to send one, and DRONE's "ignore the note-off" lives
     * there and not here. What this file owes that decision is that a
     * note-off, when it IS sent, still reaches the envelope. */
    {
        for (uint8_t m = 0; m < ENV_M_NMODES; m++) {
            static fm1::Drone d;
            static int16_t buf[FM1_BLOCK * 2];
            char what[64];

            boundary_rig(d);
            d.SetParam(0, P_ENV_MODE, m);
            d.SetParam(0, P_RELEASE, 60);
            d.SnapParams();
            d.NoteOn(0, 45);
            for (b = 0; b < 20; b++) mb_block(d, buf);
            d.NoteOff(0);
            mb_block(d, buf);
            snprintf(what, sizeof what,
                     "N7: %s still releases on a note-off",
                     FM1_ENVMODE_NAME[m]);
            ok(d.VoiceState(0).env.stage == ENV_RELEASE &&
               d.VoiceState(0).env.gate == 0, what,
               "the note-off did not reach the envelope");
        }
    }

    /* --- N8. A PATCH LOAD. patch_apply (drone.c) calls note_on for every
     * voice, then SnapParams, then apply_gates -- so SnapParams runs with
     * notes already queued and must not swallow them, and the gates that
     * follow must land on the notes rather than ahead of them. */
    {
        static fm1::Drone d;
        static int16_t buf[FM1_BLOCK * 2];
        int wrong = 0;

        d.Init();
        for (uint8_t v = 0; v < FM1_VOICES; v++)
            d.NoteOn(v, (uint8_t)(40 + v * 5));
        d.SnapParams();
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, 1);
        mb_block(d, buf);
        for (uint8_t v = 0; v < FM1_VOICES; v++)
            if (d.VoiceState(v).note != (int16_t)(40 + v * 5) ||
                d.VoiceState(v).gate != 1 ||
                d.VoiceState(v).strikes != 1)
                wrong++;
        ok(wrong == 0,
           "N8: a patch load lands every voice's note and gate in one block",
           "SnapParams ate the queued notes, or the gates landed first");
    }

    /* --- N9. THE QUEUE IS BIGGER THAN ANY BLOCK CAN FILL IT.
     *
     * 152 MIDI messages can reach drone.c between two drains -- 96 arriving
     * over the 6 USB frames a 5.805 ms block spans, plus the 56 EP1_ROOM
     * allows the ring to be holding when the window opens -- and each of
     * those costs at most one note call plus apply_gates' FM1_VOICES
     * SetGates. The bound is the burst this pushes; it must not drop, and
     * the drain must clear all of it in the one block. */
    {
        static fm1::Drone d;
        static int16_t buf[FM1_BLOCK * 2];
        const uint32_t burst = 152u * (1u + FM1_VOICES);

        boundary_rig(d);
        mb_block(d, buf);
        for (uint32_t i = 0; i < burst; i++) {
            if ((i & 3u) == 0) d.NoteOn(0, (uint8_t)(40 + (i & 7u)));
            else               d.SetGate((uint8_t)(i % FM1_VOICES), 1);
        }
        printf("    worst burst between two drains is %u entries, "
               "the queue holds %u\n", (unsigned)burst, (unsigned)FM1_NQ);
        ok(burst <= FM1_NQ,
           "N9: the worst burst fits, so overflow is unreachable",
           "the sizing arithmetic no longer covers the arrival rate");
        ok(d.NoteDrops() == 0,
           "    and nothing was refused",
           "the queue overflowed below its own bound");
        mb_block(d, buf);
        ok(d.VoiceState(0).note == (int16_t)(40 + ((burst - 4u) & 7u)),
           "    and one block drained all of it, newest last",
           "the drain is budgeted or is losing the tail of a burst");
    }
}

/* --- VELOCITY AND KEY AS MATRIX SOURCES ----------------------------------
 *
 * The acid case, which is the case that asked for this: a bassline wants
 * velocity on a cutoff for the accent and the note number on a cutoff for
 * key tracking, and it wants them ASSIGNABLE -- so the test plays the same
 * patch through the same matrix row twice and only changes the thing the
 * source is supposed to carry.
 *
 * Measured at the filter, not at the source. test_mod_env_moves_cutoff is
 * the shape: a source that reads correctly and a cutoff that does not move
 * is the defect this family of tests exists for, so nothing here asserts on
 * ModSrc's return value and everything asserts on f[0].cut_p.
 */
static int32_t ns_cut(int src, uint8_t note, uint8_t vel)
{
    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    d.SetParam(0, P_F1_TYPE, F_LP);
    /* MID, not low: KEY is bipolar and the half of it below the centre has
     * to have somewhere to go, or a clamp at zero would hide a sign error. */
    d.SetParam(0, P_F1_CUT, 64);
    d.SetParam(0, P_GLIDE, 0);
    mod_slot(d, 0, src, mt_voice(0, MD_F1CUT), MC_LIN, 127);
    d.NoteOn(0, note, vel);
    d.SetGate(0, 1);
    d.SnapParams();
    for (int b = 0; b < 8; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
    }
    return d.VoiceState(0).f[0].cut_p;
}

static void test_note_sources(void)
{
    static int16_t buf[FM1_BLOCK * 2];

    printf("\nvelocity and key as modulation sources\n");

    /* --- S1. APPENDING, so a stored SOURCE byte still names what it named.
     * A patch saved before this change holds bytes 0..10, and every one of
     * them has to mean the source it meant -- which is the whole reason
     * PATCH_MAGIC does not move for this. Spelled as literals on purpose:
     * reading them from the macros would assert that the macros equal
     * themselves. */
    /* MD_SRC_COUNT IS DELIBERATELY NOT IN THIS LIST. The literals are the
     * thing being guarded -- byte 11 must still be VELOCITY and byte 12 must
     * still be KEY, for ever -- and the COUNT is the thing that is SUPPOSED
     * to move every time a source is appended. Pinning the count here would
     * turn every legitimate append into a failure of this test and teach
     * whoever hit it to edit the line without reading it, which is how a
     * guard stops guarding. R1 below pins the same literals and the two new
     * ones, and asks only that the count GREW. What the count has to agree
     * with -- the name table, the knob's maximum, the label set a host is
     * handed -- is asserted against the count itself, in R2 and in ui.c's
     * _Static_assert, where an append moves both sides together. */
    ok(MD_SRC_NONE == 0 && MD_SRC_LFO1 == 1 && MD_SRC_DRIFT == 5 &&
       MD_SRC_ENV == 6 && MD_SRC_EN1 == 7 &&
       MD_SRC_VEL == 11 && MD_SRC_KEY == 12 && MD_SRC_COUNT > MD_SRC_KEY,
       "S1: the new sources are APPENDED, old bytes keep their meaning",
       "a source was inserted rather than appended: every stored patch now "
       "names a different modulator and PATCH_MAGIC would have to move");

    /* --- S2. THE KNOB REACHES THEM. The bug this project already paid for
     * once: a stale maximum left five sources printable but unselectable.
     * ui.c's display clamp is _Static_assert'd against MD_SRC_COUNT; the
     * knob's maximum is a designated initializer and has to be checked
     * here. */
    {
        int bad_max = 0, bad_name = 0;
        for (int s = 0; s < FM1_MD_SLOTS; s++)
            if (FM1_GDEF[G_MD(s, G_MD_SRC)].max != MD_SRC_COUNT - 1) bad_max++;
        for (int n = 0; n < MD_SRC_COUNT; n++)
            if (!FM1_MODSRC_NAME[n] || !FM1_MODSRC_NAME[n][0]) bad_name++;
        printf("    SOURCE knob maximum %d, MD_SRC_COUNT - 1 is %d; "
               "top two names \"%s\" \"%s\"\n",
               (int)FM1_GDEF[G_MD(0, G_MD_SRC)].max, MD_SRC_COUNT - 1,
               FM1_MODSRC_NAME[MD_SRC_VEL], FM1_MODSRC_NAME[MD_SRC_KEY]);
        ok(bad_max == 0 && bad_name == 0,
           "S2: every SOURCE knob reaches every source, and all are named",
           "the maximum is stale, so the sources at the top of the list "
           "cannot be selected -- the same defect as the literal 5");
    }

    /* --- S3. THE ACID CASE. One row: SOURCE VELOCITY, TARGET V1 F1CUT,
     * LIN, full AMOUNT. Two notes, same pitch, different velocity. */
    {
        int32_t c40  = ns_cut(MD_SRC_VEL, 45, 40);
        int32_t c120 = ns_cut(MD_SRC_VEL, 45, 120);
        printf("    VEL -> V1 F1CUT: velocity 40 gives cut_p %ld, "
               "velocity 120 gives cut_p %ld (%ld apart, %ld semitones)\n",
               (long)c40, (long)c120, (long)(c120 - c40),
               (long)((c120 - c40) / 128));
        ok(c120 > c40 + 1024,
           "S3: velocity on a cutoff is an accent",
           "a hard note and a soft one reach the same cutoff: velocity is "
           "not reaching the matrix");
        /* UNIPOLAR, and the direction is the one a player expects: harder
         * is brighter at a positive AMOUNT. The quiet note must also sit
         * ABOVE the unmodulated knob is not required -- 0 is the bottom of
         * a unipolar source -- but it must not sit below it. */
        ok(c40 >= 64 * 128,
           "    and it is unipolar: a soft note never closes past the knob",
           "velocity went negative, so the source is bipolar");
    }

    /* --- S4. KEY TRACKING, and it has to PIVOT. Two notes an octave either
     * side of the centre: below it closes, above it opens. */
    {
        int32_t lo  = ns_cut(MD_SRC_KEY, MD_KEY_CENTRE - 24, 100);
        int32_t mid = ns_cut(MD_SRC_KEY, MD_KEY_CENTRE,      100);
        int32_t hi  = ns_cut(MD_SRC_KEY, MD_KEY_CENTRE + 12, 100);
        long slope  = (long)(hi - lo) / 36;     /* cut_p per semitone */
        printf("    KEY -> V1 F1CUT, centre note %d: note %d cut_p %ld, "
               "note %d cut_p %ld, note %d cut_p %ld\n",
               MD_KEY_CENTRE, MD_KEY_CENTRE - 24, (long)lo,
               MD_KEY_CENTRE, (long)mid, MD_KEY_CENTRE + 12, (long)hi);
        printf("    slope %ld cut_p per semitone, 128 would be exactly 1:1 "
               "(%ld%%)\n", slope, slope * 100 / 128);
        ok(lo < mid && mid < hi,
           "S4: key number on a cutoff tracks the keyboard",
           "the cutoff does not follow the note");
        ok(mid == 64 * 128,
           "    and it pivots about the centre, which is where it is off",
           "the centre note is not the pivot, so KEY is a transpose rather "
           "than a tracking");
        /* 63/64, because the AMOUNT byte's positive half reaches 63. */
        ok(slope >= 120 && slope <= 128,
           "    and full AMOUNT is ~100% tracking, a semitone per semitone",
           "the scale factor is not MD_KEY_Q15's 512");
    }

    /* --- S5. NEITHER SLEWS, AND THE GLIDE DOES NOT DRAG THEM.
     *
     * The decision, stated as a test: on a glide the PITCH slides and the
     * key tracking STEPS. A filter that glided with the note would land the
     * accent somewhere after the note, which is the one thing an acid line
     * cannot have. */
    {
        static fm1::Drone d;
        int32_t c1, c2;
        int32_t p1, p2;

        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        d.SetParam(0, P_F1_TYPE, F_LP);
        d.SetParam(0, P_F1_CUT, 64);
        d.SetParam(0, P_GLIDE, 110);        /* slow: ~hundreds of ms */
        mod_slot(d, 0, MD_SRC_KEY, mt_voice(0, MD_F1CUT), MC_LIN, 127);
        d.NoteOn(0, MD_KEY_CENTRE - 24, 100);
        d.SetGate(0, 1);
        d.SnapParams();
        mb_block(d, buf);

        d.NoteOn(0, MD_KEY_CENTRE + 12, 100);
        mb_block(d, buf);                   /* the block the note lands on */
        c1 = d.VoiceState(0).f[0].cut_p;
        p1 = d.VoiceState(0).pitch_now;
        for (int b = 0; b < 24; b++) mb_block(d, buf);
        c2 = d.VoiceState(0).f[0].cut_p;
        p2 = d.VoiceState(0).pitch_now;

        printf("    with GLIDE 110: cut_p %ld then %ld, "
               "pitch_now %ld then %ld\n",
               (long)c1, (long)c2, (long)p1, (long)p2);
        ok(c1 == c2,
           "S5: a key-tracked cutoff lands with the note, it does not glide",
           "the cutoff is still moving blocks after the note: KEY is being "
           "read from the gliding pitch instead of the note");
        ok(p1 != p2,
           "    while the pitch really is still gliding underneath it",
           "the glide did nothing, so the test proved nothing");
    }

    /* --- S6. SAMPLED AT NOTE-ON AND HELD. Not re-read, not decayed, and
     * not disturbed by the three events that are not notes. */
    {
        static fm1::Drone d;
        uint8_t v0;

        d.Init();
        d.NoteOn(0, 45, 40);
        mb_block(d, buf);
        v0 = d.VoiceState(0).vel;
        for (int b = 0; b < 16; b++) mb_block(d, buf);
        ok(d.VoiceState(0).vel == 40 && v0 == 40,
           "S6: velocity is sampled at the note and held",
           "it moved between notes");

        d.SetGate(0, 0);
        d.SetGate(0, 1);
        d.Strike(0);
        d.NoteOff(0);
        mb_block(d, buf);
        ok(d.VoiceState(0).vel == 40,
           "    and a mute, a solo, a re-strike and a note-off do not touch it",
           "something that is not a note rewrote the velocity");

        d.NoteOn(0, 45, 120);
        mb_block(d, buf);
        ok(d.VoiceState(0).vel == 120,
           "    and the next note replaces it",
           "the held velocity is stuck");
    }

    /* --- S7. VELOCITY RIDES THE QUEUE, IN ORDER, AND IS APPLIED BY THE
     * DRAIN. The entry grew from a halfword to a word to carry it, so the
     * properties the queue was built for are re-asserted ON an event that
     * carries one: two notes inside one window are two events with two
     * velocities, the LAST one wins, and `strikes` is bumped twice. */
    {
        static fm1::Drone d;
        uint8_t s0;

        d.Init();
        d.NoteOn(0, 45, 100);
        mb_block(d, buf);
        s0 = d.VoiceState(0).strikes;

        d.NoteOn(0, 50, 30);
        d.NoteOn(0, 55, 127);
        /* Nothing has been applied yet: the producer only enqueues. */
        ok(d.VoiceState(0).vel == 100 && d.VoiceState(0).note == 45,
           "S7: a queued velocity is not in force before the block",
           "NoteOn wrote the voice from the main loop, which is the tear "
           "the queue exists to stop");
        mb_block(d, buf);
        printf("    two notes in one window: note %d at velocity %u, "
               "%u strikes\n", (int)d.VoiceState(0).note,
               (unsigned)d.VoiceState(0).vel,
               (unsigned)(uint8_t)(d.VoiceState(0).strikes - s0));
        ok(d.VoiceState(0).note == 55 && d.VoiceState(0).vel == 127,
           "    and one block applies both in order, newest last",
           "the velocities reordered or the entry lost its top bits");
        ok(d.VoiceState(0).strikes == (uint8_t)(s0 + 2u),
           "    and both still struck, counted in the drain",
           "widening the entry lost a strike");
        ok(d.NoteDrops() == 0,
           "    and the widened entry did not change the sizing",
           "the ring refused an event");
    }
}

/* --- THE NOTE'S RANDOM, CONTINUOUS AND DISCRETE ---------------------------
 *
 * Two sources that are a value drawn when a note arrives and held until the
 * next one. Everything that can go wrong with them has gone wrong in this
 * engine before, which is what this section is shaped around:
 *
 *   - sampling on the GATE LEVEL instead of the note-on EDGE. In DRONE mode
 *     the gate never falls, so a level-triggered source draws once at the
 *     first note of a patch and is a constant for ever after. The modulation
 *     envelopes had exactly this bug and EN1 "fired once and never again";
 *     a repeated note at the SAME PITCH is the case that catches it, because
 *     nothing else about the voice changes.
 *   - SLEWING to the new value, which turns a random into a short strange
 *     LFO and lands the deviation somewhere after the note.
 *   - drawing from DroneVoice::rng, the Braids noise stream, which would
 *     change the oscillator's timbre as a side effect of adding a modulator.
 *   - not being reproducible, which would make every assertion below a
 *     statistical one and this whole section worthless as a regression test.
 *
 * Measured at the FILTER wherever a filter will do, the way the VEL and KEY
 * section is: a source that reads correctly into a destination that does not
 * move is the defect this family exists for. The distribution tests read the
 * voice state directly because a histogram of cut_p would be measuring the
 * filter's cutoff map rather than the quantiser.
 */

/* Play `n` notes at ONE pitch and one velocity, collecting what the source
 * delivered to voice 0's first filter on the block each note landed on.
 * Same pitch every time on purpose: the only thing that may differ between
 * two of these notes is the random draw. */
static fm1::Drone nr_a, nr_b;       /* two engines, for the determinism pair */

static void nr_run(fm1::Drone &d, int src, int32_t *out, int n)
{
    static int16_t buf[FM1_BLOCK * 2];

    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    d.SetParam(0, P_F1_TYPE, F_LP);
    d.SetParam(0, P_F1_CUT, 64);        /* MID: a bipolar source needs both */
    d.SetParam(0, P_GLIDE, 0);
    mod_slot(d, 0, src, mt_voice(0, MD_F1CUT), MC_LIN, 127);
    d.SnapParams();
    for (int i = 0; i < n; i++) {
        d.NoteOn(0, 45, 100);           /* THE SAME NOTE, every time */
        mb_block(d, buf);
        out[i] = d.VoiceState(0).f[0].cut_p;
    }
}

static void test_note_random(void)
{
    static int16_t buf[FM1_BLOCK * 2];

    printf("\nthe note's random as a modulation source\n");

    /* --- R1. APPENDED. Literals, not the macros, or this would assert that
     * the macros equal themselves. A stored SOURCE byte 0..12 has to still
     * name the source it named, which is why PATCH_MAGIC does not move, and
     * 13 and 14 are now part of that promise too.
     *
     * The COUNT is asserted to have GROWN rather than to equal 15. It is the
     * one number here that is meant to move: the next append moves it again,
     * and a test that has to be edited by every legitimate change is a test
     * that gets edited without being read. Everything the count must agree
     * with is checked against the count in R2. */
    ok(MD_SRC_NONE == 0 && MD_SRC_LFO1 == 1 && MD_SRC_DRIFT == 5 &&
       MD_SRC_ENV == 6 && MD_SRC_EN1 == 7 && MD_SRC_VEL == 11 &&
       MD_SRC_KEY == 12 && MD_SRC_RND == 13 && MD_SRC_RNDQ == 14 &&
       MD_SRC_COUNT > MD_SRC_RNDQ,
       "R1: the random sources are APPENDED, bytes 0..12 unchanged",
       "a source was inserted rather than appended: every stored patch now "
       "names a different modulator and PATCH_MAGIC would have to move");

    /* --- R2. THE KNOB REACHES THEM, and the label set grew with it. Bug
     * family 12: five implemented, named, documented sources were once
     * unselectable because a maximum was a literal beside a growing table. */
    {
        int bad_max = 0;
        for (int s = 0; s < FM1_MD_SLOTS; s++)
            if (FM1_GDEF[G_MD(s, G_MD_SRC)].max != MD_SRC_COUNT - 1) bad_max++;
        printf("    SOURCE knob maximum %d, MD_SRC_COUNT - 1 is %d; "
               "MODSRC label set has %u members, top two \"%s\" \"%s\"\n",
               (int)FM1_GDEF[G_MD(0, G_MD_SRC)].max, MD_SRC_COUNT - 1,
               (unsigned)fm1_enum_count(K_MODSRC),
               FM1_MODSRC_NAME[MD_SRC_RND], FM1_MODSRC_NAME[MD_SRC_RNDQ]);
        ok(bad_max == 0 &&
           fm1_enum_count(K_MODSRC) == (uint16_t)MD_SRC_COUNT &&
           fm1_enum_name(K_MODSRC, 0, MD_SRC_RND) &&
           fm1_enum_name(K_MODSRC, 0, MD_SRC_RNDQ),
           "R2: the SOURCE knob reaches both, and both are labelled",
           "the maximum or the label set is stale, so a source at the top "
           "of the list cannot be selected or shows as a bare integer");
    }

    /* --- R3. THE CASE THE WHOLE FEATURE IS: A REPEATED NOTE AT THE SAME
     * PITCH DRAWS A NEW VALUE. The same note, the same velocity, the same
     * patch, sixteen times. If the source were read off the gate LEVEL these
     * would all be identical from the second note on -- which is the bug
     * this engine has already shipped twice. */
    {
        int32_t c[16];
        int distinct = 0;

        nr_run(nr_a, MD_SRC_RND, c, 16);
        for (int i = 0; i < 16; i++) {
            int seen = 0;
            for (int j = 0; j < i; j++) if (c[j] == c[i]) seen = 1;
            if (!seen) distinct++;
        }
        printf("    RND -> V1 F1CUT, 16 strikes of note 45: cut_p");
        for (int i = 0; i < 6; i++) printf(" %ld", (long)c[i]);
        printf(" ... (%d distinct of 16)\n", distinct);
        ok(distinct >= 14,
           "R3: a note repeated at the same pitch draws a NEW random value",
           "the value is stuck: the source is reading the gate LEVEL rather "
           "than the note-on EDGE, which in DRONE mode never falls");
        ok(c[0] != c[1],
           "    and the very first repeat already moves it",
           "the second note of a patch is identical to the first");
    }

    /* --- R4. BIPOLAR, AND ABOUT THE KNOB. Sixteen draws must land on both
     * sides of the unmodulated cutoff. A unipolar random would sit entirely
     * above it and would be a detune rather than a deviation. */
    {
        int32_t c[64];
        int below = 0, above = 0;
        int32_t base = 64 * 128;        /* P_F1_CUT 64, unmodulated */

        nr_run(nr_a, MD_SRC_RND, c, 64);
        for (int i = 0; i < 64; i++) {
            if (c[i] < base) below++;
            if (c[i] > base) above++;
        }
        printf("    64 draws: %d below the knob, %d above it (base %ld)\n",
               below, above, (long)base);
        ok(below >= 16 && above >= 16,
           "R4: RND is BIPOLAR -- it deviates either side of the knob",
           "every draw landed on one side: the source is unipolar, so "
           "adding randomness also moves the average");
    }

    /* --- R5. IT DOES NOT SLEW, AND THE GLIDE DOES NOT DRAG IT. The same
     * assertion S5 makes about KEY, for the same reason and against the same
     * failure: a value that glides to its target is not a random value. */
    {
        static fm1::Drone d;
        int32_t c1, c2, p1, p2;

        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        d.SetParam(0, P_F1_TYPE, F_LP);
        d.SetParam(0, P_F1_CUT, 64);
        d.SetParam(0, P_GLIDE, 110);
        mod_slot(d, 0, MD_SRC_RND, mt_voice(0, MD_F1CUT), MC_LIN, 127);
        d.NoteOn(0, 36, 100);
        d.SetGate(0, 1);
        d.SnapParams();
        mb_block(d, buf);

        d.NoteOn(0, 72, 100);
        mb_block(d, buf);               /* the block the note lands on */
        c1 = d.VoiceState(0).f[0].cut_p;
        p1 = d.VoiceState(0).pitch_now;
        for (int b = 0; b < 24; b++) mb_block(d, buf);
        c2 = d.VoiceState(0).f[0].cut_p;
        p2 = d.VoiceState(0).pitch_now;

        printf("    with GLIDE 110: cut_p %ld then %ld, pitch_now %ld "
               "then %ld\n", (long)c1, (long)c2, (long)p1, (long)p2);
        ok(c1 == c2,
           "R5: the drawn value LANDS with the note, it does not glide to it",
           "the cutoff is still moving blocks after the note: the random is "
           "being slewed, which makes it a short strange LFO");
        ok(p1 != p2,
           "    while the pitch really is still gliding underneath it",
           "the glide did nothing, so the test proved nothing");
    }

    /* --- R6. HELD BETWEEN NOTES, AND THE THREE THINGS THAT ARE NOT NOTES DO
     * NOT TOUCH IT. A mute, a solo and a bare strike move the gate or the
     * oscillator; none of them is a note and none may redraw. */
    {
        static fm1::Drone d;
        int32_t a, b2, c3;

        d.Init();
        d.SetGlobal(G_SPREAD, 0);
        d.SetParam(0, P_F1_TYPE, F_LP);
        d.SetParam(0, P_F1_CUT, 64);
        mod_slot(d, 0, MD_SRC_RND, mt_voice(0, MD_F1CUT), MC_LIN, 127);
        d.NoteOn(0, 45, 100);
        d.SnapParams();
        mb_block(d, buf);
        a = d.VoiceState(0).f[0].cut_p;
        for (int i = 0; i < 16; i++) mb_block(d, buf);
        b2 = d.VoiceState(0).f[0].cut_p;
        ok(a == b2,
           "R6: the value is HELD for the whole note, not re-drawn per block",
           "it moved between notes: the draw is in the block prologue rather "
           "than in the note drain");

        d.SetGate(0, 0);
        d.SetGate(0, 1);
        d.Strike(0);
        d.NoteOff(0);
        mb_block(d, buf);
        c3 = d.VoiceState(0).f[0].cut_p;
        ok(c3 == a,
           "    and a mute, a solo, a re-strike and a note-off do not redraw",
           "something that is not a note drew a new random value");
    }

    /* --- R7. DETERMINISTIC FROM THE SEED. Two engines, the same seed, the
     * same notes: the same numbers. This is the property fm1_drift.h states
     * as the standard for everything random in here, and without it nothing
     * above could be an assertion. */
    {
        int32_t a[32], b2[32];
        int same = 0;

        nr_run(nr_a, MD_SRC_RND, a, 32);
        nr_run(nr_b, MD_SRC_RND, b2, 32);
        for (int i = 0; i < 32; i++) if (a[i] == b2[i]) same++;
        printf("    two engines, same seed, 32 notes: %d of 32 identical\n",
               same);
        ok(same == 32,
           "R7: the sequence is deterministic from the seed",
           "two identically-seeded engines diverged: the draw is reading "
           "state that is not part of the seed");
    }

    /* --- R8. IT IS NOT THE BRAIDS NOISE STREAM. DroneVoice::rng is swapped
     * into stmlib::Random around the voice's render, so it IS the
     * oscillator's noise; a modulation source that drew from it would change
     * the TIMBRE of a patch as a side effect of somebody filling in a matrix
     * row, which is a defect no listener could ever attribute to its cause.
     *
     * TWO ENGINES, NOT ONE ENGINE TWICE, and that is not fussiness: Init()
     * on an already-used Drone does not reproduce its first render (see the
     * note at the end of this section), so a before/after on one object
     * would be measuring Braids' leftover delay lines. Each of these is
     * Init'd exactly once from zeroed storage.
     *
     * ASSERTED ON THE rng WORD ITSELF as well as on the audio. The audio is
     * what a player would hear; the word is the exact thing that must not
     * move, and it says so without a mixer in the way. */
    {
        static fm1::Drone da, db;
        static int16_t plain[FM1_BLOCK * 2], routed[FM1_BLOCK * 2];
        int differs;

        /* Voice 2 makes the sound and has NOTHING routed to it. Voice 1
         * carries the RND row, aimed at its own cutoff, and draws a value
         * every note. */
        da.Init();
        da.SetGlobal(G_SPREAD, 0);
        da.SetParam(1, P_SHAPE, 3);
        da.NoteOn(1, 50, 100);
        da.NoteOn(0, 45, 100);
        da.SnapParams();
        for (int b = 0; b < 4; b++) mb_block(da, buf);
        mb_zero(plain, FM1_BLOCK);
        da.Render(plain, FM1_BLOCK);

        db.Init();
        db.SetGlobal(G_SPREAD, 0);
        db.SetParam(1, P_SHAPE, 3);
        mod_slot(db, 0, MD_SRC_RND, mt_voice(0, MD_F1CUT), MC_LIN, 127);
        db.NoteOn(1, 50, 100);
        db.NoteOn(0, 45, 100);
        db.SnapParams();
        for (int b = 0; b < 4; b++) mb_block(db, buf);
        mb_zero(routed, FM1_BLOCK);
        db.Render(routed, FM1_BLOCK);

        differs = mb_differs(plain, routed, FM1_BLOCK);
        printf("    a RND row on voice 1: voice 2's noise word %08lX vs "
               "%08lX, audio %s\n",
               (unsigned long)da.VoiceState(1).rng,
               (unsigned long)db.VoiceState(1).rng,
               differs ? "CHANGED" : "bit-identical");
        ok(da.VoiceState(0).rng == db.VoiceState(0).rng &&
           da.VoiceState(1).rng == db.VoiceState(1).rng,
           "R8: the draw does not touch the Braids noise stream",
           "a voice's rng moved because a modulation row was added: the "
           "random is being drawn from DroneVoice::rng");
        ok(!differs,
           "    and an unrouted voice renders the same samples either way",
           "adding a modulation row changed another voice's audio");
    }

    /* --- R9. THE DISCRETE ONE LANDS ON SEVEN LEVELS AND ON NOTHING ELSE.
     * Read off the voice state rather than the filter: a histogram of cut_p
     * would be measuring the cutoff map. Every draw must be an exact
     * multiple of MD_RNDQ_STEP within MD_RNDQ_LEVELS/2 of zero, every one of
     * the seven must be reached, and zero must be one of them -- an even
     * level count could never land on the value the knob is set to. */
    {
        static fm1::Drone d;
        int hits[MD_RNDQ_LEVELS];
        int off_grid = 0, missing = 0;

        for (int i = 0; i < MD_RNDQ_LEVELS; i++) hits[i] = 0;
        d.Init();
        for (int i = 0; i < 700; i++) {
            d.NoteOn(0, 45, 100);
            mb_block(d, buf);
            {
                int32_t q = d.VoiceState(0).nrndq;
                int32_t l = q / MD_RNDQ_STEP;
                if (q != l * MD_RNDQ_STEP ||
                    l < -(MD_RNDQ_LEVELS / 2) || l > MD_RNDQ_LEVELS / 2)
                    off_grid++;
                else
                    hits[l + MD_RNDQ_LEVELS / 2]++;
            }
        }
        printf("    700 draws over %d levels:", MD_RNDQ_LEVELS);
        for (int i = 0; i < MD_RNDQ_LEVELS; i++) printf(" %d", hits[i]);
        printf("  (off-grid %d)\n", off_grid);
        for (int i = 0; i < MD_RNDQ_LEVELS; i++) if (!hits[i]) missing++;
        ok(off_grid == 0 && missing == 0,
           "R9: RNDQ lands on exactly MD_RNDQ_LEVELS values, all reachable",
           "a draw fell off the grid or a level is unreachable: the "
           "quantiser's step and level count disagree");
        ok(MD_RNDQ_LEVELS % 2 == 1 && hits[MD_RNDQ_LEVELS / 2] > 0,
           "    and ZERO is one of them, so the root note is reachable",
           "an even level count: the middle of the range -- the note you "
           "played -- can never be drawn");
        /* Roughly flat. 700 draws over 7 levels is 100 each; +-40% is wide
         * enough never to flake and narrow enough to catch a quantiser that
         * has folded two levels together or clipped an end. */
        {
            int lopsided = 0;
            for (int i = 0; i < MD_RNDQ_LEVELS; i++)
                if (hits[i] < 60 || hits[i] > 140) lopsided++;
            ok(lopsided == 0,
               "    and the seven are drawn about equally often",
               "the distribution is lumpy: levels are folding together or "
               "an end of the range is clipped");
        }
    }

    /* --- R10. THE TWO ARE INDEPENDENT. They share one per-voice stream and
     * step it twice a note, rather than RNDQ being a quantisation of RND. If
     * they were one draw, RNDQ would be a staircase of RND and the pair
     * could never be patched apart -- a high note would always arrive with a
     * bright filter. So: the sign of one must not predict the sign of the
     * other. */
    {
        static fm1::Drone d;
        int agree = 0, n = 0;

        d.Init();
        for (int i = 0; i < 256; i++) {
            d.NoteOn(0, 45, 100);
            mb_block(d, buf);
            {
                int32_t a = d.VoiceState(0).nrnd;
                int32_t q = d.VoiceState(0).nrndq;
                if (q == 0) continue;       /* the centre level has no sign */
                n++;
                if ((a < 0) == (q < 0)) agree++;
            }
        }
        printf("    %d notes with a signed RNDQ: signs agree %d times "
               "(%d%%)\n", n, agree, n ? agree * 100 / n : 0);
        ok(n > 100 && agree * 100 / n > 30 && agree * 100 / n < 70,
           "R10: RND and RNDQ are independent draws, not one value twice",
           "the two sources agree or disagree far too often: RNDQ is a "
           "quantisation of RND, so the pair cannot be patched apart");
    }

    /* --- R11. PER VOICE, LIKE DRIFT. One row aimed at ALL VOICES has to
     * give each voice its own draw, or it is one random wired three ways. */
    {
        static fm1::Drone d;
        int32_t v0, v1, v2;

        d.Init();
        for (uint8_t v = 0; v < FM1_VOICES; v++) d.NoteOn(v, 45, 100);
        mb_block(d, buf);
        v0 = d.VoiceState(0).nrnd;
        v1 = d.VoiceState(1).nrnd;
        v2 = d.VoiceState(2).nrnd;
        printf("    one note per voice: %ld %ld %ld\n",
               (long)v0, (long)v1, (long)v2);
        ok(v0 != v1 && v1 != v2 && v0 != v2,
           "R11: each voice draws its own, so ALL VOICES is not one random",
           "two voices drew the same value: the streams are not seeded "
           "apart, as DRIFT's already are");
    }

    /* --- R12. DRONE MODE, STATED RATHER THAN DISCOVERED. A voice can sound
     * without a note arriving -- SetGate alone opens one -- and in that case
     * the source NEVER RESAMPLES. It is not silent, though: Init draws, so a
     * patch that has never been played still has a held per-voice offset
     * rather than a dead row. Both halves are asserted because both are
     * surprises a player would otherwise find out the hard way. */
    {
        static fm1::Drone d;
        int32_t at_init, after;

        d.Init();
        at_init = d.VoiceState(0).nrnd;
        d.SetGate(0, 1);
        for (int b = 0; b < 32; b++) mb_block(d, buf);
        after = d.VoiceState(0).nrnd;
        printf("    never played, gate only: %ld at init, %ld after 32 "
               "blocks\n", (long)at_init, (long)after);
        ok(at_init != 0,
           "R12: a voice that has never been played still holds a value",
           "the source reads zero until the first note, so a DRONE patch "
           "with a RND row does nothing at all");
        ok(after == at_init,
           "    and without note-ons it never resamples -- gate is not a note",
           "something other than a note redrew it");
    }
}

/* --- THE MODULATORS AS DESTINATIONS ---------------------------------------
 *
 * Sixty-three new targets: four LFOs x five continuous controls, four
 * modulation envelopes x seven, three VCA envelopes x five. They are what
 * makes a drone machine MOVE rather than merely wobble -- an LFO whose rate
 * another LFO is sweeping is a different instrument from four LFOs running
 * at the rates you set them to.
 *
 * TWO THINGS HAVE TO BE TRUE and neither is obvious from the map.
 *
 * ONE: every one of them is WIRED. A target in fm1_params.h is a byte and a
 * name; the thing that makes it a control is a case in ModPushGlobals, and
 * a missing case is a row that reads perfectly on the MATRIX page, draws a
 * live bar, and moves nothing. That is the exact defect the FX targets had
 * for as long as ModPushGlobals was one slot out -- the parameter DID move,
 * so every assertion that asked "did something change" passed. So this
 * sweep does not ask whether something changed; it asks it of EVERY TARGET
 * ONE AT A TIME, against the same scene with the same row at its centre
 * detent, which is the one configuration that is guaranteed silent.
 *
 * TWO: a cycle in the matrix must not run away. Until now every global
 * target was a dead end -- an effect parameter or a level, read by
 * something that did not feed the matrix back. A modulator is not a dead
 * end, and `LFO1 -> LFO1 AMT` is one row.
 */
static void modtgt_scene(fm1::Drone &d)
{
    d.Init();
    d.SetGlobal(G_SPREAD, 0);
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        d.SetParam(v, P_SHAPE, 3);
        /* NOT the default DRONE, which latches and never releases: the VCA
         * RELEASE target would be unobservable in it, and a target nothing
         * can observe is a target this sweep cannot speak about. */
        d.SetParam(v, P_ENV_MODE, ENV_M_ANALOG);
        d.SetParam(v, P_ATTACK,  40);
        d.SetParam(v, P_HOLD,    40);
        d.SetParam(v, P_DECAY,   55);
        d.SetParam(v, P_SUSTAIN, 40);
        d.SetParam(v, P_RELEASE, 55);
        d.SetParam(v, P_F1_TYPE, F_LP);
        d.SetParam(v, P_F1_CUT,  70);
        d.SetParam(v, P_F2_TYPE, F_LP);
        d.SetParam(v, P_F2_CUT,  70);
        d.NoteOn(v, (uint8_t)(45 + v * 5));
    }
    for (uint8_t n = 0; n < FM1_LFOS; n++) {
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_MODE), LFO_TRI);
        /* 118 is about 11.6 Hz on the table's 0.01 .. 20 Hz exponential,
         * so three cycles fit in the 48 blocks below. JITTER and ENERGY are
         * both decided AT A CYCLE BOUNDARY and at a drone-ish 1 Hz the run
         * would not reach one -- the sweep would record "moves nothing"
         * about two perfectly live targets. */
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_RATE), (uint8_t)(118 + n));
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_AMT),  100);
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_PHASE), (uint8_t)(n * 16));
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_JIT),   20);
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_ENG),  100);
        /* NOT the default 127. SLEW's default is the TOP of its range, so a
         * row pushing it upward would clamp and the sweep would record
         * "moves nothing" about a live target -- the same reason ENERGY is
         * set to 100 here rather than left at its own default. 90 is 50.2%
         * of the cycle, which at rate 118 is about seven blocks of ramp:
         * comfortably resolvable in the 48 blocks the run lasts. */
        d.SetGlobal((fm1_gidx_t)G_LFO(n, G_LFO_SLEW),  90);
    }
    for (uint8_t n = 0; n < FM1_MOD_ENVS; n++) {
        /* Bound to voice 1's gate, which this sweep drops half way through,
         * so RELEASE and RCRV are traversed. LOOP stays off: a looping
         * envelope re-gates itself from IDLE and the ping-pong that gives
         * with a low gate would drown the thing being measured. */
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_TRIG), ENT_V1);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_ATK),  40);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_HOLD), 40);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_DEC),  55);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_SUS),  40);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_REL),  55);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_ACRV), 90);
        d.SetGlobal((fm1_gidx_t)G_EN(n, G_EN_RCRV), 90);
    }
    /* EIGHT ROWS CARRY THE MODULATORS INTO THE AUDIO. Without them an LFO's
     * RATE is a number nothing reads, and a sweep over the new targets would
     * be measuring whether an unrouted modulator is audible -- which it is
     * not, whatever you do to it. Slots 8 and up are the ones under test. */
    mod_slot(d, 0, MD_SRC_LFO1, mt_voice(0, MD_F1CUT), MC_LIN, 110);
    mod_slot(d, 1, (MD_SRC_LFO1 + 1), mt_voice(1, MD_F1CUT), MC_LIN, 110);
    mod_slot(d, 2, (MD_SRC_LFO1 + 2), mt_voice(2, MD_F1CUT), MC_LIN, 110);
    mod_slot(d, 3, (MD_SRC_LFO1 + 3), MT_ABASE + MD_PITCH,   MC_LIN, 100);
    mod_slot(d, 4, MD_SRC_EN1,  mt_voice(0, MD_F2CUT), MC_LIN, 110);
    mod_slot(d, 5, (MD_SRC_EN1 + 1),  mt_voice(1, MD_F2CUT), MC_LIN, 110);
    mod_slot(d, 6, (MD_SRC_EN1 + 2),  mt_voice(2, MD_F2CUT), MC_LIN, 110);
    mod_slot(d, 7, (MD_SRC_EN1 + 3),  MT_ABASE + MD_TIMBRE,  MC_LIN, 100);
    /* AND THE SCENE IS PUT IN FORCE BEFORE THE SWEEP LAYERS A ROW ON IT.
     *
     * Not tidiness. Drone::Init records every default in g_[] WITHOUT
     * pushing it into the device it belongs to -- it relies on each
     * device's own init agreeing -- and ApplyGlobal short-circuits on
     * `g_[param] == value`. LFO3 is the one control where those two
     * disagree: FM1_GDEF defaults its MODE to SMOOTH and fm1_lfo_init
     * leaves it SINE. So the scene's SetGlobal(LFO_TRI) followed by the
     * sweep's SetGlobal(LFO_SMOOTH) cancelled out in gtgt_, ApplyGlobal
     * saw 6 == 6 and returned, and LFO3 went on running the SINE it booted
     * with -- which made LFO3 SLEW, and only LFO3 SLEW, read DEAD while
     * the wiring was perfect. Snapping here lands the scene for real, so
     * the second SetGlobal is a genuine change.
     *
     * (The engine behaviour behind that is pre-existing and worth a look
     * on its own: an LFO3 that boots SINE while the screen says SMOOTH.) */
    d.SnapParams();
}

/* 48 blocks with the gates dropped at the half way mark, hashed. The drop is
 * what puts both envelopes into RELEASE, which is where four of the twelve
 * envelope targets live. */
static uint32_t modtgt_run(fm1::Drone &d, int16_t *buf)
{
    uint32_t h = 2166136261u;
    for (int b = 0; b < 48; b++) {
        if (b == 24)
            for (uint8_t v = 0; v < FM1_VOICES; v++) d.SetGate(v, 0);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, FM1_BLOCK);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            h = (h ^ (uint32_t)(uint16_t)buf[i]) * 16777619u;
    }
    return h;
}

static void test_modulator_targets(void)
{
    printf("\nthe modulators are modulatable\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];
    int t, dead = 0, n = 0;

    for (t = MT_LBASE; t < MT_NTARGET; t++) {
        fm1_modtgt_t dd = fm1_modtgt_decode((uint8_t)t);
        uint32_t centred, routed;
        int pass;

        for (pass = 0; pass < 2; pass++) {
            modtgt_scene(d);
            /* ENERGY IS A RANDOM-MODE CONTROL and says so in fm1_lfo.h:
             * it scales how far S&H and SMOOTH jump, and a triangle does
             * not read it at all. Measuring it against a triangle would
             * record "does nothing" about the wiring when the truth is
             * "does nothing in this mode". */
            if (dd.cat == MTC_LFO && dd.sub == MT_LFO_ENERGY)
                d.SetGlobal((fm1_gidx_t)G_LFO(dd.inst, G_LFO_MODE), LFO_SH);
            /* SLEW IS A SMOOTH-MODE CONTROL, for the same reason and with
             * the same consequence: it sizes the ramp LFO_SMOOTH runs
             * between its endpoints, and S&H and the four periodic shapes
             * do not read it at all. Measured against the scene's triangle
             * it would read DEAD, which would be a true statement about the
             * triangle and a false one about the wiring. */
            if (dd.cat == MTC_LFO && dd.sub == MT_LFO_SLEW)
                d.SetGlobal((fm1_gidx_t)G_LFO(dd.inst, G_LFO_MODE), LFO_SMOOTH);
            /* VEL rather than an LFO: it is sampled at note-on and HELD, so
             * the row is a steady offset. An LFO that happens to be near
             * its centre when the run ends would prove nothing. */
            mod_slot(d, 8, MD_SRC_VEL, t, MC_LIN, pass ? 127 : 64);
            d.SnapParams();
            if (pass) routed  = modtgt_run(d, buf);
            else      centred = modtgt_run(d, buf);
        }

        n++;
        if (centred == routed) {
            char nm[8];
            const char *cn = FM1_MTCAT_NAME[dd.cat];
            const char *sn = dd.cat == MTC_LFO ? FM1_MTLFO_NAME[dd.sub]
                           : dd.cat == MTC_ENV ? FM1_MTEN_NAME[dd.sub]
                           :                     FM1_MTVCA_NAME[dd.sub];
            (void)nm;
            printf("    target %3d  %s%d %-6s  DEAD\n",
                   t, cn, (int)dd.inst + 1, sn);
            dead++;
        }
    }

    printf("    %d modulator targets swept, %d of them move nothing\n",
           n, dead);
    ok(n == FM1_LFOS * MT_LFO_N + FM1_MOD_ENVS * MT_EN_N
            + FM1_MD_VOICES * MT_VCA_N,
       "the sweep covered every modulator target", "the map and the sweep "
       "disagree about how many there are");
    ok(dead == 0, "every modulator target moves the thing it names",
       "a target is in the map, on the knob, and wired to nothing");
}

/* --- A CYCLE IN THE MATRIX --------------------------------------------------
 *
 * `LFO1 -> LFO1 AMT` is now one row, and so is a pair of LFOs feeding each
 * other. The bound is in two halves and this tests both:
 *
 *   STRUCTURAL. ModBlock runs AFTER every modulator has produced this
 *   block's value, so a push can only be read by the NEXT block. There is
 *   no within-block iteration anywhere in the matrix, so a cycle is a
 *   172 Hz recurrence over knob positions, not an algebraic loop.
 *
 *   ARITHMETIC. fm1_mod_push_q8 clamps base + modulation into the control's
 *   own declared range before any setter sees it. That is the half with
 *   teeth, and the first part below is what happens without it.
 */
static int lfo_wrap_signature(uint8_t amount, int blocks, int *worst_step)
{
    fm1_lfo_t l;
    int i, last = 0, turns = 0, prev = 0;

    *worst_step = 0;
    fm1_lfo_init(&l, 0xBEEF1234u);
    fm1_lfo_set_mode(&l, LFO_TRI);
    fm1_lfo_set_rate(&l, 90);
    fm1_lfo_set_amount(&l, amount);
    for (i = 0; i < blocks; i++) {
        int v = (int)fm1_lfo_block(&l);
        int s = v > 0 ? 1 : (v < 0 ? -1 : 0);
        int step = v > prev ? v - prev : prev - v;
        if (i && step > *worst_step) *worst_step = step;
        if (s && last && s != last) turns++;
        if (s) last = s;
        prev = v;
    }
    return turns;
}

static void test_modulator_feedback(void)
{
    printf("\na cycle in the matrix is bounded\n");

    static fm1::Drone d;
    static int16_t buf[FM1_BLOCK * 2];

    /* 1. THE PATCH THAT WOULD HAVE EXPLODED, at the level where it can be
     *    shown directly. fm1_lfo_block ends in
     *
     *        (q15_t)((v * (int32_t)l->amount) >> 7)
     *
     *    so an AMOUNT above 127 is a gain above one AND an int16_t cast
     *    that WRAPS. 190 is exactly what an unclamped push produces from a
     *    full-amount row on an LFO whose AMT knob is at 127: 127 + 63.
     *    A triangle turns twice a cycle; a wrapped one turns at every peak
     *    as well, and jumps most of the range doing it. */
    {
        int ref_step = 0, bad_step = 0;
        int ref = lfo_wrap_signature(127, 600, &ref_step);
        int bad = lfo_wrap_signature(190, 600, &bad_step);

        printf("    raw LFO at AMOUNT 127: %d turns, worst block step %d\n",
               ref, ref_step);
        printf("    raw LFO at AMOUNT 190: %d turns, worst block step %d"
               "   <- the unclamped push\n", bad, bad_step);
        ok(bad > ref && bad_step > 40000,
           "an unclamped AMOUNT wraps the LFO to the opposite rail",
           "the hazard this clamp exists for is gone -- re-read "
           "fm1_lfo_block before deleting the clamp");
    }

    /* 2. THE SAME PATCH THROUGH THE MATRIX, which is where it is bounded.
     *    LFO1 at its own AMOUNT, and LFO1 and LFO2 at each other's: three
     *    rows, two cycles, every one of them at full positive depth.
     *
     *    The claim is that the wave is SCALED, not RESHAPED. The clamped
     *    amount can only fall between 64 and 127, so it never changes sign
     *    and never exceeds unity -- the triangle keeps exactly its two
     *    turns a cycle and its block-to-block step stays what the rate
     *    allows. A wrap would show as both: extra turns, and a step of most
     *    of the range. */
    {
        int b, turns = 0, last = 0, prev = 0, worst = 0, pinned = 0;
        int quiet_turns = 0, quiet_worst = 0, biggest = 0;

        modtgt_scene(d);
        d.SetGlobal((fm1_gidx_t)G_LFO(0, G_LFO_AMT), 127);
        d.SetGlobal((fm1_gidx_t)G_LFO(1, G_LFO_AMT), 127);
        d.SnapParams();
        for (b = 0, last = 0, prev = 0; b < 600; b++) {
            int v, s, step;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            v = (int)d.LfoValue(0);
            s = v > 0 ? 1 : (v < 0 ? -1 : 0);
            step = v > prev ? v - prev : prev - v;
            if (b && step > quiet_worst) quiet_worst = step;
            if (s && last && s != last) quiet_turns++;
            if (s) last = s;
            prev = v;
        }

        modtgt_scene(d);
        d.SetGlobal((fm1_gidx_t)G_LFO(0, G_LFO_AMT), 127);
        d.SetGlobal((fm1_gidx_t)G_LFO(1, G_LFO_AMT), 127);
        mod_slot(d,  8, MD_SRC_LFO1, MT_LBASE + 0 * MT_LFO_N + MT_LFO_AMT,
                 MC_LIN, 127);
        mod_slot(d,  9, MD_SRC_LFO1, MT_LBASE + 1 * MT_LFO_N + MT_LFO_AMT,
                 MC_LIN, 127);
        mod_slot(d, 10, (MD_SRC_LFO1 + 1), MT_LBASE + 0 * MT_LFO_N + MT_LFO_AMT,
                 MC_LIN, 127);
        d.SnapParams();
        for (b = 0, last = 0, prev = 0; b < 600; b++) {
            int v, s, step, mag;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            v = (int)d.LfoValue(0);
            s = v > 0 ? 1 : (v < 0 ? -1 : 0);
            step = v > prev ? v - prev : prev - v;
            mag  = v < 0 ? -v : v;
            if (b && step > worst) worst = step;
            if (mag > biggest) biggest = mag;
            if (s && last && s != last) turns++;
            if (s) last = s;
            prev = v;
            if (peak_of(buf, FM1_BLOCK) >= 32767) pinned++;
        }

        printf("    LFO1 -> its own AMT, LFO1 <-> LFO2 AMT, all at full "
               "depth, 600 blocks\n");
        printf("    turns %d (unrouted %d), largest |value| %d, "
               "worst block step %d (unrouted %d), %d pinned\n",
               turns, quiet_turns, biggest, worst, quiet_worst, pinned);
        /* THE TURN COUNT IS THE WRAP DETECTOR. A clamped amount can only
         * land between 64 and 127, so it scales the triangle and never
         * changes its sign -- the wave keeps exactly its two turns a cycle.
         * An unclamped amount flips the sign at every peak, which is the
         * 46-against-15 above. */
        ok(turns == quiet_turns,
           "the cycle scales the LFO, it does not reshape it",
           "the amount left 0..127 and the output wrapped");
        /* AND THE MAGNITUDE IS STILL THE LFO'S OWN. 32767 * 127 / 128 is
         * what full AMOUNT reaches; nothing a cycle does may exceed it.
         *
         * The step is reported against the unrouted run rather than
         * required to match it: modulating an AMPLITUDE legitimately
         * steepens the slope, since the value is the wave times a gain
         * that is itself moving. 40000 is the discriminator that matters --
         * a wrap is most of the range in one block (63072 above) and no
         * rate this LFO can run at comes near it. */
        ok(biggest <= 32511 && worst < 40000,
           "and stays inside the rails a full-amount LFO has anyway",
           "a wrap is a discontinuity: the clamp is not holding");
    }

    /* 3. EVERYTHING AT ONCE. Rates, jitter, energies, an envelope's own
     *    decay, a VCA's own attack -- twelve rows, every one of them a
     *    cycle, running for twelve seconds of audio. This is not asking
     *    for a number; it is asking whether the engine comes back, with a
     *    signal that is still a signal. */
    {
        int b, pinned = 0, silent = 0;
        int32_t peak = 0;

        modtgt_scene(d);
        mod_slot(d,  8, MD_SRC_LFO1, MT_LBASE + 0 * MT_LFO_N + MT_LFO_RATE,
                 MC_LIN, 127);
        mod_slot(d,  9, (MD_SRC_LFO1 + 1), MT_LBASE + 1 * MT_LFO_N + MT_LFO_RATE,
                 MC_LIN, 0);
        mod_slot(d, 10, (MD_SRC_LFO1 + 2), MT_LBASE + 3 * MT_LFO_N + MT_LFO_JIT,
                 MC_LIN, 127);
        mod_slot(d, 11, (MD_SRC_LFO1 + 3), MT_LBASE + 2 * MT_LFO_N + MT_LFO_ENERGY,
                 MC_LIN, 127);
        mod_slot(d, 12, (MD_SRC_LFO1 + 1), MT_LBASE + 0 * MT_LFO_N + MT_LFO_PHASE,
                 MC_LIN, 127);
        mod_slot(d, 13, MD_SRC_EN1,  MT_EBASE + 0 * MT_EN_N + MT_EN_DEC,
                 MC_LIN, 127);
        mod_slot(d, 14, (MD_SRC_EN1 + 1),  MT_EBASE + 1 * MT_EN_N + MT_EN_ATK,
                 MC_LIN, 0);
        mod_slot(d, 15, (MD_SRC_EN1 + 2),  MT_EBASE + 2 * MT_EN_N + MT_EN_SUS,
                 MC_LIN, 127);
        mod_slot(d, 16, (MD_SRC_EN1 + 3),  MT_EBASE + 3 * MT_EN_N + MT_EN_RCRV,
                 MC_LIN, 127);
        mod_slot(d, 17, MD_SRC_ENV,  MT_CBASE + 0 * MT_VCA_N + MT_VCA_ATK,
                 MC_LIN, 0);
        mod_slot(d, 18, MD_SRC_ENV,  MT_CBASE + 1 * MT_VCA_N + MT_VCA_DEC,
                 MC_LIN, 127);
        mod_slot(d, 19, MD_SRC_ENV,  MT_CBASE + 2 * MT_VCA_N + MT_VCA_SUS,
                 MC_LIN, 127);
        d.SnapParams();

        for (b = 0; b < 2000; b++) {
            int32_t p;
            for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) buf[i] = 0;
            d.Render(buf, FM1_BLOCK);
            p = peak_of(buf, FM1_BLOCK);
            if (p > peak) peak = p;
            if (p >= 32767) pinned++;
            if (p == 0) silent++;
            for (uint8_t k = 0; k < FM1_LFOS; k++) {
                int v = (int)d.LfoValue(k);
                if (v > 32767 || v < -32768) pinned += 1000;
            }
        }
        printf("    twelve cycles at once, 2000 blocks: peak %ld, "
               "%d pinned, %d silent\n", (long)peak, pinned, silent);
        ok(peak <= 32767 && pinned == 0,
           "a matrix full of cycles stays inside the rails",
           "the feedback ran away");
        ok(silent < 2000 / 4,
           "and still makes a sound",
           "the feedback collapsed the instrument to silence");
    }
}

int main(void)
{
    /* FIRST, because docs/dsp/REVERB.md T1 says so: nothing else in this
     * file means anything if a channel the player set to fully dry is not
     * passing its input through unchanged. */
    test_dry_identity();
    test_soft_clip();
    test_bus();
    test_mix_buses();
    test_cables();
    test_comb_polarity();
    test_mod_envs();
    test_mod_env_moves_cutoff();
    test_mod_env_retrigger();
    test_rack();
    test_delay();
    test_verb();
    test_verb_lfo_lock();
    test_verb_tap_sweep();
    test_verb_dc();
    test_verb_level();
    test_verb_match();
    test_verb_linear();
    test_verb_coprime();
    test_meters();
    test_eq();
    test_rack_filter();
    test_saturator();
    test_env();
    test_slew();
    test_lfo();
    test_lfo_slew();
    test_lfo_rate_change();
    test_mod_matrix();
    test_fx_does_not_modulate();
    test_matrix_reach();
    test_voice_dest_reach();
    test_bypassed_filter_no_coeffs();
    test_init_lfo_in_force();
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
    test_fine_global_bounds();
    test_fx_enum_slots_do_not_walk();
    test_trigger_enums_land();
    test_cc_keeps_the_fraction();
    test_detune_symmetry();
    test_voice_filter();
    test_chorus_identity();
    test_chorus_comb();
    test_chorus_stable();
    test_chorus_equiv();
    test_voice_filter_passband();
    test_voice_filter_clean();
    test_reso_tracks_the_note();
    test_change_cost();
    test_no_mid_block_apply();
    test_no_mid_block_note();
    test_note_sources();
    test_note_random();
    test_modulator_targets();
    test_modulator_feedback();

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "passed",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
