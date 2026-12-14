// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Bridge.h"

#include "Fm1UnitPick.h"

#include <algorithm>

namespace fm1
{

namespace
{
constexpr int kMaxLog = 200;
constexpr int kMaxChangeLines = 300;
constexpr int kProbeIntervalMs = 1000;

juce::String nowStamp()
{
    const auto t = juce::Time::getCurrentTime();
    return t.formatted ("%H:%M:%S");
}
} // namespace

juce::String statusText (Fm1Bridge::Status s)
{
    switch (s)
    {
        case Fm1Bridge::Status::stopped:     return "stopped";
        case Fm1Bridge::Status::searching:   return "no MD-One";
        case Fm1Bridge::Status::portBusy:    return "PORT BUSY";
        case Fm1Bridge::Status::handshaking: return "handshaking";
        case Fm1Bridge::Status::mismatch:    return "LAYOUT MISMATCH";
        case Fm1Bridge::Status::connected:   return "connected";
    }
    return "?";
}

Fm1Bridge::Fm1Bridge() : juce::Thread ("FM-1 bridge") {}

Fm1Bridge::~Fm1Bridge()
{
    stopBridge();
}

void Fm1Bridge::startBridge()
{
    if (! isThreadRunning())
        startThread (juce::Thread::Priority::normal);
}

void Fm1Bridge::stopBridge()
{
    signalThreadShouldExit();
    rxReady.signal();
    stopThread (3000);
    closePorts();
    setStatus (Status::stopped, "the bridge thread is not running");
}

// --- the message-thread side ------------------------------------------------

Fm1Bridge::Snapshot Fm1Bridge::snapshot() const
{
    const juce::ScopedLock sl (lock);
    Snapshot copy = state;
    if (copy.teleValid)
        copy.teleAgeMs = juce::Time::currentTimeMillis() - copy.teleAgeMs;
    return copy;
}

ParameterDirectory Fm1Bridge::directory() const
{
    const juce::ScopedLock sl (lock);
    return dir;
}

void Fm1Bridge::post (Job job)
{
    {
        const juce::ScopedLock sl (jobLock);
        // One job of a kind is enough. A user who clicks Dump five times wants
        // one fresh dump, not five round trips queued against an instrument
        // whose MIDI gap is the thing being measured. A describe is keyed by
        // what it describes, so a refresh of FX1 does not swallow one of FX2.
        for (const auto& j : jobs)
            if (j.type == job.type && job.type != Job::Type::load
                && (job.type != Job::Type::describe || (j.a == job.a && j.b == job.b)))
                return;
        jobs.push_back (std::move (job));
    }
    notify();
    rxReady.signal();
}

bool Fm1Bridge::takeJob (Job& out)
{
    const juce::ScopedLock sl (jobLock);
    if (jobs.empty())
        return false;
    out = std::move (jobs.front());
    jobs.pop_front();
    return true;
}

void Fm1Bridge::requestDump() { post ({ Job::Type::dump, {}, false }); }

void Fm1Bridge::requestDescribe (int block, int instance)
{
    Job j;
    j.type = Job::Type::describe;
    j.a = block;
    j.b = instance;
    post (std::move (j));
}

void Fm1Bridge::seedDirectory (const ParameterDirectory& d)
{
    jassert (! isThreadRunning());
    const juce::ScopedLock sl (lock);
    dir = d;
    state.descriptorsValid = d.isAuthoritative();
    state.descriptorBytes = static_cast<int> (d.rawStream().size());
}

void Fm1Bridge::setWriteBudget (int perCycle)
{
    writeBudgetPerCycle.store (juce::jlimit (1, 256, perCycle));
}

void Fm1Bridge::requestLoad (const std::vector<uint8_t>& patch)
{
    post ({ Job::Type::load, patch, false });
}

// The same job with the policy byte attached. It reuses Job's existing `flag`
// and `a` rather than growing the struct: `flag` is already "the bool this
// job type needs" for subscribe, and a second load entry point with its own
// payload type would duplicate the queue's only interesting property -- that
// writes to the instrument happen one at a time, in order, off the message
// thread.
void Fm1Bridge::requestLiveLoad (const std::vector<uint8_t>& patch, uint8_t commitQ)
{
    post ({ Job::Type::load, patch, true, static_cast<int> (commitQ) });
}

void Fm1Bridge::requestSave() { post ({ Job::Type::save, {}, false }); }

void Fm1Bridge::setSubscribed (bool on)
{
    wantSubscribe.store (on);
    post ({ Job::Type::subscribe, {}, on });
}

void Fm1Bridge::setTelemetryEnabled (bool on) { teleOn.store (on); }

void Fm1Bridge::setTelemetryIntervalMs (int ms)
{
    teleIntervalMs.store (juce::jmax (kMinTelemetryIntervalMs, ms));
}

void Fm1Bridge::requestTelemetryClear()
{
    teleClearNext.store (true);
    post ({ Job::Type::telemetry, {}, true });
}

// --- MIDI in ----------------------------------------------------------------

void Fm1Bridge::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
{
    if (! m.isSysEx())
        return;
    const auto* d = m.getSysExData();
    const int n = m.getSysExDataSize();
    if (d == nullptr || n < 4)
        return;
    // Only frames addressed to the bridge. The M-UPGRADE updater shares this
    // port and its dialect never carries 7D 4D 31; taking its mail here would
    // break the installer the same way it would on the device.
    //
    // EXCEPT THE ONE REPLY WE ASKED FOR. The identity packet is the vendor's
    // dialect by necessity -- it is the firmware's own answer to "who are
    // you", and the question had to be asked in the language the firmware
    // answers. Dropping it here is what made the identity gate reject the
    // correct instrument on the bench: the query went out, the unit answered,
    // and this line threw the answer away before anything could read it.
    //
    // It goes in a queue of its own. Putting it in rx would hand a packet
    // parseFrame cannot read to every await() in the file, and a reply nobody
    // can parse but everybody has to step over is the shape of the 0x49 bug
    // already recorded in tools/fm1_bridge.py.
    if (d[0] != kId0 || d[1] != kId1 || d[2] != kId2)
    {
        if (! identityFromReply (d, (size_t) n).empty())
        {
            const juce::ScopedLock sl (rxLock);
            if (idRx.size() > 8)
                idRx.pop_front();
            idRx.emplace_back (d, d + n);
            rxReady.signal();
        }
        return;
    }
    {
        const juce::ScopedLock sl (rxLock);
        if (rx.size() > 256)
            rx.pop_front();     // a reply nobody is waiting for; do not grow without bound
        rx.emplace_back (d, d + n);
    }
    rxReady.signal();
}

void Fm1Bridge::handlePartialSysexMessage (juce::MidiInput*, const juce::uint8*, int, double)
{
    // JUCE delivers complete SysEx through handleIncomingMidiMessage; a
    // partial is a frame still arriving and there is nothing useful to do
    // with half of one.
}

// --- the bridge thread ------------------------------------------------------

void Fm1Bridge::setStatus (Status s, const juce::String& detail)
{
    bool changed = false;
    {
        const juce::ScopedLock sl (lock);
        changed = (state.status != s || state.detail != detail);
        state.status = s;
        state.detail = detail;
    }
    if (changed)
        sendChangeMessage();
}

void Fm1Bridge::logLine (const juce::String& line)
{
    {
        const juce::ScopedLock sl (lock);
        state.log.add (nowStamp() + "  " + line);
        while (state.log.size() > kMaxLog)
            state.log.remove (0);
    }
    sendChangeMessage();
}

/* WHO IS AT THE OTHER END IS A QUESTION, NOT A LABEL.
 *
 * This decided by product string: take the port whose name contains
 * "MD-One", and failing that the only port containing "FM-1". Both halves
 * were wrong the same way -- a name is a claim and nobody checked it.
 *
 * The failure that paid for the rewrite: with only the R'LYEH unit plugged
 * in, "exactly one FM-1" matched IT. The bridge opened another instrument's
 * port once a second, fired MD-One's HELLO into it, waited two seconds for
 * an answer that was never coming, and held the user's patch unsent the
 * whole time, saying "opened R'LYEH FM-1, asking who it is". The name said
 * FM-1 and the name was true. It just never said WHOSE.
 *
 * SO THE BRIDGE ASKS. Every FM-1 port is a candidate and nothing more. The
 * HELLO -> INFO handshake that already existed is what identifies the
 * device now, because an answer in this protocol cannot be a coincidence:
 * it carries the magic, the proto version and a patch geometry that has to
 * add up. The first candidate that answers a valid INFO is the MD-One.
 * Anything silent is someone else's instrument, and is let go of.
 *
 * Names keep exactly two jobs, and neither is identity:
 *
 *   PAIRING -- a host gives the input and the output separate identifiers
 *   and no guarantee of matching order, so the two halves of one unit can
 *   only be recognised by their shared product string. Windows appends a
 *   running index ("MD-One FM-1 14" in, "MD-One FM-1 15" out), which
 *   baseName strips.
 *
 *   ORDER -- knocking on the door marked MD-One first makes the common case
 *   one handshake instead of three. A hint about which door, never about who
 *   is behind it.
 *
 * The USB serial would be a better pairing key than the product string, but
 * a MIDI port name does not carry it on any host this runs on. */
/* THE INDEX IS SEPARATED BY WHITESPACE, AND THAT IS LOAD-BEARING.
 *
 * "FM-1" ends in a digit itself, so stripping trailing digits unconditionally
 * turns "MD-One FM-1" into "MD-One FM-" while "MD-One FM-1 7" also becomes
 * "MD-One FM-". That was invisible while the result was only ever compared
 * against another result of the same function -- both ends mangled the same
 * way, so pairing worked. It stops being invisible the moment the value is
 * shown to a person, or counted: the same instrument under two names counts
 * as two instruments. The Python side had the identical bug and its selftest
 * caught it (firmware/tools/fm1_install.py base_name). */
static juce::String baseName (const juce::String& n)
{
    const juce::String s = n.trim();

    int i = s.length();
    while (i > 0 && juce::CharacterFunctions::isDigit (s[i - 1]))
        --i;

    if (i < s.length() && i > 0 && juce::CharacterFunctions::isWhitespace (s[i - 1]))
        return s.substring (0, i).trimEnd();

    return s;
}

/* Every port, both directions, in order. Not an identity -- just "has the
 * set of things plugged into this machine changed since I last looked". */
static juce::String portSignature()
{
    juce::StringArray all;
    for (const auto& d : juce::MidiInput::getAvailableDevices())  all.add ("i:" + d.identifier);
    for (const auto& d : juce::MidiOutput::getAvailableDevices()) all.add ("o:" + d.identifier);
    return all.joinIntoString ("|");
}

/* For the one message that has to admit there was nothing to ask. */
static juce::String listedPortNames()
{
    juce::StringArray names;
    for (const auto& d : juce::MidiInput::getAvailableDevices())
        names.add (d.name);
    return names.isEmpty() ? juce::String ("none") : names.joinIntoString (", ");
}

int Fm1Bridge::rank (const Candidate& c) const
{
    if (lastGoodId.isNotEmpty() && c.in.identifier == lastGoodId) return 0;
    if (c.in.name.contains ("MD-One")) return 1;
    return 2;
}

std::vector<Fm1Bridge::Candidate> Fm1Bridge::candidates() const
{
    const auto ins = juce::MidiInput::getAvailableDevices();
    const auto outs = juce::MidiOutput::getAvailableDevices();
    std::vector<Candidate> found;

    /* An output is claimed by one input and then spent. Two units with the
     * SAME product string -- two stock FM-1s, or two of anything -- otherwise
     * both pair against the first output, and the second candidate is an
     * input talking to a device that is not listening. */
    std::vector<bool> taken ((size_t) outs.size(), false);

    for (const auto& in : ins)
    {
        if (! in.name.contains ("FM-1"))
            continue;
        for (int i = 0; i < outs.size(); ++i)
            if (! taken[(size_t) i] && baseName (outs[i].name) == baseName (in.name))
            {
                taken[(size_t) i] = true;
                found.push_back ({ in, outs[i] });
                break;
            }
    }

    std::stable_sort (found.begin(), found.end(),
                      [this] (const Candidate& a, const Candidate& b)
                      { return rank (a) < rank (b); });
    return found;
}

bool Fm1Bridge::deviceStillListed() const
{
    return ! candidates().empty();
}

bool Fm1Bridge::openPorts (const Candidate& c)
{
    closePorts();

    const juce::MidiDeviceInfo inDev = c.in, outDev = c.out;

    midiIn = juce::MidiInput::openDevice (inDev.identifier, this);
    midiOut = juce::MidiOutput::openDevice (outDev.identifier);

    if (midiIn == nullptr || midiOut == nullptr)
    {
        // Something else has it. Not reproducible on the machine this was
        // written on -- see the note in Fm1Bridge.h -- but a MIDI port on
        // Windows can be exclusive and a DAW with the FM-1 ticked as a MIDI
        // input is the usual way it happens. Said in words the user can act
        // on rather than as a null pointer somewhere.
        const juce::String which = midiIn == nullptr
                                       ? (midiOut == nullptr ? "input and output" : "input")
                                       : "output";
        closePorts();
        setStatus (Status::portBusy,
                   "\"" + inDev.name + "\" is there but its " + which
                       + " will not open -- another application holds it. "
                         "In the DAW's audio/MIDI settings, untick the FM-1 as a "
                         "MIDI input; also close any running fm1_bridge.py.");
        return false;
    }

    midiIn->start();
    openedName = inDev.name;
    openedId = inDev.identifier;
    {
        const juce::ScopedLock sl (lock);
        state.portName = inDev.name;
    }
    setStatus (Status::handshaking, "opened " + inDev.name + ", asking who it is");
    return true;
}

void Fm1Bridge::closePorts()
{
    if (midiIn != nullptr)
        midiIn->stop();
    midiIn.reset();
    midiOut.reset();
    openedName = {};
    openedId = {};
    subscribedNow = false;
    {
        const juce::ScopedLock sl (lock);
        state.subscribed = false;
        state.portName = {};
    }
    const juce::ScopedLock sl (rxLock);
    rx.clear();
}

void Fm1Bridge::discardStaleFrames()
{
    // Anything already queued when a request is about to go out is, by
    // definition, not the answer to it -- it is an unsolicited CHANGE, or the
    // late reply to something that already timed out. The first is applied;
    // the second must be thrown away HERE, because leaving it would make the
    // next request read the previous one's answer and every round trip after
    // it would be off by one. One timeout should cost one round trip, not the
    // session.
    for (;;)
    {
        std::vector<uint8_t> raw;
        {
            const juce::ScopedLock sl (rxLock);
            if (rx.empty())
                return;
            raw = std::move (rx.front());
            rx.pop_front();
        }
        uint8_t cmd = 0;
        std::vector<uint8_t> body;
        if (! parseFrame (raw.data(), raw.size(), cmd, body))
            continue;
        { const juce::ScopedLock sl (lock); ++state.framesIn; }
        if (! handleUnsolicited (cmd, body))
            logLine ("discarded a late 0x" + juce::String::toHexString (cmd)
                     + " reply (something timed out earlier)");
    }
}

bool Fm1Bridge::handleUnsolicited (uint8_t cmd, const std::vector<uint8_t>& body)
{
    if (cmd == repChange)
    {
        applyChangeFrame (body);
        return true;
    }

    if (cmd == repPc)
    {
        // THE ONE REPLY THAT IS A QUESTION. Everything else the device sends
        // is news; this is the instrument asking for a patch it cannot reach,
        // because the library lives in this plugin.
        //
        // Length-checked rather than trusted: this arrives unsolicited from a
        // port that two protocols share, and a short frame here would index
        // past the body.
        if (body.size() >= 2)
        {
            logLine ("program change " + juce::String ((int) body[0])
                     + " on channel " + juce::String ((int) body[1] + 1));
            if (onProgramChange)
                onProgramChange ((int) body[0], (int) body[1]);
        }
        else
            logLine ("a 0x49 PC reply carried " + juce::String ((int) body.size())
                     + " bytes, wanted 2 -- ignored");
        return true;
    }

    return false;
}

void Fm1Bridge::send (uint8_t cmd, const uint8_t* body, size_t n)
{
    if (midiOut == nullptr)
        return;
    discardStaleFrames();
    const auto frame = buildFrame (cmd, body, n);
    midiOut->sendMessageNow (juce::MidiMessage::createSysExMessage (frame.data(),
                                                                    static_cast<int> (frame.size())));
    const juce::ScopedLock sl (lock);
    ++state.framesOut;
}

bool Fm1Bridge::await (uint8_t& cmd, std::vector<uint8_t>& body, int timeoutMs)
{
    const auto deadline = juce::Time::currentTimeMillis() + timeoutMs;
    for (;;)
    {
        std::vector<uint8_t> raw;
        {
            const juce::ScopedLock sl (rxLock);
            if (! rx.empty())
            {
                raw = std::move (rx.front());
                rx.pop_front();
            }
        }
        if (! raw.empty())
        {
            if (parseFrame (raw.data(), raw.size(), cmd, body))
            {
                {
                    const juce::ScopedLock sl (lock);
                    ++state.framesIn;
                }
                // AN UNSOLICITED FRAME CAN LAND IN THE MIDDLE OF ANYTHING --
                // the device pushes CHANGE on its own 25 ms scan and a PC
                // report the instant one arrives -- so it is dealt with and
                // stepped over rather than mistaken for the reply. Returning
                // one as the reply would both lose it and answer the pending
                // command with the wrong frame.
                if (handleUnsolicited (cmd, body))
                    continue;
                return true;
            }
            continue;
        }
        const auto left = deadline - juce::Time::currentTimeMillis();
        if (left <= 0 || threadShouldExit())
            return false;
        rxReady.wait (static_cast<int> (juce::jmin<juce::int64> (left, 50)));
    }
}

bool Fm1Bridge::awaitAck (const char* what, int timeoutMs)
{
    uint8_t cmd = 0;
    std::vector<uint8_t> body;
    if (! await (cmd, body, timeoutMs))
    {
        logLine (juce::String (what) + ": the MD-One did not answer");
        return false;
    }
    if (cmd != repAck || body.empty())
    {
        logLine (juce::String (what) + ": expected an ack, got command 0x"
                 + juce::String::toHexString (cmd).paddedLeft ('0', 2).toUpperCase());
        return false;
    }
    if (body[0] != 0)
    {
        logLine (juce::String (what) + ": " + ackText (body[0]));
        return false;
    }
    return true;
}

bool Fm1Bridge::askIdentity (juce::String& text, int timeoutMs)
{
    if (midiOut == nullptr)
        return false;

    {
        // Anything still sitting here is the answer to an EARLIER question,
        // from whatever was on this port before. Reading it would let a unit
        // that has been unplugged vouch for the one now in its place.
        const juce::ScopedLock sl (rxLock);
        idRx.clear();
    }

    static const uint8_t query[] { 0xF0, 0x00, 0x32, 0x45, 0x00, 0x00, 0x00, 0x40, 0x7F, 0xF7 };
    midiOut->sendMessageNow (juce::MidiMessage (query, (int) sizeof (query)));

    const auto deadline = juce::Time::currentTimeMillis() + timeoutMs;
    for (;;)
    {
        std::vector<uint8_t> raw;
        {
            const juce::ScopedLock sl (rxLock);
            if (! idRx.empty())
            {
                raw = std::move (idRx.front());
                idRx.pop_front();
            }
        }

        if (! raw.empty())
        {
            const auto who = identityFromReply (raw.data(), raw.size());
            if (! who.empty())
            {
                text = juce::String (who);
                return true;
            }
        }

        if (juce::Time::currentTimeMillis() > deadline)
            return false;

        if (raw.empty())
            juce::Thread::sleep (2);
    }
}

bool Fm1Bridge::doHello()
{
    foreignIdentity.clear();

    /* WHO, BEFORE WHAT -- and before a single byte is written.
     *
     * A valid INFO proves the thing at the other end speaks this protocol.
     * It does NOT prove it is OUR instrument, and on this bench that
     * distinction is somebody else's project. Both FM-1s answer to a port
     * whose name contains "FM-1"; what separates them is the identity baked
     * into the firmware image, which is what this asks for.
     *
     * They also SHARED VID:PID 1209:0001 until 2026-12-13, when MD-One moved
     * to 0x0971 and R'LYEH to 0x7700 -- because Ableton Live keys a port by
     * VID:PID and an enumeration ordinal and never looks at the serial. That
     * fixes the HOST's confusion and changes nothing here: a PID is a claim
     * the firmware makes about itself, exactly like a port name, and this
     * gate exists because such claims are not evidence.
     *
     * A unit that will not say who it is gets let go of exactly like one
     * that never answered at all. */
    juce::String who;
    if (! askIdentity (who, 800))
        return false;

    // The rule itself lives in Fm1UnitPick, where the gate can reach it
    // without a device: trimmed, case-insensitive, and NOT a prefix match.
    if (! isExpectedUnit (who.toStdString(), kExpectedProduct))
    {
        foreignIdentity = who;
        logLine ("identity: " + who + " -- not an MD-One (" + kExpectedProduct
                 + "). Letting go of the port; nothing was written.");
        return false;
    }

    {
        const juce::ScopedLock sl (lock);
        state.identity = who;
    }

    send (cmdHello);
    uint8_t cmd = 0;
    std::vector<uint8_t> body;
    if (! await (cmd, body, 2000) || cmd != repInfo)
        return false;

    const auto nfo = parseInfo (body);
    if (! nfo.valid)
        return false;

    ParameterDirectory d;
    const bool ok = d.buildFromInfo (nfo);

    {
        const juce::ScopedLock sl (lock);
        state.info = nfo;
        // WHICH UNIT, not just which build. Empty unless the firmware sent a
        // usable UID, and deliberately not defaulted to anything: a blank
        // here means "this instrument cannot say which one it is", which is a
        // different thing from a unit that said it is unit zero.
        state.unitSerial = nfo.hasUid ? juce::String (usbSerialFromUid (nfo.uid)) : juce::String();
        // THE FALLBACK ONLY FILLS A VOID. A directory seeded from a cached
        // DESCRIBE walk is strictly better than positional names, and
        // overwriting it here would throw away the addresses the published
        // parameters were built from -- which is what made a reconnect look
        // like a parameter set that had never been walked.
        if (! dir.isAuthoritative())
            dir = d;
    }

    if (! ok)
    {
        setStatus (Status::mismatch,
                   juce::String ("the device says a patch is ") + juce::String (nfo.bytes)
                       + " bytes, but " + juce::String (nfo.voices) + " voices x "
                       + juce::String (nfo.params) + " params + " + juce::String (nfo.globals)
                       + " globals comes to " + juce::String (nfo.derivedSize())
                       + ". patch_t grew a field this plugin does not know about; "
                         "nothing will be written.");
        return false;
    }

    logLine (juce::String ("INFO: proto ") + juce::String (nfo.proto) + ", magic 0x"
             + juce::String::toHexString (nfo.magic).toUpperCase() + ", "
             + juce::String (nfo.voices) + " voices x " + juce::String (nfo.params)
             + " params, " + juce::String (nfo.globals) + " globals, "
             + juce::String (nfo.bytes) + " bytes a patch");
    {
        // LOGGED BECAUSE IT IS CHECKABLE. This is the same string Device
        // Manager shows for the instrument, so a person reading the log can
        // confirm the plugin bound to the unit they think it did, without
        // trusting the plugin to be right about it.
        juce::String ser;
        { const juce::ScopedLock sl (lock); ser = state.unitSerial; }
        logLine (ser.isNotEmpty()
                     ? "unit: " + ser + " (flash UID; matches the USB serial)"
                     : "unit: this firmware reports no UID -- units can only be told "
                       "apart by port name");
    }
    setStatus (Status::connected, openedName + " -- " + juce::String (nfo.bytes) + "-byte patch");
    return true;
}

bool Fm1Bridge::doDump()
{
    DeviceInfo nfo;
    {
        const juce::ScopedLock sl (lock);
        nfo = state.info;
    }
    send (cmdDump);

    std::vector<uint8_t> buf;
    for (;;)
    {
        uint8_t cmd = 0;
        std::vector<uint8_t> body;
        if (! await (cmd, body, 3000))
        {
            logLine ("dump: the MD-One stopped mid-transfer");
            return false;
        }
        if (cmd == repData)
        {
            if (body.size() < 3)
                return false;
            const int seq = body[0];
            const size_t n = body[2];
            if (seq != static_cast<int> (buf.size() / kChunk))
            {
                logLine ("dump: chunk " + juce::String (seq) + " arrived out of order");
                return false;
            }
            if (body.size() < 3 + n)
                return false;
            buf.insert (buf.end(), body.begin() + 3, body.begin() + 3 + static_cast<long> (n));
        }
        else if (cmd == repEnd)
        {
            if (body.size() < 2)
                return false;
            const uint16_t want = static_cast<uint16_t> (body[0] | (body[1] << 8));
            const uint16_t got = crc16 (buf.data(), buf.size());
            if (want != got)
            {
                logLine ("dump: the image did not check ("
                         + juce::String::toHexString (got) + " against "
                         + juce::String::toHexString (want) + ")");
                return false;
            }
            break;
        }
        else
        {
            logLine ("dump: unexpected command 0x" + juce::String::toHexString (cmd));
            return false;
        }
    }

    if (nfo.valid && static_cast<int> (buf.size()) != nfo.bytes)
    {
        logLine ("dump: got " + juce::String ((int) buf.size()) + " bytes, the device says "
                 + juce::String (nfo.bytes));
        return false;
    }

    {
        const juce::ScopedLock sl (lock);
        state.patch = buf;
        state.patchValid = true;
    }
    if (onPatchChanged)
        onPatchChanged (buf, true);
    logLine ("dump: " + juce::String ((int) buf.size()) + " bytes, checked");
    sendChangeMessage();
    return true;
}

bool Fm1Bridge::doLoad (const std::vector<uint8_t>& patch, bool live, uint8_t commitQ)
{
    DeviceInfo nfo;
    {
        const juce::ScopedLock sl (lock);
        nfo = state.info;
    }
    // Checked HERE rather than after sending, for the reason fm1_bridge.py
    // gives: a patch of the right length from another firmware is the failure
    // that loads cleanly and sounds wrong, and the magic is what separates it
    // from a patch that belongs here.
    // EVERY REFUSAL NOW LEAVES A MARK THE UI CAN SHOW.
    //
    // The log keeps the exact words it always had, so anything that reads it
    // still works. What is new is that the same sentence is put where a person
    // who has just pressed Send will actually meet it. A refusal nobody can
    // see is indistinguishable from a button that does nothing, and that
    // misreading sends the reader hunting through the wrong half of the system.
    auto refuse = [this] (const juce::String& why)
    {
        logLine ("load: " + why);
        const juce::ScopedLock sl (lock);
        state.loadRefusal = why;
        return false;
    };

    if (! nfo.valid)
        return refuse ("no INFO yet; refusing to write");

    if (static_cast<int> (patch.size()) != nfo.bytes)
        return refuse ("this patch is " + juce::String ((int) patch.size())
                       + " bytes, the firmware wants " + juce::String (nfo.bytes) + " -- refused");

    if (patch[0] != static_cast<uint8_t> (nfo.magic))
        return refuse ("this patch was written by format 0x"
                       + juce::String::toHexString (patch[0]).toUpperCase() + ", this firmware is 0x"
                       + juce::String::toHexString (nfo.magic).toUpperCase() + " -- refused");

    // Past the checks, so whatever was wrong before no longer is. Clearing it
    // here rather than on the next failure keeps the banner describing the
    // present rather than nursing a grievance from ten minutes ago.
    {
        const juce::ScopedLock sl (lock);
        state.loadRefusal.clear();
    }

    // THE THIRD BYTE IS PRESENT OR IT IS NOT, and that is what the device
    // reads first. Absent means "the user pressed Send": apply it whole, notes
    // and gates included, which is what every build before this one asked for
    // and still gets. Present means "this is a live patch change": the device
    // leaves the keyboard alone and lands the sound on the named boundary.
    //
    // So this sends 2 bytes or 3, never a sentinel in a third byte -- a value
    // meaning "no value" would have to be one the enum can never take, and the
    // protocol already has a way to say nothing: say nothing.
    const uint8_t beg[3] = { static_cast<uint8_t> (patch.size() & 0xFF),
                             static_cast<uint8_t> (patch.size() >> 8),
                             static_cast<uint8_t> (commitQ) };
    send (cmdLoadBegin, beg, live ? 3 : 2);
    if (! awaitAck ("load begin"))
        return false;

    int seq = 0;
    for (size_t off = 0; off < patch.size(); off += kChunk, ++seq)
    {
        const size_t k = juce::jmin (static_cast<size_t> (kChunk), patch.size() - off);
        std::vector<uint8_t> body;
        body.reserve (k + 2);
        body.push_back (static_cast<uint8_t> (seq));
        body.push_back (static_cast<uint8_t> (k));
        body.insert (body.end(), patch.begin() + static_cast<long> (off),
                     patch.begin() + static_cast<long> (off + k));
        send (cmdLoadData, body.data(), body.size());
        // THE BACK-PRESSURE. The next chunk does not leave until this one is
        // acked, which is the only throttle the protocol has and the only one
        // it needs: the device answers when it has copied the bytes.
        if (! awaitAck (("load chunk " + juce::String (seq)).toRawUTF8()))
            return false;
    }

    const uint16_t c = crc16 (patch.data(), patch.size());
    const uint8_t end[2] = { static_cast<uint8_t> (c & 0xFF), static_cast<uint8_t> (c >> 8) };
    send (cmdLoadEnd, end, 2);
    if (! awaitAck ("load apply"))
        return false;

    logLine ("load: " + juce::String ((int) patch.size()) + " bytes written and applied "
             "(RAM only -- nothing was saved to flash)");
    {
        const juce::ScopedLock sl (lock);
        state.patch = patch;
        state.patchValid = true;
    }
    if (onPatchChanged)
        onPatchChanged (patch, true);
    sendChangeMessage();
    return true;
}

bool Fm1Bridge::doSave()
{
    send (cmdSave);
    if (! awaitAck ("save", 4000))
        return false;
    logLine ("SAVE: the patch is in flash. The sector erase ran with the interrupts "
             "off -- see `settings saves` in the telemetry for what it cost.");
    return true;
}

bool Fm1Bridge::doSubscribe (bool on)
{
    const uint8_t b = on ? 1 : 0;
    send (cmdSubscribe, &b, 1);
    if (! awaitAck (on ? "subscribe" : "unsubscribe"))
        return false;
    subscribedNow = on;
    {
        const juce::ScopedLock sl (lock);
        state.subscribed = on;
    }
    sendChangeMessage();
    return true;
}

bool Fm1Bridge::doTelemetry (bool clear)
{
    const uint8_t b = clear ? kTeleClear : 0;
    send (cmdTelemetry, &b, 1);
    uint8_t cmd = 0;
    std::vector<uint8_t> body;
    if (! await (cmd, body, 2000))
        return false;
    if (cmd != repTele)
        return false;
    auto t = parseTelemetry (body);
    if (! t.valid)
    {
        logLine ("telemetry: a " + juce::String ((int) body.size())
                 + "-byte frame; this host wants at least " + juce::String (kTeleLenRev4)
                 + " (older firmware?)");
        return false;
    }
    {
        const juce::ScopedLock sl (lock);
        state.tele = std::move (t);
        state.teleValid = true;
        state.teleAgeMs = juce::Time::currentTimeMillis();
    }
    if (clear)
        logLine ("telemetry: peaks zeroed -- a new window starts now");
    sendChangeMessage();
    return true;
}

// --- the parameter address --------------------------------------------------

bool Fm1Bridge::collectDescriptorStream (std::vector<uint8_t>& out)
{
    out.clear();
    int seq = 0;
    for (;;)
    {
        uint8_t cmd = 0;
        std::vector<uint8_t> body;
        if (! await (cmd, body, 3000))
        {
            logLine ("describe: the MD-One stopped mid-walk");
            return false;
        }
        if (cmd == repDesc)
        {
            if (body.size() < 2)
                return false;
            if (body[0] != static_cast<uint8_t> (seq & 0xFF))
            {
                logLine ("describe: frame " + juce::String ((int) body[0])
                         + " arrived out of order");
                return false;
            }
            const size_t n = body[1];
            if (body.size() < 2 + n)
                return false;
            out.insert (out.end(), body.begin() + 2, body.begin() + 2 + static_cast<long> (n));
            ++seq;
        }
        else if (cmd == repEnd)
        {
            if (body.size() < 2)
                return false;
            const uint16_t want = static_cast<uint16_t> (body[0] | (body[1] << 8));
            const uint16_t got = crc16 (out.data(), out.size());
            if (want != got)
            {
                logLine ("describe: the descriptors did not check ("
                         + juce::String::toHexString (got) + " against "
                         + juce::String::toHexString (want) + ")");
                return false;
            }
            return true;
        }
        else if (cmd == repAck)
        {
            logLine (juce::String ("describe: ")
                     + ackText (body.empty() ? 0xFF : body[0]));
            return false;
        }
        else
        {
            logLine ("describe: unexpected command 0x" + juce::String::toHexString (cmd));
            return false;
        }
    }
}

bool Fm1Bridge::doDescribe (int block, int instance)
{
    DeviceInfo nfo;
    bool haveDirectory = false;
    {
        const juce::ScopedLock sl (lock);
        nfo = state.info;
        haveDirectory = dir.isAuthoritative();
    }
    if (! nfo.speaksParameterAddress())
    {
        logLine ("describe: this firmware has no parameter address");
        return false;
    }

    uint8_t body[2];
    int n = 0;
    if (block >= 0)
    {
        body[n++] = static_cast<uint8_t> (block);
        if (instance >= 0)
            body[n++] = static_cast<uint8_t> (instance);
    }
    const auto t0 = juce::Time::getHighResolutionTicks();
    send (cmdDescribe, n ? body : nullptr, static_cast<size_t> (n));

    std::vector<uint8_t> stream;
    if (! collectDescriptorStream (stream))
        return false;
    const double ms = juce::Time::highResolutionTicksToSeconds (
                          juce::Time::getHighResolutionTicks() - t0) * 1000.0;

    // A NARROW walk is a MERGE, never a rebuild: it carries one block's
    // records and rebuilding from it would throw away the other 469. The
    // merge refuses a record that moves an offset or a range, because that
    // would mean the two ends no longer agree about what is where.
    const bool narrow = block >= 0 && haveDirectory;
    int renamed = 0;
    bool ok = false, rejected = false;

    {
        const juce::ScopedLock sl (lock);
        if (narrow)
        {
            renamed = dir.mergeDescriptors (stream, rejected);
            ok = ! rejected;
        }
        else
        {
            ok = dir.buildFromDescriptors (nfo, stream);
        }
        if (ok)
        {
            state.descriptorsValid = dir.isAuthoritative();
            state.descriptorBytes = static_cast<int> (dir.rawStream().size());
            if (narrow) ++state.describeRefreshes; else ++state.describeWalks;
        }
    }

    if (! ok)
    {
        if (rejected)
            logLine ("describe: the device's answer disagrees with the directory "
                     "about where a parameter lives -- refused, nothing merged");
        else
            logLine ("describe: the record stream would not parse");
        return false;
    }

    if (! narrow)
    {
        ParameterDirectory copy;
        { const juce::ScopedLock sl (lock); copy = dir; }
        logLine ("describe: " + juce::String ((int) stream.size()) + " bytes, "
                 + juce::String (copy.size()) + " controls over "
                 + juce::String ((int) copy.blocks().size()) + " blocks, checked ("
                 + juce::String (ms, 1) + " ms)");
    }
    else if (renamed > 0)
    {
        logLine ("describe: block " + juce::String (block)
                 + (instance >= 0 ? " instance " + juce::String (instance) : juce::String())
                 + " -- " + juce::String (renamed)
                 + " label(s) or reading(s) moved");
    }

    if (onDescriptorsChanged && (! narrow || renamed > 0))
        onDescriptorsChanged (narrow);
    sendChangeMessage();
    return true;
}

void Fm1Bridge::scheduleDynamicRefresh (int block, int instance)
{
    const uint32_t key = (static_cast<uint32_t> (block) << 8)
                       | static_cast<uint32_t> (instance & 0xFF);
    dynamicDue[key] = juce::Time::currentTimeMillis() + kDynamicDebounceMs;
}

void Fm1Bridge::serviceDynamicRefresh()
{
    if (dynamicDue.empty())
        return;
    const auto now = juce::Time::currentTimeMillis();
    for (auto it = dynamicDue.begin(); it != dynamicDue.end(); ++it)
    {
        if (now < it->second)
            continue;
        const int blk = static_cast<int> (it->first >> 8);
        const int raw8 = static_cast<int> (it->first & 0xFF);
        const int inst = raw8 == 0xFF ? -1 : raw8;      // -1 = the whole block
        dynamicDue.erase (it);
        doDescribe (blk, inst);
        return;                 // one per cycle; the rest keep
    }
}

bool Fm1Bridge::writeParamNow (const Address& a, uint8_t value, uint8_t& clamped)
{
    // Only from inside onPumpWrites, which runs on this thread between jobs.
    // Anywhere else would interleave a frame with a dump or a walk.
    jassert (inPump.load());
    if (! inPump.load() || midiOut == nullptr)
        return false;

    const uint8_t b[4] = { a.block, a.instance, a.control, value };
    send (cmdParamSet, b, 4);

    // 150 ms, not the seconds a dump or a walk gets. br_param is a table
    // lookup and a setter; the instrument's worst MIDI gap under this very
    // load measures a few milliseconds and its worst blocking repaint 17 ms,
    // so a reply that has not come in 150 ms is a frame the device never saw
    // -- and every millisecond spent discovering that is a millisecond no
    // other parameter moves. A duplicate write is harmless (the same value
    // lands twice); a stalled lane is not. The next cycle retries the bit.
    //
    // A REPLY FOR ANOTHER TRIPLE IS SKIPPED, NOT AN ERROR. Draining before a
    // send cannot catch a reply that is still on the wire at that instant, so
    // after one timeout the next request would otherwise read the previous
    // one's answer -- and then the one after that, for ever, each reported as
    // a desync. Stepping over it costs one frame and resynchronises in one
    // round trip. Measured: "asked about (0,1,7), answered about (0,2,14)"
    // cascading through a whole drag before this loop existed.
    const auto deadline = juce::Time::currentTimeMillis() + 150;
    for (;;)
    {
        uint8_t cmd = 0;
        std::vector<uint8_t> body;
        const auto left = deadline - juce::Time::currentTimeMillis();
        if (left <= 0 || ! await (cmd, body, static_cast<int> (left)))
        {
            logLine ("param (" + juce::String (a.block) + "," + juce::String (a.instance)
                     + "," + juce::String (a.control) + "): no answer in 150 ms");
            const juce::ScopedLock sl (lock);
            ++state.paramErrors;
            return false;
        }
        if (cmd == repAck)
        {
            logLine ("param (" + juce::String (a.block) + "," + juce::String (a.instance)
                     + "," + juce::String (a.control) + "): "
                     + ackText (body.empty() ? 0xFF : body[0]));
            const juce::ScopedLock sl (lock);
            ++state.paramErrors;
            return false;
        }
        if (cmd != repParam || body.size() < 4)
            continue;                   // a telemetry frame, or something late
        if (body[0] == a.block && body[1] == a.instance && body[2] == a.control)
        {
            clamped = body[3];
            break;
        }
        // Somebody else's answer, arriving after its asker gave up.
        const juce::ScopedLock sl (lock);
        ++state.staleReplies;
    }

    {
        const juce::ScopedLock sl (lock);
        ++state.paramWrites;
        if (clamped != value)
            ++state.paramClamps;
        // The mirror moves with it, so a dump is not needed to stay in step
        // and a CHANGE echoing this value finds the mirror already correct.
        const int i = dir.indexForAddress (a);
        if (i >= 0 && state.patchValid)
        {
            const int off = dir[i].patchOffset;
            if (off >= 0 && off < static_cast<int> (state.patch.size()))
                state.patch[static_cast<size_t> (off)] = clamped;
        }
    }
    return true;
}

void Fm1Bridge::applyChangeFrame (const std::vector<uint8_t>& body)
{
    const auto deltas = parseChange (body);
    if (deltas.empty())
        return;

    std::vector<uint8_t> copy;
    juce::StringArray lines;
    ParameterDirectory d;
    {
        const juce::ScopedLock sl (lock);
        d = dir;
        if (! state.patchValid)
            return;                 // no mirror to apply them to; the next dump fixes it
        for (const auto& dd : deltas)
        {
            if (dd.offset < 0 || dd.offset + static_cast<int> (dd.data.size())
                                     > static_cast<int> (state.patch.size()))
                continue;
            for (size_t k = 0; k < dd.data.size(); ++k)
                state.patch[static_cast<size_t> (dd.offset) + k] = dd.data[k];
        }
        copy = state.patch;
        state.changesSeen += static_cast<int> (deltas.size());
    }

    // Named AFTER the mirror is updated, not before. A TYPE change arriving in
    // the same frame as the slots under it has to rename them, not label them
    // as the effect that was there a moment ago -- the argument in
    // fm1_bridge.py's watch().
    for (const auto& dd : deltas)
    {
        for (size_t k = 0; k < dd.data.size(); ++k)
        {
            const int off = dd.offset + static_cast<int> (k);
            lines.add (juce::String (d.describeOffset (off)).paddedRight (' ', 22)
                       + " = " + juce::String ((int) dd.data[k]));

            // THE PANEL REACHING THE HOST. A byte the device pushed is turned
            // back into an address by the offset the DESCRIBE walk gave it --
            // no host-side arithmetic over patch_t, and no mirrored stride.
            bool isFine = false;
            const int i = d.indexForOffset (off, &isFine);
            if (i < 0 || ! d.isAuthoritative())
                continue;
            const auto& e = d[i];
            if (onDeviceValue)
                onDeviceValue (e.addr, dd.data[k], isFine);

            // A dynamic label is a snapshot of the channel's loaded TYPE, and
            // the TYPE and the ROOM that decide it are both inside the same
            // instance. Rather than guess which control is the selector, any
            // move inside a dynamic-bearing instance schedules one narrow
            // re-walk of THAT instance -- 25 records, not 494 -- debounced so
            // a knob sweep does not buy one per 25 ms.
            const auto* b = d.block (e.addr.block);
            if (b != nullptr && (b->hasDynamicControls || b->hasDynamicValues))
            {
                scheduleDynamicRefresh (e.addr.block, e.addr.instance);
                // AND WHATEVER ELSE NAMES THOSE SLOTS. 64 of the matrix
                // target map's 140 members name an FX slot and follow that
                // channel's TYPE, so a type change restates the matrix too --
                // and a narrow walk of the FX block does not carry the
                // matrix's label set. Found by asking which blocks draw on a
                // set the device flagged dynamic, so this host never has to
                // know what MODTGT is.
                //
                // AND WHATEVER DRAWS ON A DYNAMIC VALUE SET, by the same
                // question asked of the numbers: a reverb's DECAY keeps its
                // name under every ROOM and every one of its 128 seconds
                // readings moves, so a refresh that watched only the labels
                // would leave the numbers confidently wrong.
                for (const auto& ob : d.blocks())
                    if (ob.id != b->id
                        && (d.usesDynamicLabels (ob.id) || d.usesDynamicValues (ob.id)))
                        scheduleDynamicRefresh (ob.id, -1);
            }
        }
    }

    {
        const juce::ScopedLock sl (lock);
        for (const auto& l : lines)
            state.recentChanges.add (nowStamp() + "  " + l);
        while (state.recentChanges.size() > kMaxChangeLines)
            state.recentChanges.remove (0);
    }

    if (onPatchChanged)
        onPatchChanged (copy, false);
    sendChangeMessage();
}

void Fm1Bridge::drainChanges (int forMs)
{
    const auto deadline = juce::Time::currentTimeMillis() + forMs;
    for (;;)
    {
        std::vector<uint8_t> raw;
        {
            const juce::ScopedLock sl (rxLock);
            if (! rx.empty())
            {
                raw = std::move (rx.front());
                rx.pop_front();
            }
        }
        if (! raw.empty())
        {
            uint8_t cmd = 0;
            std::vector<uint8_t> body;
            if (parseFrame (raw.data(), raw.size(), cmd, body))
            {
                {
                    const juce::ScopedLock sl (lock);
                    ++state.framesIn;
                }
                // THIS IS WHERE A PROGRAM CHANGE ACTUALLY LANDS. The plugin
                // spends almost all its time here, idle, so a path that knows
                // only about CHANGE drops every PC report the instrument
                // sends -- which is exactly what happened.
                handleUnsolicited (cmd, body);
            }
            continue;
        }
        const auto left = deadline - juce::Time::currentTimeMillis();
        if (left <= 0 || threadShouldExit())
            return;
        rxReady.wait (static_cast<int> (juce::jmin<juce::int64> (left, 50)));
    }
}

void Fm1Bridge::run()
{
    setStatus (Status::searching, "looking for an FM-1 to ask");

    while (! threadShouldExit())
    {
        const auto now = juce::Time::currentTimeMillis();

        // --- not open yet -------------------------------------------------
        if (midiIn == nullptr || midiOut == nullptr)
        {
            if (now < nextProbeAt)
            {
                wait (100);
                continue;
            }
            nextProbeAt = now + kProbeIntervalMs;

            /* ASK EACH ONE, KEEP WHOEVER ANSWERS. A silent port is not a
             * broken MD-One, it is another instrument -- and asking is the
             * only way to tell those apart. */
            {
                const auto sig = portSignature();
                if (sig != portSig)          // something was plugged or pulled
                {
                    portSig = sig;
                    silentIds.clear();       // everyone gets asked again
                }
            }

            const auto cands = candidates();
            juce::StringArray silent, foreign;
            bool connected = false, portHeld = false, spoke = false;

            for (const auto& c : cands)
            {
                if (threadShouldExit())
                    return;
                if (silentIds.contains (c.in.identifier))
                    continue;                // asked already; it said nothing
                if (! openPorts (c))
                {
                    portHeld = true;        // openPorts said which port and why
                    break;
                }
                if (doHello())
                {
                    lastGoodId = c.in.identifier;
                    connected = true;
                    break;
                }
                // Would not answer, or answered with a layout this host
                // cannot use. Either way: let go of the port, so the Python
                // tool -- or the firmware that port actually belongs to --
                // can have it back.
                Status s;
                { const juce::ScopedLock sl (lock); s = state.status; }
                closePorts();
                if (s == Status::mismatch)
                {
                    spoke = true;           // it IS one of ours, and it said what is wrong
                    break;
                }
                if (foreignIdentity.isNotEmpty())
                {
                    /* IT ANSWERED, AND IT IS SOMEBODY ELSE'S.
                     *
                     * Named rather than filed under silence, because
                     * "R'LYEH FM-1 (FM-1_7700)" tells a person what they are
                     * looking at and a silence does not -- a silence looks
                     * exactly like a broken cable. Remembered as asked-and-
                     * answered all the same, so the search does not knock on
                     * another project's instrument once a second. */
                    foreign.addIfNotAlreadyThere (baseName (c.in.name) + " (" + foreignIdentity + ")");
                    silentIds.add (c.in.identifier);
                    continue;
                }

                silent.add (c.in.name);
                silentIds.add (c.in.identifier);
            }

            {
                const juce::ScopedLock sl (lock);
                state.foreignUnits = foreign;
            }

            if (! connected)
            {
                if (! portHeld && ! spoke && ! foreign.isEmpty())
                    setStatus (Status::searching,
                               "found " + foreign.joinIntoString (", ")
                                   + " -- not an MD-One (" + kExpectedProduct
                                   + "), ignored. Nothing was written to it. "
                                   + (silent.isEmpty()
                                          ? juce::String ("Plug an MD-One in; I will look again the "
                                                          "moment anything is plugged or pulled.")
                                          : juce::String ("Also asked ") + silent.joinIntoString (", ")
                                                + " and got no answer."));
                else if (! portHeld && ! spoke && ! silent.isEmpty())
                    setStatus (Status::searching,
                               "asked " + silent.joinIntoString (", ")
                                   + " and got no answer. A port can say FM-1 and be running "
                                     "somebody else's firmware; this one is not an MD-One. "
                                     "Plug one in, or flash this one -- I will ask again the "
                                     "moment anything is plugged or pulled.");
                else if (! portHeld && ! spoke && cands.empty())
                    setStatus (Status::searching,
                               "no MIDI port whose name contains \"FM-1\". Ports seen: "
                                   + listedPortNames());
                continue;
            }
            consecutiveTimeouts = 0;
            // A dump first, so the mirror the CHANGE deltas are applied to is
            // real before any of them arrive.
            doDump();

            // THEN THE DESCRIPTORS, and only as much of them as is needed.
            //
            // A full walk is cheap now (3.6 ms of the device's MIDI gap) but
            // it is not free, and a cached profile is usually already right:
            // the addresses, offsets and ranges cannot move without a
            // firmware change, which INFO would have reported. What a cache
            // CANNOT be right about is the 64 dynamic FX labels -- those are
            // a snapshot of whatever TYPE was loaded when it was taken -- so
            // the blocks that carry them are re-walked every time.
            {
                bool haveCache = false, speaks = false;
                std::vector<int> dynamicBlocks;
                {
                    const juce::ScopedLock sl (lock);
                    speaks = state.info.speaksParameterAddress();
                    // THE DIGEST DECIDES WHEN BOTH ENDS HAVE ONE. It covers
                    // every byte a host could cache -- names, ranges, offsets,
                    // label sets and their members -- so a match means the
                    // cache is current without a walk to prove it. The older
                    // shape comparison stays for a firmware that sends no
                    // revision.
                    haveCache = dir.isAuthoritative()
                             && dir.info().bytes == state.info.bytes
                             && dir.info().magic == state.info.magic
                             && dir.info().blocks == state.info.blocks
                             && (dir.info().descriptorRevision == 0
                                 || state.info.descriptorRevision == 0
                                 || dir.info().descriptorRevision
                                        == state.info.descriptorRevision);
                    if (haveCache)
                        for (const auto& b : dir.blocks())
                            if (b.hasDynamicControls || b.hasDynamicValues)
                                dynamicBlocks.push_back (b.id);
                }
                if (! haveCache)
                {
                    if (speaks && doDescribe (-1, -1))
                        logLine ("the parameter set came from the device, not a cache");
                }
                else
                {
                    logLine ("using the cached parameter set; refreshing the "
                             "labels and readings that follow the patch");
                    for (int b : dynamicBlocks)
                        doDescribe (b, -1);
                }
            }

            // THE HANDSHAKE IS COMPLETE. Said once, here, and only here:
            // the mirror is real, the parameter set is settled, and this is
            // the one moment in the bridge's life that means "a port
            // genuinely opened". Fm1Bridge.h has why nothing else may stand
            // in for it.
            //
            // AFTER the descriptors rather than straight after the dump, so
            // a handler that reacts by loading a patch is working against a
            // parameter set that is already current. The load it asks for is
            // a queued job either way, so it costs nothing to be sure.
            if (onConnected)
            {
                std::vector<uint8_t> mirrored;
                {
                    const juce::ScopedLock sl (lock);
                    if (state.patchValid)
                        mirrored = state.patch;
                }
                // An empty vector when the dump failed, which the handler
                // reads as "not read yet" and declines to act on. Not
                // silently skipped: a handler that is never called cannot
                // tell a failed dump from a connect that did not happen.
                onConnected (mirrored);
            }

            if (wantSubscribe.load())
                doSubscribe (true);
            nextTeleAt = juce::Time::currentTimeMillis();
            continue;
        }

        // --- the device went away ------------------------------------------
        if (consecutiveTimeouts >= 3)
        {
            closePorts();
            setStatus (Status::searching,
                       deviceStillListed()
                           ? "the MD-One stopped answering. The port is still listed, so "
                             "something else may have taken it; retrying."
                           : "the MD-One was unplugged. Waiting for it to come back.");
            consecutiveTimeouts = 0;
            nextProbeAt = juce::Time::currentTimeMillis() + kProbeIntervalMs;
            continue;
        }

        // --- a job the user asked for --------------------------------------
        Job job;
        if (takeJob (job))
        {
            bool ok = true;
            switch (job.type)
            {
                case Job::Type::dump:      ok = doDump(); break;
                case Job::Type::load:
                    ok = doLoad (job.payload, job.flag,
                                 static_cast<uint8_t> (juce::jmax (0, job.a)));
                    break;
                case Job::Type::save:      ok = doSave(); break;
                case Job::Type::subscribe: ok = doSubscribe (job.flag); break;
                case Job::Type::describe:  ok = doDescribe (job.a, job.b); break;
                case Job::Type::telemetry:
                    ok = doTelemetry (teleClearNext.exchange (false));
                    // The scheduled poll waits its full interval from here, so
                    // a clear the user asked for does not get an extra round
                    // trip tacked straight onto it.
                    nextTeleAt = juce::Time::currentTimeMillis()
                               + juce::jmax (kMinTelemetryIntervalMs, teleIntervalMs.load());
                    break;
            }
            consecutiveTimeouts = ok ? 0 : consecutiveTimeouts + 1;
            continue;
        }

        // --- the subscription, if it was asked for and is not on ------------
        if (wantSubscribe.load() != subscribedNow)
        {
            if (! doSubscribe (wantSubscribe.load()))
                ++consecutiveTimeouts;
            continue;
        }

        // --- PARAMETER WRITES, before telemetry -----------------------------
        //
        // Ahead of the poll because a fader under a finger is the thing with a
        // deadline; a counter read can wait a cycle. Bounded by the budget,
        // and every write is a round trip whose reply the next one waits for,
        // so this cannot outrun the instrument no matter what the host does.
        int wrote = 0;
        if (onPumpWrites)
        {
            inPump.store (true);
            wrote = onPumpWrites (writeBudgetPerCycle.load());
            inPump.store (false);
        }

        // --- a dynamic label that fell due ----------------------------------
        //
        // NOT WHILE WRITES ARE FLOWING. A narrow walk is five frames back to
        // back, and sending those into a stream of parameter round trips
        // filled the instrument's USB TX queue -- br_desc_flush saw the send
        // fail, set br_dgone, and abandoned the walk without an END. Measured:
        // "describe: the MD-One stopped mid-walk" in the middle of an
        // eight-second sweep. A label can wait for a gap; it is only a label.
        if (wrote == 0)
            serviceDynamicRefresh();

        // --- telemetry, no faster than the floor ---------------------------
        if (teleOn.load() && juce::Time::currentTimeMillis() >= nextTeleAt)
        {
            const bool clear = teleClearNext.exchange (false);
            const bool ok = doTelemetry (clear);
            consecutiveTimeouts = ok ? 0 : consecutiveTimeouts + 1;
            nextTeleAt = juce::Time::currentTimeMillis()
                       + juce::jmax (kMinTelemetryIntervalMs, teleIntervalMs.load());
            continue;
        }

        // --- otherwise listen ----------------------------------------------
        // Short while automation is moving so the next batch goes out
        // promptly; long when nothing is, so an idle plugin costs the
        // instrument nothing. Bounded either way, so a job or a telemetry
        // tick is never more than this late.
        drainChanges (wrote > 0 ? 2 : 40);
    }

    if (subscribedNow)
        doSubscribe (false);        // leave the instrument costing nothing
    closePorts();
}

} // namespace fm1
