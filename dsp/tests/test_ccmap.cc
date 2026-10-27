/* SPDX-License-Identifier: MIT
 *
 * The MIDI CC address space: can a host actually reach every parameter?
 *
 * docs/dsp/HOST_CONTROL.md section 2 counted what a computer can touch and
 * found 295 of 494, with the entire modulation matrix, three LFOs, every
 * modulation envelope and all four mix buses off the map entirely. Section 4
 * decided the fix: page the globals across MIDI channels 5, 6 and 7, with
 * each page avoiding the ten reserved CC numbers (0, 32 bank select and
 * 120-127 channel mode), 118 usable numbers a page, 354 addresses for 308
 * parameters.
 *
 * Two real defects go with it, and both are tested here rather than argued:
 *
 *   - A DAW's Reset All Controllers wrote a reverb parameter. The global
 *     auto-assignment is cc = idx + 19 with no skips, so indices 101-108 land
 *     on CC 120-127 and CC 121 -- which many hosts emit on transport stop --
 *     writes FX4 P16.
 *   - LFO1 AMOUNT claimed CC 123 and could never receive it, because
 *     drone.c:743 consumes CC 123 as All Notes Off before the channel is ever
 *     examined. The map advertised a parameter as reachable that was not.
 *
 * NOTHING HERE CALLS THE ENGINE'S OWN ADDRESS HELPERS. The scheme is written
 * out again below, from the document, as a literal walk over the 128 CC
 * numbers skipping the reserved ten -- because a test that computes its
 * expectation by calling the function under test asserts nothing at all. And
 * the map is read back by WATCHING THE ENGINE: for every (channel, CC) pair
 * the real handler is driven and the 308 globals are scanned for the one that
 * moved. That is the end-to-end address, not the map function's opinion of it.
 */
#include <stdio.h>
#include <string.h>

#include "../engine/fm1_params.h"
#include "../engine/fm1_drone_c.h"

static int failures = 0;

static void ok(int cond, const char *what, const char *detail)
{
    printf("  %-54s %s\n", what, cond ? "ok" : "FAIL");
    if (!cond) {
        printf("  %-54s    %s\n", "", detail);
        failures++;
    }
}

/* --- the scheme, restated from docs/dsp/HOST_CONTROL.md section 4 --------- */

#define PAGE_SLOTS 118      /* 128 - 10 reserved */
#define PAGE_CH0   4        /* 0-based channel index: MIDI channel 5 */
#define PAGES      3        /* channels 5, 6, 7 */

#define LEGACY_CH  15       /* 0-based: MIDI channel 16, the legacy page */

/* The ten numbers a page may not use. 0 and 32 are Bank Select MSB/LSB;
 * 120-127 are the channel mode messages, of which 121 (Reset All Controllers)
 * and 123 (All Notes Off) are the two a host emits without being asked. */
static int reserved_cc(int cc)
{
    return cc == 0 || cc == 32 || (cc >= 120 && cc <= 127);
}

/* Slot -> CC, as the plain walk the document describes: count the numbers
 * that are not reserved and take the slot'th one. */
static int slot_to_cc(int slot)
{
    int cc, n = 0;
    for (cc = 0; cc < 128; cc++) {
        if (reserved_cc(cc)) continue;
        if (n == slot) return cc;
        n++;
    }
    return -1;
}

/* --- reading the map back out of the running engine ----------------------- */

static uint8_t base_g[FD_NGPARAM];

static void snap_globals(uint8_t *d)
{
    int i;
    for (i = 0; i < FD_NGPARAM; i++) d[i] = fm1_drone_get_global((uint16_t)i);
}

static void restore_globals(const uint8_t *d)
{
    int i;
    for (i = 0; i < FD_NGPARAM; i++) fm1_drone_set_global((uint16_t)i, d[i]);
}

