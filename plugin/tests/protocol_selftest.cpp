// SPDX-License-Identifier: GPL-3.0-only
//
// The host side, exercised against the protocol with no device present.
//
// This is the C++ twin of fm1_bridge.py's `bench --selftest`: a telemetry
// frame is BUILT the way br_telemetry builds it, pushed through the same
// pack7 the wire uses and the same unpack7 the receive path uses, then parsed.
// THE NUMBERS ARE INVENTED and are the same invented numbers the Python uses,
// so a disagreement between the two decoders shows up here rather than as two
// hosts quietly reporting different percentages for the same instrument.
//
// It proves the offsets, the packing and the arithmetic agree end to end. It
// proves nothing whatsoever about the instrument.

#include "../src/Fm1Bank.h"
#include "../src/Fm1Layout.h"
#include "../src/Fm1Loop.h"
#include "../src/Fm1ParameterDirectory.h"
#include "../src/Fm1Protocol.h"
#include "../src/Fm1Telemetry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

static int failures = 0;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (! (cond)) {                                                        \
            std::printf ("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);     \
            ++failures;                                                        \
        }                                                                      \
    } while (0)

static void w (std::vector<uint8_t>& b, uint64_t v, int n)
{
    for (int i = 0; i < n; ++i)
        b.push_back (static_cast<uint8_t> ((v >> (8 * i)) & 0xFFu));
}

static void testPackRoundTrip()
{
    std::vector<uint8_t> src;
    for (int i = 0; i < 687; ++i)
        src.push_back (static_cast<uint8_t> ((i * 37 + 11) & 0xFF));
    const auto packed = fm1::pack7 (src.data(), src.size());
    for (auto byte : packed)
        CHECK ((byte & 0x80u) == 0);        // nothing with the top bit set on a SysEx wire
    const auto back = fm1::unpack7 (packed.data(), packed.size());
    CHECK (back.size() >= src.size());
    CHECK (std::memcmp (back.data(), src.data(), src.size()) == 0);
}

static void testCrcMatchesFirmware()
{
    // ota_crc16, poly 0x1021 init 0. "123456789" under this definition is
    // 0x31C3, the standard XMODEM check value -- which is what ota_crc16 is.
    const char* s = "123456789";
    CHECK (fm1::crc16 (reinterpret_cast<const uint8_t*> (s), 9) == 0x31C3);
    CHECK (fm1::crc16 (nullptr, 0) == 0);
}

static void testFrameRoundTrip()
{
    const uint8_t body[4] = { 0x01, 0x02, 0xFF, 0x80 };
    const auto frame = fm1::buildFrame (fm1::cmdLoadData, body, 4);
    CHECK (frame[0] == 0x7D && frame[1] == 0x4D && frame[2] == 0x31);
    CHECK (frame[3] == fm1::cmdLoadData);

    uint8_t cmd = 0;
    std::vector<uint8_t> out;
    CHECK (fm1::parseFrame (frame.data(), frame.size(), cmd, out));
    CHECK (cmd == fm1::cmdLoadData);
    CHECK (out.size() >= 4 && std::memcmp (out.data(), body, 4) == 0);

    // Somebody else's mail. The M-UPGRADE dialect never carries 7D 4D 31 and
    // must be left where it is.
    const uint8_t foreign[6] = { 0x00, 0x59, 0x01, 0x02, 0x03, 0x04 };
    CHECK (! fm1::parseFrame (foreign, 6, cmd, out));
}

static void testInfoLayout()
{
    // The real instrument's reply, read from the device on 2026-10-28:
    // proto 1, magic 0xE7, 3 voices, 62 params, 308 globals, 687 bytes.
    std::vector<uint8_t> body { 1, 0xE7, 3, 62, 308 & 0xFF, 308 >> 8, 687 & 0xFF, 687 >> 8 };
    const auto nfo = fm1::parseInfo (body);
    CHECK (nfo.valid);
    CHECK (nfo.voices == 3 && nfo.params == 62 && nfo.globals == 308 && nfo.bytes == 687);
    // 1 + 3 + 3 + 186 + 308 + 186 = 687. The derived layout must agree with
    // the firmware's own sizeof or every offset past the disagreement is wrong.
    CHECK (nfo.derivedSize() == 687);
    CHECK (nfo.layoutAgrees());
    CHECK (nfo.offsetNote() == 1 && nfo.offsetGate() == 4);
    CHECK (nfo.offsetParam() == 7 && nfo.offsetGlobal() == 193 && nfo.offsetFine() == 501);

    // An 8-byte INFO is a device from BEFORE the parameter address, and must
    // not be made to look like one that has it.
    CHECK (! nfo.hasFeatures);
    CHECK (! nfo.speaksParameterAddress());

    // The 10-byte INFO this firmware sends since 2026-10-28: a feature byte
    // and a block count, APPENDED. Everything before it still reads the same.
    std::vector<uint8_t> longer = body;
    longer.push_back (0x01);      // BR_FEAT_PARAM
    longer.push_back (10);        // FM1_NBLOCK
    const auto nfo2 = fm1::parseInfo (longer);
    CHECK (nfo2.bytes == 687 && nfo2.voices == 3);       // unchanged by the append
    CHECK (nfo2.hasFeatures && nfo2.features == fm1::kFeatParam && nfo2.blocks == 10);
    CHECK (nfo2.speaksParameterAddress());

    // A firmware that grew patch_t without telling this host: refused.
    auto grown = nfo;
    grown.bytes = 700;
    CHECK (! grown.layoutAgrees());

    CHECK (std::string (fm1::ackText (6)) == "the triple names no parameter");
}

static fm1::DeviceInfo realInfo()
{
    // The instrument's own reply: proto 1, magic 0xE7, 3 voices, 62 params,
    // 308 globals, 687 bytes, feature bit set, 10 blocks.
    std::vector<uint8_t> b { 1, 0xE7, 3, 62, 308 & 0xFF, 308 >> 8,
                             687 & 0xFF, 687 >> 8, 0x01, 10 };
    return fm1::parseInfo (b);
}

static void testFallbackDirectory()
{
    fm1::ParameterDirectory d;
    CHECK (d.buildFromInfo (realInfo()));
    CHECK (d.isBuilt());
    // The fallback is NOT authoritative, and an automation layer must publish
    // nothing while that is false: the names are positions, not addresses.
    CHECK (! d.isAuthoritative());
    // Only the bytes a triple would have named -- never the magic, the notes
    // or the gates, which no PARAM_SET can reach.
    CHECK (d.size() == 494);
    CHECK (d.describeOffset (7) == "V1 P00");
    CHECK (d.describeOffset (193) == "G000");
    CHECK (d.describeOffset (500) == "G307");
    CHECK (d.describeOffset (9999) == "offset 9999");
}

// --- the id, and the proof --------------------------------------------------

static void testParamIds()
{
    // The spelling, spelled out: six nibbles of the 24-bit address as 'A'..'P'.
    CHECK (fm1::paramStringId ({ 0, 0, 0 }) == "pAAAAAA");
    CHECK (fm1::paramStringId ({ 5, 0, 9 }) == "pAFAAAJ");       // 0x050009
    CHECK (fm1::paramStringId ({ 255, 255, 255 }) == "pPPPPPP");

    fm1::Address back {};
    CHECK (fm1::parseParamStringId ("pAFAAAJ", back));
    CHECK (back.block == 5 && back.instance == 0 && back.control == 9);
    CHECK (! fm1::parseParamStringId ("pAFAAAQ", back));         // 'Q' is not a nibble
    CHECK (! fm1::parseParamStringId ("nope", back));

    // The replica of juce::String::hashCode(), checked against a value the
    // JUCE-linked tests assert equality with.
    // juce::String::hashCode() is h = h * 31 + codepoint, 32-bit wraparound.
    CHECK (fm1::juceStringHash ("") == 0);
    CHECK (fm1::juceStringHash ("a") == 97u);
    CHECK (fm1::juceStringHash ("ab") == 97u * 31u + 98u);

    // THE PROOF, and it is exhaustive rather than statistical.
    //
    // The arithmetic argument is in Fm1ParameterDirectory.h: fixed length, a
    // base-31 positional numeral with digits 0..15, and a total below 2^29 so
    // neither the 32-bit wrap nor the 31-bit mask can fold two together. This
    // is the same claim checked the brute way -- every one of the 16777216
    // addresses a (block, instance, control) triple can take is generated,
    // hashed the way JUCE will hash it, and the results checked for a
    // duplicate. Zero means two parameters can never share a lane: not for
    // this firmware, for ANY firmware that keeps the address three bytes
    // wide.
    std::vector<uint32_t> ids;
    ids.reserve (1u << 24);
    for (uint32_t v = 0; v < (1u << 24); ++v)
        ids.push_back (fm1::vst3ParamId (fm1::Address::fromInt (v)));
    std::sort (ids.begin(), ids.end());
    size_t dupes = 0;
    for (size_t i = 1; i < ids.size(); ++i)
        if (ids[i] == ids[i - 1])
            ++dupes;
    std::printf ("  %zu addresses hashed to %zu VST3 ParamIDs, %zu collisions\n",
                 ids.size(), ids.size() - dupes, dupes);
    CHECK (dupes == 0);

    // AND THE ONE PARAMETER THAT IS NOT AN ADDRESS.
    //
    // The PROGRAM fader selects a bank slot, so nothing on the device answers
    // to it and it has no triple -- it is published under the literal id
    // "program", which parseParamStringId rejects as malformed. But the
    // argument above proves the address space is injective WITHIN ITSELF; it
    // says nothing about a string from outside landing on one of its values.
    //
    // PluginProcessor.cpp refuses to publish anything at all if it does, which
    // is the right failure but a drastic one to discover with an instrument
    // plugged in. The list is already built and already sorted, so proving it
    // here instead costs one lookup -- and proves it for every firmware, not
    // just the one on the bench, because the set swept is every address three
    // bytes can hold.
    const uint32_t progId = fm1::juceStringHash ("program") & 0x7FFFFFFFu;
    const bool progClashes = std::binary_search (ids.begin(), ids.end(), progId);
    std::printf ("  the PROGRAM fader hashes to %u, which is %s any address\n",
                 progId, progClashes ? "TAKEN BY" : "not");
    CHECK (! progClashes);
}

// --- the descriptor stream --------------------------------------------------

static void put (std::vector<uint8_t>& s, uint8_t tag, std::vector<uint8_t> payload,
                 const char* name)
{
    const size_t n = std::strlen (name);
    payload.push_back (static_cast<uint8_t> (n));
    payload.insert (payload.end(), name, name + n);
    s.push_back (tag);
    s.push_back (static_cast<uint8_t> (payload.size()));
    s.insert (s.end(), payload.begin(), payload.end());
}

static void field (std::vector<uint8_t>& s, int off, int len, const char* name)
{
    put (s, 0x03, { (uint8_t) (off & 0xFF), (uint8_t) (off >> 8),
                    (uint8_t) (len & 0xFF), (uint8_t) (len >> 8) }, name);
}

static void blockRec (std::vector<uint8_t>& s, int id, int flags, int per,
                      int ninst, int nctl, const char* name)
{
    put (s, 0x01, { (uint8_t) id, (uint8_t) flags, (uint8_t) per,
                    (uint8_t) ninst, (uint8_t) nctl }, name);
}

static void ctrl (std::vector<uint8_t>& s, int blk, int inst, int c, int mx, int dv,
                  int kind, int flags, int off, const char* name)
{
    put (s, 0x02, { (uint8_t) blk, (uint8_t) inst, (uint8_t) c, (uint8_t) mx,
                    (uint8_t) dv, (uint8_t) kind, (uint8_t) flags,
                    (uint8_t) (off & 0xFF), (uint8_t) (off >> 8) }, name);
}

// The six FIELD records the device leads every reply with, exactly as
// `fm1_bridge.py describe` prints them.
static void layout (std::vector<uint8_t>& s)
{
    field (s, 0, 1, "magic");
    field (s, 1, 3, "note");
    field (s, 4, 3, "on");
    field (s, 7, 186, "p");
    field (s, 193, 308, "g");
    field (s, 501, 186, "fine");
}

static void testDescriptorStream()
{
    std::vector<uint8_t> s;
    layout (s);
    blockRec (s, 0, 0x01, 1, 3, 2, "VOICE");            // voice-major
    ctrl (s, 0, 0, 0, 47, 0, 3, 0, 7, "SHAPE");
    ctrl (s, 0, 0, 1, 127, 64, 0, 0, 8, "TIMBRE");
    ctrl (s, 0, 1, 0, 47, 0, 3, 0, 69, "SHAPE");        // voice 1: 7 + 62
    ctrl (s, 0, 1, 1, 127, 64, 0, 0, 70, "TIMBRE");
    blockRec (s, 5, 0, 0, 4, 3, "FX");
    ctrl (s, 5, 0, 0, 9, 0, 12, 0, 193, "TYPE");        // not dynamic
    ctrl (s, 5, 0, 9, 127, 127, 4, 0x01, 202, "MIX");   // dynamic
    ctrl (s, 5, 0, 14, 127, 64, 0, 0x03, 207, "----");  // dynamic + inert

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));
    CHECK (d.isBuilt() && d.isAuthoritative());
    CHECK (d.size() == 7);          // four voice controls, three FX
    CHECK (d.automatableCount() == 7);

    // The image's own shape, as the device measured it off patch_t -- the only
    // declaration of the field ORDER anywhere, and the thing that used to be
    // hardcoded in every host.
    CHECK (d.fields().size() == 6);
    CHECK (d.field ("p") != nullptr && d.field ("p")->offset == 7);
    CHECK (d.field ("fine") != nullptr && d.field ("fine")->offset == 501);

    CHECK (d.blocks().size() == 2);
    CHECK (d.block (0) != nullptr && d.block (0)->name == "VOICE");
    CHECK (d.block (0)->flags == fm1::kBlockVoice);
    CHECK (d.block (0)->hasDynamicControls == false);
    CHECK (d.block (5) != nullptr && d.block (5)->hasDynamicControls == true);

    const int i = d.indexForAddress ({ 0, 0, 1 });
    CHECK (i >= 0);
    const auto& e = d[i];
    CHECK (e.name == "TIMBRE" && e.maxValue == 127 && e.defValue == 64);
    CHECK (e.patchOffset == 8);
    // THE Q8 RULE, stated by the firmware rather than guessed:
    // fine_off = fine.off + (ctrl.off - p.off) = 501 + (8 - 7) = 502.
    CHECK (e.fineOffset == 502);
    CHECK (e.numSteps() == 128);
    // The VOICE block is voice-major with per == 1, so instance 0 is voice 1
    // and the device's own label needs no instance prefix added to it.
    CHECK (e.voice == 0 && e.sub == 0);
    CHECK (e.displayName() == "V1 TIMBRE");
    CHECK (d[d.indexForAddress ({ 0, 1, 1 })].voice == 1);
    CHECK (d[d.indexForAddress ({ 0, 1, 1 })].displayName() == "V2 TIMBRE");

    // A global has no fraction and must not be given one.
    const int g = d.indexForAddress ({ 5, 0, 0 });
    CHECK (g >= 0 && d[g].patchOffset == 193 && d[g].fineOffset == -1);
    // "TYPE" does not begin with the block name, so the channel is prefixed.
    CHECK (d[g].voice == -1 && d[g].sub == 0);
    CHECK (d[g].displayName() == "FX1 TYPE");

    // An inert slot is still a stable address. It is named honestly, not
    // hidden: dropping it would make the published set depend on device state.
    const int inert = d.indexForAddress ({ 5, 0, 14 });
    CHECK (inert >= 0 && d[inert].isInert() && d[inert].isDynamic());
    // A DYNAMIC slot keeps its slot number, because that label is the one
    // thing a TYPE change moves and Ableton Live will not re-read it.
    CHECK (d[inert].displayName() == "FX1 S14 (unused)");
    CHECK (d[d.indexForAddress ({ 5, 0, 9 })].displayName() == "FX1 S09 MIX");
    // No labels from any firmware yet, so an enumeration reads as its number.
    CHECK (! d[g].hasLabels());
    CHECK (d[g].labelFor (3) == "3");

    // A CHANGE byte -> a named control, coarse and fine told apart.
    bool fine = true;
    CHECK (d.indexForOffset (8, &fine) == i && ! fine);
    CHECK (d.indexForOffset (502, &fine) == i && fine);
    CHECK (d.describeOffset (8) == "V1 TIMBRE");
    CHECK (d.describeOffset (502) == "V1 TIMBRE (fine)");
    // Bytes no triple names are named by the FIELD records instead.
    CHECK (d.describeOffset (0) == "magic");
    CHECK (d.describeOffset (2) == "note[1]");
    CHECK (d.describeOffset (5) == "on[1]");

    // A truncated record is a truncated stream, not a short directory.
    std::vector<uint8_t> cut (s.begin(), s.end() - 3);
    fm1::ParameterDirectory bad;
    CHECK (! bad.buildFromDescriptors (realInfo(), cut));
    CHECK (! bad.isBuilt());

    // A tag from a newer instrument is skipped by its own length and the rest
    // still parses -- the append-only rule the telemetry frame follows.
    std::vector<uint8_t> newer = s;
    newer.push_back (0x7F);
    newer.push_back (3);
    newer.insert (newer.end(), { 1, 2, 3 });
    fm1::ParameterDirectory fwd;
    CHECK (fwd.buildFromDescriptors (realInfo(), newer));
    CHECK (fwd.size() == 7);
}

