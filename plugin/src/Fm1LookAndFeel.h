// SPDX-License-Identifier: GPL-3.0-only
//
// THE VISUAL LANGUAGE, IN ONE PLACE.
//
// docs/PLUGIN_DESIGN.md §6 is the specification and this is its executable
// form: the base ramp, the section hues, the source hues, two fonts, and the
// drawing of every control JUCE hands to a LookAndFeel. Step 1 of §10 -- it
// moves nothing, re-clusters nothing, and changes no page structure. The
// window simply stops looking like a form.
//
// NO ASSETS. Everything here is juce::Path, juce::Graphics and two font
// families the operating system already has, which is §12.3: the VST3 stays
// small, every DPI is correct for free, and there is no asset pipeline to
// keep in step with a parameter set that comes off the wire.
//
// ===========================================================================
// THE ONE RULE TWO IMPLEMENTERS WILL GET WRONG (§6, stated there for exactly
// this reason):
//
//     SECTION hues appear ONLY as desaturated backgrounds -- an 8 % wash over
//     bg.group, a 2 px top edge, a caption at 70 %.
//
//     SOURCE hues appear ONLY as saturated foreground -- modulator chips,
//     modulation arcs, a 6 % row tint.
//
// They are two different ramps with two different jobs and they are kept in
// two separately named functions below, `sectionHue()` and `sourceHue()`, so
// that confusing them has to be done on purpose. A section is WHERE a control
// lives; a source is WHAT is moving it. Nothing is ever both.
// ===========================================================================
//
// WHAT STEP 1 DOES NOT DO. The section hues are defined here and consumed by
// nobody yet: `LayoutRule` grows its `section` field in step 2, and painting
// the wash and the edge is step 2's work in Fm1SynthPages.cpp. They are
// written now so that step 2 is a wiring job rather than a colour-picking
// one. Likewise the source ramp waits for step 6's modulator strip.

