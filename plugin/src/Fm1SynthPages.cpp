// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1SynthPages.h"

#include "Fm1LookAndFeel.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace fm1
{

using namespace juce;

// THE NINE static_asserts THAT USED TO BE HERE ARE GONE, and their absence is
// the point: `Section` had two spellings -- an opaque declaration with ordinal
// members in Fm1Layout.h and the real definition in Fm1LookAndFeel.h -- and
// this was the one translation unit that saw both, so it is where they were
// checked against each other. Fm1Section.h now holds the single definition
// both sides include, so `sec::voice == Section::voice` is a tautology and
// asserting it says nothing. There is nothing left to drift.

namespace
{
constexpr int kPad = metric::groupPadding;     // Section 6's 10 -> 8
constexpr int kTitleH = 20;
constexpr int kGap = 8;                        // between one group and the next

// The saturated top edge, and the only saturated thing a section hue is
// allowed to be (Section 6).
constexpr int kEdgeH = 2;

// Above this many controls a group gets a selector instead of showing every
// instance at once. Four mixer channels (8 controls) are a mixer and should
// all be visible; four LFOs (32) are not.
constexpr int kShowAllThreshold = 20;

// THE CELL-SIZE LADDER, and why a page has one at all.
//
// Section 6 specifies three rotary sizes -- L 56, M 40, S 28 -- on the
// argument that size encoding importance does more for 494 parameters than
// colour can. The same argument applies across PAGES: VOICE carries 62
// controls and MIX carries 12, and drawing both at the M cell leaves MIX as
// four knobs in the top-left corner of a 1440 px window with nothing under
// them. So a page takes the largest cell at which its own content still fits
// the window without scrolling, and the knobs on a sparse page are the ones
// that grow.
//
// It is a ladder of three and not a continuous scale on purpose: a knob that
// resized smoothly as the window was dragged would never be the same size
// twice, and the sizes are meant to MEAN something.
struct CellSize { int w, h; };
constexpr CellSize kCellLadder[] =
{
    { 132, 124 },                                   // MIX: twelve controls
    { 108, 100 },                                   // L -- a sparse page
    {  92,  86 },                                   // between the two
    { metric::cellWidth, metric::cellHeight },      // M -- Section 6's default
};

Font uiFont (float h, bool bold = false)
{
    return Font (FontOptions (h, bold ? Font::bold : Font::plain));
}
} // namespace

// ===========================================================================
// GroupBox
// ===========================================================================

GroupBox::GroupBox (const String& title, Section s, bool withSelector,
                    int instanceCount, const String& noun)
    : section (s)
{
    titleLabel.setText (title, dontSendNotification);
    titleLabel.setFont (sansFont (metric::groupTitleHeight, true));
    titleLabel.setColour (Label::textColourId, sectionCaption (s));
    addAndMakeVisible (titleLabel);

    if (withSelector && instanceCount > 1)
    {
        selector = std::make_unique<ComboBox>();
        for (int i = 0; i < instanceCount; ++i)
            selector->addItem (noun + String (i + 1), i + 1);
        selector->setSelectedId (1, dontSendNotification);
        selector->onChange = [this] { if (onInstanceChanged) onInstanceChanged(); };
        addAndMakeVisible (selector.get());
    }
}

// THE GRID A COUNT OF CONTROLS WANTS.
//
// Score = empty trailing cells + how far the width is from four. The first
// term is the one the owner's complaint is about -- a three-control group in a
// four-wide box wastes a cell, a fifteen-control group in a four-wide box
// wastes three and is a row taller than it needs to be -- and the second is
// what keeps the answer recognisable as the instrument's own four-knob row
// wherever the counts do not care. Ties go to the shorter box, then to the
// narrower one, which is why a group of three is 3x1 rather than 4x1.
int GroupBox::chooseColumns (int count, int cap)
{
    const int n = std::max (1, count);
    cap = std::max (1, std::min (cap, 6));

    int best = 1, bestScore = std::numeric_limits<int>::max(), bestRows = std::numeric_limits<int>::max();
    for (int c = 1; c <= cap; ++c)
    {
        const int rows = (n + c - 1) / c;
        const int score = (rows * c - n) + std::abs (c - 4);
        if (score < bestScore || (score == bestScore && rows < bestRows))
        {
            best = c;
            bestScore = score;
            bestRows = rows;
        }
    }
    return best;
}

void GroupBox::setContent (std::vector<std::unique_ptr<ParamControl>> controls,
                           std::vector<bool> demoted)
{
    cells.clear();
    demotedCells.clear();
    anyRotary = false;

    const auto hue = sectionHue (section);
    for (size_t k = 0; k < controls.size(); ++k)
    {
        auto& c = controls[k];
        addAndMakeVisible (c.get());
        anyRotary = anyRotary || c->hasRotary();

        // THE VALUE ARC IS THE SECTION'S HUE (Section 6's control table).
        // Applied here and not in ParamControl's constructor because a
        // control is built before it knows which group it landed in:
        // Fm1Controls.h stays the place a control is BUILT and this stays the
        // place it is PLACED. The default it overrides is the AMP blue, which
        // is what every arc in the window was before there were sections.
        for (auto* child : c->getChildren())
        {
            if (auto* sl = dynamic_cast<Slider*> (child))
            {
                sl->setColour (Slider::rotarySliderFillColourId, hue);
                sl->setColour (Slider::trackColourId, hue);
            }
        }

        // ORDER IS KEPT WITHIN EACH OF THE TWO RUNS. The inert controls an FX
        // channel reports are the slots past the end of what the loaded effect
        // uses, so in practice they are already the tail and nothing appears
        // to move; a firmware that interleaved them would still show every one
        // of them, in its own order, just small.
        if (k < demoted.size() && demoted[k])
            demotedCells.push_back (std::move (c));
        else
            cells.push_back (std::move (c));
    }

    regrid();
}

void GroupBox::setCellSize (int w, int h)
{
    if (w == cellW && h == cellH)
        return;
    cellW = std::max (40, w);
    cellH = std::max (36, h);
    regrid();
}

void GroupBox::setWidthLimit (int px)
{
    const int want = std::max (160, px);
    if (want == widthLimit)
        return;
    widthLimit = want;
    regrid();
}

void GroupBox::regrid()
{
    // A box of nothing but switches and drop-downs does not need the height a
    // rotary needs, so a routing table stays compact. (Caption 14 + a 22 px
    // combo + air is the floor.)
    gridW = cellW;
    gridH = anyRotary ? cellH : std::max (40, cellH * 11 / 20);

    // The demoted tail: three-quarters the width, and the height of a box with
    // no rotary in it, which is what a control you are being told not to look
    // at should cost.
    tinyW = std::max (48, cellW * 3 / 4);
    tinyH = std::max (38, cellH * 11 / 20);

    const int budget = std::max (gridW, widthLimit - 2 * kPad);

    columns = chooseColumns (static_cast<int> (cells.size()),
                             std::max (1, budget / gridW));
    gridRows = cells.empty() ? 0
             : (static_cast<int> (cells.size()) + columns - 1) / columns;

    // The tail fills the width the grid above it already took, so the box does
    // not grow sideways to hold the controls it is demoting.
    const int tailBudget = cells.empty() ? budget : columns * gridW;
    tinyColumns = std::max (1, std::min<int> (static_cast<int> (demotedCells.size()),
                                              std::max (1, tailBudget / tinyW)));
    tinyRows = demotedCells.empty() ? 0
             : (static_cast<int> (demotedCells.size()) + tinyColumns - 1) / tinyColumns;

    const int body = std::max ({ columns * gridW, tinyColumns * tinyW, 104 });
    wantW = body + 2 * kPad;
    wantH = kEdgeH + kTitleH + (selector != nullptr ? 26 : 0)
          + std::max (gridRows, cells.empty() && demotedCells.empty() ? 1 : 0) * gridH
          + (tinyRows > 0 ? 4 + tinyRows * tinyH : 0)
          + kPad;

    // NO resized() HERE. The page calls this once per trial arrangement while
    // it is choosing one; laying the controls out is the business of the pass
    // that places the box, and `packGroups` does it there.
}

void GroupBox::paint (Graphics& g)
{
    // THE WHOLE OF THE SECTION TINT. An 8 % wash over bg.group and a 2 px
    // fully saturated top edge -- no border, no rounded cage, no bevel. What
    // separates one group from the next is the gap between them (Section 2,
    // Valhalla); a rectangle drawn round each of them put every control in
    // the instrument in a cage, and the cages were the loudest thing on the
    // page.
    g.setColour (sectionWash (section));
    g.fillRect (getLocalBounds());
    g.setColour (sectionEdge (section));
    g.fillRect (0, 0, getWidth(), kEdgeH);
}

void GroupBox::resized()
{
    auto r = getLocalBounds().reduced (kPad, 0);
    r.removeFromTop (kEdgeH);
    titleLabel.setBounds (r.removeFromTop (kTitleH));
    if (selector != nullptr)
        selector->setBounds (r.removeFromTop (24).reduced (2, 1).withWidth (96));

    for (size_t i = 0; i < cells.size(); ++i)
    {
        const int col = static_cast<int> (i) % columns;
        const int row = static_cast<int> (i) / columns;
        cells[i]->setBounds (r.getX() + col * gridW, r.getY() + row * gridH,
                             gridW, gridH);
    }

    const int tailY = r.getY() + gridRows * gridH + (tinyRows > 0 ? 4 : 0);
    for (size_t i = 0; i < demotedCells.size(); ++i)
    {
        const int col = static_cast<int> (i) % tinyColumns;
        const int row = static_cast<int> (i) / tinyColumns;
        demotedCells[i]->setBounds (r.getX() + col * tinyW, tailY + row * tinyH,
                                    tinyW, tinyH);
    }
}

void GroupBox::refreshCaptions()
{
    for (auto& c : cells)
        c->refreshCaption();
    for (auto& c : demotedCells)
        c->refreshCaption();
}

// ===========================================================================
// SynthPage
// ===========================================================================

SynthPage::SynthPage (const Tab& t, const ParameterDirectory& d, ParameterLookup lk)
    : tab (t), dir (d), lookup (std::move (lk))
{
    title.setFont (uiFont (13.0f));
    title.setColour (Label::textColourId, Colours::grey);
    addAndMakeVisible (title);

    if (tab.perVoice && tab.voices > 1)
    {
        voiceSelector = std::make_unique<ComboBox>();
        for (int v = 0; v < tab.voices; ++v)
            voiceSelector->addItem ("VOICE " + String (v + 1), v + 1);
        voiceSelector->setSelectedId (1, dontSendNotification);
        voiceSelector->onChange = [this] { buildControls(); layOutGroups(); };
        addAndMakeVisible (voiceSelector.get());
    }
    if (tab.sharedInstance && tab.instances > 1)
    {
        instanceSelector = std::make_unique<ComboBox>();
        for (int v = 0; v < tab.instances; ++v)
            instanceSelector->addItem (String (tab.instanceNoun) + " " + String (v + 1), v + 1);
        instanceSelector->setSelectedId (1, dontSendNotification);
        instanceSelector->onChange = [this] { buildControls(); layOutGroups(); };
        addAndMakeVisible (instanceSelector.get());
    }

    viewport.setViewedComponent (&canvas, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    buildControls();
}

void SynthPage::buildControls()
{
    boxes.clear();
    canvas.removeAllChildren();

    const int voice = voiceSelector != nullptr ? voiceSelector->getSelectedId() - 1 : -1;
    const int inst = instanceSelector != nullptr ? instanceSelector->getSelectedId() - 1 : -1;

    int shown = 0;
    for (const auto& g : tab.groups)
    {
        // Which of this group's controls does the current selection reach?
        std::vector<int> filtered;
        std::vector<Widget> widgets;
        for (size_t k = 0; k < g.entries.size(); ++k)
        {
            const auto& e = dir[g.entries[k]];
            if (voice >= 0 && e.voice >= 0 && e.voice != voice)
                continue;
            if (inst >= 0 && e.sub != inst)
                continue;
            filtered.push_back (g.entries[k]);

            // A DYNAMIC SLOT'S WIDGET HAS TO FOLLOW THE LOADED TYPE, BECAUSE
            // EVERYTHING ELSE ABOUT IT ALREADY DOES.
            //
            // Layout::build resolves Widget::automatic ONCE, against the
            // directory as it stood when the tabs were built, and stores the
            // answer in g.widgets. That is right for every static control --
            // nothing about them moves -- and wrong for the 64 FX slots, whose
            // KIND is a property of the effect that happens to be loaded:
            //
            //     slot 2   REVERB ROOM   banded, 4 items   -> a drop-down
            //              DELAY TIME    0..127 ms         -> a knob
            //     slot 4   LP SLOPE      banded, 4 items   -> a drop-down
            //              REVERB DIFFUS 0..127 %          -> a knob
            //
            // rebuild() swaps in the new directory and re-runs this function,
            // so the names, the inert flags, the label sets and the value sets
            // all follow the new effect -- but g.widgets was never recomputed,
            // so each slot kept the widget the FIRST-SEEN effect gave it. A
            // ROOM drop-down stayed a drop-down over DELAY TIME, filled from an
            // entry that no longer has labels, which is a box with nothing in
            // it and no unit anywhere; and a SLOPE that should have become four
            // named items stayed a rotary sweeping 128 steps. Meanwhile the
            // inert flags DID move, so the demoted tail re-packed and the whole
            // group visibly shifted around the wrong widgets.
            //
            // Only entries the DEVICE flagged dynamic are re-resolved. No rule
            // in Fm1Layout.cpp assigns an FX slot a widget explicitly -- they
            // are all reached by the automatic "FX PARAMETERS" rule -- so this
            // overrides no deliberate choice, and the matrix's explicit combos
            // are untouched.
            const auto declared = k < g.widgets.size() ? g.widgets[k] : Widget::knob;
            widgets.push_back (e.isDynamic() ? Layout::automaticWidget (e) : declared);
        }
        if (filtered.empty())
            continue;

        // Does the group need a selector of its own? Only when it is still
        // carrying several instances after the tab's own filtering and there
        // are too many to show at once.
        int groupInstances = 1;
        for (int i : filtered)
            groupInstances = std::max (groupInstances, dir[i].sub + 1);
        const bool needsOwn = groupInstances > 1
                           && static_cast<int> (filtered.size()) > kShowAllThreshold;

        auto box = std::make_unique<GroupBox> (String (g.name), g.section, needsOwn,
                                               groupInstances, String (g.blockName) + " ");
        if (needsOwn)
            box->onInstanceChanged = [this] { buildControls(); layOutGroups(); };

        const int pick = needsOwn ? box->selectedInstance() : -1;
        std::vector<std::unique_ptr<ParamControl>> cells;
        std::vector<bool> demoted;
        for (size_t k = 0; k < filtered.size(); ++k)
        {
            const auto& e = dir[filtered[k]];
            if (pick >= 0 && e.sub != pick)
                continue;
            if (auto* p = lookup (e.addr))
            {
                cells.push_back (std::make_unique<ParamControl> (*p, e, widgets[k]));
                // The device's own word for it. An inert slot is published,
                // automatable and still drawn -- just small (see GroupBox).
                demoted.push_back (e.isInert());
                ++shown;
            }
        }
        if (cells.empty())
            continue;
        box->setContent (std::move (cells), std::move (demoted));
        canvas.addAndMakeVisible (box.get());
        boxes.push_back (std::move (box));
    }

    title.setText (String (shown) + " controls", dontSendNotification);
    layOutGroups();
}

// THE PACKER, and what was wrong with the one it replaces.
//
// Groups used to FLOW: left to right into shelves, each shelf as tall as its
// tallest member. A shelf holding a 15-control group and a 3-control group
// left the height of twelve controls as blank page under the short one, and
// the owner's first session named exactly that -- "FILTER 2 is a tall box that
// is two-thirds empty, AMP is a short wide one, and there are large dead gaps
// between them". The gaps were not in the groups. They were between them, and
// they were the shelves.
//
// This is a bottom-left skyline pack instead: every group is placed at the
// LOWEST position it fits in, leftmost among equals, so a short group drops
// into the hole under the short group above it rather than reserving the
// height of its tall neighbour. Declared order -- which is the device's own
// signal flow -- is still the order they are PLACED in, so the page still
// reads top-left to bottom-right; what changes is that nothing reserves space
// it does not use.
//
// Candidate x positions are 0 and the right edge of every group already
// placed, which is the standard result that a tight packing never needs an
// edge no rectangle supplies. With at most a couple of dozen groups this is a
// few hundred integer comparisons per layout.
long SynthPage::packGroups (int cellW, int cellH, int width, bool place,
                            int& outW, int& outH)
{
    std::vector<Rectangle<int>> placed;
    placed.reserve (boxes.size());
    outW = 0;
    outH = 0;
    long covered = 0;

    for (auto& b : boxes)
    {
        b->setWidthLimit (width);
        b->setCellSize (cellW, cellH);

        // A group always fits: setWidthLimit already capped its column count
        // against the budget, so the min below is a belt and not a brace.
        const int w = std::min (b->preferredWidth(), width);
        const int h = b->preferredHeight();

        int bestX = 0, bestY = std::numeric_limits<int>::max();
        auto consider = [&] (int x)
        {
            if (x + w > width)
                return;
            int y = 0;
            for (const auto& p : placed)
                if (p.getX() < x + w && x < p.getRight())
                    y = std::max (y, p.getBottom() + kGap);
            if (y < bestY || (y == bestY && x < bestX))
            {
                bestY = y;
                bestX = x;
            }
        };

        consider (0);                                  // always legal: w <= avail
        for (const auto& p : placed)
            consider (p.getRight() + kGap);

        if (bestY == std::numeric_limits<int>::max())
            bestY = 0;                                 // unreachable; not a crash

        if (place)
        {
            b->setBounds (bestX, bestY, w, h);
            b->resized();       // the grid may have changed under unchanged bounds
        }
        placed.push_back ({ bestX, bestY, w, h });
        covered += static_cast<long> (w) * h;
        outW = std::max (outW, bestX + w);
        outH = std::max (outH, bestY + h);
    }
    return covered;
}

void SynthPage::layOutGroups()
{
    const int avail = std::max (320, viewport.getWidth() - 16);
    const int viewH = std::max (160, viewport.getHeight());

    if (boxes.empty())
    {
        canvas.setSize (avail, 1);
        return;
    }

    // TWO LADDERS, AND THEY ARE ASKING TWO DIFFERENT QUESTIONS.
    //
    // HOW BIG A CELL: the largest at which this page's own content still fits
    // the window. A page with 62 controls takes the M cell and fills the
    // window; a page with 12 takes the biggest cell on the ladder and at least
    // fills more of it.
    //
    // HOW WIDE TO PACK INTO: not always the whole viewport. Six groups packed
    // across 1408 px put five small ones in a line and dropped the big one
    // underneath with two thirds of a page blank beside it -- the arrangement
    // was tight and the PAGE was not. Packing the same six into a narrower
    // column and centring the result turns that hole into margins, which is
    // what margins are. The width that leaves the least blank wins.
    const CellSize* bestCell = &kCellLadder[numElementsInArray (kCellLadder) - 1];
    int bestWidth = avail;
    long bestDead = 0;
    bool found = false;

    for (const auto& size : kCellLadder)
    {
        for (const int eighths : { 8, 7, 6, 5, 4 })
        {
            const int width = std::max (360, std::min (avail, avail * eighths / 8));
            int w = 0, h = 0;
            const long covered = packGroups (size.w, size.h, width, false, w, h);
            if (h > viewH)
                continue;
            const long dead = static_cast<long> (w) * h - covered;
            if (! found || dead < bestDead)
            {
                found = true;
                bestDead = dead;
                bestCell = &size;
                bestWidth = width;
            }
        }
        if (found)
            break;                  // the biggest cell that fits anywhere wins
    }

    int usedW = 0, usedH = 0;
    packGroups (bestCell->w, bestCell->h, found ? bestWidth : avail, true,
                usedW, usedH);

    // Centred when it does not fill the width, because a block of groups
    // hugging the left rail with a third of the window blank beside it reads
    // as a mistake, and a centred one reads as a panel.
    const int dx = std::max (0, (avail - usedW) / 2);
    if (dx > 0)
        for (auto& b : boxes)
            b->setBounds (b->getBounds().translated (dx, 0));

    canvas.setSize (avail, std::max (1, usedH));
}

void SynthPage::resized()
{
    auto r = getLocalBounds().reduced (8);
    auto top = r.removeFromTop (26);
    if (voiceSelector != nullptr)
    {
        voiceSelector->setBounds (top.removeFromLeft (110));
        top.removeFromLeft (8);
    }
    if (instanceSelector != nullptr)
    {
        instanceSelector->setBounds (top.removeFromLeft (110));
        top.removeFromLeft (8);
    }
    title.setBounds (top);
    r.removeFromTop (6);
    viewport.setBounds (r);
    layOutGroups();
}

void SynthPage::refreshCaptions()
{
    for (auto& b : boxes)
        b->refreshCaptions();
}

void SynthPage::rebuild (const ParameterDirectory& d)
{
    dir = d;
    buildControls();
}

} // namespace fm1
