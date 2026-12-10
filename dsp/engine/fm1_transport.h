/* SPDX-License-Identifier: MIT */
/*
 * THE MIDI TRANSPORT, and where the next bar line is.
 *
 * NOT dsp/shared/fm1_clock.h, which is the sample clock the engine stamps
 * blocks with. This is the other kind of time: 24 pulses per quarter note
 * arriving from a DAW, and the question "when does the bar turn over".
 *
 * It exists so a program change can land ON A BOUNDARY rather than whenever
 * the message happened to arrive. The rig's reasoning, from the other side:
 * ClyphX sends from a Remote Script on Live's main thread, so a program
 * change leaves a few to tens of milliseconds after the bar line and the
 * delay varies. Counting pulses makes the arrival time irrelevant -- the
 * patch lands on the pulse that crosses the boundary no matter how jittery
 * the message was.
 *
 * WHAT "SYNCED" MEANS, AND WHY IT IS NOT THE SAME AS "RUNNING".
 *
 * Clock pulses alone do not say where the bar is. A device plugged in while
 * the set is already playing sees 0xF8 forever and has no idea which pulse
 * is the downbeat. Counting from the first pulse it happens to see would put
 * every commit on a confident, arbitrary, WRONG phase -- a bar line that
 * drifts from the one everybody else hears.
 *
 * So phase comes only from a message that states it: Start (back to zero) or
 * Song Position Pointer (an explicit position). Without one of those this
 * reports UNSYNCED and callers commit immediately, which is honest and
 * audible, rather than quantised to a lie. The moment the transport stops
 * and starts again, phase locks.
 *
 * 4/4 IS ASSUMED, because MIDI clock does not carry a time signature -- there
 * is no message to read it from. FM1_BEATS_PER_BAR is the one place to change
 * if that ever stops being true, and the rig it was written for is 4/4.
 */
#ifndef FM1_TRANSPORT_H
#define FM1_TRANSPORT_H

#include <stdint.h>

#define FM1_PPQN            24u     /* MIDI's fixed rate: pulses per quarter */
#define FM1_BEATS_PER_BAR    4u     /* assumed; see the header comment */
#define FM1_PULSES_PER_BEAT FM1_PPQN
#define FM1_PULSES_PER_BAR  (FM1_PPQN * FM1_BEATS_PER_BAR)      /* 96 */

/* A Song Position Pointer counts MIDI BEATS, which are SIXTEENTH notes and
 * not quarters -- six pulses each, not 24. Getting this wrong puts a resumed
 * transport exactly four times too far along, which looks like working code
 * until somebody starts playback from the middle of an arrangement. */
#define FM1_PULSES_PER_SPP   6u

/* Commit boundaries. The order is the knob order, and NOW is 0 so that a
 * zeroed setting means "behave as the instrument did before this existed". */
enum {
    FM1_CQ_NOW = 0,
    FM1_CQ_BEAT,
    FM1_CQ_BAR,
    FM1_CQ_2BAR,
    FM1_CQ_4BAR,
    FM1_CQ_NMODES
};

static const char *const FM1_CQ_NAME[FM1_CQ_NMODES] = {
    "IMMEDIATE", "BEAT", "BAR", "2 BARS", "4 BARS"
};

/* Pulses in each boundary. NOW is 0 and is never used as a divisor -- every
 * caller takes the immediate path before it could be. */
static const uint16_t FM1_CQ_PULSES[FM1_CQ_NMODES] = {
    0u,
    FM1_PULSES_PER_BEAT,            /*  24 */
    FM1_PULSES_PER_BAR,             /*  96 */
    FM1_PULSES_PER_BAR * 2u,        /* 192 */
    FM1_PULSES_PER_BAR * 4u         /* 384 */
};

typedef struct {
    uint32_t pulses;        /* since the last Start / SPP, only while running */
    uint32_t due;           /* the pulse an armed commit fires on */
    uint8_t  running;       /* Start or Continue seen, no Stop since */
    uint8_t  synced;        /* the phase is KNOWN: Start or SPP seen */
    uint8_t  armed;         /* something is waiting for `due` */
} fm1_transport_t;

static inline void fm1_transport_reset(fm1_transport_t *t)
{
    t->pulses = 0u;
    t->due = 0u;
    t->running = 0u;
    t->synced = 0u;
    t->armed = 0u;
}

