// Scratch geometry probe. NOT part of the repository: it lives outside the
// tree, links the already-built mdone_protocol static library, and reports the
// footprint every group gets so the layout claims in the report are measured
// rather than estimated.

#include "../../temp/GitHub/fm1-laboratory/plugin/src/Fm1Layout.h"
#include "../../temp/GitHub/fm1-laboratory/plugin/src/Fm1ParameterDirectory.h"
#include "../../temp/GitHub/fm1-laboratory/plugin/src/Fm1Protocol.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

// --- the synthetic instrument, copied from plugin/tests/protocol_selftest.cpp

static void put (std::vector<uint8_t>& s, uint8_t tag, std::vector<uint8_t> payload,
                 const char* name)
{
    const size_t n = std::strlen (name);
    payload.push_back (static_cast<uint8_t> (n));
    payload.insert (payload.end(), name, name + n);
    s.push_back (tag);
    s.push_back (static_cast<uint8_t> (payload.size()));
    s.insert (s.end(), payload.begin(), payload.end());
}
static void field (std::vector<uint8_t>& s, int off, int len, const char* name)
{
    put (s, 0x03, { (uint8_t) (off & 0xFF), (uint8_t) (off >> 8),
                    (uint8_t) (len & 0xFF), (uint8_t) (len >> 8) }, name);
}
static void blockRec (std::vector<uint8_t>& s, int id, int flags, int per,
                      int ninst, int nctl, const char* name)
{
    put (s, 0x01, { (uint8_t) id, (uint8_t) flags, (uint8_t) per,
                    (uint8_t) ninst, (uint8_t) nctl }, name);
}
static void ctrl (std::vector<uint8_t>& s, int blk, int inst, int c, int mx, int dv,
                  int kind, int flags, int off, const char* name)
{
    put (s, 0x02, { (uint8_t) blk, (uint8_t) inst, (uint8_t) c, (uint8_t) mx,
                    (uint8_t) dv, (uint8_t) kind, (uint8_t) flags,
                    (uint8_t) (off & 0xFF), (uint8_t) (off >> 8) }, name);
}
static void layoutRecs (std::vector<uint8_t>& s)
{
    field (s, 0, 1, "magic");
    field (s, 1, 3, "note");
    field (s, 4, 3, "on");
    field (s, 7, 186, "p");
    field (s, 193, 308, "g");
    field (s, 501, 186, "fine");
}
static fm1::DeviceInfo realInfo()
{
    std::vector<uint8_t> b { 1, 0xE7, 3, 62, 308 & 0xFF, 308 >> 8,
                             687 & 0xFF, 687 >> 8, 0x01, 10 };
    return fm1::parseInfo (b);
}

// `inertSlots` marks the last N of each FX channel's 16 dynamic slots inert,
// which is what a loaded effect that uses only the first few does.
static std::vector<uint8_t> wholeInstrumentStream (int inertSlots)
{
    struct B { const char* name; int flags, per, ninst, nctl; };
    const B blocks[] = {
        { "VOICE",  0x01, 1,  3, 31 }, { "EQ",     0x01, 3,  9,  5 },
        { "OUT",    0x01, 4, 12,  2 }, { "SL",     0x01, 2,  6,  4 },
        { "GLOBAL", 0x00, 0,  1,  4 }, { "FX",     0x00, 0,  4, 25 },
        { "LFO",    0x00, 0,  4,  8 }, { "EN",     0x00, 0,  4,  9 },
        { "MIX",    0x00, 0,  4,  2 }, { "MD",     0x00, 0, 32,  4 },
    };

    std::vector<uint8_t> s;
    layoutRecs (s);
    int off = 7;
    int id = 0;
    for (const auto& b : blocks)
    {
        blockRec (s, id, b.flags, b.per, b.ninst, b.nctl, b.name);
        for (int inst = 0; inst < b.ninst; ++inst)
            for (int c = 0; c < b.nctl; ++c)
            {
                int mx = 127;
                if (std::string (b.name) == "MD")
                    mx = (c == 0 ? 12 : c == 1 ? 139 : c == 2 ? 5 : 127);
                else if (c == 0 && std::string (b.name) == "FX") mx = 9;
                else if (c == 25 && std::string (b.name) == "VOICE") mx = 1;
                int flags = 0;
                if (std::string (b.name) == "FX" && c >= 9)
                {
                    flags = 0x01;                                   // dynamic
                    if (c >= 25 - inertSlots) flags |= 0x02;        // inert
                }
                ctrl (s, id, inst, c, mx, 0, 0, flags, off++, "C");
            }
        ++id;
    }
    return s;
}

// --- the layout arithmetic, mirroring Fm1SynthPages.cpp ---------------------

