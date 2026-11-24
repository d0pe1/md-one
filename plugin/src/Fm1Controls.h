// SPDX-License-Identifier: GPL-3.0-only
//
// SOMETHING TO GRAB.
//
// One of these per control. The widget is chosen by Fm1Layout from what the
// device said about the parameter -- a switch for the sixteen two-value
// controls, a drop-down for anything the device has named the members of or
// that has only a handful of reachable values, a rotary for a sweep -- and it
// is bound to the parameter with JUCE's own attachments.
//
// WHY ATTACHMENTS AND NOT HAND-ROLLED SYNC: an attachment routes a drag
// through AudioProcessorParameter::setValueNotifyingHost, which is the same
// door host automation comes through, which is the door the processor's dirty
// bit is already behind. So dragging a knob gets the coalescing, the
// back-pressure and the echo suppression for free, and the host's automation
// lane and this widget cannot disagree about the value.
//
// TYPING WORKS. Every rotary and slider carries an editable value box, and it
// parses through the parameter's own getValueForText, so what you can type is
// exactly what the parameter accepts -- including "on"/"off" for a switch.
//
// MODULATION IS VISIBLE HERE, NOT ONLY ON THE MATRIX (docs/PLUGIN_DESIGN.md
// §10 step 7). A control wears one coloured arc per matrix row whose TARGET
// names it, in that SOURCE's hue, with a tick mark outside it so the state is
// never carried by colour alone; right-clicking it lists those rows and
// offers `Send to matrix...`. Everything that reads is read-only, and the one
// thing that writes -- Send to matrix -- goes through writeChoice, which is
// beginChangeGesture / setValueNotifyingHost / endChangeGesture, the same
// door everything else uses. §9 bounds what the arc may claim: it is a row's
// CONFIGURED DEPTH and it does not move, because this plugin receives
// parameter values and not modulator outputs.

#pragma once

#include "Fm1Layout.h"
#include "Fm1LookAndFeel.h"
#include "Fm1Parameter.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <vector>

namespace fm1
{

// A slider whose text box speaks the PARAMETER'S language rather than
// juce::Slider's. Without this a 0..127 control would print "64.0000" and
// refuse "on".
class ParamSlider final : public juce::Slider
{
public:
    explicit ParamSlider (Fm1Parameter& p) : param (p) {}

    // Which control this is. The slider's own name is not it: a Slider inside
    // a ParamControl carries no name, and a test that matched on one would be
    // matching on nothing.
    Fm1Parameter& parameter() const { return param; }

    juce::String getTextFromValue (double v) override
    {
        return param.getText (param.convertTo0to1 (static_cast<float> (v)), 32);
    }

    double getValueFromText (const juce::String& text) override
    {
        return param.convertFrom0to1 (param.getValueForText (text));
    }

    // RIGHT-CLICK IS NOT A DRAG. The whole popup gesture is swallowed before
    // juce::Slider sees any of it, so opening the menu cannot nudge the
    // value on the way -- which on a drone that is already sounding is the
    // difference between a question and an edit.
    std::function<void()> onContextMenu;

    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && onContextMenu != nullptr)
        {
            onContextMenu();
            return;
        }
        juce::Slider::mouseDown (e);
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && onContextMenu != nullptr)
            return;
        juce::Slider::mouseDrag (e);
    }

    void mouseUp (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && onContextMenu != nullptr)
            return;
        juce::Slider::mouseUp (e);
    }

private:
    Fm1Parameter& param;
};

