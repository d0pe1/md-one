// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1ModPage.h"

#include "Fm1LookAndFeel.h"
#include "Fm1ParamWidgets.h"

#include <algorithm>
#include <cmath>

namespace fm1
{

using namespace juce;

namespace
{

// The four controls of a slot, in the order the device's own knobs are in on
// PG_MOD: G_MD_SRC, G_MD_TGT, G_MD_CRV, G_MD_AMT. A routing then reads left
// to right the way it is spoken, and the plugin and the panel describe a row
// in the same sequence.
constexpr int kSrc = 0, kTgt = 1, kCrv = 2, kAmt = 3, kSlotControls = 4;

constexpr int kRowH = 28, kSpacerH = 20, kCrumbH = 18;
constexpr int kHeaderH = 22, kSplitH = 8;
constexpr int kChipH = 26, kChipGap = 4, kChipW = 86, kChipSep = 10;
constexpr int kCellW = 82, kCellH = 84;
constexpr int kMinTableH = kRowH * 2;
constexpr int kMinEditorH = 120;

// A block of 16 instances or more is the matrix. The SAME shape test
// Layout::build uses to decide Tab::isMatrix, rather than a second one that
// could disagree with it -- and in particular not the block's NAME, which is
// the firmware's to change.
bool isMatrixEntry (const ParameterEntry& e) { return e.instancesInBlock >= 16; }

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

// A control a firmware appended to a slot -- the ENABLE bit of section 11,
// say. It is published and automatable; this table does not draw it, and the
// header says so rather than implying a slot is four bytes wide for ever.
int extraSlotControls (const Tab& t, const ParameterDirectory& d)
{
    int n = 0;
    for (const auto& g : t.groups)
        for (int idx : g.entries)
            if (isMatrixEntry (d[idx]) && d[idx].addr.control >= kSlotControls)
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

// "LFO2 RATE" -> "LFO2". The device composes every modulator control's name
// as unit + space + parameter (firmware/src/ui.c says so in as many words),
// and the matrix's own target names use the same composition -- so the join
// between a SOURCE called "LFO2" and the nine controls that edit it is made
// on the device's spelling and on nothing this file knows.
String unitOf (const ParameterEntry& e)
{
    const String full (e.name.empty() ? e.displayName() : e.name);
    const int sp = full.indexOfChar (' ');
    return sp <= 0 ? String() : full.substring (0, sp);
}

// ... and "RATE" is the role. Second word onwards, so a firmware that spells
// a control with two words still resolves.
String roleOf (const ParameterEntry& e)
{
    const String full (e.name.empty() ? e.displayName() : e.name);
    const int sp = full.indexOfChar (' ');
    return sp <= 0 ? String() : full.substring (sp + 1).trim().toUpperCase();
}

// ===========================================================================
// THE DRAWINGS
// ===========================================================================
//
// Every shape below is computed from the values the plugin actually holds,
// with the arithmetic the ENGINE uses rather than something that looks about
// right. The two that matter:
//
//   SLEW. dsp/engine/fm1_lfo.h: the knob is a square taper,
//   span = (v/127)^2 of the cycle, and the ramp is at the END of the cycle --
//   hold, then glide into the next level. It applies to LFO_SMOOTH and to
//   nothing else, by design: "SLEW DOES NOT TOUCH LFO_SH", so a drawing where
//   SLEW bent a square wave would be a lie about a control shipped yesterday
//   in the other direction. At slew 0 SMOOTH is bit-identical to S&H and the
//   picture says so.
//
//   THE ENVELOPE. firmware/src/ui.c's ui_body_env_n, segment widths and all:
//   proportional to the knobs over their total with a minimum per segment so
//   a closed stage is still a visible corner, and ENV_CURVE is
//   (1 - e^-5t)/(1 - e^-5), with the logarithm the same curve rotated half a
//   turn. DECAY takes RCRV, not ACRV, because fm1_env.h chooses the curve on
//   the stage -- attack against everything else.
//
// NOTHING HERE ANIMATES (section 9). The random modes are sampled from a
// FIXED seed, so S&H draws the same staircase every repaint: it is a picture
// of what the mode does, not a claim about where the instrument's own LFO is.

struct Roller
{
    uint32_t x = 0x9E3779B9u;
    uint32_t next()
    {
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        if (x == 0) x = 0x1234567u;
        return x;
    }
    float bipolar() { return static_cast<float> (static_cast<int32_t> (next() >> 16) - 32768)
                           / 32768.0f; }
    float unit() { return static_cast<float> (next() >> 17) / 32767.0f; }
};

struct LfoShape
{
    String mode { "SINE" };
    String pol  { "BI" };
    float  amount = 1.0f;   // 0..1
    float  phase  = 0.0f;   // 0..1 of a cycle
    float  jitter = 0.0f;   // 0..1
    float  energy = 1.0f;   // 0..1
    float  slew   = 1.0f;   // 0..1, the raw knob; squared below
};

// n samples across `cycles` NOMINAL cycles. `applyAmount` false gives the
// shape at full depth, which is what the faint guide line behind the solid
// one is: the shape is what MODE/POL/JIT/SLEW do, the solid line is what
// comes out, and AMOUNT is the distance between them.
std::vector<float> sampleLfo (const LfoShape& s, int n, float cycles, bool applyAmount)
{
    n = jmax (2, n);
    std::vector<float> out (static_cast<size_t> (n), 0.0f);

    Roller rng;
    float cur = rng.bipolar() * s.energy;
    float nxt = rng.bipolar() * s.energy;
    float mult = s.jitter > 0.0f ? 1.0f + (rng.unit() - 0.5f) * s.jitter : 1.0f;
    float phase = 0.0f;

    const float step = cycles / static_cast<float> (n - 1);
    const float span = s.slew * s.slew;         // the firmware's square taper
    const float at   = 1.0f - span;

    for (int i = 0; i < n; ++i)
    {
        // The PHASE knob shifts where the periodic shapes are READ from; the
        // random endpoints change at the real wrap, so the ramp below is
        // against `phase` and not against `p`. fm1_lfo.h makes the same
        // distinction for the same reason.
        const float p = phase + s.phase - std::floor (phase + s.phase);
        float v;

        if (s.mode == "SINE")       v = std::sin (p * MathConstants<float>::twoPi);
        else if (s.mode == "TRI")   v = p < 0.5f ? 4.0f * p - 1.0f : 3.0f - 4.0f * p;
        else if (s.mode == "SAW")   v = 1.0f - 2.0f * p;        // falling
        else if (s.mode == "RAMP")  v = 2.0f * p - 1.0f;
        else if (s.mode == "SQR")   v = p < 0.5f ? 1.0f : -1.0f;
        else if (s.mode == "S&H")   v = cur;
        else
        {
            // SMOOTH: hold, then ramp over the last `span` of the cycle.
            if (span <= 0.0f)
                v = cur;
            else
            {
                const float r = phase <= at ? 0.0f
                                            : jmin (1.0f, (phase - at) / span);
                v = cur + (nxt - cur) * r;
            }
        }

        v = jlimit (-1.0f, 1.0f, v);
        if (s.pol == "POS")      v = (v + 1.0f) * 0.5f;
        else if (s.pol == "NEG") v = (v - 1.0f) * 0.5f;

        out[static_cast<size_t> (i)] = applyAmount ? v * s.amount : v;

        phase += step * mult;
        while (phase >= 1.0f)
        {
            phase -= 1.0f;
            cur = nxt;
            nxt = rng.bipolar() * s.energy;
            if (s.jitter > 0.0f)
                mult = 1.0f + (rng.unit() - 0.5f) * s.jitter;
        }
    }
    return out;
}

Path lfoPath (const std::vector<float>& v, Rectangle<float> area)
{
    Path p;
    const int n = static_cast<int> (v.size());
    for (int i = 0; i < n; ++i)
    {
        const float x = area.getX() + area.getWidth() * static_cast<float> (i)
                                    / static_cast<float> (jmax (1, n - 1));
        const float y = area.getCentreY() - v[static_cast<size_t> (i)] * area.getHeight() * 0.5f;
        if (i == 0) p.startNewSubPath (x, y);
        else        p.lineTo (x, y);
    }
    return p;
}

struct EnvShape
{
    float a = 0, h = 0, d = 0, s = 0, r = 0;    // 0..1
    float acrv = 0, rcrv = 0;                   // -1..+1
};

// fm1_env.h's fm1_env_curve_signed, normalised.
float curveSigned (int v)
{
    if (v > 64) return static_cast<float> ((v - 64) * 127 / 63) / 127.0f;
    if (v < 64) return -static_cast<float> ((64 - v) * 127 / 64) / 127.0f;
    return 0.0f;
}

// ENV_CURVE, as the formula its table is a sampling of.
float envApproach (float t)
{
    static const float k = 1.0f - std::exp (-5.0f);
    return (1.0f - std::exp (-5.0f * t)) / k;
}

float envShaped (float t, float cv)
{
    if (cv == 0.0f)
        return t;
    const float ex = cv < 0.0f ? 1.0f - envApproach (1.0f - t) : envApproach (t);
    return t + (ex - t) * std::fabs (cv);
}

// Where the five breakpoints land, in pixels. Returned rather than drawn so
// that the drag handles and the line cannot disagree about where a corner is.
struct EnvGeometry
{
    float x0 = 0, xa = 0, xh = 0, xd = 0, xs = 0, xr = 0;
    float top = 0, bot = 0, sy = 0;
};

EnvGeometry envGeometry (const EnvShape& e, Rectangle<float> area)
{
    EnvGeometry g;
    g.top = area.getY();
    g.bot = area.getBottom();
    g.sy  = g.bot - e.s * (g.bot - g.top);

    const float susW = area.getWidth() * 0.16f;
    const float span = area.getWidth() - susW;
    const float minSeg = span * 0.07f;
    const float free = span - 4.0f * minSeg;
    const float tot = e.a + e.h + e.d + e.r;

    const float wa = minSeg + (tot > 0 ? e.a * free / tot : 0.0f);
    const float wh = minSeg + (tot > 0 ? e.h * free / tot : 0.0f);
    const float wd = minSeg + (tot > 0 ? e.d * free / tot : 0.0f);
    const float wr = minSeg + (tot > 0 ? e.r * free / tot : 0.0f);

    g.x0 = area.getX();
    g.xa = g.x0 + wa;
    g.xh = g.xa + wh;
    g.xd = g.xh + wd;
    g.xs = g.xd + susW;
    g.xr = g.xs + wr;
    return g;
}

void appendSegment (Path& p, float x0, float y0, float x1, float y1, float cv)
{
    constexpr int kSteps = 20;
    for (int k = 1; k <= kSteps; ++k)
    {
        const float t = static_cast<float> (k) / static_cast<float> (kSteps);
        p.lineTo (x0 + (x1 - x0) * t, y0 + (y1 - y0) * envShaped (t, cv));
    }
}

Path envPath (const EnvShape& e, Rectangle<float> area)
{
    const auto g = envGeometry (e, area);
    Path p;
    p.startNewSubPath (g.x0, g.bot);
    appendSegment (p, g.x0, g.bot, g.xa, g.top, e.acrv);            // attack
    p.lineTo (g.xh, g.top);                                         // hold
    appendSegment (p, g.xh, g.top, g.xd, g.sy, e.rcrv);             // decay
    p.lineTo (g.xs, g.sy);                                          // sustain
    appendSegment (p, g.xs, g.sy, g.xr, g.bot, e.rcrv);             // release
    return p;
}

} // namespace

// One slot's four parameters, resolved. Outside the anonymous namespace
// because ModPage::Row takes one by reference.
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

// ===========================================================================
// ModPage::Row -- one line of the table
// ===========================================================================
//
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
// 28 and 31 take the same room, and both fit without scrolling. That property
// is worth MORE now than it was when the table owned a tab of its own, because
// the table shares the page with the modulator editor and has about half the
// height it had.
//
// THE WIDGETS ARE BUILT ONCE and are never destroyed while the page lives, so
// collapsing is pure layout: no component is torn down under a mouse that is
// on it, and the device moving a source does not rebuild the table. rows[]
// holds, in this order, one routing row per slot, then one spacer per slot (a
// run cannot need more than that), then the breadcrumb line.
class ModPage::Row final : public Component
{
public:
    enum class Kind { routing, spacer, breadcrumb };

