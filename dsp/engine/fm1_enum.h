/* SPDX-License-Identifier: MIT
 *
 * WHICH DISPLAY KINDS ARE ENUMERATIONS, AND WHAT THEIR MEMBERS ARE CALLED.
 *
 * A VST3 publishes every one of the 494 parameters as a discrete automation
 * target with `max + 1` steps and has no way to name a step, so MODSRC,
 * MODTGT, MODCRV, LFOMODE, LFOPOL, ENTRIG, ONOFF, the filter modes, the FX
 * types and the reverb rooms all show as bare integers. The labels have to
 * come FROM THE DEVICE -- a table mirrored into a plugin goes stale the
 * moment a kind gains a member, and a label that disagrees with the panel is
 * worse than no label.
 *
 * THERE IS NO NEW NAME TABLE IN HERE. Every string below already exists
 * somewhere in the engine and is what the instrument's own screen draws:
 * FM1_FMODE_NAME, FM1_FXNAME, FM1_DESTNAME, FM1_LFO_MODE_NAME,
 * FM1_MODSRC_NAME, FM1_SLOT_NAME, FM1_FPOLE_NAME, FM1_ENVMODE_NAME,
 * FM1_ENTRIG_NAME, FM1_LFOPOL_NAME, FM1_MODCRV_NAME, FM1_EQ_MODE_NAME,
 * FM1_SHAPE_NAME. This file is the one place that says WHICH of them a kind
 * reads, and firmware/src/ui.c's ui_fmt now asks it rather than carrying a
 * second copy of the same switch -- so a descriptor and the screen cannot
 * name a member differently.
 *
 * FM1_ONOFF_NAME is the one pair that had no array: ui_fmt spelled it
 * `v ? "ON" : "OFF"` inline. It is here so that it, too, has exactly one
 * spelling.
 *
 * WHAT IS *NOT* AN ENUMERATION, and the rule that decides it: a kind is an
 * enumeration iff a control of that kind has exactly `max + 1` NAMED members,
 * one per value. That excludes the kinds whose knob is a continuous 0..127
 * mapped onto a handful of names -- K_ROOM, K_FXPOLE, K_DMODE, K_BITS,
 * K_SRATE, K_CURVE. Those are 128-step controls that happen to print a word;
 * handing a host 128 labels for them would be a lie about what the control
 * is. They keep their existing display kind and no label set, and a host
 * shows them as the continuous controls they are.
 *
 * `fm1_kind_is_smoothed` in fm1_params.h is the same shape of answer about
 * the same question -- an enum has nothing between its values -- and the two
 * lists deliberately differ by exactly those six kinds. That is not a
 * disagreement: "you cannot slide through it" is true of a reverb's ROOM;
 * "it has max+1 named members" is not.
 *
 * THE MEMBER COUNT IS A CLAIM AND IS TESTED. dsp/tests/test_blocks.cc walks
 * all 494 parameters and fails if any control's `max + 1` is not its set's
 * member count, which is recurring bug family 12 -- "a max written as a
 * literal beside a growing name table" -- turned into a test. The matrix
 * SOURCE once declared max 5 against MD_SRC_COUNT 11, so five implemented,
 * named, documented sources were unselectable for as long as they existed.
 */
#ifndef FM1_ENUM_H
#define FM1_ENUM_H

#include "fm1_params.h"
#include "fm1_shapes.h"     /* FM1_SHAPE_NAME */
#include "fm1_fmode.h"      /* FM1_FMODE_NAME */
#include "fm1_fpole.h"      /* FM1_FPOLE_NAME */
#include "fm1_slot.h"       /* FM1_SLOT_NAME */
#include "fm1_eq.h"         /* FM1_EQ_MODE_NAME */
#include "fm1_env.h"        /* FM1_ENVMODE_NAME */
#include "fm1_lfo.h"        /* FM1_LFO_MODE_NAME */
#include "fm1_route.h"      /* FM1_FXNAME, FM1_DESTNAME */

/* The only strings this file introduces, and only because they had no array
 * to point at. */
static const char *const FM1_ONOFF_NAME[2] = { "OFF", "ON" };

