/* SPDX-License-Identifier: MIT
 *
 * WHERE A NOTE LANDS INSIDE THE BLOCK.
 *
 * This is a JITTER test, not a latency test, and the distinction is the
 * whole point. Nothing here asks the engine to be faster. It asks it to be
 * REGULAR: the same rhythm played in, the same rhythm out, whatever fraction
 * of a block each note happened to arrive at.
 *
 * The engine applies everything at a block boundary, so before sub-block
 * timing existed every onset was rounded up to the next multiple of 256
 * frames. Feed it a steady pulse whose period is NOT a multiple of 256 and
 * the output onsets cannot be steady: they alternate between two spacings
 * that differ by a whole block -- 5.804 ms at 44.1 kHz, which at the owner's
 * 145 BPM is 5.6% of a sixteenth, arriving at a different fraction every
 * time. That is what a player hears as looseness, and it is bigger than USB
 * framing and bigger than a DAW's own scheduling jitter.
 *
 * So: a pulse at 437 frames -- 1.7 blocks, deliberately coprime with 256, so
 * every note lands at a different offset -- and the assertion is that
 * consecutive onsets stay 437 apart. Before the change they read
 * 256/512/512/256/...; after they read 437 every time.
 *
 * HOW AN ONSET IS MEASURED. The voice decays to exactly zero between notes
 * (ATTACK 0, DECAY 0, SUSTAIN 0), and an idle voice is skipped outright by
 * the render, so the bus is bit-zero in the gaps. The onset is therefore the
 * first non-zero frame after a gap -- no threshold to tune, no detector to
 * be wrong about. The only slack is that the oscillator's own first sample
 * after a strike need not be non-zero, which can move one reading by a
 * frame or two; the tolerance is 3 frames against an error of up to 255.
 *
 * THE CLOCK IS FAKE AND EXACT. tick_of_frame() is the inverse of the
 * conversion in fm1_clock.h, so the test drives the real stamping path --
 * the 12-bit truncation included -- rather than a shortcut around it.
 */
#include "../engine/fm1_drone.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void ok(int cond, const char *what, const char *detail)
{
    printf("  [%s] %s%s%s\n", cond ? "ok" : "FAIL", what,
           !cond && detail ? " -- " : "", !cond && detail ? detail : "");
    if (!cond) failures++;
}

/* --- the fake clock ------------------------------------------------------ */

static uint32_t g_ticks;
static uint32_t fake_clock(void) { return g_ticks; }

/* The inverse of fm1_ticks_to_frames, rounded UP so that converting back
 * lands on the frame asked for rather than one below it. */
static uint32_t tick_of_frame(uint32_t f)
{
    return (f * FM1_TS_DEN + (FM1_TS_NUM - 1u)) / FM1_TS_NUM;
}

/* --- the scene ----------------------------------------------------------- */

#define SPACING 437u            /* frames between notes: 1.707 blocks */
#define NOTES   12u
#define WARMUP  4u              /* blocks before the first note */
#define NB      (WARMUP + (NOTES * SPACING) / FM1_BLOCK + 4u)

static int16_t buf[NB][FM1_BLOCK * 2];

/* One voice, loud, percussive, straight out. No filters, no insert slots, no
 * rack: anything with a tail would put sound in the gaps the onsets are
 * measured against. */
static void scene(fm1::Drone &d)
{
    d.Init();
    d.SetParam(0, P_SHAPE,   9);            /* TRIPLE SAW */
    d.SetParam(0, P_LEVEL,   120);
    d.SetParam(0, P_ATTACK,  0);
    d.SetParam(0, P_DECAY,   0);
    d.SetParam(0, P_SUSTAIN, 0);
    d.SetParam(0, P_DEST,    DEST_OUT);
    d.SnapParams();
    /* NO SetGate HERE. A note-on raises the gate itself, and opening it in
     * the scene would put a burst at frame zero that is not one of the
     * notes being measured. */
}

/* Render NB blocks, delivering note k at absolute frame k * SPACING + PHASE.
 *
 * A note is PUSHED during the block it arrives in and applied in the next
 * one, which is exactly what the firmware does: the main loop enqueues, the
 * audio interrupt drains at the top of its block. So the expected onset is
 * the arrival frame plus one whole block -- a constant. */
static void play(fm1::Drone &d, uint32_t phase, int stamped)
{
    uint32_t k = 0;
    for (uint32_t b = 0; b < NB; b++) {
        /* everything that arrived during the previous block */
        while (k < NOTES) {
            uint32_t t = WARMUP * FM1_BLOCK + k * SPACING + phase;
            if (b == 0 || t / FM1_BLOCK != b - 1u) break;
            g_ticks = tick_of_frame(t);
            d.NoteOn(0, 48, 100, stamped ? g_ticks : 0u);
            k++;
        }
        g_ticks = tick_of_frame(b * FM1_BLOCK);
        memset(buf[b], 0, sizeof buf[b]);
        d.Render(buf[b], FM1_BLOCK);
    }
}

/* First non-zero frame of each burst, in absolute frames.
 *
 * A burst has to be preceded by GAP frames of digital silence to count. A
 * waveform crosses zero inside a burst -- and can land exactly on zero in
 * both channels at once -- so "the first non-zero sample after any zero
 * sample" finds extra onsets in the middle of a note. The gap is 64 frames,
 * well under the 437 between notes and well over any crossing. */
#define GAP 64u

