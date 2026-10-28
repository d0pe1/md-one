// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1ParameterDirectory.h"

#include <cstdio>

namespace fm1
{

namespace
{
std::string fmt (const char* f, int a, int b = 0)
{
    char buf[64];
    std::snprintf (buf, sizeof buf, f, a, b);
    return std::string (buf);
}
} // namespace

void ParameterDirectory::clear()
{
    entries.clear();
    offsetToIndex.clear();
    built = false;
    authoritative = false;
    nfo = DeviceInfo{};
}

bool ParameterDirectory::buildFromInfo (const DeviceInfo& info)
{
    clear();
    if (! info.layoutAgrees())
        return false;

    nfo = info;
    const int nv = info.voices, np = info.params, ng = info.globals;
    entries.reserve (static_cast<size_t> (info.bytes));

    auto add = [&] (int off, ParameterEntry::Kind k, int v, int i,
                    std::string name, int lo, int hi)
    {
        ParameterEntry e;
        e.patchOffset = off;
        e.kind = k;
        e.voice = v;
        e.index = i;
        e.name = std::move (name);
        e.minValue = lo;
        e.maxValue = hi;
        entries.push_back (std::move (e));
    };

    add (0, ParameterEntry::Kind::magic, -1, 0, "patch format", 0, 255);
    for (int v = 0; v < nv; ++v)
        add (info.offsetNote() + v, ParameterEntry::Kind::note, v, 0,
             fmt ("V%d NOTE", v + 1), 0, 127);
    for (int v = 0; v < nv; ++v)
        add (info.offsetGate() + v, ParameterEntry::Kind::gate, v, 0,
             fmt ("V%d GATE", v + 1), 0, 1);
    for (int v = 0; v < nv; ++v)
        for (int i = 0; i < np; ++i)
            add (info.offsetParam() + v * np + i, ParameterEntry::Kind::voiceParam, v, i,
                 fmt ("V%d P%02d", v + 1, i), 0, 255);
    for (int g = 0; g < ng; ++g)
        add (info.offsetGlobal() + g, ParameterEntry::Kind::global, -1, g,
             fmt ("G%03d", g), 0, 255);
    for (int v = 0; v < nv; ++v)
        for (int i = 0; i < np; ++i)
            add (info.offsetFine() + v * np + i, ParameterEntry::Kind::voiceFine, v, i,
                 fmt ("V%d P%02d fine", v + 1, i), 0, 255);

    offsetToIndex.assign (static_cast<size_t> (info.bytes), -1);
    for (int i = 0; i < static_cast<int> (entries.size()); ++i)
    {
        const int off = entries[static_cast<size_t> (i)].patchOffset;
        if (off >= 0 && off < info.bytes)
            offsetToIndex[static_cast<size_t> (off)] = i;
    }

    built = true;
    authoritative = false;      // positional names, null addresses
    return true;
}

bool ParameterDirectory::buildFromDescriptors (const DeviceInfo&, const std::vector<uint8_t>&)
{
    // NOT IMPLEMENTED, on purpose, and this is the only thing that has to
    // change for automation to have a real address to stand on.
    //
    // The firmware grew the other half of this on 2026-10-28, WHILE this
    // plugin was being written: BR_C_DESCRIBE (0x0A) walks the instrument and
    // answers in BR_R_DESC (0x47) frames carrying BR_D_BLOCK / BR_D_CTRL
    // records -- (block, instance, control), max, default, kind, flags and a
    // name of up to sixteen bytes -- with records allowed to straddle a frame
    // and a CRC over the concatenated stream. INFO now appends a feature byte
    // and a block count, which THIS host already reads: see
    // DeviceInfo::speaksParameterAddress().
    //
    // What is deliberately not done here is parse it. That work is in flight
    // in the same file it is defined in; a parser written against a format
    // still being edited is a parser that compiles and is wrong, and the one
    // failure this whole protocol is built to avoid is a host that looks
    // right and addresses the wrong parameter. The records also carry
    // BR_CF_DYNAMIC -- an FX slot's name depends on the channel's loaded TYPE
    // and has to be re-read when a CHANGE moves it -- which is a cache
    // invalidation rule, not a one-shot parse, and deserves to be built
    // against a settled format.
    //
    // Until then the caller falls back to buildFromInfo(), isAuthoritative()
    // stays false, and no automation parameter is published.
    return false;
}

int ParameterDirectory::indexForOffset (int off) const
{
    if (! built || off < 0 || off >= static_cast<int> (offsetToIndex.size()))
        return -1;
    return offsetToIndex[static_cast<size_t> (off)];
}

std::string ParameterDirectory::describeOffset (int off) const
{
    const int i = indexForOffset (off);
    if (i < 0)
        return fmt ("offset %d", off);
    return entries[static_cast<size_t> (i)].name;
}

int ParameterDirectory::automatableCount() const
{
    if (! built)
        return 0;
    return nfo.voices * nfo.params + nfo.globals;
}

} // namespace fm1
