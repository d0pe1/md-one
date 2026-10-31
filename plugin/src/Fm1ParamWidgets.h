// SPDX-License-Identifier: GPL-3.0-only
//
// THE WIDGETS A ROUTING IS MADE OF.
//
// Four of them, and each exists because the generic control it replaces says
// something untrue about the parameter underneath it:
//
//   ParamChoiceButton   a 207-item flat juce::ComboBox is not a chooser, it is
//                       a scroll. The device's own target names already carry
//                       their hierarchy -- "V2 F1CUT", "ALL PITCH",
//                       "FX3 DECAY" -- so splitting each label at its first
//                       space and grouping by prefix IN THE ORDER THE LABELS
//                       ARRIVE builds the submenus out of the wire format and
//                       nothing else. A firmware that adds a category gets a
//                       new submenu with no edit here. Labels with no space in
//                       them (MASTER, SPREAD, GAIN, "---") stay at the top
//                       level, because that is what the device said about
//                       them.
//
//   CurveThumb          six values whose NAMES explain least where the picture
//                       explains most -- UNI and ABS in particular. Six
//                       juce::Paths, no assets, no firmware change.
//
//   CentreBar           AMOUNT is K_BIP, max 127, default 64: bipolar about a
//                       centre detent. A left-filling bar says it runs from
//                       nothing to everything, which is false.
//
//   GlyphButton         clear / fill / expand / collapse, drawn rather than
//                       typed, so the table needs no font that has U+229E in
//                       it and no image file.
//
// THE ONE DOOR. None of these use a juce::ComboBoxParameterAttachment -- an
// attachment cannot express a submenu -- so every write here goes through
// writeChoice() below, which is beginChangeGesture / setValueNotifyingHost /
// endChangeGesture: the same door host automation comes through, which is the
// door the processor's dirty bit and its back-pressure already sit behind.
//
// WHERE THE COLOURS AND THE FONTS LIVE. In Fm1LookAndFeel.h, and only there.
// They used to be a second copy in `namespace ui` down here -- the quick fix
// for an LNK2005 when two sessions declared font helpers in `namespace fm1`
// independently -- and the copies had drifted: the source ramp in this file
// and the one in the look and feel disagreed about what colour LFO1 is, which
// is precisely the one thing Section 2 takes from Bitwig and the one way to
// get it wrong. There is one of each now.

#pragma once

#include "Fm1LookAndFeel.h"
#include "Fm1Parameter.h"
#include "Fm1ParameterDirectory.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <utility>
#include <vector>

