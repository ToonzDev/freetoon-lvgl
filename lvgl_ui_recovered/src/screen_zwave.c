/*
 * Z-Wave management screen — Settings -> Z-Wave.
 *
 * Talks to the Toon's Z-Wave network through zwave.h (backlog #121 step A:
 * zwave_eneco.c on hdrv_zwave, or zwave_own.c on FreeToon's own driver,
 * always on ReToon): the device list (zwave_request_list,
 * polled with zwave_poll_list in the refresh timer), switch states and watts
 * (zwave_read_status), switch / rename / heal. Add and remove go through
 * ma_admin.c. Actions are fire-and-forget on the UI thread (lock-guarded).
 *
 * "Enable control" gates the write actions and is a pure toonui setting
 * (settings.enable_zwave) — we do NOT poke the stock supportControl flag or
 * restart the driver; reads work regardless and the API responds either way.
 */
#include "screens.h"
#include "strutil.h"
#include "display.h"
#include "i18n.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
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
static lv_obj_t * lbl_ctrl      = NULL;
static lv_obj_t * lbl_status    = NULL;
static lv_obj_t * list_box      = NULL;
static lv_obj_t * sw_enable     = NULL;
static lv_obj_t * bar_actions   = NULL;
static lv_obj_t * btn_inc_lbl   = NULL;   /* "+ Add device" / "Stop" */
static lv_obj_t * btn_exc_lbl   = NULL;
static lv_timer_t * refresh_timer = NULL;
static void build_rows(void);

static zw_dev_t g_dev[MAX_ZW_DEV];
static int      g_dev_count = 0;
static int      g_inc_active = 0;
static int      g_exc_active = 0;
static int      g_rep_link = 0;      /* the running inclusion is "Repeater koppelen" (see the repeater part) */
static int      g_health_seq0 = -1;  /* a meter adapter connection test runs (its seq before) */
static lv_obj_t * g_rep_modal = NULL; /* the Repeater window */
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
/* Event handlers (all UI thread; zwave_* (zwave.h) are lock-guarded)     */
/* ===================================================================== */
static void on_switch_toggled(lv_event_t * e) {
    zw_dev_t * d = (zw_dev_t *)lv_event_get_user_data(e);
    lv_obj_t * sw = lv_event_get_target(e);
    int want = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    d->state = want;
    g_switch_settle_until = time(NULL) + 5;
    zwave_switch(d->uuid, d->node_id, want);
    char lb[64];
    snprintf(g_status, sizeof g_status, "%s -> %s", zwave_label(d, lb, sizeof lb), want ? tr("aan", "on") : tr("uit", "off"));
    if (lbl_status) lv_label_set_text(lbl_status, g_status);
    g_poll_ticks = 4;   /* pause polling to let mesh settle */
}

/* --- rename modal --------------------------------------------------- */
static char       g_rename_uuid[40];
static lv_obj_t * g_rename_ta = NULL;
static lv_obj_t * g_rename_modal = NULL;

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
    build_rows();

    snprintf(g_status, sizeof g_status, tr("Hernoemd naar %s", "Renamed to %s"), clean);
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

