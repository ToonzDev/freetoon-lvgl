/*
 * settings_tiles.c - Settings window "Tegels" (what each tile shows: built-in, apps, BLE
 * sensors) and the single-slot picker opened from a home tile. Moved out of screen_settings.c
 * (#104); the shared window helpers are in settings_internal.h.
 */
#include "screens.h"
#include "strutil.h"
#include "shell_util.h"
#include "boiler_remote.h"
#include "platform.h"
#include "ui_lazy.h"
#include "display.h"
#include "settings.h"
#include "energy.h"   /* water_meter_m3 */
#include "notify_ext.h"
#include "theme.h"
#include "i18n.h"
#include "domoticz.h"
#include "homey.h"
#include "otgw.h"
#include "ventilation.h"
#include "ha_mqtt.h"
#include "video.h"
#include "hue.h"
#include "homeassistant.h"
#include "calendar.h"
#include "weather.h"
#include "backlight.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "wifi.h"
#include "icons.h"
#include "wxicon.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "tile_wifiqr.h"
#include "pin_modal.h"      /* pin_gate */
#include "homey_parse.h"   /* hy_fold_text */
#include "news.h"
#include "wastecollection.h"
#include "update_check.h"
#include "update_modal.h"
#include "app_updates.h"
#include "homewizard.h"
#include "rrd_repair.h"
#include "anim_overlay.h"
#include "clock_studio.h"
#include "telegram.h"
#include "pwa_server.h"
#include "retoon_bridge.h"   /* retoon_hvac */
#include "retoon_hvac_ui.h"
#include "sound.h"           /* Geluid (ReToon) */
#include "blesens.h"
#include "layout.h"
#include "tile_rot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <pthread.h>
#include "client_link.h"   /* client_link_check_master */
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <stdlib.h>
#include "settings_internal.h"
/* ==================== Tile slots modal ====================
 * Phase 2 of marketplace work. Eight dropdowns — one per right-column
 * home tile (Energy / Family / Vent / Water) and one per page-2 tile — let
 * the user replace the built-in content with a built-in tile type or any
 * installed marketplace integration. Entry 0 = "Ingebouwd" / "Geen"
 * (existing behaviour). The modal also doubles as the picker opened by a
 * long-press on a right-column home tile; other tiles open the single-slot
 * picker (screen_settings_open_tile_slot_single_modal).
 */
static lv_obj_t * dd_tile_slot[TILE_SLOT_COUNT];

/* One tile dropdown's choices: index 0 is "Geen" / "Ingebouwd" (id ""), the rest -
 * built-in tile types, marketplace apps by their own name and picked Bluetooth sensors - in one
 * alphabetical list (case-insensitive). The option text, a picked index and the current binding
 * all go through slot_entries(), so they always agree. UI thread only (static buffer). */
typedef struct { char id[INTEG_ID_MAX + 8]; char label[INTEG_NAME_MAX + 8]; } slot_entry_t;
#define SLOT_ENTRIES_MAX (24 + MAX_INSTALLED_INTEGRATIONS + BLESENS_PICK_MAX)
static slot_entry_t g_slot_entries[SLOT_ENTRIES_MAX];

static void slot_entry_add(int * n, const char * id, const char * label) {
    if (*n >= SLOT_ENTRIES_MAX) return;
    snprintf(g_slot_entries[*n].id, sizeof g_slot_entries[*n].id, "%s", id);
    snprintf(g_slot_entries[*n].label, sizeof g_slot_entries[*n].label, "%s", label);
    (*n)++;
}

static int slot_entries(int slot) {
    int n = 0;
    if (tile_slot_dim_index(slot) >= 0) {                /* a dim Integratie block */
        slot_entry_add(&n, "", tr("Geen", "None"));
    } else if (slot < 4) {
        /* just "Ingebouwd": the panel title already names the tile, and "Ingebouwd (Ventilatie)"
         * ran into the dropdown arrow in the narrow panel on Toon 1 */
        slot_entry_add(&n, "", tr("Ingebouwd", "Built-in"));
        /* everything a page tile can show, except the tile's own content (that is the first entry) */
        if (slot != 0) slot_entry_add(&n, "local:energy", tr("Energie", "Energy"));
        if (slot != 1) slot_entry_add(&n, "local:family", tr("Familie", "Family"));
        if (slot != 2) slot_entry_add(&n, "local:vent",   tr("Ventilatie", "Ventilation"));
        if (slot != 3) slot_entry_add(&n, "local:water",  tr("Water", "Water"));
        slot_entry_add(&n, "local:agenda", tr("Agenda", "Calendar"));
        slot_entry_add(&n, "local:waste",  tr("Afval", "Waste"));
        slot_entry_add(&n, "local:hue",    "Philips Hue");
        slot_entry_add(&n, "local:air",    tr("Luchtkwaliteit", "Air quality"));
        slot_entry_add(&n, "local:templogger", tr("Temperatuur", "Temperature"));
        slot_entry_add(&n, "local:clock",       tr("Klok", "Clock"));
        slot_entry_add(&n, "local:weathernow",  tr("Weer nu", "Weather now"));
        slot_entry_add(&n, "local:thermostat",  tr("Thermostaat", "Thermostat"));
    } else {
        slot_entry_add(&n, "", tr("Geen", "None"));
        slot_entry_add(&n, "local:energy", tr("Energie", "Energy"));
        slot_entry_add(&n, "local:family", tr("Familie", "Family"));
        slot_entry_add(&n, "local:vent",   tr("Ventilatie", "Ventilation"));
        slot_entry_add(&n, "local:water",  tr("Water", "Water"));
        slot_entry_add(&n, "local:agenda", tr("Agenda", "Calendar"));
        slot_entry_add(&n, "local:waste",  tr("Afval", "Waste"));
        slot_entry_add(&n, "local:wifiqr", tr("WiFi QR-code", "WiFi QR code"));
        slot_entry_add(&n, "local:air",    tr("Luchtkwaliteit", "Air quality"));
        slot_entry_add(&n, "local:templogger", tr("Temperatuur", "Temperature"));
        slot_entry_add(&n, "local:clock",       tr("Klok", "Clock"));
        slot_entry_add(&n, "local:weathernow",  tr("Weer nu", "Weather now"));
        slot_entry_add(&n, "local:thermostat",  tr("Thermostaat", "Thermostat"));
    }
    int total = tile_slots_integration_count();
    for (int i = 0; i < total; i++) {
        const integration_meta_t * m = tile_slots_integration_at(i);
        if (m) slot_entry_add(&n, m->id, tile_slots_integration_name(m));
    }
    if (tile_slot_dim_index(slot) < 0)
        for (int k = 0; k < BLESENS_PICK_MAX; k++)
            if (blesens_tile_enabled(k)) {
                char l[BLESENS_NAME_MAX + 8];
                snprintf(l, sizeof l, "BLE: %s", blesens_tile_label(k));
                slot_entry_add(&n, blesens_tile_id(k), l);
            }
    /* entry 0 stays first; the rest alphabetically (insertion sort, a few dozen entries) */
    for (int i = 2; i < n; i++) {
        slot_entry_t e = g_slot_entries[i];
        int k = i;
        while (k > 1 && strcasecmp(g_slot_entries[k - 1].label, e.label) > 0) {
            g_slot_entries[k] = g_slot_entries[k - 1];
            k--;
        }
        g_slot_entries[k] = e;
    }
    return n;
}

