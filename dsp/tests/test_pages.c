/* SPDX-License-Identifier: MIT
 *
 * Tests for the menu and page map.
 *
 * The one that matters is REACHABILITY. docs/ROADMAP.md says Phase 1 is done
 * when "every existing parameter is reachable through a page, nothing is
 * reachable any other way". That is a property of a data table, so it can be
 * a test rather than a promise -- and it is the test that fails the day
 * someone adds a parameter and forgets to give it a home. Without it, the
 * failure mode is a knob that exists in MIDI and nowhere on the device, which
 * nobody notices until they go looking for it.
 *
 * The rest check the invariants in docs/UX_DESIGN.md section 3, which are
 * stated there as rules the firmware MUST obey. A rule nothing enforces is a
 * comment.
 */
#include "../engine/fm1_pages.h"
/* For FD_VOICES. fm1_pages.h cannot include the C++ engine header, so the
 * voice count appears in both and this test is what stops them drifting --
 * a SUBJ_VOICE count above the real one is a Subject you can select and
 * edit and never hear. */
#include "../engine/fm1_drone_c.h"
/* For the per-type bipolar flags the UI reads. Both are plain C and
 * carry no engine state. */
#include "../engine/fm1_slot.h"
#include "../engine/fm1_shapes.h"

#include <stdio.h>
#include <string.h>

static int failures;

static void check(int cond, const char *what, const char *detail)
{
    printf("  [%s] %s%s%s\n", cond ? "ok" : "FAIL", what,
           detail && *detail ? " -- " : "", detail ? detail : "");
    if (!cond) failures++;
}

/* Walk every page of every menu, at every subject value that page can take,
 * and mark each parameter the knobs and the ALGORITHM encoder can reach. */
static void sweep(uint8_t *voice_seen, uint8_t *global_seen)
{
    fm1_nav_t n;
    uint8_t m, pg, s, k, sf;

    for (m = 0; m < M_NMENU; m++) {
        for (pg = 0; pg < FM1_MENU[m].npages; pg++) {
            uint8_t kind = FM1_MENU[m].pages[pg].subject;
            uint8_t nsub = FM1_SUBJ_COUNT[kind];
            /* A page with BANKS reaches different parameters in each, and
              * SHIFT + PRESETS is how a human gets to them -- so the sweep
              * has to walk banks as well, or every bank but the first reads
              * as unreachable. */
            uint8_t nbank = FM1_MENU[m].pages[pg].banks;
            uint8_t rw;

            if (!nbank) nbank = 1;

            for (s = 0; s < nsub; s++)
            for (sf = 0; sf < 2; sf++)
            for (rw = 0; rw < nbank; rw++) {
                const uint8_t shape = sf ? FM1_SHAPE_PLAITS : 0;
                /* Knobs, SHIFT + knobs, and the ALGORITHM encoder. The
                 * shift layer is part of the sweep because it is part of
                 * what a human can reach: the MOD pages put a destination's
                 * depth on the knob and its source on the modifier, and a
                 * source nobody can get to is as broken as a knob nobody
                 * can turn. */
                int ids[FM1_KNOBS * 2 + 1];
                uint8_t i;

                fm1_nav_init(&n);
                n.menu = m;
                n.page = pg;
                n.sel[kind] = s;
                n.bank = rw;

                /* BOTH SHAPE FAMILIES, because KNOB3 on the BRAIDS page
                 * is FM on a Braids shape and STRUCT on a Plaits one --
                 * the one knob whose identity the page table does not fix
                 * (fm1_page_knob_shaped).
                 *
                 * Swept for the same reason the shift layer is: this
                 * measures what a HUMAN CAN REACH, and a parameter you can
                 * only get to by first selecting a particular shape is
                 * still reachable. Sweeping one family would have reported
                 * STRUCT unreachable -- which it did, the first time this
                 * ran after the swap, and the test was right to.
                 *
                 * Two representative shapes, not all forty-nine: the
                 * predicate is `>= FM1_SHAPE_PLAITS` and nothing else about
                 * a shape reaches a knob, so a third would add a row and
                 * no coverage. */
                for (k = 0; k < FM1_KNOBS; k++) {
                    ids[k] = fm1_page_knob_shaped(&n, k, shape, 0);
                    ids[FM1_KNOBS + k] = fm1_page_knob_shaped(&n, k, shape, 1);
                }
                ids[FM1_KNOBS * 2] = fm1_page_alg(&n);

                for (i = 0; i < FM1_KNOBS * 2 + 1; i++) {
                    if (ids[i] == PG_NONE) continue;
                    /* Per PAGE, not per menu. A page may edit global
                     * parameters inside a per-voice menu -- the mix buses
                     * are global and live on MIX, beside the voices they
                     * sum -- and scoring that page as voice-scope would
                     * both mark the wrong table and report the buses as
                     * unreachable. */
                    if (fm1_page_scope(&n) == SCOPE_GLOBAL) global_seen[ids[i]] = 1;
                    else                                    voice_seen[ids[i]] = 1;
                }
            }
        }
    }
}

static void test_reachable(void)
{
    uint8_t voice_seen[NPARAM], global_seen[NGPARAM];
    char detail[256];
    int i, missing = 0;

    memset(voice_seen, 0, sizeof voice_seen);
    memset(global_seen, 0, sizeof global_seen);
    sweep(voice_seen, global_seen);

    detail[0] = 0;
    for (i = 0; i < NPARAM; i++) {
        if (voice_seen[i]) continue;
        missing++;
        if (strlen(detail) < 200) {
            strcat(detail, FM1_PDEF[i].name);
            strcat(detail, " ");
        }
    }
    check(missing == 0, "every per-voice parameter is on some page", detail);

    detail[0] = 0;
    missing = 0;
    for (i = 0; i < NGPARAM; i++) {
        if (global_seen[i]) continue;
        missing++;
        if (strlen(detail) < 200) {
            strcat(detail, FM1_GDEF[i].name);
            strcat(detail, " ");
        }
    }
    check(missing == 0, "every global parameter is on some page", detail);
}

