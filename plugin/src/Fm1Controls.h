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

#pragma once

#include "Fm1Layout.h"
#include "Fm1Parameter.h"

#include <juce_gui_basics/juce_gui_basics.h>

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

private:
    Fm1Parameter& param;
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
                auto* b = new juce::ToggleButton();
                twoWayLabels = entry.enumLabels;
                button.reset (b);
                addAndMakeVisible (b);
                buttonAttach = std::make_unique<juce::ButtonParameterAttachment> (param, *b, nullptr);
                refreshToggleText();
                break;
            }

            case Widget::combo:
            {
                auto* c = new juce::ComboBox();
                c->setJustificationType (juce::Justification::centred);
                combo.reset (c);
                addAndMakeVisible (c);
                fillCombo (entry);
                // AFTER the items exist: ComboBoxParameterAttachment maps the
                // parameter onto the item COUNT, so an empty box would map
                // every value onto nothing.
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

    // An FX label follows the channel's loaded TYPE, so the caption has to be
    // able to move after construction.
    void refreshCaption()
    {
        // The switch text follows the VALUE, not the name, so it is refreshed
        // before the early return below -- a toggle whose caption never moves
        // would otherwise never update the word it is showing.
        refreshToggleText();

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
        if (inert)
            t += "\nThis slot is unused by the effect currently loaded, but it is "
                 "still a stable address and still automatable.";
        if (slider != nullptr)
            slider->setTooltip (t);
        if (combo != nullptr)
            combo->setTooltip (t);
        if (button != nullptr)
            button->setTooltip (t);
    }

    Fm1Parameter& param;
    const bool inert;
    juce::Label caption;
    juce::String captionSource;

    std::unique_ptr<juce::Slider> slider;
    std::unique_ptr<juce::ComboBox> combo;
    std::unique_ptr<juce::ToggleButton> button;
    std::vector<std::string> twoWayLabels;

    std::unique_ptr<juce::SliderParameterAttachment> sliderAttach;
    std::unique_ptr<juce::ComboBoxParameterAttachment> comboAttach;
    std::unique_ptr<juce::ButtonParameterAttachment> buttonAttach;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ParamControl)
};

} // namespace fm1
