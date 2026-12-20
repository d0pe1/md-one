/* SPDX-License-Identifier: GPL-3.0-only
 *
 * The control surface: menus, pages, and what the screen says.
 *
 * The MAP is dsp/engine/fm1_pages.h (MIT, host-tested). This file is the half
 * that cannot be tested on a host -- drawing, and the panel. Keeping them
 * apart is what lets the half with the rules in it be checked by `make test`
 * rather than by looking at a photograph of a screen.
 *
 * Everything here obeys docs/UX_DESIGN.md section 3:
 *
 *   - four knobs, four parameters, and a page with fewer shows `----`
 *   - a button does the same thing in every menu
 *   - SELECT only ever chooses the Subject
 *   - SHIFT is only ever SHIFT
 *   - a menu button enters at page 1 and cycles from there
 *   - the screen always says where you are
 *
 * Included by drone.c after platform.c: the app is a unity build (build.py's
 * APP_C), so this is a .c file that is never compiled on its own.
 */

#include "fm1_pages.h"
#include "fm1_shapes.h"
#include "fm1_fmode.h"
#include "fm1_eq.h"
#include "fm1_route.h"
#include "fm1_env.h"
#include "fm1_lfo.h"
#include "fm1_slot.h"
#include "fm1_fpole.h"
/* WHICH DISPLAY KINDS ARE ENUMERATIONS, AND WHAT THEIR MEMBERS ARE CALLED.
 *
 * ui_fmt's switch below used to index the name arrays directly, a case per
 * kind. The descriptor dump in bridge.c now has to spell the same members for
 * a host -- a plugin showing "SOURCE = 4" is a plugin nobody can use -- and
 * two switches over the same kinds are two chances to disagree about which
 * array a kind reads. There is one, in dsp/engine/fm1_enum.h, and both ask
 * it. A label on the wire and a label on the screen are now the same lookup,
 * not two that happen to agree today. */
#include "fm1_enum.h"
/* AND WHAT THE NUMERIC ONES ARE WORTH, for exactly the same reason one level
 * on. The label sets settled "what is step 4 of SOURCE called"; the knob-to-
 * hertz, knob-to-millisecond and knob-to-RT60 maps settle "what is step 72 of
 * F1 CUT worth", and a host has no way to reach them -- they are tables in
 * dsp/, which a plugin does not link and must not copy. So the conversions
 * that used to live in the five formatters below moved into
 * dsp/engine/fm1_quant.h, bridge.c ships their values as 05 VSET records, and
 * everything here formats from the same call a host reads. A number on the
 * wire and a number on this screen are one lookup. */
#include "fm1_quant.h"

/* THE MODULATION SOURCE LIST AND THE KNOB THAT HAS TO REACH ALL OF IT.
 *
 * This project has already paid once for a stale maximum: the SOURCE knob
 * stopped at a literal 5 while the list had grown to eleven, so VCA and the
 * four modulation envelopes printed as "---" and could not be selected.
 * VEL and KEY were appended after that was fixed and needed no literal
 * touched anywhere, because the clamp in ui_value_str below and the knob's
 * maximum in FM1_GDEF are both spelled MD_SRC_COUNT.
 *
 * At FILE scope, not beside the case: the pi32v2 clang this firmware builds
 * with does not take _Static_assert as a block item, which is where usb.c's
 * three live too. The half that cannot be checked here -- that FM1_GDEF's
 * maximum is still MD_SRC_COUNT - 1, a designated initializer and so not a
 * constant expression -- is checked at runtime by test_pages' "the knob
 * reaches every source" and test_mix's S2. */
_Static_assert(sizeof FM1_MODSRC_NAME / sizeof FM1_MODSRC_NAME[0]
               == MD_SRC_COUNT, "a modulation source has a name but no number");
_Static_assert(MD_SRC_RNDQ < MD_SRC_COUNT,
               "the last source is past the knob's maximum");

/* The latched note of a voice. Owned by drone.c, which is the instrument;
 * this file only draws it. Declared here because a unity build compiles
 * ui.c first. */
static uint8_t ui_note_of(uint8_t voice);

/* Measured in the audio ISR by drone.c, displayed here. */
extern volatile uint32_t load_ticks, load_peak, load_frames;
/* The built-in load tests (drone.c): ALGORITHM on GLO/BENCH drives these. */
uint8_t drone_bench_level(void);
void drone_bench_apply(uint8_t lvl);
uint32_t drone_bench_mips_x10(void);
uint32_t drone_bench_peak_x10(void);
void drone_bench_measure_mips(void);

/* Seconds left before the rescue opens, or 0. Drawn over whatever page is
 * showing: this is the one message that must not be missed, and it is the
 * difference between a rescue you can see arriving and one you have to
 * believe in. */
static uint8_t rescue_count;

/* --- the overlay ---------------------------------------------------------
 *
 * MD-One's button map is NOT the stock silkscreen. This firmware replaces
 * M-VAVE's entirely and ships with a printed overlay, so the only thing that
 * matters is that a button means the same thing everywhere.
 *
 *   overlay:   EDIT  LFO   ENV   MENV  FX    GLO
 *              SHIFT PATCH MIX   MTX   MUTE  HIT
 *   stock:     FX    SEL   ENV   LFO   EDIT  GLO
 *              HOME  SAVE  ARP   SEQ   PLAY  REC
 *
 * Note that EDIT and FX SWAP POSITIONS -- deliberately, so the two most-used
 * menus sit at the outer edges where the thumbs land. That is exactly the
 * detail that would otherwise be rediscovered as a bug, so the names below
 * are the OVERLAY's and the ids are the panel's.
 *
 * TWO THINGS FALL OUT OF THIS ORDER AND BOTH ARE WORTH KEEPING:
 *
 *   - the TOP ROW IS THE SIGNAL PATH, left to right: the oscillator and its
 *     voice, what moves it, its contour, what else moves it, the rack, the
 *     output.
 *   - COLUMN 4 IS MODULATION: the modulation envelopes above, the matrix
 *     that routes them below.
 *
 * --- SHIFT MOVED, AND THAT IS THE POINT OF THIS MAP ----------------------
 *
 * SHIFT was top 2 and is now bot 1, which is the Elektron FUNC position and
 * the one UX_DESIGN section 10 listed as open decision 1: "SHIFT placement
 * -- SEL proposed; HOME and FX are the alternatives. Decide after playing,
 * not before." It has now been decided by playing, which is what that
 * document asked for.
 *
 * INVARIANT 4 IS RESTATED, NOT WEAKENED: **SHIFT IS ONLY EVER SHIFT.** It
 * has no function of its own, on any page, and there is exactly ONE
 * modifier on this panel.
 *
 * The alternative considered and rejected was making HOME a SECOND modifier
 * beside the existing one. It was rejected because the whole reason SHIFT is
 * learnable is that it is the only thing of its kind: a surface carrying
 * SHIFT+x and HOME+x has two modifier alphabets to remember and a third
 * (SHIFT+HOME+x) that somebody will eventually ask for. Moving the one
 * modifier to the better key costs nothing and keeps the rule absolute.
 *
 * What the move buys beyond reach: SHIFT+PATCH -- the save, and the ONLY way
 * a patch is ever written -- is now two adjacent keys under one hand instead
 * of a diagonal across both rows.
 *
 * --- the freed key --------------------------------------------------------
 *
 * Moving SHIFT down and folding HOME into PATCH frees top 2. It went to
 * MENV, splitting the four modulation envelopes out of the LFO menu, where
 * they had been making the button marked LFO open two pages of envelopes.
 *
 * NOT RECORDED AS A WIN: the alternative was to spend that key on the FILTER
 * block of EDIT, which is reached far more often than the modulation
 * envelopes are. The owner chose MENV with that argument on the table. It is
 * written down because if this key ever feels wasted, THAT is the thing to
 * try instead, and the reasoning should not have to be rebuilt.
 *
 * NOTE for anyone reading the second-core notes in docs/MEASUREMENTS.md: the
 * power-on escape hatch that keeps core 1 down is `BTN_FX` in platform.c,
 * which is the PHYSICAL top-1 key -- the one this overlay prints EDIT on. It
 * has never been the key the overlay calls FX.
 */
#define UI_B_EDIT   BTN_FX          /* top 1 */
#define UI_B_LFO    BTN_SEL         /* top 2 -- the four LFOs, and only those */
#define UI_B_ENV    BTN_ENV         /* top 3 -- the VCA contour */
#define UI_B_MENV   BTN_LFO         /* top 4 -- the modulation envelopes */
#define UI_B_FX     BTN_EDIT        /* top 5 */
#define UI_B_GLO    BTN_GLO         /* top 6 */
#define UI_B_SHIFT  BTN_HOME        /* bot 1 -- the modifier, nothing else */
#define UI_B_PATCH  BTN_SAVE        /* bot 2 -- HOME and SAVE, merged */
#define UI_B_MIX    BTN_ARP         /* bot 3 */
#define UI_B_MTX    BTN_SEQ         /* bot 4 -- the matrix */
#define UI_B_MUTE   BTN_PLAY        /* bot 5 */
#define UI_B_HIT    BTN_REC         /* bot 6 */

/* --- colours -------------------------------------------------------------- */
#define C_ACC    RGB(180, 140, 255)     /* the selected thing */
#define C_GREY   RGB(90, 90, 90)        /* labels */
#define C_ON     RGB(120, 230, 170)
#define C_MID    RGB(140, 140, 140)
#define C_RED    RGB(255, 60, 60)
#define C_GREEN  RGB(80, 220, 120)
#define C_BLUE   RGB(90, 160, 255)
#define C_TRACK  RGB(50, 50, 50)        /* unlit segment, inactive knob */

/* --- zones (docs/UX_DESIGN.md section 6) ---------------------------------- */
#define Y_TITLE    2
#define Y_SUBJECT  22
#define Y_RULE     42
#define Y_LABEL    48
#define Y_VALUE    66
#define Y_BODY     90          /* 118 px of page content */
#define Y_KEYS     208
#define COL_W      60          /* 240 / 4 knobs */

#define UI_VOICES  FD_VOICES

/* Declared early: the header and the knob row draw through this, and its
 * definition sits further down beside ui_body_clear, which invalidates it. */
static void draw_text_cached(uint8_t slot, int32_t x, int32_t y, int32_t w,
                             const felucca_font_t *f, const char *s,
                             uint16_t col, int align);

/* THE OTHER TWO CACHES, declared here for the same reason: ui_body_clear
 * has to drop all three and it is defined above the two that were added
 * last. A cache that survives the clear that painted over it is a page
 * that draws correctly or blankly depending on what the previous page
 * happened to be showing. */
static void ui_bar_reset(void);
static void ui_pic_reset(void);
/* Used by the ADSR body, which sits above the definition. Without this
 * declaration C invents `extern int ui_pic_changed()` at the first call and
 * the real one then collides with it. */
static int  ui_pic_changed(uint32_t sig);

/* The USB capture endpoint's state row. Defined far below beside the other
 * drawing helpers, used by the BENCH page far above it -- it moved there
 * from HOME and the two are at opposite ends of this file. */
static void ui_draw_uac(int32_t y);

/* --- blitting without going deaf ------------------------------------------
 *
 * ui_pump drains the MIDI queue from inside lcd_sync, which is what lets a
 * repaint stop making the instrument deaf. The hole that leaves -- lcd_sync
 * yields once per transfer, so a long transfer is a long silence -- is now
 * closed in lcd.c, where LCD_CHUNK caps every lcd_data at 1024 bytes.
 *
 * This file used to carry that cap itself, as eight-row bands around the
 * three tall canvases. It was in the wrong place and it fixed the wrong
 * paths: the measured gap stayed at 5.555 ms with nobody touching the
 * instrument, because the biggest transfer on the boot page is not a canvas
 * at all but a draw_text_box cell -- HOME's CPU/REC rows, 234 x 16, 7488
 * bytes, repainted by ui_tick twenty times a second. A per-call-site cap
 * only ever covers the call sites someone thought of.
 *
 * So the bands are gone and these are plain blits again. Nothing here needs
 * to know how big a transfer is allowed to be. */

/* --- small text helpers ---------------------------------------------------
 * There is no stdio here. These are the whole of our string formatting. */

static void ui_str(char *s, uint32_t *i, const char *p)
{
    while (*p) s[(*i)++] = *p++;
}

/* Zero-padded to three digits, so a column of values does not change width as
 * it crosses 100 -- a number that shifts sideways reads as a number that is
 * doing more than it is. */
static void ui_u8(uint8_t v, char *s)
{
    s[0] = (char)('0' + v / 100u);
    s[1] = (char)('0' + (v / 10u) % 10u);
    s[2] = (char)('0' + v % 10u);
    s[3] = 0;
}

/* 1..4 digits, UNPADDED, and advancing the caller's cursor.
 *
 * ui_u8 above pads to three so a column keeps its width; this one is for a
 * figure read once and compared against a number you already have in mind,
 * where "0360" reads as a field width rather than a frequency. It also has
 * to reach past 255: the PLL multiplier field is 268. */
static void ui_unum(uint32_t v, char *s, uint32_t *i)
{
    char b[10];
    uint32_t n = 0;

    if (!v) { s[(*i)++] = '0'; return; }
    while (v && n < sizeof b) { b[n++] = (char)('0' + v % 10u); v /= 10u; }
    while (n) s[(*i)++] = b[--n];
}

static void ui_i16(int32_t v, char *s)
{
    uint32_t i = 0;
    uint32_t m = (uint32_t)(v < 0 ? -v : v);
    s[i++] = (char)(v < 0 ? '-' : '+');
    if (m >= 100u) s[i++] = (char)('0' + m / 100u);
    s[i++] = (char)('0' + (m / 10u) % 10u);
    s[i++] = (char)('0' + m % 10u);
    s[i] = 0;
}

/* --- real units -----------------------------------------------------------
 *
 * `072` tells a player nothing. The engine has always known these are
 * 1.0 kHz and 253 ms -- the generators compute them, print them in their
 * header comments, and then threw them away. Now they ship the numbers too,
 * so the screen reads them out of the same tables the DSP runs on and cannot
 * promise a value the engine does not deliver.
 *
 * --- THE COLUMN IS EXACTLY SEVEN CHARACTERS -------------------------------
 *
 * FONT_S is MONOSPACE at 8 px -- FONT_S_ADV is 8 for every glyph in the
 * generated table, whatever the "proportional" in felucca_font_t's comment
 * suggests -- and COL_W is 60. So seven fit and the eighth is clipped.
 *
 * That number is the whole of the layout budget here, and it is why the
 * fine-edit display used to be broken: it appended ".37" to an ALREADY
 * FORMATTED value, so "12.5k" became "12.5k.37" -- eight characters with
 * two decimal points in them, clipped to "12.5k.3".
 *
 * --- WHERE A FRACTION GOES ------------------------------------------------
 *
 * The rule, and it is the whole fix:
 *
 *   A FRACTION OF A *STEP* IS ONLY EVER SHOWN ON A VALUE THAT HAS NO UNIT
 *   OF ITS OWN. Where there is a real unit, the fraction goes INSIDE it.
 *
 * "064.37" on TIMBRE is honest -- a step is the only unit TIMBRE has. The
 * same suffix on a cutoff was not: a cutoff's unit is the hertz, the engine
 * already resolves it to 1/128 of a semitone (0.78 cents, measured), and
 * what the player wants to read is the frequency that gesture produced, not
 * how far between two table entries it landed.
 *
 * --- WHY FOUR SIGNIFICANT FIGURES -----------------------------------------
 *
 * Because three cannot show a fine edit. A 1/128-semitone step at 1 kHz is
 * half a hertz: invisible in "1.0k", one digit in "1046Hz". Four figures
 * plus a two-character unit is exactly the seven available.
 */

/* FOUR SIGNIFICANT FIGURES, THEN A UNIT.
 *
 * `milli` is the quantity in THOUSANDTHS of `unit` -- fine enough for every
 * control on the instrument and still inside uint32 at the top of the range
 * (19.9 kHz is 19,900,000).
 *
 *   9531 ms   -> "9.531s"    253400 um -> "253.4ms"
 *   1046500   -> "1046Hz"    13430     -> "13.43Hz"
 *
 * The decimal point moves so the digit count does not, which is what keeps
 * a column of values from changing width as it crosses a power of ten -- the
 * same reason ui_u8 zero-pads. */
static void ui_sig4(uint32_t milli, const char *unit, char *s)
{
    uint32_t i = 0, whole = milli / 1000u, d, frac, dp;

    if (whole >= 1000u)     { dp = 0u; frac = 0u; }
    else if (whole >= 100u) { dp = 1u; frac = (milli / 100u) % 10u; }
    else if (whole >= 10u)  { dp = 2u; frac = (milli / 10u) % 100u; }
    else                    { dp = 3u; frac = milli % 1000u; }

    d = 1u;
    while (whole / d >= 10u) d *= 10u;
    while (d) { s[i++] = (char)('0' + (whole / d) % 10u); d /= 10u; }

    if (dp) {
        s[i++] = '.';
        d = dp == 1u ? 1u : (dp == 2u ? 10u : 100u);
        while (d) { s[i++] = (char)('0' + (frac / d) % 10u); d /= 10u; }
    }
    while (*unit) s[i++] = *unit++;
    s[i] = 0;
}

/* A SIGNED quantity with one decimal and a unit: "+7.5C", "-12.0C". Used
 * where the value is centred rather than absolute, so the sign carries
 * meaning and must never be dropped. */
static void ui_sig1_signed(int32_t tenths, const char *unit, char *s)
{
    uint32_t i = 0, m = (uint32_t)(tenths < 0 ? -tenths : tenths), d;

    s[i++] = (char)(tenths < 0 ? '-' : '+');
    d = 1u;
    while ((m / 10u) / d >= 10u) d *= 10u;
    while (d) { s[i++] = (char)('0' + ((m / 10u) / d) % 10u); d /= 10u; }
    s[i++] = '.';
    s[i++] = (char)('0' + m % 10u);
    while (*unit) s[i++] = *unit++;
    s[i] = 0;
}

/* --- every one of these is now a CALL, not a conversion -------------------
 *
 * There used to be five formatters here, each with the knob-to-quantity map
 * for its own kind written into it: a note-to-hertz table, an interpolation
 * over fm1_env_ms[], a second one over fm1_env_a[], a third over
 * fm1_lfo_mhz[] and a read of fm1_fx_delay_q8 -- five quantities, five
 * units, five interpolators. The screen was the only thing on the instrument
 * that could reach any of them.
 *
 * They are one function in dsp/engine/fm1_quant.h now, because the DESCRIPTOR
 * has to publish the same numbers and a second copy of a conversion is a
 * second number: "540 ms" on a plugin that is really 118 ms on the device is
 * a lie with a unit on it. What is left below is formatting -- where the
 * decimal point goes, whether to say seconds or milliseconds, four
 * significant figures in seven characters -- which is the panel's business
 * and nobody else's. See fm1_quant.h for why the canonical units are
 * micro-milliseconds and milli-hertz rather than the obvious ones.
 */

/* A TIME, in MICRO-milliseconds -- thousandths of a millisecond, which is
 * what ui_sig4 wants and what lets a fine edit move a digit. */
static void ui_ms_val(uint32_t um, char *s)
{
    if (um >= 1000000u) ui_sig4(um / 1000u, "s", s);
    else                ui_sig4(um, "ms", s);
}

/* A CUTOFF, FROM ITS Q8 ACCUMULATOR RATHER THAN ITS BYTE.
 *
 * The byte can only name a whole semitone, which made the screen quantise a
 * control the ENGINE does not: fm1_tpt_g interpolates within the semitone
 * and the filter reads `acc >> 1`, so the real resolution is 1/128 of a
 * semitone, 0.78 cents. */
static void ui_hz(int32_t q8, char *s)
{
    uint32_t hzm = (uint32_t)fm1_quant_q8(K_HZ, 0, 127, q8);

    if (hzm >= 10000000u) ui_sig4(hzm / 1000u, "k", s);   /* 10 kHz and up */
    else                  ui_sig4(hzm, "Hz", s);
}

/* An envelope segment. `hold` picks the HOLD table rather than the settle
 * one -- see fm1_quant.h: they differ by a factor of 4.6 and the panel used
 * to get it right for one of the five knobs that ask. */
static void ui_ms(int32_t q8, uint8_t hold, char *s)
{
    ui_ms_val((uint32_t)fm1_quant_q8(K_MS, hold, 127, q8), s);
}

/* An LFO rate. Below 1 Hz it is shown as the CYCLE LENGTH, because that is
 * how it is used here -- "a ten-second sweep" is a thing a player decides,
 * "0.1 Hz" is a thing they then have to divide. */
static void ui_rate(int32_t q8, char *s)
{
    uint32_t mhz = (uint32_t)fm1_quant_q8(K_RATE, 0, 127, q8);

    /* milli-hertz IS thousandths of a hertz, so ui_sig4 takes it directly. */
    if (mhz >= 1000u) ui_sig4(mhz, "Hz", s);
    else              ui_sig4(1000000u / (mhz ? mhz : 1u), "s", s);
}

/* A DELAY time. The anchors are fm1_fx_delay_tab[], the table the engine's
 * own fm1_fx_delay_q8 interpolates between, so the tap and the number are
 * one mapping. */
static void ui_dms(int32_t q8, char *s)
{
    ui_ms_val((uint32_t)fm1_quant_q8(K_DMS, 0, 127, q8), s);
}

/* THE DELAY'S SPREAD, as the division of TIME the right tap lands on:
 * "T/1.0" is both taps together, "T/2.0" is the ping-pong, "T/4.0" is the
 * top of the knob, and every value between is a real place the tap sits.
 *
 * NOT a percentage. This slot was MODE and printed SINGLE / PNGPNG / DUAL,
 * which was true of three positions and is a lie about a sweep; and the
 * obvious replacement -- the knob's own 0..100% -- would have read 0% at
 * the end of the knob where the two taps are TOGETHER, i.e. backwards from
 * the control's name. The division is what the player is placing and it is
 * what the loop is running on, the way K_ROOM and K_FXPOLE print through
 * fm1_fx_room and fm1_fx_poles.
 *
 * AND NOT "T/1.5" ANY MORE. A decimal denominator is exact and is not how
 * anybody counts a rhythm; the owner asked for the fraction a delay plugin
 * would show. So it reads "1/2", "2/3", "3/4" -- with a leading '~' on
 * every position that is not exactly the fraction named, because the knob
 * is still 128 continuous places and most of them are not. The marker is
 * the point: an unmarked approximation is the lie K_CENTS and K_SLEW exist
 * to refuse. fm1_fx_dly_spread_str is the one formatter, shared with the
 * descriptor the plugin reads, so both surfaces spell it the same. */
static void ui_spread(uint8_t knob, char *s)
{
    fm1_fx_dly_spread_str(knob & 127u, s);
}

/* WHAT IS LOADED IN AN EFFECT CHANNEL.
 *
 * Three places have to resolve a slot's meaning from the channel's TYPE --
 * the FX page's label, the FX page's display kind, and now a matrix target
 * that names an FX slot -- and they were three copies of the same two-line
 * read. One function, so a target and the knob it points at can never
 * disagree about what is loaded. */
static uint8_t ui_fx_type(uint8_t n)
{
    return (uint8_t)(fm1_drone_get_global((uint16_t)FD_G_FX(n, FD_G_FX_TYPE))
                     % FX_NTYPES);
}

/* AND WHICH ROOM IT IS IN, raw 0..127 as the knob reads.
 *
 * The TYPE is no longer enough to say what a slot is CALLED. On a reverb,
 * DAMP is inert in the SHIMMER room (the damping is pinned) and SHIMMR is
 * inert in every other room (there is no shifter), so fm1_fx_pname takes the
 * room as well -- see fm1_route.h for why the answer is a dash rather than a
 * change to the engine. Slot 1 is ROOM for every reverb, which is G_FX_P(2):
 * the P numbers on the panel are one-based and the slot indices are not. */
static uint8_t ui_fx_room(uint8_t n)
{
    return (uint8_t)fm1_drone_get_global((uint16_t)G_FX(n, G_FX_P(2)));
}

/* AND WHETHER IT IS FOLLOWING THE CLOCK, raw 0..127 as the knob reads.
 *
 * The third of the same two-line read, for the same reason as the first
 * two: once the answer changes what a control is CALLED or what unit it is
 * in, every surface that draws it has to get the answer from one place. A
 * synced delay's TIME is a subdivision rather than a duration, so the FX
 * page, the descriptor and the matrix all need this and must agree.
 *
 * ui_fx_sync_of() answers the same question from a global ID, by walking
 * the channels to find which one owns it. This takes the channel directly,
 * which is what a caller that already has one should use. */
