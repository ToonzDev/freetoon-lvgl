/* wallpaper.c - see wallpaper.h. */
#include "wallpaper.h"
#include "bgjob.h"
#include "data_dir.h"
#include "display.h"
#include "icons.h"          /* is_daytime_now */
#include "i18n.h"
#include "minijson.h"
#include "settings.h"
#include <dirent.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define WALL_URL   "https://raw.githubusercontent.com/ToonzDev/freetoon-integrations/main/wallpapers"
#define WALL_CURL  "/usr/bin/curl -fsS --connect-timeout 8 "
#define RETRY_S    600              /* a stored choice whose photo could not be fetched (no internet at the start) */
#ifdef TOON1
#define WALL_SIZE  "800x480"
#else
#define WALL_SIZE  "1024x600"
#endif

/* How light the photo stays: the light parts at most CAP (0..255), at most PCT of its light. Dark, normal, light. */
static const int CAP[3] = { 50, 80, 120 }, PCT[3] = { 55, 80, 100 };

int wallpaper_id_ok(const char * id) {
    size_t n = strlen(id);
    if (n > 31) return 0;
    for (; *id; id++)
        if (!((*id >= 'a' && *id <= 'z') || (*id >= '0' && *id <= '9') || *id == '-')) return 0;
    return 1;
}

/* ---- the photos that take turns: "bultrug,dolfijn,own" ---- */

static int list_get(const char * l, int i, char out[32]) {
    for (; i > 0 && l; i--) { l = strchr(l, ','); if (l) l++; }
    if (!l || !*l) return 0;
    snprintf(out, 32, "%.*s", (int)strcspn(l, ","), l);
    return 1;
}

int wallpaper_list_ok(const char * l) {
    char id[32];
    int k = 0;
    if (!*l) return 1;
    for (const char * p = l; ; p++) {
        size_t len = strcspn(p, ",");
        if (!len || len > 31 || ++k > WALL_ROT_MAX) return 0;
        snprintf(id, sizeof id, "%.*s", (int)len, p);
        if (!wallpaper_id_ok(id)) return 0;
        p += len;
        if (!*p) return 1;
    }
}

int wallpaper_rot_count(int slot) {
    char id[32];
    int k = 0;
    while (k < WALL_ROT_MAX && list_get(settings.dim_wall_list[slot], k, id)) k++;
    return k;
}

int wallpaper_rot_has(int slot, const char * id) {
    char x[32];
    for (int i = 0; list_get(settings.dim_wall_list[slot], i, x); i++) if (!strcmp(x, id)) return 1;
    return 0;
}

int wallpaper_any(int slot) {
    if (settings.dim_wall_rot[slot]) return settings.dim_wall_list[slot][0] != 0;
    return (slot == WALL_EVE ? settings.dim_wall_eve : settings.dim_wall)[0] != 0;
}

/* ---- files ---- */

static const char * base_url(void) {
#ifdef SIM
    const char * u = getenv("TOONUI_WALL_URL");      /* file:///...; a simulator never goes to the internet by itself */
    return u && *u ? u : "file:///nowhere";
#else
    return WALL_URL;
#endif
}

static void wall_dir(char * out, size_t n) {
    const char * d = getenv("TOONUI_DATA_DIR");
    snprintf(out, n, "%s/freetoon_wall", d && *d ? d : data_dir_default());
}

static void photo_path(const char * id, char * out, size_t n) {
    char d[200];
    wall_dir(d, sizeof d);
    snprintf(out, n, "%s/%s.jpg", d, id);
}

static void tmp_path(const char * name, char * out, size_t n) {
#ifdef SIM
    snprintf(out, n, "/tmp/toonui_wall_%d_%s", (int)getpid(), name);
#else
    snprintf(out, n, "/var/volatile/tmp/toonui_wall_%s", name);
#endif
}

static int file_there(const char * p) {
    struct stat st;
    return stat(p, &st) == 0 && st.st_size > 0;
}

/* Whole or not at all. */
static int copy_to(const char * from, const char * to) {
    char tmp[320], buf[4096];
    size_t k;
    snprintf(tmp, sizeof tmp, "%s.new", to);
    FILE * a = fopen(from, "rb"), * b = a ? fopen(tmp, "wb") : NULL;
    int ok = b != NULL;
    while (ok && (k = fread(buf, 1, sizeof buf, a)) > 0) ok = fwrite(buf, 1, k, b) == k;
    if (a) { if (ferror(a)) ok = 0; fclose(a); }
    if (b && fclose(b) != 0) ok = 0;
    if (ok) ok = rename(tmp, to) == 0;
    if (!ok) unlink(tmp);
    return ok ? 0 : -1;
}

static int copy_file(const char * from, const char * to) {           /* into the photo folder in /mnt/data */
    char dir[200], cmd[240];
    wall_dir(dir, sizeof dir);
    snprintf(cmd, sizeof cmd, "mkdir -p '%s'", dir);                 /* mkdir() itself would be a new import (abi-baseline) */
    bg_system(cmd);
    return copy_to(from, to);
}

