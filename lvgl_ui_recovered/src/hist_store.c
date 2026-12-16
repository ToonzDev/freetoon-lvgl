/*
 * hist_store: FreeToon's own history store; see hist_store.h and
 * docs/ENECO-INVENTORY.md section 7.
 *
 * File layout (native byte order; the file never leaves its Toon):
 *   header, HDR_SIZE bytes:
 *     u32 magic "FTH1", u32 version, i32 scale, i32 narch,
 *     narch x { char name[16]; i32 bin_len; i32 nbins; i32 cons; i32 pad;
 *               i64 head;  newest bin written to the file (bin number =
 *                          end time / bin_len), -1 = none
 *               u32 data_off; u32 pad2; }
 *   per archive nbins x i32 at data_off: the value of bin b sits in slot
 *   b % nbins; HS_EMPTY = no data.
 * A bin number older than head - nbins + 1 has dropped out of the ring.
 */
#include "hist_store.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>

#define HS_MAGIC   0x31485446u    /* "FTH1" */
#define HS_VERSION 1u
#define HDR_SIZE   512
#define HS_EMPTY   INT32_MIN

typedef struct {
    char     name[16];
    int32_t  bin_len, nbins, cons, pad;
    int64_t  head;
    uint32_t data_off, pad2;
} disk_arch_t;                     /* 48 bytes */

typedef struct {
    uint32_t    magic, version;
    int32_t     scale, narch;
    disk_arch_t a[HS_MAX_ARCH];
} disk_hdr_t;

typedef struct { int64_t b; int32_t v; uint32_t seq; } pend_t;   /* seq: later wins */

typedef struct {
    int64_t open_b;               /* bin being filled, -1 = none */
    int64_t sum;                  /* HS_AVG: sum of the open bin's samples */
    int32_t n, last;              /* sample count, last sample */
    pend_t * pend;                /* closed / put bins not yet in the file */
    int      npend, cappend;
    uint32_t seq;
} ram_arch_t;

struct hs {
    int fd;
    char path[256];
    disk_hdr_t h;
    ram_arch_t r[HS_MAX_ARCH];
    double mul;                   /* 10^scale */
    pthread_mutex_t mtx;
};

/* compile-time check: the header struct must fit in HDR_SIZE */
typedef char hdr_fits[(sizeof(disk_hdr_t) <= HDR_SIZE) ? 1 : -1];

static int64_t bin_of(long ts, int bin_len) {          /* ceil(ts / bin_len) */
    int64_t t = ts;
    return t >= 0 ? (t + bin_len - 1) / bin_len : -((-t) / bin_len);
}

static int find_arch(const hs_t * s, const char * res) {
    for (int i = 0; i < s->h.narch; i++)
        if (!strncmp(s->h.a[i].name, res, sizeof s->h.a[i].name)) return i;
    return -1;
}

/* Write counters for all stores (backlog #121 step B4: what the store costs
 * the flash). Only grow; hs_stats reads them. */
static volatile unsigned long long g_wr_bytes, g_wr_calls, g_syncs;

static int write_all(int fd, const void * buf, size_t n, off_t off) {
    const char * p = buf;
    while (n) {
        ssize_t w = pwrite(fd, p, n, off);
        if (w < 0) { if (errno == EINTR) continue; return -1; }
        __sync_fetch_and_add(&g_wr_bytes, (unsigned long long)w);
        __sync_fetch_and_add(&g_wr_calls, 1ULL);
        p += w; n -= (size_t)w; off += w;
    }
    return 0;
}

void hs_stats(unsigned long long * bytes, unsigned long long * writes, unsigned long long * syncs) {
    if (bytes)  *bytes  = g_wr_bytes;
    if (writes) *writes = g_wr_calls;
    if (syncs)  *syncs  = g_syncs;
}

static int read_all(int fd, void * buf, size_t n, off_t off) {
    char * p = buf;
    while (n) {
        ssize_t r = pread(fd, p, n, off);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        if (r == 0) return -1;
        p += r; n -= (size_t)r; off += r;
    }
    return 0;
}

/* ---- creating / opening ---------------------------------------------- */

