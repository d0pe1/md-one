// SPDX-License-Identifier: GPL-3.0-only
//
// WHICH OF SEVERAL INSTRUMENTS IS THIS SESSION'S, decided in one place.
//
// This bench has two FM-1s belonging to two different projects. Keeping
// MD-One's patches away from R'LYEH's instrument is done elsewhere, by the
// identity check in the handshake, and it is absolute: a unit that is not an
// MD-One never reaches this file.
//
// What is left here is the gentler question -- with more than one MD-One
// answering, which one did this session mean? Getting that wrong sends a
// patch to the wrong instrument of the right kind, which is annoying rather
// than destructive, and it is still worth getting right.
//
// NO JUCE ON PURPOSE. std::string and std::vector only, so the whole thing
// can be compiled with a bare g++ and run in the gate without a device, a
// DAW or a plugin host. The decisions here are exactly the ones that are
// painful to test any other way: two units with the same identity, a saved
// unit that is not plugged in, a flash part that lies about its UID.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fm1
{

// ONE MD-ONE THAT ANSWERED. Only verified MD-Ones get this far.
struct UnitSeen
{
    // THE FLASH PART'S FACTORY UNIQUE ID, hex, or empty.
    //
    // This is the only per-unit value on the instrument. The identity string
    // below is baked into the firmware IMAGE, so two units flashed from one
    // build report the same thing; the UID comes from the flash part and
    // names the BOX, surviving a reflash (docs/MEASUREMENTS.md).
    //
    // EMPTY ON TODAY'S FIRMWARE. The UID is read at boot and used for the USB
    // serial, but it is not yet in the SysEx identity reply, so the plugin
    // cannot see it. Everything here treats empty as "no UID" and falls back,
    // which is also what it must do for a part that does not implement the
    // 0x4B read.
    std::string uid;

    std::string identity;   // "FM-1_971" -- already verified by the caller
    std::string portBase;   // "MD-One FM-1", host index stripped
};

// WHAT THE .als REMEMBERS. Both fields may be empty: that is a session that
// has never been told which unit it meant.
struct UnitChoice
{
    std::string uid;        // preferred, when the firmware reports one
    std::string portBase;   // the fallback, and all today's firmware allows

    bool isEmpty() const { return uid.empty() && portBase.empty(); }
};

enum class Pick
{
    none,           // nothing is plugged in
    bind,           // index names the unit to use
    savedMissing,   // this session has a unit and that unit is not here
    ambiguous       // more than one, and nothing here can choose between them
};

struct PickResult
{
    Pick        kind  = Pick::none;
    int         index = -1;     // valid only when kind == bind
    std::string why;            // a sentence for a person, always set

    // True when the UIDs on offer could not be trusted and names were used
    // instead. The caller shows this as a warning: it means the instrument
    // is identifying itself badly, which is worth knowing before it matters.
    bool uidUntrustworthy = false;
};

// A UID THAT IS NOT AN IDENTITY.
//
// A flash part that does not implement the 0x4B read answers all 0xFF or all
// 0x00 and says nothing about having failed, and cloned parts have been known
// to return one constant for every chip. So a UID is believed only if it has
// some variety in it. Empty is degenerate too, which is what today's firmware
// reports by saying nothing.
bool uidIsDegenerate (const std::string& uid);

// IS THIS ONE OF OURS AT ALL? The absolute check, applied in the handshake
// before a byte is written, and the one that keeps MD-One's patches away
// from another project's instrument.
//
// Compared case-insensitively and trimmed, because the identity arrives as a
// fixed-width NUL-padded field and a stray space is not a different unit. It
// is NOT a prefix match: "FM-1_9710" is not "FM-1_971", and a rule that let
// it through would be a rule that lets through whatever comes next.
bool isExpectedUnit (const std::string& identity, const std::string& expected);

// THE STRING WINDOWS ALREADY SHOWS, from the 16 raw UID bytes the instrument
// now sends in its INFO reply.
//
// The USB serial is NOT the raw UID: the firmware folds it to twelve bytes,
// XORing the first four with the last four, and renders those as 24 uppercase
// hex characters (firmware/firmware/src/usb.c, usb_serial_set). This repeats
// that fold deliberately, so that the identity the plugin shows is the same
// string a person reads in Device Manager and the same one that appears in a
// PnP instance path. An ID nobody can check by eye against the machine is an
// ID nobody will trust at the moment it matters.
//
// IF usb.c's FOLD EVER CHANGES, THIS MUST CHANGE WITH IT. The selftest pins
// the mapping with a worked vector so the two cannot drift in silence.
//
// Returns empty for a UID that is all one byte -- the answer a flash part
// gives when it does not implement the 0x4B read, and what the firmware sends
// when it has nothing to report.
std::string usbSerialFromUid (const uint8_t* uid);

// THE DECISION. Never picks silently between two units it cannot tell apart:
// that is what Pick::ambiguous is for, and the caller asks a person.
PickResult pickUnit (const std::vector<UnitSeen>& seen, const UnitChoice& saved);

} // namespace fm1
