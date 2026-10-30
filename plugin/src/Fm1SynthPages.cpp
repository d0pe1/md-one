// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1SynthPages.h"

#include "Fm1LookAndFeel.h"
#include "Fm1ParamWidgets.h"

#include <algorithm>

namespace fm1
{

using namespace juce;

// ONE ENUM, TWO HEADERS, AND HERE IS WHERE THEY ARE MADE TO AGREE.
//
// Fm1Layout.h declares `Section` opaquely and spells its members as ordinals,
// because it is compiled into mdone_protocol, which has no JUCE in it and so
// cannot see Fm1LookAndFeel.h where the enum is defined. This translation
// unit sees both. If the hue table is ever reordered or has a member inserted
// into the middle of it, the build stops here rather than painting FILTER in
// the AMP blue and telling nobody.
static_assert (sec::none   == Section::none,   "Section ramp moved under Fm1Layout.h");
static_assert (sec::voice  == Section::voice,  "Section ramp moved under Fm1Layout.h");
static_assert (sec::filter == Section::filter, "Section ramp moved under Fm1Layout.h");
static_assert (sec::amp    == Section::amp,    "Section ramp moved under Fm1Layout.h");
static_assert (sec::mod    == Section::mod,    "Section ramp moved under Fm1Layout.h");
static_assert (sec::matrix == Section::matrix, "Section ramp moved under Fm1Layout.h");
static_assert (sec::fx     == Section::fx,     "Section ramp moved under Fm1Layout.h");
static_assert (sec::mix    == Section::mix,    "Section ramp moved under Fm1Layout.h");
static_assert (sec::device == Section::device, "Section ramp moved under Fm1Layout.h");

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

// ===========================================================================
// MatrixPage
// ===========================================================================

// THIRTY-TWO FIXED ADDRESSABLE SLOTS, drawn as a table that collapses its
// empty runs.
//
// THE INVARIANT FIRST, because everything else is subordinate to it: a row
// index IS a published VST3 parameter triple and a live automation lane in
// somebody's project. Rows never reorder, never compact, never sort. What
// collapses is the DISPLAY of a run of consecutive EMPTY slots into one
// spacer naming the range it stands for -- "07-32   26 free" -- and nothing
// the user did not ask for ever changes which slot a routing lives in. [+]
// fills the lowest slot of a run, [#] expands the run when a specific slot
// number is wanted (because automation already points at slot 17, say), and
// both are explicit requests.
//
// WHY RUN-COLLAPSE AND NOT PER-ROW COLLAPSE. The property that matters is not
// compactness: it is that THE WHOLE FILLED STATE IS VISIBLE AT ONCE REGARDLESS
// OF WHICH SLOTS WERE USED. Six routings in slots 1-6 and six in 3, 9, 14, 17,
// 28 and 31 take the same room, and both fit without scrolling. Uniform rows
// guarantee only that slot n sits at a predictable height, which is worth less
// than it looks because the number is printed on every row -- and [#] covers
// the one case where the position is what you are after.
//
// THE WIDGETS ARE BUILT ONCE and are never destroyed while the page lives, so
// collapsing is pure layout: no component is torn down under a mouse that is
// on it, and the device moving a source does not rebuild the table. rows[]
// holds, in this order, one routing row per slot, then one spacer per slot (a
// run cannot need more than that), then the breadcrumb line.

namespace
{
// The four controls of a slot, in the order the device's own knobs are in on
// PG_MOD: G_MD_SRC, G_MD_TGT, G_MD_CRV, G_MD_AMT. A routing then reads left to
// right the way it is spoken, and the plugin and the panel describe a row in
// the same sequence.
constexpr int kSrc = 0, kTgt = 1, kCrv = 2, kAmt = 3, kSlotControls = 4;

constexpr int kRowH = 28, kSpacerH = 20, kCrumbH = 18;

String addressTip (const ParameterEntry& e)
{
    return String (e.displayName()) + "\naddress " + String (e.addr.block) + "/"
         + String (e.addr.instance) + "/" + String (e.addr.control)
         + "   id " + String (paramStringId (e.addr))
         + "\n" + String (e.numSteps()) + " steps (0.." + String (e.maxValue) + ")";
}

// "V2 F1CUT" names the same control as "V2 F1 CUT": the matrix composes its
// target names from its own suffix tables, the descriptor spells the control
// with a space in it, and neither is wrong -- so the join is made on the
// letters rather than on the spelling.
String squash (const String& s)
{
    return s.removeCharacters (" ").toUpperCase();
}

// A control a firmware appended to a slot -- the ENABLE bit of Section 11,
// say. It is published and automatable; this table does not draw it, and the
// header says so rather than implying a slot is four bytes wide for ever.
int extraSlotControls (const Tab& t, const ParameterDirectory& d)
{
    int n = 0;
    for (const auto& g : t.groups)
        for (int idx : g.entries)
            if (d[idx].addr.control >= kSlotControls)
                ++n;
    return n;
}

void writeMatrixHeader (Label& header, int filled, int total, int extras)
{
    String t = "ROUTING      " + String (filled) + " of " + String (total) + " in use";
    if (extras > 0)
        t += "      (" + String (extras)
           + " slot controls beyond SOURCE/TARGET/CURVE/AMOUNT are published "
             "but not drawn here)";
    header.setText (t, dontSendNotification);
}
} // namespace

// One slot's four parameters, resolved. Outside the anonymous namespace
// because MatrixPage::Row takes one by reference.
struct SlotWiring
{
    Fm1Parameter*         p[kSlotControls] = { nullptr, nullptr, nullptr, nullptr };
    const ParameterEntry* e[kSlotControls] = { nullptr, nullptr, nullptr, nullptr };

