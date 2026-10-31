// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Librarian.h"

#include <algorithm>

namespace fm1
{

Librarian::Librarian()
{
    dir = defaultFolder();
    refresh();
}

juce::File Librarian::defaultFolder()
{
    return juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
        .getChildFile ("MD-One")
        .getChildFile ("Patches");
}

void Librarian::setFolder (const juce::File& f)
{
    dir = f;
    refresh();
}

juce::File Librarian::sidecarFor (const juce::File& patch)
{
    return patch.withFileExtension (kSidecarExtension);
}

juce::StringArray Librarian::parseTags (const juce::String& commaSeparated)
{
    juce::StringArray out;
    for (auto t : juce::StringArray::fromTokens (commaSeparated.replaceCharacters ("\r\n", "  "),
                                                 ",", {}))
    {
        // A tag is one word or a short phrase. Collapsing the whitespace means
        // "long  form" and "long form" are the same tag, which is what someone
        // typing quickly into a filter box expects.
        t = t.trim().toLowerCase();
        while (t.contains ("  "))
            t = t.replace ("  ", " ");
        if (t.isNotEmpty() && ! out.contains (t))
            out.add (t);
    }
    return out;
}

std::vector<std::pair<juce::String, int>> Librarian::tagCounts() const
{
    std::vector<std::pair<juce::String, int>> out;
    for (const auto& it : list)
        for (const auto& t : it.tags)
        {
            auto at = std::find_if (out.begin(), out.end(),
                                    [&t] (const auto& p) { return p.first == t; });
            if (at == out.end())
                out.push_back ({ t, 1 });
            else
                ++at->second;
        }
    std::sort (out.begin(), out.end(),
               [] (const auto& a, const auto& b)
               { return a.first.compareNatural (b.first) < 0; });
    return out;
}

void Librarian::readSidecar (const juce::File& patch, Item& into)
{
    const auto side = sidecarFor (patch);
    if (! side.existsAsFile())
        return;

    juce::StringArray lines;
    side.readLines (lines);
    for (const auto& line : lines)
    {
        const auto trimmed = line.trim();
        if (trimmed.startsWithIgnoreCase ("tags:"))
            into.tags = parseTags (trimmed.fromFirstOccurrenceOf (":", false, false));
        else if (trimmed.startsWithIgnoreCase ("note:"))
            into.note = trimmed.fromFirstOccurrenceOf (":", false, false).trim();
        // Anything else is somebody's own line. Ignored, never an error.
    }
}

void Librarian::refresh()
{
    list.clearQuick();
    if (! dir.isDirectory())
        return;

    for (const auto& e : juce::RangedDirectoryIterator (dir, false, juce::String ("*") + kExtension,
                                                        juce::File::findFiles))
    {
        const auto f = e.getFile();
        Item it;
        it.file = f;
        it.name = f.getFileNameWithoutExtension();
        it.bytes = static_cast<int> (f.getSize());
        it.modified = f.getLastModificationTime();

        juce::FileInputStream in (f);
        if (in.openedOk() && it.bytes > 0)
            it.magic = in.readByte() & 0xFF;

        readSidecar (f, it);
        list.add (it);
    }

    // Newest first: the one just stored is the one being looked for. The
    // Librarian tab re-orders its own view; this is the order everything that
    // does not ask for one gets.
    struct ByDate
    {
        static int compareElements (const Item& a, const Item& b)
        {
            return a.modified < b.modified ? 1 : (a.modified > b.modified ? -1 : 0);
        }
    };
    ByDate c;
    list.sort (c);
}

std::vector<uint8_t> Librarian::read (const juce::File& f, juce::String& error) const
{
    std::vector<uint8_t> out;
    juce::MemoryBlock mb;
    if (! f.existsAsFile())
    {
        error = f.getFullPathName() + " is not there any more";
        return out;
    }
    if (! f.loadFileAsData (mb))
    {
        error = "could not read " + f.getFileName();
        return out;
    }
    out.assign (static_cast<const uint8_t*> (mb.getData()),
                static_cast<const uint8_t*> (mb.getData()) + mb.getSize());
    error = {};
    return out;
}

juce::String Librarian::sanitise (const juce::String& name)
{
    auto s = juce::File::createLegalFileName (name.trim());
    if (s.isEmpty())
        s = "patch";
    return s;
}

juce::File Librarian::store (const juce::String& name,
                             const std::vector<uint8_t>& patch,
                             bool overwrite,
                             juce::String& error)
{
    error = {};
    if (patch.empty())
    {
        error = "there is no patch to store -- dump one from the device first";
        return {};
    }
    if (! dir.isDirectory() && ! dir.createDirectory())
    {
        error = "could not create " + dir.getFullPathName();
        return {};
    }

    const auto f = dir.getChildFile (sanitise (name) + kExtension);
    if (f.existsAsFile() && ! overwrite)
    {
        error = f.getFileName() + " already exists";
        return {};
    }
    // THE PATCH, AND NOT ONE BYTE MORE. Everything the plugin knows about this
    // file that the instrument does not is in the sidecar, which this does not
    // open, so `cmp` against a fm1_bridge.py dump stays an equality.
    if (! f.replaceWithData (patch.data(), patch.size()))
    {
        error = "could not write " + f.getFullPathName();
        return {};
    }
    refresh();
    return f;
}

bool Librarian::annotate (const juce::File& patch,
                          const juce::StringArray& tags,
                          const juce::String& note,
                          juce::String& error)
{
    error = {};
    if (! patch.existsAsFile())
    {
        error = patch.getFileName() + " is not there any more";
        return false;
    }

    const auto side = sidecarFor (patch);
    const auto oneLine = note.replaceCharacters ("\r\n", "  ").trim();

    // Nothing to say -> no file. An empty sidecar beside every patch would be
    // litter in a folder the owner opens in Explorer.
    if (tags.isEmpty() && oneLine.isEmpty())
    {
        if (side.existsAsFile() && ! side.deleteFile())
        {
            error = "could not remove " + side.getFileName();
            return false;
        }
        refresh();
        return true;
    }

    juce::String text;
    text << "tags: " << tags.joinIntoString (", ") << juce::newLine
         << "note: " << oneLine << juce::newLine;

    if (! side.replaceWithText (text))
    {
        error = "could not write " + side.getFileName();
        return false;
    }
    refresh();
    return true;
}

juce::File Librarian::rename (const juce::File& patch, const juce::String& newName,
                              juce::String& error)
{
    error = {};
    if (! patch.existsAsFile())
    {
        error = patch.getFileName() + " is not there any more";
        return {};
    }

    const auto clean = sanitise (newName);
    const auto target = patch.getParentDirectory().getChildFile (clean + kExtension);
    if (target == patch)
        return patch;
    if (target.existsAsFile())
    {
        error = target.getFileName() + " already exists";
        return {};
    }

    const auto oldSide = sidecarFor (patch);
    if (! patch.moveFileTo (target))
    {
        error = "could not rename " + patch.getFileName();
        return {};
    }

    // The patch has moved. If the sidecar will not follow, say so rather than
    // leaving the owner to discover later that the tags stayed behind -- but
    // do not pretend the rename did not happen, because it did.
    if (oldSide.existsAsFile() && ! oldSide.moveFileTo (sidecarFor (target)))
        error = "renamed, but " + oldSide.getFileName() + " stayed behind";

    refresh();
    return target;
}

// --- the rest of a patch's life ---------------------------------------------

bool Librarian::exists (const juce::String& name) const
{
    return dir.getChildFile (sanitise (name) + kExtension).existsAsFile();
}

juce::String Librarian::nextName (const juce::String& base) const
{
    auto stem = base.trim();
    if (stem.isEmpty())
        stem = "untitled";

    // The trailing digits, if there are any, and the width they were written
    // at: "drift-02" has to become "drift-03" and not "drift-3", because the
    // zero is there so the folder sorts.
    int digits = 0;
    while (digits < stem.length()
           && juce::CharacterFunctions::isDigit (stem[stem.length() - 1 - digits]))
        ++digits;

    juce::String prefix = stem;
    int n = 1;
    int width = 0;
    if (digits > 0)
    {
        prefix = stem.dropLastCharacters (digits);
        n = stem.getLastCharacters (digits).getIntValue();
        width = digits;
    }
    else
    {
        prefix = stem + " ";
        n = 1;
    }

    // Bounded: the folder cannot hold more names than it holds files, so this
    // terminates long before the guard. The guard is there so a folder we
    // cannot read never turns into a spin.
    for (int tries = 0; tries < 10000; ++tries)
    {
        ++n;
        const auto number = width > 0 ? juce::String (n).paddedLeft ('0', width)
                                      : juce::String (n);
        const auto candidate = prefix + number;
        if (! exists (candidate))
            return candidate;
    }
    return stem + "-" + juce::String (juce::Time::getCurrentTime().toMilliseconds());
}

juce::File Librarian::duplicate (const juce::File& patch, const juce::String& newName,
                                 juce::String& error)
{
    error = {};
    if (! patch.existsAsFile())
    {
        error = patch.getFileName() + " is not there any more";
        return {};
    }

    const auto target = patch.getParentDirectory()
                             .getChildFile (sanitise (newName) + kExtension);
    if (target == patch || target.existsAsFile())
    {
        error = target.getFileName() + " already exists";
        return {};
    }
    if (! patch.copyFileTo (target))
    {
        error = "could not write " + target.getFileName();
        return {};
    }

    // The tags and the note travel with the copy. A duplicate is made to be
    // the next version of the same idea, and re-typing its vocabulary is the
    // kind of small friction that stops people duplicating at all.
    const auto side = sidecarFor (patch);
    if (side.existsAsFile() && ! side.copyFileTo (sidecarFor (target)))
        error = "copied, but " + sidecarFor (target).getFileName() + " could not be written";

    refresh();
    return target;
}

bool Librarian::discard (const juce::File& patch, juce::String& error)
{
    error = {};
    if (! patch.existsAsFile())
    {
        error = patch.getFileName() + " is not there any more";
        return false;
    }

    const auto side = sidecarFor (patch);
    if (! patch.moveToTrash())
    {
        error = "could not move " + patch.getFileName() + " to the recycle bin";
        return false;
    }
    // Not an error worth refusing over: the patch is gone, and an orphan
    // .mdnote is read by nothing. Said out loud all the same, because the
    // owner handles this folder in Explorer.
    if (side.existsAsFile() && ! side.moveToTrash())
        error = "deleted, but " + side.getFileName() + " stayed behind";

    refresh();
    return true;
}

// --- the trail ---------------------------------------------------------------

static int bytesUnlike (const std::vector<uint8_t>& a, const std::vector<uint8_t>& b)
{
    if (a.size() != b.size())
        return static_cast<int> (std::max (a.size(), b.size()));
    int n = 0;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i])
            ++n;
    return n;
}

