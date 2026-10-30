// SPDX-License-Identifier: GPL-3.0-only

#include "PluginEditor.h"
#include "Fm1LookAndFeel.h"

using namespace juce;

namespace
{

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

} // namespace

// ===========================================================================
// Device
// ===========================================================================

class Fm1BridgeEditor::DevicePage : public Component
{
public:
    explicit DevicePage (Fm1BridgeProcessor& p) : proc (p)
    {
        banner.setJustificationType (Justification::centredLeft);
        banner.setColour (Label::backgroundColourId, Colour (0xff4a3a12));
        banner.setColour (Label::textColourId, Colours::white);
        addAndMakeVisible (banner);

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

        followBtn.setButtonText ("Follow the device");
        followBtn.setTooltip ("While on, the project's copy of the patch tracks whatever the "
                              "instrument is doing, so saving the project saves what you heard.");
        addAndMakeVisible (followBtn);

        subBtn.setButtonText ("Subscribe to panel changes");
        subBtn.setTooltip ("SUBSCRIBE: the instrument pushes what moved on its panel, every 25 ms.");
        addAndMakeVisible (subBtn);

        dumpBtn.onClick  = [this] { proc.bridge().requestDump(); };
        sendBtn.onClick  = [this] { confirmSend(); };
        saveBtn.onClick  = [this] { confirmSave(); };
        followBtn.onClick = [this] { proc.setFollowDevice (followBtn.getToggleState()); };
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
        followBtn.setToggleState (proc.followDevice(), dontSendNotification);

        const bool wasShowingBanner = banner.isVisible();
        if (proc.projectPatchIsHeld())
        {
            banner.setVisible (true);
            banner.setText ("  The project's patch (\"" + proc.projectPatchName() + "\", "
                                + String ((int) proc.projectPatch().size())
                                + " bytes) is HELD and has not been sent. "
                                  "Press \"Send project patch\" to put it on the instrument, "
                                  "or \"Follow the device\" to keep what the instrument has.",
                            dontSendNotification);
        }
        else
        {
            banner.setVisible (false);
        }

        setTextKeepingScroll (*changes,
                              s.recentChanges.isEmpty()
                                  ? String (s.subscribed
                                                ? "  subscribed. Turn something on the instrument."
                                                : "  not subscribed.")
                                  : s.recentChanges.joinIntoString ("\n"));
        setTextKeepingScroll (*log, s.log.joinIntoString ("\n"));
        // Only when the banner appeared or went, because that is the one thing
        // on this page that changes the layout.
        if (wasShowingBanner != banner.isVisible())
            resized();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        if (banner.isVisible())
            banner.setBounds (r.removeFromTop (44));
        r.removeFromTop (6);

        auto row = r.removeFromTop (28);
        dumpBtn.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (6);
        sendBtn.setBounds (row.removeFromLeft (150));
        row.removeFromLeft (6);
        saveBtn.setBounds (row.removeFromLeft (130));

        r.removeFromTop (6);
        auto row2 = r.removeFromTop (24);
        followBtn.setBounds (row2.removeFromLeft (180));
        row2.removeFromLeft (10);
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
    Label banner, changesTitle, logTitle;
    TextButton dumpBtn, sendBtn, saveBtn;
    ToggleButton followBtn, subBtn;
    std::unique_ptr<TextEditor> changes, log;
};

// ===========================================================================
// Librarian
// ===========================================================================

class Fm1BridgeEditor::LibraryPage : public Component, private ListBoxModel
{
public:
    explicit LibraryPage (Fm1BridgeProcessor& p) : proc (p)
    {
        list.setModel (this);
        list.setRowHeight (22);
        list.setColour (ListBox::backgroundColourId, Colour (0xff17191c));
        addAndMakeVisible (list);

        nameBox.setTextToShowWhenEmpty ("patch name", Colours::grey);
        addAndMakeVisible (nameBox);

        storeBtn.setButtonText ("Store");
        storeBtn.setTooltip ("Write the project's current patch to the library folder as "
                             "<name>.mdpatch -- the same 687 raw bytes fm1_bridge.py reads.");
        recallBtn.setButtonText ("Recall into project");
        recallBtn.setTooltip ("Load the selected file as the project's patch. Does NOT touch "
                              "the instrument; press Send on the Device page for that.");
        folderBtn.setButtonText ("Folder...");
        revealBtn.setButtonText ("Show");
        refreshBtn.setButtonText ("Refresh");

        for (auto* b : { &storeBtn, &recallBtn, &folderBtn, &revealBtn, &refreshBtn })
            addAndMakeVisible (b);

        folderLabel.setFont (monoFont (12.0f));
        folderLabel.setColour (Label::textColourId, Colours::grey);
        addAndMakeVisible (folderLabel);
        status.setFont (monoFont (12.0f));
        addAndMakeVisible (status);

        storeBtn.onClick = [this] { store(); };
        recallBtn.onClick = [this] { recall(); };
        refreshBtn.onClick = [this] { proc.librarian().refresh(); list.updateContent(); };
        revealBtn.onClick = [this]
        {
            auto f = proc.librarian().folder();
            if (! f.isDirectory())
                f.createDirectory();
            f.revealToUser();
        };
        folderBtn.onClick = [this] { chooseFolder(); };

        proc.librarian().refresh();
        list.updateContent();
    }

