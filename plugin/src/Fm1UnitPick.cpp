// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1UnitPick.h"

#include <algorithm>
#include <cctype>

namespace fm1
{

namespace
{
    std::string lower (std::string s)
    {
        for (auto& c : s)
            c = static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
        return s;
    }

    // Count how many of `seen` carry this UID. Used both to find a saved unit
    // and to notice that two instruments are claiming to be the same one.
    int countUid (const std::vector<UnitSeen>& seen, const std::string& uid)
    {
        int n = 0;
        for (const auto& u : seen)
            if (! u.uid.empty() && lower (u.uid) == lower (uid))
                ++n;
        return n;
    }

    int firstWithUid (const std::vector<UnitSeen>& seen, const std::string& uid)
    {
        for (size_t i = 0; i < seen.size(); ++i)
            if (! seen[i].uid.empty() && lower (seen[i].uid) == lower (uid))
                return static_cast<int> (i);
        return -1;
    }

    int countPort (const std::vector<UnitSeen>& seen, const std::string& portBase)
    {
        int n = 0;
        for (const auto& u : seen)
            if (lower (u.portBase) == lower (portBase))
                ++n;
        return n;
    }

    int firstWithPort (const std::vector<UnitSeen>& seen, const std::string& portBase)
    {
        for (size_t i = 0; i < seen.size(); ++i)
            if (lower (seen[i].portBase) == lower (portBase))
                return static_cast<int> (i);
        return -1;
    }

    // Every unit has a usable UID and no two share one. Only then is a UID
    // worth preferring over a name.
    bool uidsAreTrustworthy (const std::vector<UnitSeen>& seen)
    {
        for (const auto& u : seen)
            if (uidIsDegenerate (u.uid))
                return false;

        for (const auto& u : seen)
            if (countUid (seen, u.uid) > 1)
                return false;

        return true;
    }

