/* tile_app.c - see tile_app.h. */
#define _GNU_SOURCE
#include "tile_app.h"
#include "ft_tile_api.h"
#include "tile_slots.h"
#include "data_dir.h"
#include "display.h"
#include "theme.h"
#include "i18n.h"
#include "settings.h"
#include "boxtalk.h"
#include "weather.h"
#include "buienradar_rain.h"
#include "energy.h"
#include "wastecollection.h"
#include "wastekind.h"
#include "switch_sched_core.h"
#include "switch_schedule.h"
#include "msgstore.h"
#include "screens.h"
#include "platform.h"
#include "wallpaper.h"
#include <dlfcn.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MODS_MAX   16          /* app libraries seen in this run */
#define TILES_MAX  20          /* app tiles on the home screen, and the (at most 4) blocks on the dim screen */
#define TICK_MS    50          /* at most 20 steps a second */
#define TICK_SHARE 5           /* a step may take 1/5 of the time: a slow tile gets fewer steps */
#define DIM_TICK_MS 200        /* the dim screen is on all day and night: 5 steps a second, 1/10 of the time */
#define DIM_SHARE   10
#define MIN_FREE_KB 12000      /* less memory than this: no new library */

enum { ST_OFF = 0, ST_OK, ST_OLD_APP, ST_OLD_FT, ST_BAD, ST_CRASHED, ST_MEMORY };

typedef struct {
    char id[INTEG_ID_MAX];
    long mtime, size; unsigned long ino;    /* of the file that is loaded */
    const ft_tile_plugin_t * p, * d;        /* its tile, its block for the dim screen; NULL: it has not */
    void * h;
    int state;                              /* ST_... */
    uintptr_t lo, hi;                       /* where its code is */
} mod_t;
static mod_t g_mod[MODS_MAX];
static int   g_nmod;
static volatile int g_rescan;

typedef struct {
    lv_obj_t * tile, * root;
    mod_t *    m;
    const ft_tile_plugin_t * p;
    int        dim;                         /* a block on the dim screen */
    void *     self;
    ft_tile_ctx_t ctx;
    int        shown;
    uint32_t   todo;                        /* FT_DATA_... bits it has not seen */
    uint32_t   last, period;                /* of its steps, ms */
    uint32_t   us;                          /* what a step takes with its drawing, on average */
    uint32_t   draw_from, draw_us;          /* the drawing since the last step */
    int        drawing;
    int        slow;                        /* so many slow steps in a row */
} inst_t;
static inst_t g_in[TILES_MAX];
static lv_timer_t * g_timer;

/* ---- the guard --------------------------------------------------------------------------------------------- */
typedef struct { char id[INTEG_ID_MAX]; int crashed; } mark_t;       /* crashed: set by the crash handler. A kill or an update says nothing about the app */
static mark_t   g_nomark;
static mark_t * g_mark = &g_nomark;         /* the shared file; without it only this process knows */
static __thread int t_ui;                   /* 1 on the thread the apps run on */

static const char * data_dir(void) { const char * d = getenv("TOONUI_DATA_DIR"); return d && *d ? d : data_dir_default(); }
static const char * mark_path(char * b, size_t n) {
#ifdef SIM
    snprintf(b, n, "%s/apptile.run", data_dir());
#else
    snprintf(b, n, "/var/volatile/tmp/toonui_apptile.run");
#endif
    return b;
}
static const char * off_path(char * b, size_t n) { snprintf(b, n, "%s/toonui_apptiles_off.cfg", data_dir()); return b; }

static mod_t * enter(mod_t * m) {           /* this app's code runs now; returns who was running (a tile inside a tile's call) */
    static mod_t * now;
    mod_t * was = now;
    now = m;
    if (m) snprintf(g_mark->id, sizeof g_mark->id, "%s", m->id);
    else g_mark->id[0] = 0;
    __sync_synchronize();
    return was;
}
#define RUN(m, call) do { mod_t * was_ = enter(m); call; enter(was_); } while (0)

void tile_app_crashed_at(const void * pc, const void * lr) {
    if (g_mark->id[0] && t_ui) { g_mark->crashed = 1; return; }
    g_mark->id[0] = 0;                       /* another thread crashed while an app was drawing */
    const uintptr_t at[2] = { (uintptr_t)pc, (uintptr_t)lr };
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < g_nmod; i++)
            if (at[k] && at[k] >= g_mod[i].lo && at[k] < g_mod[i].hi) {
                for (size_t c = 0; c < sizeof g_mark->id; c++) g_mark->id[c] = g_mod[i].id[c];
                g_mark->crashed = 1;
                return;
            }
}

static int so_path(const char * id, char * out, size_t n, struct stat * st) {
#ifdef SIM
#  ifdef TOON1
    const char * arch = "sim1";
#  else
    const char * arch = "sim";
#  endif
#elif defined(TOON1)
    const char * arch = "toon1";
#else
    const char * arch = "toon2";
#endif
    if (!id || !id[0] || strchr(id, '/') || strchr(id, ':') || id[0] == '.') return 0;
    const char * root = getenv("TOONUI_INTEG_ROOT");
    int k = snprintf(out, n, "%s/%s/%s_tile.%s.so", root && *root ? root : "/mnt/data/integrations", id, id, arch);
    return k > 0 && (size_t)k < n && stat(out, st) == 0 && S_ISREG(st->st_mode);
}

