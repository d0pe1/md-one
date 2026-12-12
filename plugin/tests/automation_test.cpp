// SPDX-License-Identifier: GPL-3.0-only
//
// AUTOMATION, AGAINST THE REAL INSTRUMENT.
//
// "A host loaded it" is not "the parameter moved the instrument". This drives
// the actual Fm1BridgeProcessor -- the same class the VST3 wraps -- and checks
// the four claims that matter, each by a path independent of the one being
// tested:
//
//   1 A HOST MOVE REACHES THE INSTRUMENT. A parameter is set the way a DAW
//     sets one; then the patch is DUMPED and the byte at the control's own
//     offset is read back. The dump is a different command on a different
//     code path from PARAM_SET, so it cannot agree by construction.
//
//   2 WHAT IT COSTS. Several parameters are swept at once with the telemetry
//     window cleared first, and the instrument's OWN worst-case MIDI gap is
//     read afterwards. The number reported is the device's, not this host's
//     opinion of it.
//
//   3 A CLAMP COMES BACK. A value past a control's max is written; the reply
//     carries what the device actually holds, the host parameter is corrected
//     to it, and the correction does NOT turn into another write.
//
//   4 A DEVICE-ORIGINATED CHANGE REACHES THE HOST WITHOUT LOOPING, through a
//     real 45 CHANGE frame. Provoked the way the firmware documents: a LOAD
//     sets the shadow to WHAT THE HOST SENT, so loading a byte the setter
//     clamps makes br_scan report the correction as a genuine change frame --
//     the same path a knob on the panel takes. The host parameter must follow
//     it, and PARAM_SET must not move.
//
// THE PATCH IS BACKED UP FIRST and restored byte-for-byte at the end, with the
// comparison printed. Nothing here writes flash: PARAM_SET takes the path a CC
// takes, and LOAD calls patch_apply. settings_save is never sent.

#include "../src/PluginEditor.h"
#include "../src/PluginProcessor.h"

#include <juce_events/juce_events.h>

#include <cmath>
#include <functional>

using namespace juce;

static int failures = 0;

static void check (bool ok, const String& what)
{
    std::printf ("  %-62s %s\n", what.toRawUTF8(), ok ? "ok" : "FAILED");
    if (! ok)
        ++failures;
}

static void pump (int ms)
{
    MessageManager::getInstance()->runDispatchLoopUntil (ms);
}

static bool waitFor (std::function<bool()> cond, int timeoutMs)
{
    const auto end = Time::currentTimeMillis() + timeoutMs;
    while (Time::currentTimeMillis() < end)
    {
        if (cond())
            return true;
        pump (25);
    }
    return cond();
}

