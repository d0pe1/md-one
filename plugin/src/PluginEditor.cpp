// SPDX-License-Identifier: GPL-3.0-only

#include "PluginEditor.h"
#include "Fm1LookAndFeel.h"

using namespace juce;

namespace
{

// The drawer's pages, by name rather than by number. There used to be four of
// these and the Librarian was the second; it is a tab now, which is exactly
// the kind of renumbering that turns a magic 2 into the wrong page.
enum DrawerPage { kDevicePage = 0, kTelemetryPage = 1, kAllParametersPage = 2 };

Font monoFont (float h)
{
    return Font (FontOptions (Font::getDefaultMonospacedFontName(), h, Font::plain));
}

String pad (const String& s, int n) { return s.paddedRight (' ', n); }

String tenths (int v, const char* unit = "")
{
    if (v < 0)
        return "--";
    return String (v / 10) + "." + String (v % 10) + unit;
}

String msFromTicks (const fm1::Telemetry& t, uint32_t ticks)
{
    const uint32_t us = t.ticksToMicros (ticks);
    return String (us / 1000) + "." + String (us % 1000).paddedLeft ('0', 3);
}

String crumb (const char* named, uint32_t raw)
{
    return named != nullptr ? String (named) : "crumb " + String ((int) raw);
}

// The counters, as a person reads them. The shape and the wording follow
// bench_table / midi_block / sched_block in tools/fm1_bridge.py, because that
// is the output the owner already reads and two different renderings of the
// same frame is one rendering too many.
String telemetryReport (const fm1::Telemetry& t)
{
    if (! t.valid)
        return "  no telemetry yet.";

    StringArray o;
    const uint32_t n = jmax (1u, t.get ("load_frames"));
    const uint32_t pn = t.get ("load_peak_frames") ? t.get ("load_peak_frames") : n;
    const uint32_t budget = t.budgetTicks();
    const uint32_t blocks = t.get ("load_blocks");

    o.add ("  telemetry rev " + String (t.rev) + "   up "
           + String (t.get ("uptime_ms") / 1000) + "."
           + String (t.get ("uptime_ms") % 1000).paddedLeft ('0', 3) + " s   "
           + String (blocks) + " blocks since the last clear");

    String pipe;
    if (t.has ("pipe"))
        pipe = "   FX pipe "
             + String (t.get ("pipe") && t.get ("pipe_live") ? "on (+5.804 ms)"
                       : t.get ("pipe")                      ? "ASKED, NOT LIVE"
                                                             : "off");
    o.add ("  " + String (t.get ("voices")) + " voices (" + String (t.get ("split"))
           + " on core 0 / " + String (t.get ("voices") - t.get ("split")) + " offered)   core1 "
           + crumb (fm1::cpu1State (t.get ("cpu1")), t.get ("cpu1")) + pipe
           + (t.get ("dirty") ? "   EDITED (flash does not match)" : ""));
    o.add ("");

    o.add ("  audio block            ticks     of budget");
    o.add ("    last               " + String ((int) t.get ("load_ticks")).paddedLeft (' ', 8)
           + "       " + tenths (t.loadTenthsOfPercent (t.get ("load_ticks"), n)).paddedLeft (' ', 6) + " %");
    o.add ("    peak               " + String ((int) t.get ("load_peak")).paddedLeft (' ', 8)
           + "       " + tenths (t.loadTenthsOfPercent (t.get ("load_peak"), pn)).paddedLeft (' ', 6) + " %");
    o.add ("    budget (" + String ((int) n) + " frames at " + String ((int) t.get ("fs"))
           + " Hz)  " + String ((int) budget) + " ticks = " + msFromTicks (t, budget) + " ms");
    o.add ("");

    o.add ("  main loop              ticks       ms");
    o.add ("    worst MIDI gap     " + String ((int) t.get ("midi_gap_peak")).paddedLeft (' ', 8)
           + "   " + msFromTicks (t, t.get ("midi_gap_peak")).paddedLeft (' ', 8));
    o.add ("    worst paint        " + String ((int) t.get ("paint_peak")).paddedLeft (' ', 8)
           + "   " + msFromTicks (t, t.get ("paint_peak")).paddedLeft (' ', 8));
    o.add ("    this command       " + String ((int) t.get ("tele_ticks")).paddedLeft (' ', 8)
           + "   " + msFromTicks (t, t.get ("tele_ticks")).paddedLeft (' ', 8)
           + "   (so polling fast inflates the gap above)");
    o.add ("");

    if (t.has ("midi_rx"))
    {
        const uint32_t rx = t.get ("midi_rx"), proc = t.get ("midi_proc");
        const uint32_t drop = t.get ("midi_drop"), held = t.get ("midi_held");
        o.add ("  MIDI input            count     note");
        o.add ("    received         " + String ((int) rx).paddedLeft (' ', 8)
               + "   events accepted into the ring");
        o.add ("    processed        " + String ((int) proc).paddedLeft (' ', 8)
               + "   handed to the engine"
               + (proc == rx ? String() : "   (" + String ((int) rx - (int) proc) + " outstanding)"));
        o.add ("    DROPPED          " + String ((int) drop).paddedLeft (' ', 8) + "   "
               + (drop ? "ring full -- EVENTS LOST"
                       : "none (the EP1 room guard makes this unreachable)"));
        o.add ("    held (NAKed)     " + String ((int) held).paddedLeft (' ', 8) + "   "
               + (held ? "host back-pressured -- events arrive LATE AND BUNCHED"
                       : "none -- the host was never back-pressured"));
        o.add ("    ring high-water  " + String ((int) t.get ("midi_hw")).paddedLeft (' ', 8)
               + "   of " + String ((int) t.get ("midi_q")) + " slots");
        o.add ("    worst drain      " + String ((int) t.get ("midi_svc_peak")).paddedLeft (' ', 8)
               + "   ticks = " + msFromTicks (t, t.get ("midi_svc_peak")) + " ms, over "
               + String ((int) t.get ("midi_burst_peak")) + " events");
        o.add ("");
    }

    if (t.has ("late_blocks"))
    {
        const uint32_t late = t.get ("late_blocks");
        auto row = [&] (const char* label, uint32_t ticks, const String& note, bool us = true)
        {
            return "    " + pad (label, 17) + " " + String ((int) ticks).paddedLeft (' ', 7) + " "
                 + (us ? String ((int) t.ticksToMicros (ticks)).paddedLeft (' ', 8)
                       : String ("        "))
                 + "   " + note;
        };

        o.add ("  schedule              ticks       us   note");
        o.add (row ("LATE BLOCKS", late,
                    late ? "the DMA overtook the fill, in " + String ((int) blocks) + " blocks"
                         : "none in " + String ((int) blocks) + " blocks -- the fill always won",
                    false));
        o.add (row ("audio ISR lag", t.get ("isr_entry_lag"),
                    "worst wait to start once a half was free"));
        o.add (row ("10 kHz tick", t.get ("t5_peak"),
                    "worst single tick (the LED glow spins in here)"));
        o.add (row ("... in a render", t.get ("t5_in_audio"),
                    "ticks nested in a render", false));
        const uint32_t gapUs = t.ticksToMicros (t.get ("t5_gap_peak"));
        o.add (row ("worst tick gap", t.get ("t5_gap_peak"),
                    gapUs < 200 ? "nominal 100 us -- the panel was never starved"
                                : "the key matrix stood still this long"));
        o.add (row ("core 1 wait", t.get ("c1_wait_max"), "longest core 0 waited for the split"));
        o.add (row ("UAC missed", t.get ("uac_missed"),
                    t.get ("uac_missed") ? "IN tokens found no packet -- the USB recording has gaps"
                                         : "none -- the USB-audio endpoint was fed every frame",
                    false));

        if (t.hasRev5)
        {
            o.add ("");
            o.add ("  the gap's witness");
            o.add (row ("gaps over 1 ms", t.get ("gap_big"),
                        t.get ("gap_big") ? "times the 10 kHz tick went over a millisecond late"
                                          : "none -- nothing held the tick up",
                        false));
            if (t.get ("gap_big"))
            {
                o.add (row ("  the last one", t.get ("gap_last"), "ticks"));
                o.add ("    main loop was in   "
                       + crumb (fm1::mainLoopCrumb (t.get ("gap_where")), t.get ("gap_where")));
                o.add ("    and the audio ISR  "
                       + crumb (fm1::audioIsrCrumb (t.get ("gap_wisr")), t.get ("gap_wisr")));
                o.add ("    at uptime          " + String (t.get ("gap_at_ms") / 1000) + "."
                       + String (t.get ("gap_at_ms") % 1000).paddedLeft ('0', 3) + " s");
            }
            o.add (row ("LCD SPI timeouts", t.get ("lcd_timeouts"),
                        t.get ("lcd_timeouts") ? "fm1_lcd_wait gave up on the panel" : "none", false));
            o.add (row ("P33 timeouts", t.get ("p33_timeouts"),
                        t.get ("p33_timeouts") ? "a power-domain register access gave up" : "none", false));
            o.add (row ("core 1 bad jobs", t.get ("c1_bad"),
                        t.get ("c1_bad") ? "core 1 read a job it would not run" : "none", false));
        }

        if (t.hasRev6)
        {
            o.add ("");
            o.add (row ("output quiet for", t.get ("quiet_ms"),
                        t.get ("quiet_ms") ? "ms since the output fell under the floor"
                                           : "ms: something is sounding", false));
            o.add (row ("settings saves", t.get ("saves"),
                        t.get ("saves") ? "writes of the patch to flash since the clear" : "none", false));
            if (t.get ("saves"))
            {
                o.add ("    sector erase       " + String ((int) t.get ("erase_us"))
                       + " us   INTERRUPTS OFF THROUGHOUT");
                o.add ("    page programs      " + String ((int) t.get ("prog_us"))
                       + " us   (also interrupts off)");
                o.add ("    the whole save     " + String ((int) t.get ("save_ticks")) + " ticks = "
                       + String ((int) t.ticksToMicros (t.get ("save_ticks"))) + " us");
            }
        }
        o.add ("");
    }

    o.add ("  measured CPU: mixed loop " + tenths ((int) t.get ("mips_x10")) + " MIPS, ALU loop "
           + tenths ((int) t.get ("alu_mips_x10")) + " MIPS (no clock assumed)");
    return o.joinIntoString ("\n");
}

TextEditor* makeConsole()
{
    auto* e = new TextEditor();
    e->setMultiLine (true, false);
    e->setReadOnly (true);
    e->setScrollbarsShown (true);
    e->setCaretVisible (false);
    e->setFont (monoFont (13.0f));
    e->setColour (TextEditor::backgroundColourId, Colour (0xff17191c));
    e->setColour (TextEditor::textColourId, Colour (0xffd6dde3));
    e->setColour (TextEditor::outlineColourId, Colour (0xff2b3036));
    return e;
}

void setTextKeepingScroll (TextEditor& e, const String& text)
{
    if (e.getText() == text)
        return;
    const auto wasAtEnd = e.getCaretPosition() >= e.getText().length() - 2;
    e.setText (text, false);
    if (wasAtEnd)
        e.moveCaretToEnd();
}

// ---------------------------------------------------------------------------
// The strip's small furniture.
//
// DRAWN, NOT TYPESET. A gear and a warning triangle exist as characters, and
// using them would make the strip's meaning depend on which symbol font the
// machine happens to have -- a missing glyph is a box, and a box beside a
// parameter count reads as a bug in the plugin. §12.3 already says everything
// is a juce::Path for the DPI and the bundle size; this is the third reason.
// ---------------------------------------------------------------------------

class IconButton final : public Button
{
public:
    enum class Icon { gear, warning, close, caret };

    explicit IconButton (Icon i, const String& tip = {})
        : Button ("icon"), icon (i)
    {
        setTooltip (tip);
    }

    // Only the warning carries one, and only when it is non-zero: a badge
    // that is always there is furniture, and furniture is not read.
    void setBadge (int n)
    {
        if (n == badge)
            return;
        badge = n;
        repaint();
    }

    void setGlyphColour (Colour c)
    {
        if (c == tint)
            return;
        tint = c;
        repaint();
    }

    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat();
        if (over || down)
        {
            g.setColour (fm1::colour::line.withAlpha (down ? 0.9f : 0.6f));
            g.fillRoundedRectangle (r, 3.0f);
        }

        g.setColour (tint);
        switch (icon)
        {
            case Icon::gear:
            {
                // Stroked, with no filled hole: a hole has to be painted in
                // the background's colour, and this button sits on two of
                // them (the strip, and its own hover fill).
                const auto c = r.getCentre();
                const float outer = jmin (r.getWidth(), r.getHeight()) * 0.40f;
                Path p;
                p.addStar (c, 7, outer * 0.70f, outer, 0.0f);
                g.strokePath (p, PathStrokeType (1.2f, PathStrokeType::curved,
                                                 PathStrokeType::rounded));
                g.drawEllipse (Rectangle<float> (outer * 0.62f, outer * 0.62f)
                                   .withCentre (c), 1.2f);
                break;
            }

            case Icon::warning:
            {
                auto tri = r.removeFromLeft (r.getHeight());
                const auto c = tri.getCentre();
                const float s = tri.getHeight() * 0.40f;
                Path p;
                p.addTriangle (c.x, c.y - s, c.x + s * 1.12f, c.y + s * 0.84f,
                               c.x - s * 1.12f, c.y + s * 0.84f);
                g.strokePath (p, PathStrokeType (1.4f, PathStrokeType::curved,
                                                 PathStrokeType::rounded));
                g.fillRect (c.x - 0.7f, c.y - s * 0.30f, 1.4f, s * 0.70f);
                g.fillRect (c.x - 0.7f, c.y + s * 0.56f, 1.4f, 1.4f);
                if (badge > 0)
                {
                    g.setFont (fm1::monoFont (11.0f));
                    g.drawText (String (badge), r, Justification::centredLeft);
                }
                break;
            }

            case Icon::close:
            {
                const auto c = r.getCentre();
                const float s = jmin (r.getWidth(), r.getHeight()) * 0.26f;
                g.drawLine (c.x - s, c.y - s, c.x + s, c.y + s, 1.4f);
                g.drawLine (c.x - s, c.y + s, c.x + s, c.y - s, 1.4f);
                break;
            }

            case Icon::caret:
            {
                const auto c = r.getCentre();
                Path p;
                p.addTriangle (c.x - 3.5f, c.y - 2.0f, c.x + 3.5f, c.y - 2.0f, c.x, c.y + 2.5f);
                g.fillPath (p);
                break;
            }
        }
    }

private:
    Icon icon;
    int badge = 0;
    Colour tint { fm1::colour::textSecondary };
};

// A HEALTH DOT, which is the only telemetry §12.11 allows on the face. It is
// a diamond rather than a circle so that it is not mistaken for the status
// dot three inches to its left: they answer different questions.
class HealthDot final : public Button
{
public:
    HealthDot() : Button ("health")
    {
        setTooltip ("The instrument's schedule: green if no block was ever late and no "
                    "10 kHz tick went over a millisecond, amber if a tick did, red if "
                    "the DMA overtook the fill. Click for the whole frame.");
    }

    void setDotColour (Colour c)
    {
        if (c == dot)
            return;
        dot = c;
        repaint();
    }

    void paintButton (Graphics& g, bool over, bool down) override
    {
        auto r = getLocalBounds().toFloat();
        if (over || down)
        {
            g.setColour (fm1::colour::line.withAlpha (down ? 0.9f : 0.6f));
            g.fillRoundedRectangle (r, 3.0f);
        }
        const auto c = r.getCentre();
        const float s = 4.5f;
        Path p;
        p.startNewSubPath (c.x, c.y - s);
        p.lineTo (c.x + s, c.y);
        p.lineTo (c.x, c.y + s);
        p.lineTo (c.x - s, c.y);
        p.closeSubPath();
        g.setColour (dot);
        g.fillPath (p);
    }

private:
    Colour dot { fm1::colour::textDim };
};

// ---------------------------------------------------------------------------
// FOLLOW DEVICE | HOLD PROJECT
//
// §4: "This is the most consequential switch in the plugin and it is a
// checkbox on page two today. A checkbox with an invisible consequence is how
// people lose patches." So both words are always visible, the selected one is
// in capitals and lit and the other is in lower case and dim, and the fill
// under the selected word carries the consequence: §7's amber when the
// project is holding a patch the instrument does not have, and nothing
// alarming when it is following.
// ---------------------------------------------------------------------------

