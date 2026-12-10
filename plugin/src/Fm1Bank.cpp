// SPDX-License-Identifier: GPL-3.0-only
//
// The bank's reordering and its text format. See Fm1Bank.h for what a bank is
// and why it holds names rather than paths or bytes.

#include "Fm1Bank.h"

#include <cstdlib>
#include <sstream>

namespace fm1
{

void Bank::move (int from, int to)
{
    std::lock_guard<std::mutex> g (m);
    if (! isSlot (from) || ! isSlot (to) || from == to)
        return;

    const auto v = names[(size_t) from];
    if (from < to)
        for (int i = from; i < to; ++i)
            names[(size_t) i] = names[(size_t) i + 1];
    else
        for (int i = from; i > to; --i)
            names[(size_t) i] = names[(size_t) i - 1];
    names[(size_t) to] = v;
    // The array is fixed at kSlots, so unlike a remove+insert on a vector
    // this cannot shorten the bank and make PC 127 unreachable. That was a
    // real risk in the first version of this and is now impossible by type.
}

int Bank::firstEmpty() const
{
    std::lock_guard<std::mutex> g (m);
    for (int i = 0; i < kSlots; ++i)
        if (names[(size_t) i].empty())
            return i;
    return -1;
}

int Bank::filled() const
{
    std::lock_guard<std::mutex> g (m);
    int n = 0;
    for (int i = 0; i < kSlots; ++i)
        if (! names[(size_t) i].empty())
            ++n;
    return n;
}

std::string Bank::toText() const
{
    std::lock_guard<std::mutex> g (m);
    std::ostringstream out;
    out << "bank: " << bankName << "\n";
    for (int i = 0; i < kSlots; ++i)
        if (! names[(size_t) i].empty())
            out << i << "\t" << names[(size_t) i] << "\n";
    return out.str();
}

namespace
{
std::string trimmed (const std::string& s)
{
    const auto notSpace = [] (unsigned char c)
    { return c != ' ' && c != '\t' && c != '\r' && c != '\n'; };
    size_t a = 0, b = s.size();
    while (a < b && ! notSpace ((unsigned char) s[a]))      ++a;
    while (b > a && ! notSpace ((unsigned char) s[b - 1]))  --b;
    return s.substr (a, b - a);
}
} // namespace

bool Bank::fromText (const std::string& text)
{
    std::array<std::string, (size_t) kSlots> fresh {};
    std::string newName { "Bank 1" };
    bool sawAny = false;

    std::istringstream in (text);
    std::string raw;
    while (std::getline (in, raw))
    {
        // getline leaves the \r of a CRLF file on the end. A bank written on
        // Windows and read on anything else would otherwise end every patch
        // name with an invisible character and resolve to no file at all.
        if (! raw.empty() && raw.back() == '\r')
            raw.pop_back();
        if (raw.empty())
            continue;

        if (raw.rfind ("bank:", 0) == 0)
        {
            newName = trimmed (raw.substr (5));
            continue;
        }

        // "index<TAB>name". Split on the FIRST tab only: a patch name may
        // contain almost anything a filename may, and losing a name because
        // it had a tab in it would be a silent, unexplainable empty slot.
        const auto tab = raw.find ('\t');
        if (tab == std::string::npos || tab == 0)
            continue;                   // not a slot line; ignored, not fatal

        const int idx = std::atoi (raw.substr (0, tab).c_str());
        const auto nm = trimmed (raw.substr (tab + 1));
        if (! isSlot (idx) || nm.empty())
            continue;

        fresh[(size_t) idx] = nm;
        sawAny = true;
    }

    // UNKNOWN LINES ARE IGNORED, NOT REJECTED, exactly as the librarian's
    // sidecars treat them: a future field, or a line somebody typed into the
    // file by hand, must not make a bank unopenable in the middle of a set.
    {
        std::lock_guard<std::mutex> g (m);
        names = fresh;
        bankName = newName;
    }
    return sawAny;
}

} // namespace fm1
