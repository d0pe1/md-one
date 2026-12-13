// SPDX-License-Identifier: GPL-3.0-only
//
// WHICH INSTRUMENT, AND WHETHER IT IS OURS AT ALL -- without a device, a DAW
// or a plugin host. Compiles with a bare g++ and runs in the gate.
//
// These are the cases that are miserable to arrange on a bench: a second
// MD-One nobody owns, a flash part that lies about its ID, two instruments
// claiming the same one, a saved unit left at home. Each of them decides
// whether something gets written to an instrument, so each of them is worth
// a test that runs every time rather than a paragraph nobody re-reads.

#include "../src/Fm1UnitPick.h"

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

    fm1::UnitSeen unit (std::string uid, std::string port)
    {
        fm1::UnitSeen u;
        u.uid      = std::move (uid);
        u.identity = "FM-1_971";
        u.portBase = std::move (port);
        return u;
    }

    fm1::UnitChoice saved (std::string uid, std::string port)
    {
        fm1::UnitChoice c;
        c.uid      = std::move (uid);
        c.portBase = std::move (port);
        return c;
    }

    // The two real units on this bench, as Windows reports their serials.
    const std::string kMdOne = "46708C3C3333361500F1D95C";
    const std::string kRlyeh = "4670973C333336100073FB5C";
}

