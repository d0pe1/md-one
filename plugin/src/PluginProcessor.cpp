// SPDX-License-Identifier: GPL-3.0-only

#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Fm1SendOnConnect.h"

#include <set>

namespace
{
// The project blob. Versioned, because a patch restored into a plugin that
// reads it differently is the same quiet failure a patch from the wrong
// firmware is.
constexpr const char* kStateTag = "MDONE_BRIDGE";
constexpr int         kStateVer = 2;

// JUCE'S AudioParameterInt REPORTS ITSELF CONTINUOUS, and for this one that
// is wrong in a way you can see: Live draws a continuous lane, so putting a
// clip envelope on slot 12 becomes an exercise in aim instead of a click,
// and a lane that lands a hair off reads back as slot 11 at the gig.
//
// Every other parameter this plugin publishes already says isDiscrete --
// Fm1Parameter.h:196 -- and this is the one a human actually draws by hand,
// so it says so too. 128 steps, one per slot.
struct ProgramParameter final : juce::AudioParameterInt
{
    using juce::AudioParameterInt::AudioParameterInt;
    bool isDiscrete() const override { return true; }
};
} // namespace

Fm1BridgeProcessor::Fm1BridgeProcessor()
    : juce::AudioProcessor (BusesProperties()
                                .withInput ("In", juce::AudioChannelSet::stereo(), true)
                                .withOutput ("Out", juce::AudioChannelSet::stereo(), true))
{
    // THE PROGRAM FADER IS PUBLISHED FIRST, and the order is the point: it
    // puts the one parameter a performer reaches for at the top of a list of
    // five hundred and twenty they will scroll past. Live shows parameters in
    // the order the plugin adds them.
    //
    // IT ALSO HAS TO EXIST WITHOUT A DEVICE. Everything below comes from the
    // cached descriptor walk and there is none on a first run -- but the bank
    // and the librarian are this plugin's own, so slot selection works on a
    // machine the instrument has never been plugged into. Automation drawn
    // there still means something when it reaches the stage.
    //
    // POSITION IS FREE TO A SAVED SET, AND NOT FREE INSIDE THIS CLASS.
    // VST3 and AU both key automation on the ID -- hashed from the string
    // below -- so a session restored into a future build finds its lanes
    // wherever they sit. What is NOT free is the host index, which arrives
    // in audioProcessorParameterChanged and used to be treated as an index
    // into owned[]. Publishing anything ahead of the device's controls
    // breaks that silently; hostToOwned exists because of it.
    addParameter (progParam = new ProgramParameter (
        juce::ParameterID ("program", 1), "PROGRAM",
        0, fm1::Bank::kSlots - 1, 0,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction ([this] (int v, int) { return programText (v); })));

    // A FADER NOBODY HAS TOUCHED IS NOT A REQUEST. Without this the poll
    // finds the parameter sitting at its default, sees that no slot has been
    // acted on, decides it has been asked for slot 0 -- and loads slot 0 over
    // whatever the performer had on the instrument, a second after the plugin
    // appears. Adopting the value here makes the FIRST MOVE the first
    // request, which is what a fader means.
    adoptFaderWithoutSending();

    // THE PARAMETERS COME FIRST, before anything can be asked about them. A
    // host reads this list once; see the argument in Fm1DeviceProfile.h.
    buildParametersFromProfile();

    br.seedDirectory (dir);
    br.onPatchChanged = [this] (const std::vector<uint8_t>& p, bool whole)
    { wholePatchArrived (p, whole); };
    br.onDeviceValue = [this] (const fm1::Address& a, uint8_t v, bool fine)
    { deviceValueArrived (a, v, fine); };
    br.onConnected = [this] (const std::vector<uint8_t>& p) { deviceConnected (p, true); };
    br.onProgramChange = [this] (int program, int) { handleProgramChange (program); };
    br.onDescriptorsChanged = [this] (bool renamed) { descriptorsChanged (renamed); };
    br.onPumpWrites = [this] (int budget) { return pumpWrites (budget); };

    // THE MIDI REMOTE, on a port of its own. Fm1Remote.h has the argument
    // for why this does not go through the host's MIDI graph, and the list
    // of what it deliberately cannot reach.
    rem.onMessage = [this] (const juce::MidiMessage& m) { handleRemoteMidi (m); };
    rem.onLog     = [this] (const juce::String& l) { br.log (l); };

    addListener (this);
    br.startBridge();
    rem.start();
}

