// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Remote.h"

namespace fm1
{

namespace
{
// HOW OFTEN TO LOOK FOR THE PORT. A loopback port can appear at any moment
// -- loopMIDI creates them while everything else is running -- and the
// plugin is usually loaded before the user gets round to making one. Two
// seconds is far below the threshold at which somebody wonders whether it
// worked, and the scan is two list walks.
constexpr int kRescanMs = 2000;
} // namespace

Fm1Remote::~Fm1Remote()
{
    stop();
}

void Fm1Remote::start()
{
    openIfPresent();
    startTimer (kRescanMs);
}

void Fm1Remote::stop()
{
    stopTimer();
    closePort();
}

bool Fm1Remote::isConnected() const
{
    const juce::ScopedLock sl (lock);
    return midiIn != nullptr;
}

juce::String Fm1Remote::connectedPortName() const
{
    const juce::ScopedLock sl (lock);
    return openName;
}

juce::String Fm1Remote::portFragment() const
{
    const juce::ScopedLock sl (lock);
    return fragment;
}

void Fm1Remote::setPortFragment (const juce::String& f)
{
    {
        const juce::ScopedLock sl (lock);
        if (fragment == f)
            return;
        fragment = f;
    }
    // The old port is no longer the one asked for, whatever it was called.
    closePort();
    everSaidMissing = false;
    openIfPresent();
}

void Fm1Remote::closePort()
{
    std::unique_ptr<juce::MidiInput> dying;
    juce::String was;
    {
        const juce::ScopedLock sl (lock);
        dying.swap (midiIn);
        was = openName;
        openName = {};
    }
    // STOPPED AND DESTROYED OUTSIDE THE LOCK. stop() waits for a callback
    // that is already running to return, and that callback takes this same
    // lock -- holding it here would deadlock the two against each other.
    if (dying != nullptr)
    {
        dying->stop();
        dying.reset();
        if (onLog)
            onLog ("remote: closed \"" + was + "\"");
    }
}

void Fm1Remote::timerCallback()
{
    // STILL THERE? A loopback port vanishes when its owner deletes it, and
    // a MidiInput held open across that is a callback that will never come
    // again -- silently, which is the failure mode worth avoiding.
    {
        const juce::ScopedLock sl (lock);
        if (midiIn != nullptr)
        {
            bool stillListed = false;
            for (const auto& d : juce::MidiInput::getAvailableDevices())
                if (d.name == openName)
                {
                    stillListed = true;
                    break;
                }
            if (stillListed)
                return;
        }
    }

    if (isConnected())
    {
        closePort();
        everSaidMissing = false;
    }

    openIfPresent();
}

void Fm1Remote::openIfPresent()
{
    juce::String want;
    {
        const juce::ScopedLock sl (lock);
        if (midiIn != nullptr)
            return;
        want = fragment;
    }

    if (want.isEmpty())
        return;

    for (const auto& d : juce::MidiInput::getAvailableDevices())
    {
        if (! d.name.containsIgnoreCase (want))
            continue;

        auto opened = juce::MidiInput::openDevice (d.identifier, this);
        if (opened == nullptr)
        {
            // Windows MIDI inputs can be exclusive. Said in words rather
            // than left as a port that is listed and does nothing.
            if (onLog && ! everSaidMissing)
            {
                everSaidMissing = true;
                onLog ("remote: \"" + d.name + "\" is listed but would not open -- "
                       "something else has it.");
            }
            return;
        }

        opened->start();
        {
            const juce::ScopedLock sl (lock);
            openName = d.name;
            midiIn = std::move (opened);
        }
        everSaidMissing = false;

        if (onLog)
            onLog ("remote: listening on \"" + d.name + "\" -- program change "
                   "selects a slot; CC 102 commit policy, 103 resend, 104 next, "
                   "105 previous.");
        return;
    }

    // SAID ONCE, not every two seconds. A machine with no loopback port is
    // the normal case, not an error, and a log that repeats a non-problem
    // forever buries the lines that matter.
    if (onLog && ! everSaidMissing)
    {
        everSaidMissing = true;
        onLog ("remote: no MIDI input named \"" + want + "\" -- remote control is "
               "off. Make a loopback port with that name to turn it on.");
    }
}

// PURE, AND ON PURPOSE. No state, no callbacks, no thread: this is the only
// statement anywhere of what a MIDI message means to the bank, and both the
// host's buffer and the remote port read it. It can therefore be reasoned
// about -- and tested -- without a port, a host or an instrument.
RemoteCommand decodeRemote (const juce::MidiMessage& m)
{
    // A NOTE ON THE BANK CHANNEL IS THE SLOT, and this is the route that
    // matters: it is the only one a clip can carry. Note number is the slot
    // because both count 0..127 and there are exactly 128 slots -- no table,
    // no offset, nothing to get wrong.
    //
    // isNoteOn() is false for a note-on of velocity 0, which is how most
    // gear spells a note-off. That is wanted: a release is not a request.
    if (m.isNoteOn())
    {
        if (m.getChannel() != Fm1Remote::kBankChannel)
            return {};          // somebody playing; not addressed to the bank

        return { RemoteCommand::selectSlot,
                 m.getNoteNumber(),
                 m.getVelocity() >= Fm1Remote::kImmediateVelocity };
    }

    // JUCE numbers program changes from 0, which is what a bank slot is.
    // Kept beside the note: a hardware sequencer on the DIN chain sends
    // these, and taking it away would break a route that already works.
    // No velocity, so no "now" -- it takes the boundary that is set.
    if (m.isProgramChange())
        return { RemoteCommand::selectSlot, m.getProgramChangeNumber() };

    if (! m.isController())
        return {};              // note-offs, clock, SysEx, aftertouch

    const int val = m.getControllerValue();
    const bool pressed = val >= Fm1Remote::kSwitchThreshold;

    switch (m.getControllerNumber())
    {
        case Fm1Remote::ccCommitPolicy:
            // CLAMPED BY THE PROCESSOR, not here: setCommitQuantize already
            // owns the legal range, and a second opinion about it is a
            // second place for it to be wrong when a policy is added.
            return { RemoteCommand::commitPolicy, val };

        case Fm1Remote::ccResend:
            return pressed ? RemoteCommand { RemoteCommand::resend, 0 }
                           : RemoteCommand {};

        case Fm1Remote::ccNextSlot:
            return pressed ? RemoteCommand { RemoteCommand::nudgeSlot, +1 }
                           : RemoteCommand {};

        case Fm1Remote::ccPrevSlot:
            return pressed ? RemoteCommand { RemoteCommand::nudgeSlot, -1 }
                           : RemoteCommand {};

        default:
            return {};          // every other controller
    }
}

void Fm1Remote::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& m)
{
    // THE MIDI THREAD. The handler is an atomic store or a queue; see the
    // header. Nothing here reads a file or waits for anything.
    if (onMessage)
        onMessage (m);
}

} // namespace fm1