int main()
{
    using namespace fm1;

    std::cout << "\n== is it ours at all\n";

    check ("the expected unit is accepted",
           isExpectedUnit ("FM-1_971", "FM-1_971"));

    // THE ONE THAT MATTERS. R'LYEH's instrument answers the same protocol on
    // a port whose name also contains FM-1. Only the identity separates them.
    check ("R'LYEH's unit is refused",
           ! isExpectedUnit ("FM-1_7700", "FM-1_971"));

    check ("stock firmware is refused",
           ! isExpectedUnit ("FM-1_906", "FM-1_971"));

    check ("a unit that said nothing is refused",
           ! isExpectedUnit ("", "FM-1_971"));

    // The field is NUL-padded and fixed width, so padding is not a new unit.
    check ("padding is not a different unit",
           isExpectedUnit ("  FM-1_971 ", "FM-1_971"));

    // A prefix rule would accept whatever identity comes after ours.
    check ("a longer identity is not a prefix match",
           ! isExpectedUnit ("FM-1_9710", "FM-1_971"));

    std::cout << "\n== a UID that is not an identity\n";

    check ("a real UID is believed",        ! uidIsDegenerate (kMdOne));
    check ("the other real UID too",        ! uidIsDegenerate (kRlyeh));
    check ("no UID at all is degenerate",     uidIsDegenerate (""));
    check ("all FF is degenerate",            uidIsDegenerate ("FFFFFFFFFFFFFFFFFFFFFFFF"));
    check ("all 00 is degenerate",            uidIsDegenerate ("000000000000000000000000"));
    check ("all FF in lower case too",        uidIsDegenerate ("ffffffffffffffffffffffff"));
    check ("a truncated UID is degenerate",   uidIsDegenerate ("FF01"));

    std::cout << "\n== nothing plugged in\n";
    {
        const auto r = pickUnit ({}, {});
        check ("no units, nothing saved -> none", r.kind == Pick::none);
        check ("and it says so", ! r.why.empty());
    }
    {
        const auto r = pickUnit ({}, saved (kMdOne, "MD-One FM-1"));
        check ("no units, one saved -> none", r.kind == Pick::none);
    }

    std::cout << "\n== exactly one, which must keep working as it always has\n";
    {
        // TODAY'S FIRMWARE: no UID in the identity reply. One MD-One plugged
        // in must bind with nothing to configure, exactly as before any of
        // this existed. If this test ever fails, the feature broke the normal
        // case in order to protect against the rare one.
        const auto r = pickUnit ({ unit ("", "MD-One FM-1") }, {});
        check ("one unit, no UID, nothing saved -> binds", r.kind == Pick::bind && r.index == 0);
        check ("and does not complain about the missing UID", ! r.uidUntrustworthy);
    }
    {
        const auto r = pickUnit ({ unit (kMdOne, "MD-One FM-1") }, {});
        check ("one unit with a UID -> binds", r.kind == Pick::bind && r.index == 0);
    }
    {
        // A single unit whose flash lies is still the only unit there is.
        const auto r = pickUnit ({ unit ("FFFFFFFFFFFFFFFFFFFFFFFF", "MD-One FM-1") }, {});
        check ("one unit with a degenerate UID -> still binds", r.kind == Pick::bind);
    }

    std::cout << "\n== two MD-Ones\n";
    {
        const auto r = pickUnit ({ unit (kMdOne, "MD-One FM-1"),
                                   unit (kRlyeh, "MD-One FM-1 (2)") }, {});
        check ("two units, nothing saved -> ask, never guess", r.kind == Pick::ambiguous);
        check ("and nothing was bound", r.index == -1);
    }
    {
        const auto r = pickUnit ({ unit (kMdOne, "MD-One FM-1"),
                                   unit (kRlyeh, "MD-One FM-1 (2)") },
                                 saved (kRlyeh, "MD-One FM-1"));
        check ("saved UID wins over a stale saved name",
               r.kind == Pick::bind && r.index == 1);
    }
    {
        // DUPLICATE UIDs: two boxes insisting they are the same box. The UID
        // is then worth nothing and must not be used to choose.
        const auto r = pickUnit ({ unit (kMdOne, "MD-One FM-1"),
                                   unit (kMdOne, "MD-One FM-1 (2)") }, {});
        check ("duplicate UIDs -> ask", r.kind == Pick::ambiguous);
        check ("and it warns the IDs are not usable", r.uidUntrustworthy);
    }
    {
        const auto r = pickUnit ({ unit ("FFFFFFFFFFFFFFFFFFFFFFFF", "MD-One FM-1"),
                                   unit ("FFFFFFFFFFFFFFFFFFFFFFFF", "MD-One FM-1 (2)") }, {});
        check ("two degenerate UIDs -> ask", r.kind == Pick::ambiguous);
        check ("and it warns", r.uidUntrustworthy);
    }
    {
        // No UIDs anywhere (today's firmware) but a saved NAME, and only one
        // unit answers to it. The name is a disambiguator among units already
        // proven to be MD-Ones, never an identity.
        const auto r = pickUnit ({ unit ("", "MD-One FM-1"),
                                   unit ("", "MD-One FM-1 (2)") },
                                 saved ("", "MD-One FM-1 (2)"));
        check ("saved name picks among verified MD-Ones",
               r.kind == Pick::bind && r.index == 1);
    }
    {
        // Two instruments behind one name and no usable ID: there is no way
        // to tell them apart, so it must not pretend there is.
        const auto r = pickUnit ({ unit ("", "MD-One FM-1"),
                                   unit ("", "MD-One FM-1") },
                                 saved ("", "MD-One FM-1"));
        check ("same name twice, no UID -> ask", r.kind == Pick::ambiguous);
    }

    std::cout << "\n== the saved unit is not here\n";
    {
        const auto r = pickUnit ({ unit (kRlyeh, "MD-One FM-1 (2)") },
                                 saved (kMdOne, "MD-One FM-1"));
        check ("saved UID absent -> savedMissing, not a silent fallback",
               r.kind == Pick::savedMissing);
        check ("and nothing was bound", r.index == -1);
    }
    {
        const auto r = pickUnit ({ unit ("", "MD-One FM-1 (2)") },
                                 saved ("", "MD-One FM-1"));
        check ("saved name absent -> savedMissing", r.kind == Pick::savedMissing);
        check ("and nothing was bound", r.index == -1);
    }
    {
        // The failure this whole thing exists to prevent, in miniature: one
        // unit present, a different one saved. Binding to what is there would
        // be convenient and wrong.
        const auto r = pickUnit ({ unit (kRlyeh, "MD-One FM-1 (2)") },
                                 saved (kMdOne, "MD-One FM-1"));
        check ("never falls back to whatever happens to be plugged in",
               r.kind != Pick::bind);
    }

    std::cout << '\n'
              << (failures == 0 ? "all passed" : std::to_string (failures) + " FAILED")
              << '\n';
    return failures == 0 ? 0 : 1;
}
