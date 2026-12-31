#ifndef TOON_WASTECOLLECTION_H
#define TOON_WASTECOLLECTION_H

#include <stddef.h>

/* Waste-collection dates ("Afvalkalender"). A background thread fills waste_state from
 * one of three sources, in this order of preference:
 *   1. a provider plugin: /mnt/data/wastefetch runs the ToonSoftwareCollective provider
 *      script and writes an ICS file;
 *   2. a direct iCal URL (or file://) in the settings;
 *   3. the legacy HVC Groep inzamelkalender REST API. Two-step:
 *      1) postcode+huisnummer → BAG ID; 2) BAG → afvalstromen.
 *      IDs we care about (see cyberjunky/home-assistant-hvcgroep):
 *        2 = Restafval  3 = Papier  5 = GFT  6 = Plastic */

#define WASTE_TYPES 4           /* fixed slots in items[]: one per waste type, soonest date */
#define WASTE_MAX_EVENTS 128    /* the full upcoming list for the big waste screen */

typedef struct {
    char    label[40];      /* HVC: "Restafval"/"GFT"/... ; ICS: the raw calendar
                               SUMMARY (e.g. "Droge herbruikbare materialen"). */
    char    date[16];       /* "YYYY-MM-DD", empty if none */
} waste_item_t;

typedef struct {
    char    date[16];       /* "YYYY-MM-DD" */
    char    label[40];
} waste_event_t;

typedef struct {
    volatile int connected;
    volatile int wake_fetch;   /* set to 1 to trigger an immediate re-fetch */
    char         bag_id[24];
    waste_item_t items[WASTE_TYPES];
    waste_event_t events[WASTE_MAX_EVENTS];
    int          event_count;
} waste_state_t;

extern waste_state_t waste_state;

/* What the fetcher is doing, for the status at the top right of the Afval window (like the Update screen):
 * fetching = a fetch is running or has just been asked for; last_result 0 = none yet, 1 = fetched, 2 = failed;
 * last_ok_epoch = when the dates were last fetched. Written by the fetch thread (and waste_ensure_started). */
typedef struct {
    volatile int  fetching;
    volatile int  last_result;
    volatile long last_ok_epoch;
} waste_fetch_status_t;
extern waste_fetch_status_t waste_fetch_status;
/* The kinds of waste in this Toon's own calendar and which of them are shown (settings.waste_hidden, waste_kinds.h).
 * waste_state only ever holds the kinds that are on, so no screen has to know about this. */
struct waste_kind_row;
int  waste_kinds(struct waste_kind_row * out, int max);   /* all kinds, also those that are off; 0 without a calendar */
int  waste_kind_on(const char * name);
void waste_kind_set(const char * name, int on);           /* works at once; the caller saves the settings */
int  waste_kinds_gen(void);                               /* goes up when a calendar came in (or went) */
#ifdef SIM
void waste_sim_calendar(const waste_event_t * ev, int n);
#endif

/* 1 when there is something to fetch for (postcode, calendar number, street or an iCal link). */
int waste_has_source(void);

int waste_start(void);           /* once; later calls are no-ops */
void waste_ensure_started(void); /* start when configured, else wake a re-fetch */

/* Returns the soonest pickup date and a "+"-joined types list (no cutoff hour:
   today's pickup still counts). `out_date` is empty if none scheduled. */
void waste_next_pickup(char * out_date, int dsz, char * out_labels, int lsz);

/* Soonest two distinct pickup dates plus their "+"-joined type lists.
   Returns the number filled (0..2). */
typedef struct {
    char date[16];
    char labels[40];
} waste_pickup_t;
int waste_next_2_pickups(waste_pickup_t * out1, waste_pickup_t * out2);

/* Up to max_n soonest upcoming pickups within `lead_days`, with a per-type
   pickup-day cutoff (Plastic/PMD until 21:00, others until 16:00). Used by the
   home and waste tiles and the web app; the dim screen uses
   waste_get_dim_pickup() instead. Returns count filled. */
int waste_next_n_windowed(int lead_days, waste_pickup_t * out, int max_n);
/* 1 when this Toon has waste dates of its own (its saved answer or its own fetch). A client
 * Toon then keeps them instead of the master's (client_link.c). */
int waste_own_dates(void);

/* Whole days from today to an ISO "YYYY-MM-DD" date (negative if past). */
long waste_days_until(const char * date);

/* The words for a pickup day: "Vandaag" / "Morgen" (today / tomorrow), else "wo 16 dec", the style of the
 * agenda tiles. Returns 0 for today, 1 for tomorrow, 2 for any other day (so a caller can colour it). */
int waste_when_text(const char * date, char * out, size_t outsz);

/* Checks if a waste pickup on `date` is currently within the active dim-screen display window:
 * from (lead_days) days before pickup at `alert_hour`:00, until pickup day at `alert_hour`:00.
 * If lead_days <= 0, filter is off (always active until pickup day at `alert_hour`:00).
 * Returns:
 *   1 = currently active (within window)
 *   0 = upcoming, but not yet in window (too early)
 *  -1 = expired (already past pickup day at `alert_hour`:00)
 */
int waste_dim_window_status(const char * date, int lead_days, int alert_hour);

/* Finds the soonest non-expired pickup and, if it falls within the dim warning window,
 * fills `out` with its date and "+"-joined labels and returns 1. Returns 0 if none active. */
int waste_get_dim_pickup(waste_pickup_t * out, int lead_days, int alert_hour);

/* Shorten waste category label for compact display (e.g. dim screen).
 * "Groente/Fruit/Tuinafval" -> "GFT"
 * "Plastic/Metaal/Drankpakken" -> "PMD"
 * "Papier en karton" -> "Papier"
 * Handles composite labels with "+" (e.g. "GFT + PMD"). */
void waste_shorten_label(const char * in, char * out, size_t outsz);

#endif