class SegmentedSwitch final : public Component,
                              public SettableTooltipClient
{
public:
    SegmentedSwitch (String leftWord, String rightWord, Colour leftFill, Colour rightFill)
        : a (std::move (leftWord)), b (std::move (rightWord)),
          fillA (leftFill), fillB (rightFill)
    {
    }

    void setLeftSelected (bool shouldBeLeft)
    {
        if (left == shouldBeLeft)
            return;
        left = shouldBeLeft;
        repaint();
    }

    std::function<void (bool leftSelected)> onChange;

    void paint (Graphics& g) override
    {
        auto r = getLocalBounds().toFloat();
        g.setColour (fm1::colour::bgApp);
        g.fillRoundedRectangle (r, 3.0f);

        auto half = r.withWidth (r.getWidth() * 0.5f);
        auto sel = left ? half : half.withX (r.getCentreX());
        g.setColour ((left ? fillA : fillB).withAlpha (0.22f));
        g.fillRoundedRectangle (sel, 3.0f);
        g.setColour ((left ? fillA : fillB).withAlpha (0.85f));
        g.fillRect (sel.getX() + 2.0f, sel.getY(), sel.getWidth() - 4.0f, 2.0f);

        g.setColour (fm1::colour::line);
        g.drawVerticalLine ((int) r.getCentreX(), r.getY() + 3.0f, r.getBottom() - 3.0f);

        auto word = [&] (const String& text, Rectangle<float> where, bool on)
        {
            g.setFont (fm1::captionFont());
            g.setColour (on ? fm1::colour::textPrimary : fm1::colour::textDim);
            g.drawText (on ? text.toUpperCase() : text.toLowerCase(),
                        where, Justification::centred, false);
        };
        word (a, half, left);
        word (b, half.withX (r.getCentreX()), ! left);
    }

    void mouseDown (const MouseEvent& e) override
    {
        const bool wantLeft = e.x < getWidth() / 2;
        if (wantLeft == left)
            return;
        left = wantLeft;
        repaint();
        if (onChange != nullptr)
            onChange (left);
    }

private:
    String a, b;
    Colour fillA, fillB;
    bool left = true;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SegmentedSwitch)
};

// ---------------------------------------------------------------------------
// TAG PILLS -- the folder's own vocabulary, ON the page.
//
// It was behind a button marked "Tags", and a menu of tags is a menu you have
// to remember to open -- which is the one thing a tag is for not having to do.
// A few hundred personal drones carry maybe twenty words between them; twenty
// pills fit two rows and are read without being clicked, so the vocabulary is
// visible at rest and the filter box is left for the thing you half-remember
// rather than the thing you named.
//
// SEVERAL AT ONCE, AND THEY AND TOGETHER, because "drone comb" out loud means
// the ones that are both. Alphabetical rather than by count: a pill that
// moves when a sidecar is edited is a pill you have to re-find.
//
// §6, never state in hue alone: a pill that is on is FILLED and its word is
// text.primary; a pill that is off is a hairline and a dim word. The count
// beside the word is monospaced, like every other number in this window.
// ---------------------------------------------------------------------------

class TagBar final : public Component
{
public:
    TagBar() = default;

    std::function<void()> onChange;

    static constexpr int kRowHeight = 18;
    static constexpr int kMaxRows   = 2;

    // Keeps whatever of the current choice still exists: re-reading the folder
    // must not silently widen the filter.
    void setTags (const std::vector<std::pair<String, int>>& counts)
    {
        pills.clear();
        for (const auto& c : counts)
            pills.push_back ({ c.first, String (c.second), {} });

        StringArray kept;
        for (const auto& t : on)
            for (const auto& p : pills)
                if (p.text == t) { kept.add (t); break; }
        on = kept;

        layoutPills();
        repaint();
    }

    const StringArray& chosen() const { return on; }

    void clearChoice()
    {
        if (on.isEmpty())
            return;
        on.clear();
        repaint();
    }

    // The height this wants at the width it has been given. Called from the
    // page's resized() before it hands over the bounds, so a folder with two
    // tags does not reserve the space a folder with twenty needs.
    int heightForWidth (int w)
    {
        width = w;
        return layoutPills();
    }

    void resized() override { width = getWidth(); layoutPills(); }

    void paint (Graphics& g) override
    {
        for (size_t i = 0; i < pills.size(); ++i)
        {
            const auto& p = pills[i];
            if (p.r.isEmpty())
                continue;
            const bool lit = on.contains (p.text);
            auto r = p.r.toFloat();

            g.setColour (lit ? fm1::colour::accent.withAlpha (0.28f)
                             : fm1::colour::bgApp);
            g.fillRoundedRectangle (r, (float) p.r.getHeight() * 0.5f);
            g.setColour (lit ? fm1::colour::accent.withAlpha (0.85f) : fm1::colour::line);
            g.drawRoundedRectangle (r.reduced (0.5f), (float) p.r.getHeight() * 0.5f, 1.0f);

            auto text = p.r.reduced (8, 0);
            g.setFont (fm1::monoFont (10.0f));
            g.setColour (lit ? fm1::colour::accent : fm1::colour::textDim);
            g.drawText (p.count, text.removeFromRight (countWidth (p.count)),
                        Justification::centredRight, false);
            g.setFont (fm1::sansFont (11.0f, lit));
            g.setColour (lit ? fm1::colour::textPrimary : fm1::colour::textSecondary);
            g.drawText (p.text, text, Justification::centredLeft, false);
        }

        if (! overflow.isEmpty())
        {
            auto r = overflow.toFloat();
            g.setColour (fm1::colour::bgApp);
            g.fillRoundedRectangle (r, (float) overflow.getHeight() * 0.5f);
            g.setColour (fm1::colour::line);
            g.drawRoundedRectangle (r.reduced (0.5f), (float) overflow.getHeight() * 0.5f, 1.0f);
            g.setFont (fm1::sansFont (11.0f));
            g.setColour (fm1::colour::textSecondary);
            g.drawText ("+" + String (hidden) + " more", overflow.reduced (6, 0),
                        Justification::centred, false);
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        if (! overflow.isEmpty() && overflow.contains (e.getPosition()))
        {
            showTheRest();
            return;
        }
        for (const auto& p : pills)
            if (p.r.contains (e.getPosition()))
            {
                toggle (p.text);
                return;
            }
    }

    void toggle (const String& tag)
    {
        if (on.contains (tag))
            on.removeString (tag);
        else
            on.add (tag);
        repaint();
        if (onChange != nullptr)
            onChange();
    }

private:
    struct Pill { String text, count; Rectangle<int> r; };

    static int countWidth (const String& c)
    {
        return GlyphArrangement::getStringWidthInt (fm1::monoFont (10.0f), c) + 4;
    }

    int layoutPills()
    {
        overflow = {};
        hidden = 0;
        if (pills.empty() || width <= 20)
        {
            for (auto& p : pills)
                p.r = {};
            return 0;
        }

        const int gapX = 5, gapY = 4;
        const int maxH = kMaxRows * kRowHeight + (kMaxRows - 1) * gapY;
        int x = 0, y = 0;
        bool full = false;

        for (auto& p : pills)
        {
            const int w = jmin (width,
                                GlyphArrangement::getStringWidthInt (fm1::sansFont (11.0f, true),
                                                                     p.text)
                                    + countWidth (p.count) + 20);
            if (full)
            {
                p.r = {};
                ++hidden;
                continue;
            }
            if (x > 0 && x + w > width)
            {
                // Out of rows rather than out of room: everything left goes
                // into the overflow pill, so no tag is ever unreachable.
                if (y + gapY + 2 * kRowHeight > maxH)
                {
                    full = true;
                    p.r = {};
                    ++hidden;
                    continue;
                }
                x = 0;
                y += kRowHeight + gapY;
            }
            p.r = { x, y, w, kRowHeight };
            x += w + gapX;
        }

        if (hidden > 0)
        {
            const int w = jmin (width,
                                GlyphArrangement::getStringWidthInt (
                                    fm1::sansFont (11.0f), "+" + String (hidden) + " more") + 14);
            // Make room on the last row by taking pills back, newest-placed
            // first; the count on the pill follows what it swallowed.
            while (x + w > width)
            {
                int k = -1;
                for (int i = (int) pills.size() - 1; i >= 0; --i)
                    if (! pills[(size_t) i].r.isEmpty()) { k = i; break; }
                if (k < 0)
                {
                    x = 0;
                    break;
                }
                x = pills[(size_t) k].r.getX();
                pills[(size_t) k].r = {};
                ++hidden;
            }
            overflow = { x, y, w, kRowHeight };
        }

        return y + kRowHeight;
    }

    void showTheRest()
    {
        PopupMenu m;
        m.addSectionHeader ("Every tag in this folder");
        for (size_t i = 0; i < pills.size(); ++i)
            m.addItem ((int) i + 1, pills[i].text + "   " + pills[i].count,
                       true, on.contains (pills[i].text));
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (this)
                             .withTargetScreenArea (localAreaToGlobal (overflow)),
                         [this] (int r)
                         {
                             if (r >= 1 && r <= (int) pills.size())
                                 toggle (pills[(size_t) r - 1].text);
                         });
    }

    std::vector<Pill> pills;
    StringArray on;
    Rectangle<int> overflow;
    int hidden = 0;
    int width = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (TagBar)
};

} // namespace

// ===========================================================================
// Device
// ===========================================================================

class Fm1BridgeEditor::DevicePage : public Component
{
public:
    explicit DevicePage (Fm1BridgeProcessor& p) : proc (p)
    {
        // THE HELD BANNER IS NOT HERE ANY MORE. It is the state in which the
        // plugin and the instrument are knowingly telling two different
        // stories, and §4 puts it on the face, where it cannot be two clicks
        // away. Saying it twice would make neither place authoritative.
        //
        // FOLLOW DEVICE has gone the same way, and for a sharper reason: it
        // was a checkbox on page two, and §4 is explicit that "a checkbox
        // with an invisible consequence is how people lose patches". It is
        // now the segmented switch on the strip, with both words showing.
        auto button = [this] (TextButton& b, const String& text, const String& tip)
        {
            b.setButtonText (text);
            b.setTooltip (tip);
            addAndMakeVisible (b);
        };

        button (dumpBtn, "Read from device",
                "DUMP: take the instrument's current patch. Reads only.");
        button (sendBtn, "Send project patch",
                "LOAD: write the project's patch into the instrument's RAM and apply it. "
                "This changes what the instrument sounds like immediately. "
                "It does NOT write flash.");
        button (saveBtn, "SAVE to flash",
                "What SHIFT+PATCH does on the panel. Erases a 4 KiB sector with the "
                "interrupts off -- the audio WILL break for the duration. Never automatic.");

        subBtn.setButtonText ("Subscribe to panel changes");
        subBtn.setTooltip ("SUBSCRIBE: the instrument pushes what moved on its panel, every 25 ms.");
        addAndMakeVisible (subBtn);

        // NAMED FOR WHAT IT DOES, not for what it is for. §4 is blunt about
        // this -- "a checkbox with an invisible consequence is how people
        // lose patches" -- so the label says SEND, which is the same word
        // the two buttons above it use for the same act, and the tooltip
        // spells out the whole of what a tick means before anything happens.
        socBtn.setButtonText ("Send this set's patch when the instrument connects");
        socBtn.setTooltip (
            "Saved with this set, and off everywhere else.\n\n"
            "When the MD-One connects -- the set is opened and finds it, or you plug "
            "it in -- its patch is compared with this set's. If they already agree, "
            "nothing happens. If they differ, the instrument's own buffer is written "
            "to Documents\\MD-One\\backups first and the set's patch is then LOADed "
            "over it.\n\n"
            "RAM only: nothing is written to flash, so the instrument's saved patch "
            "is untouched. If the backup cannot be written the send is abandoned.\n\n"
            "This does NOT fire on a plug-in scan, an A/B or an undo -- the bridge "
            "stays connected through all of those, and only a real connect counts.");
        addAndMakeVisible (socBtn);

        dumpBtn.onClick  = [this] { proc.bridge().requestDump(); };
        sendBtn.onClick  = [this] { confirmSend(); };
        saveBtn.onClick  = [this] { confirmSave(); };
        subBtn.onClick   = [this] { proc.bridge().setSubscribed (subBtn.getToggleState()); };
        socBtn.onClick   = [this] { proc.setSendOnConnectEnabled (socBtn.getToggleState()); };

        changes.reset (makeConsole());
        addAndMakeVisible (changes.get());
        log.reset (makeConsole());
        addAndMakeVisible (log.get());

        changesTitle.setText ("What moved on the device", dontSendNotification);
        logTitle.setText ("Bridge log", dontSendNotification);
        addAndMakeVisible (changesTitle);
        addAndMakeVisible (logTitle);
    }

    void refresh (const fm1::Fm1Bridge::Snapshot& s)
    {
        const bool connected = s.status == fm1::Fm1Bridge::Status::connected;
        dumpBtn.setEnabled (connected);
        sendBtn.setEnabled (connected && ! proc.projectPatch().empty());
        saveBtn.setEnabled (connected);
        subBtn.setEnabled (connected);
        subBtn.setToggleState (s.subscribed, dontSendNotification);

        // NOT gated on `connected`: this is what the NEXT connect will do,
        // so it has to be settable while there is nothing plugged in -- which
        // is exactly when somebody sets up a set for a gig.
        socBtn.setToggleState (proc.sendOnConnectEnabled(), dontSendNotification);

        setTextKeepingScroll (*changes,
                              s.recentChanges.isEmpty()
                                  ? String (s.subscribed
                                                ? "  subscribed. Turn something on the instrument."
                                                : "  not subscribed.")
                                  : s.recentChanges.joinIntoString ("\n"));
        setTextKeepingScroll (*log, s.log.joinIntoString ("\n"));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);

        auto row = r.removeFromTop (28);
        dumpBtn.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (6);
        sendBtn.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (6);
        saveBtn.setBounds (row.removeFromLeft (130));

        r.removeFromTop (6);
        auto row2 = r.removeFromTop (24);
        subBtn.setBounds (row2.removeFromLeft (230));
        row2.removeFromLeft (12);
        socBtn.setBounds (row2.removeFromLeft (340));

        r.removeFromTop (8);
        auto left = r.removeFromLeft (r.getWidth() / 2 - 4);
        r.removeFromLeft (8);
        changesTitle.setBounds (left.removeFromTop (20));
        changes->setBounds (left);
        logTitle.setBounds (r.removeFromTop (20));
        log->setBounds (r);
    }

private:
    void confirmSend()
    {
        AlertWindow::showAsync (
            MessageBoxOptions()
                .withIconType (MessageBoxIconType::WarningIcon)
                .withTitle ("Send the project's patch?")
                .withMessage ("Every parameter on the instrument will be overwritten with the "
                              "project's patch and applied straight away.\n\n"
                              "This writes RAM only -- nothing is written to flash, so the "
                              "instrument's saved patch is untouched until you press SAVE.")
                .withButton ("Send")
                .withButton ("Cancel"),
            [this] (int result) { if (result == 1) proc.sendProjectPatchToDevice(); });
    }

    void confirmSave()
    {
        AlertWindow::showAsync (
            MessageBoxOptions()
                .withIconType (MessageBoxIconType::WarningIcon)
                .withTitle ("Write the patch to flash?")
                .withMessage ("settings_save erases a 4 KiB flash sector with the interrupts "
                              "masked. The audio stops for about 17.4 ms and you will hear it.\n\n"
                              "This is the same thing SHIFT+PATCH does on the panel, and it is "
                              "the only thing in this plugin that touches flash.")
                .withButton ("Save now")
                .withButton ("Cancel"),
            [this] (int result) { if (result == 1) proc.bridge().requestSave(); });
    }

    Fm1BridgeProcessor& proc;
    Label changesTitle, logTitle;
    TextButton dumpBtn, sendBtn, saveBtn;
    ToggleButton subBtn, socBtn;
    std::unique_ptr<TextEditor> changes, log;
};

