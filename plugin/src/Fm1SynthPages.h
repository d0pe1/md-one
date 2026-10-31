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
#include "Fm1ModPage.h"
#include "Fm1Parameter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>

namespace fm1
{

// `ParameterLookup` lives in Fm1ModPage.h, which this header includes for it.

// A titled box of controls.
//
// A GROUP IS SIZED BY WHAT IS IN IT. Four to a row was FM1_KNOBS -- a row here
// was a row of the instrument's own knobs -- and it is still the default a
// group falls back to, but it is a default and not a law: a group of three
// controls that takes a four-wide box wastes a quarter of a row, and a group
// of fifteen that takes a four-wide box wraps into four rows the last of which
// is three-quarters empty. `chooseColumns` picks the grid that leaves the
// fewest empty cells while staying near four, so PITCH is 3x1, EQ is 5x3 and
// SLOTS is still 4x2. The page then caps that against the width it has.
//
// INERT CONTROLS ARE DEMOTED, NOT HIDDEN. An FX slot the loaded effect does
// not use is still a published, automatable VST3 parameter, so it is still
// drawn -- but at a fraction of the footprint, in a compact tail under the
// grid, rather than as a full-size knob that says `S14 (unused)`.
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

    // `demoted` is parallel to `controls` and true where the device declared
    // the control INERT. An empty vector means none of them are.
    void setContent (std::vector<std::unique_ptr<ParamControl>> controls,
                     std::vector<bool> demoted = {});

    // The PAGE owns the cell size and the width budget -- it is the only thing
    // that can see the window -- and the GROUP owns how many columns its own
    // contents want inside that budget.
    void setCellSize (int w, int h);
    void setWidthLimit (int px);

    int  selectedInstance() const { return selector != nullptr ? selector->getSelectedId() - 1 : 0; }
    std::function<void()> onInstanceChanged;

    int preferredWidth() const { return wantW; }
    int preferredHeight() const { return wantH; }

    void paint (juce::Graphics&) override;
    void resized() override;
    void refreshCaptions();

    // The grid a count of controls wants: as few empty cells as possible,
    // as near four wide as that allows, and the shorter of two equals.
    // Exposed because it is the one piece of this file worth testing.
    static int chooseColumns (int count, int cap);

private:
    void regrid();

    const Section section;
    juce::Label titleLabel;
    std::unique_ptr<juce::ComboBox> selector;

    std::vector<std::unique_ptr<ParamControl>> cells;    // the grid, in order
    std::vector<std::unique_ptr<ParamControl>> demotedCells;  // the compact tail

    bool anyRotary = true;
    int cellW = 76, cellH = 72;         // what the page asked for
    int widthLimit = 1000;
    int gridW = 76, gridH = 72;         // what a cell is actually drawn at
    int tinyW = 57, tinyH = 40;
    int columns = 4, gridRows = 1;
    int tinyColumns = 4, tinyRows = 0;
    int wantW = 110, wantH = 110;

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

    // Packs every group at the given cell size into the given width, reports
    // the bounding box the result occupies, and returns the area the groups
    // themselves cover -- so the caller can tell a tight arrangement from a
    // loose one. Called once per rung of the two ladders, and once more to
    // place the arrangement that won.
    //
    // `place` false MEASURES AND TOUCHES NOTHING. Twenty trial packs that each
    // moved sixty-two controls would be four thousand setBounds calls per
    // mouse-move while a window is being dragged; a trial is integer
    // arithmetic over the group metrics and that is all it needs to be.
    long packGroups (int cellW, int cellH, int width, bool place,
                     int& outW, int& outH);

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

// `using MatrixPage = ModPage;` WAS HERE AND IS GONE. It existed for one
// round, because the editor spelled the type while the matrix and the
// modulators shared a tab. The editor now builds `fm1::ModPage` by name for
// both modulation tabs, nothing anywhere spells the old name, and a second
// name for one class is a thing to keep in step for no return.

} // namespace fm1
