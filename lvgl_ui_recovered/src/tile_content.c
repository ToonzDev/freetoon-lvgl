/* tile_content.c: what a tile shows, as a working copy, and the panel where it is chosen. See tile_content.h. */
#include "tile_content.h"
#include "tile_rot.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "blesens.h"
#include "display.h"
#include "domoticz.h"
#include "homeassistant.h"
#include "hue.h"
#include "i18n.h"
#include "pin_modal.h"
#include "screens.h"
#include "settings.h"
#include "theme.h"
#include "ui_style.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int tc_kind(int slot) { return slot >= 0 && slot < 4 ? slot : tile_slot_dim_index(slot) >= 0 ? TC_DIM : TC_TILE; }

/* ---- the content of one tile ------------------------------------------- */
static char * dup_or_null(const char * s) { return s ? strdup(s) : NULL; }

void tc_clear(tc_t * c) { free(c->rot); memset(c, 0, sizeof *c); }
void tc_move(tc_t * to, tc_t * from) {
    if (to == from) return;
    free(to->rot);
    *to = *from;
    memset(from, 0, sizeof *from);
}
void tc_copy(tc_t * to, const tc_t * from) {
    if (to == from) return;
    free(to->rot);
    *to = *from;
    to->rot = dup_or_null(from->rot);
}

void tc_load(tc_t * c, int slot) {
    tc_clear(c);
    if (slot < 0) return;
    const char * b = tile_slots_binding_raw(slot);
    snprintf(c->bind, sizeof c->bind, "%s", b ? b : "");
    tile_ext_raw(slot, c->ext, sizeof c->ext, &c->color);
    tile_ext_t x;
    if (c->ext[0] && tile_ext_get(slot, &x)) snprintf(c->name, sizeof c->name, "%s", x.name);
    const int * on = tile_ext_dim_only_on(slot);
    c->only_on = on && *on;
    c->rot = tile_rot_export(slot);
}

int tc_same(const tc_t * c, int slot) {
    char ext[TILE_EXT_RAW_MAX];
    int color;
    const char * b = tile_slots_binding_raw(slot);
    tile_ext_raw(slot, ext, sizeof ext, &color);
    const int * on = tile_ext_dim_only_on(slot);
    char * rot = tile_rot_export(slot);
    int same = !strcmp(b ? b : "", c->bind) && !strcmp(ext, c->ext) && color == c->color &&
               (!on || !*on == !c->only_on) && !strcmp(rot ? rot : "", c->rot ? c->rot : "");
    free(rot);
    return same;
}

int tc_equal(const tc_t * a, const tc_t * b) {
    return !strcmp(a->bind, b->bind) && !strcmp(a->ext, b->ext) && a->color == b->color && !a->only_on == !b->only_on &&
           !strcmp(a->rot ? a->rot : "", b->rot ? b->rot : "");
}

int tc_apply(const tc_t * c, int slot) {
    if (tc_same(c, slot)) return 0;
    tile_ext_raw_set(slot, c->ext, c->color);
    tile_slots_set(slot, c->bind);
    int * on = tile_ext_dim_only_on(slot);
    if (on) *on = c->only_on;
    tile_rot_import(slot, c->rot);
    return !strncmp(c->ext, "ha:", 3) ? TC_ASK_HA : !strncmp(c->ext, "dz:", 3) ? TC_ASK_DZ : 0;
}
void tc_ask(int which) {
    if (which & TC_ASK_HA) ha_tiles_refresh_async();
    if (which & TC_ASK_DZ) domoticz_tiles_refresh_async();
}

int tc_rotating(const tc_t * c) {
    int on = 0, n = 0;
    for (const char * p = c->rot; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
        if (!strncmp(p, "on=1", 4)) on = 1;
        if (p[0] == 'm' && p[1] >= '0' && p[1] <= '9') n++;
    }
    return on && n >= 2;
}