/* Only the chosen photos stay on the Toon (by day and after sunset), and the own one. */
static int in_use(const char * id) {
    if (!strcmp(id, WALL_OWN) || !strcmp(id, settings.dim_wall) || !strcmp(id, settings.dim_wall_eve)) return 1;
    for (int k = 0; k < 2; k++) if (settings.dim_wall_rot[k] && wallpaper_rot_has(k, id)) return 1;
    return 0;
}

static void drop_others(void) {
    char dir[200], p[500], id[64];
    wall_dir(dir, sizeof dir);
    DIR * d = opendir(dir);
    struct dirent * e;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.') continue;
        snprintf(id, sizeof id, "%.*s", (int)strcspn(e->d_name, "."), e->d_name);
        const char * x = strchr(e->d_name, '.');
        if (x && !strcmp(x, ".jpg") && in_use(id)) continue;
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        unlink(p);
    }
    closedir(d);
}

/* ---- the photo on the dim screen ---- */

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static struct {                     /* under g_mtx */
    int busy, done, ok;             /* a job runs; its result waits for the UI thread */
    char id[32];                    /* what it makes */
    int store_only;                 /* 1: only put it on the Toon, for its turn later */
    int light;
    unsigned own_ver;
    cam_pic_t pic;
    unsigned own_now;               /* version of the own photo */
    int ask_own;                    /* the web page stored one: 1 choose it, 2 it is gone */
} g_job;

/* UI thread only */
static cam_pic_t    g_pic;
static lv_img_dsc_t g_dsc;
static unsigned     g_have_own;
static void      (* g_changed)(void);
static char         g_have[32], g_last[32];
static int          g_have_light, g_own_slot;
static struct { int pending, state; char want[32], name[40]; } g_ask[2];     /* a new choice, per WALL_DAY / WALL_EVE */
static time_t       g_retry;

static int fetch_photo(const char * id, const char * to) {
    char cmd[600];
    snprintf(cmd, sizeof cmd, WALL_CURL "--max-time 60 -o '%s' '%s/" WALL_SIZE "/%s.jpg'", to, base_url(), id);
    if (bg_system(cmd) == 0 && file_there(to)) return 0;
    unlink(to);
    return -1;
}

static void * job(void * arg) {
    (void)arg;
    char id[32], path[300], tmp[120];
    cam_pic_t p = { 0 };
    pthread_mutex_lock(&g_mtx);
    snprintf(id, sizeof id, "%s", g_job.id);
    int light = g_job.light, store_only = g_job.store_only;
    pthread_mutex_unlock(&g_mtx);
    bg_thread_begin(BG_PRIO_USER);
    photo_path(id, path, sizeof path);
    if (store_only) {
        tmp_path("photo.jpg", tmp, sizeof tmp);
        int got = fetch_photo(id, tmp) == 0 && cam_pic_load(tmp, 64, 48, &p) == 0 && copy_file(tmp, path) == 0;
        free(p.px);
        unlink(tmp);
        fprintf(stderr, "[wall] %s: %s\n", id, got ? "stored" : "no photo");
        pthread_mutex_lock(&g_mtx);
        g_job.ok = got;
        g_job.done = 1;
        pthread_mutex_unlock(&g_mtx);
        return NULL;
    }
    int ok = file_there(path) && cam_pic_load_wall(path, DISP_HOR, DISP_VER, CAP[light], PCT[light], &p) == 0;
    if (!ok && strcmp(id, WALL_OWN) != 0) {
        tmp_path("photo.jpg", tmp, sizeof tmp);
        ok = fetch_photo(id, tmp) == 0 && cam_pic_load_wall(tmp, DISP_HOR, DISP_VER, CAP[light], PCT[light], &p) == 0;
        if (ok && copy_file(tmp, path) != 0)
            fprintf(stderr, "[wall] %s: shown, but not stored in /mnt/data\n", id);
        unlink(tmp);
    }
    fprintf(stderr, "[wall] %s: %s\n", id, ok ? "ready" : "no photo");
    pthread_mutex_lock(&g_mtx);
    g_job.pic = p;
    g_job.ok = ok;
    g_job.done = 1;
    pthread_mutex_unlock(&g_mtx);
    return NULL;
}

static void take_away(void) {
    lv_color_t * old = g_pic.px;
    memset(&g_pic, 0, sizeof g_pic);
    g_have[0] = 0;
    if (g_changed) g_changed();                      /* off the screen first */
    free(old);
}

static char * slot_id(int slot) { return slot == WALL_EVE ? settings.dim_wall_eve : settings.dim_wall; }

static int  g_look = 1;              /* look again which photo it must be */
static char g_bad[2 * WALL_ROT_MAX][32];   /* could not be fetched: again after RETRY_S */
static int  g_bad_n;
static time_t g_bad_at;

static int stored(const char * id) { char p[300]; photo_path(id, p, sizeof p); return file_there(p); }

/* The one whose turn it is, of those that are on the Toon; "" when none is. */
static void turn(int slot, char out[32]) {
    int k = wallpaper_rot_count(slot);
    time_t now = time(NULL);
    struct tm t;
    localtime_r(&now, &t);
    long at = (long)((now + t.tm_gmtoff) / 60 / (settings.dim_wall_every > 0 ? settings.dim_wall_every : 60));
#ifdef SIM
    if (getenv("SIM_WALL_TURN")) at = atoi(getenv("SIM_WALL_TURN"));
#endif
    for (int i = 0; i < k; i++) if (list_get(settings.dim_wall_list[slot], (int)((at + i) % k), out) && stored(out)) return;
    out[0] = 0;
}

