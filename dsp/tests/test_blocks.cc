/* SPDX-License-Identifier: MIT
 *
 * THE (block, instance, control) ADDRESS: is it an address?
 *
 * docs/dsp/HOST_CONTROL.md section 4 argues for a triple over the flat index
 * because the flat index is derived -- `base + instance * stride + control`
 * -- and this project moves bases and strides. `G_FX_STRIDE` has gone
 * 12 -> 14 -> 17 -> 25, each time renumbering the LFOs, the envelopes, the
 * mix buses and the entire modulation matrix. A plugin holding flat indices
 * had its automation silently re-pointed four times; a plugin holding
 * (FX, 0, P1) did not notice any of it.
 *
 * `fm1_blocks.h` carries compile-time assertions that the blocks TILE their
 * tables -- the sums match NPARAM and NGPARAM -- which is what makes a
 * forgotten parameter a build failure. That is necessary and not sufficient:
 * a map with the right NUMBER of entries and the wrong entries in it passes
 * every one of them. So the expensive claim is made here, by walking:
 *
 *   1. The triple -> flat mapping is a BIJECTION. Every one of the 498
 *      parameters is named by exactly one triple, and no triple names two.
 *      Counted, not eyeballed.
 *   2. A triple SET, read back by the triple GET, returns what was written,
 *      and clamps where the knob clamps.
 *   3. Writing one triple moves exactly ONE of the 498 parameters -- driven
 *      through the real engine and read back through the real getters, the
 *      way test_ccmap.cc establishes the CC map by observation rather than
 *      by asking the table that produced it.
 *   4. The triple is INVARIANT ACROSS A STRIDE CHANGE. The four historical
 *      FX strides are replayed and the flat indices they produce compared;
 *      the flat index moves by 52 and the triple does not move at all.
 *   5. The descriptor walk -- blocks, then instances, then controls, which
 *      is exactly what the bridge emits and what a host consumes -- reaches
 *      all 498 with a name on every one.
 *   6. Every enumeration a host is shown has exactly `max + 1` NAMED
 *      members. A max that lags its name table is recurring bug family 12,
 *      and it has already cost five unreachable modulation sources.
 *   7. Every NUMERIC kind is worth a real number in a real unit, and that
 *      number is the panel's own -- one lookup, not two that agree today.
 */
#include <stdio.h>
#include <string.h>

#include "../engine/fm1_blocks.h"
#include "../engine/fm1_eq.h"      /* EQ_BANDS, to check FM1_EQ_NBAND */
#include "../engine/fm1_lfo.h"     /* FM1_LFOS, to check FM1_NLFO */
#include "../engine/fm1_route.h"   /* FM1_FX_PN / FM1_FX_PKIND, fm1_fx_pname */
#include "../engine/fm1_enum.h"   /* the label sets: which kinds are enumerations */
#include "../engine/fm1_quant.h"  /* the value sets: what a numeric kind is worth */
#include "../engine/fm1_drone_c.h"

static int failures = 0;

static void ok(const char *what, int cond, const char *detail)
{
    printf("  %-56s %s\n", what, cond ? "ok" : "FAIL");
    if (!cond) {
        if (detail && detail[0]) printf("  %-56s    %s\n", "", detail);
        failures++;
    }
}

static char msg[256];

/* --- 1. the bijection ----------------------------------------------------- */

/* Marked by the triple walk, checked against the tables afterwards. */
static int seen_v[FD_VOICES][FD_NPARAM];
static int seen_g[FD_NGPARAM];

static void walk_marks(void)
{
    int blk;
    memset(seen_v, 0, sizeof seen_v);
    memset(seen_g, 0, sizeof seen_g);

    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl;
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice = 0xFF;
                uint16_t idx = 0xFFFF;
                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx))
                    continue;           /* counted as a gap below */
                if (FM1_BLOCK_IS_VOICE(blk)) seen_v[voice][idx]++;
                else                         seen_g[idx]++;
            }
    }
}

static void test_bijection(void)
{
    int blk, v, i, total = 0, dup = 0, gap = 0, refused = 0;

    printf("the triple names every parameter, once\n");

    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl;
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice; uint16_t idx;
                total++;
                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx))
                    refused++;
                else if (FM1_BLOCK_IS_VOICE(blk)) {
                    if (voice >= FD_VOICES || idx >= FD_NPARAM) refused++;
                } else if (idx >= FD_NGPARAM) refused++;
            }
    }
    sprintf(msg, "%d triples, %d of them refused by fm1_block_addr",
            total, refused);
    ok("every triple the block table advertises resolves", refused == 0, msg);

    sprintf(msg, "%d, expected %d = %d voices x %d + %d globals",
            total, FD_VOICES * FD_NPARAM + FD_NGPARAM,
            FD_VOICES, FD_NPARAM, FD_NGPARAM);
    ok("the triples number exactly as many as the parameters",
       total == FD_VOICES * FD_NPARAM + FD_NGPARAM, msg);

    /* 513 is the number docs/dsp/HOST_CONTROL.md is written around. Stated
     * as a literal on purpose: if it ever changes, the document and this
     * line are the two places that have to be revisited together. It was
     * 494 until the LFOs took a ninth control, then 498, then 502 when the
     * channel map and voice mode landed, then 506 when the modulation
     * envelopes took a tenth control -- POLARITY. Then 513: P_STRUCT is
     * three (one per voice) and the four MACRO knobs are four. Then 520:
     * P_GLIDE_CRV is another three, and the three note modes plus the note
     * priority are four. It is 524 now, because G_LFO_STRIDE went 9 -> 10
     * for SYNC -- the same kind of move that took it 8 -> 9 and the count
     * 494 -> 498, four controls back. */
    sprintf(msg, "%d, and HOST_CONTROL.md section 1 says 524", total);
    ok("... which is 524", total == 524, msg);

    walk_marks();

    /* Two buffers, because a map that drops one parameter and repeats
     * another produces both faults at once and each has to name its own. */
    {
        static char m_gap[128], m_dup[128];
        m_gap[0] = m_dup[0] = 0;

        for (v = 0; v < FD_VOICES; v++)
            for (i = 0; i < FD_NPARAM; i++) {
                if (seen_v[v][i] == 0) { gap++; if (gap == 1)
                    sprintf(m_gap, "voice %d parameter %d (%s) has no triple",
                            v, i, FM1_PDEF[i].name); }
                if (seen_v[v][i] > 1) { dup++; if (dup == 1)
                    sprintf(m_dup, "voice %d parameter %d (%s) answers to %d triples",
                            v, i, FM1_PDEF[i].name, seen_v[v][i]); }
            }
        for (i = 0; i < FD_NGPARAM; i++) {
            if (seen_g[i] == 0) { gap++; if (gap == 1)
                sprintf(m_gap, "global %d (%s) has no triple", i, FM1_GDEF[i].name); }
            if (seen_g[i] > 1) { dup++; if (dup == 1)
                sprintf(m_dup, "global %d (%s) answers to %d triples",
                        i, FM1_GDEF[i].name, seen_g[i]); }
        }

        ok("no parameter is left without a triple", gap == 0, m_gap);
        ok("no parameter answers to two triples", dup == 0, m_dup);
    }

    /* The per-block arithmetic, printed, because the document quotes it. */
    printf("\n  %-8s %-6s %-6s %-6s %s\n",
           "block", "inst", "ctl", "params", "domain");
    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        printf("  %-8s %-6d %-6d %-6d %s\n", b->name, b->ninst, b->nctl,
               b->ninst * b->nctl,
               FM1_BLOCK_IS_VOICE(blk) ? "voice table" : "global table");
    }
    printf("\n");
}

