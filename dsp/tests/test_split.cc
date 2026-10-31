/* SPDX-License-Identifier: MIT
 *
 * THE TEST THE RENDER SPLIT LIVES OR DIES BY.
 *
 * The same scene is rendered with every voice on one core, and then with the
 * tail handed to a worker that behaves in each of the ways the FM-1's core 1
 * is allowed to behave -- promptly, on a thread, erratically, and by taking a
 * job and never finishing it. Every one of those must come back BYTE
 * IDENTICAL to the single-core render.
 *
 * It has to be byte-identical, and that is not fussiness. "Sounds the same"
 * cannot be tested, and the failure modes here are not loud: two cores
 * accumulating into one buffer loses occasional samples, a voice reading
 * another's state drifts slowly, a lost job half-renders. All three sound
 * fine on a short listen and wrong on a long one.
 *
 * The scene uses NOISY shapes on purpose. An analog oscillator is a pure
 * function of its own state and would pass this test even with the shared
 * generator the previous commit replaced; the digital ones draw from it, so
 * this is where a shared generator shows up.
 *
 * Run under ThreadSanitizer too (`make test-race`): "the output matches" and
 * "there is no data race" are different questions, and a race that happens
 * to produce the same bytes today will not tomorrow.
 */
#include "../engine/fm1_drone.h"
#include "../shared/fm1_par.h"
#include "par_double.cc"

#include <stdio.h>
#include <string.h>

using namespace fm1par;

static int failures;

static void ok(int cond, const char *what, const char *detail)
{
    printf("  [%s] %s%s%s\n", cond ? "ok" : "FAIL", what,
           !cond && detail ? " -- " : "", !cond && detail ? detail : "");
    if (!cond) failures++;
}

#define BLOCKS 48
static int16_t ref[BLOCKS][FM1_BLOCK * 2];
static int16_t got[BLOCKS][FM1_BLOCK * 2];
static int16_t got2[BLOCKS][FM1_BLOCK * 2];

/* Everything on at once: three noisy voices, both filters, both insert
 * slots, EQ, drive, and a rack with a reverb in it -- so the join is
 * exercised on every kind of buffer a voice can reach (direct to SUM, into
 * an FX channel, and into a mix bus). A split that only ever summed one of
 * those would pass a simpler scene. */
static void scene(fm1::Drone &d, uint8_t split, uint8_t pipe = 0)
{
    d.Init();
    d.SetGlobal(G_SPREAD, 40);
    d.SetGlobal(G_FX(0, G_FX_TYPE), FX_VERB);
    d.SetGlobal(G_FX(0, G_FX_DEST), DEST_MIX1);
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        d.SetParam(v, P_SHAPE, (uint8_t)(41 + v));   /* noise-drawing shapes */
        d.SetParam(v, P_F1_TYPE, F_LP);
        d.SetParam(v, P_F2_TYPE, F_HP);
        d.SetParam(v, P_SL(0, P_SL_TYPE), SL_COMB);
        d.SetParam(v, P_SL(1, P_SL_TYPE), SL_RESO);
        d.SetParam(v, P_DRIVE, 70);
        d.SetParam(v, P_EQ(1, P_EQ_GAIN), 90);
        /* Three different sinks, one per voice: SUM, an FX channel, a bus. */
        d.SetParam(v, P_OUT(0, P_OUT_DEST),
                   v == 0 ? DEST_OUT : (v == 1 ? DEST_FX1 : DEST_MIX2));
        d.SetParam(v, P_OUT(0, P_OUT_GAIN), 110);
        /* and a second cable, so a voice reaches two sets of buffers */
        d.SetParam(v, P_OUT(1, P_OUT_DEST), DEST_MIX3);
        d.SetParam(v, P_OUT(1, P_OUT_GAIN), 80);
        d.SetGate(v, 1);
        d.NoteOn(v, (uint8_t)(40 + v * 7));
    }
    /* An LFO moving a filter, so the matrix runs every block too. */
    d.SetGlobal(G_LFO(0, G_LFO_RATE), 80);
    d.SetGlobal(G_LFO(0, G_LFO_AMT), 127);
    d.SetGlobal(G_MD(0, G_MD_SRC), MD_SRC_LFO1);
    d.SetGlobal(G_MD(0, G_MD_TGT), MT_ABASE + MD_F1CUT);
    d.SetGlobal(G_MD(0, G_MD_AMT), 110);
    d.SnapParams();
    d.SetSplit(split);
    d.SetPipeline(pipe);
}

static void render_into(fm1::Drone &d, int16_t (*dst)[FM1_BLOCK * 2])
{
    for (int b = 0; b < BLOCKS; b++) {
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) dst[b][i] = 0;
        d.Render(dst[b], FM1_BLOCK);
    }
}