// THE OTHER TWO CELLS, AND WHY THEY EXIST AT ALL.
//
// A ParamControl's combo and switch used to be a bare juce::ComboBox and a
// bare juce::ToggleButton, which meant the one question anything outside
// could ask them -- WHICH CONTROL ARE YOU? -- had no answer. §7's provenance
// overlay walks the page looking for widgets it can attribute a device move
// to, and it could only ever find ParamSliders; a `TYPE` moving on the
// instrument's own panel flashed nothing.
//
// Matching them by COMPONENT NAME was considered and refused, and the refusal
// is the point: two FX channels both have a control called TYPE, so a name
// match would eventually flash the wrong one. A wrong attribution is worse
// than a missing one, because it is believed. These two subclasses are the
// whole fix -- same widget, same behaviour, one accessor.
class ParamComboBox final : public juce::ComboBox
{
public:
    explicit ParamComboBox (Fm1Parameter& p) : param (p) {}
    Fm1Parameter& parameter() const { return param; }

private:
    Fm1Parameter& param;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamComboBox)
};

// THE TWO-WAY JOIN FOR A BANDED CONTROL.
//
// juce::ComboBoxParameterAttachment assumes one item per step: it maps the
// parameter onto the item INDEX. That is right for every enumeration on this
// instrument and wrong for a banded one, where four items span 128 steps --
// it would ask for item 70 of 4 and show an empty box, and a selection would
// write 0..3 to a control whose rooms begin at 0, 32, 64 and 96.
//
// So banded controls join by VALUE instead. Reading: show the band the
// current value falls in, which is the last breakpoint at or below it, so a
// value of 70 reads HALL rather than nothing. Writing: send the BOTTOM of
// the chosen band, so picking HALL sends 64 and the device lands in HALL.
//
// The parameter itself is untouched -- still 0..127, still one automation
// lane with 128 positions. This is a view onto it, not a narrowing of it,
// which is the whole reason the device publishes bands instead of pretending
// the control is an enumeration.
class BandAttachment final : private juce::ComboBox::Listener
{
public:
    BandAttachment (Fm1Parameter& p, juce::ComboBox& c, const ParameterEntry& e)
        : combo (c), firsts (e.bandFirsts),
          attachment (p, [this] (float v) { showValue (v); }, nullptr)
    {
        combo.addListener (this);
        attachment.sendInitialUpdate();
    }

    ~BandAttachment() override { combo.removeListener (this); }

private:
    void showValue (float denormalised)
    {
        const int v = juce::roundToInt (denormalised);
        int best = -1;
        for (size_t i = 0; i < firsts.size(); ++i)
            if (firsts[i] <= v)
                best = static_cast<int> (i);
        if (best < 0)
            return;
        const int id = firsts[static_cast<size_t> (best)] + 1;
        if (combo.getSelectedId() == id)
            return;
        // dontSendNotification AND the guard: the first stops JUCE calling
        // back, the second covers any path that still does. Without them a
        // device-originated value would be echoed straight back at the
        // device as a write, which is the feedback loop FOLLOW/HOLD exists
        // to keep out of this plugin.
        const juce::ScopedValueSetter<bool> guard (echoing, true);
        combo.setSelectedId (id, juce::dontSendNotification);
    }

    void comboBoxChanged (juce::ComboBox*) override
    {
        if (echoing)
            return;
        const int id = combo.getSelectedId();
        if (id > 0)
            attachment.setValueAsCompleteGesture (static_cast<float> (id - 1));
    }

    juce::ComboBox&  combo;
    std::vector<int> firsts;    // copied: a directory is handed out as a snapshot
    juce::ParameterAttachment attachment;
    bool echoing = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (BandAttachment)
};

class ParamToggleButton final : public juce::ToggleButton
{
public:
    explicit ParamToggleButton (Fm1Parameter& p) : param (p) {}
    Fm1Parameter& parameter() const { return param; }

private:
    Fm1Parameter& param;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamToggleButton)
};

