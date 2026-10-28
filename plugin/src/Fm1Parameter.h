// SPDX-License-Identifier: GPL-3.0-only
//
// ONE CONTROL ON THE INSTRUMENT, as a host parameter.
//
// THE ID IS THE ADDRESS. `paramStringId(block, instance, control)` and nothing
// else -- never the position in the walk. See Fm1ParameterDirectory.h for the
// spelling and for the exhaustive proof that no two of the 16777216 possible
// triples can share a VST3 ParamID.
//
// EVERY ONE OF THESE IS DISCRETE, and that is not a policy, it is what the
// instrument is: every control is a uint8 the setter clamps to the
// descriptor's `max`, so a control with max 9 has exactly ten reachable
// values and a control with max 127 has a hundred and twenty-eight. Publishing
// either as a continuous 0..1 float would invite a host to write 0.37 into a
// ten-way switch and then show a value the device can never hold. The step
// count comes from `max`, which the device sent, so a range that changes in a
// firmware revision changes here with no edit.
//
// WHY `max` AND NOT `kind` DECIDES THIS. The descriptor also carries a kind
// byte -- the K_* enum -- and it would be possible to publish the ones that
// name enumerations (MODSRC, MODTGT, LFOMODE, ENTRIG, ONOFF) as choices and
// the rest as numbers. That needs the K_* table mirrored into this plugin, and
// a mirrored table is the one thing this whole protocol was built to avoid: it
// goes stale the moment a kind is inserted, and then every kind after it is
// misread. `max` needs no table, is right for all 494 rather than for a
// remembered subset, and gives the enumerations exactly the step count they
// have. The kind is carried through and shown, but nothing is decided by it.

#pragma once

#include "Fm1ParameterDirectory.h"

#include <juce_audio_processors/juce_audio_processors.h>

namespace fm1
{

class Fm1Parameter final : public juce::RangedAudioParameter
{
public:
    Fm1Parameter (const Address& address, int maxValue, int defaultValue,
                  int kindByte, const juce::String& initialName)
        : juce::RangedAudioParameter (juce::ParameterID (paramStringId (address), 1),
                                      initialName),
          addr (address),
          maxV (juce::jmax (0, maxValue)),
          defV (juce::jlimit (0, juce::jmax (0, maxValue), defaultValue)),
          kind (kindByte),
          // A control whose max is 0 has one reachable value. JUCE cannot
          // normalise a zero-width range, so the published range is widened to
          // 0..1 while every write is still clamped to the real max -- the
          // host sees a switch it cannot move off 0, which is the truth.
          range (0.0f, static_cast<float> (juce::jmax (1, maxValue)), 1.0f),
          current (defV),
          displayed (initialName)
    {
    }

    const Address& address() const noexcept { return addr; }
    int maxValue() const noexcept { return maxV; }
    int kindByte() const noexcept { return kind; }

    // The integer the device holds, which is the only representation that
    // matters. Everything else is JUCE's normalised view of it.
    int intValue() const noexcept { return current.load(); }

    // From the device, or from a project restore. Does NOT notify the host:
    // the caller decides whether this is news to a host or an echo of
    // something it just did.
    void setIntValueQuietly (int v) noexcept
    {
        current.store (juce::jlimit (0, maxV, v));
    }

    // A label moved because an FX channel's TYPE moved. Takes a lock because
    // juce::String is not safe to read while it is being replaced, and a host
    // asks for a name on the message thread at times of its own choosing.
    void setDisplayName (const juce::String& n)
    {
        const juce::ScopedLock sl (nameLock);
        displayed = n;
    }

    juce::String getName (int maximumStringLength) const override
    {
        const juce::ScopedLock sl (nameLock);
        return displayed.substring (0, maximumStringLength);
    }

    const juce::NormalisableRange<float>& getNormalisableRange() const override
    {
        return range;
    }

    float getValue() const override
    {
        return range.convertTo0to1 (static_cast<float> (current.load()));
    }

    void setValue (float newValue) override
    {
        const float denorm = range.convertFrom0to1 (juce::jlimit (0.0f, 1.0f, newValue));
        current.store (juce::jlimit (0, maxV, juce::roundToInt (denorm)));
    }

    float getDefaultValue() const override
    {
        return range.convertTo0to1 (static_cast<float> (defV));
    }

    int getNumSteps() const override { return maxV + 1; }
    bool isDiscrete() const override { return true; }
    bool isBoolean() const override { return maxV == 1; }
    juce::String getLabel() const override { return {}; }

    juce::String getText (float normalised, int maximumStringLength) const override
    {
        const int v = juce::jlimit (0, maxV,
                                    juce::roundToInt (range.convertFrom0to1 (normalised)));
        // A two-value control reads as a switch because that is what it is.
        // Beyond that the device sends no labels for enumeration MEMBERS --
        // only the control's own name -- so this prints the number the
        // instrument holds rather than inventing a word for it.
        juce::String s = (maxV == 1) ? (v ? "On" : "Off") : juce::String (v);
        return maximumStringLength > 0 ? s.substring (0, maximumStringLength) : s;
    }

    float getValueForText (const juce::String& text) const override
    {
        if (maxV == 1)
        {
            const auto t = text.trim().toLowerCase();
            if (t == "on" || t == "true" || t == "yes")
                return range.convertTo0to1 (1.0f);
            if (t == "off" || t == "false" || t == "no")
                return range.convertTo0to1 (0.0f);
        }
        return range.convertTo0to1 (static_cast<float> (
            juce::jlimit (0, maxV, text.getIntValue())));
    }

private:
    const Address addr;
    const int maxV, defV, kind;
    const juce::NormalisableRange<float> range;
    std::atomic<int> current;

    mutable juce::CriticalSection nameLock;
    juce::String displayed;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1Parameter)
};

} // namespace fm1