static void testDynamicMerge()
{
    std::vector<uint8_t> s;
    layout (s);
    blockRec (s, 5, 0, 0, 4, 3, "FX");
    ctrl (s, 5, 0, 0, 9, 0, 12, 0, 193, "TYPE");
    ctrl (s, 5, 0, 9, 127, 127, 4, 0x01, 202, "MIX");
    ctrl (s, 5, 0, 11, 127, 64, 32, 0x01, 204, "DECAY");

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));
    const int slot = d.indexForAddress ({ 5, 0, 11 });
    CHECK (slot >= 0 && d[slot].name == "DECAY");

    // The channel's TYPE moved from a reverb to a delay: slot 11 is FEEDBK
    // now, same address, same byte, same range. A narrow DESCRIBE answers with
    // just this block.
    std::vector<uint8_t> re;
    blockRec (re, 5, 0, 0, 4, 3, "FX");
    ctrl (re, 5, 0, 0, 9, 0, 12, 0, 193, "TYPE");
    ctrl (re, 5, 0, 9, 127, 127, 4, 0x01, 202, "MIX");
    ctrl (re, 5, 0, 11, 127, 64, 0, 0x01, 204, "FEEDBK");

    bool rejected = true;
    const int renamed = d.mergeDescriptors (re, rejected);
    CHECK (! rejected);
    CHECK (renamed == 1);                       // only the one label moved
    CHECK (d[slot].name == "FEEDBK");
    CHECK (d[slot].patchOffset == 204);         // the address did NOT move
    CHECK (d.indexForAddress ({ 5, 0, 11 }) == slot);

    // A re-walk that claims a control has moved to another byte is REFUSED,
    // not applied. Merging it would leave the directory quietly disagreeing
    // with the instrument about where a parameter lives, behind a new name.
    std::vector<uint8_t> moved;
    ctrl (moved, 5, 0, 11, 127, 64, 0, 0x01, 999, "FEEDBK");
    bool rej2 = false;
    d.mergeDescriptors (moved, rej2);
    CHECK (rej2);
    CHECK (d[slot].patchOffset == 204);

    // ... and so is one that changes a range, because a host has already
    // published that many steps.
    std::vector<uint8_t> widened;
    ctrl (widened, 5, 0, 11, 255, 64, 0, 0x01, 204, "FEEDBK");
    bool rej3 = false;
    d.mergeDescriptors (widened, rej3);
    CHECK (rej3);
    CHECK (d[slot].maxValue == 127);
}

// --- the label sets ---------------------------------------------------------

// br_desc_eset: set id, flags, total, first, n, then n length-prefixed names.
static void eset (std::vector<uint8_t>& s, int id, int flags, int total, int first,
                  std::vector<const char*> names)
{
    std::vector<uint8_t> p { (uint8_t) id, (uint8_t) flags, (uint8_t) total,
                             (uint8_t) first, (uint8_t) names.size() };
    for (const char* n : names)
    {
        const size_t k = std::strlen (n);
        p.push_back ((uint8_t) k);
        p.insert (p.end(), n, n + k);
    }
    s.push_back (0x04);
    s.push_back ((uint8_t) p.size());
    s.insert (s.end(), p.begin(), p.end());
}

// A CTRL record with the label-set id appended AFTER the name, which is where
// the firmware puts it and the case the name's length prefix exists for.
static void ctrlWithSet (std::vector<uint8_t>& s, int blk, int inst, int c, int mx,
                         int dv, int kind, int flags, int off, const char* name,
                         int setId)
{
    std::vector<uint8_t> p { (uint8_t) blk, (uint8_t) inst, (uint8_t) c, (uint8_t) mx,
                             (uint8_t) dv, (uint8_t) kind, (uint8_t) flags,
                             (uint8_t) (off & 0xFF), (uint8_t) (off >> 8) };
    const size_t k = std::strlen (name);
    p.push_back ((uint8_t) k);
    p.insert (p.end(), name, name + k);
    p.push_back ((uint8_t) setId);
    s.push_back (0x02);
    s.push_back ((uint8_t) p.size());
    s.insert (s.end(), p.begin(), p.end());
}

/* --- REAL UNITS, FROM THE DEVICE'S OWN NUMBERS ---------------------------
 *
 * The instrument sends each kind's 128 positions as a scaled integer plus a
 * unit and a decimal count, so the host does arithmetic on a number it was
 * given and never a conversion it invented. These assertions are the part
 * that is pure function: does a scaled integer render as the right string,
 * and does that string parse back to the same integer.
 *
 * They matter because the alternative to getting this right is not an ugly
 * reading, it is a CONFIDENT WRONG ONE -- and a wrong Hz looks exactly like
 * a right Hz. The plugin links none of dsp/'s conversion tables and must
 * not; every number below arrives over the wire.
 */

/* --- THE BIDIRECTIONAL LOOP ----------------------------------------------
 *
 * Lifted from artifacts/loop_sim_test.cpp, which proved the fix but lived in
 * a gitignored tree no build ran -- so the worst bug of the session had no
 * permanent guard.
 *
 * It models the loop (the per-parameter state, the pump, the device's 25 ms
 * change scan, the inbox drain) and a LIVE-SHAPED HOST whose performEdit
 * moves the base, which is what makes a modulation lane ratchet. It calls
 * the REAL predicates out of Fm1Loop.h rather than restating them, so the
 * test cannot pass by agreeing with a copy of the rule.
 *
 * Unguarded, the base walked 40 -> 126 and railed inside two seconds.
 */
namespace loopsim
{

constexpr int kMax        = 127;    // the control's max, as the descriptor gave it
constexpr int kScanMs     = 25;     // the instrument's change scan (bridge.c)
constexpr int kWireMs     = 5;      // a CHANGE's flight time
constexpr int kPumpMs     = 5;      // a bridge cycle
constexpr int kAutoMs     = 10;     // how often the host re-applies modulation
constexpr int kDrainMs    = 40;     // how often the message thread drains the inbox

// The clock starts here rather than at zero. `pluginWroteAt == 0` means "the
// plugin has never written this control", the same sentinel deviceMoved uses,
// and starting at t = 0 would make the first millisecond of every run look
// like that. juce::Time::getMillisecondCounter() is the system uptime, so in
// the plugin it is never 0 either.
constexpr uint32_t kT0 = 1000;

struct Sim
{
    bool withFix = true;

    // --- the instrument ----------------------------------------------------
    int knob         = 0;           // where the user's hand has the panel control
    int instrument   = 0;           // the byte the device holds
    int lastReported = 0;           // what its change scan last announced
    int ceiling      = kMax;        // what its own setter will actually accept

    // --- the plugin's loop state, for one parameter ------------------------
    int      hostValue       = 0;   // Fm1Parameter::intValue()
    int      deviceValue     = 0;   // the authority
    bool     dirtyBit        = false;
    uint32_t pluginWroteAtMs = 0;

    // --- the host ----------------------------------------------------------
    //
    // Live, modulation mode. The parameter has a BASE; the modulator adds its
    // depth on top; and a host-visible write from the plugin (performEdit)
    // moves the BASE. That last sentence is the whole bug.
    bool modulating = false;
    int  base       = 0;
    int  depthMax   = 0;

    // --- the queues --------------------------------------------------------
    struct InFlight { uint32_t dueMs; int value; };
    struct Arrival  { int value; bool fromChange; };
    std::vector<InFlight> wire;
    std::vector<Arrival>  inbox;

    // --- counters and trajectories -----------------------------------------
    int writes = 0, echoes = 0, heldWhileWriting = 0, heldStale = 0, pushes = 0;
    std::vector<int> baseTrack, hostTrack, instrumentTrack;