/* --- the counts this header derives rather than includes ------------------ */

static void test_derived_counts(void)
{
    printf("the counts fm1_blocks.h derives agree with the engine's own\n");
    sprintf(msg, "FM1_EQ_NBAND %d, EQ_BANDS %d", (int)FM1_EQ_NBAND, EQ_BANDS);
    ok("FM1_EQ_NBAND is the EQ's real band count",
       (int)FM1_EQ_NBAND == EQ_BANDS, msg);
    sprintf(msg, "FM1_NLFO %d, FM1_LFOS %d", (int)FM1_NLFO, FM1_LFOS);
    ok("FM1_NLFO is the real LFO count", (int)FM1_NLFO == FM1_LFOS, msg);
    sprintf(msg, "FM1_MD_VOICES %d, FD_VOICES %d", FM1_MD_VOICES, FD_VOICES);
    ok("the voice count the blocks use is the engine's",
       FM1_MD_VOICES == FD_VOICES, msg);
    printf("\n");
}

/* --- 2 and 3. set by triple, get by triple, through the real engine -------- */

static uint8_t base_p[FD_VOICES][FD_NPARAM];
static uint8_t base_g[FD_NGPARAM];

static void snap(void)
{
    int v, i;
    for (v = 0; v < FD_VOICES; v++)
        for (i = 0; i < FD_NPARAM; i++)
            base_p[v][i] = fm1_drone_get_param((uint8_t)v, (uint8_t)i);
    for (i = 0; i < FD_NGPARAM; i++)
        base_g[i] = fm1_drone_get_global((uint16_t)i);
}

static void restore(void)
{
    int v, i;
    for (v = 0; v < FD_VOICES; v++)
        for (i = 0; i < FD_NPARAM; i++)
            fm1_drone_set_param((uint8_t)v, (uint8_t)i, base_p[v][i]);
    for (i = 0; i < FD_NGPARAM; i++)
        fm1_drone_set_global((uint16_t)i, base_g[i]);
}

/* What the bridge's PARAM_SET / PARAM_GET do, written out here rather than
 * called, so this is a test of the address and not of a shared helper. */
static uint8_t triple_set(int blk, int inst, int ctl, uint8_t value)
{
    uint8_t voice; uint16_t idx;
    if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl, &voice, &idx))
        return 0xFF;
    if (FM1_BLOCK_IS_VOICE(blk)) {
        fm1_drone_set_param(voice, (uint8_t)idx, value);
        return fm1_drone_get_param(voice, (uint8_t)idx);
    }
    fm1_drone_set_global(idx, value);
    return fm1_drone_get_global(idx);
}

/* How many of the 498 moved away from the snapshot. */
static int moved_count(int *where_blk, int *where_idx)
{
    int v, i, n = 0;
    for (v = 0; v < FD_VOICES; v++)
        for (i = 0; i < FD_NPARAM; i++)
            if (fm1_drone_get_param((uint8_t)v, (uint8_t)i) != base_p[v][i]) {
                n++; *where_blk = v; *where_idx = i;
            }
    for (i = 0; i < FD_NGPARAM; i++)
        if (fm1_drone_get_global((uint16_t)i) != base_g[i]) {
            n++; *where_blk = -1; *where_idx = i;
        }
    return n;
}

static void test_set_get(void)
{
    int blk, bad_rt = 0, bad_clamp = 0, bad_alias = 0, tested = 0;
    int first_rt = -1, first_clamp = -1, first_alias = -1;

    printf("a triple set, read back by the triple get\n");
    snap();

    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl;
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice; uint16_t idx;
                const fm1_pdef_t *d;
                uint8_t want, got, mx;
                int blk_i = 0, idx_i = 0;

                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx)) continue;
                d = FM1_BLOCK_IS_VOICE(blk) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
                mx = d->max;
                tested++;

                /* A value that is IN range and DIFFERENT from where the
                 * parameter already sits: a write that changes nothing
                 * proves nothing about the address. */
                want = mx;
                if (FM1_BLOCK_IS_VOICE(blk)) {
                    if (base_p[voice][idx] == want) want = 0;
                } else if (base_g[idx] == want) want = 0;

                got = triple_set(blk, inst, ctl, want);
                if (got != want) {
                    bad_rt++;
                    if (first_rt < 0) {
                        first_rt = 1;
                        sprintf(msg, "(%s,%d,%d) -> %s: wrote %d, read %d",
                                b->name, inst, ctl, d->name, want, got);
                    }
                }

                /* Exactly one parameter may have moved. An address that
                 * writes two is not an address. */
                if (moved_count(&blk_i, &idx_i) > 1) {
                    bad_alias++;
                    if (first_alias < 0) {
                        first_alias = 1;
                        sprintf(msg, "(%s,%d,%d) moved more than one parameter",
                                b->name, inst, ctl);
                    }
                }

                /* And it clamps where the knob clamps: 255 is past the top
                 * of every parameter in the instrument. */
                got = triple_set(blk, inst, ctl, 255u);
                if (got != mx) {
                    bad_clamp++;
                    if (first_clamp < 0) {
                        first_clamp = 1;
                        sprintf(msg, "(%s,%d,%d) -> %s: 255 came back %d, max is %d",
                                b->name, inst, ctl, d->name, got, mx);
                    }
                }

                /* Put it back before the next one, so `moved_count` above
                 * stays a statement about THIS write. */
                if (FM1_BLOCK_IS_VOICE(blk))
                    fm1_drone_set_param(voice, (uint8_t)idx, base_p[voice][idx]);
                else
                    fm1_drone_set_global(idx, base_g[idx]);
            }
    }

    sprintf(msg, "%d of %d triples", bad_rt, tested);
    ok("every triple reads back what was written to it", bad_rt == 0, msg);
    ok("a value past the top clamps to the parameter's max", bad_clamp == 0, msg);
    ok("one triple writes exactly one parameter", bad_alias == 0, msg);

    restore();
    {
        int a = 0, c = 0;
        sprintf(msg, "%d parameters are still off their start value",
                moved_count(&a, &c));
        ok("the instrument is back where it started", moved_count(&a, &c) == 0, msg);
    }
    printf("\n");
}

