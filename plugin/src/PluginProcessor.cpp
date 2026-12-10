// SPDX-License-Identifier: GPL-3.0-only

#include "PluginProcessor.h"
#include "PluginEditor.h"

#include <set>

namespace
{
// The project blob. Versioned, because a patch restored into a plugin that
// reads it differently is the same quiet failure a patch from the wrong
// firmware is.
constexpr const char* kStateTag = "MDONE_BRIDGE";
constexpr int         kStateVer = 2;
} // namespace

Fm1BridgeProcessor::Fm1BridgeProcessor()
    : juce::AudioProcessor (BusesProperties()
                                .withInput ("In", juce::AudioChannelSet::stereo(), true)
                                .withOutput ("Out", juce::AudioChannelSet::stereo(), true))
{
    // THE PARAMETERS COME FIRST, before anything can be asked about them. A
    // host reads this list once; see the argument in Fm1DeviceProfile.h.
    buildParametersFromProfile();

    br.seedDirectory (dir);
    br.onPatchChanged = [this] (const std::vector<uint8_t>& p, bool whole)
    { wholePatchArrived (p, whole); };
    br.onDeviceValue = [this] (const fm1::Address& a, uint8_t v, bool fine)
    { deviceValueArrived (a, v, fine); };
    br.onProgramChange = [this] (int program, int) { handleProgramChange (program); };
    br.onDescriptorsChanged = [this] (bool renamed) { descriptorsChanged (renamed); };
    br.onPumpWrites = [this] (int budget) { return pumpWrites (budget); };

    addListener (this);
    br.startBridge();
}

Fm1BridgeProcessor::~Fm1BridgeProcessor()
{
    removeListener (this);
    cancelPendingUpdate();
    br.onPatchChanged = nullptr;
    br.onProgramChange = nullptr;
    br.onDeviceValue = nullptr;
    br.onDescriptorsChanged = nullptr;
    br.onPumpWrites = nullptr;
    br.stopBridge();
}

// --- the parameter set ------------------------------------------------------

void Fm1BridgeProcessor::buildParametersFromProfile()
{
    juce::String err;
    profile = fm1::loadProfile (profilePath, err);

    if (! profile.isValid())
    {
        profileNote = "No cached parameter set (" + err + "). Connect the MD-One: "
                      "it will be read from the device and cached, and the plugin "
                      "then has to be reopened for the host to see it.";
        return;
    }
    if (! dir.buildFromDescriptors (profile.info, profile.stream))
    {
        profileNote = "The cached parameter set would not parse; it will be re-read "
                      "from the device.";
        profile = {};
        return;
    }

    // THE COLLISION GUARD. paramStringId is proven injective over every
    // possible triple (plugin/tests/protocol_selftest.cpp walks all 16777216
    // of them), so this can only fire if a future JUCE changes its hash. It is
    // here anyway, because the failure it prevents -- two controls sharing one
    // automation lane -- is silent, and a plugin with no parameters is a far
    // better outcome than a plugin with wrong ones.
    std::set<uint32_t> ids;
    for (const auto& e : dir.all())
        if (! ids.insert (fm1::vst3ParamId (e.addr)).second)
        {
            profileNote = "REFUSED to publish parameters: two addresses hash to the "
                          "same VST3 ParamID (" + juce::String (e.displayName())
                          + "). Automation would silently share a lane.";
            dir.clear();
            profile = {};
            return;
        }

    owned.reserve (dir.all().size());
    for (const auto& e : dir.all())
    {
        auto* p = new fm1::Fm1Parameter (e.addr, e.maxValue, e.defValue, e.kind,
                                         juce::String (e.displayName()));
        // What the host should SAY about this parameter, as the device
        // described it: the enumeration's words where there are words, the
        // real value of each knob position where there are numbers. Neither
        // touches the range or the ParamID -- see the header.
        p->setEnumLabels (e.enumLabels);
        p->setValueSet (e.values);
        addParameter (p);               // the processor takes ownership
        addrToParam[e.addr.toInt()] = static_cast<int> (owned.size());
        owned.push_back (p);
    }

    deviceValue = std::vector<std::atomic<int>> (owned.size());
    dirty = std::vector<std::atomic<char>> (owned.size());
    deviceMoved = std::vector<std::atomic<uint32_t>> (owned.size());
    pluginWroteAt = std::vector<std::atomic<uint32_t>> (owned.size());
    for (size_t i = 0; i < owned.size(); ++i)
    {
        deviceValue[i].store (owned[i]->intValue());
        dirty[i].store (0);
        deviceMoved[i].store (0);       // nothing has arrived from the panel yet
        pluginWroteAt[i].store (0);     // and nothing has been written to it
    }

    paramForOffset.assign (static_cast<size_t> (juce::jmax (1, profile.info.bytes)), -1);
    for (size_t i = 0; i < owned.size(); ++i)
    {
        const int off = dir[static_cast<int> (i)].patchOffset;
        if (off >= 0 && off < static_cast<int> (paramForOffset.size()))
            paramForOffset[static_cast<size_t> (off)] = static_cast<int> (i);
    }

    profileNote = juce::String (owned.size()) + " parameters, from the cached "
                  "descriptor walk (" + juce::String ((int) profile.stream.size())
                  + " bytes).";
}