    // --- a slot ----------------------------------------------------------
    Row (int slotNumber, const SlotWiring& w)
        : kind (Kind::routing), slotNo (slotNumber)
    {
        number.setText (String (slotNumber).paddedLeft ('0', 2), dontSendNotification);
        number.setFont (monoFont (11.0f));
        number.setJustificationType (Justification::centredRight);
        number.setColour (Label::textColourId, colour::textDim);
        number.setInterceptsMouseClicks (false, false);
        addAndMakeVisible (number);

        for (int i = 0; i < kSlotControls; ++i)
            params[i] = w.p[i];

        source = std::make_unique<ParamChoiceButton> (*w.p[kSrc], *w.e[kSrc], false,
                                                      ParamChoiceButton::Look::chip);
        source->setTooltip (addressTip (*w.e[kSrc]));
        // filledFlag FIRST, and that is not an ordering nicety. restyle() and
        // pick() both read it, so a source chosen on an empty slot used to
        // leave the row drawn as empty and un-pickable until the next 8 Hz
        // refresh caught up -- a visible lag on the one gesture that fills a
        // routing.
        source->onChosen = [this]
        {
            filledFlag = ! source->isNone();
            restyle();
            pick();
            announce();
        };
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
        amountNumber.setFont (monoFont (11.5f));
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
    String sourceLabel() const { return source != nullptr ? source->currentLabel() : String(); }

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
        return shapeMoved || sourceMoved;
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

    // THE WHOLE POINT OF THE MERGE, in one callback: touching a row names the
    // modulator that drives it, and the strip below selects it. A row and the
    // thing moving it are one object; the two tabs they used to live on were
    // the menu dive.
    std::function<void (const String&)> onSelectSource;

    void paint (Graphics& g) override
    {
        if (kind == Kind::routing)
        {
            // A filled row wears its SOURCE's hue at 6 %. Section hues are
            // desaturated backgrounds, source hues are saturated foregrounds;
            // this is the one wash a source hue is allowed, and it is at the
            // strength section 6 names.
            if (filledFlag)
                g.fillAll (source->accent().withAlpha (highlighted ? 0.14f : 0.06f));
            else if (pinnedFlag)
                g.fillAll (colour::bgGroup.withAlpha (0.45f));
            return;
        }

        if (kind == Kind::spacer)
        {
            auto r = getLocalBounds().reduced (6, 0);
            auto range = r.removeFromLeft (56);
            g.setColour (colour::textDim);
            g.setFont (monoFont (11.0f));
            g.drawText (runText, range, Justification::centredLeft, false);
            g.setFont (sansFont (11.0f));
            g.drawText (runCount, r.removeFromLeft (64), Justification::centredLeft, false);
            g.setColour (colour::line);
            g.drawHorizontalLine (getHeight() / 2,
                                  static_cast<float> (r.getX() + 6),
                                  static_cast<float> (r.getRight() - 52));
            return;
        }

        if (crumb.isEmpty())
            return;
        g.setColour (colour::textSecondary);
        g.setFont (sansFont (11.0f));
        g.drawText (crumb, getLocalBounds().reduced (10, 0), Justification::centredLeft, true);
    }

    // The row the selected modulator drives wears a little more of its hue,
    // so "which rows is this LFO in?" is answered by looking rather than by
    // counting. A tint and not a border: never encode state in hue alone, and
    // the count on the chip is the other half of the answer.
    void setHighlighted (bool h)
    {
        if (h == highlighted)
            return;
        highlighted = h;
        repaint();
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
            auto amountCell = r.removeFromRight (jlimit (120, 260, r.getWidth() / 3));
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
    void pick() { if (onSelectSource && filledFlag) onSelectSource (sourceLabel()); }

    void showAmount()
    {
        amountNumber.setText (amount->signedText(), dontSendNotification);
        amountNumber.setColour (Label::textColourId,
                                amount->signedValue() == 0 ? colour::textDim : colour::textPrimary);
    }

    void restyle()
    {
        if (kind != Kind::routing)
            return;
        const auto accent = filledFlag ? source->accent() : colour::textDim;
        amount->setAccent (accent);
        curve->setAccent (accent);
        number.setColour (Label::textColourId, filledFlag ? colour::textSecondary : colour::textDim);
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
        void mouseDown (const MouseEvent&) override
        {
            if (owner != nullptr)
                owner->pick();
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
    bool highlighted = false;

    int runFirst = 0, runLast = 0;
    String runText, runCount;

    String crumb;
    std::map<String, String> trails;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Row)
};

// ===========================================================================
// ModPage::ShapeView -- the drawing, and the drag
// ===========================================================================

class ModPage::ShapeView final : public Component
{
public:
    enum class Kind { none, lfo, envelope };

    struct Role
    {
        Fm1Parameter*         p = nullptr;
        const ParameterEntry* e = nullptr;

        int value() const { return p != nullptr ? p->intValue() : 0; }
        float unit() const
        {
            return p != nullptr && p->maxValue() > 0
                 ? static_cast<float> (p->intValue()) / static_cast<float> (p->maxValue())
                 : 0.0f;
        }
        String label() const
        {
            if (p == nullptr)
                return {};
            return e != nullptr && e->hasLabels() ? String (e->labelFor (p->intValue()))
                                                  : String (p->intValue());
        }
    };

    ShapeView (std::map<String, Role> r, Colour hue) : roles (std::move (r)), accent (hue)
    {
        kind = roles.count ("RATE") > 0 ? Kind::lfo
             : roles.count ("SUS")  > 0 ? Kind::envelope
                                        : Kind::none;
        if (kind == Kind::lfo)
            setMouseCursor (MouseCursor::UpDownLeftRightResizeCursor);
    }

    Kind shapeKind() const { return kind; }

    // Did anything the drawing depends on move? Asked by the page's refresh,
    // so the shape follows the device's own panel and a host's automation
    // without anything here polling a parameter it does not draw.
    bool refresh()
    {
        uint32_t h = 0;
        for (const auto& kv : roles)
            h = h * 31u + static_cast<uint32_t> (kv.second.value());
        if (h == stamp)
            return false;
        stamp = h;
        repaint();
        return true;
    }

    void paint (Graphics& g) override
    {
        auto full = getLocalBounds().toFloat();
        g.setColour (colour::bgGroup);
        g.fillRoundedRectangle (full, 3.0f);

        auto area = full.reduced (10.0f, 12.0f);

        if (kind == Kind::lfo)
        {
            // The zero line, so POL is a place and not an absence: BI swings
            // about it, POS sits entirely above it, NEG entirely below.
            g.setColour (colour::line);
            g.drawHorizontalLine (roundToInt (area.getCentreY()),
                                  area.getX(), area.getRight());

            const auto s = readLfo();
            const int n = jmax (64, static_cast<int> (area.getWidth()) * 2);

            // THE FAINT LINE IS THE SHAPE, THE SOLID ONE IS THE OUTPUT, and
            // the distance between them is AMOUNT. Drawn as two lines rather
            // than one because an LFO at AMOUNT 0 -- which is the device's own
            // default -- would otherwise be a flat line that told you nothing
            // about what MODE is set to.
            g.setColour (accent.withAlpha (0.22f));
            g.strokePath (lfoPath (sampleLfo (s, n, kCycles, false), area),
                          PathStrokeType (1.0f));
            g.setColour (accent);
            g.strokePath (lfoPath (sampleLfo (s, n, kCycles, true), area),
                          PathStrokeType (1.6f));

            g.setColour (colour::textDim);
            g.setFont (sansFont (10.0f));
            g.drawText (String (static_cast<int> (kCycles)) + " cycles   "
                            + s.mode + "   " + s.pol,
                        full.reduced (10.0f, 2.0f).toNearestInt(),
                        Justification::bottomLeft, false);
            return;
        }

        if (kind == Kind::envelope)
        {
            const auto e = readEnv();
            const auto geo = envGeometry (e, area);

            g.setColour (colour::line);
            g.drawHorizontalLine (roundToInt (geo.bot), area.getX(), area.getRight());

            g.setColour (accent);
            g.strokePath (envPath (e, area), PathStrokeType (1.6f));

            // THE BREAKPOINTS ARE THE CONTROL (FabFilter, section 2): four
            // handles, and dragging one writes the parameter under it through
            // the same door the knobs use.
            g.setColour (accent.brighter (0.4f));
            for (const auto& h : handles (area))
                g.fillEllipse (h.x - 2.5f, h.y - 2.5f, 5.0f, 5.0f);

            g.setColour (colour::textDim);
            g.setFont (sansFont (10.0f));
            g.drawText ("A  H  D  S  R   -- drag a corner",
                        full.reduced (10.0f, 2.0f).toNearestInt(),
                        Justification::bottomLeft, false);
            return;
        }

        g.setColour (colour::textDim);
        g.setFont (sansFont (11.0f));
        g.drawText ("no drawn shape for this modulator",
                    full.toNearestInt(), Justification::centred, false);
    }

    // --- the drag -----------------------------------------------------------
    //
    // EVERY WRITE GOES THROUGH writeChoice(), which is
    // beginChangeGesture / setValueNotifyingHost / endChangeGesture -- the one
    // door, the same one the knobs, the matrix and host automation use. A
    // drawing that wrote a parameter its own way would be a second path
    // through the thing the no-runaway proof rests on.

    void mouseDown (const MouseEvent& ev) override
    {
        grabbed = -1;
        if (kind == Kind::envelope)
        {
            const auto area = getLocalBounds().toFloat().reduced (10.0f, 12.0f);
            const auto hs = handles (area);
            float best = 14.0f;
            for (int i = 0; i < static_cast<int> (hs.size()); ++i)
            {
                const float d = hs[static_cast<size_t> (i)].getDistanceFrom (
                                    ev.position.toFloat());
                if (d < best) { best = d; grabbed = i; }
            }
        }
        else if (kind == Kind::lfo)
        {
            grabbed = 0;
        }
        startValues();
    }

    void mouseDrag (const MouseEvent& ev) override
    {
        if (grabbed < 0)
            return;

        const auto area = getLocalBounds().toFloat().reduced (10.0f, 12.0f);

        if (kind == Kind::lfo)
        {
            // Vertical is DEPTH, horizontal is PHASE -- the two things the
            // picture is actually showing. Both relative to where the drag
            // started, so the shape does not jump to the pointer.
            bump ("AMOUNT", -static_cast<float> (ev.getDistanceFromDragStartY())
                                / jmax (1.0f, area.getHeight() * 0.5f));
            bump ("PHASE", static_cast<float> (ev.getDistanceFromDragStartX())
                               / jmax (1.0f, area.getWidth() / kCycles));
            return;
        }

        if (kind != Kind::envelope)
            return;

        // The segment widths are normalised by their own total, so a corner
        // has no absolute x to be dragged to. The horizontal drag is therefore
        // a relative push on the knob it owns, scaled so a full-width drag
        // crosses the whole range once.
        const float dx = static_cast<float> (ev.getDistanceFromDragStartX())
                             / jmax (1.0f, area.getWidth() * 0.6f);
        switch (grabbed)
        {
            case 0:  bump ("ATT", dx); bump ("ATK", dx); break;
            case 1:  bump ("HOLD", dx); break;
            case 2:  bump ("DEC", dx); setSustainFrom (ev.position.y, area); break;
            case 3:  setSustainFrom (ev.position.y, area); break;
            case 4:  bump ("REL", dx); break;
            default: break;
        }
    }

    void mouseUp (const MouseEvent&) override { grabbed = -1; }

    void mouseMove (const MouseEvent& ev) override
    {
        if (kind != Kind::envelope)
            return;
        const auto area = getLocalBounds().toFloat().reduced (10.0f, 12.0f);
        bool near = false;
        for (const auto& h : handles (area))
            near = near || h.getDistanceFrom (ev.position.toFloat()) < 10.0f;
        setMouseCursor (near ? MouseCursor::DraggingHandCursor
                             : MouseCursor::NormalCursor);
    }

private:
    static constexpr float kCycles = 3.0f;

    const Role* role (const String& name) const
    {
        const auto it = roles.find (name);
        return it == roles.end() ? nullptr : &it->second;
    }

    LfoShape readLfo() const
    {
        LfoShape s;
        if (const auto* r = role ("MODE"))   s.mode = r->label().toUpperCase();
        if (const auto* r = role ("POL"))    s.pol = r->label().toUpperCase();
        if (const auto* r = role ("AMOUNT")) s.amount = r->unit();
        else if (const auto* r2 = role ("AMT")) s.amount = r2->unit();
        if (const auto* r = role ("PHASE"))  s.phase = r->unit();
        if (const auto* r = role ("JITTER")) s.jitter = r->unit();
        else if (const auto* r2 = role ("JIT")) s.jitter = r2->unit();
        if (const auto* r = role ("ENERGY")) s.energy = r->unit();
        else if (const auto* r2 = role ("ENG")) s.energy = r2->unit();
        if (const auto* r = role ("SLEW"))   s.slew = r->unit();
        return s;
    }

    EnvShape readEnv() const
    {
        EnvShape e;
        if (const auto* r = role ("ATT"))  e.a = r->unit();
        else if (const auto* r2 = role ("ATK")) e.a = r2->unit();
        if (const auto* r = role ("HOLD")) e.h = r->unit();
        if (const auto* r = role ("DEC"))  e.d = r->unit();
        if (const auto* r = role ("SUS"))  e.s = r->unit();
        if (const auto* r = role ("REL"))  e.r = r->unit();
        if (const auto* r = role ("ACURV")) e.acrv = curveSigned (r->value());
        else if (const auto* r2 = role ("ACRV")) e.acrv = curveSigned (r2->value());
        if (const auto* r = role ("RCURV")) e.rcrv = curveSigned (r->value());
        else if (const auto* r2 = role ("RCRV")) e.rcrv = curveSigned (r2->value());
        return e;
    }

    std::vector<Point<float>> handles (Rectangle<float> area) const
    {
        const auto e = readEnv();
        const auto g = envGeometry (e, area);
        return { { g.xa, g.top }, { g.xh, g.top }, { g.xd, g.sy },
                 { g.xs, g.sy }, { g.xr, g.bot } };
    }

    void startValues()
    {
        start.clear();
        for (const auto& kv : roles)
            start[kv.first] = kv.second.value();
    }

    // `delta` is in units of the parameter's whole range.
    void bump (const String& name, float delta)
    {
        const auto it = roles.find (name);
        if (it == roles.end() || it->second.p == nullptr)
            return;
        const auto s = start.find (name);
        if (s == start.end())
            return;
        auto& p = *it->second.p;
        const int want = s->second
                       + roundToInt (delta * static_cast<float> (p.maxValue()));
        writeChoice (p, jlimit (0, p.maxValue(), want));
        repaint();
    }

    // SUSTAIN is a LEVEL, so it is the one handle with an absolute answer:
    // the height the pointer is at is the height the knob means.
    void setSustainFrom (float y, Rectangle<float> area)
    {
        const auto it = roles.find ("SUS");
        if (it == roles.end() || it->second.p == nullptr)
            return;
        auto& p = *it->second.p;
        const float u = jlimit (0.0f, 1.0f,
                                (area.getBottom() - y) / jmax (1.0f, area.getHeight()));
        writeChoice (p, roundToInt (u * static_cast<float> (p.maxValue())));
        repaint();
    }

    std::map<String, Role> roles;
    std::map<String, int> start;
    Colour accent;
    Kind kind = Kind::none;
    uint32_t stamp = 0xffffffffu;
    int grabbed = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ShapeView)
};

// ===========================================================================
// ModPage::ModEditor -- a modulator's full editor, inline
// ===========================================================================
//
// The drawing, and every one of the device's controls for that modulator.
// Nine for an LFO and nine for a modulation envelope, which is how `MOD`
// carries all 72 of them without a second page.

class ModPage::ModEditor final : public Component
{
public:
    ModEditor (const String& unitName, const std::vector<int>& entries,
               const std::vector<Widget>& widgets, const ParameterDirectory& dir,
               const ParameterLookup& lookup, Colour hue)
        : name (unitName), accent (hue)
    {
        title.setFont (sansFont (13.0f, true));
        title.setColour (Label::textColourId, accent.brighter (0.3f));
        title.setText (name, dontSendNotification);
        addAndMakeVisible (title);

        count.setFont (sansFont (11.0f));
        count.setColour (Label::textColourId, colour::textSecondary);
        addAndMakeVisible (count);

        std::map<String, ShapeView::Role> roles;
        for (size_t k = 0; k < entries.size(); ++k)
        {
            const auto& e = dir[entries[k]];
            auto* p = lookup (e.addr);
            if (p == nullptr)
                continue;

            ShapeView::Role r;
            r.p = p;
            r.e = &e;
            roles[roleOf (e)] = r;

            auto cell = std::make_unique<ParamControl> (
                *p, e, k < widgets.size() ? widgets[k] : Widget::knob);
            // The value arc wears the MODULATOR'S hue here rather than the
            // section's: on this page the thing you are looking at IS a
            // source, and LFO2 is one hue everywhere in the plugin for ever
            // (section 2, Bitwig). It is a foreground use of a source hue,
            // which is the only use a source hue has.
            for (auto* child : cell->getChildren())
            {
                if (auto* sl = dynamic_cast<Slider*> (child))
                {
                    sl->setColour (Slider::rotarySliderFillColourId, accent);
                    sl->setColour (Slider::trackColourId, accent);
                }
            }
            addAndMakeVisible (cell.get());
            cells.push_back (std::move (cell));
        }

        shape = std::make_unique<ShapeView> (std::move (roles), accent);
        addAndMakeVisible (shape.get());

        // THE DRAWING FOLLOWS THE KNOB UNDER THE HAND, and it listens for the
        // drag rather than claiming Slider::onValueChange or
        // ComboBox::onChange. Those two std::functions are free -- JUCE's
        // attachments are Listeners, not callbacks -- but they belong to
        // whoever owns ParamControl, and a page is not entitled to take them.
        // A choice made in a popup menu lands on the 8 Hz refresh instead,
        // which is invisible because you were in a menu.
        watcher.owner = this;
        addMouseListener (&watcher, true);
    }

    ~ModEditor() override { removeMouseListener (&watcher); }

    void refreshShape() { if (shape != nullptr) shape->refresh(); }

    const String& unit() const { return name; }

    void setRowCount (int n)
    {
        const String t = n == 0 ? String ("drives nothing")
                       : n == 1 ? String ("drives 1 row")
                                : "drives " + String (n) + " rows";
        count.setText (t, dontSendNotification);
        count.setColour (Label::textColourId, n == 0 ? colour::textDim : colour::textSecondary);
    }

    void refresh()
    {
        for (auto& c : cells)
            c->refreshCaption();
        if (shape != nullptr)
            shape->refresh();
    }

    int preferredHeight (int width) const
    {
        const int cols = columnsFor (width);
        const int gridRows = cells.empty() ? 0
                           : (static_cast<int> (cells.size()) + cols - 1) / cols;
        return 24 + jmax (kShapeH, gridRows * kCellH) + 8;
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8, 4);
        auto top = r.removeFromTop (20);
        title.setBounds (top.removeFromLeft (110));
        count.setBounds (top);
        r.removeFromTop (4);

        const int cols = columnsFor (getWidth());
        const int gridW = cols * kCellW;
        auto grid = r.removeFromRight (jmin (gridW, jmax (0, r.getWidth() - 180)));
        r.removeFromRight (10);
        shape->setBounds (r.withHeight (jmin (kShapeH, r.getHeight())));

        int i = 0;
        for (auto& c : cells)
        {
            const int col = i % cols;
            const int row = i / cols;
            c->setBounds (grid.getX() + col * kCellW, grid.getY() + row * kCellH,
                          kCellW, kCellH);
            ++i;
        }
    }

private:
    static constexpr int kShapeH = 150;

    // A component may not listen to its own events, so this forwards them.
    struct Watcher final : public MouseListener
    {
        void mouseDrag (const MouseEvent&) override { if (owner != nullptr) owner->refreshShape(); }
        void mouseUp (const MouseEvent&) override { if (owner != nullptr) owner->refreshShape(); }
        ModEditor* owner = nullptr;
    };

    int columnsFor (int width) const
    {
        const int n = jmax (1, static_cast<int> (cells.size()));
        // The drawing keeps at least 180 px; whatever is left is the grid.
        const int fits = jlimit (1, 5, (width - 200) / kCellW);
        return jmin (fits, n > 6 ? 3 : n);
    }

    String name;
    Colour accent;
    Label title, count;
    std::vector<std::unique_ptr<ParamControl>> cells;
    std::unique_ptr<ShapeView> shape;
    Watcher watcher;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ModEditor)
};

// ===========================================================================
// ModPage::Chip -- one modulator in the strip
// ===========================================================================
//
// Its hue, its name, its shape thumbnail and THE COUNT OF MATRIX ROWS IT
// DRIVES. That count is the honest substitute for Serum's live indicator
// ring, which this plugin cannot draw (section 9): a ring says the LFO is
// running, which you assumed; the count says whether it is connected to
// anything, which you frequently got wrong.

class ModPage::Chip final : public Button
{
public:
    Chip (const String& modName, bool isEditable)
        : Button (modName), name (modName), editable (isEditable),
          hue (sourceHue (modName))
    {
        setTooltip (editable
                        ? name + " -- click to edit it here; the number is how many "
                                 "matrix rows it drives"
                        : name + " -- the device has no controls for this one. The "
                                 "number is how many matrix rows it drives");
    }

