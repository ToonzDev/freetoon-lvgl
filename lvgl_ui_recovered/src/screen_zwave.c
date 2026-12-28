/*
 * Z-Wave management screen: Settings -> Z-Wave.
 *
 * Talks to the Toon's Z-Wave network through zwave.h (backlog #121 step A:
 * zwave_eneco.c on hdrv_zwave, or zwave_own.c on FreeToon's own driver,
 * always on ReToon): the device list (zwave_request_list,
 * polled with zwave_poll_list in the refresh timer), switch states and watts
 * (zwave_read_status), switch / rename / heal. Add and remove go through
 * ma_admin.c. Actions are fire-and-forget on the UI thread (lock-guarded).
 *
 * Two tabs: "Apparaten" (the devices, "Nieuw apparaat", Aan/Uit, rename, bin) and "Netwerk" (the repeaters
 * and "Verbinding verbeteren" / "Verbinding testen"). Every action that does something asks or explains in a popup.
 * There is no lock any more: settings.enable_zwave stays in the settings (plugin ABI) but nothing reads it.
 */
#include "screens.h"
#include "strutil.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ui_form.h"
#include "boxtalk.h"
#include "ma_admin.h"
#include "stats.h"
#include "zwave.h"
#include <math.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>


#include "screen_zwave.h"

/* Internal struct + cap now live in screen_zwave.h so the master↔slave
 * bridge can serialise/deserialise the controller device list. */
#define MAX_ZW_DEV ZWAVE_DEV_MAX
typedef zwave_dev_t zw_dev_t;

static lv_obj_t * scr_root      = NULL;
static lv_obj_t * list_box      = NULL;
static lv_timer_t * refresh_timer = NULL;
static void build_rows(void);

static zw_dev_t g_dev[MAX_ZW_DEV];
static int      g_dev_count = 0;
static int      g_inc_active = 0;
static int      g_exc_active = 0;
static int      g_rep_link = 0;      /* the running inclusion is "Repeater koppelen" (see the repeater part) */
static int      g_health_seq0 = -1;  /* a meter adapter connection test runs (its seq before) */
static char     g_status[192] = "";
static int      g_poll_ticks = 0;

/* Add / remove go through ma_admin (stock Administration IncludeDevice /
 * ExcludeDevice with a result), so we learn what was added. A new smart plug
 * is then adopted by happ_smartplug (EnableDevice), as the stock "add plug"
 * flow does — otherwise it gets no hcb_rrd loggers and no Stekkers history. */
static int    g_admin_seq0 = -1;
static char   g_plug_uuid[48] = "";   /* added device being checked for a plug */
static time_t g_plug_deadline = 0;
static int    g_plug_tick = 0;
static time_t g_admin_t0 = 0;        /* start of the running add/remove */

static void zw_inc(int start) {
    ma_admin_t a; ma_get_admin(&a); g_admin_seq0 = a.seq; g_admin_t0 = time(NULL);
    if (start) ma_include_start(); else ma_include_stop();
}
static void zw_exc(int start) {
    ma_admin_t a; ma_get_admin(&a); g_admin_seq0 = a.seq; g_admin_t0 = time(NULL);
    if (start) ma_exclude_start(); else ma_exclude_stop();
}

/* ===================================================================== */
/* XML / string helpers                                                  */
/* ===================================================================== */
static const char * ci_strstr(const char * hay, const char * needle) {
    if (!hay || !needle) return NULL;
    size_t nl = strlen(needle);
    if (!nl) return hay;
    while (*hay) {
        if (strncasecmp(hay, needle, nl) == 0) return hay;
        hay++;
    }
    return NULL;
}

/* Copy the text of <key>...</key> within [src,end) into out. Returns 1/0. */
static int xml_elem(const char * src, const char * end, const char * key,
                    char * out, size_t outsz) {
    char open[48];
    snprintf(open, sizeof open, "<%s>", key);
    const char * p = strstr(src, open);
    if (!p || p >= end) { if (out && outsz) out[0] = 0; return 0; }
    p += strlen(open);
    char close[48];
    snprintf(close, sizeof close, "</%s>", key);
    const char * q = strstr(p, close);
    if (!q || q > end) { if (out && outsz) out[0] = 0; return 0; }
    size_t n = (size_t)(q - p);
    if (n + 1 > outsz) n = outsz - 1;
    if (out) { memcpy(out, p, n); out[n] = 0; }
    return 1;
}

/* ===================================================================== */
/* Device classification & custom names                                  */
/* ===================================================================== */
int zwave_is_switch_device(const char * type, const char * name, const char * cc, int node_id) {
    if (node_id == 7) return 0;   /* Node 7: the meter adapter as the stock Toon includes it (a fixed id, not looked up) */
    if (type) {
        if (ci_strstr(type, "METER") ||
            ci_strstr(type, "HAE_") ||
            ci_strstr(type, "SMOKE") ||
            ci_strstr(type, "GAS") ||
            ci_strstr(type, "WATER") ||
            ci_strstr(type, "SENSOR"))
            return 0;
    }
    if (name) {
        if (ci_strstr(name, "METER") ||
            ci_strstr(name, "HAE_") ||
            ci_strstr(name, "SMOKE") ||
            ci_strstr(name, "GAS") ||
            ci_strstr(name, "WATER") ||
            ci_strstr(name, "SENSOR"))
            return 0;
    }
    if (cc) {
        if (strstr(cc, " 25 ") || strstr(cc, " 25") || strstr(cc, "25 ") ||
            strstr(cc, "0x25") || strstr(cc, " 37 ") || strstr(cc, " 27 ") ||
            !strcmp(cc, "25") || !strcmp(cc, "37"))
            return 1;
    }
    if (type && type[0]) {
        if (ci_strstr(type, "NAS_") ||
            ci_strstr(type, "PLUG") ||
            ci_strstr(type, "SWITCH") ||
            ci_strstr(type, "FIBARO") ||
            ci_strstr(type, "FGWP") ||
            ci_strstr(type, "GREENWAVE") ||
            ci_strstr(type, "POWERNODE") ||
            ci_strstr(type, "QUBINO") ||
            ci_strstr(type, "AEOTEC") ||
            ci_strstr(type, "RELAY") ||
            ci_strstr(type, "SOCKET"))
            return 1;
    }
    return 0;
}

static const char * zwave_names_dir(void) {
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) return d;
    if (access("/mnt/data", W_OK) == 0) return "/mnt/data";
    return ".";
}

int zwave_get_custom_name(const char * uuid, int node_id, char * out, size_t outsz) {
    if (!out || outsz == 0) return 0;
    out[0] = 0;

    /* 1. Check toonui_zwave_names.cfg */
    char path[256];
    snprintf(path, sizeof path, "%s/toonui_zwave_names.cfg", zwave_names_dir());
    FILE * f = fopen(path, "r");
    if (f) {
        char line[160];
        char dev_id_str[32] = "";
        char node_id_str[32] = "";
        if (node_id > 0) {
            snprintf(dev_id_str, sizeof dev_id_str, "dev_%d", node_id);
            snprintf(node_id_str, sizeof node_id_str, "%d", node_id);
        }
        while (fgets(line, sizeof line, f)) {
            char * eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            char * key = line;
            char * val = eq + 1;
            size_t vl = strlen(val);
            while (vl > 0 && (val[vl - 1] == '\r' || val[vl - 1] == '\n')) val[--vl] = 0;
            if (!val[0]) continue;

            int match = 0;
            if (uuid && uuid[0] && strcmp(key, uuid) == 0) match = 1;
            else if (dev_id_str[0] && strcmp(key, dev_id_str) == 0) match = 1;
            else if (node_id_str[0] && strcmp(key, node_id_str) == 0) match = 1;

            if (match) {
                snprintf(out, outsz, "%s", val);
                fclose(f);
                return 1;
            }
        }
        fclose(f);
    }

    /* 2. Check stock config_happ_smartplug.xml */
    const char * xml_paths[] = {
        "/mnt/data/qmf/config/config_happ_smartplug.xml",
        "/qmf/config/config_happ_smartplug.xml",
        NULL
    };
    for (int k = 0; xml_paths[k]; k++) {
        FILE * fx = fopen(xml_paths[k], "r");
        if (!fx) continue;
        fseek(fx, 0, SEEK_END);
        long sz = ftell(fx);
        fseek(fx, 0, SEEK_SET);
        if (sz > 0 && sz < 256 * 1024) {
            char * buf = malloc((size_t)sz + 1);
            if (buf) {
                size_t rd = fread(buf, 1, (size_t)sz, fx);
                buf[rd] = 0;
                const char * scan = buf;
                char dev_str[32] = "";
                if (node_id > 0) snprintf(dev_str, sizeof dev_str, "dev_%d", node_id);

                while ((scan = strstr(scan, "<device>"))) {
                    const char * d_end = strstr(scan, "</device>");
                    if (!d_end) break;

                    char name_buf[64] = "";
                    char zw_buf[64] = "";
                    char dev_buf[64] = "";
                    xml_elem(scan, d_end, "Name", name_buf, sizeof name_buf);
                    if (!name_buf[0]) xml_elem(scan, d_end, "name", name_buf, sizeof name_buf);
                    xml_elem(scan, d_end, "ZWUuid", zw_buf, sizeof zw_buf);
                    if (!zw_buf[0]) xml_elem(scan, d_end, "zwUuid", zw_buf, sizeof zw_buf);
                    xml_elem(scan, d_end, "DevUUID", dev_buf, sizeof dev_buf);
                    if (!dev_buf[0]) xml_elem(scan, d_end, "devUuid", dev_buf, sizeof dev_buf);

                    int match = 0;
                    if (uuid && uuid[0]) {
                        if (zw_buf[0] && strstr(uuid, zw_buf)) match = 1;
                        else if (dev_buf[0] && strstr(uuid, dev_buf)) match = 1;
                        else if (zw_buf[0] && strstr(zw_buf, uuid)) match = 1;
                    }
                    if (!match && dev_str[0] && dev_buf[0] && strstr(dev_buf, dev_str)) {
                        match = 1;
                    }

                    if (match && name_buf[0]) {
                        snprintf(out, outsz, "%s", name_buf);
                        free(buf);
                        fclose(fx);
                        return 1;
                    }
                    scan = d_end + 9;
                }
                free(buf);
            }
        }
        fclose(fx);
    }

    return 0;
}

static void zwave_label_forget(void);
static void zwave_set_custom_name(const char * uuid, const char * name) {
    if (!uuid || !uuid[0]) return;
    zwave_label_forget();                     /* the shown names follow at once */
    char path[256], tmppath[280];
    const char * dir = zwave_names_dir();
    snprintf(path, sizeof path, "%s/toonui_zwave_names.cfg", dir);
    snprintf(tmppath, sizeof tmppath, "%s/toonui_zwave_names.cfg.tmp", dir);

    typedef struct { char u[64]; char n[64]; } entry_t;
    entry_t entries[MAX_ZW_DEV + 4];
    int count = 0;
    int updated = 0;

    FILE * f = fopen(path, "r");
    if (f) {
        char line[160];
        while (fgets(line, sizeof line, f) && count < MAX_ZW_DEV) {
            char * eq = strchr(line, '=');
            if (!eq) continue;
            *eq = 0;
            char * val = eq + 1;
            size_t vl = strlen(val);
            while (vl > 0 && (val[vl - 1] == '\r' || val[vl - 1] == '\n')) val[--vl] = 0;
            if (strcmp(line, uuid) == 0) {
                if (name && name[0]) {
                    snprintf(entries[count].u, sizeof entries[count].u, "%.63s", uuid);
                    snprintf(entries[count].n, sizeof entries[count].n, "%.63s", name);
                    count++;
                }
                updated = 1;
            } else {
                snprintf(entries[count].u, sizeof entries[count].u, "%.63s", line);
                snprintf(entries[count].n, sizeof entries[count].n, "%.63s", val);
                count++;
            }
        }
        fclose(f);
    }

    if (!updated && name && name[0] && count < MAX_ZW_DEV) {
        snprintf(entries[count].u, sizeof entries[count].u, "%.63s", uuid);
        snprintf(entries[count].n, sizeof entries[count].n, "%.63s", name);
        count++;
    }

    FILE * out = fopen(tmppath, "w");
    if (!out) return;
    for (int i = 0; i < count; i++) {
        fprintf(out, "%s=%s\n", entries[i].u, entries[i].n);
    }
    fclose(out);
    rename(tmppath, path);
}

