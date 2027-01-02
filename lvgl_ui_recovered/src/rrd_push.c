/*
 * hcb_rrd logger management: does a logger exist, create a counter logger,
 * point the stock meter loggers at a device or "placeholder". Specific to
 * Eneco's hcb_rrd; writing and reading samples go through hist.h
 * (hist_write / hist_put, hist_read), backlog #121.
 */
#include "rrd_push.h"
#include "hist.h"      /* hist_own_only: ReToon has no hcb_rrd, its loggers are not touched */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


/* ---- counter loggers (HomeWizard Energy Sockets, #48) ---- */
#include "boxtalk.h"

#ifndef RRD_CFG_PATH        /* overridable for the host test */
#define RRD_CFG_PATH "/mnt/data/qmf/config/config_hcb_rrd.xml"
#endif
static const char * const rrd_cfg_paths[] = { RRD_CFG_PATH, "/qmf/config/config_hcb_rrd.xml" };

int rrd_logger_exists(const char * name) {
    if (hist_own_only()) return hist_own_has(name);
    const char * const * paths = rrd_cfg_paths;
    char want[96];
    snprintf(want, sizeof want, "<internalAddress>%s</internalAddress>", name);
    for (size_t p = 0; p < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; p++) {
        FILE * f = fopen(paths[p], "r");
        if (!f) continue;
        char line[512];
        int found = 0;
        while (!found && fgets(line, sizeof line, f))
            if (strstr(line, want)) found = 1;
        fclose(f);
        return found;            /* first readable config decides */
    }
    return 0;
}

/* Same block happ_smartplug sends for a Z-Wave plug's kWh counter (RE of
 * rrd_appendConfigFromDev), minus the device: deviceVar/Svc/Uuid empty, so
 * hcb_rrd does not sample anything and only takes setRrdData. */
int rrd_create_counter_logger(const char * name) {
    if (hist_own_only()) return 0;          /* the own store makes the file on the first write */
    char xml[1024];
    snprintf(xml, sizeof xml,
        "<rrdLogger><package>hcb_rrd</package><name>%s</name><internalAddress>%s</internalAddress>"
        "<visibility>0</visibility><deviceVar></deviceVar><deviceSvc></deviceSvc><deviceUuid></deviceUuid>"
        "<sampleType>integer</sampleType>"
        "<rra><binLength>3600</binLength><bins>744</bins><consolidator>last</consolidator>"
        "<name>1monthhour</name><minSamplesPerBin>1</minSamplesPerBin></rra>"
        "<rra><binLength>86400</binLength><bins>365</bins><consolidator>last</consolidator>"
        "<name>1yearday</name><minSamplesPerBin>1</minSamplesPerBin></rra></rrdLogger>",
        name, name);
    return boxtalk_set_object_config(xml);
}

/* ---- stock meter loggers vs. a P1 energy source ----
 * gas_quantity, gas_flow, elec_quantity_nt/_lt and elec_flow are stock
 * loggers: hcb_rrd samples a meter-adapter device into them (the device is
 * picked by happ_pwrusage). With a HomeWizard/ESPHome P1 or Home Assistant as
 * energy source FreeToon pushes those readings into the same loggers
 * (homewizard.c, energy_rrd.c), and a removed or
 * stale adapter's counter got mixed in — "gas vandaag" took the old counter
 * as its 00:00 value, the graphs got spikes. So with a P1 source the loggers
 * are pointed at "placeholder" (what happ_pwrusage itself sets for an unused
 * meter); switching back to the meter adapter restores the saved device.
 * With Home Assistant only the loggers it has a sensor for are switched; the
 * others stay with the adapter (energy_loggers.h).
 *
 * Verified on a Toon 2 (2026-11-18): SetObjectConfig with the existing
 * <rrdLogger> block (same <uuid>, only <deviceUuid> changed) updates it in
 * place — same .rra/.dat files, history kept, survives an hcb_rrd restart,
 * setRrdData keeps working. */
#include "settings.h"
#include "energy_loggers.h"
#include <pthread.h>
#include <unistd.h>

#ifndef RRD_SAVED_DEV_PATH
#define RRD_SAVED_DEV_PATH "/mnt/data/freetoon_rrd_meterdev.cfg"
#endif
static const char * const meter_loggers[] = {
    "gas_quantity", "gas_flow", "elec_quantity_nt", "elec_quantity_lt", "elec_flow" };
#define N_METER_LOGGERS (sizeof meter_loggers / sizeof meter_loggers[0])