// ===========================================================================
// LIBRARY -- a TAB, not a drawer page
//
// §3 put this in the drawer with Device, Telemetry and All on the argument
// that they are plugin utilities rather than instrument pages. That argument
// holds for the other three and does not hold for this one, and the first
// real session said so: a patch library is not a setting you visit when
// something is wrong, it is the place a twenty-minute drone goes when it is
// finished and the place you come back to six months later looking for it.
//
// --- WHAT THE SECOND SESSION SAID ------------------------------------------
//
// "when tryin to manage patches .. the ux is horrible. no 'new patch' the
// interface is archaic". Both halves are fair and they are one complaint: the
// page could FIND a patch and could not do anything with a patch's life. It
// had store (which overwrote without asking), rename and recall; it had no
// new, no save, no save-as, no duplicate, no delete, and no way back to the
// sound you had four minutes ago. A list with a filter over it is the 1998
// part; the missing verbs are why it felt like a dead end.
//
// --- WHAT A NEW PATCH IS ON THIS INSTRUMENT --------------------------------
//
// NOT AN INIT PATCH, and that is the one design decision on this page worth
// arguing for. "New" on a subtractive synth means "clear the desk and build
// from silence" because that is how those are played. This instrument is
// played by leaving a sound running for twenty minutes and sculpting it; the
// useful origin is never silence, it is WHAT IS IN THE AIR RIGHT NOW. So:
//
//   New = a new NAME and a new identity over the sound that is already
//         playing. The bytes do not move. No parameter is written, nothing
//         is sent, nothing is on disk until Save.
//
// That is why the gesture is free of the thing the brief warns about -- a
// burst of 498 parameter writes down the MIDI path. There is no burst,
// because nothing changed except the word on the strip. The other two
// starting points are "from the selected patch" (a recall under a free name,
// which is adoptPatch -- held, not sent) and nothing else. There is
// deliberately no blank slate: this plugin has no authoritative silence to
// offer. The firmware's power-on defaults are not published over the wire,
// 687 zero bytes is not a patch but a mute instrument, and a "New" that made
// the owner's drone stop would be the worst button in the window.
//
// --- THE REST OF THE LIFECYCLE ----------------------------------------------
//
//   Save          writes <project name>.mdpatch. Over an existing file it
//                 asks ONCE per file per session, and the bytes it is about
//                 to replace go into the trail first, so a yes is reversible.
//   Save as...    a free name is pre-filled; it refuses to overwrite.
//   Duplicate     patch and sidecar together, under the next free name, and
//                 the name field takes focus so the copy can be renamed by
//                 typing.
//   Rename        unchanged: the filename IS the patch's name.
//   Replace...    on a row, for "put what I have now over that one".
//   Delete        TO THE RECYCLE BIN. This page refused to delete at all and
//                 the reason was that Explorer's delete has an undo; a trash
//                 move has exactly that undo, so the objection is answered
//                 instead of exported.
//   Recall        unchanged, and still the one path: fills the project's copy
//                 and stops. RECALL IS NOT SEND.
//   SESSION       the trail -- the last resting states of the sound, in RAM.
//                 See Fm1Librarian.h. Restore is a recall; Keep writes one.
//
// WHAT IS STILL NOT HERE, on purpose:
//
//   no audition. Hearing a patch means writing the instrument's RAM, which
//   rewrites every parameter on an instrument the owner may be playing.
//   Selecting a row must never do that, and no amount of browser polish is
//   worth a drone stopping.
//   no star / favourite. It would be a second tag system beside the tags,
//   and "fav" is already a tag that costs nothing and filters the same.
//   no folder tree beside the list. Tags are the organising axis here; a
//   folder column would be a second one competing with it over a few hundred
//   files that all live in one place.
//   no rating. Nobody rates their own drones twice the same way.
//
// --- WHAT WAS TAKEN FROM WHERE ----------------------------------------------
//
//   Serum 2 / Vital   tag pills that toggle and AND together, and a search
//                     that is one box over everything rather than a field
//                     per column.
//   u-he              the patch inspector as a COLUMN beside the list rather
//                     than a form docked under it -- the thing that most
//                     makes the old layout read as a dialog.
//   Pigments          row hover, and actions that live on the row's own
//                     context menu instead of a bank of buttons.
//   Elektron Transfer the computer-versus-device distinction kept explicit:
//                     the row that IS the project's patch is marked, and it
//                     says whether what is playing matches what is on disk.
//   Rejected          the factory-preset furniture -- banks, categories,
//                     cover art, authors, ratings, a thousand-row virtual
//                     list. That is for ten thousand presets somebody else
//                     made. This is a few hundred the owner made.
// ===========================================================================

class Fm1BridgeEditor::LibraryPage : public Component, private ListBoxModel
{
public:
    explicit LibraryPage (Fm1BridgeProcessor& p) : proc (p)
    {
        list.setModel (this);
        list.setRowHeight (42);
        list.setColour (ListBox::backgroundColourId, Colour (0xff17191c));
        list.setOutlineThickness (0);
        addAndMakeVisible (list);
        // The ListBox and its row components eat the mouse, so the page has to
        // ask for their events to know which row is under the pointer.
        list.addMouseListener (this, true);

        // --- the lifecycle, on the toolbar -----------------------------------

        newBtn.setButtonText ("New");
        newBtn.setColour (TextButton::buttonColourId,
                          fm1::colour::accent.withAlpha (0.28f));
        newBtn.setTooltip ("Start a new patch over the sound that is playing now: it takes "
                           "a free name and the sound is left exactly as it is.\n\n"
                           "No parameter is written, nothing is sent to the instrument and "
                           "nothing is on disk until you press Save.\n\n"
                           "There is no \"init\" here on purpose -- this is a drone "
                           "instrument and its useful starting point is what is already in "
                           "the air, not silence.");
        newBtn.onClick = [this] { newFromCurrent(); };
        addAndMakeVisible (newBtn);

        newCaret.onClick = [this] { showNewMenu(); };
        newCaret.setTooltip ("The other place a new patch can start from.");
        addAndMakeVisible (newCaret);

        saveBtn.setButtonText ("Save");
        saveBtn.setTooltip ("Write the project's patch to the library as "
                            "<name>.mdpatch -- the same raw bytes fm1_bridge.py reads.\n"
                            "Reads the instrument not at all and writes it not at all.");
        saveBtn.onClick = [this] { save(); };
        addAndMakeVisible (saveBtn);

        saveAsBtn.setButtonText ("Save as...");
        saveAsBtn.setTooltip ("Write it under a different name, and keep working under "
                              "that name from here on.");
        saveAsBtn.onClick = [this] { saveAs(); };
        addAndMakeVisible (saveAsBtn);

        standing.setFont (fm1::captionFont());
        standing.setJustificationType (Justification::centredLeft);
        standing.setTooltip ("Whether the sound the project is holding is already in the "
                             "library under its own name.");
        addAndMakeVisible (standing);

        // --- finding one -----------------------------------------------------

        filterBox.setTextToShowWhenEmpty ("search names, tags and notes",
                                          fm1::colour::textDim);
        filterBox.setTooltip ("Type words. Every word has to appear somewhere in a patch's "
                              "name, its tags or its note -- so \"drone comb\" finds the "
                              "ones that are both. Escape clears it.");
        filterBox.onTextChange = [this] { rebuildView(); };
        filterBox.onEscapeKey  = [this] { filterBox.setText ({}, false); rebuildView(); };
        addAndMakeVisible (filterBox);

        tagBar.onChange = [this] { rebuildView(); };
        addAndMakeVisible (tagBar);

        sortBtn.setTooltip ("Newest first, or by name. Newest is what you want after a save; "
                            "by name is what you want when you are browsing.");
        sortBtn.onClick = [this] { byName = ! byName; updateSortButton(); rebuildView(); };
        updateSortButton();
        addAndMakeVisible (sortBtn);

        moreBtn.setButtonText ("Folder");
        moreBtn.setTooltip ("The folder this library is pointed at: change it, open it in "
                            "Explorer, or re-read it.");
        moreBtn.onClick = [this] { showFolderMenu(); };
        addAndMakeVisible (moreBtn);

        countLabel.setFont (monoFont (11.0f));
        countLabel.setColour (Label::textColourId, fm1::colour::textDim);
        countLabel.setJustificationType (Justification::centredRight);
        addAndMakeVisible (countLabel);

        // --- the inspector, as a column --------------------------------------

        bigName.setFont (fm1::sansFont (17.0f, true));
        bigName.setColour (Label::textColourId, fm1::colour::textPrimary);
        addAndMakeVisible (bigName);

        facts.setFont (monoFont (10.5f));
        facts.setColour (Label::textColourId, fm1::colour::textDim);
        addAndMakeVisible (facts);

        auto field = [this] (TextEditor& e, Label& l, const String& text, const String& tip)
        {
            l.setText (text, dontSendNotification);
            l.setFont (fm1::captionFont());
            l.setColour (Label::textColourId, fm1::colour::textSecondary);
            l.setJustificationType (Justification::bottomLeft);
            addAndMakeVisible (l);
            e.setTooltip (tip);
            addAndMakeVisible (e);
        };

        field (nameBox, nameLabel, "NAME",
               "The filename IS the patch's name. Return renames the .mdpatch and its "
               "sidecar together.");
        field (tagsBox, tagsLabel, "TAGS",
               "Comma separated, lower-cased. Written to <name>.mdnote beside the patch, "
               "never into the patch -- the .mdpatch stays byte-for-byte what "
               "fm1_bridge.py dumped.");
        field (noteBox, noteLabel, "NOTE",
               "One line about this sound, in the same sidecar. Saved when you press "
               "Return or click away.");

        nameBox.onReturnKey = [this] { renameSelected(); };
        nameBox.onEscapeKey = [this] { loadInspector(); };
        tagsBox.onReturnKey  = [this] { flushInspector(); };
        tagsBox.onFocusLost  = [this] { flushInspector(); };
        noteBox.onReturnKey  = [this] { flushInspector(); };
        noteBox.onFocusLost  = [this] { flushInspector(); };

        recallBtn.setButtonText ("Recall into the project");
        recallBtn.setColour (TextButton::buttonColourId,
                             fm1::colour::accent.withAlpha (0.28f));
        recallBtn.setTooltip ("Make the selected file the project's patch. This does NOT "
                              "touch the instrument -- the held bar's Send does, behind a "
                              "confirmation.");
        recallBtn.onClick = [this] { recall(); };
        addAndMakeVisible (recallBtn);

        dupBtn.setButtonText ("Duplicate");
        dupBtn.setTooltip ("Copy it, tags and note included, under the next free name.");
        dupBtn.onClick = [this] { duplicateSelected(); };
        addAndMakeVisible (dupBtn);

        replaceBtn.setButtonText ("Replace");
        replaceBtn.setTooltip ("Write the project's patch over the selected file, keeping "
                               "its name, its tags and its note.");
        replaceBtn.onClick = [this] { replaceSelected(); };
        addAndMakeVisible (replaceBtn);

        deleteBtn.setButtonText ("Delete");
        deleteBtn.setTooltip ("Move the patch and its sidecar to the recycle bin, where "
                              "Explorer can put them back.");
        deleteBtn.onClick = [this] { deleteSelected(); };
        addAndMakeVisible (deleteBtn);

        // --- the trail --------------------------------------------------------

        trailTitle.setText ("SESSION", dontSendNotification);
        trailTitle.setFont (fm1::captionFont());
        trailTitle.setColour (Label::textColourId, fm1::colour::textSecondary);
        trailTitle.setTooltip ("Where the sound came to rest, since this plugin loaded. "
                               "Kept in memory only -- nothing here is on disk until you "
                               "press Keep, and nothing here was ever sent to the "
                               "instrument.");
        addAndMakeVisible (trailTitle);

        trail.setModel (&trailModel);
        trail.setRowHeight (24);
        trail.setColour (ListBox::backgroundColourId, Colour (0xff17191c));
        trail.setOutlineThickness (0);
        addAndMakeVisible (trail);

        restoreBtn.setButtonText ("Restore");
        restoreBtn.setTooltip ("Put that state back into the project. The instrument is "
                               "NOT written -- the held bar's Send does that.");
        restoreBtn.onClick = [this] { restoreMoment(); };
        addAndMakeVisible (restoreBtn);

        keepBtn.setButtonText ("Keep as a patch...");
        keepBtn.setTooltip ("Write that state into the library under a name of its own. "
                            "This is how something in here stops being temporary.");
        keepBtn.onClick = [this] { keepMoment(); };
        addAndMakeVisible (keepBtn);

        // --- the bottom line ---------------------------------------------------

        status.setFont (monoFont (11.5f));
        addAndMakeVisible (status);
        folderLabel.setFont (monoFont (10.5f));
        folderLabel.setColour (Label::textColourId, fm1::colour::textDim);
        folderLabel.setJustificationType (Justification::centredRight);
        addAndMakeVisible (folderLabel);

        proc.librarian().refresh();
        rebuildView();
    }

    // The folder is handled in Explorer as well as here, so becoming visible
    // is the moment to believe the disk over the last thing we read.
    void visibilityChanged() override
    {
        if (isVisible())
        {
            proc.librarian().refresh();
            rebuildView();
        }
    }

    void refresh()
    {
        folderLabel.setText (proc.librarian().folder().getFullPathName(), dontSendNotification);

        const int total = proc.librarian().items().size();
        const int shown = (int) visible.size();
        countLabel.setText (shown == total ? String (total) + " patches"
                                           : String (shown) + " of " + String (total),
                            dontSendNotification);

        updateStanding();

        const bool haveProjectPatch = ! proc.projectPatch().empty();
        newBtn.setEnabled (haveProjectPatch || selectedItem() != nullptr);
        saveBtn.setEnabled (haveProjectPatch);
        saveAsBtn.setEnabled (haveProjectPatch);

        const bool one = selectedItem() != nullptr;
        recallBtn.setEnabled (one);
        dupBtn.setEnabled (one);
        deleteBtn.setEnabled (one);
        replaceBtn.setEnabled (one && haveProjectPatch);
        nameBox.setEnabled (one);
        tagsBox.setEnabled (one);
        noteBox.setEnabled (one);

        // The trail grows on the editor's tick whether this page is looked at
        // or not, so the only thing to do here is notice that it has.
        const int moments = (int) proc.librarian().moments().size();
        if (moments != shownMoments)
        {
            shownMoments = moments;
            trail.updateContent();
            // Newest at the top: the thing you want back is almost always the
            // thing you just left.
            trail.repaint();
        }
        const bool pick = trail.getSelectedRow() >= 0;
        restoreBtn.setEnabled (pick);
        keepBtn.setEnabled (pick);
    }

    void paint (Graphics& g) override
    {
        g.setColour (fm1::colour::line);
        g.drawHorizontalLine (headerBottom, 8.0f, (float) getWidth() - 8.0f);
        g.drawVerticalLine (columnX, (float) headerBottom + 6.0f,
                            (float) getHeight() - 26.0f);
        g.drawHorizontalLine (trailTop, (float) columnX + 12.0f, (float) getWidth() - 8.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);

        // Row one: the verbs on the left, the search in the middle, the
        // folder on the right. Nothing here is a word the owner has to learn.
        auto top = r.removeFromTop (26);
        newBtn.setBounds (top.removeFromLeft (52));
        newCaret.setBounds (top.removeFromLeft (16));
        top.removeFromLeft (6);
        saveBtn.setBounds (top.removeFromLeft (54));
        top.removeFromLeft (4);
        saveAsBtn.setBounds (top.removeFromLeft (76));
        top.removeFromLeft (8);
        standing.setBounds (top.removeFromLeft (150));

        moreBtn.setBounds (top.removeFromRight (64));
        top.removeFromRight (4);
        sortBtn.setBounds (top.removeFromRight (110));
        top.removeFromRight (12);
        filterBox.setBounds (top.removeFromLeft (jmin (420, jmax (0, top.getWidth()))));

        r.removeFromTop (6);

        // Row two: the vocabulary. It takes the height it needs and no more.
        auto tagRow = r.removeFromTop (0);
        const int tagW = jmax (40, r.getWidth() - 110);
        const int tagH = tagBar.heightForWidth (tagW);
        if (tagH > 0)
        {
            tagRow = r.removeFromTop (tagH);
            countLabel.setBounds (tagRow.removeFromRight (110).withHeight (16));
            tagBar.setBounds (tagRow.removeFromLeft (tagW));
            tagBar.setVisible (true);
            r.removeFromTop (6);
        }
        else
        {
            tagBar.setVisible (false);
            countLabel.setBounds (r.removeFromTop (16).removeFromRight (110));
            r.removeFromTop (2);
        }

        headerBottom = r.getY();
        r.removeFromTop (7);

        auto bottom = r.removeFromBottom (18);
        status.setBounds (bottom.removeFromLeft (bottom.getWidth() * 55 / 100));
        folderLabel.setBounds (bottom);
        r.removeFromBottom (4);

        // The inspector is a COLUMN, not a form docked under the list. That
        // one move is most of the difference between this and a dialog.
        auto side = r.removeFromRight (jlimit (260, 360, r.getWidth() * 28 / 100));
        columnX = side.getX() - 6;
        r.removeFromRight (13);
        list.setBounds (r);

        bigName.setBounds (side.removeFromTop (22));
        facts.setBounds (side.removeFromTop (14));
        side.removeFromTop (8);

        auto field = [&side] (Label& l, TextEditor& e)
        {
            l.setBounds (side.removeFromTop (13));
            e.setBounds (side.removeFromTop (22));
            side.removeFromTop (6);
        };
        field (nameLabel, nameBox);
        field (tagsLabel, tagsBox);
        field (noteLabel, noteBox);

        side.removeFromTop (2);
        recallBtn.setBounds (side.removeFromTop (26));
        side.removeFromTop (5);
        {
            auto row = side.removeFromTop (22);
            const int w = (row.getWidth() - 8) / 3;
            dupBtn.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (4);
            replaceBtn.setBounds (row.removeFromLeft (w));
            row.removeFromLeft (4);
            deleteBtn.setBounds (row);
        }

        side.removeFromTop (10);
        trailTop = side.getY();
        side.removeFromTop (7);
        trailTitle.setBounds (side.removeFromTop (14));
        side.removeFromTop (4);
        auto trailButtons = side.removeFromBottom (22);
        restoreBtn.setBounds (trailButtons.removeFromLeft (76));
        trailButtons.removeFromLeft (4);
        keepBtn.setBounds (trailButtons.removeFromLeft (132));
        side.removeFromBottom (5);
        trail.setBounds (side);
    }

