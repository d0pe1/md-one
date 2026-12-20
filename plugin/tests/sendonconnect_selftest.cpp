// SPDX-License-Identifier: GPL-3.0-only
//
// WHETHER A CONNECT SENDS THE SET'S PATCH -- without a device, a DAW or a
// plugin host. Compiles with a bare g++ and runs in the gate.
//
// This is the only decision in the plugin that changes what an instrument
// sounds like with nobody pressing anything, so every branch of it gets a
// test that runs every time. The cases are exactly the ones that are
// miserable to arrange on a bench: a set saved under a firmware with a
// different patch size, a connect that arrives before the mirror is real,
// an instrument that already holds the right sound, and a one-byte nudge
// that must still count as a difference.
//
// THE FIXTURE IS THE REAL MEASUREMENT. The nine differing offsets below are
// not invented: they are the bytes that actually differed between two dumps
// of FM-1_971 taken two hours apart on 2026-12-13, and they are here so that
// "a working day of knob-turning is a difference worth sending" is a fact
// the gate re-checks rather than a sentence in a comment.

#include "../src/Fm1SendOnConnect.h"

#include <iostream>
#include <string>
#include <vector>

namespace
{
    int failures = 0;

    void check (const std::string& what, bool ok)
    {
        std::cout << (ok ? "  ok    " : "  FAIL  ") << what << '\n';
        if (! ok)
            ++failures;
    }

    // A 719-byte image with the real magic and a repeatable filling, so a
    // difference in the test is a difference somebody put there.
    std::vector<uint8_t> image (uint8_t magic = 0xEC)
    {
        std::vector<uint8_t> p (719);
        p[0] = magic;
        for (size_t i = 1; i < p.size(); ++i)
            p[i] = static_cast<uint8_t> ((i * 7 + 11) & 0x7F);
        return p;
    }
} // namespace

int main()
{
    using namespace fm1;

    std::cout << "send-on-connect decision\n";

    const auto set = image();

    // --- the shipped default ------------------------------------------------
    {
        auto other = set;
        other[44] = 0x01;

        const auto r = decideSendOnConnect (set, other, false);
        check ("a set that has not opted in sends nothing",
               r.kind == ConnectSend::disabled);
        check ("...and says so rather than going quiet", ! r.why.empty());

        // THE POINT OF THE FEATURE, stated as a test: the SAME two images
        // that were left alone above are sent once the set asks for it.
        const auto on = decideSendOnConnect (set, other, true);
        check ("the same pair with the set opted in is a send",
               on.kind == ConnectSend::send);
    }

    // --- nothing to send ----------------------------------------------------
    {
        const auto r = decideSendOnConnect ({}, set, true);
        check ("a set with no patch sends nothing",
               r.kind == ConnectSend::noSetPatch);

        // Both empty: still the set's problem, not the device's, because
        // that is the durable fact and the one worth reading.
        const auto both = decideSendOnConnect ({}, {}, true);
        check ("an empty set beats an unread device in the reason given",
               both.kind == ConnectSend::noSetPatch);
    }

    // --- connected, but the mirror is not real yet --------------------------
    {
        const auto r = decideSendOnConnect (set, {}, true);
        check ("a connect with no dump behind it sends nothing",
               r.kind == ConnectSend::deviceNotRead);
    }

    // --- the instrument is already right ------------------------------------
    {
        const auto r = decideSendOnConnect (set, set, true);
        check ("an instrument that already matches is left alone",
               r.kind == ConnectSend::alreadyMatches);
        check ("...and reports 0 differing bytes", r.bytesDiffer == 0);
        check ("...and no first difference", r.firstDifference == -1);
    }

    // --- a set from another firmware ----------------------------------------
    //
    // The 709-byte image is the real previous patch format (docs/MEASUREMENTS.md).
    // A set saved before the 719-byte change must be refused rather than
    // sent, and refused HERE rather than by the load, so that no backup is
    // written and nobody is told a send is happening.
    {
        std::vector<uint8_t> older (709, 0x11);
        older[0] = 0xEC;

        const auto r = decideSendOnConnect (older, set, true);
        check ("a 709-byte set against a 719-byte instrument is refused",
               r.kind == ConnectSend::wrongFormat);
        check ("...and the sentence names both sizes",
               r.why.find ("709") != std::string::npos
                   && r.why.find ("719") != std::string::npos);
    }

    // The length that is right and the format that is not -- the failure
    // that loads cleanly and sounds wrong.
    {
        auto wrong = image (0xAB);
        const auto r = decideSendOnConnect (wrong, set, true);
        check ("a right-length patch with the wrong magic is refused",
               r.kind == ConnectSend::wrongFormat);
        check ("...and the sentence names both magics",
               r.why.find ("0xAB") != std::string::npos
                   && r.why.find ("0xEC") != std::string::npos);
    }

    // --- one byte is a difference -------------------------------------------
    //
    // The smallest thing that can be true. If this ever reports
    // alreadyMatches, the whole feature is a no-op that looks like it works.
    {
        auto nudged = set;
        nudged[261] = static_cast<uint8_t> (nudged[261] ^ 0x01);

        const auto r = decideSendOnConnect (set, nudged, true);
        check ("one changed byte is a send", r.kind == ConnectSend::send);
        check ("...counted as exactly one", r.bytesDiffer == 1);
        check ("...and located", r.firstDifference == 261);
    }

    // --- the measured fixture: a working day of knob-turning ----------------
    {
        auto played = set;
        const int moved[] = { 1, 8, 9, 12, 17, 18, 44, 59, 261 };
        for (int o : moved)
            played[static_cast<size_t> (o)] =
                static_cast<uint8_t> (played[static_cast<size_t> (o)] ^ 0x3F);

        const auto r = decideSendOnConnect (set, played, true);
        check ("the 2026-12-13 nine-byte drift is a send", r.kind == ConnectSend::send);
        check ("...all nine counted", r.bytesDiffer == 9);
        check ("...first at offset 1", r.firstDifference == 1);
        check ("...and the sentence carries the count",
               r.why.find ("9 of 719") != std::string::npos);
    }

    // --- the counting helpers, on their own ---------------------------------
    //
    // A truncated image must never count as a match over its prefix: that is
    // the reading that would let half a patch look identical.
    {
        std::vector<uint8_t> a { 1, 2, 3, 4 };
        std::vector<uint8_t> prefix { 1, 2 };

        check ("identical vectors differ in nothing", countDifferingBytes (a, a) == 0);
        check ("a common prefix still differs by the missing tail",
               countDifferingBytes (a, prefix) == 2);
        check ("...and the first difference is where the short one stops",
               firstDifferingByte (a, prefix) == 2);
        check ("length mismatch is symmetric",
               countDifferingBytes (prefix, a) == countDifferingBytes (a, prefix));
        check ("two empty images differ in nothing",
               countDifferingBytes ({}, {}) == 0 && firstDifferingByte ({}, {}) == -1);
    }

    std::cout << '\n'
              << (failures == 0 ? "all passed" : std::to_string (failures) + " FAILED")
              << '\n';
    return failures == 0 ? 0 : 1;
}
