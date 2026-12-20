/* SPDX-License-Identifier: MIT */
#include "fm1_drone.h"
#include "../shared/fm1_pan_table.h"
#include "../shared/fm1_par.h"
/* For stmlib::Random, whose state a voice swaps in around its own render --
 * see the comment at the Render call. */
#include "stmlib/utils/random.h"

namespace fm1 {

/* fm1_params.h writes the filter mode range as a literal so it does not have
 * to include fm1_filter.h (which would drag braids::Svf in and make it C++
 * only). This is where the two are held together.
 *
 * It compares against the literal rather than FM1_PDEF[...].max because that
 * table is `static const`, not constexpr, and C++ will not read it in a
 * constant expression. Adding a mode without widening the parameter's max
 * still fails here, which is the mistake worth catching. */
static_assert(F_NMODES - 1 == 4,
              "filter mode count changed -- update P_F1_TYPE/P_F2_TYPE max in fm1_params.h");
static_assert(SL_NTYPES - 1 == 4,
              "slot type count changed -- update P_SL*_TYPE max in fm1_params.h");
static_assert(F_OFF == 0,
              "F_OFF moved -- update P_F1_TYPE/P_F2_TYPE def in fm1_params.h");
static_assert(FX_NTYPES - 1 == 9,
              "effect count changed -- update G_FX*_TYPE max in fm1_params.h");
/* The reverb's lines are carved from the same buffer the delay uses, at
 * literal offsets, and int16 again: the Griesinger topology needs ten lines and Q15 is enough for a loop that recirculates three times a second.
 * Shrinking FM1_FX_LINE to buy pool back would otherwise let the top line
 * write past the end of it, silently, into whatever follows this channel
 * in .pool.
 *
 * Two rooms and a pitch buffer, so two totals: the hall's 5791 + 2389,
 * and the plate's 3581 + 1481 with the shimmer's 2048-sample buffer stacked
 * on top of it at 5062. Both halved when the network went to half rate.
 *
 * Written out for the same reason the maxima above are literals: FX_RV_B
 * is `static const`, not constexpr, and C++ will not read an array element
 * in a constant expression. test_mix checks the arrays still add up. */
static_assert(8180 <= FM1_FX_LINE,
              "the hall's delay network no longer fits the channel line");
static_assert(5062 + 2048 <= FM1_FX_LINE,
              "the plate plus the shimmer's pitch buffer no longer fit");
static_assert(DEST_NDEST - 1 == 9,
              "destination count changed -- update P_DEST and G_FX*_DEST max");
/* The two blocks have to stay contiguous and in this order, because the
 * engine indexes both by subtraction (DEST_FX_IDX, DEST_MIX_IDX). OUT must
 * stay last so it reads as the end of the list on screen. */
static_assert(DEST_FX1  + FM1_FX_CHANS  == DEST_MIX1,
              "the effect channels and the mix buses are no longer adjacent");
static_assert(DEST_MIX1 + FM1_MIX_CHANS == DEST_OUT,
              "DEST_OUT is no longer the tail of the destination list");
/* The LFO block now sits after the patchbay, so the patchbay is no longer the
 * tail. What still has to hold is that each block is CONTIGUOUS and that
 * ApplyGlobal's arithmetic dispatch can tell them apart: it tests
 * `>= G_LFO_BASE` before `>= G_FX_BASE`, so the order matters. */
static_assert(G_FX(FM1_FX_CHANS - 1, G_FX_STRIDE - 1) + 1 == G_LFO_BASE,
              "the patchbay and LFO parameter blocks are no longer adjacent");
/* The cables used to be the tail of a channel. P3 and P4 are, now -- they
 * were appended there rather than placed beside P1 and P2, so that MIX,
 * DEST and all four cables kept their offsets and G_FX_OUT's arithmetic
 * stayed as it was. What still has to hold is that the cable block is
 * contiguous and that P3/P4 follow it, because ApplyGlobal's default arm
 * reaches the cables by arithmetic from G_FX_DEST. */
static_assert(G_FX_OUT(0, FM1_NODE_OUTS - 1, 1) + 1 == G_FX(0, G_FX_P1),
              "the sixteen parameter slots do not follow the cable block");
static_assert(G_FX_P(FM1_FX_NPARM) == G_FX_STRIDE - 1,
              "the slots are not the tail of an FX channel");
/* The global table is a stack of blocks and ApplyGlobal dispatches by
 * testing lower bounds from the top down, so each block must start exactly
 * where the one below it ends. These four asserts are the whole contract. */
static_assert(G_LFO(FM1_LFOS - 1, G_LFO_STRIDE - 1) + 1 == G_EN_BASE,
              "the LFO and modulation envelope blocks are no longer adjacent");
/* G_EN_STRIDE - 1 and not G_EN_LOOP, which is what this said while LOOP
 * happened to be the envelope's last control. Appending POLARITY made it
 * fire for the wrong reason: the blocks were still perfectly adjacent and
 * the assert was simply naming a control that had stopped being the end.
 * The LFO line above has always been written the tracking way. */
static_assert(G_EN(FM1_MOD_ENVS - 1, G_EN_STRIDE - 1) + 1 == G_MIX_BASE,
              "the modulation envelope and mix bus blocks are no longer adjacent");
static_assert(G_MIX(FM1_MIX_CHANS - 1, G_MIX_PAN) + 1 == G_MD_BASE,
              "the mix bus and matrix blocks are no longer adjacent");
/* The matrix used to be the tail. G_GAIN is now, and that is SAFE rather
 * than merely tolerated: ApplyGlobal's topmost arm is `param >= G_MIX_BASE`
 * and does nothing, because everything from the mix buses up is read where
 * it is used instead of being pushed into a device. G_GAIN is read in the
 * master stage of Render, so it belongs in exactly that arm -- which is
 * what this pair of asserts pins down. Anything appended after G_GAIN that
 * DOES need pushing has to grow a branch of its own first. */
static_assert(G_MD(FM1_MD_SLOTS - 1, G_MD_AMT) + 1 == G_GAIN,
              "the matrix and the output gain are no longer adjacent");
/* THE TAIL MOVED, AND THE ASSERT MOVED WITH IT RATHER THAN BEING DELETED.
 *
 * G_GAIN was the last global and this pinned it there, so that anything
 * appended after it had to come here and think about ApplyGlobal first.
 * That is exactly what the channel map did, and the answer is that it needs
 * no arm: the four new entries are ROUTING, not engine state. Nothing is
 * pushed into a device -- drone.c reads them when a note arrives -- and
 * ApplyGlobal's top-down chain never reaches them because they sit above
 * the matrix, which is itself the block with nothing to push.
 *
 * So the pin is re-aimed at the real tail rather than removed. The next
 * person to append still has to come here, which is all it was ever for. */
/* THE TAIL MOVED AGAIN, to the four MACRO knobs, and the question this pin
 * exists to force has the same answer a second time: no ApplyGlobal arm.
 *
 * A macro is not engine state and is never pushed into a device. It is READ
 * where it is used -- ModSrc, below, reads g_[G_MACRO1 + n] when a matrix
 * slot names it -- which is the same shape as the channel map and the mix
 * buses. ApplyGlobal's top-down chain stops at `param >= G_MIX_BASE` and
 * does nothing, and G_MACRO1 is above that, so it lands in exactly the arm
 * it should.
 *
 * It is also why the macros read g_[] rather than gacc_[]: pushing is what
 * a slewed global needs an arm for, and there is nothing here to push. */
/* THE TAIL MOVED A THIRD TIME, to the note modes and the note priority, and
 * the question this pin exists to force has the same answer it has had every
 * time: no ApplyGlobal arm.
 *
 * These are read ON THE NOTE PATH -- NoteOn asks g_[G_V1_NOTE + v] what to do
 * with an overlapping note, and the note stack asks g_[G_NOTE_PRIO] which
 * held note comes back -- which is the same shape as the channel map two
 * paragraphs up. Nothing is pushed into a device, so nothing slews, so there
 * is nothing for an arm to do; ApplyGlobal's chain stops at
 * `param >= G_MIX_BASE` and these sit above it.
 *
 * Worth saying once, because it is the thing that would make this wrong: if
 * a note mode ever grows a SOUND -- a per-mode glide offset, say -- it stops
 * being routing and this answer changes. */
static_assert(G_NOTE_PRIO == NGPARAM - 1,
              "the note priority is not the tail of the global table");
static_assert(G_V1_NOTE == G_MACRO4 + 1 && G_V3_NOTE == G_V1_NOTE + 2
                  && G_NOTE_PRIO == G_V3_NOTE + 1,
              "the note modes must stay contiguous and in voice order: "
              "the note path indexes them as G_V1_NOTE + voice, and the MIDI "
              "page's second bank is G_V1_CH + 8");
static_assert(G_MACRO1 == G_VOICE_MODE + 1 && G_MACRO4 == G_MACRO1 + 3,
              "the macro knobs must stay contiguous and in order: "
              "ModSrc indexes them as G_MACRO1 + (src - MD_SRC_MACRO1)");
static_assert(G_V1_CH == G_GAIN + 1 && G_V3_CH == G_V1_CH + 2,
              "the channel map must stay contiguous and in voice order: "
              "drone.c indexes it as G_V1_CH + voice");
static_assert(G_GAIN > G_MIX_BASE,
              "ApplyGlobal would try to push the output gain into a device");
/* ApplyGlobal dispatches by testing lower bounds from the top down, so the
 * matrix has to BE the top -- and it is deliberately the one block with
 * nothing to push: a slot is read by ModBlock, not applied to a device. */
static_assert(G_MD_BASE > G_MIX_BASE,
              "ApplyGlobal's chain needs the matrix above the mix buses");
/* The per-voice half of the target map has one entry per voice per
 * destination, and the ALL run is one more set of destinations. If MD_NDEST
 * or FM1_MD_VOICES moves without the map moving with it, the FX run starts
 * inside the voice run and every target past it shifts. */
static_assert(MT_ABASE + MD_NDEST == MT_FBASE,
              "the ALL run is not exactly one set of voice destinations");
static_assert(FM1_MD_VOICES == FM1_VOICES,
              "fm1_params.h's voice count no longer matches the engine's");
static_assert(FM1_GMOD_N == MT_NTARGET - MT_FBASE,
              "the global modulation accumulator does not span its targets");
/* An FX target's sub is a SLOT INDEX -- ModPushGlobals reads
 * G_FX(inst, G_FX_P1 + sub) and writes fx_chan_set_slot_q8(c, sub, ...) --
 * so a count that is not the slot count is either targets pointing past the
 * channel or slots with no target. */
static_assert(MT_FX_N == FM1_FX_NPARM,
              "an FX target's sub no longer indexes the channel's slots");
/* The TARGET knob stores one byte and FM1_PDEF gives it MT_NTARGET - 1 as
 * its maximum. Sixteen slots on four channels is the growth that gets
 * anywhere near this; 256 is still more than double what is used. */
static_assert(MT_NTARGET <= 256, "a matrix target no longer fits in a byte");

/* AND THE TARGET BYTE WRAPS ON THE WAY IN, WHICH IS LOAD-BEARING.
 *
 * SetGlobal stores every global as Q8 in an int16_t -- gtgt_ and gacc_ are
 * int16_t[NGPARAM] -- so a TARGET of 128 or more is `value << 8` past 32767
 * and lands NEGATIVE. 139, the largest target that exists today, is stored
 * as -29952.
 *
 * It works, and it works by the coincidence of TWO INDEPENDENT FACTS that
 * were written down nowhere until this assertion. One: the arithmetic
 * `>> 8` that reads it back gives -117, whose low byte is 139 again, so the
 * round trip is exact for as long as a target fits in a byte at all. Two:
 * K_MODTGT is UNSMOOTHED (fm1_gparam_is_smoothed), so gacc_ is ASSIGNED the
 * wrapped value rather than slewed towards it -- a slew would walk the
 * accumulator across the whole signed range on every target change and
 * route the row through a hundred wrong destinations on the way, audibly.
 *
 * So the assertion is the round trip itself, evaluated on the largest
 * target that exists. It fails the build the first time MT_NTARGET passes
 * 256, which is the point at which the fix is a wider store -- not a bigger
 * comment. Fact two has no compile-time handle (fm1_gparam_is_smoothed is a
 * plain inline shared with C); it is asserted in test_mod_target_wrap. */
static_assert((int)(uint8_t)(((int16_t)((MT_NTARGET - 1) << 8)) >> 8)
                  == MT_NTARGET - 1,
              "the matrix TARGET no longer survives the Q8 int16_t global "
              "store -- widen gtgt_/gacc_ to int32_t");
/* And the shift that undoes the wrap must be ARITHMETIC. This is the half
 * the byte bound above does not cover: on a toolchain where `>>` on a
 * negative int16_t shifted in zeros, targets 0..127 would be fine and
 * 128..139 would silently route somewhere else, with nothing anywhere
 * saying why. Two implementations compiled from this tree. */
static_assert((((int16_t)-29952) >> 8) == -117,
              "a negative Q8 global does not survive an arithmetic >> 8 -- "
              "targets past 127 will route to the wrong destination");
static_assert(LFO_NMODES - 1 == 6,
              "LFO mode count changed -- update G_LFO*_MODE max in fm1_params.h");

/* Detune and drift are applied in 1/128-semitone units, Braids' pitch unit.
 * DETUNE is 0..100 CENTS around a centre of 50, one cent per click. */
static const int32_t kDetuneSpan = 64;      /* 50 cents = 64 units of 1/128 */

/* One cent, in pitch units of 1/128 semitone, as Q7: 128/100 = 1.28.
 * Braids' pitch resolution IS 1/128 semitone, so 0.78 cents is the finest
 * step that exists -- a 1-cent click lands on the nearest one, which is at
 * worst 0.22 cents out and inaudible. */
static const int32_t kCentInPitch = 164;

/* Pitch (1/128 semitone) to Hz in Q16, INTERPOLATED WITHIN THE SEMITONE.
 *
 * This is what the comb and the resonators tune from, and until now it threw
 * the fraction away:
 *
 *     int32_t semis = (pitch / kPitchPerSemitone) - 69;
 *
 * An integer divide, so the comb only ever landed on whole semitones. At a
 * note exactly on the grid, pitch is N*128 and semis is N. One cent FLAT
 * makes pitch N*128 - 1, which divides to N - 1 -- so the first click below
 * centre dropped the comb A WHOLE SEMITONE, and it stayed there for the
 * entire negative half (-50 cents is only -64 units, never reaching the next
 * boundary). The positive half never crossed one at all.
 *
 * That is the "completely different harmonics from -1 cent onward" reported
 * from the panel: a resonator a semitone off against its own oscillator is a
 * different instrument, and it switched between them at the centre detent.
 * The earlier rounding fix made the PITCH symmetric and could not touch this,
 * because the fault was downstream in what the pitch was then used for.
 *
 * Linear interpolation between adjacent semitone ratios is plenty: one
 * semitone spans 5.9%, over which 2^x is nearly straight, so the error stays
 * under about 0.2 cents -- far below the 0.78 cent resolution of the pitch
 * unit feeding it.
 *
 * Exposed as a static so the continuity can be tested rather than heard.
 */
q16_t Drone::PitchToHz(int32_t pitch)
{
    /* 2^(n/12) in Q12, with the octave as a thirteenth entry so the top
     * semitone interpolates toward 2.0 instead of wrapping to 1.0. */
    static const uint16_t kSemi[13] = {
        4096, 4339, 4596, 4868, 5157, 5462,
        5786, 6129, 6492, 6877, 7286, 7719, 8192
    };
    /* Floor, deliberately: the shift must round down on both sides so that
     * `frac` is always the positive distance above `semis`. This is the one
     * place an arithmetic shift does exactly the right thing. */
    int32_t total = pitch - 69 * kPitchPerSemitone;
    int32_t semis = total >> 7;
    int32_t frac  = total & 127;
    int32_t oct = semis / 12, rem = semis % 12;
    uint32_t a, b, m, f;

    if (rem < 0) { rem += 12; oct -= 1; }
    a = kSemi[rem];
    b = kSemi[rem + 1];
    m = a + (((b - a) * (uint32_t)frac) >> 7);              /* Q12 */
    f = (uint32_t)((440u << 16) >> 12) * m;                 /* Q16 */
    if (oct >= 0) f <<= (uint32_t)oct; else f >>= (uint32_t)(-oct);
    return (q16_t)f;
}

/* Cents to pitch units, ROUNDED SYMMETRICALLY ABOUT ZERO.
 *
 * `(cents * 164) >> 7` looks like a divide by 128 and is not: an arithmetic
 * right shift rounds toward NEGATIVE INFINITY, so it truncates above zero and
 * floors below it. The two sides of the knob then behave differently:
 *
 *      +1 cent ->  +164 >> 7 =  1.28 ->  +1 unit
 *      -1 cent ->  -164 >> 7 = -1.28 ->  -2 units
 *
 * The first click below centre moved twice as far as the first click above,
 * which is audible as a step exactly at the zero crossing and nowhere else --
 * reported from the panel as "0 => -1 cent has a very distinct jump ... not
 * from 0 => +1 ... and -1 => -50 is also without a noticeable jump". Further
 * out every step is the same ~1.28, so only the crossing gives it away.
 *
 * Rounding half away from zero instead makes -n the exact mirror of +n, which
 * is what a bipolar control has to be: its centre detent is a real zero, and
 * either side of it must cost the same. */
static inline int32_t fm1_cents_to_pitch(int32_t cents)
{
    int32_t n = cents * kCentInPitch;
    return n >= 0 ? (n + 64) >> 7 : -((-n + 64) >> 7);
}

/* ~0.5 s of red at 256 frames per block, 44.1 kHz. */
static const uint8_t kClipHoldBlocks = 86;

/* The note event packs voice into three bits and a MIDI note into seven. A
 * fourth voice would still fit; a ninth would silently alias onto voice 0,
 * which is the kind of wrap a count change makes without anybody editing a
 * number. (FM1_VOICES has already been four and is three.) */
static_assert(FM1_VOICES <= 8, "fm1_drone.h: the note event carries 3 bits of voice");
/* And the wrap on the free-running indices is only exact while the queue
 * divides the index type's modulus. */
static_assert((65536u % FM1_NQ) == 0u, "FM1_NQ must divide the uint16 wrap");

/* DRAW THE NOTE'S TWO RANDOM VALUES.
 *
 * Called from exactly two places: Init, so a voice holds a value before it
 * has ever been played, and the NEV_NOTE_ON branch of the drain, which is
 * the one event in this engine that means "a note was struck". NOT from
 * NEV_GATE and not from NEV_STRIKE -- a mute, a solo and a re-strike move
 * the gate or the oscillator without a note existing, and none of them is
 * allowed to redraw. That is the same line DroneVoice::vel and
 * DroneVoice::strikes are already drawn on, and it is what makes this an
 * EDGE rather than a level: in DRONE mode the gate never falls, so a
 * level-triggered random would draw once per patch.
 *
 * TWO STEPS OF ONE STREAM, always both, whether or not anything is routed.
 * Two steps because RNDQ must not be a staircase of RND (fm1_params.h says
 * why); unconditionally because a sequence that depends on which rows are
 * filled in is not reproducible from the seed.
 *
 * Four multiplies and a handful of shifts, once per note. Not measurable
 * against a note's other work, which includes re-solving a filter and
 * striking a Braids oscillator. */
static inline void NoteRandomDraw(DroneVoice &d)
{
    int32_t x = MD_RND_Q15(fm1_lcg_next(&d.nrng) >> 16);
    /* The one draw in 65536 that lands on -32768. Every other source states
     * its range as +-32767; this one may as well mean it. */
    if (x < -32767) x = -32767;
    d.nrnd  = (int16_t)x;
    d.nrndq = (int16_t)MD_RNDQ_Q15(fm1_lcg_next(&d.nrng) >> 16);
}

void Drone::Init(uint32_t seed)
{
    /* Everything stays on this core until something asks otherwise, so an
     * engine that never calls SetSplit behaves exactly as it did before the
     * second core existed. That is the default on purpose: some units
     * cannot run their core 1 at all. */
    split_ = FM1_VOICES;
    /* And the rack stays on this block. Bug family 6: a field added to
     * Drone without a line here is invisible on the device, because .pool
     * is zeroed at boot and only a host test with a local Drone finds it. */
    pipe_on_ = pipe_live_ = pipe_held_ = pipe_epoch_ = 0;
    pipe_chunk_ = 0;
    pipe_fx_n_ = 0;
    pipe_rack_done_ = 0;
    epoch_ = 0;
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++)  pipe_fx_act_[i] = 0;
    for (uint32_t i = 0; i < FM1_MIX_CHANS; i++) pipe_mix_live_[i] = 0;
    for (uint8_t i = 0; i < NPARAM; i++) {
        /* defaults from the table, so the engine and the UI agree.
         * In force, targeted and settled all at once -- booting is not a
         * knob turn, and an instrument that slid into tune over its first
         * 45 ms would be making a noise nobody asked for. */
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            v_[v].p[i]   = FM1_PDEF[i].def;
            v_[v].tgt[i] = (int16_t)(FM1_PDEF[i].def << 8);
            v_[v].acc[i] = (int16_t)(FM1_PDEF[i].def << 8);
        }
    }
    for (fm1_gidx_t i = 0; i < NGPARAM; i++) {
        g_[i]    = FM1_GDEF[i].def;
        gtgt_[i] = (int16_t)(FM1_GDEF[i].def << 8);
        gacc_[i] = (int16_t)(FM1_GDEF[i].def << 8);
    }
    fx_rack_init(&rack_);

    /* Nothing is owed at boot: Init has put every parameter in force itself.
     * Zeroed here rather than relied on, for the reason the meters below
     * spell out -- the engine lives in .pool on the device, which the loader
     * clears, so a field left out of Init is correct on hardware and stack
     * garbage everywhere else. */
    for (uint32_t w = 0; w < FM1_PEND_W; w++) pend_[w] = 0;
    pend_cur_ = 0;

    /* The note queue likewise. nq_[] itself is deliberately NOT cleared:
     * nothing reads a slot the write index has not passed, and zeroing a
     * kilo-entry array at every Init would be a thousand stores to prove a
     * property the indices already prove. */
    nq_w_    = 0;
    nq_r_    = 0;
    nq_drop_ = 0;

    /* And the per-voice deferred events, for the same reason the pending
     * mask above is cleared: `nev` decides whether a voice is woken
     * mid-block, and stack garbage there would strike a voice nobody
     * played. The entries themselves are not cleared -- nev == 0 means
     * none of them is readable. */
    for (uint8_t v = 0; v < FM1_VOICES; v++) v_[v].nev = 0;
    blk_stamp_      = 0;
    blk_stamp_prev_ = 0;

    /* A different seed each, or four S&H modes would step in lockstep and
     * read as one modulator wired four ways. */
    for (uint8_t n = 0; n < FM1_LFOS; n++) {
        fm1_lfo_init(&lfo_[n], 0x2545F491u + n * 0x9E3779B9u);
        lfo_out_[n] = 0;
        lfo_trig_[n] = ENT_FREE;
        lfo_gate_[n] = 0;
    }
    /* AND THEN PUT THE TABLE'S VALUES IN FORCE, because fm1_lfo_init has
     * just overwritten them with ITS defaults.
     *
     * The g_[] loop above runs first and only RECORDS: it writes what the
     * table says without pushing it anywhere. For almost every global the
     * two agree, so this never showed. LFO3 is the one place they do not --
     * FM1_GDEF defaults its MODE to SMOOTH, fm1_lfo_init leaves every LFO on
     * SINE -- so a fresh boot RAN SINE while the screen, the patch dump and
     * every host read SMOOTH.
     *
     * And it could not be corrected by hand, which is what made it nasty:
     * ApplyGlobal short-circuits when g_[param] already holds the value, so
     * turning the knob to SMOOTH did nothing because the engine was already
     * certain it was there. Only passing through another mode and back could
     * clear it.
     *
     * Found by an agent whose LFO3 SLEW row read dead in a sweep whose
     * wiring was perfect. The same Init() incompleteness has now been
     * reported independently by four of them, which is what finally made it
     * worth code rather than another note.
     *
     * Scoped to the LFO block deliberately. The general rule -- never record
     * a value that has not been pushed -- would have Init apply all 312, and
     * that is a bigger change than this bug justifies: ApplyGlobal reaches
     * fx_chan_set_type, which owes a 32 KiB line clear per channel. This
     * closes the one place they actually disagree; the test added beside it
     * is what will catch the next one. */
    for (uint8_t n = 0; n < FM1_LFOS; n++)
        for (uint8_t j = 0; j < G_LFO_STRIDE; j++) {
            fm1_gidx_t i = (fm1_gidx_t)G_LFO(n, j);
            uint8_t    d = FM1_GDEF[i].def;
            /* THE SHORT-CIRCUIT HAS TO BE OPENED FIRST. ApplyGlobal returns
             * immediately when g_[param] already equals the value, and the
             * loop above has just recorded every default -- so pushing them
             * straight back is a no-op. It was exactly that, silently, until
             * the test below was run against it.
             *
             * 255 is outside the range of every LFO control (the widest is
             * 127), so it can never collide with a real default. */
            g_[i] = 0xFFu;
            ApplyGlobal(i, d);
        }
    /* The meters and the SUM trace. Easy to forget because the engine lives
     * in .pool on the device, which the loader zeroes at boot -- so a field
     * left out of here is correct on hardware and garbage anywhere else.
     * scope_w_ was, and an index read from stack garbage wrote past the end
     * of scope_[] every block. The host tests found it the moment one of
     * them held a Drone as a local instead of a static. */
    summeter_ = 0;
    scope_w_  = 0;
    for (uint32_t i = 0; i < FM1_SCOPE_POINTS; i++) scope_[i] = 0;
    for (uint32_t i = 0; i < FM1_MIX_CHANS; i++)    mixmeter_[i] = 0;

    for (uint8_t n = 0; n < FM1_MOD_ENVS; n++) {
        fm1_env_init(&menv_[n]);
        menv_out_[n] = 0;
        menv_trig_[n] = ENT_FREE;
        menv_loop_[n] = 0;
        menv_pol_[n] = LFP_POS;
        menv_strike_[n] = 0;
    }

    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        DroneVoice &d = v_[v];
        d.OscInit();
        for (uint8_t fi = 0; fi < FM1_FILTERS; fi++) fm1_filter_init(&d.f[fi]);
        for (uint8_t si = 0; si < FM1_SLOTS; si++)    fm1_slot_init(&d.sl[si]);
        fm1_eq_init(&d.eq);
        fm1_env_init(&d.env);
        d.drive_q12 = Q12_ONE;
        /* a different seed per voice, or all four drift in lockstep */
        fm1_drift_init(&d.drift, seed + v * 0x9E3779B9u);
        /* and the same for its Braids noise, for the same reason */
        d.rng = seed ^ (0x21u + v * 0x85EBCA6Bu);
        /* and the note's random a third stream, seeded apart from both, so
         * four voices under one ALL VOICES row are four randoms rather than
         * one wired four ways */
        d.nrng = seed ^ (0xA5A5u + v * 0xC2B2AE35u);
        /* DRAWN AT INIT, not left at zero. A voice can sound in DRONE mode
         * without a note ever arriving -- the gate alone opens one -- and a
         * RND row on a patch that has not been played would otherwise be a
         * dead row. Drawing here gives every voice a held offset from the
         * start, four different ones because the seeds differ, which is the
         * useful thing for a drone and costs one call. */
        NoteRandomDraw(d);
        d.note = 36 + 12 * v;          /* spread across octaves by default */
        /* The same 100 every non-MIDI note uses, so a VEL row on an engine
         * that has not been played yet reads as an ordinary note rather than
         * as silence or as an accent. */
        d.vel = 100;
        d.gate = 0;
        d.strikes = 0;
        d.OscSetShape(d.p[P_SHAPE]);
        ApplyPitch(v);
    }
    for (uint32_t i = 0; i < 1536u; i++) haas_[i] = 0;
    haas_w_ = 0;
    haas_side_ = 0;
    blocks_ = 0;
}

