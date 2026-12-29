/* Host test for the otmonitor reader of quby_bridge (v2 object per field, v0 / v1 list, On / ON).
 *   make test-quby-otm */
#include <stdio.h>
#define main quby_bridge_main
#include "../../quby_bridge/quby_bridge.c"
#undef main

static int fails;
#define CHECK(c, msg) do { if (!(c)) { printf("FAIL %s (line %d)\n", msg, __LINE__); fails++; } } while (0)

int main(void) {
    const char * v2 = "{\"otmonitor\":{\"flamestatus\":{\"value\":\"ON\",\"unit\":\"\",\"lastupdated\":1},"
                      "\"dhwmode\":{\"value\":\"OFF\",\"unit\":\"\",\"lastupdated\":1},"
                      "\"boilertemperature\":{\"value\":45.5,\"unit\":\"\\u00b0C\",\"lastupdated\":1},"
                      "\"relmodlvl\":{\"value\":50.0,\"unit\":\"%\",\"lastupdated\":1},"
                      "\"sensorsimulation\":{\"value\":false,\"unit\":\"\",\"lastupdated\":1}}}";
    const char * v1 = "{\"otmonitor\":[{\"name\": \"flamestatus\", \"value\": \"On\", \"unit\": \"\"},"
                      "{\"name\": \"dhwmode\", \"value\": \"Off\", \"unit\": \"\"},"
                      "{\"name\": \"boilertemperature\", \"value\": 45.5, \"unit\": \"C\"},"
                      "{\"name\": \"relmodlevel\", \"value\": 50.0, \"unit\": \"%\"}]}";
    char v[32];
    CHECK(otm_find(v2, "boilertemperature", v, sizeof v) == 0 && !strcmp(v, "45.5"), "v2 number");
    CHECK(otm_bool(v2, "flamestatus") == 1 && otm_bool(v2, "dhwmode") == 0, "v2 ON / OFF");
    CHECK(otm_bool(v2, "sensorsimulation") == 0, "v2 false");
    CHECK(otm_find(v2, "relmodlvl", v, sizeof v) == 0 && !strcmp(v, "50.0"), "v2 relmodlvl");
    CHECK(otm_find(v2, "nosuchfield", v, sizeof v) != 0, "v2 missing");
    CHECK(otm_find(v1, "boilertemperature", v, sizeof v) == 0 && !strcmp(v, "45.5"), "v1 number");
    CHECK(otm_bool(v1, "flamestatus") == 1 && otm_bool(v1, "dhwmode") == 0, "v1 On / Off");
    CHECK(otm_find(v1, "relmodlvl", v, sizeof v) == 0 && !strcmp(v, "50.0"), "relmodlvl read from relmodlevel (alias)");
    CHECK(otm_find("API version removed; use /api/v2", "flamestatus", v, sizeof v) != 0, "the 410 text has nothing");
    /* the answers: only "not there" goes on to another API generation */
    CHECK(http_status_of("HTTP/1.1 429 Too Many Requests\r\n\r\n") == 429 && http_status_of("HTTP/1.0 200 OK\r\n") == 200 && http_status_of("rubbish") == 0, "HTTP status");
    CHECK(otm_answer(200, v2) == OTM_USE && otm_answer(200, v1) == OTM_USE, "200 with an otmonitor is used");
    CHECK(otm_answer(410, "{}") == OTM_NEXT_GEN && otm_answer(404, "") == OTM_NEXT_GEN && otm_answer(200, "Status:0") == OTM_NEXT_GEN, "410, 404 or no otmonitor: the next generation");
    CHECK(otm_answer(429, "") == OTM_BUSY, "429: the values stay, no other generation is asked");
    CHECK(otm_answer(503, "") == OTM_FAIL && otm_answer(0, "") == OTM_FAIL, "an error is no version problem");
    printf("%s (%d failed)\n", fails ? "FAILED" : "quby_otm_test: all passed", fails);
    return fails ? 1 : 0;
}
