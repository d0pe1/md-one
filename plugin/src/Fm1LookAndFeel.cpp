// SPDX-License-Identifier: GPL-3.0-only

#include "Fm1LookAndFeel.h"

// Read-only, and for two things: telling a ParamControl's caption apart from
// every other Label in the window, so the caption treatment lands on the 494
// captions and on nothing else -- and asking a ParamControl which routings
// reach it, so drawRotarySlider can draw the arcs.
#include "Fm1Controls.h"

// For writeChoice -- THE ONE DOOR. sendToMatrix writes two parameters and it
// uses the same helper the matrix table's own clear and choose use, rather
// than a second copy of beginChangeGesture / setValueNotifyingHost /
// endChangeGesture that could drift from it.
#include "Fm1ParamWidgets.h"

// THE ONE PLACE THIS FILE LOOKS UPWARDS, and the reason it has to.
//
// ModulationIndex::forComponent needs two things it cannot get from a
// juce::Component: the PUBLISHED ParameterDirectory (for the SOURCE and
// TARGET label sets, which is where "LFO1" and "V2 F1CUT" actually live) and
// the address -> parameter lookup. Neither is reachable through
// juce::AudioProcessor's interface -- Fm1Parameter carries an address and a
// value and deliberately knows nothing about enumeration MEMBER names -- so
// the only honest route is the concrete processor, read-only, from a .cpp.
// Nothing here writes to it and nothing in the header knows it exists.
#include "PluginProcessor.h"

#include <cmath>

namespace fm1
{

namespace
{

// The marker that says a control has already had its hover listener attached.
// Lives on the component, so it is exactly as long-lived as the component and
// there is no table of raw pointers to go stale.
const juce::Identifier kHoverHooked ("fm1_hover_hooked");

// The section ramp. §6's table and nothing else may be added to it without
// the table moving first.
juce::Colour rawSectionHue (Section s)
{
    switch (s)
    {
        case Section::voice:  return juce::Colour (0xffd9a441);  // amber
        case Section::filter: return juce::Colour (0xff5fb87a);  // green
        case Section::amp:    return juce::Colour (0xff5fa8d3);  // blue
        case Section::mod:    return juce::Colour (0xff9b7fd4);  // violet
        case Section::matrix: return juce::Colour (0xffcc6f9e);  // magenta
        case Section::fx:     return juce::Colour (0xff49b5b0);  // teal
        case Section::mix:    return juce::Colour (0xff7f8c99);  // slate
        case Section::device: return colour::deviceAccent;       // cool white
        case Section::none:   break;
    }
    return colour::textSecondary;
}

// THE SOURCE RAMP. Fourteen sources plus "---"; fixed, so LFO2 is one hue
// everywhere in the plugin for ever (§2, Bitwig).
//
// §6 forbids hue from carrying state on its own, and nothing here does: a
// chip wears its name as well as its colour, an arc is accompanied by a tick
// mark, and this ramp exists so that the NAME has a consistent colour beside
// it rather than instead of it.
struct SourceHueEntry { const char* name; juce::uint32 argb; };

const SourceHueEntry kSourceHues[] =
{
    { "LFO1",  0xffe0527au }, { "LFO2",  0xffe08a3cu },
    { "LFO3",  0xffd9c23fu }, { "LFO4",  0xff7fc24au },
    { "DRIFT", 0xff46c08au }, { "VCA",   0xff3fb8c0u },
    { "EN1",   0xff4f9ae0u }, { "EN2",   0xff6f7fe0u },
    { "EN3",   0xff9b7fd4u }, { "EN4",   0xffc06fd0u },
    { "VEL",   0xffe05faeu }, { "KEY",   0xffa0b0bcu },
    { "RND",   0xffc98f5fu }, { "RNDQ",  0xff8fa05fu },
};

// "V2 F1CUT" names the same control as "V2 F1 CUT": the matrix composes its
// target names from its own suffix tables, the descriptor spells the control
// with a space in it, and neither is wrong -- so the join is made on the
// letters rather than on the spelling. The matrix's own breadcrumb already
// joins them this way, and this must agree with it exactly.
std::string squashName (const std::string& s)
{
    std::string out;
    out.reserve (s.size());
    for (char c : s)
    {
        if (c == ' ')
            continue;
        out.push_back (static_cast<char> (c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c));
    }
    return out;
}

// The device spells "nothing selected" with dashes in every enumeration that
// has such a member, so asking the LABEL means nothing here has to know that
// MD_SRC_NONE and MT_NONE both happen to be zero.
bool isNoneText (const std::string& s)
{
    return s.empty() || s[0] == '-';
}

// THE ONE PLACE THE TWO VOCABULARIES DIFFER ON PURPOSE.
//
// A DYNAMIC slot's published name keeps its slot number -- "FX1 S09 MIX" --
// and Fm1ParameterDirectory.h says exactly why: that label is the one thing a
// TYPE change can move, and Ableton Live caches parameter names at creation
// and never re-reads them, so the number is what keeps the lane identifiable.
// The matrix's own name for the same destination has no such problem and does
// not carry it: it is "FX1 MIX".
//
// So a published name whose SECOND token is S-followed-by-digits is ALSO
// indexed without that token. Strictly S-then-digits, and nothing else: a
// voice slot is "V1 SL1 P1" and an EQ band is "V2 EQ3 FREQ", and reducing
// either would invent a join the device never made. Returns false when there
// is nothing to reduce.
bool slotReducedName (const std::string& full, std::string& out)
{
    const auto firstSpace = full.find (' ');
    if (firstSpace == std::string::npos)
        return false;
    const auto secondSpace = full.find (' ', firstSpace + 1);
    if (secondSpace == std::string::npos)
        return false;

    const auto token = full.substr (firstSpace + 1, secondSpace - firstSpace - 1);
    if (token.size() < 2 || (token[0] != 'S' && token[0] != 's'))
        return false;
    for (size_t i = 1; i < token.size(); ++i)
        if (token[i] < '0' || token[i] > '9')
            return false;

    out = full.substr (0, firstSpace) + full.substr (secondSpace);
    return true;
}

// A reduced key two different controls both answer to is no key at all.
constexpr uint32_t kAmbiguousAddr = 0xFFFFFFFFu;

// Is this Label the device's name for a control, rather than one of the
// window's own pieces of prose?
bool isControlCaption (juce::Label& label)
{
    return ! label.isEditable()
        && dynamic_cast<ParamControl*> (label.getParentComponent()) != nullptr;
}

// Is this Label a slider's value box? Those are the 494 numbers §6 wants in
// monospace, and the only labels that wear the hover-only outline.
bool isValueBox (juce::Label& label)
{
    return dynamic_cast<juce::Slider*> (label.getParentComponent()) != nullptr;
}

void repaintHoverTarget (juce::Component* c)
{
    for (; c != nullptr; c = c->getParentComponent())
    {
        if (dynamic_cast<juce::Slider*> (c) != nullptr
            || dynamic_cast<juce::ComboBox*> (c) != nullptr)
        {
            c->repaint();
            return;
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------

void repaintModulated (juce::Component& root)
{
    // A DEPTH-FIRST WALK asking each ParamControl whether anything reaches
    // it. That question is already answered and cached -- refreshModulation
    // stores the arcs on the control -- so this is a pointer test per
    // widget, not a matrix scan per widget.
    //
    // VISIBLE ONLY. A page behind a tab repaints when it is shown, and
    // animating the four pages nobody is looking at is most of the cost
    // for none of the benefit.
    for (auto* child : root.getChildren())
    {
        if (child == nullptr || ! child->isVisible())
            continue;
        if (auto* pc = dynamic_cast<ParamControl*> (child))
        {
            if (! pc->modulation().empty())
                pc->repaint();
            // No descent: a ParamControl's children are its own slider and
            // label, and repainting the control covers both.
            continue;
        }
        repaintModulated (*child);
    }
}

juce::Colour sectionHue (Section s) { return rawSectionHue (s); }

juce::Colour sectionWash (Section s)
{
    if (s == Section::none)
        return colour::bgGroup;
    return colour::bgGroup.interpolatedWith (rawSectionHue (s), 0.08f);
}

juce::Colour sectionEdge (Section s) { return rawSectionHue (s); }

juce::Colour sectionCaption (Section s) { return rawSectionHue (s).withAlpha (0.7f); }

juce::Colour sourceHue (const juce::String& sourceName)
{
    for (const auto& e : kSourceHues)
        if (sourceName.equalsIgnoreCase (e.name))
            return juce::Colour (e.argb);

    // A firmware that GREW a source must still be drawable -- §3's OTHER tab
    // is the same argument -- so an unknown name gets a stable, distinct hue
    // off its own hash rather than an assertion or a shared fallback. The
    // golden-ratio step keeps two new names from landing on one colour.
    const float h = static_cast<float> (sourceName.hashCode() & 0xffff) / 65535.0f;
    return juce::Colour::fromHSV (std::fmod (h * 0.61803399f + 0.137f, 1.0f),
                                  0.55f, 0.82f, 1.0f);
}

juce::Font sansFont (float height, bool semibold)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultSansSerifFontName(),
                                          height,
                                          semibold ? juce::Font::bold : juce::Font::plain));
}

juce::Font monoFont (float height)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(),
                                          height, juce::Font::plain));
}