static int create_file(const char * path, int scale, const hs_arch_def_t * defs, int n) {
    disk_hdr_t h;
    memset(&h, 0, sizeof h);
    h.magic = HS_MAGIC; h.version = HS_VERSION; h.scale = scale; h.narch = n;
    uint32_t off = HDR_SIZE;
    for (int i = 0; i < n; i++) {
        snprintf(h.a[i].name, sizeof h.a[i].name, "%s", defs[i].name);
        h.a[i].bin_len = defs[i].bin_len;
        h.a[i].nbins = defs[i].nbins;
        h.a[i].cons = defs[i].cons;
        h.a[i].head = -1;
        h.a[i].data_off = off;
        off += (uint32_t)defs[i].nbins * 4u;
    }
    char tmp[300];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    char hdr[HDR_SIZE];
    memset(hdr, 0, sizeof hdr);
    memcpy(hdr, &h, sizeof h);
    int ok = write_all(fd, hdr, sizeof hdr, 0) == 0;
    int32_t empty[1024];
    for (int i = 0; i < 1024; i++) empty[i] = HS_EMPTY;
    for (off_t o = HDR_SIZE; ok && o < (off_t)off; ) {
        size_t chunk = (size_t)((off_t)off - o) < sizeof empty ? (size_t)((off_t)off - o) : sizeof empty;
        ok = write_all(fd, empty, chunk, o) == 0;
        o += (off_t)chunk;
    }
    if (ok) ok = fsync(fd) == 0;
    close(fd);
    if (!ok || rename(tmp, path) != 0) { unlink(tmp); return -1; }
    return 0;
}

static int layout_matches(const disk_hdr_t * h, int scale, const hs_arch_def_t * defs, int n) {
    if (h->magic != HS_MAGIC || h->version != HS_VERSION || h->scale != scale || h->narch != n) return 0;
    for (int i = 0; i < n; i++) {
        if (strncmp(h->a[i].name, defs[i].name, sizeof h->a[i].name) ||
            h->a[i].bin_len != defs[i].bin_len || h->a[i].nbins != defs[i].nbins ||
            h->a[i].cons != defs[i].cons) return 0;
    }
    return 1;
}

hs_t * hs_open(const char * path, int scale, const hs_arch_def_t * defs, int n) {
    if (!path || !defs || n < 1 || n > HS_MAX_ARCH) return NULL;
    for (int i = 0; i < n; i++)
        if (!defs[i].name || strlen(defs[i].name) >= 16 || defs[i].bin_len <= 0 || defs[i].nbins <= 0) return NULL;
    hs_t * s = calloc(1, sizeof *s);
    if (!s) return NULL;
    snprintf(s->path, sizeof s->path, "%s", path);
    for (int attempt = 0; attempt < 2; attempt++) {
        s->fd = open(path, O_RDWR);
        if (s->fd < 0) {
            if (create_file(path, scale, defs, n) != 0) { free(s); return NULL; }
            continue;
        }
        if (read_all(s->fd, &s->h, sizeof s->h, 0) == 0 && layout_matches(&s->h, scale, defs, n)) break;
        /* another layout (or damaged): keep it aside, start a new file */
        close(s->fd);
        s->fd = -1;
        char old[300];
        snprintf(old, sizeof old, "%s.old", path);
        fprintf(stderr, "[hist] %s: other layout, moved to %s\n", path, old);
        if (rename(path, old) != 0 || create_file(path, scale, defs, n) != 0) { free(s); return NULL; }
    }
    if (s->fd < 0) { free(s); return NULL; }
    s->mul = 1.0;
    for (int i = 0; i < scale; i++) s->mul *= 10.0;
    for (int i = 0; i < n; i++) s->r[i].open_b = -1;
    pthread_mutex_init(&s->mtx, NULL);
    return s;
}

/* ---- adding --------------------------------------------------------- */