/* What global does a CC on this channel write? Found by sending it and
 * looking, twice -- once with 127 and once with 0, because a parameter
 * already sitting at the value you send does not move and would read as
 * unreachable.
 *
 * Returns the global index, -1 for "nothing moved", -2 for "more than one
 * moved" (which would mean the address is not an address). `consumed` gets
 * the handler's own return value, as a cross-check: a handler that claims a
 * message and writes nothing is its own bug. */
static int probe_global(uint8_t ch, int cc, int *consumed)
{
    static const uint8_t vals[2] = { 127, 0 };
    int k;

    *consumed = 0;
    for (k = 0; k < 2; k++) {
        int hit = -1, n = 0, i;
        restore_globals(base_g);
        if (fm1_drone_midi_cc(ch, (uint8_t)cc, vals[k])) *consumed = 1;
        for (i = 0; i < FD_NGPARAM; i++)
            if (fm1_drone_get_global((uint16_t)i) != base_g[i]) { hit = i; n++; }
        if (n) { restore_globals(base_g); return n == 1 ? hit : -2; }
    }
    restore_globals(base_g);
    return -1;
}

/* The same for a voice channel, so "channels 1-3 are unchanged" is a
 * measurement too. */
static uint8_t base_p[FD_VOICES][FD_NPARAM];

static void snap_params(void)
{
    int v, i;
    for (v = 0; v < FD_VOICES; v++)
        for (i = 0; i < FD_NPARAM; i++)
            base_p[v][i] = fm1_drone_get_param((uint8_t)v, (uint8_t)i);
}

static void restore_params(void)
{
    int v, i;
    for (v = 0; v < FD_VOICES; v++)
        for (i = 0; i < FD_NPARAM; i++)
            fm1_drone_set_param((uint8_t)v, (uint8_t)i, base_p[v][i]);
}

static int probe_voice(uint8_t ch, int cc)
{
    static const uint8_t vals[2] = { 127, 0 };
    int k;

    for (k = 0; k < 2; k++) {
        int hit = -1, n = 0, v, i;
        restore_params();
        fm1_drone_midi_cc(ch, (uint8_t)cc, vals[k]);
        for (v = 0; v < FD_VOICES; v++)
            for (i = 0; i < FD_NPARAM; i++)
                if (fm1_drone_get_param((uint8_t)v, (uint8_t)i) != base_p[v][i]) {
                    hit = (v == ch) ? i : -2;
                    n++;
                }
        if (n) { restore_params(); return n == 1 ? hit : -2; }
    }
    restore_params();
    return -1;
}

/* The observed global map: index + 1 per (page, CC), 0 for "writes nothing". */
static int obs_page[PAGES][128];
static int obs_legacy[128];

static void read_the_map(void)
{
    int p, cc, consumed;

    snap_globals(base_g);
    for (p = 0; p < PAGES; p++)
        for (cc = 0; cc < 128; cc++) {
            int g = probe_global((uint8_t)(PAGE_CH0 + p), cc, &consumed);
            obs_page[p][cc] = g + 1;        /* -1 becomes 0 */
        }
    for (cc = 0; cc < 128; cc++) {
        int g = probe_global(LEGACY_CH, cc, &consumed);
        obs_legacy[cc] = g + 1;
    }
}

/* --- 1. the skip list itself ---------------------------------------------- */

