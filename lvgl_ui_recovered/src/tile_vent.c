/* tile_vent.c - see tile_vent.h. The build, refresh, buttons and fan animation moved
 * unchanged out of screen_home.c (#104, step 2). */
#include "tile_vent.h"
#include "home_internal.h"
#include "screens.h"
#include "wxblock.h"
#include "flame_anim.h"
#include "ui_lazy.h"
#include "i18n.h"
#include "display.h"   /* SX()/SY() scaling for Toon 1 (800x480) vs Toon 2 (1024x600) */
#include "video.h"
#include "inbox.h"
#include "boxtalk.h"
#include "thermostat.h"
#include "icons.h"
#include "homewizard.h"
#include "energy.h"
#include "meteradapter.h"
#include "settings.h"
#include "weather.h"
#include "wastecollection.h"
#include "ventilation.h"
#include "homeassistant.h"
#include "client_link.h"
#include "news.h"
#include "calendar.h"
#include "packages.h"
#include "tile_slots.h"
#include "tile_ext.h"
#include "tile_wifiqr.h"
#include "tile_water.h"
#include "tile_energy.h"
#include "tile_family.h"
#include "radar_view.h"
#include "homey_parse.h"   /* hy_fold_text */
#include "layout.h"
#include "clock_studio.h"
#include "tile_flows.h"
#include "tile_dial.h"
#include "vent_homey.h"
#include "energy_prices.h"
#include "update_check.h"
#include "pin_modal.h"
#include "update_modal.h"
#include "app_updates.h"
#include "efanlamp.h"
#include "domoticz.h"
#include "homey.h"
#include "tile_lights.h"
#include "hue.h"
#include "templogger.h"
#include "blesens.h"
#include "screen_chart_24h.h"
#include "plugin_loader.h"
#include "theme.h"
#include "buienradar_rain.h"
#include "rain_graph.h"
#include "screen_zwave.h"
#include "retoon_hvac_ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include <unistd.h>

static lv_obj_t * tile;
static lv_obj_t * title;
static lv_obj_t * lbl_boiler_state;      /* mode line (top right); the slot's main label */
static lv_obj_t * lbl_boiler_pressure;   /* % / rpm / source line; the slot's sub label */
static lv_obj_t * vent_fan_img = NULL;
/* Ventilation tile too narrow for two 60 px buttons side by side (a Toon 1
 * tile): buttons as wide as fits, no fan icon (the % / rpm line stays). */ 
static int vent_narrow = 0;
static lv_obj_t * lbl_vent_offline = NULL;
static int        vent_anim_period_ms = -1;

/* The remaining corner buttons send virtual-remote commands directly.
 * user_data is a literal C string (low/high/auto). The async send keeps
 * the LVGL event loop snappy — the HTTP roundtrip used to block ~1 s. */
static void on_vent_mode(lv_event_t * e) {
    const char * cmd = (const char *)lv_event_get_user_data(e);
    /* via Homey the Auto button is "Uit" ("auto" itself = cancel a timer) */
    if (cmd && !strcmp(cmd, "auto") && vent_homey_active()) cmd = "off";
    if (cmd) {
        vent_send_vremote_async(cmd);
    }
}

/* Low/High are back as discrete corner buttons; the switch flip-flopped
 * on each refresh when sync'd to fan_info, and "Auto" / "Timer" don't map
 * onto a 2-position toggle anyway. The buttons reuse on_vent_mode with
 * cmd="low" / "high". */

/* Timer button cycles 10 → 20 → 30 → off and updates its own label.
 * "off" maps to vremotecmd=auto (the most natural resting state). */
static lv_obj_t * vent_timer_lbl = NULL;
/* Vent preset buttons — refs kept so refresh_cb can highlight the one that
 * matches vent_state.fan_info (white outline = currently active preset). */
static lv_obj_t * vent_btn_low   = NULL;
static lv_obj_t * vent_btn_high  = NULL;
static lv_obj_t * vent_btn_auto  = NULL;
static lv_obj_t * vent_btn_timer = NULL;
static int        vent_timer_step = 0;
static void on_vent_timer(lv_event_t * e) {
    (void)e;
    vent_timer_step = (vent_timer_step + 1) & 3;
    const char * cmd; const char * label;
    switch (vent_timer_step) {
        case 1:  cmd = "timer1"; label = "10m"; break;
        case 2:  cmd = "timer2"; label = "20m"; break;
        case 3:  cmd = "timer3"; label = "30m"; break;
        default: cmd = "auto";   label = tr("Timer", "Timer"); vent_timer_step = 0; break;
    }
    if (vent_timer_lbl) ui_label_set_text(vent_timer_lbl, label);
    vent_send_vremote_async(cmd);
}

