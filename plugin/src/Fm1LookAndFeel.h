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
// ===========================================================================
// ONE PALETTE, ONE SET OF FONTS, AND THE REASON THIS FILE GREW.
//
// Two sessions once declared font helpers in `namespace fm1` independently
// and the link failed with LNK2005; the matrix widgets moved into `fm1::ui`
// as the quick fix, and the plugin ended up with two namespaces doing one
// job -- two spellings of the base ramp, two monospace helpers, and two
// different fourteen-entry source ramps that disagreed about what colour
// LFO1 is. A source hue that is one colour on the matrix and another on a
// voice knob is the exact opposite of what §2 takes from Bitwig.
//
// So the definitions all live HERE now, once. Fm1ParamWidgets.h keeps a thin
// `namespace ui` of using-declarations pointing straight at them, because
// Fm1SynthPages.cpp still spells them that way and that file belongs to
// another round; that block is marked for deletion and holds no definitions.
// ===========================================================================

#pragma once

#include "Fm1Parameter.h"
#include "Fm1ParameterDirectory.h"
#include "Fm1Section.h"
#include "Fm1Telemetry.h"   // the live modulator readings an arc draws its dot from

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>
#include <string>
#include <vector>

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
// `Section` itself is in Fm1Section.h, which has no JUCE in it, because
// Fm1Layout.* carries a Section on every rule and is compiled into
// mdone_protocol where this header cannot go.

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
// Sources. A separate, fixed ramp, and the one the matrix chips already wear.
//
// KEYED BY THE DEVICE'S OWN NAME, not by the SOURCE byte. The names come off
// the wire in the descriptor's label set, and keying on them means a firmware
// that INSERTS a source does not recolour every source after it -- while one
// that merely ADDS one (the SHIFT macros of §11, say) still gets a stable,
// distinct hue from the hash fallback rather than nothing.
//
// There used to be a second, index-keyed ramp here with different values, so
// LFO1 was one red on the matrix and a different red everywhere else. §2 takes
// exactly one thing from Bitwig -- a modulator's colour propagates to
// everything it reaches -- and two ramps is the one way to get that wrong.
// This is now the only one.
//
// FOREGROUND USE ONLY: chips, arcs, a 6 % row tint. Never a panel background.
juce::Colour sourceHue (const juce::String& sourceName);

// Repaint every VISIBLE control under `root` that a matrix row reaches --
// the ones with a live modulation dot to move. Defined in
// Fm1LookAndFeel.cpp, which is already the file that knows what a
// ParamControl is, so the editor does not have to learn.
void repaintModulated (juce::Component& root);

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

// ===========================================================================
// MODULATION ON THE CONTROLS IT REACHES -- §10 step 7
// ===========================================================================
//
// WHAT IT IS FOR. The matrix and the modulator editor are excellent and they
// are on one tab. This is what makes them pay off on every OTHER tab: stand
// on VOICE and see that `F1CUT` is being moved, by what, and how far, without
// going to look.
//
// WHAT IT IS NOT. §9 is the hard edge and it is not taste: this plugin
// receives PARAMETER VALUES, not modulator outputs. An arc drawn from here
// states a row's CONFIGURED DEPTH and nothing else. It does not move, it does
// not sweep, and it is not a simulation of where an LFO currently is -- the
// device's clock phase is unknown and `JIT` and the random modes are
// genuinely unpredictable, so a ring turning at approximately the right speed
// would be worse than no ring, because it would be believed.
//
// READ-ONLY, EXCEPT THROUGH THE ONE DOOR. The scan only ever reads parameter
// values. `sendToMatrix` is the single thing here that writes, and it writes
// through writeChoice -- beginChangeGesture / setValueNotifyingHost /
// endChangeGesture -- which is the same door host automation comes through
// and the door the processor's dirty bit, coalescing and echo suppression
// already sit behind. There is no second door.

// One routing that reaches a control.
struct ModulationArc
{
    int          slot = 0;          // 1..32 -- the PUBLISHED row number, which
                                    // is a live automation lane and never moves
    juce::String sourceName;        // "LFO1" -- the device's own word
    juce::Colour hue;               // sourceHue(sourceName): saturated foreground
    int          amount = 0;        // signed about the device's own detent
    float        depth = 0.0f;      // amount as -1..+1 of full scale
    bool         allVoices = false; // the row targets "ALL ...", not this voice