juce::Font captionFont()
{
    // Tracking is quoted in pixels by §6 and JUCE wants it as a fraction of
    // the height, so it is divided here rather than being written down twice.
    return sansFont (metric::captionHeight)
        .withExtraKerningFactor (metric::captionTracking / metric::captionHeight);
}

// ===========================================================================
// ModulationIndex -- the 32-row scan
// ===========================================================================

namespace
{

// The four controls of a slot, in the device's own knob order on PG_MOD:
// G_MD_SRC, G_MD_TGT, G_MD_CRV, G_MD_AMT. The matrix table in
// Fm1SynthPages.cpp is built on the same four in the same order; a routing
// then reads left to right the way it is spoken, here and there.
constexpr int kSrc = 0, kTgt = 1, kAmt = 3, kSlotControls = 4;

// THE MATRIX IS RECOGNISED BY ITS SHAPE, NOT BY ITS NAME -- a block with many
// instances of a few controls each. That is the same rule Fm1Layout.cpp uses
// to decide a tab is a matrix, and it is deliberate: keying on "MD" would be
// a table mirrored out of the firmware, which is the one thing this whole
// protocol exists to avoid.
constexpr int kMatrixInstances = 16;

// 25 ms between fingerprints. Every control on a page asks its index as it
// refreshes, and the answer cannot differ between two of them in the same
// sweep -- so this is 54 answers for one scan rather than 54 scans. It is
// well under the editor's 8 Hz refresh and far under any speed a human moves
// a matrix row at.
constexpr uint32_t kRecheckMs = 25;

} // namespace