static uint32_t onsets(uint32_t *out, uint32_t max)
{
    uint32_t n = 0, quiet = GAP;
    for (uint32_t b = 0; b < NB; b++)
        for (uint32_t i = 0; i < FM1_BLOCK; i++) {
            if (buf[b][2 * i] == 0 && buf[b][2 * i + 1] == 0) { quiet++; continue; }
            if (quiet >= GAP && n < max) out[n++] = b * FM1_BLOCK + i;
            quiet = 0;
        }
    return n;
}

int main(void)
{
    static fm1::Drone d;
    uint32_t on[NOTES * 2];
    uint32_t n;

    printf("note placement inside the block\n\n");

    /* --- 1. STAMPED: the spacing survives -------------------------------- */
    fm1_clock_bind(fake_clock);
    scene(d);
    play(d, 101u, 1);
    n = onsets(on, NOTES * 2);

    printf("  pulse every %u frames, onsets measured at:\n   ", SPACING);
    for (uint32_t i = 0; i < n; i++) printf(" %u", on[i]);
    printf("\n    spacings:");
    for (uint32_t i = 1; i < n; i++) printf(" %d", (int)(on[i] - on[i - 1]));
    printf("\n");

    {
        int worst = 0;
        char why[96];
        ok(n == NOTES, "every note sounded", "a note was lost or merged");
        for (uint32_t i = 1; i < n; i++) {
            int e = (int)(on[i] - on[i - 1]) - (int)SPACING;
            if (e < 0) e = -e;
            if (e > worst) worst = e;
        }
        snprintf(why, sizeof why, "worst spacing error %d frames", worst);
        ok(n == NOTES && worst <= 3,
           "the rhythm comes out with the spacing it went in with", why);
        printf("    worst spacing error: %d frames (%.3f ms)\n",
               worst, worst / 44.1);
    }

    /* --- 2. THE LATENCY IS A CONSTANT ------------------------------------
     *
     * One block, every note, which is the thing that makes it inaudible.
     * Asserted separately from the spacing because "regular" and "one block
     * late" are different claims and a change could break either. */
    {
        int worst = 0;
        char why[96];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t want = WARMUP * FM1_BLOCK + i * SPACING + 101u + FM1_BLOCK;
            int e = (int)on[i] - (int)want;
            if (e < 0) e = -e;
            if (e > worst) worst = e;
        }
        snprintf(why, sizeof why, "worst placement error %d frames", worst);
        ok(n == NOTES && worst <= 3,
           "every note is exactly one block late, not 'up to' one block", why);
    }

    /* --- 3. UNSTAMPED DEGRADES TO THE BLOCK BOUNDARY ---------------------
     *
     * A source that cannot be stamped gets offset 0 and says so, rather than
     * an invented position -- and with NO CLOCK BOUND AT ALL the engine is
     * the one it was before any of this existed. That is the claim the
     * firmware's panel keys and every host tool rest on, so it is checked
     * rather than assumed: the onsets must land on block boundaries, and
     * the spacing must therefore be the ragged thing this change exists to
     * remove. If this test ever stops failing its spacing check, sub-block
     * timing has leaked into a path that was supposed to opt out. */
    {
        int ragged = 0, aligned = 1;
        fm1_clock_bind(0);
        scene(d);
        play(d, 101u, 0);
        n = onsets(on, NOTES * 2);
        for (uint32_t i = 0; i < n; i++)
            if (on[i] % FM1_BLOCK != 0) aligned = 0;
        for (uint32_t i = 1; i < n; i++)
            if (on[i] - on[i - 1] != SPACING) ragged = 1;
        printf("\n  no clock bound -- onsets:\n   ");
        for (uint32_t i = 0; i < n; i++) printf(" %u", on[i]);
        printf("\n");
        ok(n == NOTES && aligned,
           "with no clock, every onset is on a block boundary",
           "an unstamped source got a sub-block position from somewhere");
        ok(ragged,
           "and the spacing is ragged, which is what was being fixed",
           "the block-rate path is already regular, so this proves nothing");
    }

    /* --- 4. TWO NOTES IN ONE BLOCK KEEP THEIR ORDER ----------------------
     *
     * Offsets are not a licence to reorder. Two notes to the same voice
     * inside one block are two strikes, in the order they were played, and
     * a stamp that arrives out of order is pulled forward onto its
     * predecessor rather than allowed to overtake it. The observable here is
     * the pitch: the SECOND note is what the voice is left sounding. */
    {
        fm1_clock_bind(fake_clock);
        scene(d);
        for (uint32_t b = 0; b < 4; b++) {
            g_ticks = tick_of_frame(b * FM1_BLOCK);
            memset(buf[b], 0, sizeof buf[b]);
            d.Render(buf[b], FM1_BLOCK);
        }
        /* Both inside block 3, the later one stamped EARLIER. */
        g_ticks = tick_of_frame(3 * FM1_BLOCK + 200u);
        d.NoteOn(0, 48, 100, g_ticks);
        g_ticks = tick_of_frame(3 * FM1_BLOCK + 40u);
        d.NoteOn(0, 72, 100, g_ticks);
        g_ticks = tick_of_frame(4 * FM1_BLOCK);
        memset(buf[4], 0, sizeof buf[4]);
        d.Render(buf[4], FM1_BLOCK);
        ok(d.VoiceState(0).note == 72,
           "a stamp that arrives out of order does not overtake",
           "the earlier-stamped note won, so the player's order was lost");
    }

    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
