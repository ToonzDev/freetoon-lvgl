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

/* Forward-declared here because on_vent_mode (next) writes to it but the
 * full set of vent statics below also references it from the timer handler.
 * See the 90-s window logic in vt_tile_update's src_tag branch. */
static uint32_t   vent_local_press_ms = 0;

/* The remaining corner buttons send virtual-remote commands directly.
 * user_data is a literal C string (low/high/auto). The async send keeps
 * the LVGL event loop snappy — the HTTP roundtrip used to block ~1 s. */
static void on_vent_mode(lv_event_t * e) {
    const char * cmd = (const char *)lv_event_get_user_data(e);
    /* via Homey the Auto button is "Uit" ("auto" itself = cancel a timer) */
    if (cmd && !strcmp(cmd, "auto") && vent_homey_active()) cmd = "off";
    if (cmd) {
        vent_local_press_ms = lv_tick_get();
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
    vent_local_press_ms = lv_tick_get();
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

void vt_tile_build(lv_obj_t * t, lv_obj_t * title_lbl, lv_obj_t ** state_out, lv_obj_t ** line_out) {
    tile = t;
    title = title_lbl;
    /* Speed % shares the title row with the "Vent" label so the
       top-row buttons can sit cleanly below without overlap. */
    lbl_boiler_state = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_boiler_state, lv_color_hex(THEME_TEXT_HI), 0);
    ui_obj_set_style_text_font(lbl_boiler_state, SF(18), 0);
    ui_label_set_text(lbl_boiler_state, "-- %");
    ui_obj_align(lbl_boiler_state, LV_ALIGN_TOP_RIGHT, -4, 14);   /* font auto-fit at refresh */

    /* Spinning fan: 80x80 TRUE_COLOR_ALPHA icon (color baked in). Rotated
       directly with lv_img_set_angle — works reliably on this format.
       Scaled to ~50px (zoom 160) and parked dead-centre so it has clear
       space below it for the 2-line % / rpm / source label without any
       overlap on either side. */
    vent_fan_img = lv_img_create(t);
    ui_img_set_src(vent_fan_img, &icon_fan);
    lv_img_set_pivot(vent_fan_img, 40, 40);
    lv_img_set_zoom(vent_fan_img, 160);            /* 160/256 ≈ 62 % */
    ui_obj_align(vent_fan_img, LV_ALIGN_CENTER, 0, -6);
    ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_EVENT_BUBBLE);  /* tap → tile */

    /* Four corner buttons — Low / High at top, Auto / Timer at bottom.
       Each issues an Itho-Wifi virtual-remote command (vremotecmd=…).
       Timer cycles 10/20/30 min and resets to "auto". */
    /* Buttons send user-intent commands ("low"/"high"). ventilation.c
     * applies the wire-side swap (VENT_SWAP_LOW_HIGH) and translates
     * FanInfo back, so UI code deals only in intuitive labels. */
    struct { lv_align_t a; int x, y; uint32_t col; const char * cmd;
             const char * txt; lv_event_cb_t cb; } btn[] = {
        { LV_ALIGN_TOP_LEFT,     4,  46, 0x224d70, "low",  "Low",   on_vent_mode  },
        { LV_ALIGN_TOP_RIGHT,   -4,  46, 0x804030, "high", "High",  on_vent_mode  },
        { LV_ALIGN_BOTTOM_LEFT,  4,  -4, 0x2e6e3a, "auto", "Auto",  on_vent_mode  },
        { LV_ALIGN_BOTTOM_RIGHT,-4,  -4, 0x6a5424, NULL,   "Timer", on_vent_timer },
    };
    /* As wide as the tile allows: two 60 px buttons and the fan between
     * them need ~180 px; a Toon 1 tile is ~120 px wide (user photo: Laag /
     * Hoog over the fan, Auto / Timer over each other). */
    lv_obj_update_layout(t);
    int vcw = lv_obj_get_content_width(t);
    int vbw = 60, vbh = 28;
    vent_narrow = vcw < 60 * 2 + 8;            /* two buttons side by side + a gap */
    if (vent_narrow) {
        vbw = (vcw - 6) / 2;
        if (vbw > 60) vbw = 60;
        if (vbw < 40) vbw = 40;
        vbh = 26;
        ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
    }
    for (size_t i = 0; i < sizeof(btn)/sizeof(btn[0]); i++) {
        lv_obj_t * b = lv_btn_create(t);
        lv_obj_set_size(b, vbw, vbh);
        ui_obj_align(b, btn[i].a, vent_narrow ? (btn[i].x < 0 ? -1 : 1) : btn[i].x,
                     vent_narrow && btn[i].y > 0 ? 40 : btn[i].y);
        ui_obj_set_style_bg_color(b, lv_color_hex(btn[i].col), 0);
        lv_obj_set_style_radius(b, 8, 0);
        /* Pre-style border to 0 so the refresh-side toggle is a single
         * width change (color always white when shown). */
        ui_obj_set_style_border_color(b, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_border_width(b, 0, 0);
        lv_obj_add_event_cb(b, btn[i].cb, LV_EVENT_CLICKED,
                            (void *)(intptr_t)(uintptr_t)btn[i].cmd);
        lv_obj_t * bl = lv_label_create(b);
        ui_obj_set_style_text_color(bl, lv_color_hex(0xffffff), 0);
        ui_obj_set_style_text_font(bl, vent_narrow ? SF(13) : SF(14), 0);
        /* btn[i].txt stays the stable English key for the strcmp() ref
         * matching below; only the visible label is translated. */
        const char * disp = btn[i].txt;
        if      (strcmp(disp, "Low")   == 0) disp = tr("Laag",  "Low");
        else if (strcmp(disp, "High")  == 0) disp = tr("Hoog",  "High");
        else if (strcmp(disp, "Auto")  == 0) disp = tr("Auto",  "Auto");
        else if (strcmp(disp, "Timer") == 0) disp = tr("Timer", "Timer");
        ui_label_set_text(bl, disp);
        lv_obj_center(bl);
        if (btn[i].cb == on_vent_timer) vent_timer_lbl = bl;
        /* Refs keyed by the stable English label, not the cmd (they were once
         * inverted for low/high on this Itho; ventilation.c now does that swap). */
        if      (strcmp(btn[i].txt, "Low")   == 0) vent_btn_low   = b;
        else if (strcmp(btn[i].txt, "High")  == 0) vent_btn_high  = b;
        else if (strcmp(btn[i].txt, "Auto")  == 0) vent_btn_auto  = b;
        else if (btn[i].cb == on_vent_timer)       vent_btn_timer = b;
    }

    /* % + rpm + source on two lines just above the Auto/Timer buttons.
       Two lines so the per-line width stays narrow and the text doesn't
       have to overlap the fan icon. Brighter colour than the old DIM grey
       so it's actually readable against the navy tile. */
    lbl_boiler_pressure = lv_label_create(t);
    ui_obj_set_style_text_color(lbl_boiler_pressure, lv_color_hex(settings.home_light_mode ? 0x2b4f6e : 0xbbd6e8), 0);
    ui_obj_set_style_text_font(lbl_boiler_pressure, SF(14), 0);
    lv_obj_set_style_text_align(lbl_boiler_pressure, LV_TEXT_ALIGN_CENTER, 0);
    ui_label_set_text(lbl_boiler_pressure, "--\n--");
    ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -38);
    if (vent_narrow) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_CENTER, 0, 10);   /* where the fan was */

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

