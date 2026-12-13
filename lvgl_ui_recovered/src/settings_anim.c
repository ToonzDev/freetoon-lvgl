/*
 * settings_anim.c - Settings window "Animaties" (weather effects, birthdays, seasons, dimmed).
 * Moved out of screen_settings.c (#104); the shared window helpers are in settings_internal.h.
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

/* ===================== Animation Overlay Settings ===================== */
static lv_obj_t * sw_anim_en = NULL;
static lv_obj_t * sw_anim_bday = NULL;
static lv_obj_t * sw_anim_seas = NULL;
static lv_obj_t * sw_anim_dim = NULL;
static lv_obj_t * sw_anim_wx = NULL;
static lv_obj_t * lbl_anim_status = NULL;

/* While "Animaties aan" is off, everything else on the page is dimmed and cannot be tapped
 * (LVGL's disabled state keeps taps from the objects; the opacity shows it). */
#define ANIM_OFF_MAX 24
static lv_obj_t * anim_off_dim[ANIM_OFF_MAX];   /* dimmed */
static lv_obj_t * anim_off_dis[ANIM_OFF_MAX];   /* cannot be tapped */
static int anim_off_ndim = 0, anim_off_ndis = 0;
static void anim_buttons_colour(anim_effect_t playing);

static void anim_off_add(lv_obj_t * dim, lv_obj_t * dis) {
    if (dim && anim_off_ndim < ANIM_OFF_MAX) anim_off_dim[anim_off_ndim++] = dim;
    if (dis && anim_off_ndis < ANIM_OFF_MAX) anim_off_dis[anim_off_ndis++] = dis;
}

static void anim_enabled_look(int on) {
    for (int i = 0; i < anim_off_ndim; i++) lv_obj_set_style_opa(anim_off_dim[i], on ? LV_OPA_COVER : LV_OPA_40, 0);
    for (int i = 0; i < anim_off_ndis; i++) {
        if (on) lv_obj_clear_state(anim_off_dis[i], LV_STATE_DISABLED);
        else    lv_obj_add_state(anim_off_dis[i], LV_STATE_DISABLED);
    }
}

static void on_anim_enabled_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    if (!settings.anim_enabled) {
        anim_overlay_stop();
        if (lbl_anim_status) lv_label_set_text(lbl_anim_status, "");
        anim_buttons_colour(ANIM_EFFECT_NONE);
    }
    anim_enabled_look(settings.anim_enabled);
    settings_save();
}

static void on_anim_bday_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_birthday_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

static void on_anim_seas_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_seasonal_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

static void on_weather_anim_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.weather_anim_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

static void on_anim_dim_change(lv_event_t * e) {
    lv_obj_t * sw = lv_event_get_target(e);
    settings.anim_dim_enabled = lv_obj_has_state(sw, LV_STATE_CHECKED);
    settings_save();
}

/* Effect buttons: all grey, the one that plays is blue. Kept so a tap can
 * recolour the whole set without rebuilding the page. */
#define ANIM_BTN_MAX 12
static lv_obj_t * anim_btn[ANIM_BTN_MAX];
static anim_effect_t anim_btn_eff[ANIM_BTN_MAX];
static int anim_btn_n = 0;

/* Blue for the button of `playing`, grey for the rest. */
static void anim_buttons_colour(anim_effect_t playing) {
    for (int i = 0; i < anim_btn_n; i++) {
        int on = playing != ANIM_EFFECT_NONE && anim_btn_eff[i] == playing;
        lv_obj_set_style_bg_color(anim_btn[i], lv_color_hex(on ? THEME_ACCENT_BLUE : THEME_BTN_BG), 0);
        lv_obj_set_style_text_color(lv_obj_get_child(anim_btn[i], 0), lv_color_hex(on ? 0xffffff : THEME_TEXT_HI), 0);
    }
}

