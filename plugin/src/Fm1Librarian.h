// SPDX-License-Identifier: GPL-3.0-only
//
// Patches on disk, beyond what the instrument's flash holds.
//
// The on-disk form is the 687 raw bytes and nothing else -- byte-for-byte what
// `fm1_bridge.py dump` writes and what `fm1_bridge.py load` takes, so the two
// tools can hand files to each other and the owner's existing backups open
// here. Nothing is written to the instrument from here: the librarian produces
// bytes and the user presses Send.
//
// The patch's first byte is PATCH_MAGIC, so a file from another firmware is
// recognisable without a database.
//
// --- WHERE THE TAGS LIVE ----------------------------------------------------
//
// BESIDE THE PATCH, NEVER INSIDE IT. `drift-02.mdpatch` keeps exactly its 687
// bytes; `drift-02.mdnote` next to it carries the tags and the one-line note.
// A byte of metadata inside the patch would be a byte `fm1_bridge.py load`
// hands to the instrument, and the interoperability is the point of the format.
//
// The sidecar is per patch and not a folder index, which is the one design
// choice here worth stating. An index is a second copy of the directory and it
// goes stale the moment a file is renamed, moved or deleted in Explorer -- and
// this folder IS meant to be handled in Explorer, because that is where the
// owner's backups already are. A per-patch sidecar can only ever be wrong
// about one patch, it travels when the patch is copied, and when a patch is
// deleted its sidecar is simply an orphan that nothing reads.
//
// The format is two lines of plain UTF-8, so Notepad is a valid editor:
//
//     tags: drone, comb, long
//     note: the one where the comb beats against voice 3
//
// Unknown lines are preserved on read in the sense that they are ignored, not
// rejected: a future field, or a line the owner typed, does not make a file
// unreadable. The sidecar is deleted when both fields go empty, so a folder of
// untagged patches has no litter in it.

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

        // From the sidecar. Both empty when there is none, which is the
        // ordinary case for a file that came out of fm1_bridge.py.
        juce::StringArray tags;
        juce::String      note;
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
    //
    // THE PATCH BYTES AND NOTHING ELSE go into that file. Storing over a name
    // that already has a sidecar leaves the sidecar alone: the tags describe
    // the name you keep reaching for, and re-dumping a sound you are still
    // sculpting is not a reason to lose them.
    juce::File store (const juce::String& name,
                      const std::vector<uint8_t>& patch,
                      bool overwrite,
                      juce::String& error);

    // --- the sidecar --------------------------------------------------------

    static juce::File sidecarFor (const juce::File& patch);

    // Writes (or removes, when both are empty) the sidecar beside `patch`.
    // Touches no byte of the patch itself.
    bool annotate (const juce::File& patch,
                   const juce::StringArray& tags,
                   const juce::String& note,
                   juce::String& error);

    // Moves the patch AND its sidecar together, so a rename cannot separate a
    // patch from what the owner wrote about it. Returns the new file, or an
    // invalid File with `error` set.
    juce::File rename (const juce::File& patch, const juce::String& newName,
                       juce::String& error);

    // "drone, comb,, Long " -> { "drone", "comb", "long" }. Lower-cased so
    // that "Drone" and "drone" are one tag rather than two.
    static juce::StringArray parseTags (const juce::String& commaSeparated);

    static juce::String sanitise (const juce::String& name);
    static constexpr const char* kExtension = ".mdpatch";
    static constexpr const char* kSidecarExtension = ".mdnote";

private:
    static void readSidecar (const juce::File& patch, Item& into);

    juce::File dir;
    juce::Array<Item> list;
};

} // namespace fm1
