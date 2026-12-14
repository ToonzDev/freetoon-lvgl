#define _GNU_SOURCE
#include "wastekind.h"
#include <string.h>
#include <strings.h>

/* Key words per kind (matched anywhere in the label, ignoring case). */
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
    /* Muted tones (chosen 2026-12-13, "option B"): the icons should sit quietly between the other
     * tiles. Dark background first, then light background (darker, so it stays readable). */
    static const unsigned C[WK_COUNT][2] = {
        [WK_REST]    = { 0x9aa3ad, 0x4b5563 },   /* grey */
        [WK_GFT]     = { 0x86b27f, 0x5a8a54 },   /* soft green */
        [WK_PAPIER]  = { 0xf2f2f2, 0x4b5563 },   /* white, grey on a light screen */
        [WK_PMD]     = { 0xd4a56a, 0xb07a3a },   /* sand */
        [WK_GLAS]    = { 0x7fa8d6, 0x4f79a8 },   /* soft blue */
        [WK_TEXTIEL] = { 0xa99bc9, 0x7a6b9e },   /* dusty purple */
        [WK_KERST]   = { 0x6f9c7e, 0x4a7a5a },   /* grey green */
        [WK_GROF]    = { 0xb89c80, 0x8a6f52 },   /* clay */
        [WK_CHEM]    = { 0xcf8f96, 0xa8636b },   /* dusty rose */
    };
    if ((unsigned)k >= WK_COUNT) k = WK_REST;
    return C[k][light ? 1 : 0];
}
