/* SPDX-License-Identifier: MIT
 *
 * The parameter table for the drone engine.
 *
 * One table drives the screen label, the range, the default, the display
 * formatting and the MIDI CC number. Nothing is addressable in two places, so
 * the CC map, the UI and the patch format cannot drift apart.
 *
 * The shape is taken from obervave's obv_params.h (GPL-3.0, zvenson) -- the
 * IDEA of a pdef_t table with auto-assigned CCs. No code is copied; this file
 * is written from scratch and is MIT, so the engine stays reusable. See
 * docs/LICENSE_REGISTER.md.
 *
 * Layout and CC assignments: docs/MIDI_SPEC.md.
 */
#ifndef FM1_PARAMS_H
#define FM1_PARAMS_H

#include <stdint.h>

/* --- per-voice parameters (MIDI channels 1-4) --------------------------- */
/* The first six mirror Braids' own panel, minus FINE and COARSE: pitch comes
 * from the keys and OCTAVE here, so a tuning knob would be redundant.
 *
 * On the module FM and MODULATION are ATTENUVERTERS for CV inputs -- FM
 * scales a pitch CV, MODULATION scales a TIMBRE CV. The FM-1 has no CV jacks,
 * but it has an internal modulation source: the slow drift. So those two
 * knobs set how deeply the drift reaches pitch and timbre, keeping the
 * module's layout and meaning without the jacks. Both are bipolar with 64 as
 * no modulation, as an attenuverter's centre detent is. */
enum {
    P_SHAPE, P_TIMBRE, P_COLOR,
    P_FM,                   /* drift -> pitch,  bipolar, 64 = none */
    P_MOD,                  /* drift -> timbre, bipolar, 64 = none */
    P_DRIFT_RATE,           /* how fast the drift wanders, shared by both */
    P_OCTAVE, P_DETUNE, P_GLIDE,
    /* Two multimode filters: OSC -> F1 -> VCA -> F2 -> pan. Both run the same
     * mode list (fm1_filter.h), which includes COMB and RESO -- so the three
     * old CMBTUNE/CMBFB/CMBMIX parameters are gone, folded into a filter that
     * happens to be in comb mode. Four parameters each, which is exactly one
     * Page of the UX taxonomy. */
    P_F1_TYPE, P_F1_CUT, P_F1_RES, P_F1_MIX,
    P_F2_TYPE, P_F2_CUT, P_F2_RES, P_F2_MIX,
    /* Channel EQ (fm1_eq.h): three multimode bands, five controls each --
     * MODE, FREQ, GAIN, RES, MIX. One Page of four knobs plus the mode on
     * ALGORITHM, with SELECT choosing which band the knobs drive. */
    P_EQ1_MODE, P_EQ1_FRQ, P_EQ1_GAIN, P_EQ1_RES, P_EQ1_MIX,
    P_EQ2_MODE, P_EQ2_FRQ, P_EQ2_GAIN, P_EQ2_RES, P_EQ2_MIX,
    P_EQ3_MODE, P_EQ3_FRQ, P_EQ3_GAIN, P_EQ3_RES, P_EQ3_MIX,
    P_DRIVE,
    /* VCA envelope (fm1_env.h): AHDSR. Every time segment reaches about
     * 32 s, because a drone arriving over twenty seconds is an ordinary
     * thing to want here. HOLD is what gives a slow swell an audible peak
     * instead of a corner where the attack and decay curves meet. */
    P_ATTACK, P_HOLD, P_DECAY, P_SUSTAIN, P_RELEASE,
    P_LEVEL, P_PAN,
    /* Collapse this voice to centre regardless of PAN. A mono-compatibility
     * check you can hit while the DAW is recording -- and what the unison and
     * Haas work will need once a voice can be genuinely stereo. */
    P_MONO,
    /* Where this voice's output goes. FOUR cables, each a destination and a
     * gain, so a voice can be sent to a reverb and to the mix at the same
     * time -- parallel patching, which one cable could not express at all.
     * DEST = OFF is how a cable is unplugged, so there is no separate
     * "active" switch to disagree with it.
     *
     * The first one keeps the name P_DEST: it is still the primary cable,
     * and every caller that only ever wanted one keeps working unchanged. */
    P_DEST,       P_OUT1_GAIN,
    P_OUT2_DEST,  P_OUT2_GAIN,
    P_OUT3_DEST,  P_OUT3_GAIN,
    P_OUT4_DEST,  P_OUT4_GAIN,
    /* The per-voice modulation block -- nine destinations, each a DEPTH and
     * a SOURCE -- USED TO LIVE HERE. It is gone: the thirty-two slot global
     * matrix in the GLOBAL table below replaces it.
     *
     * It was replaced rather than kept beside the new one because the two
     * would have summed silently into the same destinations, which is the
     * worst kind of duplicate: a routing you cannot see from the page you
     * are editing. And the old shape -- a DEPTH on the knob with the SOURCE
     * hidden under SHIFT -- made the single most important fact about a row
     * invisible until you held a modifier.
     *
     * What it cost to remove: every index below shifted down by eighteen,
     * and fm1_drone_c.h mirrors them as literals. The static_asserts in
     * fm1_drone_c.cc are what caught that, and are why they exist.
     *
     * MD_* (the sixteen destinations -- nine when this was written, and
     * MD_NDEST is the only number worth quoting) survives: it is now the
     * per-voice half of the target map, and the accumulator the matrix
     * writes into. */

    /* Appended rather than slotted in beside the filters where they belong
     * logically, because every index below is mirrored as a literal in
     * fm1_drone_c.h and inserting would renumber thirty of them for a
     * tidiness nobody can see. The pages decide the order on screen. */

    /* SLOPE, one per filter: 6, 12 or 24 dB per octave. The fourth knob
     * these pages never had.
     *
     * Chosen over KEYTRACK, which was the first answer and the worse one: on
     * an instrument whose notes are LATCHED you set a pitch and leave it, so
     * a cutoff that follows the note earns very little -- while the step from
     * a gentle tilt to a wall is most of what a filter is for. */
    P_F1_POLE, P_F2_POLE,

    /* Two insert slots per voice, between the filters (fm1_slot.h). This is
     * where the comb and the resonator went when they stopped being filter
     * modes -- they can be stacked now, and driven into each other. */
    P_SL1_TYPE, P_SL1_P1, P_SL1_P2, P_SL1_MIX,
    P_SL2_TYPE, P_SL2_P1, P_SL2_P2, P_SL2_MIX,

    /* Appended, not slotted in beside the other envelope controls, for the
     * reason given above: FD_P_LEVEL is the literal 38 in fm1_drone_c.h and
     * thirty indices below it are literals too. Inserting this one where it
     * reads best would silently renumber all of them, and the patch format
     * and CC map with them. The HOLD page puts it next to its family on
     * screen, which is where it actually matters. */
    P_ENV_MODE,
    /* THE VCA ENVELOPE'S CURVES. The four MODULATION envelopes have had
     * ACURV and RCURV since they existed; the per-voice envelope -- the one
     * that shapes what you actually hear -- did not, although it is the
     * same fm1_env_t with the same fm1_env_set_curve_a/r behind it. The
     * controls were simply never declared.
     *
     * Appended, for the reason every other late addition here is: the
     * indices below are mirrored as literals in fm1_drone_c.h and inserting
     * beside the other envelope controls would renumber thirty of them for
     * a tidiness nobody can see. The HOLD page puts them next to their
     * family on screen, which is where it matters. */
    P_ENV_ACRV, P_ENV_RCRV,
    /* THE PLAITS STRING'S THIRD MACRO CONTROL, and the only parameter in
     * this table that one shape reads and forty-eight ignore.
     *
     * Plaits gives its string harmonics / timbre / morph; this engine's
     * oscillator interface is Braids' two, so TIMBRE and COLOR carry
     * brightness and damping and STRUCTURE had nowhere to go. It was fixed
     * at 0.25 when shape 48 shipped -- deliberately the dead zone where
     * String takes neither the curved-bridge nor the dispersion branch --
     * and this is that constant becoming a knob.
     *
     * IT LIVES ON SHIFT + KNOB1 of the BRAIDS page, not on a knob of its
     * own, and the alternatives were worse in ways worth recording. Folding
     * FM and MOD into the matrix to free two knobs would have rewritten all
     * three of the owner's patches, which use FM at a DIFFERENT DEPTH PER
     * VOICE; a PLAITS page would be one control and three empty slots.
     * fm1_page_shift_knob has been wired since the MOD pages needed it and
     * every other page leaves ks[] empty.
     *
     * Appended, for the reason every other late addition here is: the
     * indices below are mirrored as literals in fm1_drone_c.h. */
    P_STRUCT,

    /* HOW THE GLIDE BENDS, and the other half of GLIDE becoming a TIME.
     *
     * A fixed-time glide is a straight line in pitch unless something shapes
     * it, and a straight line is the one shape a portamento rarely wants:
     * it leaves at full speed and arrives at full speed, so both ends are
     * audible as corners. The knob is the SAME ONE the envelopes carry --
     * K_CURVE, log below the centre, linear at 64, exponential above -- and
     * it converts through fm1_env_curve_signed() rather than a second
     * definition of where a curve's middle is.
     *
     * 64 (linear) is the default because that is what the constant-rate
     * glide it replaces did between two notes, so a patch that says nothing
     * about its curve keeps the shape it had.
     *
     * Appended, for the reason every other late addition here is: the
     * indices below are mirrored as literals in fm1_drone_c.h. */
    P_GLIDE_CRV,
    NPARAM
};

/* Output cable n (0..3), control j. Same shape as P_EQ() and G_FX(). */
#define P_OUT_BASE   P_DEST
#define P_OUT_STRIDE 2
#define P_OUT(n, j)  (P_OUT_BASE + (n) * P_OUT_STRIDE + (j))
#define P_OUT_DEST   0
#define P_OUT_GAIN   1
#define FM1_NODE_OUTS 4

/* Slot n (0..1), control j. Same shape as P_EQ() and G_FX(). */
#define P_SL_BASE    P_SL1_TYPE
#define P_SL_STRIDE  4
#define P_SL(n, j)   (P_SL_BASE + (n) * P_SL_STRIDE + (j))
#define P_SL_TYPE    0
#define P_SL_P1      1
#define P_SL_P2      2
#define P_SL_MIX     3
#define FM1_SLOTS    2

/* What a voice exposes to the matrix: sixteen inputs, and the index of the
 * per-voice accumulator the matrix sums into.
 *
 * IT WAS NINE, out of a voice's sixty-two parameters, and the seven added
 * here are the ones whose absence was a hole rather than a judgement:
 *
 *   FM, MOD     the two attenuverters. They scale how far the voice's own
 *               DRIFT reaches pitch and timbre, and a matrix that can route
 *               drift to a filter but cannot move the depth of the one
 *               routing drift already had is an odd gap. Both are read from
 *               d.p[] once a block anyway, so each costs an add.
 *   F1RES F2RES see the note below.
 *   DRIVE       the voice's saturator. Unlike the rest this one is DERIVED
 *               -- drive_q12 is a gain computed from the knob -- so it takes
 *               the same base/accumulator split the filters have.
 *   S1P2 S2P2   the insert slots' SECOND parameter: a comb's FEEDBACK, a
 *               resonator's RES, a drive's or a fold's BIAS. The slots have
 *               been reachable since they existed, but only through P1, so
 *               half of each was addressable and half was not. That
 *               asymmetry is the one worth closing: "an LFO growing a comb's
 *               feedback" is as ordinary a patch as sweeping its tune.
 *
 * THE RESONANCE DESTINATIONS ARE BACK, and the note they replaced is worth
 * keeping because it was right about the priority and wrong about the
 * exclusion. The two filter RESONANCE destinations BECAME the two SLOT
 * destinations when the comb and the resonator moved out of the filter, on
 * the grounds that "resonance is a character setting you place once; tune is
 * the one that wants to move". The first half of that still holds -- a
 * resonance sweep is a rarer gesture than a cutoff sweep, and
 * docs/dsp/FILTER.md says so -- but rarer is not the same as wrong, and the
 * trade was only ever forced because the destination list had no room. It
 * has room now. A slow swell into F1RES as a pad opens is a real patch, and
 * it was unbuildable for no reason except that two slots had been spent. */
enum {
    MD_PITCH = 0, MD_TIMBRE, MD_COLOR, MD_LEVEL,
    MD_F1CUT, MD_F2CUT, MD_SL1P1, MD_SL2P1,
    MD_PAN,
    /* Appended rather than grouped with their families, for the reason every
     * late addition in this file is appended: fm1_drone_c.h mirrors these as
     * literals and the ordering buys nothing a player can see. The screen
     * order is the TARGET knob's, and that is this order. */
    MD_FM, MD_MOD,
    MD_F1RES, MD_F2RES,
    MD_DRIVE,
    MD_SL1P2, MD_SL2P2,
    MD_NDEST
};

/* A source is none, one of the four LFOs, or the voice's own DRIFT.
 *
 * Drift is in the list because it was already a modulator with nowhere to
 * go: a per-voice random walk (fm1_drift.h) hardwired to exactly two
 * destinations, pitch and timbre, through the FM and MOD attenuverters that
 * Braids' own panel gives it. Those stay -- they are the module's layout --
 * but there was no reason the same signal could not also reach a filter or a
 * pan, which is all this does.
 *
 * It differs from an LFO in the way that matters: every voice has its OWN
 * drift, seeded differently, so routing drift to four voices gives four
 * unrelated movements where routing an LFO gives one shared movement. */
/* ENV is the one UNIPOLAR source. An LFO and a drift both swing either side
 * of zero, so their centre detent is "no modulation"; the envelope only ever
 * rises from silence, so a positive depth opens a filter as the voice swells
 * and a negative one closes it. That asymmetry is the point -- it is what
 * makes a filter track the amplitude contour, which is the single most
 * ordinary patch in subtractive synthesis and was unreachable here.
 *
 * The destinations were never the gap: MD_F1CUT and MD_F2CUT have existed
 * since the matrix was written and already work from any LFO. Only the
 * source was missing. */
#define MD_SRC_NONE  0
#define MD_SRC_LFO1  1
#define MD_SRC_DRIFT 5
#define MD_SRC_ENV   6
/* The four modulation envelopes. ENV above is the voice's own VCA contour,
 * which is a different thing: it is whatever the amplitude is doing, and
 * you cannot change it without changing how loud the voice is. These four
 * are free to be shapes. */
#define MD_SRC_EN1   7
/* VELOCITY and KEY: the two things a note carries that the matrix could not
 * see. APPENDED, like every late addition in this file, so every SOURCE byte
 * already written into a saved patch still names the source it named -- 0..10
 * are untouched, and the only thing that grows is the top of the range. That
 * is also why this needs no PATCH_MAGIC bump: nothing about the SHAPE of a
 * patch changes, and the one place the maximum is read -- FM1_GDEF's
 * `MD_SRC_COUNT - 1` below -- is computed from this constant rather than
 * stored.
 *
 * BOTH ARE SAMPLED AT NOTE-ON AND HELD. Neither slews and neither is allowed
 * to: a key-tracked cutoff has to LAND with the note. The voice's GLIDE
 * deliberately does not drag them, which is the same decision ApplyPitch
 * already made for the filters' and the comb's key -- those track
 * `pitch_base`, not the gliding `pitch_now`, because a resonator chasing the
 * note is a different instrument from one the note slides against. So on a
 * glide the pitch slides and the key tracking steps, and that is the house
 * convention rather than a new one.
 *
 * VEL is UNIPOLAR, 0..32767 for MIDI 1..127, for the reason VCA is: a
 * velocity has no negative half. Positive AMOUNT = harder is brighter, which
 * is the accent; negative AMOUNT = harder is darker, which is sometimes what
 * you want on a resonance.
 *
 * KEY is BIPOLAR ABOUT A FIXED CENTRE OF MIDI 60, because key tracking that
 * does not pivot is a transpose. Below C4 a positive AMOUNT closes, above it
 * opens. The centre is FIXED, not a parameter: a per-slot centre does not fit
 * in a four-byte row, and a global one would grow `patch_t` and cost the
 * PATCH_MAGIC bump this change otherwise avoids. The scale is chosen so the
 * knob reads in a unit a player knows -- see MD_KEY_Q15 below. */
#define MD_SRC_VEL   11
#define MD_SRC_KEY   12
/* THE NOTE'S RANDOM, and its quantised twin. APPENDED for the same reason
 * VEL and KEY were, and the same consequences follow: bytes 0..12 of every
 * stored patch keep their meaning, nothing about the SHAPE of a patch
 * changes, and PATCH_MAGIC does not move. The SOURCE knob's maximum is
 * `MD_SRC_COUNT - 1` in FM1_GDEF below, so it follows this constant without
 * a literal to go stale -- which is bug family 12 and the reason that line
 * is spelled the way it is.
 *
 * SAMPLED ON THE NOTE-ON EDGE AND HELD FOR THE NOTE. Not on gate LEVEL: in
 * DRONE mode -- the default -- a note latches and the gate never falls, so a
 * level-triggered random would draw once at the first note of a patch and
 * never again. The drain bumps DroneVoice::strikes on NEV_NOTE_ON and on no
 * other kind, and the draw happens in exactly that branch, so a note
 * REPEATED AT THE SAME PITCH draws a new value -- which is the entire point
 * of the source and is what the two previously-fixed edge bugs in this
 * engine got wrong.
 *
 * NEITHER SLEWS. There is no accumulator and no rate: the value is written
 * once at the note and read as a constant until the next one. A random that
 * glided to its new target would be a weird LFO, and DRIFT is already the
 * instrument's continuous random. Same house convention as VEL and KEY, and
 * as ApplyPitch tracking pitch_base rather than pitch_now.
 *
 * BOTH ARE BIPOLAR, and that is a different answer from VEL on purpose. VEL
 * is unipolar because a velocity has no negative half -- there is no such
 * thing as a note struck less than not at all. A random DEVIATION does have
 * one, and three things follow from giving it one:
 *
 *   - the AMOUNT knob's centre detent stays "no modulation", the way it is
 *     for every LFO and for DRIFT, which is what RND most resembles: it is
 *     a random modulator, merely one that steps at note rate;
 *   - turning the randomness up does not also move the AVERAGE. A unipolar
 *     random on a cutoff would raise the mean brightness as you added
 *     spread, so one knob would be doing two jobs and you could not set the
 *     tone and the variation independently;
 *   - on PITCH it wanders either side of the note you played. A unipolar
 *     random would transpose the whole melody upward and never down, which
 *     is a detune with jitter rather than a melody generator.
 *
 * TWO SOURCES, ONE STREAM, TWO DRAWS. Each voice owns one LCG and steps it
 * TWICE at every note -- once for RND and once for RNDQ -- rather than
 * deriving RNDQ by quantising RND. If they shared a draw they would be
 * locked together: a high note would always come with a bright filter, and
 * no amount of patching could separate them. Two draws off one stream costs
 * one extra multiply-add a note and makes the pair independent while
 * keeping the state to a single word. Both are drawn UNCONDITIONALLY, even
 * when nothing is routed to them, so adding or removing a matrix row does
 * not shift the other source's sequence -- determinism that depends on the
 * patchbay is not determinism. */