static uint8_t ui_fx_sync(uint8_t n)
{
    return (uint8_t)fm1_drone_get_global((uint16_t)G_FX(n, G_FX_P(6)));
}

/* A MATRIX TARGET -- "V2 F1CUT", "ALL PITCH", "FX3 DECAY", "MIX2 LVL",
 * "MASTER".
 *
 * Composed from fm1_modtgt_decode rather than read out of a table of a
 * hundred strings, because that table would be a hundred chances to get
 * out of step with the enum beside it. The engine owns the layout; this only
 * knows how to spell what the decoder returns.
 *
 * AN FX TARGET NAMES ITS PARAMETER, not its position. There is no fixed
 * name for slot 2 -- it is DECAY on a reverb, FEEDBK on a delay, BITS on a
 * crusher -- so the only label that is true is the one the FX page already
 * draws, FM1_FX_PN indexed by the CHANNEL'S OWN TYPE. The suffix list that
 * used to sit in fm1_params.h read "P1"/"P2"/"MIX" for every type and every
 * channel, which told the player nothing and, while ModPushGlobals was off
 * by one slot, was not even describing the right parameter.
 *
 * Short on purpose. It shares a knob column with three other values and a
 * row of a thirty-two line table, and "VOICE 2 FILTER 1 CUTOFF" fits
 * neither. The category letter plus a number is how a patchbay has always
 * labelled its jacks. */
static void ui_modtgt(uint8_t t, char *s)
{
    fm1_modtgt_t d = fm1_modtgt_decode(t);
    uint32_t i = 0;

    switch (d.cat) {
    case MTC_VOICE: {
        s[i++] = 'V';
        s[i++] = (char)('1' + d.inst);
        s[i++] = ' ';
        /* A SLOT DESTINATION NAMES THE PARAMETER, NOT THE SLOT -- the same
         * complaint as "FX1 P2", one level in. The fallbacks in
         * FM1_MDEST_NAME can only say "S1P1" and "S1P2", because the ALL row
         * spans three voices that may hold three different slot types; a
         * VOICE row knows which type is loaded, so it spells what that slot's
         * knob is actually called.
         *
         * "V2 S1TUNE", "V2 S1FEEDBK" -- the unit number then the parameter,
         * which is how F1CUT and F2CUT already read. Resolved from THAT
         * VOICE'S slot type, the way the slot's own knob label is, out of
         * FM1_SLOT_P1 or FM1_SLOT_P2 according to which half the row moves.
         * An empty slot keeps the dashes rather than borrowing a name from
         * nothing. */
        if (d.sub == MD_SL1P1 || d.sub == MD_SL2P1 ||
            d.sub == MD_SL1P2 || d.sub == MD_SL2P2) {
            int p2 = (d.sub == MD_SL1P2 || d.sub == MD_SL2P2);
            uint8_t sn = (uint8_t)((d.sub == MD_SL1P1 ||
                                    d.sub == MD_SL1P2) ? 0 : 1);
            uint8_t st = (uint8_t)(fm1_drone_get_param(
                             d.inst, (uint8_t)P_SL(sn, P_SL_TYPE))
                         % SL_NTYPES);
            const char *nm = p2 ? FM1_SLOT_P2[st] : FM1_SLOT_P1[st];
            s[i++] = 'S';
            s[i++] = (char)('1' + sn);
            /* AN EMPTY SLOT, handled the way an unused FX slot is below and
             * for the reason that only arrived with P2: FM1_SLOT_P1[SL_OFF]
             * and FM1_SLOT_P2[SL_OFF] are both "----", so while a slot had
             * one destination the dashes were unambiguous and now they are
             * two different targets spelled identically -- and the player is
             * CHOOSING between them here. "S1-P1-" and "S1-P2-" keep which
             * half it is while still saying the slot holds nothing. Load a
             * type and the row renames itself. */
            if (nm[0] == '-') {
                s[i++] = '-';
                s[i++] = 'P';
                s[i++] = p2 ? '2' : '1';
                s[i++] = '-';
            } else {
                ui_str(s, &i, nm);
            }
        } else {
            ui_str(s, &i, FM1_MDEST_NAME[d.sub]);
        }
        break;
    }
    /* ALL spelled out, not "V*". It is the one target that does something
     * no other row can, and a row that reaches the whole instrument should
     * not look like a typo for a voice number. */
    case MTC_ALL:
        ui_str(s, &i, "ALL ");
        ui_str(s, &i, FM1_MDEST_NAME[d.sub]);
        break;
    case MTC_FX: {
        const char *nm = fm1_fx_pname(ui_fx_type(d.inst), d.sub,
                                      ui_fx_room(d.inst));
        ui_str(s, &i, "FX");
        s[i++] = (char)('1' + d.inst);
        s[i++] = ' ';
        /* A SLOT THE LOADED TYPE DOES NOT USE. FM1_FX_PN spells those
         * "----" and the FX page greys them; a target cannot borrow that
         * exactly, because the player is CHOOSING one here and four
         * identical rows of dashes would be unpickable. So the same
         * dashes, with the slot number kept between them: "FX1 -P7-" says
         * which slot it is and that the effect in that channel has nothing
         * on it. Load a type that does and the row renames itself. */
        if (nm[0] == '-') {
            s[i++] = '-';
            s[i++] = 'P';
            if (d.sub + 1 >= 10) s[i++] = (char)('0' + (d.sub + 1) / 10);
            s[i++] = (char)('0' + (d.sub + 1) % 10);
            s[i++] = '-';
        } else {
            ui_str(s, &i, nm);
        }
        break;
    }
    case MTC_MIX:
        ui_str(s, &i, "MIX");
        s[i++] = (char)('1' + d.inst);
        s[i++] = ' ';
        ui_str(s, &i, FM1_MTMIX_NAME[d.sub]);
        break;
    case MTC_GLOBAL:
        ui_str(s, &i, FM1_MTGLO_NAME[d.sub]);
        break;
    /* THE MODULATORS. "LFO2 RATE", "EN3 DEC", "VCA1 ATK" -- the same unit
     * number plus parameter form as the voice and FX rows, and the suffix
     * is the word that unit's own page uses so the target and the knob it
     * moves are spelled identically.
     *
     * Nothing here is dynamic: an LFO control is a RATE whatever the LFO
     * is doing, unlike an FX slot whose name follows the loaded TYPE. So
     * these need no live lookup and the MODTGT set's BR_EF_DYNAMIC flag is
     * still carried by the FX and voice-slot members alone. */
    case MTC_LFO:
        ui_str(s, &i, "LFO");
        s[i++] = (char)('1' + d.inst);
        s[i++] = ' ';
        ui_str(s, &i, FM1_MTLFO_NAME[d.sub]);
        break;
    case MTC_ENV:
        ui_str(s, &i, "EN");
        s[i++] = (char)('1' + d.inst);
        s[i++] = ' ';
        ui_str(s, &i, FM1_MTEN_NAME[d.sub]);
        break;
    /* "VCA1", not "V1 ATK": a V1 prefix is already taken by the sixteen
     * per-voice destinations above, and "V1 ATK" beside "V1 LEVEL" would
     * read as another of them rather than as the envelope behind it. */
    case MTC_VCA:
        ui_str(s, &i, "VCA");
        s[i++] = (char)('1' + d.inst);
        s[i++] = ' ';
        ui_str(s, &i, FM1_MTVCA_NAME[d.sub]);
        break;
    default:
        ui_str(s, &i, "---");
        break;
    }
    s[i] = 0;
}

/* A CRUSH sample rate, read from the table the downsampler itself counts
 * with so the screen cannot claim a rate the effect does not run at. */
static void ui_srate(uint8_t knob, char *s)
{
    uint32_t hz = (uint32_t)fm1_quant_at(K_SRATE, 0, knob);
    /* hz IS thousandths of a kHz, so the k branch needs no rescaling. */
    if (hz >= 10000u) ui_sig4(hz, "k", s);
    else              ui_sig4(hz * 1000u, "Hz", s);
}

/* A CRUSH word length. The same expression the engine quantises with --
 * fm1_crush_step() turns this count into the step. */
static void ui_bits(uint8_t knob, char *s)
{
    ui_sig4((uint32_t)fm1_quant_at(K_BITS, 0, knob) * 1000u, "b", s);
}