/* Apply rotation animation directly to the fan image. TRUE_COLOR_ALPHA
 * format rotates fine via lv_img_set_angle. */
static void vent_fan_anim_cb(void * obj, int32_t v) {
    lv_img_set_angle((lv_obj_t *)obj, v);
}
static void vent_apply_fan_anim(int rpm) {
    if (!vent_fan_img) return;
    /* Drive the spin off rpm — the only signal that's actually physical on
       this unit. Itho's ExhFanSpeed (%) is broken (Error:16, stuck at 0 in
       High) AND its "Low" button can produce higher rpm than "High", so
       any percentage-derived rate gives the wrong visual.

       Park the icon below 50 rpm (fan off / coasting down). */
    if (rpm < 50) {
        if (vent_anim_period_ms == 0) return;
        vent_anim_period_ms = 0;
        lv_anim_del(vent_fan_img, NULL);
        return;
    }
    /* Linear rpm → ms/turn mapped onto this CVE's REAL rpm band so the spin
       visibly tracks Low→High. After the 2026-06-15 remote fix the band is
       ~1150 rpm (low/idle) → ~2700 rpm (high) → ~2900 (boost). The old
       3500-rpm curve only reached ~800 ms at high (not obviously fast); this
       steeper curve (~1.3 ms/rpm) gives:
         ~1150 rpm → ~2.4 s/turn — slow
         ~1800 rpm → ~1.6 s/turn — medium
         ~2700 rpm → ~0.4 s/turn — fast blur */
    int period = 2600 - (rpm - 1000) * 13 / 10;
    if (period < 280)  period = 280;
    if (period > 2600) period = 2600;
    /* Hysteresis: rpm jitters a little from poll to poll. Without this every poll
       would lv_anim_del + restart the spin, snapping the icon back to 0°
       (visible glitch — that's what "spinner acting weird" actually was). */
    if (abs(period - vent_anim_period_ms) < 100) return;
    vent_anim_period_ms = period;
    lv_anim_del(vent_fan_img, NULL);
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, vent_fan_img);
    lv_anim_set_exec_cb(&a, vent_fan_anim_cb);
    lv_anim_set_values(&a, 0, 3600);
    lv_anim_set_time(&a, period);
    lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
    lv_anim_start(&a);
}

/* Layout (mockup V2, #vent-tile): no title; a small fan with the mode word as the header, the
 * speed % big under it with the rpm below, and (from 3x2 / 2x3 up) four grey buttons where only
 * the active preset is blue with a white border, like the thermostat's preset row. A 2x2 tile
 * has no buttons (a tap opens the remote). A narrow tile (2 columns) stacks the buttons 2x2. */
static lv_obj_t * lbl_vent_val = NULL;     /* the speed %, big (or the Homey watts) */
static int vent_short = 0;                 /* 2 rows: header + buttons only */
static int vent_has_btns = 1;
static int vent_cw = 0;                    /* content width of the tile */
static lv_align_t pres_align = LV_ALIGN_CENTER; static int pres_x = 0, pres_y = 0;
static lv_align_t val_align  = LV_ALIGN_CENTER; static int val_x  = 0, val_y  = 0;

/* The layout numbers below are Toon 1 (800x480) pixels; scale them for Toon 2 (1024x600). */
#define T1X(x) ((lv_coord_t)(((int)(x) * DISP_HOR) / 800))
#define T1Y(y) ((lv_coord_t)(((int)(y) * DISP_VER) / 480))
static uint32_t vent_hi_col(void)  { return settings.home_light_mode ? 0x223344 : 0xffffff; }
static uint32_t vent_dim_col(void) { return settings.home_light_mode ? 0x2b4f6e : 0x88aabb; }