    bool complete() const
    {
        for (int i = 0; i < kSlotControls; ++i)
            if (p[i] == nullptr || e[i] == nullptr)
                return false;
        return true;
    }
};

// One line of the table: a slot, a collapsed run of slots, or the breadcrumb.
// All three are one class because the page holds them in one vector and
// because a line is a line -- the differences are what it draws, not what it
// is.
class MatrixPage::Row final : public Component
{
public:
    enum class Kind { routing, spacer, breadcrumb };

    // --- a slot ----------------------------------------------------------
    Row (int slotNumber, const SlotWiring& w)
        : kind (Kind::routing), slotNo (slotNumber)
    {
        number.setText (String (slotNumber).paddedLeft ('0', 2), dontSendNotification);
        number.setFont (ui::mono (11.0f));
        number.setJustificationType (Justification::centredRight);
        number.setColour (Label::textColourId, ui::textDim);
        number.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (number);

        for (int i = 0; i < kSlotControls; ++i)
            params[i] = w.p[i];

        source = std::make_unique<ParamChoiceButton> (*w.p[kSrc], *w.e[kSrc], false,
                                                      ParamChoiceButton::Look::chip);
        source->setTooltip (addressTip (*w.e[kSrc]));
        source->onChosen = [this] { restyle(); announce(); };
        addAndMakeVisible (source.get());

        target = std::make_unique<ParamChoiceButton> (*w.p[kTgt], *w.e[kTgt], true,
                                                      ParamChoiceButton::Look::field);
        target->setTooltip (addressTip (*w.e[kTgt]));
        target->onChosen = [this] { announce(); };
        addAndMakeVisible (target.get());

        curve = std::make_unique<CurveThumb> (*w.p[kCrv], *w.e[kCrv]);
        addAndMakeVisible (curve.get());

        amount = std::make_unique<CentreBar> (*w.p[kAmt]);
        amount->setTooltip (addressTip (*w.e[kAmt])
                            + "\nbipolar about the device's own default -- "
                              "double-click to centre, shift-drag for fine");
        addAndMakeVisible (amount.get());

        // The signed number is its own label rather than part of the bar's
        // drawing, so the bar owns exactly the pixels the mouse maps onto.
        // It follows the slider rather than the 8 Hz refresh, because a number
        // that lagged a drag by a tenth of a second would be the one thing on
        // screen that was wrong.
        amountNumber.setFont (ui::mono (11.5f));
        amountNumber.setJustificationType (Justification::centredRight);
        amountNumber.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (amountNumber);
        amount->onValueChange = [this] { showAmount(); };

        amountAttach = std::make_unique<SliderParameterAttachment> (*w.p[kAmt], *amount, nullptr);
        showAmount();

        clearButton = std::make_unique<GlyphButton> (
            GlyphButton::Glyph::clear,
            "clear this routing -- source, target, curve and amount back to the "
            "device's own defaults. The slot stays where it is.");
        clearButton->onClick = [this] { clearRouting(); };
        addChildComponent (clearButton.get());

        collapseButton = std::make_unique<GlyphButton> (
            GlyphButton::Glyph::collapse, "fold this empty slot back into the run");
        collapseButton->onClick = [this] { pinnedFlag = false; announce(); };
        addChildComponent (collapseButton.get());

        filledFlag = ! source->isNone();
        restyle();
        watcher.owner = this;
        addMouseListener (&watcher, true);
    }

