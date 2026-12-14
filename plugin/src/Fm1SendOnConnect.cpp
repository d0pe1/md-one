// SPDX-License-Identifier: GPL-3.0-only
//
// The decision described in Fm1SendOnConnect.h. Reads two images, returns a
// verdict, touches nothing.

#include "Fm1SendOnConnect.h"

namespace fm1
{

namespace
{
std::string hex2 (uint8_t v)
{
    static const char* d = "0123456789ABCDEF";
    return std::string ("0x") + d[(v >> 4) & 0xF] + d[v & 0xF];
}
} // namespace

int countDifferingBytes (const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
{
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    int differ = 0;
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i])
            ++differ;
    // The tail only one of them has. A byte that exists on one side and not
    // the other is a disagreement about that offset, and counting it keeps
    // "0 differing" meaning "identical" rather than "identical as far as the
    // shorter one goes" -- which is the reading that would let a truncated
    // image look like a match.
    differ += static_cast<int> ((a.size() < b.size() ? b.size() - a.size()
                                                     : a.size() - b.size()));
    return differ;
}

int firstDifferingByte (const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
{
    const size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; ++i)
        if (a[i] != b[i])
            return static_cast<int> (i);
    // Equal over the overlap. If one is longer, the first offset they differ
    // at is where the shorter one stops.
    return a.size() == b.size() ? -1 : static_cast<int> (n);
}

ConnectSendResult decideSendOnConnect (const std::vector<uint8_t>& setPatch,
                                       const std::vector<uint8_t>& devicePatch,
                                       bool enabled)
{
    ConnectSendResult r;

    // THE SHIPPED DEFAULT, FIRST AND CHEAPEST. Everything below this line is
    // unreachable for a set that has not opted in, which is the property
    // worth being able to see at a glance.
    if (! enabled)
    {
        r.kind = ConnectSend::disabled;
        r.why  = "send on connect is off for this set; the instrument keeps what it holds";
        return r;
    }

    // THE SET BEFORE THE DEVICE, because the set's emptiness is a durable
    // fact about this session and an unread mirror is a passing one. Told
    // the other way round, a brand new set would report a transient fault on
    // every connect and never the real reason.
    if (setPatch.empty())
    {
        r.kind = ConnectSend::noSetPatch;
        r.why  = "send on connect is on, but this set carries no patch yet -- nothing to send";
        return r;
    }

    if (devicePatch.empty())
    {
        r.kind = ConnectSend::deviceNotRead;
        r.why  = "connected, but the instrument's patch has not been read yet; "
                 "nothing is sent until there is something to compare against";
        return r;
    }

    // THE INSTRUMENT DECIDES WHAT THE FORMAT IS. See the header: comparing
    // the set's patch against the bytes that just came off this instrument
    // means a reflash to a different patch layout is caught here without a
    // constant in this file that could fall behind the firmware.
    //
    // A LOAD WOULD CATCH THIS TOO -- doLoad checks size and magic before a
    // byte leaves -- but it would catch it after the backup had been written
    // and after a person had been told a send was happening. Refusing here
    // keeps the failure quiet, early and accurate.
    if (setPatch.size() != devicePatch.size())
    {
        r.kind = ConnectSend::wrongFormat;
        r.why  = "this set's patch is " + std::to_string (setPatch.size())
               + " bytes and the instrument's is " + std::to_string (devicePatch.size())
               + " -- the set was saved under a different firmware, so nothing was sent";
        return r;
    }

    if (setPatch[0] != devicePatch[0])
    {
        r.kind = ConnectSend::wrongFormat;
        r.why  = "this set's patch is magic " + hex2 (setPatch[0])
               + " and the instrument answers " + hex2 (devicePatch[0])
               + " -- a patch of the right length from another firmware is the "
                 "failure that loads cleanly and sounds wrong, so nothing was sent";
        return r;
    }

    r.bytesDiffer     = countDifferingBytes (setPatch, devicePatch);
    r.firstDifference = firstDifferingByte (setPatch, devicePatch);

    if (r.bytesDiffer == 0)
    {
        r.kind = ConnectSend::alreadyMatches;
        r.why  = "the instrument already holds this set's sound, byte for byte -- nothing sent";
        return r;
    }

    r.kind = ConnectSend::send;
    r.why  = "the instrument differs from this set in " + std::to_string (r.bytesDiffer)
           + " of " + std::to_string (setPatch.size()) + " bytes (first at "
           + std::to_string (r.firstDifference)
           + "); backing its buffer up and sending the set's patch";
    return r;
}

} // namespace fm1