Fm1BridgeProcessor::~Fm1BridgeProcessor()
{
    // THE REMOTE GOES FIRST. Its callbacks reach into this object, so the
    // port has to be shut and its MIDI thread joined before anything they
    // touch starts being torn down -- stop() does both.
    rem.stop();
    rem.onMessage = nullptr;
    rem.onLog = nullptr;

    removeListener (this);
    cancelPendingUpdate();
    br.onPatchChanged = nullptr;
    br.onConnected = nullptr;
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

    // THE FADER IS IN THE PROOF TOO. "program" is not a well-formed device id
    // -- those are 'p' followed by six letters in A..P, and parseParamStringId
    // rejects this one -- but the guard is about the HASH, not the spelling,
    // and a string outside the space can still land on a triple's value. It
    // is seeded first so a collision is reported against the fader, which is
    // the one that would have to be renamed.
    ids.insert (fm1::juceStringHash ("program") & 0x7FFFFFFFu);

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

    // HOST INDEX -> OWNED INDEX, built once, read on the audio thread.
    //
    // Not every published parameter is a device control: PROGRAM selects a
    // bank slot and answers to nothing on the instrument. The listener is
    // handed the HOST's index and has to find the owned one, and doing that
    // by arithmetic is what broke the pump the first time -- see the comment
    // in audioProcessorParameterChanged. A table costs one array read and
    // cannot be wrong about an ordering it did not assume.
    hostToOwned.assign (static_cast<size_t> (getParameters().size()), -1);
    for (size_t i = 0; i < owned.size(); ++i)
    {
        const int h = owned[i]->getParameterIndex();
        if (h >= 0 && h < static_cast<int> (hostToOwned.size()))
            hostToOwned[static_cast<size_t> (h)] = static_cast<int> (i);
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
    //
    // THE INDEX IS THE HOST'S, NOT OURS, and conflating the two was a real
    // bug: publishing PROGRAM ahead of the device's controls shifted every
    // host index by one, so each knob marked its NEIGHBOUR dirty. The pump
    // then found that neighbour already holding the value it was asked to
    // send, wrote nothing, and counted an echo -- a drag that moved the
    // instrument not at all while every counter said the plugin was working.
    // The last control fell off the end of the array and was dropped outright.
    //
    // So the mapping is a table rather than arithmetic. An offset would have
    // fixed this one case and left the same trap set for the next parameter
    // that is not a device control.
    if (index < 0 || index >= static_cast<int> (hostToOwned.size()))
        return;                         // the bypass parameter, or a stale index
    const int owner = hostToOwned[static_cast<size_t> (index)];
    if (owner < 0)
        return;                         // PROGRAM: it has no device address
    writesRequested.fetch_add (1);
    if (dirty[static_cast<size_t> (owner)].exchange (1) == 0)
        if (dirtyCount.fetch_add (1) == 0)
            br.wake();                  // only on the 0 -> 1 edge
}

juce::String Fm1BridgeProcessor::programText (int slot) const
{
    const juce::String name (bnk.slot (slot));
    // AN EMPTY SLOT SAYS SO IN THE HOST. Live shows this string in the
    // automation lane's value readout, which is the only place somebody
    // drawing a lane will look -- so a slot with nothing in it has to be
    // visible there, not only in the bank page they are not looking at.
    return juce::String (slot) + (name.isEmpty() ? " --" : " " + name);
}

// --- the MIDI remote --------------------------------------------------------
//
// BOTH RUN ON THE MIDI THREAD, so both do the same two things: store a number
// and wake somebody else. A MIDI callback that reads a file is a MIDI callback
// that can stall, and this one shares a thread with nothing it can afford to
// delay.
//
// Neither loads a patch. They move the PROGRAM parameter, and the poll that
// already watches it does the rest -- see the note in the header.

void Fm1BridgeProcessor::handleRemoteMidi (const juce::MidiMessage& m)
{
    const auto cmd = fm1::decodeRemote (m);

    switch (cmd.kind)
    {
        case fm1::RemoteCommand::selectSlot:   remoteSelectSlot (cmd.value, cmd.immediate); break;
        case fm1::RemoteCommand::nudgeSlot:    remoteNudgeSlot (cmd.value); break;
        case fm1::RemoteCommand::commitPolicy: setCommitQuantize (cmd.value); break;

        case fm1::RemoteCommand::resend:
            remoteResend.store (true);
            br.wake();
            break;

        case fm1::RemoteCommand::nothing:
        default:
            break;
    }
}

void Fm1BridgeProcessor::remoteSelectSlot (int program, bool immediate)
{
    if (program < 0 || program >= fm1::Bank::kSlots)
        return;

    // THE "WHEN" TRAVELS BESIDE THE SLOT, not inside it. The request reaches
    // the bank as a fader move, and a fader has room for a slot number and
    // nothing else -- so a hard note's "now" is left here for
    // handleProgramChange to pick up when the poll gets to it.
    //
    // Last one wins if two notes land in the same block, which is the rule
    // the slot number itself already follows: somebody who sent two requests
    // inside a millisecond has said which one they meant last.
    remoteCommitNow.store (immediate);

    remoteFaderTo.store (program);
    triggerAsyncUpdate();
}

void Fm1BridgeProcessor::remoteNudgeSlot (int delta)
{
    if (progParam == nullptr)
        return;

    // FROM WHATEVER IS ALREADY QUEUED, not from the parameter, so two stomps
    // in quick succession step twice. Reading the parameter would read a
    // value the message thread has not been given yet, and the second press
    // would land on the same slot as the first.
    const int from = remoteFaderTo.load();
    const int base = from >= 0 ? from : progParam->get();

    // CLAMPED, NOT WRAPPED. A bank is a sequence someone arranged, and the
    // last slot rolling round to the first mid-set is a jump nobody asked
    // for -- holding at the end is the behaviour a performer can predict.
    // A SWITCH HAS NO VELOCITY, so it cannot ask for "now" and does not try.
    // A stomp takes the boundary the bank page is set to, which is what a
    // performer who set that boundary is expecting it to do.
    remoteSelectSlot (juce::jlimit (0, fm1::Bank::kSlots - 1, base + delta), false);
}

// TAKE THE FADER'S CURRENT VALUE AS ALREADY ANSWERED.
//
// Used at construction and after a project restore, which are the two moments
// the parameter acquires a value nobody asked for -- a default, or a number
// the session saved. Pushing a patch at either would overwrite the sound the
// performer actually has: on restore the plugin already reloads the project's
// own patch, which carries any tweaking they did after choosing the slot, and
// the slot would silently throw that away.
void Fm1BridgeProcessor::adoptFaderWithoutSending()
{
    if (progParam == nullptr)
        return;
    const int v = progParam->get();
    progSeen.store (v);
    progActed.store (v);
    progEcho.store (-1);
    progMovedAt.store (juce::Time::getMillisecondCounter());
}

// SETTLE, THEN SEND. Called once per bridge cycle, on the bridge thread.
//
// The whole problem is that a fader is continuous and a patch is not. See
// kProgSettleMs in the header for why that is not negotiable.
void Fm1BridgeProcessor::pollProgramFader()
{
    if (progParam == nullptr)
        return;

    // SEND THE CURRENT SLOT AGAIN, asked for from the remote port. The slot
    // has not changed, so there is nothing for the settle to watch and the
    // request goes straight through -- it is a deliberate press, not a value
    // sliding past. lastProgram() rather than the fader, because that is the
    // slot the instrument was actually given: if it is -1 nothing has been
    // chosen yet and there is nothing to repeat.
    if (remoteResend.exchange (false))
    {
        const int again = lastProg.load();
        if (again < 0)
            br.log ("remote: resend asked for, but no slot has been sent yet.");
        else
        {
            br.log ("remote: sending slot " + juce::String (again) + " again");
            handleProgramChange (again, false);
        }
    }

    const int      want = progParam->get();
    const uint32_t now  = juce::Time::getMillisecondCounter();

    // A VALUE WE WROTE IS NOT A REQUEST, and this is the subtle one.
    //
    // When a 49 PC frame or the Recall button picks a slot, the fader is
    // moved to match -- but that write lands on the message thread a moment
    // later, and until it does the fader still reads the PREVIOUS slot. A
    // poll that ran in that window would see a settled fader disagreeing
    // with progActed and dutifully load the patch the program change had
    // just replaced. The instrument would answer a program change by
    // reverting it.
    //
    // So after writing, the poll stops watching until it sees its own value
    // come back. Nothing here is racy: every field is touched on this
    // thread, and the fader is the only thing read across one.
    if (const int echo = progEcho.load(); echo >= 0)
    {
        if (want == echo || now - progEchoAt.load() > kProgEchoTimeoutMs)
        {
            progEcho.store (-1);
            progSeen.store (want);
        }
        return;
    }

    // STILL MOVING. Every new value restarts the clock, so a drag across the
    // whole bank -- or an automation ramp drawn as a line rather than steps
    // -- sends exactly nothing until it comes to rest.
    if (want != progSeen.exchange (want))
    {
        progMovedAt.store (now);
        return;
    }

    if (want == progActed.load())
        return;                     // at rest on the slot that is already loaded

    if (now - progMovedAt.load() < kProgSettleMs)
        return;                     // at rest, but not yet for long enough

    br.log ("bank: the PROGRAM fader settled on slot " + juce::String (want));
    handleProgramChange (want, false);
}

int Fm1BridgeProcessor::pumpWrites (int budget)
{
    // Runs on the bridge thread, inside Fm1Bridge::onPumpWrites.

    // BEFORE THE EARLY RETURN BELOW, which fires whenever no parameter is
    // dirty -- that is to say, almost always, and certainly whenever the
    // only thing that has moved is the fader. It also has to run when there
    // is no device profile at all, because selecting a slot does not need
    // one.
    pollProgramFader();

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
    // THE FADER FOLLOWS THE INSTRUMENT. A 49 PC frame or the Recall button
    // chose a slot, so the parameter has to agree -- otherwise the host and
    // the device hold different opinions about what is loaded, and the next
    // automation block silently reverts the one that was played.
    //
    // Through the same door as every other host write, and for the same
    // reason: setValueNotifyingHost on the message thread is where a VST3
    // host expects performEdit to come from. If Live has automation playing
    // on this lane it will overwrite this on the next block, which is right
    // -- a written lane outranks a pedal.
    if (const int toHost = progToHost.exchange (-1); toHost >= 0 && progParam != nullptr)
        progParam->setValueNotifyingHost (progParam->convertTo0to1 ((float) toHost));

    // A FOOT SWITCH OR A PROGRAM CHANGE ON THE REMOTE PORT MOVED THE FADER.
    //
    // WRAPPED IN A GESTURE, unlike the write above. That one is the plugin
    // telling the host what the instrument did; this one is a real edit, and
    // a host in automation-write mode should record it as one. Without the
    // gesture Live has a value change with no beginning and no end, and
    // whether it writes a lane is anyone's guess.
    //
    // Not suppressed by the echo guard, deliberately: this IS a request, so
    // the poll should see the fader move, debounce it with everything else
    // and answer it exactly as it answers a mouse.
    if (const int fromRemote = remoteFaderTo.exchange (-1);
        fromRemote >= 0 && progParam != nullptr)
    {
        const float norm = progParam->convertTo0to1 ((float) fromRemote);
        progParam->beginChangeGesture();
        progParam->setValueNotifyingHost (norm);
        progParam->endChangeGesture();
    }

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

void Fm1BridgeProcessor::processBlock (juce::AudioBuffer<float>& buffer,
                                       juce::MidiBuffer& midi)
{
    // THE AUDIO PASSES THROUGH UNTOUCHED. The only thing to do is clear
    // channels the host gave us as output but not input.
    juce::ScopedNoDenormals noDenormals;
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());

    // THE HOST'S OWN MIDI, which is the short way round.
    //
    // A program change means "load a slot", and the slots are HERE -- the
    // instrument holds one patch in flash and the library is the plugin's.
    // So the only reason a program change ever went to the hardware was that
    // this plugin could not be sent one: the DAW played it at the device's
    // port, the firmware noticed, and reported it back as 49 PC purely so
    // the plugin could be told. That round trip bought nothing and cost the
    // device's port having to be routed and enabled in the DAW.
    //
    // Both routes still work, and they end in the same place. The 49 PC path
    // stays because a program change can reach the instrument from somewhere
    // that is not this host at all -- a hardware sequencer on the DIN chain
    // -- and the firmware is the only thing that can see those.
    //
    // NOTHING IS CONSUMED. The buffer is passed on exactly as it arrived: a
    // program change this plugin acted on may well also be meant for
    // something further down the chain, and silently eating other devices'
    // mail is not this one's business.
    //
    // REALTIME-SAFE. handleRemoteMidi is an atomic store and at most a wake,
    // which is what audioProcessorParameterChanged already does from here.
    // No allocation, no lock, no file.
    for (const auto meta : midi)
        handleRemoteMidi (meta.getMessage());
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

// --- send on connect --------------------------------------------------------
//
// THE ONLY PATH IN THIS PLUGIN THAT CHANGES AN INSTRUMENT'S SOUND WITH
// NOBODY PRESSING ANYTHING. The argument for why it is allowed to exist, and
// what it had to pay to exist, is at the top of PluginProcessor.h; the
// decision it acts on is in Fm1SendOnConnect.h and is pinned by the gate.
//
// Bridge thread, inside the handshake. Everything here is either a read, a
// file write, or a queued job -- nothing blocks the bridge waiting on the
// instrument, and the load this may ask for is processed after the handshake
// finishes, in the ordinary job queue, through the ordinary doLoad.

juce::String Fm1BridgeProcessor::lastConnectSendReport() const
{
    const juce::ScopedLock sl (patchLock);
    return connectSendReport;
}

juce::File Fm1BridgeProcessor::backUpDeviceBuffer (const std::vector<uint8_t>& devicePatch) const
{
    if (devicePatch.empty())
        return {};

    // DOCUMENTS, NOT A SCRATCH FOLDER. These bytes are the sound somebody had
    // on the instrument a second ago and they exist nowhere else -- a temp
    // directory that a reboot may clear is not where that belongs.
    auto dir = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                   .getChildFile ("MD-One")
                   .getChildFile ("backups");
    if (dir.createDirectory().failed())
        return {};

    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d-%H%M%S");
    auto f = dir.getChildFile ("connect-" + stamp + "-device.mdpatch");

    // NEVER ON TOP OF ONE THAT IS ALREADY THERE. Two connects inside the same
    // second is a cable being wiggled, and the first buffer is the one worth
    // keeping -- the second is already a copy of whatever the first send left.
    for (int n = 2; f.existsAsFile() && n < 100; ++n)
        f = dir.getChildFile ("connect-" + stamp + "-" + juce::String (n) + "-device.mdpatch");
    if (f.existsAsFile())
        return {};

    return f.replaceWithData (devicePatch.data(), devicePatch.size()) ? f : juce::File();
}

void Fm1BridgeProcessor::deviceConnected (const std::vector<uint8_t>& devicePatch,
                                          bool mayArmCatchUp)
{
    const auto r = fm1::decideSendOnConnect (projectPatch(), devicePatch,
                                             sendOnConnect.load());
    juce::String line (r.why);

    // A CONNECT THAT THE SET WAS NOT PRESENT FOR, remembered so the state
    // restore can finish the job. Only these two verdicts can be the race:
    // both of them are reached without looking at the instrument at all, so
    // both are exactly what an un-restored set looks like. Every other
    // verdict means the set WAS there and was answered, and re-running it
    // later -- on an A/B, say -- is the thing that must not happen.
    if (mayArmCatchUp
        && (r.kind == fm1::ConnectSend::disabled || r.kind == fm1::ConnectSend::noSetPatch))
    {
        {
            const juce::ScopedLock sl (patchLock);
            connectBuffer = devicePatch;
        }
        connectCatchUp.store (true);
    }

    switch (r.kind)
    {
        case fm1::ConnectSend::send:
        {
            // THE BACKUP IS A PRECONDITION, not a courtesy. A send whose undo
            // does not exist is the one outcome this feature must never
            // produce, so a backup that cannot be written cancels the send
            // and says so loudly -- the instrument keeps what it had, which
            // is the safe side of the failure.
            const auto backup = backUpDeviceBuffer (devicePatch);
            if (backup == juce::File())
            {
                line = "NOTHING WAS SENT. " + line
                     + "  -- but the instrument's own buffer could not be written to "
                       "Documents\\MD-One\\backups, and a send with no way back is not "
                       "one this will make. The instrument keeps what it holds.";
                break;
            }

            line += "  The instrument's own buffer is saved at " + backup.getFullPathName()
                  + " -- recall that file to put it back.";
            sendProjectPatchToDevice();
            break;
        }

        case fm1::ConnectSend::alreadyMatches:
            // AND THE BANNER MUST STOP SAYING OTHERWISE. "HELD and has not
            // been sent" means the plugin and the instrument are telling two
            // different stories; when they agree byte for byte it is simply
            // false, and a banner that cries wolf on every connect is a
            // banner nobody reads on the connect that matters.
            //
            // Reachable only with the opt-in on -- `disabled` returns before
            // any comparison -- so a set that never asked for this keeps
            // exactly the behaviour it had.
            setFollowDevice (true);
            break;

        case fm1::ConnectSend::disabled:
        case fm1::ConnectSend::noSetPatch:
        case fm1::ConnectSend::deviceNotRead:
        case fm1::ConnectSend::wrongFormat:
        default:
            break;
    }

    // SAID EVERY TIME, including the four that did nothing. The outcome
    // hardest to tell from a broken feature is the one where it correctly
    // stays its hand, and a log with no line for it is how a person decides
    // the whole thing never ran.
    br.log ("send on connect: " + line);
    {
        const juce::ScopedLock sl (patchLock);
        connectSendReport = line;
    }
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
void Fm1BridgeProcessor::handleProgramChange (int program, bool moveFader)
{
    // RECORDED BEFORE THE SLOT IS JUDGED, so the bank page can show which
    // slot the instrument asked for even when the answer is "that one is
    // empty". Seeing the request land on an empty row is how somebody
    // discovers the bank needs filling; showing nothing teaches nothing.
    lastProg.store (program);

    // AND SO IS THE FADER'S BOOKKEEPING, before any of the early returns
    // below. A fader resting on an empty slot has been answered -- badly,
    // but answered -- and if progActed were only set on success the poll
    // would ask again every cycle and write that same complaint into the log
    // ten times a second.
    progActed.store (program);

    if (moveFader)
    {
        progEcho.store (program);
        progEchoAt.store (juce::Time::getMillisecondCounter());
        progToHost.store (program);
        triggerAsyncUpdate();
    }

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
    // THE NOTE'S OWN ANSWER TO "WHEN", if it had one. A hard note asked to
    // cut immediately; everything else takes the boundary the bank page is
    // set to.
    //
    // Cleared as it is read, so it cannot colour the next request. The next
    // one may well come from somewhere with no opinion at all -- the fader,
    // the Recall button, or the instrument's own panel via 49 PC -- and
    // those must not inherit a stomp's urgency.
    const uint8_t policy = remoteCommitNow.exchange (false)
                         ? static_cast<uint8_t> (fm1::cqNow)
                         : static_cast<uint8_t> (commitQ.load());

    br.requestLiveLoad (patch, policy);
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
    // PER SET, which is the whole point: the rig's set can ask for its sound
    // back on every connect without arming it for every other session that
    // happens to open this plugin.
    tree.setProperty ("sendOnConnect", (bool) sendOnConnect.load(), nullptr);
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
    tree.setProperty ("remotePort", rem.portFragment(), nullptr);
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

    // THE RESTORED FADER IS NOT A REQUEST EITHER. A session reopening is not
    // somebody asking for a slot -- and the project's own patch, restored
    // below, is the better answer anyway: it carries whatever was tweaked
    // after the slot was chosen, which the slot itself does not.
    //
    // Ordering is the host's: if it sets parameters AFTER this, one load
    // lands on the slot the session saved. That is the right sound by a
    // different route, not a wrong one, which is why it is left alone rather
    // than guarded against.
    adoptFaderWithoutSending();

    // DEFAULTS TO THE STOCK NAME for a set saved before the remote existed,
    // so an old project gains it rather than ending up with no port at all.
    rem.setPortFragment (tree.getProperty ("remotePort",
                                           fm1::Fm1Remote::kDefaultPortFragment).toString());

    // ABSENT IN EVERY SET SAVED BEFORE THIS EXISTED, and absent reads back
    // as false -- which is the shipped refusal. An old set cannot acquire an
    // automatic send by being opened in a newer plugin.
    sendOnConnect.store ((bool) tree.getProperty ("sendOnConnect", false));

    br.setTelemetryEnabled ((bool) tree.getProperty ("telemetry", true));
    br.setTelemetryIntervalMs ((int) tree.getProperty ("teleInterval", 1000));
    br.setWriteBudget ((int) tree.getProperty ("writeBudget", fm1::Fm1Bridge::kDefaultWriteBudget));

    const auto* mb = tree.getProperty ("patch").getBinaryData();
    if (mb == nullptr || mb->getSize() == 0)
    {
        // No patch, but the set may still have asked for a send and a
        // connect may still be waiting on it. Say so rather than leaving a
        // connect armed forever against a set that has nothing to give it.
        catchUpConnectIfWaiting();
        return;
    }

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

    // LAST, because it may send: everything above has to be true first. The
    // patch is in place, the opt-in is restored, and the 494 have been
    // adopted, so the decision that runs now sees the set the host just
    // opened rather than a half-restored one.
    catchUpConnectIfWaiting();
}

// THE CONNECT THAT BEAT THE SET HOME. At most once per connect -- the
// exchange is the one-shot -- and `false` forbids the re-run from arming
// another, so no chain of state restores can keep reaching back to a
// handshake that happened hours ago. See deviceConnected.
void Fm1BridgeProcessor::catchUpConnectIfWaiting()
{
    if (! connectCatchUp.exchange (false))
        return;

    std::vector<uint8_t> buf;
    {
        const juce::ScopedLock sl (patchLock);
        buf = connectBuffer;
    }
    deviceConnected (buf, false);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Fm1BridgeProcessor();
}