/* Invariant 1: four knobs, four parameters. A page never borrows a knob for
 * something else, so no parameter may appear twice ON ONE PAGE -- two knobs
 * editing the same value is the exact confusion the rule exists to prevent.
 *
 * Across pages is fine and deliberate: LEVEL/PAN/MONO sit on both EDIT/ROUTE
 * and MIX. A parameter is declared once in fm1_params.h, so it has one CC and
 * one patch byte however many knobs reach it. */
static void test_no_duplicate_on_page(void)
{
    fm1_nav_t n;
    uint8_t m, pg, a, b;
    int dupes = 0;

    for (m = 0; m < M_NMENU; m++) {
        for (pg = 0; pg < FM1_MENU[m].npages; pg++) {
            int ids[FM1_KNOBS];

            fm1_nav_init(&n);
            n.menu = m;
            n.page = pg;
            for (a = 0; a < FM1_KNOBS; a++) ids[a] = fm1_page_knob(&n, a);

            for (a = 0; a < FM1_KNOBS; a++) {
                if (ids[a] == PG_NONE) continue;
                for (b = (uint8_t)(a + 1); b < FM1_KNOBS; b++)
                    if (ids[a] == ids[b]) dupes++;
            }
        }
    }
    check(dupes == 0, "no parameter is on two knobs of the same page", 0);
}

/* Every id a page yields must resolve to a real definition -- the stride
 * arithmetic is the part that can silently run off the end of a table, and an
 * id past NPARAM would read whatever follows it in memory. */
static void test_ids_in_range(void)
{
    uint8_t voice_seen[NPARAM], global_seen[NGPARAM];
    fm1_nav_t n;
    uint8_t m, pg, s, k;
    int bad = 0, named = 0;

    memset(voice_seen, 0, sizeof voice_seen);
    memset(global_seen, 0, sizeof global_seen);
    sweep(voice_seen, global_seen);   /* would have crashed already if wild */

    for (m = 0; m < M_NMENU; m++) {
        for (pg = 0; pg < FM1_MENU[m].npages; pg++) {
            uint8_t kind = FM1_MENU[m].pages[pg].subject;

            for (s = 0; s < FM1_SUBJ_COUNT[kind]; s++) {
                fm1_nav_init(&n);
                n.menu = m;
                n.page = pg;
                n.sel[kind] = s;

                for (k = 0; k < FM1_KNOBS; k++) {
                    int id = fm1_page_knob(&n, k);
                    const fm1_pdef_t *d = fm1_page_def(&n, id);

                    if (id == PG_NONE) continue;
                    if (!d || !d->name) { bad++; continue; }
                    /* The knob column does not wrap and does not clip: a
                     * label one character too long overlaps its neighbour,
                     * and the screen reads "EQ2 FRQEQ2 GAINEQ2 RES". */
                    if (strlen(fm1_label_fit(d->name)) > FM1_LABEL_MAX) named++;
                }
            }
        }
    }
    check(bad == 0, "every knob id resolves to a real parameter", 0);
    check(named == 0, "every reachable label fits the knob column", 0);
}

/* Invariant 5: a menu button enters its menu at page 1, pressing it again
 * advances and wraps, and SHIFT returns to page 1 from anywhere. */
static void test_navigation(void)
{
    fm1_nav_t n;
    uint8_t i, np = FM1_MENU[M_EDIT].npages;
    int wrapped_ok, entered_at_one, shift_ok, other_menu_ok;

    fm1_nav_init(&n);
    fm1_nav_press(&n, M_EDIT, 0);
    entered_at_one = (n.menu == M_EDIT && n.page == 0);

    for (i = 0; i < np; i++) fm1_nav_press(&n, M_EDIT, 0);
    wrapped_ok = (n.page == 0);           /* npages presses returns to the top */

    fm1_nav_press(&n, M_EDIT, 0);
    fm1_nav_press(&n, M_EDIT, 0);
    fm1_nav_press(&n, M_EDIT, 1);         /* SHIFT from page 3 */
    shift_ok = (n.page == 0);

    /* Entering a DIFFERENT menu always lands on page 1, never on whatever
     * page that menu was left at -- "where was I" is not a question the
     * surface should ever ask. */
    fm1_nav_press(&n, M_EDIT, 0);
    fm1_nav_press(&n, M_FX, 0);
    other_menu_ok = (n.menu == M_FX && n.page == 0);

    check(entered_at_one, "a menu button enters at page 1", 0);
    check(wrapped_ok, "pressing it npages times wraps to page 1", 0);
    check(shift_ok, "SHIFT + the button returns to page 1", 0);
    check(other_menu_ok, "switching menus enters at page 1", 0);
}

/* Invariant 3: SELECT only ever chooses the Subject, and the selectors are
 * remembered per kind -- editing an EQ band must not disturb which voice you
 * were on, which is the whole reason the EQ page can select a band at all. */
static void test_select(void)
{
    fm1_nav_t n;
    int clamped_low, clamped_high, voice_survived, band_is_separate;

    fm1_nav_init(&n);
    fm1_nav_press(&n, M_EDIT, 0);         /* page 1, BRAIDS, subject VOICE */

    fm1_nav_select(&n, +2);
    fm1_nav_select(&n, +99);
    clamped_high = (n.sel[SUBJ_VOICE] == FM1_SUBJ_COUNT[SUBJ_VOICE] - 1);

    fm1_nav_select(&n, -99);
    clamped_low = (n.sel[SUBJ_VOICE] == 0);

    fm1_nav_select(&n, +2);               /* voice 3 */

    /* To the EQ page: SELECT must now move the band, leaving the voice be. */
    while (strcmp(fm1_nav_page(&n)->name, "EQ") != 0)
        fm1_nav_press(&n, M_EDIT, 0);

    fm1_nav_select(&n, +1);
    band_is_separate = (n.sel[SUBJ_BAND] == 1);
    voice_survived   = (n.sel[SUBJ_VOICE] == 2);

    check(clamped_high, "SELECT clamps at the last subject", 0);
    check(clamped_low, "SELECT clamps at the first subject", 0);
    check(band_is_separate, "SELECT moves the band on the EQ page", 0);
    check(voice_survived, "selecting a band leaves the voice alone", 0);
}