void vt_tile_build(lv_obj_t * t, lv_obj_t * title_lbl, lv_obj_t ** state_out, lv_obj_t ** line_out) {
    tile = t;
    title = title_lbl;
    lv_obj_update_layout(t);
    int cw = lv_obj_get_content_width(t), ch = lv_obj_get_content_height(t);
    vent_cw = cw;
    vent_narrow = cw < T1X(140);                 /* 2 columns (T1X/T1Y: the numbers are Toon 1 pixels; Toon 2 is 1.28x / 1.25x bigger) */
    vent_short   = ch < T1Y(110);                /* 2 rows */
    vent_has_btns = !(vent_narrow && vent_short);
    if (title_lbl) ui_obj_add_flag(title_lbl, LV_OBJ_FLAG_HIDDEN);   /* shown again when the tile is offline / an app owns it */

    /* header: fan (one colour, like the selected button) + the mode word */
    vent_fan_img = lv_img_create(t);
    ui_img_set_src(vent_fan_img, &icon_fan);
    lv_img_set_pivot(vent_fan_img, 40, 40);
    lv_img_set_zoom(vent_fan_img, T1X(64));        /* 80 px icon -> 20 px (26 on Toon 2) */
    ui_obj_set_style_img_recolor(vent_fan_img, lv_color_hex(theme_is_colorful() ? 0xffffff : 0x3377cc), 0);   /* blue on blue is lost in Kleurrijk */
    ui_obj_set_style_img_recolor_opa(vent_fan_img, 255, 0);
    ui_obj_align(vent_fan_img, LV_ALIGN_TOP_LEFT, T1X(10) - 40, T1Y(11) - 40);   /* the 80 px box centred on (10, 11) */
    ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_EVENT_BUBBLE);

    lbl_boiler_state = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_boiler_state, lv_color_hex(vent_hi_col()), 0);
    ui_obj_set_style_text_font(lbl_boiler_state, SF(18), 0);
    ui_label_set_text(lbl_boiler_state, "--");
    ui_obj_align(lbl_boiler_state, LV_ALIGN_TOP_LEFT, T1X(28), 0);

    /* buttons: a row of four, or 2x2 in a narrow tile; none on 2x2 */
    int btn_top = ch;                              /* y of the top edge of the buttons */
    if (vent_has_btns) {
        struct { const char * cmd; lv_event_cb_t cb; } btn[] = {
            { "low",  on_vent_mode  },
            { "high", on_vent_mode  },
            { "auto", on_vent_mode  },
            { NULL,   on_vent_timer },
        };
        const int gap = T1X(6);
        int bh = T1Y(vent_narrow ? 30 : (vent_short ? 30 : 32));
        int bw = vent_narrow ? (cw - gap) / 2 : (cw - 3 * gap) / 4;
        btn_top = vent_narrow ? ch - 2 * bh - gap : ch - bh;
        for (int i = 0; i < 4; i++) {
            lv_obj_t * b = lv_btn_create(t);
            lv_obj_set_size(b, bw, bh);
            int x, y;
            if (vent_narrow) { x = (i % 2) * (bw + gap); y = (i / 2 == 0) ? -(bh + gap) : 0; }
            else             { x = i * (bw + gap);      y = 0; }
            ui_obj_align(b, LV_ALIGN_BOTTOM_LEFT, x, y);
            ui_obj_set_style_bg_color(b, lv_color_hex(home_idle_btn_bg()), 0);
            lv_obj_set_style_radius(b, 8, 0);
            ui_obj_set_style_border_color(b, lv_color_hex(settings.home_light_mode ? 0x1e2838 : 0xffffff), 0);
            ui_obj_set_style_border_width(b, 0, 0);
            lv_obj_add_event_cb(b, btn[i].cb, LV_EVENT_CLICKED,
                                (void *)(intptr_t)(uintptr_t)btn[i].cmd);
            lv_obj_t * bl = lv_label_create(b);
            ui_obj_set_style_text_color(bl, lv_color_hex(vent_dim_col()), 0);
            ui_obj_set_style_text_font(bl, bw < 46 ? SF(12) : SF(14), 0);
            const char * disp;
            if      (i == 0) disp = tr("Laag",  "Low");
            else if (i == 1) disp = tr("Hoog",  "High");
            else if (i == 2) disp = tr("Auto",  "Auto");
            else             disp = tr("Timer", "Timer");
            ui_label_set_text(bl, disp);
            lv_obj_center(bl);
            if (btn[i].cb == on_vent_timer) { vent_timer_lbl = bl; vent_btn_timer = b; }
            else if (i == 0) vent_btn_low  = b;
            else if (i == 1) vent_btn_high = b;
            else if (i == 2) vent_btn_auto = b;
        }
    }

    /* speed % and rpm */
    lbl_vent_val = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_vent_val, lv_color_hex(vent_hi_col()), 0);
    lv_obj_set_style_text_align(lbl_vent_val, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_vent_val, "--");

    lbl_boiler_pressure = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_boiler_pressure, lv_color_hex(vent_dim_col()), 0);
    ui_obj_set_style_text_font(lbl_boiler_pressure, vent_narrow ? SF(12) : SF(14), 0);
    lv_obj_set_style_text_align(lbl_boiler_pressure, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_boiler_pressure, "");

    if (vent_short && !vent_narrow) {
        /* 3x2 / 4x2: the value sits in the header, right-aligned; the rpm goes behind it on 4x2 */
        ui_obj_set_style_text_font(lbl_vent_val, SF(18), 0);
        val_align = LV_ALIGN_TOP_RIGHT; val_x = 0; val_y = 0;
        ui_obj_align(lbl_vent_val, val_align, val_x, val_y);
        ui_obj_add_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);
        pres_align = LV_ALIGN_BOTTOM_MID; pres_x = 0; pres_y = -10;
    } else {
        /* the free zone between the header and the buttons: % and rpm centred in it */
        int y0 = T1Y(30), y1 = btn_top - T1Y(6);
        if (y1 < y0 + T1Y(30)) y1 = y0 + T1Y(30);
        int avail = y1 - y0, cap = vent_narrow ? 36 : 48, px = 22;
        static const int tbl[] = { 48, 36, 28, 24, 22 };
        for (unsigned i = 0; i < sizeof tbl / sizeof tbl[0]; i++)
            if (tbl[i] <= cap && tbl[i] * 5 / 4 + T1Y(18) <= avail) { px = tbl[i]; break; }
        ui_obj_set_style_text_font(lbl_vent_val, SF(px), 0);
        int zc = (y0 + y1) / 2 - ch / 2;           /* zone centre relative to the tile centre */
        int vh = px * 5 / 4;
        val_align = LV_ALIGN_CENTER; val_x = 0; val_y = zc - 8;
        pres_align = LV_ALIGN_CENTER; pres_x = 0; pres_y = zc - 8 + vh / 2 + 10;
        ui_obj_align(lbl_vent_val, val_align, val_x, val_y);
        ui_obj_align(lbl_boiler_pressure, pres_align, pres_x, pres_y);
    }

    lbl_vent_offline = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_vent_offline, lv_color_hex(THEME_TEXT_DIM), 0);
    ui_obj_set_style_text_font(lbl_vent_offline, SF(20), 0);
    lv_obj_set_style_text_align(lbl_vent_offline, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_vent_offline, "");
    ui_obj_align(lbl_vent_offline, LV_ALIGN_CENTER, 0, 6);
    ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_EVENT_BUBBLE);
    ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
    if (state_out) *state_out = lbl_boiler_state;
    if (line_out)  *line_out  = lbl_boiler_pressure;
}

