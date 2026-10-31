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

        dumpBtn.onClick  = [this] { proc.bridge().requestDump(); };
        sendBtn.onClick  = [this] { confirmSend(); };
        saveBtn.onClick  = [this] { confirmSave(); };
        subBtn.onClick   = [this] { proc.bridge().setSubscribed (subBtn.getToggleState()); };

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
    ToggleButton subBtn;
    std::unique_ptr<TextEditor> changes, log;
};

// ===========================================================================
// Librarian -- a TAB, not a drawer page
//
// §3 put this in the drawer with Device, Telemetry and All on the argument
// that they are plugin utilities rather than instrument pages. That argument
// holds for the other three and does not hold for this one, and the first
// real session said so: a patch library is not a setting you visit when
// something is wrong, it is the place a twenty-minute drone goes when it is
// finished and the place you come back to six months later looking for it.
// Device, Telemetry and All stay where §3 put them.
//
// WHAT MAKES A PATCH FINDABLE SIX MONTHS LATER is the whole content of this
// page, and it is four things:
//
//   tags     the vocabulary you invent for yourself. Stored in a sidecar --
//            see Fm1Librarian.h; never inside the .mdpatch, which stays the
//            bytes fm1_bridge.py dumped.
//   a note   the one sentence you cannot predict and will not re-derive.
//   a filter one box over name, tags and note at once. Without it the tags
//            are decoration; with it they are the index.
//   an order newest, for the thing you just made, or A-Z for browsing.
//
// And a rename, because the name IS the identity here -- the filename is the
// patch's name, so renaming it in a file manager and losing its sidecar is
// exactly the trap this page exists to close.
//
// WHAT IS NOT HERE, on purpose: no audition. Hearing a patch means writing it
// into the instrument's RAM, which rewrites every parameter on an instrument
// the owner may be playing; selecting a row must never do that, so a row is
// selected, recalled into the project, and sent only from a button that says
// so. No delete either -- "Show" opens the folder, and Explorer's delete has
// an undo this would not.
// ===========================================================================

