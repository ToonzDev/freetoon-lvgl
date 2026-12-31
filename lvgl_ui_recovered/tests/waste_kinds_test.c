/* Host test for waste_kinds.c: the kinds of waste that are switched off (Settings > Apps > Waste, "Mijn bakken"). */
#include "../src/waste_kinds.h"
#include <stdio.h>
#include <string.h>

static int fails, checks;
#define CHECK(c, what) do { checks++; if (!(c)) { printf("FAIL: %s\n", what); fails++; } } while (0)

int main(void) {
    /* ---- the stored list ---- */
    char l[256] = "";
    waste_hidden_set(l, sizeof l, "Papier", 0);
    CHECK(!l[0], "on while it was on: nothing stored");
    waste_hidden_set(l, sizeof l, "Papier", 1);
    waste_hidden_set(l, sizeof l, "Papier", 1);
    CHECK(!strcmp(l, "Papier"), "off twice: stored once");
    waste_hidden_set(l, sizeof l, "GFT", 1);
    waste_hidden_set(l, sizeof l, "Rest", 1);
    CHECK(!strcmp(l, "Papier|GFT|Rest"), "three names");
    CHECK(waste_hidden_has(l, "Papier") && waste_hidden_has(l, "GFT") && waste_hidden_has(l, "Rest"), "each is found");
    CHECK(!waste_hidden_has(l, "Restafval") && !waste_hidden_has(l, "Pap") && !waste_hidden_has(l, ""), "only whole names count");
    waste_hidden_set(l, sizeof l, "GFT", 0);
    CHECK(!strcmp(l, "Papier|Rest"), "the middle one out");
    waste_hidden_set(l, sizeof l, "Rest", 0);
    CHECK(!strcmp(l, "Papier"), "the last one out");
    waste_hidden_set(l, sizeof l, "Papier", 0);
    CHECK(!l[0], "the only one out");
    strcpy(l, "Papier|GFT");
    waste_hidden_set(l, sizeof l, "Papier", 0);
    CHECK(!strcmp(l, "GFT"), "the first one out");
    char s[16] = "";                                           /* a full list: the oldest go, the new one always fits */
    waste_hidden_set(s, sizeof s, "aaaa", 1);
    waste_hidden_set(s, sizeof s, "bbbb", 1);
    waste_hidden_set(s, sizeof s, "ccccc", 1);
    CHECK(!strcmp(s, "aaaa|bbbb|ccccc"), "exactly full");
    waste_hidden_set(s, sizeof s, "dd", 1);
    CHECK(!strcmp(s, "bbbb|ccccc|dd"), "full: the oldest goes");
    waste_hidden_set(s, sizeof s, "123456789012345", 1);
    CHECK(!strcmp(s, "123456789012345"), "one name that fills it");
    waste_hidden_set(s, sizeof s, "1234567890123456", 1);
    CHECK(!strcmp(s, "123456789012345"), "a name that cannot fit changes nothing");

    char n[40];
    strcpy(n, "  Papier | karton\t \r"); waste_kind_clean(n);
    CHECK(!strcmp(n, "Papier / karton"), "a name is made fit for the list");
    strcpy(n, "   "); waste_kind_clean(n);
    CHECK(!n[0], "only spaces: empty");

    /* ---- the dates ---- */
    static const waste_event_t raw[] = {
        { "2026-12-30", "Papier" },                            /* yesterday */
        { "2026-12-31", "Restafval" },
        { "2027-01-04", "GFT" }, { "2027-01-04", "PMD" },      /* two on one day */
        { "2027-01-06", "Kerstbomen" },
        { "2027-01-08", "Glas" },
        { "2027-01-11", "GFT" },
        { "2027-01-13", "Papier" },
    };
    const int N = sizeof raw / sizeof raw[0];
    const char * T = "2026-12-31";
    waste_item_t it[WASTE_TYPES]; waste_event_t ev[16];
    int k = waste_filter(raw, N, "", T, it, ev, 16);
    CHECK(k == 7 && !strcmp(ev[0].label, "Restafval"), "all on: everything from today");
    CHECK(!strcmp(it[0].label, "Restafval") && !strcmp(it[1].label, "GFT") && !strcmp(it[2].label, "PMD") && !strcmp(it[3].label, "Kerstbomen"),
          "all on: the four kinds that come first");
    CHECK(!strcmp(it[1].date, "2027-01-04"), "the soonest date of a kind with two");
    k = waste_filter(raw, N, "GFT|Kerstbomen", T, it, ev, 16);
    CHECK(k == 4, "two off: their dates are gone from the list");
    CHECK(!strcmp(it[0].label, "Restafval") && !strcmp(it[1].label, "PMD") && !strcmp(it[2].label, "Glas") && !strcmp(it[3].label, "Papier"),
          "a kind that is off takes no place: Papier is in now");
    CHECK(!strcmp(it[3].date, "2027-01-13"), "Papier has its next date, not yesterday's");
    k = waste_filter(raw, N, "GFT|PMD|Restafval|Glas|Papier", T, it, ev, 16);
    CHECK(k == 1 && !strcmp(it[0].label, "Kerstbomen") && !it[1].label[0] && !it[1].date[0], "one left, the free places are empty");
    k = waste_filter(raw, N, "GFT|PMD|Restafval|Glas|Papier|Kerstbomen", T, it, ev, 16);
    CHECK(k == 0 && !it[0].date[0] && !it[3].date[0], "all off: nothing");
    k = waste_filter(raw, N, "Rest", T, it, ev, 16);
    CHECK(k == 7, "a part of a name hides nothing");
    k = waste_filter(raw, N, "", T, it, ev, 3);
    CHECK(k == 3 && !strcmp(it[3].label, "Kerstbomen"), "a short list keeps the kinds complete");
    k = waste_filter(raw, 0, "", T, it, ev, 16);
    CHECK(k == 0 && !it[0].label[0], "no calendar");

    /* ---- the list of the settings window ---- */
    waste_kind_row_t r[WASTE_KINDS_MAX];
    k = waste_kinds_of(raw, N, T, r, WASTE_KINDS_MAX);
    CHECK(k == 6, "six kinds");
    CHECK(!strcmp(r[0].label, "GFT") && !strcmp(r[1].label, "Glas") && !strcmp(r[2].label, "Kerstbomen") && !strcmp(r[3].label, "PMD") &&
          !strcmp(r[4].label, "Papier") && !strcmp(r[5].label, "Restafval"), "sorted by name");
    CHECK(!strcmp(r[0].date, "2027-01-04") && !strcmp(r[4].date, "2027-01-13"), "with their next date");
    CHECK(waste_kinds_of(raw, N, T, r, 2) == 2, "a full list stops");
    CHECK(waste_kinds_of(raw, N, "2027-02-01", r, WASTE_KINDS_MAX) == 0, "an old calendar: no kinds");

    printf(fails ? "waste_kinds: %d failed\n" : "waste_kinds: %d checks ok\n", fails ? fails : checks);
    return fails != 0;
}