void ModulationIndex::rebuild (const ParameterDirectory& d, Lookup lookup)
{
    slots.clear();
    targetAddrs.clear();
    targetIsAll.clear();
    valueForAddr.clear();
    sources.clear();
    sourceLabels.clear();
    byAddress.clear();
    for (auto*& p : modPol)
        p = nullptr;
    lastPrint = 0;
    everBuilt = true;

    if (! d.isBuilt() || ! lookup)
        return;

    // THE EIGHT POLARITY CONTROLS, cached once.
    //
    // An arc's SPAN depends on whether its source swings both ways, and the
    // instrument publishes that as an ordinary parameter -- "LFO2 POL",
    // "EN3 POL". Resolved by the device's own name rather than by address
    // arithmetic, for the same reason the source hue is: a firmware that
    // moves a control keeps its name, and a name that stops existing simply
    // leaves the pointer null and the arc unipolar, which is the safe way
    // to be wrong.
    for (const auto& e : d.all())
        for (int i = 0; i < kLiveMods; ++i)
            if (e.name == liveModName (i) + " POL")
                modPol[i] = lookup (e.addr);

    int matrixBlock = -1;
    int slotCount = 0;
    for (const auto& b : d.blocks())
    {
        if (b.ninst >= kMatrixInstances && b.nctl >= kSlotControls)
        {
            matrixBlock = b.id;
            slotCount = b.ninst;
            break;
        }
    }
    if (matrixBlock < 0)
        return;     // a directory with no matrix in it. Nothing to index.

    slots.assign (static_cast<size_t> (slotCount), Slot {});

    const ParameterEntry* srcEntry = nullptr;
    const ParameterEntry* tgtEntry = nullptr;

    for (int i = 0; i < d.size(); ++i)
    {
        const auto& e = d[i];
        if (e.addr.block != matrixBlock)
            continue;
        const int c = e.addr.control;
        if (c >= kSlotControls)
            continue;       // a control a firmware appended to a slot. Not ours.
        if (e.sub < 0 || e.sub >= slotCount)
            continue;

        auto* p = lookup (e.addr);
        if (p == nullptr)
            continue;       // published set and live set disagree; skip, never guess

        auto& w = slots[static_cast<size_t> (e.sub)];
        if (c == kSrc)
        {
            w.src = p;
            if (srcEntry == nullptr)
                srcEntry = &e;
        }
        else if (c == kTgt)
        {
            w.tgt = p;
            if (tgtEntry == nullptr)
                tgtEntry = &e;
        }
        else if (c == kAmt)
        {
            w.amt = p;
            // The sign is taken about the DEVICE'S OWN default, so a firmware
            // that moves the detent moves this with it.
            w.amtCentre = juce::roundToInt (p->convertFrom0to1 (p->getDefaultValue()));
        }
    }

    // The SOURCE enumeration's members, spelled the way the panel spells them.
    // A firmware from before label sets sends none; then there are no hues and
    // no names, and the whole index degrades to empty rather than to numbers
    // nobody can read.
    if (srcEntry != nullptr && srcEntry->hasLabels())
    {
        const auto& names = srcEntry->enumLabels;
        sourceLabels.reserve (names.size());
        for (size_t v = 0; v < names.size(); ++v)
        {
            sourceLabels.emplace_back (names[v]);
            if (! isNoneText (names[v]))
                sources.emplace_back (static_cast<int> (v), sourceLabels.back());
        }
    }

    // WHERE A TARGET LIVES. Every published control by its squashed display
    // name, then every TARGET label resolved against it -- the same join the
    // matrix's own hover breadcrumb makes, and it has to be the same one or
    // the two would disagree about what "V2 F1CUT" means.
    if (tgtEntry != nullptr && tgtEntry->hasLabels())
    {
        std::map<std::string, uint32_t> exact, reduced;
        for (int i = 0; i < d.size(); ++i)
        {
            const auto full = d[i].displayName();
            const uint32_t a = d[i].addr.toInt();
            exact.emplace (squashName (full), a);

            std::string shorter;
            if (slotReducedName (full, shorter))
            {
                const auto key = squashName (shorter);
                const auto ins = reduced.emplace (key, a);
                if (! ins.second && ins.first->second != a)
                    ins.first->second = kAmbiguousAddr;
            }
        }

        // Exact first, always. The reduced key is a fallback and may never
        // override a name the device actually published.
        auto resolve = [&exact, &reduced] (const std::string& label, uint32_t& out)
        {
            const auto key = squashName (label);
            const auto it = exact.find (key);
            if (it != exact.end())
            {
                out = it->second;
                return true;
            }
            const auto jt = reduced.find (key);
            if (jt != reduced.end() && jt->second != kAmbiguousAddr)
            {
                out = jt->second;
                return true;
            }
            return false;
        };

        const auto& labels = tgtEntry->enumLabels;
        targetAddrs.assign (labels.size(), {});
        targetIsAll.assign (labels.size(), 0);

        for (size_t v = 0; v < labels.size(); ++v)
        {
            const auto& raw = labels[v];
            if (isNoneText (raw))
                continue;

            uint32_t found = 0;
            if (resolve (raw, found))
            {
                targetAddrs[v].push_back (found);
                // Only a NAMED-CONTROL match may claim the reverse direction,
                // so "Send to matrix" from V2's knob picks "V2 F1CUT" and
                // never the "ALL" row that also happens to reach it.
                valueForAddr.emplace (found, static_cast<int> (v));
                continue;
            }

            // "ALL PITCH" is three controls, not one -- it reaches every
            // voice, and every one of them should wear the arc.
            if (raw.rfind ("ALL ", 0) == 0)
            {
                targetIsAll[v] = 1;
                const std::string rest = raw.substr (4);
                for (int voice = 1; voice <= 3; ++voice)
                    if (resolve ("V" + std::to_string (voice) + " " + rest, found))
                        targetAddrs[v].push_back (found);
            }

            // A TARGET NO PUBLISHED CONTROL ANSWERS TO IS LEFT UNRESOLVED,
            // and that is the right outcome rather than a near miss. On the
            // real instrument, with no effect loaded on any FX channel, the
            // join lands 90 of 207; the 117 it does not are these, and every
            // one of them is a real reason rather than a bug here:
            //
            //   66  "FX1 -P2-"  an inert slot: neither side has a name for
            //                   it. Load a reverb and those sixteen become
            //                   "FX1 DECAY" against "FX1 S11 DECAY", which
            //                   the slot reduction above joins.
            //   12  "V1 S1TUNE" the voice slots PUBLISH static names
            //                   ("V1 SL1 P1") and the matrix names them after
            //                   whatever type is loaded. Only the firmware
            //                   knows that join.
            //    8  "ALL S1P1"  the same gap, reached through the ALL form.
            //    4  "V1 PITCH"  a destination, not a control -- the voice has
            //                   OCTAVE, DETUNE and GLIDE, and the matrix adds
            //                   to a pitch the panel reaches three ways.
            //   27  "LFO1 AMT"  THE ONLY ONE WORTH A FIRMWARE ASK. The
            //       "LFO1 JIT"  control is published as "LFO1 AMOUNT",
            //       "EN1 ATK"   "LFO1 JITTER", "EN1 ATT", "OUT GAIN" -- the
            //       "GAIN"      two tables abbreviate the same control
            //                   differently. Closing it here would mean a
            //                   synonym table mirrored out of the firmware,
            //                   which is the one thing this protocol exists
            //                   to avoid and which would go stale the first
            //                   time a name moved. The honest fix is on the
            //                   device: spell a target the way the descriptor
            //                   spells the control, or send the target's
            //                   ADDRESS and retire name-joining entirely.
            //
            // The matrix's own hover breadcrumb has exactly this gap and says
            // so in words ("no page carries this one"). Here it is a missing
            // arc, which is the same honesty in a quieter form -- and §9's
            // standard decides it: a control with no arc is a gap, a control
            // with SOMEONE ELSE'S arc is a lie.
        }
    }

    rescanRows();

}

void ModulationIndex::rescanRows()
{
    byAddress.clear();

    for (size_t i = 0; i < slots.size(); ++i)
    {
        const auto& w = slots[i];
        if (w.src == nullptr || w.tgt == nullptr || w.amt == nullptr)
            continue;

        const int sv = w.src->intValue();
        if (sv < 0 || sv >= static_cast<int> (sourceLabels.size()))
            continue;
        const auto& name = sourceLabels[static_cast<size_t> (sv)];
        if (name.isEmpty() || name.startsWithChar ('-'))
            continue;       // SOURCE is "---": the slot is free, not a routing

        const int tv = w.tgt->intValue();
        if (tv < 0 || tv >= static_cast<int> (targetAddrs.size()))
            continue;
        if (targetAddrs[static_cast<size_t> (tv)].empty())
            continue;       // a target no published control answers to

        ModulationArc arc;
        arc.slot = static_cast<int> (i) + 1;
        arc.sourceName = name;
        arc.hue = sourceHue (name);
        arc.amount = w.amt->intValue() - w.amtCentre;
        arc.depth = juce::jlimit (-1.0f, 1.0f,
                                  static_cast<float> (arc.amount)
                                      / static_cast<float> (juce::jmax (1, w.amtCentre)));
        arc.allVoices = targetIsAll[static_cast<size_t> (tv)] != 0;

        // WHICH TELEMETRY READING THIS SOURCE IS, by the device's own name.
        //
        // Keyed on the name and not on the SOURCE byte, for the reason
        // sourceHue() is: a firmware that INSERTS a source renumbers every
        // one after it, and a dot drawn from a stale number would be the
        // wrong modulator moving the right control -- which looks like
        // working software and is not. A name that does not match simply
        // gets no dot.
        arc.liveIndex = liveIndexForSource (name);

        // AND WHETHER IT SWINGS BOTH WAYS, read from that modulator's own
        // POL control rather than assumed from its kind. An LFO defaults to
        // BI and an envelope to POS, but either can be set to anything, and
        // the arc has to show the range the patch actually reaches.
        arc.bipolar = sourceIsBipolar (name);

        for (uint32_t a : targetAddrs[static_cast<size_t> (tv)])
            byAddress[a].push_back (arc);
    }

    lastPrint = fingerprint();
}

uint64_t ModulationIndex::fingerprint() const
{
    // FNV-1a over the slots' four values. 128 relaxed loads and 128 multiplies
    // -- cheaper than any attempt to be told about the change, and it cannot
    // miss one, which a change notification from four different write paths
    // could.
    uint64_t h = 1469598103934665603ull;
    for (const auto& w : slots)
    {
        const int v[kSlotControls] = {
            w.src != nullptr ? w.src->intValue() : -1,
            w.tgt != nullptr ? w.tgt->intValue() : -1,
            w.crv != nullptr ? w.crv->intValue() : -1,
            w.amt != nullptr ? w.amt->intValue() : -1
        };
        for (int x : v)
        {
            h ^= static_cast<uint64_t> (static_cast<uint32_t> (x));
            h *= 1099511628211ull;
        }
    }
    return h;
}