    // --- a collapsed run, or the breadcrumb -------------------------------
    explicit Row (Kind k) : kind (k)
    {
        if (kind != Kind::spacer)
            return;

        addRun = std::make_unique<GlyphButton> (
            GlyphButton::Glyph::add, "fill the lowest free slot in this run");
        addRun->onClick = [this] { if (onAdd) onAdd (runFirst, runLast); };
        addAndMakeVisible (addRun.get());

        expandRun = std::make_unique<GlyphButton> (
            GlyphButton::Glyph::expand,
            "show every slot in this run, for when the slot NUMBER is what you want");
        expandRun->onClick = [this] { if (onExpand) onExpand (runFirst, runLast); };
        addAndMakeVisible (expandRun.get());
    }

    ~Row() override { removeMouseListener (&watcher); }

    int  slotNumber() const { return slotNo; }
    bool filled() const { return filledFlag; }
    void setPinned (bool p) { pinnedFlag = p; }
    bool wantsOwnLine() const { return filledFlag || pinnedFlag; }
    void openSource() { if (source != nullptr) source->triggerClick(); }
    String targetLabel() const { return target != nullptr ? target->currentLabel() : String(); }

    // The parameters may have moved from anywhere -- the panel, an automation
    // lane, another window. Returns true only when the SHAPE of the table
    // changed, which is the one thing that costs a re-layout.
    bool refresh()
    {
        if (kind != Kind::routing)
            return false;
        const bool sourceMoved = source->refresh();
        target->refresh();
        curve->refresh();
        const bool nowFilled = ! source->isNone();
        const bool shapeMoved = nowFilled != filledFlag;
        if (sourceMoved || shapeMoved)
        {
            filledFlag = nowFilled;
            restyle();
        }
        return shapeMoved;
    }

    // --- spacer -----------------------------------------------------------
    void setRun (int firstRowIndex, int lastRowIndex, int firstSlot, int lastSlot)
    {
        runFirst = firstRowIndex;
        runLast = lastRowIndex;
        runText = String (firstSlot).paddedLeft ('0', 2) + "-"
                + String (lastSlot).paddedLeft ('0', 2);
        runCount = String (lastSlot - firstSlot + 1) + " free";
        repaint();
    }

    std::function<void (int, int)> onAdd, onExpand;

    // --- breadcrumb --------------------------------------------------------
    void setTrails (std::map<String, String> t) { trails = std::move (t); }

    void showTrail (int slot, const String& targetName)
    {
        String next;
        if (slot > 0)
        {
            const auto trail = lookUpTrail (targetName);
            next = String (slot).paddedLeft ('0', 2) + "   ";
            next += trail.isNotEmpty() ? trail
                  : isNoneLabel (targetName) ? String ("no target")
                                             : targetName + "   (no page carries this one)";
        }
        if (next != crumb)
        {
            crumb = next;
            repaint();
        }
    }

    // --- all three ---------------------------------------------------------
    std::function<void()> onShapeChanged;
    std::function<void (int, const String&)> onHover;