void Drone::ApplyPitch(uint8_t v)
{
    DroneVoice &d = v_[v];

    int32_t pitch = (int32_t)d.note * kPitchPerSemitone;

    /* OCTAVE is 0..8 with 4 as centre */
    pitch += ((int32_t)d.p[P_OCTAVE] - 4) * 12 * kPitchPerSemitone;

    /* DETUNE, in CENTS, one per click, bipolar around 50.
     *
     * The pitch unit is 1/128 of a semitone, so a cent is 128/100 of one --
     * kCentInPitch is that ratio in Q7. The previous version added the raw
     * knob offset as if a click were a pitch unit, which made the real range
     * +-50 cents while the screen said +-64: the knob was honest about
     * neither its span nor its step. */
    /* From the Q8 ACCUMULATOR, so a fine click is a FRACTION of a cent.
     *
     * One cent is 1.28 pitch units and the pitch unit is 1/128 semitone, so
     * the representation underneath has always been finer than the knob --
     * the knob was the limit, not the engine. At the slow beating this
     * instrument is built around, a cent is a long way: two voices a cent
     * apart at 110 Hz beat once a second and two voices a tenth of a cent
     * apart beat once every ten, which is a different sound rather than a
     * finer version of the same one. */
    {
        /* ROUNDED SYMMETRICALLY, like fm1_cents_to_pitch above and for the
         * same reason: `>>` floors, so rounding half up makes the step below
         * the centre detent bigger than the step above it. That is the
         * original "0 => -1 cent has a very distinct jump" defect, and
         * writing this in Q8 reintroduced it until the symmetry test said
         * so. Sixth time in this project. */
        int64_t n = (int64_t)((int32_t)d.acc[P_DETUNE] - (50 << 8))
                  * kCentInPitch;
        pitch += (int32_t)(n >= 0 ? (n + (1 << 14)) >> 15
                                  : -(((-n) + (1 << 14)) >> 15));
    }

    /* SPREAD fans the voices apart, voice 0 lowest.
     *
     * Through the matrix, which is what makes it an interesting target: a
     * slow LFO on SPREAD is the ensemble breathing in and out of unison,
     * and there is no other control here that does that.
     *
     * ApplyPitch is called from the matrix's own push path when SPREAD is
     * routed -- see ModPushGlobals -- because a pitch is not re-derived
     * every block the way a mix level is. */
    int32_t spread = ModGlobal(MT_GBASE + MT_GLO_SPREAD, G_SPREAD);
    if (spread) {
        /* Doubled, so the fan is SYMMETRIC about the note.
         *
         * `(v - (FM1_VOICES-1)/2)` is integer arithmetic: (4-1)/2 is 1, so
         * the multipliers were -1, 0, +1, +2 where four voices need
         * -1.5, -0.5, +0.5, +1.5. Opening SPREAD therefore raised the
         * ensemble's pitch centre instead of fanning around it -- +25 cents
         * at the top of the knob -- and voice 1 never moved at all.
         *
         * Working in halves keeps it exact without a fraction. */
        int32_t off = ((int32_t)(2 * v) - (FM1_VOICES - 1))
                    * spread * kDetuneSpan / (2 * 127);
        pitch += off;
    }

    if (pitch < 0) pitch = 0;
    if (pitch > 127 * kPitchPerSemitone) pitch = 127 * kPitchPerSemitone;

    /* Stored, not applied: Render() adds the per-block drift on top. */
    d.pitch_base = (int16_t)pitch;
    d.OscSetPitch((int16_t)pitch);

    /* The comb tracks the BASE pitch and does not follow the drift. A fixed
     * resonator against a drifting source is what produces the slow beating;
     * if the comb drifted too they would move together and the beats would
     * disappear. It also keeps two divisions out of the per-block path.
     *
     * fm1_phase_inc gives the increment the comb needs to derive its delay
     * without a 64-bit divide. */
    q16_t hz_q16 = 0;
    {
        hz_q16 = PitchToHz(pitch);
    }
    uint32_t inc = fm1_phase_inc(hz_q16, FM1_K_44100);
    /* The filters only need the key while KEYTRACK is up. The SLOTS need it
     * always: a comb tunes from the phase increment and a resonator tracks
     * the note, and both of those moved out of the filter. */
    fm1_filter_set_key(&d.f[0], (int16_t)pitch);
    fm1_filter_set_key(&d.f[1], (int16_t)pitch);
    for (uint8_t si = 0; si < FM1_SLOTS; si++)
        fm1_slot_set_key(&d.sl[si], (int16_t)pitch, inc);
}

/* --- notes: the main loop's half --------------------------------------------
 *
 * Four single-halfword stores and an index. Nothing below this line writes a
 * structure the renderer reads; see the PENDING NOTE EVENTS block in
 * fm1_drone.h for why a note needs a queue where a parameter needed a bit.
 *
 * The voice bound check stays HERE rather than in the drain: a bad index is
 * the caller's mistake and there is no reason to carry it across the seam.
 */
void Drone::NoteOn(uint8_t voice, uint8_t note, uint8_t vel, uint32_t stamp)
{
    if (voice >= FM1_VOICES) return;
    /* CLAMPED, not dropped and not masked. The entry carries seven bits, so
     * something has to happen to a 200 -- and the old code let it through to
     * ApplyPitch, which clamps the pitch at the top of the range. Clamping
     * here reaches the same note. Masking would transpose it down an octave
     * and a half, and dropping it would be a silent lost note, which is the
     * one failure this whole change is paying a queue to avoid. Unreachable
     * from either caller: a MIDI data byte is 0..127 by construction and the
     * panel's keys are a fixed table. */
    if (note > 127u) note = 127u;
    /* Clamped for the same reason and to the same seven bits. A velocity of
     * zero is NOT special-cased into a note-off here: a 0x90 with d2 == 0 is
     * already routed to the note-off branch by drone.c, so a zero reaching
     * this far is a caller that meant a silent strike, and silently turning
     * it into a release would be the engine second-guessing the panel. */
    if (vel > 127u) vel = 127u;
    PushNote(NEV_NOTE_ON, voice, note, vel, stamp);
}

void Drone::NoteOff(uint8_t voice, uint32_t stamp)
{
    if (voice >= FM1_VOICES) return;
    PushNote(NEV_NOTE_OFF, voice, 0, 0, stamp);
}

void Drone::SetGate(uint8_t voice, uint8_t on, uint32_t stamp)
{
    if (voice >= FM1_VOICES) return;
    PushNote(NEV_GATE, voice, on ? 1u : 0u, 0, stamp);
}

void Drone::Strike(uint8_t voice, uint32_t stamp)
{
    if (voice >= FM1_VOICES) return;
    PushNote(NEV_STRIKE, voice, 0, 0, stamp);
}

/* --- notes: the interrupt's half -------------------------------------------
 *
 * Every one of these bodies is the code that used to run in the main loop,
 * moved and otherwise unchanged. The ONE thing that moved with it rather
 * than staying behind is SetGate's edge test, which has to be here now: it
 * compares against v_[].gate, and v_[].gate is on this side of the seam.
 */
/* The audio-rate half of a note event, as bits.
 *
 * Three of them, because there are exactly three things in ApplyNote that
 * decide WHEN a note is heard rather than WHAT it is: open the envelope
 * gate, close it, and excite the oscillator. Everything else a note does --
 * pitch, velocity, the strike counter, the random draws -- is read by the
 * block prologue and has to stay there. */
enum { NA_NONE = 0u, NA_GATE = 1u, NA_GATEV = 2u, NA_STRIKE = 4u };

void Drone::ApplyNoteAud(uint8_t voice, uint8_t act)
{
    DroneVoice &d = v_[voice];
    if (act & NA_GATE)   fm1_env_gate(&d.env, (uint8_t)((act & NA_GATEV) ? 1u : 0u));
    if (act & NA_STRIKE) d.OscStrike();
}

uint8_t Drone::ApplyNoteCtl(uint32_t e)
{
    uint8_t kind  = (uint8_t)((e >> 10) & 7u);
    uint8_t voice = (uint8_t)((e >>  7) & 7u);
    uint8_t arg   = (uint8_t)(e & 127u);
    uint8_t vel   = (uint8_t)((e >> 13) & 127u);
    DroneVoice &d = v_[voice];

    switch (kind) {
    case NEV_NOTE_ON: {
        /* WAS THIS VOICE ALREADY SOUNDING? Read before d.gate is written,
         * because that one bit is the whole of what LEGATO and SLIDE mean:
         * a note that overlaps the one before it is played differently from
         * a note that starts out of silence. The mode is per voice and
         * lives beside the channel map, so a latched bed and a lead that
         * slides can be two voices of the same patch. */
        const uint8_t nmode  = NoteMode(voice);
        const uint8_t lapped = d.gate;
        /* LEGATO: move the pitch and nothing else. No strike, so a plucked
         * Braids shape is not re-plucked; no gate, so the envelope keeps
         * running rather than restarting its attack (fm1_env_gate always
         * restarts -- it has no edge test, by design). */
        const uint8_t legato = (uint8_t)(lapped && nmode != NM_RETRIG);
        /* SLIDE glides INTO an overlapping note only. A note from silence
         * jumps, which is the difference between a slide and a portamento
         * that swoops up to the first thing you play. */
        d.glide_skip = (uint8_t)(nmode == NM_SLIDE && !lapped);

        d.note = (int16_t)arg;
        /* SAMPLED HERE, with the note, which is the whole contract of
         * MD_SRC_VEL: the matrix reads it in the block prologue a few lines
         * further down Render, so a velocity written in the producer would
         * be visible to the matrix a block EARLY -- paired with the previous
         * note. Written on NEV_NOTE_ON and on no other kind, for the reason
         * `strikes` below is: a mute, a solo or a re-strike is not a note
         * and carries no velocity to speak of. */
        d.vel  = vel;
        d.gate = 1;
        /* THE NOTE AS AN EVENT, for everything that cannot see one in the
         * gate. Bumped here and nowhere else: NEV_NOTE_ON is the only kind
         * that means "a note was struck", which is exactly what NEV_GATE
         * below does NOT mean -- a mute or a solo moves the gate without a
         * note existing.
         *
         * The counter is bumped in the DRAIN, not in NoteOn, and it has to
         * be: the modulation envelopes compare against it in the block
         * prologue a few lines further down Render, so a note that arrived
         * during the previous block must be visible to them on exactly the
         * block it is applied to and not a block early. Two notes to the
         * same voice inside one window are two entries and so two bumps --
         * the envelope sees one restart, which is what the counter's own
         * comment in fm1_drone.h already promises for that case. */
        /* NOT ON A LEGATO NOTE, and this is the half of legato that is easy
         * to forget: `strikes` is what the four modulation envelopes compare
         * against to find a new note, so bumping it here would restart every
         * one of them while the VCA envelope sailed on. Legato that
         * retriggers the filter envelope is not legato. */
        if (!legato) d.strikes++;
        /* THE NOTE'S RANDOM, drawn HERE -- in the drain, on NEV_NOTE_ON, one
         * line below the strike counter and for exactly the same reason.
         * This is the note-on EDGE: a note repeated at the same pitch takes
         * this branch again and draws a new value, which is the whole
         * behaviour the source exists for and the thing a gate level could
         * never give. The matrix reads nrnd/nrndq in ModBlock a few lines
         * further down Render, so a value drawn here is in force on exactly
         * the block its note is applied to -- not a block early, which is
         * what drawing in the producer would have given. */
        if (!legato) NoteRandomDraw(d);
        /* A voice that has never sounded has nowhere to glide FROM, and
         * sliding up from note 0 on the first keypress is not portamento,
         * it is a swoop nobody asked for. */
        if (!d.pitch_now) d.pitch_now = d.pitch_base;
        /* ApplyPitch where fm1_env_gate used to be, and the swap is safe
         * because the two share no state: ApplyPitch writes pitch_base, the
         * oscillator's pitch, the filter keys and the slot keys, and
         * touches the envelope at no point. The gate and the strike leave
         * here as NA_* bits so the renderer can place them. */
        ApplyPitch(voice);
        /* The pitch has already moved by the time this returns. A legato
         * note has nothing else to do, so it asks the renderer for nothing:
         * no gate edge, no strike. */
        if (legato) return 0;
        return (uint8_t)(NA_GATE | NA_GATEV | NA_STRIKE);
    }

    case NEV_NOTE_OFF:
        d.gate = 0;
        return NA_GATE;

    case NEV_GATE:
        /* ONLY ON AN EDGE.
         *
         * apply_gates() in the firmware loops all the voices and calls
         * SetGate for each on every key press, every MUTE and every SOLO --
         * so an unconditional gate restarted the ATTACK of the voices you
         * did not touch, every time you touched one.
         *
         * It is silent at the shipped default because SUSTAIN is 127: the
         * level is already at the top, so the step is zero and the stage
         * machine falls straight through. Lower SUSTAIN -- the most ordinary
         * thing anyone does with an AHDSR -- and the whole bed swells and
         * decays on every keypress. With a long attack that is a
         * thirty-second swell on voices nobody asked to retrigger, and no
         * way for the player to avoid it except to leave SUSTAIN at 127,
         * which disables HOLD and DECAY as well.
         *
         * Re-gating to the state it already holds is not a gesture.
         *
         * Tested HERE and not in SetGate, because the gate it tests is
         * written on this side. That also keeps the test honest across the
         * seam: a NoteOn queued ahead of apply_gates' SetGate(v, 1) has
         * already raised the gate by the time this runs, so the SetGate is
         * the no-op it has always been -- where a producer-side test would
         * have had to guess at state it could not see. */
        if (d.gate == arg) return NA_NONE;
        d.gate = arg;
        return (uint8_t)(NA_GATE | (arg ? NA_GATEV : 0u));

    default:    /* NEV_STRIKE */
        return NA_STRIKE;
    }
}

/* WHAT THE DRAIN COSTS WITH NOTHING QUEUED, which is the case on all but a
 * handful of blocks: two halfword loads, one compare, one not-taken branch.
 * Five instructions against a block of 1,393,152. There is no scan, nothing
 * proportional to FM1_NQ and nothing proportional to the voice count -- an
 * empty queue is nq_r_ == nq_w_ and that is the whole test. */
void Drone::DrainNotes(uint32_t chunk)
{
    while (nq_r_ != nq_w_) {
        uint32_t e, off;
        uint8_t  act, voice;

        /* THE INDEX, THEN WHAT IT NAMES -- the matching half of PushNote's
         * publish. Without it the compiler may hoist the nq_[] load above
         * the nq_w_ load and apply a halfword the main loop had not
         * finished storing. */
        FM1_PUBLISH();
        e = nq_[nq_r_ & FM1_NQ_MASK];
        nq_r_ = (uint16_t)(nq_r_ + 1u);

        act = ApplyNoteCtl(e);
        if (!act) continue;                 /* a gate that was already there */

        voice = (uint8_t)((e >> 7) & 7u);
        {
            DroneVoice &d = v_[voice];

            /* WHERE IN THE BLOCK. The event's stamp minus the stamp the
             * PREVIOUS block started at, which is the block it arrived
             * during -- see fm1_clock.h for why that difference is the same
             * fraction of THIS block.
             *
             * A difference at or past the block is an event that is already
             * more than a block old: the main loop was held up, by a
             * repaint or by a flash write, and the note is late rather than
             * early. Those go to ZERO -- applied as soon as possible --
             * because delaying a late note further is the one thing nobody
             * could want. It is also what every event got before this
             * existed, so the stalled case degrades to the old behaviour
             * exactly. */
            off = fm1_stamp_frames(e >> 20, blk_stamp_prev_ >> FM1_STAMP_SHIFT);
            if (off >= chunk) off = 0;

            if (off == 0) { ApplyNoteAud(voice, act); continue; }

            /* NEVER BACKWARDS. Two stamps can land out of order -- a 10 kHz
             * poll and a main-loop enqueue are different clocks' worth of
             * jitter on the same timeline -- and the one thing this must not
             * do is reorder what the player did. An offset behind the last
             * one recorded is pulled forward to it: the pair then lands on
             * the same sample, in queue order, which is the old behaviour
             * for that pair and nothing worse. */
            if (d.nev && (uint32_t)(d.ev[d.nev - 1] >> 3) > off)
                off = (uint32_t)(d.ev[d.nev - 1] >> 3);

            /* Full: the oldest gives up its offset so this one can keep
             * its own. See FM1_NEV in fm1_drone.h -- nothing is dropped and
             * nothing is reordered, the forced-out event merely lands where
             * every event used to. */
            if (d.nev >= FM1_NEV) {
                ApplyNoteAud(voice, (uint8_t)(d.ev[0] & 7u));
                for (uint8_t k = 1; k < FM1_NEV; k++) d.ev[k - 1] = d.ev[k];
                d.nev--;
            }
            d.ev[d.nev++] = (uint16_t)((off << 3) | act);
        }
    }
}

