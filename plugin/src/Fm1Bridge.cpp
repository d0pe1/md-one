// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Bridge.h"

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
        // whose MIDI gap is the thing being measured.
        for (const auto& j : jobs)
            if (j.type == job.type && job.type != Job::Type::load)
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

void Fm1Bridge::requestLoad (const std::vector<uint8_t>& patch)
{
    post ({ Job::Type::load, patch, false });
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
    if (d[0] != kId0 || d[1] != kId1 || d[2] != kId2)
        return;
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

bool Fm1Bridge::deviceStillListed() const
{
    for (const auto& d : juce::MidiInput::getAvailableDevices())
        if (d.name.contains ("FM-1"))
            return true;
    return false;
}

bool Fm1Bridge::openPorts()
{
    closePorts();

    const auto ins = juce::MidiInput::getAvailableDevices();
    const auto outs = juce::MidiOutput::getAvailableDevices();

    juce::MidiDeviceInfo inDev, outDev;
    for (const auto& d : ins)
        if (d.name.contains ("FM-1")) { inDev = d; break; }
    for (const auto& d : outs)
        if (d.name.contains ("FM-1")) { outDev = d; break; }

    if (inDev.identifier.isEmpty() || outDev.identifier.isEmpty())
    {
        juce::StringArray names;
        for (const auto& d : ins) names.add (d.name);
        setStatus (Status::searching,
                   "no MIDI port named \"FM-1\". Ports seen: "
                       + (names.isEmpty() ? juce::String ("none") : names.joinIntoString (", ")));
        return false;
    }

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
    subscribedNow = false;
    {
        const juce::ScopedLock sl (lock);
        state.subscribed = false;
        state.portName = {};
    }
    const juce::ScopedLock sl (rxLock);
    rx.clear();
}

void Fm1Bridge::send (uint8_t cmd, const uint8_t* body, size_t n)
{
    if (midiOut == nullptr)
        return;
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
                // A CHANGE can land in the middle of anything -- the device
                // pushes them on its own 25 ms scan -- so it is applied and
                // stepped over rather than treated as the reply.
                if (cmd == repChange)
                {
                    applyChangeFrame (body);
                    continue;
                }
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

bool Fm1Bridge::doHello()
{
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
        onPatchChanged (buf);
    logLine ("dump: " + juce::String ((int) buf.size()) + " bytes, checked");
    sendChangeMessage();
    return true;
}

bool Fm1Bridge::doLoad (const std::vector<uint8_t>& patch)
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
    if (! nfo.valid)
    {
        logLine ("load: no INFO yet; refusing to write");
        return false;
    }
    if (static_cast<int> (patch.size()) != nfo.bytes)
    {
        logLine ("load: this patch is " + juce::String ((int) patch.size())
                 + " bytes, the firmware wants " + juce::String (nfo.bytes) + " -- refused");
        return false;
    }
    if (patch[0] != static_cast<uint8_t> (nfo.magic))
    {
        logLine ("load: this patch was written by format 0x"
                 + juce::String::toHexString (patch[0]).toUpperCase() + ", this firmware is 0x"
                 + juce::String::toHexString (nfo.magic).toUpperCase() + " -- refused");
        return false;
    }

    const uint8_t beg[2] = { static_cast<uint8_t> (patch.size() & 0xFF),
                             static_cast<uint8_t> (patch.size() >> 8) };
    send (cmdLoadBegin, beg, 2);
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
        onPatchChanged (patch);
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
        for (size_t k = 0; k < dd.data.size(); ++k)
            lines.add (juce::String (d.describeOffset (dd.offset + static_cast<int> (k)))
                       .paddedRight (' ', 16)
                       + " = " + juce::String ((int) dd.data[k]));

    {
        const juce::ScopedLock sl (lock);
        for (const auto& l : lines)
            state.recentChanges.add (nowStamp() + "  " + l);
        while (state.recentChanges.size() > kMaxChangeLines)
            state.recentChanges.remove (0);
    }

    if (onPatchChanged)
        onPatchChanged (copy);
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
                if (cmd == repChange)
                    applyChangeFrame (body);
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
    setStatus (Status::searching, "looking for a MIDI port named \"FM-1\"");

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
            if (! openPorts())
                continue;
            if (! doHello())
            {
                // Opened but would not answer, or answered with a layout this
                // host cannot use. Either way: let go of the port so the
                // Python tool or another host can have it.
                Status s;
                { const juce::ScopedLock sl (lock); s = state.status; }
                closePorts();
                if (s != Status::mismatch)
                    setStatus (Status::searching,
                               "the port opened but nothing answered HELLO -- "
                               "is this really an MD-One running the bridge firmware?");
                continue;
            }
            consecutiveTimeouts = 0;
            // A dump first, so the mirror the CHANGE deltas are applied to is
            // real before any of them arrive.
            doDump();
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
                case Job::Type::load:      ok = doLoad (job.payload); break;
                case Job::Type::save:      ok = doSave(); break;
                case Job::Type::subscribe: ok = doSubscribe (job.flag); break;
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
        // Bounded so a job or a telemetry tick is never more than this late.
        drainChanges (40);
    }

    if (subscribedNow)
        doSubscribe (false);        // leave the instrument costing nothing
    closePorts();
}

} // namespace fm1
