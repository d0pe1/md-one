/* SPDX-License-Identifier: MIT */
/*
 * THE TRANSPORT, held to the one property the rig is buying.
 *
 * The first test here is that promise verbatim: two program changes arriving
 * at wildly different moments inside the same bar commit on THE SAME PULSE.
 * That is the entire reason the device counts pulses instead of acting when
 * the message lands -- ClyphX sends from Live's main thread, so arrival is
 * jittery by a few to tens of milliseconds, and the rig was told that jitter
 * would not reach the audio. This file is where that claim is kept honest.
 *
 * Everything after it is the surrounding behaviour that has to keep working:
 * the boundaries, a transport that is running but whose phase is unknown,
 * Song Position Pointer arithmetic, and what happens to a pending patch when
 * somebody hits stop.
 *
 * Header-only, like test_notestack: the claim is entirely inside
 * fm1_transport.h.
 */
#include <cstdio>

#include "../engine/fm1_transport.h"

static int fails;

/* The detail is shown ONLY on failure. It is the reason the assertion would
 * be wrong, so printing it beside an "ok" produces lines like
 * "[ok] jitter moves the commit by zero -- they differ", which reads as a
 * contradiction and trains a reader to stop believing the output. */
static void ok(const char *what, int cond, const char *detail)
{
    printf("  [%s] %s%s%s\n", cond ? "ok" : "FAIL", what,
           !cond && detail && *detail ? " -- " : "",
           !cond && detail ? detail : "");
    if (!cond) fails++;
}

static void okn(const char *what, long got, long want)
{
    char msg[96];
    snprintf(msg, sizeof msg, "got %ld, want %ld", got, want);
    ok(what, got == want, got == want ? "" : msg);
}

/* Run `n` pulses, returning the pulse index (1-based within this run) that
 * the commit fired on, or 0 if it never did. */
/* A SYNTHETIC FRAME CLOCK, shared by every pulse in the file so the tempo
 * estimator sees a steady stream whatever order the cases run in. 919
 * frames a pulse is 120.0 BPM at 44.1 kHz to within a frame, which is the
 * tempo the sync tests below assert against. */
#define TEST_FPP 919u
static uint32_t test_frame;
static uint8_t tick_at(fm1_transport_t *t)
{
    test_frame += TEST_FPP;
    return fm1_transport_tick(t, test_frame);
}

static uint32_t run_until_fire(fm1_transport_t *t, uint32_t n)
{
    for (uint32_t i = 1; i <= n; i++)
        if (tick_at(t)) return i;
    return 0u;
}

