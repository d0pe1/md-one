// Scratch. Not part of the repository.
//
// Reuses the selftest's synthetic whole-instrument descriptor stream (by
// including its source, with its main renamed out of the way) so that the
// page-dispatch predicate in PluginEditor.cpp can be evaluated against the
// REAL fm1::Tab list, not a hand-written one.

#define main protocol_selftest_main_unused
#include "C:/temp/GitHub/fm1-laboratory/plugin/tests/protocol_selftest.cpp"
#undef main

#include <cstdio>

int main()
{
    fm1::ParameterDirectory d;
    if (! d.buildFromDescriptors (realInfo(), wholeInstrumentStream()))
    {
        std::printf ("could not build the directory\n");
        return 2;
    }
    fm1::Layout lay;
    lay.build (d);

    const char* sectionName[] = { "none", "voice", "filter", "amp", "mod",
                                  "matrix", "fx", "mix", "device" };

    std::printf ("  %-8s %-8s %-8s  %s\n", "tab", "section", "isMatrix", "-> page class");
    int bad = 0;
    for (const auto& t : lay.tabs())
    {
        // THE PREDICATE, copied verbatim from PluginEditor.cpp.
        const bool modulation = t.isMatrix
                             || t.section == fm1::Section::mod
                             || t.section == fm1::Section::matrix;

        const bool wantMod = (t.name == "MOD" || t.name == "MATRIX");
        if (modulation != wantMod)
            ++bad;

        std::printf ("  %-8s %-8s %-8s  %-10s %s\n",
                     t.name.c_str(),
                     sectionName[(int) t.section],
                     t.isMatrix ? "true" : "false",
                     modulation ? "ModPage" : "SynthPage",
                     modulation == wantMod ? "ok" : "WRONG");
    }
    std::printf ("\n  %s\n", bad == 0
                     ? "MOD and MATRIX both get ModPage; nothing else does."
                     : "DISPATCH IS WRONG");
    return bad == 0 ? 0 : 1;
}