/* ---- the name to show (UI thread) ----------------------------------------
 * FreeToon's own name (toonui_zwave_names.cfg), else the stock one
 * (config_happ_smartplug.xml), else what hdrv_zwave reports. hdrv_zwave does
 * not know FreeToon's names, so after a restart its device list has the old
 * name again: everything that shows a device name goes through here.
 * zwave_get_custom_name() reads one or two files, and the home tiles ask
 * every second, so the answer is cached per device; a rename here empties
 * the cache, and so does a 5-minute timeout (a stock-side change). */
#define ZL_CACHE 32
static struct { char uuid[64]; char name[64]; } zl_cache[ZL_CACHE];
static int    zl_n;
static time_t zl_time;

static void zwave_label_forget(void) { zl_n = 0; }

const char * zwave_label(const zwave_dev_t * d, char * out, size_t outsz) {
    if (!out || outsz == 0) return "";
    out[0] = 0;
    if (!d) return out;
    time_t now = time(NULL);
    if (now - zl_time > 300 || now < zl_time) { zl_n = 0; zl_time = now; }
    const char * custom = NULL;
    if (d->uuid[0]) {
        for (int i = 0; i < zl_n; i++)
            if (!strcmp(zl_cache[i].uuid, d->uuid)) { custom = zl_cache[i].name; break; }
        if (!custom) {
            char nm[64];
            if (!zwave_get_custom_name(d->uuid, d->node_id, nm, sizeof nm)) nm[0] = 0;
            if (zl_n < ZL_CACHE) {
                snprintf(zl_cache[zl_n].uuid, sizeof zl_cache[zl_n].uuid, "%s", d->uuid);
                snprintf(zl_cache[zl_n].name, sizeof zl_cache[zl_n].name, "%s", nm);
                custom = zl_cache[zl_n++].name;
            } else {
                snprintf(out, outsz, "%s", nm[0] ? nm : d->name[0] ? d->name : d->type);
                return out;
            }
        }
    }
    snprintf(out, outsz, "%s", custom && custom[0] ? custom : d->name[0] ? d->name : d->type);
    return out;
}

static int g_rows_built = 0;
static time_t g_switch_settle_until = 0;

/* Switch states and watts from the driver's status read (zwave.h). */
static void sync_states_from(const zwave_node_t * st, int n) {
    time_t now = time(NULL);
    for (int i = 0; i < g_dev_count; i++) {
        zw_dev_t * d = &g_dev[i];
        if (!d->is_switch) continue;
        const zwave_node_t * s = NULL;
        for (int k = 0; k < n && !s; k++)
            if (!strcmp(st[k].uuid, d->uuid)) s = &st[k];
        for (int k = 0; k < n && !s; k++)
            if (d->node_id > 0 && st[k].node_id == d->node_id) s = &st[k];
        if (!s) continue;
        if (s->state >= 0) {
            /* don't overwrite the state while a recent toggle settles; settle
             * early once the driver reports the commanded state */
            if (now >= g_switch_settle_until) d->state = s->state;
            else if (s->state == d->state) g_switch_settle_until = 0;
        }
        if (!isnan(s->power_w)) d->power_w = s->power_w;
        char custom[64] = "";
        if (zwave_get_custom_name(d->uuid, d->node_id, custom, sizeof custom) && custom[0])
            snprintf(d->name, sizeof d->name, "%s", custom);
    }
}

/* The device list from the status read, when the screen has none yet (the
 * home tiles use the list without opening this screen). */
static void list_from_status(const zwave_node_t * st, int n) {
    for (int k = 0; k < n && g_dev_count < MAX_ZW_DEV; k++) {
        zw_dev_t * d = &g_dev[g_dev_count];
        memset(d, 0, sizeof *d);
        str_copy(d->uuid, sizeof d->uuid, st[k].uuid);
        snprintf(d->name, sizeof d->name, "%s", st[k].name);
        snprintf(d->type, sizeof d->type, "%s", st[k].type);
        d->node_id = st[k].node_id;
        d->is_switch = zwave_is_switch_device(d->type, d->name, st[k].cc, d->node_id);
        d->state = st[k].state;
        if (!isnan(st[k].power_w)) d->power_w = st[k].power_w;
        char custom[64] = "";
        if (zwave_get_custom_name(d->uuid, d->node_id, custom, sizeof custom) && custom[0])
            snprintf(d->name, sizeof d->name, "%s", custom);
        if (d->uuid[0]) g_dev_count++;
    }
}

static void sync_states_from_driver(void) {
    static zwave_node_t st[ZWAVE_NODE_MAX];
    int n = zwave_read_status(st, ZWAVE_NODE_MAX);
    if (n >= 0) sync_states_from(st, n);
}

/* zwave_poll runs on the UI thread (home and device screens' refresh, every
 * ~2 s), but zwave_read_status is a blocking HTTP request to hdrv_zwave with a
 * 4 s timeout. With hdrv_zwave stopped (Z-Wave switched off) every request
 * waited the full 4 s and the screen stood still 4 s out of every ~6. So the
 * request runs on a short-lived worker thread and zwave_poll only applies the
 * last answer. After a failure the next request waits longer (4 s doubling to
 * 2 min), so a missing driver costs a thread now and then, nothing on screen. */
static pthread_mutex_t zp_mtx = PTHREAD_MUTEX_INITIALIZER;
static zwave_node_t    zp_res[ZWAVE_NODE_MAX];
static int             zp_n, zp_ready, zp_busy, zp_fails;
static time_t          zp_next;

static void * zp_worker(void * arg) {
    (void)arg;
    static zwave_node_t buf[ZWAVE_NODE_MAX];
    int n = zwave_read_status(buf, ZWAVE_NODE_MAX);
    pthread_mutex_lock(&zp_mtx);
    if (n >= 0) {
        memcpy(zp_res, buf, sizeof zp_res);
        zp_n = n;
        zp_ready = 1;
        zp_fails = 0;
        zp_next = 0;
    } else {
        if (zp_fails < 5) zp_fails++;
        zp_next = time(NULL) + (2 << zp_fails);   /* 4, 8, 16, 32, 64 s */
        if (zp_fails >= 5) zp_next = time(NULL) + 120;
    }
    zp_busy = 0;
    pthread_mutex_unlock(&zp_mtx);
    return NULL;
}

void zwave_poll(void) {
    static zwave_node_t st[ZWAVE_NODE_MAX];
    int n = -1, start = 0;
    pthread_mutex_lock(&zp_mtx);
    if (zp_ready) {
        memcpy(st, zp_res, sizeof st);
        n = zp_n;
        zp_ready = 0;
    }
    if (!zp_busy && time(NULL) >= zp_next) { zp_busy = 1; start = 1; }
    pthread_mutex_unlock(&zp_mtx);
    if (start) {
        pthread_t th;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_attr_setstacksize(&at, 64 * 1024);
        if (pthread_create(&th, &at, zp_worker, NULL) != 0) {
            pthread_mutex_lock(&zp_mtx);
            zp_busy = 0;
            pthread_mutex_unlock(&zp_mtx);
        }
        pthread_attr_destroy(&at);
    }
    if (n < 0) return;
    if (g_dev_count == 0) list_from_status(st, n);
    else sync_states_from(st, n);
}

/* The driver's device list (zwave_poll_list) into g_dev[]. Returns 1 if the
 * rows need rebuilding, 0 if the list and states are unchanged. */
static int parse_devices(const zwave_node_t * nodes, int n) {
    zw_dev_t old_dev[MAX_ZW_DEV];
    int old_count = g_dev_count;
    memcpy(old_dev, g_dev, sizeof(old_dev));

    g_dev_count = 0;
    for (int k = 0; k < n && g_dev_count < MAX_ZW_DEV; k++) {
        const zwave_node_t * s = &nodes[k];
        zw_dev_t * d = &g_dev[g_dev_count];
        memset(d, 0, sizeof *d);
        str_copy(d->uuid, sizeof d->uuid, s->uuid);
        snprintf(d->name, sizeof d->name, "%s", s->name);
        snprintf(d->type, sizeof d->type, "%s", s->type);
        d->node_id = s->node_id;

        /* Apply custom name override if user renamed this device */
        char custom[64] = "";
        if (d->uuid[0] && zwave_get_custom_name(d->uuid, d->node_id, custom, sizeof custom) && custom[0])
            snprintf(d->name, sizeof d->name, "%s", custom);
        d->is_switch = zwave_is_switch_device(d->type, d->name, s->cc, d->node_id);

        /* Keep the previous known switch state and power */
        int prev_state = -1;
        float prev_power = 0.0f;
        for (int j = 0; j < old_count; j++) {
            if (strcmp(old_dev[j].uuid, d->uuid) == 0) {
                if (old_dev[j].state >= 0) prev_state = old_dev[j].state;
                prev_power = old_dev[j].power_w;
                break;
            }
        }
        d->power_w = prev_power;
        d->state = s->state >= 0 ? s->state : prev_state >= 0 ? prev_state : 0;
        if (d->uuid[0]) g_dev_count++;
    }

    /* On initial load (before user interaction), sync real state from the driver */
    if (!g_rows_built) sync_states_from_driver();

    if (!g_rows_built || g_dev_count != old_count) return 1;
    for (int i = 0; i < g_dev_count; i++) {
        if (strcmp(g_dev[i].uuid, old_dev[i].uuid) != 0 ||
            strcmp(g_dev[i].name, old_dev[i].name) != 0 ||
            g_dev[i].state != old_dev[i].state) {
            return 1;
        }
    }
    return 0;
}

/* ===================================================================== */
/* Kinds of device                                                       */
/* ===================================================================== */
static int zw_is_meter(const zw_dev_t * d) {
    return d->node_id == 7 || ci_strstr(d->type, "METER") || ma_is_meter_type(d->type);
}

/* A repeater has no type of its own that we know of: the ones linked here are remembered by uuid
 * (toonui_zwave_repeaters.cfg), and a type that says so counts as well. */