static constexpr int kPad = 8, kTitleH = 20, kGap = 8, kEdgeH = 2;
struct CellSize { int w, h; };
static const CellSize kLadder[] = { { 132, 124 }, { 108, 100 }, { 92, 86 }, { 76, 72 } };

static int chooseColumns (int count, int cap)
{
    const int n = std::max (1, count);
    cap = std::max (1, std::min (cap, 6));
    int best = 1, bestScore = std::numeric_limits<int>::max(),
        bestRows = std::numeric_limits<int>::max();
    for (int c = 1; c <= cap; ++c)
    {
        const int rows = (n + c - 1) / c;
        const int score = (rows * c - n) + std::abs (c - 4);
        if (score < bestScore || (score == bestScore && rows < bestRows))
        { best = c; bestScore = score; bestRows = rows; }
    }
    return best;
}

struct Box { std::string name; int live, dead; int x, y, w, h; int empty = 0; };

// The OLD rule, for the before/after: four to a row, 82 x 84, pad 10.
static void sizeOld (Box& b)
{
    const int n = b.live + b.dead;
    const int cols = std::max (1, std::min (4, n));
    const int rows = (n + cols - 1) / cols;
    b.w = cols * 82 + 20;
    b.h = 2 + 20 + rows * 84 + 10;
    b.empty = rows * cols - n;
}

static void sizeNew (Box& b, int cellW, int cellH, int widthLimit)
{
    const int tinyW = std::max (48, cellW * 3 / 4);
    const int tinyH = std::max (38, cellH * 11 / 20);
    const int budget = std::max (cellW, widthLimit - 2 * kPad);
    const int cols = chooseColumns (b.live, std::max (1, budget / cellW));
    const int rows = b.live == 0 ? 0 : (b.live + cols - 1) / cols;
    const int tailBudget = b.live == 0 ? budget : cols * cellW;
    const int tinyCols = std::max (1, std::min (b.dead, std::max (1, tailBudget / tinyW)));
    const int tinyRows = b.dead == 0 ? 0 : (b.dead + tinyCols - 1) / tinyCols;
    b.w = std::max ({ cols * cellW, tinyCols * tinyW, 104 }) + 2 * kPad;
    b.h = kEdgeH + kTitleH + std::max (rows, (b.live + b.dead) == 0 ? 1 : 0) * cellH
        + (tinyRows > 0 ? 4 + tinyRows * tinyH : 0) + kPad;
    b.empty = (rows * cols - b.live) + (tinyRows * tinyCols - b.dead);
}

// Old: shelf flow.  New: bottom-left skyline.
static void packShelf (std::vector<Box>& bs, int avail, int& outW, int& outH)
{
    int x = 0, y = 0, rowH = 0; outW = 0;
    for (auto& b : bs)
    {
        if (x > 0 && x + b.w > avail) { x = 0; y += rowH + kGap; rowH = 0; }
        b.x = x; b.y = y;
        x += b.w + kGap;
        rowH = std::max (rowH, b.h);
        outW = std::max (outW, b.x + b.w);
    }
    outH = y + rowH;
}

static void packSkyline (std::vector<Box>& bs, int avail, int& outW, int& outH)
{
    std::vector<Box*> placed;
    outW = outH = 0;
    for (auto& b : bs)
    {
        b.w = std::min (b.w, avail);
        int bestX = 0, bestY = std::numeric_limits<int>::max();
        auto consider = [&] (int x)
        {
            if (x + b.w > avail) return;
            int y = 0;
            for (auto* p : placed)
                if (p->x < x + b.w && x < p->x + p->w)
                    y = std::max (y, p->y + p->h + kGap);
            if (y < bestY || (y == bestY && x < bestX)) { bestY = y; bestX = x; }
        };
        consider (0);
        for (auto* p : placed) consider (p->x + p->w + kGap);
        if (bestY == std::numeric_limits<int>::max()) bestY = 0;
        b.x = bestX; b.y = bestY;
        placed.push_back (&b);
        outW = std::max (outW, b.x + b.w);
        outH = std::max (outH, b.y + b.h);
    }
}

static long area (const std::vector<Box>& bs)
{
    long a = 0;
    for (const auto& b : bs) a += (long) b.w * b.h;
    return a;
}

