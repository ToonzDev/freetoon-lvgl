#ifndef STRUTIL_H
#define STRUTIL_H
/* Small string helpers for fixed-size buffers, header-only. */

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* Copy a string into a fixed buffer: cut at n-1 bytes, always NUL-terminated, like
 * snprintf(dst, n, "%s", src) but without the -Wformat-truncation warning for a cut
 * that is meant (a name, host or URL longer than its field). n == 0 writes nothing.
 * Use it where the cut is by design; where a cut would be a bug, size the buffer instead. */
static inline void str_copy(char * dst, size_t n, const char * src)
{
    if (n == 0) return;   /* like snprintf: nothing fits, nothing is written (n - 1 would wrap) */
    size_t len = strlen(src);
    if (len > n - 1) len = n - 1;
    memcpy(dst, src, len);
    dst[len] = 0;
}

/* snprintf, for a cut that is meant (a long name in a short label, a URL in a fixed buffer).
 * It goes through vsnprintf, so GCC does not warn about a result that may not fit. Same result
 * as snprintf: cut at n-1 bytes, NUL-terminated. */
static inline void __attribute__((format(printf, 3, 4)))
str_printf(char * dst, size_t n, const char * fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(dst, n, fmt, ap);
    va_end(ap);
}

#endif /* STRUTIL_H */
