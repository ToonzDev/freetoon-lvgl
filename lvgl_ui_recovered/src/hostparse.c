#include "hostparse.h"
#include <string.h>
#include <stdio.h>
#include <strings.h>

static int has_scheme(const char * s) {
    return strncasecmp(s, "http://", 7) == 0 || strncasecmp(s, "https://", 8) == 0;
}

static void put(char * dst, size_t n, const char * s, size_t len) {
    if (!dst || n == 0) return;
    if (len >= n) len = n - 1;
    memcpy(dst, s, len);
    dst[len] = 0;
}

void hp_split(const char * in, char * host, size_t hn, char * port, size_t pn) {
    if (host && hn) host[0] = 0;
    if (port && pn) port[0] = 0;
    if (!in) return;
    const char * rest = in;
    if (has_scheme(in)) rest = strstr(in, "://") + 3;
    const char * colon = strchr(rest, ':');
    int split = colon && !strchr(colon + 1, ':') && !strchr(rest, '/') && !strchr(rest, '?') &&
                colon != rest && colon[1] != 0;
    if (split)
        for (const char * p = colon + 1; *p; p++) if (*p < '0' || *p > '9') { split = 0; break; }
    if (!split) {
        put(host, hn, in, strlen(in));
        return;
    }
    put(host, hn, in, (size_t)(colon - in));
    put(port, pn, colon + 1, strlen(colon + 1));
}

void hp_join(const char * host, const char * port, char * out, size_t n) {
    if (!out || n == 0) return;
    out[0] = 0;
    if (!host || !host[0]) return;
    if (port && port[0]) snprintf(out, n, "%s:%s", host, port);
    else snprintf(out, n, "%s", host);
}

void ha_addr_split(const char * in, int * https, char * host, size_t hn, char * port, size_t pn) {
    if (https) *https = 0;
    if (!in) { hp_split(NULL, host, hn, port, pn); return; }
    if (strncasecmp(in, "https://", 8) == 0) { if (https) *https = 1; in += 8; }
    else if (strncasecmp(in, "http://", 7) == 0) in += 7;
    hp_split(in, host, hn, port, pn);
}

void ha_addr_join(int https, const char * host, const char * port, char * out, size_t n) {
    if (!out || n == 0) return;
    out[0] = 0;
    if (!host || !host[0]) return;
    if (has_scheme(host)) { hp_join(host, port, out, n); return; }
    char hp[200];
    hp_join(host, port, hp, sizeof hp);
    if (https) snprintf(out, n, "https://%s", hp);
    else snprintf(out, n, "%s", hp);
}
