// SPDX-License-Identifier: GPL-3.0-only
//
// MD-One Bridge -- the window.
//
// Everything on screen is read from one snapshot per repaint, taken under the
// bridge's lock, so the UI can never see half of an update. No control here
// writes to the instrument except the three that say they do.

#pragma once

#include "Fm1Layout.h"
#include "Fm1SynthPages.h"
#include "PluginProcessor.h"

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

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
    class DevicePage;
    class LibraryPage;
    class TelemetryPage;
    class ParameterPage;
    class NoParametersPage;

    void changeListenerCallback (juce::ChangeBroadcaster*) override;
    void timerCallback() override;
    void refresh();
    void buildSynthTabs();

    Fm1BridgeProcessor& proc;

    juce::Label statusLine;
    juce::Label detailLine;
    juce::TabbedComponent tabs { juce::TabbedButtonBar::TabsAtTop };
    juce::TooltipWindow tooltips { this, 600 };

    fm1::Layout layout;
    std::vector<fm1::SynthPage*> synthPages;    // owned by the TabbedComponent
    std::vector<fm1::MatrixPage*> matrixPages;
    int builtForParameterCount = -1;
    int seenDescriptorGeneration = 0;

    DevicePage* devicePage = nullptr;
    LibraryPage* libraryPage = nullptr;
    TelemetryPage* telemetryPage = nullptr;
    ParameterPage* parameterPage = nullptr;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1BridgeEditor)
};