    void paint (Graphics& g) override
    {
        if (kind == Kind::routing)
        {
            // A filled row wears its SOURCE's hue at 6 %. Section hues are
            // desaturated backgrounds, source hues are saturated foregrounds;
            // this is the one wash a source hue is allowed, and it is at the
            // strength Section 6 names.
            if (filledFlag)
                g.fillAll (source->accent().withAlpha (0.06f));
            else if (pinnedFlag)
                g.fillAll (ui::bgGroup.withAlpha (0.45f));
            return;
        }

        if (kind == Kind::spacer)
        {
            auto r = getLocalBounds().reduced (6, 0);
            auto range = r.removeFromLeft (56);
            g.setColour (ui::textDim);
            g.setFont (ui::mono (11.0f));
            g.drawText (runText, range, Justification::centredLeft, false);
            g.setFont (ui::sans (11.0f));
            g.drawText (runCount, r.removeFromLeft (64), Justification::centredLeft, false);
            g.setColour (ui::line);
            g.drawHorizontalLine (getHeight() / 2,
                                  static_cast<float> (r.getX() + 6),
                                  static_cast<float> (r.getRight() - 52));
            return;
        }

        if (crumb.isEmpty())
            return;
        g.setColour (ui::textSecondary);
        g.setFont (ui::sans (11.0f));
        g.drawText (crumb, getLocalBounds().reduced (10, 0), Justification::centredLeft, true);
    }

    void resized() override
    {
        if (kind == Kind::routing)
        {
            auto r = getLocalBounds().reduced (4, 2);
            number.setBounds (r.removeFromLeft (20));
            r.removeFromLeft (6);

            const auto right = r.removeFromRight (20);
            clearButton->setBounds (right);
            collapseButton->setBounds (right);
            r.removeFromRight (4);

            // AMOUNT stays rightmost: a bar is only comparable down a column
            // if the column is straight.
            auto amountCell = r.removeFromRight (jlimit (140, 260, r.getWidth() / 3));
            amountNumber.setBounds (amountCell.removeFromRight (34));
            amountCell.removeFromRight (4);
            amount->setBounds (amountCell);
            r.removeFromRight (6);
            curve->setBounds (r.removeFromRight (26));
            r.removeFromRight (6);
            source->setBounds (r.removeFromLeft (jlimit (72, 104, r.getWidth() / 4)));
            r.removeFromLeft (8);
            target->setBounds (r);
            return;
        }

        if (kind == Kind::spacer)
        {
            auto r = getLocalBounds().reduced (6, 1);
            expandRun->setBounds (r.removeFromRight (20));
            r.removeFromRight (4);
            addRun->setBounds (r.removeFromRight (20));
        }
    }

private:
    void announce() { if (onShapeChanged) onShapeChanged(); }

    void showAmount()
    {
        amountNumber.setText (amount->signedText(), dontSendNotification);
        amountNumber.setColour (Label::textColourId,
                                amount->signedValue() == 0 ? ui::textDim : ui::textPrimary);
    }

    void restyle()
    {
        if (kind != Kind::routing)
            return;
        const auto accent = filledFlag ? source->accent() : ui::textDim;
        amount->setAccent (accent);
        curve->setAccent (accent);
        number.setColour (Label::textColourId, filledFlag ? ui::textSecondary : ui::textDim);
        clearButton->setVisible (filledFlag);
        collapseButton->setVisible (! filledFlag);
        repaint();
    }

    // CLEARING IS FOUR ORDINARY WRITES to the device's own defaults -- SOURCE
    // "---", TARGET "---", CURVE LIN, AMOUNT centred -- through the one door.
    // There is no bypass: a bypass that PRESERVED the row's settings is a
    // genuinely different thing and is not expressible in four bytes.
    //
    // The slot then stays on screen rather than folding instantly into the run
    // above it. You cleared a routing; you did not ask the table to move under
    // your hand. The fold glyph puts it away when you want it gone.
    void clearRouting()
    {
        for (auto* p : params)
            if (p != nullptr)
                writeChoice (*p, roundToInt (p->convertFrom0to1 (p->getDefaultValue())));
        pinnedFlag = true;
        source->refresh();
        target->refresh();
        curve->refresh();
        filledFlag = ! source->isNone();
        restyle();
        announce();
    }