static void vent_btn_mark(lv_obj_t * b, int active) {
    if (!b) return;
    ui_obj_set_style_border_width(b, active ? 2 : 0, 0);
    ui_obj_set_style_bg_color(b, lv_color_hex(active ? 0x3377cc : home_idle_btn_bg()), 0);
    lv_obj_t * bl = lv_obj_get_child(b, 0);
    if (bl) ui_obj_set_style_text_color(bl, lv_color_hex(active ? vent_hi_col() : vent_dim_col()), 0);
}

static void vent_set_online_hidden(int hide) {
    lv_obj_t * o[] = { vent_fan_img, vent_btn_low, vent_btn_high, vent_btn_auto, vent_btn_timer,
                       lbl_boiler_state, lbl_vent_val };
    for (unsigned i = 0; i < sizeof o / sizeof o[0]; i++) {
        if (!o[i]) continue;
        if (hide) ui_obj_add_flag(o[i], LV_OBJ_FLAG_HIDDEN); else ui_obj_clear_flag(o[i], LV_OBJ_FLAG_HIDDEN);
    }
    if (lbl_boiler_pressure) {
        if (hide || (vent_short && !vent_narrow)) ui_obj_add_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);
        else ui_obj_clear_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);
    }
}

void vt_tile_update(int slot_active) {
    /* Skipped when a marketplace integration (or an agenda / waste overlay) has taken over the
     * slot: the mode and % / rpm labels were already rewritten by render_tile_slot. The title
     * (hidden in the built-in view) then names what the tile shows. */
    if (title && slot_active) ui_obj_clear_flag(title, LV_OBJ_FLAG_HIDDEN);
    if (!slot_active) {
        int vent_hy = vent_homey_active();
        int vent_online = (settings.enable_vent || settings.client_mode || vent_hy) &&
                          vent_state.connected && (vent_state.itho_online != 0);

        if (!vent_online) {
            if (vent_fan_img) { lv_anim_del(vent_fan_img, NULL); vent_anim_period_ms = -1; }
            vent_set_online_hidden(1);
            if (title) ui_obj_clear_flag(title, LV_OBJ_FLAG_HIDDEN);   /* name the tile when there is nothing else to see */
            if (lbl_boiler_state) ui_label_set_text(lbl_boiler_state, "");
            if (lbl_vent_val) ui_label_set_text(lbl_vent_val, "");
            if (lbl_boiler_pressure) ui_label_set_text(lbl_boiler_pressure, "");
            if (lbl_vent_offline) {
                const char * off_txt = (!settings.enable_vent && !settings.client_mode && !vent_hy)
                    ? tr("Geen instellingen", "No settings")
                    : tr("Offline", "Offline");
                ui_label_set_text(lbl_vent_offline, off_txt);
                if (tile)
                    fit_font(lbl_vent_offline, off_txt,
                             lv_obj_get_content_width(tile) - SX(16), 22);
                ui_obj_clear_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
            }
        } else {
            if (title) ui_obj_add_flag(title, LV_OBJ_FLAG_HIDDEN);
            if (lbl_vent_offline) ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
            vent_set_online_hidden(0);

            /* fan_info is a non-volatile char[] written by another thread; copy it per refresh.
             * Current Itho firmware no longer publishes FanInfo: fall back to last_cmd. Both are
             * already swap-corrected to the user-intent label. */
            char fi_local[16];
            memcpy(fi_local, (const char *)vent_state.fan_info, sizeof(fi_local));
            fi_local[sizeof(fi_local) - 1] = 0;
            if (!fi_local[0]) {
                memcpy(fi_local, (const char *)vent_state.last_cmd, sizeof(fi_local));
                fi_local[sizeof(fi_local) - 1] = 0;
            }
            const char * preset_pretty = vent_mode_label();
            char vshown[32];
            if (vent_state.remaining_min > 0)
                snprintf(vshown, sizeof vshown, "%s %dm", preset_pretty, vent_state.remaining_min);
            else
                snprintf(vshown, sizeof vshown, "%s", preset_pretty);

            /* value: the speed %, or via Homey the Shelly's power if it reports it */
            char val[24], rpm[24];
            if (vent_hy) {
                double w = vent_homey_watts();
                if (w >= 0) snprintf(val, sizeof val, "%.0f W", w); else snprintf(val, sizeof val, "--");
                snprintf(rpm, sizeof rpm, "via Homey");
            } else {
                snprintf(val, sizeof val, "%d%%", vent_state.speed_pct);
                snprintf(rpm, sizeof rpm, "%d rpm", vent_state.fan_rpm);
            }
            int inline_val = vent_short && !vent_narrow;      /* 3x2 / 4x2: the value is in the header */
            if (lbl_vent_val) {
                ui_label_set_text(lbl_vent_val, val);   /* (the fonts have no middle dot: no "31% . 900 rpm") */
                ui_obj_align(lbl_vent_val, val_align, val_x, val_y);
            }
            if (lbl_boiler_pressure && !inline_val) {
                ui_label_set_text(lbl_boiler_pressure, rpm);
                ui_obj_align(lbl_boiler_pressure, pres_align, pres_x, pres_y);
            }
            if (lbl_boiler_state) {
                ui_label_set_text(lbl_boiler_state, vshown);
                if (tile) {
                    int room = vent_cw - T1X(28);
                    if (inline_val) room -= 60;
                    fit_font(lbl_boiler_state, vshown, room, 18);
                }
            }

            /* The active preset: blue with a white border (Timer wins while a countdown runs). */
            int act_low   = strcmp(fi_local, "low")    == 0;
            int act_high  = strcmp(fi_local, "high")   == 0;
            int act_auto  = strcmp(fi_local, "auto")   == 0
                         || strcmp(fi_local, "medium") == 0
                         || strcmp(fi_local, "off")    == 0;   /* Homey: the button is "Uit" */
            if (vent_btn_auto) {
                lv_obj_t * al = lv_obj_get_child(vent_btn_auto, 0);
                if (al) ui_label_set_text(al, vent_hy ? tr("Uit", "Off") : tr("Auto", "Auto"));
            }
            int act_timer = strncasecmp(fi_local, "timer", 5) == 0
                         || vent_state.remaining_min > 0;
            if (act_timer) { act_low = act_high = act_auto = 0; }
            vent_btn_mark(vent_btn_low,   act_low);
            vent_btn_mark(vent_btn_high,  act_high);
            vent_btn_mark(vent_btn_auto,  act_auto);
            vent_btn_mark(vent_btn_timer, act_timer);

            /* Spin tracks the real fan rpm. */
            vent_apply_fan_anim(vent_state.fan_rpm);
        }
    }
}