/* The choice of this moment. Looked up every 5 s and after a change. */
static const char * now_id(void) {
    static char id[32];
    static time_t at;
    time_t now = time(NULL);
#ifdef SIM
    g_look = 1;
#endif
    if (!g_look && now >= at && now - at < 5) return id;
    int slot = settings.dim_wall_eve_on && !is_daytime_now() ? WALL_EVE : WALL_DAY;
#ifdef SIM
    if (settings.dim_wall_eve_on && getenv("SIM_EVENING")) slot = atoi(getenv("SIM_EVENING")) ? WALL_EVE : WALL_DAY;
#endif
    g_look = 0;
    at = now;
    if (settings.dim_wall_rot[slot]) turn(slot, id);
    else snprintf(id, sizeof id, "%s", slot_id(slot));
    return id;
}

/* A photo of a list that is not on the Toon yet. */
static int missing(int slot, char out[32]) {
    if (!settings.dim_wall_rot[slot] || (slot == WALL_EVE && !settings.dim_wall_eve_on)) return 0;
    time_t now = time(NULL);
    if (g_bad_n && (now - g_bad_at >= RETRY_S || now < g_bad_at)) g_bad_n = 0;
    for (int i = 0; list_get(settings.dim_wall_list[slot], i, out); i++) {
        int bad = !strcmp(out, WALL_OWN);
        for (int k = 0; k < g_bad_n; k++) bad |= !strcmp(g_bad[k], out);
        if (!bad && !stored(out)) return 1;
    }
    return 0;
}

static void store(int slot, const char * id) {
    char * to = slot_id(slot), * name = slot == WALL_EVE ? settings.dim_wall_eve_name : settings.dim_wall_name;
    if (strcmp(to, id) == 0) return;
    snprintf(to, sizeof settings.dim_wall, "%s", id);
    snprintf(name, sizeof settings.dim_wall_name, "%s", id[0] ? g_ask[slot].name : "");
    settings_sanitize_str(name);
    settings_save();
}

static void chosen(int slot, const char * id) {      /* its photo is there */
    g_ask[slot].pending = 0;
    g_ask[slot].state = WALL_IDLE;
    store(slot, id);
    drop_others();
    g_look = 1;
}

static int light_now(void) { int l = settings.dim_wall_light; return l < 0 || l > 2 ? 1 : l; }

void wallpaper_poll(void) {
    cam_pic_t p = { 0 };
    int done = 0, ok = 0, light = 0, ask, only = 0;
    unsigned own = 0, own_now;
    char id[32] = "";
    pthread_mutex_lock(&g_mtx);
    if (g_job.done) {
        done = 1; only = g_job.store_only; ok = g_job.ok; p = g_job.pic; light = g_job.light; own = g_job.own_ver;
        snprintf(id, sizeof id, "%s", g_job.id);
        memset(&g_job.pic, 0, sizeof g_job.pic);
        g_job.done = g_job.busy = 0;
    }
    int busy = g_job.busy;
    ask = g_job.ask_own; g_job.ask_own = 0;
    own_now = g_job.own_now;
    pthread_mutex_unlock(&g_mtx);

    if (done && only) {
        if (!ok && g_bad_n < (int)(sizeof g_bad / sizeof g_bad[0])) { snprintf(g_bad[g_bad_n++], 32, "%s", id); g_bad_at = time(NULL); }
        if (!ok) for (int k = 0; k < 2; k++) if (wallpaper_rot_has(k, id)) g_ask[k].state = WALL_FAILED;
        if (!in_use(id)) drop_others();                              /* taken off the list meanwhile */
        g_look = 1;
    } else if (done) {
        for (int k = 0; k < 2; k++) if (g_ask[k].pending && !strcmp(id, g_ask[k].want)) {
            if (ok) chosen(k, id);
            else { g_ask[k].pending = 0; g_ask[k].state = WALL_FAILED; }     /* the stored one stays */
        }
        if (strcmp(id, now_id()) != 0) free(p.px);                   /* for later (after sunset, or by day), or not chosen any more */
        else if (ok) {
            take_away();
            g_pic = p;
            memset(&g_dsc, 0, sizeof g_dsc);
            g_dsc.header.cf = LV_IMG_CF_TRUE_COLOR;
            g_dsc.header.w = (uint32_t)p.w;
            g_dsc.header.h = (uint32_t)p.h;
            g_dsc.data_size = (uint32_t)(p.w * p.h) * sizeof(lv_color_t);
            g_dsc.data = (const uint8_t *)p.px;
            snprintf(g_have, sizeof g_have, "%s", id);
            g_have_light = light;
            g_have_own = own;
            g_retry = 0;
            if (g_changed) g_changed();
        } else g_retry = time(NULL) + RETRY_S;
    }
    if (ask == 1 && settings.dim_wall_rot[g_own_slot]) {
        g_look = 1;
        if (!wallpaper_rot_has(g_own_slot, WALL_OWN)) wallpaper_rot_tap(g_own_slot, WALL_OWN);
    } else if (ask == 1) { wallpaper_choose(g_own_slot, WALL_OWN, ""); return; }    /* that polls again: one job at a time */
    if (ask == 2) {
        int gone = 0;
        for (int k = 0; k < 2; k++) if (wallpaper_rot_has(k, WALL_OWN)) wallpaper_rot_tap(k, WALL_OWN);
        for (int k = 0; k < 2; k++) if (!strcmp(wallpaper_shown_id(k), WALL_OWN)) { wallpaper_choose(k, "", ""); gone = 1; }
        if (gone) return;
    }

    const char * now = now_id(), * want = now;
    int asked = 0;
    if (strcmp(now, g_last) != 0) { snprintf(g_last, sizeof g_last, "%s", now); g_retry = 0; }   /* sunrise, sunset or a new choice */
    if (!now[0] && g_pic.px) take_away();
    if (busy) return;
    for (int k = 0; k < 2 && !asked; k++) if (g_ask[k].pending) { want = g_ask[k].want; asked = 1; }
    int have = g_pic.px && !strcmp(g_have, want) && g_have_light == light_now() && (strcmp(want, WALL_OWN) || g_have_own == own_now);
    if (have && asked) {
        for (int k = 0; k < 2; k++) if (g_ask[k].pending && !strcmp(g_ask[k].want, g_have)) chosen(k, g_have);
        return;
    }
    time_t t0 = time(NULL);
    char later[32];
    int store_only = 0;
    if (!want[0] || have || (!asked && g_retry && t0 < g_retry && g_retry - t0 <= RETRY_S)) {
        if (!missing(WALL_DAY, later) && !missing(WALL_EVE, later)) return;
        want = later;                                                /* the screen is right: time to get one for later */
        store_only = 1;
    }
    pthread_t t;
    pthread_mutex_lock(&g_mtx);
    g_job.busy = 1;
    g_job.done = 0;
    snprintf(g_job.id, sizeof g_job.id, "%s", want);
    g_job.light = light_now();
    g_job.store_only = store_only;
    g_job.own_ver = own_now;
    pthread_mutex_unlock(&g_mtx);
    if (pthread_create(&t, NULL, job, NULL) == 0) pthread_detach(t);
    else { pthread_mutex_lock(&g_mtx); g_job.busy = 0; pthread_mutex_unlock(&g_mtx); }
}