juce::String Fm1BridgeProcessor::profileStatus() const { return profileNote; }

void Fm1BridgeProcessor::rescanParameters()
{
    br.requestDescribe (-1, -1);
}

void Fm1BridgeProcessor::descriptorsChanged (bool namesChanged)
{
    // Runs on the bridge thread.
    auto live = br.directory();
    if (! live.isAuthoritative())
        return;

    // Cache whatever the device just said, always. Even when the published set
    // cannot change in this session, the NEXT one should start from the truth.
    {
        fm1::DeviceProfile p;
        p.info = live.info();
        p.stream = live.rawStream();
        juce::String err;
        profileSaveFailed.store (! saveProfile (profilePath, p, err));
    }

    if (owned.empty())
    {
        reopenNeeded.store (true);
        return;                         // first run: there is nothing to rename
    }

    // Did the ADDRESS SET move? If it did, this session cannot follow -- the
    // host already has its list -- so it is reported rather than half-applied.
    bool sameSet = live.size() == static_cast<int> (owned.size());
    if (sameSet)
        for (int i = 0; i < live.size() && sameSet; ++i)
            sameSet = addrToParam.find (live[i].addr.toInt()) != addrToParam.end();
    if (! sameSet)
    {
        reopenNeeded.store (true);
        return;
    }

    // `namesChanged` is the bridge saying this was a NARROW re-walk, which it
    // only reports at all when the merge found something that really moved;
    // a FULL walk arrives with it false and has rebuilt the directory from
    // scratch, so both want the same thing from here. There is no refresh
    // that reaches this point having changed nothing, which is what keeps the
    // generation bump below from rebuilding every page on every knob move.
    juce::ignoreUnused (namesChanged);

    // SOMETHING MOVED. Only a label or a reading: mergeDescriptors refuses a
    // record that moves an offset or a range, so the address a host automates
    // is exactly where it was.
    //
    // The two move independently and the second one is the trap. An FX TYPE
    // change renames the slots under it -- a NAME move, which a host has to be
    // told about. A reverb ROOM change renames nothing at all and moves every
    // one of DECAY's 128 seconds readings; a refresh that only looked for
    // renames would leave "4.2 s" on a knob that now means 1.1 s, which is
    // worse than the bare 0..127 this replaced. So the value sets are pushed
    // unconditionally and the generation is bumped whenever either moved.
    bool nameChanged = false;
    bool wordsChanged = false;
    for (int i = 0; i < live.size(); ++i)
    {
        const auto it = addrToParam.find (live[i].addr.toInt());
        if (it == addrToParam.end())
            continue;
        auto* p = owned[static_cast<size_t> (it->second)];
        const juce::String nm (live[i].displayName());
        if (p->getName (256) != nm)
        {
            p->setDisplayName (nm);
            nameChanged = true;
        }
        // PUSHED EVEN WHEN THE LIST IS EMPTY, for the same reason the value
        // set below is pushed even when it is null. A control's set reference
        // moves with the loaded TYPE, so a control can STOP being an
        // enumeration -- and getText consults the words before the numbers,
        // so a word list left behind would go on naming a member in front of
        // a perfectly good value set. An empty list falls through to the
        // numbers, and then to the raw step, which is the honest order.
        if (p->setEnumLabels (live[i].enumLabels))
            wordsChanged = true;
        p->setValueSet (live[i].values);    // a pointer swap, including to null
    }

    // THE TWO ARE TOLD DIFFERENTLY, AND THAT IS THE POINT.
    //
    // A WORD moving means a drop-down is wrong, and a juce::ComboBox is
    // filled when it is built, so the pages have to be rebuilt -- which is
    // what the generation counter does.
    //
    // A NUMBER moving means only that a value box should read differently,
    // and it already does: getText reads the set that was just swapped in,
    // on whatever thread the host asks. Bumping the generation for that
    // would rebuild every widget on the page -- INCLUDING the ROOM knob
    // under the hand that is turning it, because turning ROOM is precisely
    // what moves the reverb's seconds. So a value-only move is silent here
    // and arrives through the parameter, which is where it belongs.
    //
    // Told to the host from the message thread, through the same AsyncUpdater
    // the device values use -- which the destructor cancels, so a rename
    // landing as the plugin closes cannot reach a dead processor.
    if (nameChanged)
        namesMoved.store (true);
    if (nameChanged || wordsChanged)
        descriptorGen.fetch_add (1);
    triggerAsyncUpdate();
}

