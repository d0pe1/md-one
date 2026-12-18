/* SPDX-License-Identifier: GPL-3.0-only
 *
 * MD-One: a drone machine for the M-VAVE FM-1.
 *
 * Four always-on voices, each a Mutable Instruments Braids macro oscillator
 * through two multimode filters, an EQ and a drive, into a four-channel FX
 * patchbay and a mixer. The engine is in dsp/engine (MIT); the control
 * surface is ui.c; this file is the instrument -- what the keys do, what
 * survives a power cut, and how MIDI gets in.
 *
 * The panel is documented in docs/UX_DESIGN.md and carried by a printed
 * overlay; the stock silkscreen underneath says something else and is not a
 * constraint. ui.c holds the mapping.
 *
 *   keys        set the Subject voice's note and latch it on
 *   SHIFT+key   set the note WITHOUT unmuting -- audition routing silently
 *   SELECT      the Subject: voice, FX channel or EQ band, per page
 *   ALGORITHM   the page's enum; SHIFT jumps whole shape categories
 *   KNOB1..4    the page's four parameters
 *   OCT- OCT+   the Subject voice's octave, in every menu
 *   MUTE        mute/unmute the Subject voice; SHIFT solos it
 *   HIT         strike every voice; SHIFT strikes the Subject only
 *   SHIFT+PATCH write the patch now
 *   MASTER      the volume (platform.c)
 *
 *   USB-MIDI    channels 1-4 are the voices, channel 16 is global
 *               (docs/MIDI_SPEC.md)
 *   USB audio   the FM-1 is a stereo input: record it straight into a DAW
 *
 * A note-off stops a voice only if its envelope asks to be stopped. ENV MODE
 * DRONE -- the default -- ignores key release entirely, because this is a
 * drone machine and a note is a decision to sound, not a gesture held down.
 * ANALOG and DIGITAL give the key back, which is the only way RELEASE is
 * reachable without reaching for MUTE.
 *
 * Built on Dinghy by zvenson, whose platform is Felucca's (Leo Kuroshita,
 * Hugelton Instruments) as SLOOP carries it. Rules of the road: integers
 * only, no float, no 64-bit division (docs/RULES.md).
 */
#include "platform.c"

#include "fm1_drone_c.h"
/* The held-key list, from dsp/ so that `make test` covers it rather than
 * only the emulator. Header-only, integer-only, MIT: the GPL side is a
 * caller and never a dependency. */
#include "../../../dsp/engine/fm1_notestack.h"
#include "../../../dsp/engine/fm1_transport.h"

/* ---- the sound (the audio ISR: short, no flash, no screen) */

/* What the render actually costs, measured on the device rather than in an
 * emulator that counts instructions and calls them cycles.
 *
 * Every performance claim in this repository comes from that instruction
 * count, including the argument that flash stalls can only reach half the
 * engine. fm1_ticks() is a free-running 24 MHz counter -- a tenth of the CPU
 * clock -- so this is the number that settles it.
 *
 * Both are volatile and written only here, read only from the main loop. No
 * lock: a torn read of a 32-bit word on this chip is not a thing, and a
 * display that is one block stale does not matter. */
static volatile uint32_t load_ticks;    /* the last block */
static volatile uint32_t load_peak;     /* the worst since it was cleared */
static volatile uint32_t load_frames;   /* how many frames that block was */

/* The two the SCREEN does not need and a MEASUREMENT does.
 *
 * PEAK_FRAMES is the frame count of the block that set the peak, not of the
 * last block. The screen divides the peak by the last block's frame count
 * because on this build those are always the same number -- HALF_FRAMES is a
 * constant 256 (platform.c) -- but a percentage that is only right because a
 * constant happens to be constant is a percentage that goes wrong silently
 * the day somebody makes the buffer adaptive. The host divides by this one.
 *
 * BLOCKS is how many blocks have been rendered since the last clear, which
 * is the WINDOW the peak was taken over. A peak read one block after a reset
 * and a peak read after ten seconds of playing are different claims, and
 * without this they print identically. */
static volatile uint32_t load_peak_frames;
static volatile uint32_t load_blocks;

/* --- and what the SCREEN costs the player --------------------------------
 *
 * The same argument, pointed at the other half of the instrument. The audio
 * ISR's cost is measured; the UI's was not, and "the envelope page slews my
 * MIDI" is a complaint about a number nobody had.
 *
 * GAP is the one that matters: the longest interval between two drains of
 * the MIDI in-queue. usb_poll runs from the 10 kHz timer ISR, so the queue
 * keeps FILLING while the screen paints -- nothing is lost until it is 64
 * deep -- but midi_service is what hands a note to the engine, and it only
 * runs from the main loop and from ui_pump. A note that arrives inside the
 * gap is applied at the END of it, which is exactly the lateness being
 * reported.
 *
 * PAINT is the worst single repaint, so the gap can be attributed. Both in
 * 24 MHz ticks; ui.c prints them in milliseconds on the BENCH page, and
 * SHIFT+GLO clears them with the CPU peak.
 *
 * Written from the main loop and from ui_pump, which is the main loop
 * re-entered -- never from an ISR, so no lock and no volatile is owed. */
static uint32_t midi_gap_peak;          /* worst ticks between two drains */
static uint32_t midi_gap_t0;            /* when the last drain happened */
static uint32_t paint_peak;             /* worst ticks in one repaint */

/* THE DRAIN SIDE, against usb.c's fill side. GAP says how long events waited;
 * these say whether the drain can keep up with them at all, which is a
 * different question and the one actually reported.
 *
 *   midi_proc      events handed to the engine since the clear. Against
 *                  midi_rx_cnt it closes the books: equal means every event
 *                  that was accepted was also applied, and anything still
 *                  outstanding is just the ring's current depth.
 *   midi_svc_peak  the worst time ONE midi_service call took. This is the
 *                  cost of the work, separated from the waiting. A large gap
 *                  with a small service peak is a main loop busy elsewhere
 *                  (a repaint); a large service peak is events that are
 *                  individually expensive to apply, and no amount of calling
 *                  midi_service more often fixes that one.
 *   midi_burst_peak  the most events one call had to absorb. Divide the
 *                  service peak by it on the host for cost per event.
 *
 * Main loop and ui_pump only, like the two above: no lock is owed. */
static uint32_t midi_proc;              /* events applied since the clear */
static uint32_t midi_svc_peak;          /* worst ticks inside one drain */
static uint32_t midi_burst_peak;        /* most events one drain absorbed */

/* ZERO EVERY PEAK AND RESTART THE WINDOW.
 *
 * SHIFT+GLO presses this, the bench loader calls it after it has rebuilt the
 * patch, and FM-Bridge's TELEMETRY exposes it to a host. One function because
 * the list had already been copied to two places and a fourth counter added
 * to one of them is a counter that never gets cleared on the other path.
 *
 * midi_gap_t0 is moved to NOW as well, which the two open-coded copies did
 * not do. Without it the first gap measured after a clear starts at the last
 * drain BEFORE the clear, so it charges the new window for the old one's
 * tail -- including, when the clear arrived over the bridge, the cost of the
 * bridge frame that asked for it. That is precisely the figure a host is
 * about to quote, so it has to be honest. */
/* WHAT THE DELIVERY REPORT IS MADE OF, and it lives up here with the other
 * telemetry counters rather than beside the code that writes it, for one
 * reason: telemetry_clear is directly below, and a counter declared after it
 * is a counter the clear cannot reach. That is how a window stops measuring
 * one window.
 *
 * The rig asked for two numbers at 145 BPM: where a program change landed
 * relative to the bar line, and where the COMMIT landed -- the pair being
 * the point, since the second should hold still however much the first
 * moves. Both are kept in TICKS FROM A PULSE, because a pulse is 17.2 ms at
 * 145 BPM and the jitter being measured is smaller than a pulse. */
static uint32_t xport_pulse_t;      /* fm1_ticks() at the last pulse */

/* A RUNNING FRAME STAMP, for the tempo estimator and nothing else.
 *
 * Built by accumulating pulse-to-pulse TICK deltas rather than by scaling
 * fm1_ticks() directly: fm1_ticks_to_frames multiplies by 147 before it
 * divides, so an absolute tick count overflows the product long before the
 * counter itself wraps. A delta cannot, as long as it is bounded -- hence
 * the one-second guard at the call site, which also happens to be exactly
 * the "that was not a beat" case the transport wants told about. */
static uint32_t xport_frames;
static uint32_t pc_arrive_phase;    /* pulses into the bar when the PC landed */
static uint32_t pc_arrive_lag;      /* ticks past that pulse */
static uint32_t pc_commit_lag;      /* ticks from the firing pulse to applied */
static uint32_t pc_commits;         /* commits landed since the clear */
static uint8_t  pc_last;            /* the program last asked for */

static void telemetry_clear(void)
{
    load_peak = 0;
    load_peak_frames = 0;
    load_blocks = 0;
    midi_gap_peak = 0;
    midi_gap_t0 = fm1_ticks();
    paint_peak = 0;
    /* The input path's books, both ends, so a window measures one window.
     * midi_rx_cnt and friends are written by the USB poll in the 10 kHz ISR
     * and zeroed here from the main loop: a clear can lose a single count,
     * which is the right price for not locking the per-event path. */
    midi_rx_cnt = 0;
    midi_drop_cnt = 0;
    midi_hw = 0;
    usb.rx_held = 0;
    midi_proc = 0;
    midi_svc_peak = 0;
    midi_burst_peak = 0;
    /* The program change path's count, so "commits in this window" means
     * what it says. The three LAG figures are deliberately NOT cleared: they
     * describe the most recent program change, not a window, and zeroing
     * them would replace the last real measurement with a reading that looks
     * like a commit that happened instantly. */
    pc_commits = 0;
    /* And the schedule counters, which platform.c owns because an interrupt
     * handler in that file is what writes them. Called from HERE and not only
     * from the bridge's clear, so that the GLO/BENCH clear on the instrument
     * and the host's --clear start the same window. A counter that only half
     * the clears reach is a counter that reads stale on the one day somebody
     * uses the other one. */
    platform_tele_clear();
}

static void app_audio(int32_t *out, uint32_t n)
{
    uint32_t t0 = fm1_ticks(), dt;

    fm1_drone_render_add(out, n);

    dt = fm1_ticks() - t0;
    load_ticks = dt;
    load_frames = n;
    load_blocks++;
    /* Peak, not average. An engine that fits on average and overruns one
     * block in fifty is an engine that clicks once a second, and an average
     * is exactly the statistic that hides it. */
    if (dt > load_peak) { load_peak = dt; load_peak_frames = n; }
}

/* ---- state (main loop) */

#define NV FD_VOICES

#define SOLO_NONE 0xFFu
#define KEY0      53u                  /* key 0 = F3, as Dinghy */

/* THE VELOCITY OF A NOTE NOBODY PLAYED.
 *
 * The panel's keys are buttons with no force sensor, and the boot patch and
 * a patch load are not keypresses at all -- but every one of them calls
 * fm1_drone_note_on, and MD_SRC_VEL now reads what they pass. 100 because
 * that is what this instrument has always TRANSMITTED for a panel key
 * (midi_send, below), so the note it hears and the note it sends agree; and
 * because it is not 127 -- a patch load that came up at full velocity would
 * open a VEL-to-cutoff row wider than any note the player can reach, which
 * is exactly the "it boots brighter than I can play it" surprise. */
#define UI_VEL    100u

static struct {
    uint8_t note[NV];
    uint8_t on[NV];                    /* the user's mute state */
    uint8_t solo;                      /* voice index, or SOLO_NONE */
} st;

/* THE KEYS STILL UNDER YOUR FINGERS, one list per voice.
 *
 * st.note above is the note a voice is SOUNDING, and for a long time it was
 * also the only note a voice remembered -- which is why holding C, playing E
 * and releasing E left silence with C still held. The list is what a
 * monophonic voice needs and never had; st.note is now derived from it by
 * the PRIORITY setting rather than being the whole of the instrument's
 * memory. See dsp/engine/fm1_notestack.h, where the logic lives so that
 * `make test` can reach it. */
