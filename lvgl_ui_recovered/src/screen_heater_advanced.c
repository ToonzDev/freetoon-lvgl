/*
 * Ketel - Alle velden: what an OpenTherm Gateway (OTGW) knows about the boiler, read from its REST API
 * (otgw_api.c: v2, with v1 / v0 as fallback for older firmware), every 4 s.
 *
 * One page, no scrolling. The fields FreeToon knows get a Dutch name and a block:
 *   left   Status (flame, CH, hot water), Meldingen (faults: one green line when there are none), Tellers
 *          (starts and hours of burner and pumps, only when the boiler gives them)
 *   right  Temperaturen, Druk en modulatie
 * Everything else the gateway reports goes in the popup behind the button "Overig (n)" in the header (that
 * popup may scroll). Rows of a field the gateway does not have are left out.
 *
 *   no answer      the last values stay, grey, with the time of the last answer
 *   no otmonitor   the host answers, but is no OTGW
 *   429            the gateway asks for a pause: the values stay, an amber note
 *   API v1 / v0    older firmware: works, amber "oude firmware"
 *
 * Mock-ups: mockups round "otgw_mock". In the simulator: SIM_OTGW_DATA=<scenario> (see otgw_api.c).
 */
#include "screens.h"
#include "i18n.h"
#include "display.h"
#include "otgw_api.h"
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "ui_style.h"
#include "ui_form.h"   /* ui_form_button: the standard button (STYLEGUIDE 9.5) */
#include "ui_lazy.h"   /* set a text only when it changes (idle redraw) */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include <time.h>
#ifndef WASM_BUILD
#include <pthread.h>
#endif

#define MX(x) ((lv_coord_t)((x) * DISP_HOR / 800))     /* the mock-ups are drawn on 800 x 480 */
#define MY(y) ((lv_coord_t)((y) * DISP_VER / 480))
#define ROW_H 26                                       /* mock px */

static lv_obj_t * scr_root = NULL;
static lv_obj_t * body = NULL;                         /* the blocks; rebuilt when what they show changes */
static lv_obj_t * lbl_status = NULL;                   /* the page subtitle */
static lv_obj_t * btn_over = NULL;                     /* "Overig (n)" in the header */
static lv_obj_t * pop_modal = NULL;
static lv_timer_t * refresh_timer = NULL;
static otgw_snap_t last_snap;                          /* what the page shows */
static int         have_snap;                          /* a snapshot has been shown */
static time_t      last_ok;                            /* when it came */
static int         last_rc = -99;                      /* result of the last fetch */
static unsigned    last_sig;                           /* what the body was built from */

/* The OTGW fetch (up to 8 s when the gateway hangs) runs on a short-lived worker thread, never on the LVGL
 * thread. The UI timer only kicks a fetch while this page is the visible one and picks up the result. */
#define FETCH_EVERY_MS 4000
static otgw_snap_t    fetch_snap;                      /* written by the worker */
static volatile int   fetch_busy = 0;                  /* worker running */
static volatile int   fetch_done = 0;                  /* a result waits */
static int            fetch_rc = 0;
static uint32_t       last_kick_ms = 0;
#ifndef WASM_BUILD
static pthread_mutex_t fetch_mtx = PTHREAD_MUTEX_INITIALIZER;

static void * fetch_worker(void * arg) {
    char * host = (char *)arg;
    static otgw_snap_t tmp;                            /* only one worker at a time */
    int rc = otgw_fetch(host, &tmp);
    free(host);
    pthread_mutex_lock(&fetch_mtx);
    if (rc == OTGW_OK) fetch_snap = tmp;
    fetch_rc = rc;
    fetch_done = 1;
    fetch_busy = 0;
    pthread_mutex_unlock(&fetch_mtx);
    return NULL;
}
#endif

/* ---------------------------------------------------------------- what we know about the fields */
typedef struct { const char * key, * nl, * en; } def_t;

