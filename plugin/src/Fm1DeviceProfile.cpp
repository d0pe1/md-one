// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1DeviceProfile.h"
#include "Fm1Librarian.h"

namespace fm1
{

namespace
{
// A tiny, explicit container. Versioned, because a profile read by a plugin
// that lays it out differently is the same silent failure as a patch from the
// wrong firmware.
constexpr uint32_t kMagic   = 0x314D4450u;      // "PDM1"
constexpr uint32_t kVersion = 2u;
} // namespace

bool DeviceProfile::matches (const DeviceInfo& live) const
{
    return info.valid && live.valid
        && info.magic == live.magic
        && info.bytes == live.bytes
        && info.voices == live.voices
        && info.params == live.params
        && info.globals == live.globals
        && info.blocks == live.blocks
        && info.features == live.features
        // THE DIGEST, when both ends have one. It covers every byte a host
        // could cache, so a profile that matches it does not need a walk to
        // prove it is current -- which is the whole point of the firmware
        // computing it from the real emitters rather than from a constant
        // somebody has to remember to bump.
        && (info.descriptorRevision == 0 || live.descriptorRevision == 0
            || info.descriptorRevision == live.descriptorRevision);
}

juce::File defaultProfileFile()
{
    return Librarian::defaultFolder().getParentDirectory()
        .getChildFile ("device-profile.mdprofile");
}

bool saveProfile (const juce::File& f, const DeviceProfile& p, juce::String& error)
{
    error = {};
    if (! p.isValid())
    {
        error = "there is no parameter set to save";
        return false;
    }
    if (! f.getParentDirectory().createDirectory())
    {
        error = "could not create " + f.getParentDirectory().getFullPathName();
        return false;
    }

    juce::MemoryOutputStream out;
    out.writeInt (static_cast<int> (kMagic));
    out.writeInt (static_cast<int> (kVersion));
    out.writeInt (p.info.proto);
    out.writeInt (p.info.magic);
    out.writeInt (p.info.voices);
    out.writeInt (p.info.params);
    out.writeInt (p.info.globals);
    out.writeInt (p.info.bytes);
    out.writeInt (p.info.features);
    out.writeInt (p.info.blocks);
    out.writeInt (p.info.descriptorRevision);
    out.writeInt (static_cast<int> (p.stream.size()));
    out.write (p.stream.data(), p.stream.size());

    if (! f.replaceWithData (out.getData(), out.getDataSize()))
    {
        error = "could not write " + f.getFullPathName();
        return false;
    }
    return true;
}

DeviceProfile loadProfile (const juce::File& f, juce::String& error)
{
    DeviceProfile p;
    error = {};
    if (! f.existsAsFile())
    {
        error = "no cached parameter set yet";
        return p;
    }

    juce::MemoryBlock mb;
    if (! f.loadFileAsData (mb))
    {
        error = "could not read " + f.getFileName();
        return p;
    }

    juce::MemoryInputStream in (mb, false);
    if (in.getTotalLength() < 48
        || static_cast<uint32_t> (in.readInt()) != kMagic
        || static_cast<uint32_t> (in.readInt()) != kVersion)
    {
        error = f.getFileName() + " is not a parameter set this plugin wrote";
        return p;
    }

    DeviceInfo nfo;
    nfo.valid    = true;
    nfo.proto    = in.readInt();
    nfo.magic    = in.readInt();
    nfo.voices   = in.readInt();
    nfo.params   = in.readInt();
    nfo.globals  = in.readInt();
    nfo.bytes    = in.readInt();
    nfo.features = in.readInt();
    nfo.blocks   = in.readInt();
    nfo.descriptorRevision = in.readInt();
    nfo.hasFeatures = true;

    const int n = in.readInt();
    if (n <= 0 || n > 1 << 20 || in.getNumBytesRemaining() < n)
    {
        error = f.getFileName() + " is truncated";
        return p;
    }
    p.stream.resize (static_cast<size_t> (n));
    in.read (p.stream.data(), n);

    // The layout check the live path makes, made here too: a profile whose
    // counts do not add up to its own byte count is one this host cannot use
    // to address anything.
    if (! nfo.layoutAgrees())
    {
        error = f.getFileName() + " describes a patch layout that does not add up";
        p.stream.clear();
        return p;
    }

    p.info = nfo;
    return p;
}

} // namespace fm1
