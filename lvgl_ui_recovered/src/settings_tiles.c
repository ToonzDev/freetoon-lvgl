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

/* One tile dropdown's choices: index 0 is "Geen" / "Ingebouwd (...)" (id ""), the rest -
 * built-in tile types, marketplace apps by their own name and picked Bluetooth sensors - in one
 * alphabetical list (case-insensitive). The option text, a picked index and the current binding
 * all go through slot_entries(), so they always agree. UI thread only (static buffer). */
typedef struct { char id[INTEG_ID_MAX + 8]; char label[INTEG_NAME_MAX + 8]; } slot_entry_t;
#define SLOT_ENTRIES_MAX (12 + MAX_INSTALLED_INTEGRATIONS + BLESENS_PICK_MAX)
static slot_entry_t g_slot_entries[SLOT_ENTRIES_MAX];

static void slot_entry_add(int * n, const char * id, const char * label) {
    if (*n >= SLOT_ENTRIES_MAX) return;
    snprintf(g_slot_entries[*n].id, sizeof g_slot_entries[*n].id, "%s", id);
    snprintf(g_slot_entries[*n].label, sizeof g_slot_entries[*n].label, "%s", label);
    (*n)++;
}

static int slot_entries(int slot) {
    int n = 0;
    if (slot == TILE_SLOT_DIM) {
        slot_entry_add(&n, "", tr("Geen", "None"));
    } else if (slot < 4) {
        slot_entry_add(&n, "", slot == 0 ? tr("Ingebouwd (Energie)", "Built-in (Energy)")
                             : slot == 1 ? tr("Ingebouwd (Familie)", "Built-in (Family)")
                             : slot == 2 ? tr("Ingebouwd (Ventilatie)", "Built-in (Ventilation)")
                             :             tr("Ingebouwd (Water)", "Built-in (Water)"));
        slot_entry_add(&n, "local:agenda", tr("Agenda", "Calendar"));
        slot_entry_add(&n, "local:waste",  tr("Afval", "Waste"));
        slot_entry_add(&n, "local:hue",    "Philips Hue");
    } else {
        slot_entry_add(&n, "", tr("Geen", "None"));
        slot_entry_add(&n, "local:energy", tr("Energie", "Energy"));
        slot_entry_add(&n, "local:family", tr("Familie", "Family"));
        slot_entry_add(&n, "local:vent",   tr("Ventilatie", "Ventilation"));
        slot_entry_add(&n, "local:water",  tr("Water", "Water"));
        slot_entry_add(&n, "local:agenda", tr("Agenda", "Calendar"));
        slot_entry_add(&n, "local:waste",  tr("Afval", "Waste"));
        slot_entry_add(&n, "local:wifiqr", tr("WiFi QR-code", "WiFi QR code"));
    }
    int total = tile_slots_integration_count();
    for (int i = 0; i < total; i++) {
        const integration_meta_t * m = tile_slots_integration_at(i);
        if (m) slot_entry_add(&n, m->id, tile_slots_integration_name(m));
    }
    if (slot >= 4 && slot != TILE_SLOT_DIM)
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
    lv_dropdown_set_text(dd, NULL);            /* drop the "Home Assistant / Domoticz" caption */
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
    lv_label_set_text_fmt(l, LV_SYMBOL_DOWNLOAD "  %s", tr("Marketplace openen", "Open Marketplace"));
    lv_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    lv_obj_center(l);
    return b;
}

