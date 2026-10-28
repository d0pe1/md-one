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

static void testDirectory()
{
    std::vector<uint8_t> body { 1, 0xE7, 3, 62, 308 & 0xFF, 308 >> 8, 687 & 0xFF, 687 >> 8 };
    const auto nfo = fm1::parseInfo (body);

    fm1::ParameterDirectory d;
    CHECK (d.buildFromInfo (nfo));
    CHECK (d.isBuilt());
    // THE SEAM: positional names are not authoritative, and an automation
    // layer must refuse to publish anything while this is false.
    CHECK (! d.isAuthoritative());
    CHECK (d.size() == 687);
    // 3 x 62 + 308 = 494, computed from INFO and never typed.
    CHECK (d.automatableCount() == 494);

    CHECK (d.describeOffset (0) == "patch format");
    CHECK (d.describeOffset (1) == "V1 NOTE");
    CHECK (d.describeOffset (4) == "V1 GATE");
    CHECK (d.describeOffset (7) == "V1 P00");
    CHECK (d.describeOffset (193) == "G000");
    CHECK (d.describeOffset (500) == "G307");
    CHECK (d.describeOffset (501) == "V1 P00 fine");
    CHECK (d.describeOffset (686) == "V3 P61 fine");
    CHECK (d.describeOffset (9999) == "offset 9999");

    // Not implemented, and it says so rather than pretending.
    CHECK (! d.buildFromDescriptors (nfo, {}));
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
    testDirectory();
    testChangeFrame();
    testTelemetry();

    if (failures == 0)
        std::printf ("  all checks passed.\n");
    else
        std::printf ("  %d CHECK(S) FAILED.\n", failures);
    return failures == 0 ? 0 : 1;
}