static int add_pending(ram_arch_t * r, int64_t b, int32_t v) {
    /* the same bin as the previous one: replace it. Other repeats are
     * settled in hs_flush (the latest seq wins), so an import of tens of
     * thousands of bins stays linear. */
    if (r->npend && r->pend[r->npend - 1].b == b) { r->pend[r->npend - 1].v = v; return 0; }
    if (r->npend == r->cappend) {
        int nc = r->cappend ? r->cappend * 2 : 16;
        pend_t * np = realloc(r->pend, sizeof *np * (size_t)nc);
        if (!np) return -1;
        r->pend = np; r->cappend = nc;
    }
    r->pend[r->npend++] = (pend_t){ b, v, r->seq++ };
    return 0;
}

static int32_t open_value(const ram_arch_t * r, int cons) {
    if (r->n <= 0) return HS_EMPTY;
    if (cons == HS_LAST) return r->last;
    int64_t q = r->sum >= 0 ? (r->sum + r->n / 2) / r->n : -((-r->sum + r->n / 2) / r->n);
    return (int32_t)q;
}

/* A value as stored: an integer of value x 10^scale. The range check keeps
 * INT32_MIN (HS_EMPTY) free for "no data". */
static int to_raw(const hs_t * s, double v, int32_t * out) {
    if (isnan(v)) return -1;
    double x = v * s->mul;
    if (x >= 2147483647.0 || x <= -2147483647.0) return -1;
    *out = (int32_t)llround(x);
    return 0;
}

int hs_add(hs_t * s, long ts, double v) {
    int32_t raw;
    if (!s || to_raw(s, v, &raw) != 0) return -1;
    pthread_mutex_lock(&s->mtx);
    for (int i = 0; i < s->h.narch; i++) {
        disk_arch_t * a = &s->h.a[i];
        ram_arch_t * r = &s->r[i];
        int64_t b = bin_of(ts, a->bin_len);
        if (r->open_b >= 0 && b < r->open_b) continue;          /* late sample */
        if (r->open_b >= 0 && b > r->open_b && r->n > 0)
            add_pending(r, r->open_b, open_value(r, a->cons));  /* the open bin closes */
        if (b != r->open_b) { r->open_b = b; r->sum = 0; r->n = 0; }
        r->sum += raw; r->n++; r->last = raw;
    }
    pthread_mutex_unlock(&s->mtx);
    return 0;
}

int hs_put(hs_t * s, const char * res, long ts, double v) {
    int32_t raw;
    if (!s || !res || to_raw(s, v, &raw) != 0) return -1;
    pthread_mutex_lock(&s->mtx);
    int i = find_arch(s, res), rc = -1;
    if (i >= 0) {
        ram_arch_t * r = &s->r[i];
        int64_t b = bin_of(ts, s->h.a[i].bin_len);
        if (b == r->open_b) { r->sum = raw; r->n = 1; r->last = raw; rc = 0; }
        else rc = add_pending(r, b, raw);
    }
    pthread_mutex_unlock(&s->mtx);
    return rc;
}

/* ---- flushing ------------------------------------------------------- */

/* Set `count` slots from bin b0 on to value v (wraps around the ring). */
static int fill_slots(hs_t * s, int i, int64_t b0, int64_t count, int32_t v) {
    disk_arch_t * a = &s->h.a[i];
    if (count > a->nbins) { b0 += count - a->nbins; count = a->nbins; }
    int32_t buf[512];
    for (int k = 0; k < 512; k++) buf[k] = v;
    while (count > 0) {
        int64_t slot = b0 % a->nbins;
        int64_t run = a->nbins - slot;
        if (run > count) run = count;
        if (run > 512) run = 512;
        if (write_all(s->fd, buf, (size_t)run * 4, (off_t)a->data_off + (off_t)slot * 4) != 0) return -1;
        b0 += run; count -= run;
    }
    return 0;
}

/* Write `count` values from bin b0 on (wraps around the ring); of more than
 * the ring holds only the newest count. */
static int write_slots(hs_t * s, int i, int64_t b0, const int32_t * v, int64_t count) {
    disk_arch_t * a = &s->h.a[i];
    if (count > a->nbins) { v += count - a->nbins; b0 += count - a->nbins; count = a->nbins; }
    while (count > 0) {
        int64_t slot = b0 % a->nbins;
        int64_t run = a->nbins - slot;
        if (run > count) run = count;
        if (write_all(s->fd, v, (size_t)run * 4, (off_t)a->data_off + (off_t)slot * 4) != 0) return -1;
        b0 += run; v += run; count -= run;
    }
    return 0;
}