/* The stride is the only arithmetic in this header, and it is what lets one
 * page serve three EQ bands and four FX channels. Check it lands on the
 * parameters it claims to. */
static void test_stride(void)
{
    fm1_nav_t n;
    int band2_freq, fx3_p1, fx3_dest;

    fm1_nav_init(&n);
    fm1_nav_press(&n, M_EDIT, 0);
    while (strcmp(fm1_nav_page(&n)->name, "EQ") != 0)
        fm1_nav_press(&n, M_EDIT, 0);
    n.sel[SUBJ_BAND] = 1;                           /* MID */
    band2_freq = (fm1_page_knob(&n, 0) == P_EQ2_FRQ);

    fm1_nav_press(&n, M_FX, 0);                     /* EFFECT page */
    n.sel[SUBJ_FX] = 2;                             /* FX 3 */
    fx3_p1 = (fm1_page_knob(&n, 0) == G_FX3_P1);

    /* The ROUTE page is FOUND rather than counted to. It used to be the
     * second press; adding EFFECT+ made it the third, and a test that
     * counts presses breaks every time a page is inserted ahead of it. */
    {
        uint8_t pg;
        fx3_dest = 0;
        for (pg = 0; pg < FM1_MENU[M_FX].npages; pg++) {
            n.page = pg;
            if (fm1_page_knob(&n, 0) == G_FX3_DEST) { fx3_dest = 1; break; }
        }
    }

    check(band2_freq, "EQ band 2 selects EQ2 FRQ", 0);
    check(fx3_p1, "FX channel 3 selects FX3 P1", 0);
    check(fx3_dest, "the FX route page follows the same channel", 0);
}

/* The shape table's index IS the parameter value, so it has to agree with
 * P_SHAPE's range and with braids::MacroOscillatorShape. The count is
 * checkable here; the spelling is not checkable anywhere, which is why the
 * names were transcribed against the enum rather than from memory.
 *
 * The categories must also tile the range: contiguous, ascending, starting at
 * zero. A gap would make SHIFT + ALGORITHM skip shapes that are still
 * reachable one detent at a time -- the "where did it go" failure the
 * grouping exists to prevent. */
static void test_shapes(void)
{
    uint8_t c, s;
    int ascending = 1, covers = 1, named = 1;

    for (c = 0; c < FM1_NSHAPE_CATS; c++) {
        if (!FM1_SHAPE_CAT[c].name || !*FM1_SHAPE_CAT[c].name) named = 0;
        if (c && FM1_SHAPE_CAT[c].first <= FM1_SHAPE_CAT[c - 1].first)
            ascending = 0;
    }
    if (FM1_SHAPE_CAT[0].first != 0) covers = 0;
    if (FM1_SHAPE_CAT[FM1_NSHAPE_CATS - 1].first >= FM1_NSHAPES) covers = 0;

    for (s = 0; s < FM1_NSHAPES; s++) {
        uint8_t cat = fm1_shape_cat(s);
        if (cat >= FM1_NSHAPE_CATS) covers = 0;
        if (FM1_SHAPE_CAT[cat].first > s) covers = 0;
        if (cat + 1 < FM1_NSHAPE_CATS && FM1_SHAPE_CAT[cat + 1].first <= s)
            covers = 0;
        if (!FM1_SHAPE_NAME[s] || !*FM1_SHAPE_NAME[s]) named = 0;
    }

    check(FM1_NSHAPES == (int)FM1_PDEF[P_SHAPE].max + 1,
          "the shape table covers P_SHAPE's whole range", 0);
    check(named, "every shape and category has a name", 0);
    check(ascending, "category starts ascend", 0);
    check(covers, "every shape lands in exactly one category", 0);
}

/* The per-shape TIMBRE and COLOR labels.
 *
 * These replace the knob's own name on the EDIT page, so they are subject to
 * exactly the rule that produced "EQ2 FRQEQ2 GAINEQ2 RES" on a real screen:
 * the column does not wrap and does not clip, and one character too many
 * overlaps the neighbour. Ninety-six hand-written strings is ninety-six
 * chances to write a seventh character, so a test counts them.
 */
static void test_shape_knob_labels(void)
{
    uint8_t s;
    int fits = 1, present = 1, chord_implies_stepped = 1;

    for (s = 0; s < FM1_NSHAPES; s++) {
        const char *t = FM1_SHAPE_TIMBRE[s];
        const char *c = FM1_SHAPE_COLOR[s];

        if (!t || !*t || !c || !*c) { present = 0; continue; }
        if (strlen(t) > FM1_LABEL_MAX || strlen(c) > FM1_LABEL_MAX) fits = 0;

        /* Every chord shape quantises something -- the intervals on the
         * TRIPLE group, the chord table on WAVE PARAPHONIC. A chord badge
         * with no STEPPED badge would mean a chord that glides between
         * notes, which no shape here does. */
        if (fm1_shape_is_chord(s) && !fm1_shape_quantised(s))
            chord_implies_stepped = 0;
    }

    check(present, "every shape names both of its knobs", 0);
    check(fits, "every per-shape knob label fits the column", 0);
    check(chord_implies_stepped, "a chord shape always steps", 0);

    /* Spot checks against the renderers, so the tables cannot drift into
     * plausible-but-wrong. Each of these is a line of vendored source:
     * HARMONICS slides both knobs (RenderHarmonics), TRIPLE RING MOD offsets
     * two modulator pitches continuously (RenderTripleRingMod), and FM
     * quantises only its ratio (DigitalOscillator::Render). */
    check(!fm1_shape_quantised(24), "HARMONICS does not step", 0);
    check(!fm1_shape_quantised(13), "TRIPLE RING MOD does not step", 0);
    check(!fm1_shape_timbre_stepped(25) && fm1_shape_color_stepped(25),
          "FM steps its ratio and not its index", 0);
    check(fm1_shape_is_chord(40), "WAVE PARAPHONIC is a chord shape", 0);
}

