// SPDX-License-Identifier: GPL-3.0-only
//
// MD-One Bridge -- the window.
//
// Everything on screen is read from one snapshot per repaint, taken under the
// bridge's lock, so the UI can never see half of an update. No control here
// writes to the instrument except the three that say they do.
//
// --- THE CONNECTION STRIP (docs/PLUGIN_DESIGN.md §4) ------------------------
//
// The strip is permanent and it is the whole difference between a control
// panel and a bridge. There is a second instrument on the other end of a
// cable; a window that does not say so, continuously, is lying by omission.
// So the four facts that decide whether what you are looking at is true live
// on the face and are never behind a tab:
//
//   * which of LIVE / OFFLINE / BUSY / MISMATCH the cable is in;
//   * whether the project is FOLLOWING the device or HOLDING its own patch,
//     as two words you can read without clicking -- §4 is emphatic that this
//     is "the most consequential switch in the plugin" and that a checkbox
//     with an invisible consequence is how people lose patches;
//   * the HELD bar, which is the state where the plugin and the instrument
//     are knowingly telling two different stories;
//   * one health dot, and never a graph that moves on its own (§12.11).
//
// Device, Telemetry and All-parameters are plugin utilities rather than
// instrument pages, so §3 moves them off the tab bar into a drawer that the
// strip's gear opens. The health dot opens it on Telemetry.
//
// THE LIBRARIAN IS NOT ONE OF THEM AND IS A TAB. §3 swept it into the drawer
// with the other three; the first real session with the plugin reversed that
// for this one page, and the reason it is right is that the other three are
// things you open when you want to know how the plugin is doing, and the
// library is where the work goes. A patch you made in March is not a setting.
// It sits after the instrument's own pages on the same bar -- see the comment
// over LibraryPage for what it holds and, more importantly, what it refuses
// to hold (there is no audition: hearing a patch would mean writing the
// instrument's RAM, and selecting a row must never do that).
//
// --- PROVENANCE (§7) --------------------------------------------------------
//
// ProvenanceOverlay is a transparent, click-through sheet over the pages. It
// draws two things and only two:
//
//   in flight    an amber dot at a control's lower-right -- the host has
//                moved on and the instrument has not confirmed.
//   device moved a cool-white outline decaying over 600 ms -- a 45 CHANGE
//                landed on this control.
//
// It is an OVERLAY and not a change to the controls because it must OBSERVE.
// It reads two accessors on the processor and never writes a parameter, so
// the single-door invariant -- every write through beginChangeGesture /
// setValueNotifyingHost / endChangeGesture -- cannot be reached from here.
//
// NOTHING HERE ANIMATES ON ITS OWN. The flash decays because a real event
// happened at a real time. §9: this plugin receives parameter values, not
// modulator outputs, and a thing that moves at approximately the right rate
// is worse than a thing that does not move, because it gets believed.

#pragma once

#include "Fm1BankPage.h"
#include "Fm1Layout.h"
#include "Fm1SynthPages.h"
#include "PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

class Fm1BridgeEditor : public juce::AudioProcessorEditor,
                        private juce::ChangeListener,
                        private juce::Timer
{
public:
    explicit Fm1BridgeEditor (Fm1BridgeProcessor&);
    ~Fm1BridgeEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // The drawer's pages -- plugin utilities, not instrument pages.
    class DevicePage;
    class TelemetryPage;
    class ParameterPage;
    class NoParametersPage;

    // On the tab bar, with the instrument's own pages.
    class LibraryPage;

    // The face.
    class ConnectionStrip;
    class HeldPatchBar;
    class Drawer;
    class ProvenanceOverlay;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    // Repaint only the controls a matrix row reaches -- the ones with a
    // live dot to move. Walks the visible tree once per refresh tick.
    void repaintModulatedControls();
    void buildSynthTabs();

    void openDrawer (int page);         // page < 0 keeps whichever is current
    void closeDrawer();
    void toggleDrawer();
    void showUnplaced();                // the OTHER tab, which must never hide
    void showLibrary();                 // the LIBRARY tab, on the bar since §3 was reversed
    void recallFromLibrary (const juce::File&);

    Fm1BridgeProcessor& proc;

    std::unique_ptr<ConnectionStrip> strip;
    std::unique_ptr<HeldPatchBar> heldBar;
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    std::unique_ptr<ProvenanceOverlay> overlay;
    std::unique_ptr<Drawer> drawer;
    juce::TooltipWindow tooltips { this, 600 };

    fm1::Layout layout;
    std::vector<fm1::SynthPage*> synthPages;    // owned by the TabbedComponent

    // BOTH modulation tabs: MATRIX, which is the routing table, and MOD,
    // which is the modulator strip and its inline editor. One class draws
    // both and decides which from the Tab it is handed. This was spelled
    // `matrixPages` of `fm1::MatrixPage*` -- an alias for the same class --
    // back when MOD carried the table and "the matrix page" named the only
    // page that existed; with MATRIX a tab again that name said the wrong
    // one of the two.
    std::vector<fm1::ModPage*> modPages;

    // THE MODULATOR RAIL, a member of the SHELL rather than of a page, which
    // is the entire point: it has to survive changing tabs. It sits at the
    // bottom, full width, below the pages -- so every control on every page
    // is above it, which is the direction a drag will travel.
    std::unique_ptr<fm1::ModRail> rail;
    void openModulatorTab (const juce::String& modulator);

    int builtForParameterCount = -1;
    int seenDescriptorGeneration = 0;

    // 8 Hz normally, 30 Hz only while a device flash is live (§7). Held so the
    // rate is only ever re-armed on a real change.
    int timerRate = 0;

    DevicePage* devicePage = nullptr;
    LibraryPage* libraryPage = nullptr;
    fm1::BankPage* bankPage = nullptr;      // owned by the TabbedComponent
    TelemetryPage* telemetryPage = nullptr;
    ParameterPage* parameterPage = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1BridgeEditor)
};
