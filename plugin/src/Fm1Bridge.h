// SPDX-License-Identifier: GPL-3.0-only
//
// The MD-One on the other end of a USB MIDI cable, as a background thread.
//
// NOTHING HERE IS EVER TOUCHED FROM THE AUDIO THREAD. The audio thread in this
// plugin does not exist as far as the device is concerned: it passes its
// buffer through and returns. Every byte to and from the instrument moves on
// this thread, and the editor reads a snapshot under a lock.
//
// WHY A THREAD AND NOT A TIMER: the protocol is request/reply with an ack per
// chunk, and that ack IS the back-pressure -- bridge.c answers a LOAD_DATA
// only once it has copied the chunk, so a host that waits for it cannot
// outrun the instrument. Waiting for an ack on the message thread would hang
// the host's UI; waiting for one here costs nothing.
//
// THREE WAYS THE DEVICE IS NOT THERE, and they are different faults that get
// different words:
//   * no port whose name contains "FM-1" -- unplugged, or off.
//   * the port exists but will not open -- something else holds it. A MIDI
//     port on Windows CAN be exclusive, which is the usual reason a DAW with
//     the FM-1 ticked as a MIDI input shuts everything else out.
//   * the port opened and then stopped answering -- unplugged mid-session, or
//     the instrument's main loop is stalled and its USB endpoint is NAKing.
// None of the three throws, blocks the host, or retries faster than once a
// second.
//
// MEASURED, 2026-10-28, on this machine: two processes opened "MD-One FM-1"
// at the same time and BOTH talked to the instrument -- so this device's
// driver does not enforce exclusivity and the busy path did not reproduce
// here. It is still implemented and still reported, because it is a real
// Windows MIDI failure and a different host or driver will hit it. What DID
// show up with two subscribed hosts was the instrument's own MIDI gap peak
// going to 15 s and its EP1 NAK count to 47k; one host is one host for a
// reason, and this plugin only ever runs one bridge thread.

#pragma once

#include "Fm1ParameterDirectory.h"
#include "Fm1Protocol.h"
#include "Fm1Telemetry.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <deque>
#include <map>
#include <vector>

