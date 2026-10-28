// SPDX-License-Identifier: GPL-3.0-only
//
// THE ONE PLACE THE PLUGIN'S SHAPE IS DESCRIBED.
//
// 494 controls have to be clustered into something a person can use, and the
// instrument already answered that question once: it has menus, and the owner
// knows them. So the tabs here mirror dsp/engine/fm1_pages.h's menu model --
// EDIT, ENV, LFO(modulators), MOD(matrix), FX, MIX, GLO -- rather than
// inventing a second organisation nobody has learned.
//
// WHAT THIS IS KEYED ON, and why that is not a mirrored table. A rule matches
// a control by its BLOCK NAME and its CONTROL INDEX -- which is two thirds of
// the (block, instance, control) address the firmware guarantees stable
// across stride and table changes. Keying layout on the published address is
// keying on the contract. It is not the same thing as copying FM1_PDEF's
// contents here, which would go stale the first time a parameter was added.
//
// WHAT HAPPENS WHEN IT DOES GO STALE ANYWAY. A control that matches no rule
// is not dropped and is not guessed at: it lands in an "OTHER" tab under its
// block's name, visible and editable. A firmware that inserts a control shows
// it in the wrong-ish place rather than hiding it, which is the failure mode
// to want.
//
// RE-CLUSTERING. Everything about the arrangement is in kRules below. Moving
// a group to another tab, splitting one, or renaming a tab is a line here and
// nothing anywhere else -- which matters because a separate session is
// reworking the instrument's own menus and this will have to follow.

#pragma once

#include "Fm1ParameterDirectory.h"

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
    Widget      widget = Widget::automatic;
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
    int instances = 1;              // distinct `sub` values among the entries
    std::vector<Widget> widgets;    // parallel to entries; the rule's choice
};

struct Tab
{
    std::string name;
    std::vector<Group> groups;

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

private:
    std::vector<Tab> tabList;
    int unplaced = 0;
};

} // namespace fm1
