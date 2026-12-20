/* SPDX-License-Identifier: MIT
 *
 * The FX patchbay: four effect channels, each with one effect and one cable.
 *
 * This is a PATCHBAY, not an insert rack. The question a patch answers is not
 * "what order are the blocks in" but "where does this output go" -- the
 * modular question. Every node, voice or effect, owns exactly one destination,
 * like a cable leaving a jack:
 *
 *     VOICE 1 --> FX1        FX1 [COMB]   --> FX2
 *     VOICE 2 --> FX1        FX2 [CHORUS] --> OUT
 *     VOICE 3 --> OUT        FX3 [OFF]    --> ---
 *     VOICE 4 --> ---        FX4 [OFF]    --> ---
 *
 * A channel has no input control. Whatever is routed TO it sums at its input;
 * routing is what fills it. Set a channel's destination to OFF and everything
 * feeding it goes silent, because the cable is unplugged -- no mute logic and
 * no special case.
 *
 * An earlier version of this file was a reorderable chain of slots with a
 * "PAR" flag to fake branching. That was the wrong model: a chain is a mixing
 * desk's insert rack, and branching is not a special case in a patchbay, it is
 * just two cables pointing at the same place.
 *
 * --- FEEDBACK ---------------------------------------------------------------
 *
 * Any cable is legal, including FX2 -> FX1 and FX1 -> FX1.
 *
 * Nodes are visited in index order within each sample. A cable pointing
 * FORWARD lands in its target's accumulator before that target runs, so it
 * arrives the same sample with no delay at all. A cable pointing BACKWARD
 * lands after the target has already run, so it is picked up on the next
 * sample -- one sample, 22 microseconds.
 *
 * That falls out of the evaluation order; there is no cycle detection and no
 * graph sort. It is also why this is evaluated per SAMPLE and not per block:
 * at block granularity the same cable would cost 256 samples, and a 5.8 ms
 * loop is not feedback, it is a slapback echo welded into the signal path at
 * 172 Hz. VCV Rack behaves the same way and for the same reason.
 *
 * What feedback does still need is a LEVEL guard. A loop with gain >= 1 grows
 * without bound, and int32 wraps long before anything musical happens --
 * wrapping turns a scream into white noise, which is the one failure mode
 * that is not fun. Accumulators are clamped, so a runaway saturates into the
 * soft clip and screams instead.
 *
 * C++ only: this header lives inside namespace fm1.
 */
#ifndef FM1_RACK_H
#define FM1_RACK_H

#include "../shared/fm1_fixed.h"
#include "../shared/fm1_crush_table.h"
/* The reverb's two modulation LFOs. Half a hertz, and the same table the
 * oscillator and the LFOs read, so there is one sine in the firmware. */
#include "../shared/fm1_sine_table.h"
#include "fm1_tpt.h"

/* The effect types and the routing targets, with their names. They live in
 * their own header because this one embeds braids::Svf and is therefore C++
 * only, while the firmware's UI is C and has to put an effect name and a
 * destination on the screen.
 *
 * There IS a reverb and a delay now. The old argument against them -- the
 * output goes to a DAW where both are free -- was an argument about mixing,
 * and this is an instrument you play: a drone being shaped through its own
 * tail is a different act from one printed dry and treated afterwards. */
#include "fm1_route.h"

/* The sample line's geometry is in fm1_route.h, with the arithmetic that
 * chose its size: FM1_FX_LINE, FM1_FX_CWIN, FM1_FX_DMIN/DMAX. It lives
 * there because the UI turns the TIME knob into milliseconds and this
 * header is C++ only. */

/* Accumulator clamp. The bus legitimately reaches about 4.0 with four voices
 * at full level; 8.0 is double that, so normal playing never touches this and
 * only a feedback loop can. */
#define FM1_FX_CEIL  (8 * 32768)

namespace fm1 {

/* --- the reverb's memory map ---------------------------------------------
 *
 * The GRIESINGER topology, as described in Dattorro's plate-reverb paper:
 * four allpass diffusers on the input, then a figure-of-eight loop of two
 * halves, each being a long delay, a damping low pass and TWO MORE
 * ALLPASSES, with the halves feeding each other.
 *
 * The first version of this was a four-line feedback delay network with a
 * Hadamard matrix. It measured correctly on every axis I thought to
 * measure -- it decayed at the gain it was told to, it stayed bounded, its
 * two sides decorrelated -- and it sounded, in the owner's words, like "a
 * broken chirpy resonator mess". It was right about that. Four bare delay
 * lines in a loop are four echo trains; what turns echo trains into a tail
 * is allpasses INSIDE the loop, and the FDN had none. Modal density is the
 * number nobody measures and everybody hears.
 *
 *     in -> AP -> AP -> AP -> AP -> apout
 *                                     |
 *            +------------------------+------------------------+
 *            v                                                 v
 *       +-> del2 -> LP -> AP -> AP -> del1 -> LP -> AP -> AP ->+
 *       |                        |                        |
 *       +------------------------+                      wet L/R
 *
 * Structure, delay lengths and coefficients follow Mutable Instruments'
 * Clouds (references/eurorack/clouds/dsp/fx/reverb.h, MIT, Emilie Gillet),
 * which is the same licence as this file and the same source Braids comes
 * from. This is an integer reimplementation, not a copy: Clouds is float
 * and runs at 32 kHz. See docs/LICENSE_REGISTER.md.
 *
 * The lengths are kept at Clouds' values rather than scaled to 44.1 kHz,
 * because scaled they would need 22,551 samples and the channel line holds
 * 16,384. So the room is about three quarters the size -- which is a plate,
 * which is what this is.
 *
 * TWO MODULATION LFOs, and they are not decoration. A fixed allpass network
 * rings at its own mode frequencies; moving a read point by a few samples
 * at half a hertz smears those modes and is the difference between a tail
 * and a tuned pipe. LFO1 smears inside AP1, LFO2 moves the del2 tap.
 */
#define FM1_RV_NLINE 10
enum { RV_AP1, RV_AP2, RV_AP3, RV_AP4,
       RV_D1A, RV_D1B, RV_DEL1, RV_D2A, RV_D2B, RV_DEL2 };

/* TWO ROOMS, not three: SHIMMER is a PLATE with a pitch shifter, and the
 * difference between HALL and PLATE is the size of the room itself.
 *
 * HALL is Clouds' lengths. PLATE is the same set at about two thirds --
 * still all prime, so the modes still do not line up. The loop comes to
 * 9,574 samples against the hall's 15,460, which means it recirculates
 * 4.6 times a second instead of 2.9: the echoes merge sooner and the tail
 * is brighter and tighter. That IS what distinguishes a plate from a
 * hall; a plate has no room to have early reflections in. */
enum { RV_G_HALL, RV_G_PLATE, RV_G_ROOM, RV_G_NGEO };

/* THE NETWORK RUNS AT HALF THE SAMPLE RATE, so every length here is about
 * half Clouds', rounded to the nearest prime. The ROOM is the same size --
 * 8180 samples at 22.05 kHz is the same 371 ms the hall always had -- for
 * half the arithmetic.
 *
 * It does NOT halve the pool. The line is shared with the delay, which
 * needs all 16,384 of it for 371 ms at full rate, so the reverb simply
 * leaves the top half unused. The saving here is CPU and only CPU.
 *
 * That is affordable because a reverb tail has nothing above 11 kHz that
 * the damping filter in the loop has not already removed, and it was
 * necessary because four reverb channels measured 139.7% of the device
 * budget: not expensive, impossible. Clouds runs this same topology at
 * 32 kHz for the same reason.
 *
 * Primes, still, and re-chosen rather than divided: half of 2038 is 1019,
 * which happens to be prime, but half of 2113 is 1056.5 and the nearest
 * prime is 1051. Dividing and rounding would have produced composites and
 * the modes would have started lining up. */
static const uint16_t FX_RV_B[RV_G_NGEO][FM1_RV_NLINE] = {
    { 0, 59, 142, 255, 454, 1281, 2300, 4009, 4962, 5791 },    /* 8180 */
    { 0, 37,  90, 163, 276,  785, 1416, 2467, 3060, 3581 },    /* 5062 */
    { 0, 23,  54,  97, 164,  471,  850, 1481, 1834, 2147 },    /* 3034 */
};
static const uint16_t FX_RV_L[RV_G_NGEO][FM1_RV_NLINE] = {
    { 59, 83, 113, 199, 827, 1019, 1709, 953, 829, 2389 },
    { 37, 53,  73, 113, 509,  631, 1051, 593, 521, 1481 },
    /* ROOM: three fifths of the plate, and every length CHOSEN rather than
     * scaled -- the paragraph above is the reason. 0.6 x 593 is 355.8 and
     * the nearest prime is 353, not 356; dividing and rounding produces
     * composites and the modes start lining up.
     *
     * 3034 samples recirculates 14.5 times a second at half rate, against
     * the plate's 8.7 and the hall's 5.4. That is what makes it a small
     * space: the echoes merge almost at once and the tail is over quickly
     * however long DECAY says. */
    { 23, 31,  43,  67, 307,  379,  631, 353, 313,  887 },
};
/* Where del2 is tapped, short of its own length so the write head is never
 * overtaken -- and short by enough to leave room for the LFO on top.
 *
 * THE HEADROOM IS len - 2 - tap2, because that is where fx_rv_frac clamps,
 * and the modulation depth is DERIVED from it rather than chosen: 67 in
 * the hall (2389 - 2 - 2320), 69 in the plate (1481 - 2 - 1410), 69 in the
 * room (887 - 2 - 816). The depth literal in fx_rv1 was 100 against those
 * -- it was raised from 50 and the bases were not moved with it -- so the
 * tap ran into the clamp and sat there for 38.3% of every cycle in the
 * hall and 36.9% in the other two, measured. Flat-topped, and not even
 * still: the clamp catches the integer part only, so the fraction kept
 * cycling and the read saw-toothed between len-2 and len-1 instead of
 * sweeping.
 * Hall: 2320 + 66 against 2389. Plate: 1410 + 66 against 1481.
 * Room: 816 + 66 against 887. */
static const uint16_t FX_RV_TAP2[RV_G_NGEO] = { 2320, 1410, 816 };

/* THE del2 MODULATION DEPTH, in samples, and the geometry above is what
 * sets it.
 *
 * 67 is the hall's headroom, the smallest of the three, used in all three
 * rooms so that there is one number rather than a table -- the plate and
 * the room each give up two samples of excursion they could have had,
 * which is 0.09 ms and below anything the ear resolves on a reverb tap.
 *
 * The depth was reduced to fit rather than the taps being moved down to
 * make room for 100: the tap positions are part of the geometry, chosen
 * with the prime lengths beside them, and moving del2's tap 33 samples
 * earlier in every room would have retuned the loop to buy excursion the
 * tail never had anyway -- the clamp meant everything above 67 was being
 * thrown away. So this changes WHEN the tap is at a given offset, not WHICH
 * offsets it visits: the swept range is the same 67 samples it always was,
 * now swept continuously instead of for 62% of the cycle.
 *
 * At the LFO's peak: (32767 * 67) >> 7 = 17151 in Q8 = 66.99 samples, so
 * the largest integer offset is tap2 + 66 -- one short of the clamp at
 * len - 2, in every room. test_mix's test_verb_tap_sweep walks the whole
 * cycle and asserts it. */
#define FM1_RV_MD2 67

/* The AP1 smear's three offsets -- read base, LFO depth, write point -- per
 * room, because they are a fraction of AP1 and AP1 is 113 samples in one
 * room and 71 in the other.
 *
 * Not a detail. Clouds writes the smear at offset 100 of its 113-sample
 * AP1; carried over to the plate unchanged, that is an offset of 100 into a
 * line of 71, and fx_rv_at's single conditional subtract does not bring it
 * back in range. It indexed off the end of the channel and dropped a core
 * on the first host run, which is the good version of that outcome -- on
 * the device it would have quietly chewed the next channel's buffer. */
static const uint16_t FX_RV_SMEAR[RV_G_NGEO][3] = {
    { 5, 30, 50 },          /* hall,  AP1 = 59 */
    { 3, 19, 32 },          /* plate, AP1 = 37 */
    { 2, 12, 20 },          /* room,  AP1 = 23 */
};

/* Input gain, Q12, PER ROOM.
 *
 * Clouds' 0.2 is right for the hall. The plate is two thirds the size with
 * more diffusion, so the same input settles nearly twice as hot: on a plain
 * 220 Hz tone it measured 1.48x the dry signal and railed against the
 * saturation. A reverb whose wet is louder than its dry cannot be set with
 * the MIX knob, so the plate gets its own number -- 0.073, chosen by
 * measurement rather than by scaling, which lands all three rooms between
 * 0.77x and 0.94x of dry. */
/* Room: MEASURED, not scaled. 170 was the estimate from the hall/plate
 * ratio and it came back at 0.58x dry against their 0.83..0.87 -- the
 * relationship between loop length and settled level is not linear, which
 * is exactly what the plate's own note says. 250 measures 0.85x. */
static const uint16_t FM1_RV_GAIN[RV_G_NGEO] = { 819, 300, 250 };

/* --- AND THE SAME GAIN AGAINST THE DECAY KNOB ----------------------------
 *
 * The numbers above were all measured at DECAY 100, which turned out to be
 * the one setting where every room happens to sit near unity. Everywhere
 * else they did not: ROOM ran from -10.5 dB at DECAY 20 to +2.7 at 127, a
 * THIRTEEN decibel swing on a control that is supposed to change how long
 * the tail is, not how loud the effect is. PLATE and SHIMMER did the same
 * over 7 and 6 dB. The mechanism is one sentence: the makeup was never
 * anything but recirculation, so a loop that recirculates less arrives
 * quieter.
 *
 * (HALL measured flat and this comment used to say that was because "its
 * level is carried by early reflections". That explanation was false twice
 * over -- there are no early-reflection taps in this reverb at all, only
 * one node per half, and HALL is not flat either. See FM1_RV_DSTR.)
 *
 * THE ROUND TRIP MULTIPLIES BY krt TWICE, NOT ONCE. The tank is a figure of
 * eight: `acc = apout + t2*krt` in one half and `apout + t1*krt` in the
 * other, so a signal only gets back to where it started after traversing
 * BOTH halves. The round-trip gain is krt^2, the settled level goes as
 * 1/sqrt(1 - krt^4), and the compensation is sqrt(1 - krt^4).
 *
 * This table used sqrt(1 - krt^2) and was wrong about it. Raw, that is 2.9
 * dB of over-correction at DECAY 127; as a table it is less, because the
 * normalisation at DECAY 100 divides most of it out, and what is left is a
 * change of SHAPE -- the correct curve is flatter, 11.0 dB across the knob
 * against 13.5, differing by 2.3 dB at the bottom.
 *
 * Normalised at DECAY 100, so the measured calibration above stays the fixed
 * point and nothing that was already right becomes wrong.
 *
 * It also buys back headroom exactly where it was short. PLATE at DECAY 127
 * was compressing by 3.7 dB -- the same measurement twenty decibels down
 * read 3.7 dB hotter, which is a limiter, not a reverb -- and this takes
 * 3.9 dB off its input right there.
 *
 * A table and not a square root because it is indexed by the KNOB: the
 * whole correction is one lookup and one multiply when DECAY moves, and
 * nothing per sample. scripts/gen_rv_dcomp.py derives and prints it.
 */
/* GENERATED by scripts/gen_rv_dcomp.py -- do not edit by hand.
 *
 * sqrt(1 - krt^4) / sqrt(1 - krt(100)^4) in Q12, indexed by the
 * DECAY knob. krt^4 and not krt^2: the tank is a figure of eight, so
 * the round trip passes the decay scalar TWICE and the round-trip
 * gain is krt^2. REVERB.md 1.1 and 2.3 derive it; the script has the
 * long version and the measurement.
 *
 * 9514 at DECAY 0 down to 2668 at 127 -- 11.0 dB of correction across the
 * knob, against the 13.5 dB the old sqrt(1 - krt^2) table applied.
 */
static const uint16_t FM1_RV_DCOMP[128] = {
     9514,  9507,  9498,  9490,  9480,  9470,  9460,  9448,
     9436,  9422,  9408,  9393,  9378,  9361,  9344,  9325,
     9306,  9285,  9264,  9242,  9218,  9194,  9168,  9142,
     9113,  9085,  9055,  9024,  8992,  8960,  8925,  8890,
     8853,  8816,  8777,  8736,  8695,  8653,  8610,  8566,
     8520,  8472,  8424,  8375,  8323,  8272,  8219,  8166,
     8112,  8055,  7997,  7939,  7880,  7818,  7757,  7694,
     7629,  7565,  7498,  7433,  7363,  7294,  7226,  7155,
     7083,  7009,  6936,  6862,  6785,  6709,  6632,  6552,
     6475,  6395,  6313,  6234,  6152,  6068,  5987,  5903,
     5817,  5735,  5650,  5562,  5479,  5393,  5304,  5220,
     5133,  5044,  4953,  4866,  4784,  4692,  4605,  4525,
     4433,  4348,  4260,  4179,  4096,  4010,  3932,  3852,
     3769,  3685,  3608,  3541,  3461,  3390,  3318,  3256,
     3192,  3127,  3061,  3006,  2951,  2908,  2865,  2821,
     2791,  2746,  2730,  2699,  2684,  2668,  2668,  2668,
};

/* --- PRE-DELAY AND ATTACK -------------------------------------------------
 *
 * Both live in the SPARE HALF of the channel line. The largest geometry is
 * the hall at 8180 samples and the shimmer's pitch buffer ends at 7110, so
 * everything from 8192 up is free in every room -- and a channel is either
 * a reverb or a delay, never both, so the delay's claim on the whole line
 * does not collide.
 *
 * 8192 half-rate samples is 371 ms, which is more pre-delay than anybody
 * wants and exactly enough for the attack to spread into.
 *
 * ATTACK is Valhalla's Concert Hall behaviour and it is NOT a ramp on the
 * wet level: the input is injected at FOUR taps spread over the attack
 * time with rising gain, so an impulse excites the tank four times over
 * that window instead of once. That is what makes the reverb bloom rather
 * than appear -- a level ramp would fade the whole tail in, including the
 * part that should already be ringing.
 *
 * The weights are 1:2:3:4 of ten, so the sum is unity and the level does
 * not move as ATTACK opens. */
#define FM1_RV_PREB  8192u
#define FM1_RV_PREN  8192u
#define FM1_RV_PREM  (FM1_RV_PREN - 1u)
#define FM1_RV_NATK  4
/* The furthest either may reach. PRE + ATK must stay inside the buffer
 * with the +1 the read adds, so they are bounded to half of it each --
 * 186 ms of pre-delay and 186 ms of attack spread, which is past what
 * either is useful for. */
#define FM1_RV_PRELIM (FM1_RV_PREN / 2u - 8u)
#define FM1_RV_ATKLIM (FM1_RV_PREN / 2u - 8u)

/* --- THE DC BLOCKER IN THE LOOP ------------------------------------------
 *
 * Every element of the tank is unity at DC and there was nothing anywhere
 * that was not: the damping low pass is (1-d)/(1-d) = 1 at z = 1, the six
 * allpasses are (1-g)/(1-g) = 1 at z = 1, and a delay is unity everywhere.
 * So the loop's DC gain WAS its decay gain, and an offset that arrived
 * settled at x/(1-krt) -- fifty times over at DECAY 127.
 *
 * fx_rv_mul truncates toward zero, which is symmetric, so the loop does not
 * MANUFACTURE offsets; that argument is sound and is not what this is for.
 * What it does nothing about is offsets that ARRIVE -- a saw or a pulse that
 * is not DC-free, an asymmetric waveshaper, an envelope that opens off zero
 * -- and, in the shimmer, the ones the pitch shifter's crossfade makes out
 * of content the input never had.
 *
 * DIRECT FORM, not the one-pole in fm1_tpt.h:
 *
 *     y[n] = x[n] - x[n-1] + R*y[n-1]
 *
 * fm1_tpt1_t would work and would be better behaved at a corner near
 * Nyquist, which is the one place this never goes. It costs a high-pass
 * output built from a low-pass state -- two multiplies and three adds --
 * against this form's ONE multiply and two adds, and it carries a Q24
 * coefficient this does not need. At 5 Hz the difference in response
 * between the two is below the fixed-point floor. Cheaper wins.
 *
 * R = 1 - 2*pi*fc/fs. At the network's 22,050 Hz, Q12 steps the corner
 * coarsely down here -- 4089 is 6.3 Hz, 4090 is 5.1 Hz, 4091 is 4.0 Hz --
 * and any of the three is inaudible. 4090 is taken because 5 Hz is two
 * octaves below the lowest note the instrument makes and the pole is still
 * far enough from 1.0 that truncating the Q12 multiply toward zero cannot
 * stall the state: the blocker is strictly contracting, exactly like
 * fx_rv_mul elsewhere in the loop, so it cannot sustain a cycle of its own.
 *
 * WHERE IT GOES is the part that is not free to choose. Inside the loop and
 * immediately after the damping filter:
 *
 *   - INSIDE, not on the input. An input blocker stops what arrives and
 *     nothing that is generated in the loop, and the generated ones are the
 *     ones that live for ever.
 *   - AFTER the damping filter, because that filter's state is itself an
 *     integrator of whatever DC is present, and feeding it clean is the
 *     point.
 *   - NOT at the output. That hides the rumble and leaves the loop's
 *     headroom being eaten by it, which is the half of the fault that
 *     reads as "it goes weird after twenty seconds".
 */
#define FM1_RV_KHP   4090       /* 1 - 2*pi*5.14/22050, Q12 */

#define FM1_RV_KAP   2560       /* hall diffusion,  0.625 in Q12 */
#define FM1_RV_KAPP  2867       /* plate diffusion, 0.700 -- denser */

/* DIFFUSION, from a knob, around the room's own figure.
 *
 * rv_kap was already a per-channel variable that the three reverb TYPES
 * set from one of the two constants above; it only ever needed a control
 * pointed at it. The centre of the knob IS the room's value, so a patch
 * that does not touch it sounds exactly as it did.
 *
 * Bounded well short of 1.0: an allpass coefficient at unity is not more
 * diffuse, it is a resonator, and the whole topology depends on these
 * staying allpasses. 0.30 .. 0.86 in Q12. */
static inline int32_t fm1_rv_kap(uint8_t v, uint8_t room)
{
    int32_t mid = (room == RV_HALL) ? FM1_RV_KAP : FM1_RV_KAPP;
    int32_t lo = 1229, hi = 3523;               /* 0.30 .. 0.86 */
    return v < 64 ? lo + ((mid - lo) * (int32_t)v) / 64
                  : mid + ((hi - mid) * ((int32_t)v - 64)) / 63;
}
/* Shimmer's fixed damping. Brighter than it looks it should be, because
 * the damping is what EVENTUALLY stops the octaves climbing -- too much of
 * it and the shifted content is eaten after two passes and there is no
 * shimmer, only a dull reverb. */
#define FM1_RV_KLPS  3686       /* 0.90 */

/* Makeup for the pitch shifter's own loss.
 *
 * Two taps half a buffer apart read the same signal at different phases,
 * so where they cross-fade they partly cancel: the shifter is not unity.
 * `make -C dsp verb` measures it at 0.858 on a 220 Hz tone. Left
 * uncorrected, each trip round the loop loses that on top of the decay and
 * the shimmer dies faster than the reverb under it, which is backwards.
 *
 * 1.14, set BELOW the 1.166 that would cancel the loss exactly. The
 * shifted tap is inside the loop, so a makeup that over-corrects turns a
 * decay of krt^2 into something above 1.0 -- which is the same mistake the
 * first shimmer made in a different form, and the reason this number came
 * from the probe rather than from arithmetic. */
#define FM1_RV_SHMK  4669       /* 1.14 in Q12 */

/* --- the shimmer's pitch shifter ------------------------------------------
 *
 * Lives above the plate's lines, which end at 10122, so only the plate-sized
 * rooms can carry one. 10122 + 4096 = 14218 of 16384.
 *
 * Two taps reading the same buffer twice as fast as it is written, half a
 * buffer apart, crossfaded triangularly so the wrap is never heard. That is
 * the oldest trick for an octave up and it is the right one here: it needs
 * no FFT, no window table, and its artefacts -- a slight warble at the
 * crossfade rate -- are inaudible inside a reverb tail, which is the one
 * place a cheap pitch shifter is flattered rather than exposed.
 *
 * The two gains are triangles half a cycle apart, so they sum to exactly
 * 1.0 at every phase. Constant amplitude rather than constant power, which
 * is correct here because the two taps are the same signal at different
 * delays and correlate rather than add in quadrature.
 *
 * 2048 samples at the network's 22.05 kHz is a 93 ms window: long enough
 * that the warble is slow, and it sits above the plate's 5062. */
#define FX_SH_B      5062u
#define FX_SH_N      2048u
#define FX_SH_MASK  (FX_SH_N - 1u)
#define FX_SH_INC   0x200000u   /* 2^32 / 2048: one window per N samples */
/* 0.50000 Hz and 0.30573 Hz, as a 32-bit phase increment at the HALF rate
 * the network runs at -- twice what they would be at 44.1 kHz.
 *
 * THE PAIR MUST NOT LOCK, AND THE PAIR THAT WAS HERE DID. 97390 and 58434
 * are 19478 x 5 and 19478 x 3: an exact 5:3, and the comment that used to
 * sit here claimed the opposite ("mutually irrational enough that the two
 * never settle into a pattern"). They settled into one every ten seconds
 * -- measured at 9.99 s, after which both LFOs are back within a
 * thousandth of a cycle of where they started, and stay that way for ever.
 * On a short tail nobody hears it; on a held drone at a long DECAY it is
 * the ten-second breathing in the texture.
 *
 * 97391 and 59551 instead, and the arithmetic for why:
 *
 *   gcd(97391, 59551) = 1. The ratio is already in lowest terms, so the
 *   smallest n at which the pair comes back into phase EXACTLY is 97391
 *   cycles of LFO1 = 2^32 samples = 194,783 s = 54.1 HOURS. Both
 *   increments are odd, so 2^32 samples is also when the two 32-bit
 *   accumulators are literally back at zero together: nothing about this
 *   pair repeats before then.
 *
 *   The nearest APPROXIMATE return -- both LFOs within 1/256 of a cycle of
 *   their start -- is at n = 6,923,567 samples = 314 s, five minutes and a
 *   bit, against the old pair's 9.99 s. Loosen the window to 1/64 of a
 *   cycle and the first near-coincidence is at 36 s; some near-coincidence
 *   is unavoidable at these rates, by the pigeonhole principle. What is
 *   avoidable is an exact one that recurs, and 5:3 was exactly that.
 *
 * All three figures come from advancing both accumulators sample by sample
 * and looking (scripts are scratch; test_mix's test_verb_lfo_lock holds the
 * property). The price is 1.9% on the second rate: 0.30573 Hz, not 0.3. */
#define FM1_RV_INC1 97391u
#define FM1_RV_INC2 59551u

struct fx_chan_t {
    uint8_t  type;
    uint8_t  p1, p2;
    /* THE SIXTEEN SLOTS AS SET. p1/p2/p3 above stay as the engine's own
     * names for the first three type parameters; this is what the screen
     * and the patch read back, and what the per-type dispatch writes. */
    uint8_t  p[FM1_FX_NPARM];        /* meaning is per type; see fx_chan_tick */
    uint8_t  mix;           /* dry/wet for this channel, 0..127 */
    /* FOUR cables out, each a destination and a gain -- the same fan-out a
     * voice has. An effect with one cable could only ever be in series;
     * with four it can feed the mix and another effect at once, which is
     * what "patchbay" was supposed to mean. `---` unplugs a cable. */
    uint8_t  dest[FM1_NODE_OUTS];
    uint8_t  gain[FM1_NODE_OUTS];

