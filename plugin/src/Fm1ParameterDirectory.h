// SPDX-License-Identifier: GPL-3.0-only
//
// WHAT A PARAMETER IS, as the instrument itself describes it.
//
// Nothing in this plugin knows a parameter's name, range, kind or whereabouts.
// It asks this directory, and this directory is built from a DESCRIBE walk --
// the device's own records, parsed, never a table copied out of a header.
//
// Two ways it can be built, and the first is now the normal one:
//
//   buildFromDescriptors()  THE DEVICE-TOLD FORM. BR_C_DESCRIBE (0x0A) answers
//                           in BR_R_DESC (0x47) frames whose payloads
//                           concatenate into a record stream, closed by
//                           BR_R_END with a CRC16 over the concatenation.
//                           Records are TAG, LEN, payload -- 01 BLOCK,
//                           02 CTRL, 03 FIELD -- so a tag this host does not
//                           know is skipped by its own length, and a field
//                           appended after a name is skipped the same way.
//                           isAuthoritative() is true.
//
//   buildFromInfo()         THE GEOMETRIC FALLBACK, for a device older than
//                           the parameter address. The INFO reply's counts
//                           alone say WHERE every byte lives and nothing about
//                           WHAT it is, so names come out as "V1 P07" / "G145"
//                           and isAuthoritative() is false. No automation
//                           parameter may be published from this form.
//
// THE ADDRESS IS THE IDENTITY. A parameter is (block, instance, control) --
// three bytes the firmware guarantees stable across stride and table changes
// -- and never its position in the walk. A host ID built from walk order
// silently repoints every saved automation lane the first time a table grows,
// which is the whole reason the firmware side of this exists.

#pragma once

