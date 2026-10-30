// SPDX-License-Identifier: GPL-3.0-only
//
// WHICH FAMILY A GROUP BELONGS TO, and nothing else.
//
// docs/PLUGIN_DESIGN.md §6's hue table, as a type. A section is WHERE a
// control lives; the look and feel turns it into an 8 % wash over bg.group, a
// 2 px fully saturated top edge and a caption at 70 %. It is NOT a source hue
// -- see the rule at the top of Fm1LookAndFeel.h, which is the one thing two
// implementers get wrong.
//
// WHY THIS FILE EXISTS. The enum has two readers that cannot see each other:
//
//   Fm1Layout.*        compiled into mdone_protocol, the static library the
//                      byte-for-byte protocol tests link with NO JUCE INCLUDE
//                      PATH AT ALL. It carries the Section on every rule.
//   Fm1LookAndFeel.*   opens with <juce_gui_basics/juce_gui_basics.h> and
//                      turns a Section into colours.
//
// Until now the enum was DEFINED in Fm1LookAndFeel.h and merely DECLARED --
// opaquely -- in Fm1Layout.h, with its members spelled there as ordinals in
// `namespace sec` and nine static_asserts in the one translation unit that
// saw both headers holding the two lists together. That worked and said so
// honestly, but it meant the enumerator list was written twice and the
// agreement was checked rather than guaranteed.
//
// This header is the fix the comment there asked for: ONE definition, in a
// file with no JUCE in it, included by both sides. There is now nothing to
// drift and nothing to assert.
//
// NOTHING MAY BE ADDED HERE. Not a function, not an include, not a juce::
// anything -- the moment this header needs a JUCE type it stops being
// includable from mdone_protocol and the problem comes straight back.

#pragma once

namespace fm1
{

enum class Section
{
    none,       // no tint; the group paints bg.group bare
    voice,      // OSC / PITCH / voice character   amber
    filter,     // FILTER 1, FILTER 2, EQ          green
    amp,        // AMP / ENV                       blue
    mod,        // LFOs and mod envelopes          violet
    matrix,     // the modulation matrix           magenta
    fx,         // FX, SLOTS                       teal
    mix,        // MIX, ROUTE, master              slate
    device,     // device-originated events        cool white
};

// THE OLD SPELLING, KEPT ALIVE ON PURPOSE AND ONLY FOR A ROUND.
//
// `sec::voice` was how Fm1Layout.h spelled an enumerator it could not see the
// definition of. The definition is now right above, so these are plain
// aliases for the real enumerators -- same type, same value, no cast. They
// stay because kRules in Fm1Layout.cpp is written in them and that table
// belongs to another round; the next edit to it should spell `Section::voice`
// and delete this block.
//
// Consequence worth stating out loud: the nine static_asserts in
// Fm1SynthPages.cpp that used to hold the two lists together are now
// tautologies -- `Section::voice == Section::voice`. They are harmless and
// they are no longer load-bearing. They should go with this block.
namespace sec
{
inline constexpr Section none   = Section::none;
inline constexpr Section voice  = Section::voice;   // OSC, PITCH   amber
inline constexpr Section filter = Section::filter;  // F1, F2, EQ   green
inline constexpr Section amp    = Section::amp;     // AMP, ENV     blue
inline constexpr Section mod    = Section::mod;     // LFO, MENV    violet
inline constexpr Section matrix = Section::matrix;  // the matrix   magenta
inline constexpr Section fx     = Section::fx;      // FX, SLOTS    teal
inline constexpr Section mix    = Section::mix;     // MIX, ROUTE   slate
inline constexpr Section device = Section::device;  // from the wire
} // namespace sec

} // namespace fm1