void vt_tile_update(int slot_active) {
    /* Vent tile. Top-right line combines preset + remaining ("Auto", "High",
       "Timer 25m"); bottom line combines % + rpm + source ("100%  695rpm"
       over "via API"). All four physical signals (preset/pct/rpm/who) on two
       label widgets so the tile stays uncluttered. Skip the whole block
       when a marketplace integration has taken over the slot — the labels
       were already rewritten by render_tile_slot. */
    if (!slot_active) {
        int vent_hy = vent_homey_active();
        int vent_online = (settings.enable_vent || settings.client_mode || vent_hy) &&
                          vent_state.connected && (vent_state.itho_online != 0);

        if (!vent_online) {
            if (vent_fan_img) {
                ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
                lv_anim_del(vent_fan_img, NULL);
                vent_anim_period_ms = -1;
            }
            if (vent_btn_low)   ui_obj_add_flag(vent_btn_low,   LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_high)  ui_obj_add_flag(vent_btn_high,  LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_auto)  ui_obj_add_flag(vent_btn_auto,  LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_timer) ui_obj_add_flag(vent_btn_timer, LV_OBJ_FLAG_HIDDEN);
            if (lbl_boiler_state) {
                ui_label_set_text(lbl_boiler_state, "");
                ui_obj_add_flag(lbl_boiler_state, LV_OBJ_FLAG_HIDDEN);
            }
            if (lbl_boiler_pressure) {
                ui_label_set_text(lbl_boiler_pressure, "");
                ui_obj_add_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);
            }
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
            if (lbl_vent_offline) ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
            if (vent_fan_img && !vent_narrow) ui_obj_clear_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_low)     ui_obj_clear_flag(vent_btn_low,     LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_high)    ui_obj_clear_flag(vent_btn_high,    LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_auto)    ui_obj_clear_flag(vent_btn_auto,    LV_OBJ_FLAG_HIDDEN);
            if (vent_btn_timer)   ui_obj_clear_flag(vent_btn_timer,   LV_OBJ_FLAG_HIDDEN);
            if (lbl_boiler_state) ui_obj_clear_flag(lbl_boiler_state, LV_OBJ_FLAG_HIDDEN);
            if (lbl_boiler_pressure) ui_obj_clear_flag(lbl_boiler_pressure, LV_OBJ_FLAG_HIDDEN);

            /* Same snapshot trick as last_source — fan_info is a non-
             * volatile char[] written by another thread; memcpy a local
             * copy each refresh to dodge stale-cache reads. */
            char fi_local[16];
            memcpy(fi_local, (const char *)vent_state.fan_info,
                   sizeof(fi_local));
            fi_local[sizeof(fi_local) - 1] = 0;
            /* Current Itho firmware no longer publishes FanInfo, so fall
             * back to last_cmd (itho/lastcmd MQTT) for the live mode. Both
             * are already swap-corrected to the user-intent label. */
            if (!fi_local[0]) {
                memcpy(fi_local, (const char *)vent_state.last_cmd,
                       sizeof(fi_local));
                fi_local[sizeof(fi_local) - 1] = 0;
            }
            /* Title is the clean mode word ("Low"/"High"/"Auto"/"Manual"/
             * "Timer 20m"); vent_mode_label() maps the raw "speed:N" the
             * slider produces to "Manual". The source ("via API"/"via TOON")
             * stays on the lower line only. fi_local is still used below for
             * the per-button highlight. */
            const char * preset_pretty = vent_mode_label();
            char vshown[32];
            if (vent_state.remaining_min > 0)
                snprintf(vshown, sizeof vshown, "%s %dm",
                         preset_pretty, vent_state.remaining_min);
            else
                snprintf(vshown, sizeof vshown, "%s", preset_pretty);
            if (lbl_boiler_state) {
                ui_label_set_text(lbl_boiler_state, vshown);
                /* Shrink the font (no truncation) so the mode label never collides
                 * with the "Vent" title in a narrow custom tile. */
                if (tile) {
                    /* the room the title leaves (measured: "Ventilatie" is
                     * wider than the 64 px this assumed, user photo) */
                    lv_obj_t * vt = title;
                    int tw = (vt && !lv_obj_has_flag(vt, LV_OBJ_FLAG_HIDDEN)) ? lv_obj_get_width(vt) + SX(10) : 0;
                    if (tw < SX(40)) tw = SX(40);
                    fit_font(lbl_boiler_state, vshown,
                             lv_obj_get_content_width(tile) - tw, 18);
                }
            }

            /* Highlight whichever preset button matches the current fan_info
             * (Timer wins when a countdown is running). White border = active,
             * 0 = idle. ventilation.c already translates wire→user-intent. */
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
            if (vent_btn_low)
                ui_obj_set_style_border_width(vent_btn_low,   act_low   ? 2 : 0, 0);
            if (vent_btn_high)
                ui_obj_set_style_border_width(vent_btn_high,  act_high  ? 2 : 0, 0);
            if (vent_btn_auto)
                ui_obj_set_style_border_width(vent_btn_auto,  act_auto  ? 2 : 0, 0);
            if (vent_btn_timer)
                ui_obj_set_style_border_width(vent_btn_timer, act_timer ? 2 : 0, 0);

            if (lbl_boiler_pressure) {
                /* Classify source into a 3-char tag so the line stays compact:
                   API = HTML/vremote (toonui or HA), RF  = physical radio remote,
                   BTN = Itho front-panel button, ???  = anything unrecognised. */
                char src_local[64];
                memcpy(src_local, (const char *)vent_state.last_source,
                       sizeof(src_local));
                src_local[sizeof(src_local) - 1] = 0;
                const char * src_tag = "?";
                const char * s = src_local;
                int api_src = (strstr(s, "vremote") || strstr(s, "HTML")) ? 1 : 0;
                if      (api_src)                                   src_tag = "API";
                else if (strstr(s, "RFT")     || strstr(s, "RF"))   src_tag = "RF";
                else if (strstr(s, "button")  || strstr(s, "Itho")) src_tag = "BTN";
                else if (s[0])                                      src_tag = s;
                /* If the source looks like a vremote/HTML call AND we issued one
                 * locally within the last 90 s, attribute it to TOON. Itho can't
                 * distinguish callers — this is our only signal. */
                if (api_src && vent_local_press_ms != 0 &&
                    (lv_tick_get() - vent_local_press_ms) < 90000) {
                    src_tag = "TOON";
                }
                if (vent_hy) {
                    /* relays via Homey: no % / rpm, the Shelly's power if it reports it */
                    double w = vent_homey_watts();
                    if (w >= 0) ui_label_set_text_fmt(lbl_boiler_pressure, "%.0f W\nvia Homey", w);
                    else        ui_label_set_text(lbl_boiler_pressure, "via Homey");
                } else
                ui_label_set_text_fmt(lbl_boiler_pressure,
                                      tr("%d%%  %drpm\nvia %s", "%d%%  %drpm\nvia %s"),
                                      vent_state.speed_pct,
                                      vent_state.fan_rpm,
                                      src_tag);
            }

            /* Spin tracks the real fan rpm. */
            vent_apply_fan_anim(vent_state.fan_rpm);
        }
    }
}

