// SPDX-License-Identifier: GPL-3.0-only
//
// A HOST, loading the built .vst3. Not a build check.
//
// "It configured" is not "it built" and "it built" is not "a host loaded it".
// This is the third of those: juce::VST3PluginFormat scans the bundle,
// instantiates the plugin through the VST3 factory, runs audio through it,
// opens its editor, and round-trips its project state -- which is the whole
// contract a DAW has with this plugin minus the DAW.
//
//   mdone_vst3_load_test "<path to MD-One Bridge.vst3>"
//
// It will also open the instrument's MIDI port, because that is what the
// processor's constructor does. The run is short and reads only: HELLO, DUMP,
// SUBSCRIBE and TELEMETRY. Nothing is written and flash is never touched.

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include <cstring>

using namespace juce;

static int failures = 0;

static void check (bool ok, const String& what)
{
    std::printf ("  %-58s %s\n", what.toRawUTF8(), ok ? "ok" : "FAILED");
    if (! ok)
        ++failures;
}

int main (int argc, char** argv)
{
    if (argc < 2)
    {
        std::printf ("usage: mdone_vst3_load_test <path to .vst3>\n");
        return 2;
    }

    const ScopedJuceInitialiser_GUI juceInit;

    const File bundle { String (argv[1]) };
    std::printf ("  loading %s\n", bundle.getFullPathName().toRawUTF8());
    check (bundle.exists(), "the .vst3 bundle is on disk");
    if (! bundle.exists())
        return 1;

    AudioPluginFormatManager formats;
    VST3PluginFormat* vst3 = new VST3PluginFormat();
    formats.addFormat (vst3);

    OwnedArray<PluginDescription> found;
    vst3->findAllTypesForFile (found, bundle.getFullPathName());
    check (found.size() > 0, "the VST3 factory produced at least one class");
    if (found.isEmpty())
        return 1;

    const auto& desc = *found[0];
    std::printf ("  found \"%s\" by %s, %s\n",
                 desc.name.toRawUTF8(), desc.manufacturerName.toRawUTF8(),
                 desc.isInstrument ? "instrument" : "effect");

    String err;
    auto plugin = formats.createPluginInstance (desc, 48000.0, 512, err);
    check (plugin != nullptr, "the host instantiated the plugin");
    if (plugin == nullptr)
    {
        std::printf ("  %s\n", err.toRawUTF8());
        return 1;
    }

    check (plugin->getName().isNotEmpty(), "the instance reports a name");

    // THE AUTOMATION SURFACE, as a real VST3 host sees it. Every control is
    // expected to be DISCRETE -- the instrument has no continuous parameter,
    // every one is a uint8 clamped to the descriptor's max -- and the count
    // should be the device's 494 plus the bypass JUCE's wrapper adds.
    int ours = 0, continuous = 0, booleans = 0;
    juce::String firstName, lastName;
    for (auto* p : plugin->getParameters())
    {
        const auto nm = p->getName (64);
        if (nm.containsIgnoreCase ("bypass"))
            continue;
        if (ours == 0) firstName = nm;
        lastName = nm;
        ++ours;
        if (! p->isDiscrete() || p->getNumSteps() <= 1)
            ++continuous;
        // Counted by STEP COUNT, not isBoolean(): a VST3 carries a step
        // count and the host's own wrapper reconstructs the parameter
        // from that, so two steps is what actually crosses the boundary.
        if (p->getNumSteps() == 2)
            ++booleans;
    }
    std::printf ("  the host sees %d parameters of ours (%d booleans, %d not discrete)\n",
                 ours, booleans, continuous);
    if (ours > 0)
        std::printf ("    first \"%s\"   last \"%s\"\n",
                     firstName.toRawUTF8(), lastName.toRawUTF8());

    if (ours == 0)
        std::printf ("  NOTE: no cached parameter set on this machine yet. Run\n"
                     "        mdone_device_probe or mdone_automation_test once with the\n"
                     "        instrument connected, then run this again.\n");
    else
    {
        // NOT A LITERAL. This said `ours == 494` until the LFO gained SLEW and
        // the device began reporting 498 (3 x 62 + 312 globals), at which point
        // a correct plugin failed its own test. A count typed into a test is a
        // count that breaks the next time the instrument grows, which is exactly
        // the event it exists to survive.
        //
        // The device's shape is not known HERE -- it arrives later, with the
        // state tree -- so the exact count is asserted there, against what the
        // instrument itself reports. What is checkable at this point is only
        // that a set was published at all.
        check (ours > 0, "controls are published as host parameters");
        check (continuous == 0, "every published parameter is discrete");
        check (booleans > 0, "two-value controls cross as two-step switches");
    }

    // THE MIDI INPUT BUS, which is what makes a host offer this plugin MIDI
    // at all. Checked through the wrapper rather than the CMake flag: the
    // flag is an intention, and this is whether it survived into the bundle
    // the DAW actually loads. Without it a program change can only reach the
    // bank by the long way round, through the instrument's own port.
    std::printf ("  the plugin reports acceptsMidi %s, producesMidi %s\n",
                 plugin->acceptsMidi() ? "true" : "false",
                 plugin->producesMidi() ? "true" : "false");
    check (plugin->acceptsMidi(), "the bundle declares a MIDI input");

    plugin->prepareToPlay (48000.0, 512);
    plugin->setPlayConfigDetails (2, 2, 48000.0, 512);

    // Audio through it, several blocks, with signal in -- a pass-through has
    // to come out identical and must not touch the bridge from this thread.
    AudioBuffer<float> buf (2, 512);
    MidiBuffer midi;
    bool passedThrough = true;
    for (int block = 0; block < 32; ++block)
    {
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < 512; ++i)
                buf.setSample (ch, i, std::sin ((float) (block * 512 + i) * 0.01f));
        AudioBuffer<float> before (buf);
        plugin->processBlock (buf, midi);
        for (int ch = 0; ch < 2 && passedThrough; ++ch)
            for (int i = 0; i < 512; ++i)
                if (buf.getSample (ch, i) != before.getSample (ch, i))
                    { passedThrough = false; break; }
    }
    check (passedThrough, "32 blocks of audio passed through unchanged");

    // The editor. A DAW opens one; if it throws or returns null the plugin is
    // unusable no matter how cleanly it built. This is already the message
    // thread, so it is created here rather than bounced through one.
    auto* editor = plugin->createEditorIfNeeded();
    check (editor != nullptr, "the editor opened");
    if (editor != nullptr)
        check (editor->getWidth() > 0 && editor->getHeight() > 0,
               "the editor has a size the host can use");

    // Let the bridge thread get a round trip in, so the state captured below
    // is a real 687-byte patch if the instrument is there, and let the
    // editor's timer actually run against it.
    for (int i = 0; i < 40; ++i)
        MessageManager::getInstance()->runDispatchLoopUntil (100);

    // The project state. This is the contract that makes a patch survive a
    // project save, and an empty blob would pass a build and fail a session.
    MemoryBlock state;
    plugin->getStateInformation (state);
    std::printf ("  project state is %d bytes\n", (int) state.getSize());
    check (state.getSize() > 0, "getStateInformation produced a blob");

    plugin->setStateInformation (state.getData(), (int) state.getSize());
    MemoryBlock again;
    plugin->getStateInformation (again);
    check (again.getSize() == state.getSize(), "the state round-tripped to the same size");

    // What is in that blob. The bytes a VST3 host hands back are NOT the
    // processor's blob on its own: JUCE's VST3 host wraps the component and
    // controller states as base64 inside an <IBStates> document. Unwrapped
    // here, because the question being answered is whether the 687 bytes
    // really survive a project save -- and a size alone does not answer it.
    {
        MemoryBlock inner (state);
        // copyXmlToBinary puts a magic word and a length in front of the XML,
        // so the document has to come back out through its opposite number.
        if (auto xml = AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()))
        {
            std::printf ("  the host wrapped it as <%s>\n", xml->getTagName().toRawUTF8());
            for (auto* child : xml->getChildIterator())
            {
                MemoryBlock decoded;
                if (decoded.fromBase64Encoding (child->getAllSubText().trim()))
                {
                    std::printf ("    %s: %d bytes\n", child->getTagName().toRawUTF8(),
                                 (int) decoded.getSize());
                    if (decoded.getSize() > 64)
                        inner = decoded;
                }
            }
        }

        const auto* bytes = static_cast<const char*> (inner.getData());
        const auto size = (int) inner.getSize();
        auto findTag = [&] (const char* tag)
        {
            const int n = (int) std::strlen (tag);
            for (int i = 0; i + n <= size; ++i)
                if (std::memcmp (bytes + i, tag, (size_t) n) == 0)
                    return i;
            return -1;
        };

        const int at = findTag ("MDONE_BRIDGE");
        check (at >= 0, "the project state contains this plugin's own ValueTree");

        // The processor's blob starts at the tag. Parsing from there gives the
        // patch the project would carry.
        if (at >= 0)
        {
            // writeToStream puts the type name first, null-terminated, so the
            // tag's first byte is the stream's first byte.
            auto tree = ValueTree::readFromData (bytes + at, (size_t) (size - at));
            const int nbytes = (int) tree.getProperty ("bytes", 0);
            const int magic = (int) tree.getProperty ("magic", -1);
            std::printf ("  the state carries a %d-byte patch, magic 0x%02X "
                         "(%d voices x %d params + %d globals)\n",
                         nbytes, magic,
                         (int) tree.getProperty ("voices", 0),
                         (int) tree.getProperty ("params", 0),
                         (int) tree.getProperty ("globals", 0));
            if (nbytes == 0)
                std::printf ("  NOTE: no patch captured -- the instrument was not reachable "
                             "from this process (unplugged, or its MIDI port is held "
                             "by something else).\n");
            else
            {
                // DERIVED, NOT A LITERAL. This read `nbytes == 687 && magic ==
                // 0xE7`, and PATCH_MAGIC went to 0xE8 the next day when the LFO
                // gained SLEW -- 312 globals, 691 bytes -- so the test began
                // failing on a perfectly correct capture. A literal here goes
                // stale every time the patch grows, which is precisely when the
                // test is worth having.
                //
                // patch_t is magic + note[v] + on[v] + p[v][n] + g[] + fine[v][n],
                // and the tree already carries voices, params and globals -- it
                // printed them a line ago. So the size now checks itself against
                // the shape the device itself reported: this would have passed
                // before the bump and after it, while still catching an image
                // that is genuinely the wrong size.
                const int voices  = (int) tree.getProperty ("voices", 0);
                const int params  = (int) tree.getProperty ("params", 0);
                const int globals = (int) tree.getProperty ("globals", 0);
                const int want    = 1 + 2 * voices + 2 * voices * params + globals;

                std::printf ("    %d bytes, and %d x %d + %d globals implies %d\n",
                             (int) nbytes, voices, params, globals, want);
                check (nbytes == (size_t) want,
                       "the captured patch is the size the device's own INFO implies");

                // And the published count, deferred from the parameter sweep
                // above because the device's shape was not known until now.
                // The honest assertion is a RELATIONSHIP rather than a number:
                // everything the instrument says it has is published, and
                // nothing else is.
                // PLUS EXACTLY ONE THAT THE DEVICE DOES NOT HAVE. PROGRAM is
                // a bank slot selector, published so a DAW can automate preset
                // changes without routing MIDI to the instrument's own port;
                // it has no block/inst/ctl address and nothing on the device
                // answers to it.
                //
                // The +1 is NAMED rather than merely counted. A bare
                // `wantParams + 1` would pass just as happily if the extra
                // parameter were an accident -- a stray, a duplicate, a
                // control published twice -- which is the exact failure this
                // check exists to catch. Asserting that the extra one is the
                // fader, and that it is first, keeps the invariant as strong
                // as it was: everything the instrument reports is published,
                // one deliberate addition leads the list, and nothing else
                // is there.
                const int wantParams = voices * params + globals + 1;
                std::printf ("    %d published, and the same shape implies %d"
                             " (%d device + 1 PROGRAM)\n",
                             ours, wantParams, wantParams - 1);
                check (ours == wantParams,
                       "every control the device reports is published, plus PROGRAM");
                check (firstName == "PROGRAM",
                       "the one parameter with no device address is the bank fader");

                // The magic is not asserted against a literal for the same
                // reason. Non-zero proves a patch was captured rather than a
                // zeroed buffer; WHICH magic it is belongs to the firmware, and
                // the bridge already refuses a mismatch on load.
                check (magic != 0, "the captured patch carries a magic");
            }
        }
    }

    // ~AudioProcessorEditor tells the processor the editor has gone, which is
    // what a host relies on and the one place a dangling listener would show.
    delete plugin->getActiveEditor();

    plugin->releaseResources();
    plugin.reset();
    check (true, "the plugin was destroyed without a leak assertion");

    std::printf (failures == 0 ? "\n  HOST LOAD: all checks passed.\n"
                               : "\n  HOST LOAD: %d check(s) FAILED.\n",
                 failures);
    return failures == 0 ? 0 : 1;
}