void Drone::SetParam(uint8_t voice, uint8_t param, uint8_t value)
{
    if (voice >= FM1_VOICES || param >= NPARAM) return;
    if (value > FM1_PDEF[param].max) value = FM1_PDEF[param].max;

    DroneVoice &d = v_[voice];
    /* THE COARSE BYTE, not the whole Q8 word, and the FRACTION SURVIVES.
     *
     * This arrives from a 7-bit CC, which carries no fraction -- so writing
     * `value << 8` DESTROYED whatever sub-step the player had dialled in
     * with SHIFT. Worse, the old guard compared the full Q8 target, so a
     * CC equal to the coarse byte already in force did not even look
     * unchanged: it fell through and wiped the fraction. A DAW re-emitting
     * its state on transport start, or a flat automation lane, silently
     * erased every fine edit in the patch.
     *
     * Comparing the BYTE makes a re-sent identical CC a true no-op, and
     * carrying the fraction across a real change means a controller sweep
     * moves the knob without quantising the player's offset away -- the
     * coarse gesture and the fine one are independent, which is the whole
     * premise of having both. Clamped, because max<<8 plus a fraction is
     * past the top of the range. */
    if ((uint8_t)(d.tgt[param] >> 8) == value) return;
    {
        int32_t out = ((int32_t)value << 8) | (d.tgt[param] & 255);
        if (out > (int32_t)FM1_PDEF[param].max << 8)
            out = (int32_t)FM1_PDEF[param].max << 8;
        d.tgt[param] = (int16_t)out;

        /* A slewed parameter only gets a new destination here; SlewBlock
         * walks it there. Everything else is an enum with nowhere to slide
         * to, so it has to land in ONE step -- but not in THIS one.
         *
         * It used to call ApplyParam straight from here, which is the main
         * loop writing filter stages and slot state with the audio
         * interrupt free to preempt mid-structure; see the PENDING APPLIES
         * comment in fm1_drone.h. All that happens here now is a bit, and
         * Render lands the value at the top of the next block.
         *
         * THE ACCUMULATOR STILL MOVES HERE, and it has to. SlewBlock walks
         * anything whose acc is behind its tgt, with no idea whether the
         * parameter is an enum -- leaving acc behind would hand the enum
         * straight back to the slew the moment the drain was held up by
         * its budget, and walking an enum is the fault this engine already
         * fixed once. It is a halfword store to a word nothing reads until
         * the drain, so it costs nothing and races with nothing. */
        if (!fm1_param_is_smoothed(param)) {
            d.acc[param] = (int16_t)out;
            MarkParam(voice, param);
        }
    }
}

void Drone::ApplyParam(uint8_t voice, uint8_t param, uint8_t value)
{
    DroneVoice &d = v_[voice];
    /* A fine-capable parameter must NOT be skipped when its coarse byte is
     * unchanged -- that is the whole state a fine edit lives in. Everything
     * else still short-circuits, which is what keeps this cheap on the
     * hundred-odd parameters that have no fraction. */
    if (d.p[param] == value && !HasFine(param)) return;
    d.p[param] = value;

    switch (param) {
    case P_SHAPE:
        d.OscSetShape(value);
        break;
    case P_OCTAVE: case P_DETUNE:
        ApplyPitch(voice);
        break;

    /* CUT is just a cutoff now. It used to drive the comb's delay too, which
     * is why it went through ApplyPitch; the comb left with the resonators.
     *
     * From the ACCUMULATOR rather than the byte, in 1/128 semitone: acc is
     * Q8 of a 0..127 knob and the filter's unit is half that. Taking `value`
     * here would round the cutoff back to a whole semitone every block and
     * quietly undo both the fine edit and the smooth modulation. */
    case P_F1_CUT:
        fm1_filter_set_cut_p(&d.f[0], (int32_t)d.acc[P_F1_CUT] >> 1);
        break;
    case P_F2_CUT:
        fm1_filter_set_cut_p(&d.f[1], (int32_t)d.acc[P_F2_CUT] >> 1);
        break;

    case P_F1_TYPE: fm1_filter_set_mode(&d.f[0], value); break;
    case P_F2_TYPE: fm1_filter_set_mode(&d.f[1], value); break;

    case P_F1_POLE: fm1_filter_set_poles(&d.f[0], value); break;
    case P_F2_POLE: fm1_filter_set_poles(&d.f[1], value); break;

    case P_F1_RES:  fm1_filter_set_res(&d.f[0], value); break;
    case P_F2_RES:  fm1_filter_set_res(&d.f[1], value); break;
    case P_F1_MIX:  fm1_filter_set_mix(&d.f[0], value); break;
    case P_F2_MIX:  fm1_filter_set_mix(&d.f[1], value); break;

    case P_DRIVE:   d.drive_q12 = value ? fm1_drive_gain(value) : Q12_ONE; break;
    /* From the Q8 ACCUMULATOR, not the byte. These four carry a fine
     * fraction (HasFine), and a setter taking uint8_t would throw it away --
     * which is exactly what happened when they were added to the fine list
     * without this, giving SHIFT a gesture with no effect. */
    case P_ATTACK:  fm1_env_set_attack_q8(&d.env,  d.acc[P_ATTACK]);  break;
    case P_HOLD:    fm1_env_set_hold_q8(&d.env,    d.acc[P_HOLD]);    break;
    case P_DECAY:   fm1_env_set_decay_q8(&d.env,   d.acc[P_DECAY]);   break;
    case P_RELEASE: fm1_env_set_release_q8(&d.env, d.acc[P_RELEASE]); break;
    case P_SUSTAIN: fm1_env_set_sustain(&d.env, value); break;
    case P_ENV_MODE: fm1_env_set_mode(&d.env, value);   break;
    case P_ENV_ACRV: fm1_env_set_curve_a(&d.env, value); break;
    case P_ENV_RCRV: fm1_env_set_curve_r(&d.env, value); break;

    default:
        /* The insert slots, dispatched arithmetically like the EQ below. A
         * type change needs the key reapplied: a comb that has just become a
         * comb has no delay yet. */
        if (param >= P_SL_BASE && param < P_SL_BASE + FM1_SLOTS * P_SL_STRIDE) {
            uint8_t n = (uint8_t)((param - P_SL_BASE) / P_SL_STRIDE);
            fm1_slot_t *sl = &d.sl[n];
            switch ((param - P_SL_BASE) % P_SL_STRIDE) {
            case P_SL_TYPE: fm1_slot_set_type(sl, value); ApplyPitch(voice); break;
            /* From the accumulator: P1 carries a fine fraction (HasFine),
             * and the byte would throw it away. */
            case P_SL_P1:   fm1_slot_set_p1_q8(sl, d.acc[param]);
                            ApplyPitch(voice); break;
            case P_SL_P2:   fm1_slot_set_p2(sl, value);   break;
            case P_SL_MIX:  fm1_slot_set_mix(sl, value);  break;
            default: break;
            }
            break;
        }
        /* The EQ is a regular block of five-per-band, like the patchbay's
         * channels, so it is dispatched arithmetically rather than with
         * fifteen case labels. */
        if (param >= P_EQ_BASE && param < P_EQ_BASE + EQ_BANDS * P_EQ_STRIDE) {
            uint8_t band = (uint8_t)((param - P_EQ_BASE) / P_EQ_STRIDE);
            switch ((param - P_EQ_BASE) % P_EQ_STRIDE) {
            case P_EQ_MODE: fm1_eq_set_mode(&d.eq, band, value); break;
            /* From the accumulator: the band frequency carries a fine
             * fraction, and the byte would round it to the semitone. */
            case P_EQ_FRQ:  fm1_eq_set_freq_p(&d.eq, band,
                                              (int32_t)d.acc[param] >> 1); break;
            case P_EQ_GAIN: fm1_eq_set_gain(&d.eq, band, value); break;
            case P_EQ_RES:  fm1_eq_set_res(&d.eq, band, value);  break;
            case P_EQ_MIX:  fm1_eq_set_mix(&d.eq, band, value);  break;
            default: break;
            }
        }
        break;      /* anything else is read directly at render time */
    }
}

/* fm1_gparam_is_smoothed with the patchbay's slots resolved against the
 * channel's LIVE type. See the declaration in fm1_drone.h. */
int Drone::GSmoothed(fm1_gidx_t param) const
{
    if (param >= G_FX_BASE && param < G_LFO_BASE) {
        uint32_t off = (uint32_t)(param - G_FX_BASE) % G_FX_STRIDE;
        if (off >= (uint32_t)G_FX_P1) {
            uint8_t ch = (uint8_t)((param - G_FX_BASE) / G_FX_STRIDE);
            uint8_t slot = (uint8_t)(off - G_FX_P1);
            /* _live, not the plain predicate: a SYNCED delay's TIME selects
             * a note value rather than a duration, and slewing it walks the
             * delay through every division in between. The rule and the
             * measurement are in fm1_route.h, beside the kind table it
             * overrides. Sync is channel state, which is why this caller --
             * the one holding the rack -- is where it gets resolved. */
            return fm1_fx_slot_is_smoothed_live(
                       rack_.ch[ch].type, slot,
                       (uint8_t)(rack_.ch[ch].d_sync != 0u));
        }
    }
    return fm1_gparam_is_smoothed(param);
}

void Drone::SetGlobal(fm1_gidx_t param, uint8_t value)
{
    if (param >= NGPARAM) return;
    if (value > FM1_GDEF[param].max) value = FM1_GDEF[param].max;
    /* The coarse byte and a surviving fraction, exactly as SetParam above --
     * the globals reach the same 7-bit CCs and lost the same fine edits. */
    if ((uint8_t)(gtgt_[param] >> 8) == value) return;
    {
        int32_t out = ((int32_t)value << 8) | (gtgt_[param] & 255);
        if (out > (int32_t)FM1_GDEF[param].max << 8)
            out = (int32_t)FM1_GDEF[param].max << 8;
        gtgt_[param] = (int16_t)out;

        /* A bit rather than the apply, exactly as SetParam above: this is
         * the path a reverb ROOM, an FX TYPE and a filter SLOPE all take,
         * and every one of those applies rewrites a structure the audio
         * interrupt may be half way through reading. */
        if (!GSmoothed(param)) {
            gacc_[param] = (int16_t)out;
            MarkGlobal(param);
        }
    }
}

void Drone::ApplyGlobal(fm1_gidx_t param, uint8_t value)
{
    if (g_[param] == value) return;
    g_[param] = value;
    if (param == G_SPREAD)
        for (uint8_t v = 0; v < FM1_VOICES; v++) ApplyPitch(v);

    /* ONE chain, tested from the TOP down.
     *
     * Every test here is a lower bound, so each is true for all the blocks
     * above it -- G_MIX_BASE, G_EN_BASE and G_LFO_BASE are all >= G_FX_BASE.
     * The patchbay branch used to sit outside the chain and rely on the LFO
     * branch returning, which worked for exactly as long as the LFOs were
     * the only block above it: adding the mix buses and the envelopes sent
     * both of them into the patchbay as well, where `(param - G_FX_BASE) /
     * G_FX_STRIDE` indexed rack_.ch[] far off its end.
     *
     * Chained, the structure cannot be wrong again -- there is no
     * fall-through to forget a return for. */
    if (param >= G_MIX_BASE) {
        /* Handled where the buses are summed; nothing to push. */
    } else if (param >= G_EN_BASE) {
        uint8_t n    = (uint8_t)((param - G_EN_BASE) / G_EN_STRIDE);
        uint8_t what = (uint8_t)((param - G_EN_BASE) % G_EN_STRIDE);
        fm1_env_t *e = &menv_[n];
        switch (what) {
        /* From gacc_, like the voice envelope: these carry a fraction. */
        case G_EN_ATK:  fm1_env_set_attack_q8(e,  gacc_[param]); break;
        case G_EN_HOLD: fm1_env_set_hold_q8(e,    gacc_[param]); break;
        case G_EN_DEC:  fm1_env_set_decay_q8(e,   gacc_[param]); break;
        case G_EN_REL:  fm1_env_set_release_q8(e, gacc_[param]); break;
        case G_EN_SUS:  fm1_env_set_sustain(e, value); break;
        case G_EN_ACRV: fm1_env_set_curve_a(e, value); break;
        case G_EN_RCRV: fm1_env_set_curve_r(e, value); break;
        case G_EN_TRIG: menv_trig_[n] = value < ENT_NTRIG ? value : ENT_FREE; break;
        case G_EN_LOOP: menv_loop_[n] = value ? 1u : 0u; break;
        case G_EN_POL:  menv_pol_[n] = value < LFP_NPOL ? value : LFP_POS; break;
        default: break;
        }
    } else if (param >= G_LFO_BASE) {
        uint8_t n    = (uint8_t)((param - G_LFO_BASE) / G_LFO_STRIDE);
        uint8_t what = (uint8_t)((param - G_LFO_BASE) % G_LFO_STRIDE);
        fm1_lfo_t *l = &lfo_[n];
        switch (what) {
        /* RATE AND SYNC ARE ONE PAIR, exactly as the delay's TIME and SYNC
         * are (fm1_route.h): SYNC says WHETHER the clock is followed, RATE
         * says either the frequency or -- when it is -- WHICH subdivision.
         *
         * RATE USED TO BE IGNORED WHILE SYNCED, and the knob was genuinely
         * dead. It is not any more, and nothing was given up to do it: the
         * raw knob position still sits in gacc_, so sync going off hands
         * back the frequency that was there before rather than a default.
         *
         * l->sync != 0 IS "synced". It holds the subdivision when on and 0
         * when off, so a second flag could only ever disagree with it. */
        case G_LFO_RATE:
            if (l->sync) {
                uint32_t inc;
                l->sync = fm1_sy_from_knob(value);
                inc = fm1_lfo_sync_inc(lfo_fpq_q8_, l->sync);
                if (inc) fm1_lfo_set_inc(l, inc);
            } else {
                fm1_lfo_set_rate_q8(l, gacc_[param]);
            }
            break;
        case G_LFO_SYNC:
            if (fm1_fx_sync_on(value)) {
                uint32_t inc;
                /* The COARSE byte of the rate knob, which is what the
                 * subdivision is chosen by -- the Q8 fraction underneath
                 * is a frequency's worth of resolution and there are only
                 * thirteen divisions to land on. */
                l->sync = fm1_sy_from_knob(
                    (uint8_t)(gacc_[G_LFO(n, G_LFO_RATE)] >> 8));
                inc = fm1_lfo_sync_inc(lfo_fpq_q8_, l->sync);
                if (inc) fm1_lfo_set_inc(l, inc);
                /* No clock yet: keep whatever rate it has and take the
                 * subdivision on the first pulse. An instrument with
                 * nothing plugged in does not go silent or stop. */
            } else {
                l->sync = 0u;
                /* BACK TO THE KNOB, re-read rather than remembered. The
                 * accumulator has been tracking the player's turns all
                 * along -- including the ones that were choosing
                 * subdivisions a moment ago -- so it is the one place that
                 * knows where the control actually is. */
                fm1_lfo_set_rate_q8(l, gacc_[G_LFO(n, G_LFO_RATE)]);
            }
            break;
        case G_LFO_JIT:   fm1_lfo_set_jitter(l, value); break;
        case G_LFO_ENG:   fm1_lfo_set_energy(l, value); break;
        case G_LFO_POL:   fm1_lfo_set_pol(l, value);    break;
        case G_LFO_TRIG:  lfo_trig_[n] = value < ENT_NTRIG ? value : ENT_FREE;
                          break;
        case G_LFO_AMT:   fm1_lfo_set_amount(l, value); break;
        case G_LFO_PHASE: fm1_lfo_set_phase(l, value);  break;
        case G_LFO_MODE:  fm1_lfo_set_mode(l, value);   break;
        case G_LFO_SLEW:  fm1_lfo_set_slew(l, value);   break;
        default: break;
        }
    } else if (param >= G_FX_BASE) {
        uint8_t slot = (uint8_t)((param - G_FX_BASE) / G_FX_STRIDE);
        uint8_t what = (uint8_t)((param - G_FX_BASE) % G_FX_STRIDE);
        fx_chan_t *c = &rack_.ch[slot];
        if (what == G_FX_TYPE) {
            /* LAND ANYTHING STILL IN FLIGHT FIRST, on the type it was
             * dialled under. A slot that is a continuous control on the old
             * effect may be an enum on the new one -- slot 1 is a cutoff on
             * LOWPASS and ROOM on the reverb -- and GSmoothed is only asked
             * when the knob moves, not every block. Without this, a type
             * change mid-sweep leaves an accumulator walking through the new
             * effect's enum positions with nothing left to stop it.
             *
             * Before fx_rack_set_type, which replays c->p[] onto the new
             * type: landing afterwards would derive the new effect from a
             * half-slewed byte. */
            for (uint8_t k = 0; k < FM1_FX_NPARM; k++) {
                fm1_gidx_t q = (fm1_gidx_t)G_FX(slot, G_FX_P1 + k);
                if (gacc_[q] == gtgt_[q]) continue;
                gacc_[q] = gtgt_[q];
                ApplyGlobal(q, (uint8_t)(gtgt_[q] >> 8));
            }
            fx_rack_set_type(&rack_, slot, value);
        } else if (what >= G_FX_P1) {
            /* ONE OF THE SIXTEEN SLOTS. What it MEANS is the type's
             * business and not this function's: fx_chan_set_slot_q8 is the
             * single place that knows a slot is DAMP on a delay, SLOPE on a
             * filter and ROOM on a reverb.
             *
             * From gacc_ (Q8), so a slot carrying a fine value -- a cutoff,
             * a delay time -- keeps it instead of being rounded back to the
             * nearest knob step every block. */
            fx_chan_set_slot_q8(c, (uint8_t)(what - G_FX_P1), gacc_[param]);
        } else {
            /* The cable block: DEST then GAIN, four times, starting at
             * G_FX_DEST. Arithmetic rather than eight cases, because the
             * layout is the thing that defines them. */
            uint8_t o = (uint8_t)((what - G_FX_DEST) / 2u);
            if (o < FM1_NODE_OUTS) {
                if ((what - G_FX_DEST) & 1u) c->gain[o] = value;
                else if (value < DEST_NDEST) c->dest[o] = value;
            }
        }
    }
}

/* The TARGET, not the value in force. What the screen shows and what a patch
 * saves is what you asked for; a knob that read back a number crawling toward
 * where you put it would look broken, and a patch saved mid-slew would store
 * a value nobody chose. */
uint8_t Drone::GetParam(uint8_t voice, uint8_t param) const
{
    if (voice >= FM1_VOICES || param >= NPARAM) return 0;
    return (uint8_t)(v_[voice].tgt[param] >> 8);
}

uint8_t Drone::GetGlobal(fm1_gidx_t param) const
{
    if (param >= NGPARAM) return 0;
    return (uint8_t)(gtgt_[param] >> 8);
}

/* Which parameters carry their fine bits all the way to something audible.
 *
 * Only TIMBRE and COLOR today, and that is not a placeholder -- it is where
 * the resolution exists to be had. Braids takes those two as 0..32767, and
 * several shapes read far down the word: VOWEL picks its vowel from the top
 * four bits and BLENDS across the low twelve, so a coarse knob reaches 16 of
 * its 4096 blend positions.
 *
 * The filters deliberately did NOT, on the grounds that the tuning table
 * was indexed by whole MIDI notes, so seven bits was exactly its resolution
 * and a fine click would move nothing. Offering precision that changes
 * nothing is the same lie as a mislabelled knob, one step quieter.
 *
 * That reasoning no longer applies and the paragraph below says why: the
 * table interpolates within the semitone now (fm1_tpt_g, fm1_tpt.h). The
 * old table it named, fm1_svf_f[], has been deleted. */
int Drone::HasFine(uint8_t param)
{
    /* The filter cutoffs joined once the filter stopped rounding them. They
     * were excluded on the grounds that the tuning table was indexed by
     * whole MIDI notes and seven bits IS its resolution -- true of that
     * table, false of the filter that read it. The conclusion was wrong
     * because it looked at the table instead of at what reads it.
     *
     * Moot now in any case: fm1_tpt_g interpolates within the semitone. */
    /* The envelope times joined because seven bits is genuinely coarse over
     * a range this wide: fm1_env_a[] sweeps 0.4 ms to 32 s in 128 steps, so
     * one click near the top moves a swell by seconds. SUSTAIN is a level
     * rather than a time and gets no finer treatment; ENV MODE is an enum
     * and has nowhere to slide to. */
    /* The rule, since this list has twice been wrong in the same direction:
     * a parameter belongs here only if the ENGINE reads its Q8 accumulator
     * rather than its byte. Adding a name without doing that work gives
     * SHIFT a gesture with no effect, which is worse than not offering it.
     * dsp/tests/test_mix.cc asserts the behaviour for the envelope times,
     * not just the membership. */
    return param == P_TIMBRE || param == P_COLOR ||
           param == P_F1_CUT || param == P_F2_CUT ||
           param == P_ATTACK || param == P_HOLD ||
           param == P_DECAY  || param == P_RELEASE ||
           param == P_DETUNE ||
           param == P_SL(0, P_SL_P1) || param == P_SL(1, P_SL_P1) ||
           param == P_DRIFT_RATE ||
           param == P_EQ(0, P_EQ_FRQ) || param == P_EQ(1, P_EQ_FRQ) ||
           param == P_EQ(2, P_EQ_FRQ);
}

/* The shared body of both nudges: walk a Q8 target by `delta`, either in
 * fine steps or snapped to the coarse grid. */
static int32_t NudgeQ8(int32_t cur, int32_t delta, int snap, uint8_t max)
{
    int32_t out;

    if (!snap) {
        out = cur + delta;                      /* fine: one step is 1/256 */
    } else if (cur & 255) {
        /* Off the grid after a fine edit. Round IN THE DIRECTION OF TRAVEL
         * and spend one click doing it, so a coarse turn always both moves
         * and lands on the grid -- and exact centre, which is what OFF means
         * on every bipolar control, stays reachable. */
        int32_t base = delta > 0 ? (cur >> 8) + 1 : (cur >> 8);
        int32_t rest = delta > 0 ? delta - 1 : delta + 1;
        out = (base + rest) << 8;
    } else {
        out = ((cur >> 8) + delta) << 8;
    }

    if (out < 0) out = 0;
    if (out > (int32_t)max << 8) out = (int32_t)max << 8;
    return out;
}