static fm1_nstack_t nstk[NV];

/* LAST / LOW / HIGH, clamped. A rig setting rather than a per-voice one:
 * note priority is a property of how a person plays. */
static uint8_t note_prio(void)
{
    uint8_t p = fm1_drone_get_global((fm1_gidx_t)FD_G_NOTE_PRIO);
    return p <= FD_NP_HIGH ? p : (uint8_t)FD_NP_LAST;
}

/* What the HOME page needs from the instrument that is not a parameter.
 *
 * Functions rather than a shared struct, so ui.c cannot reach in and WRITE:
 * everything here is a readout, and the gates are only ever changed on the
 * one path that then calls apply_gates().
 *
 * `ui_voice_on` is the user's MUTE state, not whether the voice is making a
 * sound. A voice unmuted with its envelope at rest is silent and still
 * armed, and an overview has to tell those apart -- the meter beside it
 * answers the other half, which is why HOME draws both. */
static uint8_t ui_note_of(uint8_t v) { return v < NV ? st.note[v] : 0u; }
static uint8_t ui_voice_on(uint8_t v) { return v < NV ? st.on[v] : 0u; }
/* SOLO_NONE when nothing is soloed. Solo silences the other voices without
 * touching their mute flags, so a voice can read unmuted and be inaudible;
 * showing only the mute flag would make that look like a fault. */
static uint8_t ui_solo_voice(void) { return st.solo; }

/* Is there an edit the flash does not have yet? The header shows a dot for
 * it. Declared here and defined below, because the flag lives with the
 * saving logic and ui.c is included before any of it. */
static int ui_patch_dirty(void);

#include "ui.c"

/* --- the built-in load tests ---------------------------------------------
 *
 * A CPU figure only means something if the patch behind it is fixed. The
 * 92% that started the optimisation work came from a patch nobody can
 * rebuild exactly, and two builds cannot be compared by eye across two
 * different configurations. These are applied by the firmware to itself,
 * so a build is measured by turning ALGORITHM on the GLO/BENCH page and
 * reading one number off the screen.
 *
 * They overwrite the LIVE patch and never mark it dirty, so nothing here
 * can be written over the stored one: power-cycle and the real patch comes
 * back. That is why this needs no confirmation.
 *
 * BM_MAX is the configuration worth defending -- four voices with both
 * filters at 24 dB, both insert slots, all three EQ bands and drive, each
 * into its own effect channel, with a reverb among them. It is heavier
 * than anything reached by accident.
 *
 * Below the include because the BM_* names live in fm1_pages.h, which
 * arrives with ui.c; ui.c declares these two itself.
 */
static uint8_t bench_level;

uint8_t drone_bench_level(void) { return bench_level; }

/* --- what speed is this chip actually running at? ------------------------
 *
 * SETTLED, 2026-12-01: 360 MHz. hal/fm1_clk.h reads PLL2 and the BENCH page
 * prints it beside these two figures as `268/360M`. This firmware still sets
 * no PLL -- it inherits the boot loader's 360, which is above JieLi's rated
 * 320 and is what every FM-1 in the field runs.
 *
 * THESE TWO LOOPS ARE WORTH MORE NOW THAN THEY WERE, not less. A timed loop
 * only ever measures the PRODUCT `CPI x f_core`; while the clock was a
 * guess the pair was degenerate and could be read either way -- which is
 * precisely how hal/fm1_clk.h came to argue "199 MIPS at ~1.2 cycles an
 * instruction, therefore 240 MHz", deriving a clock from an assumption
 * about the one quantity nobody had measured. With f_core read from a
 * register these numbers yield CPI instead of depending on it: ~204 MIPS on
 * the ALU loop at 360 MHz is 1.77 cycles an instruction, ~86 on the mixed
 * loop is 4.2.
 *
 * TIMER4 is the one clock we can trust: free-running from the 24 MHz
 * CRYSTAL (fm1_time.h), not divided from the core. So time a loop of known
 * length against it and the core's rate falls out.
 *
 * BENCH_IPI is the instruction count of one iteration, TAKEN FROM THE
 * DISASSEMBLY and not from reading the C -- I guessed four and it is
 * three. Re-count it if the compiler or the flags change:
 *
 *     [r3+0] += r0        the volatile sink, a read-modify-write
 *     r0 += 1
 *     if (r0 != r4) goto -10
 *
 * The answer is MIPS, not MHz, and the loop is deliberately a MIX -- two
 * ALU operations and one memory round trip. A pure-register loop would
 * report the core's peak rate, which no real code ever sees; this is
 * closer to what the engine actually experiences. At the measured 360 MHz
 * its ~86 MIPS is 4.2 cycles an instruction -- a read-modify-write plus an
 * unpredicted taken branch, which is ordinary -- against the ALU loop's
 * 1.77. The two together are what a DSP block's real cost sits between.
 */
#define BENCH_ITERS 200000u
#define BENCH_IPI   3u          /* counted in the disassembly, see above */

/* The UNROLLED counterpart, and the reason there are two of these.
 *
 * The mixed loop above measures ~86 MIPS on the device, and that single
 * number could not say WHY while the clock was unknown: a slow core and a
 * fast one paying for memory look identical from one timed loop.
 *
 * Eight dependent register adds between branches amortise the branch and
 * touch no memory, so this one approaches the core's retire rate, and the
 * pair separates the stalls from the clock. It answered: ~204 against ~86
 * is a factor of 2.4, so the first loop was paying for memory and branches
 * and the core was never slow. The register read in hal/fm1_clk.h has
 * since confirmed it from the other direction -- 360 MHz -- which turns
 * these two figures from a question about the clock into an answer about
 * CPI: 1.77 on the ALU loop, 4.2 on the mixed one.
 *
 * The adds are a dependency CHAIN on purpose -- a += b; b += c; ... -- so
 * the compiler cannot reorder them into something shorter, and the result
 * is sunk into a volatile so the whole thing cannot be folded away.
 */
#define BENCH_UITERS 100000u
/* NINE, counted in the disassembly: eight adds and a FUSED decrement-and-
 * branch (`if (--r6 != 0) goto -20`). Reading the C says ten -- eight adds,
 * an increment and a test -- and that is the second time in this function
 * that counting the source would have been wrong, in the same direction.
 * Re-count after any compiler or flag change. */
#define BENCH_UIPI   9u

/* AND THE SAME CHAIN IN FLOAT, because the chip has an FPU after all.
 *
 * The no-float rule in RULES.md and the "[verified here] FPU none" in
 * HARDWARE_ARCHITECTURE.md both rest on one observation -- a float fails to
 * link with __addsf3 undefined -- and that observation cannot tell a MISSING
 * FPU from a SWITCHED-OFF one. It is switched off: -mcpu=r3 -mfprev1 emits
 * `r0 = r0 + r1 (f)`, one instruction, divide included.
 *
 * THAT BUYS A LINK, NOT A SPEED, and this loop is the difference. One
 * instruction is not one cycle; an FPU that takes twenty cycles an operation
 * is slower than the integer code it would replace, and nobody has asked
 * this one. So: the same eight-deep dependency chain as the integer loop
 * above, same iteration count, same timing against the crystal -- the two
 * figures are directly comparable and their ratio IS the answer.
 *
 * THE CHAIN AVERAGES RATHER THAN ACCUMULATES. `a += b` eight times a pass
 * for 100,000 passes reaches +inf long before the end, and inf arithmetic on
 * an undocumented FPU may not cost what normal arithmetic costs -- the
 * measurement would then be of a case no DSP code ever runs. `(a + b) * 0.5`
 * converges on the mean instead: every operand stays near 1.0, normal,
 * never denormal, never infinite, for as long as the loop runs.
 *
 * Two operations per statement, four statements, so EIGHT float ops a pass
 * against the integer loop's eight adds. Re-count BENCH_FIPI in the
 * disassembly after any compiler or flag change -- reading the C has given
 * the wrong number twice in this function already. */
#define BENCH_FITERS 100000u
#define BENCH_FIPI   9u         /* 8 float ops + the fused decrement-and-branch */

static uint32_t bench_mips_x10;
static uint32_t bench_peak_x10;
static uint32_t bench_fpu_x10;

uint32_t drone_bench_mips_x10(void) { return bench_mips_x10; }
uint32_t drone_bench_peak_x10(void) { return bench_peak_x10; }
uint32_t drone_bench_fpu_x10(void) { return bench_fpu_x10; }

void drone_bench_measure_mips(void)
{
    static volatile uint32_t sink;
    uint32_t t0, dt, i;

    sink = 0;
    t0 = fm1_ticks();
    for (i = 0; i < BENCH_ITERS; i++) sink += i;
    dt = fm1_ticks() - t0;
    /* instructions / microseconds, in tenths. Ticks are 24 MHz, so
     * microseconds = dt / 24 and MIPS*10 = insns * 240 / dt. Scaled by
     * 100 first so the constant stays inside u32. */
    bench_mips_x10 = dt ? (BENCH_ITERS / 100u) * BENCH_IPI * 24000u / dt : 0u;

    {
        uint32_t a = 1u, b = 2u, c = 3u, d = 4u;
        t0 = fm1_ticks();
        for (i = 0; i < BENCH_UITERS; i++) {
            a += b; b += c; c += d; d += a;
            a += b; b += c; c += d; d += a;
        }
        dt = fm1_ticks() - t0;
        sink = a + b + c + d;
        bench_peak_x10 = dt ? (BENCH_UITERS / 100u) * BENCH_UIPI * 24000u / dt
                            : 0u;
    }

    {
        static volatile float fsink;
        float a = 1.0f, b = 1.25f, c = 0.75f, d = 1.5f;
        t0 = fm1_ticks();
        for (i = 0; i < BENCH_FITERS; i++) {
            a = (a + b) * 0.5f;
            b = (b + c) * 0.5f;
            c = (c + d) * 0.5f;
            d = (d + a) * 0.5f;
        }
        dt = fm1_ticks() - t0;
        fsink = a + b + c + d;
        (void)fsink;
        bench_fpu_x10 = dt ? (BENCH_FITERS / 100u) * BENCH_FIPI * 24000u / dt
                           : 0u;
    }
}