const lv_img_dsc_t * wallpaper_img(void) { return g_pic.px ? &g_dsc : NULL; }
void wallpaper_on_change(void (*fn)(void)) { g_changed = fn; }
int wallpaper_state(int slot) {
    char id[32];
    return g_ask[slot].pending || missing(slot, id) ? WALL_BUSY : g_ask[slot].state;
}
const char * wallpaper_shown_id(int slot) { return g_ask[slot].pending ? g_ask[slot].want : slot_id(slot); }
void wallpaper_own_for(int slot) { g_own_slot = slot; }

void wallpaper_choose(int slot, const char * id, const char * name) {
    if (!wallpaper_id_ok(id)) return;
    snprintf(g_ask[slot].name, sizeof g_ask[slot].name, "%s", name);
    g_ask[slot].state = WALL_IDLE;
    g_retry = 0;
    g_look = 1;
    if (!id[0] || !strcmp(id, slot_id(slot))) {                      /* nothing to fetch */
        g_ask[slot].pending = 0;
        store(slot, id);
        if (!id[0]) drop_others();
    } else {
        snprintf(g_ask[slot].want, sizeof g_ask[slot].want, "%s", id);
        g_ask[slot].pending = 1;
    }
    wallpaper_poll();
}

int wallpaper_rot_tap(int slot, const char * id) {
    char * l = settings.dim_wall_list[slot], new[sizeof settings.dim_wall_list[0]] = "", x[32];
    size_t o = 0;
    int k = 0, was = 0;
    if (!wallpaper_id_ok(id)) return 1;
    if (id[0]) for (int i = 0; list_get(l, i, x); i++) {
        if (!strcmp(x, id)) { was = 1; continue; }
        o += (size_t)snprintf(new + o, sizeof new - o, "%s%s", k++ ? "," : "", x);
    }
    if (id[0] && !was) {
        if (k >= WALL_ROT_MAX) return 0;
        snprintf(new + o, sizeof new - o, "%s%s", k ? "," : "", id);
    }
    snprintf(l, sizeof settings.dim_wall_list[0], "%s", new);
    g_ask[slot].state = WALL_IDLE;
    g_bad_n = 0;                                                     /* a tap: try the others again too */
    g_look = 1;
    if (!id[0] || was) drop_others();
    settings_save();
    return 1;
}

static const char * name_of(const char * id) {                       /* from the gallery, when the window is open */
    for (int i = 0; i < wallpaper_gallery_count(); i++) {
        const wall_photo_t * p = wallpaper_gallery_get(i);
        if (!strcmp(p->id, id)) return tr(p->nl, p->en);
    }
    return "";
}