uint8_t Drone::NudgeParam(uint8_t voice, uint8_t param, int32_t delta, int snap)
{
    if (voice >= FM1_VOICES || param >= NPARAM) return 0;
    {
        DroneVoice &d = v_[voice];
        int32_t out = NudgeQ8(d.tgt[param], delta, snap, FM1_PDEF[param].max);
        d.tgt[param] = (int16_t)out;
        /* An unslewed parameter has no accumulator walking it anywhere, so
         * it has to land in one step -- queued for the next block, the same
         * split SetParam makes and for the same reason. THIS is the path
         * the owner's report is about: "menu changes ... feels like the
         * main sample zapper" is an encoder, and an encoder arrives here. */
        if (!fm1_param_is_smoothed(param)) {
            d.acc[param] = (int16_t)out;
            MarkParam(voice, param);
        }
        return (uint8_t)(out >> 8);
    }
}

uint8_t Drone::NudgeGlobal(fm1_gidx_t param, int32_t delta, int snap)
{
    if (param >= NGPARAM) return 0;
    {
        int32_t out = NudgeQ8(gtgt_[param], delta, snap, FM1_GDEF[param].max);
        gtgt_[param] = (int16_t)out;
        if (!GSmoothed(param)) {
            gacc_[param] = (int16_t)out;
            MarkGlobal(param);
        }
        return (uint8_t)(out >> 8);
    }
}

/* Globals that carry a fraction, by the same rule as HasFine: only where
 * something reads gacc_ rather than the byte. */
/* EVERY BLOCK BOUNDED ABOVE AS WELL AS BELOW, which is the fix here.
 *
 * This used to end at `if (param >= G_LFO_BASE)` and apply the LFO's
 * eight-wide stride to EVERYTHING above it -- the envelopes, the mix buses,
 * all thirty-two matrix rows and OUT GAIN. Thirty-four globals claimed a
 * fraction and most were nonsense: G_EN1_LOOP, G_EN2_RCRV, G_MIX3_LEVEL and
 * sixteen matrix SOURCES, every one of them an enum or a byte-only level,
 * all offering SHIFT a sub-step on a control with whole positions only. The
 * stride was never wrong; it was just never stopped.
 *
 * Each block now ends where the next begins, so an index can only be
 * answered by the table it actually belongs to. */
int Drone::HasFineGlobal(fm1_gidx_t param)
{
    if (param < G_FX_BASE) return 0;

    if (param < G_LFO_BASE) {
        /* ONE SLOT, not two. Slot 1 is the type's first real control -- a
         * cutoff on the filters, a time on the delay, a rate on the chorus
         * -- and every setter it reaches takes Q8.
         *
         * Slot 2 was listed beside it and should not have been: BOTH its
         * consumers take the byte and nothing else. fx_lphp_set_res(c, v)
         * is handed the byte, and the delay's feedback is `p2 * 122 / 127`
         * off the byte, so the fraction was a gesture that moved nothing --
         * the exact failure the rule above this function names.
         *
         * Slot 0 is MIX and the rest are enums or coarse amounts. */
        uint32_t off = (uint32_t)(param - G_FX_BASE) % G_FX_STRIDE;
        return off == G_FX_P(2);
    }
    if (param < G_EN_BASE) {
        /* An LFO's RATE, from the same interpolated table the drift uses.
         * PHASE wraps and MODE is an enum; neither has a between. */
        uint32_t off = (uint32_t)(param - G_LFO_BASE) % G_LFO_STRIDE;
        return off == G_LFO_RATE;
    }
    if (param < G_MIX_BASE) {
        /* The modulation envelope's four TIMES, which ApplyGlobal pushes
         * through fm1_env_set_*_q8 from gacc_ -- the same reason the voice
         * envelope's times are in HasFine. Seven bits over 0.4 ms to 32 s
         * is genuinely coarse: one click near the top moves a swell by
         * seconds. SUSTAIN is a level, the curves are shaped by byte, and
         * TRIG and LOOP are switches.
         *
         * Fifteen of these sixteen were NOT offered a fraction before, even
         * though the engine has always read their accumulator: the LFO
         * stride happened to land on G_EN1_ATK and on nothing else useful. */
        uint32_t off = (uint32_t)(param - G_EN_BASE) % G_EN_STRIDE;
        return off == G_EN_ATK || off == G_EN_HOLD ||
               off == G_EN_DEC || off == G_EN_REL;
    }
    /* The mix buses, the matrix and OUT GAIN. Every one of them is read as
     * a byte at the point it is used, so there is nothing for a fraction to
     * reach. */
    return 0;
}

uint8_t Drone::GetFineGlobal(fm1_gidx_t param) const
{
    if (param >= NGPARAM) return 0;
    return (uint8_t)(gtgt_[param] & 255);
}

uint8_t Drone::GetFine(uint8_t voice, uint8_t param) const
{
    if (voice >= FM1_VOICES || param >= NPARAM) return 0;
    return (uint8_t)(v_[voice].tgt[param] & 255);
}

void Drone::SetFine(uint8_t voice, uint8_t param, uint8_t frac)
{
    if (voice >= FM1_VOICES || param >= NPARAM) return;
    {
        DroneVoice &d = v_[voice];
        int32_t out = ((int32_t)(d.tgt[param] >> 8) << 8) + frac;
        if (out > (int32_t)FM1_PDEF[param].max << 8)
            out = (int32_t)FM1_PDEF[param].max << 8;
        d.tgt[param] = (int16_t)out;
        if (!fm1_param_is_smoothed(param)) d.acc[param] = (int16_t)out;
    }
}

/* STILL DIRECT, AND STILL ALL AT ONCE, which is the answer to "what does
 * patch_apply do now".
 *
 * patch_apply (firmware/src/drone.c) writes all 308 globals and 62
 * parameters per voice and then calls this. Each of those Set calls only
 * raises a bit, so by the time it arrives the mask holds most of the engine
 * -- and draining that at two applies a block would take 278 blocks, 1.6
 * seconds of a patch arriving in pieces. So this lands everything itself
 * and clears the mask behind it: a patch load costs exactly what it cost
 * before, zero blocks of draining.
 *
 * It stays on the main loop's side of the seam, and that is a DELIBERATE
 * limit rather than an oversight. A patch load is already a discontinuity
 * -- every voice is re-noted and re-gated around it -- so the one block it
 * can corrupt is a block nobody is listening to for continuity. Closing it
 * properly means suspending the render across the load, which is a change
 * to the firmware's audio path and not to this file. */
void Drone::SnapParams()
{
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        DroneVoice &d = v_[v];
        for (uint8_t i = 0; i < NPARAM; i++) {
            d.acc[i] = d.tgt[i];
            ApplyParam(v, i, (uint8_t)(d.tgt[i] >> 8));
        }
    }
    for (fm1_gidx_t i = 0; i < NGPARAM; i++) {
        gacc_[i] = gtgt_[i];
        ApplyGlobal(i, (uint8_t)(gtgt_[i] >> 8));
    }
    /* Everything is in force, so nothing is owed. Leaving the bits set
     * would make the next block re-apply a few hundred parameters that
     * already hold their values -- harmless, but it would spend the
     * budget for the first hundred blocks after every patch load. */
    for (uint32_t w = 0; w < FM1_PEND_W; w++) pend_[w] = 0;
}

/* --- the drain -------------------------------------------------------------
 *
 * The other end of SetParam / SetGlobal / NudgeParam / NudgeGlobal. Runs at
 * the top of every block, inside the audio interrupt, and is the ONLY place
 * an enum-valued parameter reaches the DSP.
 *
 * WHAT IT COSTS WITH NOTHING PENDING, which is the common case by a very
 * long way -- a knob is turned for a second or two and then the instrument
 * is played for minutes: sixteen word loads, sixteen compares against zero
 * and sixteen not-taken branches, plus the loop. Call it fifty instructions
 * against a block of 1,393,152, which is 0.004%, or about a thousandth of
 * what SlewBlock beside it already spends walking its 246 accumulators.
 * There is no allocation, no scan of the parameter space and no work
 * proportional to NGPARAM unless a bit is actually set.
 */
void Drone::DrainPending()
{
    uint32_t budget = FM1_APPLY_PER_BLOCK;
    uint32_t n;

    for (n = 0; n < FM1_PEND_W; n++) {
        /* From where the last drain stopped, wrapping once: see pend_cur_. */
        uint32_t w = pend_cur_ + n;
        uint32_t bits, k, base;
        uint8_t  v;

        if (w >= FM1_PEND_W) w -= FM1_PEND_W;

        bits = pend_[w];
        if (!bits) continue;            /* the idle path: one load, one test */

        /* THE WORD, THEN WHAT IT NAMES. The producer wrote the target,
         * published, then set this bit; reading the bit first and the
         * target second is the matching half. Without this the compiler is
         * free to hoist the tgt[] load above the pend_[] load, which would
         * let a drain apply a value the main loop had not finished writing
         * -- the same race in the other direction. */
        FM1_PUBLISH();

        if (w < (uint32_t)FM1_VOICES * FM1_PEND_VW) {
            v    = (uint8_t)(w / FM1_PEND_VW);
            base = (w % FM1_PEND_VW) * 32u;
            for (k = 0; k < 32u; k++) {
                uint32_t i = base + k;
                if (i >= NPARAM) break;
                if (!(bits & (1u << k))) continue;
                if (!budget) break;
                bits &= ~(1u << k);
                v_[v].acc[i] = v_[v].tgt[i];
                ApplyParam(v, (uint8_t)i, (uint8_t)(v_[v].tgt[i] >> 8));
                budget--;
            }
        } else {
            base = (w - (uint32_t)FM1_VOICES * FM1_PEND_VW) * 32u;
            for (k = 0; k < 32u; k++) {
                fm1_gidx_t i = (fm1_gidx_t)(base + k);
                if (i >= NGPARAM) break;
                if (!(bits & (1u << k))) continue;
                if (!budget) break;
                bits &= ~(1u << k);
                gacc_[i] = gtgt_[i];
                ApplyGlobal(i, (uint8_t)(gtgt_[i] >> 8));
                budget--;
            }
        }

        /* Written back once, after the applies: nothing can observe this
         * word in between, because the main loop cannot run inside the
         * interrupt that is running this. */
        pend_[w] = bits;

        if (!budget) {
            /* Out of budget with work left. Resume HERE next block -- at
             * this word, not after it -- so the rest of it is applied
             * before anything behind it in the rotation. Nothing has been
             * dropped: a bit left set is a parameter still owed. */
            pend_cur_ = (uint8_t)w;
            return;
        }
    }
    /* Nothing is owed any more, so the rotation has no one to be fair to:
     * back to the top, where the common case costs one load per word. */
    pend_cur_ = 0;
}

/* One slew step for everything in flight, once per block.
 *
 * The snap is not an optimisation, it is what makes the slew terminate. A
 * one-pole approaches asymptotically: `(t - s) >> 3` rounds to zero once the
 * gap is under eight, so without a snap the last fraction never lands and
 * every slewed parameter sits permanently just short of where it was put --
 * quietly flat, quietly dark, quietly quiet. It would also be invisible from
 * outside, because GetParam returns the target.
 *
 * Snapping a whole step early rather than at the stall point costs nothing
 * audible and saves the 36 blocks of tail where the value is already
 * finished. Same lesson as the envelope (SIGNAL_PATH.md section 8): watch the
 * step, not the distance.
 */
static inline int32_t slew_step(int32_t s, int32_t t)
{
    int32_t gap = t - s;
    if (gap < 0) gap = -gap;
    if (gap < FM1_SLEW_SNAP) return t;
    return s + ((t - s) >> FM1_SLEW_SHIFT);
}

void Drone::SlewBlock()
{
    for (uint8_t v = 0; v < FM1_VOICES; v++) {
        DroneVoice &d = v_[v];
        for (uint8_t i = 0; i < NPARAM; i++) {
            int32_t t = (int32_t)d.tgt[i];
            int32_t s = d.acc[i];

            if (s == t) continue;               /* settled: one compare */
            s = slew_step(s, t);
            d.acc[i] = (int16_t)s;
            ApplyParam(v, i, (uint8_t)(s >> 8));
        }
    }

    for (fm1_gidx_t i = 0; i < NGPARAM; i++) {
        int32_t t = (int32_t)gtgt_[i];
        int32_t s = gacc_[i];

        if (s == t) continue;
        s = slew_step(s, t);
        gacc_[i] = (int16_t)s;
        ApplyGlobal(i, (uint8_t)(s >> 8));
    }
}

/* --- the modulation matrix ------------------------------------------------
 *
 * One source, read at FULL depth and in Q15. The AMOUNT knob and the CURVE
 * are applied by the caller, because a slot's curve has to shape the source
 * before the depth scales it -- curve-then-scale and scale-then-curve are
 * different functions for everything except LIN.
 *
 * `vi` picks whose DRIFT and whose VCA envelope. Those are the only two
 * per-voice sources; everything else ignores it. */
int32_t Drone::ModSrc(uint8_t src, uint8_t vi) const
{
    if (src == MD_SRC_NONE || src >= MD_SRC_COUNT) return 0;

    /* The voice's own drift, which is why this takes a voice index at all:
     * every voice has a different one, so one slot aimed at ALL VOICES gives
     * three unrelated wanders where an LFO through the same slot gives one
     * shared movement. */
    if (src == MD_SRC_DRIFT)
        return v_[vi].drift_now;

    /* The voice's own envelope, read where the LFOs are read: once per block.
     * Per-sample would be the obvious thing and is wrong here -- these
     * destinations are block-rate by construction (a filter coefficient, a
     * pan gain), so sampling the envelope faster than the thing it drives
     * would only cost cycles.
     *
     * Q24 down to Q15. UNIPOLAR: 0..32767 rather than +-32767, because an
     * envelope has no negative half -- a positive amount opens, a negative
     * one closes. */
    if (src == MD_SRC_ENV) {
        int32_t lv = v_[vi].env.level >> (FM1_ENV_BITS - 15);   /* 0..32768 */
        return lv > 32767 ? 32767 : lv;
    }

    /* One of the four modulation envelopes. Global, so every voice sees the
     * same shape -- which is the point: an envelope that opens all three
     * filters together is a gesture, where three independent ones are three
     * voices doing their own thing (that is what DRIFT is for). */
    if (src >= MD_SRC_EN1 && src < MD_SRC_EN1 + FM1_MOD_ENVS)
        return menv_out_[src - MD_SRC_EN1];

    /* THE NOTE'S OWN TWO SOURCES. Per-voice like DRIFT and the VCA envelope,
     * and for the stronger reason: a velocity belongs to a note, and a note
     * belongs to a voice. One row aimed at ALL VOICES gives each voice its
     * own last velocity rather than three copies of voice 1's.
     *
     * Neither is read from a running accumulator and neither has a rate.
     * They step at the note and are constant between notes, which is what
     * "sampled and held" means and is exactly why a key-tracked cutoff lands
     * with the note instead of gliding into it. */
    if (src == MD_SRC_VEL)
        return MD_VEL_Q15(v_[vi].vel);          /* unipolar, 0..32766 */

    if (src == MD_SRC_KEY) {
        /* Bipolar about MD_KEY_CENTRE. The clamp is reachable: the top of
         * the MIDI range is 67 semitones above C4 and full scale is 64, so
         * the last three and a bit octaves of an 88-key controller would
         * otherwise wrap the Q15. */
        int32_t k = MD_KEY_Q15(v_[vi].note);
        if (k >  32767) k =  32767;
        if (k < -32767) k = -32767;
        return k;
    }

    /* THE NOTE'S RANDOM, continuous and quantised. Per-voice for the same
     * reason VEL and KEY are: the draw belongs to a note and a note belongs
     * to a voice, so one row aimed at ALL VOICES gives three unrelated
     * randoms rather than three copies of voice 1's.
     *
     * A plain field read. There is no accumulator here and no rate -- the
     * value was written once, in the drain, on the note-on edge, and is a
     * constant until the next note. That is what makes it a random rather
     * than a very short LFO. */
    if (src == MD_SRC_RND)  return v_[vi].nrnd;
    if (src == MD_SRC_RNDQ) return v_[vi].nrndq;

    /* THE FOUR MACRO KNOBS. Global, and read straight out of the parameter
     * table -- there is no state and nothing to advance, because the thing
     * generating this source is a hand.
     *
     * From g_[], the byte, rather than from gacc_[]: a macro has no slew
     * worth reading here. What the player feels as smooth is the matrix
     * row's own path, and if a macro ever wants slewing it should get it
     * the way every other global does, in the slew pass, rather than by a
     * special case at the one site that reads it.
     *
     * 258 is the same unipolar scale VEL uses -- 127 * 258 = 32766, one
     * short of full scale, monotonic, and no division. */
    if (src >= MD_SRC_MACRO1 && src <= MD_SRC_MACRO4)
        return (int16_t)MD_VEL_Q15(g_[G_MACRO1 + (src - MD_SRC_MACRO1)]);

    return lfo_out_[src - 1];
}

/* Shape a Q15 bipolar source. See the MC_* comment in fm1_params.h for why
 * these six and not others.
 *
 * Everything here is a 32-bit multiply and a shift: no division, no table.
 * At thirty-two slots a block that is the whole cost of the curve feature,
 * and it is why a curve is per-slot rather than a global setting. */
static inline int32_t fm1_mod_curve(uint8_t crv, int32_t x)
{
    int32_t a;

    switch (crv) {
    case MC_LIN:
    default:
        return x;

    /* x|x| in Q15. Keeps the sign, squares the magnitude: half travel gives
     * a quarter of the swing, so the centre of the knob is fine and the ends
     * are steep. */
    case MC_EXP:
        a = x < 0 ? -x : x;
        a = (int32_t)(((int64_t)a * a) >> 15);
        return x < 0 ? -a : a;

    /* The mirror of EXP: 1-(1-|x|)^2, which rises fast off zero and flattens
     * at the top. Not a logarithm; the name is what synths have always
     * called this side of the pair. */
    case MC_LOG:
        a = x < 0 ? -x : x;
        a = 32767 - a;
        a = 32767 - (int32_t)(((int64_t)a * a) >> 15);
        return x < 0 ? -a : a;

    /* Smoothstep on the magnitude: 3a^2 - 2a^3. Zero slope at both ends, so
     * a triangle arrives with rounded corners and a square with a ramp. */
    case MC_S: {
        int32_t s;
        a = x < 0 ? -x : x;
        s = (int32_t)(((int64_t)a * a) >> 15);            /* a^2   */
        s = 3 * s - (int32_t)(((int64_t)s * a) >> 14);    /* 3a^2 - 2a^3 */
        if (s > 32767) s = 32767;
        if (s < 0)     s = 0;
        return x < 0 ? -s : s;
    }

    /* Fold a bipolar source into 0..+1. The one thing an AMOUNT knob cannot
     * do: it scales the swing and cannot move its centre, so without this an
     * LFO always closes a filter as much as it opens one. */
    case MC_UNI:
        return (x + 32767) >> 1;

    /* Rectify. The source arrives at twice its rate with its own shape --
     * also unreachable with an amount alone. */
    case MC_ABS:
        return x < 0 ? -x : x;
    }
}

/* Evaluate every slot into the accumulators. Once per block, before any
 * voice renders.
 *
 * The whole matrix is here, which is the point: thirty-two rows of
 * arithmetic in one place, instead of a routing decision at every use site.
 * A slot that is unrouted costs two compares and nothing else, so an empty
 * matrix -- which is what a new patch is -- is very nearly free. */
void Drone::ModBlock()
{
    uint8_t s, v, k;

    for (v = 0; v < FM1_VOICES; v++)
        for (k = 0; k < MD_NDEST; k++) v_[v].mod[k] = 0;
    for (k = 0; k < FM1_GMOD_N; k++) gmod_[k] = 0;

    for (s = 0; s < FM1_MD_SLOTS; s++) {
        /* A GLOBAL INDEX, so fm1_gidx_t. Slot 20 starts at 259 and a
         * uint8_t made that 3 -- G_FX1_TYPE -- so the top twelve rows read
         * their source, target and amount out of the effect patchbay. */
        const fm1_gidx_t base = G_MD(s, 0);
        uint8_t src = g_[base + G_MD_SRC];
        uint8_t tgt = g_[base + G_MD_TGT];
        uint8_t crv;
        int32_t amt;
        fm1_modtgt_t t;

        /* The two ways a row is silent, both one compare. A row with no
         * source and a row with no target are equally dead, and a new patch
         * is thirty-two of them. */
        if (src == MD_SRC_NONE || tgt == MT_NONE) continue;

        /* AMOUNT is bipolar about 64 and SLEWED, so it is read from gacc_
         * (Q8) rather than from the byte: turning the knob on a routed slot
         * must not step the destination. >> 8 puts it back in knob units.
         *
         * The third way a row is silent -- plugged in at the centre detent.
         * Costs one more compare and saves the whole slot. */
        amt = ((int32_t)gacc_[base + G_MD_AMT] >> 8) - 64;
        if (amt == 0) continue;

        crv = g_[base + G_MD_CRV];
        t   = fm1_modtgt_decode(tgt);

        if (t.cat == MTC_VOICE || t.cat == MTC_ALL) {
            /* ALL is not a fourth voice: it runs the SAME row once per
             * voice, re-reading the source each time. That is what keeps
             * DRIFT -> ALL PITCH three independent wanders instead of three
             * copies of voice 1's. */
            uint8_t v0 = t.cat == MTC_ALL ? 0 : t.inst;
            uint8_t v1 = t.cat == MTC_ALL ? FM1_VOICES : (uint8_t)(t.inst + 1);
            if (v0 >= FM1_VOICES) continue;
            for (v = v0; v < v1; v++) {
                int32_t x = fm1_mod_curve(crv, ModSrc(src, v));
                /* x is Q15 and amt is -64..+63, so >> 6 lands back in Q15 --
                 * the same scaling every destination has always assumed.
                 * Summed, not assigned: two slots aimed at one destination
                 * add, which is what makes a matrix a matrix. */
                int32_t a = (int32_t)v_[v].mod[t.sub] + ((x * amt) >> 6);
                if (a >  32767) a =  32767;
                if (a < -32767) a = -32767;
                v_[v].mod[t.sub] = (int16_t)a;
            }
        } else {
            /* A global target. DRIFT and VCA have no voice to belong to
             * here, so they read voice 1's -- stated rather than forbidden,
             * because "the first voice's envelope opens the reverb" is a
             * patch somebody will want and refusing it buys nothing. */
            int32_t x = fm1_mod_curve(crv, ModSrc(src, 0));
            int32_t a = (int32_t)gmod_[tgt - FM1_GMOD_BASE] + ((x * amt) >> 6);
            if (a >  32767) a =  32767;
            if (a < -32767) a = -32767;
            gmod_[tgt - FM1_GMOD_BASE] = (int16_t)a;
        }
    }

    ModPushGlobals();
}