    std::string nameList (const std::vector<UnitSeen>& seen)
    {
        std::string s;
        for (size_t i = 0; i < seen.size(); ++i)
        {
            if (i)
                s += i + 1 == seen.size() ? " and " : ", ";
            s += seen[i].portBase;
        }
        return s;
    }
}

std::string usbSerialFromUid (const uint8_t* uid)
{
    if (uid == nullptr)
        return {};

    // The same all-bytes-equal guard usb_serial_set makes before it writes a
    // descriptor, and platform.c before it remembers anything. A part with no
    // 0x4B answers all 0xFF or all 0x00 and reports no error, so this is the
    // only place the failure can be noticed.
    int i = 1;
    for (; i < 16 && uid[i] == uid[0]; ++i) {}
    if (i == 16)
        return {};

    static const char HEX[] = "0123456789ABCDEF";
    std::string s;
    s.reserve (24);

    // TWELVE BYTES, NOT SIXTEEN, and the first four XORed with the last four.
    // This is not a design decision being made here -- it is usb.c's, copied
    // so the two agree. See the header.
    for (int k = 0; k < 12; ++k)
    {
        const uint8_t b = static_cast<uint8_t> (uid[k] ^ (k < 4 ? uid[12 + k] : 0));
        s += HEX[(b >> 4) & 0x0F];
        s += HEX[b & 0x0F];
    }

    return s;
}

bool isExpectedUnit (const std::string& identity, const std::string& expected)
{
    auto trim = [] (std::string s)
    {
        const auto a = s.find_first_not_of (" \t\r\n");
        if (a == std::string::npos)
            return std::string();
        const auto b = s.find_last_not_of (" \t\r\n");
        return s.substr (a, b - a + 1);
    };

    const std::string got = lower (trim (identity));
    const std::string want = lower (trim (expected));

    // A unit that said nothing is not a unit that said the right thing.
    if (got.empty() || want.empty())
        return false;

    return got == want;
}

bool uidIsDegenerate (const std::string& uid)
{
    // Nothing to judge. Today's firmware reports no UID at all, so this is
    // the ordinary case rather than a fault.
    if (uid.empty())
        return true;

    // A UID shorter than this is not one. The flash part answers 16 bytes;
    // anything that arrives as two or three characters is a truncation or a
    // placeholder, and believing it would be worse than ignoring it.
    if (uid.size() < 8)
        return true;

    // ALL ONE CHARACTER IS THE FAILURE MODE THE PART DOES NOT REPORT. A chip
    // without the 0x4B command answers all 0xFF or all 0x00 and says nothing
    // about it, so the only way to notice is to look at the value.
    const std::string s = lower (uid);
    if (s.find_first_not_of (s[0]) == std::string::npos)
        return true;

    return false;
}

PickResult pickUnit (const std::vector<UnitSeen>& seen, const UnitChoice& saved)
{
    PickResult r;

    if (seen.empty())
    {
        r.kind = Pick::none;
        r.why  = saved.isEmpty()
                   ? "No MD-One is plugged in."
                   : "The MD-One this session uses is not plugged in, and no other is either.";
        return r;
    }

    const bool trustUids = uidsAreTrustworthy (seen);

    // Only worth complaining about when it would actually have mattered. One
    // unit with a bad UID binds fine on its own and nobody needs telling.
    r.uidUntrustworthy = ! trustUids && seen.size() > 1;

    // ---------------------------------------------------------------- saved
    if (! saved.isEmpty())
    {
        // THE UID IS THE ANSWER WHEN THERE IS ONE. It survives a replug, a
        // renamed port and a reflash, which is the whole reason to prefer it.
        if (! uidIsDegenerate (saved.uid) && trustUids)
        {
            const int i = firstWithUid (seen, saved.uid);
            if (i >= 0)
            {
                r.kind  = Pick::bind;
                r.index = i;
                r.why   = "Bound to the unit this session saved (" + seen[(size_t) i].portBase + ").";
                return r;
            }

            r.kind = Pick::savedMissing;
            r.why  = "The MD-One this session uses is not plugged in. "
                     + std::to_string (seen.size())
                     + (seen.size() == 1 ? " other MD-One is" : " other MD-Ones are")
                     + " connected (" + nameList (seen)
                     + "), and none of them is it. Nothing has been written. "
                       "Pick a unit if you meant to use a different one.";
            return r;
        }

        // NO USABLE UID, SO THE NAME, AND ONLY AMONG UNITS ALREADY PROVEN TO
        // BE MD-ONES. A name cannot say whose instrument this is -- that was
        // settled in the handshake -- but it can tell two of ours apart.
        if (! saved.portBase.empty())
        {
            const int n = countPort (seen, saved.portBase);

            if (n == 1)
            {
                r.kind  = Pick::bind;
                r.index = firstWithPort (seen, saved.portBase);
                r.why   = "Bound to " + saved.portBase + ", the unit this session saved.";
                if (r.uidUntrustworthy)
                    r.why += " Chosen by port name: the units did not report usable IDs.";
                return r;
            }

            if (n > 1)
            {
                r.kind = Pick::ambiguous;
                r.why  = std::to_string (n) + " instruments answer to \"" + saved.portBase
                       + "\" and none reports an ID that tells them apart. Pick one; "
                         "nothing has been written.";
                return r;
            }

            r.kind = Pick::savedMissing;
            r.why  = "The MD-One this session uses (" + saved.portBase
                   + ") is not plugged in. Connected instead: " + nameList (seen)
                   + ". Nothing has been written.";
            return r;
        }
    }

    // ------------------------------------------------------------ no saved
    // ONE INSTRUMENT, NO QUESTION. This is the ordinary case and it must stay
    // exactly as it was before any of this existed: plug in an MD-One and it
    // works, with nothing to configure.
    if (seen.size() == 1)
    {
        r.kind  = Pick::bind;
        r.index = 0;
        r.why   = "Bound to " + seen[0].portBase + ".";
        return r;
    }

    // MORE THAN ONE AND NOTHING SAVED. There is no right answer available, so
    // there is no answer. Binding to whichever enumerated first is how this
    // went wrong in the first place.
    r.kind = Pick::ambiguous;
    r.why  = std::to_string (seen.size()) + " MD-Ones are connected (" + nameList (seen)
           + "). Pick the one this session should use; nothing has been written.";

    if (r.uidUntrustworthy)
        r.why += " They are not reporting usable IDs, so they can only be told apart by "
                 "port name -- which moves when the cable does.";

    return r;
}

} // namespace fm1