// --- the loop ---------------------------------------------------------------

void Fm1BridgeProcessor::audioProcessorParameterChanged (juce::AudioProcessor*, int index, float)
{
    // ANY THREAD, including the audio thread. Atomics only: no lock, no
    // allocation, no MIDI. The decision about whether this is worth a frame is
    // made by the pump, which knows what the device holds.
    if (index < 0 || index >= static_cast<int> (dirty.size()))
        return;                         // the bypass parameter, or a stale index
    writesRequested.fetch_add (1);
    if (dirty[static_cast<size_t> (index)].exchange (1) == 0)
        if (dirtyCount.fetch_add (1) == 0)
            br.wake();                  // only on the 0 -> 1 edge
}

int Fm1BridgeProcessor::pumpWrites (int budget)
{
    // Runs on the bridge thread, inside Fm1Bridge::onPumpWrites.
    const int n = static_cast<int> (owned.size());
    if (n == 0 || dirtyCount.load() == 0)
        return 0;

    int sent = 0, scanned = 0;
    std::vector<std::pair<int, int>> corrections;

    while (scanned < n && sent < budget)
    {
        const int i = pumpCursor;
        pumpCursor = (pumpCursor + 1) % n;
        ++scanned;

        if (dirty[static_cast<size_t> (i)].exchange (0) == 0)
            continue;
        dirtyCount.fetch_sub (1);

        const int wanted = owned[static_cast<size_t> (i)]->intValue();

        // THE LOOP BREAKER, and the only thing standing between a panel move
        // and an infinite round trip. No flag, no generation count: if the
        // instrument is already holding this value there is nothing to say.
        if (! fm1::hostValueNeedsWriting (wanted, deviceValue[static_cast<size_t> (i)].load()))
        {
            echoes.fetch_add (1);
            continue;
        }

        uint8_t clamped = 0;
        const bool wrote = br.writeParamNow (owned[static_cast<size_t> (i)]->address(),
                                             static_cast<uint8_t> (wanted), clamped);

        // THE ECHO WINDOW OPENS HERE, and it opens whether or not the reply
        // came back. A PARAM_SET that timed out is a frame that may still
        // have landed -- writeParamNow says so itself, "a duplicate write is
        // harmless" -- so the instrument may still report it, and a report of
        // our own write is not news either way. Stamped after the call rather
        // than before it so the window covers the change scan that follows the
        // byte moving, not the round trip that preceded it.
        //
        // Reaching here at all means wanted != deviceValue, which means the
        // HOST moved this control. That is what makes the stamp mean "the
        // host is driving this one", with no second signal to keep in step.
        pluginWroteAt[static_cast<size_t> (i)].store (juce::Time::getMillisecondCounter());

        if (! wrote)
        {
            // The write failed. Put the bit back so it is retried rather than
            // silently dropped, and stop for this cycle.
            if (dirty[static_cast<size_t> (i)].exchange (1) == 0)
                dirtyCount.fetch_add (1);
            break;
        }
        ++sent;
        deviceValue[static_cast<size_t> (i)].store (clamped);
        if (clamped != wanted)
            corrections.emplace_back (i, clamped);
    }

    if (! corrections.empty())
    {
        // NOT `fromChange`. The instrument refusing a write is the authority
        // restating itself, not one byte of a moving panel, and the host has
        // to learn it even if a CHANGE overtakes it on the way.
        const juce::ScopedLock sl (inboxLock);
        for (const auto& c : corrections)
            inbox.push_back ({ c.first, c.second, false });
        triggerAsyncUpdate();
    }
    return sent;
}