/* A backward cable: FX2 feeds FX1, which has already run this sample. That
 * is what drops the whole rack onto its per-sample interleave
 * (fx_rack_has_feedback), and the per-sample path is the one a pipeline
 * could most easily break -- so it gets its own scene rather than being
 * assumed to follow from the forward one. */
static void scene_feedback(fm1::Drone &d, uint8_t split, uint8_t pipe)
{
    scene(d, split, pipe);
    d.SetGlobal(G_FX(1, G_FX_TYPE), FX_LP);
    d.SetGlobal(G_FX_OUT(1, 0, 0), DEST_FX1);       /* backward: 2 -> 1 */
    d.SetGlobal(G_FX_OUT(1, 0, 1), 60);             /* and not at unity */
    d.SetGlobal(G_FX_OUT(0, 0, 0), DEST_OUT);
    d.SnapParams();
    d.SetSplit(split);
    d.SetPipeline(pipe);
}

static int first_diff(void)
{
    for (int b = 0; b < BLOCKS; b++)
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            if (ref[b][i] != got[b][i]) return b;
    return -1;
}

/* THE PIPELINED CONTRACT, stated as an assertion rather than as prose.
 *
 * A pipelined render is NOT the single-core render. It is the single-core
 * render DELAYED BY EXACTLY ONE BLOCK: block 0 comes out silent, because
 * there is no earlier block to emit, and every block after it carries the
 * samples the unpipelined engine put one place earlier. Byte for byte.
 *
 * That is deliberately a stronger statement than "close enough". The thing
 * pipelining is allowed to cost is 5.804 ms of latency and nothing else --
 * not a sample, not a rounding difference, not a different reverb tail. If
 * this ever has to be relaxed to something fuzzy, the split has stopped
 * being understood and the relaxation is the bug.
 *
 * Returns the first block that disagrees, or -1. */
static int first_diff_delayed(int16_t (*g)[FM1_BLOCK * 2])
{
    for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
        if (g[0][i] != 0) return 0;
    for (int b = 1; b < BLOCKS; b++)
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            if (ref[b - 1][i] != g[b][i]) return b;
    return -1;
}

/* --- NOTES THAT LAND INSIDE THE BLOCK ------------------------------------
 *
 * The split's contract is "byte-identical to the single-core render", and
 * sub-block note timing is the first thing that could have made that
 * meaningless: a note now takes effect at a sample rather than at a block
 * boundary, and the voices it takes effect on are split across two cores.
 *
 * So the contract is RESTATED HERE, stronger rather than weaker: identical
 * INCLUDING where in the block each note landed. That is a claim worth
 * making because it is the one a shared cursor would break. The deferred
 * events live on the voice (DroneVoice::ev), so a voice job reads only its
 * own, and `which core rendered this voice` cannot move a note by a sample.
 * If a future change parks them anywhere shared, this is what says so.
 *
 * Every block gets one note per voice, each at a DIFFERENT offset, chosen
 * coprime with the block so no two blocks repeat a pattern -- including
 * offset 0 and the last frame, which are the two edges of the seam.
 */
static uint32_t g_tk;
static uint32_t split_clock(void) { return g_tk; }

static uint32_t tick_of_frame(uint32_t f)
{
    return (f * FM1_TS_DEN + (FM1_TS_NUM - 1u)) / FM1_TS_NUM;
}

static void render_played(fm1::Drone &d, int16_t (*dst)[FM1_BLOCK * 2])
{
    for (int b = 0; b < BLOCKS; b++) {
        /* Stamped inside block b; drained by the render below, which IS
         * block b + 1 as far as the clock is concerned. */
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            uint32_t off = ((uint32_t)b * 53u + v * 79u) % FM1_BLOCK;
            g_tk = tick_of_frame((uint32_t)b * FM1_BLOCK + off);
            d.NoteOn(v, (uint8_t)(36 + (((uint32_t)b + v * 5u) % 24u)), 100, g_tk);
        }
        g_tk = tick_of_frame((uint32_t)(b + 1) * FM1_BLOCK);
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++) dst[b][i] = 0;
        d.Render(dst[b], FM1_BLOCK);
    }
}

static int silent(int16_t (*g)[FM1_BLOCK * 2])
{
    for (int b = 0; b < BLOCKS; b++)
        for (uint32_t i = 0; i < FM1_BLOCK * 2u; i++)
            if (g[b][i]) return 0;
    return 1;
}