/* The option string for the dropdown: one label per line, in slot_entries() order. */
static void build_slot_options(int slot, char * out, size_t cap) {
    int n = slot_entries(slot);
    size_t o = 0;
    out[0] = 0;
    for (int i = 0; i < n && o + sizeof g_slot_entries[0].label + 2 < cap; i++)
        o += snprintf(out + o, cap - o, "%s%s", i ? "\n" : "", g_slot_entries[i].label);
}

/* Resolve dropdown index → binding id for the given slot. */
static const char * slot_dropdown_to_id(int slot, int idx) {
    int n = slot_entries(slot);
    return (idx > 0 && idx < n) ? g_slot_entries[idx].id : "";
}

static int slot_dropdown_from_id(int slot, const char * id) {
    if (!id || !id[0]) return 0;
    int n = slot_entries(slot);
    for (int i = 1; i < n; i++)
        if (!strcmp(g_slot_entries[i].id, id)
            || (!strcmp(id, "local:sonos") && !strcmp(g_slot_entries[i].id, "sonos"))) return i;
    return 0;
}

static void on_tile_slot_change(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    lv_dropdown_set_text(dd, NULL);            /* drop the "Home Assistant" / "Domoticz" / "Homey" caption */
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    int idx  = lv_dropdown_get_selected(dd);
    tile_slots_bind(slot, slot_dropdown_to_id(slot, idx));
}

static void on_modal_to_marketplace(lv_event_t * e) {
    modal_close(e);                       /* tears down this modal (async) */
    ui_push(screen_marketplace_create()); /* then open the marketplace */
}
lv_obj_t * marketplace_button(lv_obj_t * parent) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, SX(250), SY(50));
    lv_obj_align(b, LV_ALIGN_BOTTOM_RIGHT, SX(-4), SY(-8));
    lv_obj_set_style_bg_color(b, lv_color_hex(0x2e6e3a), 0);
    lv_obj_add_event_cb(b, on_modal_to_marketplace, LV_EVENT_CLICKED, NULL);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text_fmt(l, LV_SYMBOL_DOWNLOAD "  %s", tr("Marktplaats openen", "Open Marketplace"));
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}

/* ==================== Tegelinhoud: what every tile shows ====================
 * One window for the whole home screen: a map of the tiles of the chosen page (tabs under
 * the map), and on the right the choice for the tapped tile: "Vast" (one thing, a dropdown)
 * or "Wisselen" (cycle through the ticked things every N seconds). Tiles whose content
 * cannot be chosen (clock, thermostat, news, forecast, ...) are drawn in grey and say so.
 * Replaces the old "Tegelslots" list and the separate "Auto-wisselen" window; the rotation
 * itself lives in tile_slots.c (tile_slots_binding() returns the member in turn). */
static int        tm_page = 0;
static int        tm_sel = -1;                 /* index in g_layout.tiles, or -1 */
static lv_obj_t * tm_map = NULL, * tm_panel = NULL;
#define TM_DIM_PAGE LAYOUT_PAGES           /* the tab of the dim screen, after the home pages */
#define TM_DIM_SEL   1000                  /* tm_sel for dim block id = TM_DIM_SEL + id */
static lv_obj_t * tm_tab[LAYOUT_PAGES + 1];
static int        tm_y0 = 70;
/* Sizes, set in tm_open from the screen: the map grows to fill the window left of the
 * panel, the tabs sit under the map, the panel runs to the bottom. Nothing scrolls. */
static int        tm_mw = 0, tm_mh = 0;                 /* the map */
static int        tm_pw_out = 0, tm_ph_out = 0;         /* the panel, padding included */
#define TM_PAD 12                                       /* the panel's inner padding */
static const int  tm_secs_choice[] = { 5, 10, 20, 30 }; /* the interval buttons (seconds) */

static void tm_rebuild_all(void);
static void tm_async_cb(void * ud) { (void)ud; if (tm_map && tm_panel) tm_rebuild_all(); }
/* The window is gone: forget its objects, so a queued rebuild cannot touch freed memory. */
static void tm_on_del(lv_event_t * e) { lv_obj_t ** pp = (lv_obj_t **)lv_event_get_user_data(e); if (pp) *pp = NULL; }
static void tm_rebuild_async(void) { lv_async_call(tm_async_cb, NULL); }

