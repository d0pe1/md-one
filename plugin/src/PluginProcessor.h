// SPDX-License-Identifier: GPL-3.0-only
//
// MD-One Bridge -- the processor.
//
// AUDIO IS NOT THIS PLUGIN'S JOB. The FM-1 is class-compliant USB audio, so
// its output arrives in the DAW as an ordinary input and the user routes it
// like any other. processBlock passes its buffer through untouched. A VST3
// cannot capture from an arbitrary USB device and this one does not try.
//
// --- THE LOOP, AND WHY THIS ONE CANNOT RUN AWAY ----------------------------
//
// There are two directions and they meet in the middle:
//
//   device -> host   a 45 CHANGE byte becomes an address (via the offset the
//                    DESCRIBE walk gave it), the address becomes a parameter,
//                    and the parameter is pushed to the host.
//   host -> device   a parameter move marks a dirty bit; the bridge thread
//                    drains the dirty bits and sends PARAM_SET.
//
// Wire those together naively and a panel move becomes a host move becomes a
// device write becomes another CHANGE, for ever.
//
// THE RULE THAT STOPS IT IS ONE LINE: a write happens only when the host's
// value DIFFERS from the last value the device is known to hold. There is no
// suppression flag, no generation counter and no thread-local "I am applying
// an echo" state -- all of which are fragile precisely because the host may
// call back on a thread of its own choosing at a time of its own choosing.
//
//   deviceValue[i]  is the authority on what the instrument holds. It moves
//                   when the device says so (a CHANGE, a dump, or the clamped
//                   reply to our own write) and NEVER when the host says so.
//   the pump        reads the parameter, compares it with deviceValue[i], and
//                   returns without sending if they agree.
//
// Termination: a CHANGE sets deviceValue[i] = v and then sets the parameter to
// v, so the dirty bit it raises finds host == device and sends nothing. A host
// move sets host = h != device, so one write goes out; the reply sets
// deviceValue[i] = clamped and, if the device clamped, the host is corrected
// to clamped -- after which host == device again. At most one write per
// distinct host value, and none at all for an echo.
//
// `echoesSuppressed` counts the dirty bits that found host == device. It is
// not decoration: a panel sweep with no host automation must leave
// paramWrites at zero and echoesSuppressed climbing, and that is what the
// automation test asserts.
//
// --- WHAT HAPPENS WHEN A PROJECT OPENS AND THERE IS NO DEVICE --------------
//
// The patch is restored into the plugin and NOT sent to the instrument.
// setStateInformation puts the 687 bytes in `projectPatch`, turns FOLLOW
// DEVICE off, and raises a banner. Sending is one button. There is no timer,
// no send-on-connect, and no preference that enables one -- a LOAD rewrites
// every parameter on an instrument the owner may be playing, the device may
// be holding the newer sound, and hosts restore state during scans, A/B,
// preset switches and undo.
//
// The SAME policy covers the 494 parameters: after a restore, deviceValue is
// set equal to the restored host values, so the pump sees no disagreement and
// writes nothing. Without that, restoring a project would fire 494 PARAM_SETs
// at an instrument nobody asked to change.

#pragma once

#include "Fm1Bridge.h"
#include "Fm1DeviceProfile.h"
#include "Fm1Librarian.h"
#include "Fm1Parameter.h"

#include <juce_audio_processors/juce_audio_processors.h>