    const String& modulator() const { return name; }
    bool isEditable() const { return editable; }

    void setCount (int n)
    {
        if (n == rows)
            return;
        rows = n;
        repaint();
    }

    void setSelected (bool s)
    {
        if (s == chosen)
            return;
        chosen = s;
        repaint();
    }

    // A thumbnail of whatever the modulator's own parameters say its shape is
    // -- the same sampler the big drawing uses, built straight into the
    // kThumbW x kThumbH box so it is only ever TRANSLATED here. Scale-to-fit
    // would divide by a zero height the moment a shape came out flat, which
    // ENERGY at zero legitimately does.
    static constexpr float kThumbW = 20.0f, kThumbH = 10.0f;

    void setThumb (Path p) { thumb = std::move (p); repaint(); }

protected:
    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat().reduced (1.0f);
        const float alpha = chosen ? 0.34f : down ? 0.30f : over ? 0.22f : 0.13f;

        g.setColour (hue.withAlpha (editable ? alpha : alpha * 0.6f));
        g.fillRoundedRectangle (r, 4.0f);
        g.setColour (hue.withAlpha (chosen ? 0.95f : editable ? 0.65f : 0.35f));
        g.drawRoundedRectangle (r.reduced (0.5f), 4.0f, chosen ? 1.4f : 1.0f);