void ModulationIndex::ensureCurrent()
{
    const uint32_t now = juce::Time::getMillisecondCounter();
    if (lastCheckMs != 0 && static_cast<uint32_t> (now - lastCheckMs) < kRecheckMs)
        return;
    lastCheckMs = now;

    if (fingerprint() != lastPrint)
        rescanRows();
}

const std::vector<ModulationArc>* ModulationIndex::forAddress (const Address& a) const
{
    const auto it = byAddress.find (a.toInt());
    return it == byAddress.end() ? nullptr : &it->second;
}

int ModulationIndex::rowsDrivenBy (const juce::String& sourceName) const
{
    int n = 0;
    for (const auto& w : slots)
    {
        if (w.src == nullptr)
            continue;
        const int v = w.src->intValue();
        if (v >= 0 && v < static_cast<int> (sourceLabels.size())
            && sourceLabels[static_cast<size_t> (v)].equalsIgnoreCase (sourceName))
            ++n;
    }
    return n;
}

int ModulationIndex::lowestFreeSlot() const
{
    for (size_t i = 0; i < slots.size(); ++i)
    {
        const auto& w = slots[i];
        if (w.src == nullptr)
            continue;
        const int v = w.src->intValue();
        if (v >= 0 && v < static_cast<int> (sourceLabels.size()))
        {
            const auto& name = sourceLabels[static_cast<size_t> (v)];
            if (name.isEmpty() || name.startsWithChar ('-'))
                return static_cast<int> (i) + 1;
        }
    }
    return 0;
}

int ModulationIndex::targetValueFor (const Address& a) const
{
    const auto it = valueForAddr.find (a.toInt());
    return it == valueForAddr.end() ? -1 : it->second;
}

int ModulationIndex::sendToMatrix (const Address& target, int sourceValue)
{
    const int slot = lowestFreeSlot();
    const int tv = targetValueFor (target);
    if (slot <= 0 || tv < 0)
        return 0;           // §5.3: if no row is free, say so. Never steal one.

    auto& w = slots[static_cast<size_t> (slot) - 1];
    if (w.src == nullptr || w.tgt == nullptr)
        return 0;

    // TARGET first, so the row is never momentarily a live routing pointing
    // at whatever the slot happened to be left aimed at. Both writes go
    // through writeChoice, which is the one door.
    writeChoice (*w.tgt, tv);
    writeChoice (*w.src, sourceValue);

    rescanRows();
    return slot;
}

ModulationIndex* ModulationIndex::forComponent (const juce::Component& c)
{
    auto* ed = c.findParentComponentOfClass<juce::AudioProcessorEditor>();
    if (ed == nullptr)
        return nullptr;

    auto* proc = dynamic_cast<Fm1BridgeProcessor*> (ed->getAudioProcessor());
    if (proc == nullptr)
        return nullptr;

    // ONE INDEX PER WINDOW, living in that window's own property set, so it
    // is destroyed exactly when the editor is and two instances of the plugin
    // in one session can never show each other's routings.
    static const juce::Identifier key ("fm1_modulation_index");

    auto& props = ed->getProperties();
    auto* index = dynamic_cast<ModulationIndex*> (props[key].getObject());
    if (index == nullptr)
    {
        juce::ReferenceCountedObjectPtr<ModulationIndex> made (new ModulationIndex());
        props.set (key, juce::var (made.get()));
        index = made.get();
    }

    // A label set moving is more than a repaint: an FX TYPE change renames 64
    // of the matrix's 140 targets, so the whole name-to-address join has to be
    // made again. The generation counter is bumped by the processor only when
    // a merge found a name that actually moved.
    const int gen = proc->descriptorGeneration();
    if (! index->everBuilt || gen != index->builtForGeneration)
    {
        index->builtForGeneration = gen;
        index->rebuild (proc->parameterDirectory(),
                        [proc] (const Address& a) { return proc->parameterForAddress (a); });
    }

    index->ensureCurrent();
    return index;
}

// ---------------------------------------------------------------------------

void Fm1LookAndFeel::HoverRepaint::mouseEnter (const juce::MouseEvent& e)
{
    repaintHoverTarget (e.eventComponent);
}

void Fm1LookAndFeel::HoverRepaint::mouseExit (const juce::MouseEvent& e)
{
    repaintHoverTarget (e.eventComponent);
}

void Fm1LookAndFeel::hookHover (juce::Component& c)
{
    if (c.getProperties().contains (kHoverHooked))
        return;
    c.getProperties().set (kHoverHooked, true);
    c.addMouseListener (&hover, true);
}

// ---------------------------------------------------------------------------

Fm1LookAndFeel& Fm1LookAndFeel::shared()
{
    static Fm1LookAndFeel instance;
    return instance;
}

Fm1LookAndFeel::Fm1LookAndFeel()
{
    using namespace juce;

    // The scheme first, because setColourScheme re-initialises every colour
    // id; the explicit ones below then have the last word.
    setColourScheme ({ colour::bgApp,        // windowBackground
                       colour::bgGroup,      // widgetBackground
                       colour::bgGroup,      // menuBackground
                       colour::line,         // outline
                       colour::textPrimary,  // defaultText
                       colour::line,         // defaultFill
                       colour::textPrimary,  // highlightedText
                       colour::accent,       // highlightedFill
                       colour::textPrimary });  // menuText

    setColour (ResizableWindow::backgroundColourId,     colour::bgApp);
    setColour (DocumentWindow::textColourId,            colour::textPrimary);

    setColour (TabbedComponent::backgroundColourId,     colour::bgPage);
    setColour (TabbedComponent::outlineColourId,        Colours::transparentBlack);
    setColour (TabbedButtonBar::tabOutlineColourId,     Colours::transparentBlack);
    setColour (TabbedButtonBar::frontOutlineColourId,   Colours::transparentBlack);
    setColour (TabbedButtonBar::tabTextColourId,        colour::textSecondary);
    setColour (TabbedButtonBar::frontTextColourId,      colour::textPrimary);

    setColour (Label::textColourId,                     colour::textPrimary);
    setColour (Label::backgroundColourId,               Colours::transparentBlack);
    setColour (Label::outlineColourId,                  Colours::transparentBlack);
    setColour (Label::textWhenEditingColourId,          colour::textPrimary);
    setColour (Label::backgroundWhenEditingColourId,    colour::bgApp);
    setColour (Label::outlineWhenEditingColourId,       colour::accent);

    setColour (Slider::backgroundColourId,              colour::line);
    setColour (Slider::trackColourId,                   colour::accent);
    setColour (Slider::thumbColourId,                   colour::textPrimary);
    setColour (Slider::rotarySliderFillColourId,        colour::accent);
    setColour (Slider::rotarySliderOutlineColourId,     colour::line);
    setColour (Slider::textBoxTextColourId,             colour::textPrimary);
    setColour (Slider::textBoxBackgroundColourId,       Colours::transparentBlack);
    setColour (Slider::textBoxOutlineColourId,          Colours::transparentBlack);
    setColour (Slider::textBoxHighlightColourId,        colour::accent.withAlpha (0.30f));

    setColour (ComboBox::backgroundColourId,            colour::bgApp);
    setColour (ComboBox::textColourId,                  colour::textPrimary);
    setColour (ComboBox::outlineColourId,               Colours::transparentBlack);
    setColour (ComboBox::focusedOutlineColourId,        colour::accent);
    setColour (ComboBox::buttonColourId,                Colours::transparentBlack);
    setColour (ComboBox::arrowColourId,                 colour::textSecondary);

    setColour (PopupMenu::backgroundColourId,           colour::bgGroup);
    setColour (PopupMenu::textColourId,                 colour::textPrimary);
    setColour (PopupMenu::headerTextColourId,           colour::textSecondary);
    setColour (PopupMenu::highlightedBackgroundColourId, colour::line);
    setColour (PopupMenu::highlightedTextColourId,      colour::textPrimary);

    setColour (TextButton::buttonColourId,              colour::bgGroup);
    setColour (TextButton::buttonOnColourId,            colour::line);
    setColour (TextButton::textColourOffId,             colour::textPrimary);
    setColour (TextButton::textColourOnId,              colour::textPrimary);

    setColour (ToggleButton::textColourId,              colour::textPrimary);
    setColour (ToggleButton::tickColourId,              colour::accent);
    setColour (ToggleButton::tickDisabledColourId,      colour::textDim);

    setColour (TextEditor::backgroundColourId,          colour::bgApp);
    setColour (TextEditor::textColourId,                colour::textPrimary);
    setColour (TextEditor::outlineColourId,             colour::line);
    setColour (TextEditor::focusedOutlineColourId,      colour::accent);
    setColour (TextEditor::highlightColourId,           colour::accent.withAlpha (0.30f));
    setColour (TextEditor::highlightedTextColourId,     colour::textPrimary);
    setColour (TextEditor::shadowColourId,              Colours::transparentBlack);
    setColour (CaretComponent::caretColourId,           colour::accent);

    setColour (ListBox::backgroundColourId,             colour::bgApp);
    setColour (ListBox::outlineColourId,                colour::line);
    setColour (ListBox::textColourId,                   colour::textPrimary);

    setColour (ScrollBar::backgroundColourId,           Colours::transparentBlack);
    setColour (ScrollBar::thumbColourId,                colour::textDim);
    setColour (ScrollBar::trackColourId,                Colours::transparentBlack);

    setColour (TooltipWindow::backgroundColourId,       colour::bgGroup);
    setColour (TooltipWindow::textColourId,             colour::textPrimary);
    setColour (TooltipWindow::outlineColourId,          colour::line);

    setColour (AlertWindow::backgroundColourId,         colour::bgPage);
    setColour (AlertWindow::textColourId,               colour::textPrimary);
    setColour (AlertWindow::outlineColourId,            colour::line);
}

