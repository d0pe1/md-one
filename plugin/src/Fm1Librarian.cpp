// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1Librarian.h"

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

} // namespace fm1