    uint32_t phase;         /* chorus LFO */

    /* Does this effect READ the delay line? Only the chorus does.
     *
     * The line was written on every sample by every active channel
     * regardless of type, so a LOWPASS channel spent two stores a sample --
     * 2 KiB a block -- filling an 8 KiB buffer it never looked at. That is
     * pure plumbing, and plumbing is most of what an FX channel costs:
     * measured, FX_LP came to 3.07% of the audio budget where two
     * Svf.Process calls account for about 1.6% of it.
     *
     * Decided when the type changes, not tested per sample. */
    uint8_t  taps;
    /* HAS ANYTHING WRITTEN THE LINE SINCE IT WAS LAST ZEROED?
     *
     * The clear on a type change exists so that a delay switched on into a
     * reverb's leftovers cannot replay them (fx_chan_set_type). That is a
     * statement about what the INCOMING type will read, and it is satisfied
     * exactly when the line is known to be zero -- so the clear is owed only
     * when the incoming type reads the line AND something has written it.
     *
     * Seven of the ten types never touch `line` at all, so without this flag
     * the ALGORITHM knob pays a 32 KiB scrub at every detent to hand a clean
     * buffer to an effect that will not open it, and pays it again on the way
     * back past the same detent. One byte makes the clear owed once per
     * line-using effect that is actually loaded. */
    uint8_t  line_dirty;
    /* P1 again, Q8 -- the chorus reads the byte, the filters read this. */
    int32_t  p1_q8;
    /* TRAPEZOIDAL, like the voice filter. These were braids::Svf, which is a
     * Chamberlin and is only well behaved below about fs/6 -- the same
     * ceiling that made the voice's 24 dB lowpass stop opening at a real
     * 1909 Hz while its panel read 12.5 kHz. The rack had it too, silently.
     *
     * Two of them, one per channel side, because the rack is stereo. */
    /* THE RACK'S FILTERS HAVE A SLOPE NOW (P3). Three stages per side,
     * exactly as the voice filter carries them: the one-pole for 6 dB, the
     * SVF for 12, and the SVF twice for 24. The response is picked at the
     * output rather than configured in, so a cascade is the same call
     * again.
     *
     * 12 dB was all there was and is still the default -- P3's default maps
     * to FP_12 (fm1_fx_poles), so no patch changes character by gaining a
     * control. */
    fm1_tpt_t   tpt[2];
    fm1_tpt_t   tpt2[2];    /* the second pair, for 24 dB */
    fm1_tpt1_t  tpt1[2];    /* one pole, for 6 dB */
    uint8_t     poles;      /* FP_* */
    /* The cascade's tuning multiplier on g, Q24, cached exactly as the voice
     * filter caches it (fm1_filter_t::casc_g). Derived when RESONANCE or
     * SLOPE moves -- five integer square roots and two reciprocals -- so a
     * CUTOFF that moves every block only pays for one 64-bit multiply.
     * 1 << 24 (a no-op) at every slope that is not a cascade. */
    int32_t     casc_g;

    /* CRUSH. The downsampler is a phase accumulator exactly like an
     * oscillator -- add cr_inc every sample, latch whenever it crosses 1.0
     * -- which is what lets the rate be FRACTIONAL. A "hold for N samples"
     * counter would have given eight usable settings across the knob and
     * then eight more that all read 1, which is the collapse DRIFT and
     * GLIDE were both caught doing (docs/BUG_FAMILIES.md, bug family 3).
     *
     * cr_inc and cr_step are derived when a knob moves, not per sample:
     * cr_step needs a divide to get from the knob to a bit count. */
    uint32_t cr_acc;        /* Q16, wraps at 1.0 */
    uint32_t cr_inc;        /* Q16, from fm1_crush_inc[] */
    int32_t  cr_step;       /* quantiser step in bus units; 1 is transparent */
    int32_t  cr_hold[2];    /* the held sample, already quantised */

    /* DELAY. d_q8 CHASES d_tgt rather than jumping to it, which is what
     * makes turning TIME a tape glide instead of a click: a delay line read
     * at a suddenly different point is a discontinuity, and there is no
     * crossfade cheap enough to hide one at this sample rate. The slew rate
     * is a pitch bend of about two semitones while the knob moves. */
    int32_t  d_q8;          /* current read offset, Q8 FULL-RATE samples */
    int32_t  d_tgt;         /* where TIME says it should be */
    /* AND THE SAME PAIR FOR THE RIGHT TAP, in Q8 full-rate samples -- NOT a
     * ratio that gets multiplied in on the read.
     *
     * The ratio is what SPREAD sets (d_rmul), but slewing the RATIO moves
     * the tap by TIME/256 samples per unit: 256 samples a step at the
     * longest time, which is a tear and not a glide. So the ratio is turned
     * into a target in samples when the knob moves, and the tap chases it
     * here at exactly the rate d_q8 chases d_tgt -- the two taps then bend
     * by the same interval during any gesture, which is the audible
     * property FM1_FX_DSLEW is tuned for. docs/dsp/DELAY.md 2.4, 6.5.
     *
     * It also takes the multiply OUT of the per-sample path: the read is a
     * shift now, where it used to be a multiply and two shifts. */
    int32_t  d_rq8;         /* current right-tap offset, Q8 full-rate */
    int32_t  d_rtgt;        /* where SPREAD x TIME says it should be */
    /* THE LINE RUNS AT FS >> d_sh. See FM1_FX_DSPAN in fm1_route.h: 16384
     * samples reach 0.37 s at the full rate and 1.49 s at a quarter, and
     * a short delay has no use for the length while a long one has little
     * use for the bandwidth.
     *
     * d_w is the delay's OWN cursor, advancing once per line sample rather
     * than once per input sample -- which is why it could no longer borrow
     * the rack's shared one. d_ph counts input samples within a line step;
     * d_in accumulates them so the write is their average rather than
     * whichever one happened to land on the step (that would be a plain
     * decimation, and it aliases). */
    uint32_t d_w;
    uint8_t  d_sh;
    uint8_t  d_ph;
    int32_t  d_in;
    /* The last two taps, so the output can be interpolated between line
     * steps instead of held. A zero-order hold at a quarter rate is an
     * 11 kHz staircase on the wet path, which is a different and much
     * worse artefact than the bandwidth limit the rate implies. */
    int32_t  d_pl, d_cl, d_pr, d_cr;

    /* --- TEMPO SYNC AND THE CROSSFADE ------------------------------------
     *
     * d_sync is the subdivision, 0 = OFF and TIME is the knob. When it is
     * on, the tempo decides the time and TIME does nothing -- which is the
     * honest behaviour, and the panel prints the division so the knob that
     * stopped working says why.
     *
     * WHY THESE FIVE WORDS EXIST AT ALL. Every other way of reaching a new
     * delay time in this file GLIDES: d_q8 walks to d_tgt at FM1_FX_DSLEW
     * and the walk is a tape bend, up to an octave across a full sweep, and
     * that bend is the control's whole character (see FM1_FX_DSLEW). It is
     * exactly wrong for sync. A synced delay has to be AT the subdivision,
     * so changing subdivision has to be a JUMP -- and a jump in a delay tap
     * is a click, because the read position moves discontinuously through
     * a buffer full of audio.
     *
     * So a sync change does not move the tap. It opens a SECOND tap at the
     * old position and fades to the new one. d_xf counts down line steps;
     * at zero the old tap is gone and the extra reads stop. Cost while
     * idle: one compare per line step. Cost during: two more fx_line_read,
     * for about twenty milliseconds.
     *
     * d_xsh IS SEPARATE FROM d_sh AND MUST BE. A long jump changes the rate
     * stage, and the outgoing tap's audio was WRITTEN at the old rate, so
     * it has to be read with the old shift or the position is wrong by a
     * factor of two. Reading it correctly still plays it back at the new
     * rate -- the line only steps once per period and there is one period
     * -- so a stage-crossing fade pitches its outgoing half by an octave
     * while it dies. That is audible if you listen for it across the one
     * boundary a sweep crosses, and it is the best available: the buffer
     * genuinely holds two different sample rates at that moment, and the
     * alternative is a click or a dropout. Within a stage, which is every
     * subdivision change at a fixed tempo, the fade is clean. */
    uint8_t  d_sync;        /* FM1_SY_*, 0 = off */
    int32_t  d_xq8, d_xrq8; /* the OUTGOING taps, frozen where they were */
    uint8_t  d_xsh;         /* and the rate stage they were written at */
    uint16_t d_xf;          /* line steps left in the fade, 0 = not fading */

    int32_t  fb;            /* feedback, Q7, 0 .. 122 (0.95) */
    fm1_tpt1_t damp;        /* one pole in the feedback path: repeats darken */

    /* REVERB. One cursor per line rather than a shared write pointer:
     * Clouds masks a single pointer against a power-of-two buffer, which
     * costs nothing there and would cost a modulo here, since these ten
     * lengths are not powers of two. An increment and a compare is less. */
    uint16_t rv_c[FM1_RV_NLINE];
    /* What the last write to each line threw away, carried into the next
     * one. The whole of the noise shaping's state -- see fx_rv_packe. */
    int8_t   rv_pe[FM1_RV_NLINE];
    /* And the same for the two Q12 multiplies in each allpass, and for the
     * decay scalar in each half. See fx_rv_mule. */
    int16_t  rv_me[FM1_RV_NLINE][2];
    int16_t  rv_ke[2];
    int8_t   rv_pre_e;                  /* and one for the pre-delay line */
    int32_t  rv_lp[2];                  /* the two damping states */
    /* THE DC BLOCKERS, one per half of the figure of eight. Two words each:
     * the previous input and the previous output. See FM1_RV_KHP. */
    int32_t  rv_hx[2];                  /* x[n-1] */
    int32_t  rv_hy[2];                  /* y[n-1] */
    uint32_t rv_ph[2];                  /* the two modulation LFOs */
    int32_t  rv_krt;                    /* DECAY, Q12 */
    int32_t  rv_klp;                    /* DAMP, Q12: 4096 is a wire */
    int32_t  rv_kap;                    /* diffusion, Q12: per room */
    uint16_t rv_pre;                    /* PREDELAY, line samples */
    uint16_t rv_atk;                    /* ATTACK spread, line samples */
    uint16_t rv_pw;                     /* the pre-delay write cursor */
    uint16_t d_rmul;                    /* right tap, Q8 of the left's time */
    uint8_t  rv_geo;                    /* RV_G_HALL or RV_G_PLATE */
    /* THE ROOM'S GEOMETRY, COPIED IN rather than indexed out of a table
     * by room on every access.
     *
     * Indexing FX_RV_B[rv_geo][n] in the sample loop cost 31,232 cycles a
     * block -- 2.2% of the audio budget -- over the one-dimensional
     * version, because every one of the twenty-odd line accesses per
     * sample grew a row computation. Forty-eight bytes a channel buys all
     * of it back. */
    uint16_t rv_b[FM1_RV_NLINE];        /* base of each line */
    uint16_t rv_len[FM1_RV_NLINE];      /* and its length */
    uint16_t rv_tap2;                   /* where del2 is read */
    uint16_t rv_sm[3];                  /* AP1 smear: base, depth, write */
    int32_t  rv_gain;                   /* input gain, Q12: base x decay */
    uint16_t rv_gbase;                  /* the room's own figure */
    uint8_t  rv_dcy;                    /* the DECAY knob, for FM1_RV_DCOMP */
    uint16_t rv_dstr;                   /* how much of it this room wants
                                         * below DECAY 100 ... */
    uint16_t rv_dstc;                   /* ... and above it */
    uint16_t rv_trim;                   /* and the room's own level trim */
    uint16_t rv_out;                    /* room-to-room makeup, Q12, at the
                                         * OUTPUT -- see FM1_RV_OTRIM */
    /* SHIMMER only. rv_shim is zero for the other two rooms, which is what
     * switches the pitch shifter off -- there is no second code path. */
    int32_t  rv_shim;                   /* how much octave is fed back, Q12 */
    uint32_t rv_shp;                    /* crossfade phase */
    uint16_t rv_shw;                    /* write head in the pitch buffer */
    /* Half-rate plumbing: which sample of the pair we are on, the first
     * sample's input held for averaging, and the last two network outputs
     * to interpolate between. */
    uint8_t  rv_odd;
    int32_t  rv_hin[2];                 /* this pair's even sample */
    int32_t  rv_hpv[2];                 /* the previous pair's odd sample */
    int32_t  rv_hl[2], rv_hr[2];

    /* Input accumulator. Persists ACROSS samples, which is what gives a
     * backward cable its one-sample delay for free. */
    int32_t  acc[2];

    /* int32, not int16.
     *
     * The comb taught this one: its delay line stored Q15 and saturated
     * INSIDE the loop, before any output gain, so it never showed as clipping
     * in a rendered file -- it just sounded harsh, and cost a day to find.
     * This sits on a bus carrying up to 4.0, so an int16 line would clip on
     * every loud patch for exactly the same invisible reason.
     *
     * -- and that is still true, which is why fx_line_pack scales the bus by
     * four on the way in and soft-clips rather than saturating. The line
     * reaches 4.0; it costs two bits of resolution, and it bought 16 times
     * as many samples, which is the difference between a chorus and a
     * delay. See the size arithmetic in fm1_route.h.
     *
     * A UNION, because that trade is not the right one for every effect.
     * The chorus and the delay want samples and can afford the two bits;
     * the reverb cannot, and reads the same 32 KiB as 8192 int32 words at
     * full bus resolution. One effect is loaded at a time and the buffer is
     * cleared on every type change, so the two views never meet. */
    union {
        int16_t s16[FM1_FX_LINE];
        int32_t s32[FM1_FX_LINE / 2];
    } line;

};

struct fx_rack_t {
    fx_chan_t ch[FM1_FX_CHANS];
    uint32_t  cursor;       /* delay write position, continuous across blocks */

    /* FRAMES PER QUARTER NOTE, Q8, 0 = no clock has been seen.
     *
     * Kept on the RACK and not on the channel because it is one fact about
     * the world that every channel reads -- four copies could not disagree
     * usefully, and the snap it drives is a block-rate event anyway. The
     * delay's sample loop never looks at it. */
    uint32_t  fpq_q8;