static const def_t k_status[] = {
    { "flamestatus", "Vlam",                  "Flame" },
    { "chmodus",     "CV loopt",              "Heating runs" },
    { "chenable",    "CV toegestaan",         "Heating allowed" },
    { "dhwmode",     "Warm water loopt",      "Hot water runs" },
    { "dhwenable",   "Warm water toegestaan", "Hot water allowed" },
};
static const def_t k_alarm[] = {                       /* a flag that is on is a message */
    { "faultindicator",      "Storing",                 "Fault" },
    { "servicerequest",      "Onderhoud nodig",         "Service needed" },
    { "lockoutreset",        "Reset nodig",             "Reset needed" },
    { "lowwaterpressure",    "Waterdruk te laag",       "Water pressure low" },
    { "gasflamefault",       "Gas- of vlamstoring",     "Gas or flame fault" },
    { "airtemp",             "Lucht- of rookgasstoring","Air or flue gas fault" },
    { "waterovertemperature","Water te heet",           "Water too hot" },
    { "diagnosticindicator", "Diagnose",                "Diagnostic" },
};
static const def_t k_temp[] = {
    { "boilertemperature",      "Aanvoer",             "Flow" },
    { "returnwatertemperature", "Retour",              "Return" },
    { "dhwtemperature",         "Warm water",          "Hot water" },
    { "controlsetpoint",        "CV gevraagd",         "Heating asked" },
    { "maxchwatersetpoint",     "CV maximaal",         "Heating max" },
    { "dhwsetpoint",            "Warm water gevraagd", "Hot water asked" },
    { "roomtemperature",        "Kamer nu",            "Room now" },
    { "roomsetpoint",           "Kamer gewenst",       "Room wanted" },
    { "outsidetemperature",     "Buiten",              "Outside" },
};
static const def_t k_druk[] = {
    { "chwaterpressure", "Waterdruk",           "Water pressure" },
    { "relmodlvl",       "Modulatie",           "Modulation" },
    { "maxrelmodlvl",    "Modulatie maximaal",  "Modulation max" },
};
typedef struct { const char * starts, * hours, * nl, * en; } cnt_t;
static const cnt_t k_cnt[] = {
    { "burnerstarts",      "burneroperationhours",      "Brander",           "Burner" },
    { "chpumpstarts",      "chpumpoperationhours",      "CV-pomp",           "Heating pump" },
    { "dhwpumpvalvestarts","dhwpumpvalveoperationhours","Warmwater-ventiel", "Hot water valve" },
    { "dhwburnerstarts",   "dhwburneroperationhours",   "Warmwater-brander", "Hot water burner" },
};
#define N(a) ((int)(sizeof(a) / sizeof((a)[0])))

static int in_defs(const def_t * d, int n, const char * name) {
    for (int i = 0; i < n; i++) if (!strcasecmp(d[i].key, name)) return 1;
    return 0;
}
static int is_known(const char * name) {               /* shown in a block, so not in "Overig" */
    if (in_defs(k_status, N(k_status), name) || in_defs(k_alarm, N(k_alarm), name) ||
        in_defs(k_temp, N(k_temp), name) || in_defs(k_druk, N(k_druk), name)) return 1;
    if (!strcasecmp(name, "relmodlevel")) return 1;    /* the other spelling of relmodlvl */
    for (int i = 0; i < N(k_cnt); i++) if (!strcasecmp(k_cnt[i].starts, name) || !strcasecmp(k_cnt[i].hours, name)) return 1;
    return 0;
}
static int count_overig(const otgw_snap_t * s) {
    int n = 0;
    for (int i = 0; i < s->n; i++) if (!is_known(s->f[i].name)) n++;
    return n;
}

/* ---------------------------------------------------------------- small drawing helpers */
#define COL_MUTED  THEME_TEXT_MUTED
static const char * nm(const def_t * d) { return tr(d->nl, d->en); }