/* The list of tiles that are off: a line "<id> <time> <size>" of the file that crashed; an update makes another file. */
static int off_has(const char * id, const struct stat * st) {
    char p[300], line[160], name[INTEG_ID_MAX + 1];
    long t, z;
    int hit = 0;
    FILE * f = fopen(off_path(p, sizeof p), "r");
    if (!f) return 0;
    while (!hit && fgets(line, sizeof line, f))
        hit = sscanf(line, "%48s %ld %ld", name, &t, &z) == 3 && !strcmp(name, id) && t == (long)st->st_mtime && z == (long)st->st_size;
    fclose(f);
    return hit;
}
static struct { char id[INTEG_ID_MAX]; long mtime, size; } g_off;    /* the one of the last run, also when the flash is full */
static void off_set(const char * id, const struct stat * st) {      /* st NULL: out of the list */
    char p[300], tmp[310], line[160], keep[2048] = "";
    size_t o = 0, k = strlen(id);
    if (st) { snprintf(g_off.id, sizeof g_off.id, "%s", id); g_off.mtime = (long)st->st_mtime; g_off.size = (long)st->st_size; }
    else if (!strcmp(g_off.id, id)) g_off.id[0] = 0;
    FILE * f = fopen(off_path(p, sizeof p), "r");
    if (f) {
        while (fgets(line, sizeof line, f))
            if ((strncmp(line, id, k) || line[k] != ' ') && o + strlen(line) < sizeof keep) { strcpy(keep + o, line); o += strlen(line); }
        fclose(f);
    }
    if (st && o + 120 < sizeof keep) o += (size_t)snprintf(keep + o, sizeof keep - o, "%s %ld %ld\n", id, (long)st->st_mtime, (long)st->st_size);
    if (!o) { unlink(p); return; }
    snprintf(tmp, sizeof tmp, "%s.new", p);
    f = fopen(tmp, "w");
    if (!f) return;
    int ok = fputs(keep, f) >= 0 && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) == 0 && ok) rename(tmp, p); else unlink(tmp);
}

static const char * app_name(const char * id) {
    const integration_meta_t * m = tile_slots_integration_by_id(id);
    return m ? tile_slots_integration_name(m) : id;
}

