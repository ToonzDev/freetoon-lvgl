/* waste_providers.c - the list of waste collectors (see waste_providers.h). */
#include "waste_providers.h"
#include "bgjob.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <pthread.h>
#include <sys/stat.h>

static waste_prov_t g_prov[WASTE_PROV_MAX];
static int g_n = 0;
static waste_prov_t g_new[WASTE_PROV_MAX];          /* what the thread fetched, until the UI thread takes it over */
static volatile int g_new_n = 0, g_ready = 0, g_busy = 0;
static long g_last_good = 0;
static int g_inited = 0;

/* The value of the JSON string that starts at `p` (just after its opening quote) up to the closing quote; a
 * backslash escape is unescaped (\" and \/). Returns the pointer after the closing quote, or NULL. */
static const char * json_str(const char * p, char * out, size_t n) {
    size_t j = 0;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        if (j + 1 < n) out[j++] = *p;
        p++;
    }
    out[j] = 0;
    return *p == '"' ? p + 1 : NULL;
}

static int group_of(const waste_prov_t * x) { return !strcmp(x->id, "33") ? 0 : !strcmp(x->id, "0") ? 2 : 1; }

static int by_name(const void * a, const void * b) {
    const waste_prov_t * x = (const waste_prov_t *)a, * y = (const waste_prov_t *)b;
    int xg = group_of(x), yg = group_of(y);                       /* the generic plugin first, extra dates last */
    if (xg != yg) return xg - yg;
    return strcasecmp(x->name, y->name);
}

static int parse_into(const char * json, waste_prov_t * arr, int max) {
    int n = 0;
    if (!json) return 0;
    const char * p = json;
    while (n < max) {
        const char * fn = strstr(p, "\"friendlyName\"");
        if (!fn) break;
        const char * q = strchr(fn + 14, '"');                    /* opening quote of the name */
        if (!q) break;
        waste_prov_t * w = &arr[n];
        memset(w, 0, sizeof *w);
        q = json_str(q + 1, w->name, sizeof w->name);
        if (!q) break;
        const char * next = strstr(q, "\"friendlyName\"");       /* this entry ends where the next begins */
        const char * pr = strstr(q, "\"provider\"");
        if (!pr || (next && pr > next)) { p = q; continue; }
        const char * v = strchr(pr + 10, '"');
        if (!v || !json_str(v + 1, w->id, sizeof w->id)) break;
        const char * dt = strstr(q, "\"data\"");
        if (dt && (!next || dt < next)) {
            const char * end = strchr(dt, ']');
            const char * sub = strstr(dt, "\"zipcode\"");
            if (sub && end && sub < end) w->flags |= WPF_ZIP;
            sub = strstr(dt, "\"ICSId\"");
            if (sub && end && sub < end) w->flags |= WPF_ICSID;
            sub = strstr(dt, "\"city\"");
            if (sub && end && sub < end) w->flags |= WPF_CITY;
        }
        const char * inf = strstr(q, "\"info\"");
        if (inf && (!next || inf < next)) {
            const char * iq = strchr(inf + 6, '"');
            if (iq) json_str(iq + 1, w->info, sizeof w->info);
        }
        w->kind = WPK_FIELDS;
        if (!w->flags) {
            if (!strcmp(w->id, "0")) w->kind = WPK_EXTRA;
            else if (strstr(w->info, "ICSUrl")) w->kind = WPK_LINKFILE;
            else w->kind = WPK_COPYFILE;
        }
        n++;
        p = next ? next : q + strlen(q);
    }
    qsort(arr, (size_t)n, sizeof arr[0], by_name);
    return n;
}

int waste_prov_parse(const char * json) {
    g_inited = 1;
    g_n = parse_into(json, g_prov, WASTE_PROV_MAX);
    return g_n;
}

int waste_prov_init(void) {
    if (g_inited) return g_n;
    g_inited = 1;
    FILE * f = fopen(WASTE_PROV_CACHE, "r");
    if (!f) return g_n;
    struct stat sb;
    if (stat(WASTE_PROV_CACHE, &sb) == 0) g_last_good = (long)sb.st_mtime;     /* how old the copy is */
    static char body[24576];                                  /* only the UI thread (and the web page, rarely) gets here */
    size_t n = fread(body, 1, sizeof body - 1, f);
    fclose(f);
    body[n] = 0;
    g_n = parse_into(body, g_prov, WASTE_PROV_MAX);
    return g_n;
}

static void * refresh_thread(void * arg) {
    (void)arg;
    bg_thread_begin(BG_PRIO_USER);                            /* somebody is looking at the window */
    extern int http_fetch(const char *, char *, size_t);
    static char body[24576];
    if (http_fetch("https://raw.githubusercontent.com/ToonSoftwareCollective/"
                   "wastecollection_plugins/main/plugin_index.json", body, sizeof body) == 0) {
        int n = parse_into(body, g_new, WASTE_PROV_MAX);
        if (n > 0) {
            FILE * f = fopen(WASTE_PROV_CACHE ".tmp", "w");   /* kept for the next boot: the list opens at once then */
            if (f) {
                fputs(body, f);
                if (fclose(f) == 0) rename(WASTE_PROV_CACHE ".tmp", WASTE_PROV_CACHE);
            }
            g_new_n = n;
            g_last_good = (long)time(NULL);
            g_ready = 1;
        }
    }
    g_busy = 0;
    return NULL;
}

void waste_prov_refresh_async(int force) {
    if (getenv("WASTE_PROV_NO_NET")) return;
    if (g_busy) return;
    if (!force && g_n > 0 && g_last_good && (long)time(NULL) - g_last_good < WASTE_PROV_MAX_AGE) return;
    g_busy = 1;
    pthread_t th;
    if (pthread_create(&th, NULL, refresh_thread, NULL) != 0) { g_busy = 0; return; }
    pthread_detach(th);
}

int waste_prov_busy(void) { return g_busy; }

void waste_prov_test_busy(int busy) { g_busy = busy; }
void waste_prov_test_deliver(const char * json) { g_new_n = parse_into(json, g_new, WASTE_PROV_MAX); g_ready = g_new_n > 0; }

int waste_prov_poll(void) {
    if (!g_ready) return 0;
    g_ready = 0;
    memcpy(g_prov, g_new, sizeof g_prov);
    g_n = g_new_n;
    g_inited = 1;
    return 1;
}

int waste_prov_count(void) { return g_n; }
const waste_prov_t * waste_prov_get(int i) { return i >= 0 && i < g_n ? &g_prov[i] : NULL; }
int waste_prov_find(const char * id) {
    for (int i = 0; id && i < g_n; i++) if (!strcmp(g_prov[i].id, id)) return i;
    return -1;
}

const char * waste_prov_need(const waste_prov_t * p) {
    if (!p) return "";
    if (p->flags & WPF_ZIP)   return tr("Postcode en huisnummer", "Postcode and house number");
    if (p->flags & WPF_ICSID) return tr("Kalendernummer", "Calendar number");
    if (p->flags & WPF_CITY)  return tr("Plaats en straat", "Place and street");
    if (p->kind == WPK_LINKFILE) return tr("Link in bestand", "Link in a file");
    if (p->kind == WPK_COPYFILE) return tr("Bestand kopi\xc3\xab" "ren", "Copy a file");
    return tr("Extra datums", "Extra dates");
}

int waste_prov_group(const waste_prov_t * p) {
    if (!p) return 2;
    if (p->flags & WPF_ZIP) return 0;
    if (p->flags & WPF_ICSID) return 1;
    return 2;
}