    static int clamp (int v) { return std::max (0, std::min (kMax, v)); }

    // A unipolar modulator, which is what Live's modulation mode is: the
    // depth is added to the base, never subtracted. It is why the owner saw
    // the point of origin walk UP and not wander.
    int depthAt (uint32_t t) const
    {
        const double phase = 2.0 * 3.14159265358979 * 2.0 * (double) t / 1000.0;
        return (int) std::lround ((double) depthMax * 0.5 * (1.0 + std::sin (phase)));
    }

    void step (uint32_t t)
    {
        // 1. the host re-applies its modulation on top of the base
        if (modulating && t % kAutoMs == 0)
        {
            const int v = clamp (base + depthAt (t));
            if (v != hostValue) { hostValue = v; dirtyBit = true; }
        }

        // 2. the bridge pump
        if (t % kPumpMs == 0 && dirtyBit)
        {
            dirtyBit = false;
            if (fm1::hostValueNeedsWriting (hostValue, deviceValue))
            {
                const int wanted = clamp (hostValue);
                instrument      = std::min (wanted, ceiling);
                deviceValue     = instrument;
                pluginWroteAtMs = t;        // set on a real write and nowhere else
                ++writes;

                // THE CORRECTIONS PATH. The instrument refused the write and
                // the host has to learn what it is actually holding. NOT a 45
                // CHANGE, so neither the echo window nor the staleness test
                // may touch it -- which is the invariant this fix most risks
                // breaking, and why testClampStillReachesHost exists.
                if (instrument != wanted)
                    inbox.push_back ({ instrument, false });
            }
            else
            {
                ++echoes;
            }
        }

        // 3. the instrument's change scan
        if (t % kScanMs == 0 && instrument != lastReported)
        {
            wire.push_back ({ t + kWireMs, instrument });
            lastReported = instrument;
        }

        // 4. a 45 CHANGE lands on the bridge thread (deviceValueArrived)
        for (size_t k = 0; k < wire.size();)
        {
            if (wire[k].dueMs > t) { ++k; continue; }
            const int v = wire[k].value;
            wire.erase (wire.begin() + (std::ptrdiff_t) k);

            deviceValue = v;                // the authority moves unconditionally

            if (withFix && ! fm1::deviceChangeIsNews (t, pluginWroteAtMs))
            {
                ++heldWhileWriting;         // the tail of our own writing
                continue;
            }
            inbox.push_back ({ v, true });
        }

        // 5. the message thread (handleAsyncUpdate)
        if (t % kDrainMs == 0 && ! inbox.empty())
        {
            auto work = inbox;
            inbox.clear();
            for (const auto& w : work)
            {
                if (hostValue == w.value)
                    continue;               // already there
                if (withFix && w.fromChange
                    && ! fm1::deviceValueStillCurrent (w.value, deviceValue))
                {
                    ++heldStale;            // the panel has moved past this one
                    continue;
                }
                if (dirtyBit)
                    continue;               // the host has moved on

                // THE PUSH -- setValueNotifyingHost. In Live this is
                // performEdit, which moves the base, and JUCE notifies our
                // own listener synchronously, which raises the dirty bit.
                hostValue = w.value;
                base      = w.value;
                dirtyBit  = true;
                ++pushes;
            }
        }

        baseTrack.push_back (base);
        hostTrack.push_back (hostValue);
        instrumentTrack.push_back (instrument);
    }
};

int backwardsSteps (const std::vector<int>& v)
{
    int n = 0;
    for (size_t i = 1; i < v.size(); ++i)
        if (v[i] < v[i - 1])
            ++n;
    return n;
}


// ---------------------------------------------------------------------------
// 1. THE RATCHET. An LFO in modulation mode on one parameter. Nobody touches
//    the panel at all. The base must not move.
// ---------------------------------------------------------------------------

static void runRatchet (bool withFix, const char* label)
{
    Sim s;
    s.withFix    = withFix;
    s.modulating = true;
    s.base = s.hostValue = s.deviceValue = s.instrument = s.lastReported = s.knob = 40;
    s.depthMax   = 10;

    for (uint32_t t = kT0; t < kT0 + 5000; ++t)
        s.step (t);

    std::printf ("  %-10s base 40 -> %-3d (peak %d)   pushes %-4d writes %-5d"
                 "  held: writing %-4d stale %d\n",
                 label, s.base,
                 *std::max_element (s.baseTrack.begin(), s.baseTrack.end()),
                 s.pushes, s.writes, s.heldWhileWriting, s.heldStale);

    // Where it got to, a second at a time, so a climb is visible and not just
    // asserted.
    std::printf ("             base at 0..5 s:");
    for (int sec = 0; sec <= 4; ++sec)
        std::printf (" %d", s.baseTrack[(size_t) sec * 1000]);
    std::printf (" %d\n", s.baseTrack.back());

    // THE ASSERTION. The base is the point of origin the owner watched walk
    // into the high frequencies. A modulator moves the value around it; it
    // does not move IT.
    CHECK (s.base == 40);
    CHECK (*std::max_element (s.baseTrack.begin(), s.baseTrack.end()) == 40);

    // And the bridge still did its job: the instrument followed the LFO.
    const int lo = *std::min_element (s.instrumentTrack.begin(), s.instrumentTrack.end());
    const int hi = *std::max_element (s.instrumentTrack.begin(), s.instrumentTrack.end());
    CHECK (lo == 40 && hi == 50);       // base .. base + depth, and no further
    CHECK (s.writes > 100);             // the host lane really is driving it
}

static void testRatchetUnderHostModulation()
{
    std::printf ("RATCHET -- Live, modulation-mode LFO, depth 10, base 40, 5 s\n");
    runRatchet (true, "with fix");
}

// ---------------------------------------------------------------------------
// 2. THE JITTER. A fast panel sweep and no host automation whatsoever. The
//    host must end where the device ended, with no backwards step on either
//    side of the cable, and the plugin must not have written anything.
// ---------------------------------------------------------------------------

static void runJitter (bool withFix, const char* label)
{
    Sim s;
    s.withFix    = withFix;
    s.modulating = false;
    s.base = s.hostValue = s.deviceValue = s.instrument = s.lastReported = s.knob = 30;

    for (uint32_t t = kT0; t < kT0 + 1500; ++t)
    {
        // The hand: 30 -> 80 at one detent every 8 ms, which is a fast sweep
        // and well inside what the panel encoder can do.
        if (t >= kT0 + 100 && t <= kT0 + 300 && (t - kT0 - 100) % 8 == 0 && s.knob < 80)
        {
            s.knob += 2;
            s.instrument = s.knob;      // the panel sets the byte directly
        }
        s.step (t);
    }

    std::printf ("  %-10s host ends %-3d  device ends %-3d   backwards: host %-3d"
                 " device %-3d   writes %-3d  held: writing %-3d stale %d\n",
                 label, s.hostValue, s.instrument,
                 backwardsSteps (s.hostTrack), backwardsSteps (s.instrumentTrack),
                 s.writes, s.heldWhileWriting, s.heldStale);

    CHECK (s.hostValue == 80);                      // the host learned the sweep
    CHECK (s.instrument == 80);                     // and nothing dragged the panel
    CHECK (backwardsSteps (s.hostTrack) == 0);      // no step back under the finger
    CHECK (backwardsSteps (s.instrumentTrack) == 0);
    CHECK (s.writes == 0);                          // a panel sweep writes nothing
}

static void testJitterUnderFastPanelSweep()
{
    std::printf ("JITTER -- panel sweep 30 -> 80, one detent per 8 ms, no automation\n");
    runJitter (true, "with fix");
}

// ---------------------------------------------------------------------------
// 3. THE CLAMP. A host lane drives the parameter past what the instrument's
//    own setter will take, WHILE the echo window is wide open because the
//    lane is writing continuously. The host must still learn the clamped
//    value: that is the corrections path, and it is not an echo.
// ---------------------------------------------------------------------------

static void runClamp (bool withFix, const char* label)
{
    Sim s;
    s.withFix    = withFix;
    s.modulating = true;
    s.base = s.hostValue = s.deviceValue = s.instrument = s.lastReported = s.knob = 95;
    s.depthMax   = 20;          // asks for 95..115
    s.ceiling    = 100;         // the instrument will take 100 and no more

    for (uint32_t t = kT0; t < kT0 + 3000; ++t)
        s.step (t);

    const int hostPeak = *std::max_element (s.hostTrack.begin(), s.hostTrack.end());
    std::printf ("  %-10s host peak %-3d  device peak %-3d   writes %-4d"
                 "  held: writing %-4d stale %d\n",
                 label, hostPeak,
                 *std::max_element (s.instrumentTrack.begin(), s.instrumentTrack.end()),
                 s.writes, s.heldWhileWriting, s.heldStale);

    // The host was told about the refusal...
    CHECK (std::find (s.hostTrack.begin(), s.hostTrack.end(), 100) != s.hostTrack.end());
    // ...and the instrument never pretended to hold more than it can.
    CHECK (*std::max_element (s.instrumentTrack.begin(), s.instrumentTrack.end()) == 100);
}

static void testClampStillReachesHost()
{
    std::printf ("CLAMP -- host lane asks for 115 on a control the device stops at 100\n");
    runClamp (true, "with fix");
}

// ---------------------------------------------------------------------------
} // namespace loopsim


/* --- A RECALL MUST NOT REWRITE THE INSTRUMENT ----------------------------
 *
 * adoptPatch's comment used to say deviceValue was left alone "because the
 * instrument has NOT been given it", while the code adopted it. Two agents
 * flagged the disagreement and predicted a swallowed write. The prediction
 * was BACKWARDS, and this is the test that settled it.
 *
 * Adopting points the fiction at the RECALLED value, not at what the
 * instrument plays -- so moving a control to the instrument's own value is a
 * disagreement and still writes. What the other branch would do is fire one
 * PARAM_SET per differing control at an instrument somebody may be playing,
 * which is verbatim the failure the Hold policy exists to prevent.
 *
 * The adopt=false column is asserted deliberately, so that anyone who later
 * "fixes" the call to match the old comment fails here loudly.
 */
namespace loopsim {
// ---------------------------------------------------------------------------

struct Recall
{
    static constexpr int kN = 8;

    int instrument[kN] {};          // what the device really holds
    int hostValue[kN] {};
    int deviceValue[kN] {};
    bool dirtyBit[kN] {};
    int writes = 0, echoes = 0;

    void startInSync (const int (&d)[kN])
    {
        for (int i = 0; i < kN; ++i)
            instrument[i] = hostValue[i] = deviceValue[i] = d[i];
    }

    // syncParametersToPatch + the message thread's push, as one step.
    void recall (const int (&patch)[kN], bool alsoAdoptAsDeviceValue)
    {
        for (int i = 0; i < kN; ++i)
        {
            if (alsoAdoptAsDeviceValue)
                deviceValue[i] = patch[i];
            if (hostValue[i] != patch[i])
            {
                hostValue[i] = patch[i];    // setValueNotifyingHost...
                dirtyBit[i]  = true;        // ...and the listener it calls back
            }
        }
    }

    void moveHostControl (int i, int v)
    {
        if (hostValue[i] != v) { hostValue[i] = v; dirtyBit[i] = true; }
    }