        auto body = r.reduced (6.0f, 3.0f);
        auto numberCell = body.removeFromRight (16.0f);

        if (! thumb.isEmpty())
        {
            auto thumbCell = body.removeFromRight (kThumbW + 4.0f);
            Path placed (thumb);
            placed.applyTransform (AffineTransform::translation (
                thumbCell.getX() + 2.0f, thumbCell.getCentreY() - kThumbH * 0.5f));
            g.setColour (hue.withAlpha (0.8f));
            g.strokePath (placed, PathStrokeType (1.0f));
        }

        g.setColour (editable ? hue.brighter (0.45f) : hue.withAlpha (0.75f));
        g.setFont (sansFont (11.0f, chosen));
        g.drawText (name, body.toNearestInt(), Justification::centredLeft, false);

        // NEVER ENCODE STATE IN HUE ALONE (section 6): the count is a number,
        // and a modulator that drives nothing is dim rather than absent.
        g.setColour (rows > 0 ? colour::textPrimary : colour::textDim);
        g.setFont (monoFont (11.0f));
        g.drawText (String (rows), numberCell.toNearestInt(),
                    Justification::centredRight, false);
    }

private:
    const String name;
    const bool editable;
    const Colour hue;
    Path thumb;
    int rows = 0;
    bool chosen = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Chip)
};