void tile_app_init(void) {
    char p[300];
    t_ui = 1;
    mark_path(p, sizeof p);
    mark_t last = { .crashed = 0 };
    int fd = open(p, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd >= 0) {
        if (read(fd, &last, sizeof last) != (ssize_t)sizeof last) memset(&last, 0, sizeof last);
        close(fd);
    }
    fd = open(p, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return;
    if (write(fd, &last, sizeof last) == (ssize_t)sizeof last) {          /* as big as the map */
        void * a = mmap(NULL, sizeof(mark_t), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (a != MAP_FAILED) g_mark = a;
    }
    close(fd);
    char id[INTEG_ID_MAX];
    memcpy(id, g_mark->id, sizeof id);
    id[sizeof id - 1] = 0;
    if (!g_mark->crashed) id[0] = 0;
    memset(g_mark, 0, sizeof *g_mark);
    struct stat st;
    if (!id[0] || !so_path(id, p, sizeof p, &st)) return;
    off_set(id, &st);
    char text[320];
    snprintf(text, sizeof text, tr("De tegel van de app %s liet FreeToon vastlopen en staat nu uit. Tik op de tegel op het hoofdscherm om het "
                                   "opnieuw te proberen, of werk de app bij in de Marktplaats.",
                                   "The tile of the app %s made FreeToon crash and is off now. Tap the tile on the home screen to try again, or "
                                   "update the app in the Marketplace."), app_name(id));
    fprintf(stderr, "[apptile] %s crashed in the last run: switched off\n", id);
    msgstore_create_later("system", "app", text);
}

/* ---- the library ------------------------------------------------------------------------------------------- */
/* Where the code is that `fn` is in. (From /proc: dl_iterate_phdr and dladdr are not in the baseline of the Toons, abi-baseline-*.txt.) */
static void code_range(uintptr_t fn, uintptr_t * lo, uintptr_t * hi) {
    FILE * f = fopen("/proc/self/maps", "r");
    char l[512];
    unsigned long a, b;
    while (f && fgets(l, sizeof l, f))
        if (sscanf(l, "%lx-%lx", &a, &b) == 2 && fn >= a && fn < b) { *lo = a; *hi = b; break; }
    if (f) fclose(f);
}

static long free_kb(void) {
    FILE * f = fopen("/proc/meminfo", "r");
    char line[96];
    long v, avail = -1, sum = 0;
    if (!f) return -1;
    while (fgets(line, sizeof line, f)) {
        if (sscanf(line, "MemAvailable: %ld", &v) == 1) avail = v;
        else if (sscanf(line, "MemFree: %ld", &v) == 1 || sscanf(line, "Buffers: %ld", &v) == 1 || sscanf(line, "Cached: %ld", &v) == 1) sum += v;
    }
    fclose(f);
    return avail >= 0 ? avail : sum;        /* kernel 2.6.36 has no MemAvailable */
}

/* NULL: a tile (or a block for the dim screen) that this FreeToon can use; else why not, and the state. */
static const char * refuse(mod_t * m, const ft_tile_plugin_t * p) {
    m->state = ST_BAD;
    if (p->magic != FT_TILE_MAGIC) return "no tile in it";
    if (p->api_version > FT_TILE_API_VERSION) { m->state = ST_OLD_FT; return "made for a newer FreeToon"; }
    if (p->lvgl_version != FT_TILE_LVGL_VERSION || p->sz_obj != sizeof(lv_obj_t) || p->sz_style != sizeof(lv_style_t) ||
        p->sz_color != sizeof(lv_color_t) || p->sz_font != sizeof(lv_font_t)) { m->state = ST_OLD_APP; return "made with another LVGL or lv_conf.h"; }
    if (p->size < offsetof(ft_tile_plugin_t, destroy) + sizeof p->destroy || !p->id || strcmp(p->id, m->id) || !p->create || !p->destroy)
        return "incomplete, or another id than its folder";
    m->state = ST_OK;
    return NULL;
}

static void mod_load(mod_t * m, const char * path, const struct stat * st) {
    m->mtime = (long)st->st_mtime; m->size = (long)st->st_size; m->ino = (unsigned long)st->st_ino;
    m->p = m->d = NULL;
    m->lo = m->hi = 0;
    if (off_has(m->id, st) || (!strcmp(g_off.id, m->id) && g_off.mtime == m->mtime && g_off.size == m->size)) { m->state = ST_CRASHED; return; }
    long kb = free_kb();
    if (kb >= 0 && kb < MIN_FREE_KB) { m->state = ST_MEMORY; fprintf(stderr, "[apptile] %s: %ld KB free, not loaded\n", m->id, kb); return; }
    void * h;
    const char * why = NULL;
    m->state = ST_BAD;
    RUN(m, h = dlopen(path, RTLD_NOW | RTLD_LOCAL));
    if (!h) { fprintf(stderr, "[apptile] %s: %s\n", m->id, dlerror()); return; }
    const ft_tile_plugin_t * p = dlsym(h, FT_TILE_SYMBOL), * d = dlsym(h, FT_DIM_SYMBOL);
    if (!p && !d) why = "no tile in it";
    if (p) why = refuse(m, p);
    if (d && !why) why = refuse(m, d);
    if (why) { fprintf(stderr, "[apptile] %s refused: %s\n", m->id, why); dlclose(h); return; }
    code_range((uintptr_t)(p ? p : d)->create, &m->lo, &m->hi);
    m->p = p;
    m->d = d;
    m->h = h;
    fprintf(stderr, "[apptile] %s loaded (API %u, %ld KB:%s%s)\n", m->id, (unsigned)(p ? p : d)->api_version, m->size / 1024, p ? " tile" : "", d ? " dim" : "");
}

/* Its tiles are gone already. Without the dlclose, dlopen() of the same path would give the old library again. */
static void mod_unload(mod_t * m) {
    if (m->h) dlclose(m->h);
    m->h = NULL;
    m->p = m->d = NULL;
    m->lo = m->hi = 0;
    m->state = ST_OFF;
}

static mod_t * mod_get(const char * id) {    /* NULL: this app has no tile of its own */
    for (int i = 0; i < g_nmod; i++) if (!strcmp(g_mod[i].id, id)) return g_mod[i].state == ST_OFF ? NULL : &g_mod[i];
    if (g_nmod >= MODS_MAX) return NULL;
    mod_t * m = &g_mod[g_nmod];
    memset(m, 0, sizeof *m);
    snprintf(m->id, sizeof m->id, "%s", id);
    g_nmod++;
    char p[300];
    struct stat st;
    if (so_path(id, p, sizeof p, &st)) mod_load(m, p, &st);
    return m->state == ST_OFF ? NULL : m;
}
int tile_app_has(const char * id) {
    char p[300];
    struct stat st;
    return so_path(id, p, sizeof p, &st);
}
int tile_app_dim_size(const char * id, int * w, int * h) {
    mod_t * m = id && id[0] && !strchr(id, ':') ? mod_get(id) : NULL;
    if (!m || m->state != ST_OK || !m->d) return 0;
    *w = (int)m->d->min_w; *h = (int)m->d->min_h;
    return 1;
}

/* ---- the tiles --------------------------------------------------------------------------------------------- */
static inst_t * inst_of(const lv_obj_t * tile) {
    for (int i = 0; i < TILES_MAX; i++) if (g_in[i].root && g_in[i].tile == tile) return &g_in[i];
    return NULL;
}
static void on_root_gone(lv_event_t * e) {
    lv_obj_t * o = lv_event_get_target(e);
    for (int i = 0; i < TILES_MAX; i++) {
        inst_t * t = &g_in[i];
        if (t->root != o) continue;
        const inst_t was = *t;
        memset(t, 0, sizeof *t);
        if (was.self) RUN(was.m, was.p->destroy(was.self));
    }
}

static uint32_t cpu_us(void) { struct timespec t; clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t); return (uint32_t)(t.tv_sec * 1000000u + t.tv_nsec / 1000); }

/* The round corners of the tile, over what the app drew: a frame in the colour of the screen, round inside. Not with
 * clip_corner: then LVGL believes that nothing in the tile covers what is under it, and draws all of that for every bit
 * that moves (on a Toon 1 half of the work). */
static void corners(lv_obj_t * o, lv_draw_ctx_t * d) {
    const lv_coord_t r = lv_obj_get_style_radius(o, 0);
    lv_area_t a, c;
    lv_obj_get_coords(o, &a);
    if (r < 1 || !_lv_area_intersect(&c, d->clip_area, &a)) return;
    if ((c.x1 > a.x1 + r && c.x2 < a.x2 - r) || (c.y1 > a.y1 + r && c.y2 < a.y2 - r)) return;
    lv_draw_rect_dsc_t f;
    lv_draw_rect_dsc_init(&f);
    f.bg_opa = LV_OPA_TRANSP;
    f.border_color = lv_obj_get_style_bg_color(lv_obj_get_screen(o), 0);
    f.border_width = r;
    f.radius = 2 * r;
    lv_area_increase(&a, r, r);
    const lv_area_t * was = d->clip_area;
    d->clip_area = &c;
    lv_draw_rect(d, &f, &a);
    d->clip_area = was;
}

/* LVGL draws its objects later, with the app's own pictures and fonts: a crash then is the app's too. An area that one of
 * the app's objects covers (a sky) is drawn from that object on: root then gets no DRAW_MAIN_BEGIN, but always the
 * question COVER_CHECK before it, when the area lies in root. */
#ifdef SIM
static int g_unpaired;
int tile_app_sim_unpaired(void) { return g_unpaired + (g_mark->id[0] != 0); }
#endif
static void on_root_draw(lv_event_t * e) {
    inst_t * t = NULL;
    for (int i = 0; i < TILES_MAX && !t; i++) if (g_in[i].root == lv_event_get_target(e)) t = &g_in[i];
    int begin = lv_event_get_code(e) != LV_EVENT_DRAW_POST_END;
    enter(t && t->self && begin ? t->m : NULL);
    if (!t) return;
    if (begin) {
        if (!t->drawing) t->draw_from = cpu_us();
        t->drawing = 1;
        return;
    }
#ifdef SIM
    if (!t->drawing) g_unpaired++;
#endif
    if (t->drawing) t->draw_us += cpu_us() - t->draw_from;
    t->drawing = 0;
    if (!t->dim) corners(t->root, lv_event_get_draw_ctx(e));
}

static void say(inst_t * t, const char * text) {       /* why it is not there */
    lv_obj_clean(t->root);
    lv_obj_t * l = lv_label_create(t->root);
    lv_obj_set_style_text_font(l, SF(14), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(t->dim ? 0xc4dcee : THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(l, t->ctx.w - 2 * SX(10));
    lv_label_set_text_fmt(l, "%s\n%s", app_name(t->m->id), text);
    lv_obj_center(l);
}

/* A plain object is clickable in LVGL: a decoration would then take the taps and the long press of the tile. On the dim
 * screen nothing is (`all`): a tap there wakes the Toon. */
static void no_clicks(lv_obj_t * o, int all) {
    for (uint32_t i = 0; i < lv_obj_get_child_cnt(o); i++) {
        lv_obj_t * c = lv_obj_get_child(o, (int32_t)i);
        if (all || (lv_obj_check_type(c, &lv_obj_class) && !(c->spec_attr && c->spec_attr->event_dsc_cnt))) lv_obj_clear_flag(c, LV_OBJ_FLAG_CLICKABLE);
        no_clicks(c, all);
    }
}

static const ft_host_t g_host, g_host_dim;
static void inst_make(lv_obj_t * tile, mod_t * m, int dim, int cw, int ch) {
    inst_t * t = NULL;
    for (int i = 0; i < TILES_MAX && !t; i++) if (!g_in[i].root) t = &g_in[i];
    if (!t) return;
    memset(t, 0, sizeof *t);
    lv_obj_update_layout(tile);
    const int w = lv_obj_get_width(tile), h = lv_obj_get_height(tile);
    t->tile = tile; t->m = m; t->dim = dim;
    const ft_tile_plugin_t * p = t->p = dim ? m->d : m->p;
    lv_obj_t * r = t->root = lv_obj_create(tile);
    lv_obj_remove_style_all(r);
    lv_obj_add_flag(r, LV_OBJ_FLAG_IGNORE_LAYOUT);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(r, w, h);
    lv_obj_set_style_border_width(tile, 0, 0);           /* the coloured edge of what it showed before */
    lv_obj_set_pos(r, -lv_obj_get_style_pad_left(tile, 0), -lv_obj_get_style_pad_top(tile, 0));
    lv_obj_set_style_radius(r, lv_obj_get_style_radius(tile, 0), 0);
    lv_obj_move_to_index(r, 0);                          /* under the dots of a tile that rotates */
    lv_obj_add_event_cb(r, on_root_gone, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(r, on_root_draw, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_event_cb(r, on_root_draw, LV_EVENT_DRAW_MAIN_BEGIN, NULL);
    lv_obj_add_event_cb(r, on_root_draw, LV_EVENT_DRAW_POST_END, NULL);
    t->ctx = (ft_tile_ctx_t){ .size = sizeof t->ctx, .parent = r, .w = w, .h = h,
        .cells_w = (w * 12 + DISP_HOR / 2) / DISP_HOR, .cells_h = (h * 8 + DISP_VER / 2) / DISP_VER,
        .toon = DISP_HOR < DESIGN_HOR ? 1 : 2, .corner_w = cw, .corner_h = ch, .host = dim ? &g_host_dim : &g_host };
    switch (m->state) {
    case ST_OK: break;
    case ST_CRASHED: say(t, dim ? tr("liep vast en staat uit. Werk de app bij, of installeer hem opnieuw.", "crashed and is off. Update the app, or install it again.")
                                : tr("liep vast en staat uit. Tik om het opnieuw te proberen.", "crashed and is off. Tap to try again.")); return;
    case ST_OLD_APP: say(t, tr("Werk deze app bij in de Marktplaats.", "Update this app in the Marketplace.")); return;
    case ST_OLD_FT:  say(t, tr("heeft een nieuwere FreeToon nodig.", "needs a newer FreeToon.")); return;
    case ST_MEMORY:  say(t, tr("Te weinig geheugen vrij.", "Not enough free memory.")); return;
    default:         say(t, tr("kan niet worden geladen.", "cannot be loaded.")); return;
    }
    if (t->ctx.cells_w < p->min_w || t->ctx.cells_h < p->min_h) {
        char b[80];
        snprintf(b, sizeof b, tr("Maak deze tegel groter (minstens %d x %d).", "Make this tile bigger (at least %d x %d)."), (int)p->min_w, (int)p->min_h);
        say(t, b);
        return;
    }
    RUN(m, t->self = p->create(&t->ctx));
    if (!t->self) { say(t, tr("kan niet worden getoond.", "cannot be shown.")); return; }
    no_clicks(r, dim);
    t->todo = FT_DATA_ALL;
    t->period = dim ? DIM_TICK_MS : TICK_MS;
}

/* An app that is gone is not "off" any more: who installs it again gets a new try. */
static void off_clean(void) {
    char p[300], line[160], name[INTEG_ID_MAX + 1], gone[8][INTEG_ID_MAX + 1];
    int n = 0;
    struct stat st;
    FILE * f = fopen(off_path(p, sizeof p), "r");
    if (!f) return;
    while (n < 8 && fgets(line, sizeof line, f))
        if (sscanf(line, "%48s", name) == 1 && !so_path(name, p, sizeof p, &st)) memcpy(gone[n++], name, sizeof name);
    fclose(f);
    while (n > 0) off_set(gone[--n], NULL);
}

/* After an install, update or removal: other files. The tiles are made again at this refresh. */
static void rescan(void) {
    g_rescan = 0;
    off_clean();
    for (int i = 0; i < g_nmod; i++) {
        mod_t * m = &g_mod[i];
        char p[300];
        struct stat st;
        int there = so_path(m->id, p, sizeof p, &st);
        if (there && m->state != ST_OFF && m->state != ST_MEMORY && m->mtime == (long)st.st_mtime && m->size == (long)st.st_size && m->ino == (unsigned long)st.st_ino) continue;
        if (!there && m->state == ST_OFF) continue;
        if (!there && !strcmp(g_off.id, m->id)) g_off.id[0] = 0;
        for (int k = 0; k < TILES_MAX; k++) if (g_in[k].root && g_in[k].m == m) lv_obj_del(g_in[k].root);
        mod_unload(m);
        if (there) mod_load(m, p, &st);
    }
}
void tile_app_rescan(void) { g_rescan = 1; }

int tile_app_render(lv_obj_t * tile, const char * id, int corner_w, int corner_h) {
    if (g_rescan) rescan();
    inst_t * t = inst_of(tile);
    mod_t * m = id && id[0] && !strchr(id, ':') ? mod_get(id) : NULL;
    if (m && m->state == ST_OK && !m->p) m = NULL;       /* a block for the dim screen only */
    if (t && t->m != m) { lv_obj_del(t->root); t = NULL; }
    if (!m) return 0;
    if (!t) { inst_make(tile, m, 0, corner_w, corner_h); t = inst_of(tile); }
    return t != NULL;
}

static uint32_t g_dim_bg;                                /* the colour behind a block */
int tile_app_render_dim(lv_obj_t * box, const char * id, int has_values, uint32_t bg) {
    if (g_rescan) rescan();
    /* the dim screen is made once and kept: another theme, photo or language makes the blocks again */
    static unsigned look;
    const unsigned now = 1u | (unsigned)(theme_index() & 15) << 1 | (unsigned)(settings.language & 3) << 5 | (wallpaper_img() ? 1u << 7 : 0) | (bg << 8);
    if (now != look) {
        look = now;
        g_dim_bg = bg;
        for (int i = 0; i < TILES_MAX; i++) if (g_in[i].root && g_in[i].dim) lv_obj_del(g_in[i].root);
    }
    inst_t * t = inst_of(box);
    mod_t * m = id && id[0] && !strchr(id, ':') ? mod_get(id) : NULL;
    if (m && (m->state == ST_OK ? !m->d : has_values)) m = NULL;     /* its value, as every app */
    if (t && t->m != m) { lv_obj_del(t->root); t = NULL; }
    if (!m) return 0;
    if (!t) { inst_make(box, m, 1, 0, 0); t = inst_of(box); }
    return t != NULL;
}

int tile_app_tap(lv_obj_t * tile) {
    inst_t * t = inst_of(tile);
    if (!t) return 0;
    mod_t * m = t->m;
    if (m->state == ST_CRASHED) {                        /* once more */
        char p[300];
        struct stat st;
        off_set(m->id, NULL);
        for (int k = 0; k < TILES_MAX; k++) if (g_in[k].root && g_in[k].m == m) lv_obj_del(g_in[k].root);
        mod_unload(m);
        if (so_path(m->id, p, sizeof p, &st)) mod_load(m, p, &st);
        return 1;                                        /* the caller refreshes: it is made again then */
    }
    if (!t->self || !t->p->tap) return 0;
    RUN(m, t->p->tap(t->self));
    return 1;
}

/* ---- data -------------------------------------------------------------------------------------------------- */
static float digits(float v, int k) { return (float)(int)(v * (float)k + (v < 0 ? -0.5f : 0.5f)) / (float)k; }      /* rounded to 1/k */
static int hhmm(const char * s) { int h, m; return sscanf(s, "%d:%d", &h, &m) == 2 ? h * 60 + m : -1; }

static void get_weather(ft_weather_t * o) {
    memset(o, 0, sizeof *o);
    o->size = sizeof *o;
    o->temp_c = o->feel_c = o->rain_mm_h = NAN;
    o->wind_bft = o->wind_deg = -1;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    weather_lock();
    if (weather_state.connected) {
        o->valid = 1;
        snprintf(o->icon, sizeof o->icon, "%.1s", weather_state.current_icon);
        o->temp_c = digits(weather_state.current_temp, 10);
        o->feel_c = digits(weather_state.feel_temp, 10);
        const weather_day_t * d = &weather_state.days[0];
        if (weather_state.day_count > 0) {
            o->wind_bft = d->wind_bft; o->wind_deg = d->wind_deg;
            for (int i = 0; i < d->hour_count && i < 24; i++)
                if (atoi(d->hours[i].label) == tm.tm_hour) { o->wind_bft = d->hours[i].wind_bft; o->wind_deg = d->hours[i].wind_deg; }
        }
    }
    weather_unlock();
    static buienradar_rain_snapshot_t rain;              /* big: not on the stack */
    buienradar_rain_get_snapshot(&rain);
    if (rain.is_valid && rain.count_3h > 0) {            /* the 5 minutes of now */
        int t = tm.tm_hour * 60 + tm.tm_min;
        o->rain_mm_h = 0;
        for (int i = 0; i < rain.count_3h; i++) {
            int a = hhmm(rain.points_3h[i].time_str), d = a < 0 ? -1 : (t - a + 1440) % 1440;
            if (d >= 0 && d < 5) o->rain_mm_h = digits(rain.points_3h[i].mm, 10);
        }
    }
    double lat, lon;
    long up, down;
    sched_location(&lat, &lon);
    if (ss_sun(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, lat, lon, &up, &down) == 0) {
        time_t a = up, b = down;
        struct tm x;
        strftime(o->sunrise, sizeof o->sunrise, "%H:%M", localtime_r(&a, &x));
        strftime(o->sunset, sizeof o->sunset, "%H:%M", localtime_r(&b, &x));
        o->is_day = now >= a && now < b;
    } else o->is_day = tm.tm_hour >= 8 && tm.tm_hour < 20;
}

static void get_thermostat(ft_thermostat_t * o) {
    memset(o, 0, sizeof *o);
    o->size = sizeof *o;
    toon_state_t s;
    boxtalk_get_snapshot(&s);
    o->valid = s.indoor_temp > 0;
    o->room_c = s.indoor_temp > 0 ? digits(s.indoor_temp, 10) : NAN;
    o->setpoint_c = s.setpoint > 0 ? digits(s.setpoint, 10) : NAN;
    o->burner_on = s.burner_on != 0;
    o->hot_water_on = s.dhw_on != 0;
    o->program = s.active_state >= 0 && s.active_state <= 3 ? s.active_state : FT_PROGRAM_MANUAL;
}

static void get_energy(ft_energy_t * o) {
    memset(o, 0, sizeof *o);
    o->size = sizeof *o;
    o->valid = energy_connected() != 0;
    float e = energy_elec_today_kwh(), g = energy_gas_today_m3();
    o->power_w = o->valid ? digits(energy_power_w(), 1) : NAN;
    o->solar_w = energy_have_solar() ? digits(energy_solar_w(), 1) : NAN;
    o->elec_today_kwh = e >= 0 ? digits(e, 100) : NAN;
    o->gas_today_m3 = g >= 0 ? digits(g, 100) : NAN;
}

static void get_waste(ft_waste_t * o) {
    memset(o, 0, sizeof *o);
    o->size = sizeof *o;
    o->days = -1;
    waste_pickup_t a = { 0 }, b = { 0 };
    int y, m, d;
    if (!waste_state.connected || waste_next_2_pickups(&a, &b) < 1 || sscanf(a.date, "%d-%d-%d", &y, &m, &d) != 3) return;
    time_t now = time(NULL);
    struct tm t, p = { .tm_year = y - 1900, .tm_mon = m - 1, .tm_mday = d, .tm_hour = 12, .tm_isdst = -1 };
    localtime_r(&now, &t);
    t.tm_hour = 12; t.tm_min = t.tm_sec = 0; t.tm_isdst = -1;
    o->days = (int)((long)(mktime(&p) - mktime(&t)) / 43200 + (mktime(&p) >= mktime(&t) ? 1 : -1)) / 2;
    snprintf(o->kinds, sizeof o->kinds, "%s", a.labels);
    o->color = waste_kind_colour(waste_kind_for_label(a.labels), settings.home_light_mode);
}

static int h_light(void) { return settings.home_light_mode != 0; }
static uint32_t h_color(int w) {
    return w == FT_COLOR_TILE ? THEME_CARD_BG : w == FT_COLOR_TEXT_DIM ? THEME_TEXT_DIM : w == FT_COLOR_ACCENT ? THEME_ACCENT_BLUE
         : w == FT_COLOR_SCREEN ? THEME_BG : THEME_TEXT_HI;
}
static int h_light_dim(void) { return 0; }
static uint32_t h_color_dim(int w) {                     /* light on dark, whatever the theme */
    return w == FT_COLOR_TILE || w == FT_COLOR_SCREEN ? g_dim_bg : w == FT_COLOR_TEXT_DIM ? 0xc4dcee : w == FT_COLOR_ACCENT ? 0x66aaff : 0xffffff;
}
static const lv_font_t * h_font(int px) { return SF(px); }
static const char * h_tr(const char * nl, const char * en) { return tr(nl, en); }

static mod_t * g_open_by;
static void open_async(void * u) {                        /* not inside the tile's own code */
    switch ((int)(intptr_t)u) {
    case FT_OPEN_THERMOSTAT: ui_push(screen_thermostat_create()); break;
    case FT_OPEN_WEATHER:    ui_push(screen_forecast_create()); break;
    case FT_OPEN_WASTE:      screen_waste_show(); break;
    case FT_OPEN_ENERGY:     ui_push(screen_stats_create()); break;
    case FT_OPEN_APP:        if (g_open_by) open_integration_by_id(g_open_by->id); break;
    default: break;
    }
}
static void h_open(const char * app, int screen) {
    g_open_by = NULL;
    for (int i = 0; i < g_nmod && app; i++) if (!strcmp(g_mod[i].id, app)) g_open_by = &g_mod[i];
    lv_async_call(open_async, (void *)(intptr_t)screen);
}

/* "key=value" lines in <data>/toonui_app_<id>.cfg */
static int cfg_ok(const char * s) {
    int n = 0;
    for (; s && s[n]; n++) if (!((s[n] >= 'a' && s[n] <= 'z') || (s[n] >= 'A' && s[n] <= 'Z') || (s[n] >= '0' && s[n] <= '9') || s[n] == '_' || s[n] == '-')) return 0;
    return n > 0 && n < INTEG_ID_MAX;
}
static int cfg_load(const char * app, char * path, size_t pn, char * b, size_t n) {
    b[0] = 0;
    if (!cfg_ok(app)) return 0;
    snprintf(path, pn, "%s/toonui_app_%s.cfg", data_dir(), app);
    FILE * f = fopen(path, "r");
    if (f) { b[fread(b, 1, n - 1, f)] = 0; fclose(f); }
    return 1;
}
static char * cfg_line(char * b, const char * key) {
    size_t k = strlen(key);
    for (char * l = b; l && *l; l = strchr(l, '\n') ? strchr(l, '\n') + 1 : NULL)
        if (!strncmp(l, key, k) && l[k] == '=') return l;
    return NULL;
}
static int h_cfg_get(const char * app, const char * key, char * out, int n) {
    char path[300], b[2048], * l;
    if (!out || n < 1) return 0;
    out[0] = 0;
    if (!cfg_ok(key) || !cfg_load(app, path, sizeof path, b, sizeof b) || !(l = cfg_line(b, key))) return 0;
    l += strlen(key) + 1;
    l[strcspn(l, "\n")] = 0;
    snprintf(out, (size_t)n, "%s", l);
    return (int)strlen(out);
}
static int h_cfg_set(const char * app, const char * key, const char * value) {
    char path[300], tmp[310], b[2048], was[256], * l;
    if (!value || strlen(value) > 200 || strchr(value, '\n') || !cfg_ok(key) || !cfg_load(app, path, sizeof path, b, sizeof b)) return 0;
    if (h_cfg_get(app, key, was, sizeof was) == (int)strlen(value) && !strcmp(was, value) && cfg_line(b, key)) return 1;      /* no needless flash write */
    if ((l = cfg_line(b, key)) != NULL) {
        char * e = strchr(l, '\n');
        memmove(l, e ? e + 1 : l + strlen(l), strlen(e ? e + 1 : l + strlen(l)) + 1);
    }
    size_t o = strlen(b);
    if (o + strlen(key) + strlen(value) + 3 > sizeof b) return 0;
    snprintf(b + o, sizeof b - o, "%s=%s\n", key, value);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE * f = fopen(tmp, "w");
    if (!f) return 0;
    int ok = fputs(b, f) >= 0 && fflush(f) == 0 && fsync(fileno(f)) == 0;
    if (fclose(f) == 0 && ok && rename(tmp, path) == 0) return 1;
    unlink(tmp);
    return 0;
}

/* To an app: as much of it as the app knows. What a newer app would know more is 0. */
static void give(void * out, uint32_t n, void * all, uint32_t size) {
    if (!out || n < sizeof n) return;
    uint32_t k = n < size ? n : size;
    *(uint32_t *)all = k;                                    /* every one starts with its size */
    memset(out, 0, n);
    memcpy(out, all, k);
}
static void h_weather(ft_weather_t * o, uint32_t n)       { ft_weather_t a;    get_weather(&a);    give(o, n, &a, sizeof a); }
static void h_thermostat(ft_thermostat_t * o, uint32_t n) { ft_thermostat_t a; get_thermostat(&a); give(o, n, &a, sizeof a); }
static void h_energy(ft_energy_t * o, uint32_t n)         { ft_energy_t a;     get_energy(&a);     give(o, n, &a, sizeof a); }
static void h_waste(ft_waste_t * o, uint32_t n)           { ft_waste_t a;      get_waste(&a);      give(o, n, &a, sizeof a); }

static const ft_host_t g_host = {
    .size = sizeof(ft_host_t), .api_version = FT_TILE_API_VERSION,
    .weather = h_weather, .thermostat = h_thermostat, .energy = h_energy, .waste = h_waste,
    .light_mode = h_light, .color = h_color, .font = h_font, .tr = h_tr, .open = h_open, .cfg_get = h_cfg_get, .cfg_set = h_cfg_set,
};
static const ft_host_t g_host_dim = {
    .size = sizeof(ft_host_t), .api_version = FT_TILE_API_VERSION,
    .weather = h_weather, .thermostat = h_thermostat, .energy = h_energy, .waste = h_waste,
    .light_mode = h_light_dim, .color = h_color_dim, .font = h_font, .tr = h_tr, .open = h_open, .cfg_get = h_cfg_get, .cfg_set = h_cfg_set,
};
int tile_app_cfg_file(const char * id, int remove_it) {
    char p[300], b[8];
    struct stat st;
    if (!cfg_load(id, p, sizeof p, b, sizeof b) || stat(p, &st) != 0) return 0;
    if (remove_it) unlink(p);
    return 1;
}

/* ---- running ------------------------------------------------------------------------------------------------ */
static int seen(const inst_t * t) { return t->self && lv_obj_get_screen(t->root) == lv_scr_act() && lv_obj_is_visible(t->root); }
static void show(inst_t * t, int on) {
    if (t->shown == on) return;
    t->shown = on;
    t->last = lv_tick_get();
    if (t->p->show) RUN(t->m, t->p->show(t->self, on));
}

static void on_tick(lv_timer_t * tm) {
    int any = 0;
    for (int i = 0; i < TILES_MAX; i++) {
        inst_t * t = &g_in[i];
        const uint32_t least = t->dim ? DIM_TICK_MS : TICK_MS;
        if (!t->root || !t->self || !t->p->tick) continue;
        if (!seen(t)) { show(t, 0); continue; }
        any = 1;
        uint32_t ms = lv_tick_elaps(t->last);
        if (!t->shown || ms < t->period) continue;
        t->last = lv_tick_get();
        uint32_t a = cpu_us();
        RUN(t->m, t->p->tick(t->self, ms));
        uint32_t us = cpu_us() - a + t->draw_us;
        t->draw_us = 0;
        if (us > 2 * t->us + 4000) us = 2 * t->us + 4000;        /* once the whole tile (a page change) is not a slow step */
        t->us = (t->us * 7 + us) / 8;
        t->period = t->us * (t->dim ? DIM_SHARE : TICK_SHARE) / 1000;
        if (t->period < least) t->period = least;
        if (t->period > 1000) t->period = 1000;
        if (t->period < 2 * least) { if (t->slow < 20) t->slow = 0; }
        else if (++t->slow == 20) {
            fprintf(stderr, "[apptile] %s: a step with its drawing takes %u us, now every %u ms\n", t->m->id, (unsigned)t->us, (unsigned)t->period);
        }
    }
    if (!any) lv_timer_pause(tm);
}

/* What changed since the last time, as bits. Only asked for while an app tile is on the screen. */
static uint32_t changes(void) {
    static ft_weather_t w; static ft_thermostat_t th; static ft_energy_t e; static ft_waste_t wa;
    static long minute;
    ft_weather_t w2; ft_thermostat_t t2; ft_energy_t e2; ft_waste_t a2;
    uint32_t c = 0;
    long m = (long)(time(NULL) / 60);
    get_weather(&w2); get_thermostat(&t2); get_energy(&e2); get_waste(&a2);
    if (m != minute)                   { minute = m; c |= FT_DATA_CLOCK; }
    if (memcmp(&w, &w2, sizeof w))     { memcpy(&w, &w2, sizeof w); c |= FT_DATA_WEATHER; }
    if (memcmp(&th, &t2, sizeof th))   { memcpy(&th, &t2, sizeof th); c |= FT_DATA_THERMOSTAT; }
    if (memcmp(&e, &e2, sizeof e))     { memcpy(&e, &e2, sizeof e); c |= FT_DATA_ENERGY; }
    if (memcmp(&wa, &a2, sizeof wa))   { memcpy(&wa, &a2, sizeof wa); c |= FT_DATA_WASTE; }
    return c;
}

void tile_app_frame(void) {
    int any = 0, ticks = 0;
    uint32_t every = DIM_TICK_MS;
    for (int i = 0; i < TILES_MAX; i++) if (g_in[i].root && seen(&g_in[i])) any = 1;
    uint32_t c = any ? changes() : 0;
    for (int i = 0; i < TILES_MAX; i++) {
        inst_t * t = &g_in[i];
        if (!t->root || !t->self) continue;
        t->todo |= c;
        int on = seen(t);
        if (on && t->todo && t->p->update) { uint32_t b = t->todo; t->todo = 0; RUN(t->m, t->p->update(t->self, b)); }
        show(t, on);
        if (on && t->p->tick) { ticks = 1; if (!t->dim) every = TICK_MS; }
    }
    if (!ticks) return;
    if (!g_timer) g_timer = lv_timer_create(on_tick, every, NULL);
    else { lv_timer_set_period(g_timer, every); lv_timer_resume(g_timer); }
}

#ifdef SIM
int tile_app_sim_count(void) { int n = 0; for (int i = 0; i < TILES_MAX; i++) n += g_in[i].root && g_in[i].self; return n; }
#endif
