/* wastekind: which kind of waste a collection label is about, and its colour.
 * No LVGL in here, so a host test can run it (tests/wastekind_test.c).
 * The order must match TYPES in gen_waste_icons.py. */
#ifndef WASTEKIND_H
#define WASTEKIND_H

typedef enum { WK_REST, WK_GFT, WK_PAPIER, WK_PMD, WK_GLAS, WK_TEXTIEL, WK_KERST, WK_GROF, WK_CHEM, WK_COUNT } waste_kind_t;

/* The kind a label stands for. Providers use many words ("Plastic/Metaal/Drankpakken", "Groente,
 * fruit en tuinafval", "Restafval 240L"), so it looks for key words; when a label holds several
 * ("GFT + PMD") the one that comes first wins. Unknown labels are Restafval. */
waste_kind_t waste_kind_for_label(const char * label);

/* Tint of the waste type in front of the bin: `light` is for a white background. */
unsigned waste_kind_colour(waste_kind_t k, int light);

#endif