/* The label of binding id `id` on slot `slot` (as in its dropdown), or "". */
static const char * tm_label_for(int slot, const char * id) {
    int n = slot_entries(slot);
    for (int i = (slot < 4 ? 0 : 1); i < n; i++)
        if (!strcmp(g_slot_entries[i].id, id)) return g_slot_entries[i].label;
    return "";
}

static void tm_tile_name(int i, int slot, char * out, size_t sz) {
    if (i >= TM_DIM_SEL) {                                /* a block of the dim screen */
        int id = i - TM_DIM_SEL;
        const char * raw = slot >= 0 ? tile_slots_binding_raw(slot) : NULL;
        const char * lab = (raw && raw[0]) ? tm_label_for(slot, raw) : "";
        snprintf(out, sz, "%s", lab[0] ? lab : dim_block_name(id));
        return;
    }
    const layout_tile_t * t = &g_layout.tiles[i];
    const char * raw = slot >= 0 ? tile_slots_binding_raw(slot) : NULL;
    const char * lab = (raw && raw[0]) ? tm_label_for(slot, raw) : "";
    if (lab[0]) snprintf(out, sz, "%s", lab);
    else if (t->type == LT_SLOT) snprintf(out, sz, "%s", tr("Integratie", "Integration"));
    else snprintf(out, sz, "%s", layout_type_name(t->type));
}

static void tm_build_panel(void);
static void tm_build_map(void);
/* Changes in the panel redraw only what they change (a tap on a tick box, an interval
 * button or a tile used to rebuild the whole window: every box went off and on again). */
static lv_obj_t * tm_secs_btn[4];                       /* the interval buttons of the panel */
static lv_obj_t * tm_hint = NULL;                       /* "tick at least 2" */
static lv_obj_t * tm_hue_dd = NULL;                    /* Wisselen: the Hue tile's room, in the place of the hint */

/* ---- the room or zone of the Philips Hue tile (settings.hue_tile_group, "" = all lamps) ---- */
static char tm_hue_id[HUE_MAX_GROUPS + 2][sizeof settings.hue_tile_group];   /* the dropdown's choices */
static void tm_on_hue_room(lv_event_t * e) {
    unsigned k = lv_dropdown_get_selected(lv_event_get_target(e));
    if (k >= sizeof tm_hue_id / sizeof tm_hue_id[0]) return;
    snprintf(settings.hue_tile_group, sizeof settings.hue_tile_group, "%s", tm_hue_id[k]);
    settings_save();
}
/* "Hue: " + name + tail, the name cut with "..." when that is wider than max_w: a dropdown does not cut its text, a
 * long one ran under the arrow and its list off the screen (Toon 1). Whole UTF-8 characters. */
static void tm_hue_opt(char * out, size_t sz, const char * name, const char * tail, lv_coord_t max_w) {
    int len = (int)strlen(name);
    snprintf(out, sz, "Hue: %s%s", name, tail);
    while (len > 1 && lv_txt_get_width(out, (uint32_t)strlen(out), SF(16), 0, LV_TEXT_FLAG_NONE) > max_w) {
        do len--; while (len > 1 && ((unsigned char)name[len] & 0xC0) == 0x80);
        snprintf(out, sz, "Hue: %.*s...%s", len, name, tail);
    }
}
/* The dropdown "Hue: Woonkamer": which room or zone the Hue tile shows. */
static lv_obj_t * tm_hue_room_dd(lv_obj_t * parent, int w, int h) {
    static hue_state_t hs;                                /* locked copy, ~10 KB: not on the stack */
    static char opts[(HUE_MAX_GROUPS + 2) * (sizeof hs.groups[0].name + 20)];
    hue_snapshot(&hs);
    int n = 1, sel = 0;
    size_t o = (size_t)snprintf(opts, sizeof opts, "%s", tr("Hue: alle lampen", "Hue: all lights"));
    tm_hue_id[0][0] = 0;
    for (int zone = 0; zone < 2; zone++)                  /* the rooms, then the zones */
        for (int i = 0; i < hs.group_count && i < HUE_MAX_GROUPS; i++) {
            const hue_group_t * G = &hs.groups[i];
            if (!G->is_zone != !zone) continue;
            int same = 0;                                 /* a room and a zone with the same name: say which is the zone */
            for (int k = 0; zone && k < hs.group_count && k < HUE_MAX_GROUPS; k++)
                same |= !hs.groups[k].is_zone && !strcmp(hs.groups[k].name, G->name);
            if (!strcmp(G->id, settings.hue_tile_group)) sel = n;
            snprintf(tm_hue_id[n++], sizeof tm_hue_id[0], "%s", G->id);
            char t[sizeof G->name + 19];
            tm_hue_opt(t, sizeof t, G->name, same ? " (zone)" : "", w - 56);   /* less the padding and the arrow */
            o += (size_t)snprintf(opts + o, sizeof opts - o, "\n%s", t);
        }
    if (!sel && settings.hue_tile_group[0]) {             /* chosen before, the bridge does not list it (now): keep it */
        sel = n;
        snprintf(tm_hue_id[n], sizeof tm_hue_id[0], "%s", settings.hue_tile_group);
        snprintf(opts + o, sizeof opts - o, "\n%s", tr("Hue: (niet gevonden)", "Hue: (not found)"));
    }
    lv_obj_t * dd = lv_dropdown_create(parent);
    lv_obj_set_size(dd, w, h);
    lv_obj_set_style_text_font(dd, SF(16), 0);
    lv_obj_set_style_text_font(lv_dropdown_get_list(dd), SF(16), 0);
    lv_coord_t pad = (h - lv_font_get_line_height(SF(16))) / 2 - lv_obj_get_style_border_width(dd, 0);
    lv_obj_set_style_pad_ver(dd, pad > 0 ? pad : 0, 0);   /* the theme's padding put the text too low in a flat one */
    lv_dropdown_set_options(dd, opts);
    lv_dropdown_set_selected(dd, (uint16_t)sel);
    lv_obj_add_event_cb(dd, tm_on_hue_room, LV_EVENT_VALUE_CHANGED, NULL);
    return dd;
}
/* Wisselen, the bottom line: "tick at least 2" until there are two, then the Hue tile's room when it is ticked. */
static void tm_bottom_line(int slot) {
    int few = tile_rot_count(slot) < 2;
    if (tm_hint) {
        if (few) lv_obj_clear_flag(tm_hint, LV_OBJ_FLAG_HIDDEN);
        else     lv_obj_add_flag(tm_hint, LV_OBJ_FLAG_HIDDEN);
    }
    if (tm_hue_dd) {
        if (!few && tile_slots_rot_has(slot, "local:hue")) lv_obj_clear_flag(tm_hue_dd, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_add_flag(tm_hue_dd, LV_OBJ_FLAG_HIDDEN);
    }
}

/* A tap on a tile of the map: move the yellow frame, build only the panel. */
static void tm_select_async(void * ud) {
    (void)ud;
    if (!tm_map || !tm_panel) return;
    uint32_t n = lv_obj_get_child_cnt(tm_map);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * c = lv_obj_get_child(tm_map, i);
        if (!lv_obj_has_flag(c, LV_OBJ_FLAG_CLICKABLE)) continue;   /* the "no tiles" label */
        lv_obj_set_style_border_width(c, (int)(intptr_t)lv_obj_get_user_data(c) == tm_sel ? 3 : 0, 0);
    }
    tm_build_panel();
}
static void tm_on_tile(lv_event_t * e) {
    int sel = (int)(intptr_t)lv_event_get_user_data(e);
    if (sel == tm_sel) return;
    tm_sel = sel;
    lv_async_call(tm_select_async, NULL);
}
static void tm_on_tab(lv_event_t * e) {
    tm_page = (int)(intptr_t)lv_event_get_user_data(e);
    tm_sel = -1;
    tm_rebuild_async();
}