void open_tile_slots_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Tegelslots", "Tile slots"), 500);

    /* 8 real physical slots hosted in a vertical scroller */
    lv_obj_t * sc = lv_obj_create(p);
    lv_obj_set_size(sc, SX(820), (DISP_VER < 600) ? 250 : SY(320));
    lv_obj_align(sc, LV_ALIGN_TOP_LEFT, 0, SY(64));
    lv_obj_set_style_bg_opa(sc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sc, 0, 0);
    lv_obj_set_style_pad_all(sc, 0, 0);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_AUTO);

    int y = 0;

    /* Section 1: Startscherm (4 vaste tegels) */
    lv_obj_t * sec1 = lv_label_create(sc);
    lv_obj_set_style_text_font(sec1, SF(20), 0);
    lv_obj_set_style_text_color(sec1, lv_color_hex(0xffcc44), 0);
    lv_label_set_text(sec1, tr("Startscherm (4 vaste tegels)", "Home screen (4 fixed tiles)"));
    lv_obj_align(sec1, LV_ALIGN_TOP_LEFT, SX(8), y + 6);
    y += 34;

    for (int s = 0; s < 4; s++) {
        lv_obj_t * row = lv_obj_create(sc);
        lv_obj_set_size(row, SX(790), SY(72));
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(4), y);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x152033), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t * lbl = lv_label_create(row);
        lv_obj_set_style_text_font(lbl, SF(22), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(lbl, tile_slot_label(s));
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, SX(8), 0);

        char slot_opts[1024];
        build_slot_options(s, slot_opts, sizeof slot_opts);

        lv_obj_t * dd = lv_dropdown_create(row);
        lv_obj_set_size(dd, SX(480), SY(56));
        lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-8), 0);
        lv_dropdown_set_options(dd, slot_opts);
        lv_dropdown_set_selected(dd, slot_dropdown_from_id(s, tile_slots_binding(s)));
        lv_obj_set_style_text_font(dd, SF(22), 0);
        lv_obj_add_event_cb(dd, on_tile_slot_change, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)s);
        dd_tile_slot[s] = dd;

        y += 82;
    }

    y += 10;
    /* Section 2: Pagina 2 (Veegscherm - 4 tegels) */
    lv_obj_t * sec2 = lv_label_create(sc);
    lv_obj_set_style_text_font(sec2, SF(20), 0);
    lv_obj_set_style_text_color(sec2, lv_color_hex(0xffcc44), 0);
    lv_label_set_text(sec2, tr("Pagina 2 (Veegscherm - 4 tegels)", "Page 2 (Swipe screen - 4 tiles)"));
    lv_obj_align(sec2, LV_ALIGN_TOP_LEFT, SX(8), y + 6);
    y += 34;

    for (int s = 4; s < 8; s++) {
        lv_obj_t * row = lv_obj_create(sc);
        lv_obj_set_size(row, SX(790), SY(72));
        lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(4), y);
        lv_obj_set_style_bg_color(row, lv_color_hex(0x152033), 0);
        lv_obj_set_style_radius(row, 10, 0);
        lv_obj_set_style_pad_all(row, 8, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t * lbl = lv_label_create(row);
        lv_obj_set_style_text_font(lbl, SF(22), 0);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xffffff), 0);
        lv_label_set_text(lbl, tile_slot_label(s));
        lv_obj_align(lbl, LV_ALIGN_LEFT_MID, SX(8), 0);

        char slot_opts[1024];
        build_slot_options(s, slot_opts, sizeof slot_opts);

        lv_obj_t * dd = lv_dropdown_create(row);
        lv_obj_set_size(dd, SX(480), SY(56));
        lv_obj_align(dd, LV_ALIGN_RIGHT_MID, SX(-8), 0);
        lv_dropdown_set_options(dd, slot_opts);
        lv_dropdown_set_selected(dd, slot_dropdown_from_id(s, tile_slots_binding(s)));
        lv_obj_set_style_text_font(dd, SF(22), 0);
        lv_obj_add_event_cb(dd, on_tile_slot_change, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)s);
        dd_tile_slot[s] = dd;

        y += 82;
    }

    lv_obj_t * hint = lv_label_create(p);
    lv_obj_set_style_text_font(hint, SF(18), 0);
    lv_obj_set_style_text_color(hint, lv_color_hex(0x88aabb), 0);
    lv_obj_set_width(hint, SX(540));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_label_set_text(hint,
        tr("Startscherm: 4 tegels rechts. Pagina 2: 4 tegels op het veegscherm. "
           "\"Ingebouwd\" of \"Geen\" herstelt de standaardinhoud.",
           "Home screen: 4 tiles right. Page 2: 4 tiles on the swipe screen. "
           "\"Built-in\" or \"None\" keeps default content."));
    lv_obj_align(hint, LV_ALIGN_BOTTOM_LEFT, SX(4), SY(-8));
    marketplace_button(p);
}

/* Public entry point called by screen_home.c long-press handler. Just
 * opens the same modal — keeps the picker UI consistent. */
void screen_settings_open_tile_slots_modal(void) {
    open_tile_slots_modal(NULL);
}

/* "Home Assistant..." / "Domoticz..." in the tile dialog: pick an entity /
 * device for the tile (user data: slot * 2 + dz). */