    void refresh()
    {
        folderLabel.setText (proc.librarian().folder().getFullPathName(), dontSendNotification);
        if (! nameBox.hasKeyboardFocus (false) && nameBox.getText().isEmpty())
            nameBox.setText (proc.projectPatchName(), false);
        storeBtn.setEnabled (! proc.projectPatch().empty());
        recallBtn.setEnabled (list.getSelectedRow() >= 0);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (8);
        auto top = r.removeFromTop (26);
        nameBox.setBounds (top.removeFromLeft (220));
        top.removeFromLeft (6);
        storeBtn.setBounds (top.removeFromLeft (80));
        top.removeFromLeft (6);
        recallBtn.setBounds (top.removeFromLeft (150));
        top.removeFromLeft (6);
        refreshBtn.setBounds (top.removeFromLeft (80));

        r.removeFromTop (6);
        auto top2 = r.removeFromTop (22);
        folderBtn.setBounds (top2.removeFromLeft (80));
        top2.removeFromLeft (4);
        revealBtn.setBounds (top2.removeFromLeft (60));
        top2.removeFromLeft (8);
        folderLabel.setBounds (top2);

        status.setBounds (r.removeFromBottom (22));
        r.removeFromBottom (4);
        list.setBounds (r);
    }

    int getNumRows() override { return proc.librarian().items().size(); }

    void paintListBoxItem (int row, Graphics& g, int w, int h, bool selected) override
    {
        const auto& items = proc.librarian().items();
        if (row < 0 || row >= items.size())
            return;
        const auto& it = items.getReference (row);
        if (selected)
            g.fillAll (Colour (0xff2d4a6b));
        g.setColour (it.bytes > 0 ? Colours::white : Colours::red);
        g.setFont (monoFont (13.0f));
        g.drawText (pad (it.name, 28) + "  " + String (it.bytes) + " B   magic 0x"
                        + String::toHexString (it.magic).toUpperCase() + "   "
                        + it.modified.formatted ("%Y-%m-%d %H:%M"),
                    4, 0, w - 8, h, Justification::centredLeft);
    }

    void listBoxItemDoubleClicked (int, const MouseEvent&) override { recall(); }
    void selectedRowsChanged (int) override { refresh(); }

private:
    void store()
    {
        String err;
        const auto name = nameBox.getText().isNotEmpty() ? nameBox.getText()
                                                         : proc.projectPatchName();
        const auto f = proc.librarian().store (name, proc.projectPatch(), true, err);
        if (f == File())
        {
            status.setColour (Label::textColourId, Colours::orangered);
            status.setText ("  " + err, dontSendNotification);
            return;
        }
        proc.setProjectPatchName (f.getFileNameWithoutExtension());
        status.setColour (Label::textColourId, Colours::lightgreen);
        status.setText ("  stored " + f.getFileName() + " ("
                            + String ((int) proc.projectPatch().size()) + " bytes)",
                        dontSendNotification);
        list.updateContent();
    }

    void recall()
    {
        const int row = list.getSelectedRow();
        const auto& items = proc.librarian().items();
        if (row < 0 || row >= items.size())
            return;
        const auto& it = items.getReference (row);

        String err;
        auto bytes = proc.librarian().read (it.file, err);
        if (bytes.empty())
        {
            status.setColour (Label::textColourId, Colours::orangered);
            status.setText ("  " + err, dontSendNotification);
            return;
        }

        // Checked before it becomes the project's patch, not after. The bridge
        // checks again before a byte leaves -- these are the same two checks
        // fm1_bridge.py makes and they are cheap enough to make twice.
        const auto nfo = proc.bridge().snapshot().info;
        if (nfo.valid && (int) bytes.size() != nfo.bytes)
        {
            status.setColour (Label::textColourId, Colours::orangered);
            status.setText ("  " + it.name + " is " + String ((int) bytes.size())
                                + " bytes; this firmware wants " + String (nfo.bytes),
                            dontSendNotification);
            return;
        }
        if (nfo.valid && bytes[0] != (uint8_t) nfo.magic)
        {
            status.setColour (Label::textColourId, Colours::orangered);
            status.setText ("  " + it.name + " was written by patch format 0x"
                                + String::toHexString (bytes[0]).toUpperCase()
                                + "; this firmware is 0x"
                                + String::toHexString (nfo.magic).toUpperCase(),
                            dontSendNotification);
            return;
        }

        proc.adoptPatch (bytes, it.name);
        nameBox.setText (it.name, false);
        status.setColour (Label::textColourId, Colours::lightgreen);
        status.setText ("  \"" + it.name + "\" is now the project's patch -- "
                                "not sent. Device page -> Send project patch.",
                        dontSendNotification);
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
                                      list.updateContent();
                                      refresh();
                                  }
                              });
    }

    Fm1BridgeProcessor& proc;
    ListBox list;
    TextEditor nameBox;
    TextButton storeBtn, recallBtn, folderBtn, revealBtn, refreshBtn;
    Label folderLabel, status;
    std::unique_ptr<FileChooser> chooser;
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
        g.setColour (Colour (0xff9fd0a0));
        g.drawText (String (p->intValue()), 396, 0, 48, h, Justification::centredRight);
        g.setColour (Colours::grey);
        g.drawText (String (p->getNumSteps()) + " steps   kind "
                        + String (p->kindByte())
                        + (p->isBoolean() ? "   switch" : ""),
                    456, 0, w - 460, h, Justification::centredLeft);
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