/* A photo that was taken out of the gallery has no cell to tap it away with, and kept one of the places. */
void wallpaper_rot_tidy(void) {
    char id[32];
    if (!wallpaper_gallery_count()) return;
    for (int slot = 0; slot < 2; slot++)
        for (int i = 0; list_get(settings.dim_wall_list[slot], i, id); ) {
            int k = 0;
            if (strcmp(id, WALL_OWN)) while (k < wallpaper_gallery_count() && strcmp(wallpaper_gallery_get(k)->id, id)) k++;
            if (k < wallpaper_gallery_count()) { i++; continue; }
            fprintf(stderr, "[wall] %s is no longer in the gallery: out of the list\n", id);
            if (!wallpaper_id_ok(id) || !wallpaper_rot_tap(slot, id)) i++;
        }
}

void wallpaper_rot_set(int slot, int on) {
    char id[32] = "";
    g_look = 1;
    settings.dim_wall_rot[slot] = on;
    if (on && !settings.dim_wall_list[slot][0]) snprintf(settings.dim_wall_list[slot], sizeof settings.dim_wall_list[0], "%s", slot_id(slot));
    settings_save();
    if (!on && list_get(settings.dim_wall_list[slot], 0, id) && !wallpaper_rot_has(slot, slot_id(slot))) wallpaper_choose(slot, id, name_of(id));
    else drop_others();
}

#ifdef SIM
const char * wallpaper_sim_have(void) { return g_pic.px ? g_have : ""; }   /* the photo in memory */
#endif

static void on_tick(lv_timer_t * t) {
    static int n;
    (void)t;
    if (n < 10) n++; else wallpaper_poll();          /* the start is busy enough */
}
void wallpaper_start(void) { lv_timer_create(on_tick, 1000, NULL); }

/* ---- the own photo ---- */

int wallpaper_own_path(char * out, size_t n) {
    char p[300];
    photo_path(WALL_OWN, p, sizeof p);
    if (out) snprintf(out, n, "%s", p);
    return file_there(p);
}

static void own_changed(int ask) {
    pthread_mutex_lock(&g_mtx);
    g_job.own_now++;
    g_job.ask_own = ask;
    pthread_mutex_unlock(&g_mtx);
}

int wallpaper_own_save(const char * tmp) {
    char path[300];
    cam_pic_t p;
    int rc = cam_pic_load(tmp, 64, 48, &p) == 0 ? 0 : -1;            /* can the Toon read it? */
    free(p.px);
    photo_path(WALL_OWN, path, sizeof path);
    if (rc == 0 && copy_file(tmp, path) != 0) rc = -2;
    unlink(tmp);
    if (rc == 0) own_changed(1);
    return rc;
}

void wallpaper_own_delete(void) {
    char path[300];
    photo_path(WALL_OWN, path, sizeof path);
    unlink(path);
    own_changed(2);
}

unsigned wallpaper_own_ver(void) {
    pthread_mutex_lock(&g_mtx);
    unsigned v = g_job.own_now;
    pthread_mutex_unlock(&g_mtx);
    return v;
}

/* ---- the gallery ---- */

#define WALL_JSON_MAX 65536           /* bytes of index.json: about 155 per photo */
typedef struct { wall_photo_t p[WALL_MAX]; int n; wall_cat_t c[WALL_CATS]; int nc; cam_pic_t own; int ok; } gal_t;
static struct { gal_t * now, * next; unsigned gen; int busy, w, h, radius; uint32_t bg; } g_gal;  /* under g_mtx; the lists are complete once they are
                                                                                                  * set, their previews belong to the UI thread */
/* Previews on their way, under g_mtx: a job puts them in `got`, the UI thread takes them. Another `seq`: no longer wanted. */
typedef struct { char id[32]; int v; cam_pic_t pic; } thumb_t;
static struct { unsigned seq; int busy, failed, n; thumb_t * got; } g_th;
typedef struct { unsigned seq; int n, w, h, radius; uint32_t bg; thumb_t p[]; } want_t;

static void gal_free(gal_t * g) {
    if (!g) return;
    for (int i = 0; i < g->n; i++) free(g->p[i].thumb.px);
    free(g->own.px);
    free(g);
}

/* A preview: as light as the photo is, with round corners. */
static void thumb_load(const char * path, int w, int h, int radius, uint32_t bg, cam_pic_t * out) {
    if (cam_pic_load_wall(path, w, h, 255, 100, out) == 0) cam_pic_round(out, radius, bg, bg, 0, 1);
}
static void gal_thumb(const char * path, cam_pic_t * out) { thumb_load(path, g_gal.w, g_gal.h, g_gal.radius, g_gal.bg, out); }

static int gal_list(gal_t * g, const char * json) {
    g->n = g->nc = 0;
    char path[32], cat[sizeof g->c[0].id];
    for (int i = 0; i < WALL_CATS; i++) {
        wall_cat_t * c = &g->c[g->nc];
        snprintf(path, sizeof path, "cats[%d]", i);
        const char * e = mj_find(json, path, NULL);
        if (!e) break;
        memset(c, 0, sizeof *c);
        if (!mj_str(e, "id", c->id, sizeof c->id) || !c->id[0]) continue;
        if (!mj_str(e, "nl", c->nl, sizeof c->nl)) snprintf(c->nl, sizeof c->nl, "%s", c->id);
        if (!mj_str(e, "en", c->en, sizeof c->en)) snprintf(c->en, sizeof c->en, "%s", c->nl);
        g->nc++;
    }
    for (int i = 0; i < WALL_MAX; i++) {
        wall_photo_t * p = &g->p[g->n];
        snprintf(path, sizeof path, "photos[%d]", i);
        const char * e = mj_find(json, path, NULL);
        if (!e) break;
        memset(p, 0, sizeof *p);
        if (!mj_str(e, "id", p->id, sizeof p->id) || !p->id[0] || !wallpaper_id_ok(p->id) || !strcmp(p->id, WALL_OWN)) continue;
        if (!mj_str(e, "nl", p->nl, sizeof p->nl)) snprintf(p->nl, sizeof p->nl, "%s", p->id);
        if (!mj_str(e, "en", p->en, sizeof p->en)) snprintf(p->en, sizeof p->en, "%s", p->nl);
        double v;
        p->v = mj_num(e, "v", &v) ? (int)v : 0;
        p->cat = -1;
        if (mj_str(e, "cat", cat, sizeof cat)) for (int k = 0; k < g->nc; k++) if (!strcmp(g->c[k].id, cat)) p->cat = k;
        g->n++;
    }
    return g->n;
}