    // --- the list ------------------------------------------------------------

    int getNumRows() override { return (int) visible.size(); }

    void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
    {
        const auto* it = itemAt (row);
        if (it == nullptr)
            return;

        const bool isProject = it->name == proc.projectPatchName();

        if (selected)
        {
            g.setColour (fm1::colour::accent.withAlpha (0.18f));
            g.fillRect (0, 0, w, h);
            g.setColour (fm1::colour::accent);
            g.fillRect (0, 0, 2, h);
        }
        else if (row == hoverRow)
        {
            g.setColour (fm1::colour::line.withAlpha (0.45f));
            g.fillRect (0, 0, w, h);
        }

        auto r = Rectangle<int> (0, 0, w, h).reduced (10, 5);
        auto line1 = r.removeFromTop (17);
        r.removeFromTop (1);
        auto line2 = r;

        // The right of the first line is the file's own facts: when it was
        // written, and how big it is. A patch that will not open is red here
        // and not somewhere else.
        g.setFont (monoFont (11.0f));
        g.setColour (fm1::colour::textDim);
        g.drawText (it->modified.formatted ("%Y-%m-%d %H:%M"),
                    line1.removeFromRight (104), Justification::centredRight, false);
        const bool broken = it->bytes <= 0;
        g.setColour (broken ? Colour (0xffe05c5c) : fm1::colour::textDim);
        g.drawText (broken ? String ("EMPTY") : String (it->bytes) + " B",
                    line1.removeFromRight (56), Justification::centredRight, false);

        // WHICH ROW THE PROJECT IS ON, and whether what is playing is already
        // in it. Without this the library can tell you everything about a
        // folder and nothing about where you are standing in it.
        if (isProject)
        {
            auto chip = line1.removeFromLeft (chipWidth (standingWord()));
            g.setColour (standingColour().withAlpha (0.20f));
            g.fillRoundedRectangle (chip.reduced (0, 1).toFloat(), 7.0f);
            g.setFont (fm1::captionFont());
            g.setColour (standingColour());
            g.drawText (standingWord(), chip, Justification::centred, false);
            line1.removeFromLeft (6);
        }

        g.setFont (fm1::sansFont (13.5f, isProject));
        g.setColour (broken ? Colour (0xffe05c5c) : fm1::colour::textPrimary);
        g.drawText (it->name, line1, Justification::centredLeft, true);

        if (! it->tags.isEmpty())
        {
            const auto tagText = it->tags.joinIntoString ("  ");
            const int tw = jmin (line2.getWidth() / 2,
                                 GlyphArrangement::getStringWidthInt (fm1::monoFont (11.0f),
                                                                      tagText) + 10);
            g.setFont (fm1::monoFont (11.0f));
            g.setColour (fm1::colour::accent.withAlpha (0.90f));
            g.drawText (tagText, line2.removeFromLeft (tw), Justification::centredLeft, true);
        }
        if (it->note.isNotEmpty())
        {
            g.setFont (fm1::sansFont (11.5f));
            g.setColour (fm1::colour::textDim);
            g.drawText (it->note, line2, Justification::centredLeft, true);
        }
    }

    void listBoxItemDoubleClicked (int, const MouseEvent&) override { recall(); }

    void listBoxItemClicked (int row, const MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            showRowMenu (row);
    }

    void returnKeyPressed (int) override { recall(); }
    void deleteKeyPressed (int) override { deleteSelected(); }

    String getTooltipForRow (int row) override
    {
        const auto* it = itemAt (row);
        if (it == nullptr)
            return {};
        String t = it->file.getFullPathName();
        if (it->note.isNotEmpty())
            t << "\n" << it->note;
        t << "\nRight-click for what can be done with it.";
        return t;
    }

    void selectedRowsChanged (int) override
    {
        loadInspector();
        refresh();
    }

    // THE ONE RECALL PATH. The connection strip's patch-name dropdown (§4)
    // is a second way to reach it and deliberately not a second copy of it:
    // the size and magic checks below are the reason a file from another
    // firmware cannot quietly become the project's patch, and a duplicate of
    // them is a duplicate that will one day disagree.
    //
    // RECALL IS NOT SEND. It fills the project's copy of the patch and stops.
    bool recallFile (const File& f, const String& name)
    {
        String err;
        auto bytes = proc.librarian().read (f, err);
        if (bytes.empty())
            return fail (err);
        if (! adoptBytes (bytes, name))
            return false;
        revealFile (f);
        ok ("\"" + name + "\" is now the project's patch -- not sent. "
            "Use Send on the held bar, or the Device page.");
        return true;
    }

    // --- the gestures the strip can reach ------------------------------------

    // A NEW PATCH IS A NEW NAME OVER THE SOUND THAT IS PLAYING. Read the long
    // argument at the top of this class; the whole of the implementation is
    // the point, because there is nothing in it. No bytes move, no parameter
    // is written, no MIDI leaves, the follow/hold switch is not touched and
    // no file is created. The instrument does not find out, because nothing
    // happened to it.
    void newFromCurrent()
    {
        if (proc.projectPatch().empty())
        {
            fail ("there is no sound to start from yet -- connect the instrument, or "
                  "pick a patch below and use New > from the selected patch");
            return;
        }
        const auto name = proc.librarian().nextName (proc.projectPatchName());
        proc.setProjectPatchName (name);
        rebuildView();
        ok ("\"" + name + "\" is a new patch over the sound that is playing. Nothing was "
            "written to the instrument and nothing is on disk until you Save.");
    }

private:
    // --- the view over the folder --------------------------------------------

    const fm1::Librarian::Item* itemAt (int row) const
    {
        const auto& items = proc.librarian().items();
        if (row < 0 || row >= (int) visible.size())
            return nullptr;
        const int i = visible[(size_t) row];
        return i >= 0 && i < items.size() ? &items.getReference (i) : nullptr;
    }

    const fm1::Librarian::Item* selectedItem() const { return itemAt (list.getSelectedRow()); }

    static bool matches (const fm1::Librarian::Item& it, const StringArray& words,
                         const StringArray& tags)
    {
        // The pills are an AND over the tag set proper; the words are an AND
        // over everything at once, so a word can land in the name, a tag or
        // the note and the user does not have to know which they remember.
        for (const auto& t : tags)
            if (! it.tags.contains (t))
                return false;
        if (words.isEmpty())
            return true;
        const auto hay = (it.name + " " + it.tags.joinIntoString (" ") + " " + it.note)
                             .toLowerCase();
        for (const auto& w : words)
            if (! hay.contains (w))
                return false;
        return true;
    }

    void rebuildView()
    {
        const auto keep = selectedItem() != nullptr ? selectedItem()->file : File();

        tagBar.setTags (proc.librarian().tagCounts());

        auto words = StringArray::fromTokens (filterBox.getText().toLowerCase(), " ", {});
        words.removeEmptyStrings();
        const auto tags = tagBar.chosen();

        const auto& items = proc.librarian().items();
        visible.clear();
        for (int i = 0; i < items.size(); ++i)
            if (matches (items.getReference (i), words, tags))
                visible.push_back (i);

        if (byName)
            std::stable_sort (visible.begin(), visible.end(),
                              [&items] (int a, int b)
                              {
                                  return items.getReference (a).name
                                             .compareNatural (items.getReference (b).name) < 0;
                              });
        // Otherwise the Librarian's own order, which is newest first.

        list.updateContent();
        if (keep != File())
            selectFile (keep);
        else
            list.deselectAllRows();
        loadInspector();
        resized();          // the pill row may have changed height
        refresh();
        list.repaint();
    }

    // Scrolls to it: a selection you cannot see is not a selection. Returns
    // false when the file is in the folder but the filter is hiding it.
    bool selectFile (const File& f)
    {
        for (int row = 0; row < (int) visible.size(); ++row)
            if (const auto* it = itemAt (row); it != nullptr && it->file == f)
            {
                list.selectRow (row);
                return true;
            }
        return false;
    }

    // ... and when the filter IS hiding it, the filter goes rather than the
    // plugin quietly doing something to a patch it is not showing.
    void revealFile (const File& f)
    {
        if (selectFile (f) || (filterBox.getText().isEmpty() && tagBar.chosen().isEmpty()))
            return;
        filterBox.setText ({}, false);
        tagBar.clearChoice();
        rebuildView();
        selectFile (f);
    }

    void updateSortButton()
    {
        sortBtn.setButtonText (byName ? "Sort: by name" : "Sort: newest");
    }

    // --- is what is playing already on disk? ---------------------------------
    //
    // A text editor's modified dot, and it answers the question the old page
    // could not: the folder knows everything about the files and nothing
    // about where the owner is standing among them. Recomputed only when the
    // bytes or the name actually move -- a 687-byte read, not a scan.

    enum class Standing { nothing, unsaved, saved, differs };

    void updateStanding()
    {
        const auto bytes = proc.projectPatch();
        const auto name = proc.projectPatchName();
        if (bytes == comparedBytes && name == comparedName)
            return;
        comparedBytes = bytes;
        comparedName = name;

        if (bytes.empty())
            stands = Standing::nothing;
        else if (! proc.librarian().exists (name))
            stands = Standing::unsaved;
        else
        {
            String err;
            const auto f = proc.librarian().folder()
                               .getChildFile (fm1::Librarian::sanitise (name)
                                              + fm1::Librarian::kExtension);
            stands = proc.librarian().read (f, err) == bytes ? Standing::saved
                                                             : Standing::differs;
        }

        standing.setColour (Label::textColourId, standingColour());
        standing.setText (stands == Standing::nothing ? String()
                          : stands == Standing::saved ? "SAVED"
                          : stands == Standing::unsaved ? "NOT IN THE LIBRARY"
                                                        : "UNSAVED CHANGES",
                          dontSendNotification);
        list.repaint();
    }

    String standingWord() const
    {
        return stands == Standing::saved ? "PROJECT"
             : stands == Standing::differs ? "PROJECT \xe2\x80\xa2"
                                           : "PROJECT";
    }

    Colour standingColour() const
    {
        return stands == Standing::saved   ? Colour (0xff5fb87a)
             : stands == Standing::differs ? fm1::colour::inFlight
             : stands == Standing::unsaved ? fm1::colour::textSecondary
                                           : fm1::colour::textDim;
    }

    static int chipWidth (const String& word)
    {
        return GlyphArrangement::getStringWidthInt (fm1::captionFont(), word) + 12;
    }

    // --- the inspector --------------------------------------------------------

    void loadInspector()
    {
        const auto* it = selectedItem();
        inspected = it != nullptr ? it->file : File();
        loadedTags = it != nullptr ? it->tags.joinIntoString (", ") : String();
        loadedNote = it != nullptr ? it->note : String();

        if (! nameBox.hasKeyboardFocus (false))
            nameBox.setText (it != nullptr ? it->name : String(), false);
        if (! tagsBox.hasKeyboardFocus (false))
            tagsBox.setText (loadedTags, false);
        if (! noteBox.hasKeyboardFocus (false))
            noteBox.setText (loadedNote, false);

        bigName.setText (it == nullptr ? "nothing selected" : it->name, dontSendNotification);
        bigName.setColour (Label::textColourId,
                           it == nullptr ? fm1::colour::textDim : fm1::colour::textPrimary);
        facts.setText (it == nullptr
                           ? String()
                           : String (it->bytes) + " B   magic 0x"
                                 + String::toHexString (it->magic).toUpperCase() + "   "
                                 + it->modified.formatted ("%Y-%m-%d %H:%M"),
                       dontSendNotification);
    }

    // Writes the sidecar if, and only if, something was actually typed. Called
    // on Return and on focus leaving either box -- including the focus loss
    // that happens when the next row is clicked, which is why it uses
    // `inspected` rather than the selection.
    void flushInspector()
    {
        if (inspected == File() || ! inspected.existsAsFile())
            return;
        const auto tags = fm1::Librarian::parseTags (tagsBox.getText());
        const auto note = noteBox.getText().trim();
        if (tags.joinIntoString (", ") == loadedTags && note == loadedNote)
            return;

        String err;
        if (! proc.librarian().annotate (inspected, tags, note, err))
        {
            fail (err);
            return;
        }
        const auto keep = inspected;
        ok ("saved " + fm1::Librarian::sidecarFor (keep).getFileName()
            + " -- the patch file itself was not touched");
        rebuildView();
        selectFile (keep);
    }

    void renameSelected()
    {
        const auto* it = selectedItem();
        if (it == nullptr)
            return;
        const auto was = it->name;
        const auto wanted = nameBox.getText().trim();
        if (wanted.isEmpty() || wanted == was)
            return;

        const auto from = it->file;
        String err;
        const auto to = proc.librarian().rename (from, wanted, err);
        if (to == File())
        {
            fail (err);
            loadInspector();
            return;
        }
        // The project's patch is named by the file it came from, so a rename
        // of the file it came from is a rename of it.
        if (proc.projectPatchName() == was)
            proc.setProjectPatchName (to.getFileNameWithoutExtension());

        if (err.isEmpty())
            ok (was + " is now " + to.getFileName());
        else
            warn (err);
        rebuildView();
        revealFile (to);
    }

    // --- new, save, save-as, duplicate, replace, delete -----------------------