class Fm1BridgeEditor::LibraryPage : public Component, private ListBoxModel
{
public:
    explicit LibraryPage (Fm1BridgeProcessor& p) : proc (p)
    {
        list.setModel (this);
        list.setRowHeight (30);
        list.setColour (ListBox::backgroundColourId, Colour (0xff17191c));
        addAndMakeVisible (list);

        // --- finding one -----------------------------------------------------

        filterBox.setTextToShowWhenEmpty ("filter", fm1::colour::textDim);
        filterBox.setTooltip ("Type words. Every word has to appear somewhere in a patch's "
                              "name, its tags or its note -- so \"drone comb\" finds the "
                              "ones that are both.");
        filterBox.onTextChange = [this] { rebuildView(); };
        filterBox.onEscapeKey  = [this] { filterBox.setText ({}, false); rebuildView(); };
        addAndMakeVisible (filterBox);

        tagsMenuBtn.setButtonText ("Tags");
        tagsMenuBtn.setTooltip ("Every tag in this folder, with how many patches wear it. "
                                "Six months on you will not remember your own vocabulary.");
        tagsMenuBtn.onClick = [this] { showTagMenu(); };
        addAndMakeVisible (tagsMenuBtn);

        sortBtn.setTooltip ("Newest first, or by name. Newest is what you want after a dump; "
                            "by name is what you want when you are browsing.");
        sortBtn.onClick = [this] { byName = ! byName; updateSortButton(); rebuildView(); };
        updateSortButton();
        addAndMakeVisible (sortBtn);

        // --- the folder ------------------------------------------------------

        folderBtn.setButtonText ("Folder...");
        folderBtn.setTooltip ("Point the library at another folder of .mdpatch files.");
        revealBtn.setButtonText ("Show");
        revealBtn.setTooltip ("Open the folder. This is also where you delete one.");
        refreshBtn.setButtonText ("Refresh");
        refreshBtn.setTooltip ("Re-read the folder, for when it was changed outside the plugin.");

        for (auto* b : { &folderBtn, &revealBtn, &refreshBtn, &renameBtn, &recallBtn, &storeBtn })
            addAndMakeVisible (b);

        refreshBtn.onClick = [this] { proc.librarian().refresh(); rebuildView(); };
        revealBtn.onClick = [this]
        {
            auto f = proc.librarian().folder();
            if (! f.isDirectory())
                f.createDirectory();
            f.revealToUser();
        };
        folderBtn.onClick = [this] { chooseFolder(); };

        // --- the selected patch ----------------------------------------------

        caption.setFont (fm1::captionFont());
        caption.setColour (Label::textColourId, fm1::colour::textSecondary);
        addAndMakeVisible (caption);

        auto field = [this] (TextEditor& e, Label& l, const String& text, const String& tip)
        {
            l.setText (text, dontSendNotification);
            l.setFont (fm1::sansFont (12.0f));
            l.setColour (Label::textColourId, fm1::colour::textSecondary);
            l.setJustificationType (Justification::centredRight);
            addAndMakeVisible (l);
            e.setTooltip (tip);
            addAndMakeVisible (e);
        };

        field (nameBox, nameLabel, "name",
               "The filename IS the patch's name. Rename writes the .mdpatch and its "
               "sidecar together.");
        field (tagsBox, tagsLabel, "tags",
               "Comma separated, lower-cased. Written to <name>.mdnote beside the patch, "
               "never into the patch -- the .mdpatch stays byte-for-byte what "
               "fm1_bridge.py dumped.");
        field (noteBox, noteLabel, "note",
               "One line about this sound, in the same sidecar. Saved when you press "
               "Return or click away.");

        renameBtn.setButtonText ("Rename");
        renameBtn.onClick = [this] { renameSelected(); };
        nameBox.onReturnKey = [this] { renameSelected(); };

        tagsBox.onReturnKey  = [this] { flushInspector(); };
        tagsBox.onFocusLost  = [this] { flushInspector(); };
        noteBox.onReturnKey  = [this] { flushInspector(); };
        noteBox.onFocusLost  = [this] { flushInspector(); };

        recallBtn.setButtonText ("Recall into project");
        recallBtn.setTooltip ("Make the selected file the project's patch. This does NOT "
                              "touch the instrument -- the held bar's Send does, behind a "
                              "confirmation.");
        recallBtn.onClick = [this] { recall(); };

        // --- storing the project's patch --------------------------------------

        storeNameBox.setTextToShowWhenEmpty ("patch name", fm1::colour::textDim);
        addAndMakeVisible (storeNameBox);
        storeBtn.setButtonText ("Store");
        storeBtn.setTooltip ("Write the project's current patch to the library folder as "
                             "<name>.mdpatch -- the same 687 raw bytes fm1_bridge.py reads. "
                             "Reads the instrument not at all and writes it not at all.");
        storeBtn.onClick = [this] { store(); };
        storeNameBox.onReturnKey = [this] { store(); };

        storeLabel.setText ("store the project's patch as", dontSendNotification);
        storeLabel.setFont (fm1::sansFont (12.0f));
        storeLabel.setColour (Label::textColourId, fm1::colour::textSecondary);
        storeLabel.setJustificationType (Justification::centredRight);
        addAndMakeVisible (storeLabel);

        folderLabel.setFont (monoFont (11.0f));
        folderLabel.setColour (Label::textColourId, fm1::colour::textDim);
        addAndMakeVisible (folderLabel);
        countLabel.setFont (monoFont (11.0f));
        countLabel.setColour (Label::textColourId, fm1::colour::textDim);
        countLabel.setJustificationType (Justification::centredRight);
        addAndMakeVisible (countLabel);

        status.setFont (monoFont (12.0f));
        addAndMakeVisible (status);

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

        if (! storeNameBox.hasKeyboardFocus (false) && storeNameBox.getText().isEmpty())
            storeNameBox.setText (proc.projectPatchName(), false);
        storeBtn.setEnabled (! proc.projectPatch().empty());

        const bool one = selectedItem() != nullptr;
        recallBtn.setEnabled (one);
        renameBtn.setEnabled (one);
        nameBox.setEnabled (one);
        tagsBox.setEnabled (one);
        noteBox.setEnabled (one);
    }

    void paint (Graphics& g) override
    {
        g.setColour (fm1::colour::line);
        g.drawHorizontalLine (inspectorTop, 8.0f, (float) getWidth() - 8.0f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);

        auto top = r.removeFromTop (26);
        folderBtn.setBounds (top.removeFromRight (80));
        top.removeFromRight (4);
        revealBtn.setBounds (top.removeFromRight (60));
        top.removeFromRight (4);
        refreshBtn.setBounds (top.removeFromRight (74));
        top.removeFromRight (16);
        filterBox.setBounds (top.removeFromLeft (jmin (380, jmax (120, top.getWidth() - 200))));
        top.removeFromLeft (6);
        tagsMenuBtn.setBounds (top.removeFromLeft (70));
        top.removeFromLeft (6);
        sortBtn.setBounds (top.removeFromLeft (118));

        auto sub = r.removeFromTop (16);
        countLabel.setBounds (sub.removeFromRight (120));
        folderLabel.setBounds (sub);

        // The inspector and the store row sit at the bottom; the list takes
        // everything that is left, which is most of a full-height tab.
        status.setBounds (r.removeFromBottom (20));
        r.removeFromBottom (2);

        auto storeRow = r.removeFromBottom (24);
        storeLabel.setBounds (storeRow.removeFromLeft (188));
        storeRow.removeFromLeft (6);
        storeNameBox.setBounds (storeRow.removeFromLeft (220));
        storeRow.removeFromLeft (6);
        storeBtn.setBounds (storeRow.removeFromLeft (80));
        r.removeFromBottom (6);

        auto row = [&r] (int h) { auto x = r.removeFromBottom (h); r.removeFromBottom (4); return x; };
        auto noteRow = row (24);
        auto tagRow  = row (24);
        auto nameRow = row (24);
        auto capRow  = row (18);

        auto field = [] (Rectangle<int> line, Label& l, TextEditor& e)
        {
            l.setBounds (line.removeFromLeft (44));
            line.removeFromLeft (6);
            e.setBounds (line);
        };

        caption.setBounds (capRow.withTrimmedLeft (50));

        recallBtn.setBounds (nameRow.removeFromRight (150));
        nameRow.removeFromRight (8);
        renameBtn.setBounds (nameRow.removeFromRight (80));
        nameRow.removeFromRight (6);
        field (nameRow, nameLabel, nameBox);
        field (tagRow, tagsLabel, tagsBox);
        field (noteRow, noteLabel, noteBox);

        inspectorTop = r.getBottom() + 2;
        list.setBounds (r);
    }

