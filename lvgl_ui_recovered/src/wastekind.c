/* wastekind.c: map a waste-collection label (any provider, Dutch or English) to a
 * waste_kind_t, and give each kind its icon colour. See wastekind.h. */
#define _GNU_SOURCE
#include "wastekind.h"
#include <string.h>
#include <strings.h>

/* Key words per kind (matched anywhere in the label, ignoring case). When several
 * words match, the one that starts earliest in the label wins (so "Plastic, metaal en
 * drankkartons" is PMD, not paper via "karton"). Short stems like "pap",
 * "plast" and "organi" catch the plural and compound spellings. */
static const struct { const char * word; waste_kind_t kind; } KEYS[] = {
    { "rest", WK_REST },   { "grijs", WK_REST },  { "huisvuil", WK_REST }, { "residual", WK_REST }, { "general", WK_REST },
    { "gft", WK_GFT },     { "groen", WK_GFT },   { "tuin", WK_GFT },      { "organi", WK_GFT },    { "keuken", WK_GFT },
    { "bio", WK_GFT },     { "garden", WK_GFT },  { "food", WK_GFT },      { "takken", WK_GFT },    { "snoei", WK_GFT },
    { "pap", WK_PAPIER },  { "karton", WK_PAPIER },
    { "pmd", WK_PMD },     { "plast", WK_PMD },   { "metaal", WK_PMD },    { "drank", WK_PMD },     { "verpakking", WK_PMD },
    { "blik", WK_PMD },    { "packag", WK_PMD },  { "droge", WK_PMD },     { "herbruik", WK_PMD },
    { "glas", WK_GLAS },   { "glass", WK_GLAS },
    { "textiel", WK_TEXTIEL }, { "kleding", WK_TEXTIEL }, { "textile", WK_TEXTIEL }, { "schoenen", WK_TEXTIEL },
    { "kerst", WK_KERST }, { "christmas", WK_KERST },
    { "grof", WK_GROF },   { "bulky", WK_GROF },  { "grote", WK_GROF },
    { "chemi", WK_CHEM },  { "chemo", WK_CHEM },  { "kca", WK_CHEM }, { "batter", WK_CHEM },   { "accu", WK_CHEM },     { "lamp", WK_CHEM },
    { "elektr", WK_CHEM }, { "hazard", WK_CHEM }, { "gevaarlijk", WK_CHEM },
};

waste_kind_t waste_kind_for_label(const char * label) {
    if (!label || !*label) return WK_REST;
    const char * best = NULL;
    waste_kind_t kind = WK_REST;
    for (unsigned i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++) {
        const char * p = strcasestr(label, KEYS[i].word);
        if (p && (!best || p < best)) { best = p; kind = KEYS[i].kind; }
    }
    return kind;
}

unsigned waste_kind_colour(waste_kind_t k, int light) {
    /* The colours of the reference icons (15 Dec 2026): the bin is light grey (wasteicon.c), only the
     * picture inside has the type's colour. Dark background first, then light background (darker,
     * so it stays readable on white). */
    static const unsigned C[WK_COUNT][2] = {
        [WK_REST]    = { 0xaab4c4, 0x283040 },   /* slate */
        [WK_GFT]     = { 0x5fa86c, 0x2f6e3c },   /* green */
        [WK_PAPIER]  = { 0x6f8de0, 0x1d4ed8 },   /* blue */
        [WK_PMD]     = { 0xe88a48, 0xc05a18 },   /* orange */
        [WK_GLAS]    = { 0xe8c850, 0x9a7a08 },   /* yellow */
        [WK_TEXTIEL] = { 0xa070d0, 0x60308a },   /* purple */
        [WK_KERST]   = { 0x4ca860, 0x2f7838 },   /* pine green */
        [WK_GROF]    = { 0xb87848, 0x804020 },   /* brown */
        [WK_CHEM]    = { 0xc0c0b8, 0x6a6a62 },   /* light grey */
    };
    if ((unsigned)k >= WK_COUNT) k = WK_REST;
    return C[k][light ? 1 : 0];
}
