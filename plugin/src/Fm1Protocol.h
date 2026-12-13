// SPDX-License-Identifier: GPL-3.0-only
//
// The MD-One bridge wire format, as a host speaks it.
//
// The device side is firmware/firmware/src/bridge.c and the proven reference
// host is tools/fm1_bridge.py. Everything here MIRRORS those two; nothing here
// re-derives anything. Where a constant could have been copied from a header
// it is instead taken from the device's own INFO reply, for the reason stated
// at the top of fm1_bridge.py: a mirrored constant is a constant that goes
// stale, and the failure mode is a patch written into the wrong parameters,
// which loads cleanly and simply sounds wrong.
//
// This file is deliberately free of JUCE so that the protocol can be tested
// without a plugin host. See plugin/tests/protocol_selftest.cpp.

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fm1
{

// The non-commercial manufacturer ID, then "M1".
inline constexpr uint8_t kId0 = 0x7Du;
inline constexpr uint8_t kId1 = 0x4Du;
inline constexpr uint8_t kId2 = 0x31u;

enum Cmd : uint8_t
{
    cmdHello      = 0x01,
    cmdDump       = 0x02,
    cmdLoadBegin  = 0x03,
    cmdLoadData   = 0x04,
    cmdLoadEnd    = 0x05,
    cmdSubscribe  = 0x06,
    cmdTelemetry  = 0x07,
    cmdPipe       = 0x08,
    cmdSave       = 0x09,

    // THE PARAMETER ADDRESS, landed in bridge.c on 2026-10-28 while this
    // plugin was being written. Named here so the seam points at the real
    // numbers rather than at a guess; NOT yet spoken by this host, see
    // Fm1ParameterDirectory::buildFromDescriptors.
    cmdDescribe   = 0x0A,   // walk the whole instrument, one block, or one instance
    cmdParamGet   = 0x0B,
    cmdParamSet   = 0x0C,
};

enum Reply : uint8_t
{
    repInfo   = 0x41,
    repData   = 0x42,
    repEnd    = 0x43,
    repAck    = 0x44,
    repChange = 0x45,
    repTele   = 0x46,
    repDesc   = 0x47,   // descriptor records, seq + len + payload, CRC at the end
    repParam  = 0x48,

    // UNSOLICITED, like repChange, and for the same reason: the device is the
    // only one that can see a MIDI program change arrive. It has no library
    // to answer with -- that is here -- so it reports the number and waits.
    // Body is [program, channel]. See BR_R_PC in firmware/src/bridge.c.
    repPc     = 0x49,
};

// WHEN A PUSHED PATCH TAKES EFFECT, as the optional third byte of LOAD_BEGIN.
// Mirrors FM1_CQ_* in dsp/engine/fm1_transport.h.
//
// ITS ABSENCE IS NOT THE SAME AS cqNow. Sending no byte at all is how every
// build before 2026-12-10 speaks, and the device answers it the old way:
// patch_apply, which restores notes and gates and re-strikes every voice.
// That is right for "the user pressed Send" and wrong for a program change
// landing mid-performance. Sending a byte -- ANY of these, cqNow included --
// declares "this is a live patch change", and the device applies it without
// touching the keyboard. So a program change pushes cqNow rather than
// pushing nothing, and the difference is audible.
enum CommitQuantize : uint8_t
{
    cqNow   = 0,
    cqBeat  = 1,
    cqBar   = 2,        // the default, and what the rig asked for
    cq2Bar  = 3,
    cq4Bar  = 4,
};

// INFO byte 8, appended the way every telemetry rev is. A device without it
// sends an 8-byte INFO and this host must not assume a 10-byte one.
inline constexpr uint8_t kFeatParam = 0x01u;    // DESCRIBE / PARAM_GET / PARAM_SET
inline constexpr uint8_t kFeatEnum  = 0x02u;    // ... and BR_D_ESET label sets
inline constexpr uint8_t kFeatUnit  = 0x04u;    // ... and BR_D_VSET value sets

// br_telemetry's one flag: zero the peaks AFTER sampling them.
inline constexpr uint8_t kTeleClear = 0x01u;

// BR_CHUNK. 112 raw bytes become 128 on the wire after packing.
inline constexpr int kChunk = 112;

// 8-to-7, LSB first -- ota_pack7 in firmware/firmware/src/ota.c.
std::vector<uint8_t> pack7 (const uint8_t* data, size_t n);
std::vector<uint8_t> unpack7 (const uint8_t* data, size_t n);

// poly 0x1021, init 0 -- ota_crc16, so both ends check the same way.
uint16_t crc16 (const uint8_t* data, size_t n);

// A frame's INNER bytes: 7D 4D 31 <cmd> pack7(body). F0 and F7 are added and
// stripped by the MIDI layer, which is what juce::MidiMessage already does.
std::vector<uint8_t> buildFrame (uint8_t cmd, const uint8_t* body, size_t n);
inline std::vector<uint8_t> buildFrame (uint8_t cmd) { return buildFrame (cmd, nullptr, 0); }

// True only when the bytes carry our ID. Anything else is somebody else's
// mail -- the M-UPGRADE updater shares this port -- and is left alone.
bool parseFrame (const uint8_t* sysex, size_t n, uint8_t& cmd, std::vector<uint8_t>& body);

// THE UNIT'S OWN NAME FOR ITSELF -- "FM-1_971" -- out of the Felucca identity
// reply. NOT one of our frames: it carries the vendor's 00 32 45 and unpacks
// to 34 bytes headed 00 59 11, which is why parseFrame cannot see it and why
// this lives beside parseFrame rather than inside it.
//
// IT TAKES THE BYTES EITHER WAY, framed or not, and that is the whole reason
// it exists here. This parse first shipped inside Fm1Bridge.cpp demanding
// F0 ... F7, while every byte reaching it came from juce::MidiMessage with
// the framing already stripped -- so it could not match, the gate it guarded
// rejected the correct instrument, and nothing in the build could tell,
// because a static function in a JUCE translation unit is a function no test
// can reach. Here the gate reaches it with no device and no plugin host.
//
// Empty string means "that was not an identity reply".
std::string identityFromReply (const uint8_t* sysex, size_t n);

// What the device says about itself. NO FIELD HERE IS EVER ASSUMED: the patch
// layout, its size and the parameter counts all come from this reply.
struct DeviceInfo
{
    bool valid   = false;
    int  proto   = 0;
    int  magic   = 0;
    int  voices  = 0;
    int  params  = 0;   // per voice
    int  globals = 0;
    int  bytes   = 0;   // sizeof(patch_t)

    // Appended INFO bytes. Absent on a device older than the parameter
    // address, which is why they are flagged rather than defaulted.
    bool hasFeatures = false;
    int  features    = 0;   // kFeatParam | kFeatEnum, ...
    int  blocks      = 0;   // how many parameter blocks DESCRIBE will walk

    // A DIGEST OF EVERYTHING A HOST COULD CACHE -- every field record, block
    // record, triple, range, kind, flag, offset, name, label set and member
    // name. The firmware computes it by running the real emitters with the
    // frame buffer swapped for a CRC, so there is no second declaration to
    // forget to bump. 0 on a firmware that does not send one.
    int  descriptorRevision = 0;

    // WHICH UNIT THIS IS, as opposed to which BUILD it is running.
    //
    // Everything above describes the firmware image, and two FM-1s flashed
    // from one build answer all of it identically -- including the identity
    // string checked before anything is written, which says a unit is an
    // MD-One and cannot say WHICH MD-One. These 16 bytes are the flash
    // part's factory UID: they name the box, not the software, and they
    // survive a reflash.
    //
    // ABSENT ON ANY FIRMWARE BEFORE 2026-12-13, and absent on a flash part
    // that does not implement the 0x4B read -- such a part answers all 0xFF
    // or all 0x00 and reports no error, so the firmware sends zeros and the
    // flag stays false rather than letting every unit share one "identity".
    // Flagged rather than defaulted, for the same reason hasFeatures is.
    bool hasUid = false;
    uint8_t uid[16] = {};

    bool speaksParameterAddress() const
    {
        return hasFeatures && (features & kFeatParam) != 0 && blocks > 0;
    }
    bool sendsEnumLabels() const
    {
        return hasFeatures && (features & kFeatEnum) != 0;
    }
    // Whether the instrument can say what its knob positions MEAN. Nothing
    // requires this: a host that asks and is told no shows the raw 0..127,
    // which is what every firmware before this one does.
    bool sendsValueSets() const
    {
        return hasFeatures && (features & kFeatUnit) != 0;
    }

    // patch_t in firmware/firmware/src/drone.c:
    //   magic, note[nv], on[nv], p[nv][np], g[ng], fine[nv][np]
    int offsetNote() const { return 1; }
    int offsetGate() const { return 1 + voices; }
    int offsetParam() const { return 1 + 2 * voices; }
    int offsetGlobal() const { return offsetParam() + voices * params; }
    int offsetFine() const { return offsetGlobal() + globals; }
    int derivedSize() const { return offsetFine() + voices * params; }

    // The whole point of the check: the firmware's own sizeof must agree with
    // the layout this host derives from the same reply. If they disagree the
    // struct grew a field this host does not know about, and every offset
    // after it is wrong.
    bool layoutAgrees() const { return valid && bytes > 0 && derivedSize() == bytes; }
};

DeviceInfo parseInfo (const std::vector<uint8_t>& body);

// br_ack's codes, verbatim from bridge.c.
const char* ackText (uint8_t code);

// One run of changed patch bytes, as br_scan packs them.
struct Delta
{
    int offset = 0;
    std::vector<uint8_t> data;
};

std::vector<Delta> parseChange (const std::vector<uint8_t>& body);

} // namespace fm1