namespace fm1
{

// ===========================================================================
// `fm1::ui` -- A FORWARDING BLOCK, NOT A SECOND PALETTE. DELETE IT.
// ===========================================================================
//
// Every name here is a using-declaration for, or a one-line call to, the
// definition in Fm1LookAndFeel.h. It holds no colour of its own and no font
// of its own, so there is nothing left to drift.
//
// It survives this round for exactly one reason: Fm1SynthPages.cpp still
// spells seven of these `ui::`, and that file belongs to another session
// merging MOD into it right now. The next edit to Fm1SynthPages.cpp should
// spell `colour::textDim`, `sansFont(...)` and `monoFont(...)` directly and
// delete this block; nothing else refers to it.
namespace ui
{
using colour::bgApp;
using colour::bgPage;
using colour::bgGroup;
using colour::line;
using colour::textPrimary;
using colour::textSecondary;
using colour::textDim;

inline juce::Font mono (float height) { return monoFont (height); }
inline juce::Font sans (float height, bool bold = false) { return sansFont (height, bold); }
} // namespace ui

// The device spells "nothing selected" with dashes, in every enumeration that
// has such a member. Asking the label rather than the number means nothing
// here has to know that MD_SRC_NONE and MT_NONE both happen to be zero.
inline bool isNoneLabel (const juce::String& s)
{
    return s.isEmpty() || s.startsWithChar ('-');
}

// THE ONE DOOR. Everything in this file writes a parameter this way.
inline void writeChoice (Fm1Parameter& p, int v)
{
    v = juce::jlimit (0, p.maxValue(), v);
    if (v == p.intValue())
        return;
    p.beginChangeGesture();
    p.setValueNotifyingHost (p.convertTo0to1 (static_cast<float> (v)));
    p.endChangeGesture();
}

// The matrix's own section hue. A DESATURATED BACKGROUND wherever it is used
// below -- a selection wash, a highlight -- and never a saturated foreground,
// which is what the source ramp is for and nothing else.
inline juce::Colour matrixSection() { return sectionHue (Section::matrix); }

// ===========================================================================
// Typeahead
// ===========================================================================
//
// A filter over an enumeration's MEMBER NAMES. PLUGIN_DESIGN.md says to parse
// through Fm1Parameter::getValueForText "which already speaks the enum
// labels"; it does not -- that method parses integers and on/off, and the
// member names live on the ParameterEntry, which is where this reads them
// from. Every space-separated word in the query has to appear somewhere in the
// label, so "f1 cut" and "f1cut" both find all three voices' entries.

class ChoicePicker final : public juce::Component,
                           private juce::ListBoxModel,
                           private juce::TextEditor::Listener,
                           private juce::KeyListener
{
public:
    ChoicePicker (std::vector<juce::String> itemLabels, int currentValue,
                  std::function<void (int)> onPick, const juce::String& seed)
        : labels (std::move (itemLabels)), picked (std::move (onPick)), current (currentValue)
    {
        editor.setFont (sansFont (13.0f));
        editor.setTextToShowWhenEmpty ("type to filter", colour::textDim);
        editor.setColour (juce::TextEditor::backgroundColourId, colour::bgGroup);
        editor.setColour (juce::TextEditor::outlineColourId, colour::line);
        editor.setColour (juce::TextEditor::textColourId, colour::textPrimary);
        editor.addListener (this);
        editor.addKeyListener (this);
        addAndMakeVisible (editor);

        list.setModel (this);
        list.setRowHeight (20);
        list.setColour (juce::ListBox::backgroundColourId, colour::bgPage);
        addAndMakeVisible (list);

        refilter();
        if (seed.isNotEmpty())
            editor.setText (seed, true);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (4);
        editor.setBounds (r.removeFromTop (24));
        r.removeFromTop (4);
        list.setBounds (r);
    }

    void paint (juce::Graphics& g) override { g.fillAll (colour::bgPage); }

    void parentHierarchyChanged() override
    {
        if (isShowing())
            editor.grabKeyboardFocus();
    }

private:
    void refilter()
    {
        matches.clear();
        const auto query = editor.getText().trim();
        auto words = juce::StringArray::fromTokens (query, " ", {});
        words.removeEmptyStrings();

        for (int v = 0; v < static_cast<int> (labels.size()); ++v)
        {
            bool all = true;
            for (const auto& w : words)
                all = all && labels[static_cast<size_t> (v)].containsIgnoreCase (w);
            if (all)
                matches.push_back (v);
        }
        list.updateContent();
        if (! matches.empty())
        {
            int sel = 0;
            for (size_t i = 0; i < matches.size(); ++i)
                if (matches[i] == current)
                    sel = static_cast<int> (i);
            list.selectRow (sel);
        }
    }

    void commit (int row)
    {
        if (row < 0 || row >= static_cast<int> (matches.size()))
            return;
        if (picked)
            picked (matches[static_cast<size_t> (row)]);
        if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();
    }

    // ListBoxModel
    int getNumRows() override { return static_cast<int> (matches.size()); }

    void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= static_cast<int> (matches.size()))
            return;
        const int v = matches[static_cast<size_t> (row)];
        if (selected)
            g.fillAll (matrixSection().withAlpha (0.22f));
        g.setColour (v == current ? matrixSection() : colour::textPrimary);
        g.setFont (sansFont (13.0f));
        g.drawText (labels[static_cast<size_t> (v)],
                    juce::Rectangle<int> (6, 0, w - 12, h),
                    juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked (int row, const juce::MouseEvent&) override { commit (row); }

    // TextEditor::Listener
    void textEditorTextChanged (juce::TextEditor&) override { refilter(); }
    void textEditorReturnKeyPressed (juce::TextEditor&) override { commit (list.getSelectedRow()); }
    void textEditorEscapeKeyPressed (juce::TextEditor&) override
    {
        if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();
    }

    // KeyListener -- the arrows have to reach the list while the editor holds
    // the keyboard, or a typeahead is a filter you cannot choose from. The
    // using-declaration keeps Component's own one-argument keyPressed visible
    // beside it rather than hidden by name lookup.
    using juce::Component::keyPressed;

    bool keyPressed (const juce::KeyPress& key, juce::Component*) override
    {
        const int n = getNumRows();
        if (n == 0)
            return false;
        if (key == juce::KeyPress::downKey || key == juce::KeyPress::upKey)
        {
            const int step = key == juce::KeyPress::downKey ? 1 : -1;
            list.selectRow (juce::jlimit (0, n - 1, list.getSelectedRow() + step));
            return true;
        }
        return false;
    }

    juce::TextEditor editor;
    juce::ListBox list;
    std::vector<juce::String> labels;
    std::vector<int> matches;
    std::function<void (int)> picked;
    const int current;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ChoicePicker)
};