static const char *const UI_NOTE[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

static void ui_note_text(uint8_t n, char *s)
{
    const char *p = UI_NOTE[n % 12u];
    uint32_t i = 0;
    while (*p) s[i++] = *p++;
    if (n >= 12u) s[i++] = (char)('0' + n / 12u - 1u);
    s[i] = 0;
}

/* --- state ---------------------------------------------------------------- */

static fm1_nav_t ui_nav;
static uint32_t  ui_shift;          /* SHIFT held right now */

/* Which voice the keys, the OCT buttons and MUTE act on: the Subject of the
 * page you are looking at -- except on pages whose Subject is something else
 * (an FX channel, an EQ band), where it stays the last voice you chose. That
 * is the whole reason the selectors are per KIND rather than one cursor. */
static uint8_t ui_voice(void) { return ui_nav.sel[SUBJ_VOICE]; }

/* DOES THE PAGE ON SCREEN SHOW A NOTE? Asked by the MIDI service to decide
 * whether an arriving note has to cost a repaint.
 *
 * It used to be `menu == M_HOME`, which was true while HOME was a menu of
 * one page and exactly one page drew a note. Both halves of that have
 * changed: HOME is a PAGE of the PATCH menu now, and PITCH draws the notes
 * too -- it has to, because it is built on them.
 *
 * Asked of the BODY rather than the menu for the reason fm1_pages.h gives
 * against inference: a test on the menu is a test on which button was
 * pressed, and what matters here is what is being drawn. The keyboard strip
 * updates itself from `lit != lit_drawn` on every page, so everywhere else
 * a note still costs no repaint at all. */
static int ui_page_shows_note(void)
{
    uint8_t b = fm1_nav_page(&ui_nav)->body;
    return b == PB_HOME || b == PB_PITCH;
}

/* --- reading and writing a parameter --------------------------------------
 *
 * One pair of functions for both scopes, so every page edits the same way and
 * no caller has to know whether it is looking at a voice or a global. */

/* Does this knob carry a fraction? Asked of whichever table the page is
 * editing, because fine editing is a property of the PARAMETER, not of
 * which of the two tables it happens to live in -- it was voice-only, which
 * left the rack's cutoff on whole steps while the identical filter in a
 * voice had sub-step resolution. */
static int ui_has_fine(int id)
{
    if (id == PG_NONE) return 0;
    return fm1_page_scope(&ui_nav) == SCOPE_GLOBAL
         ? fm1_drone_has_fine_global((uint16_t)id)
         : fm1_drone_has_fine((uint8_t)id);
}

static uint8_t ui_get(int id)
{
    if (id == PG_NONE) return 0;
    if (fm1_page_scope(&ui_nav) == SCOPE_GLOBAL)
        return fm1_drone_get_global((uint16_t)id);
    return fm1_drone_get_param(ui_voice(), (uint8_t)id);
}

/* THE WHOLE VALUE, byte and fraction, as the engine holds it.
 *
 * Everything with a real unit is formatted from THIS rather than from the
 * byte. The display used to take the byte and then apologise for it with a
 * ".37" suffix bolted onto the end of an already-formatted string -- which
 * made "12.5k" into "12.5k.37", eight characters in a seven-character
 * column, with two decimal points and a fraction-of-a-step stapled to a
 * frequency.
 *
 * A parameter with no fine layer reports its byte shifted up, so callers
 * need no special case and a control that cannot hold a fraction simply
 * has one of zero. */
static int32_t ui_get_q8(int id)
{
    if (id == PG_NONE) return 0;
    if (!ui_has_fine(id)) return (int32_t)ui_get(id) << 8;
    return ((int32_t)ui_get(id) << 8)
         | (int32_t)(fm1_page_scope(&ui_nav) == SCOPE_GLOBAL
                     ? fm1_drone_get_fine_global((uint16_t)id)
                     : fm1_drone_get_fine(ui_voice(), (uint8_t)id));
}

static void ui_set(int id, uint8_t val)
{
    if (id == PG_NONE) return;
    if (fm1_page_scope(&ui_nav) == SCOPE_GLOBAL)
        fm1_drone_set_global((uint16_t)id, val);
    else
        fm1_drone_set_param(ui_voice(), (uint8_t)id, val);
}

/* The rule and the arithmetic live in fm1_pages.h so they can be tested;
 * this is only the clock and the per-encoder state. */
static fm1_accel_t ui_acc[8];

static int32_t ui_accel(uint8_t enc, int32_t e, const fm1_pdef_t *d)
{
    if (enc >= 8u) return e;
    return fm1_enc_accel(&ui_acc[enc], fm1_ms, e, d ? d->max : 127u);
}

static void ui_nudge(int id, int32_t delta)
{
    const fm1_pdef_t *d = fm1_page_def(&ui_nav, id);
    int32_t x;

    if (!d) return;

    /* A parameter that can hold a fine offset goes through the engine's own
     * snap, which rounds to the coarse grid IN THE DIRECTION OF TRAVEL.
     *
     * Doing it here instead would be subtly wrong downwards: ui_get()
     * truncates, so from 64 + 90/256 a click down reads 64 and lands on 63 --
     * skipping the grid point it was sitting just above. Up happens to be
     * right by accident. The engine knows the fraction; this does not. */
    if (ui_has_fine(id)) {
        if (fm1_page_scope(&ui_nav) == SCOPE_GLOBAL)
            fm1_drone_nudge_global((uint16_t)id, delta, 1);
        else
            fm1_drone_nudge_param(ui_voice(), (uint8_t)id, delta, 1);
        return;
    }

    x = (int32_t)ui_get(id) + delta;
    if (x < 0) x = 0;
    if (x > (int32_t)d->max) x = (int32_t)d->max;
    ui_set(id, (uint8_t)x);
}

/* --- formatting a value ---------------------------------------------------
 *
 * The kind comes from fm1_params.h, so the screen, the MIDI CC and the patch
 * byte are driven by one declaration. A parameter cannot be shown one way and
 * automated another.
 */
/* The KIND a parameter is displayed as, which for the slots and the effect
 * channels depends on what is loaded in them.
 *
 * A control centred on 64 that is drawn as a plain 0..127 reads as if 64
 * were "half" when it means "none", and a centre detent the display does
 * not admit exists is a detent nobody can find. The slots' TUNE, OFFSET,
 * BIAS and FEEDBACK are all centred, and so is an effect's WIDTH. */
static uint8_t ui_kind(int id, const fm1_pdef_t *d)
{
    uint8_t n;

    if (fm1_page_scope(&ui_nav) == SCOPE_VOICE) {
        for (n = 0; n < FM1_SLOTS; n++) {
            uint8_t t = fm1_drone_get_param(ui_voice(),
                            (uint8_t)P_SL(n, P_SL_TYPE)) % SL_NTYPES;
            if (id == P_SL(n, P_SL_P1))
                return FM1_SLOT_P1_BIP[t] ? (uint8_t)K_BIP : d->kind;
            if (id == P_SL(n, P_SL_P2))
                return FM1_SLOT_P2_BIP[t] ? (uint8_t)K_BIP : d->kind;
        }
    } else {
        for (n = 0; n < FM1_FX_CHANS; n++) {
            uint8_t t = ui_fx_type(n);
            /* The whole kind, not just "is it bipolar". An effect's CUTOFF
             * is a MIDI note like every other cutoff in the instrument and
             * is now printed in hertz; CRUSH's two knobs are a sample rate
             * and a word length and are printed as those. */
            /* One indexed lookup, not sixteen compares: the slot number falls

             * straight out of the parameter's offset within the channel. */

            {

                int off = id - G_FX(n, 0);

                if (off >= G_FX_P1 && off < G_FX_P1 + FM1_FX_NPARM)

                    return FM1_FX_PKIND[t][off - G_FX_P1];

            }
        }
    }
    return d->kind;
}

/* The ROOM knob of whichever effect channel owns `id`, as a raw 0..127.
 *
 * K_RVSEC is the first display kind whose value depends on a SIBLING slot
 * rather than only on its own knob, and the reason is physical: the rooms
 * are different loop lengths, so the same DECAY is a different time in each
 * of them. The lookup is the same walk ui_kind and ui_label already do to
 * find the channel's TYPE -- a slot's meaning has always come from its
 * neighbours here, and this is one more neighbour.
 *
 * 64 is the fallback for the same reason fx_chan_init uses it: it is what an
 * unset slot holds, and it lands on HALL. */
static uint8_t ui_fx_room_of(int id)
{
    uint8_t n;
    for (n = 0; n < FM1_FX_CHANS; n++) {
        int off = id - G_FX(n, 0);
        if (off >= G_FX_P1 && off < G_FX_P1 + FM1_FX_NPARM)
            return ui_fx_room(n);
    }
    return 64;
}

/* IS THE DELAY THAT OWNS THIS SLOT FOLLOWING THE CLOCK?
 *
 * The SECOND slot whose reading depends on a sibling, after K_RVSEC's room
 * -- and the first where the sibling changes the UNIT rather than the
 * scale. TIME is milliseconds when this is off and a note value when it is
 * on; see fm1_route.h for why the pair is split that way round.
 *
 * Same walk as ui_fx_room_of. An id that is not an FX slot answers 0, which
 * reads as "not synced" and leaves the control showing its own unit -- the
 * honest answer for a knob that is not a delay's. */
static uint8_t ui_fx_sync_of(int id)
{
    uint8_t n;
    for (n = 0; n < FM1_FX_CHANS; n++) {
        int off = id - G_FX(n, 0);
        if (off >= G_FX_P1 && off < G_FX_P1 + FM1_FX_NPARM)
            return (uint8_t)fm1_drone_get_global(
                       (uint16_t)G_FX(n, G_FX_P(6)));
    }
    return 0;
}

/* THE SAME QUESTION FOR AN LFO'S RATE KNOB.
 *
 * K_RATE is not the LFOs' alone -- the chorus has one -- so this matches the
 * four global LFO RATE ids exactly and answers 0 for everything else, which
 * leaves every other rate knob printing a frequency. */
static uint8_t ui_lfo_sync_of(int id)
{
    uint8_t n;
    for (n = 0; n < FM1_LFOS; n++)
        if (id == (int)G_LFO(n, G_LFO_RATE))
            return (uint8_t)fm1_drone_get_global(
                       (uint16_t)G_LFO(n, G_LFO_SYNC));
    return 0;
}

static void ui_fmt(int id, char *out)
{
    const fm1_pdef_t *d = fm1_page_def(&ui_nav, id);
    uint32_t i = 0;
    uint8_t v, kind;
    int32_t q8;

    out[0] = 0;
    if (!d) { ui_str(out, &i, "--"); out[i] = 0; return; }
    v = ui_get(id);
    /* THE WHOLE VALUE. Every case below that has a real unit formats from
     * this; the enums and the unitless ones keep using `v`. */
    q8 = ui_get_q8(id);
    kind = ui_kind(id, d);      /* resolved once: it walks the slots and the
                                 * rack to answer, and the enum group below
                                 * needs the same answer the switch took */

    switch (kind) {
    /* UNITLESS, so a fraction of a STEP is exactly the right thing to show
     * -- this is the case the old suffix was right about and then applied
     * everywhere else as well. One decimal, and only where a fraction can
     * exist at all, so an ordinary control is unchanged. */
    case K_BIP:
        if (ui_has_fine(id))
            ui_sig1_signed(fm1_quant_q8(K_BIP, 0, d->max, q8), "", out);
        else
            ui_i16(fm1_quant_at(K_BIP, 0, v) / 10, out);
        break;
    /* The shape of a segment, by name: LIN in the middle, LOG below it and
     * EXP above. Through the engine's own mapping so the word on the screen
     * and the curve in the audio change at the same knob position. */
    case K_CURVE: {
        int32_t s = fm1_quant_at(K_CURVE, 0, v), m;
        if (!s) { ui_str(out, &i, "LIN"); out[i] = 0; break; }
        ui_str(out, &i, s > 0 ? "EXP " : "LOG ");
        m = s > 0 ? s : -s;
        if (m >= 100) out[i++] = (char)('0' + m / 100);
        if (m >= 10)  out[i++] = (char)('0' + (m / 10) % 10);
        out[i++] = (char)('0' + m % 10);
        out[i] = 0;
        break;
    }
    /* Cents, with the unit on screen. These two used to share K_BIP's line,
     * which printed the raw offset and let the label call it cents -- so
     * DETUNE read +63 while the oscillator moved 49. A number with a unit
     * attached is a promise, and this one was not being kept. */
    /* CENTS ARE A REAL UNIT, so the fraction goes inside them: "+7.5C",
     * not "+007C.37". DETUNE is the control this matters most on -- a few
     * cents is the whole sound of a detuned drone, and the beat period it
     * produces is now drawn on the PITCH page beside it. */
    case K_CENTS:
        if (ui_has_fine(id)) {
            ui_sig1_signed(fm1_quant_q8(K_CENTS, d->def, d->max, q8), "C", out);
        } else {
            ui_i16(fm1_quant_at(K_CENTS, d->def, v) / 10, out);
            i = 0;
            while (out[i]) i++;
            out[i++] = 'C';
            out[i] = 0;
        }
        break;
    case K_OCT:
        ui_i16(fm1_quant_at(K_OCT, d->def, v), out);
        break;
    case K_HZ:
        ui_hz(q8, out);
        break;
    /* HOLD counts samples where the others settle exponentially, so it is
     * timed from a different quantity -- and the question is asked by SCOPE
     * AND INDEX, not `id == P_HOLD`. That compare was a VOICE index, so it
     * was false for all four MODULATION envelopes' HOLD knobs and the MENV
     * page printed their hold as a settle time: 4.6x too long, on every one
     * of them, for as long as those envelopes have existed. */
    case K_MS:
        ui_ms(q8, fm1_quant_ms_ctx(fm1_page_scope(&ui_nav) == SCOPE_VOICE,
                                   (uint16_t)id), out);
        break;
    /* AN LFO'S RATE READS AS A NOTE VALUE WHILE IT IS SYNCED, and as a
     * frequency the rest of the time. One knob, two units, and the unit
     * shown is the one the engine is actually using -- fm1_drone.cc takes
     * the subdivision off this same byte. */
    case K_RATE:
        if (fm1_fx_sync_on(ui_lfo_sync_of(id))) {
            ui_str(out, &i, FM1_SY_NAME[fm1_sy_from_knob(v)]);
            out[i] = 0;
        } else {
            ui_rate(q8, out);
        }
        break;
    case K_SRATE:
        ui_srate(v, out);
        break;
    case K_BITS:
        ui_bits(v, out);
        break;
    /* THE DELAY'S TIME, in milliseconds or in notes depending on the SYNC
     * slot beside it. This is the knob the owner asked for: "when it's on,
     * time should show the actual division/note length of the delay". */
    case K_DMS:
        if (fm1_fx_sync_on(ui_fx_sync_of(id))) {
            ui_str(out, &i, FM1_SY_NAME[fm1_sy_from_knob(v)]);
            out[i] = 0;
        } else {
            ui_dms(q8, out);
        }
        break;
    /* EVERY PLAIN ENUMERATION, through the one resolver.
     *
     * These were thirteen cases, each indexing its own name array with its
     * own clamp -- `v % F_NMODES` here, `v < ENT_NTRIG ? ... : "?"` there,
     * and K_ONOFF spelled inline as a ternary with no array at all. The
     * descriptor dump has to spell the same members for a host, and a second
     * switch over the same kinds is a second chance to point a kind at the
     * wrong array. fm1_enum.h is the single answer and both ask it, so a
     * label on the wire and a label on this screen are one lookup.
     *
     * The clamp is uniform now: a value past the end reads "?" rather than
     * wrapping round to the first member. Nothing can reach it -- every
     * setter clamps to the parameter's max -- but "?" is the honest answer
     * where `v % N` quietly names the wrong thing.
     *
     * `inst` is the BAND, and only K_EQMODE reads it: the three EQ bands run
     * different mode lists, which is what keeps the whole EQ to one bit per
     * band. The knob column shows the band the Subject selects, which is
     * what ui_nav.sel[SUBJ_BAND] has always been here.
     *
     * K_SHAPE is deliberately NOT in this group even though it is an
     * enumeration of forty-eight: the column shows its number and the body
     * shows its name, because "WAVE PARAPHONIC" does not fit 60 px. A host
     * has no such constraint and gets the names. */
    case K_ONOFF:
    case K_FTYPE: case K_FXTYPE: case K_DEST:
    case K_LFOMODE: case K_ENTRIG: case K_LFOPOL: case K_ENVMODE:
    case K_POLES: case K_SLOT: case K_MODSRC: case K_MODCRV:
    case K_EQMODE: {
        const char *nm = fm1_enum_name(kind,
                                       (uint8_t)ui_nav.sel[SUBJ_BAND], v);
        ui_str(out, &i, nm ? nm : "?");
        out[i] = 0;
        return;
    }
    case K_PCT:
        ui_u8((uint8_t)fm1_quant_at(K_PCT, 0, v), out);
        out[3] = '%';
        out[4] = 0;
        break;
    /* AN LFO'S SLEW, as the share of the CYCLE it ramps over -- the unit the
     * control is actually defined in (fm1_lfo.h). The knob is a square
     * taper, so this is NOT v * 100 / 127: at 90 the engine ramps over
     * 50.2% of the cycle and K_PCT would have printed 70%.
     *
     * Computed from FM1_LFO_SLEW_SPAN, the same expression fm1_lfo_set_slew
     * sizes the ramp with, scaled to thousandths of a percent so ui_sig4
     * moves the point for it: "0.006%" at the bottom of the travel, "2.008%"
     * where the interesting range starts, "100.0%" at the top. Four
     * significant figures all the way down is what shows that the first
     * forty positions are forty DIFFERENT slews and not one rounded number
     * repeated. Zero reads STEP: it is not a small slew, it is the hard
     * edge, and it is bit-identical to S&H. */
    case K_SLEW:
        if (!v) { ui_str(out, &i, "STEP"); out[i] = 0; }
        else    ui_sig4((uint32_t)fm1_quant_at(K_SLEW, 0, v), "%", out);
        break;
    case K_MODTGT:
        ui_modtgt(v, out);
        break;
    /* The rack's filter slope. Through fm1_fx_poles, not v % FP_NPOLES:
     * this parameter is 0..127 like every other effect parameter, and the
     * three names are spread across it the way CRUSH's word length is. */
    case K_FXPOLE:
        ui_str(out, &i, FM1_FPOLE_NAME[fm1_fx_poles(v)]);
        out[i] = 0;
        break;
    case K_ROOM:
        ui_str(out, &i, FM1_RVROOM_NAME[fm1_fx_room(v)]);
        out[i] = 0;
        break;
    /* SYNC, A SWITCH. It had NO CASE AT ALL until now and fell through to
     * the unitless default, so the panel printed "045" for a control whose
     * every position means one of two things -- the owner's "sync is
     * somehow 0-127". It is banded rather than enumerated, like the two
     * above it, because an FX slot stays 0..127 whatever is loaded in it. */
    case K_SYNC:
        ui_str(out, &i, FM1_ONOFF_NAME[fm1_fx_sync_on(v)]);
        out[i] = 0;
        break;
    case K_RVMS:
        ui_ms_val((uint32_t)fm1_quant_at(K_RVMS, 0, v) * 1000u, out);
        break;
    /* DECAY, AS A TIME. The one slot on the panel whose value depends on
     * ANOTHER slot: a room is a loop length, and the same krt in a 127 ms
     * loop and a 347 ms one is 12.7 s of tail against 45.5. So the room is
     * fetched from the same channel, exactly the way FM1_FX_PN already
     * fetches the type to decide what this slot is CALLED.
     *
     * Centiseconds times ten, so ui_ms_val's own threshold does the
     * formatting: "560ms" at the bottom of the knob, "54.9s" at the top.
     * Both moved when the loop stopped losing an LSB a write and the
     * tails got longer -- see FM1_RV_RT60CS. */
    case K_RVSEC:
        ui_ms_val((uint32_t)fm1_quant_at(K_RVSEC,
                                         fm1_fx_room(ui_fx_room_of(id)), v)
                  * 10000u, out);
        break;
    case K_DMODE:
        ui_spread(v, out);
        break;
    case K_SHAPE:
        /* The number here, the NAME in the body: 15 characters do not fit a
         * 60 px column, and the body has room for a list. */
        ui_u8(v, out);
        break;
    /* The unitless default, and the other half of the rule: a fraction of
     * a step is shown here because a step is all TIMBRE and COLOR have.
     * "064.4" is honest; "1.0k.37" was not. */
    default:
        ui_u8(v, out);
        if (ui_has_fine(id)) {
            i = 0;
            while (out[i]) i++;
            out[i++] = '.';
            out[i++] = (char)('0' + (uint32_t)(((q8 & 255) * 10) >> 8));
            out[i] = 0;
        }
        break;
    }
}

/* The label over a knob. fm1_label_fit() trims it to the column width; that
 * rule lives in fm1_pages.h so it can be tested, because the overlap it
 * prevents was first found by looking at a photograph of a screen. Usually the parameter's own name, but the two filter
 * pages relabel CUT and RES per mode: CUT is a delay ratio in COMB and a
 * semitone offset in RESO, and a knob called CUTOFF that sets a delay ratio
 * is a knob nobody trusts. */
static const char *ui_label(int id)
{
    const fm1_pdef_t *d = fm1_page_def(&ui_nav, id);

    if (!d) return "----";

    /* A slot's P1 and P2 are a tune, an offset, a drive or a bias depending
     * on its type. "P1" on a screen is a knob nobody trusts, which is the
     * same reason the filter used to relabel CUT.
     *
     * GUARDED BY SCOPE, which it was not. These ids are indices into the
     * VOICE table, and a GLOBAL parameter that happens to share a number
     * got the slot's label: G_EN(0, G_EN_REL) is 71 and so is
     * P_SL(0, P_SL_P2), so a modulation envelope's RELEASE knob read
     * "FEEDBK". The FX block below was written with the guard; this one
     * predates it and never got one. */
    if (fm1_page_scope(&ui_nav) == SCOPE_VOICE) {
        uint8_t sn;
        for (sn = 0; sn < FM1_SLOTS; sn++) {
            uint8_t t = fm1_drone_get_param(ui_voice(),
                                            (uint8_t)P_SL(sn, P_SL_TYPE));
            if (id == P_SL(sn, P_SL_P1)) return FM1_SLOT_P1[t % SL_NTYPES];
            if (id == P_SL(sn, P_SL_P2)) return FM1_SLOT_P2[t % SL_NTYPES];
        }
    }

    /* An effect channel's P1 and P2, same argument: a rate, a drive, a
     * width or a cutoff depending on what is loaded. */
    if (fm1_page_scope(&ui_nav) == SCOPE_GLOBAL) {
        uint8_t fn;
        for (fn = 0; fn < FM1_FX_CHANS; fn++) {
            uint8_t t = ui_fx_type(fn);
            {

                int off = id - G_FX(fn, 0);

                if (off >= G_FX_P1 && off < G_FX_P1 + FM1_FX_NPARM)

                    return fm1_fx_pname(t, (uint8_t)(off - G_FX_P1),
                                        ui_fx_room(fn));

            }
        }
    }

    /* Same argument, one level up. TIMBRE and COLOR are two knobs in front of
     * forty-eight different oscillators: on VOWEL they pick a vowel and shift
     * its formants, on FM they are index and ratio, on PLUCKED they are decay
     * and pluck position. "TIMBRE 064" tells you nothing you could not have
     * guessed; "RATIO 064" tells you what you are holding. Derived from the
     * renderers -- see FM1_SHAPE_TIMBRE and docs/BRAIDS_SHAPES.md. */
    if (fm1_page_scope(&ui_nav) == SCOPE_VOICE &&
        (id == P_TIMBRE || id == P_COLOR || id == P_STRUCT)) {
        uint8_t sh = fm1_drone_get_param(ui_voice(), P_SHAPE) % FM1_NSHAPES;
        /* STRUCT is the third oscillator control and only the Plaits shapes
         * have one, so on the other forty-eight it reads `----`. The same
         * argument as the two above, one step further: a knob labelled
         * STRUCT that does nothing is worse than one that says so. */
        if (id == P_STRUCT) return fm1_shape_struct_name(sh);
        return id == P_TIMBRE ? FM1_SHAPE_TIMBRE[sh] : FM1_SHAPE_COLOR[sh];
    }

    return fm1_label_fit(d->name);
}

/* --- the fixed zones ------------------------------------------------------ */

static void ui_draw_header(void)
{
    const fm1_menu_t *m = fm1_nav_menu(&ui_nav);
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    char line[48];
    uint32_t i = 0;

    ui_str(line, &i, m->name);
    ui_str(line, &i, " - ");
    ui_str(line, &i, p->name);
    /* Unsaved work, marked. The patch is no longer written on a timer --
     * a flash erase drops the sound and a drone never stops to let it --
     * so the one thing that must not happen is losing an edit silently. */
    while (i < 20u) line[i++] = ' ';
    line[i++] = ui_patch_dirty() ? '*' : ' ';
    line[i++] = ' ';
    line[i++] = (char)('1' + ui_nav.page);
    line[i++] = '/';
    line[i++] = (char)('0' + m->npages);
    line[i] = 0;
    draw_text_cached(0, 4, Y_TITLE, 236, &FONT_S, line, C_ACC, 0);

    /* The Subject. Blank where a menu has none, rather than a stale one --
     * GLO acting on "VOICE 2" would be a lie. */
    i = 0;
    line[0] = 0;
    if (p->subject != SUBJ_NONE) {
        ui_str(line, &i, FM1_SUBJ_NAME[p->subject]);
        line[i++] = ' ';
        line[i++] = (char)('1' + ui_nav.sel[p->subject]);
        /* On the EQ page both matter: which band you are editing, and whose
         * EQ it is. Showing one without the other invites editing the wrong
         * voice's bottom end for a minute before noticing. */
        if (p->subject == SUBJ_BAND) {
            static const char *const BAND[EQ_BANDS] = { "LOW", "MID", "HIGH" };
            line[i++] = ' ';
            ui_str(line, &i, BAND[ui_nav.sel[SUBJ_BAND] % EQ_BANDS]);
            ui_str(line, &i, "   VOICE ");
            line[i++] = (char)('1' + ui_voice());
        }
        line[i] = 0;
    }

    /* WHAT ALGORITHM IS HOLDING, in the header.
     *
     * The generic body prints it, but a page with its own body returns
     * before that -- so every page with a picture (the modulator columns,
     * the ADSR curve, the mixer) had an ALGORITHM encoder that visibly did
     * something and no indication of what it had landed on. Turning WAVE
     * repainted the screen and told you nothing.
     *
     * Here it is on every page at once, beside the subject it belongs to,
     * which is also where you are already looking to see which LFO you are
     * editing. */
    {
        int alg = fm1_page_alg(&ui_nav);
        if (alg != PG_NONE) {
            char val[20];
            if (!i) i = 0;
            while (i < 18u) line[i++] = ' ';
            ui_str(line, &i, ui_label(alg));
            line[i++] = ' ';
            ui_fmt(alg, val);
            ui_str(line, &i, val);
            line[i] = 0;
        }
    }
    draw_text_cached(1, 4, Y_SUBJECT, 236, &FONT_S, line, C_MID, 0);
    lcd_fill(0, Y_RULE, 240, 1, C_GREY);
}

/* --- value as heat ---------------------------------------------------------
 *
 * The idea is JIANT FM's (juanjiant-bit, GPL-3.0, read as reference): a
 * control's value becomes a colour on a thermal ramp, so a row of knobs can
 * be read without reading it. This is our own ramp and our own code; what is
 * borrowed is the idea, and the one detail that makes it work.
 *
 * That detail: a BIPOLAR control is coloured by its DISTANCE FROM CENTRE, not
 * by its value. A pan at centre, an attenuverter at 64, an EQ gain at 0 dB
 * and a modulation depth doing nothing all go cold; deflection either way
 * heats up. So "which of these four knobs is actually doing something" is
 * answerable at a glance, which on a four-knob instrument is most of the
 * question. Ours knows which controls those are already -- K_BIP, K_CENTS and
 * K_OCT are exactly the ones centred on their default.
 *
 * Seven stops, indigo through to white, interpolated in RGB565.
 */
static uint16_t ui_heat(uint32_t q)             /* q: 0..1000 */
{
    static const uint8_t H[7][3] = {
        {  56,  58, 120 },      /* indigo: at rest */
        { 120,  70, 180 },      /* violet */
        { 220,  60, 110 },      /* red    */
        { 250, 120,  40 },      /* orange */
        { 250, 190,  60 },      /* amber  */
        { 255, 230, 160 },      /* cream  */
        { 255, 255, 255 }       /* white: at the stop */
    };
    uint32_t i, f, r, g, b;

    if (q > 1000u) q = 1000u;
    i = (q * 6u) / 1000u;                        /* which of the six spans */
    if (i > 5u) i = 5u;
    f = (q * 6u) - i * 1000u;                    /* 0..1000 within it */
    r = ((uint32_t)H[i][0] * (1000u - f) + (uint32_t)H[i + 1][0] * f) / 1000u;
    g = ((uint32_t)H[i][1] * (1000u - f) + (uint32_t)H[i + 1][1] * f) / 1000u;
    b = ((uint32_t)H[i][2] * (1000u - f) + (uint32_t)H[i + 1][2] * f) / 1000u;
    return RGB(r, g, b);
}

/* How hot a parameter is right now, 0..1000. */
static uint32_t ui_heat_of(const fm1_pdef_t *d, uint8_t v)
{
    int32_t zero;

    if (!d || !d->max) return 0u;

    /* The cold point is whatever the SCREEN calls zero, which is not always
     * the default: K_BIP prints `v - 64` whatever its default, and P_FM's is
     * 80. Reading the default here would have left the FM knob warm at rest
     * and cold a fifth of the way up -- so this mirrors ui_fmt rather than
     * guessing, and the two move together if either changes. */
    switch (d->kind) {
    case K_BIP:
    /* The curve knobs grow their bar from the middle too -- linear is the
     * neutral the two directions depart from, and a bar filling from the
     * left would make LOG 127 read as "nearly nothing" when it is the far
     * end of a travel. */
    case K_CURVE:
        zero = 64;
        break;
    case K_CENTS:
    case K_OCT:
        zero = (int32_t)d->def;
        break;
    default:
        return ((uint32_t)v * 1000u) / (uint32_t)d->max;
    }

    /* Each side normalised on its own, so both extremes reach full heat even
     * when the centre does not sit in the middle of the range. */
    if ((int32_t)v >= zero) {
        int32_t span = (int32_t)d->max - zero;
        return span > 0 ? (uint32_t)(((int32_t)v - zero) * 1000 / span) : 0u;
    }
    return zero > 0 ? (uint32_t)((zero - (int32_t)v) * 1000 / zero) : 0u;
}

/* Four labels over four values, each physically under its knob. */
static void ui_draw_knobs(void)
{
    uint8_t k;

    for (k = 0; k < FM1_KNOBS; k++) {
        /* Hold SHIFT and the row shows what SHIFT would edit. Anywhere but
         * the MOD pages there is nothing under the modifier, so the row does
         * not change and SHIFT stays invisible -- which is what makes it
         * safe to hold while reaching for something else. */
        /* fm1_page_knob_shaped, not fm1_page_knob: the BRAIDS page swaps
         * KNOB3 between FM and STRUCT by shape family, and that is the one
         * knob on this instrument whose identity is not fixed by the page
         * table. See the comment on it in fm1_pages.h. */
        uint8_t sh = (uint8_t)(fm1_drone_get_param(ui_voice(), P_SHAPE)
                               % FM1_NSHAPES);
        int  id = ui_shift ? fm1_page_knob_shaped(&ui_nav, k, sh, 1) : PG_NONE;
        char val[20];
        int32_t x = (int32_t)k * COL_W;

        if (id == PG_NONE) id = fm1_page_knob_shaped(&ui_nav, k, sh, 0);
        ui_fmt(id, val);

        /* FINE EDITING IS VISIBLE IN THE VALUE ITSELF NOW, and the suffix
         * that used to live here is gone.
         *
         * It appended ".37" -- hundredths of a coarse STEP -- to whatever
         * ui_fmt had already produced, unit and all. So a cutoff read
         * "12.5k.37": eight characters in a seven-character column, two
         * decimal points, and a fraction-of-a-step stapled to a frequency.
         * It was clipped on every unit-bearing control, and on the ones
         * where it was not clipped it was answering a question nobody asks
         * -- "how far between two table entries did that land" rather than
         * "what frequency is it now".
         *
         * The reason it existed is still real: without SOME feedback the
         * gesture is undetectable, because a 1/256 step moves neither the
         * coarse number nor the heat bar. The answer is to show the value
         * at the resolution the engine actually has -- four significant
         * figures, which is what makes half a hertz at 1 kHz move a digit
         * -- and to keep a fraction-of-a-step only where a step is the
         * control's own unit. See ui_sig4 and ui_fmt. */

        /* The label turns accent while SHIFT is held over a knob that HAS a
         * fine layer -- so the gesture announces itself on the one page it
         * works, instead of being something you have to know. */
        draw_text_cached((uint8_t)(2 + k), x, Y_LABEL, COL_W, &FONT_S,
                      id == PG_NONE ? "----" : ui_label(id),
                      id == PG_NONE ? C_TRACK
                      : (ui_shift &&
                         fm1_page_scope(&ui_nav) == SCOPE_VOICE &&
                         fm1_drone_has_fine((uint8_t)id)) ? C_ACC : C_GREY, 1);

        /* The value in its own heat, and a bar of the same colour under it.
         *
         * Two readings of one number, which is the point: the text answers
         * "what is it" and the bar answers "where in its travel", and the
         * colour answers "is it doing anything" from across the room. An
         * enum has no travel, so it gets neither -- a filter MODE is not
         * 60% of the way to anything. */
        {
            const fm1_pdef_t *d = fm1_page_def(&ui_nav, id);
            /* PAN is INERT while MONO is on -- the gain stage ignores it
             * entirely and forces centre. A live-looking knob that changes
             * nothing is the thing this instrument keeps being caught doing,
             * so it reads as cold and loses its bar, exactly like a control
             * sitting at its own zero. */
            int inert = id == P_PAN &&
                        fm1_page_scope(&ui_nav) == SCOPE_VOICE &&
                        fm1_drone_get_param(ui_voice(), P_MONO);
            int graded = !inert && d &&
                        (d->kind == K_NUM  || d->kind == K_PCT ||
                               d->kind == K_BIP  || d->kind == K_CENTS ||
                               d->kind == K_OCT  || d->kind == K_HZ ||
                               d->kind == K_MS   || d->kind == K_RATE ||
                               /* SLEW has travel -- 128 positions from a
                                * hard step to a full-cycle ramp -- so it
                                * gets a bar like JITTER and ENERGY beside
                                * it. The bar reads the KNOB, which is the
                                * right thing here even though the text
                                * reads the cycle fraction: "where in its
                                * travel" is a question about the knob. */
                               d->kind == K_SLEW);
            uint32_t q = graded ? ui_heat_of(d, ui_get(id)) : 0u;
            uint16_t c = inert ? C_TRACK : (graded ? ui_heat(q) : C_WHITE);
            int32_t  bx = x + 6, bw = COL_W - 12;
            int32_t  by = Y_VALUE + 18;          /* 84: clear of Y_BODY at 90 */

            draw_text_cached((uint8_t)(6 + k), x, Y_VALUE, COL_W, &FONT_S,
                          id == PG_NONE ? "" : val,
                          id == PG_NONE ? C_TRACK : c, 1);

            /* No track under an enum or an empty slot either: an unfilled
             * bar still draws a RANGE, and promising travel to a control
             * that has none is the same lie one step quieter. The row is
             * cleared first so nothing stale survives the page change. */
            lcd_fill((uint32_t)bx, (uint32_t)by, (uint32_t)bw, 3u, C_BLACK);
            if (graded) {
                uint32_t w = ((uint32_t)bw * q) / 1000u;
                lcd_fill((uint32_t)bx, (uint32_t)by, (uint32_t)bw, 3u, C_TRACK);
                if (w) lcd_fill((uint32_t)bx, (uint32_t)by, w, 3u, c);
            }
        }
    }
}

/* --- page bodies ----------------------------------------------------------- */

/* --- a text box that does not repaint when nothing changed ---------------
 *
 * The SPI bus is the bottleneck, not the CPU: 12 MHz at 16 bpp is 1.33 us a
 * pixel, so one 240x16 row costs 5 ms and a whole frame 77 ms. Everything
 * expensive about this interface is pixels pushed.
 *
 * Almost none of them need pushing. HOME repaints two full-width rows twenty
 * times a second to show a CPU figure that changes once a second; the knob
 * row repaints four labels and four values when one value moved; the title
 * repaints on every redraw and changes only when you press a menu button.
 *
 * So each cached box remembers its geometry, colour and text, and returns
 * without touching the bus when all of them match. A caller does not have to
 * know whether anything changed -- it draws as before and the skip happens
 * underneath, which is what keeps the drawing code readable.
 *
 * The cache is only valid while nothing else paints over the same pixels, so
 * every path that blanks a region invalidates it.
 */
#define UI_TC_SLOTS 26   /* 16..25: table rows */
#define UI_TC_LEN   30

typedef struct {
    int16_t  x, y, w;
    uint16_t col;
    uint8_t  align;
    char     s[UI_TC_LEN];
} ui_tc_t;

static ui_tc_t ui_tc[UI_TC_SLOTS];

/* Forget everything: the next draw of every slot will actually paint. */
static void ui_tc_reset(void)
{
    uint8_t i;
    for (i = 0; i < UI_TC_SLOTS; i++) ui_tc[i].w = -1;
}

static void draw_text_cached(uint8_t slot, int32_t x, int32_t y, int32_t w,
                             const felucca_font_t *f, const char *s,
                             uint16_t col, int align)
{
    ui_tc_t *c;
    uint32_t i;

    if (slot >= UI_TC_SLOTS) { draw_text_box(x, y, w, f, s, col, align); return; }
    c = &ui_tc[slot];

    /* Too long to remember is too long to trust: draw it and leave the slot
     * invalid rather than compare a truncated copy and wrongly skip. */
    for (i = 0; s[i]; i++) { }
    if (i >= UI_TC_LEN) {
        c->w = -1;
        draw_text_box(x, y, w, f, s, col, align);
        return;
    }

    if (c->w == (int16_t)w && c->x == (int16_t)x && c->y == (int16_t)y &&
        c->col == col && c->align == (uint8_t)align) {
        for (i = 0; s[i] && c->s[i] == s[i]; i++) { }
        if (c->s[i] == s[i]) return;            /* both ended here: identical */
    }

    c->x = (int16_t)x; c->y = (int16_t)y; c->w = (int16_t)w;
    c->col = col; c->align = (uint8_t)align;
    for (i = 0; s[i]; i++) c->s[i] = s[i];
    c->s[i] = 0;
    draw_text_box(x, y, w, f, s, col, align);
}

static void ui_body_clear(void)
{
    lcd_fill(0, Y_BODY, 240, Y_KEYS - Y_BODY, C_BLACK);
    /* EVERYTHING REMEMBERED HAS JUST BEEN PAINTED OVER -- all three caches,
     * not just the text one. A bar that remembers its fill width and a
     * canvas that remembers its signature are both claims about pixels on
     * the glass, and this call has just made those pixels black.
     *
     * Missing either of these would be the subtlest possible bug: the page
     * would be correct on arrival if the value happened to differ and blank
     * if it happened to match, so it would look like an intermittent
     * drawing fault rather than a stale cache. */
    ui_tc_reset();
    ui_bar_reset();
    ui_pic_reset();
}

/* A bipolar bar that repaints WITHOUT being blanked first.
 *
 * There is no framebuffer -- lcd_fill DMAs straight to the glass -- so
 * anything cleared before it is redrawn is visibly blank for the milliseconds
 * the redraw takes. At the 20 Hz tick that reads as flicker and as bands
 * sweeping down the screen, which is how it was reported from the panel.
 *
 * So every pixel of the bar's row is written every frame: the filled part in
 * `col`, the rest in the background. A shrinking bar erases its own tail, and
 * the page never has to be cleared to be correct.
 *
 * `v` is the signed value, -32768..32767, over a bar spanning [x, x+w) with
 * its zero at the middle. Drawing order matches what the two pages did by
 * hand before -- gaps, track, centre tick, fill -- so the result is pixel for
 * pixel what it was, minus the blanking. */
static void ui_bipolar_bar(int32_t x, int32_t y, int32_t w, int32_t h,
                           int32_t v, uint16_t col)
{
    int32_t half = w / 2, mid = x + half;
    int32_t f = (v * half) / 32768;
    int32_t lo, len, gap;

    if (f >  half) f =  half;
    if (f < -half) f = -half;
    lo  = f < 0 ? mid + f : mid;
    len = f < 0 ? -f : f;

    gap = lo - x;
    if (gap > 0)
        lcd_fill((uint32_t)x, (uint32_t)y, (uint32_t)gap, (uint32_t)h, C_BLACK);
    gap = (x + w) - (lo + len);
    if (gap > 0)
        lcd_fill((uint32_t)(lo + len), (uint32_t)y, (uint32_t)gap, (uint32_t)h,
                 C_BLACK);

    /* The track and its centre, so zero is a place rather than an absence: an
     * LFO at amount 0 and an LFO passing through the middle of its travel must
     * not look the same. */
    lcd_fill((uint32_t)x, (uint32_t)(y + h / 2), (uint32_t)w, 1u, C_TRACK);
    lcd_fill((uint32_t)mid, (uint32_t)y, 1u, (uint32_t)h, C_GREY);
    if (len > 0)
        lcd_fill((uint32_t)lo, (uint32_t)y, (uint32_t)len, (uint32_t)h, col);
}

/* The shape list. 48 on a bare encoder would be unusable, so the body spends
 * its space on a window rather than a number: you see where you are and what
 * is on either side, and the shape changes as you pass it, so you hear every
 * one on the way. */
static void ui_body_shapes(void)
{
    uint8_t sh = fm1_drone_get_param(ui_voice(), P_SHAPE);
    uint8_t cat = fm1_shape_cat(sh);
    int32_t row;
    char line[56];

    for (row = -2; row <= 2; row++) {
        int32_t idx = (int32_t)sh + row;
        uint32_t i = 0;

        line[0] = 0;
        if (idx >= 0 && idx < FM1_NSHAPES) {
            ui_str(line, &i, row == 0 ? "> " : "  ");
            ui_u8((uint8_t)idx, line + i);
            i += 3;
            ui_str(line, &i, "  ");
            ui_str(line, &i, FM1_SHAPE_NAME[idx]);
            line[i] = 0;
        }
        draw_text_box(8, Y_BODY + (row + 2) * 17, 232, &FONT_S, line,
                      row == 0 ? C_ACC : C_GREY, 0);
    }

    /* The category, and the two facts that are invisible otherwise. */
    {
        uint32_t i = 0;
        line[0] = 0;
        ui_str(line, &i, "< ");
        ui_str(line, &i, FM1_SHAPE_CAT[cat].name);
        ui_str(line, &i, " >");
        if (fm1_shape_quantised(sh)) ui_str(line, &i, "   STEPPED");
        if (fm1_shape_is_chord(sh))  ui_str(line, &i, "   CHORD");
        line[i] = 0;
        draw_text_box(8, Y_BODY + 90, 232, &FONT_S, line, C_ON, 0);
    }
}

/* --- BENCH: the load tests, and what they cost ---------------------------
 *
 * A CPU reading only means something if the patch behind it is fixed. The
 * 92% that set off the optimisation work came from a patch nobody can
 * rebuild exactly, so two builds could not be compared. ALGORITHM picks a
 * configuration, the firmware applies it to itself, and the number under it
 * is the answer.
 *
 * PEAK is cleared whenever a test is applied, because the old peak
 * describes the old patch -- and a peak that cannot be cleared stops
 * meaning anything the moment you touch anything.
 */
/* Seven rows now rather than six, so the pitch is 17 px -- the same one
 * ui_body_rows uses, and the one that fits seven FONT_S lines between Y_BODY
 * and Y_KEYS exactly (90 + 6*17 + 16 = 208). */
#define BM_ROW 17

/* "094.4" -- three digits, a point and a tenth, from a value in tenths. */
static void ui_mips(uint32_t x10, char *s, uint32_t *i)
{
    if (!x10) { ui_str(s, i, "--- "); return; }
    ui_u8((uint8_t)(x10 / 10u > 255u ? 255u : x10 / 10u), s + *i);
    *i += 3;
    s[(*i)++] = '.';
    s[(*i)++] = (char)('0' + (x10 % 10u));
    s[(*i)++] = ' ';
}

static void ui_body_bench(void)
{
    uint32_t n = load_frames ? load_frames : 1u;
    uint32_t now = (load_ticks * 441u) / (2400u * n);
    uint32_t pk  = (load_peak  * 441u) / (2400u * n);
    uint8_t  lvl = drone_bench_level();
    char line[56];
    uint32_t i = 0;

    line[0] = 0;
    ui_str(line, &i, "< ");
    ui_str(line, &i, FM1_BENCH_NAME[lvl % BM_NLEVELS]);
    ui_str(line, &i, " >");
    line[i] = 0;
    draw_text_box(8, Y_BODY, 232, &FONT_S, line, C_ACC, 0);

    /* NOW AND PEAK ON ONE ROW. They were a row each, which spent a third of
     * this page's seven lines on two numbers that are only meaningful
     * against each other -- a peak far above a steady reading is a
     * transient, and the two sitting level is a flat audio path. Pairing
     * them also freed the row the USB endpoint state moved into when it
     * came off HOME.
     *
     * Coloured by the PEAK, because that is the one that decides whether
     * this patch fits: an engine that fits on average and overruns one
     * block in fifty is an engine that clicks once a second. */
    i = 0; line[0] = 0;
    ui_str(line, &i, "NOW  ");
    ui_u8((uint8_t)(now > 255u ? 255u : now), line + i);
    i += 3;
    ui_str(line, &i, " %   PEAK ");
    ui_u8((uint8_t)(pk > 255u ? 255u : pk), line + i);
    i += 3;
    ui_str(line, &i, " %");
    line[i] = 0;
    draw_text_box(8, Y_BODY + BM_ROW, 232, &FONT_S, line,
                  pk >= 90u ? C_RED : (pk >= 60u ? C_ACC : C_GREEN), 0);

    /* The USB capture endpoint, moved here from HOME -- it answers a
     * question about the host rather than about the instrument, and this
     * is where the rest of the diagnostics are. */
    ui_draw_uac(Y_BODY + 2 * BM_ROW);

    /* What the chip actually runs at: two instruction rates measured against
     * the 24 MHz crystal, and the core clock READ rather than assumed.
     *
     * The clock half is `<multiplier>/<SYS>M`, raw field first on purpose.
     * A decode of a register that is not answering manufactures a plausible
     * frequency out of zeroes -- this page printed "PLL 24M" that way for
     * months -- so the number the decode rests on goes on screen beside it.
     * Expect 268/360M. A 0 on the left means believe nothing on the right.
     *
     * 28 of the 29 characters this row holds (232 px at 8 px a glyph). */
    i = 0; line[0] = 0;
    ui_str(line, &i, "MIX ");
    ui_mips(drone_bench_mips_x10(), line, &i);
    ui_str(line, &i, "ALU ");
    ui_mips(drone_bench_peak_x10(), line, &i);
    {
        uint32_t mhz = fm1_clk_sys_khz() / 1000u;
        ui_unum(fm1_clk_mult_raw(), line, &i);
        line[i++] = '/';
        if (mhz) {
            ui_unum(mhz, line, &i);
            line[i++] = 'M';
        } else {
            ui_str(line, &i, "---");   /* a source this decode does not know */
        }
    }
    line[i] = 0;
    draw_text_box(8, Y_BODY + 3 * BM_ROW, 232, &FONT_S, line, C_ON, 0);

    /* THE SECOND CORE. This line used to show the PLL register raw, which
     * read 0 for every build it shipped in -- because it was reading the USB
     * PLL at 0x16A00, not the system PLL2 at 0x119AC. The zero was taken for
     * a locked SFR and closed the clock question for months. The row above
     * reads the right register and answers it properly now.
     *
     * What goes here instead is whether core 1 started, because there is
     * no other way to find out: it renders nothing yet, so a core that
     * never came up sounds exactly like one that did.
     *
     * C1 is the breadcrumb the core itself writes: C1000001 from its entry
     * stub, C1000002 once it is in its own loop. 00000000 means it never
     * reached even the entry -- a different failure from reaching it and
     * not answering, and the two want different fixes. */
    i = 0; line[0] = 0;
    {
        uint8_t cs = fm1_cpu1_state();
        int sh;
        ui_str(line, &i, cs == 1u ? "2 CORES" : "1 CORE");
        ui_str(line, &i, cs == 2u ? " BADJOB " : (cs == 3u ? " TIMEOUT " : "  "));
        /* The split as REQUESTED -- "2/1" means two voices here and one
         * offered to the worker. It is not proof the worker took them: a
         * declined or held hand-over still reads 2/1, and the engine does
         * all three itself.
         *
         * "1 CORE" to the left is what settles that, and C1 to the right
         * says how far the second core got: 00000000 never reached its
         * entry stub, C1000001 reached it, C1000002 is in its own loop. */
        ui_str(line, &i, "V");
        line[i++] = (char)('0' + fm1_drone_split());
        line[i++] = '/';
        line[i++] = (char)('0' + (FD_VOICES - fm1_drone_split()));
        /* THE FX PIPELINE -- SHIFT + ALGORITHM on this page.
         *
         * Two states, not one, and the difference is the whole reason it
         * is printed: PIPE means it was asked for AND the last block
         * actually ran that way, PIPE? means it was asked for and did not
         * -- no worker, no split, or a core held after a lost job. In the
         * second case the rack is back on this core and the 5.8 ms is NOT
         * being paid, which is a thing the player has to be able to see
         * rather than infer from the meter. */
        if (fm1_drone_pipeline())
            ui_str(line, &i, fm1_drone_pipe_live() ? " PIPE" : " PIPE?");
        ui_str(line, &i, " C1 ");
        for (sh = 28; sh >= 0; sh -= 4)
            line[i++] = "0123456789ABCDEF"[(fm1_c1_trace >> sh) & 0xFu];
        line[i] = 0;
        draw_text_box(8, Y_BODY + 4 * BM_ROW, 232, &FONT_S, line,
                      cs == 1u ? C_GREEN : (cs ? C_RED : C_GREY), 0);
    }

    /* WHAT THE SCREEN COSTS THE PLAYER, which is the other half of a load
     * figure and was never measured.
     *
     * GAP is the longest the MIDI in-queue went undrained: a note arriving
     * inside that window is handed to the engine at the END of it, so this
     * is the lateness, in milliseconds, that "the screen slews my timing"
     * means. PAINT is the worst single repaint beside it, so a gap can be
     * attributed to the screen rather than guessed at.
     *
     * TO READ IT: press SHIFT+GLO to zero them, go to the page under
     * suspicion, play for a few seconds, then come back here. Nothing else
     * clears them, so they survive the walk between pages -- which is the
     * whole point, and why clearing is on the PRESS rather than on arriving
     * at this page.
     *
     * (It was SHIFT+HOME until the panel was reorganised. HOME is not a key
     * any more -- bot 1 is SHIFT itself -- so the same gesture moved to the
     * menu that owns this page.)
     *
     * Both are 24 MHz ticks; ui_mips prints tenths, so tenths of a
     * millisecond is ticks / 2400. */
    i = 0; line[0] = 0;
    ui_str(line, &i, "GAP ");
    ui_mips(midi_gap_peak / 2400u, line, &i);
    ui_str(line, &i, "PAINT ");
    ui_mips(paint_peak / 2400u, line, &i);
    line[i] = 0;
    draw_text_box(8, Y_BODY + 5 * BM_ROW, 232, &FONT_S, line,
                  midi_gap_peak > 24000u * 5u ? C_RED
                  : (midi_gap_peak > 24000u * 2u ? C_ACC : C_GREEN), 0);

    draw_text_box(8, Y_BODY + 6 * BM_ROW, 232, &FONT_S,
                  "ALGORITHM PICKS   SHIFT+GLO=0", C_GREY, 0);
}

/* Where this node's signal goes. Routing is a property of a thing, so it sits
 * with that thing -- there is no patchbay page. */
static void ui_body_route(int dest_id)
{
    uint8_t dest = ui_get(dest_id);
    char line[40];
    uint32_t i = 0;

    ui_str(line, &i, "OUT   ");
    ui_str(line, &i, FM1_DESTNAME[dest % DEST_NDEST]);
    line[i] = 0;
    draw_text_box(8, Y_BODY + 8, 232, &FONT_S, line,
                  dest == DEST_OFF ? C_GREY : C_ON, 0);

    if (dest == DEST_OFF)
        draw_text_box(8, Y_BODY + 32, 232, &FONT_S,
                      "UNPLUGGED - NOT HEARD", C_GREY, 0);

    /* A cable pointing back to a lower-numbered channel, or to itself, is a
     * feedback loop and costs exactly one sample. That is 22 us and inaudible
     * as colouration -- but an invisible one-sample delay is precisely what
     * produces a complaint about "weird phasing" six months later. */
    if (ui_nav.menu == M_FX && dest >= DEST_FX1 && dest <= DEST_FX4
        && (uint8_t)(dest - DEST_FX1) <= ui_nav.sel[SUBJ_FX])
        draw_text_box(8, Y_BODY + 56, 232, &FONT_S,
                      "FEEDBACK  +1 SAMPLE", C_ACC, 0);
}

/* --- the mixer ------------------------------------------------------------
 *
 * One page, all four channels. A mixer spread across four pages is not a
 * mixer: the whole value of the layout is seeing the balance, and you cannot
 * balance what you cannot see together.
 */
/* The geometry is tight and the arithmetic is written out because getting it
 * wrong is invisible until it is on screen: the first version put the
 * destination row at y=210, on top of the keyboard strip, where ui_body_clear
 * (which stops at Y_KEYS) could never erase it again.
 *
 *   body        Y_KEYS - Y_BODY            = 118 px
 *   ladder      9 segments x (7 + 2)       =  81
 *   number row                             =  17
 *   destination row                        =  16
 *                                            ---
 *                                            114, with 4 to spare
 */
#define MTR_X0    22
#define MTR_PITCH 56
#define MTR_SEGH  7
#define MTR_GAP   2
#define MTR_H     (FM1_METER_SEGS * (MTR_SEGH + MTR_GAP))
#define MTR_BOT   (Y_BODY + MTR_H)
#define MTR_NUM_Y (MTR_BOT + 2)
#define MTR_DST_Y (MTR_NUM_Y + 17)

static void ui_body_mixer(void)
{
    uint8_t ch;

    for (ch = 0; ch < UI_VOICES; ch++) {
        int32_t x = MTR_X0 + (int32_t)ch * MTR_PITCH;
        uint8_t peak = fm1_drone_meter(ch);
        uint8_t clip = fm1_drone_clipping(ch);
        uint8_t lvl  = fm1_drone_get_param(ch, P_LEVEL);
        uint8_t seg;
        char lab[16];
        uint32_t i = 0;

        /* Nine segments, lit from the bottom. Red is the WHOLE ladder, not
         * the top segment: an overload should be readable from across a room,
         * not found by inspecting one pixel. */
        for (seg = 0; seg < FM1_METER_SEGS; seg++) {
            int32_t y = MTR_BOT - (int32_t)(seg + 1) * (MTR_SEGH + MTR_GAP);
            uint16_t col = C_TRACK;
            if (clip)                              col = C_RED;
            else if (peak >= FM1_METER_STEPS[seg]) col = (seg < FM1_METER_GREEN)
                                                         ? C_GREEN : C_BLUE;
            lcd_fill(x, y, 10, MTR_SEGH, col);
        }

        /* The fader, beside its meter. Vertical, like the hardware it is
         * imitating -- a horizontal bar reads as a spectrum analyser, which
         * is a different instrument telling you a different thing. */
        {
            int32_t top = MTR_BOT - MTR_H;
            int32_t cap = MTR_BOT - 4 - ((int32_t)lvl * (MTR_H - 8)) / 127;

            /* Self-erasing, like the bars: the cap's whole column is written
             * every frame -- background above it, background below it -- so
             * moving the fader does not leave the old cap behind and the body
             * never needs clearing first. The meter segments above already
             * work this way; the fader was the one thing on this page that
             * relied on the clear. */
            if (cap > top)
                lcd_fill((uint32_t)(x + 12), (uint32_t)top, 9u,
                         (uint32_t)(cap - top), C_BLACK);
            if (cap + 4 < MTR_BOT)
                lcd_fill((uint32_t)(x + 12), (uint32_t)(cap + 4), 9u,
                         (uint32_t)(MTR_BOT - cap - 4), C_BLACK);
            lcd_fill(x + 15, top, 2, MTR_H, C_TRACK);
            lcd_fill(x + 12, cap, 9, 4, ch == ui_voice() ? C_ACC : C_MID);
        }

        /* Channel number and where it goes. Read-only here: the strips are
         * terminal and always reach main, so routing is set where the routed
         * thing lives. */
        lab[0] = (char)('1' + ch);
        lab[1] = 0;
        draw_text_box(x - 8, MTR_NUM_Y, 38, &FONT_S, lab,
                      ch == ui_voice() ? C_ACC : C_GREY, 1);
        i = 0;
        ui_str(lab, &i, FM1_DESTNAME[fm1_drone_get_param(ch, P_DEST) % DEST_NDEST]);
        lab[i] = 0;
        draw_text_box(x - 8, MTR_DST_Y, 38, &FONT_S, lab, C_GREY, 1);
    }

    /* The selected strip is boxed, and the box IS the mapping: it says "these
     * knobs belong to this strip" without a word of explanation.
     *
     * Every edge stays inside Y_BODY .. MTR_DST_Y. The first version put the
     * top edge four pixels above Y_BODY, outside what ui_body_clear erases,
     * so moving SELECT left the old box's top line on screen for good -- the
     * same mistake as the destination row, one pixel row at a time. */
    {
        int32_t x = MTR_X0 + (int32_t)ui_voice() * MTR_PITCH - 10;
        int32_t y = Y_BODY;
        int32_t h = MTR_DST_Y - Y_BODY - 2;
        lcd_fill(x, y, 44, 1, C_RED);
        lcd_fill(x, y + h, 44, 1, C_RED);
        lcd_fill(x, y, 1, h, C_RED);
        lcd_fill(x + 43, y, 1, h, C_RED);
    }
}

/* --- response curves ------------------------------------------------------
 *
 * These are CARTOONS, not transfer functions, and that is deliberate.
 *
 * A real biquad magnitude response needs a square root and a logarithm per
 * pixel. What a player reads off a curve is "which way does this bend and
 * how hard" -- the shape, not the decibels -- so the curve is drawn
 * piecewise-linear in dB from the knob values directly. Five comparisons and
 * three multiplies per pixel, no tables, no libm.
 *
 * The idea is taken from DEADACTIVE's hortator (flt_resp_db in
 * firmware/src/ui_draw.c), which is GPL-3.0 like this file. The arithmetic
 * here is written for our own band shapes rather than copied, but the
 * insight -- that a convincing cartoon beats an honest computation nobody
 * can afford -- is theirs.
 *
 * X is 15 px to the octave, which is what makes the slopes look like slopes.
 */
#define CRV_OCT     15      /* pixels per octave */
#define CRV_DB_MAX  18
#define CRV_DB_MIN  (-36)

static int32_t ui_clampi(int32_t v, int32_t lo, int32_t hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

/* dB at `dx` pixels from the band's centre. `gain` is -64..+63, `res`
 * 0..127, `mode` the band's own 0/1. */
static int32_t ui_band_db(uint8_t band, uint8_t mode, int32_t dx,
                          int32_t gain, int32_t res)
{
    int32_t ad = dx < 0 ? -dx : dx;
    int32_t g  = gain * CRV_DB_MAX / 64;        /* +-18 dB at the extremes */
    int32_t w  = 4 + (127 - res) / 8;           /* resonance narrows it */

    if (mode == EQB_PASS) {
        /* LOW band passes HIGH and vice versa -- the band owns the end of
         * the spectrum its pass mode takes away. The resonance bump at the
         * corner is what makes a pass filter read as a filter. */
        int32_t pk = res * 12 / 127;
        if (band == 2) dx = -dx;                /* HIGH band: lowpass */
        if (dx <= -CRV_OCT) return 0;
        if (dx <= 0)        return pk * (CRV_OCT + dx) / CRV_OCT;
        return pk - dx * 12 / CRV_OCT;
    }
    if (band == 1) {
        /* MID: a peak, or a notch when the gain is cut. */
        if (g >= 0) return ad >= w * 2 ? 0 : g * (w * 2 - ad) / (w * 2);
        return ad >= w ? 0 : g * (w - ad) / w;
    }
    /* LOW and HIGH shelves: flat past the corner, flat at the gain before
     * it, and a straight run between. */
    if (band == 2) dx = -dx;
    if (dx <= -CRV_OCT) return g;
    if (dx >= CRV_OCT)  return 0;
    return g * (CRV_OCT - dx) / (2 * CRV_OCT);
}

/* --- the envelope ---------------------------------------------------------
 *
 * The one parameter group where the picture IS the parameter. Four numbers
 * do not tell you that a long attack running straight into a decay never
 * arrives anywhere -- the two curves meet and the peak is a corner you
 * cannot hear -- but the shape does, immediately.
 *
 * The widths are proportional to the raw 0..127 values rather than to the
 * times they mean. The times are exponential across 1.9 ms to 32.4 s, so a
 * truthful x-axis would render every short segment as nothing at all and the
 * picture would stop being a picture. This axis answers "which segment
 * dominates", which is the question the shape is being read for.
 */
#define ENV_CV_H  64
#define ENV_SUS_W 40        /* sustain holds, so its width means nothing */

/* The ADSR picture, for EITHER kind of envelope.
 *
 * The four modulation envelopes are the same five segments as the VCA one
 * and deserve the same drawing -- a column showing where a modulator is
 * right now answers that question for an LFO, which has no shape to see,
 * and the wrong one for an envelope, which is nothing but shape.
 *
 * `mod` is the modulation envelope index, or -1 for the voice's VCA. */
/* THE SHAPE OF ONE SEGMENT, normalised: 0 where it starts, 255 where it
 * arrives, sampled at seventeen points.
 *
 * This is (1 - e^-5t) / (1 - e^-5), the one-pole approach fm1_env.h makes by
 * stepping a fixed fraction of what is LEFT each sample. Five time constants
 * is roughly what a segment covers before its step rounds to nothing and the
 * stage ends (the `delta == 0` snap), so that is the span drawn.
 *
 * A table and not a formula because this build has no float runtime: an exp() here would
 * be a soft-float call per pixel, on a redraw that happens while the player
 * is turning the very knob it is drawing. */
static const uint8_t ENV_CURVE[17] = {
      0,  69, 119, 156, 183, 203,
    217, 228, 236, 241, 245, 248,
    251, 252, 253, 254, 255,
};

/* One segment of the envelope picture, bent the way the engine bends it.
 *
 * THE BLEND IS THE SAME EXPRESSION fm1_env.h USES -- the straight line, plus
 * the curve's distance from it scaled by cv -- including the exactness at the
 * top: at 127 the shift alone would leave 0.8% of the line in a segment that
 * claims to be fully exponential, which the engine special-cases and so does
 * this. Any other interpolation would draw a shape the envelope does not
 * have, which is worse than drawing no shape at all.
 *
 * Falling segments need nothing special. An exponential APPROACH is fast at
 * first and slow at the end whichever direction it travels, so the same table
 * read against a lower endpoint gives the decay and the release. */
static void cv_env_seg(int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                       int32_t cv, uint16_t c)
{
    int32_t px = x0, py = y0, k;
    int32_t neg = cv < 0;                      /* logarithmic, the other way */

    if (neg) cv = -cv;
    if (cv == 0) { cv_line(x0, y0, x1, y1, c); return; }   /* linear: one line */

    for (k = 1; k <= 16; k++) {
        int32_t lin = (k * 255) / 16;              /* the straight line at t */
        /* The logarithm is the exponential rotated half a turn about the
         * middle of the segment -- 1 - E(1 - t) -- which is the same table
         * read backwards and upside down. One curve, and no second table to
         * fall out of step with the first. */
        int32_t ex  = neg ? 255 - ENV_CURVE[16 - k] : ENV_CURVE[k];
        int32_t sh  = cv >= 127 ? ex : lin + (((ex - lin) * cv) >> 7);
        int32_t nx  = x0 + ((x1 - x0) * k) / 16;
        int32_t ny  = y0 + ((y1 - y0) * sh) / 255;
        cv_line(px, py, nx, ny, c);
        px = nx; py = ny;
    }
}

/* --- the live stage highlight, on its own --------------------------------
 *
 * The curve is a picture of the envelope's PARAMETERS and changes only when
 * a knob moves. The highlight under it is a picture of where the envelope
 * IS, and on a modulation envelope triggered by a voice it changes several
 * times a note. Those two things were drawn together, so moving a word cost
 * a 30720-byte curve blit -- and the modulation envelope pages live in the
 * LFO menu, which ui_tick repaints at 20 Hz whether or not anything moved.
 *
 * Twenty-five milliseconds of blocking SPI, twenty times a second, to
 * animate five labels. That is the whole of the reported fault: ui_pump
 * kept the queue from OVERFLOWING, and could do nothing about the latency,
 * because the gap it has to bridge is one transfer long and the transfer
 * was 20.5 ms.
 *
 * So the labels are drawn by themselves, and the ones that did not change
 * are not drawn at all. A stage move repaints TWO cells -- the one losing
 * the highlight and the one taking it -- 3072 bytes, 2 ms, with the pump
 * running between them.
 *
 * ui_env_stage_drawn is what they were last drawn for. UI_ENV_STAGE_ALL
 * forces all five, which is what a full body repaint wants. */
#define UI_ENV_STAGE_ALL 0xFFu
static uint8_t ui_env_stage_drawn = UI_ENV_STAGE_ALL;

static void ui_env_labels(uint8_t stage, uint8_t prev)
{
    /* The five SEGMENTS, in the order the curve draws them, each sitting
     * under the part of the shape it names.
     *
     * IDLE is deliberately not among them. It is a state -- the voice is
     * not sounding -- not a segment, so it labels nothing in the picture
     * above and would be a sixth cell pointing at empty space. Leaving it
     * out gives the five real ones 48 px each instead of 40, and an idle
     * voice simply lights nothing, which says "not running" without a
     * word for it.
     *
     * The strings are the same ones the knob row shows (FM1_ABBREV in
     * fm1_pages.h): one segment, one name, however you look at it. */
    static const char *const NAME[5] = { "ATT", "HLD", "DEC", "SUS", "REL" };
    uint8_t k;

    for (k = 0; k < 5u; k++) {
        uint8_t s = (uint8_t)(k + FD_ENV_ATTACK);
        /* Untouched cells keep the pixels they already have. Nothing else
         * draws here, and draw_text_box clears its own cell to black, so
         * there is no stale ink to chase. */
        if (prev != UI_ENV_STAGE_ALL && s != stage && s != prev)
            continue;
        draw_text_box((int32_t)k * 48, Y_BODY + ENV_CV_H + 6, 48, &FONT_S,
                      NAME[k], s == stage ? C_ACC : C_TRACK, 1);
    }
    ui_env_stage_drawn = stage;
}

static void ui_body_env_n(int mod)
{
    uint8_t v = ui_voice();
    uint8_t a, h, dc, s, r, stage;
    int32_t cva, cvr;

    if (mod < 0) {
        a  = fm1_drone_get_param(v, P_ATTACK);
        h  = fm1_drone_get_param(v, P_HOLD);
        dc = fm1_drone_get_param(v, P_DECAY);
        s  = fm1_drone_get_param(v, P_SUSTAIN);
        r  = fm1_drone_get_param(v, P_RELEASE);
        /* Through the engine's own mapping, so the centre of the picture and
         * the centre of the knob are the same number by construction. */
        cva = fm1_env_curve_signed(fm1_drone_get_param(v, P_ENV_ACRV));
        cvr = fm1_env_curve_signed(fm1_drone_get_param(v, P_ENV_RCRV));
        /* DIGITAL is straight lines whatever the curve knobs say, so the
         * picture has to be straight too -- fm1_env.h forces cv to 0 in that
         * mode and the graph would otherwise show a bend nobody can hear. */
        if (fm1_drone_get_param(v, P_ENV_MODE) == FD_ENV_M_DIGITAL)
            cva = cvr = 0;
        stage = fm1_drone_env_stage(v);
    } else {
        a  = fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_ATK));
        h  = fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_HOLD));
        dc = fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_DEC));
        s  = fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_SUS));
        r  = fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_REL));
        /* The modulation envelopes have no MODE -- nine slots, and none of
         * them is one -- so their curves always apply. */
        cva = fm1_env_curve_signed(
                  fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_ACRV)));
        cvr = fm1_env_curve_signed(
                  fm1_drone_get_global((uint16_t)FD_G_EN(mod, FD_G_EN_RCRV)));
        stage = fm1_drone_env_stage_mod((uint8_t)mod);
    }

    int32_t span = 224 - ENV_SUS_W;
    int32_t tot = (int32_t)a + h + dc + r;
    int32_t wa, wh, wd, wr, x = 8;
    int32_t top = 4, bot = ENV_CV_H - 6;
    int32_t sy = bot - ((int32_t)s * (bot - top)) / 127;
    uint16_t line = C_ACC;

    /* Every segment gets a minimum, so a zero-length one is still visible as
     * a corner. Without it an AD patch with no hold looks like a different
     * envelope rather than the same one with a segment closed. */
    wa = 6 + (tot ? ((int32_t)a  * (span - 24)) / tot : 0);
    wh = 6 + (tot ? ((int32_t)h  * (span - 24)) / tot : 0);
    wd = 6 + (tot ? ((int32_t)dc * (span - 24)) / tot : 0);
    wr = 6 + (tot ? ((int32_t)r  * (span - 24)) / tot : 0);

    /* THE SHAPE, AND ONLY THE SHAPE. The stage is deliberately NOT in this
     * signature: it changes several times a note on a modulation envelope
     * and it does not move a pixel of the curve -- it moves the highlight
     * under it, which ui_env_labels draws separately and for exactly that
     * reason. `mod` is in it because switching between the VCA envelope and
     * one of the four modulation envelopes can leave every other value the
     * same and still be a different envelope.
     *
     * 240 x 64 is 30,720 bytes, 20.5 ms of blocking SPI. lcd.c cuts that
     * into thirty transfers of 1024 so ui_pump runs across it -- which
     * stopped a repaint from starving MIDI, and did nothing about how OFTEN
     * it happened. This does that half. */
    {
        uint32_t sig = (uint32_t)(mod + 1);
        sig = sig * 31u + a;    sig = sig * 31u + h;
        sig = sig * 31u + dc;   sig = sig * 31u + s;
        sig = sig * 31u + r;
        sig = sig * 31u + (uint32_t)(cva + 128);
        sig = sig * 31u + (uint32_t)(cvr + 128);

        if (ui_pic_changed(sig)) {
            cv_begin(240, ENV_CV_H, C_BLACK);
            cv_line(0, bot, 239, bot, C_TRACK);              /* the floor */

            /* The three SLOPED segments bend; hold and sustain are level and
             * have nothing to bend. DECAY takes cvr, not cva: fm1_env.h
             * chooses the curve on the STAGE -- attack against everything
             * else -- so decay and release are shaped by the same knob, and
             * showing decay under the attack curve would be a picture of an
             * envelope this synth does not have. */
            cv_env_seg(x, bot, x + wa, top, cva, line);  x += wa;  /* attack  */
            cv_line(x, top, x + wh, top, line);          x += wh;  /* hold    */
            cv_env_seg(x, top, x + wd, sy,  cvr, line);  x += wd;  /* decay   */
            cv_line(x, sy,  x + ENV_SUS_W, sy, line);    x += ENV_SUS_W;
            cv_env_seg(x, sy,  x + wr, bot, cvr, line);            /* release */
            cv_blit(0, Y_BODY);

            /* All five labels, because the blit above has just painted over
             * the cells they live in. When the curve was SKIPPED those cells
             * are still on the glass, so only the two that change need
             * drawing -- which is what ui_env_tick does on every other
             * frame, and what this now does on a knob turn too. */
            ui_env_labels(stage, UI_ENV_STAGE_ALL);
        } else {
            ui_env_labels(stage, ui_env_stage_drawn);
        }
    }
}