static char * read_text(const char * path, size_t max) {
    FILE * f = fopen(path, "rb");
    char * b = f ? malloc(max) : NULL;
    if (b) b[fread(b, 1, max - 1, f)] = 0;
    if (f) fclose(f);
    return b;
}

/* The list and the previews that were on the screen stay in RAM (about 2 KB each) until the Toon restarts. The next time the
 * window shows them at once, and only the list is fetched, to see whether there is something new. */
static pthread_mutex_t g_list = PTHREAD_MUTEX_INITIALIZER;           /* one job at a time fetches the list */
static pthread_mutex_t g_cache = PTHREAD_MUTEX_INITIALIZER;          /* one job at a time changes this folder */

static void cache_path(const char * name, char * out, size_t n) {
#ifdef SIM
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) snprintf(out, n, "%s/wall_cache/%s", d, name);
    else snprintf(out, n, "/tmp/toonui_wall_%d/%s", (int)getpid(), name);
#else
    snprintf(out, n, "/var/volatile/tmp/toonui_wall/%s", name);
#endif
}

static void thumb_path(const char * id, int v, char * out, size_t n) {   /* another version: another file */
    char name[60];
    snprintf(name, sizeof name, "%s_%d.jpg", id, v);
    cache_path(name, out, n);
}

/* The previews that are not in the list any more */
static void cache_drop_old(const gal_t * g) {
    char dir[200], p[500], t[300];
    cache_path("", dir, sizeof dir);
    DIR * d = opendir(dir);
    struct dirent * e;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        if (!strstr(e->d_name, ".jpg")) continue;
        int keep = 0;
        snprintf(p, sizeof p, "%s%s", dir, e->d_name);
        for (int i = 0; i < g->n && !keep; i++) { thumb_path(g->p[i].id, g->p[i].v, t, sizeof t); keep = !strcmp(p, t); }
        if (!keep) unlink(p);
    }
    closedir(d);
}

/* Is this still what the window wants? With a picture: hand it over (or free it). */
static int thumb_give(const want_t * w, int i, cam_pic_t * pic) {
    pthread_mutex_lock(&g_mtx);
    int ok = w->seq == g_th.seq;
    if (ok && pic) {
        g_th.got[g_th.n] = w->p[i];
        g_th.got[g_th.n++].pic = *pic;
        pic = NULL;
    }
    pthread_mutex_unlock(&g_mtx);
    if (pic) free(pic->px);
    return ok;
}

/* Decode what is in RAM; a name that is done becomes "". Returns how many are missing (their files are removed), -1: no longer wanted. */
static int thumbs_ram(want_t * w) {
    char p[300];
    int missing = 0;
    for (int i = 0; i < w->n; i++) {
        cam_pic_t pic = { 0 };
        if (!w->p[i].id[0]) continue;
        if (!thumb_give(w, i, NULL)) return -1;
        thumb_path(w->p[i].id, w->p[i].v, p, sizeof p);
        if (file_there(p)) thumb_load(p, w->w, w->h, w->radius, w->bg, &pic);
        if (!pic.px) { unlink(p); missing++; continue; }
        if (!thumb_give(w, i, &pic)) return -1;
        w->p[i].id[0] = 0;
    }
    return missing;
}

/* The missing ones with one curl: one connection, so one TLS handshake (1 to 2 s on a Toon 1) */
static void thumbs_fetch(const want_t * w, int k) {
    size_t cap = 512 + (size_t)k * 520, o;
    char * cmd = malloc(cap), p[300];
    if (!cmd) return;
    o = (size_t)snprintf(cmd, cap, WALL_CURL "--max-time 60");
    for (int i = 0; i < w->n; i++) {
        if (!w->p[i].id[0]) continue;
        thumb_path(w->p[i].id, w->p[i].v, p, sizeof p);
        o += (size_t)snprintf(cmd + o, cap - o, " -o '%s' '%s/thumb/%s.jpg'", p, base_url(), w->p[i].id);
        if (o >= cap) { free(cmd); return; }
    }
    fprintf(stderr, "[wall] fetching %d previews\n", k);
    if (bg_system(cmd) != 0) fprintf(stderr, "[wall] not all previews could be fetched\n");
    free(cmd);
}