static char * read_file(const char * path) {
    FILE * f = fopen(path, "r");
    if (!f) return NULL;
    size_t cap = 32 * 1024, n = 0;
    char * b = malloc(cap);
    while (b) {
        if (n + 1 >= cap) {
            if (cap >= 1024 * 1024) break;          /* config is ~25 KB */
            char * nb = realloc(b, cap * 2);
            if (!nb) break;
            b = nb; cap *= 2;
        }
        size_t r = fread(b + n, 1, cap - 1 - n, f);
        if (r == 0) break;
        n += r;
    }
    fclose(f);
    if (b) b[n] = 0;
    return b;
}

/* The <rrdLogger> block whose <internalAddress> is `name`, copied into out
 * with CR/LF dropped (as sent in the test). 0 = found. */
static int logger_block(const char * cfg, const char * name, char * out, size_t outsz) {
    char want[96];
    snprintf(want, sizeof want, "<internalAddress>%s</internalAddress>", name);
    const char * hit = strstr(cfg, want);
    if (!hit) return -1;
    const char * start = NULL;
    for (const char * p = cfg; (p = strstr(p, "<rrdLogger>")) && p < hit; p++) start = p;
    const char * end = strstr(hit, "</rrdLogger>");
    if (!start || !end) return -1;
    end += strlen("</rrdLogger>");
    size_t o = 0;
    for (const char * p = start; p < end; p++) {
        if (*p == '\r' || *p == '\n') continue;
        if (o + 1 >= outsz) return -1;
        out[o++] = *p;
    }
    out[o] = 0;
    return 0;
}

static int block_device(const char * blk, char * dev, size_t devsz) {
    const char * p = strstr(blk, "<deviceUuid>");
    if (!p) return -1;
    p += strlen("<deviceUuid>");
    const char * e = strchr(p, '<');
    if (!e || (size_t)(e - p) >= devsz) return -1;
    snprintf(dev, devsz, "%.*s", (int)(e - p), p);
    return 0;
}

/* The characters of an id in the config. Not only those of a uuid: an older Toon 1 has loggers named
 * "eneco-001-123456:hcb_config_6154C701849" (#196). Nothing here means anything to a shell, in a file name or in XML. */
static int id_ok(const char * s, size_t n) {
    if (!n) return 0;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              c == '-' || c == '_' || c == ':')) return 0;
    }
    return 1;
}

/* hcb_rrd's own uuid of a logger (its .dat/.rra file names), 0 = found.
 * Only the characters of id_ok(): it is used in a cp command line. */
int rrd_logger_uuid(const char * name, char * out, size_t outsz) {
    if (hist_own_only()) return -1;
    char * cfg = NULL;
    for (size_t i = 0; !cfg && i < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; i++)
        cfg = read_file(rrd_cfg_paths[i]);
    if (!cfg) return -1;
    static char blk[4096];
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    int rc = -1;
    pthread_mutex_lock(&mtx);
    if (logger_block(cfg, name, blk, sizeof blk) == 0) {
        const char * p = strstr(blk, "<uuid>");
        const char * e = p ? strstr(p, "</uuid>") : NULL;
        if (e) {
            p += strlen("<uuid>");
            size_t n = (size_t)(e - p);
            if (n < outsz && id_ok(p, n)) { snprintf(out, outsz, "%.*s", (int)n, p); rc = 0; }
            else fprintf(stderr, "[rrd] %s: cannot use the id '%.*s'\n", name, n < 80 ? (int)n : 80, p);
        }
    }
    pthread_mutex_unlock(&mtx);
    free(cfg);
    return rc;
}

/* Send blk with its <deviceUuid> replaced by dev. */
static int send_with_device(const char * blk, const char * dev) {
    const char * p = strstr(blk, "<deviceUuid>");
    const char * e = p ? strstr(p, "</deviceUuid>") : NULL;
    if (!e) return -1;
    p += strlen("<deviceUuid>");
    size_t sz = strlen(blk) + strlen(dev) + 1;
    char * x = malloc(sz);
    if (!x) return -1;
    snprintf(x, sz, "%.*s%s%s", (int)(p - blk), blk, dev, e);
    int rc = boxtalk_set_object_config(x);
    free(x);
    return rc;
}

/* Saved original devices: one "name uuid" per line. */
static void saved_load(char dev[N_METER_LOGGERS][64]) {
    for (size_t i = 0; i < N_METER_LOGGERS; i++) dev[i][0] = 0;
    FILE * f = fopen(RRD_SAVED_DEV_PATH, "r");
    if (!f) return;
    char n[64], u[64];
    while (fscanf(f, "%63s %63s", n, u) == 2)
        for (size_t i = 0; i < N_METER_LOGGERS; i++)
            if (!strcmp(n, meter_loggers[i])) snprintf(dev[i], 64, "%s", u);
    fclose(f);
}

