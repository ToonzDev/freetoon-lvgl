#ifndef TOON_FETCHCACHE_H
#define TOON_FETCHCACHE_H

/* The last good answer of a fetch, kept in RAM (tmpfs), so a start of toonui
 * (an update, a crash, "Restart UI") can show it at once instead of waiting
 * for the network. It costs no flash writes: /var/volatile/tmp is RAM and is
 * emptied by a reboot, which is fine, because the data is only a head start.
 * The files are named ftcache_<name>. Old files are ignored (max_age_s). */

#include <stddef.h>
#include <time.h>

/* Every file starts with one text line "FTC2 <length> <checksum> <key>\n" and
 * then the answer itself. The key says what the answer is for (the place of a
 * forecast, the sources of a calendar): a load with another key fails, so an
 * answer of the old city or the old calendar is never shown. The length and
 * checksum catch a half-written or damaged file. A file from an older build
 * has no such line and is ignored. The answer must be text or a format that
 * is written field by field: never a dump of a C struct, whose layout can
 * change in a later release. */

/* Save len bytes under name for key (no newline in key), via a temp file +
 * rename, so a reader never sees half a file. 0 on success. */
int fc_save(const char * name, const char * key, const void * data, size_t len);

/* Load name into out (at most max-1 bytes) and NUL-terminate it. Fails when
 * the file is missing, empty, too big, damaged, saved for another key, or
 * older than max_age_s. Returns the number of bytes, or -1. *mtime gets the
 * time it was saved (may be NULL). */
long fc_load(const char * name, const char * key, void * out, size_t max, long max_age_s, time_t * mtime);

#endif