static void test_skip_list(void)
{
    int cc, usable = 0, slot, bad_slot = -1, bad_cc = -1;

    printf("the skip list\n");

    for (cc = 0; cc < 128; cc++) if (!reserved_cc(cc)) usable++;
    {
        char d[64];
        snprintf(d, sizeof d, "a page carries %d numbers, not 118", usable);
        ok(usable == PAGE_SLOTS, "a page avoiding 0, 32 and 120-127 holds 118 CCs", d);
    }

    /* Every slot resolves, and never onto a reserved number. */
    for (slot = 0; slot < PAGE_SLOTS; slot++) {
        cc = slot_to_cc(slot);
        if (cc < 0 || reserved_cc(cc)) { bad_slot = slot; bad_cc = cc; break; }
    }
    {
        char d[64];
        snprintf(d, sizeof d, "slot %d resolved to CC %d", bad_slot, bad_cc);
        ok(bad_slot < 0, "every one of the 118 slots is a usable CC", d);
    }

    /* And the walk is injective, so a slot is an address. */
    {
        int seen[128], dup = -1;
        memset(seen, 0, sizeof seen);
        for (slot = 0; slot < PAGE_SLOTS; slot++) {
            cc = slot_to_cc(slot);
            if (seen[cc]) { dup = cc; break; }
            seen[cc] = 1;
        }
        char d[64];
        snprintf(d, sizeof d, "CC %d was handed out twice", dup);
        ok(dup < 0, "no two slots resolve to the same CC", d);
    }

    printf("    3 pages x 118 slots = %d addresses for %d globals\n",
           PAGES * PAGE_SLOTS, FD_NGPARAM);
    {
        char d[64];
        snprintf(d, sizeof d, "%d addresses for %d globals",
                 PAGES * PAGE_SLOTS, FD_NGPARAM);
        ok(PAGES * PAGE_SLOTS >= FD_NGPARAM, "three pages cover all 308 globals", d);
    }
}

/* --- 2. every global has exactly one address ------------------------------ */

static void test_bijection(void)
{
    int p, cc, i;
    int addr[FD_NGPARAM];       /* how many (page, CC) pairs write each global */
    int reached = 0, multi = -1, split = -1, orphan = -1, mismatch = -1;

    printf("\nthe pages are a bijection\n");

    for (i = 0; i < FD_NGPARAM; i++) addr[i] = 0;

    for (p = 0; p < PAGES; p++)
        for (cc = 0; cc < 128; cc++) {
            int g = obs_page[p][cc];
            if (g == -1) { multi = p * 1000 + cc; continue; }   /* probe saw >1 move */
            if (g == 0) continue;
            addr[g - 1]++;
        }

    {
        char d[80];
        snprintf(d, sizeof d, "page %d CC %d moved more than one parameter",
                 multi / 1000, multi % 1000);
        ok(multi < 0, "one CC moves at most one parameter", d);
    }

    for (i = 0; i < FD_NGPARAM; i++) {
        if (addr[i] == 1) reached++;
        else if (addr[i] > 1 && split < 0) split = i;
        else if (addr[i] == 0 && orphan < 0) orphan = i;
    }

    {
        char d[96];
        snprintf(d, sizeof d, "global %d (%s) answers to %d addresses",
                 split, split >= 0 ? FM1_GDEF[split].name : "?",
                 split >= 0 ? addr[split] : 0);
        ok(split < 0, "no global answers to two addresses", d);
    }
    {
        char d[96];
        snprintf(d, sizeof d, "global %d (%s) has no CC address at all",
                 orphan, orphan >= 0 ? FM1_GDEF[orphan].name : "?");
        ok(orphan < 0, "every global has an address", d);
    }
    {
        char d[64];
        snprintf(d, sizeof d, "%d of %d globals reachable on channels 5-7",
                 reached, FD_NGPARAM);
        printf("    %s\n", d);
        ok(reached == FD_NGPARAM, "all 308 globals reachable over plain CC", d);
    }

    /* And the address is the one the document specifies, not merely *an*
     * address: page = idx / 118, slot = idx % 118, slot through the skip
     * list. A host computes this; it has to be right, not just consistent. */
    for (i = 0; i < FD_NGPARAM; i++) {
        int want_p = i / PAGE_SLOTS, want_cc = slot_to_cc(i % PAGE_SLOTS);
        if (obs_page[want_p][want_cc] != i + 1) { mismatch = i; break; }
    }
    {
        char d[112];
        int wp = mismatch >= 0 ? mismatch / PAGE_SLOTS : 0;
        int wc = mismatch >= 0 ? slot_to_cc(mismatch % PAGE_SLOTS) : 0;
        snprintf(d, sizeof d,
                 "global %d wants channel %d CC %d; that address writes %d",
                 mismatch, wp + PAGE_CH0 + 1, wc,
                 mismatch >= 0 ? obs_page[wp][wc] - 1 : 0);
        ok(mismatch < 0, "the address is page = idx/118, slot = idx%118", d);
    }
}