#define MD_SRC_RND   13
#define MD_SRC_RNDQ  14
/* THE FOUR MACRO KNOBS (G_MACRO1..4, the MACRO page). A hand is a modulation
 * source; it is simply a slower one, and the matrix does not care.
 *
 * UNIPOLAR, 0..32767, the same shape VEL has. A macro at rest reads zero and
 * a row reaches full depth at the top of the knob, so turning one up can
 * only ever add what the row asks for. Bipolar would have put the neutral
 * position in the middle of the travel, which is right for an attenuverter
 * and wrong for a hand control -- you would not be able to tell "off" from
 * "inverted by half" without reading the number. The row's own AMOUNT is
 * bipolar and that is where an inversion belongs. */
#define MD_SRC_MACRO1 15
#define MD_SRC_MACRO2 16
#define MD_SRC_MACRO3 17
#define MD_SRC_MACRO4 18
#define MD_SRC_COUNT 19
static const char *const FM1_MODSRC_NAME[MD_SRC_COUNT] = {
    "---", "LFO1", "LFO2", "LFO3", "LFO4", "DRIFT", "VCA",
    "EN1", "EN2", "EN3", "EN4", "VEL", "KEY", "RND", "RNDQ",
    "MACRO1", "MACRO2", "MACRO3", "MACRO4"
};

/* MIDI 1..127 into unipolar Q15. 127 * 258 = 32766, one short of full scale
 * and monotonic in one multiply -- no division, which is the house rule. */
#define MD_VEL_Q15(v)  ((int32_t)(v) * 258)

/* The note the key tracking pivots about. C4, the note every synth that
 * quotes a key-tracking percentage quotes it at. */
#define MD_KEY_CENTRE  60

/* Semitones from the centre into bipolar Q15, clamped by the caller.
 *
 * 512 rather than "spread 0..127 over the range", and the 512 is the whole
 * point: EffCutP scales a full-scale source to +-8192 of the filter's
 * 1/128-semitone cutoff unit, i.e. +-64 semitones. 32768 / 64 = 512, so ONE
 * SEMITONE OF KEY IS ONE SEMITONE OF CUTOFF at full positive AMOUNT -- the
 * 100% key tracking of every other synth, landing on the top of the knob
 * instead of at some arbitrary two-thirds of it. (Exactly 63/64 of it: the
 * AMOUNT byte's positive half reaches 63, not 64.) Full scale is reached at
 * five and a third octaves either side, which is wider than the keyboard. */
#define MD_KEY_Q15(n)  (((int32_t)(n) - MD_KEY_CENTRE) * 512)

/* --- the note's random ----------------------------------------------------
 *
 * Sixteen bits of an LCG draw into bipolar Q15. The SAME arithmetic
 * fm1_drift.h has always used for its targets -- `(u >> 16) - 32768` on the
 * same generator -- because there is no reason for this instrument to have
 * two ideas of what a random number is. fm1_lcg_next() in fm1_drift.h is now
 * the one place the step itself is written.
 *
 * Clamped at -32767 rather than letting -32768 through. One draw in 65536
 * lands there; every other source in the matrix states its range as +-32767
 * and this one may as well be honest about it. The cost is a compare at note
 * rate, which is nothing. */
#define MD_RND_Q15(u)  ((int32_t)((uint32_t)(u) & 0xFFFFu) - 32768)

/* HOW MANY LEVELS THE DISCRETE RANDOM HAS. SEVEN, and the number is the
 * whole feature -- a quantiser with the wrong level count is either a
 * continuous random with stairs or a coin toss.
 *
 * Seven because:
 *
 * 1. IT IS ODD, SO ZERO IS ONE OF THEM. The middle level is exactly 0, which
 *    means "the value you set the knob to" -- the note you played, the
 *    cutoff you dialled. A melody generator that can never play the root is
 *    not a melody generator, and an even level count can never land on the
 *    centre at all. This is the constraint that rules out 4, 8 and 16, which
 *    are otherwise the convenient numbers.
 *
 * 2. SEVEN IS THE SIZE OF A SCALE. It is the count a listener already has an
 *    ear for -- the number of distinct pitches a melody in a key draws from
 *    -- so a run of notes off this source reads as a tune rather than as a
 *    list of numbers.
 *
 * 3. IT IS WHERE REPETITION BECOMES AUDIBLE. That is the measurable half of
 *    the argument. With N levels drawn uniformly, a four-note phrase repeats
 *    at least one of its levels with probability 1 - (N-1)(N-2)(N-3)/N^3:
 *    81% at N=4, 48% at N=7, 23% at N=16. At four levels nearly every phrase
 *    repeats and the thing sounds like a two-note alternation; at sixteen a
 *    repeat is rare enough that nothing ever rhymes and it is heard as
 *    noise. Around half is where a phrase has SHAPE -- figures that come
 *    back, but not every bar.
 *
 * What one level is WORTH depends on the destination and on AMOUNT, and that
 * is a property of the matrix rather than of this constant: PITCH scales a
 * full-scale source to +-12 semitones, so at full AMOUNT the seven outcomes
 * are a major third apart and at half AMOUNT a whole tone apart. Both are
 * usable on the first try, which is the test a default has to pass. */
#define MD_RNDQ_LEVELS 7

/* One level, in Q15. 32766 / 3, so the seven levels are -32766, -21844,
 * -10922, 0, +10922, +21844, +32766: symmetric, with an EXACT zero in the
 * middle and the ends one short of full scale (which is where MD_VEL_Q15
 * stops too, for the same "monotonic in one multiply" reason). */
#define MD_RNDQ_STEP   10922

/* Sixteen bits of a draw onto that grid. `u * 7 >> 16` is a 32-bit multiply
 * and a shift -- NO DIVISION, which is the dsp/ rule -- and maps 0..65535
 * onto 0..6 with a bias of one part in ten thousand between the levels,
 * which is well under the ear and well under anything a test could resolve.
 * Subtracting LEVELS/2 centres it; multiplying by the step spreads it. */
#define MD_RNDQ_Q15(u)                                                     \
    ((((int32_t)((((uint32_t)(u) & 0xFFFFu) * MD_RNDQ_LEVELS) >> 16))      \
      - (MD_RNDQ_LEVELS / 2)) * MD_RNDQ_STEP)

/* --- what a modulation slot can reach ------------------------------------
 *
 * ONE flat byte. A slot stores a target the way it stores a source, so the
 * two halves of a row are the same kind of thing and the row is four bytes
 * wide with no special cases.
 *
 * Flat, but GROUPED: the categories below are contiguous runs, which is what
 * lets SHIFT jump the encoder a whole run at a time the way it already
 * jumps the shape list. Two hundred and two entries is far too many to
 * scroll one step at a time; FM1_MTJUMP below is the ladder SHIFT walks,
 * and it lists every INSTANCE, not only every category, because one stop per
 * category would put a whole FX channel's run -- MT_FX_N, sixteen clicks --
 * between FX1 and FX2.
 *
 * FM1_MTCAT_BASE is NOT that ladder, and this comment named it as one until
 * the modulation audit. It is the NINE CATEGORY bases, used to spell a
 * target and to find which category a byte falls in; the SHIFT stops are
 * FM1_MTJUMP, which is twenty-five entries long because there are
 * twenty-five instances -- three voices, ALL, four FX channels, four mix
 * buses, the globals, four LFOs, four envelopes and three VCAs.
 *
 * There is no name TABLE. A target's name is composed -- "V2 F1CUT",
 * "ALL PITCH", "FX3 DECAY" -- because a hundred strings that are all a
 * prefix plus one of four suffix lists is a table that exists to be got out
 * of step with the enum beside it. fm1_modtgt_decode() below is the single
 * place that knows the layout; the UI formats what it returns, and for an FX
 * target it asks the CHANNEL what its slot is called.
 *
 * ALL is here because it is the COMMON case and a matrix that makes the
 * common case cost three slots is a matrix nobody fills in. One row,
 * LFO1 -> ALL PITCH, is a vibrato across the whole instrument. Done per
 * voice that is three rows of the thirty-two gone on one gesture.
 *
 * ALL is not a fourth voice: it sums into every voice's accumulator, so a
 * per-voice SOURCE stays per-voice through it. DRIFT -> ALL PITCH gives
 * three voices wandering independently, which is the whole reason drift is
 * a source. An LFO through the same row gives three voices moving together.
 * Those are different patches and both are one row. */
#define FM1_MD_VOICES 3     /* == FM1_VOICES; test_pages.c asserts it */
#define FM1_MD_SLOTS  32

/* How many effect channels and mix buses there are. These belong with
 * fm1_route.h's routing model and used to live there -- but that file
 * includes this one, and the target map below has to size its FX and MIX
 * runs from them, so they moved up rather than becoming a second copy. */
#define FM1_FX_CHANS   4
#define FM1_MIX_CHANS  4

/* AND HOW MANY MODULATORS, for the same reason and by the same rule. The
 * LFO count used to live in fm1_lfo.h and the envelope count beside the
 * G_EN block four hundred lines below; both are now sized INTO the target
 * map above them, so both had to come up here. Neither file keeps a second
 * copy -- fm1_lfo.h includes this one and reads FM1_LFOS from it. */
#define FM1_LFOS       4
#define FM1_MOD_ENVS   4

/* The sub-lists the composed name draws its suffix from.
 *
 * AN FX TARGET'S SUB IS THE SLOT INDEX, all sixteen of them, and it has to
 * be: ModPushGlobals resolves the global parameter as G_FX(inst, G_FX_P1 +
 * sub), so any count short of FM1_FX_NPARM is not a smaller menu, it is a
 * block of slots the matrix cannot address. It was three, which left a
 * reverb's DECAY, DAMP, DIFFUS, SHIMMR, PREDLY and ATTACK and a delay's DAMP
 * and SPREAD with no target at all.
 *
 * There is no name list beside it either. Slot 2 is DECAY on a reverb,
 * FEEDBK on a delay and BITS on a crusher, so the only honest label comes
 * from fm1_fx_pname(type, slot, room) with the CHANNEL'S CURRENT STATE --
 * which is what the FX page already does. The three strings that used to live here
 * ("P1", "P2", "MIX") were wrong twice over: they named a position rather
 * than a parameter, and the position they named was not the one the engine
 * moved. The literal 16 rather than FM1_FX_NPARM because that macro is
 * declared with the patchbay further down this file; fm1_drone.cc asserts
 * the two agree. */
#define MT_FX_N    16
#define MT_MIX_LVL 0
#define MT_MIX_PAN 1
#define MT_MIX_N   2
#define MT_GLO_MASTER 0
#define MT_GLO_SPREAD 1
#define MT_GLO_GAIN   2      /* the output boost -- tremolo, swells, ducking */
#define MT_GLO_N      3

/* --- THE MODULATORS THEMSELVES, as destinations -------------------------
 *
 * An LFO whose RATE is swept by another LFO, an envelope whose DECAY grows
 * as a second envelope opens, a VCA whose ATTACK follows a slow drift. This
 * is the half of a modulation matrix that makes a drone machine MOVE rather
 * than merely wobble, and none of it was reachable: the map stopped at the
 * things the modulators were pointed AT.
 *
 * WHAT IS DELIBERATELY NOT HERE, and it is five controls:
 *
 *   LFO MODE   the wave. SINE, TRI, SAW, RAMP, SQR, S&H, SMOOTH.
 *   LFO TRIG   FREE / V1 / V2 / V3.
 *   LFO POL    BI / POS / NEG.
 *   EN  TRIG   FREE / V1 / V2 / V3.
 *   EN  LOOP   off / on.
 *
 * Every one of them is an ENUMERATION -- a set of named positions with
 * nothing in between. The matrix does not step between values, it ADDS to
 * an accumulator and pushes the sum, so a modulated enum is dragged through
 * every member it passes: an LFO MODE swung from SINE to S&H would be a
 * triangle, a saw, a ramp and a square on the way, each of them audible and
 * none of them asked for. That is exactly the defect fm1_kind_is_smoothed
 * below was written to stop a KNOB causing, and routing a slot at one would
 * reintroduce it through the back door. dsp/tests/test_pages.c asks the
 * same predicate about every target here, so the rule is enforced rather
 * than described.
 *
 * (A LOOP or a TRIG that a matrix row could flip is a real want. It is a
 * different mechanism -- a gate, not a continuous depth -- and it does not
 * belong in a map whose rows are an attenuverter.)
 *
 * THE VCA ENVELOPE IS ITS OWN CATEGORY, NOT FIVE MORE MD_* DESTINATIONS,
 * and that is load bearing. A voice target is MT_VBASE + voice * MD_NDEST,
 * so growing MD_NDEST by five would move every V2 and V3 target five and
 * ten places -- silently rewriting what the TARGET byte in every saved
 * patch points at, and costing a PATCH_MAGIC bump and a migration. It would
 * also take MD_NDEST to 21 and fire the SHIFT ladder's assertion below.
 * Appending instead leaves every stored byte alone. */
#define MT_LFO_RATE   0
#define MT_LFO_AMT    1
#define MT_LFO_PHASE  2
#define MT_LFO_JIT    3
#define MT_LFO_ENERGY 4
/* SLEW, added in the same breath as the control itself and for a reason
 * that is purely arithmetic: every target byte above MT_LBASE is moving
 * anyway this release, so the FIVE places adding a sixth LFO sub would
 * normally cost -- MT_EBASE, MT_CBASE, MT_NTARGET, the SHIFT ladder and the
 * PATCH_MAGIC bump -- are already being paid. Deferring it to the next
 * release would buy nothing and cost a second bump. It is continuous, so
 * unlike MODE/TRIG/POL it is a legitimate thing to sweep. */
#define MT_LFO_SLEW   5
#define MT_LFO_N      6      /* MODE, TRIG and POL are enums: see above */

/* The modulation envelope's seven continuous controls. They are G_EN_ATK
 * through G_EN_RCRV in that order, so a sub IS the G_EN offset and there is
 * no table in between -- the typedef below holds that. TRIG and LOOP are
 * offsets 7 and 8 and are enums, which is why the count stops at 7. */
#define MT_EN_ATK   0
#define MT_EN_HOLD  1
#define MT_EN_DEC   2
#define MT_EN_SUS   3
#define MT_EN_REL   4
#define MT_EN_ACRV  5
#define MT_EN_RCRV  6
#define MT_EN_N     7

/* The per-voice VCA envelope's five. P_ATTACK .. P_RELEASE, contiguous in
 * the voice table, so a sub is an offset from P_ATTACK -- again held by a
 * typedef rather than by hope.
 *
 * NOT the VCA's MODE (ENV_M_*, an enumeration) and not its two CURVES: the
 * curves are continuous and would be legitimate, but they are a per-voice
 * pair that nothing has asked to move and every target costs a byte of a
 * map with a hard 256 ceiling. The four modulation envelopes DO expose
 * their curves, which is where a shape that changes as it runs belongs. */
#define MT_VCA_ATK  0
#define MT_VCA_HOLD 1
#define MT_VCA_DEC  2
#define MT_VCA_SUS  3
#define MT_VCA_REL  4
#define MT_VCA_N    5

/* APPEND ONLY, FOREVER. A TARGET is one byte in a saved patch, so the only
 * change that costs nothing is one that adds to the TOP. The three
 * categories below sit above MT_GBASE for exactly that reason, and
 * test_pages.c pins the six older bases as literals so an insertion is a
 * failing test rather than a corrupted patch. */
enum {
    MT_NONE  = 0,
    MT_VBASE = 1,                                       /* V1..V3, 16 each */
    MT_ABASE = MT_VBASE + FM1_MD_VOICES * MD_NDEST,     /* ALL,     16     */
    MT_FBASE = MT_ABASE + MD_NDEST,                      /* FX1..4, 16each */
    MT_MBASE = MT_FBASE + FM1_FX_CHANS * MT_FX_N,        /* MIX1..4, 2each */
    MT_GBASE = MT_MBASE + FM1_MIX_CHANS * MT_MIX_N, /* MASTER, SPREAD, GAIN */
    MT_LBASE = MT_GBASE + MT_GLO_N,                      /* LFO1..4, 5each */
    MT_EBASE = MT_LBASE + FM1_LFOS * MT_LFO_N,           /* EN1..4,  7each */
    MT_CBASE = MT_EBASE + FM1_MOD_ENVS * MT_EN_N,        /* VCA1..3, 5each */
    MT_NTARGET = MT_CBASE + FM1_MD_VOICES * MT_VCA_N
};

/* THE WALL IS 256 AND THERE IS NO WARNING BEFORE IT. A target is a uint8_t
 * on the wire, in the patch, in FM1_GDEF's `max` and in the descriptor's
 * eset header, so the map simply wraps -- a target would route to whatever
 * sits at `t - 256`. 203 leaves 53. A negative array size rather than
 * static_assert, because this header is plain C89 as well as C++. */
typedef char fm1_target_map_fits_a_byte[MT_NTARGET <= 255 ? 1 : -1];

/* The GLOBAL targets -- everything from FX1 P1 up -- are one contiguous run
 * at the top, so the engine's global accumulator indexes straight off it.
 * The per-voice ones are not in here: they go to a voice's own array. */
#define FM1_GMOD_BASE  MT_FBASE
#define FM1_GMOD_N     (MT_NTARGET - MT_FBASE)