Fm1LookAndFeel::~Fm1LookAndFeel() = default;

// --- sliders ---------------------------------------------------------------

void Fm1LookAndFeel::drawRotarySlider (juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPosProportional, float rotaryStartAngle,
                                       float rotaryEndAngle, juce::Slider& slider)
{
    using namespace juce;

    hookHover (slider);

    auto bounds = Rectangle<int> (x, y, width, height).toFloat().reduced (2.0f);
    const float radius = jmin (bounds.getWidth(), bounds.getHeight()) * 0.5f;
    if (radius < 3.0f)
        return;

    const auto centre = bounds.getCentre();
    const float angle = rotaryStartAngle
                      + sliderPosProportional * (rotaryEndAngle - rotaryStartAngle);
    const float dim = slider.isEnabled() ? 1.0f : 0.45f;

    // --- what reaches this control (§10 step 7) ---------------------------
    //
    // Asked of the ParamControl this slider lives in, which holds the answer
    // its own refresh already fetched. A rotary that is not one of ours, or
    // one nothing modulates, costs one dynamic_cast and takes the fast path.
    const std::vector<ModulationArc>* mods = nullptr;
    // The index as well as the arcs: the arcs say how deep each routing is
    // configured, the index says where its source is RIGHT NOW. Fetched
    // once here rather than per arc -- forComponent walks up to the editor.
    ModulationIndex* index = nullptr;
    if (auto* owner = dynamic_cast<ParamControl*> (slider.getParentComponent()))
        if (! owner->modulation().empty())
        {
            mods = &owner->modulation();
            index = ModulationIndex::forComponent (*owner);
        }

    // THREE RINGS IS THE CAP, and at S size there is not room for even one:
    // a 40 px knob has about five pixels outside its value arc, so a fourth
    // ring would be a smudge nobody could count. A control with more than
    // three routings into it draws three and says the whole truth in its
    // tooltip and its right-click menu, both of which list every row. A
    // smudge that LOOKED complete would be the worse failure.
    const int modCount = (mods != nullptr && radius >= 9.0f)
                           ? jmin (3, (int) mods->size()) : 0;

    // THE VALUE RING GIVES UP THE ROOM, because §6 puts the modulation arcs
    // OUTSIDE it and the component's bounds are fixed. kTickRoom is the band
    // beyond the outermost arc that the tick marks live in -- §6: never
    // encode state in hue alone, so a modulated control carries a mark whose
    // mere presence says so.
    constexpr float kTickRoom = 2.5f;
    constexpr float kArcGap = 0.8f;
    float arcThick = 0.0f, valueRadius = radius;
    if (modCount > 0)
    {
        const float band = jmin (5.0f, radius * 0.30f);
        arcThick = jmax (1.0f, (band - kArcGap * (float) (modCount - 1))
                                   / (float) modCount);
        valueRadius = radius - kTickRoom
                    - (arcThick * (float) modCount + kArcGap * (float) (modCount - 1))
                    - 1.0f;
        valueRadius = jmax (radius * 0.45f, valueRadius);
    }

    const float thickness = jmin (metric::ringThickness, valueRadius * 0.35f);
    const float ringR = valueRadius - thickness * 0.5f;

    // FLAT RING. No bevel, no gradient, no cap -- §6 and §12.2.
    Path track;
    track.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f,
                         rotaryStartAngle, rotaryEndAngle, true);
    g.setColour (slider.findColour (Slider::rotarySliderOutlineColourId)
                       .withMultipliedAlpha (dim));
    g.strokePath (track, PathStrokeType (thickness, PathStrokeType::curved,
                                         PathStrokeType::butt));

    const auto fill = slider.findColour (Slider::rotarySliderFillColourId)
                            .withMultipliedAlpha (dim);

    if (angle > rotaryStartAngle + 1.0e-3f)
    {
        Path value;
        value.addCentredArc (centre.x, centre.y, ringR, ringR, 0.0f,
                             rotaryStartAngle, angle, true);
        g.setColour (fill);
        g.strokePath (value, PathStrokeType (thickness, PathStrokeType::curved,
                                             PathStrokeType::butt));
    }

    // One radial tick, because an arc states the quantity and a tick states
    // the position -- and at S size the arc alone is a few pixels long.
    const float rootR = ringR - thickness * 0.5f - 1.5f;
    const float tipR = jmax (rootR - valueRadius * 0.38f, 1.0f);
    if (rootR > tipR)
    {
        Path tick;
        tick.addLineSegment (Line<float> (0.0f, -rootR, 0.0f, -tipR), 1.4f);
        tick.applyTransform (AffineTransform::rotation (angle)
                                 .translated (centre.x, centre.y));
        g.setColour (fill.brighter (0.4f));
        g.fillPath (tick);
    }

    if (modCount == 0)
        return;

    // --- the modulation arcs ----------------------------------------------
    //
    // ONE RING PER SOURCE, outermost first, each in that source's own hue --
    // which is a SATURATED FOREGROUND and the only kind of thing a source hue
    // may ever be. The panel behind it is a section wash, which is a
    // DESATURATED BACKGROUND and the only kind of thing a section hue may
    // ever be. The two ramps are separate functions for exactly this reason.
    //
    // WHAT THE ARC MEANS, precisely: it runs from where the control IS to
    // where that row's configured AMOUNT could carry it, and it does not
    // move. It is not a modulator's position -- §9 -- and the one thing that
    // would make it honest to animate is the firmware ask in §11.
    const float sweep = rotaryEndAngle - rotaryStartAngle;

    for (int i = 0; i < modCount; ++i)
    {
        const auto& m = (*mods)[static_cast<size_t> (i)];
        const float r = radius - kTickRoom - arcThick * 0.5f
                      - (float) i * (arcThick + kArcGap);
        if (r <= 1.0f)
            break;

        // THE SPAN IS THE SOURCE'S RANGE, NOT ALWAYS ONE SIDE.
        //
        // This drew from the knob to `angle + depth * sweep` and stopped,
        // which is right for a UNIPOLAR source -- an envelope at POS goes
        // 0..+1 and can only push the value one way. It is half the truth
        // for a BIPOLAR one: an LFO swinging -1..+1 through the same row
        // reaches just as far in the other direction, and an arc drawn on
        // one side tells the player the other half cannot happen.
        const float to   = jlimit (rotaryStartAngle, rotaryEndAngle,
                                   angle + m.depth * sweep);
        const float from = m.bipolar
                         ? jlimit (rotaryStartAngle, rotaryEndAngle,
                                   angle - m.depth * sweep)
                         : angle;
        const auto hue = m.hue.withMultipliedAlpha (dim);

        if (std::fabs (to - from) > 1.0e-3f)
        {
            Path arc;
            arc.addCentredArc (centre.x, centre.y, r, r, 0.0f,
                               jmin (from, to), jmax (from, to), true);
            g.setColour (hue.withAlpha (0.9f * dim));
            g.strokePath (arc, PathStrokeType (arcThick, PathStrokeType::curved,
                                               PathStrokeType::butt));
        }

        // --- AND WHERE THE MODULATOR ACTUALLY IS, RIGHT NOW --------------
        //
        // The one animated thing in this window, and the only reason it is
        // allowed: §9 banned it because the plugin had nothing truthful to
        // animate FROM, and BR_TELE_REV 7 is that thing. The device reports
        // the eleven source values; this draws one of them.
        //
        // DRAWN DIFFERENTLY FROM THE ARC ON PURPOSE. The arc is a static
        // statement about configured depth -- a stroked band. The dot is
        // live state -- a filled disc with a halo. If they shared a
        // treatment the player would have to remember which was which, and
        // at a glance would read a swinging arc as a changing setting.
        //
        // No dot when the device does not report this source (DRIFT, VEL,
        // KEY, the randoms, and the per-voice VCAs): an arc with no dot
        // says "this routing exists and I cannot show you where it is",
        // where a dot sitting at the centre would be a claim that it is
        // centred.
        if (index != nullptr && index->hasLive() && m.liveIndex >= 0)
        {
            const float at = jlimit (rotaryStartAngle, rotaryEndAngle,
                                     angle + m.depth * index->liveOf (m) * sweep);
            const Point<float> p (centre.x + r * std::sin (at),
                                  centre.y - r * std::cos (at));
            const float dotR = arcThick * 0.85f;

            // The halo first, so the disc sits on top of its own glow
            // rather than being ringed by it.
            g.setColour (hue.withAlpha (0.28f * dim));
            g.fillEllipse (p.x - dotR * 2.0f, p.y - dotR * 2.0f,
                           dotR * 4.0f, dotR * 4.0f);
            g.setColour (hue.brighter (0.6f).withAlpha (dim));
            g.fillEllipse (p.x - dotR, p.y - dotR, dotR * 2.0f, dotR * 2.0f);
        }

        // THE MARK THAT IS NOT A COLOUR (§6: never encode state in hue
        // alone). It is drawn whatever the depth, so a routing configured at
        // zero still says it exists -- which is a fact about the patch, and
        // the one an arc of no length would otherwise hide.
        Path mark;
        mark.addLineSegment (Line<float> (0.0f, -(r + arcThick * 0.5f + 0.4f),
                                          0.0f, -(r + arcThick * 0.5f + 2.2f)), 1.3f);
        mark.applyTransform (AffineTransform::rotation (to)
                                 .translated (centre.x, centre.y));
        g.setColour (hue.brighter (0.45f));
        g.fillPath (mark);
    }
}