// ===========================================================================
// ModPage::Splitter
// ===========================================================================
//
// The one honest cost of the merge (section 3): the matrix no longer owns a
// full window. This is the first of its two mitigations -- drag it and the
// table takes more of the page. The second is the focus toggle in the header,
// which collapses the modulators entirely for bulk matrix work.

class ModPage::Splitter final : public Component
{
public:
    explicit Splitter (ModPage& p) : page (p)
    {
        setMouseCursor (MouseCursor::UpDownResizeCursor);
    }

    void paint (Graphics& g) override
    {
        g.setColour (colour::line.withAlpha (over ? 1.0f : 0.7f));
        const float y = getHeight() * 0.5f;
        g.drawLine (6.0f, y, getWidth() - 6.0f, y, over ? 2.0f : 1.0f);
    }

    void mouseEnter (const MouseEvent&) override { over = true; repaint(); }
    void mouseExit (const MouseEvent&) override { over = false; repaint(); }

    // The grab is the table's ACTUAL height, not the remembered one: until
    // somebody drags this, ModPage::tableHeight is 0 and means "size the
    // table to its own content". Reading the component is what makes the
    // first drag start from where the splitter visibly is.
    void mouseDown (const MouseEvent&) override { grab = page.tableView.getHeight(); }

    void mouseDrag (const MouseEvent& e) override
    {
        page.tableHeight = jmax (1, grab + e.getDistanceFromDragStartY());
        page.resized();
    }

private:
    ModPage& page;
    int grab = 0;
    bool over = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Splitter)
};