static void on_modal_ext_pick(lv_event_t * e) {
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    modal_close(e);
    screen_ext_picker_open_tile(v / 2, v % 2);
}
static void wq_open_action(void * ctx) { (void)ctx; screen_settings_open_wifiqr_modal(); }
static void on_modal_wifiqr(lv_event_t * e) {
    modal_close(e);
    pin_gate(wq_open_action, NULL);       /* the dialog shows the network: PIN when set */
}
static void on_modal_ext_unbind(lv_event_t * e) {
    int slot = (int)(intptr_t)lv_event_get_user_data(e);
    tile_ext_bind(slot, TEXT_NONE, NULL, NULL);
    modal_close(e);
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

/* Open single-slot assignment modal for a specific tile slot
 * (0..TILE_SLOT_COUNT-1: home, page 2, page 3 and the dim screen's slot). */
void screen_settings_open_tile_slot_single_modal(int slot) {
    if (slot < 0 || slot >= TILE_SLOT_COUNT) return;
    char title[64];
    snprintf(title, sizeof title, "%s: %s", tr("Tegel toewijzen", "Assign tile"), tile_slot_label(slot));
    /* taller from slot 4 on: room for "Nu: ..." + the HA / Domoticz buttons */
    lv_obj_t * p = modal_open(title, slot >= 4 ? 340 : 260);

    lv_obj_t * info = lv_label_create(p);
    lv_obj_set_style_text_font(info, SF(18), 0);
    lv_obj_set_style_text_color(info, lv_color_hex(0x88aabb), 0);
    lv_label_set_text(info, tr("Kies welke integratie of inhoud op deze tegel getoond wordt:",
                               "Choose which integration or content is displayed on this tile:"));
    lv_obj_align(info, LV_ALIGN_TOP_LEFT, SX(20), SY(70));

    char slot_opts[1024];
    build_slot_options(slot, slot_opts, sizeof slot_opts);

    lv_obj_t * dd = lv_dropdown_create(p);
    lv_obj_set_size(dd, SX(540), SY(56));
    lv_obj_align(dd, LV_ALIGN_TOP_LEFT, SX(20), SY(104));
    lv_dropdown_set_options(dd, slot_opts);
    lv_dropdown_set_selected(dd, slot_dropdown_from_id(slot, tile_slots_binding(slot)));
    lv_obj_set_style_text_font(dd, SF(22), 0);
    lv_obj_add_event_cb(dd, on_tile_slot_change, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)slot);
    dd_tile_slot[slot] = dd;
    if (tile_ext_kind(slot)) lv_dropdown_set_text(dd, tr("Home Assistant / Domoticz", "Home Assistant / Domoticz"));

    /* An HA entity or Domoticz device on the tile (not on the four fixed
     * home tiles, which have their own content). */
    if (slot >= 4) {
        const char * bnd = tile_slots_binding(slot);
        if (bnd && !strcmp(bnd, "local:wifiqr")) {      /* which network the QR code holds */
            lv_obj_t * w = modal_small_btn(p, SX(250), tr("WiFi-netwerk...", "WiFi network..."), 0x2f8f6f, on_modal_wifiqr, 0);
            lv_obj_align(w, LV_ALIGN_TOP_RIGHT, SX(-4), SY(160));
        }
        char cur[140];
        tile_ext_describe(slot, cur, sizeof cur);
        if (cur[0]) {
            lv_obj_t * l = lv_label_create(p);
            lv_obj_set_style_text_font(l, SF(16), 0);
            lv_obj_set_style_text_color(l, lv_color_hex(0xffcc44), 0);
            lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
            lv_obj_set_width(l, SX(560));
            lv_label_set_text_fmt(l, "%s %s", tr("Nu:", "Now:"), cur);
            lv_obj_align(l, LV_ALIGN_TOP_LEFT, SX(20), SY(172));
            lv_obj_t * u = modal_small_btn(p, SX(160), tr("Ontkoppel", "Unlink"), 0x6e2e2e, on_modal_ext_unbind, slot);
            lv_obj_align(u, LV_ALIGN_TOP_RIGHT, SX(-4), SY(160));
        }
        int x = SX(4);
        if (settings.enable_ha) {
            lv_obj_t * b = modal_small_btn(p, SX(250), "Home Assistant...", 0x2e4e6e, on_modal_ext_pick, slot * 2);
            lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, x, SY(-8));
            x += SX(260);
        }
        if (settings.enable_domoticz && settings.domoticz_host[0]) {
            lv_obj_t * b = modal_small_btn(p, SX(250), "Domoticz...", 0x2e4e6e, on_modal_ext_pick, slot * 2 + 1);
            lv_obj_align(b, LV_ALIGN_BOTTOM_LEFT, x, SY(-8));
        }
    }

    marketplace_button(p);
}