/* One tile of the map: `sel` is what a tap selects, slot < 0 = fixed content (grey). */
static void tm_add_tile(int sel, int x0, int y0, int x1, int y1, int slot, int rotating) {
    lv_obj_t * b = lv_obj_create(tm_map);
    lv_obj_set_pos(b, x0, y0);
    lv_obj_set_size(b, x1 - x0, y1 - y0);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x1e304a), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_pad_all(b, 2, 0);
    lv_obj_set_style_border_width(b, sel == tm_sel ? 3 : 0, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xffcc44), 0);
    lv_obj_set_user_data(b, (void *)(intptr_t)sel);       /* (tm_select_async moves the frame) */
    lv_obj_add_event_cb(b, tm_on_tile, LV_EVENT_CLICKED, (void *)(intptr_t)sel);
    char nm[INTEG_NAME_MAX + 8];
    tm_tile_name(sel, slot, nm, sizeof nm);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_width(l, x1 - x0 - 8);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(l, SF(12), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(slot < 0 ? THEME_TEXT_DIM : 0xffffff), 0);   /* grey = fixed */
    lv_label_set_text(l, nm);
    lv_obj_center(l);
    if (rotating) {                                       /* three dots: this tile cycles */
        for (int k = 0; k < 3; k++) {
            lv_obj_t * d = lv_obj_create(b);
            lv_obj_set_size(d, 6, 6);
            lv_obj_clear_flag(d, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_style_radius(d, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_border_width(d, 0, 0);
            lv_obj_set_style_bg_color(d, lv_color_hex(k == 0 ? 0xffffff : 0x50607a), 0);
            lv_obj_align(d, LV_ALIGN_BOTTOM_MID, (k - 1) * 12, -2);
        }
    }
}

static void tm_build_map(void) {
    lv_obj_clean(tm_map);
    int mw = tm_mw, mh = tm_mh, n = 0;                    /* (the size set in tm_open) */
    if (tm_page == TM_DIM_PAGE) {                         /* the dim screen: the same 12 x 8 grid, its blocks */
        for (int id = 0; id < DB_COUNT; id++) {
            const dim_block_t * d = &g_dim_blocks[id];
            if (!d->visible) continue;
            n++;
            tm_add_tile(TM_DIM_SEL + id, d->col * mw / LAYOUT_COLS + 2, d->row * mh / LAYOUT_ROWS + 2,
                        (d->col + d->w) * mw / LAYOUT_COLS - 2, (d->row + d->h) * mh / LAYOUT_ROWS - 2,
                        dim_integ_index(id) >= 0 ? tile_slot_dim_k(dim_integ_index(id)) : -1, 0);
        }
    } else {
        for (int i = 0; i < g_layout.count; i++) {
            const layout_tile_t * t = &g_layout.tiles[i];
            if (!t->visible || t->page != tm_page) continue;
            n++;
            int slot = layout_tile_slot(&g_layout, i);
            tm_add_tile(i, t->col * mw / LAYOUT_COLS + 2, t->row * mh / LAYOUT_ROWS + 2,
                        (t->col + t->w) * mw / LAYOUT_COLS - 2, (t->row + t->h) * mh / LAYOUT_ROWS - 2,
                        slot, slot >= 0 && tile_slots_rotating(slot));
        }
    }
    if (!n) {
        lv_obj_t * l = lv_label_create(tm_map);
        lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(l, SF(16), 0);
        lv_label_set_text(l, tr("Geen tegels op deze pagina.", "No tiles on this page."));
        lv_obj_center(l);
    }
}

static void tm_set_mode(int slot, int on) {
    if (on && tile_rot_count(slot) == 0) {               /* start from what the tile shows now */
        const char * raw = tile_slots_binding_raw(slot);
        if (raw && raw[0] && tm_label_for(slot, raw)[0]) tile_slots_rot_set(slot, raw, 1);   /* only if it is in the list */
        else if (slot < 4 && !raw) tile_slots_rot_set(slot, "-", 1);
    }
    tile_rot_set_on(slot, on);                            /* saved when the window closes (modal_close) */
}
static void tm_on_mode(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);     /* slot * 2 + on */
    tm_set_mode(v / 2, v % 2);
    tm_rebuild_async();
}
static void tm_on_dd(lv_event_t * e) {
    on_tile_slot_change(e);                               /* binds and saves */
    lv_async_call(tm_async_cb, NULL);
}
/* The interval: only the four buttons change colour. Saved when the window closes. */
static void tm_on_secs(lv_event_t * e) {
    int ud = (int)(intptr_t)lv_event_get_user_data(e);    /* slot * 1000 + seconds */
    tile_rot_set_secs(ud / 1000, ud % 1000);
    for (int k = 0; k < 4; k++)
        if (tm_secs_btn[k])
            lv_obj_set_style_bg_color(tm_secs_btn[k], lv_color_hex(tm_secs_choice[k] == ud % 1000 ? 0x2e6e9e : 0x33445a), 0);
}
/* A tick box: the box has already changed itself; only the hint, and the dots in the map when
 * the tile starts or stops rotating, follow. Saved when the window closes. */
