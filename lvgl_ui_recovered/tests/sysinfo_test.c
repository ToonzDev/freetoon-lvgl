/* Host test for sysinfo.c: what the Info screen and the developer strip show.
 *   make test-sysinfo   (in src/) */
#include "../src/sysinfo.h"
#include <stdio.h>
#include <string.h>

static int fails = 0, checks = 0;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    /* processor load */
    CHECK(sysinfo_cpu_pct(100, 1000, 350, 2000) == 25, "25 percent busy");
    CHECK(sysinfo_cpu_pct(100, 1000, 100, 1000) == -1, "no time passed: not known");
    CHECK(sysinfo_cpu_pct(100, 1000, 50, 2000) == -1, "counters went back: not known");
    CHECK(sysinfo_cpu_pct(0, 0, 3000, 2000) == 100, "busy cannot be more than the total");
    unsigned long long b, t;
    CHECK(sysinfo_parse_stat("cpu  100 20 30 800 40 5 5 0 0 0\ncpu0 1 2 3\n", &b, &t) == 1, "stat line read");
    CHECK(b == 160 && t == 1000, "busy 160 of 1000 jiffies (got %llu of %llu)", b, t);
    CHECK(sysinfo_parse_stat("intr 1 2 3", &b, &t) == 0, "not a cpu line");
    CHECK(sysinfo_parse_stat("cpu  1 2", &b, &t) == 0, "too short");

    /* rolling CPU history: constant 25% busy over each interval */
    sysinfo_cpu_history history;
    sysinfo_cpu_history_reset(&history);
    int c1 = -1, c5 = -1, c60 = -1;
    unsigned long long hb = 0, ht = 0;
    for (int i = 0; i < 5; i++) {
        if (i) { hb += 25; ht += 100; }
        sysinfo_cpu_history_add(&history, hb, ht, &c1, &c5, &c60);
    }
    CHECK(c1 == 25 && c5 == -1 && c60 == -1, "1s average before the 5s window");
    hb += 25; ht += 100;
    sysinfo_cpu_history_add(&history, hb, ht, &c1, &c5, &c60);
    CHECK(c1 == 25 && c5 == 25 && c60 == -1, "5s average after six samples");
    for (int i = 6; i <= 60; i++) {
        hb += 25; ht += 100;
        sysinfo_cpu_history_add(&history, hb, ht, &c1, &c5, &c60);
    }
    CHECK(c1 == 25 && c5 == 25 && c60 == 25, "1m average after 61 samples");
    hb += 25; ht += 100;
    sysinfo_cpu_history_add(&history, hb, ht, &c1, &c5, &c60);
    CHECK(c1 == 25 && c5 == 25 && c60 == 25, "rolling averages after ring wrap");
    sysinfo_cpu_history_reset(&history);
    hb = 1000; ht = 1000;
    sysinfo_cpu_history_add(&history, hb, ht, &c1, &c5, &c60);
    hb = 900; ht = 1100;
    sysinfo_cpu_history_add(&history, hb, ht, &c1, &c5, &c60);
    CHECK(c1 == -1 && c5 == -1 && c60 == -1, "backwards counters reset the history");

    /* memory */
    long used, total, free_kb, cached_kb;
    const char * m1 = "MemTotal:  120000 kB\nMemFree:  20000 kB\nMemAvailable:  50000 kB\nBuffers: 1 kB\nCached:  10000 kB\n";
    CHECK(sysinfo_parse_meminfo(m1, &used, &total, &free_kb, &cached_kb) == 1 && total == 120000 && used == 70000 && free_kb == 20000 && cached_kb == 10000,
          "uses MemAvailable and reads free/cache (%ld/%ld)", used, total);
    const char * m2 = "MemTotal:  120000 kB\nMemFree:  20000 kB\nBuffers:  5000 kB\nCached:  15000 kB\n";
    CHECK(sysinfo_parse_meminfo(m2, &used, &total, &free_kb, &cached_kb) == 1 && used == 80000 && free_kb == 20000 && cached_kb == 15000,
          "old kernel: total minus free, buffers, cache (%ld)", used);
    CHECK(sysinfo_parse_meminfo("nothing", &used, &total, &free_kb, &cached_kb) == 0, "no MemTotal: not read");
    const char * m4 = "MemTotal: 100 kB\nMemFree: 10 kB\nMemAvailable: 500 kB\nCached: 20 kB\n";
    CHECK(sysinfo_parse_meminfo(m4, &used, &total, &free_kb, &cached_kb) == 1 && used == 0 && free_kb == 10 && cached_kb == 20,
          "available above total: nothing in use");

    /* load average, kept as hundredths so no floating point is needed */
    int l1, l5, l15;
    CHECK(sysinfo_parse_loadavg("0.14 0.50 0.20 4/162 3193\n", &l1, &l5, &l15) == 1 && l1 == 14 && l5 == 50 && l15 == 20,
          "load average in hundredths");
    CHECK(sysinfo_parse_loadavg("1 2.5 10.00 1/2 3\n", &l1, &l5, &l15) == 1 && l1 == 100 && l5 == 250 && l15 == 1000,
          "load average without or with one decimal");
    CHECK(sysinfo_parse_loadavg("nothing", &l1, &l5, &l15) == 0, "invalid load average: not read");

    /* the strip */
    char s[256];
    sysinfo_dev_data d = {
        .cpu_1s = 23, .cpu_5s = 18, .cpu_1m = 20,
        .load_1m = 14, .load_5m = 50, .load_15m = 20,
        .mem_used_kb = 35 * 1024, .mem_total_kb = 120832, .mem_free_kb = 23 * 1024, .mem_cached_kb = 66 * 1024,
        .fps = 2
    };
    sysinfo_strip(s, sizeof s, 1, 1, 1, 1, &d);
    CHECK(!strcmp(s, "RAM: 35 MB gebruikt, 23 MB vrij, 66 MB cache, FPS: 2\n"
                     "CPU: 1s 23%, 5s 18%, 1m 20%, belasting: 1m 0.14, 5m 0.50, 15m 0.20"),
          "all three, RAM/FPS above CPU: '%s'", s);
    sysinfo_strip(s, sizeof s, 1, 1, 0, 0, &d);
    CHECK(!strcmp(s, "RAM: 35 MB used, 23 MB free, 66 MB cache\n"
                     "CPU: 1s 23%, 5s 18%, 1m 20%, load: 1m 0.14, 5m 0.50, 15m 0.20"), "English: '%s'", s);
    sysinfo_strip(s, sizeof s, 0, 1, 0, 1, &d);
    CHECK(!strcmp(s, "RAM: 35 MB gebruikt, 23 MB vrij, 66 MB cache"), "memory only: '%s'", s);
    d.cpu_1s = 5; d.cpu_5s = d.cpu_1m = -1;
    d.load_1m = d.load_5m = d.load_15m = -1;
    d.fps = 0;
    sysinfo_strip(s, sizeof s, 1, 0, 1, 1, &d);
    CHECK(!strcmp(s, "FPS: 0\nCPU: 1s 5%, 5s -, 1m -, belasting: 1m -, 5m -, 15m -"),
          "cpu and fps, a still screen counts 0: '%s'", s);
    d.mem_total_kb = 0; d.fps = -1;
    d.cpu_1s = d.cpu_5s = d.cpu_1m = -1;
    sysinfo_strip(s, sizeof s, 1, 1, 1, 1, &d);
    CHECK(!strcmp(s, "RAM: -, FPS: -\nCPU: 1s -, 5s -, 1m -, belasting: 1m -, 5m -, 15m -"),
          "not known yet: '%s'", s);
    sysinfo_strip(s, sizeof s, 0, 0, 0, 1, &d);
    CHECK(s[0] == 0, "all off: empty");

    /* duration, size, uptime, free */
    sysinfo_fmt_duration(3 * 86400 + 4 * 3600 + 120, 1, s, sizeof s);
    CHECK(!strcmp(s, "3 d 4 u"), "days: '%s'", s);
    sysinfo_fmt_duration(3 * 86400 + 4 * 3600, 0, s, sizeof s);
    CHECK(!strcmp(s, "3 d 4 h"), "days, English: '%s'", s);
    sysinfo_fmt_duration(4 * 3600 + 12 * 60, 1, s, sizeof s);
    CHECK(!strcmp(s, "4 u 12 min"), "hours: '%s'", s);
    sysinfo_fmt_duration(12 * 60 + 5, 1, s, sizeof s);
    CHECK(!strcmp(s, "12 min"), "minutes: '%s'", s);
    sysinfo_fmt_duration(-5, 1, s, sizeof s);
    CHECK(!strcmp(s, "0 min"), "negative: '%s'", s);
    sysinfo_fmt_size(1100000000ULL, 1, s, sizeof s);
    CHECK(!strcmp(s, "1,1 GB"), "size nl: '%s'", s);
    sysinfo_fmt_size(2000000000ULL, 0, s, sizeof s);
    CHECK(!strcmp(s, "2.0 GB"), "size en: '%s'", s);
    sysinfo_fmt_size(640000000ULL, 1, s, sizeof s);
    CHECK(!strcmp(s, "640 MB"), "size in MB: '%s'", s);
    CHECK(sysinfo_parse_uptime("123456.78 99999.00") == 123456, "uptime");
    CHECK(sysinfo_parse_uptime("x") == -1, "uptime not read");
    CHECK(sysinfo_free_pct(1100, 2000) == 55, "55 percent free");
    CHECK(sysinfo_free_pct(5, 0) == -1, "no total");
    CHECK(sysinfo_free_pct(3000, 2000) == 100, "free cannot be more than the total");

    printf("sysinfo_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
