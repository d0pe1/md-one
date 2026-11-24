// SPDX-License-Identifier: GPL-3.0-only
//
// The telemetry frame, rev 6, decoded.
//
// THE FIELD OFFSETS BELOW ARE COPIED FROM tools/fm1_bridge.py, which is the
// proven decoder, which in turn mirrors br_telemetry in bridge.c. They are not
// re-derived here. The frame is APPEND-ONLY by firmware policy, so a longer
// frame than this host knows about is a newer instrument and the leading
// fields still read correctly; a shorter one is an older instrument and the
// trailing groups are simply absent.
//
// The frame carries RAW 24 MHz TICKS and the two numbers needed to divide
// them -- never a percentage of a clock nobody has measured. The percentage
// below uses the SAME integer expression as ui_draw_load in ui.c, so the
// number on this screen and the number on the instrument's screen are the
// same number rather than two estimates that agree.

#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace fm1
{

inline constexpr int kTeleLenRev4 = 106;
inline constexpr int kTeleLenRev5 = 138;
inline constexpr int kTeleLenRev6 = 158;
inline constexpr int kTeleLenRev7 = 169;

// rev 7: WHERE THE MODULATORS ARE, as eleven signed bytes.
//
// Four LFOs, four modulation envelopes, three VCA envelopes -- the SOURCE
// value, before any matrix slot's curve or amount. The device deliberately
// does NOT send what each of the 32 rows is delivering, because this host
// has walked the matrix and can work that out itself: a row's output is
// curve(source) scaled by amount, and the only term it cannot know is the
// source. Eleven numbers instead of thirty-two, and fixed rather than
// growing with the patch.
//
// A byte is 1/256 of the range -- finer than a dot on a 60 px ring can be
// drawn, and far finer than the eye resolves at the rate these arrive.
inline constexpr int kNumLfos    = 4;
inline constexpr int kNumModEnvs = 4;
inline constexpr int kNumVcas    = 3;
inline constexpr int kNumMods    = kNumLfos + kNumModEnvs + kNumVcas;

struct Telemetry
{
    bool valid = false;
    int  rev   = 0;
    int  bodyLength = 0;
    bool hasRev5 = false;   // the gap's witness
    bool hasRev6 = false;   // what a save costs
    bool hasRev7 = false;   // where the modulators are

    std::map<std::string, uint32_t> f;

    // The eleven modulator readings, -128..127, in the device's order:
    // LFO1..4, EN1..4, VCA1..3. Zero and meaningless unless hasRev7.
    //
    // A plain array and not the `f` map the rest of the frame uses: these
    // are read on every repaint of every modulated control, where the map
    // is read once per telemetry arrival for a report. A string lookup per
    // ring per frame is the wrong shape of cost.
    int8_t mods[kNumMods] = {};

    int   lfo    (int n) const { return modAt (n); }
    int   modEnv (int n) const { return modAt (kNumLfos + n); }
    int   vca    (int n) const { return modAt (kNumLfos + kNumModEnvs + n); }

    // As a signed fraction of full scale, which is what a ring wants.
    float modNorm (int i) const { return modAt (i) / 127.0f; }

    int modAt (int i) const
    {
        return (hasRev7 && i >= 0 && i < kNumMods) ? mods[i] : 0;
    }

    uint32_t get (const char* name, uint32_t fallback = 0) const
    {
        auto it = f.find (name);
        return it == f.end() ? fallback : it->second;
    }
    bool has (const char* name) const { return f.find (name) != f.end(); }

    // Load as tenths of a percent of the block's own time budget.
    // 100 * ticks * fs / (frames * ticks_per_us * 1e6), scaled by 10.
    // Returns -1 when the frame does not carry enough to divide.
    int loadTenthsOfPercent (uint32_t ticks, uint32_t frames) const;

    // Ticks as microseconds. ticks / ticks_per_us, no rounding.
    uint32_t ticksToMicros (uint32_t ticks) const;

    // The block's time budget in ticks, for "what is 100 % here".
    uint32_t budgetTicks() const;
};

// Returns an invalid Telemetry when the body is shorter than a rev-4 frame.
Telemetry parseTelemetry (const std::vector<uint8_t>& body);

// platform.c's breadcrumbs, as names. An index in a report is a number
// somebody then has to go and look up.
const char* mainLoopCrumb (uint32_t where);
const char* audioIsrCrumb (uint32_t where);
const char* cpu1State (uint32_t state);

} // namespace fm1