static lv_obj_t * mk_label(lv_obj_t * par, const char * txt, const lv_font_t * f, uint32_t col) {
    lv_obj_t * l = lv_label_create(par);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    return l;
}
static lv_obj_t * mk_card(lv_obj_t * par, int x, int y, int w, int h, uint32_t bg) {
    lv_obj_t * c = lv_obj_create(par);
    lv_obj_remove_style_all(c);
    lv_obj_set_pos(c, MX(x), MY(y));
    lv_obj_set_size(c, MX(w), MY(h));
    lv_obj_set_style_bg_color(c, lv_color_hex(bg), 0);
    lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(c, 10, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return c;
}

typedef struct { char l[48], v[48], u[16], v2[24]; uint32_t col; } row_t;
#define MAXR 16

/* A block: small title above a card with rows. Returns the y under it (mock px). `three` = rows have a second
 * value column (starts), `badge` = amber text right of the title. */
static int draw_block(int x, int y, int w, const char * title, uint32_t tcol, row_t * r, int n, int grey, int three, const char * badge) {
    lv_obj_t * t = mk_label(body, title, SF(12), tcol);
    lv_obj_set_pos(t, MX(x + 4), MY(y + 3));
    if (badge) {                                           /* amber, right of the title row */
        lv_obj_t * b = mk_label(body, badge, SF(12), UI_AMBER);
        lv_obj_set_width(b, MX(150));
        lv_obj_set_style_text_align(b, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_set_pos(b, MX(x + w - 4 - 150), MY(y + 3));
    }
    lv_obj_t * card = mk_card(body, x, y + 22, w, n * ROW_H + 6, three == 2 ? UI_BAD_BG : THEME_CARD_BG);
    for (int i = 0; i < n; i++) {
        uint32_t base = grey ? COL_MUTED : THEME_TEXT_HI;
        lv_obj_t * l = mk_label(card, r[i].l, SF(16), r[i].col == 1 ? COL_MUTED : base);
        lv_obj_set_pos(l, MX(14), MY(3 + i * ROW_H + 3));
        if (r[i].v[0]) {
            lv_obj_t * v = mk_label(card, "", SF(16), grey ? COL_MUTED : (r[i].col > 1 ? r[i].col : THEME_TEXT_HI));
            if (r[i].u[0] && !grey) {                     /* "45.5 #8899aa °C#": the unit dimmer */
                lv_label_set_recolor(v, true);
                lv_label_set_text_fmt(v, "%s #%06x %s#", r[i].v, (unsigned)THEME_TEXT_DIM, r[i].u);
            } else if (r[i].u[0]) lv_label_set_text_fmt(v, "%s %s", r[i].v, r[i].u);
            else lv_label_set_text(v, r[i].v);
            lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -MX(14), MY(i * ROW_H + 3 + 3));
        }
        if (r[i].v2[0]) {
            lv_obj_t * s = mk_label(card, r[i].v2, SF(16), grey ? COL_MUTED : THEME_TEXT_DIM);
            lv_obj_align(s, LV_ALIGN_TOP_RIGHT, -MX(110), MY(i * ROW_H + 3 + 3));
        }
    }
    return y + 22 + n * ROW_H + 6 + 10;
}

static void num_text(const char * v, int dec, char * out, size_t n) {
    char * end; float f = strtof(v, &end);
    if (end == v || *end) { snprintf(out, n, "%s", v); return; }
    snprintf(out, n, "%.*f", dec, (double)f);
}

/* ---------------------------------------------------------------- the page */
static int on_off(const otgw_snap_t * s, const char * key) { return otgw_on(s, key); }

static void fill_status(const otgw_snap_t * s, row_t * r, int * n) {
    *n = 0;
    for (int i = 0; i < N(k_status); i++) {
        int on = on_off(s, k_status[i].key);
        if (on < 0 || *n >= MAXR) continue;
        row_t * q = &r[(*n)++]; memset(q, 0, sizeof *q);
        snprintf(q->l, sizeof q->l, "%s", nm(&k_status[i]));
        snprintf(q->v, sizeof q->v, "%s", on ? tr("aan", "on") : tr("uit", "off"));
        q->col = on ? UI_OK : THEME_TEXT_HI;
    }
}
static void fill_temp(const otgw_snap_t * s, const def_t * d, int nd, row_t * r, int * n) {
    *n = 0;
    for (int i = 0; i < nd; i++) {
        const otgw_field_t * f = otgw_find(s, d[i].key);
        if (!f || *n >= MAXR) continue;
        row_t * q = &r[(*n)++]; memset(q, 0, sizeof *q);
        snprintf(q->l, sizeof q->l, "%s", nm(&d[i]));
        num_text(f->value, 1, q->v, sizeof q->v);
        snprintf(q->u, sizeof q->u, "%s", f->unit);
        q->col = THEME_TEXT_HI;
    }
}
/* messages: the flags that are on (red) and the OEM fault code; `have` = the gateway reports the flags at all */
static int fill_alarm(const otgw_snap_t * s, row_t * r, int * n, int * have) {
    int active = 0; *n = 0; *have = 0;
    for (int i = 0; i < N(k_alarm); i++) {
        int on = on_off(s, k_alarm[i].key);
        if (on < 0) continue;
        *have = 1;
        if (on && *n < MAXR) {
            row_t * q = &r[(*n)++]; memset(q, 0, sizeof *q);
            snprintf(q->l, sizeof q->l, "%s", nm(&k_alarm[i])); snprintf(q->v, sizeof q->v, "%s", tr("aan", "on")); q->col = UI_BAD; active++;
        }
    }
    float code;
    if (otgw_num(s, "oemfaultcode", &code) && code > 0.5f && *n < MAXR) {
        row_t * q = &r[(*n)++]; memset(q, 0, sizeof *q);
        snprintf(q->l, sizeof q->l, "%s", tr("Foutcode van de ketel", "Boiler fault code")); snprintf(q->v, sizeof q->v, "%d", (int)(code + 0.5f)); q->col = UI_BAD; active++; *have = 1;
    }
    return active;
}
static int fill_counters(const otgw_snap_t * s, row_t * r) {
    int n = 0;
    for (int i = 0; i < N(k_cnt); i++) {
        const otgw_field_t * a = otgw_find(s, k_cnt[i].starts), * h = otgw_find(s, k_cnt[i].hours);
        if (!a && !h) continue;
        row_t * q = &r[n++]; memset(q, 0, sizeof *q);
        snprintf(q->l, sizeof q->l, "%s", tr(k_cnt[i].nl, k_cnt[i].en));
        if (a) { char t[16]; num_text(a->value, 0, t, sizeof t); snprintf(q->v2, sizeof q->v2, "%s", t); }
        if (h) { char t[16]; num_text(h->value, 0, t, sizeof t); snprintf(q->v, sizeof q->v, "%s %s", t, tr("uur", "h")); }
        q->col = THEME_TEXT_HI;
    }
    return n;
}

static unsigned hash_snap(const otgw_snap_t * s, unsigned h) {
    for (int i = 0; i < s->n; i++) {
        for (const char * p = s->f[i].name; *p; p++) h = h * 31u + (unsigned char)*p;
        for (const char * p = s->f[i].value; *p; p++) h = h * 31u + (unsigned char)*p;
    }
    return h * 31u + (unsigned)s->api;
}

#define ON_RED 0xffffff                                 /* text on UI_BAD_BG, in both themes: that red is dark enough in the light one too */
static row_t alarm_rows[MAXR];                         /* all messages, for the popup */
static int   alarm_n;
static void on_meldingen(lv_event_t * e);

/* The Meldingen block. Up to two messages stand in it. With more, the first one and a button "Bekijk n meldingen"
 * that opens a popup with all of them (the left column has no room for more rows). Returns the y under it. */
#define BTN_MH 42                                      /* UI_FORM_BTN_H on a Toon 1, in mock px */
static int draw_alarm_block(int x, int y, int w, int grey) {
    lv_obj_t * t = mk_label(body, tr("MELDINGEN", "MESSAGES"), SF(12), UI_BAD);
    lv_obj_set_pos(t, MX(x + 4), MY(y + 3));
    int rows = alarm_n > 2 ? 1 : alarm_n;
    int h = rows * ROW_H + 6 + (alarm_n > 2 ? BTN_MH + 2 : 0);
    lv_obj_t * card = mk_card(body, x, y + 22, w, h, UI_BAD_BG);
    for (int i = 0; i < rows; i++) {
        lv_obj_t * l = mk_label(card, alarm_rows[i].l, SF(16), ON_RED);
        if (grey) lv_obj_set_style_text_opa(l, LV_OPA_60, 0);
        lv_obj_set_pos(l, MX(14), MY(3 + i * ROW_H + 3));
        if (alarm_rows[i].v[0]) {
            lv_obj_t * v = mk_label(card, alarm_rows[i].v, SF(16), ON_RED);
            if (grey) lv_obj_set_style_text_opa(v, LV_OPA_60, 0);
            lv_obj_align(v, LV_ALIGN_TOP_RIGHT, -MX(14), MY(i * ROW_H + 3 + 3));
        }
    }
    if (alarm_n > 2) {
        char tx[48]; snprintf(tx, sizeof tx, tr("Bekijk %d meldingen", "View %d messages"), alarm_n);
        lv_obj_t * b = ui_form_button(card, tx, (w - 28) * 1024 / 800, UI_FORM_BTN_SEC, on_meldingen, NULL);
        lv_obj_set_pos(b, MX(14), MY(3 + rows * ROW_H + 2));
    }
    return y + 22 + h + 6;                                 /* a little closer: the column is full with four counters */
}

static void set_status(const char * text, uint32_t col) {
    if (!lbl_status) return;
    ui_label_set_text(lbl_status, text);
    lv_obj_set_style_text_color(lbl_status, lv_color_hex(col), 0);
}

static void render(void) {
    if (!scr_root || !body) return;
    int grey = (last_rc == OTGW_OFFLINE) && have_snap;
    char sub[96];
    time_t now = time(NULL);
    int age = have_snap ? (int)(now - last_ok) : 0;
    unsigned sig = hash_snap(&last_snap, (unsigned)(last_rc + 7) * 131u + (unsigned)have_snap);
    if (grey) { struct tm tm; localtime_r(&last_ok, &tm); sig = sig * 31u + (unsigned)(tm.tm_hour * 60 + tm.tm_min); }
    if (last_rc == OTGW_LIMITED) sig = sig * 31u + (unsigned)(age / 4);
    if (sig == last_sig && lv_obj_get_child_cnt(body) > 0) return;
    last_sig = sig;
    lv_obj_clean(body);

    /* the header: subtitle, and the Overig button */
    int n_over = have_snap ? count_overig(&last_snap) : 0;
    if (btn_over) {
        if (n_over > 0) {
            char t[32]; snprintf(t, sizeof t, tr("Overig (%d)", "Other (%d)"), n_over);
            lv_label_set_text(lv_obj_get_child(btn_over, 0), t);
            lv_obj_clear_flag(btn_over, LV_OBJ_FLAG_HIDDEN);
        } else lv_obj_add_flag(btn_over, LV_OBJ_FLAG_HIDDEN);
    }
    if (last_rc == OTGW_NO_API && !have_snap) {
        snprintf(sub, sizeof sub, tr("%s antwoordt, maar geeft geen otmonitor", "%s answers, but gives no otmonitor"), settings.otgw_host);
        set_status(sub, UI_BAD);
        lv_obj_t * c = mk_card(body, 12, 74, 770, 394, THEME_CARD_BG);
        lv_obj_t * l = mk_label(c, tr("Dit lijkt geen OpenTherm Gateway", "This does not look like an OpenTherm Gateway"), SF(20), UI_BAD);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, -MY(30));
        l = mk_label(c, tr("De API v2, v1 en v0 zijn geprobeerd.\nKlopt het adres onder Instellingen > Ketel?", "API v2, v1 and v0 were tried.\nIs the address right (Settings > Boiler)?"), SF(16), THEME_TEXT_DIM);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(l, LV_ALIGN_CENTER, 0, MY(20));
        return;
    }
    if (!have_snap) {
        if (last_rc == OTGW_OFFLINE) {
            snprintf(sub, sizeof sub, tr("Geen antwoord van %s", "No answer from %s"), settings.otgw_host);
            set_status(sub, UI_BAD);
        } else set_status(tr("laden...", "loading..."), THEME_TEXT_DIM);
        return;
    }
    if (grey) {
        struct tm tm; localtime_r(&last_ok, &tm);
        snprintf(sub, sizeof sub, tr("Geen antwoord van %s - gegevens van %02d:%02d", "No answer from %s - data of %02d:%02d"), settings.otgw_host, tm.tm_hour, tm.tm_min);
        set_status(sub, UI_BAD);
    } else if (last_rc == OTGW_LIMITED) {
        snprintf(sub, sizeof sub, tr("%d velden - API v%d - %d s geleden - de OTGW vraagt even te wachten", "%d fields - API v%d - %d s ago - the OTGW asks for a pause"), last_snap.n, last_snap.api, age);
        set_status(sub, UI_AMBER);
    } else {
        snprintf(sub, sizeof sub, tr("%d velden - API v%d - zojuist bijgewerkt", "%d fields - API v%d - just updated"), last_snap.n, last_snap.api);
        set_status(sub, last_snap.api < 2 ? UI_AMBER : THEME_TEXT_DIM);
    }

    static row_t r[MAXR];
    int n, have, y;
    /* left */
    fill_status(&last_snap, r, &n);
    y = 74;
    if (n) y = draw_block(12, y, 378, tr("STATUS", "STATUS"), THEME_TEXT_DIM, r, n, grey, 0, NULL);
    int active = fill_alarm(&last_snap, alarm_rows, &alarm_n, &have);
    if (active) y = draw_alarm_block(12, y, 378, grey);
    else if (have) {
        memset(&r[0], 0, sizeof r[0]); snprintf(r[0].l, sizeof r[0].l, "%s", tr("Geen meldingen", "No messages")); r[0].col = UI_OK;
        lv_obj_t * t = mk_label(body, tr("MELDINGEN", "MESSAGES"), SF(12), THEME_TEXT_DIM); lv_obj_set_pos(t, MX(16), MY(y + 3));
        lv_obj_t * c = mk_card(body, 12, y + 22, 378, 32, THEME_CARD_BG);
        lv_obj_t * l = mk_label(c, r[0].l, SF(16), grey ? COL_MUTED : UI_OK); lv_obj_set_pos(l, MX(14), MY(6));
        y += 22 + 32 + 10;
    }
    n = fill_counters(&last_snap, r);
    if (n) y = draw_block(12, y, 378, tr("TELLERS (starts en uren)", "COUNTERS (starts and hours)"), THEME_TEXT_DIM, r, n, grey, 1, NULL);
    else {
        memset(&r[0], 0, sizeof r[0]); snprintf(r[0].l, sizeof r[0].l, "%s", tr("Deze ketel geeft geen tellers", "This boiler gives no counters")); r[0].col = 1;
        y = draw_block(12, y, 378, tr("TELLERS", "COUNTERS"), THEME_TEXT_DIM, r, 1, grey, 0, NULL);
    }
    /* right */
    y = 74;
    fill_temp(&last_snap, k_temp, N(k_temp), r, &n);
    if (n) y = draw_block(404, y, 378, tr("TEMPERATUREN", "TEMPERATURES"), THEME_TEXT_DIM, r, n, grey, 0, NULL);
    fill_temp(&last_snap, k_druk, N(k_druk), r, &n);
    if (n) y = draw_block(404, y, 378, tr("DRUK EN MODULATIE", "PRESSURE AND MODULATION"), THEME_TEXT_DIM, r, n, grey, 0, last_snap.api < 2 ? tr("oude firmware", "old firmware") : NULL);
}

