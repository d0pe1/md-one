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

    struct Snapshot
    {
        Status       status = Status::stopped;
        juce::String detail;                // one sentence a person can act on
        juce::String portName;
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
    // shadow; settings_save is only reached by BR_C_SAVE or SHIFT+SAVE on the
    // panel (verified in firmware/firmware/src/bridge.c and drone.c). It DOES
    // change what the instrument sounds like, immediately, so it stays a
    // button and never a timer.
    void requestLoad (const std::vector<uint8_t>& patch);

    // THE EXPENSIVE ONE. settings_save erases a 4 KiB sector with the
    // interrupts off; the measured cost is in the telemetry frame and the
    // sound breaks for the duration. Only ever from a deliberate press.
    void requestSave();

    void setSubscribed (bool shouldSubscribe);

    void setTelemetryEnabled (bool shouldPoll);
    bool telemetryEnabled() const { return teleOn.load(); }

    // Clamped to at least kMinTelemetryIntervalMs: a telemetry round trip runs
    // between two midi_service calls and therefore widens the next MIDI gap by
    // about its own cost, which the frame reports as `tele_ticks`. Polling
    // fast inflates the very number being watched.
    void setTelemetryIntervalMs (int ms);
    int  telemetryIntervalMs() const { return teleIntervalMs.load(); }
    static constexpr int kMinTelemetryIntervalMs = 250;

    void requestTelemetryClear();

    // Called on the bridge thread whenever the mirror moves, so the processor
    // can keep the project's copy in step without polling. Set once, before
    // the thread starts.
    std::function<void (const std::vector<uint8_t>&)> onPatchChanged;

private:
    void run() override;

    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;
    void handlePartialSysexMessage (juce::MidiInput*, const juce::uint8*, int, double) override;

    struct Job
    {
        enum class Type { dump, load, save, subscribe, telemetry };
        Type type = Type::dump;
        std::vector<uint8_t> payload;
        bool flag = false;
    };

    void post (Job job);
    bool takeJob (Job& out);

    bool openPorts();
    void closePorts();
    bool deviceStillListed() const;

    void send (uint8_t cmd, const uint8_t* body = nullptr, size_t n = 0);
    bool await (uint8_t& cmd, std::vector<uint8_t>& body, int timeoutMs);
    bool awaitAck (const char* what, int timeoutMs = 2000);

    bool doHello();
    bool doDump();
    bool doLoad (const std::vector<uint8_t>& patch);
    bool doSave();
    bool doSubscribe (bool on);
    bool doTelemetry (bool clear);
    void drainChanges (int forMs);
    void applyChangeFrame (const std::vector<uint8_t>& body);

    void setStatus (Status s, const juce::String& detail);
    void logLine (const juce::String& line);

    mutable juce::CriticalSection lock;     // guards `state` and `dir`
    Snapshot state;
    ParameterDirectory dir;

    juce::CriticalSection jobLock;
    std::deque<Job> jobs;

    juce::CriticalSection rxLock;
    std::deque<std::vector<uint8_t>> rx;    // inner sysex bodies, ID included
    juce::WaitableEvent rxReady { false };

    std::unique_ptr<juce::MidiInput> midiIn;
    std::unique_ptr<juce::MidiOutput> midiOut;
    juce::String openedName;

    std::atomic<bool> teleOn { true };
    std::atomic<int>  teleIntervalMs { 1000 };
    std::atomic<bool> teleClearNext { false };
    std::atomic<bool> wantSubscribe { true };
    bool subscribedNow = false;

    juce::int64 nextTeleAt = 0;
    juce::int64 nextProbeAt = 0;
    int consecutiveTimeouts = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1Bridge)
};

juce::String statusText (Fm1Bridge::Status s);

} // namespace fm1