/* ---- what can be chosen ------------------------------------------------ */
/* The built-in contents: on which tiles they are offered. */
#define ON_OWN  1          /* Energie, Familie, Ventilatie, Water */
#define ON_TILE 2          /* an Integratie tile */
static const struct { const char * id, * nl, * en; int on, own; } BUILTIN[] = {
    { "local:energy",     "Energie",        "Energy",       ON_OWN | ON_TILE, 0 },   /* own: the tile whose own content this is */
    { "local:family",     "Familie",        "Family",       ON_OWN | ON_TILE, 1 },
    { "local:vent",       "Ventilatie",     "Ventilation",  ON_OWN | ON_TILE, 2 },
    { "local:water",      "Water",          "Water",        ON_OWN | ON_TILE, 3 },
    { "local:agenda",     "Agenda",         "Calendar",     ON_OWN | ON_TILE, -1 },
    { "local:waste",      "Afval",          "Waste",        ON_OWN | ON_TILE, -1 },
    { "local:hue",        "Philips Hue",    "Philips Hue",  ON_OWN, -1 },
    { "local:wifiqr",     "WiFi QR-code",   "WiFi QR code", ON_TILE, -1 },
    { "local:air",        "Luchtkwaliteit", "Air quality",  ON_OWN | ON_TILE, -1 },
    { "local:templogger", "Temperatuur",    "Temperature",  ON_OWN | ON_TILE, -1 },
    { "local:clock",      "Klok",           "Clock",        ON_OWN | ON_TILE, -1 },
    { "local:weathernow", "Weer nu",        "Weather now",  ON_OWN | ON_TILE, -1 },
    { "local:thermostat", "Thermostaat",    "Thermostat",   ON_OWN | ON_TILE, -1 },
};
#define N_BUILTIN ((int)(sizeof BUILTIN / sizeof BUILTIN[0]))

/* The list of one tile: entry 0 is "Geen" / "Ingebouwd" (id ""), then the built-in contents, the Marketplace apps by
 * their own name and the picked Bluetooth sensors, A-Z. UI thread only (static). */
typedef struct { char id[INTEG_ID_MAX + 8]; char label[INTEG_NAME_MAX + 8]; } entry_t;
#define ENTRIES_MAX (24 + MAX_INSTALLED_INTEGRATIONS + BLESENS_PICK_MAX)
static entry_t g_ent[ENTRIES_MAX];
static int g_n_ent;

static void ent_add(const char * id, const char * label) {
    if (g_n_ent >= ENTRIES_MAX) return;
    snprintf(g_ent[g_n_ent].id, sizeof g_ent[0].id, "%s", id);
    snprintf(g_ent[g_n_ent].label, sizeof g_ent[0].label, "%s", label);
    g_n_ent++;
}
static int ent_cmp(const void * a, const void * b) { return strcasecmp(((const entry_t *)a)->label, ((const entry_t *)b)->label); }

static void entries(int kind) {
    g_n_ent = 0;
    /* just "Ingebouwd": the title of the panel already names the tile, and a longer one ran into the arrow on a Toon 1 */
    ent_add("", kind < TC_TILE ? tr("Ingebouwd", "Built-in") : tr("Geen", "None"));
    for (int i = 0; i < N_BUILTIN && kind != TC_DIM; i++)
        if ((BUILTIN[i].on & (kind < TC_TILE ? ON_OWN : ON_TILE)) && BUILTIN[i].own != kind) ent_add(BUILTIN[i].id, tr(BUILTIN[i].nl, BUILTIN[i].en));
    for (int i = 0; i < tile_slots_integration_count(); i++) {
        const integration_meta_t * m = tile_slots_integration_at(i);
        if (m) ent_add(m->id, tile_slots_integration_name(m));
    }
    for (int k = 0; k < BLESENS_PICK_MAX && kind != TC_DIM; k++)
        if (blesens_tile_enabled(k)) {
            char l[BLESENS_NAME_MAX + 8];
            snprintf(l, sizeof l, "BLE: %s", blesens_tile_label(k));
            ent_add(blesens_tile_id(k), l);
        }
    if (g_n_ent > 2) qsort(g_ent + 1, (size_t)(g_n_ent - 1), sizeof g_ent[0], ent_cmp);
}
static int ent_index(const char * id) {                /* 0 = not in the list */
    for (int i = 1; i < g_n_ent; i++)
        if (!strcmp(g_ent[i].id, id) || (!strcmp(id, "local:sonos") && !strcmp(g_ent[i].id, "sonos"))) return i;
    return 0;
}

