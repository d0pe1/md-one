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
_Static_assert(MD_SRC_KEY < MD_SRC_COUNT,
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
 *   overlay:   EDIT  SHIFT ENV   LFO   FX    GLO
 *              HOME  SAVE  MIX   MOD   MUTE  HIT
 *   stock:     FX    SEL   ENV   LFO   EDIT  GLO
 *              HOME  SAVE  ARP   SEQ   PLAY  REC
 *
 * Note that EDIT and FX SWAP POSITIONS -- deliberately, so the two most-used
 * menus sit at the outer edges where the thumbs land. That is exactly the
 * detail that would otherwise be rediscovered as a bug, so the names below
 * are the OVERLAY's and the ids are the panel's.
 */
#define UI_B_EDIT   BTN_FX          /* top 1 */
#define UI_B_SHIFT  BTN_SEL         /* top 2 -- the modifier, nothing else */
#define UI_B_ENV    BTN_ENV         /* top 3 */
#define UI_B_LFO    BTN_LFO         /* top 4 -- Phase 2 */
#define UI_B_FX     BTN_EDIT        /* top 5 */
#define UI_B_GLO    BTN_GLO         /* top 6 */
#define UI_B_HOME   BTN_HOME        /* bot 1 */
#define UI_B_SAVE   BTN_SAVE        /* bot 2 */
#define UI_B_MIX    BTN_ARP         /* bot 3 */
#define UI_B_MOD    BTN_SEQ         /* bot 4 -- Phase 2 */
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
 * Six characters, like the labels: the value column is the same width.
 */

/* A whole number and one decimal, with a unit: "12.5k", "253ms", "2.0s". */
static void ui_dec1(uint32_t whole, uint32_t tenth, const char *unit, char *s)
{
    uint32_t i = 0;
    if (whole >= 100u) s[i++] = (char)('0' + (whole / 100u) % 10u);
    if (whole >= 10u)  s[i++] = (char)('0' + (whole / 10u) % 10u);
    s[i++] = (char)('0' + whole % 10u);
    /* Three digits already fills the column; a decimal point after them
     * would push the unit off the end. */
    if (whole < 100u) {
        s[i++] = '.';
        s[i++] = (char)('0' + tenth % 10u);
    }
    while (*unit) s[i++] = *unit++;
    s[i] = 0;
}

/* The filter knob is a MIDI note PLUS FM1_TPT_CUT_OFFSET -- fm1_tpt_table.h
 * is indexed by knob position and tuned eight semitones above the note that
 * position used to mean, so that a fully open lowpass is genuinely open.
 * Same arithmetic the engine uses for the comb (fm1_drone.cc), in tenths of
 * a hertz so the bottom octave keeps a decimal: position 0 is 13.0 Hz and
 * position 127 is 19.9 kHz.
 *
 * The offset is added HERE and nowhere in the signal path: the table
 * carries it, so this is only the screen agreeing with the filter. Every
 * K_HZ parameter is tuned through fm1_tpt -- the two voice cutoffs, the
 * three EQ bands and the rack's filters -- so they all shift together and
 * none of them needs a special case. */
static void ui_hz(uint8_t pos, char *s)
{
    uint8_t note = (uint8_t)(pos + FM1_TPT_CUT_OFFSET);
    static const uint16_t kSemi[12] = {        /* 2^(n/12) in Q12 */
        4096, 4339, 4596, 4868, 5157, 5462,
        5786, 6129, 6492, 6877, 7286, 7719
    };
    int32_t  semis = (int32_t)note - 69;
    int32_t  oct = semis / 12, rem = semis % 12;
    uint32_t hz10;

    if (rem < 0) { rem += 12; oct -= 1; }
    hz10 = (4400u * (uint32_t)kSemi[rem]) >> 12;      /* tenths of a Hz at 2^0 */
    if (oct >= 0) hz10 <<= (uint32_t)oct;
    else          hz10 >>= (uint32_t)(-oct);

    if (hz10 >= 10000u)                                /* 1 kHz and up */
        ui_dec1(hz10 / 10000u, (hz10 / 1000u) % 10u, "k", s);
    else
        ui_dec1(hz10 / 10u, hz10 % 10u, "Hz", s);
}

/* A whole number and a unit, no decimal: "40ms", "253ms". */
static void ui_int_unit(uint32_t v, const char *unit, char *s)
{
    uint32_t i = 0, d = 10000u;
    while (d > 1u && v < d) d /= 10u;
    while (d) { s[i++] = (char)('0' + (v / d) % 10u); d /= 10u; }
    while (*unit) s[i++] = *unit++;
    s[i] = 0;
}

/* An envelope segment, from the time the table actually delivers.
 *
 * No decimal below a second: a tenth of a millisecond is beyond both the
 * block rate and anyone's hearing, and "3.0ms" spends two of six characters
 * saying nothing. */
static void ui_ms_val(uint32_t ms, char *s)
{
    if (ms >= 1000u) ui_dec1(ms / 1000u, (ms / 100u) % 10u, "s", s);
    else             ui_int_unit(ms, "ms", s);
}

static void ui_ms(uint8_t knob, char *s)
{
    ui_ms_val(fm1_env_ms[knob & 127u], s);
}

/* HOLD is not timed like the other four, and printing it from the same table
 * made the knob lie by a factor of 4.6.
 *
 * fm1_env_ms[] is a SETTLE time -- about 4.6 time constants, which is what
 * attack, decay and release take to arrive. HOLD is not an exponential at
 * all: it is a plain sample counter, and fm1_env_set_hold sets its length to
 * FM1_ENV_ONE / fm1_env_a[v], which is exactly ONE time constant. So the
 * screen said 32.4 s where the envelope held for 7.0, and said 2 ms where it
 * held for 0.43.
 *
 * Derived from the same fm1_env_a[] the engine counts with, so the two cannot
 * drift -- the discipline the generated tables already follow. */
static void ui_hold(uint8_t knob, char *s)
{
    uint32_t a = fm1_env_a[knob & 127u];
    uint32_t samples = (knob & 127u) ? (uint32_t)FM1_ENV_ONE / a : 0u;
    ui_ms_val((samples * 1000u) / 44100u, s);
}

/* An LFO rate. Below 1 Hz it is shown as the CYCLE LENGTH, because that is
 * how it is used here -- "a ten-second sweep" is a thing a player decides,
 * "0.1 Hz" is a thing they then have to divide. */
static void ui_rate(uint8_t knob, char *s)
{
    uint32_t mhz = fm1_lfo_mhz[knob & 127u];
    if (mhz >= 1000u) {
        ui_dec1(mhz / 1000u, (mhz / 100u) % 10u, "Hz", s);
    } else {
        uint32_t s10 = 10000u / (mhz ? mhz : 1u);      /* tenths of a second */
        ui_dec1(s10 / 10u, s10 % 10u, "s", s);
    }
}

/* A DELAY time, computed with the same fm1_fx_delay_q8 the engine reads its
 * taps with -- not a second copy of the mapping that could drift from it. */
static void ui_dms(uint8_t knob, char *s)
{
    uint32_t samples = (uint32_t)(fm1_fx_delay_q8((int32_t)knob << 8) >> 8);
    ui_ms_val((samples * 1000u) / 44100u, s);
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
 * what the loop is running on: fm1_fx_dly_spread_d10 reads the same mapper
 * fx_chan_set_slot_q8 sets the ratio from, the way K_ROOM and K_FXPOLE
 * print through fm1_fx_room and fm1_fx_poles. */
static void ui_spread(uint8_t knob, char *s)
{
    uint32_t d10 = fm1_fx_dly_spread_d10(knob & 127u);
    s[0] = 'T';
    s[1] = '/';
    ui_dec1(d10 / 10u, d10 % 10u, "", s + 2);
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
    uint32_t hz = fm1_crush_hz[knob & 127u];
    if (hz >= 1000u) ui_dec1(hz / 1000u, (hz / 100u) % 10u, "k", s);
    else             ui_int_unit(hz, "Hz", s);
}

/* A CRUSH word length. The same expression the engine quantises with --
 * fm1_crush_step() turns this count into the step -- rather than a second
 * copy of the arithmetic that could drift from it. */
static void ui_bits(uint8_t knob, char *s)
{
    ui_int_unit((uint32_t)(2 + ((uint32_t)(knob & 127u) * 14u) / 127u), "b", s);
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

static void ui_fmt(int id, char *out)
{
    const fm1_pdef_t *d = fm1_page_def(&ui_nav, id);
    uint32_t i = 0;
    uint8_t v;

    out[0] = 0;
    if (!d) { ui_str(out, &i, "--"); out[i] = 0; return; }
    v = ui_get(id);

    switch (ui_kind(id, d)) {
    case K_BIP:
        ui_i16((int32_t)v - 64, out);
        break;
    /* The shape of a segment, by name: LIN in the middle, LOG below it and
     * EXP above. Through the engine's own mapping so the word on the screen
     * and the curve in the audio change at the same knob position. */
    case K_CURVE: {
        int32_t s = fm1_env_curve_signed(v), m;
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
    case K_CENTS:
        ui_i16((int32_t)v - (int32_t)d->def, out);
        i = 0;
        while (out[i]) i++;
        out[i++] = 'C';
        out[i] = 0;
        break;
    case K_OCT:
        ui_i16((int32_t)v - (int32_t)d->def, out);
        break;
    case K_HZ:
        ui_hz(v, out);
        break;
    case K_MS:
        /* HOLD counts samples where the others settle exponentially, so it
         * is timed from a different quantity. See ui_hold. */
        if (id == P_HOLD) ui_hold(v, out);
        else              ui_ms(v, out);
        break;
    case K_RATE:
        ui_rate(v, out);
        break;
    case K_SRATE:
        ui_srate(v, out);
        break;
    case K_BITS:
        ui_bits(v, out);
        break;
    case K_DMS:
        ui_dms(v, out);
        break;
    case K_ONOFF:
        ui_str(out, &i, v ? "ON" : "OFF");
        out[i] = 0;
        break;
    case K_PCT:
        ui_u8((uint8_t)(((uint32_t)v * 100u) / 127u), out);
        out[3] = '%';
        out[4] = 0;
        break;
    case K_FTYPE:
        ui_str(out, &i, FM1_FMODE_NAME[v % F_NMODES]);
        out[i] = 0;
        break;
    case K_FXTYPE:
        ui_str(out, &i, FM1_FXNAME[v % FX_NTYPES]);
        out[i] = 0;
        break;
    case K_DEST:
        ui_str(out, &i, FM1_DESTNAME[v % DEST_NDEST]);
        out[i] = 0;
        break;
    case K_LFOMODE:
        ui_str(out, &i, FM1_LFO_MODE_NAME[v % LFO_NMODES]);
        out[i] = 0;
        break;
    case K_ENTRIG:
        ui_str(out, &i, v < ENT_NTRIG ? FM1_ENTRIG_NAME[v] : "?");
        out[i] = 0;
        return;
    case K_LFOPOL:
        ui_str(out, &i, v < LFP_NPOL ? FM1_LFOPOL_NAME[v] : "?");
        out[i] = 0;
        return;
    case K_ENVMODE:
        ui_str(out, &i, v < ENV_M_NMODES ? FM1_ENVMODE_NAME[v] : "?");
        out[i] = 0;
        return;
    case K_POLES:
        ui_str(out, &i, FM1_FPOLE_NAME[v % FP_NPOLES]);
        out[i] = 0;
        break;
    case K_SLOT:
        ui_str(out, &i, FM1_SLOT_NAME[v % SL_NTYPES]);
        out[i] = 0;
        break;
    /* MD_SRC_COUNT, not 5. The literal 5 was right when the sources ended at
     * DRIFT and has been wrong since VCA and the four modulation envelopes
     * were added: those five printed as "---" wherever they appeared, which
     * made a correctly routed slot read as an empty one. The same 5 was in
     * the parameter maxima, so they could not be selected either. */
    case K_MODSRC:
        /* The two _Static_asserts at the top of this file guard the list
         * this clamp indexes. */
        ui_str(out, &i, FM1_MODSRC_NAME[v < MD_SRC_COUNT ? v : 0]);
        out[i] = 0;
        break;
    case K_MODTGT:
        ui_modtgt(v, out);
        break;
    case K_MODCRV:
        ui_str(out, &i, FM1_MODCRV_NAME[v < MC_NCURVE ? v : 0]);
        out[i] = 0;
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
    case K_RVMS:
        ui_ms_val(FM1_RV_PRE_MS(v), out);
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
        ui_ms_val(fm1_rv_rt60_cs(fm1_fx_room(ui_fx_room_of(id)), v) * 10u,
                  out);
        break;
    case K_DMODE:
        ui_spread(v, out);
        break;
    case K_EQMODE:
        ui_str(out, &i,
               FM1_EQ_MODE_NAME[ui_nav.sel[SUBJ_BAND] % EQ_BANDS][v & 1u]);
        out[i] = 0;
        break;
    case K_SHAPE:
        /* The number here, the NAME in the body: 15 characters do not fit a
         * 60 px column, and the body has room for a list. */
        ui_u8(v, out);
        break;
    default:
        ui_u8(v, out);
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
        (id == P_TIMBRE || id == P_COLOR)) {
        uint8_t sh = fm1_drone_get_param(ui_voice(), P_SHAPE) % FM1_NSHAPES;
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
        int  id = ui_shift ? fm1_page_shift_knob(&ui_nav, k) : PG_NONE;
        char val[20];
        int32_t x = (int32_t)k * COL_W;

        if (id == PG_NONE) id = fm1_page_knob(&ui_nav, k);
        ui_fmt(id, val);

        /* Fine editing, made visible.
         *
         * Without this the gesture is undetectable: the fraction is 1/256 of
         * a step, so the coarse number does not move, the heat bar does not
         * move, and the sound barely does. A control with no feedback reads
         * as a broken one, which is exactly how it was reported.
         *
         * The fraction is shown as hundredths of a step -- "064.35" is
         * sixty-four and a bit over a third. Only where a fraction can exist
         * at all, and only once it is non-zero or SHIFT is held, so the
         * ordinary pages are unchanged. */
        {
            int finecap = ui_has_fine(id);
            uint8_t frac = !finecap ? 0u
                         : (fm1_page_scope(&ui_nav) == SCOPE_GLOBAL
                            ? fm1_drone_get_fine_global((uint16_t)id)
                            : fm1_drone_get_fine(ui_voice(), (uint8_t)id));

            if (finecap && (frac || ui_shift)) {
                uint32_t i = 0, pct = ((uint32_t)frac * 100u) / 256u;
                while (val[i]) i++;
                val[i++] = '.';
                val[i++] = (char)('0' + (pct / 10u) % 10u);
                val[i++] = (char)('0' + pct % 10u);
                val[i] = 0;
            }
        }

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
                               d->kind == K_MS   || d->kind == K_RATE);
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
    /* Anything remembered has just been painted over. */
    ui_tc_reset();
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

    i = 0; line[0] = 0;
    ui_str(line, &i, "NOW  ");
    ui_u8((uint8_t)(now > 255u ? 255u : now), line + i);
    i += 3;
    ui_str(line, &i, " %");
    line[i] = 0;
    draw_text_box(8, Y_BODY + BM_ROW, 232, &FONT_S, line, C_MID, 0);

    i = 0; line[0] = 0;
    ui_str(line, &i, "PEAK ");
    ui_u8((uint8_t)(pk > 255u ? 255u : pk), line + i);
    i += 3;
    ui_str(line, &i, " %");
    line[i] = 0;
    draw_text_box(8, Y_BODY + 2 * BM_ROW, 232, &FONT_S, line,
                  pk >= 90u ? C_RED : (pk >= 60u ? C_ACC : C_GREEN), 0);

    /* What the chip actually runs at, measured against the 24 MHz crystal
     * instead of assumed. Every cycle figure in this repository is quoted
     * against a 240 MHz that docs/HARDWARE_ARCHITECTURE.md marks
     * "[community]", and this firmware sets no PLL of its own. */
    i = 0; line[0] = 0;
    ui_str(line, &i, "MIX ");
    ui_mips(drone_bench_mips_x10(), line, &i);
    ui_str(line, &i, "ALU ");
    ui_mips(drone_bench_peak_x10(), line, &i);
    line[i] = 0;
    draw_text_box(8, Y_BODY + 3 * BM_ROW, 232, &FONT_S, line, C_ON, 0);

    /* THE SECOND CORE. This line used to show the PLL register raw, which
     * reads 0 on this device and has said so for every build since -- it
     * closed the clock question and then had nothing left to tell anybody.
     * The ALU figure above answers that question now.
     *
     * What goes here instead is whether core 1 started, because there is
     * no other way to find out: it renders nothing yet, so a core that
     * never came up sounds exactly like one that did.
     *
     * C1 is the breadcrumb the core itself writes: C1000001 from its entry
     * stub, C1000002 once it is in its own loop. 00000000 means it never
     * reached even the entry -- a different failure from reaching it and
     * not answering, and the two want different fixes.
     *
     * fm1_clk_pll_raw() is still in hal/fm1_clk.h if it is ever wanted. */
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
     * TO READ IT: open GLO/BENCH, press SHIFT+HOME to zero both, go to the
     * page under suspicion, play for a few seconds, come back. Nothing else
     * clears them, so they survive the walk between pages.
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
                  "ALGORITHM PICKS  SHIFT+HOME=0", C_GREY, 0);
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
 * A table and not a formula because the chip has no FPU: an exp() here would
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

    cv_begin(240, ENV_CV_H, C_BLACK);
    cv_line(0, bot, 239, bot, C_TRACK);                 /* the floor */

    /* The three SLOPED segments bend; hold and sustain are level and have
     * nothing to bend. DECAY takes cvr, not cva: fm1_env.h chooses the curve
     * on the STAGE -- attack against everything else -- so decay and release
     * are shaped by the same knob, and showing decay under the attack curve
     * would be a picture of an envelope this synth does not have. */
    cv_env_seg(x, bot, x + wa, top, cva, line);  x += wa;    /* attack  */
    cv_line(x, top, x + wh, top, line);          x += wh;    /* hold    */
    cv_env_seg(x, top, x + wd, sy,  cvr, line);  x += wd;    /* decay   */
    cv_line(x, sy,  x + ENV_SUS_W, sy, line);    x += ENV_SUS_W;
    cv_env_seg(x, sy,  x + wr, bot, cvr, line);              /* release */
    /* 240 x 64 is 30720 bytes, 20.5 ms of SPI. lcd.c cuts that into thirty
     * transfers of 1024 so ui_pump runs thirty times across it. */
    cv_blit(0, Y_BODY);

    /* Which segment the voice is in now. On a drone an envelope is often
     * minutes long, so this is a real question rather than a decoration.
     * All five, because the curve above has just been repainted and the
     * cells went with it. */
    ui_env_labels(stage, UI_ENV_STAGE_ALL);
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
#define LFO_BAR_X   24
#define LFO_BAR_W   184
#define LFO_BAR_MID (LFO_BAR_X + LFO_BAR_W / 2)

static void ui_body_lfo(void)
{
    uint8_t n;

    for (n = 0; n < FD_LFOS; n++) {
        int32_t y = Y_BODY + 6 + (int32_t)n * 26;
        int32_t v = fm1_drone_lfo_value(n);     /* -32768..32767 */
        char lab[8];
        uint16_t col = (n == ui_nav.sel[SUBJ_LFO]) ? C_ACC : C_ON;

        lab[0] = 'L';
        lab[1] = (char)('1' + n);
        lab[2] = 0;
        draw_text_box(0, y, 22, &FONT_S, lab,
                      n == ui_nav.sel[SUBJ_LFO] ? C_ACC : C_GREY, 1);

        ui_bipolar_bar(LFO_BAR_X, y + 4, LFO_BAR_W, 9, v, col);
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
 * fm1_ticks() runs at 24 MHz, a tenth of the CPU clock, and the time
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
static void ui_draw_load(int32_t y)
{
    uint32_t n = load_frames ? load_frames : 1u;
    uint32_t now = (load_ticks * 441u) / (2400u * n);
    uint32_t pk  = (load_peak  * 441u) / (2400u * n);
    char line[40];
    uint32_t i = 0;

    ui_str(line, &i, "CPU ");
    ui_u8((uint8_t)(now > 255u ? 255u : now), line + i);
    i += 3;
    ui_str(line, &i, "%  PEAK ");
    ui_u8((uint8_t)(pk > 255u ? 255u : pk), line + i);
    i += 3;
    ui_str(line, &i, "%");
    line[i] = 0;

    draw_text_cached(10, 6, y, 234, &FONT_S, line,
                     pk >= 90u ? C_RED : (pk >= 60u ? C_ACC : C_GREY), 0);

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
        draw_text_cached(11, 6, y + 16, 234, &FONT_S, u,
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

    cv_begin(240, EQ_CV_H, C_BLACK);
    cv_line(0, mid, 239, mid, C_TRACK);                 /* 0 dB */

    for (b = 0; b < EQ_BANDS; b++)
        cx[b] = (int32_t)fm1_drone_get_param(v, (uint8_t)P_EQ(b, P_EQ_FRQ))
              * 239 / 127;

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

    /* Each band's centre, the selected one picked out. This is the part that
     * makes SELECT discoverable: turn it and a marker moves. */
    for (b = 0; b < EQ_BANDS; b++) {
        uint16_t col = (b == sel) ? C_ACC : C_TRACK;
        cv_rect(cx[b], b == sel ? 0 : mid - 4, 1, b == sel ? EQ_CV_H : 8, col);
    }
    /* The tallest canvas in the instrument -- 240 x 70, 33600 bytes, 22.4 ms
     * -- and it repaints on every detent of four knobs. lcd.c sends it as
     * thirty-three transfers of 1024, each one a place the pump can run. */
    cv_blit(0, Y_BODY);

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

/* All four voices at once: the page you return to to see the whole
 * instrument. Not editable -- that is what the other menus are for. */
static void ui_body_home(void)
{
    uint8_t v;

    for (v = 0; v < UI_VOICES; v++) {
        char line[56], nb[8];
        uint32_t i = 0;
        uint8_t sh = fm1_drone_get_param(v, P_SHAPE);
        uint8_t dest = fm1_drone_get_param(v, P_DEST);

        ui_note_text(ui_note_of(v), nb);

        line[i++] = (char)('1' + v);
        line[i++] = ' ';
        ui_str(line, &i, nb);
        while (i < 8u) line[i++] = ' ';
        ui_str(line, &i, FM1_SHAPE_NAME[sh % FM1_NSHAPES]);
        while (i < 26u) line[i++] = ' ';
        ui_str(line, &i, FM1_DESTNAME[dest % DEST_NDEST]);
        line[i] = 0;

        draw_text_cached((uint8_t)(12 + v), 6, Y_BODY + (int32_t)v * 22, 234, &FONT_S, line,
                      v == ui_voice() ? C_ACC
                                      : (dest == DEST_OFF ? C_GREY : C_ON), 0);
    }

    /* HOME is "what is the instrument doing", and on a device with a fixed
     * audio budget that includes how much of it is left. */
    /* Two rows of 16 from here: 176..191 and 192..207, the last pixel
     * before Y_KEYS. The voice rows above end at 172. */
    ui_draw_load(Y_BODY + (int32_t)UI_VOICES * 22 - 2);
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
    if (p->body == PB_BENCH)   { ui_body_bench(); return; }
    if (p->body == PB_CHAN)    { ui_body_chan(); return; }
    if (p->body == PB_SUM)     { ui_body_sum();  return; }
    if (p->body == PB_MODS)    { ui_body_mods(); return; }
    if (p->body == PB_MTX)     { ui_body_matrix(); return; }
    if (p->body == PB_FXROWS)  { ui_body_fxrows(); return; }
    if (p->body == PB_ENV)     { ui_body_menv(); return; }
    if (p->banks)               { ui_body_rows();  return; }
    if (ui_nav.menu == M_HOME) { ui_body_home();  return; }
    if (ui_nav.menu == M_ENV)  { ui_body_env();   return; }
    if (ui_nav.menu == M_LFO)  { ui_body_lfo();   return; }
    /* M_MOD has no menu-level body any more: its one page is the matrix,
     * dispatched by PB_MTX above. */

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
    switch (ui_nav.menu) {
    case M_HOME:
        ui_draw_load(Y_BODY + (int32_t)UI_VOICES * 22 - 2);
        break;
    case M_LFO:
        /* The four MODULATION ENVELOPES live in this menu too, and their
         * body is not live the way an LFO column is. It is a picture of
         * parameters with one highlight moving on it, so repainting the
         * whole thing here redrew a 30720-byte curve twenty times a second
         * to move a word -- which is what made the ENV page starve MIDI.
         * Asked of the page's body, not of the menu, so the LFO pages keep
         * the full-body tick they actually need. */
        if (fm1_nav_page(&ui_nav)->body == PB_ENV) { ui_env_tick(); break; }
        /* fall through */
    case M_MIX:
    case M_MOD:     /* the modulator columns move without anyone touching a knob */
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
static void ui_leds(void)
{
    static const uint8_t BTN[M_NMENU] = {
        UI_B_EDIT, UI_B_ENV, UI_B_LFO, UI_B_MOD, UI_B_FX, UI_B_MIX,
        UI_B_GLO, UI_B_HOME, UI_B_SAVE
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
            int id = ui_shift ? fm1_page_shift_knob(&ui_nav, k) : PG_NONE;
            int fine = 0;

            if (id == PG_NONE) {
                id = fm1_page_knob(&ui_nav, k);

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