namespace fm1
{

class Fm1Bridge : public juce::Thread,
                  public juce::ChangeBroadcaster,
                  private juce::MidiInputCallback
{
public:
    Fm1Bridge();
    ~Fm1Bridge() override;

    enum class Status
    {
        stopped,        // the thread is not running
        searching,      // no port whose name matches
        portBusy,       // the port is there and will not open
        handshaking,    // opened, waiting for INFO
        mismatch,       // INFO came back but the layout is not one we can use
        connected
    };

    // THE ONLY UNIT THIS PLUGIN WILL WRITE TO.
    //
    // There is more than one FM-1 on the bench this was built on, and they
    // belong to different people's projects. The identity is baked into the
    // firmware image (firmware/tools/build.py PRODUCT) and reported over
    // SysEx, so it survives a cable swap, a replug and a renamed port --
    // none of which a port name does.
    //
    // PER-BUILD, NOT PER-UNIT. Two units flashed with the same build report
    // the same string. That is enough to keep MD-One's patches away from
    // R'LYEH's instrument, which is what this is for, and NOT enough to tell
    // two MD-Ones apart. The per-unit key is the flash part's factory UID,
    // which the firmware already reads for the USB serial
    // (hal/fm1_flash.h fl_uid_ram) but does not yet report here.
    static constexpr const char* kExpectedProduct = "FM-1_971";

    struct Snapshot
    {
        Status       status = Status::stopped;
        juce::String detail;                // one sentence a person can act on
        juce::String portName;

        // WHY THE LAST WRITE WAS TURNED AWAY, in words, or empty.
        //
        // doLoad refuses a patch whose size or magic does not match this
        // firmware, and until this existed it did so through logLine() ALONE.
        // Nobody reads a log they have no reason to open, so the only symptom
        // was the Send button appearing to do nothing -- which reads as a
        // broken button rather than as a patch from another firmware, and
        // sends the reader looking in entirely the wrong place.
        //
        // Cleared by the next load that passes the checks, so it describes
        // the current situation rather than accumulating history.
        juce::String loadRefusal;

        // WHICH UNIT THIS IS, in its own words: "FM-1_971".
        //
        // Empty until a unit has identified itself. A port name is a claim
        // and this is not -- see the handshake comment in the .cpp. Nothing
        // is written to a device until this matches kExpectedProduct.
        juce::String identity;
        // WHICH UNIT, where `identity` only says which BUILD. The 24-hex-char
        // serial Windows shows for this instrument, folded from the flash
        // UID the firmware now sends in INFO. Empty on a firmware from before
        // 2026-12-13, and on a flash part that cannot report one -- in both
        // cases the plugin tells units apart by port name, as it always did.
        juce::String unitSerial;

        // FM-1s THAT ANSWERED AND WERE NOT OURS, named so a person can see
        // why the plugin is still searching with an instrument plugged in.
        // "R'LYEH FM-1 (FM-1_7700)" is a far better thing to read than
        // silence, because silence looks identical to a broken cable.
        juce::StringArray foreignUnits;
        DeviceInfo   info;

        bool                 patchValid = false;
        std::vector<uint8_t> patch;         // the live mirror of the instrument

        bool      teleValid = false;
        Telemetry tele;
        juce::int64 teleAgeMs = 0;

        bool subscribed = false;
        int  changesSeen = 0;
        int  framesIn = 0;
        int  framesOut = 0;

        bool descriptorsValid = false;
        int  descriptorBytes = 0;
        int  describeWalks = 0;         // full walks since the bridge started
        int  describeRefreshes = 0;     // narrow re-walks for dynamic names
        int  paramWrites = 0;           // PARAM_SET frames actually sent
        int  paramClamps = 0;           // ... that came back changed
        int  paramErrors = 0;
        int  staleReplies = 0;      // a reply that arrived after its asker gave up

        juce::StringArray log;              // newest last, bounded
        juce::StringArray recentChanges;    // newest last, bounded
    };

    // Safe from any thread. Copies; call it once per repaint, not per field.
    Snapshot snapshot() const;

    // The directory is rebuilt whenever INFO arrives and is otherwise const.
    // Copied out for the same reason the snapshot is.
    ParameterDirectory directory() const;

    void startBridge();
    void stopBridge();

    // --- queued from the message thread ------------------------------------
    // Each of these returns immediately. The result shows up in the snapshot
    // and a line shows up in the log.

    void requestDump();

    // WRITES NOTHING TO FLASH. br_load_end calls patch_apply and sets the
    // shadow; settings_save is only reached by BR_C_SAVE or SHIFT+PATCH on the
    // panel (verified in firmware/firmware/src/bridge.c and drone.c). It DOES
    // change what the instrument sounds like, immediately, so it stays a
    // button and never a timer.
    void requestLoad (const std::vector<uint8_t>& patch);

    // A patch change under someone's hands: the sound is replaced, the
    // keyboard is left alone, and the device lands it on `commitQ`. Queued
    // like every other write, so it cannot overlap a dump or a Send.
    void requestLiveLoad (const std::vector<uint8_t>& patch, uint8_t commitQ);

    // THE EXPENSIVE ONE. settings_save erases a 4 KiB sector with the
    // interrupts off; the measured cost is in the telemetry frame and the
    // sound breaks for the duration. Only ever from a deliberate press.
    void requestSave();

    void setSubscribed (bool shouldSubscribe);

    void setTelemetryEnabled (bool shouldPoll);
    bool telemetryEnabled() const { return teleOn.load(); }

    // The log is the only place a player can find out WHY something did not
    // happen, so anything that can refuse an instruction needs to be able to
    // write to it -- including code outside this class, like the
    // program-change handler, which has four distinct ways to fail and no
    // other way to tell them apart.
    void log (const juce::String& line) { logLine (line); }

    // Clamped to at least kMinTelemetryIntervalMs: a telemetry round trip runs
    // between two midi_service calls and therefore widens the next MIDI gap by
    // about its own cost, which the frame reports as `tele_ticks`. Polling
    // fast inflates the very number being watched.
    void setTelemetryIntervalMs (int ms);
    int  telemetryIntervalMs() const { return teleIntervalMs.load(); }
    static constexpr int kMinTelemetryIntervalMs = 250;

    void requestTelemetryClear();

    // --- the parameter address ---------------------------------------------

    // Walk the instrument's descriptors. block < 0 walks everything (494
    // records, ~3.6 ms of the device's MIDI gap); block >= 0 with instance < 0
    // walks one block; both >= 0 walks one instance, which is what a dynamic
    // FX name costs to refresh.
    void requestDescribe (int block = -1, int instance = -1);

    // Seed the directory from a cached profile so the host can be given its
    // parameters before any device is reachable. Must be called before the
    // thread starts.
    void seedDirectory (const ParameterDirectory& d);

    // Called on the bridge thread after a walk or a successful merge changed
    // something a host would care about. `namesChanged` is false for the
    // first full walk and true for a rename.
    std::function<void (bool namesChanged)> onDescriptorsChanged;

    // --- parameter writes ---------------------------------------------------

    // Called on the bridge thread once per cycle when there is room to send.
    // The callback writes with writeParamNow() and returns how many it sent.
    // It is the ONLY place writeParamNow may be called from.
    std::function<int (int budget)> onPumpWrites;

    // One PARAM_SET and its reply, which carries the value AFTER the device's
    // own clamp -- a host that wrote 200 into a 0..9 control needs to be told
    // it holds 9, and the protocol answers that in the same round trip. The
    // reply is also the back-pressure: nothing else is sent until it lands.
    //
    // Writes RAM only. br_param takes the path a CC takes -- set the target,
    // mark midi_dirty, land it at the top of the next block -- so it cannot
    // provoke a flash write and does not re-trigger a gate.
    bool writeParamNow (const Address& a, uint8_t value, uint8_t& clamped);

    // How many writes one cycle may send. Each is a round trip, and each sits
    // between two midi_service calls on the device, so this is the knob that
    // decides how much of the instrument's MIDI gap automation costs.
    void setWriteBudget (int perCycle);
    int  writeBudget() const { return writeBudgetPerCycle.load(); }
    static constexpr int kDefaultWriteBudget = 16;

    // Nudge the bridge thread so a parameter a finger just moved goes out on
    // the next cycle rather than at the end of the idle wait. Signalling an
    // event is all it does, so it is safe from the audio thread -- but the
    // caller should still do it only on the 0 -> 1 edge of having work, not
    // once per parameter per block.
    void wake() { rxReady.signal(); }

    // Called on the bridge thread whenever the mirror moves, so the processor
    // can keep the project's copy in step without polling. Set once, before
    // the thread starts. `wholeImage` is true for a dump or a load -- where
    // every byte is news -- and false for a CHANGE frame, where only the
    // bytes reported by onDeviceValue moved.
    std::function<void (const std::vector<uint8_t>&, bool wholeImage)> onPatchChanged;

    // THE CONNECT EDGE, and nothing else.
    //
    // Fired once per handshake, after the mirror and the parameter set are
    // real, carrying the patch the instrument answered the connect dump
    // with. A reconnect after an unplug fires it again; a dump the user
    // asked for does NOT, and neither does a load, a CHANGE frame or a host
    // restoring plugin state.
    //
    // THAT NARROWNESS IS THE WHOLE POINT. It is what the opt-in send hangs
    // off (Fm1SendOnConnect.h): a connect means a port genuinely opened --
    // the set was loaded and found the instrument, or somebody plugged it in
    // -- which no scan, A/B, preset switch or undo can imitate, because the
    // bridge stays connected through all of them. Widening this to "any
    // dump" would hand those back the ability to rewrite an instrument.
    //
    // Called on the bridge's own thread, inside the handshake, so a handler
    // may queue work but must not block.
    std::function<void (const std::vector<uint8_t>& devicePatch)> onConnected;

    // A MIDI program change reached the instrument, which cannot answer it:
    // the library is here. (program, channel), both as they came off the
    // wire. Called on the bridge's own thread, like onPatchChanged -- the
    // handler is responsible for getting to the message thread if it needs
    // to, and for not blocking this one while it reads a file.
    std::function<void (int program, int channel)> onProgramChange;

    // Called on the bridge thread for every patch byte the device pushed, so
    // the host's parameters can follow the panel. `isFine` marks the Q8
    // fraction, which must not be written into a coarse host parameter.
    std::function<void (const Address&, uint8_t value, bool isFine)> onDeviceValue;

private:
    void run() override;

    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    void handlePartialSysexMessage (juce::MidiInput*, const juce::uint8*, int, double) override;

    struct Job
    {
        enum class Type { dump, load, save, subscribe, telemetry, describe };
        Type type = Type::dump;
        std::vector<uint8_t> payload;
        bool flag = false;
        int  a = -1, b = -1;
    };

    void post (Job job);
    bool takeJob (Job& out);

    /* One device, both halves. A host hands out an input and an output with
     * separate identifiers and no promise about order, so the two ends of one
     * unit can only be recognised by their shared product string -- that is
     * the one job a port name still has here, besides deciding what order to
     * knock in. WHO is at the other end is decided by the HELLO handshake. */
    struct Candidate { juce::MidiDeviceInfo in, out; };

    std::vector<Candidate> candidates() const;
    int  rank (const Candidate& c) const;        // try-order only, never identity
    bool openPorts (const Candidate& c);
    void closePorts();
    bool deviceStillListed() const;

    void discardStaleFrames();
    void send (uint8_t cmd, const uint8_t* body = nullptr, size_t n = 0);
    bool await (uint8_t& cmd, std::vector<uint8_t>& body, int timeoutMs);

    // ASK THE UNIT WHO IT IS, before anything is written to it. The reply
    // is NOT a bridge frame -- it is the Felucca identity packet the
    // installers use -- so it is parsed separately from await().
    bool askIdentity (juce::String& text, int timeoutMs);

    // Set by doHello when a unit answered and was somebody else's. Read by
    // the search loop on the same thread, so it needs no lock.
    juce::String foreignIdentity;
    bool awaitAck (const char* what, int timeoutMs = 2000);

    bool doHello();
    bool doDump();
    // `live` false is the old two-byte LOAD_BEGIN and the old device
    // behaviour: the whole patch, notes and gates, re-struck. That is what
    // "Send" means, and it is the default so no existing caller changes.
    //
    // `live` true adds the policy byte, which is the device's signal that
    // this is a patch change under someone's hands: the sound is replaced,
    // the keyboard is not touched, and commitQ says on which boundary.
    bool doLoad (const std::vector<uint8_t>& patch,
                 bool live = false,
                 uint8_t commitQ = cqNow);
    bool doSave();
    bool doSubscribe (bool on);
    bool doTelemetry (bool clear);
    bool doDescribe (int block, int instance);
    bool collectDescriptorStream (std::vector<uint8_t>& out);
    void scheduleDynamicRefresh (int block, int instance);
    void serviceDynamicRefresh();
    void drainChanges (int forMs);
    void applyChangeFrame (const std::vector<uint8_t>& body);

    /// Deal with a frame the device sent WITHOUT being asked, and say whether
    /// it was one. True means the frame is dealt with and the caller must step
    /// over it -- never treat it as the reply it was waiting for.
    ///
    /// EVERY RECEIVE PATH MUST CALL THIS. There are three of them -- the stale
    /// drain, the reply wait, and the idle poll -- and an unsolicited frame can
    /// arrive in any of them, because the device pushes on its own schedule and
    /// has no idea what this plugin is in the middle of. The 0x49 PC reply was
    /// added to one path only and was therefore dropped by the idle poll, which
    /// is where it almost always lands: the instrument asked for a patch and
    /// the plugin never heard. One function, three callers, so the next
    /// unsolicited reply cannot be half-wired the same way.
    bool handleUnsolicited (uint8_t cmd, const std::vector<uint8_t>& body);

    void setStatus (Status s, const juce::String& detail);
    void logLine (const juce::String& line);

    mutable juce::CriticalSection lock;     // guards `state` and `dir`
    Snapshot state;
    ParameterDirectory dir;

    juce::CriticalSection jobLock;
    std::deque<Job> jobs;

    juce::CriticalSection rxLock;
    std::deque<std::vector<uint8_t>> rx;    // inner sysex bodies, ID included
    // THE IDENTITY REPLY, AND NOTHING ELSE. It is the vendor's dialect, so
    // parseFrame cannot read it and it must not reach the code that calls
    // parseFrame. Short by design: it holds one answer to one question.
    std::deque<std::vector<uint8_t>> idRx;
    juce::WaitableEvent rxReady { false };

    std::unique_ptr<juce::MidiInput> midiIn;
    std::unique_ptr<juce::MidiOutput> midiOut;
    juce::String openedName;
    juce::String openedId;
    /* The identifier that last answered INFO. Tried first on the next probe,
     * so a reconnect costs one handshake and not one per unit on the bench.
     * A hint, like the name: it is still asked before it is believed. */
    juce::String lastGoodId;

    /* ASKED ONCE, NOT ONCE A SECOND. A port that stayed silent is another
     * firmware, and re-opening it every probe seizes a MIDI port somebody
     * else is working on -- which is exactly what this bridge was doing to
     * the R'LYEH unit. Forgotten the moment the device list changes, so a
     * unit that was merely rebooting is asked again as soon as it comes back
     * (its port leaves the list and returns, which is the same event). */
    juce::StringArray silentIds;
    juce::String portSig;

    std::atomic<bool> teleOn { true };
    std::atomic<int>  teleIntervalMs { 1000 };
    std::atomic<bool> teleClearNext { false };
    std::atomic<bool> wantSubscribe { true };
    bool subscribedNow = false;

    juce::int64 nextTeleAt = 0;
    juce::int64 nextProbeAt = 0;
    int consecutiveTimeouts = 0;

    std::atomic<int> writeBudgetPerCycle { kDefaultWriteBudget };
    std::atomic<bool> inPump { false };     // writeParamNow is only legal here

    // A dynamic FX label is a SNAPSHOT of the channel's loaded TYPE, so any
    // move inside such an instance can rename its siblings. Debounced per
    // instance: a knob sweep arrives as a CHANGE every 25 ms and re-walking
    // on each would cost more than the walk is worth.
    static constexpr int kDynamicDebounceMs = 400;
    std::map<uint32_t, juce::int64> dynamicDue;   // (block<<8|instance) -> when

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1Bridge)
};

juce::String statusText (Fm1Bridge::Status s);

} // namespace fm1
