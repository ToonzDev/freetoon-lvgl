#ifndef TOON_HTTP_H
#define TOON_HTTP_H

#include <stddef.h>

/* curl's "do not check the certificate" options, for every fetch that skips
 * the check. `-k` alone still makes the Toon's old curl (7.50) read and parse
 * the whole CA bundle (/etc/ssl/certs/ca-certificates.crt, ~200 KB) at each
 * start, and then not use it: 1.2-2.8 s per https fetch on a Toon 1
 * (measured 20 Dec 2026; with an empty CA file the TLS setup took 0.25 s).
 * `--cacert /dev/null` gives it nothing to read. With -k this is exactly as
 * (in)secure as before. Newer curl (8.x) skips the bundle with -k by itself.
 * Fetches that DO check (http_fetch_secure, updates) keep the full bundle. */
#define CURL_NOVERIFY "-k --cacert /dev/null "

/* Fetch a URL via curl (Toon has /usr/bin/curl + libcurl with TLS).
   We popen curl instead of linking libcurl — keeps the cross-build
   self-contained and dodges header / ABI mismatch. Plain http:// is tried
   over a direct socket first (no fork). Certificates are not checked here.
   Returns 0 on success, fills `out` with the response body up to
   `out_max-1` bytes. `out` is NUL-terminated. */
int http_fetch(const char * url, char * out, size_t out_max);

/* The HTTP status the last http_fetch on THIS thread got from a plain http:// server (200, 404, 410, 429, ...);
   0 = no answer (host down, no route) or not known (https, curl path). http_fetch itself only says 0 or -1. */
int http_last_status(void);

/* As http_fetch, but with a caller-chosen curl --max-time (seconds). Use a
   longer timeout for large payloads such as a full iCal feed. */
int http_fetch_to(const char * url, char * out, size_t out_max, int timeout_s);

/* TLS-verified fetch: https:// only, no -k. Use for
   anything that decides what code is installed or executed — marketplace
   catalog, release metadata, downloaded plugin scripts. */
int http_fetch_secure(const char * url, char * out, size_t out_max, int timeout_s);

/* As http_fetch, but uses a curl cookie jar (read+write) so a session cookie
   from a prior login authenticates the request. `jar` = writable file path. */
int http_fetch_cookies(const char * url, const char * jar, char * out, size_t out_max);

#endif