/* The one part of this page that moves on its own, on the 20 Hz tick.
 *
 * It repaints nothing at all while the stage holds -- which on a drone is
 * most of the time, an envelope here being minutes long -- and two cells
 * when it moves. No extra rate limit: the tick is already 20 Hz, nobody
 * reads a highlight faster than that, and what was starving MIDI was the
 * SIZE of each repaint rather than how many there were. */
static void ui_env_tick(void)
{
    uint8_t stage = fm1_drone_env_stage_mod(ui_nav.sel[SUBJ_ENV]);

    if (stage == ui_env_stage_drawn)
        return;
    ui_env_labels(stage, ui_env_stage_drawn);
}

static void ui_body_env(void) { ui_body_env_n(-1); }

/* The selected modulation envelope, same picture. */
static void ui_body_menv(void)
{
    ui_body_env_n((int)ui_nav.sel[SUBJ_ENV]);
}

/* --- the LFOs -------------------------------------------------------------
 *
 * All four as live bipolar bars, because a modulator you cannot see is one
 * you have to guess at -- and at the slow end of this range a full cycle
 * takes a hundred seconds, so guessing is not a thing anyone does twice.
 *
 * Showing all four at once also surfaces what the numbers hide: whether two
 * of them happen to be moving together. Four LFOs on similar rates drift in
 * and out of phase, and that is either the effect you wanted or the reason
 * the patch sounds like it is pulsing.
 */
