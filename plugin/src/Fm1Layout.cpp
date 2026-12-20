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
//   EDIT + ENV                 VOICE         the device separates the VCA
//                                            envelope from the modulation
//                                            ones because a menu key had to
//                                            choose. 8 controls x 3 voices
//                                            do not earn a tab; the contour
//                                            belongs beside the amp it is
//                                            wired to.
//   LFO + MENV                 MOD           two keys because a key selects
//                                            a PAGE. The plugin shows all
//                                            eight modulators at once, which
//                                            is how a drone's movement
//                                            actually gets set up.
//   MTX                        MATRIX        ITS OWN TAB AGAIN. Step 6
//                                            merged it onto MOD; this is the
//                                            reversal, and the reason is the
//                                            screen rather than the
//                                            argument. A 32-row table, a
//                                            14-chip strip and a full
//                                            modulator editor stacked on one
//                                            page left all three cramped --
//                                            the matrix lost the width its
//                                            rows need and the editor lost
//                                            the height its drawing needs.
//                                            What the merge was actually for
//                                            -- click a row's source and
//                                            land on that modulator -- is a
//                                            navigation gesture and does not
//                                            need the two to share a tab.
//   FX                         FX            unchanged as a tab; its routing
//                                            is four CABLE boxes now rather
//                                            than one nine-control box that
//                                            wrapped each TO/SEND pair
//                                            across a row break.
//   MIX + GLO                  MIX           SPREAD and HAAS are stereo
//                                            image controls and belong in
//                                            the master strip beside MASTER
//                                            and OUT GAIN. A tab for two
//                                            controls is a tab that teaches
//                                            people to ignore the tab bar.
//
// A GROUP IS A SET, AND A SET THAT REPEATS IS NAMED. The first version of
// this table made a group out of a device PAGE, which was right for the
// pages that are one set of controls and wrong for every block whose
// instances repeat: three EQ bands, four mixer channels, four output cables,
// four FX cables. Those arrived as one box of 15, 8, 8 and 9, flowed into a
// grid four wide, and the set boundaries fell wherever four happened to land
// -- so the EQ read MODE FREQ GAIN RES | MIX MODE FREQ GAIN, and MIX read
// LVL PAN LVL PAN with nothing saying which channel was which, because the
// caption strips the instance prefix the device's own label carries.
//
// So: ONE BOX PER SET, AND THE BOX CARRIES THE NUMBER. Where the set is an
// INSTANCE of a block, `splitByInstance` does it from the descriptor (EQ,
// MIX, the voice's output cables). Where the set is a RUN OF CONTROL INDICES
// inside one instance, ordinary rules do it (an FX channel's four cables).
// Either way the rules still key only on block name and control index.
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

    // THE EQ, ONE BOX PER BAND. This single line is the fix for the worst
    // group on the page. The block is voice-major with three bands per voice,
    // so `sub` IS the band; splitByInstance turns the one box of fifteen into
    // EQ BAND 1 / 2 / 3, five controls each -- MODE FREQ GAIN RES MIX, one
    // set per box, in the device's own order. Nothing here says "three".
    { "VOICE", "EQ BAND",    "EQ",    -1, -1, sec::filter, Widget::automatic, true },

    // THE VCA, WHICH IS WHAT THIS ENVELOPE IS CALLED EVERYWHERE ELSE.
    //
    // It was "AMP ENV" here while the device, the matrix target list and the
    // modulator source list all call it the VCA -- a matrix row reads
    // "VCA2 ATK" and there was no box anywhere in the plugin with VCA
    // written on it to go and find. The source chip on MOD made that worse
    // by implying the VCA is a global modulator like an LFO, which it is
    // not: there is one per voice and its five controls are VOICE controls
    // 18..22, right here. One word closes the loop -- the chip is a SOURCE,
    // and this is where the thing it is a source for is edited.
    //
    // TWO GROUPS, NOT ONE, and the split is the same disease as the EQ's in
    // miniature: eight controls four wide put RELEASE in a row with MODE,
    // ACRV and RCRV, so the contour's own five broke across the row boundary
    // and three advanced controls joined them. The contour is one set; the
    // curve controls Section 5.2 puts behind "advanced" are another.
    //
    // The envelope leads the amp because that is the order Section 5.2 draws
    // the strip in: the contour, its curves, then DRIVE / LEVEL / PAN / MONO
    // under it.
    { "VOICE", "VCA ENV",    "VOICE", 18, 22, sec::amp },     // A H D S R
    { "VOICE", "VCA CURVE",  "VOICE", 28, 30, sec::amp },     // MODE ACRV RCRV
    { "VOICE", "AMP",        "VOICE", 17, 17, sec::amp },     // DRIVE
    { "VOICE", "AMP",        "VOICE", 23, 25, sec::amp },     // LEVEL, PAN, MONO

    // THE VOICE'S FOUR OUTPUT CABLES, one box each. Two controls per cable
    // and the device labels them "OUT3 TO" / "OUT3 SEND", so the caption --
    // which drops the instance prefix -- read TO SEND TO SEND TO SEND TO
    // SEND down one box with no cable numbers anywhere. One box per cable
    // puts the number back, once.
    { "VOICE", "CABLE",      "OUT",   -1, -1, sec::mix, Widget::automatic, true },

    // --- MOD: the LFO and MENV menus, one page ----------------------------
    //
    // The matrix is NOT here any more; it is the MATRIX tab below. What is
    // here is the eight editable modulators, which the device split across
    // two keys because a key selects a page.
    //
    // Two groups and two blocks, so no tab-wide selector can exist here and
    // none is wanted -- "instance 2" means LFO2 in one group and EN2 in the
    // other, and a shared selector would silently tie them together.
    { "MOD",   "LFO",        "LFO",   -1, -1, sec::mod },
    { "MOD",   "MOD ENV",    "EN",    -1, -1, sec::mod },

    // --- MATRIX: the 32 routing slots, on their own tab again -------------
    //
    // SOURCE, TARGET and CURVE are enumerations and are forced to drop-downs:
    // TARGET has a hundred and forty members, so the range alone would make
    // it a knob and a knob is useless for choosing one of that many things.
    // (The matrix page draws its own widgets for all four -- a chip, a
    // hierarchical popup, a curve thumbnail and a centre-origin bar -- but
    // the Widget here is still what the rule says a generic page would do
    // with them, and OTHER would use it if a rule ever stopped matching.)
    //
    // The group name is empty, which is what puts every entry in ONE group:
    // the page splits them into rows by slot, and a group per slot would be
    // 32 boxes of four knobs, which is the wall of knobs the table exists
    // instead of. This is the one place splitByInstance would be exactly the
    // wrong answer, and the reason is worth stating: a matrix slot is not a
    // repeating SET OF CONTROLS a player reads as a unit, it is a ROW in a
    // table whose whole value is that you can scan down a column.
    { "MATRIX", "",          "MD",     0,  0, sec::matrix, Widget::combo },
    { "MATRIX", "",          "MD",     1,  1, sec::matrix, Widget::combo },
    { "MATRIX", "",          "MD",     2,  2, sec::matrix, Widget::combo },
    { "MATRIX", "",          "MD",     3,  3, sec::matrix, Widget::slider },

    // --- FX ----------------------------------------------------------------
    //
    // TYPE ON ITS OWN, because it is the control that renames sixteen others
    // and Section 5.4 wants it large and prominent rather than filing in
    // ahead of a cable as whichever knob the grid gave it.
    //
    // THEN ONE BOX PER CABLE. These are control INDICES within one FX
    // channel, not instances -- an instance here is a channel -- so they are
    // four ordinary rules rather than splitByInstance. Nine controls four
    // wide put TYPE, O1 TO, O1 SEND and O2 TO in the first row and O2 SEND
    // at the start of the second, so every TO/SEND pair after the first
    // broke across a row break. A cable is a destination and an amount and
    // is unreadable split up.
    { "FX",    "EFFECT",     "FX",     0,  0, sec::fx },      // TYPE
    { "FX",    "CABLE 1",    "FX",     1,  2, sec::fx },      // O1 TO, O1 SEND
    { "FX",    "CABLE 2",    "FX",     3,  4, sec::fx },
    { "FX",    "CABLE 3",    "FX",     5,  6, sec::fx },
    { "FX",    "CABLE 4",    "FX",     7,  8, sec::fx },
    { "FX",    "PARAMETERS", "FX",     9, 24, sec::fx },      // the 16 dynamic slots

    // --- MIX: four buses and the master strip GLOBAL dissolved into --------
    //
    // ONE BOX PER CHANNEL. Two controls each and the device labels them
    // "MIX1 LVL" / "MIX1 PAN", so a single box of eight read LVL PAN LVL PAN
    // LVL PAN LVL PAN -- four channels with no channel numbers on screen at
    // all. You could not tell MIX1 from MIX3.
    { "MIX",   "MIX",        "MIX",   -1, -1, sec::mix, Widget::automatic, true },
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

