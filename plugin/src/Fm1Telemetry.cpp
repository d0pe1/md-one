// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Telemetry.h"

namespace fm1
{

namespace
{

struct Field { const char* name; int off; int width; };

// br_telemetry writes them in this order, little-endian. Identical to
// TELE_FIELDS in tools/fm1_bridge.py.
constexpr Field kBase[] = {
    { "load_ticks",        1, 4 }, { "load_peak",         5, 4 },
    { "load_frames",       9, 2 }, { "load_peak_frames", 11, 2 },
    { "load_blocks",      13, 4 }, { "midi_gap_peak",    17, 4 },
    { "paint_peak",       21, 4 }, { "tele_ticks",       25, 4 },
    { "ticks_per_us",     29, 1 }, { "fs",               30, 4 },
    { "mips_x10",         34, 2 }, { "alu_mips_x10",     36, 2 },
    { "bench_level",      38, 1 }, { "bench_levels",     39, 1 },
    { "split",            40, 1 }, { "voices",           41, 1 },
    { "cpu1",             42, 1 }, { "c1_trace",         43, 4 },
    { "uptime_ms",        47, 4 }, { "dirty",            51, 1 },
    // rev 2: the input path.
    { "midi_rx",          52, 4 }, { "midi_proc",        56, 4 },
    { "midi_drop",        60, 4 }, { "midi_held",        64, 4 },
    { "midi_svc_peak",    68, 4 }, { "midi_burst_peak",  72, 2 },
    { "midi_hw",          74, 1 }, { "midi_q",           75, 1 },
    // rev 3: the schedule.
    { "late_blocks",      76, 4 }, { "isr_entry_lag",    80, 4 },
    { "t5_peak",          84, 4 }, { "t5_in_audio",      88, 4 },
    { "t5_gap_peak",      92, 4 }, { "c1_wait_max",      96, 4 },
    { "uac_missed",      100, 4 },
    // rev 4: the FX pipeline.
    { "pipe",            104, 1 }, { "pipe_live",       105, 1 },
};

// rev 5: the gap's WITNESS.
constexpr Field kRev5[] = {
    { "gap_big",         106, 4 }, { "gap_last",        110, 4 },
    { "gap_where",       114, 4 }, { "gap_wisr",        118, 4 },
    { "gap_at_ms",       122, 4 }, { "lcd_timeouts",    126, 4 },
    { "p33_timeouts",    130, 4 }, { "c1_bad",          134, 4 },
};

// rev 6: what a SAVE costs.
constexpr Field kRev6[] = {
    { "saves",           138, 4 }, { "erase_us",        142, 4 },
    { "prog_us",         146, 4 }, { "save_ticks",      150, 4 },
    { "quiet_ms",        154, 4 },
};

uint32_t readLE (const std::vector<uint8_t>& b, int off, int width)
{
    uint32_t v = 0;
    for (int i = 0; i < width; ++i)
        v |= static_cast<uint32_t> (b[static_cast<size_t> (off + i)]) << (8 * i);
    return v;
}

void take (Telemetry& t, const std::vector<uint8_t>& b, const Field* fields, size_t n)
{
    for (size_t i = 0; i < n; ++i)
    {
        const auto& fd = fields[i];
        if (static_cast<size_t> (fd.off + fd.width) <= b.size())
            t.f[fd.name] = readLE (b, fd.off, fd.width);
    }
}

} // namespace

Telemetry parseTelemetry (const std::vector<uint8_t>& b)
{
    Telemetry t;
    if (static_cast<int> (b.size()) < kTeleLenRev4)
        return t;                       // older firmware, or not a telemetry body

    t.valid = true;
    t.rev = b[0];
    t.bodyLength = static_cast<int> (b.size());
    take (t, b, kBase, sizeof (kBase) / sizeof (Field));

    if (static_cast<int> (b.size()) >= kTeleLenRev5)
    {
        t.hasRev5 = true;
        take (t, b, kRev5, sizeof (kRev5) / sizeof (Field));
    }
    if (static_cast<int> (b.size()) >= kTeleLenRev6)
    {
        t.hasRev6 = true;
        take (t, b, kRev6, sizeof (kRev6) / sizeof (Field));
    }
    // rev 7: eleven SIGNED bytes. Read through int8_t rather than the
    // unsigned `take` the rest of the frame uses -- every other field is a
    // count or a duration and cannot be negative; a modulator at the bottom
    // of its swing most certainly can, and reading -85 as 171 would draw
    // the dot at the wrong end of the ring.
    if (static_cast<int> (b.size()) >= kTeleLenRev7)
    {
        t.hasRev7 = true;
        for (int i = 0; i < kNumMods; ++i)
            t.mods[i] = static_cast<int8_t> (b[static_cast<size_t> (kTeleLenRev6 + i)]);
    }
    return t;
}

int Telemetry::loadTenthsOfPercent (uint32_t ticks, uint32_t frames) const
{
    const uint64_t rate = static_cast<uint64_t> (get ("ticks_per_us")) * 1000000ull;
    if (frames == 0 || rate == 0)
        return -1;
    return static_cast<int> (1000ull * ticks * get ("fs") / (static_cast<uint64_t> (frames) * rate));
}

uint32_t Telemetry::ticksToMicros (uint32_t ticks) const
{
    const uint32_t tpu = get ("ticks_per_us");
    return tpu ? ticks / tpu : 0;
}

uint32_t Telemetry::budgetTicks() const
{
    const uint64_t rate = static_cast<uint64_t> (get ("ticks_per_us")) * 1000000ull;
    const uint32_t fs = get ("fs");
    const uint32_t n = get ("load_frames");
    if (fs == 0 || n == 0)
        return 0;
    return static_cast<uint32_t> (static_cast<uint64_t> (n) * rate / fs);
}

const char* mainLoopCrumb (uint32_t w)
{
    switch (w)
    {
        case 0:  return "nowhere (idle)";
        case 1:  return "platform_poll: watchdog";
        case 2:  return "platform_poll: usb_retry";
        case 3:  return "platform_poll: bridge";
        case 4:  return "platform_poll: ota";
        case 5:  return "platform_poll: master knob (ADC)";
        case 10: return "main loop: top";
        case 11: return "main loop: keys";
        case 12: return "main loop: buttons";
        case 13: return "ui_pump (MIDI + encoders)";
        case 14: return "main loop: LEDs";
        case 15: return "draw_keys (the key row)";
        case 16: return "ui_draw (a full repaint)";
        case 17: return "ui_tick (the 20 Hz live part)";
        case 18: return "settings_save";
        case 20: return "lcd_sync: the yield hook";
        case 21: return "lcd_sync: fm1_lcd_wait (SPI spin)";
        case 22: return "lcd: between transfers";
        case 23: return "cv_begin (clearing the canvas)";
        case 30: return "flash: sector erase";
        case 31: return "flash: page program";
        case 32: return "flash: read";
        case 33: return "flash: JEDEC id";
        default: return nullptr;        // the caller prints the number
    }
}

const char* audioIsrCrumb (uint32_t w)
{
    switch (w)
    {
        case 0: return "not in a render";
        case 1: return "audio ISR: clearing rbuf";
        case 2: return "audio ISR: the engine";
        case 3: return "audio ISR: handing core 1 its job";
        case 4: return "audio ISR: WAITING FOR CORE 1";
        case 5: return "audio ISR: master/clip/shift";
        case 6: return "audio ISR: tail";
        default: return nullptr;
    }
}

const char* cpu1State (uint32_t s)
{
    switch (s)
    {
        case 0: return "never started";
        case 1: return "up";
        case 2: return "bad job";
        case 3: return "timed out";
        default: return nullptr;
    }
}

} // namespace fm1