    void pump()
    {
        for (int i = 0; i < kN; ++i)
        {
            if (! dirtyBit[i])
                continue;
            dirtyBit[i] = false;
            if (fm1::hostValueNeedsWriting (hostValue[i], deviceValue[i]))
            {
                instrument[i]  = hostValue[i];
                deviceValue[i] = hostValue[i];
                ++writes;
            }
            else
            {
                ++echoes;
            }
        }
    }
};

static void testRecallHoldsAndDoesNotSend()
{
    const int onDevice[Recall::kN] = { 10, 20, 30, 40, 50, 60, 70, 80 };
    const int recalled[Recall::kN] = { 11, 20, 33, 40, 55, 60, 77, 80 };
    int differing = 0;
    for (int i = 0; i < Recall::kN; ++i)
        differing += (onDevice[i] != recalled[i]) ? 1 : 0;

    std::printf ("RECALL -- 8 controls, %d of them differ from what the device holds\n",
                 differing);

    // --- the code as it is: syncParametersToPatch (p, TRUE) ----------------
    {
        Recall r;
        r.startInSync (onDevice);
        r.recall (recalled, true);
        for (int c = 0; c < 4; ++c)
            r.pump();

        std::printf ("  adopt=true   writes %-2d  echoes %-2d   (the Hold policy: "
                     "a recall sends nothing)\n", r.writes, r.echoes);
        CHECK (r.writes == 0);              // NOT ONE byte went to the instrument
        CHECK (r.echoes == differing);      // and every raised bit was swallowed
        for (int i = 0; i < Recall::kN; ++i)
            CHECK (r.instrument[i] == onDevice[i]);     // the device is untouched

        // THE PREDICTION, tested. "Moving a control to the value the
        // instrument actually holds would send nothing." It does send: after
        // the recall deviceValue holds the RECALLED number, so asking for the
        // instrument's own number is a disagreement, not an echo.
        r.moveHostControl (0, onDevice[0]);             // 11 -> back to 10
        r.pump();
        CHECK (r.writes == 1);
        CHECK (r.instrument[0] == onDevice[0]);

        // What IS true, and is the policy rather than a bug: a control still
        // sitting at its recalled value has nothing to be dragged to, so it
        // cannot reach the instrument until Send does it.
        r.moveHostControl (2, recalled[2]);             // already 33
        r.pump();
        CHECK (r.writes == 1);                          // still one. Nothing new.
        CHECK (r.instrument[2] == onDevice[2]);         // 30, not 33
    }

    // --- what the comment describes: syncParametersToPatch (p, FALSE) ------
    {
        Recall r;
        r.startInSync (onDevice);
        r.recall (recalled, false);
        for (int c = 0; c < 4; ++c)
            r.pump();

        std::printf ("  adopt=false  writes %-2d  echoes %-2d   (a recall would rewrite "
                     "the instrument unasked)\n", r.writes, r.echoes);

        // THIS IS THE REGRESSION the comment would introduce: a recall becomes
        // a send. Asserted so the test fails loudly if anyone "fixes" the call
        // to match the comment.
        CHECK (r.writes == differing);
        CHECK (r.instrument[0] == recalled[0]);         // the device moved. Nobody asked.
    }
}

// ---------------------------------------------------------------------------
} // namespace loopsim


/* --- A CONTROL MUST FOLLOW ITS KIND WHEN THE TYPE MOVES ------------------
 *
 * The owner set FX2 to DELAY and the page read:
 *
 *     S10 TIME    885 Hz      <- the CRUSH sample rate's unit
 *     S11 FEEDBK  10 bit      <- the CRUSH word length's unit
 *
 * The NAMES were right, so the narrow DESCRIBE fired and the 02 records
 * merged. What did not move was which 05 VSET each control reads from.
 *
 * br_vset_of maps KIND to set, so a TYPE change moves the slot's kind and
 * therefore its reference -- while both tables stay perfectly correct and
 * not one number in either changes. The merge only re-pointed a control
 * when some set's CONTENTS moved, so it did nothing, and the crusher's Hz
 * and bit survived onto the delay.
 *
 * S09 MIX stayed right throughout, and that is the fingerprint: K_PCT maps
 * to the same set on both types, so its reference never moved.
 *
 * It also looked intermittent. The FIRST visit to a type brings its table
 * into the directory, which IS a content move and does re-join; every visit
 * after that finds it already there and silently does nothing.
 *
 * There was no test anywhere exercising the 05 path. That is how it shipped.
 */
namespace vsetmerge {
#define SHOW(what, got)                                                        \
    std::printf ("    %-28s %s\n", what, std::string (got).empty()             \
                                             ? "(no unit -- raw step)"         \
                                             : std::string (got).c_str())

static void put (std::vector<uint8_t>& s, uint8_t tag, std::vector<uint8_t> payload,
                 const char* name)
{
    const size_t n = std::strlen (name);
    payload.push_back (static_cast<uint8_t> (n));
    payload.insert (payload.end(), name, name + n);
    s.push_back (tag);
    s.push_back (static_cast<uint8_t> (payload.size()));
    s.insert (s.end(), payload.begin(), payload.end());
}

static void field (std::vector<uint8_t>& s, int off, int len, const char* name)
{
    put (s, 0x03, { (uint8_t) (off & 0xFF), (uint8_t) (off >> 8),
                    (uint8_t) (len & 0xFF), (uint8_t) (len >> 8) }, name);
}

static void blockRec (std::vector<uint8_t>& s, int id, int flags, int per,
                      int ninst, int nctl, const char* name)
{
    put (s, 0x01, { (uint8_t) id, (uint8_t) flags, (uint8_t) per,
                    (uint8_t) ninst, (uint8_t) nctl }, name);
}

static void layout (std::vector<uint8_t>& s)
{
    field (s, 0, 1, "magic");
    field (s, 1, 3, "note");
    field (s, 4, 3, "on");
    field (s, 7, 186, "p");
    field (s, 193, 308, "g");
    field (s, 501, 186, "fine");
}

static fm1::DeviceInfo realInfo()
{
    std::vector<uint8_t> b { 1, 0xE7, 3, 62, 308 & 0xFF, 308 >> 8,
                             687 & 0xFF, 687 >> 8, 0x01, 10 };
    return fm1::parseInfo (b);
}

// A CTRL record with BOTH appended bytes: the label set and then the value
// set, which is where br_desc_ctrl puts them.
static void ctrlSets (std::vector<uint8_t>& s, int blk, int inst, int c, int mx,
                      int dv, int kind, int flags, int off, const char* name,
                      int esetId, int vsetId)
{
    std::vector<uint8_t> p { (uint8_t) blk, (uint8_t) inst, (uint8_t) c, (uint8_t) mx,
                             (uint8_t) dv, (uint8_t) kind, (uint8_t) flags,
                             (uint8_t) (off & 0xFF), (uint8_t) (off >> 8) };
    const size_t k = std::strlen (name);
    p.push_back ((uint8_t) k);
    p.insert (p.end(), name, name + k);
    p.push_back ((uint8_t) esetId);
    p.push_back ((uint8_t) vsetId);
    s.push_back (0x02);
    s.push_back ((uint8_t) p.size());
    s.insert (s.end(), p.begin(), p.end());
}

// br_desc_vset: set, flags, kind, dec, fmt, total, first, n, unit, values.
// Chunked the way the firmware chunks it, because a record's LEN is one byte.
static void vsetRec (std::vector<uint8_t>& s, int id, int flags, int kind, int dec,
                     int width, bool isSigned, const char* unit,
                     const std::vector<int32_t>& vals)
{
    const int total = (int) vals.size();
    const size_t ulen = std::strlen (unit);
    const int per = (int) ((255 - 9 - ulen) / (size_t) width);
    for (int first = 0; first < total; first += per)
    {
        const int n = std::min (per, total - first);
        std::vector<uint8_t> p { (uint8_t) id, (uint8_t) flags, (uint8_t) kind,
                                 (uint8_t) dec,
                                 (uint8_t) (width | (isSigned ? 0x80 : 0)),
                                 (uint8_t) total, (uint8_t) first, (uint8_t) n,
                                 (uint8_t) ulen };
        p.insert (p.end(), unit, unit + ulen);
        for (int k = 0; k < n; ++k)
        {
            const uint32_t u = (uint32_t) vals[(size_t) (first + k)];
            for (int b = 0; b < width; ++b)
                p.push_back ((uint8_t) (u >> (8 * b)));
        }
        s.push_back (0x05);
        s.push_back ((uint8_t) p.size());
        s.insert (s.end(), p.begin(), p.end());
    }
}

// --- the four per-kind tables, as br_vset_of hands them out -----------------
//
// THE SET ID IS PER KIND. br_vset_of maps K_PCT -> BR_VS_PCT, K_SRATE ->
// BR_VS_SRATE, K_BITS -> BR_VS_BITS, K_DMS -> BR_VS_DMS. An FX slot that
// changes TYPE changes its KIND, so it changes WHICH SET it draws from --
// the set itself never moves.

static std::vector<int32_t> pctVals()
{
    std::vector<int32_t> v (128);
    for (int i = 0; i < 128; ++i) v[(size_t) i] = i;
    return v;
}
static std::vector<int32_t> hzVals()
{
    std::vector<int32_t> v (128);
    for (int i = 0; i < 128; ++i) v[(size_t) i] = 100 + 25 * i;
    return v;
}
static std::vector<int32_t> bitVals()
{
    std::vector<int32_t> v (128);
    for (int i = 0; i < 128; ++i) v[(size_t) i] = 1 + i / 16;
    return v;
}
static std::vector<int32_t> msVals()
{
    std::vector<int32_t> v (128);
    for (int i = 0; i < 128; ++i) v[(size_t) i] = 1000 * (10 + i);
    return v;
}

enum { kPct = 2, kSrate = 3, kBits = 4, kDms = 5 };

// The five slot records of one FX channel under CRUSH. `base` is the
// channel's first slot byte, so two channels can be described at once.
static void crushSlots (std::vector<uint8_t>& s, int inst, int base)
{
    ctrlSets (s, 5, inst,  9, 127, 127, 1,  0x01, base + 0, "MIX",   0, kPct);
    ctrlSets (s, 5, inst, 10, 127,  64, 9,  0x01, base + 1, "RATE",  0, kSrate);
    ctrlSets (s, 5, inst, 11, 127,  64, 10, 0x01, base + 2, "BITS",  0, kBits);
    ctrlSets (s, 5, inst, 12, 127,  64, 0,  0x03, base + 3, "----",  0, 0);
    ctrlSets (s, 5, inst, 13, 127,  64, 0,  0x03, base + 4, "----",  0, 0);
}

// ... and under DELAY. Same addresses, same bytes, same ranges; different
// names, different kinds, different SETS.
static void delaySlots (std::vector<uint8_t>& s, int inst, int base)
{
    ctrlSets (s, 5, inst,  9, 127, 127, 1,  0x01, base + 0, "MIX",    0, kPct);
    ctrlSets (s, 5, inst, 10, 127,  64, 11, 0x01, base + 1, "TIME",   0, kDms);
    ctrlSets (s, 5, inst, 11, 127,  64, 1,  0x01, base + 2, "FEEDBK", 0, kPct);
    ctrlSets (s, 5, inst, 12, 127,  64, 1,  0x01, base + 3, "DAMP",   0, kPct);
    ctrlSets (s, 5, inst, 13, 127,  64, 1,  0x01, base + 4, "SPREAD", 0, kPct);
}

static void pctSet   (std::vector<uint8_t>& s) { vsetRec (s, kPct,   0, 1,  0, 1, false, "%",   pctVals()); }
static void hzSet    (std::vector<uint8_t>& s) { vsetRec (s, kSrate, 0, 9,  0, 2, false, "Hz",  hzVals()); }
static void bitSet   (std::vector<uint8_t>& s) { vsetRec (s, kBits,  0, 10, 0, 1, false, "bit", bitVals()); }
static void msSet    (std::vector<uint8_t>& s) { vsetRec (s, kDms,   0, 11, 3, 4, false, "ms",  msVals()); }

static void testSlotKindMovesUnderTheReference()
{
    std::printf ("\nan FX slot whose KIND moves must take its new value set with it\n");

    // THE FULL WALK. FX1 is already a DELAY and FX2 is a CRUSH, so every one
    // of the four per-kind tables is in the directory before anything moves.
    // That is the ordinary state of an instrument with more than one effect
    // loaded, and it is what makes the merge below change no set's CONTENTS.
    std::vector<uint8_t> s;
    layout (s);
    pctSet (s); hzSet (s); bitSet (s); msSet (s);
    blockRec (s, 5, 0, 0, 4, 25, "FX");
    delaySlots (s, 0, 200);
    crushSlots (s, 1, 225);

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));

    const int mix = d.indexForAddress ({ 5, 1,  9 });
    const int p1  = d.indexForAddress ({ 5, 1, 10 });
    const int p2  = d.indexForAddress ({ 5, 1, 11 });
    const int p3  = d.indexForAddress ({ 5, 1, 12 });
    CHECK (mix >= 0 && p1 >= 0 && p2 >= 0 && p3 >= 0);

    std::printf ("  FX2 is a CRUSH:\n");
    SHOW ("S10 RATE   @31", d[p1].valueText (31));
    SHOW ("S11 BITS   @31", d[p2].valueText (31));
    SHOW ("S12 ----   @31", d[p3].valueText (31));
    CHECK (d[mix].valueText (27) == "27%");
    CHECK (d[p1].valueText (31) == "875 Hz");
    CHECK (d[p2].valueText (31) == "2 bit");
    CHECK (d[p3].valueText (31).empty());       // the type does not use it

    // THE OWNER'S OWN MOVE: FX2 set to DELAY. The narrow reply carries the two
    // sets its slots now reference -- and the directory already has both,
    // unchanged to the byte. So NOT ONE NUMBER IN ANY SET MOVES. What moves is
    // which set each slot points at.
    std::vector<uint8_t> re;
    pctSet (re); msSet (re);
    blockRec (re, 5, 0, 0, 4, 25, "FX");
    delaySlots (re, 1, 225);

    bool rejected = true;
    const int moved = d.mergeDescriptors (re, rejected);
    CHECK (! rejected);
    CHECK (moved > 0);                          // the names did move

    std::printf ("  ... set to DELAY -- the report:\n");
    SHOW ("S10 TIME   @31", d[p1].valueText (31));
    SHOW ("S11 FEEDBK @31", d[p2].valueText (31));
    SHOW ("S12 DAMP   @31", d[p3].valueText (31));

    // The names refreshed -- that half has always worked.
    CHECK (d[p1].name == "TIME");
    CHECK (d[p2].name == "FEEDBK");
    CHECK (d[p3].name == "DAMP");
    // And so did the set IDS on the records...
    CHECK (d[p1].valueSet == kDms);
    CHECK (d[p2].valueSet == kPct);
    CHECK (d[p3].valueSet == kPct);
    // ... so the READINGS must follow them, and must not be the crusher's.
    CHECK (d[p1].valueText (31) == "41 ms");    // not "875 Hz"
    CHECK (d[p2].valueText (31) == "31%");      // not "2 bit"
    CHECK (d[p3].valueText (31) == "31%");      // not a raw step
    CHECK (d[mix].valueText (27) == "27%");     // and the one that did not move

    // AND BACK. A slot the loaded type does not use has NO set at all, and
    // must fall back to the raw step rather than keep the unit of whatever
    // was loaded a moment ago.
    std::vector<uint8_t> back;
    pctSet (back); hzSet (back); bitSet (back);
    blockRec (back, 5, 0, 0, 4, 25, "FX");
    crushSlots (back, 1, 225);
    bool rej2 = true;
    CHECK (d.mergeDescriptors (back, rej2) > 0);
    CHECK (! rej2);
    std::printf ("  ... back to CRUSH:\n");
    SHOW ("S10 RATE   @31", d[p1].valueText (31));
    SHOW ("S11 BITS   @31", d[p2].valueText (31));
    SHOW ("S12 ----   @31", d[p3].valueText (31));
    CHECK (d[p1].valueText (31) == "875 Hz");
    CHECK (d[p2].valueText (31) == "2 bit");
    CHECK (d[p3].valueSet == 0);
    CHECK (d[p3].valueText (31).empty());

    // THE OTHER CHANNEL IS UNTOUCHED. A narrow walk of FX2 says nothing about
    // FX1, and the merge must not disturb it.
    const int o1 = d.indexForAddress ({ 5, 0, 10 });
    CHECK (o1 >= 0 && d[o1].name == "TIME" && d[o1].valueText (31) == "41 ms");

    // A REFERENCE THIS HOST CANNOT RESOLVE -- a set id from a newer firmware
    // whose 05 record did not arrive, or did not parse -- reads as the RAW
    // STEP. Never as the unit of the set the control used to draw on, which
    // is the whole failure above in its quietest form.
    std::vector<uint8_t> unknown;
    blockRec (unknown, 5, 0, 0, 4, 25, "FX");
    ctrlSets (unknown, 5, 1, 10, 127, 64, 60, 0x01, 226, "WHAT", 0, 31);
    bool rej3 = true;
    CHECK (d.mergeDescriptors (unknown, rej3) > 0);
    CHECK (! rej3);
    SHOW ("S10 WHAT   @31", d[p1].valueText (31));
    CHECK (d[p1].valueSet == 31);
    CHECK (! d[p1].hasValues());
    CHECK (d[p1].valueText (31).empty());
}