    String lookUpTrail (const String& targetName) const
    {
        if (isNoneLabel (targetName))
            return {};
        auto it = trails.find (squash (targetName));
        if (it != trails.end())
            return it->second;
        // "ALL PITCH" reaches all three voices at once and so is no single
        // control. Where that control lives is still worth saying.
        if (targetName.startsWith ("ALL "))
        {
            it = trails.find (squash ("V1 " + targetName.substring (4)));
            if (it != trails.end())
                return it->second + "   (all three voices)";
        }
        return {};
    }

    // Hover has to survive the child widgets, because the mouse is almost
    // always over one of them rather than over the row. A component may not
    // listen to its own events, so this forwards them.
    struct Watcher final : public MouseListener
    {
        void mouseEnter (const MouseEvent&) override
        {
            if (owner != nullptr && owner->onHover)
                owner->onHover (owner->slotNo, owner->targetLabel());
        }
        void mouseExit (const MouseEvent&) override
        {
            if (owner != nullptr && owner->onHover)
                owner->onHover (0, {});
        }
        Row* owner = nullptr;
    };

    const Kind kind;
    const int slotNo = 0;

    Label number, amountNumber;
    std::unique_ptr<ParamChoiceButton> source, target;
    std::unique_ptr<CurveThumb> curve;
    std::unique_ptr<CentreBar> amount;
    std::unique_ptr<SliderParameterAttachment> amountAttach;
    std::unique_ptr<GlyphButton> clearButton, collapseButton, addRun, expandRun;
    Fm1Parameter* params[kSlotControls] = { nullptr, nullptr, nullptr, nullptr };
    Watcher watcher;

    bool filledFlag = false;
    bool pinnedFlag = false;

    int runFirst = 0, runLast = 0;
    String runText, runCount;

    String crumb;
    std::map<String, String> trails;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Row)
};

MatrixPage::MatrixPage (const Tab& t, const ParameterDirectory& d, ParameterLookup lk)
    : tab (t), dir (d), lookup (std::move (lk))
{
    header.setFont (uiFont (12.0f));
    header.setColour (Label::textColourId, ui::textSecondary);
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
    std::map<int, SlotWiring> bySlot;
    for (const auto& g : tab.groups)
        for (int idx : g.entries)
        {
            const auto& e = dir[idx];
            const int c = e.addr.control;
            if (c >= kSlotControls)
                continue;               // counted and reported, not drawn
            auto& w = bySlot[e.sub];
            w.p[c] = lookup (e.addr);
            w.e[c] = &e;
        }

    for (const auto& kv : bySlot)
    {
        if (! kv.second.complete())
            continue;
        auto row = std::make_unique<Row> (kv.first + 1, kv.second);
        canvas.addAndMakeVisible (row.get());
        rows.push_back (std::move (row));
    }

    const int n = static_cast<int> (rows.size());
    if (n == 0)
    {
        resized();
        return;
    }

    // One spacer per slot is always enough: a run is at least one slot long,
    // so there can be no more runs than there are slots.
    for (int i = 0; i < n; ++i)
    {
        auto spacer = std::make_unique<Row> (Row::Kind::spacer);
        canvas.addChildComponent (spacer.get());
        rows.push_back (std::move (spacer));
    }

    rows.push_back (std::make_unique<Row> (Row::Kind::breadcrumb));
    canvas.addAndMakeVisible (rows.back().get());

    // WHERE A TARGET LIVES. Built once, out of a Layout over this same
    // directory, so the breadcrumb names the page and group the plugin would
    // actually put that control on rather than a sentence typed in here. A
    // target no page carries -- "ALL PITCH" is three controls, not one --
    // says so instead of guessing.
    {
        Layout trailLayout;
        trailLayout.build (dir);
        std::map<String, String> trails;
        for (const auto& t : trailLayout.tabs())
            for (const auto& g : t.groups)
                for (int idx : g.entries)
                {
                    const auto& e = dir[idx];
                    String trail (t.name);
                    if (! g.name.empty())
                        trail += "  >  " + String (g.name);
                    trail += "  >  " + String (e.name.empty() ? e.displayName() : e.name);
                    trails.emplace (squash (String (e.displayName())), trail);
                }
        rows.back()->setTrails (std::move (trails));
    }

    // Wired once and never reassigned: a callback that rebuilt itself while it
    // was running would be destroying the lambda mid-call.
    auto* crumbRow = rows.back().get();
    for (int i = 0; i < n; ++i)
    {
        rows[static_cast<size_t> (i)]->onShapeChanged = [this] { resized(); };
        rows[static_cast<size_t> (i)]->onHover =
            [crumbRow] (int slot, const String& tgt) { crumbRow->showTrail (slot, tgt); };

        auto* spacer = rows[static_cast<size_t> (n + i)].get();
        spacer->onAdd = [this] (int first, int)
        {
            rows[static_cast<size_t> (first)]->setPinned (true);
            resized();
            rows[static_cast<size_t> (first)]->openSource();
        };
        spacer->onExpand = [this] (int first, int last)
        {
            for (int k = first; k <= last; ++k)
                rows[static_cast<size_t> (k)]->setPinned (true);
            resized();
        };
    }

    resized();
}

