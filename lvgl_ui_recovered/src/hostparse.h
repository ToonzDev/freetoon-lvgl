#ifndef HOSTPARSE_H
#define HOSTPARSE_H
/*
 * hostparse - an address that is stored as ONE string ("ip", "ip:port", "http://ip:port",
 * "https://name") and shown as separate fields (settings forms: IP address and Port, and for
 * Home Assistant a protocol choice). No setting key changes: the screen splits the string when
 * it opens and joins the fields when it saves. Pure C, no LVGL (tests/hostparse_test.c).
 *
 * Rules, so that join(split(x)) == x for every string a user may have stored:
 *   - the port is split off only when the address is "host:port" with digits after the colon, no
 *     path, and no other colon (an IPv6 address stays whole);
 *   - a scheme ("http://", "https://") stays in the host part;
 *   - anything else (a pasted path, text) stays whole in the host field with an empty port.
 */
#include <stddef.h>

/* "host[:port]" -> host and port ("" when none). host/port may be NULL-sized (0) to skip one. */
void hp_split(const char * in, char * host, size_t hn, char * port, size_t pn);
/* host and port -> "host:port"; just host when the port is empty; "" when the host is empty. */
void hp_join(const char * host, const char * port, char * out, size_t n);

/* Home Assistant: the same plus a protocol. A stored "https://..." gives *https = 1 and the
 * address without the scheme; "http://..." and a bare "ip:port" give 0. */
void ha_addr_split(const char * in, int * https, char * host, size_t hn, char * port, size_t pn);
/* *host may carry its own scheme (a pasted URL): then that wins over `https`. http gives the old
 * plain "ip:port" form, https gives "https://host[:port]". */
void ha_addr_join(int https, const char * host, const char * port, char * out, size_t n);

#endif