void drone_bench_apply(uint8_t lvl)
{
    /* One reverb type now; the room is a parameter. The bench still
     * loads a reverb, a delay, a chorus and a filter. */
    static const uint8_t kFx[4] = { FD_FX_VERB, FD_FX_DELAY,
                                    FD_FX_CHORUS, FD_FX_LP };
    uint8_t v, f, voices, chain, fx;

    if (lvl >= BM_NLEVELS) lvl = 0;
    bench_level = lvl;
    if (lvl == BM_OFF) return;

    voices = (lvl == BM_ONE) ? 1u : (uint8_t)NV;
    chain  = (uint8_t)(lvl >= BM_CHAIN);
    fx     = (uint8_t)(lvl >= BM_MAX);

    for (f = 0; f < 4; f++) {
        /* uint16_t: a global INDEX, never a byte. The patchbay happens to
         * sit low enough to survive a narrowing cast, which is exactly how
         * one of these goes unnoticed until the table grows past it. */
        fm1_drone_set_global((uint16_t)FD_G_FX(f, FD_G_FX_TYPE),
                             fx ? kFx[f] : (uint8_t)FD_FX_NONE);
        fm1_drone_set_global((uint16_t)FD_G_FX(f, FD_G_FX_DEST),
                             fx ? (uint8_t)FD_DEST_OUT : (uint8_t)0);
    }

    for (v = 0; v < NV; v++) {
        uint8_t on = (uint8_t)(v < voices);
        fm1_drone_set_param(v, FD_P_LEVEL, on ? 100u : 0u);
        fm1_drone_set_param(v, FD_P_DEST,
                            !on ? 0u : (fx ? (uint8_t)(FD_DEST_FX1 + v)
                                           : (uint8_t)FD_DEST_OUT));
        st.on[v] = on;
        if (!on) { fm1_drone_set_gate(v, 0); continue; }

        /* SUSTAIN, BECAUSE A BENCHMARK MUST NOT INHERIT ONE.
         *
         * This was the one parameter the bench left to the live patch, and
         * RenderVoiceRange skips a voice outright at fm1_env_idle(). So a
         * patch sustaining at zero -- which is an ordinary plucked sound,
         * not a pathological one -- left BENCH printing three voices while
         * measuring two, and the difference showed up as a 30-point cost
         * for "note arrival" that was really the third voice waking up.
         *
         * 127 is the engine's own default, so this sets the bench to what
         * an untouched instrument would do rather than to a figure chosen
         * to look good. */
        fm1_drone_set_param(v, FD_P_SUSTAIN, 127u);

        /* TRIPLE SAW -- index 9, and the index matters twice over.
         *
         * It is three oscillators, so it is a fair worst case, and it is
         * the shape every cycle figure in docs/ was measured with, so a
         * BENCH reading can be held against the emulator's numbers.
         *
         * This said 2, which is SAW SQUARE: two oscillators, cheaper, and
         * the comment here claimed it was a triple. The benchmark was
         * therefore under-reporting the thing it exists to report -- the
         * device read 92% where the emulator predicted 109% for a LIGHTER
         * configuration, and that gap is what gave it away. Naming a shape
         * by number without opening FM1_SHAPE_NAME is how that happens. */
        fm1_drone_set_param(v, FD_P_SHAPE,  9u);
        fm1_drone_set_param(v, FD_P_DETUNE, (uint8_t)(60u + v * 3u));
        fm1_drone_set_param(v, FD_P_ENV_MODE, (uint8_t)FD_ENV_M_DRONE);

        fm1_drone_set_param(v, FD_P_F1_TYPE, chain ? 1u : 0u);
        fm1_drone_set_param(v, FD_P_F2_TYPE, chain ? 1u : 0u);
        fm1_drone_set_param(v, FD_P_F1_POLE, chain ? 2u : 0u);
        fm1_drone_set_param(v, FD_P_F2_POLE, chain ? 2u : 0u);
        fm1_drone_set_param(v, (uint8_t)FD_P_SL(0, FD_P_SL_TYPE), chain ? 1u : 0u);
        fm1_drone_set_param(v, (uint8_t)FD_P_SL(1, FD_P_SL_TYPE), chain ? 2u : 0u);
        fm1_drone_set_param(v, FD_P_DRIVE, chain ? 80u : 0u);
        { uint8_t b;
          for (b = 0; b < 3; b++)
              fm1_drone_set_param(v, (uint8_t)FD_P_EQ(b, FD_P_EQ_GAIN),
                                  chain ? 90u : 64u); }

        st.note[v] = (uint8_t)(36 + v * 5);
        /* NOT A PLAYED NOTE, so there is no velocity to carry: this builds a
         * patch. UI_VEL -- the same 100 the panel's own keys play and
         * transmit -- so a VEL row behaves identically whether the note came
         * from this button or from a key, and a patch never comes up
         * accented. */
        fm1_drone_note_on(v, st.note[v], UI_VEL);
        fm1_drone_set_gate(v, 1);
    }
    /* The old peak describes the old patch, and the old screen figures the
     * old page. */
    telemetry_clear();
}

/* A voice sounds if it is unmuted and nothing else is soloed. Applied with
 * SetGate so mute and solo never re-strike -- un-soloing a bowed voice should
 * bring it back as it was, not re-bow it. */
/* Does this voice hand a key release back to the player?
 *
 * DRONE says no, which is the instrument's own idea of itself: "a note is a
 * decision to sound, not a gesture held down". That is why RELEASE appeared
 * dead for so long -- it was measured correct (0.01 s, 0.45 s and 32.11 s at
 * 0, 64 and 127) and simply unreachable, because MUTE was the only gesture
 * in the whole instrument that closed a gate.
 *
 * ANALOG and DIGITAL give the key back. Per voice, not global: a bed that
 * latches underneath a part you play on top is the obvious patch, and it
 * needs both behaviours at once. */
static int voice_releases(uint8_t v)
{
    return v < NV && fm1_drone_get_param(v, FD_P_ENV_MODE) != FD_ENV_M_DRONE;
}

/* `when` is the tick the gesture arrived at, or 0 for "now".
 *
 * It matters because this is on the note path: a key press reaches the
 * engine as note_on + apply_gates, and the two halves must be dated the
 * same or the gate lands at a different sample from the note that raised
 * it. Everything that is not a played note -- a mute, a solo, a patch load
 * -- passes 0 and is stamped at the call, which is when it happened. */
static void apply_gates_at(uint32_t when)
{
    uint8_t v;
    for (v = 0; v < NV; v++) {
        uint8_t audible = st.on[v] && (st.solo == SOLO_NONE || st.solo == v);
        fm1_drone_set_gate_at(v, audible, when);
    }
}

static void apply_gates(void) { apply_gates_at(0); }

/* --- WHICH VOICES ANSWER A MIDI CHANNEL ----------------------------------
 *
 * Before the channel map, a voice's channel WAS its index: the dispatch
 * tested `ch < NV`, so voice 1 answered channel 1, voices 4-16 answered
 * nothing, and two devices could not share a voice or one device two.
 *
 * A bitmask rather than a voice number, because the answer is genuinely a
 * SET: three voices may sit on one channel, and under UNISON all three take
 * the note. Returning a single index would have forced the caller to loop
 * anyway and would have made UNISON impossible to express.
 *
 * 0 is OFF, 1..16 are the channels, 17 is OMNI. `ch` is the wire's 0-based
 * nibble, so the comparison is against the setting minus one.
 */
static uint8_t voices_on_channel(uint8_t ch)
{
    uint8_t m = 0, v;
    for (v = 0; v < NV; v++) {
        uint8_t s = fm1_drone_get_global((fm1_gidx_t)(FD_G_V1_CH + v));
        if (s == FD_MIDICH_OFF) continue;
        if (s == FD_MIDICH_OMNI || (uint8_t)(s - 1u) == ch)
            m |= (uint8_t)(1u << v);
    }
    return m;
}

/* WHICH OF THEM ACTUALLY TAKE THIS NOTE.
 *
 * UNISON hands the note to every matching voice. With each voice at its own
 * OCTAVE and DETUNE -- and each one internally a TRIPLE shape whose TIMBRE
 * is a table of semitone intervals -- one key is a stacked chord. That is
 * the default and it is what a drone machine wants.
 *
 * CYCLE and RANDOM hand it to exactly one, which turns the instrument into
 * a three-note polyphonic synth on a single channel.
 *
 * THE ROTATION IS PER CHANNEL AND NOT GLOBAL. One counter shared by every
 * channel would make a note on channel 1 advance the rotation for channel
 * 2, so a two-device rig would hear its voices wander between parts for
 * reasons happening somewhere else entirely.
 *
 * A VOICE THAT IS ALREADY HOLDING THIS NOTE WINS, under every mode. Playing
 * the same key twice should retrigger the voice that has it rather than
 * light a second one and leave the first droning -- which matters here more
 * than on a normal synth, because these notes are LATCHED and the orphan
 * would never release.
 */
static uint8_t cycle_next[16];
static uint32_t pick_rng = 0x1234567u;

static uint8_t pick_voices(uint8_t ch, uint8_t note)
{
    uint8_t m = voices_on_channel(ch), mode, v, n = 0, k;

    if (!m) return 0;
    mode = fm1_drone_get_global((uint16_t)FD_G_VOICE_MODE);
    if (mode == FD_VM_UNISON) return m;

    /* A VOICE ALREADY HOLDING THIS NOTE TAKES IT BACK. Playing the same key
     * twice should retrigger that voice, not light a second one and leave
     * the first sounding -- and here the orphan would never release,
     * because these notes are LATCHED. */
    for (v = 0; v < NV; v++)
        if ((m & (uint8_t)(1u << v)) && st.on[v] && st.note[v] == note)
            return (uint8_t)(1u << v);

    /* Then a free one, in rotation, before stealing. */
    for (v = 0; v < NV; v++) if (m & (uint8_t)(1u << v)) n++;

    if (mode == FD_VM_RANDOM) {
        /* A local xorshift rather than stmlib's: that one is per CORE and
         * is stepped by the digital Braids shapes inside the audio ISR, so
         * drawing from it here would make a render depend on how many notes
         * had been played -- and take the golden-hash tests with it. */
        pick_rng ^= pick_rng << 13;
        pick_rng ^= pick_rng >> 17;
        pick_rng ^= pick_rng << 5;
        k = (uint8_t)((pick_rng >> 16) % n);
    } else {
        k = (uint8_t)(cycle_next[ch & 15u] % n);
        cycle_next[ch & 15u] = (uint8_t)((k + 1u) % n);
    }

    for (v = 0; v < NV; v++) {
        if (!(m & (uint8_t)(1u << v))) continue;
        if (k == 0) return (uint8_t)(1u << v);
        k--;
    }
    return m;                                   /* unreachable */
}

/* What survives a power-off: the whole patch.
 *
 * The globals are in here now. Without them the FX patchbay -- which is where
 * much of a patch's character lives -- came back empty after a power cycle
 * while every voice parameter survived, which would read as a bug long before
 * anyone thought to blame the save format.
 *
 * 1 + 3 + 3 + 3 x 60 + 255 + 3 x 60 = 622 bytes. SETTINGS_MAX is 2048 and
 * the sector's hard ceiling is 4084, so there is room for this to keep
 * growing and for more than one patch later. One sector is still one patch
 * (docs/UX_DESIGN.md section 10.4).
 *
 * The matrix is a third of that 622 on its own -- a hundred and twenty-eight
 * of the global bytes -- and it is saved in full, including the thirty-one
 * empty slots a typical patch leaves. Compressing it would save about a
 * hundred bytes of a budget with fourteen hundred spare, at the cost of a
 * format that cannot be read with a struct overlay. */
typedef struct {
    uint8_t magic;
    uint8_t note[NV];
    uint8_t on[NV];
    uint8_t p[NV][FD_NPARAM];
    uint8_t g[FD_NGPARAM];
    /* The fractional part of every voice target, 0..255.
     *
     * Fine editing (SHIFT + knob) moves a parameter by 1/256 of a coarse
     * step, and `p` above is the coarse byte -- so without this a fine edit
     * lives until the next power cycle and then silently vanishes. That is
     * the same class of quiet loss PATCH_MAGIC exists to prevent, so it is
     * saved rather than documented away.
     *
     * Stored for ALL parameters, not only the two that can hold a fraction
     * today, so that widening Drone::HasFine later costs no format change.
     * 280 bytes against a 2 KiB staging buffer. */
    uint8_t fine[NV][FD_NPARAM];
} patch_t;

/* Bumped from 0xD1 when the globals were added and the per-voice octave moved
 * into P_OCTAVE, and again at 0xD3 when the four LFOs added 16 globals. An
 * old patch has a different layout, and loading it would scatter its bytes
 * across the wrong parameters. */
/* Bumped when a stored byte changes MEANING, not only when the layout moves.
 * D7 -> D8: P_DETUNE went from 0..127 of raw pitch offset to 0..100 cents, so
 * a D7 patch's detune byte is both out of range and differently scaled. A
 * stale patch that still loads is worse than one that is ignored. */
/* D8 -> D9: the patch carries the fine fraction of every voice target now.
 * A D8 patch has no `fine` block, so loading one would read whatever follows
 * it in the sector as sub-step offsets -- a patch that comes back very
 * slightly out of tune, which is worse than one that is ignored. */
/* D9 -> DA: the slots' P2 is bipolar about 64 for the comb (negative
 * feedback) and its default moved from 0 to 64. A D9 patch's P2 byte means
 * something else now -- 0 was "no feedback" and is now "full inverted" --
 * and a stale patch that still loads is worse than one that is ignored. */