    // WHICH OF THE ELEVEN TELEMETRY READINGS THIS SOURCE IS, or -1.
    //
    // The device reports four LFOs, four modulation envelopes and three
    // VCAs. The sources it does not report -- DRIFT, VEL, KEY and the note
    // randoms -- get -1 and simply have no live dot. That is honest: an arc
    // with no dot says "this routing exists and I cannot show you where it
    // is", where a dot parked at zero would be a claim.
    int          liveIndex = -1;

    // DOES THIS SOURCE SWING BOTH WAYS?
    //
    // It decides the SPAN of the arc, and getting it wrong draws the wrong
    // half of the control's reachable range. A unipolar envelope at 50% can
    // only push a value up; the same row driven by a bipolar LFO reaches
    // equally far down, and an arc that only drew the up half would be
    // telling the player the bottom half cannot happen.
    //
    // Read from the source modulator's own POL control through the
    // directory -- a published parameter, not a guess and not a mirrored
    // table.
    bool         bipolar = false;
};

// THE 32-ROW SCAN, and the index it produces.
//
// A ReferenceCountedObject because it lives in the editor's own property set
// (see forComponent below): one index per window, dying exactly when that
// window does, so two instances of the plugin in one session cannot show each
// other's routings.
class ModulationIndex final : public juce::ReferenceCountedObject
{
public:
    using Lookup = std::function<Fm1Parameter* (const Address&)>;

    ModulationIndex() = default;

    // Full rebuild: re-reads the directory, re-resolves every TARGET label to
    // the address it names, then scans the rows. Costs one pass over the
    // published set (~494 entries) plus one over the target labels (~140).
    // Called when the parameter set or a label set has moved, not per frame.
    void rebuild (const ParameterDirectory&, Lookup);

    // Cheap staleness check: a fingerprint over the 128 matrix bytes, and a
    // row rescan only when it differs. Throttled, because an index asked by
    // every control on a page would otherwise fingerprint once per control.
    void ensureCurrent();

    // What reaches this control. Null when nothing does, which is the common
    // case and costs one map probe.
    const std::vector<ModulationArc>* forAddress (const Address&) const;

    // Every routing, newest scan. Used by the modulator strip's row counts.
    int rowsDrivenBy (const juce::String& sourceName) const;

    // --- where the modulators are, right now -----------------------------
    //
    // Pushed in from the telemetry frame rather than pulled, because the
    // index has no bridge and should not grow one: it is a scan over the
    // matrix, and knowing how to fetch would make it a second place that
    // talks to the device.
    //
    // §9 forbade animating a modulator and was right to while the plugin
    // had nothing truthful to animate from. BR_TELE_REV 7 is that thing,
    // so this is the one place the ban lifts -- and only here. An arc is
    // still a STATIC statement about configured depth; the DOT is the live
    // part, and they are drawn differently so the two cannot be confused.
    void setLiveSources (const Telemetry& t)
    {
        live = t.hasRev7;
        for (int i = 0; i < kNumMods; ++i)
            liveValue[i] = t.modNorm (i);
    }

    bool hasLive() const { return live; }

    // This arc's source as -1..+1 right now, or 0 when the device does not
    // report it. Callers must check hasLive() before drawing: zero means
    // "centred" and "unknown" alike, and only the caller knows which it is
    // entitled to draw.
    float liveOf (const ModulationArc& a) const
    {
        return (live && a.liveIndex >= 0 && a.liveIndex < kNumMods)
                   ? liveValue[a.liveIndex] : 0.0f;
    }

    // --- what the right-click menu needs ---------------------------------

    // The lowest-numbered slot whose SOURCE is "---", as a 1-based row
    // number, or 0 when all 32 are in use. §5.3: never silently steal a row.
    int lowestFreeSlot() const;

    // The TARGET value that names this control, or -1 when no matrix target
    // does. 207 targets do not cover 494 controls and saying so is the honest
    // answer; guessing one would point a routing at the wrong knob.
    int targetValueFor (const Address&) const;

    // (value, label) for every SOURCE except "---", in the device's order.
    const std::vector<std::pair<int, juce::String>>& sourceChoices() const
    {
        return sources;
    }

