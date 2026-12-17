/* SPDX-License-Identifier: MIT
 *
 * The menu and page map -- what the knobs are wired to, and where you are.
 *
 * docs/UX_DESIGN.md defines the control surface; this is that document as
 * data. A Menu is a collection of Pages; a Page exposes exactly four
 * Parameters, one per knob, plus an optional enum on the ALGORITHM encoder.
 * Nothing here draws anything: rendering lives in the firmware, which is
 * GPL-3.0, and this header stays MIT so dsp/ remains reusable.
 *
 * The one rule worth stating up front, because every other decision follows
 * from it: a page NEVER borrows a knob for something else. Four knobs, four
 * parameters, and a page with fewer shows `--`. That is what makes the
 * surface learnable rather than memorised, and it is why the knob slots are
 * a fixed-size array rather than a list.
 */
#ifndef FM1_PAGES_H
#define FM1_PAGES_H

#include <stdint.h>

#include "fm1_params.h"
#include "fm1_shapes.h"             /* FM1_SHAPE_PLAITS, for knob 3 on BRAIDS */
/* The CHAN page has one row per mixer channel, so it needs to know how
 * many there are. fm1_route.h is plain C and carries no engine state. */
#include "fm1_route.h"

/* --- menus ---------------------------------------------------------------
 *
 * All nine of docs/UX_DESIGN.md section 4's menus, now that Phase 2 has
 * created the LFO and modulation parameters they navigate.
 */
/* THE ENUM ORDER IS THE BUTTON ORDER -- the top row left to right, then the
 * three menu keys on the bottom row. ui.c's BTN[] is indexed by this, and a
 * table whose order can be read straight off the panel is one you check by
 * looking at the instrument rather than by counting entries.
 *
 *   top   EDIT   LFO    ENV    MENV   FX     GLO
 *   bot   SHIFT  PATCH  MIX    MTX    MUTE   HIT
 *
 * Three of these are new names for old menus and one is new:
 *
 *   M_MTX   was M_MOD. The matrix, and only the matrix.
 *   M_LFO   now holds ONLY the four LFOs. It used to carry the modulation
 *           envelopes as well, so the button marked LFO opened two pages of
 *           envelopes -- which is why the plugin's layout had to rename it
 *           (plugin/src/Fm1Layout.cpp): "the device calls this menu LFO and
 *           then puts the four modulation envelopes in it".
 *   M_MENV  the four modulation envelopes, on their own button.
 *   M_PATCH HOME and SAVE merged. HOME spent a whole button on one page of
 *           text and SAVE's page drew NOTHING AT ALL -- a dedicated button
 *           leading to an empty body. They are one subject: what is loaded,
 *           and whether it is written down.
 *
 * M_EDIT is deliberately NOT split. Its eight pages are the signal path in
 * order -- BRAIDS, PITCH, F1, SLOT, F2, EQ, AMP, ROUTE -- and PRESETS turns
 * the page, so one press and one sweep of that encoder walks a voice from
 * oscillator to output. A seam anywhere in that run puts a hand-change in
 * the middle of the sweep, and regrouping it (tone on one button, output on
 * another) destroys the order outright. The depth is the price of the sweep
 * and it is worth paying.
 */
enum { M_EDIT, M_LFO, M_ENV, M_MENV, M_FX, M_GLO,
       M_PATCH, M_MIX, M_MTX, M_NMENU };

/* Which table a page's parameter ids index. */
enum { SCOPE_VOICE, SCOPE_GLOBAL };

/* --- subjects ------------------------------------------------------------
 *
 * What the SELECT encoder is choosing. Section 3 invariant 3 says SELECT only
 * ever chooses the Subject and never edits a value -- that holds here, but
 * the Subject is a property of the PAGE rather than of the menu.
 *
 * The EQ page is why. It needs SELECT to choose which of three bands the
 * knobs drive, while the voice stays whatever it was ("VOICE 1 . BAND 2 MID"
 * in the mockup). Keeping one selector per subject KIND, remembered
 * independently, serves that without a special case: the EQ page selects a
 * band, every other EDIT page selects a voice, and both are still on screen
 * because both counters survive the page change.
 */
enum { SUBJ_NONE, SUBJ_VOICE, SUBJ_FX, SUBJ_BAND, SUBJ_LFO,
       SUBJ_SLOT, SUBJ_ENV, SUBJ_MDSLOT, SUBJ_NKIND };

/* VOICE is 3, and that is FM1_VOICES rather than a coincidence: SELECT
 * walks this count, so a stale 4 here is a Subject you can choose, edit and
 * never hear. It is a literal because this header is MIT and plain C while
 * FM1_VOICES lives in the C++ engine header -- test_pages.c asserts the two
 * agree, which is the only thing keeping them honest. */
/* MDSLOT is the matrix's 32 slots. SELECT picks which one, the way it
 * picks a voice or an EQ band -- "which of these am I editing" is what
 * that encoder means everywhere, and a matrix slot is no different. It
 * moved here from ALGORITHM, which is now always the page's mode. */
static const uint8_t FM1_SUBJ_COUNT[SUBJ_NKIND] = { 1, 3, 4, 3, 4, 2, 4,
                                                    FM1_MD_SLOTS };
static const char *const FM1_SUBJ_NAME[SUBJ_NKIND] = {
    "", "VOICE", "FX", "BAND", "LFO", "SLOT", "ENV", "SLOT"
};

#define FM1_KNOBS  4
#define PG_NONE    (-1)   /* this knob is inactive on this page: show `--` */

typedef struct {
    const char *name;               /* page name, shown in the title row */
    int16_t     k[FM1_KNOBS];       /* KNOB1..4, or PG_NONE */
    /* What SHIFT + the same knob edits, or PG_NONE. Only the MOD pages use
     * it, and they are why it exists: a destination needs a DEPTH and a
     * SOURCE, which is eight controls on a four-knob page. Putting the
     * source on the modifier keeps both visible at once -- the routing IS
     * the page -- instead of making it a matrix to navigate.
     *
     * It does not break "SHIFT is only ever SHIFT" (invariant 4): SHIFT
     * still reveals a second function rather than having one of its own. */
    int16_t     ks[FM1_KNOBS];
    int16_t     alg;                /* the ALGORITHM encoder's enum, or PG_NONE */
    uint8_t     subject;            /* SUBJ_* -- what SELECT moves here */
    /* Parameter id step per subject. Zero means the subject picks which
     * INSTANCE the page acts on (voice 2's copy of P_TIMBRE), not which
     * parameter -- that is the common case. Non-zero means the subject picks
     * a different parameter within one instance, which is how one EQ page
     * serves three bands and one FX page serves four channels. */
    uint8_t     stride;
    /* 0 means "whatever the menu says". A page sets this when it edits
     * GLOBAL parameters inside a per-voice menu -- the mix buses belong on
     * the MIX menu next to the voice strips they sum, but they are global,
     * and scope used to be a property of the menu alone. Trailing, so every
     * page literal that does not care keeps its zero. */
    uint8_t     gscope;
    /* BANKS. A page with more than four controls carries them in banks of
     * four, and SHIFT + PRESETS moves between them -- four cables of
     * routing, or an effect with eight parameters, do not fit any other
     * way, and a page per bank would bury the thing worth seeing.
     *
     * bstride is what a bank costs in the parameter table; it stacks with
     * `stride`, which is what the SUBJECT costs, so the ROUTE page can be
     * per-voice AND per-bank at once.
     *
     * This used to be ROWS moved by ALGORITHM. That made ALGORITHM mean two
     * things -- a stored enum on most pages, a cursor on five -- so a page
     * with banks is free to keep its `alg`, and the FX page can have a TYPE
     * selector and more than four controls at the same time. */
    /* How many BANKS of four knobs this page has, and what a bank costs in
     * the parameter table. One (or zero) is an ordinary page. */
    uint8_t     banks;
    uint8_t     bstride;
    /* How many knobs follow the row. The rest stay with the PAGE, so a
     * table can carry the two or three controls that belong to the whole
     * subject rather than to one line of it -- a voice's own level and pan
     * sit beside its cable table instead of being somewhere else entirely.
     * Only meaningful when banks is set. */
    /* How many knobs the BANK moves. The rest stay with the page, so a
     * table can carry controls belonging to the whole subject rather than
     * to one line of it. Only meaningful when banks is set. */
    uint8_t     bankknobs;
    /* Which body draws this page, named rather than inferred. ui_draw_body
     * used to test `menu == M_MIX`, which was true of BOTH mix pages -- so
     * the bus page drew the voice mixer and showed four voice strips where
     * the buses should have been. */
    uint8_t     body;
} fm1_page_t;