/* DA -> DB: SINE went in at the FRONT of the LFO wave list, so every stored
 * wave byte now names the shape above the one it meant. */
/* DB -> DC: FOUR VOICES BECAME THREE. Every per-voice array in patch_t is
 * one element shorter, so a DB patch's bytes land a whole voice out of
 * step from the second voice onwards -- the loudest possible version of
 * the failure this byte exists to prevent. The envelope and LFO trigger
 * lists lost V4 with it, so a stored trigger of 4 now means nothing. */
/* DC -> DD: THE MODULATION MATRIX WENT GLOBAL. The eighteen per-voice
 * modulation bytes are gone, so everything above them in the voice block
 * shifted down by eighteen -- the two filter slopes, both insert slots and
 * the envelope mode. And the global block grew by a hundred and twenty-eight
 * at its tail. A DC patch loaded into this layout would put a slot TYPE
 * where a modulation depth was: an instrument that comes back as a different
 * instrument, which is the loudest version of what this byte prevents. */
/* E0 -> E1: FX_DRIVE was inserted beside FX_FOLD, so every effect type
 * above it renumbered -- WIDTH, LOWPASS, HIGHPASS, CRUSH, DELAY, REVERB. */
/* DF -> E0: the FX channels carry SIXTEEN slots (stride 25) and HALL,
 * PLATE and SHIMMER stopped being types -- one REVERB with a ROOM slot, so
 * every effect type above DELAY renumbered too. */
/* DE -> DF: the FX channels grew to SEVEN parameters (P1..P7, stride 17)
 * when the EFFECT page gained a second bank of knobs. Every global from 71
 * upward moved again. */
/* DD -> DE: THE FX CHANNELS GREW TWO PARAMETERS. G_FX_STRIDE went 12 -> 14
 * (P3, appended after the cable block, and P4 beside it), which renumbers
 * the LFOs, the modulation envelopes, the mix buses and the whole matrix --
 * every global from 59 upward. A DD patch loaded here would put an LFO rate
 * where a cable gain was. */
/* E5 -> E6: TWO CHANGES, EITHER OF WHICH WOULD NEED THIS.
 *
 * The patch GREW. G_GAIN is appended, so g[] goes 307 -> 308 and
 * sizeof(patch_t) changes outright -- the FM-Bridge's size check rejects an
 * E5 image on arrival rather than misreading it.
 *
 * And the delay's slot 5 changed meaning. It was MODE, three positions, and
 * is now a continuous SPREAD. Knob 0 and knob 64 are exact by construction
 * -- a patch set to SINGLE or PING-PONG sounds the same -- but everything
 * between is reinterpreted, and a patch saved at 127 goes from DUAL's 2T/3
 * triplet to T/4. The old DUAL ratio now lives at knob 43. */
/* E4 -> E5: THE 24 dB CASCADE IS TUNED AND DAMPED CORRECTLY NOW, so three
 * stored bytes land somewhere else than they used to. The cascade's real
 * corner sat 3.8 semitones below the stated one -- switching SLOPE moved the
 * filter by a third of an octave -- and its resonant peak overshot the 12 dB
 * slope's by 6 dB. Both are fixed against docs/dsp/FILTER.md, so at SLOPE 24
 * a stored CUT now corners a third of an octave higher and a stored RES is
 * about 6 dB quieter near the top. F_BP changed too: its gain used to BE the
 * resonance, a 35 dB swing, and is now normalised. Ranges and encoding are
 * untouched; only the frequency and the level a byte asks for have moved. */
/* E3 -> E4: EVERY CUTOFF MOVED UP EIGHT SEMITONES. The TPT tuning table is
 * indexed by knob position and now tunes position p to note p + 8, so that a
 * fully open lowpass reaches 19.9 kHz instead of 12.5 and can actually get
 * out of the way. Both voice cutoffs, the three EQ band frequencies and the
 * rack's filters are tuned through that table, so an E3 patch would load
 * with ten controls sitting a minor sixth above where they were set. */
/* E2 -> E3: THE CURVE KNOBS BECAME BIPOLAR. 64 is the straight line now, so
 * 0 means fully LOGARITHMIC where it used to mean linear. Ten controls moved
 * under the player's hands -- two on the VCA envelope and two on each of the
 * four modulation envelopes -- and an E2 patch with a curve dialled down to
 * taste would load with that segment bent hard the other way. The layout did
 * not move again, so again nothing but the magic would have caught it. */
/* E1 -> E2: TWO FX SLOTS CHANGED MEANING without the layout moving. Slot 7
 * became the reverb's PREDELAY and slot 8 its ATTACK, and slot 5 became the
 * delay's MODE. An E1 patch has 64 sitting in all three -- the old "unused"
 * default -- so loading one here would give every reverb a third of a second
 * of pre-delay and a soft attack it was never dialled with. The stride is
 * unchanged, so nothing would have caught this: the patch would load
 * cleanly and just sound wrong, which is the quiet loss this magic exists
 * to prevent. */
/* E7 -> E8: THE LFOs GREW A NINTH CONTROL, AND THE STRIDE MOVED WITH IT.
 *
 * G_LFO_STRIDE went 8 -> 9 for SLEW, which is one new byte per LFO and FOUR
 * new bytes in the middle of the global table -- so every global above the
 * LFOs slid up by four. g[] goes 308 -> 312 and sizeof(patch_t) with it, so
 * the FM-Bridge's size check refuses an E7 image on arrival rather than
 * misreading it; but the device's own flash has no size check, which is why
 * the magic has to move as well.
 *
 * The damage is exact and worth writing down, because the converter
 * implements precisely this list:
 *
 *   g[103..134]  the four LFOs, eight bytes each. Each LFO keeps its eight
 *                in order and gains a ninth, SLEW, at its end. Stamped at
 *                127 -- full slew, which is what LFO_SMOOTH has always done
 *                -- so a converted patch sounds identical.
 *   g[135..306]  the envelopes, the mix buses and the whole matrix: the same
 *                bytes, four places higher.
 *   g[307]       OUT GAIN, now g[311].
 *
 * AND THE MATRIX TARGET BYTES MOVED, which is the half a straight memmove
 * would miss. MT_LFO_N went 5 -> 6, so an LFO's run of targets is six wide
 * instead of five:
 *
 *   t <  140     unchanged. Voices, ALL, FX, MIX, the three globals.
 *   140..159     an LFO target: inst = (t-140)/5, sub = (t-140)%5, and the
 *                new byte is 140 + inst*6 + sub. LFO1 is unmoved, LFO2
 *                shifts one, LFO3 two, LFO4 three.
 *   >= 160       the envelope and VCA runs, +4. MT_EBASE 160 -> 164,
 *                MT_CBASE 188 -> 192, MT_NTARGET 203 -> 207.
 *
 * NOTHING ELSE CHANGED MEANING. No byte is reinterpreted, no range moved,
 * no default was redialled -- it is a pure insertion, which is exactly the
 * case a converter CAN handle faithfully. Hence tools/fm1_patch_e7_to_e8.py,
 * and hence it being offline: an E7 patch is a file on a host, where a
 * migration is testable, and not a code path in an instrument.
 *
 * ===> THE E6 -> E7 BUMP THAT WAS OWED IS TAKEN IN THE SAME STEP. <===
 *
 * It had not been taken because the change that needed it was made under an
 * instruction not to touch this constant. One bump covers both: there is no
 * ordering in which a patch is valid between them, and the converter deals
 * with the E7 layout the firmware actually shipped.
 *
 * THREE INDEPENDENT REASONS, any one of which alone would earn a bump:
 *
 * 1. THE TARGET MAP MOVED. An effect channel has sixteen matrix targets now
 *    instead of three, so MT_MBASE went 49 -> 101, MT_GBASE 57 -> 109 and
 *    MT_NTARGET 60 -> 112. Every stored TARGET byte above 36 means a
 *    different destination than it did: a row saved as "MIX1 LVL" (49) now
 *    reads as FX1 slot 12, and one saved as MASTER (57) reads as FX2 slot 4.
 *    Thirty-two rows of a patch can silently repoint.
 *
 * 1b. AND THEN IT MOVED AGAIN, further, for the same kind of reason one level
 *    down: a VOICE has sixteen matrix destinations now instead of nine. FM,
 *    MOD, F1RES, F2RES, DRIVE and the two insert slots' P2 were added, so the
 *    bases moved a second time -- MT_ABASE 28 -> 49, MT_FBASE 37 -> 65,
 *    MT_MBASE 101 -> 129, MT_GBASE 109 -> 137, MT_NTARGET 112 -> 140. This
 *    one repoints every stored TARGET byte above 9, not above 36, so it
 *    reaches patches that reason 1 alone would have left alone: a row saved
 *    as "V2 PITCH" (10) now reads as "V1 MOD".
 *
 *    The two SLOT destinations also changed NAME -- MD_SL1 and MD_SL2 became
 *    MD_SL1P1 and MD_SL2P1 -- but not value, so that part costs nothing.
 *    Everything from MD_PITCH to MD_PAN still means what it meant; it is the
 *    per-voice STRIDE that moved under them.
 *
 *    One bump covers both moves. There is no ordering in which a patch is
 *    valid between them.
 *
 * 2. THE FX ROWS WERE ON THE WRONG PARAMETER ANYWAY. ModPushGlobals read
 *    slot `sub` and wrote slot `sub + 1`: the target the screen called "P1"
 *    moved the first real parameter from the MIX knob's base, "P2" moved
 *    the second, and "MIX" moved the mix from the second parameter's base.
 *    So even an exact remap of the byte would not reproduce an old patch --
 *    there is no byte that means what the old "FX1 P1" did, because what it
 *    did was not a destination anybody could have chosen. Any FX row in a
 *    saved patch was modulating something other than its label.
 *
 * Reason 2 is why a MIGRATION is not obviously worth writing: the arithmetic
 * for reasons 1 and 1b is trivial on its own, but it would faithfully restore
 * rows that were already pointing at the wrong parameter. Refusing the patch
 * is the honest outcome, which is exactly what a bump does.
 *
 * (That argument is about E6 patches and it still stands: the converter does
 * not claim to rescue one. It converts the E7 LAYOUT -- which is what every
 * patch currently on a device and in the owner's backups is.) */
/* 0xEA: the modulation envelopes took a tenth control (POLARITY), which
 * grew G_EN_STRIDE and shifted every global after the envelopes. 0xE9 was
 * the global table growing by four -- the per-voice MIDI channel map and
 * the voice mode -- so a patch is four bytes longer and every stored file
 * from before this is the wrong length. */
/* 0xEB: TWO pure insertions in one bump, so one migration covers both.
 *
 *   P_STRUCT    a 63rd per-voice parameter, the Plaits string's STRUCTURE,
 *               on SHIFT + KNOB1 of the BRAIDS page. `p` and `fine` each
 *               grow by three bytes -- one per voice.
 *   G_MACRO1..4 four globals that are also matrix sources, on a new
 *               GLO > MACRO page. `g` grows by four.
 *
 * 699 -> 709 bytes. Both are APPENDED, so no existing index moves and
 * tools/fm1_patch_ea_to_eb.py is three copies and a magic byte. That is the
 * whole reason they went in together: the migration cost is per BUMP, not
 * per feature, and two bumps a week apart would have been two scripts and
 * two chances to lose a patch.
 *
 * What did NOT go in, and the reason is worth keeping: folding FM and MOD
 * into the matrix to free two knobs. All three of the owner's patches use
 * FM, at a DIFFERENT DEPTH PER VOICE, so the migration would have had to
 * synthesise two or three matrix rows per patch and spend slots the player
 * did not choose to spend. A deletion is not an insertion, and it does not
 * belong in a bump whose whole selling point is that it cannot lose
 * anything. */
