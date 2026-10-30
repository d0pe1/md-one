// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1LookAndFeel.h"

// Read-only, and only for one thing: telling a ParamControl's caption apart
// from every other Label in the window, so the caption treatment lands on the
// 494 captions and on nothing else. Nothing here modifies Fm1Controls.h and
// nothing here depends on how a ParamControl works.
#include "Fm1Controls.h"

namespace fm1
{

namespace
{

// The marker that says a control has already had its hover listener attached.
// Lives on the component, so it is exactly as long-lived as the component and
// there is no table of raw pointers to go stale.
const juce::Identifier kHoverHooked ("fm1_hover_hooked");

// The section ramp. §6's table and nothing else may be added to it without
// the table moving first.
juce::Colour rawSectionHue (Section s)
{
    switch (s)
    {
        case Section::voice:  return juce::Colour (0xffd9a441);  // amber
        case Section::filter: return juce::Colour (0xff5fb87a);  // green
        case Section::amp:    return juce::Colour (0xff5fa8d3);  // blue
        case Section::mod:    return juce::Colour (0xff9b7fd4);  // violet
        case Section::matrix: return juce::Colour (0xffcc6f9e);  // magenta
        case Section::fx:     return juce::Colour (0xff49b5b0);  // teal
        case Section::mix:    return juce::Colour (0xff7f8c99);  // slate
        case Section::device: return colour::deviceAccent;       // cool white
        case Section::none:   break;
    }
    return colour::textSecondary;
}

// The source ramp, indexed by the device's SOURCE byte. Fourteen saturated
// hues walked once around the wheel so that no two adjacent modulators are
// adjacent colours, plus index 0 for "---".
//
// §6 forbids hue from carrying state on its own, and nothing here does: a
// chip wears its name as well as its colour, and this ramp exists so that the
// NAME has a consistent colour beside it, not instead of it.
const juce::Colour kSourceHues[kNumSourceHues] =
{
    juce::Colour (0xff5c656c),  //  0  ---      (text.dim: an unfilled row)
    juce::Colour (0xffe05c5c),  //  1  LFO1     red
    juce::Colour (0xffe0864a),  //  2  LFO2     orange
    juce::Colour (0xffe8c44e),  //  3  LFO3     yellow
    juce::Colour (0xffb7d44a),  //  4  LFO4     lime
    juce::Colour (0xff6fcf6f),  //  5  DRIFT    green
    juce::Colour (0xff4ec9a0),  //  6  VCA      spring
    juce::Colour (0xff46c2d4),  //  7  EN1      cyan
    juce::Colour (0xff4ea3e8),  //  8  EN2      azure
    juce::Colour (0xff6f86e8),  //  9  EN3      indigo
    juce::Colour (0xff9b6fe0),  // 10  EN4      violet
    juce::Colour (0xffc76fe0),  // 11  VEL      purple
    juce::Colour (0xffe06fc0),  // 12  KEY      magenta
    juce::Colour (0xffe8638f),  // 13  RND      pink
    juce::Colour (0xffc98a6a),  // 14  RNDQ     clay
};

// Is this Label the device's name for a control, rather than one of the
// window's own pieces of prose?
bool isControlCaption (juce::Label& label)
{
    return ! label.isEditable()
        && dynamic_cast<ParamControl*> (label.getParentComponent()) != nullptr;
}

// Is this Label a slider's value box? Those are the 494 numbers §6 wants in
// monospace, and the only labels that wear the hover-only outline.
bool isValueBox (juce::Label& label)
{
    return dynamic_cast<juce::Slider*> (label.getParentComponent()) != nullptr;
}

void repaintHoverTarget (juce::Component* c)
{
    for (; c != nullptr; c = c->getParentComponent())
    {
        if (dynamic_cast<juce::Slider*> (c) != nullptr
            || dynamic_cast<juce::ComboBox*> (c) != nullptr)
        {
            c->repaint();
            return;
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------

juce::Colour sectionHue (Section s) { return rawSectionHue (s); }

juce::Colour sectionWash (Section s)
{
    if (s == Section::none)
        return colour::bgGroup;
    return colour::bgGroup.interpolatedWith (rawSectionHue (s), 0.08f);
}

juce::Colour sectionEdge (Section s) { return rawSectionHue (s); }

juce::Colour sectionCaption (Section s) { return rawSectionHue (s).withAlpha (0.7f); }

juce::Colour sourceHue (int sourceIndex)
{
    // A firmware that grew a source must still be drawable (§3's OTHER tab is
    // the same argument), so an index past the end falls back rather than
    // asserting.
    if (sourceIndex < 0 || sourceIndex >= kNumSourceHues)
        return colour::textPrimary;
    return kSourceHues[sourceIndex];
}

juce::Font sansFont (float height, bool semibold)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultSansSerifFontName(),
                                          height,
                                          semibold ? juce::Font::bold : juce::Font::plain));
}

juce::Font monoFont (float height)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(),
                                          height, juce::Font::plain));
}