// ===========================================================================
// ModPage
// ===========================================================================

ModPage::ModPage (const Tab& t, const ParameterDirectory& d, ParameterLookup lk)
    : tab (t), dir (d), lookup (std::move (lk))
{
    // The table announces its own family: MATRIX is magenta, and the caption
    // is the one place a section hue is allowed out of the background (it is
    // the hue at 70 %, which is what sectionCaption is). The TAB wears violet,
    // because the page is MOD and the modulators are what it is navigated by.
    header.setFont (sansFont (12.0f));
    header.setColour (Label::textColourId, sectionCaption (Section::matrix));
    addAndMakeVisible (header);

    auto* b = new TextButton ("FOCUS MATRIX");
    b->setClickingTogglesState (true);
    b->setTooltip ("collapse the modulators and give the table the whole page, "
                   "for bulk matrix work. Nothing is unloaded and nothing moves.");
    b->onClick = [this]
    {
        stripFocusOff = focusButton->getToggleState();
        focusButton->setButtonText (stripFocusOff ? "SHOW MODULATORS" : "FOCUS MATRIX");
        resized();
    };
    focusButton.reset (b);
    addAndMakeVisible (b);

    tableView.setViewedComponent (&tableCanvas, false);
    tableView.setScrollBarsShown (true, false);
    addAndMakeVisible (tableView);

    splitter = std::make_unique<Splitter> (*this);
    addAndMakeVisible (splitter.get());

    addAndMakeVisible (strip);

    editorView.setViewedComponent (nullptr, false);
    editorView.setScrollBarsShown (true, false);
    addAndMakeVisible (editorView);

    build();
}

ModPage::~ModPage() = default;

