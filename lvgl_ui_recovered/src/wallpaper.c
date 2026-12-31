/* wallpaper.c - see wallpaper.h. */
#include "wallpaper.h"
#include "bgjob.h"
#include "data_dir.h"
#include "display.h"
#include "icons.h"          /* is_daytime_now */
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
static void drop_others(void) {
    char dir[200], p[500], a[40], b[40];
    wall_dir(dir, sizeof dir);
    snprintf(a, sizeof a, "%s.jpg", settings.dim_wall);
    snprintf(b, sizeof b, "%s.jpg", settings.dim_wall_eve);
    DIR * d = opendir(dir);
    struct dirent * e;
    if (!d) return;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, a) || !strcmp(e->d_name, b) || !strcmp(e->d_name, WALL_OWN ".jpg")) continue;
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
    int light = g_job.light;
    pthread_mutex_unlock(&g_mtx);
    bg_thread_begin(BG_PRIO_USER);
    photo_path(id, path, sizeof path);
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

/* The choice of this moment. */
static const char * now_id(void) {
    static time_t at;
    static int day = 1;
    if (!settings.dim_wall_eve_on) return settings.dim_wall;
    time_t now = time(NULL);
    if (now - at >= 20 || now < at) { at = now; day = is_daytime_now(); }
#ifdef SIM
    if (getenv("SIM_EVENING")) day = !atoi(getenv("SIM_EVENING"));
#endif
    return day ? settings.dim_wall : settings.dim_wall_eve;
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
}

static int light_now(void) { int l = settings.dim_wall_light; return l < 0 || l > 2 ? 1 : l; }