// One labelled control: the device's name for it, and the thing you grab.
class ParamControl final : public juce::Component
{
public:
    ParamControl (Fm1Parameter& parameter, const ParameterEntry& entry, Widget widget)
        : param (parameter), inert (entry.isInert())
    {
        caption.setJustificationType (juce::Justification::centred);
        caption.setInterceptsMouseClicks (false, false);
        caption.setColour (juce::Label::textColourId,
                           inert ? juce::Colours::grey : juce::Colour (0xffc8d2da));
        addAndMakeVisible (caption);

        switch (widget)
        {
            case Widget::toggle:
            {
                auto* b = new ParamToggleButton (param);
                twoWayLabels = entry.enumLabels;
                button.reset (b);
                addAndMakeVisible (b);
                buttonAttach = std::make_unique<juce::ButtonParameterAttachment> (param, *b, nullptr);
                refreshToggleText();
                break;
            }

            case Widget::combo:
            {
                auto* c = new ParamComboBox (param);
                c->setJustificationType (juce::Justification::centred);
                combo.reset (c);
                addAndMakeVisible (c);
                fillCombo (entry);
                // A BANDED CONTROL CANNOT USE THE STOCK ATTACHMENT.
                //
                // ComboBoxParameterAttachment maps the parameter onto the
                // item INDEX -- it assumes one item per step. ROOM has four
                // items across 128 steps, so it would ask for item 70 of 4
                // and show nothing at all, while a write would send 0..3 to
                // a control whose rooms start at 0, 32, 64 and 96.
                //
                // So a banded control gets its own two-way join, by VALUE:
                // the box shows the band the value falls in, and picking a
                // band writes the bottom of its range. Everything else keeps
                // the stock attachment.
                if (entry.isBanded())
                    bandAttach = std::make_unique<BandAttachment> (param, *c, entry);
                else
                    // AFTER the items exist: ComboBoxParameterAttachment maps
                    // the parameter onto the item COUNT, so an empty box
                    // would map every value onto nothing.
                    comboAttach = std::make_unique<juce::ComboBoxParameterAttachment> (param, *c, nullptr);
                break;
            }

            case Widget::slider:
            case Widget::knob:
            case Widget::automatic:
            default:
            {
                auto* s = new ParamSlider (param);
                s->setSliderStyle (widget == Widget::slider
                                       ? juce::Slider::LinearHorizontal
                                       : juce::Slider::RotaryHorizontalVerticalDrag);
                // false => the box is EDITABLE. This is the "or enter new
                // ones" half of the request, and it is one argument.
                s->setTextBoxStyle (juce::Slider::TextBoxBelow, false, 68, 16);
                s->setColour (juce::Slider::textBoxOutlineColourId, juce::Colour (0xff343a41));
                s->setColour (juce::Slider::rotarySliderFillColourId, juce::Colour (0xff5fa8d3));
                s->setColour (juce::Slider::thumbColourId, juce::Colour (0xff8fd0f0));
                s->setDoubleClickReturnValue (true, param.convertFrom0to1 (param.getDefaultValue()));
                s->onContextMenu = [this] { showContextMenu(); };
                slider.reset (s);
                addAndMakeVisible (s);
                sliderAttach = std::make_unique<juce::SliderParameterAttachment> (param, *s, nullptr);
                break;
            }
        }

        setName (param.getName (64));
        refreshCaption();
        setTooltip();
    }

    // The index is found by walking up to the editor, so it cannot be asked
    // from the constructor -- a control has no parent yet. This is the first
    // moment it can be, and after that the editor's refresh keeps it current.
    void parentHierarchyChanged() override { refreshModulation(); }

    // Which control this is. Everything outside that wants to attribute
    // something to a parameter -- provenance, a search palette, a test -- asks
    // here rather than matching on a component name.
    Fm1Parameter& parameter() const { return param; }

    // WHAT REACHES THIS CONTROL. The rows of the matrix whose TARGET names it,
    // newest scan, in slot order. Empty is the common case and costs one map
    // probe; the look and feel reads this straight out of drawRotarySlider.
    const std::vector<ModulationArc>& modulation() const { return mods; }

