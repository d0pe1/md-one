// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1ParameterDirectory.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace fm1
{

namespace
{
std::string fmt (const char* f, int a, int b = 0)
{
    char buf[80];
    std::snprintf (buf, sizeof buf, f, a, b);
    return std::string (buf);
}

// br_desc_name: one length byte, then that many characters.
bool readName (const std::vector<uint8_t>& p, size_t at, std::string& out)
{
    if (at >= p.size())
        return false;
    const size_t n = p[at];
    if (at + 1 + n > p.size())
        return false;
    out.assign (p.begin() + static_cast<long> (at + 1),
                p.begin() + static_cast<long> (at + 1 + n));
    return true;
}

constexpr uint8_t kTagBlock = 0x01;
constexpr uint8_t kTagCtrl  = 0x02;
constexpr uint8_t kTagField = 0x03;
constexpr uint8_t kTagEset  = 0x04;     // a label set, possibly over several records
constexpr uint8_t kTagVset  = 0x05;     // a VALUE set, the same way
constexpr uint8_t kEsetNone = 0x00;
constexpr uint8_t kVsetNone = 0x00;

struct Record
{
    uint8_t tag = 0;
    std::vector<uint8_t> payload;
};

// TAG, LEN, payload. A record whose length runs off the end means the stream
// was truncated, and taking what there is would build a directory that is
// quietly short -- so it is a failure, not a shrug.
bool splitRecords (const std::vector<uint8_t>& s, std::vector<Record>& out)
{
    size_t i = 0;
    while (i + 2 <= s.size())
    {
        Record r;
        r.tag = s[i];
        const size_t n = s[i + 1];
        if (i + 2 + n > s.size())
            return false;
        r.payload.assign (s.begin() + static_cast<long> (i + 2),
                          s.begin() + static_cast<long> (i + 2 + n));
        i += 2 + n;
        out.push_back (std::move (r));
    }
    return i == s.size();
}
} // namespace

// --- the id ----------------------------------------------------------------

std::string paramStringId (const Address& a)
{
    const uint32_t v = a.toInt();
    std::string s (7, 'p');
    for (int k = 0; k < 6; ++k)
        s[static_cast<size_t> (1 + k)] =
            static_cast<char> ('A' + ((v >> (20 - 4 * k)) & 0xF));
    return s;
}

bool parseParamStringId (const std::string& s, Address& out)
{
    if (s.size() != 7 || s[0] != 'p')
        return false;
    uint32_t v = 0;
    for (int k = 0; k < 6; ++k)
    {
        const char c = s[static_cast<size_t> (1 + k)];
        if (c < 'A' || c > 'P')
            return false;
        v = (v << 4) | static_cast<uint32_t> (c - 'A');
    }
    out = Address::fromInt (v);
    return true;
}

uint32_t juceStringHash (const std::string& s)
{
    // juce::String::hashCode() is HashGenerator<uint32>:
    //     result = 31 * result + codepoint
    // in 32-bit wraparound. Our ids are ASCII, so a byte is a code point. The
    // JUCE-linked tests assert this agrees with the real thing for a sample of
    // addresses, because a replica that drifts would be proving something
    // about a function nobody uses.
    uint32_t r = 0;
    for (unsigned char c : s)
        r = r * 31u + static_cast<uint32_t> (c);
    return r;
}

// --- entries ---------------------------------------------------------------

std::string ParameterEntry::labelFor (int value) const
{
    // A BANDED CONTROL IS LOOKED UP BY RANGE, and getting this wrong is the
    // quiet kind of wrong: indexing ROOM's four names by a 0..127 value
    // returns the right word for four positions and the wrong one -- or no
    // word at all -- for the other 124.
    if (isBanded())
    {
        const int i = bandIndexFor (value);
        if (i >= 0 && i < static_cast<int> (enumLabels.size()))
            return enumLabels[static_cast<size_t> (i)];
        return std::to_string (value);
    }
    if (value >= 0 && value < static_cast<int> (enumLabels.size()))
        return enumLabels[static_cast<size_t> (value)];
    return std::to_string (value);
}

std::string ParameterEntry::displayName() const
{
    const std::string blk = blockName.empty() ? fmt ("B%d", addr.block) : blockName;
    const std::string label = isInert() ? "(unused)"
                            : (name.empty() ? fmt ("c%d", addr.control) : name);

    // Does the device's own label already name the instance? Every static
    // label in this firmware does -- "EQ1 FREQ", "LFO1 RATE", "FX1 TYPE" --
    // and the dynamic FX slots do not, because fm1_fx_pname has no channel to
    // name. Tested rather than assumed, so a firmware that changes its mind
    // about that produces a redundant prefix rather than a wrong one.
    const bool labelNamesInstance =
        label.size() >= blk.size() && label.compare (0, blk.size(), blk) == 0;

    std::string out;
    if (voice >= 0)
        out += "V" + std::to_string (voice + 1) + " ";
    if (! labelNamesInstance && instancesInBlock > 1)
        out += blk + std::to_string (sub + 1) + " ";

    // A DYNAMIC slot keeps its slot number. That label is the one thing a
    // TYPE change can move, and Ableton Live does not re-read parameter names
    // after creating a device -- so the number is what keeps a stale "DECAY"
    // from being mistaken for a different slot.
    if (isDynamic())
        out += fmt ("S%02d ", addr.control);

    return out + label;
}

// --- building --------------------------------------------------------------

void ParameterDirectory::clear()
{
    entries.clear();
    blockList.clear();
    fieldMap.clear();
    esets.clear();
    vsets.clear();
    badVsets = 0;
    addrToIndex.clear();
    offsetToIndex.clear();
    offsetIsFine.clear();
    raw.clear();
    built = false;
    authoritative = false;
    nfo = DeviceInfo{};
}

bool ParameterDirectory::buildFromDescriptors (const DeviceInfo& info,
                                               const std::vector<uint8_t>& stream)
{
    std::vector<Record> recs;
    if (! splitRecords (stream, recs))
        return false;

    clear();
    nfo = info;

    std::map<int, BlockInfo> byId;

    for (const auto& r : recs)
    {
        const auto& p = r.payload;
        if (r.tag == kTagField)
        {
            if (p.size() < 5)
                return false;
            PatchField f;
            f.offset = p[0] | (p[1] << 8);
            f.length = p[2] | (p[3] << 8);
            std::string nm;
            if (! readName (p, 4, nm))
                return false;
            fieldMap[nm] = f;
        }
        else if (r.tag == kTagBlock)
        {
            if (p.size() < 6)
                return false;
            BlockInfo b;
            b.id = p[0];
            b.flags = p[1];
            b.per = p[2];
            b.ninst = p[3];
            b.nctl = p[4];
            if (! readName (p, 5, b.name))
                return false;
            byId[b.id] = b;
        }
        else if (r.tag == kTagCtrl)
        {
            if (p.size() < 10)
                return false;
            ParameterEntry e;
            e.addr = { p[0], p[1], p[2] };
            e.maxValue = p[3];
            e.defValue = p[4];
            e.kind = p[5];
            e.flags = p[6];
            e.patchOffset = p[7] | (p[8] << 8);
            if (! readName (p, 9, e.name))
                return false;
            // THE LABEL SET ID, APPENDED AFTER THE NAME -- which is the case
            // the name's length prefix exists for. A firmware from before
            // label sets simply ends the record here, and this reads as "no
            // set" rather than as a parse failure.
            const size_t afterName = 9 + 1 + p[9];
            e.enumSet = afterName < p.size() ? p[afterName] : kEsetNone;
            // AND THE VALUE SET ID AFTER THAT, by the same rule: a firmware
            // older than value sets ends the record one byte earlier and this
            // reads as "no values", not as a parse failure. A firmware older
            // than label sets ends it two bytes earlier and both read as none.
            e.valueSet = afterName + 1 < p.size() ? p[afterName + 1] : kVsetNone;
            entries.push_back (std::move (e));
        }
        else if (r.tag == kTagEset)
        {
            if (! takeEset (p))
                return false;
        }
        else if (r.tag == kTagVset)
        {
            // NOT A FAILURE WHEN IT WILL NOT PARSE. See the version-byte
            // argument in Fm1Value.h: a value record this host cannot read
            // must cost the player a unit, never a parameter set.
            takeVset (p);
        }
        // Any other tag is from a newer instrument and is skipped by its own
        // length, which is the whole reason the records carry one.
    }

    if (entries.empty())
        return false;

    for (auto& kv : byId)
        blockList.push_back (kv.second);
    for (auto& e : entries)
    {
        const auto* b = block (e.addr.block);
        if (b == nullptr)
            continue;
        e.blockName = b->name;
        e.instancesInBlock = b->ninst;
        // VOICE-MAJOR, as the block record says it is. `per` is how many
        // instances each voice owns, so an EQ band's voice is inst / 3 and a
        // cable's is inst / 4 -- arithmetic the device hands over rather than
        // a stride this host would otherwise have to know.
        if ((b->flags & kBlockVoice) != 0 && b->per > 0)
        {
            e.voice = e.addr.instance / b->per;
            e.sub = e.addr.instance % b->per;
            e.instancesInBlock = b->per;
        }
        else
        {
            e.sub = e.addr.instance;
        }
    }
    for (auto& b : blockList)
        for (const auto& e : entries)
            if (e.addr.block == b.id && e.isDynamic())
            {
                b.hasDynamicControls = true;
                break;
            }

    // THE Q8 FRACTION. The firmware states the rule rather than sending a
    // second offset: fine[] mirrors p[], so a voice control's fraction is at
    // fine.off + (ctrl.off - p.off). Applied only to controls that really are
    // inside p[]; a global has no fraction and must not be given one.
    const auto* pf = field ("p");
    const auto* ff = field ("fine");
    if (pf != nullptr && ff != nullptr && ff->length >= pf->length)
    {
        for (auto& e : entries)
        {
            const int d = e.patchOffset - pf->offset;
            if (d >= 0 && d < pf->length)
                e.fineOffset = ff->offset + d;
        }
    }

    joinLabels();
    joinValues();

    raw = stream;
    built = true;
    authoritative = true;
    indexEverything();

    // Every control must land on a byte the image actually has, and no two
    // may claim the same one. A directory that fails this would write a
    // parameter into another parameter's byte.
    if (static_cast<int> (addrToIndex.size()) != static_cast<int> (entries.size()))
    {
        clear();
        return false;
    }
    return true;
}

int ParameterDirectory::mergeDescriptors (const std::vector<uint8_t>& stream, bool& rejected)
{
    rejected = false;
    std::vector<Record> recs;
    if (! built || ! splitRecords (stream, recs))
    {
        rejected = true;
        return 0;
    }

    int renamed = 0;
    bool labelsMoved = false;
    bool valuesMoved = false;

    // A THIRD THING CAN MOVE, AND IT IS NOT A SET AT ALL -- IT IS A REFERENCE.
    //
    // The two flags above ask "did a set's CONTENTS move", which is the right
    // question for a reverb's ROOM: DECAY keeps its name and its set, and all
    // 128 of that set's seconds readings change. It is the wrong question for
    // an effect TYPE. A value set is per KIND -- the device hands out one
    // table for hertz, one for milliseconds, one for bits -- and what a TYPE
    // change moves is the slot's KIND, so the slot comes back pointing at a
    // DIFFERENT set. Both tables were already perfectly correct and not one
    // number in either of them moved.
    //
    // So a merge that re-joined only when a set's contents moved left the slot
    // holding the pointer it was built with: a delay's TIME reading out of the
    // crusher's sample-rate table, in hertz, confidently. Worse, it was
    // intermittent -- the FIRST visit to a type brings its table into the
    // directory, which IS a content move and does re-join, and every visit
    // after that finds the table already there and does not.
    bool refsMoved = false;
    for (const auto& r : recs)
    {
        // A VALUE SET MOVES WITHOUT A SINGLE NAME MOVING. A reverb's DECAY is
        // called DECAY under every ROOM; what a ROOM change moves is all 128
        // of its seconds readings. So this is reported separately from
        // `renamed` below and the count it adds is what makes a host rebuild.
        if (r.tag == kTagVset)
        {
            takeVset (r.payload, &valuesMoved);
            continue;
        }
        // A LABEL SET CAN MOVE EVEN THOUGH A RANGE CANNOT. 64 of the matrix
        // target map's 140 members name an FX slot, so an effect TYPE change
        // renames them -- the device flags that set BR_EF_DYNAMIC for exactly
        // this reason, and a merge that ignored these records would leave the
        // matrix pointing at effects that are no longer loaded.
        if (r.tag == kTagEset)
        {
            if (! takeEset (r.payload, &labelsMoved))
            {
                rejected = true;
                return renamed;
            }
            continue;
        }
        if (r.tag != kTagCtrl)
            continue;                       // blocks and fields cannot have moved
        const auto& p = r.payload;
        if (p.size() < 10)
        {
            rejected = true;
            return renamed;
        }
        const Address a { p[0], p[1], p[2] };
        const int i = indexForAddress (a);
        if (i < 0)
        {
            rejected = true;                // a triple this directory does not have
            return renamed;
        }
        auto& e = entries[static_cast<size_t> (i)];
        const int off = p[7] | (p[8] << 8);
        // THE INVARIANTS. A re-walk may change a label; it may not move a
        // parameter's byte or its range. If it does, the directory and the
        // device no longer agree about what is where, and merging would hide
        // that behind a new name.
        if (off != e.patchOffset || p[3] != e.maxValue)
        {
            rejected = true;
            return renamed;
        }
        std::string nm;
        if (! readName (p, 9, nm))
        {
            rejected = true;
            return renamed;
        }
        if (nm != e.name || p[6] != e.flags)
            ++renamed;
        e.name = std::move (nm);
        e.kind = p[5];
        e.flags = p[6];
        e.defValue = p[4];
        // THE SET REFERENCES, READ BY THE SAME RULE buildFromDescriptors USES
        // -- including the absent case. A record that stops short is a control
        // that draws on no set, and carrying the old id forward would be the
        // same lie in a quieter form: a slot keeping the last type's unit
        // because the device stopped naming one.
        const size_t afterName = 9 + 1 + p[9];
        const int eid = afterName < p.size() ? p[afterName] : kEsetNone;
        const int vid = afterName + 1 < p.size() ? p[afterName + 1] : kVsetNone;
        if (eid != e.enumSet)
        {
            e.enumSet = eid;
            refsMoved = true;
        }
        if (vid != e.valueSet)
        {
            e.valueSet = vid;
            refsMoved = true;
        }
    }

    if (labelsMoved || refsMoved)
        joinLabels();
    if (valuesMoved || refsMoved)
        joinValues();

    if (labelsMoved)
        ++renamed;      // at least one member name really moved
    if (valuesMoved)
        ++renamed;      // a reading really moved, which a host has to be told
    if (refsMoved)
        ++renamed;      // ... and so has a control that now reads from
                        // another table entirely, even though every table
                        // involved is exactly as it was.
    return renamed;
}

bool ParameterDirectory::buildFromInfo (const DeviceInfo& info)
{
    clear();
    if (! info.layoutAgrees())
        return false;

    nfo = info;
    const int nv = info.voices, np = info.params, ng = info.globals;

    // Positional only, and only over the bytes a triple would have named --
    // the voice parameters and the globals. Not the magic, the notes or the
    // gates: nothing addresses those and publishing them would invent a
    // parameter the device has no way to set.
    auto add = [&] (int off, std::string name, int maxV)
    {
        ParameterEntry e;
        e.patchOffset = off;
        e.name = std::move (name);
        e.maxValue = maxV;
        entries.push_back (std::move (e));
    };

    for (int v = 0; v < nv; ++v)
        for (int i = 0; i < np; ++i)
            add (info.offsetParam() + v * np + i, fmt ("V%d P%02d", v + 1, i), 255);
    for (int g = 0; g < ng; ++g)
        add (info.offsetGlobal() + g, fmt ("G%03d", g), 255);

    built = true;
    authoritative = false;      // positional names, no addresses
    indexEverything();
    return true;
}

void ParameterDirectory::indexEverything()
{
    addrToIndex.clear();
    const int n = nfo.bytes > 0 ? nfo.bytes : 0;
    offsetToIndex.assign (static_cast<size_t> (n), -1);
    offsetIsFine.assign (static_cast<size_t> (n), 0);

    for (int i = 0; i < static_cast<int> (entries.size()); ++i)
    {
        const auto& e = entries[static_cast<size_t> (i)];
        if (authoritative)
            addrToIndex[e.addr.toInt()] = i;
        if (e.patchOffset >= 0 && e.patchOffset < n && offsetToIndex[static_cast<size_t> (e.patchOffset)] < 0)
            offsetToIndex[static_cast<size_t> (e.patchOffset)] = i;
        if (e.fineOffset >= 0 && e.fineOffset < n && offsetToIndex[static_cast<size_t> (e.fineOffset)] < 0)
        {
            offsetToIndex[static_cast<size_t> (e.fineOffset)] = i;
            offsetIsFine[static_cast<size_t> (e.fineOffset)] = 1;
        }
    }
}

const BlockInfo* ParameterDirectory::block (int id) const
{
    for (const auto& b : blockList)
        if (b.id == id)
            return &b;
    return nullptr;
}

bool ParameterDirectory::takeEset (const std::vector<uint8_t>& p, bool* changed)
{
    // A SET, IN AS MANY RECORDS AS IT TAKES. `total` is how many members it
    // has, `first` where this record starts and `n` how many it carries, so
    // the 140-member matrix target map arrives over several frames and is
    // reassembled BY INDEX rather than by arrival order.
    if (p.size() < 5)
        return false;
    const int id = p[0];
    const int total = p[2];
    const int first = p[3];
    const int n = p[4];
    auto& set = esets[id];
    set.dynamic = (p[1] & kEsetDynamic) != 0;
    // BANDED: one extra LEADING byte per member, the lowest control value
    // that selects it. Reading the flag is not optional -- without it that
    // byte is taken for a name length and the whole set decodes to rubbish.
    set.banded = (p[1] & kEsetBanded) != 0;
    // No layout consequence -- a continuous set is the plain record. This
    // reaches the widget chooser and nothing else.
    set.continuous = (p[1] & kEsetCont) != 0;
    if (static_cast<int> (set.names.size()) < total)
        set.names.resize (static_cast<size_t> (total));
    if (set.banded && static_cast<int> (set.firsts.size()) < total)
        set.firsts.resize (static_cast<size_t> (total), 0);
    size_t at = 5;
    for (int k = 0; k < n; ++k)
    {
        int lo = -1;
        if (set.banded)
        {
            if (at >= p.size())
                return false;
            lo = p[at++];
        }
        std::string nm;
        if (! readName (p, at, nm))
            return false;
        const int idx = first + k;
        if (idx >= 0 && idx < total)
        {
            // Reported rather than assumed: a dynamic set is re-read every
            // time an effect TYPE moves, and most of those re-reads find the
            // same words. Telling a host its parameter names changed when
            // they did not is noise a host may act on.
            if (changed != nullptr && set.names[static_cast<size_t> (idx)] != nm)
                *changed = true;
            set.names[static_cast<size_t> (idx)] = std::move (nm);
            if (set.banded)
            {
                if (changed != nullptr && set.firsts[static_cast<size_t> (idx)] != lo)
                    *changed = true;
                set.firsts[static_cast<size_t> (idx)] = lo;
            }
        }
        at += 1 + p[at];
    }
    return true;
}

bool ParameterDirectory::takeVset (const std::vector<uint8_t>& p, bool* changed)
{
    // THE WHOLE RECORD IS CHECKED BEFORE A SINGLE NUMBER IS BELIEVED, and a
    // record that fails any check is DROPPED rather than partly taken. The
    // firmware half of this protocol was written in a different session from
    // this half; if the two ever disagree about the layout, the only
    // acceptable outcome is "the control still reads 0..127". A half-read
    // record would instead put a confident wrong frequency on a knob, which
    // is exactly the class of lie the mirrored-table refusal was about.
    //
    //   width   1..4, scanned off the real table by the firmware rather than
    //           declared, so this host never has to know which kinds are wide
    //   exact   the declared fields must account for EVERY byte present and
    //           no more. A layout disagreement almost never survives this.
    //
    // The `kind` byte at p[2] is read past and not used. It is the K_* number
    // and the K_* table lives in dsp/; a host that switched on it would be
    // mirroring the one table this protocol exists to delete. The unit, the
    // scale and the values say everything that is needed.
    if (p.size() < 9)
    {
        ++badVsets;
        return false;
    }

    const int id       = p[0];
    const int flags    = p[1];
    const int decimals = p[3];
    const int fmt      = p[4];
    const int total    = p[5];
    const int first    = p[6];
    const int n        = p[7];
    const size_t unitLen = p[8];

    const int width = fmt & kVsetWidthMask;
    const bool isSigned = (fmt & kVsetSigned) != 0;

    const size_t need = 9 + unitLen + static_cast<size_t> (n) * static_cast<size_t> (width);
    if (id == kVsetNone || width < 1 || width > 4 || decimals > 9
        || total <= 0 || first < 0 || n < 0 || first + n > total
        || need != p.size())
    {
        ++badVsets;
        return false;
    }

    const std::string unit (p.begin() + 9, p.begin() + 9 + static_cast<long> (unitLen));

    // THE UNIT AND THE SCALE BELONG TO THE SET, NOT TO THE RECORD, and are
    // restated on every one of its records because a host may receive them in
    // any order. A later record that disagrees would silently reinterpret the
    // values already decoded -- 128 hertz readings becoming 128 millisecond
    // readings -- so it is refused rather than applied.
    auto existing = vsets.find (id);
    if (existing != vsets.end() && ! existing->second.empty()
        && (existing->second.unit != unit || existing->second.decimals != decimals))
    {
        ++badVsets;
        return false;
    }

    auto& set = vsets[id];
    set.unit = unit;
    set.decimals = decimals;
    set.dynamic = (flags & kVsetDynamic) != 0;
    set.interp = (flags & kVsetInterp) != 0;
    set.signedValues = isSigned;
    if (set.size() < total)
    {
        set.values.resize (static_cast<size_t> (total), 0);
        set.known.resize (static_cast<size_t> (total), 0);
    }

    size_t at = 9 + unitLen;
    for (int k = 0; k < n; ++k)
    {
        // Little-endian, and sign-extended only when the record SAID the
        // values are signed. Doing it by width instead would turn a perfectly
        // good unsigned 3-gigahertz sample rate into a negative number.
        uint32_t u = 0;
        for (int b = 0; b < width; ++b)
            u |= static_cast<uint32_t> (p[at + static_cast<size_t> (b)]) << (8 * b);
        int32_t v;
        if (isSigned && width < 4)
        {
            const uint32_t signBit = 1u << (8 * width - 1);
            v = (u & signBit) != 0
                    ? static_cast<int32_t> (u) - static_cast<int32_t> (signBit << 1)
                    : static_cast<int32_t> (u);
        }
        else
        {
            v = static_cast<int32_t> (u);
        }
        at += static_cast<size_t> (width);

        const size_t idx = static_cast<size_t> (first + k);
        // Reported rather than assumed, exactly as a label set is: a dynamic
        // set is re-read every time a TYPE or a ROOM moves and most of those
        // re-reads find the same numbers. Telling a host to rebuild when
        // nothing moved is noise a host acts on.
        if (changed != nullptr && (set.known[idx] == 0 || set.values[idx] != v))
            *changed = true;
        set.values[idx] = v;
        set.known[idx] = 1;
    }
    return true;
}

void ParameterDirectory::joinValues()
{
    // ONE SHARED POINTER PER SET, MADE FRESH HERE. A directory is copied --
    // the bridge hands out snapshots and every page keeps its own -- so a set
    // mutated in place would be mutated under every copy. Publishing a new
    // pointer means an old copy keeps the numbers it was built with until it
    // is rebuilt, which is what a snapshot is.
    std::map<int, std::shared_ptr<const ValueSet>> published;
    for (const auto& kv : vsets)
        published[kv.first] = std::make_shared<const ValueSet> (kv.second);

    for (auto& e : entries)
    {
        if (e.valueSet == kVsetNone)
        {
            e.values.reset();
            continue;
        }
        const auto it = published.find (e.valueSet);
        e.values = it == published.end() ? nullptr : it->second;
    }

    // Precomputed per block, because the change handler asks this question
    // once per changed patch byte and a knob sweep is a lot of bytes.
    for (auto& b : blockList)
        b.hasDynamicValues = usesDynamicValues (b.id);
}

bool ParameterDirectory::usesDynamicValues (int blockId) const
{
    for (const auto& e : entries)
    {
        if (e.addr.block != blockId || e.valueSet == kVsetNone)
            continue;
        const auto it = vsets.find (e.valueSet);
        if (it != vsets.end() && it->second.dynamic)
            return true;
    }
    return false;
}

int ParameterDirectory::valuedControlCount() const
{
    int n = 0;
    for (const auto& e : entries)
        if (e.hasValues())
            ++n;
    return n;
}

void ParameterDirectory::joinLabels()
{
    // THE LABELS, JOINED TO THE CONTROLS THAT USE THEM. Keyed by set rather
    // than copied per control by the device, because every instance of a
    // control shares its enumeration -- 32 matrix slots naming the same 140
    // targets is one list on the wire, not thirty-two.
    for (auto& e : entries)
    {
        // CLEARED FIRST, because this runs on a MERGE as well as on a build
        // and a control's set reference can move. A control that stops being
        // an enumeration, or that points at a set this host never received,
        // must fall back to its raw number -- which labelFor() does with an
        // empty list -- and not keep the words of the set it used to draw on.
        e.enumLabels.clear();
        e.bandFirsts.clear();
        if (e.enumSet == kEsetNone)
            continue;
        const auto it = esets.find (e.enumSet);
        if (it == esets.end())
            continue;
        e.enumLabels = it->second.names;
        // Carried onto the entry rather than looked up through the set every
        // time, because a directory is handed around as a snapshot and the
        // widgets that draw a control do not hold the set map.
        if (it->second.banded)
            e.bandFirsts = it->second.firsts;
        e.continuousLabels = it->second.continuous;
        // A set shorter than the control's range leaves the top values
        // unnamed; labelFor() falls back to the number for those rather than
        // showing an empty box.
    }
}

bool ParameterDirectory::usesDynamicLabels (int blockId) const
{
    for (const auto& e : entries)
    {
        if (e.addr.block != blockId || e.enumSet == kEsetNone)
            continue;
        const auto it = esets.find (e.enumSet);
        if (it != esets.end() && it->second.dynamic)
            return true;
    }
    return false;
}

int ParameterDirectory::labelledControlCount() const
{
    int n = 0;
    for (const auto& e : entries)
        if (e.hasLabels())
            ++n;
    return n;
}

const PatchField* ParameterDirectory::field (const std::string& name) const
{
    auto it = fieldMap.find (name);
    return it == fieldMap.end() ? nullptr : &it->second;
}

int ParameterDirectory::indexForAddress (const Address& a) const
{
    auto it = addrToIndex.find (a.toInt());
    return it == addrToIndex.end() ? -1 : it->second;
}

int ParameterDirectory::indexForOffset (int off, bool* isFine) const
{
    if (isFine != nullptr)
        *isFine = false;
    if (! built || off < 0 || off >= static_cast<int> (offsetToIndex.size()))
        return -1;
    if (isFine != nullptr)
        *isFine = offsetIsFine[static_cast<size_t> (off)] != 0;
    return offsetToIndex[static_cast<size_t> (off)];
}

std::string ParameterDirectory::describeOffset (int off) const
{
    bool fine = false;
    const int i = indexForOffset (off, &fine);
    if (i >= 0)
    {
        const auto& e = entries[static_cast<size_t> (i)];
        const std::string base = authoritative ? e.displayName() : e.name;
        return fine ? base + " (fine)" : base;
    }

    // Not a control. The FIELD records say what it is instead -- the magic,
    // a note or a gate -- and saying so is better than printing a number.
    for (const auto& kv : fieldMap)
        if (off >= kv.second.offset && off < kv.second.offset + kv.second.length)
            return kv.second.length == 1
                       ? kv.first
                       : kv.first + "[" + std::to_string (off - kv.second.offset) + "]";
    return fmt ("offset %d", off);
}

} // namespace fm1
