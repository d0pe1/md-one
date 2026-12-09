/* SPDX-License-Identifier: MIT */
/*
 * WHICH HELD NOTE A MONOPHONIC VOICE SHOULD BE PLAYING.
 *
 * THE BUG THIS EXISTS TO FIX. A voice remembered exactly one note --
 * st.note[v] in firmware/src/drone.c -- and a note-off only took if it named
 * that note. So: hold C, play E, release E. The voice goes silent while C is
 * still under your finger, and releasing C then does nothing at all, because
 * the voice stopped believing in C the moment E arrived. Every voice in this
 * instrument is already monophonic; what was missing was never a mono MODE,
 * it was the bookkeeping every monophonic synth has had since 1971.
 *
 * IN dsp/ AND NOT BESIDE pick_voices(), which is where the rest of the note
 * routing lives. This is pure logic -- a list, three orderings, no hardware
 * and no timing -- so putting it here means `make test` covers it, where
 * anything in drone.c is reachable only by booting the emulator and playing
 * it. A rule that is only exercised by hand is a rule that drifts; the whole
 * reason this file is separate is that test_notestack.cc can hold it to all
 * three priorities and the overflow without an instrument in the room.
 *
 * MIT, like everything in dsp/, and it stays that way: nothing here includes
 * anything from firmware/, and the priority arrives as an argument rather
 * than being read out of a global, so the GPL side is a caller and never a
 * dependency.
 */
#ifndef FM1_NOTESTACK_H
#define FM1_NOTESTACK_H

#include <stdint.h>

#include "fm1_params.h"     /* NP_LAST, NP_LOW, NP_HIGH */

/* TEN, WHICH IS HOW MANY FINGERS. A monophonic voice cannot sound more than
 * one of these, so the depth only decides how much held-key history survives
 * a pile-up -- and ten is the point past which a person has run out of hands.
 * Three voices cost 33 bytes in all, which is not a number worth optimising.
 *
 * An eleventh note does not fail: the OLDEST is forgotten, because the note
 * you are least likely to still be holding is the one you pressed first, and
 * a stack that refuses new notes when full would drop the note you can hear
 * rather than one you cannot. */
#define FM1_NSTACK 10

/* 0xFF, not 0: note 0 is a real MIDI note (C-1) and a sentinel that collides
 * with a value in range is how an empty stack comes to play a bass note. */
#define FM1_NSTACK_NONE 0xFFu

typedef struct {
    uint8_t n[FM1_NSTACK];  /* held notes, OLDEST FIRST -- so the newest is
                             * n[cnt - 1] and LAST priority is a read, not a
                             * search */
    /* THE VELOCITY EACH ONE WAS PLAYED AT, carried because returning to a
     * held note has to return to the note you played, not to the one you
     * just let go of. Ten more bytes a voice; the alternative is a release
     * that quietly re-velocities the note underneath it, which MD_SRC_VEL
     * would publish to the whole matrix. */
    uint8_t vel[FM1_NSTACK];
    uint8_t cnt;
} fm1_nstack_t;

static inline void fm1_nstack_clear(fm1_nstack_t *s)
{
    s->cnt = 0;
}

/* Is this note held? Used by the caller to tell a real release from the
 * note-off a DAW sends for a key this voice never took. */
static inline uint8_t fm1_nstack_has(const fm1_nstack_t *s, uint8_t note)
{
    uint8_t i;
    for (i = 0; i < s->cnt; i++)
        if (s->n[i] == note) return 1u;
    return 0u;
}

/* PUSH. A note already held is MOVED to the top rather than stored twice:
 * two entries for one key means the first note-off leaves a ghost behind and
 * the voice never releases. (A DAW that sends a second note-on without a
 * note-off is not misbehaving -- it is what every held-note retrigger looks
 * like on the wire.) */
static inline void fm1_nstack_push(fm1_nstack_t *s, uint8_t note, uint8_t vel)
{
    uint8_t i, j;
    for (i = 0; i < s->cnt; i++) {
        if (s->n[i] != note) continue;
        for (j = (uint8_t)(i + 1u); j < s->cnt; j++) {
            s->n[j - 1u]   = s->n[j];
            s->vel[j - 1u] = s->vel[j];
        }
        s->n[s->cnt - 1u]   = note;
        s->vel[s->cnt - 1u] = vel;
        return;
    }
    if (s->cnt >= (uint8_t)FM1_NSTACK) {
        /* Forget the oldest. See the note on FM1_NSTACK above. */
        for (j = 1u; j < (uint8_t)FM1_NSTACK; j++) {
            s->n[j - 1u]   = s->n[j];
            s->vel[j - 1u] = s->vel[j];
        }
        s->cnt = (uint8_t)(FM1_NSTACK - 1u);
    }
    s->vel[s->cnt]  = vel;
    s->n[s->cnt++]  = note;
}

/* The velocity a held note was played at, or 0 if it is not held. */
static inline uint8_t fm1_nstack_vel(const fm1_nstack_t *s, uint8_t note)
{
    uint8_t i;
    for (i = 0; i < s->cnt; i++)
        if (s->n[i] == note) return s->vel[i];
    return 0u;
}

/* DROP. Returns 1 if the note was held, so the caller can ignore a note-off
 * for a key that never reached this voice. */
static inline uint8_t fm1_nstack_drop(fm1_nstack_t *s, uint8_t note)
{
    uint8_t i, j;
    for (i = 0; i < s->cnt; i++) {
        if (s->n[i] != note) continue;
        for (j = (uint8_t)(i + 1u); j < s->cnt; j++) {
            s->n[j - 1u]   = s->n[j];
            s->vel[j - 1u] = s->vel[j];
        }
        s->cnt--;
        return 1u;
    }
    return 0u;
}

/* WHICH ONE SHOULD BE SOUNDING, or FM1_NSTACK_NONE when nothing is held.
 *
 * LAST is the top of the stack and the other two are a scan. All three are
 * computed from the SAME list -- the priority is not a mode the stack is
 * built in, it is a question asked of it -- so changing PRIORITY while keys
 * are down answers differently on the next event without any state having to
 * be rebuilt or invalidated.
 *
 * Ties cannot happen: a note is in the list once (see push). */
static inline uint8_t fm1_nstack_top(const fm1_nstack_t *s, uint8_t prio)
{
    uint8_t i, best;
    if (!s->cnt) return (uint8_t)FM1_NSTACK_NONE;
    if (prio == (uint8_t)NP_LAST) return s->n[s->cnt - 1u];
    best = s->n[0];
    for (i = 1u; i < s->cnt; i++) {
        if (prio == (uint8_t)NP_LOW) { if (s->n[i] < best) best = s->n[i]; }
        else                         { if (s->n[i] > best) best = s->n[i]; }
    }
    return best;
}

#endif /* FM1_NOTESTACK_H */