/* BASE PLUS MODULATION, CLAMPED INTO THE CONTROL'S OWN RANGE. Q8 in, Q8
 * out; `m` is the accumulator's Q15 and +-64 knob steps is +-(64 << 8).
 *
 * THE CLAMP IS THE FEEDBACK BOUND, and it is not decoration now that a
 * modulator can be a destination. Before this, every global target was an
 * effect parameter or a level -- a dead end, read by something that did not
 * feed the matrix back. A modulator is not a dead end: LFO1 -> LFO1 AMT is
 * a cycle, and `fm1_lfo_block` finishes with
 *
 *     (q15_t)((v * (int32_t)l->amount) >> 7)
 *
 * so an amount above 127 is a round-trip gain above one AND an int16 cast
 * that wraps to the opposite rail. Clamped at the control's maximum, the
 * loop gain is at most one and every state the cycle can reach is a state
 * the knob could have been put in by hand.
 *
 * The other half of the bound is structural and costs nothing: ModBlock
 * runs AFTER every modulator has produced this block's value, so a push
 * can only be seen by the next block. There is no within-block iteration
 * anywhere in the matrix, so a cycle is a 172 Hz recurrence over a finite
 * set of knob positions, not an algebraic loop to be solved.
 *
 * The maximum is read from the control's own descriptor rather than written
 * as 127. Recurring bug family 12 is a literal maximum beside a table that
 * grew; a clamp is the same hazard pointed the other way.
 *
 * Taken by value, not by parameter index, so the one expression serves both
 * the global table and the voice table -- a VCA target's base lives in
 * DroneVoice::acc[]. */
static inline int32_t fm1_mod_push_q8(int32_t base_q8, uint8_t max, int32_t m)
{
    int32_t x  = base_q8 + ((m * (64 << 8)) >> 15);
    int32_t hi = (int32_t)max << 8;
    if (x < 0)  x = 0;
    if (x > hi) x = hi;
    return x;
}

/* A global destination does not sit in a variable the renderer reads. An
 * effect parameter reaches the DSP through a setter that recomputes a
 * coefficient, a delay length or a reverb's decay -- so the matrix has to
 * call that setter, every block, with base + modulation.
 *
 * Which is why the voice half and the global half are not one loop. */
void Drone::ModPushGlobals()
{
    uint8_t i;

    for (i = 0; i < FM1_GMOD_N; i++) {
        uint8_t t = (uint8_t)(FM1_GMOD_BASE + i);
        fm1_modtgt_t d;
        int32_t m = gmod_[i];

        /* Nothing routed here and nothing routed here LAST block either.
         * The second half is what puts a destination back: a slot that is
         * unplugged mid-sweep stops being pushed, and without this the
         * parameter stays frozen at whatever the source was passing through
         * -- a reverb stuck at a decay nobody chose, which reads as the
         * patch having been corrupted rather than as a row being removed. */
        if (m == 0 && !gmod_live_[i]) continue;
        gmod_live_[i] = m != 0;

        d = fm1_modtgt_decode(t);
        if (d.cat == MTC_FX) {
            /* Q8 throughout, from gacc_ rather than the byte, so a modulated
             * effect keeps the fine value it was tuned to instead of being
             * rounded to the nearest knob step every block. +-64 knob steps
             * of modulation is +-(64 << 8) here. */
            /* THE SAME SLOT INDEX ON BOTH SIDES, which it was not.
             *
             * The read has always been G_FX_P1 + d.sub, so d.sub IS the slot
             * number. The write was a three-case switch that ran one place
             * along it -- sub 0 called fx_chan_set_p1_q8, which is SLOT 1 --
             * so every FX row read one slot's knob and pushed it into the
             * next slot's parameter. The target the screen called "P1" read
             * MIX and moved the cutoff; "MIX" read the cutoff and moved the
             * mix. Nothing could see it: the parameter did move, so every
             * assertion that asked "did something change" passed.
             *
             * fx_chan_set_slot_q8 is the setter the patchbay already uses
             * and the single place that knows a slot is DAMP on a delay and
             * DECAY on a reverb, so it is also the only one that can reach
             * the thirteen slots the switch had no case for. */
            fm1_gidx_t p = G_FX(d.inst, G_FX_P1 + d.sub);
            int32_t  x  = (int32_t)gacc_[p] + ((m * (64 << 8)) >> 15);
            if (x < 0)         x = 0;
            if (x > (127<<8))  x = 127 << 8;
            fx_chan_set_slot_q8(&rack_.ch[d.inst], d.sub, x);
        } else if (d.cat == MTC_GLOBAL && d.sub == MT_GLO_SPREAD) {
            /* SPREAD is the one global target that is neither pushed through
             * a setter nor re-read every block: a voice's pitch is derived
             * once, when something changes it. So the matrix has to say that
             * something changed -- every block, for as long as the row is
             * live, and once more when it stops. */
            for (uint8_t v = 0; v < FM1_VOICES; v++) ApplyPitch(v);
        } else if (d.cat == MTC_LFO) {
            /* AN LFO'S OWN CONTROLS. Same Q8-from-gacc_ shape as an FX
             * slot, and the clamp is doing more work here than it is
             * there: fm1_lfo_block ends in
             *
             *     (q15_t)((v * (int32_t)l->amount) >> 7)
             *
             * so an AMOUNT above 127 is a gain above one AND a cast that
             * WRAPS -- the LFO snaps to the opposite rail at the top of its
             * swing. Route LFO1 at its own AMT and that is a loop with gain
             * greater than one feeding a wrap, which is this change's one
             * genuine way to explode. ENERGY is the same story one level in:
             * `nx * energy / 127` is stored in an int16_t.
             *
             * ModGlobalQ8 clamps to the control's OWN declared maximum, not
             * to a literal 127, because PHASE and the rest are free to
             * differ and a second copy of a maximum is how FM1_GDEF's got
             * out of step with MD_SRC_COUNT. */
            uint8_t  off = FM1_MTLFO_OFF[d.sub];
            fm1_gidx_t p = (fm1_gidx_t)G_LFO(d.inst, off);
            int32_t  x   = fm1_mod_push_q8(gacc_[p], FM1_GDEF[p].max, m);
            fm1_lfo_t *l = &lfo_[d.inst];
            switch (off) {
            case G_LFO_RATE:  fm1_lfo_set_rate_q8(l, x); break;
            case G_LFO_AMT:   fm1_lfo_set_amount(l, (uint8_t)(x >> 8)); break;
            case G_LFO_PHASE: fm1_lfo_set_phase(l,  (uint8_t)(x >> 8)); break;
            case G_LFO_JIT:   fm1_lfo_set_jitter(l, (uint8_t)(x >> 8)); break;
            case G_LFO_ENG:   fm1_lfo_set_energy(l, (uint8_t)(x >> 8)); break;
            /* SLEW takes the byte, not the Q8. The setter squares the knob
             * and divides twice to get the span, and a fraction of a knob
             * step is well under one BLOCK of the ramp it is sizing -- the
             * same reason JITTER and ENERGY are handed the byte. */
            case G_LFO_SLEW:  fm1_lfo_set_slew(l,   (uint8_t)(x >> 8)); break;
            default: break;
            }
        } else if (d.cat == MTC_ENV) {
            /* A MODULATION ENVELOPE'S SEVEN. The sub IS the G_EN offset --
             * fm1_mten_subs_are_g_en_offsets holds that -- so there is no
             * table between the target and the parameter.
             *
             * The four TIMES take Q8, exactly as ApplyGlobal feeds them,
             * because fm1_env_rate_q8 interpolates the rate table and a
             * modulated DECAY rounded to the knob step is a staircase on
             * the one control whose whole job is to be smooth. SUSTAIN and
             * the two curves take the byte: their setters do. */
            fm1_gidx_t p = (fm1_gidx_t)G_EN(d.inst, d.sub);
            int32_t    x = fm1_mod_push_q8(gacc_[p], FM1_GDEF[p].max, m);
            fm1_env_t *e = &menv_[d.inst];
            switch (d.sub) {
            case G_EN_ATK:  fm1_env_set_attack_q8(e,  x); break;
            case G_EN_HOLD: fm1_env_set_hold_q8(e,    x); break;
            case G_EN_DEC:  fm1_env_set_decay_q8(e,   x); break;
            case G_EN_REL:  fm1_env_set_release_q8(e, x); break;
            case G_EN_SUS:  fm1_env_set_sustain(e, (uint8_t)(x >> 8)); break;
            case G_EN_ACRV: fm1_env_set_curve_a(e, (uint8_t)(x >> 8)); break;
            case G_EN_RCRV: fm1_env_set_curve_r(e, (uint8_t)(x >> 8)); break;
            default: break;
            }
        } else if (d.cat == MTC_VCA) {
            /* THE VOICE'S OWN AMPLITUDE ENVELOPE, reached from the GLOBAL
             * accumulator even though it is a per-voice parameter.
             *
             * That is the whole reason it is its own category rather than
             * five more MD_* destinations: a voice destination is
             * MT_VBASE + voice * MD_NDEST, so widening MD_NDEST would have
             * renumbered every V2 and V3 target in every saved patch. The
             * price is that the modulation arrives through gmod_ and has to
             * be pushed here instead of summing into v_[v].mod[] -- which
             * costs nothing, because an envelope time is a setter anyway
             * and v_[v].mod[] is for the destinations read at render time.
             *
             * Reads d.acc[], like ApplyParam's own P_ATTACK case, so a fine
             * edit of the knob survives being modulated. */
            uint8_t vv = d.inst;
            uint8_t pp = (uint8_t)(P_ATTACK + d.sub);
            if (vv < FM1_VOICES) {
                DroneVoice &dv = v_[vv];
                int32_t x = fm1_mod_push_q8(dv.acc[pp],
                                            FM1_PDEF[pp].max, m);
                switch (d.sub) {
                case MT_VCA_ATK:  fm1_env_set_attack_q8(&dv.env,  x); break;
                case MT_VCA_HOLD: fm1_env_set_hold_q8(&dv.env,    x); break;
                case MT_VCA_DEC:  fm1_env_set_decay_q8(&dv.env,   x); break;
                case MT_VCA_REL:  fm1_env_set_release_q8(&dv.env, x); break;
                case MT_VCA_SUS:
                    fm1_env_set_sustain(&dv.env, (uint8_t)(x >> 8)); break;
                default: break;
                }
            }
        } else {
            /* MIX level / pan, MASTER and OUT GAIN are read out of g_ at
             * the point they are used, once a block, so there is nothing to
             * push: those call sites read ModGlobal() instead of g_. */
        }
    }
}

/* What one slot is delivering, for the screen. Deliberately the SAME three
 * steps ModBlock runs -- source, curve, amount -- rather than a second
 * expression that computes what the first one ought to be. The page this
 * replaced reconstructed its bar from the LFO value and the depth, so it
 * drew a flat line for every drift and envelope source it was given. */
q15_t Drone::ModValue(uint8_t slot) const
{
    fm1_gidx_t base;
    uint8_t src;
    int32_t amt, x;

    if (slot >= FM1_MD_SLOTS) return 0;
    base = G_MD(slot, 0);                   /* a global index: see ModBlock */
    src  = g_[base + G_MD_SRC];
    if (src == MD_SRC_NONE || g_[base + G_MD_TGT] == MT_NONE) return 0;

    amt = ((int32_t)gacc_[base + G_MD_AMT] >> 8) - 64;
    if (amt == 0) return 0;

    x = (fm1_mod_curve(g_[base + G_MD_CRV], ModSrc(src, 0)) * amt) >> 6;
    if (x >  32767) x =  32767;
    if (x < -32767) x = -32767;
    return (q15_t)x;
}

/* The modulated value of a global parameter, in its own 0..127 units.
 *
 * For the targets with no setter -- the mix buses, master, spread -- this is
 * where the modulation is applied, at the point the value is used. Returns
 * the plain parameter when nothing is routed, which is the common case and
 * costs one compare.
 *
 * `t` is a target, not a parameter id: the caller knows which of the two it
 * is holding, and conflating them is how a matrix ends up writing to the
 * wrong half of a stride. */
uint8_t Drone::ModGlobal(uint8_t t, fm1_gidx_t param) const
{
    int32_t m, x;

    if (t < FM1_GMOD_BASE || t >= MT_NTARGET) return g_[param];
    m = gmod_[t - FM1_GMOD_BASE];
    if (m == 0) return g_[param];

    x = (int32_t)g_[param] + ((m * 64) >> 15);
    if (x < 0)   x = 0;
    if (x > 127) x = 127;
    return (uint8_t)x;
}

uint8_t Drone::EffParam(const DroneVoice &d, uint8_t param, uint8_t dest) const
{
    int32_t x = (int32_t)d.p[param] + ((ModOf(d, dest) * 64) >> 15);
    if (x < 0)   x = 0;
    if (x > 127) x = 127;
    return (uint8_t)x;
}

/* The same thing in 1/128 SEMITONE, for the one destination where the extra
 * bits reach a filter that can use them.
 *
 * EffParam rounds to a byte, so an LFO swept a cutoff in 128 semitone jumps
 * -- the stepped-filter zipper, and the most obviously cheap artefact an
 * instrument can make. braids::Svf interpolates its frequency and always
 * has; the parameter threw the resolution away before it arrived.
 *
 * Reads `acc`, not `p`, so a fine edit of the cutoff lands here too. */
int32_t Drone::EffCutP(const DroneVoice &d, uint8_t param, uint8_t dest) const
{
    /* acc is Q8 of a 0..127 knob; the filter wants 1/128 semitone, so the
     * knob's own unit halves. The modulation reaches +-64 knob steps, which
     * is +-8192 here. */
    int32_t x = ((int32_t)d.acc[param] >> 1) + ((ModOf(d, dest) * 8192) >> 15);
    if (x < 0)         x = 0;
    if (x > 127 * 128) x = 127 * 128;
    return x;
}

/* The job the worker is handed: a plain C function pointer, so it cannot be
 * a member. The Drone and the block's details are parked in statics across
 * the hand-over -- safe because exactly one Drone renders at a time and
 * nothing may touch them between run() and wait(), which is the other half
 * of fm1_par.h's contract.
 *
 * `arg` is where the tail starts. */
Drone          *Drone::par_self_;
uint32_t        Drone::par_chunk_;
const uint8_t  *Drone::par_fx_act_;
uint32_t        Drone::par_fx_n_;
const uint8_t  *Drone::par_mix_live_;

void Drone::ParVoiceJob(uint32_t from)
{
    Drone *d = par_self_;
    if (!d) return;
    d->RenderVoiceRange(d->par_chunk_, (uint8_t)from, FM1_VOICES, 1,
                        d->par_fx_act_, d->par_fx_n_, d->par_mix_live_);
}

/* The same, with the PREVIOUS block's rack behind it.
 *
 * The voice comes first so that the part which MUST be exact is the part
 * most likely to have finished. RenderVoiceRange clears what it fills, so
 * re-running it costs nothing but time; the rack cannot say that, and the
 * flag RunPipedRack leaves behind is how this core knows which of the two
 * it has to take back. */
void Drone::ParPipeJob(uint32_t from)
{
    Drone *d = par_self_;
    if (!d) return;
    d->RenderVoiceRange(d->par_chunk_, (uint8_t)from, FM1_VOICES, 1,
                        d->par_fx_act_, d->par_fx_n_, d->par_mix_live_);
    d->RunPipedRack();
}

/* --- the voice half of a block, as a JOB ----------------------------------
 *
 * Pulled out of Render so that a RANGE of voices can be handed to the second
 * core while this one takes the rest. It was a 370-line loop in the middle of
 * Render and is otherwise unchanged -- the extraction was verified to leave
 * the rendered output byte-identical before a single voice was handed
 * anywhere, because a refactor and a concurrency change landing together
 * cannot be told apart when something breaks.
 *
 * `set` picks which accumulator set the voices add into. Core 0 fills set 0
 * and core 1 fills set 1, and set 1 is summed into set 0 at the join -- two
 * cores accumulating into one buffer would be a race on every sample.
 *
 * IT CLEARS WHAT IT FILLS, which is the contract in fm1_par.h: the worker can
 * be stopped part-way and the job re-run on this core, so it has to land in
 * the same place the second time. Accumulating into a buffer somebody else
 * cleared would not.
 *
 * It touches no state belonging to a voice outside [lo, hi) -- that is what
 * makes it safe to run two of these at once, and what the per-voice RNG work
 * in the previous commit was for. */