/* --- 3. nothing lands on a reserved number -------------------------------- */

static void test_reserved_numbers_are_free(void)
{
    int p, cc, bad = -1;

    printf("\nthe reserved numbers stay reserved\n");

    for (p = 0; p < PAGES && bad < 0; p++)
        for (cc = 0; cc < 128; cc++)
            if (reserved_cc(cc) && obs_page[p][cc] != 0) { bad = p * 1000 + cc; break; }

    {
        char d[112];
        int g = bad >= 0 ? obs_page[bad / 1000][bad % 1000] - 1 : 0;
        snprintf(d, sizeof d, "channel %d CC %d writes global %d (%s)",
                 bad / 1000 + PAGE_CH0 + 1, bad % 1000, g,
                 (g >= 0 && g < FD_NGPARAM) ? FM1_GDEF[g].name : "?");
        ok(bad < 0, "no global sits on CC 0, 32 or 120-127 on any page", d);
    }

    /* The two that actually bite, named, because they are the bug report.
     * A host emits 121 on transport stop and 120/123 on panic. */
    {
        static const int hostile[] = { 120, 121, 122, 123, 124, 125, 126, 127, 0, 32 };
        int k, hit = -1;
        for (k = 0; k < 10 && hit < 0; k++)
            for (p = 0; p < PAGES; p++)
                if (obs_page[p][hostile[k]] != 0) { hit = hostile[k]; break; }
        char d[80];
        snprintf(d, sizeof d, "CC %d still writes a parameter on a page", hit);
        ok(hit < 0, "transport stop (CC 121) and panic (120/123) write nothing", d);
    }
}

/* --- 4. a CC actually changes the value, end to end ----------------------- */

static void test_values_land(void)
{
    int i, bad = -1, bad_got = 0, bad_want = 0, flat = 0;

    printf("\na CC on channel 5, 6 or 7 moves the parameter\n");

    restore_globals(base_g);
    for (i = 0; i < FD_NGPARAM; i++) {
        int p  = i / PAGE_SLOTS;
        int cc = slot_to_cc(i % PAGE_SLOTS);
        uint8_t max = FM1_GDEF[i].max;
        uint8_t send, want, got;

        if (max == 0) { flat++; continue; }     /* nothing to see move */

        /* Somewhere that is not where it already is, and inside the range so
         * the clamp is not what is being tested. */
        send = (uint8_t)(fm1_drone_get_global((uint16_t)i) == 0 ? max : 0);
        want = send;
        fm1_drone_midi_cc((uint8_t)(PAGE_CH0 + p), (uint8_t)cc, send);
        got = fm1_drone_get_global((uint16_t)i);
        if (got != want) { bad = i; bad_got = got; bad_want = want; break; }
    }
    restore_globals(base_g);

    {
        char d[112];
        snprintf(d, sizeof d, "global %d (%s) wanted %d, read back %d",
                 bad, bad >= 0 ? FM1_GDEF[bad].name : "?", bad_want, bad_got);
        ok(bad < 0, "every global takes the value the CC carried", d);
    }
    if (flat) printf("    %d global(s) have max 0 and were not probed\n", flat);

    /* The clamp is the engine's, and a page must not change it. */
    restore_globals(base_g);
    {
        int cc = slot_to_cc(G_FX(0, G_FX_TYPE) % PAGE_SLOTS);
        int p  = G_FX(0, G_FX_TYPE) / PAGE_SLOTS;
        uint8_t max = FM1_GDEF[G_FX(0, G_FX_TYPE)].max;
        char d[80];
        fm1_drone_midi_cc((uint8_t)(PAGE_CH0 + p), (uint8_t)cc, 127);
        uint8_t got = fm1_drone_get_global(G_FX(0, G_FX_TYPE));
        snprintf(d, sizeof d, "FX1 TYPE max is %d, a CC of 127 left it at %d", max, got);
        ok(got == max, "a value above the parameter's max still clamps", d);
    }
    restore_globals(base_g);
}

