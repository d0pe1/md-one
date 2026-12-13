// SPDX-License-Identifier: GPL-3.0-only
//
// MIDI REMOTE CONTROL, ON A PORT OF ITS OWN.
//
// WHY A PORT OF ITS OWN, WHEN THE HOST'S MIDI GRAPH ALSO WORKS.
//
// SUPERSEDED, 2026-12-13. This comment used to say the Bridge was
// NEEDS_MIDI_INPUT FALSE and that the host's MIDI graph was closed to it,
// because accepting MIDI would move delay compensation and a PDC change
// desynchronises every externally clocked box on this bench. Both halves
// turned out to be wrong, and leaving them here would send the next reader
// down a route that was never blocked:
//
//   - the plugin is NEEDS_MIDI_INPUT TRUE (plugin/CMakeLists.txt), and
//   - it reports latency_in_samples 0 in Live, so nothing moved. The PDC
//     fear was reasonable and did not survive measurement.
//
// The host door is now the PRIMARY route and the one an agent scripts:
// a note on channel 16 from any track whose output is "16-MD-One Bridge".
// Verified in Live on 2026-12-13. See CAPABILITIES.md.
//
// This port still earns its place as the door that does NOT depend on the
// host: no MIDI track, no routing, no bus, nothing to wire up in the DAW,
// and it works when the plugin is not in a session at all. It is also,
// honestly, the less reliable of the two -- see the intermittency note in
// CAPABILITIES.md §2.
//
// It opens a MIDI input DIRECTLY --
// the same thing Fm1Bridge already does for the instrument's own port. The
// host never sees it. No MIDI track, no routing, no bus, no PDC, nothing
// for the user to wire up in the DAW at all.
//
// WHAT IT CONTROLS, AND WHAT IT DELIBERATELY DOES NOT.
//
// Everything here either selects a slot or says when a slot lands. The
// bank's EDITING commands -- Fill from library, Clear all, Save, Load,
// Move up/down -- are reachable only from the UI, on purpose. A bank is
// built once, with a mouse, before the set; the cost of a stray CC during
// the set is losing it, and no foot controller is worth that. If they are
// ever wanted here they should arrive behind something deliberate, not as
// four more control numbers.
//
// THE CONTROL NUMBERS come from 102..119, which the MIDI specification
// leaves undefined precisely so a device can claim some without colliding
// with a standard meaning.
//
//   Program Change n   select slot n              (0..127)
//   CC 102  value      commit policy              (0 now, 1 beat, 2 bar,
//                                                  3 two bars, 4 four bars;
//                                                  anything higher clamps)
//   CC 103  >= 64      send the current slot again
//   CC 104  >= 64      next slot
//   CC 105  >= 64      previous slot
//
// Any channel. Everything else on the port is ignored, including SysEx:
// this is not a second way into the instrument and does not speak its
// protocol.
//
// THE PORT IS FOUND BY NAME, not chosen in a dialog. Windows has no native
// virtual MIDI, so this expects a loopback port -- loopMIDI or equivalent --
// whose name contains "MD-One Remote". Making one is two clicks and then it
// is permanent; a port selector in the plugin would be more UI to maintain
// and one more setting to lose the way the MD-One port's Sync tick was lost
// when its USB serial changed. If no such port exists, the remote is simply
// off, which is the right default for a machine that has never heard of it.

#pragma once

#include <juce_audio_devices/juce_audio_devices.h>

#include <functional>
#include <memory>

namespace fm1
{

// WHAT A MIDI MESSAGE MEANS TO THE BANK, decided in exactly one place.
//
// TWO DOORS, ONE TABLE. The same messages arrive by two routes -- the host's
// own MIDI buffer, when the plugin is on a track that feeds it, and the
// remote port below, which bypasses the host entirely. Those are different
// threads and different code, and the one thing that must NOT differ is what
// a message means. So neither of them reads a control number: they both call
// decodeRemote and act on what comes back.
struct RemoteCommand
{
    enum Kind
    {
        nothing,        // not ours -- notes, clock, SysEx, an unclaimed CC
        selectSlot,     // value is the slot
        nudgeSlot,      // value is +1 or -1
        commitPolicy,   // value is the raw CC value; the processor clamps it
        resend          // value unused
    };

