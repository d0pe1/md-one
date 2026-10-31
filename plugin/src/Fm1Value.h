// SPDX-License-Identifier: GPL-3.0-only
//
// WHAT A KNOB POSITION ACTUALLY IS, in the unit the player thinks in.
//
// Every control on this instrument is a uint8. Position 74 on F1 CUT is a
// filter corner; position 40 on DECAY is a time; position 62 on DETUNE is a
// pitch offset. Until this existed the plugin showed the uint8 and the player
// had to know the rest.
//
// THE NUMBERS ARE NOT COMPUTED HERE AND MUST NEVER BE. The knob-to-Hz map is
// `fm1_lfo_inc[]`, the crush rates `fm1_crush_hz`, the delay times
// `fm1_fx_delay_q8`, the reverb decay `fm1_rv_rt60_cs()` -- all in dsp/, which
// this plugin does not link and must not mirror. A mirrored table is a table
// that goes stale, and a stale Hz is worse than no Hz because it is believed.
// So the DEVICE sends the value of each of its knob positions, as a scaled
// integer in a canonical unit, and everything in this file is presentation
// arithmetic over numbers the instrument supplied: choosing kHz over Hz,
// choosing how many decimals fit a 68-pixel box, and reading a typed "1.2 kHz"
// back to the nearest position. No table, no curve, no guess.
//
// --- THE RECORD -------------------------------------------------------------
//
// BR_D_VSET, tag 0x05, beside BR_D_ESET's 0x04 and shaped the same way: a set
// arrives in as many records as it takes and is reassembled BY INDEX, so
// arrival order does not matter and a 128-position set does not have to fit
// one frame. Mirrors br_desc_vset in firmware/firmware/src/bridge.c.
//
//     [0]  set id      1..255; 0 is "no set"
//     [1]  flags       BR_VF_DYNAMIC 0x01 -- a SNAPSHOT of the loaded ROOM or
//                      TYPE, re-read exactly as a dynamic label set is
//                      BR_VF_INTERP  0x02 -- the Q8 fine layer interpolates
//                      linearly between entries. Carried, not acted on; see
//                      `interp` below
//     [2]  kind        the K_* byte, restated. IGNORED HERE on purpose: the
//                      K_* table lives in dsp/ and a host that switched on
//                      these numbers would be mirroring it. Everything this
//                      file needs is in the unit, the scale and the values.
//     [3]  dec         implied decimal places: shown = value / 10^dec
//     [4]  fmt         low nibble = bytes per value, 1..4, little-endian;
//                      bit 7 set = the values are two's-complement SIGNED
//     [5]  total       how many positions the set covers (max + 1)
//     [6]  first       the position this record starts at
//     [7]  n           how many values follow
//     [8]  unit        one length byte, then that many characters
//     ...  n * (fmt & 15) value bytes
//
// `flags`, `dec`, `fmt`, `total` and `unit` are properties of the SET and ride
// every one of its records, so a record is readable on its own and a host
// joining the pieces by `first` needs no state between them.
//
// INFO's feature bit for this is kFeatUnit (0x04), appended the way every
// other one is; an older instrument sends no bit, no 05 records, and a CTRL
// record that ends one byte earlier.
//
// WHEN IT WILL NOT READ, IT IS DROPPED AND COUNTED, never half-taken. The
// declared fields must account for EXACTLY the bytes present, the width must
// be 1..4, and `first + n` must fit `total`. A record that fails any of those
// leaves its control reading the raw 0..127 the instrument has always shown
// -- unhelpful, and the only honest alternative to a confident wrong
// frequency, which is the §9 class of lie this whole protocol exists to
// prevent. ParameterDirectory::unreadableValueRecords() is how a host says
// out loud that this happened, because "it shows 0..127" otherwise looks
// identical to an older firmware.

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace fm1
{

// br_desc_vset's flag byte, which is fm1_quant.h's FM1_QF_* passed through
// unchanged. DYNAMIC has the same meaning kEsetDynamic does: a set that
// follows the patch rather than the firmware.
inline constexpr uint8_t kVsetDynamic = 0x01;
inline constexpr uint8_t kVsetInterp  = 0x02;

// br_desc_vset's `fmt` byte.
inline constexpr uint8_t kVsetWidthMask = 0x0F;
inline constexpr uint8_t kVsetSigned    = 0x80;

// One parameter kind's 128 (or however many) real values.
struct ValueSet
{
    // The device's own spelling: fm1_quant.h sends "Hz", "ms", "s", "%",
    // "oct", "bit", "C" or "". Display may promote it along the ladder in
    // Fm1Value.cpp -- Hz to kHz, ms to s, s to ms -- and that is arithmetic
    // on the device's own number, not a new unit.
    std::string unit;

    // Implied decimal places: `values` are the real value times 10^decimals.
    // So K_HZ ships "Hz" with 3, and 1046500 is 1046.500 Hz.
    int decimals = 0;

    // A SNAPSHOT. A reverb's decay in seconds depends on which ROOM is loaded
    // and an FX slot's meaning on the channel's TYPE, so a set carrying either
    // is re-read exactly when the dynamic label sets are.
    bool dynamic = false;

    // The Q8 FINE LAYER interpolates linearly between two entries of this
    // set. CARRIED AND NOT ACTED ON, and the reason is worth stating: the
    // host parameter published for a control is its COARSE uint8 and only
    // that -- the fraction lives in patch_t's fine[] and is not an automation
    // lane -- so there is nothing here whose reading could sit between two
    // entries. The day the fraction becomes a parameter, this flag is what
    // says the interpolation is linear in THIS unit rather than in the knob.
    bool interp = false;

    // The values were declared signed. Kept separate from "does any value
    // happen to be negative", because a signed set whose visible half is all
    // positive is still a set that should read with a sign.
    bool signedValues = false;

    std::vector<int32_t> values;
    std::vector<char>    known;     // parallel: did a record actually fill it?

    bool empty() const { return values.empty(); }
    int  size() const { return static_cast<int> (values.size()); }

    // A position no record covered reads as its raw number, not as zero. A
    // truncated stream must not print "0 Hz".
    bool has (int pos) const
    {
        return pos >= 0 && pos < size() && known[static_cast<size_t> (pos)] != 0;
    }

    // BIPOLAR BECAUSE THE DEVICE SAID SO, not because a K_* byte was looked
    // up here. The kind table lives in dsp/fm1_params.h and mirroring it is
    // the thing this protocol exists to avoid; the record carries the signed
    // bit in its `fmt` and the values carry it in their arithmetic, and
    // either is enough. DETUNE (K_CENTS), AMOUNT (K_BIP), OCTAVE (K_OCT) and
    // the envelope CURVE all answer true and all read with a sign around
    // whatever their own centre turns out to be -- which is wherever the
    // device's own numbers cross zero, and needs no centre to be told to us.
    bool isSigned() const;

    // "1.2 kHz", "540 ms", "-12 ct", "4.2 s". Empty if the position is unknown.
    std::string textFor (int pos) const;

    // "20 Hz .. 12.5 kHz", for a tooltip. Empty if nothing is known.
    std::string rangeText() const;

    // THE WAY BACK. Reads a typed string -- with its unit, in any spelling the
    // ladder knows, or with no unit at all -- and answers the knob position
    // whose real value is nearest.
    //
    //   `near`       a position to prefer when several format identically;
    //                pass the control's current value, which makes the
    //                round trip getText -> getValueForText -> getText exact.
    //   `ok`         false when the text is not a number at all, in which case
    //                the return value is `near` and the caller should leave
    //                the parameter alone.
    //   `clamped`    true when the number was outside what the knob can reach.
    //                The caller does NOT have to do anything about it: the
    //                answer is the nearest reachable position, so the box
    //                re-reads as the value the instrument can actually hold,
    //                which says what happened better than an error could.
    int positionFor (const std::string& text, int near, bool& ok, bool& clamped) const;

    // The nearest position to an already-canonical scaled value.
    int nearest (int64_t scaled, bool& clamped) const;

    // The lowest position any record filled, or -1. A set that arrived whole
    // answers 0; one still missing its first record does not pretend to.
    int firstKnown() const;
};

// --- the two halves, exposed so they can be tested without a ValueSet -------

// A scaled integer, its implied decimals and the device's unit, rendered for a
// value box. `plus` puts a leading + on positives, which is what makes a
// bipolar control read as one.
std::string formatScaled (int64_t scaled, int decimals, const std::string& unit,
                          bool plus);

// The inverse, as far as a string can be inverted: parses "1.2 kHz" into the
// set's own canonical scaled integer. Returns false if `text` carries no
// number, or a unit that cannot be reconciled with `unit`.
bool parseScaled (const std::string& text, int decimals, const std::string& unit,
                  int64_t& scaled);

} // namespace fm1