// ===========================================================================
// ParamChoiceButton
// ===========================================================================

class ParamChoiceButton final : public juce::Button
{
public:
    enum class Look
    {
        field,  // a flat word with a caret on hover -- the TARGET
        chip    // a pill carrying a source's hue -- the SOURCE
    };

    ParamChoiceButton (Fm1Parameter& parameter, const ParameterEntry& e,
                       bool hierarchical, Look look)
        : juce::Button (parameter.getName (64)),
          param (parameter), entry (e), tree (hierarchical), style (look)
    {
        setWantsKeyboardFocus (true);
        cached = param.intValue();
    }

    // The parameter may have moved -- the device's panel, a host automation
    // lane, another window. Returns true if the word on the button changed.
    bool refresh()
    {
        const int v = param.intValue();
        if (v == cached)
            return false;
        cached = v;
        repaint();
        return true;
    }

    // WHICH CONTROL THIS IS, and why the provenance overlay needs it said out
    // loud. §7's in-flight dot and device-moved flash are per-parameter, and
    // the overlay finds its targets by walking the page. Until this existed
    // the only widget that could be matched was ParamSlider, so a SOURCE or a
    // TARGET moving on the device's own panel flashed nothing -- and matching
    // these by COMPONENT NAME instead would have been worse than nothing: two
    // FX channels both have a control called TYPE, and a wrong attribution is
    // a lie where a missing one is only a gap.
    Fm1Parameter& parameter() const { return param; }

    // The descriptor record behind it: the label set, the address, the flags.
    const ParameterEntry& descriptor() const { return entry; }

    int value() const { return cached; }
    juce::String currentLabel() const { return labelFor (param.intValue()); }
    juce::Colour accent() const { return sourceHue (currentLabel()); }
    bool isNone() const { return isNoneLabel (currentLabel()); }

    std::function<void()> onChosen;

protected:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        const auto word = currentLabel();
        const bool none = isNoneLabel (word);
        auto r = getLocalBounds().toFloat().reduced (1.0f);

        if (style == Look::chip)
        {
            const auto hue = none ? colour::textDim : sourceHue (word);
            g.setColour (hue.withAlpha (none ? 0.06f : (down ? 0.34f : over ? 0.26f : 0.18f)));
            g.fillRoundedRectangle (r, r.getHeight() * 0.5f);
            g.setColour (hue.withAlpha (none ? 0.35f : 0.85f));
            g.drawRoundedRectangle (r.reduced (0.5f), r.getHeight() * 0.5f, 1.0f);
            g.setColour (none ? colour::textDim : hue.brighter (0.4f));
            g.setFont (sansFont (11.5f, true));
            g.drawText (none ? juce::String ("---") : word, r.reduced (8.0f, 0.0f),
                        juce::Justification::centredLeft, true);
            return;
        }

        if (over || down || hasKeyboardFocus (false))
        {
            g.setColour (colour::line.withAlpha (down ? 0.9f : 0.55f));
            g.drawRoundedRectangle (r.reduced (0.5f), 3.0f, 1.0f);
        }
        g.setColour (none ? colour::textDim : colour::textPrimary);
        g.setFont (sansFont (12.0f));
        g.drawText (word, r.reduced (6.0f, 0.0f).withTrimmedRight (12.0f),
                    juce::Justification::centredLeft, true);

