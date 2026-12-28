/* Host test for otgw_api.c: the otmonitor of OTGW-firmware in its three API generations, the fallback between
 * them, the 1.5 s budget and the answers that are not versions problems (429, offline).
 * http_fetch and its status are stubbed: a table of "what this URL answers".
 *   make test-otgw-api */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/otgw_api.h"
#include "../src/otgw_api.c"

/* ---- stub: http_fetch + http_last_status ---- */
typedef struct { const char * path; int status; const char * body; } route_t;   /* status 0 = no answer */
static route_t routes[8]; static int nroutes;
static int  g_status; static int calls; static char last_url[200];
static unsigned long now;
static unsigned long clk(void) { return now; }

int http_last_status(void) { return g_status; }
int http_fetch(const char * url, char * out, size_t max) {
    calls++;
    snprintf(last_url, sizeof last_url, "%s", url);
    for (int i = 0; i < nroutes; i++) {
        if (strstr(url, routes[i].path)) {
            g_status = routes[i].status;
            if (routes[i].status == 200) { snprintf(out, max, "%s", routes[i].body); return 0; }
            out[0] = 0;
            return -1;                        /* http_fetch: a non-200 is -1 and the body is gone */
        }
    }
    g_status = 0; out[0] = 0;
    return -1;
}

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL %s (line %d)\n", msg, __LINE__); fails++; } } while (0)

static const char * V2 =
    "{\"otmonitor\":{\"flamestatus\":{\"value\":\"ON\",\"unit\":\"\",\"lastupdated\":1234567},"
    "\"boilertemperature\":{\"value\":45.5,\"unit\":\"\\u00b0C\",\"lastupdated\":1234567},"
    "\"returnwatertemperature\":{\"value\":35.0,\"unit\":\"\\u00b0C\",\"lastupdated\":1234567},"
    "\"relmodlvl\":{\"value\":50.0,\"unit\":\"%\",\"lastupdated\":1234567},"
    "\"chwaterpressure\":{\"value\":1.5,\"unit\":\"bar\",\"lastupdated\":1234567},"
    "\"sensorsimulation\":{\"value\":false,\"unit\":\"\",\"lastupdated\":1234567},"
    "\"oemfaultcode\":{\"value\":0,\"unit\":\"\",\"lastupdated\":1234567}}}";

static const char * V1 =
    "{\"otmonitor\":[\n"
    " {\"name\":\"flamestatus\",\"value\":\"On\",\"unit\":\"\",\"epoch\":1700000000},\n"
    " {\"name\":\"boilertemperature\",\"value\":45.5,\"unit\":\"\xC2\xB0""C\",\"epoch\":1700000001},\n"
    " {\"name\":\"relmodlevel\",\"value\":50.0,\"unit\":\"%\",\"epoch\":1700000002},\n"
    " {\"name\":\"chwaterpressure\",\"value\":1.5,\"unit\":\"bar\",\"epoch\":1700000003}\n"
    "]}";

static void routes_set(int n, route_t * r) { memcpy(routes, r, (size_t)n * sizeof *r); nroutes = n; }
static void fresh(void) { otgw_api_reset(); calls = 0; now = 100000; otgw_api_set_clock(clk); }

