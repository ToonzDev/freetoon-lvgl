/*
 * screen_ha_picker.c — HA entity picker. Fetches entities from HA via
 * /api/states filtered by domain (cover, sensor, binary_sensor, camera,
 * device_tracker, calendar, ...), shows them in a scrollable list, and on tap
 * hands the choice back in one of three modes:
 *   - screen_ha_picker_open(): the [🔍] browse buttons of Settings →
 *     integrations; the entity_id goes into the calling textarea;
 *   - screen_ha_picker_open_add(): "add device"; appended to ha_devices[];
 *   - screen_ext_picker_open_tile(): Integratie tile; an HA entity, a
 *     Domoticz device or a Homey device is bound to the tile (tile_ext_bind).
 */
#include "screens.h"
#include "display.h"        /* SX()/SY()/SF() */
#include "i18n.h"
#include "homeassistant.h"  /* ha_discover_entities, ha_discovered_t */
#include "settings.h"
#include "theme.h"
#include "ui_page.h"
#include "tile_ext.h"       /* Integratie-tile mode */
#include "domoticz.h"       /* ... with a Domoticz device */
#include "homey.h"          /* ... or a Homey device (homey_state) */
#include "homey_parse.h"    /* hy_fold_text */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

static lv_obj_t * scr_root;
static lv_obj_t * lbl_title;
static lv_obj_t * lst_results;
static lv_obj_t * spinner;

/* Set by screen_ha_picker_open*() before the screen is created.
 * g_add_type >= 0 => "add device" mode: the picked entity is appended to the
 * device list as that HADEV_* type. Otherwise the picked entity_id is written
 * into g_target_ta. */
static char          g_domain[32];
static lv_obj_t    * g_target_ta;
static int           g_add_type = -1;
/* Integratie-tile mode (g_tile_slot >= 0): the pick goes to tile_ext_bind;
 * g_tile_src: list HA entities, Domoticz devices or Homey devices. */
static int           g_tile_slot = -1;
static void       (* g_tile_cb)(int kind, const char * id, const char * name);   /* the pick goes here instead of to the slot */
static int           g_tile_src;         /* 0 = HA, 1 = Domoticz, 2 = Homey */
#define TILE_HA_DOMAINS "sensor,binary_sensor,switch,light,input_boolean"
#define TILE_LIST_MAX   500

/* Heap-stashed on each result button so on_pick can read back both fields. */
struct pick_item { char entity[64]; char fname[64]; };

/* The X (ui_page on-close hook): forget the pick target, restore the top layer.
 * Returns 0 so the page then pops itself. */
static int on_close_hook(void * u) {
    (void)u;
    g_target_ta = NULL;
    g_add_type  = -1;
    g_tile_slot = -1;
    lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    return 0;
}

static void on_pick(lv_event_t * e) {
    lv_obj_t   * btn = lv_event_get_target(e);
    struct pick_item * it = (struct pick_item *)lv_obj_get_user_data(btn);
    if (it && it->entity[0]) {
        if (g_tile_slot >= 0) {
            int kind = g_tile_src == 2 ? TEXT_HY : g_tile_src ? TEXT_DZ : TEXT_HA;
            if (g_tile_cb) g_tile_cb(kind, it->entity, it->fname);
            else tile_ext_bind(g_tile_slot, kind, it->entity, it->fname);
        }
        else if (g_add_type >= 0)
            ha_device_add(g_add_type, it->entity, it->fname, 0);
        else if (g_target_ta)
            lv_textarea_set_text(g_target_ta, it->entity);
    }
    g_target_ta = NULL;
    g_add_type  = -1;
    g_tile_slot = -1;
    lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    ui_pop();
}

/* The pick_item blocks used to leak: on every open and on every refresh
 * (lv_obj_clean). Free each one with its button. */
static void on_item_delete(lv_event_t * e) {
    lv_obj_t * btn = lv_event_get_target(e);
    free(lv_obj_get_user_data(btn));
    lv_obj_set_user_data(btn, NULL);
}