static void tm_on_member(lv_event_t * e) {
    int ud = (int)(intptr_t)lv_event_get_user_data(e);    /* slot * 1024 + entry */
    int slot = ud / 1024, idx = ud % 1024;
    lv_obj_t * cb = lv_event_get_target(e);
    int on = lv_obj_has_state(cb, LV_STATE_CHECKED) ? 1 : 0;
    int n = slot_entries(slot);
    if (idx >= n) return;
    const char * id = g_slot_entries[idx].id[0] ? g_slot_entries[idx].id : "-";
    int was = tile_slots_rotating(slot);
    if (!tile_slots_rot_set(slot, id, on)) lv_obj_clear_state(cb, LV_STATE_CHECKED);   /* list full */
    tm_bottom_line(slot);
    if (tile_slots_rotating(slot) != was) tm_build_map();   /* the dots of that tile */
}

static void on_modal_ext_pick(lv_event_t * e);
static void on_modal_wifiqr(lv_event_t * e);
/* Colour by state: user data slot * 4 + TILE_EXT_COL_*. */
static void tm_on_color(lv_event_t * e) {
    int ud = (int)(intptr_t)lv_event_get_user_data(e);
    tile_ext_set_color_mode(ud / 4, ud % 4);
    tm_rebuild_async();
}
/* A dim Integratie block: only while the device is on. User data: the slot. */
static void tm_on_only_on(lv_event_t * e) {
    int * on = tile_ext_dim_only_on((int)(intptr_t)lv_event_get_user_data(e));
    if (!on) return;
    *on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    settings_save();
}
static void tm_on_unbind(lv_event_t * e) {
    tile_ext_bind((int)(intptr_t)lv_event_get_user_data(e), TEXT_NONE, NULL, NULL);
    tm_rebuild_async();
}

static lv_obj_t * tm_label(lv_obj_t * p, const char * txt, int font, uint32_t col) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_font(l, SF(font), 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_text(l, txt);
    return l;
}

