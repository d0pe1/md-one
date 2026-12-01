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

// One modulator, drawn: hue, name, row count, and a thumbnail of its own
// shape. Defined in Fm1ModPage.cpp and shared by ModPage's strip and by the
// persistent ModRail below, so the two can never drift apart.
class ModChip;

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

    // IS THIS THE MODULATOR HALF? Asked by the shell so it can find the page
    // that knows how to open one, WITHOUT matching on the tab's name -- the
    // same branch this class already takes internally, exposed rather than a
    // second rule that could come to disagree with it.
    bool editsModulators() const;

    // Open one, by name, because something outside picked it. A no-op on the
    // half that has no editor, and on a name this device does not publish.
    void openModulator (const juce::String& name);

    // THE TWO THINGS A CHIP SAYS THAT ARE NOT ITS NAME, factored out because
    // ModRail below says them too. Static, because neither depends on a page:
    // both are questions about the DIRECTORY and the live parameter values,
    // and a rail that computed either its own way would be a second answer
    // waiting to disagree with this one.
    static std::map<juce::String, int>
        rowCountsBySource (const ParameterDirectory&, const ParameterLookup&);

    // A modulator's own shape, drawn from its own parameters into `cell`.
    // `entries` are its directory indices. An empty Path for a source with no
    // shape to show -- DRIFT, VCA, VEL and the rest -- which is honest: there
    // is nothing of theirs to draw.
    static juce::Path thumbFor (const ParameterDirectory&, const ParameterLookup&,
                                const std::vector<int>& entries,
                                juce::Rectangle<float> cell);

private:
    class Row;          // one line of the table: a slot, a run, or the crumb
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
    std::vector<std::unique_ptr<ModChip>> chips;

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

// THE RAIL: THE MODULATORS, ON EVERY PAGE.
//
// docs/PLUGIN_DESIGN.md section 10, step 10's strip, pulled forward because
// step 11 needs something to drag FROM. The owner's words were "on serum the
// modulators are kind of always visible, no matter what you edit, voices,
// mixing, effects" -- and ours were visible on exactly the two tabs that are
// already about modulation, which is the one place you do not need reminding.
//
// IT IS NOT A SECOND ModPage. It owns no editor, no table and no sub-tabs; it
// is fourteen ModChips and nothing else. Clicking one does not edit it here --
// there is no room and no reason -- it asks the shell to go to `MOD` and open
// it, which is one click to the same place the sub-tab would have taken you.
//
// IT BUILDS FROM THE DIRECTORY, NOT FROM A TAB, for the reason ModPage's own
// strip does (see buildStrip): the source enumeration lives on the matrix's
// SOURCE control, and a rail that only saw one tab's groups would publish a
// shorter list of sources than the instrument has. Having no Tab at all makes
// that the only thing it CAN do, which is the right constraint to be under.
//
// THE COUNTS AND THE THUMBNAILS ARE ModPage's, through the two statics above.
// A chip in the rail and the same chip on `MOD` cannot disagree, because
// there is one function behind each of the three things a chip says.
class ModRail final : public juce::Component
{
public:
    ModRail (const ParameterDirectory&, ParameterLookup);
    ~ModRail() override;

    // The directory moved -- an FX TYPE change, or a whole re-walk. Same
    // contract as ModPage::rebuild: everything here holds references into the
    // directory's entries, so it is torn down and rebuilt.
    void rebuild (const ParameterDirectory&);

    // The editor's 8 Hz tick: row counts and shapes follow the device.
    void refresh();

    // No sources published -- a firmware too old to send label sets. The
    // shell asks so it can give the height back to the pages instead.
    bool isEmpty() const;

    // Which modulator the MOD tab currently has open, so the rail can show it
    // held. Empty when the user is anywhere else.
    void setActive (const juce::String& modulator);

    // Clicking a chip. The shell decides what that means; the rail does not
    // know the tab bar exists.
    std::function<void (const juce::String&)> onPick;

    // How tall the rail wants to be at this width -- one row of chips when
    // they fit, wrapping when they do not. The shell asks before it lays out,
    // so the rail never silently eats a page's height.
    int heightFor (int width) const;

    void resized() override;
    void paint (juce::Graphics&) override;

private:
    void build();
    int  flow (int width, bool place);

    ParameterDirectory dir;
    ParameterLookup lookup;
    std::vector<std::unique_ptr<ModChip>> chips;
    juce::String active;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModRail)
};

} // namespace fm1
