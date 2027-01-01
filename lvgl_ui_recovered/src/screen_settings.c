/*
 * Settings screen — a sidebar page: five groups (Weergave, Verwarming, Apps,
 * Smart home, Systeem) on the left, the open group's tiles on the right
 * (fill_group). Tapping a tile opens a settings window with just that
 * subject's controls; most of those windows live in settings_*.c (#104).
 *
 * Modal infrastructure (shared with settings_*.c via settings_internal.h):
 *   modal_open(title, h)  builds a full-screen ui_page overlay (title, X) and
 *                         returns its scrolling body for the caller to fill
 *                         (h is ignored).
 *   modal_close()         tears it down (async-deleted) and persists.
 * One window can be opened on top of another (parent_modal); the per-control
 * widget pointers in settings_*.c are simply reassigned each time a window
 * is built.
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
#include "ui_style.h"
#include "ui_page.h"   /* the Settings windows are ui_page overlays (modal_open) */
#include "ui_state.h"  /* the on / off marker on a tile */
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
#include "ui_form.h"
#include "layout.h"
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
/* The windows underneath cur_modal, bottom first. A real stack: with one saved window only, a third window
 * (Agenda > Agenda toevoegen > Home Assistant koppelen) lost the first, and its X then closed nothing. */
#define MODAL_DEPTH 8
/* Room under the last control of a window (SP_M). It was 40, which made a window whose controls end just
 * above the screen edge scroll for nothing (Agenda on Toon 1: "Open agenda" only in view after a swipe). */
#define MODAL_PAD_BOTTOM SUNI(12)
static lv_obj_t *   modal_under[MODAL_DEPTH];
static int          modal_n_under = 0;
lv_obj_t *   confirm_box   = NULL;   /* boiler-type confirm dialog (child of cur_modal) */
lv_timer_t * modal_timer   = NULL;   /* live refresh for Heating/About modals */
void       (*modal_tick_fn)(void) = NULL;

/* ---- per-control widget pointers: now in the settings_*.c that build each window ---- */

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
static lv_obj_t * s_made_scrollable = NULL;   /* a window body that scrolls only while the keyboard is up */