int Fm1BridgeProcessor::pendingParameterCount() const
{
    // A straight scan, on the message thread, at the editor's refresh rate.
    // 494 compares of two atomics is a few microseconds and it needs no extra
    // counter to go stale: dirtyCount would be cheaper and would be WRONG,
    // because a dirty bit whose value already agrees with the device is an
    // echo about to be suppressed, not a write in flight.
    int n = 0;
    for (size_t i = 0; i < owned.size(); ++i)
        if (dirty[i].load() != 0 || owned[i]->intValue() != deviceValue[i].load())
            ++n;
    return n;
}

void Fm1BridgeProcessor::deviceValueArrived (const fm1::Address& a, uint8_t v, bool isFine)
{
    // Bridge thread. The Q8 fraction belongs to the same control but is not
    // the value a host parameter holds, so it moves the mirror and nothing
    // else -- writing it into the coarse parameter would read as a wild jump.
    if (isFine)
        return;
    const auto it = addrToParam.find (a.toInt());
    if (it == addrToParam.end())
        return;

    const auto i = static_cast<size_t> (it->second);

    // THE AUTHORITY MOVES FIRST, AND IT MOVES UNCONDITIONALLY. Whatever is
    // decided below about telling the host, the instrument holds `v` and
    // everything downstream -- the pump, the in-flight indicator, the
    // staleness test in handleAsyncUpdate -- has to know it. This is also
    // what keeps the suppression below from ever leaving the two sides
    // diverged: a CHANGE the host is not told about still moves the
    // authority, so the pump still sees the disagreement and still writes the
    // host's value, and the two converge on the host's.
    deviceValue[i].store (v);

    const uint32_t now = juce::Time::getMillisecondCounter();

    // IS THIS NEWS, OR THE TAIL OF OUR OWN WRITING? (Fm1Loop.h, and the
    // Ableton ratchet it is there to stop.) While the plugin is still writing
    // this control -- which only happens because the host moved it -- the
    // instrument reporting it back is the plugin hearing its own voice, and
    // pushing that into the host moves the base of every modulation sitting
    // on top of the parameter. One push per round trip, for ever, climbing.
    //
    // Nothing is lost by refusing: the host already holds what it asked for,
    // or it holds something newer and the pump is on its way with it.
    if (! fm1::deviceChangeIsNews (now, pluginWroteAt[i].load()))
    {
        pushesWhileWriting.fetch_add (1);
        return;
    }

    // AND THE PROVENANCE WITH IT (§7). This is the ONE place a stamp is
    // written, which is what makes a stamp mean exactly one thing: THE PANEL
    // moved this control. A dump or a LOAD is deliberately NOT stamped -- it
    // moves every byte at once and flashing 494 controls would say "the panel
    // moved all of these", which is not what happened -- and neither is a
    // CHANGE the plugin caused itself, which is the test just above: the
    // cool-white flash says the device moved it, and lighting it up under a
    // running automation lane would be saying something untrue (and would pin
    // the editor at 30 Hz for as long as the lane ran).
    deviceMoved[i].store (now);
    lastDeviceMove.store (now);

    {
        const juce::ScopedLock sl (inboxLock);
        inbox.push_back ({ it->second, static_cast<int> (v), true });
    }
    triggerAsyncUpdate();
}