static void * thumbs_job(void * arg) {
    want_t * w = arg;
    bg_thread_begin(BG_PRIO_USER);
    pthread_mutex_lock(&g_cache);
    int miss = thumbs_ram(w), left = miss;
    if (miss > 0) { thumbs_fetch(w, miss); left = thumbs_ram(w); }
    pthread_mutex_unlock(&g_cache);
    pthread_mutex_lock(&g_mtx);
    if (w->seq == g_th.seq) { g_th.busy = 0; g_th.failed = miss > 0 && left == miss; }
    pthread_mutex_unlock(&g_mtx);
    free(w);
    return NULL;
}

/* What the last job still had to give is no longer wanted. Under g_mtx. */
static void thumbs_stop(void) {
    for (int i = 0; i < g_th.n; i++) free(g_th.got[i].pic.px);
    free(g_th.got);
    g_th.got = NULL;
    g_th.n = g_th.busy = g_th.failed = 0;
    g_th.seq++;
}

/* Hand it to the window: the first one is `now`, a newer one waits in `next` until the window takes it. */
static void gal_give(gal_t * g, unsigned gen, int last) {
    gal_t * drop = NULL;
    pthread_mutex_lock(&g_mtx);
    if (gen != g_gal.gen) drop = g;                                  /* the window was closed meanwhile */
    else {
        if (g && g_gal.now) g_gal.next = g;
        else if (g) g_gal.now = g;
        if (g || last) g_gal.busy = 0;
    }
    pthread_mutex_unlock(&g_mtx);
    gal_free(drop);
}

static void * gal_job(void * arg) {
    unsigned gen = (unsigned)(uintptr_t)arg;
    char tmp[120], p[300], list[300], cmd[500];
    bg_thread_begin(BG_PRIO_USER);
    pthread_mutex_lock(&g_list);
    cache_path("index.json", list, sizeof list);
    gal_t * g = calloc(1, sizeof *g);
    if (g && wallpaper_own_path(p, sizeof p)) gal_thumb(p, &g->own);

    /* 1. the list in RAM */
    char * old = read_text(list, WALL_JSON_MAX);
    int shown = 0;
    if (g && old && gal_list(g, old) > 0) {
        g->ok = shown = 1;
        gal_give(g, gen, 0);
        g = calloc(1, sizeof *g);                                    /* its own photo comes from the first one */
    }

    /* 2. is there something new? */
    tmp_path("list.json", tmp, sizeof tmp);
    snprintf(cmd, sizeof cmd, WALL_CURL "--max-time 20 -o '%s' '%s/index.json'", tmp, base_url());
    char * json = g && bg_system(cmd) == 0 ? read_text(tmp, WALL_JSON_MAX) : NULL;
    if (json && !(shown && !strcmp(old, json)) && gal_list(g, json) > 0) {
        cache_path("", p, sizeof p);
        snprintf(cmd, sizeof cmd, "mkdir -p '%s'", p);
        bg_system(cmd);
        pthread_mutex_lock(&g_cache);
        copy_to(tmp, list);
        cache_drop_old(g);
        pthread_mutex_unlock(&g_cache);
        g->ok = 1;
        fprintf(stderr, "[wall] gallery: %d photos in %d categories\n", g->n, g->nc);
        gal_give(g, gen, 1);
        g = NULL;
    } else {
        fprintf(stderr, "[wall] gallery: %s\n", shown ? (json ? "nothing new" : "from RAM, no connection") : "no connection");
        if (shown) { gal_free(g); g = NULL; }
        gal_give(g, gen, 1);                                         /* not shown: with the own photo, `ok` stays 0 */
    }
    unlink(tmp);
    free(json);
    free(old);
    pthread_mutex_unlock(&g_list);
    return NULL;
}

void wallpaper_gallery_open(int thumb_w, int thumb_h, int radius, uint32_t bg) {
    wallpaper_gallery_close();
    pthread_mutex_lock(&g_mtx);
    g_gal.w = thumb_w;
    g_gal.h = thumb_h;
    g_gal.radius = radius;
    g_gal.bg = bg;
    g_gal.busy = 1;
    unsigned gen = g_gal.gen;
    pthread_mutex_unlock(&g_mtx);
    pthread_t t;
    if (pthread_create(&t, NULL, gal_job, (void *)(uintptr_t)gen) == 0) pthread_detach(t);
    else { pthread_mutex_lock(&g_mtx); g_gal.busy = 0; pthread_mutex_unlock(&g_mtx); }
}

static gal_t * gal_now(void) {
    pthread_mutex_lock(&g_mtx);
    gal_t * g = g_gal.now;
    pthread_mutex_unlock(&g_mtx);
    return g;
}

int wallpaper_gallery_state(void) {
    pthread_mutex_lock(&g_mtx);
    int s = g_gal.busy ? WALL_BUSY : g_gal.now && g_gal.now->ok ? WALL_IDLE : WALL_FAILED;
    pthread_mutex_unlock(&g_mtx);
    return s;
}

int wallpaper_gallery_count(void) { gal_t * g = gal_now(); return g ? g->n : 0; }
const wall_photo_t * wallpaper_gallery_get(int i) { gal_t * g = gal_now(); return g && i >= 0 && i < g->n ? &g->p[i] : NULL; }
int wallpaper_gallery_cats(void) { gal_t * g = gal_now(); return g ? g->nc : 0; }
const wall_cat_t * wallpaper_gallery_cat(int i) { gal_t * g = gal_now(); return g && i >= 0 && i < g->nc ? &g->c[i] : NULL; }

