#ifndef TOON_TILE_ROT_H
#define TOON_TILE_ROT_H

/* Auto-rotate configuration, per tile slot (tile_slots.h slot numbers).
 *
 * A tile that rotates cycles its content through a list of binding ids every few seconds.
 * This module owns that configuration and its file format; nothing else knows how it is
 * stored. It is built so that the feature can grow WITHOUT a migration:
 *
 *  - Sparse and unbounded: a table of the slots that have a configuration, not an array
 *    sized by the number of slots. More slots, more rotating tiles, longer lists: no limit
 *    here to raise (a list holds up to TILE_ROT_MEMBERS_MAX ids, a tile id up to 255 chars).
 *  - One flat key per fact, in toonui.cfg:
 *        tile_rot_version=1
 *        tile_rot_<slot>_on=1            0 or 1
 *        tile_rot_<slot>_secs=10         3..120; missing = 10
 *        tile_rot_<slot>_m0=local:agenda  the members, in order (m0, m1, ...)
 *        tile_rot_<slot>_m1=-            "-" is the tile's own (built-in) content
 *    There is no line-length limit on a list (one id per line) and no escaping.
 *  - Unknown is preserved: a key this version does not know (a field of a newer version,
 *    for instance a second list "l2_m0" or a "mode") is kept as it is and written back, so
 *    a downgrade and a later upgrade lose nothing. New fields are only ever ADDED; a missing
 *    field means the old behaviour. Bump tile_rot_version only for an incompatible change.
 *  - A bad line (no number, an absurd slot, an empty id) is ignored, never fatal; the order
 *    of lines does not matter and a gap in m0, m1, m3 closes up.
 *
 * Thread-safe (the web remote edits from another thread than the UI); the getters copy. */

#include <stdio.h>
#include <stddef.h>

#define TILE_ROT_SECS_MIN      3
#define TILE_ROT_SECS_MAX      120
#define TILE_ROT_SECS_DEFAULT  10
#define TILE_ROT_MEMBERS_MAX   512      /* per tile; more are not stored */
#define TILE_ROT_SLOT_MAX      4095     /* a larger slot number is not stored */
#define TILE_ROT_SCRATCH       (TILE_ROT_SLOT_MAX + 1)   /* the layout editor works here; never written to the file */

void tile_rot_reset(void);                          /* forget everything (before a config load) */
int  tile_rot_kv(const char * key, const char * v); /* one cfg line, key WITHOUT the "tile_rot_" prefix; 1 if used */
void tile_rot_write(FILE * f);                      /* all tile_rot_* lines */
int  tile_rot_version(void);                        /* 0 = never migrated */
void tile_rot_set_version(int v);
unsigned tile_rot_generation(void);                 /* changes whenever any tile's setup changes (for caches) */

int  tile_rot_on(int slot);                         /* switched on (and has at least one member) */
int  tile_rot_is_on_flag(int slot);                 /* the switch itself, with or without members */
void tile_rot_set_on(int slot, int on);
int  tile_rot_secs(int slot);                       /* 3..120, 10 when never set */
void tile_rot_set_secs(int slot, int secs);         /* clamped */
int  tile_rot_count(int slot);
int  tile_rot_member(int slot, int n, char * out, size_t sz);   /* the n-th (0-based) member; 0 if none */
int  tile_rot_has(int slot, const char * id);
int  tile_rot_set_member(int slot, const char * id, int on);    /* 0 only when the list is full or the id is unusable */
void tile_rot_clear(int slot);                      /* forget this tile's configuration (extras too) */

/* The members as one comma-separated text (the web remote and the old config keys), and back:
 * setting replaces the list; a comma inside an id cannot be carried, such an id is cut there. */
void tile_rot_members_csv(int slot, char * out, size_t sz);
void tile_rot_set_members_csv(int slot, const char * csv);

/* A tile's whole configuration as text ("key=value" lines, malloc'd, NULL when it has none)
 * and back (NULL clears): the layout editor carries it with the tile when tiles move. */
char * tile_rot_export(int slot);
void   tile_rot_import(int slot, const char * blob);

#endif