void Drone::RenderVoiceRange(uint32_t chunk, uint8_t lo, uint8_t hi,
                             uint8_t set, const uint8_t *fx_act, uint32_t fx_n,
                             const uint8_t *mix_live)
{
    /* Set 0 is "this block's half", which `epoch_` names; set 1 is the
     * worker's, which never ping-pongs because it is folded in and finished
     * with inside the same block. */
    int32_t  *a_bus   = set ? xbus_   : bus_[epoch_];
    int32_t (*a_fxin)[FM1_BLOCK * 2]  = set ? xfxin_  : fxin_[epoch_];
    int32_t (*a_mixin)[FM1_BLOCK * 2] = set ? xmixin_ : mixin_[epoch_];
    int32_t  *a_vout  = set ? xvout_  : vout_;

    /* Only what this set is about to be read for. The live/plugged tests are
     * the caller's -- it already asked them once for the block. */
    for (uint32_t i = 0; i < chunk * 2u; i++) a_bus[i] = 0;
    for (uint32_t m = 0; m < FM1_MIX_CHANS; m++)
        if (mix_live[m])
            for (uint32_t i = 0; i < chunk * 2u; i++) a_mixin[m][i] = 0;
    for (uint32_t k = 0; k < fx_n; k++)
        for (uint32_t i = 0; i < chunk * 2u; i++) a_fxin[fx_act[k]][i] = 0;

    for (uint8_t vi = lo; vi < hi; vi++) {
            DroneVoice &d = v_[vi];

            /* WHERE THIS VOICE STARTS IN THE BLOCK, and which of its
             * deferred events it has already spent getting there.
             *
             * Zero and none for a voice that is already sounding: it
             * renders the whole block and its events land inside the loop
             * below, at their own samples. */
            uint32_t vstart = 0;
            uint8_t  ei = 0;

            /* NOT `if (!gate) continue`. That stopped a voice mid-waveform
             * -- a step straight to zero, which is a click on every mute.
             * A closed voice keeps rendering until its RELEASE has run out,
             * and only then costs nothing. */
            if (fm1_env_idle(&d.env)) {
                /* AN IDLE VOICE WITH A NOTE COMING IS NOT IDLE, and it must
                 * not be skipped -- that is the whole of "wake it at the
                 * right sample, not at the top".
                 *
                 * It starts at the sample that opens its gate, and not one
                 * earlier. An idle envelope returns zero for every frame
                 * before that, so the frames [0, vstart) are silence that
                 * would cost a full voice render to produce: the filters,
                 * the slots, the oscillator and the pan, 256 times, for a
                 * bus contribution of exactly nothing. Skipping them also
                 * keeps the filter and slot state frozen across the gap,
                 * which is what an idle voice has always done -- the old
                 * `continue` did not tick them either.
                 *
                 * Events BEFORE that sample still happen. A strike on a
                 * silent voice is inaudible but it is the oscillator's
                 * state, and dropping it would lose the excitation that
                 * fourteen of Braids' shapes need. */
                while (ei < d.nev &&
                       (d.ev[ei] & (NA_GATE | NA_GATEV)) != (NA_GATE | NA_GATEV)) {
                    ApplyNoteAud(vi, (uint8_t)(d.ev[ei] & 7u));
                    ei++;
                }
                if (ei >= d.nev) continue;      /* nothing opens it: still idle */
                vstart = (uint32_t)(d.ev[ei] >> 3);
            }

            /* --- block-rate control -------------------------------------
             * Timbre and pitch move once per block. At 5.8 ms that is far
             * finer than anything audible here, and 256x cheaper than doing
             * it per sample.
             *
             * The DRIFT was stepped here until the matrix went global. It
             * has to run before ModBlock now -- a slot can route drift, and
             * ModBlock runs before any voice does -- so it moved up to the
             * prologue with the LFOs and the modulation envelopes, where the
             * other shared modulators already were. */
            int32_t dr = d.drift_now;
            /* FM and MOD: Braids' own attenuverters, with their hardwired
             * reach into pitch and timbre.
             *
             * MODULATABLE, which they were not. They are the depth controls
             * on the one routing the drift already had, so a matrix that
             * could send drift to a filter but could not open or close the
             * drift's own path to pitch was missing the cheapest destination
             * in the voice: both of these are read out of d.p[] once a block
             * regardless, so a row costs one array read and an add here and
             * NOTHING per sample.
             *
             * Clamped to the knob's own range. The product below is
             * (drift >> 9) * amt, and letting amt run past the detent's
             * +-64 would deepen the drift beyond what the knob at its stop
             * can reach -- a destination that exceeds its parameter is a
             * screen that stops telling the truth. */
            int32_t fm_amt  = (int32_t)d.p[P_FM]  - 64;     /* -64..+63 */
            int32_t mod_amt = (int32_t)d.p[P_MOD] - 64;
            fm_amt  += (ModOf(d, MD_FM)  * 64) >> 15;
            mod_amt += (ModOf(d, MD_MOD) * 64) >> 15;
            if (fm_amt  >  63) fm_amt  =  63;
            if (fm_amt  < -64) fm_amt  = -64;
            if (mod_amt >  63) mod_amt =  63;
            if (mod_amt < -64) mod_amt = -64;

            /* Drift moves pitch AND timbre: the tuning wanders and the
             * spectrum breathes, which together read as "alive". Pitch is the
             * one that matters most -- against the fixed comb and the other
             * voices it produces slow beating. */

            /* FM: drift into pitch. +-50 cents at full deflection -- enough
             * to beat against the fixed comb and the other voices, not enough
             * to sound out of tune. */
            /* GLIDE: the sounding pitch slews toward the note rather than
             * jumping to it. Zero is instant, and must be exactly instant --
             * a portamento knob at zero that still smears is a knob that is
             * broken. Snap-on-stall for the same reason the parameter slew
             * needs one: a shift-based one-pole never arrives. */
            {
                int32_t base = (int32_t)d.pitch_base;
                /* A NEW TARGET STARTS A SEGMENT. Noticed here rather than
                 * announced by the note path, because pitch_base moves for
                 * reasons that are not notes -- OCTAVE, DETUNE, SPREAD --
                 * and all of them should glide. The note path's only say in
                 * this is `glide_skip`, which SLIDE sets for a note played
                 * from silence. */
                if (base != d.glide_to) {
                    uint32_t len = d.glide_skip
                                 ? 0u
                                 : fm1_env_hold_samples(d.acc[P_GLIDE]);
                    d.glide_to   = base;
                    d.glide_from = d.pitch_now;
                    d.glide_phase = 0;
                    /* Q31 of the whole move per sample. The divide is 32-bit
                     * and happens once per segment, which is once per note at
                     * worst -- docs/RULES.md forbids the 64-bit one, and a
                     * position/length divide on the audio path would be
                     * exactly that: 308,700 << 15 does not fit in 32 bits. */
                    d.glide_inc = len ? (uint32_t)(0x80000000u / len) : 0u;
                    d.glide_skip = 0;
                }
                if (!d.glide_inc) {
                    d.pitch_now = base;
                } else {
                    /* A FIXED TIME, SO THE KNOB CAN SAY HOW LONG.
                     *
                     * It was a constant RATE: a step per block, so an octave
                     * took eight times as long as a semitone. That is one
                     * defensible reading of portamento and it is not the one
                     * this instrument wanted -- a slide that lands on the
                     * beat whatever you played is a rhythmic value, and the
                     * owner asked for the TD-3's behaviour by name. The knob
                     * is now read against the same length table HOLD uses
                     * (fm1_env_hold_samples), so it reads in milliseconds and
                     * means them.
                     *
                     * THE CURVE IS ONE EXPRESSION AND THAT IS NOT AN
                     * ACCIDENT. Linear is t; "fast then slow" is 2t - t^2;
                     * "slow then fast" is t^2. Both bends are the SAME term
                     * t - t^2 with a sign, so the blend is
                     *
                     *     shaped = t + cv * (t - t^2) / 127
                     *
                     * -- exact at the centre, reaching each pure quadratic at
                     * its end, monotonic throughout because the derivative
                     * never drops below 1 - |cv|/127. cv comes from
                     * fm1_env_curve_signed, which is where the envelopes get
                     * theirs: one definition of where a curve's middle is.
                     *
                     * Sign convention follows the envelope's: above the
                     * centre is EXPONENTIAL and means fast then slow, which
                     * is what an exponential approach does. */
                    uint64_t ph = (uint64_t)d.glide_phase
                                + (uint64_t)d.glide_inc * chunk;
                    if (ph >= 0x80000000ull) {
                        /* ARRIVES EXACTLY. A segment that merely got close
                         * would leave the voice a few thousandths of a
                         * semitone flat for ever, and the next note would
                         * start its glide from there. */
                        d.glide_phase = 0x80000000u;
                        d.pitch_now   = base;
                    } else {
                        d.glide_phase = (uint32_t)ph;
                        int32_t t  = (int32_t)(d.glide_phase >> 16);  /* Q15 */
                        int32_t cv = fm1_env_curve_signed(d.p[P_GLIDE_CRV]);
                        int32_t bend = (int32_t)(((int64_t)t * (32768 - t)) >> 15);
                        int32_t s = t + (cv * bend) / 127;
                        if (s < 0) s = 0;
                        if (s > 32768) s = 32768;
                        d.pitch_now = d.glide_from
                            + (int32_t)((((int64_t)(d.glide_to - d.glide_from))
                                         * s) >> 15);
                    }
                }
            }

            int32_t dp = (((dr * 64) >> 15) * fm_amt) >> 6;
            int32_t pitch = d.pitch_now + dp;
            /* The matrix reaches pitch at up to +-12 semitones -- a full
             * octave, which is the range that makes a slow ramp into pitch
             * useful rather than merely a vibrato. The drift above is a
             * separate, finer thing (+-50 cents) and they add. */
            pitch += (ModOf(d, MD_PITCH) * (12 * kPitchPerSemitone)) >> 15;
            if (pitch < 0) pitch = 0;
            if (pitch > 127 * kPitchPerSemitone) pitch = 127 * kPitchPerSemitone;
            d.OscSetPitch((int16_t)pitch);

            /* MOD: drift into timbre.
             *
             * No automatic suppression here, unlike an earlier version. On
             * the TRIPLE_*, FM and wavetable shapes TIMBRE indexes a
             * QUANTISED table -- semitone intervals, frequency ratios,
             * discrete waves -- so modulating it steps rather than glides.
             * That is a legitimate effect (random chord changes on a TRIPLE
             * shape) and the player should choose it, so MOD simply defaults
             * to centre and does nothing until turned up. Silently ignoring
             * a knob is worse than letting it do something surprising. */
            /* From the ACCUMULATOR, not from the byte.
             *
             * acc is the slewed value in Q8 -- the full width Braids takes --
             * and `p` is that same value with its low eight bits thrown away.
             * Reading p here cost every fine bit the engine had already
             * computed, and made a hand on the knob step in units of 256
             * while an LFO on the same destination moved continuously. One
             * parameter, two resolutions, depending on what moved it.
             *
             * This is also what makes the fine gesture audible at all: a
             * fine click moves acc by 1, which p cannot represent. */
            int32_t timbre = (int32_t)d.acc[P_TIMBRE];
            timbre += (((dr >> 2) * mod_amt) >> 6);
            timbre += ModOf(d, MD_TIMBRE) >> 1;     /* +-half the range */
            if (timbre < 0)     timbre = 0;
            if (timbre > 32767) timbre = 32767;

            int32_t colour = (int32_t)d.acc[P_COLOR];
            colour += ModOf(d, MD_COLOR) >> 1;
            if (colour < 0)     colour = 0;
            if (colour > 32767) colour = 32767;

            d.OscSetParams((int16_t)timbre, (int16_t)colour);

            /* STRUCT, pushed every block beside the other two so a knob
             * move is heard at the same latency as TIMBRE's.
             *
             * From the BYTE, not from acc[], and not through the matrix.
             * STRUCT has no MD_* destination: it selects WHICH of String's
             * two non-linearity branches runs, with a dead zone between
             * them, so a slow LFO across it would switch between two
             * different physical behaviours rather than sweep one. That is
             * the same argument shape_timbre_is_stepped makes about Braids'
             * quantised TIMBREs, and the same answer -- leave it to a hand.
             *
             * OscSetStruct does nothing on the Braids shapes, so this costs
             * one byte compare a block for forty-eight of the forty-nine. */
            d.OscSetStruct((int16_t)(d.p[P_STRUCT] * 258));

            /* The four filter destinations are the expensive ones: unlike a
             * level or a pitch, which are read straight out of a variable,
             * a cutoff has to be pushed back through the setter so the
             * coefficient (and, in COMB mode, the delay tuning) is
             * recomputed. So they are gated on actually being routed --
             * ModOf returns 0 after one compare when they are not, and an
             * unmodulated patch pays nothing at all. */
            {
                /* Both filter cutoffs and both slot P1s. These are the
                 * expensive destinations: unlike a level or a pitch, which
                 * are read straight out of a variable, each of these has to
                 * be pushed back through a setter so a coefficient -- or a
                 * comb's delay -- is recomputed. So they are gated on being
                 * routed at all, and ModOf returns after one compare when
                 * they are not. */
                /* THE `else` IS THE OTHER HALF OF THE GATE. Without it the
                 * setter runs for the last time on the last block the row
                 * was live and the cutoff stays wherever the LFO stopped --
                 * unplug a source mid-sweep and the filter is left detuned
                 * by up to the full modulation depth. A cutoff is better off
                 * than a resonance (acc carries a fine fraction, so the knob
                 * CAN push a repair through ApplyParam) but only if the
                 * player moves it, and they have no reason to: the panel
                 * reads the value they set.
                 *
                 * The base is `acc >> 1`, which is exactly what ApplyParam's
                 * P_F1_CUT case writes -- the slewed Q8 knob in the filter's
                 * 1/128 semitone. Comparing against f->cut_p, which
                 * fm1_filter_set_cut_p stores, means a slewing knob still
                 * reaches the filter every block while a settled one costs
                 * one load and one compare. */
                /* A FILTER IN BYPASS GETS NO COEFFICIENTS.
                 *
                 * The gate below asked only whether the row was ROUTED,
                 * never whether the filter RUNS, so a matrix slot aimed at
                 * the cutoff of a filter set to OFF re-solved coefficients
                 * every block for something that renders nothing.
                 *
                 * Safe because only the MODULATED offset can go stale:
                 * ApplyParam keeps writing the knob's own value through
                 * P_F1_CUT whatever the mode, and this gate is re-evaluated
                 * every block, so the modulation is back on the first block
                 * after the mode leaves F_OFF. That is 5.8 ms, against a
                 * mode change which is already a discontinuity. */
                if (d.f[0].mode != F_OFF) {
                    if (ModOf(d, MD_F1CUT))
                        fm1_filter_set_cut_p(&d.f[0], EffCutP(d, P_F1_CUT, MD_F1CUT));
                    else if (d.f[0].cut_p != ((int32_t)d.acc[P_F1_CUT] >> 1))
                        fm1_filter_set_cut_p(&d.f[0], (int32_t)d.acc[P_F1_CUT] >> 1);
                }

                if (d.f[1].mode != F_OFF) {
                    if (ModOf(d, MD_F2CUT))
                        fm1_filter_set_cut_p(&d.f[1], EffCutP(d, P_F2_CUT, MD_F2CUT));
                    else if (d.f[1].cut_p != ((int32_t)d.acc[P_F2_CUT] >> 1))
                        fm1_filter_set_cut_p(&d.f[1], (int32_t)d.acc[P_F2_CUT] >> 1);
                }

                /* RESONANCE, the dearest destination in the voice and the
                 * most strongly gated because of it: at 24 dB
                 * fm1_filter_set_res re-solves the cascade correction, which
                 * is five integer square roots and two reciprocals. That is a
                 * real cost per voice per block -- and it is paid only by a
                 * patch that asks for it.
                 *
                 * THE `else` IS NOT DECORATION. A gate without one LATCHES:
                 * the setter is called while the row is live and never again
                 * once it goes quiet, so unrouting leaves the filter wherever
                 * the LFO happened to be. For RESONANCE it is unrecoverable:
                 * P_F1_RES carries no fine fraction, so ApplyParam
                 * short-circuits on an unchanged byte and putting the knob
                 * back where it already reads would do nothing. The player
                 * would have to move it away and back.
                 *
                 * EVERY GATE IN THIS BLOCK HAS ONE NOW. Four of them did not
                 * -- the two cutoffs and the two slot P1s -- and the only
                 * thing that made those less severe than a resonance is that
                 * a player who happened to move the knob could push a repair
                 * through. They had no reason to: the panel went on reading
                 * the value they set while the filter ran somewhere else.
                 * test_mod_unroute_restores measures all eight.
                 *
                 * So the base is restored the one block the modulation stops,
                 * and f->res -- which fm1_filter_set_res stores -- is then
                 * always "what the filter is running at" while d.p is always
                 * "what the knob says". One load and one compare when
                 * nothing is routed, which is the whole cost of the two
                 * destinations on an empty matrix. */
                if (ModOf(d, MD_F1RES))
                    fm1_filter_set_res(&d.f[0], EffParam(d, P_F1_RES, MD_F1RES));
                else if (d.f[0].res != d.p[P_F1_RES])
                    fm1_filter_set_res(&d.f[0], d.p[P_F1_RES]);

                if (ModOf(d, MD_F2RES))
                    fm1_filter_set_res(&d.f[1], EffParam(d, P_F2_RES, MD_F2RES));
                else if (d.f[1].res != d.p[P_F2_RES])
                    fm1_filter_set_res(&d.f[1], d.p[P_F2_RES]);

                {
                    static const uint8_t SDEST1[FM1_SLOTS] =
                        { MD_SL1P1, MD_SL2P1 };
                    static const uint8_t SDEST2[FM1_SLOTS] =
                        { MD_SL1P2, MD_SL2P2 };
                    int retune = 0;
                    for (uint8_t k = 0; k < FM1_SLOTS; k++) {
                        /* P2 -- a comb's FEEDBACK, a resonator's RES, a
                         * drive's or a fold's BIAS. Gated like everything
                         * else here and for the same reason: COMB's setter
                         * carries a divide and RESO's re-solves the SVF's
                         * damping, so an unrouted slot pays one compare.
                         *
                         * Not Q8. P2 has no fine fraction anywhere -- it is
                         * stored as a byte in fm1_slot_t and HasFine does not
                         * list it -- so EffParam's 0..127 is the full width
                         * the parameter has, and inventing a Q8 path would
                         * carry precision nothing downstream can read.
                         *
                         * The `else` restores the base for the reason the
                         * resonance gate above has one: fm1_slot_set_p2
                         * writes s->p2, which is what fm1_slot_set_type
                         * reapplies on a type change, and P_SL_P2 is not
                         * fine -- so without this, unrouting would leave a
                         * comb's feedback stuck wherever the LFO stopped and
                         * the knob could not put it back. */
                        if (ModOf(d, SDEST2[k]))
                            fm1_slot_set_p2(&d.sl[k],
                                EffParam(d, P_SL(k, P_SL_P2), SDEST2[k]));
                        else if (d.sl[k].p2 != d.p[P_SL(k, P_SL_P2)])
                            fm1_slot_set_p2(&d.sl[k], d.p[P_SL(k, P_SL_P2)]);

                        /* P1 -- a comb's TUNE, a resonator's FREQUENCY, a
                         * drive's or a fold's amount.
                         *
                         * Q8 throughout, so a modulated slot keeps the fine
                         * base it was tuned to instead of being rounded to
                         * the nearest knob step every block. +-64 steps of
                         * modulation is +-(64 << 8) here.
                         *
                         * And the `else`, for the reason the three gates
                         * above have one. This one latched: a row into a
                         * comb's TUNE, unplugged mid-sweep, left the comb
                         * tuned to wherever the LFO stopped -- measured at
                         * p1_q8 16384 before and 31222 after, which is most
                         * of an octave of detune that the panel did not
                         * admit to. The base is d.acc, the same Q8 slewed
                         * value ApplyParam's P_SL_P1 case writes, and the
                         * compare is against p1_q8, which
                         * fm1_slot_set_p1_q8 stores -- so a slewing knob
                         * still arrives every block and a settled one costs
                         * one load and one compare.
                         *
                         * `retune` either way: ApplyParam follows its own
                         * set_p1_q8 with ApplyPitch because a comb's delay
                         * is derived from the voice's phase increment AND
                         * its tune, so putting the tune back without
                         * re-deriving the delay would restore the number and
                         * not the sound. */
                        if (ModOf(d, SDEST1[k]) == 0) {
                            if (d.sl[k].p1_q8 != (int32_t)d.acc[P_SL(k, P_SL_P1)]) {
                                fm1_slot_set_p1_q8(&d.sl[k],
                                    (int32_t)d.acc[P_SL(k, P_SL_P1)]);
                                retune = 1;
                            }
                            continue;
                        }
                        {
                            int32_t x = (int32_t)d.acc[P_SL(k, P_SL_P1)]
                                      + ((ModOf(d, SDEST1[k]) * (64 << 8)) >> 15);
                            fm1_slot_set_p1_q8(&d.sl[k], x);
                        }
                        retune = 1;
                    }
                    /* A comb tunes from the voice's phase increment, so a
                     * modulated P1 has to go back through ApplyPitch -- once,
                     * however many slots moved. This is the path that makes
                     * "a slow LFO into comb tune" work.
                     *
                     * ApplyPitch also writes the OSCILLATOR's pitch, from the
                     * base only -- no glide, no drift, no matrix -- and it
                     * runs after the modulated write above. So routing any
                     * slot P1 silently froze the oscillator at pitch_base:
                     * the drift stopped, a pitch LFO went inaudible and GLIDE
                     * became instant, all as a side effect of modulating a
                     * comb. Measured: with a slot routed, the per-block zero
                     * crossings of a drifting voice collapsed from 3..15 to
                     * 6..9.
                     *
                     * The comb tracking the base is deliberate (see
                     * ApplyPitch) -- a resonator chasing the drift would
                     * cancel the beating it exists to make. Only the
                     * oscillator write is wrong, so it is put back. */
                    if (retune) {
                        ApplyPitch(vi);
                        d.OscSetPitch((int16_t)pitch);
                    }
                }
            }

            /* THE VOICE'S OWN NOISE STREAM, swapped in around the render.
             *
             * Braids draws from one generator (stmlib::Random) at a dozen
             * sites in digital_oscillator.cc -- breath, particle, plucked,
             * filtered noise. Shared, every voice pulled from the same
             * sequence, so two voices on a noisy shape were correlated and
             * which one drew first decided what each got.
             *
             * Per voice is better on its own terms -- three voices of
             * FILTERED NOISE are three different noises now -- but the
             * reason it is here is the second core: a voice's sound must
             * not depend on WHICH CORE rendered it, or the same patch
             * sounds different with the split on and no test can hold it
             * to anything.
             *
             * The generator's state word is per-core too (see
             * dsp/mi/patches/0001-random-per-core.patch); that stops the
             * race. This stops the OUTPUT from depending on the split.
             * Both are needed and they fix different things.
             *
             * Analog shapes never draw, so this costs them a store and a
             * load per block and nothing else.
             *
             * The swap WRAPS THE WHOLE SEGMENT LOOP below rather than one
             * Render call, because the render is now split at every event
             * -- and the block-rate code between here and there draws from
             * nothing, so where the seed lands relative to it cannot be
             * heard. */

            /* --- per-sample: F1, VCA, F2, pan ---------------------------- */
            int32_t lvl = d.p[P_LEVEL];                 /* 0..127 */
            int32_t pan = d.p[P_PAN];                   /* 0..127, 64 centre */

            /* Level and pan take the matrix in their own 0..127 units, then
             * clamp: a tremolo must not wrap to silence at the top of its
             * swing, and an auto-panner must not jump sides at the edge. */
            lvl += (ModOf(d, MD_LEVEL) * 64) >> 15;
            pan += (ModOf(d, MD_PAN)   * 64) >> 15;
            if (lvl < 0)   lvl = 0;
            if (lvl > 127) lvl = 127;
            if (pan < 0)   pan = 0;
            if (pan > 127) pan = 127;

            /* Voice gain is pan and NOTHING else.
             *
             * It used to be divided by FM1_VOICES, which made every voice
             * quieter as soon as another existed -- turning a voice off
             * changed the level of the rest.
             *
             * CONSTANT POWER, via fm1_pan_table.h. This was a linear law,
             * which gave a centred voice 0.5 per channel against 1.0 hard
             * over -- so PAN was also a 6 dB volume control, and the centre,
             * where a drone bed actually sits, was the quietest place on the
             * knob. Measured on a bare CSAW voice at LEVEL 127: -9.1 dBFS
             * centred, -3.7 dBFS hard left.
             *
             * The comment that used to be here said a drone bed "does not
             * need the 3 dB centre lift". It is not a lift. Constant power
             * is the law that keeps the sweep level; linear is the one that
             * costs 3 dB extra at the centre, which is where it was spent.
             *
             * It buys that 3 dB back out of bus headroom, and that is the
             * right direction here twice over: one voice measured far too
             * quiet, and four at full level were already into the soft
             * clipper, so the headroom was notional anyway.
             *
             * No sqrt on this chip, but none is needed -- the law is decided
             * once per voice per block and lives in a 128-entry table.
             *
             * LEVEL is NOT here -- the VCA applies it inside the sample loop,
             * between the two filters, so that F2 hears a voice that has
             * already been faded. Applying it in both places would square it.
             *
             * MONO overrides PAN rather than resetting it, so switching it
             * off returns the voice to exactly where it was in the image. It
             * reads the table at centre instead of branching to its own pair
             * of constants, which is what used to make a mono voice quieter
             * than a centred one by the same 3 dB. */
            int32_t pq = d.p[P_MONO] ? 64 : pan;
            int32_t gl_q12 = fm1_pan_q12[127 - pq];
            int32_t gr_q12 = fm1_pan_q12[pq];

            /* Where this voice's cable goes. DEST_OFF means the voice is
             * rendered and DISCARDED -- it still costs its cycles, which is
             * correct: unplugging a cable does not unplug the oscillator, and
             * re-plugging it must not restart the sound.
             *
             * It used to `continue` here, which did not do that. Skipping the
             * sample loop skipped fm1_env_tick with it, so a disconnected
             * voice's envelope FROZE: a sounding voice kept level > 0 and a
             * gated one stayed in ATTACK, so fm1_env_idle could never become
             * true and the early-out at the top of this loop could never fire
             * again. The oscillator then rendered every block for the rest of
             * the session -- four voices parked at DEST_OFF is roughly a
             * fifth of the audio budget spent on audio that goes nowhere --
             * and the envelope-stage readout stuck on ATK or SUS for good.
             *
             * So the whole chain runs and only the BUS ADD is dropped, which
             * is what the paragraph above always claimed. A disconnected
             * voice now decays, reaches idle, and stops costing anything. */
            /* The cables are read after the sample loop; nothing in here
             * needs to know where the voice is going any more. */

            /* Asked once per block, not once per sample. Both of these are
             * flat on most voices most of the time, and testing inside the
             * loop made them cost real cycles for doing nothing. */
            const bool eq_on    = !fm1_eq_idle(&d.eq);

            /* DRIVE is the one destination whose parameter is DERIVED. The
             * other setters here push a value into an object that holds it;
             * drive_q12 is a gain COMPUTED from the knob (fm1_drive_gain),
             * and d.drive_q12 is where ApplyParam leaves the unmodulated
             * answer.
             *
             * So the base/accumulator split the filters have is a LOCAL here
             * rather than a second field: the modulated gain is wanted for
             * exactly this block and storing it would add four bytes a voice
             * and a second place for the two to disagree. d.drive_q12 stays
             * the base, which is what makes unrouting restore itself with no
             * `else` branch -- the latch the resonance gate needs cannot form
             * when nothing was overwritten.
             *
             * Gated: one compare when no row is aimed here. */
            int32_t drive_q12 = d.drive_q12;
            if (ModOf(d, MD_DRIVE)) {
                uint8_t dv = EffParam(d, P_DRIVE, MD_DRIVE);
                drive_q12 = dv ? fm1_drive_gain(dv) : Q12_ONE;
            }
            const bool drive_on = drive_q12 > Q12_ONE;

            /* Block-rate, like eq_on and drive_on: whether a slot does
             * anything only changes when a knob moves. */
            int sl_on[FM1_SLOTS];
            for (uint8_t si = 0; si < FM1_SLOTS; si++)
                sl_on[si] = !fm1_slot_idle(&d.sl[si]);

            int32_t pk = 0;                             /* post-fader peak */

            /* --- THE SUB-BLOCK SEAM -------------------------------------
             *
             * The block is cut at every sample a note is due on this voice,
             * and the gate or the strike is applied between the pieces. The
             * envelope and the oscillator then do the rest themselves: the
             * VCA opens at exactly that frame because the envelope is
             * ticked per sample anyway, and the oscillator restarts there
             * because the strike lands between two of its renders.
             *
             * WHAT IS *NOT* SPLIT, and deliberately. Everything above this
             * line is block rate and stays block rate: the matrix, the
             * LFOs, the modulation envelopes, the slew, the pending-apply
             * drain, the filter and slot setters, the timbre and the pitch.
             * Running those per sub-block would buy nothing -- they are
             * slewed, so 172 Hz is already finer than anything audible on
             * them -- and would cost the whole fixed per-block overhead
             * again for every note. ModBlock in particular runs before any
             * voice BY DESIGN: that ordering is what makes a cycle in the
             * matrix a 172 Hz recurrence rather than an algebraic loop, and
             * splitting the voice render does not touch it.
             *
             * WHAT IT COSTS WITH NO EVENT, which is every block but a
             * handful: one compare against d.nev, one branch, one loop
             * iteration. The inner loop below is not touched at all -- no
             * per-sample test was added to it, which is why a note costs an
             * extra loop set-up rather than 256 extra compares.
             *
             * d.OscRender buffers across calls -- dsp/mi/fm1_braids.cc and
             * dsp/mi/fm1_plaits.cc both do, by the same scheme -- so
             * rendering a block as two pieces gives the SAME SAMPLES as
             * rendering it as one. The one residual is the strike itself:
             * already-generated oscillator output may be waiting in that
             * buffer, so an excitation can be up to a chunk late -- eleven
             * samples on Braids, twenty-four on Plaits, so 0.25 ms or
             * 0.54 ms. That is the strike flag, not the gate -- the VCA
             * still opens on the exact frame -- and either figure against
             * the 5.8 ms this removes is where it should sit. */
            uint32_t s0 = vstart;

            stmlib::Random::Seed(d.rng);
            while (s0 < chunk) {
              uint32_t s1;
              /* everything due at or before this frame, in queue order */
              while (ei < d.nev && (uint32_t)(d.ev[ei] >> 3) <= s0) {
                  ApplyNoteAud(vi, (uint8_t)(d.ev[ei] & 7u));
                  ei++;
              }
              s1 = ei < d.nev ? (uint32_t)(d.ev[ei] >> 3) : chunk;
              if (s1 > chunk) s1 = chunk;
              d.OscRender(d.scratch + s0, (size_t)(s1 - s0));
              for (uint32_t i = s0; i < s1; i++) {
                /* OSC -> F1 -> VCA -> F2. The VCA sits BETWEEN the filters by
                 * design (SIGNAL_PATH.md OPEN-2): F2 in a resonant mode rings
                 * on after the voice stops, like a struck string. The cost is
                 * that muting leaves a tail, which is accepted deliberately --
                 * a hard kill is the job of a separate control, not of this
                 * ordering. */
                int32_t s = fm1_filter_tick(&d.f[0], d.scratch[i]);
                /* VCA: the envelope, then LEVEL. Per sample, because an
                 * envelope stepped once per block is a staircase at 172 Hz
                 * -- which is the zipper noise this is meant to avoid, just
                 * at a different frequency. */
                s = (int32_t)(((int64_t)s * fm1_env_tick(&d.env)) >> FM1_ENV_BITS);
                s = (s * lvl) >> 7;

                /* The insert slots, after the VCA so a resonator rings on
                 * when the voice closes -- the same reason F2 is here rather
                 * than before it. Gated on being in use: an OFF slot is not a
                 * branch inside this loop, it is a flag decided once a
                 * block. */
                if (sl_on[0]) s = fm1_slot_tick(&d.sl[0], (q15_t)s);
                if (sl_on[1]) s = fm1_slot_tick(&d.sl[1], (q15_t)s);

                s = fm1_filter_tick(&d.f[1], (q15_t)s);

                /* Tone, then colour. EQ before DRIVE so you choose what gets
                 * saturated -- lift the mid and the drive bites there --
                 * rather than correcting afterwards for what the drive did. */
                if (eq_on)    s = fm1_eq_tick(&d.eq, (q15_t)s);
                if (drive_on) s = fm1_saturate((s * drive_q12) >> Q12_BITS);

                int32_t a = s < 0 ? -s : s;
                if (a > pk) pk = a;

                /* No saturation here. The bus has room; limiting once at the
                 * end is the whole point. */
                a_vout[2 * i]     = (s * gl_q12) >> Q12_BITS;
                a_vout[2 * i + 1] = (s * gr_q12) >> Q12_BITS;
              }
              s0 = s1;
            }
            d.rng = stmlib::Random::state();

            /* --- the cables -----------------------------------------
             *
             * Up to four, each with its own gain, so one voice can be in a
             * reverb and in the mix at the same time. A cable at DEST_OFF
             * is unplugged and a cable at gain 0 is silent -- the same
             * nothing reached two ways, and both cost one compare here
             * rather than anything per sample. */
            for (uint8_t c = 0; c < FM1_NODE_OUTS; c++) {
                uint8_t dst = d.p[P_OUT(c, P_OUT_DEST)];
                int32_t g   = d.p[P_OUT(c, P_OUT_GAIN)];
                int32_t *sink;

                if (dst == DEST_OFF || g == 0) continue;
                sink = a_bus;
                if      (DEST_IS_FX(dst))  sink = a_fxin[DEST_FX_IDX(dst)];
                else if (DEST_IS_MIX(dst)) sink = a_mixin[DEST_MIX_IDX(dst)];

                /* FROM vstart, NOT FROM ZERO. A voice woken mid-block never
                 * wrote a_vout before its first sample -- those frames hold
                 * the PREVIOUS voice's output, and adding them would smear
                 * one voice into another's cable. Starting here is also
                 * what makes the skipped frames free rather than merely
                 * silent: nothing is cleared and nothing is summed. */
                if (g >= 127)
                    for (uint32_t i = vstart * 2u; i < chunk * 2u; i++)
                        sink[i] += a_vout[i];
                else
                    for (uint32_t i = vstart * 2u; i < chunk * 2u; i++)
                        sink[i] += (a_vout[i] * g) >> 7;
            }

            /* Raise the meter; the fall already happened above. */
            {
                /* Divide by Q15_ONE, not >>15. A shift needs pk = 32768 to
                 * reach 127, and the voice path saturates at 32767, so the
                 * top segment of the ladder was unreachable: a channel could
                 * be pinned at full scale and still show one segment short. */
                uint8_t m = (uint8_t)(((int32_t)pk * 127) / Q15_ONE);
                if (m > meter_[vi]) meter_[vi] = m;
                /* At or past full scale: this channel has no headroom of its
                 * own left, whether or not the mix bus still does. Held so a
                 * 5.8 ms overload is still visible half a second later. */
                if (pk >= Q15_ONE) clip_[vi] = kClipHoldBlocks;
            }
        }
}