static int ext_kind(const tc_t * c) {
    if (strcmp(c->bind, "local:ext") || strlen(c->ext) < 4) return TEXT_NONE;
    return !strncmp(c->ext, "ha:", 3) ? TEXT_HA : !strncmp(c->ext, "dz:", 3) ? TEXT_DZ : !strncmp(c->ext, "hy:", 3) ? TEXT_HY : TEXT_NONE;
}

const char * tc_label(const tc_t * c) {
    if (!c->bind[0]) return "";
    if (ext_kind(c)) return c->name[0] ? c->name : c->ext[0] == 'h' && c->ext[1] == 'y' ? "Homey" : c->ext + 3;
    for (int i = 0; i < N_BUILTIN; i++) if (!strcmp(BUILTIN[i].id, c->bind)) return tr(BUILTIN[i].nl, BUILTIN[i].en);
    const integration_meta_t * m = tile_slots_integration_by_id(c->bind);
    if (m) return tile_slots_integration_name(m);
    for (int k = 0; k < tile_slots_local_count(); k++)
        if (!strcmp(tile_slots_local_id(k), c->bind)) return tile_slots_local_label(k);
    return c->bind;
}

/* ---- the room or zone of the Philips Hue tile (settings.hue_tile_group, "" = all lamps) ---- */
static char g_hue[sizeof settings.hue_tile_group];
void tc_hue_load(void)    { memcpy(g_hue, settings.hue_tile_group, sizeof g_hue); }
int  tc_hue_changed(void) { return strcmp(g_hue, settings.hue_tile_group) != 0; }
void tc_hue_apply(void)   { memcpy(settings.hue_tile_group, g_hue, sizeof g_hue); }

/* ---- the panel --------------------------------------------------------- */
#define PAD 12
static lv_obj_t * g_panel;                              /* NULL: no panel on the screen */
static tc_panel_t P;
static const int SECS[] = { 5, 10, 20, 30 };            /* the interval buttons */
#define N_SECS ((int)(sizeof SECS / sizeof SECS[0]))
static lv_obj_t * g_secs[N_SECS], * g_hint, * g_hue_dd, * g_list;
static int g_list_h;                                    /* Wisselen: the height of the list when nothing stands under it */
static int g_pw, g_ph;                                  /* the inner size */

static void build(void);
static void build_async(void * ud) { (void)ud; if (g_panel) build(); }
/* A control of the panel is never deleted from its own event: the panel is built again a moment later. */
static void rebuild(void) { lv_async_call(build_async, NULL); }
static void on_panel_del(lv_event_t * e) {
    if (lv_event_get_target(e) != g_panel) return;
    g_panel = g_hint = g_hue_dd = g_list = NULL;
    memset(&P, 0, sizeof P);
    tile_rot_clear(TILE_ROT_SCRATCH);
}
static void changed(void) { if (P.changed) P.changed(P.ud); }

/* The rotation is edited in a slot of its own that is never saved (tile_rot.h), then taken over as text. */
static void rot_take(void) {
    free(P.c->rot);
    P.c->rot = tile_rot_export(TILE_ROT_SCRATCH);
    changed();
}

