#ifndef TOON_SCHEDULE_H
#define TOON_SCHEDULE_H
#include <stddef.h>

/* Single weekly_recurring schedule entry. */
typedef struct {
    int target_state;   /* 0=Comfort 1=Home 2=Sleep 3=Away */
    int start_min;      /* 0..59 */
    int start_hour;     /* 0..23 */
    int start_day;      /* 0..6 (Toon convention: 0 = Monday) */
    int end_min;
    int end_hour;
    int end_day;
} schedule_entry_t;

#define SCHEDULE_MAX 64
extern schedule_entry_t schedule_entries[SCHEDULE_MAX];
extern int schedule_count;

/* Fetch current schedule into the schedule_entries array: from hcb_config
   via HTTP, on ReToon from thermostat.json (schedule_retoon_load()), on a
   client Toon from its master. Returns 0 on success. */
int schedule_load(void);

/* Write current schedule_entries back. Returns 0 on success. */
int schedule_save(void);

/* #125: the whole program at once (n > 0 entries), for writers outside the
 * schedule screen (POST /api/schedule, a client's state frames). Only
 * copies, and so only changes schedule_signature(), when it differs. */
void schedule_set_all(const schedule_entry_t * e, int n);

/* #125: a fingerprint of schedule_count + schedule_entries. The open
 * schedule screen compares it once a second with what it drew and redraws
 * on a difference, whoever changed the program in memory. */
unsigned schedule_signature(void);

/* #125: a program that changed outside FreeToon's memory. On a ReToon
 * master: thermostat.json's mtime / size / inode differ from the last load
 * or save (one stat(); toon-boilerd checks the same way) -> reload it.
 * 1 = reloaded. Elsewhere nothing to do (0). UI thread, while the
 * schedule screen is open. */
int schedule_poll_external(void);
int schedule_retoon_file_changed(void);

/* Append a new entry — used by the day-edit UI. Returns 0 if accepted. */
int schedule_add(const schedule_entry_t * e);

/* Copy day `from`'s switch points to the days in to_mask (bit d = day d,
   0 = Monday), replacing theirs. 0 = done (then schedule_save()),
   SCHEDULE_COPY_NOTHING = no source points / no target days,
   SCHEDULE_COPY_FULL = would exceed SCHEDULE_MAX (nothing changed). */
#define SCHEDULE_COPY_NOTHING -1
#define SCHEDULE_COPY_FULL    -2
int schedule_copy_day(int from, unsigned to_mask);

/* Remove entry at index. */
int schedule_remove(int idx);

/* Update entry at index. */
int schedule_replace(int idx, const schedule_entry_t * e);

/* ReToon (schedule_retoon.c): the program in toon-boilerd's thermostat.json;
 * schedule_load / schedule_save use these on ReToon. The parse / format /
 * splice helpers are exposed for the host test. */
int schedule_retoon_load(void);
int schedule_retoon_save(void);
int schedule_retoon_parse(const char * json);
int schedule_retoon_format(char * out, size_t sz);
int schedule_retoon_splice(const char * js, const char * prog, char * out, size_t sz);
/* A preset's temperature (0..3, centi-degrees) in the same file; the
 * splice keeps every other key. */
int schedule_retoon_set_preset(int preset, int centi);
int schedule_retoon_preset_splice(const char * js, int preset, int centi, char * out, size_t sz);
/* A top-level field of thermostat.json (temp_offset, preheat): val is the
 * JSON value as text ("-1.5", "true"), NULL removes the field. 0 = done. */
int schedule_retoon_set_key(const char * key, const char * val);
int schedule_retoon_key_splice(const char * js, const char * key, const char * val, char * out, size_t sz);

/* Returns hex color for a given target_state for consistent UI coloring. */
unsigned schedule_state_color(int state);
const char * schedule_state_name(int state);
const char * schedule_day_short(int day);   /* "Ma", "Di", ... ("Mon", "Tue", ... in English) */

/* Returns index (0..schedule_count-1) of the entry active right now. -1 if no entries. */
int schedule_current_entry_index(void);

/* Returns 0..3 = the preset the schedule says is active right now (the
 * most-recent past start_time, wrapping the week). -1 if no entries. */
int schedule_program_now(void);
/* The preset (0..3) the weekly program has on toon_day (0 = Monday .. 6 = Sunday) at minute
 * (0..1439), from the program in memory; -1 when there is none. "Vandaag als zondag"
 * (thermo_quick.c) asks it for day 6. */
int schedule_program_at(int toon_day, int minute);

#endif
