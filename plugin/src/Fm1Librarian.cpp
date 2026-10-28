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
        list.add (it);
    }

    // Newest first: the one just stored is the one being looked for.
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
    if (! f.replaceWithData (patch.data(), patch.size()))
    {
        error = "could not write " + f.getFullPathName();
        return {};
    }
    refresh();
    return f;
}

} // namespace fm1