int main(void)
{
    static fm1::Drone d;
    const Mode modes[] = { PAR_REFUSE, PAR_INLINE, PAR_THREAD, PAR_CHAOS };
    int m;

    setvbuf(stdout, 0, _IONBF, 0);
    printf("the render split\n");

    /* The reference: no worker, everything here. */
    fm1_par_bind(0);
    scene(d, FM1_VOICES);
    render_into(d, ref);

    /* Splitting with no worker bound must change nothing either -- the
     * hand-over is declined and this core renders the tail itself. */
    scene(d, (uint8_t)(FM1_VOICES - 1));
    render_into(d, got);
    ok(first_diff() < 0, "split requested, no worker: unchanged",
       "the fallback path does not reproduce the single-core render");

    for (m = 0; m < (int)(sizeof modes / sizeof modes[0]); m++) {
        int bad;
        begin(modes[m], -1, 0xBEEFu + (uint32_t)m);
        scene(d, (uint8_t)(FM1_VOICES - 1));
        render_into(d, got);
        bad = first_diff();
        printf("    %-7s jobs %3ld ran-by-worker %3ld\n",
               name(modes[m]), jobs(), ran());
        if (bad >= 0)
            printf("      first differing block: %d\n", bad);
        ok(bad < 0, "identical to the single-core render",
           "the split changes the audio");
        end();
    }

    /* A LOST JOB mid-render. One block is rendered by this core instead,
     * the worker is held, and every block after it is single-core -- and
     * the whole run still has to match, because the fallback does the same
     * work. This is the path a unit with an unreliable core 1 takes. */
    {
        int bad;
        begin(PAR_LOSE, 7);
        scene(d, (uint8_t)(FM1_VOICES - 1));
        render_into(d, got);
        bad = first_diff();
        printf("    %-7s jobs %3ld ran-by-worker %3ld lost %ld held %d\n",
               name(PAR_LOSE), jobs(), ran(), lost(), held());
        if (bad >= 0)
            printf("      first differing block: %d\n", bad);
        ok(lost() == 1, "one job was lost, as asked", 0);
        ok(bad < 0, "a lost job still renders identically",
           "the fallback does not reproduce what the worker would have done");
        end();
    }

    /* --- THE SAME, WITH NOTES INSIDE THE BLOCK ---------------------------
     *
     * See render_played above. Every worker mode again, including a lost
     * job, because a note parked on a voice is state the fallback has to
     * find exactly where the worker would have. */
    {
        printf("\n  notes landing inside the block\n");
        fm1_clock_bind(split_clock);
        fm1_par_bind(0);
        scene(d, FM1_VOICES);
        render_played(d, ref);

        for (m = 0; m < (int)(sizeof modes / sizeof modes[0]); m++) {
            int bad;
            begin(modes[m], -1, 0xC0DEu + (uint32_t)m);
            scene(d, (uint8_t)(FM1_VOICES - 1));
            render_played(d, got);
            bad = first_diff();
            printf("    %-7s jobs %3ld ran-by-worker %3ld\n",
                   name(modes[m]), jobs(), ran());
            if (bad >= 0) printf("      first differing block: %d\n", bad);
            ok(bad < 0, "identical to the single-core render, notes included",
               "where a note lands depends on which core rendered its voice");
            end();
        }
        {
            int bad;
            begin(PAR_LOSE, 7);
            scene(d, (uint8_t)(FM1_VOICES - 1));
            render_played(d, got);
            bad = first_diff();
            if (bad >= 0) printf("      first differing block: %d\n", bad);
            ok(lost() == 1, "one job was lost, as asked", 0);
            ok(bad < 0, "a lost job re-strikes at the same samples",
               "the deferred events were consumed by the job that was lost");
            end();
        }
        /* And put the clock back: everything after this is a block-rate
         * scene, and leaving a clock bound would quietly change what the
         * pipelined assertions below are measuring. */
        fm1_clock_bind(0);
    }

    /* --- THE RACK, PIPELINED ---------------------------------------------
     *
     * The rack consumes what the voices produce, so running it beside them
     * means running it on the PREVIOUS block. That is one block of latency,
     * 5.804 ms at 44.1 kHz, and it is the whole price of the change -- so
     * the contract is not "identical", it is "identical, one block later",
     * and first_diff_delayed says so byte for byte.
     *
     * The latency is UNIFORM. The dry path is held back with the wet one,
     * which is why this compares whole blocks of OUTPUT rather than
     * excusing a difference somewhere in the middle. A version that delayed
     * only the FX return would pass a laxer test and comb-filter at 172 Hz
     * on any patch that sent a voice both straight to OUT and through an
     * insert. */
    printf("\n  the rack on the worker, one block late\n");

    /* The reference is the same unpipelined, unsplit render as above. */
    fm1_par_bind(0);
    scene(d, FM1_VOICES);
    render_into(d, ref);

    /* ASKED FOR BUT NOT AVAILABLE IS NOT ALLOWED TO ADD LATENCY. With no
     * worker there is nothing to overlap, so the rack stays here, on this
     * block -- and the output must be the undelayed one. A pipeline that
     * banked a block anyway would put 5.8 ms into every unit whose core 1
     * cannot start, for nothing. */
    scene(d, (uint8_t)(FM1_VOICES - 1), 1);
    render_into(d, got);
    ok(first_diff() < 0, "pipeline asked for, no worker: no delay, unchanged",
       "the fallback banked a block it had no worker to overlap");

    for (m = 0; m < (int)(sizeof modes / sizeof modes[0]); m++) {
        int bad;
        begin(modes[m], -1, 0xC0DEu + (uint32_t)m);
        scene(d, (uint8_t)(FM1_VOICES - 1), 1);
        render_into(d, got);
        if (modes[m] == PAR_REFUSE) {
            /* run() always declines, so again: no worker, no delay. */
            ok(first_diff() < 0, "REFUSE  no delay, unchanged", 0);
            end();
            continue;
        }
        bad = first_diff_delayed(got);
        printf("    %-7s jobs %3ld ran-by-worker %3ld\n",
               name(modes[m]), jobs(), ran());
        if (bad >= 0) printf("      first differing block: %d\n", bad);
        ok(bad < 0, "identical to the single-core render, one block later",
           "the pipeline changed the audio, not just when it arrives");
        end();
    }

    /* A BACKWARD CABLE still takes the per-sample path, and the pipeline
     * must not have quietly promoted its one-sample feedback into a block.
     * Same assertion, different patch: identical, one block later. If the
     * interleave had moved outside the rack this would read as a 5.8 ms
     * slapback and the bytes would not line up. */
    {
        int bad;
        fm1_par_bind(0);
        scene_feedback(d, FM1_VOICES, 0);
        render_into(d, ref);

        begin(PAR_THREAD, -1, 0xFEEDu);
        scene_feedback(d, (uint8_t)(FM1_VOICES - 1), 1);
        render_into(d, got);
        bad = first_diff_delayed(got);
        if (bad >= 0) printf("      first differing block: %d\n", bad);
        ok(bad < 0, "a backward cable: per-sample path intact, one block later",
           "pipelining changed what a cable pointing backward does");
        end();
    }

    /* --- A LOST PIPELINED JOB, and the contract that is HONESTLY weaker --
     *
     * A voice job can be run twice: RenderVoiceRange clears what it fills,
     * so taking it back costs time and nothing else, and the test above
     * demands byte-identity for exactly that reason.
     *
     * THE RACK CANNOT. It is 128 KiB of delay line, eight reverb cursors
     * and six filter states being READ, MODIFIED AND WRITTEN; a channel run
     * a second time has advanced its line twice. So when the worker is lost
     * PART-WAY THROUGH the rack, this core takes the rack back and some of
     * its channels are processed twice. One block is wrong, once, and then
     * the worker is held and every block after it is single-core.
     *
     * That is not a weakening of fm1_par.h's contract -- that contract
     * already says "one glitch and then one core, never silence". What
     * changes is which assertion can be made, so the assertions are
     * restated rather than dropped:
     *
     *   1. everything BEFORE the lost block is still exactly the delayed
     *      single-core render,
     *   2. the output stays live -- not silence, not a stuck buffer,
     *   3. and it is DETERMINISTIC: the same loss twice gives the same
     *      bytes twice. A glitch that cannot be reproduced cannot be
     *      investigated, and "it only happens sometimes" is how a real
     *      fault hides behind an accepted one. */
    {
        int bad, b, clean = 0;

        fm1_par_bind(0);
        scene(d, FM1_VOICES);
        render_into(d, ref);

        begin(PAR_LOSE, 7);
        scene(d, (uint8_t)(FM1_VOICES - 1), 1);
        render_into(d, got);
        printf("    %-7s jobs %3ld ran-by-worker %3ld lost %ld held %d\n",
               name(PAR_LOSE), jobs(), ran(), lost(), held());
        ok(lost() == 1, "one pipelined job was lost, as asked", 0);
        end();

        /* How far it tracked the delayed reference before the loss. */
        bad = first_diff_delayed(got);
        clean = bad < 0 ? BLOCKS : bad;
        printf("    tracked the delayed reference for %d of %d blocks\n",
               clean, BLOCKS);
        ok(clean >= 7, "every block before the lost one is exact",
           "the pipeline was already wrong before anything was lost");
        ok(!silent(got), "a lost pipelined job does not go silent",
           "the fallback dropped the audio instead of glitching it");

        /* And again, identically. */
        begin(PAR_LOSE, 7);
        scene(d, (uint8_t)(FM1_VOICES - 1), 1);
        render_into(d, got2);
        end();
        for (b = 0; b < BLOCKS; b++)
            if (memcmp(got[b], got2[b], sizeof got[b])) break;
        ok(b == BLOCKS, "the same loss twice gives the same bytes twice",
           "a lost pipelined job is not reproducible, so it cannot be read");
    }

    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