class Fm1BridgeProcessor : public juce::AudioProcessor,
                           private juce::AudioProcessorListener,
                           private juce::AsyncUpdater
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

    bool projectPatchIsHeld() const { return held.load(); }
    bool followDevice() const { return follow.load(); }
    void setFollowDevice (bool shouldFollow);

    void adoptPatch (const std::vector<uint8_t>& patch, const juce::String& name);
    void sendProjectPatchToDevice();

    // --- the parameter set --------------------------------------------------

    int publishedParameterCount() const { return static_cast<int> (owned.size()); }
    const std::vector<fm1::Fm1Parameter*>& fm1Parameters() const { return owned; }

    // The directory the published parameters were BUILT from, which is the
    // only one the editor may lay out against: the live one can describe a
    // set this instance did not publish, and laying out against that would
    // mean widgets for parameters no host knows about.
    const fm1::ParameterDirectory& parameterDirectory() const { return dir; }

    fm1::Fm1Parameter* parameterForAddress (const fm1::Address& a) const
    {
        const auto it = addrToParam.find (a.toInt());
        return it == addrToParam.end() ? nullptr : owned[static_cast<size_t> (it->second)];
    }

    // The profile the published set was built from, and whether the device has
    // since told us about a different one. A parameter set cannot change after
    // construction -- JUCE hands the host one list and the VST3 wrapper caches
    // its ParamID map from it -- so a change is reported, not applied.
    juce::File profileFile() const { return profilePath; }
    juce::String profileStatus() const;
    bool needsReopenForNewParameters() const { return reopenNeeded.load(); }
    bool profileCouldNotBeSaved() const { return profileSaveFailed.load(); }

    // Proof, not assertion. See the loop argument at the top of this file.
    int echoesSuppressed() const { return echoes.load(); }
    int hostWritesRequested() const { return writesRequested.load(); }

    // Bumped whenever a label really moved, so the editor can rebuild the
    // widgets that carry them -- a drop-down's items are filled when it is
    // built, and a dynamic set renames members rather than controls.
    int descriptorGeneration() const { return descriptorGen.load(); }

    // Re-walk the whole instrument and rewrite the cached profile.
    void rescanParameters();

private:
    // AudioProcessorListener -- how a host move reaches us, on whatever thread
    // the host chose.
    void audioProcessorParameterChanged (juce::AudioProcessor*, int index, float) override;
    void audioProcessorChanged (juce::AudioProcessor*,
                                const juce::AudioProcessorListener::ChangeDetails&) override {}
    void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override {}
    void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override {}

    void handleAsyncUpdate() override;      // applies device values on the message thread

    void buildParametersFromProfile();
    int  pumpWrites (int budget);           // bridge thread
    void deviceValueArrived (const fm1::Address&, uint8_t value, bool isFine);
    void wholePatchArrived (const std::vector<uint8_t>&, bool wholeImage);
    void descriptorsChanged (bool namesChanged);
    void syncParametersToPatch (const std::vector<uint8_t>& patch, bool alsoAdoptAsDeviceValue);

    fm1::Fm1Bridge br;
    fm1::Librarian lib;

    juce::File profilePath { fm1::defaultProfileFile() };
    fm1::DeviceProfile profile;
    fm1::ParameterDirectory dir;            // the set the parameters were built from
    juce::String profileNote;                       // written at construction only
    std::atomic<bool> reopenNeeded { false };
    std::atomic<bool> profileSaveFailed { false };
    std::atomic<bool> namesMoved { false };
    std::atomic<int> descriptorGen { 0 };

    std::vector<fm1::Fm1Parameter*> owned;          // not owning: the processor is
    std::map<uint32_t, int> addrToParam;            // address -> index into `owned`
    std::vector<int> paramForOffset;                // patch byte -> index, or -1

    // The loop's three pieces. Plain atomics: the listener may be called from
    // the audio thread and must not take a lock or allocate.
    std::vector<std::atomic<int>> deviceValue;      // what the instrument holds
    std::vector<std::atomic<char>> dirty;           // the host moved this one
    std::atomic<int> dirtyCount { 0 };
    std::atomic<int> echoes { 0 };
    std::atomic<int> writesRequested { 0 };
    int pumpCursor = 0;                             // bridge thread only

    // Device -> host, applied on the message thread because that is where a
    // VST3 host expects performEdit to come from.
    juce::CriticalSection inboxLock;
    std::vector<std::pair<int, int>> inbox;         // (parameter index, value)

    mutable juce::CriticalSection patchLock;
    std::vector<uint8_t> patchForProject;
    juce::String patchName { "untitled" };

    std::atomic<bool> follow { true };
    std::atomic<bool> held { false };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1BridgeProcessor)
};
