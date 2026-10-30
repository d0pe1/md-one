// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1SynthPages.h"

#include "Fm1LookAndFeel.h"

#include <algorithm>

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
constexpr int kCellW = 82;
constexpr int kPad = 10;
constexpr int kTitleH = 20;

// The saturated top edge, and the only saturated thing a section hue is
// allowed to be (Section 6).
constexpr int kEdgeH = 2;

// Above this many controls a group gets a selector instead of showing every
// instance at once. Four mixer channels (8 controls) are a mixer and should
// all be visible; four LFOs (32) are not.
constexpr int kShowAllThreshold = 20;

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

void GroupBox::setContent (std::vector<std::unique_ptr<ParamControl>> controls)
{
    cells = std::move (controls);
    const auto hue = sectionHue (section);
    bool anyRotary = false;
    for (auto& c : cells)
    {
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
    }
    // A box of nothing but switches and drop-downs does not need the height a
    // rotary needs, so a routing table stays compact.
    cellHeight = anyRotary ? 84 : 46;
    // FOUR TO A ROW, which is FM1_KNOBS -- a row here is a row of the
    // instrument's own knobs, and a page that was four knobs on the device is
    // one row here.
    columns = std::max (1, std::min<int> (4, static_cast<int> (cells.size())));
}

int GroupBox::preferredWidth() const
{
    return columns * kCellW + 2 * kPad;
}

int GroupBox::preferredHeight() const
{
    const int rows = cells.empty() ? 1
                   : (static_cast<int> (cells.size()) + columns - 1) / columns;
    return kEdgeH + kTitleH + (selector != nullptr ? 26 : 0) + rows * cellHeight + kPad;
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
    auto r = getLocalBounds().reduced (kPad / 2, 0);
    r.removeFromTop (kEdgeH);
    titleLabel.setBounds (r.removeFromTop (kTitleH));
    if (selector != nullptr)
        selector->setBounds (r.removeFromTop (24).reduced (2, 1).withWidth (96));

    int i = 0;
    for (auto& c : cells)
    {
        const int col = i % columns;
        const int row = i / columns;
        c->setBounds (r.getX() + col * kCellW, r.getY() + row * cellHeight,
                      kCellW, cellHeight);
        ++i;
    }
}

void GroupBox::refreshCaptions()
{
    for (auto& c : cells)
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
            widgets.push_back (k < g.widgets.size() ? g.widgets[k] : Widget::knob);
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
        for (size_t k = 0; k < filtered.size(); ++k)
        {
            const auto& e = dir[filtered[k]];
            if (pick >= 0 && e.sub != pick)
                continue;
            if (auto* p = lookup (e.addr))
            {
                cells.push_back (std::make_unique<ParamControl> (*p, e, widgets[k]));
                ++shown;
            }
        }
        if (cells.empty())
            continue;
        box->setContent (std::move (cells));
        canvas.addAndMakeVisible (box.get());
        boxes.push_back (std::move (box));
    }

    title.setText (String (shown) + " controls", dontSendNotification);
    layOutGroups();
}

void SynthPage::layOutGroups()
{
    // Flow left to right, wrapping. Groups keep their declared order, which
    // is the order the device's pages are in.
    const int avail = std::max (320, viewport.getWidth() - 16);
    int x = 0, y = 0, rowH = 0, widest = 0;

    for (auto& b : boxes)
    {
        const int w = b->preferredWidth(), h = b->preferredHeight();
        if (x > 0 && x + w > avail)
        {
            x = 0;
            y += rowH + 8;
            rowH = 0;
        }
        b->setBounds (x, y, w, h);
        x += w + 8;
        rowH = std::max (rowH, h);
        widest = std::max (widest, x);
    }
    canvas.setSize (std::max (avail, widest), y + rowH + 8);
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
