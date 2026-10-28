// SPDX-License-Identifier: GPL-3.0-only
//
// THE SEAM FOR PARAMETER AUTOMATION.
//
// Nothing in this plugin knows what a parameter is called, what it does, or
// how many there are. It asks this directory, and this directory is built at
// runtime from whatever the device was willing to say about itself.
//
// There are two ways it can be built, and only the first exists today:
//
//   buildFromInfo()        The GEOMETRIC fallback. The INFO reply gives the
//                          voice count, the per-voice parameter count, the
//                          global count and sizeof(patch_t); patch_t's shape
//                          is fixed by the firmware (magic, note[], on[],
//                          p[][], g[], fine[][]). That is enough to say WHERE
//                          every parameter lives and nothing at all about
//                          WHAT it is. Names come out as "V1 P07" / "G145".
//                          isAuthoritative() is false and every entry's
//                          address is the null address.
//
//   buildFromDescriptors() The DEVICE-TOLD form, which is what automation has
//                          to be built on. The firmware side LANDED on
//                          2026-10-28 -- BR_C_DESCRIBE 0x0A answering in
//                          BR_R_DESC 0x47 -- and this host already detects it
//                          (DeviceInfo::speaksParameterAddress). The parser is
//                          still not written, deliberately; see the argument
//                          in the .cpp. It returns false today and the caller
//                          falls back. This function is the only place that
//                          has to change.
//
// WHY THE FALLBACK DELIBERATELY DOES NOT NAME ANYTHING: a copied table of 494
// names is a table that goes stale the first time a control is added, and
// every parameter after the new one is then silently mislabelled -- the exact
// failure tools/fm1_bridge.py's load_names() comment argues against. Worse, a
// flat index CANNOT name an FX slot at all: slot 2 is DECAY on a reverb,
// FEEDBK on a delay and BITS on a crusher, so naming it means knowing what
// the channel currently IS. Printing an index is honest; printing a wrong
// name is not. No automation parameter is exposed to the host from the
// geometric form, because a host that learns 494 automation lanes keyed to
// positions in a struct would break the moment the struct grows.

#pragma once

#include "Fm1Protocol.h"

#include <string>
#include <vector>

namespace fm1
{

// The stable address another agent is adding to the firmware right now. Kept
// here, unused, so that when the descriptor dump arrives the shape it has to
// fill is already written down and the rest of the plugin already carries it.
struct Address
{
    uint16_t block    = 0;
    uint16_t instance = 0;
    uint16_t control  = 0;

    bool isNull() const { return block == 0 && instance == 0 && control == 0; }
    bool operator== (const Address& o) const
    {
        return block == o.block && instance == o.instance && control == o.control;
    }
};

struct ParameterEntry
{
    enum class Kind { magic, note, gate, voiceParam, global, voiceFine };

    int         patchOffset = 0;    // byte in the patch image
    Kind        kind        = Kind::global;
    int         voice       = -1;   // -1 for a global
    int         index       = 0;    // parameter within the voice, or global index
    std::string name;               // generic until the device says otherwise
    int         minValue    = 0;
    int         maxValue    = 255;
    Address     address;            // null until the device says otherwise
};

class ParameterDirectory
{
public:
    ParameterDirectory() = default;

    // The geometric fallback. Returns false when INFO's own sizeof disagrees
    // with the layout derived from the same reply -- which means patch_t grew
    // a field this host does not know about and every offset past it is wrong.
    bool buildFromInfo (const DeviceInfo& info);

    // The device-told form. Returns false today: BR_PROTO 1 has no command
    // that produces a descriptor blob. See the note at the top of this file
    // and plugin/README.md for the frame this host is ready to accept.
    bool buildFromDescriptors (const DeviceInfo& info, const std::vector<uint8_t>& blob);

    void clear();

    bool isBuilt() const { return built; }

    // False while the names are positional. An automation layer must refuse to
    // publish parameters unless this is true.
    bool isAuthoritative() const { return authoritative; }

    const DeviceInfo& info() const { return nfo; }

    int size() const { return static_cast<int> (entries.size()); }
    const ParameterEntry& operator[] (int i) const { return entries[static_cast<size_t> (i)]; }
    const std::vector<ParameterEntry>& all() const { return entries; }

    // Index into entries for a patch byte offset, or -1 if the offset is not
    // one this directory covers.
    int indexForOffset (int patchOffset) const;

    // "V1 P07 = 64" for a byte of the image, or an honest "offset 612" when
    // the directory is not built. Used by the change log, which has to say
    // something for every byte the device pushes.
    std::string describeOffset (int patchOffset) const;

    // How many entries an automation layer would eventually publish: every
    // voice parameter and every global, which is the 494 figure. Computed,
    // never typed.
    int automatableCount() const;

private:
    DeviceInfo nfo;
    std::vector<ParameterEntry> entries;
    std::vector<int> offsetToIndex;
    bool built = false;
    bool authoritative = false;
};

} // namespace fm1
