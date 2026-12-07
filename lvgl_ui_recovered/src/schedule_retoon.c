/*
 * schedule_retoon.c: the weekly program on ReToon, in toon-boilerd's
 * /mnt/data/toon-os/config/thermostat.json (Igor: FreeToon may write it;
 * tested on .16 on 2026-12-07: toon-boilerd picks up a change by itself
 * within ~10 s, its retoon/boiler "next" follows).
 *
 *   "program": [ day 0 = Monday .. day 6 = Sunday,
 *                each [[ "HH:MM", "comfort|home|sleep|away" ], ...] ]
 *
 * schedule.c keeps intervals (start .. next switch point); here they become
 * switch points per day and back. Only the "program" array is replaced;
 * the presets and program_enabled stay as toon-boilerd wrote them. The new
 * file is written next to it and renamed over it, so toon-boilerd never
 * reads half a file.
 */
#include "schedule.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RT_JSON "/mnt/data/toon-os/config/thermostat.json"

static const char * const PRESET[4] = { "comfort", "home", "sleep", "away" };

static int preset_of(const char * s) {
    for (int i = 0; i < 4; i++) if (!strncmp(s, PRESET[i], strlen(PRESET[i]))) return i;
    return -1;
}

/* the program array of a thermostat.json text into schedule_entries */
int schedule_retoon_parse(const char * json) {
    const char * p = strstr(json, "\"program\"");
    if (!p || !(p = strchr(p, '['))) return -1;
    p++;                                   /* inside the week */
    int n = 0;
    for (int day = 0; day < 7; day++) {
        p = strchr(p, '[');                /* the day's list */
        if (!p) break;
        p++;
        /* the day's points: ["HH:MM", "preset"] until the day's closing ] */
        for (;;) {
            while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',') p++;
            if (*p == ']') { p++; break; }
            if (*p != '[') return -1;
            int h, m;
            char name[16];
            if (sscanf(p, "[\"%d:%d\", \"%15[a-z]\"]", &h, &m, name) != 3 &&
                sscanf(p, "[\"%d:%d\",\"%15[a-z]\"]", &h, &m, name) != 3) return -1;
            int st = preset_of(name);
            if (st >= 0 && n < SCHEDULE_MAX && h >= 0 && h < 24 && m >= 0 && m < 60) {
                schedule_entry_t * e = &schedule_entries[n++];
                memset(e, 0, sizeof *e);
                e->target_state = st;
                e->start_day = day;
                e->start_hour = h;
                e->start_min = m;
            }
            p = strchr(p, ']');
            if (!p) return -1;
            p++;
        }
    }
    schedule_count = n;
    /* end = the next switch point (wrapping the week) */
    for (int i = 0; i < n; i++) {
        int nx = (i + 1) % n;
        schedule_entries[i].end_day  = schedule_entries[nx].start_day;
        schedule_entries[i].end_hour = schedule_entries[nx].start_hour;
        schedule_entries[i].end_min  = schedule_entries[nx].start_min;
    }
    return n;
}

/* schedule_entries as a program array (entries sorted by start) */
int schedule_retoon_format(char * out, size_t sz) {
    size_t o = 0;
    o += (size_t)snprintf(out + o, sz - o, "[");
    for (int day = 0; day < 7 && o < sz; day++) {
        o += (size_t)snprintf(out + o, sz - o, "%s[", day ? ", " : "");
        int first = 1;
        for (int i = 0; i < schedule_count && o < sz; i++) {
            const schedule_entry_t * e = &schedule_entries[i];
            if (e->start_day != day || e->target_state < 0 || e->target_state > 3) continue;
            o += (size_t)snprintf(out + o, sz - o, "%s[\"%02d:%02d\", \"%s\"]", first ? "" : ", ",
                                  e->start_hour, e->start_min, PRESET[e->target_state]);
            first = 0;
        }
        o += (size_t)snprintf(out + o, sz - o, "]");
    }
    o += (size_t)snprintf(out + o, sz - o, "]");
    return o < sz ? 0 : -1;
}

static char * read_all(const char * path) {
    FILE * f = fopen(path, "r");
    if (!f) return NULL;
    static char buf[16384];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    fclose(f);
    buf[n] = 0;
    return buf;
}

int schedule_retoon_load(void) {
    char * js = read_all(RT_JSON);
    if (!js) return -1;
    int n = schedule_retoon_parse(js);
    fprintf(stderr, "[sched] ReToon: %d switch point(s) from thermostat.json\n", n);
    return n > 0 ? 0 : -1;
}

/* the text with its "program" array replaced by prog */
int schedule_retoon_splice(const char * js, const char * prog, char * out, size_t sz) {
    const char * p = strstr(js, "\"program\"");
    const char * a = p ? strchr(p, '[') : NULL;
    if (!a) return -1;
    int depth = 0;
    const char * e = a;
    for (; *e; e++) {
        if (*e == '[') depth++;
        else if (*e == ']' && --depth == 0) break;
    }
    if (!*e) return -1;
    int w = snprintf(out, sz, "%.*s%s%s", (int)(a - js), js, prog, e + 1);
    return (w > 0 && (size_t)w < sz) ? 0 : -1;
}

int schedule_retoon_save(void) {
    char * js = read_all(RT_JSON);
    if (!js) return -1;
    static char prog[8192], out[24576];
    if (schedule_retoon_format(prog, sizeof prog) != 0) return -1;
    if (schedule_retoon_splice(js, prog, out, sizeof out) != 0) return -1;
    char tmp[128];
    snprintf(tmp, sizeof tmp, "%s.freetoon", RT_JSON);
    FILE * f = fopen(tmp, "w");
    if (!f) return -1;
    size_t len = strlen(out);
    int ok = fwrite(out, 1, len, f) == len;
    ok = (fflush(f) == 0) && ok;
    ok = (fsync(fileno(f)) == 0) && ok;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, RT_JSON) != 0) { unlink(tmp); return -1; }
    fprintf(stderr, "[sched] ReToon: program written to thermostat.json (%d switch points)\n", schedule_count);
    return 0;
}