juce::Font captionFont()
{
    // Tracking is quoted in pixels by §6 and JUCE wants it as a fraction of
    // the height, so it is divided here rather than being written down twice.
    return sansFont (metric::captionHeight)
        .withExtraKerningFactor (metric::captionTracking / metric::captionHeight);
}

// ---------------------------------------------------------------------------

void Fm1LookAndFeel::HoverRepaint::mouseEnter (const juce::MouseEvent& e)
{
    repaintHoverTarget (e.eventComponent);
}

void Fm1LookAndFeel::HoverRepaint::mouseExit (const juce::MouseEvent& e)
{
    repaintHoverTarget (e.eventComponent);
}

void Fm1LookAndFeel::hookHover (juce::Component& c)
{
    if (c.getProperties().contains (kHoverHooked))
        return;
    c.getProperties().set (kHoverHooked, true);
    c.addMouseListener (&hover, true);
}

// ---------------------------------------------------------------------------

Fm1LookAndFeel& Fm1LookAndFeel::shared()
{
    static Fm1LookAndFeel instance;
    return instance;
}

Fm1LookAndFeel::Fm1LookAndFeel()
{
    using namespace juce;

    // The scheme first, because setColourScheme re-initialises every colour
    // id; the explicit ones below then have the last word.
    setColourScheme ({ colour::bgApp,        // windowBackground
                       colour::bgGroup,      // widgetBackground
                       colour::bgGroup,      // menuBackground
                       colour::line,         // outline
                       colour::textPrimary,  // defaultText
                       colour::line,         // defaultFill
                       colour::textPrimary,  // highlightedText
                       colour::accent,       // highlightedFill
                       colour::textPrimary });  // menuText

    setColour (ResizableWindow::backgroundColourId,     colour::bgApp);
    setColour (DocumentWindow::textColourId,            colour::textPrimary);

    setColour (TabbedComponent::backgroundColourId,     colour::bgPage);
    setColour (TabbedComponent::outlineColourId,        Colours::transparentBlack);
    setColour (TabbedButtonBar::tabOutlineColourId,     Colours::transparentBlack);
    setColour (TabbedButtonBar::frontOutlineColourId,   Colours::transparentBlack);
    setColour (TabbedButtonBar::tabTextColourId,        colour::textSecondary);
    setColour (TabbedButtonBar::frontTextColourId,      colour::textPrimary);

    setColour (Label::textColourId,                     colour::textPrimary);
    setColour (Label::backgroundColourId,               Colours::transparentBlack);
    setColour (Label::outlineColourId,                  Colours::transparentBlack);
    setColour (Label::textWhenEditingColourId,          colour::textPrimary);
    setColour (Label::backgroundWhenEditingColourId,    colour::bgApp);
    setColour (Label::outlineWhenEditingColourId,       colour::accent);

    setColour (Slider::backgroundColourId,              colour::line);
    setColour (Slider::trackColourId,                   colour::accent);
    setColour (Slider::thumbColourId,                   colour::textPrimary);
    setColour (Slider::rotarySliderFillColourId,        colour::accent);
    setColour (Slider::rotarySliderOutlineColourId,     colour::line);
    setColour (Slider::textBoxTextColourId,             colour::textPrimary);
    setColour (Slider::textBoxBackgroundColourId,       Colours::transparentBlack);
    setColour (Slider::textBoxOutlineColourId,          Colours::transparentBlack);
    setColour (Slider::textBoxHighlightColourId,        colour::accent.withAlpha (0.30f));

    setColour (ComboBox::backgroundColourId,            colour::bgApp);
    setColour (ComboBox::textColourId,                  colour::textPrimary);
    setColour (ComboBox::outlineColourId,               Colours::transparentBlack);
    setColour (ComboBox::focusedOutlineColourId,        colour::accent);
    setColour (ComboBox::buttonColourId,                Colours::transparentBlack);
    setColour (ComboBox::arrowColourId,                 colour::textSecondary);

    setColour (PopupMenu::backgroundColourId,           colour::bgGroup);
    setColour (PopupMenu::textColourId,                 colour::textPrimary);
    setColour (PopupMenu::headerTextColourId,           colour::textSecondary);
    setColour (PopupMenu::highlightedBackgroundColourId, colour::line);
    setColour (PopupMenu::highlightedTextColourId,      colour::textPrimary);

    setColour (TextButton::buttonColourId,              colour::bgGroup);
    setColour (TextButton::buttonOnColourId,            colour::line);
    setColour (TextButton::textColourOffId,             colour::textPrimary);
    setColour (TextButton::textColourOnId,              colour::textPrimary);

    setColour (ToggleButton::textColourId,              colour::textPrimary);
    setColour (ToggleButton::tickColourId,              colour::accent);
    setColour (ToggleButton::tickDisabledColourId,      colour::textDim);

    setColour (TextEditor::backgroundColourId,          colour::bgApp);
    setColour (TextEditor::textColourId,                colour::textPrimary);
    setColour (TextEditor::outlineColourId,             colour::line);
    setColour (TextEditor::focusedOutlineColourId,      colour::accent);
    setColour (TextEditor::highlightColourId,           colour::accent.withAlpha (0.30f));
    setColour (TextEditor::highlightedTextColourId,     colour::textPrimary);
    setColour (TextEditor::shadowColourId,              Colours::transparentBlack);
    setColour (CaretComponent::caretColourId,           colour::accent);

    setColour (ListBox::backgroundColourId,             colour::bgApp);
    setColour (ListBox::outlineColourId,                colour::line);
    setColour (ListBox::textColourId,                   colour::textPrimary);

    setColour (ScrollBar::backgroundColourId,           Colours::transparentBlack);
    setColour (ScrollBar::thumbColourId,                colour::textDim);
    setColour (ScrollBar::trackColourId,                Colours::transparentBlack);

    setColour (TooltipWindow::backgroundColourId,       colour::bgGroup);
    setColour (TooltipWindow::textColourId,             colour::textPrimary);
    setColour (TooltipWindow::outlineColourId,          colour::line);

    setColour (AlertWindow::backgroundColourId,         colour::bgPage);
    setColour (AlertWindow::textColourId,               colour::textPrimary);
    setColour (AlertWindow::outlineColourId,            colour::line);
}