    /* What this sample's channels sent to a MIX BUS. The rack cannot write
     * the bus buffers itself -- they belong to the engine, not the patchbay
     * -- so a channel pointing at one drops its output here and the caller
     * drains it. Only the per-sample path needs this; the block path adds
     * straight into the bus. */
    int32_t   mix_l[FM1_MIX_CHANS], mix_r[FM1_MIX_CHANS];
};

/* --- the sample line ------------------------------------------------------
 *
 * Bus units in, int16 out, scaled by four -- and SOFT clipped, not
 * saturated. The difference matters: a hard clip inside a feedback loop is
 * the comb's original fault, invisible in a rendered file and audible as
 * harshness.
 *
 * What that gives, measured in test_mix and not estimated here:
 *
 *     up to 2.0     exact
 *     3.0           2.87   (-0.4 dB)
 *     4.0           3.50   (-1.2 dB)
 *     above 6.0     4.00, the ceiling
 *
 * Four is "about 4.0 with four voices at full level", the figure this
 * header gives for the bus itself, so the line's ceiling and the bus's
 * realistic peak are the same number by construction. The knee between 2.0
 * and 4.0 is the price of two extra bits of resolution on every repeat,
 * which is the trade worth making on a tail you hear for thirty seconds.
 *
 * TRUNCATED TOWARD ZERO, which is neither of the two obvious choices and is
 * the only one that works here.
 *
 *   - A plain `>> 2` floors toward minus infinity. That is a half-LSB of DC,
 *     and a half-LSB of DC inside a feedback path is not a half-LSB any
 *     more: at 0.95 it accumulates twenty times over.
 *
 *   - Rounding to nearest has no DC, and AMPLIFIES small values. 2 and 3
 *     both round to 1, which unpacks to 4 -- so the quantiser's output can
 *     be twice its input. With feedback near 1 that is a limit cycle, and
 *     it was not a theoretical one: the reverb was measured idling at a
 *     constant 4 bus units for ever at DECAY 10, and GROWING from 30 to a
 *     steady 73 at DECAY 127. An impulse that gets louder is not a reverb.
 *
 * Truncating toward zero is symmetric, so there is no DC, and strictly
 * contracting -- |unpack(pack(x))| <= |x| for every x -- so anything
 * circulating below the LSB dies instead of sustaining. The dead zone it
 * leaves at zero is what buys that, and a dead zone 78 dB down is the
 * cheapest thing in this file.
 */
static inline int16_t fx_line_pack(int32_t x)
{
    int32_t q = x >= 0 ? x >> 2 : -((-x) >> 2);
    return (int16_t)fm1_soft_clip(q);
}

/* WHY THE REVERB DOES NOT USE ANY OF THIS.
 *
 * Two bits of resolution is a fair price on a delay, which re-quantises
 * once per repeat. The reverb re-quantises every line sixteen times a
 * second, and the tail has to fall sixty decibels while it does -- so the
 * quantiser is not a noise floor there, it is an energy sink, and all three
 * roundings were measured failing in a different direction:
 *
 *   round to nearest   limit cycle. DECAY 10 idled at a constant 4 bus
 *                      units for ever; DECAY 127 GREW from 30 to 73.
 *   truncate to zero   no cycle, and the 20-second setting fell silent in
 *                      1.8 -- the error is 2 units a sample against a tail
 *                      that sits near 90.
 *   error feedback     unbiased, no cycle, 5 seconds instead of 20. The
 *                      decay still accelerated as the tail got quiet,
 *                      which is the signature of a level-dependent sink.
 *
 * None of those is a rounding mistake; the LSB is simply too close to the
 * tail. So the reverb reads the SAME 32 KiB as int32 instead -- half as
 * many slots, full bus resolution, no packing in the loop at all. It costs
 * nothing, because the network fits in 8094 of the 8192 words available,
 * and the decay is then exactly what the feedback gain says it is.
 */

static inline int32_t fx_line_get(int16_t v) { return (int32_t)v << 2; }

/* Read `d_q8` samples back from `w`, interpolated between the two
 * neighbouring samples so a moving delay time glides rather than steps.
 *
 * The interpolation shift floors on negatives, which this file's own rules
 * normally forbid. It is left that way deliberately: the error is a quarter
 * of one line LSB, it does not accumulate -- nothing reads this value twice
 * -- and the chorus has interpolated exactly this way since it was written.
 * The pack above is the one in the feedback path, and that one rounds.
 */
static inline int32_t fx_line_read(const int16_t *line, uint32_t w, int32_t d_q8)
{
    uint32_t di = (uint32_t)(d_q8 >> 8), df = (uint32_t)(d_q8 & 0xFF);
    uint32_t r0, r1;
    int32_t  a, b;

    if (di > FM1_FX_LINE - 2u) di = FM1_FX_LINE - 2u;
    r0 = (w - di) & FM1_FX_LMASK;
    r1 = (r0 - 1u) & FM1_FX_LMASK;
    a = fx_line_get(line[r0]);
    b = fx_line_get(line[r1]);
    return a + (((b - a) * (int32_t)df) >> 8);
}

/* Halve, and quarter, without a floor. Used inside the reverb's loop, where
 * a shift's half-LSB would be multiplied by the feedback gain and come back
 * round again -- the same argument fx_line_pack makes, in a network that
 * circulates eight times as often. */
static inline int32_t fx_half(int32_t x)
{ return x >= 0 ? (x + 1) >> 1 : -((-x + 1) >> 1); }

/* How fast TIME glides, Q8 FULL-RATE samples per input sample.
 *
 * THE ARITHMETIC, at 44.1 kHz, against the range this delay actually has:
 *
 *     travel   = 65504 - 441          = 65063 samples
 *              = 65063 << 8           = 16,656,128 in Q8
 *     at 128   : 16,656,128 / 128     = 130,126 samples = 2.951 s
 *     at  32   : 16,656,128 /  32     = 520,504 samples = 11.803 s
 *
 * 32 was right for the range that existed when it was written: the line only
 * reached 16376 samples then, so a full sweep was 15935 << 8 = 4,079,360 Q8
 * and crossed in 127,480 samples -- 2.891 s, which is the "three seconds"
 * its old comment claimed. The line learned to run at FS >> d_sh and the
 * maximum went to 65504 (fm1_route.h FM1_FX_DSPAN); the constant did not,
 * and a full sweep has been taking 11.8 s ever since. Measured, both ways,
 * by stepping the knob end to end and counting samples until d_q8 == d_tgt.
 *
 * WHY A CONSTANT RATE IN SAMPLES AND NOT IN TIME. The tap is read as
 * `d_q8 >> sh`, so per LINE step the read offset moves by DSLEW/256 line
 * samples whatever the stage is -- the line runs 1 << sh times slower and
 * the step accumulates 1 << sh times longer, and the two cancel exactly.
 * That is what makes the pitch bend a property of this constant alone:
 *
 *     lengthening   ratio 1 - 128/256 = 0.500   -12.00 semitones
 *     shortening    ratio 1 + 128/256 = 1.500   + 7.02 semitones
 *       (at 32 it was 0.875 / 1.125, i.e. -2.31 / +2.04 semitones)
 *
 * Scaling the step by the stage instead -- `DSLEW << sh` -- would cross the
 * range in 2.95 s at EVERY stage and leave the short times exactly as they
 * are, but it buys that by making the bend depend on which rate stage the
 * knob happens to be sitting in: the same gesture would bend two semitones
 * below 371 ms and an octave above 761 ms, and the stage boundary is already
 * the one place in this effect where a discontinuity cannot be hidden
 * (fx_chan_set_p1_q8, and docs/dsp/DELAY.md 1.7). The bend is the audible
 * part of this control and it is kept the same everywhere; the traverse is
 * what gets fixed. The price is that it IS a deeper bend than it was -- an
 * octave down on a full sweep rather than two semitones -- and that is the
 * trade a single constant makes, because the two are the same number. */
#define FM1_FX_DSLEW  128

/* WHERE THE RIGHT TAP IS HEADING, in Q8 full-rate samples: the left tap's
 * TARGET times the SPREAD ratio.
 *
 * From d_tgt and not from d_q8, exactly as d_sh is taken from the target
 * (fx_chan_set_p1_q8): both taps then glide at the same rate toward
 * positions that are already in the right proportion, instead of the right
 * one chasing a target that is itself moving. The ratio is only momentarily
 * off during a TIME sweep, and the right tap arrives first because it has
 * less distance to cover.
 *
 * `d_tgt >> 8` BEFORE the multiply. d_tgt reaches 65504 << 8 and the ratio
 * reaches 256, so the product in Q8 would be 4.29e9 and overflow; taken in
 * whole samples it peaks at 16,769,024 and fits with seven bits to spare.
 * The cost is the dropped Q8 fraction of d_tgt -- 1/256 of a sample, which
 * docs/dsp/DELAY.md 1.8 prices at 0.055 dB of interpolator error at 16 kHz
 * and is three orders below D7's eight-sample tolerance. */
static inline int32_t fx_dly_rtgt(const fx_chan_t *c)
{
    return (c->d_tgt >> 8) * (int32_t)c->d_rmul;
}

/* HOW LONG THE CROSSFADE IS, in LINE steps.
 *
 * In line steps and not in milliseconds, which makes it 5.8 ms at the full
 * rate and 23.2 ms at a quarter. That scaling is wanted rather than
 * tolerated: a stage-2 delay is already a 11 kHz signal and its taps are
 * further apart, so it needs the longer fade, while a 10 ms slapback would
 * be smeared by one. The number itself is a power of two so the mix below
 * is a shift.
 *
 * LINEAR, NOT EQUAL-POWER. Two delay taps at different times are
 * uncorrelated, so a linear fade dips about 3 dB in the middle where an
 * equal-power one would not. It is 6 ms of a tail that is being replaced
 * anyway, and the alternative is a sine table lookup twice per line step
 * for the duration -- measured against what it buys, it is not worth it.
 * It is written here so the next person does not have to rediscover that
 * the dip is deliberate. */
#define FM1_FX_XFADE  256u
#define FM1_FX_XSHIFT 8

/* SNAP THE DELAY TO A NEW TIME, fading rather than gliding or clicking.
 *
 * `t_q8` is the new left-tap time in Q8 full-rate samples. Called when the
 * subdivision changes and when the tempo moves enough to matter -- never
 * per sample, and never at all when SYNC is off.
 *
 * THE THRESHOLD IS WHY THIS DOES NOT CHATTER. The tempo estimate is a
 * smoothed measurement of a jittery signal and it never settles exactly,
 * so re-deriving the time every block would re-snap every block and the
 * delay would be in a permanent crossfade. A move under 1/64 of the
 * current time is under 1.6%, which is below what anyone hears on a delay
 * tap and far inside the estimator's own noise, so it is ignored. A real
 * tempo change clears it immediately.
 *
 * A FADE ALREADY RUNNING IS NOT RESTARTED FROM THE CURRENT TAP. If a
 * second change lands mid-fade, the outgoing tap stays where it was: it
 * is already dying and the new target is what matters. Restarting would
 * make a fast sequence of changes hold a stale tap open indefinitely. */
static inline void fx_dly_snap(fx_chan_t *c, int32_t t_q8)
{
    int32_t d = t_q8 - c->d_tgt;
    if (d < 0) d = -d;
    if (d <= (c->d_tgt >> 6)) return;

    if (c->d_xf == 0u) {
        c->d_xq8  = c->d_q8;
        c->d_xrq8 = c->d_rq8;
        c->d_xsh  = c->d_sh;
    }
    c->d_xf = FM1_FX_XFADE;

    /* The target AND the position, together: this is a jump, so there is
     * nothing left for fx_delay1's chase to do. */
    c->d_tgt = c->d_q8 = t_q8;
    c->d_sh  = (uint8_t)fm1_fx_delay_stage(t_q8 >> 8, c->d_sh);
    c->d_rtgt = c->d_rq8 = fx_dly_rtgt(c);
}

/* HICUT: where the delay's feedback damping sits, from slot 3.
 *
 * 1 kHz at the bottom of the knob to 18 kHz at the top, exponential, which
 * is docs/dsp/DELAY.md 2.3's range. The one-pole is already in the loop
 * (fx_delay1, c->damp); this is only the map from the knob to its corner,
 * so it costs nothing per sample -- it runs when the knob moves.
 *
 * THE UNITS ARE THE TUNING TABLE'S, NOT MIDI. fm1_tpt_g() is indexed in
 * 1/128 semitone and its table is offset by FM1_TPT_CUT_OFFSET = 8
 * semitones (fm1_tpt.h), so the argument for note `n` is (n - 8) * 128.
 * This is worth stating because the line it replaces did not: fx_chan_init
 * called fm1_tpt1_set_pitch(&c->damp, 108 * 128) under a comment reading
 * "Note 108 is 4186 Hz", and the offset put the real corner at note 116 --
 * 6645 Hz, measured, not 4186.
 *
 *     knob 0   -> note  83.21  ->  1000 Hz
 *     knob 64  -> note 108.42  ->  4291 Hz   (DELAY.md 2.3's 4186 default,
 *                                             which is 0.11 of a knob step
 *                                             away, i.e. knob 63)
 *     knob 127 -> note 133.25  -> 18000 Hz
 *
 * No branch at the top of the knob: 18 kHz is as transparent as a one-pole
 * gets and it is reached by coefficient, because a conditional bypass would
 * change the loop's group delay by a sample at one knob position and that
 * is a click when the knob crosses it (DELAY.md 2.3).
 *
 * The endpoints are pre-solved rather than computed: pitch = (69 - 8 +
 * 12*log2(f/440)) * 128, which is 9627 for 1 kHz and 16032 for 18 kHz. The
 * interpolation between them is one 32-bit multiply and one 32-bit divide,
 * both of which this file already allows at knob rate. */
#define FM1_FX_DAMP_P0  9627       /*  1 kHz, in 1/128 semitone of table */
#define FM1_FX_DAMP_P1  16032      /* 18 kHz */

static inline int32_t fm1_fx_damp_pitch(int32_t q8)
{
    const int32_t span = 127 << 8;
    if (q8 < 0)    q8 = 0;
    if (q8 > span) q8 = span;
    return FM1_FX_DAMP_P0
         + (q8 * (FM1_FX_DAMP_P1 - FM1_FX_DAMP_P0) + (span >> 1)) / span;
}

/* The sample-and-hold increment for a Q8 knob position, interpolated inside
 * the step so SHIFT actually moves the rate rather than the byte. Same shape
 * and same argument as fm1_lfo_inc_q8. */
static inline uint32_t fm1_crush_inc_q8(int32_t q8)
{
    int32_t i, f;
    uint32_t a, b;

    if (q8 < 0) q8 = 0;
    if (q8 > (FM1_CRUSH_RATES - 1) << 8) q8 = (FM1_CRUSH_RATES - 1) << 8;
    i = q8 >> 8;
    f = q8 & 255;
    if (i >= FM1_CRUSH_RATES - 1 || !f) return fm1_crush_inc[i];
    a = fm1_crush_inc[i];
    b = fm1_crush_inc[i + 1];
    return a + (uint32_t)((((uint64_t)(b - a)) * (uint32_t)f) >> 8);
}

/* BITS -> quantiser step, in bus units.
 *
 * 2 bits at the bottom, 16 at the top, and 16 means a step of 1, which is
 * the bus's own resolution -- so BITS at 127 is exactly transparent rather
 * than nearly so. The reference is Q15, not the bus ceiling: a hot bus gets
 * MORE levels out of the same word length, which is what a real converter
 * does too (it clips, it does not rescale).
 *
 * The divide is 32-bit and runs when the knob moves, not per sample. */
static inline int32_t fm1_crush_step(uint8_t p2)
{
    int32_t bits = 2 + ((int32_t)(p2 & 127u) * 14) / 127;
    return (int32_t)1 << (16 - bits);
}

/* DECAY -> the loop gain, Q12, 0.33 to 0.98.
 *
 * Clouds and Rings map this linearly (`0.35f + 0.63f * amount`) and here
 * that put the whole useful range in the top of the knob: the loop is
 * traversed twice per round trip, so the decay goes as krt^2, and a
 * linear krt is a decay time that barely moves until 100 and then runs
 * away. Measured on the linear map, 0..64 covered one second to one and a
 * half, and 64..127 covered one and a half to six.
 *
 * So 1-krt falls as a SQUARE instead, which spreads the decay times
 * evenly across the travel for one multiply at knob rate. (127-p)^2 peaks
 * at 16129 and the product at 4.3e7, both comfortable in int32. */
static inline int32_t fm1_rv_krt(uint8_t p1)
{
    int32_t d = 127 - (int32_t)(p1 & 127u);
    return 4096 - 82 - (2662 * d * d) / (127 * 127);     /* 0.33 .. 0.98 */
}

/* DAMP -> the low pass in each half of the loop, Q12.
 *
 * 0 is 4096, which is literally a wire. That is not a nicety: the filter is
 * inside the loop, so what the player hears is its per-pass attenuation,
 * and a damper that cannot be switched off is a second decay control wired
 * in parallel with the one they actually turned. */
static inline int32_t fm1_rv_klp(uint8_t p2)
{
    /* The bottom is 0.45 rather than 0.3 because the filter now runs at
     * half the sample rate, where the same coefficient is the same corner
     * an octave lower. This keeps the darkest setting where it was. */
    return 4096 - ((int32_t)(p2 & 127u) * 2253) / 127;   /* 1.0 .. 0.45 */
}

/* SHIMMER -> how much of the octave goes back into the loop, Q12.
 *
 * It is a CROSSFADE, not a send, so the full 0..1 is safe: at 4096 the
 * loop tap is entirely the shifted signal and the loop gain is still
 * krt^2. What it costs at the top is the dry tail -- everything climbs,
 * nothing stays put -- which is a sound people want and is why the knob
 * is allowed to reach it. */
static inline int32_t fm1_rv_shim(uint8_t p2)
{
    return ((int32_t)(p2 & 127u) * 4096) / 127;          /* 0 .. 1.0 */
}

/* HOW MUCH OF THE CORRECTION EACH ROOM WANTS, Q12, by RV_* room.
 *
 * These were four fitted constants -- 4096 / 3200 / 0 / 1800 -- tuned until
 * `make -C dsp verb`'s level sweep came out flat, with a story attached to
 * each. The story for HALL was that it "takes none: its level rides on the
 * early reflections, not on what the tank accumulates". That was false. This
 * reverb has NO early-reflection taps: `*wl = acc >> 3` reads one node per
 * half, not Dattorro's seven, so there is nothing for a level to ride on.
 *
 * WHAT WAS ACTUALLY BEING FITTED. The sweep drives a steady 220 Hz sine, and
 * a steady sine does not decorrelate the laps -- it sits on one tooth of the
 * tank's comb, and which tooth depends on the room's loop length. Measured
 * swing from DECAY 20 to 127, uncompensated, at four input frequencies:
 *
 *            110 Hz   220 Hz   440 Hz   880 Hz
 *     ROOM      4.1     14.3     12.0      4.1
 *     PLATE     7.8     15.0      1.2      7.1
 *     HALL     14.2      1.8      9.8      7.5
 *
 * HALL's famous flatness is one cell of that table. It is flat at the one
 * frequency the probe happens to use and swings 14 dB an octave below.
 *
 * DRIVEN WITH NOISE, which does decorrelate the laps and is the only signal
 * the 1/sqrt(1-G^2) law is about, the three plain rooms are the SAME:
 *
 *     DECAY        0     20     40     60     80    100    115    127
 *     ROOM     -7.53  -6.82  -5.77  -4.33  -2.42   0.00   1.85   2.50
 *     PLATE    -7.50  -6.80  -5.76  -4.33  -2.43   0.00   1.86   2.48
 *     HALL     -7.48  -6.77  -5.72  -4.29  -2.37   0.00   1.61   2.09
 *
 * Within 0.06 dB of each other at every setting. There is no per-room
 * physics here at all, so there is no per-room constant: the three take the
 * same number, and it is the one that flattens that measured curve.
 *
 * 3072 rather than 4096 because the measured swing is 10.0 dB against the
 * model's 11.0 -- the laps are not perfectly uncorrelated and the tank is
 * not perfectly settled, which is the residual REVERB.md 2.3 says to expect
 * and to take from the measurement rather than from the formula. Scanned on
 * noise, 3072 leaves 0.93 dB of spread across the whole knob where 4096
 * leaves 2.86 and 0 leaves 8.90.
 *
 * TWO ROOMS DO NEED THEIR OWN NUMBER, and both for reasons in the signal
 * flow rather than in the room.
 *
 * SHIMMER: its loop gain is not krt^2. The pitch shifter sits IN the loop
 * tap with its own makeup (FM1_RV_SHMK), so a lap costs krt^2 times the
 * crossfade loss times that makeup, and the tank's response to DECAY is
 * correspondingly compressed -- 3.5 dB of swing on the same noise scan
 * where the others give 8.9. 1024 is its own optimum, at 1.03 dB of spread.
 *
 * HALL: HEADROOM, and this is a bound rather than a fit. The compensation
 * works by feeding MORE input at short decay, and HALL's input gain is
 * already 819 against the plate's 300 and the room's 250 -- 2.7 times the
 * others, because its tank is the largest and accumulates least per second.
 * There is nothing above it to be raised into. Measured, as compression at
 * DECAY 20 (the same level taken 20 dB down, which is what separates loud
 * from clipping):
 *
 *     DSTR        0    512   1024   1536   2048   2560   3072   4096
 *     compress 0.02   0.61   1.32   2.03   2.71   3.35   3.91   4.82 dB
 *     spread   8.21   6.49   4.93   3.48   2.18   1.30   1.36   3.47 dB
 *
 * So HALL buys level flatness with distortion at a rate none of the others
 * pay, and 1024 is where that stops being worth it: a third of the swing
 * gone for 1.3 dB at the one corner that is a full-scale bus on both
 * channels at the bottom of the decay knob.
 *
 * The rest of HALL's 4.9 dB wants FM1_RV_GAIN[RV_G_HALL] lowered, not a
 * different DSTR. That moves HALL's absolute level, which was set by ear,
 * so it is a separate change and is not made here.
 */
/* --- AND IT TAKES TWO STRENGTHS, NOT ONE --------------------------------
 *
 * One scalar could not flatten any room, and the residual was the same
 * shape in all of them: a BOW, low at both ends of the knob and high in the
 * middle, about 1.0 dB tall. Rescanned after the packer was fixed, the best
 * single strength gave ROOM 0.93, PLATE 1.00 and HALL 1.10 against T5's
 * 1.0 -- and HALL's 1.10 is NOT headroom. That was the old explanation and
 * it is now disproved by measurement: cutting HALL's input by 6, 9 and 12
 * dB (FM1_RV_RTRIM, with FM1_RV_OTRIM giving it back) returns 1.1 dB every
 * time. Nothing is clipping. The curve is the wrong SHAPE.
 *
 * WHAT SHAPE IT SHOULD BE. Back out the compensation from the measurement
 * and ask what correction each knob setting actually wanted, as a fraction
 * of what sqrt(1 - krt^4) asks for:
 *
 *     DECAY        20     40     60     80    100    127
 *     wanted     0.97   0.90   0.85   0.76     --   0.46
 *
 * That is not a constant and no constant fits it. It is near ONE below
 * DECAY 100 and near a HALF above, and there is a reason rather than a
 * curve-fit: 1/sqrt(1 - G^2) is the SETTLED level, the sum of infinitely
 * many laps, and above DECAY 100 the tank never settles. RT60 is 20 s at
 * DECAY 100 and 45 s at 127; a note is not 45 seconds long, the test's own
 * excitation is 5, and a correction derived from an asymptote the signal
 * never reaches over-corrects by exactly the amount the signal falls short.
 * Below DECAY 100 the tail is seconds and the asymptote is reached, which
 * is why the boost side wants the model almost exactly as written.
 *
 * So the strength is split at the table's own normalisation point -- which
 * is DECAY 100, where FM1_RV_DCOMP is 4096 and the correction is zero, so
 * the two halves meet at the same value and the gain stays continuous in
 * the knob. Scanned on the same noise sweep T5 uses:
 *
 *                  one strength      two strengths
 *     ROOM          0.93 dB           0.66 dB
 *     PLATE         1.00              0.61
 *     HALL          1.10              0.62
 *     SHIMMER       0.80              0.80  (unchanged -- see below)
 *
 * It costs one more uint16 a room, one compare and nothing per sample:
 * fx_rv_regain runs when a knob moves.
 */
static const uint16_t FM1_RV_DSTR[RV_NROOM] = {
    4096,       /* ROOM    -- the model, in full, below DECAY 100 */
    4032,       /* PLATE   -- the same to within a scan step */
    3904,       /* HALL    -- and the same again. There is no per-room
                 * physics on this side either; see the table above. */
    1024,       /* SHIMMER -- its loop gain is not krt^2: the shifter is in
                 * the loop tap and has its own makeup, and it is the one
                 * room nothing here is allowed to move */
};

/* The same, for the half of the knob ABOVE the normalisation point, where
 * the settled-level model asks for roughly twice the correction the tank
 * can actually use. SHIMMER takes the same number on both sides, so its
 * input gain is bit-for-bit what it was. */
static const uint16_t FM1_RV_DSTC[RV_NROOM] = {
    2368,       /* ROOM    -- 58% of the model */
    2176,       /* PLATE   -- 53%. Scanned at 1920; 2176 trades 0.1 dB of
                 * flatness for 0.2 dB of headroom at DECAY 127, which is
                 * where PLATE clips. See FM1_RV_RTRIM. */
    1408,       /* HALL    -- 36%, and it is the longest tail of the three,
                 * which is the direction the settling argument predicts */
    1024,       /* SHIMMER -- unchanged, deliberately */
};

/* --- HEADROOM, BOUGHT AT THE INPUT AND GIVEN BACK AT THE OUTPUT ----------
 *
 * HALL's and PLATE's numbers below are not level trims any more; they are
 * the headroom half of a pair, and the other half is FM1_RV_OTRIM. Each
 * room's input is cut by exactly the factor its output trim is raised by,
 * so the level the owner set by ear does not move and the TANK runs cooler.
 *
 * Why it is needed, and why only now. FM1_RV_DSTR's comment used to say
 * HALL's correction was a BOUND rather than a fit -- "HALL buys level
 * flatness with distortion at a rate none of the others pay" -- and the
 * same comment said the rest of the swing "wants FM1_RV_GAIN[RV_G_HALL]
 * lowered ... That moves HALL's absolute level, which was set by ear, so it
 * is a separate change". FM1_RV_OTRIM did not exist when that was written.
 * It does now, and it is precisely the thing that makes lowering the input
 * gain level-NEUTRAL. So the bound is no longer a bound.
 *
 * Measured, after the packer stopped losing an LSB a write (fx_rv_packe),
 * with the trims at 4096 -- the same full-scale-against-20-dB-down pair
 * `make verb`'s headroom() prints, which is the only thing that separates
 * loud from clipping:
 *
 *                DECAY 20 full/-20     DECAY 127 full/-20
 *     PLATE        -1.3  -1.3            7.8  11.6   <- 3.8 dB of limiter
 *     HALL          0.0   1.3           -1.7  -1.7   <- 1.3 dB of limiter
 *
 * and after, with the trims below in place: PLATE 11.5 against 11.6, HALL
 * 0.0 against 0.0.
 *
 * PLATE clips at the TOP of the knob, where the tank accumulates most;
 * HALL clips at the BOTTOM, where the compensation feeds it most. Both are
 * one fault -- the tank is driven too hot for an int16 line that saturates
 * at 1.0 -- and the int16 line is not negotiable (see fx_rv_packe).
 *
 * THE SIZE OF EACH CUT IS SET BY THE OUTPUT, not by taste. The wet already
 * leaves at x2 (`acc >> FX_RV_Q - 1`), so a trim of `t` peaks at 2*t/4096
 * of full scale and FM1_FX_CEIL is 8.0: no FM1_RV_OTRIM may exceed 16384.
 * PLATE's is the one that binds: its output trim is AT 16384 and its input
 * cut is whatever is left over, 5.8 dB. What that buys is the clip point
 * moving from a bus of 2.0 to one just under 4.0 -- `make verb`'s headroom
 * table reads 11.5 against 11.6 at DECAY 127 where it read 7.8 against
 * 11.5. What it does not buy is margin beyond that: four voices at full
 * level into one PLATE is still where it rails.
 *
 * HALL's is set by its DSTR instead: 3904 feeds it 4.4 dB more at DECAY 20
 * than 1024 did, and it was already 1.3 dB into the limiter there, so 6 dB
 * is the cut that leaves it clean with something in hand. 2048 is 6.0 dB
 * exactly and is a shift. It is also what lets the two-strength
 * compensation be fitted at all: 1024 was never a fit, it was the most
 * correction HALL's headroom could take.
 *
 * SHIMMER IS NOT TOUCHED. Its 5500 is the level the pitch shifter in its
 * loop tap was tuned at, and nothing here is allowed to change what
 * circulates in that room.
 */
static const uint16_t FM1_RV_RTRIM[RV_NROOM] = {
    4096,       /* ROOM    -- unity; ROOM never reaches the saturator */
    2113,       /* PLATE   -- -5.8 dB, paired with OTRIM 16384 */
    2048,       /* HALL    -- -6.0 dB, paired with OTRIM 6881 */
    5500,       /* SHIMMER -- +2.6 dB, measured, and NOT part of the pair
                 * above: its input level is its character */
};

/* --- AND THE ROOMS AGAINST EACH OTHER -----------------------------------
 *
 * Everything above makes ONE room hold its level across the DECAY knob.
 * Nothing above makes the four rooms hold the SAME level as each other, and
 * on the same noise scan they do not:
 *
 *     DECAY       20     40     60     80    100    127     mean
 *     ROOM     -11.4  -10.9  -10.5  -10.2  -10.1  -10.4   -10.58
 *     PLATE     -9.8   -9.3   -9.0   -8.7   -8.7   -9.2    -9.12
 *     HALL      -4.6   -3.8   -2.8   -1.6   -0.1    0.8    -2.02
 *     SHIMMER  -11.4  -11.0  -10.8  -10.8  -11.1  -11.6   -11.12
 *
 * Eight to nine decibels, which is what "hall is a lot louder than the other
 * verbs" means. The owner also reports HALL is the one closest to right, so
 * the three quiet rooms come UP rather than HALL coming down.
 *
 * AT THE OUTPUT, NOT AT THE INPUT, and that is the whole decision.
 *
 * FM1_RV_GAIN feeds the tank. Raising it by 8 dB raises the level AND
 * raises everything circulating inside the loop by the same 8 dB, against a
 * saturation that two of these rooms are already touching -- `make verb`'s
 * headroom table, the same level taken 20 dB down:
 *
 *                  DECAY 20 full/-20     DECAY 127 full/-20
 *     ROOM          -4.5  -4.5            -1.9  -2.1
 *     PLATE         -1.3  -1.3             0.6   4.4   <- 3.8 dB of limiter
 *     HALL           0.0   1.3            -1.7  -1.7   <- 1.3 dB of limiter
 *     SHIMMER       -2.8  -2.8            -0.0   0.1
 *
 * PLATE is already compressing 3.8 dB at the top of the decay knob. Another
 * 7 dB into its input would not make PLATE louder, it would make PLATE a
 * distortion pedal -- which is exactly the wall FM1_RV_DSTR's comment says
 * HALL hit, and the reason HALL's constant there is a BOUND and not a fit.
 *
 * A trim on the way OUT changes nothing that circulates. The tank runs at
 * the level it was tuned at, every saturator sees what it saw before, and
 * the headroom table below is unchanged to a tenth of a decibel. What it
 * costs instead is output SNR: the tank's own quantisation floor comes up
 * with the signal. That floor is the int16 line at roughly 74 dB below the
 * tail, so 9 dB of it is affordable and 9 dB of clipping is not.
 *
 * And it is the only option that is safe for SHIMMER, whose character is
 * not up for negotiation: the pitch shifter sits IN the loop tap, so any
 * change to what circulates changes what it shifts. Scaling the output
 * cannot -- crest factor and decay envelope are invariant under a constant.
 *
 * Q12, applied to the Q4 accumulator after it is shifted down to the bus.
 * Matched on the MEAN of the six-point noise sweep rather than at one DECAY
 * setting, so no single knob position is privileged. SHIMMER's number is
 * the largest because it starts the quietest -- it is NOT a second helping
 * of FM1_RV_RTRIM, which stays where it was measured and goes on feeding
 * the shifter the level it was tuned for.
 *
 * Bus headroom: the output is already x2 (`acc >> FX_RV_Q - 1`), so the
 * hottest room now peaks at 2 x 2.85 = 5.7 of full scale against the
 * FM1_FX_CEIL of 8.0. It fits, with the four voices' own 4.0 as the thing
 * that ceiling was sized for. */
static const uint16_t FM1_RV_OTRIM[RV_NROOM] = {
     9938,      /* ROOM    -- +7.7 dB, to HALL's mean. Down from 10980
                 * because the two-strength compensation lifts ROOM's own
                 * six-point mean by that much. */
    16384,      /* PLATE   -- +12.0 dB: +7.1 to HALL's mean as before, plus
                 * the 5.8 dB taken out of its input by RTRIM 2113, less
                 * its own mean lift. THE CEILING: nothing here may pass
                 * 16384, because the wet already leaves at x2 and
                 * FM1_FX_CEIL is 8.0. PLATE is the room that reaches it,
                 * and that is why its input cut is 5.8 and not the 6.5 the
                 * measurement would like. */
     6303,      /* HALL    -- +3.7 dB, and HALL IS STILL THE TARGET: 6.0 dB
                 * of it is the input cut RTRIM 2048 made, and -2.3 dB of it
                 * puts HALL's own mean back where it was, so the three
                 * rooms trimmed to HALL above do not move either. */
    11678,      /* SHIMMER -- +9.1 dB, and at the output precisely so the
                 * shifter in the loop tap sees no change at all */
};

/* The input gain is the room's figure, scaled by what the decay knob does
 * to that room. Recomputed whenever ANY of the three moves, which is why it
 * is a function rather than a line in each setter -- the fault this fixes
 * was a gain that accounted for the room and not for the decay. */
static inline void fx_rv_regain(fx_chan_t *c)
{
    int32_t comp = (int32_t)FM1_RV_DCOMP[c->rv_dcy & 127u];
    /* Scaled toward unity, in the linear domain the gain is applied in. */
    /* FM1_RV_DCOMP is monotone and is exactly 4096 at DECAY 100, so this
     * compare splits the knob at the table's own normalisation point and
     * the two strengths meet on the same value: the gain is continuous in
     * the knob, only its slope changes. */
    int32_t str = comp >= 4096 ? (int32_t)c->rv_dstr : (int32_t)c->rv_dstc;
    comp = 4096 + (((comp - 4096) * str) >> 12);
    c->rv_gain = (((int32_t)c->rv_gbase * comp) >> 12) * (int32_t)c->rv_trim
                 >> 12;
}

/* Load one room's geometry into the channel. Called when the type changes,
 * never in the sample loop. */
static inline void fx_rv_setgeo(fx_chan_t *c, uint8_t geo)
{
    uint32_t n;
    c->rv_geo = geo;
    for (n = 0; n < FM1_RV_NLINE; n++) {
        c->rv_b[n]   = FX_RV_B[geo][n];
        c->rv_len[n] = FX_RV_L[geo][n];
    }
    c->rv_tap2 = FX_RV_TAP2[geo];
    for (n = 0; n < 3; n++) c->rv_sm[n] = FX_RV_SMEAR[geo][n];
    c->rv_gbase = FM1_RV_GAIN[geo];
    fx_rv_regain(c);
}

/* EVERYTHING A CHANNEL HOLDS THAT IS NOT A SETTING.
 *
 * Split out of fx_chan_init so that a TYPE CHANGE can reset the audio state
 * without also resetting -- and then having to restore -- the controls, the
 * cables and the type itself. Three things follow from the split, and each
 * one was a defect before it:
 *
 *   - The 32 KiB line clear is NOT here. It is owed only when the incoming
 *     type reads the line (FX_USES_LINE) and something has written it
 *     (c->line_dirty), which is a decision only fx_chan_set_type can make.
 *   - c->dest[] and c->gain[] are NOT here, so a type change never passes
 *     through a state where the channel is unrouted. It did: fx_chan_init
 *     set every output to DEST_OFF and the restore came thirty lines and
 *     one buffer scrub later, so an audio interrupt landing in that window
 *     rendered a block with the channel silent.
 *   - c->type is NOT here, so the caller chooses when the new type becomes
 *     visible. It used to be published BEFORE the per-type state it needs
 *     was derived, which is a reverb audible for one block with no geometry
 *     loaded.
 *
 * The derived values below are computed from the DEFAULTS, not from the
 * controls: this runs before the controls are replayed, exactly as it did
 * when it was the first half of fx_chan_init. */
static inline void fx_chan_reset_state(fx_chan_t *c)
{
    c->taps = 0;
    /* NO FADE IN PROGRESS, and no subdivision. d_sync is state and not a
     * derived value, so it is reset here with everything else rather than
     * left to the control replay -- a channel re-typed into DELAY would
     * otherwise inherit whatever division the last delay on this channel
     * was using, and start snapping to a tempo nobody asked it about. */
    c->d_sync = 0u;
    c->d_xf   = 0u;
    c->d_xq8  = 0;
    c->d_xrq8 = 0;
    c->d_xsh  = 0u;
    /* Primed so the FIRST sample latches. Starting at zero would hold the
     * initial cr_hold -- silence -- for up to 220 samples at the slowest
     * rate, which reads as the effect being broken for 5 ms every time it
     * is switched on. */
    c->cr_acc  = 0xFFFFu;
    c->cr_inc  = fm1_crush_inc[64];
    c->cr_step = fm1_crush_step(64);
    c->cr_hold[0] = c->cr_hold[1] = 0;
    c->phase = 0;
    c->d_w = 0;
    c->d_sh = 0;
    c->d_ph = 0;
    c->d_in = 0;
    c->d_pl = c->d_cl = c->d_pr = c->d_cr = 0;
    c->acc[0] = c->acc[1] = 0;
    c->poles = fm1_fx_poles(64);        /* 12 dB, as the rack always was */
    c->casc_g = 1 << 24;                /* no correction until SLOPE is 24 */
    fm1_tpt_init(&c->tpt[0]);
    fm1_tpt_init(&c->tpt2[0]);
    fm1_tpt_init(&c->tpt2[1]);
    fm1_tpt1_init(&c->tpt1[0]);
    fm1_tpt1_init(&c->tpt1[1]);
    fm1_tpt_init(&c->tpt[1]);

    c->d_q8 = c->d_tgt = fm1_fx_delay_q8(64 << 8);
    c->fb   = (64 * 122) / 127;
    fm1_tpt1_init(&c->damp);
    /* The repeats darken, and HOW MUCH is now slot 3 (HICUT).
     *
     * It used to be a decision rather than a parameter -- a fixed
     * fm1_tpt1_set_pitch(&c->damp, 108 * 128) under a comment claiming
     * 4186 Hz, which the tuning table's 8-semitone offset actually put at
     * 6645 Hz, and which nothing could move even though the panel drew a
     * knob labelled DAMP over it. The default here is the SAME map the
     * knob uses, at the value an unset slot holds (64), so a channel that
     * never gets a slot 3 and a channel set to 64 cannot disagree. */
    fm1_tpt1_set_pitch(&c->damp, fm1_fx_damp_pitch(64 << 8));

    for (uint32_t i = 0; i < FM1_RV_NLINE; i++) {
        c->rv_c[i] = 0; c->rv_pe[i] = 0;
        c->rv_me[i][0] = c->rv_me[i][1] = 0;
    }
    c->rv_ke[0] = c->rv_ke[1] = 0;
    c->rv_pre_e = 0;
    c->rv_lp[0] = c->rv_lp[1] = 0;
    c->rv_hx[0] = c->rv_hx[1] = 0;
    c->rv_hy[0] = c->rv_hy[1] = 0;
    /* BEFORE setgeo, which computes the input gain from it. The slot
     * default below is 64 and the krt a few lines down is taken from the
     * same number; a geometry loaded against an unset decay would scale the
     * gain by whatever was in the struct. */
    c->rv_dcy  = 64;
    c->rv_dstr = FM1_RV_DSTR[RV_HALL];   /* the geometry loaded below */
    c->rv_dstc = FM1_RV_DSTC[RV_HALL];
    c->rv_trim = FM1_RV_RTRIM[RV_HALL];
    c->rv_out  = FM1_RV_OTRIM[RV_HALL];
    fx_rv_setgeo(c, RV_G_HALL);
    c->rv_kap  = FM1_RV_KAP;
    c->rv_pre  = 0;
    c->rv_atk  = 0;
    c->rv_pw   = 0;
    /* THE UNSET SLOT, through the same mapper the knob uses -- 64 is what
     * fx_chan_init leaves in p[4] and what an old patch replays, and it maps
     * to exactly 128, which is where PING-PONG always was. Writing the 128
     * here instead would be a second place for the default to live and a
     * second place for it to drift from the knob. */
    c->d_rmul  = fm1_fx_dly_spread(64);
    /* AFTER d_tgt above, and at the position rather than at zero: a right
     * tap starting from 0 would glide up out of the write head on the first
     * sample a delay ever runs. fx_chan_set_type snaps it again anyway,
     * which is the only way a channel becomes a delay; this is so the two
     * cannot disagree if it ever is not. */
    c->d_rq8   = c->d_rtgt = fx_dly_rtgt(c);
    c->rv_shim = 0;
    c->rv_shp  = 0;
    c->rv_shw  = 0;
    c->rv_odd  = 0;
    c->rv_hin[0] = c->rv_hin[1] = 0;
    c->rv_hpv[0] = c->rv_hpv[1] = 0;
    c->rv_hl[0] = c->rv_hl[1] = 0;
    c->rv_hr[0] = c->rv_hr[1] = 0;
    /* Not both zero, or the two LFOs start in phase and the first second of
     * every reverb is one modulation rather than two. */
    c->rv_ph[0] = 0;
    c->rv_ph[1] = 0x40000000u;
    c->rv_krt = fm1_rv_krt(64);
    c->rv_klp = fm1_rv_klp(64);
}

/* 32 KiB a channel, back to silence.
 *
 * THROUGH THE int32 VIEW, which is the same bytes and half the stores: the
 * union exists because the reverb reads the buffer as 8192 words
 * (fx_chan_t::line), so writing zeros through it needs no new type punning
 * and no new assumption. Measured on pi32v2, the int16 loop was 49,155
 * instructions and this one is 24,580 -- the same scrub, half the stores.
 *
 * It is still the most expensive single thing a knob can cause, and the
 * instruction count is the smaller half of the cost: 32 KiB written through
 * a 24 KB data cache evicts every line the audio path was using, so the
 * blocks after it also run cold. That is the reason for the two guards in
 * fx_chan_set_type rather than an unconditional call here. */
static inline void fx_chan_clear_line(fx_chan_t *c)
{
    for (uint32_t i = 0; i < FM1_FX_LINE / 2u; i++) c->line.s32[i] = 0;
    c->line_dirty = 0;
}

static inline void fx_chan_init(fx_chan_t *c)
{
    c->type = FX_NONE;
    c->p1 = 64; c->p1_q8 = 64 << 8; c->p2 = 64;
    c->mix = 127;
    /* THE SIXTEEN SLOTS AT THEIR DEFAULTS, matching FM1_GDEF: slot 1 is
     * MIX and starts wide open, the rest start centred.
     *
     * Leaving these zero is not a cosmetic bug. fx_chan_set_type replays a
     * reverb's slots through the dispatcher, so a zeroed DECAY slot loaded
     * a reverb with no tail at all -- which is exactly what test_verb
     * reported the moment the slots went in. */
    {
        uint8_t k;
        c->p[0] = 127;
        for (k = 1; k < FM1_FX_NPARM; k++) c->p[k] = 64;
        /* Except the reverb's PREDELAY and ATTACK, which are neutral at
         * zero rather than at mid-scale. Same reasoning and the same two
         * numbers as the FX1 P7 entry in fm1_params.h -- the engine's
         * defaults and the parameter table's have to agree, or a channel
         * sounds one way until the first time anything writes that slot. */
        c->p[6] = c->p[7] = 0;
    }
    for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
        c->dest[o] = DEST_OFF;
        c->gain[o] = 127;
    }
    fx_chan_reset_state(c);
    /* UNCONDITIONAL here, and only here. This is construction -- the struct
     * may be anywhere on a stack and `line_dirty` with it -- so there is no
     * flag to trust yet. Every other path through the clear is guarded. */
    fx_chan_clear_line(c);
}