/* One list row: "<name>\n<detail>"; the pick hands back entity + name. */
static void add_row(const char * name, const char * detail, const char * entity) {
    char label[200], nm[64];
    snprintf(nm, sizeof nm, "%s", name);
    hy_fold_text(nm);                         /* the UI fonts are ASCII */
    snprintf(label, sizeof label, "%s\n%s", nm[0] ? nm : entity, detail);
    lv_obj_t * btn = lv_list_add_btn(lst_results, NULL, label);
    lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_text_color(btn, lv_color_hex(THEME_TEXT_HI), 0);
    struct pick_item * it = malloc(sizeof *it);
    if (it) {
        snprintf(it->entity, sizeof it->entity, "%s", entity);
        snprintf(it->fname,  sizeof it->fname,  "%s", nm);
    }
    lv_obj_set_user_data(btn, it);
    lv_obj_add_event_cb(btn, on_pick, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(btn, on_item_delete, LV_EVENT_DELETE, NULL);
    lv_obj_t * lbl = lv_obj_get_child(btn, 0);
    if (lbl) {
        lv_obj_set_style_text_font(lbl, SF(18), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_DIM), 0);
    }
}
static void list_message(const char * msg) {
    lv_obj_t * t = lv_list_add_text(lst_results, msg);
    if (t) lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_MUTED), 0);
}
/* HA entities sorted by domain, then name: sensors first, a findable list. */
static int cmp_ent(const void * a, const void * b) {
    const ha_discovered_t * x = a, * y = b;
    size_t dx = strcspn(x->entity_id, "."), dy = strcspn(y->entity_id, ".");
    int c = strncmp(x->entity_id, y->entity_id, dx < dy ? dx : dy);
    if (c || dx != dy) return c ? c : (int)dx - (int)dy;
    return strncasecmp(x->friendly_name[0] ? x->friendly_name : x->entity_id,
                       y->friendly_name[0] ? y->friendly_name : y->entity_id, 64);
}
/* The fetch (curl to HA, up to 25 s; or several calls to Domoticz) runs on a
 * worker thread: on the LVGL thread it froze the screen, and the spinner was
 * never drawn. A job carries its own inputs and results; a 200 ms lv_timer on
 * the UI thread picks it up. g_load_gen drops the result of a fetch that was
 * overtaken by a refresh, or whose screen has closed meanwhile. */
struct load_job {
    unsigned          gen;
    int               tile, src;         /* Integratie-tile mode; source: 0 HA, 1 Domoticz, 2 Homey */
    char              domain[32];
    int               rc;                /* HA: 0 = ok; Domoticz: count or -1 */
    int               count, complete;
    ha_discovered_t * ents;
    dz_item_t       * dzl;
    struct hy_row   * hyl;               /* Homey: count rows, rc = HOMEY_ST_* */
    volatile int      done;
};
static unsigned g_load_gen;

/* Homey: a copy of what the picker shows of a device (the poller's list
 * holds no lock while the screen draws). */
struct hy_row { char id[HY_ID_LEN]; char name[HY_NAME_LEN]; char zone[HY_NAME_LEN]; char detail[120]; };
static int cmp_hy(const void * a, const void * b) {           /* by room, then name */
    const struct hy_row * x = a, * y = b;
    int c = strcasecmp(x->zone, y->zone);
    return c ? c : strcasecmp(x->name, y->name);
}
static void load_homey(struct load_job * j) {
    j->hyl = malloc(sizeof *j->hyl * HY_MAX_DEV);
    if (!j->hyl) { j->rc = HOMEY_ST_OFF; return; }
    homey_lock();
    j->rc = homey_state.status;
    for (int i = 0; i < homey_state.ndev && j->count < HY_MAX_DEV; i++) {
        const hy_dev_t * d = &homey_state.dev[i];
        struct hy_row * r = &j->hyl[j->count++];
        char val[64];
        snprintf(r->id, sizeof r->id, "%s", d->id);
        snprintf(r->name, sizeof r->name, "%s", d->name);
        snprintf(r->zone, sizeof r->zone, "%s", homey_zone_name(d->zone));
        tile_ext_homey_value(d, val, sizeof val, NULL, NULL);
        snprintf(r->detail, sizeof r->detail, "%s%s%s", r->zone, r->zone[0] ? " - " : "", val);
    }
    homey_unlock();
    if (j->count > 1) qsort(j->hyl, (size_t)j->count, sizeof *j->hyl, cmp_hy);
}

