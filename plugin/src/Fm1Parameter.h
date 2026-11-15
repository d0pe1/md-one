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
//
// --- WHAT THE BOX SAYS, AND WHAT IT ACCEPTS ---------------------------------
//
// THE VST3 VALUE IS STILL THE RAW 0..max. Nothing below changes the published
// range, the step count, the ParamID or the number a host writes into its
// automation lane. getText and getValueForText are PRESENTATION, and they are
// the only two methods a host uses to turn that integer into words and back.
//
// Three layers, in order, each one falling through to the next:
//
//   the label set   an enumeration reads as the device's own word for the
//                   member -- "TRIPLE SAW", "FX1 FEEDBK".
//   the value set   a scalar reads as its real value -- "1.2 kHz", "540 ms",
//                   "-12 ct" -- from the numbers the DEVICE sent for its own
//                   knob positions. Never computed here; see Fm1Value.h.
//   the integer     what this plugin showed before either existed, and what an
//                   older instrument still shows, because it is the only
//                   thing that is certainly true.
//
// TYPING TAKES THE SAME THREE. "1.2 kHz" parses back to the nearest position,
// so a box you can read is a box you can edit; a number out of what the knob
// can reach lands on the nearest end and the box immediately re-reads as that,
// which says what happened better than an error would. "#64" still addresses
// the raw position, because the uint8 is what the instrument actually holds.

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
        const juce::ScopedLock sl (textLock);
        displayed = n;
    }

    // THE ENUMERATION'S WORDS and THE SCALAR'S NUMBERS, both of which a
    // re-walk can move under a host that is asking for text at the same
    // moment -- so both live behind the same lock as the name. A shared_ptr
    // is swapped, never the table it points at, so a getText() that took the
    // pointer a microsecond ago keeps reading a consistent snapshot.
    // Returns whether a word actually moved. A dynamic set is re-read every
    // time a TYPE moves and most of those re-reads find the same words; a
    // caller that rebuilt its drop-downs on every one of them would be
    // rebuilding for nothing.
    bool setEnumLabels (std::vector<std::string> labels)
    {
        auto next = std::make_shared<const std::vector<std::string>> (std::move (labels));
        const juce::ScopedLock sl (textLock);
        // NO WORDS AND STILL NO WORDS IS NOT A MOVE. Every control is offered
        // its list on every refresh, including the four hundred and some that
        // have none, so "there was no list and there still is not" has to
        // answer false -- otherwise the first refresh of a session would
        // report the whole instrument as renamed and rebuild every page.
        const bool moved = words == nullptr ? ! next->empty() : *words != *next;
        words = std::move (next);
        return moved;
    }

    // A SERIAL AND NOT A GENERATION COUNT, and the distinction decides what a
    // caller is allowed to do about it. A LABEL moving means a drop-down's
    // items are wrong, and items are filled when a widget is built, so that
    // needs the page rebuilt. A VALUE moving means only that this box should
    // read a different number -- which getText already does, from here -- so
    // rebuilding would be destroying the widget under the hand that is
    // dragging ROOM, which is exactly the knob whose moves cause this.
    void setValueSet (std::shared_ptr<const ValueSet> set)
    {
        {
            const juce::ScopedLock sl (textLock);
            if (numbers == set)
                return;
            numbers = std::move (set);
        }
        valuesSerial.fetch_add (1);
    }

    int valueSetSerial() const noexcept { return valuesSerial.load(); }

    bool hasValueSet() const
    {
        const juce::ScopedLock sl (textLock);
        return numbers != nullptr && ! numbers->empty();
    }

    // "13 Hz .. 19.9 kHz", or empty. For a tooltip beside the raw 0..max.
    juce::String valueRangeText() const
    {
        std::shared_ptr<const ValueSet> n;
        {
            const juce::ScopedLock sl (textLock);
            n = numbers;
        }
        return n == nullptr ? juce::String() : juce::String (n->rangeText());
    }

    juce::String getName (int maximumStringLength) const override
    {
        const juce::ScopedLock sl (textLock);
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

        std::shared_ptr<const std::vector<std::string>> w;
        std::shared_ptr<const ValueSet> n;
        {
            const juce::ScopedLock sl (textLock);
            w = words;
            n = numbers;
        }

        juce::String s;
        if (w != nullptr && v >= 0 && v < static_cast<int> (w->size()))
            s = juce::String ((*w)[static_cast<size_t> (v)]);
        else if (n != nullptr && n->has (v))
            s = juce::String (n->textFor (v));
        else if (maxV == 1)
            s = v ? "On" : "Off";       // a two-value control is a switch
        else
            s = juce::String (v);       // the integer, which is always true

        return maximumStringLength > 0 ? s.substring (0, maximumStringLength) : s;
    }

    float getValueForText (const juce::String& text) const override
    {
        std::shared_ptr<const std::vector<std::string>> w;
        std::shared_ptr<const ValueSet> n;
        {
            const juce::ScopedLock sl (textLock);
            w = words;
            n = numbers;
        }

        const auto trimmed = text.trim();

        // A MEMBER NAME, matched before anything numeric. "S" is a curve
        // shape, not a second; "ON" is a position, not a failed number.
        if (w != nullptr)
            for (size_t i = 0; i < w->size() && i <= static_cast<size_t> (maxV); ++i)
                if (trimmed.equalsIgnoreCase (juce::String ((*w)[i])))
                    return range.convertTo0to1 (static_cast<float> (i));

        if (maxV == 1)
        {
            const auto t = trimmed.toLowerCase();
            if (t == "on" || t == "true" || t == "yes")
                return range.convertTo0to1 (1.0f);
            if (t == "off" || t == "false" || t == "no")
                return range.convertTo0to1 (0.0f);
        }

        // THE REAL UNIT. "1.2 kHz" lands on the knob position nearest 1.2 kHz;
        // a bare number is read in whatever unit the box is currently showing,
        // so retyping what you can see works; "#64" addresses the raw
        // position. Anything out of reach lands on the nearest end -- see the
        // argument in Fm1Value.h -- and anything that is not a number at all
        // leaves the parameter exactly where it was.
        if (n != nullptr && ! n->empty())
        {
            bool ok = false, clamped = false;
            const int pos = n->positionFor (trimmed.toStdString(), current.load(),
                                            ok, clamped);
            juce::ignoreUnused (clamped);
            if (ok)
                return range.convertTo0to1 (
                    static_cast<float> (juce::jlimit (0, maxV, pos)));
            return range.convertTo0to1 (static_cast<float> (current.load()));
        }

        return range.convertTo0to1 (static_cast<float> (
            juce::jlimit (0, maxV, trimmed.getIntValue())));
    }

private:
    const Address addr;
    const int maxV, defV, kind;
    const juce::NormalisableRange<float> range;
    std::atomic<int> current;

    mutable juce::CriticalSection textLock;
    juce::String displayed;
    std::shared_ptr<const std::vector<std::string>> words;
    std::shared_ptr<const ValueSet> numbers;
    std::atomic<int> valuesSerial { 0 };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1Parameter)
};

} // namespace fm1