/* The categories, in enum order.
 *
 * MTC_* is a DECODE RESULT and is never stored, so unlike a target byte it
 * could in principle be reordered. It is appended to anyway: ui_modtgt and
 * ModPushGlobals both switch on it, and a reorder would be a silent change
 * to two switches in two licences' worth of files for no gain. */
enum { MTC_NONE, MTC_VOICE, MTC_ALL, MTC_FX, MTC_MIX, MTC_GLOBAL,
       MTC_LFO, MTC_ENV, MTC_VCA, MTC_NCAT };
static const char *const FM1_MTCAT_NAME[MTC_NCAT] = {
    "---", "VOICE", "ALL", "FX", "MIX", "GLOBAL", "LFO", "ENV", "VCA"
};
static const uint8_t FM1_MTCAT_BASE[MTC_NCAT] = {
    MT_NONE, MT_VBASE, MT_ABASE, MT_FBASE, MT_MBASE, MT_GBASE,
    MT_LBASE, MT_EBASE, MT_CBASE
};

/* WHERE SHIFT STOPS ON THE TARGET KNOB.
 *
 * One stop per INSTANCE, not per category, and that is the whole of what
 * sixteen FX slots cost the navigation. Six category stops were right for
 * fifty-nine targets: the widest run was nine. A channel's FX run is
 * MT_FX_N -- sixteen -- so a ladder of categories would put SIXTEEN clicks
 * between FX1 and FX2 and make the coarse control useless exactly where the
 * new targets live. (This said sixty-three, which is the whole FX block of
 * four channels less one and not a distance between two adjacent stops; the
 * comment two hundred lines up said fifteen. Both were wrong, in different
 * directions, about the same number.) Fourteen stops put at most fifteen
 * clicks between any target and the nearest one, which is one less than the
 * run WIDTH -- the same distance the voice destinations have always been
 * from their own base.
 *
 * Strictly increasing, every entry the first target of its instance, and no
 * gap wider than the widest run. test_pages.c asserts all three, because
 * this is a hand-written list standing in front of arithmetic bases and the
 * failure mode is a stop that lands mid-run and routes to the wrong thing. */
#define FM1_MTJUMP_N (1 + FM1_MD_VOICES + 1 + FM1_FX_CHANS + FM1_MIX_CHANS \
                      + 1 + FM1_LFOS + FM1_MOD_ENVS + FM1_MD_VOICES)
static const uint8_t FM1_MTJUMP[FM1_MTJUMP_N] = {
    MT_NONE,
    MT_VBASE + 0 * MD_NDEST, MT_VBASE + 1 * MD_NDEST, MT_VBASE + 2 * MD_NDEST,
    MT_ABASE,
    MT_FBASE + 0 * MT_FX_N,  MT_FBASE + 1 * MT_FX_N,
    MT_FBASE + 2 * MT_FX_N,  MT_FBASE + 3 * MT_FX_N,
    MT_MBASE + 0 * MT_MIX_N, MT_MBASE + 1 * MT_MIX_N,
    MT_MBASE + 2 * MT_MIX_N, MT_MBASE + 3 * MT_MIX_N,
    MT_GBASE,
    /* ELEVEN MORE STOPS, one per modulator, for the reason the FX channels
     * got theirs: one stop per CATEGORY would put twenty clicks between
     * LFO1 and the envelopes and twenty-eight between EN1 and the VCAs,
     * which is the coarse control failing exactly where the new targets
     * are. Eleven stops keep the widest run at seven -- the envelope's own
     * width -- well under the FX channel's sixteen, so the ceiling the
     * assertion below protects does not move. */
    MT_LBASE + 0 * MT_LFO_N, MT_LBASE + 1 * MT_LFO_N,
    MT_LBASE + 2 * MT_LFO_N, MT_LBASE + 3 * MT_LFO_N,
    MT_EBASE + 0 * MT_EN_N,  MT_EBASE + 1 * MT_EN_N,
    MT_EBASE + 2 * MT_EN_N,  MT_EBASE + 3 * MT_EN_N,
    MT_CBASE + 0 * MT_VCA_N, MT_CBASE + 1 * MT_VCA_N,
    MT_CBASE + 2 * MT_VCA_N
};

/* THE VOICE RUN IS NOW EXACTLY AS WIDE AS THE WIDEST FX RUN, and that is the
 * ceiling. test_pages.c asserts no gap in this ladder is wider than MT_FX_N,
 * which is what keeps SHIFT coarse; a seventeenth voice destination would
 * make the voice runs the widest thing in the map and fire that assertion --
 * correctly, because it would mean seventeen clicks between a voice's first
 * target and its last with no coarse way across. The next destination after
 * that needs a stop here, not just an enum entry. */
typedef char fm1_voice_dests_fit_the_ladder[MD_NDEST <= MT_FX_N ? 1 : -1];

/* The stop at or below `t`, as an index into FM1_MTJUMP. The knob is not
 * always sitting on a stop -- a fine turn leaves it anywhere -- so SHIFT has
 * to find where it IS before it can move a whole run. */
static inline uint8_t fm1_mtjump_at(uint8_t t)
{
    uint8_t i = FM1_MTJUMP_N - 1u;
    while (i > 0u && FM1_MTJUMP[i] > t) i--;
    return i;
}

/* The per-voice destinations, named. Used for V1..V3 and for ALL.
 *
 * EVERY NAME HERE IS A PARAMETER, NOT A UNIT. Two of them used to be "SL1"
 * and "SL2", which named the slot and left the player to guess which of its
 * two knobs a row moved -- and the answer was P1, always, because P2 had no
 * destination. Now both do, so each says which: S1P1 and S1P2. The UI
 * relabels them per voice from FM1_SLOT_P1 / FM1_SLOT_P2 -- "V2 S1TUNE",
 * "V2 S1FEEDBK" -- exactly as it relabels an FX target from FM1_FX_PN.
 * These four strings are the fallback the ALL row prints, because ALL spans
 * three voices that may hold three different slot types and no single
 * parameter name is true of all of them.
 *
 * The rest are the names the voice's own pages use, so a target and the knob
 * it points at are spelled the same: F1RES sits beside F1CUT the way the
 * filter page has them, DRIVE is the DRIVE knob, and FM and MOD are the two
 * attenuverters under those exact labels on the SHAPE page.
 *
 * FM AND MOD KEEP THE PANEL'S WORDS rather than being expanded to something
 * like "FM DEPTH". They are attenuverters: the knob called FM scales drift
 * into pitch, and a destination called anything else would be a second name
 * for one control. Six characters is also the column (fm1_pages.h), and the
 * composed form is "V2 FM" -- unambiguous because a voice has exactly one
 * knob by that name. */
static const char *const FM1_MDEST_NAME[MD_NDEST] = {
    "PITCH", "TIMBRE", "COLOR", "LEVEL", "F1CUT", "F2CUT", "S1P1", "S2P1",
    "PAN",
    "FM", "MOD", "F1RES", "F2RES", "DRIVE", "S1P2", "S2P2"
};
/* NO FM1_MTFX_NAME. An effect slot has no fixed name -- see MT_FX_N above.
 * The UI spells an FX target from fm1_fx_pname() in fm1_route.h, reading the
 * channel's own TYPE and -- on a reverb -- its ROOM, exactly as the FX page
 * labels the same slot. A slot the loaded type does not use reads "----"
 * there, and so does the one of DAMP / SHIMMR that the current room leaves
 * inert; the target display says so rather than inventing a name for it. */
static const char *const FM1_MTMIX_NAME[MT_MIX_N] = { "LVL", "PAN" };
static const char *const FM1_MTGLO_NAME[MT_GLO_N] = { "MASTER", "SPREAD", "GAIN" };

/* THE MODULATORS' SUFFIXES, spelled exactly as their own pages spell them,
 * so "LFO2 RATE" on the TARGET knob and RATE on the LFO page are the same
 * word. Six characters at most, the knob column (fm1_pages.h) -- which is
 * why the LFO's is "ENERGY" and the envelope's are the page's own short
 * forms rather than ATTACK / DECAY / SUSTAIN / RELEASE.
 *
 * The VCA list is NOT shared with the envelope's: they differ by the two
 * curves, and a shared list with a shorter count would be a table whose
 * length is a lie the day somebody reads past it. */
static const char *const FM1_MTLFO_NAME[MT_LFO_N] = {
    "RATE", "AMT", "PHASE", "JIT", "ENERGY", "SLEW"
};
static const char *const FM1_MTEN_NAME[MT_EN_N] = {
    "ATK", "HOLD", "DEC", "SUS", "REL", "ACRV", "RCRV"
};
static const char *const FM1_MTVCA_NAME[MT_VCA_N] = {
    "ATK", "HOLD", "DEC", "SUS", "REL"
};

/* Split a target byte into category, instance and sub-index.
 *
 * `inst` is the voice / channel / bus, 0-based, and is 0 for the categories
 * that have only one instance. `sub` indexes the suffix list for that
 * category. Out of range lands on MTC_NONE rather than reading past a table:
 * a stored patch from a future layout must go quiet, not scribble. */
typedef struct { uint8_t cat, inst, sub; } fm1_modtgt_t;

static inline fm1_modtgt_t fm1_modtgt_decode(uint8_t t)
{
    fm1_modtgt_t r;
    r.cat = MTC_NONE; r.inst = 0; r.sub = 0;
    if (t == MT_NONE || t >= MT_NTARGET) return r;

    if (t >= MT_CBASE) {
        r.cat = MTC_VCA;
        r.inst = (uint8_t)((t - MT_CBASE) / MT_VCA_N);
        r.sub  = (uint8_t)((t - MT_CBASE) % MT_VCA_N);
    } else if (t >= MT_EBASE) {
        r.cat = MTC_ENV;
        r.inst = (uint8_t)((t - MT_EBASE) / MT_EN_N);
        r.sub  = (uint8_t)((t - MT_EBASE) % MT_EN_N);
    } else if (t >= MT_LBASE) {
        r.cat = MTC_LFO;
        r.inst = (uint8_t)((t - MT_LBASE) / MT_LFO_N);
        r.sub  = (uint8_t)((t - MT_LBASE) % MT_LFO_N);
    } else if (t >= MT_GBASE) {
        r.cat = MTC_GLOBAL; r.sub = (uint8_t)(t - MT_GBASE);
    } else if (t >= MT_MBASE) {
        r.cat = MTC_MIX;
        r.inst = (uint8_t)((t - MT_MBASE) / MT_MIX_N);
        r.sub  = (uint8_t)((t - MT_MBASE) % MT_MIX_N);
    } else if (t >= MT_FBASE) {
        r.cat = MTC_FX;
        r.inst = (uint8_t)((t - MT_FBASE) / MT_FX_N);
        r.sub  = (uint8_t)((t - MT_FBASE) % MT_FX_N);
    } else if (t >= MT_ABASE) {
        r.cat = MTC_ALL;  r.sub = (uint8_t)(t - MT_ABASE);
    } else {
        r.cat = MTC_VOICE;
        r.inst = (uint8_t)((t - MT_VBASE) / MD_NDEST);
        r.sub  = (uint8_t)((t - MT_VBASE) % MD_NDEST);
    }
    return r;
}

/* --- the curve on a slot --------------------------------------------------
 *
 * Applied ONCE PER BLOCK, in the matrix evaluator, not per sample: every
 * destination here is block-rate by construction, so a curve costs thirty-two
 * evaluations a block however many samples the block holds.
 *
 * The six are the ones that are not expressible any other way:
 *
 *   LIN   the identity.
 *   EXP   x|x|, so the middle of the knob is gentle and the ends are steep.
 *         What a pitch or a cutoff sweep wants -- linear modulation of an
 *         exponential parameter spends most of its travel at the top.
 *   LOG   the mirror: fast off zero, flat at the extremes. A tremolo that
 *         stays near full and only dips.
 *   S     smoothstep. Rounds the turnarounds of a triangle and the corner of
 *         a square, which is the difference between a sweep and a lurch.
 *   UNI   fold a bipolar source into 0..+1. An LFO that only ever opens a
 *         filter, never closes it -- unreachable with a depth alone, because
 *         depth scales the swing and cannot move its centre.
 *   ABS   rectify. Full-wave, so the source arrives at twice its rate with
 *         its own shape. Also unreachable with a depth alone.
 *
 * UNI and ABS are the two that earn their place: the other four are taste,
 * these two are routings you could not build otherwise. */
enum { MC_LIN = 0, MC_EXP, MC_LOG, MC_S, MC_UNI, MC_ABS, MC_NCURVE };
static const char *const FM1_MODCRV_NAME[MC_NCURVE] = {
    "LIN", "EXP", "LOG", "S", "UNI", "ABS"
};

/* EQ band b (0..2), control j. Same shape as the patchbay's G_FX(). */
/* Modulation envelope n (0..3), control j. */
#define G_EN_BASE    G_EN1_ATK
/* 9 -> 10: POLARITY, appended as control index 9. Growing a stride is the
 * move G_LFO_STRIDE already made for SLEW, and fm1_blocks.h's comment
 * documents it as the expected kind of change: a host addresses a control by
 * its index WITHIN its block, so indices 0..8 go on meaning exactly what
 * they meant and every automation lane bound to one survives. What does not
 * survive is the FLAT index of every global after the envelopes -- which is
 * why this costs a PATCH_MAGIC bump. */
#define G_EN_STRIDE  10
#define G_EN(n, j)   (G_EN_BASE + (n) * G_EN_STRIDE + (j))
#define G_EN_ATK     0
#define G_EN_HOLD    1
#define G_EN_DEC     2
#define G_EN_SUS     3
#define G_EN_REL     4
#define G_EN_ACRV    5
#define G_EN_RCRV    6
#define G_EN_TRIG    7
#define G_EN_LOOP    8
/* POLARITY, and it does NOT mean what an LFO's POL means, because the two
 * signals do not start in the same place.
 *
 * An LFO is natively BIPOLAR, so LFP_POS folds its swing up into 0..+1 and
 * LFP_NEG folds it down. An envelope is natively UNIPOLAR, 0..+1, so the
 * same three names have to act on it the other way round:
 *
 *   POS   0..+1, the native stroke, and the DEFAULT
 *   NEG   0..-1, the same stroke pulling the target down instead of up
 *   BI   -1..+1, the stroke stretched across the whole range
 *
 * Reusing LFP_* and K_LFOPOL rather than inventing a parallel set: the
 * names mean the same thing to a player -- which part of the range comes
 * out -- and one label set is one thing to learn and one list on the wire.
 *
 * THE DEFAULT IS POS AND NOT BI, unlike the LFOs'. BI is the LFO's resting
 * state because a centred LFO is silent; an envelope in BI rests at FULL
 * NEGATIVE, because that is where a 0..1 signal stretched to -1..+1 sits
 * when it is idle. That is the correct meaning of bipolar here and a
 * perfectly good sound -- a pitch that dives and settles -- but it is not
 * what somebody adding an envelope expects to happen before they touch
 * anything. */
#define G_EN_POL     9
/* FM1_MOD_ENVS moved up beside FM1_FX_CHANS: the target map sizes the EN
 * category from it and is declared above this. */

/* What starts one. FREE runs on its own; the rest follow a voice's gate, so
 * an envelope can shadow the voice it is shaping without being wired to it. */
/* One entry per voice, so this list shortened with FM1_VOICES. A trigger
 * aimed at a voice that no longer exists is a control that silently never
 * fires, which is why the K_ENTRIG maxima below move with it. */
enum { ENT_FREE = 0, ENT_V1, ENT_V2, ENT_V3, ENT_NTRIG };
static const char *const FM1_ENTRIG_NAME[ENT_NTRIG] = {
    "FREE", "V1", "V2", "V3"
};

/* Mix bus n (0..3), control j. Same shape as G_FX() and P_EQ(). */
#define G_MIX_BASE   G_MIX1_LEVEL
#define G_MIX_STRIDE 2
#define G_MIX(n, j)  (G_MIX_BASE + (n) * G_MIX_STRIDE + (j))
#define G_MIX_LEVEL  0
#define G_MIX_PAN    1

#define P_EQ_BASE    P_EQ1_MODE
#define P_EQ_STRIDE  5
#define P_EQ(b, j)   (P_EQ_BASE + (b) * P_EQ_STRIDE + (j))
#define P_EQ_MODE    0
#define P_EQ_FRQ     1
#define P_EQ_GAIN    2
#define P_EQ_RES     3
#define P_EQ_MIX     4