        if (over || down)
        {
            // A caret on hover only. It is a hint, not a frame.
            juce::Path caret;
            const float cx = r.getRight() - 9.0f, cy = r.getCentreY();
            caret.addTriangle (cx - 3.5f, cy - 2.0f, cx + 3.5f, cy - 2.0f, cx, cy + 2.5f);
            g.setColour (colour::textSecondary);
            g.fillPath (caret);
        }
    }

    void clicked() override { openMenu(); }

    bool keyPressed (const juce::KeyPress& key) override
    {
        // CLICK AND TYPE. The click focused this; a letter opens the filter
        // already carrying the letter you meant.
        const auto c = key.getTextCharacter();
        if (c > 32 && c < 127)
        {
            openTypeahead (juce::String::charToString (c));
            return true;
        }
        return juce::Button::keyPressed (key);
    }

private:
    juce::String labelFor (int v) const
    {
        if (entry.hasLabels())
            return juce::String (entry.labelFor (v));
        return juce::String (v);
    }

    std::vector<juce::String> allLabels() const
    {
        std::vector<juce::String> out;
        out.reserve (static_cast<size_t> (param.maxValue()) + 1);
        for (int v = 0; v <= param.maxValue(); ++v)
            out.push_back (labelFor (v));
        return out;
    }

    void choose (int v)
    {
        writeChoice (param, v);
        cached = param.intValue();
        repaint();
        if (onChosen)
            onChosen();
    }

    void openMenu()
    {
        const int cur = param.intValue();
        juce::PopupMenu menu;
        menu.addItem (kSearchId, "Search...", true, false);
        menu.addSeparator();

        if (tree)
        {
            // GROUPED IN THE ORDER THE LABELS ARRIVE. A node is either one
            // top-level item (a label with no space in it, which is what the
            // device sends for the globals and for "---") or a submenu that
            // collects every label sharing a first word.
            struct Node { juce::String prefix; juce::PopupMenu sub; int flat = -1; };
            std::vector<Node> nodes;
            std::map<juce::String, size_t> byPrefix;

            for (int v = 0; v <= param.maxValue(); ++v)
            {
                const auto full = labelFor (v);
                const int sp = full.indexOfChar (' ');
                if (sp <= 0)
                {
                    Node n;
                    n.flat = v;
                    nodes.push_back (std::move (n));
                    continue;
                }
                const auto prefix = full.substring (0, sp);
                const auto rest = full.substring (sp + 1).trim();
                auto it = byPrefix.find (prefix);
                if (it == byPrefix.end())
                {
                    Node n;
                    n.prefix = prefix;
                    byPrefix[prefix] = nodes.size();
                    nodes.push_back (std::move (n));
                    it = byPrefix.find (prefix);
                }
                nodes[it->second].sub.addItem (v + 1, rest.isEmpty() ? full : rest,
                                               true, v == cur);
            }

            for (auto& n : nodes)
            {
                if (n.flat >= 0)
                    menu.addItem (n.flat + 1, labelFor (n.flat), true, n.flat == cur);
                else
                    menu.addSubMenu (n.prefix, n.sub);
            }
        }
        else
        {
            for (int v = 0; v <= param.maxValue(); ++v)
                menu.addItem (v + 1, labelFor (v), true, v == cur);
        }

        juce::Component::SafePointer<ParamChoiceButton> self (this);
        menu.showMenuAsync (juce::PopupMenu::Options()
                                .withTargetComponent (this)
                                .withMinimumWidth (juce::jmax (140, getWidth())),
                            [self] (int result)
                            {
                                if (self == nullptr || result == 0)
                                    return;
                                if (result == kSearchId)
                                    self->openTypeahead ({});
                                else
                                    self->choose (result - 1);
                            });
    }

    void openTypeahead (const juce::String& seed)
    {
        juce::Component::SafePointer<ParamChoiceButton> self (this);
        auto picker = std::make_unique<ChoicePicker> (
            allLabels(), param.intValue(),
            [self] (int v) { if (self != nullptr) self->choose (v); }, seed);
        picker->setSize (300, 280);
        juce::CallOutBox::launchAsynchronously (std::move (picker),
                                                getScreenBounds(), nullptr);
    }

    static constexpr int kSearchId = 0x7000;

    Fm1Parameter& param;
    const ParameterEntry& entry;
    const bool tree;
    const Look style;
    int cached = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamChoiceButton)
};