static int cmp_pend(const void * x, const void * y) {
    const pend_t * p = x, * q = y;
    if (p->b != q->b) return p->b < q->b ? -1 : 1;
    return p->seq < q->seq ? -1 : p->seq > q->seq;
}

int hs_flush(hs_t * s) {
    if (!s) return -1;
    int rc = 0, changed = 0;
    pthread_mutex_lock(&s->mtx);
    for (int i = 0; i < s->h.narch; i++) {
        disk_arch_t * a = &s->h.a[i];
        ram_arch_t * r = &s->r[i];
        if (!r->npend) continue;
        qsort(r->pend, (size_t)r->npend, sizeof *r->pend, cmp_pend);
        /* sorted by bin, then by age: the last entry of a bin wins. Bins
         * that follow each other go out in one write (an import or a
         * catch-up after a restart is one write per run, not per bin). */
        int k = 0;
        while (k < r->npend && rc == 0) {
            int64_t b = r->pend[k].b;
            while (k + 1 < r->npend && r->pend[k + 1].b == b) k++;
            if (a->head >= 0 && b <= a->head - a->nbins) { k++; continue; }   /* dropped out of the ring */
            if (a->head >= 0 && b > a->head + 1)                     /* empty the skipped bins */
                rc = fill_slots(s, i, a->head + 1, b - a->head - 1, HS_EMPTY);
            int32_t run[512];
            int n = 0;
            run[n++] = r->pend[k].v;
            k++;
            while (k < r->npend && n < (int)(sizeof run / sizeof run[0])) {
                int64_t nb = r->pend[k].b;
                if (nb != b + n) break;
                while (k + 1 < r->npend && r->pend[k + 1].b == nb) k++;
                run[n++] = r->pend[k].v;
                k++;
            }
            if (rc == 0) rc = write_slots(s, i, b, run, n);
            if (rc == 0 && b + n - 1 > a->head) a->head = b + n - 1;
            changed = 1;
        }
        if (rc == 0) { r->npend = 0; r->seq = 0; }
    }
    if (changed && rc == 0) rc = write_all(s->fd, &s->h, sizeof s->h, 0);
    pthread_mutex_unlock(&s->mtx);
    return rc;
}

/* ---- reading -------------------------------------------------------- */

/* The value of bin b (open bin, not yet written, or from the file). */
static int32_t bin_value(hs_t * s, int i, int64_t b, const int32_t * filebuf, int64_t buf_b0, int64_t buf_n) {
    const disk_arch_t * a = &s->h.a[i];
    const ram_arch_t * r = &s->r[i];
    if (b == r->open_b) return open_value(r, a->cons);
    int32_t pv = HS_EMPTY; uint32_t ps = 0; int found = 0;
    for (int k = 0; k < r->npend; k++)
        if (r->pend[k].b == b && (!found || r->pend[k].seq >= ps)) { pv = r->pend[k].v; ps = r->pend[k].seq; found = 1; }
    if (found) return pv;
    if (a->head < 0 || b > a->head || b <= a->head - a->nbins) return HS_EMPTY;
    if (b < buf_b0 || b >= buf_b0 + buf_n) return HS_EMPTY;
    return filebuf[b - buf_b0];
}