static void * load_worker(void * arg) {
    struct load_job * j = arg;
    if (j->tile && j->src == 2) {
        load_homey(j);
    } else if (j->tile && j->src) {
        j->dzl = malloc(sizeof *j->dzl * TILE_LIST_MAX);
        j->rc = j->dzl ? domoticz_list_all(j->dzl, TILE_LIST_MAX) : -1;
        j->complete = domoticz_list_complete();
    } else {
        int max = j->tile ? TILE_LIST_MAX : HA_DISCOVERED_MAX;
        j->ents = malloc(sizeof *j->ents * (size_t)max);
        j->rc = j->ents ? ha_discover_entities(j->tile ? TILE_HA_DOMAINS : j->domain,
                                               j->ents, &j->count, max) : -1;
    }
    __atomic_store_n(&j->done, 1, __ATOMIC_RELEASE);
    return NULL;
}

/* Integratie-tile mode: HA entities of the tile domains, Domoticz or Homey devices. */
static void show_tile_list(struct load_job * j) {
    if (j->src == 2) {
        if (j->count == 0)
            list_message(!settings.enable_homey ? tr("Homey staat uit - zet hem aan bij Instellingen > Homey",
                                                     "Homey is off - switch it on in Settings > Homey")
                       : j->rc == HOMEY_ST_OK ? tr("Homey heeft geen apparaten", "Homey has no devices")
                       : j->rc == HOMEY_ST_OFF ? tr("Verbinden met Homey... probeer het zo opnieuw",
                                                    "Connecting to Homey... try again shortly")
                       : tr("Geen antwoord van Homey - controleer adres en API-sleutel",
                            "No answer from Homey - check address and API key"));
        for (int i = 0; j->hyl && i < j->count; i++)
            add_row(j->hyl[i].name, j->hyl[i].detail, j->hyl[i].id);
        return;
    }
    if (j->src) {
        dz_item_t * d = j->dzl;
        int n = j->rc;
        if (n < 0) list_message(tr("Geen antwoord van Domoticz - controleer adres en login",
                                   "No answer from Domoticz - check address and login"));
        else if (n == 0) list_message(tr("Domoticz heeft geen apparaten in gebruik", "Domoticz has no used devices"));
        for (int i = 0; d && i < n; i++) {
            char detail[120], idx[16];
            snprintf(detail, sizeof detail, "%s - %s (idx %d)", d[i].type, d[i].data, d[i].idx);
            hy_fold_text(detail);
            snprintf(idx, sizeof idx, "%d", d[i].idx);
            add_row(d[i].name, detail, idx);
        }
        if (n > 0 && !j->complete)
            list_message(tr("Lijst onvolledig: Domoticz antwoordde niet op tijd. Probeer het opnieuw.",
                            "List incomplete: Domoticz did not answer in time. Try again."));
        return;
    }
    ha_discovered_t * ents = j->ents;
    int count = j->count;
    if (j->rc != 0) list_message(tr("Geen antwoord van Home Assistant - controleer host en token",
                                    "No answer from Home Assistant - check host and token"));
    else if (count == 0) list_message(tr("Home Assistant heeft geen sensoren of schakelaars",
                                         "Home Assistant has no sensors or switches"));
    if (ents && count > 1) qsort(ents, (size_t)count, sizeof *ents, cmp_ent);
    for (int i = 0; ents && i < count; i++)
        add_row(ents[i].friendly_name, ents[i].entity_id, ents[i].entity_id);
}