#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace fm1
{

// ---------------------------------------------------------------------------
// The base ramp. §6's table, verbatim.
//
// `inline const` rather than a function: C++17 gives one object across every
// translation unit, and juce::Colour's uint32 constructor is not constexpr.

namespace colour
{

inline const juce::Colour bgApp         { 0xff121416 };  // behind everything
inline const juce::Colour bgPage        { 0xff191c1f };  // a tab's content area
inline const juce::Colour bgGroup       { 0xff1f2328 };  // a group box, before its tint
inline const juce::Colour line          { 0xff2b3137 };  // the only line colour, used sparingly
inline const juce::Colour textPrimary   { 0xffe3e8ec };  // values, names
inline const juce::Colour textSecondary { 0xff8c969e };  // captions
inline const juce::Colour textDim       { 0xff5c656c };  // inert slots, empty matrix rows

// Two further facts §6 and §7 name but the table above does not carry.
//
// `deviceAccent` is §6's cool white: it means "this came from the other side
// of the cable" and nothing else. `inFlight` is §7's amber: host has moved on,
// device has not acknowledged. Neither is a section hue and neither is a
// source hue -- they are provenance, which is a third thing (§8.3).
inline const juce::Colour deviceAccent  { 0xffcfe3ee };
inline const juce::Colour inFlight      { 0xffd9a441 };

// The default fill for a value arc until step 2 gives every group its section
// hue. Deliberately the AMP/ENV blue, because that is the one hue already in
// the code and the one the window has always been: step 1 is not the place to
// introduce a colour nobody asked for.
inline const juce::Colour accent        { 0xff5fa8d3 };

} // namespace colour

// ---------------------------------------------------------------------------
// Sections. §6's hue table.
//
// Step 2 adds `Section section` to LayoutRule and the kRules table names one
// of these per group. Nothing reads it yet.

enum class Section
{
    none,       // no tint; the group paints bg.group bare
    voice,      // OSC / PITCH / voice character   amber
    filter,     // FILTER 1, FILTER 2, EQ          green
    amp,        // AMP / ENV                       blue
    mod,        // LFOs and mod envelopes          violet
    matrix,     // the modulation matrix           magenta
    fx,         // FX, SLOTS                       teal
    mix,        // MIX, ROUTE, master              slate
    device,     // device-originated events        cool white
};

// The hue itself. BACKGROUND USE ONLY except for the 2 px edge and the
// caption -- see the rule at the top of this file.
juce::Colour sectionHue (Section);

// bg.group with the section's 8 % wash already applied. This is what a group
// box fills with; it is not a hue and it is not meant to be read as one.
juce::Colour sectionWash (Section);

// The 2 px fully-saturated top edge. The one saturated use a section hue has.
juce::Colour sectionEdge (Section);

// The group's caption: the hue at 70 %.
juce::Colour sectionCaption (Section);

// ---------------------------------------------------------------------------
// Sources. A separate, fixed ramp, indexed by the device's own SOURCE byte.
//
// The order is FM1_MODSRC_NAME in dsp/engine/fm1_params.h and it is not a
// list typed in here: index 0 is "---", 1..14 are LFO1..LFO4, DRIFT, VCA,
// EN1..EN4, VEL, KEY, RND, RNDQ. The firmware appends at the top of the range
// whenever a source is added, so an index that exists today means the same
// thing tomorrow -- and an index past the end of this ramp falls back to
// text.primary rather than asserting, because a firmware that grew a source
// must still be drawable.
//
// FOREGROUND USE ONLY: chips, arcs, a 6 % row tint. Never a panel background.
inline constexpr int kNumSourceHues = 15;

juce::Colour sourceHue (int sourceIndex);

// ---------------------------------------------------------------------------
// Type. §6: two families and the split is semantic -- sans for names,
// monospace for every number, because a number that changes under a timer
// must not reflow.

juce::Font sansFont (float height, bool semibold = false);
juce::Font monoFont (float height);

// 11 px ALL CAPS with +0.5 px tracking. The device's own typographic habit,
// and it is what makes the window read as an instrument rather than an app.
// The device already sends its names in capitals, so nothing is transformed.
juce::Font captionFont();

// ---------------------------------------------------------------------------
// Metrics. §6's density table and the three rotary sizes.
//
// The sizes encode importance -- L for the ~40 performance controls, M for
// everything, S for the advanced drawers -- which does more for 494
// parameters than any amount of colour. Choosing WHICH control gets which
// size is layout, so it is step 2's and later; the numbers live here so there
// is one place they are written down.

namespace metric
{

inline constexpr float rotaryLarge   = 56.0f;
inline constexpr float rotaryMedium  = 40.0f;
inline constexpr float rotarySmall   = 28.0f;
inline constexpr float ringThickness = 2.5f;   // the whole of §6's "flat ring"

inline constexpr float captionHeight    = 11.0f;
inline constexpr float captionTracking  = 0.5f;   // pixels, not a factor
inline constexpr float groupTitleHeight = 12.0f;
inline constexpr float tabHeight        = 13.0f;
inline constexpr float valueHeight      = 12.0f;

inline constexpr int cellWidth    = 76;   // §6's proposed M cell
inline constexpr int cellHeight   = 72;
inline constexpr int groupPadding = 8;

} // namespace metric

// ---------------------------------------------------------------------------

class Fm1LookAndFeel final : public juce::LookAndFeel_V4
{
public:
    Fm1LookAndFeel();
    ~Fm1LookAndFeel() override;

    // ONE INSTANCE FOR THE WHOLE BINARY, and the editor points at it with a
    // single setLookAndFeel call.
    //
    // Why a shared instance is safe without a matching teardown: a Component
    // holds its look and feel in a juce::WeakReference (juce_Component.h), so
    // an editor that outlives this object cannot dangle -- and it never will
    // anyway, because a function-local static in the plugin binary is
    // destroyed after every window in it has gone.
    static Fm1LookAndFeel& shared();

    // --- sliders ----------------------------------------------------------
    void drawRotarySlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPosProportional, float rotaryStartAngle,
                           float rotaryEndAngle, juce::Slider&) override;

    void drawLinearSlider (juce::Graphics&, int x, int y, int width, int height,
                           float sliderPos, float minSliderPos, float maxSliderPos,
                           juce::Slider::SliderStyle, juce::Slider&) override;

    juce::Label* createSliderTextBox (juce::Slider&) override;

    // --- labels, and therefore every value box ----------------------------
    void drawLabel (juce::Graphics&, juce::Label&) override;
    juce::Font getLabelFont (juce::Label&) override;

    // --- combo boxes ------------------------------------------------------
    void drawComboBox (juce::Graphics&, int width, int height, bool isButtonDown,
                       int buttonX, int buttonY, int buttonW, int buttonH,
                       juce::ComboBox&) override;
    juce::Font getComboBoxFont (juce::ComboBox&) override;
    void positionComboBoxText (juce::ComboBox&, juce::Label&) override;
    juce::Label* createComboBoxTextBox (juce::ComboBox&) override;

    // --- buttons ----------------------------------------------------------
    void drawToggleButton (juce::Graphics&, juce::ToggleButton&,
                           bool shouldDrawButtonAsHighlighted,
                           bool shouldDrawButtonAsDown) override;

    void drawButtonBackground (juce::Graphics&, juce::Button&,
                               const juce::Colour& backgroundColour,
                               bool shouldDrawButtonAsHighlighted,
                               bool shouldDrawButtonAsDown) override;

    juce::Font getTextButtonFont (juce::TextButton&, int buttonHeight) override;

    // --- tabs -------------------------------------------------------------
    void drawTabButton (juce::TabBarButton&, juce::Graphics&,
                        bool isMouseOver, bool isMouseDown) override;
    juce::Font getTabButtonFont (juce::TabBarButton&, float height) override;
    void drawTabAreaBehindFrontButton (juce::TabbedButtonBar&, juce::Graphics&,
                                       int w, int h) override;

    // --- the rest of the furniture ----------------------------------------
    void drawScrollbar (juce::Graphics&, juce::ScrollBar&, int x, int y,
                        int width, int height, bool isScrollbarVertical,
                        int thumbStartPosition, int thumbSize,
                        bool isMouseOver, bool isMouseDown) override;

    void fillTextEditorBackground (juce::Graphics&, int width, int height,
                                   juce::TextEditor&) override;
    void drawTextEditorOutline (juce::Graphics&, int width, int height,
                                juce::TextEditor&) override;

    juce::Font getPopupMenuFont() override;
    void drawTooltip (juce::Graphics&, const juce::String& text,
                      int width, int height) override;

private:
    // HOVER WITHOUT A REPAINT IS INVISIBLE. §6 asks for a value-box outline
    // that appears only on hover or focus, and for a combo caret on hover
    // only -- but juce::Slider and juce::ComboBox do not repaint when the
    // mouse enters them, so neither state would ever be drawn.
    //
    // This listener is attached to a control the first time that control is
    // painted (the component's own property set remembers that it has been,
    // so it happens exactly once) and repaints it on enter and exit. The
    // component owns its listener list, so there is nothing to unregister and
    // nothing that can dangle.
    class HoverRepaint final : public juce::MouseListener
    {
    public:
        void mouseEnter (const juce::MouseEvent&) override;
        void mouseExit (const juce::MouseEvent&) override;
    };

    void hookHover (juce::Component&);

    HoverRepaint hover;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Fm1LookAndFeel)
};

} // namespace fm1