/* --- 5. the two bugs, by name --------------------------------------------- */

static void test_the_two_bugs(void)
{
    printf("\nthe two defects in section 2\n");

    /* (a) Reset All Controllers wrote FX4 P16. On channel 16 it still does --
     * that page is frozen -- but a host told to use the pages is safe. */
    {
        int p, hit = -1;
        for (p = 0; p < PAGES; p++) if (obs_page[p][121]) { hit = p; break; }
        char d[80];
        snprintf(d, sizeof d, "CC 121 on channel %d writes global %d",
                 hit + PAGE_CH0 + 1, hit >= 0 ? obs_page[hit][121] - 1 : 0);
        ok(hit < 0, "(a) Reset All Controllers writes no reverb parameter", d);
    }

    /* (b) LFO1 AMOUNT claimed CC 123 and could never receive it, because
     * drone.c intercepts 123 before the channel is read. It has a real
     * address now, and that address is not a number anything intercepts. */
    {
        const int idx = G_LFO(0, G_LFO_AMT);
        int p  = idx / PAGE_SLOTS;
        int cc = slot_to_cc(idx % PAGE_SLOTS);
        char d[112];

        snprintf(d, sizeof d, "LFO1 AMOUNT (idx %d) is at channel %d CC %d",
                 idx, p + PAGE_CH0 + 1, cc);
        printf("    %s\n", d);
        ok(obs_page[p][cc] == idx + 1,
           "(b) LFO1 AMOUNT is reachable at its page address", d);
        ok(!reserved_cc(cc),
           "    and its CC is not one drone.c intercepts", d);
    }

    /* Why that second assertion is enough for "CC 123 still works as All
     * Notes Off": drone.c:743 tests `msg == 0xB0u && d1 == 123u` with no
     * channel test at all, so it is unreachable-by-construction for a page
     * to shadow it -- PROVIDED no page hands out 123, which is exactly what
     * test_reserved_numbers_are_free asserts over all three pages. */
    {
        int p, consumed, moved = 0;
        for (p = 0; p < PAGES; p++)
            if (fm1_drone_midi_cc((uint8_t)(PAGE_CH0 + p), 123, 64)) moved = 1;
        (void)consumed;
        restore_globals(base_g);
        ok(!moved, "CC 123 is refused on all three pages, so panic still panics",
           "a page consumed CC 123");
    }
}

/* --- 6. nothing that used to work stopped working ------------------------- */

static void test_channel_16_is_untouched(void)
{
    int cc, n = 0, bad = -1;

    printf("\nchannel 16, the legacy page, is exactly as it was\n");

    /* G_MASTER is pinned to CC 7; every other global is cc = idx + 19, with
     * no skips, up to the last number that fits. 109 of them, and it has
     * always been 109. */
    for (cc = 0; cc < 128; cc++) {
        int want = 0;
        if (cc == 7) want = 0 + 1;                      /* G_MASTER */
        else if (cc >= 20) want = (cc - 19) + 1;        /* idx = cc - 19 */
        if (want > FD_NGPARAM) want = 0;
        if (obs_legacy[cc] != want && bad < 0) bad = cc;
        if (obs_legacy[cc]) n++;
    }

    {
        char d[112];
        snprintf(d, sizeof d, "CC %d on channel 16 writes global %d, not what it did",
                 bad, bad >= 0 ? obs_legacy[bad] - 1 : 0);
        ok(bad < 0, "its map is unchanged: CC 7 = MASTER, then cc = idx + 19", d);
    }
    {
        char d[64];
        snprintf(d, sizeof d, "%d reachable on channel 16, not 108", n);
        printf("    %s\n", d);
        /* 109 numbers are handed out; CC 123 is one of them and is eaten by
         * drone.c before it arrives, so 108 arrive. The probe here calls the
         * engine directly and so sees all 109 -- that gap IS the legacy
         * defect, and it stays, documented. */
        ok(n == 109, "109 globals still carry a channel-16 number", d);
    }
}