/* A control that prints a UNIT has to mean it.
 *
 * DETUNE was declared K_CENTS, drawn as `v - 64`, and labelled cents, while
 * the engine gave it a +-50 cent span -- so the screen read +63 where the
 * oscillator moved 49, and one click was 0.78 of the unit printed next to it.
 * Nothing caught that because nothing related the declaration to the span.
 *
 * A bipolar control must at least be CENTRED: the distance to each end has to
 * match, or the knob cannot reach as far one way as the other and its centre
 * detent is not its zero. That is checkable from the table alone, and it is
 * the property the old row broke -- 0..127 around 64 can go 63 up and 64
 * down.
 */
static void test_bipolar_centred(void)
{
    int i, off_centre = 0, unreachable = 0;

    for (i = 0; i < NPARAM; i++) {
        const fm1_pdef_t *d = &FM1_PDEF[i];
        if (d->kind != K_CENTS && d->kind != K_OCT) continue;
        if ((uint32_t)d->def * 2u != (uint32_t)d->max) off_centre = 1;
        if (d->def == 0u || d->def >= d->max) unreachable = 1;
    }
    check(!off_centre, "a control in cents or octaves is centred on its def", 0);
    check(!unreachable, "and can be moved in both directions", 0);

    /* The two that prompted this, pinned by value so a later edit cannot
     * quietly reintroduce the mismatch. */
    check(FM1_PDEF[P_DETUNE].max == 100 && FM1_PDEF[P_DETUNE].def == 50,
          "DETUNE is +-50 cents, one per click", 0);
    check(FM1_PDEF[P_OCTAVE].max == 8 && FM1_PDEF[P_OCTAVE].def == 4,
          "OCTAVE is +-4 around centre", 0);
}

/* Encoder feel.
 *
 * This exists because the firmware shipped with every wide-range parameter
 * moving SIX steps per detent: the 48 oscillator shapes were walked five at
 * a time, and a value went 008, 014, 020 while the knob clicked once, once,
 * once. It was found by a human turning a knob in an emulator, which is a
 * slow way to find something a test can hold still.
 */
