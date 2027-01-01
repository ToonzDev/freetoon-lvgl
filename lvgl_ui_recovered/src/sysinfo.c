/* sysinfo.c -- see sysinfo.h. */
#include "sysinfo.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int sysinfo_cpu_pct(unsigned long long b0, unsigned long long t0, unsigned long long b1, unsigned long long t1) {
    if (t1 <= t0 || b1 < b0) return -1;
    unsigned long long d = t1 - t0, b = b1 - b0;
    if (b > d) b = d;
    return (int)((b * 100 + d / 2) / d);
}

int sysinfo_parse_stat(const char * text, unsigned long long * busy, unsigned long long * total) {
    unsigned long long v[8] = {0};
    if (!text || strncmp(text, "cpu ", 4) != 0) return 0;
    int n = sscanf(text + 4, "%llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
    if (n < 4) return 0;
    unsigned long long all = 0;
    for (int i = 0; i < 8; i++) all += v[i];
    *total = all;
    *busy = v[0] + v[1] + v[2] + v[5] + v[6];   /* user, nice, system, irq, softirq */
    return 1;
}

static int history_sample_ago(const sysinfo_cpu_history * history, unsigned ago, unsigned long long * busy, unsigned long long * total) {
    if (ago >= history->count) return 0;
    unsigned i = (history->pos + SYSINFO_CPU_HISTORY - 1 - ago) % SYSINFO_CPU_HISTORY;
    *busy = history->busy[i];
    *total = history->total[i];
    return 1;
}

static void history_average(const sysinfo_cpu_history * history, unsigned ago, int * out) {
    unsigned long long old_b, old_t;
    if (!history_sample_ago(history, ago, &old_b, &old_t)) { *out = -1; return; }
    unsigned current = (history->pos + SYSINFO_CPU_HISTORY - 1) % SYSINFO_CPU_HISTORY;
    *out = sysinfo_cpu_pct(old_b, old_t, history->busy[current], history->total[current]);
}

void sysinfo_cpu_history_reset(sysinfo_cpu_history * history) {
    if (history) history->pos = history->count = 0;
}

void sysinfo_cpu_history_add(sysinfo_cpu_history * history, unsigned long long busy, unsigned long long total,
                             int * cpu_1s, int * cpu_5s, int * cpu_1m) {
    if (!history || !cpu_1s || !cpu_5s || !cpu_1m) return;
    unsigned long long old_b, old_t;
    if (history_sample_ago(history, 0, &old_b, &old_t) && (busy < old_b || total <= old_t)) {
        history->pos = history->count = 0;
    }
    history->busy[history->pos] = busy;
    history->total[history->pos] = total;
    history->pos = (history->pos + 1) % SYSINFO_CPU_HISTORY;
    if (history->count < SYSINFO_CPU_HISTORY) history->count++;
    history_average(history, 1, cpu_1s);
    history_average(history, 5, cpu_5s);
    history_average(history, 60, cpu_1m);
}

static long meminfo_kb(const char * text, const char * key) {
    size_t kl = strlen(key);
    for (const char * p = text; p && *p; ) {
        if (!strncmp(p, key, kl) && p[kl] == ':') return atol(p + kl + 1);
        p = strchr(p, '\n');
        if (p) p++;
    }
    return -1;
}

int sysinfo_parse_meminfo(const char * text, long * used_kb, long * total_kb, long * free_kb, long * cached_kb) {
    long total = meminfo_kb(text, "MemTotal");
    long fr = meminfo_kb(text, "MemFree"), ca = meminfo_kb(text, "Cached");
    if (total <= 0 || fr < 0 || ca < 0) return 0;
    long avail = meminfo_kb(text, "MemAvailable");
    if (avail < 0) {
        long bu = meminfo_kb(text, "Buffers");
        avail = fr + (bu > 0 ? bu : 0) + ca;
    }
    if (avail > total) avail = total;
    *total_kb = total;
    *used_kb = total - avail;
    *free_kb = fr;
    *cached_kb = ca;
    return 1;
}

static int load_digit(char c) { return c >= '0' && c <= '9'; }

static int parse_load_value(const char ** text, int * out) {
    const char * p = *text;
    while (*p == ' ' || *p == '\t') p++;
    if (!load_digit(*p)) return 0;
    long whole = 0;
    while (load_digit(*p)) {
        if (whole > 1000000) return 0;
        whole = whole * 10 + (*p - '0');
        p++;
    }
    int fraction = 0;
    if (*p == '.') {
        p++;
        if (!load_digit(*p)) return 0;
        fraction = (*p - '0') * 10;
        p++;
        if (load_digit(*p)) {
            fraction += *p - '0';
            p++;
        }
        while (load_digit(*p)) p++;
    }
    *out = (int)(whole * 100 + fraction);
    *text = p;
    return 1;
}

int sysinfo_parse_loadavg(const char * text, int * load_1m, int * load_5m, int * load_15m) {
    if (!text || !load_1m || !load_5m || !load_15m) return 0;
    const char * p = text;
    return parse_load_value(&p, load_1m) && parse_load_value(&p, load_5m) && parse_load_value(&p, load_15m);
}

static void fmt_pct(char * out, size_t n, int value) {
    if (value < 0) snprintf(out, n, "-");
    else snprintf(out, n, "%d%%", value);
}

static void fmt_load(char * out, size_t n, int value) {
    if (value < 0) snprintf(out, n, "-");
    else snprintf(out, n, "%d.%02d", value / 100, value % 100);
}

static void fmt_mb(char * out, size_t n, long kb) {
    if (kb < 0) snprintf(out, n, "-");
    else snprintf(out, n, "%ld MB", (kb + 512) / 1024);
}

static void append_part(char * out, size_t n, const char * part, const char * separator) {
    if (!n) return;
    size_t used = strlen(out);
    if (used >= n) return;
    snprintf(out + used, n - used, "%s%s", used ? separator : "", part);
}

void sysinfo_strip(char * out, size_t n, int cpu_on, int mem_on, int fps_on, int dutch, const sysinfo_dev_data * data) {
    char top[160] = "", cpu[192] = "";
    if (!n) return;
    out[0] = 0;
    if (!data) return;
    if (mem_on) {
        char part[128];
        if (data->mem_total_kb > 0 && data->mem_used_kb >= 0 && data->mem_free_kb >= 0 && data->mem_cached_kb >= 0) {
            char used_text[24], free_text[24], cache_text[24];
            fmt_mb(used_text, sizeof used_text, data->mem_used_kb);
            fmt_mb(free_text, sizeof free_text, data->mem_free_kb);
            fmt_mb(cache_text, sizeof cache_text, data->mem_cached_kb);
            snprintf(part, sizeof part, dutch ? "RAM: %s gebruikt, %s vrij, %s cache" : "RAM: %s used, %s free, %s cache",
                     used_text, free_text, cache_text);
        } else snprintf(part, sizeof part, "RAM: -");
        append_part(top, sizeof top, part, ", ");
    }
    if (fps_on) {
        char part[32];
        if (data->fps >= 0) snprintf(part, sizeof part, "FPS: %d", data->fps);
        else snprintf(part, sizeof part, "FPS: -");
        append_part(top, sizeof top, part, ", ");
    }
    if (cpu_on) {
        char p1[16], p5[16], pm[16], l1[24], l5[24], l15[24];
        fmt_pct(p1, sizeof p1, data->cpu_1s);
        fmt_pct(p5, sizeof p5, data->cpu_5s);
        fmt_pct(pm, sizeof pm, data->cpu_1m);
        fmt_load(l1, sizeof l1, data->load_1m);
        fmt_load(l5, sizeof l5, data->load_5m);
        fmt_load(l15, sizeof l15, data->load_15m);
        snprintf(cpu, sizeof cpu, dutch ? "CPU: 1s %s, 5s %s, 1m %s, belasting: 1m %s, 5m %s, 15m %s"
                                        : "CPU: 1s %s, 5s %s, 1m %s, load: 1m %s, 5m %s, 15m %s",
                 p1, p5, pm, l1, l5, l15);
    }
    if (top[0]) append_part(out, n, top, "\n");
    if (cpu_on) append_part(out, n, cpu, "\n");
}

void sysinfo_fmt_duration(long secs, int dutch, char * out, size_t n) {
    if (secs < 0) secs = 0;
    long d = secs / 86400, h = (secs % 86400) / 3600, m = (secs % 3600) / 60;
    const char * hu = dutch ? "u" : "h";
    if (d > 0) snprintf(out, n, "%ld d %ld %s", d, h, hu);
    else if (h > 0) snprintf(out, n, "%ld %s %ld min", h, hu, m);
    else snprintf(out, n, "%ld min", m);
}

void sysinfo_fmt_size(unsigned long long bytes, int dutch, char * out, size_t n) {
    if (bytes >= 1000ULL * 1000 * 1000) {
        unsigned long long t = (bytes + 50ULL * 1000 * 1000) / (100ULL * 1000 * 1000);   /* tenths of a GB */
        snprintf(out, n, dutch ? "%llu,%llu GB" : "%llu.%llu GB", t / 10, t % 10);
    } else snprintf(out, n, "%llu MB", (bytes + 500000ULL) / 1000000ULL);
}

long sysinfo_parse_uptime(const char * text) {
    if (!text) return -1;
    char * e;
    double v = strtod(text, &e);
    return e == text ? -1 : (long)v;
}

int sysinfo_free_pct(unsigned long long free_b, unsigned long long total_b) {
    if (!total_b) return -1;
    if (free_b > total_b) free_b = total_b;
    return (int)((free_b * 100 + total_b / 2) / total_b);
}
