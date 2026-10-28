// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1ParameterDirectory.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace fm1
{

namespace
{
std::string fmt (const char* f, int a, int b = 0)
{
    char buf[80];
    std::snprintf (buf, sizeof buf, f, a, b);
    return std::string (buf);
}

// br_desc_name: one length byte, then that many characters.
bool readName (const std::vector<uint8_t>& p, size_t at, std::string& out)
{
    if (at >= p.size())
        return false;
    const size_t n = p[at];
    if (at + 1 + n > p.size())
        return false;
    out.assign (p.begin() + static_cast<long> (at + 1),
                p.begin() + static_cast<long> (at + 1 + n));
    return true;
}

constexpr uint8_t kTagBlock = 0x01;
constexpr uint8_t kTagCtrl  = 0x02;
constexpr uint8_t kTagField = 0x03;

struct Record
{
    uint8_t tag = 0;
    std::vector<uint8_t> payload;
};

// TAG, LEN, payload. A record whose length runs off the end means the stream
// was truncated, and taking what there is would build a directory that is
// quietly short -- so it is a failure, not a shrug.
bool splitRecords (const std::vector<uint8_t>& s, std::vector<Record>& out)
{
    size_t i = 0;
    while (i + 2 <= s.size())
    {
        Record r;
        r.tag = s[i];
        const size_t n = s[i + 1];
        if (i + 2 + n > s.size())
            return false;
        r.payload.assign (s.begin() + static_cast<long> (i + 2),
                          s.begin() + static_cast<long> (i + 2 + n));
        i += 2 + n;
        out.push_back (std::move (r));
    }
    return i == s.size();
}
} // namespace

// --- the id ----------------------------------------------------------------

std::string paramStringId (const Address& a)
{
    const uint32_t v = a.toInt();
    std::string s (7, 'p');
    for (int k = 0; k < 6; ++k)
        s[static_cast<size_t> (1 + k)] =
            static_cast<char> ('A' + ((v >> (20 - 4 * k)) & 0xF));
    return s;
}

bool parseParamStringId (const std::string& s, Address& out)
{
    if (s.size() != 7 || s[0] != 'p')
        return false;
    uint32_t v = 0;
    for (int k = 0; k < 6; ++k)
    {
        const char c = s[static_cast<size_t> (1 + k)];
        if (c < 'A' || c > 'P')
            return false;
        v = (v << 4) | static_cast<uint32_t> (c - 'A');
    }
    out = Address::fromInt (v);
    return true;
}

uint32_t juceStringHash (const std::string& s)
{
    // juce::String::hashCode() is HashGenerator<uint32>:
    //     result = 31 * result + codepoint
    // in 32-bit wraparound. Our ids are ASCII, so a byte is a code point. The
    // JUCE-linked tests assert this agrees with the real thing for a sample of
    // addresses, because a replica that drifts would be proving something
    // about a function nobody uses.
    uint32_t r = 0;
    for (unsigned char c : s)
        r = r * 31u + static_cast<uint32_t> (c);
    return r;
}

// --- entries ---------------------------------------------------------------

std::string ParameterEntry::displayName() const
{
    // "FX1 S02 DECAY". The block and the slot are the address in words and
    // cannot move; only the label can, and only on a dynamic slot.
    std::string head = blockName.empty() ? fmt ("B%d", addr.block) : blockName;
    char buf[64];
    std::snprintf (buf, sizeof buf, "%s%d S%02d ", head.c_str(),
                   addr.instance + 1, addr.control);
    std::string out (buf);
    if (isInert())
        return out + "(unused)";
    return out + (name.empty() ? fmt ("c%d", addr.control) : name);
}

// --- building --------------------------------------------------------------

void ParameterDirectory::clear()
{
    entries.clear();
    blockList.clear();
    fieldMap.clear();
    addrToIndex.clear();
    offsetToIndex.clear();
    offsetIsFine.clear();
    raw.clear();
    built = false;
    authoritative = false;
    nfo = DeviceInfo{};
}

bool ParameterDirectory::buildFromDescriptors (const DeviceInfo& info,
                                               const std::vector<uint8_t>& stream)
{
    std::vector<Record> recs;
    if (! splitRecords (stream, recs))
        return false;

    clear();
    nfo = info;

    std::map<int, BlockInfo> byId;

    for (const auto& r : recs)
    {
        const auto& p = r.payload;
        if (r.tag == kTagField)
        {
            if (p.size() < 5)
                return false;
            PatchField f;
            f.offset = p[0] | (p[1] << 8);
            f.length = p[2] | (p[3] << 8);
            std::string nm;
            if (! readName (p, 4, nm))
                return false;
            fieldMap[nm] = f;
        }
        else if (r.tag == kTagBlock)
        {
            if (p.size() < 6)
                return false;
            BlockInfo b;
            b.id = p[0];
            b.flags = p[1];
            b.per = p[2];
            b.ninst = p[3];
            b.nctl = p[4];
            if (! readName (p, 5, b.name))
                return false;
            byId[b.id] = b;
        }
        else if (r.tag == kTagCtrl)
        {
            if (p.size() < 10)
                return false;
            ParameterEntry e;
            e.addr = { p[0], p[1], p[2] };
            e.maxValue = p[3];
            e.defValue = p[4];
            e.kind = p[5];
            e.flags = p[6];
            e.patchOffset = p[7] | (p[8] << 8);
            if (! readName (p, 9, e.name))
                return false;
            entries.push_back (std::move (e));
        }
        // Any other tag is from a newer instrument and is skipped by its own
        // length, which is the whole reason the records carry one.
    }

    if (entries.empty())
        return false;

    for (auto& kv : byId)
        blockList.push_back (kv.second);
    for (auto& e : entries)
    {
        const auto* b = block (e.addr.block);
        if (b != nullptr)
            e.blockName = b->name;
    }
    for (auto& b : blockList)
        for (const auto& e : entries)
            if (e.addr.block == b.id && e.isDynamic())
            {
                b.hasDynamicControls = true;
                break;
            }

    // THE Q8 FRACTION. The firmware states the rule rather than sending a
    // second offset: fine[] mirrors p[], so a voice control's fraction is at
    // fine.off + (ctrl.off - p.off). Applied only to controls that really are
    // inside p[]; a global has no fraction and must not be given one.
    const auto* pf = field ("p");
    const auto* ff = field ("fine");
    if (pf != nullptr && ff != nullptr && ff->length >= pf->length)
    {
        for (auto& e : entries)
        {
            const int d = e.patchOffset - pf->offset;
            if (d >= 0 && d < pf->length)
                e.fineOffset = ff->offset + d;
        }
    }

    raw = stream;
    built = true;
    authoritative = true;
    indexEverything();

    // Every control must land on a byte the image actually has, and no two
    // may claim the same one. A directory that fails this would write a
    // parameter into another parameter's byte.
    if (static_cast<int> (addrToIndex.size()) != static_cast<int> (entries.size()))
    {
        clear();
        return false;
    }
    return true;
}

int ParameterDirectory::mergeDescriptors (const std::vector<uint8_t>& stream, bool& rejected)
{
    rejected = false;
    std::vector<Record> recs;
    if (! built || ! splitRecords (stream, recs))
    {
        rejected = true;
        return 0;
    }

    int renamed = 0;
    for (const auto& r : recs)
    {
        if (r.tag != kTagCtrl)
            continue;                       // blocks and fields cannot have moved
        const auto& p = r.payload;
        if (p.size() < 10)
        {
            rejected = true;
            return renamed;
        }
        const Address a { p[0], p[1], p[2] };
        const int i = indexForAddress (a);
        if (i < 0)
        {
            rejected = true;                // a triple this directory does not have
            return renamed;
        }
        auto& e = entries[static_cast<size_t> (i)];
        const int off = p[7] | (p[8] << 8);
        // THE INVARIANTS. A re-walk may change a label; it may not move a
        // parameter's byte or its range. If it does, the directory and the
        // device no longer agree about what is where, and merging would hide
        // that behind a new name.
        if (off != e.patchOffset || p[3] != e.maxValue)
        {
            rejected = true;
            return renamed;
        }
        std::string nm;
        if (! readName (p, 9, nm))
        {
            rejected = true;
            return renamed;
        }
        if (nm != e.name || p[6] != e.flags)
            ++renamed;
        e.name = std::move (nm);
        e.kind = p[5];
        e.flags = p[6];
        e.defValue = p[4];
    }
    return renamed;
}

bool ParameterDirectory::buildFromInfo (const DeviceInfo& info)
{
    clear();
    if (! info.layoutAgrees())
        return false;

    nfo = info;
    const int nv = info.voices, np = info.params, ng = info.globals;

    // Positional only, and only over the bytes a triple would have named --
    // the voice parameters and the globals. Not the magic, the notes or the
    // gates: nothing addresses those and publishing them would invent a
    // parameter the device has no way to set.
    auto add = [&] (int off, std::string name, int maxV)
    {
        ParameterEntry e;
        e.patchOffset = off;
        e.name = std::move (name);
        e.maxValue = maxV;
        entries.push_back (std::move (e));
    };

    for (int v = 0; v < nv; ++v)
        for (int i = 0; i < np; ++i)
            add (info.offsetParam() + v * np + i, fmt ("V%d P%02d", v + 1, i), 255);
    for (int g = 0; g < ng; ++g)
        add (info.offsetGlobal() + g, fmt ("G%03d", g), 255);

    built = true;
    authoritative = false;      // positional names, no addresses
    indexEverything();
    return true;
}

void ParameterDirectory::indexEverything()
{
    addrToIndex.clear();
    const int n = nfo.bytes > 0 ? nfo.bytes : 0;
    offsetToIndex.assign (static_cast<size_t> (n), -1);
    offsetIsFine.assign (static_cast<size_t> (n), 0);

    for (int i = 0; i < static_cast<int> (entries.size()); ++i)
    {
        const auto& e = entries[static_cast<size_t> (i)];
        if (authoritative)
            addrToIndex[e.addr.toInt()] = i;
        if (e.patchOffset >= 0 && e.patchOffset < n && offsetToIndex[static_cast<size_t> (e.patchOffset)] < 0)
            offsetToIndex[static_cast<size_t> (e.patchOffset)] = i;
        if (e.fineOffset >= 0 && e.fineOffset < n && offsetToIndex[static_cast<size_t> (e.fineOffset)] < 0)
        {
            offsetToIndex[static_cast<size_t> (e.fineOffset)] = i;
            offsetIsFine[static_cast<size_t> (e.fineOffset)] = 1;
        }
    }
}

const BlockInfo* ParameterDirectory::block (int id) const
{
    for (const auto& b : blockList)
        if (b.id == id)
            return &b;
    return nullptr;
}

const PatchField* ParameterDirectory::field (const std::string& name) const
{
    auto it = fieldMap.find (name);
    return it == fieldMap.end() ? nullptr : &it->second;
}

int ParameterDirectory::indexForAddress (const Address& a) const
{
    auto it = addrToIndex.find (a.toInt());
    return it == addrToIndex.end() ? -1 : it->second;
}

int ParameterDirectory::indexForOffset (int off, bool* isFine) const
{
    if (isFine != nullptr)
        *isFine = false;
    if (! built || off < 0 || off >= static_cast<int> (offsetToIndex.size()))
        return -1;
    if (isFine != nullptr)
        *isFine = offsetIsFine[static_cast<size_t> (off)] != 0;
    return offsetToIndex[static_cast<size_t> (off)];
}

std::string ParameterDirectory::describeOffset (int off) const
{
    bool fine = false;
    const int i = indexForOffset (off, &fine);
    if (i >= 0)
    {
        const auto& e = entries[static_cast<size_t> (i)];
        const std::string base = authoritative ? e.displayName() : e.name;
        return fine ? base + " (fine)" : base;
    }

    // Not a control. The FIELD records say what it is instead -- the magic,
    // a note or a gate -- and saying so is better than printing a number.
    for (const auto& kv : fieldMap)
        if (off >= kv.second.offset && off < kv.second.offset + kv.second.length)
            return kv.second.length == 1
                       ? kv.first
                       : kv.first + "[" + std::to_string (off - kv.second.offset) + "]";
    return fmt ("offset %d", off);
}

} // namespace fm1