// --- the label twin ---------------------------------------------------------
//
// The same resolution, one field over. A control that STOPS being an
// enumeration must stop showing the old enumeration's words.

static void eset (std::vector<uint8_t>& s, int id, int flags, int total, int first,
                  std::vector<const char*> names)
{
    std::vector<uint8_t> p { (uint8_t) id, (uint8_t) flags, (uint8_t) total,
                             (uint8_t) first, (uint8_t) names.size() };
    for (const char* n : names)
    {
        const size_t k = std::strlen (n);
        p.push_back ((uint8_t) k);
        p.insert (p.end(), n, n + k);
    }
    s.push_back (0x04);
    s.push_back ((uint8_t) p.size());
    s.insert (s.end(), p.begin(), p.end());
}

static void testLabelReferenceMoves()
{
    std::printf ("\nand a control that stops being an enumeration stops naming one\n");

    std::vector<uint8_t> s;
    layout (s);
    blockRec (s, 5, 0, 0, 4, 25, "FX");
    eset (s, 6, 0x00, 4, 0, { "OFF", "SOFT", "HARD", "FOLD" });
    vsetRec (s, kPct, 0, 1, 0, 1, false, "%", pctVals());
    ctrlSets (s, 5, 0, 10, 3, 0, 20, 0x01, 203, "MODE", 6, 0);

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));
    const int i = d.indexForAddress ({ 5, 0, 10 });
    CHECK (i >= 0 && d[i].labelFor (2) == "HARD");

    // The TYPE moved and the slot is a percentage now. Same set contents on
    // the wire -- only the reference moved.
    std::vector<uint8_t> re;
    blockRec (re, 5, 0, 0, 4, 25, "FX");
    vsetRec (re, kPct, 0, 1, 0, 1, false, "%", pctVals());
    ctrlSets (re, 5, 0, 10, 3, 0, 1, 0x01, 203, "DEPTH", 0, kPct);
    bool rejected = true;
    CHECK (d.mergeDescriptors (re, rejected) > 0);
    CHECK (! rejected);
    SHOW ("S10 DEPTH  @2", d[i].labelFor (2));
    CHECK (d[i].enumSet == 0);
    CHECK (! d[i].hasLabels());
    CHECK (d[i].labelFor (2) == "2");
    CHECK (d[i].valueText (2) == "2%");
}

// A banded label set, which the plain `eset` helper above cannot write: one
// extra LEADING byte per member, the lowest control value that selects it.
// REVERB ROOM is four items spread over 128 steps and is the real case.
// A CONTINUOUS SET: the plain record, one member per knob position, with the
// flag that says "knob, not list". No leading value byte -- the member index
// IS the value, which is the whole difference from banded above.
static void contEset (std::vector<uint8_t>& s, int id, int first,
                      std::vector<const char*> members)
{
    std::vector<uint8_t> p { (uint8_t) id, (uint8_t) fm1::kEsetCont,
                             (uint8_t) 128, (uint8_t) first,
                             (uint8_t) members.size() };
    for (const char* m : members)
    {
        const size_t k = std::strlen (m);
        p.push_back ((uint8_t) k);
        p.insert (p.end(), m, m + k);
    }
    s.push_back (0x04);
    s.push_back ((uint8_t) p.size());
    s.insert (s.end(), p.begin(), p.end());
}

static void bandedEset (std::vector<uint8_t>& s, int id, int total,
                        std::vector<std::pair<int, const char*>> members)
{
    std::vector<uint8_t> p { (uint8_t) id, (uint8_t) fm1::kEsetBanded,
                             (uint8_t) total, 0, (uint8_t) members.size() };
    for (const auto& m : members)
    {
        p.push_back ((uint8_t) m.first);
        const size_t k = std::strlen (m.second);
        p.push_back ((uint8_t) k);
        p.insert (p.end(), m.second, m.second + k);
    }
    s.push_back (0x04);
    s.push_back ((uint8_t) p.size());
    s.insert (s.end(), p.begin(), p.end());
}

// AND THE WIDGET HAS TO MOVE WITH IT.
//
// Everything above tests the DIRECTORY, and the directory was never the
// problem: names, label sets, value sets and inert flags all followed the
// loaded type correctly. What did not follow was the thing drawn on screen.
//
// Layout::build resolves Widget::automatic ONCE, when the editor's tabs are
// built, and stores the answer in Group::widgets. SynthPage::rebuild swaps in
// the new directory and re-runs buildControls, so every one of those correct
// values was read again -- against a widget list nobody had recomputed. An FX
// slot therefore kept the widget the FIRST-SEEN effect gave it: a ROOM
// drop-down stayed a drop-down over DELAY TIME, filled from an entry that no
// longer had labels, so it showed nothing and had no unit box at all. The
// inert flags DID move, so the demoted tail re-packed underneath and the whole
// group visibly shifted around the wrong widgets.
//
// This is the assertion the page now makes for any entry the DEVICE flagged
// dynamic. It lives here rather than beside the page because Fm1SynthPages.cpp
// needs JUCE and this binary deliberately does not.
// A CONTINUOUS SET IS A KNOB, and the one that proves the flag is load-bearing.
//
// SPREAD publishes 128 labels. Every other set with labels is an enumeration,
// so automaticWidget's "labels prove it is an enumeration however wide its
// range is" would hand this a drop-down of a hundred and twenty-eight
// fractions -- unusable, and wrong about the control: a spread is swept.
//
// The bytes decode identically with or without the flag; names[value] is
// right either way. Only the WIDGET differs, which is why nothing but a
// widget test can catch it going missing.
static void testContinuousSetIsAKnob()
{
    std::printf ("\na continuous label set draws a knob with words, not a list\n");

    std::vector<uint8_t> s;
    layout (s);
    blockRec (s, 5, 0, 0, 4, 25, "FX");
    // Four records of 32, the way a real one arrives: the LEN byte caps a
    // record and 128 names do not fit in one.
    const char* frac[4] = { "1/1", "~7/8", "3/4", "1/2" };
    for (int lo = 0; lo < 128; lo += 32)
    {
        std::vector<const char*> m;
        for (int k = 0; k < 32; ++k)
            m.push_back (frac[((lo + k) / 32) % 4]);
        contEset (s, 7, lo, m);
    }
    ctrlSets (s, 5, 0, 13, 127, 64, 9, 0x01, 204, "SPREAD", 7, 0);

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));
    const int sp = d.indexForAddress ({ 5, 0, 13 });
    CHECK (sp >= 0);

    CHECK (d[sp].hasLabels());          // it does have labels ...
    CHECK (! d[sp].isBanded());         // ... and it is not banded ...
    CHECK (d[sp].isContinuous());       // ... and THIS is what says knob.

    // Resolved by index, with no breakpoint walk: one-per-value means the
    // same lookup a plain enumeration uses is already correct.
    SHOW ("SPREAD @0  ", d[sp].labelFor (0));
    SHOW ("SPREAD @80 ", d[sp].labelFor (80));
    CHECK (d[sp].labelFor (0)   == "1/1");
    CHECK (d[sp].labelFor (80)  == "3/4");
    CHECK (d[sp].labelFor (127) == "1/2");

    // THE ASSERTION THE FLAG EXISTS FOR.
    CHECK (fm1::Layout::automaticWidget (d[sp]) == fm1::Widget::knob);

    // And the control it would have been mistaken for still gets a list, so
    // the new branch has not swallowed the general rule.
    bandedEset (s, 9, 2, { { 0, "OFF" }, { 64, "ON" } });
    ctrlSets (s, 5, 0, 14, 127, 0, 38, 0x01, 205, "SYNC", 9, 0);
    fm1::ParameterDirectory d2;
    CHECK (d2.buildFromDescriptors (realInfo(), s));
    const int sy = d2.indexForAddress ({ 5, 0, 14 });
    CHECK (sy >= 0 && ! d2[sy].isContinuous());
    CHECK (fm1::Layout::automaticWidget (d2[sy]) == fm1::Widget::toggle);
}

