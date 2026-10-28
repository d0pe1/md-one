// SPDX-License-Identifier: GPL-3.0-only
//
// Patches on disk, beyond what the instrument's flash holds.
//
// The on-disk form is the 687 raw bytes and nothing else -- byte-for-byte what
// `fm1_bridge.py dump` writes and what `fm1_bridge.py load` takes, so the two
// tools can hand files to each other and the owner's existing backups open
// here. The name is the filename and the metadata is the file's own modified
// time; there is no sidecar index to go out of step with the directory.
//
// The patch's first byte is PATCH_MAGIC, so a file from another firmware is
// recognisable without a database. Nothing is written to the instrument from
// here: the librarian produces bytes and the user presses Send.

#pragma once

#include <juce_core/juce_core.h>

#include <vector>

namespace fm1
{

class Librarian
{
public:
    struct Item
    {
        juce::File   file;
        juce::String name;
        int          bytes = 0;
        int          magic = -1;
        juce::Time   modified;
    };

    Librarian();

    static juce::File defaultFolder();

    juce::File folder() const { return dir; }
    void setFolder (const juce::File& f);

    void refresh();
    const juce::Array<Item>& items() const { return list; }

    // Returns an empty vector when the file will not read.
    std::vector<uint8_t> read (const juce::File& f, juce::String& error) const;

    // Writes <name>.mdpatch. Refuses to overwrite unless asked. Returns the
    // file written, or an invalid File with `error` set.
    juce::File store (const juce::String& name,
                      const std::vector<uint8_t>& patch,
                      bool overwrite,
                      juce::String& error);

    static juce::String sanitise (const juce::String& name);
    static constexpr const char* kExtension = ".mdpatch";

private:
    juce::File dir;
    juce::Array<Item> list;
};

} // namespace fm1
