// SPDX-License-Identifier: GPL-3.0-only
//
// A BANK: 128 ordered slots, so a MIDI program change means something.
//
// The instrument holds one patch in flash. The library is a folder on disk,
// managed by Librarian. Neither of those can answer "what is program 7",
// which is the question a live set asks -- so a bank is the missing map, and
// it is the only new concept this whole feature needed.
//
// --- NO JUCE IN HERE --------------------------------------------------------
//
// It lives in mdone_protocol, beside the frame codec, because it is pure: a
// map and a text format, no GUI and no filesystem. That is what lets
// protocol_selftest hold it to every rule below without a plugin host.
//
// So persistence is TEXT IN, TEXT OUT. toText/fromText are the whole of it,
// and whoever owns a file or a session writes that string where it belongs --
// three lines in the caller against a framework dependency in the one part
// of this plugin that has to stay testable. The same string goes to disk and
// into the DAW session, so a bank exported to a file and one carried in a
// Live set cannot drift into two formats.
//
// --- IT STORES NAMES, NOT PATHS AND NOT BYTES -------------------------------
//
// A slot holds a patch NAME -- "DS SW Bassliner" -- resolved against the
// librarian's folder when it is used. The two alternatives both lose:
//
//   Absolute paths break the moment the folder moves, and this folder is
//   explicitly meant to be handled in Explorer and carried between machines.
//   A bank full of C:\Users\someone\... is a bank that works for one person.
//
//   Embedded bytes would make a bank a second copy of the library, silently
//   stale the moment a patch is re-saved. Worse, it would make the bank the
//   place patches really live, which is the librarian's job and is where the
//   sidecar tags, the trail and the recycle-bin delete already are.
//
// The cost of names is honest and small: a renamed or deleted patch leaves a
// slot pointing at nothing. That is reported rather than hidden, because a
// program change that silently does nothing is the exact failure this path
// exists to avoid. A missing slot is a question with an answer ("that patch
// is gone"); silence is not.
//
// --- WHY 128 AND WHY FIXED --------------------------------------------------
//
// Because MIDI program change is 0..127 and nothing else. A growable list
// would need a rule for what PC 90 means when only 12 slots are filled, and
// every rule for that is worse than "slot 90 is empty". Empty slots cost one
// empty string each.
//
// --- THREADING --------------------------------------------------------------
//
// Unlike Librarian, this is NOT message-thread only. A program change arrives
// on the bridge's thread and has to be answered there, so every read and
// write takes the lock. The object is 128 short strings and the lock is never
// held across anything slow.

#pragma once

#include <array>
#include <mutex>
#include <string>

namespace fm1
{

class Bank
{
public:
    // MIDI's limit, not a preference.
    static constexpr int kSlots = 128;

    static const char* extension() { return ".mdbank"; }
    static const char* patchExtension() { return ".mdpatch"; }

    // --- the map ------------------------------------------------------------

    std::string slot (int n) const
    {
        std::lock_guard<std::mutex> g (m);
        return isSlot (n) ? names[(size_t) n] : std::string();
    }

    void setSlot (int n, const std::string& patchName)
    {
        std::lock_guard<std::mutex> g (m);
        if (isSlot (n))
            names[(size_t) n] = patchName;
    }

    void clearSlot (int n) { setSlot (n, {}); }

    // Reorder. `to` takes `from`'s patch and everything between shuffles up
    // or down, which is what dragging a row in a list means -- NOT a swap. A
    // swap would scatter a bank somebody had just put in order, because the
    // slot dragged past is rarely the one they wanted moved.
    void move (int from, int to);

    int firstEmpty() const;
    int filled() const;

    // The file this slot expects, "<name>.mdpatch", or empty for an empty
    // slot. The caller joins it to the librarian's folder and decides what to
    // do when it is not there -- this class owns no filesystem.
    std::string fileNameFor (int n) const
    {
        const auto s = slot (n);
        return s.empty() ? std::string() : s + patchExtension();
    }

    // --- naming -------------------------------------------------------------

    std::string name() const
    {
        std::lock_guard<std::mutex> g (m);
        return bankName;
    }

    void setName (const std::string& n)
    {
        std::lock_guard<std::mutex> g (m);
        bankName = n;
    }

    // --- the text form ------------------------------------------------------
    //
    // A "bank: <name>" line, then "index<TAB>name" for filled slots only.
    // Sparse rather than 128 lines, because a bank with four patches in it
    // should look like four patches in a text editor -- this folder is meant
    // to be handled by a human, and so is this file.
    //
    // fromText returns whether anything was UNDERSTOOD. An empty bank and a
    // file of noise are identical by content otherwise, and the caller needs
    // to tell "you saved an empty bank" from "this file is not one".

    std::string toText() const;
    bool fromText (const std::string& text);

private:
    static bool isSlot (int n) { return n >= 0 && n < kSlots; }

    mutable std::mutex m;
    std::array<std::string, (size_t) kSlots> names {};
    std::string bankName { "Bank 1" };
};

} // namespace fm1