    Kind kind  = nothing;
    int  value = 0;

    // VELOCITY PICKS WHEN, NOT HOW LOUD -- selectSlot from a note only.
    //
    // A hard note cuts to the slot immediately; a soft one waits for the
    // commit boundary the bank page is set to. That is how a player asks for
    // "next bar" without reaching for a menu mid-set, and it is the rule
    // TR-8S Total Command already uses for its pattern changes, so the two
    // instruments in this rack do not need two explanations.
    //
    // A program change carries no velocity, so it leaves this false and
    // takes the boundary the bank page is set to.
    bool immediate = false;
};

RemoteCommand decodeRemote (const juce::MidiMessage& m);

class Fm1Remote final : private juce::MidiInputCallback,
                        private juce::Timer
{
public:
    Fm1Remote() = default;
    ~Fm1Remote() override;

    // THE DEFAULT NAME. A fragment, matched case-insensitively, so
    // "MD-One Remote", "MD-One Remote 3" and whatever index Windows appends
    // all answer to it.
    static constexpr const char* kDefaultPortFragment = "MD-One Remote";

    // The undefined-range control numbers this claims. Named rather than
    // spelled inline so the documentation and the parser cannot drift.
    enum ControlNumber
    {
        ccCommitPolicy = 102,
        ccResend       = 103,
        ccNextSlot     = 104,
        ccPrevSlot     = 105
    };

    // A CC is a switch when it is past halfway. Momentary foot switches send
    // 127 then 0, and taking the 0 as a second press would make every stomp
    // a double stomp.
    static constexpr int kSwitchThreshold = 64;

    // THE BANK'S OWN CHANNEL, so playing the instrument never changes patch.
    //
    // A NOTE, NOT A PROGRAM CHANGE, is how a preset change gets into a clip.
    // Live's clip holds notes and the Live Object Model can write them; its
    // Bank/Sub-Bank/Pgm field is in the Notes box and is not scriptable at
    // all. A program change can only be played AT the plugin from somewhere
    // else, which is no use to anyone drawing a set in the Session view.
    //
    // But notes are also what a performer plays, and a bank that answered to
    // every note would change patch every time somebody held a chord. So it
    // answers on one channel and ignores the other fifteen: pick
    // "16-MD-One Bridge" in a MIDI To menu and the setup is done.
    //
    // Sixteen, matching TR-8S Total Command's kit channel, so one convention
    // covers both instruments.
    static constexpr int kBankChannel = 16;

    // Past halfway is "now", below it is "at the boundary" -- the same split
    // as kSwitchThreshold, for the same reason: 64 is the middle of a 7-bit
    // range and every controller can land on either side of it deliberately.
    static constexpr int kImmediateVelocity = 64;

    // CALLED ON THE MIDI THREAD. Keep it to atomics and queues: no file
    // reads, no locks held long, nothing that can block a MIDI callback.
    // See the note in PluginProcessor.h on why a command moves the PROGRAM
    // parameter instead of loading a patch itself.
    std::function<void (const juce::MidiMessage&)> onMessage;

    // Said on the message thread, from the rescan timer, never from MIDI.
    std::function<void (const juce::String&)> onLog;

    void start();
    void stop();

    bool         isConnected() const;
    juce::String connectedPortName() const;

    // Persisted with the session so a rig that renamed its port keeps
    // working. Changing it closes any open port and looks again.
    void         setPortFragment (const juce::String& fragment);
    juce::String portFragment() const;

private:
    void timerCallback() override;
    void handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage&) override;

    void openIfPresent();
    void closePort();

    juce::CriticalSection            lock;
    std::unique_ptr<juce::MidiInput> midiIn;
    juce::String                     fragment { kDefaultPortFragment };
    juce::String                     openName;
    bool                             everSaidMissing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1Remote)
};

} // namespace fm1
