/* Host test for wastekind.c: which icon a collection label gets, and its colour. */
#include "../src/wastekind.h"
#include <stdio.h>

static int fails;
static void expect(const char * label, waste_kind_t want) {
    waste_kind_t got = waste_kind_for_label(label);
    if (got != want) { printf("FAIL: \"%s\" -> %d, wanted %d\n", label ? label : "(null)", got, want); fails++; }
}

int main(void) {
    /* HVC and other providers' own words */
    expect("Restafval", WK_REST);
    expect("GFT", WK_GFT);
    expect("Groente/Fruit/Tuinafval", WK_GFT);
    expect("Papier", WK_PAPIER);
    expect("Papier en karton", WK_PAPIER);
    expect("PMD", WK_PMD);
    expect("Plastic", WK_PMD);
    expect("Plastic/Metaal/Drankpakken", WK_PMD);
    expect("Droge herbruikbare materialen", WK_PMD);
    expect("Glas", WK_GLAS);
    expect("Textiel", WK_TEXTIEL);
    expect("Kerstbomen", WK_KERST);
    expect("Grof vuil", WK_GROF);
    expect("Grofvuil", WK_GROF);
    expect("Klein chemisch afval", WK_CHEM);
    expect("Chemokar", WK_CHEM);
    /* the first type in a joined label wins, whatever order the words are in the table */
    expect("GFT + PMD", WK_GFT);
    expect("Plastic + Papier", WK_PMD);
    expect("Papier+Plastic", WK_PAPIER);
    /* nothing known -> the grey bag */
    expect("", WK_REST);
    expect(NULL, WK_REST);
    expect("Something else", WK_REST);
    /* colours: papier is blue and glas is yellow, like the reference icons */
    if ((waste_kind_colour(WK_PAPIER, 0) & 0xff) < 0xc0) { printf("FAIL: papier must be blue\n"); fails++; }
    if ((waste_kind_colour(WK_PAPIER, 1) & 0xff) < 0xc0) { printf("FAIL: papier light must be blue\n"); fails++; }
    if ((waste_kind_colour(WK_GLAS, 0) >> 16) < 0xc0 || (waste_kind_colour(WK_GLAS, 0) & 0xff) > 0x80) { printf("FAIL: glas must be yellow\n"); fails++; }
    /* every kind has a colour on both backgrounds */
    for (int k = 0; k < WK_COUNT; k++)
        if (!waste_kind_colour((waste_kind_t)k, 0) || !waste_kind_colour((waste_kind_t)k, 1)) { printf("FAIL: kind %d has no colour\n", k); fails++; }
    printf(fails ? "%d failed\n" : "wastekind: all ok\n", fails);
    return fails != 0;
}