// LAYOUT AND THE COUNT ARE ONE OPERATION. Both are pure functions of which
// slots are filled and which are pinned open, so the table's shape moving --
// a source chosen, a routing cleared, a run expanded -- is one call, and the
// count on the header cannot drift out of step with the lines under it.
void MatrixPage::resized()
{
    auto r = getLocalBounds().reduced (8);
    header.setBounds (r.removeFromTop (20));
    r.removeFromTop (4);
    viewport.setBounds (r);

    const int w = std::max (560, viewport.getWidth() - 16);
    const int n = rows.empty() ? 0 : (static_cast<int> (rows.size()) - 1) / 2;
    int filled = 0;
    for (int i = 0; i < n; ++i)
        filled += rows[static_cast<size_t> (i)]->filled() ? 1 : 0;
    writeMatrixHeader (header, filled, n, extraSlotControls (tab, dir));

    if (n == 0)
    {
        canvas.setSize (w, 1);
        return;
    }

    int y = 0, spacersUsed = 0, i = 0;
    while (i < n)
    {
        auto& row = *rows[static_cast<size_t> (i)];
        if (row.wantsOwnLine())
        {
            row.setVisible (true);
            row.setBounds (0, y, w, kRowH);
            y += kRowH;
            ++i;
            continue;
        }

        // A RUN OF EMPTY SLOTS. Every one of them keeps its number, its
        // parameters and its automation lane; only the lines are folded.
        int j = i;
        while (j < n && ! rows[static_cast<size_t> (j)]->wantsOwnLine())
        {
            rows[static_cast<size_t> (j)]->setVisible (false);
            ++j;
        }
        auto& spacer = *rows[static_cast<size_t> (n + spacersUsed)];
        ++spacersUsed;
        spacer.setRun (i, j - 1,
                       rows[static_cast<size_t> (i)]->slotNumber(),
                       rows[static_cast<size_t> (j - 1)]->slotNumber());
        spacer.setVisible (true);
        spacer.setBounds (0, y, w, kSpacerH);
        y += kSpacerH;
        i = j;
    }

    for (int k = spacersUsed; k < n; ++k)
        rows[static_cast<size_t> (n + k)]->setVisible (false);

    rows.back()->setBounds (0, y + 2, w, kCrumbH);
    canvas.setSize (w, y + 2 + kCrumbH);
}

// The editor's refresh. Every widget re-reads its parameter -- the panel, an
// automation lane or another window may have moved it -- and only a change in
// WHICH slots are filled costs a re-layout, so the table does not move under a
// hand that is on it.
void MatrixPage::refreshCaptions()
{
    const int n = rows.empty() ? 0 : (static_cast<int> (rows.size()) - 1) / 2;
    bool shapeMoved = false;
    for (int i = 0; i < n; ++i)
        shapeMoved = rows[static_cast<size_t> (i)]->refresh() || shapeMoved;
    if (shapeMoved)
        resized();
}

void MatrixPage::rebuild (const ParameterDirectory& d)
{
    // The rows hold references into the directory's entries, so they go first.
    rows.clear();
    canvas.removeAllChildren();
    dir = d;
    build();
}

} // namespace fm1