// ===========================================================================
// Curve thumbnails
// ===========================================================================
//
// The six shapes the firmware names LIN EXP LOG S UNI ABS, drawn over the
// source's own range: left edge is -1, right edge is +1, the horizontal rule
// is zero out. UNI and ABS are the two whose names explain least and the two
// the picture explains instantly -- UNI lifts a bipolar source into the upper
// half, ABS folds it there.

inline juce::Path curvePath (const juce::String& name, int index,
                             juce::Rectangle<float> area)
{
    enum Shape { lin, expo, logo, ess, uni, abso };
    Shape shape = lin;
    if (name.equalsIgnoreCase ("EXP"))      shape = expo;
    else if (name.equalsIgnoreCase ("LOG")) shape = logo;
    else if (name.equalsIgnoreCase ("S"))   shape = ess;
    else if (name.equalsIgnoreCase ("UNI")) shape = uni;
    else if (name.equalsIgnoreCase ("ABS")) shape = abso;
    else if (! name.equalsIgnoreCase ("LIN"))
        shape = static_cast<Shape> (juce::jlimit (0, 5, index));

    juce::Path p;
    constexpr int kSteps = 28;
    for (int i = 0; i <= kSteps; ++i)
    {
        const float t = -1.0f + 2.0f * static_cast<float> (i) / static_cast<float> (kSteps);
        const float a = std::fabs (t);
        const float s = t < 0.0f ? -1.0f : 1.0f;
        float y = t;
        switch (shape)
        {
            case lin:   y = t; break;
            case expo:  y = s * std::pow (a, 2.6f); break;
            case logo:  y = s * std::pow (a, 0.4f); break;
            case ess:   y = s * (a * a * (3.0f - 2.0f * a)); break;
            case uni:   y = t * 0.5f + 0.5f; break;
            case abso:  y = a; break;
        }
        const float px = area.getX() + (t * 0.5f + 0.5f) * area.getWidth();
        const float py = area.getBottom() - (y * 0.5f + 0.5f) * area.getHeight();
        if (i == 0)
            p.startNewSubPath (px, py);
        else
            p.lineTo (px, py);
    }
    return p;
}

inline void drawCurve (juce::Graphics& g, const juce::String& name, int index,
                       juce::Rectangle<float> area, juce::Colour c)
{
    g.setColour (colour::line);
    g.drawHorizontalLine (juce::roundToInt (area.getCentreY()),
                          area.getX(), area.getRight());
    g.setColour (c);
    g.strokePath (curvePath (name, index, area.reduced (1.0f)),
                  juce::PathStrokeType (1.4f));
}

class CurveThumb final : public juce::Button
{
public:
    CurveThumb (Fm1Parameter& parameter, const ParameterEntry& e)
        : juce::Button (parameter.getName (64)), param (parameter), entry (e)
    {
        cached = param.intValue();
        setTooltip ("CURVE -- click for the six shapes with their names");
    }

    // Which control this is -- see the note on ParamChoiceButton::parameter().
    Fm1Parameter& parameter() const { return param; }
    const ParameterEntry& descriptor() const { return entry; }

    bool refresh()
    {
        const int v = param.intValue();
        if (v == cached)
            return false;
        cached = v;
        repaint();
        return true;
    }

    void setAccent (juce::Colour c) { accent = c; repaint(); }

protected:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (2.0f);
        if (over || down)
        {
            g.setColour (colour::line.withAlpha (0.6f));
            g.drawRoundedRectangle (r, 3.0f, 1.0f);
        }
        drawCurve (g, labelFor (param.intValue()), param.intValue(),
                   r.reduced (3.0f), accent);
    }

    void clicked() override
    {
        auto grid = std::make_unique<Grid> (*this);
        grid->setSize (3 * 58 + 8, ((param.maxValue() + 3) / 3) * 50 + 8);
        juce::CallOutBox::launchAsynchronously (std::move (grid), getScreenBounds(), nullptr);
    }