static lv_obj_t * text(lv_obj_t * p, const char * s, const lv_font_t * f, uint32_t col, int wrap) {
    lv_obj_t * l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
    lv_label_set_long_mode(l, wrap ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
    lv_label_set_text(l, s);
    lv_obj_set_width(l, g_pw);
    if (!wrap) lv_obj_set_height(l, lv_font_get_line_height(f));
    return l;
}
static void btn_look(lv_obj_t * b, uint32_t bg, uint32_t fg) {
    lv_obj_set_style_bg_color(b, lv_color_hex(bg), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(b, 0), lv_color_hex(fg), 0);
}
static lv_obj_t * button(int x, int y, int w, int h, const char * s, const lv_font_t * f, lv_event_cb_t cb, int ud) {
    lv_obj_t * b = lv_btn_create(g_panel);
    lv_obj_set_pos(b, x, y);
    lv_obj_set_size(b, w, h);
    lv_obj_set_style_radius(b, 9, 0);
    lv_obj_set_style_shadow_width(b, 0, 0);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, (void *)(intptr_t)ud);
    lv_obj_t * l = lv_label_create(b);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_center(l);
    btn_look(b, THEME_BTN_BG, THEME_TEXT_HI);
    return b;
}
static void seg_look(lv_obj_t * b, int on) { btn_look(b, on ? THEME_ACCENT_BLUE : THEME_BTN_BG, on ? THEME_BG : THEME_TEXT_HI); }

