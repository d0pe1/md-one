// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1SynthPages.h"

#include <algorithm>

namespace fm1
{

using namespace juce;

namespace
{
constexpr int kCellW = 82;
constexpr int kPad = 10;
constexpr int kTitleH = 20;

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

GroupBox::GroupBox (const String& title, bool withSelector, int instanceCount,
                    const String& noun)
{
    titleLabel.setText (title, dontSendNotification);
    titleLabel.setFont (uiFont (12.0f, true));
    titleLabel.setColour (Label::textColourId, Colour (0xff7fb2d4));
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
    bool anyRotary = false;
    for (auto& c : cells)
    {
        addAndMakeVisible (c.get());
        anyRotary = anyRotary || c->hasRotary();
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
    return kTitleH + (selector != nullptr ? 26 : 0) + rows * cellHeight + kPad;
}

void GroupBox::paint (Graphics& g)
{
    g.setColour (Colour (0xff20252b));
    g.fillRoundedRectangle (getLocalBounds().toFloat(), 5.0f);
    g.setColour (Colour (0xff2e353d));
    g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (0.5f), 5.0f, 1.0f);
}

void GroupBox::resized()
{
    auto r = getLocalBounds().reduced (kPad / 2, 0);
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

        auto box = std::make_unique<GroupBox> (String (g.name), needsOwn, groupInstances,
                                               String (g.blockName) + " ");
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

// ===========================================================================
// MatrixPage
// ===========================================================================

class MatrixPage::Row final : public Component
{
public:
    Row (int slotNumber, std::vector<std::unique_ptr<ParamControl>> cs)
        : cells (std::move (cs))
    {
        slot.setText (String (slotNumber), dontSendNotification);
        slot.setFont (Font (FontOptions (Font::getDefaultMonospacedFontName(), 12.0f, Font::plain)));
        slot.setJustificationType (Justification::centredRight);
        slot.setColour (Label::textColourId, Colours::grey);
        addAndMakeVisible (slot);
        for (auto& c : cells)
            addAndMakeVisible (c.get());
    }

    void paint (Graphics& g) override
    {
        if ((getComponentID().getIntValue() & 1) == 0)
            g.fillAll (Colour (0x10ffffff));
    }

    void resized() override
    {
        auto r = getLocalBounds();
        slot.setBounds (r.removeFromLeft (34).reduced (2, 0));
        // SOURCE and TARGET get the room: they are the two that say what the
        // routing IS, and a target has 140 possible names.
        const int n = static_cast<int> (cells.size());
        const int wide = n >= 2 ? (r.getWidth() * 30) / 100 : r.getWidth();
        for (int i = 0; i < n; ++i)
        {
            const int w = (i < 2) ? wide : (r.getWidth() / std::max (1, n - 2));
            cells[static_cast<size_t> (i)]->setBounds (r.removeFromLeft (w).reduced (2, 1));
        }
    }

    void refreshCaptions()
    {
        for (auto& c : cells)
            c->refreshCaption();
    }

private:
    Label slot;
    std::vector<std::unique_ptr<ParamControl>> cells;
};

MatrixPage::MatrixPage (const Tab& t, const ParameterDirectory& d, ParameterLookup lk)
    : tab (t), dir (d), lookup (std::move (lk))
{
    header.setFont (uiFont (12.0f));
    header.setColour (Label::textColourId, Colours::grey);
    addAndMakeVisible (header);

    viewport.setViewedComponent (&canvas, false);
    viewport.setScrollBarsShown (true, false);
    addAndMakeVisible (viewport);

    build();
}

void MatrixPage::build()
{
    rows.clear();
    canvas.removeAllChildren();

    // Group the slots by instance. The entries arrive in walk order, which is
    // instance-major, but grouping explicitly means a firmware that reorders
    // the walk does not reorder the matrix.
    std::map<int, std::vector<std::pair<int, Widget>>> bySlot;
    for (const auto& g : tab.groups)
        for (size_t k = 0; k < g.entries.size(); ++k)
            bySlot[dir[g.entries[k]].sub].emplace_back (
                g.entries[k], k < g.widgets.size() ? g.widgets[k] : Widget::knob);

    int controls = 0;
    for (auto& kv : bySlot)
    {
        std::vector<std::unique_ptr<ParamControl>> cells;
        for (auto& pr : kv.second)
        {
            const auto& e = dir[pr.first];
            if (auto* p = lookup (e.addr))
            {
                cells.push_back (std::make_unique<ParamControl> (*p, e, pr.second));
                ++controls;
            }
        }
        if (cells.empty())
            continue;
        auto row = std::make_unique<Row> (kv.first + 1, std::move (cells));
        row->setComponentID (String (kv.first));
        canvas.addAndMakeVisible (row.get());
        rows.push_back (std::move (row));
    }

    header.setText (String ((int) rows.size()) + " slots, " + String (controls)
                        + " controls. Each row is one routing: source, target, "
                          "curve, amount.",
                    dontSendNotification);
    resized();
}

void MatrixPage::resized()
{
    auto r = getLocalBounds().reduced (8);
    header.setBounds (r.removeFromTop (20));
    r.removeFromTop (4);
    viewport.setBounds (r);

    const int w = std::max (480, viewport.getWidth() - 16);
    const int rowH = 46;
    canvas.setSize (w, std::max (1, static_cast<int> (rows.size())) * rowH);
    int y = 0;
    for (auto& row : rows)
    {
        row->setBounds (0, y, w, rowH);
        y += rowH;
    }
}

void MatrixPage::refreshCaptions()
{
    for (auto& r : rows)
        r->refreshCaptions();
}

void MatrixPage::rebuild (const ParameterDirectory& d)
{
    dir = d;
    build();
}

} // namespace fm1