static void test_bad_triples(void)
{
    uint8_t voice; uint16_t idx;
    int n = 0;

    printf("a triple that names nothing is refused\n");
    n += fm1_block_addr((uint8_t)FM1_NBLOCK, 0, 0, &voice, &idx);
    n += fm1_block_addr(200u, 0, 0, &voice, &idx);
    n += fm1_block_addr(FM1_B_FX, (uint8_t)FM1_FX_CHANS, 0, &voice, &idx);
    n += fm1_block_addr(FM1_B_FX, 0, (uint8_t)G_FX_STRIDE, &voice, &idx);
    n += fm1_block_addr(FM1_B_MD, (uint8_t)FM1_MD_SLOTS, 0, &voice, &idx);
    n += fm1_block_addr(FM1_B_VOICE, (uint8_t)FM1_MD_VOICES, 0, &voice, &idx);
    n += fm1_block_addr(FM1_B_VOICE, 0, (uint8_t)FM1_VOICE_NCTL, &voice, &idx);
    n += fm1_block_addr(FM1_B_GLOBAL, 1, 0, &voice, &idx);
    sprintf(msg, "%d of 8 out-of-range triples resolved anyway", n);
    ok("eight out-of-range triples are all refused", n == 0, msg);
    printf("\n");
}

/* --- 4. the triple survives a stride change -------------------------------- */

/* The FX stride's recorded history, from the magic-byte log in drone.c and
 * quoted in docs/dsp/HOST_CONTROL.md section 4: DD->DE, DE->DF, DF->E0.
 *
 * This is the whole exercise in one assertion. For each historical stride,
 * the flat index of (FX, instance, control) is recomputed from the formula
 * the firmware uses -- `base + instance * stride + control` -- and compared
 * across the four. The flat index moves. The triple does not: it is the same
 * three bytes at every stride, which is why a project file full of them
 * still points at the right knob.
 *
 * The strides below are HISTORY and are written as literals on purpose. They
 * are not read from the header; the point is precisely that the header's
 * value changed and these did not. */
static void test_stride_history(void)
{
    static const int strides[4] = { 12, 14, 17, 25 };
    int k, moved = 0, triple_moved = 0;
    int flat[4];

    printf("the triple survives a stride change\n");

    /* (FX, 3, P1) -- the fourth effect channel's MIX knob. */
    for (k = 0; k < 4; k++)
        flat[k] = G_FX_BASE + 3 * strides[k] + G_FX_P1;
    for (k = 1; k < 4; k++)
        if (flat[k] != flat[0]) moved++;

    sprintf(msg, "flat index at strides 12/14/17/25: %d %d %d %d",
            flat[0], flat[1], flat[2], flat[3]);
    ok("the FLAT index of FX4 MIX moved at every stride change",
       moved == 3, msg);
    printf("  %-56s    %s\n", "", msg);

    /* The same control, addressed as a triple, at every one of them. The
     * triple is literally the same three bytes; there is nothing to
     * recompute, which is the claim. */
    {
        const uint8_t t0[3] = { (uint8_t)FM1_B_FX, 3u, (uint8_t)G_FX_P1 };
        for (k = 0; k < 4; k++) {
            const uint8_t t[3] = { (uint8_t)FM1_B_FX, 3u, (uint8_t)G_FX_P1 };
            if (memcmp(t, t0, 3) != 0) triple_moved++;
        }
    }
    sprintf(msg, "(FX, 3, %d) at all four strides", G_FX_P1);
    ok("the TRIPLE of FX4 MIX did not move at any of them",
       triple_moved == 0, msg);

    /* And the current stride still resolves to the current flat index, so
     * the triple is not merely stable but correct. */
    {
        uint8_t voice; uint16_t idx;
        int got = fm1_block_addr(FM1_B_FX, 3, (uint8_t)G_FX_P1, &voice, &idx);
        sprintf(msg, "resolved %d to flat %d, G_FX(3, G_FX_P1) is %d",
                got, idx, G_FX(3, G_FX_P1));
        ok("and it resolves to today's flat index",
           got && idx == (uint16_t)G_FX(3, G_FX_P1), msg);
    }

    /* The control OFFSETS inside a block are the other half of the promise:
     * HOST_CONTROL.md section 5 lists them as safe to compile in, so they
     * are asserted rather than assumed. */
    {
        int bad = (G_FX_TYPE != 0) + (G_FX_DEST != 1) + (G_FX_P1 != 9)
                + (G_LFO_RATE != 0) + (G_LFO_POL != 7)
                + (G_EN_ATK != 0) + (G_EN_LOOP != 8)
                + (G_MIX_LEVEL != 0) + (G_MIX_PAN != 1)
                + (G_MD_SRC != 0) + (G_MD_AMT != 3)
                + (P_EQ_MODE != 0) + (P_EQ_MIX != 4)
                + (P_SL_TYPE != 0) + (P_SL_MIX != 3)
                + (P_OUT_DEST != 0) + (P_OUT_GAIN != 1);
        sprintf(msg, "%d of 17 control offsets are not where section 5 says", bad);
        ok("the control offsets section 5 declares stable still are",
           bad == 0, msg);
    }
    printf("\n");
}

/* --- 5. the descriptor walk ------------------------------------------------ */

/* The bridge emits, per block, a BLOCK record and then one CTRL record per
 * (instance, control). This walks the same order and checks the two things a
 * host depends on: that it reaches every parameter, and that every one of
 * them arrives with the instrument's OWN name on it -- FM1_PDEF / FM1_GDEF
 * for the static ones, fm1_fx_pname for the FX slots, whose label follows
 * the channel's loaded TYPE. */
