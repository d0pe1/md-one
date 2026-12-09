/* SPDX-License-Identifier: MIT */
/*
 * THE HELD-KEY LIST, held to the behaviour it exists to restore.
 *
 * The first test here is the bug verbatim: hold C, play E, release E, and
 * ask what should be sounding. The instrument answered "nothing" for its
 * whole life, with C still under a finger. Everything else in this file is
 * the surrounding behaviour that has to keep working while that is fixed --
 * a key pressed twice, a key released that was never down, the priorities,
 * and what happens when somebody leans on the keyboard.
 *
 * Header-only, like test_env: the claim is entirely inside
 * fm1_notestack.h, and linking the engine would only put Braids between the
 * question and the answer.
 */
#include <cstdio>

#include "../engine/fm1_notestack.h"

static int fails;

static void ok(const char *what, int cond, const char *detail)
{
    printf("  [%s] %s%s%s\n", cond ? "ok" : "FAIL", what,
           detail && *detail ? " -- " : "", detail ? detail : "");
    if (!cond) fails++;
}

static void okn(const char *what, int got, int want)
{
    char msg[96];
    snprintf(msg, sizeof msg, "got %d, want %d", got, want);
    ok(what, got == want, got == want ? "" : msg);
}

int main(void)
{
    fm1_nstack_t s;

    printf("note stack\n\n");

    /* --- THE BUG ----------------------------------------------------------
     *
     * Verbatim, because a regression here is a regression in the thing this
     * file was written for. 60 is C, 64 is E. */
    fm1_nstack_clear(&s);
    fm1_nstack_push(&s, 60, 100);
    fm1_nstack_push(&s, 64, 100);
    okn("hold C, play E: E sounds", fm1_nstack_top(&s, NP_LAST), 64);
    fm1_nstack_drop(&s, 64);
    okn("release E: C COMES BACK (this is the bug)",
        fm1_nstack_top(&s, NP_LAST), 60);
    fm1_nstack_drop(&s, 60);
    okn("release C: silence", fm1_nstack_top(&s, NP_LAST), FM1_NSTACK_NONE);

    /* --- priorities -------------------------------------------------------
     *
     * One list, three questions. Built once and asked three ways, which is
     * the property that lets PRIORITY be changed with keys down. */
    fm1_nstack_clear(&s);
    fm1_nstack_push(&s, 60, 100);
    fm1_nstack_push(&s, 72, 100);
    fm1_nstack_push(&s, 55, 100);
    okn("LAST is the newest key", fm1_nstack_top(&s, NP_LAST), 55);
    okn("LOW is the lowest held",  fm1_nstack_top(&s, NP_LOW),  55);
    okn("HIGH is the highest held", fm1_nstack_top(&s, NP_HIGH), 72);
    fm1_nstack_drop(&s, 55);
    okn("LAST after a release is the newest of what is LEFT",
        fm1_nstack_top(&s, NP_LAST), 72);
    okn("LOW after a release", fm1_nstack_top(&s, NP_LOW), 60);

    /* --- a key pressed twice ----------------------------------------------
     *
     * A DAW sends a second note-on without a note-off for every held-note
     * retrigger. Two entries for one key would mean the first release
     * leaves a ghost and the voice never stops. */
    fm1_nstack_clear(&s);
    fm1_nstack_push(&s, 60, 100);
    fm1_nstack_push(&s, 64, 100);
    fm1_nstack_push(&s, 60, 100);
    okn("a repeat moves the key, it does not duplicate it", s.cnt, 2);
    okn("... and it is now the newest", fm1_nstack_top(&s, NP_LAST), 60);
    fm1_nstack_drop(&s, 60);
    okn("... so ONE release lets it go", fm1_nstack_has(&s, 60), 0);

    /* --- a release for a key that was never down --------------------------
     *
     * Two voices can share a channel, so a note-off reaches voices that
     * never took the note. drop() says so rather than silently succeeding,
     * because the caller uses that answer to decide whether anything
     * happened at all. */
    fm1_nstack_clear(&s);
    fm1_nstack_push(&s, 60, 100);
    okn("dropping a key that is not held reports nothing happened",
        fm1_nstack_drop(&s, 64), 0);
    okn("... and leaves the list alone", s.cnt, 1);

    /* --- velocity ---------------------------------------------------------
     *
     * Returning to a held note returns to the note you PLAYED. Without this
     * the release re-velocities the note underneath it and MD_SRC_VEL
     * publishes the wrong number to every matrix row reading it. */
    fm1_nstack_clear(&s);
    fm1_nstack_push(&s, 60, 20);
    fm1_nstack_push(&s, 64, 127);
    fm1_nstack_drop(&s, 64);
    okn("the note that comes back keeps ITS velocity",
        fm1_nstack_vel(&s, fm1_nstack_top(&s, NP_LAST)), 20);
    okn("a key that is not held has no velocity", fm1_nstack_vel(&s, 99), 0);

    /* --- leaning on the keyboard ------------------------------------------
     *
     * Eleven keys into ten slots. The OLDEST goes, because the note least
     * likely to still be under a finger is the one pressed first -- and
     * because refusing the new one would drop the note you can hear. */
    fm1_nstack_clear(&s);
    for (int i = 0; i < FM1_NSTACK + 1; i++)
        fm1_nstack_push(&s, (uint8_t)(40 + i), 100);
    okn("the list does not grow past its depth", s.cnt, FM1_NSTACK);
    okn("the oldest key is the one forgotten", fm1_nstack_has(&s, 40), 0);
    okn("the newest key is kept", fm1_nstack_has(&s, (uint8_t)(40 + FM1_NSTACK)), 1);
    okn("and so is the one after the oldest", fm1_nstack_has(&s, 41), 1);

    /* --- an empty list ----------------------------------------------------
     *
     * 0xFF and not 0: note 0 is C-1, a real note, and a sentinel in range is
     * how an empty stack comes to play a bass note. */
    fm1_nstack_clear(&s);
    ok("an empty list sounds nothing, under every priority",
       fm1_nstack_top(&s, NP_LAST) == FM1_NSTACK_NONE
           && fm1_nstack_top(&s, NP_LOW) == FM1_NSTACK_NONE
           && fm1_nstack_top(&s, NP_HIGH) == FM1_NSTACK_NONE, "");

    printf("\n%d failures\n", fails);
    return fails ? 1 : 0;
}