/* ui_body_lfo was here and has been removed. It was UNREACHABLE: both LFO
 * pages carry PB_MODS and both envelope pages carry PB_ENV, so the
 * `menu == M_LFO` test that used to call it in ui_draw_body could never be
 * reached. It drew four horizontal bars where ui_body_mods draws four
 * vertical columns -- two pictures of the same thing, one of them dead. */

/* --- a horizontal bar that erases its own tail AND remembers it ----------
 *
 * Same self-erasing rule as ui_bipolar_bar, for the same reason: there is
 * no framebuffer, so a bar cleared before it is redrawn is visibly blank
 * for the milliseconds the redraw takes, and at 20 Hz that reads as
 * flicker. Both segments are written every time, never a clear first.
 *
 * WHAT IS NEW HERE IS THE MEMORY, and it is what makes a live overview
 * affordable. A meter is drawn from a value that changes constantly, but
 * the BAR only has `w` distinguishable states -- so quantise to the pixel,
 * remember what was drawn, and a level that is steady to within a pixel
 * costs nothing at all. On a drone that is the usual case, which is exactly
 * the case the old HOME page got wrong: it repainted two 234 x 16 text
 * cells, 7488 bytes each, twenty times a second to show a CPU figure that
 * moves once a second. Measured at 9.710 ms worst paint, idle, with nobody
 * touching the instrument.
 *
 * The cache is only valid while nothing else paints over the same pixels,
 * so ui_body_clear drops it exactly as it drops the text cache.
 */
#define UI_BAR_SLOTS 12

typedef struct {
    int16_t  x, y, w, h;
    int16_t  fill;                  /* -1: never drawn */
    uint16_t col;
} ui_bar_t;

static ui_bar_t ui_bars[UI_BAR_SLOTS];

static void ui_bar_reset(void)
{
    uint8_t i;
    for (i = 0; i < UI_BAR_SLOTS; i++) ui_bars[i].fill = -1;
}

/* `q` of `qmax`, left to right. Returns nothing: a caller draws as before
 * and the skip happens underneath, which is what keeps the pages readable. */
static void ui_bar(uint8_t slot, int32_t x, int32_t y, int32_t w, int32_t h,
                   uint32_t q, uint32_t qmax, uint16_t col)
{
    /* 32-bit, deliberately. The first draft widened this to uint64_t out of
     * habit and that is a 64-bit DIVIDE -- a __udivdi3 call, in a function
     * that runs several times per frame, for an operand that cannot
     * overflow: q is clamped to qmax (127 for a meter, 100 for a load) and
     * w is at most the screen, so the product is under 30,000. dsp/ bans
     * these outright and firmware/ has no reason to want one either. */
    uint32_t cl = q > qmax ? qmax : q;
    int32_t  f  = qmax ? (int32_t)((cl * (uint32_t)w) / qmax) : 0;
    ui_bar_t *c;

    if (slot >= UI_BAR_SLOTS) {               /* uncached: draw both halves */
        if (f > 0)
            lcd_fill((uint32_t)x, (uint32_t)y, (uint32_t)f, (uint32_t)h, col);
        if (f < w)
            lcd_fill((uint32_t)(x + f), (uint32_t)y, (uint32_t)(w - f),
                     (uint32_t)h, C_TRACK);
        return;
    }

    c = &ui_bars[slot];

    /* ONLY THE PIXELS THAT CHANGED, which is the whole reason a live
     * overview fits in the paint budget.
     *
     * The first version of this redrew both halves of the bar whenever the
     * fill moved by a pixel, and measured 8.568 ms worst paint on an idle
     * HOME -- barely better than the 9.710 ms of the text-only page it
     * replaced, because three 232 x 5 meters are 2,320 bytes each and a
     * sounding drone moves all three on most frames.
     *
     * A bar only ever changes between its old fill and its new one. Growing
     * paints the new span in the bar's colour; shrinking paints the
     * abandoned span back to track. On a drone holding a steady level that
     * is a few pixels -- tens of bytes -- and on a level that has not moved
     * at all it is nothing, which is what the equality test below catches.
     *
     * Geometry or colour changing invalidates the whole thing: the span
     * arithmetic only holds while the bar is in the same place, the same
     * size and the same colour, and a meter going red on a clip is exactly
     * the case where it is not. */
    if (c->fill >= 0 && c->col == col && c->x == (int16_t)x &&
        c->y == (int16_t)y && c->w == (int16_t)w && c->h == (int16_t)h) {
        int32_t f0 = c->fill;
        if (f == f0) return;
        if (f > f0)
            lcd_fill((uint32_t)(x + f0), (uint32_t)y, (uint32_t)(f - f0),
                     (uint32_t)h, col);
        else
            lcd_fill((uint32_t)(x + f), (uint32_t)y, (uint32_t)(f0 - f),
                     (uint32_t)h, C_TRACK);
        c->fill = (int16_t)f;
        return;
    }

    c->x = (int16_t)x; c->y = (int16_t)y;
    c->w = (int16_t)w; c->h = (int16_t)h;
    c->fill = (int16_t)f; c->col = col;

    if (f > 0)
        lcd_fill((uint32_t)x, (uint32_t)y, (uint32_t)f, (uint32_t)h, col);
    if (f < w)
        lcd_fill((uint32_t)(x + f), (uint32_t)y, (uint32_t)(w - f),
                 (uint32_t)h, C_TRACK);
}

/* --- a picture that is only repainted when its subject moved -------------
 *
 * THE EXPENSIVE THING ON THIS INSTRUMENT IS A CANVAS. The EQ curve is
 * 240 x 70 -- 33,600 bytes, 22.4 ms of blocking SPI -- and it was blitted
 * on EVERY DETENT of four knobs, including the three that do not change
 * its shape at all and including a detent that moved a value by one step
 * in a direction the cartoon cannot show.
 *
 * ui_env_tick already solved this once, for one page, by hand: the ADSR
 * stage labels are drawn separately from the curve so that moving the
 * highlight costs two text cells rather than a 30,720-byte blit. This is
 * that idea as a rule instead of a special case. A body computes a
 * signature over the values ITS PICTURE DEPENDS ON, and the canvas is
 * rebuilt only when that signature moves. Labels and readouts are cheap
 * and are drawn every time.
 *
 * It is a single slot rather than one per body because only one body is on
 * screen at a time, and page changes reset it through ui_body_clear -- a
 * body arriving after a clear MUST repaint, or it inherits whatever the
 * outgoing page left on the glass.
 */
static uint32_t ui_pic_drawn = ~0u;

static void ui_pic_reset(void) { ui_pic_drawn = ~0u; }

static int ui_pic_changed(uint32_t sig)
{
    if (sig == ui_pic_drawn) return 0;
    ui_pic_drawn = sig;
    return 1;
}

/* --- what a voice is actually playing ------------------------------------
 *
 * In CENTI-HERTZ, because the question these pages exist to answer is about
 * the difference between two of them and that difference is fractions of a
 * hertz. Two voices seven cents apart at C3 beat once every four seconds --
 * which is the entire sound of a detuned drone, and nothing on this
 * instrument showed it.
 *
 * Same equal-tempered table ui_hz uses, so a pitch read here and a cutoff
 * read there cannot disagree about what a semitone is.
 */
static uint32_t ui_voice_chz(uint8_t v)
{
    static const uint16_t kSemi[12] = {        /* 2^(n/12) in Q12 */
        4096, 4339, 4596, 4868, 5157, 5462,
        5786, 6129, 6492, 6877, 7286, 7719
    };
    int32_t  note = (int32_t)ui_note_of(v);
    int32_t  oct  = (int32_t)fm1_drone_get_param(v, P_OCTAVE)
                  - (int32_t)FM1_PDEF[P_OCTAVE].def;
    int32_t  cents = (int32_t)fm1_drone_get_param(v, P_DETUNE)
                   - (int32_t)FM1_PDEF[P_DETUNE].def;
    int32_t  semis, o, rem;
    uint32_t chz;

    semis = note + oct * 12 - 69;
    o = semis / 12; rem = semis % 12;
    if (rem < 0) { rem += 12; o -= 1; }

    chz = (44000u * (uint32_t)kSemi[rem]) >> 12;      /* centi-Hz at 2^0 */
    if (o >= 0) { if (o > 10) o = 10; chz <<= (uint32_t)o; }
    else        { if (o < -10) o = -10; chz >>= (uint32_t)(-o); }

    /* The detune, as a ratio. 2^(c/1200) is within 0.02% of 1 + c/1731 over
     * the +-100 cents this knob reaches, and a cartoon of a beat rate does
     * not need the exponential -- but the LINEAR form is what keeps this
     * integer, and it is applied as a Q16 multiply so the centi-hertz
     * survive. 65536 / 1731 = 37.86. */
    if (cents) {
        int32_t f = 65536 + (cents * 38);
        if (f < 1) f = 1;
        chz = (uint32_t)(((uint64_t)chz * (uint32_t)f) >> 16);
    }
    return chz;
}

/* --- HOME: what the instrument is doing ----------------------------------
 *
 * THE PAGE THE DEVICE BOOTS INTO, and the one it is looked at on while it
 * is playing rather than being edited. It had four rows of text and a CPU
 * figure, and was described by its owner as bland -- which it was, but the
 * more interesting fault was that it was also the most EXPENSIVE thing
 * running when nobody was touching the instrument.
 *
 * What a drone player needs from across a room, in order:
 *
 *   1. which voices are sounding, and on what. Not "is the voice enabled"
 *      -- a voice can be unmuted, routed, and silent because its envelope
 *      is at rest, and that is a normal state on this instrument rather
 *      than a fault. So the mute flag and the METER are drawn side by side
 *      and they answer different halves of the question.
 *   2. whether the work is saved. The patch is never written on a timer,
 *      so this marker is the only warning there is.
 *   3. how much of the chip is left.
 *
 * The USB REC/FLOW/GO/PKT row that used to sit here has gone to GLO/BENCH,
 * where the rest of the diagnostics live. It was half the idle paint cost
 * of this page, it changes on its own at a kilohertz, and it answers a
 * question about a host rather than about the instrument.
 */
static void ui_body_home(void)
{
    uint8_t v, solo = ui_solo_voice();
    uint32_t n = load_frames ? load_frames : 1u;
    uint32_t pk = (load_peak * 441u) / (2400u * n);
    char line[40];
    uint32_t i;

    for (v = 0; v < UI_VOICES; v++) {
        int32_t  y    = Y_BODY + 2 + (int32_t)v * 30;
        uint8_t  sh   = fm1_drone_get_param(v, P_SHAPE) % FM1_NSHAPES;
        uint8_t  dest = fm1_drone_get_param(v, P_DEST) % DEST_NDEST;
        uint8_t  on   = ui_voice_on(v);
        uint8_t  met  = fm1_drone_meter(v);
        int      heard = on && dest != DEST_OFF &&
                         (solo == SOLO_NONE || solo == v);
        /* The SELECTED voice is what every other page is editing and what
         * the keys and MUTE act on, so it is picked out here whatever its
         * state -- you have to be able to see which one you are about to
         * change. An unheard voice is dim; a heard one is lit. */
        uint16_t col = (v == ui_voice()) ? C_ACC : (heard ? C_ON : C_TRACK);
        char nb[8];

        /* Line 1: who, and what note. */
        i = 0;
        line[i++] = (char)('1' + v);
        line[i++] = ' ';
        ui_note_text(ui_note_of(v), nb);
        ui_str(line, &i, nb);
        line[i] = 0;
        draw_text_cached((uint8_t)(10 + v * 4), 4, y, 52, &FONT_S, line,
                         col, 0);

        /* The shape, which is what the voice IS. Given the width because
         * it is the longest thing on the row and the one most worth
         * reading -- "WAVE PARAPHONIC" does not fit anywhere narrower. */
        draw_text_cached((uint8_t)(11 + v * 4), 58, y, 124, &FONT_S,
                         FM1_SHAPE_NAME[sh], col, 0);

        /* Why a voice is not being heard, named rather than left to be
         * inferred from a dark meter. These are different problems with
         * different fixes and a silent voice looks identical in all three.
         * SOLO is shown on the voice that HAS it, so the one row that is
         * causing the others to be quiet says so. */
        i = 0;
        if (solo == v)             ui_str(line, &i, "SOLO");
        else if (!on)              ui_str(line, &i, "MUTE");
        else if (dest == DEST_OFF) ui_str(line, &i, "----");
        else if (solo != SOLO_NONE) ui_str(line, &i, "    ");
        else                       ui_str(line, &i, FM1_DESTNAME[dest]);
        line[i] = 0;
        draw_text_cached((uint8_t)(12 + v * 4), 186, y, 50, &FONT_S, line,
                         solo == v ? C_GREEN
                                   : (heard ? C_GREY : C_RED), 0);

        /* The meter: is this voice making a sound RIGHT NOW. Cached by
         * pixel length, so a steady drone costs nothing. Clipping takes
         * the whole bar red, the same rule the mixer ladder uses -- an
         * overload should be readable from across a room. */
        ui_bar((uint8_t)v, 4, y + 18, 232, 5, met, 127u,
               fm1_drone_clipping(v) ? C_RED : (heard ? col : C_TRACK));
    }

    /* --- the footer: headroom, and whether it is saved -------------------
     *
     * PEAK rather than the instantaneous load, because an average is the
     * statistic that hides the problem: an engine that fits on average and
     * overruns one block in fifty is an engine that clicks once a second.
     * Same thresholds and the same colours as the BENCH page, so the two
     * screens cannot disagree about what counts as tight. */
    /* TWO CELLS, NOT ONE, and the split is a paint decision rather than a
     * layout one. These two facts change at completely different rates --
     * the load figure moves whenever the peak climbs, the saved marker
     * moves when you press something -- and a single 232 x 16 cell holding
     * both is 7,424 bytes, 4.95 ms, repainted every time the FASTER one
     * moves. Cut at the point where the rates differ and the expensive
     * half is a third of the width. */
    i = 0;
    ui_str(line, &i, "LOAD ");
    ui_u8((uint8_t)(pk > 255u ? 255u : pk), line + i);
    i += 3;
    ui_str(line, &i, "%");
    line[i] = 0;
    draw_text_cached(22, 4, Y_BODY + 94, 86, &FONT_S, line,
                     pk >= 90u ? C_RED : (pk >= 60u ? C_ACC : C_GREY), 0);

    /* THE UNSAVED MARKER, in words. The header's '*' is the canonical one
     * and stays; this is the same fact at a size that can be read without
     * looking for it, on the page that is on screen while you play. */
    draw_text_cached(23, 96, Y_BODY + 94, 140, &FONT_S,
                     ui_patch_dirty() ? "UNSAVED" : "SAVED",
                     ui_patch_dirty() ? C_ACC : C_TRACK, 0);

    ui_bar(8, 4, Y_BODY + 112, 232, 4, pk, 100u,
           pk >= 90u ? C_RED : (pk >= 60u ? C_ACC : C_GREEN));
}

/* --- STORE: the patch, and what writing it costs -------------------------
 *
 * THIS PAGE USED TO DRAW NOTHING. It was reached by a dedicated button and
 * gave a header, four dashes and 118 px of black.
 *
 * What belongs on it is not a file browser -- there is one slot, because a
 * patch is ~687 bytes and the settings sector is 256 (UX_DESIGN section 10,
 * open decision 4). What belongs on it is the DECISION: whether the sound
 * on the instrument right now survives the power being pulled, how to make
 * it survive, and why that is not automatic.
 *
 * The last part is the one worth having on a screen. Saving is by hand
 * because a flash erase masks interrupts for 17.4 ms and a drone never
 * stops to let it happen -- so the write is audible, every time. A player
 * who knows that presses SHIFT+PATCH between phrases instead of in the
 * middle of one, and a player who does not think the instrument glitched.
 */