static void testWidgetFollowsTheLoadedType()
{
    std::printf ("\nand the WIDGET follows the loaded type, not the first one seen\n");

    // FX1 under REVERB. Slot 10 is ROOM -- four bands over 128 steps, which is
    // a drop-down -- and slot 11 is DECAY, a plain reading, which is a knob.
    std::vector<uint8_t> s;
    layout (s);
    blockRec (s, 5, 0, 0, 4, 25, "FX");
    bandedEset (s, 7, 4, { { 0, "SMALL" }, { 32, "MED" }, { 64, "LARGE" }, { 96, "HALL" } });
    vsetRec (s, kPct, 0, 1, 0, 1, false, "%", pctVals());
    vsetRec (s, kDms, 0, 11, 3, 4, false, "ms", msVals());
    ctrlSets (s, 5, 0,  9, 127, 127, 1, 0x01, 200, "MIX",  0, kPct);
    ctrlSets (s, 5, 0, 10, 127,  64, 9, 0x01, 201, "ROOM", 7, 0);
    ctrlSets (s, 5, 0, 11, 127,  64, 1, 0x01, 202, "DECAY", 0, kPct);

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));
    const int room  = d.indexForAddress ({ 5, 0, 10 });
    const int decay = d.indexForAddress ({ 5, 0, 11 });
    CHECK (room >= 0 && decay >= 0);
    CHECK (d[room].isDynamic() && d[decay].isDynamic());

    // What the page would draw, by the same call buildControls makes.
    CHECK (fm1::Layout::automaticWidget (d[room])  == fm1::Widget::combo);
    CHECK (fm1::Layout::automaticWidget (d[decay]) == fm1::Widget::knob);
    SHOW ("S10 ROOM   @70", d[room].labelFor (70));
    CHECK (d[room].labelFor (70) == "LARGE");
    CHECK (d[room].isBanded());

    // THE LAYOUT'S FROZEN ANSWER, taken now, exactly as Layout::build takes it
    // when the tabs are first built.
    fm1::Layout lay;
    lay.build (d);
    const auto frozenRoom  = fm1::Layout::automaticWidget (d[room]);
    const auto frozenDecay = fm1::Layout::automaticWidget (d[decay]);

    // SET TO DELAY. Slot 10 is TIME in milliseconds -- no labels at all -- and
    // slot 11 is FEEDBK, a percentage. Same addresses, same ranges, same bytes.
    std::vector<uint8_t> re;
    blockRec (re, 5, 0, 0, 4, 25, "FX");
    vsetRec (re, kPct, 0, 1, 0, 1, false, "%", pctVals());
    vsetRec (re, kDms, 0, 11, 3, 4, false, "ms", msVals());
    ctrlSets (re, 5, 0,  9, 127, 127, 1,  0x01, 200, "MIX",    0, kPct);
    ctrlSets (re, 5, 0, 10, 127,  64, 11, 0x01, 201, "TIME",   0, kDms);
    ctrlSets (re, 5, 0, 11, 127,  64, 1,  0x01, 202, "FEEDBK", 0, kPct);
    bool rejected = true;
    CHECK (d.mergeDescriptors (re, rejected) > 0);
    CHECK (! rejected);

    // The directory moved -- it always did.
    CHECK (d[room].name == "TIME");
    CHECK (! d[room].hasLabels());
    CHECK (! d[room].isBanded());
    SHOW ("S10 TIME   @70", d[room].valueText (70));
    CHECK (d[room].valueText (70) == "80 ms");

    // AND SO MUST THE WIDGET. A drop-down here is a box with nothing in it.
    CHECK (fm1::Layout::automaticWidget (d[room])  == fm1::Widget::knob);
    CHECK (fm1::Layout::automaticWidget (d[decay]) == fm1::Widget::knob);

    // THE REGRESSION ITSELF: the frozen answer and the live one now disagree,
    // which is precisely why the page may not use the frozen one. If this ever
    // stops being true the test below has stopped testing anything.
    CHECK (frozenRoom != fm1::Layout::automaticWidget (d[room]));
    CHECK (frozenDecay == fm1::Layout::automaticWidget (d[decay]));

    // AND BACK, because a drop-down that never returns is the same bug mirrored.
    std::vector<uint8_t> back;
    blockRec (back, 5, 0, 0, 4, 25, "FX");
    bandedEset (back, 7, 4, { { 0, "SMALL" }, { 32, "MED" }, { 64, "LARGE" }, { 96, "HALL" } });
    vsetRec (back, kPct, 0, 1, 0, 1, false, "%", pctVals());
    ctrlSets (back, 5, 0,  9, 127, 127, 1, 0x01, 200, "MIX",   0, kPct);
    ctrlSets (back, 5, 0, 10, 127,  64, 9, 0x01, 201, "ROOM",  7, 0);
    ctrlSets (back, 5, 0, 11, 127,  64, 1, 0x01, 202, "DECAY", 0, kPct);
    bool rej2 = true;
    CHECK (d.mergeDescriptors (back, rej2) > 0);
    CHECK (! rej2);
    CHECK (fm1::Layout::automaticWidget (d[room]) == fm1::Widget::combo);
    CHECK (d[room].isBanded() && d[room].labelFor (70) == "LARGE");
}
#undef SHOW
} // namespace vsetmerge

using namespace loopsim;

static void testValueFormatting()
{
    printf ("\nreal units, formatted from the device's scaled integers\n");

    // Hz, dec 3 -- the device sends milli-hertz. The ladder renames at 1000
    // rather than rounding to it.
    CHECK (fm1::formatScaled (210,      3, "Hz", false) == "0.21 Hz");
    CHECK (fm1::formatScaled (980000,   3, "Hz", false) == "980 Hz");
    CHECK (fm1::formatScaled (1200000,  3, "Hz", false) == "1.2 kHz");
    CHECK (fm1::formatScaled (12500000, 3, "Hz", false) == "12.5 kHz");
    // AND NEVER "0 Hz". Three significant figures would round an LFO at the
    // bottom of its range to nothing, which is a lie about a running
    // modulator; below 1 it takes a fourth figure instead.
    CHECK (fm1::formatScaled (40,       3, "Hz", false) == "0.04 Hz");

    // ms, dec 3, and the same ladder upward.
    CHECK (fm1::formatScaled (540000,   3, "ms", false) == "540 ms");
    CHECK (fm1::formatScaled (45500000, 3, "ms", false) == "45.5 s");
    // s, dec 2 -- and downward, so a short reverb reads in ms rather than
    // as "0.54 s".
    CHECK (fm1::formatScaled (420,      2, "s",  false) == "4.2 s");
    CHECK (fm1::formatScaled (54,       2, "s",  false) == "540 ms");

    // SIGNED BECAUSE THE RECORD SAYS SO, not because a K_* was looked up:
    // the fmt byte carries a signed bit and the values cross zero at the
    // device's own centre.
    CHECK (fm1::formatScaled (-120, 1, "C", true) == "-12 ct");
    CHECK (fm1::formatScaled (0,    1, "C", true) == "0 ct");
    CHECK (fm1::formatScaled (2,    0, "oct", true) == "+2 oct");
    CHECK (fm1::formatScaled (75,   1, "",    true) == "+7.5");

    // The one spelling this host translates, and it translates nothing else:
    // fm1_quant.h spells cents "C" to fit the panel's seven-character
    // column, and "-12 C" reads as a temperature.
    CHECK (fm1::formatScaled (47, 0, "%",   false) == "47%");
    CHECK (fm1::formatScaled (8,  0, "bit", false) == "8 bit");

    printf ("\nand parsed back to the same number\n");
    int64_t v = 0;
    CHECK (fm1::parseScaled ("1.2 kHz", 3, "Hz", v) && v == 1200000);
    CHECK (fm1::parseScaled ("1200 Hz", 3, "Hz", v) && v == 1200000);
    // The spellings the device does not send, accepted anyway on the way in.
    CHECK (fm1::parseScaled ("-12 ct",  1, "C",  v) && v == -120);
    CHECK (fm1::parseScaled ("-12 C",   1, "C",  v) && v == -120);
    // A unit from another dimension is REFUSED rather than reinterpreted --
    // typing a time into a cents box must not silently mean a number.
    CHECK (! fm1::parseScaled ("4.2 ms", 1, "C", v));
}

static void testEnumLabels()
{
    std::vector<uint8_t> s;
    layout (s);
    blockRec (s, 9, 0, 0, 2, 2, "MD");
    // A SET THAT ARRIVES IN TWO RECORDS. The 140-member target map does not
    // fit one, so it is reassembled BY INDEX -- and the second record is sent
    // first here to prove the host does not rely on arrival order.
    eset (s, 14, 0x01, 4, 2, { "FX1", "FX2" });
    eset (s, 14, 0x01, 4, 0, { "---", "V1 PITCH" });
    eset (s, 1, 0x00, 2, 0, { "OFF", "ON" });
    ctrlWithSet (s, 9, 0, 0, 3, 0, 25, 0, 372, "TARGET", 14);
    ctrlWithSet (s, 9, 0, 1, 1, 0, 2, 0, 373, "LOOP", 1);
    ctrlWithSet (s, 9, 1, 0, 3, 0, 25, 0, 374, "TARGET", 14);
    ctrlWithSet (s, 9, 1, 1, 1, 0, 2, 0, 375, "LOOP", 1);

    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), s));
    CHECK (d.enumSets().size() == 2);
    CHECK (d.labelledControlCount() == 4);

    const int t0 = d.indexForAddress ({ 9, 0, 0 });
    CHECK (t0 >= 0 && d[t0].hasLabels());
    CHECK (d[t0].enumSet == 14);
    CHECK (d[t0].labelFor (0) == "---");
    CHECK (d[t0].labelFor (1) == "V1 PITCH");
    CHECK (d[t0].labelFor (2) == "FX1");        // out-of-order record, right slot
    CHECK (d[t0].labelFor (3) == "FX2");
    // A value past the end of the set falls back to its number rather than to
    // an empty box.
    CHECK (d[t0].labelFor (9) == "9");

    // Every instance of a control shares one set: 32 matrix slots naming the
    // same targets is one list on the wire, not thirty-two.
    const int t1 = d.indexForAddress ({ 9, 1, 0 });
    CHECK (t1 >= 0 && d[t1].enumLabels == d[t0].enumLabels);

    // A labelled control is a drop-down WHATEVER its range: labels prove it is
    // an enumeration, which the range alone cannot.
    CHECK (fm1::Layout::automaticWidget (d[t0]) == fm1::Widget::combo);
    CHECK (d.usesDynamicLabels (9));

    // A MERGE THAT RENAMES MEMBERS. An FX TYPE change restates 64 of the
    // target map's members; the merge has to take the new words without
    // touching any address.
    std::vector<uint8_t> re;
    eset (re, 14, 0x01, 4, 0, { "---", "V1 PITCH" });
    eset (re, 14, 0x01, 4, 2, { "FX1 FEEDBK", "FX2" });
    bool rejected = true;
    const int renamed = d.mergeDescriptors (re, rejected);
    CHECK (! rejected);
    CHECK (renamed > 0);
    CHECK (d[t0].labelFor (2) == "FX1 FEEDBK");
    CHECK (d[t1].labelFor (2) == "FX1 FEEDBK");     // the other instance too
    CHECK (d[t0].patchOffset == 372);               // and nothing moved

    // A merge that restates the SAME words is not a rename, so a host is not
    // told its parameter names changed when they did not.
    bool rej2 = false;
    CHECK (d.mergeDescriptors (re, rej2) == 0);
    CHECK (! rej2);

    // A FIRMWARE FROM BEFORE LABEL SETS ends its CTRL record after the name.
    // That must read as "no set", not as a parse failure.
    std::vector<uint8_t> old;
    layout (old);
    blockRec (old, 9, 0, 0, 1, 1, "MD");
    ctrl (old, 9, 0, 0, 3, 0, 25, 0, 372, "TARGET");
    fm1::ParameterDirectory legacy;
    CHECK (legacy.buildFromDescriptors (realInfo(), old));
    CHECK (legacy.size() == 1);
    CHECK (legacy[0].enumSet == 0 && ! legacy[0].hasLabels());
    CHECK (legacy[0].labelFor (2) == "2");
    CHECK (legacy.labelledControlCount() == 0);
}

// --- the arrangement --------------------------------------------------------

// The instrument's real block table, so the layout rules are exercised
// against the shape they were written for. Counts and flags only -- the
// NAMES are what the rules key on and they are the device's.
static std::vector<uint8_t> wholeInstrumentStream()
{
    struct B { const char* name; int flags, per, ninst, nctl; };
    const B blocks[] = {
        { "VOICE",  0x01, 1,  3, 31 }, { "EQ",     0x01, 3,  9,  5 },
        { "OUT",    0x01, 4, 12,  2 }, { "SL",     0x01, 2,  6,  4 },
        { "GLOBAL", 0x00, 0,  1,  4 }, { "FX",     0x00, 0,  4, 25 },
        { "LFO",    0x00, 0,  4,  8 }, { "EN",     0x00, 0,  4,  9 },
        { "MIX",    0x00, 0,  4,  2 }, { "MD",     0x00, 0, 32,  4 },
    };

    std::vector<uint8_t> s;
    layout (s);
    int off = 7;
    int id = 0;
    for (const auto& b : blocks)
    {
        blockRec (s, id, b.flags, b.per, b.ninst, b.nctl, b.name);
        for (int inst = 0; inst < b.ninst; ++inst)
            for (int c = 0; c < b.nctl; ++c)
            {
                // A handful of real maxima, so the widget rules are tested
                // against the ranges that actually exist: a two-value switch,
                // a ten-way selector, a 140-way target and a 0..127 sweep.
                int mx = 127;
                if (std::string (b.name) == "MD")
                    mx = (c == 0 ? 12 : c == 1 ? 139 : c == 2 ? 5 : 127);
                else if (c == 0 && std::string (b.name) == "FX") mx = 9;
                else if (c == 25 && std::string (b.name) == "VOICE") mx = 1;
                ctrl (s, id, inst, c, mx, 0, 0, 0, off++, "C");
            }
        ++id;
    }
    return s;
}

