// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Value.h"

#include <algorithm>
#include <cctype>

namespace fm1
{

namespace
{

int64_t pow10i (int n)
{
    int64_t r = 1;
    for (int i = 0; i < n && i < 18; ++i)
        r *= 10;
    return r;
}

std::string lower (const std::string& s)
{
    std::string o = s;
    for (auto& c : o)
        c = static_cast<char> (std::tolower (static_cast<unsigned char> (c)));
    return o;
}

bool iequals (const std::string& a, const std::string& b)
{
    return a.size() == b.size() && lower (a) == lower (b);
}

std::string trim (const std::string& s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace (static_cast<unsigned char> (s[a])))
        ++a;
    while (b > a && std::isspace (static_cast<unsigned char> (s[b - 1])))
        --b;
    return s.substr (a, b - a);
}

// --- the unit ladder --------------------------------------------------------
//
// PRESENTATION, AND NOTHING ELSE. Every step here multiplies or divides the
// device's own number by a power of ten and renames the unit accordingly. No
// entry converts between dimensions, so nothing in this table can make a
// number say something the instrument did not.
//
// The device sends its unit already in display spelling and puts the fine
// resolution in `dec` instead: K_HZ is "Hz" with dec 3, so 1,046,500 is
// 1046.500 Hz. Nothing here invents a unit; it only moves the decimal point
// by three and renames accordingly when the number has outgrown its own
// prefix, which is what makes "1.05 kHz" and "45.5 s" possible at all.
//
// mHz, us and cs are not units fm1_quant.h sends. They are here because a
// PLAYER may type one, and the same table serves both directions.
//
// "mhz" IS MILLIHERTZ. Case is folded for a typed unit, so millihertz and
// megahertz collide; this instrument's fastest LFO is a few tens of hertz and
// its highest filter corner is 12.5 kHz, so megahertz is not a thing it can
// mean.
//
// ONE SPELLING IS TRANSLATED AND IT IS THE ONLY ONE: fm1_quant.h spells cents
// "C", which is the panel's seven-character column talking, and "-12 C" in a
// plugin reads as a temperature. It is shown "ct", the conventional musical
// abbreviation, and "C", "ct" and "cent(s)" are all accepted on the way back
// in. Every other unit the device sends is printed exactly as it sent it.

std::string displaySpelling (const std::string& unit)
{
    return unit == "C" ? std::string ("ct") : unit;
}

struct Display
{
    int64_t     v    = 0;
    int         dec  = 0;
    std::string unit;
};

Display ladder (int64_t v, int dec, const std::string& unit)
{
    Display d { v, dec, displaySpelling (unit) };
    std::string u = lower (d.unit);

    if (u == "mhz")                    { d.unit = "Hz"; d.dec += 3; u = "hz"; }
    else if (u == "us" || u == "\xC2\xB5s") { d.unit = "ms"; d.dec += 3; u = "ms"; }
    else if (u == "cs")                { d.v *= 10;     d.unit = "ms"; u = "ms"; }

    const int64_t one = pow10i (d.dec);
    const int64_t mag = d.v < 0 ? -d.v : d.v;

    if (u == "hz")
    {
        if (mag >= 1000 * one)         { d.unit = "kHz"; d.dec += 3; }
    }
    else if (u == "ms")
    {
        if (mag >= 1000 * one)         { d.unit = "s"; d.dec += 3; }
    }
    else if (u == "s")
    {
        if (mag != 0 && mag < one)     { d.v *= 1000; d.unit = "ms"; }
    }
    return d;
}

// Where a unit spelling sits on its dimension's ladder, as a power of ten
// above that dimension's smallest member. `dim` is 1 for frequency, 2 for
// time, 0 for "not on a ladder".
bool ladderPosition (const std::string& spelling, int& exp, int& dim)
{
    const auto u = lower (spelling);
    if (u == "mhz")  { exp = 0; dim = 1; return true; }
    if (u == "hz")   { exp = 3; dim = 1; return true; }
    if (u == "khz")  { exp = 6; dim = 1; return true; }
    if (u == "us" || u == "\xC2\xB5s") { exp = 0; dim = 2; return true; }
    if (u == "ms")   { exp = 3; dim = 2; return true; }
    if (u == "cs")   { exp = 4; dim = 2; return true; }
    if (u == "s" || u == "sec" || u == "secs") { exp = 6; dim = 2; return true; }
    // Cents: the device's "C", the conventional "ct", and the word itself.
    if (u == "c" || u == "ct" || u == "cent" || u == "cents")
    { exp = 0; dim = 3; return true; }
    exp = 0;
    dim = 0;
    return false;
}

// How many powers of ten a TYPED unit is above the set's canonical one.
bool unitOffset (const std::string& canonical, const std::string& typed, int& off)
{
    off = 0;
    if (iequals (canonical, typed) || iequals (displaySpelling (canonical), typed))
        return true;
    int ec = 0, dc = 0, et = 0, dt = 0;
    if (! ladderPosition (canonical, ec, dc) || ! ladderPosition (typed, et, dt))
        return false;
    if (dc != dt || dc == 0)
        return false;
    off = et - ec;
    return true;
}

bool looksLikeAUnit (char c)
{
    return std::isalpha (static_cast<unsigned char> (c)) != 0
        || c == '%'
        || static_cast<unsigned char> (c) > 127;    // the micro sign, a degree
}

} // namespace

