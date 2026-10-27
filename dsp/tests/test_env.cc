/* SPDX-License-Identifier: MIT
 *
 * fm1_env_block(e, n) MUST be n calls to fm1_env_tick(e) and nothing else.
 *
 * Why the function exists. A modulation envelope's output is read ONCE a
 * block, and Render advanced it with
 *
 *     for (i = 0; i < chunk; i++) lv = fm1_env_tick(e);
 *
 * -- 256 calls to produce one number. Two of the five stages do the same
 * thing on every one of those samples: SUSTAIN re-assigns a constant and
 * IDLE returns zero. Measured on pi32v2, the four modulation envelopes
 * sitting at the SUSTAIN they default to cost 15,564 cycles a block, which
 * is 39% of the engine's whole fixed per-block overhead, for four values no
 * matrix slot need even be reading.
 *
 * So the block form short-circuits the constant stages and ticks the rest.
 * The ONLY thing that makes that safe is this file: a stage that moves must
 * still move sample by sample, and HOLD -- a counter, not a curve -- must
 * hand over to DECAY on exactly the sample it did before. A short-circuit
 * that lands the transition on a block boundary instead would retime every
 * envelope with a HOLD by up to 5.8 ms, and no listening test would reliably
 * catch five milliseconds.
 *
 * The reference is fm1_env_tick itself, run on a copy. That is the whole
 * claim being made -- NOT that the envelope is correct, which is elsewhere's
 * job, but that making it cheaper changed nothing about it.
 */
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#include "../engine/fm1_env.h"

static int fails;

static void ok(int cond, const char *what)
{
    printf("  [%s] %s\n", cond ? "ok" : "FAIL", what);
    if (!cond) fails++;
}

/* Everything fm1_env_tick may write. A block form that got the LEVEL right
 * and the stage or the hold counter wrong would be wrong on the next block
 * instead of this one, which is harder to see and no less broken. */
static int same(const fm1_env_t *a, const fm1_env_t *b)
{
    return a->level == b->level && a->stage == b->stage
        && a->held == b->held && a->gate == b->gate
        && a->sustain == b->sustain && a->seg_from == b->seg_from
        && a->seg_stage == b->seg_stage;
}

static void setup(fm1_env_t *e, uint8_t atk, uint8_t hold, uint8_t dec,
                  uint8_t sus, uint8_t rel, uint8_t mode,
                  int8_t ca, int8_t cr)
{
    memset(e, 0, sizeof(*e));
    e->mode = mode;
    e->curve_a = ca;
    e->curve_r = cr;
    fm1_env_set_attack(e, atk);
    fm1_env_set_hold(e, hold);
    fm1_env_set_decay(e, dec);
    fm1_env_set_sustain(e, sus);
    fm1_env_set_release(e, rel);
}

/* Run both forms for `blocks` blocks of `n` and compare after every one.
 * Comparing per block rather than only at the end is deliberate: a drift
 * that cancels out by the last block is still a different envelope. */
static void run(const char *what, fm1_env_t seed, uint32_t n, uint32_t blocks,
                uint32_t release_at)
{
    fm1_env_t fast = seed, slow = seed;
    uint32_t b, i;
    int bad = 0, firstbad = 0;

    for (b = 0; b < blocks; b++) {
        if (b == release_at) {
            fm1_env_gate(&fast, 0);
            fm1_env_gate(&slow, 0);
        }
        int32_t lf = fm1_env_block(&fast, n);
        int32_t ls = 0;
        for (i = 0; i < n; i++) ls = fm1_env_tick(&slow);
        if ((lf != ls || !same(&fast, &slow)) && !bad) {
            bad = 1;
            firstbad = (int)b;
            printf("      block %u: block form level %ld stage %u held %lu,"
                   " ticks %ld stage %u held %lu\n",
                   b, (long)lf, fast.stage, (unsigned long)fast.held,
                   (long)ls, slow.stage, (unsigned long)slow.held);
        }
    }
    if (bad) printf("      first difference at block %d\n", firstbad);
    ok(!bad, what);
}

