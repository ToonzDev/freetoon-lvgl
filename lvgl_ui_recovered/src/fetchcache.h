#ifndef TOON_FETCHCACHE_H
#define TOON_FETCHCACHE_H

/* The last good answer of a fetch, kept in RAM (tmpfs), so a start of toonui
 * (an update, a crash, "Restart UI") can show it at once instead of waiting
 * for the network. It costs no flash writes: /var/volatile/tmp is RAM and is
 * emptied by a reboot, which is fine, because the data is only a head start.
 * The files are named ftcache_<name>. Old files are ignored (max_age_s). */

#include <stddef.h>
#include <time.h>

/* Save len bytes under name (via a temp file + rename, so a reader never
 * sees half a file). 0 on success. */
int fc_save(const char * name, const void * data, size_t len);

/* Load name into out (at most max-1 bytes) and NUL-terminate it. Fails when
 * the file is missing, empty, too big, or older than max_age_s. Returns the
 * number of bytes, or -1. *mtime gets the time it was saved (may be NULL). */
long fc_load(const char * name, void * out, size_t max, long max_age_s, time_t * mtime);

#endif
