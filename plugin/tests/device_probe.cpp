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
