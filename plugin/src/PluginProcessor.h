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
// THAT LINE IS NECESSARY AND IT IS NOT SUFFICIENT, which is what Ableton
// found. It guards the WRITE side only, and it stops the loop only where the
// two sides are allowed to converge on one number. Under a modulation-mode
// LFO they never converge -- Live applies the LFO's depth on top of the
// parameter's BASE, and every push moves the base, so each round trip asks
// for one more depth and the point of origin climbs into the top of the
// range. And during a fast panel sweep a queued CHANGE can reach the message
// thread after a newer one has moved the authority, so the stale value is
// pushed, raises a dirty bit that no longer agrees with the device, and is
// WRITTEN BACK -- dragging the instrument backwards under the user's hand.
//
// Both are the same root cause: a device-originated value re-entering the
// write path as though the host had moved it. The two guards that close it
// are in Fm1Loop.h, with the full argument; they are named here because this
// is where the loop is described:
//
//   deviceChangeIsNews        while the plugin is still writing a control,
//                             the instrument's reports of that control are
//                             the tail of that writing, not news. Kills the
//                             ratchet, and costs: a panel move on a control
//                             the host is driving loses to the host.
//   deviceValueStillCurrent   a queued device value is pushed only while it
//                             is still what the device holds. Kills the
//                             backwards step and the stale write-back.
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
// DEVICE off, and raises a banner. Sending is one button. There is no timer
// -- a LOAD rewrites every parameter on an instrument the owner may be
// playing, the device may be holding the newer sound, and hosts restore
// state during scans, A/B, preset switches and undo.
//
// --- SEND ON CONNECT: THE ONE EXCEPTION, AND WHAT PAID FOR IT -------------
//
// This paragraph used to end "...no send-on-connect, and no preference that
// enables one". There is now exactly one such preference, it is off unless a
// set turns it on, and it is named for what it does rather than for what it
// is for, because a checkbox whose consequence is invisible is how people
// lose patches (UX_DESIGN §4).
//
// IT DOES NOT WEAKEN THE THIRD REASON -- it sidesteps it. A host restoring
// state is not a connect. Live calls setStateInformation during a scan, an
// A/B, a preset switch and an undo, and the bridge is already connected
// through every one of them, so none of them produce the edge this hangs
// off. `Fm1Bridge::onConnected` fires once per handshake and nowhere else.
// What IS a connect: the set was opened and found the instrument, or
// somebody plugged it in. Both mean "make this instrument match this set".
//
// THE FIRST AND SECOND REASONS SURVIVE AND ARE PAID FOR, not argued away:
//
//   * the instrument is only written when it DISAGREES with the set, byte
//     for byte. An instrument already playing the set's sound is left
//     alone, so the common case writes nothing at all.
//   * the instrument's own buffer is written to a file in
//     Documents\MD-One\backups BEFORE the send, and the send is abandoned
//     if that file cannot be written. The bytes are free -- the connect
//     dump is already in hand -- so there is no case where a send happens
//     and the replaced sound is gone.
//   * a LOAD is RAM only. Nothing reaches flash, so the instrument's SAVED
//     patch is untouched whatever this decides.
//
// The decision itself is in Fm1SendOnConnect.h, deliberately JUCE-free and
// pinned by the gate, because it is the only thing in this plugin that
// changes what an instrument sounds like with nobody pressing anything.
//
// The SAME policy covers the 494 parameters: after a restore, deviceValue is
// set equal to the restored host values, so the pump sees no disagreement and
// writes nothing. Without that, restoring a project would fire 494 PARAM_SETs
// at an instrument nobody asked to change.

#pragma once