/* Fold core 1's accumulator set into core 0's, at the join. Only the buffers
 * that were cleared and filled -- walking all of them would cost more than
 * the voices did. */
void Drone::JoinVoiceSets(uint32_t chunk, const uint8_t *fx_act, uint32_t fx_n,
                          const uint8_t *mix_live)
{
    int32_t  *a_bus   = bus_[epoch_];
    int32_t (*a_fxin)[FM1_BLOCK * 2]  = fxin_[epoch_];
    int32_t (*a_mixin)[FM1_BLOCK * 2] = mixin_[epoch_];

    for (uint32_t i = 0; i < chunk * 2u; i++) a_bus[i] += xbus_[i];
    for (uint32_t m = 0; m < FM1_MIX_CHANS; m++)
        if (mix_live[m])
            for (uint32_t i = 0; i < chunk * 2u; i++)
                a_mixin[m][i] += xmixin_[m][i];
    for (uint32_t k = 0; k < fx_n; k++) {
        uint32_t n = fx_act[k];
        for (uint32_t i = 0; i < chunk * 2u; i++) a_fxin[n][i] += xfxin_[n][i];
    }
}

/* --- the patchbay, as a unit that can be handed somewhere ------------------
 *
 * Verbatim what sat inline in Render, with `bus_` / `fxin_` / `mixin_` taken
 * as arguments so the caller can say WHICH BLOCK. Nothing about how a cable
 * behaves changed, and that includes the one case worth naming:
 *
 * A CABLE POINTING BACKWARD still drops the whole rack onto the per-sample
 * path. That test is made here, from `rack_`, about the block being
 * processed -- so a pipelined rack asks it one block late and then
 * interleaves its channels sample by sample exactly as it always has. The
 * one-sample feedback a backward cable buys is one sample of the block the
 * rack is holding, not one sample of the block the voices are rendering, and
 * the player cannot tell those apart: it is the same signal either way,
 * arriving 5.8 ms later along with everything else. The thing pipelining
 * must NOT do is quietly promote that one sample into a block, and it does
 * not -- the interleave is inside this function, on whichever core runs it.
 */
void Drone::RackBlock(uint32_t chunk, int32_t *bus, ChanBuf fxin,
                      ChanBuf mixin, const uint8_t *fx_act, uint32_t fx_n,
                      const uint8_t *mix_live)
{
    /* FM1_FX_FORCE_SLOW takes the per-sample path unconditionally. It
     * exists so the two can be rendered against each other and shown to
     * agree, rather than the block form being claimed equivalent. */
#ifdef FM1_FX_FORCE_SLOW
    if (0) {
#else
    if (fx_n && !fx_rack_has_feedback(&rack_, fx_act, fx_n)) {
#endif
        /* No cable points backward, so nothing here is a feedback loop
         * and the per-sample interleave buys nothing: channels are
         * visited in index order and a forward cable already arrives
         * within the same sample. Block form gives the SAME SAMPLES for
         * a fraction of the plumbing (fm1_rack.h). */
        uint8_t live[FM1_FX_CHANS] = { 0 };
        for (uint32_t k = 0; k < fx_n; k++) live[fx_act[k]] = 1;

        for (uint32_t k = 0; k < fx_n; k++) {
            uint32_t n = fx_act[k];

            fx_chan_block(&rack_.ch[n], rack_.cursor, fxin[n], chunk);

            for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
                uint8_t d = rack_.ch[n].dest[o];
                int32_t g = (int32_t)rack_.ch[n].gain[o];
                int32_t *sink = 0;

                if (d == DEST_OFF || g == 0) continue;
                if      (d == DEST_OUT)   sink = bus;
                else if (DEST_IS_MIX(d))  sink = mixin[DEST_MIX_IDX(d)];
                else if (DEST_IS_FX(d) && live[DEST_FX_IDX(d)])
                    /* Into a channel that has not run yet. Only if it is
                     * live: an unplugged target is never read and never
                     * cleared, so depositing into one would accumulate
                     * without bound for the sake of silence. */
                    sink = fxin[DEST_FX_IDX(d)];
                if (!sink) continue;

                if (g >= 127)
                    for (uint32_t i = 0; i < chunk * 2u; i++)
                        sink[i] = fx_clamp(sink[i] + fxin[n][i]);
                else
                    for (uint32_t i = 0; i < chunk * 2u; i++)
                        sink[i] = fx_clamp(sink[i] + ((fxin[n][i] * g) >> 7));
            }
        }
        rack_.cursor = (rack_.cursor + chunk) & FM1_FX_LMASK;
    } else if (fx_n) {
        int32_t in_l[FM1_FX_CHANS], in_r[FM1_FX_CHANS];
        for (uint32_t n = 0; n < FM1_FX_CHANS; n++) in_l[n] = in_r[n] = 0;

        for (uint32_t i = 0; i < chunk; i++) {
            for (uint32_t k = 0; k < fx_n; k++) {
                uint32_t n = fx_act[k];
                in_l[n] += fxin[n][2 * i];
                in_r[n] += fxin[n][2 * i + 1];
            }
            fx_rack_sample(&rack_, rack_.cursor, fx_act, fx_n,
                           in_l, in_r, &bus[2 * i], &bus[2 * i + 1]);
            for (uint32_t m = 0; m < FM1_MIX_CHANS; m++) {
                if (!mix_live[m]) continue;
                mixin[m][2 * i]     += rack_.mix_l[m];
                mixin[m][2 * i + 1] += rack_.mix_r[m];
                rack_.mix_l[m] = rack_.mix_r[m] = 0;
            }
            rack_.cursor = (rack_.cursor + 1u) & FM1_FX_LMASK;
        }
    }
}

/* The rack of the block this core banked last time, over the buffers that
 * block is sitting in. The worker runs this; so does this core, if the job
 * was declined or lost before the worker reached it. */
/* Asking for the pipeline, and giving it up.
 *
 * Both directions drop whatever is banked rather than trying to flush it.
 * Flushing would mean emitting two blocks into one call to Render, which the
 * audio ISR has no room for; dropping costs one block, 5.804 ms, at the
 * moment the switch is thrown. That is a gesture the player makes, not
 * something the instrument does to itself. */
void Drone::SetPipeline(uint8_t on)
{
    if ((uint8_t)!!on == pipe_on_) return;
    pipe_on_ = (uint8_t)!!on;
    pipe_held_ = 0;
    pipe_live_ = 0;
}

void Drone::RunPipedRack()
{
    if (!pipe_held_) return;
    RackBlock(pipe_chunk_, bus_[pipe_epoch_], fxin_[pipe_epoch_],
              mixin_[pipe_epoch_], pipe_fx_act_, pipe_fx_n_, pipe_mix_live_);
    pipe_rack_done_ = 1;
}

/* --- everything between the rack and `out` --------------------------------
 *
 * Haas, the mix buses, master, the limiter, the scope and the meters. Moved
 * out of Render whole, so that a pipelined block can run this AFTER its rack
 * has come back from the worker rather than in the middle of the loop.
 *
 * IT STAYS ON THIS CORE even when the rack does not. Everything here reads a
 * GLOBAL -- master, out gain, each bus's level and pan, all through
 * ModGlobal -- and those are written by SlewBlock at the top of every block.
 * Handing this to the worker as well would have saved another two or three
 * points and put a live read of g_[] and gmod_[] on the far side of a core
 * boundary for it; the parameters would be one block out of step with the
 * audio they were scaling, and ThreadSanitizer would be right to say so.
 * Not worth it, and not needed: the pipeline's balance comes from the rack.
 */
void Drone::PostBlock(uint32_t chunk, int16_t *out, int32_t *bus,
                      ChanBuf mixin, const uint8_t *mix_live)
{
    /* --- master, then the one saturation point ------------------------
     *
     * MASTER scales the bus while it still has headroom, so turning it
     * down genuinely recovers from a hot mix instead of attenuating
     * something already clipped. The soft clip is the only place the
     * instrument distorts; the final add is saturating only to honour
     * Render()'s contract of mixing into whatever the caller left in
     * `out`. */
    /* HAAS: delay ONE channel by a few milliseconds. Under the echo
     * threshold the ear fuses the two arrivals and localises toward the
     * earlier one, so the image widens without the tone changing -- no
     * filter, no EQ, nothing taken away.
     *
     * 0..127 maps to 0..29 ms. The upper end is deliberately past where
     * it stops reading as width and starts reading as a slap: a control
     * that can only do the tasteful thing is a control that cannot do
     * the interesting one.
     *
     * Mono compatibility is the catch, and it is not hidden: summed to
     * mono a delayed copy IS a comb filter. The MIX page's MONO switch
     * exists to let you hear that while the DAW is recording, which is
     * the only honest way to ship this. */
    {
        /* Bipolar: 64 is no delay and either channel can be the early
         * one. A one-directional widener always pushes the image the
         * same way, so using it on two voices stacks them in the same
         * place instead of opening them apart -- which is the whole
         * reason to have it. */
        int32_t  h    = (int32_t)g_[G_HAAS] - 64;
        uint32_t hd   = ((uint32_t)(h < 0 ? -h : h) * 1280u) / 64u;
        int8_t   side = hd ? (h > 0 ? 1 : -1) : 0;

        /* A side change swaps which channel is early, and the line still
         * holds the other channel's audio. Playing that out is a click
         * and a moment of the wrong signal in the wrong ear, so the line
         * is cleared whenever the side changes -- including to zero. */
        if (side != haas_side_) {
            for (uint32_t i = 0; i < 1536u; i++) haas_[i] = 0;
            haas_w_ = 0;
            haas_side_ = side;
        }

        if (side) {
            uint32_t ch = (side > 0) ? 1u : 0u;
            for (uint32_t i = 0; i < chunk; i++) {
                uint32_t rd = (haas_w_ + 1536u - hd) % 1536u;
                haas_[haas_w_] = (int16_t)fm1_soft_clip(bus[i * 2u + ch]);
                haas_w_ = (haas_w_ + 1u) % 1536u;
                bus[i * 2u + ch] = haas_[rd];
            }
        }
    }

    /* --- the mix buses -------------------------------------------
     *
     * Last thing before master: everything that was going to arrive has
     * arrived, and a bus has no destination of its own to feed.
     *
     * PAN here is a BALANCE, not the constant-power pan a voice gets.
     * A voice is one mono signal being placed, so 0.707 either side at
     * centre is right. A bus already carries a stereo image -- several
     * voices, panned -- and running that through the same law would cost
     * it 3 dB for sitting in the middle and squash the image it is
     * carrying. Balance leaves the centre alone and attenuates the side
     * you turn away from. */
    for (uint32_t mb = 0; mb < FM1_MIX_CHANS; mb++) {
        int32_t lvl, pan, gl, gr, pk = 0;
        if (!mix_live[mb]) { if (mixmeter_[mb]) mixmeter_[mb]--; continue; }

        /* Through the matrix. A bus level and a bus pan have no setter
         * to push a modulated value into -- they are read right here,
         * once a block -- so this is where the modulation lands. */
        lvl = ModGlobal((uint8_t)(MT_MBASE + mb * MT_MIX_N + MT_MIX_LVL),
                        (fm1_gidx_t)G_MIX(mb, G_MIX_LEVEL));
        pan = ModGlobal((uint8_t)(MT_MBASE + mb * MT_MIX_N + MT_MIX_PAN),
                        (fm1_gidx_t)G_MIX(mb, G_MIX_PAN));
        gl  = pan <= 64 ? Q12_ONE : ((127 - pan) * Q12_ONE) / 63;
        gr  = pan >= 64 ? Q12_ONE : ( pan        * Q12_ONE) / 64;

        for (uint32_t i = 0; i < chunk; i++) {
            int32_t l = (mixin[mb][2 * i]     * lvl) >> 7;
            int32_t r = (mixin[mb][2 * i + 1] * lvl) >> 7;
            int32_t a;
            l = (l * gl) >> Q12_BITS;
            r = (r * gr) >> Q12_BITS;
            bus[2 * i]     += l;
            bus[2 * i + 1] += r;
            a = l < 0 ? -l : l; if (a > pk) pk = a;
            a = r < 0 ? -r : r; if (a > pk) pk = a;
        }
        {
            uint8_t mm = (uint8_t)(pk >= Q15_ONE ? 127
                                   : ((int32_t)pk * 127) / Q15_ONE);
            mixmeter_[mb] = mm;
        }
    }

    /* --- master, then OUT GAIN, as ONE multiply --------------------
     *
     * MASTER attenuates (127 has always meant unity here, which is why
     * the old code skipped the multiply entirely at 127) and OUT GAIN
     * boosts, up to +12 dB. Multiplying twice would cost the audio ISR
     * a second multiply on every output sample for no reason: both are
     * constants for the whole block, so they are combined once here and
     * the per-sample loop keeps the single multiply it always had.
     *
     * Q9 -- 512 is unity -- rather than MASTER's old Q7. Q7 would
     * quantise the whole +12 dB travel into four steps; Q12 would put
     * the worst-case product (a bus carrying four correlated voices,
     * ~2^17, times 2038) uncomfortably close to int32. Q9 leaves a
     * factor of 8 of margin above that and still resolves OUT GAIN to
     * better than a quarter of its own step.
     *
     * EXACT at the default. MASTER 127 with GAIN 0 skips the multiply
     * and the sample is untouched, as before. For any other MASTER,
     * mg = (m * 4096) >> 10 = 4m, and (s * 4m) >> 9 == (s * m) >> 7 for
     * every s, since both shifts floor the same quotient. So a patch
     * that does not touch OUT GAIN renders bit-for-bit as it did.
     *
     * `scale` is a separate flag and not `mg != 0`: MASTER at 0 gives
     * mg == 0, and that has to MUTE the output, not pass it through. */
    int32_t m  = ModGlobal(MT_GBASE + MT_GLO_MASTER, G_MASTER);
    int32_t gv = ModGlobal(MT_GBASE + MT_GLO_GAIN,   G_GAIN);
    int  scale = (m != 127 || gv != 0);
    int32_t mg = scale
        ? (((m == 127 ? 128 : m) * (int32_t)FM1_GAIN_Q12[gv]) >> 10) : 512;

    int32_t sumpk = 0, slice = 0;
    uint32_t sl = 0;
    for (uint32_t i = 0; i < chunk * 2u; i++) {
        int32_t s = bus[i], a;
        if (scale) s = (s * mg) >> 9;
        /* The boost lands BEFORE the limiter that was always here:
         * fm1_soft_clip (shared/fm1_fixed.h), the quadratic knee that is
         * flat below 0.5, reaches 1.0 at 1.5 with zero slope, and is
         * hard beyond. Driving OUT GAIN past full scale therefore bends
         * into that knee rather than wrapping -- monotonic, bounded at
         * +-Q15_ONE, and the same curve the mix bus has always used, so
         * overdriving the output sounds like the instrument rather than
         * like a different one. */
        s = fm1_soft_clip(s);
        out[i] = fm1_q31_to_q15_sat((int32_t)out[i] + s);

        /* The sum's own meter and trace, taken AFTER master and the
         * limiter -- this is what actually leaves, so a master turned
         * down has to show as a quieter meter or the meter is lying. */
        a = s < 0 ? -s : s;
        if (a > sumpk) sumpk = a;
        if (a > slice) slice = a;
        if (++sl >= FM1_SCOPE_SLICE * 2u) {
            if (scope_w_ >= FM1_SCOPE_POINTS) scope_w_ = 0;
            scope_[scope_w_] = (uint8_t)(slice >= Q15_ONE ? 255
                               : ((int32_t)slice * 255) / Q15_ONE);
            scope_w_ = (uint8_t)((scope_w_ + 1u) % FM1_SCOPE_POINTS);
            slice = 0;
            sl = 0;
        }
    }
    summeter_ = (uint8_t)(sumpk >= Q15_ONE ? 127
                          : ((int32_t)sumpk * 127) / Q15_ONE);
}

