// SPDX-License-Identifier: GPL-3.0-only
//
// THE PARAMETER SET, CACHED, AND WHY IT HAS TO BE.
//
// A host asks an AudioProcessor for its parameters once, at construction, and
// JUCE's VST3 wrapper builds its ParamID map from that answer and never asks
// again. The parameter set therefore has to exist BEFORE any device has been
// reached -- a plugin that learned its parameters from a DESCRIBE walk and
// then tried to add them would be adding them to a list the host has already
// read and cached, which is how a plugin ends up with automation lanes that
// point nowhere.
//
// So the walk is cached. What is stored is the DEVICE'S OWN RECORD STREAM,
// byte for byte, re-parsed on load by the same parser that parsed it live --
// not a rendered list of names and offsets, which would be a second format to
// keep in step. Beside it goes the INFO reply it came from, so a profile taken
// from different firmware can be recognised and discarded rather than used to
// address the wrong bytes.
//
// FIRST RUN, with no cache: the plugin publishes no parameters, walks on
// connect, writes the profile, and says plainly that it needs to be reopened.
// That is the honest cost of the host's contract, and it is paid once.

#pragma once

#include "Fm1ParameterDirectory.h"

#include <juce_core/juce_core.h>

namespace fm1
{

struct DeviceProfile
{
    DeviceInfo info;
    std::vector<uint8_t> stream;        // the raw DESCRIBE record stream

    bool isValid() const { return info.valid && ! stream.empty(); }

    // The same firmware shape this profile was taken from? Everything that
    // could move an offset is compared; a difference means the profile must
    // not be used to address anything.
    bool matches (const DeviceInfo& live) const;
};

// Documents/MD-One/device-profile.mdprofile, beside the patch library.
juce::File defaultProfileFile();

bool saveProfile (const juce::File&, const DeviceProfile&, juce::String& error);
DeviceProfile loadProfile (const juce::File&, juce::String& error);

} // namespace fm1