static inline void fx_rack_init(fx_rack_t *r)
{
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) fx_chan_init(&r->ch[i]);
    for (uint32_t i = 0; i < FM1_MIX_CHANS; i++) r->mix_l[i] = r->mix_r[i] = 0;
    r->cursor = 0;
    r->fpq_q8 = 0u;
}

/* THE TEMPO ARRIVED, or the subdivision changed. Either way, re-derive
 * every synced delay's time and let fx_dly_snap decide whether the move is
 * worth a crossfade.
 *
 * SAFE TO CALL EVERY BLOCK and meant to be: the threshold inside
 * fx_dly_snap is what stops a jittery estimate from re-snapping, and
 * calling it unconditionally is what makes a tempo change take effect
 * without anything having to notice that it happened. Four channels, a
 * compare each when nothing is synced.
 *
 * A CHANNEL THAT IS NOT A DELAY IS SKIPPED BY TYPE, not by d_sync: the
 * reverb shares the union these fields live beside, so reading d_sync on a
 * reverb channel would be reading its tail. */
static inline void fx_rack_set_tempo(fx_rack_t *r, uint32_t fpq_q8)
{
    r->fpq_q8 = fpq_q8;
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) {
        fx_chan_t *c = &r->ch[i];
        int32_t t;
        if (c->type != FX_DELAY || c->d_sync == 0u) continue;
        t = fm1_fx_sync_q8(fpq_q8, c->d_sync);
        if (t != 0) fx_dly_snap(c, t);
    }
}

