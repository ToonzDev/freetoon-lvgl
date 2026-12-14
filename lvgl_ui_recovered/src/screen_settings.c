/*
 * Settings screen — a category landing page. Five tiles (Display, Weather,
 * Waste, Heating, About); tapping a tile opens a distinct modal with just
 * that category's controls.
 *
 * Modal infrastructure:
 *   modal_open(title, h)  builds a dimmed backdrop + centred panel and
 *                         returns the panel for the caller to fill.
 *   modal_close()         tears it down (async-deleted) and persists.
 * Only one category modal is open at a time, so the per-control widget
 * pointers below are simply reassigned each time a modal is built.
 *
 * The Heating modal's OpenTherm/On-Off switch does NOT write immediately —
 * it raises a confirm dialog first, because SetBoilerType reconfigures the
 * live boiler (see boxtalk.c).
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
#include "settings_internal.h"   /* helpers shared with settings_*.c (#104) */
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

lv_obj_t * scr_root = NULL;
lv_obj_t * scr_tiles_cont = NULL;
int        scr_light_mode = -1;

/* ---- modal state ---- */
lv_obj_t *   cur_modal     = NULL;   /* backdrop of the topmost open modal */
static lv_obj_t *   parent_modal  = NULL;   /* backdrop underneath cur_modal when nested */
lv_obj_t *   confirm_box   = NULL;   /* boiler-type confirm dialog (child of cur_modal) */
lv_timer_t * modal_timer   = NULL;   /* live refresh for Heating/About modals */
void       (*modal_tick_fn)(void) = NULL;

/* ---- per-control widget pointers (valid only while a modal is open) ---- */

/* ============================ value callbacks ============================ */


#ifndef TOON1
#endif





/* ============================ small builders ============================ */

/* One settings row inside a modal panel: title at left, optional value
   label at right, control area below. Returns the row container. */
lv_obj_t * panel_row(lv_obj_t * parent, int y, const char * title,
                            lv_obj_t ** out_val_lbl) {
    lv_obj_t * row = lv_obj_create(parent);
    lv_obj_set_size(row, SX(800), SY(74));
    int row_y = SY(y);
    int min_y = SY(64) + (DISP_VER < 600 ? 12 : 6);
    if (row_y < min_y) row_y = min_y;
    lv_obj_align(row, LV_ALIGN_TOP_LEFT, SX(4), row_y);
    lv_obj_set_style_bg_color(row, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_set_style_radius(row, 12, 0);
    lv_obj_set_style_pad_all(row, 12, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);   /* swallow taps, don't close modal */

    lv_obj_t * lbl = lv_label_create(row);
    lv_obj_set_style_text_color(lbl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(lbl, SF(22), 0);
    lv_label_set_text(lbl, title);
    lv_obj_align(lbl, LV_ALIGN_TOP_LEFT, 0, 0);

    if (out_val_lbl) {
        *out_val_lbl = lv_label_create(row);
        lv_obj_set_style_text_color(*out_val_lbl, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_obj_set_style_text_font(*out_val_lbl, SF(22), 0);
        lv_obj_align(*out_val_lbl, LV_ALIGN_TOP_RIGHT, 0, 0);
    }
    return row;
}

/* A slider that fills the bottom of a row built by panel_row(). */
lv_obj_t * row_slider(lv_obj_t * row, int lo, int hi, int val,
                             lv_event_cb_t cb) {
    lv_obj_t * s = lv_slider_create(row);
    lv_obj_set_size(s, SX(760), SY(14));
    lv_obj_align(s, LV_ALIGN_BOTTOM_MID, 0, SY(-2));
    lv_slider_set_range(s, lo, hi);
    lv_slider_set_value(s, val, LV_ANIM_OFF);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return s;
}

/* A switch pinned to the right of a panel_row(). */
lv_obj_t * row_switch(lv_obj_t * row, int checked, lv_event_cb_t cb) {
    lv_obj_t * sw = lv_switch_create(row);
    lv_obj_set_size(sw, SX(64), SY(30));
    lv_obj_align(sw, LV_ALIGN_RIGHT_MID, SX(-4), 0);
    if (checked) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, cb, LV_EVENT_VALUE_CHANGED, NULL);
    /* If row has a value label (child 1), align it cleanly to the left of the switch */
    if (lv_obj_get_child_cnt(row) >= 3) {
        lv_obj_t * val_lbl = lv_obj_get_child(row, 1);
        lv_obj_align(val_lbl, LV_ALIGN_RIGHT_MID, SX(-80), 0);
    }
    return sw;
}

/* ===================== on-screen keyboard for modals =====================
 * The Toon registers only a touch indev, so no hardware/VNC keyboard ever
 * reaches LVGL. Every textarea in these modals therefore needs a tappable
 * keyboard. We keep one floating keyboard on the top layer that pops up when
 * a textarea is tapped and hides on OK/close/defocus. modal_open() schedules
 * settings_attach_kb_async() so it runs once the modal's textareas exist. */
static lv_obj_t * g_kb = NULL;

/* Numeric keypad with ':' and '.' (host:port / IP entry) — mirrors LVGL's
   default number map but swaps the unused '+/-' for ':'. */
static const char * const kb_num_map[] = {
    "1", "2", "3", LV_SYMBOL_KEYBOARD, "\n",
    "4", "5", "6", LV_SYMBOL_OK, "\n",
    "7", "8", "9", LV_SYMBOL_BACKSPACE, "\n",
    ":", "0", ".", LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, ""
};
static const lv_btnmatrix_ctrl_t kb_num_ctrl[] = {
    1, 1, 1, LV_KEYBOARD_CTRL_BTN_FLAGS | 2,
    1, 1, 1, LV_KEYBOARD_CTRL_BTN_FLAGS | 2,
    1, 1, 1, 2,
    1, 1, 1, 1, 1
};

static lv_obj_t * s_last_scroll_parent = NULL;

void kb_hide(void) {
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (s_last_scroll_parent && lv_obj_is_valid(s_last_scroll_parent)) {
        lv_obj_set_style_pad_bottom(s_last_scroll_parent, SUNI(40), 0);
        s_last_scroll_parent = NULL;
    }
}

static void kb_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY || c == LV_EVENT_CANCEL) kb_hide();
}
/* Tag a textarea as numeric/IP so its keyboard opens on the number pad (digits
 * + '.' on one screen — no bouncing to the letters screen for the dots). The
 * keyboard-icon key still switches to letters for the odd hostname. */