static void ui_body_store(void)
{
    int dirty = ui_patch_dirty();

    draw_text_box(0, Y_BODY + 6, 240, &FONT_L, dirty ? "UNSAVED" : "SAVED",
                  dirty ? C_ACC : C_GREEN, 1);

    draw_text_box(0, Y_BODY + 46, 240, &FONT_S,
                  dirty ? "SHIFT + PATCH TO WRITE"
                        : "FLASH MATCHES THE PANEL", C_GREY, 1);

    /* Both lines always, not only while dirty: the cost of a write is a
     * property of the instrument, and somebody reading this page to find
     * out how saving works should not have to make it dirty first. */
    draw_text_box(0, Y_BODY + 74, 240, &FONT_S,
                  "A WRITE ERASES A SECTOR", C_TRACK, 1);
    draw_text_box(0, Y_BODY + 92, 240, &FONT_S,
                  "AND DROPS AUDIO FOR 17 MS", C_TRACK, 1);
}

/* --- PITCH: three voices against each other ------------------------------
 *
 * ANOTHER PAGE THAT DREW NOTHING, and the one where that cost the most.
 *
 * This is a three-voice drone machine. The single thing a player is doing
 * on this page is setting how the voices sit against one another, and the
 * audible result of a few cents of detune is not a pitch at all -- it is a
 * BEAT, a slow swell in and out as the two waves walk past each other. Two
 * voices seven cents apart at C3 beat once every four seconds. That rate is
 * the sound, it is what the DETUNE knob is really setting, and the screen
 * said `064` and left the player to count it by ear.
 *
 * So the page shows the three pitches, the interval between them in cents,
 * and the beat period of each pair. All of it from the same equal-tempered
 * table the filter cutoffs are read through.
 *
 * Text and nothing else -- no canvas, so this is cheap enough to sit in the
 * 20 Hz tick, which it needs to because the notes change under it.
 */
static void ui_body_pitch(void)
{
    uint32_t chz[UI_VOICES];
    uint8_t  v, a, b, row = 0;
    char     line[40], nb[8];
    uint32_t i;

    for (v = 0; v < UI_VOICES; v++) {
        int32_t cents = (int32_t)fm1_drone_get_param(v, P_DETUNE)
                      - (int32_t)FM1_PDEF[P_DETUNE].def;
        int32_t oct   = (int32_t)fm1_drone_get_param(v, P_OCTAVE)
                      - (int32_t)FM1_PDEF[P_OCTAVE].def;
        chz[v] = ui_voice_chz(v);

        i = 0;
        line[i++] = (char)('1' + v);
        line[i++] = ' ';
        ui_note_text((uint8_t)((int32_t)ui_note_of(v) + oct * 12), nb);
        ui_str(line, &i, nb);
        while (i < 8u) line[i++] = ' ';

        /* The detune in cents, signed, with its unit -- the same K_CENTS
         * spelling the knob above it uses, so the two cannot be read as
         * different quantities. */
        ui_i16(cents, line + i);
        while (line[i]) i++;
        line[i++] = 'C';

        /* And what that is in hertz, which is what beats. */
        while (i < 18u) line[i++] = ' ';
        ui_sig4(chz[v] * 10u, "Hz", line + i);
        while (line[i]) i++;
        line[i] = 0;

        draw_text_cached((uint8_t)(10 + v), 4, Y_BODY + 2 + (int32_t)v * 18,
                         232, &FONT_S, line,
                         v == ui_voice() ? C_ACC : C_ON, 0);
    }

    lcd_fill(4, Y_BODY + 58, 232, 1, C_TRACK);

    /* --- the beat rates, pair by pair ------------------------------------
     *
     * As a PERIOD, not a frequency: "4.2s" is a thing you can hear and
     * count, "0.24 Hz" is a thing you then have to divide. The same choice
     * ui_rate already makes for a slow LFO, and for the same reason.
     *
     * Two voices more than about 20 Hz apart are not beating, they are an
     * interval -- there is no swell to hear, only two notes -- so those
     * read `--` rather than a period of 50 ms that describes nothing. A
     * pair at exactly the same pitch reads LOCK: no beat at all, which is
     * a real and useful setting rather than a missing answer.
     */
    for (a = 0; a < UI_VOICES; a++) {
        for (b = (uint8_t)(a + 1); b < UI_VOICES; b++) {
            uint32_t hi = chz[a] > chz[b] ? chz[a] : chz[b];
            uint32_t lo = chz[a] > chz[b] ? chz[b] : chz[a];
            uint32_t d  = hi - lo;

            i = 0;
            line[i++] = (char)('1' + a);
            line[i++] = '-';
            line[i++] = (char)('1' + b);
            line[i++] = ' ';
            if (!d)                ui_str(line, &i, "LOCK");
            else if (d > 2000u)    ui_str(line, &i, "--");
            else if (d < 10u)      ui_str(line, &i, ">99s");
            else {
                /* centi-hertz to tenths of a second: 1000 / d. */
                uint32_t s10 = 1000u / d;
                ui_sig4(s10 * 100u, "s", line + i);
                while (line[i]) i++;
            }
            line[i] = 0;
            draw_text_cached((uint8_t)(16 + row), 4 + (int32_t)row * 78,
                             Y_BODY + 66, 76, &FONT_S, line,
                             (!d || d > 2000u) ? C_TRACK : C_ON, 0);
            row++;
        }
    }

    draw_text_cached(22, 4, Y_BODY + 90, 232, &FONT_S,
                     "BEAT PERIOD PER PAIR", C_TRACK, 0);
}

/* --- FILT: what the filter is doing to the sound -------------------------
 *
 * The third page that drew nothing, and the one with the most obvious gap:
 * a filter page with a CUTOFF, a RESONANCE and a SLOPE on it, and no
 * picture of the curve those three describe.
 *
 * A CARTOON, not a transfer function -- exactly the argument ui_body_eq
 * already makes and for the same reason. A real magnitude response needs a
 * square root and a logarithm per pixel and there is no FPU; what a player
 * reads off a curve is which way it bends and how hard, which is the shape
 * rather than the decibels. Piecewise-linear in dB, straight from the knob
 * values.
 *
 * THE OTHER FILTER IS DRAWN BEHIND IT, dim. F1 and F2 are in series on one
 * voice, so what reaches the ear is the sum of the two curves, and a page
 * that showed only the one being edited would be showing half the answer --
 * a lowpass at 2 kHz under a highpass at 4 kHz is silence, and on the old
 * page there was no screen on which to notice.
 */
#define FLT_CV_H  62

/* dB at `dx` pixels from the corner, for one filter. Same 15 px per octave
 * as the EQ, so the two pages' slopes are directly comparable.
 *
 * THE FIRST VERSION OF THIS DREW A LOWPASS THAT CUT THE BASS, and a
 * resonance peak shaped like a slab. Both faults are worth recording,
 * because the second one is a judgement and the first was a plain inversion
 * anybody could repeat:
 *
 *   - the two sub-corner branches were the wrong way round. `dx <= -CRV_OCT`
 *     -- an octave or more BELOW the corner, where a lowpass must be flat --
 *     took the ramp `pk * (CRV_OCT + dx) / CRV_OCT`, which is NEGATIVE and
 *     UNBOUNDED as dx falls: at two octaves below it reads -pk, at six
 *     octaves -5*pk. Scaled by resonance, so turning RES up visibly cut the
 *     bottom out of a lowpass. The branch between -CRV_OCT and 0 returned a
 *     flat `pk` instead of the ramp, which is the other half of the same
 *     mistake and is what made the peak a one-octave PLATEAU.
 *   - even transposed, the bump's width was fixed. Resonance raises a peak
 *     AND narrows it; a lift that is always an octave wide reads as a step
 *     in the response rather than as a resonance.
 *
 * So the shape is built the other way round now: a BASE curve that is what
 * the mode does with no resonance at all, plus a BUMP at the corner that is
 * the resonance and nothing else. The two are independent, which is both
 * easier to be right about and closer to what the filter does.
 */
static int32_t ui_filt_db(uint8_t mode, uint8_t poles, int32_t dx,
                          int32_t res)
{
    static const int32_t SLOPE[FP_NPOLES] = { 6, 12, 24 };  /* dB/octave */
    int32_t m  = mode % F_NMODES;
    int32_t s  = SLOPE[poles % FP_NPOLES];
    int32_t ad = dx < 0 ? -dx : dx;
    int32_t pk, w, bump;

    if (m == F_OFF) return 0;

    /* THE RESONANT PEAK: height rises with RES, half-width falls with it.
     * Same idiom as ui_band_db's `w = 4 + (127 - res) / 8`, so the EQ page
     * and this one draw resonance the same way and a player reading one has
     * learned the other.
     *
     *   res   0  ->  pk  0 dB, w 13 px   nothing, however wide
     *   res  64  ->  pk  9 dB, w  8 px
     *   res 127  ->  pk 18 dB, w  3 px   tall and narrow, which is the sound
     *
     * Triangular rather than curved: this is a cartoon, the canvas is 62 px
     * tall, and a straight ramp to a point reads unambiguously as a peak. */
    pk = res * CRV_DB_MAX / 127;
    w  = 3 + (127 - res) / 12;
    bump = ad >= w ? 0 : pk * (w - ad) / w;

    switch (m) {
    case F_LP:
    case F_HP:
        /* HIGHPASS is the lowpass mirrored, so one arm of arithmetic serves
         * both -- which is also true of the filters themselves.
         *
         * FLAT IN THE PASSBAND, whatever the resonance does at the corner.
         * That is the property the old version broke. */
        if (m == F_HP) dx = -dx;
        return (dx <= 0 ? 0 : -dx * s / CRV_OCT) + bump;

    case F_BP:
        /* Falls away at the slope on BOTH sides, so a steep bandpass is
         * narrow and a 6 dB one is barely a filter at all -- which is the
         * fact the SLOPE knob is there to let you choose. */
        return -ad * s / CRV_OCT + bump;

    default:                                /* F_NOTCH */
        /* A notch is the bump upside down and nothing else: flat at 0 dB
         * everywhere, with a wedge taken out at the corner. Resonance
         * NARROWS it rather than deepening it -- a notch is already as deep
         * as it goes, and what Q buys is how much either side of it
         * survives. The old version scaled the DEPTH by resonance, which
         * had a zero-RES notch doing nothing at all. */
        return ad >= w ? 0 : -(CRV_DB_MAX + 12) * (w - ad) / w;
    }
}

static void ui_body_filt(void)
{
    uint8_t v  = ui_voice();
    /* WHICH filter this page is, asked of the page's own first knob rather
     * than of the page number -- F1 is page 3 and F2 is page 5 today, and
     * a body that knew that would be wrong the next time a page moved. */
    int      f2  = fm1_page_knob(&ui_nav, 0) == P_F2_CUT;
    uint8_t  ids[2][4] = {
        { P_F1_CUT, P_F1_RES, P_F1_TYPE, P_F1_POLE },
        { P_F2_CUT, P_F2_RES, P_F2_TYPE, P_F2_POLE }
    };
    uint8_t  cut[2], res[2], mode[2], pole[2];
    int32_t  cx[2];
    uint8_t  k;
    int32_t  x, mid = FLT_CV_H / 2, py[2], psum = FLT_CV_H / 2;
    uint32_t sig = 0;

    for (k = 0; k < 2u; k++) {
        cut[k]  = fm1_drone_get_param(v, ids[k][0]);
        res[k]  = fm1_drone_get_param(v, ids[k][1]);
        mode[k] = fm1_drone_get_param(v, ids[k][2]);
        pole[k] = fm1_drone_get_param(v, ids[k][3]);
        cx[k]   = (int32_t)cut[k] * 239 / 127;
        py[k]   = mid;
        sig = sig * 31u + cut[k];
        sig = sig * 31u + res[k];
        sig = sig * 31u + mode[k];
        sig = sig * 31u + pole[k];
    }
    sig = sig * 31u + (uint32_t)f2;

    /* The canvas is 240 x 62 -- 29,760 bytes, 19.8 ms of blocking SPI at
     * 12 MHz -- so it is rebuilt ONLY when one of the eight values above
     * moved. Turning a knob that this picture does not depend on, or
     * arriving here from a page that left these alone, costs the labels
     * and nothing more. */
    if (ui_pic_changed(sig)) {
        cv_begin(240, FLT_CV_H, C_BLACK);
        cv_line(0, mid, 239, mid, C_TRACK);                  /* 0 dB */

        /* TWO PASSES, so the sum lands ON TOP of the two filters rather
         * than being overwritten by whichever column was drawn after it.
         * One pass drew all three per column, which left the brightest and
         * most important curve buried under the next column's dim one. */
        for (x = 0; x < 240; x++) {
            for (k = 0; k < 2u; k++) {
                int32_t db = ui_clampi(ui_filt_db(mode[k], pole[k],
                                                  x - cx[k], (int32_t)res[k]),
                                       CRV_DB_MIN, CRV_DB_MAX);
                int32_t y = mid - db * mid / CRV_DB_MAX;
                /* Each filter in its own right, dim for the one that is not
                 * being edited. */
                if (x) cv_line(x - 1, py[k], x, y,
                               ((int)k == f2) ? C_ACC : C_TRACK);
                py[k] = y;
            }
        }

        /* AND THE SUM, which is what is actually HEARD -- the two filters
         * are in series on one voice, so a lowpass at 2 kHz under a highpass
         * at 4 kHz is silence, and this is the only line on the page that
         * says so.
         *
         * A LINE, not a run of points. cv_pset per column draws a dotted
         * vertical wherever the curve is steep, which on a 24 dB slope is
         * most of it -- the one place the curve matters most is the one
         * place points fail to join up. The two curves above were already
         * drawn with cv_line for exactly this reason; the sum was not. */
        for (x = 0; x < 240; x++) {
            int32_t sum = 0, y;
            for (k = 0; k < 2u; k++)
                sum += ui_clampi(ui_filt_db(mode[k], pole[k], x - cx[k],
                                            (int32_t)res[k]),
                                 CRV_DB_MIN, CRV_DB_MAX);
            y = mid - ui_clampi(sum, CRV_DB_MIN, CRV_DB_MAX) * mid
                      / CRV_DB_MAX;
            if (x) cv_line(x - 1, psum, x, y, C_ON);
            psum = y;
        }
        cv_blit(0, Y_BODY);
    }

    /* The readout, always: cheap, and the part that moves on every detent. */
    {
        char line[40];
        uint32_t i = 0;
        ui_str(line, &i, f2 ? "F2 " : "F1 ");
        ui_str(line, &i, FM1_FMODE_NAME[mode[f2] % F_NMODES]);
        line[i] = 0;
        draw_text_cached(10, 4, Y_BODY + FLT_CV_H + 4, 120, &FONT_S, line,
                         (mode[f2] % F_NMODES) == F_OFF ? C_TRACK : C_ACC, 0);

        i = 0;
        ui_str(line, &i, f2 ? "F1 " : "F2 ");
        ui_str(line, &i, FM1_FMODE_NAME[mode[!f2] % F_NMODES]);
        line[i] = 0;
        draw_text_cached(11, 128, Y_BODY + FLT_CV_H + 4, 108, &FONT_S, line,
                         C_TRACK, 0);

        /* THE TWO FILTERS IN SERIES, named when they cancel. A lowpass
         * under a highpass is a bandpass; a lowpass BELOW a highpass is
         * silence, and that is the configuration worth a word on screen
         * because it is the one that sounds broken. */
        i = 0;
        if ((mode[0] % F_NMODES) == F_LP && (mode[1] % F_NMODES) == F_HP &&
            cut[0] < cut[1])
            ui_str(line, &i, "SERIES GAP - LITTLE PASSES");
        else if ((mode[1] % F_NMODES) == F_LP &&
                 (mode[0] % F_NMODES) == F_HP && cut[1] < cut[0])
            ui_str(line, &i, "SERIES GAP - LITTLE PASSES");
        line[i] = 0;
        draw_text_cached(12, 4, Y_BODY + FLT_CV_H + 24, 232, &FONT_S, line,
                         C_RED, 0);
    }
}

/* --- CHAIN: the voice, end to end ----------------------------------------
 *
 * THE PICTURE fm1_pages.h HAS BEEN PROMISING IN A COMMENT FOR SOME TIME:
 * "the body draws the chain with the selected stage marked". It was never
 * written, so the SLOT page was four knobs over an empty screen and the one
 * thing that would have made a SELECT between two slots discoverable -- a
 * marker that moves when you turn it -- was the thing missing.
 *
 * The chain in signal order, each stage saying what is loaded in it, with
 * a box round the slot the knobs are driving. The stages that are not slots
 * are here because a slot's effect depends entirely on what it sits
 * between: a comb after a 24 dB lowpass is a different instrument from the
 * same comb in front of it, and until now there was no screen that showed
 * the order at all.
 */
static void ui_body_chain(void)
{
    /* Seven stages, in the order the sample travels. The two SLOTs sit
     * between the filters, which is what fm1_pages.h says they are for. */
    static const char *const STAGE[7] = {
        "OSC", "F1", "S1", "S2", "F2", "EQ", "AMP"
    };
    uint8_t v   = ui_voice();
    uint8_t sel = ui_nav.sel[SUBJ_SLOT] % FM1_SLOTS;
    uint8_t s;
    char    line[24];
    uint32_t i;

    for (s = 0; s < 7u; s++) {
        int32_t  x = 2 + (int32_t)s * 34;
        int      is_slot = (s == 2u || s == 3u);
        uint8_t  sn = (uint8_t)(s - 2u);
        int      active = 1;
        uint16_t col;

        /* What is LOADED in this stage, in its own vocabulary. An empty
         * stage reads as dashes and goes dim, which is information: the
         * chain is mostly empty on a new patch and that should look like
         * an empty chain rather than like a page that failed to draw. */
        i = 0;
        line[0] = 0;
        switch (s) {
        case 0:
            ui_u8(fm1_drone_get_param(v, P_SHAPE), line);
            break;
        case 1: case 4: {
            uint8_t m = fm1_drone_get_param(v, s == 1u ? P_F1_TYPE
                                                       : P_F2_TYPE)
                      % F_NMODES;
            /* Three characters: the column is 34 px and "BANDPASS" is not
             * going to fit. The full name is on the F1/F2 pages. */
            static const char *const SHORT[F_NMODES] = {
                "---", "LP", "BP", "HP", "NTC"
            };
            ui_str(line, &i, SHORT[m]);
            line[i] = 0;
            active = m != F_OFF;
            break;
        }
        case 2: case 3: {
            uint8_t t = fm1_drone_get_param(v, (uint8_t)P_SL(sn, P_SL_TYPE))
                      % SL_NTYPES;
            ui_str(line, &i, FM1_SLOT_NAME[t]);
            line[i] = 0;
            active = t != SL_OFF;
            break;
        }
        case 5: {
            /* The EQ is on when any band contributes. Three bands at mix
             * zero is a bypass, and the page says so rather than claiming
             * an EQ that is doing nothing. */
            uint8_t b, any = 0;
            for (b = 0; b < EQ_BANDS; b++)
                if (fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_MIX))) any = 1;
            ui_str(line, &i, any ? "ON" : "---");
            line[i] = 0;
            active = any;
            break;
        }
        default:
            ui_u8(fm1_drone_get_param(v, P_LEVEL), line);
            break;
        }

        col = is_slot && sn == sel ? C_ACC : (active ? C_ON : C_TRACK);

        draw_text_cached((uint8_t)(10 + s), x, Y_BODY + 10, 32, &FONT_S,
                         STAGE[s], active ? C_GREY : C_TRACK, 1);
        draw_text_cached((uint8_t)(17 + s), x, Y_BODY + 28, 32, &FONT_S,
                         line, col, 1);

        /* The arrow between stages, so this reads as a path rather than as
         * seven unrelated columns. */
        if (s < 6u)
            lcd_fill((uint32_t)(x + 32), (uint32_t)(Y_BODY + 34), 2u, 1u,
                     C_TRACK);
    }

    /* The box: four thin fills, because gfx.c has no rectangle outline and
     * a filled one would erase the text under it -- the same construction
     * ui_body_fxrows uses for the same reason. It IS the mapping: these
     * knobs belong to this stage. */
    {
        int32_t x = 2 + (int32_t)(2u + sel) * 34 - 1;
        int32_t y = Y_BODY + 6;
        lcd_fill((uint32_t)x, (uint32_t)y, 34u, 1u, C_ACC);
        lcd_fill((uint32_t)x, (uint32_t)(y + 42), 34u, 1u, C_ACC);
        lcd_fill((uint32_t)x, (uint32_t)y, 1u, 42u, C_ACC);
        lcd_fill((uint32_t)(x + 33), (uint32_t)y, 1u, 42u, C_ACC);
    }

    draw_text_cached(24, 4, Y_BODY + 62, 232, &FONT_S,
                     "SELECT PICKS THE SLOT", C_TRACK, 0);

    /* What the selected slot's two knobs mean, spelled from its type --
     * the same lookup the knob labels use, so the row under the picture
     * and the row under the knobs cannot disagree. */
    {
        uint8_t t = fm1_drone_get_param(v, (uint8_t)P_SL(sel, P_SL_TYPE))
                  % SL_NTYPES;
        i = 0;
        line[i++] = 'S';
        line[i++] = (char)('1' + sel);
        line[i++] = ' ';
        ui_str(line, &i, FM1_SLOT_NAME[t]);
        line[i] = 0;
        draw_text_cached(25, 4, Y_BODY + 84, 232, &FONT_S, line,
                         t == SL_OFF ? C_TRACK : C_ACC, 0);
    }
}

/* --- AMP: the voice's own output stage -----------------------------------
 *
 * Level, pan, mono and drive, with a meter -- the four knobs on this page
 * made visible. It is the per-voice half of what the MIX page does for the
 * four mixer channels, and it drew nothing at all.
 *
 * PAN IS DRAWN AS A POSITION, and goes dim when MONO is on. That mirrors
 * the rule the knob row already applies: a live-looking control that
 * changes nothing is the thing this instrument keeps being caught doing,
 * and the gain stage really does ignore PAN entirely while MONO is set.
 */
static void ui_body_amp(void)
{
    uint8_t v     = ui_voice();
    uint8_t lvl   = fm1_drone_get_param(v, P_LEVEL);
    uint8_t pan   = fm1_drone_get_param(v, P_PAN);
    uint8_t mono  = fm1_drone_get_param(v, P_MONO);
    uint8_t drive = fm1_drone_get_param(v, P_DRIVE);
    uint8_t dest  = fm1_drone_get_param(v, P_DEST) % DEST_NDEST;
    uint8_t met   = fm1_drone_meter(v);
    char    line[40];
    uint32_t i;

    draw_text_cached(10, 4, Y_BODY + 2, 60, &FONT_S, "LEVEL", C_GREY, 0);
    ui_bar(0, 68, Y_BODY + 4, 168, 10, lvl, 127u, C_ACC);

    draw_text_cached(11, 4, Y_BODY + 22, 60, &FONT_S, "OUT", C_GREY, 0);
    ui_bar(1, 68, Y_BODY + 24, 168, 10, met, 127u,
           fm1_drone_clipping(v) ? C_RED : C_GREEN);

    draw_text_cached(12, 4, Y_BODY + 44, 60, &FONT_S, "PAN",
                     mono ? C_TRACK : C_GREY, 0);
    if (mono) {
        /* Centred and dim: MONO forces centre, so the bar shows where the
         * signal actually is rather than where the knob is pointing. */
        ui_bipolar_bar(68, Y_BODY + 46, 168, 10, 0, C_TRACK);
    } else {
        ui_bipolar_bar(68, Y_BODY + 46, 168, 10,
                       ((int32_t)pan - 64) * 512, C_BLUE);
    }

    draw_text_cached(13, 4, Y_BODY + 66, 60, &FONT_S, "DRIVE", C_GREY, 0);
    ui_bar(2, 68, Y_BODY + 68, 168, 10, drive, 127u,
           drive ? C_ACC : C_TRACK);

    /* THE LAST ROW ENDS AT Y_BODY + 100 + 16 = 206, TWO PIXELS CLEAR OF
     * Y_KEYS. It was written at +108 first, which ends at 214 -- four rows
     * of pixels ON TOP OF THE KEYBOARD STRIP, in a region ui_body_clear
     * stops short of and so could never erase again.
     *
     * That is the exact mistake ui_body_mixer's comment records against
     * itself ("the first version put the destination row at y=210, on top
     * of the keyboard strip"), made a second time in a new body, which is
     * why the arithmetic is written out here as well:
     *
     *   body    Y_KEYS - Y_BODY        = 118 px
     *   rows    4 x (16 label + 6 gap) =  88
     *   footer  16 + a 2 px margin     =  18
     *                                    ---
     *                                    106, with 12 to spare
     */
    i = 0;
    ui_str(line, &i, "TO ");
    ui_str(line, &i, FM1_DESTNAME[dest]);
    if (mono) ui_str(line, &i, "      MONO");
    if (dest == DEST_OFF) ui_str(line, &i, "  NOT HEARD");
    line[i] = 0;
    draw_text_cached(14, 4, Y_BODY + 100, 232, &FONT_S, line,
                     dest == DEST_OFF ? C_RED : C_GREY, 0);
}