    // --- the list ------------------------------------------------------------

    int getNumRows() override { return (int) visible.size(); }

    void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
    {
        const auto* it = itemAt (row);
        if (it == nullptr)
            return;

        if (selected)
        {
            g.setColour (fm1::colour::accent.withAlpha (0.18f));
            g.fillRect (0, 0, w, h);
            g.setColour (fm1::colour::accent);
            g.fillRect (0, 0, 2, h);
        }

        auto r = Rectangle<int> (0, 0, w, h).reduced (8, 2);
        auto line1 = r.removeFromTop (15);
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

        g.setFont (fm1::sansFont (13.0f));
        g.setColour (broken ? Colour (0xffe05c5c) : fm1::colour::textPrimary);
        g.drawText (it->name, line1, Justification::centredLeft, true);

        if (! it->tags.isEmpty())
        {
            const auto tagText = it->tags.joinIntoString ("  ");
            const int tw = jmin (line2.getWidth(),
                                 GlyphArrangement::getStringWidthInt (fm1::monoFont (11.0f),
                                                                      tagText) + 10);
            g.setFont (fm1::monoFont (11.0f));
            g.setColour (fm1::colour::accent.withAlpha (0.90f));
            g.drawText (tagText, line2.removeFromLeft (tw), Justification::centredLeft, true);
        }
        if (it->note.isNotEmpty())
        {
            g.setFont (fm1::sansFont (11.0f));
            g.setColour (fm1::colour::textDim);
            g.drawText (it->note, line2, Justification::centredLeft, true);
        }
    }

    void listBoxItemDoubleClicked (int, const MouseEvent&) override { recall(); }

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

        // Checked before it becomes the project's patch, not after. The bridge
        // checks again before a byte leaves -- these are the same two checks
        // fm1_bridge.py makes and they are cheap enough to make twice.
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
        storeNameBox.setText (name, false);
        revealFile (f);
        status.setColour (Label::textColourId, Colour (0xff5fb87a));
        status.setText ("  \"" + name + "\" is now the project's patch -- "
                                "not sent. Use Send on the held bar, or the Device page.",
                        dontSendNotification);
        return true;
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

    static bool matches (const fm1::Librarian::Item& it, const StringArray& words)
    {
        if (words.isEmpty())
            return true;
        // One haystack, so a word can land in the name, a tag or the note and
        // the user does not have to know which field they are remembering.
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

        auto words = StringArray::fromTokens (filterBox.getText().toLowerCase(), " ", {});
        words.removeEmptyStrings();

        const auto& items = proc.librarian().items();
        visible.clear();
        for (int i = 0; i < items.size(); ++i)
            if (matches (items.getReference (i), words))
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
        if (selectFile (f) || filterBox.getText().isEmpty())
            return;
        filterBox.setText ({}, false);
        rebuildView();
        selectFile (f);
    }

    void updateSortButton()
    {
        sortBtn.setButtonText (byName ? "Sort: by name" : "Sort: newest");
    }