/* Defined below, beside the setters it dispatches to: this replays a
 * reverb's slots through it when the type changes.
 *
 * The TYPE is an argument rather than a read of c->type, because the one
 * caller that cannot use c->type is the type change itself: it has to derive
 * the new effect's state BEFORE it publishes the new type, or an audio
 * interrupt lands on a reverb with no geometry loaded. fx_chan_set_slot_q8
 * below is the ordinary entry point and passes c->type. */
static inline void fx_chan_set_slot_as(fx_chan_t *c, uint8_t type,
                                       uint8_t k, int32_t q8);
static inline void fx_chan_set_slot_q8(fx_chan_t *c, uint8_t k, int32_t q8);

/* CUTOFF into all three stages of both sides, from P1.
 *
 * The same shape as fm1_filter_apply_cut, because it has to be: the rack's
 * LOWPASS and the voice's are asserted sample-identical (test_mix,
 * test_rack_filter) and a tuning that is derived differently is a tuning
 * that eventually differs. A 24 dB cascade is tuned ABOVE the stated corner
 * by an exact multiplier ON g -- not by a pitch offset, which cannot express
 * it, since the same correction is 3.85 semitones at knob 60 and 3.36 at
 * 108 -- and clamped where the table runs out. */
static inline void fx_lphp_apply_cut(fx_chan_t *c)
{
    int32_t pitch = c->p1_q8 >> 1;      /* P1 is 0..127 in Q8; g wants 1/128 st */
    int32_t g;

    if (pitch < 0)         pitch = 0;
    if (pitch > 127 * 128) pitch = 127 * 128;
    g = fm1_tpt_g(pitch);

    if (c->poles == FP_24) {
        int32_t gc = (int32_t)(((int64_t)g * c->casc_g) >> 24);
        if (gc > FM1_TPT_G_MAX) gc = FM1_TPT_G_MAX;
        for (int s = 0; s < 2; s++) {
            fm1_tpt_set_g(&c->tpt[s],  gc);
            fm1_tpt_set_g(&c->tpt2[s], gc);
        }
    } else {
        for (int s = 0; s < 2; s++) {
            fm1_tpt_set_g(&c->tpt[s],  g);
            fm1_tpt_set_g(&c->tpt2[s], g);
        }
    }
    /* ALL THREE STAGES. Tuning only the SVF would leave 6 dB ignoring the
     * knob entirely. */
    for (int s = 0; s < 2; s++)
        fm1_tpt1_set_pitch(&c->tpt1[s], pitch);
}

/* RESONANCE into both SVF stages of both sides -- the ONE place that knows
 * what P2 means to the rack's filter.
 *
 * Two things live here and they were each missing from one of the two
 * callers. First, EVERY stage: fx_chan_set_p2_q8 tuned tpt[] and left
 * tpt2[] holding whatever P2 was when the TYPE was chosen, so the 24 dB
 * slope's second stage never heard the knob at all -- measured frozen at
 * k = 2926 while the first stage moved between k = 1312 and k = 4001.
 *
 * Second, the CASCADE DERATING, which fm1_filter_set_res_raw has and this
 * did not: two cascaded resonant sections do not make a steeper filter, they
 * make a louder one, because the peaks MULTIPLY. At full P2 in both stages
 * the rack was +5.4 dB up on the voice filter at RES ZERO. The derating is
 * NOT `res * 2 / 3` -- that was a guess, in both files, and it left the
 * 24 dB peak six decibels above the 12 dB one. fm1_tpt_cascade_k solves
 * P(kc)^2 = P(k1) in closed form and BOTH stages then run at the same kc,
 * which is also what stops the signal between them being louder than the
 * signal out of the pair.
 *
 * Deriving casc_g here and not in the cutoff path is deliberate: this runs
 * when a knob moves, and fx_lphp_apply_cut runs whenever a modulated CUTOFF
 * does. */
static inline void fx_lphp_set_res(fx_chan_t *c, uint8_t res)
{
    int32_t k1 = fm1_tpt_res_k(res);
    int32_t k  = k1;

    if (c->poles == FP_24) {
        k = fm1_tpt_cascade_k(k1);
        c->casc_g = fm1_tpt_cascade_g(k1, k);
    } else {
        c->casc_g = 1 << 24;        /* defined, but unused until SLOPE is 24 */
    }
    for (int s = 0; s < 2; s++) {
        fm1_tpt_set_k(&c->tpt[s],  k);
        fm1_tpt_set_k(&c->tpt2[s], k);
    }
    fx_lphp_apply_cut(c);           /* casc_g has moved; the tuning follows */
}

/* THE ONE EXPENSIVE GESTURE IN THE INSTRUMENT, and the shape of it is what
 * the owner hears as a pop: steady state is fine, changing something is not.
 *
 * Measured on pi32v2 (scripts/measure-change-cycles.sh), against a block
 * budget of 1,393,152 instructions at one per cycle -- and the device has
 * measured about TWICE the emulator's count, against a steady-state peak
 * that docs/MEASUREMENTS.md puts at 96% for three voices and four effects. The
 * margin a type change has to fit inside is four points, not ninety-six.
 *
 *     loading a type that reads no line    68,822  ->   2,925   (23.5x)
 *     loading a DELAY onto a used line    ~71,000  ->  26,178
 *     loading a REVERB onto a used line   ~98,000  ->  26,274
 *     of which, the 32 KiB clear itself    49,155  ->  24,580
 *
 * The old figure was dominated by one line: a 16384-iteration int16 clear of
 * the shared buffer, run on EVERY type whether or not the incoming effect
 * reads it. At twice the emulator's count that single statement was 7% of a
 * device block on its own -- larger than the whole margin -- and the ALGORITHM
 * knob fired it at every detent.
 *
 * Three things changed, in descending order of what they were costing:
 *
 *   1. THE CLEAR IS OWED, NOT AUTOMATIC. It exists so that a delay switched
 *      on into a reverb's leftovers cannot replay them -- a statement about
 *      what the INCOMING type will read. Seven of the ten types read the
 *      line not at all (FX_USES_LINE), and a line nothing has written since
 *      it was last zeroed is already clean (c->line_dirty). Both guards
 *      preserve the invariant exactly; neither weakens it.
 *   2. IT CLEARS WORDS, NOT HALFWORDS. Same bytes, half the stores, through
 *      the int32 view the reverb already reads the buffer with.
 *   3. THE NEW TYPE IS PUBLISHED LAST. This used to run fx_chan_init --
 *      which put every cable at DEST_OFF -- and then set c->type to the new
 *      value BEFORE deriving the state that type needs. The audio interrupt
 *      runs on the other side of this function, so a block landing in that
 *      window rendered the channel unrouted, or rendered a reverb with no
 *      geometry loaded. Now the channel holds FX_NONE -- a wire, cables and
 *      controls intact -- for the whole of the work, and becomes the new
 *      effect in one byte when the effect is ready to be one.
 *
 * The controls no longer need saving and restoring either: fx_chan_reset_state
 * resets the audio state and nothing else, so there is nothing to put back.
 */
static inline void fx_chan_set_type(fx_chan_t *c, uint8_t t)
{
    if (t >= FX_NTYPES || t == c->type) return;

    /* A WIRE, FIRST AND ATOMICALLY. One byte, so no interrupt can see a
     * half-written type; the cables, the controls and the mix stay where the
     * player put them, so the channel goes on passing its input through
     * rather than falling silent while the new effect is built. */
    c->type = FX_NONE;
    fx_chan_reset_state(c);     /* state across a type change is meaningless */

    /* The buffer, only if the incoming effect will read it and only if
     * anything has written it since it was last zeroed. */
    if (FX_USES_LINE(t)) {
        if (c->line_dirty) fx_chan_clear_line(c);
        c->line_dirty = 1;
    }

    if (t == FX_CRUSH) {
        /* Derived state follows the knobs across a type change, the same way
         * the filter's coefficients do below. fx_chan_reset_state above reset
         * them to the DEFAULT 64, not to whatever p1/p2 hold. */
        c->cr_inc  = fm1_crush_inc_q8(c->p1_q8);
        c->cr_step = fm1_crush_step(c->p2);
    }
    if (t == FX_DELAY) {
        /* d_q8 is set, not slewed toward: there is nothing to glide from.
         * The line was just cleared, so a glide would only be audible as
         * the delay taking three seconds to find its time. */
        c->d_tgt = c->d_q8 = fm1_fx_delay_q8(c->p1_q8);
        /* The rate this time needs, from a clean slate -- `0` as the
         * current stage, so the hysteresis has nothing to hold on to. */
        c->d_sh = (uint8_t)fm1_fx_delay_stage(c->d_q8 >> 8, 0u);
        c->d_w = 0;
        c->d_ph = 0;
        c->d_in = 0;
        c->d_pl = c->d_cl = c->d_pr = c->d_cr = 0;
        c->fb    = ((int32_t)c->p2 * 122) / 127;
        /* SPREAD, replayed for the reason the reverb replays its five: the
         * slot itself survives a type change but the state it drives does
         * not, because fx_chan_reset_state put d_rmul back at the default.
         * Without this, passing a channel through another type and back
         * silently returns a wide delay to ping-pong while the screen goes
         * on reading what the player set -- and fx_chan_set_slot_q8 cannot
         * have applied it on the way in either, since the type was not
         * DELAY yet. AFTER d_tgt above, which it is derived from.
         *
         * Through the _as form: c->type is still FX_NONE here and stays
         * that way until the bottom of this function, so the dispatcher has
         * to be told which effect it is configuring. */
        fx_chan_set_slot_as(c, t, 4, (int32_t)c->p[4] << 8);
        /* Set, not slewed toward, for d_q8's reason three lines up: the
         * line was just cleared, so a glide would only be audible as the
         * right tap taking a couple of seconds to find its place. */
        c->d_rq8 = c->d_rtgt;
        /* DAMP, replayed for exactly the reason MODE is: the slot survives
         * the type change but fx_chan_reset_state has just put the one-pole
         * back at the default corner. Without this, passing a channel
         * through another type and back returns a dub-dark delay to the
         * middle of the knob while the screen goes on reading what the
         * player set. */
        fx_chan_set_slot_as(c, t, 3, (int32_t)c->p[3] << 8);
        /* SYNC, replayed for the same reason as MODE and DAMP, and it was
         * MISSING: fx_chan_reset_state clears d_sync, so a channel switched
         * into DELAY came up free-running however the slot read, and the
         * panel went on showing ON. Nothing caught it because the slot
         * survives the type change -- only the derived field does not.
         *
         * LAST, because it derives from the TIME slot, and the lines above
         * have already put that back. */
        fx_chan_set_slot_as(c, t, 5, (int32_t)c->p[5] << 8);
    }
    if (FX_IS_VERB(t)) {
        /* Which room, and what the second knob does in it. The geometry,
         * the diffusion and the damping all follow the type; only DECAY
         * means the same thing in all three. */
        /* The room, the damping, the diffusion and the shimmer all come
         * from SLOTS now rather than from which of three types this was.
         * Replayed through the dispatcher so there is one place that knows
         * what a reverb slot means. */
        {
            uint8_t k;
            for (k = 1; k <= 7; k++)       /* 6 and 7 are PREDELAY, ATTACK */
                fx_chan_set_slot_as(c, t, k, (int32_t)c->p[k] << 8);
        }
    }
    if (t == FX_LP || t == FX_HP) {
        /* No mode to set: a trapezoidal SVF produces all three responses
         * from the same state, so LP against HP is chosen at the output.
         * Resonance BEFORE cutoff would be equivalent -- both setters
         * re-solve the loop (fm1_tpt.h). */
        /* Resonance FIRST and cutoff second is no longer merely equivalent:
         * fx_lphp_set_res derives the cascade's multiplier on g and then
         * retunes every stage through it, so this one call is the whole
         * filter. */
        fx_lphp_set_res(c, c->p2);
    }

    /* PUBLISHED LAST, and in that order: fx_chan_tick reads `taps` only on
     * the chorus, so writing it first cannot be seen by anything, while
     * writing `type` first would expose every line above as a half-built
     * effect. One byte, so the audio interrupt sees the old effect or the
     * new one and never a mixture of the two. */
    c->taps = (uint8_t)(t == FX_CHORUS);
    c->type = t;
}

/* --- how many reverbs the device can afford ------------------------------
 *
 * A patch that asks for more CPU than exists does not degrade, it drops
 * out, and nothing on the panel warns you first. Four reverb channels
 * measured 139.7% of the audio budget before the network went to half
 * rate -- not expensive, impossible -- so the rack refuses to load more
 * than it can run.
 *
 * The number comes from measurement and nothing else: a reverb channel
 * costs FM1_RV_MAX_* of the device, four voices cost about half of it, and
 * the rest of a full rack perhaps a tenth. See the table in
 * docs/MEASUREMENTS.md and re-derive this if either figure moves.
 *
 * The three reverb types are the LAST entries in the type list, which is
 * why refusing them needs no special handling in the UI: ALGORITHM simply
 * stops at DELAY on a channel that cannot have one, rather than skipping a
 * hole in the middle of the list.
 */
#define FM1_RV_MAX 2

/* How many channels OTHER than `except` are holding a reverb. */
static inline uint32_t fx_rack_verbs(const fx_rack_t *r, uint32_t except)
{
    uint32_t n = 0, i;
    for (i = 0; i < FM1_FX_CHANS; i++)
        if (i != except && FX_IS_VERB(r->ch[i].type)) n++;
    return n;
}

static inline int fx_rack_type_ok(const fx_rack_t *r, uint32_t chan, uint8_t t)
{
    if (t >= FX_NTYPES) return 0;
    if (!FX_IS_VERB(t)) return 1;
    return fx_rack_verbs(r, chan) < FM1_RV_MAX;
}

/* The only way a type should be set. Going through fx_chan_set_type
 * directly bypasses the budget, which matters because a patch arrives one
 * SetGlobal at a time: a saved file with three reverbs in it has to be
 * resolved on load, and the rule is first come, first served -- the later
 * channels keep whatever they already held. */
static inline void fx_rack_set_type(fx_rack_t *r, uint32_t chan, uint8_t t)
{
    if (chan < FM1_FX_CHANS && fx_rack_type_ok(r, chan, t))
        fx_chan_set_type(&r->ch[chan], t);
}

/* Q8, so the rack's filter gets the same sub-step cutoff the voice filters
 * have. It is the same trapezoidal filter with the same interpolation
 * underneath; it was coarse only because fine editing had been written for
 * voice parameters and this one lives in the other table. */
static inline void fx_chan_set_p1_q8(fx_chan_t *c, int32_t q8)
{
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    c->p1 = (uint8_t)(q8 >> 8);
    c->p1_q8 = q8;
    if (c->type == FX_LP || c->type == FX_HP)
        /* ALL THREE STAGES, and through the cascade's correction when the
         * slope is 24 dB. Tuning only the first would leave 24 dB as one
         * tracking filter feeding one stuck where it was, and 6 dB ignoring
         * the knob entirely. */
        fx_lphp_apply_cut(c);
    else if (c->type == FX_CRUSH)
        c->cr_inc = fm1_crush_inc_q8(q8);
    else if (c->type == FX_DELAY) {
        c->d_tgt = fm1_fx_delay_q8(q8);     /* d_q8 chases it, in fx_delay1 */
        /* THE RATE FOLLOWS THE TARGET, not the slewed value. Either is
         * defensible and this one is quieter: the tap is read as
         * `d_q8 >> d_sh`, so taking the new stage at once means the slew
         * runs entirely at the rate it is heading for instead of changing
         * scale somewhere in the middle of the sweep.
         *
         * Crossing a boundary IS audible either way -- the samples already
         * in the line stand for a different duration at the new rate, so
         * the repeats shift once. That is what the hysteresis in
         * fm1_fx_delay_stage is for: a tap sitting on a boundary must not
         * do it over and over. */
        c->d_sh = (uint8_t)fm1_fx_delay_stage(c->d_tgt >> 8, c->d_sh);
        /* The right tap is a fraction of the left's TIME, so moving TIME
         * moves it too -- and it has to be re-derived here rather than
         * multiplied in on the read, which is where the per-sample multiply
         * went. It chases from wherever it is, so TIME still glides. */
        c->d_rtgt = fx_dly_rtgt(c);
    }
    /* NOTHING FOR THE REVERB HERE. This used to read `rv_krt =
     * fm1_rv_krt(c->p1)`, from when P1 was DECAY -- it is ROOM now, so that
     * line set the decay coefficient from the room NUMBER: four rooms, four
     * arbitrary tail lengths, and the real DECAY knob overwritten by
     * whichever room was chosen. fx_chan_set_slot_q8 owns every reverb
     * control and reaches none of them through here, which is the only
     * reason this was not audible. */
}
static inline void fx_chan_set_p1(fx_chan_t *c, uint8_t v)
{ fx_chan_set_p1_q8(c, (int32_t)v << 8); }

static inline void fx_chan_set_p2_q8(fx_chan_t *c, int32_t q8)
{
    uint8_t v, moved;
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    v = (uint8_t)(q8 >> 8);
    /* P2 HAS NO FRACTION ON THE FILTER. fx_lphp_set_res takes the byte and
     * nothing else, so an unchanged byte is a solve already done -- and that
     * solve is 4,883 instructions at 24 dB on pi32v2, 0.35% of a block at
     * one instruction per cycle and about twice that on the device. The
     * modulation matrix pushes this setter every block for as long as a row
     * is live (Drone::ModPushGlobals), so without the compare a slow LFO on
     * an effect's RESONANCE re-solved the cascade for every block it spent
     * sitting on one value. The other three branches below are a table read
     * and a multiply and do not need guarding. */
    moved = (uint8_t)(v != c->p2);
    c->p2 = v;
    if (c->type == FX_LP || c->type == FX_HP) {
        if (moved) fx_lphp_set_res(c, v);   /* BOTH stages, and derated */
    }
    else if (c->type == FX_CRUSH)
        c->cr_step = fm1_crush_step(c->p2);
    else if (c->type == FX_DELAY)
        c->fb = ((int32_t)c->p2 * 122) / 127;
    /* The reverb's second slot is ROOM, not DAMP -- it does not come
     * through here at all. fx_chan_set_slot_q8 owns every reverb control
     * so there is one place that knows what each slot means. */
}
static inline void fx_chan_set_p2(fx_chan_t *c, uint8_t v)
{ fx_chan_set_p2_q8(c, (int32_t)v << 8); }

/* P3. SLOPE on LOWPASS and HIGHPASS; nothing else reads it yet.
 *
 * Changing the slope clears the stages the new one does not use, as the
 * voice filter does: a one-pole's state means nothing at 12 dB and the
 * second SVF's means nothing at 6, and leaving it would make the first
 * sample after the change depend on whatever the unused stage last held. */
static inline void fx_chan_set_p3(fx_chan_t *c, uint8_t v)
{
    c->p[3] = v;
    if (c->type == FX_LP || c->type == FX_HP) {
        uint8_t n = fm1_fx_poles(v);
        if (n != c->poles) {
            c->poles = n;
            for (int s = 0; s < 2; s++) {
                fm1_tpt1_clear(&c->tpt1[s]);
                fm1_tpt_clear(&c->tpt2[s]);
            }
            /* And the damping and the tuning follow the slope, exactly as
             * fm1_filter_set_poles re-enters fm1_filter_set_res_raw: a
             * cascade is damped and tuned differently from a single section,
             * so crossing this knob has to re-derive both. Without it, 24 dB
             * would run two Butterworths at the plain corner -- 6 dB of
             * missing peak and a corner a third of an octave low. */
            fx_lphp_set_res(c, c->p2);
        }
    }
}


/* ONE SLOT OF SIXTEEN, dispatched by TYPE.
 *
 * Slot 0 is MIX for every effect -- first knob of the first row. The rest
 * mean whatever FM1_FX_PN says they mean, which is why this is a switch on
 * the type and not a table of setters: "slot 4" is DAMP on a delay, SLOPE
 * on a filter and nothing at all on a wavefolder.
 *
 * The reverb is the one that earns sixteen. ROOM picks its geometry (and
 * whether the octave shifter is crossfaded in); DECAY, DAMP, DIFFUSION and
 * SHIMMER were already per-channel variables that the three old reverb
 * TYPES set from constants -- they only ever needed a knob pointed at them. */