#define REP_MAX 16
static char g_rep_uuid[REP_MAX][40];
static int  g_rep_n = 0;
static void rep_path(char * p, size_t n) { snprintf(p, n, "%s/toonui_zwave_repeaters.cfg", zwave_names_dir()); }
static void rep_load(void) {
    char path[256]; rep_path(path, sizeof path);
    g_rep_n = 0;
    FILE * f = fopen(path, "r");
    if (!f) return;
    char line[96];
    while (g_rep_n < REP_MAX && fgets(line, sizeof line, f)) {
        size_t l = strlen(line);
        while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = 0;
        if (l) snprintf(g_rep_uuid[g_rep_n++], sizeof g_rep_uuid[0], "%s", line);
    }
    fclose(f);
}
static void rep_remember(const char * uuid) {
    if (!uuid || !uuid[0]) return;
    rep_load();
    for (int i = 0; i < g_rep_n; i++) if (!strcmp(g_rep_uuid[i], uuid)) return;
    char path[256]; rep_path(path, sizeof path);
    FILE * f = fopen(path, "a");
    if (!f) return;
    fprintf(f, "%s\n", uuid);
    fclose(f);
    rep_load();
}
static int zw_is_repeater(const zw_dev_t * d) {
    if (ci_strstr(d->type, "REPEAT") || ci_strstr(d->type, "ROUTER")) return 1;
    for (int i = 0; i < g_rep_n; i++) if (!strcmp(g_rep_uuid[i], d->uuid)) return 1;
    return 0;
}
static const char * zw_kind(const zw_dev_t * d) {
    if (d->node_id == 1)  return tr("Controller", "Controller");
    if (zw_is_meter(d))   return tr("Toon-meteradapter", "Toon meter adapter");
    if (zw_is_repeater(d)) return "Repeater";
    if (d->is_switch)     return tr("Stekker", "Plug");
    return d->type;
}

/* ===================================================================== */
/* Popups: one at a time, on the page (the X of the page still closes it) */
/* ===================================================================== */
typedef enum { DK_NONE = 0, DK_ADD, DK_REP, DK_DEL_ASK, DK_DEL_WAIT, DK_DEL_FAIL,
               DK_IMP_ASK, DK_IMP_BUSY, DK_TEST_ASK, DK_TEST_BUSY, DK_TEST_DONE, DK_METER } dk_t;
static dk_t       g_dk = DK_NONE;
static lv_obj_t * g_dlg = NULL;         /* the backdrop */
static lv_obj_t * g_dlg_body = NULL;
static lv_obj_t * g_dlg_bar = NULL;
static char       g_del_uuid[48] = "";
static char       g_del_name[64] = "";
static const char * g_del_the = "";   /* "de stekker" / "het apparaat" (the plug / the device) */
static char       g_test_msg[256] = "";

/* STYLEGUIDE 9.5 "Status in a popup": set before dlg_open(), a dot and one coloured line under the title */
static const char * g_dlg_st = NULL;
static uint32_t     g_dlg_st_col = 0;
static void dlg_status(const char * text, uint32_t col) { g_dlg_st = text; g_dlg_st_col = col; }

static void dlg_close(void) {
    if (g_dlg) { lv_obj_t * d = g_dlg; g_dlg = NULL; g_dlg_body = NULL; g_dlg_bar = NULL; lv_obj_del(d); }
    g_dk = DK_NONE;
}
static void on_dlg_close(lv_event_t * e) { (void)e; dlg_close(); }
void open_meters_modal(lv_event_t * e);
static void on_to_meters(lv_event_t * e) { (void)e; dlg_close(); open_meters_modal(NULL); }

/* A popup with a title, a text and one or two buttons (the left one neutral, the right one `rcol`). With one button
 * (right == NULL) it stands in the middle. `bar` adds a progress bar under the text. */
static void dlg_open(dk_t kind, const char * title, const char * body, const char * left, lv_event_cb_t lcb,
                     const char * right, uint32_t rcol, lv_event_cb_t rcb, int bar) {
    dlg_close();
    g_dk = kind;
    lv_obj_t * bd = lv_obj_create(scr_root);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(bd, 0, 0);
    lv_obj_set_style_bg_color(bd, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_60, 0);
    lv_obj_clear_flag(bd, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(bd, LV_OBJ_FLAG_CLICKABLE);          /* taps must not reach the page below */
    ui_page_raise_header(scr_root);                      /* the X of the page still closes it */
    g_dlg = bd;
    lv_obj_t * dlg = lv_obj_create(bd);
    const char * st = g_dlg_st; uint32_t st_col = g_dlg_st_col;
    g_dlg_st = NULL;
    lv_obj_set_size(dlg, SX(600), SY(bar ? 300 : st ? 300 : 280));
    lv_obj_center(dlg);
    lv_obj_set_style_bg_color(dlg, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_color(dlg, lv_color_hex(THEME_ACCENT_BLUE), 0);
    lv_obj_set_style_border_width(dlg, 2, 0);
    lv_obj_set_style_radius(dlg, 14, 0);
    lv_obj_set_style_pad_all(dlg, 0, 0);
    lv_obj_clear_flag(dlg, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * t = lv_label_create(dlg);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_obj_set_width(t, SX(552));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, SX(24), SY(20));
    lv_obj_t * b = lv_label_create(dlg);
    lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(b, SF(16), 0);
    lv_obj_set_width(b, SX(552));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_label_set_text(b, body);
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(24), SY(st ? 100 : 64));
    g_dlg_body = b;
    if (st) {
        lv_obj_t * dot = lv_obj_create(dlg);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 12, 12);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(st_col), 0);
        lv_obj_align(dot, LV_ALIGN_TOP_LEFT, SX(24), SY(70));
        lv_obj_t * sl = lv_label_create(dlg);
        lv_obj_set_style_text_font(sl, SF(18), 0);
        lv_obj_set_style_text_color(sl, lv_color_hex(st_col), 0);
        lv_label_set_text(sl, st);
        lv_obj_align(sl, LV_ALIGN_TOP_LEFT, SX(46), SY(64));
    }
    if (bar) {
        lv_obj_t * br = lv_bar_create(dlg);
        lv_obj_set_size(br, SX(552), SY(10));
        lv_bar_set_range(br, 0, 30);
        lv_bar_set_value(br, 0, LV_ANIM_OFF);
        lv_obj_set_style_bg_color(br, lv_color_hex(0x1e3a5f), 0);
        lv_obj_set_style_bg_color(br, lv_color_hex(UI_AMBER), LV_PART_INDICATOR);
        lv_obj_align(br, LV_ALIGN_BOTTOM_LEFT, SX(24), -SY(90));
        g_dlg_bar = br;
    }
    int one = (right == NULL);
    lv_obj_t * bl = lv_btn_create(dlg);
    lv_obj_set_size(bl, SX(270), SY(UI_FORM_BTN_H));
    lv_obj_align(bl, one ? LV_ALIGN_BOTTOM_MID : LV_ALIGN_BOTTOM_LEFT, one ? 0 : SX(24), -SY(20));
    lv_obj_set_style_bg_color(bl, lv_color_hex(UI_FORM_BTN_SEC), 0);
    lv_obj_add_event_cb(bl, lcb ? lcb : on_dlg_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l1 = lv_label_create(bl);
    lv_obj_set_style_text_color(l1, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), 0);
    lv_label_set_text(l1, left);
    lv_obj_center(l1);
    if (!one) {
        lv_obj_t * br = lv_btn_create(dlg);
        lv_obj_set_size(br, SX(270), SY(UI_FORM_BTN_H));
        lv_obj_align(br, LV_ALIGN_BOTTOM_RIGHT, -SX(24), -SY(20));
        lv_obj_set_style_bg_color(br, lv_color_hex(rcol), 0);
        lv_obj_add_event_cb(br, rcb, LV_EVENT_CLICKED, NULL);
        lv_obj_t * l2 = lv_label_create(br);
        lv_obj_set_style_text_color(l2, lv_color_hex(THEME_TEXT_HI), 0);
        lv_label_set_text(l2, right);
        lv_obj_center(l2);
    }
}

/* ===================================================================== */
/* Event handlers (all UI thread; zwave_* (zwave.h) are lock-guarded)     */
/* ===================================================================== */
static uint32_t g_status_col_next = 0;     /* colour of the next status text (0 = dim) */

/* Where a message goes (STYLEGUIDE, Z-Wave): a message about a row stands in that row ("zojuist aan gezet"), the answer
 * of a button stands under that button, and one without a row or a button stands in the page header, left of the X. */
static lv_obj_t * g_hdr_status = NULL;      /* ui_page_status_create() */
static time_t     g_hdr_until = 0;
static char       g_rowmsg_uuid[48] = "";
static char       g_rowmsg[64] = "";
static time_t     g_rowmsg_until = 0;
static lv_obj_t * g_hint1 = NULL, * g_hint2 = NULL;   /* the small texts under "Verbinding verbeteren" and "Verbinding testen" */
static time_t     g_hint1_until = 0;
#define HINT1_TXT tr("Zoekt de beste route naar elk apparaat.", "Finds the best route to every device.")
#define HINT2_TXT tr("Meet het signaal naar de meteradapter (0 tot 10).", "Measures the signal to the meter adapter (0 to 10).")
static void set_hint(lv_obj_t * l, const char * t, uint32_t col) {
    if (!l) return;
    lv_label_set_text(l, t);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
}
static void hdr_show(const char * text, uint32_t col) {
    if (!g_hdr_status) return;
    ui_page_status_set(g_hdr_status, text, col, 0);
    g_hdr_until = text[0] ? time(NULL) + 8 : 0;
}
static void rowmsg_set(const char * uuid, const char * msg) {
    snprintf(g_rowmsg_uuid, sizeof g_rowmsg_uuid, "%s", uuid);
    snprintf(g_rowmsg, sizeof g_rowmsg, "%s", msg);
    g_rowmsg_until = time(NULL) + 5;
}

/* Aan / Uit: two buttons, the lit one is the state. */
static void style_choice(lv_obj_t * ch, int state) {
    lv_obj_t * a = lv_obj_get_child(ch, 0), * u = lv_obj_get_child(ch, 1);
    lv_obj_set_style_bg_color(a, lv_color_hex(state == 1 ? UI_OK_BG : 0x1e2d44), 0);
    lv_obj_set_style_bg_color(u, lv_color_hex(state == 0 ? UI_BAD_BG : 0x1e2d44), 0);
}
static void set_switch(lv_obj_t * btn, int want) {
    zw_dev_t * d = (zw_dev_t *)lv_obj_get_user_data(btn);
    if (!d) return;
    d->state = want;
    g_switch_settle_until = time(NULL) + 5;
    zwave_switch(d->uuid, d->node_id, want);
    style_choice(lv_obj_get_parent(btn), want);
    rowmsg_set(d->uuid, want ? tr("zojuist aan gezet", "just switched on") : tr("zojuist uit gezet", "just switched off"));
    lv_obj_t * row = lv_obj_get_parent(lv_obj_get_parent(btn));
    lv_obj_t * sub = row ? lv_obj_get_child(row, 1) : NULL;               /* add_row(): 0 = name box, 1 = the kind line */
    if (sub && lv_obj_check_type(sub, &lv_label_class)) {
        lv_label_set_text_fmt(sub, "%s  -  %s", zw_kind(d), g_rowmsg);
        lv_obj_set_style_text_color(sub, lv_color_hex(UI_OK), 0);
    }
    g_poll_ticks = 4;   /* pause polling to let mesh settle */
}
static void on_aan(lv_event_t * e) { set_switch(lv_event_get_target(e), 1); }
static void on_uit(lv_event_t * e) { set_switch(lv_event_get_target(e), 0); }

/* --- rename modal --------------------------------------------------- */
static char       g_rename_uuid[40];
static lv_obj_t * g_rename_ta = NULL;
static lv_obj_t * g_rename_modal = NULL;
static void build_rows(void);