static void on_anim_test_click(lv_event_t * e) {
    anim_effect_t eff = (anim_effect_t)(intptr_t)lv_event_get_user_data(e);
    if (eff == ANIM_EFFECT_NONE) {
        anim_overlay_stop();
        if (lbl_anim_status) lv_label_set_text(lbl_anim_status, tr("Animatie gestopt", "Animation stopped"));
    } else {
        anim_overlay_trigger(eff, 0); /* 0 = continuous until end of the day */
        if (lbl_anim_status) {
            lv_label_set_text_fmt(lbl_anim_status, "%s: %s (%s)",
                                  tr("Actief", "Active"), anim_effect_title(eff),
                                  tr("tot einde van de dag", "until end of day"));
        }
    }
    /* The trigger is picked up within 200 ms: colour by what was asked, not by what runs yet. */
    anim_buttons_colour(eff);
}

/* One switch with its label, in a cell of the two-column switch grid. */
static lv_obj_t * anim_switch_cell(lv_obj_t * p, int x, int y, const char * text, int checked, lv_event_cb_t cb) {
    lv_obj_t * c = lv_obj_create(p);
    lv_obj_set_size(c, SX(392), SY(54));
    lv_obj_align(c, LV_ALIGN_TOP_LEFT, SX(x), SY(y));
    lv_obj_set_style_bg_color(c, lv_color_hex(THEME_ROW_BG), 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t * l = lv_label_create(c);
    lv_obj_set_style_text_color(l, lv_color_hex(THEME_TEXT_HI), 0);
    lv_obj_set_style_text_font(l, SF(18), 0);
    lv_label_set_text(l, text);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    return row_switch(c, checked, cb);
}

void open_anim_modal(lv_event_t * e) {
    (void)e;
    lv_obj_t * p = modal_open(tr("Animaties & Effecten", "Animations & Effects"), 560);
    int y = 72;

    /* Four switches, two by two. */
    sw_anim_en   = anim_switch_cell(p,   4, y,      tr("Animaties aan", "Animations on"),                settings.anim_enabled,          on_anim_enabled_change);
    sw_anim_bday = anim_switch_cell(p, 404, y,      tr("Verjaardagen", "Birthdays"),                      settings.anim_birthday_enabled, on_anim_bday_change);
    sw_anim_seas = anim_switch_cell(p,   4, y + 62, tr("Seizoenen en feestdagen", "Seasons and holidays"), settings.anim_seasonal_enabled, on_anim_seas_change);
    sw_anim_dim  = anim_switch_cell(p, 404, y + 62, tr("In dimstand", "On dim screen"),                   settings.anim_dim_enabled,      on_anim_dim_change);
    sw_anim_wx   = anim_switch_cell(p,   4, y + 124, tr("Weeranimaties", "Weather animations"),           settings.weather_anim_enabled,  on_weather_anim_change);
    y += 200;
    anim_off_ndim = anim_off_ndis = 0;
    anim_off_add(lv_obj_get_parent(sw_anim_bday), sw_anim_bday);     /* the three switches below the master one */
    anim_off_add(lv_obj_get_parent(sw_anim_seas), sw_anim_seas);
    anim_off_add(lv_obj_get_parent(sw_anim_dim), sw_anim_dim);
    anim_off_add(lv_obj_get_parent(sw_anim_wx), sw_anim_wx);

    lv_obj_t * l_test = lv_label_create(p);
    lv_obj_set_style_text_color(l_test, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(l_test, SF(16), 0);
    lv_label_set_text(l_test, tr("Nu starten (loopt tot einde van de dag)", "Start now (runs until end of day)"));
    lv_obj_align(l_test, LV_ALIGN_TOP_LEFT, SX(8), SY(y));
    anim_off_add(l_test, NULL);
    y += 28;

    /* Effects: 4 x 2, all grey; the playing one is blue. */
    struct { anim_effect_t eff; const char * label; } btns[] = {
        { ANIM_EFFECT_BALLOONS,  tr("Ballonnen", "Balloons") },
        { ANIM_EFFECT_CONFETTI,  tr("Confetti", "Confetti") },
        { ANIM_EFFECT_SNOW,      tr("Sneeuw", "Snow") },
        { ANIM_EFFECT_FIREWORKS, tr("Vuurwerk", "Fireworks") },
        { ANIM_EFFECT_LEAVES,    tr("Herfst", "Autumn") },
        { ANIM_EFFECT_HEARTS,    tr("Hartjes", "Hearts") },
        { ANIM_EFFECT_SINT,      tr("Sint", "Sint") },
        { ANIM_EFFECT_CHRISTMAS, tr("Kerst", "Christmas") },
        { ANIM_EFFECT_EASTER,    tr("Pasen", "Easter") },
        { ANIM_EFFECT_KINGSDAY,  tr("Koningsdag", "King's Day") },
        { ANIM_EFFECT_BALLS,     tr("Stuiterballen", "Bouncing balls") },
        { ANIM_EFFECT_BLOCKS,    tr("Pixelcraft", "Pixelcraft") },
    };
    anim_btn_n = (int)(sizeof btns / sizeof btns[0]);
    const int bw = 190, bh = 56, gap = 10;
    for (int i = 0; i < anim_btn_n; i++) {
        lv_obj_t * b = lv_btn_create(p);
        lv_obj_set_size(b, SX(bw), SY(bh));
        lv_obj_align(b, LV_ALIGN_TOP_LEFT, SX(4 + (i % 4) * (bw + gap)), SY(y + (i / 4) * (bh + gap)));
        lv_obj_set_style_radius(b, 10, 0);
        lv_obj_set_style_shadow_width(b, 0, 0);
        lv_obj_add_event_cb(b, on_anim_test_click, LV_EVENT_CLICKED, (void *)(intptr_t)btns[i].eff);
        lv_obj_t * bl = lv_label_create(b);
        lv_obj_set_style_text_font(bl, SF(18), 0);
        lv_label_set_text(bl, btns[i].label);
        lv_obj_center(bl);
        anim_btn[i] = b;
        anim_off_add(b, b);
        anim_btn_eff[i] = btns[i].eff;
    }
    /* Stop on a row of its own, at the right; what runs now is written beside it. */
    y += 3 * (bh + gap) + 6;
    lv_obj_t * stop = lv_btn_create(p);
    lv_obj_set_size(stop, SX(bw), SY(46));
    lv_obj_align(stop, LV_ALIGN_TOP_LEFT, SX(4 + 3 * (bw + gap)), SY(y));

    lbl_anim_status = lv_label_create(p);
    lv_obj_set_style_text_color(lbl_anim_status, lv_color_hex(THEME_TEXT_DIM), 0);
    lv_obj_set_style_text_font(lbl_anim_status, SF(16), 0);
    lv_label_set_text(lbl_anim_status, "");
    lv_obj_align(lbl_anim_status, LV_ALIGN_TOP_LEFT, SX(8), SY(y + 12));
    lv_obj_set_style_bg_color(stop, lv_color_hex(THEME_BTN_BG), 0);
    lv_obj_set_style_radius(stop, 10, 0);
    lv_obj_set_style_shadow_width(stop, 0, 0);
    lv_obj_add_event_cb(stop, on_anim_test_click, LV_EVENT_CLICKED, (void *)(intptr_t)ANIM_EFFECT_NONE);
    lv_obj_t * sl = lv_label_create(stop);
    lv_obj_set_style_text_font(sl, SF(18), 0);
    lv_obj_set_style_text_color(sl, lv_color_hex(THEME_TEXT_HI), 0);
    lv_label_set_text(sl, tr("Stop", "Stop"));
    lv_obj_center(sl);

    if (anim_overlay_is_active())
        lv_label_set_text_fmt(lbl_anim_status, "%s: %s", tr("Actief", "Active"), anim_effect_title(anim_overlay_get_current()));
    anim_buttons_colour(anim_overlay_get_current());
    anim_off_add(stop, stop);
    anim_off_add(lbl_anim_status, NULL);
    anim_enabled_look(settings.anim_enabled);
}
