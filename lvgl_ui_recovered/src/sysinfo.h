#ifndef SYSINFO_H
#define SYSINFO_H
/* sysinfo: what the Info screen and the developer strip show, without any LVGL, so a host test can check it
 * (tests/sysinfo_test.c, `make test-sysinfo`). The readers take their text from the caller (the /proc files). */
#include <stddef.h>

/* The processor load in percent between two readings of /proc/stat (user+nice+system over all); -1 when nothing passed. */
int sysinfo_cpu_pct(unsigned long long busy0, unsigned long long total0, unsigned long long busy1, unsigned long long total1);
/* The first line of /proc/stat ("cpu  user nice system idle iowait irq softirq ...") as busy and total jiffies; 1 when read. */
int sysinfo_parse_stat(const char * text, unsigned long long * busy, unsigned long long * total);

#define SYSINFO_CPU_HISTORY 61
typedef struct {
    unsigned long long busy[SYSINFO_CPU_HISTORY], total[SYSINFO_CPU_HISTORY];
    unsigned pos, count;
} sysinfo_cpu_history;

/* Absolute /proc/stat samples for rolling 1s, 5s and 60s CPU percentages. */
void sysinfo_cpu_history_reset(sysinfo_cpu_history * history);
void sysinfo_cpu_history_add(sysinfo_cpu_history * history, unsigned long long busy, unsigned long long total,
                             int * cpu_1s, int * cpu_5s, int * cpu_1m);

/* Memory in use, total, free and cache in kB from /proc/meminfo. Used is total minus MemAvailable, or, on older kernels,
 * total minus free, buffers and cache. 1 when all required values were read. */
int sysinfo_parse_meminfo(const char * text, long * used_kb, long * total_kb, long * free_kb, long * cached_kb);

/* The first three values of /proc/loadavg as hundredths: 0.14 becomes 14. Negative values in the strip mean unknown. */
int sysinfo_parse_loadavg(const char * text, int * load_1m, int * load_5m, int * load_15m);

typedef struct {
    int cpu_1s, cpu_5s, cpu_1m;
    int load_1m, load_5m, load_15m;       /* hundredths */
    long mem_used_kb, mem_total_kb, mem_free_kb, mem_cached_kb;
    int fps;
} sysinfo_dev_data;

/* The developer strip: RAM/FPS on the first line and CPU/load on the second when all are enabled.
 * A part that is off is left out; unknown values are shown as "-". dutch: the words in Dutch, else in English. */
void sysinfo_strip(char * out, size_t n, int cpu_on, int mem_on, int fps_on, int dutch, const sysinfo_dev_data * data);

/* "3 d 4 u" (nl) / "3 d 4 h" (en); under a day "4 u 12 min"; under an hour "12 min". */
void sysinfo_fmt_duration(long secs, int dutch, char * out, size_t n);
/* "1,1 GB" (nl) / "1.1 GB" (en); below 1 GB in MB ("640 MB"). */
void sysinfo_fmt_size(unsigned long long bytes, int dutch, char * out, size_t n);
/* Seconds since boot from the text of /proc/uptime; -1 when not read. */
long sysinfo_parse_uptime(const char * text);
/* The size of the free space in percent (0-100), rounded; -1 when total is 0. */
int  sysinfo_free_pct(unsigned long long free_b, unsigned long long total_b);
#endif