void kb_hide(void) {
    if (g_kb) lv_obj_add_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
    if (s_last_scroll_parent && lv_obj_is_valid(s_last_scroll_parent)) {
        lv_obj_set_style_pad_bottom(s_last_scroll_parent, MODAL_PAD_BOTTOM, 0);
        s_last_scroll_parent = NULL;
    }
    if (s_made_scrollable && lv_obj_is_valid(s_made_scrollable)) {   /* back as it was, at the top */
        lv_obj_scroll_to_y(s_made_scrollable, 0, LV_ANIM_OFF);
        lv_obj_clear_flag(s_made_scrollable, LV_OBJ_FLAG_SCROLLABLE);
    }
    s_made_scrollable = NULL;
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
        /* A field that only takes digits (a place id, an IP address) gets the number pad too: on the letters
         * its keys type nothing until "1#" is found (keytest). */
        const char * acc = lv_textarea_get_accepted_chars(ta);
        int digits_only = acc && acc[0];
        /* a plain loop, not strspn(): that is not in the Toons' ABI baseline (abi-check) */
        for (const char * c = acc; digits_only && *c; c++)
            if (!strchr("0123456789.:-", *c)) digits_only = 0;
        lv_keyboard_set_mode(g_kb, lv_obj_get_user_data(ta) == KB_NUMERIC || digits_only
                             ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_TEXT_LOWER);
        lv_obj_clear_flag(g_kb, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(g_kb);

        /* Scroll the textarea up so it is never obscured by the keyboard. Only inside the window: a window that
         * does not scroll (Afval, Scherm) used to hand this to the top layer, which then moved the keyboard
         * up with everything else, over the field (keytest). Such a window body scrolls while the keyboard is up. */
        lv_obj_t * p = lv_obj_get_parent(ta);
        lv_obj_t * body = NULL;
        for (lv_obj_t * q = ta; q; q = lv_obj_get_parent(q))
            if (lv_obj_get_parent(q) == cur_modal && cur_modal) { body = lv_obj_get_child(cur_modal, 0); break; }
        while (p && p != body && p != cur_modal && p != lv_layer_top() && p != lv_scr_act() &&
               !lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            p = lv_obj_get_parent(p);
        }
        if (p == cur_modal || p == lv_layer_top() || p == lv_scr_act()) p = body;
        if (p && !lv_obj_has_flag(p, LV_OBJ_FLAG_SCROLLABLE)) {
            lv_obj_add_flag(p, LV_OBJ_FLAG_SCROLLABLE);
            s_made_scrollable = p;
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
/* On the next tick after modal_open(). A window closed before that tick (async deletes run newest first) is gone by
 * then: lv_obj_is_valid() only compares pointers, so it is safe on a freed window. */
static void settings_attach_kb_async(void * panel) {
    if (lv_obj_is_valid((lv_obj_t *)panel)) settings_attach_kb_tree((lv_obj_t *)panel);
}
/* Text fields made after the window opened (a page rebuilt by a choice, a question with a field) get the keyboard
 * through this. */
void modal_attach_kb(lv_obj_t * tree) { if (tree) settings_attach_kb_tree(tree); }

/* ============================ modal infra ============================ */

void modal_timer_cb(lv_timer_t * t) { (void)t; if (modal_tick_fn) modal_tick_fn(); }

static void settings_grid_refresh_async(void * u);
static void del_if_alive(void * o) { if (lv_obj_is_valid((lv_obj_t *)o)) lv_obj_del((lv_obj_t *)o); }
void modal_close(lv_event_t * e) {
    (void)e;
    kb_hide();
    /* confirm_box is inside the window, and async deletes run newest first: the window's (below) would go first and
     * the box's would then free it twice. Delete it only when it still exists. */
    if (confirm_box) { lv_async_call(del_if_alive, confirm_box); confirm_box = NULL; }
    if (modal_timer) { lv_timer_del(modal_timer); modal_timer = NULL; }
    modal_tick_fn = NULL;
    if (cur_modal) {
        lv_obj_t * m = cur_modal;
        cur_modal = modal_n_under > 0 ? modal_under[--modal_n_under] : NULL;   /* the window underneath, if any */
        lv_obj_del_async(m);          /* async: we're inside a descendant's event */
    }
    if (e) lv_event_stop_bubbling(e); /* prevent the click from bubbling to the
                                         backdrop and firing modal_close twice */
    settings_save();                  /* persist whatever the modal changed */
    if (!cur_modal) lv_async_call(settings_grid_refresh_async, NULL);   /* the tiles show on / off */
}

static void clean_finish(void);

void screen_settings_close_modals(void) {
    clean_finish();
    while (cur_modal) {
        modal_close(NULL);
    }
}

/* Build a Settings window: a full-screen ui_page overlay (title left, X top right, the same
   frame as every other page) with a scrolling body. Returns the body; callers place their
   content from y = 70 down (the page header is 70 high). */
int g_modal_wide = 0;   /* next modal_open: near screen width (set just before the call) */
static int g_modal_col_px = 0;   /* width of the content column of the window opened last, screen px */

/* The width a form gets in the window opened last, in design px (what ui_form and SX() take), from x = 4.
 * Wide windows (g_modal_wide) start level with the title and end level with the X. */
int modal_form_w(void) {
    int px = g_modal_col_px > 0 ? g_modal_col_px : SX(820);
    return px * DESIGN_HOR / DISP_HOR - 8;
}

/* The page's X: close the topmost window our way (timers, keyboard, save) and tell ui_page
 * we did it (return 1), so it does not delete the page a second time. */
static int modal_x_hook(void * ud) {
    (void)ud;
    modal_close(NULL);
    return 1;
}

static ui_page_t  g_last_pg;      /* the page and body of the window modal_open() made last */
static lv_obj_t * g_last_body;

/* The enable switch of the window just opened (see ui_page_add_switch). Call right after modal_open().
 * Returns the switch; the body is dimmed and gated while it is off. */
lv_obj_t * modal_add_enable(const char * label, int on, lv_event_cb_t cb, void * user_data) {
    /* The first row of these windows used to be the enable row, which has its own padding; the
     * next control now sits right under the header, so give the body a little air at the top. */
    lv_obj_set_style_pad_top(g_last_body, SY(10), 0);
    return ui_page_add_switch(&g_last_pg, label, on, cb, user_data, g_last_body);
}
/* The same switch, without dimming the body when it is off: the window shows or hides its own controls. */
lv_obj_t * modal_add_switch_plain(const char * label, int on, lv_event_cb_t cb, void * user_data) {
    lv_obj_set_style_pad_top(g_last_body, SY(10), 0);
    return ui_page_add_switch(&g_last_pg, label, on, cb, user_data, NULL);
}
/* The X of the window just opened asks first. `ask` returns 1 when it showed a question (the window stays),
 * 0 to close now. A second X while the question is up closes the window: the X always closes. */
static int modal_x_ask_hook(void * ud) {
    int (*ask)(void) = (int (*)(void))ud;
    if (ask && ask()) return 1;
    modal_close(NULL);
    return 1;
}
void modal_set_close_ask(int (*ask)(void)) { ui_page_set_on_close(&g_last_pg, modal_x_ask_hook, (void *)ask); }
/* One line of small dim text under the title of the window just opened. */
void modal_set_subtitle(const char * text) { ui_page_set_subtitle(&g_last_pg, text); }
lv_obj_t * modal_status_create(void) { return ui_page_status_create(&g_last_pg); }
/* A neutral button in the header of the window just opened, left of the X (and of the status). */
lv_obj_t * modal_add_button(const char * text, lv_event_cb_t cb, void * user_data) {
    return ui_page_add_button_ex(&g_last_pg, text, cb, user_data, UI_PAGE_BTN_NEUTRAL, 0);
}

/* The same with a style (the tabs of Klok Studio) and a minimum width in design px (0 = 120). */
lv_obj_t * modal_add_button_ex(const char * text, lv_event_cb_t cb, void * user_data, ui_page_btn_style_t style, int min_w) {
    return ui_page_add_button_ex(&g_last_pg, text, cb, user_data, style, min_w);
}

lv_obj_t * modal_open(const char * title, int panel_h) {
    /* On the TOP LAYER (UI_PAGE_OVERLAY), not lv_scr_act(): the Settings grid scrolls, and a
     * window parented to the scrolled screen would sit at content-(0,0), above the viewport.
     * The top layer is never scrolled, and it also works when a window is opened from the
     * home screen. */
    if (cur_modal) {                          /* nesting: save the window underneath */
        if (modal_n_under == MODAL_DEPTH) {   /* never in practice: drop the lowest window */
            lv_obj_del(modal_under[0]);
            memmove(modal_under, modal_under + 1, (MODAL_DEPTH - 1) * sizeof modal_under[0]);
            modal_n_under--;
        }
        modal_under[modal_n_under++] = cur_modal;
    }
    ui_page_t pg = ui_page_create(title, UI_PAGE_OVERLAY);
    ui_page_set_on_close(&pg, modal_x_hook, NULL);
    cur_modal = pg.root;
    lv_obj_add_flag(cur_modal, LV_OBJ_FLAG_CLICKABLE);         /* taps must not reach the screen below */
    lv_obj_del(pg.content);                                    /* our own scrolling body instead */

    /* The content column keeps its old width (860 design px, or near the screen width with
     * g_modal_wide), centred, so every caller's x / y offsets still fit. panel_h is ignored:
     * the window is the whole screen. */
    (void)panel_h;
    int mw = g_modal_wide ? DISP_HOR - SX(24) : SX(860);
    g_modal_wide = 0;
    if (mw > DISP_HOR) mw = DISP_HOR;
    int side = (DISP_HOR - mw) / 2;                             /* empty strip left and right */
    g_modal_col_px = mw - 2 * 20;                               /* the body's padding is side + 20 */

    /* Scrollable body hosting caller controls: the whole screen, so a swipe anywhere
     * scrolls (also in the side strips, without catching a slider). Content starts at
     * (0,0) inside the column, so callers' y = 70 lands just below the header. */
    lv_obj_t * body = lv_obj_create(cur_modal);
    lv_obj_set_size(body, DISP_HOR, DISP_VER);
    lv_obj_set_pos(body, 0, 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(body, 0, 0);
    lv_obj_set_style_radius(body, 0, 0);
    lv_obj_set_style_pad_hor(body, side + 20, 0);
    lv_obj_set_style_pad_top(body, 0, 0);
    lv_obj_set_style_pad_bottom(body, MODAL_PAD_BOTTOM, 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_AUTO);

    /* The page header stays on top of the scrolling body and gets the page background, so
     * rows scroll under it instead of through the title. Children of the window are then
     * body (0) and header (1); settings_apply_theme() relies on that order. */
    lv_obj_set_style_bg_color(pg.header, lv_color_hex(THEME_BG), 0);
    lv_obj_set_style_bg_opa(pg.header, LV_OPA_COVER, 0);
    lv_obj_add_flag(pg.header, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(pg.header);

    /* After the caller fills this window, wire a pop-up keyboard to every
     * textarea it created (runs on the next LVGL tick). */
    lv_async_call(settings_attach_kb_async, cur_modal);
    ui_form_kb_hook = modal_attach_kb;          /* a ui_form_prompt() field in a Settings window */
    g_last_pg = pg;
    g_last_body = body;
    return body;
}

/* ============================ live ticks ============================ */









/* ============================ category modals ============================ */

void on_clockstudio_open(lv_event_t * e) { (void)e; cs_open_settings(CS_HOME); }

static void open_layout_editor(lv_event_t * e) { (void)e; screen_layout_editor_show_page(screen_home_page()); }   /* on the page you came from */

/* ============================ landing page ============================ */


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

/* ============================ sidebar page ============================
 *
 * A sidebar with five groups on the left and, on the right, the tiles of the open group under
 * small headings (pattern: docs/ui-polish/STYLEGUIDE.md, "Sidebar page"). The tiles are
 * described as data in fill_group(); the sidebar and the pane are built here. When a second
 * screen needs the same pattern, move this into a block (ui_navpage.c/.h). */

/* Sidebar order. Weergave first: it is the group most people come for, so it
 * is what Instellingen opens with. */
enum { SG_DISPLAY, SG_HEATING, SG_APPS, SG_SMART, SG_SYSTEM, SG_N };
static int         s_group = SG_DISPLAY;      /* the open group; kept while the screen lives */
static lv_obj_t *  s_side_btn[SG_N];
static lv_obj_t *  s_divider;
static lv_obj_t *  s_title_lbl;
static lv_obj_t *  s_close_btn;
/* Width of the pane, set where the pane is made. The tile width is worked out from this and not
 * from lv_obj_get_width(): right after the pane is created LVGL has not laid it out yet and says
 * 0, so the first group on screen got tiles of width 0 (headings only, until another group was
 * opened). */
static lv_coord_t  s_pane_w;
#define SETT_TILE_MIN_W 232   /* narrowest tile (design px) that fits the longest title and caption */
#define SETT_TILE_PAD     4   /* padding inside a tile (px) */
#define SETT_TILE_TEXT_GAP 4  /* design px between a tile's title and its caption */
#define SETT_HEAD_H      28   /* design px of a heading row above a group's tiles */

/* Flow state while a group is filled: tiles wrap into columns, a heading starts a new row.
 * A heading is only drawn when a tile follows it, so a heading without tiles is not shown. */
static struct { int cols, tw, th, gap, headh, col, y; const char * head; } L;

#ifdef SIM
/* Sim: the tiles of the open group by title, so "stile:<title>" can click one
 * (manual screenshots). Reset when a group is built again. */
static struct { char title[40]; lv_obj_t * obj; } g_sim_tiles[64];
static int g_sim_ntiles = 0;
#endif

static void sec(const char * nl, const char * en) { L.head = tr(nl, en); }

/* A tile. `on` shows the state of a function that can be switched on and off: 1 = a green dot in
 * the corner, 0 = a small grey "uit" / "off", -1 (tile()) = nothing. The state is read when the group
 * is built; settings_grid_refresh_async() rebuilds the pane when a window closes. The marker is child 2 of
 * the tile (0 = title, 1 = caption), see settings_grid_retheme(). */
static lv_obj_t * tile_core(const char * title, const char * caption, lv_event_cb_t cb, int on, const char * word) {
    lv_obj_t * pane = scr_tiles_cont;
    if (L.head) {                                   /* first tile under a new heading */
        if (L.col > 0) { L.col = 0; L.y += L.th + L.gap; }
        char buf[48];
        size_t i = 0;
        for (; L.head[i] && i < sizeof buf - 1; i++)   /* ASCII upper case; UTF-8 bytes untouched */
            buf[i] = (L.head[i] >= 'a' && L.head[i] <= 'z') ? (char)(L.head[i] - 32) : L.head[i];
        buf[i] = 0;
        lv_obj_t * h = lv_label_create(pane);
        lv_obj_set_style_text_font(h, SF(12), 0);
        lv_obj_set_style_text_color(h, lv_color_hex(THEME_TEXT_DIM), 0);
        lv_label_set_text(h, buf);
        lv_obj_set_pos(h, 0, L.y + SY(4));
        L.y += L.headh;
        L.head = NULL;
    }
    lv_obj_t * t = lv_btn_create(pane);
#ifdef SIM
    if (g_sim_ntiles < 64) {
        snprintf(g_sim_tiles[g_sim_ntiles].title, sizeof g_sim_tiles[0].title, "%s", title);
        g_sim_tiles[g_sim_ntiles++].obj = t;
    }
#endif
    lv_obj_set_size(t, L.tw, L.th);
    lv_obj_set_pos(t, L.col * (L.tw + L.gap), L.y);
    lv_obj_set_style_bg_color(t, lv_color_hex(THEME_CARD_BG), 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(THEME_BTN_BG), LV_STATE_PRESSED);
    lv_obj_set_style_radius(t, 12, 0);
    lv_obj_set_style_pad_all(t, SETT_TILE_PAD, 0);
    lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, NULL);

    /* Title and caption are one block, centred as a whole in the tile: the same space above
     * the title as below the caption. (Before, the title was pinned to the centre and the
     * caption to the bottom edge, so the pair sat low in the tile.) */
    const lv_font_t * ft = SF(22);
    const lv_font_t * fc = SF(12);
    lv_coord_t th = lv_font_get_line_height(ft), ch = lv_font_get_line_height(fc);
    lv_coord_t gap = SY(SETT_TILE_TEXT_GAP);
    lv_coord_t inner = L.th - 2 * SETT_TILE_PAD;            /* the tile's content area */
    lv_coord_t y0 = (inner - (th + gap + ch)) / 2;

    lv_obj_t * l = lv_label_create(t);                /* child 0: title */
    lv_obj_set_style_text_font(l, ft, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_size(l, L.tw - 2 * SETT_TILE_PAD, th);        /* one line, cut with "..." */
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, title);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y0);

    lv_obj_t * c = lv_label_create(t);                /* child 1: caption */
    lv_obj_set_style_text_font(c, fc, 0);
    lv_obj_set_style_text_color(c, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_size(c, L.tw - 2 * SETT_TILE_PAD, ch);
    lv_label_set_long_mode(c, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(c, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(c, caption);
    lv_obj_align(c, LV_ALIGN_TOP_MID, 0, y0 + th + gap);

    /* child 2; up into the tile's padding, clear of a long title ("Home Assistant" on a Toon 1) */
    if (word) ui_state_marker_text(t, on, word, LV_ALIGN_TOP_RIGHT, SX(2), -SY(2));   /* a condition word instead of aan / uit */
    else if (on >= 0) ui_state_marker(t, on, LV_ALIGN_TOP_RIGHT, SX(2), -SY(2));

    if (++L.col >= L.cols) { L.col = 0; L.y += L.th + L.gap; }
    return t;
}
static void tile_st(const char * title, const char * caption, lv_event_cb_t cb, int on) { tile_core(title, caption, cb, on, NULL); }

static void tile(const char * title, const char * caption, lv_event_cb_t cb) {
    tile_st(title, caption, cb, -1);
}

/* The updates that wait: a red number on the group and on the tile where they are, as on the gear of the home screen. */
static lv_obj_t * s_side_badge[SG_N];
static char s_upd_shown[96];                        /* what the numbers were made from */
static int  upd_apps(void) { return app_updates_banner_wanted() ? app_updates_get(NULL, 0) : 0; }
/* The number on Systeem and on its Info tile: a FreeToon and a ReToon update (the apps have their own number, on Apps). */
static int upd_count_system(char * rlat, size_t rn) {
    char rcur[32];
    return update_modal_offered(NULL, 0) + update_modal_retoon_info(rcur, sizeof rcur, rlat, rn);
}
static void upd_state(char * out, size_t n) {
    char ver[32], rlat[32];
    int ft = update_modal_offered(ver, sizeof ver);
    int rt = update_modal_retoon_info(NULL, 0, rlat, sizeof rlat);
    snprintf(out, n, "%s %s %d %d", ft ? ver : "", rt ? rlat : "", upd_apps(), app_updates_get(NULL, 0));
}
static void tile_upd(const char * title, const char * caption, lv_event_cb_t cb, int count) {
    lv_obj_t * b = ui_count_badge(tile_core(title, caption, cb, -1, NULL));
    lv_obj_align(b, LV_ALIGN_TOP_RIGHT, 0, 0);
    ui_count_badge_set(b, count);
}

/* The WiFi tile has no on / off (WiFi is always there): it shows how the link is, in one word and a colour (STYLEGUIDE, "On / off").
 * A timer asks for the link while the grid is on screen; it goes with the tile. */
static lv_obj_t * g_wifi_tile = NULL;
static lv_timer_t * g_wifi_tmr = NULL;
#define WIFI_TILE_CAPTION tr("zoeken & verbinden", "scan & connect")
static void wifi_tile_update(void) {
    if (!g_wifi_tile) return;
    char cap[64], word[32];
    int st = wifi_tile_summary(cap, sizeof cap, word, sizeof word);
    lv_obj_t * capl = lv_obj_get_child(g_wifi_tile, 1), * mk = lv_obj_get_child(g_wifi_tile, 2);
    if (!capl || !mk) return;
    if (st < 0) { lv_label_set_text(capl, WIFI_TILE_CAPTION); lv_obj_add_flag(mk, LV_OBJ_FLAG_HIDDEN); return; }
    lv_label_set_text(capl, cap);
    ui_state_marker_set(mk, st, word);
    lv_obj_clear_flag(mk, LV_OBJ_FLAG_HIDDEN);
}
static void wifi_tile_tmr(lv_timer_t * t) { (void)t; wifi_tile_refresh(); wifi_tile_update(); }
static void on_wifi_tile_delete(lv_event_t * e) {
    (void)e;
    g_wifi_tile = NULL;
    if (g_wifi_tmr) { lv_timer_del(g_wifi_tmr); g_wifi_tmr = NULL; }
}
static void wifi_tile_build(void) {
    g_wifi_tile = tile_core("WiFi", WIFI_TILE_CAPTION, open_wifi, UI_STATE_OFF, "");
    lv_obj_add_event_cb(g_wifi_tile, on_wifi_tile_delete, LV_EVENT_DELETE, NULL);
    wifi_tile_refresh();
    wifi_tile_update();
    if (!g_wifi_tmr) g_wifi_tmr = lv_timer_create(wifi_tile_tmr, 2000, NULL);
}

/* The tiles of each group. Same Dutch/English text and the same show-conditions as before. */
static void fill_group(int g) {
    switch (g) {
    case SG_HEATING:
        sec("Thermostaat", "Thermostat");
        tile(tr("Thermostaat", "Thermostat"), tr("bediening & stand", "control & mode"),          open_thermostat_screen);
        tile(tr("Weekschema", "Schedule"),   tr("programma thermostaat", "thermostat program"),         open_program_screen);
        tile(tr("Ketel", "Boiler"),          tr("verbinding & aansturing", "connection & control"),     open_ketel_modal);
        sec("Aansluitingen", "Connections");
        {   /* the caption in orange while the night check found a jump in a chart (energy_check.c) */
            int warn = 0;
            const char * cap = settings_meters_caption(&warn);
            lv_obj_t * t = tile_core(tr("Stroom en gas", "Power and gas"), cap, open_meters_modal, -1, NULL);
            if (warn) {
                lv_obj_add_flag(t, LV_OBJ_FLAG_USER_1);          /* settings_grid_retheme keeps it orange */
                lv_obj_set_style_text_color(lv_obj_get_child(t, 1), lv_color_hex(UI_AMBER), 0);
            }
        }
        tile(tr("Zon", "Solar"),             settings_zon_caption(),                                    open_zon_modal);
        tile("Water",                        settings_water_caption(),                                  open_water_modal);
        sec("Energie", "Energy");
        tile(tr("Energie", "Energy"),        tr("grafieken & verbruik", "charts & usage"),              open_energy_stats);
        tile(tr("Temperatuurlog", "Temperature log"), tr("24-uurs grafiek", "24-hour chart"),           open_templogger);
        break;
    case SG_DISPLAY:
        sec("Scherm", "Screen");
        tile(tr("Scherm", "Display"),        tr("scherminstellingen", "display settings"),              open_display_modal);
        tile(tr("Schoonmaken", "Clean"),     tr("30 s schermvergrendeling", "30 s screen lock"),        open_clean_modal);
        sec("Hoofdscherm", "Home screen");
        tile(tr("Tegelindeling", "Tile layout"),   tr("hoofdscherm en dimscherm", "home and dim screen"), open_layout_editor);
        tile_st(tr("Animaties", "Animations"),        tr("effecten & feest", "effects & party"),           open_anim_modal, settings.anim_enabled ? 1 : 0);
        break;
    case SG_APPS: {
        sec("Winkel", "Store");
        static char mp_sub[48];
        int mp_upd = app_updates_get(NULL, 0);
        if (mp_upd > 0)
            snprintf(mp_sub, sizeof mp_sub, tr("%d app-update(s) beschikbaar", "%d app update(s) available"), mp_upd);
        else
            snprintf(mp_sub, sizeof mp_sub, "%s", tr("integraties installeren", "install integrations"));
        tile_upd(tr("Marktplaats", "Marketplace"), mp_sub, open_marketplace, upd_apps());
        sec("Informatie", "Information");
        tile_st(tr("Agenda", "Calendar"),       tr("HA + iCal-afspraken", "HA + iCal events"),             open_calendar_modal, settings.calendar_enabled ? 1 : 0);
        tile(tr("Nieuwslezer", "Newsreader"),tr("RSS-koppenticker", "RSS headlines ticker"),            open_news_modal);
        tile(tr("Weer", "Weather"),          tr("weer op dimscherm", "weather on dim"),                 open_weather_modal);
        tile(tr("Afval", "Waste"),           tr("ophaalmeldingen", "pickup alerts"),                    open_waste_modal);
        if (cs_installed())
            tile(tr("Klok Studio", "Clock Studio"), tr("wijzerplaten", "clock faces"),           on_clockstudio_open);
        sec("Berichten", "Messages");
        tile_st(tr("Meldingen", "Notifications"), tr("grote meldingen van buiten", "notifications from outside"), open_notify_modal, settings.notify_enabled ? 1 : 0);
        tile_st("Telegram",                     tr("bot & meldingen", "bot & alerts"),                     open_telegram_modal, settings.telegram_enabled ? 1 : 0);
        sec("Geinstalleerd via Marktplaats", "Installed from Marketplace");
        if (tile_slots_integration_by_id("crypto") != NULL)
            tile("Crypto",                   tr("kies munten", "pick coins"),                           open_crypto_picker);
        break;
    }
    case SG_SMART:
        sec("Hubs & bridges", "Hubs & bridges");
        tile_st("Home Assistant",               tr("host, token, entiteiten", "host, token, entities"),    open_ha_entities_modal, settings.enable_ha ? 1 : 0);
        tile_st("Domoticz",                     tr("licht & zonwering", "lights & blinds"),                open_domoticz, settings.enable_domoticz ? 1 : 0);
        tile_st("Homey",                        tr("adres & API-sleutel", "address & API key"),            open_homey, settings.enable_homey ? 1 : 0);
        tile_st("Philips Hue",                  tr("bridge koppelen & lampen", "bridge pairing & lights"), open_hue, settings.hue_enabled ? 1 : 0);
        sec("Protocollen & sensoren", "Protocols & sensors");
        tile_st("MQTT",                         tr("broker + topics", "broker + topics"),                  open_mqtt_modal, settings.mqtt_enabled ? 1 : 0);
        tile("Z-Wave",                       tr("stekkers en meteradapter", "plugs and meter adapter"),            open_zwave);
        tile(tr("Camera's", "Cameras"),      tr("tot 4 camera's", "up to 4 cameras"),                      open_cameras_modal);
        if (blesens_available())     /* ReToon on a Toon 2: the combo chip's Bluetooth */
            tile(tr("Bluetooth-sensoren", "Bluetooth sensors"), tr("temperatuur & knoppen", "temperature & buttons"), open_ble);
        tile(tr("Stekkers", "Sockets"),       tr("HomeWizard, tot 4", "HomeWizard, up to 4"),            open_stekkers_modal);
        tile_st(tr("Ventilatie", "Ventilation"), tr("Itho en Homey", "Itho and Homey"),                  open_ventilatie_modal, (settings.enable_vent || settings.vent_homey) ? 1 : 0);
        break;
    case SG_SYSTEM:
        sec("Deze Toon", "This Toon");
        {
            char rlat[32];
            int n = upd_count_system(rlat, sizeof rlat);
            tile_upd(tr("Info en updates", "Info and updates"), n ? tr("update staat klaar", "an update is ready") : tr("versie, netwerk, logs", "version, network, logs"),
                     open_info_modal, n);
        }
        tile(tr("Stijl en systeem", "Style and system"),
             tr("scherm en software", "screen and software"),                         open_uimode_modal);
        tile(tr("Herstarten", "Restart"), tr("scherm of Toon", "screen or Toon"),      open_restart_confirm);
        sec("Netwerk & toegang", "Network & access");
        wifi_tile_build();
        tile(tr("Webtoegang", "Web Access"), tr("bediening via browser", "remote via browser"),         open_web_modal);
        tile_st(tr("Pincode", "PIN code"),      tr("wijzigingen vergrendelen", "lock changes"),            open_pin_settings_modal, settings.pin_enabled ? 1 : 0);
        tile_st(tr("VNC", "VNC"),               tr("scherm op afstand", "remote screen"),                  open_vnc_modal, settings.vnc_enabled ? 1 : 0);
        sec("Andere Toons", "Other Toons");
        tile_st(tr("Clientmodus", "Client mode"), tr("een master-Toon spiegelen", "mirror a master Toon"), open_client_modal, settings.client_mode ? 1 : 0);
        tile_st(tr("Ketel via Toon", "Boiler via Toon"), tr("ketel aan andere Toon", "boiler on another Toon"), open_boiler_remote_modal, boiler_remote_enabled() ? 1 : 0);
        if (sound_available()) {     /* ReToon only: stock has no sound */
            sec("Apparaat", "Device");
            tile_st(tr("Geluid", "Sound"),      tr("berichten, deurbel", "messages, doorbell"),            open_sound_modal, settings.sound_enabled ? 1 : 0);
        }
        break;
    }
}

static const char * group_name(int g) {
    switch (g) {
    case SG_HEATING: return tr("Thermostaat\n& energie", "Thermostat\n& energy");   /* two lines, the break before "&" */
    case SG_DISPLAY: return tr("Weergave", "Appearance");
    case SG_APPS:    return "Apps";
    case SG_SMART:   return "Smart home";
    default:         return tr("Systeem", "System");
    }
}
static const char * group_symbol(int g) {
    switch (g) {
    case SG_HEATING: return LV_SYMBOL_CHARGE;
    case SG_DISPLAY: return LV_SYMBOL_EYE_OPEN;
    case SG_APPS:    return LV_SYMBOL_DOWNLOAD;
    case SG_SMART:   return LV_SYMBOL_HOME;
    default:         return LV_SYMBOL_SETTINGS;
    }
}

/* Colours for the grid: the sidebar (open group highlighted), the headings and the tiles.
 * Also called from settings_apply_theme() when light mode flips while the grid is shown. */
void settings_grid_retheme(void) {
    if (!scr_root) return;
    lv_obj_set_style_bg_color(scr_root, lv_color_hex(THEME_BG), 0);
    if (s_title_lbl) lv_obj_set_style_text_color(s_title_lbl, lv_color_hex(THEME_TEXT_HI), 0);
    if (s_close_btn) {
        lv_obj_set_style_bg_color(s_close_btn, lv_color_hex(THEME_BTN_BG), 0);
        if (lv_obj_get_child_cnt(s_close_btn) > 0)
            lv_obj_set_style_text_color(lv_obj_get_child(s_close_btn, 0), lv_color_hex(THEME_TEXT_HI), 0);
    }
    if (s_divider) lv_obj_set_style_bg_color(s_divider, lv_color_hex(THEME_BORDER), 0);
    for (int g = 0; g < SG_N; g++) {
        lv_obj_t * b = s_side_btn[g];
        if (!b) continue;
        lv_obj_set_style_bg_color(b, lv_color_hex(g == s_group ? THEME_BTN_ACCENT : THEME_CARD_BG), 0);
        lv_obj_set_style_border_width(b, 2, 0);          /* never changes: the content must not shift */
        lv_obj_set_style_border_color(b, lv_color_hex(g == s_group ? THEME_ACCENT_BLUE : THEME_CARD_BG), 0);
        for (uint32_t ci = 0; ci < lv_obj_get_child_cnt(b); ci++)
            lv_obj_set_style_text_color(lv_obj_get_child(b, ci), lv_color_hex(THEME_TEXT_HI), 0);
    }
    if (!scr_tiles_cont) return;
    uint32_t n = lv_obj_get_child_cnt(scr_tiles_cont);
    for (uint32_t i = 0; i < n; i++) {
        lv_obj_t * o = lv_obj_get_child(scr_tiles_cont, i);
        if (lv_obj_check_type(o, &lv_label_class)) {            /* heading */
            lv_obj_set_style_text_color(o, lv_color_hex(THEME_TEXT_DIM), 0);
            continue;
        }
        lv_obj_set_style_bg_color(o, lv_color_hex(THEME_CARD_BG), 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(THEME_BTN_BG), LV_STATE_PRESSED);
        if (lv_obj_get_child_cnt(o) > 1) {
            lv_obj_set_style_text_color(lv_obj_get_child(o, 0), lv_color_hex(THEME_TEXT_HI), 0);
            lv_obj_set_style_text_color(lv_obj_get_child(o, 1),     /* a caption that warns stays orange */
                                        lv_color_hex(lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1) ? UI_AMBER : THEME_TEXT_DIM), 0);
        }
        if (lv_obj_get_child_cnt(o) > 2 && lv_obj_check_type(lv_obj_get_child(o, 2), &lv_label_class)) {   /* state marker, not a red number */
            ui_state_marker_retheme(lv_obj_get_child(o, 2));
        }
    }
}

/* Rebuild the pane of the open group (the on / off markers) after a window closed; keeps the scroll. */
static void select_group(int g);
static void settings_grid_refresh_async(void * u) {
    (void)u;
    if (!scr_tiles_cont || !lv_obj_is_valid(scr_tiles_cont)) return;
    lv_coord_t sy = lv_obj_get_scroll_y(scr_tiles_cont);
    select_group(s_group);
    lv_obj_scroll_to_y(scr_tiles_cont, sy, LV_ANIM_OFF);
}

/* Open a group: refill the pane and highlight its sidebar button. */
static void select_group(int g) {
    s_group = g;
    if (!scr_tiles_cont) return;
    lv_obj_clean(scr_tiles_cont);
#ifdef SIM
    g_sim_ntiles = 0;
#endif
    /* As many columns as fit tiles of at least SETT_TILE_MIN_W design px (3 on both panels):
     * a fixed 4 on the Toon 2 made its tiles narrower than the Toon 1's and cut titles off. */
    L.gap  = SX(12);
    L.cols = (s_pane_w + L.gap) / (SX(SETT_TILE_MIN_W) + L.gap);
    if (L.cols < 1) L.cols = 1;
    L.tw   = (s_pane_w - L.gap * (L.cols - 1)) / L.cols;
    L.th   = SY(88);
    L.headh = SY(SETT_HEAD_H);
    L.col = 0; L.y = 0; L.head = NULL;
    fill_group(g);
    { char rlat[32]; ui_count_badge_set(s_side_badge[SG_SYSTEM], upd_count_system(rlat, sizeof rlat)); }
    ui_count_badge_set(s_side_badge[SG_APPS], upd_apps());
    upd_state(s_upd_shown, sizeof s_upd_shown);
    lv_obj_scroll_to_y(scr_tiles_cont, 0, LV_ANIM_OFF);
    settings_grid_retheme();
}

void settings_updates_refresh(void) {
    char now[sizeof s_upd_shown];
    if (!scr_tiles_cont) return;
    upd_state(now, sizeof now);
    if (strcmp(now, s_upd_shown)) lv_async_call(settings_grid_refresh_async, NULL);
}
/* Settings on screen (again): back from the Marketplace, or a release was found in the meantime. */
static void on_settings_shown(lv_event_t * e) { if (lv_event_get_target(e) == scr_root) settings_updates_refresh(); }

static void on_group(lv_event_t * e) {
    select_group((int)(intptr_t)lv_event_get_user_data(e));
}

static void on_settings_delete(lv_event_t * e) {
    if (lv_event_get_target(e) != scr_root) return;
    scr_root = NULL;
    scr_tiles_cont = NULL;
    s_divider = NULL;
    s_title_lbl = NULL;
    s_close_btn = NULL;
    for (int g = 0; g < SG_N; g++) s_side_btn[g] = s_side_badge[g] = NULL;
}

lv_obj_t * screen_settings_create(void) {
    if (scr_root && scr_light_mode == THEME_KEY) return scr_root;
    if (scr_root) {
        lv_obj_del(scr_root);
        scr_root = NULL;
        scr_tiles_cont = NULL;
    }
    scr_light_mode = THEME_KEY;

    /* The page frame (title left, X top right) is ui_page, like the other full screens. */
    ui_page_t pg = ui_page_create(tr("Instellingen", "Settings"), 0);
    scr_root     = pg.root;
    lv_obj_add_event_cb(scr_root, on_settings_delete, LV_EVENT_DELETE, NULL);
    lv_obj_add_event_cb(scr_root, on_settings_shown, LV_EVENT_SCREEN_LOAD_START, NULL);
    s_title_lbl  = pg.title;
    s_close_btn  = pg.close;

    /* Sidebar: four groups from the top, System pinned to the bottom with a gap above it. */
    const int side_x = SX(16), side_w = SX(220), btn_h = SY(72), step = SY(84), top = SY(92);
    /* The first button lines up with the first tile row, which sits one heading row below the
     * top of the pane (every group starts with a heading); the divider still starts at `top`. */
    const int side_top = top + SY(SETT_HEAD_H);
    for (int g = 0; g < SG_N; g++) {
        int y = (g == SG_SYSTEM) ? DISP_VER - SY(16) - btn_h : side_top + g * step;
        lv_obj_t * b = lv_btn_create(scr_root);
        s_side_btn[g] = b;
        lv_obj_set_size(b, side_w, btn_h);
        lv_obj_set_pos(b, side_x, y);
        lv_obj_set_style_radius(b, 12, 0);
        lv_obj_add_event_cb(b, on_group, LV_EVENT_CLICKED, (void *)(intptr_t)g);
        /* Always a 2 px border (same colour as the card when the group is not open) so the content
         * never shifts when the open group changes. The symbol sits in a column of fixed width and
         * the name in its own label, so every name starts at the same x whatever the symbol's width. */
        lv_obj_set_style_border_width(b, 2, 0);
        const int sym_w = SX(34);
        lv_obj_t * sl = lv_label_create(b);
        lv_obj_set_style_text_font(sl, SF(22), 0);
        lv_obj_set_width(sl, sym_w);
        lv_label_set_text(sl, group_symbol(g));
        lv_obj_align(sl, LV_ALIGN_LEFT_MID, -SX(6), 0);   /* a bit into the padding: closer to the edge */
        lv_obj_t * l = lv_label_create(b);
        lv_obj_set_style_text_font(l, SF(22), 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);   /* "Thermostaat & energie" takes two lines */
        lv_obj_set_width(l, side_w - SX(24) - sym_w);
        lv_label_set_text(l, group_name(g));
        lv_obj_align(l, LV_ALIGN_LEFT_MID, sym_w, 0);
        s_side_badge[g] = ui_count_badge(scr_root);
        lv_obj_set_pos(s_side_badge[g], side_x + side_w - 26, y + 6);
    }

    /* Thin divider between the sidebar and the pane */
    s_divider = lv_obj_create(scr_root);
    lv_obj_remove_style_all(s_divider);
    lv_obj_set_pos(s_divider, SX(250), top);
    lv_obj_set_size(s_divider, 2, DISP_VER - top - SY(12));
    lv_obj_set_style_bg_opa(s_divider, LV_OPA_COVER, 0);

    /* The pane: scrolls only when a group is taller than the screen (e.g. many installed apps) */
    int pane_x = SX(266);
    scr_tiles_cont = lv_obj_create(scr_root);
    lv_obj_set_pos(scr_tiles_cont, pane_x, top);
    s_pane_w = DISP_HOR - pane_x - SX(14);
    lv_obj_set_size(scr_tiles_cont, s_pane_w, DISP_VER - top - SY(8));
    lv_obj_set_style_bg_opa(scr_tiles_cont, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(scr_tiles_cont, 0, 0);
    lv_obj_set_style_radius(scr_tiles_cont, 0, 0);
    lv_obj_set_style_pad_all(scr_tiles_cont, 0, 0);
    lv_obj_set_style_pad_bottom(scr_tiles_cont, SY(24), 0);
    lv_obj_add_flag(scr_tiles_cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(scr_tiles_cont, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(scr_tiles_cont, LV_SCROLLBAR_MODE_AUTO);

#ifdef SIM
    if (getenv("SIM_SETTINGS_GROUP")) {          /* sim: open this group (0..4), for the layout check */
        int g = atoi(getenv("SIM_SETTINGS_GROUP"));
        if (g >= 0 && g < SG_N) s_group = g;
    }
#endif
    select_group(s_group);
    return scr_root;
}

#ifdef SIM
lv_obj_t * screen_settings_sim_badge(int apps) { return s_side_badge[apps ? SG_APPS : SG_SYSTEM]; }
/* Sim: open a settings modal directly ("smodal:<name>" argument). */
void screen_settings_sim_modal(const char * which) {
    if (!strcmp(which, "venthomey"))    open_vent_homey_modal(NULL);
    else if (!strcmp(which, "anim"))    open_anim_modal(NULL);
    else if (!strncmp(which, "waste", 5)) {            /* Afval: wasteics, wastecity, wasteown, wastefile, wastenone, wastenote, wastemissing, wastepick, wastebins */
        extern void settings_waste_sim_tab(int);
        extern void settings_waste_sim_picker(void);
        extern void settings_waste_sim_demo_list(void);
        const char * v = which + 5;
        settings_waste_sim_demo_list();
        const char * plug = !strcmp(v, "ics") ? "3" : !strcmp(v, "city") ? "10" : !strcmp(v, "own") ? "0" : !strcmp(v, "file") ? "9" : "33";
        snprintf(settings.waste_plugin, sizeof settings.waste_plugin, "%s", plug);
        if (!strcmp(v, "own")) snprintf(settings.waste_ics_url, sizeof settings.waste_ics_url, "https://afval.example.org/kalender.ics");
        if (!strcmp(v, "none")) { extern int waste_prov_parse(const char *); waste_prov_parse(""); }
        if (!strcmp(v, "load")) { extern int waste_prov_parse(const char *); extern void waste_prov_test_busy(int); waste_prov_parse(""); waste_prov_test_busy(1); }
        g_dim_blocks[DB_WASTE].visible = strcmp(v, "missing") != 0;
        open_waste_modal(NULL);
        if (!strcmp(v, "note") || !strcmp(v, "missing")) settings_waste_sim_tab(2);
        if (!strncmp(v, "bins", 4)) settings_waste_sim_tab(1);      /* wastebins; SIM_WASTE_LONG=1 for the long names */
        if (!strcmp(v, "pick") || !strcmp(v, "pickother")) settings_waste_sim_picker();
        if (!strcmp(v, "pickother")) { extern void settings_waste_sim_filter(int); settings_waste_sim_filter(3); }
    }
    else if (!strcmp(which, "wifiqr"))  screen_settings_open_wifiqr_modal();
    else if (!strcmp(which, "calendar")) open_calendar_modal(NULL);
    else if (!strcmp(which, "cameras")) open_cameras_modal(NULL);
    else if (!strcmp(which, "stekkers")) open_stekkers_modal(NULL);
    else if (!strcmp(which, "ventilatie")) open_ventilatie_modal(NULL);
    else if (!strcmp(which, "water"))   open_water_modal(NULL);
    else if (!strcmp(which, "zon"))     open_zon_modal(NULL);
    else if (!strcmp(which, "notify"))  open_notify_modal(NULL);
    else if (!strcmp(which, "sound"))   open_sound_modal(NULL);
    else if (!strcmp(which, "soundtest")) { open_sound_modal(NULL); on_snd_test(NULL); }
    else if (!strncmp(which, "telegram", 8)) {      /* telegram<tab>: 0 Bot, 1 Chats, 2 Meldingen */
        extern int telegram_start(void);
        extern void settings_telegram_sim_tab(int);
        settings.telegram_enabled = 1;               /* shown switched on, not dimmed */
        telegram_start();                            /* loads the chats file of TOONUI_DATA_DIR */
        open_telegram_modal(NULL);
        settings_telegram_sim_tab(atoi(which + 8));
    }
    else if (!strcmp(which, "ketel"))        open_ketel_modal_tab(0);     /* tab Verbinding */
    else if (!strcmp(which, "ketelregeling")) open_ketel_modal_tab(1);
    else if (!strcmp(which, "ketelcomfort"))  open_ketel_modal_tab(2);
    else if (!strcmp(which, "ketelvraag")) {   /* Regeling with the question open: a tap on the other boiler type */
        open_ketel_modal_tab(1);
        lv_obj_t * m = settings_heat_sim_obj(0);
        ui_form_modes_set(m, toon_state.boiler_type == 1 ? 0 : 1);
        lv_event_send(m, LV_EVENT_VALUE_CHANGED, NULL);
    }
    else if (!strcmp(which, "client"))      open_client_modal(NULL);
    else if (!strcmp(which, "clientapply")) on_client_apply(NULL);   /* "Toepassen" in that window */
    else if (!strcmp(which, "caladd"))  { open_calendar_modal(NULL); open_cal_add_modal(NULL); }
    else if (!strcmp(which, "caledit")) { open_calendar_modal(NULL); open_cal_edit_modal(1); }
    else if (!strcmp(which, "caledit0")) { open_calendar_modal(NULL); open_cal_edit_modal(0); }
    else if (!strncmp(which, "formgrid", 8)) { ui_form_gallery(modal_open("formgrid", 0)); ui_form_gallery_tab(which[8] ? which[8] - '0' : 0); }
    else if (!strcmp(which, "calnote")) { open_calendar_modal(NULL); settings_calendar_sim_tab(1); }
    else if (!strcmp(which, "caldel"))  { open_calendar_modal(NULL); settings_calendar_sim_confirm_remove(1); }
    else if (!strcmp(which, "info"))       open_info_modal(NULL);
    else if (!strcmp(which, "infologs"))   { open_info_modal(NULL); settings_info_sim_click(101); }
    else if (!strcmp(which, "infologswis")) { open_info_modal(NULL); settings_info_sim_click(101); settings_info_sim_click(113); }
    else if (!strcmp(which, "infodev"))    { open_info_modal(NULL); settings_info_sim_click(102); }
    else if (!strcmp(which, "infodevon"))  { open_info_modal(NULL); settings_info_sim_click(102); if (!settings.dev_enabled) settings_info_sim_toggle(5); }
    else if (!strncmp(which, "klok", 4))   cs_sim_open(which + 4);   /* Klok Studio: "" | dim | kleuren | titel | titeluit | groottes | vraag */
    else if (!strcmp(which, "uimode"))     open_uimode_modal(NULL);
    else if (!strcmp(which, "uimodeqt"))   { open_uimode_modal(NULL); uimode_dialog_open(UIM_QTGUI); }
    else if (!strcmp(which, "uimodertninfo")) { open_uimode_modal(NULL); uimode_retoon_info_open(); }
    else if (!strcmp(which, "uimodertn"))  { open_uimode_modal(NULL); uimode_dialog_open(UIM_TO_RETOON); }
    else if (!strcmp(which, "uimodertnyes")) {        /* and "Ja": SIM_RETOON_NOBOOT=3|4 for the refusals */
        open_uimode_modal(NULL); uimode_dialog_open(UIM_TO_RETOON); on_uimode_confirm_yes(NULL);
    }
    else if (!strcmp(which, "uimodeback")) { open_uimode_modal(NULL); uimode_dialog_open(UIM_BACK_TO_RETOON); }
}
/* Sim: click the settings tile with this title ("stile:<title>"). Opens the group that has it. */
int screen_settings_sim_tile(const char * title) {
    int orig = s_group;
    for (int k = 0; k < SG_N; k++) {
        int g = (orig + k) % SG_N;               /* the open group first */
        if (k > 0) select_group(g);
        for (int i = g_sim_ntiles - 1; i >= 0; i--)
            if (!strcasecmp(g_sim_tiles[i].title, title) && g_sim_tiles[i].obj && lv_obj_is_valid(g_sim_tiles[i].obj)) {
                lv_event_send(g_sim_tiles[i].obj, LV_EVENT_CLICKED, NULL);
                return 0;
            }
    }
    if (s_group != orig) select_group(orig);
    return -1;
}
/* Sim hooks for `settingstest`: the pane, the sidebar buttons and the open group. */
lv_obj_t * screen_settings_sim_pane(void) { return scr_tiles_cont; }
lv_obj_t * screen_settings_sim_side_btn(int g) { return (g >= 0 && g < SG_N) ? s_side_btn[g] : NULL; }
int        screen_settings_sim_group(void) { return s_group; }
int        screen_settings_sim_ngroups(void) { return SG_N; }
/* navtest: the tiles of the open group, and opening a group */
int          screen_settings_sim_ntiles(void) { return g_sim_ntiles; }
const char * screen_settings_sim_tile_title(int i) { return (i >= 0 && i < g_sim_ntiles) ? g_sim_tiles[i].title : NULL; }
void         screen_settings_sim_select(int g) { if (g >= 0 && g < SG_N) select_group(g); }
void         screen_settings_sim_clean_stop(void) { clean_finish(); }   /* Schoonmaken's 30 s lock, at once */
#endif