void Fm1BridgeProcessor::handleAsyncUpdate()
{
    if (namesMoved.exchange (false))
    {
        // VST3: this becomes restartComponent (kParamTitlesChanged). Reaper,
        // Cubase, Bitwig and Studio One re-read the titles. ABLETON LIVE DOES
        // NOT -- it caches parameter names when the device is created and
        // shows the old label until the plugin is reloaded. That is why the
        // published name leads with the block and the slot ("FX1 S02 DECAY"):
        // the part Live will not refresh is only the trailing label, and the
        // part that says WHICH control this is never moves.
        updateHostDisplay (juce::AudioProcessorListener::ChangeDetails{}
                               .withParameterInfoChanged (true));
    }

    std::vector<Arrival> work;
    {
        const juce::ScopedLock sl (inboxLock);
        work.swap (inbox);
    }
    for (const auto& w : work)
    {
        if (w.index < 0 || w.index >= static_cast<int> (owned.size()))
            continue;
        const auto i = static_cast<size_t> (w.index);
        auto* p = owned[i];
        if (p->intValue() == w.value)
            continue;                   // already there; do not wake the host for nothing

        // THE PANEL HAS MOVED PAST THIS ONE. The instrument scans for changes
        // every 25 ms, so a sweep puts several values in flight at once and
        // this entry was queued on the bridge thread while a newer one was
        // still on the wire. `deviceValue` is the authority and a newer CHANGE
        // has already moved it, so pushing this one steps the host BACKWARDS
        // -- and the dirty bit that push raises no longer agrees with the
        // device, so the pump writes the stale value back and drags the
        // instrument backwards under the hand that is turning it. That is the
        // jitter.
        //
        // Nothing is dropped that is not already superseded: every move of
        // `deviceValue` queued its own arrival, so the newer value is behind
        // this one in the very list being walked.
        //
        // ONLY FOR A 45 CHANGE. A clamp correction and a whole-patch sync are
        // the authority restating itself with nothing newer behind them; see
        // the Arrival comment in the header.
        if (w.fromChange && ! fm1::deviceValueStillCurrent (w.value, deviceValue[i].load()))
        {
            pushesStale.fetch_add (1);
            continue;
        }

        // A SET DIRTY BIT MEANS THE HOST HAS MOVED ON. The device scans for
        // changes every 25 ms, so while a knob is being dragged its reports
        // are always a little behind: by the time "30" arrives the hand is at
        // 35. Writing 30 into the parameter here would drag the knob
        // backwards under the user's finger, and the 35 would be lost.
        //
        // The bit is exactly the right test: it is set only while the host
        // holds a value the instrument has not been told about yet, so the
        // device's opinion is older BY CONSTRUCTION. deviceValue has already
        // been updated by the caller, so the pump still sees the
        // disagreement and still sends 35 on the next cycle -- the value is
        // not dropped, only the backwards step is.
        if (dirty[i].load() != 0)
            continue;
        // THE SINGLE DOOR. setValueNotifyingHost, on the message thread,
        // which is where a VST3 host expects performEdit to come from. It
        // calls our own listener back; that is fine and is the point -- the
        // bit it raises finds host == device and costs one compare.
        p->setValueNotifyingHost (p->convertTo0to1 (static_cast<float> (w.value)));
    }
}