    void showNewMenu()
    {
        const auto* it = selectedItem();
        PopupMenu m;
        m.addSectionHeader ("Start a new patch");
        m.addItem (1, "From the sound that is playing now",
                   ! proc.projectPatch().empty());
        m.addItem (2, it != nullptr ? "From \"" + it->name + "\"" : String ("From the selected patch"),
                   it != nullptr);
        m.addSeparator();
        m.addItem (3, "there is no \"init\" -- see the New button's tooltip", false, false);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&newCaret),
                         [this] (int r)
                         {
                             if (r == 1)
                                 newFromCurrent();
                             else if (r == 2)
                                 newFromSelected();
                         });
    }

    // The other honest origin: somebody else's finished sound, under a name
    // that is yours, so the thing you came from is not the thing you save
    // over. Still a recall, so still held and still not sent.
    void newFromSelected()
    {
        const auto* it = selectedItem();
        if (it == nullptr)
            return;
        const auto name = proc.librarian().nextName (it->name);
        if (! recallFile (it->file, name))
            return;
        ok ("\"" + name + "\" is a new patch starting from " + it->file.getFileName()
            + " -- held, not sent, and not on disk until you Save.");
    }

    void save()
    {
        const auto bytes = proc.projectPatch();
        if (bytes.empty())
        {
            fail ("there is no patch to save -- dump one from the device first");
            return;
        }
        const auto name = proc.projectPatchName();
        const auto target = proc.librarian().folder()
                                .getChildFile (fm1::Librarian::sanitise (name)
                                               + fm1::Librarian::kExtension);

        if (! target.existsAsFile())
        {
            writePatch (name, bytes, false);
            return;
        }

        String err;
        const auto onDisk = proc.librarian().read (target, err);
        if (onDisk == bytes)
        {
            ok ("\"" + name + "\" is already saved -- the file on disk is these exact bytes");
            revealFile (target);
            return;
        }

        // ONCE PER FILE PER SESSION. A save that silently replaces a patch is
        // how people lose work, and a save that asks every single time while
        // you are sculpting is how people stop saving. Asking the first time
        // is the only answer that is neither.
        if (confirmed.contains (target.getFullPathName()))
        {
            replaceWithProject (target, name, bytes);
            return;
        }
        AlertWindow::showAsync (
            MessageBoxOptions()
                .withIconType (MessageBoxIconType::QuestionIcon)
                .withTitle ("Replace \"" + name + "\"?")
                .withMessage (target.getFileName() + " already holds a different sound.\n\n"
                              "What it holds now goes into SESSION first, so this can be "
                              "undone for as long as the plugin stays loaded. Saving again "
                              "over this name will not ask.")
                .withButton ("Replace")
                .withButton ("Cancel"),
            // A SAFE POINTER AND NOT `this`. The window can be closed while a
            // confirmation is open -- the dialog outlives the page, and the
            // answer arrives at whatever is left.
            [safe = Component::SafePointer<LibraryPage> (this), target, name, bytes] (int r)
            {
                if (r != 1 || safe == nullptr)
                    return;
                safe->confirmed.add (target.getFullPathName());
                safe->replaceWithProject (target, name, bytes);
            });
    }

    // The bytes about to be lost go into the trail BEFORE they are replaced,
    // which is what makes an overwrite something you can take back.
    void replaceWithProject (const File& target, const String& name,
                             const std::vector<uint8_t>& bytes)
    {
        String err;
        const auto was = proc.librarian().read (target, err);
        if (! was.empty() && was != bytes)
            proc.librarian().mark (was, target.getFileNameWithoutExtension());
        writePatch (name, bytes, true);
    }

    void writePatch (const String& name, const std::vector<uint8_t>& bytes, bool overwrite)
    {
        String err;
        const auto f = proc.librarian().store (name, bytes, overwrite, err);
        if (f == File())
        {
            fail (err);
            return;
        }
        confirmed.add (f.getFullPathName());
        proc.setProjectPatchName (f.getFileNameWithoutExtension());
        comparedName = {};          // force the standing to be re-read
        ok ("saved " + f.getFileName() + " (" + String ((int) bytes.size())
            + " bytes) -- nothing was written to the instrument");
        rebuildView();
        revealFile (f);
    }

    void saveAs()
    {
        const auto bytes = proc.projectPatch();
        if (bytes.empty())
        {
            fail ("there is no patch to save -- dump one from the device first");
            return;
        }
        askForName ("Save as", "A name for the project's patch. The .mdpatch holds the "
                               "raw bytes and nothing else.",
                    proc.librarian().nextName (proc.projectPatchName()),
                    [this, bytes] (const String& name)
                    {
                        if (proc.librarian().exists (name))
                        {
                            fail (name + " already exists -- use Save to replace it, or "
                                         "pick another name");
                            return;
                        }
                        writePatch (name, bytes, false);
                    });
    }

    void duplicateSelected()
    {
        const auto* it = selectedItem();
        if (it == nullptr)
            return;
        String err;
        const auto to = proc.librarian().duplicate (it->file,
                                                    proc.librarian().nextName (it->name), err);
        if (to == File())
        {
            fail (err);
            return;
        }
        rebuildView();
        revealFile (to);
        // Straight into renaming it: a duplicate is almost never wanted under
        // the name the machine picked.
        nameBox.grabKeyboardFocus();
        nameBox.selectAll();
        if (err.isEmpty())
            ok ("copied to " + to.getFileName() + " -- its tags and note came with it");
        else
            warn (err);
    }

    void replaceSelected()
    {
        const auto* it = selectedItem();
        const auto bytes = proc.projectPatch();
        if (it == nullptr || bytes.empty())
            return;
        const auto target = it->file;
        const auto name = it->name;
        AlertWindow::showAsync (
            MessageBoxOptions()
                .withIconType (MessageBoxIconType::QuestionIcon)
                .withTitle ("Replace \"" + name + "\"?")
                .withMessage ("The project's patch goes over " + target.getFileName()
                              + ". Its name, its tags and its note stay as they are, and "
                                "what it holds now goes into SESSION first.\n\n"
                                "The instrument is not written either way.")
                .withButton ("Replace")
                .withButton ("Cancel"),
            [safe = Component::SafePointer<LibraryPage> (this), target, name, bytes] (int r)
            {
                if (r != 1 || safe == nullptr)
                    return;
                safe->confirmed.add (target.getFullPathName());
                safe->replaceWithProject (target, name, bytes);
            });
    }

    void deleteSelected()
    {
        const auto* it = selectedItem();
        if (it == nullptr)
            return;
        const auto target = it->file;
        const auto name = it->name;
        AlertWindow::showAsync (
            MessageBoxOptions()
                .withIconType (MessageBoxIconType::WarningIcon)
                .withTitle ("Delete \"" + name + "\"?")
                .withMessage (target.getFileName() + " and its .mdnote go to the RECYCLE "
                              "BIN, where Explorer can put them back.\n\n"
                              "Nothing on the instrument changes.")
                .withButton ("Delete")
                .withButton ("Cancel"),
            [safe = Component::SafePointer<LibraryPage> (this), target, name] (int r)
            {
                if (r != 1 || safe == nullptr)
                    return;
                String err;
                if (! safe->proc.librarian().discard (target, err))
                {
                    safe->fail (err);
                    return;
                }
                safe->rebuildView();
                if (err.isEmpty())
                    safe->ok (name + " is in the recycle bin");
                else
                    safe->warn (err);
            });
    }

    void showRowMenu (int row)
    {
        const auto* it = itemAt (row);
        if (it == nullptr)
            return;
        list.selectRow (row);

        const bool haveProjectPatch = ! proc.projectPatch().empty();
        PopupMenu m;
        m.addSectionHeader (it->name);
        m.addItem (1, "Recall into the project");
        m.addItem (2, "New patch from this one");
        m.addSeparator();
        m.addItem (3, "Duplicate");
        m.addItem (4, "Rename...");
        m.addItem (5, "Replace with the project's patch...", haveProjectPatch);
        m.addSeparator();
        m.addItem (6, "Show in Explorer");
        m.addItem (7, "Delete...");
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&list),
                         [this] (int r)
                         {
                             switch (r)
                             {
                                 case 1: recall(); break;
                                 case 2: newFromSelected(); break;
                                 case 3: duplicateSelected(); break;
                                 case 4: nameBox.grabKeyboardFocus();
                                         nameBox.selectAll();
                                         break;
                                 case 5: replaceSelected(); break;
                                 case 6: if (const auto* s = selectedItem())
                                             s->file.revealToUser();
                                         break;
                                 case 7: deleteSelected(); break;
                                 default: break;
                             }
                         });
    }

    void recall()
    {
        if (const auto* it = selectedItem())
            recallFile (it->file, it->name);
    }

    // The size and the magic are checked before the bytes become the
    // project's patch, not after -- the same two checks fm1_bridge.py makes,
    // and cheap enough to make twice.
    bool adoptBytes (const std::vector<uint8_t>& bytes, const String& name)
    {
        const auto nfo = proc.bridge().snapshot().info;
        if (nfo.valid && (int) bytes.size() != nfo.bytes)
            return fail (name + " is " + String ((int) bytes.size())
                             + " bytes; this firmware wants " + String (nfo.bytes));
        if (nfo.valid && bytes[0] != (uint8_t) nfo.magic)
            return fail (name + " was written by patch format 0x"
                             + String::toHexString (bytes[0]).toUpperCase()
                             + "; this firmware is 0x"
                             + String::toHexString (nfo.magic).toUpperCase());

        proc.adoptPatch (bytes, name);
        // So the trail does not record the restore as a fresh resting state a
        // few seconds later, under the wrong name.
        proc.librarian().mark (bytes, name);
        shownMoments = -1;
        return true;
    }

    // --- the trail ------------------------------------------------------------

    const fm1::Librarian::Moment* momentAt (int row) const
    {
        // Newest at the top: the state you want back is almost always the one
        // you just left, and a list you have to scroll to the bottom of to
        // find "a minute ago" is a list that gets used once.
        const auto& ms = proc.librarian().moments();
        const int i = (int) ms.size() - 1 - row;
        return i >= 0 && i < (int) ms.size() ? &ms[(size_t) i] : nullptr;
    }

    void restoreMoment()
    {
        const auto* m = momentAt (trail.getSelectedRow());
        if (m == nullptr)
            return;
        // EVERYTHING IS COPIED OUT FIRST. adoptBytes marks the trail, which
        // can push -- and therefore reallocate -- the vector `m` points into.
        const auto bytes = m->patch;
        const auto name = m->name;
        const auto when = m->at;
        if (! adoptBytes (bytes, name))
            return;
        trail.updateContent();
        refresh();
        ok ("the project is back on \"" + name + "\" as it was "
            + ago (when) + " -- held, not sent");
    }

    void keepMoment()
    {
        const auto* m = momentAt (trail.getSelectedRow());
        if (m == nullptr)
            return;
        const auto bytes = m->patch;
        askForName ("Keep this state as a patch",
                    "It becomes a real .mdpatch in the library folder.",
                    proc.librarian().nextName (m->name),
                    [this, bytes] (const String& name)
                    {
                        if (proc.librarian().exists (name))
                        {
                            fail (name + " already exists -- pick another name");
                            return;
                        }
                        String err;
                        const auto f = proc.librarian().store (name, bytes, false, err);
                        if (f == File())
                        {
                            fail (err);
                            return;
                        }
                        rebuildView();
                        revealFile (f);
                        ok ("kept " + f.getFileName() + " -- the project's own patch and "
                            "the instrument are both untouched");
                    });
    }

    static String ago (Time t)
    {
        const auto secs = (int) ((Time::getCurrentTime() - t).inSeconds());
        if (secs < 10)
            return "just now";
        if (secs < 90)
            return String (secs) + " s ago";
        if (secs < 5400)
            return String ((secs + 30) / 60) + " min ago";
        return t.formatted ("%H:%M");
    }

    // The trail's own list. A separate model rather than a second branch in
    // this one: two things on a page that are both lists are not one list.
    struct TrailModel final : public ListBoxModel
    {
        explicit TrailModel (LibraryPage& o) : owner (o) {}

        int getNumRows() override
        {
            return (int) owner.proc.librarian().moments().size();
        }

        void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
        {
            const auto* m = owner.momentAt (row);
            if (m == nullptr)
                return;
            if (selected)
            {
                g.setColour (fm1::colour::accent.withAlpha (0.18f));
                g.fillRect (0, 0, w, h);
                g.setColour (fm1::colour::accent);
                g.fillRect (0, 0, 2, h);
            }

            auto r = Rectangle<int> (0, 0, w, h).reduced (8, 0);
            const bool newest = row == 0;

            g.setFont (monoFont (10.5f));
            g.setColour (newest ? fm1::colour::accent : fm1::colour::textDim);
            g.drawText (newest ? "now" : ago (m->at), r.removeFromLeft (62),
                        Justification::centredLeft, false);

            if (m->differs > 0)
            {
                g.setColour (fm1::colour::textDim);
                g.drawText (String (m->differs) + " B", r.removeFromRight (40),
                            Justification::centredRight, false);
            }

            g.setFont (fm1::sansFont (11.5f));
            g.setColour (newest ? fm1::colour::textPrimary : fm1::colour::textSecondary);
            g.drawText (m->name, r, Justification::centredLeft, true);
        }

        void listBoxItemDoubleClicked (int, const MouseEvent&) override
        {
            owner.restoreMoment();
        }

        void selectedRowsChanged (int) override { owner.refresh(); }

        String getTooltipForRow (int row) override
        {
            const auto* m = owner.momentAt (row);
            if (m == nullptr)
                return {};
            return m->name + "   " + m->at.formatted ("%H:%M:%S")
                 + (m->differs > 0 ? "\n" + String (m->differs)
                                         + " of its bytes are unlike the state before it"
                                   : String())
                 + "\nRestore puts it back into the project. It is not sent.";
        }

        LibraryPage& owner;
    };

    // --- the folder, and the small print --------------------------------------

    void showFolderMenu()
    {
        PopupMenu m;
        m.addSectionHeader (proc.librarian().folder().getFileName());
        m.addItem (1, "Show in Explorer");
        m.addItem (2, "Re-read this folder");
        m.addSeparator();
        m.addItem (3, "Point the library somewhere else...");
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&moreBtn),
                         [this] (int r)
                         {
                             if (r == 1)
                             {
                                 auto f = proc.librarian().folder();
                                 if (! f.isDirectory())
                                     f.createDirectory();
                                 f.revealToUser();
                             }
                             else if (r == 2)
                             {
                                 proc.librarian().refresh();
                                 rebuildView();
                                 ok ("re-read " + proc.librarian().folder().getFullPathName());
                             }
                             else if (r == 3)
                             {
                                 chooseFolder();
                             }
                         });
    }

    void chooseFolder()
    {
        chooser = std::make_unique<FileChooser> ("Patch library folder",
                                                 proc.librarian().folder());
        chooser->launchAsync (FileBrowserComponent::openMode
                                  | FileBrowserComponent::canSelectDirectories,
                              [this] (const FileChooser& fc)
                              {
                                  const auto f = fc.getResult();
                                  if (f.isDirectory())
                                  {
                                      proc.librarian().setFolder (f);
                                      comparedName = {};
                                      rebuildView();
                                  }
                              });
    }

    void askForName (const String& title, const String& message, const String& initial,
                     std::function<void (const String&)> then)
    {
        // One at a time: replacing a window that is currently modal would
        // delete it out from under the modal manager.
        if (prompt != nullptr && prompt->isCurrentlyModal())
            return;

        prompt = std::make_unique<AlertWindow> (title, message,
                                                MessageBoxIconType::NoIcon, this);
        prompt->addTextEditor ("name", initial, {});
        prompt->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        prompt->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        prompt->enterModalState (
            true,
            ModalCallbackFunction::create (
                [safe = Component::SafePointer<LibraryPage> (this), then] (int r)
                {
                    if (safe == nullptr || safe->prompt == nullptr)
                        return;
                    const auto typed = safe->prompt->getTextEditorContents ("name").trim();
                    safe->prompt->setVisible (false);
                    if (r == 1 && typed.isNotEmpty())
                        then (typed);
                }),
            false);
    }

    // --- the status line ------------------------------------------------------

    bool fail (const String& message)
    {
        status.setColour (Label::textColourId, Colour (0xffe05c5c));
        status.setText (message, dontSendNotification);
        return false;
    }

    void warn (const String& message)
    {
        status.setColour (Label::textColourId, fm1::colour::inFlight);
        status.setText (message, dontSendNotification);
    }

    void ok (const String& message)
    {
        status.setColour (Label::textColourId, Colour (0xff5fb87a));
        status.setText (message, dontSendNotification);
    }

    // --- hover, which is most of what makes a list feel alive ------------------

    void mouseMove (const MouseEvent&) override { updateHover(); }
    void mouseDrag (const MouseEvent&) override { updateHover(); }
    // Row to row counts as an exit from the row component, so this re-asks
    // rather than clearing: clearing would flicker the highlight off between
    // every pair of rows.
    void mouseExit (const MouseEvent&) override { updateHover(); }

    void updateHover()
    {
        const auto here = getMouseXYRelative();
        if (! list.getBounds().contains (here))
        {
            setHover (-1);
            return;
        }
        const auto p = list.getLocalPoint (this, here);
        setHover (list.getRowContainingPosition (p.x, p.y));
    }

    void setHover (int row)
    {
        if (row == hoverRow)
            return;
        hoverRow = row;
        list.repaint();
    }

    Fm1BridgeProcessor& proc;

    ListBox list;
    std::vector<int> visible;       // rows -> indices into Librarian::items()
    bool byName = false;
    int hoverRow = -1;

    TextButton newBtn, saveBtn, saveAsBtn;
    IconButton newCaret { IconButton::Icon::caret };
    TextEditor filterBox;
    TagBar tagBar;
    TextButton sortBtn, moreBtn;
    Label standing, countLabel;

    Label bigName, facts, nameLabel, tagsLabel, noteLabel;
    TextEditor nameBox, tagsBox, noteBox;
    TextButton recallBtn, dupBtn, replaceBtn, deleteBtn;

    Label trailTitle;
    TrailModel trailModel { *this };
    ListBox trail;
    TextButton restoreBtn, keepBtn;
    int shownMoments = -1;

    Label folderLabel, status;
    std::unique_ptr<FileChooser> chooser;
    std::unique_ptr<AlertWindow> prompt;

    File inspected;                 // what the three boxes currently describe
    String loadedTags, loadedNote;  // ... and what was in them when they loaded

    // What updateStanding() last compared, so it reads a file only when
    // something it depends on has actually moved.
    std::vector<uint8_t> comparedBytes;
    String comparedName;
    Standing stands = Standing::nothing;
    StringArray confirmed;          // files this session has already agreed to replace

    int headerBottom = 0, columnX = 0, trailTop = 0;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (LibraryPage)
};

// ===========================================================================
// Telemetry
// ===========================================================================

class Fm1BridgeEditor::TelemetryPage : public Component
{
public:
    explicit TelemetryPage (Fm1BridgeProcessor& p) : proc (p)
    {
        headline.setFont (monoFont (20.0f));
        headline.setColour (Label::textColourId, Colours::white);
        addAndMakeVisible (headline);

        onBtn.setButtonText ("Poll");
        onBtn.setToggleState (proc.bridge().telemetryEnabled(), dontSendNotification);
        onBtn.onClick = [this] { proc.bridge().setTelemetryEnabled (onBtn.getToggleState()); };
        addAndMakeVisible (onBtn);

        clearBtn.setButtonText ("Clear peaks");
        clearBtn.setTooltip ("Zero the max-holds AFTER reading them, starting a new window. "
                             "The same thing SHIFT+GLO does on the panel.");
        clearBtn.onClick = [this] { proc.bridge().requestTelemetryClear(); };
        addAndMakeVisible (clearBtn);

        interval.setRange (fm1::Fm1Bridge::kMinTelemetryIntervalMs, 5000, 50);
        interval.setValue (proc.bridge().telemetryIntervalMs(), dontSendNotification);
        interval.setTextValueSuffix (" ms");
        interval.setSliderStyle (Slider::LinearHorizontal);
        interval.setTextBoxStyle (Slider::TextBoxRight, false, 80, 20);
        interval.setTooltip ("How often to ask. A telemetry round trip runs between two "
                             "midi_service calls, so asking fast widens the very MIDI gap "
                             "being measured -- the frame reports its own cost as "
                             "\"this command\".");
        interval.onValueChange = [this]
        { proc.bridge().setTelemetryIntervalMs ((int) interval.getValue()); };
        addAndMakeVisible (interval);

        intervalLabel.setText ("Interval", dontSendNotification);
        addAndMakeVisible (intervalLabel);

        report.reset (makeConsole());
        addAndMakeVisible (report.get());
    }

