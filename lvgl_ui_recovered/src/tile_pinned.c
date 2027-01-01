/* tile_pinned.c - see tile_pinned.h. The rows are the pinned strips of the old fixed home
 * layout (removed with it), moved into a tile so they can be placed on any layout. */
#include "tile_pinned.h"
#include "screens.h"
#include "homeassistant.h"
#include "settings.h"
#include "display.h"
#include "theme.h"
#include "ui_lazy.h"
#include "i18n.h"
#include <stdio.h>
#include <string.h>
#include <stdint.h>

#define PN_MAX 6

/* A row is bound to its device by entity_id, not by position in ha_devices[]:
 * ha_device_remove() shifts that array and the home screen is not rebuilt, so an
 * index would make the row show (and toggle!) another entity after a device above
 * it was removed. Event user data is the row number; the device is looked up on
 * every use. */
typedef struct {
    char       entity[64];  /* ha_devices[].entity_id this row controls */
    char       name[48];    /* shown if the device has been removed */
    lv_obj_t * lbl;         /* "<name>  <state>" */
    lv_obj_t * slider;      /* cover position / light brightness, or NULL */
    lv_obj_t * btn;         /* light/switch toggle or script/scene run, or NULL */
    lv_obj_t * btn_lbl;
} pin_row_t;

static pin_row_t rows[PN_MAX];
static int       row_count = 0;
static lv_obj_t * lbl_empty = NULL;

int pn_pinned_count(void) {
    int n = 0;
    for (int i = 0; i < ha_device_count; i++) if (ha_devices[i].pin_home) n++;
    return n;
}

/* HA cover state ("open", "closed", "opening", "closing") in the UI language;
 * anything else is shown as HA sent it. */
static const char * cover_state_text(const char * s) {
    if (!strcmp(s, "closed"))  return tr("dicht", "closed");
    if (!strcmp(s, "opening")) return tr("gaat open", "opening");
    if (!strcmp(s, "closing")) return tr("gaat dicht", "closing");
    return s;
}

/* Current ha_devices[] index of row r, or -1 if gone. */
static int row_dev(int r) {
    if (r < 0 || r >= row_count || !rows[r].entity[0]) return -1;
    for (int i = 0; i < ha_device_count; i++)
        if (strcmp(ha_devices[i].entity_id, rows[r].entity) == 0) return i;
    return -1;
}
static int ev_dev(lv_event_t * e) {
    lv_event_stop_bubbling(e);   /* a button is not a tap on the tile */
    return row_dev((int)(intptr_t)lv_event_get_user_data(e));
}
static void on_open (lv_event_t * e) { int i = ev_dev(e); if (i >= 0) ha_device_cover_async(ha_devices[i].entity_id, "open");  }
static void on_stop (lv_event_t * e) { int i = ev_dev(e); if (i >= 0) ha_device_cover_async(ha_devices[i].entity_id, "stop");  }
static void on_close(lv_event_t * e) { int i = ev_dev(e); if (i >= 0) ha_device_cover_async(ha_devices[i].entity_id, "close"); }
static void on_toggle(lv_event_t * e) { int i = ev_dev(e); if (i >= 0) ha_device_toggle_async(ha_devices[i].type, ha_devices[i].entity_id); }
static void on_run(lv_event_t * e)    { int i = ev_dev(e); if (i >= 0) ha_device_run_async(ha_devices[i].type, ha_devices[i].entity_id); }
static void on_pos(lv_event_t * e) {
    int i = ev_dev(e);
    if (i < 0) return;
    int v = lv_slider_get_value(lv_event_get_target(e));
    if (ha_devices[i].type == HADEV_LIGHT) ha_light_set_brightness_async(ha_devices[i].entity_id, v);
    else                                   ha_cover_set_position_async(ha_devices[i].entity_id, v);
}

void pn_tile_tap(lv_event_t * e) {
    (void)e;
    ui_push_owned(screen_devices_create());   /* hub (#53): pin devices with "Home" */
}

static lv_obj_t * make_btn(lv_obj_t * parent, const char * txt, uint32_t col, lv_event_cb_t cb,
                           void * ud, lv_coord_t w, lv_coord_t h, lv_obj_t ** lbl_out) {
    lv_obj_t * b = lv_btn_create(parent);
    lv_obj_set_size(b, w, h);
    ui_obj_set_style_bg_color(b, lv_color_hex(col), 0);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    lv_obj_t * l = lv_label_create(b);
    ui_obj_set_style_text_color(l, lv_color_hex(0xffffff), 0);
    ui_obj_set_style_text_font(l, SF(14), 0);
    ui_label_set_text(l, txt);
    lv_obj_center(l);
    if (lbl_out) *lbl_out = l;
    return b;
}

/* One row for ha_devices[dev] in box (x, y, w, h) of the tile. wide: name + bar left and the
 * buttons right on one line (the old strip); else the name + bar on top, the buttons below. */
