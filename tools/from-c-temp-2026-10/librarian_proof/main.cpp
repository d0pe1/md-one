// Scratch proof harness. Not part of the repository.
//
// Drives fm1::Librarian against a temp folder and checks that tagging,
// renaming and re-reading never alter one byte of the .mdpatch.

#include "Fm1Librarian.h"

#include <cstdio>
#include <vector>

using namespace juce;

static int failures = 0;

static void check (bool ok, const String& what)
{
    std::printf ("  %s  %s\n", ok ? "ok  " : "FAIL", what.toRawUTF8());
    if (! ok)
        ++failures;
}

static bool sameBytes (const File& a, const File& b)
{
    MemoryBlock x, y;
    if (! a.loadFileAsData (x) || ! b.loadFileAsData (y))
        return false;
    return x == y;
}

int main (int argc, char** argv)
{
    if (argc < 3)
    {
        std::printf ("usage: libproof <reference.mdpatch> <workdir>\n");
        return 2;
    }

    const File reference { String (argv[1]) };
    const File work { String (argv[2]) };
    work.deleteRecursively();
    work.createDirectory();

    std::printf ("reference: %s (%d bytes)\n",
                 reference.getFullPathName().toRawUTF8(), (int) reference.getSize());

    fm1::Librarian lib;
    lib.setFolder (work);

    // 1. Read the Python-written dump through the Librarian and store it back.
    String err;
    auto bytes = lib.read (reference, err);
    check (err.isEmpty() && bytes.size() == (size_t) reference.getSize(),
           "read the reference dump through Librarian::read");

    const auto stored = lib.store ("drift-02", bytes, true, err);
    check (stored != File() && err.isEmpty(), "stored it as drift-02.mdpatch");
    check (sameBytes (stored, reference), "stored file == the Python dump, byte for byte");

    // 2. Tag it hard, and with the kind of input a person actually types.
    const auto tags = fm1::Librarian::parseTags ("  Drone ,, comb,DRONE , long  form , comb ");
    check (tags.size() == 3 && tags[0] == "drone" && tags[1] == "comb" && tags[2] == "long form",
           "parseTags lower-cases, trims, de-duplicates and collapses spaces");

    check (lib.annotate (stored, tags, "the one where the comb beats against voice 3", err)
               && err.isEmpty(),
           "annotate wrote the sidecar");
    check (sameBytes (stored, reference), "STILL byte-identical after tagging");

    const auto side = fm1::Librarian::sidecarFor (stored);
    check (side.existsAsFile() && side.getFileName() == "drift-02.mdnote",
           "the sidecar is drift-02.mdnote, beside the patch");
    std::printf ("  --- %s ---\n%s  ---\n", side.getFileName().toRawUTF8(),
                 side.loadFileAsString().toRawUTF8());

    // 3. The folder still lists exactly one patch, with the tags on it.
    lib.refresh();
    check (lib.items().size() == 1, "the .mdnote is not mistaken for a patch");
    if (lib.items().size() == 1)
    {
        const auto& it = lib.items().getReference (0);
        check (it.tags.size() == 3 && it.tags.contains ("long form"), "tags read back");
        check (it.note.startsWith ("the one where"), "note read back");
        check (it.bytes == (int) reference.getSize() && it.magic == (bytes.empty() ? -1 : bytes[0]),
               "size and magic still read off the patch itself");
    }

    // 4. Rename. Both files must move; the patch must not change.
    const auto renamed = lib.rename (stored, "drift-02 (the long one)", err);
    check (renamed != File() && err.isEmpty(), "renamed the patch");
    check (! stored.existsAsFile() && renamed.existsAsFile(), "the old name is gone");
    check (fm1::Librarian::sidecarFor (renamed).existsAsFile()
               && ! side.existsAsFile(),
           "the sidecar followed the rename");
    check (sameBytes (renamed, reference), "STILL byte-identical after renaming");

    lib.refresh();
    check (lib.items().size() == 1 && lib.items().getReference (0).tags.size() == 3,
           "tags survived the rename");

    // 5. Storing over a tagged name keeps the tags and rewrites only the patch.
    const auto again = lib.store (renamed.getFileNameWithoutExtension(), bytes, true, err);
    check (again == renamed && err.isEmpty(), "stored over the same name");
    check (sameBytes (again, reference), "STILL byte-identical after re-storing");
    lib.refresh();
    check (lib.items().size() == 1 && lib.items().getReference (0).tags.size() == 3,
           "re-storing a sound you are still sculpting does not lose its tags");

    // 6. Emptying both fields removes the sidecar rather than leaving litter.
    check (lib.annotate (renamed, {}, {}, err) && err.isEmpty(), "cleared the annotation");
    check (! fm1::Librarian::sidecarFor (renamed).existsAsFile(), "the empty sidecar was removed");
    check (sameBytes (renamed, reference), "STILL byte-identical after clearing");

    // 7. A sidecar a human typed by hand, with extra lines in it.
    fm1::Librarian::sidecarFor (renamed)
        .replaceWithText ("# mine\ntags: Bell, Metal\nnote: 20 min, fader up slowly\nwhatever\n");
    lib.refresh();
    if (lib.items().size() == 1)
    {
        const auto& it = lib.items().getReference (0);
        check (it.tags.size() == 2 && it.tags[0] == "bell" && it.tags[1] == "metal",
               "a hand-written sidecar reads, and unknown lines are ignored");
        check (it.note == "20 min, fader up slowly", "the note reads, commas and all");
    }
    check (sameBytes (renamed, reference), "STILL byte-identical with a hand-written sidecar");

    std::printf ("\n%s  (%d failure(s))\n", failures == 0 ? "ALL PASS" : "FAILED", failures);
    return failures == 0 ? 0 : 1;
}