Fm1BridgeEditor::Fm1BridgeEditor (Fm1BridgeProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&fm1::Fm1LookAndFeel::shared());

    statusLine.setFont (Font (FontOptions (16.0f, Font::bold)));
    addAndMakeVisible (statusLine);
    detailLine.setFont (monoFont (12.0f));
    detailLine.setColour (Label::textColourId, Colours::lightgrey);
    addAndMakeVisible (detailLine);

    addAndMakeVisible (tabs);
    tabs.setOutline (0);
    buildSynthTabs();

    devicePage = new DevicePage (proc);
    libraryPage = new LibraryPage (proc);
    telemetryPage = new TelemetryPage (proc);
    parameterPage = new ParameterPage (proc);

    const auto bg = Colour (0xff1e2126);
    tabs.addTab ("All", bg, parameterPage, true);
    tabs.addTab ("Device", bg, devicePage, true);
    tabs.addTab ("Librarian", bg, libraryPage, true);
    tabs.addTab ("Telemetry", bg, telemetryPage, true);

    proc.bridge().addChangeListener (this);
    startTimerHz (8);
    refresh();

    setResizable (true, true);
    setResizeLimits (820, 520, 2400, 1600);
    setSize (1060, 720);
}

void Fm1BridgeEditor::buildSynthTabs()
{
    // Built from the directory the PUBLISHED parameters came from, never the
    // live one: a widget for a parameter the host does not know about would
    // be a knob that moves nothing it can record.
    builtForParameterCount = proc.publishedParameterCount();
    synthPages.clear();
    matrixPages.clear();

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
        if (t.isMatrix)
        {
            auto* page = new fm1::MatrixPage (t, proc.parameterDirectory(), lookup);
            matrixPages.push_back (page);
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
    g.fillAll (Colour (0xff15171a));
}

void Fm1BridgeEditor::resized()
{
    auto r = getLocalBounds();
    auto head = r.removeFromTop (46).reduced (10, 4);
    statusLine.setBounds (head.removeFromTop (20));
    detailLine.setBounds (head);
    tabs.setBounds (r);
}

void Fm1BridgeEditor::changeListenerCallback (ChangeBroadcaster*) { refresh(); }

void Fm1BridgeEditor::timerCallback() { refresh(); }

void Fm1BridgeEditor::refresh()
{
    const auto s = proc.bridge().snapshot();

    Colour c = Colours::grey;
    switch (s.status)
    {
        case fm1::Fm1Bridge::Status::connected:   c = Colours::lightgreen; break;
        case fm1::Fm1Bridge::Status::portBusy:    c = Colours::orangered; break;
        case fm1::Fm1Bridge::Status::mismatch:    c = Colours::orangered; break;
        case fm1::Fm1Bridge::Status::handshaking: c = Colours::orange; break;
        default: break;
    }
    statusLine.setColour (Label::textColourId, c);

    String head = "MD-One  " + fm1::statusText (s.status).toUpperCase();
    if (s.info.valid)
        head += "   " + String (s.info.bytes) + "-byte patch   "
              + String (s.info.voices) + " x " + String (s.info.params) + " + "
              + String (s.info.globals) + " globals";
    if (s.patchValid)
        head += "   mirror ok";
    head += "   " + String (proc.publishedParameterCount()) + " params";
    if (s.descriptorsValid)
        head += " (device-told)";
    statusLine.setText (head, dontSendNotification);
    detailLine.setText (s.detail, dontSendNotification);

    if (devicePage != nullptr)
    {
        devicePage->refresh (s);
        libraryPage->refresh();
        telemetryPage->refresh (s);
        parameterPage->refresh (s);
    }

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
    for (auto* p : matrixPages)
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
            for (auto* p : matrixPages)
                p->rebuild (live);
        }
    }
}