static void test_voices_are_untouched(void)
{
    int cc, v, n = 0, bad = -1;

    printf("\nchannels 1-3 and the reserved fourth\n");

    snap_params();
    for (cc = 0; cc < 128; cc++) {
        int g = probe_voice(0, cc);
        if (g == -2) { bad = cc; break; }
        if (g >= 0) n++;
    }
    {
        char d[64];
        snprintf(d, sizeof d, "%d of %d voice parameters reachable", n, FD_NPARAM);
        printf("    %s\n", d);
        ok(bad < 0 && n == FD_NPARAM, "all 62 voice parameters still reachable", d);
    }

    /* The four pinned General MIDI numbers, which are the reason channel 16
     * and the voice channels keep their pins at all. */
    ok(probe_voice(0, 7)  == P_LEVEL,  "CC 7 is still LEVEL",  "the GM pin moved");
    ok(probe_voice(0, 10) == P_PAN,    "CC 10 is still PAN",   "the GM pin moved");
    ok(probe_voice(0, 71) == P_F1_RES, "CC 71 is still F1 RES","the GM pin moved");
    ok(probe_voice(0, 74) == P_F1_CUT, "CC 74 is still F1 CUT","the GM pin moved");

    /* And a voice CC still lands on its own voice only. */
    for (v = 0; v < FD_VOICES; v++)
        if (probe_voice((uint8_t)v, 74) != P_F1_CUT) { bad = v; break; }
    ok(probe_voice(1, 74) == P_F1_CUT && probe_voice(2, 74) == P_F1_CUT,
       "every voice channel addresses its own voice", "a voice CC crossed over");

    /* Channel 4 is reserved for a fourth voice and must still do nothing. */
    {
        int cc2, moved = 0;
        snap_globals(base_g);
        for (cc2 = 0; cc2 < 128; cc2++) {
            int consumed;
            if (probe_global(3, cc2, &consumed) >= 0) { moved = 1; break; }
            if (probe_voice(3, cc2) >= 0) { moved = 1; break; }
        }
        ok(!moved, "channel 4 is still reserved and writes nothing",
           "channel 4 moved a parameter");
    }
}

static void test_unused_channels_are_silent(void)
{
    int ch, cc, bad = -1;

    printf("\nchannels 8-15 are still free\n");

    snap_globals(base_g);
    for (ch = 7; ch <= 14 && bad < 0; ch++)
        for (cc = 0; cc < 128; cc++) {
            int consumed;
            if (probe_global((uint8_t)ch, cc, &consumed) >= 0) { bad = ch; break; }
        }
    {
        char d[64];
        snprintf(d, sizeof d, "channel %d writes a global", bad + 1);
        ok(bad < 0, "channels 8-15 write nothing, as documented", d);
    }
}

int main(void)
{
    fm1_drone_init();
    snap_globals(base_g);
    snap_params();

    printf("MIDI CC addressing -- %d voice parameters x %d voices + %d globals"
           " = %d\n\n",
           FD_NPARAM, FD_VOICES, FD_NGPARAM,
           FD_NPARAM * FD_VOICES + FD_NGPARAM);

    read_the_map();

    test_skip_list();
    test_bijection();
    test_reserved_numbers_are_free();
    test_values_land();
    test_the_two_bugs();
    test_channel_16_is_untouched();
    test_voices_are_untouched();
    test_unused_channels_are_silent();

    printf("\n%s (%d failure%s)\n", failures ? "FAILED" : "passed",
           failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
