#ifndef TOON_OTGW_API_H
#define TOON_OTGW_API_H

/* OTGW (OpenTherm Gateway) REST client: one place for the three API generations of OTGW-firmware.
 *   v2   /api/v2/otgw/otmonitor   {"otmonitor": {"flamestatus": {"value":"ON","unit":"","lastupdated":123}, ...}}
 *   v1   /api/v1/otgw/otmonitor   {"otmonitor": [{"name":"flamestatus","value":"On","unit":"","epoch":123}, ...]}
 *   v0   /api/v0/otgw/otmonitor   the same list as v1
 * Firmware 1.2.0 and later answers v0 and v1 with HTTP 410, older firmware has no v2 (404). otgw_fetch() asks
 * the version that worked last time and falls back to the others when that one says 404 or 410.
 * The gateway allows one otmonitor request per 1.5 s (429 over that), shared with its own web page, so all
 * FreeToon readers (telemetry poller, "Alle velden", health check) go through this one function. */

#include <stddef.h>

#define OTGW_MAX_FIELDS 96

typedef struct {
    char name[40];      /* "boilertemperature" */
    char value[48];     /* "45.5", "ON", "true" */
    char unit[12];      /* "°C", "%", "bar", "" */
} otgw_field_t;

typedef struct {
    int           api;          /* 0, 1 or 2: the generation that answered */
    int           n;
    unsigned long fetched_ms;   /* monotonic ms of the fetch */
    otgw_field_t  f[OTGW_MAX_FIELDS];
} otgw_snap_t;

/* Result of otgw_fetch */
#define OTGW_OK        1    /* `out` holds a snapshot (fresh, or the last one when asked again within 1.5 s) */
#define OTGW_OFFLINE   0    /* no answer from the host (or an error status other than the ones below) */
#define OTGW_LIMITED  -2    /* the gateway said 429: `out` holds the last snapshot when there is one */
#define OTGW_NO_API   -1    /* the host answers, but none of v2 / v1 / v0 gave an otmonitor */

/* Parse an otmonitor body of any generation. Returns the number of fields (0 = not an otmonitor). */
int otgw_parse(const char * body, otgw_snap_t * out);

/* Fetch (see above). host = "192.168.1.5" or "otgw.local[:port]". out may be NULL (only warm the cache). */
int otgw_fetch(const char * host, otgw_snap_t * out);

/* The API generation that worked last (2 until something else was needed). */
int otgw_api_version(void);

/* Look a field up by name; the names that differ between firmware generations are tried too (relmodlvl / relmodlevel). */
const otgw_field_t * otgw_find(const otgw_snap_t * s, const char * name);
int otgw_num(const otgw_snap_t * s, const char * name, float * out);   /* 1 = found and numeric */
int otgw_on(const otgw_snap_t * s, const char * name);                 /* 1 on, 0 off, -1 missing ("On", "ON", "true", "1") */

/* Paths to try, in order, for a command (POST {"command":"PR=A"}): 0 -> v2, 1 -> v1, 2 -> v0; NULL after that. */
const char * otgw_command_path(int i);
/* Did the answer to a command POST mean "accepted"? (202 {"status":"queued"}, or an old "Status:0"; not "removed" / not found) */
int otgw_command_accepted(const char * body);

/* Test hook: the clock in ms (default CLOCK_MONOTONIC). */
void otgw_api_set_clock(unsigned long (*now_ms)(void));
void otgw_api_reset(void);

#endif
