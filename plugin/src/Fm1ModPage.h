// SPDX-License-Identifier: GPL-3.0-only
//
// `MOD` AND `MATRIX` -- THE MODULATORS, AND THE ROWS THEY DRIVE.
//
// docs/PLUGIN_DESIGN.md section 5.3. One class builds both tabs, because they
// are two views of one object and the components each needs are a subset of
// the same set. Which it is draws itself out of the Tab it is handed:
//
//   MATRIX   the MD block arrives, so `rows` is populated: the routing table
//            takes the page and the source chips sit under it, lighting up
//            the rows a source drives and saying where that source is edited.
//
//   MOD      the LFO and EN blocks arrive, so `rows` is empty and nothing is
//            drawn for it: the modulator SUB-TABS take the top -- LFO1..LFO4,
//            EN1..EN4, one click each -- the chips for the sources that have
//            no editor sit under them, and the selected modulator's full
//            editor takes the whole of the rest of the page.
//
// THE SUB-TABS ARE WHY THE CHIPS ARE NOT THE NAVIGATION ANY MORE. The strip
// was both the legend and the only way in, so reaching LFO3 meant finding its
// chip among fourteen. Eight of the fourteen now have a tab with their hue,
// their name, their shape and their row count on it, and the strip keeps the
// other six -- which is the half of the strip's job that was never navigation.
//
// When both halves were one tab the table took the page and the editor kept a
// 150 px strip. They are two tabs now, and the drawing gets the room.
//
// WHAT IS NOT NEGOTIABLE, and everything below is subordinate to it:
//
//   ROWS ARE FIXED ADDRESSABLE SLOTS. A row index IS a published VST3
//   parameter triple and a live automation lane in somebody's project. Rows
//   never reorder, never compact, never sort, never renumber. What collapses
//   is the DISPLAY of a run of consecutive EMPTY slots into one spacer naming
//   the range it stands for. That is display state and nothing else.
//
//   ONE DOOR. Every parameter write on this page goes through
//   writeChoice() in Fm1ParamWidgets.h -- beginChangeGesture /
//   setValueNotifyingHost / endChangeGesture -- including the drags on the
//   drawn shapes. The no-runaway proof in PluginProcessor.h rests on there
//   being exactly one path, so a drawing that wrote a parameter its own way
//   would be a second door dressed as a picture.
//
//   NOTHING ANIMATES. Section 9: the plugin receives parameter VALUES, not
//   modulator OUTPUTS. There are no live indicator rings on the chips and
//   there is no running waveform, because a ring that spins at approximately
//   the right rate is worse than no ring -- it gets believed. Each chip
//   carries instead the COUNT OF MATRIX ROWS that modulator drives, which is
//   a fact, and the drawings show SHAPE, not phase.

#pragma once