    void refresh (const fm1::Fm1Bridge::Snapshot& s)
    {
        clearBtn.setEnabled (s.status == fm1::Fm1Bridge::Status::connected);

        if (! s.teleValid)
        {
            headline.setColour (Label::textColourId, Colours::grey);
            headline.setText ("  no telemetry yet", dontSendNotification);
            setTextKeepingScroll (*report, telemetryReport (s.tele));
            return;
        }

        const auto& t = s.tele;
        const uint32_t n = jmax (1u, t.get ("load_frames"));
        const uint32_t pn = t.get ("load_peak_frames") ? t.get ("load_peak_frames") : n;
        const uint32_t late = t.get ("late_blocks");
        const uint32_t gapBig = t.get ("gap_big");

        headline.setColour (Label::textColourId,
                            late ? Colours::orangered
                                 : (gapBig ? Colours::orange : Colours::lightgreen));
        headline.setText ("  load " + tenths (t.loadTenthsOfPercent (t.get ("load_ticks"), n), " %")
                              + "   peak " + tenths (t.loadTenthsOfPercent (t.get ("load_peak"), pn), " %")
                              + "   late " + String ((int) late)
                              + "   gaps>1ms " + String ((int) gapBig)
                              + "   MIDI gap " + msFromTicks (t, t.get ("midi_gap_peak")) + " ms",
                          dontSendNotification);

        setTextKeepingScroll (*report, telemetryReport (t));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        headline.setBounds (r.removeFromTop (28));
        r.removeFromTop (4);
        auto row = r.removeFromTop (26);
        onBtn.setBounds (row.removeFromLeft (70));
        row.removeFromLeft (6);
        clearBtn.setBounds (row.removeFromLeft (110));
        row.removeFromLeft (12);
        intervalLabel.setBounds (row.removeFromLeft (60));
        interval.setBounds (row.removeFromLeft (280));
        r.removeFromTop (6);
        report->setBounds (r);
    }

private:
    Fm1BridgeProcessor& proc;
    Label headline, intervalLabel;
    ToggleButton onBtn;
    TextButton clearBtn;
    Slider interval;
    std::unique_ptr<TextEditor> report;
};

// ===========================================================================
// Parameters
// ===========================================================================

class Fm1BridgeEditor::ParameterPage : public Component, private ListBoxModel
{
public:
    explicit ParameterPage (Fm1BridgeProcessor& p) : proc (p)
    {
        banner.setJustificationType (Justification::topLeft);
        banner.setColour (Label::backgroundColourId, Colour (0xff23303d));
        banner.setColour (Label::textColourId, Colours::white);
        addAndMakeVisible (banner);

        list.setModel (this);
        list.setRowHeight (20);
        list.setColour (ListBox::backgroundColourId, Colour (0xff17191c));
        addAndMakeVisible (list);

        counters.setFont (monoFont (12.0f));
        counters.setColour (Label::textColourId, Colours::lightgrey);
        addAndMakeVisible (counters);

        rescanBtn.setButtonText ("Re-read from device");
        rescanBtn.setTooltip ("A full DESCRIBE walk -- 494 records, about 3.6 ms of the "
                              "instrument's MIDI gap. The result is cached; if the set "
                              "changed, the plugin has to be reopened before the host "
                              "can see it.");
        rescanBtn.onClick = [this] { proc.rescanParameters(); };
        addAndMakeVisible (rescanBtn);

        filter.setTextToShowWhenEmpty ("filter by name or address", Colours::grey);
        filter.onTextChange = [this] { rebuild(); list.updateContent(); };
        addAndMakeVisible (filter);

        rebuild();
    }

    void refresh (const fm1::Fm1Bridge::Snapshot& s)
    {
        const int n = proc.publishedParameterCount();

        String msg;
        if (n == 0)
        {
            msg = "  No parameters are published.\n  " + proc.profileStatus();
        }
        else
        {
            msg = "  " + String (n) + " parameters, each addressed as (block, instance, "
                  "control) and published with an id derived from that triple -- never "
                  "from its position in the walk.\n"
                  "  Every one is DISCRETE: its step count is the device's own `max` + 1, "
                  "so a ten-way switch has ten steps and cannot be written to 0.37.";
            if (proc.needsReopenForNewParameters())
                msg = "  THE DEVICE REPORTS A DIFFERENT PARAMETER SET to the one this "
                      "instance published.\n  A host reads a plugin's parameter list once, "
                      "so this cannot change now: reopen the plugin (or reload the "
                      "project) and the new set will be used.\n" + msg;
            if (proc.profileCouldNotBeSaved())
                msg = "  The parameter set could not be cached to "
                      + proc.profileFile().getFullPathName() + "\n" + msg;
        }
        banner.setText (msg, dontSendNotification);

        counters.setText (
            "  host moves " + String (proc.hostWritesRequested())
                + "   ->  PARAM_SET sent " + String (s.paramWrites)
                + "   clamped " + String (s.paramClamps)
                + "   failed " + String (s.paramErrors)
                + "      ECHOES SUPPRESSED " + String (proc.echoesSuppressed())
                + "   pushes held (writing) " + String (proc.pushesSuppressedWhileWriting())
                + "   (stale) " + String (proc.pushesSuppressedAsStale())
                + "   |   walks " + String (s.describeWalks)
                + "   label refreshes " + String (s.describeRefreshes),
            dontSendNotification);

        if (proc.publishedParameterCount() != lastCount)
        {
            lastCount = proc.publishedParameterCount();
            rebuild();
            list.updateContent();
        }
        else
        {
            list.repaint();
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        banner.setBounds (r.removeFromTop (72));
        r.removeFromTop (6);
        auto row = r.removeFromTop (26);
        rescanBtn.setBounds (row.removeFromLeft (170));
        row.removeFromLeft (8);
        filter.setBounds (row.removeFromLeft (260));
        r.removeFromTop (6);
        counters.setBounds (r.removeFromBottom (22));
        r.removeFromBottom (4);
        list.setBounds (r);
    }

    int getNumRows() override { return rows.size(); }

    void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
    {
        if (row < 0 || row >= rows.size())
            return;
        const auto& params = proc.fm1Parameters();
        const int i = rows[row];
        if (i < 0 || i >= (int) params.size())
            return;
        auto* p = params[(size_t) i];
        if (selected)
            g.fillAll (Colour (0xff2d4a6b));

        const auto a = p->address();
        g.setFont (monoFont (12.0f));
        g.setColour (Colours::grey);
        g.drawText (String::formatted ("%2d/%2d/%2d  %s", a.block, a.instance, a.control,
                                       fm1::paramStringId (a).c_str()),
                    4, 0, 150, h, Justification::centredLeft);
        g.setColour (Colours::white);
        g.drawText (p->getName (40), 160, 0, 230, h, Justification::centredLeft);
        // WHAT IT READS AS, and beside it WHAT IS IN THE AUTOMATION LANE.
        // This is the diagnostic list: a value box elsewhere may say
        // "1.2 kHz", and the one place that has to answer "yes, and the host
        // holds 74" is here.
        const auto text = p->getText (p->getValue(), 24);
        g.setColour (Colour (0xff9fd0a0));
        g.drawText (text, 396, 0, 92, h, Justification::centredRight);
        g.setColour (Colours::grey);
        String tail;
        if (text != String (p->intValue()))
            tail = "= " + String (p->intValue()) + "   ";
        g.drawText (tail + String (p->getNumSteps()) + " steps   kind "
                        + String (p->kindByte())
                        + (p->isBoolean() ? "   switch" : ""),
                    496, 0, w - 500, h, Justification::centredLeft);
    }

private:
    void rebuild()
    {
        rows.clearQuick();
        const auto f = filter.getText().trim().toLowerCase();
        const auto& params = proc.fm1Parameters();
        for (int i = 0; i < (int) params.size(); ++i)
        {
            if (f.isEmpty())
            {
                rows.add (i);
                continue;
            }
            auto* p = params[(size_t) i];
            const auto a = p->address();
            const String addr = String (a.block) + "/" + String (a.instance) + "/"
                              + String (a.control);
            if (p->getName (64).toLowerCase().contains (f) || addr.contains (f))
                rows.add (i);
        }
    }

    Fm1BridgeProcessor& proc;
    Label banner, counters;
    ListBox list;
    TextButton rescanBtn;
    TextEditor filter;
    Array<int> rows;
    int lastCount = -1;
};

// ===========================================================================
// First run: there is nothing to show, and saying so beats an empty window
// ===========================================================================

class Fm1BridgeEditor::NoParametersPage : public Component
{
public:
    explicit NoParametersPage (Fm1BridgeProcessor& p) : proc (p)
    {
        headline.setFont (Font (FontOptions (20.0f, Font::bold)));
        headline.setJustificationType (Justification::centred);
        headline.setColour (Label::textColourId, Colours::white);
        headline.setText ("No controls yet", dontSendNotification);
        addAndMakeVisible (headline);

        body.setJustificationType (Justification::centredTop);
        body.setColour (Label::textColourId, Colour (0xffb8c2ca));
        addAndMakeVisible (body);

        rescan.setButtonText ("Read the parameters from the device");
        rescan.onClick = [this] { proc.rescanParameters(); };
        addAndMakeVisible (rescan);

        addAndMakeVisible (spinner);
        spinner.setJustificationType (Justification::centred);
        spinner.setColour (Label::textColourId, Colours::grey);
    }

