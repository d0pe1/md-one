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
// Device, Librarian, Telemetry and All-parameters are plugin utilities rather
// than instrument pages, so §3 moves them off the tab bar into a drawer that
// the strip's gear opens. The health dot opens it on Telemetry.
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
    // The drawer's four pages -- plugin utilities, not instrument pages.
    class DevicePage;
    class LibraryPage;
    class TelemetryPage;
    class ParameterPage;
    class NoParametersPage;

    // The face.
    class ConnectionStrip;
    class HeldPatchBar;
    class Drawer;
    class ProvenanceOverlay;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    void buildSynthTabs();

    void openDrawer (int page);         // page < 0 keeps whichever is current
    void closeDrawer();
    void toggleDrawer();
    void showUnplaced();                // the OTHER tab, which must never hide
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
    std::vector<fm1::MatrixPage*> matrixPages;
    int builtForParameterCount = -1;
    int seenDescriptorGeneration = 0;

    // 8 Hz normally, 30 Hz only while a device flash is live (§7). Held so the
    // rate is only ever re-armed on a real change.
    int timerRate = 0;

    DevicePage* devicePage = nullptr;
    LibraryPage* libraryPage = nullptr;
    TelemetryPage* telemetryPage = nullptr;
    ParameterPage* parameterPage = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1BridgeEditor)
};
