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
// WHAT MOVED, AND WHAT DID NOT. docs/PLUGIN_DESIGN.md Section 3 is the
// argument; this is its executable form. The device's menus are kept as the
// GROUPS -- their names, their contents and their within-group order, which
// is signal flow and is already right -- and the TABS are the plugin's own:
//
//   was                        is            why
//   -------------------------  ------------  ----------------------------
//   EDIT + ENV                 VOICE         the device separates the
//                                            amplitude envelope from the
//                                            modulation ones because a menu
//                                            key had to choose. 8 controls
//                                            x 3 voices do not earn a tab;
//                                            the amp contour belongs beside
//                                            the amp.
//   LFO + MENV                 MOD           two keys because a key selects
//                                            a PAGE. The plugin shows all
//                                            eight modulators at once, which
//                                            is how a drone's movement
//                                            actually gets set up.
//   LFO + MENV + MTX           MOD           AND THE MATRIX JOINS THEM, which
//                                            is step 6 and the bigger of the
//                                            two merges. A modulator and the
//                                            rows it drives are one object;
//                                            splitting them across two tabs
//                                            is menu diving performed with a
//                                            mouse, which is the exact
//                                            weakness the device is being
//                                            redesigned to remove. MATRIX is
//                                            gone as a tab -- the table is
//                                            the top half of MOD, above a
//                                            draggable splitter.
//   FX                         FX            unchanged.
//   MIX + GLO                  MIX           SPREAD and HAAS are stereo
//                                            image controls and belong in
//                                            the master strip beside MASTER
//                                            and OUT GAIN. A tab for two
//                                            controls is a tab that teaches
//                                            people to ignore the tab bar.
//
// PATCH (Section 5.1) is step 10 and has no rules here yet: it is a digest
// of pages that have to exist first. Device, Librarian, Telemetry and All
// are plugin utilities rather than instrument pages and belong behind the
// drawer (Section 3); they are added by the editor, not by this table.
//
// OTHER IS NOT IN THIS TABLE EITHER, on purpose. It is built by build()
// below out of whatever matched nothing, so it exists only when it has
// something in it -- which is Section 3's "a badge, not a tab" in the only
// form this file can express.
//
// THE SECTION COLUMN is Section 6's hue table. A group states which family
// it belongs to and the look and feel turns that into a wash, an edge and a
// caption colour; nothing here knows a colour.
// =========================================================================
constexpr LayoutRule kRules[] =
{
    // --- VOICE: the EDIT menu's pages, plus the amplitude envelope --------
    //
    // Group order is signal flow and is the device's own:
    // OSC -> PITCH -> FILTER 1 -> SLOTS -> FILTER 2 -> EQ -> AMP -> ROUTE,
    // with the envelope landing beside AMP, where it is wired.
    { "VOICE", "OSC",        "VOICE",  0,  5, sec::voice },   // BRAIDS page + DRIFT RATE
    { "VOICE", "PITCH",      "VOICE",  6,  8, sec::voice },
    { "VOICE", "FILTER 1",   "VOICE",  9, 12, sec::filter },
    { "VOICE", "FILTER 1",   "VOICE", 26, 26, sec::filter },  // F1 SLOPE, page 1's 4th knob
    { "VOICE", "SLOTS",      "SL",    -1, -1, sec::fx },
    { "VOICE", "FILTER 2",   "VOICE", 13, 16, sec::filter },
    { "VOICE", "FILTER 2",   "VOICE", 27, 27, sec::filter },
    { "VOICE", "EQ",         "EQ",    -1, -1, sec::filter },
    { "VOICE", "AMP",        "VOICE", 17, 17, sec::amp },     // DRIVE
    { "VOICE", "AMP",        "VOICE", 23, 25, sec::amp },     // LEVEL, PAN, MONO
    // THE ENV TAB, FOLDED IN. Two rules rather than one because they are two
    // device pages: the contour itself and the three shape controls that
    // Section 5.2 puts behind "advanced". Keeping them one group keeps them
    // one box of eight, which is two rows of four.
    { "VOICE", "AMP ENV",    "VOICE", 18, 22, sec::amp },     // A H D S R
    { "VOICE", "AMP ENV",    "VOICE", 28, 30, sec::amp },     // MODE ACRV RCRV
    { "VOICE", "ROUTE",      "OUT",   -1, -1, sec::mix },

    // --- MOD: the LFO and MENV menus AND the matrix, one page -------------
    //
    // The LFO and EN rules come first and so set the tab's hue: MOD is the
    // modulators' violet, because the chips are the thing the page is
    // navigated by. The table keeps the matrix magenta inside it.
    //
    // Three groups and three blocks, so no tab-wide selector can exist here
    // and none is wanted -- ModPage navigates by the 14-chip modulator strip,
    // which the device's own SOURCE enumeration supplies, and by the 32 rows.
    { "MOD",   "LFO",        "LFO",   -1, -1, sec::mod },
    { "MOD",   "MOD ENV",    "EN",    -1, -1, sec::mod },

    // THE MATRIX, on the same tab. SOURCE, TARGET and CURVE are enumerations
    // and are forced to drop-downs: TARGET has 140 members, so the range
    // alone would make it a knob and a knob is useless for choosing one of a
    // hundred and forty things. (ModPage draws its own widgets for all four
    // -- a chip, a hierarchical popup, a curve thumbnail and a centre-origin
    // bar -- but the Widget here is still what the rule says a generic page
    // would do with them, and OTHER would use it if a rule ever stopped
    // matching.)
    //
    // The group name is empty, which is what puts all 128 entries in ONE
    // group: the page splits them into rows by slot, and a group per slot
    // would be 32 boxes of four knobs, which is the wall of knobs the table
    // exists instead of.
    { "MOD",   "",           "MD",     0,  0, sec::matrix, Widget::combo },
    { "MOD",   "",           "MD",     1,  1, sec::matrix, Widget::combo },
    { "MOD",   "",           "MD",     2,  2, sec::matrix, Widget::combo },
    { "MOD",   "",           "MD",     3,  3, sec::matrix, Widget::slider },

    // --- FX ----------------------------------------------------------------
    { "FX",    "ROUTING",    "FX",     0,  8, sec::fx },      // TYPE + four cables
    { "FX",    "PARAMETERS", "FX",     9, 24, sec::fx },      // the 16 dynamic slots

    // --- MIX: four buses and the master strip GLOBAL dissolved into --------
    { "MIX",   "CHANNELS",   "MIX",   -1, -1, sec::mix },
    // THE WHOLE GLOBAL BLOCK, in the order the master strip reads rather than
    // the order the block is in: the two level controls, then the stereo
    // image pair. Three rules into one group, because control 3 was appended
    // to the device's table after 1 and 2 and a control index is a history of
    // what was added when, not a running order.
    //
    // There is no second home for MASTER and OUT GAIN now and so no need for
    // `shared` here: GLOBAL is gone as a tab, so the mix sum IS the global
    // strip. The first rule that wants them in two places at once is the
    // PATCH digest (Section 5.1, step 10) and that is what `shared` is for.
    { "MIX",   "SUM",        "GLOBAL", 0,  0, sec::mix },     // MASTER
    { "MIX",   "SUM",        "GLOBAL", 3,  3, sec::mix },     // OUT GAIN
    { "MIX",   "SUM",        "GLOBAL", 1,  2, sec::mix },     // SPREAD, HAAS
};