    void refresh (const fm1::Fm1Bridge::Snapshot& s)
    {
        const bool connected = s.status == fm1::Fm1Bridge::Status::connected;
        rescan.setEnabled (connected);

        // THE WHOLE EXPLANATION, in the place the controls would have been.
        // A host asks a plugin for its parameter list exactly once, when the
        // plugin is created, so a set learned afterwards cannot be handed
        // over until the next time -- and a window that just sat there empty
        // would read as a broken plugin rather than a one-time cost.
        String t;
        t << "A host asks a plugin for its controls once, when it loads it.\n"
             "This plugin has to read them from the MD-One first, and it has "
             "never managed to.\n\n";
        if (! connected)
            t << "The instrument is not reachable right now -- " << s.detail << "\n\n"
              << "Connect it (or free its MIDI port) and this will happen on its own.";
        else if (s.descriptorsValid)
            t << "The parameters have now been read and cached to\n"
              << proc.profileFile().getFullPathName() << "\n\n"
              << "CLOSE AND REOPEN THIS PLUGIN (or reload the project) and all "
              << "494 controls will be here.";
        else
            t << "Reading them now...";
        body.setText (t, dontSendNotification);

        spinner.setText (connected && ! s.descriptorsValid ? "working" : "",
                         dontSendNotification);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (40);
        r.removeFromTop (jmax (0, r.getHeight() / 2 - 150));
        headline.setBounds (r.removeFromTop (34));
        r.removeFromTop (10);
        body.setBounds (r.removeFromTop (150));
        rescan.setBounds (r.removeFromTop (30).withSizeKeepingCentre (280, 30));
        r.removeFromTop (8);
        spinner.setBounds (r.removeFromTop (20));
    }

private:
    Fm1BridgeProcessor& proc;
    Label headline, body, spinner;
    TextButton rescan;
};

// ===========================================================================
// The connection strip -- §4, and permanent
// ===========================================================================

class Fm1BridgeEditor::ConnectionStrip final : public Component,
                                               public SettableTooltipClient
{
public:
    explicit ConnectionStrip (Fm1BridgeProcessor& p) : proc (p)
    {
        // THE PATCH NAME IS THE PROJECT'S, NOT THE DEVICE'S. The instrument
        // has no name for what it is holding; this is the name the project
        // will be saved under and the name the Librarian will store.
        name.setEditable (false, true, false);
        name.setColour (Label::textColourId, fm1::colour::textPrimary);
        name.setFont (fm1::sansFont (13.0f));
        name.setTooltip ("The project's patch name. Double-click to rename; the caret "
                         "lists the patch library.");
        name.onTextChange = [this] { proc.setProjectPatchName (name.getText().trim()); };
        addAndMakeVisible (name);

        caret.onClick = [this] { showLibraryMenu(); };
        caret.setTooltip ("Start a new patch, recall one from the library into the project, "
                          "or open the LIBRARY tab. Does NOT touch the instrument.");
        addAndMakeVisible (caret);

        follow.onChange = [this] (bool toDevice) { proc.setFollowDevice (toDevice); };
        follow.setTooltip ("FOLLOW DEVICE: the project's copy of the patch tracks the "
                           "instrument, so saving the project saves what you heard.\n"
                           "HOLD PROJECT: the project keeps its own patch and the "
                           "instrument is left alone -- the two are then telling "
                           "different stories, and the bar below says so.");
        addAndMakeVisible (follow);

        health.onClick = [this] { if (onTelemetry) onTelemetry(); };
        addAndMakeVisible (health);

        gear.onClick = [this] { if (onDrawer) onDrawer(); };
        addAndMakeVisible (gear);

        unplaced.onClick = [this] { if (onUnplaced) onUnplaced(); };
        unplaced.setGlyphColour (fm1::colour::inFlight);
        addChildComponent (unplaced);   // only when there is something to say
    }

    std::function<void()> onDrawer, onTelemetry, onUnplaced, onLibrary, onNewPatch;
    std::function<void (const File&)> onRecall;

    void refresh (const fm1::Fm1Bridge::Snapshot& s, int pending, int unplacedCount)
    {
        const bool held = proc.projectPatchIsHeld();

        const auto wasWord = word;
        const auto wasSecondary = secondary;
        const auto wasDetail = detail;
        const auto wasWordColour = wordColour;
        const auto wasSecondaryColour = secondaryColour;

        word = "OFFLINE";
        wordColour = fm1::colour::textDim;
        switch (s.status)
        {
            case fm1::Fm1Bridge::Status::connected:
                word = "LIVE";   wordColour = Colour (0xff5fb87a); break;
            case fm1::Fm1Bridge::Status::portBusy:
                // §4 names four words. A port that will not open and a port
                // that has not answered yet are both "the cable is occupied",
                // which is what BUSY says; the sentence beside it says which.
                word = "BUSY";   wordColour = Colour (0xffe0864a); break;
            case fm1::Fm1Bridge::Status::handshaking:
                word = "BUSY";   wordColour = fm1::colour::inFlight; break;
            case fm1::Fm1Bridge::Status::mismatch:
                word = "MISMATCH"; wordColour = Colour (0xffe05c5c); break;
            case fm1::Fm1Bridge::Status::searching:
            case fm1::Fm1Bridge::Status::stopped:
            default: break;
        }

        // §7's three states on the face, in priority order: the one that can
        // lose work first, the transient one next, the steady one last.
        if (held)
        {
            // ARMED IS NOT THE SAME STATE AS HELD, and the difference is
            // whether plugging the instrument in will change its sound. §4
            // puts anything that can lose work on the face, and "this set
            // will send itself the moment the cable goes in" is squarely
            // that -- a tick on page two saying it is not enough.
            secondary = proc.sendOnConnectEnabled() ? "held -- sends on connect"
                                                    : "held -- not sent";
            secondaryColour = fm1::colour::inFlight;
        }
        else if (pending > 0)
        {
            secondary = String (pending) + " pending";
            secondaryColour = fm1::colour::inFlight;
        }
        else
        {
            secondary = proc.followDevice() ? "following" : "holding";
            secondaryColour = fm1::colour::textSecondary;
        }

        detail = s.status == fm1::Fm1Bridge::Status::connected ? String() : s.detail;

        String tip = "MD-One " + fm1::statusText (s.status);
        if (s.info.valid)
            tip << "\n" << s.info.bytes << "-byte patch, " << s.info.voices << " x "
                << s.info.params << " + " << s.info.globals << " globals";
        tip << "\n" << proc.publishedParameterCount() << " published parameters"
            << (s.descriptorsValid ? " (device-told)" : " (from the cache)");

        // WHETHER THE NUMBERS ARE REAL, said out loud. "This knob reads
        // 0..127" looks the same whether the instrument is older than value
        // sets or whether this plugin could not read the ones it sent, and
        // those want different answers from whoever is looking.
        {
            const auto& d = proc.parameterDirectory();
            if (d.isAuthoritative() && d.size() > 0)
            {
                const int valued = d.valuedControlCount();
                tip << "\n" << valued << " of " << d.size()
                    << " read in real units";
                if (valued == 0)
                    tip << " -- this firmware sends no value sets, so every "
                           "control shows its raw step";
                if (d.unreadableValueRecords() > 0)
                    tip << "\n" << d.unreadableValueRecords()
                        << " value record(s) this plugin could not read; those "
                           "controls show raw steps rather than a guess";
            }
        }

        if (s.detail.isNotEmpty())
            tip << "\n" << s.detail;

        // WHAT THE LAST CONNECT DECIDED, including the times it decided to
        // leave the instrument alone. The log has it too, but the log is a
        // page away and this is the place a person already looks to ask
        // "what is going on with the instrument".
        if (const auto soc = proc.lastConnectSendReport(); soc.isNotEmpty())
            tip << "\nsend on connect: " << soc;

        setTooltip (tip);

        follow.setLeftSelected (proc.followDevice());

        if (! name.isBeingEdited())
        {
            const auto n = proc.projectPatchName();
            if (name.getText() != n)
                name.setText (n, dontSendNotification);
        }

        // THE SAME TWO COUNTERS THE TELEMETRY HEADLINE USES (§4). One dot
        // cannot say more than this, and §12.11 refuses to let it try.
        health.setDotColour (! s.teleValid
                                 ? fm1::colour::textDim
                                 : (s.tele.get ("late_blocks") ? Colour (0xffe05c5c)
                                    : s.tele.get ("gap_big")   ? fm1::colour::inFlight
                                                               : Colour (0xff5fb87a)));

        if (unplacedCount != shownUnplaced)
        {
            shownUnplaced = unplacedCount;
            unplaced.setBadge (unplacedCount);
            unplaced.setVisible (unplacedCount > 0);
            unplaced.setTooltip (String (unplacedCount) + " control(s) matched no layout "
                                 "rule and are in the OTHER tab. The firmware and the "
                                 "plugin's arrangement have drifted apart.");
            resized();
        }

        // §1: NOTHING MOVES ON SCREEN UNLESS THE INSTRUMENT MOVED. The
        // buttons and the label repaint themselves when their own state
        // changes; the only thing this has to notice is the text it paints
        // by hand, and eight repaints a second of a word that has not
        // changed is exactly the flicker in a musician's peripheral vision
        // that §12.11 refuses elsewhere.
        if (word != wasWord || secondary != wasSecondary || detail != wasDetail
            || wordColour != wasWordColour || secondaryColour != wasSecondaryColour)
            repaint();
    }

    void paint (Graphics& g) override
    {
        g.fillAll (fm1::colour::bgApp);
        g.setColour (fm1::colour::line);
        g.drawHorizontalLine (getHeight() - 1, 0.0f, (float) getWidth());

        g.setFont (fm1::sansFont (12.0f, true));
        g.setColour (fm1::colour::textSecondary);
        g.drawText ("MD-ONE", markArea, Justification::centredLeft, false);

        auto r = statusArea;
        auto dot = r.removeFromLeft (14);
        g.setColour (wordColour);
        g.fillEllipse (Rectangle<float> (7.0f, 7.0f).withCentre (dot.toFloat().getCentre()));

        g.setFont (fm1::captionFont());
        const int wordWidth = jmin (r.getWidth(),
                                    GlyphArrangement::getStringWidthInt (fm1::captionFont(), word) + 2);
        g.drawText (word, r.removeFromLeft (wordWidth), Justification::centredLeft, false);

        r.removeFromLeft (8);
        g.setColour (secondaryColour);
        g.drawText (secondary, r, Justification::centredLeft, false);

        if (detail.isNotEmpty())
        {
            g.setFont (fm1::monoFont (11.0f));
            g.setColour (fm1::colour::textDim);
            g.drawText (detail, detailArea, Justification::centredLeft, false);
        }
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 5);

        if (unplaced.isVisible())
        {
            unplaced.setBounds (r.removeFromRight (38));
            r.removeFromRight (4);
        }
        gear.setBounds (r.removeFromRight (24));
        r.removeFromRight (6);
        health.setBounds (r.removeFromRight (22));
        r.removeFromRight (14);
        follow.setBounds (r.removeFromRight (jlimit (170, 240, r.getWidth() / 3)));
        r.removeFromRight (16);

        markArea = r.removeFromLeft (62);
        statusArea = r.removeFromLeft (190);
        r.removeFromLeft (8);

        auto nameArea = r.removeFromLeft (jmin (220, jmax (0, r.getWidth())));
        caret.setBounds (nameArea.removeFromRight (18));
        name.setBounds (nameArea);
        r.removeFromLeft (10);
        detailArea = r;
    }

private:
    void showLibraryMenu()
    {
        proc.librarian().refresh();
        auto items = proc.librarian().items();
        // Newest first: a "recent list" ordered by the filesystem's idea of
        // alphabetical is not a recent list.
        std::sort (items.begin(), items.end(),
                   [] (const fm1::Librarian::Item& a, const fm1::Librarian::Item& b)
                   { return a.modified > b.modified; });

        PopupMenu m;
        // THE PATCH NAME IS WHERE THE OWNER LOOKED FOR "NEW" AND DID NOT FIND
        // IT, which is reasonable -- this caret is the one place on the face
        // that is about the patch's identity. It is the LIBRARY page's own
        // gesture called from here, not a second copy of it.
        m.addSectionHeader ("This patch");
        m.addItem (200, "New patch from the sound that is playing",
                   ! proc.projectPatch().empty());
        m.addSeparator();
        m.addSectionHeader ("Recall into the project");
        if (items.isEmpty())
        {
            m.addItem (1, "the patch library is empty", false, false);
        }
        else
        {
            int id = 2;
            for (const auto& it : items)
            {
                if (id > 15)
                    break;
                m.addItem (id++, it.name + "   " + it.modified.formatted ("%Y-%m-%d %H:%M"));
            }
        }
        m.addSeparator();
        m.addItem (100, "Open the LIBRARY tab...");

        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&caret),
                         [this, items] (int result)
                         {
                             if (result == 200)
                             {
                                 if (onNewPatch)
                                     onNewPatch();
                                 return;
                             }
                             if (result == 100)
                             {
                                 if (onLibrary)
                                     onLibrary();
                                 return;
                             }
                             const int idx = result - 2;
                             if (idx >= 0 && idx < items.size() && onRecall != nullptr)
                                 onRecall (items.getReference (idx).file);
                         });
    }

    Fm1BridgeProcessor& proc;

    Label name;
    IconButton caret { IconButton::Icon::caret };
    SegmentedSwitch follow { "follow device", "hold project",
                             fm1::colour::accent, fm1::colour::inFlight };
    HealthDot health;
    // The Librarian used to be listed here. It is a tab now.
    IconButton gear { IconButton::Icon::gear, "Device, Telemetry and the whole "
                                              "parameter list." };
    IconButton unplaced { IconButton::Icon::warning };

    String word { "OFFLINE" }, secondary, detail;
    Colour wordColour { fm1::colour::textDim }, secondaryColour { fm1::colour::textSecondary };
    Rectangle<int> markArea, statusArea, detailArea;
    int shownUnplaced = -1;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ConnectionStrip)
};

// ===========================================================================
// The held-patch bar -- §4, and the one thing allowed to push the page down
// ===========================================================================

class Fm1BridgeEditor::HeldPatchBar final : public Component
{
public:
    explicit HeldPatchBar (Fm1BridgeProcessor& p) : proc (p)
    {
        sendBtn.setButtonText ("Send");
        sendBtn.setTooltip ("LOAD: write the project's patch into the instrument's RAM and "
                            "apply it. This changes what the instrument sounds like "
                            "immediately. It does NOT write flash.");
        sendBtn.onClick = [this] { confirmSend(); };
        addAndMakeVisible (sendBtn);

        followBtn.setButtonText ("Follow device");
        followBtn.setTooltip ("Throw the project's held patch away and track the "
                              "instrument from here on.");
        followBtn.onClick = [this] { proc.setFollowDevice (true); };
        addAndMakeVisible (followBtn);
    }

    void refresh (const fm1::Fm1Bridge::Snapshot& s)
    {
        sendBtn.setEnabled (s.status == fm1::Fm1Bridge::Status::connected
                            && ! proc.projectPatch().empty());
        auto t = "\"" + proc.projectPatchName() + "\" is HELD and has not been sent. "
               + String ((int) proc.projectPatch().size()) + " bytes.";

        // AND WHY IT DID NOT GO, when the instrument turned it away.
        //
        // Held is a mode, not a fault -- this bar says so every time the
        // project keeps its own patch. But if somebody presses Send and the
        // instrument refuses the patch for its size or its format, the bar
        // used to go on saying exactly the same sentence, and the refusal
        // existed only in a log with no reason to be open. The symptom was a
        // button that appeared to do nothing, which is a far worse thing to
        // chase than "this patch came from another firmware".
        if (s.loadRefusal.isNotEmpty())
            t += "  The instrument refused it -- " + s.loadRefusal;

        if (t != text)
        {
            text = t;
            repaint();
        }
    }

    void paint (Graphics& g) override
    {
        // §6's idiom: a wash and a 2 px saturated top edge. No cage.
        g.fillAll (fm1::colour::bgPage.overlaidWith (fm1::colour::inFlight.withAlpha (0.12f)));
        g.setColour (fm1::colour::inFlight);
        g.fillRect (0, 0, getWidth(), 2);

        auto r = getLocalBounds().reduced (10, 0).withTrimmedRight (240);
        auto tri = r.removeFromLeft (20);
        const auto c = tri.toFloat().getCentre();
        Path p;
        p.addTriangle (c.x, c.y - 6.0f, c.x + 6.7f, c.y + 5.0f, c.x - 6.7f, c.y + 5.0f);
        g.setColour (fm1::colour::inFlight);
        g.strokePath (p, PathStrokeType (1.4f));
        g.fillRect (c.x - 0.7f, c.y - 2.0f, 1.4f, 4.0f);
        g.fillRect (c.x - 0.7f, c.y + 3.4f, 1.4f, 1.4f);

        r.removeFromLeft (8);
        g.setFont (fm1::sansFont (13.0f));
        g.setColour (fm1::colour::textPrimary);
        g.drawText (text, r, Justification::centredLeft, true);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 8);
        followBtn.setBounds (r.removeFromRight (110));
        r.removeFromRight (6);
        sendBtn.setBounds (r.removeFromRight (80));
    }

private:
    void confirmSend()
    {
        // The bar is about VISIBILITY, not about removing the guard: one
        // button away is the point, but a LOAD still rewrites every parameter
        // on an instrument the owner may be playing.
        AlertWindow::showAsync (
            MessageBoxOptions()
                .withIconType (MessageBoxIconType::WarningIcon)
                .withTitle ("Send the project's patch?")
                .withMessage ("Every parameter on the instrument will be overwritten with the "
                              "project's patch and applied straight away.\n\n"
                              "This writes RAM only -- nothing is written to flash, so the "
                              "instrument's saved patch is untouched until you press SAVE.")
                .withButton ("Send")
                .withButton ("Cancel"),
            [this] (int result) { if (result == 1) proc.sendProjectPatchToDevice(); });
    }

    Fm1BridgeProcessor& proc;
    TextButton sendBtn, followBtn;
    String text;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (HeldPatchBar)
};

// ===========================================================================
// The drawer -- §3: plugin utilities are not instrument pages
// ===========================================================================

class Fm1BridgeEditor::Drawer final : public Component
{
public:
    Drawer()
    {
        title.setText ("UTILITIES", dontSendNotification);
        title.setFont (fm1::captionFont());
        title.setColour (Label::textColourId, fm1::colour::textSecondary);
        addAndMakeVisible (title);

        closeBtn.onClick = [this] { if (onClose) onClose(); };
        closeBtn.setTooltip ("Close the drawer.");
        addAndMakeVisible (closeBtn);

        pages.setOutline (0);
        addAndMakeVisible (pages);
    }

    juce::TabbedComponent pages { TabbedButtonBar::TabsAtTop };
    std::function<void()> onClose;

    void paint (Graphics& g) override
    {
        g.fillAll (fm1::colour::bgPage);
        g.setColour (fm1::colour::line);
        g.drawVerticalLine (0, 0.0f, (float) getHeight());
    }

    void resized() override
    {
        auto r = getLocalBounds().withTrimmedLeft (1);
        auto head = r.removeFromTop (24);
        closeBtn.setBounds (head.removeFromRight (24).reduced (3));
        title.setBounds (head.withTrimmedLeft (8));
        pages.setBounds (r);
    }

private:
    Label title;
    IconButton closeBtn { IconButton::Icon::close };

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (Drawer)
};

// ===========================================================================
// Per-parameter provenance -- §7, and it only ever reads
// ===========================================================================

class Fm1BridgeEditor::ProvenanceOverlay final : public Component
{
public:
    ProvenanceOverlay (Fm1BridgeProcessor& p, Component& pageHost)
        : proc (p), host (pageHost)
    {
        // CLICK-THROUGH, BOTH WAYS. A sheet over 494 controls that ate one
        // mouse event would be a worse bug than the thing it is drawing.
        setInterceptsMouseClicks (false, false);
    }

    static constexpr int kFlashMs = 600;

    void update (int pending, bool offline)
    {
        const uint32_t now = Time::getMillisecondCounter();
        const uint32_t last = proc.lastDeviceMoveMs();
        const bool anyFlash = last != 0 && (uint32_t) (now - last) < (uint32_t) kFlashMs;

        // THE O(1) EARLY OUT, and the reason this costs nothing in the common
        // case: no control can be flashing unless the newest stamp is live,
        // and none can be in flight unless the pending count is non-zero. So
        // the walk over the visible page happens only when there is something
        // to find.
        marks.clear();
        if (anyFlash || pending > 0)
            collect (host, getLocalBounds(), now);

        if (offline != desaturated)
        {
            desaturated = offline;
            previous = marks;
            repaint();
            return;
        }

        if (marks.size() == previous.size())
        {
            bool same = true;
            for (size_t i = 0; i < marks.size() && same; ++i)
                same = marks[i].area == previous[i].area
                    && marks[i].vis == previous[i].vis
                    && marks[i].inFlight == previous[i].inFlight
                    && std::abs (marks[i].flash - previous[i].flash) < 0.03f;
            if (same)
                return;
        }

        // Only the rectangles that changed. A full repaint of this sheet is a
        // full repaint of the page under it, because the sheet is transparent
        // -- and at 30 Hz that would be the most expensive thing the plugin
        // does, in service of two dots.
        for (const auto& m : previous)
            repaint (m.vis.expanded (2));
        for (const auto& m : marks)
            repaint (m.vis.expanded (2));
        previous = marks;
    }

    void paint (Graphics& g) override
    {
        // §7: OFFLINE desaturates, it does not grey out and it does not
        // disable. A neutral wash pulls every hue toward grey while leaving
        // the brightness roughly where it was, which is what desaturation
        // looks like; dimming would read as "disabled", and telling a user
        // their automation pass is lost would be false.
        if (desaturated)
        {
            g.setColour (Colour (0xff6b7279).withAlpha (0.20f));
            g.fillRect (getLocalBounds());
        }

        for (const auto& m : marks)
        {
            Graphics::ScopedSaveState ss (g);
            g.reduceClipRegion (m.vis);

            if (m.flash > 0.0f)
            {
                // Cool white, §6's device accent, decaying over 600 ms. It
                // moves because something happened, at the moment it
                // happened. There is no other animation in this plugin.
                g.setColour (fm1::colour::deviceAccent.withAlpha (0.10f + 0.60f * m.flash));
                g.drawRoundedRectangle (m.area.toFloat().reduced (1.0f), 3.0f, 1.5f);
            }

            if (m.inFlight)
            {
                g.setColour (fm1::colour::inFlight);
                g.fillEllipse ((float) m.area.getRight() - 6.0f,
                               (float) m.area.getBottom() - 6.0f, 3.5f, 3.5f);
            }
        }
    }

private:
    struct Mark
    {
        Rectangle<int> area;    // the control, for the drawing
        Rectangle<int> vis;     // ... clipped by every viewport above it
        float flash = 0.0f;
        bool inFlight = false;
    };

    // Carries the clip DOWN the tree rather than testing at the bottom,
    // because a control scrolled out of a viewport still has perfectly valid
    // coordinates -- they are just somewhere nobody can see.
    void collect (Component& c, Rectangle<int> clip, uint32_t now)
    {
        for (auto* child : c.getChildren())
        {
            if (! child->isVisible())
                continue;

            const auto area = getLocalArea (child, child->getLocalBounds());
            const auto vis = area.getIntersection (clip);
            if (vis.isEmpty())
                continue;

            if (auto* ps = dynamic_cast<fm1::ParamSlider*> (child))
            {
                // getParameterIndex() is the index the processor added this
                // parameter at, which is the index into every one of its
                // arrays. No second map to keep in step.
                const int i = ps->parameter().getParameterIndex();
                if (i >= 0)
                {
                    const uint32_t at = proc.deviceMovedAt (i);
                    const uint32_t age = now - at;
                    const float flash = (at != 0 && age < (uint32_t) kFlashMs)
                                          ? 1.0f - (float) age / (float) kFlashMs
                                          : 0.0f;
                    const bool inFlight = proc.parameterInFlight (i);
                    if (flash > 0.0f || inFlight)
                        marks.push_back ({ area, vis, flash, inFlight });
                }
                continue;       // a slider's only children are its value box
            }

            collect (*child, vis, now);
        }
    }