Fm1LookAndFeel::~Fm1LookAndFeel() = default;

// --- sliders ---------------------------------------------------------------

void Fm1LookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPosProportional, float rotaryStartAngle,
                                       float rotaryEndAngle, juce::Slider& slider)
{
    using namespace juce;

    hookHover (slider);

    auto bounds = Rectangle<int> (x, y, width, height).toFloat().reduced (2.0f);
    const float radius = jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    if (radius < 3.0f)
        return;

    const auto centre = bounds.getCentre();
    const float thickness = jmin (metric::ringThickness, radius * 0.35f);
    const float ringR = radius - thickness * 0.5f;
    const float angle = rotaryStartAngle
                      + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);
    const float dim = slider.isEnabled() ? 1.0f : 0.45f;

    // FLAT RING. No bevel, no gradient, no cap -- §6 and §12.2.
    Path track;
    track.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f,
                         rotaryStartAngle, rotaryEndAngle, true);
    g.setColour (slider.findColour (Slider::rotarySliderOutlineColourId)
                       .withMultipliedAlpha (dim));
    g.strokePath (track, PathStrokeType (thickness, PathStrokeType::curved,
                                         PathStrokeType::butt));

    const auto fill = slider.findColour (Slider::rotarySliderFillColourId)
                            .withMultipliedAlpha (dim);

    if (angle > rotaryStartAngle + 1.0e-3f)
    {
        Path value;
        value.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f,
                             rotaryStartAngle, angle, true);
        g.setColour (fill);
        g.strokePath (value, PathStrokeType (thickness, PathStrokeType::curved,
                                             PathStrokeType::butt));
    }

    // One radial tick, because an arc states the quantity and a tick states
    // the position -- and at S size the arc alone is a few pixels long.
    const float rootR = ringR - thickness * 0.5f - 1.5f;
    const float tipR = jmax (rootR - radius * 0.38f, 1.0f);
    if (rootR > tipR)
    {
        Path tick;
        tick.addLineSegment (Line<float> (0.0f, -rootR, 0.0f, -tipR), 1.4f);
        tick.applyTransform (AffineTransform::rotation (angle)
                                 .translated (centre.x, centre.y));
        g.setColour (fill.brighter (0.4f));
        g.fillPath (tick);
    }
}

