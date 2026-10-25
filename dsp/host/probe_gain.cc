/* SPDX-License-Identifier: MIT
 *
 * Where the level goes.
 *
 * The instrument measured -29 dBFS in a DAW with one voice sounding and
 * every level control at maximum. That reading is the whole path end to end
 * -- engine, DAC, jack, mixer preamp, converter -- so it cannot say which
 * stage lost it. This asks the engine alone, with nothing else in the way.
 *
 * Each case reports the peak AND the RMS of what the engine hands the
 * platform, in dBFS of Q15. Two things happen to it there (platform.c): the
 * physical MASTER knob scales it in Q12, and it is shifted left by 7 on the
 * way to the DAC -- half of 24-bit full scale, so the ANALOGUE output is
 * 6 dB below every number here. That shift is inherited from Dinghy and is
 * not ours to change casually. The USB tap is taken BEFORE it, so a DAW
 * recording over USB sees these numbers exactly, times the knob.
 *
 * What this measured: nothing in the instrument could make it louder. The
 * engine reads G_MASTER 127 as unity, and the knob is a 10-bit ADC squared
 * into Q12, maximum 4088 -- also unity. Two volume controls, both of which
 * only go down. G_GAIN, at the bottom of this file, is the one that goes up.
 */
#include "../engine/fm1_drone.h"

#include <stdio.h>
#include <math.h>

#define SR    44100u
#define BLOCK 256u

using namespace fm1;

static double db(int32_t peak)
{
    return peak <= 0 ? -999.0 : 20.0 * log10((double)peak / 32767.0);
}

/* Peak AND RMS: a drone that peaks at -6 and sits at -26 is still a quiet
 * recording, and peak alone cannot say that. */
struct Level { int32_t peak; double rms; };

/* One second, peak of both channels. Render ADDS, so the block is cleared
 * each time round -- exactly what the audio ISR does. */
static Level run(Drone &d, uint32_t secs = 1u)
{
    int16_t buf[BLOCK * 2u];
    Level   l = { 0, 0.0 };
    double  acc = 0.0;
    uint32_t n = 0;

    for (uint32_t f = 0; f < SR * secs; f += BLOCK) {
        for (uint32_t i = 0; i < BLOCK * 2u; i++) buf[i] = 0;
        d.Render(buf, BLOCK);
        for (uint32_t i = 0; i < BLOCK * 2u; i++) {
            double s = (double)buf[i];
            int32_t a = buf[i] < 0 ? -(int32_t)buf[i] : (int32_t)buf[i];
            if (a > l.peak) l.peak = a;
            acc += s * s;
            n++;
        }
    }
    l.rms = n ? sqrt(acc / (double)n) : 0.0;
    return l;
}

/* A voice with every gain control wide open and nothing in its way: no comb,
 * no drive, filters passing. The loudest this engine can legitimately be
 * asked to be from one oscillator. */
static void bare(Drone &d, uint8_t v, uint8_t shape, uint8_t pan)
{
    d.SetParam(v, P_SHAPE,  shape);
    d.SetParam(v, P_TIMBRE, 64);
    d.SetParam(v, P_COLOR,  64);
    d.SetParam(v, P_LEVEL,  127);
    d.SetParam(v, P_PAN,    pan);
    d.NoteOn(v, 45);
}

static void report(const char *what, const Level &l)
{
    printf("  %-32s peak %6d  %7.1f dBFS   rms %7.1f dBFS\n",
           what, l.peak, db(l.peak), 20.0 * log10(l.rms / 32767.0));
}

static void one(const char *what, uint8_t shape, uint8_t pan, int voices)
{
    Drone d;
    d.Init();
    for (int v = 0; v < voices; v++) bare(d, (uint8_t)v, shape, pan);
    for (int v = voices; v < FM1_VOICES; v++) d.SetGate((uint8_t)v, 0);
    d.SnapParams();
    report(what, run(d));
}