int main(void) {
    otgw_snap_t s;
    float f;

    /* 1. The parser: v2 (object), v1 (list), escapes, bad input */
    CHECK(otgw_parse(V2, &s) == 7, "v2: 7 fields");
    CHECK(otgw_find(&s, "flamestatus") && !strcmp(otgw_find(&s, "flamestatus")->value, "ON"), "v2 string value");
    CHECK(otgw_num(&s, "boilertemperature", &f) && f > 45.4f && f < 45.6f, "v2 number");
    CHECK(!strcmp(otgw_find(&s, "boilertemperature")->unit, "\xC2\xB0""C"), "v2 \\u00b0 becomes UTF-8");
    CHECK(otgw_on(&s, "flamestatus") == 1, "ON is on");
    CHECK(otgw_on(&s, "sensorsimulation") == 0, "false is off");
    CHECK(otgw_on(&s, "nosuchfield") == -1, "missing is -1");
    CHECK(otgw_num(&s, "relmodlevel", &f) && f == 50.0f, "relmodlevel found as relmodlvl (alias)");
    CHECK(otgw_parse(V1, &s) == 4, "v1: 4 fields");
    CHECK(otgw_on(&s, "flamestatus") == 1, "On is on");
    CHECK(otgw_num(&s, "relmodlvl", &f) && f == 50.0f, "relmodlvl found as relmodlevel (alias)");
    CHECK(!strcmp(otgw_find(&s, "boilertemperature")->unit, "\xC2\xB0""C"), "v1 unit as is");
    CHECK(otgw_parse("API version removed; use /api/v2", &s) == 0, "the 410 text is no otmonitor");
    CHECK(otgw_parse("{\"otmonitor\":{", &s) == 0, "cut off: nothing, no crash");
    CHECK(otgw_parse("{\"otmonitor\":[{\"name\":\"a\",\"value\":\"x", &s) == 0, "cut off string: no crash");
    CHECK(otgw_parse("", &s) == 0 && otgw_parse(NULL, &s) == 0, "empty and NULL");
    /* more than OTGW_MAX_FIELDS: capped, no overflow */
    {
        static char big[20000]; int o = snprintf(big, sizeof big, "{\"otmonitor\":{");
        for (int i = 0; i < 200; i++) o += snprintf(big + o, sizeof big - (size_t)o, "%s\"f%d\":{\"value\":%d,\"unit\":\"\"}", i ? "," : "", i, i);
        snprintf(big + o, sizeof big - (size_t)o, "}}");
        CHECK(otgw_parse(big, &s) == OTGW_MAX_FIELDS, "capped at OTGW_MAX_FIELDS");
    }

    /* 2. New firmware: v2 answers, one request */
    fresh();
    routes_set(1, (route_t[]){ { "/api/v2/otgw/otmonitor", 200, V2 } });
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OK && s.api == 2 && s.n == 7, "v2 firmware: ok");
    CHECK(calls == 1 && otgw_api_version() == 2, "v2: one request");

    /* 3. Old firmware: v2 is 404, v1 answers; then v1 is asked first */
    fresh();
    routes_set(2, (route_t[]){ { "/api/v2/", 404, "" }, { "/api/v1/otgw/otmonitor", 200, V1 } });
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OK && s.api == 1 && s.n == 4, "old firmware: falls back to v1");
    CHECK(calls == 2, "v2 then v1");
    now += 2000; calls = 0;
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OK && s.api == 1, "next round");
    CHECK(calls == 1 && strstr(last_url, "/api/v1/"), "remembered: v1 first, one request");

    /* 4. The firmware is updated: v1 now says 410 -> v2 */
    routes_set(2, (route_t[]){ { "/api/v1/", 410, "" }, { "/api/v2/otgw/otmonitor", 200, V2 } });
    now += 2000; calls = 0;
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OK && s.api == 2, "after the update: back to v2");
    CHECK(calls == 2, "v1 (410) then v2");

    /* 5. v0 only (an old firmware that has no v1) */
    fresh();
    routes_set(3, (route_t[]){ { "/api/v2/", 404, "" }, { "/api/v1/", 404, "" }, { "/api/v0/otgw/otmonitor", 200, V1 } });
    CHECK(otgw_fetch("otgw.local", &s) == OTGW_OK && s.api == 0 && calls == 3, "v0 as the last resort");

    /* 6. Offline: no answer is not a version problem: one request, no fallback */
    fresh();
    routes_set(1, (route_t[]){ { "/api/v2/", 0, "" } });
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OFFLINE && calls == 1, "offline: one request, no fallback");
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OFFLINE && calls == 1, "within 1.5 s: no new request");

    /* 7. 500 / 503: the gateway is short of memory, not a version problem */
    fresh();
    routes_set(1, (route_t[]){ { "/api/v2/", 503, "" } });
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OFFLINE && calls == 1, "503: no fallback");

    /* 8. 429: keeps the last snapshot, waits 3 s, no fallback */
    fresh();
    routes_set(1, (route_t[]){ { "/api/v2/otgw/otmonitor", 200, V2 } });
    otgw_fetch("192.168.1.5", &s);
    routes_set(1, (route_t[]){ { "/api/v2/", 429, "" } });
    now += 2000; calls = 0;
    memset(&s, 0, sizeof s);
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_LIMITED && s.n == 7 && calls == 1, "429: limited, the last snapshot is given");
    now += 1600; calls = 0;
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_LIMITED && calls == 0, "after a 429 no request for 3 s");
    now += 2000; calls = 0;
    routes_set(1, (route_t[]){ { "/api/v2/otgw/otmonitor", 200, V2 } });
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OK && calls == 1, "and then it works again");

    /* 9. The budget: two reads within 1.5 s are one request */
    fresh();
    routes_set(1, (route_t[]){ { "/api/v2/otgw/otmonitor", 200, V2 } });
    otgw_fetch("192.168.1.5", &s);
    now += 500;
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_OK && s.n == 7 && calls == 1, "second reader gets the cache");
    now += 1100;
    otgw_fetch("192.168.1.5", &s);
    CHECK(calls == 2, "after 1.5 s a new request");

    /* 10. Answers, but nothing usable in any generation */
    fresh();
    routes_set(3, (route_t[]){ { "/api/v2/", 200, "<html>router login</html>" }, { "/api/v1/", 404, "" }, { "/api/v0/", 404, "" } });
    CHECK(otgw_fetch("192.168.1.5", &s) == OTGW_NO_API && calls == 3, "something that is no OTGW: NO_API");

    /* 11. Another host starts over */
    fresh();
    routes_set(2, (route_t[]){ { "/api/v2/", 404, "" }, { "/api/v1/otgw/otmonitor", 200, V1 } });
    otgw_fetch("192.168.1.5", &s);
    routes_set(1, (route_t[]){ { "/api/v2/otgw/otmonitor", 200, V2 } });
    calls = 0;
    CHECK(otgw_fetch("192.168.1.9", &s) == OTGW_OK && s.api == 2 && calls == 1, "a new host: v2 first again");

    /* 12. A host that is not a host */
    CHECK(otgw_fetch("a b;rm -rf", &s) == OTGW_OFFLINE && otgw_fetch("", &s) == OTGW_OFFLINE, "bad host: refused");

    /* 13. Commands */
    CHECK(!strcmp(otgw_command_path(0), "/api/v2/otgw/commands") && !strcmp(otgw_command_path(2), "/api/v0/otgw/command") && !otgw_command_path(3), "command paths");
    CHECK(otgw_command_accepted("{\"status\":\"queued\"}"), "202 queued");
    CHECK(otgw_command_accepted("Status:0"), "an old answer");
    CHECK(!otgw_command_accepted("API version removed; use /api/v2"), "410 text is no acceptance");
    CHECK(!otgw_command_accepted("") && !otgw_command_accepted("404 Not Found"), "empty / not found");

    printf("%s (%d failed)\n", fails ? "FAILED" : "otgw_api_test: all passed", fails);
    return fails ? 1 : 0;
}
