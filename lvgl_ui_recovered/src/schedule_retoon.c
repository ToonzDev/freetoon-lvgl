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
 *
 * The preset temperatures ("presets": {"comfort": 20.5, ...}) are written
 * the same way (schedule_retoon_set_preset, thermostat.h on ReToon): only
 * that one number changes, every other key stays as it was.
 */
#include "schedule.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <time.h>
#include <sys/types.h>
#include <sys/stat.h>

#define RT_JSON "/mnt/data/toon-os/config/thermostat.json"

/* the file; RETOON_THERMOSTAT_JSON for tests and the sim (as retoon_bridge.c) */
static const char * rt_path(void) {
    const char * e = getenv("RETOON_THERMOSTAT_JSON");
    return e && *e ? e : RT_JSON;
}

/* one read-modify-write at a time (UI thread and web API) */
static pthread_mutex_t g_rt_mu = PTHREAD_MUTEX_INITIALIZER;

static const char * const PRESET[4] = { "comfort", "home", "sleep", "away" };

static int preset_of(const char * s) {
    for (int i = 0; i < 4; i++) if (!strncmp(s, PRESET[i], strlen(PRESET[i]))) return i;
    return -1;
}

/* the program array of a thermostat.json text into schedule_entries; a
 * text that does not parse (e.g. read while another tool was writing it)
 * leaves schedule_entries as they were */
