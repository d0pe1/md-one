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

// --- WHAT A PATCH'S LIFE LOOKS LIKE -----------------------------------------
//
// store() was the whole of it, and a library you can only add to is not a
// library. The rest of the verbs are here now, and two of them are worth an
// argument:
//
//   discard()   deletes -- TO THE RECYCLE BIN, never an unlink. This page
//               refused to delete at all, and the stated reason was good:
//               "Explorer's delete has an undo this would not". A trash move
//               HAS exactly that undo, so the objection is answered rather
//               than dodged, and the owner no longer has to leave the plugin
//               to throw away a patch he just decided against.
//   observe()   is not about the folder at all. See THE TRAIL below.
//
// nextName() exists so that "new", "duplicate" and "save as" can all offer a
// name that is free, rather than handing the owner an error he then has to
// solve by inventing one. "drift-02" becomes "drift-03", "pad" becomes
// "pad 2", and neither can collide with a file already there.
//
// --- THE TRAIL ---------------------------------------------------------------
//
// This instrument is played by leaving a sound running and sculpting it for
// twenty minutes. The thing that costs a session is not losing a file; it is
// having had it better four minutes ago and having no way back, because every
// move since went straight into the instrument's RAM over the top of it.
//
// So the Librarian keeps the last `kMoments` RESTING STATES of the project's
// patch in memory. observe() is handed the patch on the editor's ordinary
// tick; it records one only when the bytes have STOPPED changing for
// `kSettleMs` after having changed. That is deliberate: a moment is where you
// paused, not every twitch of a knob, and a trail of twitches is a trail
// nobody reads.
//
// IT TOUCHES NO DISK AND NO DEVICE. It is 48 x 687 bytes of RAM, it dies with
// the plugin instance, and restoring one is adoptPatch -- the project holds
// it, the held bar says so, and the instrument is not written until Send.
// Anything in it worth keeping is one "Keep as a patch" away from being a
// real .mdpatch, which is where permanence is supposed to come from.
//
// Message thread only, like the rest of this class.

#pragma once

#include <juce_core/juce_core.h>

#include <utility>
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

    // Every tag in the folder with how many patches wear it, by name. Counted
    // off the sidecars as they are now, because that is where tags live --
    // there is no index to go stale.
    std::vector<std::pair<juce::String, int>> tagCounts() const;

    // --- the rest of a patch's life ------------------------------------------

    bool exists (const juce::String& name) const;

    // A name no .mdpatch in the folder is using. Trailing digits increment and
    // keep their width ("drift-02" -> "drift-03"), anything else gains a
    // counter ("pad" -> "pad 2"). Never returns a name that exists.
    juce::String nextName (const juce::String& base) const;

    // Copies the patch AND its sidecar, so a duplicate arrives already
    // carrying what you wrote about the thing it came from.
    juce::File duplicate (const juce::File& patch, const juce::String& newName,
                          juce::String& error);

    // TO THE RECYCLE BIN. The sidecar goes with it; a .mdnote left behind
    // would attach itself to the next patch that happened to take the name.
    bool discard (const juce::File& patch, juce::String& error);

    // --- the trail (see the note at the top of this file) ---------------------

    struct Moment
    {
        std::vector<uint8_t> patch;
        juce::String         name;      // the project's patch name at the time
        juce::Time           at;
        int                  differs = 0;   // bytes unlike the moment before it
    };

    // Oldest first; moments().back() is the most recent resting state.
    const std::vector<Moment>& moments() const { return trail; }

    // Offered the project's patch on the editor's tick. Returns true when a
    // moment was actually recorded, which is rare -- see kSettleMs.
    bool observe (const std::vector<uint8_t>& patch, const juce::String& name);

    // Records one now, whatever the settle timer thinks: used where something
    // deliberate is about to overwrite bytes that were worth keeping.
    void mark (const std::vector<uint8_t>& patch, const juce::String& name);

    static constexpr int kMoments  = 48;
    static constexpr int kSettleMs = 4000;

    static juce::String sanitise (const juce::String& name);
    static constexpr const char* kExtension = ".mdpatch";
    static constexpr const char* kSidecarExtension = ".mdnote";

private:
    static void readSidecar (const juce::File& patch, Item& into);

    juce::File dir;
    juce::Array<Item> list;

    // The trail, and the one candidate waiting to settle into it.
    std::vector<Moment> trail;
    std::vector<uint8_t> settling;
    juce::String settlingName;
    uint32_t settlingSince = 0;
};

} // namespace fm1