void Fm1BridgeProcessor::syncParametersToPatch (const std::vector<uint8_t>& patch)
{
    if (owned.empty() || patch.size() != paramForOffset.size())
        return;
    std::vector<std::pair<int, int>> work;
    for (size_t off = 0; off < patch.size(); ++off)
    {
        const int i = paramForOffset[off];
        if (i < 0)
            continue;
        // CLAMPED TO THE CONTROL'S OWN MAX, and that is not defensive
        // tidiness -- it removes a disagreement the plugin was inventing.
        //
        // A patch byte is not always something the instrument holds. After a
        // LOAD this runs on the bytes WE SENT (bridge.c's br_load_end sets
        // the shadow to exactly that), so a byte past a control's max would
        // be stored as "what the instrument holds" while the host parameter,
        // whose published range stops at max, necessarily held max. The pump
        // then found host != device, sent one PARAM_SET nobody asked for, and
        // the device's own 45 CHANGE arrived moments later saying the same
        // thing. Clamping makes the two agree at the only value the
        // instrument can actually be in, so the echo is suppressed instead.
        //
        // Nothing is lost if the firmware clamps somewhere other than max:
        // the CHANGE still arrives and still corrects deviceValue. The only
        // thing that goes away is a write that was never needed.
        const int v = juce::jlimit (0, owned[static_cast<size_t> (i)]->maxValue(),
                                    static_cast<int> (patch[off]));
        // THE AUTHORITY FIRST, UNCONDITIONALLY. There used to be a flag here
        // to skip this, and nothing ever passed false; what it would have
        // done is described in adoptPatch, and it is a PARAM_SET per moved
        // byte at an instrument nobody asked to change.
        deviceValue[static_cast<size_t> (i)].store (v);
        if (owned[static_cast<size_t> (i)]->intValue() != v)
            work.emplace_back (i, v);
    }
    if (work.empty())
        return;
    {
        // NOT `fromChange`. A dump, a LOAD or a project restore is the whole
        // truth about the instrument arriving at once; there is no newer byte
        // behind any of these, so the staleness test must not be applied.
        const juce::ScopedLock sl (inboxLock);
        for (const auto& w : work)
            inbox.push_back ({ w.first, w.second, false });
    }
    triggerAsyncUpdate();
}

// --- audio ------------------------------------------------------------------

bool Fm1BridgeProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    return layouts.getMainInputChannelSet() == layouts.getMainOutputChannelSet()
        && ! layouts.getMainOutputChannelSet().isDisabled();
}

void Fm1BridgeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Deliberately empty. The buffer passes through untouched; the only thing
    // to do is clear channels the host gave us as output but not input.
    juce::ScopedNoDenormals noDenormals;
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());
}

juce::AudioProcessorEditor* Fm1BridgeProcessor::createEditor()
{
    return new Fm1BridgeEditor (*this);
}

// --- the project's patch ----------------------------------------------------

void Fm1BridgeProcessor::wholePatchArrived (const std::vector<uint8_t>& p, bool wholeImage)
{
    // A dump or a load is the whole truth about the instrument, so the
    // parameters and the authority both take it. A CHANGE frame is handled
    // byte by byte in deviceValueArrived and must not re-walk 494 entries.
    if (wholeImage)
        syncParametersToPatch (p);

    if (! follow.load())
        return;
    const juce::ScopedLock sl (patchLock);
    patchForProject = p;
    held.store (false);
}

std::vector<uint8_t> Fm1BridgeProcessor::projectPatch() const
{
    const juce::ScopedLock sl (patchLock);
    return patchForProject;
}

juce::String Fm1BridgeProcessor::projectPatchName() const
{
    const juce::ScopedLock sl (patchLock);
    return patchName;
}

void Fm1BridgeProcessor::setProjectPatchName (const juce::String& n)
{
    const juce::ScopedLock sl (patchLock);
    patchName = n;
}

void Fm1BridgeProcessor::setFollowDevice (bool shouldFollow)
{
    follow.store (shouldFollow);
    if (shouldFollow)
    {
        auto snap = br.snapshot();
        if (snap.patchValid)
        {
            {
                const juce::ScopedLock sl (patchLock);
                patchForProject = snap.patch;
            }
            syncParametersToPatch (snap.patch);
        }
        held.store (false);
    }
}