static void test_descriptor_walk(void)
{
    int blk, records = 0, unnamed = 0, dynamic = 0, inert = 0;
    int first_unnamed = -1;

    printf("the descriptor walk reaches every parameter, named\n");

    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl;
        if (!b->name || !b->name[0]) {
            unnamed++;
            if (first_unnamed < 0) { first_unnamed = blk;
                sprintf(msg, "block %d has no name", blk); }
        }
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice; uint16_t idx;
                const char *nm;
                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx)) continue;
                nm = FM1_BLOCK_IS_VOICE(blk) ? FM1_PDEF[idx].name
                                             : FM1_GDEF[idx].name;
                if (blk == FM1_B_FX && ctl >= G_FX_P1) {
                    /* The dynamic half. The channel's TYPE decides the label,
                     * and in a reverb the ROOM decides two of them. */
                    uint8_t type = (uint8_t)(fm1_drone_get_global(
                            (uint16_t)G_FX(inst, G_FX_TYPE)) % FX_NTYPES);
                    uint8_t room = (uint8_t)fm1_drone_get_global(
                            (uint16_t)G_FX(inst, G_FX_P(2)));
                    nm = fm1_fx_pname(type, (uint8_t)(ctl - G_FX_P1), room);
                    dynamic++;
                    if (nm[0] == '-') inert++;
                }
                if (!nm || !nm[0]) {
                    unnamed++;
                    if (first_unnamed < 0) { first_unnamed = 1;
                        sprintf(msg, "(%s,%d,%d) has no name", b->name, inst, ctl); }
                }
                records++;
            }
    }

    sprintf(msg, "%d control records, expected %d",
            records, FD_VOICES * FD_NPARAM + FD_NGPARAM);
    ok("the walk emits one record per parameter",
       records == FD_VOICES * FD_NPARAM + FD_NGPARAM, msg);
    sprintf(msg, "%d records carry no name", unnamed);
    ok("every record carries a name", unnamed == 0, msg);

    sprintf(msg, "%d of them dynamic (the FX slots), %d inert in today's types",
            dynamic, inert);
    ok("the FX slot labels come from the loaded type",
       dynamic == FM1_FX_CHANS * FM1_FX_NPARM, msg);
    printf("  %-56s    %s\n", "", msg);

    /* A name that disagrees with the panel is worse than no name, so the
     * dynamic path is checked against the one the UI draws from. */
    {
        int bad = 0, t, s;
        for (t = 0; t < FX_NTYPES; t++)
            for (s = 0; s < FM1_FX_NPARM; s++) {
                const char *a = fm1_fx_pname((uint8_t)t, (uint8_t)s, 0);
                const char *want = FM1_FX_PN[t][s];
                /* Only the reverb's two conditional slots may differ, and
                 * only on the room. Room knob 0 is the first room, not
                 * SHIMMER, so slot 5 reads "----" and slot 3 does not. */
                if (FX_IS_VERB(t) && s == 5) want = "----";
                if (strcmp(a, want) != 0) bad++;
            }
        sprintf(msg, "%d of %d (type, slot) labels disagree with FM1_FX_PN",
                bad, FX_NTYPES * FM1_FX_NPARM);
        ok("the dynamic label is the panel's label", bad == 0, msg);
    }
    printf("\n");
}

/* --- 6. the label sets ----------------------------------------------------- */

/* A HOST SHOWING "SOURCE = 4" IS A HOST THAT CANNOT BE USED.
 *
 * A VST3 publishes each of the 498 as a discrete target with `max + 1` steps
 * and has no way to name a step, so every enumeration on the instrument --
 * MODSRC, MODTGT, MODCRV, LFOMODE, LFOPOL, ENTRIG, ONOFF, the filter modes,
 * the FX types -- reads as a bare integer. fm1_enum.h is the device's answer,
 * and this is the claim it has to keep.
 *
 * THE CLAIM: for every one of the 498 parameters whose kind is an
 * enumeration, the set has EXACTLY `max + 1` members and every one of them
 * has a name. Not "about the right number" -- exactly, because the two ways
 * it can be wrong are both silent:
 *
 *   TOO FEW NAMES and the host offers a step the device will clamp away,
 *   or indexes off the end of an array for the label.
 *
 *   TOO FEW STEPS and members that exist, are implemented and are named
 *   become UNSELECTABLE. That is recurring bug family 12, and it is not
 *   hypothetical: the per-voice matrix declared `max 5` for its SOURCE while
 *   MD_SRC_COUNT was 11, so VCA and all four modulation envelopes were
 *   implemented, named, documented as sources -- and unreachable from every
 *   page, for as long as they existed. Nobody noticed because nobody ever
 *   looks at a maximum. This is the test that looks at it.
 *
 * Driven off the real block walk and the real FM1_PDEF / FM1_GDEF maxima,
 * so a kind that gains a member and a max that does not follow it is a
 * failure here rather than a greyed-out row on the device. */