static inline void fx_chan_set_slot_as(fx_chan_t *c, uint8_t type,
                                       uint8_t k, int32_t q8)
{
    uint8_t v;
    if (q8 < 0) q8 = 0;
    if (q8 > 127 << 8) q8 = 127 << 8;
    v = (uint8_t)(q8 >> 8);
    if (k >= FM1_FX_NPARM) return;
    c->p[k] = v;

    if (k == 0) { c->mix = v; return; }          /* MIX, every type */

    if (FX_IS_VERB(type)) {
        switch (k) {
        case 1: {                                 /* ROOM */
            uint8_t room = fm1_fx_room(v);
            /* Before setgeo, which computes the gain from it. Keyed on the
             * ROOM and not the geometry: SHIMMER shares the plate's space
             * and wants two thirds of the plate's correction. */
            c->rv_dstr = FM1_RV_DSTR[room];
            c->rv_dstc = FM1_RV_DSTC[room];
            c->rv_trim = FM1_RV_RTRIM[room];
            /* Not before setgeo and not after -- it is not an input gain
             * and fx_rv_regain never sees it. Keyed on the ROOM, like the
             * two above: SHIMMER shares the plate's geometry and needs its
             * own makeup. */
            c->rv_out  = FM1_RV_OTRIM[room];
            /* SHIMMER is the plate plus the octave, so it shares that
             * geometry -- it is a character, not a fourth space. */
            fx_rv_setgeo(c, (uint8_t)(room == RV_ROOM  ? RV_G_ROOM  :
                                      room == RV_HALL  ? RV_G_HALL  :
                                                         RV_G_PLATE));
            /* SHIMMER is the plate plus the octave; leaving the shifter on
             * when the room changes away from it is how it would otherwise
             * keep shimmering in a hall. */
            c->rv_shim = (room == RV_SHIMMER) ? fm1_rv_shim(c->p[5]) : 0;
            c->rv_klp  = (room == RV_SHIMMER) ? FM1_RV_KLPS
                                              : fm1_rv_klp(c->p[3]);
            c->rv_kap  = fm1_rv_kap(c->p[4], room);
            break;
        }
        case 2:                                              /* DECAY */
            c->rv_krt = fm1_rv_krt(v);
            c->rv_dcy = v;
            fx_rv_regain(c);    /* how long the tail is, not how loud it is */
            break;
        case 3: if (fm1_fx_room(c->p[1]) != RV_SHIMMER)       /* DAMP */
                    c->rv_klp = fm1_rv_klp(v);
                break;
        case 4: c->rv_kap = fm1_rv_kap(v, fm1_fx_room(c->p[1])); break;
        case 5: if (fm1_fx_room(c->p[1]) == RV_SHIMMER)       /* SHIMMER */
                    c->rv_shim = fm1_rv_shim(v);
                break;
        /* PREDELAY and ATTACK, in LINE samples -- the network runs at half
         * rate, so a line sample is two input samples. Bounded together so
         * the two taps can never reach past the buffer. */
        case 6: c->rv_pre = (uint16_t)(((uint32_t)v * FM1_RV_PRELIM) / 127u);
                break;
        case 7: c->rv_atk = (uint16_t)(((uint32_t)v * FM1_RV_ATKLIM) / 127u);
                break;
        default: break;
        }
        return;
    }

    switch (k) {
    case 1:
        /* TIME -- and on a synced delay, the SUBDIVISION as well.
         *
         * The milliseconds are set either way. The byte keeps that meaning
         * whether or not SYNC is on, which is the whole reason switching
         * SYNC back off hands the player the exact time they had before
         * rather than a default: there is no second store to go stale.
         *
         * d_sync != 0 IS "sync is on". Slot 5 writes 0 there when the
         * switch is off and a subdivision when it is on, so the state is
         * already recorded and a second flag could only disagree with it.
         * On a channel that is not a delay the field belongs to the reverb
         * and is not read here. */
        fx_chan_set_p1_q8(c, q8);
        if (type == FX_DELAY && c->d_sync != 0u)
            c->d_sync = fm1_sy_from_knob(v);
        break;
    case 2: fx_chan_set_p2_q8(c, q8); break;
    case 3:
        /* DAMP on a delay, SLOPE on a filter. It reached fx_chan_set_p3
         * alone until now, and that function acts only for FX_LP and
         * FX_HP -- so the delay's damping one-pole stayed wherever
         * fx_chan_init left it, for every patch ever dialled, while the
         * panel printed a percentage for it. Q8 in, because the corner is
         * exponential and SHIFT should reach between the knob's steps the
         * way it does on every other tuned control. */
        if (type == FX_DELAY)
            fm1_tpt1_set_pitch(&c->damp, fm1_fx_damp_pitch(q8));
        else
            fx_chan_set_p3(c, v);
        break;
    case 4:
        /* SPREAD, the delay's only slot past the first three, through the
         * same mapper the screen prints from so the ratio the loop runs on
         * and the division the panel shows can never disagree.
         *
         * The TARGET moves here and the tap walks to it in fx_delay1. This
         * is a knob a player sweeps now rather than a three-way switch they
         * click, so the step it used to take is a tear. */
        if (type == FX_DELAY) {
            c->d_rmul = fm1_fx_dly_spread(v);
            c->d_rtgt = fx_dly_rtgt(c);
        }
        break;
    case 5:
        /* SYNC, A SWITCH: whether to follow the clock at all. WHICH
         * subdivision is the TIME knob's business now, and it is read from
         * c->p[1] here exactly the way the reverb above reads c->p[1] to
         * learn its room -- one slot's meaning resolved from a sibling, the
         * pattern this file already runs on.
         *
         * The time it implies still needs a tempo, which lives on the rack
         * and arrives separately, so the snap happens in fx_rack_set_tempo.
         * Setting this with no clock yet is silent and harmless: the delay
         * keeps the knob's milliseconds until a transport shows up, and
         * takes the subdivision on the first pulse that gives it one. */
        if (type == FX_DELAY)
            c->d_sync = fm1_fx_sync_on(v) ? fm1_sy_from_knob(c->p[1]) : 0u;
        break;
    default: break;                  /* this type does not use the slot */
    }
}

/* The ordinary entry point: whatever the channel is holding right now. */
static inline void fx_chan_set_slot_q8(fx_chan_t *c, uint8_t k, int32_t q8)
{
    fx_chan_set_slot_as(c, c->type, k, q8);
}

static inline void fx_chan_set_dest(fx_chan_t *c, uint8_t d)
{
    if (d < DEST_NDEST) c->dest[0] = d;
}

/* --- the effects ----------------------------------------------------------- */

/* Wavefolder. Drive, then reflect back into range instead of clipping -- a
 * clipper removes harmonics, a folder adds them, which is the point.
 *
 * Repeated reflection IS a triangle wave of period 4*32768, so it is computed
 * directly rather than iterated. The first version reflected in a loop capped
 * at four passes; that is correct for the drive range the knob can reach, and
 * wrong for anything louder -- a test at 3x drive on a +-4.0 bus walked
 * straight out of Q15, because it needed six. A bounded loop is a silent
 * wrong answer outside its bound and an ISR hang without one; this has
 * neither failure mode and is cheaper.
 *
 * The period is 2^17, so the wrap is a mask -- no division.
 *
 *   u in [0, 32768)        y = u            rising
 *   u in [32768, 98304)    y = 65536 - u    falling through zero
 *   u in [98304, 131072)   y = u - 131072   rising back to zero
 */
static inline int32_t fx_fold1(int32_t x, int32_t drive_q12, int32_t bias)
{
    x = (int32_t)(((int64_t)x * drive_q12) >> Q12_BITS);
    x += bias;

    uint32_t u = (uint32_t)x & 0x1FFFFu;
    int32_t  y;
    if (u < 32768u)      y = (int32_t)u;
    else if (u < 98304u) y = 65536 - (int32_t)u;
    else                 y = (int32_t)u - 131072;

    return y > Q15_ONE ? Q15_ONE : y;   /* the single peak code at +32768 */
}

/* Round to the nearest multiple of `step`, mid-tread.
 *
 * The half-step offset is not decoration. A plain floor-to-multiple is a
 * quantiser whose output is on average half a step BELOW its input, which at
 * 2 bits is a DC offset of a quarter of full scale -- a thump on every note
 * and a push into the limiter on one side only. Adding step/2 first centres
 * the ladder on zero, which costs one add.
 *
 * Done in unsigned so the mask is defined on negatives; the bit pattern is
 * the same floor-to-multiple either way, and the add above has already made
 * it a round. (fx_fold1 above masks the same way for the same reason.) */
static inline int32_t fx_quant(int32_t x, int32_t step)
{
    if (step <= 1) return x;        /* 16 bits: the bus's own resolution */
    return (int32_t)(((uint32_t)(x + (step >> 1))) & ~(uint32_t)(step - 1));
}

/* CRUSH, one sample. ONE worker, called by both the per-sample path and the
 * block path, so the two cannot drift apart -- which is the standing hazard
 * every time an effect is added here, and the reason dsp/host/fx_equiv.cc
 * exists at all. The chorus duplicates its loop in both paths and had to be
 * proved equivalent afterwards; this does not need proving. */
static inline void fx_crush1(fx_chan_t *c, int32_t il, int32_t ir,
                             int32_t *wl, int32_t *wr)
{
    c->cr_acc += c->cr_inc;
    if (c->cr_acc >= (1u << 16)) {
        c->cr_acc &= 0xFFFFu;       /* keep the remainder: the rate is fractional */
        c->cr_hold[0] = fx_quant(il, c->cr_step);
        c->cr_hold[1] = fx_quant(ir, c->cr_step);
    }
    *wl = c->cr_hold[0];
    *wr = c->cr_hold[1];
}

/* DELAY, one sample. Shared by both paths, like fx_crush1.
 *
 * PING-PONG, from ONE MONO LINE. The input is summed to mono and the
 * stereo comes out of two taps -- the left at the full time, the right at
 * half of it -- so echoes alternate ears every TIME/2. Two independent
 * stereo lines would have cost the same memory for half the time and
 * preserved an input image that a send effect does not have anyway: what
 * is routed here is usually already a submix.
 *
 * Feedback is taken from the LEFT tap only, so the repeat period is TIME
 * and the right tap is the bounce in between rather than a second,
 * competing echo train.
 */
/* One side of the rack's LOWPASS / HIGHPASS, at the slope P3 asks for.
 *
 * Shared by the per-sample and the block path rather than written twice:
 * test_rack already asserts those two agree, and the surest way to keep
 * them agreeing is to give them one filter. Structured exactly as the
 * voice filter's -- the one-pole, or the SVF once or twice, with the
 * response picked at the output so a cascade is the same call again. */
/* OVERDRIVE: one side, at a drive and a bias.
 *
 * The same odd-symmetric cubic the mixer's DRIVE and the insert slots use
 * (fm1_saturate) -- third and fifth harmonic, no second and no DC -- with
 * BIAS pushing the input off centre to break that symmetry when you want
 * the even harmonics.
 *
 * Shared by the per-sample and the block path for the reason the filter
 * is: test_rack asserts those two agree, and one implementation cannot
 * disagree with itself. */
static inline int32_t fx_drive1(int32_t x, int32_t g, int32_t bias)
{
    return fm1_saturate(((x + bias) * g) >> 12);
}

/* The accumulator clamp, needed by the filter below as well as by the
 * routing at the bottom of the file. FM1_FX_CEIL, not Q15: this bus is
 * eight times full scale on purpose. */
static inline int32_t fx_clamp(int32_t v)
{
    if (v >  FM1_FX_CEIL) return  FM1_FX_CEIL;
    if (v < -FM1_FX_CEIL) return -FM1_FX_CEIL;
    return v;
}

/* CLAMPED TO THE BUS, NOT TO Q15 -- at the stage boundary and on the way
 * out, both.
 *
 * fm1_q31_to_q15_sat used to stand in all three places, and it put back
 * exactly the 18 dB hard clip the comment at FX_LP below congratulates this
 * file for removing. The >> 3 and << 3 scaling went, the integrators got
 * their 1 << 28 of room -- and then every sample was squeezed through
 * +/-32767 on the way home, an eighth of what the bus carries. Measured on
 * a wide-open 12 dB lowpass, gain at 440 Hz against drive level:
 *
 *      1x full scale   -0.00 dB        4x   -5.35 dB
 *      2x full scale   -1.04 dB        8x  -10.92 dB
 *
 * -- a filter that gets quieter the harder you hit it, with the output
 * pinned at 32768. The voice filter's identical saturation is CORRECT where
 * it is, because the voice bus really is Q15; this one is not Q15 and never
 * was. fx_clamp is the bus's own ceiling and the same one fx_deposit and
 * fx_chan_block already apply either side of this call. */
static inline int32_t fx_lphp1(fx_chan_t *c, int s, int32_t x, int lp)
{
    int32_t y;
    if (c->poles == FP_6) {
        int32_t o = fm1_tpt1_lp(&c->tpt1[s], x);
        return fx_clamp(lp ? o : (int32_t)x - o);
    }
    {
        /* THE HAND-OFF BETWEEN THE STAGES STAYS HOT -- Q15 scaled up by
         * FM1_TPT_IN bits, clamped at the same 2^28 the integrator states
         * use, which is what fm1_filter_tick does and therefore what this
         * has to do. Requantising to the bus in the middle of a loop
         * carrying up to 32 dB of gain throws away thirteen bits for
         * nothing; the CEILING was never the problem here (fx_clamp is the
         * bus's own and eight times Q15), the RESOLUTION was.
         *
         * Only the return path is cooled and clamped, so the bus's full
         * headroom still comes out the end. */
        fm1_tpt_out_t o = fm1_tpt_tick_hot(&c->tpt[s], x << FM1_TPT_IN);
        y = lp ? o.lp : o.hp;
        if (c->poles == FP_24) {
            o = fm1_tpt_tick_hot(&c->tpt2[s], fm1_tpt_hot_clamp(y));
            y = lp ? o.lp : o.hp;
        }
        y = fm1_tpt_cool(y);
    }
    return fx_clamp(y);
}

static inline void fx_delay1(fx_chan_t *c, uint32_t w,
                             int32_t il, int32_t ir,
                             int32_t *wl, int32_t *wr)
{
    const uint32_t sh = c->d_sh;
    int32_t ph;

    (void)w;        /* the delay keeps its own cursor now: d_w */

    /* Chase TIME. Before the read so a knob movement is heard on the sample
     * it happens, and clamped onto the target rather than oscillating. */
    if (c->d_q8 < c->d_tgt) {
        c->d_q8 += FM1_FX_DSLEW;
        if (c->d_q8 > c->d_tgt) c->d_q8 = c->d_tgt;
    } else if (c->d_q8 > c->d_tgt) {
        c->d_q8 -= FM1_FX_DSLEW;
        if (c->d_q8 < c->d_tgt) c->d_q8 = c->d_tgt;
    }

    /* And chase SPREAD, at the SAME rate and for the same reason. Moving
     * the right tap is moving a read position, so it is the one class of
     * control that cannot be applied per block (DELAY.md 6.5); and sharing
     * FM1_FX_DSLEW rather than inventing a second constant is what keeps
     * the two taps bending by the same interval while a knob moves. The
     * right tap covers less ground than the left -- a quarter of it at the
     * top of SPREAD -- so it arrives sooner, which is a glide finishing
     * early and not a jump. */
    if (c->d_rq8 < c->d_rtgt) {
        c->d_rq8 += FM1_FX_DSLEW;
        if (c->d_rq8 > c->d_rtgt) c->d_rq8 = c->d_rtgt;
    } else if (c->d_rq8 > c->d_rtgt) {
        c->d_rq8 -= FM1_FX_DSLEW;
        if (c->d_rq8 < c->d_rtgt) c->d_rq8 = c->d_rtgt;
    }

    /* Mono in, accumulated across the step so the line is written the
     * AVERAGE of the samples it stands for. */
    c->d_in += (il + ir) >> 1;

    if (++c->d_ph >= (1u << sh)) {
        int32_t tl, tr, fbk, x;

        c->d_ph = 0;
        /* The tap, in LINE samples: the time is in full-rate samples and
         * each line sample covers 1 << sh of them. */
        /* SPREAD is where the RIGHT tap sits, as a fraction of the left's
         * time -- and it is read here as a POSITION, not as a ratio applied
         * to the left tap. The ratio was a multiply and two shifts on every
         * line step; carrying the position instead makes it the same shift
         * the left tap takes, and is what lets it be slewed at all. */
        tl = fx_line_read(c->line.s16, c->d_w, c->d_q8 >> sh);
        tr = fx_line_read(c->line.s16, c->d_w, c->d_rq8 >> sh);

        /* THE OUTGOING TAP, while a sync change is dying away. See the
         * d_xf block in fx_chan_t for why this exists and why d_xsh is
         * read instead of sh.
         *
         * THE FEEDBACK TAKES THE MIXED VALUE, not the new tap: `fbk` is
         * computed below from `tl`, which is the crossfaded result by the
         * time it gets there. Feeding the loop the new tap while the output
         * still carried the old one would put a step into the one path in
         * this effect that remembers it -- the loop would circulate the
         * discontinuity the fade exists to hide, once per repeat. */
        if (c->d_xf != 0u) {
            const int32_t xl = fx_line_read(c->line.s16, c->d_w,
                                            c->d_xq8 >> c->d_xsh);
            const int32_t xr = fx_line_read(c->line.s16, c->d_w,
                                            c->d_xrq8 >> c->d_xsh);
            const int32_t f = (int32_t)c->d_xf;     /* old weight, falling */
            tl += ((xl - tl) * f) >> FM1_FX_XSHIFT;
            tr += ((xr - tr) * f) >> FM1_FX_XSHIFT;
            c->d_xf--;
        }

        fbk = fm1_tpt1_lp(&c->damp, (tl * c->fb) >> 7);
        x = sh ? (c->d_in >> sh) : c->d_in;
        c->line.s16[c->d_w] = fx_line_pack(x + fbk);

        c->d_w = (c->d_w + 1u) & FM1_FX_LMASK;
        c->d_in = 0;
        c->d_pl = c->d_cl; c->d_cl = tl;
        c->d_pr = c->d_cr; c->d_cr = tr;
    }

    /* Between line steps, interpolate rather than hold.
     *
     * The fraction is (d_ph + 1) / (1 << sh), NOT d_ph / (1 << sh): it has
     * to REACH the new tap at the end of the step, not start there. With
     * d_ph alone, stage 0 -- where every sample is a step and d_ph is
     * always 0 here -- emitted the PREVIOUS tap and put a sample of delay
     * into an effect whose whole job is being exactly where it claims.
     *
     * As written, stage 0 gives the fraction 1/1 every sample and is
     * bit-for-bit what the delay always was. */
    ph = (int32_t)c->d_ph + 1;
    *wl = c->d_pl + (((c->d_cl - c->d_pl) * ph) >> sh);
    *wr = c->d_pr + (((c->d_cr - c->d_pr) * ph) >> sh);
}

/* THE ACCUMULATOR RUNS FOUR BITS BELOW THE LINE.
 *
 * The line stores int16 at Q15, which is the same resolution Clouds gives
 * this topology and plenty. What is NOT plenty is quantising to that
 * resolution at every arithmetic step: there are twelve coefficient
 * multiplies in one trip round the loop, and a multiply that truncates its
 * result to a whole line unit throws away up to one unit each time. At a
 * tail level of twenty-five units that is half the signal per pass, and it
 * measured exactly that way -- the decay was clean for fourteen decibels
 * and then fell off a cliff.
 *
 * Clouds does not have this problem because its arithmetic is float and
 * only its line writes quantise. Four fractional bits buy the same
 * property: the multiplies lose a sixteenth of a unit instead of a whole
 * one, and the only quantiser left is the line write, six per pass, which
 * is what Clouds has too.
 *
 * So every value in fx_rv1 below is Q4 -- sixteen times the line's scale --
 * and FX_RV_ONE is what "full scale" means in it.
 *
 * The cost is overflow headroom: x * g has to stay inside int32, and
 * 524272 * 4096 is 2,147,397,632, which clears INT32_MAX by eighty-six
 * thousand. So every multiply's input must be inside FX_RV_ONE -- but only
 * ONE of the twelve call sites can fail that on its own. A line read is
 * bounded by the line, an allpass's v is saturated before it is stored,
 * and the input is bounded by the bus clamp. The exception is the damping
 * filter, whose argument is a DIFFERENCE of two full-scale values and can
 * be twice either of them; that one uses fx_rv_muls. Saturating at all
 * twelve cost about a point of the audio budget to defend one.
 */
#define FX_RV_Q    4
#define FX_RV_ONE  (32767 << FX_RV_Q)

static inline int32_t fx_rv_sat(int32_t v)
{
    if (v >  FX_RV_ONE) return  FX_RV_ONE;
    if (v < -FX_RV_ONE) return -FX_RV_ONE;
    return v;
}

/* Q12 coefficient multiply, TRUNCATED toward zero.
 *
 * Toward zero rather than to nearest, and that is settled by measurement
 * twice over: round-to-nearest can hand back more than it was given, and
 * in a feedback loop that is a limit cycle. In the delay network it made an
 * impulse grow from 30 to 73; here it made DECAY 60 settle at a constant
 * 2.0 and DECAY 127 drift UP to 21 and stay there. Toward zero is
 * symmetric, so no DC, and strictly contracting, so nothing circulates for
 * ever. `g` may be negative -- the allpass chain alternates its sign. */
static inline int32_t fx_rv_mul(int32_t x, int32_t g)
{
    int32_t p = x * g;
    return p >= 0 ? p >> 12 : -((-p) >> 12);
}

/* The same, for the one argument that is not already bounded. */
static inline int32_t fx_rv_muls(int32_t x, int32_t g)
{
    return fx_rv_mul(fx_rv_sat(x), g);
}

/* And the same CARRYING ITS RESIDUE FORWARD, for the multiplies that are
 * inside the loop. Same construction as fx_rv_packe below, one step
 * earlier: the quantiser is still truncation toward zero and nothing in it
 * rounds up, but what it drops is added into the next product at the same
 * call site, so the running error is bounded instead of accumulating.
 *
 * It is here because once fx_rv_packe stopped the line write losing an LSB
 * a time, THESE became the floor. Each one drops at most 1/16 of a line
 * unit against the packer's 1, which is why they were ignorable before and
 * are not now: twelve of them a lap is about 0.37 units where the six packs
 * were 3.0. Measured at -46 dBFS into PLATE, they were 0.57 dB of the
 * 0.86 dB the tail still read short (REVERB.md T6's bottom bound is 0.5).
 *
 * The residue is a Q12 remainder, so up to 4095, and it must fit alongside
 * the product: fx_rv_mul's own comment prices x*g at 524272 * 4096 =
 * 2,147,397,632, which clears INT32_MAX by 86,015. 4,095 fits inside that
 * margin with 81,920 to spare, and that is why the bound on every
 * multiply's argument in that comment is load-bearing here too. */
/* A Q12 coefficient multiply whose RESULT is Q4 rather than line scale.
 *
 * The product is bit-for-bit fx_rv_mul's -- only the shift differs -- so it
 * carries exactly the same overflow bound and no new one. What it buys is
 * the four fractional bits, kept instead of being thrown away and then
 * shifted back in. That matters in precisely one place, the input, and it
 * matters at the bottom of the dynamic range: at -46 dBFS the PLATE's
 * `fx_rv_mul(il + ir, rv_gain)` was a sine with a peak of NINE line units,
 * and truncating each sample of that toward zero costs 0.8 dB of rms. The
 * comment that used to sit at the call site said "the fraction it drops is
 * not the fraction that mattered" -- true at -6 dBFS, false at -46, and T6
 * asks at -46. */