    // An FX label follows the channel's loaded TYPE, so the caption has to be
    // able to move after construction.
    void refreshCaption()
    {
        // The switch text follows the VALUE, not the name, so it is refreshed
        // before the early return below -- a toggle whose caption never moves
        // would otherwise never update the word it is showing.
        refreshToggleText();
        refreshModulation();

        // A VALUE SET MOVED -- a reverb's ROOM, an FX channel's TYPE. The
        // box itself needs nothing: it reads through the parameter and is
        // already right. The TOOLTIP carries the two ends of the knob in
        // real units, and that is the one thing here that would go stale.
        // Compared by serial rather than by rebuilding the string, so the
        // common case of nothing having moved costs one atomic load.
        const int serial = param.valueSetSerial();
        if (serial != seenValueSerial)
        {
            seenValueSerial = serial;
            valueRange = param.valueRangeText();
            setTooltip();
        }

        const auto full = param.getName (64);
        if (full == captionSource)
            return;
        captionSource = full;
        // The last word or two is the control; the lead is the address in
        // words and is already said by the tab and the selector above.
        caption.setText (shortName (full), juce::dontSendNotification);
        setTooltip();
    }

    void resized() override
    {
        auto r = getLocalBounds();
        caption.setBounds (r.removeFromTop (14));
        if (combo != nullptr)
        {
            combo->setBounds (r.removeFromTop (22).reduced (2, 0));
        }
        else if (button != nullptr)
        {
            // Room for the word beside the box when there is one.
            button->setBounds (twoWayLabels.empty()
                                   ? r.removeFromTop (24).withSizeKeepingCentre (24, 24)
                                   : r.removeFromTop (24).reduced (4, 0));
        }
        else if (slider != nullptr)
        {
            slider->setBounds (r.reduced (1));
        }
    }

    // A box of nothing but switches and drop-downs does not need the height a
    // rotary needs, so a routing table stays compact.
    bool hasRotary() const { return slider != nullptr; }

    // A SWITCH THAT SAYS WHICH WAY IT IS. Two of the two-value controls are
    // genuine on/off, and three are EQ band modes where the positions are
    // called SHELF and HIGHPASS -- a bare checkbox would make those
    // unreadable, so the switch carries the device's word for whichever
    // position it is in. Called from the editor's refresh, because a
    // ButtonParameterAttachment moves the state and knows nothing about text.
    void refreshToggleText()
    {
        if (button == nullptr)
            return;
        const int v = param.intValue();
        const juce::String want =
            v >= 0 && v < static_cast<int> (twoWayLabels.size())
                ? juce::String (twoWayLabels[static_cast<size_t> (v)])
                : juce::String();
        if (button->getButtonText() != want)
            button->setButtonText (want);
    }

private:
    // ===================================================================
    // Modulation (docs/PLUGIN_DESIGN.md §10 step 7)
    // ===================================================================
    //
    // READ-ONLY. This copies what the index already scanned; it never reads a
    // matrix parameter itself and never writes one. The arcs it feeds state a
    // row's CONFIGURED DEPTH and do not move -- §9, and the plugin has
    // parameter values, not modulator outputs.
    void refreshModulation()
    {
        auto* index = ModulationIndex::forComponent (*this);
        const auto* found = index != nullptr ? index->forAddress (param.address())
                                             : nullptr;

        const bool same = (found == nullptr && mods.empty())
                       || (found != nullptr && sameAs (*found));
        if (same)
            return;

        mods = found != nullptr ? *found : std::vector<ModulationArc> {};
        setTooltip();
        if (slider != nullptr)
            slider->repaint();
    }

    bool sameAs (const std::vector<ModulationArc>& other) const
    {
        if (other.size() != mods.size())
            return false;
        for (size_t i = 0; i < other.size(); ++i)
            if (other[i].slot != mods[i].slot
                || other[i].amount != mods[i].amount
                || other[i].sourceName != mods[i].sourceName)
                return false;
        return true;
    }