/* --- global parameters (MIDI channel 16) -------------------------------- */
enum {
    G_MASTER, G_SPREAD, G_HAAS,
    /* The FX patchbay: four effect channels (fm1_rack.h). Five controls
     * each -- TYPE, two effect parameters, MIX, and DEST, the one cable out.
     * DEST is what makes this a patchbay rather than an insert rack: set it
     * to OFF and everything feeding that channel goes silent, because the
     * cable is unplugged. */
    G_FX1_TYPE,
    G_FX1_DEST, G_FX1_O1GAIN, G_FX1_O2DEST, G_FX1_O2GAIN,
    G_FX1_O3DEST, G_FX1_O3GAIN, G_FX1_O4DEST, G_FX1_O4GAIN,
    G_FX1_P1,
    G_FX1_P2,
    G_FX1_P3,
    G_FX1_P4,
    G_FX1_P5,
    G_FX1_P6,
    G_FX1_P7,
    G_FX1_P8,
    G_FX1_P9,
    G_FX1_P10,
    G_FX1_P11,
    G_FX1_P12,
    G_FX1_P13,
    G_FX1_P14,
    G_FX1_P15,
    G_FX1_P16,
    G_FX2_TYPE,
    G_FX2_DEST, G_FX2_O1GAIN, G_FX2_O2DEST, G_FX2_O2GAIN,
    G_FX2_O3DEST, G_FX2_O3GAIN, G_FX2_O4DEST, G_FX2_O4GAIN,
    G_FX2_P1,
    G_FX2_P2,
    G_FX2_P3,
    G_FX2_P4,
    G_FX2_P5,
    G_FX2_P6,
    G_FX2_P7,
    G_FX2_P8,
    G_FX2_P9,
    G_FX2_P10,
    G_FX2_P11,
    G_FX2_P12,
    G_FX2_P13,
    G_FX2_P14,
    G_FX2_P15,
    G_FX2_P16,
    G_FX3_TYPE,
    G_FX3_DEST, G_FX3_O1GAIN, G_FX3_O2DEST, G_FX3_O2GAIN,
    G_FX3_O3DEST, G_FX3_O3GAIN, G_FX3_O4DEST, G_FX3_O4GAIN,
    G_FX3_P1,
    G_FX3_P2,
    G_FX3_P3,
    G_FX3_P4,
    G_FX3_P5,
    G_FX3_P6,
    G_FX3_P7,
    G_FX3_P8,
    G_FX3_P9,
    G_FX3_P10,
    G_FX3_P11,
    G_FX3_P12,
    G_FX3_P13,
    G_FX3_P14,
    G_FX3_P15,
    G_FX3_P16,
    G_FX4_TYPE,
    G_FX4_DEST, G_FX4_O1GAIN, G_FX4_O2DEST, G_FX4_O2GAIN,
    G_FX4_O3DEST, G_FX4_O3GAIN, G_FX4_O4DEST, G_FX4_O4GAIN,
    G_FX4_P1,
    G_FX4_P2,
    G_FX4_P3,
    G_FX4_P4,
    G_FX4_P5,
    G_FX4_P6,
    G_FX4_P7,
    G_FX4_P8,
    G_FX4_P9,
    G_FX4_P10,
    G_FX4_P11,
    G_FX4_P12,
    G_FX4_P13,
    G_FX4_P14,
    G_FX4_P15,
    G_FX4_P16,
    /* Four LFOs, four controls each -- exactly one Page. Global rather than
     * per-voice on purpose: per-voice independence is already what the drift
     * gives, and what these add is the opposite, all four voices moving
     * together (fm1_lfo.h). */
    /* SLEW IS THE NINTH, AND IT IS APPENDED INSIDE THE STRIDE rather than
     * bolted on at the end of the table. That costs a PATCH_MAGIC bump --
     * every global above the LFOs moves by four -- and it was chosen over
     * the free alternatives knowingly: a control that belongs to an LFO has
     * to live at a fixed offset from that LFO's base or G_LFO(n, j), the
     * descriptor's LFO block, the page's subject stride and the matrix's
     * FM1_MTLFO_OFF all stop being arithmetic and start being tables.
     * tools/fm1_patch_e7_to_e8.py is the price, paid once, offline. */
    G_LFO1_RATE, G_LFO1_AMT, G_LFO1_PHASE, G_LFO1_MODE,
    G_LFO1_JIT,  G_LFO1_ENG,  G_LFO1_TRIG,  G_LFO1_POL,  G_LFO1_SLEW,
    G_LFO1_SYNC,
    G_LFO2_RATE, G_LFO2_AMT, G_LFO2_PHASE, G_LFO2_MODE,
    G_LFO2_JIT,  G_LFO2_ENG,  G_LFO2_TRIG,  G_LFO2_POL,  G_LFO2_SLEW,
    G_LFO2_SYNC,
    G_LFO3_RATE, G_LFO3_AMT, G_LFO3_PHASE, G_LFO3_MODE,
    G_LFO3_JIT,  G_LFO3_ENG,  G_LFO3_TRIG,  G_LFO3_POL,  G_LFO3_SLEW,
    G_LFO3_SYNC,
    G_LFO4_RATE, G_LFO4_AMT, G_LFO4_PHASE, G_LFO4_MODE,
    G_LFO4_JIT,  G_LFO4_ENG,  G_LFO4_TRIG,  G_LFO4_POL,  G_LFO4_SLEW,
    G_LFO4_SYNC,
    /* The four mix buses. Each sums whatever points at it, applies a level
     * and a pan, and goes to the main output -- there is no DEST here on
     * purpose (fm1_route.h). Appended rather than placed beside the
     * patchbay, because fm1_drone_c.h mirrors the FX and LFO indices as
     * literals and inserting would renumber all of them. */
    /* FOUR MODULATION ENVELOPES, global.
     *
     * The per-voice envelope is the VCA and cannot be anything else -- every
     * voice needs its own amplitude contour. These are separate, and exist
     * because a modulation matrix whose only non-LFO source is an amplitude
     * envelope is a matrix with one interesting row: you could not open a
     * filter without also shaping the level, because it was the same
     * envelope.
     *
     * A TRIGGER rather than a gate: each one follows a chosen voice's gate,
     * or free-runs. LOOP restarts it when it finishes, which is what turns
     * an envelope into a shape generator.
     *
     * No MODE here. The VCA envelope's mode is about the GATE and takes a
     * shape with it; these have a trigger instead, so they need only the
     * curves. */
    G_EN1_ATK, G_EN1_HOLD, G_EN1_DEC, G_EN1_SUS, G_EN1_REL,
    G_EN1_ACRV, G_EN1_RCRV, G_EN1_TRIG, G_EN1_LOOP, G_EN1_POL,
    G_EN2_ATK, G_EN2_HOLD, G_EN2_DEC, G_EN2_SUS, G_EN2_REL,
    G_EN2_ACRV, G_EN2_RCRV, G_EN2_TRIG, G_EN2_LOOP, G_EN2_POL,
    G_EN3_ATK, G_EN3_HOLD, G_EN3_DEC, G_EN3_SUS, G_EN3_REL,
    G_EN3_ACRV, G_EN3_RCRV, G_EN3_TRIG, G_EN3_LOOP, G_EN3_POL,
    G_EN4_ATK, G_EN4_HOLD, G_EN4_DEC, G_EN4_SUS, G_EN4_REL,
    G_EN4_ACRV, G_EN4_RCRV, G_EN4_TRIG, G_EN4_LOOP, G_EN4_POL,

    G_MIX1_LEVEL, G_MIX1_PAN,
    G_MIX2_LEVEL, G_MIX2_PAN,
    G_MIX3_LEVEL, G_MIX3_PAN,
    G_MIX4_LEVEL, G_MIX4_PAN,

    /* THE MODULATION MATRIX. Thirty-two slots, four bytes each, LAST in the
     * table so that growing it renumbers nothing.
     *
     * Global rather than per-voice, which is the whole change: the old block
     * gave each voice nine fixed destinations and no way to reach an effect
     * or a bus at all. A slot here names its target, so one row can open
     * voice 2's filter, the next can sweep the reverb's decay, and a third
     * can do both voices at once through ALL.
     *
     * Thirty-two because the table is navigated rather than paged -- the
     * cost of a slot is one row on one page, not a page of its own, so the
     * number is set by how much routing an instrument this size can use
     * rather than by how much screen there is.
     *
     * Four bytes is the row: SOURCE, TARGET, CURVE, AMOUNT, one per knob,
     * which is exactly the four-knob rule with nothing borrowed and nothing
     * hidden under SHIFT. The old block put the source under a modifier and
     * that is precisely what made it unreadable.
     *
     * AMOUNT is bipolar about 64, like every other attenuverter here, so an
     * unrouted slot and a slot at centre are the same silence twice. */
    G_MD1_SRC,  G_MD1_TGT,  G_MD1_CRV,  G_MD1_AMT,
    G_MD2_SRC,  G_MD2_TGT,  G_MD2_CRV,  G_MD2_AMT,
    G_MD3_SRC,  G_MD3_TGT,  G_MD3_CRV,  G_MD3_AMT,
    G_MD4_SRC,  G_MD4_TGT,  G_MD4_CRV,  G_MD4_AMT,
    G_MD5_SRC,  G_MD5_TGT,  G_MD5_CRV,  G_MD5_AMT,
    G_MD6_SRC,  G_MD6_TGT,  G_MD6_CRV,  G_MD6_AMT,
    G_MD7_SRC,  G_MD7_TGT,  G_MD7_CRV,  G_MD7_AMT,
    G_MD8_SRC,  G_MD8_TGT,  G_MD8_CRV,  G_MD8_AMT,
    G_MD9_SRC,  G_MD9_TGT,  G_MD9_CRV,  G_MD9_AMT,
    G_MD10_SRC, G_MD10_TGT, G_MD10_CRV, G_MD10_AMT,
    G_MD11_SRC, G_MD11_TGT, G_MD11_CRV, G_MD11_AMT,
    G_MD12_SRC, G_MD12_TGT, G_MD12_CRV, G_MD12_AMT,
    G_MD13_SRC, G_MD13_TGT, G_MD13_CRV, G_MD13_AMT,
    G_MD14_SRC, G_MD14_TGT, G_MD14_CRV, G_MD14_AMT,
    G_MD15_SRC, G_MD15_TGT, G_MD15_CRV, G_MD15_AMT,
    G_MD16_SRC, G_MD16_TGT, G_MD16_CRV, G_MD16_AMT,
    G_MD17_SRC, G_MD17_TGT, G_MD17_CRV, G_MD17_AMT,
    G_MD18_SRC, G_MD18_TGT, G_MD18_CRV, G_MD18_AMT,
    G_MD19_SRC, G_MD19_TGT, G_MD19_CRV, G_MD19_AMT,
    G_MD20_SRC, G_MD20_TGT, G_MD20_CRV, G_MD20_AMT,
    G_MD21_SRC, G_MD21_TGT, G_MD21_CRV, G_MD21_AMT,
    G_MD22_SRC, G_MD22_TGT, G_MD22_CRV, G_MD22_AMT,
    G_MD23_SRC, G_MD23_TGT, G_MD23_CRV, G_MD23_AMT,
    G_MD24_SRC, G_MD24_TGT, G_MD24_CRV, G_MD24_AMT,
    G_MD25_SRC, G_MD25_TGT, G_MD25_CRV, G_MD25_AMT,
    G_MD26_SRC, G_MD26_TGT, G_MD26_CRV, G_MD26_AMT,
    G_MD27_SRC, G_MD27_TGT, G_MD27_CRV, G_MD27_AMT,
    G_MD28_SRC, G_MD28_TGT, G_MD28_CRV, G_MD28_AMT,
    G_MD29_SRC, G_MD29_TGT, G_MD29_CRV, G_MD29_AMT,
    G_MD30_SRC, G_MD30_TGT, G_MD30_CRV, G_MD30_AMT,
    G_MD31_SRC, G_MD31_TGT, G_MD31_CRV, G_MD31_AMT,
    G_MD32_SRC, G_MD32_TGT, G_MD32_CRV, G_MD32_AMT,

    /* OUT GAIN -- appended, deliberately, at the very end.
     *
     * Every global index above is a stored patch byte and a CC number, so
     * inserting this next to G_MASTER where it belongs by subject would
     * renumber 300-odd parameters and invalidate every saved patch and every
     * controller map for the sake of tidiness. The menu page puts it beside
     * MASTER; the enum does not have to.
     *
     * The ONE control in the instrument that can exceed unity. G_MASTER tops
     * out at 127, which the engine reads as 1.0, and the physical MASTER knob
     * is a 10-bit ADC squared into Q12 (platform.c), whose maximum is 4088 --
     * also 1.0. So before this, nothing anywhere could make the instrument
     * louder than the oscillators happened to be. */
    G_GAIN,

    /* --- WHICH MIDI CHANNEL TALKS TO WHICH VOICE ------------------------
     *
     * Appended at the end for the same reason G_GAIN was: every index above
     * is a stored patch byte and a CC number.
     *
     * Before this, a voice's MIDI channel WAS its index -- drone.c dispatched
     * on `ch < NV`, so voice 1 answered channel 1 and nothing else, and
     * channels 4-15 were dead. That is fine for one keyboard and useless for
     * a chain: the owner runs a TR-8S, a Digitone II and a TD-3-MO through
     * one USAMO and needs to choose which of them reaches which voice.
     *
     * 0 is OFF, 1..16 are the channels, 17 is OMNI. The defaults are 1, 2, 3,
     * which is exactly what the hardwired dispatch did -- so this changes no
     * behaviour until somebody changes a setting.
     */
    G_V1_CH, G_V2_CH, G_V3_CH,

    /* WHAT HAPPENS WHEN VOICES SHARE A CHANNEL, which is the setting that
     * makes the rest of it interesting.
     *
     * UNISON  every matching voice takes the note. With each voice at its own
     *         OCTAVE and DETUNE -- and each one internally a TRIPLE shape
     *         whose TIMBRE is a table of semitone intervals -- one key press
     *         is a stacked chord. This is the default because it is what the
     *         old hardwired dispatch did when two voices could not share a
     *         channel at all, and it is what a drone machine wants.
     * CYCLE   round robin: the note goes to the next matching voice only.
     * RANDOM  the note goes to one matching voice, chosen at random.
     *
     * CYCLE and RANDOM turn the instrument into a three-voice polyphonic
     * synth on one channel; UNISON keeps it a chord machine. A voice on a
     * channel of its own behaves identically under all three.
     */
    G_VOICE_MODE,

    /* FOUR KNOBS THAT ARE A MATRIX SOURCE, and the whole feature.
     *
     * A macro inverts the one-parameter-one-place rule the UX is built on: a
     * parameter you care about today gets pointed at a knob, and from then
     * on it is on the MACRO page for as long as the patch lives. Because a
     * macro is just a source, one knob reaching many parameters -- each with
     * its own AMOUNT and CURVE, some inverted -- is a morph, and twenty rows
     * on one knob is a scene morph. None of that is code here.
     *
     * THEY LIVE ON A PAGE, NOT ON SHIFT + KNOB. docs/IDEAS.md proposed
     * claiming ks[] on all twenty-three pages so the four were always under
     * your hands. That would have taken the per-page modifier away from
     * every page forever -- and the Plaits string needed exactly one of
     * those slots a week later (see P_STRUCT). A page costs one entry in
     * FM1_PG_GLO and keeps ks[] a per-page thing.
     *
     * Values only; no patch-stored names. A name is four strings in the
     * patch image and a second format decision, and the feature works
     * without one -- the MATRIX page already shows MACRO1..4 by name.
     *
     * Zero DSP: the matrix costs 0.7 of a point at all 32 slots and this
     * adds no slots, only four more things a slot can name. */
    G_MACRO1, G_MACRO2, G_MACRO3, G_MACRO4,

    /* WHAT A VOICE DOES WITH A NOTE THAT ARRIVES WHILE ONE IS STILL HELD.
     *
     * Beside the channel map because that is what this is: the other half of
     * "which part reaches which voice" is "how that voice answers a part
     * that plays legato". Every voice here is ALREADY monophonic -- one
     * st.note, one gate -- so none of this is a mono mode. It is what a mono
     * voice has always needed and this one never had.
     *
     * RETRIG  every note strikes the oscillator and restarts the envelope.
     *         What the instrument did before these existed.
     * LEGATO  a note that overlaps the one before it moves the pitch and
     *         nothing else: no strike, no envelope retrigger.
     * SLIDE   LEGATO, and the pitch GLIDES to the new note instead of
     *         jumping -- while a note played from silence still lands
     *         instantly. Fingered portamento, the way a TD-3 does it.
     *
     * SLIDE IMPLIES LEGATO rather than being orthogonal to it. Two flags
     * would be four combinations, two of which nobody asks for, on a knob
     * that then reads as a truth table instead of a list of three ways to
     * play. The owner called this one.
     *
     * Per voice, like the channels and like ENV MODE, for the same reason
     * ENV MODE gives: a latched bed under a part you play on top needs both
     * behaviours at once.
     *
     * THE STRIKE IS WHY LEGATO CANNOT BE UNCONDITIONAL. Fourteen of Braids'
     * shapes are silent without it -- a plucked string that is never
     * plucked is a delay line full of nothing -- so a voice that never
     * re-strikes is a voice that stops existing. RETRIG stays the default. */
    G_V1_NOTE, G_V2_NOTE, G_V3_NOTE,

    /* WHICH HELD NOTE COMES BACK when the one you just released was not the
     * only one down.
     *
     * A monophonic voice that forgets the keys still under your fingers is
     * the bug this shipped with: a voice remembered exactly one note, so
     * holding C, playing E and releasing E left SILENCE with C still held,
     * and releasing C then did nothing at all because the voice had stopped
     * believing in it. The stack fixes that; this says which of the notes on
     * it wins.
     *
     * LAST  the most recently pressed. What a keyboard player expects.
     * LOW   the lowest held note -- a bass line under a trill.
     * HIGH  the highest -- the lead on top of a held root.
     *
     * One setting for the instrument rather than three. Note priority is a
     * property of how a person plays, not of a sound, and the row has four
     * knobs. */
    G_NOTE_PRIO,

    NGPARAM
};

/* OUT GAIN, 0..127 -> Q12 amplitude, 4096 (unity) to 16306 (+12.0 dB).
 *
 * Linear in DECIBELS, not in amplitude: 0.0945 dB a step, evenly across the
 * whole travel. An amplitude-linear control spends its first half getting to
 * +6 dB and crams the top 6 dB into the last few degrees, which is the
 * failure mode a boost control is least able to afford -- the useful range is
 * at the top by definition.
 *
 *     FM1_GAIN_Q12[v] = round(4096 * 10^((12.0/20) * v/127))
 *
 * A table rather than an expression because the engine is integer-only and
 * there is no pow() on the target; 256 bytes of flash, read once a block. */
static const uint16_t FM1_GAIN_Q12[128] = {
     4096,  4141,  4186,  4232,  4278,  4325,  4372,  4420,
     4468,  4517,  4567,  4617,  4667,  4718,  4770,  4822,
     4875,  4928,  4982,  5036,  5092,  5147,  5204,  5260,
     5318,  5376,  5435,  5494,  5554,  5615,  5677,  5739,
     5802,  5865,  5929,  5994,  6060,  6126,  6193,  6261,
     6329,  6398,  6468,  6539,  6610,  6683,  6756,  6830,
     6904,  6980,  7056,  7134,  7212,  7290,  7370,  7451,
     7532,  7615,  7698,  7782,  7867,  7953,  8040,  8128,
     8217,  8307,  8398,  8490,  8583,  8676,  8771,  8867,
     8964,  9062,  9161,  9262,  9363,  9465,  9569,  9674,
     9779,  9886,  9995, 10104, 10214, 10326, 10439, 10553,
    10669, 10785, 10903, 11023, 11143, 11265, 11388, 11513,
    11639, 11766, 11895, 12025, 12156, 12289, 12424, 12560,
    12697, 12836, 12976, 13118, 13262, 13407, 13553, 13702,
    13851, 14003, 14156, 14311, 14467, 14626, 14786, 14947,
    15111, 15276, 15443, 15612, 15783, 15956, 16130, 16306,
};