static inline int32_t fx_rv_mulq(int32_t x, int32_t g)
{
    int32_t p = x * g;
    return p >= 0 ? p >> (12 - FX_RV_Q) : -((-p) >> (12 - FX_RV_Q));
}

static inline int32_t fx_rv_mule(int32_t x, int32_t g, int16_t *e)
{
    int32_t p = x * g + *e;
    int32_t q = p >= 0 ? p >> 12 : -((-p) >> 12);
    *e = (int16_t)(p - (q << 12));
    return q;
}

/* Q4 down to the line. The only quantiser in the loop. */
static inline int16_t fx_rv_pack(int32_t v)
{
    v = fx_rv_sat(v);
    return (int16_t)(v >= 0 ? v >> FX_RV_Q : -((-v) >> FX_RV_Q));
}

/* --- AND THE ONLY QUANTISER IS NOISE-SHAPED -------------------------------
 *
 * fx_rv_pack truncates TOWARD ZERO, which is the one rounding rule that
 * cannot make the loop grow -- and it is also, for exactly the same reason,
 * a SYSTEMATIC LOSS OF MAGNITUDE. Every line write throws away between 0
 * and 15/16 of a line unit, always in the direction of zero, and a round
 * trip makes six of them. That is a FIXED number of units per lap against
 * a tail whose level is falling, so it is a GROWING FRACTION: it shortens
 * the tail in proportion to LAPS PER SECOND rather than to loop gain, and
 * it shortens a quiet tail more than a loud one.
 *
 * Measured, before this: ROOM at 7.9 laps a second came in 42% under the
 * RT60 its loop gain predicts, PLATE at 4.7 was 26% under, HALL at 2.9 was
 * 23%. The same HALL tail excited twenty decibels quieter measured 26.08 s
 * against 45.46 -- a decay set by a gain cannot do that, and that is the
 * proof the fault is arithmetic and not the decay scalar.
 *
 * ERROR FEEDBACK, one state word per line. Keep what the pack threw away
 * and add it into the next value written to the SAME line:
 *
 *     q[n] = Q(v[n] + e[n-1]),    e[n] = (v[n] + e[n-1]) - 16*q[n]
 *
 * so  16*q[n] = v[n] + e[n-1] - e[n].
 *
 * The error is DIFFERENTIATED. Over any window, 16*sum(q) = sum(v) + e[-1]
 * - e[N]: the total error is bounded by 30/16 of a line unit FOR EVER,
 * whatever N is, where plain truncation accumulates about 0.47 units per
 * write without bound. The loss stops being systematic, so the tail stops
 * being level-dependent.
 *
 * IT DOES NOT PUT BACK THE DC THE TRUNCATION EXISTS TO PREVENT, and this is
 * the thing to be sure of, because carrying an error forward is exactly the
 * change that can.
 *
 *   - Round-to-NEAREST was tried and is in fx_rv_mul's comment: it can hand
 *     back more than it was given on a sustained value, so the loop has a
 *     rounding rule with GAIN in it and it limit-cycles -- measured, DECAY
 *     127 drifted up to 21 and stayed. This is a different animal. The
 *     quantiser is still truncation toward zero; nothing in it rounds up.
 *     What is added is a correction whose running sum is bounded by one
 *     unit, so it cannot supply energy: over any interval the signal that
 *     reaches the line is the signal that was asked for, plus or minus the
 *     same one unit at the start and at the end.
 *   - The injected error has ZERO MEAN BY CONSTRUCTION -- it is a first
 *     difference, and the first difference of a bounded sequence has a
 *     running sum that is bounded, hence a DC component of zero. Truncation
 *     toward zero is only DC-free because it is SYMMETRIC in sign; this is
 *     DC-free because it is a difference, which is the stronger property.
 *   - The DC blocker (FM1_RV_KHP) is still in the loop and still sees the
 *     shaped error at the one frequency it removes.
 *
 * What it costs that truncation did not: the tail no longer reaches exactly
 * zero and stays, it reaches a bounded wander of about one line unit --
 * -90 dBFS, high-pass shaped, below the int16 line's own floor. lowend()
 * and the DC assertion in test_mix are the check, and both improve.
 *
 * TWO ALTERNATIVES WERE PRICED.
 *
 *   - MORE FRACTIONAL BITS IN THE LINE. An int32 line is the direct fix and
 *     it does not fit: FM1_FX_LINE is 16,384 int16 = 32 KiB a channel and
 *     four channels is 128 KiB of a 336 KiB .pool that already holds 191
 *     KiB of engine -- 48 KiB spare against the 128 KiB that doubling the
 *     width costs. Halving the line instead (the s32 view that already
 *     exists in the union) does not work either: HALL's geometry ends at
 *     8,180 words and the pre-delay occupies 8,192 .. 16,383, so the reverb
 *     needs the whole 16,384 and the s32 view has 8,192. The arithmetic is
 *     in fm1_route.h and it is the reason the line is int16 at all.
 *   - ERROR FEEDBACK ON THE TWELVE Q12 MULTIPLIES too. They truncate in Q4,
 *     so each loses at most 1/16 of a line unit against the pack's 1 --
 *     after this, twelve of those are about 0.37 units a lap against the
 *     six packs' 3.0. Twelve more state words and twelve more adds to take
 *     the remaining eighth; not worth it, and the measurement below says
 *     so.
 *
 * NOT fx_sh_tick's write. The shimmer's buffer is a pitch shifter, not a
 * loop: its error is not recirculated, and its character is not up for
 * negotiation.
 */
static inline int16_t fx_rv_packe(int32_t v, int8_t *e)
{
    int32_t q;
    v = fx_rv_sat(v + *e);
    q = v >= 0 ? v >> FX_RV_Q : -((-v) >> FX_RV_Q);
    /* The residue of a truncation toward zero has the sign of v and a
     * magnitude below one line unit, so it always fits an int8 -- and when
     * the saturator bit, v is a multiple of 16 and the residue is 0, which
     * is right: a clip is not an error to be carried forward. */
    *e = (int8_t)(v - (q << FX_RV_Q));
    return (int16_t)q;
}

/* Where line `n` keeps the sample written `o` samples ago (1 <= o <= len).
 * The cursor is the slot about to be written, so it currently holds the
 * OLDEST sample -- delay exactly len, which is what every TAIL read wants
 * and why those do not come through here. */
static inline uint32_t fx_rv_at(const fx_chan_t *c, uint32_t n, uint32_t o)
{
    uint32_t len = c->rv_len[n];
    uint32_t i;

    /* Clamped, not trusted. One conditional subtract below only brings the
     * index back in range for o <= len, and an o larger than that is not a
     * wrapped read -- it is a write into whatever follows this line. That
     * is how the plate's AP1 smear went off the end of the channel. */
    if (o < 1u)   o = 1u;
    if (o > len)  o = len;
    i = (uint32_t)c->rv_c[n] + len - o;
    if (i >= len) i -= len;
    return (uint32_t)c->rv_b[n] + i;
}

/* The oldest sample of line n, lifted into the accumulator's Q4. */
#define FX_RV_TAIL(c, n) \
    (((int32_t)(c)->line.s16[(c)->rv_b[n] + (c)->rv_c[n]]) << FX_RV_Q)

/* Where line n is written this sample. */
#define FX_RV_HEAD(c, n)  ((c)->rv_b[n] + (c)->rv_c[n])

/* One allpass stage, reading its tail and writing its head:
 *
 *     v = x + g*tail        line[head] = v
 *     y = tail - g*v
 *
 * Y/X = (z^-L - g)/(1 - g z^-L): unity magnitude at every frequency, so it
 * smears the input in time without colouring it. Four of these on the input
 * turn a click into a cloud; the four INSIDE the loop are what turn the
 * loop's echoes into a tail, and leaving those out is the whole reason the
 * first attempt rang. */
static inline int32_t fx_rv_ap(fx_chan_t *c, uint32_t n, int32_t x, int32_t g)
{
    uint32_t p = FX_RV_HEAD(c, n);
    int32_t  r = ((int32_t)c->line.s16[p]) << FX_RV_Q;
    int32_t  v = fx_rv_sat(x + fx_rv_mule(r, g, &c->rv_me[n][0]));

    /* Noise-shaped, all three of them, because four of these eight ARE the
     * loop. See fx_rv_packe: what the quantiser drops goes into the next
     * value through the same point. */
    c->line.s16[p] = fx_rv_packe(v, &c->rv_pe[n]);
    return r - fx_rv_mule(v, g, &c->rv_me[n][1]);
}

/* One sample of DC blocker for half `h`, Q4 in and Q4 out.
 *
 *     y[n] = x[n] - x[n-1] + R*y[n-1]
 *
 * See FM1_RV_KHP for the corner, the form and the placement. Two things are
 * saturated and both have to be:
 *
 *   - y[n-1] going into the multiply, because fx_rv_mul needs its argument
 *     inside FX_RV_ONE for x*g to stay in int32 -- the same constraint, and
 *     the same helper, the damping filter uses.
 *   - y[n] before it is stored, because x - x[n-1] is a difference of two
 *     full-scale values and can be twice either of them.
 */
static inline int32_t fx_rv_dc(fx_chan_t *c, uint32_t h, int32_t x)
{
    int32_t y = x - c->rv_hx[h] + fx_rv_muls(c->rv_hy[h], FM1_RV_KHP);
    c->rv_hx[h] = x;
    c->rv_hy[h] = fx_rv_sat(y);
    return c->rv_hy[h];
}

/* A unipolar LFO, 0..32767. Unipolar because every tap it moves is an
 * offset that must stay positive -- the AP1 smear is read at 5 of the
 * hall's 59, and a bipolar swing of its depth of 30 would ask for an
 * offset of -10. Both taps therefore sweep UP from their base: del2 from
 * tap2 to tap2 + FM1_RV_MD2, and the smear from sm[0] to sm[0] + sm[1]. */
static inline int32_t fx_rv_lfo(uint32_t ph)
{
    uint32_t p16 = ph >> 16;
    uint32_t ti = p16 >> 6, tf = p16 & 63u;
    int32_t  a = fm1_sine_table[ti], b = fm1_sine_table[ti + 1];
    return ((a + (((b - a) * (int32_t)tf) >> 6)) + 32768) >> 1;
}

/* Read line `n` at a fractional offset, Q8 samples; returns Q4.
 *
 * The interpolation is done IN Q4 rather than at line scale and lifted
 * afterwards -- `(b - a) * f >> 4` is the same expression shifted, and it
 * keeps the four bits that are the whole point of the accumulator. Lifting
 * a rounded line-scale result would have thrown them straight back away. */
static inline int32_t fx_rv_frac(const fx_chan_t *c, uint32_t n, int32_t o_q8)
{
    uint32_t o = (uint32_t)(o_q8 >> 8), f = (uint32_t)(o_q8 & 255);
    int32_t  a, b;

    if (o < 1u) o = 1u;
    if (o > (uint32_t)c->rv_len[n] - 2u) o = (uint32_t)c->rv_len[n] - 2u;
    a = (int32_t)c->line.s16[fx_rv_at(c, n, o)];
    b = (int32_t)c->line.s16[fx_rv_at(c, n, o + 1u)];
    return (a << FX_RV_Q) + (((b - a) * (int32_t)f) >> (8 - FX_RV_Q));
}

/* --- the octave-up shifter ------------------------------------------------
 *
 * Reads its buffer twice as fast as it is written, which is the same thing
 * as a delay that shrinks by one sample per sample. Two taps half a buffer
 * apart, each faded in and out by a triangle, so the moment one tap runs
 * off the end the other is at full gain in the middle of the buffer.
 */
static inline int32_t fx_sh_tap(const fx_chan_t *c, int32_t d_q8)
{
    uint32_t di = (uint32_t)(d_q8 >> 8), f = (uint32_t)(d_q8 & 255);
    uint32_t a = ((uint32_t)c->rv_shw - di) & FX_SH_MASK;
    uint32_t b = (a - 1u) & FX_SH_MASK;
    int32_t  x = (int32_t)c->line.s16[FX_SH_B + a];
    int32_t  y = (int32_t)c->line.s16[FX_SH_B + b];

    return (x << FX_RV_Q) + (((y - x) * (int32_t)f) >> (8 - FX_RV_Q));
}

/* The triangle, Q12, from a Q16 position in the window. */
static inline int32_t fx_sh_win(uint32_t p)
{
    return (int32_t)(p < 32768u ? (p >> 3) : ((65536u - p) >> 3));
}

/* One sample of octave up, in Q4. */
static inline int32_t fx_sh_tick(fx_chan_t *c, int32_t in)
{
    uint32_t pa = c->rv_shp >> 16, pb = (pa + 32768u) & 0xFFFFu;
    int32_t  out;

    /* Delay runs from the whole buffer down to nothing, so the read moves
     * through the buffer at twice the write's speed. */
    out  = fx_rv_mul(fx_sh_tap(c, (int32_t)(((65536u - pa) * FX_SH_N) >> 8)),
                     fx_sh_win(pa));
    out += fx_rv_mul(fx_sh_tap(c, (int32_t)(((65536u - pb) * FX_SH_N) >> 8)),
                     fx_sh_win(pb));

    c->line.s16[FX_SH_B + c->rv_shw] = fx_rv_pack(in);
    c->rv_shw = (uint16_t)(((uint32_t)c->rv_shw + 1u) & FX_SH_MASK);
    c->rv_shp += FX_SH_INC;
    return fx_rv_muls(out, FM1_RV_SHMK);
}

/* REVERB, one sample. Shared by both paths, like fx_crush1 and fx_delay1. */
static inline void fx_rv1(fx_chan_t *c, int32_t il, int32_t ir,
                          int32_t *wl, int32_t *wr)
{
    const int32_t kap = c->rv_kap, krt = c->rv_krt, klp = c->rv_klp;
    int32_t acc, apout, t1, t2;
    uint32_t n;

    c->rv_ph[0] += FM1_RV_INC1;
    c->rv_ph[1] += FM1_RV_INC2;

    /* BOTH long delays are read before EITHER is written.
     *
     * The cursor is the slot about to be written and also the slot holding
     * the oldest sample, so a read after a write on the same line returns
     * this sample rather than the one from 3411 ago. The left half writes
     * del1 and the right half reads it, so taking both taps up front is
     * what keeps the figure of eight a loop instead of a wire. Clouds does
     * not need this -- its write pointer decrements, so its head and its
     * tail are different slots. */
    t2 = fx_rv_frac(c, RV_DEL2,
                    ((int32_t)c->rv_tap2 << 8)
                        + ((fx_rv_lfo(c->rv_ph[1]) * FM1_RV_MD2) >> 7));
    t1 = FX_RV_TAIL(c, RV_DEL1);

    /* The smear inside AP1: a modulated tap of its own buffer, written back
     * 100 samples down. It costs one read and one write and it is the
     * cheapest decorrelation in the whole structure. */
    {
        const uint16_t *sm = c->rv_sm;
        int32_t o = ((int32_t)sm[0] << 8)
                  + ((fx_rv_lfo(c->rv_ph[0]) * (int32_t)sm[1]) >> 7);
        int32_t v = fx_rv_frac(c, RV_AP1, o);
        /* AP1's own error word, shared with the allpass write above it:
         * both land in AP1's buffer, and the bound in fx_rv_packe is per
         * LINE, not per call site. */
        c->line.s16[fx_rv_at(c, RV_AP1, sm[2])] =
            fx_rv_packe(v, &c->rv_pe[RV_AP1]);
    }

    /* In, summed to mono and scaled to the level this network is tuned for.
     * 0.2 is Clouds' and Rings' input gain for the same topology, and the
     * loop's own gain structure brings the wet back out near the dry -- so
     * there is no output trim to get wrong.
     *
     * Scaled STRAIGHT INTO Q4 by fx_rv_mulq, which is the same product
     * shifted differently and so carries the same overflow bound -- NOT
     * `(il + ir) << 4` into the multiply, which at a 4.0 bus is 6.9e9 and
     * wraps. This used to drop the four fractional bits here and shift
     * them back in, on the argument that "the fraction it drops is not the
     * fraction that mattered". At -6 dBFS that is true. At the -46 dBFS
     * REVERB.md T6 asks at, the PLATE's input is a sine nine line units
     * tall and the fraction is 0.8 dB of it. */
    /* THE PRE-DELAY LINE, written at the network's own rate.
     *
     * Mono, because the diffusers are: what goes into the tank has been
     * summed since the first version. Written before it is read, and read
     * at least one sample back, so there is no same-slot hazard. */
    {
        int32_t in = fx_rv_mulq(il + ir, c->rv_gain);
        /* fx_rv_packe, not fx_line_pack: this line is at the REVERB's
         * Q4 resolution, and the delay's packer scales the bus by four on
         * the way in. Mixing the two conventions would put the input in
         * twelve decibels hot. Noise-shaped like every other line write,
         * and here it is what the Q4 input gain above is FOR: without it
         * the four bits just bought are rounded straight back off on the
         * next line. */
        c->line.s16[FM1_RV_PREB + c->rv_pw] = fx_rv_packe(in, &c->rv_pre_e);
        c->rv_pw = (uint16_t)((c->rv_pw + 1u) & FM1_RV_PREM);

        if (!c->rv_atk) {
            /* ONE TAP. The common case, and the whole of what this costs
             * when ATTACK is closed: a compare. */
            uint32_t d = (uint32_t)c->rv_pre + 1u;
            acc = (int32_t)c->line.s16[FM1_RV_PREB
                                       + ((c->rv_pw - d) & FM1_RV_PREM)]
                  << FX_RV_Q;
        } else {
            /* FOUR, spread across the attack window with rising gain, so
             * the tank is excited progressively instead of at once.
             *
             * Delay and weight must rise TOGETHER. The tap read d samples
             * back carries the input from d samples ago, so a larger d
             * arrives later: pairing the largest weight with the largest
             * delay is what makes the burst grow. Pairing them the other
             * way round -- which is what this did first -- gives four
             * decaying excitations, and the bloom you then hear is only
             * the tank's own diffusion filling in behind them.
             *
             * k == 0 sits at the pre-delay itself, so ATTACK lengthens the
             * swell without also pushing the onset later. That is PREDLY's
             * job, and the two stay independent. */
            static const int32_t W[FM1_RV_NATK] = { 1, 2, 3, 4 };
            int32_t sum = 0;
            uint32_t k;
            for (k = 0; k < FM1_RV_NATK; k++) {
                uint32_t d = (uint32_t)c->rv_pre + 1u
                           + ((uint32_t)c->rv_atk * k) / (FM1_RV_NATK - 1u);
                sum += (int32_t)c->line.s16[FM1_RV_PREB
                                            + ((c->rv_pw - d) & FM1_RV_PREM)]
                       * W[k];
            }
            acc = (sum / 10) << FX_RV_Q;
        }
    }

    /* Diffuse. The sign of the coefficient alternates, which is what stops
     * the four stages from reinforcing each other into a single longer
     * allpass. */
    acc = fx_rv_ap(c, RV_AP1, acc,  kap);
    acc = fx_rv_ap(c, RV_AP2, acc,  kap);
    acc = fx_rv_ap(c, RV_AP3, acc,  kap);
    acc = fx_rv_ap(c, RV_AP4, acc,  kap);
    apout = fx_rv_sat(acc);

    /* SHIMMER: the octave goes IN SERIES with the loop, not beside it.
     *
     * The first version added the shifted signal to apout, which is the
     * obvious thing and is wrong: that is a second feedback path alongside
     * the one DECAY already drives, so the two loop gains SUM. At DECAY
     * 100 the reverb's own round trip is 0.90 and a shimmer of 0.44 took
     * the total to 1.34 -- measured, it climbed to the rail in six seconds
     * and stayed there.
     *
     * Crossfading one of the two loop taps instead leaves the loop gain
     * exactly krt^2 whatever SHIMMER is set to. At 0 the tap is the plain
     * tail; at full it is entirely the octave, so every trip round shifts
     * again and the shimmer climbs, which is the whole point of it. What
     * stops THAT is the damping: content that has climbed far enough
     * leaves the band the low pass passes.
     *
     * rv_shim is zero for HALL and PLATE, so they pay one compare. */
    if (c->rv_shim)
        t1 = t1 + fx_rv_muls(fx_sh_tick(c, t1) - t1, c->rv_shim);

    /* Left half of the figure of eight: apout plus the OTHER half's long
     * delay, damped, diffused twice, into this half's long delay. */
    /* THE DECAY SCALAR IS THE ONE MULTIPLY THAT COMPOUNDS: it is applied
     * to the whole tail once per half, every lap, for the whole life of
     * the tail. Its residue is carried like every other one in the loop. */
    acc = fx_rv_sat(apout + fx_rv_mule(t2, krt, &c->rv_ke[0]));
    /* fx_rv_mul saturates its own argument, which is what keeps the
     * difference of two full-scale Q4 values inside int32 here. */
    c->rv_lp[0] += fx_rv_muls(acc - c->rv_lp[0], klp);
    /* DC out, here and nowhere else: after the damping filter, before the
     * tank allpasses, inside the loop. FM1_RV_KHP has the argument. */
    acc = fx_rv_dc(c, 0, c->rv_lp[0]);
    acc = fx_rv_ap(c, RV_D1A, acc, -kap);
    acc = fx_rv_ap(c, RV_D1B, acc,  kap);
    acc = fx_rv_sat(acc);
    c->line.s16[FX_RV_HEAD(c, RV_DEL1)] =
        fx_rv_packe(acc, &c->rv_pe[RV_DEL1]);
    /* x2, as Clouds writes it, then back down out of Q4 -- and THEN the
     * room's makeup, which is why it is here and not in rv_gain.
     *
     * AFTER the line write and after the shift, both deliberately. After
     * the write, because the loop must carry the level it was tuned at;
     * this is a tap off the tank, not a stage in it. After the shift,
     * because fx_rv_mul's product has to stay inside int32 and a Q4
     * accumulator at FX_RV_ONE times a gain above unity does not -- shifted
     * to the bus first, the argument is at most 65534 and the trim could go
     * to 32767 in Q12 before it mattered. The three fractional bits dropped
     * on the way are below the bus's own resolution, which is where this
     * value is going. */
    *wl = fx_rv_mul(acc >> (FX_RV_Q - 1), c->rv_out);

    /* Right half, the mirror of it, on del1's tap. */
    acc = fx_rv_sat(apout + fx_rv_mule(t1, krt, &c->rv_ke[1]));
    c->rv_lp[1] += fx_rv_muls(acc - c->rv_lp[1], klp);
    acc = fx_rv_dc(c, 1, c->rv_lp[1]);
    acc = fx_rv_ap(c, RV_D2A, acc,  kap);
    acc = fx_rv_ap(c, RV_D2B, acc, -kap);
    acc = fx_rv_sat(acc);
    c->line.s16[FX_RV_HEAD(c, RV_DEL2)] =
        fx_rv_packe(acc, &c->rv_pe[RV_DEL2]);
    *wr = fx_rv_mul(acc >> (FX_RV_Q - 1), c->rv_out);

    /* Every line advances together. They are read before they are written,
     * so this is the only place a cursor moves. */
    for (n = 0; n < FM1_RV_NLINE; n++)
        if (++c->rv_c[n] >= c->rv_len[n]) c->rv_c[n] = 0;
}

