// SPDX-License-Identifier: GPL-3.0-only
//
// THE TWO BUGS ABLETON FOUND, reproduced without Ableton.
//
// This is a model of PluginProcessor's device/host loop: the three pieces of
// state it keeps per parameter (deviceValue, the dirty bit, pluginWroteAt),
// the bridge pump, the instrument's 25 ms change scan, the message thread's
// inbox drain, and a host that behaves the way Live behaves when a
// modulation-mode LFO is bound to a parameter. The decisions are not modelled
// -- the model CALLS the real predicates out of src/Fm1Loop.h, so a change to
// the rule changes this test with no edit.
//
// `withFix` selects between the loop as it was (the push side unguarded) and
// the loop as it is. Both tests must FAIL with withFix = false; that is the
// point of them.
//
// To lift into plugin/tests/protocol_selftest.cpp: drop everything above the
// first `static void test...`, add `#include "../src/Fm1Loop.h"`, and call
// testRatchetUnderHostModulation() and testJitterUnderFastPanelSweep() from
// main(). It needs no device, no JUCE and no host.

#include "../src/Fm1Loop.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

static int failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (! (cond)) {                                                        \
            std::printf ("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);     \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

// ---------------------------------------------------------------------------
// The model.
// ---------------------------------------------------------------------------

namespace
{

constexpr int kMax        = 127;    // the control's max, as the descriptor gave it
constexpr int kScanMs     = 25;     // the instrument's change scan (bridge.c)
constexpr int kWireMs     = 5;      // a CHANGE's flight time
constexpr int kPumpMs     = 5;      // a bridge cycle
constexpr int kAutoMs     = 10;     // how often the host re-applies modulation
constexpr int kDrainMs    = 40;     // how often the message thread drains the inbox

// The clock starts here rather than at zero. `pluginWroteAt == 0` means "the
// plugin has never written this control", the same sentinel deviceMoved uses,
// and starting at t = 0 would make the first millisecond of every run look
// like that. juce::Time::getMillisecondCounter() is the system uptime, so in
// the plugin it is never 0 either.
constexpr uint32_t kT0 = 1000;

struct Sim
{
    bool withFix = true;

    // --- the instrument ----------------------------------------------------
    int knob         = 0;           // where the user's hand has the panel control
    int instrument   = 0;           // the byte the device holds
    int lastReported = 0;           // what its change scan last announced
    int ceiling      = kMax;        // what its own setter will actually accept

    // --- the plugin's loop state, for one parameter ------------------------
    int      hostValue       = 0;   // Fm1Parameter::intValue()
    int      deviceValue     = 0;   // the authority
    bool     dirtyBit        = false;
    uint32_t pluginWroteAtMs = 0;

    // --- the host ----------------------------------------------------------
    //
    // Live, modulation mode. The parameter has a BASE; the modulator adds its
    // depth on top; and a host-visible write from the plugin (performEdit)
    // moves the BASE. That last sentence is the whole bug.
    bool modulating = false;
    int  base       = 0;
    int  depthMax   = 0;

    // --- the queues --------------------------------------------------------
    struct InFlight { uint32_t dueMs; int value; };
    struct Arrival  { int value; bool fromChange; };
    std::vector<InFlight> wire;
    std::vector<Arrival>  inbox;

    // --- counters and trajectories -----------------------------------------
    int writes = 0, echoes = 0, heldWhileWriting = 0, heldStale = 0, pushes = 0;
    std::vector<int> baseTrack, hostTrack, instrumentTrack;

    static int clamp (int v) { return std::max (0, std::min (kMax, v)); }

    // A unipolar modulator, which is what Live's modulation mode is: the
    // depth is added to the base, never subtracted. It is why the owner saw
    // the point of origin walk UP and not wander.
    int depthAt (uint32_t t) const
    {
        const double phase = 2.0 * 3.14159265358979 * 2.0 * (double) t / 1000.0;
        return (int) std::lround ((double) depthMax * 0.5 * (1.0 + std::sin (phase)));
    }

    void step (uint32_t t)
    {
        // 1. the host re-applies its modulation on top of the base
        if (modulating && t % kAutoMs == 0)
        {
            const int v = clamp (base + depthAt (t));
            if (v != hostValue) { hostValue = v; dirtyBit = true; }
        }

        // 2. the bridge pump
        if (t % kPumpMs == 0 && dirtyBit)
        {
            dirtyBit = false;
            if (fm1::hostValueNeedsWriting (hostValue, deviceValue))
            {
                const int wanted = clamp (hostValue);
                instrument      = std::min (wanted, ceiling);
                deviceValue     = instrument;
                pluginWroteAtMs = t;        // set on a real write and nowhere else
                ++writes;

                // THE CORRECTIONS PATH. The instrument refused the write and
                // the host has to learn what it is actually holding. NOT a 45
                // CHANGE, so neither the echo window nor the staleness test
                // may touch it -- which is the invariant this fix most risks
                // breaking, and why testClampStillReachesHost exists.
                if (instrument != wanted)
                    inbox.push_back ({ instrument, false });
            }
            else
            {
                ++echoes;
            }
        }

        // 3. the instrument's change scan
        if (t % kScanMs == 0 && instrument != lastReported)
        {
            wire.push_back ({ t + kWireMs, instrument });
            lastReported = instrument;
        }

        // 4. a 45 CHANGE lands on the bridge thread (deviceValueArrived)
        for (size_t k = 0; k < wire.size();)
        {
            if (wire[k].dueMs > t) { ++k; continue; }
            const int v = wire[k].value;
            wire.erase (wire.begin() + (std::ptrdiff_t) k);

            deviceValue = v;                // the authority moves unconditionally

            if (withFix && ! fm1::deviceChangeIsNews (t, pluginWroteAtMs))
            {
                ++heldWhileWriting;         // the tail of our own writing
                continue;
            }
            inbox.push_back ({ v, true });
        }

        // 5. the message thread (handleAsyncUpdate)
        if (t % kDrainMs == 0 && ! inbox.empty())
        {
            auto work = inbox;
            inbox.clear();
            for (const auto& w : work)
            {
                if (hostValue == w.value)
                    continue;               // already there
                if (withFix && w.fromChange
                    && ! fm1::deviceValueStillCurrent (w.value, deviceValue))
                {
                    ++heldStale;            // the panel has moved past this one
                    continue;
                }
                if (dirtyBit)
                    continue;               // the host has moved on

                // THE PUSH -- setValueNotifyingHost. In Live this is
                // performEdit, which moves the base, and JUCE notifies our
                // own listener synchronously, which raises the dirty bit.
                hostValue = w.value;
                base      = w.value;
                dirtyBit  = true;
                ++pushes;
            }
        }

        baseTrack.push_back (base);
        hostTrack.push_back (hostValue);
        instrumentTrack.push_back (instrument);
    }
};

int backwardsSteps (const std::vector<int>& v)
{
    int n = 0;
    for (size_t i = 1; i < v.size(); ++i)
        if (v[i] < v[i - 1])
            ++n;
    return n;
}

} // namespace

// ---------------------------------------------------------------------------
// 1. THE RATCHET. An LFO in modulation mode on one parameter. Nobody touches
//    the panel at all. The base must not move.
// ---------------------------------------------------------------------------

static void runRatchet (bool withFix, const char* label)
{
    Sim s;
    s.withFix    = withFix;
    s.modulating = true;
    s.base = s.hostValue = s.deviceValue = s.instrument = s.lastReported = s.knob = 40;
    s.depthMax   = 10;

    for (uint32_t t = kT0; t < kT0 + 5000; ++t)
        s.step (t);

    std::printf ("  %-10s base 40 -> %-3d (peak %d)   pushes %-4d writes %-5d"
                 "  held: writing %-4d stale %d\n",
                 label, s.base,
                 *std::max_element (s.baseTrack.begin(), s.baseTrack.end()),
                 s.pushes, s.writes, s.heldWhileWriting, s.heldStale);

    // Where it got to, a second at a time, so a climb is visible and not just
    // asserted.
    std::printf ("             base at 0..5 s:");
    for (int sec = 0; sec <= 4; ++sec)
        std::printf (" %d", s.baseTrack[(size_t) sec * 1000]);
    std::printf (" %d\n", s.baseTrack.back());

    // THE ASSERTION. The base is the point of origin the owner watched walk
    // into the high frequencies. A modulator moves the value around it; it
    // does not move IT.
    CHECK (s.base == 40);
    CHECK (*std::max_element (s.baseTrack.begin(), s.baseTrack.end()) == 40);

    // And the bridge still did its job: the instrument followed the LFO.
    const int lo = *std::min_element (s.instrumentTrack.begin(), s.instrumentTrack.end());
    const int hi = *std::max_element (s.instrumentTrack.begin(), s.instrumentTrack.end());
    CHECK (lo == 40 && hi == 50);       // base .. base + depth, and no further
    CHECK (s.writes > 100);             // the host lane really is driving it
}

static void testRatchetUnderHostModulation()
{
    std::printf ("RATCHET -- Live, modulation-mode LFO, depth 10, base 40, 5 s\n");
    runRatchet (true, "with fix");
}

// ---------------------------------------------------------------------------
// 2. THE JITTER. A fast panel sweep and no host automation whatsoever. The
//    host must end where the device ended, with no backwards step on either
//    side of the cable, and the plugin must not have written anything.
// ---------------------------------------------------------------------------

static void runJitter (bool withFix, const char* label)
{
    Sim s;
    s.withFix    = withFix;
    s.modulating = false;
    s.base = s.hostValue = s.deviceValue = s.instrument = s.lastReported = s.knob = 30;

    for (uint32_t t = kT0; t < kT0 + 1500; ++t)
    {
        // The hand: 30 -> 80 at one detent every 8 ms, which is a fast sweep
        // and well inside what the panel encoder can do.
        if (t >= kT0 + 100 && t <= kT0 + 300 && (t - kT0 - 100) % 8 == 0 && s.knob < 80)
        {
            s.knob += 2;
            s.instrument = s.knob;      // the panel sets the byte directly
        }
        s.step (t);
    }

    std::printf ("  %-10s host ends %-3d  device ends %-3d   backwards: host %-3d"
                 " device %-3d   writes %-3d  held: writing %-3d stale %d\n",
                 label, s.hostValue, s.instrument,
                 backwardsSteps (s.hostTrack), backwardsSteps (s.instrumentTrack),
                 s.writes, s.heldWhileWriting, s.heldStale);

    CHECK (s.hostValue == 80);                      // the host learned the sweep
    CHECK (s.instrument == 80);                     // and nothing dragged the panel
    CHECK (backwardsSteps (s.hostTrack) == 0);      // no step back under the finger
    CHECK (backwardsSteps (s.instrumentTrack) == 0);
    CHECK (s.writes == 0);                          // a panel sweep writes nothing
}

static void testJitterUnderFastPanelSweep()
{
    std::printf ("JITTER -- panel sweep 30 -> 80, one detent per 8 ms, no automation\n");
    runJitter (true, "with fix");
}

// ---------------------------------------------------------------------------
// 3. THE CLAMP. A host lane drives the parameter past what the instrument's
//    own setter will take, WHILE the echo window is wide open because the
//    lane is writing continuously. The host must still learn the clamped
//    value: that is the corrections path, and it is not an echo.
// ---------------------------------------------------------------------------

static void runClamp (bool withFix, const char* label)
{
    Sim s;
    s.withFix    = withFix;
    s.modulating = true;
    s.base = s.hostValue = s.deviceValue = s.instrument = s.lastReported = s.knob = 95;
    s.depthMax   = 20;          // asks for 95..115
    s.ceiling    = 100;         // the instrument will take 100 and no more

    for (uint32_t t = kT0; t < kT0 + 3000; ++t)
        s.step (t);

    const int hostPeak = *std::max_element (s.hostTrack.begin(), s.hostTrack.end());
    std::printf ("  %-10s host peak %-3d  device peak %-3d   writes %-4d"
                 "  held: writing %-4d stale %d\n",
                 label, hostPeak,
                 *std::max_element (s.instrumentTrack.begin(), s.instrumentTrack.end()),
                 s.writes, s.heldWhileWriting, s.heldStale);

    // The host was told about the refusal...
    CHECK (std::find (s.hostTrack.begin(), s.hostTrack.end(), 100) != s.hostTrack.end());
    // ...and the instrument never pretended to hold more than it can.
    CHECK (*std::max_element (s.instrumentTrack.begin(), s.instrumentTrack.end()) == 100);
}

static void testClampStillReachesHost()
{
    std::printf ("CLAMP -- host lane asks for 115 on a control the device stops at 100\n");
    runClamp (true, "with fix");
}

// ---------------------------------------------------------------------------
// 4. THE RECALL, and whether adoptPatch's `true` is the bug its own comment
//    says it is.
//
//    A recall puts a patch into the plugin and DOES NOT SEND IT. The whole
//    policy is one sentence in PluginProcessor.h: "a LOAD rewrites every
//    parameter on an instrument the owner may be playing". Sending is one
//    button.
//
//    adoptPatch calls syncParametersToPatch (p, TRUE), which sets deviceValue
//    to the RECALLED value and then moves the host parameter to the same
//    number. So host == deviceValue everywhere and the pump sends nothing --
//    which is how the policy is actually implemented. Its comment claims
//    deviceValue is left alone; that is the FALSE column below, and it fires
//    one PARAM_SET per differing control at an instrument nobody touched.
//
//    This models many controls rather than one, because that is where the
//    difference shows. No timing, no wire: a recall and then pump cycles.
// ---------------------------------------------------------------------------

struct Recall
{
    static constexpr int kN = 8;

    int instrument[kN] {};          // what the device really holds
    int hostValue[kN] {};
    int deviceValue[kN] {};
    bool dirtyBit[kN] {};
    int writes = 0, echoes = 0;

    void startInSync (const int (&d)[kN])
    {
        for (int i = 0; i < kN; ++i)
            instrument[i] = hostValue[i] = deviceValue[i] = d[i];
    }

    // syncParametersToPatch + the message thread's push, as one step.
    void recall (const int (&patch)[kN], bool alsoAdoptAsDeviceValue)
    {
        for (int i = 0; i < kN; ++i)
        {
            if (alsoAdoptAsDeviceValue)
                deviceValue[i] = patch[i];
            if (hostValue[i] != patch[i])
            {
                hostValue[i] = patch[i];    // setValueNotifyingHost...
                dirtyBit[i]  = true;        // ...and the listener it calls back
            }
        }
    }

    void moveHostControl (int i, int v)
    {
        if (hostValue[i] != v) { hostValue[i] = v; dirtyBit[i] = true; }
    }

    void pump()
    {
        for (int i = 0; i < kN; ++i)
        {
            if (! dirtyBit[i])
                continue;
            dirtyBit[i] = false;
            if (fm1::hostValueNeedsWriting (hostValue[i], deviceValue[i]))
            {
                instrument[i]  = hostValue[i];
                deviceValue[i] = hostValue[i];
                ++writes;
            }
            else
            {
                ++echoes;
            }
        }
    }
};

static void testRecallHoldsAndDoesNotSend()
{
    const int onDevice[Recall::kN] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    const int recalled[Recall::kN] = { 11, 20, 33, 40, 55, 60, 77, 80 };
    int differing = 0;
    for (int i = 0; i < Recall::kN; ++i)
        differing += (onDevice[i] != recalled[i]) ? 1 : 0;

    std::printf ("RECALL -- 8 controls, %d of them differ from what the device holds\n",
                 differing);

    // --- the code as it is: syncParametersToPatch (p, TRUE) ----------------
    {
        Recall r;
        r.startInSync (onDevice);
        r.recall (recalled, true);
        for (int c = 0; c < 4; ++c)
            r.pump();

        std::printf ("  adopt=true   writes %-2d  echoes %-2d   (the Hold policy: "
                     "a recall sends nothing)\n", r.writes, r.echoes);
        CHECK (r.writes == 0);              // NOT ONE byte went to the instrument
        CHECK (r.echoes == differing);      // and every raised bit was swallowed
        for (int i = 0; i < Recall::kN; ++i)
            CHECK (r.instrument[i] == onDevice[i]);     // the device is untouched

        // THE PREDICTION, tested. "Moving a control to the value the
        // instrument actually holds would send nothing." It does send: after
        // the recall deviceValue holds the RECALLED number, so asking for the
        // instrument's own number is a disagreement, not an echo.
        r.moveHostControl (0, onDevice[0]);             // 11 -> back to 10
        r.pump();
        CHECK (r.writes == 1);
        CHECK (r.instrument[0] == onDevice[0]);

        // What IS true, and is the policy rather than a bug: a control still
        // sitting at its recalled value has nothing to be dragged to, so it
        // cannot reach the instrument until Send does it.
        r.moveHostControl (2, recalled[2]);             // already 33
        r.pump();
        CHECK (r.writes == 1);                          // still one. Nothing new.
        CHECK (r.instrument[2] == onDevice[2]);         // 30, not 33
    }

    // --- what the comment describes: syncParametersToPatch (p, FALSE) ------
    {
        Recall r;
        r.startInSync (onDevice);
        r.recall (recalled, false);
        for (int c = 0; c < 4; ++c)
            r.pump();

        std::printf ("  adopt=false  writes %-2d  echoes %-2d   (a recall would rewrite "
                     "the instrument unasked)\n", r.writes, r.echoes);

        // THIS IS THE REGRESSION the comment would introduce: a recall becomes
        // a send. Asserted so the test fails loudly if anyone "fixes" the call
        // to match the comment.
        CHECK (r.writes == differing);
        CHECK (r.instrument[0] == recalled[0]);         // the device moved. Nobody asked.
    }
}

// ---------------------------------------------------------------------------

int main (int argc, char** argv)
{
    const bool showBroken = argc > 1 && std::string (argv[1]) == "--broken";

    if (showBroken)
    {
        std::printf ("=== THE LOOP AS IT WAS (push side unguarded) ===\n");
        std::printf ("RATCHET -- Live, modulation-mode LFO, depth 10, base 40, 5 s\n");
        runRatchet (false, "no fix");
        std::printf ("JITTER -- panel sweep 30 -> 80, one detent per 8 ms, no automation\n");
        runJitter (false, "no fix");
        std::printf ("CLAMP -- host lane asks for 115 on a control the device stops at 100\n");
        runClamp (false, "no fix");
        std::printf ("\n%d failing check(s) -- which is the bug.\n\n", failures);
        failures = 0;
    }

    std::printf ("=== THE LOOP AS IT IS ===\n");
    testRatchetUnderHostModulation();
    testJitterUnderFastPanelSweep();
    testClampStillReachesHost();
    testRecallHoldsAndDoesNotSend();

    std::printf ("\n%s (%d failure%s)\n", failures == 0 ? "PASS" : "FAIL",
                 failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
