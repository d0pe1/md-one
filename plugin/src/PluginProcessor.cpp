// SPDX-License-Identifier: GPL-3.0-only

#include "PluginProcessor.h"
#include "PluginEditor.h"

namespace
{
// The project blob. Versioned, because a patch restored into a plugin that
// reads it differently is the same quiet failure a patch from the wrong
// firmware is. The magic and the byte count ride along so a restore can be
// refused rather than written into the wrong parameters.
constexpr const char* kStateTag   = "MDONE_BRIDGE";
constexpr int         kStateVer   = 1;
} // namespace

Fm1BridgeProcessor::Fm1BridgeProcessor()
    : juce::AudioProcessor (BusesProperties()
                                .withInput ("In", juce::AudioChannelSet::stereo(), true)
                                .withOutput ("Out", juce::AudioChannelSet::stereo(), true))
{
    // The bridge thread hands the mirror over whenever it moves. This runs on
    // the bridge thread, so it only ever takes the patch lock.
    br.onPatchChanged = [this] (const std::vector<uint8_t>& p) { patchCameFromDevice (p); };
    br.startBridge();
}

Fm1BridgeProcessor::~Fm1BridgeProcessor()
{
    br.onPatchChanged = nullptr;
    br.stopBridge();
}

bool Fm1BridgeProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    // Pass-through only, so whatever shape goes in comes out.
    return layouts.getMainInputChannelSet() == layouts.getMainOutputChannelSet()
        && ! layouts.getMainOutputChannelSet().isDisabled();
}

void Fm1BridgeProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    // Deliberately empty. The buffer passes through untouched; the only thing
    // to do is clear channels the host gave us as output but not input, which
    // would otherwise carry whatever was in them.
    juce::ScopedNoDenormals noDenormals;
    for (int ch = getTotalNumInputChannels(); ch < getTotalNumOutputChannels(); ++ch)
        buffer.clear (ch, 0, buffer.getNumSamples());
}

juce::AudioProcessorEditor* Fm1BridgeProcessor::createEditor()
{
    return new Fm1BridgeEditor (*this);
}

// --- the project's patch ----------------------------------------------------

void Fm1BridgeProcessor::patchCameFromDevice (const std::vector<uint8_t>& p)
{
    if (! follow.load())
        return;
    const juce::ScopedLock sl (patchLock);
    patchForProject = p;
    held.store (false);
}

std::vector<uint8_t> Fm1BridgeProcessor::projectPatch() const
{
    const juce::ScopedLock sl (patchLock);
    return patchForProject;
}

juce::String Fm1BridgeProcessor::projectPatchName() const
{
    const juce::ScopedLock sl (patchLock);
    return patchName;
}

void Fm1BridgeProcessor::setProjectPatchName (const juce::String& n)
{
    const juce::ScopedLock sl (patchLock);
    patchName = n;
}

void Fm1BridgeProcessor::setFollowDevice (bool shouldFollow)
{
    follow.store (shouldFollow);
    if (shouldFollow)
    {
        // Adopting the instrument's live state resolves the disagreement the
        // banner was about, so the banner goes.
        auto snap = br.snapshot();
        if (snap.patchValid)
        {
            const juce::ScopedLock sl (patchLock);
            patchForProject = snap.patch;
        }
        held.store (false);
    }
}

void Fm1BridgeProcessor::adoptPatch (const std::vector<uint8_t>& p, const juce::String& n)
{
    {
        const juce::ScopedLock sl (patchLock);
        patchForProject = p;
        patchName = n;
    }
    // A recalled patch is not what the instrument is playing, so following
    // would immediately throw it away.
    follow.store (false);
    held.store (true);
}

void Fm1BridgeProcessor::sendProjectPatchToDevice()
{
    const auto p = projectPatch();
    if (p.empty())
        return;
    br.requestLoad (p);
    // The bridge checks size and magic before a byte leaves and refuses with a
    // log line if either is wrong, so the flag is cleared on the way back
    // through onPatchChanged rather than optimistically here.
    follow.store (true);
}

// --- state ------------------------------------------------------------------

void Fm1BridgeProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    std::vector<uint8_t> p;
    juce::String n;
    {
        const juce::ScopedLock sl (patchLock);
        p = patchForProject;
        n = patchName;
    }

    const auto nfo = br.snapshot().info;

    juce::ValueTree tree (kStateTag);
    tree.setProperty ("version", kStateVer, nullptr);
    tree.setProperty ("name", n, nullptr);
    tree.setProperty ("bytes", (int) p.size(), nullptr);
    tree.setProperty ("magic", p.empty() ? -1 : (int) p[0], nullptr);
    // The shape the patch was taken from, so a restore into a plugin talking
    // to a different firmware can say WHY it is refusing.
    tree.setProperty ("voices", nfo.voices, nullptr);
    tree.setProperty ("params", nfo.params, nullptr);
    tree.setProperty ("globals", nfo.globals, nullptr);
    tree.setProperty ("follow", (bool) follow.load(), nullptr);
    tree.setProperty ("telemetry", br.telemetryEnabled(), nullptr);
    tree.setProperty ("teleInterval", br.telemetryIntervalMs(), nullptr);
    tree.setProperty ("library", lib.folder().getFullPathName(), nullptr);
    if (! p.empty())
        tree.setProperty ("patch", juce::var (juce::MemoryBlock (p.data(), p.size())), nullptr);

    juce::MemoryOutputStream out (dest, false);
    tree.writeToStream (out);
}

void Fm1BridgeProcessor::setStateInformation (const void* data, int size)
{
    if (data == nullptr || size <= 0)
        return;

    juce::MemoryInputStream in (data, static_cast<size_t> (size), false);
    auto tree = juce::ValueTree::readFromStream (in);
    if (! tree.hasType (kStateTag))
        return;

    const auto libPath = tree.getProperty ("library", juce::String()).toString();
    if (libPath.isNotEmpty())
        lib.setFolder (juce::File (libPath));

    br.setTelemetryEnabled ((bool) tree.getProperty ("telemetry", true));
    br.setTelemetryIntervalMs ((int) tree.getProperty ("teleInterval", 1000));

    const auto* mb = tree.getProperty ("patch").getBinaryData();
    if (mb == nullptr || mb->getSize() == 0)
        return;

    std::vector<uint8_t> p (static_cast<const uint8_t*> (mb->getData()),
                            static_cast<const uint8_t*> (mb->getData()) + mb->getSize());
    {
        const juce::ScopedLock sl (patchLock);
        patchForProject = std::move (p);
        patchName = tree.getProperty ("name", "untitled").toString();
    }

    // THE DECISION, enforced here. The patch is held; nothing is sent. See the
    // argument at the top of PluginProcessor.h.
    follow.store (false);
    held.store (true);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new Fm1BridgeProcessor();
}