void wallpaper_thumbs_want(const int * idx, int n) {
    gal_t * g = gal_now();
    static uint8_t keep[WALL_MAX];
    want_t * w = NULL;
    int k = 0;
    memset(keep, 0, sizeof keep);
    for (int i = 0; g && i < n; i++) if (idx[i] >= 0 && idx[i] < g->n) keep[idx[i]] = 1;
    for (int i = 0; g && i < g->n; i++) {
        if (!keep[i]) { free(g->p[i].thumb.px); memset(&g->p[i].thumb, 0, sizeof g->p[i].thumb); }
        else if (!g->p[i].thumb.px) k++;
    }
    if (k) w = calloc(1, sizeof *w + (size_t)k * sizeof w->p[0]);
    pthread_mutex_lock(&g_mtx);
    thumbs_stop();
    if (w && (g_th.got = calloc((size_t)k, sizeof *g_th.got)) != NULL) {
        w->seq = g_th.seq;
        w->w = g_gal.w; w->h = g_gal.h; w->radius = g_gal.radius; w->bg = g_gal.bg;
        for (int i = 0; i < n && w->n < k; i++) {                    /* in the order asked for */
            if (idx[i] < 0 || idx[i] >= g->n || !keep[idx[i]] || g->p[idx[i]].thumb.px) continue;
            keep[idx[i]] = 0;
            snprintf(w->p[w->n].id, sizeof w->p[0].id, "%s", g->p[idx[i]].id);
            w->p[w->n++].v = g->p[idx[i]].v;
        }
        g_th.busy = 1;
    } else { free(w); w = NULL; }
    pthread_mutex_unlock(&g_mtx);
    if (!w) return;
    pthread_t t;
    if (pthread_create(&t, NULL, thumbs_job, w) == 0) pthread_detach(t);
    else { free(w); pthread_mutex_lock(&g_mtx); thumbs_stop(); g_th.failed = 1; pthread_mutex_unlock(&g_mtx); }
}

int wallpaper_thumbs_take(void) {
    gal_t * g = gal_now();
    int k = 0;
    pthread_mutex_lock(&g_mtx);
    for (int i = 0; i < g_th.n; i++) {
        thumb_t * t = &g_th.got[i];
        for (int j = 0; g && j < g->n; j++) {
            wall_photo_t * p = &g->p[j];
            if (p->thumb.px || p->v != t->v || strcmp(p->id, t->id)) continue;
            p->thumb = t->pic;
            t->pic.px = NULL;
            k++;
            break;
        }
        free(t->pic.px);                                             /* its photo left the list meanwhile */
    }
    g_th.n = 0;
    pthread_mutex_unlock(&g_mtx);
    return k;
}

int wallpaper_thumbs_state(void) {
    pthread_mutex_lock(&g_mtx);
    int s = g_th.busy || g_th.n ? WALL_BUSY : g_th.failed ? WALL_FAILED : WALL_IDLE;
    pthread_mutex_unlock(&g_mtx);
    return s;
}

const cam_pic_t * wallpaper_gallery_own(void) {
    static const cam_pic_t none;
    gal_t * g = gal_now();
    return g ? &g->own : &none;
}

void wallpaper_gallery_own_again(void) {
    gal_t * g = gal_now();
    char p[300];
    if (!g) return;
    free(g->own.px);
    memset(&g->own, 0, sizeof g->own);
    if (wallpaper_own_path(p, sizeof p)) gal_thumb(p, &g->own);
}

int wallpaper_gallery_newer(void) {
    pthread_mutex_lock(&g_mtx);
    int r = g_gal.next != NULL;
    pthread_mutex_unlock(&g_mtx);
    return r;
}

void wallpaper_gallery_take_newer(void) {
    pthread_mutex_lock(&g_mtx);
    gal_t * old = g_gal.now;
    if (g_gal.next && old) {
        g_gal.next->own = old->own;                                  /* the own photo is not in the list */
        memset(&old->own, 0, sizeof old->own);
        for (int i = 0; i < old->n; i++)                             /* the previews that did not change go along */
            for (int j = 0; old->p[i].thumb.px && j < g_gal.next->n; j++) {
                wall_photo_t * p = &g_gal.next->p[j];
                if (p->thumb.px || p->v != old->p[i].v || strcmp(p->id, old->p[i].id)) continue;
                p->thumb = old->p[i].thumb;
                memset(&old->p[i].thumb, 0, sizeof old->p[i].thumb);
            }
        g_gal.now = g_gal.next;
        g_gal.next = NULL;
    } else old = NULL;
    pthread_mutex_unlock(&g_mtx);
    gal_free(old);
}

void wallpaper_gallery_close(void) {
    pthread_mutex_lock(&g_mtx);
    gal_t * g = g_gal.now, * g2 = g_gal.next;
    g_gal.now = g_gal.next = NULL;
    thumbs_stop();
    g_gal.gen++;
    g_gal.busy = 0;
    pthread_mutex_unlock(&g_mtx);
    gal_free(g);
    gal_free(g2);
}
