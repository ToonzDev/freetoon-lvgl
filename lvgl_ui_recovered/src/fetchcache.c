/* RAM cache of the last good fetch. See fetchcache.h. */
#include "fetchcache.h"
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef SIM
#define FC_DIR "/tmp"
#else
#define FC_DIR "/var/volatile/tmp"
#endif

static int fc_path(char * out, size_t sz, const char * name, const char * suffix) {
    int n = snprintf(out, sz, FC_DIR "/ftcache_%s%s", name, suffix);
    return (n > 0 && (size_t)n < sz) ? 0 : -1;
}

int fc_save(const char * name, const void * data, size_t len) {
    char p[96], t[104];
    if (!name || !data || !len || fc_path(p, sizeof p, name, "") || fc_path(t, sizeof t, name, ".tmp"))
        return -1;
    FILE * f = fopen(t, "wb");
    if (!f) return -1;
    size_t w = fwrite(data, 1, len, f);
    int bad = (w != len) || fclose(f) != 0;
    if (bad || rename(t, p) != 0) { unlink(t); return -1; }
    return 0;
}

long fc_load(const char * name, void * out, size_t max, long max_age_s, time_t * mtime) {
    char p[96];
    struct stat st;
    if (!name || !out || max < 2 || fc_path(p, sizeof p, name, "")) return -1;
    if (stat(p, &st) != 0 || st.st_size <= 0 || (size_t)st.st_size >= max) return -1;
    long age = (long)time(NULL) - (long)st.st_mtime;
    if (age < 0 || age > max_age_s) return -1;        /* the clock went back, or too old */
    FILE * f = fopen(p, "rb");
    if (!f) return -1;
    size_t n = fread(out, 1, (size_t)st.st_size, f);
    fclose(f);
    if (n != (size_t)st.st_size) return -1;
    ((char *)out)[n] = 0;
    if (mtime) *mtime = st.st_mtime;
    return (long)n;
}