static void test_encoder_feel(void)
{
    fm1_accel_t a;
    uint32_t t = 10000;
    int32_t total;
    int i;

    /* One click, in isolation, is one step. Nothing else here matters as
     * much: this is the property that makes a control aimable. */
    memset(&a, 0, sizeof a);
    check(fm1_enc_accel(&a, t, 1, 127) == 1,
          "a single detent moves exactly one step", 0);
    check(fm1_enc_accel(&a, t + 500, 1, 127) == 1,
          "and so does the next one, after a pause", 0);

    /* A quick two-tap is two, not four: nudging a value by two is a thing
     * people do, and it must not overshoot. */
    memset(&a, 0, sizeof a);
    total  = fm1_enc_accel(&a, t, 1, 127);
    total += fm1_enc_accel(&a, t + 60, 1, 127);
    check(total == 2, "a quick two-tap moves exactly two", 0);

    /* Keep turning and it travels. Twenty detents at 50 ms -- one second of
     * deliberate turning -- must cover most of a 0..127 range rather than a
     * sixth of it.
     *
     * The bar was ">= 127", the whole range, until the curve was turned by a
     * human on hardware and came back "a LITTLE too fast". That number was a
     * design target picked on paper; this one is a design target corrected by
     * the panel, which outranks it. Relaxed deliberately, and the floor is
     * still high enough to fail the thing this guards -- a knob that needs
     * six turns to cross its range. */
    memset(&a, 0, sizeof a);
    total = 0;
    for (i = 0; i < 20; i++)
        total += fm1_enc_accel(&a, t + (uint32_t)i * 50u, 1, 127);
    printf("    twenty detents at 50 ms: %d steps\n", total);
    check(total >= 90, "a sustained turn covers most of the range", 0);

    /* The property the user actually asked for, and the one the previous
     * curve did NOT have: turn faster and it moves faster, at the same point
     * in the gesture. The old version multiplied by a count of consecutive
     * fast detents, so past its threshold every speed travelled identically
     * and the only way to go further was to go on longer.
     *
     * Measured over the same number of detents, so what is being compared is
     * steps-per-detent and nothing else. */
    {
        static const uint32_t ms[4] = { 110u, 80u, 50u, 20u };
        int32_t reach[4];
        int monotonic = 1, slow_is_gentle, fast_is_quick;
        int j;

        for (j = 0; j < 4; j++) {
            memset(&a, 0, sizeof a);
            reach[j] = 0;
            for (i = 0; i < 12; i++)
                reach[j] += fm1_enc_accel(&a, t + (uint32_t)i * ms[j], 1, 127);
            printf("    twelve detents at %3u ms: %3d steps\n",
                   ms[j], reach[j]);
        }
        for (j = 1; j < 4; j++)
            if (reach[j] <= reach[j - 1]) monotonic = 0;

        /* Not merely monotonic -- the span has to be worth having. A gentle
         * turn stays aimable and a fast one crosses the range. */
        slow_is_gentle = reach[0] <= 24;        /* 110 ms: about 2 a click */
        fast_is_quick  = reach[3] >= 80;        /* 20 ms: most of 0..127   */

        check(monotonic, "every step up in speed moves further per detent", 0);
        check(slow_is_gentle, "a gentle turn stays aimable", 0);
        check(fast_is_quick, "a fast spin covers most of the range in a dozen", 0);
    }

    /* Speed is read from the CURRENT turn, not from how long one has been
     * going: slowing down has to slow the value down again within a few
     * clicks, or the knob keeps running away after you have stopped pushing.
     * Twelve fast detents, then twelve slow ones. */
    {
        int32_t tail = 0;
        uint32_t when = t;

        memset(&a, 0, sizeof a);
        for (i = 0; i < 12; i++) { fm1_enc_accel(&a, when, 1, 127); when += 20u; }
        for (i = 0; i < 12; i++) {
            when += 110u;
            tail += fm1_enc_accel(&a, when, 1, 127);
        }
        printf("    twelve slow detents after a fast spin: %d steps\n", tail);
        check(tail <= 30, "slowing down slows the value down", 0);
    }

    /* Enums never accelerate. Six filter modes spun quickly must still land
     * where the clicks say, or the mode list becomes a slot machine. */
    memset(&a, 0, sizeof a);
    total = 0;
    for (i = 0; i < 6; i++)
        total += fm1_enc_accel(&a, t + (uint32_t)i * 10u, 1, 5);
    check(total == 6, "a short enum never accelerates", 0);

    /* Direction survives, and so does a multi-detent report: the panel can
     * deliver two or three detents in one poll when the loop is busy. */
    memset(&a, 0, sizeof a);
    check(fm1_enc_accel(&a, t, -1, 127) == -1,
          "turning the other way moves one step the other way", 0);
    memset(&a, 0, sizeof a);
    check(fm1_enc_accel(&a, t, 3, 127) == 3,
          "three detents in one poll are three steps", 0);

    /* Spinning FASTER THAN THE UI POLLS must not read as slower.
     *
     * This is the bug that reached the panel. fm1_enc_take() hands over
     * however many detents piled up since the last poll, so above the poll
     * rate the extra clicks arrive inside ONE call and the gap between calls
     * stops shrinking. Measuring that gap instead of the per-detent interval
     * pinned the multiplier to the poll rate however hard the knob was
     * turned -- and because changing a value forces a redraw, turning fast
     * LENGTHENED the poll, eventually past the threshold, at which point a
     * ten-detent burst was treated as a dead stop and paid one step each.
     *
     * Same wall-clock, same knob speed, reported at three different poll
     * rates. What the user did is identical in all three; only the firmware's
     * polling differs, so the value must travel about the same distance.
     */
    {
        int32_t got[3];
        int steady = 1, none_collapsed = 1;
        int j;
        static const struct { uint32_t per_poll, polls, ms; } rate[3] = {
            { 1u, 24u,  25u },   /* loop keeps up: one detent per poll   */
            { 3u,  8u,  75u },   /* redraw costs: three pile up per poll */
            { 8u,  3u, 200u },   /* slow redraw: a burst per poll, over
                                  * the old "stopped" threshold          */
        };

        for (j = 0; j < 3; j++) {
            memset(&a, 0, sizeof a);
            got[j] = 0;
            for (i = 0; i < (int)rate[j].polls; i++)
                got[j] += fm1_enc_accel(&a,
                                        t + (uint32_t)i * rate[j].ms,
                                        (int32_t)rate[j].per_poll, 127);
            printf("    24 detents, %u per poll every %3u ms: %3d steps\n",
                   rate[j].per_poll, rate[j].ms, got[j]);
        }

        /* All three are the same gesture -- 24 detents in 600 ms -- so they
         * must land within a third of each other, and none may collapse to
         * one-step-per-detent. */
        for (j = 1; j < 3; j++) {
            int32_t lo = got[0] < got[j] ? got[0] : got[j];
            int32_t hi = got[0] < got[j] ? got[j] : got[0];
            if (hi > lo + lo / 2) steady = 0;
            if (got[j] <= 24) none_collapsed = 0;
        }
        check(none_collapsed,
              "a burst bigger than the poll never reads as a dead stop", 0);
        check(steady,
              "one knob speed travels the same, whatever the poll rate", 0);
    }
}


/* --- bipolar controls, audited -------------------------------------------
 *
 * "Bipolar" is three separate claims that can disagree with each other:
 * the KIND the screen draws, the DEFAULT the parameter comes up at, and
 * whether the ENGINE treats the centre as neutral. A control that draws a
 * sign but starts off-centre is lying about where its detent is; one that
 * is centred in the engine but drawn as a plain 0..127 reads as if 64 were
 * "half" when it means "none".
 *
 * Both were found by hand: P_FM was declared K_BIP with a default of 80,
 * and the slots' TUNE, OFFSET, BIAS and FEEDBACK were all centred on 64
 * while being drawn as plain numbers. This is that audit, kept.
 */
static int is_bipolar_kind(uint8_t k)
{
    return k == K_BIP || k == K_CENTS || k == K_OCT;
}