void Drone::Render(int16_t *out, uint32_t n)
{
    while (n) {
        uint32_t chunk = (n > FM1_BLOCK) ? FM1_BLOCK : n;

        /* FIRST, before anything reads a DSP structure: put into force
         * whatever the main loop asked for since the last block.
         *
         * Before SlewBlock, not after, and that is the order the engine
         * already had -- a direct apply from SetParam happened before the
         * next block's slew step, so keeping it here changes nothing about
         * which value a block renders with. It also matters for an FX TYPE,
         * whose apply lands the channel's in-flight slot accumulators onto
         * the OLD effect before re-typing; a slew step taken first would
         * have moved them under it. */
        /* NOTES FIRST, and the order against DrainPending is the order the
         * main loop used to have. A Set only ever marked a bit while a
         * NoteOn applied itself on the spot, so a note arriving in the same
         * window as a SHAPE change was struck on the OLD shape and the
         * shape landed behind it. Draining notes first keeps that; draining
         * them second would silently swap two gestures the player made in
         * a known order.
         *
         * It also has to run before the modulation envelopes below, which
         * read DroneVoice::strikes -- a note applied after them would be
         * heard this block and seen by its envelopes the next one. */
        /* WHEN THIS BLOCK BEGAN, before anything is drained out of it. The
         * previous reading is kept because that is the block the events
         * about to be drained arrived during, and the difference between an
         * event's stamp and it is the event's position inside this block.
         * Two words and one clock read a block; with no clock bound it is
         * two stores of zero. */
        blk_stamp_prev_ = blk_stamp_;
        blk_stamp_ = fm1_clock_now();

        DrainNotes(chunk);

        DrainPending();

        /* Walk every parameter one step toward where it was put. Block rate,
         * because a 172 Hz staircase on a gain is inaudible while a 128-step
         * jump is a click -- and because deciding this per sample would cost
         * 256 times as much for nothing. */
        SlewBlock();

        /* The modulators, once a block, before anything reads them. Four of
         * them is a few dozen cycles: they are shared, so unlike almost
         * everything else here the cost is paid once rather than per voice. */
        for (uint8_t n = 0; n < FM1_LFOS; n++) {
            /* An LFO bound to a voice restarts when that voice opens. On
             * the edge only: re-zeroing the phase every block would hold it
             * at the start of its cycle for as long as the note sounded. */
            if (lfo_trig_[n] != ENT_FREE) {
                uint8_t g = v_[lfo_trig_[n] - ENT_V1].gate;
                if (g && !lfo_gate_[n]) fm1_lfo_retrig(&lfo_[n]);
                lfo_gate_[n] = g;
            }
            lfo_out_[n] = fm1_lfo_block(&lfo_[n]);
        }

        /* The four modulation envelopes.
         *
         * Advanced by a whole block, one tick per frame, because an envelope
         * is defined per sample and running it once per block would make
         * every time constant 256x too long. 256 ticks x 4 is about 10,000
         * cycles, 0.7% of the budget, and only for the ones that are awake.
         *
         * What they FEED is still block rate -- modulation is applied once
         * per block -- so their effective resolution is 5.8 ms however
         * finely they run. That is the honest limit of a modulation
         * envelope here, and the reason the VCA envelope stays per-voice and
         * per-sample: a half-millisecond click is its job, not theirs. */
        for (uint8_t n = 0; n < FM1_MOD_ENVS; n++) {
            fm1_env_t *e = &menv_[n];
            uint8_t want;
            uint8_t struck = 0;

            /* FREE means it runs on its own: gated once and then left to
             * LOOP, or held at the end if it is not looping. */
            want = menv_trig_[n] == ENT_FREE
                 ? 1u
                 : v_[menv_trig_[n] - ENT_V1].gate;

            /* THE NOTE FIRST, THE GATE LEVEL SECOND -- and the order is the
             * whole fix.
             *
             * This was `if (want != e->gate) fm1_env_gate(e, want)` alone,
             * which can only see a TRANSITION. In DRONE mode, the default,
             * a note latches and the gate NEVER FALLS -- the firmware does
             * not send a note-off at all, which is why the engine has no
             * ENV_M_DRONE case anywhere -- so after the first note the
             * inequality was never true again and the envelope sat where it
             * had settled, for the rest of the patch. The voice's own VCA
             * envelope escaped because NoteOn re-gates it unconditionally.
             * Reported as "EN1 fires once and never again"; broken since
             * modulation-envelope triggers existed.
             *
             * A STRIKE COUNTER rather than widening the gate test, because
             * the thing that was missing is an EVENT and a level cannot be
             * made into one. It also fixes the case the old code could
             * never have reached even in a releasing mode: a retrigger
             * while the gate is still high -- legato, or a second note
             * before the first is lifted -- which has to restart the
             * envelope and did not.
             *
             * The level test is KEPT, as the else, and is still load
             * bearing twice: it is what makes the gate FALLING reach
             * fm1_env_gate(e, 0) so ANALOG and DIGITAL still release, and
             * it is what lets an un-MUTE re-open an envelope on a voice
             * that is sounding without a new note. FREE never changes its
             * strike, so it keeps taking exactly this path and is gated
             * once, as before. */
            if (menv_trig_[n] != ENT_FREE) {
                uint8_t s = v_[menv_trig_[n] - ENT_V1].strikes;
                struck = (uint8_t)(s != menv_strike_[n]);
                menv_strike_[n] = s;
            }

            if (struck)               fm1_env_gate(e, 1);
            else if (want != e->gate) fm1_env_gate(e, want);

            /* LOOP restarts it when it arrives, which is what turns an
             * envelope into a shape generator rather than a one-shot. A
             * sustaining envelope never arrives, so a looped one with
             * SUSTAIN up holds -- correct, and the way to stop a loop
             * without switching it off. */
            if (menv_loop_[n] && e->stage == ENV_IDLE) {
                fm1_env_gate(e, 0);
                fm1_env_gate(e, 1);
            }

            /* AN IDLE ENVELOPE IS NOT ALWAYS ZERO, and this is the half of
             * polarity that is easy to miss.
             *
             * A unipolar envelope at rest outputs 0, so the short circuit
             * above could write 0 and leave. Stretched to BIPOLAR, the
             * SAME rest sits at -1: that is what -1..+1 means for a 0..+1
             * signal, and it is the whole reason somebody picks BI -- an
             * envelope that pulls a target down and releases it back up
             * through zero. Writing 0 here instead would make a BI
             * envelope jump to centre the moment it finished, which is a
             * discontinuity exactly where the shape should be settling.
             *
             * NEG rests at 0 like POS does, because -0 is 0. */
            if (fm1_env_idle(e) && !menv_loop_[n]) {
                menv_out_[n] = (q15_t)(menv_pol_[n] == LFP_BI ? -32768 : 0);
                continue;
            }
            {
                /* ONE CALL, not `chunk` of them, and the same numbers out of
                 * it: fm1_env_block short-circuits only the stages whose
                 * per-sample work is a constant, and dsp/tests/test_env.cc
                 * holds it against the tick loop sample for sample.
                 *
                 * The loop that was here cost 15,564 cycles a block for the
                 * four envelopes at the SUSTAIN they default to -- 39% of
                 * the engine's whole fixed per-block overhead, spent
                 * re-assigning four constants nothing had to be reading. It
                 * was also most of what a dense MIDI stream appeared to
                 * cost: a note restarts every envelope bound to its voice,
                 * and an envelope that sustains at zero is skipped between
                 * notes and awake during them. */
                int32_t lv = fm1_env_block(e, chunk);
                /* CLAMPED. A full envelope is exactly FM1_ENV_ONE, and
                 * FM1_ENV_ONE >> 9 is 32768 -- one past Q15, which lands on
                 * -32768 in an int16 and inverts the modulation at the top
                 * of the stroke. The test read -32768 for a full envelope
                 * on its first run. */
                lv >>= (FM1_ENV_BITS - 15);
                if (lv > 32767) lv = 32767;
                /* POLARITY, and the mapping is the MIRROR of the LFO's
                 * because the two signals start in different places. An
                 * LFO is natively bipolar and POS folds it up; an envelope
                 * is natively 0..+1, so POS is the native stroke, NEG is
                 * the same stroke downward, and BI stretches it across the
                 * whole range.
                 *
                 * BI is `lv * 2 - 32768` rather than a shift, and the
                 * clamp above is why it cannot overflow: 32767 * 2 - 32768
                 * is 32766, inside Q15. Done AFTER the clamp for exactly
                 * that reason -- stretching first would reach 65534. */
                if (menv_pol_[n] == LFP_NEG)     lv = -lv;
                else if (menv_pol_[n] == LFP_BI) lv = lv * 2 - 32768;
                menv_out_[n] = (q15_t)lv;
            }
        }

        /* Every voice's DRIFT, stepped here rather than in the voice loop.
         *
         * It has to be: ModBlock runs below, before any voice renders, and a
         * matrix slot can route drift at anything. Stepping it where it used
         * to be stepped -- inside the voice loop, after the matrix had
         * already read it -- would deliver last block's wander.
         *
         * For EVERY voice, including idle ones, which the old placement did
         * not do: it sat below an `if (env_idle) continue`. That was fine
         * while drift only reached its own voice's pitch. It is not fine now
         * that voice 1's drift can open a reverb, which it would have done
         * by freezing the moment voice 1 stopped sounding.
         *
         * A drift step is a multiply, an add and a table read. Three of them
         * is beneath measurement. */
        for (uint8_t v = 0; v < FM1_VOICES; v++)
            v_[v].drift_now =
                fm1_drift_block(&v_[v].drift, v_[v].acc[P_DRIFT_RATE], 127);

        /* THE MATRIX. After every source has this block's value and before
         * anything reads a destination. */
        ModBlock();


        /* Is anything actually patched in? Asked once per block, because the
         * answer only changes at knob rate.
         *
         * Without this an idle patchbay cost 58,439 cycles a block -- 4.2% of
         * the audio budget to clear 8 KiB of input buffers and walk four
         * unplugged channels 256 times. An instrument that is not using its
         * FX must not pay for them. */
        /* Meters fall here, once per block, so a voice that is gated off or
         * unplugged decays to zero instead of freezing at its last reading --
         * a stuck meter is worse than no meter. The voice loop below raises
         * them again. */
        for (uint8_t v = 0; v < FM1_VOICES; v++) {
            if (meter_[v]) meter_[v]--;
            if (clip_[v])  clip_[v]--;
        }

        uint8_t  fx_act[FM1_FX_CHANS];
        uint32_t fx_n = fx_rack_active(&rack_, fx_act);

        /* A mix bus is live if anything points at it. Asked once per block,
         * because clearing 2 KiB for a bus nobody feeds is exactly the kind
         * of idle cost the patchbay already learned about. */
        uint8_t mix_live[FM1_MIX_CHANS] = { 0, 0, 0, 0 };
        for (uint8_t v = 0; v < FM1_VOICES; v++)
            for (uint8_t c = 0; c < FM1_NODE_OUTS; c++) {
                uint8_t d = v_[v].p[P_OUT(c, P_OUT_DEST)];
                if (DEST_IS_MIX(d)) mix_live[DEST_MIX_IDX(d)] = 1;
            }
        for (uint32_t k = 0; k < fx_n; k++)
            for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
                uint8_t d = rack_.ch[fx_act[k]].dest[o];
                if (DEST_IS_MIX(d)) mix_live[DEST_MIX_IDX(d)] = 1;
            }

        /* Only the plugged channels' input buffers need clearing; the rest
         * are never read. */

        /* --- THE VOICES, ACROSS BOTH CORES --------------------------------
         *
         * The second core takes the TAIL of the voice list and this one
         * takes the head, each into its own accumulator set, and the sets
         * are folded together at the join.
         *
         * WHY THE TAIL AND NOT HALF. With three voices there is no even
         * split, and without the pipeline the work after the join -- the
         * rack, the buses, the master -- all runs here. So this core takes
         * the larger share of the voices and the whole of the tail.
         *
         * Measured on the device, `3V +4FX`, split 2/1: 84 points here
         * against ~23 there, because the rack is 28 of the 84 and all of it
         * landed on this core. The other core finished its voice and then
         * SPUN -- `core 1 wait` read 6 microseconds, meaning this core
         * never waited, meaning that one did, for most of every block.
         * Pipelining the rack is what spends that.
         *
         * `split_` is how many voices stay here. Zero would mean handing
         * everything over and waiting, which is slower than not splitting
         * at all; FM1_VOICES means handing nothing over.
         *
         * THE FALLBACK IS NOT OPTIONAL. run() may decline (no worker, or a
         * unit whose core 1 cannot be trusted) and wait() may report a job
         * that never finished. Both end here, doing the work ourselves, one
         * block late at worst. Silence is not an acceptable failure for an
         * audio path and a held core is merely a slower one. */
        uint8_t head = split_ < FM1_VOICES ? split_ : FM1_VOICES;
        /* THE PIPELINE IS ONLY REAL IF A WORKER TAKES THE JOB. Asked for is
         * not the same as live: no worker, no split, or a core held after a
         * lost job all have to come out at "the rack runs here, on this
         * block" -- which is the no-latency behaviour the instrument has
         * always had, and the thing a fallback must never silently keep
         * one block of delay for. */
        int piped = pipe_on_ && head < FM1_VOICES && fm1_par->on();
        {
            int handed = 0;

            /* Flip which half this block's voices fill, so the worker can
             * read the other one. Pinned at 0 otherwise: an unpipelined
             * render must touch exactly the buffers it always touched. */
            if (piped) epoch_ ^= 1u;

            if (head < FM1_VOICES && fm1_par->on()) {
                par_chunk_ = chunk;
                par_fx_act_ = fx_act;
                par_fx_n_ = fx_n;
                par_mix_live_ = mix_live;
                par_self_ = this;
                pipe_rack_done_ = 0;
                handed = fm1_par->run(piped ? &Drone::ParPipeJob
                                            : &Drone::ParVoiceJob, head);
                /* Declined after all: this core keeps the rack on this
                 * block rather than banking a delay nothing will clear. */
                if (!handed && piped) { epoch_ ^= 1u; piped = 0; }
            }

            RenderVoiceRange(chunk, 0, head, 0, fx_act, fx_n, mix_live);

            if (head < FM1_VOICES) {
                if (handed && fm1_par->wait() == 0) {
                    /* It ran there: fold its set in. */
                    JoinVoiceSets(chunk, fx_act, fx_n, mix_live);
                } else {
                    /* Declined, or taken and lost. Either way the tail is
                     * ours -- rendered into SET 1 and joined, exactly as
                     * the worker would have left it.
                     *
                     * Not into set 0: RenderVoiceRange clears what it fills
                     * (fm1_par.h's contract, so a lost job is safe to re-run)
                     * and a second pass over set 0 would wipe the head
                     * voices this core had just put there. Going through
                     * set 1 also means a half-finished job's leftovers are
                     * cleared rather than added. */
                    RenderVoiceRange(chunk, head, FM1_VOICES, 1,
                                     fx_act, fx_n, mix_live);
                    JoinVoiceSets(chunk, fx_act, fx_n, mix_live);

                    /* AND THE RACK HALF OF THE JOB, IF THE WORKER DID NOT
                     * REACH IT -- the one piece of a block that is not safe
                     * to run twice.
                     *
                     * A voice job clears what it fills, so re-running it is
                     * free and exact. The rack is 128 KiB of delay line plus
                     * eight reverb cursors plus six filter states being
                     * READ, MODIFIED AND WRITTEN: running a channel again
                     * advances its line a second time. So the worker raises
                     * a flag the moment it finishes the rack, and this core
                     * only takes it back if that flag is down.
                     *
                     * If the worker died HALFWAY THROUGH the rack the flag
                     * is down and some channels are processed twice. That
                     * is one glitched block, once, and then the worker is
                     * held and every block after it is single-core -- which
                     * is the failure fm1_par.h's contract already names:
                     * "one glitch and then one core, never silence". It is
                     * also why test_split asserts a weaker thing for a lost
                     * PIPELINED job than for a lost voice job; see the
                     * comment there, which states the new contract rather
                     * than quietly dropping the old one. */
                    if (piped && !pipe_rack_done_) RunPipedRack();
                }
            }
        }
        /* THE EVENTS ARE SPENT, and they are cleared HERE rather than
         * inside RenderVoiceRange.
         *
         * fm1_par.h's contract is that a voice job may be run twice -- the
         * worker can decline or be lost and this core takes it back -- so a
         * job must not CONSUME anything it needs on the second pass. The
         * deferred events are an INPUT to the job, exactly like the voice's
         * parameters: leave them in place and a re-run strikes at the same
         * samples, clear them inside and a re-run renders the block with
         * the notes missing. They are released once the voice stage as a
         * whole is finished, on this core, with nothing outstanding. */
        for (uint8_t v = 0; v < FM1_VOICES; v++) v_[v].nev = 0;

        pipe_live_ = (uint8_t)piped;

        /* --- the FX patchbay ----------------------------------------------
         *
         * Per SAMPLE, not per block, whenever a cable points backward --
         * that decision and the loop behind it both live in RackBlock now,
         * unchanged. What is decided HERE is only which core runs it and
         * which block it runs on.
         *
         * It runs before master, while the headroom is still there: a folder
         * or a resonant filter needs room above the signal to work in. */
        if (!piped)
            RackBlock(chunk, bus_[epoch_], fxin_[epoch_], mixin_[epoch_],
                      fx_act, fx_n, mix_live);

        /* --- everything after the rack ------------------------------------
         *
         * PIPELINED: this is the block BEFORE the one whose voices were
         * just rendered, and its rack has just come back from the worker.
         * Nothing is emitted for the very first block after the pipeline
         * starts -- there is no earlier block to emit -- which is the
         * 5.804 ms, visible once, as one silent block.
         *
         * NOT PIPELINED: it is the block that was just rendered, out of the
         * same buffers, exactly as before. */
        if (piped) {
            if (pipe_held_) {
                uint32_t c = pipe_chunk_ < chunk ? pipe_chunk_ : chunk;
                PostBlock(c, out, bus_[pipe_epoch_], mixin_[pipe_epoch_],
                          pipe_mix_live_);
            }
            /* Bank this block for the next one to finish. */
            pipe_held_  = 1;
            pipe_epoch_ = epoch_;
            pipe_chunk_ = chunk;
            pipe_fx_n_  = fx_n;
            for (uint32_t k = 0; k < FM1_FX_CHANS; k++)
                pipe_fx_act_[k] = fx_act[k];
            for (uint32_t m = 0; m < FM1_MIX_CHANS; m++)
                pipe_mix_live_[m] = mix_live[m];
        } else {
            /* A banked block that will never be finished -- the worker was
             * held, or the pipeline was switched off under it. DROP IT, and
             * say so by clearing the flag: carrying it would mean emitting
             * a block of audio whose rack never ran, and keeping the flag
             * would mean emitting a stale epoch the next time the pipeline
             * came up. One lost block, 5.804 ms, once. */
            pipe_held_ = 0;
            PostBlock(chunk, out, bus_[epoch_], mixin_[epoch_], mix_live);
        }

        out += chunk * 2u;
        n -= chunk;
        blocks_++;
    }
}

}  // namespace fm1

/* --- the second-worker seam -----------------------------------------------
 *
 * Defined here rather than in a file of its own so that anything linking the
 * engine gets them with no build change: the firmware already links this
 * object and so does every host tool.
 *
 * extern "C", because the firmware binding is C and the whole point of the
 * seam is that the GPL-3.0 HAL on the other side of it never meets a C++
 * symbol from this MIT tree. */
#if !defined(__PI32V2__) && !defined(FM1_TARGET_PI32V2)
/* The host's stand-in for the cnum register (dsp/shared/fm1_core.h). Zero
 * everywhere until a test double's worker thread sets it.
 *
 * OUTSIDE the extern "C" below, because fm1_core.h declares it with ordinary
 * C++ linkage -- that header is included by stmlib's random.h, which is C++,
 * and giving the definition C linkage here is a conflicting declaration. */
__thread uint32_t fm1_host_core_id;
#endif

/* --- the clock seam -------------------------------------------------------
 *
 * Here for the same reason the worker seam below is: the firmware links this
 * object already, so binding a clock needs no build change anywhere, and the
 * GPL-3.0 timer on the other side of the pointer never meets a C++ symbol
 * from this MIT tree.
 *
 * The ratio the conversion is written in is checked here rather than in the
 * header, because a static assertion belongs where it is compiled once. If
 * the tick or the frame rate is ever redefined and the fraction is not, this
 * fails to build instead of mis-placing every note by a few percent. */
static_assert(FM1_TICK_HZ / FM1_TS_DEN == FM1_SAMPLE_HZ / FM1_TS_NUM &&
              FM1_TICK_HZ % FM1_TS_DEN == 0u &&
              FM1_SAMPLE_HZ % FM1_TS_NUM == 0u,
              "FM1_TS_NUM/FM1_TS_DEN is not FM1_SAMPLE_HZ/FM1_TICK_HZ");

extern "C" {

uint32_t (*fm1_clock)(void) = 0;

/* IN FLASH, for the reason fm1_par_bind below is: called once, from boot
 * code that runs from XIP, and a direct call into RAMTEXT does not reach. */
void __attribute__((section(".text.fm1par_clock"))) fm1_clock_bind(uint32_t (*ticks)(void))
{
    fm1_clock = ticks;
}

static int fm1__par_off_on(void) { return 0; }
static int fm1__par_off_run(void (*fn)(uint32_t), uint32_t arg)
{
    (void)fn; (void)arg;
    return 0;                       /* not taken: the caller does its own */
}
static int fm1__par_off_wait(void) { return 0; }

const fm1_par_ops_t fm1_par_single = {
    fm1__par_off_on, fm1__par_off_run, fm1__par_off_wait
};

const fm1_par_ops_t *fm1_par = &fm1_par_single;

/* IN FLASH, NOT RAM. app.ld puts every byte of this object into RAMTEXT --
 * it is the audio path -- but this one is called once, at boot, from
 * fm1_cstart, which runs from XIP. That is a 4 MB jump and the direct call
 * does not reach: "relocation truncated to fit R_PI32V2_LONG_JUMP_23M2".
 *
 * Boot-only code has no business in RAMTEXT anyway, so it is marked into a
 * section app.ld keeps in flash. The OPS THEMSELVES stay in RAM: they are
 * called every block, and the firmware's own are reached through a pointer,
 * which needs no relocation at all. */
void __attribute__((section(".text.fm1par"))) fm1_par_bind(const fm1_par_ops_t *ops)
{
    fm1_par = ops ? ops : &fm1_par_single;
}

}  // extern "C"