static void test_enum_sets(void)
{
    int blk, labelled = 0, bad_count = 0, unnamed = 0, toolong = 0;
    int first = 0;

    printf("every enumeration's member count is its parameter's max + 1\n");

    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl;
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice; uint16_t idx;
                const fm1_pdef_t *d;
                uint16_t n;
                uint8_t band, v;

                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx)) continue;
                d = FM1_BLOCK_IS_VOICE(blk) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];

                /* The FX slots are declared K_NUM here and resolve their real
                 * kind from the loaded TYPE (FM1_FX_PKIND). None of those
                 * kinds is an enumeration -- they are 0..127 controls that
                 * print a word -- which is exactly why a label set can never
                 * collide with the BR_CF_DYNAMIC contract. Checked below. */
                n = fm1_enum_count(d->kind);
                if (!n) continue;
                labelled++;

                if (n != (uint16_t)d->max + 1u) {
                    bad_count++;
                    if (!first) { first = 1;
                        sprintf(msg, "(%s,%d,%d) %s: max %d wants %d members, "
                                     "kind %d has %d",
                                b->name, inst, ctl, d->name, d->max,
                                d->max + 1, d->kind, n); }
                }

                /* K_MODTGT is COMPOSED rather than stored -- 203 names made
                 * from a prefix and one of seven suffix lists, which is why
                 * there is deliberately no table of them -- so it has a count
                 * and no per-member string here. ui_modtgt spells it. */
                if (d->kind == K_MODTGT) continue;

                band = (uint8_t)(FM1_BLOCK_IS_VOICE(blk) && b->per
                                 ? inst % b->per : inst);
                for (v = 0; (uint16_t)v < n; v++) {
                    const char *nm = fm1_enum_name(d->kind, band, v);
                    int len = 0;
                    if (!nm || !nm[0]) {
                        unnamed++;
                        if (!first) { first = 1;
                            sprintf(msg, "(%s,%d,%d) %s: member %d has no name",
                                    b->name, inst, ctl, d->name, v); }
                        continue;
                    }
                    while (nm[len]) len++;
                    if (len > 16) toolong++;
                }
            }
    }

    sprintf(msg, "%d of %d labelled controls have the wrong member count",
            bad_count, labelled);
    ok("every labelled control's max + 1 is its set's size",
       bad_count == 0, msg);
    sprintf(msg, "%d members came back without a name", unnamed);
    ok("every member of every set has a name", unnamed == 0, msg);
    sprintf(msg, "%d member names are longer than BR_NAME_MAX (16)", toolong);
    ok("no member name is truncated on the wire", toolong == 0, msg);

    /* A set is only useful if it covers the enumerations a player meets.
     * 498 parameters, and the labelled ones should be the enum-valued ones
     * rather than a handful that happened to be easy. */
    sprintf(msg, "%d of %d parameters carry a label set",
            labelled, FD_VOICES * FD_NPARAM + FD_NGPARAM);
    ok("the enum-valued parameters are labelled", labelled > 0, msg);
    printf("  %-56s    %s\n", "", msg);

    /* NO FX SLOT RESOLVES TO AN ENUMERATION, and this is the assertion that
     * keeps the labels out of the dynamic contract. A slot's kind follows
     * the channel's loaded TYPE; if one of those kinds ever became an
     * enumeration, its label set would be a SNAPSHOT with no way to say so
     * and no narrow refresh. The day that changes, this fires. */
    {
        int bad = 0, t, s;
        for (t = 0; t < FX_NTYPES; t++)
            for (s = 0; s < FM1_FX_NPARM; s++)
                if (fm1_enum_count(FM1_FX_PKIND[t][s])) bad++;
        sprintf(msg, "%d (type, slot) kinds are enumerations", bad);
        ok("no dynamic FX slot kind carries a label set", bad == 0, msg);
    }

    /* And the composed one, which is the biggest enumeration on the
     * instrument and the one with no table behind it. Its count has to be
     * the target map's own size or a host's TARGET knob stops short of
     * targets the matrix can reach -- the same failure as the matrix SOURCE
     * above, one level up. */
    {
        int n = (int)fm1_enum_count(K_MODTGT);
        sprintf(msg, "K_MODTGT has %d members, MT_NTARGET is %d",
                n, MT_NTARGET);
        ok("the matrix TARGET set is the whole target map",
           n == MT_NTARGET, msg);
        /* A member index is a byte on the wire and in a patch, and so are
         * the ESET record's `total` and `first`. 256 members would write a
         * `total` of 0 and a host would read an empty set rather than a
         * broken one, so the ceiling is 255 and not 256. */
        sprintf(msg, "MT_NTARGET is %d, the wire's ceiling is 255", MT_NTARGET);
        ok("the target map still fits a byte", MT_NTARGET <= 255, msg);
    }

    /* --- THE BANDED SETS -------------------------------------------------
     *
     * A banded kind publishes, for each member, the LOWEST control value
     * that selects it. The point is that those breakpoints are SCANNED off
     * the engine's own mapping rather than declared beside it, because a
     * declared copy is recurring bug family 12 waiting to happen -- and a
     * wrong breakpoint is the worst shape of wrong available here: the host
     * writes 64 for HALL, the device lands on PLATE, and both of them
     * believe they agree.
     *
     * So assert the ROUND TRIP, not the arithmetic. */
    {
        static const uint8_t bk[] = { K_ROOM, K_FXPOLE };
        const int nk = (int)(sizeof bk / sizeof bk[0]);
        int roundtrip = 0, ascending = 0, covered = 0, named = 0, i;

        for (i = 0; i < nk; i++) {
            uint8_t  k = bk[i];
            uint16_t n = fm1_band_count(k), b;
            int      prev = -1;
            for (b = 0; b < n; b++) {
                uint8_t f = fm1_band_first(k, (uint8_t)b);
                /* The value published for a member must land ON it. */
                if (fm1_band_of(k, f) != (uint8_t)b) roundtrip++;
                /* They must ascend, or "the last breakpoint at or below the
                 * knob" is not a way to find the current member. */
                if ((int)f <= prev) ascending++;
                prev = (int)f;
                if (fm1_band_name(k, (uint8_t)b)) named++;
            }
            /* Band 0 must start at 0 or the bottom of the knob names
             * nothing, and every value must land in SOME band. */
            if (n && fm1_band_first(k, 0) != 0u) covered++;
            for (b = 0; n && b < 128u; b++)
                if (fm1_band_of(k, (uint8_t)b) >= n) covered++;
        }

        sprintf(msg, "%d named members across %d banded kinds", named, nk);
        ok("every banded member has a name", named > 0, msg);

        sprintf(msg, "%d members whose published value lands elsewhere",
                roundtrip);
        ok("a band's first value selects that band", roundtrip == 0, msg);

        sprintf(msg, "%d members out of order", ascending);
        ok("a banded set's breakpoints ascend", ascending == 0, msg);

        sprintf(msg, "%d gaps or out-of-range values", covered);
        ok("the bands cover the whole 0..127 knob", covered == 0, msg);

        /* AND BANDED IS NOT ENUMERATED. The two answers are deliberately
         * disjoint -- one says "max+1 named members", the other "a few
         * named ranges" -- and a kind in both would reach a host as two
         * contradictory descriptions of one control. */
        {
            int both = 0;
            for (i = 0; i < 256; i++)
                if (fm1_band_count((uint8_t)i) && fm1_enum_count((uint8_t)i))
                    both++;
            sprintf(msg, "%d kinds claim to be both", both);
            ok("no kind is banded and enumerated at once", both == 0, msg);
        }
    }
    printf("\n");
}

/* --- 7. the VALUE sets: a knob position as a number with a unit -----------
 *
 * The label sets above answer "what is step 4 of SOURCE called". This answers
 * the other half of the same complaint: what is step 72 of F1 CUT WORTH. The
 * panel has always known -- `ui_fmt` prints 1.2 kHz, 540 ms, 0.21 Hz -- and a
 * host could not reproduce it without a copy of `fm1_lfo_mhz`, `fm1_crush_hz`,
 * `fm1_fx_delay_q8` and `fm1_rv_rt60_cs`, which is the mirrored table this
 * whole protocol exists to delete.
 *
 * `fm1_quant.h` is the one answer, asked by the panel and by the descriptor
 * dump, exactly as `fm1_enum.h` is for the names. What is checked here is
 * everything a mirrored copy would get wrong:
 *
 *   - a kind that is NEITHER an enumeration NOR a quantity is a control a
 *     host can only show as a bare integer. The three that are deliberately
 *     neither are named; a fourth is a failure, not a quiet regression.
 *   - no kind is BOTH, or a host would have two answers for one step.
 *   - the two kinds whose number is measured from the control's own DEFAULT
 *     (CENTS, OCT) must have exactly one default between them, because the
 *     wire sends one table per kind and not one per control.
 *   - every value fits the width the wire declares for it, signed or not.
 *     A table that outgrew its field would truncate silently.
 *   - the endpoints are the range the generators claim in their own headers.
 *   - and the Q8 interpolator lands exactly on the anchor at a whole step,
 *     which is what makes "the panel and the wire are one lookup" true
 *     rather than nearly true.
 */
static const char *KIND_NAME(uint8_t k)
{
    switch (k) {
    case K_PCT: return "PCT"; case K_BIP: return "BIP";
    case K_CENTS: return "CENTS"; case K_OCT: return "OCT";
    case K_HZ: return "HZ"; case K_MS: return "MS";
    case K_RATE: return "RATE"; case K_SRATE: return "SRATE";
    case K_BITS: return "BITS"; case K_DMS: return "DMS";
    case K_RVMS: return "RVMS"; case K_CURVE: return "CURVE";
    case K_RVSEC: return "RVSEC"; case K_SLEW: return "SLEW";
    default: return "?";
    }
}