/* 0xEB -> 0xEC, 709 -> 719 bytes, and it is the same shape of bump again:
 *
 *   P_GLIDE_CRV   the glide's shape, K_CURVE, on PITCH's SHIFT + KNOB3.
 *                 A byte per voice in `p` AND in `fine`, so six.
 *   G_V1_NOTE..3  RETRIG / LEGATO / SLIDE, per voice, on the MIDI page's
 *   G_NOTE_PRIO   second row with LAST / LOW / HIGH. `g` grows by four.
 *
 * WHAT CHANGED THAT IS NOT A NEW BYTE: P_GLIDE is now a TIME. It was a
 * constant rate -- an octave took eight times as long as a semitone -- and
 * it is now read against the same length table HOLD uses, so the knob reads
 * in milliseconds and the glide takes that long whatever the interval.
 *
 * That is a redefinition of a byte already in the format, which is normally
 * exactly the thing a migration cannot express. It needs no arm here because
 * it was MEASURED not to matter: all four patches in the owner's library
 * hold GLIDE = 0 on all three voices, so no stored sound changes meaning.
 * The day somebody arrives with a 0xEB patch that glides, this note is the
 * record of what their knob used to mean.
 *
 * All four new bytes are APPENDED, so no existing index moves and
 * tools/fm1_patch_eb_to_ec.py is three copies and a magic byte. */
/* 0xEC -> 0xED, 719 -> 723 bytes, AND THE FIRST BUMP THAT IS NOT AN APPEND.
 *
 *   G_LFOn_SYNC   a tenth LFO control: OFF, or a subdivision of the MIDI
 *                 clock. On SHIFT + KNOB1 of the LFO page, over the RATE
 *                 it overrides. `g` grows by four.
 *
 * WHY THIS ONE IS DIFFERENT. The last three bumps were pure appends and
 * their converters were "three copies and a magic byte", because nothing
 * that already existed moved. This grows G_LFO_STRIDE from 9 to 10, and
 * g[] is stored FLAT BY INDEX -- so the four new bytes land in the MIDDLE,
 * one per LFO, and every global after the LFO block slides up by four:
 * the modulation envelopes, the mix buses, the matrix, OUT GAIN, the
 * channel map, the macros and the note settings. fm1_patch_ec_to_ed.py has
 * to MOVE bytes, not copy them, and it is the first converter here that
 * can get a patch wrong by being subtly misaligned rather than by failing
 * outright.
 *
 * It was still the right trade. The alternative was four loose globals
 * appended at the end, the way G_MACRO1..4 went in -- a trivial converter
 * bought with a permanent lie in the model, where a knob on the LFO page
 * does not live in the LFO block and every host that walks (block,
 * instance, control) has to special-case it. The converter is written
 * once; the model is read for ever.
 *
 * NOTHING ON THE WIRE MOVED, which is worth stating because it sounds like
 * it should have. A host addresses a control as (block, instance, control)
 * and the LFO block simply has one more control now -- every index already
 * issued still means what it meant. It is only the STORED image that
 * reshuffles. fm1_blocks.h's tiling assert is what proves the two agree.
 *
 * DEFAULT 0 = OFF on all four, so a converted patch runs at RATE exactly
 * as it did and is indistinguishable from the same patch on 0xEC.
 *
 * --- 0xED -> 0xEE: THE SAME 723 BYTES, TWO OF THEM MEANING SOMETHING ELSE
 *
 * THE FIRST BUMP THAT MOVES NOTHING. Every previous one grew the image and
 * could be spotted with a ruler: 699, 709, 719, 723. This one leaves all
 * 723 bytes exactly where they are and changes what two of them SAY, which
 * is the one kind of break a length check is blind to. The magic is the
 * only thing standing between an old patch and a wrong one.
 *
 * WHAT CHANGED. SYNC used to hold the subdivision -- fourteen bands across
 * the knob -- and TIME was inert while it was on. SYNC is now a plain
 * switch and the subdivision lives on the TIME knob it modifies, for the
 * reason fm1_route.h gives at length: a control marked TIME should not be
 * dead, and the owner asked for "just 0/1 ... and when it's on, time
 * should show the actual division". The same split applies to each LFO's
 * SYNC and RATE.
 *
 * SO AN UNCONVERTED PATCH READS WRONG BOTH WAYS. A delay saved at 1/8T
 * stored SYNC = 59, which is now below the switch's threshold: it would
 * come back FREE-RUNNING. One saved at 1/2D stored SYNC = 100, which is
 * now simply "on", with the division read off a TIME knob that was never
 * chosen for one. Neither fails to load. Both play, and both are wrong,
 * which is precisely why this is a magic bump and not a quiet edit.
 *
 * fm1_patch_ed_to_ee.py moves the division from the SYNC byte onto the
 * TIME byte and sets the switch, which is LOSSLESS for everything audible:
 * when sync was on the free time was not being used, so there is nothing
 * in that byte worth keeping. A patch that was not synced is untouched.
 *
 * ONLY DELAY CHANNELS. The converter rewrites an FX channel's slot pair
 * only where the TYPE is FX_DELAY, because on a chorus the same P2 byte is
 * RATE and rewriting it would be the one way this conversion could destroy
 * something. The LFOs have no such ambiguity and are always converted. */
#define PATCH_MAGIC 0xEE

static void patch_store(patch_t *q)
{
    uint8_t v, i;
    uint16_t gi;
    q->magic = PATCH_MAGIC;
    for (v = 0; v < NV; v++) {
        q->note[v] = st.note[v];
        q->on[v] = st.on[v];
        for (i = 0; i < FD_NPARAM; i++) {
            q->p[v][i]    = fm1_drone_get_param(v, i);
            q->fine[v][i] = fm1_drone_get_fine(v, i);
        }
    }
    /* gi, not i: the global index is a uint16_t now (fm1_drone_c.h). With a
     * byte this loop still terminated at 255 by luck -- and would have spun
     * forever at 256. */
    for (gi = 0; gi < FD_NGPARAM; gi++) q->g[gi] = fm1_drone_get_global(gi);
}

static void patch_apply(const patch_t *q)
{
    uint8_t v, i;
    uint16_t gi;
    for (gi = 0; gi < FD_NGPARAM; gi++) fm1_drone_set_global(gi, q->g[gi]);
    for (v = 0; v < NV; v++) {
        for (i = 0; i < FD_NPARAM; i++) {
            fm1_drone_set_param(v, i, q->p[v][i]);
            /* After the coarse value, which rewrites the whole target. */
            fm1_drone_set_fine(v, i, q->fine[v][i]);
        }
        st.note[v] = q->note[v];
        st.on[v] = q->on[v];
        /* A PATCH LOAD. patch_t stores a note per voice and no velocity --
         * adding one would grow the struct and cost a PATCH_MAGIC bump for a
         * byte describing a keypress that happened before the patch was
         * saved. UI_VEL, so a restored patch sounds as it did when every
         * note in it was placed from the panel. */
        fm1_drone_note_on(v, st.note[v], UI_VEL); /* pitch, then gate below */
    }
    /* Land everything at once. Restoring a patch and then hearing 42
     * parameters per voice slide into place over 45 ms is a glitch, not a
     * feature -- the slew is there for knobs and CC, not for this. */
    fm1_drone_snap_params();
    apply_gates();
}

/* A PATCH CHANGE WHILE THE INSTRUMENT IS BEING PLAYED.
 *
 * patch_apply above is for boot and for an explicit load: it restores a
 * whole moment, notes and gates included, and re-strikes every voice so the
 * patch sounds as it was saved. That is exactly wrong for a program change
 * arriving mid-set. The differences are the whole of this function:
 *
 * IT DOES NOT TOUCH THE KEYBOARD. No st.note, no st.on, no note_on, no
 * apply_gates. Held notes keep sounding and release tails keep decaying --
 * through the NEW sound, which is the point. Re-striking three voices on
 * every bar line is the click this design exists to avoid, and asserting the
 * gates again would do it too: fm1_env_gate restarts the attack with no edge
 * test, so re-sending "open" to an already-open gate is a retrigger. The
 * note stacks are untouched for the same reason -- the keys under your
 * fingers did not move because the sound changed.
 *
 * IT CARRIES THE WIRING TOO, channel map included, and that is a decision
 * taken with its teeth showing.
 *
 * This function first shipped skipping G_V1_CH..G_V3_CH, on the rule that a
 * program change should change the sound and never the wiring -- because the
 * channel map is the one setting whose failure mode is not "sounds wrong"
 * but "the instrument stops answering", silently, mid-set. The owner
 * overruled it, and was right to: in a mutation stack the routing IS part of
 * the state. One row wants three voices stacked on channel 1, the next wants
 * them split across 1/2/3, another wants two of them off. A patch change
 * that could not express that would make the FM-1 the one box in the rack
 * whose state is only half switchable, and the rig would have to carry the
 * other half somewhere else -- which is worse, because then the two halves
 * can disagree.
 *
 * So every global travels. The risk is real and is accepted knowingly: a
 * patch saved with a map that does not match the rig WILL silence the
 * instrument when it lands. What makes that liveable is that it is now
 * deliberate rather than incidental -- the map is part of what you save, it
 * is on the MIDI page where you can see it, and a commit sets redraw_req so
 * the page shows what just arrived.
 *
 * Checked before changing it, because "it might break your presets" is an
 * empirical claim and not a rhetorical one: all four patches in the owner's
 * library hold V1=ch1, V2=ch2, V3=ch3. Nothing had to be re-saved.
 *
 * IT DOES NOT WRITE FLASH. Nothing here calls settings_save or patch_store.
 * A set may fire thousands of these.
 */
static void patch_apply_pc(const patch_t *q)
{
    uint8_t v, i, was_ch[NV];
    uint16_t gi;

    /* Read BEFORE the globals are written: the question at the end is which
     * voices moved, and after the write there is nothing left to compare. */
    for (v = 0; v < NV; v++)
        was_ch[v] = fm1_drone_get_global((fm1_gidx_t)(FD_G_V1_CH + v));

    for (gi = 0; gi < FD_NGPARAM; gi++)
        fm1_drone_set_global(gi, q->g[gi]);
    for (v = 0; v < NV; v++) {
        for (i = 0; i < FD_NPARAM; i++) {
            fm1_drone_set_param(v, i, q->p[v][i]);
            fm1_drone_set_fine(v, i, q->fine[v][i]);
        }
    }
    /* Land it all on one block, exactly as a load does. A patch change that
     * let 64 parameters per voice slew into place over 45 ms would not be a
     * patch change, it would be a morph -- and an unrepeatable one, since
     * where each slew started would depend on the patch being left. */
    fm1_drone_snap_params();

    /* A VOICE WHOSE CHANNEL MOVED HAS TO BE LET GO OF, and this is the debt
     * that carrying the wiring incurs.
     *
     * A key held on channel 2 is sounding on the voice that answers channel
     * 2. Move that voice to channel 1 underneath it and the note-off, when
     * it comes, is still addressed to channel 2 -- where nothing now answers.
     * The voice drones for ever, and no amount of releasing the key that
     * started it will stop it. That is a hanging note caused by a patch
     * change, which is precisely what "no stuck notes" rules out.
     *
     * So a voice that was rerouted is released: its held-key list is dropped
     * and its gate closed. The sound stopping there is honest -- the voice
     * was pointed somewhere else -- and it is the only outcome that cannot
     * strand a note.
     *
     * ONLY THE VOICES THAT ACTUALLY MOVED, which is why the map is read
     * before the globals are written rather than compared against the patch.
     * The overwhelmingly common case is a patch whose map matches the one
     * already set, and in that case this loop touches nothing at all: no
     * gate is re-asserted, no stack is cleared, and held notes carry through
     * the new sound exactly as the rest of this function promises. Calling
     * apply_gates() here instead would re-assert every gate including the
     * ones still sounding, and fm1_env_gate restarts the attack with no edge
     * test -- so the tidy-looking version of this is a retrigger on every
     * bar line. */
    for (v = 0; v < NV; v++) {
        if (fm1_drone_get_global((fm1_gidx_t)(FD_G_V1_CH + v)) == was_ch[v])
            continue;
        fm1_nstack_clear(&nstk[v]);
        st.on[v] = 0;
        fm1_drone_set_gate_at(v, 0u, 0u);
    }
}