static void testLayout()
{
    fm1::ParameterDirectory d;
    CHECK (d.buildFromDescriptors (realInfo(), wholeInstrumentStream()));
    CHECK (d.size() == 494);

    fm1::Layout lay;
    lay.build (d);

    // EVERY CONTROL IS REACHABLE. A control no rule claims is not dropped --
    // it goes to OTHER -- so this is the check that says the rules and the
    // firmware still agree rather than that nothing was lost.
    CHECK (lay.unplacedCount() == 0);

    std::vector<std::string> names;
    for (const auto& t : lay.tabs())
        names.push_back (t.name);
    // THE INSTRUMENT'S BUTTON ORDER: its top row left to right, then the
    // three menu keys on its bottom row. PATCH is not a tab -- HOME and
    // STORE are the device's overview and save screen, and a plugin has the
    // host's title bar and the Librarian tab for both of those jobs.
    //
    // RE-CLUSTERED (PLUGIN_DESIGN.md section 3). The eight tabs this used to
    // expect mirrored the device's button row; the plugin now breaks that
    // mirror deliberately. What a player remembers is the VOCABULARY and the
    // within-group ORDER, which is signal flow -- not which key reached which
    // page. So every control name and group order survives and only the
    // navigation moved: ENV folded into VOICE, LFO and MENV merged into MOD,
    // GLOBAL dissolved into MIX's sum strip.
    const std::vector<std::string> want {
        "VOICE", "MOD", "MATRIX", "FX", "MIX" };
    CHECK (names == want);

    auto tabNamed = [&] (const char* n) -> const fm1::Tab*
    {
        for (const auto& t : lay.tabs())
            if (t.name == n)
                return &t;
        return nullptr;
    };

    // The EDIT menu is per-voice, and the plugin learns that from the block
    // records rather than being told.
    const auto* voice = tabNamed ("VOICE");
    CHECK (voice != nullptr && voice->perVoice && voice->voices == 3);
    // FIFTEEN, because a group that holds a repeating SET now says which set
    // you are in. The EQ was one box of fifteen controls flowing into a
    // four-wide grid, so a band boundary fell mid-row -- MODE FREQ GAIN RES |
    // MIX MODE FREQ GAIN -- and nobody could read it. The caption strips the
    // instance prefix the device sends (EQ3 FREQ becomes FREQ), which is
    // right, because repeating it down every cell is noise; but it is only
    // right if the GROUP carries it instead. Now it does, once.
    //
    // Same mechanism gives ROUTE its four CABLE boxes and MIX its channel
    // numbers, which is what makes LVL PAN LVL PAN readable.
    CHECK (voice != nullptr && voice->groups.size() == 15);
    CHECK (voice != nullptr && voice->groups[0].name == "OSC");
    CHECK (voice != nullptr && voice->groups[4].name == "FILTER 2");
    CHECK (voice != nullptr && voice->groups[5].name == "EQ BAND 1");
    CHECK (voice != nullptr && voice->groups[7].name == "EQ BAND 3");
    // A box holding band 3 alone holds ONE instance. Group::instances counts
    // DISTINCT sub values now, which is what its comment always claimed;
    // max(sub)+1 would have said 1, 2 and 3 for the three bands.
    CHECK (voice != nullptr && voice->groups[5].instances == 1);
    // The VCA's envelope lives with the voice it belongs to, not among the
    // global modulators -- and its three advanced controls are their own box.
    CHECK (voice != nullptr && voice->groups[8].name == "VCA ENV");

    // One selector for the whole FX tab: a channel is one channel whether you
    // are looking at its routing or its sixteen slots.
    const auto* fx = tabNamed ("FX");
    CHECK (fx != nullptr && fx->sharedInstance && fx->instances == 4);
    // Six boxes, not two: EFFECT, four numbered CABLEs, PARAMETERS. The one
    // routing box wrapped TYPE O1 TO O1 SEND O2 TO / O2 SEND O3 TO ... so
    // every pair after the first broke across a row.
    CHECK (fx != nullptr && fx->groups.size() == 6);
    CHECK (! fx->perVoice);

    // The four matrix rules share one (empty) group name, so they land in one
    // group of 128 and the page splits it into rows by slot. Four rules
    // rather than one because each names a different widget.
    //
    // AND THE MATRIX IS NO LONGER ITS OWN TAB. Step 6 merged it onto MOD --
    // the table on top, the modulator chips and the selected modulator's
    // editor beneath -- because a modulator and the rows it drives are one
    // object, and keeping MATRIX as well would have shipped the menu dive
    // alongside its own fix.
    //
    // Guarded derefs throughout, for the reason this file learned the hard
    // way one commit ago: CHECK records a failure and KEEPS GOING, so an
    // unguarded `mtx->` after a tab stops existing takes the whole binary
    // down and hides the other seven hundred assertions behind it.
    // AND IT IS ITS OWN TAB AGAIN. Step 6 merged it onto MOD; the owner used
    // that for a day and reversed it. The matrix is deliberately NOT split by
    // instance the way the EQ and the mix channels are -- a slot is a row in
    // a table, not a set a player reads as a unit.
    const auto* mtx = tabNamed ("MATRIX");
    CHECK (mtx != nullptr && mtx->isMatrix);
    CHECK (mtx != nullptr && mtx->groups.size() == 1);
    CHECK (mtx != nullptr && mtx->groups[0].entries.size() == 128);
    CHECK (mtx != nullptr && mtx->groups[0].instances == 32);
    CHECK (mtx != nullptr && mtx->groups[0].name == "");
    // And MOD is no longer the one carrying the table, which is what the page
    // dispatch in PluginEditor keys off.
    CHECK (tabNamed ("MOD") != nullptr && ! tabNamed ("MOD")->isMatrix);

    // THE MODULATORS ARE TWO TABS NOW, and splitting them gave each one a
    // selector it could not have had before.
    //
    // They were one tab called MOD carrying two different blocks of four --
    // the LFOs and the modulation envelopes -- so neither could own the
    // tab's selector and each group had to draw its own. That mirrored the
    // device, where both lived behind a single key marked LFO; the panel
    // has separate LFO and MENV keys now, and `oneBlock` consequently holds
    // on each tab.
    //
    // The assertion is deliberately the OPPOSITE of the one it replaces:
    // `sharedInstance` going true here is the whole benefit of the split
    // reaching the plugin, not an incidental change.
    // ONE `MOD` TAB, TWO GROUPS. The LFOs and the modulation envelopes were
    // two tabs; they are one page now, because splitting a modulator from the
    // thing it drives is menu diving performed with a mouse.
    //
    // Every deref below is guarded, and that is not style. These used to read
    // `CHECK (lfo != nullptr && ...)` followed by `CHECK (lfo->instances...)`,
    // and CHECK records a failure and KEEPS GOING -- so the moment the LFO tab
    // stopped existing, the next line dereferenced null and the whole binary
    // segfaulted. A test that crashes instead of failing tells you nothing
    // about the other 700 assertions behind it.
    // NOT sharedInstance, and the contrast with FX above is the point. FX is
    // four of the SAME block, so one selector serves the whole tab -- a
    // channel is one channel whether you are looking at its routing or its
    // slots. MOD is two DIFFERENT blocks, so "instance 2" means LFO2 in one
    // group and EN2 in the other, and a shared selector would silently tie
    // them together. Each group carries its own.
    const auto* mod = tabNamed ("MOD");
    CHECK (mod != nullptr && ! mod->sharedInstance && ! mod->perVoice);
    // Two again: LFO and MOD ENV. The matrix moved back off this tab, and the
    // VCA moved to VOICE -- though the VCA CHIP stays in the modulator strip,
    // because it is a member of the device's own MODSRC enumeration and the
    // strip is built from that list. Publishing a shorter list than the
    // instrument has is exactly what the descriptor protocol exists to stop.
    CHECK (mod != nullptr && mod->groups.size() == 2);
    CHECK (mod != nullptr && mod->groups[0].instances == 4);
    CHECK (mod != nullptr && mod->groups[1].instances == 4);
    CHECK (mod != nullptr && mod->groups[0].name == "LFO");
    CHECK (mod != nullptr && mod->groups[1].name == "MOD ENV");

    // GLOBAL is gone: the mix sum IS the global strip now, so MASTER, OUT
    // GAIN, SPREAD and HAAS all live on MIX/SUM. That also retires the bug
    // where MIX claimed MASTER first and the GLOBAL tab silently never
    // received it.
    const auto* mix = tabNamed ("MIX");
    // Five: four numbered channels plus the sum. It was two boxes, and the
    // channel one read LVL PAN LVL PAN LVL PAN LVL PAN with nothing saying
    // which channel was which.
    CHECK (mix != nullptr && mix->groups.size() == 5);
    CHECK (mix != nullptr && mix->groups[0].name == "MIX 1");
    CHECK (tabNamed ("GLOBAL") == nullptr);
    CHECK (tabNamed ("LFO")    == nullptr);
    CHECK (tabNamed ("MENV")   == nullptr);
    CHECK (tabNamed ("ENV")    == nullptr);

    // The widget rules, against real ranges.
    using W = fm1::Widget;
    auto widgetAt = [&] (fm1::Address a)
    { return fm1::Layout::automaticWidget (d[d.indexForAddress (a)]); };
    CHECK (widgetAt ({ 0, 0, 25 }) == W::toggle);   // VOICE MONO, max 1
    CHECK (widgetAt ({ 5, 0, 0 }) == W::combo);     // FX TYPE, max 9
    CHECK (widgetAt ({ 0, 0, 1 }) == W::knob);      // a 0..127 sweep
    // TARGET has 140 members: the range alone would make it a knob, and the
    // MATRIX rules override it to a drop-down for exactly that reason.
    CHECK (widgetAt ({ 9, 0, 1 }) == W::knob);
    bool targetIsCombo = false;
    for (const auto& g : mtx->groups)
        for (size_t k = 0; k < g.entries.size(); ++k)
            if (d[g.entries[k]].addr.control == 1 && g.widgets[k] == W::combo)
                targetIsCombo = true;
    CHECK (targetIsCombo);

    // An empty or positional directory lays out as nothing at all, rather
    // than as a window full of widgets for parameters no host published.
    fm1::ParameterDirectory flat;
    flat.buildFromInfo (realInfo());
    fm1::Layout none;
    none.build (flat);
    CHECK (none.isEmpty());
}

// --- the loop ---------------------------------------------------------------

// The processor's rule, extracted so it can be exercised without a host, a
// device or a thread. A write happens only when the host's value differs from
// the last value the device is known to hold; nothing else is consulted.
struct LoopModel
{
    int deviceValue = 0;        // what the instrument holds
    int hostValue = 0;          // what the host parameter holds
    int deviceClampTo = 255;    // the control's max
    int writes = 0, echoes = 0;

    void hostMoved (int v) { hostValue = v; pump(); }

    void deviceMoved (int v)
    {
        deviceValue = v;        // the authority moves FIRST
        hostValue = v;          // then the host is told, which raises a dirty bit
        pump();                 // ... and the pump finds nothing to say
    }

    void pump()
    {
        if (hostValue == deviceValue) { ++echoes; return; }
        ++writes;
        const int clamped = hostValue > deviceClampTo ? deviceClampTo : hostValue;
        deviceValue = clamped;
        if (clamped != hostValue)
        {
            hostValue = clamped;    // the host is corrected
            pump();                 // and that correction must not write again
        }
    }
};

