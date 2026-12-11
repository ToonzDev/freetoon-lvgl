/* sonos_say_test: the pure parts of sonos_say.c (#127): the rooms from a
 * GetZoneGroupState answer, the audioClip JSON and the TTS URL. Synthetic
 * topology (made-up addresses and ids). */
#include "../src/sonos_say.h"
#include "../src/settings.h"
#include <stdio.h>
#include <string.h>

settings_t settings;

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* two rooms: a stereo pair (Woonkamer, the coordinator .11 and an invisible
 * satellite .12) and a single speaker (Badkamer); then a group of two rooms
 * (Keuken coordinates, Hal is a member: only Keuken is a room to say in) */
static const char * TOPO_PLAIN =
    "<ZoneGroupState><ZoneGroups>"
    "<ZoneGroup Coordinator=\"RINCON_AAA01400\" ID=\"RINCON_AAA01400:1\">"
      "<ZoneGroupMember UUID=\"RINCON_AAA01400\" Location=\"http://10.0.0.11:1400/xml/device_description.xml\" ZoneName=\"Woonkamer\"/>"
      "<ZoneGroupMember UUID=\"RINCON_AAB01400\" Location=\"http://10.0.0.12:1400/xml/device_description.xml\" ZoneName=\"Woonkamer\" Invisible=\"1\"/>"
    "</ZoneGroup>"
    "<ZoneGroup Coordinator=\"RINCON_BBB01400\" ID=\"RINCON_BBB01400:7\">"
      "<ZoneGroupMember UUID=\"RINCON_BBB01400\" Location=\"http://10.0.0.21:1400/xml/device_description.xml\" ZoneName=\"Badkamer\"/>"
    "</ZoneGroup>"
    "<ZoneGroup Coordinator=\"RINCON_CCC01400\" ID=\"RINCON_CCC01400:3\">"
      "<ZoneGroupMember UUID=\"RINCON_DDD01400\" Location=\"http://10.0.0.41:1400/xml/device_description.xml\" ZoneName=\"Hal\"/>"
      "<ZoneGroupMember UUID=\"RINCON_CCC01400\" Location=\"http://10.0.0.31:1400/xml/device_description.xml\" ZoneName=\"Keuken\"/>"
    "</ZoneGroup>"
    "</ZoneGroups></ZoneGroupState>";

static void escape(const char * in, char * out, size_t n) {
    size_t o = 0;
    for (; *in && o + 7 < n; in++) {
        const char * r = *in == '<' ? "&lt;" : *in == '>' ? "&gt;" : *in == '"' ? "&quot;" : NULL;
        if (r) { strcpy(out + o, r); o += strlen(r); } else out[o++] = *in;
    }
    out[o] = 0;
}

int main(void) {
    sonos_say_room_t r[16];
    int n = sonos_say_parse_topology(TOPO_PLAIN, r, 16);
    CHECK(n == 3, "plain: %d rooms", n);
    CHECK(n >= 3 && !strcmp(r[0].room, "Woonkamer") && !strcmp(r[0].ip, "10.0.0.11") && !strcmp(r[0].uuid, "RINCON_AAA01400"),
          "pair: %s %s %s", r[0].room, r[0].ip, r[0].uuid);
    CHECK(n >= 3 && !strcmp(r[1].room, "Badkamer") && !strcmp(r[1].ip, "10.0.0.21"), "single: %s %s", r[1].room, r[1].ip);
    CHECK(n >= 3 && !strcmp(r[2].room, "Keuken") && !strcmp(r[2].ip, "10.0.0.31"), "group coordinator: %s %s", r[2].room, r[2].ip);

    /* the SOAP body carries it escaped */
    static char soap[8192];
    char esc[6000];
    escape(TOPO_PLAIN, esc, sizeof esc);
    snprintf(soap, sizeof soap, "<s:Envelope><s:Body><u:GetZoneGroupStateResponse><ZoneGroupState>%s</ZoneGroupState>"
                                "</u:GetZoneGroupStateResponse></s:Body></s:Envelope>", esc);
    sonos_say_room_t e[16];
    int ne = sonos_say_parse_topology(soap, e, 16);
    CHECK(ne == 3 && !memcmp(e, r, sizeof(sonos_say_room_t) * 3), "escaped: %d rooms, same as plain", ne);
    CHECK(sonos_say_parse_topology(TOPO_PLAIN, r, 2) == 2, "max respected");
    CHECK(sonos_say_parse_topology("<nothing/>", r, 16) == 0, "no rooms");

    /* the clip */
    char j[512];
    CHECK(sonos_say_clip_json("https://x/y?a=1&b=2", 40, j, sizeof j) > 0 &&
          strstr(j, "\"streamUrl\":\"https://x/y?a=1&b=2\"") && strstr(j, "\"volume\":40}") && strstr(j, "\"clipType\":\"CUSTOM\""), "json: %s", j);
    CHECK(sonos_say_clip_json("https://x", 0, j, sizeof j) > 0 && !strstr(j, "volume"), "no volume: %s", j);
    CHECK(sonos_say_clip_json("https://x", 250, j, sizeof j) > 0 && strstr(j, "\"volume\":100}"), "volume capped: %s", j);
    CHECK(sonos_say_clip_json("bad\"url", 40, j, sizeof j) < 0, "quote refused");
    CHECK(sonos_say_clip_json("https://x", 40, j, 20) < 0, "too small refused");

    /* the speech URL */
    char u[1400];
    sonos_say_tts_url("Het eten is klaar!", "nl", u, sizeof u);
    CHECK(!strcmp(u, "https://translate.google.com/translate_tts?ie=UTF-8&client=tw-ob&tl=nl&q=Het%20eten%20is%20klaar%21"), "url: %s", u);
    sonos_say_tts_url("caf\xc3\xa9\nnu", "en", u, sizeof u);
    CHECK(strstr(u, "tl=en&q=caf%C3%A9%20nu") != NULL, "utf-8 + newline: %s", u);
    char longt[260];
    memset(longt, 'a', 199);
    longt[199] = (char)0xc3; longt[200] = (char)0xa9; longt[201] = 0;          /* "é" across the 200-byte cut */
    sonos_say_tts_url(longt, "nl", u, sizeof u);
    CHECK(strstr(u, "%C3") == NULL, "a character cut in half is dropped: ...%s", u + strlen(u) - 12);

    printf(fails ? "%d FAILED\n" : "sonos_say_test: all checks passed\n", fails);
    return fails != 0;
}