/* Matrix slot n (0-based), control j. Same shape as G_FX() and P_EQ(). */
#define G_MD_BASE    G_MD1_SRC
#define G_MD_STRIDE  4
#define G_MD(n, j)   (G_MD_BASE + (n) * G_MD_STRIDE + (j))
#define G_MD_SRC     0
#define G_MD_TGT     1
#define G_MD_CRV     2
#define G_MD_AMT     3

/* A GLOBAL PARAMETER INDEX IS A uint16_t.
 *
 * It was a uint8_t, and the modulation matrix took NGPARAM to exactly 255 --
 * the last value that fits. The guard that used to stand here turned the
 * next addition into a compile error; this is that guard having fired and
 * been answered rather than worked around, because the table being full was
 * blocking a third effect parameter, the reverb's room selector and a
 * tempo division for the delay, all at once.
 *
 * Widened everywhere the index travels: this header's helpers, the engine's
 * SetGlobal / GetGlobal / ApplyGlobal, the C mirror's prototypes, the MIDI
 * map's `index + 1`, and the firmware's patch loops. A uint8_t left anywhere
 * on that path truncates silently -- 256 becomes 0 and the engine writes
 * G_MASTER -- so the type is spelled out rather than inferred.
 *
 * The VALUE stays a byte. That is what the CC map, the patch format and the
 * screen all speak, and widening it would buy resolution an enum or a table
 * index cannot use (fine editing already lives in the Q8 accumulator). */
typedef uint16_t fm1_gidx_t;

/* Still a ceiling, just a distant one: the CC map stores `index + 1` and a
 * patch is addressed by this type. A negative array size rather than
 * static_assert, because this header is plain C89 as well as C++. */
typedef char fm1_global_index_fits_a_halfword[NGPARAM <= 65534 ? 1 : -1];

/* LFO n (0-based), control j. Same shape as G_FX(). */
#define G_LFO_BASE   G_LFO1_RATE
/* TEN, NOT NINE, SINCE SYNC.
 *
 * GROWING THE STRIDE IS THE SUPPORTED MOVE and not a workaround: control
 * indices on the wire are (block, instance, control), so every index
 * already issued still means what it meant -- fm1_blocks.h says so in the
 * note above its tiling assert, and SLEW grew this same stride 8 -> 9.
 *
 * What it DOES cost is the patch image. g[] is stored flat by index, so a
 * tenth LFO control inserts four bytes in the MIDDLE and everything after
 * the LFOs moves: the ENV, MIX and MOD blocks all shift. That is why
 * fm1_patch_ec_to_ed.py has to MOVE bytes where the last two converters
 * were "three copies and a magic byte". The alternative was four loose
 * globals appended at the end, the way G_MACRO1..4 went in -- a trivial
 * migration bought with a model where a knob on the LFO page does not live
 * in the LFO block. The migration is written once; the model is read for
 * ever. */
#define G_LFO_STRIDE 10
#define G_LFO(n, j)  (G_LFO_BASE + (n) * G_LFO_STRIDE + (j))
#define G_LFO_RATE   0
#define G_LFO_AMT    1
#define G_LFO_PHASE  2
#define G_LFO_MODE   3      /* the WAVE: triangle, saw, square, S&H ... */
#define G_LFO_JIT    4      /* how much the period wanders, cycle to cycle */
#define G_LFO_ENG    5      /* how far the random modes jump */
#define G_LFO_TRIG   6      /* FREE, or restart with a voice */
#define G_LFO_SYNC   9      /* a SWITCH; the division is on RATE (fm1_route.h) */
#define G_LFO_POL    7      /* LFP_* -- which half of the swing comes out */
/* EIGHT, not inserted beside ENERGY where it belongs by subject. The eight
 * offsets above are what fm1_drone_c.h mirrors, what the descriptor issues
 * as control indices and what a host's automation lane stores; appending
 * leaves every one of them where it was and confines the damage to the
 * STRIDE -- which is one renumbering of the globals above the LFOs rather
 * than that plus a reshuffle inside every LFO. */
#define G_LFO_SLEW   8      /* how much of the cycle a random mode ramps over */

/* A MODULATION TARGET'S LFO SUB -> THE LFO CONTROL IT NAMES.
 *
 * A table and not arithmetic, because MODE sits at offset 3 in the middle
 * of the five continuous controls and is deliberately not a target. The
 * four skipped offsets -- MODE, TRIG, POL, SYNC -- are the four that name
 * rather than measure, so this array IS the refusal, written down once
 * where the engine reads it. SYNC is the newest: modulating which
 * subdivision an LFO is locked to would sweep it through 1/8T and 1/16D on
 * the way, which is not a modulation of anything, it is a wrong answer
 * arriving smoothly.
 *
 * Declared here rather than beside MT_LFO_N because it needs the G_LFO_*
 * offsets, which the patchbay's layout puts below the target map. */
static const uint8_t FM1_MTLFO_OFF[MT_LFO_N] = {
    G_LFO_RATE, G_LFO_AMT, G_LFO_PHASE, G_LFO_JIT, G_LFO_ENG, G_LFO_SLEW
};

/* THE ENVELOPE AND VCA SUBS ARE OFFSETS, NOT TABLE INDICES, and these hold
 * it. G_EN_ATK..G_EN_RCRV are 0..6 with the two enums above them, so a
 * target's sub is the G_EN offset unchanged; P_ATTACK..P_RELEASE are five
 * contiguous voice parameters, so a VCA sub is an offset from P_ATTACK.
 * Either arrangement is one insertion away from being false, and the
 * failure would be a matrix row that moves the wrong knob rather than
 * anything that looks like a bug. */
typedef char fm1_mten_subs_are_g_en_offsets[MT_EN_N == G_EN_TRIG ? 1 : -1];
typedef char fm1_mtvca_subs_are_contiguous
    [(P_RELEASE - P_ATTACK + 1) == MT_VCA_N ? 1 : -1];

/* POLARITY belongs to the SOURCE, not to the route. A negative depth in the
 * matrix already inverts a route, so an invert switch here as well would be
 * two controls that multiply -- and -1 x -1 = +1 is a bug report waiting to
 * be filed. What is NOT reachable from the matrix is RANGE: an LFO swinging
 * +-1 and one swinging 0..+1 are different signals, not the same signal
 * routed differently, and every destination should see the same one. */
enum { LFP_BI = 0, LFP_POS, LFP_NEG, LFP_NPOL };
static const char *const FM1_LFOPOL_NAME[LFP_NPOL] = { "BI", "POS", "NEG" };

/* Channel n (0-based) parameter j. The five-per-channel stride is relied on
 * by the engine's SetGlobal and by any UI that walks the patchbay. */
#define G_FX_BASE    G_FX1_TYPE
#define G_FX_STRIDE  25
#define G_FX(n, j)   (G_FX_BASE + (n) * G_FX_STRIDE + (j))
#define G_FX_TYPE    0
#define G_FX_DEST    1
/* SIXTEEN PARAMETER SLOTS, four rows of four on one page.
 *
 * P1 IS MIX FOR EVERY TYPE. It is the control you reach for while
 * listening, so it sits on the first knob of the first row -- the most
 * reachable position on the instrument -- rather than being a special case
 * beside the routing. Every other slot is whatever the TYPE says it is
 * (FM1_FX_PN / FM1_FX_PKIND in fm1_route.h).
 *
 * Sixteen because four rows of four is what the screen shows at once with
 * a box around the one the knobs are driving. A reverb worth the name
 * needs a dozen; WIDTH needs two. The ones a type does not use read
 * `----` and are inert. */
#define G_FX_P1      9
#define G_FX_P(k)    (G_FX_P1 + (k) - 1)
#define FM1_FX_NPARM 16

/* Cable c (0..3) of effect channel n: DEST then GAIN, four times, starting
 * where the single DEST used to be. An effect fans out exactly the way a
 * voice does -- same four cables, same `---` for unplugged -- which is the
 * point of having one routing model instead of two. */
#define G_FX_OUT(n, c, j) (G_FX(n, G_FX_DEST) + (c) * 2 + (j))

/* --- mixer meter ladder ---------------------------------------------------
 *
 * Nine segments, lit from the bottom when Meter() reaches each threshold.
 * The engine ignores this; the firmware's UI draws it.
 *
 * Spacing is roughly logarithmic -- 6 dB per step up to -12, then 3 dB -- so
 * the useful top of the range gets the resolution. A linear ladder puts seven
 * of the nine segments below -18 dB, where nothing worth seeing happens.
 *
 *   segment   1   2   3   4   5    6    7    8    9
 *   dBFS    -36 -30 -24 -18 -12   -9   -6   -3    0
 *   colour  <------- green ------> <----- blue ----->
 *
 * All nine turn RED while Clipping() holds, rather than only the top one: an
 * overload should be readable from across a room, not found by inspecting the
 * last segment.
 */
#define FM1_METER_SEGS   9
#define FM1_METER_GREEN  5      /* segments 1..5 green, 6..9 blue */

static const uint8_t FM1_METER_STEPS[FM1_METER_SEGS] = {
    2, 4, 8, 16, 32, 45, 64, 90, 127
};

/* How a value is shown. The engine ignores this; the firmware's UI uses it. */
enum {
    K_NUM,      /* 0..max as a number */
    K_BIP,      /* bipolar around the centre */
    K_ONOFF,
    K_SHAPE,    /* a Braids shape name */
    K_PCT,
    K_CENTS,    /* cents, one per step, centre at def */
    K_OCT,      /* octave offset, shown signed around the centre */
    K_HZ,       /* a filter corner: the knob is a MIDI note, shown in Hz */
    K_MS,       /* an envelope segment, shown as a time */
    K_RATE,     /* an LFO rate, shown in Hz or as a cycle length */
    K_RATIO,
    K_FTYPE,    /* a filter mode name, FM1_FMODE_NAME in fm1_filter.h */
    K_FXTYPE,   /* an effect name,     FM1_FXNAME   in fm1_rack.h */
    K_DEST,     /* a routing target,  FM1_DESTNAME in fm1_rack.h */
    K_EQMODE,   /* an EQ band mode, FM1_EQ_MODE_NAME in fm1_eq.h */
    K_LFOMODE,  /* an LFO shape, FM1_LFO_MODE_NAME in fm1_lfo.h */
    K_MODSRC,   /* a modulation source, FM1_MODSRC_NAME above */
    K_SLOT,     /* an insert slot type, FM1_SLOT_NAME in fm1_slot.h */
    K_POLES,    /* a filter slope, FM1_FPOLE_NAME in fm1_filter.h */
    K_ENVMODE,  /* an envelope mode, FM1_ENVMODE_NAME in fm1_env.h */
    K_ENTRIG,   /* what starts an envelope or an LFO, FM1_ENTRIG_NAME */
    K_LFOPOL,   /* an LFO's polarity, FM1_LFOPOL_NAME */
    K_SRATE,    /* a CRUSH sample rate, fm1_crush_hz in fm1_crush_table.h */
    K_BITS,     /* a CRUSH word length, 2..16 bits */
    K_DMS,      /* a DELAY time, fm1_fx_delay_q8 in fm1_route.h */
    K_MODTGT,   /* a matrix target: composed by fm1_modtgt_decode above */
    K_MODCRV,   /* a matrix curve, FM1_MODCRV_NAME above */
    K_FXPOLE,   /* the rack's filter slope: fm1_fx_poles() in fm1_route.h */
    K_ROOM,     /* a reverb room, FM1_RVROOM_NAME in fm1_route.h */
    K_RVMS,     /* the reverb's pre-delay / attack, in ms */
    K_DMODE,    /* the delay's tap layout: FM1_DLY_MN in fm1_route.h */
    /* AN ENVELOPE CURVE: linear at the middle, logarithmic below it and
     * exponential above, printed by NAME rather than as a signed number.
     *
     * Deliberately not K_BIP. A bipolar control has to start at its centre
     * detent or it lies about where its zero is (test_bipolar), and these
     * start at the top because these segments have always been exponential
     * -- making them linear by default would requantise the voice of every
     * patch to buy a tidier audit. Naming the direction sidesteps the whole
     * question and is better reading on a curve besides: "EXP 63" says what
     * the segment DOES, where "+63" only says which way the knob went. */
    K_CURVE,
    /* THE REVERB'S DECAY, AS A TIME. fm1_rv_rt60_cs() in fm1_route.h, which
     * needs the CHANNEL'S ROOM as well as the knob -- the four rooms' loop
     * lengths differ by a factor of 2.7 and their RT60s by sixteen. Resolved
     * the way FM1_FX_PN's labels are resolved, from the sibling slot. */
    K_RVSEC,
    /* AN LFO'S SLEW, SHOWN AS THE FRACTION OF THE CYCLE IT RAMPS OVER.
     *
     * Not K_PCT, and the difference is the whole point of the control. K_PCT
     * prints v * 100 / 127 -- the KNOB'S position as a percentage -- and the
     * slew knob is a SQUARE taper, so at 90 it would read "70%" while the
     * engine ramps over 50.2% of the cycle. A number with a unit attached is
     * a promise (see K_CENTS above, which is here for the same reason), and
     * this one would be broken by a factor of 1.4 across most of the travel.
     *
     * ui_slew in firmware/src/ui.c prints it from the SAME expression
     * fm1_lfo_set_slew runs on, so the screen and the ramp cannot disagree.
     * Zero reads STEP rather than "0.000%", because zero is not a small
     * slew -- it is the hard edge, bit-identical to S&H. */
    K_SLEW,
    /* A VOICE'S MIDI CHANNEL: OFF, 1..16, OMNI. FM1_MIDICH_NAME below.
     *
     * A TRUE ENUMERATION, unlike K_ROOM -- eighteen values and eighteen
     * names, one per value, so it needs no banding. OFF at the bottom and
     * OMNI at the top rather than OMNI at 0, because the knob then reads as
     * a line from "nothing" through the channels to "everything". */
    K_MIDICH,
    /* HOW VOICES SHARING A CHANNEL DIVIDE A NOTE. FM1_VMODE_NAME below. */
    K_VMODE,
    /* WHAT A VOICE DOES WITH AN OVERLAPPING NOTE. FM1_NOTEMODE_NAME below. */
    K_NOTEMODE,
    /* WHICH HELD NOTE WINS WHEN ONE IS RELEASED. FM1_PRIO_NAME below. */
    K_PRIO,

    /* THE SYNC SWITCH: FM1_ONOFF_NAME through fm1_fx_sync_on, two bands.
     *
     * IT WAS THE SUBDIVISION ITSELF until 0xEE, which is why the name is
     * K_SYNC and not K_SWITCH -- the kind is on the wire and renaming it
     * buys nothing. The subdivision moved to the TIME knob beside it; see
     * fm1_route.h.
     *
     * APPENDED, AND IT HAS TO BE. THIS ENUM IS ON THE WIRE: a descriptor
     * reply carries the kind as a NUMBER, and tools/fm1_bridge.py and the
     * plugin both hold their own copy of this list to read it back. Adding
     * K_SYNC next to K_DMODE, where it belongs by subject, renumbered
     * every kind after it -- and the bridge's selftest duly reported a
     * reverb DECAY as a CURVE. Nothing in C caught it, because nothing in
     * C is wrong; the break is entirely on the other side of the cable.
     *
     * So this list grows at the END only, however badly a new kind wants
     * to sit beside its relatives. The grouping is the comment's job. */
    K_SYNC,

    /* THE SUBDIVISION THE TIME KNOB SELECTS WHILE SYNC IS ON -- thirteen
     * bands through fm1_sy_from_knob, spelled from FM1_SY_NAME.
     *
     * NO CONTROL IS DECLARED THIS KIND, and none can be. It is a DISPLAY
     * kind: the delay's TIME slot is K_DMS in FM1_FX_PKIND and stays K_DMS,
     * because milliseconds are what it means whenever the switch is off.
     * br_ctrl_kind substitutes this one in the descriptor when that
     * channel is actually synced, the same way and in the same place it
     * already substitutes a slot's name and kind for the loaded TYPE.
     *
     * Which is why it needs no FM1_GDEF row, no smoothing answer that
     * anything consults, and no storage: the byte on the wire is still the
     * same 0..127 TIME byte. Only its spelling changes.
     *
     * Appended, under the rule directly above. */
    K_SYDIV
};

/* The eighteen channel settings, spelled as the panel spells them. Written
 * out rather than generated: a generated "%d" would cost a formatter on a
 * path that has none, and the two ends of the list are words anyway. */
static const char *const FM1_MIDICH_NAME[18] = {
    "OFF",
    "1",  "2",  "3",  "4",  "5",  "6",  "7",  "8",
    "9",  "10", "11", "12", "13", "14", "15", "16",
    "OMNI"
};

enum { VM_UNISON = 0, VM_CYCLE, VM_RANDOM, VM_NMODES };
static const char *const FM1_VMODE_NAME[VM_NMODES] = {
    "UNISON", "CYCLE", "RANDOM"
};

/* RETRIG FIRST, so zero is what the instrument already did and a patch
 * migrated from a format that had never heard of these plays the same. */
enum { NM_RETRIG = 0, NM_LEGATO, NM_SLIDE, NM_NMODES };
static const char *const FM1_NOTEMODE_NAME[NM_NMODES] = {
    "RETRIG", "LEGATO", "SLIDE"
};

enum { NP_LAST = 0, NP_LOW, NP_HIGH, NP_NMODES };
static const char *const FM1_PRIO_NAME[NP_NMODES] = {
    "LAST", "LOW", "HIGH"
};

typedef struct {
    const char *name;   /* 8 characters at most: the screen label */
    uint8_t     max;    /* inclusive */
    uint8_t     def;
    uint8_t     kind;
    uint8_t     cc;     /* a fixed CC, or 0 to take the next from CC_AUTO_BASE */
} fm1_pdef_t;

/* Parameters with cc == 0 are assigned CC_AUTO_BASE, +1, +2 ... in table
 * order. Pinned CCs are the General MIDI conventions so a generic controller
 * and Ableton's own mappings do the expected thing. */