/* ---- the keyboard strip */

static int black_key(uint32_t note) { return (0x54Au >> (note % 12u)) & 1u; }

static void draw_keys(uint32_t lit)
{
    uint32_t k, w = 0;
    cv_begin(240, 28, C_BLACK);
    for (k = 0; k < 27u; k++)
        if (!black_key(KEY0 + k)) {
            cv_rect(8 + (int32_t)w * 14, 0, 13, 28,
                    lit >> k & 1u ? C_ACC : RGB(210, 210, 210));
            w++;
        }
    for (k = 0, w = 0; k < 27u; k++)
        if (black_key(KEY0 + k))
            cv_rect(8 + (int32_t)w * 14 - 5, 0, 9, 17,
                    lit >> k & 1u ? C_ACC : C_BLACK);
        else
            w++;
    /* This repaints on every note on and off, which is precisely while MIDI
     * is arriving, and 240 x 28 is 13440 bytes -- nine milliseconds of SPI.
     * lcd.c splits it into fourteen transfers of 1024 (LCD_CHUNK) so the
     * pump gets fourteen chances to drain the queue inside it. */
    cv_blit(0, Y_KEYS);
}

/* ---- main */

/* --- control servicing, decoupled from painting ---------------------------
 *
 * The instrument used to do input, then MIDI, then the engine, then the
 * screen, in one pass -- and the screen is a blocking SPI transfer. So for
 * the sixty-odd milliseconds a page repaint takes, nothing read the encoders
 * and nothing drained the MIDI queue. A knob turn set redraw on every
 * detent, so a spin spent essentially all of its time painting: the device
 * appeared to stall mid-edit, and streamed MIDI arrived late, in bursts, and
 * eventually not at all once the 64-deep queue overflowed.
 *
 * Two previous attempts made repaints RARER -- a 150 ms coalescing window,
 * then a text cache. Both bounded the damage and left the structure intact,
 * which is why neither fixed the knob.
 *
 * These two run from the main loop AND from inside lcd_sync, so control is
 * serviced between transfers instead of waiting out a whole repaint. Neither
 * touches a pixel: they move values into the engine and raise flags the main
 * loop acts on once it has finished drawing.
 */
static uint32_t redraw_req = 1;     /* a repaint is owed */
static uint32_t patch_dirty;        /* the patch differs from what was saved */
static int ui_patch_dirty(void) { return patch_dirty != 0u; }
/* WHEN THE INSTRUMENT WAS LAST AUDIBLE, which is not the same question as
 * which voices are gated on.
 *
 * No longer gates anything -- saving is by hand now, see the main loop -- but
 * it is still reported over the bridge as `output quiet for`, because it is
 * the honest measure of whether this instrument is ever silent and it is the
 * evidence that a silence-gated save could never have fired: on the owner's
 * own patch the output was still above the floor 7.5 s after All Notes Off.
 *
 * The gate flags were once taken as that moment and were wrong even then: a
 * released voice still has an envelope tail, and with the FX rack live a
 * reverb and a delay carry the last note for seconds after its gate drops.
 * The sum meter is the output after master and the limiter -- what actually
 * leaves -- so this is the instrument answering the question about itself
 * instead of the UI guessing from the gates. */
static uint32_t t_loud;             /* fm1_ms when the output was last above the floor */
static uint32_t midi_dirty;         /* MIDI moved something the screen shows */

/* One edit: repaint it, and remember that flash no longer matches. */
static void ui_touched(void)
{
    redraw_req = 1;
    patch_dirty = 1;
}

/* USB-MIDI in. Channels 1-3 are the voices, 4 is reserved for a fourth,
 * 5-7 are the three GLOBAL PAGES that between them address all 308 globals,
 * and 16 is the legacy global page (docs/MIDI_SPEC.md).
 *
 * CC 123 is intercepted below with NO CHANNEL TEST, so it is All Notes Off
 * on every channel including the pages. That is only safe because 123 is one
 * of the ten numbers a page refuses to hand out -- see fm1_params.h. On
 * channel 16, where the auto-assigner knows nothing about reserved numbers,
 * it is NOT safe and never was: LFO1 AMOUNT holds CC 123 there and has never
 * once received it. That parameter now has a working address on page 1, and
 * the channel-16 collision stays as a documented legacy limitation. */
/* --- THE TRANSPORT, AND THE PROGRAM CHANGE WAITING ON IT -----------------
 *
 * The pulse counter lives in dsp/engine/fm1_transport.h so that `make test`
 * can hold it to the one property the rig is buying: that a program change
 * arriving anywhere inside a bar commits on the same pulse. Everything here
 * is the wiring between that arithmetic and the instrument.
 */
static fm1_transport_t xport;

/* Both are defined in bridge.c, which drone.c #includes further down -- one
 * translation unit, so a declaration is all that is needed. They are here
 * rather than there because midi_service is the thing that has to call them
 * and it is written first.
 *
 * br_pc_arrived   tell a subscribed host a program change landed. The patch
 *                 is not on the device: the librarian is in the plugin, so
 *                 the device's whole job on PC is to say "slot n, please"
 *                 and wait for the bytes.
 * br_commit_staged  land a patch already received and held. Called from the
 *                 pulse handler, which is the only place it can be called
 *                 from without putting the jitter back. */
static void br_pc_arrived(uint8_t ch, uint8_t pgm);
static void br_commit_staged(void);

static void midi_service(void)
{
    uint8_t stt, d1, d2, v;
    /* t_in times THIS CALL for the telemetry; t_rx is when the event in hand
     * actually arrived at the USB poll, which is what a note is placed by.
     * Two clocks for two questions -- "how long did the drain take" and
     * "when was this played" -- and conflating them is what put every note
     * on a block boundary. */
    uint32_t t_in, t_rx = 0, n = 0;

    /* How long the queue went undrained. Taken on ENTRY, before anything is
     * read, because the question is how long a message that was already
     * waiting had to wait -- not how long this call took.
     *
     * The first gap is skipped: midi_gap_t0 is zero until the first drain,
     * and measuring from the reset vector would report the whole of boot. */
    {
        uint32_t now = fm1_ticks();
        if (midi_gap_t0 && now - midi_gap_t0 > midi_gap_peak)
            midi_gap_peak = now - midi_gap_t0;
        midi_gap_t0 = now;
        t_in = now;                 /* the same read serves both: no extra timer hit */
    }

    while (midi_get_at(&stt, &d1, &d2, &t_rx)) {
        n++;
        uint8_t ch = stt & 0x0Fu, msg = stt & 0xF0u;

        /* SYSTEM MESSAGES FIRST, and they leave through `continue` because
         * none of them has a channel -- the 0x0F of a 0xF8 is part of the
         * status, not an address, and letting one reach the channel
         * branches below would have it answered by whichever voice happened
         * to sit on channel 8.
         *
         * THE COMMIT HAPPENS HERE, inside the handler for the pulse that
         * crossed the boundary, and not by setting a flag for the main loop
         * to notice. A flag would hand back exactly the jitter the pulse
         * counting was for. */
        if (msg == 0xF0u) {
            switch (stt) {
            case 0xF8u:                                     /* clock */
                {
                    /* Unsigned wrap is the point: fm1_ticks() rolls over
                     * every 179 s and the difference stays right across it.
                     * Over a second between pulses is 0.1 BPM, i.e. not a
                     * tempo -- a stall, a locate, or the first pulse after
                     * the cable went in. */
                    uint32_t dt = t_rx - xport_pulse_t;
                    if (dt == 0u || dt > 24000000u)
                        fm1_transport_tempo_gap(&xport);
                    else
                        xport_frames += fm1_ticks_to_frames(dt);
                }
                xport_pulse_t = t_rx;
                /* PUSHED PER PULSE, not per block. 24 a quarter is far
                 * more often than a delay time needs re-deriving, and it
                 * is the only moment the estimate can have changed -- so
                 * the audio path never has to ask. */
                fm1_drone_set_tempo(fm1_transport_fpq_q8(&xport));
                if (fm1_transport_tick(&xport, xport_frames)) {
                    br_commit_staged();
                    pc_commit_lag = fm1_ticks() - t_rx;
                    pc_commits++;
                }
                break;
            case 0xFAu:                                     /* start */
                fm1_transport_start(&xport);
                break;
            case 0xFBu:                                     /* continue */
                fm1_transport_continue(&xport);
                break;
            case 0xFCu:                                     /* stop */
                /* A patch still waiting when the transport stops is landed,
                 * not dropped: the boundary it wanted is never coming, and
                 * quietly discarding what somebody asked for is how an
                 * instrument stops being trusted. */
                if (fm1_transport_stop(&xport)) {
                    br_commit_staged();
                    pc_commits++;
                }
                break;
            case 0xF2u:                                     /* song position */
                /* 14 bits, LSB first, counted in SIXTEENTHS. */
                fm1_transport_spp(&xport,
                                  (uint16_t)((uint16_t)d1
                                             | (uint16_t)((uint16_t)d2 << 7)));
                break;
            default:
                break;
            }
            continue;
        }

        if (msg == 0xB0u && d1 == 123u) {
            /* ALL NOTES OFF CLEARS THE LISTS TOO. A gate closed under a
             * stack that still believes four keys are down is a voice that
             * speaks again the moment one of them is released -- which is
             * exactly the hanging note CC 123 is sent to end. */
            for (v = 0; v < NV; v++) { st.on[v] = 0; fm1_nstack_clear(&nstk[v]); }
            st.solo = SOLO_NONE;
            apply_gates();
            redraw_req = 1;
        } else if (msg == 0xB0u) {
            fm1_drone_midi_cc(ch, d1, d2);
            midi_dirty = 1;             /* coalesced below, not drawn here */
        } else if (msg == 0x90u && d2 && voices_on_channel(ch)) {
            uint8_t hit = pick_voices(ch, d1);
            uint8_t prio = note_prio();
            for (v = 0; v < NV; v++) {
                uint8_t top;
                if (!(hit & (uint8_t)(1u << v))) continue;
                /* THE KEY GOES ON THE LIST WHETHER OR NOT IT SOUNDS. Under
                 * LOW or HIGH a note that loses to one already held changes
                 * nothing you can hear -- but it is still down, and it has
                 * to be there to come back when the winner is released. */
                fm1_nstack_push(&nstk[v], d1, d2);
                top = fm1_nstack_top(&nstk[v], prio);
                /* This key lost and the sounding note is unchanged: nothing
                 * to do, and in particular NOT a retrigger. Note that a key
                 * pressed twice is not this case -- top == d1 then, and it
                 * retriggers exactly as it always did. */
                if (top != d1 && st.on[v] && st.note[v] == top) continue;
                st.note[v] = top;
                st.on[v] = 1;
                /* d2 IS THE VELOCITY, and this is the one call site that
                 * has a real one. It was read into d2 and thrown away;
                 * MD_SRC_VEL is the thing that was missing on the other end
                 * of it. The branch condition above already guarantees
                 * d2 != 0 -- a zero-velocity note-on is a note-off and
                 * leaves through the branch below. */
                fm1_drone_note_on_at(v, d1, d2, t_rx);
            }
            apply_gates_at(t_rx);
            /* Only the pages that DRAW a note pay for one. See
             * ui_page_shows_note: it is HOME and PITCH now, and it is asked
             * of the body rather than of the menu. */
            if (ui_page_shows_note()) midi_dirty = 1;
        } else if ((msg == 0x80u || (msg == 0x90u && !d2))
                   && voices_on_channel(ch)) {
            /* A NOTE-OFF GOES TO EVERY VOICE HOLDING THAT NOTE ON THAT
             * CHANNEL, and never through pick_voices().
             *
             * The allocator is for deciding where a note STARTS. Asking it
             * again on release would send the off to whichever voice is
             * next in the rotation rather than the one actually sounding,
             * so under CYCLE every note would be released by the wrong
             * voice and the right one would drone for ever. Matching on the
             * note is the only correct rule, and it is the same rule
             * UNISON needs.
             *
             * A note-off silences the voice only in a releasing mode. In
             * DRONE it is still ignored -- holding a key is not how that
             * instrument is played, and MUTE or CC 123 is how you stop it.
             *
             * MATCHING ON st.note IS WHAT THE BUG WAS. The test used to be
             * `st.note[v] != d1` -- release the note a voice is sounding and
             * it stops, release any other and nothing happens. Hold C, play
             * E, release E: silence, with C still down and no way to get it
             * back, because the voice had forgotten C existed. The list
             * remembers; the release asks it what should be sounding now. */
            uint8_t on_ch = voices_on_channel(ch);
            uint8_t prio = note_prio();
            for (v = 0; v < NV; v++) {
                uint8_t top;
                if (!(on_ch & (uint8_t)(1u << v))) continue;
                /* THE LIST IS KEPT EVEN FOR A VOICE THAT CANNOT RELEASE, so
                 * that switching ENV MODE out of DRONE mid-performance does
                 * not inherit a stack full of keys let go of minutes ago. */
                if (!fm1_nstack_drop(&nstk[v], d1)) continue;
                if (!voice_releases(v)) continue;

                top = fm1_nstack_top(&nstk[v], prio);
                if (top == (uint8_t)FM1_NSTACK_NONE) {
                    st.on[v] = 0;               /* the last key came up */
                } else if (top != st.note[v]) {
                    /* BACK TO A KEY STILL HELD. Sounded through the same
                     * note-on path a played note takes, so whether it
                     * re-strikes is the voice's NOTE MODE talking and not a
                     * second policy living here: RETRIG restrikes, LEGATO
                     * and SLIDE move the pitch under the envelope, and SLIDE
                     * glides into it -- all because the gate is still open,
                     * which is exactly what distinguishes this from a note
                     * played from silence.
                     *
                     * At the velocity THAT key was played at, not the one
                     * just released: the list carries it for this moment. */
                    st.note[v] = top;
                    fm1_drone_note_on_at(v, top, fm1_nstack_vel(&nstk[v], top),
                                         t_rx);
                } else {
                    continue;           /* a key that was not sounding came up */
                }
                apply_gates_at(t_rx);
                if (ui_page_shows_note()) midi_dirty = 1;
            }
        } else if (msg == 0xC0u) {
            /* PROGRAM CHANGE. d1 is the program, 0..127.
             *
             * THE DEVICE DOES NOT HAVE THE PATCH. It holds one in flash and
             * the library lives in the plugin's librarian, which is the
             * whole reason this path exists at all -- so the entire job here
             * is to note WHERE IN THE BAR this landed and ask the host for
             * the bytes. The host pushes them into br_stage with a commit
             * policy, and the pulse handler above lands them.
             *
             * Recorded before anything is sent, because br_pc_arrived
             * blocks while the USB queue drains and the measurement is
             * supposed to describe when the message ARRIVED, not when we
             * got round to telling anyone about it. */
            pc_last = d1;
            pc_arrive_phase = fm1_transport_bar_phase(&xport);
            pc_arrive_lag = t_rx - xport_pulse_t;
            br_pc_arrived(ch, d1);
        }
    }

    /* Charged only when there was something to do. An empty call costs one
     * subtraction and would otherwise enter a near-zero figure into a peak
     * that is supposed to describe real work. */
    if (n) {
        uint32_t dt = fm1_ticks() - t_in;
        if (dt > midi_svc_peak)  midi_svc_peak = dt;
        if (n > midi_burst_peak) midi_burst_peak = n;
        midi_proc += n;
    }
}