#define KB_NUMERIC ((void *)(intptr_t)0x4e554d)   /* 'NUM' */
void ta_make_numeric(lv_obj_t * ta) { if (ta) lv_obj_set_user_data(ta, KB_NUMERIC); }

static void ta_kb_event(lv_event_t * e) {
    lv_event_code_t c = lv_event_get_code(e);
    lv_obj_t * ta = lv_event_get_target(e);
    if (c == LV_EVENT_FOCUSED || c == LV_EVENT_CLICKED) {
        if (!g_kb) {
            g_kb = lv_keyboard_create(lv_layer_top());
            lv_obj_set_size(g_kb, LV_HOR_RES, SY(240));
            lv_obj_align(g_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
            lv_obj_add_event_cb(g_kb, kb_event, LV_EVENT_ALL, NULL);
            lv_keyboard_set_map(g_kb, LV_KEYBOARD_MODE_NUMBER, (const char **)kb_num_map, kb_num_ctrl);
        }
        lv_keyboard_set_textarea(g_kb, ta);
        lv_keyboard_set_mode(g_kb, lv_obj_get_user_data(ta) == KB_NUMERIC
                             ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_obj_clear_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_kb);

        /* Scroll the textarea up so it is never obscured by the keyboard */
        lv_obj_t * p = lv_obj_get_parent(ta);
        while (p && !lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            p = lv_obj_get_parent(p);
        }
        if (p) {
            s_last_scroll_parent = p;
            lv_obj_set_style_pad_bottom(p, SY(260), 0);
            lv_obj_update_layout(p);
            lv_area_t ta_area;
            lv_obj_get_coords(ta, &ta_area);
            lv_coord_t kb_top = DISP_VER - SY(240);
            if (ta_area.y2 >= kb_top - SY(10)) {
                lv_coord_t shift = ta_area.y2 - (kb_top - SY(25));
                lv_obj_scroll_by_bounded(p, 0, -shift, LV_ANIM_ON);
            }
        }
    } else if (c == LV_EVENT_DEFOCUSED) {
        kb_hide();
    } else if (c == LV_EVENT_DELETE) {
        /* Textarea (and its modal) going away — drop the dangling binding. */
        if (g_kb && lv_keyboard_get_textarea(g_kb) == ta) {
            lv_keyboard_set_textarea(g_kb, NULL);
            kb_hide();
        }
    }
}
static void settings_attach_kb_tree(lv_obj_t * obj) {
    uint32_t n = lv_obj_get_child_cnt(obj);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * ch = lv_obj_get_child(obj, i);
        if (lv_obj_check_type(ch, &lv_textarea_class))
            lv_obj_add_event_cb(ch, ta_kb_event, LV_EVENT_ALL, NULL);
        settings_attach_kb_tree(ch);
    }
}
static void settings_attach_kb_async(void * panel) { settings_attach_kb_tree((lv_obj_t *)panel); }

/* ============================ modal infra ============================ */

void modal_timer_cb(lv_timer_t * t) { (void)t; if (modal_tick_fn) modal_tick_fn(); }