/* Page bodies that are not inferable from the parameters on the page.
 *
 * APPEND ONLY. ui.c dispatches on these and nothing stores one, but the
 * habit is cheap and the alternative is bug family 4 with a different name.
 *
 * Everything from PB_HOME down was added when SEVEN OF THE TWENTY-THREE
 * PAGES TURNED OUT TO DRAW NOTHING AT ALL. PITCH, F1, SLOT, F2, AMP,
 * GLOBAL and the old SAVE page each matched no branch in ui_draw_body --
 * not a PB_ body, no banks, not SUBJ_BAND, no P_SHAPE on ALGORITHM, no
 * K_DEST first knob -- so every one of them fell through to the end of the
 * function and left 118 px of black under the knob row. More than a third
 * of the instrument was a header, four values and an empty screen, and the
 * SLOT page had a comment in THIS FILE promising a picture ("the body draws
 * the chain with the selected stage marked") that was never written.
 *
 * PB_VCAENV is not new work: it names the body the ENV menu was already
 * getting by `menu == M_ENV`. Named rather than inferred, for the reason
 * written against `body` in fm1_page_t -- inference is what drew the voice
 * mixer on the bus page.
 */
enum { PB_AUTO = 0, PB_CHAN, PB_SUM, PB_MODS, PB_ENV, PB_BENCH, PB_MTX,
       PB_FXROWS, PB_HOME, PB_STORE, PB_PITCH, PB_FILT, PB_CHAIN, PB_AMP,
       PB_OUT, PB_VCAENV };

/* The built-in load tests, selected on ALGORITHM on the BENCH page.
 *
 * A CPU figure is only comparable if the patch behind it is identical, and
 * "set up the heavy patch again" is not a reproducible instruction -- the
 * 92% that started this came from a patch nobody can rebuild exactly. These
 * are fixed configurations the firmware applies to itself, so two builds can
 * be compared by reading one number off the same screen. */
enum { BM_OFF = 0, BM_ONE, BM_FOUR, BM_CHAIN, BM_MAX, BM_NLEVELS };

static const char *const FM1_BENCH_NAME[BM_NLEVELS] = {
    "OFF", "1 VOICE", "3 VOICES", "3V +CHAIN", "3V +4FX"
};

/* SCOPE_VOICE is 0, which is what makes the trailing-zero default above mean
 * "inherit" rather than "force voice scope". */
#define FM1_PAGE_GLOBAL 1

typedef struct {
    const char       *name;
    uint8_t           scope;        /* SCOPE_VOICE or SCOPE_GLOBAL */
    uint8_t           npages;
    const fm1_page_t *pages;
} fm1_menu_t;