static lv_obj_t * dropdown(int y, int h, const char * opts, int sel, lv_event_cb_t cb) {
    lv_obj_t * dd = lv_dropdown_create(g_panel);
    lv_obj_set_pos(dd, 0, y);
    lv_obj_set_size(dd, g_pw, h);
    const lv_font_t * f = SF(16);
    lv_obj_t * list = lv_dropdown_get_list(dd);
    lv_obj_t * o[2] = { dd, list };
    for (int i = 0; i < 2; i++) {
        lv_obj_set_style_text_font(o[i], f, 0);
        lv_obj_set_style_bg_color(o[i], lv_color_hex(THEME_BTN_BG), 0);
        lv_obj_set_style_text_color(o[i], lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_style_border_color(o[i], lv_color_hex(THEME_BORDER), 0);
    }
    lv_coord_t pad = (h - lv_font_get_line_height(f)) / 2 - lv_obj_get_style_border_width(dd, 0);
    lv_obj_set_style_pad_ver(dd, pad > 0 ? pad : 0, 0);
    lv_dropdown_set_options(dd, opts);
    lv_dropdown_set_selected(dd, (uint16_t)sel);
    lv_obj_add_event_cb(dd, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return dd;
}

/* ---- Philips Hue: which room ---- */
static char g_hue_id[HUE_MAX_GROUPS + 2][sizeof settings.hue_tile_group];   /* the dropdown's choices */
static void on_hue_room(lv_event_t * e) {
    unsigned k = lv_dropdown_get_selected(lv_event_get_target(e));
    if (k >= sizeof g_hue_id / sizeof g_hue_id[0]) return;
    memcpy(g_hue, g_hue_id[k], sizeof g_hue);
    changed();
}
/* "Hue: " + name + tail, the name cut with "..." when that is wider than max_w: a dropdown does not cut its text, a
 * long one ran under the arrow and its list off the screen (Toon 1). Whole UTF-8 characters. */
static void hue_opt(char * out, size_t sz, const char * name, const char * tail, lv_coord_t max_w) {
    int len = (int)strlen(name);
    snprintf(out, sz, "Hue: %s%s", name, tail);
    while (len > 1 && lv_txt_get_width(out, (uint32_t)strlen(out), SF(16), 0, LV_TEXT_FLAG_NONE) > max_w) {
        do len--; while (len > 1 && ((unsigned char)name[len] & 0xC0) == 0x80);
        snprintf(out, sz, "Hue: %.*s...%s", len, name, tail);
    }
}
static lv_obj_t * hue_dropdown(int y, int h) {
    static hue_state_t hs;                                /* locked copy, ~10 KB: not on the stack */
    static char opts[(HUE_MAX_GROUPS + 2) * (sizeof hs.groups[0].name + 20)];
    hue_snapshot(&hs);
    int n = 1, sel = 0;
    size_t o = (size_t)snprintf(opts, sizeof opts, "%s", tr("Hue: alle lampen", "Hue: all lights"));
    g_hue_id[0][0] = 0;
    for (int zone = 0; zone < 2; zone++)                  /* the rooms, then the zones */
        for (int i = 0; i < hs.group_count && i < HUE_MAX_GROUPS; i++) {
            const hue_group_t * gr = &hs.groups[i];
            if (!gr->is_zone != !zone) continue;
            int same = 0;                                 /* a room and a zone with the same name: say which is the zone */
            for (int k = 0; zone && k < hs.group_count && k < HUE_MAX_GROUPS; k++)
                same |= !hs.groups[k].is_zone && !strcmp(hs.groups[k].name, gr->name);
            if (!strcmp(gr->id, g_hue)) sel = n;
            snprintf(g_hue_id[n++], sizeof g_hue_id[0], "%s", gr->id);
            char t[sizeof gr->name + 19];
            hue_opt(t, sizeof t, gr->name, same ? " (zone)" : "", g_pw - 56);   /* less the padding and the arrow */
            o += (size_t)snprintf(opts + o, sizeof opts - o, "\n%s", t);
        }
    if (!sel && g_hue[0]) {                               /* chosen before, the bridge does not list it (now): keep it */
        sel = n;
        memcpy(g_hue_id[n], g_hue, sizeof g_hue);
        snprintf(opts + o, sizeof opts - o, "\n%s", tr("Hue: (niet gevonden)", "Hue: (not found)"));
    }
    return dropdown(y, h, opts, sel, on_hue_room);
}

/* ---- Vast ---- */
static void on_choice(lv_event_t * e) {
    lv_obj_t * dd = lv_event_get_target(e);
    lv_dropdown_set_text(dd, NULL);                       /* drop the "Home Assistant" / "Domoticz" / "Homey" caption */
    int i = lv_dropdown_get_selected(dd);
    entries(P.kind);
    snprintf(P.c->bind, sizeof P.c->bind, "%s", i > 0 && i < g_n_ent ? g_ent[i].id : "");
    changed();
    rebuild();
}
static void on_color(lv_event_t * e) {
    P.c->color = (int)(intptr_t)lv_event_get_user_data(e);
    changed();
    rebuild();
}
static void on_only_on(lv_event_t * e) {
    P.c->only_on = lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED) ? 1 : 0;
    changed();
}
static void set_device(int kind, const char * id, const char * name) {
    if (!g_panel || !P.c) return;                         /* the editor was closed under the list */
    snprintf(P.c->bind, sizeof P.c->bind, "%s", kind == TEXT_NONE ? "" : "local:ext");
    if (kind == TEXT_NONE) P.c->ext[0] = 0;
    else snprintf(P.c->ext, sizeof P.c->ext, "%s:%s", kind == TEXT_HA ? "ha" : kind == TEXT_DZ ? "dz" : "hy", id);
    snprintf(P.c->name, sizeof P.c->name, "%s", name ? name : "");
    P.c->color = TILE_EXT_COL_NONE;                       /* another device: its colour is chosen again */
    changed();
    rebuild();
}
static void on_unlink(lv_event_t * e) { (void)e; set_device(TEXT_NONE, NULL, NULL); }
static void on_device(lv_event_t * e) { screen_ext_picker_open((int)(intptr_t)lv_event_get_user_data(e), set_device); }
static void wifiqr_open(void * ctx) { (void)ctx; screen_settings_open_wifiqr_modal(); }
static void on_wifiqr(lv_event_t * e) { (void)e; pin_gate(wifiqr_open, NULL); }   /* it shows the network: PIN when set */

static int build_fixed(int y) {
    entries(P.kind);
    static char opts[ENTRIES_MAX * (sizeof g_ent[0].label + 1)];
    size_t o = 0;
    for (int i = 0; i < g_n_ent; i++) o += (size_t)snprintf(opts + o, sizeof opts - o, "%s%s", i ? "\n" : "", g_ent[i].label);
    int xk = ext_kind(P.c), bh = SY(38), step = SY(44);
    lv_obj_t * dd = dropdown(y, SY(48), opts, ent_index(P.c->bind), on_choice);
    if (xk) lv_dropdown_set_text(dd, xk == TEXT_HA ? "Home Assistant" : xk == TEXT_DZ ? "Domoticz" : "Homey");   /* (LVGL keeps the pointer) */
    y += SY(58);
    if (!strcmp(P.c->bind, "local:hue")) { hue_dropdown(y, SY(48)); y += SY(58); }
    if (P.kind < TC_TILE) return y;
    if (xk) {
        char b[140];
        if (xk == TEXT_DZ && !P.c->name[0]) snprintf(b, sizeof b, "%s %s", tr("apparaat", "device"), P.c->ext + 3);
        else snprintf(b, sizeof b, "%s", tc_label(P.c));
        lv_obj_set_y(text(g_panel, b, SF(14), UI_AMBER, 0), y);
        y += SY(24);
        static const char * const nl[3] = { "Geen kleur", "Aan = rood", "Aan = groen" };
        static const char * const en[3] = { "No colour", "On = red", "On = green" };
        int bw = (g_pw - 8) / 3;
        for (int k = 0; k < 3; k++) {                     /* colour by on / off */
            lv_obj_t * bt = button(k * (bw + 4), y, bw, bh, tr(nl[k], en[k]), SF(14), on_color, k);
            btn_look(bt, k == 1 ? UI_BAD_BG : k == 2 ? UI_OK_BG : THEME_BTN_BG, k ? 0xffffff : THEME_TEXT_HI);
            lv_obj_set_style_border_width(bt, k == P.c->color ? 3 : 0, 0);
            lv_obj_set_style_border_color(bt, lv_color_hex(THEME_TEXT_HI), 0);
        }
        y += step;
        if (P.kind == TC_DIM) {
            lv_obj_t * cb = lv_checkbox_create(g_panel);
            lv_checkbox_set_text(cb, tr("Alleen tonen als hij aan / open is", "Only show it while on / open"));
            lv_obj_set_style_text_font(cb, SF(14), 0);
            lv_obj_set_style_text_color(cb, lv_color_hex(THEME_TEXT_HI), 0);
            if (P.c->only_on) lv_obj_add_state(cb, LV_STATE_CHECKED);
            lv_obj_add_event_cb(cb, on_only_on, LV_EVENT_VALUE_CHANGED, NULL);
            lv_obj_set_pos(cb, 0, y);
            y += SY(34);
        }
        btn_look(button(0, y, g_pw, bh, tr("Ontkoppel", "Unlink"), SF(16), on_unlink, 0), UI_BAD_BG, 0xffffff);
        y += step;
    }
    if (!strcmp(P.c->bind, "local:wifiqr")) { button(0, y, g_pw, bh, tr("WiFi-netwerk...", "WiFi network..."), SF(16), on_wifiqr, 0); y += step; }
    /* a device of Home Assistant, Domoticz or Homey: the ones in use, two in a row */
    static const char * const src[3] = { "Home Assistant...", "Domoticz...", "Homey..." };
    int on[3] = { settings.enable_ha != 0, settings.enable_domoticz && settings.domoticz_host[0], settings.enable_homey && settings.homey_host[0] };
    int n = on[0] + on[1] + on[2], k = 0, w2 = (g_pw - 6) / 2;
    for (int i = 0; i < 3; i++) {
        if (!on[i]) continue;
        int whole = n == 1 || (n == 3 && k == 2);
        button(k % 2 && !whole ? w2 + 6 : 0, y + k / 2 * step, whole ? g_pw : w2, bh, src[i], SF(whole ? 16 : 14), on_device, i);
        k++;
    }
    return y + (n + 1) / 2 * step;
}

/* ---- Wisselen ---- */
static void on_mode(lv_event_t * e) {
    int on = (int)(intptr_t)lv_event_get_user_data(e);
    if (on == tile_rot_is_on_flag(TILE_ROT_SCRATCH)) return;
    if (on && tile_rot_count(TILE_ROT_SCRATCH) == 0) {    /* start from what the tile shows now, if that is in the list */
        entries(P.kind);
        if (P.c->bind[0]) { int i = ent_index(P.c->bind); if (i) tile_rot_set_member(TILE_ROT_SCRATCH, g_ent[i].id, 1); }
        else if (P.kind < TC_TILE) tile_rot_set_member(TILE_ROT_SCRATCH, "-", 1);
    }
    tile_rot_set_on(TILE_ROT_SCRATCH, on);
    rot_take();
    rebuild();
}
static void on_secs(lv_event_t * e) {                     /* only the four buttons change colour */
    int s = (int)(intptr_t)lv_event_get_user_data(e);
    tile_rot_set_secs(TILE_ROT_SCRATCH, s);
    for (int k = 0; k < N_SECS; k++) if (g_secs[k]) seg_look(g_secs[k], SECS[k] == s);
    rot_take();
}
static void show(lv_obj_t * o, int on) { if (o) { if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN); else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN); } }
/* The bottom line: "tick at least 2" until there are two, then the Hue tile's room when it is ticked. */
static void bottom_line(void) {
    int few = tile_rot_count(TILE_ROT_SCRATCH) < 2, hue = !few && g_hue_dd && tile_rot_has(TILE_ROT_SCRATCH, "local:hue");
    show(g_hint, few);
    show(g_hue_dd, hue);
    if (g_list) lv_obj_set_height(g_list, g_list_h - (few ? lv_font_get_line_height(SF(14)) + 4 : hue ? SY(38) + 6 : 0));
}
static void on_member(lv_event_t * e) {                   /* the box has changed itself already; only the bottom line follows */
    lv_obj_t * cb = lv_event_get_target(e);
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    entries(P.kind);
    if (i >= g_n_ent) return;
    if (!tile_rot_set_member(TILE_ROT_SCRATCH, g_ent[i].id[0] ? g_ent[i].id : "-", lv_obj_has_state(cb, LV_STATE_CHECKED)))
        lv_obj_clear_state(cb, LV_STATE_CHECKED);         /* the list is full */
    bottom_line();
    rot_take();
}