/* ---------------------------------------------------------------- popups with a list (these may scroll) */
/* "Overig" and "Meldingen": a title, a line of text, the rows, and the one button "Sluiten" at the bottom right
 * (STYLEGUIDE 9.5: a popup without a choice). */
static void pop_close(void) { if (pop_modal) { lv_obj_del_async(pop_modal); pop_modal = NULL; } }
static void on_pop_close(lv_event_t * e) { (void)e; pop_close(); }

typedef struct { char l[48]; char v[80]; } prow_t;
static prow_t prow[OTGW_MAX_FIELDS];

static void open_list_popup(const char * title, const char * text, int n, uint32_t row_col) {
    if (pop_modal || !scr_root) return;
    pop_modal = lv_obj_create(scr_root);
    lv_obj_remove_style_all(pop_modal);
    lv_obj_set_size(pop_modal, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(pop_modal, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(pop_modal, LV_OPA_60, 0);
    lv_obj_add_flag(pop_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(pop_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(pop_modal, on_pop_close, LV_EVENT_CLICKED, NULL);

    lv_obj_t * p = lv_obj_create(pop_modal);
    lv_obj_set_size(p, MX(580), MY(400));
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(p, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_radius(p, 16, 0);
    lv_obj_set_style_pad_all(p, 0, 0);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_CLICKABLE);              /* taps stay in the panel */

    lv_obj_t * l = mk_label(p, title, SF(22), THEME_TEXT_HI); lv_obj_set_pos(l, MX(24), MY(14));
    l = mk_label(p, text, SF(12), THEME_TEXT_DIM); lv_obj_set_pos(l, MX(24), MY(46));

    lv_obj_t * list = lv_obj_create(p);                     /* the scrolling part */
    lv_obj_remove_style_all(list);
    lv_obj_set_pos(list, MX(16), MY(72));
    lv_obj_set_size(list, MX(548), MY(10 * ROW_H));
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(list, 0, 0);
    lv_obj_add_flag(list, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_AUTO);
    for (int i = 0; i < n; i++) {
        lv_obj_t * row = lv_obj_create(list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, MX(536), MY(ROW_H));
        if (i % 2 == 0) { lv_obj_set_style_bg_color(row, lv_color_hex(row_col), 0); lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0); lv_obj_set_style_radius(row, 6, 0); }
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(row, LV_OBJ_FLAG_EVENT_BUBBLE);
        uint32_t txt = (i % 2 == 0 && row_col != THEME_ROW_BG) ? ON_RED : THEME_TEXT_HI;      /* every other row has the red */
        l = mk_label(row, prow[i].l, SF(16), txt); lv_obj_align(l, LV_ALIGN_LEFT_MID, MX(12), 0);
        l = mk_label(row, prow[i].v, SF(16), txt); lv_obj_align(l, LV_ALIGN_RIGHT_MID, -MX(12), 0);
    }
    /* the one button: "Sluiten" at the bottom right, in the helper colour */
    lv_obj_t * b = ui_form_button(p, tr("Sluiten", "Close"), 160 * 1024 / 800, UI_FORM_BTN_SEC, on_pop_close, NULL);
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, -MX(16), -MY(14));
}

static void on_overig(lv_event_t * e) {
    (void)e;
    if (pop_modal || !have_snap) return;
    int n = 0;
    for (int i = 0; i < last_snap.n && n < OTGW_MAX_FIELDS; i++) {
        if (is_known(last_snap.f[i].name)) continue;
        snprintf(prow[n].l, sizeof prow[n].l, "%s", last_snap.f[i].name);
        snprintf(prow[n].v, sizeof prow[n].v, "%s%s%s", last_snap.f[i].value, last_snap.f[i].unit[0] ? " " : "", last_snap.f[i].unit);
        n++;
    }
    char t[64]; snprintf(t, sizeof t, tr("Overig - %d velden", "Other - %d fields"), n);
    open_list_popup(t, tr("Velden die FreeToon niet kent, zoals de OTGW ze noemt", "Fields FreeToon does not know, as the OTGW names them"), n, THEME_ROW_BG);
}

static void on_meldingen(lv_event_t * e) {
    (void)e;
    if (pop_modal) return;
    int n = alarm_n < OTGW_MAX_FIELDS ? alarm_n : OTGW_MAX_FIELDS;
    for (int i = 0; i < n; i++) { snprintf(prow[i].l, sizeof prow[i].l, "%s", alarm_rows[i].l); snprintf(prow[i].v, sizeof prow[i].v, "%s", alarm_rows[i].v); }
    char t[64]; snprintf(t, sizeof t, tr("Meldingen - %d", "Messages - %d"), n);
    open_list_popup(t, tr("Wat de ketel via de OTGW meldt", "What the boiler reports through the OTGW"), n, UI_BAD_BG);
}

/* ---------------------------------------------------------------- fetching */
static void on_result(int rc) {
    last_rc = rc;
    render();
}

static void on_refresh(lv_timer_t * t) {
    (void)t;
    /* Only while this screen is showing: no network or rebuilds in the background (dimmed, or a sub-screen on top). */
    if (!scr_root || lv_scr_act() != scr_root) return;
    if (!settings.otgw_host[0]) {
        set_status(tr("geen OTGW-host ingesteld", "no OTGW host configured"), UI_BAD);
        return;
    }
    if (last_rc == OTGW_LIMITED) render();             /* the "n s geleden" moves on */
#ifndef WASM_BUILD
    /* Pick up a finished fetch. */
    int got = 0, rc = 0;
    pthread_mutex_lock(&fetch_mtx);
    if (fetch_done) {
        got = 1; rc = fetch_rc;
        if (rc == OTGW_OK) { last_snap = fetch_snap; have_snap = 1; last_ok = time(NULL); }
        fetch_done = 0;
    }
    pthread_mutex_unlock(&fetch_mtx);
    if (got) on_result(rc);

    /* Kick the next one. */
    uint32_t now = lv_tick_get();
    if (!fetch_busy && (last_kick_ms == 0 || now - last_kick_ms >= FETCH_EVERY_MS)) {
        char * host = malloc(sizeof settings.otgw_host);
        if (!host) return;
        snprintf(host, sizeof settings.otgw_host, "%s", settings.otgw_host);
        fetch_busy = 1;
        last_kick_ms = now ? now : 1;
        pthread_t th;
        if (pthread_create(&th, NULL, fetch_worker, host) == 0) {
            pthread_detach(th);
        } else {
            free(host);
            fetch_busy = 0;
        }
    }
#else
    {
        uint32_t now = lv_tick_get();
        if (last_kick_ms && now - last_kick_ms < FETCH_EVERY_MS) return;
        last_kick_ms = now ? now : 1;
        otgw_snap_t s;
        int rc = otgw_fetch(settings.otgw_host, &s);
        if (rc == OTGW_OK) { last_snap = s; have_snap = 1; last_ok = time(NULL); }
        on_result(rc);
    }
#endif
}

/* Built per open; the stack deletes it when it leaves (ui_push_owned). A fetch still in flight only writes
 * fetch_snap, never widgets, so it can finish safely. */
static void on_scr_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    scr_root = body = lbl_status = btn_over = pop_modal = NULL;
}

lv_obj_t * screen_heater_advanced_create(void) {
    if (refresh_timer) { lv_timer_del(refresh_timer); refresh_timer = NULL; }
    last_kick_ms = 0; last_sig = 0; last_rc = -99; have_snap = 0; pop_modal = NULL;
#ifndef WASM_BUILD
    pthread_mutex_lock(&fetch_mtx);
    fetch_done = 0;                                    /* an answer that came after the page was closed is old by now */
    pthread_mutex_unlock(&fetch_mtx);
#endif
    ui_page_t pg = ui_page_create(tr("Ketel - Alle velden", "Boiler - All fields"), 0);
    scr_root = pg.root;
    lv_obj_add_event_cb(scr_root, on_scr_delete, LV_EVENT_DELETE, NULL);

    /* "Overig (n)" left of the X: hidden until there are fields FreeToon does not know */
    btn_over = ui_page_add_button_ex(&pg, tr("Overig (0)", "Other (0)"), on_overig, NULL, UI_PAGE_BTN_NEUTRAL, 150);
    if (btn_over) lv_obj_add_flag(btn_over, LV_OBJ_FLAG_HIDDEN);

    /* status (field count or error): the page subtitle is the label the refresh code updates; it lives under the
     * title and dies with the page. */
    ui_page_set_subtitle(&pg, tr("laden...", "loading..."));
    lbl_status = pg.subtitle;

    body = lv_obj_create(scr_root);
    lv_obj_remove_style_all(body);
    lv_obj_set_pos(body, 0, 0);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(body, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    ui_page_raise_header(scr_root);

    /* The timer runs every 500 ms but only picks up results / kicks a background fetch every 4 s, and only while
     * this screen is showing. The first tick (right after the screen is loaded) starts a fetch. */
    refresh_timer = lv_timer_create(on_refresh, 500, NULL);
    return scr_root;
}
