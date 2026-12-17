/* hostparse_test: an address stored as one string, shown as separate fields (hostparse.c). */
#include "../src/hostparse.h"
#include <stdio.h>
#include <string.h>

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void split_is(const char * in, const char * host, const char * port) {
    char h[128], p[32];
    hp_split(in, h, sizeof h, p, sizeof p);
    CHECK(!strcmp(h, host) && !strcmp(p, port), "hp_split('%s') = '%s' / '%s', want '%s' / '%s'", in, h, p, host, port);
}
static void round_trip(const char * in) {
    char h[128], p[32], out[200];
    hp_split(in, h, sizeof h, p, sizeof p);
    hp_join(h, p, out, sizeof out);
    CHECK(!strcmp(out, in), "hp round trip of '%s' gave '%s'", in, out);
}
static void ha_is(const char * in, int https, const char * host, const char * port, const char * joined) {
    int s; char h[128], p[32], out[200];
    ha_addr_split(in, &s, h, sizeof h, p, sizeof p);
    CHECK(s == https && !strcmp(h, host) && !strcmp(p, port), "ha_addr_split('%s') = %d '%s' '%s', want %d '%s' '%s'", in, s, h, p, https, host, port);
    ha_addr_join(s, h, p, out, sizeof out);
    CHECK(!strcmp(out, joined), "ha round trip of '%s' gave '%s', want '%s'", in, out, joined);
}

int main(void) {
    /* split */
    split_is("192.168.1.50", "192.168.1.50", "");
    split_is("192.168.1.50:8080", "192.168.1.50", "8080");
    split_is("http://192.168.1.50", "http://192.168.1.50", "");
    split_is("http://192.168.1.50:8080", "http://192.168.1.50", "8080");
    split_is("https://homey.local:4443", "https://homey.local", "4443");
    split_is("", "", "");
    split_is("fe80::1", "fe80::1", "");                       /* IPv6 stays whole */
    split_is("host:abc", "host:abc", "");                     /* not a port */
    split_is("host:", "host:", "");                           /* nothing after the colon: left alone */
    split_is(":80", ":80", "");                               /* no host */
    split_is("http://10.0.0.5:8123/lovelace", "http://10.0.0.5:8123/lovelace", "");   /* a pasted path stays whole */
    split_is("10.0.0.5:8123/x", "10.0.0.5:8123/x", "");
    /* join */
    char o[64];
    hp_join("1.2.3.4", "80", o, sizeof o);  CHECK(!strcmp(o, "1.2.3.4:80"), "join: '%s'", o);
    hp_join("1.2.3.4", "", o, sizeof o);    CHECK(!strcmp(o, "1.2.3.4"), "join without port: '%s'", o);
    hp_join("", "80", o, sizeof o);         CHECK(!strcmp(o, ""), "join without host: '%s'", o);
    hp_join(NULL, NULL, o, sizeof o);       CHECK(!strcmp(o, ""), "join NULL: '%s'", o);
    hp_join("abcdefgh", "12345", o, 8);     CHECK(strlen(o) == 7, "join is cut to the buffer: '%s'", o);
    /* the port field is cut, not overrun */
    { char h[4], p[3]; hp_split("abcdefgh:123456", h, sizeof h, p, sizeof p);
      CHECK(strlen(h) == 3 && strlen(p) == 2, "split is cut to the buffers: '%s' '%s'", h, p); }
    /* everything a user may have stored comes back unchanged */
    const char * stored[] = { "", "192.168.1.50", "192.168.1.50:8080", "http://x", "http://x:80", "https://x.nl", "https://x.nl:8443",
                              "fe80::1", "host:abc", "http://10.0.0.5:8123/lovelace", "name.local", "name.local:1" };
    for (size_t i = 0; i < sizeof stored / sizeof *stored; i++) round_trip(stored[i]);
    /* Home Assistant */
    ha_is("192.168.1.10:8123", 0, "192.168.1.10", "8123", "192.168.1.10:8123");
    ha_is("192.168.1.10", 0, "192.168.1.10", "", "192.168.1.10");
    ha_is("http://192.168.1.10:8123", 0, "192.168.1.10", "8123", "192.168.1.10:8123");         /* scheme dropped: same meaning */
    ha_is("https://ha.thuis.nl", 1, "ha.thuis.nl", "", "https://ha.thuis.nl");
    ha_is("https://ha.thuis.nl:8123", 1, "ha.thuis.nl", "8123", "https://ha.thuis.nl:8123");
    ha_is("HTTPS://ha.thuis.nl", 1, "ha.thuis.nl", "", "https://ha.thuis.nl");
    ha_is("http://10.0.0.5:8123/lovelace", 0, "10.0.0.5:8123/lovelace", "", "10.0.0.5:8123/lovelace");
    ha_is("", 0, "", "", "");
    /* the user flips the protocol */
    { char out[100]; ha_addr_join(1, "192.168.1.10", "8123", out, sizeof out); CHECK(!strcmp(out, "https://192.168.1.10:8123"), "http to https: '%s'", out);
      ha_addr_join(0, "ha.nl", "", out, sizeof out); CHECK(!strcmp(out, "ha.nl"), "https to http: '%s'", out);
      ha_addr_join(0, "https://pasted.nl", "", out, sizeof out); CHECK(!strcmp(out, "https://pasted.nl"), "a pasted scheme wins: '%s'", out);
      ha_addr_join(1, "", "8123", out, sizeof out); CHECK(!strcmp(out, ""), "no host, no address: '%s'", out); }
    printf("hostparse_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