void vt_slot_own(void) {
    if (lbl_boiler_state) ui_obj_align(lbl_boiler_state, LV_ALIGN_TOP_LEFT, T1X(28), 0);
    if (lbl_boiler_pressure) ui_obj_align(lbl_boiler_pressure, pres_align, pres_x, pres_y);
    if (lbl_vent_val) ui_obj_align(lbl_vent_val, val_align, val_x, val_y);
}

void vt_slot_app(void) {
    lv_obj_t * o[] = { vent_fan_img, vent_btn_low, vent_btn_high, vent_btn_auto, vent_btn_timer,
                       lbl_vent_offline, lbl_vent_val };
    for (unsigned i = 0; i < sizeof o / sizeof o[0]; i++) if (o[i]) ui_obj_add_flag(o[i], LV_OBJ_FLAG_HIDDEN);
    if (title) ui_obj_clear_flag(title, LV_OBJ_FLAG_HIDDEN);
    if (lbl_boiler_state) ui_obj_align(lbl_boiler_state, LV_ALIGN_CENTER, 0, -10);
    if (lbl_boiler_pressure) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -10);
}

/* A preview of the tile for the "Tegel toevoegen" window (tile_preview.c): builds and fills it, then puts the home
 * tile's own widget pointers and numbers back (every static of this file the build touches). */
