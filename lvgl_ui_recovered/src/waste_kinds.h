/* waste_kinds: which kinds of waste the user wants to see (Settings > Apps > Waste, "Welke bakken heb je?").
 * No LVGL and no threads in here, so a host test can run it (tests/waste_kinds_test.c).
 *
 * A kind is the name the calendar uses ("Papier en karton"), not its icon: an unknown name gets the icon of
 * Restafval, and switching that one off must not hide the real Restafval. Only the names that are OFF are stored
 * (settings.waste_hidden, separated by '|'), so a kind that is new in the calendar is on by itself. */
#ifndef WASTE_KINDS_H
#define WASTE_KINDS_H

#include <stddef.h>
#include "wastecollection.h"

#define WASTE_RAW_MAX   400     /* every pickup of the calendar, before the kinds that are off are left out */
#define WASTE_KINDS_MAX 16      /* kinds in the list of the settings window */

typedef struct waste_kind_row {
    char label[40];             /* the name in the calendar */
    char date[16];              /* its next pickup */
} waste_kind_row_t;

/* Makes a name fit for the stored list: no '|', no control characters, no spaces at the ends. In place. */
void waste_kind_clean(char * name);
/* 1 when `name` is in the list of names that are off. */
int  waste_hidden_has(const char * list, const char * name);
/* Put `name` in the list (off = 1) or take it out (off = 0). When the list is full the oldest names go. */
void waste_hidden_set(char * list, size_t size, const char * name, int off);

/* From every pickup `raw` (sorted by date): the pickups from `today` on of the kinds that are on.
 * items: the soonest date per kind, the WASTE_TYPES kinds that come first (all of it is written, free places empty).
 * events: all of them, at most `max`. Returns the number of events. */
int  waste_filter(const waste_event_t * raw, int n, const char * hidden, const char * today,
                  waste_item_t items[WASTE_TYPES], waste_event_t * events, int max);
/* Every kind with a pickup from `today` on, also the ones that are off, by name. Returns how many. */
int  waste_kinds_of(const waste_event_t * raw, int n, const char * today, waste_kind_row_t * out, int max);

#endif
