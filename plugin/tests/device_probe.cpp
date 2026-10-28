// SPDX-License-Identifier: GPL-3.0-only
//
// The transport, against the real instrument, with no plugin around it.
//
// Runs the same Fm1Bridge the plugin runs and prints what it saw: the ports it
// found, how the handshake went, the patch it mirrored, every change the
// device pushed and one telemetry frame. Reads only -- HELLO, DUMP, SUBSCRIBE,
// TELEMETRY. It writes nothing and never touches flash.
//
//   mdone_device_probe [seconds]

#include "../src/Fm1Bridge.h"
#include "../src/Fm1Layout.h"
#include "../src/Fm1Librarian.h"

#include <juce_events/juce_events.h>

#include <cstring>

using namespace juce;

int main (int argc, char** argv)
{
    const ScopedJuceInitialiser_GUI juceInit;
    const int seconds = argc > 1 ? jmax (2, String (argv[1]).getIntValue()) : 8;

    std::printf ("  MIDI inputs:\n");
    for (const auto& d : MidiInput::getAvailableDevices())
        std::printf ("    %s\n", d.name.toRawUTF8());
    std::printf ("  MIDI outputs:\n");
    for (const auto& d : MidiOutput::getAvailableDevices())
        std::printf ("    %s\n", d.name.toRawUTF8());

    fm1::Fm1Bridge bridge;
    bridge.setTelemetryIntervalMs (1000);
    bridge.startBridge();

    const auto end = Time::currentTimeMillis() + seconds * 1000;
    fm1::Fm1Bridge::Status last = fm1::Fm1Bridge::Status::stopped;
    while (Time::currentTimeMillis() < end)
    {
        Thread::sleep (200);
        const auto s = bridge.snapshot();
        if (s.status != last)
        {
            std::printf ("  [%s] %s\n", fm1::statusText (s.status).toRawUTF8(),
                         s.detail.toRawUTF8());
            last = s.status;
        }
    }

    const auto s = bridge.snapshot();
    std::printf ("\n  status      %s\n", fm1::statusText (s.status).toRawUTF8());
    std::printf ("  detail      %s\n", s.detail.toRawUTF8());
    std::printf ("  port        %s\n", s.portName.toRawUTF8());
    std::printf ("  frames      %d in / %d out\n", s.framesIn, s.framesOut);

    if (s.info.valid)
    {
        std::printf ("  INFO        proto %d, magic 0x%02X, %d voices x %d params, "
                     "%d globals, %d bytes\n",
                     s.info.proto, s.info.magic, s.info.voices, s.info.params,
                     s.info.globals, s.info.bytes);
        std::printf ("  address     %s\n",
                     s.info.speaksParameterAddress()
                         ? String ("the device offers DESCRIBE over "
                                   + String (s.info.blocks)
                                   + " blocks -- not walked yet, see "
                                     "ParameterDirectory::buildFromDescriptors").toRawUTF8()
                         : "this firmware has no parameter address; "
                           "positional names only");
    }

    {
        const auto d = bridge.directory();
        if (d.isAuthoritative())
        {
            int dynamic = 0, inert = 0, withFine = 0, maxSteps = 0, minSteps = 999;
            for (const auto& e : d.all())
            {
                if (e.isDynamic()) ++dynamic;
                if (e.isInert()) ++inert;
                if (e.fineOffset >= 0) ++withFine;
                maxSteps = jmax (maxSteps, e.numSteps());
                minSteps = jmin (minSteps, e.numSteps());
            }
            std::printf ("  descriptors %d controls over %d blocks, %d bytes of records\n",
                         d.size(), (int) d.blocks().size(), (int) d.rawStream().size());
            std::printf ("              %d dynamic (%d of them inert), %d carry a Q8 "
                         "fraction, steps %d..%d\n",
                         dynamic, inert, withFine, minSteps, maxSteps);
            std::printf ("              patch image: ");
            for (const char* f : { "magic", "note", "on", "p", "g", "fine" })
                if (const auto* fd = d.field (f))
                    std::printf ("%s %d/%d  ", f, fd->offset, fd->length);
            std::printf ("\n");
            for (const auto& b : d.blocks())
                std::printf ("              block %-8s id %2d  %2d inst x %2d ctl%s\n",
                             b.name.c_str(), b.id, b.ninst, b.nctl,
                             b.hasDynamicControls ? "   (dynamic labels)" : "");
            // THE ARRANGEMENT, against the real instrument. The selftest
            // checks the rules against a synthetic block table; this checks
            // them against the one the device actually has, which is the only
            // way a firmware that grew a control shows up as drift.
            fm1::Layout lay;
            lay.build (d);
            std::printf ("  layout      %d tabs, %d control(s) matched no rule\n",
                         (int) lay.tabs().size(), lay.unplacedCount());
            for (const auto& t : lay.tabs())
            {
                int n = 0;
                juce::StringArray gs;
                for (const auto& g : t.groups)
                {
                    n += (int) g.entries.size();
                    gs.add (String (g.name.empty() ? "(rows)" : g.name) + " "
                            + String ((int) g.entries.size()));
                }
                std::printf ("              %-8s %3d  %s%s%s\n",
                             t.name.c_str(), n,
                             t.perVoice ? "[voice] " : "",
                             t.sharedInstance ? (t.instanceNoun + " 1..x  ").c_str()
                                              : (t.isMatrix ? "[matrix] " : ""),
                             gs.joinIntoString (", ").toRawUTF8());
            }

            // THE ENUMERATION LABELS. Without them a modulation matrix is a
            // wall of numbers; with them it says what it routes.
            std::printf ("  labels      %d set(s), %d of %d controls labelled\n",
                         (int) d.enumSets().size(), d.labelledControlCount(), d.size());
            for (const auto& kv : d.enumSets())
            {
                juce::StringArray sample;
                for (size_t i = 0; i < kv.second.names.size() && sample.size() < 6; ++i)
                    sample.add (kv.second.names[i]);
                std::printf ("              set %2d  %3d member(s)%s  %s%s\n",
                             kv.first, (int) kv.second.names.size(),
                             kv.second.dynamic ? "  DYNAMIC" : "         ",
                             sample.joinIntoString (", ").toRawUTF8(),
                             kv.second.names.size() > 6 ? ", ..." : "");
            }

            std::printf ("              first few, by address:\n");
            for (int i = 0; i < jmin (4, d.size()); ++i)
                std::printf ("                (%2d,%2d,%2d) %-7s %-22s max %3d  %d steps\n",
                             d[i].addr.block, d[i].addr.instance, d[i].addr.control,
                             fm1::paramStringId (d[i].addr).c_str(),
                             d[i].displayName().c_str(), d[i].maxValue, d[i].numSteps());
        }
        else
        {
            std::printf ("  descriptors none -- positional names only\n");
        }
    }

    if (s.patchValid)
    {
        std::printf ("  patch       %d bytes, magic 0x%02X, crc %04X\n",
                     (int) s.patch.size(), s.patch[0],
                     fm1::crc16 (s.patch.data(), s.patch.size()));
        const auto dir = bridge.directory();
        std::printf ("  directory   %d entries, %d of them automatable, "
                     "authoritative: %s\n",
                     dir.size(), dir.automatableCount(),
                     dir.isAuthoritative() ? "yes" : "no (positional names)");
    }

    std::printf ("  subscribed  %s, %d change bytes seen\n",
                 s.subscribed ? "yes" : "no", s.changesSeen);

    // The librarian, round-tripped through a real file. A .mdpatch is the 687
    // raw bytes and nothing else, so what comes back has to be identical to
    // what went in -- and fm1_bridge.py has to be able to read it.
    if (s.patchValid)
    {
        fm1::Librarian lib;
        lib.setFolder (File::getSpecialLocation (File::tempDirectory)
                           .getChildFile ("mdone-probe-library"));
        String err;
        const auto f = lib.store ("probe capture", s.patch, true, err);
        if (f == File())
        {
            std::printf ("  librarian   FAILED to store: %s\n", err.toRawUTF8());
        }
        else
        {
            const auto back = lib.read (f, err);
            const bool same = back.size() == s.patch.size()
                           && std::memcmp (back.data(), s.patch.data(), back.size()) == 0;
            std::printf ("  librarian   %s -> %d bytes, read back %s\n",
                         f.getFullPathName().toRawUTF8(), (int) back.size(),
                         same ? "identical" : "DIFFERENT");
            std::printf ("              folder lists %d patch(es); newest is \"%s\" "
                         "(%d bytes, magic 0x%02X)\n",
                         lib.items().size(),
                         lib.items().isEmpty() ? "" : lib.items().getReference (0).name.toRawUTF8(),
                         lib.items().isEmpty() ? 0 : lib.items().getReference (0).bytes,
                         lib.items().isEmpty() ? 0 : lib.items().getReference (0).magic);
            if (! same)
                return 1;
        }
    }

    if (s.teleValid)
    {
        const auto& t = s.tele;
        const uint32_t n = jmax (1u, t.get ("load_frames"));
        const int load = t.loadTenthsOfPercent (t.get ("load_ticks"), n);
        std::printf ("  telemetry   rev %d, %d-byte frame, up %d.%03d s\n",
                     t.rev, t.bodyLength, (int) (t.get ("uptime_ms") / 1000),
                     (int) (t.get ("uptime_ms") % 1000));
        std::printf ("              load %d.%d %%   peak block %d ticks   late blocks %d\n",
                     load / 10, load % 10, (int) t.get ("load_peak"),
                     (int) t.get ("late_blocks"));
        std::printf ("              worst MIDI gap %d us   gaps over 1 ms: %d\n",
                     (int) t.ticksToMicros (t.get ("midi_gap_peak")),
                     (int) t.get ("gap_big"));
        std::printf ("              MIDI rx %d / proc %d, dropped %d, held %d\n",
                     (int) t.get ("midi_rx"), (int) t.get ("midi_proc"),
                     (int) t.get ("midi_drop"), (int) t.get ("midi_held"));
        if (t.get ("gap_big"))
            std::printf ("              last gap: main loop in \"%s\", audio ISR \"%s\"\n",
                         fm1::mainLoopCrumb (t.get ("gap_where")) ? fm1::mainLoopCrumb (t.get ("gap_where")) : "?",
                         fm1::audioIsrCrumb (t.get ("gap_wisr")) ? fm1::audioIsrCrumb (t.get ("gap_wisr")) : "?");
    }

    std::printf ("\n  log:\n");
    for (const auto& l : s.log)
        std::printf ("    %s\n", l.toRawUTF8());

    if (! s.recentChanges.isEmpty())
    {
        std::printf ("\n  what moved on the device:\n");
        for (int i = jmax (0, s.recentChanges.size() - 20); i < s.recentChanges.size(); ++i)
            std::printf ("    %s\n", s.recentChanges[i].toRawUTF8());
    }

    bridge.stopBridge();
    return s.status == fm1::Fm1Bridge::Status::connected ? 0 : 1;
}