/* --- the realistic case ---------------------------------------------------
 *
 * The three voices of the `drift` preset (host/render_drone.cc), which is
 * what the owner actually records. Levels are the preset's own: 104, 72, 58
 * of 127, not the 127 the bare cases use. */
struct VS { uint8_t note, shape, timbre, color, detune, drate, fm, ctune, cfb, cmix, lvl, pan; };
static const VS kDrift[3] = {
    { 29, braids::MACRO_OSC_SHAPE_TRIPLE_SAW,   70, 64, 64, 14, 46, 64,  40, 30, 104, 26 },
    { 43, braids::MACRO_OSC_SHAPE_HARMONICS,    46, 80, 60, 22, 66, 52,  74, 56,  72, 46 },
    { 55, braids::MACRO_OSC_SHAPE_TRIPLE_SINE,  40, 64, 66,  8, 38, 40,  96, 72,  58, 86 },
};

static void drift(const char *what, uint8_t master, int level_max, uint8_t gain = 0)
{
    Drone d;
    d.Init();
    d.SetGlobal(G_SPREAD, 24);
    d.SetGlobal(G_MASTER, master);
    d.SetGlobal(G_GAIN,   gain);
    for (uint8_t i = 0; i < 3u && i < FM1_VOICES; i++) {
        const VS &s = kDrift[i];
        d.SetParam(i, P_SHAPE, s.shape);      d.SetParam(i, P_TIMBRE, s.timbre);
        d.SetParam(i, P_COLOR, s.color);      d.SetParam(i, P_DETUNE, s.detune);
        d.SetParam(i, P_DRIFT_RATE, s.drate); d.SetParam(i, P_FM, s.fm);
        d.SetParam(i, P_SL(0, P_SL_TYPE), SL_COMB);
        d.SetParam(i, P_F1_CUT, s.ctune);
        d.SetParam(i, P_SL(0, P_SL_P2),  s.cfb);
        d.SetParam(i, P_SL(0, P_SL_MIX), s.cmix);
        d.SetParam(i, P_LEVEL, level_max ? 127 : s.lvl);
        d.SetParam(i, P_PAN,   s.pan);
        d.NoteOn(i, s.note);
    }
    d.SnapParams();
    report(what, run(d, 4u));
}

int main(void)
{
    printf("engine output, Q15 full scale = 32767\n");
    printf("the USB tap in platform.c reads THIS, before the <<7 to the DAC\n\n");

    printf("one voice, LEVEL 127, G_MASTER 127 (unity):\n");
    one("CSAW, centre pan",     braids::MACRO_OSC_SHAPE_CSAW,         64, 1);
    one("CSAW, hard left",      braids::MACRO_OSC_SHAPE_CSAW,          0, 1);
    one("TRIPLE_SAW, centre",   braids::MACRO_OSC_SHAPE_TRIPLE_SAW,   64, 1);
    one("TRIPLE_SINE, centre",  braids::MACRO_OSC_SHAPE_TRIPLE_SINE,  64, 1);

    printf("\nfour voices, LEVEL 127, all centre:\n");
    one("CSAW x4",              braids::MACRO_OSC_SHAPE_CSAW,         64, 4);

    printf("\nthe `drift` preset -- what actually gets recorded:\n");
    drift("as voiced, G_MASTER 100 (default)",  100, 0);
    drift("as voiced, G_MASTER 127 (max)",      127, 0);
    drift("every LEVEL 127, G_MASTER 127",      127, 1);

    printf("\nthe same preset with OUT GAIN (0 = unity, 127 = +12.0 dB):\n");
    drift("as voiced, OUT GAIN 0",              100, 0,   0);
    drift("as voiced, OUT GAIN 32  (+3.0 dB)",  100, 0,  32);
    drift("as voiced, OUT GAIN 64  (+6.0 dB)",  100, 0,  64);
    drift("as voiced, OUT GAIN 96  (+9.1 dB)",  100, 0,  96);
    drift("as voiced, OUT GAIN 127 (+12.0 dB)", 100, 0, 127);

    return 0;
}