int main (int argc, char** argv)
{
    const int winW = argc > 1 ? std::atoi (argv[1]) : 1440;
    const int winH = argc > 2 ? std::atoi (argv[2]) : 900;
    const int inert = argc > 3 ? std::atoi (argv[3]) : 12;

    fm1::ParameterDirectory d;
    if (! d.buildFromDescriptors (realInfo(), wholeInstrumentStream (inert)))
    { std::printf ("directory failed\n"); return 1; }

    fm1::Layout lay;
    lay.build (d);

    // The page rectangle: the editor keeps a 34 px strip and a 30 px tab bar,
    // and SynthPage reduces by 8 and takes a 26 px selector row + 6.
    const int pageW = winW, pageH = winH - 34 - 30;
    const int avail = std::max (320, pageW - 16 - 16);
    const int viewH = std::max (160, pageH - 16 - 26 - 6);

    std::printf ("window %d x %d   page %d x %d   viewport %d x %d   "
                 "(%d inert FX slots per channel)\n\n",
                 winW, winH, pageW, pageH, avail, viewH, inert);

    for (const auto& t : lay.tabs())
    {
        // Per-voice / per-instance tabs show ONE selection, as the page does.
        const int voice = t.perVoice ? 0 : -1;
        const int inst  = t.sharedInstance ? 0 : -1;

        std::vector<Box> boxes;
        for (const auto& g : t.groups)
        {
            if (g.name.empty()) continue;           // the matrix: its own page
            Box b; b.name = g.name; b.live = 0; b.dead = 0;
            for (int idx : g.entries)
            {
                const auto& e = d[idx];
                if (voice >= 0 && e.voice >= 0 && e.voice != voice) continue;
                if (inst >= 0 && e.sub != inst) continue;
                (e.isInert() ? b.dead : b.live)++;
            }
            if (b.live + b.dead > 0) boxes.push_back (b);
        }
        if (boxes.empty()) continue;

        auto before = boxes, after = boxes;
        for (auto& b : before) sizeOld (b);
        int bw = 0, bh = 0;
        packShelf (before, std::max (320, pageW - 16 - 16), bw, bh);

        int aw = 0, ah = 0; CellSize used = kLadder[3]; int usedWidth = avail;
        {
            long bestDead = 0; bool found = false;
            for (const auto& s : kLadder)
            {
                for (int e : { 8, 7, 6, 5, 4 })
                {
                    const int width = std::max (360, std::min (avail, avail * e / 8));
                    auto trial = boxes;
                    for (auto& b : trial) sizeNew (b, s.w, s.h, width);
                    int w = 0, h = 0;
                    packSkyline (trial, width, w, h);
                    if (h > viewH) continue;
                    const long dead = (long) w * h - area (trial);
                    if (! found || dead < bestDead)
                    { found = true; bestDead = dead; used = s; usedWidth = width; }
                }
                if (found) break;
            }
            after = boxes;
            for (auto& b : after) sizeNew (b, used.w, used.h, usedWidth);
            packSkyline (after, usedWidth, aw, ah);
        }

        int eb = 0, ea = 0, cb = 0, ca = 0;
        for (size_t i = 0; i < boxes.size(); ++i)
        {
            eb += before[i].empty; ea += after[i].empty;
            cb += boxes[i].live + boxes[i].dead;
        }
        ca = cb;

        std::printf ("%-7s  %zu groups, %d controls\n", t.name.c_str(), boxes.size(), cb);
        std::printf ("  BEFORE  4-wide 82x84, shelf flow: bbox %4d x %-4d  "
                     "dead space between groups %5.1f%%  empty grid cells %2d/%d  "
                     "covers %.1f%% of the viewport%s\n",
                     bw, bh, 100.0 * (1.0 - area (before) / ((double) bw * bh)),
                     eb, cb + eb,
                     100.0 * area (before) / ((double) avail * viewH),
                     bh > viewH ? "   SCROLLS" : "");
        std::printf ("  AFTER   packed into %d of %d px\n", usedWidth, avail);
        std::printf ("  AFTER   cell %3dx%-3d, skyline   : bbox %4d x %-4d  "
                     "dead space between groups %5.1f%%  empty grid cells %2d/%d  "
                     "covers %.1f%% of the viewport%s\n",
                     used.w, used.h, aw, ah,
                     100.0 * (1.0 - area (after) / ((double) aw * ah)),
                     ea, ca + ea,
                     100.0 * area (after) / ((double) avail * viewH),
                     ah > viewH ? "   SCROLLS" : "");
        for (size_t i = 0; i < boxes.size(); ++i)
            std::printf ("      %-12s %2d live %2d inert   before %4dx%-4d at (%4d,%4d)"
                         "   after %4dx%-4d at (%4d,%4d)\n",
                         boxes[i].name.c_str(), boxes[i].live, boxes[i].dead,
                         before[i].w, before[i].h, before[i].x, before[i].y,
                         after[i].w, after[i].h, after[i].x, after[i].y);
        std::printf ("\n");
    }
    return 0;
}