/* Drain MIDI and apply encoder detents. Called from the main loop, and from
 * lcd_sync while a page is painting. */
static void ui_pump(void)
{
    static uint8_t in_pump;

    if (in_pump) return;                /* a pump must not pump itself */
    in_pump = 1;
    WHERE(W_MAIN_PUMP);
    midi_service();
    {
        /* A nav move repaints; only a parameter move is worth a flash
         * sector four seconds later. */
        int ch = ui_encoders();
        if (ch & UI_CH_PATCH)   ui_touched();
        else if (ch)            redraw_req = 1;
    }
    in_pump = 0;
}

/* The pump is armed only around painting. It must stay disarmed during OTA
 * and the rescue, which own the MIDI port themselves -- servicing there
 * would eat the installer's own SysEx. */
static void pump_arm(void)    { lcd_yield_fn = ui_pump; }
static void pump_disarm(void) { lcd_yield_fn = 0; }

/* FM-Bridge, down here because it moves whole patches and so needs patch_t,
 * patch_store and patch_apply -- the instrument's own serialiser rather than
 * a second one that would agree today and drift later. platform_poll calls
 * bridge_service; the forward declaration is beside app_main's. */
#include "bridge.c"

static void app_main(void)
{
    patch_t saved;
    uint32_t prev = 0, t_meter = 0, shift_drawn = 2;
    uint32_t lit_drawn = ~0u;
    uint32_t t_midi_draw = 0;
    uint8_t v;

    fm1_drone_init();
    /* TWO VOICES HERE, THE REST ON THE WORKER -- but only if one came up.
     * fm1_par_bind happens in platform.c and only when core 1 answered, so
     * with no worker this asks for a split that is declined every block and
     * costs one compare. Measured balance for three voices: ~46 points of
     * the 96 on this core against ~23 on the other, with the rack's ~27
     * still landing here until that moves across too. */
    fm1_drone_set_split(NV > 1u ? (uint8_t)(NV - 1u) : NV);
    fm1_nav_init(&ui_nav);

    /* Measure the core's rate HERE, before a note is latched and before
     * anything is routed, so the audio ISR is rendering silence and is not
     * stealing from the loop being timed. It costs a few milliseconds once,
     * at a point where nothing is listening. */
    drone_bench_measure_mips();

    /* THE BOOT PATCH IS SILENT, AND NOTHING IS LATCHED.
     *
     * It used to be "a sounding default, so the instrument makes noise the
     * moment it boots" -- three detuned voices latched on, each with a comb,
     * drift, FM and its own level and pan. That is the right answer for a
     * standalone box you switch on to hear something. It is the wrong one
     * for THIS instrument, which is a studio device on the end of a USB
     * cable: the drone started the instant the host enumerated it, so
     * opening a session meant being shouted at by a patch nobody chose.
     *
     * So the boot state is now the PARAMETER TABLE'S OWN DEFAULTS and
     * nothing else -- every control at the centre or the value its row in
     * fm1_params.h declares. The voices are configured and routed (P_DEST
     * defaults to 9, P_LEVEL to 100, MASTER to 100), they are simply not
     * gated. Play a note and a voice speaks immediately.
     *
     * Three things that deliberately did NOT change. A saved patch still
     * overrides all of this a few lines below, so anyone who stores a drone
     * still boots into it. st.note[] still gets a spread of starting notes,
     * so the panel reads sensibly and latching a voice by hand lands
     * somewhere musical rather than on note 0. And the parameter snap below
     * still runs -- see its own comment.
     *
     * THE COST, stated because it is real: after a flash the device no
     * longer proves itself audible without a keypress. That was a genuine
     * convenience and it is now one key away.
     */
    for (v = 0; v < NV; v++) {
        st.note[v] = (uint8_t)(29 + v * 7);
        st.on[v] = 0;
    }
    /* Still wanted with nothing latched. The engine slews, so a parameter
     * that arrives as a target rather than a value slides there over the
     * first 45 ms -- inaudible here, but the patch a host reads back in
     * that window would not be the patch the device is holding. */
    fm1_drone_snap_params();
    /* st lives in .bss, so this would otherwise default to 0 -- which is a
     * valid voice index, and would boot with voice 1 soloed. */
    st.solo = SOLO_NONE;
    apply_gates();

    settings_load(&saved, sizeof saved);
    if (saved.magic == PATCH_MAGIC) patch_apply(&saved);

    lcd_fill(0, 0, 240, 240, C_BLACK);

    for (;;) {
        uint32_t keys, down, up, b, rel, lit = 0;

        platform_poll();

        /* Sampled once a loop, from the block the audio ISR last finished.
         * A non-zero meter is anything above about -42 dBFS, which is a
         * floor a tail passes through on its way down rather than a level
         * anybody would call audible -- so this is conservative in the
         * direction that matters: it delays a save, it never brings one
         * forward into something still ringing. */
        if (fm1_drone_sum_meter())
            t_loud = fm1_ms;

        /* SHIFT is read as a HELD state, not an edge. It has no function of
         * its own on any page -- invariant 4 -- so it is never consumed. */
        ui_shift = (fm1_in.buttons >> UI_B_SHIFT) & 1u;
        /* The knob row shows what the modifier would edit, so releasing
         * SHIFT changes the screen even though nothing was turned. Without
         * this the MOD page keeps displaying the source layer after SHIFT is
         * let go -- the labels say SRCPIT while the knobs are back on
         * depth. */
        if (ui_shift != shift_drawn) { shift_drawn = ui_shift; redraw_req = 1; }

        /* --- keys: set the Subject voice's note and latch it on ---------- */
        keys = fm1_in.notes;
        down = keys & ~prev;
        up   = prev & ~keys;
        prev = keys;

        /* Letting go of a key releases the voice it was holding -- but only
         * in a mode that asked for that. The note is NOT cleared: the panel
         * keeps showing what was played, and pressing the key again
         * re-attacks from wherever the release got to rather than from
         * silence. */
        if (up) {
            uint32_t k;
            for (k = 0; k < 27u; k++)
                if (up >> k & 1u) {
                    uint8_t sv = ui_voice();
                    if (voice_releases(sv) && st.note[sv] == (uint8_t)(KEY0 + k)) {
                        st.on[sv] = 0;
                        apply_gates();
                        midi_send(0x80u + sv, st.note[sv], 0);
                        redraw_req = 1;
                    }
                    break;
                }
        }
        if (down) {
            uint32_t k;
            for (k = 0; k < 27u; k++)
                if (down >> k & 1u) {
                    uint8_t sv = ui_voice();
                    st.note[sv] = (uint8_t)(KEY0 + k);
                    /* SHIFT + key sets the note WITHOUT unmuting, so routing
                     * can be auditioned silently. */
                    if (!ui_shift) st.on[sv] = 1;
                    /* The panel's keys do not measure anything -- they are
                     * buttons -- so they play at the fixed velocity they
                     * have always TRANSMITTED on the next line. One
                     * constant, used in both places, so the note the
                     * instrument hears and the note it sends can never
                     * disagree about how hard it was. */
                    fm1_drone_note_on(sv, st.note[sv], UI_VEL);
                    apply_gates();
                    midi_send(0x90u + sv, st.note[sv], UI_VEL);
                    ui_touched();
                    break;
                }
        }

        /* --- buttons -----------------------------------------------------
         * A menu button enters its menu at page 1 and cycles from there;
         * SHIFT returns to page 1. One button reaches every page of its own
         * menu, so there is no separate page control to find. */
        b = fm1_input_edges(&rel);

        /* Nine menu keys, in the panel's order: the top row, then the three
         * on the bottom. SHIFT is bot 1 and is never dispatched here -- it
         * is sampled as a held state above and has no press of its own. */
        if (b & (1u << UI_B_EDIT)) { fm1_nav_press(&ui_nav, M_EDIT, (int)ui_shift); redraw_req = 1; }
        if (b & (1u << UI_B_LFO))  { fm1_nav_press(&ui_nav, M_LFO,  (int)ui_shift); redraw_req = 1; }
        if (b & (1u << UI_B_ENV))  { fm1_nav_press(&ui_nav, M_ENV,  (int)ui_shift); redraw_req = 1; }
        if (b & (1u << UI_B_MENV)) { fm1_nav_press(&ui_nav, M_MENV, (int)ui_shift); redraw_req = 1; }
        if (b & (1u << UI_B_FX))   { fm1_nav_press(&ui_nav, M_FX,   (int)ui_shift); redraw_req = 1; }
        /* SHIFT + GLO RETURNS TO PAGE 1 **AND ZEROES THE PEAKS**.
         *
         * This was SHIFT + HOME, and it had to move because HOME is no
         * longer a key -- bot 1 is the modifier now. It is the same
         * behaviour on a different button, not a new gesture: SHIFT + a
         * menu key returning that menu to page 1 is invariant 5, and
         * clearing on the way is what SHIFT + HOME already did.
         *
         * GLO is where it belongs rather than PATCH, because GLO owns the
         * BENCH page that DISPLAYS these numbers. The reason to zero them
         * is always to ask what some particular thing costs, and the page
         * you ask on is two presses from here.
         *
         * All three peaks, for the reason the old comment gave: the MIDI
         * gap and the repaint peak answer "what does THIS page cost", and
         * a figure inherited from whichever page you walked through on the
         * way answers a question nobody asked. The walk-away-and-return
         * workflow in ui_body_bench's comment still works exactly as
         * written -- clearing happens on the press, not on arrival. */
        if (b & (1u << UI_B_GLO)) {
            if (ui_shift) telemetry_clear();
            fm1_nav_press(&ui_nav, M_GLO, (int)ui_shift);
            redraw_req = 1;
        }
        if (b & (1u << UI_B_MIX))  { fm1_nav_press(&ui_nav, M_MIX,  (int)ui_shift); redraw_req = 1; }
        if (b & (1u << UI_B_MTX))  { fm1_nav_press(&ui_nav, M_MTX,  (int)ui_shift); redraw_req = 1; }

        /* PATCH is the overview and the store, on one key.
         *
         * SHIFT + PATCH WRITES THE PATCH. That is the gesture that was
         * SHIFT + SAVE and it is unchanged in everything but which key it
         * lands on -- same chord, same immediate write, still the only way
         * a patch is ever written. It is now two ADJACENT keys, because
         * SHIFT moved to bot 1 and this is bot 2.
         *
         * Pressing it without SHIFT enters at HOME and cycles to STORE,
         * which is the ordinary menu-button rule (invariant 5) and is why
         * there is no `0` forced here any more: the old code passed 0 for
         * the shift argument because SHIFT+SAVE was spoken for by the
         * write, so SAVE could never return to its own page 1. It can now,
         * because the write branch returns before the navigation. */
        if (b & (1u << UI_B_PATCH)) {
            if (ui_shift) {
                patch_store(&saved);
                settings_save(&saved, sizeof saved);
                patch_dirty = 0;
            } else {
                fm1_nav_press(&ui_nav, M_PATCH, 0);
            }
            redraw_req = 1;
        }

        /* MUTE closes the VCA; SHIFT solos.
         *
         * NOTE: docs/SIGNAL_PATH.md section 7 (OPEN-2) instead gives
         * SHIFT+MUTE as a hard kill that also clears filter and rack state,
         * while UX_DESIGN section 4 says solo. Solo wins here -- UX_DESIGN is
         * the control-surface authority, and solo is the one reached for
         * while playing. The hard kill has no button and is logged as an open
         * item rather than silently dropped. */
        if (b & (1u << UI_B_MUTE)) {
            uint8_t sv = ui_voice();
            if (ui_shift) st.solo = (st.solo == sv) ? SOLO_NONE : sv;
            else          st.on[sv] = (uint8_t)!st.on[sv];
            apply_gates();
            ui_touched();
        }

        /* HIT re-excites: the plucked and struck shapes are silent without
         * it. SHIFT strikes the Subject alone. */
        if (b & (1u << UI_B_HIT)) {
            if (ui_shift) fm1_drone_strike(ui_voice());
            else for (v = 0; v < NV; v++) fm1_drone_strike(v);
        }

        /* OCT moves the Subject voice's OCTAVE PARAMETER, in every menu.
         * Not a duplicate of the PITCH page's KNOB1 but a faster path to the
         * same place: the parameter lives in the table once, so it has one CC
         * and one patch byte however it is reached. */
        if (b & (1u << BTN_OCT_DOWN)) {
            uint8_t o = fm1_drone_get_param(ui_voice(), FD_P_OCTAVE);
            if (o > 0) fm1_drone_set_param(ui_voice(), FD_P_OCTAVE, (uint8_t)(o - 1u));
            ui_touched();
        }
        if (b & (1u << BTN_OCT_UP)) {
            uint8_t o = fm1_drone_get_param(ui_voice(), FD_P_OCTAVE);
            if (o < FM1_PDEF[P_OCTAVE].max)
                fm1_drone_set_param(ui_voice(), FD_P_OCTAVE, (uint8_t)(o + 1u));
            ui_touched();
        }

        /* --- encoders and USB-MIDI ----------------------------------------
         * Both also run from inside a repaint (ui_pump, armed below), so
         * painting no longer makes the instrument deaf. */
        ui_pump();

        /* --- the rescue, reachable while running --------------------------
         *
         * OCT- and OCT+ together for five seconds, counting down from two,
         * letting go cancels. Taken from Felucca (firmware/src/main.c), the
         * platform nearly every FM-1 firmware forks -- and taken because
         * the boot-time trigger we inherited from Dinghy DOES NOT WORK on
         * this hardware: three cold boots holding OCT-, straight to the home
         * screen every time.
         *
         * The reason is visible in the two implementations. Felucca reads
         * the matrix only after timer5_start() and fm1_irq_enable_all(),
         * so the state it tests was produced by the normal 10 kHz scanner
         * and is properly debounced. recovery_key() runs before the timer
         * exists and hand-polls the matrix in a tight loop, metres from
         * power-on, and gets an answer it should not trust.
         *
         * This path has none of that problem: it runs in the main loop with
         * every peripheral up, it cannot be mistimed, and the countdown
         * means you can SEE it working rather than guessing. */
        {
            static uint32_t both_t0;
            uint32_t both = (1u << BTN_OCT_DOWN) | (1u << BTN_OCT_UP);

            if ((fm1_in.buttons & both) != both) {
                if (rescue_count) { rescue_count = 0; redraw_req = 1; }
                both_t0 = fm1_ms;
            } else if (fm1_ms - both_t0 > 5000u) {
                fm1_drone_set_gate(0, 0); fm1_drone_set_gate(1, 0);
                fm1_drone_set_gate(2, 0); fm1_drone_set_gate(3, 0);
                recovery_main();            /* never returns */
            } else if (fm1_ms - both_t0 > 2000u) {
                uint32_t left = (5000u - (fm1_ms - both_t0) + 999u) / 1000u;
                if (left != rescue_count) { rescue_count = (uint8_t)left; redraw_req = 1; }
            }
        }

        /* --- LEDs and screen ---------------------------------------------- */
        for (v = 0; v < NV; v++) {
            int32_t rel_k = (int32_t)st.note[v] - (int32_t)KEY0;
            if (st.on[v] && rel_k >= 0 && rel_k < 27) lit |= 1u << rel_k;
        }
        {
            uint32_t k;
            for (k = 0; k < 27u; k++) fm1_led_key(KEY_LED(k), lit >> k & 1u);
        }
        ui_leds();
        fm1_led_key(UI_B_MUTE, st.on[ui_voice()]);
        /* Lit while the voice can still go that way, dark at the limits --
         * the panel teaching the same clamping SELECT uses. */
        fm1_led_key(BTN_OCT_DOWN,
                    fm1_drone_get_param(ui_voice(), FD_P_OCTAVE) > 0);
        fm1_led_key(BTN_OCT_UP,
                    fm1_drone_get_param(ui_voice(), FD_P_OCTAVE) < FM1_PDEF[P_OCTAVE].max);

        /* A stream of CCs still coalesces into one repaint, but the reason
         * has changed and so has the window.
         *
         * It used to be the only thing standing between streamed MIDI and a
         * stalled instrument: ui_draw() is a blocking SPI transfer, the main
         * loop is what drains the MIDI queue, and the 2 kHz USB poll kept
         * filling that queue from an ISR while nothing emptied it. At 64 deep
         * it silently drops (usb.c), so messages arrived late, in bursts, and
         * eventually not at all. 150 ms bounded the painting to about 60% of
         * the loop -- a guard, not a fix, and it did nothing for the encoders
         * because a knob turn is not MIDI.
         *
         * ui_pump now drains the queue from inside the paint, so starvation
         * is no longer what this prevents. What is left is the plain argument
         * that nobody can read a value changing faster than this, and every
         * repaint skipped is bus time the next one does not have to wait for.
         * 60 ms is one tick period: fast enough to track a fader, slow enough
         * that a CC sweep does not queue a repaint per message. */
        if (midi_dirty && fm1_ms - t_midi_draw >= 60u) {
            t_midi_draw = fm1_ms;
            midi_dirty = 0;
            redraw_req = 1;
        }

        /* Everything that paints runs with the pump armed. The flag is
         * cleared BEFORE drawing, so an edit made during the paint queues
         * the next one instead of being swallowed by it. */
        pump_arm();
        WHERE(W_MAIN_KEYROW);
        if (lit != lit_drawn) { lit_drawn = lit; draw_keys(lit); }
        if (redraw_req) {
            uint32_t t0 = fm1_ticks(), dt;
            redraw_req = 0;
            WHERE(W_MAIN_DRAW);
            ui_draw();
            dt = fm1_ticks() - t0;
            if (dt > paint_peak) paint_peak = dt;
        }

        /* The meters have to move on their own -- nothing presses a button to
         * make a drone get louder. 20 Hz is fast enough to read a peak and
         * slow enough to leave the audio alone. */
        /* Meters, LFO bars and the load readout move without anyone
         * touching the panel, so the page has to repaint itself. 20 Hz is
         * fast enough to read a peak and slow enough to leave the audio
         * alone. ui_tick redraws only the live part of whichever page is
         * open. */
        if (fm1_ms - t_meter > 50u) {
            uint32_t t0 = fm1_ticks(), dt;
            t_meter = fm1_ms;
            WHERE(W_MAIN_TICK);
            ui_tick();
            dt = fm1_ticks() - t0;
            if (dt > paint_peak) paint_peak = dt;
        }
        pump_disarm();

        /* THERE IS NO AUTOMATIC SAVE. The player asks, or it does not happen.
         *
         * settings_save erases a 4 KiB flash sector, and fl_erase4k holds
         * `cli` for the whole erase: MEASURED 17.4 ms, with the four page
         * programs taking the full write to 29.6 ms. Nothing runs in that
         * window -- not the audio ISR, not the 10 kHz tick -- so one save is
         * five gaps over a millisecond and about 0.13 dropped audio blocks.
         * It was diagnosed from exactly that signature: a 17,571 us hole in a
         * 10 kHz timer, against a measured erase of 17,554.
         *
         * Two earlier policies both failed, and for the same reason:
         *
         *   - an idle timer wrote a few seconds after every edit, which on an
         *     instrument that is always sounding is a guaranteed dropout per
         *     edit, forever;
         *   - gating on silence sounds right and is unreachable. This is a
         *     DRONE machine. Measured on the owner's own patch, the output
         *     was still above the floor 7.5 s after All Notes Off, so the
         *     gate would simply never open and the save would never happen
         *     -- an automatic save that silently never fires is worse than
         *     none, because it is still believed in.
         *
         * So: SHIFT+PATCH, and the bridge's LOAD. Both are moments the player
         * chose, where a click is the cost of a thing they asked for rather
         * than an ambush in the middle of a take. The erase CANNOT be made
         * interruptible -- it needs XIP off for its full duration and the
         * audio ISR is not RAM-resident -- so the only real lever is WHEN it
         * happens, and that lever now belongs to the player.
         *
         * Nothing is lost quietly: the header carries a '*' (ui.c) for as
         * long as the patch differs from what is in flash. That dot is now
         * the ONLY warning, which is the trade the owner chose knowingly. */
    }
}