    Fm1BridgeProcessor& proc;
    Component& host;
    std::vector<Mark> marks, previous;
    bool desaturated = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (ProvenanceOverlay)
};

// ===========================================================================

Fm1BridgeEditor::Fm1BridgeEditor (Fm1BridgeProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&fm1::Fm1LookAndFeel::shared());

    strip = std::make_unique<ConnectionStrip> (proc);
    strip->onDrawer = [this] { toggleDrawer(); };
    strip->onTelemetry = [this] { openDrawer (kTelemetryPage); };
    strip->onUnplaced = [this] { showUnplaced(); };
    strip->onLibrary = [this] { showLibrary(); };
    // One implementation, two doors. The page is shown as well as told,
    // because a gesture whose only feedback is a line on a tab you are not
    // looking at is a gesture that reads as having done nothing.
    strip->onNewPatch = [this]
    {
        if (libraryPage == nullptr)
            return;
        libraryPage->newFromCurrent();
        showLibrary();
    };
    strip->onRecall = [this] (const File& f) { recallFromLibrary (f); };
    addAndMakeVisible (*strip);

    heldBar = std::make_unique<HeldPatchBar> (proc);
    addChildComponent (*heldBar);       // §4: the one thing that may push the page down

    // THE DRAWER IS ADDED BEFORE THE PAGES ON PURPOSE. Child order is paint
    // order AND hit-test order, and a closed drawer that sits last leaves the
    // instrument's own tab bar buried under a utility nobody opened -- which
    // is the exact inversion of §3. It is brought to the front when it is
    // shown, which is the only time it has anything to be in front of.
    drawer = std::make_unique<Drawer>();
    drawer->onClose = [this] { closeDrawer(); };
    addChildComponent (*drawer);

    addAndMakeVisible (tabs);
    tabs.setOutline (0);
    buildSynthTabs();

    const auto bg = Colour (0xff1e2126);

    // THE LIBRARIAN IS A TAB. Added after the instrument's own pages, and
    // after them rather than among them because the tab bar then still reads
    // left to right as "the instrument, then the library" -- but on the bar,
    // where the owner put it, and not behind the gear. Whatever the layout's
    // tab list turns out to be, this goes on the end of it.
    libraryPage = new LibraryPage (proc);
    tabs.addTab ("LIBRARY", bg, libraryPage, true);

    // AND THE BANK AFTER IT, for the reason the library sits where it does:
    // the bar reads left to right as "the instrument, then the patches, then
    // the order they answer to". A bank slot names a patch in the library, so
    // the two belong adjacent -- but arranging is not browsing, and the
    // library's toolbar is already full.
    bankPage = new fm1::BankPage (proc);
    tabs.addTab ("BANK", bg, bankPage, true);

    // Above the pages, and the drawer goes above it the moment it opens.
    overlay = std::make_unique<ProvenanceOverlay> (proc, tabs);
    addAndMakeVisible (*overlay);

    devicePage = new DevicePage (proc);
    telemetryPage = new TelemetryPage (proc);
    parameterPage = new ParameterPage (proc);

    // Three pages now, in the order DrawerPage names.
    drawer->pages.addTab ("Device", bg, devicePage, true);
    drawer->pages.addTab ("Telemetry", bg, telemetryPage, true);
    drawer->pages.addTab ("All", bg, parameterPage, true);

    proc.bridge().addChangeListener (this);
    timerRate = 8;
    startTimerHz (timerRate);
    refresh();

    setResizable (true, true);
    // §4: 1180 is the width below which a matrix row would have to reflow,
    // and a row that reflows is a row you cannot scan down.
    setResizeLimits (1180, 720, 2800, 1800);
    setSize (1440, 900);
}

void Fm1BridgeEditor::buildSynthTabs()
{
    // Built from the directory the PUBLISHED parameters came from, never the
    // live one: a widget for a parameter the host does not know about would
    // be a knob that moves nothing it can record.
    builtForParameterCount = proc.publishedParameterCount();
    synthPages.clear();
    modPages.clear();

    const auto bg = Colour (0xff1e2126);

    if (proc.publishedParameterCount() == 0)
    {
        tabs.addTab ("MD-One", bg, new NoParametersPage (proc), true);
        return;
    }

    layout.build (proc.parameterDirectory());

    auto lookup = [this] (const fm1::Address& a) { return proc.parameterForAddress (a); };

    for (const auto& t : layout.tabs())
    {
        // WHICH PAGE CLASS A TAB WANTS.
        //
        // This asked `t.isMatrix`, and that read correctly for exactly as
        // long as the matrix and the modulators shared one tab: MOD carried
        // the table, so MOD was the tab the flag pointed at. MATRIX is its
        // own tab again, and the flag now points at one of the two
        // modulation tabs and hands the other a wall of knobs -- which for
        // MOD means losing the chip strip, the sub-tabs, the inline editor
        // and every drawn shape, and getting four LFO knob grids instead.
        //
        // So the question the construction site is actually asking is not
        // "is there a table on this tab" -- ModPage works that out for
        // itself from its own Tab, and draws the table only when the rows
        // are there. It is "is this tab about modulation", and the Layout
        // has already answered that: a tab wears its first group's section,
        // and Section::mod and Section::matrix belong to the LFO/EN blocks
        // and the MD block and to nothing else in kRules.
        //
        // `isMatrix` stays in the condition in front of them because it is
        // the Layout's explicit "this one wants a table", discovered from
        // the block's shape rather than from a hue, and a matrix that ever
        // arrives wearing a different section should still get the page
        // that can draw one.
        const bool modulation = t.isMatrix
                             || t.section == fm1::Section::mod
                             || t.section == fm1::Section::matrix;

        if (modulation)
        {
            auto* page = new fm1::ModPage (t, proc.parameterDirectory(), lookup);
            modPages.push_back (page);
            tabs.addTab (String (t.name), bg, page, true);
        }
        else
        {
            auto* page = new fm1::SynthPage (t, proc.parameterDirectory(), lookup);
            synthPages.push_back (page);
            tabs.addTab (String (t.name), bg, page, true);
        }
    }

    // THE RAIL, built last because it is not a tab and does not care which
    // ones exist. A click asks the shell to go and edit that modulator; the
    // rail itself has no idea the tab bar is there.
    rail = std::make_unique<fm1::ModRail> (proc.parameterDirectory(), lookup);
    rail->onPick = [this] (const String& m) { openModulatorTab (m); };
    addAndMakeVisible (rail.get());
}

// THE ONE PLACE THAT KNOWS BOTH HALVES. The rail names a modulator, the MOD
// page knows how to open one, and neither needs to know about the other.
//
// Which tab is MOD is asked of the pages rather than of a string: a ModPage
// that has no table is the modulator half (ModPage::hasTable is the same
// branch internally), so a rename of the tab does not break this.
void Fm1BridgeEditor::openModulatorTab (const String& modulator)
{
    for (int i = 0; i < tabs.getNumTabs(); ++i)
    {
        auto* page = dynamic_cast<fm1::ModPage*> (tabs.getTabContentComponent (i));
        if (page == nullptr || ! page->editsModulators())
            continue;
        tabs.setCurrentTabIndex (i);
        page->openModulator (modulator);
        rail->setActive (modulator);
        return;
    }
}

Fm1BridgeEditor::~Fm1BridgeEditor()
{
    proc.bridge().removeChangeListener (this);
}

void Fm1BridgeEditor::paint (Graphics& g)
{
    g.fillAll (fm1::colour::bgApp);
}

void Fm1BridgeEditor::resized()
{
    // JUCE lays a component out as soon as it has a size, and setResizable
    // does that from inside the constructor -- before the drawer exists.
    if (strip == nullptr || heldBar == nullptr || overlay == nullptr || drawer == nullptr)
        return;

    auto r = getLocalBounds();
    strip->setBounds (r.removeFromTop (34));

    // §4: the held bar is the ONE thing allowed to push the page down, and it
    // is allowed to because the state it names is the state in which the
    // plugin and the instrument are telling two different stories.
    if (heldBar->isVisible())
        heldBar->setBounds (r.removeFromTop (40));

    // THE RAIL TAKES ITS HEIGHT FROM ITS OWN CONTENT, and takes it from the
    // BOTTOM so the tab bar stays welded to the page it labels.
    if (rail != nullptr && ! rail->isEmpty())
        rail->setBounds (r.removeFromBottom (rail->heightFor (r.getWidth())));

    tabs.setBounds (r);
    overlay->setBounds (r);

    // The drawer slides over the pages rather than squeezing them: a utility
    // must not reflow the instrument underneath it.
    drawer->setBounds (r.removeFromRight (jlimit (380, 680, r.getWidth() * 45 / 100)));
}

void Fm1BridgeEditor::openDrawer (int page)
{
    if (page >= 0 && page < drawer->pages.getNumTabs())
        drawer->pages.setCurrentTabIndex (page);
    if (! drawer->isVisible())
    {
        drawer->setVisible (true);
        resized();
    }
    drawer->toFront (false);
    refresh();
}

void Fm1BridgeEditor::closeDrawer() { drawer->setVisible (false); }

void Fm1BridgeEditor::toggleDrawer()
{
    if (drawer->isVisible())
        closeDrawer();
    else
        openDrawer (-1);
}

void Fm1BridgeEditor::showUnplaced()
{
    // OTHER is a real tab in the layout (Fm1Layout.cpp) and must never be
    // hidden: it is the safety net for a firmware that grew a control.
    for (int i = 0; i < tabs.getNumTabs(); ++i)
        if (tabs.getTabNames()[i].equalsIgnoreCase ("OTHER"))
        {
            tabs.setCurrentTabIndex (i);
            return;
        }
    openDrawer (kAllParametersPage);    // no such tab: the whole list is the fallback
}

// Found by its component, not by a remembered index: the synth tab list is
// built from the device's own layout and is not this file's to predict.
void Fm1BridgeEditor::showLibrary()
{
    for (int i = 0; i < tabs.getNumTabs(); ++i)
        if (tabs.getTabContentComponent (i) == static_cast<Component*> (libraryPage))
        {
            tabs.setCurrentTabIndex (i);
            return;
        }
}

void Fm1BridgeEditor::recallFromLibrary (const File& f)
{
    if (libraryPage == nullptr)
        return;
    // The Librarian owns the size and magic checks; a failure has to be
    // visible, so a refusal opens the page that just wrote the reason.
    if (! libraryPage->recallFile (f, f.getFileNameWithoutExtension()))
        showLibrary();
}

void Fm1BridgeEditor::changeListenerCallback (ChangeBroadcaster*) { refresh(); }

void Fm1BridgeEditor::timerCallback()
{
    refresh();
    // The bank page is cheap to tick and repaints only when the live slot or
    // the fill count actually moved -- see BankPage::refresh.
    if (bankPage != nullptr)
        bankPage->refresh();
}

// The walk itself lives in Fm1LookAndFeel.cpp, which already includes
// Fm1Controls.h for exactly this reason -- drawRotarySlider has to know what
// a ParamControl is. Pulling that header in here to repeat the knowledge
// would be a second place that cares.
void Fm1BridgeEditor::repaintModulatedControls() { fm1::repaintModulated (*this); }

void Fm1BridgeEditor::refresh()
{
    const auto s = proc.bridge().snapshot();
    const bool connected = s.status == fm1::Fm1Bridge::Status::connected;

    // ONE SCAN, SHARED. Both the strip's "n pending" and the overlay's
    // decision about whether to walk the page want the same number.
    const int pending = proc.pendingParameterCount();

    // WHERE THE MODULATORS ARE, handed to the index so every arc can draw
    // its dot.
    //
    // PUSHED ON THE REFRESH TICK, not fetched per control: one copy of
    // eleven floats against a lookup per modulated knob per frame, and --
    // the part that actually matters -- every dot in the window then comes
    // from the SAME frame. Two knobs driven by LFO2 showing it in two
    // different places would be worse than not animating at all.
    //
    // Only the controls something reaches are repainted. An unmodulated
    // knob has no dot to move, and repainting all ~494 to animate a
    // handful is how a window starts dropping the hand turning it.
    if (auto* index = fm1::ModulationIndex::forComponent (*this))
    {
        const bool was = index->hasLive();
        index->setLiveSources (s.tele);
        // `was` as well as the new state, so the frame where telemetry
        // STOPS also repaints -- otherwise the dots freeze mid-swing and
        // sit there looking like live values for ever.
        if (index->hasLive() || was)
            repaintModulatedControls();
    }

    strip->refresh (s, pending, layout.unplacedCount());

    const bool held = proc.projectPatchIsHeld();
    if (held != heldBar->isVisible())
    {
        heldBar->setVisible (held);
        resized();
    }
    if (held)
        heldBar->refresh (s);

    // THE DRAWER'S PAGES ARE REFRESHED ONLY WHEN THEY CAN BE SEEN. Two of
    // them rebuild multi-kilobyte console text; doing that eight times a
    // second behind a closed drawer bought nothing, and the health dot on the
    // strip is now what the Telemetry page was being kept warm for.
    if (devicePage != nullptr && drawer->isVisible())
    {
        devicePage->refresh (s);
        telemetryPage->refresh (s);
        parameterPage->refresh (s);
    }

    // THE TRAIL IS KEPT WHETHER THE LIBRARY IS LOOKED AT OR NOT, and that is
    // the whole point of it: the sculpting happens on VOICE and MOD, and a
    // record of where the sound came to rest is worthless if it only exists
    // while you are standing on the page that shows it. See Fm1Librarian.h.
    //
    // Costs one 687-byte copy and one compare per tick. It touches no disk,
    // no device and no parameter -- it is a reading of the patch the project
    // already holds.
    proc.librarian().observe (proc.projectPatch(), proc.projectPatchName());

    // The page itself is a tab now, so what gates it is whether it is the tab
    // you are looking at. It reads no device state -- this only keeps the
    // buttons' enablement, the saved/unsaved word and the folder line honest.
    if (libraryPage != nullptr && libraryPage->isShowing())
        libraryPage->refresh();

    // §7: the flash decays over 600 ms, so while one is live the window has
    // to be looked at more often than eight times a second -- and at no other
    // time. The rate is re-armed only when it actually changes.
    const uint32_t lastMove = proc.lastDeviceMoveMs();
    const bool flashLive =
        lastMove != 0
        && (uint32_t) (Time::getMillisecondCounter() - lastMove)
               < (uint32_t) ProvenanceOverlay::kFlashMs;
    const int wantRate = flashLive ? 30 : 8;
    if (wantRate != timerRate)
    {
        timerRate = wantRate;
        startTimerHz (timerRate);
    }

    overlay->update (pending, ! connected);

    // A first run that has just learned its parameters still cannot show them
    // -- the host has the old, empty list -- so the page that explains that
    // is the one that gets updated.
    if (proc.publishedParameterCount() == 0)
    {
        if (auto* np = dynamic_cast<NoParametersPage*> (tabs.getTabContentComponent (0)))
            np->refresh (s);
        return;
    }

    // An FX label follows the channel's loaded TYPE. The parameter's own name
    // is already updated by the processor; the captions just have to notice.
    for (auto* p : synthPages)
        p->refreshCaptions();
    for (auto* p : modPages)
        p->refreshCaptions();

    // The rail on the same tick and for the same reason: a row count moves
    // when the matrix does, and a shape moves when the panel does.
    if (rail != nullptr)
        rail->refresh();

    // A LABEL SET moving is more than a caption: a drop-down's items are
    // filled when it is built, so the matrix's target list has to be rebuilt
    // rather than relabelled. Only on a real change -- the generation counter
    // is bumped by the processor when a merge found a name that actually
    // moved, not on every refresh.
    const int gen = proc.descriptorGeneration();
    if (gen != seenDescriptorGeneration)
    {
        seenDescriptorGeneration = gen;
        const auto live = proc.bridge().directory();
        if (live.isAuthoritative() && live.size() == proc.publishedParameterCount())
        {
            for (auto* p : synthPages)
                p->rebuild (live);
            for (auto* p : modPages)
                p->rebuild (live);
            // Same contract: the rail holds references into the directory's
            // entries, so a re-walk tears it down and rebuilds it too.
            if (rail != nullptr)
            {
                rail->rebuild (live);
                resized();          // its height follows its chip count
            }
        }
    }
}