static void testNoFeedbackLoop()
{
    LoopModel m;

    // A PANEL MOVE. Nothing is written back, however many arrive.
    for (int v = 0; v < 50; ++v)
        m.deviceMoved (v);
    CHECK (m.writes == 0);
    CHECK (m.echoes == 50);
    CHECK (m.deviceValue == 49 && m.hostValue == 49);

    // A HOST MOVE. Exactly one write, and the echo it provokes is silent.
    m.hostMoved (100);
    CHECK (m.writes == 1 && m.deviceValue == 100);
    m.deviceMoved (100);            // the device echoes what we just wrote
    CHECK (m.writes == 1);

    // A HOST MOVE THE DEVICE CLAMPS. One write, one correction, and the
    // correction terminates instead of writing the clamped value back.
    LoopModel c;
    c.deviceClampTo = 9;
    c.hostMoved (200);
    CHECK (c.writes == 1);
    CHECK (c.deviceValue == 9 && c.hostValue == 9);
    c.hostMoved (9);                // the host is now asking for what is there
    CHECK (c.writes == 1);

    // AUTOMATION AND A HAND AT THE SAME TIME. The host keeps writing, the
    // panel keeps answering -- and the count of writes equals the count of
    // DISTINCT host values, never more. A loop would make it unbounded.
    LoopModel f;
    int needed = 0;
    for (int t = 0; t < 1000; ++t)
    {
        const int want = t % 7;
        // The write condition, evaluated independently of the model: a frame
        // is owed only when the host is asking for something the instrument
        // is not already holding.
        if (want != f.deviceValue)
            ++needed;
        f.hostMoved (want);
        f.deviceMoved (want);       // the device reports what it now holds
    }
    CHECK (f.writes == needed);
    CHECK (f.writes < 1000);        // a loop would be unbounded; this is not
    CHECK (f.echoes > 1000);        // and every echo cost one compare
}

static void testChangeFrame()
{
    // Two runs: offset 7 gets one byte, offset 200 gets three.
    std::vector<uint8_t> body { 7, 0, 1, 64, 200, 0, 3, 1, 2, 3 };
    const auto d = fm1::parseChange (body);
    CHECK (d.size() == 2);
    CHECK (d[0].offset == 7 && d[0].data.size() == 1 && d[0].data[0] == 64);
    CHECK (d[1].offset == 200 && d[1].data.size() == 3 && d[1].data[2] == 3);

    // A truncated run is dropped, not half-applied.
    std::vector<uint8_t> cut { 7, 0, 4, 1, 2 };
    CHECK (fm1::parseChange (cut).empty());
}

static void testTelemetry()
{
    std::vector<uint8_t> b;
    b.push_back (6);                                  // BR_TELE_REV
    w (b, 109088, 4); w (b, 118000, 4);               // last / peak block ticks
    w (b, 256, 2);    w (b, 256, 2);                  // frames, frames at the peak
    w (b, 1723, 4);                                   // blocks since the clear
    w (b, 24000, 4);  w (b, 62400, 4);                // MIDI gap, paint
    w (b, 3120, 4);                                   // what the last call cost
    b.push_back (24); w (b, 44100, 4);                // the crystal, the sample rate
    w (b, 944, 2);    w (b, 2103, 2);                 // MIPS in tenths
    b.push_back (0); b.push_back (5); b.push_back (3);
    b.push_back (4); b.push_back (1);                 // bench lvl/n, split, voices, cpu1
    w (b, 0xC1000002u, 4); w (b, 123456, 4);          // breadcrumb, uptime ms
    b.push_back (0);                                  // dirty
    w (b, 4000, 4);   w (b, 4000, 4);                 // received, processed
    w (b, 0, 4);      w (b, 37, 4);                   // dropped, held
    w (b, 7200, 4);   w (b, 16, 2);                   // worst drain, events in it
    b.push_back (19); b.push_back (64);               // ring high-water, of MQ
    w (b, 1, 4);      w (b, 144, 4);                  // late blocks, audio ISR lag
    w (b, 150, 4);    w (b, 99934, 4);                // worst tick, ticks in a render
    w (b, 2520, 4);   w (b, 9600, 4);                 // worst tick gap, core 1 wait
    w (b, 0, 4);                                      // UAC missed
    b.push_back (1);  b.push_back (1);                // pipe asked, pipe live
    w (b, 1, 4);      w (b, 421706, 4);               // gaps over 1 ms, the last one
    w (b, 16, 4);     w (b, 4, 4);                    // ui_draw; waiting for core 1
    w (b, 123450, 4);                                 // when, uptime ms
    w (b, 0, 4); w (b, 0, 4); w (b, 0, 4);            // lcd / p33 / core 1
    w (b, 1, 4);      w (b, 17520, 4);                // saves, the erase
    w (b, 380, 4);    w (b, 430320, 4);               // the programs, the whole call
    w (b, 0, 4);                                      // ... and the output was NOT quiet

    CHECK ((int) b.size() == fm1::kTeleLenRev6);

    // Through the real wire path, exactly as br_send would.
    const auto wire = fm1::pack7 (b.data(), b.size());
    const auto back = fm1::unpack7 (wire.data(), wire.size());
    const auto t = fm1::parseTelemetry (back);

    CHECK (t.valid && t.rev == 6 && t.hasRev5 && t.hasRev6);
    CHECK (t.get ("load_ticks") == 109088 && t.get ("fs") == 44100);
    CHECK (t.get ("c1_trace") == 0xC1000002u);
    CHECK (t.get ("midi_rx") == 4000 && t.get ("midi_proc") == 4000);
    CHECK (t.get ("midi_drop") == 0 && t.get ("midi_held") == 37);
    CHECK (t.get ("midi_hw") == 19 && t.get ("midi_q") == 64);
    CHECK (t.get ("late_blocks") == 1);
    CHECK (t.get ("pipe") == 1 && t.get ("pipe_live") == 1);
    CHECK (t.get ("t5_in_audio") == 99934 && t.get ("uac_missed") == 0);
    CHECK (t.get ("gap_big") == 1 && t.get ("gap_last") == 421706);
    CHECK (t.get ("gap_where") == 16 && t.get ("gap_wisr") == 4);
    CHECK (t.get ("erase_us") == 17520 && t.get ("saves") == 1);

    // 144 ticks / 24 MHz = 6 us; 2520 / 24 = 105 us; 7200 / 24 = 300 us.
    CHECK (t.ticksToMicros (144) == 6);
    CHECK (t.ticksToMicros (2520) == 105);
    CHECK (t.ticksToMicros (7200) == 300);

    // 109088 ticks of a 139319-tick budget is 78.3 %, by the same integer
    // expression ui_draw_load uses.
    CHECK (t.budgetTicks() == 139319);
    CHECK (t.loadTenthsOfPercent (109088, 256) == 783);
    CHECK (t.loadTenthsOfPercent (118000, 256) == 846);
    CHECK (t.loadTenthsOfPercent (109088, 0) == -1);

    // The named breadcrumbs, which is the whole point of rev 5.
    CHECK (std::string (fm1::mainLoopCrumb (16)) == "ui_draw (a full repaint)");
    CHECK (std::string (fm1::audioIsrCrumb (4)) == "audio ISR: WAITING FOR CORE 1");
    CHECK (fm1::mainLoopCrumb (999) == nullptr);

    // A rev-4 instrument: the leading fields still read, the tails do not
    // appear, and nothing claims a number it did not receive.
    std::vector<uint8_t> old (back.begin(), back.begin() + fm1::kTeleLenRev4);
    const auto t4 = fm1::parseTelemetry (old);
    CHECK (t4.valid && ! t4.hasRev5 && ! t4.hasRev6);
    CHECK (t4.get ("load_ticks") == 109088);
    CHECK (! t4.has ("gap_big") && ! t4.has ("saves"));

    // Too short to be a telemetry frame at all.
    CHECK (! fm1::parseTelemetry ({ 6, 0, 0 }).valid);
}

// --- THE BANK -------------------------------------------------------------
//
// A bank is what makes a MIDI program change mean something: 128 ordered
// slots naming patches in the librarian's folder. Everything here is pure --
// no disk, no device -- because the file format and the in-session format
// are the same text, so exercising toText/fromText exercises both.
static void testBank()
{
    fm1::Bank b;

    CHECK (fm1::Bank::kSlots == 128);          // MIDI's limit, not a taste
    CHECK (b.filled() == 0);
    CHECK (b.firstEmpty() == 0);
    CHECK (b.slot (0).empty());

    b.setSlot (0, "Chordster");
    b.setSlot (1, "DS SW Bassliner");
    b.setSlot (7, "DS SQ Plonker");
    CHECK (b.filled() == 3);
    CHECK (b.firstEmpty() == 2);               // not 3: the gap is real
    CHECK (b.slot (7) == "DS SQ Plonker");

    // Out of range is answered, never asserted into: a program change is
    // 0..127 by construction, but this is fed from a wire.
    b.setSlot (-1, "nowhere");
    b.setSlot (128, "nowhere");
    CHECK (b.slot (-1).empty() && b.slot (128).empty());
    CHECK (b.filled() == 3);

    // MOVE SHUFFLES, IT DOES NOT SWAP. Dragging slot 7 to slot 0 should put
    // it first and push the other two down -- a swap would have dumped
    // "Chordster" into slot 7, scattering a bank somebody had just ordered.
    b.move (7, 0);
    CHECK (b.slot (0) == "DS SQ Plonker");
    CHECK (b.slot (1) == "Chordster");
    CHECK (b.slot (2) == "DS SW Bassliner");
    CHECK (b.filled() == 3);

    // And the length is preserved, so PC 127 stays reachable.
    b.setSlot (127, "last");
    CHECK (b.slot (127) == "last");
    b.move (0, 127);
    CHECK (b.slot (127) == "DS SQ Plonker");

    // --- the text form, which is both the file and the session -----------
    fm1::Bank c;
    c.setSlot (0, "Chordster");
    c.setSlot (42, "DS SQ Plonker");
    c.setName ("Mutation A");

    const auto text = c.toText();
    // SPARSE: a bank with two patches looks like two patches to a human.
    CHECK (text.find ("bank: Mutation A") != std::string::npos);
    CHECK (text.find ("0\tChordster") != std::string::npos);
    CHECK (text.find ("42\tDS SQ Plonker") != std::string::npos);
    CHECK (std::count (text.begin(), text.end(), '\n') == 3);

    fm1::Bank d;
    CHECK (d.fromText (text));
    CHECK (d.slot (0) == "Chordster");
    CHECK (d.slot (42) == "DS SQ Plonker");
    CHECK (d.slot (41).empty());
    CHECK (d.name() == "Mutation A");
    CHECK (d.filled() == 2);

    // A LINE THIS BUILD DOES NOT UNDERSTAND IS IGNORED, NOT FATAL -- the same
    // rule the librarian's sidecars follow. A future field, or a line someone
    // typed in Notepad, must not make a bank unopenable mid-set.
    fm1::Bank e;
    CHECK (e.fromText ("bank: Odd\n"
                       "colour: red\n"
                       "0\tChordster\n"
                       "this line is nonsense\n"
                       "3\tDS SQ Plonker\n"));
    CHECK (e.slot (0) == "Chordster" && e.slot (3) == "DS SQ Plonker");
    CHECK (e.filled() == 2);

    // Nothing understood is reported as such, because an empty bank and a
    // file of noise look identical from the outside otherwise.
    fm1::Bank f;
    CHECK (! f.fromText ("bank: Empty\nnothing here\n"));
    CHECK (f.filled() == 0);

    // A patch name may contain a tab-free oddity; split on the FIRST tab so a
    // name is never truncated by one inside it.
    fm1::Bank g;
    CHECK (g.fromText ("0\tname\twith a tab\n"));
    CHECK (g.slot (0) == "name\twith a tab");

    // Round trip, which is the property the session relies on.
    fm1::Bank h;
    CHECK (h.fromText (d.toText()));
    CHECK (h.toText() == d.toText());

    std::printf ("  bank: 128 slots, shuffle-move, sparse text, odd lines survived\n");
}

int main()
{
    std::printf ("  MD-One protocol selftest -- a SYNTHETIC frame, not a device.\n");
    testPackRoundTrip();
    testCrcMatchesFirmware();
    testFrameRoundTrip();
    testInfoLayout();
    testFallbackDirectory();
    testParamIds();
    testDescriptorStream();
    testDynamicMerge();
    testEnumLabels();
    testValueFormatting();
    testRatchetUnderHostModulation();
    testJitterUnderFastPanelSweep();
    testClampStillReachesHost();
    testRecallHoldsAndDoesNotSend();
    vsetmerge::testSlotKindMovesUnderTheReference();
    vsetmerge::testLabelReferenceMoves();
    vsetmerge::testContinuousSetIsAKnob();
    vsetmerge::testWidgetFollowsTheLoadedType();
    testLayout();
    testNoFeedbackLoop();
    testChangeFrame();
    testTelemetry();
    testBank();

    if (failures == 0)
        std::printf ("  all checks passed.\n");
    else
        std::printf ("  %d CHECK(S) FAILED.\n", failures);
    return failures == 0 ? 0 : 1;
}