int schedule_retoon_parse(const char * json) {
    const char * p = strstr(json, "\"program\"");
    if (!p || !(p = strchr(p, '['))) return -1;
    p++;                                   /* inside the week */
    schedule_entry_t tmp[SCHEDULE_MAX];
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
                schedule_entry_t * e = &tmp[n++];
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
    /* end = the next switch point (wrapping the week) */
    for (int i = 0; i < n; i++) {
        int nx = (i + 1) % n;
        tmp[i].end_day  = tmp[nx].start_day;
        tmp[i].end_hour = tmp[nx].start_hour;
        tmp[i].end_min  = tmp[nx].start_min;
    }
    /* written only when it differs: the open schedule screen redraws when
     * a fingerprint of schedule_entries changes (#125) */
    if (n != schedule_count || memcmp(schedule_entries, tmp, (size_t)n * sizeof tmp[0])) {
        memcpy(schedule_entries, tmp, (size_t)n * sizeof tmp[0]);
        schedule_count = n;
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

/* The whole file, or NULL. A file that does not fit is refused: writing a
 * cut-off copy back would lose its end. Returns a static buffer: callers
 * hold g_rt_mu while they use it. */
static char * read_all(const char * path) {
    FILE * f = fopen(path, "r");
    if (!f) return NULL;
    static char buf[16384];
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    int more = n == sizeof buf - 1 && fgetc(f) != EOF;
    fclose(f);
    if (more) {
        fprintf(stderr, "[sched] ReToon: %s larger than %u bytes, not used\n", path, (unsigned)sizeof buf - 1);
        return NULL;
    }
    buf[n] = 0;
    return buf;
}

/* The file as last read or written by us (#125): mtime, size and inode, as
 * toon-boilerd notices a change (mtime + size); the nanoseconds and the
 * inode catch a rewrite or a rename-over within the same second at the same
 * size. Under g_rt_mu. */
typedef struct { int known; time_t mt; long mt_ns; off_t size; ino_t ino; } rt_seen_t;
static rt_seen_t g_seen;

static rt_seen_t seen_get(const char * path) {
    rt_seen_t s = { 0, 0, 0, 0, 0 };
    struct stat st;
    if (stat(path, &st) == 0) {
        s.known = 1;
        s.mt = st.st_mtime;
        s.mt_ns = (long)st.st_mtim.tv_nsec;
        s.size = st.st_size;
        s.ino = st.st_ino;
    }
    return s;
}
static void seen_record(const char * path) { g_seen = seen_get(path); }

int schedule_retoon_file_changed(void) {
    rt_seen_t now = seen_get(rt_path());
    pthread_mutex_lock(&g_rt_mu);
    int changed = now.known && (!g_seen.known || now.mt != g_seen.mt || now.mt_ns != g_seen.mt_ns ||
                                now.size != g_seen.size || now.ino != g_seen.ino);
    pthread_mutex_unlock(&g_rt_mu);
    return changed;
}

/* text over the file: next to it, fsync, rename over it */
static int write_atomic(const char * path, const char * text) {
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s.freetoon", path);
    FILE * f = fopen(tmp, "w");
    if (!f) return -1;
    size_t len = strlen(text);
    int ok = fwrite(text, 1, len, f) == len;
    ok = (fflush(f) == 0) && ok;
    ok = (fsync(fileno(f)) == 0) && ok;
    ok = (fclose(f) == 0) && ok;
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

int schedule_retoon_load(void) {
    pthread_mutex_lock(&g_rt_mu);
    /* stat before the read: a write that lands after it shows as a change
     * next time (also when this read caught it half-way and did not parse) */
    seen_record(rt_path());
    char * js = read_all(rt_path());
    int n = js ? schedule_retoon_parse(js) : -1;
    pthread_mutex_unlock(&g_rt_mu);
    if (!js) return -1;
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
    static char prog[8192], out[24576];
    /* prog is static too: fill it under the lock, or a second save (UI and web
     * API) rewrites it while the first one splices it into the file */
    pthread_mutex_lock(&g_rt_mu);
    if (schedule_retoon_format(prog, sizeof prog) != 0) { pthread_mutex_unlock(&g_rt_mu); return -1; }
    char * js = read_all(rt_path());
    int rc = (js && schedule_retoon_splice(js, prog, out, sizeof out) == 0) ? write_atomic(rt_path(), out) : -1;
    /* our own program write is not a change from elsewhere (a preset write,
     * schedule_retoon_set_preset, does not record: it keeps whatever program
     * the file had, which the next check then reads) */
    if (rc == 0) seen_record(rt_path());
    pthread_mutex_unlock(&g_rt_mu);
    if (rc == 0)
        fprintf(stderr, "[sched] ReToon: program written to thermostat.json (%d switch points)\n", schedule_count);
    return rc;
}

/* js with presets.<name> set to centi / 100 (the "presets" object must be
 * there; a preset missing from it is added at its start). 0 = done. */
int schedule_retoon_preset_splice(const char * js, int preset, int centi, char * out, size_t sz) {
    if (preset < 0 || preset > 3) return -1;
    const char * p = strstr(js, "\"presets\"");
    const char * ob = p ? strchr(p + 9, '{') : NULL;
    if (!ob) return -1;
    for (const char * c = p + 9; c < ob; c++)          /* only  "presets" : {  */
        if (*c != ' ' && *c != ':' && *c != '\t' && *c != '\n' && *c != '\r') return -1;
    const char * oe = strchr(ob, '}');                  /* the presets hold plain numbers */
    if (!oe) return -1;
    char val[16];
    snprintf(val, sizeof val, "%d.%02d", centi / 100, centi % 100);
    if (val[strlen(val) - 1] == '0') val[strlen(val) - 1] = 0;     /* 20.50 -> 20.5 */
    char key[16];
    snprintf(key, sizeof key, "\"%s\"", PRESET[preset]);
    const char * k = strstr(ob, key);
    int w;
    if (k && k < oe) {
        const char * v = k + strlen(key);
        while (*v == ' ' || *v == ':' || *v == '\t') v++;
        const char * ve = v;
        while ((*ve >= '0' && *ve <= '9') || *ve == '.' || *ve == '-' || *ve == '+' || *ve == 'e' || *ve == 'E') ve++;
        if (ve == v) return -1;                         /* not a number: leave the file alone */
        w = snprintf(out, sz, "%.*s%s%s", (int)(v - js), js, val, ve);
    } else {
        const char * q = ob + 1;
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
        w = snprintf(out, sz, "%.*s%s: %s%s%s", (int)(ob + 1 - js), js, key, val,
                     *q == '}' ? "" : ", ", ob + 1);
    }
    return (w > 0 && (size_t)w < sz) ? 0 : -1;
}

/* js with the top-level field "key" set to val (a JSON number, true/false or a
 * quoted string, written as given), added after the opening brace when
 * missing, or removed when val is NULL. Only for fields that occur once, at
 * the top: temp_offset, preheat, max_flow_mode, max_flow, max_rate (ReToon's
 * web page keeps them there). 0 = done. */
int schedule_retoon_key_splice(const char * js, const char * key, const char * val, char * out, size_t sz) {
    char k[40];
    snprintf(k, sizeof k, "\"%s\"", key);
    const char * ob = strchr(js, '{');
    if (!ob) return -1;
    const char * p = strstr(ob, k);
    int w;
    if (p) {
        const char * v = p + strlen(k);
        while (*v == ' ' || *v == '\t' || *v == '\n' || *v == '\r') v++;
        if (*v != ':') return -1;
        v++;
        while (*v == ' ' || *v == '\t') v++;
        const char * ve = v;
        if (*v == '"') {                          /* a string: up to its closing quote */
            ve = v + 1;
            while (*ve && *ve != '"') ve += (*ve == '\\' && ve[1]) ? 2 : 1;
            if (*ve != '"') return -1;
            ve++;
        } else {
            while (*ve && *ve != ',' && *ve != '}' && *ve != '\n' && *ve != '\r' && *ve != ' ' && *ve != '\t') ve++;
        }
        if (ve == v || *v == '{' || *v == '[') return -1;   /* no objects or lists */
        if (val) {
            w = snprintf(out, sz, "%.*s%s%s", (int)(v - js), js, val, ve);
        } else {
            /* remove the field with the comma after it, or (the last field) the one before */
            const char * a = p, * b = ve;
            const char * c = b;
            while (*c == ' ' || *c == '\t' || *c == '\n' || *c == '\r') c++;
            if (*c == ',') {
                /* with the line break and indent before it (the field had a line
                 * of its own, as added here): the next field keeps its own */
                b = c + 1;
                const char * d = a;
                while (d > ob + 1 && (d[-1] == ' ' || d[-1] == '\t')) d--;
                if (d > ob + 1 && d[-1] == '\n') {
                    a = d - 1;
                    if (a > ob + 1 && a[-1] == '\r') a--;
                } else {
                    while (*b == ' ' || *b == '\t' || *b == '\n' || *b == '\r') b++;
                }
            } else {
                const char * d = a;
                while (d > ob + 1 && (d[-1] == ' ' || d[-1] == '\t' || d[-1] == '\n' || d[-1] == '\r')) d--;
                if (d > ob + 1 && d[-1] == ',') a = d - 1;
            }
            w = snprintf(out, sz, "%.*s%s", (int)(a - js), js, b);
        }
    } else {
        if (!val) { w = snprintf(out, sz, "%s", js); }
        else {
            const char * q = ob + 1;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            w = snprintf(out, sz, "%.*s\n\t%s:\t%s%s%s", (int)(ob + 1 - js), js, k, val,
                         *q == '}' ? "\n" : ",", ob + 1);
        }
    }
    return (w > 0 && (size_t)w < sz) ? 0 : -1;
}

/* One top-level field of thermostat.json (schedule_retoon_key_splice). ReToon
 * reads the file again by itself (toon-sensord for temp_offset within ~10 s,
 * seen on .16; toon-boilerd for preheat). 0 = written. */
int schedule_retoon_set_key(const char * key, const char * val) {
    static char out[24576];
    pthread_mutex_lock(&g_rt_mu);
    char * js = read_all(rt_path());
    int rc = (js && schedule_retoon_key_splice(js, key, val, out, sizeof out) == 0)
                 ? write_atomic(rt_path(), out) : -1;
    pthread_mutex_unlock(&g_rt_mu);
    fprintf(stderr, "[sched] ReToon: %s = %s in thermostat.json rc=%d\n", key, val ? val : "(removed)", rc);
    return rc;
}

/* One preset temperature into thermostat.json (toon-boilerd has no MQTT
 * command for it). centi 500..3000. 0 = written. */
int schedule_retoon_set_preset(int preset, int centi) {
    if (preset < 0 || preset > 3 || centi < 500 || centi > 3000) return -1;
    static char out[24576];
    pthread_mutex_lock(&g_rt_mu);
    char * js = read_all(rt_path());
    int rc = (js && schedule_retoon_preset_splice(js, preset, centi, out, sizeof out) == 0)
                 ? write_atomic(rt_path(), out) : -1;
    pthread_mutex_unlock(&g_rt_mu);
    fprintf(stderr, "[sched] ReToon: preset %s = %d.%02d in thermostat.json rc=%d\n",
            PRESET[preset], centi / 100, centi % 100, rc);
    return rc;
}