void Fm1LookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPos, float minSliderPos, float maxSliderPos,
                                       juce::Slider::SliderStyle style, juce::Slider& slider)
{
    using namespace juce;

    hookHover (slider);

    if (style != Slider::LinearHorizontal && style != Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos,
                                          minSliderPos, maxSliderPos, style, slider);
        return;
    }

    const bool horizontal = (style == Slider::LinearHorizontal);
    const float dim = slider.isEnabled() ? 1.0f : 0.45f;
    auto area = Rectangle<int> (x, y, width, height).toFloat();

    const float trackSize = 4.0f;
    auto track = horizontal
                   ? Rectangle<float> (area.getX(), area.getCentreY() - trackSize * 0.5f,
                                       area.getWidth(), trackSize)
                   : Rectangle<float> (area.getCentreX() - trackSize * 0.5f, area.getY(),
                                       trackSize, area.getHeight());

    g.setColour (slider.findColour (Slider::backgroundColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (track, trackSize * 0.5f);

    // §6 wants the matrix AMOUNT drawn from its centre detent. That needs the
    // parameter's bipolarity, which a LookAndFeel is not told, so the bar is
    // left-origin here and the centre-origin version lands with the matrix
    // rewrite in step 4 where the parameter is in hand. Guessing bipolarity
    // from the double-click default would be wrong for every control whose
    // default happens to sit mid-range.
    auto filled = track;
    if (horizontal)
        filled = filled.withRight (jlimit (track.getX(), track.getRight(), sliderPos));
    else
        filled = filled.withTop (jlimit (track.getY(), track.getBottom(), sliderPos));

    g.setColour (slider.findColour (Slider::trackColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (filled, trackSize * 0.5f);

    const float thumbLong = 3.0f;
    const float thumbShort = horizontal ? jmin (area.getHeight(), 16.0f)
                                        : jmin (area.getWidth(), 16.0f);
    auto thumb = horizontal
                   ? Rectangle<float> (sliderPos - thumbLong * 0.5f,
                                       area.getCentreY() - thumbShort * 0.5f,
                                       thumbLong, thumbShort)
                   : Rectangle<float> (area.getCentreX() - thumbShort * 0.5f,
                                       sliderPos - thumbLong * 0.5f,
                                       thumbShort, thumbLong);

    g.setColour (slider.findColour (Slider::thumbColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (thumb, 1.5f);
}

juce::Label* Fm1LookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (slider);

    // The outline is drawn by drawLabel on hover and focus only, so whatever
    // the slider's textBoxOutlineColourId says is deliberately discarded:
    // every one of 494 permanent borders is 494 cages (§2, Valhalla).
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::textColourId,
                  slider.findColour (juce::Slider::textBoxTextColourId));
    hookHover (slider);
    return l;
}

// --- labels, and therefore every value box ---------------------------------

juce::Font Fm1LookAndFeel::getLabelFont (juce::Label& label)
{
    // MONOSPACE FOR EVERY NUMBER (§6). The reason is mechanical rather than
    // decorative: these reflow under a 30 Hz timer if the digits are
    // proportional.
    if (isValueBox (label))
        return monoFont (metric::valueHeight);

    if (isControlCaption (label))
        return captionFont();

    // Everything else -- the status line, the consoles, the telemetry -- has
    // already chosen its own font and this must not stamp on it.
    return label.getFont();
}

void Fm1LookAndFeel::drawLabel (juce::Graphics& g, juce::Label& label)
{
    using namespace juce;

    const bool valueBox = isValueBox (label);

    if (! label.isBeingEdited())
    {
        const auto bg = label.findColour (Label::backgroundColourId);
        if (! bg.isTransparent())
        {
            g.setColour (bg);
            g.fillRect (label.getLocalBounds());
        }

        const auto f = getLabelFont (label);
        const float alpha = label.isEnabled() ? 1.0f : 0.5f;
        auto text = label.findColour (Label::textColourId).withMultipliedAlpha (alpha);
        if (valueBox && ! label.isEnabled())
            text = colour::textDim;

        g.setColour (text);
        g.setFont (f);

        const auto area = label.getBorderSize().subtractedFrom (label.getLocalBounds());
        g.drawFittedText (label.getText(), area, label.getJustificationType(),
                          jmax (1, (int) ((float) area.getHeight() / f.getHeight())),
                          label.getMinimumHorizontalScale());
    }

    if (valueBox)
    {
        // NO OUTLINE UNTIL HOVER OR FOCUS. §6 calls removing the permanent
        // one the largest single noise reduction available, and it is: 494
        // rectangles stop competing with 494 numbers.
        auto* parent = label.getParentComponent();
        const bool hot = label.isBeingEdited()
                      || label.hasKeyboardFocus (true)
                      || (parent != nullptr && parent->isMouseOverOrDragging (true));
        if (hot)
        {
            g.setColour (label.isBeingEdited() ? colour::accent
                                               : colour::line.brighter (0.35f));
            g.drawRoundedRectangle (label.getLocalBounds().toFloat().reduced (0.5f),
                                    2.0f, 1.0f);
        }
        return;
    }

    const auto outline = label.findColour (Label::outlineColourId);
    if (! outline.isTransparent())
    {
        g.setColour (outline);
        g.drawRect (label.getLocalBounds());
    }
}

// --- combo boxes -----------------------------------------------------------

void Fm1LookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool isButtonDown,
                                   int, int, int, int, juce::ComboBox& box)
{
    using namespace juce;

    hookHover (box);

    auto bounds = Rectangle<int> (0, 0, width, height).toFloat().reduced (0.5f);
    const float dim = box.isEnabled() ? 1.0f : 0.45f;

    g.setColour (box.findColour (ComboBox::backgroundColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (bounds, 2.0f);

    const bool hot = isButtonDown || box.isPopupActive()
                  || box.isMouseOverOrDragging (true)
                  || box.hasKeyboardFocus (true);

    if (hot && box.isEnabled())
    {
        g.setColour (box.hasKeyboardFocus (true)
                         ? box.findColour (ComboBox::focusedOutlineColourId)
                         : colour::line.brighter (0.35f));
        g.drawRoundedRectangle (bounds, 2.0f, 1.0f);

        // CARET ON HOVER ONLY (§6). A drop-down that is only sometimes used
        // does not need a permanent arrow saying so.
        const float cw = 7.0f, ch = 4.0f;
        const float cx = bounds.getRight() - cw - 5.0f;
        const float cy = bounds.getCentreY() - ch * 0.5f;
        Path caret;
        caret.addTriangle (cx, cy, cx + cw, cy, cx + cw * 0.5f, cy + ch);
        g.setColour (box.findColour (ComboBox::arrowColourId));
        g.fillPath (caret);
    }
}

juce::Font Fm1LookAndFeel::getComboBoxFont (juce::ComboBox& box)
{
    return sansFont (juce::jmin (12.0f, (float) box.getHeight() * 0.6f));
}

void Fm1LookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    // The caret only appears on hover, so the text keeps a constant box and
    // never shuffles sideways when the mouse arrives.
    label.setBounds (4, 1, box.getWidth() - 16, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

juce::Label* Fm1LookAndFeel::createComboBoxTextBox (juce::ComboBox& box)
{
    auto* l = LookAndFeel_V4::createComboBoxTextBox (box);
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    hookHover (box);
    return l;
}

// --- buttons ---------------------------------------------------------------

void Fm1LookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                                       bool shouldDrawButtonAsHighlighted, bool)
{
    using namespace juce;

    // A TWO-POSITION PILL, not a checkbox (§6). The thumb's position is the
    // state and the word rides on the thumb, so what the control does is
    // readable without touching it.
    auto bounds = button.getLocalBounds().toFloat().reduced (1.0f);
    const float h = jmin (bounds.getHeight(), 20.0f);
    auto track = bounds.withHeight (h).withY (bounds.getCentreY() - h * 0.5f);
    if (track.getWidth() < 12.0f || h < 8.0f)
        return;

    const float r = h * 0.5f;
    const bool on = button.getToggleState();
    const float dim = button.isEnabled() ? 1.0f : 0.45f;

    g.setColour (colour::bgApp.withMultipliedAlpha (dim));
    g.fillRoundedRectangle (track, r);
    g.setColour ((shouldDrawButtonAsHighlighted ? colour::line.brighter (0.4f)
                                                : colour::line).withMultipliedAlpha (dim));
    g.drawRoundedRectangle (track.reduced (0.5f), r, 1.0f);

    auto inner = track.reduced (2.0f);
    auto thumb = inner.withWidth (inner.getWidth() * 0.5f);
    if (on)
        thumb.setX (inner.getCentreX());

    g.setColour (colour::textSecondary.withAlpha (0.22f * dim));
    g.fillRoundedRectangle (thumb, jmax (1.0f, r - 2.0f));

    const auto text = button.getButtonText();
    const auto font = sansFont (jmin (11.0f, h - 7.0f));
    g.setFont (font);

    if (text.isNotEmpty())
    {
        // THE DEVICE'S OWN WORD for whichever position this is. Both words at
        // once is what §6 asks for and it is not reachable from here: the
        // pair lives in ParamControl::twoWayLabels and a LookAndFeel is only
        // handed the button, whose text is the current position. See the
        // report accompanying this step.
        g.setColour (colour::textPrimary.withMultipliedAlpha (dim));
        g.drawFittedText (text, thumb.toNearestInt(), Justification::centred, 1);
    }
    else if (inner.getWidth() >= 44.0f)
    {
        // Nothing named the positions, so they are what they are.
        auto left = inner.withWidth (inner.getWidth() * 0.5f).toNearestInt();
        auto right = inner.withLeft (inner.getCentreX()).toNearestInt();
        g.setColour ((on ? colour::textDim : colour::textPrimary).withMultipliedAlpha (dim));
        g.drawFittedText ("OFF", left, Justification::centred, 1);
        g.setColour ((on ? colour::textPrimary : colour::textDim).withMultipliedAlpha (dim));
        g.drawFittedText ("ON", right, Justification::centred, 1);
    }
    else
    {
        g.setColour (colour::textPrimary.withMultipliedAlpha (dim));
        g.fillEllipse (thumb.withSizeKeepingCentre (jmin (thumb.getWidth(), h - 9.0f),
                                                    jmin (thumb.getHeight(), h - 9.0f)));
    }
}

void Fm1LookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                           const juce::Colour& backgroundColour,
                                           bool shouldDrawButtonAsHighlighted,
                                           bool shouldDrawButtonAsDown)
{
    using namespace juce;

    auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = backgroundColour;
    if (shouldDrawButtonAsDown)
        fill = fill.brighter (0.25f);
    else if (shouldDrawButtonAsHighlighted)
        fill = fill.brighter (0.12f);
    if (! button.isEnabled())
        fill = fill.withMultipliedAlpha (0.45f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, 3.0f);
    g.setColour (shouldDrawButtonAsHighlighted ? colour::line.brighter (0.4f) : colour::line);
    g.drawRoundedRectangle (bounds, 3.0f, 1.0f);
}

juce::Font Fm1LookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return sansFont (juce::jmin (13.0f, (float) buttonHeight * 0.55f));
}

// --- tabs ------------------------------------------------------------------

void Fm1LookAndFeel::drawTabButton (juce::TabBarButton& button, juce::Graphics& g,
                                    bool isMouseOver, bool)
{
    using namespace juce;

    auto area = button.getActiveArea().toFloat();
    const bool front = button.getToggleState();

    g.setColour (front ? colour::bgPage
                       : (isMouseOver ? colour::bgGroup : colour::bgApp));
    g.fillRect (area);

    if (front)
    {
        // THE PAGE'S OWN HUE, so the tab bar and the page agree before you
        // read either (§2, u-he). Keyed on the tab's NAME through the same
        // rule table the groups on that page are tinted from, because a
        // LookAndFeel is handed a button and never the Tab behind it -- and
        // a name no rule mentions (Device, Librarian, Telemetry, All) has no
        // section, which is right: they are plugin utilities, not instrument
        // pages, and §3 moves them off this bar entirely.
        g.setColour (sectionEdge (
            Layout::sectionForTab (button.getButtonText().trim().toStdString())));
        g.fillRect (area.withHeight (2.0f));
    }

    g.setColour (front ? colour::textPrimary
                       : (isMouseOver ? colour::textSecondary.brighter (0.35f)
                                      : colour::textSecondary));
    g.setFont (getTabButtonFont (button, area.getHeight()));
    g.drawFittedText (button.getButtonText().trim(), area.toNearestInt(),
                      Justification::centred, 1);
}

juce::Font Fm1LookAndFeel::getTabButtonFont (juce::TabBarButton& button, float)
{
    return sansFont (metric::tabHeight, button.getToggleState());
}

void Fm1LookAndFeel::drawTabAreaBehindFrontButton (juce::TabbedButtonBar&, juce::Graphics& g,
                                                   int w, int h)
{
    // One line, and it is the only line (§6). No shadow, no gradient.
    g.setColour (colour::line);
    g.fillRect (0, h - 1, w, 1);
}

// --- the rest of the furniture ---------------------------------------------

void Fm1LookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar& bar, int x, int y,
                                    int width, int height, bool isScrollbarVertical,
                                    int thumbStartPosition, int thumbSize,
                                    bool isMouseOver, bool isMouseDown)
{
    using namespace juce;

    if (thumbSize <= 0)
        return;

    auto thumb = isScrollbarVertical
                   ? Rectangle<int> (x + 2, thumbStartPosition, width - 4, thumbSize)
                   : Rectangle<int> (thumbStartPosition, y + 2, thumbSize, height - 4);

    auto c = bar.findColour (ScrollBar::thumbColourId);
    if (isMouseDown)
        c = c.brighter (0.4f);
    else if (isMouseOver)
        c = c.brighter (0.2f);

    g.setColour (c);
    g.fillRoundedRectangle (thumb.toFloat(), (float) jmin (thumb.getWidth(), thumb.getHeight()) * 0.5f);
}

void Fm1LookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height,
                                               juce::TextEditor& editor)
{
    g.setColour (editor.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (juce::Rectangle<int> (0, 0, width, height).toFloat(), 2.0f);
}

void Fm1LookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height,
                                            juce::TextEditor& editor)
{
    if (! editor.isEnabled())
        return;

    const bool focused = editor.hasKeyboardFocus (true);
    g.setColour (focused ? editor.findColour (juce::TextEditor::focusedOutlineColourId)
                         : editor.findColour (juce::TextEditor::outlineColourId));
    g.drawRoundedRectangle (juce::Rectangle<int> (0, 0, width, height).toFloat().reduced (0.5f),
                            2.0f, 1.0f);
}

juce::Font Fm1LookAndFeel::getPopupMenuFont()
{
    return sansFont (13.0f);
}

void Fm1LookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text,
                                  int width, int height)
{
    using namespace juce;

    auto bounds = Rectangle<int> (0, 0, width, height);
    g.setColour (findColour (TooltipWindow::backgroundColourId));
    g.fillRect (bounds);
    g.setColour (findColour (TooltipWindow::outlineColourId));
    g.drawRect (bounds, 1);

    // The tooltip carries the parameter's address and its step count, which
    // are numbers, so it is the monospaced family (§6).
    g.setColour (findColour (TooltipWindow::textColourId));
    g.setFont (monoFont (12.0f));
    g.drawFittedText (text, bounds.reduced (6, 4), Justification::centredLeft, 10, 0.9f);
}

} // namespace fm1