// The order tabs appear in. Section 3's five, minus the one that is not this
// file's to make: PATCH has no rules yet, and the utilities are the editor's.
//
// MATRIX IS GONE FROM THIS LIST because it is gone as a tab -- step 6 moved
// the table onto MOD, under the modulator strip and above a splitter. It is
// left out rather than left in and unused, so that a rule accidentally
// naming it would sort to the end and be visible rather than quietly
// re-creating the tab the merge removed.
//
// OTHER is last and is usually not there at all.
const char* const kTabOrder[] = { "PATCH", "VOICE", "MOD",
                                  "FX", "MIX", "OTHER" };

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

Section Layout::sectionForTab (const std::string& tabName)
{
    // The FIRST rule written for that tab, which is by construction the rule
    // that opens its first group -- so this and Tab::section are the same
    // answer reached from the two ends.
    for (const auto& r : kRules)
        if (tabName == r.tab)
            return r.section;
    return sec::none;
}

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
        Section section = sec::none;
    };
    std::vector<Slot> slots;

    // The section is the OPENING rule's: a group named twice is one group,
    // and two rules that disagreed about its hue would make the second one
    // silently useless. One box, one family.
    auto slotFor = [&] (const std::string& tab, const std::string& group,
                        Section section) -> Slot&
    {
        for (auto& s : slots)
            if (s.tab == tab && s.group == group)
                return s;
        slots.push_back ({ tab, group, {}, {}, section });
        return slots.back();
    };

    std::vector<char> placed (static_cast<size_t> (dir.size()), 0);

    for (const auto& r : kRules)
    {
        auto& s = slotFor (r.tab, r.group, r.section);
        for (int i = 0; i < dir.size(); ++i)
        {
            // FIRST MATCH WINS, unless the rule said out loud that it wants a
            // control someone else already took. See LayoutRule::shared --
            // the silent version of this check is what hid MASTER from the
            // GLOBAL tab for as long as a comment claimed it was there.
            if (placed[static_cast<size_t> (i)] && ! r.shared)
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
        auto& s = slotFor ("OTHER", dir[i].blockName.empty() ? "?" : dir[i].blockName,
                           sec::none);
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
        // The tab wears its first group's hue.
        if (t->groups.empty())
            t->section = s.section;

        Group g;
        g.name = s.group;
        g.entries = s.entries;
        g.widgets = s.widgets;
        g.section = s.section;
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