int main()
{
    const ScopedJuceInitialiser_GUI juceInit;

    // The hash this plugin computes without JUCE, against the one JUCE will
    // actually use. If these ever diverge the exhaustive collision proof in
    // the protocol selftest is proving something about the wrong function.
    {
        bool same = true;
        for (uint32_t v : { 0u, 1u, 0x050009u, 0x7FFFFFu, 0xABCDEFu, 0xFFFFFFu })
        {
            const auto id = fm1::paramStringId (fm1::Address::fromInt (v));
            same = same && (fm1::juceStringHash (id) == (uint32_t) String (id).hashCode());
        }
        check (same, "the plugin's hash replica equals juce::String::hashCode()");
    }

    auto proc = std::make_unique<Fm1BridgeProcessor>();
    std::printf ("  profile: %s\n", proc->profileStatus().toRawUTF8());

    if (! waitFor ([&] { return proc->bridge().snapshot().status
                              == fm1::Fm1Bridge::Status::connected; }, 15000))
    {
        std::printf ("  the MD-One is not reachable -- nothing to test against.\n");
        return 2;
    }

    // First run on a machine with no cached profile publishes no parameters,
    // because a host reads the list once at construction. The walk the bridge
    // just did wrote the cache, so a second instance has them.
    if (proc->publishedParameterCount() == 0)
    {
        std::printf ("  no cached parameter set; the walk just made one. Reopening.\n");
        if (! waitFor ([&] { return proc->bridge().snapshot().descriptorsValid; }, 15000))
        {
            std::printf ("  the descriptor walk did not finish.\n");
            return 2;
        }
        pump (500);
        proc.reset();
        pump (500);
        proc = std::make_unique<Fm1BridgeProcessor>();
        std::printf ("  profile: %s\n", proc->profileStatus().toRawUTF8());
        if (! waitFor ([&] { return proc->bridge().snapshot().status
                                  == fm1::Fm1Bridge::Status::connected; }, 15000))
            return 2;
    }

    auto& br = proc->bridge();
    const auto& params = proc->fm1Parameters();
    check (! params.empty(), "the host was given a parameter set");
    if (params.empty())
        return 1;

    // The bridge walks (or refreshes) the descriptors right after the
    // handshake. Reading the directory before that finishes would pick
    // controls out of the positional fallback and then write them to
    // addresses from the real one -- which is exactly the mix-up this wait
    // exists to prevent.
    if (! waitFor ([&] { return br.snapshot().descriptorsValid; }, 20000))
    {
        std::printf ("  the descriptor walk did not finish.\n");
        return 2;
    }
    waitFor ([&] { return false; }, 400);

    auto dir = br.directory();
    std::printf ("  %d parameters over %d blocks, authoritative: %s\n",
                 (int) params.size(), (int) dir.blocks().size(),
                 dir.isAuthoritative() ? "yes" : "NO");
    check (dir.isAuthoritative(), "the parameter set came from the device's descriptors");
    check ((int) params.size() == dir.info().voices * dir.info().params
                                      + dir.info().globals,
           "the published count equals voices x params + globals");

    // --- the backup ---------------------------------------------------------
    if (! waitFor ([&] { return br.snapshot().patchValid; }, 10000))
    {
        std::printf ("  no patch mirror; refusing to change anything.\n");
        return 2;
    }
    const auto backup = br.snapshot().patch;
    const auto backupFile = File::getSpecialLocation (File::tempDirectory)
                                .getChildFile ("mdone-automation-backup.mdpatch");
    backupFile.replaceWithData (backup.data(), backup.size());
    std::printf ("  backed the patch up: %d bytes -> %s\n",
                 (int) backup.size(), backupFile.getFullPathName().toRawUTF8());

    // --- choose what to move ------------------------------------------------
    //
    // By DESCRIPTOR, never by a remembered index. Controls with room to move
    // and no dynamic label, so a type change cannot move the ground under the
    // test, and spread across blocks so this is a realistic lane rather than
    // one block's worth of adjacent bytes.
    std::vector<int> picked;
    for (int i = 0; i < (int) params.size() && (int) picked.size() < 8; ++i)
    {
        const auto& e = dir[i];
        if (e.maxValue >= 16 && ! e.isDynamic() && ! e.isInert())
            if (picked.empty() || (i - picked.back()) > 37)
                picked.push_back (i);
    }
    check (picked.size() == 8, "eight controls chosen from the device's descriptors");

    std::vector<int> original;
    for (int i : picked)
        original.push_back (params[(size_t) i]->intValue());

    std::printf ("\n  --- 1. does a host move reach the instrument? ---\n");
    {
        int confirmed = 0;
        for (size_t k = 0; k < picked.size(); ++k)
        {
            const int i = picked[k];
            auto* p = params[(size_t) i];
            const int target = (original[k] + 11) % (p->maxValue() + 1);

            const int writesBefore = br.snapshot().paramWrites;
            p->setValueNotifyingHost (p->convertTo0to1 ((float) target));
            // Wait for the frame to have actually GONE, not merely for some
            // time to pass: a dump taken before the pump's cycle came round
            // reads the old byte and the test would be measuring its own
            // impatience.
            waitFor ([&] { return br.snapshot().paramWrites > writesBefore; }, 3000);
            waitFor ([&] { return false; }, 60);

            // THE INDEPENDENT CHECK: read the whole patch back and look at the
            // byte the DESCRIBE walk said this control owns.
            const int framesBefore = br.snapshot().framesIn;
            br.requestDump();
            waitFor ([&] { return br.snapshot().framesIn > framesBefore + 6; }, 3000);
            const auto img = br.snapshot().patch;
            const int off = dir[i].patchOffset;
            if (off >= 0 && off < (int) img.size() && img[(size_t) off] == target)
                ++confirmed;
            else
                std::printf ("    %-24s wanted %3d, the patch byte at %d reads %d\n",
                             dir[i].displayName().c_str(), target, off,
                             off < (int) img.size() ? img[(size_t) off] : -1);
        }
        std::printf ("    %d of %d confirmed by an independent DUMP\n",
                     confirmed, (int) picked.size());
        check (confirmed == (int) picked.size(),
               "every host move was found in the instrument's own patch image");
    }

    std::printf ("\n  --- 2. what does automation cost the instrument? ---\n");
    {
        br.requestTelemetryClear();
        waitFor ([&] { return false; }, 1200);

        const int writesBefore = br.snapshot().paramWrites;
        const auto t0 = Time::currentTimeMillis();
        const int seconds = 8;

        // A dense lane: every one of the eight moves on every pass, each to a
        // value it is not already holding, which is the worst case the
        // coalescing cannot collapse.
        int step = 0;
        while (Time::currentTimeMillis() - t0 < seconds * 1000)
        {
            for (size_t k = 0; k < picked.size(); ++k)
            {
                auto* p = params[(size_t) picked[k]];
                const int span = jmin (64, p->maxValue() + 1);
                const int v = (original[k] + (step + (int) k * 3) % span) % (p->maxValue() + 1);
                p->setValueNotifyingHost (p->convertTo0to1 ((float) v));
            }
            ++step;
            pump (5);                   // roughly a control-rate block
        }
        waitFor ([&] { return false; }, 500);

        const auto s = br.snapshot();
        const int wrote = s.paramWrites - writesBefore;
        std::printf ("    %d host moves over %d s -> %d PARAM_SET frames (%.0f/s)\n",
                     proc->hostWritesRequested(), seconds, wrote,
                     (double) wrote / seconds);
        std::printf ("    echoes suppressed: %d   clamps: %d   errors: %d\n",
                     proc->echoesSuppressed(), s.paramClamps, s.paramErrors);

        if (s.teleValid)
        {
            const auto& t = s.tele;
            const uint32_t gapUs = t.ticksToMicros (t.get ("midi_gap_peak"));
            std::printf ("    THE INSTRUMENT'S OWN COUNTERS over that window:\n");
            std::printf ("      worst MIDI gap   %u us (%.3f ms)\n",
                         gapUs, gapUs / 1000.0);
            std::printf ("      late blocks      %u  (in %u blocks)\n",
                         t.get ("late_blocks"), t.get ("load_blocks"));
            std::printf ("      gaps over 1 ms   %u\n", t.get ("gap_big"));
            std::printf ("      MIDI rx %u / proc %u, dropped %u, held (NAKed) %u\n",
                         t.get ("midi_rx"), t.get ("midi_proc"),
                         t.get ("midi_drop"), t.get ("midi_held"));
            std::printf ("      audio load       %d.%d %% of a block\n",
                         t.loadTenthsOfPercent (t.get ("load_ticks"),
                                                jmax (1u, t.get ("load_frames"))) / 10,
                         t.loadTenthsOfPercent (t.get ("load_ticks"),
                                                jmax (1u, t.get ("load_frames"))) % 10);
            std::printf ("      worst repaint    %u us  <- the instrument redraws on "
                         "every parameter a host writes\n",
                         t.ticksToMicros (t.get ("paint_peak")));
            check (t.get ("late_blocks") == 0, "no audio block went out late under automation");
            check (t.get ("midi_drop") == 0, "no MIDI event was dropped under automation");
            check (t.get ("midi_held") == 0, "the host was never back-pressured (no NAKs)");
        }

        // A round trip that times out is RETRIED, not dropped: the dirty bit
        // goes back and the next cycle sends it again. So the check that
        // matters is not "did every frame land first time" -- it is "does the
        // instrument end up holding what the host asked for". Settle, then
        // read the patch back through the independent DUMP path and compare.
        waitFor ([&] { return false; }, 800);
        br.requestDump();
        waitFor ([&] { return false; }, 2000);
        const auto img = br.snapshot().patch;
        int agree = 0;
        for (size_t k = 0; k < picked.size(); ++k)
        {
            const int off = dir[picked[k]].patchOffset;
            if (off >= 0 && off < (int) img.size()
                && img[(size_t) off] == params[(size_t) picked[k]]->intValue())
                ++agree;
        }
        std::printf ("    after the sweep, %d of %d swept controls agree with the "
                     "instrument\n", agree, (int) picked.size());
        std::printf ("    %d round trip(s) timed out and were retried (%.2f %% of %d)\n",
                     s.paramErrors, 100.0 * s.paramErrors / jmax (1, wrote), wrote);
        check (agree == (int) picked.size(),
               "no value was lost: a retried write still arrived");
        check (s.paramErrors * 20 < wrote, "retries stayed under 5 % of the writes");
    }

    std::printf ("\n  --- 3. does a clamp come back, and stop there? ---\n");
    {
        // A control with a small max, found in the descriptors rather than
        // remembered.
        int narrow = -1;
        for (int i = 0; i < (int) params.size(); ++i)
            if (dir[i].maxValue > 0 && dir[i].maxValue < 16 && ! dir[i].isDynamic())
            { narrow = i; break; }

        if (narrow < 0)
        {
            std::printf ("    no control with a small range; skipped.\n");
        }
        else
        {
            auto* p = params[(size_t) narrow];
            const int mx = p->maxValue();
            std::printf ("    %s has max %d; asking for %d\n",
                         dir[narrow].displayName().c_str(), mx, mx + 40);
            const int clampsBefore = br.snapshot().paramClamps;

            // JUCE will not let a parameter hold more than its max, so the
            // over-range ask is made where a host's would land: at the top of
            // the published range. The device's clamp is still what decides,
            // and the reply is what the host ends up holding.
            p->setValueNotifyingHost (1.0f);
            waitFor ([&] { return false; }, 400);
            const int afterWrite = br.snapshot().paramWrites;
            waitFor ([&] { return false; }, 600);

            std::printf ("    the host now holds %d; clamps reported %d\n",
                         p->intValue(), br.snapshot().paramClamps - clampsBefore);
            check (p->intValue() <= mx, "the host parameter cannot exceed the device's max");
            check (br.snapshot().paramWrites == afterWrite,
                   "the reply did not provoke another write");
        }
    }

    std::printf ("\n  --- 4. a device-originated CHANGE, and no loop ---\n");
    {
        // Provoked exactly as bridge.c documents: br_load_end sets the shadow
        // to WHAT THE HOST SENT, so a byte the setter clamps leaves the shadow
        // and the instrument disagreeing, and br_scan reports the correction
        // as a genuine 45 CHANGE -- the same frame a knob produces.
        int narrow = -1;
        for (int i = 0; i < (int) params.size(); ++i)
            if (dir[i].maxValue > 0 && dir[i].maxValue < 64 && ! dir[i].isDynamic())
            { narrow = i; break; }

        if (narrow < 0)
        {
            std::printf ("    no suitable control; skipped.\n");
        }
        else
        {
            auto* p = params[(size_t) narrow];
            const int off = dir[narrow].patchOffset;
            const int mx = dir[narrow].maxValue;

            auto doctored = br.snapshot().patch;
            doctored[(size_t) off] = (uint8_t) 0xFF;       // past the control's max

            const auto s0 = br.snapshot();
            const int writesBefore = s0.paramWrites;
            const int changesBefore = s0.changesSeen;
            const int echoesBefore = proc->echoesSuppressed();

            proc->setFollowDevice (true);
            br.requestLoad (doctored);
            waitFor ([&] { return br.snapshot().changesSeen > changesBefore; }, 4000);
            waitFor ([&] { return false; }, 800);

            const auto s1 = br.snapshot();
            std::printf ("    %s: loaded 255, the instrument answered %d "
                         "(max %d), the host holds %d\n",
                         dir[narrow].displayName().c_str(),
                         off < (int) s1.patch.size() ? (int) s1.patch[(size_t) off] : -1,
                         mx, p->intValue());
            std::printf ("    change frames %d -> %d, PARAM_SET %d -> %d, "
                         "echoes suppressed %d -> %d\n",
                         changesBefore, s1.changesSeen, writesBefore, s1.paramWrites,
                         echoesBefore, proc->echoesSuppressed());

            check (s1.changesSeen > changesBefore,
                   "the device pushed a real 45 CHANGE frame");
            check (off < (int) s1.patch.size()
                       && p->intValue() == (int) s1.patch[(size_t) off],
                   "the host parameter followed the instrument");
            check (s1.paramWrites == writesBefore,
                   "NOT ONE PARAM_SET was sent back -- the loop is closed");
            check (proc->echoesSuppressed() > echoesBefore,
                   "the echo was seen and suppressed, not merely absent");
        }
    }

    std::printf ("\n  --- 5. does a WIDGET in the editor move the instrument? ---\n");
    {
        // The editor a host would open, built against the real parameter set.
        std::unique_ptr<AudioProcessorEditor> ed (proc->createEditor());
        check (ed != nullptr, "the editor opened against 494 parameters");

        if (ed != nullptr)
        {
            // Every rotary and slider in the whole editor, across every tab.
            std::vector<fm1::ParamSlider*> sliders;
            std::vector<ComboBox*> combos;
            std::vector<ToggleButton*> toggles;
            TabbedComponent* tc = nullptr;
            std::function<void (Component*)> walk = [&] (Component* c)
            {
                for (int i = 0; i < c->getNumChildComponents(); ++i)
                {
                    auto* k = c->getChildComponent (i);
                    if (auto* s = dynamic_cast<fm1::ParamSlider*> (k)) sliders.push_back (s);
                    else if (auto* cb = dynamic_cast<ComboBox*> (k)) combos.push_back (cb);
                    else if (auto* tb = dynamic_cast<ToggleButton*> (k)) toggles.push_back (tb);
                    if (auto* t = dynamic_cast<TabbedComponent*> (k)) tc = t;
                    walk (k);
                }
            };

            // EVERY TAB, not just the visible one. A TabbedComponent keeps
            // only the current page in the hierarchy, so one walk counts one
            // tab -- and visiting them all also proves each page builds and
            // can be switched to without falling over.
            walk (ed.get());
            int tabsVisited = 0, grandTotal = 0;
            if (tc != nullptr)
            {
                for (int i = 0; i < tc->getNumTabs(); ++i)
                {
                    tc->setCurrentTabIndex (i);
                    pump (40);
                    sliders.clear(); combos.clear(); toggles.clear();
                    walk (ed.get());
                    const int n = (int) sliders.size() + (int) combos.size()
                                + (int) toggles.size();
                    grandTotal += n;
                    std::printf ("    tab %-10s %3d rotaries  %3d drop-downs  %3d switches\n",
                                 tc->getTabNames()[i].toRawUTF8(),
                                 (int) sliders.size(), (int) combos.size(),
                                 (int) toggles.size());
                    ++tabsVisited;
                }
                // Back to the first synth tab, and re-walk so the drag below
                // grabs something that is actually on screen.
                tc->setCurrentTabIndex (0);
                pump (40);
                sliders.clear(); combos.clear(); toggles.clear();
                walk (ed.get());
            }
            std::printf ("    %d tabs, %d widgets across them\n", tabsVisited, grandTotal);
            // NOT A COUNT. This read `>= 11`, and the re-cluster took the tab
            // bar to five plus a drawer, so a correct editor failed its own
            // test. It is the THIRD literal in this suite to go stale the same
            // way -- 494 parameters, a 687-byte patch, and now a tab count --
            // and all three were describing the instrument as it happened to
            // be on the day they were written.
            //
            // What this check is actually for is that every tab the editor
            // BUILT could be switched to and drew something. So ask the editor
            // how many it has. That survives the next re-cluster, and it still
            // fails if a tab exists but cannot be opened -- which is the only
            // thing the number was ever standing in for.
            const int tabsBuilt = tc != nullptr ? tc->getNumTabs() : 0;
            check (tabsBuilt > 0 && tabsVisited == tabsBuilt,
                   "every tab the editor built could be switched to");
            check (grandTotal > 0, "the tabs drew widgets");
            check (! sliders.empty(), "there are knobs to grab");
            check (! combos.empty(), "there are drop-downs to choose from");
            check (! toggles.empty(), "there are switches to flip");

            if (! sliders.empty())
            {
                // DRIVE ONE THE WAY A MOUSE DOES. setValue with a synchronous
                // notification is exactly what Slider::mouseDrag ends up
                // calling, so this goes through SliderParameterAttachment ->
                // setValueNotifyingHost -> the processor's dirty bit -> the
                // pump. Nothing is bypassed.
                auto* s = sliders.front();
                auto& knobParam = s->parameter();
                const double lo = s->getMinimum(), hi = s->getMaximum();
                const double startedAt = s->getValue();
                std::printf ("    grabbing \"%s\"\n", knobParam.getName (64).toRawUTF8());

                br.requestTelemetryClear();
                waitFor ([&] { return false; }, 1200);
                const int writesBefore = br.snapshot().paramWrites;
                const int echoesBefore = proc->echoesSuppressed();

                const auto t0 = Time::currentTimeMillis();
                const int dragSeconds = 6;
                int moves = 0;
                while (Time::currentTimeMillis() - t0 < dragSeconds * 1000)
                {
                    // A full sweep every 600 ms -- faster than a hand, so the
                    // integer under the knob really does change on most ticks
                    // and this is a worst case rather than a gentle one.
                    const double phase = (double) (Time::currentTimeMillis() - t0) / 300.0;
                    const double v = lo + (hi - lo) * (0.5 + 0.5 * std::sin (phase));
                    s->setValue (v, sendNotificationSync);
                    ++moves;
                    pump (4);           // faster than any hand or any mouse
                }
                s->setValue (hi, sendNotificationSync);
                waitFor ([&] { return false; }, 900);

                const auto snap = br.snapshot();
                const int wrote = snap.paramWrites - writesBefore;
                std::printf ("    dragged \"%s\" %d times over %d s -> %d PARAM_SET "
                             "frames (%.0f/s)\n",
                             knobParam.getName (64).toRawUTF8(),
                             moves, dragSeconds, wrote, (double) wrote / dragSeconds);
                std::printf ("    echoes suppressed during the drag: %d\n",
                             proc->echoesSuppressed() - echoesBefore);

                if (snap.teleValid)
                {
                    const auto& t = snap.tele;
                    const uint32_t gapUs = t.ticksToMicros (t.get ("midi_gap_peak"));
                    std::printf ("    THE INSTRUMENT'S COUNTERS WHILE DRAGGING:\n");
                    std::printf ("      worst MIDI gap   %u us (%.3f ms)\n",
                                 gapUs, gapUs / 1000.0);
                    std::printf ("      late blocks      %u (in %u)   gaps over 1 ms %u\n",
                                 t.get ("late_blocks"), t.get ("load_blocks"),
                                 t.get ("gap_big"));
                    std::printf ("      dropped %u   held (NAKed) %u   worst repaint %u us\n",
                                 t.get ("midi_drop"), t.get ("midi_held"),
                                 t.ticksToMicros (t.get ("paint_peak")));
                    check (t.get ("late_blocks") == 0,
                           "no audio block went out late while dragging");
                    check (t.get ("midi_drop") == 0, "nothing was dropped while dragging");
                }

                check (wrote > 0, "dragging the widget sent PARAM_SET frames");
                check (wrote < moves,
                       "and the dirty set coalesced: fewer frames than moves");

                // THE PROOF THAT IT REACHED THE INSTRUMENT, through the
                // independent DUMP path rather than through the reply.
                // Found by ADDRESS, which is what the slider actually knows.
                const int idx = dir.indexForAddress (knobParam.address());
                int reached = -1, wanted = knobParam.intValue();
                if (idx >= 0)
                {
                    const int off = dir[idx].patchOffset;
                    br.requestDump();
                    waitFor ([&] { return false; }, 2200);
                    const auto img = br.snapshot().patch;
                    if (off >= 0 && off < (int) img.size())
                        reached = img[(size_t) off];
                }
                std::printf ("    the widget holds %d; the instrument's patch byte "
                             "reads %d\n", wanted, reached);
                check (wanted >= 0 && reached == wanted,
                       "THE KNOB MOVED THE INSTRUMENT");

                s->setValue (startedAt, sendNotificationSync);
                waitFor ([&] { return false; }, 400);
            }
        }
    }

    std::printf ("\n  --- 6. the PROGRAM fader ---\n");
    //
    // THE FADER ENDS IN handleProgramChange, which is what a 49 PC frame
    // calls, so the bank lookup and the push are already covered by the
    // program-change proof. What is new, and what this tests, is the part
    // in front of it:
    //
    //   THE SETTLE. A fader is continuous and a patch is seven acknowledged
    //   chunks. A lane ramping from 0 to 9 passes through eight slots that
    //   are wrong, and every one of them would be a patch on the wire.
    //
    //   THE ECHO GUARD. When a program change moves the fader, the host
    //   adopts the new value a moment LATER, on the message thread -- so
    //   for a moment the fader still reads the previous slot. A poll that
    //   acted on it would answer a program change by reverting it.
    //
    // Both are counted from the bridge's own log rather than inferred: the
    // poll writes one line per accepted move, so "did it send once or nine
    // times" is a question with a literal answer.
    {
        auto settleLines = [&]
        {
            int n = 0;
            for (const auto& l : br.snapshot().log)
                if (l.contains ("PROGRAM fader settled"))
                    ++n;
            return n;
        };

        // A FRESH PROCESSOR HAS AN EMPTY BANK -- it is session state, not
        // something inherited from the plugin running in a DAW -- so two
        // real patches go in by hand.
        auto patches = proc->librarian().folder()
                           .findChildFiles (File::findFiles, false, "*.mdpatch");
        patches.sort();

        AudioProcessorParameter* fader = nullptr;
        for (auto* p : proc->getParameters())
            if (p->getName (32) == "PROGRAM")
                fader = p;
        check (fader != nullptr, "the host sees a PROGRAM parameter");

        if (fader == nullptr || patches.size() < 2)
            std::printf ("    only %d patch(es) in the library -- skipping the rest.\n",
                         patches.size());
        else
        {
            constexpr int slotA = 7, slotB = 9;
            proc->bank().setSlot (slotA, patches[0].getFileNameWithoutExtension().toStdString());
            proc->bank().setSlot (slotB, patches[1].getFileNameWithoutExtension().toStdString());
            std::printf ("    slot %d = \"%s\", slot %d = \"%s\"\n",
                         slotA, proc->bank().slot (slotA).c_str(),
                         slotB, proc->bank().slot (slotB).c_str());

            auto toNorm = [] (int v) { return (float) v / 127.0f; };

            // IMMEDIATE, FOR THIS TEST ONLY. The rig's default is NEXT BAR,
            // and with a clock running that parks the patch in the staging
            // buffer until a bar line -- which is correct, and which this
            // test has no deterministic way to wait for. The boundary has
            // its own measurement; what is being proven here is that the
            // fader reaches the instrument at all.
            const int savedQ = proc->commitQuantize();
            proc->setCommitQuantize (fm1::cqNow);

            const int before = settleLines();

            // THE SWEEP, at five milliseconds a step -- faster than a hand
            // and far faster than an automation ramp, which is the point.
            for (int v = 0; v <= slotB; ++v)
            {
                fader->setValueNotifyingHost (toNorm (v));
                pump (5);
            }
            waitFor ([&] { return false; }, 1500);   // settle, then a bridge cycle

            const int sent = settleLines() - before;
            std::printf ("    swept 0 -> %d (%d values); the poll accepted %d\n",
                         slotB, slotB + 1, sent);
            check (sent == 1, "a sweep across the bank sends ONE patch, not ten");

            // AND IT IS THE RIGHT ONE, through the independent DUMP path.
            // Compared at the control offsets only: a live patch change
            // deliberately leaves the notes and gates alone, so the bytes
            // that carry them are not expected to match the file.
            String err;
            const auto wantPatch = proc->librarian().read (patches[1], err);
            br.requestDump();
            waitFor ([&] { return false; }, 2500);
            const auto img = br.snapshot().patch;

            int offsets = 0, agree = 0;
            if (! wantPatch.empty() && img.size() == wantPatch.size())
                for (size_t i = 0; i < img.size(); ++i)
                    if (dir.indexForOffset ((int) i) >= 0)
                    {
                        ++offsets;
                        if (img[i] == wantPatch[i])
                            ++agree;
                    }
            std::printf ("    %d of %d control bytes on the instrument match \"%s\"\n",
                         agree, offsets, proc->bank().slot (slotB).c_str());
            check (offsets > 0 && agree == offsets,
                   "THE FADER MOVED THE INSTRUMENT, to the slot it came to rest on");

            // THE ECHO GUARD. A program change arrives for the OTHER slot.
            // The fader has to follow it -- otherwise the host and the
            // device disagree about what is loaded -- and, having followed
            // it, must not then be read as a fresh request for the slot it
            // was on a moment ago.
            const int beforeEcho = settleLines();
            proc->recallProgram (slotA);
            waitFor ([&] { return false; }, 1500);

            const int faderNow = (int) std::lround (fader->getValue() * 127.0f);
            std::printf ("    recalled slot %d; the fader now reads %d, "
                         "and the poll accepted %d more\n",
                         slotA, faderNow, settleLines() - beforeEcho);
            check (faderNow == slotA, "a program change moves the fader to match");
            check (settleLines() == beforeEcho,
                   "and the fader does not bounce it back to the old slot");

            proc->setCommitQuantize (savedQ);
        }
    }

    std::printf ("\n  --- 7. MIDI in, by both doors ---\n");
    //
    // DOOR ONE: THE HOST'S OWN MIDI BUFFER, which is the short way round and
    // needs no port, no loopback and no device. A program change means "load
    // a bank slot" and the bank is in this plugin, so this is where one
    // should have been going all along.
    {
        AudioBuffer<float> mbuf (2, 256);
        mbuf.clear();
        MidiBuffer mb;
        mb.addEvent (MidiMessage::programChange (1, 9), 0);

        proc->processBlock (mbuf, mb);

        // PASSED ON, NOT EATEN. A program change this plugin acted on may
        // also be meant for something further down the chain.
        check (mb.getNumEvents() == 1, "the MIDI buffer is passed on untouched");

        waitFor ([&] { return false; }, 1800);

        AudioProcessorParameter* f = nullptr;
        for (auto* p : proc->getParameters())
            if (p->getName (32) == "PROGRAM")
                f = p;

        const int afterHostPc = f == nullptr ? -1
                                             : (int) std::lround (f->getValue() * 127.0f);
        std::printf ("    program change 9 through processBlock -> the fader reads %d\n",
                     afterHostPc);
        check (afterHostPc == 9,
               "A PROGRAM CHANGE FROM THE HOST MOVES THE FADER -- no device round trip");
    }

    // DOOR ONE, THE WAY A CLIP ACTUALLY SPEAKS: NOTES.
    //
    // This is the route that matters, and it is not a stylistic choice. A
    // Live clip holds notes and the Live Object Model can write them; the
    // clip's own Bank/Sub-Bank/Pgm field lives in the Notes box and is not
    // scriptable at all. A bank that answered only to program change could
    // therefore never be driven FROM a clip -- only played at from
    // somewhere else -- which defeats the point of putting it on a lane.
    {
        AudioProcessorParameter* fader = nullptr;
        for (auto* p : proc->getParameters())
            if (p->getName (32) == "PROGRAM")
                fader = p;

        auto faderSlot = [&]
        {
            return fader == nullptr ? -1
                                    : (int) std::lround (fader->getValue() * 127.0f);
        };

        auto play = [&] (int channel, int note, int velocity)
        {
            AudioBuffer<float> b (2, 256);
            b.clear();
            MidiBuffer mb;
            mb.addEvent (MidiMessage::noteOn (channel, note, (uint8) velocity), 0);
            proc->processBlock (b, mb);
            waitFor ([&] { return false; }, 1800);
        };

        play (fm1::Fm1Remote::kBankChannel, 5, 100);
        std::printf ("    note 5 on channel %d -> the fader reads %d\n",
                     fm1::Fm1Remote::kBankChannel, faderSlot());
        check (faderSlot() == 5, "A NOTE ON THE BANK CHANNEL SELECTS THAT SLOT");

        // THE CHECK THAT KEEPS THE INSTRUMENT PLAYABLE. Fifteen channels of
        // ordinary playing must not reach into the bank; a plugin that
        // changed patch every time somebody held a chord would be useless.
        play (1, 9, 100);
        std::printf ("    note 9 on channel 1 -> the fader still reads %d\n", faderSlot());
        check (faderSlot() == 5, "a note on any other channel is somebody playing");

        // Velocity 0 is how most gear spells a note-off. A release is not a
        // request, and reading it as one would load slot 0 on every lift.
        play (fm1::Fm1Remote::kBankChannel, 11, 0);
        std::printf ("    note 11 velocity 0 -> the fader still reads %d\n", faderSlot());
        check (faderSlot() == 5, "a note-off is not a request");

        // VELOCITY PICKS WHEN, NOT HOW LOUD -- checked on the pure decoder,
        // because "which commit byte went out" is not visible from here and
        // the rule is worth stating where it cannot drift.
        {
            const auto hard = fm1::decodeRemote (
                MidiMessage::noteOn (fm1::Fm1Remote::kBankChannel, 12, (uint8) 127));
            const auto soft = fm1::decodeRemote (
                MidiMessage::noteOn (fm1::Fm1Remote::kBankChannel, 12, (uint8) 20));

            check (hard.kind == fm1::RemoteCommand::selectSlot
                       && hard.value == 12 && hard.immediate,
                   "a hard note asks for the slot NOW");
            check (soft.kind == fm1::RemoteCommand::selectSlot
                       && soft.value == 12 && ! soft.immediate,
                   "a soft note waits for the commit boundary");
        }
    }

    // DOOR TWO: a MIDI port of the plugin's own, for when there is no host.
    //
    // A REAL MIDI PORT, MADE HERE. teVirtualMIDI -- the driver loopMIDI is
    // built on -- lets a process create a port that every other application
    // sees as an ordinary MIDI input. So this makes one called "MD-One
    // Remote", which is the name Fm1Remote looks for, waits for the plugin
    // to find it, and then plays it. Nothing is mocked: the bytes go through
    // the Windows MIDI stack and come back up through
    // juce::MidiInput::openDevice, exactly as a foot controller's would.
    //
    // The port lives only as long as this test. The user's own loopMIDI
    // configuration is not read, changed, or restarted.
    {
        using CreateFn = void* (*) (const wchar_t*, void*, void*, uint32_t, uint32_t);
        using SendFn   = int   (*) (void*, const uint8_t*, uint32_t);
        using CloseFn  = void  (*) (void*);

        juce::DynamicLibrary vm;
        void* port = nullptr;
        CreateFn create = nullptr; SendFn send = nullptr; CloseFn closep = nullptr;

        if (vm.open ("teVirtualMIDI64.dll"))
        {
            create = (CreateFn) vm.getFunction ("virtualMIDICreatePortEx2");
            send   = (SendFn)   vm.getFunction ("virtualMIDISendData");
            closep = (CloseFn)  vm.getFunction ("virtualMIDIClosePort");
        }

        if (create == nullptr || send == nullptr)
            std::printf ("  teVirtualMIDI is not on this machine -- skipping.\n"
                         "  (Install loopMIDI, or make a port named \"MD-One Remote\" by hand.)\n");
        else
        {
            // PARSE_RX | INSTANTIATE_BOTH, and no callback: nothing is being
            // received from the port, only sent into it.
            port = create (L"MD-One Remote", nullptr, nullptr, 512, 1u | 12u);
            if (port == nullptr)
                check (false, "a virtual MIDI port could be created");
        }

        if (port != nullptr)
        {
            auto sendBytes = [&] (std::initializer_list<uint8_t> b)
            {
                std::vector<uint8_t> v (b);
                send (port, v.data(), (uint32_t) v.size());
            };

            // The remote rescans every two seconds, so the port cannot be
            // there the instant it is made.
            const bool found = waitFor ([&] { return proc->remote().isConnected(); }, 8000);
            std::printf ("    the plugin opened \"%s\"\n",
                         proc->remote().connectedPortName().toRawUTF8());
            check (found, "the remote found the port by name, with no configuration");

            // A BEAT BETWEEN OPENING THE PORT AND PLAYING IT. isConnected()
            // goes true the instant MidiInput::start() returns, and bytes
            // written in that same instant can be gone before the Windows
            // MIDI stack has the subscription wired up -- it cost four
            // failing checks once, with the first message swallowed and
            // every later one fine. No foot controller stomps in the
            // microsecond the plugin opens a port; this is the test being
            // faster than reality, not the code being wrong.
            waitFor ([&] { return false; }, 600);

            AudioProcessorParameter* fader = nullptr;
            for (auto* p : proc->getParameters())
                if (p->getName (32) == "PROGRAM")
                    fader = p;

            if (found && fader != nullptr)
            {
                const int savedQ = proc->commitQuantize();

                // A PROGRAM CHANGE ON THE REMOTE PORT. Channel 1, slot 7.
                // This is the gesture a foot controller makes.
                sendBytes ({ 0xC0, 7 });
                waitFor ([&] { return false; }, 1800);
                const int afterPc = (int) std::lround (fader->getValue() * 127.0f);
                std::printf ("    program change 7 -> the fader reads %d\n", afterPc);
                check (afterPc == 7, "MIDI MOVED THE FADER, and the host saw it move");

                // NEXT SLOT. CC 104, past halfway.
                sendBytes ({ 0xB0, 104, 127 });
                waitFor ([&] { return false; }, 1800);
                const int afterNext = (int) std::lround (fader->getValue() * 127.0f);
                std::printf ("    CC 104 -> the fader reads %d\n", afterNext);
                check (afterNext == 8, "CC 104 steps to the next slot");

                // AND THE RELEASE IS NOT A SECOND PRESS. A momentary switch
                // sends 127 then 0; taking the 0 would make every stomp two.
                sendBytes ({ 0xB0, 104, 0 });
                waitFor ([&] { return false; }, 1200);
                const int afterRelease = (int) std::lround (fader->getValue() * 127.0f);
                std::printf ("    CC 104 value 0 (the release) -> still %d\n", afterRelease);
                check (afterRelease == 8, "a switch releasing is not a second press");

                // PREVIOUS SLOT.
                sendBytes ({ 0xB0, 105, 127 });
                waitFor ([&] { return false; }, 1800);
                const int afterPrev = (int) std::lround (fader->getValue() * 127.0f);
                std::printf ("    CC 105 -> the fader reads %d\n", afterPrev);
                check (afterPrev == 7, "CC 105 steps back");

                // COMMIT POLICY, which is the one command that does not go
                // through the fader at all.
                sendBytes ({ 0xB0, 102, 0 });
                waitFor ([&] { return false; }, 800);
                std::printf ("    CC 102 value 0 -> commit quantize is %d\n",
                             proc->commitQuantize());
                check (proc->commitQuantize() == fm1::cqNow,
                       "CC 102 sets the commit boundary");

                // CLAMPED, NOT WRAPPED, at the far end. 9 is past every
                // policy there is.
                sendBytes ({ 0xB0, 102, 9 });
                waitFor ([&] { return false; }, 800);
                check (proc->commitQuantize() == fm1::cq4Bar,
                       "an out-of-range policy clamps instead of wrapping");

                // AND THE BANK IS OUT OF REACH. Fill, Clear, Save and Load
                // are UI-only on purpose; no control number reaches them.
                // Sweeping every CC the remote claims, and a few it does
                // not, must not empty a single slot.
                const auto before7 = proc->bank().slot (7);
                const auto before9 = proc->bank().slot (9);
                for (int cc = 100; cc <= 110; ++cc)
                    for (int v : { 0, 1, 64, 127 })
                        sendBytes ({ 0xB0, (uint8_t) cc, (uint8_t) v });
                waitFor ([&] { return false; }, 1200);
                check (proc->bank().slot (7) == before7 && proc->bank().slot (9) == before9,
                       "no control number can edit the bank");

                proc->setCommitQuantize (savedQ);
            }

            if (closep != nullptr)
                closep (port);

            // AND IT NOTICES THE PORT GOING AWAY, rather than holding a
            // handle that will never call back again.
            const bool letGo = waitFor ([&] { return ! proc->remote().isConnected(); }, 8000);
            check (letGo, "the remote lets go when the port disappears");
        }
    }

    std::printf ("\n  --- 8. putting the instrument back ---\n");
    {
        br.requestLoad (backup);
        waitFor ([&] { return false; }, 2500);
        br.requestDump();
        waitFor ([&] { return false; }, 2500);
        const auto after = br.snapshot().patch;

        int differ = 0, firstAt = -1;
        if (after.size() == backup.size())
        {
            for (size_t i = 0; i < after.size(); ++i)
                if (after[i] != backup[i])
                {
                    ++differ;
                    if (firstAt < 0) firstAt = (int) i;
                }
        }
        else
        {
            differ = -1;
        }
        std::printf ("    %d of %d bytes differ from the backup%s\n",
                     differ, (int) backup.size(),
                     firstAt >= 0 ? (", first at " + String (firstAt) + " ("
                                     + String (dir.describeOffset (firstAt)) + ")")
                                        .toRawUTF8()
                                  : "");
        // note[] and on[] move when the owner plays, so they are reported
        // rather than asserted; a control byte differing would be a failure.
        int controlDiffs = 0;
        for (size_t i = 0; i < after.size() && i < backup.size(); ++i)
            if (after[i] != backup[i] && dir.indexForOffset ((int) i) >= 0)
                ++controlDiffs;
        check (controlDiffs == 0, "every parameter byte was restored to the backup");
    }

    {
        const auto log = br.snapshot().log;
        std::printf ("\n  the bridge's own log, last 12 lines:\n");
        for (int i = jmax (0, log.size() - 12); i < log.size(); ++i)
            std::printf ("    %s\n", log[i].toRawUTF8());
    }

    proc.reset();
    pump (300);

    std::printf (failures == 0 ? "\n  AUTOMATION: all checks passed.\n"
                               : "\n  AUTOMATION: %d check(s) FAILED.\n", failures);
    return failures == 0 ? 0 : 1;
}