/* Fill the list with a finished fetch (UI thread). */
static void show_entities(struct load_job * j) {
    lv_obj_add_flag(spinner, LV_OBJ_FLAG_HIDDEN);
    if (j->tile) { show_tile_list(j); return; }

    ha_discovered_t * ents = j->ents;
    int count = j->count;
    int ok = j->rc;

    if (ok != 0 || count == 0) {
        /* Two different problems: HA didn't answer (host / token), or it
         * answered and simply has no entity of this kind. */
        char msg[160];
        if (ok != 0)
            snprintf(msg, sizeof(msg), "%s",
                     tr("Geen antwoord van Home Assistant - controleer host en token",
                        "No answer from Home Assistant - check host and token"));
        else
            snprintf(msg, sizeof(msg),
                     tr("Home Assistant heeft geen entiteiten van het type %s",
                        "Home Assistant has no entities of type %s"),
                     j->domain);
        lv_obj_t * t = lv_list_add_text(lst_results, msg);
        if (t) lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_MUTED), 0);
        return;
    }

    for (int i = 0; i < count; i++) {
        char label[160];
        snprintf(label, sizeof(label), "%s\n%s",
                 ents[i].friendly_name, ents[i].entity_id);

        lv_obj_t * btn = lv_list_add_btn(lst_results, NULL, label);
        lv_obj_set_style_bg_color(btn, lv_color_hex(THEME_ROW_BG), 0);
        lv_obj_set_style_text_color(btn, lv_color_hex(THEME_TEXT_HI), 0);

        /* Stash entity_id + friendly_name so on_pick can read them back. */
        struct pick_item * it = malloc(sizeof *it);
        if (it) {
            snprintf(it->entity, sizeof it->entity, "%s", ents[i].entity_id);
            snprintf(it->fname,  sizeof it->fname,  "%s", ents[i].friendly_name);
        }
        lv_obj_set_user_data(btn, it);

        lv_obj_add_event_cb(btn, on_pick, LV_EVENT_CLICKED, NULL);
        lv_obj_add_event_cb(btn, on_item_delete, LV_EVENT_DELETE, NULL);

        /* The row is "<name>\n<entity_id>" in one lv_label (LV_LIST's
         * default button label), so the newline gives the two-line look;
         * the whole label gets the smaller, dimmer style. */
        lv_obj_t * lbl = lv_obj_get_child(btn, 0);
        if (lbl) {
            lv_obj_set_style_text_font(lbl, SF(18), 0);
            lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_DIM), 0);
        }
    }
}

/* Show the job if it is still the current one and its screen is open; then free it. */
static void job_finish(struct load_job * j) {
    if (j->gen == g_load_gen && lst_results) show_entities(j);
    free(j->ents);
    free(j->dzl);
    free(j->hyl);
    free(j);
}
static void load_poll_cb(lv_timer_t * t) {
    struct load_job * j = t->user_data;
    if (!__atomic_load_n(&j->done, __ATOMIC_ACQUIRE)) return;
    lv_timer_del(t);
    job_finish(j);
}

/* Fetch entities (HA, or Domoticz devices) on a worker; the list follows. */
static void load_entities(void) {
    lv_obj_clean(lst_results);
    struct load_job * j = calloc(1, sizeof *j);
    if (!j) { lv_obj_add_flag(spinner, LV_OBJ_FLAG_HIDDEN); return; }
    j->gen  = ++g_load_gen;
    j->tile = g_tile_slot >= 0;
    j->src   = g_tile_src;
    snprintf(j->domain, sizeof j->domain, "%s", g_domain);
    pthread_t th;
    if (pthread_create(&th, NULL, load_worker, j) == 0) {
        pthread_detach(th);
        lv_timer_create(load_poll_cb, 200, j);
    } else {
        load_worker(j);          /* no thread could be started: fetch inline, as before */
        job_finish(j);
    }
}

static void on_refresh(lv_event_t * e) {
    (void)e;
    lv_obj_clean(lst_results);
    lv_obj_clear_flag(spinner, LV_OBJ_FLAG_HIDDEN);
    load_entities();
}

/* The stack deletes this screen when it leaves (ui_push_owned), including
 * via auto-home, which never runs on_close_hook: restore the top layer this
 * screen hid, unless the dim screen is up (it keeps the top layer hidden
 * on purpose; waking restores it). */
static void on_scr_delete(lv_event_t * e) {
    if (!ui_is_dimmed()) lv_obj_clear_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    if (lv_event_get_target(e) != scr_root) return;
    scr_root = lbl_title = lst_results = spinner = NULL;
    g_load_gen++;                 /* a fetch still running: drop its result */
}