/* Auto-rotate modal widgets */
static lv_obj_t * sw_rotate       = NULL;
static lv_obj_t * ta_rotate_secs  = NULL;
static lv_obj_t * rotate_cb[16]   = {0};
static char       rotate_cb_id[16][48];
static int        rotate_cb_count = 0;

static int rotate_member_is_checked(const char * id) {
    char wrap[300];
    snprintf(wrap, sizeof wrap, ",%s,", settings.tile_rotate_members);
    char needle[52];
    snprintf(needle, sizeof needle, ",%s,", id);
    return strstr(wrap, needle) != NULL;
}
static void on_rotate_apply(lv_event_t * e) {
    (void)e;
    if (sw_rotate) settings.tile_rotate_enabled = lv_obj_has_state(sw_rotate, LV_STATE_CHECKED) ? 1 : 0;
    if (ta_rotate_secs) {
        int v = atoi(lv_textarea_get_text(ta_rotate_secs));
        settings.tile_rotate_seconds = v < 3 ? 3 : (v > 120 ? 120 : v);
    }
    char buf[256] = ""; int first = 1;
    for (int i = 0; i < rotate_cb_count; i++) {
        if (rotate_cb[i] && lv_obj_has_state(rotate_cb[i], LV_STATE_CHECKED)) {
            if (!first) strncat(buf, ",", sizeof buf - strlen(buf) - 1);
            strncat(buf, rotate_cb_id[i], sizeof buf - strlen(buf) - 1);
            first = 0;
        }
    }
    snprintf(settings.tile_rotate_members, sizeof settings.tile_rotate_members, "%s", buf);
    settings_save();
}
lv_obj_t * marketplace_button(lv_obj_t * parent);   /* defined above (Tile slots modal) */