static void test_bipolar(void)
{
    char detail[256];
    int bad = 0, n = 0, i;

    detail[0] = 0;
    for (i = 0; i < NPARAM; i++) {
        const fm1_pdef_t *d = &FM1_PDEF[i];
        if (!is_bipolar_kind(d->kind)) continue;
        n++;
        /* The centre of 0..max. For an even max (OCTAVE's 0..8) that is
         * max/2; for an odd one (0..127) the detent is at 64, which is
         * (max + 1) / 2. */
        if (d->def == (d->max + 1) / 2 || d->def == d->max / 2) continue;
        bad++;
        if (strlen(detail) < 200) { strcat(detail, d->name); strcat(detail, " "); }
    }
    for (i = 0; i < NGPARAM; i++) {
        const fm1_pdef_t *d = &FM1_GDEF[i];
        if (!is_bipolar_kind(d->kind)) continue;
        n++;
        if (d->def == (d->max + 1) / 2 || d->def == d->max / 2) continue;
        bad++;
        if (strlen(detail) < 200) { strcat(detail, d->name); strcat(detail, " "); }
    }
    printf("    %d parameters declare themselves bipolar\n", n);
    check(bad == 0, "every bipolar control starts at its centre detent", detail);

    /* The other direction: a per-type control that the engine centres has to
     * SAY so, or the detent is invisible. These are the flags the UI reads. */
    check(FM1_SLOT_P1_BIP[SL_COMB] && FM1_SLOT_P1_BIP[SL_RESO],
          "comb TUNE and reso OFFSET are declared bipolar", 0);
    check(FM1_SLOT_P2_BIP[SL_COMB] && FM1_SLOT_P2_BIP[SL_DRIVE] &&
          FM1_SLOT_P2_BIP[SL_FOLD],
          "comb FEEDBACK and the two BIAS controls are too", 0);
    check(!FM1_SLOT_P2_BIP[SL_RESO] && !FM1_SLOT_P1_BIP[SL_DRIVE],
          "and the ones that run from zero are not", 0);
    /* Slot 1 is MIX for every type, so a type's own first parameter is
     * slot 2 -- that is where WIDTH's bipolar width and FOLD's bipolar
     * bias live. */
    check(FM1_FX_PKIND[FX_WIDTH][1] == K_BIP &&
          FM1_FX_PKIND[FX_FOLD][2] == K_BIP,
          "the effect rack agrees about its own bipolar controls", 0);
    check(FM1_FX_PKIND[FX_VERB][1] == K_ROOM &&
          strcmp(FM1_FX_PN[FX_VERB][1], "ROOM") == 0,
          "the reverb's room is a parameter, not three types",
          "HALL/PLATE/SHIMMER share one line and can never coexist");
    {
        int filled = 0, k;
        for (k = 0; k < FM1_FX_NPARM; k++)
            if (FM1_FX_PN[FX_VERB][k][0] != '-') filled++;
        printf("    the reverb names %d of its %d slots\n",
               filled, FM1_FX_NPARM);
        check(filled >= 6,
              "and the slots it claims are actually filled",
              "a row of `----` is what the sixteen slots exist to avoid");
    }
    /* The voice count is written down in three places -- FM1_VOICES in the
     * engine, FD_VOICES in the C mirror, and SELECT's walk length here.
     * fm1_drone_c.cc static_asserts the first two; this is the third. */
    check(FM1_SUBJ_COUNT[SUBJ_VOICE] == FD_VOICES,
          "SELECT walks exactly as many voices as the engine has", 0);
    /* And the envelope/LFO trigger list is one FREE plus one per voice. */
    check(ENT_NTRIG == FD_VOICES + 1,
          "the trigger list has an entry per voice and no more", 0);
    /* The load test names a shape by NUMBER, which is how it ended up
     * benchmarking SAW SQUARE while its comment said three oscillators.
     * Shape 9 is the one every published cycle figure was taken with, so
     * pin it by name here rather than trusting the literal over there. */
    check(FM1_NSHAPES > 9 && strcmp(FM1_SHAPE_NAME[9], "TRIPLE SAW") == 0,
          "shape 9 is still TRIPLE SAW, which BENCH measures with", 0);
    /* The rack's cutoff is a MIDI note handed straight to fm1_tpt_set_pitch,
     * exactly like the voice filter's, and used to print as a raw byte while
     * the voice filter printed hertz. */
    check(FM1_FX_PKIND[FX_LP][1] == K_HZ && FM1_FX_PKIND[FX_HP][1] == K_HZ &&
          FM1_PDEF[P_F1_CUT].kind == K_HZ,
          "an effect cutoff is shown in hertz like every other cutoff", 0);
    check(FM1_FX_PKIND[FX_CRUSH][1] == K_SRATE &&
          FM1_FX_PKIND[FX_CRUSH][2] == K_BITS,
          "CRUSH shows a sample rate and a word length, not two bytes", 0);
}


/* --- the modulation matrix -----------------------------------------------
 *
 * Four things, and every one of them is a mistake this file has already
 * caught a version of.
 */