#include "Fm1Bridge.h"
#include "Fm1DeviceProfile.h"
#include "Fm1Librarian.h"
#include "Fm1Bank.h"
#include "Fm1Loop.h"
#include "Fm1Parameter.h"
#include "Fm1Remote.h"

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
    // The MIDI remote, for a test that needs to point it at a port of its
    // own making, and for a UI that wants to say whether it is listening.
    fm1::Fm1Remote& remote() { return rem; }

    fm1::Librarian& librarian() { return lib; }

    // The program-change map. One per plugin instance and saved with the
    // session, so a Live set carries its own bank: the whole point is that
    // opening last week's set does not depend on a file somewhere else
    // having stayed the same.
    fm1::Bank& bank() { return bnk; }
    const fm1::Bank& bank() const { return bnk; }

    // Which boundary a program change lands on. Lives here rather than on
    // the device because it is a property of the rig, not of a sound -- see
    // the LOAD_BEGIN policy byte in Fm1Protocol.h.
    int  commitQuantize() const { return commitQ.load(); }
    void setCommitQuantize (int q) { commitQ.store (juce::jlimit (0, 4, q)); }

    // The slot the instrument last asked for, or -1. Set on the bridge's
    // thread and read by the editor's timer, so it is atomic rather than
    // guarded: one int, written once per program change, and a reader that
    // is a frame late is a highlight that is a frame late.
    int lastProgram() const { return lastProg.load(); }

    // SEND A SLOT BY HAND, down exactly the path a program change takes.
    //
    // THE POINT IS THAT IT IS THE SAME PATH. A separate "load this patch"
    // button would prove nothing: the thing worth testing is the bank
    // lookup, the missing-patch message, the magic check and the commit
    // policy, and a second implementation of those would be a second place
    // for them to be wrong. So this is one line, and the line is the real
    // one. If the button works, a program change works, and if the button
    // reports an empty slot so will the pedal at the gig.
    //
    // Called from the message thread (a button) as well as the bridge's
    // thread (a 49 PC frame). Everything it touches is safe for both: the
    // bank locks internally, Librarian is asked only for its folder, and
    // the patch is queued rather than written.
    void recallProgram (int program) { handleProgramChange (program); }

    std::vector<uint8_t> projectPatch() const;
    juce::String projectPatchName() const;
    void setProjectPatchName (const juce::String&);

    bool projectPatchIsHeld() const { return held.load(); }
    bool followDevice() const { return follow.load(); }
    void setFollowDevice (bool shouldFollow);

    // --- send on connect ----------------------------------------------------
    //
    // OFF UNLESS THIS SET SAYS OTHERWISE, and saved with the set, so turning
    // it on for the live rig cannot turn it on for the next session anybody
    // opens. See the argument at the top of this file.
    bool sendOnConnectEnabled() const { return sendOnConnect.load(); }
    void setSendOnConnectEnabled (bool shouldSend) { sendOnConnect.store (shouldSend); }

    // WHAT THE LAST CONNECT DECIDED, in a sentence, for the face and the
    // tooltip. Empty until a connect has happened.
    //
    // This is not decoration. A send on connect is the one thing here that
    // happens with nobody pressing anything, and the outcome that is hardest
    // to tell from a broken feature is the one where it correctly does
    // nothing. So every verdict is kept and shown, not just the ones that
    // wrote something.
    juce::String lastConnectSendReport() const;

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

    // The push side's two refusals, counted for the same reason the write
    // side's are: a number on the face is how a loop that has started to run
    // away gets noticed before it rails a parameter.
    //
    //   ...WhileWriting  a 45 CHANGE that arrived inside the echo window, so
    //                    it was the tail of the plugin's own writing. Climbs
    //                    steadily whenever a host lane or an LFO is driving,
    //                    and sits still otherwise.
    //   ...AsStale       a queued device value the panel had already moved
    //                    past. Climbs only during a fast panel sweep.
    int pushesSuppressedWhileWriting() const { return pushesWhileWriting.load(); }
    int pushesSuppressedAsStale() const { return pushesStale.load(); }

    // --- provenance: which side of the cable moved it (docs §7, §8.3) -------
    //
    // THIS OBSERVES THE LOOP. IT IS NOT A SECOND DOOR INTO IT. Nothing below
    // writes a parameter, sets a dirty bit, or moves deviceValue; every one of
    // these reads state the loop already keeps, and the single-door invariant
    // -- every write through beginChangeGesture / setValueNotifyingHost /
    // endChangeGesture -- is untouched by all of it.
    //
    // The one new piece of storage is `deviceMoved`: a millisecond stamp per
    // parameter, written in deviceValueArrived and nowhere else, so a stamp
    // means "a 45 CHANGE landed on this control at that moment" and can mean
    // nothing else. The editor decays it into the cool-white flash.
    //
    // Cost per audio block: zero. processBlock does not touch any of this, the
    // stamp is written on the bridge thread, and the editor reads it on the
    // message thread.

    // When the device last moved this control, as juce::Time's millisecond
    // counter. 0 means "never". Compare with UNSIGNED subtraction -- the
    // counter wraps about every 49 days and `now - stamp` stays correct
    // across the wrap, while any signed comparison does not.
    uint32_t deviceMovedAt (int index) const
    {
        return index >= 0 && index < static_cast<int> (deviceMoved.size())
                 ? deviceMoved[static_cast<size_t> (index)].load() : 0u;
    }

    // The newest of all of them. This is what makes the editor's 8 Hz / 30 Hz
    // decision O(1): no flash can be live unless this one is, so the whole
    // 494-entry scan is skipped in the common case where nothing moved.
    uint32_t lastDeviceMoveMs() const { return lastDeviceMove.load(); }

    // IN FLIGHT: the host holds a value the instrument has not confirmed. Two
    // ways that is true and both are already recorded -- the dirty bit is set
    // (the pump has not reached it), or the bit has been taken but the write's
    // reply has not landed yet, which shows as host != deviceValue. No third
    // state and no new flag: a flag would be a thing that can disagree with
    // the loop, and the loop is the truth.
    bool parameterInFlight (int index) const
    {
        if (index < 0 || index >= static_cast<int> (owned.size()))
            return false;
        const auto i = static_cast<size_t> (index);
        return dirty[i].load() != 0 || owned[i]->intValue() != deviceValue[i].load();
    }

    // The `n` in §7's "LIVE - n pending". Transient by design; a number that
    // sticks is the symptom, which is exactly why it is on the face.
    int pendingParameterCount() const;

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

    // THE CONNECT EDGE. Bridge thread, inside the handshake. Decides, backs
    // up, and -- only if both of those went well -- queues the send.
    //
    // `mayArmCatchUp` closes a race that would otherwise make this feature
    // look broken at random. The bridge starts searching the moment the
    // plugin is constructed, and a host restores plugin state some time
    // AFTER that -- so a quick handshake can land before the set's patch and
    // its opt-in exist, and the verdict is then `disabled` on a set that
    // asked for a send. setStateInformation re-runs the decision against the
    // buffer that connect carried; the flag stops that re-run from arming
    // another one, so a state restore can catch up at most once per connect
    // and an A/B two hours later cannot reach back to it.
    void deviceConnected (const std::vector<uint8_t>& devicePatch, bool mayArmCatchUp);
    void catchUpConnectIfWaiting();

    // The instrument's own buffer, written to Documents\MD-One\backups
    // before anything replaces it. Returns the file, or a nonexistent File
    // if it could not be written -- which ABANDONS THE SEND, because a send
    // whose undo does not exist is the one case this feature must not
    // produce. Irreplaceable bytes go to Documents, never a scratch folder.
    juce::File backUpDeviceBuffer (const std::vector<uint8_t>& devicePatch) const;
    // A whole patch image -- a dump, a LOAD's echo, or a recalled patch --
    // into both the parameters and the authority. ALWAYS BOTH: there is no
    // flag to take one without the other, because taking only the parameters
    // puts the host at the patch's value and deviceValue at the played one,
    // and the pump then sends a PARAM_SET for every byte that moved. See the
    // argument in adoptPatch. It is also what lets handleAsyncUpdate exempt
    // these arrivals from the staleness test: deviceValue is guaranteed to
    // have been set to the value being pushed.
    void syncParametersToPatch (const std::vector<uint8_t>& patch);

    fm1::Fm1Bridge br;
    fm1::Librarian lib;
    fm1::Bank      bnk;
    std::atomic<int> commitQ { fm1::cqBar };   // the rig asked for NEXT BAR
    std::atomic<int> lastProg { -1 };          // -1 until one arrives

    // A program change reached the instrument. Resolves the slot, reads the
    // patch and pushes it. Runs on the bridge's thread, not the message
    // thread, which is why Bank is locked and Librarian is only asked for
    // its folder.
    //
    // moveFader is false only when the FADER ITSELF is the caller: it is
    // already at the value, and writing it back would start an echo the
    // poll below then has to wait out for nothing.
    void handleProgramChange (int program, bool moveFader = true);

    // --- the program fader -------------------------------------------------
    //
    // ONE PUBLISHED PARAMETER, 0..127, that selects a bank slot.
    //
    // It exists because the program-change path costs the rig two things an
    // automation lane does not: the device's own MIDI port has to be routed
    // in the DAW, and the sender has to be a clip or a ClyphX action rather
    // than a line you can draw. The Bridge is already an insert on a track,
    // so a clip envelope on this parameter changes the sound with no MIDI
    // plumbing at all -- and it is visible, which a program change buried in
    // a clip's properties is not.
    //
    // IT IS NOT A SECOND IMPLEMENTATION. It ends in handleProgramChange,
    // the same call a 49 PC frame and the Recall button make, for the reason
    // given above recallProgram: the bank lookup, the empty-slot message and
    // the commit policy are worth having in exactly one place.
    //
    // Polled from the bridge thread rather than listened to, deliberately.
    // A host delivers automation on the audio thread, and the one thing
    // this must never do is read a bank or touch a file there. Polling costs
    // one atomic load per bridge cycle and cannot be called from anywhere
    // dangerous, because nothing calls it -- it asks.
    void pollProgramFader();

    // The fader's value is taken as already answered. See the .cpp: the two
    // callers are construction and a project restore.
    void adoptFaderWithoutSending();

    // --- the MIDI remote ----------------------------------------------------
    //
    // THE REMOTE MOVES THE FADER. It does not load a patch, and that is the
    // whole design: a foot switch, a program change and a drawn automation
    // lane then all arrive at the same place, debounced by the same poll and
    // answered by the same handleProgramChange. The DAW's lane visibly
    // follows the pedal, because the pedal really did move the parameter.
    //
    // The cost is the settle -- a stomp is answered about a tenth of a
    // second later, which is nothing against the bar it commits on, and the
    // commit boundary is what decides when the sound changes anyway.
    //
    // THE ONE DOOR FOR A MIDI COMMAND, whichever route it arrived by.
    //
    // Two sources call this: the host's own MIDI buffer in processBlock --
    // the audio thread -- and Fm1Remote's port, on a MIDI thread. Both hand
    // over the raw message and let decodeRemote say what it means, so there
    // is exactly one statement of that anywhere.
    //
    // REALTIME-SAFE, because one of its callers is the audio thread: every
    // branch is an atomic store plus, at most, the same wake the parameter
    // listener already performs from that thread.
    void handleRemoteMidi (const juce::MidiMessage& m);

    // Called on the MIDI thread, so both are a store and a wake.
    void remoteSelectSlot (int program, bool immediate);
    void remoteNudgeSlot (int delta);

    fm1::Fm1Remote rem;

    // Queued for the message thread, which owns every write to a host
    // parameter. -1 is "nothing waiting".
    std::atomic<int> remoteFaderTo { -1 };

    // Queued for the bridge thread: send the current slot again, unchanged.
    // Useful when the instrument was power-cycled mid-set and the plugin's
    // idea of what is loaded is now the only correct one.
    std::atomic<bool> remoteResend { false };

    // Set by a hard note, read and cleared by handleProgramChange: load this
    // one at cqNow rather than at the boundary the bank page is set to.
    // Separate from the slot because the slot travels as a fader move and a
    // fader carries a number, not an intent. See remoteSelectSlot.
    std::atomic<bool> remoteCommitNow { false };

    // What the host should SAY the fader is on: "12 ACID STAB", not "12".
    // Reads the bank live, so renaming a slot renames the automation lane's
    // readout -- which a fixed choice list could not do.
    juce::String programText (int slot) const;

    juce::AudioParameterInt* progParam = nullptr;

    // WHY A DEBOUNCE, and why it is not optional. A fader is continuous and
    // a patch push is seven acknowledged SysEx chunks. Dragging from slot 0
    // to slot 40 without one would put forty patches on the wire, of which
    // thirty-nine are already wrong before they arrive -- and the quantized
    // commit does NOT save us, because it decides when a patch sounds, not
    // whether it was sent.
    //
    // 80 ms is long enough that no drag or automation ramp survives it, and
    // short enough to vanish against the 1655 ms bar it lands on at 145 BPM.
    // The boundary decides when the sound changes; this only decides when
    // the wire gets used.
    static constexpr uint32_t kProgSettleMs = 80;

    // If a host never adopts a value we wrote, resume watching rather than
    // going deaf for the rest of the set. Nothing is expected to need this.
    static constexpr uint32_t kProgEchoTimeoutMs = 500;

    // ATOMIC BECAUSE handleProgramChange HAS TWO CALLERS ON TWO THREADS --
    // the bridge's, for a 49 PC frame and for the poll, and the message
    // thread's, for the Recall button. The fader parameter itself is only
    // ever written through the single door in handleAsyncUpdate.
    std::atomic<int>      progSeen    { -1 };   // what the last poll read
    std::atomic<int>      progActed   { -1 };   // what was last turned into a load
    std::atomic<int>      progEcho    { -1 };   // a value WE wrote; wait for it to show
    std::atomic<uint32_t> progMovedAt { 0 };
    std::atomic<uint32_t> progEchoAt  { 0 };
    std::atomic<int>      progToHost  { -1 };   // queued for the message thread

    // WHICH owned[] ENTRY A HOST PARAMETER INDEX MEANS, or -1 for one that is
    // not a device control. Built once in buildParametersFromProfile and read
    // on the audio thread, so it is sized and filled before any host can move
    // anything and never resized afterwards.
    std::vector<int> hostToOwned;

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

    // Provenance, and the only storage §7 needed: when the DEVICE last moved
    // each control. Read-only to everything except deviceValueArrived.
    std::vector<std::atomic<uint32_t>> deviceMoved;
    std::atomic<uint32_t> lastDeviceMove { 0 };

    // THE ECHO WINDOW'S ONE PIECE OF STORAGE: when the plugin last wrote each
    // control to the instrument. Written in pumpWrites and nowhere else, on
    // the bridge thread, so it costs the audio thread nothing at all -- and a
    // write only ever happens because the host moved that control, which is
    // what makes this a faithful "the host is driving this one right now".
    // Read in deviceValueArrived through fm1::deviceChangeIsNews.
    std::vector<std::atomic<uint32_t>> pluginWroteAt;

    std::atomic<int> echoes { 0 };
    std::atomic<int> writesRequested { 0 };
    std::atomic<int> pushesWhileWriting { 0 };
    std::atomic<int> pushesStale { 0 };
    int pumpCursor = 0;                             // bridge thread only

    // Device -> host, applied on the message thread because that is where a
    // VST3 host expects performEdit to come from.
    //
    // `fromChange` separates the one kind of arrival the staleness test may
    // be applied to. A 45 CHANGE is one byte of a moving panel and a newer
    // one may already have overtaken it. A clamp correction or a whole-patch
    // sync is not: it is the authority being restated, there is no newer one
    // behind it in the queue, and dropping it would leave the host holding a
    // value the instrument refused.
    struct Arrival
    {
        int  index;
        int  value;
        bool fromChange;
    };
    juce::CriticalSection inboxLock;
    std::vector<Arrival> inbox;

    mutable juce::CriticalSection patchLock;
    std::vector<uint8_t> patchForProject;
    juce::String patchName { "untitled" };

    std::atomic<bool> follow { true };
    std::atomic<bool> held { false };

    // OFF is the shipped default and the value an older set reads back as.
    std::atomic<bool> sendOnConnect { false };
    // Written on the bridge thread, read by the editor's timer, so it takes
    // patchLock like the two strings beside it rather than being an atomic
    // it cannot be.
    juce::String connectSendReport;

    // The connect that arrived before the set did, waiting for the state
    // restore that will tell it what this set wanted. `connectBuffer` is
    // what the instrument held at that moment; both are guarded by
    // patchLock except the flag, which is the one-shot. See deviceConnected.
    std::atomic<bool> connectCatchUp { false };
    std::vector<uint8_t> connectBuffer;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1BridgeProcessor)
};