#define CC_AUTO_BASE 20

static const fm1_pdef_t FM1_PDEF[NPARAM] = {
    /*               name       max  def  kind      cc */
    /* SINE TRIANGLE (3), not CSAW (0). Index 0 was never a choice -- it is
     * where Braids' own list happens to start, and CSAW is the harshest and
     * most aliasing-prone oscillator in the set. Now that the device boots
     * to the table defaults and sounds nothing until a note arrives
     * (firmware/src/drone.c), this row IS the instrument's init voice, so
     * it has to be a shape worth landing on.
     *
     * TRIPLE SAW (9) was the obvious candidate -- it is what every cycle
     * figure in docs/ was measured with and what the old boot patch used on
     * every voice -- and it was tried here first. It RAILS: test_mix's "one
     * voice stays below the limiter knee" went to 32767 with error 0,
     * because a TRIPLE shape is three detuned oscillators summed and the
     * default LEVEL of 100 was set for one. An init patch that clips is
     * precisely the thing this change exists to stop.
     *
     * So the neutral voice is the gentlest single oscillator in the list: a
     * sine-to-triangle morph with TIMBRE at its centre, no aliasing, modest
     * level, and an obvious thing to shape away from.
     *
     * Changes no stored byte's meaning: no PATCH_MAGIC bump.
     *
     * The max moved 47 -> 48 when Plaits' STRING was appended as shape 48.
     * That is not a format change either, and for a stronger reason: it
     * WIDENS the range, so every value an old patch can hold still means what
     * it meant. dsp/tests/test_pages.c asserts this stays FM1_NSHAPES - 1. */
    [P_SHAPE]      = {"SHAPE",   48,   3, K_SHAPE,   0},
    [P_TIMBRE]     = {"TIMBRE", 127,  64, K_NUM,     0},
    [P_COLOR]      = {"COLOR",  127,  64, K_NUM,     0},
    /* 64 = centre = no modulation, as an attenuverter's detent. FM defaults
     * a little open so the instrument breathes out of the box; MOD defaults
     * closed because on the TRIPLE_*, FM and wavetable shapes TIMBRE is a
     * quantised table and modulating it steps rather than glides. */
    /* 64, the centre. It was 80, which on a BIPOLAR control means the knob
     * comes up reading +16 and its detent is not where it starts -- the same
     * audit that found the comb's missing half flagged this. The boot patch
     * sets FM per voice anyway, so the musical opening position is
     * unaffected; this is only what the parameter means with nothing
     * loaded. */
    [P_FM]         = {"FM",     127,  64, K_BIP,     0},
    [P_MOD]        = {"MOD",    127,  64, K_BIP,     0},
    /* A RATE, shown in hertz, on the LFO's scale -- the two are the same
     * kind of thing and used to disagree about how to say so. The default
     * is ~0.06 Hz: one wander every fifteen seconds or so, which is what
     * makes a drone sound alive rather than detuned. */
    [P_DRIFT_RATE] = {"DRIFT RATE",127,  20, K_RATE,    0},
    /* OCTAVE is an OFFSET, so it is shown as one. As a plain 0..8 the centre
     * read "OCTAVE 004", which says nothing about being centred and makes
     * "down one" look like a move to 3 rather than to -1. */
    [P_OCTAVE]     = {"OCTAVE",   8,   4, K_OCT,     0},
    /* DETUNE counts CENTS, one per click, which is why max is 100 and not
     * 127. It used to be 0..127 displayed as -64..+63 and called cents while
     * the engine gave it +-50 -- so the number was 28% larger than the
     * detuning, and a click was 0.78 of the unit printed on the screen. */
    [P_DETUNE]     = {"DETUNE", 100,  50, K_CENTS,   0},
    /* A TIME, NOT A RATE, AND THE KIND SAYS SO. It was K_NUM -- a bare 0..127
     * over a constant-rate slew, where an octave took eight times as long as
     * a semitone and the knob could not say how long anything would take.
     * K_MS with the HOLD context is a plain duration: the glide takes exactly
     * this long whatever the interval, and the panel reads it in ms.
     *
     * Safe to redefine because it was MEASURED safe: all four patches in the
     * owner's library hold GLIDE = 0 on all three voices, so no stored sound
     * changes. The day that is not true, this needs a migration arm. */
    [P_GLIDE]      = {"GLIDE",  127,   0, K_MS,      0},
    /* Both filters default to OFF, which is a true bypass. A patch that wants
     * the old comb character sets F1 TYPE to COMB explicitly -- the previous
     * default was a comb at mix 0, which was the same silence reached by a
     * more expensive route. CUT is centred because its meaning is per mode:
     * absolute cutoff for LP/BP/HP, a semitone offset for RESO, a delay ratio
     * for COMB, and 64 is the neutral reading of all three. */
    /* max is F_NMODES-1 and def is F_OFF, written as literals so this header
     * stays free of fm1_filter.h -- which would drag braids::Svf in and make
     * it C++ only. fm1_drone.cc static_asserts that they still agree. */
    [P_F1_TYPE]    = {"F1 TYPE",  4,   0, K_FTYPE,   0},
    [P_F1_CUT]     = {"F1 CUT", 127,  64, K_HZ,      74},  /* GM brightness */
    [P_F1_RES]     = {"F1 RES", 127,   0, K_NUM,     71},  /* GM harmonic content */
    [P_F1_MIX]     = {"F1 MIX", 127, 127, K_PCT,     0},
    [P_F2_TYPE]    = {"F2 TYPE",  4,   0, K_FTYPE,   0},
    [P_F2_CUT]     = {"F2 CUT", 127,  64, K_HZ,      0},
    [P_F2_RES]     = {"F2 RES", 127,   0, K_NUM,     0},
    [P_F2_MIX]     = {"F2 MIX", 127, 127, K_PCT,     0},
    /* Three EQ bands. GAIN is centred (flat); MODE 0 is shelf/peak and 1 is
     * the pass or notch. Defaults put the bands at roughly 65 Hz, 523 Hz and
     * 2 kHz -- low, mid, air -- so the page is useful before anything is
     * moved. */
    [P_EQ1_MODE]  = {"EQ1 MODE",  1,   0, K_EQMODE,  0},
    [P_EQ1_FRQ]   = {"EQ1 FREQ",127,  36, K_HZ,      0},
    [P_EQ1_GAIN]  = {"EQ1 GAIN",127,  64, K_BIP,     0},
    [P_EQ1_RES]   = {"EQ1 RES",127,  40, K_NUM,     0},
    [P_EQ1_MIX]   = {"EQ1 MIX",127, 127, K_PCT,     0},
    [P_EQ2_MODE]  = {"EQ2 MODE",  1,   0, K_EQMODE,  0},
    [P_EQ2_FRQ]   = {"EQ2 FREQ",127,  72, K_HZ,      0},
    [P_EQ2_GAIN]  = {"EQ2 GAIN",127,  64, K_BIP,     0},
    [P_EQ2_RES]   = {"EQ2 RES",127,  40, K_NUM,     0},
    [P_EQ2_MIX]   = {"EQ2 MIX",127, 127, K_PCT,     0},
    [P_EQ3_MODE]  = {"EQ3 MODE",  1,   0, K_EQMODE,  0},
    [P_EQ3_FRQ]   = {"EQ3 FREQ",127,  96, K_HZ,      0},
    [P_EQ3_GAIN]  = {"EQ3 GAIN",127,  64, K_BIP,     0},
    [P_EQ3_RES]   = {"EQ3 RES",127,  40, K_NUM,     0},
    [P_EQ3_MIX]   = {"EQ3 MIX",127, 127, K_PCT,     0},
    [P_DRIVE]      = {"DRIVE",  127,   0, K_NUM,     0},
    /* Defaults are an organ: quick attack, no hold, full sustain, short
     * release. An instrument you switch on should make a sound when you
     * press a key, not fade in politely -- and SUSTAIN at full means DECAY
     * does nothing until you ask it to, so the envelope starts out of the
     * way. */
    [P_ATTACK]     = {"ATTACK", 127,   8, K_MS,      0},
    [P_HOLD]       = {"HOLD",   127,   0, K_MS,      0},
    [P_DECAY]      = {"DECAY",  127,  40, K_MS,      0},
    [P_SUSTAIN]    = {"SUSTAIN",127, 127, K_NUM,     0},
    [P_RELEASE]    = {"RELEASE",127,  20, K_MS,      0},
    [P_LEVEL]      = {"LEVEL",  127, 100, K_NUM,     7},   /* GM volume */
    [P_PAN]        = {"PAN",    127,  64, K_BIP,    10},   /* GM pan */
    [P_MONO]       = {"MONO",     1,   0, K_ONOFF,   0},
    /* Defaults straight to OUT: a new voice is audible. Having to patch a
     * cable before anything is heard is correct for a modular and wrong for
     * an instrument you just switched on. max is DEST_NDEST-1 as a literal,
     * checked against the enum in fm1_drone.cc. */
    /* The knob row shows the LAST WORD of a name (fm1_label_fit), so these
     * read as TO and SEND beside the voice's own LEVEL and PAN. They were
     * OUTn LVL, which abbreviated to "LVL" and sat next to "LEVEL" meaning
     * something else entirely -- how much goes down this cable, against how
     * loud the voice is. A send is an amount; the voice has the level. */
    [P_DEST]       = {"OUT1 TO",  9,   9, K_DEST,    0},
    [P_OUT1_GAIN]  = {"OUT1 SEND",127, 127, K_PCT,     0},
    /* The other three start unplugged: a voice that suddenly came out of
     * four places on boot would be a surprise, not a feature. */
    [P_OUT2_DEST]  = {"OUT2 TO",  9,   0, K_DEST,    0},
    [P_OUT2_GAIN]  = {"OUT2 SEND",127, 127, K_PCT,     0},
    [P_OUT3_DEST]  = {"OUT3 TO",  9,   0, K_DEST,    0},
    [P_OUT3_GAIN]  = {"OUT3 SEND",127, 127, K_PCT,     0},
    [P_OUT4_DEST]  = {"OUT4 TO",  9,   0, K_DEST,    0},
    [P_OUT4_GAIN]  = {"OUT4 SEND",127, 127, K_PCT,     0},

    /* The per-voice modulation block used to sit here. It is in the GLOBAL
     * table now, as thirty-two addressable slots -- see G_MD1_SRC.
     *
     * Worth recording what was wrong with it beyond the shape: every SRC
     * entry here declared max 5, which was right when the sources ended at
     * DRIFT and silently wrong from the moment VCA and the four modulation
     * envelopes were added. Five of the eleven sources existed, were named,
     * were implemented in ModOf -- and could not be selected on any page.
     * Nobody noticed because a maximum is not a thing you look at. */

    /* 12 dB is the default because it is what the filter was before the
     * knob existed -- no patch changes character by gaining a control. */
    [P_F1_POLE]    = {"F1 SLOPE",   2,   1, K_POLES,   0},
    [P_F2_POLE]    = {"F2 SLOPE",   2,   1, K_POLES,   0},

    /* Both slots start OFF, which is a true bypass rather than a wet/dry at
     * zero -- the same silence, reached without the arithmetic. P1 centres
     * because it is a tune or an offset on half the types. */
    [P_SL1_TYPE]   = {"SL1 TYPE",  4,   0, K_SLOT,    0},
    [P_SL1_P1]     = {"SL1 P1", 127,  64, K_NUM,     0},
    [P_SL1_P2]     = {"SL1 P2", 127,  64, K_NUM,     0},
    [P_SL1_MIX]    = {"SL1 MIX",127, 127, K_PCT,     0},
    [P_SL2_TYPE]   = {"SL2 TYPE",  4,   0, K_SLOT,    0},
    [P_SL2_P1]     = {"SL2 P1", 127,  64, K_NUM,     0},
    [P_SL2_P2]     = {"SL2 P2", 127,  64, K_NUM,     0},
    [P_SL2_MIX]    = {"SL2 MIX",127, 127, K_PCT,     0},

    /* Last, because P_ENV_MODE is last in the enum and C++ requires
     * designated initialisers in declaration order -- putting this row
     * beside its family read better and would not compile. DRONE is the
     * default: a note latches and MUTE is what reaches RELEASE, which is the
     * instrument this is. ANALOG and DIGITAL hand the key release back. */
    [P_ENV_MODE]   = {"ENV MODE", 2,   0, K_ENVMODE, 0},
    /* 127 is linear, as the modulation envelopes have it: a default that
     * changes nothing about an existing patch. */
    /* K_BIP, not K_PCT: the centre of the knob is the STRAIGHT LINE, below
     * it bends logarithmic and above it exponential. K_BIP is what puts the
     * detent at 64 and prints the sign, so the one control whose whole output
     * is a shape reads as the two-way control it now is. The default stays at
     * the top -- fully exponential, which is what these segments always
     * were. */
    [P_ENV_ACRV]   = {"A CURVE",127, 127, K_CURVE,     0},
    [P_ENV_RCRV]   = {"R CURVE",127, 127, K_CURVE,     0},
    /* STRUCT defaults to 32, and that number is not a rounded middle: it is
     * 32/127 = 0.2520, which lands inside String::ProcessInternal's DEAD
     * ZONE of 0.24..0.26 where neither non-linearity branch runs. So the
     * default is the plain Karplus-Strong string -- the same sound shape 48
     * shipped with as a compile-time constant, and the cheapest point in
     * the range, since the dispersion branch adds an all-pass read and a
     * filtered noise source per sample.
     *
     * A plain 0..127 knob rather than K_BIP, because structure is not an
     * attenuverter: below the dead zone it curves the bridge and above it
     * disperses, which are two different effects rather than two signs of
     * one. The screen says STRUCT and the player hears where the middle is. */
    [P_STRUCT]     = {"STRUCT",  127,  32, K_NUM,      0},
    /* 64 is LIN, which is what the constant-rate slew this replaces did
     * between two notes -- so a migrated patch keeps the shape it had. */
    [P_GLIDE_CRV]  = {"GLIDE CRV",127, 64, K_CURVE,    0},
};