int main(void)
{
    fm1_env_t e;

    printf("the block-rate envelope step\n");

    /* THE ONE THAT PAYS FOR THE CHANGE: gated open, nothing moving. The
     * engine's own defaults for a modulation envelope -- SUSTAIN 127 -- so
     * this is the stage all four of them sit in from boot. */
    setup(&e, 8, 0, 40, 127, 20, ENV_M_ANALOG, 127, 127);
    fm1_env_gate(&e, 1);
    run("attack into a full sustain, 64 blocks of 256", e, 256, 64, 1000);

    /* A HOLD that does not divide the block. hold_len for 40 is hundreds of
     * samples, so the handover to DECAY lands mid-block and a short-circuit
     * that rounded it to a boundary would show here and nowhere else. */
    setup(&e, 20, 40, 60, 90, 30, ENV_M_ANALOG, 127, 127);
    fm1_env_gate(&e, 1);
    run("a hold segment handing over mid-block", e, 256, 64, 1000);

    /* A hold LONGER than a block, so the counter has to survive several. */
    setup(&e, 4, 100, 60, 64, 30, ENV_M_ANALOG, 100, 100);
    fm1_env_gate(&e, 1);
    run("a hold segment spanning many blocks", e, 256, 200, 1000);

    /* Sustain at ZERO, which ends in IDLE -- the stage fm1_env_idle() reads
     * and the one that lets Render skip the envelope entirely. */
    setup(&e, 0, 0, 30, 0, 20, ENV_M_ANALOG, 127, 127);
    fm1_env_gate(&e, 1);
    run("decay to a zero sustain, then idle", e, 256, 64, 1000);

    /* RELEASE, entered mid-run, so the block form has to notice a stage it
     * did not start in. */
    setup(&e, 10, 10, 50, 100, 70, ENV_M_ANALOG, 127, 127);
    fm1_env_gate(&e, 1);
    run("released at block 8, run to silence", e, 256, 96, 8);

    /* DIGITAL: straight lines, which ARRIVE rather than approach, so the
     * segment ends on an exact sample. */
    setup(&e, 15, 20, 45, 80, 25, ENV_M_DIGITAL, 0, 0);
    fm1_env_gate(&e, 1);
    run("digital mode, straight segments", e, 256, 96, 40);

    /* The LOGARITHMIC curve, whose step is a fraction of what has been
     * TRAVELLED and so depends on seg_from -- the one piece of state a
     * block form could plausibly forget to carry. */
    setup(&e, 30, 0, 50, 70, 40, ENV_M_ANALOG, -127, -127);
    fm1_env_gate(&e, 1);
    run("logarithmic curves, which read seg_from", e, 256, 96, 40);

    /* Block sizes that are not 256. Render chunks by FM1_BLOCK but is called
     * with whatever the driver hands it, and 1 is the degenerate case where
     * the two forms must be the same code path. */
    setup(&e, 12, 24, 36, 48, 60, ENV_M_ANALOG, 60, 60);
    fm1_env_gate(&e, 1);
    run("blocks of 1", e, 1, 4000, 2000);

    setup(&e, 12, 24, 36, 48, 60, ENV_M_ANALOG, 60, 60);
    fm1_env_gate(&e, 1);
    run("blocks of 7, which divide nothing", e, 7, 2000, 900);

    setup(&e, 12, 24, 36, 48, 60, ENV_M_ANALOG, 60, 60);
    fm1_env_gate(&e, 1);
    run("blocks of 255", e, 255, 200, 90);

    /* An envelope that was never gated: IDLE from the start, and the block
     * form must not wake it. */
    setup(&e, 8, 0, 40, 127, 20, ENV_M_ANALOG, 127, 127);
    run("never gated: still idle after 64 blocks", e, 256, 64, 1000);

    /* A zero-length block changes nothing and returns what the tick loop's
     * accumulator would have held, which is zero. */
    {
        setup(&e, 8, 0, 40, 127, 20, ENV_M_ANALOG, 127, 127);
        fm1_env_gate(&e, 1);
        fm1_env_t before = e;
        int32_t v = fm1_env_block(&e, 0);
        ok(v == 0 && same(&e, &before), "a block of zero moves nothing");
    }

    printf("\n%d failures\n", fails);
    return fails ? 1 : 0;
}