/* --- OUT: the last stage -------------------------------------------------
 *
 * GLO's first page drew nothing, which left MASTER, SPREAD and HAAS as
 * three numbers with no indication of what any of them does to the output.
 * Two of the three are STEREO controls, and a stereo control with no
 * picture is the hardest kind of knob to aim.
 *
 * OUT GAIN is deliberately not here -- it lives on MIX/SUM, which is the
 * only screen that shows what the output is actually doing. Turning up a
 * boost you cannot see the effect of is how an instrument ends up clipping
 * without anyone noticing, and that argument is written out in
 * fm1_pages.h.
 */
static void ui_body_out(void)
{
    uint8_t master = fm1_drone_get_global(G_MASTER);
    uint8_t spread = fm1_drone_get_global(G_SPREAD);
    int32_t haas   = (int32_t)fm1_drone_get_global(G_HAAS) - 64;
    uint8_t pk     = fm1_drone_sum_meter();

    draw_text_cached(10, 4, Y_BODY + 2, 60, &FONT_S, "MASTER", C_GREY, 0);
    ui_bar(0, 68, Y_BODY + 4, 168, 10, master, 127u, C_ACC);

    draw_text_cached(11, 4, Y_BODY + 22, 60, &FONT_S, "SUM", C_GREY, 0);
    ui_bar(1, 68, Y_BODY + 24, 168, 10, pk, 127u,
           pk >= 120u ? C_RED : (pk >= 96u ? C_BLUE : C_GREEN));

    /* --- the stereo field ------------------------------------------------
     *
     * SPREAD widens, HAAS leans. Drawn as one picture because they act on
     * the same thing and fight each other: a wide image pushed hard to one
     * side by a Haas delay is not wider, it is lopsided, and two numbers in
     * a column will never say that.
     *
     * The bar grows from the centre in BOTH directions by the spread, and
     * the whole of it slides by the Haas. L and R mark the ends so the
     * lean has something to be read against.
     */
    {
        int32_t cx = 4 + 232 / 2;
        int32_t half = 8 + (int32_t)spread * (232 / 2 - 12) / 127;
        int32_t lean = haas * (232 / 2 - 12) / 64;
        int32_t x0 = cx + lean - half, x1 = cx + lean + half;
        int32_t y = Y_BODY + 52;

        if (x0 < 4)   x0 = 4;
        if (x1 > 236) x1 = 236;

        draw_text_cached(12, 4, Y_BODY + 44, 60, &FONT_S, "FIELD", C_GREY, 0);

        /* Written edge to edge every time, so the image never has to be
         * cleared and never leaves a tail -- the self-erasing rule every
         * live element on this instrument follows. */
        lcd_fill(4, (uint32_t)y, (uint32_t)(x0 - 4), 12u, C_BLACK);
        lcd_fill((uint32_t)x0, (uint32_t)y, (uint32_t)(x1 - x0), 12u,
                 spread ? C_BLUE : C_TRACK);
        lcd_fill((uint32_t)x1, (uint32_t)y, (uint32_t)(236 - x1), 12u,
                 C_BLACK);
        /* The centre, so a mono image reads as a thing sitting in the
         * middle rather than as a bar that failed to grow. */
        lcd_fill((uint32_t)cx, (uint32_t)(y - 3), 1u, 18u, C_GREY);

        draw_text_cached(13, 4, Y_BODY + 70, 232, &FONT_S,
                         "L                                       R",
                         C_TRACK, 0);
    }

    {
        char line[40];
        uint32_t i = 0;
        ui_str(line, &i, spread ? "WIDE" : "MONO IMAGE");
        while (i < 12u) line[i++] = ' ';
        if (haas) {
            ui_str(line, &i, haas < 0 ? "LEANS L" : "LEANS R");
        }
        line[i] = 0;
        draw_text_cached(14, 4, Y_BODY + 94, 232, &FONT_S, line, C_TRACK, 0);
    }
}

/* --- the modulation matrix ------------------------------------------------
 *
 * Thirty-two rows in a window of seven, scrolled by SELECT, each showing
 * the whole connection: SOURCE, TARGET, CURVE, and how far the modulation is
 * actually swinging right now.
 *
 * The bar is the part that makes a table this long usable. A source and an
 * amount say a connection EXISTS; only the bar says whether it is doing
 * anything, which on a hundred-second LFO is a different question you would
 * otherwise answer by waiting.
 *
 * This replaced three pages of four fixed destinations where the SOURCE was
 * hidden under SHIFT. Nothing is hidden here -- four knobs, four controls --
 * so SHIFT on this page is free, and ALGORITHM uses it to jump a whole
 * target category at a time.
 *
 * WINDOWED rather than paged. Thirty-two rows do not fit and a page break
 * every seven would mean remembering which page slot 19 is on; a window that
 * follows the cursor means the cursor is always the thing you are looking
 * at. It scrolls only when the cursor would leave, so stepping through the
 * middle of the table holds the view still.
 */
#define UI_MTX_ROWS 7           /* 7 x 16 px fits Y_BODY..Y_KEYS */

static void ui_body_matrix(void)
{
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    uint8_t act = ui_nav.sel[SUBJ_MDSLOT];
    uint8_t top, r;

    /* Keep the cursor inside the window, and the window inside the table.
     * `top` is recomputed from the cursor every draw rather than stored:
     * a remembered scroll offset is one more piece of state to get out of
     * step with a row that moved. */
    top = act < UI_MTX_ROWS / 2u ? 0u : (uint8_t)(act - UI_MTX_ROWS / 2u);
    if (top + UI_MTX_ROWS > FM1_MD_SLOTS)
        top = FM1_MD_SLOTS > UI_MTX_ROWS
            ? (uint8_t)(FM1_MD_SLOTS - UI_MTX_ROWS) : 0u;

    for (r = 0; r < UI_MTX_ROWS; r++) {
        uint8_t  slot = (uint8_t)(top + r);
        int      off  = (int)p->stride * (int)slot;
        int32_t  y    = Y_BODY + 2 + (int32_t)r * 16;
        char     line[40], val[20];
        uint32_t i = 0;
        uint8_t  sv;
        uint16_t col;

        if (slot >= FM1_MD_SLOTS) break;
        sv  = ui_get(p->k[0] + off);
        col = slot == act ? C_ACC : (sv == MD_SRC_NONE ? C_TRACK : C_ON);

        /* Two digits, right-aligned, because slot 7 and slot 17 lining up
         * is what lets you find a row by counting rather than by reading. */
        line[i++] = slot < 9u ? ' ' : (char)('0' + (slot + 1u) / 10u);
        line[i++] = (char)('0' + (slot + 1u) % 10u);
        ui_str(line, &i, slot == act ? ">" : " ");

        ui_fmt(p->k[0] + off, val);
        ui_str(line, &i, val);

        /* The target and the curve are not worth showing on a row with no
         * source: they say nothing, and they make a dead row read as live.
         * Exactly the rule the cable table already uses. */
        if (sv != MD_SRC_NONE) {
            while (i < 10u) line[i++] = ' ';
            ui_fmt(p->k[1] + off, val);
            ui_str(line, &i, val);
            while (i < 21u) line[i++] = ' ';
            ui_fmt(p->k[2] + off, val);
            ui_str(line, &i, val);
        }
        line[i] = 0;

        draw_text_cached((uint8_t)(16 + r), 4, y, 168, &FONT_S, line, col, 0);
        ui_bipolar_bar(176, y + 4, 60, 9,
                       fm1_drone_mod_value(slot),
                       slot == act ? C_ACC : C_ON);
    }
}

/* --- an effect's sixteen controls, four rows of four ---------------------
 *
 * All four rows on screen at once, each showing its four parameters with
 * the TYPE's own names for them, and a box around the row the knobs are
 * driving. SHIFT + PRESETS moves the box.
 *
 * The whole table is visible on purpose. A reverb has a dozen controls and
 * a WIDTH has two; showing the set means you can see what an effect HAS
 * rather than finding out by scrolling through empty rows. The unused ones
 * read `----` and sit there greyed, which is information too.
 *
 * Drawn per row rather than per knob because the box is the point -- it is
 * what says "these four knobs are these four values", and without it the
 * four encoders would be editing a row nobody can identify.
 */
static void ui_body_fxrows(void)
{
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    uint8_t act = fm1_nav_bank_of(&ui_nav);
    uint8_t ch  = ui_nav.sel[SUBJ_FX];
    uint8_t t   = fm1_drone_get_global((uint16_t)G_FX(ch, G_FX_TYPE));
    uint8_t r, k;

    if (t >= FX_NTYPES) t = 0;

    for (r = 0; r < p->banks && r < 4u; r++) {
        int32_t y = Y_BODY + 2 + (int32_t)r * 28;
        uint16_t col = (r == act) ? C_ACC : C_GREY;

        /* The box: drawn as four thin fills rather than a rect outline,
         * because gfx.c has no rectangle primitive and a filled box would
         * erase the text under it. */
        if (r == act) {
            lcd_fill(2, (uint32_t)y - 2, 236, 1, C_ACC);
            lcd_fill(2, (uint32_t)y + 25, 236, 1, C_ACC);
            lcd_fill(2, (uint32_t)y - 2, 1, 28, C_ACC);
            lcd_fill(237, (uint32_t)y - 2, 1, 28, C_ACC);
        }

        for (k = 0; k < FM1_KNOBS; k++) {
            int      id = G_FX(ch, G_FX_P(1 + r * FM1_KNOBS + k));
            uint8_t  pk = (uint8_t)(r * FM1_KNOBS + k);
            int32_t  x  = 6 + (int32_t)k * 58;
            char     val[20];
            /* fm1_fx_pname, not FM1_FX_PN: on a reverb one of DAMP and
             * SHIMMR is always inert and the dash is what says so. The
             * `used` test below already greys a dashed slot and suppresses
             * its value, so the whole of the fix is which lookup this is. */
            const char *nm = fm1_fx_pname(t, pk, ui_fx_room(ch));
            int      used = nm[0] != '-';

            draw_text_cached((uint8_t)(16 + r * 2), x, y, 56, &FONT_S,
                             nm, used ? col : C_TRACK, 0);
            if (used) {
                ui_fmt(id, val);
                draw_text_cached((uint8_t)(17 + r * 2), x, y + 12, 56,
                                 &FONT_S, val, used ? C_ON : C_TRACK, 0);
            }
        }
    }
}

/* --- what the engine actually costs --------------------------------------
 *
 * Measured on the device. Every performance figure in this project so far
 * comes from an emulator that counts instructions and calls them cycles;
 * this is the one that does not.
 *
 * fm1_ticks() runs at 24 MHz, a fifteenth of the 360 MHz core, and the time
 * available for n frames is n/44100 seconds. So
 *
 *     percent = 100 * (ticks / 24e6) / (n / 44100)
 *             = ticks * 441 / (2400 * n)
 *
 * which stays inside int32 at any load the chip can produce.
 *
 * PEAK is what is shown next to it, because an average is the statistic
 * that hides the problem: an engine that fits on average and overruns one
 * block in fifty is an engine that clicks once a second.
 */
/* THE USB CAPTURE ENDPOINT, and nothing else -- this used to be the lower
 * half of a `ui_draw_load` that also printed CPU and PEAK, and it lived on
 * HOME.
 *
 * It has moved to BENCH for two reasons and only one of them is the paint
 * cost. The honest one first: this answers a question about a HOST, not
 * about the instrument. "Has the DAW opened the streaming interface" is not
 * something a player wants on the screen they look at while playing, and it
 * is sitting beside the rest of the diagnostics now.
 *
 * The other: it is 234 x 16, one lcd_data of 7,488 bytes, 4.99 ms at
 * 12 MHz -- and PKT changes at roughly a kilohertz, so printing it in
 * thousands was already needed to stop it missing its cache on every
 * single tick. Together with the CPU row above it, HOME measured 9.710 ms
 * worst paint sitting idle with nobody touching the instrument. That was
 * the most expensive thing running on a quiet device, to show two rows of
 * text.
 */
static void ui_draw_uac(int32_t y)
{
    /* The USB capture endpoint, on screen.
     *
     * The whole instrument rests on a DAW recording this device digitally,
     * and that was believed rather than observed for the entire project. It
     * is now observed, and it does not work: the endpoint enumerates, opens
     * and streams 44.1 kHz stereo, and carries digital zero, while the
     * analogue jack is audibly fine. Since uac_tap() reads the same buffer
     * the DAC does, two lines back, the fault is somewhere between the ring
     * and the host -- and usb.c already counts every step of that.
     *
     * REC is the state: alt (the host selected the streaming interface),
     * FLOW (it is actually taking packets) and GO (the ring is primed and
     * carrying the render rather than silence). Those three distinguish
     * "the host never asked" from "the host asks and we send nothing".
     * PKT is packets sent, which separates a dead endpoint from a live one
     * full of zeros. */
    {
        char u[40];
        uint32_t j = 0;
        uint32_t pkts = uac.pkts;

        ui_str(u, &j, "REC ");
        u[j++] = (char)('0' + (uac.alt     ? 1 : 0));
        ui_str(u, &j, " FLOW ");
        u[j++] = (char)('0' + (uac.flowing ? 1 : 0));
        ui_str(u, &j, " GO ");
        u[j++] = (char)('0' + (uac.go      ? 1 : 0));
        ui_str(u, &j, "  PKT ");
        /* THOUSANDS. At roughly a packet a millisecond the raw counter
         * changes on every tick, so the row never matched its cache and
         * repainted 234x16 pixels twenty times a second to show a number
         * nobody reads digit by digit. In thousands it moves about once a
         * second, which is all "is it still flowing" needs. */
        {
            uint32_t k = pkts / 1000u, d = 1000u;
            while (d) { u[j++] = (char)('0' + (k / d) % 10u); d /= 10u; }
            u[j++] = 'k';
        }
        u[j] = 0;
        draw_text_cached(11, 8, y, 232, &FONT_S, u,
                      uac.go ? C_ON : (uac.alt ? C_ACC : C_TRACK), 0);
    }
}

/* The EQ, drawn.
 *
 * This page was unusable without it. Four knobs serve three bands and SELECT
 * chooses which -- a selector with nothing on screen to point at, so the page
 * looked like it had one band and a mystery. The curve IS the fix: it shows
 * all three, marks the one the knobs are holding, and makes the selector
 * visible the moment you turn it.
 */
#define EQ_CV_H  70

static void ui_body_eq(void)
{
    uint8_t v = ui_voice();
    uint8_t sel = ui_nav.sel[SUBJ_BAND] % EQ_BANDS;
    int32_t mid = EQ_CV_H / 2;
    int32_t x, py = mid;
    uint8_t b;
    int32_t cx[EQ_BANDS];
    uint32_t sig = sel;

    for (b = 0; b < EQ_BANDS; b++)
        cx[b] = (int32_t)fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_FRQ))
              * 239 / 127;

    /* EVERY VALUE THE PICTURE BELOW IS BUILT FROM, and the selected band,
     * which moves a marker inside it. Thirteen bytes; anything not in here
     * cannot change a pixel of the canvas.
     *
     * THIS IS THE TALLEST CANVAS IN THE INSTRUMENT -- 240 x 70, 33,600
     * bytes, 22.4 ms of blocking SPI -- and until now it was rebuilt on
     * EVERY DETENT of four knobs. Most of those detents moved a value by
     * one step, which a cartoon fifteen pixels to the octave cannot
     * show: 22 ms of going deaf to redraw an identical picture.
     *
     * lcd.c still chunks it into thirty-three transfers of 1024 so the
     * pump runs across it when it IS redrawn. That stopped the repaint
     * from starving MIDI; this stops most of the repaints from happening. */
    for (b = 0; b < EQ_BANDS; b++) {
        sig = sig * 31u + fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_FRQ));
        sig = sig * 31u + fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_GAIN));
        sig = sig * 31u + fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_RES));
        sig = sig * 31u + fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_MIX));
        sig = sig * 31u + fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_MODE));
    }

    if (ui_pic_changed(sig)) {
        cv_begin(240, EQ_CV_H, C_BLACK);
        cv_line(0, mid, 239, mid, C_TRACK);                 /* 0 dB */

        for (x = 0; x < 240; x++) {
            int32_t db = 0, y;
            for (b = 0; b < EQ_BANDS; b++) {
                uint8_t mode = fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_MODE));
                int32_t gain = (int32_t)fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_GAIN)) - 64;
                int32_t res  = fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_RES));
                int32_t mix  = fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_MIX));
                /* MIX scales what the band contributes, so a band blended to
                 * half really is half a band on the curve. */
                db += ui_band_db(b, mode, x - cx[b], gain, res) * mix / 127;
            }
            db = ui_clampi(db, CRV_DB_MIN, CRV_DB_MAX);
            y = mid - db * mid / CRV_DB_MAX;
            if (x) cv_line(x - 1, py, x, y, C_ACC);
            py = y;
        }

        /* Each band's centre, the selected one picked out. This is the part
         * that makes SELECT discoverable: turn it and a marker moves -- so
         * `sel` is in the signature above, or turning it would move
         * nothing. */
        for (b = 0; b < EQ_BANDS; b++) {
            uint16_t col = (b == sel) ? C_ACC : C_TRACK;
            cv_rect(cx[b], b == sel ? 0 : mid - 4, 1, b == sel ? EQ_CV_H : 8, col);
        }
        cv_blit(0, Y_BODY);
    }

    {
        static const char *const BAND[EQ_BANDS] = { "LOW", "MID", "HIGH" };
        uint8_t mode = fm1_drone_get_param(v, (uint8_t)P_EQ(sel, P_EQ_MODE));
        char line[40];
        uint32_t i = 0;
        for (b = 0; b < EQ_BANDS; b++)
            draw_text_box((int32_t)b * 60 + 10, Y_BODY + EQ_CV_H + 6, 60,
                          &FONT_S, BAND[b], b == sel ? C_ACC : C_TRACK, 1);
        ui_str(line, &i, FM1_EQ_MODE_NAME[sel][mode & 1u]);
        line[i] = 0;
        draw_text_box(190, Y_BODY + EQ_CV_H + 6, 48, &FONT_S, line, C_ON, 1);
    }
}

/* `clear` blanks the body first. That is right when the PAGE CHANGES -- the
 * outgoing page's elements are arbitrary and nothing else erases them -- and
 * wrong on the 20 Hz tick, where the same elements are simply repainted in
 * place. There is no framebuffer, so a blanked body is visible on the glass
 * for the milliseconds the repaint takes: at twenty times a second that is
 * the flicker and the sweeping bands seen on MIX, LFO and MOD, the three
 * pages whose bodies are live enough to tick.
 *
 * Everything those pages draw is now self-erasing -- text boxes always were,
 * since draw_text_box blits an opaque canvas, and the bars and the fader are
 * now too -- so a tick needs no clear to be correct. */
/* A table page: every row at once, with the one ALGORITHM is pointing at
 * picked out. Generic over the page rather than written per page -- the
 * routing table and the modulation matrix are the same shape, and the
 * second one is thirty-two rows that nobody wants to hand-format.
 *
 * Reads the row's first two knob parameters, which is what a table row is:
 * the thing and the amount. */
static void ui_body_rows(void)
{
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    uint8_t act = fm1_nav_bank_of(&ui_nav);
    uint8_t r;

    for (r = 0; r < p->banks && r < 10u; r++) {
        char line[40], val[20];
        uint32_t i = 0;
        int off = (int)p->stride * (int)ui_nav.sel[p->subject]
                + (int)p->bstride * (int)r;
        int id0 = p->k[0] == PG_NONE ? PG_NONE : p->k[0] + off;
        int id1 = p->k[1] == PG_NONE ? PG_NONE : p->k[1] + off;

        line[i++] = (char)('1' + r);
        ui_str(line, &i, r == act ? " > " : "   ");
        if (id0 != PG_NONE) {
            ui_fmt(id0, val);
            ui_str(line, &i, val);
        }
        /* The amount is not worth showing on a cable that is unplugged --
         * it says nothing and reads as if the row were live. */
        if (id1 != PG_NONE && id0 != PG_NONE && ui_get(id0) != 0) {
            while (i < 14u) line[i++] = ' ';
            ui_fmt(id1, val);
            ui_str(line, &i, val);
        }
        line[i] = 0;
        draw_text_cached((uint8_t)(16 + r), 8, Y_BODY + 4 + (int32_t)r * 16,
                         224, &FONT_S, line,
                         r == act ? C_ACC : C_GREY, 0);
    }
}


/* --- CHAN: the four mixer channels ---------------------------------------
 *
 * The four things that voices and effects point AT, not the four voices.
 * This page used to draw voice strips, which is how it managed to look like
 * a mixer without being one.
 *
 * ALGORITHM picks the channel; SELECT is idle here on purpose, because it
 * moves the Subject globally and scrolling a mixer is not the same gesture
 * as choosing what to edit.
 */
static void ui_body_chan(void)
{
    uint8_t act = fm1_nav_bank_of(&ui_nav);
    uint8_t ch;

    for (ch = 0; ch < FD_MIX_CHANS; ch++) {
        int32_t x = MTR_X0 + (int32_t)ch * MTR_PITCH;
        uint8_t peak = fm1_drone_mix_meter(ch);
        uint8_t lvl  = fm1_drone_get_global(FD_G_MIX(ch, FD_G_MIX_LEVEL));
        uint8_t seg;
        char lab[16];
        uint32_t i = 0;

        for (seg = 0; seg < FM1_METER_SEGS; seg++) {
            int32_t y = MTR_BOT - (int32_t)(seg + 1) * (MTR_SEGH + MTR_GAP);
            uint16_t col = C_TRACK;
            if (peak >= FM1_METER_STEPS[seg])
                col = (seg < FM1_METER_GREEN) ? C_GREEN : C_BLUE;
            lcd_fill(x, y, 10, MTR_SEGH, col);
        }
        {
            int32_t top = MTR_BOT - MTR_H;
            int32_t cap = MTR_BOT - 4 - ((int32_t)lvl * (MTR_H - 8)) / 127;
            if (cap > top)
                lcd_fill((uint32_t)(x + 12), (uint32_t)top, 9u,
                         (uint32_t)(cap - top), C_BLACK);
            if (cap + 4 < MTR_BOT)
                lcd_fill((uint32_t)(x + 12), (uint32_t)(cap + 4), 9u,
                         (uint32_t)(MTR_BOT - cap - 4), C_BLACK);
            lcd_fill(x + 15, top, 2, MTR_H, C_TRACK);
            lcd_fill(x + 12, cap, 9, 4, ch == act ? C_ACC : C_MID);
        }
        lab[i++] = 'C'; lab[i++] = 'H'; lab[i++] = (char)('1' + ch);
        lab[i] = 0;
        draw_text_cached((uint8_t)(16 + ch), x - 8, MTR_NUM_Y, 38, &FONT_S,
                         lab, ch == act ? C_ACC : C_GREY, 1);
    }

    /* The selected strip is boxed, as on every page where SELECT or
     * ALGORITHM is choosing one of several. Every edge stays inside the
     * body, or the clear will not reach it when the row moves. */
    {
        int32_t x = MTR_X0 + (int32_t)act * MTR_PITCH - 10;
        int32_t y = Y_BODY;
        int32_t h = MTR_DST_Y - Y_BODY - 2;
        lcd_fill(x, y, 44, 1, C_RED);
        lcd_fill(x, y + h, 44, 1, C_RED);
        lcd_fill(x, y, 1, h, C_RED);
        lcd_fill(x + 43, y, 1, h, C_RED);
    }
}

/* --- SUM: the last stage -------------------------------------------------
 *
 * One channel, so it gets the page: a wide horizontal meter rather than a
 * quarter-width strip, and the trace underneath.
 *
 * The trace is PEAK PER SLICE, not a waveform. 240 pixels cannot show
 * 44,100 samples a second, and on a drone the shape of one cycle tells you
 * nothing -- what you want to see is the envelope breathing. Drawn as one
 * fill per column, which is 120 small transfers; it only runs on this page
 * and only on the tick.
 */
