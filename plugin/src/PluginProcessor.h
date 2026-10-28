// SPDX-License-Identifier: GPL-3.0-only
//
// MD-One Bridge -- the processor.
//
// AUDIO IS NOT THIS PLUGIN'S JOB. The FM-1 is class-compliant USB audio, so
// its output arrives in the DAW as an ordinary input and the user routes it
// like any other. processBlock passes its buffer through untouched and does
// not so much as read a member -- every byte to and from the instrument moves
// on the bridge thread. A VST3 cannot capture from an arbitrary USB device
// and this one does not try.
//
// WHAT HAPPENS WHEN A PROJECT OPENS AND THERE IS NO DEVICE -- the decision,
// stated once, here:
//
//   The patch is restored into the plugin and NOT sent to the instrument.
//   setStateInformation puts the 687 bytes in `projectPatch`, turns FOLLOW
//   DEVICE off, and raises a banner saying the project's patch is held and
//   has not been sent. Sending is one button. There is no timer, no
//   send-on-connect, and no preference that enables one.
//
//   Three reasons. A LOAD rewrites every parameter on an instrument the owner
//   may be playing, and doing that because a window opened is not something a
//   person asked for. The device may be the one holding the newer sound --
//   whoever opened the project cannot know which of the two is wanted. And
//   the host restores state at times the user is not thinking about the
//   instrument at all: plugin scans, state A/B, preset switches, undo.
//
//   (A LOAD does NOT write flash. br_load_end calls patch_apply and nothing
//   else; settings_save is reached only by BR_C_SAVE or SHIFT+SAVE on the
//   panel. Verified in firmware/firmware/src/bridge.c. So the cost of a
//   stray LOAD is the sound changing, not a 17.4 ms interrupt mask -- but
//   the sound changing under the owner's hands is reason enough.)

#pragma once

#include "Fm1Bridge.h"
#include "Fm1Librarian.h"

#include <juce_audio_processors/juce_audio_processors.h>

class Fm1BridgeProcessor : public juce::AudioProcessor
{
public:
    Fm1BridgeProcessor();
    ~Fm1BridgeProcessor() override;

    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    bool isBusesLayoutSupported (const BusesLayout&) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "MD-One Bridge"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return "MD-One"; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock&) override;
    void setStateInformation (const void*, int) override;

    // --- what the editor drives --------------------------------------------

    fm1::Fm1Bridge& bridge() { return br; }
    fm1::Librarian& librarian() { return lib; }

    std::vector<uint8_t> projectPatch() const;
    juce::String projectPatchName() const;
    void setProjectPatchName (const juce::String&);

    // The project's patch has not been sent to the instrument and does not
    // necessarily match it.
    bool projectPatchIsHeld() const { return held.load(); }

    // While on, the project's copy tracks whatever the instrument is doing,
    // so saving the project saves what was being heard. Turned off whenever a
    // project patch is restored, so the restore is not immediately overwritten
    // by the device's live state.
    bool followDevice() const { return follow.load(); }
    void setFollowDevice (bool shouldFollow);

    // Set the project's patch from bytes the user chose (a librarian recall).
    // Does NOT touch the device.
    void adoptPatch (const std::vector<uint8_t>& patch, const juce::String& name);

    // Send the project's patch to the instrument. A deliberate act, always.
    void sendProjectPatchToDevice();

private:
    void patchCameFromDevice (const std::vector<uint8_t>& patch);

    fm1::Fm1Bridge br;
    fm1::Librarian lib;

    mutable juce::CriticalSection patchLock;
    std::vector<uint8_t> patchForProject;
    juce::String patchName { "untitled" };

    std::atomic<bool> follow { true };
    std::atomic<bool> held { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1BridgeProcessor)
};
