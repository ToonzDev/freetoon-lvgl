#ifndef TOON_CALENDAR_H
#define TOON_CALENDAR_H
#include <stddef.h>   /* size_t */

/* Upcoming-events agenda. Merges two optional sources (settings):
 *   - calendar_ha_entity : a Home Assistant calendar.* entity (REST, Bearer)
 *   - calendar_ics_url   : a public/private .ics URL (CalDAV/Google/etc.)
 * Events from both are parsed, de-duplicated, sorted by date+time, and the
 * next CAL_MAX upcoming ones are kept. Refreshed on a slow background loop
 * (calendars don't change minute-to-minute). */

#define CAL_MAX 128

typedef struct {
    char date[12];      /* "YYYY-MM-DD" */
    char time[8];       /* "HH:MM", empty for all-day */
    char end_time[8];   /* "HH:MM", empty if none */
    char summary[80];
    unsigned char feed; /* which calendar: 0 = the Home Assistant one, 1..8 = the
                           iCal links in the order of the list (CAL_FEEDS) */
} calendar_event_t;

#define CAL_FEEDS 9         /* feed numbers 0..8 */

typedef struct {
    volatile int     connected;     /* 1 after a successful fetch from a source */
    volatile int     count;         /* number of upcoming events in ev[] */
    calendar_event_t ev[CAL_MAX];
} calendar_state_t;

extern calendar_state_t calendar_state;

int  calendar_start(void);          /* background poller; 0 on success */
int  calendar_refresh_now(void);    /* on-demand refresh (runs in caller thread); 1 = fetched */

/* calendar_state is written only on the UI thread. UI-thread code reads it
 * directly. Other threads read it only between calendar_lock()/unlock(),
 * and hand new data over with calendar_publish(); the UI thread applies it
 * in calendar_apply_pending() (called from ui_idle_tick). */
void calendar_lock(void);
void calendar_unlock(void);
void calendar_publish(const calendar_event_t * ev, int n, int connected);
void calendar_apply_pending(void);
void calendar_refresh_async(void);  /* on-demand refresh on a detached thread (UI-safe) */

/* Which calendar an event comes from (user request): a coloured bar per
 * calendar. Colours come from a palette in list order, or from the /agenda
 * page (settings.calendar_feed_style); names from the page, else the feed's
 * own X-WR-CALNAME. A client Toon uses the master's (calendar_set_remote_feeds). */
#define CAL_PALETTE_N    16   /* 8 calm colours (also the automatic ones) + 8 bright */
#define CAL_PALETTE_AUTO 8    /* the automatic assignment uses the first 8 */
extern const unsigned int cal_palette[CAL_PALETTE_N];
int          calendar_feed_count(void);          /* calendars set up (iCal links + HA) */
int          calendar_feed_exists(int feed);
unsigned int calendar_feed_color(int feed);      /* 0xRRGGBB */
int          calendar_feed_color_index(int feed);/* palette index; -1 = not a palette colour */
void         calendar_feed_name(int feed, char * out, size_t n);   /* "" when unknown */
int          calendar_colors_on(void);           /* setting on and more than one calendar */
#define CAL_COLOR_NONE (-2)                      /* "Geen": no bar for this calendar */
void         calendar_set_feed_color(int feed, int pal);   /* palette index, -1 = automatic, CAL_COLOR_NONE; caller saves */
int          calendar_feed_none(int feed);       /* 1 = no bar ("Geen"); calendar_feed_color() is 0 then */
void         calendar_set_feed_name(int feed, const char * name);   /* "" = the feed's own name; caller saves */

/* The iCal links of the settings, one calendar each: feed = position + 1 (1..CAL_FEEDS-1). The caller saves
 * the settings and calls calendar_refresh_async(). Removing a link moves the colours and names behind it up. */
enum { CAL_ICS_OK = 0, CAL_ICS_EMPTY = -1, CAL_ICS_BAD = -2, CAL_ICS_DUP = -3, CAL_ICS_FULL = -4 };
int          calendar_ics_count(void);
int          calendar_ics_get(int feed, char * out, size_t n);        /* 0 = found */
int          calendar_ics_normalize(const char * in, char * out, size_t n);   /* trims; webcal:// and a bare host become https:// */
int          calendar_ics_add(const char * url);                      /* the new feed number (>= 1) or a CAL_ICS_ error */
int          calendar_ics_set(int feed, const char * url);            /* CAL_ICS_OK or a CAL_ICS_ error */
int          calendar_ics_remove(int feed);                           /* 0 = removed */
/* An agenda to show: set up here, or (client Toon) the master's arrives. */
int          calendar_configured(void);
/* client Toon: the master's calendars, from its state frame ("cal_feeds") */
void         calendar_set_remote_feeds(int count, const int * feed, const unsigned int * color,
                                       const char names[][32]);

#endif