int hs_read(hs_t * s, const char * res, long from, long to, int max, hist_pt_t * out) {
    if (!s || !res || !out || max <= 0) return HIST_EERROR;
    pthread_mutex_lock(&s->mtx);
    int i = find_arch(s, res);
    if (i < 0) { pthread_mutex_unlock(&s->mtx); return HIST_ENOSERIES; }
    const disk_arch_t * a = &s->h.a[i];
    const ram_arch_t * r = &s->r[i];
    int64_t latest = a->head;
    if (r->open_b > latest) latest = r->open_b;
    for (int k = 0; k < r->npend; k++) if (r->pend[k].b > latest) latest = r->pend[k].b;
    if (latest < 0) { pthread_mutex_unlock(&s->mtx); return 0; }
    int64_t oldest = latest - a->nbins + 1;
    int64_t lo = oldest, hi = latest;
    int ranged = from > 0 && to >= from;
    if (ranged) {
        /* as hcb_rrd's getRrdData: the bins that start at or after `from`
         * (a bin is labelled by its end) up to the one holding `to` */
        lo = bin_of(from, a->bin_len) + 1;
        hi = bin_of(to, a->bin_len);
        if (lo < oldest) lo = oldest;
        if (hi > latest) hi = latest;
    }
    if (hi < lo) { pthread_mutex_unlock(&s->mtx); return 0; }
    int64_t count = hi - lo + 1;

    /* the file part of [lo, hi] in one go (two reads when it wraps) */
    int64_t f_lo = lo, f_hi = hi < a->head ? hi : a->head;
    if (f_lo < a->head - a->nbins + 1) f_lo = a->head - a->nbins + 1;
    int64_t buf_n = (a->head >= 0 && f_hi >= f_lo) ? f_hi - f_lo + 1 : 0;
    int32_t * buf = NULL;
    if (buf_n > 0) {
        buf = malloc((size_t)buf_n * 4);
        if (!buf) { pthread_mutex_unlock(&s->mtx); return HIST_EUNREACH; }
        for (int64_t done = 0; done < buf_n; ) {
            int64_t slot = (f_lo + done) % a->nbins;
            int64_t run = a->nbins - slot;
            if (run > buf_n - done) run = buf_n - done;
            if (read_all(s->fd, buf + done, (size_t)run * 4, (off_t)a->data_off + (off_t)slot * 4) != 0) {
                free(buf); pthread_mutex_unlock(&s->mtx); return HIST_EUNREACH;
            }
            done += run;
        }
    }

    /* thinning as hcb_rrd: every g-th bin (g = count / max, rounded down),
     * the last one at hi, at most max + 1 of them, of which the caller
     * (hist_parse) keeps the first max. A ranged read shows the open bin
     * as empty, as hcb_rrd does; a read of everything shows its value
     * (hist_last). */
    int64_t g = count / max;
    if (g < 1) g = 1;
    int64_t npts = (count - 1) / g + 1;
    if (npts > (int64_t)max + 1) npts = (int64_t)max + 1;
    int n = 0;
    for (int64_t b = hi - (npts - 1) * g; b <= hi && n < max; b += g) {
        int32_t v = (ranged && b == r->open_b) ? HS_EMPTY : bin_value(s, i, b, buf, f_lo, buf_n);
        out[n].ts = (long)(b * a->bin_len);
        out[n].v = v == HS_EMPTY ? NAN : (double)v / s->mul;
        n++;
    }
    free(buf);
    pthread_mutex_unlock(&s->mtx);
    return n;
}

void hs_close(hs_t * s) {
    if (!s) return;
    /* the open bins go into the file too, so a restart keeps them */
    pthread_mutex_lock(&s->mtx);
    for (int i = 0; i < s->h.narch; i++)
        if (s->r[i].open_b >= 0 && s->r[i].n > 0)
            add_pending(&s->r[i], s->r[i].open_b, open_value(&s->r[i], s->h.a[i].cons));
    pthread_mutex_unlock(&s->mtx);
    hs_flush(s);
    close(s->fd);
    for (int i = 0; i < s->h.narch; i++) free(s->r[i].pend);
    pthread_mutex_destroy(&s->mtx);
    free(s);
}

int hs_sync(hs_t * s) {
    if (!s || hs_flush(s) != 0) return -1;
    __sync_fetch_and_add(&g_syncs, 1ULL);
    return fsync(s->fd) == 0 ? 0 : -1;
}

int hs_checkpoint(hs_t * s) {
    if (!s) return -1;
    /* the open bins too, so a stop keeps them; they stay open, a later
     * sample in the same bin simply replaces the value again */
    pthread_mutex_lock(&s->mtx);
    for (int i = 0; i < s->h.narch; i++)
        if (s->r[i].open_b >= 0 && s->r[i].n > 0)
            add_pending(&s->r[i], s->r[i].open_b, open_value(&s->r[i], s->h.a[i].cons));
    pthread_mutex_unlock(&s->mtx);
    return hs_sync(s);
}