lv_obj_t * screen_ha_picker_create(void) {
    char title[64];
    if (g_tile_slot >= 0)
        snprintf(title, sizeof(title), "%s", g_tile_src == 2 ? tr("Kies een Homey-apparaat", "Pick a Homey device")
                                           : g_tile_src ? tr("Kies een Domoticz-apparaat", "Pick a Domoticz device")
                                                        : tr("Kies een Home Assistant-entiteit", "Pick a Home Assistant entity"));
    else
        snprintf(title, sizeof(title), tr("Kies %s-entiteit", "Pick %s entity"), g_domain);

    ui_page_t pg = ui_page_create(title, 0);
    scr_root = pg.root;
    lbl_title = pg.title;
    lv_obj_add_event_cb(scr_root, on_scr_delete, LV_EVENT_DELETE, NULL);
    /* The X must reset the picker mode first; the page then pops as usual. */
    ui_page_set_on_close(&pg, on_close_hook, NULL);
    ui_page_add_button_ex(&pg, LV_SYMBOL_REFRESH, on_refresh, NULL, UI_PAGE_BTN_NEUTRAL, 70);

    /* Results list */
    int list_y = (DISP_VER < 600) ? 60 : 70;
    int list_h = DISP_VER - list_y - ((DISP_VER < 600) ? 12 : 16);
    lst_results = lv_list_create(scr_root);
    lv_obj_set_size(lst_results, LV_PCT(94), list_h);
    lv_obj_align(lst_results, LV_ALIGN_TOP_MID, 0, list_y);
    lv_obj_set_style_bg_color(lst_results, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_border_color(lst_results, lv_color_hex(THEME_BORDER), 0);
    lv_obj_set_style_border_width(lst_results, settings.home_light_mode ? 1 : 0, 0);

    /* Spinner for the fetch; hidden again when the worker's list arrives. */
    spinner = lv_spinner_create(scr_root, 1000, 60);
    lv_obj_set_size(spinner, SY(40), SY(40));
    lv_obj_align(spinner, LV_ALIGN_CENTER, 0, 0);

    /* Kick off the fetch */
    load_entities();

    return scr_root;
}

/* Called by the browse buttons in settings_integrations.c. Stores the target
 * textarea + domain filter, then pushes the picker screen. */
void screen_ha_picker_open(const char * domain, lv_obj_t * target_ta) {
    snprintf(g_domain, sizeof(g_domain), "%s", domain ? domain : "");
    g_target_ta = target_ta;
    g_add_type  = -1;
    g_tile_slot = -1;
    lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    ui_push_owned(screen_ha_picker_create());
}

/* "Add device" mode — the picked entity is appended to the device list as
 * `dev_type` (HADEV_*) instead of being written into a textarea. The caller
 * (the device-manager screen) rebuilds its list on SCREEN_LOADED when this
 * screen pops, so the new device appears immediately. */
void screen_ha_picker_open_add(const char * domain, int dev_type) {
    snprintf(g_domain, sizeof(g_domain), "%s", domain ? domain : "");
    g_target_ta = NULL;
    g_add_type  = dev_type;
    g_tile_slot = -1;
    lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    ui_push_owned(screen_ha_picker_create());
}

/* Integratie-tile mode: the picked HA entity (src 0), Domoticz device (1) or
 * Homey device (2) goes onto tile `slot` (tile_ext_bind). */
void screen_ext_picker_open(int src, void (*cb)(int kind, const char * id, const char * name)) {
    screen_ext_picker_open_tile(0, src);          /* opens the screen; nothing is picked before this returns */
    g_tile_cb = cb;
}
void screen_ext_picker_open_tile(int slot, int src) {
    g_tile_cb = NULL;
    g_domain[0] = 0;
    g_target_ta = NULL;
    g_add_type  = -1;
    g_tile_slot = slot;
    g_tile_src  = src;
    lv_obj_add_flag(lv_layer_top(), LV_OBJ_FLAG_HIDDEN);
    ui_push_owned(screen_ha_picker_create());
}