void Librarian::mark (const std::vector<uint8_t>& patch, const juce::String& name)
{
    if (patch.empty())
        return;
    if (! trail.empty() && trail.back().patch == patch)
    {
        // The same sound under a new name is not a new moment, but the name
        // the trail shows for it should be the one in use.
        trail.back().name = name;
        settling.clear();
        return;
    }

    Moment m;
    m.patch = patch;
    m.name = name;
    m.at = juce::Time::getCurrentTime();
    m.differs = trail.empty() ? 0 : bytesUnlike (trail.back().patch, patch);
    trail.push_back (std::move (m));

    while (static_cast<int> (trail.size()) > kMoments)
        trail.erase (trail.begin());

    settling.clear();
}

bool Librarian::observe (const std::vector<uint8_t>& patch, const juce::String& name)
{
    if (patch.empty())
        return false;

    // Nothing has moved since the last moment: no candidate, nothing to time.
    if (! trail.empty() && trail.back().patch == patch)
    {
        settling.clear();
        return false;
    }

    const auto now = juce::Time::getMillisecondCounter();

    // Still moving. Restart the clock -- a moment is a RESTING state, and a
    // sweep through a hundred values must leave one entry, not a hundred.
    if (settling != patch)
    {
        settling = patch;
        settlingName = name;
        settlingSince = now;
        return false;
    }

    // Unsigned subtraction: the counter wraps about every 49 days and this
    // stays correct across the wrap, where any signed comparison does not.
    if (static_cast<uint32_t> (now - settlingSince) < static_cast<uint32_t> (kSettleMs))
        return false;

    const auto keep = settling;
    mark (keep, name.isNotEmpty() ? name : settlingName);
    return true;
}

} // namespace fm1