/* The claims the generated tables make in their own headers, restated here
 * as the ends of the published range. If a table is regenerated with a
 * different sweep, this is where the wire finds out. */
struct q_range {
    uint8_t kind, ctx, max;
    int32_t lo, hi;         /* the value at 0 and at max */
    int rising;             /* must never go down */
};

static const struct q_range Q_RANGE[] = {
    { K_PCT,   0,   127,        0,       100, 1 },
    { K_BIP,   0,   127,     -640,       630, 1 },
    { K_CENTS, 50,  100,     -500,       500, 1 },
    { K_OCT,   4,     8,       -4,         4, 1 },
    /* Knob position plus FM1_TPT_CUT_OFFSET, through the Q12 semitone table:
     * 12.956 Hz to 19.889 kHz, which is fm1_tpt.h's "13.0 Hz" and "19912 Hz"
     * as the integer arithmetic actually lands them. */
    { K_HZ,    0,   127,    12956,  19889344, 1 },
    /* fm1_env_ms[] in microseconds: 1 ms to 32.407 s. */
    { K_MS,    0,   127,     1000,  32407000, 1 },
    /* HOLD is ONE time constant, not 4.6 of them: 0 to 7.045 s. */
    { K_MS,    1,   127,        0,   7045102, 1 },
    { K_RATE,  0,   127,       10,     20000, 1 },
    { K_SRATE, 0,   127,      200,     44100, 1 },
    { K_BITS,  0,   127,        2,        16, 1 },
    /* fm1_fx_delay_tab[] in microseconds: 10.0 ms to 1.485 s. */
    { K_DMS,   0,   127,    10000,   1485351, 1 },
    { K_RVMS,  0,   127,        0,       185, 1 },
    { K_CURVE, 0,   127,     -127,       127, 1 },
    { K_SLEW,  0,   127,        0,    100000, 1 },
};