static void saved_store(char dev[N_METER_LOGGERS][64]) {
    int any = 0;
    for (size_t i = 0; i < N_METER_LOGGERS; i++) if (dev[i][0]) any = 1;
    if (!any) { unlink(RRD_SAVED_DEV_PATH); return; }
    char tmp[128];
    snprintf(tmp, sizeof tmp, "%s.tmp", RRD_SAVED_DEV_PATH);
    FILE * f = fopen(tmp, "w");
    if (!f) return;
    for (size_t i = 0; i < N_METER_LOGGERS; i++)
        if (dev[i][0]) fprintf(f, "%s %s\n", meter_loggers[i], dev[i]);
    if (fclose(f) == 0) rename(tmp, RRD_SAVED_DEV_PATH);
}

/* A device uuid is spliced into config XML: the characters of an id only. */
static int dev_ok(const char * d) { return id_ok(d, strlen(d)); }

/* ---- generic logger helpers (solar_rrd.c, hist_shadow.c) ---- */
static pthread_mutex_t g_blk_mtx = PTHREAD_MUTEX_INITIALIZER;

int rrd_logger_device(const char * name, char * dev, size_t devsz) {
    if (hist_own_only()) return -2;         /* "config not readable" */
    char * cfg = NULL;
    for (size_t i = 0; !cfg && i < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; i++)
        cfg = read_file(rrd_cfg_paths[i]);
    if (!cfg) return -2;
    static char blk[4096];
    pthread_mutex_lock(&g_blk_mtx);
    int rc = -1;
    if (logger_block(cfg, name, blk, sizeof blk) == 0) {
        if (block_device(blk, dev, devsz) != 0 && devsz) dev[0] = 0;
        rc = 0;
    }
    pthread_mutex_unlock(&g_blk_mtx);
    free(cfg);
    return rc;
}

static int dev_ok(const char * d);
int rrd_logger_set_device(const char * name, const char * dev) {
    if (hist_own_only()) return -1;
    if (!dev_ok(dev)) return -1;
    char * cfg = NULL;
    for (size_t i = 0; !cfg && i < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; i++)
        cfg = read_file(rrd_cfg_paths[i]);
    if (!cfg) return -1;
    static char blk[4096];
    pthread_mutex_lock(&g_blk_mtx);
    int rc = logger_block(cfg, name, blk, sizeof blk) == 0 ? send_with_device(blk, dev) : -1;
    pthread_mutex_unlock(&g_blk_mtx);
    free(cfg);
    return rc;
}


static void meter_loggers_sync_locked(void);
void rrd_meter_loggers_sync(void) {
    if (hist_own_only()) return;
    /* the sync thread and the history repair (rrd_repair.c) both call this */
    static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&mtx);
    meter_loggers_sync_locked();
    pthread_mutex_unlock(&mtx);
}

static void meter_loggers_sync_locked(void) {
    if (settings.client_mode) return;
    const energy_loggers_cfg_t own = ENERGY_LOGGERS_CFG();
    char * cfg = NULL;
    for (size_t i = 0; !cfg && i < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; i++)
        cfg = read_file(rrd_cfg_paths[i]);
    if (!cfg) return;

    char saved[N_METER_LOGGERS][64];
    saved_load(saved);
    int changed = 0;
    static char blk[4096];   /* guarded by rrd_meter_loggers_sync's mutex */
    for (size_t i = 0; i < N_METER_LOGGERS; i++) {
        char dev[64];
        if (logger_block(cfg, meter_loggers[i], blk, sizeof blk) != 0 ||
            block_device(blk, dev, sizeof dev) != 0) continue;
        int is_ph = !strcmp(dev, "placeholder");
        /* FreeToon writes this one (homewizard.c, energy_rrd.c), so the meter
         * adapter must not be sampled into it. Per logger: Home Assistant may
         * provide the power only, with the adapter for the counters. */
        int ours = energy_logger_is_ours(&own, meter_loggers[i]);
        if (ours && !is_ph && dev_ok(dev)) {
            /* Remember the adapter device first, then switch it off. A
             * different device than saved = happ_pwrusage set up a new one:
             * that is the one to restore later. */
            if (strcmp(saved[i], dev)) {
                snprintf(saved[i], sizeof saved[i], "%s", dev);
                saved_store(saved);
            }
            if (send_with_device(blk, "placeholder") == 0) {
                fprintf(stderr, "[rrd] %s: written by FreeToon, stop sampling meter adapter "
                                "device %s\n", meter_loggers[i], dev);
                changed = 1;
            }
        } else if (!ours && is_ph && dev_ok(saved[i])) {
            if (send_with_device(blk, saved[i]) == 0) {
                fprintf(stderr, "[rrd] %s: from the meter adapter again, sample "
                                "device %s\n", meter_loggers[i], saved[i]);
                saved[i][0] = 0;
                changed = 1;
            }
        } else if (!ours && saved[i][0]) {
            saved[i][0] = 0;        /* happ_pwrusage set a device itself */
            changed = 1;
        }
    }
    if (changed) saved_store(saved);
    free(cfg);
}