static void ui_body_sum(void)
{
    const int32_t MX = 10, MW = 220, MY = Y_BODY + 6, MH = 14;
    const int32_t SY = Y_BODY + 30, SH = 54;
    uint8_t pk = fm1_drone_sum_meter();
    int32_t fill = ((int32_t)pk * MW) / 127;
    int32_t i;

    /* The meter: a bar with its own track, so empty reads as empty rather
     * than as the page having failed to draw. */
    lcd_fill((uint32_t)MX, (uint32_t)MY, (uint32_t)MW, (uint32_t)MH, C_TRACK);
    if (fill > 0)
        lcd_fill((uint32_t)MX, (uint32_t)MY, (uint32_t)fill, (uint32_t)MH,
                 pk >= 120 ? C_RED : (pk >= 96 ? C_BLUE : C_GREEN));

    /* The trace, centred: each column is a peak mirrored about the middle,
     * which is what makes a quiet passage read as a thin line rather than
     * as a bar chart hugging the floor. */
    for (i = 0; i < FD_SCOPE_POINTS; i++) {
        int32_t x = MX + (i * MW) / FD_SCOPE_POINTS;
        int32_t w = (((i + 1) * MW) / FD_SCOPE_POINTS) - ((i * MW) / FD_SCOPE_POINTS);
        int32_t h = ((int32_t)fm1_drone_scope((uint8_t)i) * (SH / 2)) / 255;
        int32_t mid = SY + SH / 2;

        if (w < 1) w = 1;
        if (h < 1) h = 1;
        lcd_fill((uint32_t)x, (uint32_t)SY, (uint32_t)w,
                 (uint32_t)(mid - h - SY), C_BLACK);
        lcd_fill((uint32_t)x, (uint32_t)(mid - h), (uint32_t)w,
                 (uint32_t)(h * 2), C_ACC);
        lcd_fill((uint32_t)x, (uint32_t)(mid + h), (uint32_t)w,
                 (uint32_t)(SY + SH - mid - h), C_BLACK);
    }
}


/* --- the modulators, as columns -------------------------------------------
 *
 * Four bipolar columns filled from a centre line, one per modulator, with
 * the selected one picked out. Not a waveform: 240 pixels cannot draw an
 * LFO cycle usefully, and the question you actually have while patching is
 * not what shape it is -- you chose that -- but WHERE IT IS NOW, and
 * whether the one you are about to route is moving at all.
 *
 * Seeing all four at once is the point. A modulator on its own tells you
 * nothing about whether it is faster or deeper than the one next to it.
 */
static void ui_body_mods(void)
{
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    int is_env = (p->subject == SUBJ_ENV);
    uint8_t sel = ui_nav.sel[p->subject];
    const int32_t X0 = 26, W = 26, PITCH = 52;
    const int32_t TOP = Y_BODY + 10, H = 64;
    const int32_t MID = TOP + H / 2;
    uint8_t n;

    for (n = 0; n < 4u; n++) {
        int32_t x = X0 + (int32_t)n * PITCH;
        /* Both are Q15; an envelope only ever climbs, so its column fills
         * upward from the centre and an LFO's swings through it. */
        int32_t v = is_env ? fm1_drone_env_value(n) : fm1_drone_lfo_value(n);
        int32_t h = (v * (H / 2)) / 32768;
        char lab[8];
        uint32_t i = 0;

        if (h >  H / 2) h =  H / 2;
        if (h < -H / 2) h = -H / 2;

        /* Self-erasing: the whole column is written every tick, so there is
         * no trail to clear and the body never needs a wipe. */
        lcd_fill((uint32_t)x, (uint32_t)TOP, (uint32_t)W,
                 (uint32_t)(MID - (h > 0 ? h : 0) - TOP), C_BLACK);
        lcd_fill((uint32_t)x, (uint32_t)(MID + (h < 0 ? -h : 0)), (uint32_t)W,
                 (uint32_t)(TOP + H - MID - (h < 0 ? -h : 0)), C_BLACK);
        if (h)
            lcd_fill((uint32_t)x, (uint32_t)(h > 0 ? MID - h : MID),
                     (uint32_t)W, (uint32_t)(h > 0 ? h : -h),
                     n == sel ? C_ACC : C_BLUE);
        /* The centre line last, so a column at rest still reads as a
         * modulator sitting at zero rather than as a blank panel. */
        lcd_fill((uint32_t)x, (uint32_t)MID, (uint32_t)W, 1u,
                 n == sel ? C_ACC : C_TRACK);

        lab[i++] = is_env ? 'E' : 'L';
        lab[i++] = (char)('1' + n);
        lab[i] = 0;
        draw_text_cached((uint8_t)(16 + n), x - 6, TOP + H + 4, 38, &FONT_S,
                         lab, n == sel ? C_ACC : C_GREY, 1);
    }
}

static void ui_draw_body(int clear)
{
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    int alg;

    if (clear) ui_body_clear();

    /* Named, not inferred. This used to test `menu == M_MIX`, which was
     * true of BOTH mix pages -- so the bus page drew the voice mixer and
     * showed four voice strips where the channels should have been. */
    switch (p->body) {
    case PB_BENCH:  ui_body_bench();  return;
    case PB_CHAN:   ui_body_chan();   return;
    case PB_SUM:    ui_body_sum();    return;
    case PB_MODS:   ui_body_mods();   return;
    case PB_MTX:    ui_body_matrix(); return;
    case PB_FXROWS: ui_body_fxrows(); return;
    case PB_ENV:    ui_body_menv();   return;
    case PB_VCAENV: ui_body_env();    return;
    case PB_HOME:   ui_body_home();   return;
    case PB_STORE:  ui_body_store();  return;
    case PB_PITCH:  ui_body_pitch();  return;
    case PB_FILT:   ui_body_filt();   return;
    case PB_CHAIN:  ui_body_chain();  return;
    case PB_AMP:    ui_body_amp();    return;
    case PB_OUT:    ui_body_out();    return;
    default: break;
    }
    if (p->banks)               { ui_body_rows();  return; }
    /* NO MENU-NAME INFERENCE IS LEFT. The three tests that used to sit here
     * -- menu == M_HOME, M_ENV, M_LFO -- are all page BODIES now, which is
     * what the `body` field exists for and what its comment in fm1_pages.h
     * warns about: inference is how the bus page came to draw the voice
     * mixer. The M_LFO one was already dead, because both LFO pages carry
     * PB_MODS and both envelope pages carry PB_ENV, so ui_body_lfo had not
     * been reachable for some time. */

    /* The EQ page, asked of the table rather than hardcoded by page number:
     * its first knob is a band frequency. */
    if (p->subject == SUBJ_BAND) { ui_body_eq(); return; }

    if (p->alg == P_SHAPE && fm1_page_scope(&ui_nav) == SCOPE_VOICE) {
        ui_body_shapes();
        return;
    }

    /* A page whose first knob IS the destination is the routing page, in
     * either menu -- asked of the table rather than hardcoded per menu, so
     * adding a routed thing later needs no change here. */
    {
        int k0 = fm1_page_knob(&ui_nav, 0);
        const fm1_pdef_t *d0 = fm1_page_def(&ui_nav, k0);
        if (d0 && d0->kind == K_DEST) { ui_body_route(k0); return; }
    }

    /* Nothing generic left to draw. What ALGORITHM is holding used to be
     * printed here, which only worked for the pages that reach this far --
     * every page with a body of its own returned above it, so the modulator
     * columns, the ADSR curve and the mixer all had an ALGORITHM encoder
     * with no indication of where it had landed. It is in the header now,
     * on every page at once, and printing it twice here would just be two
     * places to disagree.
     */
    (void)alg;
}

/* What the body's LAYOUT depends on: which drawing function runs, and where
 * it puts its cells. NOT the values in those cells.
 *
 * That distinction is what lets a knob turn stop costing a whole page.
 * ui_draw cleared the body unconditionally, and ui_body_clear calls
 * ui_tc_reset -- so every repaint wiped the text cache and forced every
 * label, value and bar to repaint, about sixty milliseconds of blocking SPI
 * per detent. The cache only ever helped ui_tick.
 *
 * Clearing is not needed for a redraw that only changed values, because
 * nothing here leaves pixels behind: draw_text_box opens with cv_begin on
 * black so every text cell erases its own background, the mixer's meters and
 * faders write their whole column every frame, and ui_bipolar_bar fills the
 * gaps either side of its own travel. The mixer, LFO and MOD pages have been
 * proving this for a while -- ui_tick already repaints them with clear = 0.
 *
 * The ALGORITHM value is in the signature because it is a LAYOUT input, not
 * a value: it scrolls the shape list and swaps the routing rows, changing
 * how many cells there are and where. The four knob values are not. */
static uint32_t ui_body_sig(void)
{
    const fm1_page_t *p = fm1_nav_page(&ui_nav);
    int alg = fm1_page_alg(&ui_nav);
    uint32_t sig = ((uint32_t)ui_nav.menu << 24)
                 | ((uint32_t)ui_nav.page << 16)
                 | ((uint32_t)(ui_shift ? 1u : 0u) << 8);

    if (p && p->subject != SUBJ_NONE) sig |= (uint32_t)ui_nav.sel[p->subject];
    if (p && p->banks)                 sig ^= (uint32_t)fm1_nav_bank_of(&ui_nav) << 13;
    if (alg != PG_NONE)               sig ^= (uint32_t)ui_get(alg) << 9;

    /* A routing page's body is a list of who points where, so its ROW COUNT
     * moves with the destination -- "IN < V1 V2" becoming "IN < V1" is one
     * fewer row, and a row that disappears is the one thing on these pages
     * that does not erase itself. The same test ui_draw_body uses to pick
     * that body, so the two cannot disagree. */
    {
        int k0 = fm1_page_knob(&ui_nav, 0);
        const fm1_pdef_t *d0 = fm1_page_def(&ui_nav, k0);
        if (d0 && d0->kind == K_DEST) sig ^= (uint32_t)ui_get(k0) << 17;
    }
    return sig;
}

static void ui_draw(void)
{
    static uint32_t sig_drawn = ~0u;
    uint32_t sig;

    if (rescue_count) {
        char line[24];
        uint32_t i = 0;
        lcd_fill(0, 0, 240, Y_KEYS, C_BLACK);
        ui_tc_reset();
        draw_text_box(0, 70, 240, &FONT_L, "RESCUE IN", C_RED, 1);
        line[i++] = (char)('0' + rescue_count);
        ui_str(line, &i, " S");
        line[i] = 0;
        draw_text_box(0, 112, 240, &FONT_L, line, C_RED, 1);
        draw_text_box(0, 160, 240, &FONT_S, "LET GO TO CANCEL", C_GREY, 1);
        sig_drawn = ~0u;        /* this painted over the body */
        return;
    }
    /* The rescue screen paints over everything, so the next ordinary draw
     * has to start from a clear whatever the signature says. */
    sig = ui_body_sig();
    ui_draw_header();
    ui_draw_knobs();
    ui_draw_body(sig != sig_drawn);
    sig_drawn = sig;
}

/* The part of the current page that moves on its own, redrawn on a timer.
 *
 * Deliberately NOT the whole body. HOME's four voice rows change only when
 * something is pressed, so repainting them twenty times a second to update
 * one load line wastes the draw and leaves the page visibly torn -- half the
 * rows missing in any snapshot taken mid-repaint, which is exactly how this
 * was noticed. The mixer and the LFO page are different: their whole bodies
 * are live. */
static void ui_tick(void)
{
    if (rescue_count) { ui_draw(); return; }

    /* ASKED OF THE PAGE'S BODY, NOT OF ITS MENU. This was a switch over
     * ui_nav.menu with a fall-through and a special case inside it, and the
     * special case existed because one menu held two kinds of page: the LFO
     * menu's envelope pages are a picture of PARAMETERS with one highlight
     * moving on it, and ticking them whole redrew a 30720-byte curve twenty
     * times a second to move a word. Splitting MENV out has not made that
     * distinction go away -- it is a property of what the page DRAWS, not of
     * which button opened it -- so it is settled here by body, once.
     *
     * The rule: a body ticks if something on it moves WITHOUT anyone
     * touching a control. Everything else is repainted by ui_draw when its
     * signature changes, and repainting it here would be pixels spent to
     * show a value that cannot have moved. */
    switch (fm1_nav_page(&ui_nav)->body) {
    /* Five labels, one of which may have taken the highlight. Two cells at
     * most, and nothing at all while the stage holds -- which on a drone is
     * most of the time. */
    case PB_ENV:
        ui_env_tick();
        break;

    /* Live: meters, scope traces, modulator columns, matrix activity bars.
     * These move on their own and are the reason a tick exists. */
    case PB_HOME:
    case PB_CHAN:
    case PB_SUM:
    case PB_MODS:
    case PB_MTX:
    case PB_AMP:
    case PB_OUT:
    case PB_PITCH:
        ui_draw_body(0);
        break;

    default:
        break;
    }
}

/* --- LEDs -----------------------------------------------------------------
 * A menu button is lit while its menu is open and BLINKS when there are pages
 * behind the one showing. That blink is the only hint a menu has more than
 * one page -- without it, pages beyond the first are invisible. */
/* THE MENU ENUM'S ORDER IS THE PANEL'S ORDER, so this table is the top row
 * followed by the bottom row's three menu keys -- and a wrong entry is
 * visible as a row that does not read like the overlay, rather than as a
 * light that comes on in the wrong place three sessions later.
 *
 * DESIGNATED INITIALISERS because this is bug family 12 in miniature: an
 * array sized by a count, filled by hand, beside a table that grows. The
 * old form was POSITIONAL -- nine bare values whose meaning came from their
 * order -- so reordering the menu enum silently repointed every LED, and
 * this reorganisation did exactly that. Naming the index makes a reorder a
 * no-op and a typo a duplicate the compiler rejects.
 *
 * WHAT IS STILL NOT CAUGHT, said out loud rather than assumed away: adding a
 * menu and forgetting its key here leaves a zero, and zero is BTN_OCT_DOWN,
 * so the new menu would light the octave key and leave its own dark. C has
 * no way to assert "no element was defaulted" over a static array, and the
 * sentinel tricks that look like one only check the LENGTH, which is already
 * M_NMENU. If a menu is ever added, add its key in the same edit. */
static void ui_leds(void)
{
    static const uint8_t BTN[M_NMENU] = {
        [M_EDIT]  = UI_B_EDIT,  [M_LFO] = UI_B_LFO,   [M_ENV] = UI_B_ENV,
        [M_MENV]  = UI_B_MENV,  [M_FX]  = UI_B_FX,    [M_GLO] = UI_B_GLO,
        [M_PATCH] = UI_B_PATCH, [M_MIX] = UI_B_MIX,   [M_MTX] = UI_B_MTX,
    };
    uint8_t m;
    uint32_t blink = (fm1_ms / 400u) & 1u;

    for (m = 0; m < M_NMENU; m++) {
        uint8_t on = (uint8_t)(m == ui_nav.menu);
        if (on && fm1_menu_has_more(m) && blink) on = 0;
        fm1_led_key(BTN[m], on);
    }
    fm1_led_key(UI_B_SHIFT, ui_shift ? 1u : 0u);
}

/* --- encoders -------------------------------------------------------------
 * Returns non-zero if anything changed, so the caller can redraw and start
 * the save timer. */
/* What a turn of the encoders actually changed.
 *
 * These were one flag, and SELECT set it -- so moving the Subject marked the
 * PATCH dirty, and four seconds later the instrument erased and rewrote a
 * flash sector because you had looked at a different voice. A flash erase
 * stalls everything including the audio ISR. Nothing nav holds is saved in
 * the patch (patch_store writes notes, parameters and globals, not where you
 * were standing), so that write was always for nothing. */
#define UI_CH_DRAW   1u         /* the screen is stale */
#define UI_CH_PATCH  2u         /* a stored parameter moved */

static int ui_encoders(void)
{
    int changed = 0;
    int32_t e;
    uint8_t k;

    /* SELECT only ever chooses the Subject. Turning it never edits a value --
     * that is invariant 3, and the reason you can reach for it blind. */
    if ((e = fm1_enc_take(ENC_SELECT)) != 0) {
        fm1_nav_select(&ui_nav, e);
        changed |= UI_CH_DRAW;
    }

    /* PRESETS turns the page. It is reserved in UX_DESIGN section 2 for patch
     * slots, which Phase 4 will build; until then it was taken and discarded
     * every pass, which is a control that does nothing on an instrument whose
     * other answer is pressing a menu button four times. */
    if ((e = fm1_enc_take(ENC_PRESETS)) != 0) {
        /* PRESETS turns the PAGE; SHIFT + PRESETS turns the BANK of four
         * knobs within it. The same gesture at a finer grain, which is what
         * SHIFT is for here -- not a second function of its own.
         *
         * This is where a table's line moved to. ALGORITHM used to do it,
         * and that made one encoder mean a stored enum on most pages and a
         * cursor on five. It is always the page's mode now. */
        if (ui_shift) fm1_nav_bank_move(&ui_nav, e);
        else          fm1_nav_page_turn(&ui_nav, e);
        changed |= UI_CH_DRAW;
    }

    if ((e = fm1_enc_take(ENC_ALGORITHM)) != 0) {
        int alg = fm1_page_alg(&ui_nav);

        /* ALGORITHM is ALWAYS the page's stored mode now. It used to move a
         * table's line on five pages, which made one encoder mean a patch
         * value here and a cursor there; SHIFT + PRESETS moves banks. */
        if (fm1_nav_page(&ui_nav)->body == PB_BENCH) {
            /* SHIFT + ALGORITHM: THE FX PIPELINE, AND ITS 5.8 ms.
             *
             * A switch rather than a setting, and here rather than in the
             * patch, because what it trades is LATENCY for headroom and
             * that is a decision about the whole instrument, not about a
             * sound. It lives on this page because this page is where the
             * number it moves is displayed: flip it while the meter is in
             * view and the cost and the saving are on screen together.
             *
             * Not stored, and off at every boot. Nobody should inherit
             * 5.8 ms from a patch they loaded. */
            if (ui_shift) {
                fm1_drone_set_pipeline(!fm1_drone_pipeline());
                /* The old peak describes the old arrangement, and this one
                 * moves it by more than any knob on the instrument. */
                telemetry_clear();
            } else {
                /* Only UI_CH_DRAW, never UI_CH_PATCH: a load test
                 * overwrites the live patch and must not be able to reach
                 * the stored one. Marking it dirty here would let the idle
                 * save write a benchmark over somebody's work. */
                int32_t l = (int32_t)drone_bench_level() + (e > 0 ? 1 : -1);
                if (l < 0) l = 0;
                if (l >= BM_NLEVELS) l = BM_NLEVELS - 1;
                drone_bench_apply((uint8_t)l);
            }
            changed |= UI_CH_DRAW;
        } else if (alg != PG_NONE) {
            /* SHIFT jumps whole categories, which is what makes 48 shapes
             * navigable: three detents instead of thirty to get from a saw
             * stack to a bowed string. */
            if (ui_shift && alg == P_SHAPE) {
                uint8_t sh = fm1_drone_get_param(ui_voice(), P_SHAPE);
                int32_t c = (int32_t)fm1_shape_cat(sh) + (e > 0 ? 1 : -1);
                if (c < 0) c = 0;
                if (c >= FM1_NSHAPE_CATS) c = FM1_NSHAPE_CATS - 1;
                fm1_drone_set_param(ui_voice(), P_SHAPE,
                                    FM1_SHAPE_CAT[c].first);
            } else {
                ui_nudge(alg, ui_accel(ENC_ALGORITHM, e,
                                       fm1_page_def(&ui_nav, alg)));
            }
            changed |= UI_CH_DRAW | UI_CH_PATCH;
        }
    }

    for (k = 0; k < FM1_KNOBS; k++) {
        if ((e = fm1_enc_take((uint8_t)(ENC_KNOB1 + k))) != 0) {
            /* SHIFT reveals the second function of the SAME knob -- the
             * modulation source behind its depth. It still has no function
             * of its own (invariant 4), and on every page without a shift
             * layer it changes nothing. */
            uint8_t sh = (uint8_t)(fm1_drone_get_param(ui_voice(), P_SHAPE)
                                   % FM1_NSHAPES);
            /* Shaped, as the draw does -- or SHIFT + KNOB3 would EDIT a
             * different parameter from the one the screen is showing. */
            int id = ui_shift ? fm1_page_knob_shaped(&ui_nav, k, sh, 1)
                              : PG_NONE;
            int fine = 0;

            if (id == PG_NONE) {
                id = fm1_page_knob_shaped(&ui_nav, k, sh, 0);

                /* SHIFT JUMPS A WHOLE TARGET RUN, the same gesture that
                 * makes 48 shapes navigable.
                 *
                 * ONE STOP PER INSTANCE -- V1, V2, V3, ALL, FX1..FX4,
                 * MIX1..MIX4, GLOBAL -- and not one per CATEGORY, which is
                 * what it was. Six stops were right while an effect channel
                 * had three targets: the FX category was twelve wide and
                 * every target in it was within eleven clicks of a stop.
                 * Each channel has sixteen now, so the category is
                 * sixty-four wide and a stop at FX1 leaves FX4's ATTACK
                 * sixty-three clicks away -- which is the coarse control
                 * failing precisely where the extra targets are.
                 *
                 * Thirteen stops instead of five puts every one of the 111
                 * targets within fifteen clicks, the width of the widest
                 * run. FM1_MTJUMP is the ladder and the engine owns it.
                 *
                 * Here rather than on ALGORITHM because ALGORITHM is moving
                 * the ROW on this page, and the thing with runs is the
                 * target under knob 2. SHIFT is still only ever SHIFT --
                 * a coarser version of the same control, not a second one.
                 *
                 * Handled before the fine-edit branch below so that a target
                 * never offers precision mode: it is an enum, and a 1/256
                 * step of one is a knob that moves nothing. */
                if (ui_shift && id != PG_NONE) {
                    const fm1_pdef_t *td = fm1_page_def(&ui_nav, id);
                    if (td && td->kind == K_MODTGT) {
                        int32_t j = (int32_t)fm1_mtjump_at(ui_get(id))
                                  + (e > 0 ? 1 : -1);
                        if (j < 0) j = 0;
                        if (j >= FM1_MTJUMP_N) j = FM1_MTJUMP_N - 1;
                        ui_set(id, FM1_MTJUMP[j]);
                        changed |= UI_CH_DRAW | UI_CH_PATCH;
                        continue;
                    }
                }
                /* PRECISION MODE: SHIFT on a page with no shift layer.
                 *
                 * These are encoders, so the 128 steps a coarse turn offers
                 * were a storage limit, never a physical one. Held, a click
                 * is 1/256 of a coarse step and reaches the width Braids
                 * actually takes -- VOWEL blends across a 12-bit field and a
                 * coarse knob can only visit 16 of its 4096 positions.
                 *
                 * Only where those bits arrive somewhere (Drone::HasFine).
                 * The filter cutoffs were once excluded here, because the
                 * tuning table was indexed by whole MIDI notes and a fine
                 * click moved nothing; fm1_tpt_g interpolates within the
                 * semitone now, so they are offered.
                 *
                 * It cannot be offered on the MOD pages at all: SHIFT is
                 * spoken for there, picking the modulation source, and a
                 * modifier that means two things depending on the page is
                 * the invariant this surface is built on. */
                fine = ui_shift && ui_has_fine(id);
            }
            if (fine) {
                /* SQUARED acceleration, which the coarse turn does not get.
                 *
                 * A slow click stays exactly one sixteenth-bit step -- that is
                 * the whole point, and on VOWEL it is one position of a 4096
                 * blend. But 256 of them make a single coarse step, so at the
                 * coarse law's ceiling of 12 a deliberate turn needed twenty
                 * clicks to cross one, and the first version of this felt like
                 * a dead knob because of it.
                 *
                 * Squaring keeps the slow end at 1 and lifts the fast end to
                 * ~144, about half a coarse step a click. Magnitude only: the
                 * sign has to survive. */
                int32_t d = ui_accel((uint8_t)(ENC_KNOB1 + k), e, 0);
                int32_t m = d < 0 ? -d : d;
                if (fm1_page_scope(&ui_nav) == SCOPE_GLOBAL)
                    fm1_drone_nudge_global((uint16_t)id, d * m, 0);
                else
                    fm1_drone_nudge_param(ui_voice(), (uint8_t)id, d * m, 0);
                changed |= UI_CH_DRAW | UI_CH_PATCH;
                continue;
            }
            if (id != PG_NONE) {
                ui_nudge(id, ui_accel((uint8_t)(ENC_KNOB1 + k), e,
                                      fm1_page_def(&ui_nav, id)));
                changed |= UI_CH_DRAW | UI_CH_PATCH;
            }
        }
    }

    return changed;
}