static void rename_close(void) {
    if (g_rename_modal) { lv_obj_del(g_rename_modal); g_rename_modal = NULL; }
    g_rename_ta = NULL;
}
static void on_rename_cancel(lv_event_t * e) { (void)e; rename_close(); }
static void on_rename_save(lv_event_t * e) {
    (void)e;
    if (!g_rename_ta) return;
    /* Strip XML metacharacters so the name is safe inside the action XML. */
    const char * src = lv_textarea_get_text(g_rename_ta);
    char clean[64]; size_t o = 0;
    for (const char * p = src; *p && o + 1 < sizeof clean; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '<' || c == '>' || c == '&' || c == '"' || c == '\'' || c < 0x20)
            continue;
        clean[o++] = (char)c;
    }
    clean[o] = 0;
    zwave_rename(g_rename_uuid, clean);
    zwave_set_custom_name(g_rename_uuid, clean);

    /* Update in-memory list and redraw immediately so the new name appears right away */
    for (int i = 0; i < g_dev_count; i++) {
        if (strcmp(g_dev[i].uuid, g_rename_uuid) == 0) {
            snprintf(g_dev[i].name, sizeof g_dev[i].name, "%s", clean);
            break;
        }
    }
    rowmsg_set(g_rename_uuid, tr("hernoemd", "renamed"));
    build_rows();

    g_poll_ticks = 3;
    rename_close();
}

static void on_rename_kb_event(lv_event_t * e) {
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_READY) {
        on_rename_save(NULL);
    } else if (code == LV_EVENT_CANCEL) {
        rename_close();
    }
}

