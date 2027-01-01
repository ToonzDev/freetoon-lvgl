/* RAM cache of the last good fetch. See fetchcache.h. */
#include "fetchcache.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* RAM only: /var/volatile is tmpfs on the Toon, so the cache never wears the
 * flash and is gone after a reboot. The Toons have no usable /tmp. */
#ifdef SIM
#define FC_DIR "/tmp"
#else
#define FC_DIR "/var/volatile/tmp"
#endif

static int fc_path(char * out, size_t sz, const char * name, const char * suffix) {
    int n = snprintf(out, sz, FC_DIR "/ftcache_%s%s", name, suffix);
    return (n > 0 && (size_t)n < sz) ? 0 : -1;
}

static unsigned fc_sum(const unsigned char * d, size_t n) {   /* FNV-1a */
    unsigned h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ d[i]) * 16777619u;
    return h;
}

int fc_save(const char * name, const char * key, const void * data, size_t len) {
    char p[96], t[104];
    if (!name || !key || !data || !len || strchr(key, '\n') ||
        fc_path(p, sizeof p, name, "") || fc_path(t, sizeof t, name, ".tmp"))
        return -1;
    /* Write to .tmp and rename, so a reader never sees half a file. The first
     * line is "FTC2 <len> <fnv1a> <key>", then the raw data. */
    FILE * f = fopen(t, "wb");
    if (!f) return -1;
    int bad = fprintf(f, "FTC2 %lu %08x %s\n", (unsigned long)len, fc_sum(data, len), key) < 0;
    bad = bad || fwrite(data, 1, len, f) != len;
    bad = (fclose(f) != 0) || bad;
    if (bad || rename(t, p) != 0) { unlink(t); return -1; }
    return 0;
}

long fc_load(const char * name, const char * key, void * out, size_t max, long max_age_s, time_t * mtime) {
    char p[96];
    struct stat st;
    if (!name || !key || !out || max < 2 || fc_path(p, sizeof p, name, "")) return -1;
    if (stat(p, &st) != 0 || st.st_size <= 0) return -1;
    long age = (long)time(NULL) - (long)st.st_mtime;
    /* the clock went back, or too old; 1 s: a new kernel (6.13) gives a file a finer time than time() */
    if (age == -1) age = 0;
    if (age < 0 || age > max_age_s) return -1;
    FILE * f = fopen(p, "rb");
    if (!f) return -1;
    char line[512];
    unsigned long len = 0;
    unsigned sum = 0;
    int used = 0, ok = 0;
    if (fgets(line, sizeof line, f) && sscanf(line, "FTC2 %lu %x%n", &len, &sum, &used) == 2 && used > 0) {
        size_t kl = strlen(line);
        if (kl > 0 && line[kl - 1] == '\n') line[--kl] = 0;
        /* exactly one space, then the key as saved (a key may start with a space, or be empty) */
        /* len < max: one byte is left for the NUL added below */
        ok = (size_t)used < kl && line[used] == ' ' && strcmp(line + used + 1, key) == 0 && len > 0 && len < max;
    }
    long r = -1;
    if (ok && fread(out, 1, len, f) == len && fgetc(f) == EOF && fc_sum(out, len) == sum) {
        ((char *)out)[len] = 0;
        if (mtime) *mtime = st.st_mtime;
        r = (long)len;
    }
    fclose(f);
    return r;
}