/* Add one rotate-member checkbox (id + label) to the scroll container. */
static void rotate_add_cb(lv_obj_t * sc, const char * id, const char * label, int * cy) {
    if (rotate_cb_count >= 16) return;
    lv_obj_t * cb = lv_checkbox_create(sc);
    lv_checkbox_set_text(cb, label);
    lv_obj_set_style_text_font(cb, SF(22), 0);
    lv_obj_set_style_text_color(cb, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_align(cb, LV_ALIGN_TOP_LEFT, SX(6), *cy);
    if (rotate_member_is_checked(id)) lv_obj_add_state(cb, LV_STATE_CHECKED);
    rotate_cb[rotate_cb_count] = cb;
    snprintf(rotate_cb_id[rotate_cb_count], 48, "%s", id);
    rotate_cb_count++;
    *cy += (DISP_VER < 600) ? 44 : 50;
}

void open_rotate_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Tegel automatisch wisselen", "Auto-rotate tile"), 540);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_pad_bottom(p, 0, 0);

    int is_t1 = (DISP_VER < 600);
    int y = is_t1 ? 60 : 70;

    sw_rotate = modal_add_enable(tr("Inschakelen", "Enable"), settings.tile_rotate_enabled, NULL, NULL);

    lv_obj_t * lbl = lv_label_create(p);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, tr("Interval (s):", "Interval (s):"));
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, SX(4), y);
    ta_rotate_secs = lv_textarea_create(p);
    ta_make_numeric(ta_rotate_secs);
    lv_obj_set_size(ta_rotate_secs, SX(160), SY(44));
    lv_obj_align(ta_rotate_secs, LV_ALIGN_TOP_LEFT, SX(200), y - 4);
    lv_textarea_set_one_line(ta_rotate_secs, true);
    lv_textarea_set_accepted_chars(ta_rotate_secs, "0123456789");
    char sbuf[8]; snprintf(sbuf, sizeof sbuf, "%d", settings.tile_rotate_seconds);
    lv_textarea_set_text(ta_rotate_secs, sbuf);
    y += is_t1 ? 48 : 58;

    rotate_cb_count = 0;

    lv_obj_t * pick = lv_label_create(p);
    lv_obj_set_style_text_color(pick, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(pick, SF(18), 0);
    lv_label_set_text(pick, tr("Wissel tussen:", "Cycle through:"));
    lv_obj_align(pick, LV_ALIGN_TOP_LEFT, SX(4), y);
    y += is_t1 ? 28 : 34;

    int h = SY(540);
    int sc_bottom = h - (is_t1 ? 78 : 98);
    int sc_h = sc_bottom - y;
    if (sc_h < 60) sc_h = 60;

    lv_obj_t * sc = lv_obj_create(p);
    lv_obj_set_size(sc, SX(820), sc_h);
    lv_obj_align(sc, LV_ALIGN_TOP_LEFT, SX(4), y);
    lv_obj_set_style_bg_opa(sc, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sc, 0, 0);
    lv_obj_set_style_clip_corner(sc, true, 0);
    lv_obj_set_style_pad_all(sc, 0, 0);
    lv_obj_set_style_pad_left(sc, SX(4), 0);
    lv_obj_set_style_pad_top(sc, 4, 0);
    lv_obj_set_style_pad_bottom(sc, 4, 0);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_AUTO);
    int cy = 0;

    /* Built-in local integrations that are switched on and the installed marketplace apps (by
     * their own name), in one alphabetical list. */
    struct { const char * id, * label; } rl[32 + MAX_INSTALLED_INTEGRATIONS];
    int nr = 0;
    int nl = tile_slots_local_count();
    for (int i = 0; i < nl && nr < 32; i++)
        if (tile_slots_local_enabled(i)) { rl[nr].id = tile_slots_local_id(i); rl[nr].label = tile_slots_local_label(i); nr++; }
    int ni = tile_slots_integration_count();
    for (int i = 0; i < ni; i++) {
        const integration_meta_t * im = tile_slots_integration_at(i);
        if (im) { rl[nr].id = im->id; rl[nr].label = tile_slots_integration_name(im); nr++; }
    }
    for (int i = 1; i < nr; i++)
        for (int k = i; k > 0 && strcasecmp(rl[k - 1].label, rl[k].label) > 0; k--) {
            const char * t = rl[k].id; rl[k].id = rl[k - 1].id; rl[k - 1].id = t;
            t = rl[k].label; rl[k].label = rl[k - 1].label; rl[k - 1].label = t;
        }
    for (int i = 0; i < nr; i++) rotate_add_cb(sc, rl[i].id, rl[i].label, &cy);

    if (rotate_cb_count == 0) {
        lv_obj_t * m = lv_label_create(sc);
        lv_obj_set_style_text_color(m, lv_color_hex(0x88aabb), 0);
        lv_obj_set_style_text_font(m, SF(18), 0);
        lv_obj_set_width(m, SX(780));
        lv_label_set_long_mode(m, LV_LABEL_LONG_WRAP);
        lv_label_set_text(m, tr("Geen integraties aan. Zet ze aan bij Integraties, of installeer er een uit de Marketplace.", "No integrations on. Enable them under Integrations, or install one from the Marketplace."));
    }

    /* Remark pointing at the marketplace for more, placed above bottom buttons */
    lv_obj_t * note = lv_label_create(p);
    lv_obj_set_style_text_color(note, lv_color_hex(0x88aabb), 0);
    lv_obj_set_style_text_font(note, SF(18), 0);
    lv_obj_set_width(note, SX(800));
    lv_label_set_long_mode(note, LV_LABEL_LONG_WRAP);
    lv_label_set_text(note, tr("Meer integraties vind je in de Marketplace.", "Find more integrations in the Marketplace."));
    lv_obj_align(note, LV_ALIGN_BOTTOM_LEFT, SX(16), SY(-66));

    lv_obj_t * btn = lv_btn_create(p);
    lv_obj_set_size(btn, SX(160), SY(50));
    lv_obj_align(btn, LV_ALIGN_BOTTOM_LEFT, SX(16), SY(-8));
    lv_obj_set_style_bg_color(btn, lv_color_hex(0x3a6090), 0);
    lv_obj_add_event_cb(btn, on_rotate_apply, LV_EVENT_CLICKED, NULL);
    /* The switch is only stored by this button: keep it usable while the switch is off,
     * or rotating could never be switched off. */
    ui_page_gate_exempt(sw_rotate, btn);
    lv_obj_t * bl = lv_label_create(btn); lv_label_set_text(bl, tr("Toepassen", "Apply"));
    lv_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0); lv_obj_center(bl);

    marketplace_button(p);   /* bottom-right → opens the Marketplace screen */
}

/* Bluetooth-sensoren (ReToon, Toon 2): built per open. */
