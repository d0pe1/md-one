// SPDX-License-Identifier: GPL-3.0-only
//
// THE ARBITRATION, and nothing else. Three predicates and one constant: the
// whole of the rule that decides which side of the cable wins, with no JUCE in
// it so it can be read, argued with and tested without a plugin host.
//
// --- WHY THIS FILE EXISTS ---------------------------------------------------
//
// PluginProcessor.h argues that one line stops the loop running away: "a write
// happens only when the host's value DIFFERS from the last value the device is
// known to hold". That line is `hostValueNeedsWriting` below and it is still
// true -- but it guards only the WRITE side, and it only stops the loop when
// the host's value and the device's value are allowed to converge. Two real
// situations break that assumption, and they broke it in Ableton:
//
// 1. THE RATCHET. A modulation-mode LFO in Live applies its depth ON TOP OF
//    the parameter's base value, and the base is what a host-visible write
//    moves. So the plugin writes base+depth to the instrument; the byte
//    genuinely changed, so the instrument reports it back as a 45 CHANGE; the
//    plugin pushes that into the host; the base becomes base+depth; the next
//    LFO tick asks for base+2*depth. The host and the device agree at every
//    step -- `hostValueNeedsWriting` is satisfied every time -- and the point
//    of origin walks into the top of the range.
//
//    The step is the PUSH. Not the write, not the CHANGE: both of those are
//    correct and necessary. So the rule is about the push, and it is
//    `deviceChangeIsNews`: while the plugin is still writing a control, the
//    instrument's reports of that control are the tail of the plugin's own
//    writing and are not news for the host.
//
//    WHAT THIS COSTS, said plainly: a panel move on a control the host is
//    driving at that moment is ignored, and the host's value is written back
//    over it. That is not a regression, it is what automation means -- two
//    hands on one wheel, and the one with the lane wins. It heals with no
//    special case: the suppressed CHANGE still moves `deviceValue`, so the
//    pump still sees the disagreement and still writes the host's value, and
//    the two converge on the host's. Nothing is left diverged.
//
//    WHY NOT VALUE EQUALITY. The obvious rule -- suppress the push when the
//    arriving value equals what the plugin last wrote -- does not survive a
//    moving LFO. The instrument's change scan runs every 25 ms while the pump
//    writes far more often than that, so a CHANGE routinely carries a value
//    the plugin wrote TWO writes ago. It equals nothing current, it is pushed,
//    and the ratchet turns anyway. A time window does not care how many writes
//    are in flight, which is exactly the property needed.
//
// 2. THE JITTER. The instrument scans for changes every 25 ms, so during a
//    fast panel sweep several values are in flight at once. A queued CHANGE
//    that reaches the message thread after a newer one has already moved
//    `deviceValue` is a value the panel has moved past. Push it and the host
//    steps backwards; worse, that push raises a dirty bit whose value now
//    disagrees with `deviceValue`, so the pump writes the STALE value back and
//    drags the instrument backwards under the user's hand. That is the "the
//    app keeps overwriting what I set on the device" report, and it is the
//    same root cause wearing different clothes: a device-originated value that
//    re-entered the write path as though the host had moved it.
//
//    `deviceValueStillCurrent` is the guard. Nothing is lost by dropping a
//    stale arrival: every move of `deviceValue` queues its own arrival, so the
//    newer value is already behind it in the same queue.
//
// None of this is a suppression flag, a generation count or an "I am applying
// an echo" thread-local -- the three things PluginProcessor.h rejects, and
// rightly, because the host calls back on a thread and at a time of its own
// choosing. Every input below is state the loop already keeps.

#pragma once

#include <cstdint>

namespace fm1
{

// How long after the plugin's own write to a control the instrument's reports
// of that control are still the tail of that write rather than news.
//
// The floor is one of the instrument's change scans (25 ms) plus the worst
// case a write is allowed to take before the bridge gives up on it (150 ms,
// Fm1Bridge::writeParamNow), which is 175 ms. 250 ms leaves margin for the
// transport without being long enough to notice: it is the delay between
// letting go of a host control and the panel being listened to again, and a
// quarter of a second of that is below the threshold at which a knob feels
// unresponsive. While the host keeps writing -- which is what a running LFO
// or an automation lane does -- every write re-opens the window, so the gate
// stays shut for exactly as long as the host is driving and not one cycle
// longer.
inline constexpr uint32_t kEchoWindowMs = 250;

// THE WRITE SIDE, unchanged and restated here so the whole rule is in one
// place: the instrument is told something only when the host holds a value it
// is not already holding.
inline bool hostValueNeedsWriting (int hostValue, int deviceValue) noexcept
{
    return hostValue != deviceValue;
}

// THE PUSH SIDE, part one -- the ratchet guard. Is a 45 CHANGE on this control
// news for the host, or is it the instrument repeating what the plugin has
// just been writing to it?
//
// `lastPluginWriteMs` is zero until the plugin has written that control at
// all. Compare with UNSIGNED subtraction: the millisecond counter wraps about
// every 49 days and `now - then` stays correct across the wrap, while any
// signed comparison does not.
inline bool deviceChangeIsNews (uint32_t nowMs, uint32_t lastPluginWriteMs) noexcept
{
    return lastPluginWriteMs == 0
        || static_cast<uint32_t> (nowMs - lastPluginWriteMs) >= kEchoWindowMs;
}

// THE PUSH SIDE, part two -- the jitter guard. A queued device value is worth
// pushing only while it is still what the device holds. `deviceValue` is the
// authority and it moves the moment a newer CHANGE lands, which is the whole
// test.
inline bool deviceValueStillCurrent (int queuedValue, int deviceValueNow) noexcept
{
    return queuedValue == deviceValueNow;
}

} // namespace fm1
