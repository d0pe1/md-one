// SPDX-License-Identifier: GPL-3.0-only
//
// THE ONE PLACE THE PLUGIN'S SHAPE IS DESCRIBED.
//
// Every control the device reports has to be clustered into something a
// person can use. The instrument answered that question once, with menus, and
// this file used to mirror them -- EDIT, LFO, ENV, MENV, FX, GLO, MIX, MTX.
// docs/PLUGIN_DESIGN.md Section 3 is the argument for why that was the right
// first move and is the wrong steady state: the menus are a consequence of a
// 240x240 screen and four knobs a page, none of which exist in a 1440 px
// window, and the owner is reworking them anyway.
//
// So: KEEP THE WORDS AND THE WITHIN-GROUP ORDER, BREAK THE NAVIGATION. Every
// control still carries the device's own name, every group is still a device
// page in the device's order, and the tabs are now the plugin's own:
//
//   PATCH   a digest (Section 10 step 10 -- it has no rules here yet)
//   VOICE   the EDIT menu plus the VCA envelope folded back in
//   MOD     the four LFOs and the four modulation envelopes
//   MATRIX  the 32 routing slots, on a tab of their own again
//   FX      four channels, routing and 16 slots
//   MIX     the four mixer buses and the master strip GLOBAL dissolved into
//   OTHER   the safety net, and it exists only when it has something in it
//
// MATRIX CAME BACK, and that reverses what step 6 did. The merge put the
// table on MOD on the argument that a modulator and the rows it drives are
// one object. The argument survives the reversal -- what did not survive is
// the screen: the table, a 14-chip strip and a full modulator editor on one
// page left all three cramped, and the half of the merge that was actually
// worth having (click a row's source chip, land on that modulator) is a
// navigation gesture, not a shared tab. So the matrix is its own page again
// and MOD is the modulators'. See docs/PLUGIN_DESIGN.md Section 3.
//
// WHAT THIS IS KEYED ON, and why that is not a mirrored table. A rule matches
// a control by its BLOCK NAME and its CONTROL INDEX -- which is two thirds of
// the (block, instance, control) address the firmware guarantees stable
// across stride and table changes. Keying layout on the published address is
// keying on the contract. It is not the same thing as copying FM1_PDEF's
// contents here, which would go stale the first time a parameter was added.
//
// THE THIRD BYTE -- THE INSTANCE -- IS NOT A KEY AND MUST NOT BECOME ONE, but
// it IS allowed to name a group. `splitByInstance` below is the whole of
// that: a rule says "one group per instance of this block" and the groups are
// numbered from the instance the descriptor already carries. No rule anywhere
// says "instance 2"; a firmware that grows a fourth EQ band gets a fourth
// band group with no edit here.
//
// WHAT HAPPENS WHEN IT DOES GO STALE ANYWAY. A control that matches no rule
// is not dropped and is not guessed at: it lands in an "OTHER" tab under its
// block's name, visible and editable. A firmware that inserts a control shows
// it in the wrong-ish place rather than hiding it, which is the failure mode
// to want.
//
// RE-CLUSTERING. Everything about the arrangement is in kRules below. Moving
// a group to another tab, splitting one, or renaming a tab is a line there and
// nothing anywhere else -- which matters because a separate session is
// reworking the instrument's own menus and this will have to follow.
//
// NO JUCE IN HERE. Fm1Layout.cpp is part of mdone_protocol, the static library
// the byte-for-byte protocol tests link without a GUI framework anywhere near
// them (plugin/CMakeLists.txt says so and means it). `Section` therefore comes
// from Fm1Section.h, which has no JUCE in it either and is included by the
// look and feel as well -- one definition, two readers, nothing to drift.
//
// It used to be declared opaquely here with its members spelled as ordinals in
// `namespace sec`, held together by nine static_asserts in the one translation
// unit that saw both headers. That is what Fm1Section.h replaced.

#pragma once

#include "Fm1ParameterDirectory.h"
#include "Fm1Section.h"

#include <string>
#include <vector>

namespace fm1
{

// How a control is drawn. Decided from what the device said about it, with
// the layout allowed to override where the range alone is misleading.
enum class Widget
{
    automatic,  // decide from the descriptor
    knob,       // a rotary with a typable value box
    combo,      // a drop-down: one entry per step
    toggle,     // a two-state switch
    slider,     // a horizontal bar, for a value read against its neighbours
};

struct LayoutRule
{
    const char* tab;        // tab title
    const char* group;      // the box inside it; "" puts the control loose
    const char* block;      // the device's block name, matched exactly
    int         ctlFrom;    // inclusive control index, or -1 for "any"
    int         ctlTo;
    Section     section = sec::none;    // the group's hue family
    Widget      widget  = Widget::automatic;