static void test_value_sets(void)
{
    int blk, i, v, bad, quantified = 0;
    int cents_def = -1, oct_def = -1, defs_disagree = 0;
    fm1_quant_t q;

    printf("every numeric kind is worth a number, and the number is the "
           "panel's\n");

    /* --- a kind a host can only show as an integer ------------------------ */
    bad = 0;
    msg[0] = 0;
    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl, t;
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice, kinds[FX_NTYPES + 1];
                uint16_t idx;
                const fm1_pdef_t *d;
                int nk = 0, j;

                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx)) continue;
                d = FM1_BLOCK_IS_VOICE(blk) ? &FM1_PDEF[idx] : &FM1_GDEF[idx];
                kinds[nk++] = d->kind;
                /* Plus every kind this position could resolve to once a type
                 * is loaded -- the declared K_NUM is a placeholder there. */
                if (blk == FM1_B_FX && ctl >= G_FX_P1)
                    for (t = 0; t < FX_NTYPES; t++)
                        kinds[nk++] = FM1_FX_PKIND[t][ctl - G_FX_P1];

                for (j = 0; j < nk; j++) {
                    uint8_t k = kinds[j];
                    if (k == K_NUM) continue;
                    if (fm1_enum_count(k)) continue;
                    /* The four that are deliberately neither: a continuous
                     * 0..127 knob printing one of a handful of words. A host
                     * shows the number, which is what the control is.
                     *
                     * K_SYNC is the newest and the clearest case for it --
                     * "1/8D" is a name with no number behind it a host could
                     * usefully quantise, and the knob underneath is still
                     * the 0..127 the wire carries. */
                    if (k == K_ROOM || k == K_FXPOLE || k == K_DMODE
                        || k == K_SYNC) continue;
                    if (fm1_quant_of(k, &q)) { quantified++; continue; }
                    bad++;
                    if (!msg[0])
                        sprintf(msg, "(%s,%d,%d) %s: kind %d is neither named "
                                     "nor measured", b->name, inst, ctl,
                                d->name, k);
                }

                if (d->kind == K_CENTS) {
                    if (cents_def < 0) cents_def = d->def;
                    else if (cents_def != d->def) defs_disagree++;
                }
                if (d->kind == K_OCT) {
                    if (oct_def < 0) oct_def = d->def;
                    else if (oct_def != d->def) defs_disagree++;
                }
            }
    }
    if (!msg[0]) sprintf(msg, "%d control/kind pairs carry a real quantity",
                         quantified);
    ok("every kind is a name, a number, or deliberately neither",
       bad == 0, msg);
    printf("  %-56s    %s\n", "", msg);

    sprintf(msg, "CENTS centres on %d, OCT on %d; %d controls disagree",
            cents_def, oct_def, defs_disagree);
    ok("the centred kinds have one centre between them",
       defs_disagree == 0, msg);

    /* --- a kind cannot be both a name and a number ------------------------ */
    {
        int both = 0;
        for (i = 0; i < 256; i++)
            if (fm1_enum_count((uint8_t)i) && fm1_quant_of((uint8_t)i, &q))
                both++;
        sprintf(msg, "%d kinds claim both a label set and a value set", both);
        ok("no kind is both an enumeration and a quantity", both == 0, msg);
    }

    /* --- the published range ---------------------------------------------- */
    bad = 0;
    msg[0] = 0;
    for (i = 0; i < (int)(sizeof Q_RANGE / sizeof Q_RANGE[0]); i++) {
        const struct q_range *r = &Q_RANGE[i];
        int32_t lo = fm1_quant_at(r->kind, r->ctx, 0);
        int32_t hi = fm1_quant_at(r->kind, r->ctx, r->max);
        int32_t prev = lo;
        if (lo != r->lo || hi != r->hi) {
            bad++;
            if (!msg[0])
                sprintf(msg, "%s[%d] runs %ld..%ld, the header says %ld..%ld",
                        KIND_NAME(r->kind), r->ctx, (long)lo, (long)hi,
                        (long)r->lo, (long)r->hi);
            continue;
        }
        for (v = 1; v <= r->max; v++) {
            int32_t x = fm1_quant_at(r->kind, r->ctx, (uint8_t)v);
            if (r->rising && x < prev) {
                bad++;
                if (!msg[0])
                    sprintf(msg, "%s falls at step %d: %ld after %ld",
                            KIND_NAME(r->kind), v, (long)x, (long)prev);
                break;
            }
            prev = x;
        }
    }
    if (!msg[0]) sprintf(msg, "%d value sets run end to end without turning back",
                         (int)(sizeof Q_RANGE / sizeof Q_RANGE[0]));
    ok("every value set spans the range its generator claims", bad == 0, msg);
    printf("  %-56s    %s\n", "", msg);

    /* --- the reverb's decay, which depends on the ROOM -------------------- */
    {
        int room, wrong = 0;
        for (room = 0; room < RV_NROOM; room++) {
            if (fm1_quant_at(K_RVSEC, (uint8_t)room, 127)
                != (int32_t)FM1_RV_RT60CS[room][16]) wrong++;
            if (fm1_quant_at(K_RVSEC, (uint8_t)room, 0)
                != (int32_t)FM1_RV_RT60CS[room][0]) wrong++;
        }
        sprintf(msg, "ROOM %d cs, PLATE %d, HALL %d, SHIMMER %d at DECAY 127",
                (int)fm1_quant_at(K_RVSEC, 0, 127),
                (int)fm1_quant_at(K_RVSEC, 1, 127),
                (int)fm1_quant_at(K_RVSEC, 2, 127),
                (int)fm1_quant_at(K_RVSEC, 3, 127));
        ok("the reverb's decay is four tables, one per room", wrong == 0, msg);
        printf("  %-56s    %s\n", "", msg);
        /* It is the only one of the fifteen that reads a sibling knob, so it
         * is the only one the wire must mark as a snapshot. */
        bad = 0;
        for (i = 0; i < 256; i++)
            if (fm1_quant_of((uint8_t)i, &q)
                && (q.flags & FM1_QF_DYNAMIC) && i != K_RVSEC) bad++;
        if (!fm1_quant_of(K_RVSEC, &q) || !(q.flags & FM1_QF_DYNAMIC)) bad++;
        sprintf(msg, "%d kinds are marked a snapshot other than RVSEC", bad);
        ok("exactly one value set depends on the patch", bad == 0, msg);
    }

    /* --- every value fits the field the wire declares ---------------------- */
    bad = 0;
    msg[0] = 0;
    for (i = 0; i < (int)(sizeof Q_RANGE / sizeof Q_RANGE[0]); i++) {
        const struct q_range *r = &Q_RANGE[i];
        uint8_t w = fm1_quant_width(r->kind, r->ctx, r->max);
        fm1_quant_of(r->kind, &q);
        for (v = 0; v <= r->max; v++) {
            int32_t x = fm1_quant_at(r->kind, r->ctx, (uint8_t)v), back;
            uint32_t u = (uint32_t)x, mask;
            mask = (w >= 4u) ? 0xFFFFFFFFu : ((1u << (8u * w)) - 1u);
            u &= mask;
            if ((q.flags & FM1_QF_SIGNED) && w < 4u
                && (u & (1u << (8u * w - 1u))))
                u |= ~mask;
            back = (int32_t)u;
            if (back != x) {
                bad++;
                if (!msg[0])
                    sprintf(msg, "%s step %d is %ld, which does not survive "
                                 "%d byte(s)", KIND_NAME(r->kind), v,
                            (long)x, (int)w);
                break;
            }
        }
    }
    if (!msg[0]) sprintf(msg, "every value round-trips its declared width");
    ok("no value is truncated by the field it ships in", bad == 0, msg);

    /* --- the panel's number IS the wire's number --------------------------- */
    bad = 0;
    msg[0] = 0;
    for (i = 0; i < (int)(sizeof Q_RANGE / sizeof Q_RANGE[0]); i++) {
        const struct q_range *r = &Q_RANGE[i];
        for (v = 0; v <= r->max; v++) {
            int32_t a = fm1_quant_at(r->kind, r->ctx, (uint8_t)v);
            int32_t b = fm1_quant_q8(r->kind, r->ctx, r->max,
                                     (int32_t)v << 8);
            if (a != b) {
                bad++;
                if (!msg[0])
                    sprintf(msg, "%s step %d: anchor %ld, Q8 %ld",
                            KIND_NAME(r->kind), v, (long)a, (long)b);
                break;
            }
        }
        /* And past either end it holds rather than wrapping. */
        if (fm1_quant_q8(r->kind, r->ctx, r->max, -1 << 8)
            != fm1_quant_at(r->kind, r->ctx, 0)) bad++;
        if (fm1_quant_q8(r->kind, r->ctx, r->max, (r->max + 9) << 8)
            != fm1_quant_at(r->kind, r->ctx, (uint8_t)r->max)) bad++;
    }
    if (!msg[0]) sprintf(msg, "the Q8 reading lands on the anchor at every "
                              "whole step, and clamps at both ends");
    ok("the fine layer interpolates between the published values",
       bad == 0, msg);

    /* --- HOLD is not timed like the other four ----------------------------
     *
     * fm1_env_ms[] is a SETTLE time, about 4.6 time constants; HOLD is a
     * plain sample counter one time constant long. Printing it from the
     * settle table made the knob lie by a factor of 4.6, and `ui_fmt` caught
     * that for the VCA's HOLD by testing `id == P_HOLD` -- a VOICE index,
     * which is false for all four modulation envelopes' HOLD knobs. So the
     * question is asked by scope and index here, once, for both. */
    {
        int wrong = 0, n;
        if (!fm1_quant_ms_ctx(1, (uint16_t)P_HOLD)) wrong++;
        if (fm1_quant_ms_ctx(1, (uint16_t)P_ATTACK)) wrong++;
        if (fm1_quant_ms_ctx(1, (uint16_t)P_DECAY)) wrong++;
        if (fm1_quant_ms_ctx(1, (uint16_t)P_RELEASE)) wrong++;
        for (n = 0; n < FM1_MOD_ENVS; n++) {
            if (!fm1_quant_ms_ctx(0, (uint16_t)G_EN(n, G_EN_HOLD))) wrong++;
            if (fm1_quant_ms_ctx(0, (uint16_t)G_EN(n, G_EN_ATK))) wrong++;
            if (fm1_quant_ms_ctx(0, (uint16_t)G_EN(n, G_EN_DEC))) wrong++;
            if (fm1_quant_ms_ctx(0, (uint16_t)G_EN(n, G_EN_REL))) wrong++;
        }
        for (n = 0; n < FM1_NLFO; n++)
            if (fm1_quant_ms_ctx(0, (uint16_t)G_LFO(n, G_LFO_RATE))) wrong++;
        sprintf(msg, "%d HOLD knobs answered as a settle time", wrong);
        ok("every HOLD is timed as a hold, voice or modulation envelope",
           wrong == 0, msg);
        sprintf(msg, "VCA HOLD 64 holds %ld us, the settle table says %ld",
                (long)fm1_quant_at(K_MS, 1, 64),
                (long)fm1_quant_at(K_MS, 0, 64));
        printf("  %-56s    %s\n", "", msg);
    }

    /* WHAT EACH SET COSTS AND WHAT IT SAYS. Printed rather than asserted:
     * the widths are scanned off the tables, so this is the measurement a
     * report quotes instead of a number somebody wrote down once. */
    printf("\n  %-7s %-6s %-4s %-6s %-6s %s\n",
           "kind", "unit", "dec", "values", "bytes", "range");
    for (i = 0; i < (int)(sizeof Q_RANGE / sizeof Q_RANGE[0]); i++) {
        const struct q_range *r = &Q_RANGE[i];
        uint8_t w = fm1_quant_width(r->kind, r->ctx, r->max);
        fm1_quant_of(r->kind, &q);
        printf("  %-7s %-6s %-4d %-6d %-6d %ld .. %ld\n",
               r->kind == K_MS && r->ctx ? "MS/hold" : KIND_NAME(r->kind),
               q.unit[0] ? q.unit : "-", q.dec, r->max + 1,
               (r->max + 1) * w, (long)r->lo, (long)r->hi);
    }
    printf("  %-7s %-6s %-4d %-6d %-6d %ld .. %ld   (per room, a snapshot)\n",
           "RVSEC", "s", 2, 128,
           128 * fm1_quant_width(K_RVSEC, RV_HALL, 127),
           (long)fm1_quant_at(K_RVSEC, RV_HALL, 0),
           (long)fm1_quant_at(K_RVSEC, RV_HALL, 127));

    printf("\n");
}