static void build_rotating(int y, int bottom) {
    /* "Elke" and 5 / 10 / 20 / 30 s (another interval, from an old config, lights no button and stays until one is tapped) */
    lv_obj_t * lab = text(g_panel, tr("Elke", "Every"), SF(16), THEME_TEXT_HI, 0);
    lv_obj_set_width(lab, LV_SIZE_CONTENT);
    lv_obj_set_y(lab, y + SY(9));
    lv_obj_update_layout(lab);
    int bx = lv_obj_get_width(lab) + SX(10), bw = (g_pw - bx - (N_SECS - 1) * 4) / N_SECS, cur = tile_rot_secs(TILE_ROT_SCRATCH);
    for (int k = 0; k < N_SECS; k++) {
        char t[8];
        snprintf(t, sizeof t, "%d s", SECS[k]);
        g_secs[k] = button(bx + k * (bw + 4), y, bw, SY(40), t, SF(16), on_secs, SECS[k]);
        seg_look(g_secs[k], cur == SECS[k]);
    }
    y += SY(50);
    /* the list, A-Z: two columns when one does not hold it, so it only scrolls with many apps */
    const int pitch = SY(32), h = g_list_h = bottom - y;
    lv_obj_t * sc = g_list = lv_obj_create(g_panel);
    lv_obj_remove_style_all(sc);
    lv_obj_set_pos(sc, 0, y);
    lv_obj_set_size(sc, g_pw + PAD - 2, h);
    lv_obj_set_scroll_dir(sc, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(sc, LV_SCROLLBAR_MODE_AUTO);
    entries(P.kind);
    int first = P.kind < TC_TILE ? 0 : 1, cnt = g_n_ent - first, two = cnt > (h - SY(26)) / pitch, rows = two ? (cnt + 1) / 2 : cnt;
    for (int i = first; i < g_n_ent; i++) {
        int j = i - first;
        lv_obj_t * cb = lv_checkbox_create(sc);
        lv_checkbox_set_text(cb, g_ent[i].label);
        lv_obj_set_style_text_font(cb, SF(two ? 14 : 16), 0);
        lv_obj_set_style_text_color(cb, lv_color_hex(THEME_TEXT_HI), 0);
        lv_obj_set_pos(cb, (j / rows) * (g_pw / 2), (j % rows) * pitch);
        if (tile_rot_has(TILE_ROT_SCRATCH, g_ent[i].id[0] ? g_ent[i].id : "-")) lv_obj_add_state(cb, LV_STATE_CHECKED);
        lv_obj_add_event_cb(cb, on_member, LV_EVENT_VALUE_CHANGED, (void *)(intptr_t)i);
    }
    g_hint = text(g_panel, tr("Vink minstens 2 aan om te wisselen.", "Tick at least 2 to rotate."), SF(14), UI_AMBER, 0);
    lv_obj_set_y(g_hint, bottom - lv_font_get_line_height(SF(14)));
    if (P.kind < TC_TILE) g_hue_dd = hue_dropdown(bottom - SY(38), SY(38));
    bottom_line();
}

static void on_other(lv_event_t * e) { (void)e; if (P.other) P.other(P.ud); }

static void build(void) {
    lv_obj_clean(g_panel);
    g_hint = g_hue_dd = g_list = NULL;
    memset(g_secs, 0, sizeof g_secs);
    g_pw = lv_obj_get_style_width(g_panel, 0) - 2 * PAD;
    g_ph = lv_obj_get_style_height(g_panel, 0) - 2 * PAD;
    if (!P.title) { text(g_panel, P.note ? P.note : "", SF(16), THEME_TEXT_DIM, 1); return; }
    text(g_panel, P.c && tc_label(P.c)[0] ? tc_label(P.c) : P.title, UI_FONT_TITLE, THEME_TEXT_HI, 0);
    int y = SY(36), bottom = g_ph;
    if (P.other) {
        bottom -= SY(40);
        button(0, bottom, g_pw, SY(40), tr("Andere tegel...", "Another tile..."), SF(16), on_other, 0);
        bottom -= SY(8);
    }
    if (P.note) {
        lv_obj_t * n = text(g_panel, P.note, SF(14), THEME_TEXT_DIM, 1);
        lv_obj_set_y(n, y);
        lv_obj_update_layout(n);
        y += lv_obj_get_height(n) + SY(8);
    }
    if (!P.c) return;
    int rot = 0;
    if (P.kind != TC_DIM) {                               /* Vast | Wisselen; the blocks of the dim screen do not rotate */
        rot = tile_rot_is_on_flag(TILE_ROT_SCRATCH);
        int bw = g_pw / 2 - 2;
        for (int k = 0; k < 2; k++) seg_look(button(k * (bw + 4), y, bw, SY(40), k ? tr("Wisselen", "Rotate") : tr("Vast", "Fixed"), SF(16), on_mode, k), k == rot);
        y += SY(50);
    }
    if (rot) { build_rotating(y, bottom); return; }
    y = build_fixed(y);
    if (P.kind != TC_DIM && y + 2 * lv_font_get_line_height(SF(14)) <= bottom)
        lv_obj_set_y(text(g_panel, tr("Kies Wisselen om meer dingen om de beurt te tonen.", "Choose Rotate to show several things in turn."), SF(14), THEME_TEXT_DIM, 1), y);
}

void tc_panel_show(lv_obj_t * panel, const tc_panel_t * cfg) {
    if (!panel) return;
    if (panel != g_panel) {
        lv_obj_set_style_pad_all(panel, PAD, 0);
        lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(panel, on_panel_del, LV_EVENT_DELETE, NULL);
    }
    g_panel = panel;
    P = *cfg;
    tile_rot_import(TILE_ROT_SCRATCH, P.c ? P.c->rot : NULL);
    build();
}