    // ONE GROUP PER INSTANCE, NAMED FROM THE INSTANCE.
    //
    // THE BUG THIS FIXES IS STRUCTURAL AND THE EQ IS WHERE IT SHOWED. Three
    // bands of five controls were ONE group of fifteen flowing into a grid
    // four wide, so a band boundary fell mid-row:
    //
    //     MODE FREQ GAIN RES | MIX MODE FREQ GAIN | RES MIX MODE FREQ
    //
    // Nothing in that is readable, and no amount of rendering rescues it,
    // because the thing that is wrong is the grouping. With this set, the
    // rule makes one group per band instead and each is five controls, which
    // is one set per box.
    //
    // THE NUMBER COMES FROM THE DESCRIPTOR, NOT FROM A TABLE. `group` is a
    // stem and the instance supplies the rest -- "EQ BAND" becomes "EQ
    // BAND 1", "EQ BAND 2", "EQ BAND 3" -- using ParameterEntry::sub, which
    // for a voice-major block is the instance WITHIN the voice (the band)
    // and for a global block is the plain instance (the mixer channel, the
    // output cable). So this file never names a band and a firmware that
    // adds one needs no edit here.
    //
    // IT IS ALSO WHAT PUTS THE NUMBER BACK ON THE CONTROL. The device's own
    // labels do carry it -- "EQ3 FREQ", "MIX1 LVL", "OUT2 SEND" -- but a
    // caption strips the instance prefix, on purpose, because the same
    // prefix repeated down every cell is noise. Strip it with the set
    // unnamed and MIX1 LVL and MIX3 LVL both read "LVL" and nothing on the
    // page tells them apart. The group carries the number exactly once,
    // which is where it belongs.
    bool        splitByInstance = false;

    // ONE PARAMETER, TWO WIDGETS. Placement is first-match-wins -- a control
    // an earlier rule claimed is skipped by every later one -- which is what
    // keeps a control from appearing twice by accident. A rule that WANTS the
    // duplicate says so here, and then the two widgets are kept in step by
    // the attachment, because they are bound to the same parameter.
    //
    // THIS FIELD EXISTS BECAUSE ITS ABSENCE WAS A SILENT BUG. The old table
    // carried a comment claiming MASTER and OUT GAIN appeared on both MIX and
    // GLOBAL; they did not. The MIX rules claimed GLOBAL controls 0 and 3
    // first, so the GLOBAL rule only ever received 1 and 2 and MASTER was
    // missing from the GLOBAL tab entirely -- for as long as the comment said
    // otherwise. A rule that asks for a control someone else already took
    // must say so out loud or get nothing, and now it can.
    //
    // A shared rule must be written AFTER the rule that owns the control,
    // because whichever runs first is the one that reaches it.
    bool        shared  = false;
};

// One control, placed.
struct Placement
{
    int    entryIndex = -1;     // into ParameterDirectory
    int    tab = 0;
    int    group = 0;
    Widget widget = Widget::knob;
};

struct Group
{
    std::string name;
    std::vector<int> entries;       // indices into ParameterDirectory
    std::string blockName;          // when every entry shares one

    // HOW MANY INSTANCES THIS BOX IS CARRYING -- the count of distinct `sub`
    // values among its entries, which for a splitByInstance group is one.
    // It used to be computed as `max(sub) + 1`, which said the same thing
    // only because every group held a dense run starting at zero. A group
    // that holds band three alone holds ONE instance, not three, and the
    // page decides whether to draw a selector from this number.
    int instances = 1;
    std::vector<Widget> widgets;    // parallel to entries; the rule's choice
    Section section = sec::none;    // from the first rule that opened the group
};

struct Tab
{
    std::string name;
    std::vector<Group> groups;

    // The tab's own hue: its first group's, which is its first rule's. The
    // tab button wears it so that the tab bar and the page agree before you
    // read either (PLUGIN_DESIGN.md Section 2, u-he).
    Section section = sec::none;

    // A tab whose controls all belong to voices gets a voice selector; one
    // drawn entirely from a single multi-instance block gets one selector for
    // the whole tab (an FX channel is one channel across both its groups).
    // Both are discovered from the entries, never declared.
    bool perVoice = false;
    int  voices = 0;

    bool sharedInstance = false;    // one selector for every group here
    int  instances = 0;
    std::string instanceNoun;       // "FX" -- the block's own name

    // The matrix wants a table, not a wall of knobs.
    bool isMatrix = false;
};

class Layout
{
public:
    // Builds the whole arrangement from a directory. Safe on an empty or
    // non-authoritative directory: the result is simply empty.
    void build (const ParameterDirectory&);

    const std::vector<Tab>& tabs() const { return tabList; }
    bool isEmpty() const { return tabList.empty(); }

    // How many controls found no rule and ended up in OTHER. Reported in the
    // UI, because a non-zero count means the firmware and this file have
    // drifted apart and somebody should look.
    int unplacedCount() const { return unplaced; }

    // The widget a control gets when no rule overrides it.
    static Widget automaticWidget (const ParameterEntry&);

    // The hue a tab wears, by NAME, straight out of the same rule table its
    // groups are tinted from.
    //
    // By name and not by Tab, because the one caller is the look and feel's
    // drawTabButton, which is handed a juce::TabBarButton and never the Tab
    // behind it. It cannot drift from Tab::section: both are the first rule
    // written for that tab. A name no rule mentions -- Device, Librarian,
    // Telemetry, All, OTHER -- has no section, which is correct: those are
    // plugin utilities rather than instrument pages (Section 3).
    static Section sectionForTab (const std::string& tabName);

private:
    std::vector<Tab> tabList;
    int unplaced = 0;
};

} // namespace fm1