/* The reverb at HALF RATE, which is the only reason it is affordable.
 *
 * Four channels of it measured 139.7% of the device's audio budget --
 * not expensive, impossible -- and the tail has nothing above 11 kHz that
 * the damping filter in the loop has not already taken out. So the network
 * runs on every second sample and this is the plumbing around it.
 *
 * DOWN: a [1,2,1]/4 filter centred on the pair's first sample.
 *
 * The obvious choice is a two-tap mean, and it was the first one here --
 * but `make -C dsp verb` measures what a high input folds down to, and a
 * 15 kHz tone put 23% of the wet below 8 kHz, which is alias and nothing
 * else. Widening to three taps costs one add and one stored sample and
 * takes about 6 dB off that. It is still not a steep filter; what it is
 * protecting is a reverb tail rather than a signal path, and the dry is
 * untouched.
 *
 * UP: linear interpolation between the last two network outputs. Holding
 * the last one instead is a zero-order hold, which is a comb with a null
 * at 11 kHz and a staircase that is audible as grit on a bright tail.
 * Interpolating costs an add and a shift.
 *
 * The half-sample delay this introduces is 11 microseconds and lands on
 * the wet path only, where it is indistinguishable from the room.
 */
static inline void fx_rv_half(fx_chan_t *c, int32_t il, int32_t ir,
                              int32_t *wl, int32_t *wr)
{
    if (c->rv_odd) {
        /* Second of the pair: filter the three samples centred on the
         * first and run the network on the result. */
        int32_t dl = (c->rv_hpv[0] + 2 * c->rv_hin[0] + il) >> 2;
        int32_t dr = (c->rv_hpv[1] + 2 * c->rv_hin[1] + ir) >> 2;
        c->rv_hpv[0] = il;
        c->rv_hpv[1] = ir;
        c->rv_hl[0] = c->rv_hl[1];
        c->rv_hr[0] = c->rv_hr[1];
        fx_rv1(c, dl, dr, &c->rv_hl[1], &c->rv_hr[1]);
        *wl = c->rv_hl[1];
        *wr = c->rv_hr[1];
    } else {
        c->rv_hin[0] = il;
        c->rv_hin[1] = ir;
        *wl = (c->rv_hl[0] + c->rv_hl[1]) >> 1;
        *wr = (c->rv_hr[0] + c->rv_hr[1]) >> 1;
    }
    c->rv_odd ^= 1u;
}

static inline void fx_chan_tick(fx_chan_t *c, uint32_t w,
                                int32_t il, int32_t ir,
                                int32_t *ol, int32_t *orr)
{
    int32_t wl = il, wr = ir;

    switch (c->type) {
    case FX_CHORUS: {
        /* Two taps 90 degrees apart, which is what makes it stereo without a
         * second LFO. p1 is rate, p2 is depth. */
        /* One phase cycle is 2^32, so Hz = inc * 44100 / 2^32 and one hertz
         * is 97391. The old constants -- 200000 + p1*26000 -- were therefore
         * 2.05 Hz to 35.96 Hz, not the 0.05..0.8 the comment claimed: forty
         * times too fast, with the DEFAULT p1 of 64 landing on 19.1 Hz. At
         * that rate the delay sweeps its whole range in 26 ms and reverses
         * hard at each apex, which is a warble, not a chorus.
         *
         * rings/dsp/fx/chorus.h runs its two LFOs at 0.184 and 0.239 Hz. */
        uint32_t inc = 4870u + (uint32_t)c->p1 * 575u;       /* 0.05..0.8 Hz */
        c->phase += inc;

        int32_t depth = (int32_t)c->p2;                      /* 0..127 */
        for (int s = 0; s < 2; s++) {
            uint32_t ph = c->phase + (s ? 0x40000000u : 0u); /* +90 degrees */
            uint32_t p16 = ph >> 16;                         /* 0..65535 */
            int32_t  tri = (int32_t)(p16 < 32768u ? p16 : 65535u - p16);

            /* 4..20 ms of delay, modulated. Q8 for a fractional tap. */
            int32_t d_q8 = (180 << 8) + ((tri * depth * 3) >> 8);
            uint32_t di = (uint32_t)(d_q8 >> 8), df = (uint32_t)(d_q8 & 0xFF);
            uint32_t base = s ? FM1_FX_CSIDE : 0u;
            if (di > FM1_FX_CWIN - 2u) di = FM1_FX_CWIN - 2u;

            {
            /* The chorus keeps its own small window at the bottom of the
             * shared line, and the right side at the midpoint. Its taps are
             * 20 ms and the line is 371, so masking to FM1_FX_CWIN costs it
             * nothing and leaves the rest for the delay. */
            uint32_t r0 = (w - di) & FM1_FX_CMASK;
            uint32_t r1 = (r0 - 1u) & FM1_FX_CMASK;
            int32_t a = fx_line_get(c->line.s16[base + r0]);
            int32_t b = fx_line_get(c->line.s16[base + r1]);
            int32_t v = a + (((b - a) * (int32_t)df) >> 8);
            if (s) wr = v; else wl = v;
            }
        }
        break;
    }
    case FX_FOLD: {
        int32_t drive = Q12_ONE + (int32_t)c->p1 * 24;       /* 1.0 .. ~1.75x */
        int32_t bias  = ((int32_t)c->p2 - 64) * 64;
        wl = fx_fold1(il, drive, bias);
        wr = fx_fold1(ir, drive, bias);
        break;
    }
    case FX_DRIVE: {
        /* Up to 4x in, which is where the cubic has clearly stopped being
         * linear without being a square wave. */
        int32_t g    = Q12_ONE + ((int32_t)c->p1 * 3 * Q12_ONE) / 127;
        int32_t bias = ((int32_t)c->p2 - 64) * 64;
        wl = fx_drive1(il, g, bias);
        wr = fx_drive1(ir, g, bias);
        break;
    }
    case FX_WIDTH: {
        /* Mid/side. p1 = 0 is mono, 64 is unchanged, 127 is about 2x wide.
         * The side gain is p1/64, so 64 maps to exactly 1.0 -- an earlier
         * `* 2` here made the centre detent 2x wide, which the unity test
         * caught. */
        int32_t m  = (il + ir) >> 1;
        int32_t sd = (il - ir) >> 1;
        sd = (sd * (int32_t)c->p1) >> 6;
        wl = m + sd;
        wr = m - sd;
        break;
    }
    case FX_LP: case FX_HP:
        /* SCALED INTO THE FILTER'S RANGE, AND BACK OUT.
         *
         * braids::Svf clamps its own integrators to int16 (CLIP in svf.h),
         * but this bus deliberately carries FM1_FX_CEIL = 8.0 -- four voices
         * at full level reach 4.0 and the headroom is the whole point of the
         * int32 bus. So the filter saturated at an eighth of what it was
         * handed: an 18 dB hard clip, inside the loop, before any output
         * gain, on a channel the panel calls LOWPASS.
         *
         * That is verbatim the lesson this file already records for the comb
         * at the top of the header -- "it saturated INSIDE the loop, before
         * any output gain, so it never showed as clipping in a rendered
         * file" -- and then repeats two lines later. */
        /* No >> 3 and << 3 any more. That scaling was there because
         * braids::Svf clamps its integrators to int16 while this bus
         * deliberately carries up to 8.0 -- an 18 dB hard clip inside the
         * loop on a channel the panel calls LOWPASS. fm1_tpt_t clamps at
         * 1 << 28 and runs the signal three bits hot internally, so the
         * headroom the bus exists to provide survives the filter.
         *
         * It survives the RETURN now too. That claim was false for as long
         * as it has been written here: the integrators had the room, and
         * then fx_lphp1 handed the sample back through a Q15 saturator and
         * threw the top three bits away at the door. See the measurements
         * above fx_lphp1. */
        {
            const int lp = (c->type == FX_LP);
            wl = fx_lphp1(c, 0, il, lp);
            wr = fx_lphp1(c, 1, ir, lp);
        }
        break;
    case FX_CRUSH:
        fx_crush1(c, il, ir, &wl, &wr);
        break;
    case FX_DELAY:
        fx_delay1(c, w, il, ir, &wl, &wr);
        break;
    case FX_VERB:
        fx_rv_half(c, il, ir, &wl, &wr);
        break;
    default:
        break;      /* FX_NONE: the channel is a wire, wet is dry */
    }

    /* The chorus's window is written with the DRY input, always -- so a
     * channel switched on mid-patch reads recent audio rather than silence,
     * or whatever was sitting in it a minute ago. The delay writes its own
     * line inside fx_delay1, because what it stores is not the dry input:
     * it is the input plus the damped feedback, which is the loop. */
    if (c->taps) {
        uint32_t cw = w & FM1_FX_CMASK;
        c->line.s16[cw] = fx_line_pack(il);
        c->line.s16[FM1_FX_CSIDE + cw] = fx_line_pack(ir);
    }

    if (c->mix >= 127) { *ol = wl; *orr = wr; return; }
    *ol  = il + (((wl - il) * (int32_t)c->mix) >> 7);
    *orr = ir + (((wr - ir) * (int32_t)c->mix) >> 7);
}

/* Deposit a stereo sample at `dest`.
 *
 * `in` holds the per-channel input buffers for THIS sample, so a forward
 * cable (to a channel not yet visited) arrives with no delay. A backward or
 * self cable goes to the channel's accumulator instead, where it waits for
 * the next sample. `out` is the master bus.
 */
static inline void fx_deposit(fx_rack_t *r, uint8_t dest, uint32_t visiting,
                              int32_t *in_l, int32_t *in_r,
                              int32_t l, int32_t rr,
                              int32_t *out_l, int32_t *out_r)
{
    if (dest == DEST_OFF) return;
    if (dest == DEST_OUT) { *out_l += l; *out_r += rr; return; }

    if (DEST_IS_MIX(dest)) {
        uint32_t m = DEST_MIX_IDX(dest);
        r->mix_l[m] = fx_clamp(r->mix_l[m] + l);
        r->mix_r[m] = fx_clamp(r->mix_r[m] + rr);
        return;
    }
    if (!DEST_IS_FX(dest)) return;
    {
    uint32_t t = DEST_FX_IDX(dest);

    if (t > visiting) {                 /* forward: same sample */
        in_l[t] += l;
        in_r[t] += rr;
    } else {                            /* backward or self: next sample */
        r->ch[t].acc[0] = fx_clamp(r->ch[t].acc[0] + l);
        r->ch[t].acc[1] = fx_clamp(r->ch[t].acc[1] + rr);
    }
    }
}

/* One sample through the patchbay.
 *
 * `in_l`/`in_r` carry what the voices routed to each channel this sample, and
 * are consumed here. `out_l`/`out_r` already hold whatever the voices sent
 * straight to OUT, and receive everything the channels send there.
 */
/* `act` lists the PLUGGED channels, in ascending index order, gathered once
 * per block by the caller. Walking all four here instead cost about 50,000
 * cycles a block with a single effect patched -- three quarters of the work
 * being done to discover there was nothing to do.
 *
 * The indices in `act` are absolute, which matters: forward versus backward
 * is decided by channel NUMBER, not by position in this list, so the
 * one-sample rule stays what the panel says it is even when the channels in
 * between are unplugged.
 */
/* --- the fast path: a whole block, one channel at a time -----------------
 *
 * Everything above is evaluated per SAMPLE so that a cable pointing BACKWARD
 * becomes a one-sample feedback loop rather than a 5.8 ms slapback. That is
 * the right default and it is what makes the patchbay a patchbay.
 *
 * It is also expensive, and most patches never use it. A cable pointing
 * FORWARD "lands in its target's accumulator before that target runs, so it
 * arrives the same sample with no delay at all" -- which means that for a
 * purely forward graph, per-sample and per-block produce the SAME SAMPLES.
 * No feedback, no state crossing between channels, nothing to interleave.
 *
 * What the per-sample form costs for that unused generality, measured on
 * pi32v2: switching on one channel of FX_WIDTH -- four adds and two shifts
 * per sample -- cost 29,743 cycles, 2.0% of the audio budget. The mid/side
 * arithmetic is perhaps 1,500 of that. The rest is the accumulate loop,
 * fx_rack_sample, two clamps, four accumulator stores, a switch on the type
 * and fx_deposit, all behind pointers, 256 times over.
 *
 * So: detect a backward cable, and only pay for the interleave when one
 * exists. One loop per type with the state in locals, as the voice filter
 * does and for the same reason.
 */
static inline int fx_rack_has_feedback(const fx_rack_t *r,
                                       const uint8_t *act, uint32_t n_act)
{
    for (uint32_t k = 0; k < n_act; k++)
        for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
            uint8_t d = r->ch[act[k]].dest[o];
            if (DEST_IS_FX(d) && DEST_FX_IDX(d) <= act[k])
                return 1;               /* backward, or pointing at itself */
        }
    return 0;
}

/* One channel, n stereo frames, IN PLACE. `w0` is the delay cursor at the
 * first frame; only the chorus reads it. */
static inline void fx_chan_block(fx_chan_t *c, uint32_t w0,
                                 int32_t *buf, uint32_t n)
{
    const int32_t mix = (int32_t)c->mix;

    /* Anything a backward cable left behind lands on the first frame. In a
     * forward-only graph this is always zero; it is here so that switching a
     * cable from backward to forward cannot strand a sample in the
     * accumulator. */
    if (c->acc[0] | c->acc[1]) {
        buf[0] = fx_clamp(buf[0] + c->acc[0]);
        buf[1] = fx_clamp(buf[1] + c->acc[1]);
        c->acc[0] = c->acc[1] = 0;
    }

    if (c->type == FX_NONE) return;     /* a wire: wet IS dry */

    /* The dry/wet blend is the same three lines in every loop below. Kept as
     * a macro rather than a call so the state stays in registers, which is
     * the entire point of processing a block at a time. */
#define FX_BLK(...)                                                        \
    for (uint32_t i = 0; i < n; i++) {                                      \
        int32_t il = fx_clamp(buf[2 * i]), ir = fx_clamp(buf[2 * i + 1]);   \
        int32_t wl, wr;                                                     \
        __VA_ARGS__                                                         \
        if (mix >= 127) { buf[2 * i] = wl; buf[2 * i + 1] = wr; }           \
        else {                                                              \
            buf[2 * i]     = il + (((wl - il) * mix) >> 7);                 \
            buf[2 * i + 1] = ir + (((wr - ir) * mix) >> 7);                 \
        }                                                                   \
    }

    switch (c->type) {
    case FX_WIDTH: {
        const int32_t p1 = (int32_t)c->p1;
        FX_BLK({
            int32_t m = (il + ir) >> 1, sd = ((il - ir) >> 1);
            sd = (sd * p1) >> 6;
            wl = m + sd; wr = m - sd;
        })
        break;
    }
    case FX_FOLD: {
        const int32_t drive = Q12_ONE + (int32_t)c->p1 * 24;
        const int32_t bias  = ((int32_t)c->p2 - 64) * 64;
        FX_BLK({ wl = fx_fold1(il, drive, bias); wr = fx_fold1(ir, drive, bias); })
        break;
    }
    case FX_DRIVE: {
        const int32_t g    = Q12_ONE + ((int32_t)c->p1 * 3 * Q12_ONE) / 127;
        const int32_t bias = ((int32_t)c->p2 - 64) * 64;
        FX_BLK({ wl = fx_drive1(il, g, bias); wr = fx_drive1(ir, g, bias); })
        break;
    }
    /* No local copies of the accumulator and the held sample: the state is
     * four words and the loop is an add, a compare and two masks, so there
     * is nothing here for a register copy to save -- and sharing fx_crush1
     * with the per-sample path is worth more than the saving would be. */
    case FX_CRUSH:
        FX_BLK({ fx_crush1(c, il, ir, &wl, &wr); })
        break;
    /* Same argument as CRUSH, more strongly: the delay's state is a 32 KiB
     * buffer that cannot live in registers whatever this loop does, so
     * there is nothing to win by writing it twice. `w0 + i` is the cursor
     * at this frame, masked inside fx_delay1. */
    case FX_DELAY:
        FX_BLK({ fx_delay1(c, w0 + i, il, ir, &wl, &wr); })
        break;
    /* The reverb carries its own eight cursors, so unlike the delay and the
     * chorus it does not look at w0 at all. */
    case FX_VERB:
        FX_BLK({ fx_rv_half(c, il, ir, &wl, &wr); })
        break;
    case FX_LP: case FX_HP: {
        /* No longer hoists the filter state into locals. It did, for one
         * stage; with three per side and a slope to branch on, hoisting
         * means copying six structs in and out and duplicating the cascade
         * -- a second implementation of the thing the agreement test
         * exists to catch. The shared fx_lphp1 is the trade. */
        const int lp = (c->type == FX_LP);
        FX_BLK({
            wl = fx_lphp1(c, 0, il, lp);
            wr = fx_lphp1(c, 1, ir, lp);
        })
        break;
    }
    case FX_CHORUS: {
        const uint32_t inc   = 4870u + (uint32_t)c->p1 * 575u;
        const int32_t  depth = (int32_t)c->p2;
        uint32_t phase = c->phase;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t w = (w0 + i) & FM1_FX_CMASK;
            int32_t il = fx_clamp(buf[2 * i]), ir = fx_clamp(buf[2 * i + 1]);
            int32_t wl = il, wr = ir;
            phase += inc;
            for (int sd = 0; sd < 2; sd++) {
                uint32_t ph  = phase + (sd ? 0x40000000u : 0u);
                uint32_t p16 = ph >> 16;
                int32_t  tri = (int32_t)(p16 < 32768u ? p16 : 65535u - p16);
                int32_t  d_q8 = (180 << 8) + ((tri * depth * 3) >> 8);
                uint32_t di = (uint32_t)(d_q8 >> 8), df = (uint32_t)(d_q8 & 0xFF);
                uint32_t base = sd ? FM1_FX_CSIDE : 0u;
                uint32_t r0, r1;
                int32_t a, b, v;
                if (di > FM1_FX_CWIN - 2u) di = FM1_FX_CWIN - 2u;
                r0 = (w - di) & FM1_FX_CMASK;
                r1 = (r0 - 1u) & FM1_FX_CMASK;
                a = fx_line_get(c->line.s16[base + r0]);
                b = fx_line_get(c->line.s16[base + r1]);
                v = a + (((b - a) * (int32_t)df) >> 8);
                if (sd) wr = v; else wl = v;
            }
            c->line.s16[w] = fx_line_pack(il);  /* the DRY input, as the per-sample path */
            c->line.s16[FM1_FX_CSIDE + w] = fx_line_pack(ir);
            if (mix >= 127) { buf[2 * i] = wl; buf[2 * i + 1] = wr; }
            else {
                buf[2 * i]     = il + (((wl - il) * mix) >> 7);
                buf[2 * i + 1] = ir + (((wr - ir) * mix) >> 7);
            }
        }
        c->phase = phase;
        break;
    }
    default:
        break;
    }
#undef FX_BLK
}

static inline void fx_rack_sample(fx_rack_t *r, uint32_t w,
                                  const uint8_t *act, uint32_t n_act,
                                  int32_t *in_l, int32_t *in_r,
                                  int32_t *out_l, int32_t *out_r)
{
    for (uint32_t k = 0; k < n_act; k++) {
        uint32_t n = act[k];
        fx_chan_t *c = &r->ch[n];

        int32_t il = fx_clamp(in_l[n] + c->acc[0]);
        int32_t ir = fx_clamp(in_r[n] + c->acc[1]);
        in_l[n] = in_r[n] = 0;
        c->acc[0] = c->acc[1] = 0;

        int32_t ol, orr;
        fx_chan_tick(c, w, il, ir, &ol, &orr);
        for (uint32_t o = 0; o < FM1_NODE_OUTS; o++) {
            int32_t g = (int32_t)c->gain[o];
            if (c->dest[o] == DEST_OFF || g == 0) continue;
            fx_deposit(r, c->dest[o], n, in_l, in_r,
                       g >= 127 ? ol  : (ol  * g) >> 7,
                       g >= 127 ? orr : (orr * g) >> 7,
                       out_l, out_r);
        }
    }
}

/* Gather the plugged channels. Returns how many, and fills `act`. */
static inline uint32_t fx_rack_active(const fx_rack_t *r, uint8_t *act)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < FM1_FX_CHANS; i++) {
        uint32_t o;
        for (o = 0; o < FM1_NODE_OUTS; o++)
            if (r->ch[i].dest[o] != DEST_OFF) { act[n++] = (uint8_t)i; break; }
    }
    return n;
}

}  // namespace fm1

#endif /* FM1_RACK_H */