    void showTagMenu()
    {
        // Counted off the folder as it is now, not off a list kept somewhere:
        // the tags live in the sidecars and this is a reading of them.
        StringArray names;
        std::vector<int> counts;
        for (const auto& it : proc.librarian().items())
            for (const auto& t : it.tags)
            {
                const int at = names.indexOf (t);
                if (at < 0) { names.add (t); counts.push_back (1); }
                else        { ++counts[(size_t) at]; }
            }

        std::vector<int> order ((size_t) names.size());
        for (size_t i = 0; i < order.size(); ++i)
            order[i] = (int) i;
        std::sort (order.begin(), order.end(),
                   [&names] (int a, int b) { return names[a].compareNatural (names[b]) < 0; });

        PopupMenu m;
        m.addSectionHeader ("Filter by tag");
        if (names.isEmpty())
            m.addItem (1, "no tags in this folder yet", false, false);
        else
            for (size_t k = 0; k < order.size(); ++k)
                m.addItem ((int) k + 2,
                           names[order[k]] + "   " + String (counts[(size_t) order[k]]));
        m.addSeparator();
        m.addItem (1000, "Clear the filter", filterBox.getText().isNotEmpty());

        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&tagsMenuBtn),
                         [this, names, order] (int result)
                         {
                             if (result == 1000)
                                 filterBox.setText ({}, false);
                             else if (result >= 2 && result - 2 < (int) order.size())
                                 filterBox.setText (names[order[(size_t) (result - 2)]], false);
                             else
                                 return;
                             rebuildView();
                         });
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

        caption.setText (it == nullptr
                             ? String ("SELECTED -- nothing")
                             : "SELECTED -- " + it->file.getFileName()
                                   + "   " + String (it->bytes) + " B   magic 0x"
                                   + String::toHexString (it->magic).toUpperCase(),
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
        status.setColour (Label::textColourId, Colour (0xff5fb87a));
        status.setText ("  saved " + fm1::Librarian::sidecarFor (keep).getFileName()
                            + " -- the patch file itself was not touched",
                        dontSendNotification);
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
        if (storeNameBox.getText() == was)
            storeNameBox.setText (to.getFileNameWithoutExtension(), false);

        status.setColour (Label::textColourId, err.isEmpty() ? Colour (0xff5fb87a)
                                                             : fm1::colour::inFlight);
        status.setText ("  " + (err.isEmpty() ? was + " is now " + to.getFileName() : err),
                        dontSendNotification);
        rebuildView();
        revealFile (to);
    }

    bool fail (const String& message)
    {
        status.setColour (Label::textColourId, Colour (0xffe05c5c));
        status.setText ("  " + message, dontSendNotification);
        return false;
    }

    void store()
    {
        String err;
        const auto name = storeNameBox.getText().isNotEmpty() ? storeNameBox.getText()
                                                              : proc.projectPatchName();
        const auto f = proc.librarian().store (name, proc.projectPatch(), true, err);
        if (f == File())
        {
            fail (err);
            return;
        }
        proc.setProjectPatchName (f.getFileNameWithoutExtension());
        status.setColour (Label::textColourId, Colour (0xff5fb87a));
        status.setText ("  stored " + f.getFileName() + " ("
                            + String ((int) proc.projectPatch().size())
                            + " bytes) -- nothing was written to the instrument",
                        dontSendNotification);
        rebuildView();
        revealFile (f);
    }

    void recall()
    {
        if (const auto* it = selectedItem())
            recallFile (it->file, it->name);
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
                                      rebuildView();
                                  }
                              });
    }

    Fm1BridgeProcessor& proc;

    ListBox list;
    std::vector<int> visible;       // rows -> indices into Librarian::items()
    bool byName = false;

    TextEditor filterBox;
    TextButton tagsMenuBtn, sortBtn;
    TextButton folderBtn, revealBtn, refreshBtn;

    Label caption, nameLabel, tagsLabel, noteLabel, storeLabel;
    TextEditor nameBox, tagsBox, noteBox;
    TextButton renameBtn { "Rename" }, recallBtn;

    TextEditor storeNameBox;
    TextButton storeBtn;

    Label folderLabel, countLabel, status;
    std::unique_ptr<FileChooser> chooser;

    File inspected;                 // what the three boxes currently describe
    String loadedTags, loadedNote;  // ... and what was in them when they loaded
    int inspectorTop = 0;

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
        caret.setTooltip ("Recall a patch from the library into the project, or open the "
                          "LIBRARY tab. Does NOT touch the instrument.");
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

    std::function<void()> onDrawer, onTelemetry, onUnplaced, onLibrary;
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
            secondary = "held -- not sent";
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
        const auto t = "\"" + proc.projectPatchName() + "\" is HELD and has not been sent. "
                     + String ((int) proc.projectPatch().size()) + " bytes.";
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

void Fm1BridgeEditor::timerCallback() { refresh(); }

void Fm1BridgeEditor::refresh()
{
    const auto s = proc.bridge().snapshot();
    const bool connected = s.status == fm1::Fm1Bridge::Status::connected;

    // ONE SCAN, SHARED. Both the strip's "n pending" and the overlay's
    // decision about whether to walk the page want the same number.
    const int pending = proc.pendingParameterCount();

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

    // The Librarian is a tab now, so what gates it is whether it is the tab
    // you are looking at. It reads no device state -- this only keeps the
    // Store button's enablement and the folder line honest.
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
        }
    }
}