/* 0xFA. "From the top": the position is zero and now known. */
static inline void fm1_transport_start(fm1_transport_t *t)
{
    t->pulses = 0u;
    t->running = 1u;
    t->synced = 1u;
}

/* 0xFB. Resume WITHOUT restating the position, so it keeps whatever phase we
 * already had -- and keeps NOT having one if we never did. A DAW that starts
 * from a position other than zero sends SPP first, which is what supplies it.
 */
static inline void fm1_transport_continue(fm1_transport_t *t)
{
    t->running = 1u;
}

/* 0xF2, in MIDI beats (sixteenths). Sent while STOPPED, before Continue, so
 * it sets the position without starting anything. */
static inline void fm1_transport_spp(fm1_transport_t *t, uint16_t beats)
{
    t->pulses = (uint32_t)beats * FM1_PULSES_PER_SPP;
    t->synced = 1u;
}

/* 0xFC. Returns 1 if an armed commit should fire NOW.
 *
 * A PENDING PATCH FIRES ON STOP rather than being thrown away. The boundary
 * it was waiting for is never coming -- the pulses have stopped -- so the
 * choice is between landing it and silently losing it. Somebody who pressed
 * a pad and then stopped the transport still asked for that patch, and an
 * instrument that quietly refuses is an instrument you stop trusting mid-set.
 *
 * `synced` SURVIVES A STOP. Phase is a property of the song position, not of
 * whether it is moving, and Live's Stop/Continue around a loop would
 * otherwise drop us to unsynced for no reason. */
static inline uint8_t fm1_transport_stop(fm1_transport_t *t)
{
    uint8_t fire = t->armed;
    t->running = 0u;
    t->armed = 0u;
    return fire;
}

/* 0xF8. Returns 1 on the pulse an armed commit is due -- and that return is
 * the whole point of the file: the caller commits RIGHT HERE, inside the
 * handler for the pulse that crossed the line, not on a later loop pass that
 * would add its own jitter back on top. */
static inline uint8_t fm1_transport_tick(fm1_transport_t *t)
{
    if (!t->running)
        return 0u;
    t->pulses++;
    if (t->armed && t->pulses >= t->due) {
        t->armed = 0u;
        return 1u;
    }
    return 0u;
}

/* Ask for a commit at the next `q` boundary.
 *
 * Returns 1 if the caller should commit IMMEDIATELY and nothing is armed:
 * the policy is NOW, or the transport is stopped, or its phase is unknown.
 * Returns 0 when a commit is armed and `tick` will report it.
 *
 * STRICTLY THE NEXT BOUNDARY, never this one. A program change that arrives
 * exactly on the bar line waits a full bar: press in bar N, switch at N+1,
 * which is what the rig expects and what every queued-pattern box does. The
 * rig accepts the matching edge case -- a press landing in the last sixteenth
 * before the line slips a bar -- rather than carrying a guard window, which
 * would only move the ambiguity somewhere less predictable. */
static inline uint8_t fm1_transport_arm(fm1_transport_t *t, uint8_t q)
{
    uint32_t n;
    if (q == (uint8_t)FM1_CQ_NOW || q >= (uint8_t)FM1_CQ_NMODES
        || !t->running || !t->synced) {
        t->armed = 0u;
        return 1u;
    }
    n = FM1_CQ_PULSES[q];
    t->due = (t->pulses / n + 1u) * n;
    t->armed = 1u;
    return 0u;
}

static inline void fm1_transport_disarm(fm1_transport_t *t)
{
    t->armed = 0u;
}

/* Where we are inside the bar, 0 .. FM1_PULSES_PER_BAR-1. This is what the
 * delivery report is measured against: the rig asked for the program
 * change's arrival relative to the bar line AND the commit's, to show that
 * the second is steady however much the first moves. */
static inline uint32_t fm1_transport_bar_phase(const fm1_transport_t *t)
{
    return t->synced ? t->pulses % FM1_PULSES_PER_BAR : 0u;
}

/* Pulses still to wait, 0 if nothing is armed. For the display. */
static inline uint32_t fm1_transport_remaining(const fm1_transport_t *t)
{
    return (t->armed && t->due > t->pulses) ? t->due - t->pulses : 0u;
}

#endif /* FM1_TRANSPORT_H */