static void tm_build_panel(void) {
    lv_obj_clean(tm_panel);
    for (int k = 0; k < 4; k++) tm_secs_btn[k] = NULL;
    tm_hint = tm_hue_dd = NULL;
    int pw = tm_pw_out - 2 * TM_PAD, ph = tm_ph_out - 2 * TM_PAD;   /* the inner size (set in tm_open) */
    if (tm_sel < 0 || (tm_sel < TM_DIM_SEL && tm_sel >= g_layout.count)) {
        const char * txt = tr("Tik op een tegel om te kiezen wat hij laat zien.", "Tap a tile to choose what it shows.");
        if (tm_page == TM_DIM_PAGE) {                    /* the dim screen: only the Integratie blocks can be chosen */
            int any = 0;
            for (int k = 0; k < TILE_SLOT_DIM_N; k++) any |= g_dim_blocks[dim_integ_block(k)].visible;
            txt = any
                ? tr("Op het dimscherm kies je alleen wat de Integratie-blokken tonen. Tik op een ervan. "
                     "De andere blokken hebben een vaste inhoud. Wisselen kan op het dimscherm (nog) niet.",
                     "On the dim screen you only choose what the Integratie blocks show. Tap one. "
                     "The other blocks have fixed content. Rotating is not possible on the dim screen (yet).")
                : tr("Op het dimscherm kies je alleen wat een Integratie-blok toont, en er staat er geen. "
                     "Voeg er een toe in Instellingen > Dim indeling.",
                     "On the dim screen you only choose what an Integratie block shows, and there is none. "
                     "Add one in Settings > Dim layout.");
        }
        lv_obj_t * l = tm_label(tm_panel, txt, 16, THEME_TEXT_DIM);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, pw);
        return;
    }
    int slot = tm_sel >= TM_DIM_SEL ? (dim_integ_index(tm_sel - TM_DIM_SEL) >= 0 ? tile_slot_dim_k(dim_integ_index(tm_sel - TM_DIM_SEL)) : -1)
                                    : layout_tile_slot(&g_layout, tm_sel);
    char nm[INTEG_NAME_MAX + 8];
    tm_tile_name(tm_sel, slot, nm, sizeof nm);
    lv_obj_t * t = tm_label(tm_panel, nm, 22, 0xffffff);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, pw);
    lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 0);
    if (slot < 0) {                                       /* a tile with fixed content */
        lv_obj_t * l = tm_label(tm_panel, tr("De inhoud is niet te kiezen.", "The content cannot be chosen."), 16, THEME_TEXT_DIM);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, pw);
        lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, SY(40));
        return;
    }
    int can_rot = (tile_slot_dim_index(slot) < 0);        /* the dim screen's blocks do not rotate */
    int rot = can_rot && tile_rot_is_on_flag(slot);
    int y = SY(40);
    for (int k = 0; can_rot && k < 2; k++) {                         /* Vast | Wisselen */
        lv_obj_t * b = modal_small_btn(tm_panel, pw / 2 - 2, k ? tr("Wisselen", "Rotate") : tr("Vast", "Fixed"),
                                       (k == rot) ? 0x2e6e9e : 0x33445a, tm_on_mode, slot * 2 + k);
        lv_obj_set_height(b, SY(40));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, k * (pw / 2 + 2), y);
    }
    if (can_rot) y += SY(52);
    if (!rot) {
        char opts[1024];
        build_slot_options(slot, opts, sizeof opts);
        lv_obj_t * dd = lv_dropdown_create(tm_panel);
        lv_obj_set_size(dd, pw, SY(48));
        lv_obj_align(dd, LV_ALIGN_TOP_LEFT, 0, y);
        lv_dropdown_set_options(dd, opts);
        lv_dropdown_set_selected(dd, slot_dropdown_from_id(slot, tile_slots_binding_raw(slot)));
        lv_obj_set_style_text_font(dd, SF(16), 0);
        lv_obj_add_event_cb(dd, tm_on_dd, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);
        dd_tile_slot[slot] = dd;
        int xk = tile_ext_kind(slot);                         /* the source of the bound device (static text: LVGL keeps the pointer) */
        if (xk) lv_dropdown_set_text(dd, xk == TEXT_HA ? "Home Assistant" : xk == TEXT_DZ ? "Domoticz" : "Homey");
        y += SY(58);
        const char * raw = tile_slots_binding_raw(slot);
        if (raw && !strcmp(raw, "local:hue")) {               /* which room the Hue tile shows */
            lv_obj_align(tm_hue_room_dd(tm_panel, pw, SY(48)), LV_ALIGN_TOP_LEFT, 0, y);
            y += SY(58);
        }
        if (slot >= 4) {                                      /* an HA entity, Domoticz or Homey device on the tile, or the WiFi network of a QR tile */
            const char * bnd = tile_slots_binding_raw(slot);
            char cur[140];
            tile_ext_describe(slot, cur, sizeof cur);
            if (cur[0]) {
                lv_obj_t * l = lv_label_create(tm_panel);
                lv_obj_set_style_text_font(l, SF(14), 0);
                lv_obj_set_style_text_color(l, lv_color_hex(0xffcc44), 0);
                lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
                lv_obj_set_width(l, pw);
                lv_label_set_text_fmt(l, "%s %s", tr("Nu:", "Now:"), cur);
                lv_obj_align(l, LV_ALIGN_TOP_LEFT, 0, y);
                y += SY(24);
                if (xk) {                                     /* colour by on / off: Geen | Aan rood | Aan groen */
                    static const char * const nl[3] = { "Geen kleur", "Aan = rood", "Aan = groen" };
                    static const char * const en[3] = { "No colour", "On = red", "On = green" };
                    static const uint32_t col[3] = { 0x33445a, 0x8e3a34, 0x2e6e3a };
                    int cm = tile_ext_color_mode(slot), bw = (pw - 8) / 3;
                    for (int k = 0; k < 3; k++) {
                        lv_obj_t * b = modal_small_btn(tm_panel, bw, tr(nl[k], en[k]), col[k], tm_on_color, slot * 4 + k);
                        lv_obj_set_height(b, SY(38));
                        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), SF(14), 0);
                        lv_obj_set_style_border_width(b, k == cm ? 2 : 0, 0);
                        lv_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
                        lv_obj_align(b, LV_ALIGN_TOP_LEFT, k * (bw + 4), y);
                    }
                    y += SY(44);
                    /* this dialog saves at once; the layout editors' Opslaan is for the blocks only */
                    lv_obj_t * sv = tm_label(tm_panel, tr("Wordt meteen bewaard.", "Saved at once."), 14, THEME_TEXT_DIM);
                    lv_label_set_long_mode(sv, LV_LABEL_LONG_DOT);
                    lv_obj_set_size(sv, pw, lv_font_get_line_height(SF(14)));
                    lv_obj_align(sv, LV_ALIGN_TOP_LEFT, 0, y);
                    y += SY(22);
                    if (tile_ext_dim_only_on(slot)) {          /* a dim Integratie block */
                        lv_obj_t * cb = lv_checkbox_create(tm_panel);
                        lv_checkbox_set_text(cb, tr("Alleen tonen als hij aan / open is", "Only show it while on / open"));
                        lv_obj_set_style_text_font(cb, SF(14), 0);
                        lv_obj_set_style_text_color(cb, lv_color_hex(0xffffff), 0);
                        if (*tile_ext_dim_only_on(slot)) lv_obj_add_state(cb, LV_STATE_CHECKED);
                        lv_obj_add_event_cb(cb, tm_on_only_on, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);
                        lv_obj_align(cb, LV_ALIGN_TOP_LEFT, 0, y);
                        y += SY(34);
                    }
                }
                lv_obj_t * u = modal_small_btn(tm_panel, pw, tr("Ontkoppel", "Unlink"), 0x6e2e2e, tm_on_unbind, slot);
                lv_obj_set_height(u, SY(38)); lv_obj_align(u, LV_ALIGN_TOP_LEFT, 0, y); y += SY(44);
            }
            if (bnd && !strcmp(bnd, "local:wifiqr")) {
                lv_obj_t * w = modal_small_btn(tm_panel, pw, tr("WiFi-netwerk...", "WiFi network..."), 0x2f8f6f, on_modal_wifiqr, 0);
                lv_obj_set_height(w, SY(38)); lv_obj_align(w, LV_ALIGN_TOP_LEFT, 0, y); y += SY(44);
            }
            if (settings.enable_ha) {
                lv_obj_t * b = modal_small_btn(tm_panel, pw, "Home Assistant...", 0x2e4e6e, on_modal_ext_pick, slot * 4);
                lv_obj_set_height(b, SY(38)); lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, y); y += SY(44);
            }
            if (settings.enable_domoticz && settings.domoticz_host[0]) {
                lv_obj_t * b = modal_small_btn(tm_panel, pw, "Domoticz...", 0x2e4e6e, on_modal_ext_pick, slot * 4 + 1);
                lv_obj_set_height(b, SY(38)); lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, y); y += SY(44);
            }
            if (settings.enable_homey && settings.homey_host[0]) {
                lv_obj_t * b = modal_small_btn(tm_panel, pw, "Homey...", 0x2e4e6e, on_modal_ext_pick, slot * 4 + 2);
                lv_obj_set_height(b, SY(38)); lv_obj_align(b, LV_ALIGN_TOP_LEFT, 0, y); y += SY(44);
            }
        }
        if (can_rot) {
            lv_obj_t * h = tm_label(tm_panel, tr("Kies Wisselen om meer dingen om de beurt te tonen.", "Choose Rotate to show several things in turn."), 14, THEME_TEXT_DIM);
            lv_label_set_long_mode(h, LV_LABEL_LONG_WRAP);
            lv_obj_set_width(h, pw);
            lv_obj_align(h, LV_ALIGN_TOP_LEFT, 0, y + SY(4));
        }
        return;
    }
    /* "Elke" and four buttons 5 / 10 / 20 / 30 s (an interval that is not one of them, from an
     * old config, lights no button and stays until a button is tapped) */
    tm_label(tm_panel, tr("Elke", "Every"), 16, 0xffffff);
    lv_obj_t * lab = lv_obj_get_child(tm_panel, -1);
    lv_obj_align(lab, LV_ALIGN_TOP_LEFT, 0, y + SY(9));
    lv_obj_update_layout(lab);
    int bx = lv_obj_get_width(lab) + SX(10), nb = (int)(sizeof tm_secs_choice / sizeof tm_secs_choice[0]);
    int bw = (pw - bx - (nb - 1) * 4) / nb, cur = tile_slots_rot_seconds(slot);
    for (int k = 0; k < nb; k++) {
        char t[8];
        snprintf(t, sizeof t, "%d s", tm_secs_choice[k]);
        lv_obj_t * b = modal_small_btn(tm_panel, bw, t, cur == tm_secs_choice[k] ? 0x2e6e9e : 0x33445a,
                                       tm_on_secs, slot * 1000 + tm_secs_choice[k]);
        tm_secs_btn[k] = b;
        lv_obj_set_height(b, SY(40));
        lv_obj_set_style_text_font(lv_obj_get_child(b, 0), SF(16), 0);
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, bx + k * (bw + 4), y);
    }
    y += SY(52);
    /* The list: A-Z, no upper limit, in two columns so it fits the panel without scrolling
     * (it only scrolls when there are more apps than room). */
    lv_obj_t * sc = lv_obj_create(tm_panel);
    int sc_h = ph - y - SY(slot < 4 ? 42 : 30);           /* room for the bottom line (tm_bottom_line; Hue: slots 0..3) */
    lv_obj_set_size(sc, pw + 12, sc_h);
    lv_obj_align(sc, LV_ALIGN_TOP_LEFT, -6, y);
    lv_obj_set_style_bg_opa(sc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sc, 0, 0);
    lv_obj_set_style_pad_all(sc, 0, 0);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_AUTO);
    int n = slot_entries(slot), first = (slot < 4 ? 0 : 1);
    int rows_fit = sc_h / SY(34), cnt = n - first;
    int cols = cnt > rows_fit ? 2 : 1;
    int rows = cols == 2 ? (cnt + 1) / 2 : cnt;
    int colw = (pw + 12) / cols;
    for (int i = first; i < n; i++) {
        const char * id = g_slot_entries[i].id[0] ? g_slot_entries[i].id : "-";
        int j = i - first, c = j / rows, r = j % rows;
        lv_obj_t * cb = lv_checkbox_create(sc);
        lv_checkbox_set_text(cb, g_slot_entries[i].label);
        lv_obj_set_style_text_font(cb, SF(cols == 2 ? 14 : 16), 0);
        lv_obj_set_style_text_color(cb, lv_color_hex(0xffffff), 0);
        lv_obj_align(cb, LV_ALIGN_TOP_LEFT, 6 + c * colw, r * SY(34));
        if (tile_slots_rot_has(slot, id)) lv_obj_add_state(cb, LV_STATE_CHECKED);
        lv_obj_add_event_cb(cb, tm_on_member, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)(slot * 1024 + i));
    }
    /* always made, tm_bottom_line shows the one that applies */
    tm_hint = tm_label(tm_panel, tr("Vink minstens 2 aan om te wisselen.", "Tick at least 2 to rotate."), 14, 0xffcc44);
    lv_label_set_long_mode(tm_hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(tm_hint, pw);
    lv_obj_align(tm_hint, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    if (slot < 4) {
        tm_hue_dd = tm_hue_room_dd(tm_panel, pw, SY(38));
        lv_obj_align(tm_hue_dd, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    }
    tm_bottom_line(slot);
}

static void tm_build_tabs(void) {
    int on[LAYOUT_PAGES + 1] = {0};                       /* pages 3..5 exist only when the layout puts a tile on them */
    on[0] = on[1] = on[TM_DIM_PAGE] = on[tm_page] = 1;
    for (int i = 0; i < g_layout.count; i++)
        if (g_layout.tiles[i].visible) on[g_layout.tiles[i].page] = 1;
    int nshow = 0;
    for (int k = 0; k <= LAYOUT_PAGES; k++) nshow += on[k];
    int gap = SX(8), nw = SX(52);                         /* the tabs fill the map's width; "2".."5" are narrow */
    int ww = (tm_mw - (nshow - 1) * gap - (nshow - 2) * nw) / 2;
    for (int k = 0, x = 0; k <= LAYOUT_PAGES; k++) {
        int w = k == 0 || k == TM_DIM_PAGE ? ww : nw;
        lv_obj_set_style_bg_color(tm_tab[k], lv_color_hex(k == tm_page ? 0x2e6e9e : 0x33445a), 0);
        if (!on[k]) { lv_obj_add_flag(tm_tab[k], LV_OBJ_FLAG_HIDDEN); continue; }
        lv_obj_clear_flag(tm_tab[k], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(tm_tab[k], w);
        lv_obj_set_pos(tm_tab[k], x, tm_y0 + tm_mh + SY(10));   /* under the map */
        x += w + gap;
    }
}

static void tm_rebuild_all(void) {
    tm_build_tabs();
    tm_build_map();
    tm_build_panel();
}

/* slot >= 0: open with that tile selected (from the single-tile window). */
static void tm_open(int slot) {
    g_modal_wide = 1;                                     /* the whole width (STYLEGUIDE section 9) */
    lv_obj_t * p = modal_open(tr("Tegelinhoud", "Tile content"), 500);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);         /* everything fits: no scrolling */
    int is_t1 = (DISP_VER < 600);
    tm_y0 = is_t1 ? 60 : 70;
    {   /* the content column of a wide window (modal_open): the screen less SX(24), less 2 x 20 */
        int cw = DISP_HOR - SX(24) - 40;
        int ch = DISP_VER - tm_y0 - SY(12);              /* down to the bottom, a small margin */
        int gap = SX(14);
        tm_pw_out = SX(390);
        tm_ph_out = ch;
        tm_mw = cw - tm_pw_out - gap;
        tm_mh = ch - SY(46) - SY(10);                     /* the tabs under it */
    }
    tm_page = 0;
    tm_sel = -1;
    int dk = tile_slot_dim_index(slot);                   /* a dim Integratie block: the Dimscherm tab, that block */
    if (dk >= 0 && g_dim_blocks[dim_integ_block(dk)].visible) { tm_page = TM_DIM_PAGE; tm_sel = TM_DIM_SEL + dim_integ_block(dk); }
    for (int i = 0; slot >= 0 && dk < 0 && i < g_layout.count; i++)
        if (layout_tile_slot(&g_layout, i) == slot) { tm_page = g_layout.tiles[i].page; tm_sel = i; break; }

    tm_map = lv_obj_create(p);
    lv_obj_set_size(tm_map, tm_mw, tm_mh);
    lv_obj_set_pos(tm_map, 0, tm_y0);
    lv_obj_set_style_bg_opa(tm_map, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(tm_map, 0, 0);
    lv_obj_set_style_pad_all(tm_map, 0, 0);
    lv_obj_clear_flag(tm_map, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(tm_map, tm_on_del, LV_EVENT_DELETE, &tm_map);

    for (int k = 0; k <= LAYOUT_PAGES; k++) {
        char nm[24];
        if (k == TM_DIM_PAGE) snprintf(nm, sizeof nm, "%s", tr("Dimscherm", "Dim screen"));
        else if (k) snprintf(nm, sizeof nm, "%d", k + 1);
        else snprintf(nm, sizeof nm, "%s", tr("Pagina 1", "Page 1"));
        tm_tab[k] = modal_small_btn(p, SX(130), nm, 0x33445a, tm_on_tab, k);
        lv_obj_set_height(tm_tab[k], SY(46));
    }

    tm_panel = lv_obj_create(p);
    lv_obj_set_size(tm_panel, tm_pw_out, tm_ph_out);
    lv_obj_set_pos(tm_panel, tm_mw + SX(14), tm_y0);
    lv_obj_set_style_bg_color(tm_panel, lv_color_hex(0x0e1a2a), 0);
    lv_obj_set_style_bg_opa(tm_panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(tm_panel, 0, 0);
    lv_obj_set_style_radius(tm_panel, 14, 0);
    lv_obj_set_style_pad_all(tm_panel, TM_PAD, 0);
    lv_obj_clear_flag(tm_panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(tm_panel, tm_on_del, LV_EVENT_DELETE, &tm_panel);

    tm_rebuild_all();
}

void open_tile_slots_modal(lv_event_t * e) {
    (void)e;
    tm_open(-1);
}

/* The tile window with this slot's tile selected. */
void screen_settings_open_tile_map_for(int slot) {
    tm_open(slot);
}

/* Public entry point called by screen_home.c long-press handler. Just
 * opens the same window — keeps the picker UI consistent. */
void screen_settings_open_tile_slots_modal(void) {
    open_tile_slots_modal(NULL);
}

/* "Home Assistant..." / "Domoticz..." / "Homey..." in the tile dialog: pick an
 * entity / device for the tile (user data: slot * 4 + source, 0 HA, 1 Domoticz, 2 Homey). */
static void on_modal_ext_pick(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    modal_close(e);
    screen_ext_picker_open_tile(v / 4, v % 4);
}
static void wq_open_action(void * ctx) { (void)ctx; screen_settings_open_wifiqr_modal(); }
static void on_modal_wifiqr(lv_event_t * e) {
    modal_close(e);
    pin_gate(wq_open_action, NULL);       /* the dialog shows the network: PIN when set */
}
lv_obj_t * modal_small_btn(lv_obj_t * parent, int w, const char * txt, uint32_t col,
                                  lv_event_cb_t cb, int ud) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, w, SY(50));
    lv_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}

/* The window of one tile (a long press, a tap on an empty tile, the dim screen's block):
 * the same screen as Tegelinhoud, with that tile selected. */
void screen_settings_open_tile_slot_single_modal(int slot) {
    if (slot < 0 || slot >= TILE_SLOT_COUNT) return;
    tm_open(slot);
}

/* Bluetooth-sensoren (ReToon, Toon 2): built per open. */