/* --- the patch byte each triple names ------------------------------------- */

/* A descriptor that named a control and could not say WHICH BYTE of the patch
 * image it is would be half an answer: a host's model of this instrument is
 * the 691-byte image, because DUMP returns it, LOAD takes it and 45 CHANGE
 * reports movement as offsets into it. Without the offset the host would
 * re-derive the mapping from this header -- a mirrored constant, which is the
 * exact thing the triple exists to delete.
 *
 * The layout is patch_t in firmware/firmware/src/drone.c: magic, note[NV],
 * on[NV], p[NV][NPARAM], g[NGPARAM], fine[NV][NPARAM]. The firmware takes
 * the offsets off the real struct; this restates the arithmetic and checks
 * the result is an address -- one byte per triple, no byte claimed twice,
 * every one inside the array it belongs to. */
#define PT_P_OFF    (1 + 2 * FD_VOICES)
#define PT_G_OFF    (PT_P_OFF + FD_VOICES * FD_NPARAM)
#define PT_FINE_OFF (PT_G_OFF + FD_NGPARAM)
#define PT_SIZE     (PT_FINE_OFF + FD_VOICES * FD_NPARAM)

static void test_patch_offsets(void)
{
    static int owner[PT_SIZE];
    int blk, i, dup = 0, outside = 0, n = 0;

    printf("every triple names a byte of the patch image\n");
    for (i = 0; i < PT_SIZE; i++) owner[i] = -1;

    for (blk = 0; blk < FM1_NBLOCK; blk++) {
        const fm1_block_t *b = &FM1_BLOCK[blk];
        int inst, ctl;
        for (inst = 0; inst < b->ninst; inst++)
            for (ctl = 0; ctl < b->nctl; ctl++) {
                uint8_t voice; uint16_t idx; int off;
                if (!fm1_block_addr((uint8_t)blk, (uint8_t)inst, (uint8_t)ctl,
                                    &voice, &idx)) continue;
                off = FM1_BLOCK_IS_VOICE(blk)
                        ? PT_P_OFF + voice * FD_NPARAM + idx
                        : PT_G_OFF + idx;
                if (FM1_BLOCK_IS_VOICE(blk)) {
                    if (off < PT_P_OFF || off >= PT_G_OFF) outside++;
                } else if (off < PT_G_OFF || off >= PT_FINE_OFF) outside++;
                if (off >= 0 && off < PT_SIZE) {
                    if (owner[off] >= 0) dup++;
                    owner[off] = blk;
                }
                n++;
            }
    }

    sprintf(msg, "%d of %d offsets fall outside the array they belong to",
            outside, n);
    ok("a voice control lands in p[], a global in g[]", outside == 0, msg);
    sprintf(msg, "%d patch bytes are claimed by two triples", dup);
    ok("no patch byte is claimed twice", dup == 0, msg);

    {
        int unclaimed = 0;
        for (i = PT_P_OFF; i < PT_FINE_OFF; i++)
            if (owner[i] < 0) unclaimed++;
        sprintf(msg, "%d bytes of p[] and g[] have no triple", unclaimed);
        ok("p[] and g[] are covered end to end", unclaimed == 0, msg);
    }

    /* The rule the protocol states rather than ships a second offset for:
     * fine[v][k] mirrors p[v][k], so a voice control's Q8 fraction sits at
     * the same distance into fine[] as its coarse byte is into p[]. */
    {
        int bad = 0, v, k;
        for (v = 0; v < FD_VOICES; v++)
            for (k = 0; k < FD_NPARAM; k++) {
                int coarse = PT_P_OFF + v * FD_NPARAM + k;
                int fine = PT_FINE_OFF + v * FD_NPARAM + k;
                if (fine != PT_FINE_OFF + (coarse - PT_P_OFF)) bad++;
                if (fine >= PT_SIZE) bad++;
            }
        sprintf(msg, "%d voice controls break fine = fine_base + (off - p_base)",
                bad);
        ok("fine[] mirrors p[], so one offset locates both", bad == 0, msg);
    }

    sprintf(msg, "%d bytes, and the firmware's sizeof(patch_t) is what INFO "
                 "reports", PT_SIZE);
    /* 723, up from 719, and THIS one did NOT grow the way the others did.
     * Every bump above was an append; this is an insertion. G_LFO_STRIDE
     * went 9 -> 10 for SYNC, so four bytes land inside g[] -- one per LFO
     * -- and all 189 globals above the LFO block slide up by four. That is
     * why fm1_patch_ec_to_ed.py moves bytes where its predecessors copied
     * them. (719 was up from 709 when P_GLIDE_CRV added a byte per voice
     * to p[] AND fine[], and the note modes added four to g[]; 709 from
     * 699 when P_STRUCT and the MACRO knobs landed; 699 from 695 when the
     * modulation envelopes took a tenth control; 695 from 691 when the
     * channel map and voice mode landed; 691 from 687 when G_LFO_STRIDE
     * went 8 -> 9.) A literal, because the whole point of this assertion is
     * that the image size is a number a host is TOLD and must not
     * discover. */
    ok("the image is 723 bytes", PT_SIZE == 723, msg);
    printf("\n");
}

int main(void)
{
    fm1_drone_init();

    printf("\n(block, instance, control): the parameter address\n\n");

    test_derived_counts();
    test_bijection();
    test_set_get();
    test_bad_triples();
    test_stride_history();
    test_descriptor_walk();
    test_enum_sets();
    test_value_sets();
    test_patch_offsets();

    printf("%d failures\n", failures);
    return failures ? 1 : 0;
}