void Fm1BridgeProcessor::adoptPatch (const std::vector<uint8_t>& p, const juce::String& n)
{
    {
        const juce::ScopedLock sl (patchLock);
        patchForProject = p;
        patchName = n;
    }
    // A recalled patch is not what the instrument is playing, so following
    // would immediately throw it away. The parameters take its values so the
    // host shows what WOULD be sent -- and deviceValue takes them too, which
    // is the whole of how "held, not sent" is enforced.
    //
    // THE `true` IS LOAD-BEARING AND IT IS DELIBERATE. An earlier version of
    // this comment said deviceValue was left alone "because the instrument
    // has NOT been given it". That reads as the more honest thing to do and
    // it is the opposite: leaving deviceValue at what the instrument holds
    // puts the host at the recalled value and the authority at the played
    // one, so the pump finds a disagreement on every control the patch moves
    // and fires one PARAM_SET per byte -- turning a recall into a send, at an
    // instrument the owner may be playing. That is the exact failure the
    // policy at the top of PluginProcessor.h exists to prevent, and it is the
    // same reason setStateInformation adopts the restored values.
    //
    // So after this the two sides agree on the recalled value, every dirty
    // bit it raises is swallowed by the pump as an echo, and NOTHING goes to
    // the instrument until sendProjectPatchToDevice is pressed.
    //
    // WHAT THAT COSTS, named rather than hidden: between the recall and the
    // Send, deviceValue says the instrument holds the recalled patch and it
    // does not. A control still sitting at its recalled value therefore
    // cannot be nudged across on its own -- there is nothing to drag it to --
    // and a host lane parked on exactly that value will not reach the
    // instrument either. Both are the Hold policy doing its job, not a
    // swallowed write: a control moved anywhere else, INCLUDING to the value
    // the instrument actually holds, disagrees with deviceValue and is sent
    // normally. The fiction ends at the Send, whose LOAD comes back through
    // wholePatchArrived and makes it true.
    follow.store (false);
    held.store (true);
    syncParametersToPatch (p);
}

void Fm1BridgeProcessor::sendProjectPatchToDevice()
{
    const auto p = projectPatch();
    if (p.empty())
        return;
    br.requestLoad (p);
    // The bridge checks size and magic before a byte leaves and refuses with a
    // log line if either is wrong, so the flag is cleared on the way back
    // through onPatchChanged rather than optimistically here.
    follow.store (true);
}

// --- state ------------------------------------------------------------------

// A PROGRAM CHANGE REACHED THE INSTRUMENT, which cannot answer it: the
// library is here, in this plugin, and that asymmetry is the whole reason
// this function exists.
//
// EVERY FAILURE SAYS SO. A program change that quietly does nothing is the
// worst outcome available here -- it happens mid-set, there is no screen to
// look at, and "the pad did nothing" points at the pad, the DAW, the cable
// and the firmware equally. So an empty slot, a deleted patch and a patch
// from the wrong firmware each produce a line in the log naming which of
// those it was. The only silent path is success.
//
// IT RUNS ON THE BRIDGE'S THREAD, not the message thread. That is why the
// bank is locked internally, why the librarian is asked only for its folder
// (a plain accessor, not the message-thread-only folder scan), and why the
// patch is handed to requestLiveLoad -- which queues it -- rather than being
// written from here.
void Fm1BridgeProcessor::handleProgramChange (int program)
{
    // RECORDED BEFORE THE SLOT IS JUDGED, so the bank page can show which
    // slot the instrument asked for even when the answer is "that one is
    // empty". Seeing the request land on an empty row is how somebody
    // discovers the bank needs filling; showing nothing teaches nothing.
    lastProg.store (program);

    const juce::String slotName (bnk.slot (program));
    if (slotName.isEmpty())
    {
        br.log ("program " + juce::String (program) + ": slot is empty in bank \""
                + juce::String (bnk.name()) + "\" -- nothing sent");
        return;
    }

    // Bank owns no filesystem, so the join happens here. See Fm1Bank.h: the
    // map is pure precisely so protocol_selftest can hold it to its rules
    // without a plugin host.
    const auto file = lib.folder().getChildFile (juce::String (bnk.fileNameFor (program)));
    if (! file.existsAsFile())
    {
        br.log ("program " + juce::String (program) + ": bank names \"" + slotName
                + "\" but no such patch is in " + lib.folder().getFullPathName()
                + " -- renamed or deleted?");
        return;
    }

    juce::String err;
    const auto patch = lib.read (file, err);
    if (patch.empty())
    {
        br.log ("program " + juce::String (program) + ": " + slotName
                + " would not read -- " + err);
        return;
    }

    // doLoad checks the size and the magic against INFO and refuses a patch
    // from another firmware, so this does not second-guess it here -- one
    // gate, in the place that owns the device's own idea of the format.
    br.requestLiveLoad (patch, static_cast<uint8_t> (commitQ.load()));
}