private:
    juce::String labelFor (int v) const
    {
        return entry.hasLabels() ? juce::String (entry.labelFor (v)) : juce::String (v);
    }

    // A 3 x 2 grid of the drawings with their names under them, so the name is
    // demoted and never lost.
    class Grid final : public juce::Component
    {
    public:
        explicit Grid (CurveThumb& ownerThumb) : owner (ownerThumb) {}

        void paint (juce::Graphics& g) override
        {
            g.fillAll (colour::bgPage);
            const int cur = owner.param.intValue();
            for (int v = 0; v <= owner.param.maxValue(); ++v)
            {
                auto cell = cellFor (v);
                if (v == cur)
                {
                    g.setColour (matrixSection().withAlpha (0.18f));
                    g.fillRoundedRectangle (cell.toFloat(), 3.0f);
                }
                if (v == hover)
                {
                    g.setColour (colour::line);
                    g.drawRoundedRectangle (cell.toFloat().reduced (0.5f), 3.0f, 1.0f);
                }
                auto area = cell.reduced (6, 4);
                auto nameArea = area.removeFromBottom (14);
                drawCurve (g, owner.labelFor (v), v, area.toFloat(),
                           v == cur ? matrixSection() : colour::textSecondary);
                g.setColour (v == cur ? colour::textPrimary : colour::textSecondary);
                g.setFont (sansFont (10.5f, v == cur));
                g.drawText (owner.labelFor (v), nameArea, juce::Justification::centred, false);
            }
        }

        void mouseMove (const juce::MouseEvent& e) override
        {
            const int h = hit (e.getPosition());
            if (h != hover)
            {
                hover = h;
                repaint();
            }
        }

        void mouseExit (const juce::MouseEvent&) override { hover = -1; repaint(); }

        void mouseUp (const juce::MouseEvent& e) override
        {
            const int v = hit (e.getPosition());
            if (v >= 0)
            {
                writeChoice (owner.param, v);
                owner.refresh();
            }
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
        }

    private:
        juce::Rectangle<int> cellFor (int v) const
        {
            return { 4 + (v % 3) * 58, 4 + (v / 3) * 50, 58, 50 };
        }

        int hit (juce::Point<int> p) const
        {
            for (int v = 0; v <= owner.param.maxValue(); ++v)
                if (cellFor (v).contains (p))
                    return v;
            return -1;
        }

        CurveThumb& owner;
        int hover = -1;
    };

    Fm1Parameter& param;
    const ParameterEntry& entry;
    juce::Colour accent { colour::textSecondary };
    int cached = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CurveThumb)
};

// ===========================================================================
// CentreBar
// ===========================================================================

class CentreBar final : public juce::Slider
{
public:
    explicit CentreBar (Fm1Parameter& parameter) : param (parameter)
    {
        setSliderStyle (juce::Slider::LinearHorizontal);
        setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        centre = juce::roundToInt (param.convertFrom0to1 (param.getDefaultValue()));
        setDoubleClickReturnValue (true, static_cast<double> (centre));
        setVelocityModeParameters (0.28, 1, 0.0, false);
    }

    void setAccent (juce::Colour c) { accent = c; repaint(); }

    // Which control this is -- see the note on ParamChoiceButton::parameter().
    // A CentreBar is a juce::Slider, so the overlay could in principle have
    // reached its SliderParameterAttachment; it could not, because an
    // attachment exposes no parameter either.
    Fm1Parameter& parameter() const { return param; }

    // Signed about the device's own default, so a firmware that moves the
    // detent moves this with it.
    int signedValue() const { return juce::roundToInt (getValue()) - centre; }

    // THE DEVICE'S OWN WORD FOR THIS POSITION WHERE THERE IS ONE. A matrix
    // AMOUNT is a depth with no physical unit and almost certainly carries no
    // value set, in which case this reads exactly as it did -- signed about
    // the detent, in steps. But if a firmware ever sends one (a percentage, a
    // semitone count), it is already centred and already signed by the
    // numbers themselves, and showing the raw step beside a box that could
    // say "+6 st" would be the inconsistency.
    juce::String signedText() const
    {
        if (param.hasValueSet())
            return param.getText (param.convertTo0to1 (
                                      static_cast<float> (param.intValue())), 16);
        const int v = signedValue();
        return (v > 0 ? "+" : "") + juce::String (v);
    }