void ModPage::build()
{
    rows.clear();
    tableCanvas.removeAllChildren();
    chips.clear();
    strip.removeAllChildren();
    modulators.clear();
    editor.reset();
    editorView.setViewedComponent (nullptr, false);

    // THE MODULATORS, found by the device's own spelling. Every control whose
    // block is not the matrix is filed under the unit its name begins with --
    // "LFO2 RATE" under "LFO2" -- which is the same composition the matrix's
    // SOURCE list uses, so the join needs no table here.
    for (const auto& g : tab.groups)
    {
        for (size_t k = 0; k < g.entries.size(); ++k)
        {
            const auto& e = dir[g.entries[k]];
            if (isMatrixEntry (e))
                continue;
            const auto unit = unitOf (e);
            if (unit.isEmpty())
                continue;
            auto& m = modulators[unit];
            m.entries.push_back (g.entries[k]);
            m.widgets.push_back (k < g.widgets.size() ? g.widgets[k] : Widget::knob);
        }
    }

    // Group the slots by instance. The entries arrive in walk order, which is
    // instance-major, but grouping explicitly means a firmware that reorders
    // the walk does not reorder the matrix.
    std::map<int, SlotWiring> bySlot;
    for (const auto& g : tab.groups)
        for (int idx : g.entries)
        {
            const auto& e = dir[idx];
            if (! isMatrixEntry (e))
                continue;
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
        tableCanvas.addAndMakeVisible (row.get());
        rows.push_back (std::move (row));
    }

    const int n = static_cast<int> (rows.size());

    if (n > 0)
    {
        // One spacer per slot is always enough: a run is at least one slot
        // long, so there can be no more runs than there are slots.
        for (int i = 0; i < n; ++i)
        {
            auto spacer = std::make_unique<Row> (Row::Kind::spacer);
            tableCanvas.addChildComponent (spacer.get());
            rows.push_back (std::move (spacer));
        }

        rows.push_back (std::make_unique<Row> (Row::Kind::breadcrumb));
        tableCanvas.addAndMakeVisible (rows.back().get());

        // WHERE A TARGET LIVES. Built once, out of a Layout over this same
        // directory, so the breadcrumb names the page and group the plugin
        // would actually put that control on rather than a sentence typed in
        // here. A target no page carries -- "ALL PITCH" is three controls, not
        // one -- says so instead of guessing.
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

        // Wired once and never reassigned: a callback that rebuilt itself
        // while it was running would be destroying the lambda mid-call.
        auto* crumbRow = rows.back().get();
        for (int i = 0; i < n; ++i)
        {
            rows[static_cast<size_t> (i)]->onShapeChanged = [this] { resized(); };
            rows[static_cast<size_t> (i)]->onHover =
                [crumbRow] (int slot, const String& tgt) { crumbRow->showTrail (slot, tgt); };
            rows[static_cast<size_t> (i)]->onSelectSource =
                [this] (const String& src) { selectModulator (src); };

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
    }

    buildStrip();

    // Open on the modulator driving the lowest filled row, because that is
    // what the patch is actually using. Failing that, the first one that has
    // an editor at all.
    String want;
    for (int i = 0; i < n && want.isEmpty(); ++i)
        if (rows[static_cast<size_t> (i)]->filled())
            want = rows[static_cast<size_t> (i)]->sourceLabel();
    if (want.isEmpty() || modulators.find (want) == modulators.end())
    {
        for (auto& c : chips)
            if (c->isEditable()) { want = c->modulator(); break; }
    }
    // Cleared first so that selectModulator's no-op guard cannot swallow the
    // opening selection after a rebuild, which would leave the chips with
    // nothing highlighted and no editor open.
    selected.clear();
    selectModulator (want);

    resized();
}

// THE STRIP IS BUILT FROM THE DEVICE'S OWN SOURCE LIST, not from a list typed
// in here (section 11): the matrix's SOURCE control carries the enumeration,
// so a firmware that adds a source -- the SHIFT macros, say -- gets a
// first-class chip with no edit on this side. A firmware too old to send
// label sets sends no enumeration at all, and the strip falls back to the
// modulator blocks it did describe.
void ModPage::buildStrip()
{
    std::vector<String> names;

    const ParameterEntry* sourceEntry = nullptr;
    for (const auto& g : tab.groups)
        for (int idx : g.entries)
        {
            const auto& e = dir[idx];
            if (isMatrixEntry (e) && e.addr.control == kSrc && e.hasLabels())
            { sourceEntry = &e; break; }
        }

    if (sourceEntry != nullptr)
    {
        for (int v = 0; v <= sourceEntry->maxValue; ++v)
        {
            const String label (sourceEntry->labelFor (v));
            if (! isNoneLabel (label))
                names.push_back (label);
        }
    }
    else
    {
        for (const auto& kv : modulators)
            names.push_back (kv.first);
    }

    for (const auto& label : names)
    {
        const bool editable = modulators.find (label) != modulators.end();
        auto chip = std::make_unique<Chip> (label, editable);

        // The thumbnail is the modulator's own shape, drawn from its own
        // parameters, so a chip is never a picture of something the device is
        // not set to.
        if (editable)
        {
            std::map<String, ShapeView::Role> roles;
            for (int idx : modulators[label].entries)
            {
                const auto& e = dir[idx];
                ShapeView::Role r;
                r.p = lookup (e.addr);
                r.e = &e;
                if (r.p != nullptr)
                    roles[roleOf (e)] = r;
            }
            ShapeView probe (roles, sourceHue (label));
            const Rectangle<float> cell (0.0f, 0.0f, Chip::kThumbW, Chip::kThumbH);
            if (probe.shapeKind() == ShapeView::Kind::lfo)
            {
                LfoShape s;
                if (roles.count ("MODE")) s.mode = roles["MODE"].label().toUpperCase();
                if (roles.count ("POL"))  s.pol = roles["POL"].label().toUpperCase();
                if (roles.count ("SLEW")) s.slew = roles["SLEW"].unit();
                if (roles.count ("ENERGY")) s.energy = roles["ENERGY"].unit();
                chip->setThumb (lfoPath (sampleLfo (s, 48, 2.0f, false), cell));
            }
            else if (probe.shapeKind() == ShapeView::Kind::envelope)
            {
                EnvShape e;
                auto u = [&roles] (const char* k) {
                    const auto it = roles.find (k);
                    return it == roles.end() ? 0.0f : it->second.unit();
                };
                e.a = u ("ATT") + u ("ATK");
                e.h = u ("HOLD");
                e.d = u ("DEC");
                e.s = u ("SUS");
                e.r = u ("REL");
                chip->setThumb (envPath (e, cell));
            }
        }

        auto* raw = chip.get();
        chip->onClick = [this, raw] { selectModulator (raw->modulator()); };
        strip.addAndMakeVisible (raw);
        chips.push_back (std::move (chip));
    }

    updateRowCounts();
}

void ModPage::selectModulator (const String& name)
{
    const auto it = modulators.find (name);
    const bool editorIsAlready = editor != nullptr && editor->unit() == name;

    // Clicking the row you are already on, or the chip you are already on, is
    // not a change. Rows call this on every mouse-down, including the one that
    // starts an AMOUNT drag, so a no-op has to be a no-op.
    if (selected == name && (it == modulators.end() || editorIsAlready))
        return;

    selected = name;

    // A source with no controls -- DRIFT, VCA, VEL, KEY, RND, RNDQ -- is still
    // selectable and still carries its row count. Section 5.3: clicking one
    // selects it WITHOUT opening anything, so the editor you were in stays
    // open while the rows that source drives light up above it. That pairing
    // is useful rather than accidental.
    if (it != modulators.end() && ! editorIsAlready)
    {
        editor = std::make_unique<ModEditor> (name, it->second.entries,
                                              it->second.widgets, dir, lookup,
                                              sourceHue (name));
        editorView.setViewedComponent (editor.get(), false);
    }

    for (auto& c : chips)
        c->setSelected (c->modulator() == selected);

    updateRowCounts();
    resized();
}

// WHAT A CHIP SAYS, and the only thing it says that moves: how many of the 32
// slots name that source. A fact, counted off the parameters the plugin holds,
// and the thing section 9 puts in the place of an indicator ring.
void ModPage::updateRowCounts()
{
    std::map<String, int> counts;
    const int n = rows.empty() ? 0 : (static_cast<int> (rows.size()) - 1) / 2;
    for (int i = 0; i < n; ++i)
    {
        auto& row = *rows[static_cast<size_t> (i)];
        const bool mine = row.filled() && row.sourceLabel() == selected;
        row.setHighlighted (mine);
        if (row.filled())
            ++counts[row.sourceLabel()];
    }

    for (auto& c : chips)
    {
        const auto it = counts.find (c->modulator());
        c->setCount (it == counts.end() ? 0 : it->second);
    }
    if (editor != nullptr)
    {
        const auto it = counts.find (editor->unit());
        editor->setRowCount (it == counts.end() ? 0 : it->second);
    }
}

// LAYOUT AND THE COUNT ARE ONE OPERATION. Both are pure functions of which
// slots are filled and which are pinned open, so the table's shape moving --
// a source chosen, a routing cleared, a run expanded -- is one call, and the
// count on the header cannot drift out of step with the lines under it.
int ModPage::layOutTable (int w)
{
    const int n = rows.empty() ? 0 : (static_cast<int> (rows.size()) - 1) / 2;
    int filled = 0;
    for (int i = 0; i < n; ++i)
        filled += rows[static_cast<size_t> (i)]->filled() ? 1 : 0;
    writeMatrixHeader (header, filled, n, extraSlotControls (tab, dir));

    if (n == 0)
    {
        tableCanvas.setSize (w, 1);
        return 1;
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
    const int h = y + 2 + kCrumbH;
    tableCanvas.setSize (w, h);
    return h;
}

int ModPage::flowChips (int width, bool place)
{
    const int avail = jmax (kChipW, width);
    int x = 0, y = 0;
    bool first = true, prevEditable = false;

    for (auto& c : chips)
    {
        if (! first && c->isEditable() != prevEditable)
            x += kChipSep;
        if (x > 0 && x + kChipW > avail)
        {
            x = 0;
            y += kChipH + kChipGap;
        }
        if (place)
            c->setBounds (x, y, kChipW, kChipH);
        x += kChipW + kChipGap;
        prevEditable = c->isEditable();
        first = false;
    }
    return y + kChipH + kChipGap;
}

void ModPage::resized()
{
    auto r = getLocalBounds().reduced (8);

    auto top = r.removeFromTop (kHeaderH);
    focusButton->setBounds (top.removeFromRight (140).reduced (0, 1));
    top.removeFromRight (8);
    header.setBounds (top);
    r.removeFromTop (4);

    const int w = jmax (560, r.getWidth() - 16);
    const int content = layOutTable (w);
    const int available = r.getHeight();

    if (stripFocusOff || chips.empty())
    {
        splitter->setVisible (false);
        strip.setVisible (false);
        editorView.setVisible (false);
        tableView.setBounds (r);
        return;
    }

    splitter->setVisible (true);
    strip.setVisible (true);
    editorView.setVisible (true);

    // The chips, flowing, with a gap wherever the device's own source order
    // crosses from one that has an editor to one that does not. The ORDER is
    // the device's and is not rearranged: a list the firmware owns is a list
    // this file reads.
    //
    // Flowed before anything is positioned, because how many lines of chips
    // there are decides how much page is left for the table above them.
    const int stripH = flowChips (jmax (200, r.getWidth()), false);

    // THE TABLE IS SIZED SO THAT A TYPICAL PATCH NEVER SCROLLS (section 5.3).
    // Run-collapse is what makes that affordable: six routings are ~210 px
    // whichever six slots they are in, and twelve are ~390. Past that the
    // splitter and the focus toggle are the answer, not a smaller row.
    const int editorWanted = editor != nullptr
                                 ? editor->preferredHeight (r.getWidth() - 16)
                                 : kMinEditorH;
    const int below = kSplitH + stripH + jmin (editorWanted, 360);
    const int roomForTable = jmax (kMinTableH, available - below);

    // tableHeight IS ZERO UNTIL SOMEBODY DRAGS THE SPLITTER, and zero means
    // "fit the table to its own content". So an untouched page grows its
    // table as routings are added and never shows a scrollbar it did not
    // need -- and the moment the splitter is dragged, the number it was
    // dragged to is the number, for ever.
    const int wanted = tableHeight > 0 ? tableHeight : jmin (content, roomForTable);
    const int height = jlimit (kMinTableH,
                               jmax (kMinTableH,
                                     available - kSplitH - stripH - kMinEditorH),
                               wanted);

    tableView.setBounds (r.removeFromTop (height));
    splitter->setBounds (r.removeFromTop (kSplitH));

    strip.setBounds (r.removeFromTop (stripH));
    flowChips (strip.getWidth(), true);

    editorView.setBounds (r);
    if (editor != nullptr)
    {
        const int ew = jmax (520, editorView.getWidth() - 16);
        editor->setSize (ew, jmax (kMinEditorH, editor->preferredHeight (ew)));
    }
}

void ModPage::refreshCaptions()
{
    const int n = rows.empty() ? 0 : (static_cast<int> (rows.size()) - 1) / 2;
    bool shapeMoved = false;
    bool sourcesMoved = false;
    for (int i = 0; i < n; ++i)
    {
        auto& row = *rows[static_cast<size_t> (i)];
        const bool before = row.wantsOwnLine();
        sourcesMoved = row.refresh() || sourcesMoved;
        shapeMoved = shapeMoved || before != row.wantsOwnLine();
    }
    if (sourcesMoved)
        updateRowCounts();
    if (shapeMoved)
        resized();

    if (editor != nullptr)
        editor->refresh();
}

void ModPage::rebuild (const ParameterDirectory& d)
{
    // Everything here holds references into the directory's entries, so it
    // all goes first.
    rows.clear();
    chips.clear();
    editor.reset();
    editorView.setViewedComponent (nullptr, false);
    tableCanvas.removeAllChildren();
    strip.removeAllChildren();
    dir = d;
    build();
}

} // namespace fm1
