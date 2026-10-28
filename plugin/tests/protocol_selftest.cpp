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

#include "../src/Fm1ParameterDirectory.h"
#include "../src/Fm1Protocol.h"
#include "../src/Fm1Telemetry.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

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
    CHECK (e.displayName() == "VOICE1 S01 TIMBRE");

    // A global has no fraction and must not be given one.
    const int g = d.indexForAddress ({ 5, 0, 0 });
    CHECK (g >= 0 && d[g].patchOffset == 193 && d[g].fineOffset == -1);
    CHECK (d[g].displayName() == "FX1 S00 TYPE");

    // An inert slot is still a stable address. It is named honestly, not
    // hidden: dropping it would make the published set depend on device state.
    const int inert = d.indexForAddress ({ 5, 0, 14 });
    CHECK (inert >= 0 && d[inert].isInert() && d[inert].isDynamic());
    CHECK (d[inert].displayName() == "FX1 S14 (unused)");

    // A CHANGE byte -> a named control, coarse and fine told apart.
    bool fine = true;
    CHECK (d.indexForOffset (8, &fine) == i && ! fine);
    CHECK (d.indexForOffset (502, &fine) == i && fine);
    CHECK (d.describeOffset (8) == "VOICE1 S01 TIMBRE");
    CHECK (d.describeOffset (502) == "VOICE1 S01 TIMBRE (fine)");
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
    testNoFeedbackLoop();
    testChangeFrame();
    testTelemetry();

    if (failures == 0)
        std::printf ("  all checks passed.\n");
    else
        std::printf ("  %d CHECK(S) FAILED.\n", failures);
    return failures == 0 ? 0 : 1;
}