#include "Fm1Controls.h"
#include "Fm1Layout.h"
#include "Fm1Parameter.h"
#include "Fm1ParameterDirectory.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fm1
{

// Looks a parameter up by address. The page does not own the parameters.
//
// IT LIVES HERE rather than in Fm1SynthPages.h because that header includes
// this one and the two cannot include each other.
using ParameterLookup = std::function<Fm1Parameter* (const Address&)>;

class ModPage final : public juce::Component
{
public:
    ModPage (const Tab&, const ParameterDirectory&, ParameterLookup);
    ~ModPage() override;

    // ONE CLASS, TWO TABS, now that the matrix has its own again. They are
    // the same class because they are two halves of one object: a modulator
    // and the rows it drives. `MATRIX` arrives with the MD block in its Tab
    // and gets the table plus the source chips that select into it; `MOD`
    // arrives with the LFO and EN blocks and gets the sub-tabs, the chips and
    // the inline editor. Each half simply finds the other half's component
    // list empty and does not draw it -- `hasTable()` below is the whole of
    // the branch. The editor decides which tab is which; this class does not
    // need to be told.

    void resized() override;

    // The editor's 8 Hz refresh. Every widget re-reads its parameter -- the
    // panel, an automation lane or another window may have moved it -- and
    // only a change in WHICH slots are filled costs a re-layout, so the table
    // does not move under a hand that is on it.
    void refreshCaptions();

    // The directory moved: an FX TYPE change renamed 64 matrix targets, or
    // the whole set was re-walked. Everything here holds references into the
    // directory's entries, so it is torn down and rebuilt.
    void rebuild (const ParameterDirectory&);

private:
    class Row;          // one line of the table: a slot, a run, or the crumb
    class Chip;         // one modulator in the strip
    class ShapeView;    // the drawn LFO waveform or ADSHR contour
    class ModEditor;    // a chip's full editor: the drawing and its controls
    class Splitter;     // the draggable divide between table and modulators

    void build();
    void buildStrip();
    void selectModulator (const juce::String& name);
    void updateRowCounts();
    std::map<juce::String, int> countBySource() const;
    int  layOutTable (int width);       // returns the canvas height
    int  flowChips (int width, bool place);  // returns the strip's height
    int  layOutTabs (int width, bool place); // returns the sub-tab bar's height

    // Is the routing table on this page at all? It is when the Layout put the
    // matrix block on this tab, and it is not when the matrix has a tab of its
    // own -- in which case everything below the header is the modulators and
    // the splitter, the focus toggle and the table are not drawn.
    bool hasTable() const { return ! rows.empty(); }

    Tab tab;
    ParameterDirectory dir;
    ParameterLookup lookup;

    juce::Label header;
    std::unique_ptr<juce::Button> focusButton;

    juce::Viewport tableView;
    juce::Component tableCanvas;
    std::vector<std::unique_ptr<Row>> rows;

    std::unique_ptr<Splitter> splitter;

    // THE MODULATOR SUB-TABS, and the chip strip they took the navigation
    // from. Every source that HAS an editor -- LFO1..LFO4, EN1..EN4 -- is a
    // sub-tab across the top of the modulator pane, one click each, with the
    // one you are on visibly held down. Every source that has NO editor --
    // DRIFT, VCA, VEL, KEY, RND, RNDQ -- stays a chip in the strip under
    // them, because there is nothing to open and the only thing it has to say
    // is its hue and its row count.
    //
    // That count did not go anywhere: a sub-tab carries it exactly as a chip
    // did, which was the chip's real job. What the chips have stopped being is
    // the ONLY way to reach a modulator.
    juce::Component tabBar;
    juce::Component strip;
    std::vector<std::unique_ptr<Chip>> chips;

    juce::Viewport editorView;
    std::unique_ptr<ModEditor> editor;

    // The controls of every modulator the device described, keyed by the name
    // the device spells it with -- "LFO2", "EN3". Built from the entries, not
    // from a list typed in here, so a firmware that adds a modulator gets a
    // chip and an editor with no edit on this side (section 11).
    struct ModControls
    {
        std::vector<int> entries;           // indices into the directory
        std::vector<Widget> widgets;        // the Layout's choice, parallel
    };
    std::map<juce::String, ModControls> modulators;

    // WHERE A SOURCE WITHOUT AN EDITOR HERE IS EDITED. "VCA" -> "VOICE > VCA
    // ENV", found by running a Layout over this same directory rather than by
    // a sentence typed in here.
    //
    // THE VCA CHIP STAYS IN THE STRIP. It is a member of the device's own
    // MODSRC enumeration and the strip is built from that enumeration; a
    // plugin that dropped it because its controls live on another page would
    // be publishing a shorter list of sources than the instrument has, which
    // is the exact failure the descriptor protocol exists to prevent. So it
    // keeps its chip, its hue and its row count, and says where to go.
    std::map<juce::String, juce::String> modHomes;

    juce::String selected;
    int tableHeight = 0;        // 0 until the first layout sizes it to fit
    bool stripFocusOff = false; // the focus toggle: table takes the whole page

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModPage)
};

} // namespace fm1