void vt_slot_own(void) {
    if (lbl_boiler_state) ui_obj_align(lbl_boiler_state, LV_ALIGN_TOP_RIGHT, -4, 14);
    if (lbl_boiler_pressure) {
        if (vent_narrow) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_CENTER, 0, 10);
        else             ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -38);
    }
}

void vt_slot_app(void) {
    if (vent_fan_img) ui_obj_add_flag(vent_fan_img, LV_OBJ_FLAG_HIDDEN);
    if (vent_btn_low) ui_obj_add_flag(vent_btn_low, LV_OBJ_FLAG_HIDDEN);
    if (vent_btn_high) ui_obj_add_flag(vent_btn_high, LV_OBJ_FLAG_HIDDEN);
    if (vent_btn_auto) ui_obj_add_flag(vent_btn_auto, LV_OBJ_FLAG_HIDDEN);
    if (vent_btn_timer) ui_obj_add_flag(vent_btn_timer, LV_OBJ_FLAG_HIDDEN);
    if (lbl_vent_offline) ui_obj_add_flag(lbl_vent_offline, LV_OBJ_FLAG_HIDDEN);
    if (lbl_boiler_state) ui_obj_align(lbl_boiler_state, LV_ALIGN_CENTER, 0, -10);
    if (lbl_boiler_pressure) ui_obj_align(lbl_boiler_pressure, LV_ALIGN_BOTTOM_MID, 0, -10);
}

void vt_tile_forget(void) {
    tile = title = lbl_boiler_state = lbl_boiler_pressure = NULL;
    vent_fan_img = NULL;
    lbl_vent_offline = NULL;
    vent_btn_low = NULL;
    vent_btn_high = NULL;
    vent_btn_auto = NULL;
    vent_btn_timer = NULL;
    vent_timer_lbl = NULL;
    vent_anim_period_ms = -1;
}