// --- formatting -------------------------------------------------------------

std::string formatScaled (int64_t scaled, int decimals, const std::string& unit,
                          bool plus)
{
    if (decimals < 0)
        decimals = 0;
    const auto d = ladder (scaled, decimals, unit);

    const bool neg = d.v < 0;
    const int64_t a = neg ? -d.v : d.v;
    const int64_t one = pow10i (d.dec);
    const int64_t ip = a / one;

    int digits = 1;
    for (int64_t t = ip; t >= 10; t /= 10)
        ++digits;

    // THREE SIGNIFICANT FIGURES, because the value box is 68 x 16 pixels and
    // "1.2 kHz" has to fit in it beside its unit. Below one, three decimals,
    // so an LFO at 0.21 Hz does not round to nothing.
    int show = ip == 0 ? std::min (d.dec, 3)
                       : std::min (d.dec, std::max (0, 3 - digits));

    int64_t ri = 0, rf = 0;
    for (;;)
    {
        const int64_t scale = pow10i (d.dec - show);
        const int64_t r = (a + scale / 2) / scale;
        const int64_t sone = pow10i (show);
        ri = r / sone;
        rf = r % sone;
        // A value that rounds away to nothing is not legible, it is wrong.
        // Spend another decimal rather than print "0 Hz" for 0.04 Hz.
        if ((ri != 0 || rf != 0) || a == 0 || show >= d.dec)
            break;
        ++show;
    }

    std::string out;
    const bool zero = (ri == 0 && rf == 0);
    if (neg && ! zero)
        out += '-';
    else if (plus && ! neg && ! zero)
        out += '+';
    out += std::to_string (ri);

    if (show > 0 && rf != 0)
    {
        std::string f = std::to_string (rf);
        while (static_cast<int> (f.size()) < show)
            f.insert (f.begin(), '0');
        while (! f.empty() && f.back() == '0')
            f.pop_back();
        if (! f.empty())
        {
            out += '.';
            out += f;
        }
    }

    if (! d.unit.empty())
    {
        if (d.unit != "%")              // "47%", not "47 %"
            out += ' ';
        out += d.unit;
    }
    return out;
}

// --- parsing ----------------------------------------------------------------

bool parseScaled (const std::string& text, int decimals, const std::string& unit,
                  int64_t& scaled)
{
    if (decimals < 0)
        decimals = 0;

    size_t i = 0;
    while (i < text.size() && std::isspace (static_cast<unsigned char> (text[i])))
        ++i;

    bool neg = false;
    if (i < text.size() && (text[i] == '+' || text[i] == '-'))
        neg = text[i++] == '-';

    int64_t mant = 0;
    int frac = 0;
    bool anyDigit = false;
    auto digit = [&] (char c)
    {
        if (mant > 100000000000000LL)       // 1e14: nothing this instrument holds
            return false;
        mant = mant * 10 + (c - '0');
        anyDigit = true;
        return true;
    };

    while (i < text.size() && std::isdigit (static_cast<unsigned char> (text[i])))
        if (! digit (text[i++]))
            return false;

    if (i < text.size() && (text[i] == '.' || text[i] == ','))
    {
        ++i;
        while (i < text.size() && std::isdigit (static_cast<unsigned char> (text[i])))
        {
            if (frac < 9)
            {
                if (! digit (text[i]))
                    return false;
                ++frac;
            }
            ++i;
        }
    }
    if (! anyDigit)
        return false;

    while (i < text.size() && std::isspace (static_cast<unsigned char> (text[i])))
        ++i;
    std::string typed;
    while (i < text.size() && looksLikeAUnit (text[i]))
        typed += text[i++];

    int off = 0;
    if (! typed.empty() && ! unitOffset (unit, typed, off))
        return false;

    const int e = decimals + off - frac;
    int64_t v = mant;
    if (e > 0)
    {
        if (e > 15)
            return false;
        const int64_t m = pow10i (e);
        if (v != 0 && v > 4000000000000000LL / m)
            return false;
        v *= m;
    }
    else if (e < 0)
    {
        const int64_t s = pow10i (-e);
        v = (v + s / 2) / s;
    }

    scaled = neg ? -v : v;
    return true;
}