    // Writes SOURCE and TARGET into the lowest free slot, through the one
    // door. Returns the 1-based row it used, or 0 if there was none free or
    // no target names this control. Writes nothing on failure.
    int sendToMatrix (const Address& target, int sourceValue);

    // The index belonging to the window this component is in, built on first
    // ask and kept current. Null when the component is not inside one of our
    // editors -- a unit test, say -- and every caller treats that as "no
    // modulation information", never as an error.
    static ModulationIndex* forComponent (const juce::Component&);

    // ---------------------------------------------------------------------
    // Repaint every VISIBLE control a matrix row reaches, under `root`.
    //
    // Here rather than in the editor because the walk has to recognise a
    // ParamControl, and Fm1LookAndFeel.cpp is already the file that knows
    // what one is -- drawRotarySlider asks the same question. One place
    // cares; the editor just calls this on its refresh tick.
    friend void repaintModulated (juce::Component& root);

private:
    struct Slot
    {
        Fm1Parameter* src = nullptr;
        Fm1Parameter* tgt = nullptr;
        Fm1Parameter* crv = nullptr;
        Fm1Parameter* amt = nullptr;
        int amtCentre = 0;      // the device's own default, so a firmware that
                                // moves the detent moves the sign with it
    };

    void rescanRows();
    uint64_t fingerprint() const;

    std::vector<Slot> slots;                        // index 0 is row 01
    std::vector<std::vector<uint32_t>> targetAddrs; // TARGET value -> addresses
    std::vector<char> targetIsAll;                  // ... and whether it was "ALL"
    std::map<uint32_t, int> valueForAddr;           // address -> TARGET value
    std::vector<std::pair<int, juce::String>> sources;
    std::vector<juce::String> sourceLabels;         // by SOURCE value

    std::map<uint32_t, std::vector<ModulationArc>> byAddress;

    // THE EIGHT SOURCES THE DEVICE REPORTS AND AN ARC CAN NAME: LFO1..4
    // then EN1..4.
    //
    // The three VCAs are reported too and are deliberately NOT mapped here.
    // A VCA is PER VOICE, and one arc is shared across every address its
    // target names -- an "ALL PITCH" row reaches three voices through one
    // ModulationArc -- so a single liveIndex cannot speak for it. Guessing
    // voice 1 would animate the wrong envelope on two controls out of
    // three. A VCA routing draws its arc and no dot, which is the same
    // honesty the unmapped sources get.
    static constexpr int kLiveMods = 8;

    static juce::String liveModName (int i)
    {
        return (i < 4 ? "LFO" : "EN") + juce::String (i < 4 ? i + 1 : i - 3);
    }

    static int liveIndexForSource (const juce::String& n)
    {
        for (int i = 0; i < kLiveMods; ++i)
            if (n == liveModName (i))
                return i;
        return -1;
    }

    // Read from the modulator's own published POL control, cached in
    // modPol. LFP_BI is 0.
    //
    // A source with no POL control answers from its nature instead: DRIFT
    // and the note randoms are inherently bipolar, VEL and KEY are not.
    // A null pointer -- a firmware that does not publish POL at all --
    // lands on the same answer, so an older instrument draws unipolar arcs
    // rather than wrong ones.
    bool sourceIsBipolar (const juce::String& n) const
    {
        const int i = liveIndexForSource (n);
        if (i >= 0 && i < kLiveMods && modPol[i] != nullptr)
            return modPol[i]->intValue() == 0;
        return n.startsWith ("DRIFT") || n.startsWith ("RND");
    }

    Fm1Parameter* modPol[kLiveMods] = {};

    // The eleven readings, -1..+1, newest telemetry. Plain floats and not a
    // map: read once per modulated control per repaint.
    bool  live = false;
    float liveValue[kNumMods] = {};

    uint64_t lastPrint = 0;
    uint32_t lastCheckMs = 0;
    int builtForGeneration = -1;
    bool everBuilt = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModulationIndex)
};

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
    //
    // drawRotarySlider also draws the MODULATION ARCS (§10 step 7): one ring
    // per source that reaches this control, OUTSIDE the value arc, in the
    // SOURCE's hue, with a tick mark beyond it so the state is never carried
    // by colour alone. It finds them by asking the ParamControl it is drawn
    // inside; a rotary that is not one of ours simply has none.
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