static const fm1_pdef_t FM1_GDEF[NGPARAM] = {
    [G_MASTER]     = {"MASTER", 127, 100, K_NUM,     7},
    [G_SPREAD]     = {"SPREAD", 127,   0, K_NUM,     0},
    /* Bipolar: 64 is no delay, and either side can be the early one. A
     * one-directional widener always pushes the image the same way, so
     * using it on two voices stacks them in the same place instead of
     * opening them apart. */
    [G_HAAS]       = {"HAAS",   127,  64, K_BIP,     0},

    /* Effect channels. max for TYPE is FX_NTYPES-1 and for OUT is
     * DEST_NDEST-1, written as literals so this header stays free of
     * fm1_rack.h; fm1_drone.cc static_asserts both. Every channel starts
     * unplugged (DEST OFF), so a patch opts into the FX rather than having
     * to switch them off. */
    [G_FX1_TYPE]   = {"FX1 TYPE",  9,   0, K_FXTYPE,  0},
    [G_FX1_DEST]   = {"FX1 O1 TO",  9,   0, K_DEST,    0},
    [G_FX1_O1GAIN] = {"FX1 O1 SEND",127, 127, K_PCT,     0},
    [G_FX1_O2DEST] = {"FX1 O2 TO",  9,   0, K_DEST,    0},
    [G_FX1_O2GAIN] = {"FX1 O2 SEND",127, 127, K_PCT,     0},
    [G_FX1_O3DEST] = {"FX1 O3 TO",  9,   0, K_DEST,    0},
    [G_FX1_O3GAIN] = {"FX1 O3 SEND",127, 127, K_PCT,     0},
    [G_FX1_O4DEST] = {"FX1 O4 TO",  9,   0, K_DEST,    0},
    [G_FX1_O4GAIN] = {"FX1 O4 SEND",127, 127, K_PCT,     0},
    [G_FX1_P1]     = {"FX1 MIX", 127, 127, K_PCT,     0},
    [G_FX1_P2]     = {"FX1 P2", 127,  64, K_NUM,     0},
    [G_FX1_P3]     = {"FX1 P3", 127,  64, K_NUM,     0},
    [G_FX1_P4]     = {"FX1 P4", 127,  64, K_NUM,     0},
    [G_FX1_P5]     = {"FX1 P5", 127,  64, K_NUM,     0},
    [G_FX1_P6]     = {"FX1 P6", 127,  64, K_NUM,     0},
    /* SLOTS 7 AND 8 DEFAULT TO ZERO, not to 64 like the rest.
     *
     * They are the reverb's PREDELAY and ATTACK. Every other slot's
     * mid-scale default is a reasonable place to find a control, but a
     * reverb that arrives with a third of a second of pre-delay and a soft
     * attack nobody asked for is not a reverb anyone would call untouched.
     * Zero is the neutral value for both, and the slots are unused by the
     * other nine effect types, so zero costs nothing there. */
    [G_FX1_P7]     = {"FX1 P7", 127,   0, K_NUM,     0},
    [G_FX1_P8]     = {"FX1 P8", 127,   0, K_NUM,     0},
    [G_FX1_P9]     = {"FX1 P9", 127,  64, K_NUM,     0},
    [G_FX1_P10]     = {"FX1 P10", 127,  64, K_NUM,     0},
    [G_FX1_P11]     = {"FX1 P11", 127,  64, K_NUM,     0},
    [G_FX1_P12]     = {"FX1 P12", 127,  64, K_NUM,     0},
    [G_FX1_P13]     = {"FX1 P13", 127,  64, K_NUM,     0},
    [G_FX1_P14]     = {"FX1 P14", 127,  64, K_NUM,     0},
    [G_FX1_P15]     = {"FX1 P15", 127,  64, K_NUM,     0},
    [G_FX1_P16]     = {"FX1 P16", 127,  64, K_NUM,     0},
    [G_FX2_TYPE]   = {"FX2 TYPE",  9,   0, K_FXTYPE,  0},
    [G_FX2_DEST]   = {"FX2 O1 TO",  9,   0, K_DEST,    0},
    [G_FX2_O1GAIN] = {"FX2 O1 SEND",127, 127, K_PCT,     0},
    [G_FX2_O2DEST] = {"FX2 O2 TO",  9,   0, K_DEST,    0},
    [G_FX2_O2GAIN] = {"FX2 O2 SEND",127, 127, K_PCT,     0},
    [G_FX2_O3DEST] = {"FX2 O3 TO",  9,   0, K_DEST,    0},
    [G_FX2_O3GAIN] = {"FX2 O3 SEND",127, 127, K_PCT,     0},
    [G_FX2_O4DEST] = {"FX2 O4 TO",  9,   0, K_DEST,    0},
    [G_FX2_O4GAIN] = {"FX2 O4 SEND",127, 127, K_PCT,     0},
    [G_FX2_P1]     = {"FX2 MIX", 127, 127, K_PCT,     0},
    [G_FX2_P2]     = {"FX2 P2", 127,  64, K_NUM,     0},
    [G_FX2_P3]     = {"FX2 P3", 127,  64, K_NUM,     0},
    [G_FX2_P4]     = {"FX2 P4", 127,  64, K_NUM,     0},
    [G_FX2_P5]     = {"FX2 P5", 127,  64, K_NUM,     0},
    [G_FX2_P6]     = {"FX2 P6", 127,  64, K_NUM,     0},
    [G_FX2_P7]     = {"FX2 P7", 127,   0, K_NUM,     0},   /* see FX1 P7 */
    [G_FX2_P8]     = {"FX2 P8", 127,   0, K_NUM,     0},
    [G_FX2_P9]     = {"FX2 P9", 127,  64, K_NUM,     0},
    [G_FX2_P10]     = {"FX2 P10", 127,  64, K_NUM,     0},
    [G_FX2_P11]     = {"FX2 P11", 127,  64, K_NUM,     0},
    [G_FX2_P12]     = {"FX2 P12", 127,  64, K_NUM,     0},
    [G_FX2_P13]     = {"FX2 P13", 127,  64, K_NUM,     0},
    [G_FX2_P14]     = {"FX2 P14", 127,  64, K_NUM,     0},
    [G_FX2_P15]     = {"FX2 P15", 127,  64, K_NUM,     0},
    [G_FX2_P16]     = {"FX2 P16", 127,  64, K_NUM,     0},
    [G_FX3_TYPE]   = {"FX3 TYPE",  9,   0, K_FXTYPE,  0},
    [G_FX3_DEST]   = {"FX3 O1 TO",  9,   0, K_DEST,    0},
    [G_FX3_O1GAIN] = {"FX3 O1 SEND",127, 127, K_PCT,     0},
    [G_FX3_O2DEST] = {"FX3 O2 TO",  9,   0, K_DEST,    0},
    [G_FX3_O2GAIN] = {"FX3 O2 SEND",127, 127, K_PCT,     0},
    [G_FX3_O3DEST] = {"FX3 O3 TO",  9,   0, K_DEST,    0},
    [G_FX3_O3GAIN] = {"FX3 O3 SEND",127, 127, K_PCT,     0},
    [G_FX3_O4DEST] = {"FX3 O4 TO",  9,   0, K_DEST,    0},
    [G_FX3_O4GAIN] = {"FX3 O4 SEND",127, 127, K_PCT,     0},
    [G_FX3_P1]     = {"FX3 MIX", 127, 127, K_PCT,     0},
    [G_FX3_P2]     = {"FX3 P2", 127,  64, K_NUM,     0},
    [G_FX3_P3]     = {"FX3 P3", 127,  64, K_NUM,     0},
    [G_FX3_P4]     = {"FX3 P4", 127,  64, K_NUM,     0},
    [G_FX3_P5]     = {"FX3 P5", 127,  64, K_NUM,     0},
    [G_FX3_P6]     = {"FX3 P6", 127,  64, K_NUM,     0},
    [G_FX3_P7]     = {"FX3 P7", 127,   0, K_NUM,     0},   /* see FX1 P7 */
    [G_FX3_P8]     = {"FX3 P8", 127,   0, K_NUM,     0},
    [G_FX3_P9]     = {"FX3 P9", 127,  64, K_NUM,     0},
    [G_FX3_P10]     = {"FX3 P10", 127,  64, K_NUM,     0},
    [G_FX3_P11]     = {"FX3 P11", 127,  64, K_NUM,     0},
    [G_FX3_P12]     = {"FX3 P12", 127,  64, K_NUM,     0},
    [G_FX3_P13]     = {"FX3 P13", 127,  64, K_NUM,     0},
    [G_FX3_P14]     = {"FX3 P14", 127,  64, K_NUM,     0},
    [G_FX3_P15]     = {"FX3 P15", 127,  64, K_NUM,     0},
    [G_FX3_P16]     = {"FX3 P16", 127,  64, K_NUM,     0},
    [G_FX4_TYPE]   = {"FX4 TYPE",  9,   0, K_FXTYPE,  0},
    [G_FX4_DEST]   = {"FX4 O1 TO",  9,   0, K_DEST,    0},
    [G_FX4_O1GAIN] = {"FX4 O1 SEND",127, 127, K_PCT,     0},
    [G_FX4_O2DEST] = {"FX4 O2 TO",  9,   0, K_DEST,    0},
    [G_FX4_O2GAIN] = {"FX4 O2 SEND",127, 127, K_PCT,     0},
    [G_FX4_O3DEST] = {"FX4 O3 TO",  9,   0, K_DEST,    0},
    [G_FX4_O3GAIN] = {"FX4 O3 SEND",127, 127, K_PCT,     0},
    [G_FX4_O4DEST] = {"FX4 O4 TO",  9,   0, K_DEST,    0},
    [G_FX4_O4GAIN] = {"FX4 O4 SEND",127, 127, K_PCT,     0},
    [G_FX4_P1]     = {"FX4 MIX", 127, 127, K_PCT,     0},
    [G_FX4_P2]     = {"FX4 P2", 127,  64, K_NUM,     0},
    [G_FX4_P3]     = {"FX4 P3", 127,  64, K_NUM,     0},
    [G_FX4_P4]     = {"FX4 P4", 127,  64, K_NUM,     0},
    [G_FX4_P5]     = {"FX4 P5", 127,  64, K_NUM,     0},
    [G_FX4_P6]     = {"FX4 P6", 127,  64, K_NUM,     0},
    [G_FX4_P7]     = {"FX4 P7", 127,   0, K_NUM,     0},   /* see FX1 P7 */
    [G_FX4_P8]     = {"FX4 P8", 127,   0, K_NUM,     0},
    [G_FX4_P9]     = {"FX4 P9", 127,  64, K_NUM,     0},
    [G_FX4_P10]     = {"FX4 P10", 127,  64, K_NUM,     0},
    [G_FX4_P11]     = {"FX4 P11", 127,  64, K_NUM,     0},
    [G_FX4_P12]     = {"FX4 P12", 127,  64, K_NUM,     0},
    [G_FX4_P13]     = {"FX4 P13", 127,  64, K_NUM,     0},
    [G_FX4_P14]     = {"FX4 P14", 127,  64, K_NUM,     0},
    [G_FX4_P15]     = {"FX4 P15", 127,  64, K_NUM,     0},
    [G_FX4_P16]     = {"FX4 P16", 127,  64, K_NUM,     0},

    /* AMOUNT defaults to 0: an LFO that is running but reaching nothing is
     * the right state to switch on in. RATE defaults slow -- 24 of 127 on an
     * exponential 0.01..20 Hz scale is 0.042 Hz, a 23.8 second cycle, which
     * is what this instrument is for.
     *
     * That line used to say "about 0.1 Hz, a ten-second cycle". It was wrong
     * by a factor of two and nobody could tell, because the screen showed
     * `024`. The first thing the new readout did was contradict it -- which
     * is the argument for units in one sentence. PHASE spreads the four apart so
     * that two of them assigned to the same destination do not simply sum
     * into one deeper modulation. */
    [G_LFO1_RATE]  = {"LFO1 RATE",127,  24, K_RATE,    0},
    [G_LFO1_AMT]   = {"LFO1 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO1_PHASE] = {"LFO1 PHASE",127,   0, K_NUM,     0},
    [G_LFO1_MODE]  = {"LFO1 MODE",  6,   0, K_LFOMODE, 0},
    [G_LFO1_JIT]   = {"LFO1 JITTER",127,  0, K_PCT,     0},
    [G_LFO1_ENG]   = {"LFO1 ENERGY",127,127, K_PCT,     0},
    [G_LFO1_TRIG]  = {"LFO1 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO1_POL]   = {"LFO1 POL",     2,   0, K_LFOPOL,  0},
    /* SLEW DEFAULTS TO FULL, and that is the compatibility decision as well
     * as the musical one: 127 is a ramp across the whole cycle, which is
     * exactly what LFO_SMOOTH has always done. So every LFO already set to
     * SMOOTH -- including LFO3's factory default -- sounds the same with
     * this control in the table as it did without it, and the converter can
     * stamp the default into an old patch and change nothing. */
    [G_LFO1_SLEW]  = {"LFO1 SLEW",127, 127, K_SLEW,    0},
    /* SYNC: A SWITCH. Whether this LFO follows the clock at all. DEFAULT
     * 0 = OFF, which is the compatibility decision -- an LFO that has
     * never heard of this control runs at RATE exactly as it always did.
     *
     * WHICH SUBDIVISION IS THE RATE KNOB'S JOB, as of 0xEE. SYNC held the
     * division until 0xED and RATE was dead while it was on; now the pair
     * splits the way a delay's TIME and SYNC do (fm1_route.h), so RATE is
     * live in both modes and the panel prints a note value instead of a
     * frequency while this is on. The two readings come off the same byte,
     * so turning SYNC back off restores the exact rate that was there.
     *
     * STILL 0..127 AND NOT max 1. A two-member band is display
     * information; narrowing the range would move every automation lane
     * bound to it. fm1_enum.h publishes OFF/ON so a host draws a switch. */
    [G_LFO1_SYNC]  = {"LFO1 SYNC",127,   0, K_SYNC,    0},
    [G_LFO2_RATE]  = {"LFO2 RATE",127,  30, K_RATE,    0},
    [G_LFO2_AMT]   = {"LFO2 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO2_PHASE] = {"LFO2 PHASE",127,  32, K_NUM,     0},
    [G_LFO2_MODE]  = {"LFO2 MODE",  6,   0, K_LFOMODE, 0},
    [G_LFO2_JIT]   = {"LFO2 JITTER",127,  0, K_PCT,     0},
    [G_LFO2_ENG]   = {"LFO2 ENERGY",127,127, K_PCT,     0},
    [G_LFO2_TRIG]  = {"LFO2 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO2_POL]   = {"LFO2 POL",     2,   0, K_LFOPOL,  0},
    [G_LFO2_SLEW]  = {"LFO2 SLEW",127, 127, K_SLEW,    0},
    [G_LFO2_SYNC]  = {"LFO2 SYNC",127,   0, K_SYNC,    0},
    [G_LFO3_RATE]  = {"LFO3 RATE",127,  18, K_RATE,    0},
    [G_LFO3_AMT]   = {"LFO3 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO3_PHASE] = {"LFO3 PHASE",127,  64, K_NUM,     0},
    [G_LFO3_MODE]  = {"LFO3 MODE",  6,   6, K_LFOMODE, 0},   /* SMOOTH */
    [G_LFO3_JIT]   = {"LFO3 JITTER",127,  0, K_PCT,     0},
    [G_LFO3_ENG]   = {"LFO3 ENERGY",127,127, K_PCT,     0},
    [G_LFO3_TRIG]  = {"LFO3 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO3_POL]   = {"LFO3 POL",     2,   0, K_LFOPOL,  0},
    [G_LFO3_SLEW]  = {"LFO3 SLEW",127, 127, K_SLEW,    0},
    [G_LFO3_SYNC]  = {"LFO3 SYNC",127,   0, K_SYNC,    0},
    [G_LFO4_RATE]  = {"LFO4 RATE",127,  36, K_RATE,    0},
    [G_LFO4_AMT]   = {"LFO4 AMOUNT",127,   0, K_NUM,     0},
    [G_LFO4_PHASE] = {"LFO4 PHASE",127,  96, K_NUM,     0},
    [G_LFO4_MODE]  = {"LFO4 MODE",  6,   0, K_LFOMODE, 0},
    [G_LFO4_JIT]   = {"LFO4 JITTER",127,  0, K_PCT,     0},
    [G_LFO4_ENG]   = {"LFO4 ENERGY",127,127, K_PCT,     0},
    [G_LFO4_TRIG]  = {"LFO4 TRIG",    3,   0, K_ENTRIG,  0},
    [G_LFO4_POL]   = {"LFO4 POL",     2,   0, K_LFOPOL,  0},
    [G_LFO4_SLEW]  = {"LFO4 SLEW",127, 127, K_SLEW,    0},
    [G_LFO4_SYNC]  = {"LFO4 SYNC",127,   0, K_SYNC,    0},

    /* Last, because the mix buses are last in the enum and C++ wants
     * designated initialisers in declaration order. */
    [G_EN1_ATK]  = {"EN1 ATT",127,  8, K_MS,      0},
    [G_EN1_HOLD] = {"EN1 HOLD", 127,   0, K_MS,      0},
    [G_EN1_DEC]  = {"EN1 DEC",127,  40, K_MS,      0},
    [G_EN1_SUS]  = {"EN1 SUS",127,127, K_NUM,    0},
    [G_EN1_REL]  = {"EN1 REL",127, 20, K_MS,     0},
    [G_EN1_ACRV] = {"EN1 ACURV",127,127, K_CURVE,    0},
    [G_EN1_RCRV] = {"EN1 RCURV",127,127, K_CURVE,    0},
    [G_EN1_TRIG] = {"EN1 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN1_LOOP] = {"EN1 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN1_POL]  = {"EN1 POL",  LFP_NPOL - 1, LFP_POS, K_LFOPOL, 0},
    [G_EN2_ATK]  = {"EN2 ATT",127,  8, K_MS,      0},
    [G_EN2_HOLD] = {"EN2 HOLD", 127,   0, K_MS,      0},
    [G_EN2_DEC]  = {"EN2 DEC",127,  40, K_MS,      0},
    [G_EN2_SUS]  = {"EN2 SUS",127,127, K_NUM,    0},
    [G_EN2_REL]  = {"EN2 REL",127, 20, K_MS,     0},
    [G_EN2_ACRV] = {"EN2 ACURV",127,127, K_CURVE,    0},
    [G_EN2_RCRV] = {"EN2 RCURV",127,127, K_CURVE,    0},
    [G_EN2_TRIG] = {"EN2 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN2_LOOP] = {"EN2 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN2_POL]  = {"EN2 POL",  LFP_NPOL - 1, LFP_POS, K_LFOPOL, 0},
    [G_EN3_ATK]  = {"EN3 ATT",127,  8, K_MS,      0},
    [G_EN3_HOLD] = {"EN3 HOLD", 127,   0, K_MS,      0},
    [G_EN3_DEC]  = {"EN3 DEC",127,  40, K_MS,      0},
    [G_EN3_SUS]  = {"EN3 SUS",127,127, K_NUM,    0},
    [G_EN3_REL]  = {"EN3 REL",127, 20, K_MS,     0},
    [G_EN3_ACRV] = {"EN3 ACURV",127,127, K_CURVE,    0},
    [G_EN3_RCRV] = {"EN3 RCURV",127,127, K_CURVE,    0},
    [G_EN3_TRIG] = {"EN3 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN3_LOOP] = {"EN3 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN3_POL]  = {"EN3 POL",  LFP_NPOL - 1, LFP_POS, K_LFOPOL, 0},
    [G_EN4_ATK]  = {"EN4 ATT",127,  8, K_MS,      0},
    [G_EN4_HOLD] = {"EN4 HOLD", 127,   0, K_MS,      0},
    [G_EN4_DEC]  = {"EN4 DEC",127,  40, K_MS,      0},
    [G_EN4_SUS]  = {"EN4 SUS",127,127, K_NUM,    0},
    [G_EN4_REL]  = {"EN4 REL",127, 20, K_MS,     0},
    [G_EN4_ACRV] = {"EN4 ACURV",127,127, K_CURVE,    0},
    [G_EN4_RCRV] = {"EN4 RCURV",127,127, K_CURVE,    0},
    [G_EN4_TRIG] = {"EN4 TRIG",    3,  0, K_ENTRIG,  0},
    [G_EN4_LOOP] = {"EN4 LOOP",    1,  0, K_ONOFF,   0},
    [G_EN4_POL]  = {"EN4 POL",  LFP_NPOL - 1, LFP_POS, K_LFOPOL, 0},
    [G_MIX1_LEVEL] = {"MIX1 LVL",127, 100, K_NUM,     0},
    [G_MIX1_PAN]   = {"MIX1 PAN",127,  64, K_BIP,     0},
    [G_MIX2_LEVEL] = {"MIX2 LVL",127, 100, K_NUM,     0},
    [G_MIX2_PAN]   = {"MIX2 PAN",127,  64, K_BIP,     0},
    [G_MIX3_LEVEL] = {"MIX3 LVL",127, 100, K_NUM,     0},
    [G_MIX3_PAN]   = {"MIX3 PAN",127,  64, K_BIP,     0},
    [G_MIX4_LEVEL] = {"MIX4 LVL",127, 100, K_NUM,     0},
    [G_MIX4_PAN]   = {"MIX4 PAN",127,  64, K_BIP,     0},

    /* The matrix: thirty-two identical rows, written once as a macro.
     *
     * Hand-writing a hundred and twenty-eight lines that differ only by an
     * index is exactly the drift this table exists to prevent -- the bug
     * above, five unreachable sources, is what a stale literal in a table
     * looks like. The macro cannot disagree with itself.
     *
     * The NAME is the field, not the slot: every row shows "SOURCE",
     * "TARGET", "CURVE", "AMOUNT", and WHICH row you are on is the ALGORITHM
     * encoder's job and is already on screen in the table beside it. A name
     * of "SLOT 17 SOURCE" would spend eight characters restating the cursor.
     *
     * No CC on any of them. The global auto-assignment ran out of CC space
     * at about a hundred and ten parameters long before this block existed,
     * so these take no numbers from anything -- and a matrix ROUTING is not
     * a thing a controller automates anyway. The AMOUNT would be worth a CC;
     * if that is ever wanted it is a pinned number, not thirty-two of them. */
#define FM1_MDROW(n)                                                   \
    [G_MD(n, G_MD_SRC)] = {"SOURCE", MD_SRC_COUNT - 1, MD_SRC_NONE,    \
                           K_MODSRC, 0},                               \
    [G_MD(n, G_MD_TGT)] = {"TARGET", MT_NTARGET - 1,   MT_NONE,        \
                           K_MODTGT, 0},                               \
    [G_MD(n, G_MD_CRV)] = {"CURVE",  MC_NCURVE - 1,    MC_LIN,         \
                           K_MODCRV, 0},                               \
    [G_MD(n, G_MD_AMT)] = {"AMOUNT", 127,              64, K_BIP, 0},

    FM1_MDROW(0)  FM1_MDROW(1)  FM1_MDROW(2)  FM1_MDROW(3)
    FM1_MDROW(4)  FM1_MDROW(5)  FM1_MDROW(6)  FM1_MDROW(7)
    FM1_MDROW(8)  FM1_MDROW(9)  FM1_MDROW(10) FM1_MDROW(11)
    FM1_MDROW(12) FM1_MDROW(13) FM1_MDROW(14) FM1_MDROW(15)
    FM1_MDROW(16) FM1_MDROW(17) FM1_MDROW(18) FM1_MDROW(19)
    FM1_MDROW(20) FM1_MDROW(21) FM1_MDROW(22) FM1_MDROW(23)
    FM1_MDROW(24) FM1_MDROW(25) FM1_MDROW(26) FM1_MDROW(27)
    FM1_MDROW(28) FM1_MDROW(29) FM1_MDROW(30) FM1_MDROW(31)
#undef FM1_MDROW

    /* Default 0 -- unity, no boost. The one default this parameter is
     * allowed to have: every patch ever saved carries a zero in this byte
     * when the format grows, so the instrument sounds EXACTLY as it did
     * until somebody turns this up on purpose.
     *
     * K_NUM, not a dB kind: the only formatter is in firmware/src/ui.c and
     * adding a kind there is a separate change. 0..127 beside MASTER's
     * 0..127 is at least consistent.
     *
     * No CC. The global auto-assignment is full (see the matrix block
     * above); this is reachable over SysEx through the FM-Bridge, which is
     * how a DAW would automate it anyway. */
    [G_GAIN]       = {"OUT GAIN", 127, 0, K_NUM, 0},

    /* THE CHANNEL MAP. Defaults 1, 2, 3 -- byte-for-byte what the hardwired
     * `ch < NV` dispatch did, so nothing changes until somebody chooses.
     *
     * No CC on any of the four. Routing is not a performance control, and a
     * stray CC that silently moved a voice onto another channel would be
     * very hard to diagnose from the symptom (a key that stopped working). */
    [G_V1_CH]      = {"V1 CHAN",  17, 1, K_MIDICH, 0},
    [G_V2_CH]      = {"V2 CHAN",  17, 2, K_MIDICH, 0},
    [G_V3_CH]      = {"V3 CHAN",  17, 3, K_MIDICH, 0},
    [G_VOICE_MODE] = {"VOICES", VM_NMODES - 1, VM_UNISON, K_VMODE, 0},
    /* The four macro knobs. Default ZERO, not 64: a macro is a source, not
     * an attenuverter, so its rest position is "contributing nothing" and a
     * patch that has never been touched sounds exactly as it would without
     * the feature. K_NUM rather than K_PCT because a macro has no unit --
     * what it means is whatever the matrix rows pointed at it decide, and a
     * percent sign would imply the instrument knows. */
    [G_MACRO1]     = {"MACRO1",   127,   0, K_NUM,  0},
    [G_MACRO2]     = {"MACRO2",   127,   0, K_NUM,  0},
    [G_MACRO3]     = {"MACRO3",   127,   0, K_NUM,  0},
    [G_MACRO4]     = {"MACRO4",   127,   0, K_NUM,  0},
    /* RETRIG is the default on all three: it is what the instrument did
     * before these existed, so a migrated patch plays unchanged. */
    [G_V1_NOTE]    = {"V1 NOTE", NM_NMODES - 1, NM_RETRIG, K_NOTEMODE, 0},
    [G_V2_NOTE]    = {"V2 NOTE", NM_NMODES - 1, NM_RETRIG, K_NOTEMODE, 0},
    [G_V3_NOTE]    = {"V3 NOTE", NM_NMODES - 1, NM_RETRIG, K_NOTEMODE, 0},
    [G_NOTE_PRIO]  = {"PRIORITY", NP_NMODES - 1, NP_LAST,  K_PRIO,     0},
};

/* --- which parameters are slewed -----------------------------------------
 *
 * A 7-bit control is 128 steps, and on a sustained drone a step in anything
 * that multiplies the signal is a click. The engine slews those toward their
 * target at block rate instead of jumping (docs/ROADMAP.md, Phase 1).
 *
 * Mostly this follows from `kind`: an enum has nothing between its values, so
 * sliding through them would be meaningless -- a filter easing from COMB to
 * RESO is not a thing. Everything continuous is slewed.
 *
 * The exceptions are real rather than tidy:
 *
 *   OCTAVE       a button, and an octave should land when pressed. Sliding
 *                there is what GLIDE is for, and it is a separate control.
 *   A H D S R    times, not levels. There is nothing to zipper, and slewing
 *                a time means nothing. SUSTAIN is a level but the envelope
 *                already moves toward it at the decay rate -- it is slewed
 *                by construction, and slewing it twice would only add lag.
 *   DRIFT RATE   the drift wanders continuously anyway; a step in its speed
 *                is inaudible because the output is already smooth.
 */

/* IS THIS KIND SOMETHING YOU CAN SLIDE THROUGH?
 *
 * ONE list, shared by the voice predicate and the global one. It was two,
 * and the duplication is exactly how K_ENTRIG and K_LFOPOL came to be
 * missing: they are global-only kinds, so there was nothing on the voice
 * side to notice the omission and nothing on the global side that had to
 * stay in step with it. Twelve globals -- LFO1-4 TRIG, LFO1-4 POL, EN1-4
 * TRIG -- were slewed, so moving an envelope's trigger from FREE to V3
 * spent 45 ms following V1 and V2 in turn.
 *
 * The FX kinds at the bottom (K_FXPOLE, K_ROOM, K_DMODE, K_BITS) never
 * appear in FM1_PDEF or FM1_GDEF at all -- a slot is declared K_NUM there
 * because its meaning depends on the channel's TYPE. They are reached only
 * through fm1_fx_slot_is_smoothed (fm1_route.h), which resolves a slot
 * against FM1_FX_PKIND. Listing them here is what makes that resolution a
 * lookup rather than a second opinion. */
static inline int fm1_kind_is_smoothed(uint8_t kind)
{
    switch (kind) {
    case K_SHAPE: case K_ONOFF: case K_FTYPE:
    case K_FXTYPE: case K_DEST: case K_EQMODE: case K_MODSRC: case K_SLOT:
    case K_POLES: case K_LFOMODE: case K_ENVMODE:
    /* A matrix SOURCE, TARGET or CURVE is an enum, and slewing one would
     * WALK IT. Moving a slot from LFO1 to EN3 would spend 45 ms routed to
     * LFO2, LFO3, LFO4, DRIFT, VCA, EN1 and EN2 in turn -- every one of them
     * audible, on a destination you are listening to while you edit. The
     * AMOUNT is a gain and is slewed like any other. */
    case K_MODTGT: case K_MODCRV:
    /* An envelope's or an LFO's TRIGGER, and an LFO's POLARITY. Positions on
     * a switch: FREE, V1, V2, V3 and BI, POS, NEG. Walking POL from BI to
     * NEG passes through POS, so the swing inverts twice on the way. */
    case K_ENTRIG: case K_LFOPOL:
    /* And the four the FX slots resolve to. SLOPE re-points a cascade and
     * CLEARS the stages the new count does not use; ROOM re-points the
     * reverb's line bases and lengths under a sounding tail; SPREAD moves
     * the delay's right tap; BITS is a word length. None has a between.
     *
     * SYNC joins them, now as a plain on/off switch: slewing a switch only
     * delays the moment it flips, and the flip is the whole gesture.
     *
     * THE TEETH MOVED, AND THIS COMMENT USED TO BE WHERE THEY WERE. It read:
     * "every step is a different NOTE VALUE, so a sweep through it has no
     * meaning to interpolate -- and landing between 1/8 and 1/8D would be a
     * delay time that is not any subdivision at all, which is the single
     * thing the control is for." All of that is still true, but it is no
     * longer true OF SYNC: the subdivision now lives on the TIME knob it
     * modifies, whose kind is K_DMS -- a duration, the canonical thing to
     * slew. The guard therefore cannot live in this table at all, because
     * the answer depends on whether that channel is synced right now. It is
     * fm1_fx_slot_is_smoothed_live in fm1_route.h, and sync_probe check 10.
     *
     * It is also why fx_chan_set_sync crossfades: these steps are jumps by
     * construction, so the discontinuity is in the control and has to be
     * handled in the audio rather than smoothed away in the value. */
    case K_FXPOLE: case K_ROOM: case K_DMODE: case K_BITS: case K_SYNC:
        return 0;
    default:
        return 1;
    }
}

static inline int fm1_param_is_smoothed(uint8_t p)
{
    if (p >= NPARAM) return 0;
    switch (p) {
    case P_OCTAVE: case P_DRIFT_RATE:
    case P_ATTACK: case P_HOLD: case P_DECAY: case P_SUSTAIN: case P_RELEASE:
    case P_ENV_MODE:
        return 0;
    default:
        break;
    }
    return fm1_kind_is_smoothed(FM1_PDEF[p].kind);
}

static inline int fm1_gparam_is_smoothed(fm1_gidx_t p)
{
    if (p >= NGPARAM) return 0;
    /* An LFO's RATE and PHASE move its oscillator, not the audio: slewing
     * them would make the knob feel laggy to no purpose, since the thing
     * they steer is already smooth. AMOUNT does scale a signal, so it is
     * slewed like any other gain. */
    switch (p) {
    case G_LFO1_RATE: case G_LFO1_PHASE:
    case G_LFO2_RATE: case G_LFO2_PHASE:
    case G_LFO3_RATE: case G_LFO3_PHASE:
    case G_LFO4_RATE: case G_LFO4_PHASE:
        return 0;
    default:
        break;
    }
    /* THE DECLARED KIND ONLY. Every FX slot is declared K_NUM here because
     * what it means depends on the channel's TYPE, so this answer is WRONG
     * for the enum-valued slots -- it is the caller holding the rack that
     * has to resolve them, through fm1_fx_slot_is_smoothed (fm1_route.h).
     * Drone::GSmoothed is that caller; nothing else may use this predicate
     * on a G_FX_P slot. */
    return fm1_kind_is_smoothed(FM1_GDEF[p].kind);
}

/* How fast. The slew is a one-pole at block rate -- 172 blocks a second --
 * so a shift of 3 closes 1/8 of the remaining gap each block: 63% of the way
 * in 8 blocks, about 46 ms. Fast enough that a knob still feels direct, slow
 * enough that a 128th-of-range step stops being a click.
 *
 * A one-pole never actually ARRIVES, which matters twice over. The gap only
 * shrinks by 7/8 a block, so a full-scale jump needs 62 blocks -- 360 ms --
 * to land exactly, and for the last 36 of those the value is already within
 * one step of its target and audibly finished. Those blocks are pure waste:
 * every one of them calls back into the engine, and for a filter cutoff that
 * means recomputing a coefficient and the comb's tuning to move nothing.
 *
 * So the slew snaps as soon as the gap is under one whole step. The renderer
 * reads bytes; a gap smaller than that cannot change what it sees. */
#define FM1_SLEW_SHIFT 3
#define FM1_SLEW_SNAP  256      /* one step, in Q8 */

/* CC -> parameter index + 1, 0 meaning unassigned. Built once at startup so
 * MIDI handling is a single array read per message. */
typedef struct {
    uint8_t voice[128];     /* channels 1-4 */
    /* The parameter index PLUS ONE, 0 meaning unassigned -- so this has
     * to be as wide as the index itself. It was a uint8_t when there were
     * 127 globals. */
    uint16_t global[128];   /* channel 16 */
} fm1_ccmap_t;

/* `next` and `i` are int, NOT uint8_t.
 *
 * There are more global parameters than there are CC numbers -- the matrix
 * alone is a hundred and twenty-eight of them -- so the auto-assigner runs
 * off the end of the CC space and keeps counting. As a uint8_t it WRAPPED:
 * past 255 it came back to 0 and started handing low CCs to matrix slots,
 * so Bank Select would have edited a modulation source. The overflow is
 * silent and the symptom (a controller's pitch bend range control retunes
 * the instrument) looks nothing like its cause.
 *
 * Running off the end is fine and expected -- `cc < 128` drops those. Only
 * the wrap was ever the bug. */
static inline void fm1_ccmap_build(fm1_ccmap_t *m)
{
    int i, next = CC_AUTO_BASE;

    for (i = 0; i < 128; i++) { m->voice[i] = 0; m->global[i] = 0; }

    for (i = 0; i < NPARAM; i++) {
        int cc = FM1_PDEF[i].cc;
        if (cc == 0) {
            /* skip any CC already pinned by another parameter */
            while (next < 128 && m->voice[next]) next++;
            cc = next++;
        }
        if (cc < 128) m->voice[cc] = (uint8_t)(i + 1);
    }

    next = CC_AUTO_BASE;
    for (i = 0; i < NGPARAM; i++) {
        int cc = FM1_GDEF[i].cc;
        if (cc == 0) {
            while (next < 128 && m->global[next]) next++;
            cc = next++;
        }
        if (cc < 128) m->global[cc] = (uint16_t)(i + 1);
    }
}

/* --- THE GLOBAL CC PAGES, channels 5-7 -----------------------------------
 *
 * docs/dsp/HOST_CONTROL.md section 4. The table above hands out 109 numbers
 * on channel 16 and stops; the other 199 globals -- the whole modulation
 * matrix, three of the four LFOs, every modulation envelope, all four mix
 * buses and OUT GAIN -- had no CC address at all. These pages give every one
 * of the 308 an address, and they do it WITHOUT A TABLE: the address is
 * arithmetic, so there is nothing to build at boot, nothing in .bss, and
 * nothing to get out of step with FM1_GDEF when a stride moves.
 *
 * The scheme, exactly:
 *
 *     page    = idx / 118          -> channel 5 + page
 *     cc_slot = idx % 118          -> a CC number through the skip list
 *
 * Ten numbers are not usable. 0 and 32 are Bank Select MSB/LSB; 120-127 are
 * the channel mode messages. That is not tidiness -- it is the bug. The
 * channel-16 auto-assignment is cc = idx + 19 with no skips, so indices
 * 101-108 land on 120-127, and CC 121 is Reset All Controllers, which many
 * hosts emit on transport stop. Stopping the transport wrote FX4 P16. The
 * skip list is what makes that unreachable by construction rather than by
 * nobody having pressed stop yet.
 *
 * 128 - 10 = 118 a page, 3 x 118 = 354 >= 308.
 *
 * WHY NOT REUSE fm1_ccmap_t. Because a second 768-byte table would be a
 * second thing to keep true, and because the arithmetic is cheaper than the
 * lookup it would replace: the hot path below is two compares and a
 * subtract, with no memory access at all.
 */
#define FM1_CC_PAGE_CH0   4     /* 0-based channel index: MIDI channel 5 */
#define FM1_CC_PAGES      3     /* channels 5, 6 and 7 */
#define FM1_CC_PAGE_SLOTS 118   /* 128 numbers less the reserved ten */

/* The day a table grows past 354 globals this stops compiling, which is the
 * entire reason it is written down. The channel-16 map has no such guard and
 * that is how its reachable set came to be a constant 109 that silently
 * renames whichever parameter happens to sit at index 108. Channels 8-15 are
 * free, so the answer when it fires is a fourth page. */
typedef char fm1_cc_pages_cover_the_globals[
    FM1_CC_PAGES * FM1_CC_PAGE_SLOTS >= NGPARAM ? 1 : -1];

/* The ten a page may not hand out. One statement of the rule; everything
 * else below is derived from it. */
static inline int fm1_cc_is_reserved(int cc)
{
    return cc == 0 || cc == 32 || cc >= 120;
}

/* Slot -> CC. Counting the usable numbers in order: slots 0..30 are CC 1..31
 * and slots 31..117 are CC 33..119, so one bump at each hole. */
static inline int fm1_cc_slot_to_cc(int slot)
{
    int cc = slot + 1;          /* step over CC 0 */
    if (cc >= 32) cc++;         /* and over CC 32 */
    return cc;                  /* slot 117 -> CC 119, the last usable one */
}

/* CC -> slot, or -1 if the number is reserved. THIS IS THE HOT PATH, once
 * per control change: two compares and a subtract. No division, no table. */
static inline int fm1_cc_to_slot(int cc)
{
    if (fm1_cc_is_reserved(cc)) return -1;
    return cc < 32 ? cc - 1 : cc - 2;
}

/* (page, CC) -> global index, or -1 for "that address is not a parameter".
 * `page` is the channel less FM1_CC_PAGE_CH0 and is the caller's to range
 * check; `cc` must already be 0..127. */
static inline int fm1_cc_page_global(int page, int cc)
{
    int slot = fm1_cc_to_slot(cc);
    int idx;
    if (slot < 0) return -1;
    idx = page * FM1_CC_PAGE_SLOTS + slot;
    return idx < NGPARAM ? idx : -1;
}

/* And the way back, for a host printing an address or a test checking one.
 * These two divide, and the target bans 64-bit division -- these are 32-bit
 * and fine, but note that NOTHING ON THE DEVICE CALLS THEM, so they are
 * never emitted there at all. The device only ever decodes. */
static inline int fm1_global_cc_page(int idx)
{ return idx / FM1_CC_PAGE_SLOTS; }
static inline int fm1_global_cc_channel(int idx)
{ return FM1_CC_PAGE_CH0 + fm1_global_cc_page(idx); }
static inline int fm1_global_cc_number(int idx)
{ return fm1_cc_slot_to_cc(idx % FM1_CC_PAGE_SLOTS); }

#endif /* FM1_PARAMS_H */