    // WHAT REACHES IT, AND HOW TO ROUTE SOMETHING ELSE AT IT. §5.3's menu,
    // minus the jump-to-row items: navigating to a matrix row means telling
    // the editor to change tab, and the editor belongs to another round. The
    // rows are listed as facts in the meantime, each in its source's hue.
    void showContextMenu()
    {
        auto* index = ModulationIndex::forComponent (*this);

        juce::PopupMenu menu;
        menu.addSectionHeader (param.getName (64));

        if (mods.empty())
        {
            menu.addItem (1, "Not modulated", false, false);
        }
        else
        {
            int id = 1;
            for (const auto& m : mods)
            {
                juce::String text = "row " + juce::String (m.slot).paddedLeft ('0', 2)
                                  + "   " + m.sourceName + "   "
                                  + (m.amount > 0 ? "+" : "") + juce::String (m.amount);
                if (m.allVoices)
                    text += "   (all voices)";
                menu.addItem (juce::PopupMenu::Item (text)
                                  .setID (id++)
                                  .setEnabled (false)
                                  .setColour (m.hue));
            }
        }

        menu.addSeparator();

        // SEND TO MATRIX -- the lowest-numbered empty row, and §5.3 is
        // emphatic about the failure case: if no row is free, SAY SO. Never
        // silently steal one, because a row index is a published parameter
        // triple and somebody's live automation lane.
        juce::PopupMenu send;
        const int free = index != nullptr ? index->lowestFreeSlot() : 0;
        const int targetValue = index != nullptr ? index->targetValueFor (param.address())
                                                 : -1;
        if (index == nullptr)
        {
            send.addItem (1, "no matrix in this parameter set", false, false);
        }
        else if (targetValue < 0)
        {
            // 207 targets do not cover 494 controls. Saying which way the
            // gap falls is better than a greyed item with no reason on it.
            send.addItem (1, "no matrix target names this control", false, false);
        }
        else if (free <= 0)
        {
            send.addItem (1, "all 32 slots are in use", false, false);
        }
        else
        {
            send.addSectionHeader ("into row " + juce::String (free).paddedLeft ('0', 2));
            for (const auto& s : index->sourceChoices())
                send.addItem (juce::PopupMenu::Item (s.second)
                                  .setID (kSendBase + s.first)
                                  .setColour (sourceHue (s.second)));
        }

        menu.addSubMenu ("Send to matrix...", send);

        juce::Component::SafePointer<ParamControl> self (this);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (this),
                            [self] (int result)
                            {
                                if (self == nullptr || result < kSendBase)
                                    return;
                                if (auto* idx = ModulationIndex::forComponent (*self))
                                    idx->sendToMatrix (self->param.address(),
                                                       result - kSendBase);
                                self->refreshModulation();
                            });
    }

    // Menu ids above this are a SOURCE value. Nothing else in the menu is
    // clickable, so there is no range to collide with.
    static constexpr int kSendBase = 0x6000;

    void fillCombo (const ParameterEntry& entry)
    {
        // ONE ITEM PER STEP, which is the device's own max + 1.
        //
        // The names come from the descriptor's label sets, so a matrix target
        // reads "V1 F1CUT" rather than "37". A firmware from before label
        // sets sends none, and this falls back to the integer -- the
        // drop-down is still the right widget either way: it is a list of the
        // reachable values, in order, and it stops a host or a hand landing
        // between two of them.
        // A BANDED CONTROL IS ONE ITEM PER BAND, NOT PER STEP.
        //
        // ROOM carries four names across a 0..127 knob, so the loop below
        // would build a hundred and twenty-eight items reading ROOM, ROOM,
        // ROOM ... PLATE, PLATE -- which is how a four-way choice becomes
        // unusable while still looking like it works.
        //
        // The item id stays "value + 1", so selection, automation and the
        // device write are completely unchanged; the value it carries is
        // simply the BOTTOM of the band. Picking HALL writes 64, the device
        // lands in HALL, and a DAW envelope still sweeps all 128 steps
        // underneath, because the parameter was never narrowed.
        if (entry.isBanded())
        {
            for (int i = 0; i < static_cast<int> (entry.enumLabels.size()); ++i)
            {
                const int v = entry.bandValue (i);
                if (v >= 0 && v <= param.maxValue())
                    combo->addItem (juce::String (entry.enumLabels[(size_t) i]),
                                    v + 1);
            }
            return;
        }

        for (int v = 0; v <= param.maxValue(); ++v)
            combo->addItem (entry.hasLabels() ? juce::String (entry.labelFor (v))
                                              : juce::String (v),
                            v + 1);
    }

    static juce::String shortName (const juce::String& full)
    {
        // "V2 EQ3 FREQ" -> "FREQ"; "FX1 S11 DECAY" -> "S11 DECAY".
        auto parts = juce::StringArray::fromTokens (full, " ", {});
        if (parts.size() <= 1)
            return full;
        if (parts[0].startsWithChar ('V') && parts[0].length() <= 3)
            parts.remove (0);
        if (parts.size() > 1 && parts[0].containsAnyOf ("0123456789")
            && ! parts[0].startsWithChar ('S'))
            parts.remove (0);
        return parts.joinIntoString (" ");
    }

    void setTooltip()
    {
        const auto a = param.address();
        juce::String t = param.getName (64) + "\n"
                       + "address " + juce::String (a.block) + "/"
                       + juce::String (a.instance) + "/" + juce::String (a.control)
                       + "   id " + juce::String (paramStringId (a))
                       + "\n" + juce::String (param.getNumSteps()) + " steps (0.."
                       + juce::String (param.maxValue()) + ")";

        // WHAT THOSE STEPS ARE, when the device said. The raw range stays on
        // the line above it: that is still what a host automates and what a
        // saved project holds, and a box reading "1.2 kHz" should not make
        // anybody guess what number is in their automation lane.
        if (valueRange.isNotEmpty())
            t += "\n" + valueRange
               + "   (type a value with its unit, or #n for the raw step)";

        if (inert)
            t += "\nThis slot is unused by the effect currently loaded, but it is "
                 "still a stable address and still automatable.";

        // EVERY ROUTING, not just the three the arcs have room for. The arcs
        // are the glance; this is the complete answer, and it is here so that
        // a control reached by four sources is never drawn as though it were
        // reached by three.
        if (! mods.empty())
        {
            t += "\nmodulated by";
            for (const auto& m : mods)
                t += "\n  row " + juce::String (m.slot).paddedLeft ('0', 2) + "  "
                   + m.sourceName + "  " + (m.amount > 0 ? "+" : "")
                   + juce::String (m.amount) + (m.allVoices ? "  (all voices)" : "");
            t += "\n(depth as configured -- nothing here shows a modulator's position)";
        }

        if (slider != nullptr)
            slider->setTooltip (t);
        if (combo != nullptr)
            combo->setTooltip (t);
        if (button != nullptr)
            button->setTooltip (t);
    }

    Fm1Parameter& param;
    const bool inert;
    juce::String valueRange;
    int seenValueSerial = -1;
    juce::Label caption;
    juce::String captionSource;

    // The rows that reach this control, copied from the index. Almost always
    // empty: 26 of 32 slots are free in a typical patch and each filled one
    // reaches one control.
    std::vector<ModulationArc> mods;

    std::unique_ptr<juce::Slider> slider;
    std::unique_ptr<juce::ComboBox> combo;
    std::unique_ptr<juce::ToggleButton> button;
    std::vector<std::string> twoWayLabels;

    std::unique_ptr<juce::SliderParameterAttachment> sliderAttach;
    std::unique_ptr<juce::ComboBoxParameterAttachment> comboAttach;
    std::unique_ptr<BandAttachment> bandAttach;     // instead of comboAttach,
                                                    // when the control is banded
    std::unique_ptr<juce::ButtonParameterAttachment> buttonAttach;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamControl)
};

} // namespace fm1
