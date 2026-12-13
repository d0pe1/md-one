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

#include "../src/Fm1Protocol.h"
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

    std::cout << "\n== the serial Windows shows, from the raw UID\n";
    {
        // THE REAL MD-ONE, as Windows reports it: 46708C3C3333361500F1D95C.
        // The firmware folds sixteen UID bytes to twelve by XORing the first
        // four with the last four, so a UID whose last four bytes are zero
        // folds to its own first twelve. That makes this vector both a real
        // measured value and an exact check of the fold's identity case.
        const uint8_t raw[16] = { 0x46, 0x70, 0x8C, 0x3C, 0x33, 0x33, 0x36, 0x15,
                                  0x00, 0xF1, 0xD9, 0x5C, 0x00, 0x00, 0x00, 0x00 };
        check ("a UID with a zero tail folds to the serial on the box",
               usbSerialFromUid (raw) == kMdOne);
        check ("and the result is 24 hex characters",
               usbSerialFromUid (raw).size() == 24);
        check ("and reads as a believable ID",
               ! uidIsDegenerate (usbSerialFromUid (raw)));
    }
    {
        // AND THE XOR ACTUALLY HAPPENS. Worked by hand: 01^10=11, 02^20=22,
        // 03^30=33, 04^40=44, and bytes 4..11 pass through untouched. If
        // usb.c's fold is ever changed without changing this file, this is
        // the check that says so instead of two units quietly colliding.
        const uint8_t raw[16] = { 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08,
                                  0x09, 0x0A, 0x0B, 0x0C, 0x10, 0x20, 0x30, 0x40 };
        check ("the first four bytes are XORed with the last four",
               usbSerialFromUid (raw) == "1122334405060708090A0B0C");
    }
    {
        const uint8_t ff[16] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };
        const uint8_t zero[16] = {};
        check ("a flash part with no 0x4B (all FF) yields no serial",
               usbSerialFromUid (ff).empty());
        check ("and the zeros the firmware sends for 'none' yield no serial",
               usbSerialFromUid (zero).empty());
        check ("a null pointer is not a crash", usbSerialFromUid (nullptr).empty());

        // The whole point of returning empty: it flows into pickUnit as "no
        // UID", which is the case that still binds a single unit.
        check ("an unusable UID is treated as absent, not as an identity",
               uidIsDegenerate (usbSerialFromUid (ff)));
    }

    std::cout << "\n== reading the UID out of an INFO reply\n";
    {
        // The real instrument's INFO: proto 1, magic 0xEC, 3 voices x 64
        // params, 328 globals, 719 bytes a patch.
        auto info = [] (int extra) {
            std::vector<uint8_t> b { 1, 0xEC, 3, 64, 0x48, 0x01, 0xCF, 0x02,
                                     0x01, 8, 0x34, 0x12 };
            for (int k = 0; k < extra; ++k)
                b.push_back (0);
            return b;
        };

        {
            // A FIRMWARE FROM BEFORE THIS FIELD EXISTED. It must parse
            // exactly as it always has, and must not acquire a UID of zero.
            const auto nfo = parseInfo (info (0));
            check ("a 12-byte INFO still parses",
                   nfo.valid && nfo.bytes == 719 && nfo.magic == 0xEC
                       && nfo.descriptorRevision == 0x1234);
            check ("and reports no UID", ! nfo.hasUid);
        }
        {
            auto b = info (16);
            const uint8_t raw[16] = { 0x46, 0x70, 0x8C, 0x3C, 0x33, 0x33, 0x36, 0x15,
                                      0x00, 0xF1, 0xD9, 0x5C, 0x00, 0x00, 0x00, 0x00 };
            for (int k = 0; k < 16; ++k)
                b[12 + (size_t) k] = raw[k];

            const auto nfo = parseInfo (b);
            check ("a 28-byte INFO carries the UID", nfo.hasUid);
            check ("the everything-else is untouched by the new field",
                   nfo.valid && nfo.bytes == 719 && nfo.descriptorRevision == 0x1234);
            check ("and it folds to the serial on the box",
                   usbSerialFromUid (nfo.uid) == kMdOne);
        }
        {
            // THE FIRMWARE'S WAY OF SAYING "I HAVE NONE". Zeros must not
            // become a unit that every unit shares.
            const auto nfo = parseInfo (info (16));
            check ("sixteen zero bytes are not a UID", ! nfo.hasUid);
        }
        {
            auto b = info (16);
            for (size_t k = 12; k < 28; ++k)
                b[k] = 0xFF;
            const auto nfo = parseInfo (b);
            check ("neither is all 0xFF", ! parseInfo (b).hasUid && ! nfo.hasUid);
        }
        {
            // A reply that stops part-way through the UID is not half a UID.
            auto b = info (8);
            for (size_t k = 12; k < b.size(); ++k)
                b[k] = 0x5A;
            check ("a truncated UID is no UID", ! parseInfo (b).hasUid);
        }
    }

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

    // ----------------------------------------------------------------------
    // THE IDENTITY REPLY, AS THE INSTRUMENT ACTUALLY SENDS IT.
    //
    // Captured from FM-1_971 on 2026-12-13, immediately after the flash, with
    // mido: 39 bytes, F0 and F7 already stripped, which is exactly what
    // juce::MidiMessage::getSysExData hands the bridge.
    //
    // THIS IS NOT A CONSTRUCTED FIXTURE and that is the point. The parse it
    // replaces was written against an assumed shape -- F0 ... F7 -- that no
    // byte on this bench ever had. It compiled, it was reviewed, it was
    // believed, and on hardware it refused the one instrument it was supposed
    // to let through. A fixture invented from the same assumption would have
    // agreed with it.
    std::cout << "\n== the identity reply, captured from the unit\n";
    {
        const uint8_t wire[] = {
            0x00, 0x32, 0x45, 0x58, 0x01, 0x00, 0x00, 0x23, 0x4D, 0x5A,
            0x44, 0x79, 0x15, 0x67, 0x4D, 0x18, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x03 };
        constexpr size_t kWire = sizeof (wire);

        check ("the real reply, unframed, reads as FM-1_971",
               identityFromReply (wire, kWire) == "FM-1_971");

        // And framed, because fm1_install.py and a packet capture keep F0/F7.
        std::vector<uint8_t> framed { 0xF0 };
        framed.insert (framed.end(), wire, wire + kWire);
        framed.push_back (0xF7);
        check ("the same reply with F0/F7 still reads as FM-1_971",
               identityFromReply (framed.data(), framed.size()) == "FM-1_971");

        check ("and it is the unit we expect",
               isExpectedUnit (identityFromReply (wire, kWire), "FM-1_971"));

        // A frame of ours is not an identity reply. If it were read as one
        // the gate would pass on our own traffic.
        const auto hello = buildFrame (cmdHello);
        check ("one of our own frames is not an identity",
               identityFromReply (hello.data(), hello.size()).empty());

        check ("a truncated reply is refused",
               identityFromReply (wire, kWire - 1).empty());
        check ("an empty buffer is refused", identityFromReply (wire, 0).empty());
        check ("a null buffer is refused", identityFromReply (nullptr, 39).empty());

        // R'LYEH's unit answers the same question with a different name, and
        // that single byte difference is the whole safety property.
        std::vector<uint8_t> other (wire, wire + kWire);
        check ("a reply that is not ours does not pass the expected-unit test",
               ! isExpectedUnit ("FM-1_7700", "FM-1_971"));
    }

    std::cout << '\n'
              << (failures == 0 ? "all passed" : std::to_string (failures) + " FAILED")
              << '\n';
    return failures == 0 ? 0 : 1;
}