// --- ValueSet ---------------------------------------------------------------

bool ValueSet::isSigned() const
{
    if (signedValues)
        return true;
    // Also true of a set that never declared it but whose numbers say so --
    // which keeps this right whatever a firmware does with its `fmt` byte.
    for (int p = 0; p < size(); ++p)
        if (has (p) && values[static_cast<size_t> (p)] < 0)
            return true;
    return false;
}

std::string ValueSet::textFor (int pos) const
{
    if (! has (pos))
        return {};
    return formatScaled (values[static_cast<size_t> (pos)], decimals, unit, isSigned());
}

std::string ValueSet::rangeText() const
{
    int lo = -1, hi = -1;
    for (int p = 0; p < size(); ++p)
    {
        if (! has (p))
            continue;
        if (lo < 0 || values[static_cast<size_t> (p)] < values[static_cast<size_t> (lo)])
            lo = p;
        if (hi < 0 || values[static_cast<size_t> (p)] > values[static_cast<size_t> (hi)])
            hi = p;
    }
    if (lo < 0)
        return {};
    if (lo == hi)
        return textFor (lo);
    return textFor (lo) + " .. " + textFor (hi);
}

int ValueSet::nearest (int64_t scaled, bool& clamped) const
{
    clamped = false;
    int best = -1;
    int64_t bestD = 0, lo = 0, hi = 0;
    bool first = true;

    for (int p = 0; p < size(); ++p)
    {
        if (! has (p))
            continue;
        const int64_t v = values[static_cast<size_t> (p)];
        if (first)
        {
            lo = hi = v;
            first = false;
        }
        else
        {
            lo = std::min (lo, v);
            hi = std::max (hi, v);
        }
        const int64_t d = v > scaled ? v - scaled : scaled - v;
        if (best < 0 || d < bestD)
        {
            best = p;
            bestD = d;
        }
    }
    if (best < 0)
        return 0;
    clamped = scaled < lo || scaled > hi;
    return best;
}

int ValueSet::positionFor (const std::string& text, int near, bool& ok, bool& clamped) const
{
    ok = false;
    clamped = false;
    const auto t = trim (text);
    if (empty() || t.empty())
        return near;

    // THE RAW KNOB POSITION, kept reachable. Everything else in this file
    // reads and writes the real unit, so without this there would be no way
    // left to say "position 64" to a control that speaks hertz -- and the
    // uint8 is what the instrument, the patch file and the automation lane
    // all actually hold.
    if (t[0] == '#')
    {
        const auto n = trim (t.substr (1));
        bool any = false;
        int v = 0;
        for (char c : n)
        {
            if (! std::isdigit (static_cast<unsigned char> (c)))
                break;
            v = v * 10 + (c - '0');
            any = true;
            if (v > 100000)
                break;
        }
        if (! any)
            return near;
        ok = true;
        clamped = v >= size();
        return std::min (v, size() - 1);
    }

    // THE STRING THE BOX WAS SHOWING, matched first. Three significant
    // figures can give two adjacent positions the same text; snapping to the
    // arithmetically nearest one would then move the control every time a
    // host read a value out and wrote it back. Matching the text cannot.
    int best = -1;
    for (int p = 0; p < size(); ++p)
        if (has (p) && iequals (textFor (p), t))
            if (best < 0 || std::abs (p - near) < std::abs (best - near))
                best = p;
    if (best >= 0)
    {
        ok = true;
        return best;
    }

    // A BARE NUMBER MEANS WHAT THE BOX SAYS IT MEANS. Typing "1.5" into a box
    // reading "1.2 kHz" asks for 1.5 kHz, not for 1.5 Hz and not for knob
    // position 1. Anything else would make the box a thing you can read but
    // not edit.
    std::string probe = t;
    bool typedAUnit = false;
    for (char c : t)
        typedAUnit = typedAUnit || looksLikeAUnit (c);
    if (! typedAUnit)
    {
        const int ref = has (near) ? near : firstKnown();
        if (ref >= 0)
        {
            const auto d = ladder (values[static_cast<size_t> (ref)], decimals, unit);
            if (! d.unit.empty())
                probe += " " + d.unit;
        }
    }

    int64_t scaled = 0;
    if (! parseScaled (probe, decimals, unit, scaled))
        return near;

    ok = true;
    return nearest (scaled, clamped);
}

int ValueSet::firstKnown() const
{
    for (int p = 0; p < size(); ++p)
        if (has (p))
            return p;
    return -1;
}

} // namespace fm1