void modal_close(lv_event_t * e) {
    (void)e;
    kb_hide();
    if (confirm_box) { lv_obj_del_async(confirm_box); confirm_box = NULL; }
    if (modal_timer) { lv_timer_del(modal_timer); modal_timer = NULL; }
    modal_tick_fn = NULL;
    if (cur_modal) {
        lv_obj_t * m = cur_modal;
        cur_modal = parent_modal;     /* restore the modal underneath, if any */
        parent_modal = NULL;
        lv_obj_del_async(m);          /* async: we're inside a descendant's event */
    }
    if (e) lv_event_stop_bubbling(e); /* prevent the click from bubbling to the
                                         backdrop and firing modal_close twice */
    settings_save();                  /* persist whatever the modal changed */
}

static void clean_finish(void);

void screen_settings_close_modals(void) {
    clean_finish();
    while (cur_modal) {
        modal_close(NULL);
    }
}

/* Build a dimmed full-screen backdrop + centred panel. Returns the panel;
   caller positions its content below y≈64 (title + close button live there). */
int g_modal_wide = 0;   /* next modal_open: near screen width (set just before the call) */
lv_obj_t * modal_open(const char * title, int panel_h) {
    /* Parent on the TOP LAYER, not lv_scr_act(): the Settings grid scrolls, and
     * a backdrop parented to the scrolled screen sits at content-(0,0) — i.e.
     * above the viewport once you've scrolled down to a low tile (e.g. Agenda),
     * so the centered panel's top runs off-screen ("scroll the whole screen up
     * to see it"). The top layer is a fixed full-screen overlay that's never
     * scrolled, so the panel always centers on the real screen — and it still
     * works when a modal is opened from the home screen too. */
    if (cur_modal) parent_modal = cur_modal;  /* nesting: save the modal underneath */
    cur_modal = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(cur_modal);
    lv_obj_set_size(cur_modal, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(cur_modal, 0, 0);
    lv_obj_set_style_bg_color(cur_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(cur_modal, LV_OPA_70, 0);
    lv_obj_clear_flag(cur_modal, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cur_modal, LV_OBJ_FLAG_CLICKABLE);          /* tap-outside target */
    lv_obj_add_event_cb(cur_modal, modal_close, LV_EVENT_CLICKED, NULL);

    /* Full screen (2026-12-11, user's choice; was a 860-wide window over a dimmed backdrop):
     * the page covers the screen, the X closes it (no tap-outside any more). The content
     * column keeps its old width (860 design px, or near the screen width with
     * g_modal_wide), centred, so every caller's x / y offsets still fit; only the height
     * grows to the whole screen, so lists get more room to scroll. panel_h is ignored. */
    (void)panel_h;
    int mw = g_modal_wide ? DISP_HOR - SX(24) : SX(860);
    g_modal_wide = 0;
    if (mw > DISP_HOR) mw = DISP_HOR;
    int side = (DISP_HOR - mw) / 2;                             /* empty strip left and right */
    lv_obj_t * panel = lv_obj_create(cur_modal);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(panel, DISP_HOR, DISP_VER);
    lv_obj_set_pos(panel, 0, 0);
    lv_obj_set_style_bg_color(panel, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(panel, 0, 0);
    lv_obj_set_style_radius(panel, 0, 0);
    lv_obj_set_style_pad_all(panel, 0, 0);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);              /* stop taps reaching backdrop */

    /* Scrollable body hosting caller controls: the whole screen, so a swipe anywhere
     * scrolls (also in the side strips, without catching a slider). Content starts at
     * (0,0) inside the column so existing callers' y-offsets (e.g. y=70) place it below
     * the fixed 64px header. */
    lv_obj_t * body = lv_obj_create(panel);
    lv_obj_set_size(body, DISP_HOR, DISP_VER);
    lv_obj_set_pos(body, 0, 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body, 0, 0);
    lv_obj_set_style_radius(body, 0, 0);
    lv_obj_set_style_pad_hor(body, side + 20, 0);
    lv_obj_set_style_pad_top(body, 0, 0);
    lv_obj_set_style_pad_bottom(body, SUNI(40), 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_AUTO);

    /* Fixed top header bar on top of the scrolling body so title & "X" never scroll off:
     * the title at the left like the other screens (ui_page), the X 12 px from the edge. */
    lv_obj_t * hdr = lv_obj_create(panel);
    lv_obj_set_size(hdr, DISP_HOR, SY(64));
    lv_obj_set_pos(hdr, 0, 0);
    lv_obj_set_style_bg_color(hdr, lv_color_hex(settings.home_light_mode ? 0xffffff : 0x16243a), 0);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_radius(hdr, 0, 0);
    lv_obj_set_style_pad_hor(hdr, 0, 0);
    lv_obj_set_style_pad_ver(hdr, 0, 0);
    lv_obj_clear_flag(hdr, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(hdr, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t * x = lv_btn_create(hdr);
    int x_w = (DISP_HOR < 1000) ? 68 : 74;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_set_size(x, x_w, x_h);
    lv_obj_align(x, LV_ALIGN_RIGHT_MID, -SX(12), 0);

    lv_obj_t * t = lv_label_create(hdr);
    lv_obj_set_style_text_font(t, SF(28), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_width(t, DISP_HOR - SX(24) - x_w - SX(12) - SX(16));   /* stops before the X */
    lv_label_set_text(t, title);
    lv_obj_align(t, LV_ALIGN_LEFT_MID, SX(24), 0);
    lv_obj_set_style_bg_color(x, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(x, 12, 0);
    lv_obj_set_ext_click_area(x, (DISP_VER < 600) ? 6 : 10);
    lv_obj_add_event_cb(x, modal_close, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(x);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_center(xl);

    /* After the caller fills this panel, wire a pop-up keyboard to every
     * textarea it created (runs on the next LVGL tick). */
    lv_async_call(settings_attach_kb_async, panel);
    return body;
}

/* ============================ live ticks ============================ */









/* ============================ category modals ============================ */

void on_clockstudio_open(lv_event_t * e) { (void)e; cs_open_settings(CS_HOME); }

static void open_layout_editor(lv_event_t * e) { (void)e; screen_layout_editor_show(); }
static void open_dim_layout_editor(lv_event_t * e) { (void)e; screen_dim_layout_editor_show(); }

static void open_about_modal(lv_event_t * e) {
    (void)e;
    update_modal_open(NULL);
}

/* ============================ landing page ============================ */

static void on_back(lv_event_t * e) { (void)e; ui_pop(); }

/* --------- Clean-screen overlay: 30 s timer that ignores all touch -------
 * Places an opaque full-black overlay on lv_layer_sys() with a centered countdown
 * so the user can wipe the glass without triggering buttons.
 * Because it sits on lv_layer_sys(), it cleanly covers the entire display without
 * modifying the screen stack (ui_stack), preventing race conditions with auto-dim
 * or auto-home. Touches are absorbed by the clickable overlay.
 * On expiry, the overlay is deleted, input devices are reset to clear any lingering
 * touch release from wiping, and activity is marked so settings stays visible. */
static lv_obj_t *  g_clean_overlay   = NULL;
static lv_obj_t *  g_clean_lbl       = NULL;
static lv_timer_t * g_clean_tmr      = NULL;
static int         g_clean_remaining = 0;

static void clean_finish(void) {
    if (!g_clean_overlay && !g_clean_tmr) return;
    if (g_clean_tmr) {
        lv_timer_del(g_clean_tmr);
        g_clean_tmr = NULL;
    }
    if (g_clean_overlay) {
        lv_obj_del(g_clean_overlay);
        g_clean_overlay = NULL;
        g_clean_lbl = NULL;
    }
    /* Invalidate/wait-release on indev so any trailing wipe touch does not click settings */
    lv_indev_t * indev = lv_indev_get_next(NULL);
    while (indev) {
        lv_indev_wait_release(indev);
        indev = lv_indev_get_next(indev);
    }
    ui_mark_activity();
}

static void clean_tick(lv_timer_t * t) {
    (void)t;
    ui_mark_activity(); /* prevent auto-dim / auto-home from triggering during clean */
    g_clean_remaining--;
    if (g_clean_remaining <= 0) {
        clean_finish();
        return;
    }
    if (g_clean_lbl) lv_label_set_text_fmt(g_clean_lbl, "%d", g_clean_remaining);
}

static void open_clean_modal(lv_event_t * e) {
    (void)e;
    clean_finish(); /* safety cleanup */

    g_clean_remaining = 30;
    ui_mark_activity();

    g_clean_overlay = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(g_clean_overlay);
    lv_obj_set_size(g_clean_overlay, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_pos(g_clean_overlay, 0, 0);
    lv_obj_set_style_bg_color(g_clean_overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(g_clean_overlay, LV_OPA_COVER, 0);
    lv_obj_clear_flag(g_clean_overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(g_clean_overlay, LV_OBJ_FLAG_CLICKABLE);

    g_clean_lbl = lv_label_create(g_clean_overlay);
    lv_obj_set_style_text_color(g_clean_lbl, lv_color_hex(0xffffff), 0);
    LV_FONT_DECLARE(lv_font_montserrat_96_custom);
    lv_obj_set_style_text_font(g_clean_lbl, SF(96), 0);
    lv_label_set_text_fmt(g_clean_lbl, "%d", g_clean_remaining);
    lv_obj_center(g_clean_lbl);

    g_clean_tmr = lv_timer_create(clean_tick, 1000, NULL);
}

/* One category tile: icon (optional), big title, caption. */
/* Compact category tile — 4 fit per row. Was 308x188 with 28pt fonts
 * (only 3-wide and overflowed the screen badly); now 232x104 with 20pt
 * title so the whole grid fits in ~4 rows with minimal scrolling. */
static const lv_img_dsc_t * get_scaled_icon(const lv_img_dsc_t * src) {
    if (!src || src->header.cf != LV_IMG_CF_ALPHA_8BIT) return src;
    int target_h = (DISP_VER < 600) ? 18 : 22;
    if (src->header.h <= target_h + 2) return src;

    static struct {
        const lv_img_dsc_t * orig;
        lv_img_dsc_t dsc;
        uint8_t buf[32 * 32];
    } cache[8];
    static int cache_cnt = 0;

    for (int i = 0; i < cache_cnt; i++) {
        if (cache[i].orig == src && cache[i].dsc.header.h == target_h) return &cache[i].dsc;
    }
    if (cache_cnt >= 8) return src;

    int idx = cache_cnt++;
    cache[idx].orig = src;
    int dst_h = target_h;
    int dst_w = (src->header.w * dst_h) / src->header.h;
    if (dst_w > 32) dst_w = 32;
    cache[idx].dsc.header.cf = LV_IMG_CF_ALPHA_8BIT;
    cache[idx].dsc.header.w = dst_w;
    cache[idx].dsc.header.h = dst_h;
    cache[idx].dsc.header.always_zero = 0;
    cache[idx].dsc.header.reserved = 0;
    cache[idx].dsc.data_size = dst_w * dst_h;
    cache[idx].dsc.data = cache[idx].buf;

    uint8_t * dst = cache[idx].buf;
    int sw = src->header.w;
    int sh = src->header.h;
    for (int dy = 0; dy < dst_h; dy++) {
        int sy16 = (dy * sh * 256) / dst_h;
        int y0 = sy16 >> 8;
        int y1 = (y0 + 1 < sh) ? y0 + 1 : y0;
        int fy = sy16 & 0xff;
        for (int dx = 0; dx < dst_w; dx++) {
            int sx16 = (dx * sw * 256) / dst_w;
            int x0 = sx16 >> 8;
            int x1 = (x0 + 1 < sw) ? x0 + 1 : x0;
            int fx = sx16 & 0xff;

            int p00 = src->data[y0 * sw + x0];
            int p10 = src->data[y0 * sw + x1];
            int p01 = src->data[y1 * sw + x0];
            int p11 = src->data[y1 * sw + x1];

            int top = p00 + (((p10 - p00) * fx) >> 8);
            int bot = p01 + (((p11 - p01) * fx) >> 8);
            int val = top + (((bot - top) * fy) >> 8);
            dst[dy * dst_w + dx] = (uint8_t)(val < 0 ? 0 : (val > 255 ? 255 : val));
        }
    }
    return &cache[idx].dsc;
}

#define SETT_TILE_W 232
#define SETT_TILE_H 104
#ifdef SIM
/* Sim: the settings tiles by title, so "stile:<title>" can click one
 * (manual screenshots). Reset when the settings screen is built again. */
static struct { char title[40]; lv_obj_t * obj; } g_sim_tiles[64];
static int g_sim_ntiles = 0;
#endif

static void make_tile(int x, int y, const lv_img_dsc_t * icon, const char * sym,
                      const char * title, const char * caption, lv_event_cb_t cb) {
    lv_obj_t * parent = scr_tiles_cont ? scr_tiles_cont : scr_root;
    lv_obj_t * tile = lv_btn_create(parent);
#ifdef SIM
    if (g_sim_ntiles < 64) {
        snprintf(g_sim_tiles[g_sim_ntiles].title, sizeof g_sim_tiles[0].title, "%s", title);
        g_sim_tiles[g_sim_ntiles++].obj = tile;
    }
#endif
    lv_obj_set_size(tile, SX(SETT_TILE_W), SY(SETT_TILE_H));
    lv_obj_set_pos(tile, x, y);
    lv_obj_set_style_bg_color(tile, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_color(tile, lv_color_hex(THEME_BTN_BG), LV_STATE_PRESSED);
    lv_obj_set_style_radius(tile, 12, 0);
    lv_obj_set_style_pad_all(tile, 6, 0);
    lv_obj_add_event_cb(tile, cb, LV_EVENT_CLICKED, NULL);

    if (icon) {
        icon = get_scaled_icon(icon);
        lv_obj_t * im = lv_img_create(tile);
        lv_img_set_src(im, icon);
        lv_obj_set_style_img_recolor(im, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x9fc4e6), 0);
        lv_obj_set_style_img_recolor_opa(im, 255, 0);
#ifdef TOON1
        /* Scaled 24px icon pinned near top with clear gap above title */
        lv_obj_align(im, LV_ALIGN_TOP_MID, 0, 4);
#else
        lv_obj_align(im, LV_ALIGN_TOP_MID, 0, SY(6));
#endif
    } else if (sym) {
        lv_obj_t * s = lv_label_create(tile);
        lv_obj_set_style_text_font(s, SF(22), 0);
        lv_obj_set_style_text_color(s, lv_color_hex(settings.home_light_mode ? 0x2563eb : 0x9fc4e6), 0);
        lv_label_set_text(s, sym);
        lv_obj_align(s, LV_ALIGN_TOP_MID, 0, SY(8));
    }

    lv_obj_t * t = lv_label_create(tile);
    lv_obj_set_style_text_font(t, SF(22), 0);
    lv_obj_set_style_text_color(t, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(t, title);
#ifdef TOON1
    lv_obj_align(t, LV_ALIGN_CENTER, 0, 3);   /* proper gap to caption on 480px panel */
#else
    lv_obj_align(t, LV_ALIGN_CENTER, 0, SY(8));
#endif

    lv_obj_t * c = lv_label_create(tile);
#ifdef TOON1
    lv_obj_set_style_text_font(c, SF(12), 0);   /* caption size: a 14 px caption is cut off in a 169 px tile */
#else
    lv_obj_set_style_text_font(c, SF(14), 0);
#endif
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_width(c, SX(SETT_TILE_W - 16));
    lv_obj_set_height(c, SY(18));
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(c, caption);
    lv_obj_align(c, LV_ALIGN_BOTTOM_MID, 0, SY(-6));
}

lv_obj_t * screen_settings_create(void) {
    if (scr_root && scr_light_mode == settings.home_light_mode) return scr_root;
#ifdef SIM
    g_sim_ntiles = 0;               /* tiles of the screen built below */
#endif
    if (scr_root) {
        lv_obj_del(scr_root);
        scr_root = NULL;
    }
    scr_light_mode = settings.home_light_mode;

    scr_root = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    lv_obj_clear_flag(scr_root, LV_OBJ_FLAG_SCROLLABLE);

    /* Header — permanently fixed at top so close button never scrolls away */
    int x_w = (DISP_VER < 600) ? 60 : 70;
    int x_h = (DISP_VER < 600) ? 46 : 50;
    lv_obj_t * btn_close = lv_btn_create(scr_root);
    lv_obj_set_size(btn_close, x_w, x_h);
    lv_obj_align(btn_close, LV_ALIGN_TOP_RIGHT, SX(-12), SY(12));
    lv_obj_set_style_bg_color(btn_close, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(btn_close, 12, 0);
    lv_obj_set_ext_click_area(btn_close, 25);
    lv_obj_add_event_cb(btn_close, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t * xl = lv_label_create(btn_close);
    lv_label_set_text(xl, LV_SYMBOL_CLOSE);
    lv_obj_set_style_text_color(xl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(xl, SF(22), 0);
    lv_obj_center(xl);

    lv_obj_t * title = lv_label_create(scr_root);
    lv_obj_set_style_text_color(title, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(title, SF(28), 0);
    lv_label_set_text(title, tr("Instellingen", "Settings"));
    lv_obj_align(title, LV_ALIGN_TOP_LEFT, SX(24), SY(24));

    /* Scrollable container for category tiles below the header */
    scr_tiles_cont = lv_obj_create(scr_root);
    lv_obj_set_pos(scr_tiles_cont, 0, SY(104));
    lv_obj_set_size(scr_tiles_cont, LV_HOR_RES, LV_VER_RES - SY(104));
    lv_obj_set_style_bg_opa(scr_tiles_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(scr_tiles_cont, 0, 0);
    lv_obj_set_style_pad_all(scr_tiles_cont, 0, 0);
    lv_obj_set_style_pad_bottom(scr_tiles_cont, SY(24), 0);
    lv_obj_add_flag(scr_tiles_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(scr_tiles_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scr_tiles_cont, LV_SCROLLBAR_MODE_AUTO);

    /* Category tiles in a compact 4-column grid, sorted alphabetically (CR9) */
    const int COLS = 4, MX = 20, TOP = 8, GAPX = 14, GAPY = 12;
    #define GX(i) (SX(MX + ((i) % COLS) * (SETT_TILE_W + GAPX)))
    #define GY(i) (SY(TOP + ((i) / COLS) * (SETT_TILE_H + GAPY)))
    int n = 0;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_CHARGE, tr("Adapters", "Adapters"),
              tr("meter & ketel", "meter & boiler"), open_adapters); n++;
    make_tile(GX(n), GY(n), &icon_trash, NULL, tr("Afval", "Waste"),
              tr("ophaalmeldingen", "pickup alerts"), open_waste_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, tr("Agenda", "Calendar"),
              tr("HA + iCal-afspraken", "HA + iCal events"), open_calendar_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_IMAGE, tr("Animaties", "Animations"),
              tr("effecten & feest", "effects & party"), open_anim_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LOOP, tr("Auto-wisselen", "Auto-rotate"),
              tr("tegel wisselen", "cycle tile"), open_rotate_modal); n++;
    if (blesens_available()) {   /* ReToon on a Toon 2: the combo chip's Bluetooth */
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_BLUETOOTH, tr("Bluetooth-sensoren", "Bluetooth sensors"),
                  tr("temperatuur & knoppen", "temperature & buttons"), open_ble); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_COPY, tr("Clientmodus", "Client mode"),
              tr("een master-Toon spiegelen", "mirror a master Toon"), open_client_modal); n++;
    if (tile_slots_integration_by_id("crypto") != NULL) {
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, "Crypto",
                  tr("kies munten", "pick coins"), open_crypto_picker); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_EDIT, tr("Dim indeling", "Dim layout"),
              tr("dim-blokken (opt-in)", "dim blocks (opt-in)"), open_dim_layout_editor); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, "Domoticz",
              tr("licht & zonwering", "lights & blinds"), open_domoticz); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_CHARGE, tr("Energie", "Energy"),
              tr("grafieken & verbruik", "charts & usage"), open_energy_stats); n++;
    if (sound_available()) {           /* ReToon only: stock has no sound */
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_VOLUME_MAX, tr("Geluid", "Sound"),
                  tr("berichten, deurbel", "messages, doorbell"), open_sound_modal); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, "Home Assistant",
              tr("host, token, entiteiten", "host, token, entities"), open_ha_entities_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, "Homey",
              tr("adres & API-sleutel", "address & API key"), open_homey); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_EDIT, tr("Indeling", "Layout"),
              tr("tegelindeling bewerken", "tile layout editor"), open_layout_editor); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_PLUS, tr("Integraties", "Integrations"),
              tr("P1 / water / vent / HA", "P1 / water / vent / HA"), open_integrations_modal); n++;
    make_tile(GX(n), GY(n), &icon_flame, NULL, tr("Ketel via Toon", "Boiler via Toon"),
              tr("ketel aan andere Toon", "boiler on another Toon"), open_boiler_remote_modal); n++;
    {
        static char mp_sub[48];
        int mp_upd = app_updates_get(NULL, 0);
        if (mp_upd > 0)
            snprintf(mp_sub, sizeof mp_sub, tr("%d app-update(s) beschikbaar", "%d app update(s) available"), mp_upd);
        else
            snprintf(mp_sub, sizeof mp_sub, "%s", tr("integraties installeren", "install integrations"));
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_DOWNLOAD, "Marketplace", mp_sub, open_marketplace); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_BELL, tr("Meldingen", "Notifications"),
              tr("grote meldingen van buiten", "notifications from outside"), open_notify_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_WIFI, "MQTT",
              tr("broker + topics", "broker + topics"), open_mqtt_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, tr("Nieuwslezer", "Newsreader"),
              tr("RSS-koppenticker", "RSS headlines ticker"), open_news_modal); n++;
    if (!platform_is_retoon()) {   /* ReToon: toon-boilerd owns the boiler port */
        make_tile(GX(n), GY(n), NULL, LV_SYMBOL_GPS, "OT Bridge",
                  tr("direct / via OTGW", "direct / via OTGW"), open_otbridge_modal); n++;
    }
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_CHARGE, "Philips Hue",
              tr("bridge koppelen & lampen", "bridge pairing & lights"), open_hue); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_OK, tr("Pincode", "PIN code"),
              tr("wijzigingen vergrendelen", "lock changes"), open_pin_settings_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_LIST, tr("Weekschema", "Schedule"),
              tr("programma thermostaat", "thermostat program"), open_program_screen); n++;
    make_tile(GX(n), GY(n), wxicon_flat_sun(), NULL, tr("Scherm", "Display"),
              tr("scherminstellingen", "display settings"), open_display_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_EYE_CLOSE, tr("Schoonmaken", "Clean"),
              tr("30 s schermvergrendeling", "30 s screen lock"), open_clean_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_HOME, tr("Tegels", "Tiles"),
              tr("starttegels toewijzen", "assign home tiles"), open_tile_slots_modal); n++;
#ifndef WASM_BUILD   /* the bot runs on the Toon; the browser view can't manage it */
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_ENVELOPE, "Telegram",
              tr("bot & meldingen", "bot & alerts"), open_telegram_modal); n++;
#endif
    make_tile(GX(n), GY(n), &icon_chart, NULL, tr("Temperatuurlog", "Temperature log"),
              tr("24-uurs grafiek", "24-hour chart"), open_templogger); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_REFRESH, tr("UI herstarten", "Restart UI"),
              tr("UI of Toon herstarten", "restart UI or Toon"), open_restart_confirm); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_POWER, tr("UI-modus", "UI mode"),
              platform_is_retoon() ? tr("freetoon vs ReToon", "freetoon vs ReToon")
                                   : tr("freetoon vs qt-gui", "freetoon vs qt-gui"), open_uimode_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_DOWNLOAD, tr("Update", "Update"),
              tr("versie & bijwerken", "version & update"), open_about_modal); n++;
    make_tile(GX(n), GY(n), &icon_flame, NULL, tr("Verwarming", "Heating"),
              tr("voorverwarmen, keteltype", "pre-heating, boiler type"), open_heating_modal); n++;
    make_tile(GX(n), GY(n), &icon_radiator, NULL, tr("Voorkeuren", "Presets"),
              tr("schema-streefwaarden", "scheme setpoints"), open_presets_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_WIFI, tr("Webtoegang", "Web Access"),
              tr("bediening via browser", "remote via browser"), open_web_modal); n++;
    make_tile(GX(n), GY(n), wxicon_flat_cloud(), NULL, tr("Weer", "Weather"),
              tr("weer op dimscherm", "weather on dim"), open_weather_modal); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_WIFI, "WiFi",
              tr("zoeken & verbinden", "scan & connect"), open_wifi); n++;
    make_tile(GX(n), GY(n), NULL, LV_SYMBOL_SETTINGS, "Z-Wave",
              tr("ingebouwde apparaten", "built-in devices"), open_zwave); n++;
    #undef GX
    #undef GY

    return scr_root;
}

#ifdef SIM
/* Sim: open a settings modal directly ("smodal:<name>" argument). */
void screen_settings_sim_modal(const char * which) {
    if (!strcmp(which, "venthomey"))    open_vent_homey_modal(NULL);
    else if (!strcmp(which, "anim"))    open_anim_modal(NULL);
    else if (!strcmp(which, "waste"))   open_waste_modal(NULL);
    else if (!strcmp(which, "wifiqr"))  screen_settings_open_wifiqr_modal();
    else if (!strcmp(which, "calendar")) open_calendar_modal(NULL);
    else if (!strcmp(which, "integrations")) open_integrations_modal(NULL);
    else if (!strcmp(which, "notify"))  open_notify_modal(NULL);
    else if (!strcmp(which, "sound"))   open_sound_modal(NULL);
    else if (!strcmp(which, "soundtest")) { open_sound_modal(NULL); on_snd_test(NULL); }
    else if (!strcmp(which, "heating")) open_heating_modal(NULL);
    else if (!strcmp(which, "chinst"))  { open_heating_modal(NULL); open_chinst_dialog(NULL); }
    else if (!strcmp(which, "chinstman")) chinst_sim_manual();
    else if (!strcmp(which, "client"))      open_client_modal(NULL);
    else if (!strcmp(which, "clientapply")) on_client_apply(NULL);   /* "Toepassen" in that window */
    else if (!strcmp(which, "calcol"))  { open_calendar_modal(NULL); calcol_open(2); }
    else if (!strcmp(which, "presets"))    open_presets_modal(NULL);
    else if (!strcmp(which, "uimode"))     open_uimode_modal(NULL);
    else if (!strcmp(which, "uimodeqt"))   { open_uimode_modal(NULL); uimode_dialog_open(UIM_QTGUI); }
    else if (!strcmp(which, "uimodertn"))  { open_uimode_modal(NULL); uimode_dialog_open(UIM_TO_RETOON); }
    else if (!strcmp(which, "uimodertnyes")) {        /* and "Ja": SIM_RETOON_NOBOOT=3|4 for the refusals */
        open_uimode_modal(NULL); uimode_dialog_open(UIM_TO_RETOON); on_uimode_confirm_yes(NULL);
    }
    else if (!strcmp(which, "uimodeback")) { open_uimode_modal(NULL); uimode_dialog_open(UIM_BACK_TO_RETOON); }
}
/* Sim: click the settings tile with this title ("stile:<title>"). The
 * latest tile with that title wins (the screen may have been rebuilt). */
int screen_settings_sim_tile(const char * title) {
    for (int i = g_sim_ntiles - 1; i >= 0; i--)
        if (!strcasecmp(g_sim_tiles[i].title, title) && g_sim_tiles[i].obj && lv_obj_is_valid(g_sim_tiles[i].obj)) {
            lv_event_send(g_sim_tiles[i].obj, LV_EVENT_CLICKED, NULL);
            return 0;
        }
    return -1;
}
#endif