// The order tabs appear in. PATCH has no rules yet and the utilities are the
// editor's, so neither appears below until it earns one.
//
// MATRIX IS BACK, and it sits NEXT TO MOD rather than at the end. What the
// merge was right about is that a modulator and the rows it drives are one
// object; what it was wrong about is that one object has to be one tab. Two
// adjacent tabs cost one click and give each half the screen it needs.
//
// OTHER is last and is usually not there at all.
const char* const kTabOrder[] = { "PATCH", "VOICE", "MOD", "MATRIX",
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
    // A TWO-MEMBER BAND IS A SWITCH, even though its range is 0..127.
    //
    // SYNC is the case this exists for. An FX slot keeps the full range
    // whatever is loaded in it -- narrowing it to max 1 would change the
    // slot's range when the channel switched type and drag every
    // automation lane with it -- so the device says "two bands, OFF and
    // ON" instead, which fm1_enum.h calls display information rather than
    // a type change. A two-item drop-down would be an honest rendering of
    // that and a poor one: there is no third thing to choose, and the
    // owner asked for "a little graphic of a switch".
    //
    // BEFORE hasLabels(), which would otherwise claim it for a combo.
    //
    // The stock ButtonParameterAttachment is correct here without help:
    // it switches at normalised 0.5, which on a 0..127 parameter is value
    // 64 -- the same threshold fm1_fx_sync_on uses on the device -- and it
    // writes 0 or 127, both of which land squarely inside their band.
    if (e.isBanded() && e.bandFirsts.size() == 2)
        return Widget::toggle;
    // A CONTINUOUS SET IS A KNOB WITH WORDS ON IT, not a list of words.
    //
    // SPREAD is the case. Its 128 labels are fractions composed per knob
    // position, so hasLabels() is true and would claim it for a drop-down of
    // a hundred and twenty-eight items -- which is both unusable and a lie
    // about the control: a spread is swept, not chosen from a menu.
    //
    // BEFORE hasLabels(), for the same reason the two-member band is: the
    // general rule is right about everything except the case that carries a
    // flag saying so.
    //
    // The readout needs no help. Fm1Parameter::getText already prefers the
    // label set by index, which for a one-per-value set is the fraction, so
    // the knob prints `3/4` where it used to print `95`.
    if (e.isContinuous())
        return Widget::knob;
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
    //
    // RETURNS AN INDEX, NOT A REFERENCE, and that is not style. A
    // splitByInstance rule calls this once per matching control, so a new
    // group can be pushed in the middle of the walk -- and a reference held
    // across that push points into a vector that has moved. An index cannot.
    auto slotFor = [&] (const std::string& tab, const std::string& group,
                        Section section) -> size_t
    {
        for (size_t s = 0; s < slots.size(); ++s)
            if (slots[s].tab == tab && slots[s].group == group)
                return s;
        slots.push_back ({ tab, group, {}, {}, section });
        return slots.size() - 1;
    };

    std::vector<char> placed (static_cast<size_t> (dir.size()), 0);

    for (const auto& r : kRules)
    {
        const std::string stem = r.group;

        // A PLAIN RULE OPENS ITS GROUP BEFORE THE WALK, so the group takes
        // its place in the tab's order from where the RULE is written rather
        // than from which control happened to match first. A splitting rule
        // cannot: its groups do not exist until the instances that name them
        // do, and they come out in walk order, which is instance-major and
        // so is already band 1, band 2, band 3.
        if (! r.splitByInstance)
            slotFor (r.tab, stem, r.section);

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

            // THE GROUP'S NAME, and the only use this file makes of the
            // third byte of the address. `sub` is the instance within the
            // voice on a voice-major block and the plain instance otherwise,
            // so an EQ rule numbers bands and a MIX rule numbers channels
            // with the same line and neither is written down here.
            const size_t si = r.splitByInstance
                ? slotFor (r.tab, stem + " " + std::to_string (dir[i].sub + 1),
                           r.section)
                : slotFor (r.tab, stem, r.section);

            slots[si].entries.push_back (i);
            slots[si].widgets.push_back (r.widget == Widget::automatic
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
        const size_t si = slotFor ("OTHER",
                                   dir[i].blockName.empty() ? "?" : dir[i].blockName,
                                   sec::none);
        slots[si].entries.push_back (i);
        slots[si].widgets.push_back (automaticWidget (dir[i]));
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
        // HOW MANY INSTANCES, counted rather than inferred from the highest
        // one seen. `max(sub) + 1` was the same answer only while every
        // group held a dense run from zero; a group that holds EQ band three
        // alone holds ONE instance and must say so, or a page would offer it
        // a three-way selector for a box with one band in it.
        std::vector<int> subs;
        bool one = true;
        for (int i : s.entries)
        {
            if (g.blockName.empty())
                g.blockName = dir[i].blockName;
            else if (g.blockName != dir[i].blockName)
                one = false;
            if (std::find (subs.begin(), subs.end(), dir[i].sub) == subs.end())
                subs.push_back (dir[i].sub);
        }
        if (! one)
            g.blockName.clear();
        g.instances = std::max (1, static_cast<int> (subs.size()));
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