void wallpaper_poll(void) {
    cam_pic_t p = { 0 };
    int done = 0, ok = 0, light = 0, ask;
    unsigned own = 0, own_now;
    char id[32] = "";
    pthread_mutex_lock(&g_mtx);
    if (g_job.done) {
        done = 1; ok = g_job.ok; p = g_job.pic; light = g_job.light; own = g_job.own_ver;
        snprintf(id, sizeof id, "%s", g_job.id);
        memset(&g_job.pic, 0, sizeof g_job.pic);
        g_job.done = g_job.busy = 0;
    }
    int busy = g_job.busy;
    ask = g_job.ask_own; g_job.ask_own = 0;
    own_now = g_job.own_now;
    pthread_mutex_unlock(&g_mtx);

    if (done) {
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
    if (ask == 1) { wallpaper_choose(g_own_slot, WALL_OWN, ""); return; }    /* that polls again: one job at a time */
    if (ask == 2) {
        int gone = 0;
        for (int k = 0; k < 2; k++) if (!strcmp(wallpaper_shown_id(k), WALL_OWN)) { wallpaper_choose(k, "", ""); gone = 1; }
        if (gone) return;
    }

    const char * now = now_id(), * want = now;
    int asked = 0;
    if (strcmp(now, g_last) != 0) { snprintf(g_last, sizeof g_last, "%s", now); g_retry = 0; }   /* sunrise, sunset or a new choice */
    if (!now[0] && g_pic.px) take_away();
    if (busy) return;
    for (int k = 0; k < 2 && !asked; k++) if (g_ask[k].pending) { want = g_ask[k].want; asked = 1; }
    if (!want[0]) return;
    if (g_pic.px && !strcmp(g_have, want) && g_have_light == light_now() && (strcmp(want, WALL_OWN) || g_have_own == own_now)) {
        for (int k = 0; k < 2; k++) if (g_ask[k].pending && !strcmp(g_ask[k].want, g_have)) chosen(k, g_have);
        return;
    }
    time_t t0 = time(NULL);
    if (!asked && g_retry && t0 < g_retry && g_retry - t0 <= RETRY_S) return;
    pthread_t t;
    pthread_mutex_lock(&g_mtx);
    g_job.busy = 1;
    g_job.done = 0;
    snprintf(g_job.id, sizeof g_job.id, "%s", want);
    g_job.light = light_now();
    g_job.own_ver = own_now;
    pthread_mutex_unlock(&g_mtx);
    if (pthread_create(&t, NULL, job, NULL) == 0) pthread_detach(t);
    else { pthread_mutex_lock(&g_mtx); g_job.busy = 0; pthread_mutex_unlock(&g_mtx); }
}

const lv_img_dsc_t * wallpaper_img(void) { return g_pic.px ? &g_dsc : NULL; }
void wallpaper_on_change(void (*fn)(void)) { g_changed = fn; }
int wallpaper_state(int slot) { return g_ask[slot].pending ? WALL_BUSY : g_ask[slot].state; }
const char * wallpaper_shown_id(int slot) { return g_ask[slot].pending ? g_ask[slot].want : slot_id(slot); }
void wallpaper_own_for(int slot) { g_own_slot = slot; }

void wallpaper_choose(int slot, const char * id, const char * name) {
    if (!wallpaper_id_ok(id)) return;
    snprintf(g_ask[slot].name, sizeof g_ask[slot].name, "%s", name);
    g_ask[slot].state = WALL_IDLE;
    g_retry = 0;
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

typedef struct { wall_photo_t p[WALL_MAX]; int n; cam_pic_t own; int ok; } gal_t;
static struct { gal_t * now, * next; unsigned gen; int busy, w, h, radius; uint32_t bg; } g_gal;  /* under g_mtx; both are complete once they are set */

static void gal_free(gal_t * g) {
    if (!g) return;
    for (int i = 0; i < g->n; i++) free(g->p[i].thumb.px);
    free(g->own.px);
    free(g);
}

/* A preview: as light as the photo is, with round corners. */
static void gal_thumb(const char * path, cam_pic_t * out) {
    if (cam_pic_load_wall(path, g_gal.w, g_gal.h, 255, 100, out) == 0) cam_pic_round(out, g_gal.radius, g_gal.bg, g_gal.bg, 0, 1);
}

static int gal_list(gal_t * g, const char * json) {
    char path[32];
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

/* The list and the previews stay in RAM (about 60 KB) until the Toon restarts. The next time the window shows them at once,
 * and only the list is fetched, to see whether there is something new. */
static pthread_mutex_t g_cache = PTHREAD_MUTEX_INITIALIZER;          /* one job at a time in this folder */

static void cache_path(const char * name, char * out, size_t n) {
#ifdef SIM
    const char * d = getenv("TOONUI_DATA_DIR");
    if (d && *d) snprintf(out, n, "%s/wall_cache/%s", d, name);
    else snprintf(out, n, "/tmp/toonui_wall_%d/%s", (int)getpid(), name);
#else
    snprintf(out, n, "/var/volatile/tmp/toonui_wall/%s", name);
#endif
}

static void thumb_path(const wall_photo_t * p, char * out, size_t n) {   /* another version: another file */
    char name[60];
    snprintf(name, sizeof name, "%s_%d.jpg", p->id, p->v);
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
        for (int i = 0; i < g->n && !keep; i++) { thumb_path(&g->p[i], t, sizeof t); keep = !strcmp(p, t); }
        if (!keep) unlink(p);
    }
    closedir(d);
}

/* Decode what is in RAM. Returns how many previews are missing; their files are removed. */
static int gal_thumbs(gal_t * g) {
    char p[300];
    int missing = 0;
    for (int i = 0; i < g->n; i++) {
        if (g->p[i].thumb.px) continue;
        thumb_path(&g->p[i], p, sizeof p);
        if (file_there(p)) gal_thumb(p, &g->p[i].thumb);
        if (!g->p[i].thumb.px) { unlink(p); missing++; }
    }
    return missing;
}

/* The missing ones with one curl: one connection, so one TLS handshake (1 to 2 s on a Toon 1) */
static void gal_fetch(const gal_t * g) {
    size_t cap = 512 + (size_t)g->n * 520, o;
    char * cmd = malloc(cap), p[300];
    int k = 0;
    if (!cmd) return;
    o = (size_t)snprintf(cmd, cap, WALL_CURL "--max-time 60");
    for (int i = 0; i < g->n; i++) {
        if (g->p[i].thumb.px) continue;
        thumb_path(&g->p[i], p, sizeof p);
        o += (size_t)snprintf(cmd + o, cap - o, " -o '%s' '%s/thumb/%s.jpg'", p, base_url(), g->p[i].id);
        if (o >= cap) { free(cmd); return; }
        k++;
    }
    fprintf(stderr, "[wall] fetching %d previews\n", k);
    if (k && bg_system(cmd) != 0) fprintf(stderr, "[wall] not all previews could be fetched\n");
    free(cmd);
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
    pthread_mutex_lock(&g_cache);
    cache_path("index.json", list, sizeof list);
    gal_t * g = calloc(1, sizeof *g);
    if (g && wallpaper_own_path(p, sizeof p)) gal_thumb(p, &g->own);

    /* 1. what is in RAM */
    char * old = read_text(list, 16384);
    int shown = 0;
    if (g && old && gal_list(g, old) > 0 && gal_thumbs(g) == 0) {
        g->ok = shown = 1;
        gal_give(g, gen, 0);
        g = calloc(1, sizeof *g);                                    /* its own photo comes from the first one */
    } else if (g) { for (int i = 0; i < g->n; i++) free(g->p[i].thumb.px); memset(g->p, 0, sizeof g->p); g->n = 0; }

    /* 2. is there something new? */
    tmp_path("list.json", tmp, sizeof tmp);
    snprintf(cmd, sizeof cmd, WALL_CURL "--max-time 20 -o '%s' '%s/index.json'", tmp, base_url());
    char * json = g && bg_system(cmd) == 0 ? read_text(tmp, 16384) : NULL;
    if (json && gal_list(g, json) > 0 && !(shown && !strcmp(old, json))) {
        cache_path("", p, sizeof p);
        snprintf(cmd, sizeof cmd, "mkdir -p '%s'", p);
        bg_system(cmd);
        if (gal_thumbs(g) > 0) gal_fetch(g);
        int missing = gal_thumbs(g);
        cache_drop_old(g);
        /* kept only when it is complete: else the missing ones are tried again the next time */
        if (missing) unlink(list); else copy_to(tmp, list);
        g->ok = 1;
        fprintf(stderr, "[wall] gallery: %d photos, %d previews missing\n", g->n, missing);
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
    pthread_mutex_unlock(&g_cache);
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
    g_gal.gen++;
    g_gal.busy = 0;
    pthread_mutex_unlock(&g_mtx);
    gal_free(g);
    gal_free(g2);
}