#include "Fm1Protocol.h"
#include "Fm1Value.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace fm1
{

// The stable address. Three bytes, packed into a 24-bit integer in the one
// order the whole plugin uses.
struct Address
{
    uint8_t block    = 0;
    uint8_t instance = 0;
    uint8_t control  = 0;

    uint32_t toInt() const
    {
        return (static_cast<uint32_t> (block) << 16)
             | (static_cast<uint32_t> (instance) << 8)
             | static_cast<uint32_t> (control);
    }
    static Address fromInt (uint32_t v)
    {
        return { static_cast<uint8_t> ((v >> 16) & 0xFF),
                 static_cast<uint8_t> ((v >> 8) & 0xFF),
                 static_cast<uint8_t> (v & 0xFF) };
    }
    bool operator== (const Address& o) const { return toInt() == o.toInt(); }
    bool operator< (const Address& o) const { return toInt() < o.toInt(); }
};

// THE HOST-FACING PARAMETER ID, and the argument for its exact shape.
//
// "p" followed by six characters from 'A'..'P', one per nibble of the address,
// most significant first. (5, 0, 9) is 0x050009 is "pAFAAAJ".
//
// WHY THIS EXACT SPELLING: the string is not what a VST3 host stores. JUCE
// turns it into a Steinberg ParamID with
//     (uint32) juce::String::hashCode() & 0x7fffffff
// and juce::String::hashCode() is `h = h * 31 + codepoint` in 32-bit
// wraparound -- a hash with no injectivity guarantee at all. A collision would
// mean two parameters silently sharing one automation lane, which is precisely
// the failure the stable address was introduced to prevent, so the spelling is
// chosen so that a collision is impossible rather than improbable:
//
//   * The string is seven ASCII characters, so the hash is exactly
//         'p' * 31^6  +  sum over k of (65 + nibble_k) * 31^(5-k)
//     -- there is no length variation to collapse two different addresses.
//   * The nibble part is therefore a POSITIONAL NUMERAL in base 31 whose
//     digits are restricted to 0..15. Any positional numeral with digits
//     below its base is injective, so no two addresses share a nibble sum.
//   * That sum is at most 15 * (31^5 + ... + 31^0) = 443751840, which is below
//     2^29. It cannot wrap 2^32, so the modular arithmetic does not fold it...
//   * ...and because every difference between two sums is under 2^29, no pair
//     can differ by exactly 2^31 either -- which is the only way the
//     & 0x7fffffff mask could bring two distinct hashes together.
//
// So the argument is arithmetic, not luck. It is ALSO checked the brute way:
// plugin/tests/protocol_selftest.cpp generates all 16777216 possible triples,
// hashes each exactly as JUCE will, sorts and looks for a duplicate, on every
// build -- and plugin/tests/automation_test.cpp asserts that the replica of
// hashCode() used for that proof still equals the real one.
std::string paramStringId (const Address& a);

// Reads one back. Returns false if the string is not one of ours.
bool parseParamStringId (const std::string& s, Address& out);

// JUCE's hash, reproduced so the collision proof can run without JUCE. The
// equality with juce::String::hashCode() is asserted in the JUCE-linked tests.
uint32_t juceStringHash (const std::string& s);

// What a VST3 host actually keys an automation lane on.
inline uint32_t vst3ParamId (const Address& a)
{
    return juceStringHash (paramStringId (a)) & 0x7FFFFFFFu;
}

// br_desc_ctrl's flag byte.
inline constexpr uint8_t kCtrlDynamic = 0x01;   // name and kind follow the loaded TYPE
inline constexpr uint8_t kCtrlInert   = 0x02;   // ... and this type does not use the slot

// br_desc_block's flag byte.
inline constexpr uint8_t kBlockVoice  = 0x01;   // instances are voice-major

struct BlockInfo
{
    int         id    = 0;
    int         flags = 0;
    int         per   = 0;      // instances per voice, when kBlockVoice
    int         ninst = 0;
    int         nctl  = 0;
    std::string name;

    bool hasDynamicControls = false;   // filled by the directory, not the device

    // ... and so is this: does anything in this block read its numbers from a
    // set the device flagged a snapshot? A reverb's DECAY answers yes and
    // changes no name at all when the ROOM moves, which is why the refresh
    // cannot be driven by names.
    bool hasDynamicValues = false;
};

struct PatchField
{
    int offset = 0;
    int length = 0;
};

// br_desc_eset's flag byte.
inline constexpr uint8_t kEsetDynamic = 0x01;   // members follow the loaded TYPEs
inline constexpr uint8_t kEsetBanded  = 0x02;   // members are RANGES of the knob
inline constexpr uint8_t kEsetCont    = 0x04;   // ONE MEMBER PER VALUE -- a knob
                                                // with a readout, never a list

// One enumeration's member names, assembled from however many records it took.
struct EnumSet
{
    std::vector<std::string> names;
    bool dynamic = false;       // 64 of the matrix's 140 targets name an FX
                                // slot and move with that channel's TYPE

    // A BANDED SET IS NOT AN ENUMERATION AND MUST NOT BE DRAWN AS ONE.
    //
    // Its control is still 0..127 and its members are RANGES of it. The
    // reverb's ROOM is four names across 128 steps, so member i is NOT
    // value i; `firsts[i]` is the lowest value that selects member i.
    //
    // Indexing a banded set by value would return the wrong word for 124 of
    // the 128 positions -- and the four it happened to get right would make
    // it look like it worked. Use bandAt() / bandFirst(), never names[value].
    bool banded = false;
    std::vector<int> firsts;    // same length as names when banded

    // CONTINUOUS: member i is the label for value i, all 128 of them.
    //
    // The opposite problem to banded, and it needs the opposite care. A
    // banded set decodes wrongly without its flag; this one decodes
    // perfectly without it -- names[value] is exactly right -- and then gets
    // drawn as a 128-item drop-down, because a set with labels looks like an
    // enumeration and nothing else on the wire says otherwise. The flag is
    // about the WIDGET, not the bytes. The delay's SPREAD is the case: a
    // fraction composed per knob position, swept rather than chosen.
    bool continuous = false;

    // Which member a control value lands in: the LAST breakpoint at or below
    // it. -1 when the set is not banded or carries no breakpoints.
    int bandAt (int value) const
    {
        if (! banded)
            return -1;
        int best = -1;
        for (size_t i = 0; i < firsts.size(); ++i)
            if (firsts[i] <= value)
                best = static_cast<int> (i);
        return best;
    }

    // The value to WRITE to select member i -- the bottom of its range, so
    // the device lands in the band the player actually clicked.
    int bandFirst (int i) const
    {
        return (i >= 0 && i < static_cast<int> (firsts.size()))
                   ? firsts[static_cast<size_t> (i)] : -1;
    }
};

struct ParameterEntry
{
    Address     addr;
    int         patchOffset = -1;   // off16 -- the control's byte in patch_t
    int         fineOffset  = -1;   // its Q8 fraction, or -1 when it has none
    int         maxValue    = 0;
    int         defValue    = 0;
    int         kind        = 0;    // the K_* number; opaque to this host
    int         flags       = 0;    // kCtrlDynamic / kCtrlInert
    std::string name;               // the device's label, possibly dynamic
    std::string blockName;

    // Filled from the block record, so a host does not have to know that an
    // EQ band belongs to a voice: a voice-major block numbers its instances
    // voice-major, and `per` is how many of them each voice owns.
    int voice = -1;                 // -1 when the block is not per-voice
    int sub   = 0;                  // the instance within that voice, or the
                                    // plain instance for a global block
    int instancesInBlock = 1;

    // THE ENUMERATION'S MEMBERS, spelled the way the panel spells them.
    //
    // The device sends label SETS (BR_D_ESET) and a control says which set it
    // draws from; the sets are joined to the controls here, so `MODSRC = 4`
    // renders as `MODSRC = LFO1`. A firmware from before label sets ends its
    // CTRL record after the name, `enumSet` reads as 0, and every enumeration
    // degrades to its integer -- which is what an older instrument will
    // always do and is why nothing here requires the labels to exist.
    int enumSet = 0;                // the set id, or 0 for "not an enumeration"
    std::vector<std::string> enumLabels;
    bool hasLabels() const { return ! enumLabels.empty(); }
    std::string labelFor (int value) const;

    // BANDED: the labels name RANGES of this control, not values of it.
    //
    // The reverb's ROOM is four names across a 0..127 knob. The control is
    // still 0..127 everywhere that matters -- the wire, the patch, the
    // automation lane -- so this is a DISPLAY fact and nothing else. What
    // changes is the join: member i covers values from bandFirsts[i] up to
    // the next breakpoint, so the current member is the last breakpoint at
    // or below the value and NOT enumLabels[value].
    //
    // hasLabels() is deliberately true for a banded control: it does have
    // labels, and every caller that only wants to show the right word keeps
    // working through labelFor(). A caller that builds a CHOICE needs
    // isBanded() so it writes bandValue(i) rather than i.
    std::vector<int> bandFirsts;
    bool isBanded() const { return ! bandFirsts.empty(); }

    // CONTINUOUS: the labels are one-per-value and this is a SWEPT control.
    //
    // hasLabels() is true, exactly as it is for a banded control, and
    // labelFor() is already right -- an unbanded set resolves by index,
    // which is what one-per-value means. The only caller that must know is
    // the one choosing a widget: without this it reads "has labels" as
    // "is an enumeration" and builds a drop-down of 128 fractions.
    bool continuousLabels = false;
    bool isContinuous() const { return continuousLabels; }

    // Which labelled member `value` falls in, or -1 when not banded.
    int bandIndexFor (int value) const
    {
        int best = -1;
        for (size_t i = 0; i < bandFirsts.size(); ++i)
            if (bandFirsts[i] <= value)
                best = static_cast<int> (i);
        return best;
    }

    // The value to WRITE to land in member i -- the bottom of its range.
    int bandValue (int i) const
    {
        return (i >= 0 && i < static_cast<int> (bandFirsts.size()))
                   ? bandFirsts[static_cast<size_t> (i)] : -1;
    }

    // THE REAL VALUE OF EACH KNOB POSITION, when the device sends one.
    //
    // Joined by set id exactly as the labels are, and for the same reason:
    // every ATTACK on the instrument shares one knob-to-milliseconds map, so
    // that is one list on the wire rather than four. A firmware from before
    // value sets ends its CTRL record after the enum set id (or after the
    // name), `valueSet` reads as 0, and the control shows the raw 0..127 the
    // instrument has always shown -- which is the honest degradation and is
    // why nothing here requires the values to exist.
    //
    // Held by pointer because a directory is copied around -- the bridge hands
    // out snapshots, every page keeps its own -- and 494 controls sharing a
    // dozen 128-entry tables should not mean 494 copies of them. joinValues()
    // always publishes a FRESH pointer, so a copy of a directory can never see
    // a set mutate underneath it.
    int valueSet = 0;
    std::shared_ptr<const ValueSet> values;

    bool hasValues() const { return values != nullptr && ! values->empty(); }
    bool hasValueFor (int v) const { return values != nullptr && values->has (v); }

    // "1.2 kHz" / "540 ms" / "-12 ct", or empty when this position has no
    // value. Never a fabricated number: a position no record covered reads
    // as nothing here and the caller prints the raw integer instead.
    std::string valueText (int v) const
    {
        return values != nullptr ? values->textFor (v) : std::string();
    }

    bool isDynamic() const { return (flags & kCtrlDynamic) != 0; }
    bool isInert() const { return (flags & kCtrlInert) != 0; }

    // What a host should show, built from what the device said rather than
    // from a layout table:
    //
    //   V2 EQ3 FREQ     a voice-major block -- the voice, then the device's
    //                   own label, which already names the band
    //   FX1 TYPE        a global block whose label already names the channel
    //   FX1 S11 DECAY   ... except a DYNAMIC slot, which keeps its slot
    //                   number, because that label is the one thing a TYPE
    //                   change can move and Ableton Live will not re-read it
    //   MD6 SOURCE      a global block whose label does not name the instance
    //   MASTER          a block with exactly one instance names nothing
    std::string displayName() const;

    // Every control on this instrument is a uint8 clamped to `max`, so every
    // one of them is discrete with this many steps. Nothing here is a float.
    int numSteps() const { return maxValue + 1; }
};

class ParameterDirectory
{
public:
    ParameterDirectory() = default;

    // THE DEVICE-TOLD FORM. `stream` is the concatenation of the DESC frame
    // payloads, already CRC-checked by the caller. Returns false if the stream
    // is malformed or names no controls.
    bool buildFromDescriptors (const DeviceInfo& info, const std::vector<uint8_t>& stream);

    // A narrow re-walk -- DESCRIBE <block> [<instance>] -- merged into an
    // existing directory. Only name, kind and flags can move; the address,
    // the offset and the range cannot, and a record that disagrees about any
    // of those is rejected rather than applied. Returns the number of entries
    // whose NAME actually changed, so a caller knows whether a host needs
    // telling at all.
    int mergeDescriptors (const std::vector<uint8_t>& stream, bool& rejected);

    // The fallback, unchanged: positional names from the INFO counts alone.
    bool buildFromInfo (const DeviceInfo& info);

    void clear();

    bool isBuilt() const { return built; }
    bool isAuthoritative() const { return authoritative; }
    const DeviceInfo& info() const { return nfo; }

    int size() const { return static_cast<int> (entries.size()); }
    const ParameterEntry& operator[] (int i) const { return entries[static_cast<size_t> (i)]; }
    const std::vector<ParameterEntry>& all() const { return entries; }

    const std::vector<BlockInfo>& blocks() const { return blockList; }
    const BlockInfo* block (int id) const;

    // The patch image's own shape, as the device measured it off patch_t.
    // Empty on a directory built from INFO alone.
    const std::map<std::string, PatchField>& fields() const { return fieldMap; }
    const PatchField* field (const std::string& name) const;

    const std::map<int, EnumSet>& enumSets() const { return esets; }
    int labelledControlCount() const;

    const std::map<int, ValueSet>& valueSets() const { return vsets; }
    int valuedControlCount() const;

    // VALUE RECORDS THIS HOST COULD NOT READ -- a format byte it does not
    // know, or declared fields that do not account for exactly the bytes
    // present. Counted rather than ignored, because the visible symptom
    // ("this knob still reads 0..127") is indistinguishable from an older
    // firmware, and the two want different answers from whoever is looking.
    int unreadableValueRecords() const { return badVsets; }

    // Does any control in this block draw on a label set whose members move
    // with the patch? Used to decide what else has to be re-read when an
    // effect TYPE changes, without this host knowing what MODTGT is.
    bool usesDynamicLabels (int blockId) const;

    // The same question about the NUMBERS. A reverb's DECAY is called DECAY
    // whatever ROOM is loaded -- no label moves at all -- while every one of
    // its 128 seconds readings moves. A refresh driven by label movement
    // alone would leave those stale, which is the one failure this must not
    // ship with.
    bool usesDynamicValues (int blockId) const;

    int indexForAddress (const Address& a) const;

    // A patch byte -> the entry that owns it. Covers both the control's own
    // byte and its Q8 fraction; `isFine` says which was hit, because a
    // fraction must not be written into a host parameter that holds the
    // coarse value.
    int indexForOffset (int patchOffset, bool* isFine = nullptr) const;

    std::string describeOffset (int patchOffset) const;

    // Computed, never typed: what an automation layer publishes.
    int automatableCount() const { return static_cast<int> (entries.size()); }

    // Set when a stream was parsed; carried so a profile can be re-saved
    // byte-for-byte as the device wrote it.
    const std::vector<uint8_t>& rawStream() const { return raw; }

private:
    void indexEverything();
    bool takeEset (const std::vector<uint8_t>& payload, bool* changed = nullptr);
    bool takeVset (const std::vector<uint8_t>& payload, bool* changed = nullptr);
    void joinLabels();
    void joinValues();

    DeviceInfo nfo;
    std::vector<ParameterEntry> entries;
    std::vector<BlockInfo> blockList;
    std::map<std::string, PatchField> fieldMap;
    std::map<int, EnumSet> esets;
    std::map<int, ValueSet> vsets;
    int badVsets = 0;
    std::map<uint32_t, int> addrToIndex;
    std::vector<int> offsetToIndex;     // -1, or index; parallel to the image
    std::vector<char> offsetIsFine;
    std::vector<uint8_t> raw;
    bool built = false;
    bool authoritative = false;
};

} // namespace fm1