static void test_matrix(void)
{
    int t, cat_seen[MTC_NCAT], i, maxed = 0;

    /* 1. THE SOURCE MAXIMUM. The per-voice block this replaced declared max
     *    5 for its SOURCE while MD_SRC_COUNT was 11, so VCA and the four
     *    modulation envelopes were implemented, named, and unselectable on
     *    every page for as long as they existed. A maximum is not something
     *    anybody looks at, so it is checked here instead. */
    for (i = 0; i < FM1_MD_SLOTS; i++) {
        if (FM1_GDEF[G_MD(i, G_MD_SRC)].max != MD_SRC_COUNT - 1) continue;
        if (FM1_GDEF[G_MD(i, G_MD_TGT)].max != MT_NTARGET - 1)   continue;
        if (FM1_GDEF[G_MD(i, G_MD_CRV)].max != MC_NCURVE - 1)    continue;
        maxed++;
    }
    printf("    %d of %d slots can select every source, target and curve\n",
           maxed, FM1_MD_SLOTS);
    check(maxed == FM1_MD_SLOTS,
          "every matrix slot can reach every source, target and curve",
          "a maximum is short of its name table -- the tail is unselectable");

    /* 2. EVERY TARGET DECODES, and to the category the map says it is in.
     *    The bases are arithmetic on MD_NDEST and the voice count, so a
     *    destination added to a voice silently moves everything above it. */
    {
        int holes = 0, wild = 0;
        for (i = 0; i < MTC_NCAT; i++) cat_seen[i] = 0;
        for (t = 1; t < MT_NTARGET; t++) {
            fm1_modtgt_t d = fm1_modtgt_decode((uint8_t)t);
            if (d.cat == MTC_NONE) { holes++; continue; }
            cat_seen[d.cat]++;
            if (d.cat == MTC_VOICE &&
                (d.inst >= FM1_MD_VOICES || d.sub >= MD_NDEST)) wild++;
            if (d.cat == MTC_FX &&
                (d.inst >= FM1_FX_CHANS || d.sub >= MT_FX_N))   wild++;
            if (d.cat == MTC_MIX &&
                (d.inst >= FM1_MIX_CHANS || d.sub >= MT_MIX_N)) wild++;
            if (d.cat == MTC_LFO &&
                (d.inst >= FM1_LFOS || d.sub >= MT_LFO_N))      wild++;
            if (d.cat == MTC_ENV &&
                (d.inst >= FM1_MOD_ENVS || d.sub >= MT_EN_N))   wild++;
            if (d.cat == MTC_VCA &&
                (d.inst >= FM1_MD_VOICES || d.sub >= MT_VCA_N)) wild++;
        }
        check(holes == 0, "every target in range decodes to a category",
              "the target map has a hole in it");
        check(wild == 0, "no target names a voice, channel or bus that is not there",
              "a decoded instance would index past its array");
    }
    printf("    targets: %d voice, %d all, %d fx, %d mix, %d global,"
           " %d lfo, %d env, %d vca\n",
           cat_seen[MTC_VOICE], cat_seen[MTC_ALL], cat_seen[MTC_FX],
           cat_seen[MTC_MIX], cat_seen[MTC_GLOBAL],
           cat_seen[MTC_LFO], cat_seen[MTC_ENV], cat_seen[MTC_VCA]);
    check(cat_seen[MTC_VOICE] == FM1_MD_VOICES * MD_NDEST &&
          cat_seen[MTC_ALL]   == MD_NDEST &&
          cat_seen[MTC_FX]    == FM1_FX_CHANS * MT_FX_N &&
          cat_seen[MTC_MIX]   == FM1_MIX_CHANS * MT_MIX_N &&
          cat_seen[MTC_GLOBAL] == MT_GLO_N &&
          cat_seen[MTC_LFO]   == FM1_LFOS * MT_LFO_N &&
          cat_seen[MTC_ENV]   == FM1_MOD_ENVS * MT_EN_N &&
          cat_seen[MTC_VCA]   == FM1_MD_VOICES * MT_VCA_N,
          "each category holds exactly what the map allots it", 0);

    /* 2b. NO STORED TARGET BYTE CHANGED MEANING.
     *
     *     A TARGET is one byte in every saved patch, so the map may only
     *     ever be APPENDED to. These are the bases as they were the day the
     *     modulator targets were added, written as LITERALS on purpose:
     *     an arithmetic restatement of the same expression cannot catch a
     *     change to the arithmetic. If a destination is ever inserted
     *     rather than appended -- another MD_NDEST entry is the dangerous
     *     one, because every V2 and V3 target is MT_VBASE + v * MD_NDEST --
     *     this fires, and the answer is a PATCH_MAGIC bump and a migration,
     *     not a new literal here. */
    check(MT_NONE == 0 && MT_VBASE == 1 && MT_ABASE == 49 &&
          MT_FBASE == 65 && MT_MBASE == 129 && MT_GBASE == 137,
          "every target byte written before the modulators still means "
          "what it meant",
          "a category moved: every saved patch's matrix now routes elsewhere");
    check(MT_LBASE == 140,
          "the modulator targets begin where the old map ended",
          "the new categories were not appended");

    /* 2c. THE BYTE STILL FITS. The wire, the patch and FM1_GDEF's `max` are
     *     all uint8_t, and the descriptor's eset header puts `total` and
     *     `first` in one byte each. 256 is the wall and there is no warning
     *     before it -- MT_NTARGET would simply wrap. */
    printf("    MT_NTARGET %d, headroom %d of 256\n",
           (int)MT_NTARGET, 256 - (int)MT_NTARGET);
    check(MT_NTARGET <= 255, "the whole target map fits in a byte",
          "a target would wrap and route to something else entirely");

    /* 2d. NOTHING WITH NAMED POSITIONS IS A TARGET.
     *
     *     The matrix SLEWS nothing -- it adds its value to the control's
     *     accumulator and pushes the sum -- so a target whose values are
     *     named POSITIONS gets walked through every position between the
     *     two it is swinging across. An LFO MODE modulated from SINE to
     *     S&H would spend the sweep as a triangle, a saw, a ramp and a
     *     square in turn. fm1_kind_is_smoothed is the engine's own answer
     *     to "has this control anything between its values", and it is the
     *     one asked here so the two cannot drift apart.
     *
     *     The FX category is excluded and only it: a slot's kind depends on
     *     the channel's LIVE type, which this test has no engine to ask.
     *     test_blocks.cc holds that half. */
    {
        int enumerated = 0;
        for (t = 1; t < MT_NTARGET; t++) {
            fm1_modtgt_t d = fm1_modtgt_decode((uint8_t)t);
            int g = -1, p = -1;
            switch (d.cat) {
            case MTC_LFO: g = G_LFO(d.inst, FM1_MTLFO_OFF[d.sub]); break;
            case MTC_ENV: g = G_EN(d.inst, d.sub);                 break;
            case MTC_MIX: g = G_MIX(d.inst, d.sub);                break;
            case MTC_VCA: p = P_ATTACK + d.sub;                    break;
            default: break;
            }
            if (g >= 0 && !fm1_kind_is_smoothed(FM1_GDEF[g].kind)) enumerated++;
            if (p >= 0 && !fm1_kind_is_smoothed(FM1_PDEF[p].kind)) enumerated++;
        }
        check(enumerated == 0,
              "no target names a control with named positions",
              "modulation would walk an enumeration through every member");
    }

    /* 3. THE CATEGORY JUMP LANDS ON A REAL TARGET. SHIFT + the target knob
     *    sets FM1_MTCAT_BASE[c] directly, so a base that is off by one puts
     *    the knob on the last target of the previous category -- which still
     *    reads as a target and routes to the wrong thing. */
    {
        int off = 0;
        for (i = 1; i < MTC_NCAT; i++) {
            fm1_modtgt_t d = fm1_modtgt_decode(FM1_MTCAT_BASE[i]);
            if (d.cat != (uint8_t)i || d.inst != 0 || d.sub != 0) off++;
        }
        check(off == 0,
              "a category jump lands on the first target of that category",
              "SHIFT on the target knob would select the wrong category");
    }

    /* 3b. THE SHIFT LADDER. FM1_MTJUMP is a hand-written list of stops
     *     standing in front of arithmetic bases, which is the one place in
     *     this map a number is typed rather than derived. Three properties,
     *     and each is a different way for it to be wrong:
     *
     *     - every stop is the FIRST target of an instance (sub == 0), or
     *       SHIFT lands mid-run and routes to the wrong parameter;
     *     - strictly increasing, or a turn goes backwards somewhere;
     *     - no gap wider than the widest run, or the coarse control stops
     *       being coarse exactly where the targets are densest. Sixteen FX
     *       slots per channel is that width, and it is why the ladder lists
     *       instances now instead of categories. */
    {
        int bad_sub = 0, bad_order = 0, widest = 0;
        for (i = 1; i < FM1_MTJUMP_N; i++) {
            fm1_modtgt_t d = fm1_modtgt_decode(FM1_MTJUMP[i]);
            int gap = (int)FM1_MTJUMP[i] - (int)FM1_MTJUMP[i - 1];
            if (d.cat == MTC_NONE || d.sub != 0) bad_sub++;
            if (gap <= 0) bad_order++;
            if (gap > widest) widest = gap;
        }
        if ((int)MT_NTARGET - (int)FM1_MTJUMP[FM1_MTJUMP_N - 1] > widest)
            widest = (int)MT_NTARGET - (int)FM1_MTJUMP[FM1_MTJUMP_N - 1];
        printf("    SHIFT ladder: %d stops, widest run %d targets\n",
               FM1_MTJUMP_N, widest);
        check(bad_sub == 0, "every SHIFT stop is the first target of a run",
              "SHIFT lands part-way into a run and selects the wrong slot");
        check(bad_order == 0, "the SHIFT ladder only ever goes up",
              "a click of SHIFT would move the target backwards");
        check(widest <= MT_FX_N,
              "no run is wider than the widest instance",
              "SHIFT skips a stop: some targets are a long scroll from any");
        /* And the ladder has to find the knob wherever it was left, not
         * only when it is already sitting on a stop. */
        {
            int lost = 0;
            for (t = 0; t < MT_NTARGET; t++) {
                uint8_t j = fm1_mtjump_at((uint8_t)t);
                if (FM1_MTJUMP[j] > (uint8_t)t) lost++;
                if (j + 1 < FM1_MTJUMP_N && FM1_MTJUMP[j + 1] <= (uint8_t)t)
                    lost++;
            }
            check(lost == 0,
                  "SHIFT finds the run the knob is in from any position",
                  "a mid-run target jumps to the wrong neighbour");
        }
    }

    /* 4. THE PAGE GEOMETRY MATCHES THE PARAMETER BLOCK. The page walks rows
     *    at `rstride`; if that is not the parameter stride the second row
     *    edits half of slot 1 and half of slot 2. */
    {
        const fm1_page_t *p = 0;
        for (i = 0; i < (int)FM1_MENU[M_MTX].npages; i++)
            if (FM1_MENU[M_MTX].pages[i].body == PB_MTX)
                p = &FM1_MENU[M_MTX].pages[i];
        check(p != 0, "the MTX menu has a matrix page", 0);
        if (p) {
            check(p->subject == SUBJ_MDSLOT && p->stride == G_MD_STRIDE,
                  "SELECT walks the matrix one slot at a time",
                  "the slot moved off ALGORITHM so that encoder only ever "
                  "edits a stored mode");
            check(p->banks == 0,
                  "and a slot is exactly one bank of four knobs", 0);
            check(p->alg == PG_NONE,
                  "the matrix page has no mode of its own", 0);
            check(p->gscope != 0,
                  "the matrix page reads the GLOBAL table, not the voice one",
                  "the MOD menu is per-voice scope, so this must override it");
            check(p->k[0] == G_MD(0, G_MD_SRC) && p->k[1] == G_MD(0, G_MD_TGT)
                  && p->k[2] == G_MD(0, G_MD_CRV)
                  && p->k[3] == G_MD(0, G_MD_AMT),
                  "the four knobs are source, target, curve, amount", 0);
            check(p->ks[0] == PG_NONE && p->ks[1] == PG_NONE &&
                  p->ks[2] == PG_NONE && p->ks[3] == PG_NONE,
                  "nothing is hidden under SHIFT on the matrix page",
                  "the page this replaced hid the source there");
        }
    }
}