void Fm1LookAndFeel::drawLinearSlider (juce::Graphics& g, int x, int y, int width, int height,
                                       float sliderPos, float minSliderPos, float maxSliderPos,
                                       juce::Slider::SliderStyle style, juce::Slider& slider)
{
    using namespace juce;

    hookHover (slider);

    if (style != Slider::LinearHorizontal && style != Slider::LinearVertical)
    {
        LookAndFeel_V4::drawLinearSlider (g, x, y, width, height, sliderPos,
                                          minSliderPos, maxSliderPos, style, slider);
        return;
    }

    const bool horizontal = (style == Slider::LinearHorizontal);
    const float dim = slider.isEnabled() ? 1.0f : 0.45f;
    auto area = Rectangle<int> (x, y, width, height).toFloat();

    const float trackSize = 4.0f;
    auto track = horizontal
                   ? Rectangle<float> (area.getX(), area.getCentreY() - trackSize * 0.5f,
                                       area.getWidth(), trackSize)
                   : Rectangle<float> (area.getCentreX() - trackSize * 0.5f, area.getY(),
                                       trackSize, area.getHeight());

    g.setColour (slider.findColour (Slider::backgroundColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (track, trackSize * 0.5f);

    // §6 wants the matrix AMOUNT drawn from its centre detent. That needs the
    // parameter's bipolarity, which a LookAndFeel is not told, so the bar is
    // left-origin here and the centre-origin version lands with the matrix
    // rewrite in step 4 where the parameter is in hand. Guessing bipolarity
    // from the double-click default would be wrong for every control whose
    // default happens to sit mid-range.
    auto filled = track;
    if (horizontal)
        filled = filled.withRight (jlimit (track.getX(), track.getRight(), sliderPos));
    else
        filled = filled.withTop (jlimit (track.getY(), track.getBottom(), sliderPos));

    g.setColour (slider.findColour (Slider::trackColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (filled, trackSize * 0.5f);

    const float thumbLong = 3.0f;
    const float thumbShort = horizontal ? jmin (area.getHeight(), 16.0f)
                                        : jmin (area.getWidth(), 16.0f);
    auto thumb = horizontal
                   ? Rectangle<float> (sliderPos - thumbLong * 0.5f,
                                       area.getCentreY() - thumbShort * 0.5f,
                                       thumbLong, thumbShort)
                   : Rectangle<float> (area.getCentreX() - thumbShort * 0.5f,
                                       sliderPos - thumbLong * 0.5f,
                                       thumbShort, thumbLong);

    g.setColour (slider.findColour (Slider::thumbColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (thumb, 1.5f);
}

juce::Label* Fm1LookAndFeel::createSliderTextBox (juce::Slider& slider)
{
    auto* l = LookAndFeel_V4::createSliderTextBox (slider);

    // The outline is drawn by drawLabel on hover and focus only, so whatever
    // the slider's textBoxOutlineColourId says is deliberately discarded:
    // every one of 494 permanent borders is 494 cages (§2, Valhalla).
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::textColourId,
                  slider.findColour (juce::Slider::textBoxTextColourId));
    hookHover (slider);
    return l;
}

// --- labels, and therefore every value box ---------------------------------

juce::Font Fm1LookAndFeel::getLabelFont (juce::Label& label)
{
    // MONOSPACE FOR EVERY NUMBER (§6). The reason is mechanical rather than
    // decorative: these reflow under a 30 Hz timer if the digits are
    // proportional.
    if (isValueBox (label))
        return monoFont (metric::valueHeight);

    if (isControlCaption (label))
        return captionFont();

    // Everything else -- the status line, the consoles, the telemetry -- has
    // already chosen its own font and this must not stamp on it.
    return label.getFont();
}

void Fm1LookAndFeel::drawLabel (juce::Graphics& g, juce::Label& label)
{
    using namespace juce;

    const bool valueBox = isValueBox (label);

    if (! label.isBeingEdited())
    {
        const auto bg = label.findColour (Label::backgroundColourId);
        if (! bg.isTransparent())
        {
            g.setColour (bg);
            g.fillRect (label.getLocalBounds());
        }

        const auto f = getLabelFont (label);
        const float alpha = label.isEnabled() ? 1.0f : 0.5f;
        auto text = label.findColour (Label::textColourId).withMultipliedAlpha (alpha);
        if (valueBox && ! label.isEnabled())
            text = colour::textDim;

        g.setColour (text);
        g.setFont (f);

        const auto area = label.getBorderSize().subtractedFrom (label.getLocalBounds());
        g.drawFittedText (label.getText(), area, label.getJustificationType(),
                          jmax (1, (int) ((float) area.getHeight() / f.getHeight())),
                          label.getMinimumHorizontalScale());
    }

    if (valueBox)
    {
        // NO OUTLINE UNTIL HOVER OR FOCUS. §6 calls removing the permanent
        // one the largest single noise reduction available, and it is: 494
        // rectangles stop competing with 494 numbers.
        auto* parent = label.getParentComponent();
        const bool hot = label.isBeingEdited()
                      || label.hasKeyboardFocus (true)
                      || (parent != nullptr && parent->isMouseOverOrDragging (true));
        if (hot)
        {
            g.setColour (label.isBeingEdited() ? colour::accent
                                               : colour::line.brighter (0.35f));
            g.drawRoundedRectangle (label.getLocalBounds().toFloat().reduced (0.5f),
                                    2.0f, 1.0f);
        }
        return;
    }

    const auto outline = label.findColour (Label::outlineColourId);
    if (! outline.isTransparent())
    {
        g.setColour (outline);
        g.drawRect (label.getLocalBounds());
    }
}

// --- combo boxes -----------------------------------------------------------

void Fm1LookAndFeel::drawComboBox (juce::Graphics& g, int width, int height, bool isButtonDown,
                                   int, int, int, int, juce::ComboBox& box)
{
    using namespace juce;

    hookHover (box);

    auto bounds = Rectangle<int> (0, 0, width, height).toFloat().reduced (0.5f);
    const float dim = box.isEnabled() ? 1.0f : 0.45f;

    g.setColour (box.findColour (ComboBox::backgroundColourId).withMultipliedAlpha (dim));
    g.fillRoundedRectangle (bounds, 2.0f);

    const bool hot = isButtonDown || box.isPopupActive()
                  || box.isMouseOverOrDragging (true)
                  || box.hasKeyboardFocus (true);

    if (hot && box.isEnabled())
    {
        g.setColour (box.hasKeyboardFocus (true)
                         ? box.findColour (ComboBox::focusedOutlineColourId)
                         : colour::line.brighter (0.35f));
        g.drawRoundedRectangle (bounds, 2.0f, 1.0f);

        // CARET ON HOVER ONLY (§6). A drop-down that is only sometimes used
        // does not need a permanent arrow saying so.
        const float cw = 7.0f, ch = 4.0f;
        const float cx = bounds.getRight() - cw - 5.0f;
        const float cy = bounds.getCentreY() - ch * 0.5f;
        Path caret;
        caret.addTriangle (cx, cy, cx + cw, cy, cx + cw * 0.5f, cy + ch);
        g.setColour (box.findColour (ComboBox::arrowColourId));
        g.fillPath (caret);
    }
}

juce::Font Fm1LookAndFeel::getComboBoxFont (juce::ComboBox& box)
{
    return sansFont (juce::jmin (12.0f, (float) box.getHeight() * 0.6f));
}

void Fm1LookAndFeel::positionComboBoxText (juce::ComboBox& box, juce::Label& label)
{
    // The caret only appears on hover, so the text keeps a constant box and
    // never shuffles sideways when the mouse arrives.
    label.setBounds (4, 1, box.getWidth() - 16, box.getHeight() - 2);
    label.setFont (getComboBoxFont (box));
}

juce::Label* Fm1LookAndFeel::createComboBoxTextBox (juce::ComboBox& box)
{
    auto* l = LookAndFeel_V4::createComboBoxTextBox (box);
    l->setColour (juce::Label::outlineColourId, juce::Colours::transparentBlack);
    l->setColour (juce::Label::backgroundColourId, juce::Colours::transparentBlack);
    hookHover (box);
    return l;
}

// --- buttons ---------------------------------------------------------------

void Fm1LookAndFeel::drawToggleButton (juce::Graphics& g, juce::ToggleButton& button,
                                       bool shouldDrawButtonAsHighlighted, bool)
{
    using namespace juce;

    // A TWO-POSITION PILL, not a checkbox (§6). The thumb's position is the
    // state and the word rides on the thumb, so what the control does is
    // readable without touching it.
    auto bounds = button.getLocalBounds().toFloat().reduced (1.0f);
    const float h = jmin (bounds.getHeight(), 20.0f);
    auto track = bounds.withHeight (h).withY (bounds.getCentreY() - h * 0.5f);
    if (track.getWidth() < 12.0f || h < 8.0f)
        return;

    const float r = h * 0.5f;
    const bool on = button.getToggleState();
    const float dim = button.isEnabled() ? 1.0f : 0.45f;

    g.setColour (colour::bgApp.withMultipliedAlpha (dim));
    g.fillRoundedRectangle (track, r);
    g.setColour ((shouldDrawButtonAsHighlighted ? colour::line.brighter (0.4f)
                                                : colour::line).withMultipliedAlpha (dim));
    g.drawRoundedRectangle (track.reduced (0.5f), r, 1.0f);

    auto inner = track.reduced (2.0f);
    auto thumb = inner.withWidth (inner.getWidth() * 0.5f);
    if (on)
        thumb.setX (inner.getCentreX());

    g.setColour (colour::textSecondary.withAlpha (0.22f * dim));
    g.fillRoundedRectangle (thumb, jmax (1.0f, r - 2.0f));

    const auto text = button.getButtonText();
    const auto font = sansFont (jmin (11.0f, h - 7.0f));
    g.setFont (font);

    if (text.isNotEmpty())
    {
        // THE DEVICE'S OWN WORD for whichever position this is. Both words at
        // once is what §6 asks for and it is not reachable from here: the
        // pair lives in ParamControl::twoWayLabels and a LookAndFeel is only
        // handed the button, whose text is the current position. See the
        // report accompanying this step.
        g.setColour (colour::textPrimary.withMultipliedAlpha (dim));
        g.drawFittedText (text, thumb.toNearestInt(), Justification::centred, 1);
    }
    else if (inner.getWidth() >= 44.0f)
    {
        // Nothing named the positions, so they are what they are.
        auto left = inner.withWidth (inner.getWidth() * 0.5f).toNearestInt();
        auto right = inner.withLeft (inner.getCentreX()).toNearestInt();
        g.setColour ((on ? colour::textDim : colour::textPrimary).withMultipliedAlpha (dim));
        g.drawFittedText ("OFF", left, Justification::centred, 1);
        g.setColour ((on ? colour::textPrimary : colour::textDim).withMultipliedAlpha (dim));
        g.drawFittedText ("ON", right, Justification::centred, 1);
    }
    else
    {
        g.setColour (colour::textPrimary.withMultipliedAlpha (dim));
        g.fillEllipse (thumb.withSizeKeepingCentre (jmin (thumb.getWidth(), h - 9.0f),
                                                    jmin (thumb.getHeight(), h - 9.0f)));
    }
}

void Fm1LookAndFeel::drawButtonBackground (juce::Graphics& g, juce::Button& button,
                                           const juce::Colour& backgroundColour,
                                           bool shouldDrawButtonAsHighlighted,
                                           bool shouldDrawButtonAsDown)
{
    using namespace juce;

    auto bounds = button.getLocalBounds().toFloat().reduced (0.5f);
    auto fill = backgroundColour;
    if (shouldDrawButtonAsDown)
        fill = fill.brighter (0.25f);
    else if (shouldDrawButtonAsHighlighted)
        fill = fill.brighter (0.12f);
    if (! button.isEnabled())
        fill = fill.withMultipliedAlpha (0.45f);

    g.setColour (fill);
    g.fillRoundedRectangle (bounds, 3.0f);
    g.setColour (shouldDrawButtonAsHighlighted ? colour::line.brighter (0.4f) : colour::line);
    g.drawRoundedRectangle (bounds, 3.0f, 1.0f);
}

juce::Font Fm1LookAndFeel::getTextButtonFont (juce::TextButton&, int buttonHeight)
{
    return sansFont (juce::jmin (13.0f, (float) buttonHeight * 0.55f));
}

// --- tabs ------------------------------------------------------------------

void Fm1LookAndFeel::drawTabButton (juce::TabBarButton& button, juce::Graphics& g,
                                    bool isMouseOver, bool)
{
    using namespace juce;

    auto area = button.getActiveArea().toFloat();
    const bool front = button.getToggleState();

    g.setColour (front ? colour::bgPage
                       : (isMouseOver ? colour::bgGroup : colour::bgApp));
    g.fillRect (area);

    if (front)
    {
        // THE PAGE'S OWN HUE, so the tab bar and the page agree before you
        // read either (§2, u-he). Keyed on the tab's NAME through the same
        // rule table the groups on that page are tinted from, because a
        // LookAndFeel is handed a button and never the Tab behind it -- and
        // a name no rule mentions (Device, Librarian, Telemetry, All) has no
        // section, which is right: they are plugin utilities, not instrument
        // pages, and §3 moves them off this bar entirely.
        g.setColour (sectionEdge (
            Layout::sectionForTab (button.getButtonText().trim().toStdString())));
        g.fillRect (area.withHeight (2.0f));
    }

    g.setColour (front ? colour::textPrimary
                       : (isMouseOver ? colour::textSecondary.brighter (0.35f)
                                      : colour::textSecondary));
    g.setFont (getTabButtonFont (button, area.getHeight()));
    g.drawFittedText (button.getButtonText().trim(), area.toNearestInt(),
                      Justification::centred, 1);
}

juce::Font Fm1LookAndFeel::getTabButtonFont (juce::TabBarButton& button, float)
{
    return sansFont (metric::tabHeight, button.getToggleState());
}

void Fm1LookAndFeel::drawTabAreaBehindFrontButton (juce::TabbedButtonBar&, juce::Graphics& g,
                                                   int w, int h)
{
    // One line, and it is the only line (§6). No shadow, no gradient.
    g.setColour (colour::line);
    g.fillRect (0, h - 1, w, 1);
}

// --- the rest of the furniture ---------------------------------------------

void Fm1LookAndFeel::drawScrollbar (juce::Graphics& g, juce::ScrollBar& bar, int x, int y,
                                    int width, int height, bool isScrollbarVertical,
                                    int thumbStartPosition, int thumbSize,
                                    bool isMouseOver, bool isMouseDown)
{
    using namespace juce;

    if (thumbSize <= 0)
        return;

    auto thumb = isScrollbarVertical
                   ? Rectangle<int> (x + 2, thumbStartPosition, width - 4, thumbSize)
                   : Rectangle<int> (thumbStartPosition, y + 2, thumbSize, height - 4);

    auto c = bar.findColour (ScrollBar::thumbColourId);
    if (isMouseDown)
        c = c.brighter (0.4f);
    else if (isMouseOver)
        c = c.brighter (0.2f);

    g.setColour (c);
    g.fillRoundedRectangle (thumb.toFloat(), (float) jmin (thumb.getWidth(), thumb.getHeight()) * 0.5f);
}

void Fm1LookAndFeel::fillTextEditorBackground (juce::Graphics& g, int width, int height,
                                               juce::TextEditor& editor)
{
    g.setColour (editor.findColour (juce::TextEditor::backgroundColourId));
    g.fillRoundedRectangle (juce::Rectangle<int> (0, 0, width, height).toFloat(), 2.0f);
}

void Fm1LookAndFeel::drawTextEditorOutline (juce::Graphics& g, int width, int height,
                                            juce::TextEditor& editor)
{
    if (! editor.isEnabled())
        return;

    const bool focused = editor.hasKeyboardFocus (true);
    g.setColour (focused ? editor.findColour (juce::TextEditor::focusedOutlineColourId)
                         : editor.findColour (juce::TextEditor::outlineColourId));
    g.drawRoundedRectangle (juce::Rectangle<int> (0, 0, width, height).toFloat().reduced (0.5f),
                            2.0f, 1.0f);
}

juce::Font Fm1LookAndFeel::getPopupMenuFont()
{
    return sansFont (13.0f);
}

void Fm1LookAndFeel::drawTooltip (juce::Graphics& g, const juce::String& text,
                                  int width, int height)
{
    using namespace juce;

    auto bounds = Rectangle<int> (0, 0, width, height);
    g.setColour (findColour (TooltipWindow::backgroundColourId));
    g.fillRect (bounds);
    g.setColour (findColour (TooltipWindow::outlineColourId));
    g.drawRect (bounds, 1);

    // The tooltip carries the parameter's address and its step count, which
    // are numbers, so it is the monospaced family (§6).
    g.setColour (findColour (TooltipWindow::textColourId));
    g.setFont (monoFont (12.0f));
    g.drawFittedText (text, bounds.reduced (6, 4), Justification::centredLeft, 10, 0.9f);
}

} // namespace fm1