static void build_row(lv_obj_t * tile, int dev, lv_coord_t y, lv_coord_t w, lv_coord_t h, int wide) {
    ha_device_t * D = &ha_devices[dev];
    pin_row_t * P = &rows[row_count];
    memset(P, 0, sizeof *P);
    snprintf(P->entity, sizeof P->entity, "%s", D->entity_id);
    snprintf(P->name, sizeof P->name, "%s", D->name);
    void * ud = (void *)(intptr_t)row_count;

    lv_obj_t * t = lv_obj_create(tile);
    lv_obj_remove_style_all(t);
    lv_obj_set_size(t, w, h);
    lv_obj_set_pos(t, 0, y);
    ui_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);   /* a tap beside the buttons = the tile */

    lv_coord_t bh = (DISP_VER < 600) ? 30 : SY(32);   /* Toon 1: SY(32) would be ~25 px, too small to tap */
    lv_coord_t bw = wide ? SX(70) : (w - 2 * SX(6)) / 3;

    P->lbl = lv_label_create(t);
    ui_obj_set_style_text_color(P->lbl, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(P->lbl, SF(14), 0);
    lv_label_set_long_mode(P->lbl, LV_LABEL_LONG_DOT);
    ui_label_set_text(P->lbl, D->name);
    ui_obj_align(P->lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    int cover = (D->type == HADEV_COVER);
    int nbtn  = cover ? 3 : 1;
    int run   = (D->type == HADEV_SCRIPT || D->type == HADEV_SCENE);
    if (!cover && !wide) bw = run ? SX(110) : SX(80);
    lv_coord_t btns_w = wide ? nbtn * bw + (nbtn - 1) * SX(4) : w;
    lv_obj_set_width(P->lbl, wide ? w - btns_w - SX(12) : w);

    if (cover || D->type == HADEV_LIGHT) {
        P->slider = lv_slider_create(t);
        lv_obj_set_size(P->slider, wide ? w - btns_w - SX(16) : (cover ? w : w - bw - SX(12)), 6);
        ui_obj_align(P->slider, LV_ALIGN_TOP_LEFT, 0, SY(22));
        lv_slider_set_range(P->slider, 0, 100);
        lv_slider_set_value(P->slider, cover && D->position > 0 ? D->position : 0, LV_ANIM_OFF);
        ui_obj_set_style_bg_color(P->slider, lv_color_hex(0x223344), LV_PART_MAIN);
        ui_obj_set_style_bg_color(P->slider, lv_color_hex(THEME_ACCENT_BLUE), LV_PART_INDICATOR);
        lv_obj_remove_style(P->slider, NULL, LV_PART_KNOB);
        lv_obj_add_event_cb(P->slider, on_pos, LV_EVENT_RELEASED, ud);
    }

    if (cover) {
        struct { const char * txt; uint32_t col; lv_event_cb_t cb; } cb[] = {
            { tr("Open", "Open"),   0x2e6e3a, on_open  },
            { tr("Stop", "Stop"),   0x6a5424, on_stop  },
            { tr("Dicht", "Close"), 0x6e3a3a, on_close },
        };
        for (int i = 0; i < 3; i++) {
            lv_obj_t * b = make_btn(t, cb[i].txt, cb[i].col, cb[i].cb, ud, bw, bh, NULL);
            if (wide) ui_obj_align(b, LV_ALIGN_RIGHT_MID, -(2 - i) * (bw + SX(4)), 0);
            else      ui_obj_align(b, LV_ALIGN_BOTTOM_LEFT, i * (bw + SX(6)), 0);
        }
    } else {
        const char * txt = run ? (D->type == HADEV_SCENE ? tr("Activeer", "Activate") : tr("Start", "Run"))
                               : tr("Uit", "Off");
        P->btn = make_btn(t, txt, run ? 0x2e5e8a : 0x3a4658, run ? on_run : on_toggle, ud, bw, bh, &P->btn_lbl);
        ui_obj_align(P->btn, wide ? LV_ALIGN_RIGHT_MID : LV_ALIGN_BOTTOM_RIGHT, 0, 0);
    }
    row_count++;
}

void pn_tile_build(lv_obj_t * tile, lv_obj_t * title, int keep_bottom) {
    row_count = 0;
    lbl_empty = NULL;
    lv_obj_update_layout(tile);
    lv_coord_t w  = lv_obj_get_content_width(tile);
    lv_coord_t ch = lv_obj_get_content_height(tile);
    lv_coord_t y  = 0;
    if (title) {                                 /* rows start under the title (screen coordinates:
                                                  * the title is placed outside the content area's origin) */
        lv_area_t ca;
        lv_obj_get_content_coords(tile, &ca);
        y = title->coords.y2 - ca.y1 + SY(10);
        if (y < 0) y = 0;
    }
    int wide = w >= SX(440);
    if (wide && keep_bottom > 0) {               /* the buttons are at the right end of the first row */
        lv_area_t ca;
        lv_obj_get_content_coords(tile, &ca);
        if (y < keep_bottom - ca.y1) y = keep_bottom - ca.y1;
    }
    lv_coord_t bh = (DISP_VER < 600) ? 30 : SY(32);
    lv_coord_t rh = wide ? bh + SY(6) : SY(22) + 6 + SY(8) + bh;   /* label + bar + buttons */
    lv_coord_t gap = SY(10);
    for (int i = 0; i < ha_device_count && row_count < PN_MAX; i++) {
        if (!ha_devices[i].pin_home) continue;
        if (y + rh > ch) break;                  /* no room for another row */
        build_row(tile, i, y, w, rh, wide);
        y += rh + gap;
    }
    if (row_count == 0) {
        lbl_empty = lv_label_create(tile);
        ui_obj_set_style_text_color(lbl_empty, lv_color_hex(THEME_TEXT_DIM), 0);
        ui_obj_set_style_text_font(lbl_empty, SF(14), 0);
        lv_label_set_long_mode(lbl_empty, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(lbl_empty, w);
        ui_label_set_text(lbl_empty, tr("Nog geen favorieten. Tik hier en zet bij een apparaat \"Home\" aan.",
                                        "No favourites yet. Tap here and switch \"Home\" on for a device."));
        ui_obj_align(lbl_empty, LV_ALIGN_TOP_LEFT, 0, y);                 /* under the title (y: where the rows would start) */
    }
}

void pn_tile_update(void) {
    for (int r = 0; r < row_count; r++) {
        pin_row_t * P = &rows[r];
        if (!P->lbl) continue;
        int di = row_dev(r);
        if (di < 0) {                               /* device removed meanwhile */
            ui_label_set_text_fmt(P->lbl, tr("%s  (verwijderd)", "%s  (removed)"), P->name);
            continue;
        }
        ha_device_t * D = &ha_devices[di];
        if (!ha_state.connected) {
            ui_label_set_text_fmt(P->lbl, tr("%s  (HA offline)", "%s  (HA offline)"), D->name);
            continue;
        }
        if (D->type == HADEV_COVER) {
            char st[sizeof D->state];
            ha_device_get_state(di, st, sizeof st);   /* written by the HA thread */
            const char * s = st[0] ? cover_state_text(st) : "?";
            char pretty[24];
            snprintf(pretty, sizeof pretty, "%c%s",
                     (s[0] >= 'a' && s[0] <= 'z') ? s[0] - 'a' + 'A' : s[0], s + 1);
            ui_label_set_text_fmt(P->lbl, "%s  %s %d%%", D->name, pretty,
                                  D->position >= 0 ? D->position : 0);
            if (P->slider && D->position >= 0)
                lv_slider_set_value(P->slider, D->position, LV_ANIM_ON);
        } else if (D->type == HADEV_LIGHT || D->type == HADEV_SWITCH) {
            const char * st = !D->available ? tr("offline", "offline")
                                            : (D->on ? tr("aan", "on") : tr("uit", "off"));
            /* HA brightness is 0..255; label and slider show % */
            if (D->type == HADEV_LIGHT && D->available && D->on && D->brightness > 0)
                ui_label_set_text_fmt(P->lbl, tr("%s  aan %d%%", "%s  on %d%%"), D->name, D->brightness * 100 / 255);
            else
                ui_label_set_text_fmt(P->lbl, "%s  %s", D->name, st);
            if (P->btn_lbl) {
                ui_label_set_text(P->btn_lbl, D->on ? tr("Aan", "On") : tr("Uit", "Off"));
                ui_obj_set_style_text_color(P->btn_lbl, lv_color_hex(settings.home_light_mode && !D->on ? 0x1e2838 : 0xffffff), 0);
            }
            if (P->btn) ui_obj_set_style_bg_color(P->btn,
                            lv_color_hex(D->on ? THEME_ACCENT_BLUE   /* "on", same as Lights/Hue */
                                               : (settings.home_light_mode ? 0xd0d8e2 : 0x3a4658)), 0);
            if (P->slider && D->type == HADEV_LIGHT) {
                if (D->on && D->brightness > 0)
                    lv_slider_set_value(P->slider, D->brightness * 100 / 255, LV_ANIM_OFF);
                else if (!D->on)
                    lv_slider_set_value(P->slider, 0, LV_ANIM_OFF);
            }
        }
        /* script/scene: static label + run button, nothing to refresh */
    }
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c); leaves the home tile's rows alone. */
void pn_tile_preview(lv_obj_t * t, lv_obj_t * title) {
    pin_row_t s_rows[PN_MAX];
    memcpy(s_rows, rows, sizeof s_rows);
    int s_count = row_count;
    lv_obj_t * s_empty = lbl_empty;
    pn_tile_build(t, title, 0);
    pn_tile_update();
    memcpy(rows, s_rows, sizeof rows);
    row_count = s_count; lbl_empty = s_empty;
}

void pn_tile_forget(void) {
    for (int r = 0; r < PN_MAX; r++) rows[r].lbl = rows[r].slider = rows[r].btn = rows[r].btn_lbl = NULL;
    row_count = 0;
    lbl_empty = NULL;
}
