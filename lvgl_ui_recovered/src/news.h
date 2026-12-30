#ifndef TOON_NEWS_H
#define TOON_NEWS_H

#include <stddef.h>
#include <time.h>

/* Built-in RSS newsreader. A background thread fetches the feeds in
 * settings.news_rss_url (one URL per line, every 15 min), merges them and keeps
 * a small list of headline + link + body items that the home screen renders as
 * a scrolling ticker. */

#define NEWS_MAX_FEEDS    12
#define NEWS_MAX_PER_FEED 12
#define NEWS_MAX_ITEMS    144  /* up to 12 items per feed across 12 feeds */
#define NEWS_TITLE_MAX    160
#define NEWS_LINK_MAX     256
#define NEWS_BODY_MAX     4096  /* full article text from RSS <description> */

int  news_start(void);                 /* spawn fetch thread */
void news_wake_fetch(void);            /* wake or trigger immediate feed fetch */
/* Synchronously fetch+parse `url` (for the settings Test button). Returns the
 * headline count (>=0) or -1 on error; writes a human message into `msg`. */
int  news_test_feed(const char * url, char * msg, size_t msgsz);
int  news_count(void);                 /* number of headlines currently held */
time_t news_last_update(void);         /* when the feeds were last fetched (0 = not yet) */
int  news_seq(void);                   /* monotonic counter incremented on each update */
/* Copy the i-th headline + link into the given buffers. Returns 0 on success. */
int  news_item(int i, char * title, size_t tsz, char * link, size_t lsz);
/* Copy the i-th article body (RSS <description>, HTML-stripped). 0 on success. */
int  news_body(int i, char * body, size_t bsz);

/* Slave-bridge setters — let client_link_apply_state() replace the in-memory
 * list with what the master Toon publishes. Safe to call repeatedly. */
void news_set_count(int n);
void news_set_item_data(int i, const char * title, const char * link,
                        const char * body, int feed);

/* Per-feed grouping for the detailed reader. */
void news_set_feed_name(int f, const char * name);   /* set the display name of feed f */
void news_set_feed_url(int f, const char * url);      /* and its address (the sim) */
int  news_name_of_url(const char * url, char * name, size_t nsz); /* the name the feed at this address gave itself; 0 = found */
int  news_feed_count(void);                          /* number of distinct feeds */
int  news_feed_name(int f, char * name, size_t nsz); /* feed f's channel title */
int  news_item_feed(int i);                          /* feed index of item i, or -1 */

#endif
