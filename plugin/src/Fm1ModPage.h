// SPDX-License-Identifier: GPL-3.0-only
//
// `MOD` -- THE MATRIX AND THE MODULATORS, ONE SCREEN.
//
// docs/PLUGIN_DESIGN.md section 5.3, and it is step 6 of section 10: the
// routing table on top, a draggable splitter, the modulator chip strip under
// it, and the selected modulator's FULL editor inline beneath that. You pick
// the modulator, edit it, and can still see the row you are assigning it
// into. Splitting those two across two tabs is menu diving performed with a
// mouse, which is the exact weakness the instrument's own panel is being
// redesigned to remove -- so the plugin must not reproduce it in a window
// four times the size.
//
// THE TAB THIS IS. `MATRIX` is gone as a tab (section 3's net: five tabs,
// PATCH / VOICE / MOD / FX / MIX). Fm1Layout.cpp's MD rules now name `MOD`,
// so the LFO block, the EN block and the 32 matrix slots arrive here as one
// Tab and this page is what the editor builds for it.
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
// IT LIVES HERE rather than in Fm1SynthPages.h because that header now
// includes this one -- it carries the `using MatrixPage = ModPage;` alias
// PluginEditor still spells -- and the two cannot include each other.
using ParameterLookup = std::function<Fm1Parameter* (const Address&)>;

class ModPage final : public juce::Component
{
public:
    ModPage (const Tab&, const ParameterDirectory&, ParameterLookup);
    ~ModPage() override;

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
    int  layOutTable (int width);       // returns the canvas height
    int  flowChips (int width, bool place);  // returns the strip's height

    Tab tab;
    ParameterDirectory dir;
    ParameterLookup lookup;

    juce::Label header;
    std::unique_ptr<juce::Button> focusButton;

    juce::Viewport tableView;
    juce::Component tableCanvas;
    std::vector<std::unique_ptr<Row>> rows;

    std::unique_ptr<Splitter> splitter;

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

    juce::String selected;
    int tableHeight = 0;        // 0 until the first layout sizes it to fit
    bool stripFocusOff = false; // the focus toggle: table takes the whole page

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModPage)
};

} // namespace fm1