/* The loggers FreeToon fills with the current settings, one bit each. */
static unsigned meter_loggers_ours(void) {
    const energy_loggers_cfg_t own = ENERGY_LOGGERS_CFG();
    unsigned m = 0;
    for (size_t i = 0; i < N_METER_LOGGERS; i++)
        if (energy_logger_is_ours(&own, meter_loggers[i])) m |= 1u << i;
    return m;
}

#define SYNC_TICK_S   5         /* look for a settings change (no I/O) */
#define SYNC_ROUND_S  600       /* also undoes happ_pwrusage re-pointing them */

/* The energy source and the HA sensors can be changed from several screens and
 * the web app; looking at the outcome here covers them all, off the UI thread. */
static void * meter_loggers_thread(void * arg) {
    (void)arg;
    sleep(90);                  /* BoxTalk / hcb_config up */
    for (;;) {
        energy_loggers_watch_t w;
        w.synced = w.seen = meter_loggers_ours();   /* before the sync: a change during it is seen */
        rrd_meter_loggers_sync();
        for (int t = 0; t < SYNC_ROUND_S; t += SYNC_TICK_S) {
            sleep(SYNC_TICK_S);
            if (energy_loggers_changed(&w, meter_loggers_ours())) rrd_meter_loggers_sync();
        }
    }
    return NULL;
}

int rrd_meter_loggers_start(void) {
    if (hist_own_only()) return 0;          /* no hcb_rrd loggers to point */
    pthread_t t;
    if (pthread_create(&t, NULL, meter_loggers_thread, NULL) != 0) return -1;
    pthread_detach(t);
    return 0;
}

/* The text of the first <tag> in a logger block into out ("" when missing or
 * too long). 0 = found. */
static int block_elem(const char * blk, const char * tag, char * out, size_t outsz) {
    char open[48];
    snprintf(open, sizeof open, "<%s>", tag);
    const char * p = strstr(blk, open);
    if (outsz) out[0] = 0;
    if (!p) return -1;
    p += strlen(open);
    const char * e = strchr(p, '<');
    if (!e || (size_t)(e - p) >= outsz) return -1;
    snprintf(out, outsz, "%.*s", (int)(e - p), p);
    return 0;
}

/* What hcb_rrd samples for logger `name`: the device (deviceUuid), its
 * service (deviceSvc) and the state variable (deviceVar), as in its config.
 * 0 = logger found (fields may be empty), -1 = no such logger, -2 = config
 * not readable. The history store's shadow mode samples the same. */
int rrd_logger_source(const char * name, char * dev, size_t devsz, char * svc, size_t svcsz,
                      char * var, size_t varsz) {
    if (hist_own_only()) return -2;
    char * cfg = NULL;
    for (size_t i = 0; !cfg && i < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; i++)
        cfg = read_file(rrd_cfg_paths[i]);
    if (!cfg) return -2;
    static char blk[4096];
    pthread_mutex_lock(&g_blk_mtx);
    int rc = -1;
    if (logger_block(cfg, name, blk, sizeof blk) == 0) {
        block_elem(blk, "deviceUuid", dev, devsz);
        block_elem(blk, "deviceSvc", svc, svcsz);
        block_elem(blk, "deviceVar", var, varsz);
        rc = 0;
    }
    pthread_mutex_unlock(&g_blk_mtx);
    free(cfg);
    return rc;
}


/* Loggers in hcb_rrd's config that have an archive named `rra` (the plug
 * counters have "1monthhour"): their internalAddress into names[]. Returns
 * the count. For the history store's import. */
int rrd_loggers_with_rra(const char * rra, char names[][64], int max) {
    if (hist_own_only()) return 0;
    char * cfg = NULL;
    for (size_t i = 0; !cfg && i < sizeof rrd_cfg_paths / sizeof rrd_cfg_paths[0]; i++)
        cfg = read_file(rrd_cfg_paths[i]);
    if (!cfg) return 0;
    char want[64];
    snprintf(want, sizeof want, "<name>%s</name>", rra);
    int n = 0;
    for (const char * p = cfg; n < max && (p = strstr(p, "<rrdLogger>")) != NULL; ) {
        const char * e = strstr(p, "</rrdLogger>");
        if (!e) break;
        const char * hit = strstr(p, want);
        const char * ia = strstr(p, "<internalAddress>");
        if (hit && hit < e && ia && ia < e) {
            ia += strlen("<internalAddress>");
            const char * ie = strchr(ia, '<');
            if (ie && ie < e && (size_t)(ie - ia) < 64 && ie > ia) {
                snprintf(names[n], 64, "%.*s", (int)(ie - ia), ia);
                n++;
            }
        }
        p = e + 1;
    }
    free(cfg);
    return n;
}