    // THE DRAWING AND THE MOUSE READ THE SAME RULER. Every x here comes from
    // Slider::getPositionOfValue, which is the mapping the drag itself uses --
    // so the detent sits exactly where a drag will snap to it and the fill
    // ends exactly under the pointer, whatever a LookAndFeel does to the
    // slider's layout.
    void paint (juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced (0.0f, 4.0f);
        const float left = static_cast<float> (getPositionOfValue (getMinimum()));
        const float right = static_cast<float> (getPositionOfValue (getMaximum()));
        const float mid = static_cast<float> (getPositionOfValue (static_cast<double> (centre)));
        const float edge = static_cast<float> (getPositionOfValue (getValue()));

        g.setColour (colour::bgGroup);
        g.fillRoundedRectangle (left, r.getY(), juce::jmax (1.0f, right - left),
                                r.getHeight(), 2.0f);

        const int v = signedValue();
        if (v != 0)
        {
            g.setColour (accent.withAlpha (0.85f));
            g.fillRect (juce::jmin (mid, edge), r.getY(),
                        std::fabs (edge - mid), r.getHeight());
        }

        // The detent, always drawn, so zero is a place and not an absence.
        g.setColour (v == 0 ? accent : colour::line.brighter (0.4f));
        g.fillRect (mid - 0.5f, r.getY() - 1.0f, 1.0f, r.getHeight() + 2.0f);
    }

    void mouseDown (const juce::MouseEvent& e) override
    {
        setVelocityBasedMode (e.mods.isShiftDown());
        juce::Slider::mouseDown (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        juce::Slider::mouseUp (e);
        setVelocityBasedMode (false);
    }

private:
    Fm1Parameter& param;
    juce::Colour accent { colour::textSecondary };
    int centre = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (CentreBar)
};

// ===========================================================================
// GlyphButton
// ===========================================================================

class GlyphButton final : public juce::Button
{
public:
    enum class Glyph { clear, add, expand, collapse };

    GlyphButton (Glyph which, const juce::String& tip)
        : juce::Button (tip), glyph (which)
    {
        setTooltip (tip);
    }

    void setTint (juce::Colour c) { tint = c; repaint(); }

    // THE ONE THAT RETURNS A POINTER, AND IT IS NOT AN OVERSIGHT.
    //
    // A GlyphButton is the only widget in this file that is not a control for
    // one parameter: `add`, `expand` and `collapse` act on a RUN of slots and
    // on nothing the host has ever heard of, and `clear` acts on four
    // parameters at once. So this is null unless somebody has said what the
    // glyph stands for, and the provenance overlay must read a null as "no
    // attribution" -- which is the honest answer and the whole reason it
    // refused to match widgets by component name in the first place.
    void setParameter (Fm1Parameter* p) { param = p; }
    Fm1Parameter* parameter() const { return param; }

protected:
    void paintButton (juce::Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (3.0f);
        const auto c = over || down ? tint.brighter (0.5f) : tint;

        if (over || down)
        {
            g.setColour (colour::line.withAlpha (down ? 0.9f : 0.5f));
            g.drawRoundedRectangle (getLocalBounds().toFloat().reduced (1.0f), 3.0f, 1.0f);
        }
        g.setColour (c);

        const float cx = r.getCentreX(), cy = r.getCentreY();
        const float h = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;

        switch (glyph)
        {
            case Glyph::clear:
                g.drawLine (cx - h * 0.6f, cy - h * 0.6f, cx + h * 0.6f, cy + h * 0.6f, 1.3f);
                g.drawLine (cx - h * 0.6f, cy + h * 0.6f, cx + h * 0.6f, cy - h * 0.6f, 1.3f);
                break;
            case Glyph::add:
                g.drawLine (cx - h * 0.7f, cy, cx + h * 0.7f, cy, 1.3f);
                g.drawLine (cx, cy - h * 0.7f, cx, cy + h * 0.7f, 1.3f);
                break;
            case Glyph::expand:
            case Glyph::collapse:
            {
                juce::Rectangle<float> box (cx - h * 0.85f, cy - h * 0.85f, h * 1.7f, h * 1.7f);
                g.drawRoundedRectangle (box, 1.5f, 1.0f);
                g.drawLine (cx - h * 0.45f, cy, cx + h * 0.45f, cy, 1.1f);
                if (glyph == Glyph::expand)
                    g.drawLine (cx, cy - h * 0.45f, cx, cy + h * 0.45f, 1.1f);
                break;
            }
        }
    }

private:
    const Glyph glyph;
    Fm1Parameter* param = nullptr;
    juce::Colour tint { colour::textSecondary };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GlyphButton)
};

} // namespace fm1