/* --- EDIT: the oscillator and its voice ---------------------------------- */
static const fm1_page_t FM1_PG_EDIT[] = {
    /* THE BRAIDS LAYOUT IS THE ONE STORED HERE, and knob 3 is swapped for
     * STRUCT only on the shapes that have a third oscillator control --
     * see fm1_page_knob_shaped() below, which is the whole mechanism.
     *
     * This is the third version of this page and the first two were both
     * wrong in an instructive way:
     *
     *   v1  STRUCT on SHIFT + KNOB1, FM and MOD bare. Priority backwards:
     *       it buried the control you play under a modifier while a drift
     *       depth you set once sat in the open.
     *   v2  STRUCT bare on knob 3, FM and MOD both under SHIFT. Right for
     *       the one Plaits shape and wrong for the forty-eight Braids ones,
     *       which have exactly four controls and had been using all four
     *       bare knobs perfectly well.
     *
     * So neither layout is right for both families, and the page carries
     * the Braids one because that is what forty-eight of forty-nine shapes
     * want. Nothing is lost on either side: a Braids shape keeps all four
     * bare knobs, and a Plaits shape trades FM -- a drift depth -- for the
     * control it actually plays, with FM still one modifier away. */
    { "BRAIDS", { P_TIMBRE, P_COLOR, P_FM, P_MOD },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      P_SHAPE, SUBJ_VOICE, 0 },

    /* DRIFT RATE sits on KNOB4 because it has nowhere else to be and belongs
     * here: FM and MOD on page 1 are attenuverters scaling the drift, and
     * this is the drift they scale. The UX document leaves this knob empty
     * and leaves the parameter homeless, which cannot both be right. */
    /* GLIDE CRV sits on SHIFT + KNOB3 -- the shifted face of the knob it
     * shapes. A curve is not a thing you reach for while playing; it is set
     * once beside the time it bends, and the alternative was a fifth knob
     * this page does not have. The other three shift slots stay empty: a
     * page never borrows a knob for something unrelated. */
    { "PITCH",  { P_OCTAVE, P_DETUNE, P_GLIDE, P_DRIFT_RATE },
      { PG_NONE, PG_NONE, P_GLIDE_CRV, PG_NONE },
      PG_NONE, SUBJ_VOICE, 0, 0, 0, 0, 0, PB_PITCH },

    /* Both filters run the same mode list, so these two pages are identical
     * in shape. CUTOFF means what the mode needs it to mean -- an absolute
     * cutoff for LP/BP/HP, a semitone offset for RESO, a delay ratio for
     * COMB -- and the screen relabels it, because a knob called CUTOFF that
     * sets a delay ratio is a knob nobody trusts. */
    { "F1",     { P_F1_CUT, P_F1_RES, P_F1_MIX, P_F1_POLE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      P_F1_TYPE, SUBJ_VOICE, 0, 0, 0, 0, 0, PB_FILT },

    /* The insert slots, between the filters. SELECT picks which one, so two
     * stages share one page the way the three EQ bands do -- and the body
     * draws the chain with the selected stage marked, which is the part the
     * EQ page was missing. */
    { "SLOT",   { P_SL(0, P_SL_P1), P_SL(0, P_SL_P2),
                  P_SL(0, P_SL_MIX), PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      P_SL(0, P_SL_TYPE), SUBJ_SLOT, P_SL_STRIDE, 0, 0, 0, 0, PB_CHAIN },

    { "F2",     { P_F2_CUT, P_F2_RES, P_F2_MIX, P_F2_POLE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      P_F2_TYPE, SUBJ_VOICE, 0, 0, 0, 0, 0, PB_FILT },

    /* One page, three bands, SELECT choosing between them -- the Serum idiom.
     * The stride is what makes that one page instead of three. */
    { "EQ",     { P_EQ(0, P_EQ_FRQ), P_EQ(0, P_EQ_GAIN),
                  P_EQ(0, P_EQ_RES), P_EQ(0, P_EQ_MIX) },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      P_EQ(0, P_EQ_MODE), SUBJ_BAND, P_EQ_STRIDE },

    /* The voice's own output stage. These lived on the mixer page while the
     * mixer was a row of voice strips; when CHAN became the four mixer
     * CHANNELS they had nowhere to be, which the reachability test said out
     * loud. A voice's level, position, mono fold and drive are properties of
     * the voice, so they belong in the menu that edits voices.
     *
     * LEVEL and PAN appear on ROUTE as well, deliberately: you want them to
     * hand while patching. A parameter is declared once, so it has one CC
     * and one patch byte however many knobs reach it. */
    { "AMP",    { P_LEVEL, P_PAN, P_MONO, P_DRIVE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_VOICE, 0, 0, 0, 0, 0, PB_AMP },

    /* Routing lives on the last page of the menu that owns the thing being
     * routed. FOUR cables now, one per row, with ALGORITHM choosing which --
     * `---` is how a cable is unplugged, so there is no separate switch to
     * disagree with it.
     *
     * This page used to be DEST plus LEVEL, PAN and MONO, which is to say
     * one cable and three things that were already on MIX. Where a voice
     * goes is a whole subject; it gets the page. */
    { "ROUTE",  { P_DEST, P_OUT1_GAIN, P_LEVEL, P_PAN },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_VOICE, 0, 0, FM1_NODE_OUTS, P_OUT_STRIDE, 2 },
};

/* --- ENV: AHDSR ----------------------------------------------------------
 *
 * HOLD is on page 2 because it is the least-reached of the five, not because
 * it matters least. A page with one knob on it is honest about that; the
 * alternative was cramming five controls onto four knobs, which invariant 1
 * forbids for good reason.
 */
static const fm1_page_t FM1_PG_ENV[] = {
    { "ADSR",   { P_ATTACK, P_DECAY, P_SUSTAIN, P_RELEASE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_VOICE, 0, 0, 0, 0, 0, PB_VCAENV },
    /* The two curve knobs sit here rather than on ADSR because ADSR's four
     * are the four every synth has and reordering them to make room would
     * cost more than it buys. This page had two empty slots. */
    { "HOLD",   { P_HOLD, P_ENV_MODE, P_ENV_ACRV, P_ENV_RCRV },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_VOICE, 0, 0, 0, 0, 0, PB_VCAENV },
};

/* --- FX: the patchbay's four effect channels -----------------------------
 *
 * There is no input control, and that is the point. `IN < V1 V2` on the
 * screen is derived by asking every other node where it points; routing TO a
 * channel is what fills it.
 */
static const fm1_page_t FM1_PG_FX[] = {
    /* The fourth knob was PG_NONE on every effect type -- a knob showing
     * `--` whatever was loaded, because a third effect parameter costs four
     * globals and the table was full at 255 until the index widened. It is
     * P3 now: SLOPE on the rack's filters, and `----` on the types that do
     * not read it yet (FM1_FX_P3 in fm1_route.h).
     *
     * P4 exists in the table and is not on this page yet. When something
     * needs it, this page becomes a `rows` page like MATRIX -- two rows of
     * four -- rather than growing a fifth knob it does not have. */
    /* ONE PAGE, FOUR ROWS OF FOUR, all drawn at once with a box around
     * the row the knobs are driving. SHIFT + PRESETS moves the box.
     *
     * Sixteen controls per effect, which is what a reverb worth the name
     * needs and what the old two-parameter rack could never express. The
     * row is a BANK -- knobs 1..4 follow it -- and the whole table stays on
     * screen so you can see what the effect has rather than discovering it
     * by scrolling.
     *
     * ALGORITHM is still TYPE, which is the entire reason banks moved off
     * that encoder: an effect can have sixteen controls AND a type
     * selector. SELECT is still the channel.
     *
     * P1 is MIX for every type, so the first knob of the first row is
     * always the dry/wet -- the control you reach for while listening. */
    { "EFFECT", { G_FX(0, G_FX_P(1)), G_FX(0, G_FX_P(2)),
                  G_FX(0, G_FX_P(3)), G_FX(0, G_FX_P(4)) },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      G_FX(0, G_FX_TYPE), SUBJ_FX, G_FX_STRIDE, 0,
      /* four banks, four parameters apart, all four knobs following */
      FM1_FX_NPARM / FM1_KNOBS, FM1_KNOBS, FM1_KNOBS,
      PB_FXROWS },
    /* The same four-cable table a voice has, so an effect fans out the same
     * way: SELECT picks the channel, ALGORITHM picks the cable. */
    { "ROUTE",  { G_FX_OUT(0, 0, 0), G_FX_OUT(0, 0, 1), PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_FX, G_FX_STRIDE, 0, FM1_NODE_OUTS, 2, 2 },
};

/* --- LFO: four shaped modulators -----------------------------------------
 *
 * One LFO per page, chosen with SELECT -- the same Subject rule as a voice
 * or an FX channel, so there is nothing new to learn about navigating them.
 */
static const fm1_page_t FM1_PG_LFO[] = {
    /* Ten controls over two pages, SELECT picking the LFO and ALGORITHM
     * carrying the WAVE on both -- it is an enum, which is what that encoder
     * is for, and it is the one control you want in sight while adjusting
     * any of the others. */
    { "LFO",    { G_LFO(0, G_LFO_RATE), G_LFO(0, G_LFO_AMT),
                  G_LFO(0, G_LFO_PHASE), G_LFO(0, G_LFO_POL) },
      /* SYNC ON SHIFT + KNOB1, ON TOP OF THE KNOB IT OVERRIDES. The same
       * placement argument P_GLIDE_CRV makes on the PITCH page -- the
       * shape beside the time it bends -- and here it is stronger, because
       * SYNC does not sit NEXT to RATE, it REPLACES it: turning SYNC on
       * makes RATE do nothing, and the one gesture that reaches it is
       * holding SHIFT over the knob that just went dead.
       *
       * It also avoids a third page for one control. Nine controls fit two
       * pages of four knobs with MODE on ALGORITHM; a tenth would have
       * meant 3/3/3 and two half-empty rows. */
      { G_LFO(0, G_LFO_SYNC), PG_NONE, PG_NONE, PG_NONE },
      G_LFO(0, G_LFO_MODE), SUBJ_LFO, G_LFO_STRIDE, 0, 0, 0, 0, PB_MODS },

    /* THE NINTH CONTROL LIVES HERE, and WAVE moved off the knob to make
     * room for it -- onto ALGORITHM, where it already is on the page
     * before this one. Nothing is lost: that encoder is what an enum is
     * for, and MODE is the one control you want in sight while adjusting
     * any of the others, which is the argument the LFO page already makes.
     * A parameter twice on ONE page is what invariant 1 forbids
     * (test_no_duplicate_on_page); the same parameter on the ALGORITHM
     * encoder of two different pages is how every other menu here works.
     *
     * SLEW sits beside ENERGY because they are the same family: ENERGY is
     * how FAR the random modes jump and SLEW is how LONG they take over
     * it, and neither does anything in the four periodic shapes. */
    { "MOVE",   { G_LFO(0, G_LFO_JIT), G_LFO(0, G_LFO_ENG),
                  G_LFO(0, G_LFO_TRIG), G_LFO(0, G_LFO_SLEW) },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      G_LFO(0, G_LFO_MODE), SUBJ_LFO, G_LFO_STRIDE, 0, 0, 0, 0, PB_MODS },
};

/* --- MENV: the four modulation envelopes ---------------------------------
 *
 * THESE USED TO BE PAGES 3 AND 4 OF THE LFO MENU, and that is the whole
 * reason this menu exists. The button said LFO and two of its four pages
 * were envelopes, so the one control group whose name is on the panel was
 * the one the panel was wrong about.
 *
 * The old grouping had a real argument behind it -- these and the LFOs are
 * both MODULATORS, where the ENV menu is the VCA contour wired to a voice's
 * amplitude, and what decides the menu is not whether a thing is an
 * envelope but whether it is wired to the loudness. That argument is still
 * true. What it does not survive is a BUTTON: a key marked LFO that opens
 * an envelope breaks invariant 2 as surely as a knob labelled CUTOFF that
 * sets a delay ratio, and for the same reason.
 *
 * So the grouping stays and the label gets honest. LFO is the four LFOs,
 * MENV is the four modulation envelopes, and they sit in adjacent columns
 * with the matrix that routes them directly below.
 */
static const fm1_page_t FM1_PG_MENV[] = {
    /*
     * Laid out like the ADSR and HOLD pages, because they are the same
     * controls and should not need learning twice -- and drawn with the same
     * ADSR picture. A column saying where a modulator is right now answers
     * the question for an LFO, which has no shape to look at, and the wrong
     * one for an envelope, which is nothing but shape.
     *
     * SELECT picks which of the four; ALGORITHM carries TRIG on both, since
     * it decides whether any of the rest ever runs. */
    { "EN",     { G_EN(0, G_EN_ATK), G_EN(0, G_EN_DEC),
                  G_EN(0, G_EN_SUS), G_EN(0, G_EN_REL) },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      G_EN(0, G_EN_TRIG), SUBJ_ENV, G_EN_STRIDE, 0, 0, 0, 0, PB_ENV },

    { "EN SHP", { G_EN(0, G_EN_HOLD), G_EN(0, G_EN_ACRV),
                  G_EN(0, G_EN_RCRV), G_EN(0, G_EN_LOOP) },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      G_EN(0, G_EN_TRIG), SUBJ_ENV, G_EN_STRIDE, 0, 0, 0, 0, PB_ENV },

    /* A THIRD PAGE FOR ONE CONTROL, and the arithmetic forces it rather
     * than taste choosing it. An envelope has ten controls; TRIG lives on
     * ALGORITHM, which leaves nine for four knobs a page. Two pages hold
     * eight. The alternative was to move LOOP off the page it has always
     * been on to make room, which trades a thin page for a relearned one.
     *
     * It is deliberately NOT squeezed in by demoting something: POLARITY
     * changes what every destination of this envelope receives, so burying
     * it under a shared knob would hide the one control here that can
     * invert a whole patch.
     *
     * Room for the next per-envelope control, when there is one. */
    { "EN POL", { G_EN(0, G_EN_POL), PG_NONE, PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      G_EN(0, G_EN_TRIG), SUBJ_ENV, G_EN_STRIDE, 0, 0, 0, 0, PB_ENV },
};


/* --- MTX: the modulation matrix ------------------------------------------
 *
 * ONE page, thirty-two rows, four knobs: SOURCE, TARGET, CURVE, AMOUNT.
 * ALGORITHM walks the rows and the whole table is on screen while you do it.
 *
 * This replaced three pages of nine fixed destinations, where a knob set a
 * DEPTH and the SOURCE lived under SHIFT. Two things were wrong with that
 * and only one of them was the shape:
 *
 *   - the single most important fact about a routing -- what is driving it
 *     -- was invisible until you held a modifier. A page of four depths with
 *     no sources on it says nothing at all.
 *   - the destinations were fixed and per-voice, so nothing could reach an
 *     effect, a mix bus or the master. Half the instrument was unmodulatable
 *     and there was no page on which to notice.
 *
 * SHIFT is now genuinely unused here, which is the invariant doing its job:
 * four knobs, four controls, nothing borrowed.
 *
 * No SUBJECT. A slot names its own target, so SELECT has nothing to choose
 * -- and a matrix that scrolled with the selected voice would be three
 * matrices you had to remember you were in.
 */
static const fm1_page_t FM1_PG_MOD[] = {
    { "MATRIX", { G_MD(0, G_MD_SRC), G_MD(0, G_MD_TGT),
                  G_MD(0, G_MD_CRV), G_MD(0, G_MD_AMT) },
                { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      /* SELECT picks the slot -- it is an instance, like a voice or a
       * band, and that is what SELECT means on every other page. The 32
       * slots were on ALGORITHM, which now only ever edits a mode. */
      PG_NONE, SUBJ_MDSLOT, G_MD_STRIDE,
      /* gscope: the matrix is GLOBAL while the MOD menu is per-voice. */
      1,
      /* rows, rstride, rowknobs: thirty-two slots four bytes apart, and all
       * four knobs follow the row -- there is nothing on this page that
       * belongs to the table as a whole. */
      /* One bank: the slot's four controls are exactly four knobs. */
      0, 0, 0,
      /* Its own body, not the generic table one: thirty-two rows need a
       * window, and a routing needs a live bar to be worth reading. */
      PB_MTX },
};

/* --- MIX: one page, all four channels visible ----------------------------
 *
 * A mixer spread across four pages is not a mixer. The four knobs follow the
 * selected strip and the red box around it IS the mapping -- it says "these
 * knobs belong to this strip" without a word of explanation.
 *
 * LEVEL, PAN and MONO also appear on EDIT/ROUTE. That duplication is
 * deliberate and costs nothing: a parameter is declared once in fm1_params.h,
 * so it has one CC and one patch byte no matter how many knobs reach it.
 */
static const fm1_page_t FM1_PG_MIX[] = {
    /* CHAN: the four MIXER CHANNELS. Not the four voices -- a voice has a
     * level and a pan of its own on EDIT/ROUTE, and showing those here is
     * what made this page read as a mixer without being one.
     *
     * ALGORITHM scrolls the channels, and the page has NO subject, so
     * SELECT is idle here. That is deliberate: SELECT moves the Subject
     * globally, so scrolling a mixer with it changed which voice every
     * other page was editing. Scrolling a mixer is not choosing what to
     * edit. */
    { "CHAN",   { G_MIX(0, G_MIX_LEVEL), G_MIX(0, G_MIX_PAN),
                  PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, FM1_PAGE_GLOBAL,
      FM1_MIX_CHANS, G_MIX_STRIDE, 2, PB_CHAN },
    /* SUM: where the four channels land, and the last stage. Nothing routes
     * out of here -- it is the output. One channel, so it gets the page to
     * itself: a wide horizontal meter instead of a quarter-width strip, and
     * room underneath for the waveform. */
    /* OUT GAIN belongs HERE and only here: it is the one control that can
     * push the output above unity, and the SUM page is the only screen that
     * shows what the output is actually doing -- the wide meter and the
     * waveform underneath it. Turning up a boost you cannot see the effect
     * of is how an instrument ends up clipping without anyone noticing. */
    { "SUM",    { G_MASTER, G_GAIN, PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, FM1_PAGE_GLOBAL, 0, 0, 0, PB_SUM },
};

/* --- GLO: global ---------------------------------------------------------
 *
 * ONE page, not the two the UX document sketches. TRANSPOSE and FINE never
 * existed as parameters; BINAURAL and DRIFT SYNC did and were deleted once
 * it was clear the instrument already did both jobs better -- two detuned
 * voices panned apart beat against each other and the drift keeps that
 * moving, and coherent movement is what the LFOs are for. What is left fits
 * on one page with a knob to spare, and a menu with one page does not blink
 * its button.
 *
 * Stereo WIDTH is deliberately not here -- it is an effect type on an FX
 * channel, so it can sit anywhere in the patch rather than only at the end.
 */
static const fm1_page_t FM1_PG_GLO[] = {
    { "GLOBAL", { G_MASTER, G_SPREAD, G_HAAS, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, 0, 0, 0, 0, PB_OUT },
    /* WHICH MIDI CHANNEL TALKS TO WHICH VOICE, and what happens when two of
     * them agree. Exactly four controls, one per knob, which is what a page
     * is -- this one did not have to be squeezed or split.
     *
     * Under GLO rather than PATCH because it is a property of the RIG and
     * not of the sound: the owner's TR-8S, Digitone II and TD-3-MO share
     * one USAMO, and which of them reaches which voice does not change when
     * a patch does. It is stored in the patch all the same, because a patch
     * built for three incoming parts is not the same patch as one built for
     * a single keyboard.
     *
     * VOICES sits on knob 4 and not on ALGORITHM. It is an ordinary stored
     * setting, where ALGORITHM on the pages that use it APPLIES something to
     * the live patch; a persistent choice there would be the only
     * reversible ALGORITHM on the instrument. */
    /* TWO ROWS NOW, and the second one is the other half of the sentence:
     * row 1 says which part reaches which voice, row 2 says how that voice
     * answers a part that plays legato. They belong on one page because
     * nobody sets one without thinking about the other, and the page already
     * had the mechanism -- SHIFT + PRESETS moves the box, exactly as it does
     * on EFFECT, and ui_body_rows draws both rows at once so the table is
     * visible rather than discovered by scrolling.
     *
     * bstride is 8 and that is not a coincidence to be re-derived: the four
     * MACRO knobs sit between the channel map (316..319) and these
     * (324..327), so bank 1 + 8 lands on exactly the four controls wanted,
     * in order. fm1_drone.cc static_asserts the arithmetic rather than
     * leaving it to be noticed when the page turns out to drive the macros.
     *
     * NOT a per-voice parameter, which is where this nearly went. Note
     * behaviour is addressed the same way a channel is -- V1, V2, V3 -- so
     * it costs one byte a voice as a global instead of six as a voice
     * parameter, and it sits where a player already looks for it. */
    { "MIDI",   { G_V1_CH, G_V2_CH, G_V3_CH, G_VOICE_MODE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, 0, 2, 8, FM1_KNOBS, PB_AUTO },
    /* FOUR KNOBS THAT ARE MATRIX SOURCES. Exactly four controls, one per
     * knob, which is what a page is -- like MIDI above, this one did not
     * have to be squeezed or split.
     *
     * A PAGE, NOT SHIFT + KNOB. docs/IDEAS.md §2a proposed claiming ks[] on
     * all twenty-three pages so the macros were under your hands wherever
     * you were. The appeal is obvious and the cost was not: it would have
     * spent the per-page modifier, permanently, on every page at once -- and
     * the Plaits string wanted exactly one of those slots a week later, for
     * STRUCT on the BRAIDS page. A global claim on a per-page field is the
     * kind of decision that is free until the first time it is not.
     *
     * What is lost is real and worth naming: reaching a macro is now a menu
     * press and a page, not a modifier. The matrix is where a macro does its
     * work and the MATRIX page is two presses from here, so the gesture that
     * matters -- assign, then turn -- stays short.
     *
     * Under GLO because a macro is a property of the whole patch rather than
     * of a voice, and because there is nothing per-voice about a hand. */
    { "MACRO",  { G_MACRO1, G_MACRO2, G_MACRO3, G_MACRO4 },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, 0, 0, 0, 0, PB_AUTO },
    /* No knobs: ALGORITHM picks the load test and applying it is the only
     * thing this page does. It overwrites the LIVE patch and deliberately
     * does not mark it dirty, so it can never be saved over the stored one
     * -- power-cycling brings the real patch back. */
    { "BENCH",  { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, 0, 0, 0, 0, PB_BENCH },
};

/* --- PATCH: what is loaded, and whether it is written down ----------------
 *
 * ONE MENU WHERE THERE WERE TWO BUTTONS, and both were being wasted.
 *
 * HOME had a button to itself for a single page of four text rows and a CPU
 * figure. SAVE had a button to itself for a page that DREW NOTHING: no
 * body matched in ui_draw_body, so pressing it gave you a header, four
 * dashes and 118 px of black. Two keys on a twelve-key panel, for one page
 * of text and one empty screen.
 *
 * They are the same subject seen twice. HOME is the patch as it SOUNDS
 * right now -- which voices, what they are playing, what it costs. STORE is
 * the patch as it is FILED -- whether the thing on screen survives the power
 * being pulled. Putting them on one button means the question "what have I
 * got, and have I saved it" is one press and one page turn, instead of two
 * keys at opposite ends of the bottom row.
 *
 * SHIFT + this button still writes, exactly as SHIFT + SAVE always did, and
 * from anywhere. Moving SHIFT to bot 1 puts the two keys of that chord side
 * by side for the first time.
 */
static const fm1_page_t FM1_PG_PATCH[] = {
    /* The instrument at a glance, and the page the device boots into. No
     * knobs: everything here is a readout, and a knob that edited something
     * on an overview page would make it an edit page with a picture. */
    { "HOME",   { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, 0, 0, 0, 0, PB_HOME },

    /* What SHIFT + PATCH will write, and whether it needs writing. Knobless
     * for the same reason, and because the one action on this page is a
     * chord rather than a value. */
    { "STORE",  { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      { PG_NONE, PG_NONE, PG_NONE, PG_NONE },
      PG_NONE, SUBJ_NONE, 0, 0, 0, 0, 0, PB_STORE },
};

#define FM1_NPG(a) ((uint8_t)(sizeof(a) / sizeof((a)[0])))

/* IN BUTTON ORDER, which is the enum's order: the top row, then the bottom
 * row's three menu keys. Designated initialisers, so the order here is
 * documentation rather than load-bearing -- but keeping it the panel's order
 * means a missing entry is visible as a gap in a row you can see. */
static const fm1_menu_t FM1_MENU[M_NMENU] = {
    [M_EDIT]  = { "EDIT",  SCOPE_VOICE,  FM1_NPG(FM1_PG_EDIT),  FM1_PG_EDIT  },
    [M_LFO]   = { "LFO",   SCOPE_GLOBAL, FM1_NPG(FM1_PG_LFO),   FM1_PG_LFO   },
    [M_ENV]   = { "ENV",   SCOPE_VOICE,  FM1_NPG(FM1_PG_ENV),   FM1_PG_ENV   },
    [M_MENV]  = { "MENV",  SCOPE_GLOBAL, FM1_NPG(FM1_PG_MENV),  FM1_PG_MENV  },
    [M_FX]    = { "FX",    SCOPE_GLOBAL, FM1_NPG(FM1_PG_FX),    FM1_PG_FX    },
    [M_GLO]   = { "GLO",   SCOPE_GLOBAL, FM1_NPG(FM1_PG_GLO),   FM1_PG_GLO   },
    [M_PATCH] = { "PATCH", SCOPE_VOICE,  FM1_NPG(FM1_PG_PATCH), FM1_PG_PATCH },
    [M_MIX]   = { "MIX",   SCOPE_VOICE,  FM1_NPG(FM1_PG_MIX),   FM1_PG_MIX   },
    [M_MTX]   = { "MTX",   SCOPE_VOICE,  FM1_NPG(FM1_PG_MOD),   FM1_PG_MOD   },
};

/* --- where you are -------------------------------------------------------
 *
 * One selector per subject kind, remembered independently, so moving from the
 * EQ page to the PITCH page does not disturb which band you were editing and
 * moving back does not disturb which voice.
 */
typedef struct {
    uint8_t menu;
    uint8_t page;
    uint8_t sel[SUBJ_NKIND];
    /* WHICH BANK OF FOUR KNOBS, for a page that carries more than four
     * controls. SHIFT + PRESETS moves it.
     *
     * It used to be a table LINE moved by ALGORITHM, and that was the one
     * inconsistency in this surface: ALGORITHM edits a stored enum on
     * thirty-five pages -- SHAPE, FX TYPE, FILTER MODE -- and moved a
     * cursor on five. One encoder, and whether it changed the patch
     * depended on which page you were looking at.
     *
     * PRESETS already turns pages, so SHIFT + PRESETS turning banks is the
     * SAME gesture at a finer grain rather than a second function of its
     * own -- which is what invariant 4 asks of SHIFT.
     *
     * One value, not one per page: it is where you are standing now, and a
     * page with one bank ignores it. */
    uint8_t bank;
} fm1_nav_t;

static inline void fm1_nav_init(fm1_nav_t *n)
{
    uint8_t i;
    /* PATCH page 1 is HOME, so the instrument boots into the same overview
     * it always did -- the menu it lives in is what changed, not the screen
     * that comes up. */
    n->menu = M_PATCH;
    n->page = 0;
    n->bank  = 0;
    for (i = 0; i < SUBJ_NKIND; i++) n->sel[i] = 0;
}

static inline const fm1_menu_t *fm1_nav_menu(const fm1_nav_t *n)
{
    return &FM1_MENU[n->menu];
}

static inline const fm1_page_t *fm1_nav_page(const fm1_nav_t *n)
{
    return &FM1_MENU[n->menu].pages[n->page];
}

/* A menu button was pressed.
 *
 * Invariant 5: the button enters its menu at page 1, and pressing it again
 * advances to the next page, wrapping at the end. SHIFT + the button returns
 * to page 1 from anywhere. One button therefore reaches every page of its own
 * menu, which is why there is no separate page control to find.
 */
static inline void fm1_nav_press(fm1_nav_t *n, uint8_t menu, int shift)
{
    if (menu >= M_NMENU) return;

    if (shift || n->menu != menu) {
        n->menu = menu;
        n->page = 0;
    } else {
        uint8_t np = FM1_MENU[menu].npages;
        n->page = (uint8_t)((n->page + 1) % (np ? np : 1));
    }
}

/* The SELECT encoder moved. Clamped, not wrapped: wrapping from voice 4 back
 * to voice 1 on a single nudge is a surprise while you are balancing, and the
 * panel already teaches clamping -- the OCT LEDs go dark at the limits. */
/* Turn the page WITHIN the current menu.
 *
 * The menu buttons already do this by being pressed again, which means
 * reaching page 4 of EDIT is four presses of the same key. An encoder is the
 * better instrument for a thing with an order to it, and the PRESETS encoder
 * was sitting unbound -- reserved for patch slots that do not exist yet, so
 * it did nothing at all.
 *
 * Wraps, like the button does: these are a ring, not a list with ends. */
static inline void fm1_nav_page_turn(fm1_nav_t *n, int delta)
{
    int np = (int)FM1_MENU[n->menu].npages, v;

    if (np < 2) return;
    v = ((int)n->page + delta) % np;
    if (v < 0) v += np;
    n->page = (uint8_t)v;
}

static inline void fm1_nav_select(fm1_nav_t *n, int delta)
{
    uint8_t kind = fm1_nav_page(n)->subject;
    int v;

    if (kind == SUBJ_NONE) return;

    v = (int)n->sel[kind] + delta;
    if (v < 0) v = 0;
    if (v >= (int)FM1_SUBJ_COUNT[kind]) v = FM1_SUBJ_COUNT[kind] - 1;
    n->sel[kind] = (uint8_t)v;
}

/* The parameter id under a knob, or PG_NONE. Index it into FM1_PDEF when the
 * menu's scope is SCOPE_VOICE, FM1_GDEF when it is SCOPE_GLOBAL. */
/* The bank this page is on, clamped -- `bank` is shared across pages, so a
 * page with fewer banks than the last one must not read past its own table. */
static inline uint8_t fm1_nav_bank_of(const fm1_nav_t *n)
{
    const fm1_page_t *p = fm1_nav_page(n);
    if (!p->banks) return 0;
    return n->bank < p->banks ? n->bank : (uint8_t)(p->banks - 1);
}

/* SHIFT + PRESETS, on a page that has banks. Clamps rather than wraps: a
 * set of banks has a first and a last you can feel, and wrapping from the
 * last back to the first reads as the control having slipped. */
static inline void fm1_nav_bank_move(fm1_nav_t *n, int delta)
{
    const fm1_page_t *p = fm1_nav_page(n);
    int v;

    if (!p->banks) return;
    v = (int)fm1_nav_bank_of(n) + delta;
    if (v < 0) v = 0;
    if (v >= (int)p->banks) v = p->banks - 1;
    n->bank = (uint8_t)v;
}

/* Which table a page's parameters live in. */
static inline int fm1_page_scope(const fm1_nav_t *n)
{
    const fm1_page_t *p = fm1_nav_page(n);
    return p->gscope ? SCOPE_GLOBAL : FM1_MENU[n->menu].scope;
}

static inline int fm1_page_knob(const fm1_nav_t *n, uint8_t knob)
{
    const fm1_page_t *p = fm1_nav_page(n);
    int id;

    if (knob >= FM1_KNOBS) return PG_NONE;
    id = p->k[knob];
    if (id == PG_NONE) return PG_NONE;
    return id + (int)p->stride * (int)n->sel[p->subject]
              + (knob < p->bankknobs
                 ? (int)p->bstride * (int)fm1_nav_bank_of(n) : 0);
}

/* What SHIFT + this knob edits, or PG_NONE. Same stride arithmetic as the
 * knob layer, so a shifted control on a strided page follows its subject. */
static inline int fm1_page_shift_knob(const fm1_nav_t *n, uint8_t knob)
{
    const fm1_page_t *p = fm1_nav_page(n);
    int id;

    if (knob >= FM1_KNOBS) return PG_NONE;
    id = p->ks[knob];
    if (id == PG_NONE) return PG_NONE;
    return id + (int)p->stride * (int)n->sel[p->subject]
              + (knob < p->bankknobs
                 ? (int)p->bstride * (int)fm1_nav_bank_of(n) : 0);
}

/* THE ONE PLACE A KNOB DEPENDS ON SOMETHING OUTSIDE THE PAGE TABLE.
 *
 * Every other control on this instrument is wherever the table says it is,
 * and that is worth defending -- a layout that rearranges itself is a
 * layout you cannot learn. This is the single exception and it earns it:
 * the BRAIDS page serves two oscillator families with different numbers of
 * controls. Braids' forty-eight shapes have TIMBRE, COLOR, FM and MOD,
 * which is exactly four knobs. The Plaits shapes have a third oscillator
 * control, STRUCT, and no fourth knob to put it on.
 *
 * So KNOB3 ALONE swaps: FM on a Braids shape, STRUCT on a Plaits one, with
 * FM moving to the modifier rather than disappearing. Knobs 1, 2 and 4 are
 * the same on every shape, and nothing is unreachable anywhere.
 *
 * WHY KNOB3 AND NOT KNOB4. Knob 4 is MOD -- drift into timbre -- and on a
 * string TIMBRE is brightness, so MOD is as useful there as anywhere. FM is
 * drift into pitch, which a struck string wants least of the four. Taking
 * the least useful control's knob is the whole choice.
 *
 * `shape` is passed IN rather than read here, because this header knows
 * nothing about the engine and should keep it that way; the caller already
 * has the voice. The page is identified by `alg == P_SHAPE`, which is true
 * of the BRAIDS page and no other -- ui.c already uses that same test to
 * decide where ALGORITHM edits a shape. */
static inline int fm1_page_knob_shaped(const fm1_nav_t *n, uint8_t knob,
                                       uint8_t shape, int shifted)
{
    const fm1_page_t *p = fm1_nav_page(n);

    if (p->alg == P_SHAPE && knob == 2 && shape >= FM1_SHAPE_PLAITS)
        return shifted ? P_FM : P_STRUCT;

    return shifted ? fm1_page_shift_knob(n, knob) : fm1_page_knob(n, knob);
}

/* The parameter id on the ALGORITHM encoder, or PG_NONE. */
static inline int fm1_page_alg(const fm1_nav_t *n)
{
    const fm1_page_t *p = fm1_nav_page(n);

    if (p->alg == PG_NONE) return PG_NONE;
    return p->alg + (int)p->stride * (int)n->sel[p->subject];
}

/* The definition behind a parameter id, picking the right table for the
 * current menu. Returns NULL for PG_NONE so a caller can draw `--`. */
static inline const fm1_pdef_t *fm1_page_def(const fm1_nav_t *n, int id)
{
    if (id == PG_NONE) return 0;
    if (fm1_page_scope(n) == SCOPE_GLOBAL) {
        return (id < NGPARAM) ? &FM1_GDEF[id] : 0;
    }
    return (id < NPARAM) ? &FM1_PDEF[id] : 0;
}

/* Does this menu have pages behind the one showing? Section 7: the menu
 * button blinks when it does, and that blink is the only hint a menu has
 * more than one page -- without it, pages beyond the first are invisible. */
static inline int fm1_menu_has_more(uint8_t menu)
{
    return menu < M_NMENU && FM1_MENU[menu].npages > 1;
}

/* --- fitting a label into a knob column ----------------------------------
 *
 * A column is 60 px and the small font runs about 9 px a character, so a
 * label has FM1_LABEL_MAX to work with. The screen's text box does not clip
 * -- a seventh character runs into the neighbouring column, which is exactly
 * what "EQ2 FRQEQ2 GAINEQ2 RES" looked like the first time this was built.
 *
 * Two rules, in order:
 *
 * 1. Drop everything up to the last space. The names in fm1_params.h are
 *    qualified -- "EQ2 FRQ", "F1 CUT", "FX1 P1" -- because they must be
 *    unique across 42 parameters and legible in a CC map. On screen the
 *    qualifier is already in the subject row ("BAND 2 MID", "FX 3"), so
 *    repeating it costs exactly the space the actual name needs.
 * 2. Abbreviate the handful still too long.
 *
 * This lives here rather than in the firmware so the fit can be TESTED. The
 * overlap above was found by taking a photograph of an emulated screen,
 * which is not a way to find things.
 */
#define FM1_LABEL_MAX 6

static const struct { const char *full; const char *brief; } FM1_ABBREV[] = {
    /* The envelope segments use the conventional three-letter set, the one
     * every synth panel has used for decades. Two reasons it is not a free
     * choice: it is what a player already reads without learning, and it has
     * to match the stage names drawn under the curve -- ATTACK on the knob
     * and ATK on the curve is two names for one segment on one page. */
    { "ATTACK",  "ATT"   },
    { "HOLD",    "HLD"   },
    { "DECAY",   "DEC"   },
    { "SUSTAIN", "SUS"   },
    { "RELEASE", "REL"   },

    { "DRIFTRT", "DRIFT" },
    { "BINAURL", "BINAU" },
    { "DRFTSYN", "SYNC"  },
};
#define FM1_NABBREV (sizeof FM1_ABBREV / sizeof FM1_ABBREV[0])

static inline int fm1_streq(const char *a, const char *b)
{
    while (*a && *a == *b) { a++; b++; }
    return *a == *b;
}

/* --- how far one detent goes ---------------------------------------------
 *
 * ONE DETENT IS ONE STEP. That is the rule, and it was not the rule before:
 * anything with a range over 16 moved by SIX per detent, so walking the 48
 * oscillator shapes skipped five at a time and a value on screen went 008,
 * 014, 020 while the knob clicked once, once, once. A control that does not
 * do what the click says is a control you cannot aim.
 *
 * The reason that multiplier existed is real, though: at one step per detent
 * a 0..127 parameter wants 127 clicks, which is six turns of the encoder. So
 * the range comes from ACCELERATION instead -- keep turning and the steps
 * grow, stop and the next click is worth exactly one again.
 *
 * Takes `now` rather than reading a clock, so it is pure and the firmware's
 * feel can be asserted on a host instead of photographed.
 *
 * HOW FAR it travels is set by SPEED, not by how long you have been turning.
 * The first version counted consecutive fast detents and multiplied by the
 * count, which is a different thing wearing the same name: past the 100 ms
 * threshold a brisk turn and a furious one moved a value at exactly the same
 * rate, and the only way to go faster was to keep going longer. On the stock
 * firmware -- and on every hardware encoder worth using -- spinning twice as
 * fast moves twice as far, immediately. That is what this computes.
 *
 * The law is quadratic in speed rather than linear:
 *
 *     v    = FM1_ACC_MS - dt        how far above the threshold you are
 *     mult = 1 + v*v / FM1_ACC_DIV
 *
 * which lands at 1 step the moment you cross back under the threshold, and
 * rises steeply once you are clearly travelling:
 *
 *     140 ms/detent   1 step      placing a value
 *     100 ms          2
 *      80 ms          4
 *      50 ms          8           a deliberate sweep: full range in ~16
 *      20 ms         13
 *      10 ms         15           flicked
 *
 * Linear-in-speed was tried on paper first and is too flat: to reach a useful
 * top it has to accelerate so early that placing a value gets hard, which is
 * the failure this whole function exists to avoid.
 */
#define FM1_ACC_MS   140u   /* slower than this and you are placing a value */
#define FM1_ACC_DIV  1600u  /* gain: 50 ms/detent gives 6 -- see the table */
#define FM1_ACC_MAX  12u    /* no detent is ever worth more than this */

typedef struct {
    uint32_t last_ms;
    uint16_t dt_avg;        /* smoothed interval between detents, ms */
    uint8_t  run;           /* consecutive fast detents */
} fm1_accel_t;

static inline int32_t fm1_enc_accel(fm1_accel_t *a, uint32_t now,
                                    int32_t detents, uint8_t max)
{
    uint32_t dt = now - a->last_ms;
    uint32_t n  = (uint32_t)(detents < 0 ? -detents : detents);
    uint32_t v, mult, ceil;

    a->last_ms = now;

    /* Small ranges never accelerate: a six-entry mode list has nowhere to go
     * and absolutely must not overshoot. */
    if (max <= 16u) { a->run = 0; return detents; }

    /* PER DETENT, not per call. fm1_enc_take() returns however many detents
     * piled up since the last poll, so a report of three means three clicks
     * happened inside this one interval -- the knob was turning three times
     * faster than `dt` alone says.
     *
     * Missing this inverted the whole control. Spin faster than the UI polls
     * and every extra detent lands in the SAME call, so the measured speed
     * saturates at the poll rate however hard you turn. Worse: a value change
     * forces a full redraw, so turning fast makes the poll interval LONGER,
     * and once it crosses FM1_ACC_MS a fast spin with ten queued detents
     * takes the "stopped" branch below and pays one step each. Turning harder
     * made the knob slower, which is exactly how it was reported from the
     * panel.
     *
     * The interval still includes any idle time before the burst began, so
     * this under-reads the speed rather than over-reading it. That is the
     * right direction to be wrong in. */
    if (n > 1u) dt /= n;

    if (dt >= FM1_ACC_MS) {             /* stopped, or never started */
        a->run = 0;
        a->dt_avg = FM1_ACC_MS;
        return detents;
    }

    /* Smoothed, because one mistimed detent should not launch the value
     * across the range. Two-tap IIR: each sample halves the error, so it
     * tracks a change of speed within three or four clicks and still ignores
     * a single outlier.
     *
     * But a report of several detents is ALREADY an average over that many
     * intervals, so it needs less smoothing, not the same -- and filtering it
     * at the same rate would measure the time constant in POLLS rather than
     * in clicks. At eight detents a poll that is a ramp lasting dozens of
     * detents, which is most of a fast spin spent not yet accelerating: the
     * residue of the same bug, one layer down.
     *
     * Less smoothing, though, is not NONE, and HOW MUCH less should follow
     * how many detents the report carries -- an average over eight is worth
     * more confidence than an average over two. So the weight toward the new
     * reading is n/4, capped:
     *
     *     n = 2   half way      a burst that might be two stray clicks
     *     n = 3   three quarters
     *     n >= 4  taken as read an unambiguous spin
     *
     * Taking EVERY burst as read was the previous version, and it jumped to
     * full speed on the first one -- from the panel that reads as coarse,
     * because the knob arrives rather than accelerates. Weighting it keeps
     * the gentle onset for the small bursts a responsive UI delivers, while
     * a genuinely fast spin still converges in one report. */
    if (a->dt_avg == 0u) a->dt_avg = (uint16_t)FM1_ACC_MS;
    if (n > 1u) {
        uint32_t w = n > 4u ? 4u : n;
        a->dt_avg = (uint16_t)(((4u - w) * (uint32_t)a->dt_avg + w * dt) >> 2);
    } else {
        a->dt_avg = (uint16_t)(((uint32_t)a->dt_avg + dt) >> 1);
    }

    /* The FIRST fast detent is still worth one step, so a quick two-tap to
     * nudge a value by two does not land on four. A report carrying several
     * detents at once is never a two-tap -- it is already a spin -- so it
     * clears this immediately instead of spending two whole polls, which at
     * five detents a poll would have cost ten clicks of ramp. */
    if (a->run < 2u) {
        a->run = (uint8_t)(a->run + n);
        if (a->run < 2u) return detents;
    }

    v = (uint32_t)a->dt_avg >= FM1_ACC_MS ? 0u
                                          : FM1_ACC_MS - (uint32_t)a->dt_avg;
    mult = 1u + (v * v) / FM1_ACC_DIV;

    /* A narrow parameter accelerates less than a wide one, so one detent can
     * never swallow a whole short list. A SIXTH of the range: on 0..127 this
     * never bites, and on the 48 shapes it caps at 8.
     *
     * An eighth, then a quarter, now a sixth -- and the middle one is the
     * only value that was never turned by a human. It was chosen on paper to
     * undo the eighth being too tight, overshot, and the shape list came back
     * from the panel as a slot machine.
     *
     * This was an EIGHTH, which capped the shapes at 6 where the old
     * run-length curve reached 9 -- so the one control most likely to be
     * spun hard got slower, not faster. A tighter cap made sense when a
     * sustained turn was the only way to travel; it does not now that slow
     * turns are exactly one step each, because the ceiling only ever applies
     * at full spin, which is precisely when travelling is what was asked
     * for. (Whole categories are still SHIFT + ALGORITHM.) */
    ceil = (uint32_t)max / 6u + 1u;
    if (ceil > FM1_ACC_MAX) ceil = FM1_ACC_MAX;
    if (mult > ceil) mult = ceil;

    return detents * (int32_t)mult;
}

static inline const char *fm1_label_fit(const char *name)
{
    const char *p = name, *last = name;
    uint32_t i;

    for (i = 0; i < FM1_NABBREV; i++)
        if (fm1_streq(name, FM1_ABBREV[i].full)) return FM1_ABBREV[i].brief;

    while (*p) { if (*p == ' ') last = p + 1; p++; }
    return last;
}

#endif /* FM1_PAGES_H */