#define VT_STATE(X) X(tile) X(title) X(lbl_boiler_state) X(lbl_boiler_pressure) X(vent_fan_img) X(vent_narrow) \
    X(lbl_vent_offline) X(vent_anim_period_ms) X(vent_timer_lbl) X(vent_btn_low) X(vent_btn_high) X(vent_btn_auto) \
    X(vent_btn_timer) X(vent_timer_step) X(lbl_vent_val) X(vent_short) X(vent_has_btns) X(vent_cw) \
    X(pres_align) X(pres_x) X(pres_y) X(val_align) X(val_x) X(val_y)
void vt_tile_preview(lv_obj_t * t, lv_obj_t * title_lbl) {
#define VT_SAVE(v) __typeof__(v) sv_##v = v;
#define VT_LOAD(v) v = sv_##v;
    VT_STATE(VT_SAVE)
    vt_tile_build(t, title_lbl, NULL, NULL);
    vt_tile_update(0);
    VT_STATE(VT_LOAD)
#undef VT_SAVE
#undef VT_LOAD
}

void vt_tile_forget(void) {
    tile = title = lbl_boiler_state = lbl_boiler_pressure = NULL;
    vent_fan_img = NULL;
    lbl_vent_offline = NULL;
    lbl_vent_val = NULL;
    vent_btn_low = NULL;
    vent_btn_high = NULL;
    vent_btn_auto = NULL;
    vent_btn_timer = NULL;
    vent_timer_lbl = NULL;
    vent_anim_period_ms = -1;
}