int main(void)
{
    fm1_transport_t t;

    printf("midi transport\n\n");

    /* --- THE PROMISE ------------------------------------------------------
     *
     * Two presses, one early in the bar and one late, land together. If this
     * ever fails the rig's whole reason for choosing NEXT BAR over IMMEDIATE
     * is gone. */
    {
        uint32_t fire_early, fire_late;

        fm1_transport_reset(&t);
        fm1_transport_start(&t);
        run_until_fire(&t, 5);                      /* 5 pulses into the bar */
        fm1_transport_arm(&t, FM1_CQ_BAR);
        fire_early = 5u + run_until_fire(&t, FM1_PULSES_PER_BAR);

        fm1_transport_reset(&t);
        fm1_transport_start(&t);
        run_until_fire(&t, 90);                     /* 90 pulses in: late */
        fm1_transport_arm(&t, FM1_CQ_BAR);
        fire_late = 90u + run_until_fire(&t, FM1_PULSES_PER_BAR);

        okn("armed at pulse 5, commits on the bar line", fire_early,
            FM1_PULSES_PER_BAR);
        okn("armed at pulse 90, commits on the SAME pulse", fire_late,
            FM1_PULSES_PER_BAR);
        ok("85 pulses of arrival jitter move the commit by zero",
           fire_early == fire_late, "they differ");
    }

    /* --- strictly the NEXT boundary ---------------------------------------
     *
     * A program change arriving exactly on the bar line waits a whole bar:
     * press in bar N, switch at N+1. The rig expects this and accepts the
     * matching edge case at the other end. */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    okn("armed at pulse 0, it is not already due", fm1_transport_arm(&t, FM1_CQ_BAR), 0);
    okn("... and fires a full bar later, not instantly",
        run_until_fire(&t, 200), FM1_PULSES_PER_BAR);

    /* --- the other boundaries --------------------------------------------- */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    fm1_transport_arm(&t, FM1_CQ_BEAT);
    okn("BEAT is 24 pulses", run_until_fire(&t, 400), 24);

    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    fm1_transport_arm(&t, FM1_CQ_2BAR);
    okn("2 BARS is 192 pulses", run_until_fire(&t, 400), 192);

    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    fm1_transport_arm(&t, FM1_CQ_4BAR);
    okn("4 BARS is 384 pulses", run_until_fire(&t, 500), 384);

    /* A 2-bar boundary armed midway through the FIRST bar lands at the end
     * of the second, not the first: the grid is counted from the song, not
     * from when you asked. */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    run_until_fire(&t, 50);
    fm1_transport_arm(&t, FM1_CQ_2BAR);
    okn("2 BARS armed mid-bar-1 lands at the end of bar 2",
        50u + run_until_fire(&t, 400), 192);

    /* --- IMMEDIATE and nonsense ------------------------------------------- */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    okn("IMMEDIATE says commit now", fm1_transport_arm(&t, FM1_CQ_NOW), 1);
    okn("... and arms nothing", t.armed, 0);
    okn("a policy out of range is treated as IMMEDIATE",
        fm1_transport_arm(&t, (uint8_t)FM1_CQ_NMODES), 1);

    /* --- running is not synced --------------------------------------------
     *
     * THE CASE THAT WOULD OTHERWISE BE SILENTLY WRONG: the device is plugged
     * in while the set is already playing, so pulses arrive but no Start
     * ever did. Counting from the first pulse seen would give a confident
     * bar line on an arbitrary phase -- quantised to a lie. */
    fm1_transport_reset(&t);
    t.running = 1u;                             /* pulses arriving, no Start */
    run_until_fire(&t, 37);
    okn("clock with no Start never claims to be synced", t.synced, 0);
    okn("... so a commit goes immediately rather than on a guessed bar",
        fm1_transport_arm(&t, FM1_CQ_BAR), 1);
    okn("... and the bar phase does not pretend either",
        (long)fm1_transport_bar_phase(&t), 0);

    /* A stopped transport is the same answer for a different reason. */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    fm1_transport_stop(&t);
    okn("stopped: commit immediately", fm1_transport_arm(&t, FM1_CQ_BAR), 1);
    okn("ticks while stopped do not advance the song",
        (long)run_until_fire(&t, 10), 0);
    okn("... and the position is untouched", (long)t.pulses, 0);

    /* --- Song Position Pointer --------------------------------------------
     *
     * SPP counts SIXTEENTHS, not quarters. Six pulses each. Reading it as
     * quarters puts a resumed transport four times too far along -- code
     * that looks right until somebody plays from the middle of a set. */
    fm1_transport_reset(&t);
    fm1_transport_spp(&t, 16u);                 /* 16 sixteenths = one bar */
    okn("SPP 16 is one bar in, not four", (long)t.pulses, FM1_PULSES_PER_BAR);
    okn("SPP supplies the phase Continue does not", t.synced, 1);
    okn("SPP alone does not start anything", t.running, 0);
    okn("a bar boundary lands on the bar grid after SPP",
        (long)fm1_transport_bar_phase(&t), 0);

    /* SPP to a position that is NOT on a bar line, then resume: the next bar
     * is the rest of the bar away, not a whole one. */
    fm1_transport_reset(&t);
    fm1_transport_spp(&t, 18u);                 /* one bar + 2 sixteenths */
    fm1_transport_continue(&t);
    okn("Continue after SPP is running and synced",
        t.running && t.synced, 1);
    okn("... the phase is 12 pulses into the bar",
        (long)fm1_transport_bar_phase(&t), 12);
    fm1_transport_arm(&t, FM1_CQ_BAR);
    okn("... so the next bar line is 84 pulses off, not 96",
        (long)run_until_fire(&t, 200), 84);

    /* Continue with no SPP and no prior Start stays unsynced: resuming does
     * not invent a position. */
    fm1_transport_reset(&t);
    fm1_transport_continue(&t);
    okn("Continue alone does not invent a phase", t.synced, 0);

    /* --- stop with something pending --------------------------------------
     *
     * The boundary it was waiting for is never coming. Landing it is the only
     * behaviour that does not silently lose what somebody asked for. */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    fm1_transport_arm(&t, FM1_CQ_BAR);
    okn("stop fires a pending commit rather than dropping it",
        fm1_transport_stop(&t), 1);
    okn("... and nothing is left armed", t.armed, 0);
    okn("... but the phase survives the stop", t.synced, 1);

    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    okn("stop with nothing pending fires nothing",
        fm1_transport_stop(&t), 0);

    /* --- restart re-zeroes ------------------------------------------------ */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    run_until_fire(&t, 50);
    fm1_transport_start(&t);
    okn("a second Start goes back to the top", (long)t.pulses, 0);

    /* --- disarm ------------------------------------------------------------
     *
     * A second program change inside the same bar replaces the first; the
     * caller re-arms, and the old one must not also fire. */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    fm1_transport_arm(&t, FM1_CQ_BAR);
    fm1_transport_disarm(&t);
    okn("a disarmed commit never fires", (long)run_until_fire(&t, 200), 0);

    /* --- remaining, for the display ---------------------------------------- */
    fm1_transport_reset(&t);
    fm1_transport_start(&t);
    run_until_fire(&t, 10);
    fm1_transport_arm(&t, FM1_CQ_BAR);
    okn("86 pulses left to wait", (long)fm1_transport_remaining(&t), 86);
    okn("nothing armed means nothing to wait for",
        (fm1_transport_disarm(&t), (long)fm1_transport_remaining(&t)), 0);

    printf("\n%d failures\n", fails);
    return fails ? 1 : 0;
}