/* HOW MANY NAMED MEMBERS A KIND HAS, or 0 if it is not an enumeration.
 *
 * Every count is the engine's own constant, never a literal: add an LFO wave
 * and LFO_NMODES moves, so this moves, so the descriptor moves, so the
 * plugin's step list moves -- with nothing in between to forget. */
static inline uint16_t fm1_enum_count(uint8_t kind)
{
    switch (kind) {
    case K_ONOFF:   return 2u;
    case K_SHAPE:   return (uint16_t)FM1_NSHAPES;
    case K_FTYPE:   return (uint16_t)F_NMODES;
    case K_FXTYPE:  return (uint16_t)FX_NTYPES;
    case K_DEST:    return (uint16_t)DEST_NDEST;
    case K_EQMODE:  return 2u;          /* one bit, per band */
    case K_LFOMODE: return (uint16_t)LFO_NMODES;
    case K_MODSRC:  return (uint16_t)MD_SRC_COUNT;
    case K_SLOT:    return (uint16_t)SL_NTYPES;
    case K_POLES:   return (uint16_t)FP_NPOLES;
    case K_ENVMODE: return (uint16_t)ENV_M_NMODES;
    case K_ENTRIG:  return (uint16_t)ENT_NTRIG;
    case K_LFOPOL:  return (uint16_t)LFP_NPOL;
    case K_MODCRV:  return (uint16_t)MC_NCURVE;
    /* COMPOSED, NOT STORED. A matrix target's name is "V2 F1CUT",
     * "ALL PITCH", "FX3 DECAY" -- a prefix plus one of four suffix lists,
     * and fm1_modtgt_decode() owns the layout. There is deliberately no
     * table of a hundred and forty strings here (fm1_params.h says why), so
     * the count is real and fm1_enum_name returns nothing: the caller spells
     * a member with the instrument's own composer, ui_modtgt. */
    case K_MODTGT:  return (uint16_t)MT_NTARGET;
    default:        return 0u;
    }
}

/* MEMBER `v`'s NAME, or 0.
 *
 * A null answer means two different things and the COUNT tells them apart:
 *
 *   count == 0   the kind is not an enumeration. There is nothing to name.
 *   count != 0   the kind is COMPOSED (K_MODTGT) and its spelling needs the
 *                instrument's live state -- which FX type is loaded in the
 *                channel a target names, which slot type is in a voice.
 *                ui_modtgt is the one place that knows, and it is where the
 *                panel gets its answer too.
 *
 * `inst` is the band for K_EQMODE -- the three bands run different mode
 * lists, which is what keeps the EQ to one bit per band instead of a type
 * menu -- and is ignored by every other kind. */
static inline const char *fm1_enum_name(uint8_t kind, uint8_t inst, uint8_t v)
{
    if ((uint16_t)v >= fm1_enum_count(kind)) return 0;
    switch (kind) {
    case K_ONOFF:   return FM1_ONOFF_NAME[v];
    case K_SHAPE:   return FM1_SHAPE_NAME[v];
    case K_FTYPE:   return FM1_FMODE_NAME[v];
    case K_FXTYPE:  return FM1_FXNAME[v];
    case K_DEST:    return FM1_DESTNAME[v];
    case K_EQMODE:  return FM1_EQ_MODE_NAME[inst % (uint8_t)EQ_BANDS][v];
    case K_LFOMODE: return FM1_LFO_MODE_NAME[v];
    case K_MODSRC:  return FM1_MODSRC_NAME[v];
    case K_SLOT:    return FM1_SLOT_NAME[v];
    case K_POLES:   return FM1_FPOLE_NAME[v];
    case K_ENVMODE: return FM1_ENVMODE_NAME[v];
    case K_ENTRIG:  return FM1_ENTRIG_NAME[v];
    case K_LFOPOL:  return FM1_LFOPOL_NAME[v];
    case K_MODCRV:  return FM1_MODCRV_NAME[v];
    default:        return 0;
    }
}

/* A member name is one byte of length plus the characters, and the wire
 * clamps a name at BR_NAME_MAX (16). Nothing here may exceed that or the
 * descriptor would publish a name the panel does not draw. The longest are
 * Braids' shapes -- "DIGITAL FILT LP", "WAVE PARAPHONIC", 15 each. */

#endif /* FM1_ENUM_H */
