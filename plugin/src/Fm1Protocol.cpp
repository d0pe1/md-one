// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Protocol.h"

namespace fm1
{

std::vector<uint8_t> pack7 (const uint8_t* data, size_t n)
{
    std::vector<uint8_t> out;
    out.reserve ((n * 8 + 6) / 7 + 1);
    uint32_t acc = 0;
    int nb = 0;
    for (size_t i = 0; i < n; ++i)
    {
        acc |= static_cast<uint32_t> (data[i]) << nb;
        nb += 8;
        while (nb >= 7)
        {
            out.push_back (static_cast<uint8_t> (acc & 0x7Fu));
            acc >>= 7;
            nb -= 7;
        }
    }
    if (nb)
        out.push_back (static_cast<uint8_t> (acc & 0x7Fu));
    return out;
}

std::vector<uint8_t> unpack7 (const uint8_t* data, size_t n)
{
    std::vector<uint8_t> out;
    out.reserve (n * 7 / 8 + 1);
    uint32_t acc = 0;
    int nb = 0;
    for (size_t i = 0; i < n; ++i)
    {
        acc |= static_cast<uint32_t> (data[i] & 0x7Fu) << nb;
        nb += 7;
        if (nb >= 8)
        {
            out.push_back (static_cast<uint8_t> (acc & 0xFFu));
            acc >>= 8;
            nb -= 8;
        }
    }
    return out;
}

uint16_t crc16 (const uint8_t* data, size_t n)
{
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i)
    {
        c = static_cast<uint16_t> (c ^ (static_cast<uint16_t> (data[i]) << 8));
        for (int b = 0; b < 8; ++b)
            c = static_cast<uint16_t> ((c & 0x8000u) ? ((c << 1) ^ 0x1021u) : (c << 1));
    }
    return c;
}

std::vector<uint8_t> buildFrame (uint8_t cmd, const uint8_t* body, size_t n)
{
    std::vector<uint8_t> out { kId0, kId1, kId2, cmd };
    if (n > 0 && body != nullptr)
    {
        auto packed = pack7 (body, n);
        out.insert (out.end(), packed.begin(), packed.end());
    }
    return out;
}

bool parseFrame (const uint8_t* sysex, size_t n, uint8_t& cmd, std::vector<uint8_t>& body)
{
    if (sysex == nullptr || n < 4)
        return false;
    if (sysex[0] != kId0 || sysex[1] != kId1 || sysex[2] != kId2)
        return false;
    cmd = sysex[3];
    body = unpack7 (sysex + 4, n - 4);
    return true;
}

DeviceInfo parseInfo (const std::vector<uint8_t>& b)
{
    DeviceInfo nfo;
    if (b.size() < 8)
        return nfo;
    nfo.valid   = true;
    nfo.proto   = b[0];
    nfo.magic   = b[1];
    nfo.voices  = b[2];
    nfo.params  = b[3];
    nfo.globals = b[4] | (b[5] << 8);
    nfo.bytes   = b[6] | (b[7] << 8);
    // APPENDED, never inserted. An 8-byte reply is a device from before the
    // parameter address and must not be made to look like one that has it.
    if (b.size() >= 10)
    {
        nfo.hasFeatures = true;
        nfo.features = b[8];
        nfo.blocks = b[9];
    }
    if (b.size() >= 12)
        nfo.descriptorRevision = b[10] | (b[11] << 8);
    // AND WHICH UNIT, appended the same way again. A reply that stops at 12
    // is a firmware from before 2026-12-13 and simply has no UID to give;
    // that is the ordinary case, not a fault, and the host falls back to
    // telling units apart by port name as it always did.
    if (b.size() >= 28)
    {
        // ALL ONE BYTE IS NOT AN IDENTITY. The firmware sends zeros when its
        // flash part does not answer the 0x4B read, and such a part also
        // answers all 0xFF without reporting an error. Believing either would
        // hand every unit the same "unique" ID, which is worse than none
        // because a host would then fold two units together while believing
        // it had told them apart.
        bool varies = false;
        for (size_t i = 0; i < 16; ++i)
        {
            nfo.uid[i] = b[12 + i];
            if (b[12 + i] != b[12])
                varies = true;
        }
        nfo.hasUid = varies;
    }
    return nfo;
}

const char* ackText (uint8_t code)
{
    switch (code)
    {
        case 0: return "ok";
        case 1: return "chunks arrived out of order";
        case 2: return "more bytes than the patch holds";
        case 3: return "the image did not check";
        case 4: return "the host and the firmware disagree about the patch";
        case 5: return "data without a begin";
        case 6: return "the triple names no parameter";
        default: return "unknown error code";
    }
}

std::vector<Delta> parseChange (const std::vector<uint8_t>& b)
{
    std::vector<Delta> out;
    size_t i = 0;
    while (i + 3 <= b.size())
    {
        Delta d;
        d.offset = b[i] | (b[i + 1] << 8);
        const size_t k = b[i + 2];
        i += 3;
        // A truncated run is a frame that did not survive the wire. Taking
        // what there is would write a short run as if it were complete and
        // leave the mirror quietly wrong, so stop instead.
        if (i + k > b.size())
            break;
        d.data.assign (b.begin() + static_cast<long> (i), b.begin() + static_cast<long> (i + k));
        i += k;
        out.push_back (std::move (d));
    }
    return out;
}

} // namespace fm1
