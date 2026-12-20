/*
 * sonos_say.c - see sonos_say.h.
 */
#include "sonos_say.h"
#include "http.h"   /* CURL_NOVERIFY */
#include "settings.h"
#include "i18n.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

/* the public key Sonos uses for local control (Home Assistant's sonos-websocket) */
#define SONOS_LOCAL_API_KEY "123e4567-e89b-12d3-a456-426655440000"
#define SONOS_APP_IP_FILE   "/mnt/data/integrations/sonos/speaker.ip"

/* ---- topology ------------------------------------------------------------ */

/* &lt; &gt; &quot; &amp; &apos; back to characters, in place */
static void xml_unescape(char * s) {
    static const struct { const char * e; char c; } map[] = {
        { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' }, { "&amp;", '&' } };
    char * w = s;
    for (const char * r = s; *r; ) {
        int hit = 0;
        if (*r == '&')
            for (size_t i = 0; i < sizeof map / sizeof map[0]; i++) {
                size_t l = strlen(map[i].e);
                if (!strncmp(r, map[i].e, l)) { *w++ = map[i].c; r += l; hit = 1; break; }
            }
        if (!hit) *w++ = *r++;
    }
    *w = 0;
}

/* the value of attribute `name` inside the tag that starts at `tag` (up to '>') */
static int tag_attr(const char * tag, const char * name, char * out, size_t n) {
    const char * end = strchr(tag, '>');
    size_t nl = strlen(name);
    for (const char * p = tag; p && (!end || p < end); p++) {
        p = strstr(p, name);
        if (!p || (end && p >= end)) break;
        if ((p == tag || p[-1] == ' ' || p[-1] == '\t' || p[-1] == '\n') && p[nl] == '=' && p[nl + 1] == '"') {
            const char * v = p + nl + 2;
            const char * q = strchr(v, '"');
            if (!q) return 0;
            size_t l = (size_t)(q - v);
            if (l >= n) l = n - 1;
            memcpy(out, v, l);
            out[l] = 0;
            return 1;
        }
    }
    out[0] = 0;
    return 0;
}

int sonos_say_parse_topology(const char * xml_in, sonos_say_room_t * out, int max) {
    if (!xml_in) return 0;
    char * xml = strdup(xml_in);
    if (!xml) return 0;
    xml_unescape(xml);
    int n = 0;
    for (const char * g = strstr(xml, "<ZoneGroup "); g && n < max; g = strstr(g + 1, "<ZoneGroup ")) {
        char coord[48];
        if (!tag_attr(g, "Coordinator", coord, sizeof coord)) continue;
        const char * gend = strstr(g, "</ZoneGroup>");
        for (const char * m = strstr(g, "<ZoneGroupMember "); m && (!gend || m < gend); m = strstr(m + 1, "<ZoneGroupMember ")) {
            char uuid[48], name[48], loc[160];
            tag_attr(m, "UUID", uuid, sizeof uuid);
            if (strcmp(uuid, coord)) continue;
            tag_attr(m, "ZoneName", name, sizeof name);
            tag_attr(m, "Location", loc, sizeof loc);
            const char * h = strstr(loc, "http://");
            if (!name[0] || !h) break;
            h += 7;
            size_t l = strcspn(h, ":/");
            if (l == 0 || l >= sizeof out[n].ip) break;
            int dup = 0;
            for (int i = 0; i < n; i++) if (!strcmp(out[i].room, name)) dup = 1;
            if (dup) break;
            memcpy(out[n].ip, h, l);
            out[n].ip[l] = 0;
            snprintf(out[n].room, sizeof out[n].room, "%s", name);
            snprintf(out[n].uuid, sizeof out[n].uuid, "%s", uuid);
            n++;
            break;
        }
    }
    free(xml);
    return n;
}

/* ---- the clip ------------------------------------------------------------- */

int sonos_say_clip_json(const char * stream_url, int volume, char * out, size_t n) {
    for (const char * c = stream_url; *c; c++)
        if (*c == '"' || *c == '\\' || (unsigned char)*c < 0x20) return -1;   /* the URL is %-encoded */
    int w;
    if (volume > 0)
        w = snprintf(out, n, "{\"name\":\"FreeToon\",\"appId\":\"nl.freetoon.sonos\",\"clipType\":\"CUSTOM\","
                             "\"priority\":\"HIGH\",\"streamUrl\":\"%s\",\"volume\":%d}", stream_url, volume > 100 ? 100 : volume);
    else
        w = snprintf(out, n, "{\"name\":\"FreeToon\",\"appId\":\"nl.freetoon.sonos\",\"clipType\":\"CUSTOM\","
                             "\"priority\":\"HIGH\",\"streamUrl\":\"%s\"}", stream_url);
    return (w < 0 || (size_t)w >= n) ? -1 : w;
}

void sonos_say_tts_url(const char * text, const char * lang, char * out, size_t n) {
    static const char hex[] = "0123456789ABCDEF";
    char t[SONOS_SAY_MAX_TEXT + 8];
    snprintf(t, sizeof t, "%.*s", SONOS_SAY_MAX_TEXT, text ? text : "");
    size_t l = strlen(t);
    while (l > 0 && ((unsigned char)t[l - 1] & 0x80)) {       /* do not end inside a UTF-8 character */
        size_t s = l - 1;
        while (s > 0 && ((unsigned char)t[s] & 0xC0) == 0x80) s--;
        unsigned char lead = (unsigned char)t[s];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (l - s >= need) break;
        l = s;
        t[l] = 0;
    }
    int o = snprintf(out, n, "https://translate.google.com/translate_tts?ie=UTF-8&client=tw-ob&tl=%s&q=", lang);
    for (const unsigned char * p = (const unsigned char *)t; *p && o > 0 && (size_t)o + 4 < n; p++) {
        unsigned char c = (*p == '\n' || *p == '\r' || *p == '\t') ? ' ' : *p;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else { out[o++] = '%'; out[o++] = hex[c >> 4]; out[o++] = hex[c & 15]; }
    }
    if (o > 0 && (size_t)o < n) out[o] = 0;
}

/* ---- talking to the speakers -------------------------------------------- */

/* Addresses and ids go into a shell command line: only plain dotted IPv4 passes. */
static int ip_ok(const char * ip) {
    if (!ip[0] || strlen(ip) > 15) return 0;
    for (const char * c = ip; *c; c++) if (!isdigit((unsigned char)*c) && *c != '.') return 0;
    return 1;
}

/* run a command, its output (up to n-1 bytes) in out; 0 = it ran */
static int run(const char * cmd, char * out, size_t n) {
    out[0] = 0;
    FILE * p = popen(cmd, "r");
    if (!p) return -1;
    size_t len = 0, r;
    while (len + 1 < n && (r = fread(out + len, 1, n - 1 - len, p)) > 0) len += r;
    out[len] = 0;
    pclose(p);
    return 0;
}

static const char * tmp_dir(void) {
    return access("/var/volatile/tmp", W_OK) == 0 ? "/var/volatile/tmp" : "/tmp";
}

/* the speaker to ask for the rooms: the Sonos app's (settings, else its file) */
static int bootstrap_ip(char * out, size_t n) {
    snprintf(out, n, "%s", settings.sonos_host);
    if (ip_ok(out)) return 1;
    FILE * f = fopen(SONOS_APP_IP_FILE, "r");
    out[0] = 0;
    if (f) {
        if (fgets(out, (int)n, f)) out[strcspn(out, "\r\n ")] = 0;
        fclose(f);
    }
    return ip_ok(out);
}

static int fetch_rooms(const char * ip, sonos_say_room_t * rooms, int max) {
    static const char env[] =
        "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
        "<u:GetZoneGroupState xmlns:u=\"urn:schemas-upnp-org:service:ZoneGroupTopology:1\"/></s:Body></s:Envelope>";
    char cmd[900];
    snprintf(cmd, sizeof cmd,
             "curl -s -m 5 -X POST -H 'Content-Type: text/xml; charset=\"utf-8\"' "
             "-H 'SOAPACTION: \"urn:schemas-upnp-org:service:ZoneGroupTopology:1#GetZoneGroupState\"' "
             "--data-binary '%s' http://%s:1400/ZoneGroupTopology/Control 2>/dev/null", env, ip);
    size_t cap = 256 * 1024;
    char * resp = malloc(cap);
    if (!resp) return 0;
    int n = run(cmd, resp, cap) == 0 ? sonos_say_parse_topology(resp, rooms, max) : 0;
    free(resp);
    return n;
}

/* one clip to one player; 1 = the speaker took it, else 0 and why */
static int clip_to(const sonos_say_room_t * r, const char * json, char * why, size_t whyn) {
    if (!ip_ok(r->ip)) { snprintf(why, whyn, "bad address"); return 0; }
    for (const char * c = r->uuid; *c; c++)
        if (!isalnum((unsigned char)*c) && *c != '_') { snprintf(why, whyn, "bad player id"); return 0; }
    /* The JSON goes through a temp file (curl --data-binary @file), so its quotes never meet
     * the shell. -k: the speaker's local API has a self-signed certificate. */
    char tmp[96], cmd[512], resp[1024];
    snprintf(tmp, sizeof tmp, "%s/sonos_say.%ld.json", tmp_dir(), (long)getpid() ^ (long)(size_t)r);
    FILE * f = fopen(tmp, "w");
    if (!f) { snprintf(why, whyn, "no temp file"); return 0; }
    fputs(json, f);
    fclose(f);
    snprintf(cmd, sizeof cmd,
             "curl -s " CURL_NOVERIFY "-m 8 -X POST -H 'X-Sonos-Api-Key: " SONOS_LOCAL_API_KEY "' -H 'Content-Type: application/json' "
             "--data-binary @%s https://%s:1443/api/v1/players/%s/audioClip 2>/dev/null", tmp, r->ip, r->uuid);
    run(cmd, resp, sizeof resp);
    unlink(tmp);
    if (strstr(resp, "\"_objectType\":\"audioClip\"")) return 1;
    const char * e = strstr(resp, "\"errorCode\":\"");
    if (e) {
        e += 13;
        snprintf(why, whyn, "%.*s", (int)strcspn(e, "\""), e);
    } else {
        snprintf(why, whyn, "%s", resp[0] ? "unexpected answer" : "no answer (no S2 speaker?)");
    }
    return 0;
}

int sonos_say(const char * text, int volume, const char * room, char * msg, size_t msgn,
              char * done, size_t donen) {
    done[0] = 0;
    if (!text || !text[0]) { snprintf(msg, msgn, "no text"); return -1; }
    char ip[64];                                  /* settings.sonos_host is 64 */
    if (!bootstrap_ip(ip, sizeof ip)) { snprintf(msg, msgn, "no Sonos known: install the Sonos app and choose a room"); return -1; }
    sonos_say_room_t all[SONOS_SAY_MAX_ROOMS];
    int n = fetch_rooms(ip, all, SONOS_SAY_MAX_ROOMS);
    if (n == 0) { snprintf(msg, msgn, "no answer from the Sonos at %s", ip); return -1; }

    const char * want = (room && room[0]) ? room : settings.sonos_zone;
    int every = room && !strcasecmp(room, "all");
    sonos_say_room_t pick[SONOS_SAY_MAX_ROOMS];
    int np = 0;
    for (int i = 0; i < n; i++)
        if (every || (want && want[0] && !strcasecmp(all[i].room, want))) pick[np++] = all[i];
    if (np == 0 && !every && (!want || !want[0])) pick[np++] = all[0];       /* no room chosen anywhere: the first */
    if (np == 0) {
        int o = snprintf(msg, msgn, "no room '%s'; rooms:", want);
        for (int i = 0; i < n && o > 0 && (size_t)o < msgn; i++)
            o += snprintf(msg + o, msgn - o, "%s %s", i ? "," : "", all[i].room);
        return -1;
    }

    char url[1200], json[1400];
    sonos_say_tts_url(text, settings.language == LANG_EN ? "en" : "nl", url, sizeof url);
    if (sonos_say_clip_json(url, volume, json, sizeof json) < 0) { snprintf(msg, msgn, "text too long"); return -1; }

    int ok = 0;
    char failed[200] = "", why[64] = "";
    for (int i = 0; i < np; i++) {
        size_t l;
        if (clip_to(&pick[i], json, why, sizeof why)) {
            ok++;
            l = strlen(done);
            snprintf(done + l, donen - l, "%s%s", l ? "," : "", pick[i].room);
        } else {
            fprintf(stderr, "[sonos_say] %s (%s): %s\n", pick[i].room, pick[i].ip, why);
            l = strlen(failed);
            snprintf(failed + l, sizeof failed - l, "%s%s: %s", l ? "; " : "", pick[i].room, why);
        }
    }
    if (ok == np) snprintf(msg, msgn, "ok");
    else snprintf(msg, msgn, "failed in %s", failed);
    return ok;
}
