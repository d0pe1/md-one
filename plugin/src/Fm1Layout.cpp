// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Layout.h"

#include <algorithm>

namespace fm1
{

namespace
{

// =========================================================================
// THE ARRANGEMENT. Everything about which control appears where is here.
//
// Read down the left column and it is the instrument's own menu list:
//
//   device menu        this tab      why
//   -----------------  ------------  --------------------------------------
//   EDIT               VOICE         the oscillator and its voice. The
//                                    device spreads it over eight pages of
//                                    four knobs; a plugin has room to show
//                                    the same eight groups at once.
//   LFO                LFO           the four LFOs.
//   ENV                ENV           the AMPLITUDE envelope. Kept separate
//                                    from the modulation envelopes for the
//                                    same reason the device keeps it:
//                                    what decides the menu is not whether it
//                                    is an envelope, it is whether it is
//                                    wired to the amplitude.
//   MENV               MENV          the four modulation envelopes.
//   FX                 FX            four channels, routing and 16 slots.
//   GLO                GLOBAL        what is left.
//   MIX                MIX           the four mixer channels and the sum.
//   MTX                MATRIX        32 slots x 4. Its own table.
//
// THE DEVICE CAUGHT UP WITH THIS FILE. This table used to carry a note
// against the LFO row reading "the device calls this menu LFO and then puts
// the four modulation envelopes in it; MOD is what it actually is" -- the
// plugin renaming a device menu because the device's own name for it was
// wrong. That has been fixed at the source: the instrument's panel has an
// LFO key and a separate MENV key now, so both ends use the same two names
// and neither has to translate. The device's MOD menu became MTX for the
// matching reason -- it holds the matrix and nothing else.
//
// The order below is the instrument's BUTTON order: its top row left to
// right, then the three menu keys on its bottom row. Somebody with the
// hardware in front of them reads the tabs in the order their thumbs
// already know.
//
// Groups inside a tab are the device's PAGES, in the device's order, so
// somebody who knows the instrument finds things where they expect them.
// =========================================================================
constexpr LayoutRule kRules[] =
{
    // --- VOICE: the EDIT menu's eight pages -----------------------------
    { "VOICE", "OSC",        "VOICE",  0,  5 },   // BRAIDS page + DRIFT RATE
    { "VOICE", "PITCH",      "VOICE",  6,  8 },
    { "VOICE", "FILTER 1",   "VOICE",  9, 12 },
    { "VOICE", "FILTER 1",   "VOICE", 26, 26 },   // F1 SLOPE, page 1's 4th knob
    { "VOICE", "SLOTS",      "SL",    -1, -1 },
    { "VOICE", "FILTER 2",   "VOICE", 13, 16 },
    { "VOICE", "FILTER 2",   "VOICE", 27, 27 },
    { "VOICE", "EQ",         "EQ",    -1, -1 },
    { "VOICE", "AMP",        "VOICE", 17, 17 },   // DRIVE
    { "VOICE", "AMP",        "VOICE", 23, 25 },   // LEVEL, PAN, MONO
    { "VOICE", "ROUTE",      "OUT",   -1, -1 },

    // --- ENV: the amplitude contour -------------------------------------
    { "ENV",   "ADSR",       "VOICE", 18, 22 },
    { "ENV",   "SHAPE",      "VOICE", 28, 30 },

    // --- LFO and MENV: two menus on the device, two tabs here -------------
    // These were one tab called MOD, because they were one menu on the
    // device and that menu's name was wrong. The instrument has separate
    // LFO and MENV keys now, so the translation this file used to perform
    // is gone and both ends say the same thing.
    { "LFO",   "LFO",        "LFO",   -1, -1 },
    { "MENV",  "ENVELOPE",   "EN",    -1, -1 },

    // --- MATRIX -----------------------------------------------------------
    // SOURCE, TARGET and CURVE are enumerations and are forced to drop-downs:
    // TARGET has 140 members, so the range alone would make it a knob and a
    // knob is useless for choosing one of a hundred and forty things.
    { "MATRIX", "",          "MD",     0,  0, Widget::combo },
    { "MATRIX", "",          "MD",     1,  1, Widget::combo },
    { "MATRIX", "",          "MD",     2,  2, Widget::combo },
    { "MATRIX", "",          "MD",     3,  3, Widget::slider },

    // --- FX ----------------------------------------------------------------
    { "FX",    "ROUTING",    "FX",     0,  8 },   // TYPE + four cables
    { "FX",    "PARAMETERS", "FX",     9, 24 },   // the 16 dynamic slots

    // --- MIX ---------------------------------------------------------------
    { "MIX",   "CHANNELS",   "MIX",   -1, -1 },
    // MASTER and OUT GAIN appear here AND on GLOBAL, exactly as they do on
    // the instrument: the device's own comment says OUT GAIN belongs on the
    // page that shows what the output is doing. One parameter, two widgets,
    // and the attachment keeps them in step.
    { "MIX",   "SUM",        "GLOBAL", 0,  0 },   // MASTER
    { "MIX",   "SUM",        "GLOBAL", 3,  3 },   // OUT GAIN

    // --- GLOBAL -------------------------------------------------------------
    { "GLOBAL", "GLOBAL",    "GLOBAL", 0,  2 },
};

// The order tabs appear in, which is the order the instrument's buttons are
// in rather than the order the rules happen to be written.
//
// THE PANEL, READ THE WAY A PLAYER READS IT -- its top row left to right,
// then the three menu keys on its bottom row:
//
//     EDIT   LFO    ENV    MENV   FX     GLO
//     SHIFT  PATCH  MIX    MTX    MUTE   HIT
//
// PATCH is not a tab: HOME and STORE are the device's overview and its save
// screen, and a plugin has the host's own title bar and the Librarian tab
// for both of those jobs. SHIFT, MUTE and HIT are not menus at all.
const char* const kTabOrder[] = { "VOICE", "LFO", "ENV", "MENV", "FX",
                                  "GLOBAL", "MIX", "MATRIX", "OTHER" };

bool matches (const LayoutRule& r, const ParameterEntry& e)
{
    if (e.blockName != r.block)
        return false;
    if (r.ctlFrom < 0)
        return true;
    return e.addr.control >= r.ctlFrom && e.addr.control <= r.ctlTo;
}

int tabRank (const std::string& name)
{
    for (int i = 0; i < static_cast<int> (sizeof kTabOrder / sizeof kTabOrder[0]); ++i)
        if (name == kTabOrder[i])
            return i;
    return 100;
}

} // namespace

Widget Layout::automaticWidget (const ParameterEntry& e)
{
    // Decided from the DEVICE'S OWN numbers, with no table of parameter
    // meanings anywhere in it.
    //
    //   max == 1        ->  a switch. There are sixteen of these, and a
    //                       switch is what they are whether or not the
    //                       device has words for the two positions -- when
    //                       it does, the switch shows them ("SHELF" /
    //                       "HIGHPASS" on an EQ band), so nothing is lost by
    //                       not making it a two-item drop-down.
    //   labels present  ->  a drop-down, because labels prove it is an
    //                       enumeration however wide its range is. This is
    //                       what turns SHAPE's 48 Braids waveforms from a
    //                       knob into a named list.
    //   max <= 24       ->  a drop-down. A control with a handful of
    //                       reachable values is chosen, not swept, and a
    //                       knob with nine detents is a worse way to pick
    //                       one of nine than a list is.
    //   otherwise       ->  a rotary with a typable value box.
    //
    // The 24 is a judgement, and it is the only number in this file that is
    // not the device's. It sits above every selector this firmware has (the
    // widest is FX TYPE and OUT TO at ten) and below every sweepable range
    // (the narrowest is DETUNE at a hundred and one).
    if (e.maxValue == 1)
        return Widget::toggle;
    if (e.hasLabels())
        return Widget::combo;
    if (e.maxValue <= 24)
        return Widget::combo;
    return Widget::knob;
}

void Layout::build (const ParameterDirectory& dir)
{
    tabList.clear();
    unplaced = 0;
    if (! dir.isBuilt() || ! dir.isAuthoritative())
        return;

    // Pass one: place every control, in rule order so a tab's groups come
    // out in the order the rules declare them.
    struct Slot
    {
        std::string tab, group;
        std::vector<int> entries;
        std::vector<Widget> widgets;
    };
    std::vector<Slot> slots;

    auto slotFor = [&] (const std::string& tab, const std::string& group) -> Slot&
    {
        for (auto& s : slots)
            if (s.tab == tab && s.group == group)
                return s;
        slots.push_back ({ tab, group, {}, {} });
        return slots.back();
    };

    std::vector<char> placed (static_cast<size_t> (dir.size()), 0);

    for (const auto& r : kRules)
    {
        auto& s = slotFor (r.tab, r.group);
        for (int i = 0; i < dir.size(); ++i)
        {
            if (placed[static_cast<size_t> (i)])
                continue;
            if (! matches (r, dir[i]))
                continue;
            s.entries.push_back (i);
            s.widgets.push_back (r.widget == Widget::automatic
                                     ? automaticWidget (dir[i]) : r.widget);
            placed[static_cast<size_t> (i)] = 1;
        }
    }

    // Anything no rule claimed. Not dropped, not guessed at: shown under its
    // block's name so a firmware that grew a control is visible rather than
    // silently missing one.
    for (int i = 0; i < dir.size(); ++i)
    {
        if (placed[static_cast<size_t> (i)])
            continue;
        ++unplaced;
        auto& s = slotFor ("OTHER", dir[i].blockName.empty() ? "?" : dir[i].blockName);
        s.entries.push_back (i);
        s.widgets.push_back (automaticWidget (dir[i]));
    }

    // Pass two: slots into tabs.
    for (const auto& s : slots)
    {
        if (s.entries.empty())
            continue;
        Tab* t = nullptr;
        for (auto& existing : tabList)
            if (existing.name == s.tab)
            { t = &existing; break; }
        if (t == nullptr)
        {
            tabList.push_back ({});
            t = &tabList.back();
            t->name = s.tab;
        }
        Group g;
        g.name = s.group;
        g.entries = s.entries;
        g.widgets = s.widgets;
        int maxSub = 0;
        bool one = true;
        for (int i : s.entries)
        {
            if (g.blockName.empty())
                g.blockName = dir[i].blockName;
            else if (g.blockName != dir[i].blockName)
                one = false;
            maxSub = std::max (maxSub, dir[i].sub);
        }
        if (! one)
            g.blockName.clear();
        g.instances = maxSub + 1;
        t->groups.push_back (std::move (g));
    }

    // Pass three: what kind of selector each tab needs. DISCOVERED, never
    // declared -- a tab is per-voice because the controls on it belong to
    // voices, which is something the device said.
    for (auto& t : tabList)
    {
        int maxVoice = -1, maxSub = 0;
        bool allVoiced = true, anyMatrix = false, oneBlock = true;
        std::string theBlock;

        for (const auto& g : t.groups)
        {
            if (theBlock.empty())
                theBlock = g.blockName;
            if (g.blockName.empty() || g.blockName != theBlock)
                oneBlock = false;
            maxSub = std::max (maxSub, g.instances - 1);
            for (int i : g.entries)
            {
                const auto& e = dir[i];
                if (e.voice < 0)
                    allVoiced = false;
                else
                    maxVoice = std::max (maxVoice, e.voice);
                // The matrix is recognised by its SHAPE, not by its name: a
                // block with many instances of a few controls each, all on
                // one tab of its own.
                if (e.instancesInBlock >= 16)
                    anyMatrix = true;
            }
        }

        t.perVoice = allVoiced && maxVoice >= 0;
        t.voices = maxVoice + 1;
        t.isMatrix = anyMatrix;

        // ONE SELECTOR FOR THE WHOLE TAB when every group is drawn from the
        // same multi-instance block -- an FX channel is one channel whether
        // you are looking at its routing or its sixteen slots, and two
        // selectors that had to agree would be a bug waiting to happen.
        // Otherwise a group that needs one draws its own.
        if (! t.perVoice && ! t.isMatrix && oneBlock && maxSub > 0)
        {
            t.sharedInstance = true;
            t.instances = maxSub + 1;
            t.instanceNoun = theBlock;
        }
    }

    std::stable_sort (tabList.begin(), tabList.end(),
                      [] (const Tab& a, const Tab& b)
                      { return tabRank (a.name) < tabRank (b.name); });
}

} // namespace fm1