/* --- a label belongs to its own table ------------------------------------
 *
 * ui_label() relabels a slot's P1 and P2 by the slot's TYPE, because "P1" on
 * a screen is a knob nobody trusts. Those ids index the VOICE table, and the
 * check had no scope guard -- so a GLOBAL parameter that happened to share a
 * number got the slot's name. G_EN(0, G_EN_REL) is 71 and so is
 * P_SL(0, P_SL_P2), which is how a modulation envelope's RELEASE knob came
 * to read "FEEDBK".
 *
 * The guard lives in the firmware, which this test cannot call. What it CAN
 * do is prove the collision is real, so that the next person to drop a guard
 * finds a test explaining why one is needed rather than a mystery.
 */
static void test_label_scope(void)
{
    int collide = 0, i, j;

    for (i = 0; i < NGPARAM; i++)
        for (j = 0; j < FM1_SLOTS; j++)
            if (i == P_SL(j, P_SL_P1) || i == P_SL(j, P_SL_P2)) collide++;

    printf("    %d global ids collide with a slot P1/P2 id\n", collide);
    check(collide > 0,
          "global and voice ids DO overlap, so scope must be checked", 0);
}

int main(void)
{
    printf("menu and page map\n");
    test_reachable();
    test_bipolar();
    test_label_scope();
    test_bipolar_centred();
    test_encoder_feel();
    test_shapes();
    test_shape_knob_labels();
    test_no_duplicate_on_page();
    test_ids_in_range();
    test_navigation();
    test_select();
    test_stride();
    test_matrix();

    printf("\n%d failure%s\n", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