static void on_row_rename(lv_event_t * e) {
    zw_dev_t * d = (zw_dev_t *)lv_event_get_user_data(e);
    snprintf(g_rename_uuid, sizeof g_rename_uuid, "%s", d->uuid);

    g_rename_modal = lv_obj_create(scr_root);
    lv_obj_set_size(g_rename_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_rename_modal, 0, 0);
    lv_obj_set_style_bg_color(g_rename_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_rename_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_rename_modal, 0, 0);
    lv_obj_clear_flag(g_rename_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rename_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_rename_modal, on_rename_cancel, LV_EVENT_CLICKED, NULL);

    lv_obj_t * card = lv_obj_create(g_rename_modal);
    lv_obj_set_size(card, SX(640), SY(200));
    lv_obj_align(card, LV_ALIGN_TOP_MID, 0, SY(24));
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_label_set_text(t, tr("Apparaat hernoemen", "Rename device"));
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    g_rename_ta = lv_textarea_create(card);
    lv_textarea_set_one_line(g_rename_ta, true);
    char lb[64];
    lv_textarea_set_text(g_rename_ta, zwave_label(d, lb, sizeof lb));
    lv_obj_set_size(g_rename_ta, SX(608), SY(46));
    lv_obj_align(g_rename_ta, LV_ALIGN_TOP_MID, 0, SY(38));
    lv_obj_set_style_text_font(g_rename_ta, SF(20), 0);

    lv_obj_t * cancel = lv_btn_create(card);
    lv_obj_set_size(cancel, SX(130), SY(42));
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(THEME_OFF), 0);
    lv_obj_add_event_cb(cancel, on_rename_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(cancel); lv_label_set_text(cl, tr("Annuleer", "Cancel"));
    lv_obj_center(cl);

    lv_obj_t * save = lv_btn_create(card);
    lv_obj_set_size(save, SX(130), SY(42));
    lv_obj_align(save, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(save, lv_color_hex(UI_OK_BG), 0);
    lv_obj_add_event_cb(save, on_rename_save, LV_EVENT_CLICKED, NULL);
    lv_obj_t * sl = lv_label_create(save); lv_label_set_text(sl, tr("Opslaan", "Save"));
    lv_obj_center(sl);

    lv_obj_t * kb = lv_keyboard_create(g_rename_modal);
    lv_obj_set_size(kb, LV_HOR_RES, (DISP_VER < 600) ? 220 : 260);
    lv_obj_align(kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_textarea(kb, g_rename_ta);
    lv_obj_add_event_cb(kb, on_rename_kb_event, LV_EVENT_ALL, NULL);
}

/* --- delete modal --------------------------------------------------- */
static char       g_delete_uuid[48] = "";
static lv_obj_t * g_delete_modal = NULL;

static void delete_close(void) {
    if (g_delete_modal) { lv_obj_del(g_delete_modal); g_delete_modal = NULL; }
    g_delete_uuid[0] = 0;
}
static void on_delete_cancel(lv_event_t * e) { (void)e; delete_close(); }
static void on_delete_confirm(lv_event_t * e) {
    (void)e;
    if (g_delete_uuid[0]) {
        ma_force_remove(g_delete_uuid);
        snprintf(g_status, sizeof g_status, "%s", tr("Apparaat verwijderd.", "Device removed."));
        zwave_request_list();
    }
    delete_close();
}

static void on_row_delete(lv_event_t * e) {
    zw_dev_t * d = (zw_dev_t *)lv_event_get_user_data(e);
    snprintf(g_delete_uuid, sizeof g_delete_uuid, "%s", d->uuid);

    g_delete_modal = lv_obj_create(scr_root);
    lv_obj_set_size(g_delete_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_delete_modal, 0, 0);
    lv_obj_set_style_bg_color(g_delete_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_delete_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_delete_modal, 0, 0);
    lv_obj_clear_flag(g_delete_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_delete_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_delete_modal, on_delete_cancel, LV_EVENT_CLICKED, NULL);

    lv_obj_t * card = lv_obj_create(g_delete_modal);
    lv_obj_set_size(card, SX(560), SY(230));
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(16), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(20), 0);
    lv_label_set_text_fmt(t, tr("Geforceerd \"%s\" verwijderen?", "Force remove \"%s\"?"), d->name[0] ? d->name : d->type);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * warn = lv_label_create(card);
    lv_obj_set_style_text_color(warn, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(warn, SF(15), 0);
    lv_label_set_long_mode(warn, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(warn, SX(528));
    lv_label_set_text(warn, tr(
        "Dit verwijdert het apparaat direct uit de Toon-database zonder radiocommunicatie. "
        "Gebruik dit alleen als normaal ontkoppelen via \"- Verwijderen\" mislukt.\n"
        "Als het apparaat nog actief is, dient u het daarna handmatig via de knop op de stekker te resetten.",
        "This deletes the device from the Toon database without radio exclusion. "
        "Only use this if normal removal via \"- Remove\" fails.\n"
        "If the device is still active, you will need to manually factory reset it using its physical button."));
    lv_obj_align(warn, LV_ALIGN_TOP_LEFT, 0, SY(32));

    lv_obj_t * cancel = lv_btn_create(card);
    lv_obj_set_size(cancel, SX(130), SY(42));
    lv_obj_align(cancel, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(THEME_OFF), 0);
    lv_obj_add_event_cb(cancel, on_delete_cancel, LV_EVENT_CLICKED, NULL);
    lv_obj_t * cl = lv_label_create(cancel); lv_label_set_text(cl, tr("Annuleer", "Cancel"));
    lv_obj_center(cl);

    lv_obj_t * del = lv_btn_create(card);
    lv_obj_set_size(del, SX(170), SY(42));
    lv_obj_align(del, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    lv_obj_set_style_bg_color(del, lv_color_hex(UI_BAD_BG), 0);
    lv_obj_add_event_cb(del, on_delete_confirm, LV_EVENT_CLICKED, NULL);
    lv_obj_t * dl = lv_label_create(del); lv_label_set_text(dl, tr("Forceer verwijder", "Force remove"));
    lv_obj_center(dl);
}

static void on_include(lv_event_t * e) {
    (void)e;
    if (g_exc_active) { zw_exc(0); g_exc_active = 0; }
    g_inc_active = !g_inc_active;
    g_rep_link = 0;                     /* a plain add, not "Repeater koppelen" */
    zw_inc(g_inc_active);
    snprintf(g_status, sizeof g_status, "%s", g_inc_active
        ? tr("Toevoegen actief - start koppelen op het apparaat (stopt vanzelf na 2 min).",
             "Inclusion active - trigger pairing on the device (auto-stops in 2 min).")
        : tr("Toevoegen gestopt.", "Inclusion stopped."));
    g_poll_ticks = 0;
}
static void on_exclude(lv_event_t * e) {
    (void)e;
    if (g_inc_active) { zw_inc(0); g_inc_active = 0; }
    g_exc_active = !g_exc_active;
    zw_exc(g_exc_active);
    snprintf(g_status, sizeof g_status, "%s", g_exc_active
        ? tr("Verwijderen actief - start ontkoppelen op het apparaat (stopt vanzelf na 30 s).",
             "Removal active - trigger exclusion on the device (auto-stops in 30 s).")
        : tr("Verwijderen gestopt.", "Removal stopped."));
    g_poll_ticks = 0;
}
static void on_heal(lv_event_t * e) {
    (void)e;
    zwave_heal();
    snprintf(g_status, sizeof g_status, "%s", tr("Herstel aangevraagd - routering wordt op de achtergrond bijgewerkt.", "Heal requested - routing update runs in the background."));
}

/* --- repeater ---------------------------------------------------------
 * As the stock "Repeater koppelen" (eMetersSettings): a normal inclusion, with the repeater
 * plugged in within 2 m of the Toon; any device that is added counts. It then gets the name
 * "Repeater" and is placed between the Toon and the meter adapter. Nothing else is needed for
 * it: the Z-Wave controller routes over it by itself (a heal refreshes the routes). Then the
 * meter adapter's connection is tested (ma_health_start, stock scale 0..10, good from 3). */

/* "Repeater", or "Repeater 2", ... when that name is taken */
static void repeater_name(char * out, size_t n) {
    for (int k = 1; k < 20; k++) {
        if (k == 1) snprintf(out, n, "Repeater"); else snprintf(out, n, "Repeater %d", k);
        int taken = 0;
        for (int i = 0; i < g_dev_count && !taken; i++) taken = !strcmp(g_dev[i].name, out);
        if (!taken) return;
    }
}

static void rep_close(void) {
    if (g_rep_modal) { lv_obj_t * m = g_rep_modal; g_rep_modal = NULL; lv_obj_del(m); }
}
static void on_rep_close(lv_event_t * e) { (void)e; rep_close(); }
/* also when the screen itself goes (a theme change rebuilds it): no dangling pointer */
static void on_rep_deleted(lv_event_t * e) { if (lv_event_get_target(e) == g_rep_modal) g_rep_modal = NULL; }

static void on_rep_link(lv_event_t * e) {
    (void)e;
    rep_close();
    if (g_exc_active) { zw_exc(0); g_exc_active = 0; }
    if (!g_inc_active) { g_inc_active = 1; zw_inc(1); }
    g_rep_link = 1;
    snprintf(g_status, sizeof g_status, "%s",
        tr("Repeater koppelen: steek de repeater in een stopcontact binnen 2 meter van de Toon en druk een paar keer "
           "op de knop van de repeater (stopt vanzelf na 2 min).",
           "Linking a repeater: plug it in within 2 metres of the Toon and press the button on the repeater a few "
           "times (stops by itself after 2 min)."));
    g_poll_ticks = 0;
}

static void on_rep_test(lv_event_t * e) {
    (void)e;
    rep_close();
    ma_health_t h; ma_get_health(&h);
    if (ma_health_start() != 0) {
        snprintf(g_status, sizeof g_status, "%s", h.busy
            ? tr("Er loopt al een verbindingstest.", "A connection test is already running.")
            : tr("Geen meteradapter gevonden om te testen.", "No meter adapter found to test."));
        return;
    }
    g_health_seq0 = h.seq;
    snprintf(g_status, sizeof g_status, "%s",
        tr("Verbinding met de meteradapter testen... dit kan een paar minuten duren.",
           "Testing the connection with the meter adapter... this can take a few minutes."));
}

/* the test's result in the status line (refresh_cb) */
static void health_poll(void) {
    if (g_health_seq0 < 0) return;
    ma_health_t h; ma_get_health(&h);
    if (h.busy || h.seq == g_health_seq0) return;
    g_health_seq0 = -1;
    if (!h.ok)
        snprintf(g_status, sizeof g_status, "%s", tr("De verbindingstest gaf geen uitkomst. Probeer het over een minuut opnieuw.",
                                                     "The connection test gave no result. Try again in a minute."));
    else if (h.health >= MA_HEALTH_GOOD)
        snprintf(g_status, sizeof g_status, tr("Verbinding met de meteradapter: goed (%d van 10).",
                                               "Connection with the meter adapter: good (%d of 10)."), h.health);
    else
        snprintf(g_status, sizeof g_status, tr("Verbinding met de meteradapter: zwak (%d van 10). Zet de repeater dichter bij de "
                                               "meteradapter of de Toon, tik op Netwerk herstellen en test opnieuw.",
                                               "Connection with the meter adapter: weak (%d of 10). Move the repeater closer to the "
                                               "meter adapter or the Toon, tap Heal network and test again."), h.health);
}

static lv_obj_t * rep_btn(lv_obj_t * card, const char * txt, uint32_t col, lv_event_cb_t cb, lv_align_t al, int x) {
    lv_obj_t * b = lv_btn_create(card);
    lv_obj_set_size(b, SX(200), SY(50));
    lv_obj_align(b, al, SX(x), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    return b;
}

static void on_repeater(lv_event_t * e) {
    (void)e;
    rep_close();
    g_rep_modal = lv_obj_create(lv_layer_top());   /* a popup on the top layer, as the Settings windows; closed when the screen goes */
    lv_obj_set_size(g_rep_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_rep_modal, 0, 0);
    lv_obj_set_style_bg_color(g_rep_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_rep_modal, LV_OPA_70, 0);
    lv_obj_set_style_border_width(g_rep_modal, 0, 0);
    lv_obj_clear_flag(g_rep_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_rep_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(g_rep_modal, on_rep_close, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(g_rep_modal, on_rep_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t * card = lv_obj_create(g_rep_modal);
    lv_obj_set_size(card, SX(660), SY(400));
    lv_obj_align(card, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_width(card, 0, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_style_pad_all(card, SX(18), 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);              /* a tap on the card does not close it */

    lv_obj_t * t = lv_label_create(card);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(t, SF(24), 0);
    lv_label_set_text(t, "Repeater");
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);

    lv_obj_t * b = lv_label_create(card);
    lv_obj_set_style_text_color(b, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(b, SF(18), 0);
    lv_obj_set_width(b, lv_pct(100));
    lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    lv_label_set_text(b, tr(
        "Een repeater geeft de Z-Wave-signalen door, voor een meteradapter of stekker die ver van de Toon zit.\n"
        "1. Steek de repeater in een stopcontact binnen 2 meter van de Toon, tik op Koppelen en druk een paar keer "
        "op de knop van de repeater.\n"
        "2. Zet de repeater daarna ongeveer halverwege de Toon en de meteradapter en tik op Netwerk herstellen.\n"
        "3. Tik na een minuut op Verbinding testen.",
        "A repeater passes the Z-Wave signals on, for a meter adapter or plug far from the Toon.\n"
        "1. Plug the repeater in within 2 metres of the Toon, tap Link and press the button on the repeater a few "
        "times.\n"
        "2. Then place the repeater about halfway between the Toon and the meter adapter and tap Heal network.\n"
        "3. After a minute, tap Test connection."));
    lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, SY(42));

    /* the middle one wider: "Verbinding testen" is the longest */
    lv_obj_set_width(rep_btn(card, tr("Koppelen", "Link"), UI_OK_BG, on_rep_link, LV_ALIGN_BOTTOM_LEFT, 0), SX(180));
    lv_obj_set_width(rep_btn(card, tr("Verbinding testen", "Test connection"), 0x2a4060, on_rep_test, LV_ALIGN_BOTTOM_MID, 0), SX(236));
    lv_obj_set_width(rep_btn(card, tr("Sluiten", "Close"), 0x555555, on_rep_close, LV_ALIGN_BOTTOM_RIGHT, 0), SX(180));
}

static void on_enable_toggled(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.enable_zwave = lv_obj_has_state(sw, LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
    if (!settings.enable_zwave && (g_inc_active || g_exc_active)) {
        if (g_inc_active) zw_inc(0);
        if (g_exc_active) zw_exc(0);
        g_inc_active = g_exc_active = 0;
    }
    snprintf(g_status, sizeof g_status, "%s", settings.enable_zwave
        ? tr("Bediening ingeschakeld.", "Control enabled.")
        : tr("Schakel bediening in om apparaten te beheren.", "Enable control to manage devices."));
}

/* A tap on the "Bediening aan" label toggles the switch next to it. */
static void on_enable_label(lv_event_t * e) {
    (void)e;
    if (!sw_enable) return;
    if (lv_obj_has_state(sw_enable, LV_STATE_CHECKED)) lv_obj_clear_state(sw_enable, LV_STATE_CHECKED);
    else lv_obj_add_state(sw_enable, LV_STATE_CHECKED);
    lv_event_send(sw_enable, LV_EVENT_VALUE_CHANGED, NULL);
}

/* ===================================================================== */
/* List rendering                                                        */
/* ===================================================================== */
static void build_rows(void) {
    lv_obj_clean(list_box);

    if (g_dev_count == 0) {
        lv_obj_t * empty = lv_label_create(list_box);
        lv_obj_set_style_text_color(empty, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(empty, SF(18), 0);
        lv_label_set_text(empty,
            tr("Geen Z-Wave apparaten gekoppeld.\n"
               "Tik op \"Apparaat toevoegen\" en start koppelen op het apparaat.",
               "No Z-Wave devices paired.\n"
               "Tap \"Add device\" and trigger inclusion on the device."));
        return;
    }

    for (int i = 0; i < g_dev_count; i++) {
        zw_dev_t * d = &g_dev[i];
        lv_obj_t * row = lv_obj_create(list_box);
        lv_obj_set_size(row, SX(940), SY(84));
        lv_obj_set_style_bg_color(row, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_border_color(row, lv_color_hex(THEME_BORDER), 0);
        lv_obj_set_style_border_width(row, settings.home_light_mode ? 1 : 0, 0);
        lv_obj_set_style_radius(row, 12, 0);
        lv_obj_set_style_pad_all(row, 10, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t * nm = lv_label_create(row);
        lv_obj_set_style_text_font(nm, SF(22), 0);
        lv_obj_set_style_text_color(nm, lv_color_hex(THEME_TEXT_HI), 0);
        char lb[64];
        lv_label_set_text(nm, zwave_label(d, lb, sizeof lb));
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, SX(4), 0);

        lv_obj_t * sub = lv_label_create(row);
        lv_obj_set_style_text_font(sub, SF(14), 0);
        lv_obj_set_style_text_color(sub, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text_fmt(sub, tr("%s   node %d", "%s   node %d"), d->type, d->node_id);
        lv_obj_align(sub, LV_ALIGN_TOP_LEFT, SX(4), SY(34));

        int x = -4;
        if (settings.enable_zwave) {
            if (d->node_id > 1) {
                lv_obj_t * del = lv_btn_create(row);
                lv_obj_set_size(del, SX(110), SY(48));
                lv_obj_align(del, LV_ALIGN_RIGHT_MID, SX(x), 0);
                lv_obj_set_style_bg_color(del, lv_color_hex(UI_BAD_BG), 0);
                lv_obj_add_event_cb(del, on_row_delete, LV_EVENT_CLICKED, d);
                lv_obj_t * dl = lv_label_create(del); lv_label_set_text(dl, tr("Verwijder", "Delete"));
                lv_obj_center(dl);
                x -= 120;
            }

            lv_obj_t * ren = lv_btn_create(row);
            lv_obj_set_size(ren, SX(110), SY(48));
            lv_obj_align(ren, LV_ALIGN_RIGHT_MID, SX(x), 0);
            lv_obj_set_style_bg_color(ren, lv_color_hex(0x2a4060), 0);
            lv_obj_add_event_cb(ren, on_row_rename, LV_EVENT_CLICKED, d);
            lv_obj_t * rl = lv_label_create(ren); lv_label_set_text(rl, tr("Hernoem", "Rename"));
            lv_obj_center(rl);
            x -= 120;

            if (d->is_switch) {
                lv_obj_t * sw = lv_switch_create(row);
                lv_obj_align(sw, LV_ALIGN_RIGHT_MID, SX(x - 10), 0);
                if (d->state == 1) lv_obj_add_state(sw, LV_STATE_CHECKED);
                else lv_obj_clear_state(sw, LV_STATE_CHECKED);
                lv_obj_add_event_cb(sw, on_switch_toggled, LV_EVENT_VALUE_CHANGED, d);
            }
        }
    }
    g_rows_built = 1;
}

static void refresh_cb(lv_timer_t * t) {
    (void)t;
    if (!scr_root || lv_scr_act() != scr_root) return;
    /* Poll for a pending answer to zwave_request_list (the device list). */
    static zwave_node_t s_nodes[ZWAVE_NODE_MAX];
    int s_n = 0;
    if (zwave_poll_list(s_nodes, ZWAVE_NODE_MAX, &s_n)) {
        int need_rebuild = parse_devices(s_nodes, s_n);
        if (need_rebuild) {
            build_rows();
            if (lbl_ctrl)
                lv_label_set_text_fmt(lbl_ctrl, "%d %s", g_dev_count,
                    g_dev_count == 1 ? tr("apparaat", "device") : tr("apparaten", "devices"));
        }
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
            if (was_inc && was_rep && !strcmp(a.status, "added") && a.uuid[0]) {
                /* "Repeater koppelen": name it, and say where it goes (no plug check: it is a repeater) */
                char nm[24];
                repeater_name(nm, sizeof nm);
                zwave_rename(a.uuid, nm);
                snprintf(g_status, sizeof g_status,
                    tr("Repeater gekoppeld als \"%s\". Zet hem nu ongeveer halverwege de Toon en de meteradapter, tik op "
                       "Netwerk herstellen en na een minuut op Repeater... > Verbinding testen.",
                       "Repeater linked as \"%s\". Now place it about halfway between the Toon and the meter adapter, tap "
                       "Heal network and after a minute Repeater... > Test connection."), nm);
            } else if (was_inc && !strcmp(a.status, "added")) {
                snprintf(g_status, sizeof g_status, tr("Toegevoegd: %s. Controleren of het een stekker is...",
                                                       "Added: %s. Checking whether it is a plug..."), a.dev_type);
                snprintf(g_plug_uuid, sizeof g_plug_uuid, "%s", a.uuid);
                g_plug_deadline = time(NULL) + 45;
                g_plug_tick = 0;
            } else if (was_exc && !strcmp(a.status, "deleted") && a.uuid[0]) {
                snprintf(g_status, sizeof g_status, tr("Verwijderd: %s.", "Removed: %s."), a.dev_type);
            } else if (was_exc && !strcmp(a.status, "deleted")) {
                snprintf(g_status, sizeof g_status, "%s", tr("Er is geen apparaat verwijderd.", "No device was removed."));
            } else if (was_inc || was_exc) {
                snprintf(g_status, sizeof g_status, tr("Niet gelukt (%s).", "Did not work (%s)."), a.status);
            }
        }
    }
    health_poll();                              /* the meter adapter connection test (repeater) */
    /* A just-added device: once hdrv_zwave lists its electricity counter it
     * is a smart plug -> EnableDevice, so happ_smartplug creates its loggers. */
    if (g_plug_uuid[0] && g_plug_tick-- <= 0) {
        g_plug_tick = 3;
        int r = ma_zwave_is_plug(g_plug_uuid);
        if (r == 1) {
            ma_enable_plug(g_plug_uuid);
            snprintf(g_status, sizeof g_status, "%s",
                     tr("Stekker toegevoegd. Het verbruik verschijnt binnen een uur onder Statistieken > Stekkers.",
                        "Plug added. Its usage shows up under Statistics > Plugs within an hour."));
            g_plug_uuid[0] = 0;
        } else if (time(NULL) > g_plug_deadline) {
            fprintf(stderr, "[zwave] %s: no electricity counter, not a smart plug\n", g_plug_uuid);
            snprintf(g_status, sizeof g_status, "%s", tr("Apparaat toegevoegd.", "Device added."));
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

    /* Status + control-gated widgets. */
    if (lbl_status)
        lv_label_set_text(lbl_status, g_status[0] ? g_status :
            (settings.enable_zwave ? tr("Bediening ingeschakeld. Apparaten toevoegen, verwijderen of schakelen.",
                                        "Control enabled. Add, remove or toggle devices.")
                                   : tr("Schakel bediening in om apparaten te beheren.",
                                        "Enable control to manage devices.")));
    if (sw_enable) {
        if (settings.enable_zwave) lv_obj_add_state(sw_enable, LV_STATE_CHECKED);
        else                       lv_obj_clear_state(sw_enable, LV_STATE_CHECKED);
    }
    if (bar_actions) {
        if (settings.enable_zwave) lv_obj_clear_flag(bar_actions, LV_OBJ_FLAG_HIDDEN);
        else                       lv_obj_add_flag(bar_actions, LV_OBJ_FLAG_HIDDEN);
    }
    if (btn_inc_lbl) lv_label_set_text(btn_inc_lbl, g_inc_active ? tr("Stop toevoegen", "Stop add") : tr("+ Apparaat toevoegen", "+ Add device"));
    if (btn_exc_lbl) lv_label_set_text(btn_exc_lbl, g_exc_active ? tr("Stop verwijderen", "Stop remove") : tr("- Verwijderen", "- Remove"));
}

/* ===================================================================== */
/* Screen build                                                          */
/* ===================================================================== */
/* The X: close the dialogs and leave no inclusion/exclusion window open behind us; then the
 * page closes as usual. */
static int close_hook(void * u) {
    (void)u;
    rename_close();
    delete_close();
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
        rep_close();                    /* the Repeater window is on the top layer: not over the next screen */
        g_rows_built = 0;
    }
}

static lv_obj_t * mk_action_btn(lv_obj_t * parent, const char * txt,
                                uint32_t col, lv_event_cb_t cb, int x,
                                lv_obj_t ** out_lbl) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(300), SY(56));
    lv_obj_align(b, LV_ALIGN_LEFT_MID, SX(x), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_radius(b, 10, 0);
    lv_obj_set_ext_click_area(b, 10);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, txt);
    lv_obj_center(l);
    if (out_lbl) *out_lbl = l;
    return b;
}

static int scr_light_mode = -1;

lv_obj_t * screen_zwave_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) return scr_root;
    if (scr_root) { lv_obj_del(scr_root); scr_root = NULL; }
    /* Rebuild (light-mode/theme toggle): the old timer must go too, or one
     * more paused timer leaks per toggle. */
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_light_mode = THEME_KEY;
    g_rows_built = 0;

    ui_page_t pg = ui_page_create("Z-Wave", 0);
    scr_root = pg.root;
    ui_page_set_on_close(&pg, close_hook, NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_LOADED,   NULL);
    lv_obj_add_event_cb(scr_root, on_scr_event, LV_EVENT_SCREEN_UNLOADED, NULL);

    lbl_ctrl = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_ctrl, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_ctrl, SF(14), 0);
    lv_label_set_text(lbl_ctrl, tr("opvragen...", "querying..."));
    lv_obj_align(lbl_ctrl, LV_ALIGN_TOP_LEFT, SX(150), SY(30));

    sw_enable = lv_switch_create(scr_root);
    lv_obj_set_size(sw_enable, SX(64), SY(32));
    lv_obj_align_to(sw_enable, pg.close, LV_ALIGN_OUT_LEFT_MID, -SX(16), 0);
    if (settings.enable_zwave) lv_obj_add_state(sw_enable, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw_enable, on_enable_toggled, LV_EVENT_VALUE_CHANGED, NULL);

    lv_obj_t * en_lbl = lv_label_create(scr_root);
    lv_obj_set_style_text_color(en_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(en_lbl, SF(18), 0);
    lv_label_set_text(en_lbl, tr("Bediening aan", "Enable control"));
    lv_obj_align_to(en_lbl, sw_enable, LV_ALIGN_OUT_LEFT_MID, SX(-14), 0);
    /* Small and near the top edge, where a Toon 1's resistive touch is least
     * accurate: a larger touch area, and a tap on the label toggles it too. */
    lv_obj_set_ext_click_area(sw_enable, SX(20));
    lv_obj_add_flag(en_lbl, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(en_lbl, SX(16));
    lv_obj_add_event_cb(en_lbl, on_enable_label, LV_EVENT_CLICKED, NULL);

    bar_actions = lv_obj_create(scr_root);
    lv_obj_set_size(bar_actions, SX(980), SY(76));
    lv_obj_align(bar_actions, LV_ALIGN_TOP_LEFT, SX(22), SY(70));
    lv_obj_set_style_bg_opa(bar_actions, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(bar_actions, 0, 0);
    lv_obj_set_style_pad_all(bar_actions, 0, 0);
    lv_obj_clear_flag(bar_actions, LV_OBJ_FLAG_SCROLLABLE);
    /* four buttons across the 980 of the bar (12 apart), wider where the text is longer */
    lv_obj_set_width(mk_action_btn(bar_actions, tr("+ Apparaat toevoegen", "+ Add device"), UI_OK_BG, on_include, 0, &btn_inc_lbl), SX(272));
    lv_obj_set_width(mk_action_btn(bar_actions, tr("- Verwijderen", "- Remove"), UI_BAD_BG, on_exclude, 284, &btn_exc_lbl), SX(210));
    lv_obj_set_width(mk_action_btn(bar_actions, "Repeater...", 0x2a5a50, on_repeater, 506, NULL), SX(210));
    lv_obj_set_width(mk_action_btn(bar_actions, tr("Netwerk herstellen", "Heal network"), 0x2a4060, on_heal, 728, NULL), SX(252));
    if (!settings.enable_zwave) lv_obj_add_flag(bar_actions, LV_OBJ_FLAG_HIDDEN);

    lbl_status = lv_label_create(scr_root);
    lv_obj_set_style_text_color(lbl_status, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_status, SF(18), 0);
    lv_obj_set_width(lbl_status, SX(980));
    lv_label_set_long_mode(lbl_status, LV_LABEL_LONG_WRAP);
    lv_label_set_text(lbl_status,
        settings.enable_zwave ? tr("Bediening ingeschakeld.", "Control enabled.")
                              : tr("Schakel bediening in om apparaten te beheren.", "Enable control to manage devices."));
    lv_obj_align(lbl_status, LV_ALIGN_TOP_LEFT, SX(22), SY(152));

    list_box = lv_obj_create(scr_root);
    lv_obj_set_size(list_box, SX(980), SY(388));
    lv_obj_align(list_box, LV_ALIGN_TOP_LEFT, SX(22), SY(188));
    lv_obj_set_style_bg_opa(list_box, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list_box, 0, 0);
    lv_obj_set_style_pad_all(list_box, 4, 0);
    lv_obj_set_style_pad_row(list_box, 10, 0);
    lv_obj_set_flex_flow(list_box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(list_box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(list_box, LV_SCROLLBAR_MODE_AUTO);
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
lv_obj_t * screen_zwave_sim_repeater(void) {
    lv_obj_t * s = screen_zwave_create();
    on_repeater(NULL);
    return s;
}
#endif
