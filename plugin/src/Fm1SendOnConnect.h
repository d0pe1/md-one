// SPDX-License-Identifier: GPL-3.0-only
//
// SHOULD THE SET'S PATCH GO TO THE INSTRUMENT THE MOMENT IT CONNECTS?
//
// The default answer is still no, and PluginProcessor.h argues it at length.
// This file is the OPT-IN: a set that wants its sound back automatically can
// ask for it, and this is the one place that decides whether the asking is
// honoured on this particular connect.
//
// WHY A CONNECT AND NOT A STATE RESTORE. The policy comment lists three
// reasons to refuse an automatic send, and the third is the sharp one: hosts
// call setStateInformation during scans, A/B, preset switches and undo, none
// of which mean "the performer has opened this set". A CONNECT does not
// happen at any of those moments -- the bridge is already connected through
// all of them, or in a scan it never opens a port at all. A connect edge
// means a port genuinely opened: the set was loaded and found the
// instrument, or somebody plugged it in. Those are the two moments where
// "make the instrument match the set" is the right thing, and they are the
// only two this fires on.
//
// WHAT THAT LEAVES. Reason two survives and is not papered over: if the
// panel has been turned since the set was saved, a send overwrites it. The
// caller's answer is to write the instrument's buffer to a file BEFORE
// sending, which is cheap because the connect dump already put those bytes
// in its hand. A LOAD is RAM only -- nothing reaches flash -- so the worst
// case is a replaced edit buffer with a file sitting next to it.
//
// WHY BYTE EQUALITY IS A FAIR TEST, measured rather than assumed. Two dumps
// of the same instrument taken two hours apart on 2026-12-13 differed in 9
// of 719 bytes, at offsets 1, 8, 9, 12, 17, 18, 44, 59 and 261, and every
// one of them was a parameter value somebody had turned. There is no
// timestamp, counter or sequence number in the image to drift on its own,
// and the gate already asserts that a load followed by a dump round-trips
// with 0 of 719 bytes differing (CAPABILITIES.md). So "equal" really does
// mean "the instrument is already playing this set's sound", and "different"
// really does mean somebody changed something.
//
// NO JUCE ON PURPOSE, for the reason Fm1UnitPick.h gives: every case here is
// miserable to arrange on a bench -- a set saved under a firmware with a
// different patch size, a connect before the mirror is real, an instrument
// that already matches -- and all of them are a `std::vector<uint8_t>` away
// from being free to test with a bare g++ in the gate.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fm1
{

// WHAT A CONNECT SHOULD DO ABOUT THE SET'S PATCH. Exactly one of these, and
// only the last one writes anything.
enum class ConnectSend
{
    disabled,        // this set has not asked for it. The shipped default.
    noSetPatch,      // the set carries no patch, so there is nothing to send
    deviceNotRead,   // connected, but the mirror is not real yet
    wrongFormat,     // the set's patch is not this instrument's format
    alreadyMatches,  // byte for byte -- the instrument is already right
    send             // back the instrument's buffer up, then send
};

struct ConnectSendResult
{
    ConnectSend kind = ConnectSend::disabled;

    // How many bytes the two images disagree on, and where the first
    // disagreement is. Meaningful for ::send and ::alreadyMatches (where
    // they are 0 and -1); left at 0 and -1 for everything else, because for
    // those two the question was never reached.
    //
    // THESE ARE FOR THE LOG, and they earn their place there. A send that
    // moved 3 bytes and a send that moved 300 are different events -- the
    // first is a knob somebody nudged, the second is a different sound --
    // and a line that says which is the difference between a person trusting
    // this feature and a person turning it off.
    int bytesDiffer = 0;
    int firstDifference = -1;

    // A sentence for a person. ALWAYS set, including on the happy paths:
    // "nothing happened" is the outcome most worth being able to read back,
    // because it is the one that looks identical to a broken feature.
    std::string why;
};

// HOW MANY BYTES TWO IMAGES DISAGREE ON. Different lengths count as
// differing over the overlap plus every byte only one of them has, which is
// a number rather than a refusal -- deciding what a length mismatch MEANS is
// decideSendOnConnect's job, not this one's.
int countDifferingBytes (const std::vector<uint8_t>& a, const std::vector<uint8_t>& b);

// THE OFFSET OF THE FIRST DISAGREEMENT, or -1 if there is none within the
// shorter of the two. A length mismatch with a common prefix reports the
// length of that prefix, which is the first offset at which they differ.
int firstDifferingByte (const std::vector<uint8_t>& a, const std::vector<uint8_t>& b);

// THE DECISION.
//
// `devicePatch` is what the instrument answered the connect dump with, and
// it is the AUTHORITY ON FORMAT: the set's patch is checked against it, not
// against a constant in this file. An instrument that has been reflashed to
// a firmware with a different patch size or magic will therefore turn away
// a set saved under the old one, and say so, with no constant here needing
// to be kept in step with the firmware.
//
// NOTHING HERE WRITES, OPENS OR SENDS ANYTHING. It reads two vectors and
// returns a verdict, which is what makes every branch testable without an
// instrument -- and what keeps the one path that changes an instrument's
// sound to a single `if` at the call site.
ConnectSendResult decideSendOnConnect (const std::vector<uint8_t>& setPatch,
                                       const std::vector<uint8_t>& devicePatch,
                                       bool enabled);

} // namespace fm1
