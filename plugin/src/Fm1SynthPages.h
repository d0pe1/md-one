// SPDX-License-Identifier: GPL-3.0-only
//
// The tabs, drawn.
//
// A page is built from a fm1::Tab and nothing else, so the whole arrangement
// stays in Fm1Layout.cpp and this file only knows how to put boxes on a
// screen. Re-clustering the instrument is a line there, not an edit here.
//
// CONTROLS ARE BUILT ON DEMAND. 494 live widgets with 494 attachments would
// be a lot of components to keep alive for the sake of the one tab and the
// one voice a person is looking at, so a page builds only what it shows and
// rebuilds when the selection moves. An attachment's construction reads the
// parameter and writes nothing, so rebuilding costs nothing on the wire.

#pragma once

#include "Fm1Controls.h"
#include "Fm1Layout.h"
#include "Fm1Parameter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>

namespace fm1
{

// Looks a parameter up by address. The page does not own the parameters.
using ParameterLookup = std::function<Fm1Parameter* (const Address&)>;

// A titled box of controls, four to a row -- which is FM1_KNOBS, so a row
// here is a row of the instrument's own knobs.
//
// IT WEARS ITS SECTION'S HUE (Section 6): an 8 % wash over bg.group, a 2 px
// fully saturated top edge, the caption at 70 % and the value arcs of the
// controls inside it. There is no border and no rounded cage -- spacing
// separates groups, which is what spacing is for, and a border per group is
// a cage per control. The section is the Layout's answer, never this file's.
class GroupBox final : public juce::Component
{
public:
    GroupBox (const juce::String& title, Section, bool withSelector,
              int instanceCount, const juce::String& noun);

    void setContent (std::vector<std::unique_ptr<ParamControl>> controls);
    int  selectedInstance() const { return selector != nullptr ? selector->getSelectedId() - 1 : 0; }
    std::function<void()> onInstanceChanged;

    int preferredWidth() const;
    int preferredHeight() const;

    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshCaptions();

private:
    const Section section;
    juce::Label titleLabel;
    std::unique_ptr<juce::ComboBox> selector;
    std::vector<std::unique_ptr<ParamControl>> cells;
    int columns = 4;
    int cellHeight = 84;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GroupBox)
};

// A whole tab: the selectors at the top, the group boxes under them, in a
// viewport because some of them will not fit.
class SynthPage final : public juce::Component
{
public:
    SynthPage (const Tab&, const ParameterDirectory&, ParameterLookup);

    void resized() override;
    void refreshCaptions();

    // The directory moved -- an FX label followed a TYPE change, or the whole
    // set was re-walked. Rebuild against it.
    void rebuild (const ParameterDirectory&);

private:
    void layOutGroups();
    void buildControls();

    Tab tab;
    ParameterDirectory dir;
    ParameterLookup lookup;

    juce::Label title;
    std::unique_ptr<juce::ComboBox> voiceSelector;
    std::unique_ptr<juce::ComboBox> instanceSelector;

    juce::Viewport viewport;
    juce::Component canvas;
    std::vector<std::unique_ptr<GroupBox>> boxes;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SynthPage)
};

// THE MODULATION MATRIX. Thirty-two slots of four controls is a table, not a
// wall of a hundred and twenty-eight knobs: one row per slot, the source and
// the target side by side so a routing reads left to right the way it is
// spoken, and the amount as a bar you can compare down the column.
class MatrixPage final : public juce::Component
{
public:
    MatrixPage (const Tab&, const ParameterDirectory&, ParameterLookup);

    void resized() override;
    void refreshCaptions();
    void rebuild (const ParameterDirectory&);

private:
    void build();

    class Row;

    Tab tab;
    ParameterDirectory dir;
    ParameterLookup lookup;

    juce::Label header;
    juce::Viewport viewport;
    juce::Component canvas;
    std::vector<std::unique_ptr<Row>> rows;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (MatrixPage)
};

} // namespace fm1