static void rename_open(zw_dev_t * d) {
    snprintf(g_rename_uuid, sizeof g_rename_uuid, "%s", d->uuid);
    dlg_close();

    g_rename_modal = lv_obj_create(scr_root);
    lv_obj_set_size(g_rename_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_rename_modal, 0, 0);
    lv_obj_set_style_bg_color(g_rename_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_rename_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_rename_modal, 0, 0);
    lv_obj_clear_flag(g_rename_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rename_modal, LV_OBJ_FLAG_CLICKABLE);
    ui_page_raise_header(scr_root);

    lv_obj_t * card = lv_obj_create(g_rename_modal);
    lv_obj_set_size(card, SX(640), SY(182));                  /* its bottom stays above the keyboard on a Toon 1 too */
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, SY(68));          /* under the header (title, subtitle, X), above the keyboard */
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    char lb[64];
    zwave_label(d, lb, sizeof lb);
    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_obj_set_width(t, SX(608));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_label_set_text_fmt(t, tr("%s hernoemen", "Rename %s"), lb);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    g_rename_ta = lv_textarea_create(card);
    lv_textarea_set_one_line(g_rename_ta, true);
    lv_textarea_set_text(g_rename_ta, lb);
    lv_obj_set_size(g_rename_ta, SX(608), SY(46));
    lv_obj_align(g_rename_ta, LV_ALIGN_TOP_MID, 0, SY(38));
    lv_obj_set_style_text_font(g_rename_ta, SF(20), 0);

    /* no "Annuleer": each button says what it does (STYLEGUIDE, rule 8) */
    lv_obj_t * keep = lv_btn_create(card);
    lv_obj_set_size(keep, SX(270), SY(44));
    lv_obj_align(keep, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(keep, lv_color_hex(UI_FORM_BTN_SEC), 0);
    lv_obj_add_event_cb(keep, on_rename_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(keep);
    lv_obj_set_width(cl, SX(246));
    lv_label_set_long_mode(cl, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(cl, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text_fmt(cl, tr("Behoud %s", "Keep %s"), lb);
    lv_obj_center(cl);

    lv_obj_t * save = lv_btn_create(card);
    lv_obj_set_size(save, SX(270), SY(44));
    lv_obj_align(save, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(save, lv_color_hex(UI_OK_BG), 0);
    lv_obj_add_event_cb(save, on_rename_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(save); lv_label_set_text(sl, tr("Nieuwe naam opslaan", "Save new name"));
    lv_obj_center(sl);

    lv_obj_t * kb = lv_keyboard_create(g_rename_modal);
    lv_obj_set_size(kb, LV_HOR_RES, (DISP_VER < 600) ? 220 : 260);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, g_rename_ta);
    lv_obj_add_event_cb(kb, on_rename_kb_event, LV_EVENT_ALL, NULL);
}

static void on_row_rename(lv_event_t * e) { rename_open((zw_dev_t *)lv_event_get_user_data(e)); }

/* --- add a device / link a repeater ---------------------------------- */
static int add_left_s(void) {      /* seconds of the 2 minute pairing window that are left */
    long left = 120 - (long)(time(NULL) - g_admin_t0);
    return left < 0 ? 0 : (int)left;
}
static void add_text(char * out, size_t n, int rep) {
    int s = add_left_s();
    snprintf(out, n, "%s\n%s\n%s %d:%02d.",
        rep ? tr("1. Steek de repeater in een stopcontact binnen 2 meter van de Toon.",
                 "1. Plug the repeater in within 2 metres of the Toon.")
            : tr("1. Zet het nieuwe apparaat in de koppelstand. Meestal druk je een paar keer op zijn knop.",
                 "1. Put the new device in pairing mode. Usually you press its button a few times."),
        rep ? tr("2. Druk een paar keer op de knop van de repeater.", "2. Press the button on the repeater a few times.")
            : tr("2. Wacht tot het hier in de lijst verschijnt.", "2. Wait until it shows up in the list."),
        tr("Dit stopt vanzelf over", "This stops by itself in"), s / 60, s % 60);
}
static void on_add_stop(lv_event_t * e) {
    (void)e;
    if (g_inc_active) { zw_inc(0); g_inc_active = 0; }
    g_rep_link = 0;
    dlg_close();
    snprintf(g_status, sizeof g_status, "%s", tr("Toevoegen gestopt.", "Adding stopped."));
    g_poll_ticks = 0;
}
static void add_open(int rep) {
    if (g_exc_active) { zw_exc(0); g_exc_active = 0; }
    if (!g_inc_active) { g_inc_active = 1; zw_inc(1); }
    g_rep_link = rep;
    char buf[400]; add_text(buf, sizeof buf, rep);
    dlg_open(rep ? DK_REP : DK_ADD, rep ? tr("Repeater koppelen", "Link a repeater") : tr("Nieuw apparaat", "New device"),
             buf, rep ? tr("Stop koppelen", "Stop linking") : tr("Stop toevoegen", "Stop adding"), on_add_stop, NULL, 0, NULL, 0);
    lv_obj_set_style_bg_color(lv_obj_get_child(lv_obj_get_child(g_dlg, 0), -1), lv_color_hex(UI_AMBER_BG), 0);
    g_poll_ticks = 0;
}
static void on_new_device(lv_event_t * e) { (void)e; add_open(0); }
static void on_rep_link(lv_event_t * e)   { (void)e; add_open(1); }

/* "Repeater", or "Repeater 2", ... when that name is taken */
static void repeater_name(char * out, size_t n) {
    for (int k = 1; k < 20; k++) {
        if (k == 1) snprintf(out, n, "Repeater"); else snprintf(out, n, "Repeater %d", k);
        int taken = 0;
        for (int i = 0; i < g_dev_count && !taken; i++) taken = !strcmp(g_dev[i].name, out);
        if (!taken) return;
    }
}

/* --- remove a device: ask, wait for the button on the device, or force ---- */
static void del_fail_open(int stopped);
static void on_del_stop(lv_event_t * e) {
    (void)e;
    if (g_exc_active) { zw_exc(0); g_exc_active = 0; }
    del_fail_open(1);                    /* stopped waiting: the way to force it is right there */
    g_poll_ticks = 0;
}
static void del_text(char * out, size_t n) {
    long left = 30 - (long)(time(NULL) - g_admin_t0);
    if (left < 0) left = 0;
    snprintf(out, n, "%s %s.\n%s %ld s.", tr("Druk nu op de knop van", "Now press the button on"), g_del_the,
             tr("Nog", "Still"), left);
}
static void on_del_start(lv_event_t * e) {
    (void)e;
    if (g_inc_active) { zw_inc(0); g_inc_active = 0; }
    g_exc_active = 1; zw_exc(1);
    char title[96], buf[160];
    snprintf(title, sizeof title, tr("%s verwijderen", "Remove %s"), g_del_name);
    del_text(buf, sizeof buf);
    dlg_open(DK_DEL_WAIT, title, buf, tr("Stop met wachten", "Stop waiting"), on_del_stop, NULL, 0, NULL, 1);
    g_poll_ticks = 0;
}
static void on_force(lv_event_t * e) {
    (void)e;
    if (g_del_uuid[0]) {
        ma_force_remove(g_del_uuid);
        snprintf(g_status, sizeof g_status, tr("%s is geforceerd verwijderd.", "%s was removed by force."), g_del_name);
        g_status_col_next = UI_AMBER;
        zwave_request_list();
    }
    dlg_close();
}
static void del_fail_open(int stopped) {
    char title[96], buf[512];
    snprintf(title, sizeof title, tr("%s verwijderen", "Remove %s"), g_del_name);
    if (!stopped) dlg_status(tr("Niet gelukt", "Failed"), UI_BAD);
    snprintf(buf, sizeof buf, tr("%s Probeer het opnieuw, of verwijder geforceerd.\n"
                                 "Geforceerd: de Toon vergeet %s direct. Reset daarna zelf met de knop erop, anders is opnieuw koppelen niet mogelijk.",
                                 "%s Try again, or remove by force.\n"
                                 "By force: the Toon forgets %s at once. Then reset it yourself with the button on it, or it cannot be paired again."),
             stopped ? tr("Je bent gestopt met wachten.", "You stopped waiting.") : "",
             g_del_the);
    dlg_open(DK_DEL_FAIL, title, buf, tr("Laat staan", "Keep it"), NULL, tr("Forceer verwijderen", "Remove by force"), UI_BAD_BG, on_force, 0);
}
static void row_delete(zw_dev_t * d) {
    char lb[64];
    snprintf(g_del_uuid, sizeof g_del_uuid, "%s", d->uuid);
    snprintf(g_del_name, sizeof g_del_name, "%s", zwave_label(d, lb, sizeof lb));
    g_del_the = d->is_switch ? tr("de stekker", "the plug") : tr("het apparaat", "the device");
    char title[96], buf[300];
    snprintf(title, sizeof title, tr("%s verwijderen?", "Remove %s?"), g_del_name);
    snprintf(buf, sizeof buf, tr("De Toon ontkoppelt %s van het netwerk. Daarna druk je op de knop van %s.",
                                 "The Toon unpairs %s from the network. Then you press the button on %s."), g_del_the, g_del_the);
    dlg_open(DK_DEL_ASK, title, buf, tr("Laat staan", "Keep it"), NULL, tr("Start ontkoppelen", "Start unpairing"), UI_BAD_BG, on_del_start, 0);
}

static void on_row_delete(lv_event_t * e) { row_delete((zw_dev_t *)lv_event_get_user_data(e)); }

/* --- improve and test the connection ---------------------------------- */
static void on_imp_start(lv_event_t * e) {
    (void)e;
    zwave_heal();
    set_hint(g_hint1, tr("Gestart: de routes worden bijgewerkt.", "Started: the routes are being updated."), UI_OK);
    g_hint1_until = time(NULL) + 8;
    dlg_open(DK_IMP_BUSY, tr("Verbinding verbeteren", "Improve connection"),
        tr("De Toon zoekt de beste routes. Dit gaat door op de achtergrond.\nJe kunt dit venster sluiten en verder gaan.",
           "The Toon is looking for the best routes. This goes on in the background.\nYou can close this window and carry on."),
        tr("Sluiten", "Close"), NULL, NULL, 0, NULL, 0);
}
static void on_imp(lv_event_t * e) {
    (void)e;
    dlg_open(DK_IMP_ASK, tr("Verbinding verbeteren", "Improve connection"),
        tr("De Toon zoekt opnieuw de beste route naar elk apparaat. Doe dit na het verplaatsen of koppelen van een apparaat "
           "of repeater. Het duurt een paar minuten. Er gaat niets verloren.",
           "The Toon looks again for the best route to every device. Do this after moving or linking a device or "
           "repeater. It takes a few minutes. Nothing is lost."),
        tr("Nu niet", "Not now"), NULL, tr("Start verbeteren", "Start improving"), UI_OK_BG, on_imp_start, 0);
}
static void on_test_start(lv_event_t * e) {
    (void)e;
    ma_health_t h; ma_get_health(&h);
    if (ma_health_start() != 0) {
        snprintf(g_status, sizeof g_status, "%s", h.busy
            ? tr("Er loopt al een verbindingstest.", "A connection test is already running.")
            : tr("Geen meteradapter gevonden om te testen.", "No meter adapter found to test."));
        dlg_open(DK_TEST_DONE, tr("Verbinding testen", "Test connection"), g_status, tr("Klaar", "Done"), NULL, NULL, 0, NULL, 0);
        return;
    }
    g_health_seq0 = h.seq;
    set_hint(g_hint2, tr("Bezig met testen...", "Testing..."), THEME_TEXT_DIM);
    dlg_open(DK_TEST_BUSY, tr("Verbinding testen", "Test connection"),
        tr("De Toon meet het signaal naar de meteradapter. Dit duurt een paar minuten. Je kunt dit venster sluiten: de "
           "uitkomst komt hier terug.",
           "The Toon measures the signal to the meter adapter. This takes a few minutes. You can close this window: the "
           "result comes back here."),
        tr("Sluiten", "Close"), NULL, NULL, 0, NULL, 0);
}
static void on_test(lv_event_t * e) {
    (void)e;
    dlg_open(DK_TEST_ASK, tr("Verbinding testen", "Test connection"),
        tr("De Toon meet het signaal naar de meteradapter. Het geeft een cijfer van 0 tot 10. De test duurt tot 5 minuten.",
           "The Toon measures the signal to the meter adapter. It gives a score from 0 to 10. The test takes up to 5 minutes."),
        tr("Nu niet", "Not now"), NULL, tr("Start test", "Start test"), UI_OK_BG, on_test_start, 0);
}

/* the test's result: in the status line, and in a popup */
static void health_poll(void) {
    if (g_health_seq0 < 0) return;
    ma_health_t h; ma_get_health(&h);
    if (h.busy || h.seq == g_health_seq0) return;
    g_health_seq0 = -1;
    if (!h.ok)
        snprintf(g_test_msg, sizeof g_test_msg, "%s", tr("De verbindingstest gaf geen uitkomst. Probeer het over een minuut opnieuw.",
                                                         "The connection test gave no result. Try again in a minute."));
    else if (h.health >= MA_HEALTH_GOOD)
        snprintf(g_test_msg, sizeof g_test_msg, tr("Verbinding met de meteradapter: goed (%d van 10).",
                                                   "Connection with the meter adapter: good (%d of 10)."), h.health);
    else
        snprintf(g_test_msg, sizeof g_test_msg, tr("Verbinding met de meteradapter: zwak (%d van 10).\n"
                                                   "Zet de repeater dichter bij de meteradapter of de Toon, tik op Verbinding verbeteren en test opnieuw.",
                                                   "Connection with the meter adapter: weak (%d of 10).\n"
                                                   "Move the repeater closer to the meter adapter or the Toon, tap Improve connection and test again."),
                 h.health);
    if (!h.ok) {
        snprintf(g_status, sizeof g_status, "%s", tr("De test gaf geen uitkomst. Probeer het later.", "The test gave no result. Try again later."));
        g_status_col_next = UI_AMBER;
        set_hint(g_hint2, HINT2_TXT, THEME_TEXT_DIM);
    } else {
        char first[80];
        snprintf(first, sizeof first, h.health >= MA_HEALTH_GOOD ? tr("Goed: %d van 10.", "Good: %d of 10.") : tr("Zwak: %d van 10.", "Weak: %d of 10."), h.health);
        set_hint(g_hint2, first, h.health >= MA_HEALTH_GOOD ? UI_OK : UI_AMBER);
    }
    if (g_dk == DK_NONE || g_dk == DK_TEST_BUSY)
        dlg_open(DK_TEST_DONE, tr("Verbinding testen", "Test connection"), g_test_msg, tr("Klaar", "Done"), NULL, NULL, 0, NULL, 0);
}

/* ===================================================================== */
/* List rendering                                                        */
/* ===================================================================== */
static ui_tabs_t  g_tabs;
static lv_obj_t * rep_box = NULL;        /* the repeaters on the Netwerk tab */

static lv_obj_t * rbtn(lv_obj_t * row, const char * txt, uint32_t col, int w, lv_event_cb_t cb, void * ud, int * xr) {
    lv_obj_t * b = lv_btn_create(row);
    lv_obj_set_size(b, SX(w), SY(UI_FORM_BTN_H));
    lv_obj_align(b, LV_ALIGN_RIGHT_MID, SX(*xr), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    *xr -= w + 8;
    return b;
}

void open_meters_modal(lv_event_t * e);                 /* settings_meters.c: Stroom en gas */
static void open_meteradapters(lv_event_t * e) { (void)e; open_meters_modal(NULL); }

static void add_row(lv_obj_t * list, zw_dev_t * d) {
    lv_obj_t * row = lv_obj_create(list);
    lv_obj_set_size(row, lv_pct(100), SY(70));
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(row, settings.home_light_mode ? 1 : 0, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

    /* the name, and the technical id as a small grey label next to it */
    lv_obj_t * nb = lv_obj_create(row);
    lv_obj_remove_style_all(nb);
    lv_obj_set_size(nb, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(nb, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(nb, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(nb, SX(10), 0);
    lv_obj_align(nb, LV_ALIGN_TOP_LEFT, SX(16), SY(8));
    lv_obj_clear_flag(nb, LV_OBJ_FLAG_CLICKABLE);
    char lb[64];
    lv_obj_t * nm = lv_label_create(nb);
    lv_obj_set_style_text_font(nm, SF(22), 0);
    lv_obj_set_style_text_color(nm, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(nm, LV_LABEL_LONG_DOT);
    lv_obj_set_width(nm, LV_SIZE_CONTENT);
    lv_obj_set_style_max_width(nm, SX(380), 0);
    lv_label_set_text(nm, zwave_label(d, lb, sizeof lb));
    lv_obj_t * chip = lv_label_create(nb);
    lv_obj_set_style_text_font(chip, SF(14), 0);
    lv_obj_set_style_text_color(chip, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_bg_color(chip, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_opa(chip, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(chip, 12, 0);
    lv_obj_set_style_pad_hor(chip, SX(10), 0);
    lv_obj_set_style_pad_ver(chip, SY(2), 0);
    lv_label_set_text_fmt(chip, "ID %d", d->node_id);

    lv_obj_t * sub = lv_label_create(row);
    lv_obj_set_style_text_font(sub, SF(14), 0);
    lv_obj_set_style_text_color(sub, lv_color_hex(THEME_TEXT_DIM), 0);
    if (g_rowmsg_until > time(NULL) && !strcmp(g_rowmsg_uuid, d->uuid)) {
        lv_label_set_text_fmt(sub, "%s  -  %s", zw_kind(d), g_rowmsg);
        lv_obj_set_style_text_color(sub, lv_color_hex(UI_OK), 0);
    } else lv_label_set_text(sub, zw_kind(d));
    lv_obj_align(sub, LV_ALIGN_TOP_LEFT, SX(16), SY(42));

    int x = -12;
    if (d->node_id == 1) {                         /* the controller: nothing to change */
        lv_obj_t * al = lv_label_create(row);
        lv_obj_set_style_text_font(al, SF(14), 0);
        lv_obj_set_style_text_color(al, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(al, tr("altijd aanwezig", "always present"));
        lv_obj_align(al, LV_ALIGN_RIGHT_MID, SX(x), 0);
        return;
    }
    if (zw_is_meter(d)) {                          /* removed in Meetadapters, not here */
        rbtn(row, tr("Stroom en gas...", "Power and gas..."), UI_FORM_BTN_SEC, 190, open_meteradapters, NULL, &x);
    } else {
        lv_obj_t * tb = rbtn(row, LV_SYMBOL_TRASH, UI_BAD_BG, 64, on_row_delete, d, &x);
        lv_obj_set_ext_click_area(tb, SX(4));
    }
    rbtn(row, tr("Hernoem", "Rename"), UI_FORM_BTN_SEC, 130, on_row_rename, d, &x);
    if (d->is_switch) {                            /* Aan | Uit: the lit one is the state */
        x -= 6;
        lv_obj_t * ch = lv_obj_create(row);
        lv_obj_remove_style_all(ch);
        lv_obj_set_size(ch, SX(2 * 84 + 4), SY(UI_FORM_BTN_H));
        lv_obj_align(ch, LV_ALIGN_RIGHT_MID, SX(x), 0);
        lv_obj_clear_flag(ch, LV_OBJ_FLAG_SCROLLABLE);
        for (int k = 0; k < 2; k++) {
            lv_obj_t * b = lv_btn_create(ch);
            lv_obj_set_size(b, SX(84), SY(UI_FORM_BTN_H));
            lv_obj_align(b, LV_ALIGN_LEFT_MID, SX(k * 88), 0);
            lv_obj_set_style_pad_all(b, 0, 0);
            lv_obj_set_user_data(b, d);
            lv_obj_add_event_cb(b, k ? on_uit : on_aan, LV_EVENT_CLICKED, NULL);
            lv_obj_t * l = lv_label_create(b);
            lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
            lv_obj_set_style_text_font(l, SF(18), 0);
            lv_label_set_text(l, k ? tr("Uit", "Off") : tr("Aan", "On"));
            lv_obj_center(l);
        }
        style_choice(ch, d->state);
    }
}

static void empty_note(lv_obj_t * list, const char * text) {
    lv_obj_t * empty = lv_label_create(list);
    lv_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(empty, SF(16), 0);
    lv_obj_set_width(empty, lv_pct(100));
    lv_label_set_long_mode(empty, LV_LABEL_LONG_WRAP);
    lv_label_set_text(empty, text);
}

static void build_rows(void) {
    rep_load();
    lv_obj_clean(list_box);
    if (rep_box) lv_obj_clean(rep_box);
    int nlist = 0, nrep = 0;
    for (int i = 0; i < g_dev_count; i++) {
        zw_dev_t * d = &g_dev[i];
        if (zw_is_repeater(d)) { if (rep_box) { add_row(rep_box, d); nrep++; } }
        else { add_row(list_box, d); nlist++; }
    }
    if (!nlist)
        empty_note(list_box, tr("Geen Z-Wave apparaten gekoppeld. Tik op \"Nieuw apparaat\" en start koppelen op het apparaat.",
                                "No Z-Wave devices paired. Tap \"New device\" and start pairing on the device."));
    if (rep_box && !nrep)
        empty_note(rep_box, tr("Nog geen repeaters gekoppeld.", "No repeaters linked yet."));
    g_rows_built = 1;
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    /* Poll for a pending answer to zwave_request_list (the device list). */
    static zwave_node_t s_nodes[ZWAVE_NODE_MAX];
    int s_n = 0;
    if (zwave_poll_list(s_nodes, ZWAVE_NODE_MAX, &s_n)) {
        if (parse_devices(s_nodes, s_n)) build_rows();
    }

    /* Result of add / remove (ma_admin). */
    {
        ma_admin_t a; ma_get_admin(&a);
        if (g_admin_seq0 >= 0 && a.busy && time(NULL) - g_admin_t0 > 150)
            ma_admin_timeout();                 /* driver never answered */
        if (g_admin_seq0 >= 0 && a.seq != g_admin_seq0 && !a.busy) {
            g_admin_seq0 = -1;
            int was_inc = g_inc_active, was_exc = g_exc_active;
            g_inc_active = g_exc_active = 0;
            g_poll_ticks = 0;
            int was_rep = g_rep_link;
            g_rep_link = 0;
            dk_t dk = g_dk;
            if (was_inc && was_rep && !strcmp(a.status, "added") && a.uuid[0]) {
                /* "Repeater koppelen": name it, and say where it goes (no plug check: it is a repeater) */
                char nm[24];
                repeater_name(nm, sizeof nm);
                zwave_rename(a.uuid, nm);
                rep_remember(a.uuid);
                snprintf(g_status, sizeof g_status, tr("%s is gekoppeld.", "%s is linked."), nm);
                g_status_col_next = UI_OK;
            } else if (was_inc && !strcmp(a.status, "added") && ma_is_meter_type(a.dev_type)) {
                /* a Toon meter adapter: it is set up in Stroom en gas, the popup says so and goes there */
                dlg_status(tr("Gekoppeld", "Linked"), UI_OK);
                dlg_open(DK_METER, tr("Nieuw apparaat", "New device"),
                         tr("Het nieuwe apparaat is een Toon-meteradapter.\nStel nu in welke meters hij uitleest.",
                            "The new device is a Toon meter adapter.\nNow choose which meters it reads."),
                         tr("Later", "Later"), NULL, tr("Naar Stroom en gas", "To Power and gas"), UI_FORM_BTN_DO, on_to_meters, 0);
                dk = DK_NONE;                    /* this popup stays: the line below only closes the add popup */
                zwave_request_list();
            } else if (was_inc && !strcmp(a.status, "added")) {
                snprintf(g_status, sizeof g_status, tr("Toegevoegd: %s.", "Added: %s."), a.dev_type);
                snprintf(g_plug_uuid, sizeof g_plug_uuid, "%s", a.uuid);
                g_plug_deadline = time(NULL) + 45;
                g_plug_tick = 0;
                g_status_col_next = UI_OK;
            } else if (was_exc && !strcmp(a.status, "deleted") && a.uuid[0]) {
                /* what was unpaired: the device asked for, or another one whose button was pressed */
                char other[64]; snprintf(other, sizeof other, "%s", a.dev_type);
                for (int i = 0; i < g_dev_count; i++)
                    if (!strcmp(g_dev[i].uuid, a.uuid)) { zwave_label(&g_dev[i], other, sizeof other); break; }
                if (dk == DK_DEL_WAIT && strcmp(a.uuid, g_del_uuid) != 0) {
                    snprintf(g_status, sizeof g_status, tr("Let op: %s is verwijderd, niet %s.", "Note: %s was removed, not %s."),
                             other, g_del_name);
                    g_status_col_next = UI_AMBER;
                } else {
                    snprintf(g_status, sizeof g_status, tr("%s is verwijderd.", "%s was removed."), other);
                    g_status_col_next = UI_OK;
                }
                zwave_request_list();
            } else if (was_exc && !strcmp(a.status, "deleted")) {
                snprintf(g_status, sizeof g_status, "%s", tr("Er is geen apparaat verwijderd.", "No device was removed."));
                if (dk == DK_DEL_WAIT) { del_fail_open(0); dk = DK_NONE; }
            } else if (was_inc || was_exc) {
                snprintf(g_status, sizeof g_status, tr("Niet gelukt (%s).", "Did not work (%s)."), a.status);
                if (dk == DK_DEL_WAIT) { del_fail_open(0); dk = DK_NONE; }
            }
            if (dk == DK_ADD || dk == DK_REP || dk == DK_DEL_WAIT) dlg_close();   /* done: the popup goes, the line says what happened */
        }
    }
    /* A removal that nobody answered in time (30 s + a margin): the popup offers to force it. */
    if (g_dk == DK_DEL_WAIT && time(NULL) - g_admin_t0 > 33) {
        if (g_exc_active) { zw_exc(0); g_exc_active = 0; }
        del_fail_open(0);
    }
    /* the countdowns of the open popup */
    if (g_dk == DK_DEL_WAIT && g_dlg_body) {
        char buf[160]; del_text(buf, sizeof buf);
        lv_label_set_text(g_dlg_body, buf);
        if (g_dlg_bar) lv_bar_set_value(g_dlg_bar, (int)(time(NULL) - g_admin_t0) > 30 ? 30 : (int)(time(NULL) - g_admin_t0), LV_ANIM_OFF);
    } else if ((g_dk == DK_ADD || g_dk == DK_REP) && g_dlg_body) {
        char buf[400]; add_text(buf, sizeof buf, g_dk == DK_REP);
        lv_label_set_text(g_dlg_body, buf);
    }
    health_poll();                              /* the meter adapter connection test */
    /* A just-added device: once hdrv_zwave lists its electricity counter it
     * is a smart plug -> EnableDevice, so happ_smartplug creates its loggers. */
    if (g_plug_uuid[0] && g_plug_tick-- <= 0) {
        g_plug_tick = 3;
        int r = ma_zwave_is_plug(g_plug_uuid);
        if (r == 1) {
            ma_enable_plug(g_plug_uuid);
            snprintf(g_status, sizeof g_status, "%s", tr("Stekker toegevoegd.", "Plug added."));
            g_status_col_next = UI_OK;
            g_plug_uuid[0] = 0;
        } else if (time(NULL) > g_plug_deadline) {
            fprintf(stderr, "[zwave] %s: no electricity counter, not a smart plug\n", g_plug_uuid);
            snprintf(g_status, sizeof g_status, "%s", tr("Apparaat toegevoegd.", "Device added."));
            g_status_col_next = UI_OK;
            g_plug_uuid[0] = 0;
        }
    }

    /* Periodically ask for the device list (every 4 ticks of 1 s; at once
     * after an action that sets g_poll_ticks = 0). */
    if (g_poll_ticks <= 0) {
        zwave_request_list();
        g_poll_ticks = 3;
    } else {
        g_poll_ticks--;
    }

    /* The page header: a message without a row or button of its own, for 8 seconds. */
    static char shown[192] = "";
    time_t now = time(NULL);
    if (strcmp(shown, g_status) != 0) {
        snprintf(shown, sizeof shown, "%s", g_status);
        uint32_t col = g_status_col_next ? g_status_col_next : THEME_TEXT_DIM;
        g_status_col_next = 0;
        hdr_show(g_status, col);
    }
    if (g_hdr_until && now > g_hdr_until) { hdr_show("", THEME_TEXT_DIM); g_status[0] = 0; shown[0] = 0; }
    if (g_rowmsg_until && now > g_rowmsg_until) { g_rowmsg_until = 0; build_rows(); }       /* the kind line comes back */
    if (g_hint1_until && now > g_hint1_until) { g_hint1_until = 0; set_hint(g_hint1, HINT1_TXT, THEME_TEXT_DIM); }
}

/* ===================================================================== */
/* Screen build                                                          */
/* ===================================================================== */
/* The X: close the popups and leave no inclusion/exclusion window open behind us; then the
 * page closes as usual. */
static int close_hook(void * u) {
    (void)u;
    rename_close();
    dlg_close();
    if (g_inc_active) { zw_inc(0); g_inc_active = 0; }
    if (g_exc_active) { zw_exc(0); g_exc_active = 0; }
    return 0;
}

static void on_scr_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_SCREEN_LOADED) {
        if (refresh_timer) lv_timer_resume(refresh_timer);
        g_poll_ticks = 0;
    } else if (c == LV_EVENT_SCREEN_UNLOADED) {
        if (refresh_timer) lv_timer_pause(refresh_timer);
        g_rows_built = 0;
    }
}

static int scr_light_mode = -1;

/* a button of the Netwerk tab's Verbinding block, with a short text under it */
static lv_obj_t * net_step(lv_obj_t * par, int x, int y, int w, const char * btn, const char * hint, lv_event_cb_t cb) {
    lv_obj_t * b = lv_btn_create(par);
    lv_obj_set_size(b, SX(w), SY(UI_FORM_BTN_H));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_bg_color(b, lv_color_hex(UI_FORM_BTN_SEC), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(theme_text_on(UI_FORM_BTN_SEC)), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, btn);
    lv_obj_center(l);
    lv_obj_t * h = lv_label_create(par);
    lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(h, SF(14), 0);
    lv_obj_set_width(h, SX(w));
    lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
    lv_label_set_text(h, hint);
    lv_obj_align(h, LV_ALIGN_TOP_LEFT, SX(x), SY(y + UI_FORM_BTN_H + 4));
    return h;
}

lv_obj_t * screen_zwave_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) return scr_root;
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; }
    /* Rebuild (light-mode/theme toggle): the old timer must go too, or one
     * more paused timer leaks per toggle. */
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_light_mode = THEME_KEY;
    g_rows_built = 0;
    g_dlg = NULL; g_dlg_body = NULL; g_dlg_bar = NULL; g_dk = DK_NONE;
    g_rename_modal = NULL; g_rename_ta = NULL;
    rep_box = NULL; list_box = NULL; g_hdr_status = NULL; g_hint1 = g_hint2 = NULL; g_hdr_until = 0; g_rowmsg_until = 0; g_hint1_until = 0;

    ui_page_t pg = ui_page_create("Z-Wave", 0);
    scr_root = pg.root;
    ui_page_set_subtitle(&pg, tr("Apparaten toevoegen en verwijderen", "Add and remove devices"));
    g_hdr_status = ui_page_status_create(&pg);
    ui_page_set_on_close(&pg, close_hook, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED,   NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);

    const char * tab_names[2] = { tr("Apparaten", "Devices"), tr("Netwerk", "Network") };
    const int W = 980;
    ui_tabs_create(&g_tabs, scr_root, 22, 70, W, DESIGN_VER - 70 - UI_TABS_OVER - 16, tab_names, 2);

    /* --- tab Apparaten: a heading with "Nieuw apparaat", the status line, the list --- */
    lv_obj_t * p0 = g_tabs.page[0];
    lv_obj_t * hd = lv_label_create(p0);
    lv_obj_set_style_text_color(hd, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(hd, SF(14), 0);
    lv_label_set_text(hd, tr("APPARATEN", "DEVICES"));
    lv_obj_align(hd, LV_ALIGN_TOP_LEFT, SX(6), SY(18));
    lv_obj_t * nb = lv_btn_create(p0);
    lv_obj_set_size(nb, SX(220), SY(UI_FORM_BTN_H));
    lv_obj_align(nb, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(nb, lv_color_hex(UI_OK_BG), 0);
    lv_obj_add_event_cb(nb, on_new_device, LV_EVENT_CLICKED, NULL);
    lv_obj_t * nl = lv_label_create(nb);
    lv_obj_set_style_text_color(nl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(nl, SF(18), 0);
    lv_label_set_text(nl, tr("Nieuw apparaat", "New device"));
    lv_obj_center(nl);

    list_box = lv_obj_create(p0);
    lv_obj_set_size(list_box, SX(W), SY(DESIGN_VER - 70 - UI_TABS_OVER - 16 - 66 - 8));
    lv_obj_align(list_box, LV_ALIGN_TOP_LEFT, 0, SY(66));
    lv_obj_set_style_bg_opa(list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_box, 0, 0);
    lv_obj_set_style_pad_all(list_box, 0, 0);
    lv_obj_set_style_pad_row(list_box, 8, 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_box, LV_SCROLLBAR_MODE_AUTO);

    /* --- tab Netwerk: the repeaters, and the Verbinding block --- */
    ui_form_t f = ui_form_begin(g_tabs.page[1], 0, 0, W);
    ui_form_t g = ui_form_group_begin(&f, 1, tr("Repeaters", "Repeaters"));
    lv_obj_t * rb = lv_btn_create(g.card);
    lv_obj_set_size(rb, SX(220), SY(UI_FORM_BTN_H));
    lv_obj_align(rb, LV_ALIGN_TOP_RIGHT, -SX(UI_FORM_PAD), SY(6));
    lv_obj_set_style_bg_color(rb, lv_color_hex(UI_OK_BG), 0);
    lv_obj_add_event_cb(rb, on_rep_link, LV_EVENT_CLICKED, NULL);
    lv_obj_t * rl = lv_label_create(rb);
    lv_obj_set_style_text_color(rl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(rl, SF(18), 0);
    lv_label_set_text(rl, tr("Repeater koppelen", "Link repeater"));
    lv_obj_center(rl);
    ui_form_space(&g, 22);
    int rx, rw;
    lv_obj_t * rp = ui_form_custom(&g, 1, 2 * 78 - 8, &rx, &rw);
    rep_box = lv_obj_create(rp);
    lv_obj_set_size(rep_box, SX(rw), SY(2 * 78 - 8));
    lv_obj_align(rep_box, LV_ALIGN_TOP_LEFT, SX(rx), SY(g.y));
    lv_obj_set_style_bg_opa(rep_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(rep_box, 0, 0);
    lv_obj_set_style_pad_all(rep_box, 0, 0);
    lv_obj_set_style_pad_row(rep_box, 8, 0);
    lv_obj_set_flex_flow(rep_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(rep_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(rep_box, LV_SCROLLBAR_MODE_AUTO);
    ui_form_group_end(&g);

    ui_form_t v = ui_form_group_begin(&f, 1, tr("Verbinding", "Connection"));
    ui_form_note(&v, tr("Na het koppelen of verplaatsen van een apparaat: eerst verbeteren, dan testen.",
                        "After linking or moving a device: first improve, then test."));
    int vx, vw;
    lv_obj_t * vp = ui_form_custom(&v, 1, UI_FORM_BTN_H + 4 + 36, &vx, &vw);
    int bw = (vw - 40) / 2;
    lv_obj_t * arrow = lv_label_create(vp);
    lv_obj_set_style_text_color(arrow, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(arrow, SF(22), 0);
    lv_label_set_text(arrow, LV_SYMBOL_RIGHT);
    lv_obj_align(arrow, LV_ALIGN_TOP_LEFT, SX(vx + bw + 10), SY(v.y + 12));
    g_hint1 = net_step(vp, vx, v.y, bw, tr("1  Verbinding verbeteren", "1  Improve connection"), HINT1_TXT, on_imp);
    g_hint2 = net_step(vp, vx + bw + 40, v.y, bw, tr("2  Verbinding testen", "2  Test connection"), HINT2_TXT, on_test);
    ui_form_group_end(&v);
    ui_form_end(&f);

    build_rows();

    refresh_timer = lv_timer_create(refresh_cb, 1000, NULL);
    return scr_root;
}


/* ---- master↔slave bridge -------------------------------------------------
 * The Toon's controller talks Z-Wave over BoxTalk on the master. On the WASM
 * slave we don't have a controller at all; the master serialises its current
 * g_dev[] into the SSE frame and the slave applies it here so the admin
 * screen's list view (build_rows() → g_dev) shows the same nodes. */
int zwave_dev_count(void) { return g_dev_count; }
/* ---- own and master switches (client mode) -------------------------------
 * On a Toon, g_dev[] is this Toon's own controller (hdrv_zwave on 127.0.0.1,
 * also in client mode). In client mode the master's list comes in with its
 * state frames (client_link.c) and lives in g_rdev[]: the tiles list this
 * Toon's switches first, then the master's. A master switch is switched
 * through the master (POST /api/zwave/switch); this Toon's controller does
 * not know it. The web build has no controller: there the master's list is
 * g_dev[] itself, as before. */
#ifdef WASM_BUILD
#define ZW_SPLIT 0
#else
#define ZW_SPLIT 1
#endif
static zw_dev_t g_rdev[MAX_ZW_DEV];
static int      g_rdev_count = 0;
/* a master switch just switched here: its old state may still come in with
 * the next frames, so keep the new one for a few seconds */
static char     g_rsettle_uuid[40];
static int      g_rsettle_state;
static time_t   g_rsettle_until;

static int zw_rcount(void) { return (ZW_SPLIT && settings.client_mode) ? g_rdev_count : 0; }

/* Load the own list when it is empty, at most every 30 s: a client without
 * Z-Wave devices of its own keeps an empty list while the master's switches
 * are listed, and the tiles ask every second. */
static void zw_lazy_poll(void) {
    static time_t last;
    time_t now = time(NULL);
    if (g_dev_count > 0 || (last && now - last < 30 && now >= last)) return;
    last = now;
    zwave_poll();
}

/* The idx-th switch: this Toon's first, then the master's. */
static zw_dev_t * zw_switch_at(int idx) {
    if (idx < 0) return NULL;
    int seen = 0;
    for (int i = 0; i < g_dev_count; i++)
        if (g_dev[i].is_switch && seen++ == idx) return &g_dev[i];
    for (int i = 0; i < zw_rcount(); i++)
        if (g_rdev[i].is_switch && seen++ == idx) return &g_rdev[i];
    return NULL;
}

static void zw_switch(zw_dev_t * d, int on) {
    d->state = on ? 1 : 0;
    if (d->remote) {
        snprintf(g_rsettle_uuid, sizeof g_rsettle_uuid, "%s", d->uuid);
        g_rsettle_state = d->state;
        g_rsettle_until = time(NULL) + 6;
        extern int client_link_zwave_set(const char * uuid, int on);
        client_link_zwave_set(d->uuid, on);
    } else {
        g_switch_settle_until = time(NULL) + 5;
        zwave_switch(d->uuid, d->node_id, on ? 1 : 0);
    }
}

/* Switch count of the current lists without polling (zwave_get_switch polls
 * when the own list is empty — too costly for a per-tick check). */
int zwave_switch_count_cached(void) {
    int c = 0;
    for (int i = 0; i < g_dev_count; i++) if (g_dev[i].is_switch) c++;
    for (int i = 0; i < zw_rcount(); i++) if (g_rdev[i].is_switch) c++;
    return c;
}
int zwave_dev_at(int i, zwave_dev_t * out) {
    if (!out || i < 0 || i >= g_dev_count) return 0;
    *out = g_dev[i];
    return 1;
}

int zwave_get_switch(int idx, zwave_dev_t * out) {
    if (!out || idx < 0) return 0;
    zw_lazy_poll();
    zw_dev_t * d = zw_switch_at(idx);
    if (!d) return 0;
    *out = *d;
    return 1;
}

int zwave_toggle_switch(int idx) {
    if (idx < 0) return 0;
    zw_lazy_poll();
    zw_dev_t * d = zw_switch_at(idx);
    if (!d) return 0;
    zw_switch(d, d->state == 1 ? 0 : 1);
    return 1;
}

/* Switch the Z-Wave switch with this uuid on or off (schedules: by uuid, not
 * by list position, which changes when plugs are added). 1 = found. */
int zwave_set_switch_uuid(const char * uuid, int on) {
    if (!uuid || !uuid[0]) return 0;
    zw_lazy_poll();
    for (int idx = 0; ; idx++) {
        zw_dev_t * d = zw_switch_at(idx);
        if (!d) return 0;
        if (strcmp(d->uuid, uuid)) continue;
        zw_switch(d, on);
        return 1;
    }
}

void zwave_set_devices_from_remote(int n, const zwave_dev_t * src) {
    if (n < 0) n = 0;
    if (n > MAX_ZW_DEV) n = MAX_ZW_DEV;
    if (!ZW_SPLIT) {                       /* web build: the master's list is the list */
        for (int i = 0; i < n; i++) g_dev[i] = src[i];
        g_dev_count = n;
        return;
    }
    int settle = time(NULL) < g_rsettle_until;
    int sw = 0;
    for (int i = 0; i < n; i++) {
        g_rdev[i] = src[i];
        g_rdev[i].remote = 1;
        if (settle && !strcmp(g_rdev[i].uuid, g_rsettle_uuid)) g_rdev[i].state = g_rsettle_state;
        if (g_rdev[i].is_switch) sw++;
    }
    static int last_n = -1, last_sw = -1;
    if (n != last_n || sw != last_sw) {
        fprintf(stderr, "[zwave] master list: %d devices, %d switches\n", n, sw);
        last_n = n; last_sw = sw;
    }
    g_rdev_count = n;
}

#ifdef SIM
/* Sim: this Toon's own list (SIM_ZWAVE), as hdrv_zwave would give it. */
void zwave_sim_set_local(int n, const zwave_dev_t * src) {
    if (n < 0) n = 0;
    if (n > MAX_ZW_DEV) n = MAX_ZW_DEV;
    for (int i = 0; i < n; i++) g_dev[i] = src[i];
    g_dev_count = n;
}
#endif

#ifdef SIM
/* Sim: the Z-Wave screen with its Repeater window open. */
static lv_obj_t * ft_btn(lv_obj_t * root, const char * text, int nth);
lv_obj_t * screen_zwave_sim_dlg(void) {      /* SIM_ZW_TAB=0|1, SIM_ZW_DLG=add|rep|del_ask|del_wait|del_fail|imp_ask|imp_busy|test_ask|test_busy|test_done|rename */
    lv_obj_t * s = screen_zwave_create();
    const char * tb = getenv("SIM_ZW_TAB"), * k = getenv("SIM_ZW_DLG");
    if (tb) ui_tabs_select(&g_tabs, atoi(tb));
    if (!k) return s;
    zw_dev_t * w = NULL;
    for (int i = 0; i < g_dev_count; i++) if (g_dev[i].node_id == 5) w = &g_dev[i];
    if (!strcmp(k, "add")) add_open(0);
    else if (!strcmp(k, "rep")) add_open(1);
    else if (w && !strcmp(k, "del_ask")) row_delete(w);
    else if (w && !strcmp(k, "del_wait")) { row_delete(w); on_del_start(NULL); g_admin_t0 -= 3; }
    else if (w && !strcmp(k, "del_fail")) { row_delete(w); del_fail_open(0); }
    else if (w && !strcmp(k, "rename")) rename_open(w);
    else if (w && !strcmp(k, "msg_row")) { lv_obj_t * u = ft_btn(list_box, tr("Uit", "Off"), 0); if (u) lv_event_send(u, LV_EVENT_CLICKED, NULL); }
    else if (!strcmp(k, "msg_hdr")) hdr_show(tr("Wasmachine is verwijderd.", "Washing machine was removed."), UI_OK);
    else if (!strcmp(k, "msg_test")) { set_hint(g_hint2, tr("Goed: 7 van 10.", "Good: 7 of 10."), UI_OK); }
    else if (!strcmp(k, "imp_ask")) on_imp(NULL);
    else if (!strcmp(k, "imp_busy")) on_imp_start(NULL);
    else if (!strcmp(k, "test_ask")) on_test(NULL);
    else if (!strcmp(k, "test_busy")) on_test_start(NULL);
    else if (!strcmp(k, "test_done")) {
        snprintf(g_test_msg, sizeof g_test_msg, "%s", tr("Verbinding met de meteradapter: goed (7 van 10).", "Connection with the meter adapter: good (7 of 10)."));
        dlg_open(DK_TEST_DONE, tr("Verbinding testen", "Test connection"), g_test_msg, tr("Klaar", "Done"), NULL, NULL, 0, NULL, 0);
    }
    return s;
}
lv_obj_t * screen_zwave_sim_repeater(void) {
    lv_obj_t * s = screen_zwave_create();
    ui_tabs_select(&g_tabs, 1);
    return s;
}
#endif

#ifdef SIM
/* ---- self-test (sim `zwavetest`, in CI): the list, the popups, Aan/Uit and the removal flow ---------------- */
static lv_obj_t * ft_find(lv_obj_t * o, const char * text, int * nth) {
    uint32_t n = lv_obj_get_child_cnt(o);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * c = lv_obj_get_child(o, (int32_t)i);
        if (lv_obj_check_type(c, &lv_label_class) && !strcmp(lv_label_get_text(c), text)) {
            if (nth && (*nth)-- > 0) continue;
            return o;
        }
        lv_obj_t * r = ft_find(c, text, nth);
        if (r) return r;
    }
    return NULL;
}
static lv_obj_t * ft_btn(lv_obj_t * root, const char * text, int nth) {
    int k = nth;
    return ft_find(root, text, &k);
}
static int ft_count(lv_obj_t * root, const char * text) {
    int c = 0;
    for (;;) { int k = c; lv_obj_t * b = ft_find(root, text, &k); if (!b) break; c++; }
    return c;
}
int screen_zwave_selftest(void (*pump)(int), void (*tap)(int, int)) {
    int fail = 0;
#define ZT(c, m) do { int ok_ = (c); printf("[zwavetest] %s %s\n", ok_ ? "ok  " : "FAIL", m); if (!ok_) fail++; } while (0)
    {
        static const struct { const char * u, * n, * ty; int id, sw; } D[] = {
            { "u1", "Toon (controller)", "CONTROLLER", 1, 0 }, { "u7", "Meteradapter", "HAE_METER_v2", 7, 0 },
            { "u5", "Wasmachine", "NAS_WR01Z", 5, 1 }, { "u6", "Tv-hoek", "NAS_WR01Z", 6, 1 },
            { "u9", "Repeater", "REPEATER_X", 9, 0 }, { "u10", "Repeater 2", "REPEATER_X", 10, 0 } };
        zwave_dev_t zd[6];
        memset(zd, 0, sizeof zd);
        for (int i = 0; i < 6; i++) {
            snprintf(zd[i].uuid, sizeof zd[i].uuid, "%s", D[i].u); snprintf(zd[i].name, sizeof zd[i].name, "%s", D[i].n);
            snprintf(zd[i].type, sizeof zd[i].type, "%s", D[i].ty); zd[i].node_id = D[i].id; zd[i].is_switch = D[i].sw; zd[i].state = 1;
        }
        zwave_sim_set_local(6, zd);
    }
    screen_zwave_create();
    lv_scr_load(scr_root);
    pump(30);
    build_rows();
    pump(10);
    ZT(lv_obj_get_child_cnt(list_box) == 4, "Apparaten: the controller, the meter adapter and 2 plugs, no repeaters");
    ZT(rep_box && lv_obj_get_child_cnt(rep_box) == 2, "Netwerk: the 2 repeaters");
    ZT(ft_count(list_box, LV_SYMBOL_TRASH) == 2, "a bin on the plugs only (not on the controller or the meter adapter)");
    ZT(ft_btn(list_box, "Stroom en gas...", 0) != NULL || ft_btn(list_box, "Power and gas...", 0) != NULL, "the meter adapter has Stroom en gas... instead of a bin");
    ZT(ft_btn(scr_root, "Nieuw apparaat", 0) != NULL || ft_btn(scr_root, "New device", 0) != NULL, "the button Nieuw apparaat is on the page");

    /* Aan / Uit */
    zw_dev_t * w = NULL;
    for (int i = 0; i < g_dev_count; i++) if (g_dev[i].is_switch) { w = &g_dev[i]; break; }
    if (w) {
        lv_obj_t * uit = ft_btn(list_box, tr("Uit", "Off"), 0), * aan = ft_btn(list_box, tr("Aan", "On"), 0);
        if (uit && aan) {
            lv_event_send(uit, LV_EVENT_CLICKED, NULL); pump(5);
            ZT(w->state == 0, "Uit: the plug is off");
            {
                lv_obj_t * row = lv_obj_get_parent(lv_obj_get_parent(uit));
                lv_obj_t * sub = lv_obj_get_child(row, 1);
                const char * tx = sub ? lv_label_get_text(sub) : "";
                ZT(strstr(tx, "zojuist") || strstr(tx, "just"), "Uit: the message stands in the row of the plug");
                ZT(g_status[0] == 0, "Uit: nothing in the page header");
            }
            lv_event_send(aan, LV_EVENT_CLICKED, NULL); pump(5);
            ZT(w->state == 1, "Aan: the plug is on");
        } else ZT(0, "Aan and Uit buttons found");
    }

    /* removal: ask, stay, start, stop, fail, force */
    lv_obj_t * bin = ft_btn(list_box, LV_SYMBOL_TRASH, 0);
    ZT(bin != NULL, "a bin to tap");
    if (bin) {
        lv_event_send(bin, LV_EVENT_CLICKED, NULL); pump(5);
        ZT(g_dk == DK_DEL_ASK, "the bin asks first (nothing is removed yet)");
        ZT(!g_exc_active, "asking does not start unpairing");
        /* the popup swallows taps: a tap on the Aan/Uit of the last plug (outside the popup, under its backdrop) changes nothing */
        zw_dev_t * w2 = NULL;
        for (int i = 0; i < g_dev_count; i++) if (g_dev[i].is_switch) w2 = &g_dev[i];
        lv_obj_t * uit2 = ft_btn(list_box, tr("Uit", "Off"), 1);
        if (w2 && w2 != w && uit2) {
            lv_area_t a; lv_obj_get_coords(uit2, &a);
            int st = w2->state;
            tap((a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2); pump(10);
            ZT(w2->state == st && g_dk == DK_DEL_ASK, "a tap on the page under the popup does nothing");
        } else ZT(0, "a second plug to tap under the popup");
        lv_obj_t * stay = ft_btn(g_dlg, tr("Laat staan", "Keep it"), 0);
        ZT(stay != NULL, "Laat staan is a button");
        if (stay) { lv_event_send(stay, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(g_dk == DK_NONE && !g_exc_active, "Laat staan closes it, nothing started");
        lv_event_send(bin, LV_EVENT_CLICKED, NULL); pump(5);
        lv_obj_t * go = ft_btn(g_dlg, tr("Start ontkoppelen", "Start unpairing"), 0);
        if (go) { lv_event_send(go, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(g_dk == DK_DEL_WAIT && g_exc_active, "Start ontkoppelen: waits for the button on the plug");
        ZT(ft_btn(g_dlg, tr("Forceer verwijderen", "Remove by force"), 0) == NULL, "no force button while waiting");
        lv_obj_t * stop = ft_btn(g_dlg, tr("Stop met wachten", "Stop waiting"), 0);
        if (stop) { lv_event_send(stop, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(!g_exc_active, "Stop met wachten: nothing waits any more");
        ZT(g_dk == DK_DEL_FAIL && ft_btn(g_dlg, tr("Forceer verwijderen", "Remove by force"), 0) != NULL,
           "Stop met wachten: at once the popup with Forceer verwijderen (no 30 s to wait)");
        dlg_close();
        del_fail_open(0); pump(5);
        ZT(g_dk == DK_DEL_FAIL && ft_btn(g_dlg, tr("Forceer verwijderen", "Remove by force"), 0) != NULL, "after a failure: Forceer verwijderen");
        dlg_close();
    }

    /* adding */
    lv_obj_t * nb = ft_btn(scr_root, tr("Nieuw apparaat", "New device"), 0);
    if (nb) {
        lv_event_send(nb, LV_EVENT_CLICKED, NULL); pump(5);
        ZT(g_dk == DK_ADD && g_inc_active, "Nieuw apparaat: a popup, pairing runs");
        lv_obj_t * st = ft_btn(g_dlg, tr("Stop toevoegen", "Stop adding"), 0);
        if (st) { lv_event_send(st, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(g_dk == DK_NONE && !g_inc_active, "Stop toevoegen: it stops");
    }

    /* the Netwerk tab */
    ui_tabs_select(&g_tabs, 1); pump(5);
    ZT(g_hint2 && !strstr(lv_label_get_text(g_hint2), "Goed") && !strstr(lv_label_get_text(g_hint2), "Good"), "the test has no result yet under its button");
    lv_obj_t * rl = ft_btn(scr_root, tr("Repeater koppelen", "Link repeater"), 0);
    if (rl) {
        lv_event_send(rl, LV_EVENT_CLICKED, NULL); pump(5);
        ZT(g_dk == DK_REP && g_inc_active && g_rep_link, "Repeater koppelen: a popup, pairing runs as a repeater");
        lv_obj_t * st = ft_btn(g_dlg, tr("Stop koppelen", "Stop linking"), 0);
        if (st) { lv_event_send(st, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(g_dk == DK_NONE && !g_inc_active && !g_rep_link, "Stop koppelen: it stops");
    } else ZT(0, "Repeater koppelen found");
    lv_obj_t * vb = ft_btn(scr_root, tr("1  Verbinding verbeteren", "1  Improve connection"), 0);
    if (vb) {
        lv_event_send(vb, LV_EVENT_CLICKED, NULL); pump(5);
        ZT(g_dk == DK_IMP_ASK, "Verbinding verbeteren asks first");
        lv_obj_t * no = ft_btn(g_dlg, tr("Nu niet", "Not now"), 0);
        if (no) { lv_event_send(no, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(g_dk == DK_NONE, "Nu niet: closed, nothing started");
    } else ZT(0, "Verbinding verbeteren found");
    lv_obj_t * vt = ft_btn(scr_root, tr("2  Verbinding testen", "2  Test connection"), 0);
    if (vt) {
        lv_event_send(vt, LV_EVENT_CLICKED, NULL); pump(5);
        ZT(g_dk == DK_TEST_ASK, "Verbinding testen asks first");
        lv_obj_t * no = ft_btn(g_dlg, tr("Nu niet", "Not now"), 0);
        if (no) { lv_event_send(no, LV_EVENT_CLICKED, NULL); pump(5); }
        ZT(g_dk == DK_NONE && g_health_seq0 < 0, "Nu niet: closed, no test started");
    } else ZT(0, "Verbinding testen found");

    /* rename: no "Annuleer" */
    ui_tabs_select(&g_tabs, 0); pump(5);
    if (w) {
        rename_open(w); pump(5);
        ZT(g_rename_modal && ft_btn(g_rename_modal, "Annuleer", 0) == NULL && ft_btn(g_rename_modal, "Cancel", 0) == NULL, "rename has no Annuleer button");
        rename_close();
    }
    dlg_close();
#undef ZT
    printf("[zwavetest] %s\n", fail ? "FAILED" : "all ok");
    return fail ? 1 : 0;
}
#endif