void Fm1BridgeProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    std::vector<uint8_t> p;
    juce::String n;
    {
        const juce::ScopedLock sl (patchLock);
        p = patchForProject;
        n = patchName;
    }

    const auto nfo = br.snapshot().info;

    juce::ValueTree tree (kStateTag);
    tree.setProperty ("version", kStateVer, nullptr);
    tree.setProperty ("name", n, nullptr);
    tree.setProperty ("bytes", (int) p.size(), nullptr);
    tree.setProperty ("magic", p.empty() ? -1 : (int) p[0], nullptr);
    tree.setProperty ("voices", nfo.voices, nullptr);
    tree.setProperty ("params", nfo.params, nullptr);
    tree.setProperty ("globals", nfo.globals, nullptr);
    tree.setProperty ("follow", (bool) follow.load(), nullptr);
    tree.setProperty ("telemetry", br.telemetryEnabled(), nullptr);
    tree.setProperty ("teleInterval", br.telemetryIntervalMs(), nullptr);
    tree.setProperty ("writeBudget", br.writeBudget(), nullptr);
    tree.setProperty ("library", lib.folder().getFullPathName(), nullptr);
    // THE BANK TRAVELS WITH THE SET, as its own text rather than as a path to
    // a .mdbank. A path would make opening last week's Live set depend on a
    // file somewhere else having survived -- which is exactly the dependency
    // a performance set should not have. The same text is what writeTo puts
    // on disk, so a bank exported to a file and one carried in a session
    // cannot drift into two formats.
    tree.setProperty ("bank", juce::String (bnk.toText()), nullptr);
    tree.setProperty ("commitQ", commitQ.load(), nullptr);
    if (! p.empty())
        tree.setProperty ("patch", juce::var (juce::MemoryBlock (p.data(), p.size())), nullptr);

    juce::MemoryOutputStream out (dest, false);
    tree.writeToStream (out);
}

void Fm1BridgeProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0)
        return;

    juce::MemoryInputStream in (data, static_cast<size_t> (size), false);
    auto tree = juce::ValueTree::readFromStream (in);
    if (! tree.hasType (kStateTag))
        return;

    const auto libPath = tree.getProperty ("library", juce::String()).toString();
    if (libPath.isNotEmpty())
        lib.setFolder (juce::File (libPath));

    // Absent in a session saved before banks existed, which reads back as an
    // empty bank at the default boundary -- the behaviour that set already
    // had, since a program change did nothing at all then.
    const auto bankText = tree.getProperty ("bank", juce::String()).toString();
    if (bankText.isNotEmpty())
        bnk.fromText (bankText.toStdString());
    setCommitQuantize ((int) tree.getProperty ("commitQ", fm1::cqBar));

    br.setTelemetryEnabled ((bool) tree.getProperty ("telemetry", true));
    br.setTelemetryIntervalMs ((int) tree.getProperty ("teleInterval", 1000));
    br.setWriteBudget ((int) tree.getProperty ("writeBudget", fm1::Fm1Bridge::kDefaultWriteBudget));

    const auto* mb = tree.getProperty ("patch").getBinaryData();
    if (mb == nullptr || mb->getSize() == 0)
        return;

    std::vector<uint8_t> p (static_cast<const uint8_t*> (mb->getData()),
                            static_cast<const uint8_t*> (mb->getData()) + mb->getSize());
    {
        const juce::ScopedLock sl (patchLock);
        patchForProject = p;
        patchName = tree.getProperty ("name", "untitled").toString();
    }

    // THE DECISION, enforced here: held, not sent. See the argument at the top
    // of PluginProcessor.h.
    follow.store (false);
    held.store (true);

    // AND THE SAME FOR THE 494. The host has already restored its own
    // parameter values around this call; adopting them as deviceValue means
    // the pump finds no disagreement and sends nothing. Without this line,
    // opening a project would fire 494 PARAM_SETs at an instrument nobody
    // asked to change -- the automation-shaped version of the auto-restore
    // this plugin refuses to do with patches.
    for (size_t i = 0; i < owned.size(); ++i)
    {
        deviceValue[i].store (owned[i]->intValue());
        if (dirty[i].exchange (0) != 0)
            dirtyCount.fetch_sub (1);
    }
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Fm1BridgeProcessor();
}
